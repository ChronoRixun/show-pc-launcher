#include "std_include.hpp"
#include "test.hpp"
#include "held_file.hpp"

#include <fstream>

#include "games/show26_cache.hpp"
#include "games/show26.hpp"
#include "games/show26_install.hpp"
#include "games/show26_card_progress.hpp"
#include "show23/input_paths.hpp"
#include "updater/show26_packages.hpp"
#include "tools/archive.hpp"
#include <utils/string.hpp>
#include <versions/records.hpp>

namespace
{
    constexpr std::string_view file_warning =
        "Warning: some game files are missing or have the wrong size: test/synthetic one.bin (missing), "
        "test/synthetic two.bin (wrong size). Parts of the game may look wrong, or it may close. "
        "To fix this, copy your complete PS5 app0 folder back to E:\\Fixture caf\xc3\xa9 files\\app0.";

    struct preview_fixture
    {
        const std::filesystem::path root = std::filesystem::temp_directory_path() / ("show26-package-" + versions::request_id());
        std::string sums;

        preview_fixture()
        {
            std::filesystem::create_directories(root / "python");
            std::filesystem::create_directories(root / "tools");
            put("show26-package.json", R"({"format":1,"version":"0.1.0-preview.1","python":"python/python.exe","prepare":"tools/prepare26.py","play":"tools/play26.py","sums":"SHA256SUMS.txt"})");
            for (const std::string_view file : {"python/python.exe", "tools/prepare26.py", "tools/play26.py"})
            {
                put(file, file);
                sums += versions::sha256(file) + "  " + std::string(file) + "\r\n";
            }
            seal();
        }

        ~preview_fixture()
        {
            std::error_code error;
            std::filesystem::remove_all(root, error);
        }

        void put(std::string_view file, std::string_view bytes)
        {
            std::ofstream stream(root / file, std::ios::binary);
            stream << bytes;
        }

        void seal() { put("SHA256SUMS.txt", sums); }
    };

    struct play_log_fixture
    {
        using path = std::filesystem::path;
        static constexpr auto stamp =
            R"({"inputs":{"title":"PPSA30630","version":"01.018.000","pipeline_sha256":"0000000000000000000000000000000000000000000000000000000000000000"}})";
        const path root = std::filesystem::temp_directory_path() /
            (L"show26 caf\u00e9 logs " + utils::string::convert(versions::request_id()));
        const path run = root / "run";
        const path local = run / "_PipelineCache/PPSA30630_01.018.000.kpm";
        const path wrapper = root / "request.log";
        const std::string mode;
        const path session;
        const path log;
        FILETIME started{};

        explicit play_log_fixture(std::string mode, std::string_view inputs = stamp) : mode(std::move(mode)),
            session(run / "logs" / ("20261219-123456-" + this->mode + "-abcde_12")), log(session / "a-game.log")
        {
            put(run / "preview26.json", std::string(inputs) + '\n');
            put(local, "synthetic unreadable manifest");
            GetSystemTimeAsFileTime(&started);
            put(log, game_text());
            put(wrapper, wrapper_text());
        }

        ~play_log_fixture()
        {
            std::error_code ignored;
            std::filesystem::remove_all(root, ignored);
        }

        static void put(const path& file, std::string_view bytes)
        {
            std::filesystem::create_directories(file.parent_path());
            std::ofstream(file, std::ios::binary) << bytes;
        }

        std::string wrapper_text() const
        {
            const auto folder = utils::string::path_to_utf8(session);
            return "Run logs " + folder + "\r\nGame PID 123. Log " +
                utils::string::path_to_utf8(log) + "\r\n" + std::string(9000, ' ') +
                "\r\nPlay failed: side a exited with code 7. See " + folder + "\r\n";
        }

        std::string game_text() const
        {
            auto asset = utils::string::path_to_utf8(run / "assets/pipelines/PPSA30630_01.018.000.kpm");
            std::replace(asset.begin(), asset.end(), '\\', '/');
            return "Pipeline manifest: 2 modules, 1 pipelines in " + asset + " (loaded in 0.3 ms)\n"
                "Pipeline manifest: ignoring _PipelineCache\\PPSA30630_01.018.000.kpm (another format)\n"
                "[kyty-startup] manifest_release monotonic_ns=123 result=partial elapsed_s=0.45 jobs_finished=3 jobs_total=3\n"
                "[kyty-startup] unresolved modules=0 graphics_dependencies=0 unsupported=0 unreadable=1\n"
                "Pipeline manifest: startup modules 1 built, 1 cached, 0 failed; graphics pipelines 1 built, "
                "0 known, 0 failed; compute pipelines 0 built, 0 cached, 0 failed\n"
                "[kyty-startup] preparation_failed reason=partial jobs_finished=3 jobs_total=3\n"
                "Error: Shader preparation incomplete. Verify the game files and retry.\n";
        }

        show26::play_diagnostic diagnose(FILETIME since) const
        {
            FILETIME finished{};
            GetSystemTimeAsFileTime(&finished);
            const auto file = show23::input_paths::inspect(wrapper, false, true);
            CHECK(file.error == show23::input_paths::path_error::none && !file.pins.empty());
            if (file.pins.empty()) return show26::play_diagnostic::none;
            return show26::diagnose_managed_play(run, utils::string::convert(mode), file.pins.back().get(),
                since, finished);
        }

        show26::play_diagnostic diagnose() const { return diagnose(started); }

        std::optional<show26::card_use_notice> card_notice() const
        {
            const auto file = show23::input_paths::inspect(wrapper, false, true);
            CHECK(!file.pins.empty());
            if (file.pins.empty()) return std::nullopt;
            return show26::read_play_card_notice(run, utils::string::convert(mode), file.pins.back().get());
        }
    };

    constexpr std::string_view notice_prefix = "2026-12-22T20:15:03.430 The imported cards could not be used: ";
    constexpr auto server_listening = "[20:15:04Z] PPSA30630 listening on local ports\n";
}

TEST(show26_card_use_notice_reads_each_server_reason_while_play_starts)
{
    const play_log_fixture fixture("online");
    const auto server = fixture.session / "server.log";
    fixture.put(fixture.wrapper, "Run logs " + utils::string::path_to_utf8(fixture.session) + "\r\nGame PID ");
    const std::pair<std::string_view, std::string_view> reasons[]{
        {"Éva M. Sample and Álvaro C. Example have the same local number", "duplicate"},
        {"the list could not be read", "unreadable"},
        {"the list is damaged or cut off", "damaged"},
        {"the list does not fit the cards in the save", "saveMismatch"},
        {"the list has data that the server does not understand", "unsupported"}
    };
    for (const auto& [reason, code] : reasons)
    {
        fixture.put(server, "Roster loaded\r\n" + std::string(notice_prefix) + std::string(reason) +
            "\r\nUnrelated details\r\n" + server_listening);
        const auto notice = fixture.card_notice();
        CHECK(notice && notice->reason == code);
        if (notice && code == "duplicate")
        {
            CHECK(notice->first == "Éva M. Sample");
            CHECK(notice->second == "Álvaro C. Example");
        }
    }
}

