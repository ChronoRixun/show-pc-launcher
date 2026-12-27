#pragma once

#include <Windows.h>

#include <chrono>
#include <filesystem>
#include <functional>

namespace tests
{
    // Another program that has a file open. Passed as a cancel test, it opens the file `find` names as soon as it
    // is there and lets go of it at the first call after `time`.
    struct held_file
    {
        std::function<std::filesystem::path()> find;
        std::chrono::milliseconds time{300};
        DWORD sharing = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
        HANDLE file = INVALID_HANDLE_VALUE;
        std::chrono::steady_clock::time_point opened{};
        bool released{};

        held_file(std::function<std::filesystem::path()> file_to_hold, std::chrono::milliseconds how_long = std::chrono::milliseconds(300))
            : find(std::move(file_to_hold)), time(how_long) {}
        held_file(const held_file&) = delete;
        held_file& operator=(const held_file&) = delete;
        ~held_file() { release(); }

        void release()
        {
            if (file == INVALID_HANDLE_VALUE) return;
            CloseHandle(file);
            file = INVALID_HANDLE_VALUE;
            released = true;
        }

        bool operator()()
        {
            if (file != INVALID_HANDLE_VALUE)
            {
                if (std::chrono::steady_clock::now() - opened >= time) release();
            }
            else if (!released)
            {
                if (const auto path = find(); !path.empty())
                    file = CreateFileW(path.c_str(), GENERIC_READ, sharing, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                opened = std::chrono::steady_clock::now();
            }
            return false;
        }
    };

    // The file `name` in the staging folder below `root` whose name starts with `prefix`; empty until it is there.
    inline std::filesystem::path staged_file(const std::filesystem::path& root, std::wstring_view prefix, std::string_view name)
    {
        std::error_code error;
        for (const auto& entry : std::filesystem::directory_iterator(root, error))
            if (entry.path().filename().native().starts_with(prefix) && std::filesystem::exists(entry.path() / name, error))
                return entry.path() / name;
        return {};
    }
}
