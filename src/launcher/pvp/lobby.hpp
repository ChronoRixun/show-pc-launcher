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

// One UTF-8 JSON message per line. Version 2 starts with a host challenge.
// Hello and accept prove possession of the invitation using the challenge and a fresh
// joiner nonce. Start and leave belong to the same TCP connection as the handshake.
namespace pvp::lobby
{
    inline constexpr unsigned protocol = 2;
    inline constexpr std::size_t max_line = 16 * 1024;
    inline constexpr std::size_t read_chunk = 4096;
    inline constexpr std::size_t max_queued = max_line + read_chunk;
    using connection_id = std::uint64_t;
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

    enum class kind { hello, accept, refuse, start, leave, challenge };

    struct message
    {
        kind type = kind::hello;
        identity who;             // hello and accept
        std::string reason, part; // refuse
        std::string nonce;        // challenge or joiner's nonce
        std::string proof;        // hello and accept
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
    std::string handshake_proof(std::string_view invitation, std::string_view challenge, const message& value);
    message decide(const identity& host, const parsed& hello, std::string_view invitation, std::string_view challenge);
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
        std::chrono::milliseconds reservation_timeout{60'000};
    };

    enum class host_phase { listening, handshake, accepted, starting, started, closed };

    struct host_status
    {
        host_phase phase = host_phase::listening;
        connection_id connection{};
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
        const std::string& invitation() const { return invitation_; }
        // Claim the displayed connection before launching. A lost claimed peer closes this lobby.
        bool claim(connection_id connection);
        bool start(connection_id connection);
        void refuse_peer(connection_id connection, std::string reason);
        // Tells a connected player "canceled" and closes the lobby.
        void close();

    private:
        host() = default;
        void run();
        enum class operation { none, claim, start, refuse, close };
        bool command(operation action, connection_id connection = {}, std::string reason = {});

        identity me_;
        host_options options_;
        std::uintptr_t listener_{~std::uintptr_t{}};
        std::uint16_t port_{};
        std::string invitation_;
        mutable std::mutex mutex_;
        std::condition_variable done_;
        host_status status_;
        std::mutex command_mutex_;
        operation pending_{};
        connection_id pending_connection_{};
        std::string pending_reason_;
        bool pending_result_{}, pending_done_{};
        std::jthread thread_;
    };

    struct join_options
    {
        ipv4 host;
        std::uint16_t port = default_port;
        std::optional<ipv4> local;                          // the address to connect from (tests)
        std::string invitation;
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
