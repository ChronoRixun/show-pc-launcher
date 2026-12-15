#include "std_include.hpp"
#include "redact.hpp"

#include <algorithm>
#include <array>
#include <regex>

namespace support
{
    namespace
    {
        char fold(const char c)
        {
            if (c == '/') return '\\';
            if (c >= 'A' && c <= 'Z') return static_cast<char>(c - 'A' + 'a');
            return c;
        }

        bool word_char(const char c)
        {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
        }

        bool matches_at(const std::string& text, const std::size_t at, const std::string& value)
        {
            if (value.empty() || at + value.size() > text.size()) return false;
            for (std::size_t i = 0; i < value.size(); ++i)
            {
                if (fold(text[at + i]) != fold(value[i])) return false;
            }
            // Whole values only: a word character next to the match continues another word.
            if (at > 0 && word_char(value.front()) && word_char(text[at - 1])) return false;
            const auto end = at + value.size();
            if (end < text.size() && word_char(value.back()) && word_char(text[end])) return false;
            return true;
        }

        std::string trim_separators(std::string value)
        {
            while (value.size() > 1 && (value.back() == '\\' || value.back() == '/')) value.pop_back();
            return value;
        }

        std::string backslashes(std::string value)
        {
            std::replace(value.begin(), value.end(), '/', '\\');
            return value;
        }

        bool digit(const char c)
        {
            return c >= '0' && c <= '9';
        }

        // An IPv4 address starting at `at`: four 1-3 digit groups 0..255, not part of a longer number or
        // version ("1.2.3.4.5", "1.2.3.4x"). `loopback` is true for 127.0.0.1, which stays readable.
        bool ipv4_at(const std::string& text, const std::size_t at, std::size_t& length, bool& loopback)
        {
            if (at > 0 && (digit(text[at - 1]) || text[at - 1] == '.')) return false;
            std::array<unsigned, 4> parts{};
            std::size_t at_part = at;
            for (std::size_t i = 0; i < parts.size(); ++i)
            {
                if (i)
                {
                    if (at_part >= text.size() || text[at_part] != '.') return false;
                    ++at_part;
                }
                const auto start = at_part;
                while (at_part < text.size() && digit(text[at_part])) ++at_part;
                const auto count = at_part - start;
                if (count < 1 || count > 3) return false;
                unsigned value = 0;
                for (std::size_t j = 0; j < count; ++j) value = value * 10 + static_cast<unsigned>(text[start + j] - '0');
                if (value > 255) return false;
                parts[i] = value;
            }
            if (at_part < text.size() && (digit(text[at_part]) || text[at_part] == '.')) return false;
            length = at_part - at;
            loopback = parts == std::array<unsigned, 4>{127, 0, 0, 1};
            return true;
        }

        // Literal values first (longest first), then IPv4 masking; rule patterns run over the result.
        std::string redact_values(const std::string& text, const std::vector<redaction>& redactions)
        {
            std::string out;
            out.reserve(text.size());
            for (std::size_t i = 0; i < text.size();)
            {
                const auto found = std::find_if(redactions.begin(), redactions.end(),
                    [&](const redaction& r) { return matches_at(text, i, r.value); });
                if (found != redactions.end())
                {
                    out += found->placeholder;
                    i += found->value.size();
                    continue;
                }
                std::size_t length = 0;
                bool loopback = false;
                if (ipv4_at(text, i, length, loopback))
                {
                    if (!loopback)
                    {
                        out += "x.x.x.x";
                        i += length;
                        continue;
                    }
                }
                out.push_back(text[i]);
                ++i;
            }
            return out;
        }
    }

    const std::vector<redaction_rule>& extra_redaction_rules()
    {
        // Filled once the game sessions supply the exact name and account-id formats.
        static const std::vector<redaction_rule> rules;
        return rules;
    }

    std::vector<redaction> make_redactions(const std::string& profile, const std::string& user, const std::string& computer,
                                           const std::string& unix_home)
    {
        std::vector<redaction> out;
        const auto add = [&](const std::string& value, const char* placeholder)
        {
            const auto trimmed = trim_separators(value);
            if (trimmed.size() < 2) return;
            // A drive root or "/" as a "profile" would hide every path.
            if (trimmed == "/" || (trimmed.size() == 2 && trimmed[1] == ':')) return;
            out.push_back({trimmed, placeholder});
        };

        add(profile, "%USERPROFILE%");
        if (!unix_home.empty() && unix_home.front() == '/')
        {
            add(unix_home, "%HOME%");
            add("Z:" + backslashes(trim_separators(unix_home)), "%HOME%");
            // The Linux user name, which Wine's own user name (steamuser) doesn't show.
            const auto home = trim_separators(unix_home);
            if (home.rfind("/home/", 0) == 0 && home.find('/', 6) == std::string::npos) add(home.substr(6), "%USERNAME%");
        }
        add(user, "%USERNAME%");
        add(computer, "%COMPUTERNAME%");

        // Longest first: the profile folder before the user name inside it.
        std::stable_sort(out.begin(), out.end(), [](const redaction& a, const redaction& b) { return a.value.size() > b.value.size(); });
        return out;
    }

    std::string redact_with(const std::string& text, const std::vector<redaction>& redactions,
                            const std::vector<redaction_rule>& rules)
    {
        auto out = redact_values(text, redactions);
        for (const auto& rule : rules)
        {
            if (rule.pattern.empty()) continue;
            try
            {
                out = std::regex_replace(out, std::regex(rule.pattern), rule.replacement);
            }
            catch (const std::regex_error&)
            {
                // A malformed table entry hides nothing rather than failing the bundle.
            }
        }
        return out;
    }

    std::string redact(const std::string& text, const std::vector<redaction>& redactions)
    {
        return redact_with(text, redactions, extra_redaction_rules());
    }

    std::string folder_name(const std::string& path)
    {
        const auto trimmed = trim_separators(path);
        if (trimmed.size() <= 3 && trimmed.size() >= 2 && trimmed[1] == ':') return trimmed.substr(0, 2);
        const auto slash = trimmed.find_last_of("\\/");
        return slash == std::string::npos ? trimmed : trimmed.substr(slash + 1);
    }
}
