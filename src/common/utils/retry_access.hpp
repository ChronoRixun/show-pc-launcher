#pragma once

#include <Windows.h>

#include <algorithm>
#include <chrono>
#include <thread>

namespace utils
{
    // Windows refuses to open, rename or replace a file while another program, such as a virus scanner or a backup,
    // has it open without sharing. That is mostly over in a moment, so `operation` runs again until `deadline` while
    // it returns one of those errors. Any other result ends it at once.
    template <typename Operation>
    DWORD retry_access(const std::chrono::steady_clock::time_point deadline, Operation operation)
    {
        using namespace std::chrono_literals;
        for (;;)
        {
            const auto error = operation();
            if (error != ERROR_SHARING_VIOLATION && error != ERROR_LOCK_VIOLATION && error != ERROR_ACCESS_DENIED)
                return error;
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) return error;
            std::this_thread::sleep_until((std::min)(deadline, now + 25ms));
        }
    }

    // How long a finished file waits for another program to let go of its place.
    constexpr std::chrono::seconds held_file_limit{2};

    // Puts a finished file in its place, over the one that is there. Leaves the Windows error when it fails.
    inline bool replace_file(const wchar_t* from, const wchar_t* to)
    {
        const auto error = retry_access(std::chrono::steady_clock::now() + held_file_limit, [&]() -> DWORD
        {
            return MoveFileExW(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ? ERROR_SUCCESS : GetLastError();
        });
        SetLastError(error);
        return error == ERROR_SUCCESS;
    }
}
