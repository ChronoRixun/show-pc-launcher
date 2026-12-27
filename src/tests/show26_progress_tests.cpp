#include "std_include.hpp"
#include "test.hpp"
#include "games/show26_progress.hpp"
#include "show23/input_paths.hpp"

#include <versions/records.hpp>

#include <cstdio>
#include <fstream>
#include <map>
#include <thread>

namespace
{
    namespace fs = std::filesystem;
    using show26_progress::ending;
    using show26_progress::kept;

    void write(const fs::path& path, const std::string_view text)
    {
        fs::create_directories(path.parent_path());
        std::ofstream(path, std::ios::binary) << text;
    }

    std::string read(const fs::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(file), {}};
    }

    // As the game writes it: META is the SHA-256 of SAVE_000.
    void complete_save(const fs::path& folder, const std::string_view text)
    {
        write(folder / "TITLE", "title");
        write(folder / "SAVE_000", text);
        const auto hash = show23::input_paths::sha256(show23::input_paths::inspect(folder / "SAVE_000", false, true)).value();
        std::string bytes;
        for (std::size_t i = 0; i < hash.size(); i += 2) bytes += static_cast<char>(std::stoi(hash.substr(i, 2), nullptr, 16));
        write(folder / "META", bytes);
    }

    // A made-up run folder and a store beside it.
    struct place
    {
        fs::path root = fs::temp_directory_path() / (L"sp-progress-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
            std::to_wstring(GetTickCount64()));
        fs::path run = root / L"launcher \u00e9" / "run", work = root / L"launcher \u00e9" / "run.progress", store = root / "store";
        std::int64_t now = 1'800'000'000;

        place() { fs::create_directories(run); write(run / "preview26.json", "{}"); }
        ~place() { std::error_code ignored; fs::remove_all(root, ignored); }

        void play(const std::string& state)
        {
            write(run / "dd-state.json", "{\"state\":\"" + state + "\"}");
            write(run / "_sd" / "slot 1" / "save.bin", "career " + state);
            write(run / "download0" / "ARENAUNIFORMS" / "made.bin", "uniform");
        }
        kept keep(const ending end = ending::closed, const std::string& line = "aaaa", const std::string& version = "0.1.18")
        {
            return show26_progress::keep(store, run, line, version, end, ++now);
        }
        std::string put(const std::string& id, const std::string& version = "0.1.18")
        {
            return show26_progress::put_back(store, run, id, version);
        }
        // A new Set up in the place of the old one.
        void set_up_again()
        {
            fs::remove_all(run);
            fs::create_directories(run);
            write(run / "preview26.json", "{}");
            write(run / "app0" / "eboot.bin", "game");
        }
        // What the game leaves after a start to the title or the menu, whoever plays.
        void start_only()
        {
            for (const auto* name : {"savedata.blocks", "savedata.param", "savedata/PLYA00000000A8C35ADF/META", "savedata/PLYA00000000A8C35ADF/SAVE_000",
                "savedata/PLYA00000000A8C35ADF/TITLE", "savedata/SETT00000000A99332C6/META", "savedata/SETT00000000A99332C6/SAVE_000",
                "savedata/SETT00000000A99332C6/TITLE"}) write(run / "_sd" / name, "starter");
            write(run / "_trophy" / "268435456_0.stats.txt", "0 0 0");
            write(run / "download0" / "LG.DAT", "starter");
            write(run / "download0" / "ARENAUNIFORMS" / "made.bin", "again");
            write(run / "dd-state.lock", "");
        }
        bool leftovers() const
        {
            return std::ranges::any_of(fs::directory_iterator(run.parent_path()), [&](const auto& entry) { return entry.path() != run; });
        }
        std::vector<show26_progress::copy> all() const { return show26_progress::copies(store); }
        std::string state() const { return read(run / "dd-state.json"); }
        fs::path blob(const show26_progress::copy& value, const std::string& path) const
        {
            return store / "files" / std::ranges::find(value.files, path, &show26_progress::file::path)->sha256;
        }
    };
}

TEST(show26_progress_copies_only_what_the_player_made_and_only_when_it_changed)
{
    place at;
    CHECK(at.keep() == kept::nothing);
    write(at.run / "_trophy" / "one.txt", "x");
    CHECK(at.keep() == kept::nothing); // set up, never played
    at.play("one");
    write(at.run / "download0" / "UI_DOWNLOAD" / "big.bin", "again");
    write(at.run / "download0" / "PLAYER_LIVE_ROSTERS.ZIP", "again");
    write(at.run / "app0" / "eboot.bin", "game");
    write(at.run / "logs" / "a.log", "log");
    CHECK(at.keep() == kept::made);
    CHECK(at.keep() == kept::unchanged);
    const auto all = at.all();
    CHECK(all.size() == 1 && all[0].good() && all[0].version == "0.1.18" && all[0].files.size() == 4);
    CHECK(show26_progress::intact(at.store, all[0]));
    at.play("two");
    CHECK(at.keep(ending::stopped) == kept::made);
    CHECK(at.all().size() == 2);
    // The uniform is in both copies and lies there once.
    CHECK(std::distance(fs::directory_iterator(at.store / "files"), fs::directory_iterator{}) == 6);
}

