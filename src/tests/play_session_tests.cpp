#include "std_include.hpp"
#include <WinSock2.h>

#include "play_session_tests.hpp"
#include "games/game.hpp"
#include "mods/roster_saves.hpp"
#include "show23/card_import.hpp"
#include "show23/play_session.hpp"
#include "games/show24/online.hpp"
#include "test_hooks/test_env.hpp"
#include "test.hpp"

#include <WS2tcpip.h>
#include <utils/finally.hpp>
#include <utils/string.hpp>
#include <utils/property_keys.hpp>
#include <utils/test_instance.hpp>
#include <algorithm>
#include <atomic>
#include <fstream>
#include <future>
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

        bool open(std::uint16_t port, std::uint32_t host = htonl(INADDR_LOOPBACK))
        {
            socket_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (socket_ == INVALID_SOCKET) return false;
            const BOOL exclusive = TRUE;
            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_addr.s_addr = host;
            address.sin_port = htons(port);
            return setsockopt(socket_, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                              reinterpret_cast<const char*>(&exclusive), sizeof(exclusive)) == 0 &&
                bind(socket_, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0 &&
                listen(socket_, SOMAXCONN) == 0;
        }

        ~local_listener() { if (socket_ != INVALID_SOCKET) closesocket(socket_); }
    };

    std::string read_http_request(const SOCKET client)
    {
        constexpr DWORD receive_timeout = 500;
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&receive_timeout), sizeof(receive_timeout));
        char bytes[512]{};
        std::string request;
        while (request.find("\r\n\r\n") == request.npos && request.size() < sizeof(bytes))
        {
            const auto count = recv(client, bytes, sizeof(bytes), 0);
            if (count <= 0) return {};
            request.append(bytes, count);
        }
        return request;
    }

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

    std::uint16_t claim_fixture_port(std::uint32_t host, input_paths::handle& claim)
    {
        // Bind(0) uses the same pool as client connections. Play needs the probe socket closed
        // for its own port check, and preparation runs before the fake server can bind.
        constexpr unsigned first = 20000, count = 8192; // Below the default Windows dynamic range.
        static unsigned next = GetCurrentProcessId() % count;
        for (unsigned attempt = 0; attempt < count; ++attempt)
        {
            const auto port = static_cast<std::uint16_t>(first + next);
            next = (next + 1) % count;
            // Keep other native test processes off this port until the fixture has finished.
            const auto name = L"Local\\ShowPC.NativePlayFixture.Port." + std::to_wstring(port);
            input_paths::handle reservation(CreateMutexW(nullptr, FALSE, name.c_str()));
            const auto error = GetLastError();
            if (!reservation) throw std::runtime_error("Could not claim a Play fixture port");
            if (error == ERROR_ALREADY_EXISTS) continue;
            local_listener probe;
            if (!probe.open(port, host)) continue;
            claim = std::move(reservation);
            return port;
        }
        throw std::runtime_error("Could not find an available Play fixture port");
    }

    std::wstring environment(const wchar_t* name)
    {
        const auto size = GetEnvironmentVariableW(name, nullptr, 0);
        if (!size) return {};
        std::wstring value(size, L'\0');
        value.resize(GetEnvironmentVariableW(name, value.data(), size));
        return value;
    }

    constexpr std::array wave_two_names{
        L"SHOW24_PVP_DD_RANKED", L"SHOW24_PVP_DD_EVENTS", L"SHOW24_PVP_DD_BR",
        L"SHOW24_PVP_EVENTS_FILE", L"SHOW24_PVP_EVENT", L"SHOW24_PVP_BR_FILE"};

    void record_wave_two_environment(const fs::path& output)
    {
        std::wstring values;
        for (const auto* name : wave_two_names) values += environment(name) + L"|";
        write(output, utils::string::convert(values));
    }

    // Variables a tester may have set; no server command of Show 21 or 22 may see one.
    constexpr std::array service_test_names{
        L"OLSERVER_CPU_TEST_INNINGS", L"OLSERVER_PREVIEW_INDEX_PROBE", L"OLSERVER_FULL_BODIES", L"OLSERVER_H2H_STATUS",
        L"OLSERVER_H2H_INNINGS", L"OLSERVER_H2H_GAMECONTROL", L"OLSERVER_DD_EVENT", L"OLSERVER_PVP_SERVICE",
        L"SHAD_SCOUT_EQUIP_ONE_BAT", L"SHAD_SCOUT_CAPTURE_ARM", L"SHOW23_NO_UPDATE_ART", L"CARD_IMPORT_ONCE",
        L"BB_LOCAL_ACCOUNT_ID", L"BB_MODS_MANIFEST"};

    // One line per argument after the program, then the test variables found.
    void record_service_command(const fs::path& output, const std::span<wchar_t*> args)
    {
        std::wstring text;
        for (const auto* argument : args.subspan(1)) text += std::wstring(argument) + L"\n";
        for (const auto* name : service_test_names)
            if (!environment(name).empty()) text += std::wstring(L"inherited ") + name + L"\n";
        write(output, utils::string::convert(text));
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

    int serve_match_fixture(const SOCKET listener, const fs::path& profile, const fs::path& stop_file)
    {
        bool replied{};
        SOCKET hanging = INVALID_SOCKET;
        const auto close_hanging = utils::finally([&] { if (hanging != INVALID_SOCKET) closesocket(hanging); });
        while (!fs::exists(stop_file))
        {
            fd_set pending;
            FD_ZERO(&pending);
            FD_SET(listener, &pending);
            timeval tick{0, 20000};
            if (select(0, &pending, nullptr, nullptr, &tick) != 1) continue;
            auto client = accept(listener, nullptr, nullptr);
            if (client == INVALID_SOCKET) continue;
            const auto close = utils::finally([&] { if (client != INVALID_SOCKET) closesocket(client); });
            if (!read_http_request(client).starts_with("GET /__pvp/match HTTP/")) continue;
            if (replied)
            {
                if (hanging != INVALID_SOCKET) return 97;
                hanging = std::exchange(client, INVALID_SOCKET);
                write(profile / "match-hanging", "yes");
                continue;
            }
            const std::string_view body = R"({"state":"abandoned","mode":"dd_casual","since":10})";
            const auto response = std::format("HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{}", body.size(), body);
            const auto bytes = static_cast<int>(response.size());
            if (send(client, response.data(), bytes, 0) != bytes) return 98;
            replied = true;
        }
        write(profile / "server-stopped-by-file", "yes");
        return 0;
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
        std::array<input_paths::handle, 2> port_claims;

        explicit play_fixture(const games::game_descriptor& game = games::show23) : game(game)
        {
            static unsigned serial{};
            root = fs::current_path() / "build" / ("play fixture " + std::to_string(GetCurrentProcessId()) +
                " " + std::to_string(GetTickCount64()) + " " + std::to_string(++serial));
            options.save_quiet = {.quiet = std::chrono::milliseconds(0)}; // only the test of that wait has one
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
            try
            {
                const auto host = loopback(game);
                for (std::size_t i = 0; i < options.ports.size(); ++i)
                    options.ports[i] = claim_fixture_port(host, port_claims[i]);
            }
            catch (...)
            {
                WSACleanup();
                throw;
            }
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

std::optional<int> fake_play_child(const std::span<wchar_t*> given)
{
    const auto image = fs::path(given.front());
    const bool python = image.filename() == "fake-server.exe";
    // Show 21's and 22's servers are started as "python -B -X utf8 -u olserver.py gen-certs|run ..."; the rest is as Show 23's.
    const bool service = python && given.size() > 7 && std::wstring_view(given[1]) == L"-B" &&
        (std::wstring_view(given[6]) == L"gen-certs" || std::wstring_view(given[6]) == L"run");
    std::vector<wchar_t*> plain(given.begin(), given.end());
    if (service) plain.erase(plain.begin() + 1, plain.begin() + 5);
    // Shows 23 and 24: "python -X utf8 olserver.py gen-certs|run ...". Without UTF-8 it is refused below.
    else if (python && given.size() > 4 && (std::wstring_view(given[4]) == L"gen-certs" || std::wstring_view(given[4]) == L"run"))
    {
        if (std::wstring_view(given[1]) != L"-X" || std::wstring_view(given[2]) != L"utf8") return 94;
        plain.erase(plain.begin() + 1, plain.begin() + 3);
    }
    const std::span<wchar_t*> args(plain);
    const bool engine = image.filename() == "bb-probe.exe";
    if (!python && !engine) return std::nullopt;
    const bool prepare = python && args.size() == 9;
    // Online play: "python -B olserver.py friend-runtime-env --install <install>".
    const bool online_query = python && args.size() == 6 && std::wstring_view(args[1]) == L"-B";
    // A server of a pvp-online-v1 set: "run --install <install> --stop-file=<path>".
    const bool stop_option = python && (args.size() == 6 || args.size() == 7) && !online_query;
    // A set without a server: the International Classic's, or Show 21's or 22's (their plan is Show 20's).
    const bool pilot_offline = engine && args.size() == 10 &&
        (environment(L"BB_EDITION") == L"intl-classic" || environment(L"BB_SHOW20_CLAMP_CACHE") == L"1");
    if ((python && !prepare && !online_query && !stop_option && args.size() != 5) || (engine && !pilot_offline && args.size() != 12 && !(args.size() == 13 && std::wstring_view(args[12]) == L"--show24-pvp")))
        return 90;

    const auto cwd = fs::current_path();
    const auto install = python ? fs::path(args[prepare ? 6 : online_query ? 5 : 4]) :
        image.parent_path().parent_path() / "install path";
    const auto profile = install / "data/profiles/default";
    const auto native = profile / "engine";
    const auto base = install.parent_path() / "base path";
    const auto expected_ca = profile / "server/ca.pem";
    const auto is = [&](std::size_t n, std::wstring_view expected) { return std::wstring_view(args[n]) == expected; };
    std::string server_mode, engine_mode, prepare_mode, game_key;
    std::uint16_t port_a{}, port_b{};
    if (!(std::ifstream(install / "test-modes") >> server_mode >> engine_mode >> port_a >> port_b >> prepare_mode >> game_key))
        return 92;
    const bool show24 = game_key == "show24" || game_key == "show24intl";
    const bool show21 = game_key == "show21", show22 = game_key == "show22";
    const auto& game = show24 ? games::show24 : show21 ? games::show21_service :
        show22 ? games::show22_service : games::show23;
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
    if (online_query)
    {
        if (!is(3, L"friend-runtime-env") || !is(4, L"--install") || !fs::equivalent(cwd, image.parent_path()) ||
            !fs::equivalent(fs::path(args[2]), cwd / "olserver.py")) return 91;
        std::string mode;
        std::ifstream(install / "online-mode") >> mode;
        write(profile / "online-pid", std::to_string(GetCurrentProcessId()));
        record_wave_two_environment(profile / "online-wave-two-env");
        write(profile / "online-env", utils::string::convert(environment(L"SHOW24_PVP_SERVICE") + L"|" +
            environment(L"SHOW24_PVP_NAME") + L"|" + environment(L"SHOW24_PVP_DD_FRIEND") + L"|" +
            environment(L"SHOW24_BUILD") + L"|" + environment(L"BB_MODS_MANIFEST")));
        auto name = utils::string::convert(environment(show24 ? L"SHOW24_PVP_NAME" : L"BB_USER_NAME"));
        if (!show24 && name.empty()) name = "Local_Batter"; // saved player-name.txt
        if (mode == "hang") Sleep(INFINITE);
        if (mode == "fail") { std::fputs("cannot configure the friend runtime: fixture key unreadable\n", stderr); return 1; }
        if (mode == "bad-number") std::printf("BB_LOCAL_ACCOUNT_ID=12x4\nBB_USER_NAME=%s\n", name.c_str());
        else if (mode == "missing") std::printf("BB_LOCAL_ACCOUNT_ID=1234567\n");
        else if (mode == "extra") std::printf("BB_LOCAL_ACCOUNT_ID=1234567\nBB_USER_NAME=%s\nBB_OTHER=1\n", name.c_str());
        else
        {
            std::fputs("a warning on standard error is ignored\n", stderr);
            std::printf("BB_LOCAL_ACCOUNT_ID=1234567\nBB_USER_NAME=%s\n", name.c_str());
        }
        return 0;
    }
    if (engine)
    {
        if (!is(2, L"--content-profile") || !is(4, L"--app0") || !is(6, L"--user") || !is(8, L"--timeout") ||
            !is(9, L"0") || (!pilot_offline && !is(10, show24 ? L"--local-service-ca" : show21 ? L"--show21-local-ca" :
                show22 ? L"--show22-local-ca" : L"--show23-local-ca")) ||
            !fs::equivalent(cwd, image.parent_path()) ||
            !fs::equivalent(fs::path(args[1]), cache / "boot-linked.bin") ||
            !fs::equivalent(fs::path(args[3]), cache / "content.bin") || !fs::equivalent(fs::path(args[5]), base) ||
            !fs::equivalent(fs::path(args[7]), native / "user") || (!pilot_offline && !fs::equivalent(fs::path(args[11]), expected_ca)))
            return 91;
        if (environment(L"SystemDrive").empty() || environment(L"SystemRoot").empty() ||
            environment(L"BB_FULLSCREEN") != (engine_mode == "windowed" ? L"0" : L"1") ||
            environment(L"BB_WINDOW_SIZE") != L"1280x720" ||
            (environment(L"BB_USER_NAME") != L"Local Batter" && environment(L"BB_USER_NAME") != L"Local_Batter") ||
            (!show24 && !show21 && !show22 && environment(L"BB_PRESENT_MODE") != L"Mailbox") || environment(L"BB_READBACK_TARGETS") != L"256x512" ||
            fs::path(environment(L"BB_CONFIG")) != native / "bbport.ini" ||
            fs::path(environment(L"BB_INPUT_CONFIG")) != native / "input.ini" ||
            fs::path(environment(L"BB_GPU_USER_DIR")) != native / "user") return 96;
        write(profile / "engine-pid", std::to_string(GetCurrentProcessId()));
        record_manifest_environment(profile / "engine-overlay");
        write(profile / "engine-switch", utils::string::convert(environment(L"BB_TOGGLE_FILE")));
        write(profile / "engine-online", utils::string::convert(environment(L"BB_LOCAL_ACCOUNT_ID") + L"|" +
            environment(L"BB_USER_NAME")));
        write(profile / "engine-hooks", utils::string::convert(environment(L"BB_AUDIO") + L"|" + environment(L"BB_PAD_FILE")));
        write(profile / "engine-pvp-argument", args.size() == 13 ? "yes" : "no");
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
    if (service != (show21 || show22)) return 91;
    if (service) record_service_command(profile / (is(2, L"run") ? "service-run" : "service-gen-certs"), given);
    if (is(2, L"gen-certs"))
    {
        if (server_mode == "no-cert") { std::fputs("Fixture could not create certificate\n", stderr); return 11; }
        write(expected_ca, "fixture certificate");
        return 0;
    }
    if (!is(2, L"run")) return 93;
    const auto stop_prefix = std::wstring_view(L"--stop-file=");
    if (stop_option && !std::wstring_view(args[5]).starts_with(stop_prefix)) return 93;
    const auto stop_file = stop_option ? fs::path(std::wstring_view(args[5]).substr(stop_prefix.size())) : fs::path{};
    if (args.size() == 7 && (show24 || !is(6, L"--online=off"))) return 93;
    write(profile / "server-online-option", args.size() == 7 ? "off" : "unset");
    write(profile / "server-account", utils::string::convert(environment(L"BB_LOCAL_ACCOUNT_ID") + L"|" +
        environment(L"BB_USER_NAME")));
    record_wave_two_environment(profile / "server-wave-two-env");
    write(profile / "server-env", utils::string::convert(environment(L"SHOW24_PVP_SERVICE") + L"|" +
        environment(L"SHOW24_PVP_TLS_PIN") + L"|" + environment(L"SHOW24_PVP_ENGINE") + L"|" +
        environment(L"SHOW24_PVP_DD_CASUAL") + L"|" + environment(L"SHOW24_PVP_DD_FRIEND") + L"|" +
        environment(L"SHOW24_PVP_NAME")));
    if (stop_option) write(profile / "server-stop-file", utils::string::convert(stop_file.native()));
    write(profile / "server-hooks", utils::string::convert(environment(L"BB_AUDIO") + L"|" + environment(L"BB_PAD_FILE") + L"|" +
        environment(L"SHOW24_PVP_INNINGS")));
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
    if (!first.open(port_a, host) || !second.open(port_b, host))
    {
        std::fprintf(stderr, "Fixture could not listen on ports %u and %u (Winsock %d)\n",
            static_cast<unsigned>(port_a), static_cast<unsigned>(port_b), WSAGetLastError());
        return 95;
    }
    if (server_mode == "match-poll" && !stop_file.empty())
        return serve_match_fixture(second.socket_, profile, stop_file);
    // "stop-file": exit 0 once the stop file appears; "ignore-stop": never exit by itself.
    if (server_mode == "stop-file" && !stop_file.empty())
    {
        while (!fs::exists(stop_file)) Sleep(20);
        write(profile / "server-stopped-by-file", "yes");
        return 0;
    }
    if (server_mode == "slow-stop" && !stop_file.empty())
    {
        // Settles a match result for two seconds after the stop file, then exits.
        while (!fs::exists(stop_file)) Sleep(20);
        Sleep(2000);
        write(profile / "server-stopped-by-file", "yes");
        return 0;
    }
    if (server_mode == "ignore-stop" && !stop_file.empty())
    {
        while (!fs::exists(stop_file)) Sleep(20);
        write(profile / "server-saw-stop-file", "yes");
    }
    Sleep(INFINITE);
    return 0;
}

TEST(show24_online_match_http_limits_and_timeout)
{
    WSADATA data{};
    CHECK(WSAStartup(MAKEWORD(2, 2), &data) == 0);
    const auto cleanup = utils::finally([] { WSACleanup(); });
    const std::string good = R"({"state":"abandoned","mode":"dd_casual","since":10})";

    const auto roundtrip = [](std::string reply)
    {
        local_listener listener;
        CHECK(listener.open(0, loopback(games::show24)));
        sockaddr_in address{};
        int length = sizeof(address);
        CHECK(getsockname(listener.socket_, reinterpret_cast<sockaddr*>(&address), &length) == 0);
        auto served = std::async(std::launch::async, [&listener, reply = std::move(reply)]
        {
            fd_set pending;
            FD_ZERO(&pending);
            FD_SET(listener.socket_, &pending);
            timeval ready{5, 0};
            if (select(0, &pending, nullptr, nullptr, &ready) != 1) return std::string{};
            const auto client = accept(listener.socket_, nullptr, nullptr);
            if (client == INVALID_SOCKET) return std::string{};
            const auto close = utils::finally([&] { closesocket(client); });
            const auto request = read_http_request(client);
            if (reply.empty())
            {
                constexpr DWORD receive_timeout = 5000;
                setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&receive_timeout), sizeof(receive_timeout));
                char byte{};
                recv(client, &byte, 1, 0); // stall until the timed-out GET disconnects
            }
            else send(client, reply.data(), static_cast<int>(reply.size()), 0);
            return request;
        });
        const auto start = std::chrono::steady_clock::now();
        const auto status = show24::online::get_match_status(ntohs(address.sin_port));
        const auto elapsed = std::chrono::steady_clock::now() - start;
        CHECK(served.get().starts_with("GET /__pvp/match HTTP/"));
        return std::pair{status, elapsed};
    };
    const auto response = [](std::string_view body)
    {
        return std::format("HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{}", body.size(), body);
    };
    CHECK(roundtrip(response(good + std::string(4096 - good.size(), ' '))).first);
    CHECK(!roundtrip(response(good + std::string(4097 - good.size(), ' '))).first);
    CHECK(!roundtrip("HTTP/1.1 302 Found\r\nLocation: /other\r\nContent-Length: 0\r\nConnection: close\r\n\r\n").first);
    const auto [timed_out, elapsed] = roundtrip({});
    CHECK(!timed_out && elapsed >= std::chrono::milliseconds(1500) && elapsed < std::chrono::seconds(5));
}

TEST(launch_plans_keep_the_readback_settings_for_player_faces)
{
    // Dropping the 256x512 target leaves player faces black even with small-buffer readback enabled.
    for (const auto* game : {&games::show20, &games::show23, &games::show24})
    {
        const auto plan = game->build_launch_plan({}, {});
        const auto setting = [&](const wchar_t* name) -> std::wstring
        {
            const auto entry = std::ranges::find_if(plan.environment, [&](const auto& item) { return item.first == name; });
            return entry == plan.environment.end() ? L"" : entry->second;
        };
        CHECK(setting(L"BB_READBACK_TARGETS") == L"256x512");
        CHECK(setting(L"BB_READBACK_SMALL_BUFFERS") == L"1");
        CHECK(setting(L"BB_READBACK_SMALL_GATE") == L"1");
        CHECK(setting(L"BB_READBACK_SMALL_MAX") == L"4096");
    }
}

TEST(speed_switch_only_adds_a_valid_single_file_to_ps4_plans)
{
    play_fixture f;
    const auto file = (f.profile() / "engine" / "speed-switch.txt").make_preferred();
    const auto check = [&](std::string_view status)
    {
        for (const auto* game : {&games::show20, &games::show21, &games::show22, &games::show23,
                                 &games::show24, &games::show24intl})
        {
            auto plan = game->build_launch_plan({}, {});
            auto expected = plan.environment;
            if (status == "in use") expected.emplace_back(L"BB_TOGGLE_FILE", file.native());
            CHECK(show23::speed_switch(f.request.install, &plan) == status);
            CHECK(plan.environment == expected);
            CHECK(plan.ignored_environment_prefix == L"BB_");
        }
    };
    check("none");
    for (const auto* text : {"0", "42\n", "18446744073709551615\r\n"})
    {
        write(file, text);
        check("in use");
    }
    write(file, std::string(64, '0'));
    check("in use");
    for (const auto* text : {"", "\n", "+1", "-1", " 1", "1 ", "0x10", "1\n2", "1\n\n", "1\r",
                             "18446744073709551616"})
    {
        write(file, text);
        check("ignored (invalid decimal)");
    }
    write(file, std::string_view("1\0", 2));
    check("ignored (invalid decimal)");
    write(file, std::string(65, '0'));
    check("ignored (too large)");
    write(file, "1");
    fs::create_hard_link(file, f.profile() / "second-name");
    check("ignored (multiple links)");
    fs::remove(file);
    fs::create_directory(file);
    check("ignored (directory)");
    fs::remove(file);
    std::error_code error;
    fs::create_symlink(f.profile() / "second-name", file, error);
    if (!error) check("ignored (reparse point)");
}

TEST(play_filters_inherited_speed_switch_and_only_passes_the_profile_file)
{
    play_fixture f;
    f.modes("listen", "success");
    const auto previous = environment(L"BB_TOGGLE_FILE");
    const auto restore = utils::finally([&]
    {
        SetEnvironmentVariableW(L"BB_TOGGLE_FILE", previous.empty() ? nullptr : previous.c_str());
    });
    CHECK(SetEnvironmentVariableW(L"BB_TOGGLE_FILE", L"stale.txt"));
    CHECK(run_play(f.request, f.options).message == std::string_view("finished"));
    CHECK(read(f.profile() / "engine-switch").empty());
    const auto file = (f.profile() / "engine" / "speed-switch.txt").make_preferred();
    write(file, "42");
    CHECK(run_play(f.request, f.options).message == std::string_view("finished"));
    CHECK(read(f.profile() / "engine-switch") == utils::string::convert(file.native()));
}

TEST(play_roster_check_refuses_a_locked_library_before_startup)
{
    play_fixture f(games::show24);
    const auto store = roster_saves::folders(f.request.install, f.game);
    fs::create_directories(store.inactive);
    const input_paths::handle held(CreateFileW((store.inactive / ".library-roster.lock").c_str(),
        GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    CHECK(held);
    const auto result = f.game.play(f.request, f.options);
    CHECK(result.message == std::string_view("rosterRecovery"));
    CHECK(result.log.empty() && !fs::exists(f.ca()));
    CHECK(roster_saves::list(store).log_detail() ==
        "reason=busy area=library file=.library-roster.lock operation=open win32=32");
}

TEST(play_roster_check_refuses_a_locked_transfer_before_startup)
{
    play_fixture f(games::show24);
    const auto store = roster_saves::folders(f.request.install, f.game);
    fs::create_directories(store.inactive);
    const input_paths::handle held(CreateFileW((store.inactive / ".roster-transfer").c_str(),
        GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    CHECK(held);
    const auto result = f.game.play(f.request, f.options);
    CHECK(result.message == std::string_view("rosterRecovery"));
    CHECK(result.log.empty() && !fs::exists(f.ca()));
    CHECK(roster_saves::list(store).log_detail() ==
        "reason=recovery area=inactive file=.roster-transfer operation=inspect win32=32");
}

TEST(play_roster_check_does_not_expose_journal_paths_or_contents)
{
    play_fixture f(games::show24);
    const auto store = roster_saves::folders(f.request.install, f.game);
    const auto marker = store.active / ".roster-orphan";
    write(marker, "private fixture text");
    const auto result = f.game.play(f.request, f.options);
    CHECK(result.message == std::string_view("rosterRecovery"));
    CHECK(result.log.empty() && !fs::exists(f.ca()));
    CHECK(read(marker) == "private fixture text");
    const auto listing = roster_saves::list(store);
    CHECK(listing.error.starts_with("journal:") && listing.error.find(".roster-orphan") != std::string::npos);
    CHECK(listing.log_detail() == "reason=journal area=active file=.roster-orphan operation=recover win32=n/a");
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
    CHECK(result.number == 1);
    CHECK(f.terminated("server-pid"));
    CHECK(!f.pid("engine-pid"));
}

TEST(play_server_wait_is_longer_only_when_asked)
{
    CHECK(show23::server_ready_timeout(false) == std::chrono::seconds(60));
    CHECK(show23::server_ready_timeout(true) == std::chrono::seconds(300));
    CHECK(show23::play_options{}.ready_timeout == show23::server_ready_timeout(false));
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

TEST(play_stop_lets_the_game_finish_a_save_and_never_waits_for_one_that_hangs)
{
    using namespace std::chrono_literals;
    for (const bool endless : {false, true})
    {
        play_fixture f;
        f.modes("listen", "hang");
        f.options.save_quiet = {.quiet = 400ms, .limit = 1200ms, .poll = 20ms};
        const auto save = f.profile() / "engine/user/savedata/1/CUSA00000/CARR0001/SAVE_000";
        const auto limit = GetTickCount64() + 5000;
        std::atomic_bool saving{};
        // The game begins to save, and Stop comes in the middle of it.
        std::jthread game;
        f.options.engine_started = [&](const child_process&)
        {
            game = std::jthread([&, endless](const std::stop_token stop)
            {
                for (int i = 0; (endless || i < 10) && !stop.stop_requested(); ++i)
                {
                    write(save, std::string(static_cast<std::size_t>(i + 1), 'x'));
                    saving = true;
                    std::this_thread::sleep_for(50ms);
                }
            });
        };
        f.options.stop = [&] { return saving || GetTickCount64() >= limit; };
        std::chrono::steady_clock::time_point stopping;
        std::size_t size{};
        f.options.phase = [&](const auto phase) { if (phase == play_phase::stopping) stopping = std::chrono::steady_clock::now(); };
        f.options.server_ended = [&](auto) { size = fs::file_size(save); };
        const auto result = run_play(f.request, f.options);
        const auto waited = std::chrono::steady_clock::now() - stopping;
        CHECK(result.message == std::string_view("stopped"));
        CHECK(f.terminated("engine-pid") && f.terminated("server-pid"));
        if (endless) CHECK(waited >= 1200ms && waited < 4s);
        else CHECK(size == 10 && waited >= 700ms && waited < 4s);
    }
}

TEST(play_stop_ends_both_live_processes)
{
    play_fixture f;
    f.modes("listen", "hang");
    f.enable_overlay();
    input_paths::handle watched_engine;
    f.options.engine_started = [&](const child_process& engine)
    {
        CHECK(!watched_engine && engine.running());
        CHECK(!engine.open_job_process(GetCurrentProcessId()));
        watched_engine = engine.open_job_process(engine.id());
        CHECK(watched_engine);
    };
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
    CHECK(watched_engine && WaitForSingleObject(watched_engine.get(), 0) == WAIT_OBJECT_0);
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
    f.options.engine_started = [](const child_process&) { CHECK(false); };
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

namespace
{
    constexpr auto online_name = "Local_Batter";
    const auto online_pin = std::string(64, 'c');

    // A pvp-online-v1 set: the server stops through a file; with the switch on, the online variables too.
    void capable_set(play_fixture& f)
    {
        f.request.server_stop_file = f.root / "run folder" / "server stop.txt";
        fs::create_directories(f.request.server_stop_file.parent_path());
        f.options.server_stop_wait = std::chrono::seconds(10);
    }

    void online_on(play_fixture& f, std::string_view mode, bool wave_two = false)
    {
        capable_set(f);
        f.request.player_name = online_name;
        write(f.request.install / "online-mode", mode);
        f.request.online = online_launch{show24::online::server_variables({"127.0.0.1:9", online_pin},
            f.request.engine / "bb-probe.exe", online_name, wave_two), online_name};
        f.options.online_timeout = std::chrono::seconds(5);
    }

    struct inherited_wave_two
    {
        std::array<std::wstring, wave_two_names.size()> previous;
        inherited_wave_two()
        {
            for (std::size_t i = 0; i < wave_two_names.size(); ++i)
            {
                previous[i] = environment(wave_two_names[i]);
                SetEnvironmentVariableW(wave_two_names[i], L"fixture-inherited");
            }
        }
        ~inherited_wave_two()
        {
            for (std::size_t i = 0; i < wave_two_names.size(); ++i)
                SetEnvironmentVariableW(wave_two_names[i], previous[i].empty() ? nullptr : previous[i].c_str());
        }
    };
}

namespace
{
    struct inherited_test_names
    {
        std::array<std::wstring, service_test_names.size()> previous;
        inherited_test_names()
        {
            for (std::size_t i = 0; i < service_test_names.size(); ++i)
            {
                previous[i] = environment(service_test_names[i]);
                SetEnvironmentVariableW(service_test_names[i], L"1");
            }
        }
        ~inherited_test_names()
        {
            for (std::size_t i = 0; i < service_test_names.size(); ++i)
                SetEnvironmentVariableW(service_test_names[i], previous[i].empty() ? nullptr : previous[i].c_str());
        }
    };
}

static void service_play_starts_its_server_with_exact_arguments_and_a_clean_environment(const games::game_descriptor& game)
{
    // The card import shape, played through the game's own descriptor as the launcher does.
    const auto play_service = [&](play_fixture& f)
    {
        capable_set(f);
        return game.play(f.request, f.options);
    };
    play_fixture f(*game.service_shape);
    f.modes("stop-file", "success");
    const inherited_test_names inherited;
    const auto result = play_service(f);
    CHECK(result.message == std::string_view("finished"));
    const auto text = [](const fs::path& path) { return utils::string::convert(path.native()); };
    CHECK(read(f.profile() / "service-gen-certs") ==
        "-B\n-X\nutf8\n-u\n" + text(f.request.server) + "\ngen-certs\n--install\n" + text(f.request.install) + "\n");
    CHECK(read(f.profile() / "service-run") ==
        "-B\n-X\nutf8\n-u\n" + text(f.request.server) + "\nrun\n--install\n" + text(f.request.install) + "\n--stop-file=" +
        text(f.request.server_stop_file) + "\n");
    // No online play: no account lookup, no account for the engine.
    CHECK(!f.pid("online-pid"));
    CHECK(read(f.profile() / "engine-online") == "|Local Batter");
    CHECK(read(f.profile() / "engine-overlay") == "absent" && read(f.profile() / "server-overlay") == "absent");
    CHECK(fs::exists(f.ca()));
    CHECK(read(f.profile() / "server-stopped-by-file") == "yes" && !fs::exists(f.request.server_stop_file));
    CHECK(f.terminated("server-pid") && f.terminated("engine-pid"));
    // The running server claims the progress version, which closes the way back.
    CHECK(read(f.request.install / "manifests/server-state-version.txt") == f.request.server_version + "\n");

    // An existing certificate is kept.
    play_fixture again(*game.service_shape);
    again.modes("stop-file", "success");
    write(again.ca(), "existing certificate");
    CHECK(play_service(again).message == std::string_view("finished"));
    CHECK(!fs::exists(again.profile() / "service-gen-certs") && read(again.ca()) == "existing certificate");
}

TEST(show21_service_play_starts_its_server_with_exact_arguments_and_a_clean_environment) { service_play_starts_its_server_with_exact_arguments_and_a_clean_environment(games::show21); }
TEST(show22_service_play_starts_its_server_with_exact_arguments_and_a_clean_environment) { service_play_starts_its_server_with_exact_arguments_and_a_clean_environment(games::show22); }

static void service_play_reports_ports_crashes_and_stop_as_show23(const games::game_descriptor& game)
{
    // The card import shape, played through the game's own descriptor as the launcher does.
    const auto play_service = [&](play_fixture& f)
    {
        capable_set(f);
        return game.play(f.request, f.options);
    };
    {
        // Another game's server (Show 23's) has the port: nothing starts.
        play_fixture f(*game.service_shape);
        local_listener other;
        CHECK(other.open(f.options.ports[0]));
        const auto result = play_service(f);
        CHECK(result.message == std::string_view("port") && result.number == f.options.ports[0]);
        CHECK(!fs::exists(f.ca()) && !f.pid("server-pid") && !f.pid("engine-pid"));
    }
    {
        play_fixture f(*game.service_shape);
        f.modes("exit", "success");
        const auto result = play_service(f);
        CHECK(result.message == std::string_view("serverExit") && result.number == 17);
        CHECK(result.log.find("startup failed") != std::string::npos);
        CHECK(!f.pid("engine-pid"));
    }
    {
        play_fixture f(*game.service_shape);
        f.modes("stop-file", "bad");
        const auto result = play_service(f);
        CHECK(result.message == std::string_view("engineExit") && result.number == 12);
        CHECK(read(f.profile() / "server-stopped-by-file") == "yes" && f.terminated("server-pid"));
    }
    {
        play_fixture f(*game.service_shape);
        f.modes("stop-file", "hang");
        f.options.stop = [&] { return f.pid("engine-pid") != 0; };
        const auto result = play_service(f);
        CHECK(result.message == std::string_view("stopped"));
        CHECK(read(f.profile() / "server-stopped-by-file") == "yes");
        CHECK(f.terminated("server-pid") && f.terminated("engine-pid"));
    }
}

TEST(show21_service_play_reports_ports_crashes_and_stop_as_show23) { service_play_reports_ports_crashes_and_stop_as_show23(games::show21); }
TEST(show22_service_play_reports_ports_crashes_and_stop_as_show23) { service_play_reports_ports_crashes_and_stop_as_show23(games::show22); }

static void offline_play_starts_no_server_and_leaves_the_way_back_open(const games::game_descriptor& game)
{
    play_fixture f(game);
    f.modes("listen", "success");
    f.request.offline_only = true;
    f.options.ports = game.ports;
    const auto result = game.play(f.request, f.options);
    CHECK(result.message == std::string_view("finished"));
    CHECK(f.pid("engine-pid") && !f.pid("server-pid") && !fs::exists(f.ca()));
    CHECK(!fs::exists(f.request.install / "manifests/server-state-version.txt"));
}

TEST(show21_offline_play_starts_no_server_and_leaves_the_way_back_open) { offline_play_starts_no_server_and_leaves_the_way_back_open(games::show21); }
TEST(show22_offline_play_starts_no_server_and_leaves_the_way_back_open) { offline_play_starts_no_server_and_leaves_the_way_back_open(games::show22); }

TEST(show23_online_switch_defaults_on_independently_of_show24)
{
    std::optional<std::string> saved;
    const show24::online::property_load load = [&](const std::string& key)
    {
        CHECK(key == property_keys::SHOW23_PLAY_ONLINE);
        return saved;
    };
    CHECK(show24::online::enabled(load, games::show23));
    saved = "false";
    CHECK(!show24::online::enabled(load, games::show23));
    saved = "true";
    CHECK(show24::online::enabled(load, games::show23));
}

TEST(show23_online_account_is_positive_31_bit_and_can_use_the_servers_saved_name)
{
    using show24::online::parse_runtime_env;
    CHECK(parse_runtime_env("BB_LOCAL_ACCOUNT_ID=2147483647\nBB_USER_NAME=Saved_Name\n", "", games::show23));
    CHECK(!parse_runtime_env("BB_LOCAL_ACCOUNT_ID=2147483648\nBB_USER_NAME=Saved_Name\n", "", games::show23));
    CHECK(!parse_runtime_env("BB_LOCAL_ACCOUNT_ID=0\nBB_USER_NAME=Saved_Name\n", "", games::show23));
    CHECK(!parse_runtime_env("BB_LOCAL_ACCOUNT_ID=1\nBB_USER_NAME=Other_Name\n", online_name, games::show23));
}

TEST(show23_online_play_passes_the_account_and_stops_through_the_file)
{
    for (const bool saved_name : {false, true})
    {
        play_fixture f(games::show23);
        f.modes("stop-file", "success");
        capable_set(f);
        f.request.player_name = saved_name ? "" : online_name;
        f.request.online = online_launch{{}, f.request.player_name};
        const auto result = games::show23.play(f.request, f.options);
        CHECK(result.message == std::string_view("finished"));
        CHECK(read(f.profile() / "online-env") == "||||");
        CHECK(read(f.profile() / "server-env") == "|||||");
        CHECK(read(f.profile() / "server-online-option") == "unset");
        CHECK(read(f.profile() / "server-account") == "1234567|Local_Batter");
        CHECK(read(f.profile() / "engine-online") == "1234567|Local_Batter");
        CHECK(read(f.profile() / "engine-pvp-argument") == "no");
        CHECK(read(f.profile() / "server-stop-file") == utils::string::convert(f.request.server_stop_file.native()));
        CHECK(read(f.profile() / "server-stopped-by-file") == "yes");
        CHECK(!fs::exists(f.request.server_stop_file));
    }
}

TEST(show23_online_disabled_or_offline_forces_off_but_legacy_sets_keep_their_arguments)
{
    const auto offline = show24::online::connected(true);
    CHECK(!offline);
    for (const auto pick : {show24::online::choose(true, false, true),
                            show24::online::choose(true, true, offline),
                            show24::online::choose(false, true, true)})
    {
        play_fixture f(games::show23);
        f.modes("stop-file", "success");
        CHECK(!pick.online);
        if (pick.stop_file) capable_set(f);
        const auto result = games::show23.play(f.request, f.options);
        CHECK(result.message == std::string_view("finished"));
        CHECK(!fs::exists(f.profile() / "online-pid"));
        CHECK(read(f.profile() / "server-online-option") == (pick.stop_file ? "off" : "unset"));
        CHECK(fs::exists(f.profile() / "server-stop-file") == pick.stop_file);
        CHECK(fs::exists(f.profile() / "server-stopped-by-file") == pick.stop_file);
        CHECK(read(f.profile() / "engine-online") == "|Local Batter");
    }
}

TEST(show23_online_failed_query_keeps_the_set_policy_and_normal_engine_environment)
{
    for (const std::string_view mode : {"fail", "bad-number", "extra", "hang"})
    {
        play_fixture f(games::show23);
        f.modes("stop-file", "success");
        capable_set(f);
        f.request.player_name = online_name;
        f.request.online = online_launch{{}, online_name};
        write(f.request.install / "online-mode", mode);
        f.options.online_timeout = std::chrono::seconds(2);
        bool notice = false;
        f.options.online_fallback = [&](const char*) { notice = true; };
        const auto result = games::show23.play(f.request, f.options);
        CHECK(result.message == std::string_view("finished"));
        CHECK(f.terminated("online-pid"));
        CHECK(!notice);
        CHECK(read(f.profile() / "server-online-option") == "unset");
        CHECK(read(f.profile() / "engine-online") == "|Local_Batter");
        CHECK(read(f.profile() / "server-stopped-by-file") == "yes");
    }
}

TEST(show24_online_play_passes_the_account_and_stops_the_server_through_its_file)
{
    play_fixture f(games::show24);
    f.modes("stop-file", "success");
    online_on(f, "ok");
    const inherited_wave_two inherited;
    const auto result = games::show24.play(f.request, f.options);
    CHECK(result.message == std::string_view("finished"));
    // friend-runtime-env ran with the server's variables, before the server.
    CHECK(read(f.profile() / "online-env") == "127.0.0.1:9|Local_Batter|1|0100|");
    CHECK(read(f.profile() / "online-wave-two-env") == "||||||");
    CHECK(f.terminated("online-pid"));
    const auto engine = utils::string::convert((f.request.engine / "bb-probe.exe").native());
    CHECK(read(f.profile() / "server-env") == "127.0.0.1:9|" + online_pin + "|" + engine + "|1|1|Local_Batter");
    CHECK(read(f.profile() / "server-wave-two-env") == "||||||");
    CHECK(read(f.profile() / "engine-online") == "1234567|Local_Batter");
    CHECK(read(f.profile() / "engine-pvp-argument") == "yes");
    // The game exited by itself: the server stopped through the file (exit 0), and the file is gone.
    CHECK(read(f.profile() / "server-stop-file") == utils::string::convert(f.request.server_stop_file.native()));
    CHECK(read(f.profile() / "server-stopped-by-file") == "yes");
    CHECK(f.terminated("server-pid") && f.terminated("engine-pid"));
    CHECK(!fs::exists(f.request.server_stop_file));
}

TEST(show24_wave_two_play_passes_only_the_three_mode_switches_to_both_server_commands)
{
    play_fixture f(games::show24);
    f.modes("stop-file", "success");
    online_on(f, "ok", true);
    const inherited_wave_two inherited;
    const auto result = games::show24.play(f.request, f.options);
    CHECK(result.message == std::string_view("finished"));
    CHECK(read(f.profile() / "online-wave-two-env") == "1|1|1||||");
    CHECK(read(f.profile() / "server-wave-two-env") == "1|1|1||||");
}

TEST(show24_online_match_poller_caches_and_cancels_with_play)
{
    play_fixture f(games::show24);
    f.modes("match-poll", "hang");
    online_on(f, "ok");
    show24::online::match_poller poller;
    f.options.online_match = &poller;
    std::atomic_bool stopping{};
    f.options.stop = [&] { return stopping.load(); };
    std::optional<DWORD> server_code;
    f.options.server_ended = [&](auto code) { server_code = code; };

    CHECK(!poller.active() && !poller.cached());
    auto playing = std::async(std::launch::async, [&] { return games::show24.play(f.request, f.options); });
    const auto stop = utils::finally([&] { stopping = true; });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(12);
    const auto hanging = f.profile() / "match-hanging";
    while (!fs::exists(hanging) && playing.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready &&
           std::chrono::steady_clock::now() < deadline) Sleep(20);
    CHECK(fs::exists(hanging));

    const auto before_read = std::chrono::steady_clock::now();
    const auto cached = poller.cached();
    CHECK(std::chrono::steady_clock::now() - before_read < std::chrono::milliseconds(300));
    CHECK(poller.active() && cached && cached->mode == "dd_casual" && cached->since == 10);
    const auto before_stop = std::chrono::steady_clock::now();
    stopping = true;
    const auto result = playing.get();
    CHECK(std::chrono::steady_clock::now() - before_stop < std::chrono::milliseconds(1500));
    CHECK(result.message == std::string_view("stopped"));
    CHECK(server_code == DWORD{0} && read(f.profile() / "server-stopped-by-file") == "yes");
    CHECK(!poller.active() && !poller.cached());
}

TEST(show24_online_stop_creates_the_file_and_terminates_only_after_the_wait)
{
    play_fixture f(games::show24);
    f.modes("ignore-stop", "hang");
    online_on(f, "ok");
    f.options.server_stop_wait = std::chrono::milliseconds(1500);
    const auto limit = GetTickCount64() + 10000;
    f.options.stop = [&] { return fs::exists(f.profile() / "engine-online") || GetTickCount64() >= limit; };
    ULONGLONG stopping{}, saving{};
    f.options.phase = [&](auto phase)
    {
        if (phase == play_phase::stopping) stopping = GetTickCount64();
        if (phase == play_phase::saving) saving = GetTickCount64();
    };
    bool timed_out{};
    f.options.server_stop_timed_out = [&] { timed_out = true; };
    int ended{};
    std::optional<DWORD> ended_code{DWORD{7}};
    f.options.server_ended = [&](std::optional<DWORD> value) { ++ended; ended_code = value; };
    const auto result = games::show24.play(f.request, f.options);
    const auto waited = GetTickCount64() - stopping;
    CHECK(result.message == std::string_view("stopped"));
    CHECK(read(f.profile() / "server-saw-stop-file") == "yes");
    CHECK(!fs::exists(f.profile() / "server-stopped-by-file"));
    CHECK(stopping && waited >= 1400);
    // The status shows after about a second; the wait's end is reported.
    CHECK(saving && saving - stopping >= 900 && saving - stopping < 1400);
    CHECK(timed_out);
    CHECK(ended == 1 && !ended_code);
    CHECK(f.terminated("server-pid") && f.terminated("engine-pid"));
    CHECK(!fs::exists(f.request.server_stop_file));
}

TEST(show24_online_stop_exits_within_the_wait_without_terminating)
{
    play_fixture f(games::show24);
    f.modes("stop-file", "hang");
    online_on(f, "ok");
    const auto limit = GetTickCount64() + 10000;
    f.options.stop = [&] { return fs::exists(f.profile() / "engine-online") || GetTickCount64() >= limit; };
    ULONGLONG stopping{};
    f.options.phase = [&](auto phase) { if (phase == play_phase::stopping) stopping = GetTickCount64(); };
    const auto result = games::show24.play(f.request, f.options);
    CHECK(result.message == std::string_view("stopped"));
    CHECK(read(f.profile() / "server-stopped-by-file") == "yes");
    CHECK(stopping && GetTickCount64() - stopping < 8000);
    CHECK(f.terminated("server-pid"));
}

TEST(show24_capable_set_with_the_switch_off_adds_only_the_stop_file)
{
    play_fixture f(games::show24);
    f.modes("stop-file", "success");
    capable_set(f);
    const inherited_wave_two inherited;
    const auto result = games::show24.play(f.request, f.options);
    CHECK(result.message == std::string_view("finished"));
    CHECK(!f.pid("online-pid"));
    CHECK(read(f.profile() / "server-env") == "|||||");
    CHECK(read(f.profile() / "server-wave-two-env") == "||||||");
    CHECK(read(f.profile() / "engine-online") == "|Local Batter");
    CHECK(read(f.profile() / "engine-pvp-argument") == "no");
    CHECK(read(f.profile() / "server-stopped-by-file") == "yes");
}

TEST(show24intl_play_starts_the_local_service_only_for_server_sets)
{
    for (const bool offline : {false, true})
    {
        play_fixture f(games::show24intl);
        f.modes("listen", "success");
        f.request.offline_only = offline;
        const auto result = run_game_play(f.game, f.request, f.options);
        CHECK(result.message == std::string_view("finished"));
        CHECK(f.pid("engine-pid") && !f.pid("online-pid"));
        CHECK(bool(f.pid("server-pid")) == !offline);
        CHECK(fs::exists(f.ca()) == !offline);
    }
}

TEST(show24_set_without_the_capability_starts_the_server_as_before)
{
    play_fixture f(games::show24);
    f.modes("listen", "success");
    const auto result = games::show24.play(f.request, f.options);
    CHECK(result.message == std::string_view("finished"));
    CHECK(!fs::exists(f.profile() / "server-stop-file"));
    CHECK(read(f.profile() / "server-env") == "|||||");
    CHECK(read(f.profile() / "server-wave-two-env") == "||||||");
    CHECK(read(f.profile() / "engine-pvp-argument") == "no");
    CHECK(!f.pid("online-pid"));
}

TEST(show24_online_setup_failures_start_the_play_offline)
{
    for (const auto& [mode, expected] : std::initializer_list<std::pair<std::string_view, std::string_view>>{
        {"fail", "onlineExit"}, {"bad-number", "onlineOutput"}, {"missing", "onlineOutput"}, {"extra", "onlineOutput"}})
    {
        play_fixture f(games::show24);
        f.modes("stop-file", "success");
        online_on(f, mode);
        std::vector<std::string> fallbacks;
        f.options.online_fallback = [&](const char* code) { fallbacks.push_back(code); };
        const auto result = games::show24.play(f.request, f.options);
        // Play is not refused: the game starts offline, without the online variables.
        CHECK(result.message == std::string_view("finished"));
        CHECK(fallbacks.size() == 1 && fallbacks.front() == expected);
        CHECK(f.pid("online-pid") && f.terminated("online-pid"));
        CHECK(f.pid("prepare-pid") && f.terminated("prepare-pid"));
        CHECK(f.pid("server-pid") && f.terminated("server-pid"));
        CHECK(f.pid("engine-pid") && f.terminated("engine-pid"));
        CHECK(read(f.profile() / "server-env") == "|||||");
        CHECK(read(f.profile() / "server-wave-two-env") == "||||||");
        CHECK(read(f.profile() / "engine-online") == "|Local_Batter");
        CHECK(read(f.profile() / "engine-pvp-argument") == "no");
        CHECK(read(f.profile() / "server-stopped-by-file") == "yes");
        CHECK(!fs::exists(f.request.server_stop_file));
        CHECK(fs::exists(f.ca()));
    }
}

TEST(show24_online_setup_timeout_starts_the_play_offline)
{
    play_fixture f(games::show24);
    f.modes("stop-file", "success");
    online_on(f, "hang");
    f.options.online_timeout = std::chrono::seconds(1);
    std::vector<std::string> fallbacks;
    f.options.online_fallback = [&](const char* code) { fallbacks.push_back(code); };
    const auto result = games::show24.play(f.request, f.options);
    CHECK(result.message == std::string_view("finished"));
    CHECK(fallbacks.size() == 1 && fallbacks.front() == "onlineTimeout");
    CHECK(f.terminated("online-pid"));
    CHECK(f.pid("server-pid") && f.terminated("server-pid"));
    CHECK(f.pid("engine-pid") && f.terminated("engine-pid"));
    CHECK(read(f.profile() / "server-env") == "|||||");
    CHECK(read(f.profile() / "engine-pvp-argument") == "no");
}

#ifdef LAUNCHER_BUILD_TEST_HOOKS
TEST(test_hooks_reach_the_engine_and_never_the_server)
{
    play_fixture f(games::show24);
    f.modes("listen", "success");
    write(f.root / "test env.txt", "BB_AUDIO=none\nBB_PAD_FILE=pad script.txt\n");
    test_hooks::load({L"--test-env", (f.root / "test env.txt").native()}, true);
    const auto reset = utils::finally([] { test_hooks::load({}, false); });
    const auto result = games::show24.play(f.request, f.options);
    CHECK(result.message == std::string_view("finished"));
    CHECK(read(f.profile() / "engine-hooks") == "none|pad script.txt");
    CHECK(read(f.profile() / "server-hooks") == "||");
}
#endif

TEST(show24_online_slow_stop_shows_saving_and_exits_without_terminating)
{
    play_fixture f(games::show24);
    f.modes("slow-stop", "success");
    online_on(f, "ok");
    std::vector<play_phase> phases;
    f.options.phase = [&](auto phase) { phases.push_back(phase); };
    bool timed_out{};
    f.options.server_stop_timed_out = [&] { timed_out = true; };
    int ended{};
    std::optional<DWORD> code;
    f.options.server_ended = [&](std::optional<DWORD> value) { ++ended; code = value; };
    const auto result = games::show24.play(f.request, f.options);
    CHECK(result.message == std::string_view("finished"));
    CHECK(read(f.profile() / "server-stopped-by-file") == "yes");
    CHECK(std::ranges::find(phases, play_phase::saving) != phases.end());
    CHECK(!timed_out);
    CHECK(ended == 1 && code == DWORD{0});
}

TEST(show24_online_quick_stop_does_not_show_saving)
{
    play_fixture f(games::show24);
    f.modes("stop-file", "success");
    online_on(f, "ok");
    std::vector<play_phase> phases;
    f.options.phase = [&](auto phase) { phases.push_back(phase); };
    const auto result = games::show24.play(f.request, f.options);
    CHECK(result.message == std::string_view("finished"));
    CHECK(std::ranges::find(phases, play_phase::saving) == phases.end());
}

TEST(show24_online_closing_now_cuts_the_wait_short)
{
    play_fixture f(games::show24);
    f.modes("ignore-stop", "hang");
    online_on(f, "ok");
    f.options.server_stop_wait = std::chrono::seconds(30);
    const auto limit = GetTickCount64() + 10000;
    f.options.stop = [&] { return fs::exists(f.profile() / "engine-online") || GetTickCount64() >= limit; };
    std::atomic_bool saving{};
    f.options.phase = [&](auto phase) { if (phase == play_phase::saving) saving = true; };
    // The player closes again while the server saves: the wait ends at once and is not a timeout.
    f.options.stop_now = [&] { return saving.load(); };
    bool timed_out{};
    f.options.server_stop_timed_out = [&] { timed_out = true; };
    const auto started = GetTickCount64();
    const auto result = games::show24.play(f.request, f.options);
    CHECK(result.message == std::string_view("stopped"));
    CHECK(saving && !timed_out);
    CHECK(GetTickCount64() - started < 15000);
    CHECK(f.terminated("server-pid"));
}

#ifdef LAUNCHER_BUILD_TEST_HOOKS
TEST(test_hooks_innings_reach_the_server_only_with_online_play)
{
    for (const bool online : {true, false})
    {
        play_fixture f(games::show24);
        f.modes("stop-file", "success");
        if (online) online_on(f, "ok");
        else capable_set(f);
        write(f.root / "test env.txt", "SHOW24_PVP_INNINGS=3\nBB_AUDIO=none\n");
        test_hooks::load({L"--test-env", (f.root / "test env.txt").native()}, true);
        const auto reset = utils::finally([] { test_hooks::load({}, false); });
        const auto result = games::show24.play(f.request, f.options);
        CHECK(result.message == std::string_view("finished"));
        CHECK(read(f.profile() / "server-hooks") == (online ? "||3" : "||"));
        CHECK(read(f.profile() / "engine-hooks") == "none|");
    }
}
#endif
