#include "std_include.hpp"
#include "test.hpp"
#include "input_fixtures.hpp"
#include "games/dry_run.hpp"
#include "games/game.hpp"
#include "games/show24/show24.hpp"
#include "games/show24/edition.hpp"
#include "games/show24/originals.hpp"
#include "presence/presence.hpp"
#include "show23/input_paths.hpp"
#include "updater/game_channel.hpp"
#include <utils/test_instance.hpp>

#include <atomic>
#include <fstream>

// MLB The Show 24: its descriptor, Setup and Verify Files through the shared machinery with
// Show 24's names, and the engine command line (as the port's tools/play.sh starts it).

namespace
{
    using namespace show23;
    constexpr auto allowance = 2ull * 1024 * 1024 * 1024;
    constexpr std::string_view abc_hash = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    constexpr std::string_view content24 = "UP9000-CUSA43942_00-MLBTHESHOW24SHIP";
    constexpr auto index(setup_stage stage) { return static_cast<std::size_t>(stage); }

    void write(const fs::path& path, const std::string_view data)
    {
        fs::create_directories(path.parent_path());
        std::ofstream file(path, std::ios::binary);
        if (!file.write(data.data(), static_cast<std::streamsize>(data.size()))) throw std::runtime_error("Fixture write failed");
    }

    std::string read(const fs::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    }

    bool has(const std::vector<finding>& findings, const std::string_view id, const finding_state state)
    {
        return std::ranges::any_of(findings, [&](const auto& row) { return row.id == id && row.state == state; });
    }

    std::string sfo24(bool update, std::string title = "CUSA43942")
    {
        return input_fixtures::sfo(update, std::move(title), {}, std::string(content24));
    }

    // A tiny Show 24 base and update in the layout of the real dumps: the update has no sce_module.
    struct fixture
    {
        fs::path root;
        setup_request request;
        setup_options options;

        fixture()
        {
            static std::atomic_uint serial{};
            const auto builds = fs::current_path() / "build";
            fs::create_directories(builds);
            root = builds / (L"show24-fixture-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(++serial));
            if (!fs::create_directory(root)) throw std::runtime_error("Fixture directory already exists");
            request = {source_kind::folder, root / "base", root / "update", root / "install"};
            options.inputs.game = &games::show24;
            options.inputs.base = options.inputs.update = {3, abc_hash};
            options.inputs.free_space = [](const auto&) { return allowance; };
            options.base.directories.fill(4);
            options.base.modules.fill({3, abc_hash});
            options.update = options.base;
            options.update.has_modules = false;
            game(request.base, false);
            game(*request.update, true);
        }

        ~fixture()
        {
            std::error_code ec;
            fs::remove_all(root, ec);
        }

        static void game(const fs::path& path, bool update, std::string title = "CUSA43942")
        {
            write(path / "eboot.bin", "abc");
            write(path / "sce_sys" / "param.sfo", sfo24(update, std::move(title)));
            write(path / (update ? "PATCHLIST.BIN" : "FILELIST.BIN"), "list");
            if (!update) fs::create_directory(path / "BOOT");
            for (const auto* name : games::show24.directory_names) write(path / name / "asset.bin", "1234");
            if (!update) for (const auto* name : games::show24.module_names) write(path / "sce_module" / name, "abc");
        }

        fs::path marker() const { return request.install / "manifests" / "game-ready.txt"; }
        fs::path record() const { return request.install / "data" / "games" / "CUSA43942" / "game.json"; }
    };

