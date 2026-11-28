#pragma once

#include "commands.hpp"

namespace commands::match_commands
{
    // Registers: get-match-data
    void register_commands(cef::cef_ui& cef_ui);
    void stop_workers();
}
