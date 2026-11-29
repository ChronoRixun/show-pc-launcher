#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// Addresses and match codes of a friend match.
//
// GAME-IPv4[:port]-fingerprint-prefix-invitation. The port defaults to 3450.
namespace pvp
{
    inline constexpr std::uint16_t default_port = 3450;
    inline constexpr std::size_t invitation_digits = 32;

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
        std::string prefix;
        std::string invitation;
    };

    enum class code_error { none, format, other_game };

    struct parsed_target
    {
        code_error error = code_error::format;
        target value;
    };

    std::string make_code(std::string_view game_prefix, ipv4 address, std::uint16_t port,
                          std::string_view digest, std::string_view invitation);
    // Surrounding spaces and letter case are ignored. A full invitation code is required.
    parsed_target parse_target(std::string_view text, std::string_view game_prefix);
}