TEST(show26_card_use_notice_ignores_partial_lines_and_bounds_unknown_text)
{
    const play_log_fixture fixture("online");
    const auto server = fixture.session / "server.log";
    const auto unknown = "[20:15:03Z] The imported cards could not be used: é" + std::string(250, 'x');
    fixture.put(server, unknown);
    CHECK(!fixture.card_notice());
    fixture.put(server, unknown + '\n' + std::string(5 * 1024 * 1024, 'x'));
    const auto notice = fixture.card_notice();
    CHECK(notice && notice->reason == "unknown" && notice->first == "é" + std::string(199, 'x'));
    fixture.put(server, std::string(1024 * 1024 - 3, 'x') + '\n' + unknown + '\n');
    CHECK(!fixture.card_notice());
}

TEST(show26_card_use_notice_reads_only_a_plain_log_from_this_online_run)
{
    const play_log_fixture fixture("online");
    const auto server = fixture.session / "server.log";
    const auto other = fixture.run / "logs" / "20261222-201503-online-abcdefgh" / "server.log";
    fixture.put(other, std::string(notice_prefix) + "the list could not be read\n");
    CHECK(!fixture.card_notice());

    std::filesystem::create_hard_link(other, server);
    CHECK(!fixture.card_notice());
    std::filesystem::remove(server);

    fixture.put(server, "20:15:03 request body: {\"" + std::string(notice_prefix) +
        "the list could not be read\"}\n");
    CHECK(!fixture.card_notice());
    fixture.put(server, std::string(notice_prefix) + "the list could not be read\n");
    // A writer with the usual shared-read access may still have the log open.
    const show23::input_paths::handle writer(CreateFileW(server.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    CHECK(static_cast<bool>(writer));
    const auto notice = fixture.card_notice();
    CHECK(notice && notice->reason == "unreadable");
    fixture.put(fixture.wrapper, utils::string::path_to_utf8(other));
    CHECK(!fixture.card_notice());
}

TEST(show26_card_use_notice_requires_positive_server_start_evidence_to_clear)
{
    const play_log_fixture online("online"), offline("offline");
    const auto server = online.session / "server.log";
    online.put(server, "Roster loaded\n");
    CHECK(!online.card_notice());
    online.put(server, server_listening);
    const auto clear = online.card_notice();
    CHECK(clear && clear->reason.empty());
    offline.put(offline.session / "server.log", std::string(notice_prefix) + "the list could not be read\n");
    CHECK(!offline.card_notice());
}

TEST(show26_managed_play_matches_only_the_local_primary_pipeline_manifest)
{
    for (const auto mode : {"online", "offline"})
    {
        play_log_fixture fixture(mode);
        CHECK(fixture.diagnose() == show26::play_diagnostic::local_pipeline_manifest_unreadable);
        CHECK(versions::read_record(fixture.local) == "synthetic unreadable manifest");
        CHECK(versions::read_record(fixture.log) == fixture.game_text());
        CHECK(versions::read_record(fixture.wrapper, 256 * 1024) == fixture.wrapper_text());
    }
}

TEST(show26_managed_play_refuses_ambiguous_wrapper_evidence)
{
    play_log_fixture fixture("offline");
    const auto wrapper = fixture.wrapper_text();
    const auto game = wrapper.find("Game PID");
    const auto failure = wrapper.find("Play failed:");
    const auto changed = [&](std::string_view from, std::string_view to)
    {
        auto result = wrapper;
        result.replace(result.find(from), from.size(), to);
        return result;
    };
    for (const auto& invalid : {
        wrapper.substr(game), wrapper.substr(0, failure), wrapper.substr(0, wrapper.size() - 1),
        wrapper.substr(0, game) + wrapper, wrapper.substr(0, failure) + wrapper.substr(game),
        wrapper + wrapper.substr(failure),
        changed("a-game.log", "b-game.log"), changed("a-game.log", "../a-game.log"),
        changed("-offline-", "-online-"), changed("-offline-", "-offline-../"),
        changed("code 7", "code 0"), changed("side a", "side b"),
        changed("side a exited with code 7", "local server exited"),
        changed("side a exited with code 7", "Some game files are missing or damaged"),
        std::string(file_warning) + '\n' + wrapper,
        "Warning: some game files are missing or have the wrong size: synthetic\n" + wrapper,
        "The game files could not be checked: synthetic\n" + wrapper,
        std::string(256 * 1024, ' ') + "\n" + wrapper})
    {
        fixture.put(fixture.wrapper, invalid);
        CHECK(fixture.diagnose() == show26::play_diagnostic::none);
    }
}

TEST(show26_managed_play_ignores_its_launcher_footer)
{
    play_log_fixture fixture("offline");
    fixture.put(fixture.wrapper, fixture.wrapper_text() + "[launcher] Play: failed (exit code 1)\n");
    CHECK(fixture.diagnose() == show26::play_diagnostic::local_pipeline_manifest_unreadable);
}

TEST(show26_task_footer_status_and_diagnostic_parsing)
{
    CHECK(show26::task_log_footer("Prepare", 0, false, false) == "[launcher] Prepare: finished\n");
    CHECK(show26::task_log_footer("Play", 1, true, false) == "[launcher] Play: cancelled by the player\n");
    CHECK(show26::task_log_footer("Play", 1, true, true) == "[launcher] Play: stopped: the launcher closed\n");
    CHECK(show26::task_log_footer("Verify Files", 9, false, false) == "[launcher] Verify Files: failed (exit code 9)\n");
    const auto prepare = show26::read_wrapper_diagnostic(
        "accepted: fixture acceptance\r\nfixture: expected SHA-256 sample\nPrepare failed: fixture failure\n"
        "[launcher] Prepare: failed (exit code 9)\n", true, true);
    CHECK(prepare.message == "Prepare failed: fixture failure");
    CHECK(prepare.prepare_details == "fixture: expected SHA-256 sample");
    CHECK(prepare.metadata_acceptances.size() == 1);
    const auto play = show26::read_wrapper_diagnostic(
        "Play failed: fixture failure\n[launcher] Play: failed (exit code 9)\n", false, false);
    CHECK(play.message == "Play failed: fixture failure");
}

TEST(show26_managed_play_refuses_other_shader_failures_or_incomplete_evidence)
{
    play_log_fixture fixture("online");
    const auto game = fixture.game_text();
    const auto changed = [&](std::string_view from, std::string_view to)
    {
        auto result = game;
        result.replace(result.find(from), from.size(), to);
        return result;
    };
    // The forms seen with a list of zeros, and with one that is cut off: that one has no "ignoring" line, and the
    // number of unreadable shaders can be higher. Newer packages end the sentence differently.
    const auto without_ignoring = changed("Pipeline manifest: ignoring _PipelineCache\\PPSA30630_01.018.000.kpm (another format)\n", "");
    for (const auto& damaged : {game, without_ignoring, changed("unreadable=1", "unreadable=212"),
        changed("loaded in 0.3 ms)", "loaded in 0.3 ms), 12 records left out"),
        changed("Verify the game files and retry.", "In the launcher, choose Set up again for this game, then start it again."),
        changed("Error: Shader", "[kyty-startup] preparing pipelines failed: Shader"),
        game + "Pipeline manifest: left out 1 pipelines of synthetic.kpm\n",
        game + "Error: Shader preparation incomplete. Verify the game files and retry.\n"})
    {
        fixture.put(fixture.log, damaged);
        CHECK(fixture.diagnose() == show26::play_diagnostic::local_pipeline_manifest_unreadable);
    }
    for (const auto& other : {changed("unreadable=1", "unreadable=0"), changed("modules=0", "modules=1"),
        changed("graphics_dependencies=0", "graphics_dependencies=1"), changed("unsupported=0", "unsupported=1"),
        changed("reason=partial", "reason=timeout"), changed("1 cached, 0 failed", "1 cached, 1 failed"),
        changed("1 built, 0 known, 0 failed", "1 built, 0 known, 10 failed"),
        changed("Shader preparation incomplete.", "Another error occurred."),
        changed("[kyty-startup] unresolved", "[kyty-startup] resolved"),
        "Pipeline manifest: ignoring packaged wrong-version.kpm (expected exact title and APP_VER)\n" + game})
    {
        fixture.put(fixture.log, other);
        CHECK(fixture.diagnose() == show26::play_diagnostic::none);
    }
    fixture.put(fixture.log, game);
    std::filesystem::remove(fixture.local); // without a cache of its own there is nothing to rebuild
    CHECK(fixture.diagnose() == show26::play_diagnostic::none);
}

namespace
{
    struct cache_fixture
    {
        std::filesystem::path root = std::filesystem::temp_directory_path() / (L"show26 caf\u00e9 cache " + utils::string::convert(versions::request_id()));
        std::filesystem::path run = root / "run", cache = run / "_PipelineCache", aside = show26_cache::aside_folder(run);

        cache_fixture() { std::filesystem::create_directories(run); put(run / "dd-state.json", "progress"); }
        ~cache_fixture() { std::error_code ignored; std::filesystem::remove_all(root, ignored); }

        static void put(const std::filesystem::path& file, std::string_view bytes)
        {
            std::filesystem::create_directories(file.parent_path());
            std::ofstream(file, std::ios::binary) << bytes;
        }
        std::size_t entries() const
        {
            return static_cast<std::size_t>(std::distance(std::filesystem::directory_iterator(root), std::filesystem::directory_iterator{}));
        }
    };
}

TEST(show26_graphics_cache_moves_aside_and_only_the_last_one_is_kept)
{
    cache_fixture at;
    CHECK(show26_cache::set_aside(at.run) == "none" && at.entries() == 1);
    for (const auto* text : {"first", "second", "third"})
    {
        at.put(at.cache / "PPSA30630_01.018.000.kpm", text);
        at.put(at.cache / "sub" / "PPSA30630.bin", text);
        CHECK(show26_cache::set_aside(at.run).empty());
        CHECK(!std::filesystem::exists(at.cache) && at.entries() == 2);
        CHECK(versions::read_record(at.aside / "PPSA30630_01.018.000.kpm") == text && versions::read_record(at.aside / "sub" / "PPSA30630.bin") == text);
        CHECK(versions::read_record(at.run / "dd-state.json") == "progress");
    }
    CHECK(show26_cache::set_aside(at.run) == "none" && versions::read_record(at.aside / "PPSA30630_01.018.000.kpm") == "third");
    // Cut off between the two moves: the next one tidies up.
    auto last = at.aside;
    last += "-last";
    at.put(last / "PPSA30630_01.018.000.kpm", "second");
    at.put(at.cache / "PPSA30630_01.018.000.kpm", "fourth");
    CHECK(show26_cache::set_aside(at.run).empty() && at.entries() == 2 && versions::read_record(at.aside / "PPSA30630_01.018.000.kpm") == "fourth");
}

TEST(show26_graphics_cache_stays_where_it_is_while_it_is_in_use)
{
    cache_fixture at;
    at.put(at.cache / "PPSA30630_01.018.000.kpm", "old");
    CHECK(show26_cache::set_aside(at.run).empty());
    at.put(at.cache / "PPSA30630_01.018.000.kpm", "new");
    const auto unchanged = [&]
    {
        return versions::read_record(at.cache / "PPSA30630_01.018.000.kpm") == "new" &&
            versions::read_record(at.aside / "PPSA30630_01.018.000.kpm") == "old" && at.entries() == 2;
    };
    {
        const show23::input_paths::handle game(CreateFileW((at.run / ".play26.lock").c_str(), GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, 0, nullptr));
        CHECK(LockFile(game.get(), 0, 0, 1, 0));
        CHECK(show26_cache::set_aside(at.run) == "playing" && unchanged());
    }
    {
        // A program without the lock has one of the files open.
        const show23::input_paths::handle scanner(CreateFileW((at.cache / "PPSA30630_01.018.000.kpm").c_str(), GENERIC_READ,
            FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
        CHECK(show26_cache::set_aside(at.run) == "failed" && unchanged());
    }
    CHECK(show26_cache::set_aside(at.root / "missing") == "failed");
    CHECK(show26_cache::set_aside(at.run).empty() && at.entries() == 2);
}

TEST(show26_play_reads_the_game_pid_only_from_a_complete_launch_line)
{
    show26::play_file_check files;
    files.append("Server PID 15. Log server.log\r\nGame PID -12. Log game.log\n"
        "Game PID 12x. Log game.log\nGame PID 4294967296. Log game.log\nGame PID 12. Log \n");
    CHECK(files.game_pid() == 0);
    files.append("Game P");
    files.append("ID 123. Log a-game.log\r");
    CHECK(files.game_pid() == 0);
    files.append("\nGame PID 456. Log other.log\n");
    CHECK(files.game_pid() == 123);
}

TEST(show26_managed_play_file_warning_follows_only_complete_wrapper_lines)
{
    show26::play_file_check files;
    for (const char byte : file_warning) files.append(std::string_view(&byte, 1));
    files.append("\r");
    CHECK(!files.warning());
    files.append("\n");
    CHECK(files.warning());
    files.append(std::string(file_warning) + "\r\n" + std::string(300 * 1024, 'x') +
        "\nPlay failed: Synthetic compile failure.\n");
    CHECK(files.warning());
    CHECK(files.private_failure().empty());
    CHECK(!show26::play_file_check{}.warning());

    auto many = std::string(file_warning);
    many.insert(many.find(". Parts of the game"), ", c (missing), d (cannot be read), e (wrong size), and 12 more");
    show26::play_file_check overflow;
    overflow.append(many + "\n");
    CHECK(overflow.warning());
}

TEST(show26_managed_play_file_warning_rejects_incomplete_or_unrelated_output)
{
    const auto change = [](std::string_view from, std::string_view to)
    {
        auto line = std::string(file_warning);
        line.replace(line.find(from), from.size(), to);
        return line;
    };
    for (const auto& output : {
        std::string{}, std::string(file_warning), std::string(file_warning.substr(0, file_warning.size() - 1)) + "\n",
        "Other output: " + std::string(file_warning) + "\n",
        change("(missing)", "(unrecognized)") + "\n",
        change("test/synthetic one.bin", " ") + "\n",
        change("E:\\Fixture caf\xc3\xa9 files\\app0", "relative folder") + "\n",
        change("test/synthetic one.bin", std::string(300 * 1024, 'x')) + "\n",
        change("test/synthetic one.bin", "bad\xff") + "\n",
        std::string("Checked 23 game files: none are missing or have the wrong size.\n"
            "Checked the game files after the error: none are missing or have the wrong size.\n"
            "The game files could not be checked: synthetic reason\n"
            "Play failed: Synthetic compile failure.\n")})
    {
        show26::play_file_check files;
        files.append(output);
        CHECK(!files.warning());
        CHECK(files.private_failure().empty());
    }
    show26::play_file_check after_overlong;
    after_overlong.append(std::string(300 * 1024, 'x') + '\n' + std::string(file_warning) + '\n');
    CHECK(after_overlong.warning());
}

TEST(show26_managed_play_file_warning_redacts_start_and_exit_failures)
{
    CHECK(show26::describe_play_file_failure("Play failed: The game files are incomplete or damaged elsewhere.", true)
        .message.empty());
    const std::string start = "Play failed: The game files are incomplete or damaged: fixture dir "
        "(folder missing or cannot be opened). Check that the drive is connected, or copy your complete PS5 "
        "app0 folder back to E:\\Fixture caf\xc3\xa9 files\\app0, then press Play again.";
    const std::string exit = "Play failed: Some game files are missing or damaged, which can make the game close: "
        "test/synthetic.bin (cannot be read). Copy your complete PS5 app0 folder back to "
        "E:\\Fixture caf\xc3\xa9 files\\app0, then press Play again. (side a exited with code 7. "
        "See D:\\Fixture run (offline)\\logs)";
    const auto start_result = show26::describe_play_file_failure(start, true);
    CHECK(start_result.warning);
    CHECK(start_result.message == "Play failed: The game files are incomplete or damaged.");
    const auto exit_result = show26::describe_play_file_failure(exit, true);
    CHECK(exit_result.warning);
    CHECK(exit_result.message == "Play failed: Some game files are missing or damaged, which can make the game close. "
        "side a exited with code 7.");
    CHECK(!show26::describe_play_file_failure(start, false).warning);
    const auto truncated = show26::describe_play_file_failure(std::string_view(exit).substr(0, exit.size() - 1), true);
    CHECK(!truncated.warning);
    CHECK(truncated.message == exit_result.message);
    auto long_start = start;
    long_start.insert(long_start.find("fixture dir"), 9000, 'x');
    show26::play_file_check files;
    files.append(long_start + "\r\n");
    CHECK(files.warning());
    CHECK(files.private_failure() == start_result.message);
}

TEST(show26_managed_play_requires_fresh_plain_files_and_packaged_preflight)
{
    namespace fs = std::filesystem;
    play_log_fixture fixture("online");
    const FILETIME later{fixture.started.dwLowDateTime, fixture.started.dwHighDateTime + 1};
    CHECK(fixture.diagnose(later) == show26::play_diagnostic::none);

    const auto actual = fixture.root / "old.log";
    fs::rename(fixture.log, actual);
    CHECK(fixture.diagnose() == show26::play_diagnostic::none);
    CHECK(CreateHardLinkW(fixture.log.c_str(), actual.c_str(), nullptr));
    CHECK(fixture.diagnose() == show26::play_diagnostic::none);
    fs::remove(fixture.log);
    fs::rename(actual, fixture.log);

    fs::remove(fixture.local);
    CHECK(fixture.diagnose() == show26::play_diagnostic::none);
    play_log_fixture no_preflight("online", R"({"inputs":{"title":"PPSA30630","version":"01.018.000"}})");
    CHECK(no_preflight.diagnose() == show26::play_diagnostic::none);
}

TEST(show26_reads_metadata_acceptances_in_app0_path_order)
{
    preview_fixture fixture;
    const auto sha = versions::sha256("metadata fixture");
    fixture.put("preview26.json", std::format(R"({{"inputs":{{"dump_metadata":{{
        "sce_sys/playgo-chunk.dat":{{"sha256":"{}","acceptance":"accepted: PlayGo SDK stamp"}},
        "sce_sys/param.json":{{"sha256":"{}","acceptance":"accepted: param.json pubtools"}}
    }}}}}})", sha, sha));
    const auto lines = show26::read_metadata_acceptances(fixture.root);
    const std::vector<std::string> expected{"accepted: param.json pubtools", "accepted: PlayGo SDK stamp"};
    CHECK(lines && *lines == expected);
}

