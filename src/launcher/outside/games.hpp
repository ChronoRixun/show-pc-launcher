#pragma once

#include "list.hpp"
#include "ps3_copy.hpp"

#include <array>

// The outside games this launcher knows (docs/outside-games.md). The signed list can't add a game,
// move one to another repository or start another program; that needs a launcher release.
namespace outside
{
    struct known : source
    {
        const char* name;         // the tile's title, numbered like our own games
        const char* original;     // the title on the box when it is another one, else ""
        const char* author;       // as the author wants to be named
        const char* program;      // the file at the top of the ZIP that Play starts
        copy_reference copy;      // the game the program was made for
        bool frame_limit_option;  // the program knows --unlock-fps and --flip-pacing; list no older version
        bool for_players;         // false: its author isn't ready yet, so a public build doesn't show it
        const wchar_t* read_image = L""; // how its server's Python reads a disc image; the list can only ask for it
    };

    // The author's own reader, called past its command line, which would look for a disc key.
    inline constexpr wchar_t show15_read_image[] =
        L"import extract_disc_assets as e, sys; e._extract_from_iso(sys.argv[1], None, sys.argv[2])";

    inline constexpr std::array known_games{
        known{{"show15", "kelvin-quida/mlb-15-recomp"}, "MLB The Show 15", "MLB 15: The Show", "Kelvin Quida", "MLB15Recomp.exe",
             {"BCUS00236", "01.00", {0x1002230, {{{0x10000, 0xfeade8, 0xfeade8}, {0x1000000, 0xf1400, 0x4716e8}}}}}, true, true, show15_read_image}, // since 0.8.0
        known{{"show16", "kelvin-quida/mlb-16-recomp"}, "MLB The Show 16", "", "Kelvin Quida", "MLB16Recomp.exe",
             {"BCUS01089", "01.00", {0x10a21c0, {{{0x10000, 0x108fe68, 0x108fe68}, {0x10a0000, 0xefc00, 0x460808}}}}}, true, false},
    };

    // `all`: a private test build or a test instance, which also has the games that aren't for players yet.
    constexpr bool shown(const known& game, const bool all) { return game.for_players || all; }

    constexpr const known* known_game(const std::string_view key)
    {
        for (const auto& entry : known_games)
            if (entry.game == key) return &entry;
        return nullptr;
    }
}
