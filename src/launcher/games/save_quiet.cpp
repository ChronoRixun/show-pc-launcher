#include "std_include.hpp"
#include "save_quiet.hpp"
#include "show23/input_paths.hpp"

#include <atomic>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

#include <utils/finally.hpp>

namespace saves
{
    namespace
    {
        namespace fs = std::filesystem;
        namespace paths = show23::input_paths;
        using clock = std::chrono::steady_clock;

        constexpr std::size_t entry_limit = 5'000;

        struct seen
        {
            std::uint64_t size{}, written{};
            bool operator==(const seen&) const = default;
        };

        // The size and time of the file itself: what a folder listing says about an open file can be old. Windows
        // may still report the time of an open file late; the games empty or delete a file before they write it.
        std::map<std::wstring, seen> look(const std::vector<fs::path>& folders, const std::function<bool()>& ended)
        {
            std::map<std::wstring, seen> result;
            std::size_t visited{};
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
                    !error && it != end && ++visited < entry_limit && !ended(); it.increment(error)) add(it->path());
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
        // A drive that hangs must not hang Stop: another thread looks, and nobody waits for it beyond the limit.
        // If some of them still hang, there is no point in one more.
        static std::atomic_int looking{};
        if (looking.load() >= 4) return {};
        struct shared
        {
            std::mutex mutex;
            std::condition_variable changed;
            bool done{};
            std::atomic_bool ended{};
        };
        std::shared_ptr<shared> state;
        try
        {
            state = std::make_shared<shared>();
            std::thread([state, folders, times]
            {
                ++looking;
                const auto gone = utils::finally([] { --looking; });
                try
                {
                    const auto ended = [&] { return state->ended.load(); };
                    auto last = look(folders, ended);
                    if (fresh(last, times.quiet))
                    {
                        auto changed = clock::now();
                        while (!ended() && clock::now() - changed < times.quiet)
                        {
                            std::this_thread::sleep_for(times.poll);
                            auto now = look(folders, ended);
                            if (now == last) continue;
                            last = std::move(now);
                            changed = clock::now();
                        }
                    }
                }
                catch (const std::exception&) {} // Stop always works.
                std::lock_guard lock(state->mutex);
                state->done = true;
                state->changed.notify_all();
            }).detach();
            std::unique_lock lock(state->mutex);
            while (!state->done && waited() < times.limit && !(cut && cut())) state->changed.wait_for(lock, times.poll);
        }
        catch (const std::exception&) {}
        if (state) state->ended = true;
        return waited();
    }
}
