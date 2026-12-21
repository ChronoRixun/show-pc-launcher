#include "std_include.hpp"
#include "test.hpp"
#include "updater/release_resolver.hpp"
#include "updater/set_manifest.hpp"
#include "updater/show26_packages.hpp"
#include "updater/update_notice.hpp"

namespace
{
    using release_channel::channel;
    constexpr std::int64_t hour = 60ll * 60 * 1000;
    constexpr std::int64_t recheck = 3 * hour;
    constexpr std::int64_t play_gap = 30ll * 60 * 1000;
    constexpr std::int64_t start = 1'765'000'000'000;

    std::string set_json(const std::string& min_launcher)
    {
        std::string parts;
        for (const auto* part : {"emulator", "server", "profile"})
            parts += std::format(R"({}{{"part":"{}","version":"0.2.10","name":"show23-{}-0.2.10.zip","size":10,"sha256":"{}"}})",
                                 parts.empty() ? "" : ",", part, part, std::string(64, 'a'));
        return std::format(R"({{"schema":1,"game":"show23","version":"0.2.10","channel":"stable","min_launcher":"{}","parts":[{}]}})",
                           min_launcher, parts);
    }
}

TEST(update_notice_names_the_launcher_a_set_needs_next_to_the_text)
{
    std::string error;
    const auto set = *set_manifest::parse(set_json("9.0.0"), error);
    std::string needs = "stale";
    const auto text = set_manifest::offer_error(set, "show23", "0.2.10", false, "1.6.4", channel::stable, &needs);
    CHECK(text == "This runtime set requires launcher 9.0.0 or newer.");
    CHECK(needs == "9.0.0");
    // Any other problem names no launcher, even with a launcher that is also too old.
    CHECK(!set_manifest::offer_error(set, "show24", "0.2.10", false, "1.6.4", channel::stable, &needs).empty());
    CHECK(needs.empty());
    const auto fits = *set_manifest::parse(set_json("1.6.0"), error);
    CHECK(set_manifest::offer_error(fits, "show23", "0.2.10", false, "1.6.4", channel::stable, &needs).empty());
    CHECK(needs.empty());
    CHECK(!set_manifest::offer_error(set, "show23", "0.2.10", false, "1.6.4", channel::stable).empty());
}

TEST(update_notice_names_the_launcher_a_show26_package_needs)
{
    const auto set = show26_packages::parse(R"({"schema":1,"game":"show26","version":"0.2.0","channel":"stable",)"
        R"("min_launcher":"9.1.0","package":{"name":"show26.zip","size":10,"sha256":")" + std::string(64, 'a') + R"("}})");
    CHECK(set);
    if (!set) return;
    auto release = release_channel::release{"v0.2.0", "0.2.0", false};
    release.assets.push_back({"show26.zip", {}, 10});
    std::string needs;
    CHECK(!show26_packages::offer_error(*set, release, channel::stable, "1.6.4", &needs).empty());
    CHECK(needs == "9.1.0");
    CHECK(show26_packages::offer_error(*set, release, channel::beta, "9.1.0", &needs).empty());
    CHECK(needs.empty());
}

TEST(update_notice_entry_round_trips_and_rejects_damage)
{
    const update_notice::entry value{channel::beta, "0.2.10-beta.1", "", 123456789, start};
    const auto text = update_notice::serialize(value);
    const auto read = update_notice::parse(text);
    CHECK(read && read->channel == channel::beta && read->version == "0.2.10-beta.1" && read->needs_launcher.empty() &&
          read->size == 123456789 && read->checked_at == start);
    const auto needs = update_notice::parse(update_notice::serialize({channel::stable, "0.3.0", "9.0.0", 0, start}));
    CHECK(needs && needs->needs_launcher == "9.0.0" && needs->version == "0.3.0");
    const auto none = update_notice::parse(update_notice::serialize({channel::stable, "", "", 0, start}));
    CHECK(none && none->version.empty());
    CHECK(update_notice::key("show24") == "show24-update-check");
    for (const auto* damaged : {"", "{", "null", "[]",
             R"({"channel":"stable","version":"0.2.10","needsLauncher":"","size":1})",
             R"({"channel":"nightly","version":"0.2.10","needsLauncher":"","size":1,"checkedAt":5})",
             R"({"channel":"stable","version":"0.2","needsLauncher":"","size":1,"checkedAt":5})",
             R"({"channel":"stable","version":"0.2.10","needsLauncher":"x","size":1,"checkedAt":5})",
             R"({"channel":"stable","version":"","needsLauncher":"9.0.0","size":1,"checkedAt":5})",
             R"({"channel":"stable","version":"0.2.10","needsLauncher":"","size":-1,"checkedAt":5})",
             R"({"channel":"stable","version":"0.2.10","needsLauncher":"","size":1,"checkedAt":0})",
             R"({"channel":"stable","version":"0.2.10","needsLauncher":"","size":1,"checkedAt":5,"extra":1})"})
        CHECK(!update_notice::parse(damaged));
}

