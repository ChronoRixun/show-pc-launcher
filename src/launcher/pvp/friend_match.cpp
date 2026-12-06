#include "std_include.hpp"
#include <WinSock2.h>
#include "friend_match.hpp"
#include "lobby.hpp"
#include "match_code.hpp"
#include "versus_result.hpp"
#include "cef/cef_ui.hpp"
#include "games/show23/fingerprint.hpp"
#include "migration/import.hpp"
#include "show23/player_name.hpp"
#include "updater/launcher_update.hpp"

#include <iphlpapi.h>
#include <utils/properties.hpp>
#include <utils/property_keys.hpp>
#include <utils/test_instance.hpp>

#include <array>
#include <thread>

#pragma comment(lib, "iphlpapi.lib")

namespace pvp::friend_match
{
    namespace
    {
        using namespace std::chrono_literals;

        enum class phase { idle, preparing, hosting, connecting, waiting, accepted, starting, playing };
        constexpr std::array<const char*, 8> phase_names{
            "idle", "preparing", "hosting", "connecting", "waiting", "accepted", "starting", "playing"};

        struct address_row
        {
            ipv4 address;
            const char* kind;
        };

        struct match_state
        {
            std::mutex mutex;
            hooks game;
            phase now = phase::idle;
            std::string role;
            std::string error, error_part;
            unsigned host_protocol{};
            std::uint16_t port = default_port;
            std::vector<address_row> addresses;
            std::string digest, invitation;
            lobby::connection_id connection{}, start_requested{};
            bool has_peer{};
            ipv4 peer;
            std::string peer_player;
            std::string refused_reason, refused_part;
            ipv4 refused_peer;
            unsigned refusals{};
            versus_result match;
            std::string outcome, play_result;
            bool cancel{};
            std::jthread worker;
        };

        match_state& state()
        {
            static match_state value;
            return value;
        }

        // The engine's capability for the tile's button, read on a worker without the runtime lease.
        struct capability_cache
        {
            std::mutex mutex;
            bool busy{};
            std::optional<unsigned> value;
            std::optional<std::filesystem::path> install;
            std::jthread worker;
        };

        capability_cache& capability()
        {
            static capability_cache value;
            return value;
        }

        std::optional<unsigned> read_capability(const games::game_descriptor& game, const bool refresh, bool& reading)
        {
            auto& cache = capability();
            const auto install = game.install_folder();
            std::lock_guard lock(cache.mutex);
            if (!cache.busy && (refresh || !cache.value || cache.install != install))
            {
                cache.busy = true;
                cache.value.reset();
                cache.install = install;
                if (cache.worker.joinable()) cache.worker.join();
                try
                {
                    cache.worker = std::jthread([&cache, install]
                    {
                        unsigned value{};
                        try { value = install ? show23::fingerprint::engine_capability(*install) : 0; }
                        catch (...) {}
                        std::lock_guard done(cache.mutex);
                        cache.value = value;
                        cache.busy = false;
                    });
                }
                catch (...)
                {
                    cache.busy = false;
                    cache.value = 0;
                }
            }
            reading = cache.busy;
            return cache.value;
        }

        std::string string(const rapidjson::Value& value, const char* key)
        {
            if (!value.IsObject()) return {};
            const auto field = value.FindMember(key);
            if (field == value.MemberEnd() || !field->value.IsString()) return {};
            return {field->value.GetString(), field->value.GetStringLength()};
        }

        // A test instance never listens or connects beyond loopback: its own address is 127.0.0.1,
        // or in a fixture build the loopback address LAUNCHER_FIXTURE_VERSUS_ADDRESS names.
        std::optional<ipv4> test_address()
        {
            if (!utils::test_instance::active()) return std::nullopt;
#ifdef LAUNCHER_UPDATE_FIXTURE
            char text[32]{};
            const auto length = GetEnvironmentVariableA("LAUNCHER_FIXTURE_VERSUS_ADDRESS", text, sizeof(text));
            if (length && length < sizeof(text))
                if (const auto address = parse_ipv4({text, length}); address && is_loopback(*address)) return address;
#endif
            return ipv4{0x7f000001};
        }

