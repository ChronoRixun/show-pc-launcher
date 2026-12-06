#include "std_include.hpp"
#include <WinSock2.h>

#include "play_session_tests.hpp"
#include "games/game.hpp"
#include "show23/card_import.hpp"
#include "show23/play_session.hpp"
#include "test.hpp"

#include <WS2tcpip.h>
#include <utils/finally.hpp>
#include <utils/string.hpp>
#include <utils/test_instance.hpp>
#include <atomic>
#include <fstream>
#include <iterator>
#include <thread>
#include <utility>

#pragma comment(lib, "ws2_32.lib")

namespace
{
    using namespace show23;

    struct local_listener
    {
        SOCKET socket_ = INVALID_SOCKET;
        std::uint16_t port{};

        bool open(std::uint16_t desired = 0, std::uint32_t host = htonl(INADDR_LOOPBACK))
        {
            socket_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_addr.s_addr = host;
            address.sin_port = htons(desired);
            int size = sizeof(address);
            if (socket_ == INVALID_SOCKET || bind(socket_, reinterpret_cast<const sockaddr*>(&address), size) != 0 ||
                listen(socket_, SOMAXCONN) != 0 ||
                getsockname(socket_, reinterpret_cast<sockaddr*>(&address), &size) != 0) return false;
            port = ntohs(address.sin_port);
            return true;
        }

        ~local_listener() { if (socket_ != INVALID_SOCKET) closesocket(socket_); }
    };

    void write(const fs::path& path, std::string_view text)
    {
        fs::create_directories(path.parent_path());
        std::ofstream stream(path, std::ios::binary);
        if (!stream.write(text.data(), static_cast<std::streamsize>(text.size())))
            throw std::runtime_error("Could not write play test fixture");
    }

    const auto cache_key = "v1-" + std::string(64, 'a') + "-" + std::string(16, 'b');

    std::uint32_t loopback(const games::game_descriptor& game)
    {
        in_addr address{};
        if (inet_pton(AF_INET, game.server_host, &address) != 1)
            throw std::runtime_error("Could not read fixture loopback address");
        return address.s_addr;
    }

    std::wstring environment(const wchar_t* name)
    {
        const auto size = GetEnvironmentVariableW(name, nullptr, 0);
        if (!size) return {};
        std::wstring value(size, L'\0');
        value.resize(GetEnvironmentVariableW(name, value.data(), size));
        return value;
    }

    constexpr auto manifest_contents = "BBMODS1\nF\tFRONTEND/STATS/ROSTER.DAT\tpack/roster.dat\n";

    void record_manifest_environment(const fs::path& output)
    {
        const auto block = GetEnvironmentStringsW();
        if (!block) throw std::runtime_error("Could not read play child environment");
        const auto release = utils::finally([&] { FreeEnvironmentStringsW(block); });
        for (auto current = block; *current;)
        {
            const std::wstring_view entry(current);
            if (entry.starts_with(L"BB_MODS_MANIFEST="))
            {
                write(output, utils::string::convert(std::wstring(entry)));
                return;
            }
            current += entry.size() + 1;
        }
        write(output, "absent");
    }

    std::string read(const fs::path& path)
    {
        std::ifstream stream(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(stream), {}};
    }

