#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <rapidjson/document.h>

namespace cef { class cef_ui; }
namespace games { struct game_descriptor; }

namespace start_over { struct result; }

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
    void write_start_over(rapidjson::Document& response, const start_over::result& report);
    std::filesystem::path start_over_folder(std::string_view game);
    struct close_work
    {
        bool play{}, cards{}, setup{}, verify{}, preview_cards{}, reset{};
        explicit operator bool() const { return play || cards || setup || verify || preview_cards || reset; }
    };
    close_work active_close_work();
    void begin_shutdown();
    // A game tile's Play is still running or ending (its server may be saving a match result for up to
    // 75 seconds). The window stays open until it has ended.
    bool sessions_play_active();
    // Ends every server stop wait now (the player chose to close anyway).
    void cut_server_stops();
    bool restart_launcher(std::string& error);
    void stop_workers();
    void register_all_commands(cef::cef_ui& cef_ui);
}
