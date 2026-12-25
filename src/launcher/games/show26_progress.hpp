#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Copies of the player's MLB The Show 26 progress outside the launcher's folder, made after each session
// (docs/show26.md#progress-copies). Whoever deletes that folder, or uninstalls the launcher in another
// program, can put the progress back after the next Set up.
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
    inline constexpr std::size_t kept_other = 3;  // after a crash, and the same again for progress that was replaced

    // How the session before the copy ended. `replaced`: the progress that "Put it back" took away.
    enum class ending { closed, stopped, crashed, replaced };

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
    // Whether a session has left progress there. A prepared run that was never played has none.
    bool has_progress(const fs::path& run);

    std::string line_of(std::string_view launcher_id, const fs::path& install);

    enum class kept { made, unchanged, nothing, busy, failed };

    // Copies the run's progress unless the newest copy of the line already has it. Holds the game's own lock
    // meanwhile, so no session can start or be running, and the store's, for a second launcher. All or nothing:
    // the files are read back, and compared with the run once more, before the copy exists. Then the oldest
    // copies go; one that is damaged never counts as one of the ten.
    kept keep(const fs::path& store, const fs::path& run, const std::string& line, const std::string& version, ending end,
              std::int64_t now);

    // Every readable copy, newest first.
    std::vector<copy> copies(const fs::path& store);
    // All its files are there with their hashes, or, quicker, with their sizes.
    bool intact(const fs::path& store, const copy& value);
    bool present(const fs::path& store, const copy& value);
    // Puts a copy into the run. What is there now is kept as a copy first; without that nothing is changed.
    // The code is "" on success, else one for the page: ask, playing, missing, damaged, newer, keep, space, failed.
    // "ask": the run has player files. `replace` has to be the token of that answer, which stands for this run
    // with these files; when either has changed since, the player is asked again.
    struct answer
    {
        std::string code, token;
    };
    answer put_back(const fs::path& store, const fs::path& run, const std::string& line, const std::string& id,
                    const std::string& version, const std::string& replace, std::int64_t now);
    // The folder beside the run that exists only while a copy is being put in place.
    fs::path work_folder(const fs::path& run);
    // Undoes a put_back that was cut off. Call before anything else uses the run. False: try again later.
    bool recover(const fs::path& run);
}
