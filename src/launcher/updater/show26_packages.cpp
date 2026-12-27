#include "std_include.hpp"
#include "show26_packages.hpp"
#include "show26_sets.hpp"
#include "games/show26.hpp"
#include "tools/archive.hpp"
#include "versioned_update_files.hpp"

#include <utils/finally.hpp>
#include <utils/string.hpp>
#include <versions/records.hpp>
#include <set>
#include <sstream>

namespace show26_packages
{
    namespace
    {
        namespace paths = show23::input_paths;
        using release_channel::channel;
        constexpr std::string_view package_prefix = "show26-";

        std::string_view field(const rapidjson::Value& value)
        {
            return value.IsString() ? std::string_view(value.GetString(), value.GetStringLength()) : std::string_view{};
        }

        bool fields(const rapidjson::Value& value, std::initializer_list<std::string_view> keys)
        {
            if (!value.IsObject() || value.MemberCount() != keys.size()) return false;
            for (const auto key : keys)
            {
                unsigned count{};
                for (auto member = value.MemberBegin(); member != value.MemberEnd(); ++member)
                    if (key == field(member->name)) ++count;
                if (count != 1) return false;
            }
            return true;
        }

        fs::path zip_path(const fs::path& root, const manifest& set) { return digest_zip(download_folder(root), set.sha256); }

        bool has_run_data(const fs::path& package)
        {
            // Preparation and Play keep runs and saves below out. Keep an entire package if out
            // exists, including interrupted preparations and any unrecognised run layouts.
            const auto out = paths::inspect(package / "out", true);
            return out.present || out.error != paths::path_error::none;
        }

        bool package_inventory(const show26::package& runtime, std::set<fs::path>& files,
                               std::set<fs::path>& directories, const bool retiring)
        {
            const auto& package = runtime.root;
            files = {set_file, runtime.sums.lexically_relative(package)};
            std::istringstream sums(runtime.checksums);
            for (std::string line; std::getline(sums, line);)
            {
                if (line.ends_with('\r')) line.pop_back();
                if (line.size() < 67 || line[64] != ' ' || (line[65] != ' ' && line[65] != '*') ||
                    std::string_view(line).substr(0, 64).find_first_not_of("0123456789abcdefABCDEF") != line.npos ||
                    !versions::safe_relative(std::string_view(line).substr(66))) return false;
                const auto relative = utils::string::utf8_to_path(line.substr(66));
                files.insert(relative);
                for (auto parent = relative.parent_path(); !parent.empty(); parent = parent.parent_path())
                    directories.insert(parent);
            }
            std::error_code error;
            for (fs::recursive_directory_iterator it(package, error), end; !error && it != end; it.increment(error))
            {
                const auto attrs = GetFileAttributesW(paths::extended(it->path()).c_str());
                if (attrs == INVALID_FILE_ATTRIBUTES || attrs & FILE_ATTRIBUTE_REPARSE_POINT) return false;
                const auto relative = it->path().lexically_relative(package);
                if (retiring && (attrs & FILE_ATTRIBUTE_DIRECTORY) &&
                    (relative == "server/content/PPSA30630/cards" || relative == "server/content/PPSA30630/card-art" ||
                     relative == "server/__pycache__" || relative == "tools/__pycache__" || relative == "python/__pycache__"))
                {
                    it.disable_recursion_pending(); // Rebuildable catalogue, artwork and Python bytecode.
                    continue;
                }
                if (retiring && (attrs & FILE_ATTRIBUTE_DIRECTORY) &&
                    (relative == "server" || relative == "server/content" || relative == "server/content/PPSA30630")) continue;
                if (!(attrs & FILE_ATTRIBUTE_DIRECTORY ? directories : files).contains(relative)) return false;
            }
            return !error;
        }

        bool remove_pristine(const fs::path& package)
        {
            if (has_run_data(package)) return false;
            const auto runtime = show26::read_package(package);
            if (!runtime.error.empty() || !parse(versions::read_record(package / set_file, manifest_limit))) return false;
            std::set<fs::path> files, directories;
            if (!package_inventory(runtime, files, directories, false) || !show26::verify_package(runtime).empty()) return false;
            std::error_code error;
            // Remove only the inventory. A run that appears during the check stays put.
            for (const auto& file : files)
                if (!fs::remove(package / file, error) && error) return false;
            for (auto it = directories.rbegin(); it != directories.rend(); ++it)
                if (!fs::remove(package / *it, error) && error) return false;
            return fs::remove(package, error);
        }