TEST(show26_render_flags_match_prepare_and_play_for_every_size)
{
    const auto support = show26::read_render_support("0.1.9",
        R"({"schema":1,"render_sizes":["full","1080p","900p","720p"],"experimental_render_sizes":["900p","720p"]})", false);
    const std::array<std::vector<std::wstring>, 4> expected{
        std::vector<std::wstring>{}, {L"--render-1080p"}, {L"--render-height", L"900"}, {L"--render-height", L"720"}
    };
    for (unsigned i = 0; i < expected.size(); ++i)
    {
        const auto size = show26::parse_render_size(show26::render_sizes[i]);
        CHECK(size);
        CHECK(show26::render_flags(support, *size, true) == expected[i]);
        CHECK(show26::render_flags(support, *size, false) == expected[i]);
    }
    const std::vector<std::wstring> clear{L"--render-height", L"0"};
    CHECK(show26::render_flags(support, show26::render_size::full, true, true) == clear);
    CHECK(show26::render_flags(support, show26::render_size::full, false, true).empty());
    CHECK(!show26::parse_render_size("1440p"));
}

TEST(show26_uses_reported_render_sizes_and_falls_back_only_when_the_option_is_rejected)
{
    using show26::render_size;
    const auto declared = show26::read_render_support("0.1.9",
        R"({"schema":1,"render_sizes":["full","1080p","900p"],"experimental_render_sizes":["900p"]})", false);
    CHECK(declared.reported);
    CHECK(declared.experimental[2] && !declared.experimental[1]);
    CHECK(show26::render_flags(declared, render_size::p720, false).empty());
    CHECK(show26::render_flags(show26::read_render_support("0.1.9", "bad response", false),
        render_size::p720, true).empty());
    const auto early = show26::read_render_support("0.1.2", "", true);
    CHECK(show26::render_flags(early, render_size::p1080, false).empty());
    for (const auto version : {"0.1.3", "0.1.8"})
    {
        const auto old = show26::read_render_support(version, "", true);
        CHECK(show26::render_flags(old, render_size::p720, true).empty());
        const std::vector<std::wstring> cap{L"--render-1080p"}, clear{L"--no-render-1080p"};
        CHECK(show26::render_flags(old, render_size::p1080, false) == cap);
        CHECK(show26::render_flags(old, render_size::full, true, true) == clear);
    }
    const std::vector<std::wstring> lower{L"--render-height", L"900"};
    CHECK(show26::render_flags(show26::read_render_support("0.1.9", "", true), render_size::p900, true) == lower);
}