        const char* address_kind(const ipv4 address)
        {
            const auto v = address.value;
            if (v >> 24 == 10 || (v >> 20) == 0xac1 || (v >> 16) == 0xc0a8) return "lan";
            if ((v >> 22) == (100u << 2 | 1)) return "vpn"; // 100.64.0.0/10, used by VPNs such as Tailscale
            return "internet";
        }

        // This PC's IPv4 addresses another PC could reach: interfaces that are up, without loopback
        // and link-local addresses. Local network first, then VPN, then the others.
        std::vector<address_row> own_addresses()
        {
            ULONG size = 16 * 1024;
            std::vector<std::byte> buffer;
            for (int attempt = 0; attempt < 4; ++attempt)
            {
                buffer.resize(size);
                const auto result = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                    GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_SKIP_FRIENDLY_NAME, nullptr,
                    reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &size);
                if (result == ERROR_BUFFER_OVERFLOW && size <= 4 * 1024 * 1024) continue;
                if (result != NO_ERROR) return {};
                std::vector<address_row> rows;
                for (auto adapter = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()); adapter; adapter = adapter->Next)
                {
                    if (adapter->OperStatus != IfOperStatusUp || adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
                    for (auto unicast = adapter->FirstUnicastAddress; unicast; unicast = unicast->Next)
                    {
                        const auto* raw = unicast->Address.lpSockaddr;
                        if (!raw || raw->sa_family != AF_INET) continue;
                        const ipv4 address{ntohl(reinterpret_cast<const sockaddr_in*>(raw)->sin_addr.s_addr)};
                        if (is_loopback(address) || !is_unicast_host(address) || (address.value >> 16) == 0xa9fe) continue;
                        if (std::ranges::any_of(rows, [&](const auto& row) { return row.address == address; })) continue;
                        rows.push_back({address, address_kind(address)});
                    }
                }
                const auto rank = [](const char* kind) { return kind[0] == 'l' ? 0 : kind[0] == 'v' ? 1 : 2; };
                std::ranges::stable_sort(rows, {}, [&](const auto& row) { return rank(row.kind); });
                return rows;
            }
            return {};
        }

        // Is anything bound to the UDP port? A test instance only counts its own address and the wildcard.
        bool udp_port_free(const std::uint16_t port, const std::optional<ipv4> only)
        {
            DWORD bytes{};
            if (GetExtendedUdpTable(nullptr, &bytes, FALSE, AF_INET, UDP_TABLE_OWNER_PID, 0) != ERROR_INSUFFICIENT_BUFFER)
                return true;
            for (int retry = 0; retry < 3 && bytes <= 8 * 1024 * 1024; ++retry)
            {
                std::vector<std::byte> buffer(bytes);
                const auto status = GetExtendedUdpTable(buffer.data(), &bytes, FALSE, AF_INET, UDP_TABLE_OWNER_PID, 0);
                if (status == ERROR_INSUFFICIENT_BUFFER) continue;
                if (status != NO_ERROR) return true;
                const auto& table = *reinterpret_cast<const MIB_UDPTABLE_OWNER_PID*>(buffer.data());
                for (const auto& row : std::span(table.table, table.dwNumEntries))
                {
                    if (ntohs(static_cast<u_short>(row.dwLocalPort)) != port) continue;
                    const ipv4 address{ntohl(row.dwLocalAddr)};
                    if (!only || address.value == 0 || address == *only) return false;
                }
                return true;
            }
            return true;
        }

        // The show23-pc launcher (the one before this one) shares installs with it.
        bool old_launcher_running() { return migration::old_launcher_running(); }

