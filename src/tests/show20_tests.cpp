#include "std_include.hpp"
#include "test.hpp"
#include "games/show20/show20.hpp"
#include "show23/setup_verification.hpp"

#include <algorithm>
#include <filesystem>
#include <utils/test_instance.hpp>

TEST(show20_launch_uses_the_local_key_and_one_port)
{
    namespace fs = std::filesystem;
    const auto& game = games::show20;
    CHECK(std::string_view(game.title_id) == "CUSA17357");
    CHECK(std::string_view(game.playable_version) == "1.00");
    CHECK(game.ports.front() == 10200 && game.ports.back() == 0);

    const fs::path install = LR"(C:\Show 20)";
    const auto base = install / L"base";
    const auto state = install / L"data" / L"profiles" / L"default" / L"server";
    show23::play_request request{};
    request.install = install;
    request.base = base;
    request.server = install / L"runtime" / L"server" / game.server_script;
    show23::launch_paths paths{};
    paths.base = base;
    paths.certificate = state / game.server_credentials;
    paths.user = state.parent_path() / L"engine" / L"user";
    paths.server_port = 10201;

    const auto engine = game.build_launch_plan(request, paths);
    const auto setting = [&](const wchar_t* name) -> std::wstring
    {
        const auto entry = std::ranges::find_if(engine.environment, [&](const auto& item) { return item.first == name; });
        return entry == engine.environment.end() ? L"" : entry->second;
    };
    CHECK(setting(L"BB_SHOW20_LOCAL") == L"1");
    CHECK(setting(L"BB_SHOW20_PORT") == L"10201");
    CHECK(setting(L"BB_SHOW20_PUBLIC_KEY") == paths.certificate.native());
    CHECK(setting(L"BB_SHOW20_CONTENT_DIR") == (state / L"content").native());
    CHECK(setting(L"BB_USER_DIR") == paths.user.native());
    CHECK(setting(L"BB_SHOW20_CLAMP_CACHE") == L"1");
    CHECK(setting(L"BB_SHOW20_COMPUTE_PIPE") == L"1");
    CHECK(setting(L"BB_SHOW20_TRACE").empty());
    CHECK(std::ranges::find(engine.arguments, L"--local-service-ca") == engine.arguments.end());

    const auto prepare = game.build_server_arguments(request, state, paths.server_port, true);
    const auto serve = game.build_server_arguments(request, state, paths.server_port, false);
    CHECK(prepare.back() == state.native());
    CHECK(std::ranges::find(prepare, L"generate-keys") != prepare.end());
    const std::vector<std::wstring> options{L"--version", L"1.00", L"--port", L"10201",
        L"--profile", L"player", L"--collection", L"fresh", L"--starting-stubs", L"1000",
        L"--uniform", L"boston", L"--roster-source", (base / L"FRONTEND" / L"STATS").native()};
    CHECK(!std::ranges::search(serve, options).empty());
    CHECK(std::ranges::find(serve, L"--innings") == serve.end());

    // No 1.08 art folder: neither the engine setting nor the server flag.
    CHECK(setting(L"BB_SHOW20_OVERLAY_DIR").empty());
    CHECK(std::ranges::find(serve, L"--art-108") == serve.end());
    // With one: both, and the key-generation run never gets the flag.
    request.art_overlay = install / L"update 1.08";
    const auto art_engine = game.build_launch_plan(request, paths);
    const auto art_setting = std::ranges::find_if(art_engine.environment,
        [](const auto& item) { return item.first == L"BB_SHOW20_OVERLAY_DIR"; });
    CHECK(art_setting != art_engine.environment.end() && art_setting->second == request.art_overlay.native());
    const auto art_serve = game.build_server_arguments(request, state, paths.server_port, false);
    CHECK(std::ranges::find(art_serve, L"--art-108") != art_serve.end());
    const auto art_prepare = game.build_server_arguments(request, state, paths.server_port, true);
    CHECK(std::ranges::find(art_prepare, L"--art-108") == art_prepare.end());
}