TEST(show26_failed_render_probe_is_distinct_from_a_package_that_only_supports_full)
{
    const auto failed = show26::read_render_support("0.1.9", "capability command failed", false);
    const auto full_only = show26::read_render_support("0.1.9",
        R"({"schema":1,"render_sizes":["full"],"experimental_render_sizes":[]})", false);
    CHECK(failed.sizes == full_only.sizes);
    CHECK(!failed.recognized());
    CHECK(full_only.recognized());
    CHECK(show26::read_render_support("0.1.8", "", true).recognized());
}

TEST(show26_mod_overlay_capability_is_the_exact_listed_string)
{
    // The published answer of a package that supports the overlay.
    const auto listed = show26::read_render_support("0.1.15",
        R"({"capabilities":["mod-overlay-v1"],"experimental_render_sizes":["900p","720p"],"gpu_info":1,)"
        R"("render_sizes":["full","1080p","900p","720p"],"schema":1,"shadow_scale":["auto","on","off"]})", false);
    CHECK(listed.recognized());
    CHECK(listed.mod_overlay);

    const auto missing = show26::read_render_support("0.1.15",
        R"({"render_sizes":["full","1080p","900p","720p"],"experimental_render_sizes":["900p","720p"],"schema":1})", false);
    CHECK(missing.recognized());
    CHECK(!missing.mod_overlay);

    const auto not_a_list = show26::read_render_support("0.1.15",
        R"({"capabilities":"mod-overlay-v1","render_sizes":["full"],"experimental_render_sizes":[],"schema":1})", false);
    CHECK(not_a_list.recognized());
    CHECK(!not_a_list.mod_overlay);

    const auto other_name = show26::read_render_support("0.1.15",
        R"({"capabilities":["mod-overlay-v2",7],"render_sizes":["full"],"experimental_render_sizes":[],"schema":1})", false);
    CHECK(!other_name.mod_overlay);

    // A package too old to answer never claims the feature.
    const auto legacy = show26::read_render_support("0.1.9", "", true);
    CHECK(legacy.recognized());
    CHECK(!legacy.mod_overlay);
}