        std::string version_of(const fs::path& path)
        {
            const auto name = utils::string::path_to_utf8(path.filename());
            if (!name.starts_with(package_prefix)) return {};
            const auto version = name.substr(package_prefix.size());
            return versions::valid_version(version) ? version : std::string{};
        }

        void prune(const fs::path& root, const fs::path& keep, const fs::path& active, const manifest& set)
        {
            std::set<std::string> hashes{set.sha256};
            std::error_code error;
            for (fs::directory_iterator it(root, error), end; !error && it != end; it.increment(error))
            {
                const auto version = version_of(it->path());
                if (version.empty() || !versions::plain_path(it->path())) continue;
                const auto package = it->path();
                if (keep == package || (!active.empty() && paths::contains(package, active) && paths::contains(active, package)))
                {
                    const auto record = cached(root, version);
                    if (!record) return;
                    hashes.insert(record->set.sha256);
                    continue;
                }
                remove_pristine(package);
            }
            if (error) return;
            for (fs::directory_iterator it(download_folder(root), error), end; !error && it != end; it.increment(error))
            {
                const auto name = utils::string::path_to_utf8(it->path().filename());
                if (name.size() != 68 || !name.ends_with(".zip") || hashes.contains(name.substr(0, 64)) ||
                    name.substr(0, 64).find_first_not_of("0123456789abcdef") != name.npos || !it->is_regular_file(error))
                    continue;
                std::error_code ignored;
                fs::remove(it->path(), ignored);
            }
        }

    }

    void clear_partial_downloads(const fs::path& root)
    {
        if (!versions::plain_path(root)) return;
        std::error_code error;
        for (fs::directory_iterator it(root, error), end; !error && it != end; it.increment(error))
        {
            const auto name = it->path().filename().native();
            const std::wstring_view prefix = L".partial-";
            if (!name.starts_with(prefix) || name.size() != prefix.size() + 16 ||
                name.find_first_not_of(L"0123456789abcdef", prefix.size()) != name.npos ||
                !versions::plain_path(it->path()) || !it->is_regular_file(error)) continue;
            std::error_code ignored;
            fs::remove(it->path(), ignored);
        }
    }

    fs::path digest_zip(const fs::path& directory, const std::string_view digest)
    {
        return directory / (std::string(digest) + ".zip");
    }

    fs::path download_folder(const fs::path& root) { return root / "show26-downloads"; }

    bool holds_zip(const fs::path& zip, const std::uint64_t size, const std::string_view digest)
    {
        const auto file = paths::inspect(zip, true, true);
        return file.error == paths::path_error::none && file.present && !file.directory &&
            file.links == 1 && file.length == size && paths::sha256(file) == digest;
    }

    std::string retain_zip(const fs::path& directory, const std::string_view expected, const std::uint64_t size,
                           const std::string& url, const progress& report, const download transport)
    {
        const auto stopped = [&] { return report.cancelled && report.cancelled(); };
        if (stopped()) return "cancelled";
        const auto cache = paths::ensure_directory(directory);
        if (!cache.directory || cache.error != paths::path_error::none) return "Could not create the package cache.";
        const auto zip = digest_zip(cache.path, expected);
        bool exists{};
        {
            const auto file = paths::inspect(zip, true, true);
            if (file.error != paths::path_error::none || (file.present && (file.directory || file.links != 1)))
                return "The cached ZIP location is unsafe.";
            exists = file.present;
            if (exists && file.length == size && paths::sha256(file) == expected) return {};
        }
        std::error_code error;
        if (exists && !fs::remove(zip, error)) return "Could not remove a damaged cached ZIP.";
        const auto partial = checked_download::staging_file(cache.path, expected);
        const auto free = paths::free_space(cache.path);
        if (!free || !versioned_update_files::has_space(*free, checked_download::additional_disk_bytes(partial, size), 0))
            return "There is not enough free disk space for the package ZIP and 10% extra space.";
        if (!transport) return "No download transport is available for the package ZIP.";
        if (auto failure = transport(url, partial, size, expected, report.bytes, report.cancelled, report.verifying);
            !failure.empty()) return failure;
        if (stopped()) return "cancelled";
        if (!paths::move_finished(paths::extended(partial), paths::extended(zip), report.cancelled))
            return stopped() ? "cancelled" : "Could not publish the verified package ZIP.";
        checked_download::forget_resume(partial);
        return {};
    }

    std::string_view index_for(const release_channel::release& release, const bool multipart)
    {
        if (multipart && release.find(show26_sets::index)) return show26_sets::index;
        if (multipart && release.find(show26_sets::index_v3)) return show26_sets::index_v3;
        return release.find(set_file) ? set_file : "";
    }

