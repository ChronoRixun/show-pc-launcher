#pragma once

#include "list.hpp"
#include "show23/input_paths.hpp"

#include <chrono>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The installed copies of an outside game's program (docs/outside-games.md#installed-files). One ZIP
// becomes one version folder; there is no set.json, server or profile part.
//
//   <root>/versions/<version>/program/...   the ZIP's files
//   <root>/versions/<version>/package.json  what was installed: the ZIP's hash and every file's
//   <root>/selection.json                   the version Play starts and the one before it
//   <root>/downloads/<sha256>.zip           the checked ZIP, removed after it was installed
//
// Saves are never in here, so replacing or removing a version can't touch them.
namespace outside
{
    namespace fs = std::filesystem;
    using cancel_check = std::function<bool()>;

    struct package_file
    {
        std::string path, sha256; // '/' separators
        std::uint64_t size{};
    };

    struct package
    {
        std::string version, tag, sha256; // of the ZIP
        std::vector<package_file> files;
        fs::path folder; // .../program
        std::optional<local_server> server; // as the list described it when this version was installed
        bool copies_data = true;            // also from the list
    };

    // The list can correct how a version is started without a new ZIP. For the same ZIP its word counts, not
    // the one from the day of the installation.
    void correct(package& installed, const release& listed);

    struct selection
    {
        std::string current, previous; // "" when none
    };

    fs::path downloads_folder(const fs::path& root);

    // Held during a download, an install, a restore and Play. The lock is a file in the game's folder and
    // not a named object, because two signed-in Windows users can share one portable folder.
    // Without a lock, `problem` says why: "inUse" when somebody else has it, "noAccess" when the folder can't be
    // written to or used at all.
    show23::input_paths::handle lock_folder(const fs::path& root, std::string* problem = nullptr);

    // Call with the folder locked. Removes what an interrupted or refused download and install left behind,
    // except the partial file of `wanted` (a SHA-256), which can go on.
    void clear_leftovers(const fs::path& root, std::string_view wanted = {});
    selection read_selection(const fs::path& root);
    // The record of an installed version, without reading its files; nullopt when missing or damaged.
    std::optional<package> read_package(const fs::path& root, std::string_view version);
    // The record that is there but can't be read right now, "" when both can: selection.json, or package.json
    // of `version` unless that is empty.
    std::string unreadable_record(const fs::path& root, std::string_view version);

    // What a ZIP may hold at most. Only the tests use other numbers.
    struct package_limits
    {
        std::uint32_t files = 4096;
        std::uint64_t bytes = 4ull * 1024 * 1024 * 1024;
    };

    // Call with the folder locked. Checks `zip` against the listed size and SHA-256, unpacks it beside the installed versions and
    // selects it. `program` must be a file at the top of the ZIP. Until the last step the version
    // selected before stays as it was. Empty on success, "cancelled", else an error for the log.
    // Only what came from here is ever removed: a version's folder with other files in it, such as the saves
    // of a player who started the program by hand, is renamed instead, and its new place goes into `kept`.
    std::string install(const fs::path& root, const release& listed, const fs::path& zip, std::string_view program,
                        const cancel_check& cancelled = {}, const package_limits& allowed = {},
                        std::vector<fs::path>* kept = nullptr);

    // Every recorded file is there with its size and SHA-256. Files that aren't recorded are not looked at:
    // extra_file() does that. With `held`, every file stays locked against writing, replacing and deleting
    // from its check until `held` is gone, so that what was checked is what runs. A file that is there but
    // can't be read right now, for instance because a virus scanner has it open, isn't a damaged one: the
    // answer then starts with `unreadable`, followed by the file.
    inline constexpr std::string_view unreadable = "Unreadable: ";
    std::string verify(const package& value, const cancel_check& cancelled = {},
                       std::vector<show23::input_paths::location>* held = nullptr);

    // The first file or link in the program's folder that the record doesn't have, "" when there is none.
    // Windows would load a foreign library beside the program, so nothing is started with one there.
    std::string extra_file(const package& value);

    // Such a file is usually free again soon. Only when it stays unreadable for a minute, a repair is offered.
    struct reading_trouble
    {
        std::optional<std::chrono::steady_clock::time_point> since;

        // Call each time Play can't read a file; true when that has lasted. Reset `since` when it can.
        bool lasts(std::chrono::steady_clock::time_point now);
    };

    // Selects the version before, after checking its files; the current one becomes the previous one.
    // "withdrawn" when that version is one of `withdrawn`: going back never leads to a broken version.
    std::string restore(const fs::path& root, const std::vector<std::string>& withdrawn, const cancel_check& cancelled = {});
}