TEST(show26_card_checks_require_the_exact_shipped_version_or_capability)
{
    const auto answer = R"({"schema":1,"render_sizes":["full"],"experimental_render_sizes":[],"capabilities":["card-checks-v1"]})";
    CHECK(show26::read_render_support("0.1.17-beta.1", "", false).card_checks);
    CHECK(!show26::read_render_support("0.1.17-beta.10", "", false).card_checks);
    CHECK(!show26::read_render_support("0.1.17-beta.2", "", false).card_checks);
    CHECK(show26::read_render_support("0.1.17-beta.2", answer, false).card_checks);
}

TEST(show26_card_state_defaults_to_unknown_for_a_different_install)
{
    preview_fixture fixture;
    const auto state = fixture.root / "status.txt";
    using show26::card_state;
    CHECK(show26::read_card_state(state, "fixture") == card_state::unknown);
    CHECK(show26::write_card_state(state, "fixture", card_state::incomplete));
    CHECK(show26::read_card_state(state, "fixture") == card_state::incomplete);
    CHECK(show26::read_card_state(state, "other") == card_state::unknown);
    CHECK(show26::write_card_state(state, "fixture", card_state::complete));
    CHECK(show26::read_card_state(state, "fixture") == card_state::complete);
}

TEST(show26_card_checks_validate_size_schema_and_exit_status)
{
    constexpr auto result = R"({"schema":1,"list":"ok","list_date":"2026-12-21T08:00:00+00:00","cards":2,"prepared":"ok","items":[],"pictures":{"needed":1,"present":1,"missing":0,"damaged":0}})";
    using show26::card_check;
    CHECK(show26::read_card_check(result, 0, card_check::verify).IsObject());
    CHECK(show26::read_card_check(std::string(result) + "\r\n[launcher] Verify cards: finished\r\n",
        0, card_check::verify).IsObject());
    CHECK(show26::read_card_check(result, 3, card_check::verify).IsNull());
    CHECK(show26::read_card_check(result, 1, card_check::verify).IsNull());
    CHECK(show26::read_card_check(std::string(result) + "\ntrash", 0, card_check::verify).IsNull());
    CHECK(show26::read_card_check(std::string(show26::card_result_limit, ' ') + result, 0, card_check::verify).IsNull());
    CHECK(show26::read_card_check(std::string(result).replace(10, 1, "2"), 0, card_check::verify).IsNull());
    const auto prepared = show26::read_card_check(
        R"({"schema":1,"list":"ok","list_date":"2026-12-21T08:00:00Z","cards":2,"prepared":"damaged","items":[],"pictures":{"needed":1,"present":1,"missing":0,"damaged":0}})",
        3, card_check::verify);
    CHECK(show26::card_check_can_repair(prepared));
    const auto broken = show26::read_card_check(
        R"({"schema":1,"list":"ok","list_date":"2026-12-21T08:00:00Z","cards":2,"prepared":"missing","items":[{"card":"<b>Fixture</b>","state":"missing"}],"pictures":{"needed":1,"present":0,"missing":1,"damaged":0}})",
        3, card_check::verify);
    CHECK(broken.IsObject());
    CHECK(!show26::card_check_can_repair(broken));
    CHECK(show26::read_card_check(
        R"({"schema":1,"list":"missing","list_date":null,"cards":0,"prepared":null,"items":[],"pictures":{"needed":0,"present":0,"missing":0,"damaged":0}})",
        3, card_check::verify).IsObject());
}

TEST(show26_ignores_missing_or_malformed_metadata_acceptances)
{
    preview_fixture fixture;
    CHECK(!show26::read_metadata_acceptances(fixture.root));
    fixture.put("preview26.json", R"({"inputs":{"title":"PPSA30630"}})");
    const auto absent = show26::read_metadata_acceptances(fixture.root);
    CHECK(absent && absent->empty());
    for (const auto invalid : {"{", R"({"inputs":{"dump_metadata":[]}})",
        R"({"inputs":{"dump_metadata":{"sce_sys/param.json":{"sha256":"hash","acceptance":true}}}})",
        R"({"inputs":{"dump_metadata":{"sce_sys/param.json":{"acceptance":"accepted: example"}}}})"})
    {
        fixture.put("preview26.json", invalid);
        CHECK(!show26::read_metadata_acceptances(fixture.root));
    }
}

TEST(show26_checks_every_inventoried_file)
{
    preview_fixture fixture;
    fixture.put("tools/server.py", "server");
    fixture.sums += versions::sha256("server") + "  tools/server.py\n";
    fixture.seal();
    CHECK(show26::verify_package(show26::read_package(fixture.root)).empty());
    fixture.put("tools/server.py", "change");
    CHECK(show26::verify_package(show26::read_package(fixture.root)).find("tools/server.py") != std::string::npos);
}

TEST(show26_refuses_a_checksum_list_without_the_play_script)
{
    preview_fixture fixture;
    fixture.sums.erase(fixture.sums.rfind('\n', fixture.sums.size() - 2) + 1);
    fixture.seal();
    CHECK(show26::verify_package(show26::read_package(fixture.root)).find("omits") != std::string::npos);
}

TEST(show26_disallows_paths_that_leave_the_package)
{
    preview_fixture fixture;
    fixture.sums += versions::sha256("") + "  ../outside.txt\n";
    fixture.seal();
    CHECK(show26::verify_package(show26::read_package(fixture.root)).find("invalid") != std::string::npos);
}

TEST(show26_explains_when_the_bundle_has_no_python)
{
    preview_fixture fixture;
    std::filesystem::remove(fixture.root / "python/python.exe");
    CHECK(show26::read_package(fixture.root).error.find("Python 3.12") != std::string::npos);
}

TEST(show26_play_environment_sets_the_saved_player_name_or_default)
{
    const auto [saved_key, saved_name] = show26::player_name_environment("Batter-26_A");
    CHECK(saved_key == L"BB_USER_NAME");
    CHECK(saved_name == L"Batter-26_A");

    const auto [default_key, default_name] = show26::player_name_environment("");
    CHECK(default_key == L"BB_USER_NAME");
    CHECK(default_name == L"Player");
}

TEST(show26_play_environment_follows_the_fullscreen_setting)
{
    const auto [on_key, on_value] = show26::fullscreen_environment(true);
    CHECK(on_key == L"ANYPS5_FULLSCREEN");
    CHECK(on_value == L"1");

    const auto [off_key, off_value] = show26::fullscreen_environment(false);
    CHECK(off_key == L"ANYPS5_FULLSCREEN");
    CHECK(off_value == L"0");
}

