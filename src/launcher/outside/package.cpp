#include "std_include.hpp"
#include "package.hpp"

#include "show23/input_paths.hpp"
#include "updater/runtime_archive.hpp"

#include <utils/finally.hpp>
#include <rapidjson/prettywriter.h>

#include <atomic>
#include <set>
#include <span>

namespace outside
{
    namespace
    {
        namespace paths = show23::input_paths;

        constexpr std::size_t max_record_bytes = 4 * 1024 * 1024;
        constexpr auto max_files = package_limits{}.files;
        constexpr std::uint64_t spare_bytes = 256ull * 1024 * 1024;

        std::string_view text(const rapidjson::Value& object, const char* name)
        {
            const auto field = object.FindMember(name);
            return field != object.MemberEnd() && field->value.IsString() ?
                std::string_view(field->value.GetString(), field->value.GetStringLength()) : std::string_view{};
        }

        bool digest(const std::string_view value)
        {
            return value.size() == 64 && value.find_first_not_of("0123456789abcdef") == value.npos;
        }

        std::string read_text(const fs::path& path, const std::size_t limit)
        {
            const auto file = paths::inspect(path, true, true);
            if (file.error != paths::path_error::none || !file.present || file.directory || !file.length || file.length > limit) return {};
            std::string bytes(static_cast<std::size_t>(file.length), '\0');
            return paths::read_at(file.pins.back().get(), 0, bytes) ? bytes : std::string{};
        }

        // Windows itself refused to open or read it. A link or an unsafe path has no Windows error.
        bool refused_now(const paths::location& found)
        {
            return found.error == paths::path_error::access && found.windows_error != ERROR_SUCCESS;
        }

        fs::path versions_folder(const fs::path& root)
        {
            return root / "versions";
        }

        bool safe_directory(const fs::path& path)
        {
            const auto folder = paths::ensure_directory(path);
            return folder.directory && folder.error == paths::path_error::none;
        }

        bool write_text(const fs::path& folder, const char* name, const std::string& value)
        {
            const auto parent = paths::inspect(folder);
            return parent.directory && parent.error == paths::path_error::none && paths::atomically_write(parent, name, value);
        }

        std::string record_json(const release& listed, const std::vector<parts::file>& files)
        {
            rapidjson::StringBuffer buffer;
            rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
            writer.SetIndent(' ', 1);
            const auto string = [&](const char* name, const std::string& value)
            {
                writer.Key(name);
                writer.String(value.data(), static_cast<rapidjson::SizeType>(value.size()));
            };
            writer.StartObject();
            writer.Key("schema");
            writer.Uint(1);
            string("version", listed.version);
            string("tag", listed.tag);
            string("sha256", listed.sha256);
            if (listed.server)
            {
                const auto server = to_json(*listed.server);
                writer.Key("server");
                writer.RawValue(server.data(), server.size(), rapidjson::kObjectType);
            }
            if (!listed.copies_data)
            {
                writer.Key("copies_data");
                writer.Bool(false);
            }
            writer.Key("files");
            writer.StartArray();
            for (const auto& file : files)
            {
                writer.StartObject();
                string("path", file.path);
                writer.Key("size");
                writer.Uint64(file.size);
                string("sha256", file.sha256);
                writer.EndObject();
            }
            writer.EndArray();
            writer.EndObject();
            return std::string(buffer.GetString(), buffer.GetSize()) + "\n";
        }

        // The page itself reads this file several times a second, and Windows doesn't replace a file somebody
        // is reading. So a failed try is repeated for a moment.
        bool write_selection(const fs::path& root, const selection& value)
        {
            const auto json = std::format("{{\"schema\":1,\"current\":\"{}\",\"previous\":\"{}\"}}\n", value.current, value.previous);
            for (int attempt = 0; attempt < 20; ++attempt)
            {
                if (attempt) Sleep(25);
                if (write_text(root, "selection.json", json)) return true;
            }
            return false;
        }

        // What is selected, or nullopt when the file is there but can't be read right now. That must not look
        // like "nothing installed yet": the version before would be removed.
        std::optional<selection> steady_selection(const fs::path& root)
        {
            for (int attempt = 0; attempt < 20; ++attempt)
            {
                if (attempt) Sleep(25);
                auto result = read_selection(root);
                if (!result.current.empty() || unreadable_record(root, {}).empty()) return result;
            }
            return std::nullopt;
        }

        // With the long form of the path, so that very long names can be removed too. A link is removed
        // as a link.
        void remove_tree(const fs::path& path, std::error_code& error)
        {
            fs::remove_all(paths::extended(path), error);
        }

