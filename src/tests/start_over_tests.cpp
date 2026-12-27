#include "std_include.hpp"
#include "test.hpp"
#include "games/show26.hpp"
#include "games/start_over.hpp"
#include "updater/part_store.hpp"

#include <versions/records.hpp>

namespace
{
    namespace fs = std::filesystem;

    std::string reply(std::string_view kept, std::string_view ok = "true", std::string_view error = "null",
                      std::string_view empty = "false")
    {
        return std::format(R"({{"schema":1,"command":"start-over","ok":{},"error":{},"kept":{},"nothing_to_reset":{}}})",
            ok, error, kept, empty);
    }

    std::string_view status(const start_over::result& value) { return value.status; }
}

TEST(start_over_requires_a_valid_single_reply_and_matching_exit_code)
{
    const auto parse = [](std::string_view text, std::optional<unsigned long> code = 0)
    {
        return start_over::parse_answer(text, code, "state");
    };
    const auto success = reply(R"(["state.before-reset-20261224-101500.json","state.previous.before-reset-20261224-101500.json"])");
    CHECK(status(parse(success + "\r\n")) == "done");
    CHECK(parse(success).log_line.find("state.previous.before-reset-") != std::string::npos);
    const auto empty = reply("[]", "true", "null", "true");
    CHECK(status(parse(empty)) == "nothingToReset");
    const auto refusal = reply("[]", "false", R"("Starting over stopped halfway. Nothing was deleted.")");
    CHECK(status(parse(refusal, 1)) == "error");
    CHECK(parse(refusal, 1).error == "Starting over stopped halfway. Nothing was deleted.");
    CHECK(status(parse(refusal)) == "unconfirmed");
    CHECK(status(parse(success, 1)) == "unconfirmed");
    CHECK(status(parse(success, 2)) == "unconfirmed");
    CHECK(status(parse(success, std::nullopt)) == "unconfirmed");

    for (const auto& invalid : {std::string{}, "noise\n" + success, success + "\n\n", success + '\0',
        success + std::string(65536, ' '), success.substr(0, success.size() - 1),
        R"({"schema":2})"s, R"({"schema":1,"command":"run","ok":true,"error":null,"kept":[],"nothing_to_reset":true})"s,
        R"({"schema":2,"command":"start-over","ok":true,"error":null,"kept":[],"nothing_to_reset":true})"s,
        R"({"schema":1,"command":"start-over","ok":true,"error":null,"kept":[],"kept":[]})"s,
        R"({"schema":1,"command":"start-over","ok":true,"error":null,"kept":[],"nothing_to_reset":true,"extra":12})"s,
        reply("[]", "1"), reply("null"), reply("[1]"), reply("[]"), reply("[]", "true", R"("wrong")", "true"),
        reply("[]", "true", "null", R"("true")"), reply(R"(["a"])","true","null","true")})
        CHECK(status(parse(invalid)) == "unconfirmed");
    for (const auto* name : {R"(["../bad.json"])", R"(["C:bad.json"])", R"(["\\dir\\bad.json"])",
        R"(["bad\u0000.json"])", R"(["bad\n.json"])", R"([".."])"})
        CHECK(status(parse(reply(name))) == "unconfirmed");
    CHECK(status(parse(reply("[\"" + std::string(256, 'x') + "\"]"))) == "unconfirmed");
    for (const auto* error : {"null", "17", R"("")", R"(" ")",
        R"("Q:\\Fixture\\test")", R"("Folder /test")", R"("Folder C:test")", R"("Line\tbreak")", R"("Control\u0085")"})
        CHECK(status(parse(reply("[]", "false", error), 1)) == "unconfirmed");
    CHECK(status(parse(reply("[]", "false", "\"" + std::string(513, 'x') + "\""), 1)) == "unconfirmed");
    CHECK(status(parse(reply("[]", "false", R"("Busy.")", "true"), 1)) == "unconfirmed");
    const auto future = parse(reply(R"(["fixture-before-reset.json"])"));
    CHECK(status(future) == "done" && future.log_line.find("kept") == std::string::npos);
    CHECK(future.log_line.find("fixture-before-reset.json") == std::string::npos);
}

