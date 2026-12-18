#include "nt.hpp"
#include "wine_mount.hpp"

#include <utility>
#include "finally.hpp"

namespace utils::nt
{
    // Also used by the bootstrap, which doesn't link the launcher's process utilities.
    bool is_wine_environment()
    {
        static const bool wine = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
        return wine;
    }

    bool same_wine_mount(bool wine, DWORD tag, std::wstring_view opened, mount_id before,
                         std::wstring_view followed, mount_id after)
    {
        return wine && tag == IO_REPARSE_TAG_MOUNT_POINT && before == after &&
            !opened.empty() && opened.size() <= 32768 && opened.size() == followed.size() &&
            CompareStringOrdinal(opened.data(), static_cast<int>(opened.size()),
                                 followed.data(), static_cast<int>(followed.size()), TRUE) == CSTR_EQUAL;
    }

    namespace
    {
        std::wstring final_path(HANDLE file)
        {
            constexpr DWORD flags = FILE_NAME_NORMALIZED | VOLUME_NAME_DOS;
            const auto length = GetFinalPathNameByHandleW(file, nullptr, 0, flags);
            if (!length || length > 32768) return {};
            std::wstring path(length, L'\0');
            const auto used = GetFinalPathNameByHandleW(file, path.data(), length, flags);
            if (!used || used >= length) return {};
            path.resize(used);
            return path;
        }

        mount_id identity(const BY_HANDLE_FILE_INFORMATION& info)
        {
            return {info.dwVolumeSerialNumber,
                (static_cast<std::uint64_t>(info.nFileIndexHigh) << 32) | info.nFileIndexLow};
        }
    }

    bool is_wine_mount(const wchar_t* path, HANDLE pin)
    {
        const bool wine = is_wine_environment();
        if (!wine) return false;
        const auto open = [path](DWORD flags) {
            return CreateFileW(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                               OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | flags, nullptr);
        };
        const bool own = pin == INVALID_HANDLE_VALUE;
        if (own) pin = open(FILE_FLAG_OPEN_REPARSE_POINT);
        if (pin == INVALID_HANDLE_VALUE) return false;
        const auto close_pin = finally([&] { if (own) CloseHandle(pin); });
        FILE_ATTRIBUTE_TAG_INFO tag{};
        if (!GetFileInformationByHandleEx(pin, FileAttributeTagInfo, &tag, sizeof(tag)) ||
            !(tag.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !(tag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            tag.ReparseTag != IO_REPARSE_TAG_MOUNT_POINT) return false;

        // Wine marks drive and mount roots even when following them changes nothing.
        const auto followed = open(0);
        if (followed == INVALID_HANDLE_VALUE) return false;
        const auto close_followed = finally([&] { CloseHandle(followed); });
        BY_HANDLE_FILE_INFORMATION before{}, after{};
        if (!GetFileInformationByHandle(pin, &before) || !GetFileInformationByHandle(followed, &after)) return false;
        return same_wine_mount(wine, tag.ReparseTag, final_path(pin), identity(before),
                               final_path(followed), identity(after));
    }
}
