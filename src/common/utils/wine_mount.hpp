#pragma once

#include <Windows.h>
#include <cstdint>
#include <string_view>

namespace utils::nt
{
    struct mount_id
    {
        DWORD volume;
        std::uint64_t index;
        bool operator==(const mount_id&) const = default;
    };

    bool same_wine_mount(bool wine, DWORD tag, std::wstring_view opened, mount_id before,
                         std::wstring_view followed, mount_id after);

    // For a reparse entry only. Reuse the caller's OPEN_REPARSE_POINT handle when available.
    bool is_wine_mount(const wchar_t* path, HANDLE pin = INVALID_HANDLE_VALUE);
}
