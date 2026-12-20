#pragma once

#include "input_checks.hpp"

#include <array>
#include <string_view>

namespace show23
{
    inline const auto& directory_names = games::show23.directory_names;
    inline const auto& module_names = games::show23.module_names;

    // The param.sfo fields that the game descriptor does not already name.
    struct metadata_reference
    {
        std::string_view title;
        std::uint32_t attribute;
    };

    // Unpacked base with a fixed set of inputs and minimum totals outside sce_sys. Code is matched by its
    // checksum; param.sfo by the fields the runtime reads, because extraction tools rewrite the file.
    struct base_requirements
    {
        metadata_reference metadata;
        executable_reference ffmpeg;
        std::uint64_t files, bytes;
    };

    struct folder_reference
    {
        std::array<std::uint64_t, 4> directories;
        std::array<executable_reference, 5> modules;
        // False for a folder that carries no sce_module (a Show 24 update): its modules are not checked.
        bool has_modules = true;
        base_requirements required{};
        // The number of files in each directory, for an edition that accepts a modded folder: one that is
        // smaller than the reference and still has this many files is not an incomplete copy. 0: size only.
        std::array<std::uint64_t, 4> files{};
    };

    struct game_folder
    {
        fs::path path;
        std::string version;
        std::uint64_t executable_size{};
        std::string executable_sha256;
        std::array<std::uint64_t, 4> directories{};
    };

    struct game_record
    {
        game_folder base;
        std::optional<game_folder> update;
        std::string created_utc;
        bool installed{};
    };

    const folder_reference& reference_folder(bool update);
    bool findings_pass(const std::vector<finding>& findings);
    game_folder verify_folder(const fs::path& root, bool update, const executable_reference& executable,
                              const folder_reference& reference, std::vector<finding>& findings,
                              const games::game_descriptor& game = games::show23,
                              const std::function<bool()>& cancel = {});
    std::vector<finding> verify_recorded_game(const game_record& record, const std::function<bool()>& cancel = {});
    std::vector<finding> verify_recorded_game(const game_record& record, const games::game_descriptor& game,
                                              const std::function<bool()>& cancel = {});
}
