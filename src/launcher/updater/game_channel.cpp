#include "std_include.hpp"
#include "game_channel.hpp"
#include "part_store.hpp"
#include "release_source.hpp"
#include "runtime_archive.hpp"
#include "test_kit.hpp"
#include "games/game.hpp"
#include "versioned_update_files.hpp"
#include "tools/checked_download.hpp"

#include <versions/update_fixture.hpp>
#include <utils/cryptography.hpp>
#include <utils/finally.hpp>
#include <utils/http.hpp>
#include <utils/io.hpp>
#include <utils/logger.hpp>
#include <utils/named_mutex.hpp>
#include <utils/properties.hpp>
#include <utils/string.hpp>
#include <utils/wine_mount.hpp>

#include <limits>

namespace game_channel
{
    namespace
    {
        constexpr std::uint64_t set_limit = 64 * 1024;

        void cut(std::string_view label)
        {
            versions::fixture::kill_at(utils::properties::get_appdata_path(), label);
        }

        bool plain_directory(const fs::path& path)
        {
            const auto attributes = GetFileAttributesW(path.c_str());
            return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) &&
                (!(attributes & FILE_ATTRIBUTE_REPARSE_POINT) || utils::nt::is_wine_mount(path.c_str()));
        }

        std::string kit_mutex(std::string_view game)
        {
            return "show-pc-test-kits-" + std::string(game);
        }

        fs::path kits_root()
        {
            return utils::properties::get_appdata_path() / "test-kits";
        }

        fs::path kit_source(const fs::path& install, std::string_view game)
        {
            const auto version = parts::read_runtime(install).root.filename().string();
            if (!active_kit(install, version, game)) return {};
            const auto root = kits_root();
            const auto bundle = set_folder(root, game, version);
            return plain_directory(root) && plain_directory(bundle) && release_of(bundle) == version ? bundle : fs::path{};
        }

        bool plain_file(const fs::path& path)
        {
            const auto attributes = GetFileAttributesW(path.c_str());
            return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
        }

