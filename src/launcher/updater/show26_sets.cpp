#include "std_include.hpp"
#include "show26_sets.hpp"
#include "games/show26.hpp"
#include "runtime_archive.hpp"
#include "part_manifest.hpp"
#include "versioned_update_files.hpp"

#include <map>
#include <set>
#include <utils/finally.hpp>
#include <utils/string.hpp>
#include <versions/records.hpp>

namespace show26_sets
{
    namespace
    {
        namespace paths = show23::input_paths;
        using release_channel::channel;
        constexpr std::array roles{"runtime", "server", "tools", "python", "content"};
        constexpr std::uint64_t gib = 1024ull * 1024 * 1024;
        constexpr std::array required{"python/python.exe", "tools/prepare26.py", "tools/play26.py",
            "runtime/tools/cert_write.exe", "runtime/tools/gen_key.exe", "runtime/relinker.exe", "server/olserver.py"};

        fs::path root(const fs::path& packages) { return packages / "show26-sets"; }
        fs::path zip(const fs::path& packages, const part& row)
        {
            return show26_packages::digest_zip(download_folder(packages), row.sha256);
        }

        std::string_view string(const rapidjson::Value& item)
        {
            return item.IsString() ? std::string_view(item.GetString(), item.GetStringLength()) : std::string_view{};
        }

        bool keys(const rapidjson::Value& item, const std::initializer_list<std::string_view> names)
        {
            return item.IsObject() && item.MemberCount() == names.size() &&
                std::ranges::all_of(names, [&](std::string_view name)
                {
                    return std::count_if(item.MemberBegin(), item.MemberEnd(), [&](const auto& member)
                    {
                        return string(member.name) == name;
                    }) == 1;
                });
        }

        bool sha256(const std::string_view digest)
        {
            return digest.size() == 64 && digest.find_first_not_of("0123456789abcdef") == digest.npos;
        }

        bool safe_path(std::string_view name)
        {
            for (;;)
            {
                const auto slash = name.find('/');
                const auto piece = name.substr(0, slash);
                if (piece.empty() || piece.size() > 255 || piece.front() == ' ' ||
                    piece.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-.+ ") != piece.npos ||
                    !paths::component_from_utf8(piece)) return false;
                if (slash == name.npos) return true;
                name.remove_prefix(slash + 1);
            }
        }

        bool flat(std::string_view file, std::string_view prefix, std::initializer_list<std::string_view> extensions = {})
        {
            return file.starts_with(prefix) && file.size() > prefix.size() &&
                file.find('/', prefix.size()) == file.npos && (extensions.size() == 0 ||
                    std::ranges::any_of(extensions, [&](auto ext) { return file.ends_with(ext); }));
        }

        std::string descriptor(std::string_view version)
        {
            return std::string(R"({
  "carry_over": 1,
  "format": 1,
  "play": "tools/play26.py",
  "prepare": "tools/prepare26.py",
  "python": "python/python.exe",
  "sums": "SHA256SUMS.txt",
  "tools": {
    "certgen": {
      "cert_write": "runtime/tools/cert_write.exe",
      "gen_key": "runtime/tools/gen_key.exe"
    }
  },
  "version": ")") + std::string(version) + "\"\n}\n";
        }

        bool verified(const fs::path& package, const manifest& set, const std::string_view json)
        {
            if (set.filename == index_v3)
            {
                const auto original = paths::inspect(package / index, true);
                if (original.error != paths::path_error::none || original.present) return false;
            }
            if (versions::read_record(package / set.filename, show26_packages::manifest_limit) != json ||
                versions::read_record(package / "show26-package.json") != descriptor(set.version)) return false;
            const auto runtime = show26::read_package(package);
            return runtime.version == set.version && show26::verify_package(runtime,
                {package / "runtime/relinker.exe", package / "runtime/tools/cert_write.exe",
                 package / "runtime/tools/gen_key.exe", package / "server/olserver.py"}).empty();
        }
    }

