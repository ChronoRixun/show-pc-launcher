#include "std_include.hpp"
#include "test.hpp"
#include "commands/game_status.hpp"
#include "games/dry_run.hpp"
#include "show23/play_session.hpp"

#include <rapidjson/writer.h>
#include <utils/finally.hpp>
#include <utils/property_keys.hpp>
#include <versions/records.hpp>

// Byte formats as written by show23-pc 0.2.8. Only the record prefix and launcher file names
// differ: they come from brand.hpp (show-pc).

namespace
{
    constexpr auto digest_a = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    constexpr auto digest_b = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";

    std::string json_text(const rapidjson::Document& json)
    {
        rapidjson::StringBuffer bytes;
        rapidjson::Writer writer(bytes);
        json.Accept(writer);
        return bytes.GetString();
    }
}

TEST(game_record_matches_028)
{
    const show23::game_record record{
        {LR"(C:\Fixture\Base)", "1.00", 42, digest_a, {1, 2, 3, 4}},
        show23::game_folder{LR"(C:\Fixture\Update)", "1.21", 43, digest_b, {5, 6, 7, 8}},
        "2026-01-02T03:04:05Z", false};
    CHECK(show23::encode_game(record) ==
        R"({"schema":1,"title_id":"CUSA35521","mode":"in_place","base":{"path":"C:\\Fixture\\Base","version":"1.00","executable":{"sha256":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa","size":42},"directory_bytes":{"PS4":1,"CROSS":2,"FLUX":3,"FRONTEND":4}},"update":{"path":"C:\\Fixture\\Update","version":"1.21","executable":{"sha256":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","size":43},"directory_bytes":{"PS4":5,"CROSS":6,"FLUX":7,"FRONTEND":8}},"created_utc":"2026-01-02T03:04:05Z"})" "\n");
    auto installed = record;
    installed.installed = true;
    installed.update.reset();
    CHECK(show23::encode_game(installed) ==
        R"({"schema":1,"title_id":"CUSA35521","mode":"installed","base":{"path":"C:\\Fixture\\Base","version":"1.00","executable":{"sha256":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa","size":42},"directory_bytes":{"PS4":1,"CROSS":2,"FLUX":3,"FRONTEND":4}},"created_utc":"2026-01-02T03:04:05Z"})" "\n");
}

TEST(version_inventory_matches_028)
{
    const versions::inventory value{"0.2.8", "stable", 1, {{"show-pc-launcher.exe", digest_a, 42}}, {}};
    CHECK(versions::encode(value) == "show-pc version 1\nversion 0.2.8\nchannel stable\nbootstrap 1\n"
        "file aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa 42 show-pc-launcher.exe\n"
        "end dcc4ab4efea7e08858a1b3023a57837c1696127cacaa2426af8c164a6da64ea6\n");
}

TEST(version_pointer_and_request_match_028)
{
    const versions::pointer pointer{"0.2.8", "", "0.2.9-beta.1", 1, "0123456789abcdef",
        {{"0.2.7", digest_a, "damaged:ui/main.html"}}};
    CHECK(versions::encode(pointer) == "show-pc pointer 1\ncurrent 0.2.8\nprevious -\ntrial 0.2.9-beta.1\n"
        "starts 1\nlast-request 0123456789abcdef\n"
        "failed 0.2.7 aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa damaged:ui/main.html\n"
        "end 93cc67a70fb52593b019ff10d8769430c4cbd3b0ae8f317ab0d695d3faaf0724\n");
    const versions::request request{"0123456789abcdef", "0.2.9-beta.1", "retry"};
    CHECK(versions::encode(request) == "show-pc request 1\nid 0123456789abcdef\ntrial 0.2.9-beta.1\nreason retry\n"
        "end 391c26f4071ecaa5cf16656aa23261f5c64bcad313e4e431e7b7785deb56640f\n");
}