        // Everything unpacked is on the disk before the new version is selected.
        bool flush(const fs::path& folder, const std::vector<parts::file>& files)
        {
            return std::ranges::all_of(files, [&](const parts::file& file)
            {
                const auto path = paths::relative_child(folder, fs::path(std::u8string(file.path.begin(), file.path.end())));
                const paths::handle handle(path ? CreateFileW(paths::extended(*path).c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr) : INVALID_HANDLE_VALUE);
                return handle && FlushFileBuffers(handle.get());
            });
        }

        // Windows refuses to move a folder while anything in it is open, and a virus scanner likes to look at
        // new programs. Such a file is usually free again within a moment.
        bool move_folder(const fs::path& from, const fs::path& to)
        {
            for (int attempt = 0; attempt < 20; ++attempt)
            {
                if (MoveFileExW(paths::extended(from).c_str(), paths::extended(to).c_str(), MOVEFILE_WRITE_THROUGH)) return true;
                if (const auto error = GetLastError(); error != ERROR_ACCESS_DENIED && error != ERROR_SHARING_VIOLATION) return false;
                Sleep(100);
            }
            return false;
        }

        // A name in the folder of the versions that nothing here ever removes.
        fs::path kept_name(const fs::path& version)
        {
            SYSTEMTIME now{};
            GetLocalTime(&now);
            const auto name = version.filename().native() + std::format(L".kept-{:04}{:02}{:02}-{:02}{:02}{:02}", now.wYear, now.wMonth, now.wDay,
                                                                        now.wHour, now.wMinute, now.wSecond);
            auto result = version.parent_path() / name;
            std::error_code ignored;
            for (int number = 2; fs::exists(fs::symlink_status(result, ignored)); ++number)
                result = version.parent_path() / (name + L"-" + std::to_wstring(number));
            return result;
        }

        // Whether everything in a version's folder came from us. A player who started the program by hand has
        // their game data and saves in there. Without a readable record nobody can tell, so then it doesn't count.
        bool only_ours(const fs::path& root, const fs::path& version)
        {
            const auto name = version.filename().u8string();
            const auto record = read_package(root, std::string(name.begin(), name.end()));
            if (!record || !extra_file(*record).empty()) return false;
            std::error_code error;
            for (fs::directory_iterator entry(version, error), end; !error && entry != end; entry.increment(error))
                if (const auto found = entry->path().filename().native(); found != L"program" && found != L"package.json") return false;
            return !error;
        }

        // Removes staging folders of an interrupted install and versions that aren't selected. One with other
        // files in it is only renamed.
        void prune(const fs::path& root, std::vector<fs::path>* const kept)
        {
            const auto selected = read_selection(root);
            if (selected.current.empty()) return;
            std::vector<fs::path> old;
            std::error_code error;
            for (fs::directory_iterator entry(versions_folder(root), error), end; !error && entry != end; entry.increment(error))
            {
                const auto name = entry->path().filename().wstring();
                const bool staging = name.starts_with(L".staging-");
                std::string version;
                for (const auto c : name) version += c < 0x80 ? static_cast<char>(c) : '?';
                if (staging || (is_version(version) && version != selected.current && version != selected.previous)) old.push_back(entry->path());
            }
            for (const auto& folder : old)
            {
                std::error_code ignored;
                if (folder.filename().native().starts_with(L".staging-") || only_ours(root, folder)) remove_tree(folder, ignored);
                else if (const auto name = kept_name(folder); move_folder(folder, name) && kept) kept->push_back(name);
            }
        }
    }

    fs::path downloads_folder(const fs::path& root)
    {
        return root / "downloads";
    }