TEST(show26_detects_carried_cards_in_the_selected_run)
{
    preview_fixture fixture;
    const auto content = fixture.root / "server/content/PPSA30630";
    const auto run = fixture.root / "out/launcher-carried";
    constexpr auto picture = "1234567890abcdef1234567890abcdef.zip";
    std::filesystem::create_directories(content / "cards");
    std::filesystem::create_directories(content / "card-art/packages");
    std::filesystem::create_directories(run / "card-art" / picture);
    fixture.put("server/content/PPSA30630/cards/items-mlb_card.json", R"([{"uuid":"abcdef1234567890abcdef1234567890"}])");
    fixture.put("server/content/PPSA30630/card-art/packages/1234567890abcdef1234567890abcdef.zip", "package texture");
    fixture.put("out/launcher-carried/card-art/abcdef1234567890abcdef1234567890.ZIP", "carried texture");
    fixture.put("out/launcher-carried/card-art/abcdef1234567890abcdef1234567890-live.zip", "Live portrait");
    fixture.put("out/launcher-carried/card-art/abcdef1234567890abcdef1234567890.zip.tmp", "temporary");
    fixture.put("out/launcher-carried/card-art/unrelated.zip", "unrelated");

    const auto carried = show26::read_card_content(fixture.root, run);
    CHECK(carried.catalogue && carried.pictures == 1);
    std::filesystem::remove(run / "card-art/abcdef1234567890abcdef1234567890.ZIP");
    CHECK(show26::read_card_content(fixture.root, run).pictures == 0);
    const auto without_override = fixture.root / "out/launcher-package-art";
    std::filesystem::create_directories(without_override);
    CHECK(show26::read_card_content(fixture.root, without_override).pictures == 1);
}

TEST(show26_reports_empty_and_partial_card_content)
{
    preview_fixture fixture;
    const auto run = fixture.root / "out/launcher-fresh";
    const auto check = [&](bool catalogue, std::uint64_t pictures)
    {
        const auto content = show26::read_card_content(fixture.root, run);
        CHECK(content.catalogue == catalogue);
        CHECK(content.pictures == pictures);
    };

    check(false, 0);
    std::filesystem::create_directories(fixture.root / "server/content/PPSA30630/cards");
    fixture.put("server/content/PPSA30630/cards/manifest.json", "{}");
    check(false, 0);
    fixture.put("server/content/PPSA30630/cards/items-mlb_card.json", R"([{"uuid":"abcdef1234567890abcdef1234567890"}])");
    std::filesystem::create_directories(fixture.root / "server/content/PPSA30630/card-art");
    fixture.put("server/content/PPSA30630/card-art/abcdef1234567890abcdef1234567890.webp", "raw picture");
    check(true, 0);
    std::filesystem::create_directories(run / "card-art");
    fixture.put("out/launcher-fresh/card-art/abcdef1234567890abcdef1234567890.zip", "texture");
    fixture.put("server/content/PPSA30630/cards/items-mlb_card.json", "");
    check(false, 1);
}

TEST(show26_reads_only_the_selected_managed_texture_generation)
{
    preview_fixture fixture;
    const std::string key(64, 'a');
    const std::string base = "import-cache/textures/";
    std::filesystem::create_directories(fixture.root / "import-cache/cards");
    std::filesystem::create_directories(fixture.root / (base + key));
    std::filesystem::create_directories(fixture.root / (base + std::string(64, 'b')));
    fixture.put("import-cache/cards/items-mlb_card.json", "[]");
    fixture.put(base + key + "/abcdef1234567890abcdef1234567890.zip", "texture");
    fixture.put(base + std::string(64, 'b') + "/abcdef1234567890abcdef1234567890.zip", "stale");
    fixture.put("selection.json", std::format(R"({{"art_key":"{}"}})", key));
    const auto ready = show26::read_managed_card_content(fixture.root);
    CHECK(ready.catalogue && ready.pictures == 1);
    fixture.put("selection.json", R"({"art_key":"../cards"})");
    CHECK(show26::read_managed_card_content(fixture.root).pictures == 0);
    fixture.put("selection.json", R"({"art_key":null})");
    CHECK(show26::read_managed_card_content(fixture.root).pictures == 0);
}

TEST(show26_records_changed_and_unchanged_card_runs_with_their_completion_time)
{
    using namespace std::chrono;
    preview_fixture fixture;
    const auto record = fixture.root / "launcher-card-import.json";
    const auto manifest = "import-cache/cards/manifest.json";
    const std::string key(64, 'a');
    const auto textures = "import-cache/textures/" + key;
    const auto read = [&] { return show26::read_managed_card_content(fixture.root); };
    std::filesystem::create_directories(fixture.root / "import-cache/cards");
    std::filesystem::create_directories(fixture.root / textures);
    fixture.put("selection.json", std::format(R"({{"art_key":"{}"}})", key));
    const auto empty = read();
    CHECK(!empty.imported);
    fixture.put("import-cache/cards/items-mlb_card.json", "[]");
    fixture.put(manifest, R"({"fetched_utc":"2026-12-07T11:00:00+00:00","item_count":42})");
    fixture.put(textures + "/abcdef1234567890abcdef1234567890.zip", "texture");
    const auto first = sys_days{2026y / December / 7} + 15h;
    CHECK(show26::write_card_import(record, empty, read(), first));
    const auto imported = read();
    CHECK(imported.imported && imported.imported->cards == 42 && imported.pictures == 1);
    CHECK(imported.imported && imported.imported->changed == true &&
        imported.imported->finished == "2026-12-07T15:00:00Z");

    fixture.put(manifest, R"({"fetched_utc":"2026-12-08T10:00:00Z","item_count":42})");
    const auto other_day = read();
    CHECK(other_day.imported && !other_day.imported->changed.has_value());
    CHECK(show26::write_card_import(record, imported, other_day, first + 24h));
    const auto checked = read();
    CHECK(checked.imported && checked.imported->changed == false &&
        checked.imported->finished == "2026-12-08T15:00:00Z");

    fixture.put(textures + "/1234567890abcdef1234567890abcdef.zip", "second texture");
    CHECK(show26::write_card_import(record, checked, read(), first + 25h));
    const auto more_pictures = read();
    CHECK(more_pictures.imported && more_pictures.imported->changed == true && more_pictures.pictures == 2);
}

TEST(show26_uses_a_valid_importer_manifest_for_existing_cards)
{
    preview_fixture fixture;
    std::filesystem::create_directories(fixture.root / "import-cache/cards");
    fixture.put("import-cache/cards/items-mlb_card.json", "[]");
    fixture.put("import-cache/cards/manifest.json", R"({"fetched_utc":"2024-02-29T20:30:01.123456+00:00","item_count":42})");
    const auto content = show26::read_managed_card_content(fixture.root);
    CHECK(content.catalogue && content.imported && content.imported->cards == 42);
    CHECK(content.imported && !content.imported->changed.has_value() &&
        content.imported->finished == "2024-02-29T20:30:01.123456+00:00");
}

