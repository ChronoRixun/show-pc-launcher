#include "std_include.hpp"
#include "test.hpp"
#include "games/show26_progress.hpp"
#include "show23/input_paths.hpp"

#include <versions/records.hpp>

#include <fstream>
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
        show26_progress::answer ask(const std::string& id, const std::string& replace = {}, const std::string& version = "0.1.18")
        {
            return show26_progress::put_back(store, run, "aaaa", id, version, replace, ++now);
        }
        // With the player's yes.
        std::string put(const std::string& id, const std::string& version = "0.1.18")
        {
            const auto first = ask(id, {}, version);
            return first.code == "ask" ? ask(id, first.token, version).code : first.code;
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
    CHECK(at.put(newest.id) == "damaged");
    CHECK(at.state() == "{\"state\":\"after\"}");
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

TEST(show26_progress_comes_back_after_a_new_setup_and_replaced_progress_is_kept)
{
    place at;
    at.play("old");
    write(at.run / "download0" / "only-old.bin", "old");
    CHECK(at.keep() == kept::made);
    const auto old = at.all()[0].id;
    fs::remove_all(at.run); // the launcher's folder was deleted, then set up again
    fs::create_directories(at.run);
    write(at.run / "preview26.json", "{}");
    write(at.run / "app0" / "eboot.bin", "game");
    CHECK(!show26_progress::has_progress(at.run));
    CHECK(at.put("nothing") == "missing");
    CHECK(at.put(old, "0.1.16") == "newer");
    CHECK(!show26_progress::has_progress(at.run));
    CHECK(at.put(old).empty());
    CHECK(at.state() == "{\"state\":\"old\"}" && read(at.run / "_sd" / "slot 1" / "save.bin") == "career old");
    CHECK(read(at.run / "app0" / "eboot.bin") == "game" && !fs::exists(at.work));
    CHECK(at.all().size() == 1);

    at.play("new");
    write(at.run / "_sd" / "slot 2" / "save.bin", "only new");
    fs::remove(at.run / "download0" / "only-old.bin");
    CHECK(at.put(old).empty());
    CHECK(at.state() == "{\"state\":\"old\"}" && fs::exists(at.run / "download0" / "only-old.bin"));
    CHECK(!fs::exists(at.run / "_sd" / "slot 2" / "save.bin"));
    const auto all = at.all();
    CHECK(all.size() == 2 && all[0].end == ending::replaced);
    CHECK(at.put(all[0].id).empty());
    CHECK(at.state() == "{\"state\":\"new\"}" && read(at.run / "_sd" / "slot 2" / "save.bin") == "only new");
    CHECK(!fs::exists(at.run / "download0" / "only-old.bin"));
}

TEST(show26_progress_put_back_that_was_cut_off_is_undone)
{
    // Every point between two moves: what was taken out so far lies in old, what was put in is gone from new.
    const std::vector<std::string> before{"a.bin", "both.bin"}, after{"both.bin", "z.bin"};
    for (std::size_t steps = 0; steps <= before.size() + after.size(); ++steps)
    {
        for (const bool interrupted_again : {false, true})
        {
            place at;
            for (const auto& name : before) write(at.run / "_sd" / name, "before");
            for (const auto& name : after) write(at.work / "new" / "_sd" / name, "after");
            fs::create_directories(at.work / "old" / "_sd");
            write(at.work / "list", "_sd/both.bin\n_sd/z.bin\n*2\n");
            for (std::size_t i = 0; i < steps; ++i)
            {
                if (i < before.size()) fs::rename(at.run / "_sd" / before[i], at.work / "old" / "_sd" / before[i]);
                else fs::rename(at.work / "new" / "_sd" / after[i - before.size()], at.run / "_sd" / after[i - before.size()]);
            }
            if (interrupted_again && steps)
            {
                // Something holds one of the files, so the first attempt can't finish either.
                const auto held = steps > before.size() ? at.run / "_sd" / after[steps - before.size() - 1] : at.work / "old" / "_sd" / before[steps - 1];
                const show23::input_paths::handle other(CreateFileW(held.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
                CHECK(!show26_progress::recover(at.run));
            }
            CHECK(show26_progress::recover(at.run));
            CHECK(read(at.run / "_sd" / "a.bin") == "before" && read(at.run / "_sd" / "both.bin") == "before");
            CHECK(!fs::exists(at.run / "_sd" / "z.bin") && !fs::exists(at.work));
        }
    }
    {
        place at; // a list that can't be read, is cut short or is gone: nothing may be called undone, and nothing is lost
        write(at.run / "_sd" / "z.bin", "after"); // already put in, and new there
        write(at.work / "new" / "_sd" / "a.bin", "after");
        fs::create_directories(at.work / "old");
        CHECK(!show26_progress::recover(at.run)); // into an empty run: "old" has nothing
        write(at.work / "old" / "_sd" / "a.bin", "before");
        const auto untouched = [&]
        {
            return read(at.run / "_sd" / "z.bin") == "after" && read(at.work / "old" / "_sd" / "a.bin") == "before" && !fs::exists(at.run / "_sd" / "a.bin");
        };
        CHECK(!show26_progress::recover(at.run) && untouched() && at.keep() == kept::busy);
        write(at.work / "list", "_sd/a.bin\n");
        CHECK(!show26_progress::recover(at.run) && untouched());
        write(at.work / "list", "_sd/a.bin\n_sd/z.bin\n*2\n");
        {
            const show23::input_paths::handle other(CreateFileW((at.work / "list").c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_DELETE,
                nullptr, OPEN_EXISTING, 0, nullptr));
            CHECK(!show26_progress::recover(at.run) && untouched() && fs::exists(at.work / "list"));
        }
        CHECK(show26_progress::recover(at.run) && read(at.run / "_sd" / "a.bin") == "before" && !fs::exists(at.run / "_sd" / "z.bin"));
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
    CHECK(show26_progress::recover(at.run) && at.state() == "{\"state\":\"two\"}");
    CHECK(at.put(one).empty() && at.state() == "{\"state\":\"one\"}" && fs::exists(mine / "dd-state.json"));
    fs::remove_all(mine);
    CHECK(!at.leftovers());
}

TEST(show26_progress_puts_back_a_file_where_a_folder_is_and_the_other_way_round)
{
    place at;
    at.play("one");
    write(at.run / "_sd" / "slot", "a file");
    write(at.run / "_sd" / "other" / "deep" / "save.bin", "in folders");
    CHECK(at.keep() == kept::made);
    const auto one = at.all()[0].id;
    fs::remove_all(at.run / "_sd");
    write(at.run / "_sd" / "slot" / "save.bin", "in a folder");
    write(at.run / "_sd" / "other", "a file");
    CHECK(at.put(one).empty() && read(at.run / "_sd" / "slot") == "a file" && read(at.run / "_sd" / "other" / "deep" / "save.bin") == "in folders");
    CHECK(at.put(at.all()[0].id).empty() && read(at.run / "_sd" / "slot" / "save.bin") == "in a folder" && read(at.run / "_sd" / "other") == "a file");

    // Cut off when the file is out and only the new folder is there.
    write(at.work / "new" / "_sd" / "other" / "deep" / "save.bin", "in folders");
    fs::create_directories(at.work / "old" / "_sd");
    write(at.work / "list", "_sd/other/deep/save.bin\n*1\n");
    fs::rename(at.run / "_sd" / "other", at.work / "old" / "_sd" / "other");
    fs::create_directories(at.run / "_sd" / "other" / "deep");
    CHECK(show26_progress::recover(at.run) && read(at.run / "_sd" / "other") == "a file" && !at.leftovers());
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
    CHECK(at.all().size() == 10 && at.all().back().id == all.back().id && show26_progress::intact(at.store, all.back()));
    CHECK(at.keep() == kept::made && at.all().size() == 10);
}

TEST(show26_progress_the_copy_of_what_is_replaced_is_never_the_one_that_goes)
{
    place at;
    at.play("first");
    CHECK(at.keep() == kept::made);
    const auto first = at.all()[0].id;
    for (int i = 0; i < 6; ++i)
    {
        at.now = 1'000'000 - i; // the PC's clock was set back
        at.play("mine " + std::to_string(i));
        CHECK(at.put(first).empty() && at.state() == "{\"state\":\"first\"}");
        const auto newest = at.all()[0];
        CHECK(newest.end == ending::replaced && show26_progress::intact(at.store, newest));
        CHECK(at.put(newest.id).empty() && at.state() == "{\"state\":\"mine " + std::to_string(i) + "\"}");
    }
    CHECK(std::ranges::count(at.all(), ending::replaced, &show26_progress::copy::end) == 3);
}

TEST(show26_progress_never_replaces_progress_without_being_told_to)
{
    place at;
    at.play("old");
    CHECK(at.keep() == kept::made);
    const auto old = at.all()[0].id;
    at.play("new");
    const auto question = at.ask(old);
    CHECK(question.code == "ask" && at.state() == "{\"state\":\"new\"}" && at.all().size() == 1);
    CHECK(at.ask(old, "yes").code == "ask");
    at.play("newer"); // since the question, by another launcher
    CHECK(at.ask(old, question.token).code == "ask" && at.state() == "{\"state\":\"newer\"}" && at.all().size() == 1);
    for (const auto* name : {"dd-state.json", "_sd", "download0"}) fs::remove_all(at.run / name);
    write(at.run / "unlock-all-cards.json", "{}"); // a setting
    CHECK(at.ask(old).code.empty() && at.state() == "{\"state\":\"old\"}");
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

TEST(show26_progress_put_back_changes_nothing_when_a_file_is_in_use)
{
    place at;
    at.play("old");
    CHECK(at.keep() == kept::made);
    const auto old = at.all()[0].id;
    at.play("new");
    {
        // Readable, so the copy of the current progress works, but it can't be moved away.
        const show23::input_paths::handle other(CreateFileW((at.run / "dd-state.json").c_str(), GENERIC_READ, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, 0, nullptr));
        CHECK(at.put(old) == "failed");
        CHECK(at.state() == "{\"state\":\"new\"}" && read(at.run / "_sd" / "slot 1" / "save.bin") == "career new");
    }
    CHECK(at.put(old).empty() && at.state() == "{\"state\":\"old\"}");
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
    CHECK(at.put("outside") == "missing" && at.put("../x") == "missing");
    at.play("two");
    CHECK(at.keep() == kept::made);
    CHECK(fs::exists(at.store / "files" / std::string(64, 'e')));
    fs::remove(at.store / "copies" / "aaaa" / "outside.json");
    fs::remove(at.store / "copies" / "aaaa" / "later.json");
    at.play("three");
    CHECK(at.keep() == kept::made);
    CHECK(!fs::exists(at.store / "files" / std::string(64, 'e')));
}
