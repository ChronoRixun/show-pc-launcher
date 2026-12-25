#include "std_include.hpp"
#include <brand.hpp>
#include "game_mods.hpp"
#include "pack_order.hpp"
#include "tools/archive.hpp"
#include "updater/part_store.hpp"

#include <utils/finally.hpp>
#include <utils/io.hpp>
#include <utils/string.hpp>

#include <rapidjson/document.h>

#include <format>
#include <mutex>
#include <random>
#include <set>

namespace game_mods
{
    namespace
    {
        // Serialises changes to one game's mods folder (UI commands and the import thread).
        std::mutex mutex_;

        constexpr auto load_order_name = L"load-order.txt";
        constexpr auto staging_prefix = ".staging-";
        // The built-in pack's generation and retired copies (about 1 GB each): removed on the next run.
        constexpr std::string_view faces_temp_prefix = ".faces-";

        using order_entry = pack_order::entry;

        std::string lower(const std::string& text)
        {
            return utils::string::to_lower(text);
        }

        std::vector<order_entry> read_order(const std::filesystem::path& folder)
        {
            std::string text;
            if (!parts::ordinary_path(folder / load_order_name) || !utils::io::read_file(folder / load_order_name, &text))
            {
                return {};
            }
            return pack_order::parse(std::move(text));
        }

        bool write_order(const std::filesystem::path& folder, const std::vector<order_entry>& entries)
        {
            std::string text = brand::load_order_comment;
            text += "# +Name = enabled, -Name = disabled.\r\n";
            for (const auto& entry : entries)
            {
                text += (entry.enabled ? "+" : "-") + entry.name + "\r\n";
            }

            const auto target = folder / load_order_name;
            const auto temp = folder / L"load-order.txt.tmp";
            if (!parts::ordinary_path(temp, true) || !parts::ordinary_path(target, true)) return false;
        return utils::io::write_file(temp, text) && MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        }

        bool has_pack_manifest(const std::filesystem::path& folder)
        {
            const auto file = folder / L"pack.json";
            const auto attributes = GetFileAttributesW(file.c_str());
            return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
        }

        // Brings the load order in line with the folders: drops missing mods, appends new ones.
        std::vector<order_entry> reconcile(const std::filesystem::path& folder)
        {
            bool changed{};
            auto entries = pack_order::reconcile(read_order(folder), pack_order::folders(folder), changed);

            if (changed || !utils::io::file_exists(folder / load_order_name))
            {
                write_order(folder, entries);
            }
            return entries;
        }

        namespace paths = show23::input_paths;
        using values = std::vector<std::pair<std::string, std::string>>;

        // Records an error message with its code for the page.
        void set_error(std::string& error, error_detail& detail, std::string code, std::string text, values named = {})
        {
            error = std::move(text);
            detail = {std::move(code), std::move(named)};
        }

        constexpr archive::zip_limits pack_limits{.file_bytes = pack_file_bytes, .total_bytes = pack_total_bytes};
        constexpr std::uint64_t pack_json_limit = 4ull * 1024 * 1024;
        constexpr std::size_t path_limit = 480;
        constexpr std::size_t entry_limit = 4096;
        constexpr std::size_t host_path_limit = 1024;
        constexpr std::size_t missing_destination_limit = entry_limit; // the full list, bounded like the overlay
        constexpr auto no_op_reason =
            "This pack doesn't replace any game files. Add a \"files\" list to pack.json or put files in the game's folder layout (PS4/...).";
        constexpr auto folder_needs_update =
            "This mod uses folder entries. They work only with MLB The Show 24 on a Beta engine (set-v0.1.8-beta.4 or newer) for now.";
        constexpr auto folder_needs_update_show26 =
            "This mod uses folder entries. MLB The Show 26 does not read them; list the pack's files instead.";

        struct overlay_entry
        {
            char kind;
            std::string path;
            std::string source;
            // A built-in pack's F record may name a pack folder: the engine and server merge it like a
            // folder redirect. The longest path below it, in UTF-8 bytes, bounds the resolved paths.
            bool folder{};
            std::size_t longest_child{};
        };

        bool check_program_path(const std::string& path, std::string_view game, std::string& error, error_detail& detail)
        {
            const auto folded = lower(path);
            if (game == "show26" && folded == "filelist_ps5.bin")
            {
                set_error(error, detail, "fileList",
                    std::format("This pack brings its own {}. The game makes that list itself; remove the entry from the pack.", path),
                    {{"path", path}});
                return false;
            }
            const auto root = std::string_view(folded).substr(0, folded.find('/'));
            constexpr std::string_view extensions[]{".prx", ".sprx", ".dll", ".exe", ".elf", ".self"};
            bool blocked = root == "libs" || root == "fakelib" || root == "sce_sys" ||
                std::ranges::any_of(extensions, [&](auto extension) { return folded.ends_with(extension); });
            for (auto rest = std::string_view(folded); !blocked; )
            {
                const auto slash = rest.find('/');
                const auto component = rest.substr(0, slash);
                blocked = component == "eboot.bin" || component == "sce_module" || component == "sce_modules";
                if (slash == rest.npos) break;
                rest.remove_prefix(slash + 1);
            }
            if (!blocked) return true;
            set_error(error, detail, "programFile",
                std::format("This pack would replace a program file of the game: {}. Mod packs may only contain game data.", path),
                {{"path", path}});
            return false;
        }

