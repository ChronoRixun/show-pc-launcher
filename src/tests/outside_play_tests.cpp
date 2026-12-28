#include "std_include.hpp"
#include <WinSock2.h>
#include "test.hpp"
#include "outside_play_tests.hpp"

#include "outside/games.hpp"
#include "outside/launch.hpp"
#include "support/redact.hpp"

#include <Windows.h>

#include <cstdio>
#include <fstream>
#include <map>
#include <set>

#include <utils/string.hpp>

// Starting an outside game's program (docs/outside-games.md#play). The program is this test executable:
// it writes down what it was given and does what behaviour.txt in the saves folder says.
namespace
{
    namespace fs = std::filesystem;

    std::string read(const fs::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(file), {}};
    }

    void write(const fs::path& path, const std::string& text)
    {
        std::ofstream(path, std::ios::binary) << text;
    }

    LRESULT CALLBACK program_window(const HWND window, const UINT message, const WPARAM w, const LPARAM l)
    {
        if (message == WM_CLOSE) DestroyWindow(window);
        if (message == WM_DESTROY) PostQuitMessage(0);
        return DefWindowProcW(window, message, w, l);
    }

    struct stage
    {
        fs::path root = fs::temp_directory_path() / std::format("outside-play-{}-{}", GetCurrentProcessId(), GetTickCount64());
        outside::play_request request;

        explicit stage(const std::string& behaviour)
        {
            fs::remove_all(root);
            wchar_t self[MAX_PATH]{};
            CHECK(GetModuleFileNameW(nullptr, self, MAX_PATH) != 0);
            request = {self, root / "My game", root / "My game" / "EBOOT.ELF", root / "saves", root / "cache", root / "logs", {}, true};
            fs::create_directories(request.saves);
            write(request.saves / "behaviour.txt", behaviour);
        }
        ~stage() { std::error_code error; fs::remove_all(root, error); }

        std::set<std::string> lines(const char* file) const
        {
            std::istringstream text(read(request.saves / file));
            std::set<std::string> result;
            for (std::string line; std::getline(text, line);) result.insert(line);
            return result;
        }
    };

    bool has(const std::vector<std::wstring>& values, const std::wstring_view value)
    {
        return std::ranges::find(values, value) != values.end();
    }
}

int outside_program(const int argc, wchar_t** argv)
{
    fs::path saves;
    std::string given;
    for (int i = 1; i < argc; ++i)
    {
        const std::wstring_view argument(argv[i]);
        given += utils::string::convert(std::wstring(argument)) + "\n";
        if (argument.starts_with(L"--data=")) saves = argument.substr(7);
    }
    write(saves / "arguments.txt", given);
    std::string variables;
    const auto block = GetEnvironmentStringsW();
    for (const wchar_t* entry = block; entry && *entry; entry += std::wcslen(entry) + 1)
        variables += utils::string::convert(std::wstring(entry)) + "\n";
    if (block) FreeEnvironmentStringsW(block);
    write(saves / "environment.txt", variables);
    write("beside.txt", "written to the working folder");

    std::istringstream behaviour(read(saves / "behaviour.txt"));
    std::string what;
    int code{};
    behaviour >> what >> code;
    std::puts("=== made-up program ===");
    if (what == "error") std::fputs("ERROR: something is missing\n", stderr);
    if (what == "wait") Sleep(30'000);
    if (what == "value")
    {
        std::printf("value %s\nbytes", std::string(32, 'a').c_str());
        for (int i = 0; i < 16; ++i) std::printf(" AB"); // only the rule for outside games hides this form: the general one takes small letters
        std::printf(" end\n");
    }
    if (what == "window")
    {
        // Off screen and never active: a test must not take the focus.
        WNDCLASSW type{};
        type.lpfnWndProc = program_window;
        type.hInstance = GetModuleHandleW(nullptr);
        type.lpszClassName = L"outside-test-program";
        RegisterClassW(&type);
        const auto window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, type.lpszClassName, L"", WS_POPUP, -30000, -30000, 10, 10,
                                            nullptr, nullptr, type.hInstance, nullptr);
        ShowWindow(window, SW_SHOWNOACTIVATE);
        write(saves / "window.txt", "open");
        MSG message;
        while (GetMessageW(&message, nullptr, 0, 0) > 0) DispatchMessageW(&message);
        write(saves / "saved.txt", "finished writing");
    }
    std::fflush(nullptr);
    return code;
}

