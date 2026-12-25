#pragma once

#include <chrono>
#include <filesystem>
#include <functional>
#include <vector>

// Stop ends a game at once, and a game writes its saves in place: one that is cut off is lost. So the launcher
// looks at the save folders first. Nothing written in the last second (nearly always): no wait at all. Else it
// waits until they have been quiet for a second, three at most. That makes a cut-off save rarer, no more: one
// can begin right after it, and a crash or the game's own window doesn't ask.
namespace saves
{
    struct quiet_times
    {
        std::chrono::milliseconds quiet{1000}, limit{3000}, poll{50};
    };

    // Returns how long it waited. Folders that don't exist and files that can't be read are skipped; `cut` ends
    // the wait early.
    std::chrono::milliseconds wait_until_quiet(const std::vector<std::filesystem::path>& folders,
                                               const std::function<bool()>& cut = {}, const quiet_times& times = {});
}
