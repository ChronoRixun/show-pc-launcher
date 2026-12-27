#include "std_include.hpp"
#include "test.hpp"
#include "games/game.hpp"
#include "show23/card_import.hpp"
#include "show23/input_paths.hpp"

#include <utils/string.hpp>
#include <utils/test_instance.hpp>
#include <Windows.h>
#include <atomic>
#include <cstdio>
#include <fstream>
#include <optional>
#include <span>
#include <thread>

using namespace show23;

TEST(card_download_request_pauses_for_play_and_resumes_once)
{
    const fs::path install = L"Q:/Show 20";
    card_download_request request;
    request.begin(install);
    CHECK(request.wanted() && !request.take_resume(false));
    request.pause_for_play();
    CHECK(request.paused() && !request.take_resume(false));
    request.play_ended();
    CHECK(!request.paused() && request.take_resume(false));
    CHECK(!request.take_resume(false));
    request.pause_for_play();
    request.play_ended();
    CHECK(request.take_resume(false));
}

TEST(card_download_request_restores_the_step_and_resumes_only_when_unblocked)
{
    const fs::path install = L"Q:/Show 20";
    card_download_request before;
    before.begin(install);
    before.cards_finished();
    card_download_request next(before.record());
    CHECK(!next.forget_other_install(install));
    CHECK(next.wanted() && next.step() == card_step::ratings);
    CHECK(!next.take_resume(true)); // Offline, playing, or runtime checks still pending.
    CHECK(next.take_resume(false) && !next.take_resume(false));
    next.clear(); // Explicit Cancel or a completed queue.
    CHECK(next.record().empty() && !card_download_request(next.record()).take_resume(false));
    card_download_request moved(before.record());
    CHECK(moved.forget_other_install(fs::path(L"Q:/Replacement")));
    CHECK(moved.record().empty() && !moved.take_resume(false));
}

TEST(card_import_reads_bounded_json_only_for_the_active_step)
{
    card_progress progress;
    using enum card_step;
    CHECK(!parse_card_progress("import: reused pages from an earlier import", progress, ratings));
    CHECK(parse_card_progress("import: reused 6 pages from an earlier import", progress, ratings));
    CHECK(progress.reused_pages == 6);
    CHECK(parse_card_progress("import: page 8/464", progress, ratings));
    CHECK(parse_card_progress(R"(progress: {"step":"ratings","done":7,"total":464,"failed":1,"elapsed_s":6,"eta_s":200,"extra":{"path":"ignored"}})", progress, ratings));
    CHECK(progress.page == 8 && progress.total == 464 && progress.eta_seconds == 200);
    for (const auto line : {
        R"(progress: {"step":"ratings","done":9,"total":464)",
        R"(progress: {"step":"future","done":9,"total":464,"failed":0,"elapsed_s":8,"eta_s":null})",
        R"(progress: {"step":"cards","done":9,"total":464,"failed":0,"elapsed_s":8,"eta_s":null})",
        R"(progress: {"step":"ratings","done":-9,"total":464,"failed":0,"elapsed_s":8,"eta_s":null})",
        R"(progress: {"step":"ratings","done":463,"total":464,"failed":2,"elapsed_s":8,"eta_s":null})",
        R"(progress: {"step":"ratings","done":9,"total":464,"failed":0,"elapsed_s":8,"eta_s":0.5})",
        R"(progress: {"step":"ratings","done":9,"total":464,"failed":0,"elapsed_s":8,"eta_s":"unavailable"})",
        "import: done 42 cards", "import: 8 of 464 ratings pages done, run again to get the rest"})
        CHECK(!parse_card_progress(line, progress, ratings));
    const auto oversized = "progress: {\"step\":\"ratings\",\"done\":9,\"total\":464,\"failed\":0,\"elapsed_s\":8,\"eta_s\":null,\"extra\":\"" +
        std::string(512, 'x') + "\"}";
    CHECK(!parse_card_progress(oversized, progress, ratings));
    CHECK(progress.page == 8);
    CHECK(parse_card_progress(R"(progress: {"step":"ratings","done":7,"total":464,"failed":1,"elapsed_s":8,"eta_s":null})", progress, ratings));
    CHECK(progress.page == 8 && !progress.eta_seconds && !progress.done);
    CHECK(parse_card_progress("import: done 42 ratings", progress, ratings));
    CHECK(progress.done);
}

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

