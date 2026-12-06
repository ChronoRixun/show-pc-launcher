#pragma once

#include "commands.hpp"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "updater/update_notice.hpp"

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

    // The tile's update notice (docs/game-channel.md#update-notice), shared with Show 26.
    // Whether the start-up check may ask the release feed: always for players; a test instance only
    // with LAUNCHER_FIXTURE_UPDATE_NOTICE=1, so feature checks never reach a real feed unasked.
    bool background_checks_allowed();
    // Offline mode (the -offline flag or the saved setting, which applies from the next start).
    bool offline_mode();
    std::optional<update_notice::entry> load_notice(std::string_view game);
    // The start-up check may ask the feed now (online, allowed, and nothing usable stored for `selected`).
    bool notice_due(const std::optional<update_notice::entry>& cached, release_channel::channel selected);
    // The outcome of a completed check: a set offered (`version`), a set that needs a newer launcher,
    // nothing published (empty version), or an error (`remember` false: no entry, so the next start asks again).
    void store_notice(std::string_view game, bool remember, const update_notice::entry& value);
    // A completed runtime change: Restore records the version left (no notice for it from then on), an
    // update clears that record.
    void record_runtime_change(std::string_view game, bool restored, std::string_view left);
    std::string declined_version(std::string_view game);
}
