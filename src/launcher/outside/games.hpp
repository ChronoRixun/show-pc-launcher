#pragma once

#include "list.hpp"

#include <array>

// The outside games this launcher knows (docs/outside-games.md). The signed list can't add a game or
// move one to another repository; both need a launcher release.
namespace outside
{
    inline constexpr std::array known_games{
        source{"show15", "kelvin-quida/mlb-15-recomp"},
        source{"show16", "kelvin-quida/mlb-16-recomp"},
    };

    constexpr const source* known_game(const std::string_view key)
    {
        for (const auto& game : known_games)
            if (game.game == key) return &game;
        return nullptr;
    }
}
