#pragma once

#include "commands.hpp"
#include <utils/rapidjson_config.hpp>
#include <rapidjson/document.h>

namespace cef { class cef_ui; }

namespace commands::show26_preview
{
    void register_commands(cef::cef_ui& ui);
    void append_tile(rapidjson::Document& games);
    void channel_command(const char* command, const rapidjson::Value& request, rapidjson::Document& response);
    bool busy();
    bool playing();
    close_work active_close_work();
    void stop();
}
