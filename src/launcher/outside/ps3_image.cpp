#include "std_include.hpp"
#include "ps3_image.hpp"

#include "show23/input_bytes.hpp"

#include <initializer_list>
#include <set>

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

        // Calls `use` with each record of a folder and the name in it, until it returns false.
        void each_record(const std::string_view listing, const auto& use)
        {
            for (std::size_t at = 0; at < listing.size();)
            {
                const auto length = static_cast<std::size_t>(static_cast<unsigned char>(listing[at]));
                if (!length)
                {
                    at = (at / sector + 1) * sector; // records never cross a sector's end
                    continue;
                }
                if (length < 34 || length > listing.size() - at) return;
                const auto record = listing.substr(at, length);
                at += length;
                const auto name_length = static_cast<std::size_t>(static_cast<unsigned char>(record[32]));
                if (33 + name_length <= length && !use(record, record.substr(33, name_length))) return;
            }
        }
    }

    std::optional<disc_image> disc_image::open(const show23::input_paths::location& file)
    {
        auto result = read_volume(file);
        std::string start(4, '\0');
        // A plain image starts with zeros. The authors' reader takes any other start for an encrypted image.
        return result && show23::input_paths::read_at(result->file_, 0, start) && !integer(start, 0, 4) ? std::move(result) : std::nullopt;
    }

    bool disc_image::surely_encrypted(const show23::input_paths::location& file)
    {
        const auto image = read_volume(file);
        std::string first(sector, '\0');
        if (!image || !show23::input_paths::read_at(image->file_, 0, first)) return false;
        // The list: how many open areas there are, and the first and last sector of each. Between them it is closed.
        const auto count = integer(first, 0, 4, true);
        if (count < 2 || count > (sector - 8) / 8) return false;
        std::vector<std::pair<std::uint64_t, std::uint64_t>> open_areas;
        for (std::size_t i = 0; i < count; ++i)
        {
            const std::pair area{integer(first, 8 + i * 8, 4, true), integer(first, 12 + i * 8, 4, true)};
            if (area.first > area.second || (i ? area.first <= open_areas.back().second : area.first != 0)) return false;
            open_areas.push_back(area);
        }

        bool unreadable{};
        // True when this place shows that the image is readable after all, or is only damaged: then nothing is certain.
        const auto uncertain = [&](const entry& place, const auto& right)
        {
            const auto at = place.parts.front().offset / sector;
            if (std::ranges::any_of(open_areas, [&](const auto& area) { return at >= area.first && at <= area.second; })) return false; // says nothing
            std::string block(sector, '\0');
            if (!show23::input_paths::read_at(image->file_, at * sector, block) || right(std::string_view(block), at)) return true;
            // Zeros, text or a damaged file aren't encrypted: in random data nearly every value comes up in a sector.
            if (std::set<char>(block.begin(), block.end()).size() < 240) return true;
            unreadable = true;
            return false;
        };
        // A folder's first record is the folder itself.
        const auto folder = [](const std::string_view block, const std::uint64_t at)
        {
            return block[0] == 34 && block[32] == 1 && block[33] == 0 && integer(block, 2, 4) == at;
        };
        if (uncertain(image->root_, folder)) return false;
        for (const auto& [path, start] : std::initializer_list<std::pair<std::string_view, std::string_view>>{
                 {"PS3_GAME", {}}, {"PS3_GAME/PARAM.SFO", {"\0PSF", 4}}, {"PS3_GAME/ICON0.PNG", "\x89PNG"},
                 {"PS3_GAME/USRDIR", {}}, {"PS3_GAME/USRDIR/EBOOT.BIN", {"SCE\0", 4}}, {"PS3_GAME/USRDIR/SPECIALWAD.SDAT", {"NPD\0", 4}}})
        {
            bool damaged{};
            const auto found = image->find(path, damaged);
            if (!found || found->directory != start.empty()) continue;
            if (start.empty() ? uncertain(*found, folder) :
                    uncertain(*found, [start](const std::string_view block, std::uint64_t) { return block.starts_with(start); })) return false;
        }
        return unreadable;
    }

    std::optional<disc_image> disc_image::read_volume(const show23::input_paths::location& file)
    {
        if (file.error != show23::input_paths::path_error::none || file.directory || file.pins.empty() || file.length < 17 * sector) return std::nullopt;
        disc_image result{file.pins.back().get(), file.length};
        std::string block(sector, '\0');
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

    bool disc_image::complete(const entry& folder) const
    {
        constexpr std::size_t max_folders = 2048; // the authors' reader takes no more entries altogether
        std::vector<entry> folders{folder};
        std::set<std::uint64_t> seen{folder.parts.front().offset};
        for (std::size_t i = 0; i < folders.size(); ++i)
        {
            const auto listing = read(folders[i], max_directory);
            bool whole = !listing.empty();
            each_record(listing, [&](const std::string_view record, const std::string_view name)
            {
                if (name.size() == 1 && static_cast<unsigned char>(name[0]) < 2) return true; // the folder itself and the one above
                const auto place = part_of(record);
                const entry found{(record[25] & 2) != 0, place.size, {place}};
                whole = !place.size || inside(found);
                if (whole && found.directory && place.size && seen.insert(place.offset).second) folders.push_back(found);
                return whole && folders.size() <= max_folders;
            });
            if (!whole || folders.size() > max_folders) return false;
        }
        return true;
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
            each_record(listing, [&](const std::string_view record, const std::string_view name)
            {
                if (!same_name(plain_name(name, long_names_), wanted)) return true;
                const bool directory = record[25] & 2;
                // The same name again is the file's next part. For a folder, or a file with a folder's name, the first one counts.
                if (!next.parts.empty() && (directory || next.directory)) return true;
                damaged = next.parts.size() == max_parts;
                if (damaged) return false;
                next.directory = directory;
                next.parts.push_back(part_of(record));
                next.size += next.parts.back().size;
                return true;
            });
            if (damaged || next.parts.empty()) return std::nullopt;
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