    std::optional<manifest> parse(const std::string_view json, const std::string_view filename)
    {
        if (json.empty() || json.size() > show26_packages::manifest_limit || json.find('\0') != json.npos) return {};
        rapidjson::Document doc;
        doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(json.data(), json.size());
        if (doc.HasParseError() || !keys(doc, {"schema", "game", "version", "channel", "min_launcher", "parts"}) ||
            !doc["schema"].IsUint() || string(doc["game"]) != "show26" ||
            !versions::valid_version(string(doc["version"])) ||
            !doc["parts"].IsArray() || doc["parts"].Size() < 4 || doc["parts"].Size() > roles.size()) return {};
        const auto schema = doc["schema"].GetUint();
        const auto minimum = string(doc["min_launcher"]);
        if (filename == index)
        {
            if (schema != 2 || minimum != minimum_launcher) return {};
        }
        else if (filename != index_v3 || schema != 3 || !parts::is_version(minimum)) return {};
        const auto version = string(doc["version"]);
        const auto selected = string(doc["channel"]);
        if ((selected != "stable" && selected != "beta") ||
            (selected == "stable" && release_channel::is_prerelease(version))) return {};
        manifest result{std::string(version), release_channel::parse_channel(selected), {},
            std::string(minimum), std::string(filename)};
        for (const auto& item : doc["parts"].GetArray())
        {
            const auto at = result.parts.size();
            if (!keys(item, {"part", "version", "name", "size", "sha256"}) || string(item["part"]) != roles[at])
                return {};
            const auto changed = string(item["version"]);
            const auto name = string(item["name"]);
            const auto hash = string(item["sha256"]);
            if (!versions::valid_version(changed) || release_channel::compare(changed, version) > 0 ||
                name != std::format("show26-{}-{}.zip", roles[at], changed) || !sha256(hash) ||
                !item["size"].IsUint64() || item["size"].GetUint64() == 0 || item["size"].GetUint64() > 8 * gib)
                return {};
            result.parts.push_back({static_cast<role>(at), std::string(changed), std::string(name), std::string(hash),
                item["size"].GetUint64()});
        }
        return result;
    }

    bool allowed(const role kind, const std::string_view name)
    {
        if (!safe_path(name)) return false;
        switch (kind)
        {
        case role::runtime:
            return name == "runtime/relinker.exe" || flat(name, "runtime/libs/", {".prx", ".dll"}) ||
                name.starts_with("licenses/runtime/") || name.starts_with("licenses/ffmpeg/") ||
                name.starts_with("licenses/toolchain/");
        case role::server:
            return flat(name, "server/", {".py", ".csv", ".xml"});
        case role::tools:
            return name == "README.md" || name == "licenses/MIT.txt" ||
                flat(name, "tools/", {".py"}) || flat(name, "patches/", {".json"}) ||
                name == "runtime/tools/launch.py" || name == "runtime/tools/unwrap_self.py" ||
                name == "runtime/tools/pad_input.py" || name == "runtime/tools/gen_key.exe" ||
                name == "runtime/tools/cert_write.exe";
        case role::python:
            if (flat(name, "python/") || name.starts_with("python-packages/PIL/") ||
                name.starts_with("python-packages/pillow.libs/")) return true;
            if (name.starts_with("python-packages/pillow-"))
            {
                auto directory = name.substr(std::string_view("python-packages/pillow-").size());
                const auto separator = directory.find('/');
                directory = directory.substr(0, separator);
                constexpr std::string_view suffix = ".dist-info";
                if (separator == name.npos || !directory.ends_with(suffix) || directory.size() <= suffix.size()) return false;
                directory.remove_suffix(suffix.size());
                return directory.front() != '.' && directory.back() != '.' && directory.find("..") == directory.npos &&
                    directory.find_first_not_of("0123456789.") == directory.npos;
            }
            return false;
        case role::content:
            return name.starts_with("content/PPSA30630/");
        }
        return false;
    }