    const auto test_launch_paths = []
    {
        return launch_paths{
            LR"(C:\Show24 Install\runtime\0.1.0\emulator\bb-probe.exe)",
            LR"(C:\Show24 Install\data\engine-cache\CUSA43942\fixture\boot-linked.bin)",
            LR"(C:\Show24 Install\data\engine-cache\CUSA43942\fixture\content.bin)", LR"(C:\Show24 Base)",
            LR"(C:\Show24 Install\data\profiles\default\engine)",
            LR"(C:\Show24 Install\data\profiles\default\engine\user)",
            LR"(C:\Show24 Install\data\profiles\default\server\ca.pem)", LR"(C:\Show24 Install\data\logs)"};
    };
}

TEST(show24_descriptor_names_its_title_server_and_channel)
{
    const auto& game = games::show24;
    CHECK(std::string_view(game.key) == "show24" && std::string_view(game.title_id) == "CUSA43942");
    CHECK(std::string_view(game.display_name) == "MLB The Show 24");
    CHECK(std::string_view(game.content_id) == content24);
    // Its own card and sidebar thumb with the shared stadium banner.
    CHECK(std::string_view(game.card_art) == "show24-card.png" && std::string_view(game.thumb_art) == "show24-thumb.png");
    CHECK(std::string_view(game.banner_art) == games::show23.banner_art);
    CHECK(std::string_view(game.base.version) == "1.00" && std::string_view(game.update.version) == "1.21");
    CHECK(std::string_view(game.base.metadata_version) == "01.00" && std::string_view(game.update.metadata_version) == "01.21");
    // The builds the engine's local service accepts.
    CHECK(game.base.executable.size == 45'843'193 && game.update.executable.size == 46'209'529);
    CHECK(game.base.executable.sha256.starts_with("7f3bc0f8") && game.update.executable.sha256.starts_with("c5a832f6"));
    CHECK(game.base.folder.has_modules && !game.update.folder.has_modules);
    CHECK(std::string_view(game.playable_version) == "1.00");
    CHECK(std::string_view(game.game_directory) == R"(data\games\CUSA43942)");
    CHECK(std::string_view(game.ready_text) == "CUSA43942\n");
    CHECK(std::string_view(game.engine_cache) == "data/engine-cache/CUSA43942");
    CHECK(std::string_view(game.runtime_repo) == "ChronoRixun/show24-pc");
    CHECK(std::string_view(game.server_host) == "127.0.0.24" && (game.ports == std::array<std::uint16_t, 2>{10000, 10080}));
    CHECK(game.server_environment.size() == 1 && std::wstring_view(game.server_environment[0].name) == L"SHOW24_BUILD" &&
        std::wstring_view(game.server_environment[0].value) == L"0100");
    CHECK(std::wstring_view(game.server_ignored_prefix) == L"SHOW24_");
    CHECK(game.card_import && game.unlock_all_cards);
    CHECK(game.mods && !game.manual_commands && !game.versus);
    CHECK(!game.setup_packages && games::show23.setup_packages);
    // Its own locks: Show 23 setup or play never waits for Show 24, and the reverse.
    CHECK(std::string_view(game.activity_mutex) != games::show23.activity_mutex);
    CHECK(std::string_view(game.setup_mutex) != games::show23.setup_mutex);
    CHECK(std::string_view(games::show23.server_host) == "127.0.0.1" && games::show23.server_environment.empty());
}

TEST(show24_launch_plan_matches_the_port_play_script)
{
    const play_request request{LR"(C:\Show24 Install)", LR"(C:\Show24 Base)", {}, {},
        LR"(C:\Show24 Install\runtime\0.1.0\emulator)", true, "Local Player", {"720p", 1280, 720}, "0.1.0"};
    auto paths = test_launch_paths();
    const auto plan = show24::build_launch_plan(request, paths);
    CHECK(plan.executable.native() == LR"(C:\Show24 Install\runtime\0.1.0\emulator\bb-probe.exe)");
    CHECK(plan.directory.native() == LR"(C:\Show24 Install\runtime\0.1.0\emulator)");
    const std::vector<std::wstring> args{
        LR"(C:\Show24 Install\data\engine-cache\CUSA43942\fixture\boot-linked.bin)", L"--content-profile",
        LR"(C:\Show24 Install\data\engine-cache\CUSA43942\fixture\content.bin)", L"--app0", LR"(C:\Show24 Base)",
        L"--user", LR"(C:\Show24 Install\data\profiles\default\engine\user)", L"--timeout", L"0",
        L"--local-service-ca", LR"(C:\Show24 Install\data\profiles\default\server\ca.pem)"};
    CHECK(plan.arguments == args);
    const std::vector<environment_entry> expected{
        {L"BB_CONFIG", LR"(C:\Show24 Install\data\profiles\default\engine\bbport.ini)"},
        {L"BB_INPUT_CONFIG", LR"(C:\Show24 Install\data\profiles\default\engine\input.ini)"},
        {L"BB_GPU_USER_DIR", LR"(C:\Show24 Install\data\profiles\default\engine\user)"},
        {L"BB_VBLANK_HZ", L"60"}, {L"BB_READBACK_SMALL_BUFFERS", L"1"}, {L"BB_READBACK_SMALL_GATE", L"1"},
        {L"BB_READBACK_SMALL_MAX", L"4096"}, {L"BB_READBACK_TARGETS", L"256x512"}, {L"BB_EXE", L"eboot.bin"},
        {L"BB_LOADEXEC_FILE", LR"(C:\Show24 Install\data\logs\loadexec.txt)"}, {L"BB_LOG_BUFFER", L"1"},
        {L"BB_WINDOW_SIZE", L"1280x720"}, {L"BB_FULLSCREEN", L"1"}, {L"BB_USER_NAME", L"Local Player"},
        {L"TEMP", LR"(C:\Show24 Install\data\logs)"}, {L"TMP", LR"(C:\Show24 Install\data\logs)"}};
    CHECK(plan.environment == expected);
    CHECK(plan.ignored_environment_prefix == L"BB_");
    // No Show 23 options reach the Show 24 engine.
    for (const auto& argument : plan.arguments) CHECK(!argument.starts_with(L"--show23"));

    // A preparation that wrote the trophy set: --trophies before the local-service option, as run.py orders them.
    paths.trophies = LR"(C:\Show24 Install\data\engine-cache\CUSA43942\fixture\trophy)";
    auto with_trophies = args;
    with_trophies.insert(with_trophies.end() - 2, {L"--trophies", paths.trophies.native()});
    CHECK(show24::build_launch_plan(request, paths).arguments == with_trophies);

    // Online play: the engine also gets --show24-pvp, last; without it, never.
    auto online = request;
    online.online = show23::online_launch{{}, "Local_Player"};
    auto with_pvp = with_trophies;
    with_pvp.emplace_back(L"--show24-pvp");
    CHECK(show24::build_launch_plan(online, paths).arguments == with_pvp);
    CHECK(std::ranges::count(show24::build_launch_plan(request, paths).arguments, std::wstring(L"--show24-pvp")) == 0);

    auto defaults = request;
    defaults.fullscreen = false;
    defaults.player_name.clear();
    defaults.display_resolution = default_resolution;
    auto default_environment = expected;
    default_environment[11].second = L"1920x1080";
    default_environment[12].second = L"0";
    default_environment[13].second = L"Player";
    CHECK(show24::build_launch_plan(defaults, test_launch_paths()).environment == default_environment);
}

TEST(show24_dry_run_plan_json)
{
    const auto install = LR"(C:\Launcher Dry Run 24)";
    CHECK(games::dry_run_plan(games::show24, install, "0.1.0") ==
        R"({"executable":"C:\\Launcher Dry Run 24\\runtime\\0.1.0\\emulator\\bb-probe.exe",)"
        R"("arguments":["C:\\Launcher Dry Run 24\\data\\engine-cache\\CUSA43942\\<cache-key>\\boot-linked.bin","--content-profile",)"
        R"("C:\\Launcher Dry Run 24\\data\\engine-cache\\CUSA43942\\<cache-key>\\content.bin","--app0",)"
        R"("C:\\Launcher Dry Run 24\\data\\games\\CUSA43942\\base","--user",)"
        R"("C:\\Launcher Dry Run 24\\data\\profiles\\default\\engine\\user","--timeout","0","--local-service-ca",)"
        R"("C:\\Launcher Dry Run 24\\data\\profiles\\default\\server\\ca.pem"],)"
        R"("environment":{"BB_CONFIG":"C:\\Launcher Dry Run 24\\data\\profiles\\default\\engine\\bbport.ini",)"
        R"("BB_INPUT_CONFIG":"C:\\Launcher Dry Run 24\\data\\profiles\\default\\engine\\input.ini",)"
        R"("BB_GPU_USER_DIR":"C:\\Launcher Dry Run 24\\data\\profiles\\default\\engine\\user",)"
        R"("BB_VBLANK_HZ":"60","BB_READBACK_SMALL_BUFFERS":"1","BB_READBACK_SMALL_GATE":"1","BB_READBACK_SMALL_MAX":"4096",)"
        R"("BB_READBACK_TARGETS":"256x512","BB_EXE":"eboot.bin","BB_LOADEXEC_FILE":"C:\\Launcher Dry Run 24\\data\\logs\\loadexec.txt",)"
        R"("BB_LOG_BUFFER":"1","BB_WINDOW_SIZE":"1920x1080","BB_FULLSCREEN":"0","BB_USER_NAME":"Player",)"
        R"("TEMP":"C:\\Launcher Dry Run 24\\data\\logs","TMP":"C:\\Launcher Dry Run 24\\data\\logs"},)"
        R"("workingDirectory":"C:\\Launcher Dry Run 24\\runtime\\0.1.0\\emulator"})" "\n");
}

TEST(show24_input_checks_want_its_title_content_and_executables)
{
    fixture f;
    const auto checked = check_inputs(f.request, f.options.inputs);
    CHECK(checked.passed());
    CHECK(has(checked.findings, "base.title", finding_state::passed) && has(checked.findings, "base.content", finding_state::passed));
    CHECK(has(checked.findings, "update.version", finding_state::passed) && has(checked.findings, "update.matches", finding_state::passed));
    CHECK(checked.base_version == "1.00" && checked.update_version == "1.21");

    // A Show 23 folder is not Show 24: its title and content ID differ.
    fixture other;
    write(other.request.base / "sce_sys" / "param.sfo", input_fixtures::sfo());
    const auto show23_inputs = check_inputs(other.request, other.options.inputs);
    CHECK(!show23_inputs.passed());
    CHECK(has(show23_inputs.findings, "base.title", finding_state::failed));
    CHECK(has(show23_inputs.findings, "base.content", finding_state::failed));

    // And Show 23's checks refuse the Show 24 folder.
    auto show23_options = f.options.inputs;
    show23_options.game = &games::show23;
    CHECK(has(check_inputs(f.request, show23_options).findings, "base.title", finding_state::failed));

    // The real references: the fixture's three-byte eboot.bin is not a supported build.
    auto real = f.options.inputs;
    real.base = games::show24.base.executable;
    real.update = games::show24.update.executable;
    const auto unknown = check_inputs(f.request, real);
    CHECK(has(unknown.findings, "base.executable", finding_state::failed));
    CHECK(has(unknown.findings, "update.executable", finding_state::failed));
}

TEST(show24_setup_in_place_writes_its_record_and_marker)
{
    fixture f;
    unsigned remembered = 0;
    f.options.remember = [&](const fs::path&) { ++remembered; return true; };
    const auto result = run_setup(f.request, f.options);
    CHECK(result.finished());
    CHECK(has(result.stages[index(setup_stage::unpack)].findings, "unpack.inPlace", finding_state::passed));
    CHECK(remembered == 1);
    CHECK(read(f.marker()) == "CUSA43942\n");
    const auto bytes = read(f.record());
    CHECK(bytes.find(R"("title_id":"CUSA43942")") != std::string::npos);
    CHECK(!fs::exists(f.request.install / "data" / "games" / "CUSA35521"));
    fs::path source;
    const auto record = decode_game(bytes, source, games::show24);
    CHECK(record && record->base.version == "1.00" && record->update && record->update->version == "1.21");
    CHECK(record && record->base.executable_sha256 == abc_hash);
    CHECK(!decode_game(bytes, source, games::show23));
    CHECK(inspect_game(f.request.install, games::show24).state == record_state::ready);
    CHECK(show24::inspect(f.request.install).state == record_state::ready);
    // The install belongs to Show 24: Show 23 reads its marker as another title's.
    CHECK(inspect_game(f.request.install).state == record_state::invalid);
    CHECK(fs::is_directory(f.request.install / "data/profiles/default/server"));
    CHECK(fs::is_directory(f.request.install / "data/logs"));

    // Verify Files with the same references passes; the update needs no sce_module.
    std::vector<finding> findings;
    verify_folder(record->base.path, false, f.options.inputs.base, f.options.base, findings, games::show24);
    verify_folder(record->update->path, true, f.options.inputs.update, f.options.update, findings, games::show24);
    CHECK(findings_pass(findings));
    CHECK(std::ranges::none_of(findings, [](const auto& row) { return row.id == "verify.moduleSize"; }));
    // With Show 23's rule (modules in every folder) the same update fails.
    auto with_modules = f.options.update;
    with_modules.has_modules = true;
    std::vector<finding> strict;
    verify_folder(record->update->path, true, f.options.inputs.update, with_modules, strict, games::show24);
    CHECK(!findings_pass(strict));
}

TEST(show24intl_accepts_a_smaller_folder_only_with_all_its_files)
{
    fixture f;
    const auto ps4 = f.request.base / "PS4";
    write(ps4 / "one.bin", std::string(400, 'a'));
    write(ps4 / "two.bin", std::string(400, 'b'));
    auto reference = f.options.base;
    const auto original = input_paths::folder_contents(ps4);
    CHECK(original && original->files >= 2);
    reference.directories[0] = original->bytes;
    const auto check = [&](const std::uint64_t counted)
    {
        reference.files = {counted, 0, 0, 0};
        std::vector<finding> findings;
        verify_folder(f.request.base, false, f.options.inputs.base, reference, findings, games::show24intl);
        return findings;
    };
    CHECK(findings_pass(check(original->files)));
    CHECK(!has(check(original->files), "verify.directoryChanged", finding_state::notice));

    // A mod replaced a file with a smaller one.
    write(ps4 / "one.bin", std::string(100, 'm'));
    CHECK(has(check(original->files), "verify.directoryChanged", finding_state::notice));
    CHECK(findings_pass(check(original->files)));
    // Show 24 itself has no file count: its rule stays as it was.
    CHECK(has(check(0), "verify.directory", finding_state::failed));
    CHECK(!findings_pass(check(0)));

    // An incomplete copy. The files Explorer adds do not stand in for a missing one.
    fs::remove(ps4 / "two.bin");
    CHECK(has(check(original->files), "verify.directory", finding_state::failed));
    write(ps4 / "Desktop.ini", "x");
    write(ps4 / "thumbs.db", "x");
    CHECK(has(check(original->files), "verify.directory", finding_state::failed));
    CHECK(!findings_pass(check(original->files)));

    // A larger folder is accepted with a notice, as before.
    write(ps4 / "one.bin", std::string(2000, 'm'));
    CHECK(has(check(original->files), "verify.directory", finding_state::notice));
    CHECK(findings_pass(check(original->files)));
}

TEST(show24intl_file_counts_belong_to_the_edition_only)
{
    const auto edition = show24::edition::base_references();
    const auto plain = show24::active_references();
    CHECK(edition && edition->base.files == (std::array<std::uint64_t, 4>{67'911, 4'145, 242, 119}));
    CHECK(plain && plain->base.files == (std::array<std::uint64_t, 4>{}));
    CHECK(edition && plain && edition->base.directories == plain->base.directories);
}

TEST(show24intl_finds_the_engines_refusal_anywhere_in_its_log)
{
    fixture f;
    const auto log = f.root / "engine.log";
    const std::string refusal = "ERROR: International Classic requires the original 01.00 PS4/UI/FRONTEND/FRONTEND.LANG_EN";
    std::string crash;
    for (int i = 0; i < 4000; ++i) crash += "crash dump line " + std::to_string(i) + "\r\n";
    CHECK(crash.size() > 64 * 1024);

    write(log, "Starting\r\n" + refusal + "\r\n" + crash);
    CHECK(edition_refusal(log) == refusal);
    // Across the edge of a 64 KiB block, and as the last line without a line end.
    write(log, std::string(64 * 1024 - 20, 'x') + "\n" + refusal + "\n" + crash);
    CHECK(edition_refusal(log) == refusal);
    write(log, crash + refusal);
    CHECK(edition_refusal(log) == refusal);
    // Only a line of its own counts, and no log means no refusal.
    write(log, "Log entry: " + refusal + "\n" + crash);
    CHECK(edition_refusal(log).empty());
    write(log, "");
    CHECK(edition_refusal(log).empty());
    CHECK(edition_refusal(f.root / "missing.log").empty());
}

TEST(show24_without_a_runtime_has_no_source)
{
    // The Versions rows' source: with no launcher bundle, no assembled set and nothing in the install,
    // Show 24's runtime came from nowhere (never "Included with the launcher").
    fixture f;
    f.options.remember = [](const fs::path&) { return true; };
    CHECK(run_setup(f.request, f.options).finished());
    const auto packages = f.root / "packages";
    const auto bundle = f.root / "show24-bundle";
    const auto source = game_channel::source_of(packages, games::show24.key, bundle, f.request.install);
    CHECK(source == game_channel::runtime_source::none);
    CHECK(game_channel::source_name(source).empty());
    CHECK(game_channel::release_of(game_channel::select_bundle(packages, games::show24.key, bundle)).empty());
}

TEST(show24_setup_refuses_packages_and_unreadable_references)
{
    fixture f;
    auto request = f.request;
    request.kind = source_kind::package;
    const auto refused = show24::setup(request, f.options, {});
    CHECK(refused.stages[index(setup_stage::check)].state == stage_state::failed);
    CHECK(has(refused.stages[index(setup_stage::check)].findings, "check.selection", finding_state::failed));
    CHECK(!fs::exists(f.request.install));
}

TEST(show24_references_parse_strictly)
{
    const std::string module = R"({"size":3,"sha256":"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"})";
    const auto json = R"({"base":{"executable":)" + module + R"(,"directories":[1,2,3,4],"modules":[)" +
        module + "," + module + "," + module + "," + module + "," + module + R"(]},"update":{"executable":)" + module +
        R"(,"directories":[5,6,7,8]}})";
    const auto parsed = show24::parse_references(json);
    CHECK(parsed && parsed->base_executable.size == 3 && parsed->base_executable.sha256 == abc_hash);
    CHECK(parsed && (parsed->update.directories == std::array<std::uint64_t, 4>{5, 6, 7, 8}));
    CHECK(parsed && parsed->base.has_modules && !parsed->update.has_modules);
    CHECK(parsed && parsed->base.modules[4].sha256 == abc_hash);
    CHECK(!show24::parse_references("{}"));
    CHECK(!show24::parse_references(R"({"base":{},"update":{}})"));
    auto upper = json;
    upper.replace(upper.find("ba78"), 4, "BA78");
    CHECK(!show24::parse_references(upper));
    auto short_list = json;
    short_list.replace(short_list.find("[1,2,3,4]"), 9, "[1,2,3]");
    CHECK(!show24::parse_references(short_list));
    // Without the fixture override (none outside a test instance) the descriptor's references apply.
    const auto active = show24::active_references();
    CHECK(active && active->base_executable.size == games::show24.base.executable.size);
}

TEST(show24intl_is_listed_as_a_base_only_edition_with_its_own_art_and_presence)
{
    const auto& game = games::show24intl;
#ifdef LAUNCHER_HIDE_SHOW24INTL_TILE
    CHECK(games::show24intl_listed() == utils::test_instance::active());
#else
    CHECK(games::show24intl_listed());
#endif
    CHECK(presence::game_of(game.key) == presence::game::show24intl);
    CHECK(presence::title_of(presence::game::show24intl) == game.display_name);
    CHECK(std::string_view(game.card_art) == "show24intl-card.png");
    CHECK(std::string_view(game.thumb_art) == "show24intl-thumb.png");
    CHECK(std::string_view(game.banner_art) == games::show24.banner_art);
    CHECK(std::string_view(game.key) == "show24intl" && std::string_view(game.title_id) == "CUSA43942");
    CHECK(!*game.update.version && game.mods && !game.roster_saves && !game.versus && !game.card_import);
    CHECK(game.base.executable.sha256 == games::show24.base.executable.sha256);
    CHECK(std::string_view(game.runtime_repo) == "ChronoRixun/show24IC-pc");
    for (const auto offline : {false, true})
    {
        play_request request{};
        request.install = LR"(C:\Pilot)";
        request.server_version = "0.1.0";
        request.offline_only = offline;
        request.online.emplace();
        const auto plan = game.build_launch_plan(request, test_launch_paths());
        CHECK((std::ranges::find(plan.arguments, L"--local-service-ca") == plan.arguments.end()) == offline);
        CHECK(std::ranges::find(plan.arguments, L"--show24-pvp") == plan.arguments.end());
        CHECK(plan.ignored_environment_prefix == L"BB_");
        const auto env = [&](const wchar_t* key) -> std::wstring
        {
            for (const auto& [name, value] : plan.environment) if (name == key) return value;
            return {};
        };
        CHECK(env(L"BB_EDITION") == L"intl-classic" && env(L"BB_EDITION_TEAMS").empty());
        CHECK(fs::path(env(L"BB_MODS_MANIFEST")).lexically_normal() ==
              request.install / "data" / "edition-pack" / "0.1.0" / "overlay.txt");
        request.mod_manifest = "BBMODS1\n";
        const auto modded_plan = game.build_launch_plan(request, test_launch_paths());
        CHECK(std::ranges::none_of(modded_plan.environment, [](const auto& entry)
        {
            return entry.first == L"BB_MODS_MANIFEST";
        }));
    }
}

TEST(show24intl_setup_rejects_overlapping_roots_before_writes)
{
    fixture f;
    f.options.inputs.game = &games::show24intl;
    f.request.update.reset();
    const auto stock = f.root / "stock";
    f.options.other_install = [&] { return std::optional(stock); };
    for (const auto& target : {stock, stock / "child", f.root, f.request.base / "child"})
    {
        f.request.install = target;
        const auto result = run_setup(f.request, f.options);
        CHECK(has(result.stages.front().findings, "install.overlap", finding_state::failed));
        CHECK(!fs::exists(f.marker()) && !fs::exists(f.record()));
    }
    f.request.install = f.root / "edition";
    CHECK(run_setup(f.request, f.options).finished());
    CHECK(games::show24intl.inspect(f.request.install).state == record_state::ready);
    CHECK(!fs::exists(stock));
}

TEST(show24intl_requires_matching_source_and_output_hashes_and_safe_paths)
{
    fixture f;
    const auto out = f.root / "pack";
    const auto target = out / "files" / "test.bin";
    const auto valid = [&](std::string path, unsigned size)
    {
        write(out / "pack.json", std::string(R"({"edition":"intl-classic","revision":"1","base":[{"path":"eboot.bin","sha256":")") +
            std::string(abc_hash) + R"("}],"files":[{"path":")" + path + R"(","size":)" + std::to_string(size) +
            R"(,"sha256":")" + std::string(abc_hash) + R"("}]})");
        return show24::edition::verify_pack(out, f.request.base).has_value();
    };
    write(target, "abc");
    write(out / "outside", "abc");
    CHECK(valid("test.bin", 3));
    CHECK(!valid("../outside", 3));
    CHECK(!valid("C:/outside", 3));
    CHECK(!valid("test.bin", 2));
    write(target, "xyz");
    CHECK(!valid("test.bin", 3));
    write(target, "abc");
    write(f.request.base / "eboot.bin", "xyz");
    CHECK(!valid("test.bin", 3));
}