TEST(version_notice_and_channel_match_028)
{
    CHECK(versions::encode_notices(0) == "show-pc notice 1\n");
    CHECK(versions::encode_notices(31) ==
        "show-pc notice 1\nrebuilt\ninvalid-request\nignored-older\ncounter-write\nfallback-write\n");
    const auto root = versions::fs::temp_directory_path() / ("channel-golden-" + versions::request_id());
    if (!versions::fs::create_directory(root)) throw std::runtime_error("Could not create test directory.");
    const auto cleanup = utils::finally([&] { std::error_code error; versions::fs::remove_all(root, error); });
    CHECK(versions::write_channel(root, versions::update_channel::stable));
    CHECK(versions::read_record(root / "channel.txt") == "show-pc channel 1\nstable\n");
    CHECK(versions::write_channel(root, versions::update_channel::beta));
    CHECK(versions::read_record(root / "channel.txt") == "show-pc channel 1\nbeta\n");
}

TEST(version_confirmations_match_028)
{
    const auto root = versions::fs::temp_directory_path() / ("confirmation-golden-" + versions::request_id());
    if (!versions::fs::create_directory(root)) throw std::runtime_error("Could not create test directory.");
    const auto cleanup = utils::finally([&] { std::error_code error; versions::fs::remove_all(root, error); });
    const auto path = root / "confirmed" / "0.2.8.txt";
    CHECK(versions::write_confirmation(root, "0.2.8", digest_a));
    CHECK(versions::read_record(path) == "show-pc confirmed 1\nfolder 0.2.8\n"
        "inventory aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n"
        "end 1856bda130e920d7fa441d770ae93c11a5a5f4f5869d50979ba5c5a5423947b9\n");
    CHECK(versions::detail::persist_confirmation(root, "0.2.8",
        {digest_a, {{"show-pc-launcher.exe", 42, 10, 11, 12, 13}}, 123}));
    CHECK(versions::read_record(path) == "show-pc confirmed 2\nfolder 0.2.8\n"
        "inventory aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n"
        "confirmed-at 123\nfile 42 10 11 12 13 show-pc-launcher.exe\n"
        "end 434c09f5ed16084cf5a37a24afba5982c09a145a912927ff7a8f9c159f6d8da0\n");
}

TEST(property_keys_match_028)
{
    using namespace property_keys;
    constexpr std::array<std::string_view, 13> keys{
        SHORTCUT_CREATED, START_MENU_SHORTCUT_CREATED, AUTO_SHORTCUTS, OFFLINE_MODE, UPDATE_CHANNEL, LANGUAGE,
        UNPACKER, UNPACKER_CONSENT, PLAYER_NAME, CARDS_OFFERED, RESOLUTION, FULLSCREEN, INSTALL};
    constexpr std::array<std::string_view, 13> expected{
        "launcher-shortcut-created", "launcher-start-menu-shortcut-created", "launcher-auto-shortcuts",
        "launcher-offline-mode", "launcher-update-channel", "launcher-language", "show23-unpacker",
        "show23-unpacker-consent", "show23-player-name", "show23-cards-offered", "show23-resolution",
        "show23-fullscreen", "show23-install"};
    CHECK(keys == expected);
}

