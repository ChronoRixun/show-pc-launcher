#include "std_include.hpp"
#include <WinSock2.h>
#include <WS2tcpip.h>
#include "test.hpp"
#include "pvp/lobby.hpp"
#include "pvp/match_code.hpp"
#include "pvp/versus_result.hpp"
#include "show23/play_session.hpp"

#include <atomic>
#include <thread>

using namespace pvp;

namespace
{
    const std::string invitation = "0123456789abcdef0123456789abcdef";
    const std::string challenge = "fedcba9876543210fedcba9876543210";

    lobby::message hello_from(lobby::identity who)
    {
        lobby::message hello;
        hello.type = lobby::kind::hello;
        hello.who = std::move(who);
        hello.nonce = "1234567890abcdef1234567890abcdef";
        hello.proof = lobby::handshake_proof(invitation, challenge, hello);
        return hello;
    }

    lobby::identity sample(std::string player = "Host Player", std::string engine = "0.2.8 " + std::string(64, 'a'))
    {
        lobby::identity who;
        who.title = "CUSA35521";
        who.parts = {{"fingerprint", "1"}, {"title", "CUSA35521"}, {"version", "1.00"},
                     {"engine", std::move(engine)}, {"packs", "0"}, {"cards", "none"}, {"versus", "1"}};
        who.fingerprint = lobby::digest_of(who.parts);
        who.launcher = "1.0.0-beta.1";
        who.player = std::move(player);
        return who;
    }

    template <typename Predicate>
    bool eventually(Predicate ready, std::chrono::milliseconds limit = 5s)
    {
        const auto end = std::chrono::steady_clock::now() + limit;
        while (!ready())
        {
            if (std::chrono::steady_clock::now() >= end) return false;
            std::this_thread::sleep_for(10ms);
        }
        return true;
    }

    std::unique_ptr<lobby::host> open_host(const lobby::identity& who, lobby::host_options options = {})
    {
        options.address = {0x7f000001};
        options.port = 0;
        std::string error;
        auto out = lobby::host::open(who, std::move(options), error);
        CHECK(out && error.empty());
        return out;
    }

    lobby::join_options to(const lobby::host& host)
    {
        lobby::join_options options;
        options.host = {0x7f000001};
        options.port = host.port();
        options.invitation = host.invitation();
        return options;
    }

    std::string read_line(SOCKET socket)
    {
        std::string out;
        char c;
        while (recv(socket, &c, 1, 0) == 1)
        {
            if (c == '\n') return out;
            out.push_back(c);
        }
        return {};
    }

