#include "test.hpp"
#include "cef/play_window.hpp"

TEST(play_window_stays_visible_when_disabled_or_start_fails)
{
    CHECK(!cef::play_window::should_minimize(false, true, false));
    CHECK(!cef::play_window::should_minimize(true, false, false));
    CHECK(!cef::play_window::should_minimize(true, true, true));
    CHECK(cef::play_window::should_minimize(true, true, false));
}

TEST(play_window_restores_only_a_minimize_it_owns)
{
    cef::play_window window;
    CHECK(!window.game_ended(true));
    window.minimized(false);
    CHECK(!window.game_ended(true));
    window.minimized(true);
    CHECK(!window.game_ended(false));
    window.minimized(true);
    CHECK(window.game_ended(true));
    CHECK(!window.game_ended(true));

    // Restoring and then minimizing manually transfers ownership back to the player.
    window.minimized(true);
    window.restored();
    CHECK(!window.game_ended(true));
}
