#pragma once

#include "game.hpp"

namespace games
{
    std::string dry_run_plan(const game_descriptor& game, const std::filesystem::path& install,
                             std::string_view bundled_version);
    int run_dry_run();
}
