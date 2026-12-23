#pragma once

#include "log_bundle.hpp"

#include <filesystem>
#include <string>
#include <vector>

// The settings allowlist for Support > Save logs for support. Only these small text files are ever
// offered; the bundle reads each one whole (at most 64 KiB, missing or linked files skipped) and
// redacts it. Never saves, game files, keys or certificates:
// - Show 20/23/24: the engine profile ini files the launcher hands the engine (bbport.ini, input.ini
//   under <install>/data/profiles/default/engine).
// - Show 26: a generated settings.txt with the launcher's graphics settings, and the game's
//   selection.json.
// - Every game with a Mods page: a generated mods.txt with the pack names and their on/off state.
namespace support
{
    struct settings_source
    {
        bool show26 = false;
        std::filesystem::path install;     // the game's install, or Show 26's data root
        std::filesystem::path show26_root; // Show 26 only
        bool mods = false;                  // the game has a Mods page
        std::string render_size;            // Show 26 saved value, empty when not set
        std::string shadows;                // Show 26 saved value, empty when not set
        bool spread_lighting = false;       // Show 26 saved value, off by default
    };

    std::vector<extra_file> settings_files(const settings_source& source);
}
