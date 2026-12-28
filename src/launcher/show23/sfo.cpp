#include "std_include.hpp"
#include "sfo.hpp"
#include "input_bytes.hpp"

#include <algorithm>
#include <array>

namespace show23
{
    namespace
    {
        constexpr std::uint64_t integer_format = 0x0404;

        // Calls visit(name, format, value) for each entry, with the value's stored bytes.
        // False for a malformed file or when visit returns false.
        template <typename Visit>
        bool each_field(const std::string_view bytes, Visit visit)
        {
            constexpr std::size_t header_size = 20;
            constexpr std::size_t entry_size = 16;
            if (bytes.size() < header_size || bytes.size() > sfo_limit ||
                !bytes.starts_with(std::string_view("\0PSF", 4))) return false;

            const auto key_offset = input_bytes::integer(bytes, 8, 4);
            const auto data_offset = input_bytes::integer(bytes, 12, 4);
            const auto entries = input_bytes::integer(bytes, 16, 4);
            if (entries > 4096 || key_offset < header_size + entries * entry_size ||
                data_offset < key_offset || data_offset > bytes.size()) return false;

            const auto keys = bytes.substr(static_cast<std::size_t>(key_offset), static_cast<std::size_t>(data_offset - key_offset));
            const auto data = bytes.substr(static_cast<std::size_t>(data_offset));
            for (std::size_t i = 0; i < entries; ++i)
            {
                const auto entry = header_size + i * entry_size;
                const auto key = static_cast<std::size_t>(input_bytes::integer(bytes, entry, 2));
                const auto end = keys.find('\0', key);
                const auto length = input_bytes::integer(bytes, entry + 4, 4);
                const auto capacity = input_bytes::integer(bytes, entry + 8, 4);
                const auto offset = input_bytes::integer(bytes, entry + 12, 4);
                const auto format = input_bytes::integer(bytes, entry + 2, 2);
                if (key >= keys.size() || end == keys.npos || key == end || length > capacity ||
                    !input_bytes::range(offset, length, data.size()) ||
                    (format != 0x0204 && format != 0x0004 && format != integer_format) ||
                    (format == integer_format && length != 4)) return false;
                if (!visit(keys.substr(key, end - key), format,
                           data.substr(static_cast<std::size_t>(offset), static_cast<std::size_t>(length)))) return false;
            }
            return true;
        }
    }

    std::optional<sfo_metadata> read_sfo(const std::string_view bytes)
    {
        constexpr auto field_limit = 256;
        sfo_metadata result;
        const std::array<std::pair<std::string_view, std::string*>, 4> wanted{{
            {"TITLE_ID", &result.title}, {"CONTENT_ID", &result.content_id},
            {"CATEGORY", &result.category}, {"APP_VER", &result.version}
        }};
        std::array<bool, wanted.size()> seen{};
        const auto valid = each_field(bytes, [&](const std::string_view name, const std::uint64_t format, std::string_view value)
        {
            const auto field = std::find_if(wanted.begin(), wanted.end(), [name](const auto& item) { return item.first == name; });
            if (field == wanted.end()) return true;

            const auto index = static_cast<std::size_t>(field - wanted.begin());
            if (seen[index] || format == integer_format || value.empty() || value.size() > field_limit) return false;
            seen[index] = true;
            if (format == 0x0204)
            {
                const auto terminator = value.find('\0');
                if (terminator == value.npos) return false;
                value = value.substr(0, terminator);
            }
            if (!std::ranges::all_of(value, [](const unsigned char c) { return c >= 0x20 && c <= 0x7e; }))
                return false;
            *field->second = value;
            return true;
        });
        return valid ? std::optional(std::move(result)) : std::nullopt;
    }

    std::optional<std::string> sfo_text(const std::string_view bytes, const std::string_view name)
    {
        std::string result;
        bool seen{};
        const auto valid = each_field(bytes, [&](const std::string_view field, const std::uint64_t format, std::string_view value)
        {
            if (field != name) return true;
            if (seen || format == integer_format || value.size() > 256) return false;
            seen = true;
            value = value.substr(0, value.find('\0'));
            if (!std::ranges::all_of(value, [](const unsigned char c) { return c >= 0x20 && c <= 0x7e; })) return false;
            result = value;
            return true;
        });
        return valid ? std::optional(std::move(result)) : std::nullopt;
    }

    std::string sfo_difference(const std::string_view bytes, const sfo_reference& expected)
    {
        struct rule { std::string_view name, text; bool number{}, absent{}, seen{}; };
        // The last five are absent from the supported copies: the engine would save under another title
        // and hand the game other start parameters if they were there.
        std::array rules{
            rule{"TITLE_ID", expected.title_id}, rule{"CONTENT_ID", expected.content_id}, rule{"CATEGORY", expected.category},
            rule{"APP_VER", expected.version}, rule{"TITLE", expected.title}, rule{"ATTRIBUTE", {}, true},
            rule{"INSTALL_DIR_SAVEDATA", {}, false, true}, rule{"USER_DEFINED_PARAM_1", {}, false, true},
            rule{"USER_DEFINED_PARAM_2", {}, false, true}, rule{"USER_DEFINED_PARAM_3", {}, false, true},
            rule{"USER_DEFINED_PARAM_4", {}, false, true}};
        std::string different;
        const auto valid = each_field(bytes, [&](const std::string_view name, const std::uint64_t format, std::string_view value)
        {
            const auto found = std::ranges::find(rules, name, &rule::name);
            if (found == rules.end()) return true;
            auto same = !found->absent && !found->seen && found->number == (format == integer_format);
            found->seen = true;
            if (same && found->number) same = input_bytes::integer(value, 0, 4) == expected.attribute;
            else if (same)
            {
                // The engine stops at the first NUL and the scripts trim only trailing ones: nothing may follow it.
                const auto last = value.find_last_not_of('\0');
                same = value.substr(0, last == value.npos ? 0 : last + 1) == found->text &&
                    (format != 0x0204 || value.size() > found->text.size());
            }
            if (!same && different.empty()) different = name;
            return true;
        });
        if (!valid) return "PSF";
        if (!different.empty()) return different;
        const auto missing = std::ranges::find_if(rules, [](const rule& item) { return !item.absent && !item.seen; });
        return missing == rules.end() ? std::string{} : std::string(missing->name);
    }
}