TEST(show26_reads_a_legacy_package_manifest_and_keeps_its_completion_record_outside_the_package)
{
    using namespace std::chrono;
    preview_fixture fixture;
    const auto package = fixture.root / "package";
    const auto run = package / "out/launcher-legacy";
    const auto record = fixture.root / "legacy-import.json";
    const auto read = [&] { return show26::read_card_content(package, run, record); };
    const std::string cards = "package/server/content/PPSA30630/cards";
    std::filesystem::create_directories(fixture.root / cards);
    fixture.put(cards + "/items-mlb_card.json", "[]");
    fixture.put(cards + "/manifest.json", R"({"fetched_utc":"2026-12-07T10:30:01Z","item_count":42})");
    const auto fallback = read();
    CHECK(fallback.imported && fallback.imported->cards == 42 && !fallback.imported->changed.has_value());
    CHECK(show26::write_card_import(record, fallback, fallback, sys_days{2026y / December / 7} + 15h));
    const auto checked = read();
    CHECK(checked.imported && checked.imported->changed == false &&
        checked.imported->finished == "2026-12-07T15:00:00Z");
    CHECK(!std::filesystem::exists(package / record.filename()));
}

TEST(show26_keeps_card_readiness_but_refuses_malformed_importer_manifests)
{
    preview_fixture fixture;
    const auto manifest = "import-cache/cards/manifest.json";
    std::filesystem::create_directories(fixture.root / "import-cache/cards");
    fixture.put("import-cache/cards/items-mlb_card.json", "[]");
    for (const auto invalid : {
        R"({"fetched_utc":"2026-02-29T20:30:01Z","item_count":42})",
        R"({"fetched_utc":"2026-12-07T24:30:01Z","item_count":42})",
        R"({"fetched_utc":"2026-12-07T20:30:01","item_count":42})",
        R"({"fetched_utc":"2026-12-07T20:30:01Z","item_count":-1})",
        R"({"fetched_utc":"2026-12-07T20:30:01Z","item_count":999999999})",
        R"({"fetched_utc":"2026-12-07T20:30:01Z","item_count":42.5})"})
    {
        fixture.put(manifest, invalid);
        const auto content = show26::read_managed_card_content(fixture.root);
        CHECK(content.catalogue && !content.imported);
    }
    fixture.put(manifest, R"({"fetched_utc":"2026-12-07T20:30:01Z","item_count":42})" + std::string(64 * 1024, ' '));
    const auto oversize = show26::read_managed_card_content(fixture.root);
    CHECK(oversize.catalogue && !oversize.imported);
}

TEST(show26_refuses_a_multipart_inventory_over_the_contract_limit)
{
    preview_fixture fixture;
    fixture.put("set.json", "{}");
    CHECK(show26::read_package(fixture.root).error.empty());
    fixture.put("SHA256SUMS.txt", std::string(show26::max_inventory_bytes + 1, 'a'));
    CHECK(!show26::read_package(fixture.root).error.empty());
}

TEST(show26_follows_card_progress_lines_instead_of_counting_files_once_the_contract_starts)
{
    using namespace std::chrono_literals;
    preview_fixture fixture;
    const auto now = show26::card_download_progress::clock::now();
    show26::card_download_progress progress(fixture.root, now);
    progress.append("package: starting\r\nimport: page 3/");
    CHECK(!progress.has_contract() && progress.pictures_saved() == 0);
    progress.append("2\r\nimport: reused 19 pictures\nimport: page 1/");
    CHECK(!progress.has_contract());
    progress.append("2\r\nimport: page 2/2\nimport: pictures 3/10 1024 bytes\r\n");
    CHECK(progress.contract().page == 2 && progress.contract().total == 2);
    CHECK(progress.contract().counted && progress.contract().pictures == 3 && progress.contract().picture_total == 10);
    progress.sample(now + 2s);
    CHECK(!progress.pictures_saved());
    progress.append("import: done 42 cards");
    CHECK(!progress.contract().done);
    progress.finish();
    CHECK(progress.contract().done && progress.contract().cards == 42);
    progress.append("[launcher] Download cards: finished\n");
    progress.finish();
    CHECK(progress.contract().done && progress.contract().cards == 42);
}

TEST(show26_silent_card_download_counts_new_picture_names_at_most_once_a_second)
{
    using namespace std::chrono_literals;
    preview_fixture fixture;
    constexpr auto art = "server/content/PPSA30630/card-art/";
    std::filesystem::create_directories(fixture.root / art / std::filesystem::path("sub.jpg"));
    fixture.put(std::string(art) + "old.jpg", "existing");
    const auto now = show26::card_download_progress::clock::now();
    show26::card_download_progress progress(fixture.root, now);
    CHECK(progress.pictures_saved() == 0);
    fixture.put(std::string(art) + "old.jpg", "replaced");
    fixture.put(std::string(art) + "new.PNG", "picture");
    fixture.put(std::string(art) + "new.png.tmp", "partial");
    fixture.put(std::string(art) + "metadata.json", "metadata");
    fixture.put(std::string(art) + "sub.jpg/nested.png", "nested");
    progress.sample(now + 500ms);
    CHECK(progress.pictures_saved() == 0);
    progress.sample(now + 1s);
    CHECK(progress.pictures_saved() == 1);
    std::filesystem::remove(fixture.root / art / std::filesystem::path("new.PNG"));
    std::filesystem::remove(fixture.root / art / std::filesystem::path("old.jpg"));
    progress.sample(now + 2s);
    CHECK(progress.pictures_saved() == 0);
}

TEST(show26_silent_card_download_can_create_the_card_art_folder)
{
    using namespace std::chrono_literals;
    preview_fixture fixture;
    const auto now = show26::card_download_progress::clock::now();
    show26::card_download_progress progress(fixture.root, now);
    CHECK(progress.pictures_saved() == 0);
    std::filesystem::create_directories(fixture.root / "server/content/PPSA30630/card-art");
    fixture.put("server/content/PPSA30630/card-art/new.webp", "picture");
    progress.sample(now + 1s);
    CHECK(progress.pictures_saved() == 1);
}

namespace
{
    namespace packages = show26_packages;
    constexpr std::string_view set_json = R"({"schema":1,"game":"show26","version":"0.1.0-preview.1","channel":"beta","min_launcher":"1.2.1","package":{"name":"show26.zip","size":10,"sha256":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"}})";

    std::string edit_set(std::string_view from, std::string_view to)
    {
        auto json = std::string(set_json);
        return json.replace(json.find(from), from.size(), to);
    }
}

TEST(show26_set_requires_unique_known_fields_and_plain_zip_name)
{
    const auto set = packages::parse(set_json);
    CHECK(set && set->version == "0.1.0-preview.1" && set->size == 10);
    CHECK(!packages::parse(edit_set(R"("schema":1)", R"("schema":1,"unknown":1)")));
    CHECK(!packages::parse(edit_set(R"("game":"show26")", R"("schema":1)")));
    CHECK(!packages::parse(edit_set(R"("size":10)", R"("size":10,"size":10)")));
    CHECK(!packages::parse(edit_set("show26.zip", "../bad.zip")));
    CHECK(!packages::parse(edit_set("show26.zip", "NUL.zip")));
}

TEST(show26_set_checks_release_flag_tag_size_and_launcher)
{
    const auto set = packages::parse(set_json);
    CHECK(set);
    auto release = release_channel::release{"v0.1.0-preview.1", "0.1.0-preview.1", true};
    release.assets.push_back({"show26.zip", {}, 10});
    using release_channel::channel;
    CHECK(packages::offer_error(*set, release, channel::beta, "1.2.1").empty());
    CHECK(!packages::offer_error(*set, release, channel::stable, "1.2.1").empty());
    CHECK(!packages::offer_error(*set, release, channel::beta, "1.2.0").empty());
    release.prerelease = false;
    CHECK(!packages::offer_error(*set, release, channel::beta, "1.2.1").empty());
    release.prerelease = true;
    release.version = "0.1.1";
    CHECK(!packages::offer_error(*set, release, channel::beta, "1.2.1").empty());
    release.version = set->version;
    release.assets.front().size = 11;
    CHECK(!packages::offer_error(*set, release, channel::beta, "1.2.1").empty());
}

