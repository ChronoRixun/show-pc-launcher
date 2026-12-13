#pragma once

#include "redact.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

// Support > Save logs for support: one small ZIP with this game's newest runs, redacted, and a README
// of the facts support needs. Nothing but trusted .log names of the game's own logs folder is read:
// subfolders, reparse points and other names never are. Show 26 also gives its game's run logs, one
// level below <root>/run/logs. The native tests build synthetic logs in temp folders and read the ZIP
// back.
namespace support
{
    struct bundle_facts
    {
        std::string launcher_version;
        std::string launcher_channel;
        std::string windows; // "Windows 11 (build 26200)", empty when unknown
        std::string gpu;     // "NVIDIA GeForce RTX 3060, 12288 MB, driver 31.0.15.3699", empty when unknown
        std::string game;
        std::string game_name;
        std::string runtime;         // selected runtime/set version, empty when none is installed
        std::string runtime_channel; // "stable" or "beta", empty when unknown
        std::string report;          // the Copy diagnostics text, included when present
    };

    struct bundle_options
    {
        std::filesystem::path logs_folder;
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
        std::uint64_t max_zip_bytes{9'000'000};
        // 0: now (UTC). Tests pin it so the file name is known.
        std::int64_t unix_seconds{0};
        // Show 26 only: the game's own run logs, <show26 root>/run/logs/<run-id>/<file>. The newest
        // `run_folders` plain run folders are read one level deep; a missing folder is not an error.
        // Empty for the other games.
        std::filesystem::path run_logs_root;
        std::size_t run_folders{2};
    };

    struct bundle_result
    {
        bool success{};
        std::string code;  // "not-set-up", "no-logs", "write-failed", "too-large", "no-folder", ...
        std::string error; // English detail for the log; the page shows a translated line for `code`
        std::filesystem::path path;
        std::string folder; // "logs", "downloads", "desktop", or "custom" for a given output folder
        std::vector<std::string> files;   // included log names (README.txt not listed)
        std::vector<std::string> trimmed; // names whose content kept only its last part
        std::uint64_t zip_bytes{};
    };

    struct readme_file
    {
        std::string name;
        std::uint64_t bundled{};
        std::uint64_t original{};
        bool trimmed{};
    };

    struct readme_run_logs
    {
        // True when the game has run logs of its own (Show 26), so the README names them even when none
        // were found.
        bool requested{};
        std::vector<std::string> ids;
    };

    // A README for the included files. Saved time is UTC "YYYY-MM-DDTHH:MM:SSZ".
    std::string make_readme(const bundle_facts& facts, const std::vector<readme_file>& files,
                            const std::string& saved_utc, const readme_run_logs& runs = {});

    // Collects, redacts, ZIPs and publishes the bundle. Returns the temporary name as its target on a
    // write error (`path` is then empty).
    bundle_result create_bundle(const bundle_options& options);

    // This PC's redactions (profile folder, user name, computer name). Empty-safe.
    std::vector<redaction> current_redactions();
}
