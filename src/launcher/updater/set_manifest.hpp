#pragma once

#include "part_manifest.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// A game's runtime set (set.json, docs/game-channel.md): the engine, server and profile packages of
// one runtime version. Strict schema 1, like part manifests. No network or file I/O.
namespace set_manifest
{
    inline constexpr std::array runtime_parts{parts::id::emulator, parts::id::server, parts::id::profile};

    struct package
    {
        parts::id part;
        std::string version; // the set in which this ZIP last changed
        std::string name;    // release asset
        std::uint64_t size;
        std::string sha256;
    };

    struct manifest
    {
        std::string game;
        std::string version;
        release_channel::channel channel;
        std::string min_launcher;
        std::array<package, runtime_parts.size()> packages; // emulator, server, profile
        bool mod_overlay{};
        bool ratings_import{};
        bool pvp_online{}; // Show 23 and Show 24: pvp-online-v1
        bool pvp_dd_modes{}; // Show 24 only: pvp-dd-modes-v1
        bool mod_folder_files{}; // Show 24 only: mod-folder-files-v1 (engine and server)
        bool start_over{};
        bool face_import{}; // Show 24 only: face-import-v1 (server)
        bool offline_only{};
        bool card_import{}; // Shows 21 and 22 only: card-import-v1 (server), instead of offline-only-v1
        bool art_overlay_108{}; // Show 20 only: art-overlay-108-v1 (server)
    };

    std::optional<manifest> parse(std::string_view json, std::string& error);

    // Empty when `set` belongs to `game`, matches the release it came from and may be installed by
    // `running_launcher` on `selected`. When the only problem is an older launcher, `needs_launcher`
    // (if given) receives the set's min_launcher, so callers need not read the English text.
    std::string offer_error(const manifest& set, std::string_view game, std::string_view release_version,
                            bool prerelease, std::string_view running_launcher, release_channel::channel selected,
                            std::string* needs_launcher = nullptr);

    // The part manifest an assembled set gets, in the byte format tools/package-versioned.py writes.
    std::string part_manifest_json(const manifest& set, parts::id part, const std::vector<parts::file>& files,
                                   std::string_view kit_base = {});
}
