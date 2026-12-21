#include "std_include.hpp"
#include "test.hpp"

#include "updater/preload_stable.hpp"

#include <array>

// -preload-stable (updater/preload_stable.hpp): the bundled games in order, always the stable channel,
// the per-game lines the bundle builder reads, and the exit code rule (0 only when every game is ok).
namespace
{
    using release_channel::channel;
    using preload_stable::game_result;

    game_result ok(std::string game, std::string version)
    {
        return {std::move(game), std::move(version), {}};
    }

    game_result failed(std::string game, std::string version, std::string error)
    {
        return {std::move(game), std::move(version), std::move(error)};
    }
}

TEST(preload_stable_handles_the_bundled_games_in_order)
{
    // International Classic is bundled; Shows 21 and 22 are not yet.
    const auto games = preload_stable::games();
    CHECK(games.size() == 5);
    CHECK(games[0] == "show20");
    CHECK(games[1] == "show23");
    CHECK(games[2] == "show24");
    CHECK(games[3] == "show24intl");
    CHECK(games[4] == "show26");
    CHECK(std::ranges::find(games, "show21") == games.end());
    CHECK(std::ranges::find(games, "show22") == games.end());
}

TEST(preload_stable_uses_the_stable_channel)
{
    // The launcher's setting and each game's own setting are never read: the bundle builder needs the
    // Latest stable set, so the orchestrator hands every game the stable channel.
    CHECK(preload_stable::channel() == channel::stable);

    std::vector<channel> used;
    const auto results = preload_stable::run(false, [&used](const std::string_view, const channel selected,
                                                            std::string& version)
    {
        used.push_back(selected);
        version = "1.0.";
        version += std::to_string(used.size());
        return std::string{};
    }, {});
    CHECK(used.size() == preload_stable::games().size());
    CHECK(std::ranges::all_of(used, [](const auto value) { return value == channel::stable; }));
    CHECK(std::ranges::all_of(results, [](const auto& result) { return result.ok(); }));
}

TEST(preload_stable_lines_name_the_game_and_version)
{
    CHECK(preload_stable::line(ok("show23", "0.2.10")) == "preload show23 0.2.10: ok");
    CHECK(preload_stable::line(failed("show23", "0.2.11", "This runtime set requires launcher 99.0.0 or newer.")) ==
        "preload show23 0.2.11: failed: This runtime set requires launcher 99.0.0 or newer.");
    // A game that never resolved a version does not print an empty one.
    CHECK(preload_stable::line(failed("show24", "", "Could not reach the release.")) ==
        "preload show24: failed: Could not reach the release.");
}

TEST(preload_stable_summary_counts_ok_and_failed)
{
    const std::array<game_result, 4> results{ok("show20", "0.1.3"), ok("show23", "0.1.3"), ok("show24", "0.1.3"),
                                             failed("show26", "0.1.5", "The release is missing a part ZIP.")};
    CHECK(preload_stable::summary(results) == "preload done: 3 ok, 1 failed");
}

TEST(preload_stable_exit_code_is_zero_only_when_all_games_are_ok)
{
    const std::array<game_result, 5> good{ok("show20", "0.1.3"), ok("show23", "0.1.3"), ok("show24", "0.1.3"),
                                          ok("show24intl", "0.1.2"), ok("show26", "0.1.5")};
    CHECK(preload_stable::exit_code(good) == 0);
    auto one_failed = good;
    one_failed[4].error = "This Show 26 set requires launcher 1.4.0 or newer.";
    CHECK(preload_stable::exit_code(one_failed) == 1);
    auto edition_failed = good;
    edition_failed[3].error = "No runtime set is available on Stable.";
    CHECK(preload_stable::exit_code(edition_failed) == 1);
    // Fewer than all the games is not "all ok", and neither is an empty result.
    CHECK(preload_stable::exit_code(std::span<const game_result>(good).first(4)) == 1);
    CHECK(preload_stable::exit_code({}) == 1);
}

TEST(preload_stable_run_reports_each_game_and_keeps_going)
{
    std::vector<std::string> asked;
    std::vector<std::string> published;
    const auto results = preload_stable::run(false, [&asked](const std::string_view game, const channel,
                                                             std::string& version)
    {
        asked.emplace_back(game);
        if (game == "show24")
        {
            version = "0.1.3";
            return std::string("The release is missing a part ZIP.");
        }
        if (game == "show20") throw std::runtime_error("Could not reach the release.");
        version = "0.1.3";
        return std::string{};
    }, [&published](const game_result& result) { published.push_back(preload_stable::line(result)); });

    const std::vector<std::string> order{"show20", "show23", "show24", "show24intl", "show26"};
    CHECK(asked == order);
    CHECK(results.size() == 5);
    CHECK(results[0].error == "Could not reach the release.");
    CHECK(results[0].version.empty());
    CHECK(!results[0].ok());
    CHECK(results[1].ok());
    CHECK(results[2].error == "The release is missing a part ZIP.");
    CHECK(results[2].version == "0.1.3");
    CHECK(results[3].ok());
    CHECK(results[4].ok());
    const std::vector<std::string> expected_lines{
        "preload show20: failed: Could not reach the release.",
        "preload show23 0.1.3: ok",
        "preload show24 0.1.3: failed: The release is missing a part ZIP.",
        "preload show24intl 0.1.3: ok",
        "preload show26 0.1.3: ok"};
    CHECK(published == expected_lines);
    CHECK(preload_stable::summary(results) == "preload done: 3 ok, 2 failed");
    CHECK(preload_stable::exit_code(results) == 1);
}

TEST(preload_stable_offline_fails_every_game_without_a_request)
{
    std::size_t calls{};
    std::vector<std::string> published;
    const auto results = preload_stable::run(true, [&calls](const std::string_view, const channel, std::string&)
    {
        ++calls;
        return std::string{};
    }, [&published](const game_result& result) { published.push_back(preload_stable::line(result)); });

    CHECK(calls == 0);
    CHECK(results.size() == 5);
    CHECK(std::ranges::all_of(results, [](const auto& result)
    {
        return !result.ok() && result.error == "offline mode" && result.version.empty();
    }));
    const std::vector<std::string> expected_lines{
        "preload show20: failed: offline mode",
        "preload show23: failed: offline mode",
        "preload show24: failed: offline mode",
        "preload show24intl: failed: offline mode",
        "preload show26: failed: offline mode"};
    CHECK(published == expected_lines);
    CHECK(preload_stable::exit_code(results) == 1);
}

TEST(preload_stable_a_download_without_a_version_is_a_failure)
{
    const auto results = preload_stable::run(false, [](const std::string_view, const channel, std::string&)
    {
        return std::string{};
    }, {});
    CHECK(results.size() == preload_stable::games().size());
    CHECK(std::ranges::all_of(results, [](const auto& result)
    {
        return !result.ok() && result.error == "the release reported no version";
    }));
    CHECK(preload_stable::exit_code(results) == 1);
}
