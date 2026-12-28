#include "std_include.hpp"
#include "game.hpp"
#include "show24/show24.hpp"
#include "show24/edition.hpp"

#include <utils/test_instance.hpp>

namespace games
{
    namespace
    {
        constexpr std::array directory_names{"PS4", "CROSS", "FLUX", "FRONTEND"};
        constexpr std::array module_names{
            "libc.prx", "libSceFace.prx", "libSceFios2.prx", "libSceHand.prx", "libSceS3DConversion.prx"};
        // The unpacked 01.00 base: folder sizes and the modules in sce_module.
        constexpr ::show23::folder_reference base{{62'275'130'761, 2'870'346'353, 93'706'657, 100'861'734}, {{
            {1'374'546, "bec3e7ebbd1ffd495157ccfe0c210af0d8d1200eee97cdb45efa791843ef0f01"},
            {304'656, "16f5e69654ae9047bbc25efc8dd9d7c926528741c7031a5b9d877248fd9bdafd"},
            {457'105, "6373c5721366054eb5faa9e0f3eb48ed66025d7a09e3d9b7369194aec9571052"},
            {23'864, "e320655c1588796d9d5a50b044594dc0cea9a1eb867affb298c4975348614c9f"},
            {352'641, "a57dd1e345d8a4a8586f1e6c470dc9e71cc995d0a72dd76775e48c104959b6d6"}
        }}};
        static_assert(directory_names.size() == base.directories.size());
        static_assert(module_names.size() == base.modules.size());
        // The unpacked 01.21 update carries no sce_module.
        constexpr ::show23::folder_reference patch{{42'711'257'050, 572'596'842, 39'143'931, 92'119'773}, {}, false};
        // The local server reads the message table of the build the game runs (tables/ol-messages-CUSA43942-0100.csv).
        constexpr std::array server_environment{server_variable{L"SHOW24_BUILD", L"0100"}};
        // What olserver.py reads at Play: the disc roster reader, the Showdown caption maker, the 01.00
        // message table, the replies and three content revisions (r21 is the active one; r19 and r7 hold
        // the earlier Conquest boards that saved runs continue on). The card importer is required
        // starting with the server part that supports both Cards controls.
        // The assembler records the set version in each installed part manifest. Show 24 sets from
        // 0.1.1 onward always carry the 0.1.1 server or newer.
        constexpr std::array server_files{"roster_decode.py", "showdown_covers.py", "card_import.py",
            "tables/ol-messages-CUSA43942-0100.csv", "replies/", "content/CUSA43942/r21/", "content/CUSA43942/r19/",
            "content/CUSA43942/r7/"};
    }

    bool show24_listed()
    {
#ifdef LAUNCHER_HIDE_SHOW24_TILE
        return utils::test_instance::active();
#else
        return true;
#endif
    }

    constexpr game_descriptor show24{
        .key = "show24",
        .title_id = "CUSA43942",
        .display_name = "MLB The Show 24",
        .card_art = "show24-card.png",
        .banner_art = "show23-banner.png",
        .thumb_art = "show24-thumb.png",
        .content_id = "UP9000-CUSA43942_00-MLBTHESHOW24SHIP",
        // The two builds the engine's local service supports (size and SHA-256 of eboot.bin).
        .base = {"1.00", "01.00",
            {45'843'193, "7f3bc0f8368e86a6bc2625639df60119f7e5442bd3859630693a362f3ea067d4"}, base},
        .update = {"1.21", "01.21",
            {46'209'529, "c5a832f65a4c4a2bc227a619538b00d7fd75ec13271e7b79b3e7274fb24f1000"}, patch},
        // The engine boots the base folder; 01.21 needs a merged base and update folder (not made yet).
        .playable_version = "1.00",
        .directory_names = directory_names,
        .module_names = module_names,
        .source_executable = "eboot.bin",
        .unpackers = {L"orbis-unpkg.exe", L"ps4-pkg-tool.exe"},
        .game_directory = R"(data\games\CUSA43942)",
        .record_file = "game.json",
        .ready_marker = R"(manifests\game-ready.txt)",
        .ready_text = "CUSA43942\n",
        .engine_cache = "data/engine-cache/CUSA43942",
        .import_cache = "data/import-cache",
        .activity_mutex = "show24-local-server-activity",
        .setup_mutex = "show24-game-setup",
        .runtime_repo = "ChronoRixun/show24-pc",
        .engine_executable = "bb-probe.exe",
        .preparer = "prepare.py",
        .server_python = "python/python.exe",
        .server_script = "olserver.py",
        .server_files = {server_files, "0.1.1"},
        .ports = {10000, 10080},
        .server_host = "127.0.0.24",
        .server_environment = server_environment,
        .server_ignored_prefix = L"SHOW24_",
        .card_import = true,
        .unlock_all_cards = true,
        .mods = true,
        .manual_commands = false,
        .setup_packages = false,
        .versus = false,
        .code_prefix = "",
        .install_folder = ::show24::install_folder,
        .inspect = ::show24::inspect,
        .setup = ::show24::setup,
        .verify = ::show24::verify,
        .play = ::show24::play,
        .build_launch_plan = ::show24::build_launch_plan,
        .roster_saves = roster_save_layout{"savedata/1/CUSA43942", true},
        .port = {"ChronoRixun", "mlb_pc", "victorgbd", "victorgbd/mlb_pc"},
    };

    bool show24intl_listed()
    {
#ifdef LAUNCHER_HIDE_SHOW24INTL_TILE
        return utils::test_instance::active();
#else
        return true;
#endif
    }

    // Same base and local service. Serialize setup with Show 24 while checking both roots,
    // and share its activity lock because the two servers bind the same address.
    constexpr game_descriptor show24intl = []
    {
        auto game = show24;
        game.key = "show24intl";
        game.display_name = "MLB The Show 24 International Classic";
        game.card_art = "show24intl-card.png";
        game.thumb_art = "show24intl-thumb.png";
        game.update.version = "";
        game.update.metadata_version = "";
        game.runtime_repo = "ChronoRixun/show24IC-pc";
        game.server_files.international_classic = true;
        game.card_import = game.unlock_all_cards = false;
        game.roster_saves.reset();
        game.install_folder = ::show24::edition::install_folder;
        game.inspect = ::show24::edition::inspect_game;
        game.setup = ::show24::edition::setup;
        game.verify = ::show24::edition::verify;
        game.play = ::show24::edition::play;
        game.build_launch_plan = ::show24::edition::build_launch_plan;
        return game;
    }();
}
