#include "std_include.hpp"
#include "match_commands.hpp"
#include "cef/cef_ui.hpp"
#include "games/game.hpp"
#include "games/show23/fingerprint.hpp"

#include <thread>

namespace commands::match_commands
{
    namespace
    {
        // The match data of one game, read on a worker: hashing content packs and asking the engine
        // for its capability take too long for the command thread.
        struct match_data
        {
            std::mutex mutex;
            bool busy{};
            std::optional<show23::fingerprint::result> latest;
            std::jthread worker;

            void start(const games::game_descriptor& game)
            {
                busy = true;
                try
                {
                    if (worker.joinable()) worker.join();
                    worker = std::jthread([this, &game]
                    {
                        show23::fingerprint::result result;
                        try
                        {
                            const auto install = game.install_folder();
                            result = install ? show23::fingerprint::compute_leased(*install) : show23::fingerprint::result{"setup"};
                        }
                        catch (...) { result = {"runtime"}; }
                        std::lock_guard done(mutex);
                        latest = std::move(result);
                        busy = false;
                    });
                }
                catch (...) { busy = false; }
            }
        };

        match_data& show23_data()
        {
            static match_data data;
            return data;
        }

        std::string string(const rapidjson::Value& value, const char* key)
        {
            if (!value.IsObject()) return {};
            const auto field = value.FindMember(key);
            if (field == value.MemberEnd() || !field->value.IsString()) return {};
            return {field->value.GetString(), field->value.GetStringLength()};
        }
    }

    void register_commands(cef::cef_ui& cef_ui)
    {
        // { game, refresh } -> { supported, busy, ready, problem, digest, text, versus, parts: [{ key, value, source }] }
        // Starts a fresh reading when asked to or when there is none; poll until busy is false.
        cef_ui.add_command("get-match-data", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            response.SetObject();
            auto& allocator = response.GetAllocator();
            if (string(value, "game") != games::show23.key)
            {
                response.AddMember("supported", false, allocator);
                return;
            }
            auto& data = show23_data();
            std::lock_guard lock(data.mutex);
            const auto refresh = value.IsObject() && value.HasMember("refresh") && value["refresh"].IsTrue();
            if (!data.busy && (refresh || !data.latest)) data.start(games::show23);
            if (data.latest) show23::fingerprint::write_json(*data.latest, response, allocator);
            else response.SetObject();
            response.AddMember("supported", true, allocator);
            response.AddMember("busy", data.busy, allocator);
        });
    }

    void stop_workers()
    {
        auto& data = show23_data();
        if (data.worker.joinable()) data.worker.join();
    }
}
