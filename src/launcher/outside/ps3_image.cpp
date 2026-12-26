#include "std_include.hpp"
#include "ps3_image.hpp"

#include "show23/input_bytes.hpp"

namespace outside
{
    namespace
    {
        using show23::input_bytes::integer;

        constexpr std::uint64_t sector = 2048;
        constexpr std::size_t max_directory = 4 * 1024 * 1024; // the authors' reader takes no larger one
        constexpr std::size_t max_parts = 16;                  // and no file in more parts

        std::string plain_name(const std::string_view raw, const bool long_names)
        {
            std::string name;
            if (!long_names) name = raw;
            else
                for (std::size_t i = 0; i + 1 < raw.size(); i += 2)
                    // Only the game's own plain names are ever looked for, so any other letter just has to differ.
                    name += raw[i] || static_cast<unsigned char>(raw[i + 1]) >= 0x80 ? '?' : raw[i + 1];
            return name.substr(0, name.find(';')); // the version number behind the name
        }

        bool same_name(const std::string_view a, const std::string_view b)
        {
            const auto lower = [](const char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
            return std::ranges::equal(a, b, {}, lower, lower);
        }

        disc_image::part part_of(const std::string_view record)
        {
            return {integer(record, 2, 4) * sector, integer(record, 10, 4)};
        }
    }

    std::optional<disc_image> disc_image::open(const show23::input_paths::location& file)
    {
        if (file.error != show23::input_paths::path_error::none || file.directory || file.pins.empty() || file.length < 17 * sector) return std::nullopt;
        disc_image result{file.pins.back().get(), file.length};
        std::string block(sector, '\0');
        // A plain image starts with zeros. An encrypted one has the list of its open areas there.
        if (!show23::input_paths::read_at(result.file_, 0, block) || integer(block, 0, 4)) return std::nullopt;
        bool found{};
        for (std::uint64_t at = 16; at < 32 && (at + 1) * sector <= file.length; ++at)
        {
            if (!show23::input_paths::read_at(result.file_, at * sector, block) || std::string_view(block).substr(1, 5) != "CD001") break;
            const auto type = static_cast<unsigned char>(block[0]);
            if (type == 255) break;
            const auto escape = std::string_view(block).substr(88, 3);
            const bool long_names = type == 2 && (escape == "%/@" || escape == "%/C" || escape == "%/E");
            if ((type != 1 && !long_names) || (found && !long_names) || result.long_names_) continue;
            const auto record = std::string_view(block).substr(156, 34);
            const auto root = part_of(record);
            result.root_ = {true, root.size, {root}};
            result.long_names_ = long_names;
            found = true;
        }
        return found && result.inside(result.root_) ? std::optional(result) : std::nullopt;
    }

    bool disc_image::inside(const entry& value) const
    {
        return !value.parts.empty() && std::ranges::all_of(value.parts, [&](const part& piece)
        {
            return piece.offset <= length_ && piece.size <= length_ - piece.offset;
        });
    }

    std::string disc_image::read(const entry& file, const std::size_t limit) const
    {
        if (!file.size || file.size > limit || !inside(file)) return {};
        std::string bytes(static_cast<std::size_t>(file.size), '\0');
        std::size_t done{};
        for (const auto& piece : file.parts)
        {
            if (!piece.size) continue;
            if (piece.size > bytes.size() - done ||
                !show23::input_paths::read_at(file_, piece.offset, std::span(bytes).subspan(done, static_cast<std::size_t>(piece.size)))) return {};
            done += static_cast<std::size_t>(piece.size);
        }
        return done == bytes.size() ? bytes : std::string{};
    }

    std::optional<disc_image::entry> disc_image::find(std::string_view path, bool& damaged) const
    {
        damaged = false;
        auto current = root_;
        while (!path.empty())
        {
            if (!current.directory) return std::nullopt;
            const auto wanted = path.substr(0, path.find('/'));
            path.remove_prefix((std::min)(path.size(), wanted.size() + 1));
            const auto listing = read(current, max_directory);
            if (listing.empty())
            {
                damaged = true;
                return std::nullopt;
            }
            entry next;
            for (std::size_t at = 0; at < listing.size();)
            {
                const auto length = static_cast<std::size_t>(static_cast<unsigned char>(listing[at]));
                if (!length)
                {
                    at = (at / sector + 1) * sector; // records never cross a sector's end
                    continue;
                }
                if (length < 34 || length > listing.size() - at) break;
                const auto record = std::string_view(listing).substr(at, length);
                at += length;
                const auto name_length = static_cast<std::size_t>(static_cast<unsigned char>(record[32]));
                if (33 + name_length > length || !same_name(plain_name(record.substr(33, name_length), long_names_), wanted)) continue;
                const bool directory = record[25] & 2;
                // The same name again is the file's next part. For a folder, or a file with a folder's name, the first one counts.
                if (!next.parts.empty() && (directory || next.directory)) continue;
                if (next.parts.size() == max_parts)
                {
                    damaged = true;
                    return std::nullopt;
                }
                next.directory = directory;
                next.parts.push_back(part_of(record));
                next.size += next.parts.back().size;
            }
            if (next.parts.empty()) return std::nullopt;
            if (!inside(next))
            {
                damaged = true;
                return std::nullopt;
            }
            current = std::move(next);
        }
        return current;
    }
}