TEST(play_engine_launch_plan_matches_028)
{
    const show23::fs::path install = LR"(C:\Fixture Install)";
    const show23::fs::path engine = install / LR"(runtime\0.2.8\emulator)";
    const show23::fs::path base = LR"(C:\Fixture Base)";
    const show23::play_request request{install, base, {}, {}, engine, true, "Local Player", {"720p", 1280, 720}, "0.2.8"};
    const show23::launch_paths paths{
        LR"(C:\Fixture Install\runtime\0.2.8\emulator\bb-probe.exe)",
        LR"(C:\Fixture Install\data\engine-cache\CUSA35521\fixture\boot-linked.bin)",
        LR"(C:\Fixture Install\data\engine-cache\CUSA35521\fixture\content.bin)", base,
        LR"(C:\Fixture Install\data\profiles\default\engine)",
        LR"(C:\Fixture Install\data\profiles\default\engine\user)",
        LR"(C:\Fixture Install\data\profiles\default\server\ca.pem)", LR"(C:\Fixture Install\data\logs)"};
    const auto plan = show23::build_launch_plan(request, paths);
    CHECK(plan.executable.native() == LR"(C:\Fixture Install\runtime\0.2.8\emulator\bb-probe.exe)");
    CHECK(plan.directory.native() == LR"(C:\Fixture Install\runtime\0.2.8\emulator)");
    const std::vector<std::wstring> args{
        LR"(C:\Fixture Install\data\engine-cache\CUSA35521\fixture\boot-linked.bin)", L"--content-profile",
        LR"(C:\Fixture Install\data\engine-cache\CUSA35521\fixture\content.bin)", L"--app0", LR"(C:\Fixture Base)",
        L"--user", LR"(C:\Fixture Install\data\profiles\default\engine\user)", L"--timeout", L"0",
        L"--show23-local-ca", LR"(C:\Fixture Install\data\profiles\default\server\ca.pem)"};
    CHECK(plan.arguments == args);
    const std::vector<show23::environment_entry> expected{
        {L"BB_CONFIG", LR"(C:\Fixture Install\data\profiles\default\engine\bbport.ini)"},
        {L"BB_INPUT_CONFIG", LR"(C:\Fixture Install\data\profiles\default\engine\input.ini)"},
        {L"BB_GPU_USER_DIR", LR"(C:\Fixture Install\data\profiles\default\engine\user)"},
        {L"BB_VBLANK_HZ", L"0"}, {L"BB_FPS_LIMIT", L"120"}, {L"BB_PRESENT_MODE", L"Mailbox"},
        {L"BB_READBACK_SMALL_BUFFERS", L"1"}, {L"BB_READBACK_SMALL_GATE", L"1"}, {L"BB_READBACK_SMALL_MAX", L"4096"},
        {L"BB_READBACK_TARGETS", L"256x512"}, {L"BB_UPNP", L"0"}, {L"BB_LOG_BUFFER", L"1"},
        {L"BB_WINDOW_SIZE", L"1280x720"}, {L"BB_FULLSCREEN", L"1"}, {L"BB_USER_NAME", L"Local Player"},
        {L"TEMP", LR"(C:\Fixture Install\data\logs)"}, {L"TMP", LR"(C:\Fixture Install\data\logs)"}
    };
    CHECK(plan.environment == expected);
    CHECK(plan.ignored_environment_prefix == L"BB_");

    auto defaults = request;
    defaults.fullscreen = false;
    defaults.player_name.clear();
    defaults.display_resolution = show23::default_resolution;
    auto default_environment = expected;
    default_environment[12].second = L"1920x1080";
    default_environment[13].second = L"0";
    default_environment[14].second = L"Player";
    CHECK(show23::build_launch_plan(defaults, paths).environment == default_environment);
}

TEST(get_games_lists_years_in_order_then_the_optional_fixture)
{
    struct session
    {
        int year;
        void write_tile(rapidjson::Value& tile, rapidjson::Document::AllocatorType&) const { tile.SetInt(year); }
    };
    std::map<std::string_view, session> sessions{
        {"show23", {23}}, {"show24", {24}}, {"show20", {20}}, {"show21", {21}}, {"show22", {22}}, {"fixture", {0}}};
    const auto preview = [](rapidjson::Document& games) { games.PushBack(26, games.GetAllocator()); };
    rapidjson::Document response;
    commands::write_game_tiles(response, sessions, preview);
    CHECK(json_text(response) == "[20,21,22,23,24,26,0]");

    sessions.erase("fixture");
    sessions.erase("show21");
    commands::write_game_tiles(response, sessions, preview);
    CHECK(json_text(response) == "[20,22,23,24,26]");
}