        std::optional<std::string> read_limited(const fs::path& path, std::uint64_t limit)
        {
            std::error_code error;
            const auto size = fs::file_size(path, error);
            if (error || !plain_file(path) || size > limit) return std::nullopt;
            std::ifstream input(path, std::ios::binary);
            std::string bytes(static_cast<std::size_t>(size), '\0');
            if (!input.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))) return std::nullopt;
            return bytes;
        }

        std::optional<std::string> file_sha256(const fs::path& path)
        {
            if (!plain_file(path)) return std::nullopt;
            std::ifstream input(path, std::ios::binary);
            if (!input) return std::nullopt;
            utils::cryptography::sha256::stream hash;
            std::vector<char> block(1024 * 1024);
            while (input)
            {
                input.read(block.data(), static_cast<std::streamsize>(block.size()));
                if (input.gcount() > 0) hash.update(block.data(), static_cast<std::size_t>(input.gcount()));
            }
            if (!input.eof()) return std::nullopt;
            return hash.finish_hex();
        }

        fs::path cached_zip(const fs::path& root, std::string_view game, const set_manifest::package& package)
        {
            return download_folder(root, game) / (package.sha256 + ".zip");
        }

        // A cached ZIP is used only while its bytes still have the expected SHA-256; else it is removed.
        bool cache_holds(const fs::path& root, std::string_view game, const set_manifest::package& package)
        {
            const auto path = cached_zip(root, game, package);
            std::error_code error;
            if (!plain_file(path)) return false;
            if (fs::file_size(path, error) == package.size && !error && file_sha256(path) == package.sha256) return true;
            fs::remove(path, error);
            return false;
        }

        void remove_temporaries(const fs::path& folder, std::wstring_view prefix)
        {
            std::error_code error;
            for (fs::directory_iterator entry(folder, error), end; !error && entry != end; entry.increment(error))
            {
                if (!entry->path().filename().native().starts_with(prefix)) continue;
                std::error_code ignored;
                fs::remove_all(entry->path(), ignored);
            }
        }

        std::string unique_suffix()
        {
            static std::atomic_uint serial{};
            return std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()) + "-" + std::to_string(++serial);
        }

        bool space_for(const fs::path& root, std::uint64_t archive, std::uint64_t expanded)
        {
            std::error_code error;
            const auto available = fs::space(root, error).available;
            return !error && versioned_update_files::has_space(available, archive, expanded);
        }

        std::optional<std::string> fetch_small(const std::string& url, std::uint64_t limit)
        {
            std::string body;
            const auto result = utils::http::get_data_stream(url, {}, {}, {},
                [&](const char* bytes, std::size_t size)
                {
                    if (size > limit - body.size()) return false;
                    body.append(bytes, size);
                    return true;
                }, {}, 20, 0);
            if (!result) return std::nullopt;
            if (result->code != CURLE_OK || result->response_code != 200)
            {
                utils::logger::write("runtime set manifest: HTTP {}, {}", result->response_code,
                    curl_easy_strerror(result->code));
                return std::nullopt;
            }
            return body;
        }

        const release_channel::asset* allowed_asset(const games::game_descriptor& game, const release_channel::release& release,
                                                    std::string_view name, std::string& url)
        {
            const auto* asset = release.find(name);
            if (!asset || !release_source::allowed_download_url(asset->url, game.runtime_repo)) return nullptr;
            url = release_source::file_url(game.runtime_repo, release, std::string(name));
            return release_source::allowed_download_url(url, game.runtime_repo) ? asset : nullptr;
        }
    }

    fs::path packages_root()
    {
        return utils::properties::get_appdata_path() / "packages";
    }

    fs::path set_folder(const fs::path& root, std::string_view game, std::string_view version)
    {
        return root / (std::string(game) + "-" + std::string(version));
    }

    fs::path download_folder(const fs::path& root, std::string_view game)
    {
        return root / (std::string(game) + "-downloads");
    }

    fs::path select_bundle(const games::game_descriptor& game, const fs::path& launcher_bundle)
    {
        return select_bundle(packages_root(), game.key, launcher_bundle);
    }

    parts::runtime_check inspect(const games::game_descriptor& game, const fs::path& launcher_bundle,
                                 const fs::path& install, std::string_view launcher_version)
    {
        const auto newest = select_bundle(game, launcher_bundle);
        auto status = parts::inspect_bundled_runtime(newest, install, launcher_version, {game.server_files, game.server_script});
        if (status.ready || status.fresh || status.repairable) return status;
        const auto kit = kit_source(install, game.key);
        if (!kit.empty()) return parts::inspect_bundled_runtime(kit, install, launcher_version, {game.server_files, game.server_script});
        const auto active = release_of(install);
        const auto matching = active.empty() ? fs::path{} : select_bundle(packages_root(), game.key, launcher_bundle, active);
        if (matching.empty() || matching == newest) return status;
        auto repair = parts::inspect_bundled_runtime(matching, install, launcher_version, {game.server_files, game.server_script});
        return repair.repairable ? repair : status;
    }

    fs::path repair_bundle(const games::game_descriptor& game, const fs::path& launcher_bundle, const fs::path& install)
    {
        const auto kit = kit_source(install, game.key);
        if (!kit.empty()) return kit;
        const auto active = release_of(install);
        auto matching = active.empty() ? fs::path{} : select_bundle(packages_root(), game.key, launcher_bundle, active);
        return matching.empty() ? select_bundle(game, launcher_bundle) : matching;
    }

    std::string channel_setting(const games::game_descriptor& game)
    {
        const auto value = utils::properties::load(std::string(game.key) + "-runtime-channel").value_or("");
        return value == "stable" || value == "beta" ? value : std::string{};
    }

    bool set_channel_setting(const games::game_descriptor& game, std::string_view value)
    {
        if (!value.empty() && value != "stable" && value != "beta") return false;
        utils::properties::store(std::string(game.key) + "-runtime-channel", std::string(value));
        return channel_setting(game) == value;
    }

    release_channel::channel channel_for(const games::game_descriptor& game)
    {
        const auto value = channel_setting(game);
        return value.empty() ? release_source::current_channel() : release_channel::parse_channel(value);
    }

    void prune(const fs::path& root, std::string_view game, const std::vector<std::string>& keep)
    {
        if (!plain_directory(root)) return;
        const auto prefix = std::string(game) + "-";
        std::set<std::string> listed;
        std::vector<fs::path> remove;
        std::error_code error;
        for (fs::directory_iterator entry(root, error), end; !error && entry != end; entry.increment(error))
        {
            const auto name = entry->path().filename().string();
            if (!name.starts_with(prefix) || !parts::is_version(name.substr(prefix.size())) || !plain_directory(entry->path()))
                continue;
            if (std::ranges::find(keep, name.substr(prefix.size())) == keep.end())
            {
                remove.push_back(entry->path());
                continue;
            }
            std::string parse_error;
            const auto json = read_limited(entry->path() / release_source::set_file, set_limit);
            const auto set = json ? set_manifest::parse(*json, parse_error) : std::nullopt;
            if (!set) return; // Keep everything when a kept set cannot be read.
            for (const auto& package : set->packages) listed.insert(package.sha256 + ".zip");
        }
        if (error) return;
        for (const auto& folder : remove)
        {
            std::error_code ignored;
            fs::remove_all(folder, ignored);
            utils::logger::write("runtime set: removed {}", folder.filename().string());
        }
        const auto downloads = download_folder(root, game);
        if (!plain_directory(downloads)) return;
        for (fs::directory_iterator entry(downloads, error), end; !error && entry != end; entry.increment(error))
        {
            const auto name = entry->path().filename().string();
            if (name.size() != 68 || !name.ends_with(".zip") || listed.contains(name)) continue;
            std::error_code ignored;
            fs::remove(entry->path(), ignored);
        }
    }

    check_result check(const games::game_descriptor& game, release_channel::channel selected, std::string_view launcher_version)
    {
        check_result result;
        const auto outcome = release_source::resolve_set(game.runtime_repo, selected);
        result.unpublished = outcome.unpublished;
        if (!outcome.chosen)
        {
            result.error = outcome.error;
            return result;
        }
        const auto& release = *outcome.chosen;
        std::string url;
        const auto* asset = allowed_asset(game, release, release_source::set_file, url);
        if (release.find(test_kit::manifest_name) || release.find(test_kit::signature_name))
        {
            result.error = "A normal release cannot include test kit files.";
            return result;
        }
        if (!asset || !asset->size || asset->size > set_limit)
        {
            result.error = "The runtime set release has no usable set.json.";
            return result;
        }
        auto json = fetch_small(url, set_limit);
        if (!json || json->size() != asset->size)
        {
            result.error = "Could not download the runtime set's set.json.";
            return result;
        }
        std::string parse_error;
        auto set = set_manifest::parse(*json, parse_error);
        if (!set)
        {
            result.error = parse_error;
            return result;
        }
        std::string needs_launcher;
        if (auto error = set_manifest::offer_error(*set, game.key, release.version, release.prerelease, launcher_version, selected,
                                                   &needs_launcher);
            !error.empty())
        {
            result.error = std::move(error);
            if (!needs_launcher.empty())
            {
                result.needs_version = set->version;
                result.needs_launcher = std::move(needs_launcher);
            }
            return result;
        }
        for (const auto& package : set->packages)
        {
            const auto* file = allowed_asset(game, release, package.name, url);
            if (!file || file->size != package.size)
            {
                result.error = "The runtime set release is missing " + package.name + " or its size differs from set.json.";
                return result;
            }
        }
        result.found = offer{release, std::move(*set), std::move(*json)};
        return result;
    }

    std::uint64_t missing_bytes(const fs::path& root, const set_manifest::manifest& set)
    {
        std::uint64_t total = 0;
        if (plain_directory(set_folder(root, set.game, set.version))) return 0;
        for (const auto& package : set.packages)
        {
            std::error_code error;
            const auto path = cached_zip(root, set.game, package);
            if (!plain_file(path) || fs::file_size(path, error) != package.size || error) total += package.size;
        }
        return total;
    }

    std::string assemble(const fs::path& root, const set_manifest::manifest& set, std::string_view set_json,
                         const std::array<fs::path, set_manifest::runtime_parts.size()>& zips, std::string_view launcher_version,
                         const test_kit::package* kit, const parts::manifest* base_server, const cancel_check& cancelled)
    {
        namespace paths = show23::input_paths;
        const auto install = paths::inspect(root);
        if (!install.directory || install.error != paths::path_error::none)
            return "The runtime set location is unsafe.";
        const auto target = set_folder(install.path, set.game, set.version);
        {
            const auto previous = paths::inspect(target, true);
            if (previous.error != paths::path_error::none || (previous.present && !previous.directory))
                return "The runtime set location is unsafe.";
            if (previous.present)
            {
                const auto existing = read_limited(target / release_source::set_file, set_limit);
                std::string verification;
                const auto records = target / "manifests" / set.version;
                const bool same_kit = !kit || (read_limited(records / test_kit::manifest_name, 4096) == kit->body &&
                    read_limited(records / test_kit::signature_name, 128) == kit->signature);
                if (existing == set_json && same_kit && parts::verify_runtime(parts::read_runtime(target), launcher_version, verification))
                    return {};
                if (kit) return "This test kit version is already in use. Choose a kit with a new version.";
            }
        }

        std::array<paths::location, set_manifest::runtime_parts.size()> zip_pins;
        std::array<runtime_archive, set_manifest::runtime_parts.size()> archives;
        std::uint64_t expanded{};
        for (std::size_t i = 0; i < archives.size(); ++i)
        {
            auto& package = archives[i];
            if (kit)
            {
                auto& file = zip_pins[i];
                file = paths::inspect(zips[i], false, true);
                if (file.error != paths::path_error::none || file.links != 1 ||
                    file.length != set.packages[i].size || paths::sha256(file, cancelled) != set.packages[i].sha256)
                    return "A test kit file changed during staging.";
            }
            if (auto failure = package.load(zips[i], set, set_manifest::runtime_parts[i]); !failure.empty()) return failure;
            if (package.expanded_size() > (std::numeric_limits<std::uint64_t>::max)() - expanded)
                return "A runtime package has an invalid expanded size.";
            expanded += package.expanded_size();
        }
        if (!space_for(install.path, 0, expanded))
            return "There is not enough disk space to unpack the runtime and 10% extra space.";

        const auto stage = install.path / (L"." + utils::string::convert(set.game) + L"-" + utils::string::convert(unique_suffix()));
        if (!CreateDirectoryW(paths::extended(stage).c_str(), nullptr)) return "Could not create a runtime set staging folder.";
        auto clean = utils::finally([&]
        {
            std::error_code ignored;
            fs::remove_all(stage, ignored);
        });
        {
            const auto staging = paths::inspect(stage);
            if (!staging.directory || staging.error != paths::path_error::none)
                return "The runtime set staging folder is unsafe.";
            const auto write_record = [&](const fs::path& relative, const std::string_view bytes)
            {
                const auto output = archive::create_output(staging.path, relative);
                return output.file && output.write(bytes.data(), bytes.size());
            };
            const parts::installed_runtime layout{staging.path / "runtime" / set.version, {}, {}};
            for (std::size_t i = 0; i < archives.size(); ++i)
            {
                const auto part = set_manifest::runtime_parts[i];
                auto& package = archives[i];
                if (auto failure = package.extract(parts::component_folder(layout, part), cancelled); !failure.empty())
                    return failure;
                const auto json = set_manifest::part_manifest_json(set, part, package.files(),
                    kit ? std::string_view(kit->info.base) : std::string_view{});
                std::string parse_error;
                const auto parsed = parts::parse(json, parse_error);
                if (!parsed) return "An assembled part manifest is invalid: " + parse_error;
                if (kit && part == parts::id::server && (!base_server || !test_kit::same_server(*parsed, *base_server)))
                    return "This test kit changes the local server. Choose a kit that keeps the same server.";
                const auto manifest = fs::path("manifests") / set.version / (std::string(parts::name(part)) + ".json");
                if (!write_record(manifest, json)) return "Could not write an assembled part manifest.";
            }
            if (!write_record(fs::path("manifests") / "runtime.txt", set.version + "\n") ||
                !write_record(release_source::set_file, set_json))
                return "Could not write the assembled runtime set records.";

            if (kit)
            {
                const auto records = fs::path("manifests") / set.version;
                if (!write_record(records / test_kit::manifest_name, kit->body) ||
                    !write_record(records / test_kit::signature_name, kit->signature))
                    return "Could not record the test kit signature.";
            }
            std::string verification;
            if (!parts::verify_runtime(parts::read_runtime(staging.path), launcher_version, verification, cancelled))
                return "The assembled runtime set failed verification: " + verification;
        }
        bool replace{};
        {
            const auto previous = paths::inspect(target, true);
            if (previous.error != paths::path_error::none || (previous.present && !previous.directory))
                return "The runtime set location is unsafe.";
            replace = previous.present;
        }
        if (replace)
        {
            if (kit) return "This test kit version is already in use.";
            std::error_code error;
            fs::remove_all(target, error);
            if (error) return "Could not replace an earlier copy of runtime set " + set.version + ".";
        }
        cut("game-before-publish");
        if (!MoveFileExW(stage.c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH))
            return "Could not publish the assembled runtime set.";
        clean.cancel();
        cut("game-after-publish");
        utils::logger::write("runtime set: assembled {} {}", set.game, set.version);
        return {};
    }

    bool active_kit(const fs::path& install, std::string_view version, std::string_view game)
    {
        if (install.empty() || !test_kit::reserved_version(version)) return false;
        const auto info = test_kit::receipt(install / "manifests" / std::string(version), version);
        return info && info->game == game;
    }

    void prune_kits(const fs::path& install, std::string_view game)
    {
        if (install.empty()) return;
        const utils::named_mutex cache(kit_mutex(game));
        if (!cache.try_lock()) return;
        const auto unlock = utils::finally([&] { cache.unlock(); });
        const auto root = kits_root();
        if (!plain_directory(root)) return;
        const auto active = parts::read_runtime(install).root.filename().string();
        const auto previous = parts::retained_runtime(install);
        if (active.empty()) return;
        const auto prefix = std::string(game) + "-";
        std::error_code error;
        for (fs::directory_iterator it(root, error), end; !error && it != end; it.increment(error))
        {
            const auto name = it->path().filename().string();
            if (!name.starts_with(prefix)) continue;
            const auto version = name.substr(prefix.size());
            if (!test_kit::reserved_version(version) || version == active || version == previous ||
                !plain_directory(it->path())) continue;
            std::error_code remove_error;
            fs::remove_all(it->path(), remove_error);
        }
    }

    std::string install_kit(test_kit::package& kit, const games::game_descriptor& game, const fs::path& install,
                            std::string_view launcher_version, const cancel_check& cancelled)
    {
        namespace paths = show23::input_paths;
        const parts::server_layout layout{game.server_files, game.server_script};
        if (kit.info.game != game.key || install.empty()) return "This test kit belongs to another game.";
        if (const auto error = parts::kit_base_error(install, kit.info.base, launcher_version, layout); !error.empty())
            return error;
        const auto base = parts::read_runtime(install, kit.info.base);
        const auto& server = base.manifests[parts::index(parts::id::server)];
        if (!server) return "The previous local server is unavailable.";

        const utils::named_mutex cache(kit_mutex(game.key));
        if (!cache.try_lock()) return "Another test kit operation is using this game.";
        const auto unlock = utils::finally([&] { cache.unlock(); });
        const auto root = paths::ensure_directory(kits_root());
        if (!root.directory || root.error != paths::path_error::none)
            return "Could not open the test kit cache.";
        std::uint64_t bytes{};
        for (const auto& part : kit.set.packages) bytes += part.size;
        if (!space_for(root.path, bytes, 0)) return "There is not enough disk space for this test kit.";
        const auto scratch = root.path / (".parts-" + unique_suffix());
        if (!CreateDirectoryW(paths::extended(scratch).c_str(), nullptr)) return "Could not prepare test kit files.";
        const auto clean = utils::finally([&] { std::error_code error; fs::remove_all(scratch, error); });
        std::array<fs::path, set_manifest::runtime_parts.size()> zips;
        if (!kit.copy_parts(scratch, zips, cancelled)) return "Could not copy the verified test kit files.";
        if (const auto error = assemble(root.path, kit.set, kit.set_json, zips, launcher_version, &kit, &*server, cancelled);
            !error.empty()) return error;
        const auto bundle = set_folder(root.path, game.key, kit.info.version);
        const auto result = cancelled && cancelled() ? "The test kit was canceled." :
            parts::change_runtime(bundle, install, launcher_version, layout, parts::runtime_change::update,
                                  kit.info.version, kit.info.base);
        prune_kits(install, game.key);
        return result;
    }

    fetch_result fetch(const games::game_descriptor& game, const offer& found, std::string_view launcher_version,
                       const progress_callback& progress, const cancel_check& cancelled, const fs::path& install,
                       const bool cache_only)
    {
        fetch_result result;
        const auto root = packages_root();
        const auto downloads = download_folder(root, game.key);
        std::error_code error;
        fs::create_directories(downloads, error);
        if (error || !plain_directory(root) || !plain_directory(downloads))
        {
            result.error = "Could not create the runtime package cache.";
            return result;
        }
        remove_temporaries(root, L"." + utils::string::convert(std::string(game.key)) + L"-");
        remove_temporaries(downloads, L".partial-");

        const auto& set = found.set;
        const auto keep = [&]
        {
            std::vector<std::string> versions{set.version};
            if (const auto active = install.empty() ? std::string{} : release_of(install); !active.empty())
                versions.push_back(active);
            prune(root, game.key, versions);
        };
        if (const auto target = set_folder(root, set.game, set.version); plain_directory(target))
        {
            const auto existing = read_limited(target / release_source::set_file, set_limit);
            std::string verification;
            if (existing == found.set_json && parts::verify_runtime(parts::read_runtime(target), launcher_version, verification))
            {
                result.bundle = target;
                keep();
                return result;
            }
        }

        // Cache hits and completed downloads are verified against the set's SHA-256.
        std::array<bool, set_manifest::runtime_parts.size()> held{};
        std::uint64_t total = 0, done = 0, disk_bytes = 0;
        for (std::size_t i = 0; i < set.packages.size(); ++i)
        {
            held[i] = cache_holds(root, game.key, set.packages[i]);
            if (held[i]) continue;
            const auto& package = set.packages[i];
            total += package.size;
            disk_bytes += checked_download::additional_disk_bytes(
                checked_download::staging_file(downloads, package.sha256), package.size);
        }
        if (total && cache_only)
        {
            result.error = "A verified runtime ZIP is missing from the cache.";
            return result;
        }
        if (total && !space_for(root, disk_bytes, 0))
        {
            result.error = "There is not enough disk space for the runtime download and 10% extra space.";
            return result;
        }
        std::array<fs::path, set_manifest::runtime_parts.size()> zips;
        for (std::size_t i = 0; i < set.packages.size(); ++i)
        {
            const auto& package = set.packages[i];
            zips[i] = cached_zip(root, game.key, package);
            if (held[i]) continue;
            if (cancelled && cancelled())
            {
                result.error = "The runtime download was cancelled.";
                return result;
            }
            std::string url;
            const auto* asset = allowed_asset(game, found.release, package.name, url);
            if (!asset || asset->size != package.size)
            {
                result.error = "The runtime set release is missing " + package.name + ".";
                return result;
            }
            const auto partial = checked_download::staging_file(downloads, package.sha256);
            const auto offset = done;
            const auto failure = checked_download::download_file(url, partial, package.size, package.sha256,
                [&](std::uint64_t now, std::uint64_t, double speed)
                {
                    if (now) cut("game-download");
                    if (progress) progress(offset + now, total, speed);
                }, cancelled);
            if (!failure.empty())
            {
                result.error = failure;
                return result;
            }
            cut("game-downloaded");
            if (!MoveFileExW(partial.c_str(), zips[i].c_str(), MOVEFILE_WRITE_THROUGH) && !cache_holds(root, game.key, package))
            {
                result.error = "Could not keep the downloaded " + package.name + ".";
                return result;
            }
            checked_download::forget_resume(partial);
            done += package.size;
            result.downloaded.push_back(package.name);
            utils::logger::write("runtime set: downloaded {} (SHA-256 {})", package.name, package.sha256);
        }

        result.error = assemble(root, set, found.set_json, zips, launcher_version);
        if (!result.error.empty()) return result;
        result.bundle = set_folder(root, set.game, set.version);
        keep();
        return result;
    }
}
