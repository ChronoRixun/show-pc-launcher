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
//   <run>.tokens-undo/<career>/<n>-set/   one change, or <n>-undo-<number of the Set>: change.json twice (what it is about, with the hashes
//                                         of both careers), before (a copy), new, old (what was moved out), done or
//                                         unchanged (how it ended), game (what the game's save keeper held, copied)
//
// A career is never written in place. A copy of it and the new one are made complete beside the run and read back,
// then the career moves out and the new one in: two renames on one drive. Only a click moves anything, nothing is
// deleted. After a cut the page says so and offers Undo. The rule is at the top of show26_careers.cpp.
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
        std::string copy, state; // which one that is, and what is in the place now: what a click is asked for
        bool missing{};          // an interrupted change has left the place empty. The title and the time are the kept career's
        bool notice{};           // the newest change was interrupted: the player has to know, also without a way back
        bool another{};          // another career is there, or one without an ID: no way back
        bool held{};             // what Undo leads to can't be read now: no way back at the moment
    };

    // Whether there was ever a change here: then an interrupted one is possible.
    bool any(const fs::path& run);

    // Every career, the newest first, and the empty places an interrupted change has left. nullopt while the game may be
    // open: then nothing is opened at all.
    std::optional<std::vector<career>> list(const fs::path& run, const format& known = {});

    // Right before Play: writes down how an interrupted change ended, if what is in the place shows it. list() does it too.
    void settle(const fs::path& run, const format& known = {});

    // Sets the tokens; without a number, puts the career `copy` back. Both only while `state` is still in the place, as
    // the page showed it. "" on success, else a code for the page: playing, number, damaged, unknown, another, space,
    // failed: nothing was changed. interrupted: it was, and the list says how it is now.
    struct request
    {
        std::string id;
        std::optional<unsigned> tokens;
        std::string copy, state;
    };
    std::string change(const install& at, const request& wish, std::int64_t now, const format& known = {}, const probe& test = {});
}