    std::string activation_error(const manifest& set, const std::string_view launcher, const std::string_view active)
    {
        if (set.version == active) return {};
        if (!versions::valid_version(launcher) || release_channel::compare(launcher, set.min_launcher) < 0)
            return "This Show 26 set requires launcher " + set.min_launcher + " or newer.";
        return {};
    }

    std::string offer_error(const manifest& set, const release_channel::release& release,
                            const channel selected, const std::string_view launcher, std::string* const needs_launcher)
    {
        if (needs_launcher) needs_launcher->clear();
        if (release.tag != "v" + set.version || release.version != set.version ||
            release.prerelease != (set.channel == channel::beta)) return "The Show 26 set does not match its release.";
        if (selected == channel::stable && set.channel != selected) return "Stable does not install pre-releases.";
        if (auto error = activation_error(set, launcher, {}); !error.empty())
        {
            if (needs_launcher) *needs_launcher = set.min_launcher;
            return error;
        }
        for (const auto& part : set.parts)
        {
            const auto* asset = release.find(part.name);
            if (!asset || asset->size != part.size)
                return "The Show 26 release is missing " + part.name + " or its size differs from " + set.filename + ".";
        }
        return {};
    }

    fs::path folder(const fs::path& packages, const std::string_view version) { return root(packages) / version; }

    std::optional<manifest> cached(const fs::path& packages, const std::string_view version)
    {
        if (!versions::valid_version(version)) return {};
        const auto package = folder(packages, version);
        const auto original = paths::inspect(package / index, true);
        if (original.error != paths::path_error::none || original.directory) return {};
        const auto filename = original.present ? index : index_v3;
        const auto json = versions::read_record(package / filename, show26_packages::manifest_limit);
        auto set = parse(json, filename);
        if (!set || set->version != version ||
            versions::read_record(package / "show26-package.json") != descriptor(version)) return {};
        return set;
    }

    std::optional<manifest> newest(const fs::path& packages, const channel selected, const std::string_view launcher)
    {
        if (!versions::valid_version(launcher) || !versions::plain_path(root(packages))) return {};
        std::optional<manifest> result;
        std::error_code error;
        for (fs::directory_iterator it(root(packages), error), end; !error && it != end; it.increment(error))
        {
            const auto version = utils::string::path_to_utf8(it->path().filename());
            auto set = cached(packages, version);
            if (set && release_channel::compare(launcher, set->min_launcher) >= 0 &&
                (selected == channel::beta || set->channel == selected) &&
                (!result || release_channel::compare(set->version, result->version) > 0)) result = std::move(set);
        }
        return result;
    }

    std::uint64_t missing_bytes(const fs::path& packages, const manifest& set)
    {
        std::uint64_t bytes{};
        for (const auto& row : set.parts)
            if (!show26_packages::holds_zip(zip(packages, row), row.size, row.sha256)) bytes += row.size;
        return bytes;
    }

