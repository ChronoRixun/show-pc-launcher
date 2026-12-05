#include "std_include.hpp"
#include "test.hpp"
#include "games/game.hpp"
#include "show23/card_import.hpp"

#include <utils/test_instance.hpp>
#include <Windows.h>
#include <atomic>
#include <fstream>
#include <thread>

using namespace show23;

TEST(card_import_accepts_only_well_formed_progress_lines)
{
    card_progress progress;
    CHECK(parse_card_progress("import: page 17/165\r", progress));
    CHECK(progress.page == 17 && progress.total == 165);
    for (const auto line : {"import: page 0/165", "import: page 166/165", "import: page 17/0",
        "import: page 999999999999/1", "import: page 19/165 extra", "import: done -1 cards", "unrelated"})
        CHECK(!parse_card_progress(line, progress));
    CHECK(progress.page == 17 && progress.total == 165);
    CHECK(parse_card_progress("import: done 4101 cards", progress));
    CHECK(progress.cards == 4101);
}

TEST(card_import_reads_the_picture_count_and_downloads)
{
    card_progress progress;
    CHECK(parse_card_progress("import: page 165/165", progress));
    CHECK(!progress.counted);
    CHECK(parse_card_progress("import: pictures 0/3961 0 bytes\r", progress));
    CHECK(progress.counted && progress.pictures == 0 && progress.picture_total == 3961);
    CHECK(progress.page == 165 && progress.total == 165 && !progress.done);
    CHECK(parse_card_progress("import: pictures 12/3961 1843200 bytes", progress));
    CHECK(progress.pictures == 12 && progress.picture_total == 3961);
    // Without the byte count, and nothing to download at all.
    CHECK(parse_card_progress("import: pictures 13/3961", progress));
    CHECK(progress.pictures == 13);
    for (const auto line : {"import: pictures 3962/3961", "import: pictures 5/", "import: pictures /5",
        "import: pictures 1/2 bytes", "import: pictures 1/2 x bytes", "import: pictures 1/2  5 bytes",
        "import: pictures 1/2 5 byte", "import: pictures 1/2 -5 bytes", "import: pictures -1/2",
        "import: reused 3500 pictures from an earlier import"})
        CHECK(!parse_card_progress(line, progress));
    CHECK(progress.pictures == 13 && progress.picture_total == 3961);
    CHECK(parse_card_progress("import: pictures 0/0 0 bytes", progress));
    CHECK(progress.counted && progress.picture_total == 0);
    CHECK(parse_card_progress("import: done 4101 cards", progress));
    CHECK(progress.done && progress.cards == 4101);
}

TEST(card_import_follows_the_logs_of_old_and_new_importers)
{
    const auto follow = [](std::string_view log)
    {
        std::vector<card_progress> seen;
        card_progress progress;
        while (!log.empty())
        {
            const auto end = log.find('\n');
            if (parse_card_progress(log.substr(0, end), progress)) seen.push_back(progress);
            log.remove_prefix(end == log.npos ? log.size() : end + 1);
        }
        return seen;
    };
    // The 0.2.9 runtime's importer: pages, then nothing while it downloads the pictures, then done.
    auto seen = follow("import: page 1/2\r\nimport: page 2/2\r\nimport: done 4101 cards\r\n");
    CHECK(seen.size() == 3 && seen[1].page == 2 && seen[1].total == 2 && !seen[1].counted && seen[2].done);
    // This importer: the count, each download, then done.
    seen = follow("import: page 1/2\nimport: page 2/2\nimport: reused 6 pictures from an earlier import\n"
                  "import: pictures 0/2 0 bytes\nimport: pictures 1/2 51200 bytes\nimport: pictures 2/2 99000 bytes\n"
                  "imported card art: converted 1 cached pictures to WebP\nimport: done 4101 cards\n");
    CHECK(seen.size() == 6);
    CHECK(seen[2].counted && seen[2].pictures == 0 && seen[2].picture_total == 2 && seen[2].page == 2);
    CHECK(seen[4].pictures == 2 && !seen[4].done);
    CHECK(seen[5].done && seen[5].counted && seen[5].pictures == 2);
}

TEST(card_import_status_prefers_newest_complete_valid_manifest)
{
    const auto root = fs::absolute("build") / ("card-status-fixture-" + std::to_string(GetCurrentProcessId()) +
        "-" + std::to_string(GetTickCount64()));
    const auto cache = root / "data/import-cache";
    const auto write = [&](const char* day, const char* payload)
    {
        const auto folder = cache / day;
        fs::create_directories(folder);
        std::ofstream(folder / "manifest.json") << payload;
    };
    CHECK(!read_card_status(root));
    write("2026-11-21", R"({"complete":true,"cards":4101,"date":"2026-11-21","pages":165})");
    write("2026-11-22", R"({"complete":false,"cards":5000,"date":"2026-11-22"})");
    write("2026-11-23", R"({"complete":true,"cards":-3,"date":"2026-11-23"})");
    write("2026-11-24", R"({"complete":true,"cards":12,"date":"2026-11-25"})");
    write("2026-11-31", R"({"complete":true,"cards":12,"date":"2026-11-31"})");
    write("showzone-pages", R"({"complete":true,"cards":12,"date":"2026-12-01"})");
    fs::create_directories(cache / "2026-12-01");
    auto status = read_card_status(root);
    CHECK(status && status->cards == 4101 && status->date == "2026-11-21");
    write("2026-12-01", R"({"complete":true,"cards":5012,"date":"2026-12-01"})");
    status = read_card_status(root);
    CHECK(status && status->cards == 5012 && status->date == "2026-12-01");
    std::error_code ignored;
    fs::remove_all(root, ignored);
}

