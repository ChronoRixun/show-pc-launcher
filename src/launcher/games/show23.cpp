#include "std_include.hpp"
#include "game.hpp"
#include "show23/play_session.hpp"
#include "show23/setup_run.hpp"

#include <brand.hpp>

namespace games
{
    namespace
    {
        constexpr std::array directory_names{"PS4", "CROSS", "FLUX", "FRONTEND"};
        constexpr std::array module_names{
            "libc.prx", "libSceFace.prx", "libSceFios2.prx", "libSceHand.prx", "libSceS3DConversion.prx"};
        constexpr ::show23::folder_reference base{{53'634'165'210, 2'522'885'828, 78'289'835, 93'674'489}, {{
            {1'374'546, "999d75729730fb63b9d751d9cbb74070ec69066263102b35416199b5212855a1"},
            {306'016, "93626fc102571a5e32a78337b336f7cfc251e75dcc94facbbaef0fc21f5c40d4"},
            {457'105, "6d65cc5efefc7cbb1eb3b162dfbcc88d28058ebd9e036a51781555df0f992d74"},
            {24'552, "934cbffd30c0579081cb47e6365b6178a599d944a810b599dd62705c961a43f2"},
            {352'641, "67412b11eefb06dc36cbd1935cca9545896c4a0567c2ed11d60a3e12c1ffcfb3"}
        }}};
        static_assert(directory_names.size() == base.directories.size());
        static_assert(module_names.size() == base.modules.size());
        constexpr ::show23::folder_reference patch{{26'535'887'124, 796'250'185, 40'251'784, 71'352'930}, {{
            {1'374'546, "f3b35e234b07148fca5811e3d0c890b8125639cc14e8d8783ba91c5d1c76fe42"},
            {306'016, "531a97fff1f229c1f1f066d62cbed88004fd98fcdef72162e0402c6fda045944"},
            {457'105, "031446b80a2c74665a552d4aa76b7549d52f6e38048ef42409c89613ca3c9a71"},
            {24'552, "9acbd9d0cc1047d00c2d3272bf5784cec1d05f52cdc67b592e64b1dcace2c2cb"},
            {352'641, "43a28ea85d5774352bfae2313aedd42d0263d82193d84bd8e0e79d65718735fb"}
        }}};
        // The disc roster reader, the manual commands, the card importer, the message table and the replies.
        constexpr std::array server_files{
            "roster_decode.py", "manual_mode.py", "card_import.py", "tables/ol-messages.csv", "replies/"};
    }

    constexpr game_descriptor show23{
        .key = "show23",
        .title_id = "CUSA35521",
        .display_name = "MLB The Show 23",
        .card_art = "show23-card.png",
        .banner_art = "show23-banner.png",
        .thumb_art = "show23-thumb.png",
        .content_id = "UP9000-CUSA35521_00-MLBTHESHOW23SHIP",
        .base = {"1.00", "01.00",
            {38'785'273, "78858c91ee74e69056c8000cb54d3451b2d738b9b9d3d89c006b704be3ec3aa1"}, base},
        .update = {"1.21", "01.21",
            {39'247'689, "ceb28e9b8e96e582214e785682f2d4f27dea0746edb4b4c6a36df62dc2bd9bec"}, patch},
        .playable_version = "1.00",
        .directory_names = directory_names,
        .module_names = module_names,
        .source_executable = "eboot.bin",
        .unpackers = {L"orbis-unpkg.exe", L"ps4-pkg-tool.exe"},
        .game_directory = R"(data\games\CUSA35521)",
        .record_file = "game.json",
        .ready_marker = R"(manifests\game-ready.txt)",
        .ready_text = "CUSA35521\n",
        .engine_cache = "data/engine-cache/CUSA35521",
        .import_cache = "data/import-cache",
        .activity_mutex = "show23-pc-local-server-activity",
        .setup_mutex = "show23-pc-game-setup",
        .runtime_repo = brand::runtime_repository,
        .engine_executable = brand::engine_executable,
        .preparer = brand::engine_preparer,
        .server_python = brand::server_python,
        .server_script = brand::server_script,
        .server_files = {server_files},
        .ports = {10000, 10080},
        .server_host = "127.0.0.1",
        .server_environment = {},
        .server_ignored_prefix = L"",
        .card_import = true,
        .unlock_all_cards = true,
        .mods = true,
        .manual_commands = true,
        .setup_packages = true,
        .versus = true,
        .code_prefix = "S23",
        .install_folder = ::show23::install_folder,
        .inspect = ::show23::inspect_game,
        .setup = ::show23::run_setup,
        .verify = ::show23::verify_recorded_game,
        .play = ::show23::run_play,
        .build_launch_plan = ::show23::build_launch_plan,
        .roster_saves = roster_save_layout{"savedata/1/CUSA35521"},
        .port = {"ChronoRixun"},
    };
}
