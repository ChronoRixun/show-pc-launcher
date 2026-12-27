#include "std_include.hpp"
#include "show26_prepare_progress.hpp"

#include <algorithm>
#include <array>
#include <charconv>

namespace show26
{
    namespace
    {
        namespace paths = show23::input_paths;
        constexpr std::string_view prefix = "prepare: progress ";
        constexpr std::size_t longest_line = 160;
        constexpr std::array<std::pair<std::string_view, unsigned>, 6> steps{{
            {"check", 1}, {"cards", 1}, {"files", 2}, {"images", 3}, {"verify", 4}, {"finish", 4}}};

        // Takes the text up to the next space off the line.
        std::string_view word(std::string_view& line)
        {
            const auto end = line.find(' ');
            const auto result = line.substr(0, end);
            line = end == line.npos ? std::string_view{} : line.substr(end + 1);
            return result;
        }

        std::optional<std::uint64_t> number(const std::string_view text)
        {
            std::uint64_t value{};
            const auto end = text.data() + text.size();
            const auto parsed = std::from_chars(text.data(), end, value);
            return parsed.ec == std::errc{} && parsed.ptr == end ? std::optional{value} : std::nullopt;
        }
    }

    std::optional<prepare_position> parse_prepare_line(std::string_view line)
    {
        if (line.ends_with('\r')) line.remove_suffix(1);
        if (!line.starts_with(prefix) || line.ends_with(' ')) return {};
        line.remove_prefix(prefix.size());
        const auto percent = number(word(line));
        const auto name = word(line);
        const auto step = std::ranges::find(steps, name, &std::pair<std::string_view, unsigned>::first);
        if (!percent || *percent > 100 || step == steps.end()) return {};
        if (!line.empty())
        {
            const auto slash = line.find('/');
            if (slash == line.npos || !number(line.substr(0, slash)) || !number(line.substr(slash + 1))) return {};
        }
        return prepare_position{static_cast<unsigned>(*percent), step->second};
    }

    void prepare_progress::append(std::string_view bytes)
    {
        while (!bytes.empty())
        {
            const auto end = bytes.find('\n');
            const auto piece = bytes.substr(0, end);
            // A line this long is none of ours. Drop it instead of keeping it in memory.
            if (piece.size() > longest_line - line_.size()) skipping_ = true;
            if (skipping_) line_.clear();
            else line_ += piece;
            if (end == bytes.npos) return;
            bytes.remove_prefix(end + 1);
            if (const auto found = skipping_ ? std::nullopt : parse_prepare_line(line_))
            {
                const auto before = position_.value_or(prepare_position{});
                position_ = {std::max(before.percent, std::min(found->percent, 99u)), std::max(before.step, found->step)};
            }
            line_.clear();
            skipping_ = false;
        }
    }

    void prepare_progress::succeeded()
    {
        if (position_) position_ = prepare_position{100, 4};
    }

    void prepare_log::poll()
    {
        if (!reader_)
            reader_ = paths::handle(CreateFileW(paths::extended(file_).c_str(), GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!reader_) return;
        std::array<char, 4096> bytes{};
        DWORD count{};
        for (std::size_t read = 0; read < poll_limit && ReadFile(reader_.get(), bytes.data(),
            static_cast<DWORD>(bytes.size()), &count, nullptr) && count; read += count)
            progress_.append({bytes.data(), count});
    }
}