TEST(update_notice_checks_again_after_three_hours_on_request_and_never_offline)
{
    const std::optional<update_notice::entry> cached = update_notice::entry{channel::stable, "0.2.10", "", 10, start};
    // Nothing cached yet: the start-up check asks.
    CHECK(update_notice::should_check(std::nullopt, channel::stable, start, false, false));
    // Within three hours the cached result stands.
    CHECK(!update_notice::should_check(cached, channel::stable, start, false, false));
    CHECK(!update_notice::should_check(cached, channel::stable, start + hour, false, false));
    CHECK(!update_notice::should_check(cached, channel::stable, start + recheck - 1, false, false));
    CHECK(update_notice::should_check(cached, channel::stable, start + recheck, false, false));
    // A result for the other channel, or from a clock that has since moved back, is not used.
    CHECK(update_notice::should_check(cached, channel::beta, start + hour, false, false));
    CHECK(update_notice::should_check(cached, channel::stable, start - hour, false, false));
    // Check for updates in Settings always asks.
    CHECK(update_notice::should_check(cached, channel::stable, start + 1, false, true));
    // Offline: never, not even on request.
    CHECK(!update_notice::should_check(std::nullopt, channel::stable, start, true, false));
    CHECK(!update_notice::should_check(cached, channel::stable, start + 7 * hour, true, false));
    CHECK(!update_notice::should_check(cached, channel::stable, start, true, true));
}

TEST(update_notice_asks_again_once_the_launcher_a_set_needed_is_running)
{
    const update_notice::entry waiting{channel::stable, "0.3.0", "1.7.0", 0, start};
    CHECK(update_notice::needs_newer_launcher(waiting, "1.6.4"));
    CHECK(update_notice::needs_newer_launcher(waiting, "not a version"));
    CHECK(!update_notice::needs_newer_launcher(waiting, "1.7.0"));
    CHECK(!update_notice::needs_newer_launcher({channel::stable, "0.3.0", "", 0, start}, "1.6.4"));
    // Still too old: the stored result stands for three hours.
    CHECK(!update_notice::should_check(waiting, channel::stable, start + 1, false, false, "1.6.4"));
    // Updated since: ask now, without waiting for three hours.
    CHECK(update_notice::should_check(waiting, channel::stable, start + 1, false, false, "1.7.0"));
    CHECK(!update_notice::should_check(waiting, channel::stable, start + hour, true, false, "1.7.0"));
}