        std::string result_file_name()
        {
            SYSTEMTIME now{};
            GetSystemTime(&now);
            static std::atomic_uint sequence{};
            return std::format("pvp-{:04}{:02}{:02}-{:02}{:02}{:02}-{}-{}.json", now.wYear, now.wMonth, now.wDay,
                now.wHour, now.wMinute, now.wSecond, GetCurrentProcessId(), ++sequence);
        }

        lobby::identity identity_of(const show23::fingerprint::result& reading, const games::game_descriptor& game)
        {
            lobby::identity me;
            me.title = game.title_id;
            me.fingerprint = reading.digest;
            for (const auto& item : reading.parts) me.parts.push_back({item.key, item.value});
            me.launcher = launcher_update::running_version().substr(0, 32);
            me.player = show23::load_player_name().name;
            return me;
        }

        void set(match_state& s, const std::function<void()>& change)
        {
            std::lock_guard lock(s.mutex);
            change();
        }

        void fail(match_state& s, std::string reason, std::string part = {})
        {
            std::lock_guard lock(s.mutex);
            s.now = phase::idle;
            s.invitation.clear();
            s.connection = 0;
            s.error = std::move(reason);
            s.error_part = std::move(part);
        }

        bool canceled(match_state& s)
        {
            std::lock_guard lock(s.mutex);
            return s.cancel;
        }

        struct prepared
        {
            show23::fingerprint::result reading;
            std::filesystem::path install;
        };

        // The checks both sides make before the lobby, and this side's match data.
        std::optional<prepared> prepare(match_state& s)
        {
            if (old_launcher_running()) return fail(s, "oldLauncher"), std::nullopt;
            if (const auto* reason = s.game.block()) return fail(s, reason), std::nullopt;
            if (const auto* reason = s.game.pause_cards()) return fail(s, reason), std::nullopt;
            const auto install = s.game.game->install_folder();
            if (!install) return fail(s, "setup"), std::nullopt;
            // A short wait when another reading or the page's status check holds the lease just now.
            auto reading = show23::fingerprint::compute_leased(*install);
            for (int attempt = 0; attempt < 30 && reading.problem == "runtimeInUse"; ++attempt)
            {
                std::this_thread::sleep_for(100ms);
                reading = show23::fingerprint::compute_leased(*install);
            }
            if (!reading.problem.empty())
            {
                const auto& problem = reading.problem;
                return fail(s, problem == "setup" ? "setup" : problem == "runtimeInUse" ? "runtime" : "matchData", problem),
                    std::nullopt;
            }
            if (reading.versus < 1) return fail(s, "capability"), std::nullopt;
            return prepared{std::move(reading), *install};
        }

        // Follows the started game until it exits: the result file while it runs, the outcome after.
        void follow(match_state& s, const std::filesystem::path& result)
        {
            bool reached{};
            for (;;)
            {
                if (canceled(s)) return;
                const auto now = s.game.play_phase();
                const auto latest = read_versus_result(result);
                if (now == show23::play_phase::playing) reached = true;
                set(s, [&]
                {
                    if (now == show23::play_phase::playing) s.now = phase::playing;
                    if (latest.read) s.match = latest;
                });
                if (now == show23::play_phase::idle) break;
                std::this_thread::sleep_for(250ms);
            }
            const auto last = read_versus_result(result);
            const auto played = s.game.play_result();
            std::lock_guard lock(s.mutex);
            if (last.read) s.match = last;
            s.play_result = played;
            if (!reached && !s.match.read)
            {
                s.error = played == "versusChanged" ? "changed" : "playFailed";
                s.error_part = played;
            }
            else s.outcome = outcome(s.match);
            s.now = phase::idle;
        }

