#pragma once

#include "commands.hpp"

#include <filesystem>
#include <functional>
#include <string_view>
#include <vector>

namespace games { struct game_descriptor; }

// Settings > Updates for a game's runtime channel (docs/game-channel.md): check the game's feed,
// download and assemble a newer runtime set. A requested first install also stages the downloaded set.
namespace commands::game_channel_commands
{
    struct game_hooks
    {
        const games::game_descriptor* game;
        std::function<std::filesystem::path()> launcher_bundle;
        std::function<bool()> idle;     // no Setup, Play, card import, Verify Files or runtime change
        std::function<void()> changed;  // a set was assembled: check the tile's runtime again
    };

    // Registers get-game-channel, check-game-channel, download-game-channel and set-game-channel, each
    // with {game}.
    void register_commands(cef::cef_ui& cef_ui, std::vector<game_hooks> games);
    // A download or assembly of this game is running: runtime changes, Setup and Play wait.
    bool busy(std::string_view game);
    void stop_workers();
}
