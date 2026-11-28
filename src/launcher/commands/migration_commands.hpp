#pragma once

#include "commands.hpp"

#include <functional>

// Settings > Import from show23-pc, and the import a bridge release asks for with migrate-from.txt
// (migration/import.hpp, docs/design.md, Import from show23-pc).
namespace commands::migration_commands
{
    struct hooks
    {
        std::function<bool()> idle;    // the Show 23 tile has no Setup, Play, card import, Verify Files or runtime change
        std::function<void()> changed; // the install or settings changed: read the tile again
    };

    // Registers get-import-show23-pc and import-show23-pc ({folder?, replace?, automatic?}).
    void register_commands(cef::cef_ui& cef_ui, hooks game);
    // An import is running: Show 23 Setup, Play and runtime changes wait.
    bool active();
    void stop_workers();
}