TEST(get_show23_json_matches_028)
{
    using show23::record_state;
    rapidjson::Document response;
    commands::write_game_status(response, std::nullopt, {}, {}, false);
    CHECK(json_text(response) ==
        R"({"checkingRuntime":false,"ready":false,"runtimeFresh":false,"runtimeRepairable":false,"runtimeInUse":false,"setUp":false,"gameMissing":false,"installedCopy":false,"firstStart":false,"sourcePath":"","version":"","updated":false,"folder":""})");

    const show23::fs::path install = LR"(C:\Fixture Install)";
    const show23::fs::path base = LR"(C:\Fixture Base)";
    const show23::game_record record{{base, "1.00", 42, digest_a, {}}, {}, "2026-01-02T03:04:05Z", false};
    commands::write_game_status(response, install, {record_state::invalid, base, record}, {}, false);
    CHECK(json_text(response) ==
        R"({"checkingRuntime":false,"ready":false,"runtimeFresh":false,"runtimeRepairable":false,"runtimeInUse":false,"setUp":false,"gameMissing":true,"installedCopy":false,"firstStart":false,"sourcePath":"C:\\Fixture Base","version":"","updated":false,"folder":"C:\\Fixture Install"})");

    commands::write_game_status(response, install, {record_state::ready, base, record}, {{}, true, false}, true);
    CHECK(json_text(response) ==
        R"({"checkingRuntime":true,"ready":false,"runtimeFresh":false,"runtimeRepairable":false,"runtimeInUse":false,"setUp":true,"gameMissing":false,"installedCopy":false,"firstStart":true,"sourcePath":"C:\\Fixture Base","version":"1.00","updated":false,"folder":"C:\\Fixture Install"})");

    auto updated = record;
    updated.installed = true;
    updated.base.path = install / LR"(data\games\CUSA35521\base)";
    updated.update = show23::game_folder{install / LR"(data\games\CUSA35521\update)", "1.21", 43, digest_b, {}};
    const show23::game_presence ready{record_state::ready, updated.base.path, updated};
    const parts::runtime_check runtime{true, false, false, "", "0.2.9", "0.2.7", true};
    commands::write_game_status(response, install, ready, {runtime, false, true}, false);
    CHECK(json_text(response) ==
        R"({"checkingRuntime":false,"ready":true,"runtimeFresh":false,"runtimeRepairable":false,"runtimeInUse":true,"runtimeUpdateVersion":"0.2.9","runtimeRollbackVersion":"0.2.7","runtimeRollbackBlocked":true,"setUp":true,"gameMissing":false,"installedCopy":true,"firstStart":false,"sourcePath":"C:\\Fixture Install\\data\\games\\CUSA35521\\base","version":"1.21","updated":true,"folder":"C:\\Fixture Install"})");

    const parts::runtime_check damaged{false, false, true, "Damaged runtime.", "", "", false};
    commands::write_game_status(response, install, ready, {damaged, false, false}, false);
    CHECK(json_text(response) ==
        R"({"checkingRuntime":false,"ready":false,"runtimeFresh":false,"runtimeRepairable":true,"runtimeInUse":false,"runtimeUpdateVersion":"","runtimeRollbackVersion":"","runtimeRollbackBlocked":false,"runtimeError":"Damaged runtime.","setUp":true,"gameMissing":false,"installedCopy":true,"firstStart":false,"sourcePath":"C:\\Fixture Install\\data\\games\\CUSA35521\\base","version":"1.21","updated":true,"folder":"C:\\Fixture Install"})");
}

