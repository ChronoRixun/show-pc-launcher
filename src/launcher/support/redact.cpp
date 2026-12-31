#include "std_include.hpp"
#include "redact.hpp"

#include <algorithm>
#include <array>
#include <regex>
#include <string_view>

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
        // version ("1.2.3.4.5", "1.2.3.4x"). `loopback` is true for 127.x.x.x, which stays readable.
        bool ipv4_at(std::string_view text, const std::size_t at, std::size_t& length, bool& loopback)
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
            loopback = parts[0] == 127;
            return true;
        }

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
                out.push_back(text[i]);
                ++i;
            }
            return out;
        }

        std::string body_marker(const std::size_t bytes)
        {
            return "[body removed: " + std::to_string(bytes) + " bytes]";
        }

        // Take the whole tail even when a log writer truncated JSON or XML mid-field.
        void remove_tail(std::string& line, const std::size_t start)
        {
            const auto value = line.find_first_not_of(" \t", start);
            if (value != line.npos) line.replace(value, line.npos, body_marker(line.size() - value));
        }

        void remove_bodies(std::string& line)
        {
            std::smatch match;
            if (line.find("[web] ") != line.npos)
            {
                static const std::regex web(R"(\[web\] [A-Z]+ \S+)");
                static const std::regex status(R"( -> [0-9]{3}\b)");
                if (std::regex_search(line, match, web))
                {
                    const auto path_end = match[0].second;
                    // A POST can print the request body between the path and the status.
                    if (std::regex_search(path_end, line.cend(), match, status))
                    {
                        const auto start = static_cast<std::size_t>(path_end - line.cbegin());
                        const auto length = static_cast<std::size_t>(match[0].first - path_end);
                        remove_tail(line, static_cast<std::size_t>(match[0].second - line.cbegin()));
                        if (length) line.replace(start, length, " " + body_marker(length - 1));
                    }
                    else remove_tail(line, static_cast<std::size_t>(path_end - line.cbegin()));
                    return;
                }
            }
            if (line.find("<- request #") != line.npos || line.find("reply body #") != line.npos)
            {
                static const std::regex request(R"((?:<- request #\d+ \S+ (?=[{\[])|reply body #\d+ \S+: ))");
                if (std::regex_search(line, match, request))
                {
                    remove_tail(line, static_cast<std::size_t>(match.position() + match.length()));
                    return;
                }
            }
            if (line.find("reqId=") != line.npos)
            {
                static const std::regex response(R"(reqId=0x[\da-fA-F]+ -> \d+ bytes:)");
                if (std::regex_search(line, match, response))
                {
                    remove_tail(line, static_cast<std::size_t>(match.position() + match.length()));
                    return;
                }
            }
            for (auto at = line.find(':'); at != line.npos; at = line.find(':', at + 1))
            {
                const auto header = [&](const std::string_view key)
                {
                    if (at < key.size()) return false;
                    const auto start = at - key.size();
                    return (!start || !word_char(line[start - 1])) &&
                        std::equal(key.begin(), key.end(), line.begin() + start,
                            [](const char a, const char b) { return a == fold(b); });
                };
                if (header("cookie") || header("authorization"))
                {
                    remove_tail(line, at + 1);
                    return;
                }
            }
        }

        bool lower_hex(const char c)
        {
            return digit(c) || (c >= 'a' && c <= 'f');
        }

        bool hex_digit(const char c)
        {
            return lower_hex(c) || (c >= 'A' && c <= 'F');
        }

        bool file_hash(std::string_view prefix)
        {
            // A pairing PIN is also labelled SHA-256, but isn't a file digest.
            if (prefix.ends_with("PAIRING SHA-256 PIN ")) return false;
            static const std::regex label(R"(\b(?:sha-?256|hash|fingerprint|checksum)\b)", std::regex::icase);
            return std::regex_search(prefix.begin(), prefix.end(), label);
        }

        // Scan runs once. A single protocol line can be megabytes long, so don't use
        // a regex with a repeated group for a hex dump. Counts are printed text bytes.
        void remove_hex(std::string& line)
        {
            if (line.size() < 23 || line.starts_with("show-pc launcher ") || line.starts_with("[launcher] ")) return;
            std::string out;
            std::size_t copied = 0;
            for (std::size_t i = 0; i < line.size();)
            {
                if (!hex_digit(line[i])) { ++i; continue; }
                const auto start = i;
                while (i < line.size() && hex_digit(line[i])) ++i;
                if (i - start == 2 && lower_hex(line[start]) && lower_hex(line[start + 1]))
                {
                    while (i + 2 < line.size() && line[i] == ' ' && lower_hex(line[i + 1]) &&
                           lower_hex(line[i + 2]) && (i + 3 == line.size() || !hex_digit(line[i + 3]))) i += 3;
                    if (i - start < 23) continue;
                    if (line.compare(i, 6, " ... (") == 0)
                    {
                        auto end = i + 6;
                        while (end < line.size() && digit(line[end])) ++end;
                        if (end > i + 6 && line.compare(end, 7, " bytes)") == 0) i = end + 7;
                    }
                }
                else
                {
                    if (i - start < 32) continue;
                    if (i - start == 64 && file_hash(std::string_view(line).substr(0, start))) continue;
                }
                out.append(line, copied, start - copied);
                out += body_marker(i - start);
                copied = i;
            }
            if (copied)
            {
                out.append(line, copied);
                line.swap(out);
            }
        }

        // Collect captures before assigning labels. This keeps encounter order across
        // different formats and avoids interpreting a replacement as another input.
        struct fields
        {
            const std::string& line;
            std::vector<std::pair<std::size_t, std::size_t>> ranges;

            void capture(const std::regex& pattern)
            {
                for (std::sregex_iterator it(line.begin(), line.end(), pattern), end; it != end; ++it)
                {
                    const auto& match = *it;
                    for (std::size_t n = 1; n < match.size(); ++n)
                        if (match[n].matched) ranges.emplace_back(match.position(n), match.length(n));
                }
            }

            std::string replace(const auto& label)
            {
                std::sort(ranges.begin(), ranges.end());
                std::string result;
                std::size_t copied = 0;
                for (const auto& [start, size] : ranges)
                {
                    if (start < copied) continue; // e.g. a Show 23 ID also matched by field
                    result.append(line, copied, start - copied);
                    result += label(line.substr(start, size));
                    copied = start + size;
                }
                result.append(line, copied);
                return result;
            }
        };

        void find_names(fields& names)
        {
            const auto& line = names.line;
            // The suffix belongs to the name for replacement, but not for lookup.
            static const std::string name = R"(((?:[A-Za-z0-9 _-]|%USERNAME%|%COMPUTERNAME%){1,24}?(?:#\d{3,4}| \^[0-9a-z]{4,6}\^)?))";
            if (line.find('\'') != line.npos)
            {
                static const std::regex quoted(
                    R"((?:(?:npid|onlineId|owner|handle|peer)=|(?:game|pairing) uses |user_id=\d+ \(|)"
                    R"(Friend(?:Query|New|Lost|Status)(?: from)? |this game calls its player |the other player sees )')" + name + "'");
                static const std::regex endpoint("'" + name + R"(' -> \d{1,3}\.)");
                names.capture(quoted);
                if (line.find("' -> ") != line.npos) names.capture(endpoint);
                if (line.find("DD squads bound:") != line.npos)
                {
                    static const std::regex team("(?:own|peer) '" + name + "' \\(first starter ");
                    names.capture(team);
                }
            }
            if (line.find("download0/") != line.npos)
            {
                // The games look for some files of their own under the online name, in capitals.
                static const std::regex file("\\bdownload0/" + name +
                    R"(_(?:[A-Z]+_ROSTERS|RTTS|VULGARITY_FILTER|UNIFORMS|ACCOUNTID)\.(?:ZIP|DAT)\b)");
                names.capture(file);
            }
            if (line.find("APS5_LOCAL_NP_NAME: ") != line.npos)
            {
                static const std::regex local("APS5_LOCAL_NP_NAME: " + name + "$");
                names.capture(local);
            }
            if (line.find("] signed in as ") != line.npos)
            {
                static const std::regex signed_in(R"(\] signed in as )" + name + R"( \(0x)");
                names.capture(signed_in);
            }
            if (line.find("BB_USER_NAME=") != line.npos)
            {
                static const std::regex user("BB_USER_NAME=" + name + R"((?= for both processes| \(|$|[,;]))");
                names.capture(user);
            }
            if (line.find("LOCAL SERVER READY") != line.npos)
            {
                static const std::regex ready("; " + name + R"( account \d+)");
                names.capture(ready);
            }
            if (line.find("olGameSessionPlayerAnnounce") != line.npos)
            {
                static const std::regex announce(", " + name + R"(, \d+ bytes\))");
                names.capture(announce);
            }
            if (line.find("opponent ") != line.npos || line.find("matched with ") != line.npos)
            {
                static const std::regex opponent("opponent " + name + ", id |matched with " + name + R"((?: \(|,))");
                names.capture(opponent);
            }
            if (line.find("DD Friend challenge from ") != line.npos)
            {
                // The frame announcement "[cN] -> DD Friend challenge from <name> (<n> bytes)" (no colon).
                static const std::regex frame("DD Friend challenge from " + name + R"( \(\d+ bytes\))");
                names.capture(frame);
            }
            if (line.find("DD Friend: ") != line.npos)
            {
                static const std::regex accepted("DD Friend: " + name + R"( (?:accepted|declined) \(\d+ bytes\))");
                names.capture(accepted);
                static const std::regex presence("DD Friend: (?:listed|present) as " + name + R"( \()");
                static const std::regex challenge(
                    R"(DD Friend: (?:unreadable )?challenge (?:[0-9a-f]{8} (?:to|from)|from) )" + name +
                    R"((?=, class | with other settings:| refused \(| \(|$))");
                static const std::regex tagged("DD Friend: " + name +
                    " (?:is in a game;|has a new tag,|is listed under another tag)");
                static const std::regex shown("shown as " + name + "$");
                static const std::regex knock("DD Friend: (?:a knock from |knocks from (?:the network of )?)" +
                    name + " (?:under another tag|ended without a game)");
                static const std::regex refused("DD Friend: the server of " + name + " refused the challenge");
                names.capture(presence);
                names.capture(challenge);
                names.capture(tagged);
                names.capture(shown);
                names.capture(knock);
                names.capture(refused);
            }
            if (line.find("Co-op: ") != line.npos || line.find("Friend request from ") != line.npos)
            {
                static const std::regex message(
                    R"((?:Friend request from |Co-op: invitation \S+ from ))" + name + R"((?= \(|$))" +
                    "|Co-op: [^:]+: " + name + " (?:is now your friend|removed you as a friend|is online|is offline)");
                names.capture(message);
            }
        }

        void find_accounts(fields& ids)
        {
            const auto& line = ids.line;
            if (line.find("account") != line.npos || line.find("AcctId") != line.npos ||
                line.find("BB_LOCAL_ACCOUNT_ID=") != line.npos || line.find("\"id\"") != line.npos ||
                line.find("\"player_id\"") != line.npos || line.find("\"acct_id\"") != line.npos)
            {
                static const std::regex field(
                    R"re((?:\b(?:accountId|AcctId)["'=: \t]+|\baccount |BB_LOCAL_ACCOUNT_ID=|)re"
                    R"re("(?:player_id|acct_id|id)"\s*:\s*"?)(0x[\da-fA-F]+|\d+))re");
                ids.capture(field);
                // Also seen in engine URLs. A list can use literal or URL-encoded commas.
                for (auto at = line.find("accountIds="); at != line.npos; at = line.find("accountIds=", at))
                {
                    at += 11;
                    while (at < line.size() && digit(line[at]))
                    {
                        const auto start = at;
                        while (at < line.size() && digit(line[at])) ++at;
                        ids.ranges.emplace_back(start, at - start);
                        if (line.compare(at, 1, ",") == 0) ++at;
                        else if (line.compare(at, 3, "%2C") == 0 || line.compare(at, 3, "%2c") == 0) at += 3;
                        else break;
                        while (at < line.size() && line[at] == ' ') ++at;
                    }
                }
            }
            if (line.find(" 0x") != line.npos)
            {
                static const std::regex words(R"(\bid (0x[\da-fA-F]{9,17})\b|\b(?:player|peer) (0x[\da-fA-F]{8})\b)");
                static const std::regex invite(R"(invite search: ids (0x[\da-fA-F]+) (0x[\da-fA-F]+))");
                ids.capture(words);
                ids.capture(invite);
            }
            if (line.find("olChatMessage") != line.npos)
            {
                static const std::regex target(R"(\bto (\d+),)");
                ids.capture(target);
            }
            if (line.find("] signed in as ") != line.npos)
            {
                static const std::regex signed_in(R"(\] signed in as [^()]* \((0x[\da-fA-F]+)\))");
                ids.capture(signed_in);
            }
            if (line.find("download0") != line.npos)
            {
                // Signed in, the games keep small files under the account: US96_<account>.DAT, 0_<account>_0/1.
                static const std::regex file(R"(\bdownload0[\\/]+\w*?_(\d{15,20})(?=[_.\\/]))");
                ids.capture(file);
            }
            // Whatever the line says around it, a whole number this long is an account. Memory addresses are
            // as long but start with a zero.
            for (std::size_t at = 0; at < line.size();)
            {
                if (!digit(line[at])) { ++at; continue; }
                const auto start = at;
                while (at < line.size() && digit(line[at])) ++at;
                const bool whole = (!start || (!word_char(line[start - 1]) && line[start - 1] != '.')) &&
                    (at == line.size() || !word_char(line[at])) &&
                    !(at + 1 < line.size() && line[at] == '.' && digit(line[at + 1]));
                if (whole && line[start] != '0' && at - start >= 15 && at - start <= 20) ids.ranges.emplace_back(start, at - start);
            }
        }

        bool ipv6_at(const std::string& text, std::size_t at, std::size_t& length, bool& loopback)
        {
            if (at && (word_char(text[at - 1]) || text[at - 1] == ':' || text[at - 1] == '.')) return false;
            auto end = at;
            while (end < text.size() && end - at <= 45 &&
                (hex_digit(text[end]) || text[end] == ':' || text[end] == '.')) ++end;
            if (end < text.size() && (word_char(text[end]) || text[end] == ':' || text[end] == '.')) return false;
            auto address = std::string_view(text).substr(at, end - at);
            if (address.ends_with('.')) address.remove_suffix(1); // Sentence punctuation.
            if (address.size() > 45 || std::ranges::count(address, ':') < 2) return false;
            // A bare "::" or "a::b" is far more often code or noise than anybody's address.
            if (std::ranges::count_if(address, hex_digit) < 3) return false;
            unsigned groups = 0;
            bool compressed = false;
            for (std::size_t pos = 0; pos < address.size();)
            {
                if (address[pos] == ':')
                {
                    if (compressed || !address.substr(pos).starts_with("::")) return false;
                    compressed = true;
                    pos += 2;
                    continue;
                }
                auto next = address.find(':', pos);
                if (next == address.npos) next = address.size();
                const auto group = address.substr(pos, next - pos);
                if (group.find('.') != group.npos)
                {
                    std::size_t bytes = 0;
                    bool v4_loopback = false;
                    if (next != address.size() || !ipv4_at(group, 0, bytes, v4_loopback) ||
                        bytes != group.size()) return false;
                    groups += 2;
                }
                else
                {
                    if (group.size() > 4) return false;
                    ++groups;
                }
                if (next == address.size() || address.substr(next).starts_with("::")) pos = next;
                else if (++next == address.size()) return false;
                else pos = next;
            }
            if (compressed ? groups >= 8 : groups != 8) return false;
            loopback = address.ends_with('1') && address.substr(0, address.size() - 1).find_first_not_of("0:") == address.npos;
            end = at + address.size();
            if (end < text.size() && text[end] == '%')
            {
                ++end;
                while (end < text.size() && (word_char(text[end]) || text[end] == '-' || text[end] == '.' ||
                    text[end] == '%' || static_cast<unsigned char>(text[end]) >= 128)) ++end;
            }
            length = end - at;
            return true;
        }

        void append_addresses(std::string& out, const std::string& text)
        {
            for (std::size_t i = 0; i < text.size();)
            {
                std::size_t length = 0;
                bool loopback = false;
                if ((hex_digit(text[i]) || text[i] == ':') && ipv6_at(text, i, length, loopback))
                {
                    if (loopback) out += "::1";
                    else out += "x:x:x:x:x:x:x:x";
                    i += length;
                }
                else if (digit(text[i]) && ipv4_at(text, i, length, loopback))
                {
                    if (loopback) out.append(text, i, length);
                    else out += "x.x.x.x";
                    i += length;
                }
                else if (text[i] == 'a' && i + 15 <= text.size() && text.compare(i, 7, "addr=0x") == 0 &&
                         std::all_of(text.data() + i + 7, text.data() + i + 15, hex_digit) &&
                         (i + 15 == text.size() || !hex_digit(text[i + 15])))
                {
                    // Network order: the first two hex digits are the first octet.
                    if (text[i + 7] == '7' && fold(text[i + 8]) == 'f') out.append(text, i, 15);
                    else out += "addr=x.x.x.x";
                    i += 15;
                }
                else out.push_back(text[i++]);
            }
        }
    }

    // Text a player typed in a game's text prompt (team names, chat, anything), which the engines echo as
    // "Runtime: ImeDialog text: <text>". The whole value goes, whatever it contains.
    static void remove_typed_text(std::string& line)
    {
        static constexpr std::string_view marker = "ImeDialog text: ";
        const auto at = line.find(marker);
        if (at == line.npos || at + marker.size() == line.size()) return;
        line.replace(at + marker.size(), line.npos, "[text removed]");
    }

    const std::vector<redaction_rule>& extra_redaction_rules()
    {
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

    redactor::redactor(const std::vector<redaction>& literals) : literals_(literals) {}

    std::string redactor::player(std::string name)
    {
        const auto suffix = name.find_first_of("#^");
        if (suffix != name.npos) name.resize(name[suffix] == '^' ? suffix - 1 : suffix);
        // Online names don't differ by case, and the games write them both ways.
        std::transform(name.begin(), name.end(), name.begin(), fold);
        const auto [it, added] = players_.try_emplace(name);
        if (added)
        {
            std::string letters;
            for (auto n = players_.size(); n != 0; n = (n - 1) / 26)
                letters.insert(letters.begin(), static_cast<char>('A' + (n - 1) % 26));
            it->second = "Player " + letters;
        }
        return it->second;
    }

    std::string redactor::account(std::string id)
    {
        if (id.starts_with("0x"))
        {
            std::transform(id.begin(), id.end(), id.begin(), fold);
            const auto first = id.find_first_not_of('0', 2);
            id.erase(2, first == id.npos ? id.size() - 3 : first - 2);
        }
        // The account every offline game uses, which says nothing about the player.
        if (id == "81985529216486895" || id == "0x123456789abcdef") return "demo-account";
        const auto [it, added] = accounts_.try_emplace(id);
        if (added) it->second = "account-" + std::to_string(accounts_.size());
        return it->second;
    }

    std::string redactor::apply(const std::string& text)
    {
        std::string out;
        out.reserve(text.size());
        for (std::size_t at = 0; at < text.size();)
        {
            const auto lf = text.find('\n', at);
            const auto end = lf == text.npos ? text.size() : lf;
            const auto next = lf == text.npos ? end : lf + 1;
            const auto content = end > at && text[end - 1] == '\r' ? end - 1 : end;
            auto line = redact_values(text.substr(at, content - at), literals_);
            remove_typed_text(line);
            remove_bodies(line);
            remove_hex(line);

            fields names{line, {}};
            find_names(names);
            if (!names.ranges.empty()) line = names.replace([this](const auto& value) { return player(value); });
            fields ids{line, {}};
            find_accounts(ids);
            if (!ids.ranges.empty()) line = ids.replace([this](const auto& value) { return account(value); });

            append_addresses(out, line);
            out.append(text, content, next - content);
            at = next;
        }
        return out;
    }

    std::string redact_with(const std::string& text, const std::vector<redaction>& redactions,
                            const std::vector<redaction_rule>& rules)
    {
        std::string out;
        append_addresses(out, redact_values(text, redactions));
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
        return redactor(redactions).apply(text);
    }

    bool contains_private_value(const std::string& text, const std::vector<redaction>& redactions)
    {
        for (std::size_t at = 0; at < text.size(); ++at)
            for (const auto& value : redactions)
                if (matches_at(text, at, value.value)) return true;
        return false;
    }

    std::string hide_folders(const std::string& text)
    {
        const auto separator = [](const char c) { return c == '\\' || c == '/'; };
        const auto letter = [](const char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
        const auto same = [](std::string_view a, std::string_view b)
        {
            return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(),
                [](const char x, const char y) { return fold(x) == fold(y); });
        };
        const auto listed = [&](std::string_view value, const auto& names)
        {
            return std::ranges::any_of(names, [&](std::string_view name) { return same(value, name); });
        };
        // The launcher's own folders and the game's: everything from here on says nothing about a person.
        static constexpr std::string_view under_data[] = {"profiles", "logs", "run", "runtime", "games", "mods", "cache",
            "launcher-ui", "packages", "server", "game", "updates"};
        static constexpr std::string_view under_launcher[] = {"data", "logs", "versions", "user", "packages"};
        static constexpr std::string_view game_folders[] = {"FRONTEND", "SNDPS4", "sce_sys", "sce_module"};
        static constexpr std::string_view system_folders[] = {"Windows", "Program Files", "Program Files (x86)", "ProgramData"};
        static constexpr std::string_view extensions[] = {"bin", "dat", "zip", "log", "ini", "json", "txt", "py", "exe", "dll",
            "prx", "sprx", "self", "elf", "c", "h", "cpp", "hpp", "tmp", "sfo", "pak", "tex", "wav", "cam", "db", "pem", "crt",
            "key", "png", "jpg", "bmp", "spv", "xml", "csv", "tsv", "pkg", "cmd", "bat", "ps1"};
        static constexpr std::string_view homes[] = {"%USERPROFILE%", "%HOME%"};

        std::string out;
        out.reserve(text.size());
        for (std::size_t at = 0; at < text.size();)
        {
            // Where the path below the drive, the home folder or the network name starts; 0: no path here.
            std::size_t start = 0;
            bool home = false;
            const char before = at ? text[at - 1] : ' ';
            if (letter(text[at]) && !word_char(before) && at + 2 < text.size() && text[at + 1] == ':' && separator(text[at + 2]))
                start = at + 2;
            else if (text[at] == '%')
            {
                for (const auto name : homes)
                    if (text.compare(at, name.size(), name) == 0 && at + name.size() < text.size() && separator(text[at + name.size()]))
                    {
                        start = at + name.size();
                        home = true;
                    }
            }
            else if (text[at] == '\\' && at + 2 < text.size() && text[at + 1] == '\\' && !word_char(before) && !separator(before) &&
                before != ':' && before != ']' && before != '%')
                start = at + 1;
            if (!start)
            {
                out += text[at++];
                continue;
            }
            const bool network = text[at] == '\\';
            const auto first = start;
            while (start < text.size() && separator(text[start])) ++start;
            // \\?\D:\ and \\.\D:\ lead to a drive; a folder that is already named stays.
            if (start >= text.size() || text[start] == '[' || text[start] == '?' || (network && text[start] == '.'))
            {
                out.append(text, at, start - at);
                at = start;
                continue;
            }

            std::vector<std::pair<std::size_t, std::size_t>> parts;
            auto part = start;
            auto end = start;
            for (; end < text.size(); ++end)
            {
                const char c = text[end];
                if (static_cast<unsigned char>(c) < ' ' || std::string_view("\"<>|*?:").find(c) != std::string_view::npos) break;
                // An apostrophe inside a name goes on; a closing quote doesn't.
                if (c == '\'' && (end + 1 == text.size() || !word_char(text[end + 1]))) break;
                if (!separator(c)) continue;
                if (text[end - 1] == ' ') break; // "a / b" in a sentence
                if (end > part) parts.emplace_back(part, end);
                part = end + 1;
            }
            // "a.bin to E:\b.bin": the next path starts at its drive letter.
            if (end < text.size() && text[end] == ':' && end > part && letter(text[end - 1]) &&
                (end - 1 == part || !word_char(text[end - 2]))) --end;
            if (end > part) parts.emplace_back(part, end);
            if (parts.empty())
            {
                out.append(text, at, end - at);
                at = end;
                continue;
            }

            const auto name = [&](const std::size_t index)
            {
                auto value = std::string_view(text).substr(parts[index].first, parts[index].second - parts[index].first);
                // Text after the path belongs to its last part.
                if (index + 1 == parts.size()) value = value.substr(0, value.find_first_of(" ,;)"));
                return value;
            };
            const auto whole = [&](const std::size_t index)
            {
                return std::string_view(text).substr(parts[index].first, parts[index].second - parts[index].first);
            };
            if (!network && (listed(whole(0), system_folders) || (home && same(whole(0), "AppData"))))
            {
                out.append(text, at, end - at);
                at = end;
                continue;
            }

            auto anchor = parts.size();
            for (auto i = parts.size(); i-- > (home ? 0u : 1u);)
            {
                const auto next = i + 1 < parts.size() ? name(i + 1) : std::string_view{};
                if (std::ranges::find(game_folders, name(i)) != std::end(game_folders) ||
                    (same(name(i), "data") && listed(next, under_data)) ||
                    (same(name(i), "show-pc") && listed(next, under_launcher)))
                {
                    anchor = i;
                    break;
                }
            }
            out.append(text, at, start - at);
            // Keep the kind of separator the path uses: "\", "/" or an escaped "\\".
            const auto divider = network ? std::string("\\") : text.substr(first, start - first);
            if (anchor < parts.size())
            {
                if (anchor) out.append("[folder]").append(divider);
                out.append(text, parts[anchor].first, end - parts[anchor].first);
                at = end;
                continue;
            }
            // Nothing known in it: only a file's own name stays.
            if (parts.size() > 1) out.append("[folder]").append(divider);
            const auto last = whole(parts.size() - 1);
            const auto dot = last.find('.');
            bool file = false;
            for (auto point = dot; point != last.npos && !file; point = last.find('.', point + 1))
            {
                const auto tail = last.substr(point + 1);
                file = listed(tail.substr(0, tail.find_first_of(" ,;)'")), extensions);
            }
            if (file) out.append(last);
            else
            {
                if (parts.size() == 1) out.append("[folder]");
                else out.resize(out.size() - divider.size()); // "[folder]" already covers it
                const auto rest = last.find_first_of(",;()");
                if (rest != last.npos) out.append(last.substr(rest && last[rest - 1] == ' ' ? rest - 1 : rest));
            }
            at = end;
        }
        return out;
    }

    std::string hide_key_values(const std::string& text)
    {
        const auto word = [](const char c)
        {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        };
        // The same 16 bytes written one by one: "0A 1B ...", with any one separator. 0 when it isn't that.
        const auto pairs_end = [&](const std::size_t start) -> std::size_t
        {
            const auto pair = [&](const std::size_t at)
            {
                return at + 2 <= text.size() && hex_digit(text[at]) && hex_digit(text[at + 1]) && (at + 2 == text.size() || !word(text[at + 2]));
            };
            if (!pair(start) || start + 2 >= text.size()) return 0;
            const auto separator = text[start + 2];
            if (separator != ' ' && separator != ':' && separator != '-' && separator != ',') return 0;
            auto end = start + 2;
            std::size_t count = 1;
            for (; end < text.size() && text[end] == separator && pair(end + 1); end += 3) ++count;
            return count >= 16 ? end : 0;
        };
        std::string result;
        for (std::size_t at = 0; at < text.size();)
        {
            if (!word(text[at]))
            {
                result += text[at++];
                continue;
            }
            if (const auto end = pairs_end(at))
            {
                result += "[hidden value]";
                at = end;
                continue;
            }
            auto end = at;
            while (end < text.size() && word(text[end])) ++end;
            const auto run = std::string_view(text).substr(at, end - at);
            const auto digits = run.size() == 34 && (run.starts_with("0x") || run.starts_with("0X")) ? run.substr(2) : run;
            const bool key = digits.size() == 32 && digits.find_first_not_of("0123456789abcdefABCDEF") == digits.npos;
            result += key ? std::string_view("[hidden value]") : run;
            at = end;
        }
        return result;
    }

    std::string folder_name(const std::string& path)
    {
        const auto trimmed = trim_separators(path);
        if (trimmed.size() <= 3 && trimmed.size() >= 2 && trimmed[1] == ':') return trimmed.substr(0, 2);
        const auto slash = trimmed.find_last_of("\\/");
        return slash == std::string::npos ? trimmed : trimmed.substr(slash + 1);
    }
}
