#include "std_include.hpp"
#include "game_status.hpp"

#include <utils/string.hpp>

namespace commands
{
    void write_game_status(rapidjson::Document& response, const std::optional<show23::fs::path>& install,
        const show23::game_presence& game, const game_runtime_status& runtime, const bool first_start)
    {
        response.SetObject();
        auto& a = response.GetAllocator();
        const auto json = [&](const std::string& text)
        {
            return rapidjson::Value(text.data(), static_cast<rapidjson::SizeType>(text.size()), a);
        };
        const auto set_up = game.state == show23::record_state::ready;
        const auto updated = set_up && game.record->update.has_value();
        const auto version = set_up ? (updated ? game.record->update->version : game.record->base.version) : std::string{};
        const auto& current = runtime.current;
        response.AddMember("checkingRuntime", runtime.checking, a);
        response.AddMember("ready", current && current->ready, a);
        response.AddMember("runtimeFresh", current && current->fresh, a);
        if (current && current->fresh && !runtime.fresh_source.empty())
            response.AddMember("runtimeFreshSource", json(runtime.fresh_source), a);
        response.AddMember("runtimeRepairable", current && current->repairable, a);
        response.AddMember("runtimeInUse", runtime.in_use, a);
        if (current)
        {
            response.AddMember("runtimeUpdateVersion", json(current->update_version), a);
            response.AddMember("runtimeRollbackVersion", json(current->rollback_version), a);
            response.AddMember("runtimeRollbackBlocked", current->rollback_blocked, a);
            if (!current->ready && !current->undo_version.empty())
                response.AddMember("runtimeUndoVersion", json(current->undo_version), a);
            if (!current->ready && !current->fresh)
                response.AddMember("runtimeError", json(current->message), a);
        }
        response.AddMember("setUp", set_up, a);
        response.AddMember("gameMissing", game.state == show23::record_state::invalid, a);
        response.AddMember("installedCopy", game.record && game.record->installed, a);
        response.AddMember("firstStart", first_start, a);
        response.AddMember("sourcePath", json(utils::string::path_to_utf8(game.source_path)), a);
        response.AddMember("version", json(version), a);
        response.AddMember("updated", updated, a);
        response.AddMember("folder", json(install ? utils::string::path_to_utf8(*install) : std::string{}), a);
    }
}
