#include "std_include.hpp"
#include "portable_data.hpp"
#include "show23/input_paths.hpp"

#include <brand.hpp>
#include <utils/properties.hpp>
#include <utils/wine_mount.hpp>

namespace commands
{
    namespace
    {
        namespace fs = std::filesystem;
        namespace paths = show23::input_paths;

        struct copy_entry
        {
            fs::path relative;
            bool directory;
        };

        // What moves along when only the player's own data does: the settings, and the saves of outside games
        // (docs/outside-games.md#play). Their programs are downloads and can be fetched again.
        constexpr auto outside_saves = L"outside-saves";

        bool own_data(const fs::path& child)
        {
            return paths::contains(L"user", child) || paths::contains(outside_saves, child);
        }

        bool valid_root(const paths::location& root)
        {
            return root.error == paths::path_error::none && (!root.present || root.directory);
        }

        bool walk_tree(const fs::path& root, const fs::path& relative, std::vector<copy_entry>* entries, bool versioned,
                       unsigned depth = 0)
        {
            if (depth == 256) return false;
            const auto folder = paths::inspect(root / relative);
            if (!folder.directory || folder.error != paths::path_error::none) return false;
            std::error_code error;
            for (fs::directory_iterator it(folder.path, error), end; !error && it != end; it.increment(error))
            {
                const auto name = it->path().filename();
                const auto child = relative / name;
                const auto path = paths::relative_child(root, child);
                if (!path) return false;
                const auto full = paths::extended(*path);
                const auto attrs = GetFileAttributesW(full.c_str());
                if (attrs == INVALID_FILE_ATTRIBUTES ||
                    ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) && !utils::nt::is_wine_mount(full.c_str()))) return false;
                const bool directory = (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
                const bool skip = name == brand::portable_marker || name == L"data-moved.marker" ||
                    (name.extension() == L".log" && !paths::contains(outside_saves, child)) || child == fs::path(L"user") / L"cef-data" || child == L"updates";
                if (skip) continue;
                auto* copy = versioned && !own_data(child) ? nullptr : entries;
                if (copy) copy->push_back({child, directory});
                if (directory && !walk_tree(root, child, copy, versioned, depth + 1)) return false;
            }
            return !error;
        }

        bool copy_data_file(const fs::path& source, const fs::path& target)
        {
            const auto input = paths::inspect(source, false, true);
            if (input.error != paths::path_error::none || input.directory || input.links != 1) return false;
            const auto output = paths::inspect(target, true);
            if (output.error != paths::path_error::none || output.directory || output.links > 1) return false;
            return CopyFileW(paths::extended(input.path).c_str(), paths::extended(output.path).c_str(),
                !output.present) != FALSE;
        }

        // Saves can't be fetched again, so their copy is read back before the new place is used.
        bool same_file(const fs::path& a, const fs::path& b)
        {
            const auto first = paths::sha256(paths::inspect(a, false, true));
            return first && first == paths::sha256(paths::inspect(b, false, true));
        }

        bool create_marker(const fs::path& marker)
        {
            const auto parent = paths::ensure_directory(marker.parent_path());
            if (!parent.directory || parent.error != paths::path_error::none) return false;
            const auto path = parent.path / marker.filename();
            const auto existing = paths::inspect(path, true);
            if (existing.error != paths::path_error::none || existing.directory || existing.links > 1) return false;
            if (existing.present) return true;
            const paths::handle created(CreateFileW(paths::extended(path).c_str(), GENERIC_WRITE, 0, nullptr,
                CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            return static_cast<bool>(created);
        }
    }

    const char* switch_data_root(const fs::path& source, const fs::path& destination, bool to_portable, bool versioned)
    {
        const auto src = paths::inspect(source, true);
        const auto dst = paths::inspect(destination, true);
        if (!valid_root(src) || !valid_root(dst) || paths::contains(src.path, dst.path) || paths::contains(dst.path, src.path))
            return "copy-failed";

        std::vector<copy_entry> entries;
        if ((src.present && !walk_tree(src.path, {}, &entries, versioned)) ||
            (dst.present && !walk_tree(dst.path, {}, nullptr, versioned))) return "copy-failed";
        // Check every mapped destination before starting a copy, including type conflicts and hard links.
        for (const auto& entry : entries)
        {
            const auto target = paths::relative_child(dst.path, entry.relative);
            if (!target) return "copy-failed";
            const auto output = paths::inspect(*target, true);
            if (output.error != paths::path_error::none ||
                (output.present && (output.directory != entry.directory || (!output.directory && output.links > 1))))
                return "copy-failed";
        }
        const auto root = paths::ensure_directory(dst.path);
        if (!root.directory || root.error != paths::path_error::none) return "not-writable";
        for (const auto& entry : entries)
        {
            const auto input = paths::relative_child(src.path, entry.relative);
            const auto output = paths::relative_child(root.path, entry.relative);
            if (!input || !output) return "copy-failed";
            if (entry.directory)
            {
                const auto source_dir = paths::inspect(*input);
                if (!source_dir.directory || source_dir.error != paths::path_error::none) return "copy-failed";
                if (!paths::ensure_directory(*output).directory) return "copy-failed";
            }
            else if (!copy_data_file(*input, *output) ||
                (paths::contains(outside_saves, entry.relative) && !same_file(*input, *output))) return "copy-failed";
        }

        const auto marker = (to_portable ? root.path : src.path) / brand::portable_marker;
        if (to_portable)
        {
            if (!create_marker(marker)) return "copy-failed";
        }
        else if (!DeleteFileW(paths::extended(marker).c_str()))
        {
            const auto error = GetLastError();
            if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) return "copy-failed";
        }

        // Legacy startup clears the previous data root only after the new location is selected.
        if (!versioned) create_marker(utils::properties::get_move_marker(root.path));
        return nullptr;
    }
}