    std::optional<release_channel::release> choose(const std::vector<release_channel::release>& releases,
        const channel selected, const bool multipart)
    {
        std::optional<release_channel::release> chosen;
        for (const auto& candidate : releases)
        {
            if (candidate.draft || candidate.tag != "v" + candidate.version ||
                (selected == channel::stable && (candidate.prerelease || release_channel::is_prerelease(candidate.version))) ||
                index_for(candidate, multipart).empty()) continue;
            if (!chosen || release_channel::compare(candidate.version, chosen->version) > 0) chosen = candidate;
        }
        return chosen;
    }

    std::optional<manifest> parse(const std::string_view json)
    {
        if (json.empty() || json.size() > manifest_limit || json.find('\0') != json.npos) return {};
        rapidjson::Document doc;
        doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(json.data(), json.size());
        if (doc.HasParseError() || !fields(doc, {"schema", "game", "version", "channel", "min_launcher", "package"}) ||
            !doc["schema"].IsUint() || doc["schema"].GetUint() != 1 || field(doc["game"]) != show26::key)
            return {};
        const auto version = field(doc["version"]);
        const auto minimum = field(doc["min_launcher"]);
        const auto track = field(doc["channel"]);
        const auto& package = doc["package"];
        if (!versions::valid_version(version) || !release_channel::is_version(minimum) ||
            (track != "stable" && track != "beta") || !fields(package, {"name", "size", "sha256"}))
            return {};
        const auto name = field(package["name"]);
        const auto hash = field(package["sha256"]);
        constexpr auto max_zip = 8ull * 1024 * 1024 * 1024;
        if (name.size() <= 4 || name.size() > 128 || name.front() == '.' || !name.ends_with(".zip") ||
            name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._+-") != name.npos ||
            !paths::component_from_utf8(name) || !package["size"].IsUint64() || !package["size"].GetUint64() ||
            package["size"].GetUint64() > max_zip || hash.size() != 64 ||
            hash.find_first_not_of("0123456789abcdef") != hash.npos)
            return {};
        return manifest{std::string(version), std::string(minimum), std::string(name), std::string(hash),
                        release_channel::parse_channel(track), package["size"].GetUint64()};
    }

    std::string offer_error(const manifest& set, const release_channel::release& release, const channel selected,
                            const std::string_view launcher, std::string* const needs_launcher)
    {
        if (needs_launcher) needs_launcher->clear();
        if (set.version != release.version || (set.channel == channel::beta) != release.prerelease)
            return "show26-set.json does not match the release tag and pre-release flag.";
        if (selected == channel::stable && set.channel == channel::beta)
            return "Stable does not install pre-releases.";
        if (!release_channel::is_version(launcher) || release_channel::compare(launcher, set.min_launcher) < 0)
        {
            if (needs_launcher) *needs_launcher = set.min_launcher;
            return "This Show 26 package requires launcher " + set.min_launcher + " or newer.";
        }
        const auto* asset = release.find(set.name);
        if (!asset || asset->size != set.size)
            return "The release ZIP is missing or its size differs from show26-set.json.";
        return {};
    }

    fs::path folder(const fs::path& root, std::string_view version)
    {
        return root / (std::string(package_prefix) + std::string(version));
    }

    std::optional<cached_package> cached(const fs::path& root, const std::string_view version)
    {
        if (!versions::valid_version(version)) return {};
        const auto target = paths::inspect(folder(root, version));
        if (target.error != paths::path_error::none || !target.directory) return {};
        auto set = parse(versions::read_record(target.path / set_file, manifest_limit));
        if (!set || set->version != version) return {};
        auto runtime = show26::read_package(target.path);
        if (!runtime.error.empty() || runtime.version != version) return {};
        return cached_package{std::move(*set), std::move(runtime.fingerprint), runtime.carry_over};
    }

    std::optional<cached_package> newest(const fs::path& root, const channel selected, const std::string_view launcher)
    {
        const auto directory = paths::inspect(root);
        if (directory.error != paths::path_error::none || !directory.directory) return {};
        std::optional<cached_package> newest;
        std::error_code error;
        for (fs::directory_iterator it(directory.path, error), end; !error && it != end; it.increment(error))
        {
            auto package = cached(root, version_of(it->path()));
            if (!package || (selected == channel::stable && package->set.channel == channel::beta) ||
                release_channel::compare(launcher, package->set.min_launcher) < 0) continue;
            if (!newest || release_channel::compare(package->set.version, newest->set.version) > 0)
                newest = std::move(package);
        }
        return newest;
    }

