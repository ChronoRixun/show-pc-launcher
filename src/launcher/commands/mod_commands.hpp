#pragma once
#include "commands.hpp"

namespace commands::mod_commands
{
    // True while a pack import, or Show 24's face import, runs for the game.
    bool import_active(const char* game);

    // Registers: get-mods, set-mod-enabled, set-mod-order, import-mod, get-mod-import,
    // start-face-import, cancel-face-import, remove-face-import, uninstall-mod, browse-file
    void register_commands(cef::cef_ui& cef_ui, command_context& ctx);
}
