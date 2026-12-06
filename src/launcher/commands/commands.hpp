#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <rapidjson/document.h>

namespace cef { class cef_ui; }
namespace games { struct game_descriptor; }

namespace commands
{
    struct game_entry
    {
        const games::game_descriptor& descriptor;

        std::string get_game_key() const;
        std::optional<std::filesystem::path> get_install_path() const;
    };

    struct command_context
    {
        std::optional<game_entry> get_game_config_from_request(const rapidjson::Value& value) const;
        std::optional<game_entry> get_roster_game_from_request(const rapidjson::Value& value) const;
    };

    bool play_active();
    bool play_active_for(const std::string& game);
    bool card_import_active();
    struct close_work
    {
        bool play{}, cards{}, setup{}, verify{}, preview_cards{};
        explicit operator bool() const { return play || cards || setup || verify || preview_cards; }
    };
    close_work active_close_work();
    void begin_shutdown();
    bool restart_launcher(std::string& error);
    void stop_workers();
    void register_all_commands(cef::cef_ui& cef_ui);
}