TEST(show24intl_accepts_hard_linked_base_but_rejects_hard_linked_output)
{
    fixture f;
    const auto out = f.root / "pack";
    const auto source = f.request.base / "input.bin";
    const auto target = out / "files" / "test.bin";
    write(source, "abc");
    write(target, "abc");
    write(out / "pack.json", std::string(R"({"edition":"intl-classic","revision":"1","base":[{"path":"input.bin","sha256":")") +
        std::string(abc_hash) + R"("}],"files":[{"path":"test.bin","size":3,"sha256":")" + std::string(abc_hash) + R"("}]})");

    CHECK(show24::edition::verify_pack(out, f.request.base).has_value());
    const auto input_link = source.parent_path() / "input-link.bin";
    CHECK(CreateHardLinkW(input_link.c_str(), source.c_str(), nullptr));
    CHECK(show24::edition::verify_pack(out, f.request.base).has_value());
    CHECK(!show24::edition::verify_pack(out, f.request.base, {}, true).has_value());
    CHECK(fs::remove(input_link));

    const auto output_link = target.parent_path() / "output-link.bin";
    CHECK(CreateHardLinkW(output_link.c_str(), target.c_str(), nullptr));
    CHECK(!show24::edition::verify_pack(out, f.request.base).has_value());
}

