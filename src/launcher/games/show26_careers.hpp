#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The Show Tokens of the Road to the Show careers in MLB The Show 26 (docs/show26.md#show-tokens): shows
// them, sets them, and goes back to the career from before.
//
//   <run>/_sd/savedata/CARR<16 digits>    a career: TITLE, META, SAVE_000. The game's own folder
//   <run>.tokens/<career>/new, old        only while a change is under way
//   <run>.tokens-undo/<career>/<n>/old    the careers from before each change, never deleted here
//
// A career is never written in place. The new one is made complete beside the run and read back, then the old
// one moves out and the new one in: two renames on one drive. A cut between them leaves the old career in
// <run>.tokens, and bring_back() puts it where it was.
namespace show26_careers
{
    namespace fs = std::filesystem;

    inline constexpr unsigned most_tokens = 25'000;

    // The unpacked career of a game version this launcher knows (01.018.000). The tests' made-up careers have
    // their own values, so these are parameters.
    struct format
    {
        std::size_t size = 34'201'600;
        unsigned players = 3335;
        // SHA-256 over the three lists of tables and where they are.
        std::string layout = "2b977fcd8aa176d09448eace3d4d1a04c4010dbfaa3380d99b66353c49bc94e1";
    };

    struct install
    {
        fs::path run, store;       // store: the copies of the player's progress (show26_progress)
        std::string line, version; // this install's line of copies, and its package
    };

    // For the tests: called before each step, which can end the process there, and the free space to assume.
    struct probe
    {
        std::function<void(std::string_view)> step;
        std::optional<std::uint64_t> free;
    };

    struct career
    {
        std::string id, title;
        std::int64_t saved{};           // Unix seconds: when the game saved it
        std::optional<unsigned> tokens; // empty: `problem` says why
        std::string problem;            // damaged, unknown, failed
        std::optional<std::int64_t> undo; // when the career that Undo brings back was saved
    };

    // Every career, the newest first. nullopt while the game may be open: then nothing is opened at all.
    std::optional<std::vector<career>> list(const fs::path& run, const format& known = {});

    // Sets the tokens; without a number, puts the career from before the newest change back. "" on success, else a
    // code for the page: playing, number, damaged, unknown, another, space, failed. Nothing is changed then.
    // A copy of the whole progress is made before and after.
    std::string change(const install& at, const std::string& id, std::optional<unsigned> tokens, std::int64_t now,
                       const format& known = {}, const probe& test = {});

    // The folder beside the run that exists only while a change is under way: the career can be missing then.
    fs::path change_folder(const fs::path& run);
    bool under_way(const fs::path& run);

    // Ends a change that was cut off. Call before anything else uses the run or looks for progress in it.
    enum class ended { nothing, taken_back, failed }; // failed: not possible now, so nothing may use the run
    ended bring_back(const fs::path& run, const probe& test = {});
}
