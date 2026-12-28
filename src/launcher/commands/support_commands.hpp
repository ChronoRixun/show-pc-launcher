#pragma once

#include "commands.hpp"
#include "games/port.hpp"
#include "show23/setup.hpp"
#include <string_view>

namespace commands::support_commands
{
    void write_port(rapidjson::Value& tile, rapidjson::Document::AllocatorType& a, const games::port_info& port);
    void record_setup_checks(std::string_view game, const std::vector<show23::finding>& findings,
                             const std::filesystem::path& install = {});

    // Registers: get-support-diagnostics, save-support-logs, open-support-log, copy-to-clipboard
    void register_commands(cef::cef_ui& cef_ui, command_context& ctx);
}
