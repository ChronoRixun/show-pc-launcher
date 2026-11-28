#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// The content-pack order without writing anything: what the Mods page shows and what the match
// fingerprint covers. game_mods writes the reconciled order back; nothing here changes a file.

namespace pack_order
{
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

    // Drops entries whose folder is gone and appends unlisted folders as enabled.
    std::vector<entry> reconcile(std::vector<entry> entries, const std::vector<std::string>& folders, bool& changed);

    // The order as it stands: load-order.txt reconciled with the folders.
    std::vector<entry> current(const std::filesystem::path& mods);
}