TEST(show24intl_originals_accepts_only_an_installed_nonempty_profile_marker)
{
    namespace originals = show24::originals;
    parts::installed_runtime runtime;
    CHECK(originals::marker(runtime).empty());
    parts::manifest profile{};
    profile.files.push_back({originals::marker_path, 0, std::string(abc_hash)});
    runtime.manifests[parts::index(parts::id::server)] = profile;
    runtime.manifests[parts::index(parts::id::server)]->files.front().size = 1;
    CHECK(originals::marker(runtime).empty());
    runtime.manifests[parts::index(parts::id::profile)] = profile;
    CHECK(originals::marker(runtime).empty());
    runtime.manifests[parts::index(parts::id::profile)]->files.front().size = 1;
    CHECK(originals::marker(runtime) == abc_hash);
    fixture f;
    runtime.root = f.root / "runtime";
    const auto path = parts::component_folder(runtime, parts::id::profile) / originals::marker_path;
    write(path, R"({"schema":1,"files":2,"bytes":6})");
    const auto spec = originals::read_marker(runtime);
    CHECK(spec && spec->files == 2 && spec->bytes == 6);
    for (const auto* marker : {R"({"schema":1,"files":0,"bytes":6})", R"({"schema":1,"files":4097,"bytes":6})",
                              R"({"schema":1,"files":2,"bytes":0})", R"({"schema":1,"files":2,"bytes":4294967297})",
                              R"({"schema":1,"files":2,"bytes":6,"files":3})", R"({"schema":2,"files":2,"bytes":6})"})
    {
        write(path, marker);
        CHECK(!originals::read_marker(runtime));
    }
    runtime.error = "invalid";
    CHECK(originals::marker(runtime).empty());
}