int outside_server_program(const int argc, wchar_t** argv)
{
    std::map<std::wstring, fs::path> given;
    std::string all;
    for (int i = 1; i < argc; ++i)
    {
        const std::wstring argument(argv[i]);
        all += utils::string::convert(argument) + "\n";
        if (const auto equals = argument.find(L'='); equals != argument.npos) given[argument.substr(0, equals)] = argument.substr(equals + 1);
    }
    std::puts("=== made-up server ===");
    std::fflush(nullptr);
    if (given[L"--outside-server"] == L"read")
    {
        const auto mode = read(given[L"--game"] / "reader.txt");
        write(given[L"--content"].parent_path() / "read-with.txt", all);
        write(given[L"--content"] / "items.xml", "items");
        if (mode == "stops") return 7;
        if (mode == "waits") Sleep(30'000);
        if (mode != "half") write(given[L"--content"] / "players.zip", "players");
        return 0;
    }
    const auto progress = given[L"--progress"];
    write(progress / "seen.txt", all + "PYTHONHOME " + (GetEnvironmentVariableW(L"PYTHONHOME", nullptr, 0) ? "there" : "not there") + "\n");
    const auto mode = read(progress / "server.txt");
    if (mode == "ends") return 3;
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data)) return 90;
    const auto listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(mode == "everywhere" ? INADDR_ANY : INADDR_LOOPBACK);
    address.sin_port = htons(static_cast<u_short>(std::stoi(given[L"--port"].wstring())));
    if (bind(listener, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) || listen(listener, 8)) return 91;
    const std::string answer = mode == "error" ? "HTTP/1.1 500 No\r\n\r\n" : "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n";
    for (;;)
    {
        const auto client = accept(listener, nullptr, nullptr);
        if (client == INVALID_SOCKET) return 92;
        char request[512];
        const auto size = recv(client, request, sizeof(request), 0);
        if (size > 0) write(progress / "request.txt", std::string(request, size));
        send(client, answer.data(), static_cast<int>(answer.size()), 0);
        closesocket(client);
    }
}

namespace
{
    // A stage whose program brings a server along: this test executable once more.
    struct served_stage : stage
    {
        fs::path data = request.saves / "local-server", progress = data / "progress", content = data / "content-0.9.0";
        std::string problem = "never asked";
        bool kept{};
        outside::play_options options;

        explicit served_stage(const std::string& behaviour) : stage(behaviour)
        {
            const auto self = utils::string::path_to_utf8(request.program.filename());
            request.version = "0.9.0";
            request.server = outside::local_server{self, {"--outside-server=run", "--port={port}", "--second={port2}", "--progress={progress}", "--content={content}"},
                "/health", {"--online", "--server-port={port}"}, {"items.xml", "players.zip"}, {"--outside-server=read", "--game={game}", "--content={content}"}, {}};
            fs::create_directories(request.game);
            fs::create_directories(progress);
            options.served = [this](const std::string& found, const bool copied) { problem = found; kept = copied; };
        }

        outside::play_result play()
        {
            problem = "never asked";
            std::error_code error;
            fs::remove(progress / "seen.txt", error);
            return outside::play(request, options);
        }

        // The port the game got, or 0 when it started without a server.
        int port() const
        {
            for (const auto& line : lines("arguments.txt")) if (line.starts_with("--server-port=")) return std::stoi(line.substr(14));
            return 0;
        }
    };

