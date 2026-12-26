#pragma once

#include "show23/input_paths.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Looks into a plain disc image (.iso) of a PS3 game, by the rules of the authors' own reader: the volume
// descriptors from sector 16 on, the long names (Joliet) when there are any, and files in several parts.
// Read only. Nothing is unpacked, and only the folders that are asked for are looked at. Every number in the
// image is untrusted. An encrypted image isn't opened, and nothing else is looked for that could open it.
namespace outside
{
    class disc_image
    {
    public:
        struct part
        {
            std::uint64_t offset{}, size{}; // bytes
        };
        struct entry
        {
            bool directory{};
            std::uint64_t size{};
            std::vector<part> parts;
        };

        // nullopt: encrypted, another format or damaged. `file` has to stay open as long as the image is used.
        static std::optional<disc_image> open(const show23::input_paths::location& file);
        // Whether an image that couldn't be opened is certainly an encrypted one. The list of open areas at its
        // start isn't enough, because a decrypted image can still have it. So files whose first bytes are known
        // are looked at outside those areas: all of them have to be unreadable, and to look like random data.
        // False whenever that can't be told for certain.
        static bool surely_encrypted(const show23::input_paths::location& file);

        // "PS3_GAME/PARAM.SFO", without regard to upper and lower case. An entry that isn't completely inside
        // the image counts as damage: `damaged` is set, and there is no result.
        std::optional<entry> find(std::string_view path, bool& damaged) const;
        // The whole file, or "" when it is larger than `limit` or can't be read.
        std::string read(const entry& file, std::size_t limit) const;
        // Whether every file below `folder` lies completely inside the image. One that was cut off often still
        // has the files the check asks for.
        bool complete(const entry& folder) const;

    private:
        disc_image(HANDLE file, std::uint64_t length) : file_(file), length_(length) {}
        static std::optional<disc_image> read_volume(const show23::input_paths::location& file);
        bool inside(const entry& value) const;

        HANDLE file_;
        std::uint64_t length_;
        bool long_names_{};
        entry root_;
    };
}
