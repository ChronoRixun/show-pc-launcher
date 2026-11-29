#include "std_include.hpp"
#include "match_code.hpp"

#include <array>
#include <cctype>

namespace pvp
{
    namespace
    {
        bool digits(std::string_view text)
        {
            return !text.empty() && std::ranges::all_of(text, [](unsigned char c) { return c >= '0' && c <= '9'; });
        }

        std::optional<unsigned> number(std::string_view text, std::size_t max_digits)
        {
            if (!digits(text) || text.size() > max_digits || (text.size() > 1 && text.front() == '0')) return std::nullopt;
            unsigned value{};
            for (const auto c : text) value = value * 10 + static_cast<unsigned>(c - '0');
            return value;
        }

        std::string_view trim(std::string_view text)
        {
            while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r' || text.front() == '\n'))
                text.remove_prefix(1);
            while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r' || text.back() == '\n'))
                text.remove_suffix(1);
            return text;
        }

        bool same_letters(std::string_view a, std::string_view b)
        {
            return a.size() == b.size() && std::ranges::equal(a, b, [](unsigned char x, unsigned char y)
            {
                return std::tolower(x) == std::tolower(y);
            });
        }

        // "a.b.c.d" or "a.b.c.d:port".
        std::optional<target> endpoint(std::string_view text)
        {
            target out;
            if (const auto colon = text.find(':'); colon != text.npos)
            {
                const auto port = parse_port(text.substr(colon + 1));
                if (!port) return std::nullopt;
                out.port = *port;
                text = text.substr(0, colon);
            }
            const auto address = parse_ipv4(text);
            if (!address) return std::nullopt;
            out.address = *address;
            return out;
        }
    }

    std::optional<ipv4> parse_ipv4(std::string_view text)
    {
        std::uint32_t value{};
        for (int field = 0; field < 4; ++field)
        {
            const auto dot = field < 3 ? text.find('.') : text.size();
            if (dot == text.npos) return std::nullopt;
            const auto octet = number(text.substr(0, dot), 3);
            if (!octet || *octet > 255) return std::nullopt;
            value = value << 8 | *octet;
            text = field < 3 ? text.substr(dot + 1) : std::string_view{};
        }
        return ipv4{value};
    }

    std::string format(const ipv4 address)
    {
        const auto v = address.value;
        return std::format("{}.{}.{}.{}", v >> 24, (v >> 16) & 255, (v >> 8) & 255, v & 255);
    }

    std::optional<std::uint16_t> parse_port(std::string_view text)
    {
        const auto value = number(text, 5);
        if (!value || *value < 1024 || *value > 65535) return std::nullopt;
        return static_cast<std::uint16_t>(*value);
    }

    bool is_loopback(const ipv4 address)
    {
        return address.value >> 24 == 127;
    }

    bool is_unicast_host(const ipv4 address)
    {
        const auto first = address.value >> 24;
        return first != 0 && first < 224 && address.value != 0xffffffffu;
    }

    std::string make_code(const std::string_view game_prefix, const ipv4 address, const std::uint16_t port,
                          const std::string_view digest, const std::string_view invitation)
    {
        auto code = std::string(game_prefix) + '-' + format(address);
        if (port != default_port) code += ':' + std::to_string(port);
        code += '-';
        for (const auto c : digest.substr(0, 8)) code.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        code += '-';
        code += invitation;
        return code;
    }

    parsed_target parse_target(std::string_view text, const std::string_view game_prefix)
    {
        text = trim(text);
        parsed_target out;
        if (text.empty() || text.size() > 72) return out;
        const auto first = text.find('-');
        if (first == text.npos) return out;
        const auto second = text.find('-', first + 1);
        const auto last = text.rfind('-');
        if (second == text.npos || last == second) return out;
        const auto prefix = text.substr(0, first);
        const auto hex = text.substr(second + 1, last - second - 1);
        const auto invitation = text.substr(last + 1);
        const auto middle = text.substr(first + 1, second - first - 1);
        // A code of the same shape for another game (another letter and number prefix).
        const auto code_like = !prefix.empty() && prefix.size() <= 8 &&
            std::ranges::all_of(prefix, [](unsigned char c) { return std::isalnum(c) != 0; });
        if (!code_like) return out;
        const auto hex_digit = [](unsigned char c) { return std::isxdigit(c) != 0; };
        if (hex.size() != 8 || invitation.size() != invitation_digits ||
            !std::ranges::all_of(hex, hex_digit) || !std::ranges::all_of(invitation, hex_digit)) return out;
        const auto host = endpoint(middle);
        if (!host) return out;
        if (!same_letters(prefix, game_prefix))
        {
            out.error = code_error::other_game;
            return out;
        }
        out = {code_error::none, *host};
        for (const auto c : hex) out.value.prefix.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        for (const auto c : invitation)
            out.value.invitation.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        return out;
    }
}
