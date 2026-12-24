#pragma once

#include "game_mods.hpp"

// The Korean PS5 community translation of MLB The Show 26, version 066. Players bring the community's
// own ZIP; it has no pack.json. The installed Show 26 package's tools/korean26.py makes a mod pack from
// it and the player's own game folder. The ZIP's scripts are never run and the game folder is only read.
namespace korean_pack
{
    namespace fs = std::filesystem;

    // The one release the tool accepts, by the SHA-256 of its manifest.json.
    inline constexpr std::string_view manifest_sha256 = "8dd647c7366427a5326bcbf76dea0b64f8a46509db6ab3eab4b3ea1ae763b12b";
    inline constexpr std::string_view folder_name = "korean-translation-066";

    // other_version: the same community's format with another manifest.
    enum class archive_kind { unrelated, supported, other_version };
    archive_kind identify(const fs::path& zip, std::string_view manifest = manifest_sha256);

    // "Building the Korean translation: 40%"; other lines give nothing.
    std::optional<unsigned> parse_progress(std::string_view line);
    // Why the tool stopped, as a code the page translates, with the named file or size when it has one.
    // `reason` is the word of its "[korean26] reason=WORD" line; packages up to 0.1.18-beta.4 print only the sentence.
    game_mods::error_detail classify(std::string_view message, std::string_view reason = {});

    struct tool
    {
        fs::path python, script;
    };
    // The tool of a package folder, only when its SHA256SUMS.txt lists the script and Python and both match.
    std::optional<tool> find_tool(const fs::path& package_root, const fs::path& python);

    // The folder name of a pack this tool made, also one a player made by hand and moved into the mods folder.
    std::optional<std::string> installed(const fs::path& game_dir);

    // Makes the pack in `output`, a folder that must not exist yet. False with a code on failure.
    bool build(const tool& tool, const fs::path& zip, const fs::path& game, const fs::path& output, const fs::path& logs,
               const std::function<void(unsigned)>& progress, game_mods::error_detail& detail);
}