        void run_host(match_state& s, const std::uint16_t port)
        {
            set(s, [&] { s.port = port; });
            const auto ready = prepare(s);
            if (!ready) return;
            const auto test = test_address();
            if (!udp_port_free(port, test)) return fail(s, "udpPort");
            const auto own = test ? std::vector<address_row>{{*test, "test"}} : own_addresses();
            lobby::host_options options{test ? *test : ipv4{}, port};
            options.peer_refusal = [test, own](const ipv4 peer) -> std::string
            {
                if (test) return peer == *test ? "address" : "";
                if (is_loopback(peer) || !is_unicast_host(peer)) return "address";
                return std::ranges::any_of(own, [&](const auto& row) { return row.address == peer; }) ? "address" : "";
            };
            std::string error;
            auto lobby = lobby::host::open(identity_of(ready->reading, *s.game.game), options, error);
            if (!lobby) return fail(s, error);
            set(s, [&]
            {
                s.now = phase::hosting;
                s.addresses = own;
                s.digest = ready->reading.digest;
                s.invitation = lobby->invitation();
                s.port = port;
            });

            for (;;)
            {
                std::this_thread::sleep_for(100ms);
                lobby::connection_id start{};
                {
                    std::lock_guard lock(s.mutex);
                    if (s.cancel)
                    {
                        s.now = phase::idle;
                        s.invitation.clear();
                        s.connection = 0;
                        break;
                    }
                    start = std::exchange(s.start_requested, 0);
                }
                const auto view = lobby->status();
                if (view.phase == lobby::host_phase::closed) return fail(s, "closed");
                set(s, [&]
                {
                    s.now = view.phase == lobby::host_phase::accepted ? phase::accepted : phase::hosting;
                    s.has_peer = view.phase == lobby::host_phase::accepted;
                    s.connection = s.has_peer ? view.connection : 0;
                    s.peer = view.peer;
                    s.peer_player = view.peer_player;
                    s.refused_reason = view.refused_reason;
                    s.refused_part = view.refused_part;
                    s.refused_peer = view.refused_peer;
                    s.refusals = view.refusals;
                });
                if (!start) continue;
                if (view.phase != lobby::host_phase::accepted || start != view.connection)
                {
                    set(s, [&] { s.error = "closed"; s.error_part.clear(); });
                    continue;
                }

                // The checks again, then Play; the player hears "start" once the engine runs.
                const char* blocked = old_launcher_running() ? "oldLauncher" : s.game.block();
                if (!blocked && !udp_port_free(port, test)) blocked = "udpPort";
                show23::versus_launch launch;
                launch.role = show23::versus_launch::side::host;
                launch.peer = format(view.peer);
                launch.local_port = port;
                launch.result = ready->install / "data" / "logs" / result_file_name();
                launch.bind = test ? format(*test) : "";
                launch.expected_digest = ready->reading.digest;
                if (blocked)
                {
                    set(s, [&] { s.error = blocked; s.error_part.clear(); });
                    continue;
                }
                if (!lobby->claim(start))
                {
                    set(s, [&] { s.error = "closed"; s.error_part.clear(); });
                    continue;
                }
                set(s, [&]
                {
                    s.now = phase::starting;
                    s.invitation.clear();
                    s.error.clear();
                    s.error_part.clear();
                });
                const auto claimed = [&]
                {
                    const auto current = lobby->status();
                    return current.phase == lobby::host_phase::starting && current.connection == start;
                };
                if (canceled(s) || !claimed()) return fail(s, "closed");
                if (!s.game.start_play(launch))
                {
                    lobby->refuse_peer(start, "hostFailed");
                    return fail(s, "play");
                }
                for (;;)
                {
                    if (canceled(s) || !claimed())
                    {
                        s.game.stop_play(launch.result);
                        return fail(s, "closed");
                    }
                    const auto now = s.game.play_phase();
                    if (now == show23::play_phase::playing)
                    {
                        if (!lobby->start(start))
                        {
                            s.game.stop_play(launch.result);
                            return fail(s, "closed");
                        }
                        lobby.reset();
                        break;
                    }
                    if (now == show23::play_phase::idle)
                    {
                        const auto played = s.game.play_result();
                        lobby->refuse_peer(start, played == "versusChanged" ? "changed" : "hostFailed");
                        return fail(s, played == "versusChanged" ? "changed" : "playFailed", played);
                    }
                    std::this_thread::sleep_for(50ms);
                }
                return follow(s, launch.result);
            }
        }

