#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// Addresses and match codes of a friend match.
//
// A match code names the host and the start of its match data: "S23-<a.b.c.d>[:<port>]-<8 hex>".
// The prefix belongs to the game ("S23" for MLB The Show 23); the port is written only when it is
// not the default 3450; the 8 hex digits are the first 8 of the host's fingerprint. A joiner may
// also type the address alone ("a.b.c.d" or "a.b.c.d:port").
namespace pvp
{
    inline constexpr std::uint16_t default_port = 3450;

    // An IPv4 address in host byte order (a.b.c.d is a << 24 | ...).
    struct ipv4
    {
        std::uint32_t value{};
        friend bool operator==(const ipv4&, const ipv4&) = default;
    };

    // Four decimal numbers 0..255 separated by dots; no leading zeros (no octal reading), no spaces.
    std::optional<ipv4> parse_ipv4(std::string_view text);
    std::string format(ipv4 address);
    // 1024..65535, decimal, no sign or leading zero.
    std::optional<std::uint16_t> parse_port(std::string_view text);

    bool is_loopback(ipv4 address);
    // A single host another PC can send to: not 0.x, loopback excepted by is_loopback, not multicast,
    // not 240/4 and not broadcast. Loopback is a unicast host here; callers refuse it separately.
    bool is_unicast_host(ipv4 address);

    struct target
    {
        ipv4 address;
        std::uint16_t port = default_port;
        std::string prefix; // the code's 8 hex digits (lower case), empty for an address
    };

    enum class code_error { none, format, other_game };

    struct parsed_target
    {
        code_error error = code_error::format;
        target value;
    };

    std::string make_code(std::string_view game_prefix, ipv4 address, std::uint16_t port, std::string_view digest);
    // A pasted code or a typed address; surrounding spaces are ignored and the prefix and hex
    // digits may be in either case. A code for another game's prefix is other_game.
    parsed_target parse_target(std::string_view text, std::string_view game_prefix);
}