    show23::input_paths::handle lock_folder(const fs::path& root, std::string* const problem)
    {
        if (problem) *problem = "noAccess";
        if (!safe_directory(root)) return {};
        const auto file = CreateFileW(paths::extended(root / "in-use.lock").c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (problem && file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION) *problem = "inUse";
        return paths::handle(file);
    }

    void clear_leftovers(const fs::path& root, const std::string_view wanted)
    {
        std::error_code error, ignored;
        const auto keep = wanted.empty() ? std::wstring{} : L".asset-" + std::wstring(wanted.begin(), wanted.end()) + L".part";
        if (paths::inspect(downloads_folder(root)).directory)
            for (fs::directory_iterator entry(downloads_folder(root), error), end; !error && entry != end; entry.increment(error))
            {
                const auto name = entry->path().filename().native();
                if (name.starts_with(L".asset-") && (keep.empty() || !name.starts_with(keep))) remove_tree(entry->path(), ignored);
            }
        if (paths::inspect(versions_folder(root)).directory)
            for (fs::directory_iterator entry(versions_folder(root), error), end; !error && entry != end; entry.increment(error))
                if (entry->path().filename().native().starts_with(L".staging-")) remove_tree(entry->path(), ignored);
    }

    selection read_selection(const fs::path& root)
    {
        const auto json = read_text(root / "selection.json", 1024);
        rapidjson::Document doc;
        doc.Parse(json.data(), json.size());
        if (doc.HasParseError() || !doc.IsObject()) return {};
        selection result{std::string(text(doc, "current")), std::string(text(doc, "previous"))};
        if (!is_version(result.current)) return {};
        if (!is_version(result.previous) || result.previous == result.current) result.previous.clear();
        return result;
    }

    std::optional<package> read_package(const fs::path& root, const std::string_view version)
    {
        if (!is_version(version)) return std::nullopt;
        const auto folder = versions_folder(root) / std::string(version);
        const auto json = read_text(folder / "package.json", max_record_bytes);
        rapidjson::Document doc;
        doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(json.data(), json.size());
        if (doc.HasParseError() || !doc.IsObject()) return std::nullopt;
        const auto files = doc.FindMember("files");
        package result{std::string(text(doc, "version")), std::string(text(doc, "tag")), std::string(text(doc, "sha256")), {}, folder / "program", {}};
        if (result.version != version || !digest(result.sha256) || files == doc.MemberEnd() || !files->value.IsArray() ||
            files->value.Empty() || files->value.Size() > max_files) return std::nullopt;
        for (const auto& entry : files->value.GetArray())
        {
            if (!entry.IsObject()) return std::nullopt;
            const auto size = entry.FindMember("size");
            package_file file{std::string(text(entry, "path")), std::string(text(entry, "sha256"))};
            if (file.path.empty() || !digest(file.sha256) || size == entry.MemberEnd() || !size->value.IsUint64()) return std::nullopt;
            file.size = size->value.GetUint64();
            result.files.push_back(std::move(file));
        }
        if (const auto server = doc.FindMember("server"); server != doc.MemberEnd() && !(result.server = parse_server(server->value))) return std::nullopt;
        if (const auto copies = doc.FindMember("copies_data"); copies != doc.MemberEnd() && copies->value.IsBool()) result.copies_data = copies->value.GetBool();
        return result;
    }

    std::string unreadable_record(const fs::path& root, const std::string_view version)
    {
        const auto refused = [](const fs::path& path)
        {
            const auto found = paths::inspect(path, true, true);
            char first{};
            return refused_now(found) || (found.error == paths::path_error::none && found.present && !found.directory && found.length &&
                !paths::read_at(found.pins.back().get(), 0, std::span(&first, 1)));
        };
        if (refused(root / "selection.json")) return "selection.json";
        return is_version(version) && refused(versions_folder(root) / std::string(version) / "package.json") ? "package.json" : "";
    }

    bool reading_trouble::lasts(const std::chrono::steady_clock::time_point now)
    {
        if (!since) since = now;
        return now - *since >= std::chrono::minutes(1);
    }

    std::string verify(const package& value, const cancel_check& cancelled, std::vector<show23::input_paths::location>* held)
    {
        for (const auto& file : value.files)
        {
            if (cancelled && cancelled()) return "cancelled";
            const fs::path relative(std::u8string(file.path.begin(), file.path.end()));
            const auto path = paths::relative_child(value.folder, relative);
            if (!path) return "The record names an unsafe file: " + file.path;
            auto found = paths::inspect(*path, true, true);
            if (refused_now(found)) return std::string(unreadable) + file.path;
            if (found.error != paths::path_error::none || !found.present || found.directory || found.links != 1)
                return "Missing or replaced: " + file.path;
            if (found.length != file.size) return "Changed: " + file.path;
            const auto hash = paths::sha256(found, cancelled);
            if (cancelled && cancelled()) return "cancelled";
            if (!hash) return std::string(unreadable) + file.path;
            if (*hash != file.sha256) return "Changed: " + file.path;
            if (held) held->push_back(std::move(found));
        }
        return {};
    }

    std::string extra_file(const package& value)
    {
        auto before = [](const std::wstring& a, const std::wstring& b)
        {
            return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN;
        };
        std::set<std::wstring, decltype(before)> known(before);
        for (const auto& file : value.files)
        {
            fs::path relative(std::u8string(file.path.begin(), file.path.end()));
            known.insert(relative.make_preferred().native());
        }
        const auto named = [&](const fs::path& path)
        {
            const auto name = path.lexically_relative(value.folder).u8string();
            return name.empty() ? std::string("?") : std::string(name.begin(), name.end());
        };
        const auto start = paths::extended(value.folder);
        std::error_code error;
        for (fs::recursive_directory_iterator entry(start, error), end; entry != end; entry.increment(error))
        {
            if (error) return "?";
            const auto path = value.folder / entry->path().lexically_relative(start);
            const auto attributes = GetFileAttributesW(entry->path().c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return named(path);
            // Empty folders do no harm; a file in one is found below.
            if (!(attributes & FILE_ATTRIBUTE_DIRECTORY) && !known.contains(path.lexically_relative(value.folder).native())) return named(path);
        }
        return error ? "?" : std::string{};
    }

    void correct(package& installed, const release& listed)
    {
        if (installed.version != listed.version || installed.sha256 != listed.sha256) return;
        installed.server = listed.server;
        installed.copies_data = listed.copies_data;
    }

    std::string install(const fs::path& root, const release& listed, const fs::path& zip, const std::string_view program,
                        const cancel_check& cancelled, const package_limits& allowed, std::vector<fs::path>* const kept)
    {
        if (!is_version(listed.version) || !digest(listed.sha256)) return "The listed version is invalid.";
        if (!safe_directory(root) || !safe_directory(versions_folder(root))) return "The program folder can't be used.";

        // The pin keeps writers out until the ZIP has been unpacked: what was checked is what is read.
        const auto pin = paths::inspect(zip, false, true);
        if (pin.error != paths::path_error::none || pin.directory || pin.links != 1 || pin.length != listed.size)
            return "The downloaded ZIP is missing or has another size.";
        if (paths::sha256(pin, cancelled) != listed.sha256)
            return cancelled && cancelled() ? "cancelled" : "The downloaded ZIP does not match the signed list.";

        const auto target = versions_folder(root) / listed.version;
        const auto selected = steady_selection(root);
        if (!selected) return "The selected version can't be read right now.";
        const auto before = *selected;
        const auto select = [&]() -> std::string
        {
            selection next{listed.version, before.current == listed.version ? before.previous : before.current};
            if (!next.previous.empty() && !read_package(root, next.previous) && unreadable_record(root, next.previous).empty()) next.previous.clear();
            if (!write_selection(root, next)) return "Could not select the new version.";
            prune(root, kept);
            return {};
        };
        if (const auto existing = read_package(root, listed.version); existing && existing->sha256 == listed.sha256)
        {
            const auto failure = verify(*existing, cancelled);
            if (failure.empty() && extra_file(*existing).empty()) return select();
            if (failure == "cancelled") return failure;
        }

        game_channel::runtime_archive archive;
        archive::zip_limits limits;
        limits.entries = allowed.files;
        limits.file_bytes = limits.total_bytes = allowed.bytes;
        limits.reserve_bytes = 0;
        // Ordinary ZIPs are fine: folder entries, timestamps and other harmless extra fields. Links, devices,
        // encryption and unsafe names are refused. The signed hash already binds every byte.
        if (auto failure = archive.load(zip, limits, {}); !failure.empty()) return failure;
        if (std::ranges::none_of(archive.files(), [&](const parts::file& file) { return file.path == program && file.size; }))
            return "The ZIP does not have " + std::string(program) + " at its top.";
        const auto space = paths::free_space(root);
        if (!space || *space < archive.expanded_size() + spare_bytes) return "space";

        static std::atomic_uint serial{};
        const auto stage = versions_folder(root) /
            std::format(".staging-{}-{}-{}", GetCurrentProcessId(), GetTickCount64(), ++serial);
        auto clean = utils::finally([&]
        {
            std::error_code ignored;
            remove_tree(stage, ignored);
        });
        if (!safe_directory(stage) || !safe_directory(stage / "program")) return "Could not create a folder for the new version.";
        if (auto failure = archive.extract(stage / "program", cancelled); !failure.empty()) return failure;
        if (!flush(stage / "program", archive.files())) return "Could not finish writing the new version.";
        if (!write_text(stage, "package.json", record_json(listed, archive.files()))) return "Could not write the new version's record.";
        if (cancelled && cancelled()) return "cancelled";

        // The copy to replace steps aside first and is only removed when the new one is in place. With other
        // files in it, it stays under another name.
        std::error_code error;
        const bool replaces = fs::exists(fs::symlink_status(target, error));
        const bool ours = !replaces || only_ours(root, target);
        const auto aside = ours ? stage.parent_path() / (stage.filename().native() + L"-old") : kept_name(target);
        if (replaces && !move_folder(target, aside)) return "Could not replace the damaged copy of " + listed.version + ".";
        if (!move_folder(stage, target))
        {
            if (replaces) move_folder(aside, target);
            return "Could not put the new version in place.";
        }
        clean.cancel();
        if (replaces && ours) remove_tree(aside, error);
        else if (replaces && kept) kept->push_back(aside);
        return select();
    }

    std::string restore(const fs::path& root, const std::vector<std::string>& withdrawn, const cancel_check& cancelled)
    {
        const auto selected = read_selection(root);
        if (std::ranges::find(withdrawn, selected.previous) != withdrawn.end()) return "withdrawn";
        const auto previous = read_package(root, selected.previous);
        if (!previous) return "There is no earlier version.";
        if (auto failure = verify(*previous, cancelled); !failure.empty()) return failure;
        return write_selection(root, {selected.previous, selected.current}) ? std::string{} : "Could not select the earlier version.";
    }
}
