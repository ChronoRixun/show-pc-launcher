#pragma once

#include "setup.hpp"
#include "games/game.hpp"

namespace show23
{
    struct server_files
    {
        fs::path python;
        fs::path script;
    };

    inline server_files server_paths(const fs::path& component, const games::game_descriptor& game = games::show23)
    {
        return {component / game.server_python, component / game.server_script};
    }
}