TEST(show24intl_originals_report_rejects_invalid_shape_values_and_paths)
{
    namespace originals = show24::originals;
    const fs::path base = LR"(C:\Synthetic Base)";
    const std::string row = R"({"path":"test/file.bin","group":"menus","state":"missing","expected":null,"found":null,"size":3,"where":"C:/Synthetic Base/test/file.bin"})";
    const auto report = [](const std::string& rows)
    {
        return R"({"schema":1,"complete":false,"checked":2,"bytes":6,"files":[)" + rows + "]}";
    };
    const auto valid = report(row);
    const auto test = [&](const auto& bytes) { return originals::parse_report(bytes, base, {2, 6}).has_value(); };
    CHECK(test(valid));
    CHECK(test(R"({"schema":1,"complete":true,"checked":2,"bytes":6,"files":[]})"));
    auto nullable = valid;
    nullable.replace(nullable.find("\"size\":3"), 8, "\"size\":null");
    CHECK(test(nullable));
    auto large = valid;
    large.replace(large.find("\"size\":3"), 8, "\"size\":999999.5");
    CHECK(test(large));
    CHECK(test(report(row.substr(0, row.size() - 1) + R"(,"source_state":"changed"})")));
    CHECK(test(report(row.substr(0, row.size() - 1) + R"(,"source_state":null})")));
    CHECK(!test(""));
    CHECK(!test(valid + " trailing"));
    CHECK(!test(valid + std::string(1, '\0')));
    CHECK(!test(valid + std::string(1024 * 1024, ' ')));
    CHECK(!test(report("")));
    CHECK(!test(report(row + "," + row)));
    for (const auto& [from, to] : std::initializer_list<std::pair<std::string_view, std::string_view>>{
        {"\"schema\":1", "\"schema\":2"}, {"\"schema\":1", "\"schema\":1,\"extra\":1"},
        {"\"schema\":1", "\"checked\":1"}, {"\"checked\":2", "\"checked\":0"}, {"\"checked\":2", "\"checked\":4097"},
        {"\"bytes\":6", "\"bytes\":2"}, {"\"bytes\":6", "\"bytes\":null"}, {"false", "true"},
        {"\"menus\"", "\"other\""}, {"\"missing\"", "\"available\""}, {"\"size\":3", "\"size\":true"},
        {"\"size\":3", "\"extra\":3"}, {"\"size\":3", "\"size\":3,\"source_state\":true"},
        {"\"size\":3", "\"size\":3,\"source_state\":\"available\""},
        {"\"expected\":null", "\"expected\":\"123\""}, {"\"found\":null", "\"found\":true"},
        {"test/file.bin", "../file.bin"}, {"test/file.bin", "test/CON.bin"},
        {"test/file.bin", "D:/file.bin"}, {"test/file.bin", "test\\\\file.bin"},
        {"test/file.bin", "test/file.bin:stream"}, {"C:/Synthetic Base", "C:/Other Base"},
        {"\"group\":\"menus\"", "\"path\":\"test/file.bin\""}})
    {
        auto invalid = valid;
        invalid.replace(invalid.find(from), from.size(), to);
        CHECK(!test(invalid));
    }
}

