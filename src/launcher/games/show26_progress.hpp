#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

// Copies of the player's MLB The Show 26 progress outside the launcher's folder, made after each session
// (docs/show26.md#progress-copies). Whoever deletes that folder, or uninstalls the launcher in another
// program, can put the progress back after the next Set up, before the first Play. A copy never goes over
// progress that is there.
//
//   <store>/files/<sha256>             every file once, however many copies have it
//   <store>/copies/<line>/<id>.json    one copy: when, which package, how the session ended, its files
//
// A line is one install: the copies of another one on this PC never push this one's out.
// A copy exists once its .json does, which is written last.
namespace show26_progress
{
    namespace fs = std::filesystem;

    inline constexpr std::size_t kept_good = 10;  // sessions that ended properly, per line
    inline constexpr std::size_t kept_other = 3;  // after a crash

    // How the session before the copy ended.
    enum class ending { closed, stopped, crashed };

    struct file
    {
        std::string path, sha256; // '/' separators
        std::uint64_t size{};
        bool operator==(const file&) const = default;
    };

    struct copy
    {
        std::string line, id, version;
        std::int64_t made{}; // Unix seconds, for the player
        std::uint64_t number{}; // The order in the store. The PC's clock can be set back.
        ending end{};
        bool sound{true}; // false: a save in it looked cut off or was missing when it was made
        std::vector<file> files;

        bool good() const { return sound && (end == ending::closed || end == ending::stopped); }
        std::uint64_t bytes() const;
    };

    // The player's files below a run folder, by the lists of the package's carry26.py, and the progress files
    // that Start over set aside. nullopt when they can't be read or a save is only half written.
    std::optional<std::vector<file>> player_files(const fs::path& run);
    // Whether there is progress. Every start leaves a player name and the settings in _sd, a trophy file and
    // caches, also when nobody plays: those don't count. Anything that isn't known to be one of them does.
    // `keeper`: the package's save keeper is there. A save that it will bring back at the next start counts, too:
    // an older copy must not get in before it.
    bool has_progress(const fs::path& run, bool keeper = false);
    // Whether the save keeper has a whole version of a save that isn't there. Only with nothing else in savedata.
    bool keeper_brings_back(const fs::path& run);

    std::string line_of(std::string_view launcher_id, const fs::path& install);

    enum class kept { made, unchanged, nothing, busy, space, failed };

    // Copies the run's progress unless the newest copy of the line already has it. Holds the game's own lock
    // meanwhile, so no session can start or be running, and the store's, for a second launcher. All or nothing:
    // the files are read back, and compared with the run once more, before the copy exists. Then the oldest
    // copies go; one that is damaged never counts as one of the ten, and the last one with a save that the
    // newest copy lacks stays until that save is back.
    kept keep(const fs::path& store, const fs::path& run, const std::string& line, const std::string& version, ending end,
              std::int64_t now);

    // How a session ended that this launcher didn't see: badly, unless the line has no copies yet.
    ending unseen(const fs::path& store, const std::string& line);
    // The newest copy of the line has these files, whole.
    bool newest_has(const fs::path& store, const std::string& line, const std::vector<file>& files);

    // Every readable copy, newest first.
    std::vector<copy> copies(const fs::path& store);
    // The copies of a line that stay only because of a save that has disappeared since.
    std::set<std::string> with_lost_saves(const fs::path& store, const std::vector<copy>& all, const std::string& line);
    struct page_info
    {
        std::set<std::string> lost, empty;
        std::string preferred;
    };
    page_info for_page(const fs::path& store, const std::vector<copy>& all, const std::string& line, const std::string& version);
    // All its files are there with their hashes.
    bool intact(const fs::path& store, const copy& value);
    // Puts a copy into a run without progress. "" on success, else a code for the page: progress, playing,
    // missing, damaged, newer, space, failed. Nothing is changed then, and never anything in the save keeper's folder.
    std::string put_back(const fs::path& store, const fs::path& run, const std::string& id, const std::string& version, bool keeper = false);
    // The folder beside the run that exists only while a copy is being put in place.
    fs::path work_folder(const fs::path& run);
    // Undoes a put_back that was cut off. Call before anything else uses the run. False: try again later.
    // Progress that was made after it stays in the run, which then stays as it is (`played`).
    bool recover(const fs::path& store, const fs::path& run, bool* played = nullptr);
}
