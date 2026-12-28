#pragma once

#include "games.hpp"

// The real network and settings for the outside games' list (list.hpp).
namespace outside
{
    // Outside games are switched off: only a build made with the Premake option --outside-games has
    // them, and a fixture build's test instance. Every other build asks for nothing and lists nothing.
    constexpr bool built_in()
    {
#ifdef LAUNCHER_OUTSIDE_GAMES
        return true;
#else
        return false;
#endif
    }
    bool enabled();
    // Also the games that aren't for players yet: only in a private test build (--outside-all) or a test instance.
    bool all_games();

    // Fetches the list and chooses for `game`. `off` without any request when outside games are
    // switched off; `unavailable` with -offline or when the list can't be used.
    // `seconds` limits each of the two small requests.
    offer look_up(const source& game, std::string_view installed, std::string_view launcher, long seconds = 10);

    // The address of an offered file, and whether an address belongs to `game`'s releases.
    std::string file_url(const source& game, const release& value);
    bool allowed_url(const source& game, std::string_view url);
}
