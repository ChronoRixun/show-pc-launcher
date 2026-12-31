#pragma once

#include "redact.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Support > Save logs for support: one small ZIP with this game's newest runs, redacted, and a README
// of the facts support needs. Includes both launcher logs, allowed game logs and any selected
// settings. Show 26 also gives its game's run logs, one level below <root>/run/logs.
namespace support
{
    struct progress_copy
    {
        std::string name;
        std::uint64_t bytes{};
        std::uint64_t modified{}; // Windows file time, UTC
    };

    struct progress_facts
    {
        std::optional<bool> present;
        std::vector<progress_copy> copies;
        std::size_t other{}, omitted{};
    };

    // Enumerate metadata only. The directory and each matching entry must be plain.
    progress_facts inspect_progress(const std::filesystem::path& folder, std::wstring_view stem);

    struct drive_space
    {
        char letter{};
        std::optional<std::uint64_t> free_bytes;
    };

    struct bundle_system
    {
        std::string processor;
        std::optional<unsigned> logical_cores;
        std::optional<std::uint64_t> memory_total, memory_free;
        drive_space launcher_drive;
        std::optional<drive_space> game_drive;
        std::optional<bool> long_paths;
        std::optional<bool> automatic_render;
        std::optional<std::size_t> packs_enabled, packs_installed;
        progress_facts progress;
    };

    // A folder of the launcher or the selected game. The bundle shows its name ("[install folder]") in place
    // of its path, and the README describes the path.
    struct known_folder
    {
        const char* name; // "install folder"
        std::filesystem::path path;
    };

    // "D:, 41 characters, spaces: no, characters outside English: no, synced folder: OneDrive"
    std::string describe_folder(const std::filesystem::path& path);

    struct bundle_facts
    {
        std::string launcher_version;
        std::string launcher_channel;
        std::string windows; // "Windows 11 (build 26200)", empty when unknown
        std::string gpu;     // "NVIDIA GeForce RTX 3060, 12288 MB, driver 31.0.15.3699", empty when unknown
        std::string game;
        std::optional<std::filesystem::path> speed_switch_install;
        std::string game_name;
        std::string runtime;         // selected runtime/set version, empty when none is installed
        std::string runtime_channel; // "stable" or "beta", empty when unknown
        std::string report;          // the Copy diagnostics text, included when present
        bool set_up{true};
        std::string setup_checks;
        bundle_system system;
        std::vector<known_folder> folders;
        std::string render_size, shadows, spread_lighting;
        std::string resolution;
    };

    // One allowlisted settings file: a generated text, or a small existing file read whole. The bundle
    // redacts it, skips a missing or larger-than-64-KiB file, and keeps it out of the size pass.
    struct extra_file
    {
        std::string name;            // ZIP entry name, "settings/<file>"
        std::filesystem::path path;  // read when not empty
        std::string text;            // generated content when `path` is empty
    };

    // What the README says the player chose to include.
    struct bundle_selection
    {
        std::size_t runs = 0;            // at most this many
        std::size_t minimum_runs = 0;    // whatever their age
        std::size_t since_hours = 0;     // 0: no age limit
        bool settings = false;           // at least one settings file is in the bundle
        bool settings_requested = false; // the player chose settings files
        std::string_view graphics_status; // Show 26 only
    };

    struct readme_file
    {
        std::string name;
        std::uint64_t bundled{};
        std::uint64_t original{};
        std::uint64_t omitted{}; // 0: the whole file is in the ZIP
    };

    struct bundle_options
    {
        std::filesystem::path logs_folder;
        std::filesystem::path attempted_logs_folder;
        std::filesystem::path launcher_data;
        // Empty: the caller resolves the player's Downloads folder, then the Desktop. A test instance
        // passes its own folder.
        std::filesystem::path output_folder;
        std::string output_kind; // "downloads", "desktop", or empty for "custom"
        bundle_facts facts;
        // Lower-case name prefixes of this game's logs (without the '-'), longest first. Empty accepts
        // every .log name in the folder, one run per file (the Show 26 log folder).
        std::vector<std::string> prefixes;
        // Files sharing a "YYYYMMDD-HHMMSS-<pid>-<seq>" suffix are one run. Import and setup logs are runs
        // of their own.
        bool group_by_suffix{true};
        std::vector<redaction> redactions;
        // Replaces every value of exactly 32 hexadecimal digits, the shape of a disc key. For the programs of
        // other authors, whose logs this project doesn't control.
        bool mask_key_values{};
        std::uint64_t max_zip_bytes{9'000'000};
        // 0: now (UTC). Tests pin it so the file name is known.
        std::int64_t unix_seconds{0};
        // Show 26 only: the game's own run logs, <show26 root>/run/logs/<run-id>/<file>. The newest
        // plain run folders with logs are read one level deep; a missing folder is not an error.
        // Empty for the other games.
        std::filesystem::path run_logs_root;
        // The selected Show 26 run, including a legacy run outside the managed install.
        std::filesystem::path show26_run;
        bool show26_playing{};
        std::string show26_player_name;
        // Runs to keep, newest first: everything from the last `since_hours` (0: no age limit), but at least
        // `minimum_runs` and at most `runs`. Applies to the logs folder's runs and, separately, to the
        // Show 26 run folders.
        std::size_t runs = 10;
        std::size_t minimum_runs = 3;
        std::size_t since_hours = 24;
        // The allowlist in support/settings_files.hpp: generated text or small files to include beside
        // the logs. Never game files, saves, keys or keys' certificates.
        std::vector<extra_file> settings;
        // True when the player asked for settings files, even if none of the allowlisted ones exist.
        bool settings_requested = false;
        // True: list what would be saved, write nothing, and need no output folder.
        bool plan = false;
    };

    struct bundle_result
    {
        bool success{};
        std::string code;  // "write-failed", "too-large", "no-folder", ...
        std::string error; // English detail for the log; the page shows a translated line for `code`
        std::filesystem::path path;
        std::string folder; // "logs", "downloads", "desktop", or "custom" for a given output folder
        std::vector<std::string> files;   // included log names (README.txt not listed)
        std::vector<std::string> trimmed; // names whose content kept only its last part
        std::uint64_t zip_bytes{};
        // With options.plan: the entries a save would write (README.txt excluded) and their sizes after
        // trimming.
        std::vector<readme_file> planned;
        std::uint64_t total_bytes{};
        bool plan{};
    };

    struct readme_run_logs
    {
        // True when the game has run logs of its own (Show 26), so the README names them even when none
        // were found.
        bool requested{};
        std::vector<std::string> ids;
    };

    // A README for the included files. Saved time is UTC "YYYY-MM-DDTHH:MM:SSZ". `selection` names what
    // the player chose to include (and what was left out); the default keeps the old wording minimal.
    std::string make_readme(const bundle_facts& facts, const std::vector<readme_file>& files,
                            const std::string& saved_utc, const readme_run_logs& runs = {},
                            const bundle_selection& selection = {});

    // Collects, redacts, ZIPs and publishes the bundle. Returns the temporary name as its target on a
    // write error (`path` is then empty).
    bundle_result create_bundle(const bundle_options& options);

    // This PC's redactions (profile folder, user name, computer name). Empty-safe.
    std::vector<redaction> current_redactions();
}
