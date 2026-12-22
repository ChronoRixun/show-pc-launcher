#pragma once

#include <utility>

namespace cef
{
    class play_window
    {
    public:
        static bool should_minimize(bool enabled, bool game_started, bool iconic)
        {
            return enabled && game_started && !iconic;
        }

        void minimized(bool iconic) { minimized_by_play_ = iconic; }
        void restored() { minimized_by_play_ = false; }

        bool game_ended(bool iconic)
        {
            return std::exchange(minimized_by_play_, false) && iconic;
        }

    private:
        bool minimized_by_play_{};
    };
}