TEST(show26_progress_is_never_copied_while_the_game_has_the_run_or_a_save_is_half_written)
{
    place at;
    at.play("one");
    {
        const show23::input_paths::handle game(CreateFileW((at.run / ".play26.lock").c_str(), GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, 0, nullptr));
        CHECK(LockFile(game.get(), 0, 0, 1, 0));
        CHECK(at.keep() == kept::busy);
        CHECK(at.put("any") == "playing");
    }
    {
        const show23::input_paths::handle writer(CreateFileW((at.run / "dd-state.json").c_str(), GENERIC_WRITE,
            FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
        CHECK(at.keep() == kept::busy);
    }
    write(at.run / "_sd" / "save.bin.tmp.12.34", "half");
    CHECK(at.keep() == kept::busy);
    fs::remove(at.run / "_sd" / "save.bin.tmp.12.34");
    fs::create_directories(at.run / "_sd_backup_tmp");
    CHECK(at.keep() == kept::busy);
    fs::remove(at.run / "_sd_backup_tmp");
    write(at.work / "list", "dd-state.json\n*1\n"); // a put-back that isn't undone yet
    CHECK(at.keep() == kept::busy);
    fs::remove_all(at.work);
    fs::remove(at.run / "dd-state.json");
    write(at.run / ".dd-state-x", "{}"); // the server's temporary file and nothing else
    CHECK(at.keep() == kept::busy);
    at.play("one");
    CHECK(at.all().empty());
    CHECK(at.keep() == kept::made);
}

TEST(show26_progress_after_a_crash_or_damaged_never_pushes_out_the_ten_good_copies)
{
    place at;
    for (int i = 0; i < 12; ++i)
    {
        at.play(std::to_string(i));
        CHECK(at.keep() == kept::made);
    }
    CHECK(at.all().size() == 10);
    for (int i = 0; i < 6; ++i)
    {
        at.play("crash " + std::to_string(i));
        CHECK(at.keep(ending::crashed) == kept::made);
    }
    write(at.run / "dd-state.json", "{\"state\":"); // cut off, although the session seemed to end properly
    CHECK(at.keep() == kept::made);
    auto all = at.all();
    CHECK(std::ranges::count_if(all, &show26_progress::copy::good) == 10);
    CHECK(all.size() == 13 && !all[0].good());

    // The newest good one is damaged later: ten whole ones stay behind it.
    const auto newest = *std::ranges::find_if(all, &show26_progress::copy::good);
    write(at.blob(newest, "dd-state.json"), "damaged");
    CHECK(!show26_progress::intact(at.store, newest));
    at.play("after");
    CHECK(at.keep() == kept::made);
    all = at.all();
    CHECK(std::ranges::count_if(all, [&](const auto& value) { return value.good() && show26_progress::intact(at.store, value); }) == 10);
    at.set_up_again();
    CHECK(at.put(newest.id) == "damaged");
    CHECK(!show26_progress::has_progress(at.run));
}

TEST(show26_progress_of_another_install_stays)
{
    place at;
    at.play("other");
    CHECK(at.keep(ending::closed, "bbbb") == kept::made);
    for (int i = 0; i < 12; ++i)
    {
        at.play(std::to_string(i));
        CHECK(at.keep() == kept::made);
    }
    const auto all = at.all();
    CHECK(all.size() == 11 && all.back().line == "bbbb" && show26_progress::intact(at.store, all.back()));
    CHECK(show26_progress::line_of("id", L"C:\\One\\run") == show26_progress::line_of("id", L"c:\\one\\RUN"));
    CHECK(show26_progress::line_of("id", L"C:\\One\\run") != show26_progress::line_of("id", L"C:\\Two\\run"));
    CHECK(show26_progress::line_of("id", L"C:\\One\\run") != show26_progress::line_of("new", L"C:\\One\\run"));
}

TEST(show26_progress_put_back_that_was_cut_off_is_undone)
{
    // Only what a start leaves can be in the way of a copy, and what was put in is in the store.
    const std::string names = "_sd/savedata/PLYA0001";
    const auto in_store = [&](place& at)
    {
        for (const auto* name : {"a.bin", "both.bin", "z.bin"}) write(at.run / names / name, "after");
        write(at.run / "dd-state.json", "{\"state\":\"copy\"}");
        CHECK(at.keep() == kept::made);
        fs::remove(at.run / "dd-state.json");
        fs::remove_all(at.run / "_sd");
    };
    // Every point between two moves: what was taken out so far lies in old, what was put in is gone from new.
    const std::vector<std::string> before{"a.bin", "both.bin"}, after{"both.bin", "z.bin"};
    for (std::size_t steps = 0; steps <= before.size() + after.size(); ++steps)
    {
        for (const bool interrupted_again : {false, true})
        {
            place at;
            in_store(at);
            for (const auto& name : before) write(at.run / names / name, "before");
            for (const auto& name : after) write(at.work / "new" / names / name, "after");
            fs::create_directories(at.work / "old" / names);
            write(at.work / "list", names + "/both.bin\n" + names + "/z.bin\n*2\n");
            for (std::size_t i = 0; i < steps; ++i)
            {
                if (i < before.size()) fs::rename(at.run / names / before[i], at.work / "old" / names / before[i]);
                else fs::rename(at.work / "new" / names / after[i - before.size()], at.run / names / after[i - before.size()]);
            }
            if (interrupted_again && steps)
            {
                // Something holds one of the files, so the first attempt can't finish either.
                const auto held = steps > before.size() ? at.run / names / after[steps - before.size() - 1] : at.work / "old" / names / before[steps - 1];
                const show23::input_paths::handle other(CreateFileW(held.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
                CHECK(!show26_progress::recover(at.store, at.run));
            }
            CHECK(show26_progress::recover(at.store, at.run));
            CHECK(read(at.run / names / "a.bin") == "before" && read(at.run / names / "both.bin") == "before");
            CHECK(!fs::exists(at.run / names / "z.bin") && !fs::exists(at.work));
        }
    }
    {
        place at; // a list that can't be read, is cut short or is gone: nothing may be called undone, and nothing is lost
        in_store(at);
        write(at.run / names / "z.bin", "after"); // already put in, and new there
        write(at.work / "new" / names / "a.bin", "after");
        fs::create_directories(at.work / "old");
        CHECK(!show26_progress::recover(at.store, at.run)); // into an empty run: "old" has nothing
        write(at.work / "old" / names / "a.bin", "before");
        const auto untouched = [&]
        {
            return read(at.run / names / "z.bin") == "after" && read(at.work / "old" / names / "a.bin") == "before" && !fs::exists(at.run / names / "a.bin");
        };
        CHECK(!show26_progress::recover(at.store, at.run) && untouched() && at.keep() == kept::busy);
        write(at.work / "list", names + "/a.bin\n");
        CHECK(!show26_progress::recover(at.store, at.run) && untouched());
        write(at.work / "list", names + "/a.bin\n" + names + "/z.bin\n*2\n");
        {
            const show23::input_paths::handle other(CreateFileW((at.work / "list").c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_DELETE,
                nullptr, OPEN_EXISTING, 0, nullptr));
            CHECK(!show26_progress::recover(at.store, at.run) && untouched() && fs::exists(at.work / "list"));
        }
        CHECK(show26_progress::recover(at.store, at.run) && read(at.run / names / "a.bin") == "before" && !fs::exists(at.run / names / "z.bin"));
        CHECK(!at.leftovers());
    }
    place at; // cut off while staging, or while tidying up after the end: the run is whole, the rest goes the next time
    at.play("one");
    CHECK(at.keep() == kept::made);
    const auto one = at.all()[0].id;
    at.play("two");
    write(fs::path(at.work) += "-" + versions::request_id() + "/new/dd-state.json", "half");
    write(fs::path(at.work) += "-" + versions::request_id() + "/old/dd-state.json", "gone");
    const auto mine = fs::path(at.work) += "-backup";
    write(mine / "dd-state.json", "the player's own");
    CHECK(show26_progress::recover(at.store, at.run) && at.state() == "{\"state\":\"two\"}");
    at.set_up_again();
    CHECK(at.put(one).empty() && at.state() == "{\"state\":\"one\"}" && fs::exists(mine / "dd-state.json"));
    fs::remove_all(mine);
    CHECK(!at.leftovers());
}

TEST(show26_progress_makes_and_deletes_nothing_while_a_record_cannot_be_read)
{
    place at;
    for (int i = 0; i < 10; ++i)
    {
        at.play(std::to_string(i));
        CHECK(at.keep() == kept::made);
    }
    const auto all = at.all();
    at.play("next");
    {
        const show23::input_paths::handle scanner(CreateFileW((at.store / "copies" / "aaaa" / (all[0].id + ".json")).c_str(), GENERIC_READ, 0,
            nullptr, OPEN_EXISTING, 0, nullptr));
        CHECK(at.keep() == kept::failed);
    }
    {
        // Open for everybody, but the content is locked.
        const show23::input_paths::handle backup(CreateFileW((at.store / "copies" / "aaaa" / (all[0].id + ".json")).c_str(), GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
        CHECK(LockFile(backup.get(), 0, 0, 1 << 20, 0));
        CHECK(at.keep() == kept::failed);
    }
    write(at.store / "copies" / "aaaa" / "empty.json", ""); // nobody's record doesn't stop anything
    CHECK(at.all().size() == 10 && at.all().back().id == all.back().id && show26_progress::intact(at.store, all.back()));
    CHECK(at.keep() == kept::made && at.all().size() == 10);
}

TEST(show26_progress_with_a_missing_save_is_not_a_good_copy_and_the_next_one_is)
{
    place at;
    at.play("one");
    CHECK(at.keep() == kept::made && at.all()[0].good());
    fs::remove_all(at.run / "_sd");
    CHECK(at.keep(ending::crashed) == kept::made);
    CHECK(at.keep() == kept::unchanged && !at.all()[0].good()); // the same files don't become good by a quiet session
    write(at.run / "dd-state.json", "{\"state\":\"two\"}");
    CHECK(at.keep() == kept::made && at.all()[0].good());
    write(at.run / "dd-state.json", "");
    CHECK(at.keep() != kept::made || !at.all()[0].good());
}

TEST(show26_progress_keeps_the_last_copy_with_a_save_that_disappeared)
{
    place at;
    const auto save = [&](const std::string& name, const std::string& text)
    {
        complete_save(at.run / "_sd" / "savedata" / name, text);
    };
    const auto has = [&](const std::string& id) { return std::ranges::count(show26_progress::copies(at.store), id, &show26_progress::copy::id) == 1; };
    const auto lost = [&] { return show26_progress::with_lost_saves(at.store, show26_progress::copies(at.store), "aaaa"); };
    const auto sessions = [&](const int count, const std::string& text)
    {
        for (int i = 0; i < count; ++i) { at.play(text + std::to_string(i)); CHECK(at.keep() == kept::made); }
    };
    save("CARR0001", "career"); save("FRAN0002", "franchise"); save("PLYA0003", "name");
    at.play("first");
    CHECK(at.keep() == kept::made && lost().empty());
    const auto both = show26_progress::copies(at.store).front().id;

    // The career goes, then the franchise: two copies stay, one for each, however many sessions follow.
    fs::remove_all(at.run / "_sd/savedata/CARR0001");
    at.play("second");
    CHECK(at.keep() == kept::made);
    const auto franchise = show26_progress::copies(at.store).front().id;
    CHECK(lost() == std::set<std::string>{both});
    fs::remove_all(at.run / "_sd/savedata/FRAN0002");
    fs::remove_all(at.run / "_sd/savedata/PLYA0003");
    sessions(15, "later");
    CHECK(has(both) && has(franchise) && show26_progress::copies(at.store).size() == show26_progress::kept_good + 3); // and the one in which it was gone
    CHECK(lost() == (std::set<std::string>{both, franchise}));

    // Back again, whoever brought it: nothing holds the old copy any more.
    save("CARR0001", "career, back");
    sessions(1, "back");
    CHECK(!has(both) && has(franchise) && lost() == std::set<std::string>{franchise});

    // An emptied save counts as gone. A damaged copy is no last copy: the one before it stays as well.
    const auto career = show26_progress::copies(at.store).front();
    save("CARR0001", "career, newer");
    sessions(1, "newer");
    const auto newer = show26_progress::copies(at.store).front();
    write(at.run / "_sd/savedata/CARR0001/SAVE_000", "");
    const auto blob = std::ranges::find(newer.files, "_sd/savedata/CARR0001/SAVE_000", &show26_progress::file::path)->sha256;
    write(at.store / "files" / blob, "career, NEWER"); // the same size
    sessions(12, "empty");
    CHECK(has(career.id) && has(franchise));
    // Settings names the copy that helps, not the damaged one, and it can be put back.
    CHECK(lost() == (std::set<std::string>{career.id, franchise}));
    at.set_up_again();
    CHECK(at.put(career.id).empty() && read(at.run / "_sd/savedata/CARR0001/SAVE_000") == "career, back");
}

TEST(show26_progress_a_save_that_was_cut_off_does_not_replace_the_last_whole_one)
{
    place at;
    const auto career = at.run / "_sd/savedata/CARR0001";
    complete_save(career, "the whole career");
    complete_save(at.run / "_sd/savedata/PLYA0002", "name");
    at.play("first");
    CHECK(at.keep() == kept::made);
    const auto last = show26_progress::copies(at.store).front().id;
    fs::remove_all(career);
    at.play("without it");
    CHECK(at.keep() == kept::made);
    // A crash in the middle of the next save: half a file, and no META or an old one. Then many good sessions.
    for (const bool old_meta : {false, true})
    {
        fs::remove_all(career);
        if (old_meta) complete_save(career, "another career");
        write(career / "SAVE_000", "the wh");
        at.play(old_meta ? "crash 2" : "crash");
        CHECK(at.keep(ending::crashed) == kept::made);
        for (int i = 0; i < 12; ++i) { at.play((old_meta ? "b" : "a") + std::to_string(i)); CHECK(at.keep() == kept::made); }
        CHECK(std::ranges::count(show26_progress::copies(at.store), last, &show26_progress::copy::id) == 1);
        CHECK(show26_progress::with_lost_saves(at.store, show26_progress::copies(at.store), "aaaa").contains(last));
    }
    // Whole again: it goes.
    complete_save(career, "a new career");
    for (int i = 0; i < 12; ++i) { at.play("c" + std::to_string(i)); CHECK(at.keep() == kept::made); }
    CHECK(std::ranges::count(show26_progress::copies(at.store), last, &show26_progress::copy::id) == 0);
}

TEST(show26_progress_keeps_the_last_proven_save_when_nothing_in_the_newest_copy_can_be_checked)
{
    place at;
    const auto career = at.run / "_sd/savedata/CARR0001";
    const auto has = [&](const std::string& id) { return std::ranges::count(show26_progress::copies(at.store), id, &show26_progress::copy::id) == 1; };
    const auto sessions = [&](const std::string& text) { for (int i = 0; i < 12; ++i) { at.play(text + std::to_string(i)); CHECK(at.keep() == kept::made); } };
    complete_save(career, "the whole career");
    at.play("first");
    CHECK(at.keep() == kept::made);
    const auto last = show26_progress::copies(at.store).front().id;
    write(career / "SAVE_000", "the wh"); // cut off, and no other save says that META still means something
    sessions("a");
    CHECK(has(last));
    // The other way round: the name fits, the career doesn't, and is gone later.
    complete_save(at.run / "_sd/savedata/PLYA0002", "name");
    write(career / "SAVE_000", "a career of a new kind");
    at.play("new kind");
    CHECK(at.keep() == kept::made);
    const auto kind = show26_progress::copies(at.store).front().id;
    fs::remove_all(career);
    sessions("b");
    CHECK(has(last) && has(kind));
}

TEST(show26_progress_keeps_the_last_team_even_from_an_incomplete_copy)
{
    place at;
    const auto career = at.run / "_sd/savedata/CARR0001";
    complete_save(career, "career");
    CHECK(at.keep() == kept::made);
    fs::remove_all(career); // the copy with the first team is an incomplete one
    at.play("the team");
    CHECK(at.keep() == kept::made && !at.all()[0].good());
    const auto team = show26_progress::copies(at.store).front().id;
    fs::remove(at.run / "dd-state.json");
    for (int i = 0; i < 6; ++i)
    {
        complete_save(at.run / "_sd/savedata/FRAN0002", "franchise " + std::to_string(i));
        CHECK(at.keep(ending::crashed) == kept::made);
    }
    for (int i = 0; i < 12; ++i)
    {
        complete_save(at.run / "_sd/savedata/FRAN0002", "later " + std::to_string(i));
        CHECK(at.keep() == kept::made);
    }
    CHECK(std::ranges::count(show26_progress::copies(at.store), team, &show26_progress::copy::id) == 1);
    CHECK(show26_progress::with_lost_saves(at.store, show26_progress::copies(at.store), "aaaa").contains(team));
}

TEST(show26_progress_keeps_a_last_copy_that_cannot_be_read_right_now)
{
    place at;
    const auto career = at.run / "_sd/savedata/CARR0001";
    complete_save(career, "career");
    at.play("first");
    CHECK(at.keep() == kept::made);
    const auto last = show26_progress::copies(at.store).front();
    fs::remove_all(career);
    const auto name = std::ranges::find(last.files, "_sd/savedata/CARR0001/SAVE_000", &show26_progress::file::path)->sha256;
    {
        // Another program holds it.
        show23::input_paths::handle other(CreateFileW((at.store / "files" / name).c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr));
        for (int i = 0; i < 12; ++i) { at.play("a" + std::to_string(i)); CHECK(at.keep() == kept::made); }
    }
    CHECK(std::ranges::count(show26_progress::copies(at.store), last.id, &show26_progress::copy::id) == 1);
    CHECK(show26_progress::with_lost_saves(at.store, show26_progress::copies(at.store), "aaaa") == std::set<std::string>{last.id});
}

TEST(show26_progress_keeps_a_last_copy_whose_check_cannot_be_read_right_now)
{
    place at;
    const auto career = at.run / "_sd/savedata/CARR0001";
    complete_save(career, "career");
    write(at.run / "_sd/savedata/SLID0002/SAVE_001", "another file name");
    at.play("first");
    CHECK(at.keep() == kept::made);
    const auto last = show26_progress::copies(at.store).front();
    const auto name = std::ranges::find(last.files, "_sd/savedata/CARR0001/META", &show26_progress::file::path)->sha256;
    // A cut-off one in its place, while another program holds the proof of the whole one.
    write(career / "SAVE_000", "car");
    fs::remove(career / "META");
    const auto has = [&] { return std::ranges::count(show26_progress::copies(at.store), last.id, &show26_progress::copy::id) == 1; };
    {
        show23::input_paths::handle other(CreateFileW((at.store / "files" / name).c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr));
        for (int i = 0; i < 12; ++i) { at.play("a" + std::to_string(i)); CHECK(at.keep() == kept::made); }
        CHECK(has());
    }
    at.play("b");
    CHECK(at.keep() == kept::made && has());
    // Whole again. Now only the save with the other file name holds the copy, once that one is gone.
    complete_save(career, "a new career");
    fs::remove_all(at.run / "_sd/savedata/SLID0002");
    for (int i = 0; i < 12; ++i) { at.play("c" + std::to_string(i)); CHECK(at.keep() == kept::made); }
    const auto all = show26_progress::copies(at.store);
    CHECK(std::ranges::any_of(all, [](const auto& copy)
    {
        return std::ranges::find(copy.files, "_sd/savedata/SLID0002/SAVE_001", &show26_progress::file::path) != copy.files.end();
    }));
}

TEST(show26_progress_does_not_call_saves_lost_when_a_game_update_changes_their_check)
{
    place at;
    for (const auto* name : {"CARR0001", "PLYA0002"}) complete_save(at.run / "_sd/savedata" / name, "old");
    at.play("before the update");
    CHECK(at.keep() == kept::made);
    for (const auto* name : {"CARR0001", "PLYA0002"})
    {
        write(at.run / "_sd/savedata" / name / "SAVE_000", "new");
        write(at.run / "_sd/savedata" / name / "META", std::string(32, 'n'));
    }
    at.play("after it");
    CHECK(at.keep() == kept::made);
    CHECK(show26_progress::with_lost_saves(at.store, show26_progress::copies(at.store), "aaaa").empty());
}

TEST(show26_progress_start_over_is_no_lost_save)
{
    place at;
    at.play("team");
    CHECK(at.keep() == kept::made);
    const auto lost = [&] { return show26_progress::with_lost_saves(at.store, show26_progress::copies(at.store), "aaaa"); };
    fs::rename(at.run / "dd-state.json", at.run / "dd-state.before-reset-20261225.json");
    CHECK(at.keep() == kept::made && lost().empty());
    at.play("a new team");
    CHECK(at.keep() == kept::made && lost().empty());
    // But progress that disappears later is one, whatever was set aside once.
    const auto last = show26_progress::copies(at.store).front().id;
    fs::remove(at.run / "dd-state.json");
    write(at.run / "_sd/savedata/CARR0001/SAVE_000", "career");
    CHECK(at.keep() == kept::made && lost() == std::set<std::string>{last});
}

TEST(show26_progress_leaves_the_games_own_save_keeper_alone)
{
    place at;
    // A start to the title: the keeper has a version of the player's name. That is no progress.
    at.start_only();
    write(at.run / "_sd/kept/PLYA00000000A8C35ADF/SAVE_000", "kept name");
    write(at.run / "_sd/kept/notices.jsonl", "{}\n");
    write(at.run / "_sd/kept/keeper.lock", "");
    CHECK(!show26_progress::has_progress(at.run) && at.keep() == kept::nothing);

    write(at.run / "_sd/savedata/CARR0001/SAVE_000", "career");
    write(at.run / "_sd/kept/CARR0001/SAVE_000", "career before");
    write(at.run / "_sd/kept/CARR0001.deleted.20261225T120000Z/SAVE_000", "old");
    CHECK(show26_progress::has_progress(at.run) && at.keep() == kept::made);
    auto made = show26_progress::copies(at.store).front();
    CHECK(made.good() && std::ranges::none_of(made.files, [](const auto& item) { return item.path.starts_with("_sd/kept"); }));
    // Something goes in there: nothing changed for us, and no save is missing.
    fs::remove_all(at.run / "_sd/kept/CARR0001.deleted.20261225T120000Z");
    CHECK(at.keep() == kept::unchanged);

    // Put back into a new setup that was started once: the keeper's folder there stays as it is.
    at.set_up_again();
    at.start_only();
    write(at.run / "_sd/kept/PLYA00000000A8C35ADF/SAVE_000", "new kept name");
    CHECK(at.put(made.id).empty());
    CHECK(read(at.run / "_sd/savedata/CARR0001/SAVE_000") == "career" && read(at.run / "_sd/kept/PLYA00000000A8C35ADF/SAVE_000") == "new kept name");
}

TEST(show26_progress_offers_no_old_copy_while_the_keeper_brings_a_save_back)
{
    using show26_progress::has_progress;
    place at;
    const auto career = at.run / "_sd/savedata/CARR0001", keeper = at.run / "_sd/kept";
    complete_save(career, "an older career");
    CHECK(at.keep() == kept::made);
    const auto id = show26_progress::copies(at.store).front().id;
    const auto put = [&](const bool with_keeper) { return show26_progress::put_back(at.store, at.run, id, "0.1.18", with_keeper); };
    // The game deleted its only save after a failed one. The keeper has the newest version.
    complete_save(keeper / "CARR0001", "the newest career");
    complete_save(keeper / "PLYA0002", "name");
    write(keeper / "notices.jsonl", "{}\n");
    fs::remove_all(career);
    for (const bool empty_folder : {false, true})
    {
        if (empty_folder) fs::create_directories(career);
        CHECK(!has_progress(at.run) && has_progress(at.run, true));
        CHECK(put(true) == "progress" && read(keeper / "CARR0001/SAVE_000") == "the newest career");
    }
    CHECK(at.keep() == kept::nothing); // no copy without the save meanwhile
    // With other progress there no copy goes in anyway, keeper or not.
    complete_save(at.run / "_sd/savedata/FRAN0003", "franchise");
    CHECK(put(true) == "progress" && put(false) == "progress" && read(keeper / "CARR0001/SAVE_000") == "the newest career");
    fs::remove_all(at.run / "_sd/savedata/FRAN0003");
    // Neither with a save that a power cut has left half written or empty.
    for (const auto* half : {"half", ""})
    {
        write(career / "SAVE_000", half);
        CHECK(has_progress(at.run) && put(true) == "progress" && put(false) == "progress");
        fs::remove_all(career);
    }

    // Half renamed by a power cut: .new counts, .old only without the other two.
    fs::rename(keeper / "CARR0001", keeper / "CARR0001.new");
    CHECK(has_progress(at.run, true));
    fs::rename(keeper / "CARR0001.new", keeper / "CARR0001.old");
    CHECK(has_progress(at.run, true));
    write(keeper / "CARR0001/SAVE_000", "half");
    CHECK(!has_progress(at.run, true));
    fs::remove_all(keeper / "CARR0001");
    fs::rename(keeper / "CARR0001.old", keeper / "CARR0001");

    // Another program holds one of its files: it can be whole, so no older copy gets in.
    for (const auto* name : {"META", "SAVE_000"})
    {
        show23::input_paths::handle other(CreateFileW((keeper / "CARR0001" / name).c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr));
        CHECK(has_progress(at.run, true) && put(true) == "progress" && !fs::exists(career / "SAVE_000"));
    }

    // What doesn't come back: cut off, with an unknown file, deleted by the player, only the player's name.
    write(keeper / "CARR0001/other", "x");
    CHECK(!has_progress(at.run, true));
    fs::remove(keeper / "CARR0001/other");
    write(keeper / "CARR0001/META", std::string(32, 'x'));
    CHECK(!has_progress(at.run, true));
    complete_save(keeper / "CARR0001", "the newest career");
    for (const auto* other : {".deleted.20261225192928488", ".damaged", ".unfit", ".gaveup", ".title"})
    {
        fs::rename(keeper / "CARR0001", keeper / (std::string("CARR0001") + other));
        CHECK(!has_progress(at.run, true));
        fs::rename(keeper / (std::string("CARR0001") + other), keeper / "CARR0001");
    }

    // Back on a package without the keeper: nobody brings it back, so the copy goes in. What waits stays as it is.
    const auto waiting = [&]
    {
        std::map<std::string, std::string> files;
        for (const auto& entry : fs::recursive_directory_iterator(keeper))
            if (entry.is_regular_file()) files[entry.path().lexically_relative(keeper).generic_string()] = read(entry.path());
        return files;
    };
    const auto before = waiting();
    CHECK(before.size() == 7 && put(false).empty() && read(career / "SAVE_000") == "an older career");
    CHECK(waiting() == before);
}

TEST(show26_progress_waits_for_another_launcher_in_the_same_store)
{
    place at;
    at.play("one");
    fs::create_directories(at.store);
    show23::input_paths::handle other(CreateFileW((at.store / ".lock").c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_ALWAYS, 0, nullptr));
    CHECK(LockFile(other.get(), 0, 0, 1, 0));
    std::jthread later([&] { Sleep(400); other = {}; });
    const auto started = GetTickCount64();
    CHECK(at.keep() == kept::made && GetTickCount64() - started >= 300);
}

TEST(show26_progress_ignores_records_it_cannot_trust_and_keeps_their_files)
{
    place at;
    at.play("one");
    CHECK(at.keep() == kept::made);
    const auto record = at.store / "copies" / "aaaa" / (at.all()[0].id + ".json");
    auto text = read(record);
    const auto found = text.find("dd-state.json");
    write(at.store / "copies" / "aaaa" / "outside.json", text.replace(found, 13, "../../out.txt"));
    write(at.store / "copies" / "aaaa" / "later.json", R"({"schema":2})");
    write(at.store / "files" / std::string(64, 'e'), "for the later one");
    CHECK(at.all().size() == 1);
    {
        place empty; // another run without progress, the same store
        CHECK(show26_progress::put_back(at.store, empty.run, "outside", "0.1.18") == "missing" && show26_progress::put_back(at.store, empty.run, "../x", "0.1.18") == "missing");
    }
    at.play("two");
    CHECK(at.keep() == kept::made);
    CHECK(fs::exists(at.store / "files" / std::string(64, 'e')));
    fs::remove(at.store / "copies" / "aaaa" / "outside.json");
    fs::remove(at.store / "copies" / "aaaa" / "later.json");
    at.play("three");
    CHECK(at.keep() == kept::made);
    CHECK(!fs::exists(at.store / "files" / std::string(64, 'e')));
}

TEST(show26_progress_comes_back_after_a_new_setup_also_when_the_game_was_only_started)
{
    for (const bool started : {false, true})
    {
        place at;
        at.play("old");
        write(at.run / "download0" / "only-old.bin", "old");
        write(at.run / "_sd" / "savedata" / "SETT00000000A99332C6" / "SAVE_000", "my settings");
        CHECK(at.keep() == kept::made);
        const auto old = at.all()[0].id;
        at.set_up_again();
        if (started) at.start_only();
        write(at.run / "unlock-all-cards.json", "{}"); // a setting of this install
        CHECK(!show26_progress::has_progress(at.run) && at.keep() == kept::nothing);
        CHECK(at.put("nothing") == "missing" && at.put(old, "0.1.16") == "newer");
        CHECK(!show26_progress::has_progress(at.run));
        CHECK(at.put(old).empty());
        CHECK(at.state() == "{\"state\":\"old\"}" && read(at.run / "_sd" / "slot 1" / "save.bin") == "career old");
        CHECK(read(at.run / "_sd" / "savedata" / "SETT00000000A99332C6" / "SAVE_000") == "my settings");
        CHECK(!fs::exists(at.run / "_sd" / "savedata" / "PLYA00000000A8C35ADF" / "TITLE") && fs::exists(at.run / "download0" / "only-old.bin"));
        CHECK(read(at.run / "app0" / "eboot.bin") == "game" && fs::exists(at.run / "unlock-all-cards.json") && !at.leftovers());
        CHECK(at.all().size() == 1);
    }
}

TEST(show26_progress_is_never_put_over_progress)
{
    // Each of these alone is progress, or not known to be none.
    for (const auto* name : {"dd-state.json", "dd-state.before-reset-20261224-101500.json", "_sd/savedata/RTTS00000000A1B2C3D4/SAVE_000",
        "_sd/savedata/unknown", "_sd/other.bin", "_sd_mem/memory.dat", "_sd_backup/savedata/X/SAVE_000"})
    {
        place at;
        at.play("old");
        CHECK(at.keep() == kept::made);
        const auto old = at.all()[0].id;
        at.set_up_again();
        at.start_only();
        write(at.run / name, "{\"mine\":1}");
        CHECK(show26_progress::has_progress(at.run));
        const auto before = show26_progress::player_files(at.run);
        CHECK(at.put(old) == "progress");
        CHECK(before && show26_progress::player_files(at.run) == before && !at.leftovers() && at.all().size() == 1);
    }
}

TEST(show26_progress_put_back_changes_nothing_when_a_file_is_in_use)
{
    place at;
    at.play("old");
    CHECK(at.keep() == kept::made);
    const auto old = at.all()[0].id;
    at.set_up_again();
    at.start_only();
    const auto before = show26_progress::player_files(at.run);
    {
        // Readable, but it can't be moved away.
        const show23::input_paths::handle other(CreateFileW((at.run / "_trophy" / "268435456_0.stats.txt").c_str(), GENERIC_READ, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, 0, nullptr));
        CHECK(at.put(old) == "failed");
    }
    CHECK(show26_progress::player_files(at.run) == before);
    CHECK(at.put(old).empty() && at.state() == "{\"state\":\"old\"}" && !at.leftovers());
}

namespace
{
    // Put it back, cut off after `moves` of its moves: first what the start has left goes out, then the copy goes in.
    // False when there are fewer moves.
    bool cut_put_back(const place& at, const show26_progress::copy& copy, const std::size_t moves)
    {
        const auto current = show26_progress::player_files(at.run).value();
        std::string list;
        for (const auto& item : copy.files)
        {
            write(at.work / "new" / item.path, read(at.store / "files" / item.sha256));
            list += item.path + '\n';
        }
        fs::create_directories(at.work / "old");
        write(at.work / "list", list + '*' + std::to_string(copy.files.size()) + '\n');
        const auto move = [&](const fs::path& from, const fs::path& to)
        {
            fs::create_directories(to.parent_path());
            fs::rename(from, to);
        };
        for (std::size_t i = 0; i < moves; ++i)
            if (i < current.size()) move(at.run / current[i].path, at.work / "old" / current[i].path);
            else if (i - current.size() < copy.files.size())
                move(at.work / "new" / copy.files[i - current.size()].path, at.run / copy.files[i - current.size()].path);
            else return false;
        return true;
    }

    std::map<std::string, std::string> everything(const fs::path& folder)
    {
        std::map<std::string, std::string> files;
        for (const auto& entry : fs::recursive_directory_iterator(folder))
            if (entry.is_regular_file() && entry.path().filename() != ".play26.lock") // the launcher takes that lock
                files[entry.path().lexically_relative(folder).generic_string()] = read(entry.path());
        return files;
    }

    bool somewhere(const fs::path& folder, const std::string& text)
    {
        return std::ranges::any_of(everything(folder), [&](const auto& file) { return file.second == text; });
    }
}

// Put it back was cut off at any point, and the game was started past the launcher before the next look.
TEST(show26_progress_made_after_an_interrupted_put_back_is_kept)
{
    const std::string name = "_sd/savedata/PLYA00000000A8C35ADF/SAVE_000";
    for (const std::string played : {"the career", "a new career", "the team", "a trophy"})
    {
        std::size_t cuts{};
        for (;; ++cuts)
        {
            place at;
            at.start_only();
            complete_save(at.run / "_sd/savedata/CARR0001", "the career in the copy");
            at.play("copy");
            write(at.run / name, "the name in the copy");
            CHECK(at.keep() == kept::made);
            const auto copy = at.all()[0];
            at.set_up_again();
            at.start_only();
            if (!cut_put_back(at, copy, cuts)) break;

            const auto text = played == "the team" ? std::string("{\"state\":\"played\"}") : "played last: " + played;
            if (played == "the career") complete_save(at.run / "_sd/savedata/CARR0001", text);
            if (played == "a new career") complete_save(at.run / "_sd/savedata/CARR0009", text);
            if (played == "the team") write(at.run / "dd-state.json", text);
            if (played == "a trophy") write(at.run / "_trophy/268435456_0.stats.txt", text);
            write(at.run / name, "the name after playing"); // every start writes it
            const auto before = everything(at.run);
            // A trophy alone is no progress: the next Put it back makes room for the copy, so this looks before it.
            const auto result = played == "a trophy" ? std::string(show26_progress::recover(at.store, at.run) ? "" : "failed") : at.put(copy.id);
            const auto label = played + ", cut after " + std::to_string(cuts) + ": ";
            const auto check = [&](const bool good, const char* what)
            {
                CHECK(good);
                if (!good) std::printf("    %s%s\n", label.c_str(), what);
            };
            check(somewhere(at.root / L"launcher \u00e9", text), "what was played last is gone");
            check(!fs::exists(at.work), "still under way");
            if (played == "a trophy") continue;
            check(result == "progress", ("put back says '" + result + "'").c_str());
            const auto now = everything(at.run);
            check(now == before, "the run isn't as it was played");
            for (const auto& [file, bytes] : now) if (!before.contains(file) || before.at(file) != bytes) std::printf("    differs: %s\n", file.c_str());
        }
        CHECK(cuts > 15);
    }
}

// The same without a game: everything goes back as before. A start to the title alone doesn't get in the way, and
// what it wrote isn't deleted. Without the store nothing that was put in is taken out again: it may be the only one.
TEST(show26_progress_interrupted_put_back_without_a_game_is_undone)
{
    const std::string name = "_sd/savedata/PLYA00000000A8C35ADF/SAVE_000", save = "_sd/savedata/CARR0001/SAVE_000";
    for (const std::string since : {"nothing", "title", "title twice", "store deleted", "copy damaged"})
        for (std::size_t cuts = 0;; ++cuts)
        {
            place at;
            at.start_only();
            complete_save(at.run / "_sd/savedata/CARR0001", "the career in the copy");
            at.play("copy");
            CHECK(at.keep() == kept::made);
            const auto copy = at.all()[0];
            at.set_up_again();
            at.start_only();
            const auto start = everything(at.run);
            if (!cut_put_back(at, copy, cuts)) break;
            const bool in_place = fs::exists((at.run / save).parent_path()) || fs::exists(at.run / "dd-state.json") || fs::exists(at.run / "_sd/slot 1/save.bin");
            if (since.starts_with("title")) write(at.run / name, "the name after the title");
            if (since == "title twice")
            {
                // The way back is cut off as well, right after it has moved what the start wrote, and the game starts again.
                if (!fs::exists(at.work / "old" / name)) continue;
                {
                    const show23::input_paths::handle held(CreateFileW((at.work / "old" / name).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
                    CHECK(!show26_progress::recover(at.store, at.run) && fs::exists(at.work) && !fs::exists(at.run / name));
                }
                write(at.run / name, "the name after the second title");
            }
            if (since == "store deleted") fs::remove_all(at.store);
            if (since == "copy damaged") write(at.blob(copy, save), "damaged");
            const auto before = everything(at.run);
            bool played{};
            CHECK(show26_progress::recover(at.store, at.run, &played) && !fs::exists(at.work));
            CHECK(somewhere(at.root / L"launcher \u00e9", "the career in the copy") || somewhere(at.store, "the career in the copy"));
            const bool keeps = (since == "store deleted" && in_place) || (since == "copy damaged" && fs::exists(at.run / save));
            CHECK(played == keeps);
            if (keeps) CHECK(everything(at.run) == before);
            else if (!since.starts_with("title")) CHECK(everything(at.run) == start);
            if (since == "nothing") CHECK(!at.leftovers() && at.put(copy.id).empty() && read(at.run / save) == "the career in the copy" && !at.leftovers());
            if (since == "title twice") CHECK(somewhere(at.root / L"launcher \u00e9", "the name after the second title"));
            if (since.starts_with("title"))
            {
                CHECK(somewhere(at.root / L"launcher \u00e9", "the name after the title"));
                CHECK(at.put(copy.id).empty() && read(at.run / save) == "the career in the copy");
            }
        }
}

TEST(show26_progress_puts_back_a_file_where_a_folder_is_and_the_other_way_round)
{
    place at;
    at.play("one");
    write(at.run / "_trophy" / "slot", "a file");
    write(at.run / "_trophy" / "other" / "deep" / "one.txt", "in folders");
    CHECK(at.keep() == kept::made);
    const auto one = at.all()[0].id;
    at.set_up_again();
    write(at.run / "_trophy" / "slot" / "one.txt", "in a folder");
    write(at.run / "_trophy" / "other", "a file");
    CHECK(at.put(one).empty() && read(at.run / "_trophy" / "slot") == "a file" && read(at.run / "_trophy" / "other" / "deep" / "one.txt") == "in folders");

    // Cut off before the first move, when the file is out, when the new folder is there, and when its file is in.
    at.set_up_again();
    write(at.run / "_trophy" / "other", "a file");
    for (int steps = 0; steps < 4; ++steps)
    {
        write(at.work / "new" / "_trophy" / "other" / "deep" / "one.txt", "in folders");
        fs::create_directories(at.work / "old" / "_trophy");
        write(at.work / "list", "_trophy/other/deep/one.txt\n*1\n");
        if (steps > 0) fs::rename(at.run / "_trophy" / "other", at.work / "old" / "_trophy" / "other");
        if (steps > 1) fs::create_directories(at.run / "_trophy" / "other" / "deep");
        if (steps > 2) fs::rename(at.work / "new" / "_trophy" / "other" / "deep" / "one.txt", at.run / "_trophy" / "other" / "deep" / "one.txt");
        CHECK(show26_progress::recover(at.store, at.run) && read(at.run / "_trophy" / "other") == "a file" && !at.leftovers());
    }
}

TEST(show26_progress_skips_old_copies_with_only_a_name_and_settings)
{
    place at;
    const auto fill = [&](const char* name, const std::size_t size) { write(at.run / name, std::string(size, 'x')); };
    fill("_sd/savedata.blocks", 6);
    fill("_sd/savedata.param", 1328);
    fill("_sd/savedata/PLYA0001/META", 32);
    fill("_sd/savedata/PLYA0001/SAVE_000", 19);
    fill("_sd/savedata/PLYA0001/TITLE", 6);
    fill("download0/ARENALOGOCACHE", 5056);
    fill("download0/extra.dat", 89);
    fill("download0/LG.DAT", 45);
    fill("download0/id.dat", 8);
    // The older launcher included the keeper lock and counted it as progress.
    fill("_sd/placeholder", 0);
    CHECK(at.keep() == kept::made);
    const auto id = at.all().front().id;
    const auto path = at.store / "copies/aaaa" / (id + ".json");
    auto record = read(path);
    const std::string old = "_sd/placeholder";
    record.replace(record.find(old), old.size(), "_sd/kept/keeper.lock");
    write(path, record);
    const auto page = show26_progress::for_page(at.store, at.all(), "aaaa", "0.1.18");
    CHECK(page.empty.contains(id) && page.preferred.empty());
    at.set_up_again();
    CHECK(at.put(id).empty() && !fs::exists(at.run / "_sd/kept/keeper.lock"));
}

TEST(show26_progress_prefers_known_saves_then_unknown_ones)
{
    place at;
    const auto preferred = [&] { return show26_progress::for_page(at.store, at.all(), "aaaa", "0.1.18").preferred; };
    for (const auto* kind : {"CARR", "FRAN", "PLYF", "ROST", "CPLY", "CTEAM", "LOGO", "STAD", "SLID", "FUTURE"})
    {
        at.set_up_again();
        complete_save(at.run / "_sd/savedata" / (std::string(kind) + "0123456789ABCDEF"), kind);
        CHECK(at.keep(ending::closed, std::to_string(at.now)) == kept::made);
        if (std::string_view(kind) != "FUTURE")
        {
            const auto only = at.all().front();
            CHECK(show26_progress::for_page(at.store, {only}, "aaaa", "0.1.18").preferred == only.id);
        }
    }
    const auto known = at.all()[1].id;
    CHECK(preferred() == known && show26_progress::has_progress(at.run));
    CHECK(at.put(known) == "progress");
    for (const auto* name : {"CARR0123456789ABCDE", "CTEAM0123456789ABCDEF0"})
    {
        at.set_up_again();
        complete_save(at.run / "_sd/savedata" / name, name);
        CHECK(at.keep(ending::closed, std::to_string(at.now)) == kept::made && preferred() == known);
    }
    at.set_up_again();
    write(at.run / "dd-state.json", R"({"state":1})");
    CHECK(at.keep() == kept::made);
    const auto team = at.all().front();
    CHECK(preferred() == team.id);
    write(at.run / "dd-state.json", R"({"state":2})");
    CHECK(at.keep(ending::crashed) == kept::made && preferred() == team.id);
    write(at.blob(team, "dd-state.json"), R"({"state":3})");
    CHECK(preferred() == known);
    const auto newest = at.all().front();
    CHECK(show26_progress::for_page(at.store, {newest, team}, "aaaa", "0.1.18").preferred == newest.id);
    show23::input_paths::handle held(CreateFileW(at.blob(newest, "dd-state.json").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr));
    CHECK(preferred() == known);
    const auto all = at.all();
    const std::vector<show26_progress::copy> last{newest, all[2]};
    CHECK(show26_progress::for_page(at.store, last, "aaaa", "0.1.18").preferred == all[2].id);
    CHECK(show26_progress::for_page(at.store, {newest}, "aaaa", "0.1.18").preferred == newest.id);
}

TEST(show26_progress_empty_copies_do_not_use_a_slot_on_either_line)
{
    place at;
    for (const auto* line : {"aaaa", "bbbb"})
    {
        for (int i = 0; i < 11; ++i)
        {
            at.set_up_again();
            write(at.run / "_sd/savedata/SETT0001/SAVE_000", "settings");
            write(at.run / "dd-state.json", std::string(R"({"state":)") + std::to_string(i) + "}");
            CHECK(at.keep(ending::closed, line) == kept::made);
            write(at.run / "dd-state.json", std::string(R"({"version":)") + std::to_string(i + 100) + "}");
            CHECK(at.keep(ending::closed, line) == kept::made);
        }
    }
    const auto all = at.all();
    const auto page = show26_progress::for_page(at.store, all, "aaaa", "0.1.18");
    CHECK(page.empty.size() == 2);
    for (const auto* line : {"aaaa", "bbbb"})
        CHECK(std::ranges::count_if(all, [&](const auto& value) { return value.line == line && !page.empty.contains(value.id); }) == 10);
    CHECK(page.preferred == all[1].id);
}

TEST(show26_progress_welcome_items_and_trophy_counters_are_not_enough)
{
    place at;
    at.start_only();
    const auto check = [&](const bool empty)
    {
        CHECK(at.keep() == kept::made);
        const auto newest = at.all().front();
        const auto page = show26_progress::for_page(at.store, {newest}, "aaaa", "0.1.18");
        CHECK(page.empty.contains(newest.id) == empty);
        CHECK(page.preferred.empty() == empty);
    };
    write(at.run / "dd-state.json", R"({"version":1,"owned_items":{"541001":1,"541004":1}})");
    check(true);
    CHECK(show26_progress::has_progress(at.run));
    write(at.run / "_trophy/1_2.txt", "earned");
    check(false);
    fs::remove(at.run / "_trophy/1_2.txt");
    write(at.run / "dd-state.json", R"({"team":{}})");
    check(false);
    write(at.run / "dd-state.json", R"({"owned_items":{"541005":1}})");
    check(false);
    write(at.run / "dd-state.json", R"({"owned_items":[]})");
    check(false);
    write(at.run / "dd-state.json", R"({"owned_items":{}})");
    check(true);
}

TEST(show26_progress_set_aside_team_survives_welcome_only_copies)
{
    place at;
    const auto team = at.run / "dd-state.json";
    const auto aside = at.run / "dd-state.before-reset-20261225.json";
    write(team, R"({"team":1})");
    CHECK(at.keep() == kept::made);
    fs::rename(team, aside);
    CHECK(at.keep() == kept::made);
    const auto reset = at.all().front();
    fs::remove(aside);
    for (int i = 0; i < 2; ++i)
    {
        write(team, i ? R"({"version":1})" : R"({"welcome_claimed":true})");
        CHECK(at.keep() == kept::made);
    }
    const auto page = show26_progress::for_page(at.store, at.all(), "aaaa", "0.1.18");
    CHECK(!page.empty.contains(reset.id));
    CHECK(std::ranges::count(at.all(), reset.id, &show26_progress::copy::id) == 1);
    CHECK(show26_progress::for_page(at.store, {reset}, "aaaa", "0.1.18").preferred == reset.id);
    at.set_up_again();
    CHECK(at.put(reset.id).empty() && read(aside) == R"({"team":1})");
}

TEST(show26_progress_damaged_team_cannot_be_mistaken_for_welcome_state)
{
    place at;
    const auto team = at.run / "dd-state.json";
    write(team, R"({"team":1234})");
    CHECK(at.keep() == kept::made);
    const auto original = at.all().front();
    const auto blob = at.blob(original, "dd-state.json");
    write(blob, R"({"version":1})");
    const auto page = show26_progress::for_page(at.store, at.all(), "aaaa", "0.1.18");
    CHECK(!page.empty.contains(original.id) && page.preferred.empty());
    write(team, R"({"welcome_claimed":true})");
    CHECK(at.keep() == kept::made);
    write(blob, R"({"team":1234})");
    at.set_up_again();
    CHECK(at.put(original.id).empty() && at.state() == R"({"team":1234})");
}

TEST(show26_progress_thinning_does_not_trust_the_page_check)
{
    place at;
    const auto team = at.run / "dd-state.json";
    write(team, R"({"team":1234})");
    CHECK(at.keep() == kept::made);
    const auto original = at.all().front();
    const auto blob = at.blob(original, "dd-state.json");
    const auto written = fs::last_write_time(blob);
    CHECK(show26_progress::for_page(at.store, at.all(), "aaaa", "0.1.18").preferred == original.id);
    write(blob, R"({"version":1})"); // the same size and time, other bytes
    fs::last_write_time(blob, written);
    write(team, R"({"welcome_claimed":true})");
    CHECK(at.keep() == kept::made);
    write(blob, R"({"team":1234})");
    at.set_up_again();
    CHECK(at.put(original.id).empty() && at.state() == R"({"team":1234})");
}

TEST(show26_progress_blob_changes_invalidate_the_page_check)
{
    place at;
    write(at.run / "dd-state.json", R"({"team":1234})");
    CHECK(at.keep() == kept::made);
    const auto value = at.all().front();
    const auto blob = at.blob(value, "dd-state.json");
    const auto initial = fs::last_write_time(blob);
    const auto offered = [&] { return show26_progress::for_page(at.store, at.all(), "aaaa", "0.1.18").preferred; };
    CHECK(offered() == value.id);
    write(blob, R"({"team":4321})");
    fs::last_write_time(blob, initial);
    CHECK(offered() == value.id);
    at.set_up_again();
    CHECK(at.put(value.id) == "damaged");
    fs::last_write_time(blob, initial + std::chrono::seconds(10));
    CHECK(offered().empty());
    write(blob, R"({"team":1234})");
    fs::last_write_time(blob, initial + std::chrono::seconds(20));
    CHECK(offered() == value.id);
    write(blob, "short");
    fs::last_write_time(blob, initial + std::chrono::seconds(20));
    CHECK(offered().empty());
}