TEST(game_status_names_where_a_fresh_runtime_comes_from)
{
    using show23::record_state;
    rapidjson::Document response;
    const show23::fs::path install = LR"(C:\Fixture Install)";
    const show23::fs::path base = LR"(C:\Fixture Base)";
    const show23::game_record record{{base, "1.00", 42, digest_a, {}}, {}, "2026-01-02T03:04:05Z", false};
    const show23::game_presence ready{record_state::ready, base, record};
    const parts::runtime_check fresh{false, true, false, "", "", "", false};
    commands::write_game_status(response, install, ready, {fresh, false, false, "channel"}, true);
    CHECK(json_text(response) ==
        R"({"checkingRuntime":false,"ready":false,"runtimeFresh":true,"runtimeFreshSource":"channel","runtimeRepairable":false,"runtimeInUse":false,"runtimeUpdateVersion":"","runtimeRollbackVersion":"","runtimeRollbackBlocked":false,"setUp":true,"gameMissing":false,"installedCopy":false,"firstStart":true,"sourcePath":"C:\\Fixture Base","version":"1.00","updated":false,"folder":"C:\\Fixture Install"})");
    commands::write_game_status(response, install, ready, {fresh, false, false, "launcher"}, true);
    CHECK(json_text(response).find(R"("runtimeFreshSource":"launcher")") != std::string::npos);
    // Without a source, and for a runtime that is not fresh, the 0.2.8 shape stays.
    commands::write_game_status(response, install, ready, {fresh, false, false}, true);
    CHECK(json_text(response).find("runtimeFreshSource") == std::string::npos);
    const parts::runtime_check ready_runtime{true, false, false, "", "", "", false};
    commands::write_game_status(response, install, ready, {ready_runtime, false, false, "channel"}, true);
    CHECK(json_text(response).find("runtimeFreshSource") == std::string::npos);
}

TEST(show23_dry_run_plan_json)
{
    // The fallback plan is fully specified even before an install or its cache exists.
    const auto install = LR"(C:\Launcher Dry Run Golden)";
    CHECK(games::dry_run_plan(games::show23, install, "0.2.8") ==
        R"({"executable":"C:\\Launcher Dry Run Golden\\runtime\\0.2.8\\emulator\\bb-probe.exe",)"
        R"("arguments":["C:\\Launcher Dry Run Golden\\data\\engine-cache\\CUSA35521\\<cache-key>\\boot-linked.bin","--content-profile",)"
        R"("C:\\Launcher Dry Run Golden\\data\\engine-cache\\CUSA35521\\<cache-key>\\content.bin","--app0",)"
        R"("C:\\Launcher Dry Run Golden\\data\\games\\CUSA35521\\base","--user",)"
        R"("C:\\Launcher Dry Run Golden\\data\\profiles\\default\\engine\\user","--timeout","0","--show23-local-ca",)"
        R"("C:\\Launcher Dry Run Golden\\data\\profiles\\default\\server\\ca.pem"],)"
        R"("environment":{"BB_CONFIG":"C:\\Launcher Dry Run Golden\\data\\profiles\\default\\engine\\bbport.ini",)"
        R"("BB_INPUT_CONFIG":"C:\\Launcher Dry Run Golden\\data\\profiles\\default\\engine\\input.ini",)"
        R"("BB_GPU_USER_DIR":"C:\\Launcher Dry Run Golden\\data\\profiles\\default\\engine\\user",)"
        R"("BB_VBLANK_HZ":"0","BB_FPS_LIMIT":"120","BB_PRESENT_MODE":"Mailbox","BB_READBACK_SMALL_BUFFERS":"1",)"
        R"("BB_READBACK_SMALL_GATE":"1","BB_READBACK_SMALL_MAX":"4096","BB_READBACK_TARGETS":"256x512","BB_UPNP":"0",)"
        R"("BB_LOG_BUFFER":"1","BB_WINDOW_SIZE":"1920x1080","BB_FULLSCREEN":"0","BB_USER_NAME":"Player",)"
        R"("TEMP":"C:\\Launcher Dry Run Golden\\data\\logs","TMP":"C:\\Launcher Dry Run Golden\\data\\logs"},)"
        R"("workingDirectory":"C:\\Launcher Dry Run Golden\\runtime\\0.2.8\\emulator"})" "\n");
}