    std::string assemble(const fs::path& packages, const std::string_view json, const std::span<const fs::path> zips,
                         const checked_download::cancel_check& cancelled, const std::string_view filename,
                         const show26_packages::unpack_callback& unpacking)
    {
        const auto set = parse(json, filename);
        if (!set || zips.size() != set->parts.size()) return "Invalid Show 26 set.";
        const auto stopped = [&] { return cancelled && cancelled(); };
        const auto install = paths::ensure_directory(root(packages));
        if (!install.directory || install.error != paths::path_error::none)
            return "The Show 26 set location is unsafe.";
        const auto target = install.path / set->version;
        {
            const auto previous = paths::inspect(target, true);
            if (previous.error != paths::path_error::none || (previous.present && !previous.directory))
                return "The Show 26 set location is unsafe.";
            if (previous.present)
                return verified(previous.path, *set, json) ? "" :
                    "A different or damaged Show 26 set already uses this version.";
        }

        // Keep the checked archive paths pinned through extraction.
        std::array<paths::location, roles.size()> inputs;
        std::array<game_channel::runtime_archive, roles.size()> archives;
        std::map<std::string, std::pair<std::string, bool>> paths_seen;
        std::uint64_t expanded{};
        constexpr archive::zip_limits limits{32768, 4 * gib, 16 * gib, 0, 10};
        for (std::size_t i = 0; i < zips.size(); ++i)
        {
            if (stopped()) return "cancelled";
            const auto& row = set->parts[i];
            auto& input = inputs[i];
            input = paths::inspect(zips[i], false, true);
            if (input.error != paths::path_error::none || input.directory || input.links != 1 ||
                input.length != row.size || paths::sha256(input) != row.sha256)
                return "A Show 26 part ZIP is missing, unsafe or differs from its SHA-256.";
            auto& carrying = archives[i];
            if (auto error = carrying.load(input.path, limits, [&](std::string_view name)
                {
                    if (!allowed(row.kind, name)) return false;
                    for (std::size_t slash = 0;;)
                    {
                        slash = name.find('/', slash);
                        const bool file = slash == name.npos;
                        const std::string original(name.substr(0, slash));
                        const auto [found, added] = paths_seen.try_emplace(utils::string::to_lower(original), original, file);
                        if (!added && (file || found->second.second || found->second.first != original)) return false;
                        if (file) return true;
                        ++slash;
                    }
                }); !error.empty()) return error;
            expanded += carrying.expanded_size();
        }
        for (const auto file : required)
        {
            const auto found = paths_seen.find(file);
            if (found == paths_seen.end() || found->second.first != file || !found->second.second)
                return std::string("The Show 26 set omits ") + file + ".";
        }
        const auto free = paths::free_space(install.path);
        if (!free || !versioned_update_files::has_space(*free, 0, expanded))
            return "There is not enough disk space to unpack the Show 26 set and keep the disk reserve.";

        const auto stage = install.path / (".stage-" + versions::request_id());
        if (!CreateDirectoryW(paths::extended(stage).c_str(), nullptr)) return "Could not stage the Show 26 set.";
        auto clean = utils::finally([&] { std::error_code ignored; fs::remove_all(stage, ignored); });
        const auto write = [&](const fs::path& relative, const std::string_view bytes)
        {
            const auto output = archive::create_output(stage, relative);
            return output.file && output.write(bytes.data(), bytes.size());
        };
        const auto metadata = descriptor(set->version);
        std::map<std::string, std::string> hashes{{"show26-package.json", versions::sha256(metadata)}};
        std::uint64_t unpacked{};
        const auto wrote = [&](const std::uint64_t bytes)
        {
            unpacked += bytes;
            if (unpacking) unpacking(unpacked, expanded);
        };
        wrote(0);
        for (std::size_t i = 0; i < zips.size(); ++i)
        {
            if (auto error = archives[i].extract(stage, cancelled, wrote); !error.empty()) return error;
            for (const auto& file : archives[i].files()) hashes.emplace(file.path, file.sha256);
        }
        {
            const auto sums = archive::create_output(stage, "SHA256SUMS.txt");
            if (!sums.file) return "Could not write the Show 26 set inventory.";
            std::size_t written{};
            for (const auto& [name, digest] : hashes)
            {
                const auto line = digest + "  " + name + '\n';
                if (line.size() > show26::max_inventory_bytes - written)
                    return "The Show 26 set inventory exceeds 2 MiB.";
                if (!sums.write(line.data(), line.size())) return "Could not write the Show 26 set inventory.";
                written += line.size();
            }
        }
        if (!write("show26-package.json", metadata) || !write(set->filename, json))
            return "Could not write the Show 26 set records.";
        if (stopped()) return "cancelled";
        if (!paths::move_finished(paths::extended(stage), paths::extended(target), cancelled))
            return stopped() ? "cancelled" : "Could not publish the verified Show 26 set.";
        clean.cancel();
        return {};
    }