TEST(show24intl_originals_validates_and_pins_the_store_and_checks_space)
{
    namespace originals = show24::originals;
    fixture f;
    const auto store = originals::store(f.request.install);
    const play_request request{f.request.install, f.request.base};
    const originals::specification spec{2, 6};
    std::string inventory = R"({"schema":1,"complete":true,"bytes":6,"extra":true,"files":[)";
    for (int i = 0; i < 2; ++i)
    {
        const auto name = "file-" + std::to_string(i) + ".bin";
        write(store / name, "abc");
        if (i) inventory += ',';
        inventory += R"({"path":")" + name + R"(","size":3,"sha256":")" + std::string(abc_hash) + R"(","extra":true})";
    }
    inventory += "]}";
    CHECK(std::string_view(originals::prepare(request, spec, {}, {}).status) != "complete");
    write(store / "originals.json", inventory);
    {
        const auto complete = originals::prepare(request, spec, {}, {});
        CHECK(std::string_view(complete.status) == "complete");
        CHECK(complete.pins.size() == 2);
        CHECK(!DeleteFileW((store / "file-0.bin").c_str()));
    }
    CHECK(CreateHardLinkW((store / "link.bin").c_str(), (store / "file-0.bin").c_str(), nullptr));
    CHECK(std::string_view(originals::prepare(request, spec, {}, {}).status) != "complete");
    CHECK(fs::remove(store / "link.bin"));
    write(store / "file-0.bin", "xyz");
    // Same size but wrong bytes. Startup uses metadata only and never reaches
    // the builder, which this fixture has deliberately left unavailable.
    CHECK(std::string_view(originals::prepare(request, spec, {}, {}, false).status) == "complete");
    CHECK(std::string_view(originals::prepare(request, spec, {}, {}).status) != "complete");
    CHECK(!originals::enough_space({}, 100, 0));
    CHECK(!originals::enough_space(originals::space_margin + 74, 100, 25));
    CHECK(originals::enough_space(originals::space_margin + 75, 100, 25));
}
