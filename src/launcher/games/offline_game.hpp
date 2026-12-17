#pragma once

#include "show20/show20.hpp"
#include "show20/server_files.hpp"
#include "show23/input_paths.hpp"
#include "show23/setup_verification.hpp"

#include <utils/named_mutex.hpp>
#include <utils/properties.hpp>
#include <utils/string.hpp>
#include <utils/test_instance.hpp>
#include <mutex>

namespace show23
{
    template<const games::game_descriptor& Game>
    struct offline_game
    {
        static std::optional<fs::path> install_folder()
        {
            const auto saved = utils::properties::load(std::string(Game.key) + "-install");
            if (!saved) return std::nullopt;
            const auto path = utils::string::utf8_to_path(*saved);
            return is_local_path(path) ? std::optional(path) : std::nullopt;
        }

        static bool remember_install(const fs::path& install)
        {
            const auto properties = input_paths::inspect(utils::properties::get_appdata_path() / "user" / "properties.json", true);
            if (properties.error != input_paths::path_error::none || properties.directory || properties.links > 1) return false;
            const auto path = utils::string::path_to_utf8(install);
            utils::properties::store(std::string(Game.key) + "-install", path);
            return utils::properties::load(std::string(Game.key) + "-install") == path;
        }

        static game_presence inspect(const fs::path& install)
        {
            return inspect_game(install, Game);
        }

        static void references(executable_reference& executable, folder_reference& folder)
        {
            executable = Game.base.executable;
            folder = Game.base.folder;
#ifdef LAUNCHER_UPDATE_FIXTURE
            // The isolated feature check writes "abc" for each binary and a four-field synthetic SFO.
            wchar_t enabled[2]{};
            if (utils::test_instance::active() &&
                GetEnvironmentVariableW(L"LAUNCHER_FIXTURE_OFFLINE_BASE", enabled, 2) == 1 && enabled[0] == L'1')
            {
                executable = {3, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"};
                folder.modules.fill(executable);
                const auto metadata = &Game == &games::show21
                    ? executable_reference{177, "6941cbea8d373b260d78a98ab5be9b1e74c7f0458600b6c340dcd170b9acfe16"}
                    : executable_reference{177, "6e67edb0af201f8fdf22a0a678de0bd8786d71c7dc4257fca8d28dc8fcd995f7"};
                folder.required = {metadata, executable, 7, 21};
            }
#endif
        }

        static setup_report setup(const setup_request& request, const setup_options& given, const setup_progress& progress)
        {
            if (request.kind != source_kind::folder || request.update)
            {
                setup_report report;
                report.stages.front() = {stage_state::failed, {{"check.selection", finding_state::failed, {}}}};
                return report;
            }
            auto options = given;
            options.inputs.game = &Game;
            references(options.inputs.base, options.base);
            options.remember = remember_install;
            return run_setup(request, options, progress);
        }

        static std::vector<finding> verify(const game_record& record, const std::function<bool()>& cancel)
        {
            executable_reference executable{};
            folder_reference folder{};
            references(executable, folder);
            std::vector<finding> findings;
            verify_folder(record.base.path, false, executable, folder, findings, Game, cancel);
            return findings;
        }

        static play_result play(const play_request& request, const play_options& options)
        {
            if (!request.offline_only) return {"offlineRequired"};
            utils::named_mutex activity(Game.activity_mutex);
            if (!activity.try_lock(options.activity_wait)) return {"busyOther"};
            std::unique_lock lock(activity, std::adopt_lock);
            return run_game_play(Game, request, options);
        }

        static launch_plan build_launch_plan(const play_request& given, const launch_paths& paths)
        {
            auto request = given;
            request.offline_only = true;
            return show20::build_launch_plan(request, paths);
        }
    };
}
