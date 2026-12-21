#pragma once

#include "release_channel.hpp"

#include <algorithm>
#include <array>
#include <exception>
#include <format>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// -preload-stable: the hidden command-line mode that fills the package cache with the Latest stable
// runtime sets of every game, for building an offline bundle. No window, no install folder, no Set up.
namespace preload_stable
{
    // <data>/data/logs/preload-stable.log
    inline constexpr auto log_file = "preload-stable.log";

    struct game_result
    {
        std::string game, version, error; // error is empty on success

        bool ok() const { return error.empty(); }
    };

    // show20, show23, show24, show24intl, show26: the order the mode handles them. Shows 21 and 22 are
    // left out on purpose (not in the offline bundle yet).
    inline std::span<const std::string_view> games()
    {
        static constexpr std::array keys{std::string_view{"show20"}, std::string_view{"show23"},
                                         std::string_view{"show24"}, std::string_view{"show24intl"},
                                         std::string_view{"show26"}};
        return keys;
    }

    // Always Stable. The launcher's update channel and each game's own channel setting play no part,
    // and the mode stores no channel setting either.
    inline release_channel::channel channel()
    {
        return release_channel::channel::stable;
    }

    // "preload <game> <version>: ok" or "preload <game> <version>: failed: <reason>". A failed game
    // that never resolved a version leaves it out ("preload show20: failed: ...").
    inline std::string line(const game_result& result)
    {
        std::string text = "preload " + result.game;
        if (!result.version.empty())
        {
            text += ' ';
            text += result.version;
        }
        if (result.ok()) return text + ": ok";
        return text + ": failed: " + result.error;
    }

    // "preload done: N ok, M failed"
    inline std::string summary(std::span<const game_result> results)
    {
        const auto ok = std::ranges::count_if(results, [](const auto& result) { return result.ok(); });
        const auto failed = results.size() - static_cast<std::size_t>(ok);
        return std::format("preload done: {} ok, {} failed", ok, failed);
    }

    // 0 only when every one of the games is ok; otherwise 1.
    inline int exit_code(std::span<const game_result> results)
    {
        return results.size() == games().size() &&
            std::ranges::all_of(results, [](const auto& result) { return result.ok(); }) ? 0 : 1;
    }

    using download = std::function<std::string(std::string_view game, release_channel::channel selected,
                                               std::string& version)>;
    using report = std::function<void(const game_result&)>;

    // Handles each game in order with the stable channel and reports its result. Offline fails every
    // game with a clear reason and calls `fetch` for none. A failure, including one that throws, does
    // not stop the remaining games.
    inline std::vector<game_result> run(const bool offline, const download& fetch, const report& report)
    {
        constexpr auto offline_reason = "offline mode";
        std::vector<game_result> results;
        results.reserve(games().size());
        for (const auto game : games())
        {
            game_result result{std::string(game), {}, {}};
            if (offline)
            {
                result.error = offline_reason;
            }
            else
            {
                try
                {
                    result.error = fetch(game, channel(), result.version);
                }
                catch (const std::exception& error)
                {
                    result.error = error.what();
                }
                catch (...)
                {
                    result.error = "unexpected error";
                }
                if (result.error.empty() && result.version.empty())
                    result.error = "the release reported no version";
            }
            results.push_back(result);
            if (report) report(result);
        }
        return results;
    }
}
