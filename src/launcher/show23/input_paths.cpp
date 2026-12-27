#include "std_include.hpp"
#include "input_paths.hpp"

#include <utils/cryptography.hpp>
#include <utils/retry_access.hpp>
#include <utils/wine_mount.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <memory>
#include <atomic>
#include <thread>
#include <limits>
#include <iterator>
#include <utility>

namespace show23
{
    namespace
    {
        fs::path relative_components(const fs::path& path)
        {
            auto relative = path.relative_path();
            if (!relative.empty() && !relative.has_filename()) relative = relative.parent_path();
            return relative;
        }

        bool safe_component(const std::wstring_view name)
        {
            if (name.empty() || name.size() > 255 || name.back() == L'.' || name.back() == L' ' ||
                name.find_first_of(L"<>:\"/\\|?*") != name.npos ||
                std::ranges::any_of(name, [](wchar_t c) { return c < 32 || (c >= 127 && c <= 159); })) return false;
            std::wstring prefix(name.substr(0, name.find(L'.')));
            while (!prefix.empty() && prefix.back() == L' ') prefix.pop_back();
            for (auto& ch : prefix)
                if (ch >= L'a' && ch <= L'z') ch = static_cast<wchar_t>(ch - L'a' + L'A');
            if (prefix == L"CON" || prefix == L"PRN" || prefix == L"AUX" || prefix == L"NUL" ||
                prefix == L"CONIN$" || prefix == L"CONOUT$") return false;
            return !(prefix.size() == 4 && (prefix.starts_with(L"COM") || prefix.starts_with(L"LPT")) &&
                     std::wstring_view(L"0123456789\u00b9\u00b2\u00b3").find(prefix.back()) != prefix.npos);
        }
    }

    bool is_local_path(const fs::path& path)
    {
        const auto drive = path.root_name().wstring();
        if (!path.is_absolute() || drive.size() != 2 || drive[1] != L':' ||
            !((drive[0] >= L'A' && drive[0] <= L'Z') || (drive[0] >= L'a' && drive[0] <= L'z')) ||
            path.native().size() > 32760 || GetDriveTypeW(path.root_path().c_str()) == DRIVE_REMOTE) return false;
        const auto relative = relative_components(path);
        return std::ranges::all_of(relative, [](const fs::path& component) { return safe_component(component.native()); });
    }
}

