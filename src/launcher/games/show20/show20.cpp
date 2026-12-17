#include "std_include.hpp"
#include "show20.hpp"
#include "games/game.hpp"
#include "show23/input_paths.hpp"
#include "show23/setup_verification.hpp"

#include <utils/named_mutex.hpp>
#include <utils/properties.hpp>
#include <utils/string.hpp>

#include <format>
#include <mutex>

namespace show20
{
    namespace fs = std::filesystem;
    namespace
    {
        using namespace show23;
        constexpr auto install_property = "show20-install";

        setup_report refused(const char* id)
        {
            setup_report report;
            report.stages.front() = {stage_state::failed, {{id, finding_state::failed, {}}}};
            return report;
        }
    }

    std::optional<fs::path> install_folder()
    {
        const auto saved = utils::properties::load(install_property);
        if (!saved) return std::nullopt;
        const auto path = utils::string::utf8_to_path(*saved);
        return is_local_path(path) ? std::optional(path) : std::nullopt;
    }

    bool remember_install(const fs::path& install)
    {
        const auto properties = input_paths::inspect(utils::properties::get_appdata_path() / "user" / "properties.json", true);
        if (properties.error != input_paths::path_error::none || properties.directory || properties.links > 1) return false;
        const auto path = utils::string::path_to_utf8(install);
        utils::properties::store(install_property, path);
        return utils::properties::load(install_property) == path;
    }

    game_presence inspect(const fs::path& install)
    {
        return inspect_game(install, games::show20);
    }

    setup_report setup(const setup_request& request, const setup_options& given, const setup_progress& progress)
    {
        if (request.kind != source_kind::folder) return refused("check.selection");
        auto options = given;
        options.inputs.game = &games::show20;
        options.inputs.base = games::show20.base.executable;
        options.inputs.update = games::show20.update.executable;
        options.base = games::show20.base.folder;
        options.update = games::show20.update.folder;
        options.remember = remember_install;
        return run_setup(request, options, progress);
    }

    std::vector<finding> verify(const game_record& record, const std::function<bool()>& cancel)
    {
        return verify_recorded_game(record, games::show20, cancel);
    }

    play_result play(const play_request& request, const play_options& options)
    {
        // This launcher runs one Show 20 session at a time, so a held lock is another program's.
        utils::named_mutex activity(games::show20.activity_mutex);
        if (!activity.try_lock(options.activity_wait)) return {"busyOther"};
        std::unique_lock lock(activity, std::adopt_lock);
        return run_game_play(games::show20, request, options);
    }

    launch_plan build_launch_plan(const play_request& request, const launch_paths& paths)
    {
        std::vector<std::wstring> arguments{paths.boot.native(), L"--content-profile", paths.content.native(),
            L"--app0", paths.base.native(), L"--user", paths.user.native(), L"--timeout", L"0"};
        std::vector<environment_entry> environment{
            {L"BB_CONFIG", (paths.engine_profile / "bbport.ini").native()},
            {L"BB_INPUT_CONFIG", (paths.engine_profile / "input.ini").native()},
            {L"BB_USER_DIR", paths.user.native()},
            {L"BB_GPU_USER_DIR", paths.user.native()},
            {L"BB_SHOW20_CLAMP_CACHE", L"1"},
            {L"BB_SHOW20_COMPUTE_PIPE", L"1"},
            {L"BB_VBLANK_HZ", L"60"},
            {L"BB_READBACK_SMALL_BUFFERS", L"1"},
            {L"BB_READBACK_SMALL_GATE", L"1"},
            {L"BB_READBACK_SMALL_MAX", L"4096"},
            {L"BB_READBACK_TARGETS", L"256x512"},
            {L"BB_EXE", utils::string::convert(std::string(games::show20.source_executable))},
            {L"BB_LOADEXEC_FILE", (paths.logs / "loadexec.txt").native()},
            {L"BB_LOG_BUFFER", L"1"},
            {L"BB_WINDOW_SIZE", std::format(L"{}x{}", request.display_resolution.width, request.display_resolution.height)},
            {L"BB_FULLSCREEN", request.fullscreen ? L"1" : L"0"},
            {L"BB_USER_NAME", request.player_name.empty() ? L"Player" : utils::string::convert(request.player_name)},
            {L"TEMP", paths.logs.native()},
            {L"TMP", paths.logs.native()},
        };
        if (!request.offline_only)
        {
            environment.insert(environment.end(), {
                {L"BB_SHOW20_LOCAL", L"1"},
                {L"BB_SHOW20_PORT", std::to_wstring(paths.server_port ? paths.server_port : games::show20.ports.front())},
                {L"BB_SHOW20_PUBLIC_KEY", paths.certificate.native()},
                {L"BB_SHOW20_CONTENT_DIR", (paths.certificate.parent_path().parent_path() / "content").native()},
            });
        }
        // The player's own 1.08 update supplies its art while 1.00 runs (server --art-108 alongside).
        if (!request.offline_only && !request.art_overlay.empty())
            environment.push_back({L"BB_SHOW20_OVERLAY_DIR", request.art_overlay.native()});
        return {paths.executable, paths.executable.parent_path(), std::move(arguments), std::move(environment), L"BB_"};
    }

    std::vector<std::wstring> build_server_arguments(const play_request& request, const fs::path& server_data,
        std::uint16_t port, bool prepare)
    {
        std::vector<std::wstring> arguments{L"-B", L"-X", L"utf8", L"-u",
            (request.server.parent_path() / "launcher_server.py").native(),
            prepare ? L"generate-keys" : L"run", server_data.native()};
        if (!prepare)
            arguments.insert(arguments.end(), {L"--version", utils::string::convert(std::string(games::show20.playable_version)),
                L"--port", std::to_wstring(port), L"--profile", L"player", L"--collection", L"fresh",
                L"--starting-stubs", L"1000", L"--uniform", L"boston",
                L"--roster-source", (request.base / "FRONTEND" / "STATS").native()});
        if (!prepare && !request.art_overlay.empty()) arguments.emplace_back(L"--art-108");
        return arguments;
    }

    fs::path art_overlay_folder(const bool capable, const game_record& record, std::string& skipped)
    {
        skipped.clear();
        if (!record.update) return {};
        if (!capable)
        {
            skipped = "the installed runtime set has no 1.08 art support";
            return {};
        }
        if (record.base.version != games::show20.playable_version)
        {
            skipped = "the game does not run " + std::string(games::show20.playable_version);
            return {};
        }
        std::error_code error;
        if (!fs::is_directory(record.update->path / "PS4" / "LIVECONTENT", error))
        {
            skipped = "the 1.08 update folder no longer holds PS4\\LIVECONTENT";
            return {};
        }
        return record.update->path;
    }
}
