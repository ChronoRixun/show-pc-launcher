#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace games { struct game_descriptor; }

namespace roster_saves
{
    struct metadata
    {
        std::string title;
        std::int64_t mtime{};
    };

    struct row
    {
        std::string name, title;
        std::int64_t mtime{};
        std::uint64_t size{};
        bool incomplete{};
    };

    struct listing
    {
        std::vector<row> saves;
        std::string error;
    };

    struct skipped_save
    {
        std::string name, reason;
    };

    struct import_result
    {
        std::string error;
        std::vector<std::string> clashes;
        std::vector<skipped_save> skipped;
        unsigned installed{}, renamed{}, normalized{};
    };

    std::filesystem::path folder(const std::filesystem::path& install, const games::game_descriptor& game);
    metadata parse_param(std::string_view bytes);
    listing list(const std::filesystem::path& root);
    std::filesystem::path payload_folder(const std::filesystem::path& root, std::string_view name);

    // With unapproved clashes, reports all colliding slots without changing the saves.
    import_result install(const std::filesystem::path& root, const std::filesystem::path& source, bool is_zip,
                          std::span<const std::string> approved_clashes = {});
    std::string export_zip(const std::filesystem::path& root, std::string_view name, const std::filesystem::path& destination);
    std::string remove(const std::filesystem::path& root, std::string_view name, bool playing);
}
