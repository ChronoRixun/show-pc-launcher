#include "std_include.hpp"
#include "mods/roster_saves.hpp"
#include <WinSock2.h>
#include "play_session.hpp"
#include "child_process.hpp"
#include "card_import.hpp"
#include "updater/part_store.hpp"
#include "mods/game_mods.hpp"
#include "games/show24/online.hpp"
#include "games/show24/edition.hpp"
#include "test_hooks/test_env.hpp"

#include <WS2tcpip.h>
#include <iphlpapi.h>
#include <utils/string.hpp>
#include <utils/finally.hpp>
#include <utils/logger.hpp>
#include <utils/named_mutex.hpp>
#include <utils/test_instance.hpp>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstddef>
#include <format>
#include <mutex>
#include <regex>

#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ws2_32.lib")

namespace show23
{
    namespace
    {
        using namespace input_paths;
        using clock = std::chrono::steady_clock;

        struct winsock
        {
            WSADATA data{};
            bool ready = WSAStartup(MAKEWORD(2, 2), &data) == 0;
            ~winsock() { if (ready) WSACleanup(); }
        };

        struct socket_handle
        {
            SOCKET value = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            ~socket_handle() { if (value != INVALID_SOCKET) closesocket(value); }
        };

        // A game's server address in network order (127.0.0.1 for Show 23), or 0 when it is not loopback.
        std::uint32_t server_address(const games::game_descriptor& game)
        {
            in_addr parsed{};
            if (!game.server_host || inet_pton(AF_INET, game.server_host, &parsed) != 1 ||
                (ntohl(parsed.s_addr) >> 24) != 127) return 0;
            return parsed.s_addr;
        }

        sockaddr_in endpoint(std::uint32_t host, std::uint16_t port)
        {
            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_addr.s_addr = host;
            address.sin_port = htons(port);
            return address;
        }

