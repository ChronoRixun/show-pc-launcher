#pragma once

#include "games/game.hpp"
#include "games/show26.hpp"
#include <brand.hpp>
#include <rapidjson/document.h>

namespace commands
{
    inline std::string project_address(std::string_view key, const games::game_descriptor* game, bool base)
    {
        if (key == "launcher")
            return base ? "" : games::github_project(LAUNCHER_BRAND_PROJECT_URL);
        if (key == show26::key)
            return games::project_url(show26::port, show26::release_repo, base);
        if (!game || key != game->key) return {};
        return games::project_url(game->port, game->runtime_repo, base);
    }

    inline void open_project(rapidjson::Document& response, const std::string& url, bool test_instance,
                             const std::function<bool(const std::string&)>& open)
    {
        if (url.empty()) response.SetBool(false);
        else if (test_instance) response.SetString(url.c_str(), response.GetAllocator());
        else response.SetBool(open(url));
    }
}
