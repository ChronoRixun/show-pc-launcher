#include "std_include.hpp"
#include "game.hpp"
#include "offline_game.hpp"

#include <utils/test_instance.hpp>

namespace games
{
    namespace
    {
        using callbacks = ::show23::offline_game<show21>;
        constexpr std::array module_names{
            "libc.prx", "libSceFace.prx", "libSceFios2.prx", "libSceHand.prx", "libSceS3DConversion.prx"};
        constexpr ::show23::folder_reference base{{}, {{
            {1'328'754, "0b0cd7be2ac6715ecc59d71ce191bf42d30e6aa38e9f979c61a7fb650536318d"},
            {302'552, "09176f63d3eee9398ed32a470c77f570c4fecf304f46dce9c09331f5a07c0ce5"},
            {457'073, "4f1901ad9f68bd5b9783d047796a6d60a1e28bc01f31f6f87bd8a2a31bfbe703"},
            {24'344, "c60cc63b79bd08611e587307373cdc8da3355cf3c73c84e2340933b0810bf937"},
            {352'689, "4eae467c012126d46f2fb9c749868f30db2f2e5c98ed82e41d05663aa3d4460f"}
        }}, true, {
            {"MLB\xC2\xAE The Show\xE2\x84\xA2 21", 0x20800002},
            {10'759'439, "c507e17ef32dbaf66820c5cbf793f912be468850a992e8bed953f452abcccd84"},
            54'255, 89'466'126'814
        }};
        // The modules, content, replies and message tables of the server that runs beside the game.
        constexpr std::array service_files{"card_import.py", "card_link.py", "manual_mode.py", "progress_file.py",
            "pvp_match.py", "roster_decode.py", "content/CUSA25016/", "replies/", "tables/"};

        // Show 23's arguments, after Python's own. UTF-8: the server prints its folders, and a name outside
        // the Windows language would end it.
        std::vector<std::wstring> service_arguments(const ::show23::play_request& request, const std::filesystem::path&,
                                                    std::uint16_t, const bool prepare)
        {
            return {L"-B", L"-X", L"utf8", L"-u", request.server.native(), prepare ? L"gen-certs" : L"run", L"--install", request.install.native()};
        }

        ::show23::launch_plan service_plan(const ::show23::play_request& request, const ::show23::launch_paths& paths)
        {
            auto plan = callbacks::build_launch_plan(request, paths);
            plan.arguments.insert(plan.arguments.end(), {L"--show21-local-ca", paths.certificate.native()});
            return plan;
        }
    }

    bool show21_listed()
    {
#ifdef LAUNCHER_HIDE_SHOW21_TILE
        return utils::test_instance::active();
#else
        return true;
#endif
    }

    constexpr game_descriptor show21{
        .key = "show21",
        .title_id = "CUSA25016",
        .display_name = "MLB The Show 21",
        .card_art = "show21-card.png",
        .banner_art = "show23-banner.png",
        .thumb_art = "show21-thumb.png",
        .content_id = "UP9000-CUSA25016_00-MLBTHESHOW21SHIP",
        .base = {"1.00", "01.00",
            {35'551'414, "9ffac9b25df0cf0674fcbfa5ef7aacc82efef252d4efd0561be21c1eb0bd7661"}, base},
        .update = {"", "", {}, base},
        .playable_version = "1.00",
        .directory_names = {},
        .module_names = module_names,
        .source_executable = "eboot.bin",
        .unpackers = {},
        .game_directory = R"(data\games\CUSA25016)",
        .record_file = "game.json",
        .ready_marker = R"(manifests\game-ready.txt)",
        .ready_text = "CUSA25016\n",
        .engine_cache = "data/engine-cache/CUSA25016",
        .import_cache = "data/import-cache",
        .activity_mutex = "show21-local-server-activity",
        .setup_mutex = "show21-game-setup",
        .runtime_repo = "ChronoRixun/show21-pc",
        .engine_executable = "bb-probe.exe",
        .preparer = "prepare.py",
        .server_python = "python/python.exe",
        .server_script = "server.py",
        .server_files = {::show20::server_files, "0.1.1"},
        .ports = {},
        .server_host = "127.0.0.1",
        .server_environment = {},
        .server_ignored_prefix = nullptr,
        // Only the server with Diamond Dynasty has the importer (show23::cards_available).
        .card_import = true,
        .card_script = "olserver.py",
        .card_pictures = false,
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
        .service_shape = &show21_service,
        .port = {"ChronoRixun"},
    };

    constexpr game_descriptor show21_service = []
    {
        auto game = show21;
        game.service_shape = nullptr;
        game.server_script = "olserver.py";
        game.server_files = server_requirements(service_files, "0.1.1"); // with a minimum, the importer has to be there
        game.ports = {10000, 10080};
        // The test switches of the server and its card importer, and engine settings: none is for a player.
        game.server_ignored_prefix = L"OLSERVER_;SHAD_;SHOW23_;CARD_IMPORT_;BB_";
        game.build_server_arguments = service_arguments;
        game.build_launch_plan = service_plan;
        return game;
    }();
}
