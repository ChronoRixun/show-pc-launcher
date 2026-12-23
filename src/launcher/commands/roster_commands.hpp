#pragma once

#include "commands.hpp"

namespace commands::roster_commands
{
    void add_listing(const command_context& ctx, const rapidjson::Value& request, rapidjson::Document& response);
    void register_commands(cef::cef_ui& ui, command_context& ctx);
    bool active(std::string_view game);
    void stop_worker();
}