        // The longest relative path below a pack folder (UTF-8 bytes), or nothing for a linked or
        // unreadable entry or an empty folder. Also refuses a child whose game path is unsafe.
        std::optional<std::filesystem::path> relative_path(std::string_view value);
        std::optional<std::size_t> folder_children(const std::filesystem::path& root, std::string_view destination,
                                                   std::string_view source, std::string_view game,
                                                   std::string& error, error_detail& detail)
        {
            std::error_code ec;
            std::size_t longest{};
            bool any{};
            for (auto it = std::filesystem::recursive_directory_iterator(paths::extended(root), ec);
                 !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec))
            {
                const auto attrs = GetFileAttributesW(it->path().c_str());
                if (attrs == INVALID_FILE_ATTRIBUTES || attrs & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE))
                {
                    set_error(error, detail, "folderSource",
                        std::format("Pack folder '{}' is empty, linked or unreadable.", source), {{"source", std::string(source)}});
                    return std::nullopt;
                }
                if (attrs & FILE_ATTRIBUTE_DIRECTORY) continue;
                any = true;
                const auto relative = utils::string::convert(it->path().lexically_relative(paths::extended(root)).generic_wstring());
                const auto game_path = std::string(destination) + '/' + relative;
                if (!relative_path(game_path))
                {
                    set_error(error, detail, "folderPath",
                        std::format("The folder entry contains a file whose game path is too long or unsafe: '{}'.", game_path),
                        {{"path", game_path}});
                    return std::nullopt;
                }
                if (!check_program_path(game_path, game, error, detail)) return std::nullopt;
                longest = (std::max)(longest, relative.size());
            }
            if (ec || !any)
            {
                set_error(error, detail, "folderSource",
                    std::format("Pack folder '{}' is empty, linked or unreadable.", source), {{"source", std::string(source)}});
                return std::nullopt;
            }
            return longest;
        }

        // Component-wise, case-insensitive prefix after both paths were lowered: "a/b" covers
        // "a/b/c" but not "a/bc".
        bool path_prefix(const std::string& prefix, const std::string& path)
        {
            return prefix.size() <= path.size() && path.starts_with(prefix) &&
                (prefix.size() == path.size() || path[prefix.size()] == '/');
        }

        struct pack_path
        {
            std::filesystem::path relative;
            bool directory;
        };

        struct case_insensitive_path_order
        {
            bool operator()(const std::wstring& left, const std::wstring& right) const
            {
                return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_LESS_THAN;
            }
        };
        using path_names = std::set<std::wstring, case_insensitive_path_order>;

        path_names path_set(const std::vector<std::string>& paths)
        {
            path_names result;
            for (const auto& path : paths)
                result.insert(utils::string::utf8_to_path(path).native());
            return result;
        }

        std::optional<std::filesystem::path> relative_path(std::string_view value)
        {
            if (value.empty() || value.size() > path_limit) return std::nullopt;
            std::filesystem::path result;
            for (;;)
            {
                const auto slash = value.find('/');
                const auto component = value.substr(0, slash);
                const auto parsed = paths::component_from_utf8(component);
                if (!parsed || component.size() > 255) return std::nullopt;
                result /= *parsed;
                if (slash == value.npos) return result;
                value.remove_prefix(slash + 1);
            }
        }

        bool inspect_pack_files(const std::filesystem::path& folder, mod_info& info, std::string& error, error_detail& detail,
                                std::vector<pack_path>* paths_found = nullptr)
        {
            const auto root = paths::inspect(folder);
            if (!root.directory || root.error != paths::path_error::none)
            {
                set_error(error, detail, "packFolderUnsafe", "The pack folder is missing or linked.");
                return false;
            }
            std::error_code ec;
            std::uint64_t count{};
            const auto scan_root = std::filesystem::path(paths::extended(root.path));
            for (auto it = std::filesystem::recursive_directory_iterator(scan_root, ec);
                 !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec))
            {
                if (++count > pack_limits.entries)
                {
                    set_error(error, detail, "tooManyFiles", "A pack may contain up to 32,768 files and folders.");
                    return false;
                }
                const auto attrs = GetFileAttributesW(it->path().c_str());
                if (attrs == INVALID_FILE_ATTRIBUTES || attrs & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE))
                {
                    set_error(error, detail, "linkedFiles", "Choose a pack without linked files or folders.");
                    return false;
                }
                const bool directory = (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
                if (paths_found) paths_found->push_back({it->path().lexically_relative(scan_root), directory});
                if (directory) continue;
                const auto size = it->file_size(ec);
                if (ec) break;
                if (size > pack_limits.file_bytes || size > pack_limits.total_bytes - info.size)
                {
                    set_error(error, detail, "packTooLarge", "A pack may contain up to 16 GiB, with at most 8 GiB per file.");
                    return false;
                }
                ++info.files;
                info.size += size;
            }
            if (!ec) return true;
            set_error(error, detail, "readFolder", "Could not read the pack folder.");
            return false;
        }

        bool read_base_folders(const std::filesystem::path& base, path_names& names, std::string& error, error_detail& detail)
        {
            if (base.empty()) return true;
            const auto root = paths::inspect(base);
            if (!root.directory || root.error != paths::path_error::none)
            {
                set_error(error, detail, "baseFolders", "Could not read the playable game's folders.");
                return false;
            }
            std::error_code ec;
            for (auto it = std::filesystem::directory_iterator(paths::extended(root.path), ec);
                 !ec && it != std::filesystem::directory_iterator(); it.increment(ec))
            {
                const auto attrs = GetFileAttributesW(it->path().c_str());
                if (attrs != INVALID_FILE_ATTRIBUTES && attrs & FILE_ATTRIBUTE_DIRECTORY &&
                    !(attrs & FILE_ATTRIBUTE_REPARSE_POINT)) names.insert(it->path().filename().native());
            }
            if (!ec) return true;
            set_error(error, detail, "baseFolders", "Could not read the playable game's folders.");
            return false;
        }

        bool add_entry(char kind, std::string_view path, std::string_view source, std::string_view field,
                       const std::filesystem::path& pack, const std::filesystem::path& base,
                       std::string_view game, path_names& destinations,
                       std::vector<overlay_entry>& entries, std::string& error, error_detail& detail,
                       const bool allow_folder = false)
        {
            std::string normalized(path);
            std::ranges::replace(normalized, '\\', '/');
            const auto destination = relative_path(normalized);
            const auto target = relative_path(source);
            if (!destination || !target)
            {
                if (field == "automatic mapping")
                    set_error(error, detail, "autoPath", "An automatically mapped file has an unsafe path.");
                else
                    set_error(error, detail, "unsafePath",
                        std::format("An entry in '{}' has an unsafe path. Use relative paths with '/' separators.", field),
                        {{"field", std::string(field)}});
                return false;
            }
            if (!check_program_path(normalized, game, error, detail)) return false;
            if (!destinations.emplace(destination->native()).second)
            {
                set_error(error, detail, "duplicateDestination", std::format("The pack defines '{}' more than once.", normalized),
                    {{"path", normalized}});
                return false;
            }
            overlay_entry added{kind, std::move(normalized), std::string(source)};
            const auto& source_root = kind == 'F' ? pack : base;
            bool source_is_folder = false;
            if (!source_root.empty())
            {
                const auto location = paths::inspect(source_root / *target);
                if (location.present && location.error == paths::path_error::none && kind == 'F' && location.directory &&
                    allow_folder)
                {
                    const auto longest = folder_children(source_root / *target, added.path, source, game, error, detail);
                    if (!longest) return false;
                    added.folder = true;
                    added.longest_child = *longest;
                }
                else if (!location.present || location.error != paths::path_error::none || (kind == 'F' && location.directory))
                {
                    set_error(error, detail, kind == 'F' ? "missingSource" : "missingRedirect",
                        std::format("{} source '{}' is missing or unsafe.", kind == 'F' ? "Pack file" : "Game redirect", source),
                        {{"source", std::string(source)}});
                    return false;
                }
                source_is_folder = location.directory;
            }
            if (!base.empty() && (added.folder || !source_is_folder))
            {
                const auto location = paths::inspect(base / *destination);
                const bool game_folder = location.present && location.directory && location.error == paths::path_error::none;
                if (added.folder && !game_folder)
                {
                    set_error(error, detail, "folderDestination",
                        std::format("'{}' is not a folder of the game.", added.path), {{"path", added.path}});
                    return false;
                }
                if (!source_is_folder && game_folder)
                {
                    set_error(error, detail, "folderName",
                        std::format("{} is a folder of the game, so a single file can't replace it.", added.path),
                        {{"path", added.path}});
                    return false;
                }
            }
            // One pack's folder entry may not contain, or be contained in, another entry's destination;
            // two packs may overlap and load order decides. A file entry can make a folder overlap too.
            if (added.folder || std::ranges::any_of(entries, [](const overlay_entry& entry) { return entry.folder; }))
            {
                const auto added_path = lower(added.path);
                for (const auto& existing : entries)
                {
                    if (!added.folder && !existing.folder) continue;
                    const auto other = lower(existing.path);
                    if (path_prefix(added_path, other) || path_prefix(other, added_path))
                    {
                        set_error(error, detail, "folderOverlap",
                            std::format("The folder entry '{}' overlaps another entry in the same pack.", added.path),
                            {{"path", added.path}});
                        return false;
                    }
                }
            }
            entries.push_back(std::move(added));
            return true;
        }

        std::string_view string_field(const rapidjson::Value& object, const char* key)
        {
            const auto value = object.FindMember(key);
            if (value == object.MemberEnd() || !value->value.IsString()) return {};
            return {value->value.GetString(), value->value.GetStringLength()};
        }

        std::string_view game_title(const std::string_view key)
        {
            if (key == "show20") return "MLB The Show 20";
            if (key == "show23") return "MLB The Show 23";
            if (key == "show24") return "MLB The Show 24";
            if (key == "show24intl") return "International Classic";
            if (key == "show26") return "MLB The Show 26";
            return key;
        }

        // A pack that specifies a game must match the tile. Show 26 and International Classic also
        // require a name so an untagged pack meant for an older tile cannot be used there.
        bool check_pack_game(const std::string_view game, const rapidjson::Value& document, mod_info& info)
        {
            if (game.empty()) return true;
            const auto member = document.FindMember("game");
            if (member == document.MemberEnd())
            {
                if (game != "show26" && game != "show24intl") return true;
                set_error(info.error, info.detail, "gameRequired",
                    std::format("This pack does not say which game it is for. Add \"game\": \"{}\" to its pack.json to use it with {}.",
                        game, game_title(game)), {{"game", std::string(game)}, {"tile", std::string(game_title(game))}});
                return false;
            }
            if (!member->value.IsString())
            {
                set_error(info.error, info.detail, "gameShape", "pack.json 'game' must be a game name.");
                return false;
            }
            const std::string named(member->value.GetString(), member->value.GetStringLength());
            if (std::string_view(named) == game) return true;
            set_error(info.error, info.detail, "gameMismatch",
                std::format("This pack is for {}. This game is {}. A pack can only be used with the game it names.",
                    game_title(named), game_title(game)),
                {{"pack", std::string(game_title(named))}, {"tile", std::string(game_title(game))}});
            return false;
        }

        // A "files" entry may name a pack folder for any pack; Play gates it by the runtime. The
        // folder must map onto a folder of the playable base.
        bool read_pack(const std::filesystem::path& folder, const std::filesystem::path& base,
                       mod_info& info, std::vector<overlay_entry>& entries, std::string_view game)
        {
            const auto json = paths::inspect(folder / L"pack.json", false, true);
            if (!json.present || json.directory || json.error != paths::path_error::none)
            {
                set_error(info.error, info.detail, "packJsonMissing", "The pack needs an ordinary pack.json file of at most 4 MiB.");
                return false;
            }
            if (json.length > pack_json_limit)
            {
                const auto mib = static_cast<double>(json.length) / (1024.0 * 1024.0);
                const auto size = std::format("{:.1f}", mib);
                set_error(info.error, info.detail, "packJson",
                    std::format("pack.json is {} MiB; the limit is 4 MiB. Use folder entries to list whole folders (MLB The Show 24 Beta engine).",
                        size),
                    {{"size", size}, {"limit", "4 MiB"}});
                return false;
            }
            std::string text(static_cast<std::size_t>(json.length), '\0');
            if (!paths::read_at(json.pins.back().get(), 0, text))
            {
                set_error(info.error, info.detail, "packJsonRead", "Could not read pack.json.");
                return false;
            }
            if (text.starts_with("\xEF\xBB\xBF")) text.erase(0, 3);
            rapidjson::Document document;
            document.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(text.data(), text.size());
            if (text.find('\0') != text.npos || document.HasParseError() || !document.IsObject())
            {
                set_error(info.error, info.detail, "packJsonInvalid", "pack.json must contain a valid JSON object.");
                return false;
            }
            info.title = string_field(document, "name");
            info.version = string_field(document, "version");
            info.author = string_field(document, "author");
            info.description = string_field(document, "description");
            if (!check_pack_game(game, document, info)) return false;

            const bool auto_map = !document.HasMember("files") && !document.HasMember("redirects");
            std::vector<pack_path> paths_found;
            if (!inspect_pack_files(folder, info, info.error, info.detail, auto_map && !base.empty() ? &paths_found : nullptr))
                return false;

            path_names destinations;
            if (auto_map && !paths_found.empty())
            {
                path_names base_folders;
                if (!read_base_folders(base, base_folders, info.error, info.detail)) return false;
                for (const auto& [relative, directory] : paths_found)
                {
                    if (!relative.has_parent_path() || !base_folders.contains(relative.begin()->native())) continue;
                    const auto path = utils::string::convert(relative.generic_wstring());
                    if (directory)
                    {
                        if (relative_path(path)) continue;
                        set_error(info.error, info.detail, "autoPath", "An automatically mapped folder has an unsafe path.");
                        return false;
                    }
                    if (entries.size() == entry_limit)
                    {
                        set_error(info.error, info.detail, "autoLimit",
                            "This pack automatically maps more than 4,096 files; the limit is 4,096. List whole folders as folder entries: each counts as one (MLB The Show 24 Beta engine).",
                            {{"count", "4,096"}, {"limit", "4,096"}});
                        return false;
                    }
                    if (!add_entry('F', path, path, "automatic mapping", folder, base, game,
                                   destinations, entries, info.error, info.detail))
                        return false;
                }
                std::ranges::sort(entries, {}, &overlay_entry::path);
                info.auto_mapped = static_cast<std::uint32_t>(entries.size());
            }
            for (const char* field : {"files", "redirects"})
            {
                const auto array = document.FindMember(field);
                if (array == document.MemberEnd()) continue;
                if (!array->value.IsArray())
                {
                    set_error(info.error, info.detail, "notArray", std::format("pack.json '{}' must be an array.", field),
                        {{"field", field}});
                    return false;
                }
                if (array->value.Size() > entry_limit - entries.size())
                {
                    const auto count = entries.size() + array->value.Size();
                    set_error(info.error, info.detail, "entryLimit",
                        std::format("pack.json lists {} entries; the limit is 4,096. List whole folders as folder entries: each counts as one (MLB The Show 24 Beta engine).",
                            count),
                        {{"count", std::to_string(count)}, {"limit", "4,096"}});
                    return false;
                }
                const bool file = field[0] == 'f';
                for (const auto& row : array->value.GetArray())
                {
                    if (!row.IsObject())
                    {
                        set_error(info.error, info.detail, "entryShape", std::format("Each '{}' entry needs a path and a source.", field),
                            {{"field", field}});
                        return false;
                    }
                    if (!add_entry(file ? 'F' : 'R', string_field(row, "path"), string_field(row, "source"),
                                   field, folder, base, game, destinations, entries, info.error, info.detail, file))
                        return false;
                    if (entries.back().folder) ++info.folders;
                }
            }
            info.no_op = entries.empty();
            return true;
        }

        std::optional<std::string> unreadable_pack_source(const std::filesystem::path& pack,
                                                          const std::vector<overlay_entry>& entries)
        {
            std::set<std::filesystem::path> checked;
            const auto readable = [&](const std::filesystem::path& path)
            {
                if (!checked.insert(path).second) return true;
                const paths::handle file(CreateFileW(path.c_str(), GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                    FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
                FILE_ATTRIBUTE_TAG_INFO attributes{};
                return file && GetFileInformationByHandleEx(file.get(), FileAttributeTagInfo, &attributes, sizeof(attributes)) &&
                    !(attributes.FileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE));
            };
            for (const auto& entry : entries)
            {
                if (entry.kind != 'F') continue;
                const std::filesystem::path source(paths::extended(pack / utils::string::utf8_to_path(entry.source)));
                if (!entry.folder)
                {
                    if (!readable(source)) return entry.source;
                    continue;
                }
                std::error_code ec;
                for (auto it = std::filesystem::recursive_directory_iterator(source, ec);
                     !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec))
                {
                    if (it->is_directory(ec)) continue;
                    if (ec || !readable(it->path()))
                        return entry.source + '/' +
                            utils::string::convert(it->path().lexically_relative(source).generic_wstring());
                }
                if (ec) return entry.source;
            }
            return std::nullopt;
        }

        bool base_has_file(const std::filesystem::path& path)
        {
            auto file = paths::inspect(path, true);
            while (!file.present && file.error == paths::path_error::none)
            {
                // Ordinary Windows directories already match case-insensitively. NTFS can opt
                // individual directories into case-sensitive lookups, so fold the name there.
                ULONG case_sensitive{};
                if (!GetFileInformationByHandleEx(file.pins.back().get(), FileCaseSensitiveInfo,
                    &case_sensitive, sizeof(case_sensitive)) || !(case_sensitive & 1)) return false;
                const auto missing = file.path.lexically_relative(file.existing);
                auto part = missing.begin();
                std::error_code ec;
                std::filesystem::path match;
                for (auto it = std::filesystem::directory_iterator(paths::extended(file.existing), ec);
                     !ec && it != std::filesystem::directory_iterator(); it.increment(ec))
                {
                    const auto name = it->path().filename();
                    if (CompareStringOrdinal(part->c_str(), -1, name.c_str(), -1, TRUE) == CSTR_EQUAL)
                    {
                        match = name;
                        break;
                    }
                }
                if (match.empty() || match == *part) return false;
                auto retry = file.existing / match;
                while (++part != missing.end()) retry /= *part;
                auto checked = paths::inspect(retry, true);
                if (!checked.present && checked.existing == file.existing) return false;
                file = std::move(checked);
            }
            return file.present && file.error == paths::path_error::none && !file.directory;
        }

        bool warn_about_rosters(std::string_view game, const std::vector<overlay_entry>& entries)
        {
            if (game != "show23" && game != "show24") return false;
            bool has_default = false;
            bool has_live = false;
            for (const auto& mapping : entries)
            {
                const auto destination = lower(mapping.path);
                has_default |= destination == "frontend/stats/roster.dat";
                has_live |= destination == "frontend/stats/roster_live.dat";
            }
            return game == "show23" ? has_default && !has_live : has_default != has_live;
        }

        mod_info describe(const std::filesystem::path& folder, const order_entry& entry, const std::filesystem::path& base,
                          std::string_view game = {}, bool folder_files = false,
                          const path_names& edition_built = {}, const path_names& edition_menus = {})
        {
            mod_info info{entry.name, entry.enabled};
            info.builtin = pack_order::is_builtin(entry.name);
            std::vector<overlay_entry> entries;
            if (!read_pack(folder / utils::string::utf8_to_path(entry.name), base, info, entries, game)) return info;
            if (!info.builtin && !folder_files &&
                std::ranges::any_of(entries, [](const overlay_entry& value) { return value.folder; }))
            {
                const bool show26 = game == "show26";
                set_error(info.error, info.detail, show26 ? "folderShow26" : "folderNeedsUpdate",
                    show26 ? folder_needs_update_show26 : folder_needs_update);
                return info;
            }
            info.roster_warning = info.enabled && warn_about_rosters(game, entries);
            if (!edition_built.empty() || !edition_menus.empty())
            {
                for (const auto& mapping : entries)
                {
                    const auto path = utils::string::utf8_to_path(mapping.path).native();
                    // A menu entry is skipped at Play, so it never replaces the edition's file.
                    if (edition_menus.contains(path)) ++info.edition_menus;
                    else if (edition_built.contains(path)) ++info.edition_replacements;
                }
            }
            if (base.empty() || info.auto_mapped || info.no_op) return info;
            for (const auto& mapping : entries)
            {
                if (mapping.kind != 'F' || mapping.folder || base_has_file(base / utils::string::utf8_to_path(mapping.path))) continue;
                ++info.missing_destination_count;
                if (info.missing_destinations.size() < missing_destination_limit)
                    info.missing_destinations.push_back(mapping.path);
            }
            info.no_op = info.missing_destination_count == entries.size();
            return info;
        }

        // Accept a pack at the root or in one top-level wrapper folder.
        std::optional<std::filesystem::path> find_content_root(const std::filesystem::path& staging)
        {
            if (has_pack_manifest(staging)) return staging;
            std::optional<std::filesystem::path> root;
            for (const auto& entry : std::filesystem::directory_iterator(staging))
            {
                if (!entry.is_directory() || !has_pack_manifest(entry.path())) continue;
                if (root) return std::nullopt;
                root = entry.path();
            }
            return root;
        }

        std::string unique_name(const std::filesystem::path& folder, const std::string& wanted)
        {
            const auto base = wanted.empty() ? std::string("Mod") : wanted;
            auto name = base;
            // The built-in pack's name is reserved even while its folder is absent.
            for (int n = 2; pack_order::is_builtin(name) || std::filesystem::exists(folder / utils::string::utf8_to_path(name)); ++n)
            {
                name = std::format("{} ({})", base, n);
            }
            return name;
        }

        std::filesystem::path make_staging(const std::filesystem::path& folder)
        {
            std::random_device device{};
            return folder / utils::string::utf8_to_path(std::format("{}{:08x}", staging_prefix, device()));
        }

        std::filesystem::path make_faces_temp(const std::filesystem::path& folder)
        {
            std::random_device device{};
            return folder / utils::string::utf8_to_path(std::format("{}{:08x}{:08x}", faces_temp_prefix, device(), device()));
        }

        // Leftovers of an interrupted face import or swap. The caller holds the game's activity lock.
        void remove_faces_temps(const std::filesystem::path& folder)
        {
            std::error_code ec;
            std::vector<std::filesystem::path> found;
            for (const auto& item : std::filesystem::directory_iterator(folder, ec))
            {
                const auto name = utils::string::path_to_utf8(item.path().filename());
                if (name.starts_with(faces_temp_prefix) && parts::ordinary_path(item.path())) found.push_back(item.path());
            }
            for (const auto& path : found) std::filesystem::remove_all(path, ec);
        }

        bool find_entry(std::vector<order_entry>& entries, const std::string& name, order_entry*& found)
        {
            for (auto& entry : entries)
            {
                if (lower(entry.name) == lower(name))
                {
                    found = &entry;
                    return true;
                }
            }
            return false;
        }

        // Checks the one pack in `staging` and moves it into the mods folder, switched on. `fallback` names
        // a pack that lies at the root of the staging folder.
        std::optional<std::string> publish_staged(const std::filesystem::path& folder, const std::filesystem::path& staging,
                                                  const std::filesystem::path& fallback, const std::filesystem::path& base,
                                                  const bool folder_files, const std::string_view game,
                                                  std::string& error, error_detail& code)
        {
            const auto root = find_content_root(staging);
            if (!root)
            {
                set_error(error, code, "noPack", "The selected ZIP or folder must contain one content pack with a pack.json file.");
                return std::nullopt;
            }
            mod_info info;
            std::vector<overlay_entry> entries;
            if (!read_pack(*root, base, info, entries, game))
            {
                error = std::move(info.error);
                code = std::move(info.detail);
                return std::nullopt;
            }
            if (!folder_files && std::ranges::any_of(entries, [](const overlay_entry& entry) { return entry.folder; }))
            {
                const bool show26 = game == "show26";
                set_error(error, code, show26 ? "folderShow26" : "folderNeedsUpdate",
                    show26 ? folder_needs_update_show26 : folder_needs_update);
                return std::nullopt;
            }
            std::error_code fs_error;
            const auto wanted = sanitize_name(utils::string::path_to_utf8(*root == staging ?
                fallback : root->filename()));

            std::lock_guard lock(mutex_);
            const auto name = unique_name(folder, wanted);
            if (!paths::component_from_utf8(name) || std::ranges::any_of(entries, [&](const auto& entry)
                {
                    if (entry.kind != 'F') return false;
                    const auto below = entry.folder ? entry.longest_child + 1 : 0;
                    return name.size() + 1 + entry.source.size() + below > path_limit;
                }))
            {
                set_error(error, code, "nameTooLong", "The pack folder or one of its file paths is too long or unsafe.");
                return std::nullopt;
            }
            std::filesystem::rename(*root, folder / utils::string::utf8_to_path(name), fs_error);
            if (fs_error)
            {
                set_error(error, code, "move", "The mod could not be moved into the mods folder.");
                return std::nullopt;
            }

            reconcile(folder);
            return name;
        }
    }

    std::string sanitize_name(std::string name)
    {
        std::string result;
        for (const char c : name)
        {
            if (static_cast<unsigned char>(c) < 32 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos)
            {
                continue;
            }
            result += c;
        }
        // Cut at a character boundary: never before a UTF-8 continuation byte.
        if (result.size() > 100)
        {
            auto cut = std::size_t{100};
            while (cut > 0 && (static_cast<unsigned char>(result[cut]) & 0xc0) == 0x80) --cut;
            result.resize(cut);
        }
        while (!result.empty() && (result.back() == '.' || result.back() == ' '))
        {
            result.pop_back();
        }
        while (!result.empty() && (result.front() == '.' || result.front() == ' '))
        {
            result.erase(result.begin());
        }
        return result;
    }

    std::filesystem::path mods_folder(const std::filesystem::path& game_dir)
    {
        return game_dir / L"data" / L"mods";
    }

    std::vector<mod_info> list(const std::filesystem::path& game_dir, const std::filesystem::path& base, std::string_view game,
                               bool folder_files, const edition_files* edition)
    {
        std::lock_guard lock(mutex_);
        const auto folder = mods_folder(game_dir);
        std::vector<mod_info> mods;
        if (!parts::ordinary_path(folder) || !utils::io::directory_exists(folder))
        {
            return mods;
        }

        const auto edition_built = edition ? path_set(edition->built) : path_names{};
        const auto edition_menus = edition ? path_set(edition->menus) : path_names{};
        for (const auto& entry : reconcile(folder))
        {
            mods.push_back(describe(folder, entry, base, game, folder_files, edition_built, edition_menus));
        }
        return mods;
    }

    bool set_enabled(const std::filesystem::path& game_dir, const std::string& name, const bool enabled, std::string& error,
                     const std::filesystem::path& base, bool folder_files, std::string_view game)
    {
        std::lock_guard lock(mutex_);
        const auto folder = mods_folder(game_dir);
        auto entries = reconcile(folder);
        order_entry* entry = nullptr;
        if (!find_entry(entries, name, entry))
        {
            error = "That mod is no longer installed.";
            return false;
        }

        if (enabled)
        {
            error = describe(folder, *entry, base, game, folder_files).error;
            if (!error.empty()) return false;
        }
        entry->enabled = enabled;
        if (!write_order(folder, entries))
        {
            error = "Could not save the load order.";
            return false;
        }
        return true;
    }

    bool set_order(const std::filesystem::path& game_dir, const std::vector<std::string>& names, std::string& error)
    {
        std::lock_guard lock(mutex_);
        const auto folder = mods_folder(game_dir);
        auto entries = reconcile(folder);

        std::vector<order_entry> reordered;
        for (const auto& name : names)
        {
            order_entry* entry = nullptr;
            if (find_entry(entries, name, entry) && std::ranges::none_of(reordered, [&](const auto& e) { return lower(e.name) == lower(name); }))
            {
                reordered.push_back(*entry);
            }
        }
        for (const auto& entry : entries) // anything the request left out keeps its relative place at the end
        {
            if (std::ranges::none_of(reordered, [&](const auto& e) { return lower(e.name) == lower(entry.name); }))
            {
                reordered.push_back(entry);
            }
        }
        // The built-in pack stays first whatever the request says.
        std::ranges::stable_partition(reordered, [](const order_entry& e) { return pack_order::is_builtin(e.name); });

        if (!write_order(folder, reordered))
        {
            error = "Could not save the load order.";
            return false;
        }
        return true;
    }

    namespace
    {
        struct copy_state
        {
            const std::function<void(std::uint64_t, std::uint64_t)>& progress;
            std::uint64_t before, total, reported{};
        };

        DWORD CALLBACK copied(LARGE_INTEGER, const LARGE_INTEGER done, LARGE_INTEGER, LARGE_INTEGER, DWORD, DWORD, HANDLE, HANDLE, void* opaque)
        {
            auto& state = *static_cast<copy_state*>(opaque);
            const auto now = state.before + static_cast<std::uint64_t>(done.QuadPart);
            if (state.progress && now <= state.total && (now == state.total || now - state.reported >= 8ull * 1024 * 1024))
            {
                state.reported = now;
                state.progress(now, state.total);
            }
            return PROGRESS_CONTINUE;
        }
    }

    std::optional<std::string> import(const std::filesystem::path& game_dir, const std::filesystem::path& source, const bool is_zip, std::string& error,
                                      const std::filesystem::path& base, const archive::secret* password, error_detail* detail,
                                      const bool folder_files, const std::string_view game, const import_extras& extras)
    {
        namespace paths = show23::input_paths;
        error_detail ignored_detail;
        auto& code = detail ? *detail : ignored_detail;
        code = {};
        const auto folder = mods_folder(game_dir);
        const auto destination = paths::inspect(folder, true);
        if (destination.error != paths::path_error::none || (destination.present && !destination.directory))
        {
            set_error(error, code, "modsFolderUnsafe", "The mods folder is unsafe.");
            return std::nullopt;
        }

        // Stage on the destination volume, so publishing a validated pack is a rename.
        const auto staging = make_staging(folder);
        bool owns_staging = false;
        const auto cleanup = utils::finally([&]
        {
            if (owns_staging)
            {
                std::error_code ignored;
                std::filesystem::remove_all(staging, ignored);
            }
        });

        if (is_zip)
        {
            // Player archives: legacy names are decoded and WinZip AES entries accepted.
            archive::zip_failure failure;
            const archive::extract_options options{{.player_names = true, .allow_aes = true}, password, extras.progress};
            auto limits = pack_limits;
            limits.reserve_bytes = extras.reserve_bytes;
            error = archive::extract_zip(source, staging, limits, "mod ZIP", {}, options, &failure);
            if (!error.empty())
            {
                code = {failure.code, {}};
                if (failure.code == "diskSpace") code.values.emplace_back("bytes", std::to_string(failure.needed));
                if (!failure.name.empty()) code.values.emplace_back("name", failure.name);
                return std::nullopt;
            }
            owns_staging = true;
        }
        else
        {
            if (!utils::io::directory_exists(source))
            {
                set_error(error, code, "folderMissing", "The selected folder could not be found.");
                return std::nullopt;
            }
            if (utils::io::is_inside_folder(folder, source) || utils::io::is_inside_folder(source, folder))
            {
                set_error(error, code, "folderInsideMods", "Pick a folder outside the game's mods folder.");
                return std::nullopt;
            }
            mod_info checked;
            if (!inspect_pack_files(source, checked, error, code)) return std::nullopt;
            const auto needed = checked.size > UINT64_MAX - extras.reserve_bytes ? UINT64_MAX : checked.size + extras.reserve_bytes;
            const auto no_space = [&]
            {
                set_error(error, code, "diskSpace", "There is not enough free disk space to copy the pack and keep the disk reserve.",
                    {{"bytes", std::to_string(needed)}});
                return std::nullopt;
            };
            const auto free = paths::free_space(destination.existing);
            if (!free || *free < needed) return no_space();
            copy_state state{extras.progress, 0, checked.size};
            try
            {
                // Keep the folder's own name as the wrapper, as a zip of it would have.
                const auto parent = paths::ensure_directory(folder);
                if (!parent.directory || parent.error != paths::path_error::none ||
                    !std::filesystem::create_directory(staging))
                {
                    set_error(error, code, "staging", "Could not create the mod staging folder.");
                    return std::nullopt;
                }
                owns_staging = true;
                const auto wrapper = staging / source.filename();
                std::filesystem::create_directories(wrapper);
                for (const auto& entry : std::filesystem::recursive_directory_iterator(source))
                {
                    if (!parts::ordinary_path(entry.path()))
                    {
                        set_error(error, code, "linkedFiles", "Choose a pack without linked files or folders.");
                        return std::nullopt;
                    }
                    const auto dst = wrapper / entry.path().lexically_relative(source);
                    if (entry.is_directory()) std::filesystem::create_directory(dst);
                    else if (entry.is_regular_file())
                    {
                        const auto size = entry.file_size();
                        if (!CopyFileExW(paths::extended(entry.path()).c_str(), paths::extended(dst).c_str(), copied, &state, nullptr,
                                         COPY_FILE_FAIL_IF_EXISTS))
                        {
                            const auto reason = GetLastError();
                            if (reason == ERROR_DISK_FULL || reason == ERROR_HANDLE_DISK_FULL) return no_space();
                            set_error(error, code, "copyFolder", "The folder could not be copied.");
                            return std::nullopt;
                        }
                        state.before += size;
                    }
                }
            }
            catch (const std::exception&)
            {
                set_error(error, code, "copyFolder", "The folder could not be copied.");
                return std::nullopt;
            }
        }

        return publish_staged(folder, staging, is_zip ? source.stem() : source.filename(), base, folder_files, game, error, code);
    }

    void remove_unfinished_imports(const std::filesystem::path& game_dir)
    {
        const auto folder = paths::inspect(mods_folder(game_dir), true);
        if (folder.error != paths::path_error::none || !folder.directory) return;
        std::error_code error;
        std::vector<std::filesystem::path> found;
        for (std::filesystem::directory_iterator it(folder.path, error), end; !error && it != end; it.increment(error))
        {
            const auto name = utils::string::path_to_utf8(it->path().filename());
            const std::string_view prefix = staging_prefix;
            if (name.starts_with(prefix) && name.size() == prefix.size() + 8 &&
                name.find_first_not_of("0123456789abcdef", prefix.size()) == std::string::npos && parts::ordinary_path(it->path()))
                found.push_back(it->path());
        }
        for (const auto& path : found) std::filesystem::remove_all(path, error);
    }

    std::optional<std::string> import_made(const std::filesystem::path& game_dir, const std::string_view name,
                                           const std::function<bool(const std::filesystem::path& pack, error_detail& detail)>& make,
                                           std::string& error, const std::filesystem::path& base, error_detail& detail,
                                           const std::string_view game)
    {
        detail = {};
        const auto folder = paths::ensure_directory(mods_folder(game_dir));
        if (folder.error != paths::path_error::none || !folder.directory)
        {
            set_error(error, detail, "modsFolderUnsafe", "The mods folder is unsafe.");
            return std::nullopt;
        }
        const auto staging = make_staging(folder.path);
        std::error_code failed;
        if (!std::filesystem::create_directory(staging, failed) || failed)
        {
            set_error(error, detail, "staging", "Could not create the mod staging folder.");
            return std::nullopt;
        }
        const auto cleanup = utils::finally([&]
        {
            std::error_code ignored;
            std::filesystem::remove_all(staging, ignored);
        });
        const auto pack = staging / utils::string::utf8_to_path(std::string(name));
        if (!make(pack, detail))
        {
            error = "The mod could not be made.";
            return std::nullopt;
        }
        return publish_staged(folder.path, staging, pack.filename(), base, false, game, error, detail);
    }

    std::optional<std::string> build_overlay(const std::filesystem::path& root, const std::vector<std::string>& files,
                                             const std::string_view source_prefix)
    {
        if (files.empty() || files.size() > entry_limit) return std::nullopt;
        const auto prefix = utils::string::path_to_utf8(root).size() + 2;
        path_names destinations;
        std::string result = "BBMODS1\n";
        for (const auto& path : files)
        {
            const auto target = relative_path(path);
            auto source = std::string(source_prefix) + path;
            if (!target || !relative_path(source) || prefix + source.size() >= host_path_limit ||
                !destinations.insert(target->native()).second) return std::nullopt;
            result += std::format("F\t{}\t{}\n", path, source);
        }
        return result;
    }

    std::optional<overlay> build_overlay(const std::filesystem::path& game_dir, const std::filesystem::path& base,
                                         std::string& error, const builtin_policy* policy, const std::string_view game,
                                         const edition_files* edition, const std::string_view edition_version,
                                         bool probe_sources)
    {
        std::lock_guard lock(mutex_);
        error.clear();
        const auto folder = paths::inspect(mods_folder(game_dir), true);
        if (folder.error != paths::path_error::none || (folder.present && !folder.directory))
        {
            error = "The mods folder is unsafe.";
            return std::nullopt;
        }
        overlay result;
        if (!folder.present) return result;
        const auto edition_menus = edition ? path_set(edition->menus) : path_names{};

        struct candidate
        {
            std::string name;
            std::vector<overlay_entry> entries;
        };
        std::vector<candidate> candidates;
        for (const auto& pack : pack_order::current(folder.path))
        {
            if (!pack.enabled) continue;
            const bool builtin = pack_order::is_builtin(pack.name);
            mod_info info;
            std::vector<overlay_entry> entries;
            const auto pack_folder = folder.path / utils::string::utf8_to_path(pack.name);
            if (!read_pack(pack_folder, base, info, entries, game))
            {
                if (edition && (info.detail.code == "entryLimit" || info.detail.code == "autoLimit"))
                {
                    result.edition_limit = true;
                    return result;
                }
                skipped_pack skip{pack.name, std::move(info.error)};
                skip.detail = std::move(info.detail);
                skip.code = skip.detail.code;
                result.skipped.push_back(std::move(skip));
                continue;
            }
            if (entries.empty())
            {
                result.skipped.push_back({pack.name, no_op_reason, true});
                continue;
            }
            if (!builtin && !(policy && policy->folder_files) &&
                std::ranges::any_of(entries, [](const overlay_entry& entry) { return entry.folder; }))
            {
                const bool show26 = game == "show26";
                skipped_pack skip{pack.name, show26 ? folder_needs_update_show26 : folder_needs_update};
                skip.code = show26 ? "folderShow26" : "folderNeedsUpdate";
                skip.detail = {skip.code, {}};
                result.skipped.push_back(std::move(skip));
                continue;
            }
            if (!edition_menus.empty())
            {
                result.edition_menus += std::erase_if(entries, [&](const auto& entry)
                {
                    return edition_menus.contains(utils::string::utf8_to_path(entry.path).native());
                });
                if (entries.empty()) continue;
            }
            if (probe_sources)
            {
                if (auto path = unreadable_pack_source(pack_folder, entries))
                {
                    skipped_pack skip{pack.name,
                        std::format("{} can't be read. Another program may be using it.", *path), false, "sourceLocked"};
                    skip.detail = {skip.code, {{"path", std::move(*path)}}};
                    result.skipped.push_back(std::move(skip));
                    continue;
                }
            }
            candidates.push_back({pack.name, std::move(entries)});
        }

        // The built-in pack goes in whole or not at all: its rosters name players whose heads it carries.
        if (!candidates.empty() && pack_order::is_builtin(candidates.front().name))
        {
            const auto& name = candidates.front().name;
            skipped_pack skip{name};
            if (!policy || !policy->folder_files)
            {
                skip.code = "facesNeedsUpdate";
                skip.reason = "The face import needs a newer Show 24 engine and server.";
            }
            else if (auto reason = policy->check ? policy->check(folder.path / utils::string::utf8_to_path(name)) : std::string{};
                     !reason.empty())
            {
                skip.code = "facesRepair";
                skip.reason = std::move(reason);
            }
            else
            {
                const auto& own = candidates.front().entries;
                for (auto other = candidates.begin() + 1; other != candidates.end() && skip.code.empty(); ++other)
                    for (const auto& entry : other->entries)
                        if (std::ranges::any_of(own, [&](const overlay_entry& mine)
                            {
                                if (mine.folder) return false;
                                const auto path = lower(mine.path);
                                const auto other_path = lower(entry.path);
                                return path == other_path || (entry.folder && path_prefix(other_path, path));
                            }))
                        {
                            skip.code = "facesConflict";
                            skip.other = other->name;
                            skip.reason = std::format("'{}' also replaces {}; the face import is off for this session.",
                                other->name, entry.path);
                            break;
                        }
            }
            if (!skip.code.empty())
            {
                // First, so the Play page names it.
                result.skipped.insert(result.skipped.begin(), std::move(skip));
                candidates.erase(candidates.begin());
            }
        }

        const auto manifest_root = edition ? folder.path.parent_path() : folder.path;
        const auto pack_root_bytes = utils::string::path_to_utf8(manifest_root).size();
        const auto base_root_bytes = utils::string::path_to_utf8(base).size();
        auto used = edition ? edition->built.size() : std::size_t{};
        for (auto& pack : candidates)
        {
            if (used > entry_limit || pack.entries.size() > entry_limit - used)
            {
                if (edition)
                {
                    result.edition_limit = true;
                    return result;
                }
                const auto total = used + pack.entries.size();
                skipped_pack skip{pack.name,
                    std::format("Turned off for this session: enabled mods would use {} of 4,096 entries. Turn off another mod or use folder entries.",
                        total)};
                skip.code = "overlayLimit";
                skip.detail = {"overlayLimit", {{"count", std::to_string(pack.entries.size())},
                    {"used", std::to_string(used)}, {"limit", "4,096"}, {"total", std::to_string(total)}}};
                result.skipped.push_back(std::move(skip));
                continue;
            }
            std::string records;
            std::string failure;
            for (const auto& entry : pack.entries)
            {
                const auto source = entry.kind == 'F' ?
                    (edition ? "mods/" : "") + pack.name + '/' + entry.source : entry.source;
                const auto prefix_bytes = entry.kind == 'F' ? pack_root_bytes + 2 : base_root_bytes + 1;
                // A folder record resolves to its files: count the longest path below it as well.
                const auto below = entry.folder ? entry.longest_child + 1 : 0;
                if (!relative_path(source) || prefix_bytes + source.size() + below >= host_path_limit)
                {
                    failure = "A resolved file path is too long or unsafe.";
                    break;
                }
                records += std::format("{}\t{}\t{}\n", entry.kind, entry.path, source);
            }
            if (!failure.empty())
            {
                result.skipped.push_back({pack.name, std::move(failure)});
                continue;
            }
            if (result.manifest.empty())
            {
                if (edition)
                {
                    const auto required = build_overlay(manifest_root, edition->built,
                        std::format("edition-pack/{}/files/", edition_version));
                    if (!required)
                    {
                        error = "Could not combine the International Classic files with the enabled packs.";
                        return std::nullopt;
                    }
                    result.manifest = *required;
                }
                else result.manifest = "BBMODS1\n";
            }
            result.manifest += records;
            result.packs.push_back(pack.name);
            used += pack.entries.size();
        }
        return result;
    }

    std::optional<std::filesystem::path> make_builtin_staging(const std::filesystem::path& game_dir, std::string& error)
    {
        std::lock_guard lock(mutex_);
        const auto parent = paths::ensure_directory(mods_folder(game_dir));
        if (!parent.directory || parent.error != paths::path_error::none)
        {
            error = "The mods folder is unsafe.";
            return std::nullopt;
        }
        remove_faces_temps(parent.path);
        for (int attempt = 0; attempt != 8; ++attempt)
        {
            const auto staging = make_faces_temp(parent.path);
            std::error_code ec;
            if (std::filesystem::create_directory(staging, ec) && !ec) return staging;
        }
        error = "Could not create the mod staging folder.";
        return std::nullopt;
    }

    bool publish_builtin(const std::filesystem::path& game_dir, const std::filesystem::path& staging,
                         const std::function<bool(const std::filesystem::path&)>& generated, std::string& error)
    {
        std::lock_guard lock(mutex_);
        const auto folder = mods_folder(game_dir);
        const auto target = folder / utils::string::utf8_to_path(std::string(pack_order::builtin_faces));
        std::error_code same_error;
        if (!parts::ordinary_path(folder) || !parts::ordinary_path(staging) ||
            !std::filesystem::equivalent(staging.parent_path(), folder, same_error) || !has_pack_manifest(staging))
        {
            error = "The generated face pack is incomplete.";
            return false;
        }
        auto entries = reconcile(folder);
        std::error_code ec;
        std::optional<std::filesystem::path> retired;
        if (std::filesystem::exists(target, ec))
        {
            if (!parts::ordinary_path(target))
            {
                error = "The face pack folder is unsafe.";
                return false;
            }
            if (!generated(target))
            {
                // A player's pack that took the name before it was reserved: keep it, renamed.
                const auto kept = unique_name(folder, "Faces pack");
                std::filesystem::rename(target, folder / utils::string::utf8_to_path(kept), ec);
                if (ec)
                {
                    error = "The existing pack with the face import's name could not be moved.";
                    return false;
                }
                for (auto& entry : entries)
                    if (pack_order::is_builtin(entry.name)) entry.name = kept;
                if (!write_order(folder, entries))
                {
                    error = "Could not save the load order.";
                    return false;
                }
            }
            else
            {
                retired = make_faces_temp(folder);
                std::filesystem::rename(target, *retired, ec);
                if (ec)
                {
                    error = "The face pack is in use. Close the game and try again.";
                    return false;
                }
            }
        }
        std::filesystem::rename(staging, target, ec);
        if (ec)
        {
            if (retired)
            {
                std::error_code ignored;
                std::filesystem::rename(*retired, target, ignored);
            }
            error = "The face pack could not be moved into the mods folder.";
            return false;
        }
        if (retired) std::filesystem::remove_all(*retired, ec);
        reconcile(folder);
        return true;
    }

    bool remove_builtin(const std::filesystem::path& game_dir, std::string& error)
    {
        std::lock_guard lock(mutex_);
        const auto folder = mods_folder(game_dir);
        const auto target = folder / utils::string::utf8_to_path(std::string(pack_order::builtin_faces));
        std::error_code ec;
        if (!std::filesystem::exists(target, ec)) return true;
        if (!parts::ordinary_path(target))
        {
            error = "The face pack folder is unsafe.";
            return false;
        }
        // Rename first, so a pack that cannot be fully deleted no longer counts as the face import.
        const auto retired = make_faces_temp(folder);
        std::filesystem::rename(target, retired, ec);
        if (ec)
        {
            error = "The face pack is in use. Close the game and try again.";
            return false;
        }
        std::filesystem::remove_all(retired, ec);
        reconcile(folder);
        return true;
    }

    bool uninstall(const std::filesystem::path& game_dir, const std::string& name, std::string& error)
    {
        std::lock_guard lock(mutex_);
        const auto folder = mods_folder(game_dir);
        const auto target = (folder / utils::string::utf8_to_path(name)).lexically_normal();
        if (name.empty() || sanitize_name(name) != name || !parts::ordinary_path(target) ||
            !utils::io::is_inside_folder(target, folder) || !has_pack_manifest(target))
        {
            error = "That mod is no longer installed.";
            return false;
        }
        if (pack_order::is_builtin(name))
        {
            error = "Remove the face import from its own panel.";
            return false;
        }

        std::error_code fs_error;
        std::filesystem::remove_all(target, fs_error);
        if (fs_error)
        {
            error = "The mod's files could not all be removed. Close the game and try again.";
            return false;
        }

        reconcile(folder);
        return true;
    }
}
