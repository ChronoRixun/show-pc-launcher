#pragma once

#include "show23/game_record.hpp"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Import from the show23-pc launcher (docs/design.md, Import from show23-pc). Its ordinary settings (a list by name)
// are copied into this launcher's data; the Show 23 install it used is adopted in place, by path. Nothing that
// chooses or approves a program to run (the unpacker, its consent, the unpacker folder) is brought over.
// Nothing in the old launcher's folder or in the install is written, and nothing is repaired.
namespace migration
{
    namespace fs = std::filesystem;

    std::string root_stamp(fs::path root);
    fs::path moved_from(const std::string& saved, const std::string& current);
    bool outside_launcher(const fs::path& launcher, const fs::path& install);
    std::string moved_install(const fs::path& old, const fs::path& current, const fs::path& install);
    // Checking an offer is read-only. Only the player's choice can apply a replacement record.
    struct install_choice
    {
        enum class result { ok, invalid, busy };
        fs::path record;
        std::optional<show23::game_record> package;
        std::string original;
        result apply(const games::game_descriptor& game, const std::function<bool()>& cancel = {}) const;
    };
    std::optional<install_choice> complete_install(const fs::path& install, const games::game_descriptor& game,
                                                   std::string_view version, const fs::path& previous = {});

    // Names in the show23-pc launcher's tree (frozen there).
    inline constexpr auto old_root_name = "show23-pc";
    inline constexpr auto old_record_prefix = "show23-pc";
    inline constexpr const char* old_mutexes[] = {"show23-pc-app", "show23-pc"};
    inline constexpr auto old_channel_key = "launcher-update-channel";

    // In this launcher's user folder: migrate-from.txt names the old data root (written by the bridge
    // release); migrated.txt says an import finished (the bridge waits for it).
    inline constexpr auto request_file = "migrate-from.txt";
    inline constexpr auto done_file = "migrated.txt";

    // The show23-pc launcher or its bootstrap is running: one of the named mutexes exists. In a test
    // instance the names carry the instance's suffix, as the old launcher's own test instances use.
    // `names` replaces the two names (tests).
    bool old_launcher_running(const std::vector<std::string>& names = {});

    // The old data root inside a folder the player picked: the folder itself when it has
    // user\properties.json, or its show23-pc subfolder (the folder that holds show23-pc.exe).
    std::optional<fs::path> data_root(const fs::path& picked);

    // The path in <root>\user\migrate-from.txt (first line, UTF-8), when the file is there.
    std::optional<fs::path> read_request(const fs::path& root);
    bool imported(const fs::path& root);

    // The runtime release from which the engine is the native one (bb-probe.exe). Older installs have
    // the 0.1 emulator layout (shadPS4.exe); show23-pc 0.2 or later updates them, this launcher does not.
    inline constexpr auto first_native_runtime = "0.2.0";

    struct source_choice
    {
        fs::path root;
        std::string origin; // "request", "portable" (next to this launcher's folder) or "local"
        fs::path install;   // the show23-install it names, when it names one
        // What an import of it would refuse now, from the old tree and the install alone (see
        // check_source); empty when it can be imported.
        std::string problem, detail;
    };
    // Every show23-pc data folder there is, in this order: <root>\user\migrate-from.txt (listed even
    // when nothing is there), the old portable folder beside this launcher's (<parent of
    // portable_root>\<portable_name>: show23-pc, or its test-instance name), <local_base>\show23-pc.
    // Without local_base, %LOCALAPPDATA% is not looked at. Each one is checked (check_source).
    std::vector<source_choice> source_candidates(const fs::path& root, const fs::path& portable_root,
                                                 const std::string& portable_name, const std::optional<fs::path>& local_base,
                                                 std::string_view launcher_version);
    // The first candidate that can be imported; when none can, the one that came closest (the first of
    // those): its problem is what the player is shown.
    std::optional<source_choice> pick_source(const std::vector<source_choice>& candidates);
    std::optional<source_choice> find_source(const fs::path& root, const fs::path& portable_root,
                                             const std::string& portable_name, const std::optional<fs::path>& local_base,
                                             std::string_view launcher_version);

    // Where the import writes. Without `load` (a dry run's report) every key counts as one to copy.
    struct target
    {
        fs::path root; // this launcher's data root: user\migrated.txt
        std::function<std::optional<std::string>(const std::string&)> load;
        std::function<bool(const std::string&, const std::string&)> store;
        std::function<std::string()> channel;                   // "stable" or "beta"
        std::function<bool(const std::string&)> set_channel;
    };

    struct options
    {
        std::string launcher_version;
        bool dry_run{};
        // This launcher already uses another Show 23 install that is set up: replace it.
        bool replace_install{};
        std::vector<std::string> guard; // the old launcher's mutex names; empty: old_mutexes
        std::string time;               // UTC time for migrated.txt; empty: now
    };

    struct item
    {
        std::string name;
        std::string action; // "copy" (dry run), "copied", "same", "kept" (differs, left as it is), "skipped"
    };

    struct report
    {
        // Empty when the import finished. Otherwise: oldLauncher, source, sameRoot, properties,
        // noInstall, installNotReady, runtime, oldRuntime (detail: the engine's version), runtimeInUse,
        // runtimeVerify, otherInstall, write.
        std::string problem;
        std::string detail;
        fs::path source, install;
        std::string runtime; // the install's active runtime version
        std::vector<item> keys;
        item channel;        // name: the channel; action as for keys, or "none" when the old tree has none
        bool dry_run{}, changed{}, recorded{};
        std::string time;
        explicit operator bool() const { return problem.empty(); }
    };

    report run(const fs::path& source, const target& into, const options& how);
    // What run would refuse because of the old tree or its install alone, without hashing: source,
    // properties, noInstall, installNotReady, runtime, oldRuntime, runtimeVerify (layout, compatibility,
    // server floor, and every listed file there at its size). Whether show23-pc runs, the runtime is in
    // use, this launcher's own install, and the files' SHA-256 are left to run.
    report check_source(const fs::path& source, std::string_view launcher_version);
    std::string to_json(const report& value);

    // The bytes of migrated.txt for a finished import.
    std::string encode_done(const report& value);
}
