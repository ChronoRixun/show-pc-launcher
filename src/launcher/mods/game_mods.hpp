#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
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
        std::uint32_t folders{}; // "files" entries that name a whole pack folder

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
        // Every entry the game has no file for, up to the overlay's 4,096-entry limit; the count stays
        // exact. The Mods page lists all of them.
        std::vector<std::string> missing_destinations;
        bool roster_warning{};
        bool builtin{}; // the launcher's generated pack (pack_order::builtin_faces)
        std::uint32_t edition_replacements{};
        std::uint32_t edition_menus{};
    };

    struct skipped_pack
    {
        std::string name;
        std::string reason;
        bool no_op{};
        std::string code; // reason code for the Play page
        std::string other; // facesConflict: the enabled pack that also replaces a roster file
        error_detail detail; // code and named values for the page
    };

    // How Play treats the built-in pack. It goes into the overlay only when the runtime reads folder
    // entries, check() passes (an empty result) and no other enabled pack replaces a roster file.
    // Otherwise the whole pack is skipped. Without a policy it is skipped as facesNeedsUpdate.
    struct builtin_policy
    {
        bool folder_files{};
        std::function<std::string(const std::filesystem::path& pack)> check; // a refusal reason, or empty
    };

    struct overlay
    {
        std::string manifest;
        std::vector<std::string> packs;
        std::vector<skipped_pack> skipped;
        std::size_t edition_menus{};
        bool edition_limit{};
    };

    struct edition_files
    {
        std::vector<std::string> built;
        std::vector<std::string> menus;
    };

    std::filesystem::path mods_folder(const std::filesystem::path& game_dir);

    // The game's mods in load order. Folders the load order doesn't list yet (e.g. copied in by
    // hand) are appended as enabled; entries whose folder is gone are dropped. `game` is the tile's
    // key: a pack's "game" field must match it. Show 26 and International Classic require the field.
    std::vector<mod_info> list(const std::filesystem::path& game_dir, const std::filesystem::path& base = {},
                               std::string_view game = {}, bool folder_files = false, const edition_files* edition = nullptr);

    bool set_enabled(const std::filesystem::path& game_dir, const std::string& name, bool enabled, std::string& error,
                     const std::filesystem::path& base = {}, bool folder_files = false, std::string_view game = {});

    // `names` is the complete new order, lowest priority first.
    bool set_order(const std::filesystem::path& game_dir, const std::vector<std::string>& names, std::string& error);

    // The largest file and the largest pack. A single file of Show 26 has 4.8 GiB, so packs may be larger
    // than archive::zip_limits, which the launcher's other archives keep.
    inline constexpr std::uint64_t pack_file_bytes = 8ull * 1024 * 1024 * 1024;
    inline constexpr std::uint64_t pack_total_bytes = 16ull * 1024 * 1024 * 1024;

    struct import_extras
    {
        // Bytes unpacked or copied so far, and of the whole pack.
        std::function<void(std::uint64_t done, std::uint64_t total)> progress{};
        // What must stay free on the drive. Only the tests use another number.
        std::uint64_t reserve_bytes = 1024ull * 1024 * 1024;
    };

    // Imports one pack from a folder or ZIP with pack.json at the root or inside one wrapper. A ZIP
    // with WinZip AES entries needs the password; detail.code is "passwordRequired" without one
    // and "wrongPassword" for a wrong one. A pack with folder entries is refused with
    // "folderNeedsUpdate" unless the runtime reads them (folder_files). A pack whose "game" names
    // another game is refused with "gameMismatch". Show 26 and International Classic refuse a
    // missing game key with "gameRequired". Too little space is "diskSpace" with the "bytes" it needs, before
    // anything is written.
    std::optional<std::string> import(const std::filesystem::path& game_dir, const std::filesystem::path& source, bool is_zip, std::string& error,
                                      const std::filesystem::path& base = {}, const archive::secret* password = nullptr,
                                      error_detail* detail = nullptr, bool folder_files = false, std::string_view game = {},
                                      const import_extras& extras = {});

    // Removes the hidden folders of imports that never ended, for example because the launcher was closed.
    // The caller makes sure that no import runs for this game.
    void remove_unfinished_imports(const std::filesystem::path& game_dir);

    // As import, for a pack the launcher makes itself: `make` fills a new folder inside the staging folder
    // (its name becomes the pack's folder name), then the pack passes the same checks.
    std::optional<std::string> import_made(const std::filesystem::path& game_dir, std::string_view name,
                                           const std::function<bool(const std::filesystem::path& pack, error_detail& detail)>& make,
                                           std::string& error, const std::filesystem::path& base, error_detail& detail,
                                           std::string_view game);

    // A folder name for an imported pack: characters Windows refuses removed, no leading dots or
    // spaces, no trailing dots or spaces, at most 100 bytes without splitting a UTF-8 character.
    std::string sanitize_name(std::string name);

    // A required, verified file list under <root>/files. Never consult player load order.
    std::optional<std::string> build_overlay(const std::filesystem::path& root, const std::vector<std::string>& files,
                                             std::string_view source_prefix = "files/");

    // Selected packs and records are in the same order. A pack is accepted as a whole. `game` is the
    // tile's key: a pack that names another game is skipped whole with the same reason the Mods page
    // shows. With an edition, use its verified files first and resolve sources from data/.
    // Play probes the pack files for read access. Match data uses the same overlay rules without the probe.
    std::optional<overlay> build_overlay(const std::filesystem::path& game_dir, const std::filesystem::path& base,
                                         std::string& error, const builtin_policy* policy = nullptr,
                                         std::string_view game = {}, const edition_files* edition = nullptr,
                                         std::string_view edition_version = {}, bool probe_sources = true);

    // A new, empty folder inside the mods folder (on the same volume) for generating the built-in
    // pack. The mods folder ignores it; the caller removes it when it does not publish it.
    std::optional<std::filesystem::path> make_builtin_staging(const std::filesystem::path& game_dir, std::string& error);

    // Replaces the built-in pack with a generated one in `staging`, keeping its load-order state (a
    // first one is enabled). A folder already using the reserved name that generated() rejects (a
    // pack an older launcher imported) is kept under another name.
    bool publish_builtin(const std::filesystem::path& game_dir, const std::filesystem::path& staging,
                         const std::function<bool(const std::filesystem::path&)>& generated, std::string& error);

    // Deletes the built-in pack (the generic uninstall refuses it).
    bool remove_builtin(const std::filesystem::path& game_dir, std::string& error);

    // Deletes the mod's folder and its load-order entry.
    bool uninstall(const std::filesystem::path& game_dir, const std::string& name, std::string& error);
}