    bool blocked_by_pin(const fs::path& path, DWORD access)
    {
        const input_paths::handle attempt(CreateFileW(path.c_str(), access,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
        return !attempt && GetLastError() == ERROR_SHARING_VIOLATION;
    }

    struct play_fixture
    {
        const games::game_descriptor& game;
        fs::path root;
        play_request request;
        play_options options;
        WSADATA network{};

        explicit play_fixture(const games::game_descriptor& game = games::show23) : game(game)
        {
            static unsigned serial{};
            root = fs::current_path() / "build" / ("play fixture " + std::to_string(GetCurrentProcessId()) +
                " " + std::to_string(GetTickCount64()) + " " + std::to_string(++serial));
            request.install = root / "install path";
            request.server_version = "0.2.1";
            request.base = root / "base path";
            request.server = root / "server directory" / "olserver.py";
            request.python = request.server.parent_path() / "fake-server.exe";
            request.engine = root / "engine directory";
            request.player_name = "Local Batter";
            request.display_resolution = *find_resolution("720p");
            request.fullscreen = true;
            write(request.engine / "prepare.py", "fixture");
            write(request.engine / "bbport.ini", "default config");
            write(request.engine / "input.ini", "default input");
            fs::create_directories(request.install / "data/logs");
            fs::create_directories(request.install / "manifests");
            fs::create_directories(request.install / "data/profiles/default/server");
            write(request.base / "eboot.bin", "fixture");
            write(request.server, "fixture");
            wchar_t path[MAX_PATH]{};
            if (!GetModuleFileNameW(nullptr, path, MAX_PATH)) throw std::runtime_error("Could not locate test executable");
            fs::copy_file(path, request.python);
            fs::copy_file(path, request.engine / "bb-probe.exe");
            if (WSAStartup(MAKEWORD(2, 2), &network)) throw std::runtime_error("Could not initialize fixture sockets");
            const auto choose_ports = [&]
            {
                local_listener first, second;
                const auto host = loopback(game);
                if (!first.open(0, host) || !second.open(0, host)) throw std::runtime_error("Could not reserve fixture ports");
                return std::array{first.port, second.port};
            };
            options.ports = choose_ports();
            options.ready_timeout = std::chrono::seconds(3);
        }

        ~play_fixture()
        {
            WSACleanup();
            std::error_code ignored;
            fs::remove_all(root, ignored);
        }

        void modes(std::string_view server, std::string_view engine, std::string_view prepare = "success")
        {
            const auto p1 = std::to_string(options.ports[0]), p2 = std::to_string(options.ports[1]);
            write(request.install / "test-modes", std::string(server) + "\n" + std::string(engine) + "\n" + p1 + "\n" + p2 +
                "\n" + std::string(prepare) + "\n" + game.key);
        }

        fs::path profile() const { return request.install / "data/profiles/default"; }
        fs::path ca() const { return profile() / "server/ca.pem"; }
        fs::path mods() const { return request.install / "data/mods"; }

        void enable_overlay()
        {
            write(mods() / "pack/roster.dat", "fixture roster");
            request.mod_manifest = manifest_contents;
        }

        fs::path check_pinned_manifest() const
        {
            for (const auto& entry : fs::directory_iterator(mods()))
            {
                if (!entry.path().filename().native().starts_with(L".overlay-")) continue;
                CHECK(read(entry.path()) == manifest_contents);
                CHECK(blocked_by_pin(entry.path(), GENERIC_WRITE));
                CHECK(blocked_by_pin(entry.path(), DELETE));
                return entry.path().lexically_normal().make_preferred();
            }
            CHECK(false && "Play did not write a manifest");
            return {};
        }

        DWORD pid(const char* name) const
        {
            DWORD value{};
            std::ifstream(profile() / name) >> value;
            return value;
        }

        bool terminated(const char* name) const
        {
            const DWORD value = pid(name);
            if (!value) return false;
            const HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, value);
            if (!process) return GetLastError() == ERROR_INVALID_PARAMETER;
            const auto dead = WaitForSingleObject(process, 0) == WAIT_OBJECT_0;
            CloseHandle(process);
            return dead;
        }
    };
}

std::optional<int> fake_play_child(const std::span<wchar_t*> args)
{
    const auto image = fs::path(args.front());
    const bool python = image.filename() == "fake-server.exe";
    const bool engine = image.filename() == "bb-probe.exe";
    if (!python && !engine) return std::nullopt;
    const bool prepare = python && args.size() == 9;
    if ((python && !prepare && args.size() != 5) || (engine && args.size() != 12)) return 90;

    const auto cwd = fs::current_path();
    const auto install = python ? fs::path(args[prepare ? 6 : 4]) : image.parent_path().parent_path() / "install path";
    const auto profile = install / "data/profiles/default";
    const auto native = profile / "engine";
    const auto base = install.parent_path() / "base path";
    const auto expected_ca = profile / "server/ca.pem";
    const auto is = [&](std::size_t n, std::wstring_view expected) { return std::wstring_view(args[n]) == expected; };
    std::string server_mode, engine_mode, prepare_mode, game_key;
    std::uint16_t port_a{}, port_b{};
    if (!(std::ifstream(install / "test-modes") >> server_mode >> engine_mode >> port_a >> port_b >> prepare_mode >> game_key))
        return 92;
    const bool show24 = game_key == "show24";
    const auto& game = show24 ? games::show24 : games::show23;
    const auto cache = install / game.engine_cache / cache_key;

    if (prepare)
    {
        if (!is(1, L"-B") || !is(2, L"-X") || !is(3, L"utf8") || !is(4, L"-u") ||
            !is(7, L"--launcher-result") || !fs::equivalent(fs::path(args[5]), cwd / "prepare.py") ||
            !fs::equivalent(cwd, install.parent_path() / "engine directory")) return 91;
        write(profile / "prepare-pid", std::to_string(GetCurrentProcessId()));
        if (prepare_mode == "hang") Sleep(INFINITE);
        if (prepare_mode == "bad") { std::fputs("Fixture preparation failed\n", stderr); return 19; }
        write(cache / "boot-linked.bin", "prepared boot");
        write(cache / "content.bin", "prepared content");
        write(args[8], prepare_mode == "invalid" ? "..\\outside" : cache_key);
        return 0;
    }
    if (engine)
    {
        if (!is(2, L"--content-profile") || !is(4, L"--app0") || !is(6, L"--user") || !is(8, L"--timeout") ||
            !is(9, L"0") || !is(10, show24 ? L"--local-service-ca" : L"--show23-local-ca") ||
            !fs::equivalent(cwd, image.parent_path()) ||
            !fs::equivalent(fs::path(args[1]), cache / "boot-linked.bin") ||
            !fs::equivalent(fs::path(args[3]), cache / "content.bin") || !fs::equivalent(fs::path(args[5]), base) ||
            !fs::equivalent(fs::path(args[7]), native / "user") || !fs::equivalent(fs::path(args[11]), expected_ca))
            return 91;
        if (environment(L"SystemDrive").empty() || environment(L"SystemRoot").empty() ||
            environment(L"BB_FULLSCREEN") != (engine_mode == "windowed" ? L"0" : L"1") ||
            environment(L"BB_WINDOW_SIZE") != L"1280x720" || environment(L"BB_USER_NAME") != L"Local Batter" ||
            (!show24 && environment(L"BB_PRESENT_MODE") != L"Mailbox") || environment(L"BB_READBACK_TARGETS") != L"256x512" ||
            fs::path(environment(L"BB_CONFIG")) != native / "bbport.ini" ||
            fs::path(environment(L"BB_INPUT_CONFIG")) != native / "input.ini" ||
            fs::path(environment(L"BB_GPU_USER_DIR")) != native / "user") return 96;
        write(profile / "engine-pid", std::to_string(GetCurrentProcessId()));
        record_manifest_environment(profile / "engine-overlay");
        if (engine_mode == "hang") Sleep(INFINITE);
        if (engine_mode == "bad")
        {
            for (int line = 1; line <= 25; ++line) std::printf("diagnostic line %02d\n", line);
            std::fflush(stdout);
            std::fputs("Wrong executable\n", stderr);
            return 12;
        }
        return 0;
    }
    if (!is(3, L"--install") || !fs::equivalent(cwd, image.parent_path()) ||
        !fs::equivalent(fs::path(args[1]), cwd / "olserver.py")) return 91;
    if (is(2, L"gen-certs"))
    {
        if (server_mode == "no-cert") { std::fputs("Fixture could not create certificate\n", stderr); return 11; }
        write(expected_ca, "fixture certificate");
        return 0;
    }
    if (!is(2, L"run")) return 93;
    if (show24 && (environment(L"SHOW24_BUILD") != L"0100" || !environment(L"SHOW24_ROSTER_FIXTURE").empty()))
        return 96;
    write(profile / "server-pid", std::to_string(GetCurrentProcessId()));
    record_manifest_environment(profile / "server-overlay");
    if (server_mode == "exit") { std::fputs("Fixture startup failed\n", stderr); return 17; }
    if (server_mode == "hang") Sleep(INFINITE);
    WSADATA network{};
    if (WSAStartup(MAKEWORD(2, 2), &network)) return 94;
    local_listener first, second;
    const auto host = loopback(game);
    if (!first.open(port_a, host) || !second.open(port_b, host)) return 95;
    Sleep(INFINITE);
    return 0;
}

TEST(play_generates_the_ca_uses_exact_arguments_and_stops_server_after_success)
{
    play_fixture f;
    f.modes("listen", "success");
    std::vector<play_phase> phases;
    f.options.phase = [&](auto phase) { phases.push_back(phase); };
    const auto result = run_play(f.request, f.options);
    CHECK(result.message == std::string_view("finished"));
    CHECK(fs::exists(f.ca()));
    std::string floor;
    std::ifstream(f.request.install / "manifests/server-state-version.txt") >> floor;
    CHECK(floor == f.request.server_version);
    CHECK(f.terminated("server-pid"));
    CHECK(f.terminated("engine-pid"));
    CHECK(f.terminated("prepare-pid"));
    CHECK(std::ranges::find(phases, play_phase::preparing) != phases.end());
    CHECK(std::ranges::find(phases, play_phase::certificates) != phases.end());
    CHECK(std::ranges::find(phases, play_phase::playing) != phases.end());
}

TEST(play_reports_certificate_generation_failure_with_diagnostics)
{
    play_fixture f;
    f.modes("no-cert", "success");
    const auto result = run_play(f.request, f.options);
    CHECK(result.message == std::string_view("certExit") && result.number == 11);
    CHECK(result.log.find("could not create certificate") != std::string::npos);
    CHECK(!f.pid("server-pid") && !f.pid("engine-pid"));
}

TEST(play_refuses_a_named_port_before_starting_children)
{
    play_fixture f;
    local_listener other;
    CHECK(other.open(f.options.ports[1]));
    const auto result = run_play(f.request, f.options);
    CHECK(result.message == std::string_view("port") && result.number == f.options.ports[1]);
    CHECK(!fs::exists(f.ca()) && !f.pid("server-pid"));
}

TEST(play_handles_early_server_exit_and_preserves_output)
{
    play_fixture f;
    f.modes("exit", "success");
    f.enable_overlay();
    fs::path manifest;
    f.options.phase = [&](auto phase)
    {
        if (phase == play_phase::server) manifest = f.check_pinned_manifest();
    };
    const auto result = run_play(f.request, f.options);
    CHECK(result.message == std::string_view("serverExit") && result.number == 17);
    CHECK(result.log.find("startup failed") != std::string::npos);
    CHECK(!f.pid("engine-pid"));
    CHECK(f.terminated("server-pid"));
    CHECK(!manifest.empty() && !fs::exists(manifest));
}

TEST(play_times_out_and_stops_an_unready_server)
{
    play_fixture f;
    f.modes("hang", "success");
    write(f.ca(), "existing certificate");
    f.options.ready_timeout = std::chrono::milliseconds(600);
    const auto result = run_play(f.request, f.options);
    CHECK(result.message == std::string_view("serverTimeout"));
    CHECK(f.terminated("server-pid"));
    CHECK(!f.pid("engine-pid"));
}

TEST(play_includes_only_the_last_twenty_log_lines_for_a_fast_failure)
{
    play_fixture f;
    f.modes("listen", "bad");
    const auto result = run_play(f.request, f.options);
    CHECK(result.message == std::string_view("engineExit") && result.number == 12);
    CHECK(result.log.find("Wrong executable") != std::string::npos);
    CHECK(result.log.find("diagnostic line 07") != std::string::npos);
    CHECK(result.log.find("diagnostic line 06") == std::string::npos);
    CHECK(f.terminated("server-pid"));
}

TEST(play_stop_ends_both_live_processes)
{
    play_fixture f;
    f.modes("listen", "hang");
    f.enable_overlay();
    const auto limit = GetTickCount64() + 5000;
    f.options.stop = [&] { return fs::exists(f.profile() / "engine-overlay") || GetTickCount64() >= limit; };
    fs::path manifest;
    f.options.phase = [&](auto phase)
    {
        if (phase != play_phase::stopping) return;
        CHECK(f.pid("engine-pid") && !f.terminated("engine-pid"));
        CHECK(f.pid("server-pid") && !f.terminated("server-pid"));
        manifest = f.check_pinned_manifest();
    };
    const auto result = run_play(f.request, f.options);
    CHECK(result.message == std::string_view("stopped"));
    CHECK(f.terminated("server-pid") && f.terminated("engine-pid"));
    CHECK(!manifest.empty() && !fs::exists(manifest));
}

TEST(play_shares_the_pinned_overlay_until_the_server_stops_after_the_engine)
{
    play_fixture f;
    f.modes("listen", "success");
    f.enable_overlay();
    fs::path manifest;
    f.options.phase = [&](auto phase)
    {
        if (phase != play_phase::stopping) return;
        CHECK(f.terminated("engine-pid"));
        CHECK(f.pid("server-pid") && !f.terminated("server-pid"));
        manifest = f.check_pinned_manifest();
        CHECK(manifest.is_absolute());
        const auto expected = "BB_MODS_MANIFEST=" + utils::string::convert(manifest.native());
        CHECK(read(f.profile() / "engine-overlay") == expected);
        CHECK(read(f.profile() / "server-overlay") == expected);
    };
    const auto result = run_play(f.request, f.options);
    CHECK(result.message == std::string_view("finished"));
    CHECK(f.terminated("server-pid"));
    CHECK(!manifest.empty() && !fs::exists(manifest));
}

TEST(play_clears_an_inherited_overlay_when_no_packs_apply)
{
    play_fixture f;
    f.modes("listen", "success");
    const auto previous = environment(L"BB_MODS_MANIFEST");
    const auto restore = utils::finally([&]
    {
        SetEnvironmentVariableW(L"BB_MODS_MANIFEST", previous.empty() ? nullptr : previous.c_str());
    });
    CHECK(SetEnvironmentVariableW(L"BB_MODS_MANIFEST", L"C:\\stale-overlay.txt"));
    const auto result = run_play(f.request, f.options);
    CHECK(result.message == std::string_view("finished"));
    CHECK(read(f.profile() / "server-overlay") == "BB_MODS_MANIFEST=");
    CHECK(read(f.profile() / "engine-overlay") == "absent");
    CHECK(!fs::exists(f.mods()));
}

TEST(show24_play_shares_the_pinned_overlay_until_the_server_stops_after_the_engine)
{
    play_fixture f(games::show24);
    f.modes("listen", "success");
    f.enable_overlay();
    fs::path manifest;
    f.options.phase = [&](auto phase)
    {
        if (phase != play_phase::stopping) return;
        CHECK(f.terminated("engine-pid"));
        CHECK(f.pid("server-pid") && !f.terminated("server-pid"));
        manifest = f.check_pinned_manifest();
        CHECK(manifest.is_absolute());
        const auto expected = "BB_MODS_MANIFEST=" + utils::string::convert(manifest.native());
        CHECK(read(f.profile() / "engine-overlay") == expected);
        CHECK(read(f.profile() / "server-overlay") == expected);
    };
    const auto result = games::show24.play(f.request, f.options);
    CHECK(result.message == std::string_view("finished"));
    CHECK(f.terminated("server-pid") && f.terminated("engine-pid"));
    CHECK(!manifest.empty() && !fs::exists(manifest));
}

TEST(show24_play_clears_an_inherited_overlay_and_filters_show24_variables)
{
    play_fixture f(games::show24);
    f.modes("listen", "success");
    const auto previous_overlay = environment(L"BB_MODS_MANIFEST");
    const auto previous_show24 = environment(L"SHOW24_ROSTER_FIXTURE");
    const auto restore = utils::finally([&]
    {
        SetEnvironmentVariableW(L"BB_MODS_MANIFEST", previous_overlay.empty() ? nullptr : previous_overlay.c_str());
        SetEnvironmentVariableW(L"SHOW24_ROSTER_FIXTURE", previous_show24.empty() ? nullptr : previous_show24.c_str());
    });
    CHECK(SetEnvironmentVariableW(L"BB_MODS_MANIFEST", L"C:\\stale-overlay.txt"));
    CHECK(SetEnvironmentVariableW(L"SHOW24_ROSTER_FIXTURE", L"must not reach the server"));
    const auto result = games::show24.play(f.request, f.options);
    CHECK(result.message == std::string_view("finished"));
    CHECK(read(f.profile() / "server-overlay") == "BB_MODS_MANIFEST=");
    CHECK(read(f.profile() / "engine-overlay") == "absent");
    CHECK(!fs::exists(f.mods()));
}

TEST(play_removes_the_overlay_after_a_server_launch_failure)
{
    play_fixture f;
    f.modes("listen", "success");
    f.enable_overlay();
    fs::path manifest;
    f.options.phase = [&](auto phase)
    {
        if (phase != play_phase::server) return;
        manifest = f.check_pinned_manifest();
        // Reserve the corresponding console log so Play cannot open it for the server.
        const auto log = L"server-console-" + manifest.stem().native().substr(std::wstring_view(L".overlay-").size());
        write(f.request.install / "data/logs" / log, "reserved log");
    };
    const auto result = run_play(f.request, f.options);
    CHECK(result.message == std::string_view("serverLaunch"));
    CHECK(!f.pid("engine-pid") && !f.pid("server-pid"));
    CHECK(!manifest.empty() && !fs::exists(manifest));
}

TEST(play_stops_the_server_and_removes_the_overlay_when_the_engine_cannot_start)
{
    play_fixture f;
    f.modes("listen", "success");
    f.enable_overlay();
    write(f.request.engine / "bb-probe.exe", "invalid executable");
    fs::path manifest;
    f.options.phase = [&](auto phase)
    {
        if (phase == play_phase::server) manifest = f.check_pinned_manifest();
    };
    const auto result = run_play(f.request, f.options);
    CHECK(result.message == std::string_view("engineLaunch"));
    CHECK(!f.pid("engine-pid") && f.terminated("server-pid"));
    CHECK(!manifest.empty() && !fs::exists(manifest));
}

TEST(play_preserves_legacy_files_and_existing_engine_settings)
{
    play_fixture f;
    f.request.fullscreen = false;
    f.modes("listen", "windowed");
    const auto config = f.profile() / "user/config.json";
    const auto users = f.profile() / "user/users.json";
    const auto save = f.profile() / "user/1000/savedata/save";
    const auto engine_config = f.profile() / "engine/bbport.ini";
    write(config, "{malformed");
    write(users, "existing-users");
    write(save, "old-save");
    write(engine_config, "custom-config");
    const auto result = run_play(f.request, f.options);
    CHECK(result.message == std::string_view("finished"));
    for (const auto& [path, expected] : {std::pair{config, "{malformed"}, std::pair{users, "existing-users"},
                                       std::pair{save, "old-save"}, std::pair{engine_config, "custom-config"},
                                       std::pair{f.profile() / "engine/input.ini", "default"}})
    {
        std::string value;
        std::ifstream(path) >> value;
        CHECK(value == expected);
    }
}

TEST(play_reseeds_empty_engine_settings_and_preserves_nonempty_settings)
{
    for (const auto* empty_name : {"input.ini", "bbport.ini"})
    {
        play_fixture f;
        f.modes("listen", "success");
        const auto engine_profile = f.profile() / "engine";
        const auto* custom_name = std::string_view(empty_name) == "input.ini" ? "bbport.ini" : "input.ini";
        constexpr std::string_view custom = "# user settings\r\n\r\n";
        write(engine_profile / empty_name, "");
        write(engine_profile / custom_name, custom);
        const auto result = run_play(f.request, f.options);
        CHECK(result.message == std::string_view("finished"));
        CHECK(read(engine_profile / empty_name) == read(f.request.engine / empty_name));
        CHECK(read(engine_profile / custom_name) == custom);
    }
}

TEST(play_keeps_an_empty_engine_config_if_its_default_is_missing)
{
    play_fixture f;
    f.modes("listen", "success");
    const auto engine_profile = f.profile() / "engine";
    write(engine_profile / "input.ini", "");
    fs::remove(f.request.engine / "input.ini");
    const auto result = run_play(f.request, f.options);
    CHECK(result.message == std::string_view("finished"));
    CHECK(fs::is_regular_file(engine_profile / "input.ini") && fs::file_size(engine_profile / "input.ini") == 0);
    CHECK(read(engine_profile / "bbport.ini") == "default config");
}

TEST(play_keeps_an_empty_engine_config_that_is_in_use)
{
    play_fixture f;
    f.modes("listen", "success");
    const auto input = f.profile() / "engine/input.ini";
    write(input, "");
    const input_paths::handle locked(CreateFileW(input.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, 0, nullptr));
    CHECK(locked);
    const auto result = run_play(f.request, f.options);
    CHECK(result.message == std::string_view("finished"));
    LARGE_INTEGER size{};
    CHECK(GetFileSizeEx(locked.get(), &size) && size.QuadPart == 0);
}

TEST(play_reports_preparation_errors_without_starting_the_server)
{
    for (const auto* mode : {"bad", "invalid"})
    {
        play_fixture f;
        f.modes("listen", "success", mode);
        const auto result = run_play(f.request, f.options);
        if (std::string_view(mode) == "bad")
        {
            CHECK(result.message == std::string_view("prepareExit") && result.number == 19);
            CHECK(result.log.find("Fixture preparation failed") != std::string::npos);
        }
        else CHECK(result.message == std::string_view("prepareOutput"));
        CHECK(!f.pid("server-pid") && !fs::exists(f.ca()));
    }
}

TEST(play_stop_terminates_preparation_without_starting_the_server)
{
    play_fixture f;
    f.modes("listen", "success", "hang");
    const auto limit = GetTickCount64() + 5000;
    f.options.stop = [&] { return f.pid("prepare-pid") != 0 || GetTickCount64() >= limit; };
    const auto result = run_play(f.request, f.options);
    CHECK(result.message == std::string_view("stopped"));
    CHECK(f.terminated("prepare-pid"));
    CHECK(!f.pid("server-pid") && !fs::exists(f.ca()));
    CHECK(!fs::exists(f.request.install / "manifests/server-state-version.txt"));
}

TEST(play_can_start_after_canceling_a_card_worker_and_resume_after_exit)
{
    play_fixture f;
    f.modes("listen", "success");
    card_download_request download;
    download.begin(f.request.install);
    std::atomic_bool started{}, cancel{};
    std::jthread importer([&]
    {
        const activity_lock cards(activity::cards);
        started = true;
        if (cards) while (!cancel) Sleep(5);
    });
    while (!started) Sleep(5);
    CHECK(activity_lock::holder() == activity::cards);
    download.pause_for_play();
    cancel = true;
    importer.join();
    CHECK(activity_lock::holder() == activity::none);
    CHECK(!download.take_resume(false));
    const auto result = run_play(f.request, f.options);
    CHECK(result.message == std::string_view("finished"));
    download.play_ended();
    CHECK(download.take_resume(false) && !download.take_resume(false));
    CHECK(activity_lock(activity::cards));
}

TEST(play_waits_for_a_finishing_activity_and_names_one_that_keeps_running)
{
    play_fixture f;
    f.modes("listen", "success");
    std::atomic_int stage{};
    // A card import that finishes 300 ms after Play was pressed: Play waits for it and starts.
    std::thread importer([&]
    {
        const activity_lock cards(activity::cards);
        stage = cards ? 1 : 9;
        Sleep(300);
    });
    while (!stage) Sleep(5);
    CHECK(stage == 1);
    auto result = run_play(f.request, f.options);
    CHECK(result.message == std::string_view("finished"));
    importer.join();

    // One that does not finish within the wait is named.
    for (const auto& [what, reason] : {std::pair{activity::cards, "busyCards"}, std::pair{activity::runtime, "busyRuntime"}})
    {
        stage = 0;
        const auto kind = what;
        std::thread holder([&stage, kind]
        {
            const activity_lock held(kind);
            stage = held ? 1 : 9;
            while (stage != 2) Sleep(5);
        });
        while (!stage) Sleep(5);
        CHECK(stage == 1);
        f.options.activity_wait = std::chrono::milliseconds(50);
        result = run_play(f.request, f.options);
        CHECK(result.message == std::string_view(reason));
        stage = 2;
        holder.join();
    }

    // Another program (another launcher, a manual command) holds it.
    stage = 0;
    std::thread program([&]
    {
        const auto mutex = CreateMutexA(nullptr, FALSE, utils::test_instance::object_name(games::show23.activity_mutex).c_str());
        stage = mutex && WaitForSingleObject(mutex, 0) == WAIT_OBJECT_0 ? 1 : 9;
        while (stage != 2) Sleep(5);
        if (mutex) { ReleaseMutex(mutex); CloseHandle(mutex); }
    });
    while (!stage) Sleep(5);
    CHECK(stage == 1);
    result = run_play(f.request, f.options);
    CHECK(result.message == std::string_view("busyOther"));
    stage = 2;
    program.join();
    CHECK(!f.pid("server-pid") || f.terminated("server-pid"));
}