TEST(card_import_commands_are_unchanged_for_shows_20_23_and_24)
{
    const fs::path script = L"Q:/Server/importer.py", install = L"Q:/Install folder";
    for (const auto* game : {&games::show20, &games::show23, &games::show24})
    {
        CHECK(game->card_import && game->card_pictures);
        CHECK(card_import_arguments(script, install, *game) == std::vector<std::wstring>({L"-u", script.native(),
            L"import-cards", L"--install", install.native(), L"--pictures"}));
    }
    CHECK(card_import_arguments(script, install, games::show20, card_step::ratings) == std::vector<std::wstring>({
        L"-u", script.native(), L"import-ratings", L"--install", install.native()}));
    // Show 20 has a script of its own; the servers of Shows 23 and 24 take the command themselves.
    CHECK(games::show20.card_script && std::string_view(games::show20.card_script) == "card_import.py");
    CHECK(!games::show23.card_script && !games::show24.card_script);
}

TEST(card_import_tells_missing_pictures_from_a_failed_connection)
{
    card_progress_lines lines;
    const std::string_view log = "import: page 1/1\nimport: cards done 3152 cards\nimport: pictures 815/1116 90000 bytes\r\n"
        "import: pictures incomplete 301\nimport: All cards are here. 301 pictures are still missing; "
        "run the download again later to get them.\nimport: network error: 301 pictures still missing (timed out)\n";
    lines.append(log, {});
    const auto& stopped = lines.progress();
    CHECK(stopped.pictures_missing == 301 && stopped.pictures == 815 && stopped.picture_total == 1116 && !lines.completed());
    card_progress progress;
    for (const auto line : {"import: pictures incomplete", "import: pictures incomplete ", "import: pictures incomplete 0",
        "import: pictures incomplete -3", "import: pictures incomplete 3x", "import: pictures incomplete 3 4"})
        CHECK(!parse_card_progress(line, progress) && !progress.pictures_missing);
    CHECK(!parse_card_progress("import: pictures incomplete 3", progress, card_step::ratings));

    const std::string_view network = "network", missing = "picturesMissing", failed = "failed";
    const card_status whole{3152, "2026-12-24"}, partial{3152, "2026-12-24", {}, {}, 301};
    CHECK(card_exit_status(2, stopped, partial) == missing);
    // The line, the exit code and the manifest have to agree.
    CHECK(card_exit_status(2, progress, partial) == network);
    CHECK(card_exit_status(2, stopped, whole) == network && card_exit_status(2, stopped, std::nullopt) == network);
    CHECK(card_exit_status(1, stopped, partial) == failed && card_exit_status(std::nullopt, stopped, partial) == failed);
    CHECK(card_exit_status(0, stopped, partial) == failed); // 0 without "done" isn't a finished import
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
    CHECK(status && status->cards == 5012 && status->date == "2026-12-01" && !status->missing_pictures);
    const auto pictures = [&](const char* value)
    {
        write("2026-12-02", (std::string(R"({"complete":true,"cards":3152,"date":"2026-12-02","pictures":)") + value + "}").c_str());
        const auto read = read_card_status(root);
        CHECK(read && read->cards == 3152);
        return read ? read->missing_pictures : 0u;
    };
    CHECK(pictures(R"({"state":"partial","done":815,"wanted":1116,"missing":301})") == 301);
    for (const auto* value : {R"({"state":"complete","done":1116,"wanted":1116})", R"({"state":"pending"})", R"({"state":"not asked"})",
        R"({"state":"partial"})", R"({"state":"partial","missing":-1})", R"({"state":7,"missing":3})", R"("partial")", "null"})
        CHECK(pictures(value) == 0);
    std::error_code ignored;
    fs::remove_all(root, ignored);
}