    std::uint64_t missing_bytes(const fs::path& root, const manifest& set)
    {
        const auto file = paths::inspect(zip_path(root, set));
        return file.error == paths::path_error::none && file.present && !file.directory &&
            file.links == 1 && file.length == set.size ? 0 : set.size;
    }

    bool retirable(const fs::path& root, const std::string_view version)
    {
        if (!cached(root, version)) return false;
        const auto runtime = show26::read_package(folder(root, version));
        std::set<fs::path> files, directories;
        return runtime.error.empty() && package_inventory(runtime, files, directories, true);
    }

    bool prune_downloads(const fs::path& root)
    {
        const auto directory = paths::inspect(download_folder(root), true);
        if (directory.error != paths::path_error::none) return false;
        if (!directory.present) return true;
        if (!directory.directory) return false;
        std::error_code error;
        std::set<std::string> kept;
        for (fs::directory_iterator entry(root, error), end; !error && entry != end; entry.increment(error))
        {
            const auto other = version_of(entry->path());
            if (other.empty()) continue;
            const auto retained = cached(root, other);
            if (!retained) return false;
            kept.insert(retained->set.sha256);
        }
        if (error) return false;
        bool complete = true;
        for (fs::directory_iterator entry(directory.path, error), end; !error && entry != end; entry.increment(error))
        {
            const auto name = utils::string::path_to_utf8(entry->path().filename());
            if (name.size() != 68 || !name.ends_with(".zip") || kept.contains(name.substr(0, 64)) ||
                name.substr(0, 64).find_first_not_of("0123456789abcdef") != name.npos) continue;
            const auto path = paths::extended(entry->path());
            const auto attrs = GetFileAttributesW(path.c_str());
            if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
                !DeleteFileW(path.c_str())) complete = false;
        }
        return complete && !error;
    }

    result fetch(const fs::path& root, const offer& offered, const bool offline, const fs::path& active,
                 const progress& report, const download transport)
    {
        const auto& set = offered.set;
        const auto stopped = [&] { return report.cancelled && report.cancelled(); };
        const auto verify = [&] { if (report.verifying) report.verifying(); };
        if (stopped()) return {{}, "cancelled"};
        const auto target = folder(root, set.version);
        if (const auto previous = cached(root, set.version); previous && previous->set.sha256 == set.sha256)
        {
            verify();
            const auto runtime = show26::read_package(target);
            if (show26::verify_package(runtime).empty() && !stopped()) return {target, {}};
        }
        if (offline) return {{}, "No verified Show 26 package is available offline."};
        if (stopped()) return {{}, "cancelled"};
        clear_partial_downloads(download_folder(root));
        const auto zip = zip_path(root, set);
        if (auto failure = retain_zip(download_folder(root), set.sha256, set.size, offered.url, report, transport); !failure.empty())
            return {{}, std::move(failure)};
        verify();
        const auto stage = root / (".show26-stage-" + versions::request_id());
        archive::zip_limits limits;
        limits.reserve_bytes = 0;
        limits.reserve_percent = 10;
        if (auto failure = archive::extract_zip(zip, stage, limits, "Show 26 ZIP", report.cancelled); !failure.empty())
            return {{}, std::move(failure)};
        auto clean = utils::finally([&] { std::error_code ignored; fs::remove_all(stage, ignored); });
        if (has_run_data(stage)) return {{}, "The Show 26 ZIP contains a reserved run directory."};
        const auto runtime = show26::read_package(stage);
        if (!runtime.error.empty()) return {{}, runtime.error};
        if (runtime.version != set.version) return {{}, "The Show 26 package version differs from show26-set.json."};
        if (auto failure = show26::verify_package(runtime); !failure.empty()) return {{}, std::move(failure)};
        {
            const auto record = archive::create_output(stage, set_file);
            if (!record.file || !record.write(offered.json.data(), offered.json.size()))
                return {{}, "Could not write the Show 26 cache record."};
        }
        if (stopped()) return {{}, "cancelled"};
        bool replace{};
        {
            const auto older = paths::inspect(target, true);
            if (older.error != paths::path_error::none || (older.present && !older.directory))
                return {{}, "The Show 26 package location is unsafe."};
            replace = older.present;
        }
        if (replace)
        {
            if ((!active.empty() && paths::contains(target, active)) || !remove_pristine(target))
                return {{}, "This Show 26 package may contain run data or modified files and cannot be replaced in place."};
        }
        if (!paths::move_finished(paths::extended(stage), paths::extended(target), report.cancelled))
            return {{}, stopped() ? "cancelled" : "Could not publish the verified Show 26 package."};
        clean.cancel();
        prune(root, target, active, set);
        return {target, {}};
    }
}