TEST(update_notice_paces_automatic_and_home_requests_per_game)
{
    const update_notice::check_window show23{start}, show24;
    const update_notice::entry cached{channel::stable, "0.2.10", "", 10, start};
    // Play, Host and Join: thirty minutes per game.
    CHECK(show23.play_after(start + 299'999, std::nullopt) == start + play_gap);
    CHECK(show23.play_after(start + play_gap - 1, std::nullopt) == start + play_gap);
    CHECK(show23.play_after(start + play_gap, std::nullopt) == 0);
    CHECK(show24.play_after(start + 1, std::nullopt) == 0);
    CHECK(show24.play_after(start + 1, cached) == start + play_gap);
    CHECK(show24.play_after(start + play_gap, cached) == 0);
    CHECK(!show23.home_due(start + 9'999));
    CHECK(show23.home_due(start + 10'000));
    CHECK(show24.home_due(start + 1));
    CHECK(show23.play_after(start - 1, cached) == 0);
}

TEST(update_notice_rate_limit_keeps_the_previous_good_entry)
{
    const update_notice::entry good{channel::stable, "0.2.10", "", 10, start};
    auto stored = update_notice::serialize(good);
    const auto limited = release_resolver::select_from_feed({true, {}, 403, R"({"message":"API rate limit exceeded"})"},
        channel::stable, {"set.json"}, "set-");
    CHECK(limited.error.find("403") != std::string::npos);
    const update_notice::entry failed{channel::stable, {}, {}, 0, start + hour};
    if (const auto replace = update_notice::cache_write(failed, limited.chosen.has_value(), limited.unpublished))
        stored = *replace;
    CHECK(stored == update_notice::serialize(good));
    CHECK(update_notice::cache_write(failed, false, true));
}

TEST(update_notice_leaves_alone_a_version_the_player_restored_away_from)
{
    CHECK(update_notice::declined_key("show23") == "show23-update-declined");
    CHECK(update_notice::declined("0.2.10", "0.2.10"));
    CHECK(update_notice::declined("0.2.9", "0.2.10"));
    // A newer version is offered again.
    CHECK(!update_notice::declined("0.2.11", "0.2.10"));
    CHECK(!update_notice::declined("0.2.11-beta.1", "0.2.10"));
    // Nothing recorded, or damaged.
    CHECK(!update_notice::declined("0.2.10", ""));
    CHECK(!update_notice::declined("0.2.10", "junk"));
    CHECK(!update_notice::declined("", "0.2.10"));
}

TEST(update_notice_compares_the_offer_with_the_newest_runtime_this_pc_has)
{
    using update_notice::classify;
    const std::optional<update_notice::entry> offer = update_notice::entry{channel::stable, "0.2.10", "", 4096, start};
    CHECK(update_notice::held("0.2.9", "0.2.8") == "0.2.9");
    CHECK(update_notice::held("0.2.9", "0.2.11") == "0.2.11");
    CHECK(update_notice::held("", "0.2.8") == "0.2.8");
    CHECK(update_notice::held("0.2.9", "") == "0.2.9");
    // A newer set than anything here.
    auto found = classify(offer, {"0.2.8", "0.2.9", "1.6.4", ""});
    CHECK(found.kind == "available" && found.version == "0.2.10" && found.size == 4096);
    // The active runtime is already at or above the channel's version (set up by another tool, or a
    // newer channel before): no false "Update available".
    CHECK(classify(offer, {"0.2.10", "0.2.9", "1.6.4", ""}).kind.empty());
    CHECK(classify(offer, {"0.2.11", "", "1.6.4", ""}).kind.empty());
    // Downloaded and not active.
    found = classify(offer, {"0.2.8", "0.2.10", "1.6.4", ""});
    CHECK(found.kind == "ready" && found.version == "0.2.10");
    // Not set up yet: nothing (Home's first download covers it).
    CHECK(classify(offer, {"", "0.2.10", "1.6.4", ""}).kind.empty());
    CHECK(classify(std::nullopt, {"0.2.8", "0.2.8", "1.6.4", ""}).kind.empty());
}

TEST(runtime_channel_phase_follows_the_installed_runtime)
{
    // The downloaded set waits until the switch succeeds. Restoring the old set makes it available locally again.
    CHECK(update_notice::channel_phase("0.3.1", "0.3.1", "0.3.0") == "ready");
    CHECK(update_notice::channel_phase("0.3.1", "0.3.1", "0.3.1") == "up-to-date");
    CHECK(update_notice::channel_phase("0.3.1", "0.3.1", "0.3.0") == "ready");
    CHECK(update_notice::channel_phase("0.3.2", "0.3.1", "0.3.1") == "available");
    CHECK(update_notice::channel_phase("0.3.1", "0.3.1", "") == "up-to-date");
}

TEST(update_notice_says_nothing_about_a_version_restored_away_from_until_a_newer_one)
{
    using update_notice::classify;
    // After Restore previous from 0.2.10 to 0.2.8: the downloaded 0.2.10 is not offered again.
    const std::optional<update_notice::entry> same = update_notice::entry{channel::stable, "0.2.10", "", 0, start};
    CHECK(classify(same, {"0.2.8", "0.2.10", "1.6.4", "0.2.10"}).kind.empty());
    CHECK(classify(std::nullopt, {"0.2.8", "0.2.10", "1.6.4", "0.2.10"}).kind.empty());
    // A newer set is offered again.
    const std::optional<update_notice::entry> newer = update_notice::entry{channel::stable, "0.2.11", "", 7, start};
    const auto found = classify(newer, {"0.2.8", "0.2.10", "1.6.4", "0.2.10"});
    CHECK(found.kind == "available" && found.version == "0.2.11");
    // An update made since (the record is cleared): offered as before.
    CHECK(classify(same, {"0.2.8", "0.2.10", "1.6.4", ""}).kind == "ready");
    // A declined downloaded set does not hide a newer one that needs a newer launcher.
    const std::optional<update_notice::entry> waiting = update_notice::entry{channel::stable, "0.2.11", "9.0.0", 0, start};
    const auto blocked = classify(waiting, {"0.2.8", "0.2.10", "1.6.4", "0.2.10"});
    CHECK(blocked.kind == "needsLauncher" && blocked.version == "0.2.11" && blocked.min_launcher == "9.0.0");
    // Once the launcher is new enough the waiting set is not shown as needing it.
    CHECK(classify(waiting, {"0.2.8", "0.2.8", "9.0.0", ""}).kind.empty());
}
