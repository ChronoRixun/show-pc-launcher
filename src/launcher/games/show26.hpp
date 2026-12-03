#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <initializer_list>
#include <utility>
#include <vector>

namespace show26
{
    namespace fs = std::filesystem;

    inline constexpr auto key = "show26";
    inline constexpr auto title = "MLB The Show 26";
    inline constexpr auto title_id = "PPSA30630";
    inline constexpr auto game_version = "01.018.000";
    inline constexpr auto max_inventory_bytes = 2 * 1024 * 1024;

    struct package
    {
        fs::path root, python, prepare, play, sums;
        std::string version, fingerprint, checksums, error;
        bool carry_over{};
        bool multipart{};
    };

    package read_package(const fs::path& root);
    std::string verify_package(const package& runtime,
        std::initializer_list<fs::path> additional_files = {});
    // A missing optional field yields an empty list. An unreadable or malformed receipt yields nullopt.
    std::optional<std::vector<std::string>> read_metadata_acceptances(const fs::path& run);
    std::pair<std::wstring, std::wstring> player_name_environment(const std::string& name);
}