        void run_join(match_state& s, const target goal)
        {
            const auto ready = prepare(s);
            if (!ready) return;
            if (goal.prefix != ready->reading.digest.substr(0, 8)) return fail(s, "codeMismatch");
            const auto test = test_address();
            const auto own = test ? std::vector<address_row>{{*test, "test"}} : own_addresses();
            if (!is_unicast_host(goal.address) || (!test && is_loopback(goal.address)) ||
                std::ranges::any_of(own, [&](const auto& row) { return row.address == goal.address; }))
                return fail(s, "address");
            set(s, [&] { s.port = default_port; });
            if (!udp_port_free(default_port, test)) return fail(s, "udpPort");
            lobby::join_options options{goal.address, goal.port, test, goal.invitation};
            auto joiner = lobby::joiner::connect(identity_of(ready->reading, *s.game.game), options);
            set(s, [&]
            {
                s.now = phase::connecting;
                s.digest = ready->reading.digest;
                s.port = goal.port;
                s.peer = goal.address;
            });
            for (;;)
            {
                std::this_thread::sleep_for(100ms);
                if (canceled(s))
                {
                    joiner->leave();
                    joiner.reset();
                    return set(s, [&] { s.now = phase::idle; });
                }
                const auto view = joiner->status();
                using enum lobby::join_phase;
                if (view.phase == refused)
                {
                    set(s, [&] { s.host_protocol = view.host_protocol; });
                    return fail(s, view.reason, view.part);
                }
                if (view.phase == failed) return fail(s, view.reason);
                if (view.phase == closed) return set(s, [&] { s.now = phase::idle; });
                if (view.phase == started) break;
                set(s, [&]
                {
                    s.now = view.phase == accepted ? phase::accepted : view.phase == waiting ? phase::waiting : phase::connecting;
                    s.has_peer = view.phase == accepted;
                    s.peer_player = view.host.player;
                });
            }
            joiner.reset();
            show23::versus_launch launch;
            launch.role = show23::versus_launch::side::join;
            launch.peer = format(goal.address);
            launch.peer_port = goal.port;
            launch.result = ready->install / "data" / "logs" / result_file_name();
            launch.bind = test ? format(*test) : "";
            launch.expected_digest = ready->reading.digest;
            const char* blocked = s.game.block();
            if (!blocked && !s.game.start_play(launch)) blocked = "play";
            if (blocked) return fail(s, blocked);
            set(s, [&] { s.now = phase::starting; });
            follow(s, launch.result);
        }

        // Starts a host or join worker when no match is in progress.
        bool begin(match_state& s, const char* role, std::function<void(match_state&)> body)
        {
            {
                std::lock_guard lock(s.mutex);
                if (s.now != phase::idle) return false;
                s.now = phase::preparing;
                s.role = role;
                s.error.clear();
                s.error_part.clear();
                s.host_protocol = 0;
                s.addresses.clear();
                s.digest.clear();
                s.invitation.clear();
                s.connection = s.start_requested = 0;
                s.has_peer = false;
                s.peer = {};
                s.peer_player.clear();
                s.refused_reason.clear();
                s.refused_part.clear();
                s.refused_peer = {};
                s.refusals = 0;
                s.match = {};
                s.outcome.clear();
                s.play_result.clear();
                s.cancel = false;
            }
            if (s.worker.joinable()) s.worker.join();
            try
            {
                s.worker = std::jthread([&s, body = std::move(body)]
                {
                    try { body(s); }
                    catch (...) { fail(s, "network"); }
                    s.game.end_match();
                });
                return true;
            }
            catch (...)
            {
                fail(s, "network");
                return false;
            }
        }

