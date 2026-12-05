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
#include <unordered_set>
#include <random>

namespace game_mods
{
    namespace
    {
        // Serialises changes to one game's mods folder (UI commands and the import thread).
        std::mutex mutex_;

        constexpr auto load_order_name = L"load-order.txt";
        constexpr auto staging_prefix = ".staging-";

        using order_entry = pack_order::entry;

        std::string lower(const std::string& text)
        {
            return utils::string::to_lower(text);
        }

        // Folder names Windows accepts, minus leading dots (reserved for staging).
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
            while (!result.empty() && (result.back() == '.' || result.back() == ' '))
            {
                result.pop_back();
            }
            while (!result.empty() && (result.front() == '.' || result.front() == ' '))
            {
                result.erase(result.begin());
            }
            if (result.size() > 100)
            {
                result.resize(100);
            }
            return result;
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
        constexpr archive::zip_limits pack_limits{};
        constexpr std::uint64_t pack_json_limit = 4ull * 1024 * 1024;
        constexpr std::size_t path_limit = 480;
        constexpr std::size_t entry_limit = 4096;
        constexpr std::size_t host_path_limit = 1024;

        struct overlay_entry
        {
            char kind;
            std::string path;
            std::string source;
        };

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

        bool inspect_pack_files(const std::filesystem::path& folder, mod_info& info, std::string& error)
        {
            const auto root = paths::inspect(folder);
            if (!root.directory || root.error != paths::path_error::none)
            {
                error = "The pack folder is missing or linked.";
                return false;
            }
            std::error_code ec;
            std::uint64_t count{};
            for (auto it = std::filesystem::recursive_directory_iterator(root.path, ec);
                 !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec))
            {
                if (++count > pack_limits.entries)
                {
                    error = "A pack may contain up to 32,768 files and folders.";
                    return false;
                }
                const auto attrs = GetFileAttributesW(paths::extended(it->path()).c_str());
                if (attrs == INVALID_FILE_ATTRIBUTES || attrs & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE))
                {
                    error = "Choose a pack without linked files or folders.";
                    return false;
                }
                if (attrs & FILE_ATTRIBUTE_DIRECTORY) continue;
                const auto size = it->file_size(ec);
                if (ec) break;
                if (size > pack_limits.file_bytes || size > pack_limits.total_bytes - info.size)
                {
                    error = "A pack may contain up to 16 GiB, with at most 4 GiB per file.";
                    return false;
                }
                ++info.files;
                info.size += size;
            }
            if (!ec) return true;
            error = "Could not read the pack folder.";
            return false;
        }

        std::string_view string_field(const rapidjson::Value& object, const char* key)
        {
            const auto value = object.FindMember(key);
            if (value == object.MemberEnd() || !value->value.IsString()) return {};
            return {value->value.GetString(), value->value.GetStringLength()};
        }

        bool read_pack(const std::filesystem::path& folder, const std::filesystem::path& base,
                       mod_info& info, std::vector<overlay_entry>& entries)
        {
            if (!inspect_pack_files(folder, info, info.error)) return false;
            const auto json = paths::inspect(folder / L"pack.json", false, true);
            if (!json.present || json.directory || json.error != paths::path_error::none || json.length > pack_json_limit)
            {
                info.error = "The pack needs an ordinary pack.json file of at most 4 MiB.";
                return false;
            }
            std::string text(static_cast<std::size_t>(json.length), '\0');
            if (!paths::read_at(json.pins.back().get(), 0, text))
            {
                info.error = "Could not read pack.json.";
                return false;
            }
            if (text.starts_with("\xEF\xBB\xBF")) text.erase(0, 3);
            rapidjson::Document document;
            document.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(text.data(), text.size());
            if (text.find('\0') != text.npos || document.HasParseError() || !document.IsObject())
            {
                info.error = "pack.json must contain a valid JSON object.";
                return false;
            }
            info.title = string_field(document, "name");
            info.version = string_field(document, "version");
            info.author = string_field(document, "author");
            info.description = string_field(document, "description");

            std::unordered_set<std::string> destinations;
            for (const char* field : {"files", "redirects"})
            {
                const auto array = document.FindMember(field);
                if (array == document.MemberEnd()) continue;
                if (!array->value.IsArray())
                {
                    info.error = std::format("pack.json '{}' must be an array.", field);
                    return false;
                }
                if (array->value.Size() > entry_limit - entries.size())
                {
                    info.error = "pack.json may contain up to 4,096 file and redirect entries.";
                    return false;
                }
                const bool file = field[0] == 'f';
                for (const auto& row : array->value.GetArray())
                {
                    if (!row.IsObject())
                    {
                        info.error = std::format("Each '{}' entry needs a path and a source.", field);
                        return false;
                    }
                    const auto path = string_field(row, "path");
                    const auto source = string_field(row, "source");
                    const auto target = relative_path(source);
                    if (!relative_path(path) || !target)
                    {
                        info.error = std::format("An entry in '{}' has an unsafe path. Use relative paths with '/' separators.", field);
                        return false;
                    }
                    if (!destinations.emplace(lower(std::string(path))).second)
                    {
                        info.error = std::format("The pack defines '{}' more than once.", path);
                        return false;
                    }
                    if (file || !base.empty())
                    {
                        const auto location = paths::inspect((file ? folder : base) / *target);
                        if (!location.present || location.error != paths::path_error::none || (file && location.directory))
                        {
                            info.error = std::format("{} source '{}' is missing or unsafe.",
                                file ? "Pack file" : "Game redirect", source);
                            return false;
                        }
                    }
                    entries.push_back({file ? 'F' : 'R', std::string(path), std::string(source)});
                }
            }
            return true;
        }

        mod_info describe(const std::filesystem::path& folder, const order_entry& entry, const std::filesystem::path& base)
        {
            mod_info info{entry.name, entry.enabled};
            std::vector<overlay_entry> entries;
            read_pack(folder / utils::string::utf8_to_path(entry.name), base, info, entries);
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
            for (int n = 2; std::filesystem::exists(folder / utils::string::utf8_to_path(name)); ++n)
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
    }

    std::filesystem::path mods_folder(const std::filesystem::path& game_dir)
    {
        return game_dir / L"data" / L"mods";
    }

    std::vector<mod_info> list(const std::filesystem::path& game_dir, const std::filesystem::path& base)
    {
        std::lock_guard lock(mutex_);
        const auto folder = mods_folder(game_dir);
        std::vector<mod_info> mods;
        if (!parts::ordinary_path(folder) || !utils::io::directory_exists(folder))
        {
            return mods;
        }

        for (const auto& entry : reconcile(folder))
        {
            mods.push_back(describe(folder, entry, base));
        }
        return mods;
    }

    bool set_enabled(const std::filesystem::path& game_dir, const std::string& name, const bool enabled, std::string& error,
                     const std::filesystem::path& base)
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
            error = describe(folder, *entry, base).error;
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

        if (!write_order(folder, reordered))
        {
            error = "Could not save the load order.";
            return false;
        }
        return true;
    }

    std::optional<std::string> import(const std::filesystem::path& game_dir, const std::filesystem::path& source, const bool is_zip, std::string& error,
                                      const std::filesystem::path& base)
    {
        namespace paths = show23::input_paths;
        const auto folder = mods_folder(game_dir);
        const auto destination = paths::inspect(folder, true);
        if (destination.error != paths::path_error::none || (destination.present && !destination.directory))
        {
            error = "The mods folder is unsafe.";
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
            error = archive::extract_zip(source, staging);
            if (!error.empty()) return std::nullopt;
            owns_staging = true;
        }
        else
        {
            if (!utils::io::directory_exists(source))
            {
                error = "The selected folder could not be found.";
                return std::nullopt;
            }
            if (utils::io::is_inside_folder(folder, source) || utils::io::is_inside_folder(source, folder))
            {
                error = "Pick a folder outside the game's mods folder.";
                return std::nullopt;
            }
            mod_info checked;
            if (!inspect_pack_files(source, checked, error)) return std::nullopt;
            try
            {
                // Keep the folder's own name as the wrapper, as a zip of it would have.
                const auto parent = paths::ensure_directory(folder);
                if (!parent.directory || parent.error != paths::path_error::none ||
                    !std::filesystem::create_directory(staging))
                {
                    error = "Could not create the mod staging folder.";
                    return std::nullopt;
                }
                owns_staging = true;
                const auto wrapper = staging / source.filename();
                std::filesystem::create_directories(wrapper);
                for (const auto& entry : std::filesystem::recursive_directory_iterator(source))
                {
                    if (!parts::ordinary_path(entry.path()))
                    {
                        error = "Choose a pack without linked files or folders.";
                        return std::nullopt;
                    }
                    const auto dst = wrapper / entry.path().lexically_relative(source);
                    if (entry.is_directory()) std::filesystem::create_directory(dst);
                    else if (entry.is_regular_file()) std::filesystem::copy_file(entry.path(), dst);
                }
            }
            catch (const std::exception&)
            {
                error = "The folder could not be copied.";
                return std::nullopt;
            }
        }

        const auto root = find_content_root(staging);
        if (!root)
        {
            error = "The selected ZIP or folder must contain one content pack with a pack.json file.";
            return std::nullopt;
        }
        mod_info info;
        std::vector<overlay_entry> entries;
        if (!read_pack(*root, base, info, entries))
        {
            error = std::move(info.error);
            return std::nullopt;
        }
        std::error_code fs_error;
        const auto wanted = sanitize_name(utils::string::path_to_utf8(*root == staging ?
            (is_zip ? source.stem() : source.filename()) : root->filename()));

        std::lock_guard lock(mutex_);
        const auto name = unique_name(folder, wanted);
        if (!paths::component_from_utf8(name) || std::ranges::any_of(entries, [&](const auto& entry)
            { return entry.kind == 'F' && name.size() + 1 + entry.source.size() > path_limit; }))
        {
            error = "The pack folder or one of its file paths is too long or unsafe.";
            return std::nullopt;
        }
        std::filesystem::rename(*root, folder / utils::string::utf8_to_path(name), fs_error);
        if (fs_error)
        {
            error = "The mod could not be moved into the mods folder.";
            return std::nullopt;
        }

        reconcile(folder);
        return name;
    }

    std::optional<overlay> build_overlay(const std::filesystem::path& game_dir, const std::filesystem::path& base,
                                         std::string& error)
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

        const auto pack_root_bytes = utils::string::path_to_utf8(folder.path).size();
        const auto base_root_bytes = utils::string::path_to_utf8(base).size();
        std::size_t used{};
        for (const auto& pack : pack_order::current(folder.path))
        {
            if (!pack.enabled) continue;
            mod_info info;
            std::vector<overlay_entry> entries;
            if (!read_pack(folder.path / utils::string::utf8_to_path(pack.name), base, info, entries))
            {
                result.skipped.push_back({pack.name, std::move(info.error)});
                continue;
            }
            if (entries.empty()) continue;
            if (entries.size() > entry_limit - used)
            {
                result.skipped.push_back({pack.name, "Enabled packs exceed the 4,096-entry limit."});
                continue;
            }
            std::string records;
            for (const auto& entry : entries)
            {
                const auto source = entry.kind == 'F' ? pack.name + '/' + entry.source : entry.source;
                const auto prefix_bytes = entry.kind == 'F' ? pack_root_bytes + 2 : base_root_bytes + 1;
                if (!relative_path(source) || prefix_bytes + source.size() >= host_path_limit)
                {
                    info.error = "A resolved file path is too long or unsafe.";
                    break;
                }
                records += std::format("{}\t{}\t{}\n", entry.kind, entry.path, source);
            }
            if (!info.error.empty())
            {
                result.skipped.push_back({pack.name, std::move(info.error)});
                continue;
            }
            if (result.manifest.empty()) result.manifest = "BBMODS1\n";
            result.manifest += records;
            result.packs.push_back(pack.name);
            used += entries.size();
        }
        return result;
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
