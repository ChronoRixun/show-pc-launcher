#include "std_include.hpp"
#include <brand.hpp>
#include "versioned_start.hpp"
#include "ui_commands.hpp"
#include "outside_commands.hpp"
#include "show26_preview.hpp"
#include "games/show26.hpp"
#include "cef/cef_ui.hpp"

#include "folder_actions.hpp"
#include "portable_data.hpp"

#include <utils/com.hpp>
#include <utils/flags.hpp>
#include <utils/nt.hpp>
#include <utils/properties.hpp>
#include <utils/property_keys.hpp>
#include <utils/test_instance.hpp>

namespace commands::ui_commands
{
    namespace
    {
        // Work that a restart or a change of the data location would cut short or leave behind.
        bool restart_blocked()
        {
            return commands::play_active() || commands::card_import_active() || show26_preview::busy() || outside_commands::busy();
        }

        void open_directory(const show23::input_paths::location& directory)
        {
            if (!directory.directory || directory.error != show23::input_paths::path_error::none) return;
            // A trailing separator keeps Wine from probing for a same-named executable.
            auto path = directory.path.wstring();
            if (!path.ends_with(L'\\')) path += L'\\';
            const auto result = ShellExecuteW(nullptr, L"explore", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            if (reinterpret_cast<INT_PTR>(result) <= 32 && utils::nt::is_wine_environment())
                ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
    }

    void register_commands(cef::cef_ui& cef_ui, command_context& ctx)
    {
        cef_ui.add_command("browse-folder", [&cef_ui](const auto&, rapidjson::Document& response)
        {
            response.SetNull();
            if (utils::test_instance::active()) return;

            try
            {
                std::string folder;
                if (utils::com::select_folder(folder))
                {
                    response.SetString(folder, response.GetAllocator());
                }
            }
            catch (const std::exception& e)
            {
                printf("browse-folder failed: %s\n", e.what());
                if (utils::nt::is_wine_environment())
                {
                    cef_ui.show_message_box("Browse Failed", "Folder browser is not available under Wine. Please paste the game path manually.");
                }
            }
        });

        cef_ui.add_command("open-folder", [&ctx](const rapidjson::Value& value, rapidjson::Document& response)
        {
            response.SetBool(false);
            if (!value.IsObject() || value.HasMember("path")) return;
            if (value.HasMember("kind") && value["kind"].IsString() &&
                std::string_view(value["kind"].GetString(), value["kind"].GetStringLength()) == "start-over")
            {
                const auto game = value.FindMember("game");
                if (game == value.MemberEnd() || !game->value.IsString()) return;
                const auto folder = commands::start_over_folder({game->value.GetString(), game->value.GetStringLength()});
                if (folder.empty()) return;
                const auto directory = show23::input_paths::inspect(folder);
                if (!directory.directory || directory.error != show23::input_paths::path_error::none) return;
                if (!utils::test_instance::active()) open_directory(directory);
                response.SetBool(true);
                return;
            }
            std::optional<std::string_view> name;
            if (const auto member = value.FindMember("name"); member != value.MemberEnd())
            {
                if (!member->value.IsString()) return;
                name.emplace(member->value.GetString(), member->value.GetStringLength());
            }
            std::optional<std::filesystem::path> install;
            const auto game = value.FindMember("game");
            const bool is_show26 = game != value.MemberEnd() && game->value.IsString() &&
                std::string_view(game->value.GetString(), game->value.GetStringLength()) == show26::key;
            if (is_show26)
            {
                const auto location = show26_preview::mods_place();
                if (location.installed) install = location.install;
            }
            else if (const auto config = ctx.get_game_config_from_request(value)) install = config->get_install_path();
            if (!install) return;
            const auto directory = folder_actions::mod_folder(*install, name);
            if (!directory.directory) return;
            if (!utils::test_instance::active()) open_directory(directory);
            response.SetBool(true);
        });

        cef_ui.add_command("open-logs", [](const auto&, auto&)
        {
            if (utils::test_instance::active()) return;
            open_directory(show23::input_paths::inspect(utils::properties::get_appdata_path() / "data" / "logs"));
        });

        cef_ui.add_command("close", [&cef_ui](const auto& request, rapidjson::Document& response)
        {
            const auto flag = [&](const char* name)
            {
                return request.IsObject() && request.HasMember(name) && request[name].IsTrue();
            };
            const auto work = commands::active_close_work();
            if (work && !flag("confirmed"))
            {
                cef_ui.execute_javascript("window.requestLauncherClose?.()");
                return;
            }
            if (work.reset) return;
            commands::begin_shutdown();
            if (flag("force")) commands::cut_server_stops();
            else if (commands::sessions_play_active())
            {
                // Play is ending (a server may be saving a match result): the window stays open, and the
                // page closes the launcher once Play has ended.
                response.SetObject();
                response.AddMember("pending", true, response.GetAllocator());
                return;
            }
            // Mark closing first so the teardown resize doesn't overwrite the saved placement.
            if (auto* const window = cef_ui.get_window())
            {
                SetPropA(window, brand::prop_closing, reinterpret_cast<HANDLE>(1));
            }
            cef_ui.close_browser();
        });

        cef_ui.add_command("minimize", [&cef_ui](const auto&, auto&)
        {
            if (const auto window = cef_ui.get_window()) ShowWindow(window, SW_MINIMIZE);
        });

        // Before a question: in a minimized window nobody would see it. A window on the screen stays as it is.
        cef_ui.add_command("restore-minimized", [&cef_ui](const auto&, auto&)
        {
            auto* const window = cef_ui.get_window();
            if (utils::test_instance::active() || !window || !IsIconic(window)) return;
            ShowWindow(window, SW_RESTORE);
            SetForegroundWindow(window);
        });

        cef_ui.add_command("toggle-maximize", [&cef_ui](const auto&, auto&)
        {
            auto* const window = cef_ui.get_window();
            if (!window) return;
            ShowWindow(window, IsZoomed(window) ? SW_RESTORE : SW_MAXIMIZE);
        });

        cef_ui.add_command("is-maximized", [&cef_ui](const auto&, rapidjson::Document& response)
        {
            response.SetBool(IsZoomed(cef_ui.get_window()) != FALSE);
        });

        cef_ui.add_command("show", [&cef_ui](const auto&, auto&)
        {
            if (utils::test_instance::active()) return;
            auto* const window = cef_ui.get_window();
            if (!window) return;

            const bool start_maximized = RemovePropA(window, brand::prop_start_maximized) != nullptr;
            // Preserve the window's current state. SW_SHOWDEFAULT would un-maximize a
            // window that was restored maximized on launch, and clobber the saved flag.
            if (IsIconic(window))
            {
                ShowWindow(window, SW_RESTORE);
            }
            else if (start_maximized || IsZoomed(window))
            {
                ShowWindow(window, SW_SHOWMAXIMIZED);
            }
            else
            {
                ShowWindow(window, SW_SHOWNORMAL);
            }

            SetForegroundWindow(window);

            PostMessageA(window, WM_DELAYEDDPICHANGE, 0, 0);

        });

        // Copies the live data folder to the other root, skipping self-rebuilding caches, then
        // flips the marker and restarts. Property values ride along, so "desired" travels with the data.
        cef_ui.add_command("switch-portable", [&cef_ui](const rapidjson::Value& request, rapidjson::Document& response)
        {
            response.SetObject();
            auto& allocator = response.GetAllocator();
            const auto set_error = [&](const char* code)
            {
                response.AddMember("success", false, allocator);
                response.AddMember("error", rapidjson::StringRef(code), allocator);
            };

            if (restart_blocked()) { set_error("busy"); return; }
            if (utils::test_instance::active()) { set_error("test-instance"); return; }
            const bool to_portable = request.IsObject() && request.HasMember("portable") &&
                                     request["portable"].IsBool() && request["portable"].GetBool();
            if (to_portable == utils::properties::is_portable())
            {
                set_error("no-change");
                return;
            }

            try
            {
                const auto src = utils::properties::get_appdata_path();
                const auto dst = to_portable ? utils::properties::get_portable_root() : utils::properties::get_local_root();
                const auto versioned = static_cast<bool>(versioned_start::layout());
                if (const auto error = commands::switch_data_root(src, dst, to_portable, versioned))
                {
                    set_error(error);
                    return;
                }
            }
            catch (const std::exception& e)
            {
                printf("switch-portable failed: %s\n", e.what());
                set_error("copy-failed");
                return;
            }

            response.AddMember("success", true, allocator);
            // Preserve command-line offline mode when changing the data location.
            if (versioned_start::request_restart()) cef_ui.close_browser();
            else
            {
                utils::nt::relaunch_self(utils::flags::has_flag("offline") ? "-offline" : "");
                utils::nt::terminate();
            }
        });

        // Fresh process with no flags; the stored offline toggle decides the new mode.
        cef_ui.add_command("relaunch", [&cef_ui](const auto&, rapidjson::Document& response)
        {
            if (utils::test_instance::active()) { response.SetBool(false); return; }
            if (restart_blocked()) { response.SetBool(false); return; }
            response.SetBool(true);
            if (versioned_start::request_restart()) cef_ui.close_browser();
            else
            {
                utils::nt::relaunch_self("");
                utils::nt::terminate();
            }
        });

        cef_ui.add_command("relaunch-online", [&cef_ui](const auto&, rapidjson::Document& response)
        {
            if (utils::test_instance::active()) { response.SetBool(false); return; }
            if (restart_blocked()) { response.SetBool(false); return; }
            response.SetBool(true);
            utils::properties::store(property_keys::OFFLINE_MODE, "false");
            if (versioned_start::layout())
            {
                if (!utils::flags::has_flag("offline")) versioned_start::request_restart();
                else if (!versioned_start::hand_over(true)) { response.SetBool(false); return; }
                cef_ui.close_browser();
            }
            else
            {
                utils::nt::relaunch_self(""); // empty args drops -offline
                utils::nt::terminate();
            }
        });

    }
}