        bool supported(const match_state& s, const rapidjson::Value& request)
        {
            return s.game.game && s.game.game->versus && page_enabled() && string(request, "game") == s.game.game->key;
        }

        void write_state(match_state& s, const rapidjson::Value& request, rapidjson::Document& response)
        {
            response.SetObject();
            auto& a = response.GetAllocator();
            const auto text = [&](const std::string& value)
            {
                return rapidjson::Value(value.data(), static_cast<rapidjson::SizeType>(value.size()), a);
            };
            if (!supported(s, request))
            {
                response.AddMember("supported", false, a);
                return;
            }
            response.AddMember("supported", true, a);
            // The engine's capability, from the match data reading (started when there is none).
            bool reading{};
            const auto refresh = request.IsObject() && request.HasMember("refresh") && request["refresh"].IsTrue();
            const auto capability = read_capability(*s.game.game, refresh, reading);
            if (capability) response.AddMember("capability", *capability, a);
            else response.AddMember("capability", rapidjson::Value(rapidjson::kNullType), a);
            response.AddMember("checking", reading, a);
            const char* blocked = old_launcher_running() ? "oldLauncher" : s.game.block();
            response.AddMember("blocked", rapidjson::StringRef(blocked ? blocked : ""), a);
            response.AddMember("playPhase", rapidjson::StringRef(show23::phase_name(s.game.play_phase())), a);

            std::lock_guard lock(s.mutex);
            response.AddMember("phase", rapidjson::StringRef(phase_names[static_cast<std::size_t>(s.now)]), a);
            response.AddMember("role", text(s.role), a);
            response.AddMember("error", text(s.error), a);
            response.AddMember("errorPart", text(s.error_part), a);
            if (s.host_protocol) response.AddMember("hostProtocol", s.host_protocol, a);
            response.AddMember("protocol", lobby::protocol, a);
            response.AddMember("port", s.port, a);
            response.AddMember("fingerprint", text(s.digest.substr(0, 8)), a);
            rapidjson::Value addresses(rapidjson::kArrayType);
            if (s.role == "host" && !s.invitation.empty())
                for (const auto& row : s.addresses)
                {
                    rapidjson::Value item(rapidjson::kObjectType);
                    item.AddMember("address", text(format(row.address)), a);
                    item.AddMember("kind", rapidjson::StringRef(row.kind), a);
                    item.AddMember("code", text(make_code(s.game.game->code_prefix, row.address, s.port, s.digest, s.invitation)), a);
                    addresses.PushBack(item, a);
                }
            response.AddMember("addresses", addresses, a);
            if (s.has_peer || (s.role == "join" && s.peer.value))
            {
                rapidjson::Value peer(rapidjson::kObjectType);
                peer.AddMember("address", text(format(s.peer)), a);
                peer.AddMember("player", text(s.peer_player), a);
                if (s.role == "host" && s.connection)
                    peer.AddMember("connection", text(std::to_string(s.connection)), a);
                response.AddMember("peer", peer, a);
            }
            if (s.refusals)
            {
                rapidjson::Value refused(rapidjson::kObjectType);
                refused.AddMember("reason", text(s.refused_reason), a);
                refused.AddMember("part", text(s.refused_part), a);
                refused.AddMember("address", text(format(s.refused_peer)), a);
                refused.AddMember("count", s.refusals, a);
                response.AddMember("refused", refused, a);
            }
            if (s.match.read)
            {
                rapidjson::Value match(rapidjson::kObjectType);
                match.AddMember("connected", s.match.connected, a);
                match.AddMember("state", text(s.match.state), a);
                match.AddMember("final", s.match.final, a);
                match.AddMember("endReason", text(s.match.end_reason), a);
                match.AddMember("packetsIn", s.match.packets_in, a);
                match.AddMember("packetsOut", s.match.packets_out, a);
                response.AddMember("match", match, a);
            }
            response.AddMember("outcome", text(s.outcome), a);
            response.AddMember("playResult", text(s.play_result), a);
        }
    }

    bool page_enabled()
    {
        return utils::test_instance::active() || utils::properties::load(property_keys::DEVELOPER_VERSUS) == "true";
    }

    void register_commands(cef::cef_ui& ui, hooks game)
    {
        state().game = std::move(game);

        // { game, refresh } -> the friend match of that tile (see write_state).
        ui.add_command("get-versus", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            write_state(state(), value, response);
        });

        // { game, port } -> { started, error }
        ui.add_command("host-versus", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            auto& s = state();
            response.SetObject();
            auto& a = response.GetAllocator();
            std::uint16_t port = default_port;
            if (value.IsObject() && value.HasMember("port") && value["port"].IsUint())
            {
                const auto number = value["port"].GetUint();
                if (number < 1024 || number > 65535)
                {
                    response.AddMember("started", false, a);
                    response.AddMember("error", rapidjson::StringRef("port"), a);
                    return;
                }
                port = static_cast<std::uint16_t>(number);
            }
            const auto started = supported(s, value) && begin(s, "host", [port](match_state& self) { run_host(self, port); });
            response.AddMember("started", started, a);
            if (!started) response.AddMember("error", rapidjson::StringRef(supported(s, value) ? "active" : "unsupported"), a);
        });

        // { game, target: code } -> { started, error }
        ui.add_command("join-versus", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            auto& s = state();
            response.SetObject();
            auto& a = response.GetAllocator();
            const char* error{};
            if (!supported(s, value)) error = "unsupported";
            const auto parsed = parse_target(string(value, "target"), s.game.game ? s.game.game->code_prefix : "");
            if (!error && parsed.error != code_error::none)
                error = parsed.error == code_error::other_game ? "otherGame" : "code";
            if (!error && !begin(s, "join", [goal = parsed.value](match_state& self) { run_join(self, goal); }))
                error = "active";
            if (error && std::string_view(error) != "active" && std::string_view(error) != "unsupported")
            {
                std::lock_guard lock(s.mutex);
                if (s.now != phase::idle) error = "active";
                else s.role = "join";
                if (s.now == phase::idle)
                {
                    s.error = error;
                    s.error_part.clear();
                    s.outcome.clear();
                }
            }
            response.AddMember("started", !error, a);
            if (error) response.AddMember("error", rapidjson::StringRef(error), a);
        });

        // { game, connection } approves the player displayed for that accepted connection.
        ui.add_command("start-versus", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            auto& s = state();
            std::lock_guard lock(s.mutex);
            const auto ok = supported(s, value) && s.role == "host" && s.now == phase::accepted &&
                s.connection != 0 && string(value, "connection") == std::to_string(s.connection);
            if (ok) s.start_requested = s.connection;
            response.SetBool(ok);
        });

        // { game } -> stops hosting or leaves the lobby; when idle, clears the last result.
        ui.add_command("cancel-versus", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            auto& s = state();
            std::lock_guard lock(s.mutex);
            if (!supported(s, value))
            {
                response.SetBool(false);
                return;
            }
            const auto in_lobby = s.now == phase::preparing || s.now == phase::hosting || s.now == phase::connecting ||
                s.now == phase::waiting || s.now == phase::accepted;
            if (in_lobby) s.cancel = true;
            else if (s.now == phase::idle)
            {
                s.role.clear();
                s.error.clear();
                s.error_part.clear();
                s.outcome.clear();
                s.match = {};
            }
            response.SetBool(in_lobby || s.now == phase::idle);
        });
    }

    void stop_workers()
    {
        auto& s = state();
        {
            std::lock_guard lock(s.mutex);
            s.cancel = true;
        }
        if (s.worker.joinable()) s.worker.join();
        auto& cache = capability();
        if (cache.worker.joinable()) cache.worker.join();
    }
}