namespace
{
    struct cached_package_fixture : preview_fixture
    {
        const packages::fs::path zip = root / "source.zip";
        const packages::fs::path cache = root / "packages";
        packages::offer offer;

        explicit cached_package_fixture(const std::string& version = "0.1.0-preview.1")
        {
            auto package = versions::read_record(root / "show26-package.json");
            package.replace(package.find("0.1.0-preview.1"), 15, version);
            put("show26-package.json", package);
            sums += versions::sha256(package) + "  show26-package.json\n";
            seal();
            mz_zip_archive writer{};
            CHECK(mz_zip_writer_init_file(&writer, zip.string().c_str(), 0));
            for (const auto file : {"show26-package.json", "SHA256SUMS.txt", "python/python.exe", "tools/prepare26.py", "tools/play26.py"})
            {
                const auto bytes = versions::read_record(root / file);
                CHECK(mz_zip_writer_add_mem(&writer, file, bytes.data(), bytes.size(), 0));
            }
            CHECK(mz_zip_writer_finalize_archive(&writer));
            CHECK(mz_zip_writer_end(&writer));
            const auto bytes = versions::read_record(zip);
            auto json = edit_set(std::string(64, 'a'), versions::sha256(bytes));
            json.replace(json.find("0.1.0-preview.1"), 15, version);
            json.replace(json.find("size\":10"), 8, "size\":" + std::to_string(bytes.size()));
            const auto set = packages::parse(json);
            CHECK(set);
            offer = {*set, std::move(json), zip.string()};
        }
    };

    std::string fixture_download(const std::string& source, const packages::fs::path& destination, std::uint64_t size, std::string_view expected,
                                 const checked_download::progress_callback& progress, const checked_download::cancel_check& cancel,
                                 const checked_download::verification_callback& verifying)
    {
        if (cancel && cancel()) return "cancelled";
        const auto bytes = versions::read_record(source);
        if (bytes.size() != size) return "Wrong ZIP size";
        if (progress) progress(size, size, 0);
        if (verifying) verifying();
        if (versions::sha256(bytes) != expected) return "Fixture ZIP SHA-256 mismatch.";
        std::ofstream output(destination, std::ios::binary);
        output << bytes;
        return {};
    }
}

TEST(show26_cache_verifies_and_extracts_before_publishing)
{
    cached_package_fixture fixture;
    std::uint64_t downloaded{};
    const packages::progress report{[&](auto done, auto, auto) { downloaded = done; }};
    auto result = packages::fetch(fixture.cache, fixture.offer, false, {}, report, fixture_download);
    CHECK(result.error.empty());
    CHECK(downloaded == fixture.offer.set.size);
    CHECK(packages::cached(fixture.cache, fixture.offer.set.version));
    CHECK(show26::verify_package(show26::read_package(result.package)).empty());
    CHECK(packages::missing_bytes(fixture.cache, fixture.offer.set) == 0);
    CHECK(show26_install::kept_bytes(fixture.root / "managed", fixture.cache) > downloaded);
}

TEST(show26_cache_publishes_once_another_program_lets_go_of_a_new_file)
{
    cached_package_fixture fixture;
    const auto downloads = packages::download_folder(fixture.cache);
    tests::held_file zip([&]() -> packages::fs::path
    {
        const auto partial = checked_download::staging_file(downloads, fixture.offer.set.sha256);
        return packages::fs::exists(partial) ? partial : packages::fs::path{};
    });
    zip.sharing = FILE_SHARE_READ;
    CHECK(packages::retain_zip(downloads, fixture.offer.set.sha256, fixture.offer.set.size, fixture.offer.url,
        {{}, std::ref(zip), {}}, fixture_download).empty());
    CHECK(zip.released && packages::missing_bytes(fixture.cache, fixture.offer.set) == 0);

    tests::held_file package([&] { return tests::staged_file(fixture.cache, L".show26-stage-", packages::set_file); });
    CHECK(packages::fetch(fixture.cache, fixture.offer, false, {}, {{}, std::ref(package), {}}, fixture_download).error.empty());
    CHECK(package.released && packages::cached(fixture.cache, fixture.offer.set.version));
}

TEST(show26_cache_refuses_bad_zip_and_rehashes_a_cached_zip)
{
    cached_package_fixture fixture;
    auto bad = fixture.offer;
    bad.set.sha256 = std::string(64, 'b');
    const auto bad_zip = fixture.cache / "show26-downloads" / (bad.set.sha256 + ".zip");
    packages::fs::create_directories(bad_zip.parent_path());
    packages::fs::copy_file(fixture.zip, bad_zip);
    const auto result = packages::fetch(fixture.cache, bad, false, {}, {}, fixture_download);
    CHECK(result.error.find("SHA-256") != std::string::npos);
    CHECK(!packages::fs::exists(bad_zip));
    CHECK(!packages::fs::exists(packages::folder(fixture.cache, bad.set.version)));
    CHECK(packages::fs::is_empty(bad_zip.parent_path()));
}

TEST(show26_offline_requires_an_extracted_verified_package)
{
    cached_package_fixture fixture;
    CHECK(!packages::fetch(fixture.cache, fixture.offer, true, {}, {}, nullptr).error.empty());
    CHECK(packages::fetch(fixture.cache, fixture.offer, false, {}, {}, fixture_download).error.empty());
    using release_channel::channel;
    CHECK(!packages::newest(fixture.cache, channel::stable, "1.2.1"));
    CHECK(!packages::newest(fixture.cache, channel::beta, "1.2.0"));
    CHECK(packages::newest(fixture.cache, channel::beta, "1.2.1"));
    const auto result = packages::fetch(fixture.cache, fixture.offer, true, {}, {}, nullptr);
    CHECK(result.error.empty());
    packages::fs::remove(result.package / "tools/play26.py");
    CHECK(!packages::fetch(fixture.cache, fixture.offer, true, {}, {}, nullptr).error.empty());
}

TEST(show26_pruning_keeps_active_and_custom_runs_and_removes_pristine_packages)
{
    cached_package_fixture active("0.1.4"), with_run("0.1.5"), pristine("0.1.6"), latest("0.1.7");
    const auto install = [&](const cached_package_fixture& fixture, const packages::fs::path& selected = {})
    {
        const auto result = packages::fetch(active.cache, fixture.offer, false, selected, {}, fixture_download);
        CHECK(result.error.empty());
        return result.package;
    };
    const auto active_path = install(active);
    const auto with_run_path = install(with_run, active_path);
    const auto custom = with_run_path / "custom run";
    packages::fs::create_directory(custom);
    std::ofstream(custom / "player-save.txt") << "Keep my save";
    const auto pristine_path = install(pristine, active_path);
    const auto latest_path = install(latest, active_path);
    CHECK(packages::fs::exists(active_path));
    CHECK(packages::fs::exists(custom / "player-save.txt"));
    CHECK(!packages::fs::exists(pristine_path));
    CHECK(packages::fs::exists(latest_path));
    CHECK(packages::missing_bytes(active.cache, active.offer.set) == 0);
    CHECK(packages::missing_bytes(active.cache, pristine.offer.set) == pristine.offer.set.size);
}
