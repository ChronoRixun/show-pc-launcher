#pragma once

#include "show23/game_record.hpp"
#include "updater/part_store.hpp"

#include <rapidjson/document.h>

namespace commands
{
    struct game_runtime_status
    {
        std::optional<parts::runtime_check> current;
        bool checking{};
        bool in_use{};
        // For a fresh install: where the runtime Play will install comes from, "launcher" (the
        // launcher's own bundle) or "channel" (a set the game's channel downloaded).
        std::string fresh_source;
    };

    void write_game_status(rapidjson::Document& response, const std::optional<show23::fs::path>& install,
        const show23::game_presence& game, const game_runtime_status& runtime, bool first_start);
}