        bool available(std::uint32_t host, std::uint16_t port)
        {
            const socket_handle s;
            if (s.value == INVALID_SOCKET) return false;
            const auto address = endpoint(host, port);
            BOOL exclusive = TRUE;
            return setsockopt(s.value, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                              reinterpret_cast<const char*>(&exclusive), sizeof(exclusive)) == 0 &&
                bind(s.value, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0;
        }

        bool connected(std::uint32_t host, std::uint16_t port)
        {
            const socket_handle s;
            if (s.value == INVALID_SOCKET) return false;
            const auto address = endpoint(host, port);
            u_long nonblocking = 1;
            if (ioctlsocket(s.value, FIONBIO, &nonblocking) != 0) return false;
            if (connect(s.value, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0) return true;
            if (WSAGetLastError() != WSAEWOULDBLOCK) return false;
            WSAPOLLFD status{s.value, POLLWRNORM, 0};
            int error{};
            int size = sizeof(error);
            return WSAPoll(&status, 1, 50) == 1 &&
                getsockopt(s.value, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &size) == 0 && !error;
        }

        bool owns_listeners(DWORD pid, std::uint32_t host, const std::array<std::uint16_t, 2>& ports)
        {
            DWORD bytes{};
            if (GetExtendedTcpTable(nullptr, &bytes, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0) != ERROR_INSUFFICIENT_BUFFER)
                return false;
            // The table can grow while obtaining it.
            for (int retry = 0; retry < 3 && bytes <= 8 * 1024 * 1024; ++retry)
            {
                std::vector<std::byte> buffer(bytes);
                const auto status = GetExtendedTcpTable(buffer.data(), &bytes, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0);
                if (status == ERROR_INSUFFICIENT_BUFFER) continue;
                if (status != NO_ERROR) return false;
                const auto& table = *reinterpret_cast<const MIB_TCPTABLE_OWNER_PID*>(buffer.data());
                const auto rows = std::span(table.table, table.dwNumEntries);
                return std::ranges::all_of(ports, [&](auto port)
                {
                    return !port || std::ranges::any_of(rows, [&](const auto& row)
                    {
                        return row.dwOwningPid == pid && row.dwLocalAddr == host &&
                            ntohs(static_cast<u_short>(row.dwLocalPort)) == port;
                    });
                });
            }
            return false;
        }

        std::string log_suffix()
        {
            SYSTEMTIME now{};
            GetSystemTime(&now);
            static std::atomic_uint sequence{};
            return std::format("{:04}{:02}{:02}-{:02}{:02}{:02}-{}-{}.log", now.wYear, now.wMonth, now.wDay,
                now.wHour, now.wMinute, now.wSecond, GetCurrentProcessId(), ++sequence);
        }

        handle open_log(const fs::path& path, SECURITY_ATTRIBUTES& inherit)
        {
            return handle(CreateFileW(extended(path).c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherit, CREATE_NEW,
                                      FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        }

        // Printable UTF-8, even if the child used a different encoding or the text began mid-character.
        std::string readable(std::string text)
        {
            std::erase_if(text, [](unsigned char c) { return c < 32 && c != '\n' && c != '\r' && c != '\t'; });
            if (text.empty()) return {};
            const auto size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
            if (!size) return {};
            std::wstring wide(size, L'\0');
            MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), size);
            return utils::string::convert(wide);
        }

        std::string tail(const fs::path& path)
        {
            const auto file = inspect(path, false, true);
            if (!file.present || !file.length || file.error != path_error::none || file.directory) return {};
            std::string text(static_cast<std::size_t>((std::min)(file.length, std::uint64_t{32 * 1024})), '\0');
            if (!read_at(file.pins.back().get(), file.length - text.size(), text)) return {};
            while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
            std::size_t lines{};
            for (std::size_t pos = text.size(); pos > 0; --pos)
                if (text[pos - 1] == '\n' && ++lines == 20) { text.erase(0, pos); break; }
            return readable(std::move(text));
        }

        bool plain_file(const location& file)
        {
            return file.present && !file.directory && file.error == path_error::none;
        }

        bool seed_config(const fs::path& package, const location& profile, const fs::path& name)
        {
            bool present{};
            {
                const auto current = inspect(profile.path / name, true);
                if (current.error != path_error::none || current.directory) return false;
                if (current.length != 0) return true;
                present = current.present;
            }
            const auto source = inspect(package / name, false, true);
            if (plain_file(source) && source.length && source.length <= 1024 * 1024)
            {
                std::string bytes(static_cast<std::size_t>(source.length), '\0');
                const auto policy = present ? write_policy::replace_empty : write_policy::create_only;
                if (read_at(source.pins.back().get(), 0, bytes) && atomically_write(profile, name, bytes, policy))
                    return true;
            }
            // An existing empty file is usable. If the file was missing, accept a file created meanwhile.
            return present || plain_file(inspect(profile.path / name));
        }

        // The last lines of a child's diagnostics, printable and at most 20 lines.
        std::string last_lines(std::string text)
        {
            while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
            std::size_t lines{};
            for (std::size_t pos = text.size(); pos > 0; --pos)
                if (text[pos - 1] == '\n' && ++lines == 20) { text.erase(0, pos); break; }
            std::erase_if(text, [](unsigned char c) { return (c < 32 && c != '\n' && c != '\r' && c != '\t') || c >= 127; });
            return text;
        }

        struct pipe_pair
        {
            handle read, write;

            bool open(SECURITY_ATTRIBUTES& inherit)
            {
                HANDLE reader{}, writer{};
                if (!CreatePipe(&reader, &writer, &inherit, 0)) return false;
                read = handle(reader);
                write = handle(writer);
                return SetHandleInformation(reader, HANDLE_FLAG_INHERIT, 0) != FALSE;
            }

            // Appends what is waiting; false once more than `limit` bytes arrived.
            bool drain(std::string& into, std::size_t limit) const
            {
                for (;;)
                {
                    DWORD waiting{};
                    if (!PeekNamedPipe(read.get(), nullptr, 0, nullptr, &waiting, nullptr) || !waiting) return true;
                    char buffer[512];
                    DWORD got{};
                    if (!ReadFile(read.get(), buffer, (std::min)(waiting, DWORD{sizeof(buffer)}), &got, nullptr) || !got)
                        return true;
                    into.append(buffer, got);
                    if (into.size() > limit) return false;
                }
            }
        };

        void set_variable(std::vector<environment_entry>& environment, const std::wstring& name, const std::wstring& value)
        {
            std::erase_if(environment, [&](const auto& entry)
            {
                return CompareStringOrdinal(entry.first.c_str(), -1, name.c_str(), -1, TRUE) == CSTR_EQUAL;
            });
            environment.emplace_back(name, value);
        }
    }

    server_stop stop_server_with_file(const child_process& server, const fs::path& stop_file,
                                      const std::chrono::milliseconds wait, const std::function<void()>& slow,
                                      const std::function<bool()>& cut)
    {
        if (!server.running()) return server_stop::exited;
        {
            const handle file(CreateFileW(extended(stop_file).c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                          nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
            if (!file) return server_stop::no_file;
        }
        const auto start = clock::now();
        bool reported{};
        while (server.running())
        {
            if (cut && cut()) return server_stop::cut;
            const auto now = clock::now();
            if (now - start >= wait) return server_stop::timed_out;
            if (!reported && now - start >= std::chrono::seconds(1))
            {
                reported = true;
                if (slow) slow();
            }
            Sleep(50);
        }
        return server_stop::exited;
    }

    std::string speed_switch(const fs::path& install, launch_plan* plan)
    {
        if (install.empty()) return "none";
        const auto file = input_paths::inspect(install / "data/profiles/default/engine/speed-switch.txt", true, true);
        const auto ignored = [plan](const char* reason)
        {
            if (plan) utils::logger::write("speed switch file ignored: {}", reason);
            return std::format("ignored ({})", reason);
        };
        if (file.error == input_paths::path_error::reparse) return ignored("reparse point");
        if (file.error != input_paths::path_error::none) return ignored("unavailable");
        if (!file.present) return "none";
        if (file.directory) return ignored("directory");
        if (file.links != 1) return ignored("multiple links");
        if (file.length > 64) return ignored("too large");
        std::string text(static_cast<std::size_t>(file.length), '\0');
        if (!input_paths::read_at(file.pins.back().get(), 0, text)) return ignored("read failed");
        if (text.ends_with("\r\n")) text.resize(text.size() - 2);
        else if (text.ends_with('\n')) text.pop_back();
        std::uint64_t value{};
        const auto end = text.data() + text.size();
        const auto parsed = std::from_chars(text.data(), end, value);
        if (parsed.ec != std::errc{} || parsed.ptr != end) return ignored("invalid decimal");
        if (plan)
        {
            plan->environment.emplace_back(L"BB_TOGGLE_FILE", file.path.native());
            utils::logger::write("speed switch file in use");
        }
        return "in use";
    }

    launch_plan build_launch_plan(const play_request& request, const launch_paths& paths)
    {
        std::vector<std::wstring> arguments{paths.boot.native(), L"--content-profile", paths.content.native(),
            L"--app0", paths.base.native(), L"--user", paths.user.native(),
            L"--timeout", L"0"};
        if (!request.offline_only) arguments.insert(arguments.end(), {L"--show23-local-ca", paths.certificate.native()});
        std::vector<environment_entry> environment{
            {L"BB_CONFIG", (paths.engine_profile / "bbport.ini").native()},
            {L"BB_INPUT_CONFIG", (paths.engine_profile / "input.ini").native()},
            {L"BB_GPU_USER_DIR", paths.user.native()},
            {L"BB_VBLANK_HZ", L"0"},
            {L"BB_FPS_LIMIT", L"120"},
            {L"BB_PRESENT_MODE", L"Mailbox"},
            {L"BB_READBACK_SMALL_BUFFERS", L"1"},
            {L"BB_READBACK_SMALL_GATE", L"1"},
            {L"BB_READBACK_SMALL_MAX", L"4096"},
            {L"BB_READBACK_TARGETS", L"256x512"},
            {L"BB_UPNP", L"0"},
            {L"BB_LOG_BUFFER", L"1"},
            {L"BB_WINDOW_SIZE", std::format(L"{}x{}", request.display_resolution.width, request.display_resolution.height)},
            {L"BB_FULLSCREEN", request.fullscreen ? L"1" : L"0"},
            {L"BB_USER_NAME", request.player_name.empty() ? L"Player" : utils::string::convert(request.player_name)},
            {L"TEMP", paths.logs.native()},
            {L"TMP", paths.logs.native()},
        };
        if (const auto& versus = request.versus)
        {
            const auto host = versus->role == versus_launch::side::host;
            auto mode = std::wstring(host ? L"host:" : L"join:") + utils::string::convert(versus->peer);
            if (!host && versus->peer_port != 3450) mode += L":" + std::to_wstring(versus->peer_port);
            arguments.insert(arguments.end(), {L"--show23-versus", std::move(mode)});
            if (versus->local_port != 3450)
                arguments.insert(arguments.end(), {L"--show23-versus-port", std::to_wstring(versus->local_port)});
            arguments.insert(arguments.end(), {L"--show23-versus-result", versus->result.native()});
            if (!versus->bind.empty()) environment.emplace_back(L"BB_SHOW23_BIND", utils::string::convert(versus->bind));
        }
        return {paths.executable, paths.executable.parent_path(), std::move(arguments), std::move(environment), L"BB_"};
    }

#ifdef LAUNCHER_UPDATE_FIXTURE
    static bool fixture_ports(play_options& configured);
#endif

    bool local_server_ports_available(const games::game_descriptor& game)
    {
        const winsock network;
        const auto host = server_address(game);
        auto ports = game.ports;
#ifdef LAUNCHER_UPDATE_FIXTURE
        // A test instance's server uses the ports it was given, so the card import checks those.
        if (utils::test_instance::active())
        {
            play_options configured;
            if (!fixture_ports(configured)) return false;
            ports = configured.ports;
        }
#endif
        return network.ready && std::ranges::all_of(ports, [host](auto port) { return available(host, port); });
    }

    const char* phase_name(play_phase phase)
    {
        return std::array{"idle", "checking", "preparing", "certificates", "server", "playing", "stopping", "saving", "editionBuild", "editionOriginals"}[static_cast<std::size_t>(phase)];
    }

    std::string edition_refusal(const fs::path& path)
    {
        constexpr std::string_view prefix = "ERROR: International Classic";
        constexpr std::uint64_t limit = 64ull * 1024 * 1024;
        constexpr std::size_t line_limit = 4096;
        const auto file = inspect(path, false, true);
        if (!file.present || file.directory || file.error != path_error::none) return {};
        std::string block, line;
        for (std::uint64_t at = 0, size = (std::min)(file.length, limit); at < size; at += block.size())
        {
            block.resize(static_cast<std::size_t>((std::min)(size - at, std::uint64_t{64 * 1024})));
            if (!read_at(file.pins.back().get(), at, block)) return {};
            for (const auto c : block)
            {
                if (c != '\n' && c != '\r')
                {
                    if (line.size() < line_limit) line += c;
                    continue;
                }
                if (line.starts_with(prefix)) return readable(std::move(line));
                line.clear();
            }
        }
        return line.starts_with(prefix) ? readable(std::move(line)) : std::string{};
    }

    static play_result run_game(const games::game_descriptor& game, const play_request& request, const play_options& options)
    {
        const auto stopped = [&] { return options.stop && options.stop(); };
        const auto phase = [&](play_phase next) { if (options.phase) options.phase(next); };
        const auto profile = inspect(request.install / "data/profiles/default");
        const auto server_data = inspect(request.install / "data/profiles/default/server");
        const auto logs = inspect(request.install / "data/logs");
        const auto exe = inspect(request.engine / game.engine_executable, false, true);
        const auto preparer = inspect(request.engine / game.preparer, false, true);
        const auto python = inspect(request.python, false, true);
        const auto script = inspect(request.server, false, true);
        const auto source = inspect(request.base / game.source_executable, false, true);
        if (!profile.directory || !server_data.directory || !logs.directory ||
            !plain_file(exe) || !plain_file(preparer) || !plain_file(python) || !plain_file(script) || !plain_file(source))
            return {"paths"};

        const bool use_server = !request.offline_only;
        std::optional<winsock> network;
        std::uint32_t host{};
        if (use_server)
        {
            network.emplace();
            host = server_address(game);
            if (!network->ready || !host) return {"network"};
            for (const auto port : options.ports)
                if (port && !available(host, port)) return {"port", port};
        }
        if (stopped()) return {"stopped"};

        SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
        const handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                      &inherit, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!input) return {"logs"};

        constexpr auto manifest_variable = L"BB_MODS_MANIFEST";
        const bool show23_capable = &game == &games::show23 && !request.server_stop_file.empty();
        const auto ignored_prefix = game.server_ignored_prefix ? game.server_ignored_prefix : L"";
        bool online = use_server && request.online.has_value();
        std::optional<show24::online::runtime_values> online_values;
        const auto apply_account = [&](std::vector<environment_entry>& environment)
        {
            if (!online_values) return;
            set_variable(environment, L"BB_LOCAL_ACCOUNT_ID", utils::string::convert(online_values->account_id));
            set_variable(environment, L"BB_USER_NAME", utils::string::convert(online_values->user_name));
        };
        const auto server_environment = [&](bool with_manifest, const fs::path& manifest)
        {
            std::vector<environment_entry> environment;
            for (const auto& [name, value] : game.server_environment) environment.emplace_back(name, value);
            if (show23_capable && request.online)
            {
                if (show24::online::valid_name(request.online->name))
                    environment.emplace_back(L"BB_USER_NAME", utils::string::convert(request.online->name));
                apply_account(environment);
            }
            else if (online && request.online)
            {
                for (const auto& entry : request.online->server_variables) set_variable(environment, entry.first, entry.second);
#ifdef LAUNCHER_BUILD_TEST_HOOKS
                // Rehearsal builds: the server variable of --test-env, with online play only.
                for (const auto& [name, value] : test_hooks::server_variables()) set_variable(environment, name, value);
#endif
            }
            if (with_manifest && &game == &games::show24intl)
                environment.emplace_back(manifest_variable, (manifest.empty() ? show24::edition::manifest_path(request) : manifest).native());
            if (with_manifest && (&game == &games::show23 || &game == &games::show24))
                environment.emplace_back(manifest_variable, manifest.native());
            return environment;
        };

        // Ask on each Play. Show 23 keeps the set's online policy if the account is unavailable.
        if (online && request.online)
        {
            const auto fallback = [&](const char* code, std::string errors = {})
            {
                if (show23_capable)
                {
                    utils::logger::write("show23: friend-runtime-env unavailable ({})", code);
                    return;
                }
                if (!errors.empty())
                {
                    // Keep this one event on one log line so Support can remove its entire stderr field.
                    std::replace(errors.begin(), errors.end(), '\n', ' ');
                    std::replace(errors.begin(), errors.end(), '\r', ' ');
                    utils::logger::write("show24: online play could not start ({}): {}", code, errors);
                }
                online = false;
                online_values.reset();
                if (options.online_fallback) try { options.online_fallback(code); } catch (...) {}
            };
            pipe_pair out, err;
            if (!out.open(inherit) || !err.open(inherit)) fallback("onlineLaunch");
            else
            {
                child_process query;
                const std::array args{std::wstring(L"-B"), script.path.native(), std::wstring(L"friend-runtime-env"),
                    std::wstring(L"--install"), request.install.native()};
                const auto environment = server_environment(true, {});
                if (!query.start(python.path, script.path.parent_path(), args, input.get(), out.write.get(), err.write.get(),
                    true, environment, ignored_prefix))
                    fallback("onlineLaunch");
                else
                {
                    out.write = {};
                    err.write = {};
                    std::string output, errors;
                    bool fits = true;
                    const auto end = clock::now() + options.online_timeout;
                    for (;;)
                    {
                        const auto running = query.running();
                        fits = out.drain(output, 4096) && err.drain(errors, 64 * 1024) && fits;
                        if (!running || !fits || stopped() || clock::now() >= end) break;
                        Sleep(20);
                    }
                    const auto code = query.exit_code();
                    query.stop();
                    if (stopped()) return {"stopped"};
                    if (!fits) fallback("onlineOutput", last_lines(std::move(errors)));
                    else if (!code) fallback("onlineTimeout");
                    else if (*code) fallback("onlineExit", last_lines(std::move(errors)));
                    else
                    {
                        online_values = show24::online::parse_runtime_env(output, request.online->name, game);
                        if (!online_values) fallback("onlineOutput", last_lines(std::move(errors)));
                    }
                }
            }
        }
        if (stopped()) return {"stopped"};

        const auto suffix = log_suffix();
        const auto package = exe.path.parent_path();
        const auto engine_profile = ensure_directory(profile.path / "engine");
        if (engine_profile.error != path_error::none || !engine_profile.directory ||
            !seed_config(package, engine_profile, "bbport.ini") || !seed_config(package, engine_profile, "input.ini"))
            return {"engineProfile"};
        if (game.roster_saves && game.roster_saves->single_active)
        {
            const auto recovered = roster_saves::list(roster_saves::folders(request.install, game));
            if (!recovered.error.empty())
            {
                utils::logger::write("{}: roster check failed: {}", game.key, recovered.log_detail());
                return {"rosterRecovery"};
            }
        }
        const auto user = ensure_directory(engine_profile.path / "user");
        if (user.error != path_error::none || !user.directory) return {"engineProfile"};

        phase(play_phase::preparing);
        if (stopped()) return {"stopped"};
        const auto prepare_log = logs.path / ("prepare-" + suffix);
        auto result_path = prepare_log;
        result_path.replace_extension(".txt");
        child_process preparation;
        {
            const auto output = open_log(prepare_log, inherit);
            const std::array args{std::wstring(L"-B"), std::wstring(L"-X"), std::wstring(L"utf8"),
                std::wstring(L"-u"), preparer.path.native(), request.install.native(),
                std::wstring(L"--launcher-result"), result_path.native()};
            if (!output || !preparation.start(python.path, package, args, input.get(), output.get(), true))
                return {"prepareLaunch"};
        }
        while (preparation.running() && !stopped()) Sleep(30);
        const auto preparation_code = preparation.exit_code();
        preparation.stop();
        if (stopped()) return {"stopped"};
        if (!preparation_code || *preparation_code) return {"prepareExit", preparation_code.value_or(0), tail(prepare_log)};
        const auto result = inspect(result_path, false, true);
        if (!plain_file(result) || !result.length || result.length > 128) return {"prepareOutput", 0, tail(prepare_log)};
        std::string cache_key(static_cast<std::size_t>(result.length), '\0');
        static const std::regex cache_name(R"(v[0-9]+-[0-9a-f]{64}-[0-9a-f]{16})");
        if (!read_at(result.pins.back().get(), 0, cache_key) || !std::regex_match(cache_key, cache_name))
            return {"prepareOutput", 0, tail(prepare_log)};
        const auto cache = request.install / game.engine_cache / cache_key;
        const auto boot = inspect(cache / "boot-linked.bin", false, true);
        const auto content = inspect(cache / "content.bin", false, true);
        if (!plain_file(boot) || !boot.length || !plain_file(content) || !content.length)
            return {"prepareOutput", 0, tail(prepare_log)};
        if (stopped()) return {"stopped"};

        const auto run_server = [&](child_process& child, bool prepare, const fs::path& log,
                                    const fs::path& manifest = {})
        {
            const auto output = open_log(log, inherit);
            auto args = game.build_server_arguments
                ? game.build_server_arguments(request, server_data.path, options.ports.front(), prepare)
                // UTF-8: the server prints its folders, and a name outside the Windows language would end it.
                : std::vector<std::wstring>{L"-X", L"utf8", script.path.native(), prepare ? L"gen-certs" : L"run",
                    L"--install", request.install.native()};
            if (!prepare && !request.server_stop_file.empty())
                args.push_back(L"--stop-file=" + request.server_stop_file.native());
            if (!prepare && show23_capable && !request.online) args.emplace_back(L"--online=off");
            // gen-certs gets the game's own variables only, as before online play.
            std::vector<environment_entry> environment;
            if (prepare) for (const auto& [name, value] : game.server_environment) environment.emplace_back(name, value);
            else environment = server_environment(true, manifest);
            return output && child.start(python.path, script.path.parent_path(), args, input.get(), output.get(), true,
                environment, ignored_prefix);
        };
        const auto ca = server_data.path / game.server_credentials;
        bool has_ca{};
        if (use_server)
        {
            const auto initial_ca = inspect(ca, true);
            if (initial_ca.error != path_error::none || initial_ca.directory) return {"certificate"};
            has_ca = initial_ca.present;
        }
        if (use_server && !has_ca)
        {
            phase(play_phase::certificates);
            const auto log = logs.path / ("server-certs-" + suffix);
            child_process generator;
            if (!run_server(generator, true, log)) return {"certLaunch"};
            const auto end = clock::now() + options.ready_timeout;
            while (generator.running() && !stopped() && clock::now() < end) Sleep(30);
            const auto code = generator.exit_code();
            generator.stop();
            if (stopped()) return {"stopped"};
            if (!code) return {"certTimeout", 0, tail(log)};
            if (*code) return {"certExit", *code, tail(log)};
            const auto generated = inspect(ca, false, true);
            if (!plain_file(generated) || !generated.length) return {"certificate", 0, tail(log)};
        }

        if (stopped()) return {"stopped"};
        const auto server_log = logs.path / ("server-console-" + suffix);
        if (use_server && !parts::remember_server_state_version(request.install, request.server_version))
            return {"runtime", 0, "Could not record the local server's progress version."};
        fs::path manifest_file;
        const auto remove_mod_manifest = utils::finally([&]
        {
            if (!manifest_file.empty()) DeleteFileW(extended(manifest_file).c_str());
        });
        location mod_manifest;
        if (game.mods && !request.mod_manifest.empty())
        {
            const auto folder = inspect(&game == &games::show24intl ? request.install / "data" : game_mods::mods_folder(request.install));
            const auto name = fs::path(".overlay-" + suffix + ".txt");
            if (!atomically_write(folder, name, request.mod_manifest))
                return {"modPack", 0, "Could not write the mod manifest."};
            manifest_file = folder.path / name;
            mod_manifest = inspect(manifest_file, false, true);
            if (!plain_file(mod_manifest)) return {"modPack", 0, "Could not open the mod manifest."};
        }
        child_process server, engine;
        auto* const match = online && &game == &games::show24 ? options.online_match : nullptr;
        // A server with a stop file that has come up is stopped through the file: it may be settling a
        // finished online game. Before it listens there is nothing to settle, so it is stopped at once.
        bool server_listening{}, server_started{};
        std::optional<DWORD> ended_code;
        const auto stop_server = [&]() noexcept
        {
            const auto& stop_file = request.server_stop_file;
            const auto report = utils::finally([&]
            {
                if (!server_started) return;
                server_started = false;
                // After stop() the server has exited (exit code) or the launcher ended it.
                if (options.server_ended) try { options.server_ended(ended_code); } catch (...) {}
            });
            try
            {
                if (!stop_file.empty() && server_listening && server.running() &&
                    stop_server_with_file(server, stop_file, options.server_stop_wait,
                        [&] { phase(play_phase::saving); }, options.stop_now) == server_stop::timed_out &&
                    options.server_stop_timed_out)
                    options.server_stop_timed_out();
            }
            catch (...) {}
            ended_code = server.exit_code();
            server.stop();
            try { if (!stop_file.empty()) DeleteFileW(extended(stop_file).c_str()); }
            catch (...) {}
        };
        const auto stop_processes = [&]
        {
            if (match) match->cancel();
            engine.stop();
            stop_server();
        };
        // Wait for both process trees before releasing the pin and deleting the manifest.
        const auto stop_children = utils::finally([&]
        {
            stop_processes();
            if (match) match->join();
        });
        location certificate;
        if (use_server)
        {
            phase(play_phase::server);
            // A stop file left from an earlier session must not stop this one (the server removes it too).
            if (!request.server_stop_file.empty()) DeleteFileW(extended(request.server_stop_file).c_str());
            if (!run_server(server, false, server_log, mod_manifest.path)) return {"serverLaunch"};
            server_started = true;
            const auto deadline = clock::now() + options.ready_timeout;
            while (!stopped() && server.running() && clock::now() < deadline)
            {
                if (owns_listeners(server.id(), host, options.ports) &&
                    std::ranges::all_of(options.ports, [host](auto port) { return !port || connected(host, port); }))
                {
                    server_listening = true;
                    break;
                }
                Sleep(100);
            }
            if (stopped()) return {"stopped"};
            if (!server.running())
            {
                const auto code = server.exit_code().value_or(0);
                stop_server();
                return {"serverExit", code, tail(server_log)};
            }
            if (!server_listening)
            {
                stop_server();
                const auto waited = std::chrono::ceil<std::chrono::seconds>(options.ready_timeout).count();
                return {"serverTimeout", static_cast<std::uint32_t>(waited), tail(server_log)};
            }

            certificate = inspect(ca, false, true);
            if (!plain_file(certificate) || !certificate.length)
            {
                stop_server();
                return {"certificate", 0, tail(server_log)};
            }
            if (stopped()) return {"stopped"};
        }

        if (match) match->start(options.ports.back());
        const auto engine_log = logs.path / ("engine-" + suffix);
        // An engine whose preparation wrote the game's trophy set gets it (Show 24); Show 23's plan ignores it.
        const auto trophies = inspect(cache / "trophy" / "trophies.txt", false, true);
        // A failed online setup is an offline Play: the engine is not asked for its session hooks.
        auto launch_request = request;
        if (!online) launch_request.online.reset();
        auto plan = game.build_launch_plan(launch_request, {exe.path, boot.path, content.path,
            source.path.parent_path(), engine_profile.path, user.path, certificate.path, logs.path,
            plain_file(trophies) ? trophies.path.parent_path() : fs::path{}, options.ports.front()});
        if (!mod_manifest.path.empty())
            plan.environment.emplace_back(manifest_variable, mod_manifest.path.native());
        apply_account(plan.environment);
        speed_switch(request.install, &plan);
#ifdef LAUNCHER_BUILD_TEST_HOOKS
        // Rehearsal builds: the engine variables of --test-env (names only in the log).
        if (const auto& extra = test_hooks::engine_variables(); !extra.empty())
        {
            for (const auto& [name, value] : extra) set_variable(plan.environment, name, value);
            utils::logger::write("{}: engine environment from --test-env: {}", std::string_view(test_hooks::marker), test_hooks::names());
        }
#endif
        {
            const auto output = open_log(engine_log, inherit);
            if (!output || !engine.start(plan.executable, plan.directory, plan.arguments, input.get(), output.get(),
                utils::test_instance::active(), plan.environment, plan.ignored_environment_prefix))
                return {"engineLaunch"};
        }
        if (options.engine_started && !stopped()) options.engine_started(engine);
        phase(play_phase::playing);
        while (engine.running() && (!use_server || server.running()) && !stopped()) Sleep(50);
        const auto engine_running = engine.running();
        const auto code = engine.exit_code();
        const auto server_code = server.exit_code().value_or(0);
        phase(play_phase::stopping);
        if (engine_running)
            if (const auto waited = saves::wait_until_quiet({user.path / "savedata", user.path / "download0", user.path / "download1"},
                [&] { return !engine.running() || (options.stop_now && options.stop_now()); }, options.save_quiet); waited >= std::chrono::milliseconds(500))
                utils::logger::write("{}: Stop waited {} ms for a save", game.key, waited.count());
        stop_processes();
        if (stopped()) return {"stopped"};
        if (use_server && engine_running && !code) return {"serverExit", server_code, tail(server_log)};
        if (!code) return {"engineLaunch"};
        if (!*code) return {"finished"};
        auto log = tail(engine_log);
        if (game.server_files.international_classic)
            if (const auto refusal = edition_refusal(engine_log); !refusal.empty() && log.find(refusal) == log.npos)
                log = refusal + '\n' + log;
        return {"engineExit", *code, std::move(log)};
    }

#ifdef LAUNCHER_UPDATE_FIXTURE
    // A test instance may move the local server's two ports (LAUNCHER_FIXTURE_SERVER_PORTS=a,b).
    static bool fixture_ports(play_options& configured)
    {
        char text[32]{};
        const auto length = GetEnvironmentVariableA("LAUNCHER_FIXTURE_SERVER_PORTS", text, sizeof(text));
        if (!length) return true;
        if (length >= sizeof(text)) return false;
        const std::string_view value(text, length);
        const auto separator = value.find(',');
        if (separator == value.npos) return false;
        const std::array fields{value.substr(0, separator), value.substr(separator + 1)};
        for (std::size_t i = 0; i < fields.size(); ++i)
        {
            const auto field = fields[i];
            auto& port = configured.ports[i];
            const auto parsed = std::from_chars(field.data(), field.data() + field.size(), port);
            if (parsed.ec != std::errc{} || parsed.ptr != field.data() + field.size() || port < 1024) return false;
        }
        return configured.ports[0] != configured.ports[1];
    }
#endif

    // Why Play could not take the activity lock: what of this launcher holds it, else another program.
    static play_result activity_refusal(const activity holder)
    {
        switch (holder)
        {
        case activity::cards: return {"busyCards"};
        case activity::play: return {"busyPlay"};
        case activity::runtime: return {"busyRuntime"};
        default: return {"busyOther"};
        }
    }

    play_result run_play(const play_request& request, const play_options& options)
    {
        // An activity that is finishing (an import writing its last page, a runtime change) lets go.
        const activity_lock held(activity::play, options.activity_wait);
        if (!held) return activity_refusal(activity_lock::holder());
#ifdef LAUNCHER_UPDATE_FIXTURE
        if (!request.offline_only && utils::test_instance::active())
        {
            auto configured = options;
            if (!fixture_ports(configured)) return {"port"};
            return run_game(games::show23, request, configured);
        }
#endif
        return run_game(games::show23, request, options);
    }

    play_result run_game_play(const games::game_descriptor& game, const play_request& request, const play_options& options)
    {
#ifdef LAUNCHER_UPDATE_FIXTURE
        if (!request.offline_only && utils::test_instance::active())
        {
            auto configured = options;
            if (!fixture_ports(configured)) return {"port"};
            if (!game.ports.back()) configured.ports.back() = 0;
            return run_game(game, request, configured);
        }
#endif
        return run_game(game, request, options);
    }

    std::chrono::milliseconds server_ready_timeout(const bool slow)
    {
        return slow ? std::chrono::seconds(300) : std::chrono::seconds(60);
    }

#ifdef LAUNCHER_UPDATE_FIXTURE
    play_result run_fixture_play(const play_request& request, const play_options& options)
    {
        utils::named_mutex activity(games::fixture.activity_mutex);
        if (!activity.try_lock(options.activity_wait)) return {"busyOther"};
        std::unique_lock lock(activity, std::adopt_lock);
        auto configured = options;
        if (!fixture_ports(configured)) return {"port"};
        configured.ready_timeout = std::chrono::seconds(10);
        return run_game(games::fixture, request, configured);
    }
#endif
}
