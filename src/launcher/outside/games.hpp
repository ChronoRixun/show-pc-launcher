#pragma once

#include "list.hpp"

#include <array>

// The outside games this launcher knows (docs/outside-games.md). The signed list can't add a game,
// move one to another repository or start another program; that needs a launcher release.
namespace outside
{
    struct known : source
    {
        const char* name;         // the tile's title
        const char* author;       // as the author wants to be named
        const char* program;      // the file at the top of the ZIP that Play starts
        const char* title_id;     // the disc the program was made for
        const char* game_version;
    };

    inline constexpr std::array known_games{
        known{{"show15", "kelvin-quida/mlb-15-recomp"}, "MLB 15: The Show", "INDIOCOMECU", "MLB15Recomp.exe", "BCUS00236", "01.00"},
        known{{"show16", "kelvin-quida/mlb-16-recomp"}, "MLB The Show 16", "INDIOCOMECU", "MLB16Recomp.exe", "BCUS01089", "01.00"},
    };

    constexpr const known* known_game(const std::string_view key)
    {
        for (const auto& entry : known_games)
            if (entry.game == key) return &entry;
        return nullptr;
    }
}
