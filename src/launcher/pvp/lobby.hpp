#pragma once

#include "match_code.hpp"

#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// The friend-match lobby: a small TCP conversation between two launchers before a head-to-head
// match, on the same port number as the game's UDP port (3450), so a player opens one number.
//
// Each message is one line of JSON (UTF-8, ended by '\n', at most max_line bytes) holding an
// object with "lobby" (the protocol version, 1) and "type". Fields a version does not know are
// ignored, so later versions can add them (a pairing service, an open-games list); a different
// "lobby" number is refused, and nothing else in such a line is read.
//
//   joiner -> host  {"lobby":1,"type":"hello","title":"CUSA35521","fingerprint":"<64 hex>",
//                    "parts":[{"key":"engine","value":"..."},...],"launcher":"1.0.0","player":"Name",
//                    "home":"","away":""}                       (home/away: optional team wishes)
//   host -> joiner  {"lobby":1,"type":"accept","title":...,"fingerprint":...,"launcher":...,"player":...}
//                   {"lobby":1,"type":"refuse","reason":"fingerprint","part":"engine"}
//                   {"lobby":1,"type":"start"}                 (the host's game has started)
//   joiner -> host  {"lobby":1,"type":"leave"}
//
// Refusal reasons: protocol, title, fingerprint (part = the first part that differs), busy (the
// host already has a player), timeout (no hello in time), address, invalid (a line that is not a
// valid message or is too long), changed (the host's match data changed before the start),
// hostFailed (the host's game did not start), canceled (the host stopped hosting). A reason a
// launcher does not know is shown as "unknown".
//
// The host keeps one player at a time: a second connection is answered "busy" and closed. The
// parts carry only keys and values (never file paths); the host checks that the fingerprint is the
// SHA-256 of the parts' canonical text before comparing it with its own.
namespace pvp::lobby
{
    inline constexpr unsigned protocol = 1;
    inline constexpr std::size_t max_line = 16 * 1024;
    inline constexpr std::size_t max_parts = 64;
    inline constexpr std::size_t max_value = 200;

    struct part
    {
        std::string key, value;
        friend bool operator==(const part&, const part&) = default;
    };

    struct identity
    {
        std::string title;
        std::string fingerprint;
        std::vector<part> parts;
        std::string launcher;
        std::string player;
        std::string home, away;
    };

    enum class kind { hello, accept, refuse, start, leave };

    struct message
    {
        kind type = kind::hello;
        identity who;             // hello and accept
        std::string reason, part; // refuse
    };

    struct parsed
    {
        bool ok{};
        unsigned version{};       // the line's "lobby" number when it was one
        bool other_version{};     // a "lobby" number this launcher does not speak
        message value;
    };

    // One line, ended by '\n'.
    std::string encode(const message& value);
    parsed parse(std::string_view line);

    std::string canonical_text(std::span<const part> parts);
    std::string digest_of(std::span<const part> parts);
    // The key of the first part that differs (the earlier list's key when one list is shorter); "" when equal.
    std::string first_difference(std::span<const part> mine, std::span<const part> theirs);
    // The host's answer to a joiner's line.
    message decide(const identity& host, const parsed& hello);
    const char* known_reason(std::string_view reason);

    // Splits a byte stream into lines; a line longer than max_line stops the reader.
    class line_reader
    {
    public:
        void feed(std::string_view bytes);
        std::optional<std::string> next();
        bool oversize() const { return oversize_; }

    private:
        std::string buffer_;
        bool oversize_{};
    };

    // ---- the TCP side ----

    struct host_options
    {
        ipv4 address;                                       // 0.0.0.0 listens on every interface
        std::uint16_t port = default_port;
        std::chrono::milliseconds handshake_timeout{10'000};
        std::function<std::string(ipv4 peer)> peer_refusal; // a reason refuses that address
    };

    enum class host_phase { listening, handshake, accepted, started, closed };

    struct host_status
    {
        host_phase phase = host_phase::listening;
        ipv4 peer;
        std::string peer_player, peer_launcher, peer_home, peer_away;
        // The latest refused attempt (a connection the host turned away).
        std::string refused_reason, refused_part;
        ipv4 refused_peer;
        unsigned refusals{};
    };

    class host
    {
    public:
        // error: "lobbyPort" when the address and port cannot be listened on, "network" otherwise.
        static std::unique_ptr<host> open(identity me, host_options options, std::string& error);
        ~host();
        host(const host&) = delete;
        host& operator=(const host&) = delete;

        host_status status() const;
        std::uint16_t port() const { return port_; }
        // Sends "start" to the accepted player and closes the lobby; false without one.
        bool start();
        // Sends "refuse" with the reason to the accepted (or handshaking) player and keeps listening.
        void refuse_peer(std::string reason);
        // Tells a connected player "canceled" and closes the lobby.
        void close();

    private:
        host() = default;
        void run();
        bool command(int kind, std::string reason = {});

        identity me_;
        host_options options_;
        std::uintptr_t listener_{~std::uintptr_t{}};
        std::uint16_t port_{};
        mutable std::mutex mutex_;
        std::condition_variable done_;
        host_status status_;
        int pending_{};       // 0 none, 1 start, 2 refuse, 3 close
        std::string pending_reason_;
        bool pending_result_{}, pending_done_{};
        std::jthread thread_;
    };

    struct join_options
    {
        ipv4 host;
        std::uint16_t port = default_port;
        std::optional<ipv4> local;                          // the address to connect from (tests)
        std::chrono::milliseconds connect_timeout{5'000};
        std::chrono::milliseconds handshake_timeout{10'000};
    };

    enum class join_phase { connecting, waiting, accepted, started, refused, failed, closed };

    struct join_status
    {
        join_phase phase = join_phase::connecting;
        std::string reason, part;  // refused: the host's reason; failed: unreachable, timeout, closed, invalid
        unsigned host_protocol{};  // refused for "protocol" by this side: the host's version
        identity host;             // accepted: the host's title, fingerprint, launcher and player
        ipv4 local;                // the address this side connected from
    };

    class joiner
    {
    public:
        static std::unique_ptr<joiner> connect(identity me, join_options options);
        ~joiner();
        joiner(const joiner&) = delete;
        joiner& operator=(const joiner&) = delete;

        join_status status() const;
        // Tells the host and closes.
        void leave();

    private:
        joiner() = default;
        void run();

        identity me_;
        join_options options_;
        mutable std::mutex mutex_;
        join_status status_;
        bool leave_{};
        std::jthread thread_;
    };
}
