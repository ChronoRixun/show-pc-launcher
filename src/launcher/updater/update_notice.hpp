#pragma once

#include "release_channel.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// What the last check of a game's runtime channel found, kept in the launcher's settings so that the
// tile can say "Update available" at start without asking the release feed each time
// (docs/game-channel.md#update-notice). The start-up check runs again only after `recheck_after_ms`,
// on another channel, or when the player asks in Settings > Updates. No network or file I/O here.
namespace update_notice
{
    inline constexpr std::int64_t recheck_after_ms = 6ll * 60 * 60 * 1000;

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

    std::string serialize(const entry& value);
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

    std::int64_t now_ms();
}
