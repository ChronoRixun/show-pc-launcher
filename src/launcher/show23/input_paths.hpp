#pragma once

#include "setup.hpp"

#include <Windows.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <span>
#include <string_view>
#include <vector>

namespace show23::input_paths
{
    enum class path_error { none, missing, reparse, access, not_directory };
    enum class write_policy { replace, create_only, replace_empty };

    class handle
    {
    public:
        handle() = default;
        explicit handle(HANDLE value);
        ~handle();
        handle(handle&& other) noexcept;
        handle& operator=(handle&& other) noexcept;

        HANDLE get() const { return value_; }
        explicit operator bool() const { return value_ != INVALID_HANDLE_VALUE && value_ != nullptr; }

    private:
        HANDLE value_{INVALID_HANDLE_VALUE};
    };

    struct location
    {
        // Each handle denies rename/delete of a checked component while its descendants are used.
        std::vector<handle> pins;
        fs::path path;
        fs::path existing;
        path_error error{};
        bool present{};
        bool directory{};
        std::uint64_t length{};
        DWORD links{};
        // Captured at the failed system call. Validation failures have no Windows error.
        DWORD windows_error{};
    };

    std::wstring extended(const fs::path& path);
    std::optional<fs::path> component_from_utf8(std::string_view name);
    std::optional<fs::path> relative_child(const fs::path& root, const fs::path& relative);
    std::optional<std::string> sha256(const location& file, const std::function<bool()>& cancel = {});
    location ensure_directory(const fs::path& path);
    bool atomically_write(const location& parent, const fs::path& name, const std::string& text,
                          write_policy policy = write_policy::replace);
    bool fixed_drive(const fs::path& path);
    // read_file pins the last component for reading and, by default, keeps writers out while the pin is held.
    // allow_writers lets another process write, replace or delete the file meanwhile: for a file the launcher
    // only polls and whose content it validates (a torn read is simply skipped), such as an import manifest.
    location inspect(const fs::path& path, bool allow_missing = false, bool read_file = false, bool allow_writers = false);
    bool contains(const fs::path& directory, const fs::path& path);
    bool read_at(HANDLE file, std::uint64_t offset, std::span<char> out, DWORD* windows_error = nullptr);
    struct folder_totals
    {
        std::uint64_t files{}, bytes{};
        // Of those files, the ones Explorer adds by itself (desktop.ini, Thumbs.db).
        std::uint64_t explorer_files{};
    };
    std::optional<folder_totals> game_data_totals(const fs::path& folder, const std::function<bool()>& cancel);
    std::optional<folder_totals> folder_contents(const fs::path& folder, bool skip_reparse = false,
                                                 const std::function<bool()>& cancel = {});
    std::optional<std::uint64_t> folder_size(const fs::path& folder, bool skip_reparse = false,
                                             const std::function<bool()>& cancel = {});
    bool probe(const fs::path& existing, bool creating_folder);
    std::optional<std::uint64_t> free_space(const fs::path& existing);
    // Whether a file may be written at `path`: nothing there yet, or a plain file with one name. Unlike a
    // location, it holds nothing open, so the caller can replace the file.
    bool replaceable(const fs::path& path);
    // Renames a finished file or folder; nothing already there is replaced. Windows refuses the rename while another
    // program has the file, or one inside the folder, open. That is mostly over in a moment, so it is tried again
    // until `limit` or `cancel`. Any other error ends it at once.
    bool move_finished(const fs::path& from, const fs::path& to, const std::function<bool()>& cancel = {},
                       std::chrono::milliseconds limit = std::chrono::seconds(2));
}
