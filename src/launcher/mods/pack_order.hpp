#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// The content-pack order without writing anything: what the Mods page shows and what the match
// fingerprint covers. game_mods writes the reconciled order back; nothing here changes a file.

namespace pack_order
{
    // The launcher's own generated pack (Show 24 faces from the 1.21 update). Import never gives a
    // player's pack this name, and the order always keeps it first, so every player pack wins over it.
    inline constexpr std::string_view builtin_faces = "_builtin-faces-121";
    bool is_builtin(std::string_view name); // case-insensitive

    struct entry
    {
        std::string name; // folder name, UTF-8
        bool enabled{};
    };

    // load-order.txt: an optional UTF-8 BOM, then "+Name" or "-Name" lines; other lines are
    // ignored and a later line for the same name (any case) replaces an earlier one.
    std::vector<entry> parse(std::string text);

    // Pack folders in <mods>: plain folders (no reparse point anywhere on the path) with a
    // pack.json file, not starting with '.', sorted without regard to case.
    std::vector<std::string> folders(const std::filesystem::path& mods);

    // Drops entries whose folder is gone and appends unlisted folders as enabled. A built-in pack
    // moves to the front.
    std::vector<entry> reconcile(std::vector<entry> entries, const std::vector<std::string>& folders, bool& changed);

    // The order as it stands: load-order.txt reconciled with the folders.
    std::vector<entry> current(const std::filesystem::path& mods);
}