    fs::path download_folder(const fs::path& packages) { return root(packages) / "downloads"; }

    show26_packages::result fetch(const fs::path& packages, const offer& candidate,
        const show26_packages::progress& report, const show26_packages::download transport)
    {
        const auto set = parse(candidate.json, candidate.set.filename);
        if (!set || set->version != candidate.set.version || set->parts.size() != candidate.urls.size())
            return {{}, "Invalid Show 26 set offer."};
        const auto target = folder(packages, set->version);
        if (verified(target, *set, candidate.json)) return {target, {}};
        show26_packages::clear_partial_downloads(download_folder(packages));
        std::vector<bool> held;
        std::vector<fs::path> zips;
        std::uint64_t done{}, total{};
        for (const auto& row : set->parts)
        {
            if (report.cancelled && report.cancelled()) return {{}, "cancelled"};
            zips.push_back(zip(packages, row));
            held.push_back(show26_packages::holds_zip(zips.back(), row.size, row.sha256));
            if (!held.back()) total += row.size;
        }
        if (report.bytes) report.bytes(0, total, 0);
        for (std::size_t i = 0; i < zips.size(); ++i)
        {
            if (held[i]) continue;
            const auto& row = set->parts[i];
            const show26_packages::progress progress{
                [&](std::uint64_t now, std::uint64_t, double speed) { if (report.bytes) report.bytes(done + now, total, speed); },
                report.cancelled, {}};
            if (auto error = show26_packages::retain_zip(download_folder(packages), row.sha256, row.size,
                candidate.urls[i], progress, transport); !error.empty()) return {{}, std::move(error)};
            done += row.size;
        }
        if (report.verifying) report.verifying();
        if (auto error = assemble(packages, candidate.json, zips, report.cancelled, set->filename,
                report.unpacking); !error.empty())
            return {{}, std::move(error)};
        return {target, {}};
    }

    bool prune(const fs::path& packages, const std::span<const std::string> keep,
               const std::function<bool(const fs::path&)>& discard, const std::string_view keep_newer_than)
    {
        std::set<std::string> live;
        const auto protect = [&](const manifest& set)
        {
            for (const auto& row : set.parts) live.insert(row.sha256 + ".zip");
        };
        for (const auto& version : keep)
        {
            const auto set = cached(packages, version);
            if (!set) return false;
            protect(*set);
        }
        const auto directory = paths::inspect(root(packages));
        if (directory.error != paths::path_error::none || !directory.directory) return false;
        bool complete = true;
        std::error_code error;
        for (fs::directory_iterator it(directory.path, error), end; !error && it != end; it.increment(error))
        {
            const auto version = utils::string::path_to_utf8(it->path().filename());
            if (!versions::valid_version(version) || std::ranges::find(keep, version) != keep.end()) continue;
            const auto set = cached(packages, version);
            if (!set) return false;
            if (!keep_newer_than.empty() && release_channel::compare(version, keep_newer_than) > 0)
            {
                protect(*set); // Idle maintenance preserves updates players have already downloaded.
                continue;
            }
            if (discard(it->path())) continue;
            protect(*set);
            complete = false;
        }
        if (error) return false;
        const auto cache = paths::inspect(download_folder(packages), true);
        if (cache.error != paths::path_error::none || (cache.present && !cache.directory)) return false;
        if (!cache.present) return complete;
        for (fs::directory_iterator it(cache.path, error), end; !error && it != end; it.increment(error))
        {
            const auto name = utils::string::path_to_utf8(it->path().filename());
            if (name.size() != 68 || !name.ends_with(".zip") || !sha256(std::string_view(name).substr(0, 64)) ||
                live.contains(name)) continue;
            const auto path = paths::extended(it->path());
            const auto attrs = GetFileAttributesW(path.c_str());
            if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
                !DeleteFileW(path.c_str())) complete = false;
        }
        return complete && !error;
    }
}
