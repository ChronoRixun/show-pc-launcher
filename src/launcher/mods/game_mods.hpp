#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace archive
{
    class secret;
}

// Content packs live under <install>/data/mods. Each pack has a pack.json file and
// load-order.txt uses + or - before a pack's folder name to record its enabled state.

namespace game_mods
{
    // A machine-readable form of an error message: the page translates mods.errors.<code> and
    // fills in the named values.
    struct error_detail
    {
        std::string code;
        std::vector<std::pair<std::string, std::string>> values;
    };

    struct mod_info
    {
        std::string name; // folder name, UTF-8
        bool enabled{};
        std::uint64_t files{};
        std::uint64_t size{};

        // Optional display fields in pack.json: {"name", "version", "author", "description"}.
        std::string title;
        std::string version;
        std::string author;
        std::string description;
        std::string error;
        error_detail detail;
        std::uint32_t auto_mapped{};
        bool no_op{};
        std::uint32_t missing_destination_count{};
        std::vector<std::string> missing_destinations;
        bool roster_warning{};
    };

    struct skipped_pack
    {
        std::string name;
        std::string reason;
        bool no_op{};
    };

    struct overlay
    {
        std::string manifest;
        std::vector<std::string> packs;
        std::vector<skipped_pack> skipped;
    };

    std::filesystem::path mods_folder(const std::filesystem::path& game_dir);

    // The game's mods in load order. Folders the load order doesn't list yet (e.g. copied in by
    // hand) are appended as enabled; entries whose folder is gone are dropped.
    std::vector<mod_info> list(const std::filesystem::path& game_dir, const std::filesystem::path& base = {},
                               std::string_view game = {});

    bool set_enabled(const std::filesystem::path& game_dir, const std::string& name, bool enabled, std::string& error,
                     const std::filesystem::path& base = {});

    // `names` is the complete new order, lowest priority first.
    bool set_order(const std::filesystem::path& game_dir, const std::vector<std::string>& names, std::string& error);

    // Imports one pack from a folder or ZIP with pack.json at the root or inside one wrapper. A ZIP
    // with WinZip AES entries needs the password; detail.code is "passwordRequired" without one
    // and "wrongPassword" for a wrong one.
    std::optional<std::string> import(const std::filesystem::path& game_dir, const std::filesystem::path& source, bool is_zip, std::string& error,
                                      const std::filesystem::path& base = {}, const archive::secret* password = nullptr,
                                      error_detail* detail = nullptr);

    // A folder name for an imported pack: characters Windows refuses removed, no leading dots or
    // spaces, no trailing dots or spaces, at most 100 bytes without splitting a UTF-8 character.
    std::string sanitize_name(std::string name);

    // Selected packs and records are in the same order. A pack is accepted as a whole.
    std::optional<overlay> build_overlay(const std::filesystem::path& game_dir, const std::filesystem::path& base,
                                         std::string& error);

    // Deletes the mod's folder and its load-order entry.
    bool uninstall(const std::filesystem::path& game_dir, const std::string& name, std::string& error);
}