TEST(start_over_is_never_offered_for_show21_or_show22)
{
    // Their servers have no such command, whatever a set says.
    CHECK(!start_over::supports_game("show21") && !start_over::supports_game("show22"));
    for (const auto* game : {"show20", "show23", "show24"}) CHECK(start_over::supports_game(game));
}

TEST(start_over_commands_use_each_games_play_profile)
{
    const fs::path install(L"Q:\\Fixture Space\\\u00e9");
    const fs::path server = install / "data/profiles/default/server";
    const fs::path run = install / "run";
    const fs::path script = install / "script.py";
    const std::vector<std::wstring> args20{L"-B", L"-X", L"utf8", L"-u", script.native(), L"start-over", L"--json",
        server.native(), L"--profile", L"player"};
    const std::vector<std::wstring> args23{L"-B", L"-X", L"utf8", L"-u", script.native(), L"start-over", L"--json", L"--install", install.native()};
    const std::vector<std::wstring> args26{L"-E", L"-s", L"-B", L"-u", L"-X", L"utf8", script.native(),
        L"--run", run.native(), L"start-over", L"--json"};
    CHECK(start_over::show20_command(script, install) == args20);
    CHECK(start_over::show23_command(script, install) == args23);
    CHECK(start_over::show24_command(script, install) == args23);
    CHECK(start_over::show26_command(script, run) == args26);
    CHECK(start_over::progress_folder("show20", install) == server / "profiles");
    CHECK(start_over::progress_folder("show23", install) == server);
    CHECK(start_over::progress_folder("show24", install) == server);
}

TEST(start_over_refuses_another_task_and_an_in_use_install)
{
    CHECK(start_over::begin("show23"));
    CHECK(start_over::busy());
    CHECK(start_over::busy_for("show23"));
    CHECK(!start_over::busy_for("show26"));
    CHECK(!start_over::begin("show26"));
    start_over::finish();
    CHECK(!start_over::busy());

    const auto install = fs::temp_directory_path() / ("start-over-" + versions::request_id());
    fs::create_directories(install);
    {
        const parts::runtime_lease lease(install, false);
        CHECK(lease);
        if (lease) CHECK(status(start_over::run_ps4(games::show23, install, {})) == "busy");
    }
    fs::remove_all(install);
}

TEST(start_over_captures_only_stdout_and_never_accepts_a_partial_result)
{
    std::array<wchar_t, 32768> executable{};
    const auto length = SearchPathW(nullptr, L"python.exe", nullptr, static_cast<DWORD>(executable.size()),
        executable.data(), nullptr);
    CHECK(length > 0 && length < executable.size());
    if (!length || length >= executable.size()) return;
    const auto script = fs::absolute("src/tests/fixtures/start_over.py");
    CHECK(fs::is_regular_file(script));
    const fs::path root = script.parent_path();
    const auto invoke = [&](const char* name, std::chrono::seconds limit = std::chrono::seconds(30))
    {
        return start_over::run_show26(fs::path(executable.data()), script, root,
            root / "synthetic profile" / name, {}, limit);
    };
    CHECK(status(invoke("success")) == "done");
    CHECK(status(invoke("empty")) == "nothingToReset");
    CHECK(invoke("refused").error == "Progress is in use.");
    CHECK(status(invoke("extra line")) == "unconfirmed");
    CHECK(status(invoke("too large")) == "unconfirmed");
    CHECK(status(invoke("wrong exit")) == "unconfirmed");
    CHECK(status(invoke("timeout", std::chrono::seconds(2))) == "unconfirmed");
}

TEST(show26_start_over_requires_the_exact_capability)
{
    const auto support = [](std::string_view text) { return show26::read_render_support("0.1.18-beta.2", text, false); };
    CHECK(support(R"({"schema":1,"capabilities":["unrelated-v1","start-over-v1"]})").start_over);
    CHECK(support(R"({"schema":1,"capabilities":["save-keeper-v1"]})").save_keeper);
    CHECK(!support(R"({"schema":1,"capabilities":["start-over-v1"]})").save_keeper);
    CHECK(!support(R"({"schema":1,"capabilities":["unrelated-v1","start-over-v2"]})").start_over);
    CHECK(!support(R"({"schema":1,"capabilities":"start-over-v1"})").start_over);
    CHECK(!support(R"({"schema":1})").start_over);
}
