#pragma once

#include "show23/play_session.hpp"

#include <functional>
#include <string>

namespace cef
{
    class cef_ui;
}

// A friend match on one game tile: host (open the lobby, wait for one player, start) or join (by
// match code). Both sides start Play with the engine's --show23-versus option once the
// lobby has compared their match data; the page then follows the engine's result file.
namespace pvp::friend_match
{
    struct hooks
    {
        const games::game_descriptor* game{};
        // Why the tile cannot take part now ("play", "setupBusy", "verify", "runtime",
        // "setup", "runtimeNotReady"), or nullptr.
        std::function<const char*()> block;
        std::function<const char*()> pause_cards;
        std::function<void()> end_match;
        // Starts Play with the head-to-head option; false when the tile is busy.
        std::function<bool(show23::versus_launch)> start_play;
        std::function<void(const std::filesystem::path& result)> stop_play;
        std::function<show23::play_phase()> play_phase;
        std::function<std::string()> play_result;
    };

    // The Head-to-head page is a developer tool: shown when Settings > Developer turns it on, and always in
    // a test instance. Players are meant to start matches from the game's own menus later.
    bool page_enabled();

    // Registers: get-versus, host-versus, join-versus, start-versus, cancel-versus
    void register_commands(cef::cef_ui& ui, hooks game);
    void stop_workers();
}
