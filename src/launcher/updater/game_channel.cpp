#include "std_include.hpp"
#include "game_channel.hpp"
#include "part_store.hpp"
#include "release_source.hpp"
#include "games/game.hpp"
#include "versioned_update_files.hpp"
#include "tools/checked_download.hpp"

#include <versions/update_fixture.hpp>
#include <utils/cryptography.hpp>
#include <utils/finally.hpp>
#include <utils/http.hpp>
#include <utils/io.hpp>
#include <utils/logger.hpp>
#include <utils/properties.hpp>
#include <utils/string.hpp>

#include <miniz.h>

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
                !(attributes & FILE_ATTRIBUTE_REPARSE_POINT);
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

        struct zip_reader
        {
            FILE* file{};
            mz_zip_archive zip{};
            bool opened{};

            ~zip_reader()
            {
                if (opened) mz_zip_reader_end(&zip);
                if (file) fclose(file);
            }
        };

        struct sink
        {
            std::ofstream stream;
            std::uint64_t remaining;
            utils::cryptography::sha256::stream hash;
        };

        size_t write_entry(void* opaque, mz_uint64, const void* data, size_t size)
        {
            auto& output = *static_cast<sink*>(opaque);
            if (size > output.remaining) return 0;
            output.stream.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
            output.hash.update(data, size);
            output.remaining -= size;
            return output.stream ? size : 0;
        }

        // The bytes a part ZIP expands to, from its central directory (nullopt: not a readable ZIP).
        std::optional<std::uint64_t> expanded_size(const fs::path& zip_path)
        {
            std::error_code error;
            const auto size = fs::file_size(zip_path, error);
            zip_reader reader;
            if (error || _wfopen_s(&reader.file, zip_path.c_str(), L"rb") != 0 || !reader.file) return std::nullopt;
            reader.opened = mz_zip_reader_init_cfile(&reader.zip, reader.file, size, 0);
            if (!reader.opened) return std::nullopt;
            std::uint64_t total = 0;
            for (mz_uint index = 0, count = mz_zip_reader_get_num_files(&reader.zip); index < count; ++index)
            {
                mz_zip_archive_file_stat info{};
                if (!mz_zip_reader_file_stat(&reader.zip, index, &info) ||
                    info.m_uncomp_size > (std::numeric_limits<std::uint64_t>::max)() - total) return std::nullopt;
                total += info.m_uncomp_size;
            }
            return total;
        }

        // Extracts one part ZIP into `folder` and lists its files in ZIP order. The names are checked
        // with the part manifest rules before anything is written.
        std::string extract_part(const fs::path& zip_path, const fs::path& folder, const set_manifest::manifest& set,
                                 parts::id part, std::vector<parts::file>& files)
        {
            std::error_code error;
            const auto size = fs::file_size(zip_path, error);
            zip_reader reader;
            if (error || _wfopen_s(&reader.file, zip_path.c_str(), L"rb") != 0 || !reader.file)
                return "Could not open a runtime package.";
            reader.opened = mz_zip_reader_init_cfile(&reader.zip, reader.file, size, 0);
            if (!reader.opened) return "A runtime package is not a valid ZIP.";

            struct entry { mz_uint index; std::string name; std::uint64_t size; };
            std::vector<entry> entries;
            const auto count = mz_zip_reader_get_num_files(&reader.zip);
            for (mz_uint index = 0; index < count; ++index)
            {
                mz_zip_archive_file_stat info{};
                if (!mz_zip_reader_file_stat(&reader.zip, index, &info)) return "A runtime package has a damaged entry.";
                const std::string_view name(info.m_filename);
                if (mz_zip_reader_get_filename(&reader.zip, index, nullptr, 0) != name.size() + 1)
                    return "A runtime package has an invalid entry name.";
                const auto unix_type = (info.m_external_attr >> 16) & 0170000u;
                if ((info.m_version_made_by >> 8) == 3 && unix_type != 0 && unix_type != (info.m_is_directory ? 0040000u : 0100000u))
                    return "A runtime package contains a link or special file.";
                if (info.m_is_directory) continue;
                entries.push_back({index, std::string(name), info.m_uncomp_size});
            }
            files.clear();
            for (const auto& item : entries) files.push_back({item.name, item.size, std::string(64, '0')});
            std::string parse_error;
            if (!parts::parse(set_manifest::part_manifest_json(set, part, files), parse_error))
                return "A runtime package holds an unsafe file list: " + parse_error;

            for (std::size_t i = 0; i < entries.size(); ++i)
            {
                const auto target = folder / fs::path(entries[i].name).make_preferred();
                fs::create_directories(target.parent_path(), error);
                std::error_code ignored;
                if (error || fs::exists(fs::symlink_status(target, ignored))) return "Could not create " + entries[i].name + ".";
                sink output{std::ofstream(target, std::ios::binary), entries[i].size, {}};
                if (!output.stream || !mz_zip_reader_extract_to_callback(&reader.zip, entries[i].index, write_entry, &output, 0) ||
                    output.remaining || !output.stream.flush())
                    return "Could not extract " + entries[i].name + " from a runtime package.";
                files[i].sha256 = output.hash.finish_hex();
            }
            return {};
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
            if (!result || result->code != CURLE_OK || result->response_code != 200) return std::nullopt;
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

    std::string release_of(const fs::path& folder)
    {
        const auto runtime = parts::read_runtime(folder);
        return runtime.error.empty() && !runtime.root.empty() ? runtime.root.filename().string() : std::string{};
    }

    fs::path select_bundle(const fs::path& root, std::string_view game, const fs::path& launcher_bundle,
                           std::string_view release)
    {
        auto best = launcher_bundle;
        auto best_version = release_of(launcher_bundle);
        if (!release.empty() && best_version == release) return best;
        if (!release.empty()) best.clear();
        const auto prefix = std::string(game) + "-";
        std::error_code error;
        if (!plain_directory(root)) return best;
        for (fs::directory_iterator entry(root, error), end; !error && entry != end; entry.increment(error))
        {
            const auto name = entry->path().filename().string();
            if (!name.starts_with(prefix)) continue;
            const auto version = name.substr(prefix.size());
            if (!parts::is_version(version) || !plain_directory(entry->path())) continue;
            if (release_of(entry->path()) != version) continue;
            if (!release.empty())
            {
                if (version == release) return entry->path();
                continue;
            }
            if (best_version.empty() || release_channel::compare(version, best_version) > 0)
            {
                best = entry->path();
                best_version = version;
            }
        }
        return best;
    }

    fs::path select_bundle(const games::game_descriptor& game, const fs::path& launcher_bundle)
    {
        return select_bundle(packages_root(), game.key, launcher_bundle);
    }

    parts::runtime_check inspect(const games::game_descriptor& game, const fs::path& launcher_bundle,
                                 const fs::path& install, std::string_view launcher_version)
    {
        const auto newest = select_bundle(game, launcher_bundle);
        auto status = parts::inspect_bundled_runtime(newest, install, launcher_version);
        if (status.ready || status.fresh || status.repairable) return status;
        const auto active = release_of(install);
        const auto matching = active.empty() ? fs::path{} : select_bundle(packages_root(), game.key, launcher_bundle, active);
        if (matching.empty() || matching == newest) return status;
        auto repair = parts::inspect_bundled_runtime(matching, install, launcher_version);
        return repair.repairable ? repair : status;
    }

    fs::path repair_bundle(const games::game_descriptor& game, const fs::path& launcher_bundle, const fs::path& install)
    {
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
        if (auto error = set_manifest::offer_error(*set, game.key, release.version, release.prerelease, launcher_version, selected);
            !error.empty())
        {
            result.error = std::move(error);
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
                         const std::array<fs::path, set_manifest::runtime_parts.size()>& zips, std::string_view launcher_version)
    {
        const auto target = set_folder(root, set.game, set.version);
        std::error_code error;
        if (plain_directory(target))
        {
            const auto existing = read_limited(target / release_source::set_file, set_limit);
            std::string verification;
            if (existing == set_json && parts::verify_runtime(parts::read_runtime(target), launcher_version, verification)) return {};
            utils::logger::write("runtime set: replacing the assembled {} ({})", set.version, verification);
            fs::remove_all(target, error);
            if (error) return "Could not replace an earlier copy of runtime set " + set.version + ".";
        }

        std::uint64_t expanded = 0;
        for (const auto& zip : zips)
        {
            const auto size = expanded_size(zip);
            if (!size || *size > (std::numeric_limits<std::uint64_t>::max)() - expanded) return "A runtime package is not a valid ZIP.";
            expanded += *size;
        }
        if (!space_for(root, 0, expanded)) return "There is not enough disk space to unpack the runtime and 10% extra space.";

        const auto stage = root / (L"." + utils::string::convert(std::string(set.game)) + L"-" + utils::string::convert(unique_suffix()));
        if (!fs::create_directories(stage, error) || error) return "Could not create a runtime set staging folder.";
        auto clean = utils::finally([&]
        {
            std::error_code ignored;
            fs::remove_all(stage, ignored);
        });
        const parts::installed_runtime layout{stage / "runtime" / set.version, {}, {}};
        for (std::size_t i = 0; i < set.packages.size(); ++i)
        {
            const auto part = set_manifest::runtime_parts[i];
            std::vector<parts::file> files;
            if (auto failure = extract_part(zips[i], parts::component_folder(layout, part), set, part, files); !failure.empty())
                return failure;
            const auto json = set_manifest::part_manifest_json(set, part, files);
            std::string parse_error;
            if (!parts::parse(json, parse_error)) return "An assembled part manifest is invalid: " + parse_error;
            const auto manifests = stage / "manifests" / set.version;
            fs::create_directories(manifests, error);
            if (error || !utils::io::write_file(manifests / (std::string(parts::name(part)) + ".json"), json))
                return "Could not write an assembled part manifest.";
        }
        if (!utils::io::write_file(stage / "manifests" / "runtime.txt", set.version + "\n") ||
            !utils::io::write_file(stage / release_source::set_file, std::string(set_json)))
            return "Could not write the assembled runtime set records.";

        std::string verification;
        if (!parts::verify_runtime(parts::read_runtime(stage), launcher_version, verification))
            return "The assembled runtime set failed verification: " + verification;
        cut("game-before-publish");
        if (!MoveFileExW(stage.c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH))
            return "Could not publish the assembled runtime set.";
        clean.cancel();
        cut("game-after-publish");
        utils::logger::write("runtime set: assembled {} {}", set.game, set.version);
        return {};
    }

    fetch_result fetch(const games::game_descriptor& game, const offer& found, std::string_view launcher_version,
                       const progress_callback& progress, const cancel_check& cancelled, const fs::path& install)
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

        // Each cached ZIP is hashed once here; a download is hashed while it is written.
        std::array<bool, set_manifest::runtime_parts.size()> held{};
        std::uint64_t total = 0, done = 0;
        for (std::size_t i = 0; i < set.packages.size(); ++i)
        {
            held[i] = cache_holds(root, game.key, set.packages[i]);
            if (!held[i]) total += set.packages[i].size;
        }
        if (total && !space_for(root, total, 0))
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
            const auto partial = downloads / (".partial-" + package.sha256 + "-" + unique_suffix());
            auto discard = utils::finally([&]
            {
                std::error_code ignored;
                fs::remove(partial, ignored);
            });
            std::string actual;
            const auto offset = done;
            const auto failure = checked_download::download_file(url, partial, package.size,
                [&](std::uint64_t now, std::uint64_t)
                {
                    if (now) cut("game-download");
                    if (progress) progress(offset + now, total);
                }, cancelled ? cancelled : cancel_check([] { return false; }), actual);
            if (!failure.empty())
            {
                result.error = failure;
                return result;
            }
            if (actual != package.sha256)
            {
                result.error = package.name + " does not match the SHA-256 in set.json.";
                return result;
            }
            cut("game-downloaded");
            if (!MoveFileExW(partial.c_str(), zips[i].c_str(), MOVEFILE_WRITE_THROUGH) && !cache_holds(root, game.key, package))
            {
                result.error = "Could not keep the downloaded " + package.name + ".";
                return result;
            }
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