TEST(card_status_reads_never_keep_the_importer_from_writing_its_manifest)
{
    const auto root = fs::absolute("build") / ("card-manifest-share-" + std::to_string(GetCurrentProcessId()) +
        "-" + std::to_string(GetTickCount64()));
    const auto folder = root / "data/import-cache/2026-12-10";
    fs::create_directories(folder);
    const auto manifest = folder / "manifest.json";
    const std::string payload = R"({"complete":true,"cards":4101,"date":"2026-12-10","pages":3,"source":"fixture"})";
    std::ofstream(manifest, std::ios::binary) << payload;
    // What the importer does: Python's write_text opens the existing file with CREATE_ALWAYS.
    const auto writer_can_open = [&]
    {
        const HANDLE file = CreateFileW(manifest.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                                        FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return false;
        DWORD written{};
        WriteFile(file, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr);
        CloseHandle(file);
        return written == payload.size();
    };
    {
        // A pin for reading keeps writers out unless the caller allows them.
        const auto locked = input_paths::inspect(manifest, false, true);
        CHECK(locked.error == input_paths::path_error::none && !locked.pins.empty());
        CHECK(!writer_can_open());
    }
    {
        const auto shared = input_paths::inspect(manifest, false, true, true);
        CHECK(shared.error == input_paths::path_error::none && !shared.pins.empty());
        CHECK(writer_can_open());
    }
    // The status poll and the importer's final write at the same time: the write must never be refused.
    std::atomic<bool> stop{false};
    std::atomic<int> reads{0}, wrong{0};
    std::thread poller([&]
    {
        while (!stop)
        {
            // A read that overlaps a write finds nothing; it never finds a wrong count.
            const auto status = read_card_status(root);
            if (status && (status->cards != 4101 || status->date != "2026-12-10")) ++wrong;
            ++reads;
        }
    });
    int refused{};
    for (int attempt = 0; attempt < 400; ++attempt)
        if (!writer_can_open()) ++refused;
    stop = true;
    poller.join();
    CHECK(refused == 0);
    CHECK(reads > 0 && wrong == 0);
    std::error_code ignored;
    fs::remove_all(root, ignored);
}

TEST(card_status_stays_the_last_one_read_while_our_own_import_runs)
{
    const auto root = fs::absolute("build") / ("card-status-kept-" + std::to_string(GetCurrentProcessId()) +
        "-" + std::to_string(GetTickCount64()));
    const auto cache = root / "first/data/import-cache", other = root / "second";
    const auto publish = [](const fs::path& folder, int cards)
    {
        fs::create_directories(folder);
        std::ofstream(folder / "manifest.json", std::ios::trunc) << R"({"complete":true,"cards":)" << cards
            << R"(,"ratings":4,"date":"2026-12-10","finished_utc":"2026-12-10T10:00:00Z"})";
    };
    const auto count = [](const std::optional<card_status>& status) { return status ? status->cards : 0u; };
    const auto install = root / "first";
    const auto& game = games::show20;
    card_status_cache statuses;

    // Nothing read yet: read once, also when that finds no import.
    CHECK(!statuses.cards(install, game, card_step::cards) && !statuses.ratings(install, card_step::ratings));
    publish(cache / "2026-12-10", 10);
    publish(cache / "ratings/2026-12-10", 0);
    CHECK(!statuses.cards(install, game, card_step::cards) && !statuses.ratings(install, card_step::ratings));
    // The ratings step doesn't write the cards' manifest, nor the other way round.
    CHECK(count(statuses.cards(install, game, card_step::ratings)) == 10 && statuses.ratings(install, card_step::cards));

    publish(cache / "2026-12-10", 20);
    fs::remove(cache / "ratings/2026-12-10/manifest.json");
    CHECK(count(statuses.cards(install, game, card_step::cards)) == 10 && statuses.ratings(install, card_step::ratings));
    // The import has ended, or it isn't ours.
    CHECK(count(statuses.cards(install, game, {})) == 20 && !statuses.ratings(install, {}));

    // Never another install's status.
    publish(other / "data/import-cache/2026-12-10", 30);
    CHECK(count(statuses.cards(other, game, card_step::cards)) == 30);
    std::error_code ignored;
    fs::remove_all(root, ignored);
}

TEST(card_import_ignores_the_ratings_cache_and_uses_its_own_completion_record)
{
    const auto root = fs::absolute("build") / ("ratings-cache-fixture-" + std::to_string(GetCurrentProcessId()));
    const auto ratings = root / "data/import-cache/ratings/2026-12-05";
    fs::create_directories(ratings);
    const auto cache = root / "data/import-cache";
    for (const auto* name : {"cards-progress.json", "ratings-progress.json"})
        std::ofstream(cache / name) << R"({"done":3,"total":464,"eta_s":null})";
    for (const auto* name : {"showzone-pages", "showzone-live-pages"})
    {
        fs::create_directories(cache / name);
        std::ofstream(cache / name / "manifest.json") << R"({"complete":true,"cards":8,"date":"2026-12-05"})";
    }
    const auto manifest = ratings / "manifest.json";
    std::ofstream(manifest) << R"({"complete":false,"date":"2026-12-05","ratings":4,"finished_utc":"2026-12-05T01:00:00Z"})";
    CHECK(!ratings_import_complete(root));
    std::ofstream(manifest) << R"({"complete":true,"date":"2026-12-04","ratings":4,"finished_utc":"2026-12-05T01:00:00Z"})";
    CHECK(!ratings_import_complete(root));
    std::ofstream(manifest) << R"({"complete":true,"date":"2026-12-05","ratings":4,"finished_utc":"2026-12-05T01:00:00Z","missing":1,"records":4,"pages":5,"partial":true,"records_file":"ratings.json","source":"fixture"})";
    CHECK(ratings_import_complete(root));
    CHECK(!read_card_status(root, games::show20));
    const auto cards = cache / "2026-12-05";
    fs::create_directories(cards);
    std::ofstream(cards / "manifest.json") << R"({"complete":true,"date":"2026-12-05","cards":9,"cards_by_version":{"1.00":9,"1.08":10},"missing":1})";
    const auto status = read_card_status(root, games::show20);
    CHECK(status && status->cards == 9);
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

// This executable, copied as a server part's python/python.exe, plays Show 21's and 22's importer: four pages, each kept
// on disk and printed as the real one prints it. mode.txt in the install says how the run goes.
std::optional<int> fake_card_importer(const std::span<wchar_t*> args)
{
    if (fs::path(args.front()).filename() != L"python.exe") return std::nullopt;
    if (args.size() < 7) return 90;
    const fs::path install = args[6];
    {
        std::ofstream seen(install / "arguments.txt", std::ios::binary);
        for (const wchar_t* argument : args.subspan(1)) seen << utils::string::convert(std::wstring(argument)) << '\n';
    }
    std::string mode;
    std::ifstream(install / "mode.txt") >> mode;
    const auto folder = install / "data/import-cache/2026-12-26";
    fs::create_directories(folder / "raw");
    for (int page = 1; page <= 4; ++page)
    {
        const auto kept = folder / "raw" / (std::to_string(page) + ".json");
        if (!fs::exists(kept))
        {
            if (page == 3 && mode == "network")
            {
                std::fputs("import: network error: timed out\n", stderr);
                return 2;
            }
            if (page == 3 && mode == "failed")
            {
                std::fputs("import: invalid pagination on page 3\n", stderr);
                return 1;
            }
            std::ofstream(kept) << "{}";
        }
        std::printf("import: page %d/4\n", page);
        std::fflush(stdout);
        if (page == 2 && mode == "wait") Sleep(60'000);
    }
    std::ofstream(folder / "manifest.json") << R"({"complete": true, "cards": 3115, "date": "2026-12-26",)"
        R"( "finished_utc": "2026-12-26T10:02:31.417116+00:00", "pages": 4, "pictures": {"state": "not asked"}})";
    std::puts("import: cards done 3115 cards");
    std::puts("import: done 3115 cards");
    return 0;
}

static void card_import_runs_without_pictures_and_keeps_finished_pages(const games::game_descriptor& tile)
{
    const auto root = fs::current_path() / "build" / (std::string(tile.key) + " import fixture " + std::to_string(GetCurrentProcessId()) +
        " " + std::to_string(GetTickCount64()));
    const auto install = root / "install folder", server = root / "server part";
    fs::create_directories(install);
    fs::create_directories(server / "python");
    std::ofstream(server / "olserver.py") << "fixture";
    wchar_t image[MAX_PATH]{};
    CHECK(GetModuleFileNameW(nullptr, image, MAX_PATH));
    fs::copy_file(image, server / tile.server_python);
    // The real ports belong to whatever runs on this PC.
    auto game = tile;
    game.ports = {};
    const auto kept = install / "data/import-cache/2026-12-26/raw";

    std::vector<card_progress> seen;
    const auto run = [&](const char* mode, const std::function<bool()>& cancel = {})
    {
        std::ofstream(install / "mode.txt", std::ios::trunc) << mode;
        seen.clear();
        return import_cards(install, server, cancel, [&](const card_progress& next) { seen.push_back(next); }, game);
    };
    const auto status = [](const card_import_result& result) { return std::string_view(result.status); };

    // Play holds the same lock, so the importer never runs beside the game.
    std::atomic_int playing{};
    std::thread play([&]
    {
        const activity_lock held(activity::play, {}, game);
        playing = held ? 1 : 2;
        while (playing != 3) Sleep(5);
    });
    while (!playing) Sleep(5);
    CHECK(playing == 1);
    CHECK(status(run("done")) == "occupied");
    playing = 3;
    play.join();
    CHECK(!fs::exists(install / "arguments.txt"));

    const auto canceled = run("wait", [&] { return !seen.empty() && seen.back().page == 2; });
    CHECK(status(canceled) == "canceled");
    CHECK(fs::exists(kept / "2.json") && !fs::exists(kept / "3.json"));

    const auto network = run("network");
    CHECK(status(network) == "network");
    CHECK(seen.size() == 2 && seen.back().page == 2 && seen.back().total == 4);
    CHECK(fs::exists(kept / "2.json") && !read_card_status(install, game));
    CHECK(network.log.parent_path().filename() == "logs" && fs::file_size(network.log) > 0);
    CHECK(status(run("failed")) == "failed");

    // Trying again goes on with page 3.
    CHECK(status(run("done")) == "complete");
    CHECK(!seen.empty() && seen.back().done && seen.back().cards == 3115 && seen.back().page == 4);
    CHECK(std::ranges::none_of(seen, [](const auto& step) { return step.counted || step.pictures_missing; }));
    const auto cards = read_card_status(install, tile);
    CHECK(cards && cards->cards == 3115 && cards->date == "2026-12-26" && !cards->missing_pictures);

    std::vector<std::string> arguments;
    {
        std::ifstream file(install / "arguments.txt", std::ios::binary);
        for (std::string line; std::getline(file, line);) arguments.push_back(line);
    }
    CHECK(arguments.size() == 6);
    if (arguments.size() == 6)
    {
        CHECK(arguments[0] == "-B" && arguments[1] == "-u" && arguments[3] == "import-cards" && arguments[4] == "--install");
        CHECK(fs::path(arguments[2]).filename() == "olserver.py");
        CHECK(fs::path(arguments[5]).filename() == "install folder");
    }
    std::error_code ignored;
    fs::remove_all(root, ignored);
}

TEST(show21_card_import_runs_without_pictures_and_keeps_finished_pages) { card_import_runs_without_pictures_and_keeps_finished_pages(games::show21); }
TEST(show22_card_import_runs_without_pictures_and_keeps_finished_pages) { card_import_runs_without_pictures_and_keeps_finished_pages(games::show22); }

TEST(show22_card_pictures_are_one_switch)
{
    const auto pictures = [](const games::game_descriptor& game)
    {
        const auto args = card_import_arguments(L"olserver.py", L"install", game, card_step::cards);
        CHECK(args.size() > 3 && args[0] == L"-B" && args[3] == L"import-cards");
        return std::ranges::find(args, L"--pictures") != args.end();
    };
    auto game = games::show22;
    CHECK(!game.card_pictures && !pictures(game));
    game.card_pictures = true;
    CHECK(pictures(game));
}