TEST(card_import_status_carries_the_utc_finish_time_for_the_local_day)
{
    const auto root = fs::absolute("build") / ("card-finish-fixture-" + std::to_string(GetCurrentProcessId()) +
        "-" + std::to_string(GetTickCount64()));
    const auto write = [&](const char* payload)
    {
        const auto folder = root / "data/import-cache/2026-11-29";
        fs::create_directories(folder);
        std::ofstream(folder / "manifest.json", std::ios::trunc) << payload;
        return read_card_status(root);
    };
    // As the server writes it: the folder is the UTC day, the import ended the evening before in Texas.
    auto status = write(R"({"complete": true, "cards": 4101, "date": "2026-11-29", "finished_utc": "2026-11-29T00:12:38.417116+00:00", "pages": 165})");
    CHECK(status && status->date == "2026-11-29" && status->finished == "2026-11-29T00:12:38.417116+00:00");
    status = write(R"({"complete": true, "cards": 4101, "date": "2026-11-29", "finished_utc": "2026-11-29T23:59:59Z"})");
    CHECK(status && status->finished == "2026-11-29T23:59:59Z");
    status = write(R"({"complete": true, "cards": 4101, "date": "2026-11-29", "finished_utc": "2026-11-30T00:12:38Z"})");
    CHECK(status && status->finished == "2026-11-30T00:12:38Z");
    for (const auto bad : {R"("2026-11-28T23:00:00+00:00")", R"("2026-11-29T00:12:38+02:00")", R"("2026-11-29T25:00:00Z")",
                           R"("2026-11-29T00:12:38.Z")", R"("2026-11-29")", "12"})
    {
        status = write((std::string(R"({"complete": true, "cards": 7, "date": "2026-11-29", "finished_utc": )") + bad + "}").c_str());
        CHECK(status && status->cards == 7 && status->finished.empty());
    }
    std::error_code ignored;
    fs::remove_all(root, ignored);
}

namespace
{
    // Whether a thread other than the caller's could take the named mutex right now (Windows mutexes are
    // recursive on the owning thread, so the check runs on its own thread).
    bool free_elsewhere(const std::string& name)
    {
        bool free{};
        std::thread([&]
        {
            const auto mutex = CreateMutexA(nullptr, FALSE, name.c_str());
            if (!mutex) return;
            const auto state = WaitForSingleObject(mutex, 0);
            free = state == WAIT_OBJECT_0 || state == WAIT_ABANDONED;
            if (free) ReleaseMutex(mutex);
            CloseHandle(mutex);
        }).join();
        return free;
    }
}

TEST(native_tests_never_hold_the_lock_a_launcher_on_this_pc_uses)
{
    // A launcher's Play was refused ("Close the active card import or game session") while this suite
    // held Show 23's activity lock under its real name.
    const activity_lock held(activity::play);
    CHECK(held);
    CHECK(free_elsewhere(games::show23.activity_mutex));
    CHECK(!free_elsewhere(utils::test_instance::object_name(games::show23.activity_mutex)));
}

TEST(activity_lock_names_its_holder_and_waits_for_one_that_is_finishing)
{
    CHECK(activity_lock::holder() == activity::none);
    std::atomic_int taken{};
    std::atomic_bool release{};
    std::thread importer([&]
    {
        const activity_lock cards(activity::cards);
        taken = cards ? 1 : 2;
        while (!release) Sleep(5);
        Sleep(150);
    });
    while (!taken) Sleep(5);
    CHECK(taken == 1);
    CHECK(activity_lock::holder() == activity::cards);
    {
        const activity_lock refused(activity::play);
        CHECK(!refused);
        CHECK(activity_lock::holder() == activity::cards);
    }
    release = true;
    const auto start = std::chrono::steady_clock::now();
    {
        const activity_lock play(activity::play, std::chrono::seconds(5));
        CHECK(play);
        CHECK(activity_lock::holder() == activity::play);
        CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(4));
    }
    importer.join();
    CHECK(activity_lock::holder() == activity::none);

    // Another program holds the lock: refused after the wait, and nothing of this launcher is named.
    std::atomic_int other{};
    std::thread program([&]
    {
        const auto mutex = CreateMutexA(nullptr, FALSE, utils::test_instance::object_name(games::show23.activity_mutex).c_str());
        other = mutex && WaitForSingleObject(mutex, 0) == WAIT_OBJECT_0 ? 1 : 2;
        while (other != 3) Sleep(5);
        if (mutex) { ReleaseMutex(mutex); CloseHandle(mutex); }
    });
    while (!other) Sleep(5);
    CHECK(other == 1);
    {
        const activity_lock refused(activity::play, std::chrono::milliseconds(100));
        CHECK(!refused);
        CHECK(activity_lock::holder() == activity::none);
    }
    other = 3;
    program.join();
    CHECK(activity_lock(activity::cards));
}
