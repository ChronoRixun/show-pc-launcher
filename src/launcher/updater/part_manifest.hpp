#pragma once

#include "release_channel.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace parts
{
    enum class id { launcher, emulator, server, profile };
    inline constexpr std::array all{id::launcher, id::emulator, id::server, id::profile};

    constexpr std::size_t index(id part) { return static_cast<std::size_t>(part); }
    const char* name(id part);
    const char* display_name(id part);
    bool is_version(std::string_view version);

    struct file
    {
        std::string path;
        std::uint64_t size;
        std::string sha256;
    };

    struct manifest
    {
        id part;
        std::string version;
        release_channel::channel channel;
        std::string min_launcher;
        std::vector<file> files;
        std::array<std::string, all.size()> compatibility;
        bool mod_overlay{};
        bool ratings_import{};
        // The server part of a Show 23 or Show 24 set with the pvp-online-v1 capability (pvp_online_v1).
        bool pvp_online{};
        bool pvp_dd_modes{}; // pvp_dd_modes_v1 on the server part of a Show 24 set
        // mod_folder_files_v1 on the emulator and server parts of a Show 24 set: both read a pack folder
        // as one mods manifest entry.
        bool mod_folder_files{};
        bool start_over{};
        bool face_import{}; // face_import_v1 on the server part of a Show 24 set
        // art_overlay_108_v1 on the server part of a Show 20 set: its engine and server can show the art of
        // the player's own 1.08 update while 1.00 runs.
        bool art_overlay_108{};
        bool offline_only{};
        // card_import_v1 on the server part of a Show 21 or 22 set: a server that runs beside the game (olserver.py).
        bool card_import{};
        bool international_classic{};
    };

    using install_set = std::array<std::optional<manifest>, all.size()>;

    // Strict schema 1. Returns an error on failure. No network or file I/O.
    std::optional<manifest> parse(std::string_view json, std::string& error);

    // An absent part only satisfies "*" and the caller decides whether all parts are required.
    std::string compatibility_error(const install_set& proposed, std::string_view launcher_version);

    // Also enforces the installer minimum, selected channel and downgrade approval.
    std::string install_error(const install_set& installed, const manifest& candidate,
                              std::string_view running_launcher, release_channel::channel selected,
                              bool downgrade_confirmed);
}