TEST(show20_art_overlay_needs_the_capability_a_live_1_08_folder_and_1_00)
{
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() / fs::path(L"show20-art-" + std::to_wstring(GetCurrentProcessId()) +
        L"-" + std::to_wstring(GetTickCount64()));
    const auto update = root / L"update 1.08";
    fs::create_directories(update / L"PS4" / L"LIVECONTENT");
    show23::game_record record;
    record.base.version = "1.00";
    std::string skipped;

    // No recorded update: nothing, and nothing to mention.
    CHECK(show20::art_overlay_folder(true, record, skipped).empty() && skipped.empty());

    record.update = show23::game_folder{update, "1.08"};
    // Happy path: the recorded update folder.
    CHECK(show20::art_overlay_folder(true, record, skipped) == update && skipped.empty());
    // A set without art-overlay-108-v1 (0.1.4 and older).
    CHECK(show20::art_overlay_folder(false, record, skipped).empty() && !skipped.empty());
    // A game that does not run 1.00.
    record.base.version = "1.08";
    CHECK(show20::art_overlay_folder(true, record, skipped).empty() && !skipped.empty());
    record.base.version = "1.00";
    // The update folder lost PS4\LIVECONTENT (moved or deleted since Set up).
    std::error_code error;
    fs::remove_all(update / L"PS4", error);
    CHECK(show20::art_overlay_folder(true, record, skipped).empty() && !skipped.empty());
    fs::remove_all(root, error);
}

TEST(offline_demos_are_listed_unless_hidden_by_build_options)
{
#ifdef LAUNCHER_HIDE_SHOW21_TILE
    CHECK(games::show21_listed() == utils::test_instance::active());
#else
    CHECK(games::show21_listed());
#endif
#ifdef LAUNCHER_HIDE_SHOW22_TILE
    CHECK(games::show22_listed() == utils::test_instance::active());
#else
    CHECK(games::show22_listed());
#endif
}

TEST(offline_demos_are_isolated_and_launch_without_a_local_service)
{
    for (const auto* game : {&games::show21, &games::show22})
    {
        const auto first = game == &games::show21;
        CHECK(std::string_view(game->key) == (first ? "show21" : "show22"));
        CHECK(std::string_view(game->title_id) == (first ? "CUSA25016" : "CUSA29733"));
        CHECK(std::string_view(game->runtime_repo) == (first ? "ChronoRixun/show21-pc" : "ChronoRixun/show22-pc"));
        CHECK(game->base.folder.required.files == (first ? 54255u : 60545u));
        CHECK(game->base.folder.required.bytes == (first ? 89466126814ull : 48290360373ull));
        CHECK(!game->setup_packages && !*game->update.version && !game->card_import && !game->mods && !game->versus);
        show23::play_request request{};
        CHECK(std::string_view(game->play(request, {}).message) == "offlineRequired");
        request.offline_only = true;
        show23::launch_paths paths{};
        paths.boot = L"boot-linked.bin";
        paths.certificate = L"secret.pem";
        paths.server_port = 10200;
        const auto plan = game->build_launch_plan(request, paths);
        CHECK(plan.arguments.front() == paths.boot.native());
        CHECK(std::ranges::find(plan.arguments, paths.certificate.native()) == plan.arguments.end());
        CHECK(plan.ignored_environment_prefix == L"BB_");
        CHECK(std::ranges::none_of(plan.environment, [](const auto& entry)
        {
            return entry.first.ends_with(L"_LOCAL") || entry.first.ends_with(L"_PORT") ||
                entry.first.ends_with(L"_PUBLIC_KEY") || entry.first.ends_with(L"_CONTENT_DIR");
        }));
    }
    CHECK(std::string_view(games::show21.activity_mutex) != games::show22.activity_mutex);
    CHECK(std::string_view(games::show21.setup_mutex) != games::show22.setup_mutex);
    CHECK(std::string_view(games::show21.engine_cache) != games::show22.engine_cache);
}