namespace show23::input_paths
{
    std::optional<fs::path> component_from_utf8(const std::string_view name)
    {
        // UTF-8 can use up to three bytes per UTF-16 code unit.
        if (name.empty() || name.size() > 3 * 255) return std::nullopt;
        wchar_t decoded[255];
        const auto length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name.data(),
            static_cast<int>(name.size()), decoded, static_cast<int>(std::size(decoded)));
        const std::wstring_view component(decoded, static_cast<std::size_t>(length));
        if (!safe_component(component)) return std::nullopt;
        return fs::path(component);
    }

    std::optional<fs::path> relative_child(const fs::path& root, const fs::path& relative)
    {
        if (relative.empty() || relative.has_root_path() || !is_local_path(root) ||
            !std::ranges::all_of(relative, [](const fs::path& component) { return safe_component(component.native()); }))
            return std::nullopt;
        const auto target = root / relative;
        if (!contains(root, target)) return std::nullopt;
        return target;
    }

    std::wstring extended(const fs::path& path)
    {
        auto preferred = path;
        return L"\\\\?\\" + preferred.make_preferred().native();
    }

    namespace
    {
        fs::path resolved(const HANDLE file)
        {
            const auto length = GetFinalPathNameByHandleW(file, nullptr, 0, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
            if (length < 5 || length > 32768) return {};
            std::wstring result(length, L'\0');
            const auto used = GetFinalPathNameByHandleW(file, result.data(), length, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
            if (used < 6 || used >= length) return {};
            result.resize(used);
            if (!result.starts_with(L"\\\\?\\") || result.size() < 7 || result[5] != L':') return {};
            return fs::path(result.substr(4));
        }

        bool missing(const DWORD error)
        {
            return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
        }

        bool inode(const fs::path& path, BY_HANDLE_FILE_INFORMATION& info, location& result, const bool read_data,
                   const bool allow_writers = false)
        {
            const auto desired = read_data ? GENERIC_READ : FILE_READ_ATTRIBUTES;
            const auto sharing = !read_data ? FILE_SHARE_READ | FILE_SHARE_WRITE :
                allow_writers ? FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE : FILE_SHARE_READ;
            const auto full = extended(path);
            handle pin(CreateFileW(full.c_str(), desired, sharing, nullptr, OPEN_EXISTING,
                                   FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr));
            if (!pin)
            {
                result.windows_error = GetLastError();
                result.error = missing(result.windows_error) ? path_error::missing : path_error::access;
                return false;
            }
            if (!GetFileInformationByHandle(pin.get(), &info))
            {
                result.windows_error = GetLastError();
                result.error = path_error::access;
                return false;
            }
            if ((info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && !utils::nt::is_wine_mount(full.c_str(), pin.get()))
            {
                result.error = path_error::reparse;
                return false;
            }
            result.pins.push_back(std::move(pin));
            return true;
        }

        bool sum_folder(const fs::path& path, folder_totals& totals, unsigned depth, bool skip_reparse, bool game_data,
                        const std::function<bool()>& cancel)
        {
            if (depth == 256) return false;
            WIN32_FIND_DATAW entry{};
            const auto search = FindFirstFileW(extended(path / L"*").c_str(), &entry);
            if (search == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;
            struct finder { HANDLE value; ~finder() { FindClose(value); } } guard{search};
            do
            {
                if (cancel && cancel()) return false;
                const std::wstring_view name(entry.cFileName);
                if (name == L"." || name == L"..") continue;
                if ((entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
                    !utils::nt::is_wine_mount(extended(path / name).c_str()))
                {
                    if (skip_reparse) continue;
                    return false;
                }
                if (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                {
                    if (game_data && depth == 0 && !_wcsicmp(entry.cFileName, L"sce_sys")) continue;
                    const auto child = path / name;
                    BY_HANDLE_FILE_INFORMATION info{};
                    location pin;
                    if (!inode(child, info, pin, false) || !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
                        !sum_folder(child, totals, depth + 1, skip_reparse, game_data, cancel)) return false;
                }
                else
                {
                    const auto length = (static_cast<std::uint64_t>(entry.nFileSizeHigh) << 32) | entry.nFileSizeLow;
                    if (length > (std::numeric_limits<std::uint64_t>::max)() - totals.bytes) return false;
                    totals.bytes += length;
                    ++totals.files;
                    if (!_wcsicmp(entry.cFileName, L"desktop.ini") || !_wcsicmp(entry.cFileName, L"Thumbs.db")) ++totals.explorer_files;
                }
            } while (FindNextFileW(search, &entry));
            return GetLastError() == ERROR_NO_MORE_FILES;
        }
    }

    handle::handle(const HANDLE value) : value_(value) {}
    handle::~handle() { if (*this) CloseHandle(value_); }
    handle::handle(handle&& other) noexcept : value_(std::exchange(other.value_, INVALID_HANDLE_VALUE)) {}
    handle& handle::operator=(handle&& other) noexcept
    {
        if (this != &other)
        {
            if (*this) CloseHandle(value_);
            value_ = std::exchange(other.value_, INVALID_HANDLE_VALUE);
        }
        return *this;
    }

    location ensure_directory(const fs::path& path)
    {
        auto directory = inspect(path, true);
        if (directory.error != path_error::none || directory.present) return directory;
        const auto relative = directory.path.lexically_relative(directory.existing);
        auto current = directory.existing;
        for (const auto& component : relative)
        {
            current /= component;
            const auto full = extended(current);
            if (!CreateDirectoryW(full.c_str(), nullptr))
            {
                const auto error = GetLastError();
                if (error != ERROR_ALREADY_EXISTS) return {.windows_error = error};
            }
            auto created = inspect(current);
            if (created.error != path_error::none || !created.directory) return {.windows_error = created.windows_error};
            directory = std::move(created);
        }
        return directory;
    }

    bool atomically_write(const location& parent, const fs::path& name, const std::string& text,
                          const write_policy policy)
    {
        if (!parent.directory || parent.error != path_error::none) return false;
        const auto path = parent.path / name;
        {
            const auto existing = inspect(path, true);
            if (existing.error != path_error::none || existing.directory || existing.links > 1) return false;
        }
        static std::atomic_uint serial{};
        const auto temp = parent.path / (L".show23-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                  std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(++serial));
        handle file(CreateFileW(extended(temp).c_str(), GENERIC_WRITE | DELETE, FILE_SHARE_DELETE, nullptr,
                                CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!file) return false;
        DWORD written = 0;
        const auto length = static_cast<DWORD>(text.size());
        const bool flushed = WriteFile(file.get(), text.data(), length, &written, nullptr) && written == length &&
            FlushFileBuffers(file.get());
        if (flushed && [&]
        {
            const auto destination = extended(path);
            const auto size = static_cast<DWORD>(offsetof(FILE_RENAME_INFO, FileName) + (destination.size() + 1) * sizeof(wchar_t));
            auto storage = std::make_unique<char[]>(size);
            auto* rename = reinterpret_cast<FILE_RENAME_INFO*>(storage.get());
            rename->ReplaceIfExists = policy != write_policy::create_only;
            rename->RootDirectory = nullptr;
            rename->FileNameLength = static_cast<DWORD>(destination.size() * sizeof(wchar_t));
            std::memcpy(rename->FileName, destination.data(), rename->FileNameLength);
            return utils::retry_access(std::chrono::steady_clock::now() + utils::held_file_limit, [&]() -> DWORD
            {
                // Recheck after staging and before every try. For an empty file, opening for read also detects
                // an active writer.
                const bool empty = policy == write_policy::replace_empty;
                {
                    const auto existing = inspect(path, !empty, empty);
                    if (existing.error != path_error::none || existing.directory || existing.links > 1 ||
                        (empty && (!existing.present || existing.length != 0))) return ERROR_INVALID_NAME;
                }
                return SetFileInformationByHandle(file.get(), FileRenameInfo, rename, size) ? ERROR_SUCCESS : GetLastError();
            }) == ERROR_SUCCESS;
        }()) return true;
        FILE_DISPOSITION_INFO remove{TRUE};
        SetFileInformationByHandle(file.get(), FileDispositionInfo, &remove, sizeof(remove));
        return false;
    }

    bool fixed_drive(const fs::path& path)
    {
        return is_local_path(path) && GetDriveTypeW(path.root_path().c_str()) == DRIVE_FIXED;
    }

    location inspect(const fs::path& path, const bool allow_missing, const bool read_file, const bool allow_writers)
    {
        location result;
        if (!is_local_path(path))
        {
            result.error = path_error::access;
            return result;
        }
        const auto parts = relative_components(path);
        auto current = path.root_path();
        BY_HANDLE_FILE_INFORMATION info{};
        if (!inode(current, info, result, false)) return result;
        for (auto at = parts.begin(); at != parts.end(); ++at)
        {
            if (!(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            {
                result.error = path_error::not_directory;
                return result;
            }
            current /= *at;
            const bool last = std::next(at) == parts.end();
            if (inode(current, info, result, read_file && last, allow_writers && last)) continue;
            if (allow_missing && result.error == path_error::missing)
            {
                result.windows_error = ERROR_SUCCESS;
                result.existing = resolved(result.pins.back().get());
                if (result.existing.empty())
                {
                    result.error = path_error::access;
                    return result;
                }
                result.path = result.existing;
                for (; at != parts.end(); ++at) result.path /= *at;
                result.error = path_error::none;
            }
            return result;
        }
        result.present = true;
        result.links = info.nNumberOfLinks;
        result.directory = (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        result.length = (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
        result.path = resolved(result.pins.back().get());
        if (result.path.empty()) result.error = path_error::access;
        result.existing = result.path;
        return result;
    }

    bool contains(const fs::path& directory, const fs::path& path)
    {
        auto at = path.begin();
        for (const auto& component : directory)
        {
            if (at == path.end() ||
                CompareStringOrdinal(component.c_str(), -1, at->c_str(), -1, TRUE) != CSTR_EQUAL) return false;
            ++at;
        }
        return !directory.empty();
    }

    bool read_at(const HANDLE file, const std::uint64_t offset, std::span<char> out, DWORD* windows_error)
    {
        if (windows_error) *windows_error = ERROR_SUCCESS;
        if (offset > static_cast<std::uint64_t>((std::numeric_limits<LONGLONG>::max)()) ||
            out.size() > (std::numeric_limits<DWORD>::max)()) return false;
        LARGE_INTEGER position{};
        position.QuadPart = static_cast<LONGLONG>(offset);
        DWORD actual = 0;
        if (!SetFilePointerEx(file, position, nullptr, FILE_BEGIN) ||
            !ReadFile(file, out.data(), static_cast<DWORD>(out.size()), &actual, nullptr))
        {
            if (windows_error) *windows_error = GetLastError();
            return false;
        }
        return actual == out.size();
    }

    std::optional<std::string> sha256(const location& file, const std::function<bool()>& cancel)
    {
        if (file.error != path_error::none || !file.present || file.directory) return std::nullopt;
        utils::cryptography::sha256::stream hash;
        std::array<char, 64 * 1024> bytes{};
        std::uint64_t offset = 0;
        while (offset < file.length)
        {
            if (cancel && cancel()) return std::nullopt;
            const auto length = static_cast<std::size_t>((std::min<std::uint64_t>)(bytes.size(), file.length - offset));
            if (!read_at(file.pins.back().get(), offset, std::span(bytes).first(length))) return std::nullopt;
            hash.update(bytes.data(), length);
            offset += length;
        }
        return hash.finish_hex();
    }

    std::optional<folder_totals> folder_contents(const fs::path& folder, const bool skip_reparse,
                                                 const std::function<bool()>& cancel)
    {
        const auto root = inspect(folder);
        if (root.error != path_error::none || !root.directory) return std::nullopt;
        folder_totals totals;
        return sum_folder(root.path, totals, 0, skip_reparse, false, cancel) ? std::optional(totals) : std::nullopt;
    }

    std::optional<std::uint64_t> folder_size(const fs::path& folder, const bool skip_reparse,
                                            const std::function<bool()>& cancel)
    {
        const auto totals = folder_contents(folder, skip_reparse, cancel);
        return totals ? std::optional(totals->bytes) : std::nullopt;
    }

    std::optional<folder_totals> game_data_totals(const fs::path& folder, const std::function<bool()>& cancel)
    {
        const auto root = inspect(folder);
        if (root.error != path_error::none || !root.directory) return std::nullopt;
        folder_totals totals;
        return sum_folder(root.path, totals, 0, false, true, cancel) ? std::optional(totals) : std::nullopt;
    }

    bool probe(const fs::path& existing, const bool creating_folder)
    {
        // A missing destination requires permission to add a directory to its nearest
        // existing parent. Probe with a delete-on-close file so a crash leaves no test file.
        handle parent;
        if (creating_folder)
        {
            const auto full = extended(existing);
            parent = handle(CreateFileW(full.c_str(), FILE_ADD_SUBDIRECTORY,
                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            if (!parent) return false;
            BY_HANDLE_FILE_INFORMATION info{};
            if (!GetFileInformationByHandle(parent.get(), &info) ||
                ((info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && !utils::nt::is_wine_mount(full.c_str())))
                return false;
        }

        static std::atomic_uint32_t serial{};
        for (int attempt = 0; attempt < 8; ++attempt)
        {
            const auto name = L".show23-write-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                              std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(++serial);
            const auto probe_path = extended(existing / name);
            handle test(CreateFileW(probe_path.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW,
                        FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            if (test) return true;
            const auto error = GetLastError();
            if (error != ERROR_ALREADY_EXISTS && error != ERROR_FILE_EXISTS) return false;
        }
        return false;
    }

    std::optional<std::uint64_t> free_space(const fs::path& existing)
    {
        ULARGE_INTEGER bytes{};
        if (!GetDiskFreeSpaceExW(extended(existing).c_str(), &bytes, nullptr, nullptr)) return std::nullopt;
        return bytes.QuadPart;
    }

    bool replaceable(const fs::path& path)
    {
        const auto file = inspect(path, true);
        return file.error == path_error::none && !file.directory && file.links <= 1;
    }

    bool move_finished(const fs::path& from, const fs::path& to, const std::function<bool()>& cancel,
                       const std::chrono::milliseconds limit)
    {
        using clock = std::chrono::steady_clock;
        const auto deadline = clock::now() + limit;
        while (!MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH))
        {
            const auto error = GetLastError();
            const auto now = clock::now();
            if ((error != ERROR_ACCESS_DENIED && error != ERROR_SHARING_VIOLATION && error != ERROR_LOCK_VIOLATION) ||
                now >= deadline) return false;
            std::this_thread::sleep_until((std::min)(deadline, now + std::chrono::milliseconds(50)));
            if (cancel && cancel()) return false;
        }
        return true;
    }
}
