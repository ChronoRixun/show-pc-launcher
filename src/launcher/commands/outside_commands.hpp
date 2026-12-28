#pragma once

#include "cef/cef_ui.hpp"

#include <rapidjson/document.h>

// The tiles of outside games (docs/outside-games.md). They share nothing with the tiles of our own
// games: no engine, local server, profile, cards or mods. Without outside games in this build no
// command is registered and no tile is listed.
namespace commands::outside_commands
{
    void register_commands(cef::cef_ui& ui);
    void append_tiles(rapidjson::Document& games);
    // Something is running that closing or restarting the launcher would cut short.
    bool busy();
    bool playing();
    void begin_shutdown();
    void stop_workers();
}