    bool still_open(const int port)
    {
        WSADATA data{};
        if (WSAStartup(MAKEWORD(2, 2), &data)) return true;
        const auto s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = htons(static_cast<u_short>(port));
        const bool open = connect(s, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0;
        closesocket(s);
        WSACleanup();
        return open;
    }
}

TEST(outside_server_words_are_filled_in_once)
{
    const std::vector<std::pair<std::string_view, std::wstring>> values{{"game", L"D:\\{port} games"}, {"port", L"5"}};
    CHECK(outside::fill_in("--a={game}/x:{port}", values) == L"--a=D:\\{port} games/x:5");
    CHECK(outside::fill_in("plain", values) == L"plain");
    for (const auto* wrong : {"{later}", "{", "a}", "{game", "{{game}}", "{}"}) CHECK(!outside::fill_in(wrong, values));
}

TEST(outside_play_runs_the_server_only_beside_the_game)
{
    SetEnvironmentVariableW(L"PYTHONHOME", L"C:\\somewhere");
    served_stage game("exit 0");
    CHECK(game.play().end == outside::play_end::finished);
    SetEnvironmentVariableW(L"PYTHONHOME", nullptr);
    CHECK(game.problem.empty() && game.kept);
    const auto port = game.port();
    CHECK(port > 0 && !still_open(port));
    const auto seen = read(game.progress / "seen.txt");
    CHECK(seen.find("--port=" + std::to_string(port) + "\n") != seen.npos && seen.find("PYTHONHOME not there") != seen.npos);
    CHECK(read(game.progress / "request.txt").starts_with("GET /health HTTP/1.1\r\n"));
    CHECK(game.lines("arguments.txt").contains("--online"));
    CHECK(read(game.content / "items.xml") == "items" && read(game.content / "players.zip") == "players");
    std::size_t logs{};
    for (const auto& entry : fs::directory_iterator(game.request.logs)) logs += entry.path().filename().native().starts_with(L"server-");
    CHECK(logs == 1);

    // What was read from the player's copy is read once per version.
    write(game.content / "items.xml", "still the first one");
    CHECK(game.play().end == outside::play_end::finished && game.problem.empty() && read(game.content / "items.xml") == "still the first one");
    // A game without one gets nothing of it.
    game.request.server.reset();
    CHECK(game.play().end == outside::play_end::finished && game.problem == "never asked" && !game.lines("arguments.txt").contains("--online"));
}

TEST(outside_play_starts_the_game_without_a_server_that_fails)
{
    served_stage game("exit 0");
    const auto fails = [&](const char* expected)
    {
        const auto result = game.play();
        CHECK(result.end == outside::play_end::finished && game.problem.find(expected) != game.problem.npos);
        CHECK(!game.lines("arguments.txt").contains("--online"));
    };
    // Reading the player's copy: a wrong end, half of the files. Nothing half done stays.
    write(game.request.game / "reader.txt", "stops");
    fails("ended with code 7");
    CHECK(!fs::exists(game.content / "items.xml"));
    write(game.request.game / "reader.txt", "half");
    fails("gave no players.zip");
    for (const auto& entry : fs::directory_iterator(game.data)) CHECK(!entry.path().filename().native().starts_with(L".new"));
    write(game.request.game / "reader.txt", "");
    // From a disc image, when the list has no way for it.
    fs::remove_all(game.content);
    game.request.image = true;
    fails(outside::needs_folder.data());
    game.request.image = false;

    write(game.progress / "server.txt", "ends");
    fails("ended by itself");
    CHECK(read(game.progress / "server.txt") == "ends");
    write(game.progress / "server.txt", "");
    auto& arguments = game.request.server->arguments;
    arguments.push_back("{later}");
    fails("doesn't know");
    arguments.pop_back();
    game.request.server->program = "not-there.exe";
    fails("isn't in the package");
}

TEST(outside_server_and_game_stay_off_when_a_file_appears_beside_the_program)
{
    served_stage game("exit 0");
    int asked = 0;
    game.options.untouched = [&] { return ++asked == 0; }; // the reader left something
    CHECK(game.play().end == outside::play_end::extra && game.problem.find("left a file beside the program") != std::string::npos);
    CHECK(!fs::exists(game.progress / "seen.txt") && !fs::exists(game.request.saves / "arguments.txt"));
    // Content is there now, so nothing is read; the server itself left something.
    asked = 0;
    CHECK(game.play().end == outside::play_end::extra && asked == 1 && !fs::exists(game.request.saves / "arguments.txt"));
    game.options.untouched = [] { return true; };
    CHECK(game.play().end == outside::play_end::finished && game.problem.empty() && fs::exists(game.request.saves / "arguments.txt"));
}

TEST(outside_server_reads_a_disc_image_only_with_the_launchers_own_reader)
{
    served_stage game("exit 0");
    game.request.image = true;
    game.request.server->from_image = {"{read_image}", "--game={game}", "--content={content}"};
    CHECK(game.play().end == outside::play_end::finished && game.problem == outside::needs_folder); // a game without one
    game.request.read_image = L"--outside-server=read";
    CHECK(game.play().end == outside::play_end::finished && game.problem.empty());
    CHECK(read(game.content / "items.xml") == "items");
    CHECK(read(game.data / "read-with.txt").starts_with("-c\n--outside-server=read\n--game="));

    // What Show 15's server gets: the author's reader without its search for a key, and nothing the list could change.
    const auto* known = outside::known_game("show15");
    CHECK(known && std::wstring_view(known->read_image).find(L"_extract_from_iso(sys.argv[1], None, sys.argv[2])") != std::wstring_view::npos);
}

TEST(outside_server_has_to_answer_from_this_pc_only)
{
    served_stage game("exit 0");
    outside::server_request request{*game.request.server, "0.9.0", game.request.program.parent_path(), game.request.game, false, game.data, game.root / "server.log"};
    request.start_wait = std::chrono::milliseconds(1500);
    for (const auto* mode : {"everywhere", "error"})
    {
        write(game.progress / "server.txt", mode);
        outside::running_server server;
        CHECK(server.start(request, {}) == "it didn't answer in time" && server.game_arguments().empty());
    }
    write(game.progress / "server.txt", "");
    int port{};
    {
        outside::running_server server;
        CHECK(server.start(request, {}).empty() && server.game_arguments().size() == 2);
        port = std::stoi(server.game_arguments()[1].substr(14));
        CHECK(still_open(port));
    }
    CHECK(!still_open(port)); // gone with its object
}

TEST(outside_play_stops_while_the_server_is_prepared)
{
    served_stage game("exit 0");
    write(game.request.game / "reader.txt", "waits");
    const auto start = std::chrono::steady_clock::now();
    game.options.stop = [&] { return std::chrono::steady_clock::now() - start > std::chrono::milliseconds(700); };
    CHECK(game.play().end == outside::play_end::stopped && game.problem == "never asked");
    CHECK(!fs::exists(game.request.saves / "arguments.txt") && std::chrono::steady_clock::now() - start < std::chrono::seconds(15));
}

TEST(outside_server_progress_is_copied_and_never_changed)
{
    const stage game("exit 0");
    const auto progress = game.root / L"progress \u00fc", copies = game.root / "copies";
    const auto made = [&]
    {
        std::vector<fs::path> result;
        for (const auto& entry : fs::directory_iterator(copies)) result.push_back(entry.path());
        std::ranges::sort(result);
        return result;
    };
    fs::create_directories(progress / "deeper");
    CHECK(outside::keep_progress(progress, copies) && !fs::exists(copies)); // nothing there yet
    write(progress / "player.json", "one");
    write(progress / "deeper" / "logo.bin", std::string("\0\1", 2));
    CHECK(outside::keep_progress(progress, copies) && made().size() == 1);
    CHECK(read(made()[0] / "player.json") == "one" && read(made()[0] / "deeper" / "logo.bin") == std::string("\0\1", 2));
    CHECK(outside::keep_progress(progress, copies) && made().size() == 1); // nothing new
    for (int i = 0; i < 6; ++i)
    {
        write(progress / "player.json", "number " + std::to_string(i));
        Sleep(5);
        CHECK(outside::keep_progress(progress, copies));
    }
    CHECK(made().size() == 5 && read(made().back() / "player.json") == "number 5" && read(made().front() / "player.json") == "number 1");
    // Something else in the folder of the copies stays, and a file that can't be read makes no copy.
    write(copies / "notes.txt", "mine");
    write(progress / "player.json", "seven");
    {
        const show23::input_paths::handle other(CreateFileW((progress / "player.json").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr));
        CHECK(other && !outside::keep_progress(progress, copies));
    }
    CHECK(made().size() == 6 && read(copies / "notes.txt") == "mine" && read(progress / "player.json") == "seven");
}

TEST(outside_server_progress_copies_reach_back_over_days_not_only_starts)
{
    const stage game("exit 0");
    const auto progress = game.root / "progress", copies = game.root / "copies";
    fs::create_directories(progress);
    const auto copy = [&](const char* name) { fs::create_directories(copies / name); write(copies / name / "player.json", name); };
    // Seven days with two copies each, and one from a clock that was ahead.
    for (const auto* name : {"20200101-100000-000", "20200101-110000-000", "20200102-100000-000", "20200102-110000-000", "20200103-100000-000",
                             "20200103-110000-000", "20200104-100000-000", "20200104-110000-000", "20200105-100000-000", "20200105-110000-000",
                             "20200106-100000-000", "20200106-110000-000", "20200107-100000-000", "20200107-110000-000", "20990101-100000-000"}) copy(name);
    for (int i = 0; i < 8; ++i)
    {
        write(progress / "player.json", "start " + std::to_string(i));
        Sleep(5);
        CHECK(outside::keep_progress(progress, copies));
    }
    std::vector<std::string> left;
    for (const auto& entry : fs::directory_iterator(copies)) left.push_back(entry.path().filename().string());
    std::ranges::sort(left);
    // The one ahead of time, four of today's (five newest), and the last of five earlier days: seven days in all.
    CHECK(left.size() == 10);
    const std::vector<std::string> earlier{"20200103-110000-000", "20200104-110000-000", "20200105-110000-000",
                                           "20200106-110000-000", "20200107-110000-000"};
    CHECK(std::ranges::equal(std::span(left).first(5), earlier));
    CHECK(left.back() == "20990101-100000-000" && read(copies / left[8] / "player.json") == "start 7");
}

TEST(outside_server_progress_copy_survives_a_clock_that_was_ahead)
{
    const stage game("exit 0");
    const auto progress = game.root / "progress", copies = game.root / "copies";
    fs::create_directories(progress);
    for (int day = 10; day < 20; ++day)
    {
        const auto name = "209901" + std::to_string(day) + "-100000-000";
        fs::create_directories(copies / name);
        write(copies / name / "player.json", name);
    }
    write(progress / "player.json", "now");
    CHECK(outside::keep_progress(progress, copies));
    CHECK(std::ranges::any_of(fs::directory_iterator(copies), [](const auto& entry) { return read(entry.path() / "player.json") == "now"; }));
}

TEST(outside_play_passes_exact_paths_and_keeps_other_variables_out)
{
    for (const auto* name : {L"PS3_ISO_DKEY", L"PS3RECOMP_ANISO", L"mlb16_depth_of_field", L"RECOMPLAUNCHER_DATA", L"EDGE_HLE"})
        SetEnvironmentVariableW(name, L"inherited");
    SetEnvironmentVariableW(L"OUTSIDE_TEST_KEPT", L"kept");
    const stage game("exit 0");
    bool started{};
    const auto result = outside::play(game.request, {.started = [&] { started = true; }});
    for (const auto* name : {L"PS3_ISO_DKEY", L"PS3RECOMP_ANISO", L"mlb16_depth_of_field", L"RECOMPLAUNCHER_DATA", L"EDGE_HLE", L"OUTSIDE_TEST_KEPT"})
        SetEnvironmentVariableW(name, nullptr);
    CHECK(started && result.end == outside::play_end::finished && result.code == 0);
    const auto given = game.lines("arguments.txt");
    CHECK(given.contains("--game=" + utils::string::path_to_utf8(game.request.game)));
    CHECK(given.contains("--eboot=" + utils::string::path_to_utf8(game.request.eboot)));
    CHECK(given.contains("--data=" + utils::string::path_to_utf8(game.request.saves)));
    const auto variables = game.lines("environment.txt");
    CHECK(std::ranges::none_of(variables, [](const std::string& line) { return line.ends_with("=inherited"); }));
    CHECK(variables.contains("OUTSIDE_TEST_KEPT=kept"));
    CHECK(variables.contains("RSX_SHADER_CACHE_DIR=" + utils::string::path_to_utf8(game.request.cache / "shaders")));
    CHECK(fs::exists(game.request.saves / "beside.txt")); // the working folder is the saves folder
    CHECK(read(result.log).find("=== made-up program ===") != std::string::npos);
}

TEST(outside_play_names_what_the_exit_code_means)
{
    using outside::play_end;
    for (const auto& [behaviour, end] : std::vector<std::pair<std::string, play_end>>{
        {"exit 0", play_end::finished}, {"error 1", play_end::memory}, {"error 2", play_end::eboot}, {"error 3", play_end::copy},
        {"exit 2", play_end::unexpected}, {"exit 3", play_end::unexpected}, {"error 7", play_end::unexpected}})
    {
        const stage game(behaviour);
        CHECK(outside::play(game.request, {}).end == end);
    }
    stage missing("exit 0");
    missing.request.program = missing.root / "missing.exe";
    CHECK(outside::play(missing.request, {}).end == play_end::files);
    stage not_a_program("exit 0");
    not_a_program.request.program = not_a_program.root / "text.exe";
    write(not_a_program.request.program, "this is not a program");
    CHECK(outside::play(not_a_program.request, {}).end == play_end::launch);
}

TEST(outside_play_asks_the_program_to_close_before_ending_it)
{
    const stage game("window 0");
    const auto result = outside::play(game.request, {.stop = [&] { return fs::exists(game.request.saves / "window.txt"); }});
    CHECK(result.end == outside::play_end::stopped);
    CHECK(read(game.request.saves / "saved.txt") == "finished writing");

    const stage silent("wait 0");
    const auto begin = GetTickCount64();
    CHECK(outside::play(silent.request, {.stop = [&] { return fs::exists(silent.request.saves / "arguments.txt"); }}).end == outside::play_end::stopped);
    CHECK(GetTickCount64() - begin < 15'000);
}

TEST(outside_play_keeps_the_newest_logs_only)
{
    const stage game("exit 0");
    fs::create_directories(game.request.logs);
    for (int day = 10; day < 20; ++day) write(game.request.logs / std::format("play-202612{}-000000-1-1.log", day), "old");
    write(game.request.logs / "notes.txt", "not ours");
    const auto result = outside::play(game.request, {});
    // Two starts in the same second have a log each.
    const auto again = outside::play(game.request, {});
    CHECK(result.end == outside::play_end::finished && again.end == outside::play_end::finished && result.log != again.log);
    std::size_t logs{};
    for (const auto& entry : fs::directory_iterator(game.request.logs)) logs += entry.path().extension() == ".log";
    CHECK(logs == 5 && fs::exists(result.log) && fs::exists(game.request.logs / "notes.txt"));
    CHECK(!fs::exists(game.request.logs / "play-20261210-000000-1-1.log") && fs::exists(game.request.logs / "play-20261219-000000-1-1.log"));
}

TEST(outside_play_settings_become_fixed_arguments)
{
    outside::play_request request;
    request.has_frame_limit = true;
    auto& settings = request.settings;
    auto given = outside::arguments(request);
    CHECK(has(given, L"--windowed") && has(given, L"--resolution=1080p") && given.size() == 5);
    CHECK(outside::set_choice(settings, "window", "fullscreen") && outside::set_choice(settings, "resolution", "4k"));
    CHECK(outside::set_choice(settings, "vsync", "off") && outside::set_choice(settings, "filtering", "16"));
    CHECK(outside::set_choice(settings, "fastGeometry", "off"));
    given = outside::arguments(request);
    CHECK(has(given, L"--fullscreen") && has(given, L"--resolution=4k") && has(given, L"--vsync=off") && has(given, L"--flip-pacing=adaptive"));
    CHECK(has(given, L"--aniso=16") && has(given, L"--edge-hle=off") && !has(given, L"--unlock-fps"));
    CHECK(outside::set_choice(settings, "frameLimit", "off"));
    given = outside::arguments(request);
    CHECK(has(given, L"--unlock-fps") && !has(given, L"--vsync=off"));
    // A program without the option never gets it.
    request.has_frame_limit = false;
    given = outside::arguments(request);
    CHECK(!has(given, L"--unlock-fps") && has(given, L"--vsync=off") && !has(given, L"--flip-pacing=adaptive"));

    for (const auto& [name, value] : std::vector<std::pair<std::string, std::string>>{
        {"resolution", "8k"}, {"resolution", ""}, {"window", "--game=x"}, {"other", "on"}, {"vsync", "on --unlock-fps"}})
        CHECK(!outside::set_choice(settings, name, value));
    CHECK(settings.resolution == "4k" && settings.window == "fullscreen");
}

TEST(outside_logs_never_show_a_value_shaped_like_a_key)
{
    const std::string digits(32, 'a');
    CHECK(support::hide_key_values("key=" + digits + "\nnext") == "key=[hidden value]\nnext");
    CHECK(support::hide_key_values("[launcher] key 0x" + digits + ".") == "[launcher] key [hidden value]." && support::hide_key_values("0X" + digits) == "[hidden value]");
    for (const char separator : {' ', ':', '-', ','})
    {
        std::string bytes;
        for (int i = 0; i < 16; ++i) bytes += (i ? std::string(1, separator) : std::string{}) + "A" + std::string(1, static_cast<char>('0' + i % 10));
        CHECK(support::hide_key_values("[launcher] <" + bytes + ">\n") == "[launcher] <[hidden value]>\n" && support::hide_key_values(bytes) == "[hidden value]");
        // Fifteen of them, a time or a date are something else.
        CHECK(support::hide_key_values(bytes.substr(3)) == bytes.substr(3));
    }
    for (const auto* harmless : {"12:34:56", "2026-12-26 15:20:33", "at 0A", "0x7FF6A0B1C2D3", ""}) CHECK(support::hide_key_values(harmless) == harmless);
    CHECK(support::hide_key_values("\"" + std::string(16, '0') + std::string(16, 'F') + "\"") == "\"[hidden value]\"");
    // Longer hashes, shorter numbers and words stay readable.
    for (const auto& text : {std::string(64, 'a'), std::string(31, 'a'), std::string(33, 'a'), std::string(32, 'g'), std::string("0x0A8A0 frame 12")})
        CHECK(support::hide_key_values(text) == text);
}

TEST(outside_play_sees_how_far_the_first_start_has_copied)
{
    const stage game("exit 0");
    const auto folder = game.request.game, saves = game.request.saves;
    const auto look = [&] { return outside::look_at_game_data(folder, saves, "TEST00016"); };
    constexpr std::uint64_t spare = 1ull << 30; // always there, for the saves
    CHECK(look().total == 0 && !look().copying && look().needed() == spare);

    const auto source = folder / "PS3_GAME" / "USRDIR", target = saves / "dev_hdd0" / "game" / "TEST00016_R" / "USRDIR";
    fs::create_directories(source);
    write(source / "MLBPS3_GD.WAD", std::string(4000, 'g'));
    write(source / "MLBPS3_EXT.WAD", std::string(6000, 'e'));
    CHECK(look().total == 10000 && look().done == 0 && !look().copying && look().needed() == 10000 + spare);

    fs::create_directories(target);
    {
        // The game has the file open for writing while the launcher looks.
        const show23::input_paths::handle busy(CreateFileW((target / "MLBPS3_GD.WAD").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr));
        DWORD written{};
        CHECK(busy && WriteFile(busy.get(), std::string(1500, 'g').data(), 1500, &written, nullptr));
        CHECK(look().copying && look().done == 1500 && look().needed() == 8500 + spare);
    }
    write(target / "MLBPS3_GD.WAD", std::string(4000, 'g'));
    CHECK(!look().copying && look().done == 4000);
    write(target / "MLBPS3_EXT.WAD", std::string(6001, 'e')); // another size: the program copies it again
    CHECK(!look().copying && look().done == 4000);
    write(target / "MLBPS3_EXT.WAD", std::string(6000, 'e'));
    CHECK(look().missing() == 0 && look().needed() == spare);
}

TEST(outside_play_keeps_the_programs_folders_in_the_saves_with_a_disc_image)
{
    stage game("exit 0");
    const auto root = [&]() -> std::wstring
    {
        for (const auto& [name, value] : outside::environment(game.request)) if (name == L"PS3_VFS_ROOT") return value;
        return L"none";
    };
    CHECK(root() == L"none");
    game.request.image = true;
    CHECK(root() == L"vfs"); // the working folder is the saves folder
    // None of the looks into a game folder finds anything beside or in an image.
    write(game.root / "example.iso", "image");
    CHECK(!outside::will_add_files(game.root / "example.iso") && outside::look_at_game_data(game.root / "example.iso", game.request.saves, "TEST00016").missing() == 0);
}

TEST(outside_play_knows_whether_the_program_will_add_files_to_the_game_folder)
{
    const stage game("exit 0");
    const auto folder = game.root / L"game with \u00fcnicode", source = folder / "PS3_GAME" / "USRDIR";
    CHECK(!outside::will_add_files(folder)); // nothing there that it would unpack
    fs::create_directories(source);
    write(source / "SPECIALWAD.SDAT", "archive");
    write(source / "SPECIALWADHDR.SDAT", "table");
    CHECK(outside::will_add_files(folder));
    write(source / "SPECIALWAD.SDAT.dec", "unpacked");
    CHECK(outside::will_add_files(folder)); // one is still missing
    write(source / "SPECIALWADHDR.SDAT.dec", "unpacked");
    CHECK(!outside::will_add_files(folder));
}

TEST(outside_play_starts_nothing_with_a_library_in_the_saves_folder)
{
    using outside::play_end;
    const stage game("exit 0");
    const auto started = [&]
    {
        std::error_code error;
        fs::remove(game.request.saves / "arguments.txt", error);
        const auto result = outside::play(game.request, {});
        CHECK(fs::exists(game.request.saves / "arguments.txt") == (result.end == play_end::finished));
        return result;
    };
    // What the program itself leaves there is no problem, and neither is a library deeper down.
    write(game.request.saves / "save.dat", "progress");
    write(game.request.saves / "empty.bin", "");
    fs::create_directories(game.request.saves / "dev_hdd0");
    write(game.request.saves / "dev_hdd0" / "version.dll", "not in the search");
    CHECK(started().end == play_end::finished);

    for (const auto& [name, text] : std::vector<std::pair<std::string, std::string>>{
        {"version.dll", "x"}, {"DXGI.DLL", ""}, {"game.exe.local", "x"}, {"notes.txt", "MZ and so on"}, {"library", "MZ"}})
    {
        write(game.request.saves / name, text);
        const auto result = started();
        CHECK(result.end == play_end::library && result.found == name);
        fs::remove(game.request.saves / name);
    }
    CHECK(started().end == play_end::finished);

    // A save that something else holds open could be a library, so nothing starts. But it isn't called one.
    {
        const show23::input_paths::handle other(CreateFileW((game.request.saves / "save.dat").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL, nullptr));
        CHECK(static_cast<bool>(other));
        auto result = started();
        CHECK(result.end == play_end::savesBusy && result.found == "save.dat");
        // A real find is named first, also when it comes later in the folder.
        write(game.request.saves / "version.dll", "x");
        result = started();
        CHECK(result.end == play_end::library && result.found == "version.dll");
        fs::remove(game.request.saves / "version.dll");
    }
    CHECK(started().end == play_end::finished);
}
