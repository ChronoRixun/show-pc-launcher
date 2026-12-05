#include "std_include.hpp"
#include "game.hpp"
#include "show20/show20.hpp"

#include <utils/test_instance.hpp>

namespace games
{
    namespace
    {
        constexpr std::array directory_names{"PS4", "FRONTEND", "SNDPS4"};
        constexpr std::array module_names{
            "libc.prx", "libSceFace.prx", "libSceFios2.prx", "libSceHand.prx", "libSceS3DConversion.prx"};
        // The unpacked 01.00 base: folder sizes and the modules in sce_module.
        constexpr ::show23::folder_reference base{{77'125'783'558, 51'201'446, 8'984'726'817}, {{
            {1'347'746, "489357decc6835e77bb5207e205372bc02546ffc4fc3458fe4f2fb540cb7b8f8"},
            {304'002, "d4e155111de3575381582fa1a5be6bcf5ef10dbc12aecc02d80ab0609b3b7ec3"},
            {465'625, "2ac88ee094e8b2695ae1646cb3a8033661e4982bc46b2594746bfb4891c14e05"},
            {24'322, "f9764c8c86c12265339fc54b41713cabab08b04cffe7899ade72269717bff001"},
            {353'738, "c2359a32767d73dc1d1ca7f1bb0316119f7d210417d9009256b0505dbbf18f1e"}
        }}};
        static_assert(directory_names.size() <= base.directories.size());
        static_assert(module_names.size() == base.modules.size());
        // The unpacked 01.08 update carries no sce_module.
        constexpr ::show23::folder_reference patch{{6'112'086'633, 44'786'488, 694'270'821}, {}, false};
        constexpr std::array server_files{"launcher_server.py", "cards.py", "collection_content.py", "conquest.py", "cpu.py", "dd.py",
            "exchanges.py", "moments.py", "moment_content.py", "pack_types.py", "progression.py", "protocol.py",
            "rosters.py", "shop.py", "showdown_entry.py", "vendor/Crypto/", "card_import.py"};
    }

    bool show20_listed()
    {
#ifdef LAUNCHER_HIDE_SHOW20_TILE
        return utils::test_instance::active();
#else
        return true;
#endif
    }

    constexpr game_descriptor show20{
        .key = "show20",
        .title_id = "CUSA17357",
        .display_name = "MLB The Show 20",
        .card_art = "show20-card.png",
        .banner_art = "show23-banner.png",
        .thumb_art = "show20-thumb.png",
        .content_id = "UP9000-CUSA17357_00-MLBTHESHOW20SHIP",
        // The two builds the engine's local service supports (size and SHA-256 of eboot.bin).
        .base = {"1.00", "01.00",
            {32'345'058, "ee76d99e1840575e262127ece75eba82e09ad375ee67256821c2c71bfaf8d38d"}, base},
        .update = {"1.08", "01.08",
            {32'496'978, "2dfbe80789c15948b0369ea17e6cdbf55999c93fbe444dfb7dbac80163733aca"}, patch},
        // Play prepares the base build. Running 01.08 also needs the update layer and its own server profile.
        .playable_version = "1.00",
        .directory_names = directory_names,
        .module_names = module_names,
        .source_executable = "eboot.bin",
        .unpackers = {L"orbis-unpkg.exe", L"ps4-pkg-tool.exe"},
        .game_directory = R"(data\games\CUSA17357)",
        .record_file = "game.json",
        .ready_marker = R"(manifests\game-ready.txt)",
        .ready_text = "CUSA17357\n",
        .engine_cache = "data/engine-cache/CUSA17357",
        .import_cache = "data/import-cache",
        .activity_mutex = "show20-local-server-activity",
        .setup_mutex = "show20-game-setup",
        .runtime_repo = "ChronoRixun/show20-pc",
        .engine_executable = "bb-probe.exe",
        .preparer = "prepare.py",
        .server_python = "python/python.exe",
        .server_script = "server.py",
        .server_files = {server_files, "0.1.1"},
        .ports = {10200, 0},
        .server_host = "127.0.0.1",
        .server_environment = {},
        .server_ignored_prefix = nullptr,
        .card_import = true,
        .unlock_all_cards = false,
        .mods = false,
        .manual_commands = false,
        .setup_packages = false,
        .versus = false,
        .code_prefix = "",
        .install_folder = ::show20::install_folder,
        .inspect = ::show20::inspect,
        .setup = ::show20::setup,
        .verify = ::show20::verify,
        .play = ::show20::play,
        .build_launch_plan = ::show20::build_launch_plan,
        .server_credentials = "keys/trust-public.pem",
        .build_server_arguments = ::show20::build_server_arguments,
    };
}
