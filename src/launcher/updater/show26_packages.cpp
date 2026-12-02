#include "std_include.hpp"
#include "show26_packages.hpp"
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

        fs::path downloads(const fs::path& root) { return root / "show26-downloads"; }
        fs::path zip_path(const fs::path& root, const manifest& set) { return downloads(root) / (set.sha256 + ".zip"); }

        bool has_run_data(const fs::path& package)
        {
            // Preparation and Play keep runs and saves below out. Keep an entire package if out
            // exists, including interrupted preparations and any unrecognised run layouts.
            const auto out = paths::inspect(package / "out", true);
            return out.present || out.error != paths::path_error::none;
        }

        bool remove_pristine(const fs::path& package)
        {
            if (has_run_data(package)) return false;
            const auto runtime = show26::read_package(package);
            if (!runtime.error.empty() || !parse(versions::read_record(package / set_file, manifest_limit))) return false;
            std::set<fs::path> files{set_file, runtime.sums.lexically_relative(runtime.root)}, directories;
            std::istringstream sums(runtime.checksums);
            for (std::string line; std::getline(sums, line);)
            {
                if (line.ends_with('\r')) line.pop_back();
                if (line.size() < 67 || !versions::safe_relative(std::string_view(line).substr(66))) return false;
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
                if (!(attrs & FILE_ATTRIBUTE_DIRECTORY ? directories : files).contains(relative)) return false;
            }
            if (error || !show26::verify_package(runtime).empty()) return false;
            // Remove only the inventory, never a whole directory tree. A run that appears during
            // the check cannot be removed by this loop, and a nonempty directory will stay put.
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
            for (fs::directory_iterator it(downloads(root), error), end; !error && it != end; it.increment(error))
            {
                const auto name = utils::string::path_to_utf8(it->path().filename());
                if (name.size() != 68 || !name.ends_with(".zip") || hashes.contains(name.substr(0, 64)) ||
                    name.substr(0, 64).find_first_not_of("0123456789abcdef") != name.npos || !it->is_regular_file(error))
                    continue;
                std::error_code ignored;
                fs::remove(it->path(), ignored);
            }
        }

        void clear_partial_downloads(const fs::path& root)
        {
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
                            const std::string_view launcher)
    {
        if (set.version != release.version || (set.channel == channel::beta) != release.prerelease)
            return "show26-set.json does not match the release tag and pre-release flag.";
        if (selected == channel::stable && set.channel == channel::beta)
            return "Stable does not install pre-releases.";
        if (!release_channel::is_version(launcher) || release_channel::compare(launcher, set.min_launcher) < 0)
            return "This Show 26 package requires launcher " + set.min_launcher + " or newer.";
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

    std::uint64_t kept_bytes(const fs::path& root)
    {
        const auto directory = paths::inspect(root);
        if (directory.error != paths::path_error::none || !directory.directory) return 0;
        std::uint64_t bytes{};
        std::error_code error;
        for (fs::directory_iterator it(directory.path, error), end; !error && it != end; it.increment(error))
        {
            if (version_of(it->path()).empty() && it->path().filename() != "show26-downloads") continue;
            const auto top = paths::inspect(it->path());
            if (!top.directory || top.error != paths::path_error::none) continue;
            std::error_code walk_error;
            for (fs::recursive_directory_iterator file(top.path, walk_error), stop; !walk_error && file != stop;
                file.increment(walk_error))
            {
                const auto attrs = GetFileAttributesW(paths::extended(file->path()).c_str());
                if (attrs == INVALID_FILE_ATTRIBUTES || attrs & FILE_ATTRIBUTE_REPARSE_POINT)
                {
                    file.disable_recursion_pending();
                    continue;
                }
                if (attrs & FILE_ATTRIBUTE_DIRECTORY) continue;
                std::error_code size_error;
                const auto size = file->file_size(size_error);
                if (!size_error && size <= UINT64_MAX - bytes) bytes += size;
            }
        }
        return bytes;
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
        const auto cache = paths::ensure_directory(downloads(root));
        if (!cache.directory || cache.error != paths::path_error::none) return {{}, "Could not create the Show 26 package cache."};
        clear_partial_downloads(cache.path);
        const auto zip = zip_path(root, set);
        bool verified_zip{};
        bool zip_exists{};
        {
            const auto file = paths::inspect(zip, true, true);
            if (file.error != paths::path_error::none || (file.present && (file.directory || file.links != 1)))
                return {{}, "The cached Show 26 ZIP location is unsafe."};
            zip_exists = file.present;
            verified_zip = file.present && file.length == set.size && paths::sha256(file) == set.sha256;
        }
        std::error_code error;
        if (!verified_zip)
        {
            if (zip_exists && !fs::remove(zip, error)) return {{}, "Could not remove a damaged cached Show 26 ZIP."};
            const auto free = paths::free_space(cache.path);
            if (!free || !versioned_update_files::has_space(*free, set.size, 0))
                return {{}, "There is not enough free disk space for the Show 26 ZIP and 10% extra space."};
            const auto partial = cache.path / (".partial-" + versions::request_id());
            auto clean = utils::finally([&] { std::error_code ignored; fs::remove(partial, ignored); });
            std::string digest;
            if (auto failure = transport(offered.url, partial, set.size, report.bytes, report.cancelled, digest);
                !failure.empty()) return {{}, std::move(failure)};
            verify();
            if (digest != set.sha256) return {{}, "The Show 26 ZIP SHA-256 does not match show26-set.json."};
            if (stopped()) return {{}, "cancelled"};
            if (!MoveFileExW(paths::extended(partial).c_str(), paths::extended(zip).c_str(), MOVEFILE_WRITE_THROUGH))
                return {{}, "Could not publish the verified Show 26 ZIP."};
        }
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
        if (!MoveFileExW(paths::extended(stage).c_str(), paths::extended(target).c_str(), MOVEFILE_WRITE_THROUGH))
            return {{}, "Could not publish the verified Show 26 package."};
        clean.cancel();
        prune(root, target, active, set);
        return {target, {}};
    }
}
