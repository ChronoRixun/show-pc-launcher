#include "std_include.hpp"
#include "game.hpp"
#include "offline_game.hpp"

#include <utils/test_instance.hpp>

namespace games
{
    namespace
    {
        using callbacks = ::show23::offline_game<show22>;
        constexpr std::array module_names{
            "libc.prx", "libSceFace.prx", "libSceFios2.prx", "libSceHand.prx", "libSceS3DConversion.prx"};
        constexpr ::show23::folder_reference base{{}, {{
            {1'332'418, "1279728db5b99f861d5f351e6f67096804fafcd8d7072ab32cee27923bdf6a8e"},
            {301'320, "722d9d45301a20fcadf0186f70647c252a34816f39144e2f8973861b63f0b3dd"},
            {459'617, "6e4d3e4bb130a7ecc7214e338b872525c67b9e9003f020687278e377cbb187a0"},
            {24'392, "114a12f338591ac205ae55ca69a6d8e63b79a2264660e9dec5bef85adc9432ac"},
            {353'921, "a04d9da52c9d0da80ea7bdd555e3db171674caf652a2a3252f4235bb919fe596"}
        }}, true, {
            {2'028, "e978d663428dc46a6a648e96e78cc5809bf0f966b26f567513ca6ca7eaf42574"},
            {10'442'783, "93b1dca4c42649ad4441548589774e267ee4604e49db8b1bc1958ae56913998f"},
            60'545, 48'290'360'373
        }};
    }

    bool show22_listed()
    {
#ifdef LAUNCHER_HIDE_SHOW22_TILE
        return utils::test_instance::active();
#else
        return true;
#endif
    }

    constexpr game_descriptor show22{
        .key = "show22",
        .title_id = "CUSA29733",
        .display_name = "MLB The Show 22",
        .card_art = "show22-card.png",
        .banner_art = "show23-banner.png",
        .thumb_art = "show22-thumb.png",
        .content_id = "UP9000-CUSA29733_00-MLBTHESHOW22SHIP",
        .base = {"1.00", "01.00",
            {38'000'697, "e12d9c755385948776b5c7af88852a9b9fdd356a94a461c7b8332258be3ffeae"}, base},
        .update = {"", "", {}, base},
        .playable_version = "1.00",
        .directory_names = {},
        .module_names = module_names,
        .source_executable = "eboot.bin",
        .unpackers = {},
        .game_directory = R"(data\games\CUSA29733)",
        .record_file = "game.json",
        .ready_marker = R"(manifests\game-ready.txt)",
        .ready_text = "CUSA29733\n",
        .engine_cache = "data/engine-cache/CUSA29733",
        .import_cache = "data/import-cache/CUSA29733",
        .activity_mutex = "show22-local-server-activity",
        .setup_mutex = "show22-game-setup",
        .runtime_repo = "ChronoRixun/show22-pc",
        .engine_executable = "bb-probe.exe",
        .preparer = "prepare.py",
        .server_python = "python/python.exe",
        .server_script = "server.py",
        .server_files = {::show20::server_files, "0.1.1"},
        .ports = {},
        .server_host = "127.0.0.1",
        .server_environment = {},
        .server_ignored_prefix = nullptr,
        .card_import = false,
        .unlock_all_cards = false,
        .mods = false,
        .manual_commands = false,
        .setup_packages = false,
        .versus = false,
        .code_prefix = "",
        .install_folder = callbacks::install_folder,
        .inspect = callbacks::inspect,
        .setup = callbacks::setup,
        .verify = callbacks::verify,
        .play = callbacks::play,
        .build_launch_plan = callbacks::build_launch_plan,
    };
}
