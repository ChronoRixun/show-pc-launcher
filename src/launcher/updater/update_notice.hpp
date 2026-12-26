#pragma once

#include "release_channel.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// What the last check of a game's runtime channel found, kept in the launcher's settings so that the
// tile can say "Update available" at start without asking the release feed each time
// (docs/game-channel.md#update-notice). The start-up check runs again only after `recheck_after_ms`,
// or on another channel. Play and manual checks have their own intervals. No network or file I/O here.
namespace update_notice
{
    inline constexpr std::int64_t recheck_after_ms = 3ll * 60 * 60 * 1000;

    struct entry
    {
        release_channel::channel channel = release_channel::channel::stable;
        std::string version;        // the newest set offered on `channel`; empty when none is published
        std::string needs_launcher; // that set's min_launcher when this launcher is older, else empty
        std::uint64_t size{};       // bytes still to download for it when checked
        std::int64_t checked_at{};  // milliseconds since the Unix epoch
    };

    // The settings key of a game's entry: "<game>-update-check".
    std::string key(std::string_view game);
    // The settings key of the version a player went back from with Restore: "<game>-update-declined".
    // The notice leaves that version (and older ones) alone until a newer one appears or an update is made.
    std::string declined_key(std::string_view game);
    // Whether `version` is one the player went back from (`declined` or older).
    bool declined(std::string_view version, std::string_view declined);

    std::string serialize(const entry& value);
    // A failed check has no replacement. An unpublished feed and a set that needs a newer launcher
    // are usable results, as is a valid offer already installed on this PC.
    std::optional<std::string> cache_write(const entry& value, bool has_offer, bool unpublished);
    // Strict: a damaged or unknown entry reads as none, so the next start checks again.
    std::optional<entry> parse(std::string_view text);

    // Whether a check should ask the release feed now. Never offline. `forced` (Check for updates)
    // always asks; the start-up check asks when nothing usable is cached for `selected`: no entry,
    // another channel, older than recheck_after_ms, dated in the future (a clock that moved back), or a
    // set that needed a newer launcher than `running_launcher` was then and is no longer.
    bool should_check(const std::optional<entry>& cached, release_channel::channel selected, std::int64_t now_ms,
                      bool offline, bool forced, std::string_view running_launcher = {});
    // The cached set needs a newer launcher than `running_launcher`.
    bool needs_newer_launcher(const entry& cached, std::string_view running_launcher);

    // One per game. Remember failed attempts for pacing without replacing the last good notice.
    struct check_window
    {
        std::int64_t last_attempt{};
        std::int64_t play_after(std::int64_t now, const std::optional<entry>& cached) const;
        bool home_due(std::int64_t now) const;
    };

    // The higher of the newest bundle or assembled set and the active runtime: what this PC already has.
    std::string held(std::string_view newest, std::string_view active);

    // Settings' channel phase after a successful check, download or runtime switch.
    // A ready message names the bundle that Update would activate, even when the feed is behind.
    std::string_view channel_phase(std::string_view offered, std::string_view newest, std::string_view active,
                                   std::string* displayed = nullptr);

    struct local
    {
        std::string_view active;           // the install's active runtime ("" before one is installed)
        std::string_view newest;           // the newest launcher bundle or assembled set ("" for none)
        std::string_view running_launcher;
        std::string_view declined;         // the version the player went back from with Restore
    };

    struct notice
    {
        std::string kind;    // "available", "ready", "needsLauncher" or "" (none)
        std::string version;
        std::string min_launcher;
        std::uint64_t size{};
    };

    // What the tile says, from the last check on the game's channel (`usable`, if any) and what this
    // PC has: a newer set to download, a downloaded runtime newer than the active one, or a newer set
    // that needs a newer launcher, in that order. A declined version (or older) is never offered.
    notice classify(const std::optional<entry>& usable, const local& here);

    std::int64_t now_ms();
}
