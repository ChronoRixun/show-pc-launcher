#include "std_include.hpp"
#include "test.hpp"
#include "games/save_quiet.hpp"
#include "show23/input_paths.hpp"

#include <fstream>
#include <thread>

namespace
{
    namespace fs = std::filesystem;
    using namespace std::chrono_literals;

    struct folders
    {
        fs::path root = fs::temp_directory_path() / (L"sp-quiet-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
            std::to_wstring(GetTickCount64()));
        fs::path savedata = root / L"us\u00e9r" / "savedata", download0 = root / L"us\u00e9r" / "download0";

        folders()
        {
            fs::create_directories(savedata / "1/CUSA00000/CARR0001");
            fs::create_directories(download0);
            write(savedata / "1/CUSA00000/CARR0001/SAVE_000", "career");
            age(1h);
        }
        ~folders() { std::error_code ignored; fs::remove_all(root, ignored); }

        static void write(const fs::path& path, const std::string_view text) { std::ofstream(path, std::ios::binary | std::ios::app) << text; }
        void age(const std::chrono::seconds by) const
        {
            std::vector<fs::path> all{savedata, download0};
            for (const auto& top : {savedata, download0}) for (const auto& entry : fs::recursive_directory_iterator(top)) all.push_back(entry.path());
            for (const auto& path : all)
            {
                const HANDLE file = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES, 7, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
                FILETIME time{};
                GetSystemTimeAsFileTime(&time);
                auto value = (std::uint64_t{time.dwHighDateTime} << 32) | time.dwLowDateTime;
                value -= static_cast<std::uint64_t>(by.count() * 10'000'000);
                time = {static_cast<DWORD>(value), static_cast<DWORD>(value >> 32)};
                SetFileTime(file, nullptr, nullptr, &time);
                CloseHandle(file);
            }
        }
        std::chrono::milliseconds wait(const std::function<bool()>& cut = {}) const
        {
            return saves::wait_until_quiet({savedata, download0, root / "not there"}, cut, {.quiet = 300ms, .limit = 1500ms, .poll = 20ms});
        }
    };
}

TEST(stop_does_not_wait_when_no_save_was_just_written)
{
    const folders at;
    CHECK(at.wait() < 250ms);
    // Times in the future (the clock was set back) are no reason to wait either.
    at.age(-1h);
    CHECK(at.wait() < 250ms);
    CHECK(saves::wait_until_quiet({}) < 250ms);
}

TEST(stop_waits_until_a_save_that_is_being_written_is_done)
{
    const folders at;
    // A save as the games write it: the old file goes, the new one grows, with pauses. The handle stays open.
    std::atomic_bool done{};
    folders::write(at.savedata / "1/CUSA00000/CARR0001/TITLE", "new");
    std::jthread game([&]
    {
        const auto save = at.savedata / "1/CUSA00000/CARR0001/SAVE_000";
        fs::remove(save);
        std::ofstream file(save, std::ios::binary);
        for (int i = 0; i < 8; ++i)
        {
            file << std::string(1000, 'x') << std::flush;
            std::this_thread::sleep_for(80ms);
        }
        file.close();
        done = true;
    });
    const auto waited = at.wait();
    CHECK(done && waited >= 600ms && waited < 1500ms);
}

TEST(stop_never_waits_longer_than_its_limit_and_can_be_cut_short)
{
    const folders at;
    std::jthread game([&](const std::stop_token stop)
    {
        while (!stop.stop_requested())
        {
            folders::write(at.download0 / "CBP13_0.DAT", "x");
            std::this_thread::sleep_for(30ms);
        }
    });
    folders::write(at.download0 / "CBP13_0.DAT", "x");
    const auto waited = at.wait();
    CHECK(waited >= 1500ms && waited < 2500ms);
    const auto start = std::chrono::steady_clock::now();
    CHECK(at.wait([&] { return std::chrono::steady_clock::now() - start > 200ms; }) < 1000ms);
}
