#pragma once

#include "show23/setup_verification.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// "Import faces from your 1.21 update" (Show 24, face-import-v1). The server's
// `olserver.py import-faces` writes a pack into a staging folder of the mods folder: pack.json maps
// PS4/CHARACTERS/HEADS to the pack folder `heads` in one entry (mod-folder-files-v1) and the three
// roster files to `rosters/<name>`; report.json records the inputs, the counts and two listing
// digests. The launcher publishes it as the built-in pack (pack_order::builtin_faces) and checks it
// before every Play: a pack that fails is skipped whole, never in part.
namespace show24::faces
{
    namespace fs = std::filesystem;

    inline constexpr std::array<std::string_view, 3> roster_files{
        "rosters/PLAYERS.BIN", "rosters/ROSTER.DAT", "rosters/ROSTER_LIVE.DAT"};

    struct inputs
    {
        std::string base_eboot_sha256;
        std::string update_eboot_sha256;
        std::string server_version;
        std::string roster_source;
        bool operator==(const inputs&) const = default;
    };

    struct new_head
    {
        std::string stem;
        std::vector<std::string> files; // pack-relative, '/' separators
    };

    struct report
    {
        unsigned version{};
        faces::inputs inputs;
        std::uint32_t updated{}, new_matched{}, new_skipped{};
        std::uint64_t files{}, bytes{};
        std::vector<new_head> new_heads;
        std::string rosters_sha256;
        std::string pack_sha256;
    };

    // Strict: known shapes, lower-case 64-digit digests, safe relative paths, bounded sizes.
    std::optional<report> parse_report(std::string_view json, std::string& error);
    std::optional<report> read_report(const fs::path& pack, std::string& error);

    // The listing digest both report digests use: for each file one UTF-8 line
    // "<pack-relative path>\t<lower-case hex SHA-256>\n", sorted by the path's bytes, concatenated,
    // then hashed. Nothing for a missing, linked or unreadable file.
    std::optional<std::string> listing_sha256(const fs::path& pack, std::vector<std::string> relative,
                                              const std::function<bool()>& cancel = {});
    // Every file of the pack except report.json, pack-relative.
    std::optional<std::vector<std::string>> pack_files(const fs::path& pack);

    // pack.json is exactly the folder entry and the three roster entries.
    bool expected_pack_json(std::string_view json);

    // A folder the generator made: report.json parses and pack.json has the expected shape.
    bool generated(const fs::path& pack);

    // Before Play: every head file of each new player is present and the rosters match their digest.
    // Empty when the pack may be used, otherwise a short reason for the player.
    std::string quick_check(const fs::path& pack);
    // After an import: the quick check and the digest over every file.
    std::string full_check(const fs::path& pack, const std::function<bool()>& cancel = {});

    // The roster source Play gives the server ("base" or "update"); nothing would mean unknown, and an
    // unknown source is not compared.
    std::optional<std::string> roster_source(const fs::path& install);

    // The pack was made from other inputs than the game record, the installed server part and the
    // roster source give now (or the record has no 1.21 update). Play skips a stale pack.
    bool stale(const report& found, const show23::game_record& record, std::string_view server_version,
               const std::optional<std::string>& source);

    // The Play check for game_mods::builtin_policy: empty when the pack may be used.
    std::string play_check(const fs::path& pack, const show23::game_record& record, std::string_view server_version,
                           const std::optional<std::string>& source);

    struct progress
    {
        std::uint64_t copied{}, total{};
        bool done{};
    };
    // "faces: copied N/M" and "faces: done"; other lines leave the progress as it is.
    bool parse_progress_line(std::string_view line, progress& state);

    struct run_result
    {
        // complete, canceled, refused, failed, runtime, logUnavailable, stopFailed, occupied, serverRunning
        std::string status;
        std::string reason; // refused: report.json's reason; complete/failed: the check's reason, if any
        fs::path log;
        // The page translates this code with these named values; reason stays the English fallback.
        std::string code;
        std::vector<std::pair<std::string, std::string>> values;
    };

    // The server's English refusal reason as a code the page translates: rosterNotOriginal with
    // {file} when it names an unreadable roster file, else serverRefused with {reason}.
    struct refusal
    {
        std::string code;
        std::string reason; // the English text as shown before translation
        std::vector<std::pair<std::string, std::string>> values;
    };
    refusal classify_refusal(std::string_view reason);

    // Runs the generator into a fresh staging folder and publishes the result as the built-in pack.
    // server_version is the installed server part's version: the report records it for the stale check.
    run_result run(const fs::path& install, const fs::path& server_folder, std::string_view server_version,
                   const show23::game_record& record, const std::function<bool()>& cancel,
                   const std::function<void(const progress&)>& report);
}
