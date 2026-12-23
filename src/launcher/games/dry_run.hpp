#pragma once

#include "game.hpp"
#include "show23/resolution.hpp"

namespace games
{
    std::string dry_run_plan(const game_descriptor& game, const std::filesystem::path& install,
                             std::string_view bundled_version,
                             show23::resolution resolution = show23::default_resolution);
    int run_dry_run();
}
