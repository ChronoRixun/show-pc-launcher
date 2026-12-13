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
    // -preload-stable for Show 26: resolves, downloads, verifies and assembles the newest stable set in
    // the package cache. No selection and no Set up. Returns an error (empty on success); `version`
    // receives the set's version, also when only a newer launcher would allow it.
    std::string download_stable_set(std::string& version);
    bool busy();
    bool playing();
    close_work active_close_work();
    void stop();
}
