#pragma once

#include "show23/game_record.hpp"
#include "updater/part_store.hpp"

#include <rapidjson/document.h>
#include <map>
#include <string_view>

namespace commands
{
    // The map's key order is chronological for show20 through show24. Show 26 has
    // its own tile writer, outside games follow, and the optional test fixture always comes last.
    template <typename Session>
    void write_game_tiles(rapidjson::Document& response, std::map<std::string_view, Session>& sessions,
                          void (*append_show26)(rapidjson::Document&), void (*append_outside)(rapidjson::Document&) = nullptr)
    {
        response.SetArray();
        auto& a = response.GetAllocator();
        const auto append = [&](Session& session)
        {
            rapidjson::Value tile;
            session.write_tile(tile, a);
            response.PushBack(tile, a);
        };
        for (auto& [key, session] : sessions)
            if (key != "fixture") append(session);
        append_show26(response);
        if (append_outside) append_outside(response);
        if (const auto fixture = sessions.find("fixture"); fixture != sessions.end())
            append(fixture->second);
    }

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