    // A raw client: sends bytes and reads one line back (empty on timeout or close).
    struct raw_client
    {
        SOCKET s = INVALID_SOCKET;
        explicit raw_client(std::uint16_t port)
        {
            WSADATA data{};
            WSAStartup(MAKEWORD(2, 2), &data);
            s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            address.sin_port = htons(port);
            if (connect(s, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0)
            {
                closesocket(s);
                s = INVALID_SOCKET;
            }
            DWORD timeout = 3000;
            setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
        }
        ~raw_client()
        {
            if (s != INVALID_SOCKET) closesocket(s);
            WSACleanup();
        }
        bool send_text(std::string_view text) const
        {
            return send(s, text.data(), static_cast<int>(text.size()), 0) == static_cast<int>(text.size());
        }
        std::string line() const { return read_line(s); }
    };
}

// ---- match codes ----

TEST(pvp_ipv4_addresses_are_strict_dotted_decimal)
{
    CHECK(parse_ipv4("192.168.1.20") == ipv4{0xc0a80114});
    CHECK(parse_ipv4("0.0.0.0") == ipv4{0});
    CHECK(parse_ipv4("255.255.255.255") == ipv4{0xffffffff});
    for (const auto* bad : {"192.168.1", "192.168.1.20.1", "192.168.01.20", "256.1.1.1", "1.2.3.4 ", " 1.2.3.4", "a.b.c.d",
                            "1..2.3", "", "1.2.3.-4", "1.2.3.4:3450", "1234.1.1.1"})
        CHECK(!parse_ipv4(bad));
    CHECK(format(ipv4{0xc0a80114}) == "192.168.1.20");
    CHECK(parse_port("3450") == std::uint16_t{3450});
    CHECK(!parse_port("80") && !parse_port("65536") && !parse_port("03450") && !parse_port("+3450") && !parse_port(""));
    CHECK(is_loopback(*parse_ipv4("127.0.0.2")) && !is_loopback(*parse_ipv4("128.0.0.1")));
    CHECK(is_unicast_host(*parse_ipv4("10.0.0.1")) && is_unicast_host(*parse_ipv4("127.0.0.1")));
    for (const auto* bad : {"0.1.2.3", "224.0.0.1", "239.255.255.250", "240.0.0.1", "255.255.255.255"})
        CHECK(!is_unicast_host(*parse_ipv4(bad)));
}

TEST(pvp_match_code_names_the_host_and_the_fingerprint_start)
{
    const std::string digest = "1A2B3C4D" + std::string(56, 'f');
    const auto host = *parse_ipv4("192.168.1.20");
    const auto text = "S23-192.168.1.20-1a2b3c4d-" + invitation;
    CHECK(make_code("S23", host, 3450, digest, invitation) == text);
    CHECK(make_code("S23", host, 3451, digest, invitation) == "S23-192.168.1.20:3451-1a2b3c4d-" + invitation);

    const auto code = parse_target("  s23-192.168.1.20-1A2B3C4D-0123456789ABCDEF0123456789ABCDEF \r\n", "S23");
    CHECK(code.error == code_error::none && code.value.address == host && code.value.port == 3450 &&
          code.value.prefix == "1a2b3c4d" && code.value.invitation == invitation);
    const auto with_port = parse_target("S23-100.64.1.2:3460-0000abcd-" + invitation, "S23");
    CHECK(with_port.error == code_error::none && with_port.value.port == 3460 && with_port.value.prefix == "0000abcd");
    CHECK(parse_target("S24-192.168.1.20-1a2b3c4d-" + invitation, "S23").error == code_error::other_game);
    for (const std::string invalid : {"10.0.0.5", "10.0.0.5:4000", "", "S23-192.168.1.20-1a2b3c4d", "example.com"})
        CHECK(parse_target(invalid, "S23").error == code_error::format);
    for (const auto* bad : {"S23-192.168.1.20-1a2b3c4g-", "S23-192.168.1-1a2b3c4d-",
                            "S23-192.168.1.20:80-1a2b3c4d-", "S23--1a2b3c4d-", "S23-host.example-1a2b3c4d-",
                            "S 23-192.168.1.20-1a2b3c4d-", "S23-192.168.1.20-1a2b3c4d-00-"})
        CHECK(parse_target(bad + invitation, "S23").error == code_error::format);
    CHECK(parse_target(text + "f", "S23").error == code_error::format);
}

// ---- lobby messages ----

TEST(pvp_lobby_messages_round_trip_and_ignore_unknown_fields)
{
    auto player = sample();
    player.home = "Phillies";
    const auto hello = hello_from(std::move(player));
    const auto line = lobby::encode(hello);
    CHECK(line.back() == '\n' && line.find('\n') == line.size() - 1);
    CHECK(line.starts_with(R"({"lobby":2,"type":"hello","title":"CUSA35521","fingerprint":")"));
    const auto back = lobby::parse(line);
    CHECK(back.ok && back.version == 2 && back.value.type == lobby::kind::hello);
    CHECK(back.value.who.parts == hello.who.parts && back.value.who.fingerprint == hello.who.fingerprint);
    CHECK(back.value.who.player == "Host Player" && back.value.who.home == "Phillies" && back.value.who.away.empty());

    const auto extended = lobby::parse(R"({"lobby":2,"type":"refuse","reason":"fingerprint","part":"pack-2","later":{"x":[1,2]}})");
    CHECK(extended.ok && extended.value.type == lobby::kind::refuse && extended.value.reason == "fingerprint" &&
          extended.value.part == "pack-2");
    CHECK(lobby::parse(R"({"lobby":2,"type":"start"})").ok);
    const auto newer = lobby::parse(R"({"lobby":3,"type":"hello","anything":true})");
    CHECK(!newer.ok && newer.other_version && newer.version == 3);
    for (const auto* bad : {"", "{}", "[]", "not json", R"({"lobby":"1","type":"start"})", R"({"lobby":2})",
                            R"({"lobby":2,"type":"dance"})", R"({"lobby":2,"type":"start"} {"lobby":2,"type":"start"})",
                            R"({"lobby":2,"type":"hello","title":"CUSA35521","fingerprint":"abc","parts":[]})",
                            R"({"lobby":2,"type":"refuse","reason":"two words"})"})
        CHECK(!lobby::parse(bad).ok);
    // A part may carry no path separators or control characters and the list is bounded.
    for (const auto* value : {R"(C:\Games)", "data/mods", "a\x01" "b"})
    {
        auto paths = hello;
        paths.who.parts[3].value = value;
        CHECK(!lobby::parse(lobby::encode(paths)).ok);
    }
    auto many = hello;
    many.who.parts.assign(lobby::max_parts + 1, {"pack-1", "x"});
    CHECK(!lobby::parse(lobby::encode(many)).ok);
    std::string deep(5000, '[');
    CHECK(!lobby::parse(R"({"lobby":2,"type":"start","x":)" + deep + "}").ok);
}

TEST(pvp_lobby_host_decides_on_title_digest_and_first_differing_part)
{
    const auto host = sample();
    const auto answer = [&](const lobby::identity& joiner)
    {
        const auto hello = hello_from(joiner);
        return lobby::decide(host, lobby::parse(lobby::encode(hello)), invitation, challenge);
    };
    const auto accepted = answer(sample("Joiner"));
    CHECK(accepted.type == lobby::kind::accept && accepted.who.fingerprint == host.fingerprint &&
          accepted.who.player == "Host Player" && accepted.who.parts.empty());
    const auto engine = answer(sample("Joiner", "0.2.9 " + std::string(64, 'b')));
    CHECK(engine.type == lobby::kind::refuse && engine.reason == "fingerprint" && engine.part == "engine");
    auto with_pack = sample();
    with_pack.parts[4].value = "1";
    with_pack.parts.insert(with_pack.parts.begin() + 5, {"pack-1", std::string(64, 'c')});
    with_pack.fingerprint = lobby::digest_of(with_pack.parts);
    const auto packs = answer(with_pack);
    CHECK(packs.reason == "fingerprint" && packs.part == "packs");
    auto title = sample();
    title.title = "CUSA43942";
    CHECK(answer(title).reason == "title");
    auto lying = sample();
    lying.fingerprint = std::string(64, '0');
    CHECK(answer(lying).reason == "invalid");
    CHECK(lobby::decide(host, lobby::parse(R"({"lobby":7,"type":"hello"})"), invitation, challenge).reason == "protocol");
    CHECK(lobby::decide(host, lobby::parse(R"({"lobby":2,"type":"start"})"), invitation, challenge).reason == "invalid");
    CHECK(lobby::first_difference(host.parts, host.parts).empty());
    CHECK(std::string(lobby::known_reason("somethingNew")) == "unknown");
    CHECK(std::string(lobby::known_reason("hostFailed")) == "hostFailed");
}

TEST(pvp_lobby_line_reader_splits_lines_and_stops_at_the_limit)
{
    lobby::line_reader reader;
    reader.feed("one\ntw");
    CHECK(reader.next() == std::optional<std::string>("one") && !reader.next());
    reader.feed("o\n");
    CHECK(reader.next() == std::optional<std::string>("two"));
    lobby::line_reader big;
    big.feed(std::string(lobby::max_line, 'x'));
    CHECK(!big.oversize());
    big.feed("y");
    CHECK(big.oversize() && !big.next());
    lobby::line_reader after;
    after.feed("ok\n" + std::string(lobby::max_line + 1, 'x') + "\n");
    CHECK(after.next() == std::optional<std::string>("ok") && after.oversize() && !after.next());
}

TEST(pvp_lobby_queue_bounds_complete_frames_and_recovers_with_incremental_reads)
{
    lobby::line_reader queue;
    const auto lines = std::string(lobby::max_queued, '\n');
    queue.feed(lines);
    CHECK(!queue.oversize());
    queue.feed("\n");
    CHECK(queue.oversize() && !queue.next());

    lobby::line_reader incremental;
    for (int i = 0; i < 20; ++i)
    {
        incremental.feed("one\ntwo\n");
        CHECK(incremental.next() == "one");
        CHECK(incremental.next() == "two");
        CHECK(!incremental.next() && !incremental.oversize());
    }
}

// ---- lobby over loopback ----

TEST(pvp_lobby_good_handshake_then_start)
{
    auto host = open_host(sample());
    if (!host) return;
    CHECK(host->status().phase == lobby::host_phase::listening && host->port() != 0);
    auto joiner = lobby::joiner::connect(sample("Joiner"), to(*host));
    CHECK(eventually([&] { return joiner->status().phase == lobby::join_phase::accepted; }));
    CHECK(eventually([&] { return host->status().phase == lobby::host_phase::accepted; }));
    const auto seen = host->status();
    CHECK(seen.peer == ipv4{0x7f000001} && seen.peer_player == "Joiner" && seen.peer_launcher == "1.0.0-beta.1");
    const auto heard = joiner->status();
    CHECK(heard.host.player == "Host Player" && heard.host.fingerprint == sample().fingerprint);
    CHECK(heard.local == ipv4{0x7f000001});
    CHECK(seen.connection && host->claim(seen.connection));
    CHECK(host->start(seen.connection));
    CHECK(host->status().phase == lobby::host_phase::started);
    CHECK(eventually([&] { return joiner->status().phase == lobby::join_phase::started; }));
    CHECK(!host->start(seen.connection));
}

TEST(pvp_lobby_fingerprint_mismatch_is_refused_on_both_sides)
{
    auto host = open_host(sample());
    if (!host) return;
    auto joiner = lobby::joiner::connect(sample("Joiner", "0.2.9 " + std::string(64, 'b')), to(*host));
    CHECK(eventually([&] { return joiner->status().phase == lobby::join_phase::refused; }));
    const auto heard = joiner->status();
    CHECK(heard.reason == "fingerprint" && heard.part == "engine");
    CHECK(eventually([&] { return host->status().refusals == 1; }));
    const auto seen = host->status();
    CHECK(seen.refused_reason == "fingerprint" && seen.refused_part == "engine" && seen.refused_peer == ipv4{0x7f000001});
    CHECK(eventually([&] { return host->status().phase == lobby::host_phase::listening; }));
    // The lobby stays open for the next attempt.
    auto second = lobby::joiner::connect(sample("Second"), to(*host));
    CHECK(eventually([&] { return second->status().phase == lobby::join_phase::accepted; }));
}

TEST(pvp_lobby_refuses_an_oversize_line_a_silent_peer_and_another_version)
{
    lobby::host_options options;
    options.handshake_timeout = 300ms;
    auto host = open_host(sample(), options);
    if (!host) return;
    {
        raw_client big(host->port());
        CHECK(lobby::parse(big.line()).value.type == lobby::kind::challenge);
        CHECK(big.send_text(std::string(lobby::max_line + 10, 'x')));
        CHECK(eventually([&] { return host->status().refused_reason == "invalid"; }));
    }
    CHECK(eventually([&] { return host->status().refusals == 1 && host->status().phase == lobby::host_phase::listening; }));
    {
        raw_client silent(host->port());
        const auto start = std::chrono::steady_clock::now();
        CHECK(lobby::parse(silent.line()).value.type == lobby::kind::challenge);
        CHECK(silent.line() == R"({"lobby":2,"type":"refuse","reason":"timeout"})");
        CHECK(std::chrono::steady_clock::now() - start >= 220ms);
    }
    CHECK(eventually([&] { return host->status().refused_reason == "timeout"; }));
    {
        raw_client newer(host->port());
        CHECK(lobby::parse(newer.line()).value.type == lobby::kind::challenge);
        CHECK(newer.send_text("{\"lobby\":3,\"type\":\"hello\",\"title\":\"CUSA35521\"}\n"));
        CHECK(newer.line() == R"({"lobby":2,"type":"refuse","reason":"protocol"})");
    }
    CHECK(eventually([&] { return host->status().refused_reason == "protocol"; }));
    {
        raw_client garbage(host->port());
        CHECK(lobby::parse(garbage.line()).value.type == lobby::kind::challenge);
        CHECK(garbage.send_text("hello there\n"));
        CHECK(garbage.line() == R"({"lobby":2,"type":"refuse","reason":"invalid"})");
    }
    CHECK(eventually([&] { return host->status().refusals == 4; }));
}

TEST(pvp_lobby_keeps_one_player_and_refuses_a_second_connection)
{
    auto host = open_host(sample());
    if (!host) return;
    auto first = lobby::joiner::connect(sample("First"), to(*host));
    CHECK(eventually([&] { return host->status().phase == lobby::host_phase::accepted; }));
    auto second = lobby::joiner::connect(sample("Second"), to(*host));
    CHECK(eventually([&] { return second->status().phase == lobby::join_phase::refused; }));
    CHECK(second->status().reason == "busy");
    {
        raw_client third(host->port());
        CHECK(third.line() == R"({"lobby":2,"type":"refuse","reason":"busy"})");
    }
    CHECK(host->status().phase == lobby::host_phase::accepted && host->status().peer_player == "First");
    CHECK(eventually([&] { return first->status().phase == lobby::join_phase::accepted; }));
    // When the player leaves, the lobby listens again.
    first->leave();
    CHECK(eventually([&] { return first->status().phase == lobby::join_phase::closed; }));
    CHECK(eventually([&] { return host->status().phase == lobby::host_phase::listening; }));
    CHECK(host->status().peer_player.empty());
}

TEST(pvp_lobby_busy_refusal_reaches_a_joiner_that_polls_after_the_host_closed)
{
    auto host = open_host(sample());
    if (!host) return;
    auto first = lobby::joiner::connect(sample("First"), to(*host));
    CHECK(eventually([&] { return host->status().phase == lobby::host_phase::accepted; }));
    // Keep every core busy so joiner threads often first poll after the host has
    // already refused and closed. That poll reports the hang-up with the connection.
    std::atomic_bool spin{true};
    std::vector<std::jthread> load;
    for (unsigned i = 0; i < std::max(4u, std::thread::hardware_concurrency()) * 2; ++i)
        load.emplace_back([&] { while (spin.load(std::memory_order_relaxed)) {} });
    int busy{};
    constexpr int attempts = 40;
    for (int i = 0; i < attempts; ++i)
    {
        auto extra = lobby::joiner::connect(sample("Extra"), to(*host));
        CHECK(eventually([&] {
            const auto phase = extra->status().phase;
            return phase == lobby::join_phase::refused || phase == lobby::join_phase::failed;
        }, 30s)); // every core is busy, on a PC that may be busy with other work too
        const auto heard = extra->status();
        if (heard.phase == lobby::join_phase::refused && heard.reason == "busy") ++busy;
    }
    spin = false;
    load.clear();
    CHECK(busy == attempts);
    CHECK(host->status().phase == lobby::host_phase::accepted && host->status().peer_player == "First");
}

TEST(pvp_lobby_checks_deadline_with_fragmented_input_and_busy_cleanup)
{
    lobby::host_options options;
    options.handshake_timeout = 350ms;
    auto host = open_host(sample(), options);
    if (!host) return;
    raw_client incomplete(host->port());
    CHECK(lobby::parse(incomplete.line()).value.type == lobby::kind::challenge);
    const auto start = std::chrono::steady_clock::now();
    {
        raw_client busy(host->port());
        CHECK(lobby::parse(busy.line()).value.reason == "busy");
        for (int i = 0; i < 5; ++i)
        {
            CHECK(incomplete.send_text(" "));
            std::this_thread::sleep_for(35ms);
        }
        CHECK(lobby::parse(incomplete.line()).value.reason == "timeout");
    }
    CHECK(std::chrono::steady_clock::now() - start < 650ms);
    CHECK(eventually([&] { return host->status().phase == lobby::host_phase::listening; }));
}

TEST(pvp_lobby_requires_fresh_invitation_proof_before_reserving)
{
    auto host = open_host(sample());
    if (!host) return;
    auto options = to(*host);
    options.invitation.front() = options.invitation.front() == '0' ? '1' : '0';
    auto wrong = lobby::joiner::connect(sample("Wrong"), options);
    CHECK(eventually([&] { return wrong->status().phase == lobby::join_phase::refused; }));
    CHECK(wrong->status().reason == "invitation");
    CHECK(eventually([&] { return host->status().phase == lobby::host_phase::listening; }));
    CHECK(host->status().connection == 0 && host->status().refused_reason == "invitation");

    const auto hello = hello_from(sample());
    const auto signed_hello = lobby::parse(lobby::encode(hello));
    CHECK(lobby::decide(sample(), signed_hello, invitation, std::string(32, 'c')).reason == "invitation");
    auto other = open_host(sample());
    CHECK(other && other->invitation() != host->invitation());
}

TEST(pvp_lobby_expires_unapproved_peers_and_never_transfers_approval)
{
    lobby::host_options options;
    options.reservation_timeout = 700ms;
    auto host = open_host(sample(), options);
    if (!host) return;
    auto first = lobby::joiner::connect(sample("First"), to(*host));
    CHECK(eventually([&] { return host->status().phase == lobby::host_phase::accepted; }));
    const auto original = host->status().connection;
    CHECK(original != 0);
    CHECK(eventually([&] { return first->status().phase == lobby::join_phase::refused; }));
    CHECK(first->status().reason == "timeout");
    auto second = lobby::joiner::connect(sample("Second"), to(*host));
    CHECK(eventually([&] { return host->status().phase == lobby::host_phase::accepted; }));
    const auto replacement = host->status().connection;
    CHECK(replacement && replacement != original);
    CHECK(!host->claim(original) && !host->start(original));
    CHECK(host->claim(replacement));
    CHECK(!host->start(original));
    second->leave();
    CHECK(eventually([&] { return host->status().phase == lobby::host_phase::closed; }));
    CHECK(!host->start(replacement));
}

TEST(pvp_lobby_address_refusal_cancel_and_refused_start)
{
    lobby::host_options options;
    options.peer_refusal = [](ipv4 peer) { return is_loopback(peer) ? std::string("address") : std::string(); };
    auto strict = open_host(sample(), options);
    if (!strict) return;
    auto refused = lobby::joiner::connect(sample(), to(*strict));
    CHECK(eventually([&] { return refused->status().phase == lobby::join_phase::refused; }));
    CHECK(refused->status().reason == "address" && strict->status().refused_reason == "address");
    strict.reset();

    auto host = open_host(sample());
    if (!host) return;
    auto joiner = lobby::joiner::connect(sample(), to(*host));
    CHECK(eventually([&] { return host->status().phase == lobby::host_phase::accepted; }));
    host->refuse_peer(host->status().connection, "changed");
    CHECK(eventually([&] { return joiner->status().phase == lobby::join_phase::refused; }));
    CHECK(joiner->status().reason == "changed" && host->status().phase == lobby::host_phase::listening);
    auto next = lobby::joiner::connect(sample(), to(*host));
    CHECK(eventually([&] { return host->status().phase == lobby::host_phase::accepted; }));
    host->close();
    CHECK(eventually([&] { return next->status().phase == lobby::join_phase::refused; }));
    CHECK(next->status().reason == "canceled" && host->status().phase == lobby::host_phase::closed);
    // The port can be listened on again once the lobby is closed.
    lobby::host_options same;
    same.port = host->port();
    same.address = {0x7f000001};
    std::string error;
    CHECK(lobby::host::open(sample(), same, error) && error.empty());
}

TEST(pvp_lobby_port_in_use_and_unreachable_host)
{
    auto host = open_host(sample());
    if (!host) return;
    lobby::host_options same;
    same.address = {0x7f000001};
    same.port = host->port();
    std::string error;
    CHECK(!lobby::host::open(sample(), same, error) && error == "lobbyPort");
    const auto port = host->port();
    host.reset();
    lobby::join_options options;
    options.host = {0x7f000001};
    options.invitation = invitation;
    options.port = port;
    options.connect_timeout = 2s;
    auto joiner = lobby::joiner::connect(sample(), options);
    CHECK(eventually([&] { return joiner->status().phase == lobby::join_phase::failed; }));
    CHECK(joiner->status().reason == "unreachable" || joiner->status().reason == "timeout");
}

TEST(pvp_joiner_reports_a_host_speaking_another_version)
{
    WSADATA data{};
    WSAStartup(MAKEWORD(2, 2), &data);
    const auto listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int size = sizeof(address);
    CHECK(bind(listener, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0 && listen(listener, 1) == 0 &&
          getsockname(listener, reinterpret_cast<sockaddr*>(&address), &size) == 0);
    lobby::join_options options;
    options.host = {0x7f000001};
    options.invitation = invitation;
    options.port = ntohs(address.sin_port);
    auto joiner = lobby::joiner::connect(sample(), options);
    const auto peer = accept(listener, nullptr, nullptr);
    const std::string reply = "{\"lobby\":3,\"type\":\"accept\"}\n";
    send(peer, reply.data(), static_cast<int>(reply.size()), 0);
    CHECK(eventually([&] { return joiner->status().phase == lobby::join_phase::refused; }));
    CHECK(joiner->status().reason == "protocol" && joiner->status().host_protocol == 3);
    joiner.reset();
    closesocket(peer);
    closesocket(listener);
    WSACleanup();
}

TEST(pvp_joiner_checks_host_proof_title_and_full_digest_before_start)
{
    WSADATA data{};
    CHECK(WSAStartup(MAKEWORD(2, 2), &data) == 0);
    const auto listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int size = sizeof(address);
    const auto listening = bind(listener, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0 &&
        listen(listener, 1) == 0 && getsockname(listener, reinterpret_cast<sockaddr*>(&address), &size) == 0;
    CHECK(listening);
    if (listening)
    {
        for (const std::string reason : {"invitation", "title", "fingerprint"})
        {
            lobby::join_options options;
            options.host = {0x7f000001};
            options.port = ntohs(address.sin_port);
            options.invitation = invitation;
            auto joiner = lobby::joiner::connect(sample(), options);
            const auto peer = accept(listener, nullptr, nullptr);
            const DWORD timeout = 3000;
            setsockopt(peer, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
            lobby::message greeting;
            greeting.type = lobby::kind::challenge;
            greeting.nonce = challenge;
            const auto challenge_line = lobby::encode(greeting);
            CHECK(send(peer, challenge_line.data(), static_cast<int>(challenge_line.size()), 0) ==
                static_cast<int>(challenge_line.size()));
            const auto hello = lobby::parse(read_line(peer));
            CHECK(hello.ok && hello.value.type == lobby::kind::hello);

            lobby::message reply;
            reply.type = lobby::kind::accept;
            reply.nonce = hello.value.nonce;
            reply.who = sample();
            if (reason == "title") reply.who.title = "CUSA43942";
            if (reason == "fingerprint") reply.who.fingerprint.back() = reply.who.fingerprint.back() == '0' ? '1' : '0';
            reply.proof = lobby::handshake_proof(reason == "invitation" ? std::string(32, '0') : invitation, challenge, reply);
            lobby::message start;
            start.type = lobby::kind::start;
            const auto lines = lobby::encode(reply) + lobby::encode(start);
            CHECK(send(peer, lines.data(), static_cast<int>(lines.size()), 0) == static_cast<int>(lines.size()));
            CHECK(eventually([&] { return joiner->status().phase == lobby::join_phase::refused; }));
            CHECK(joiner->status().reason == reason);
            closesocket(peer);
        }
    }
    closesocket(listener);
    WSACleanup();
}

// ---- the engine's result file ----

TEST(pvp_versus_result_is_read_and_named_in_player_words)
{
    const auto running = parse_versus_result(R"({"versus_protocol":1,"role":"host","peer":"127.0.0.2:3450",
        "peer_locked":true,"connection_established":true,"packets_in":12,"packets_out":11,"end_reason":"none",
        "end_reason_code":0,"state":"running","final":false,"updated":"2026-11-27T19:40:01Z"})");
    CHECK(running.read && running.connected && running.state == "running" && !running.final && running.packets_in == 12);
    CHECK(std::string(outcome(running)) == "noResult");
    const auto quit_on = parse_versus_result(R"({"versus_protocol":1,"end_reason":"QUIT_ON","state":"window closed","final":true})");
    CHECK(std::string(outcome(quit_on)) == "opponentQuit");
    CHECK(std::string(outcome(parse_versus_result(R"({"versus_protocol":1,"end_reason":"QUIT","final":true})"))) == "youQuit");
    CHECK(std::string(outcome(parse_versus_result(R"({"versus_protocol":1,"end_reason":"DISCONNECTED_ON","final":true})"))) ==
          "connectionLost");
    CHECK(std::string(outcome(parse_versus_result(R"({"versus_protocol":1,"end_reason":"FINISHED","final":true})"))) == "finished");
    CHECK(std::string(outcome(parse_versus_result(R"({"versus_protocol":1,"end_reason":"none","final":true})"))) == "closed");
    const auto odd = parse_versus_result(R"({"versus_protocol":1,"end_reason":"SOMETHING","final":true})");
    CHECK(odd.end_reason == "unknown" && std::string(outcome(odd)) == "closed");
    CHECK(!parse_versus_result("{").read && !parse_versus_result(R"({"state":"running"})").read);
    CHECK(std::string(outcome(parse_versus_result(""))) == "noResult");
}

// ---- the launch plan ----

TEST(pvp_launch_plan_adds_the_versus_arguments)
{
    const show23::fs::path install = LR"(C:\Fixture Install)";
    show23::play_request request{install, LR"(C:\Fixture Base)", {}, {}, install / "runtime", false, {}, show23::default_resolution, {}};
    const show23::launch_paths paths{LR"(C:\e\bb-probe.exe)", LR"(C:\c\boot-linked.bin)", LR"(C:\c\content.bin)",
        LR"(C:\Fixture Base)", LR"(C:\p\engine)", LR"(C:\p\engine\user)", LR"(C:\p\server\ca.pem)", LR"(C:\l)"};
    const auto plain = show23::build_launch_plan(request, paths);
    CHECK(plain.arguments.size() == 11 && plain.environment.size() == 17);

    show23::versus_launch host;
    host.peer = "192.168.1.30";
    host.result = LR"(C:\l\pvp-1.json)";
    request.versus = host;
    auto plan = show23::build_launch_plan(request, paths);
    const std::vector<std::wstring> host_tail{L"--show23-versus", L"host:192.168.1.30", L"--show23-versus-result", LR"(C:\l\pvp-1.json)"};
    CHECK(std::vector(plan.arguments.begin() + 11, plan.arguments.end()) == host_tail);
    CHECK(std::vector(plan.arguments.begin(), plan.arguments.begin() + 11) == plain.arguments);
    CHECK(plan.environment == plain.environment);

    show23::versus_launch join;
    join.role = show23::versus_launch::side::join;
    join.peer = "127.0.0.2";
    join.peer_port = 3460;
    join.local_port = 3461;
    join.result = LR"(C:\l\pvp-2.json)";
    join.bind = "127.0.0.3";
    request.versus = join;
    plan = show23::build_launch_plan(request, paths);
    const std::vector<std::wstring> join_tail{L"--show23-versus", L"join:127.0.0.2:3460", L"--show23-versus-port", L"3461",
        L"--show23-versus-result", LR"(C:\l\pvp-2.json)"};
    CHECK(std::vector(plan.arguments.begin() + 11, plan.arguments.end()) == join_tail);
    CHECK(plan.environment.size() == 18 && plan.environment.back() == show23::environment_entry(L"BB_SHOW23_BIND", L"127.0.0.3"));
}
