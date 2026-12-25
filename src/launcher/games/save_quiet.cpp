#include "std_include.hpp"
#include "save_quiet.hpp"
#include "show23/input_paths.hpp"

#include <map>
#include <thread>

namespace saves
{
    namespace
    {
        namespace fs = std::filesystem;
        namespace paths = show23::input_paths;
        using clock = std::chrono::steady_clock;

        constexpr std::size_t entry_limit = 20'000;

        struct seen
        {
            std::uint64_t size{}, written{};
            bool operator==(const seen&) const = default;
        };

        // The size and time of the file itself: what a folder listing says about an open file can be old.
        std::map<std::wstring, seen> look(const std::vector<fs::path>& folders)
        {
            std::map<std::wstring, seen> result;
            const auto add = [&](const fs::path& path)
            {
                const paths::handle file(CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                    FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
                BY_HANDLE_FILE_INFORMATION info{};
                if (!file || !GetFileInformationByHandle(file.get(), &info)) return;
                const auto join = [](const DWORD high, const DWORD low) { return (std::uint64_t{high} << 32) | low; };
                result.emplace(path.native(), seen{join(info.nFileSizeHigh, info.nFileSizeLow),
                    join(info.ftLastWriteTime.dwHighDateTime, info.ftLastWriteTime.dwLowDateTime)});
            };
            for (const auto& plain : folders)
            {
                const auto folder = paths::extended(plain); // the paths below it have the prefix, too
                std::error_code error;
                if (!fs::is_directory(folder, error)) continue;
                add(folder);
                for (fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, error), end;
                    !error && it != end && result.size() < entry_limit; it.increment(error)) add(it->path());
            }
            return result;
        }

        // Whether anything was written less than `quiet` ago. A time in the future says nothing: the clock was
        // set back, or the file came from another PC.
        bool fresh(const std::map<std::wstring, seen>& entries, const std::chrono::milliseconds quiet)
        {
            FILETIME time{};
            GetSystemTimePreciseAsFileTime(&time);
            const auto now = (std::uint64_t{time.dwHighDateTime} << 32) | time.dwLowDateTime;
            const auto span = static_cast<std::uint64_t>(quiet.count()) * 10'000;
            return std::ranges::any_of(entries, [&](const auto& entry) { return entry.second.written <= now && now - entry.second.written < span; });
        }
    }

    std::chrono::milliseconds wait_until_quiet(const std::vector<fs::path>& folders, const std::function<bool()>& cut,
                                               const quiet_times& times)
    {
        const auto start = clock::now();
        const auto waited = [&] { return std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - start); };
        try
        {
            auto last = look(folders);
            if (!fresh(last, times.quiet)) return waited();
            auto changed = start;
            while (waited() < times.limit && !(cut && cut()))
            {
                std::this_thread::sleep_for(times.poll);
                auto now = look(folders);
                if (now != last)
                {
                    last = std::move(now);
                    changed = clock::now();
                }
                else if (clock::now() - changed >= times.quiet) break;
            }
        }
        catch (const std::exception&) {} // Stop always works.
        return waited();
    }
}
