#include "std_include.hpp"
#include "mods/roster_saves.hpp"
#include "test.hpp"
#include "input_fixtures.hpp"
#include "commands/folder_actions.hpp"
#include "commands/portable_data.hpp"
#include "migration/import.hpp"
#include "show23/setup_run.hpp"
#include "show23/input_paths.hpp"
#include "tools/archive.hpp"

#include <atomic>
#include <fstream>
#include <utils/finally.hpp>
#include <utils/wine_mount.hpp>
#include <winioctl.h>

namespace
{
    using namespace show23;
    constexpr auto allowance = 2ull * 1024 * 1024 * 1024;
    constexpr std::string_view abc_hash = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    constexpr std::array base_entries{"eboot.bin", "sce_sys/param.sfo", "FILELIST.BIN", "BOOT", "CROSS", "FLUX", "FRONTEND", "PS4", "sce_module",
        "sce_module/libc.prx", "sce_module/libSceFace.prx", "sce_module/libSceFios2.prx", "sce_module/libSceHand.prx", "sce_module/libSceS3DConversion.prx"};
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
            root = builds / (L"setup-fixture-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(++serial));
            if (!fs::create_directory(root)) throw std::runtime_error("Fixture directory already exists");
            request = {source_kind::automatic, root / "base", std::nullopt, root / "install"};
            options.inputs.base = options.inputs.update = {3, abc_hash};
            options.inputs.free_space = [](const auto&) { return allowance; };
            options.base.directories.fill(4);
            options.base.modules.fill({3, abc_hash});
            options.update = options.base;
            game(request.base, false);
        }

        ~fixture()
        {
            std::error_code ec;
            fs::remove_all(root, ec);
        }

        static void game(const fs::path& path, bool update)
        {
            write(path / "eboot.bin", "abc");
            write(path / "sce_sys" / "param.sfo", input_fixtures::sfo(update));
            write(path / (update ? "PATCHLIST.BIN" : "FILELIST.BIN"), "list");
            if (!update) fs::create_directory(path / "BOOT");
            for (const auto* name : directory_names) write(path / name / "asset.bin", "1234");
            for (const auto* name : module_names) write(path / "sce_module" / name, "abc");
        }

        fs::path marker() const { return request.install / "manifests" / "game-ready.txt"; }
        fs::path record() const { return request.install / "data" / "games" / "CUSA35521" / "game.json"; }
        setup_report run(const setup_progress& progress = {}) const { return run_setup(request, options, progress); }
    };

    bool has(const std::vector<finding>& findings, const std::string_view id, finding_state state,
             const std::string_view key = {}, const std::string_view value = {})
    {
        return std::ranges::any_of(findings, [&](const auto& item)
        {
            if (item.id != id || item.state != state) return false;
            if (key.empty()) return true;
            const auto field = item.values.find(std::string(key));
            if (field == item.values.end()) return false;
            const auto text = std::get_if<std::string>(&field->second);
            return text && *text == value;
        });
    }

    struct snapshot_entry
    {
        std::string bytes;
        bool directory;
        std::uint64_t size;
        std::uint64_t created;
        std::uint64_t written;
        bool operator==(const snapshot_entry&) const = default;
    };

    auto snapshot(const fs::path& path)
    {
        std::map<fs::path, snapshot_entry> result;
        const auto collect = [&](const fs::path& item, const bool directory)
        {
            const auto bytes = directory ? std::string{} : read(item);
            const auto pin = input_paths::inspect(item);
            FILETIME created{}, written{};
            // Windows can update last-access time on reads from the game and from this snapshot.
            CHECK(GetFileTime(pin.pins.back().get(), &created, nullptr, &written));
            const auto value = [](FILETIME stamp)
            {
                return (static_cast<std::uint64_t>(stamp.dwHighDateTime) << 32) | stamp.dwLowDateTime;
            };
            result.emplace(item.lexically_relative(path), snapshot_entry{bytes, directory, directory ? 0 : pin.length,
                value(created), value(written)});
        };
        collect(path, true);
        for (const auto& item : fs::recursive_directory_iterator(path)) collect(item.path(), item.is_directory());
        return result;
    }

    bool junction(const fs::path& link, const fs::path& target)
    {
        fs::create_directory(link);
        const auto substitute = L"\\??\\" + target.native();
        std::vector<wchar_t> paths(substitute.begin(), substitute.end());
        paths.push_back(L'\0');
        paths.insert(paths.end(), target.native().begin(), target.native().end());
        paths.push_back(L'\0');
        const auto bytes = [](std::size_t count) { return static_cast<WORD>(count * sizeof(wchar_t)); };
        struct header { DWORD tag; WORD length, reserved, substitute_at, substitute_len, print_at, print_len; };
        const header data{IO_REPARSE_TAG_MOUNT_POINT, static_cast<WORD>(8 + bytes(paths.size())), 0, 0,
            bytes(substitute.size()), bytes(substitute.size() + 1), bytes(target.native().size())};
        std::vector<char> buffer(sizeof(data) + bytes(paths.size()));
        std::memcpy(buffer.data(), &data, sizeof(data));
        std::memcpy(buffer.data() + sizeof(data), paths.data(), bytes(paths.size()));
        const input_paths::handle dest(CreateFileW(link.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        DWORD used{};
        return dest && DeviceIoControl(dest.get(), FSCTL_SET_REPARSE_POINT, buffer.data(),
            static_cast<DWORD>(buffer.size()), nullptr, 0, &used, nullptr);
    }
}

TEST(copied_launcher_ignores_a_junction_to_the_same_folder)
{
    fixture f;
    const auto launcher = f.root / "Launcher";
    const auto alias = f.root / "Alias";
    fs::create_directories(launcher / "show-pc");
    CHECK(junction(alias, launcher));
    const auto unlink = utils::finally([&] { RemoveDirectoryW(alias.c_str()); });
    const auto saved = migration::root_stamp(launcher / "show-pc");
    const auto current = migration::root_stamp(alias / "show-pc");
    CHECK(!saved.empty() && !current.empty());
    CHECK(migration::moved_from(saved, current).empty());
    CHECK(migration::moved_install(f.root / "Old", alias, launcher / "Install").empty());
}

TEST(roster_save_rejects_a_nested_reparse_point_in_a_folder_source)
{
    fixture f;
    const auto& root = f.root;
    const auto source = root / "source";
    const auto payload = source / "ROST0123456789ABCDEF";
    const auto outside = root / "outside";
    fs::create_directories(payload);
    fs::create_directory(outside);
    const auto link = payload / "linked";
    CHECK(junction(link, outside));
    const auto unlink = utils::finally([&] { RemoveDirectoryW(link.c_str()); });
    const auto target = root / "target";
    CHECK(roster_saves::install(target, source, false).error == "unsafe");
    CHECK(!fs::exists(target));
    CHECK(roster_saves::remove(source, "ROST0123456789ABCDEF", false) == "unsafe");
    CHECK(fs::exists(link) && fs::exists(outside));
}

TEST(portable_switch_refuses_source_and_destination_junctions_before_copy)
{
    fixture f;
    const auto source = f.root / "source";
    const auto destination = f.root / "destination";
    const auto outside = f.root / "outside";
    write(source / "user" / "settings.json", "new settings");
    write(outside / "settings.json", "outside settings");
    const auto before = snapshot(outside);

    CHECK(junction(source / "user" / "linked", outside));
    CHECK(commands::switch_data_root(source, destination, true, true) != nullptr);
    CHECK(!fs::exists(destination));
    CHECK(snapshot(outside) == before);
    CHECK(fs::remove(source / "user" / "linked"));

    fs::create_directory(destination);
    CHECK(junction(destination / "user", outside));
    CHECK(commands::switch_data_root(source, destination, true, true) != nullptr);
    CHECK(!fs::exists(destination / "portable.marker"));
    CHECK(snapshot(outside) == before);
}

TEST(portable_switch_copies_ordinary_user_data_and_updates_marker)
{
    fixture f;
    const auto local = f.root / "local";
    const auto portable = f.root / "portable";
    write(local / "user" / "settings.json", "new settings");
    write(local / "user" / "trace.log", "skip");
    write(local / "user" / "cef-data" / "cache", "skip");
    write(portable / "user" / "settings.json", "old settings");
    CHECK(commands::switch_data_root(local, portable, true, true) == nullptr);
    CHECK(read(portable / "user" / "settings.json") == "new settings");
    CHECK(!fs::exists(portable / "user" / "trace.log"));
    CHECK(!fs::exists(portable / "user" / "cef-data"));
    CHECK(fs::exists(portable / "portable.marker"));
    CHECK(commands::switch_data_root(portable, local, false, true) == nullptr);
    CHECK(!fs::exists(portable / "portable.marker"));
}

TEST(portable_switch_leaves_show26_and_its_saves_in_both_places)
{
    fixture f;
    const auto local = f.root / "local";
    const auto portable = f.root / "portable";
    const auto save = std::filesystem::path("data") / "games" / "show26" / "data" / "_sd" / "save.dat";
    write(local / "user" / "settings.json", "settings");
    write(local / save, "one season");
    write(portable / save, "another season");
    CHECK(commands::switch_data_root(local, portable, true, true) == nullptr);
    CHECK(read(portable / "user" / "settings.json") == "settings");
    CHECK(read(portable / save) == "another season");
    CHECK(read(local / save) == "one season");
}

TEST(portable_switch_takes_the_saves_of_outside_games_along)
{
    fixture f;
    const auto local = f.root / "local";
    const auto portable = f.root / "portable";
    write(local / "user" / "settings.json", "settings");
    write(local / "outside-saves" / "fixture1" / "gamedata" / "save.dat", "progress");
    write(local / "outside-saves" / "fixture1" / "season.log", "a save can have any name");
    write(local / "outside" / "fixture1" / "versions" / "0.5.0" / "program" / "Example.exe", "a download");
    write(portable / "outside-saves" / "fixture1" / "gamedata" / "save.dat", "older");
    CHECK(commands::switch_data_root(local, portable, true, true) == nullptr);
    CHECK(read(portable / "outside-saves" / "fixture1" / "gamedata" / "save.dat") == "progress");
    CHECK(read(portable / "outside-saves" / "fixture1" / "season.log") == "a save can have any name");
    CHECK(!fs::exists(portable / "outside"));
    // The old place keeps its files, and the way back brings the newer save along.
    CHECK(read(local / "outside-saves" / "fixture1" / "gamedata" / "save.dat") == "progress");
    write(portable / "outside-saves" / "fixture1" / "gamedata" / "save.dat", "further");
    CHECK(commands::switch_data_root(portable, local, false, true) == nullptr);
    CHECK(read(local / "outside-saves" / "fixture1" / "gamedata" / "save.dat") == "further");

    // A link among the saves stops the change before anything is selected.
    const auto elsewhere = f.root / "elsewhere";
    write(elsewhere / "file.txt", "not ours");
    CHECK(junction(local / "outside-saves" / "fixture1" / "linked", elsewhere));
    CHECK(commands::switch_data_root(local, portable, true, true) != nullptr);
    CHECK(!fs::exists(portable / "portable.marker"));
}

TEST(portable_switch_leaves_out_what_an_outside_game_copies_again_by_itself)
{
    const fixture f;
    const auto local = f.root / "local", portable = f.root / "portable";
    const auto data = fs::path("outside-saves") / "fixture1" / "dev_hdd0" / "game" / "TEST00016_R" / "USRDIR";
    for (const auto* name : {"MLBPS3_GD.WAD", "MLBPS3_GD.WAD.HDR", "MLBPS3_EXT.WAD", "MLBPS3_EXT.WAD.HDR"}) write(local / data / name, "from the player's own copy");
    write(local / data / "season.sav", "progress");
    write(local / "outside-saves" / "fixture1" / "MLBPS3_GD.WAD", "only a name"); // anywhere else it may be a save
    write(portable / data / "MLBPS3_GD.WAD", "there from before");
    CHECK(!commands::switch_data_root(local, portable, true, true));
    CHECK(read(portable / data / "season.sav") == "progress" && read(portable / "outside-saves" / "fixture1" / "MLBPS3_GD.WAD") == "only a name");
    std::size_t large{};
    for (const auto& entry : fs::recursive_directory_iterator(portable)) large += entry.path().filename() == "MLBPS3_EXT.WAD";
    CHECK(!large && fs::exists(local / data / "MLBPS3_EXT.WAD"));
}

TEST(portable_switch_never_overwrites_other_saves_of_outside_games)
{
    fixture f;
    const auto local = f.root / "local", portable = f.root / "portable";
    const auto here = local / "outside-saves", there = portable / "outside-saves";
    write(local / "user" / "settings.json", "settings");
    for (const auto* name : {"fixture1", "fixture2", "fixture3"}) write(here / name / "save.dat", "same");
    write(here / "fixture1" / "deep" / "season.dat", "mine");
    write(there / "fixture1" / "deep" / "season.dat", "other");  // differs
    write(there / "fixture1" / "save.dat", "same");
    write(there / "fixture2" / "save.dat", "same");              // the same
    write(there / "fixture3" / "save.dat", "same");
    write(there / "fixture3" / "more.dat", "only there");        // would be mixed
    write(there / "fixture4" / "save.dat", "nothing moves here");
    const auto names = [](const fs::path& folder)
    {
        std::vector<std::string> found;
        for (const auto& entry : fs::directory_iterator(folder)) found.push_back(entry.path().filename().string());
        std::ranges::sort(found);
        return found;
    };
    const auto kept = [&](const std::string& game)
    {
        for (const auto& name : names(there)) if (name.starts_with(game + ".kept-")) return there / name;
        return fs::path{};
    };
    // Every file with its content, without the folders' times: a rename and back changes those.
    const auto files = [](const fs::path& folder)
    {
        std::map<fs::path, std::string> found;
        for (const auto& entry : fs::recursive_directory_iterator(folder))
            found[entry.path().lexically_relative(folder)] = entry.is_directory() ? "folder" : read(entry.path());
        return found;
    };
    const auto before = files(portable), source = files(local);

    // Something has one of the saves there open, so they can't be kept: nothing changes, also not for fixture1.
    {
        const input_paths::handle open(CreateFileW((there / "fixture3" / "more.dat").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
            OPEN_EXISTING, 0, nullptr));
        CHECK(static_cast<bool>(open));
        CHECK(commands::switch_data_root(local, portable, true, true) != nullptr);
        CHECK(files(portable) == before && files(local) == source);
    }
    // They could be kept, but then a save can't be copied: the ones there get their place back.
    {
        const input_paths::handle open(CreateFileW((here / "fixture3" / "save.dat").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr));
        CHECK(static_cast<bool>(open));
        CHECK(commands::switch_data_root(local, portable, true, true) != nullptr);
    }
    {
        auto after = files(portable);
        for (const auto* added : {"user", "user/settings.json"}) after.erase(fs::path(added).make_preferred());
        CHECK(after == before && files(local) == source && !fs::exists(portable / "portable.marker"));
    }

    CHECK(commands::switch_data_root(local, portable, true, true) == nullptr);
    CHECK(names(there).size() == 6 && files(local) == source);
    CHECK(files(there / "fixture1") == files(here / "fixture1") && files(there / "fixture3") == files(here / "fixture3"));
    CHECK(read(kept("fixture1") / "deep" / "season.dat") == "other" && read(kept("fixture3") / "more.dat") == "only there");
    CHECK(kept("fixture2").empty() && read(there / "fixture4" / "save.dat") == "nothing moves here");
}

TEST(mod_folder_resolution_checks_identity_directory_type_and_links)
{
    fixture f;
    const auto install = f.request.install;
    const auto mods = install / "data" / "mods";
    const auto outside = f.root / "outside";
    write(mods / "Team Jerseys" / "pack.json", "{}");
    write(mods / "readme.txt", "fixture");
    write(mods / "Unlisted" / "readme.txt", "fixture");
    write(outside / "pack.json", "{}");
    CHECK(junction(mods / "Linked", outside));

    CHECK(commands::folder_actions::mod_folder(install, {}).directory);
    CHECK(commands::folder_actions::mod_folder(install, "Team Jerseys").directory);
    for (const auto* name : {"readme.txt", "Unlisted", "Linked", "../outside", "Team Jerseys/pack.json",
                            "Team Jerseys\\pack.json"})
        CHECK(!commands::folder_actions::mod_folder(install, name).directory);
    CHECK(!commands::folder_actions::mod_folder(f.root, {}).directory);
}

TEST(zip_output_refuses_a_linked_parent_before_making_descendants)
{
    fixture f;
    const auto staging = f.root / "staging";
    const auto outside = f.root / "outside";
    fs::create_directory(staging);
    write(outside / "keep.txt", "fixture");
    CHECK(junction(staging / "linked", outside));
    CHECK(!archive::create_output(staging, "linked/new/file.bin").file);
    CHECK(!fs::exists(outside / "new"));
    CHECK(read(outside / "keep.txt") == "fixture");
}

TEST(setup_in_place_publishes_record_before_marker_and_can_be_repeated_without_touching_sources)
{
    fixture f;
    f.request.update = f.root / "update";
    fixture::game(*f.request.update, true);
    const auto base = snapshot(f.request.base);
    const auto update = snapshot(*f.request.update);
    unsigned remembered = 0;
    f.options.remember = [&](const fs::path& where)
    {
        ++remembered;
        CHECK(input_paths::contains(where, f.request.install));
        CHECK(fs::is_regular_file(f.marker()) && fs::is_regular_file(f.record()));
        return true;
    };
    for (int attempt = 0; attempt < 2; ++attempt)
    {
        const auto result = f.run([&](const setup_report& progress)
        {
            if (progress.stages[index(setup_stage::finish)].state == stage_state::running)
            {
                CHECK(fs::is_regular_file(f.record()));
                CHECK(!fs::exists(f.marker()));
            }
        });
        CHECK(result.finished());
        CHECK(result.stages[index(setup_stage::unpack)].state == stage_state::not_needed);
        CHECK(has(result.stages[index(setup_stage::unpack)].findings, "unpack.inPlace", finding_state::passed));
        CHECK(inspect_game(f.request.install).state == record_state::ready);
    }
    fs::path source;
    const auto record = decode_game(read(f.record()), source);
    CHECK(record && record->base.version == "1.00" && record->update && record->update->version == "1.21");
    CHECK(record && record->base.executable_sha256 == abc_hash && record->base.executable_size == 3);
    CHECK(record && record->base.directories == f.options.base.directories && record->created_utc.ends_with('Z'));
    CHECK(record && input_paths::contains(record->base.path, f.request.base));
    CHECK(record && record->update && input_paths::contains(record->update->path, *f.request.update));
    CHECK(remembered == 2);
    CHECK(!remove_game_copy(f.request.install));
    CHECK(inspect_game(f.request.install).state == record_state::ready);
    CHECK(!fs::exists(f.request.install / "data/profiles/default/user"));
    CHECK(fs::is_directory(f.request.install / "data/profiles/default/server"));
    CHECK(fs::is_directory(f.request.install / "data/logs"));
    CHECK(snapshot(f.request.base) == base);
    CHECK(snapshot(*f.request.update) == update);
}

TEST(setup_in_place_can_stop_during_verification_without_replacing_an_existing_install)
{
    fixture f;
    CHECK(f.run().finished());
    const auto record = read(f.record());
    bool canceled = false;
    f.options.cancel = [&] { return canceled; };
    const auto interrupted = f.run([&](const setup_report& progress)
    {
        if (progress.stages[index(setup_stage::verify)].state == stage_state::running) canceled = true;
    });
    CHECK(interrupted.canceled && !interrupted.finished());
    CHECK(interrupted.stages[index(setup_stage::verify)].state == stage_state::stopped);
    CHECK(fs::exists(f.marker()) && read(f.record()) == record);
}

TEST(setup_without_unpacker_or_with_mixed_input_stops_without_creating_an_install)
{
    fixture f;
    f.options.inputs.free_space = [](const auto&) { return 4 * allowance; };
    const auto base = f.root / "base.pkg";
    const auto update = f.root / "update.pkg";
    write(base, input_fixtures::package());
    write(update, input_fixtures::package(input_fixtures::sfo(true)));
    f.options.remember = [](const auto&) { CHECK(false); return false; };
    for (const bool patch : {false, true})
    {
        auto request = f.request;
        if (patch) request.update = update;
        else request.base = base;
        const auto report = run_setup(request, f.options);
        const auto& unpack = report.stages[index(setup_stage::unpack)];
        CHECK(unpack.state == stage_state::stopped);
        CHECK(has(unpack.findings, patch ? "unpack.mixed" : "unpack.noProgram", finding_state::later));
        CHECK(!fs::exists(request.install));
    }
}

TEST(verify_in_place_names_each_missing_required_entry)
{
    fixture f;
    for (const auto* relative : base_entries)
    {
        const auto source = f.request.base / relative;
        fs::rename(source, f.root / "away");
        std::vector<finding> findings;
        verify_folder(f.request.base, false, f.options.inputs.base, f.options.base, findings);
        CHECK(has(findings, "verify.entry", finding_state::failed, "name", relative));
        fs::rename(f.root / "away", source);
    }
    const auto update = f.root / "update";
    fixture::game(update, true);
    for (const auto* relative : base_entries)
    {
        if (std::string_view(relative) == "BOOT") continue;
        if (std::string_view(relative) == "FILELIST.BIN") relative = "PATCHLIST.BIN";
        const auto source = update / relative;
        fs::rename(source, f.root / "away");
        std::vector<finding> findings;
        verify_folder(update, true, f.options.inputs.update, f.options.update, findings);
        CHECK(has(findings, "verify.entry", finding_state::failed, "name", relative));
        fs::rename(f.root / "away", source);
    }
}

TEST(verify_in_place_distinguishes_size_matches_shortfalls_and_extra_files_and_notices_module_sha)
{
    fixture f;
    write(f.request.base / "sce_module/libc.prx", "def");
    write(f.request.base / "PS4/asset.bin", "123");
    write(f.request.base / "FLUX/asset.bin", "123456");
    const auto report = f.run();
    const auto& findings = report.stages[index(setup_stage::verify)].findings;
    CHECK(has(findings, "verify.moduleDigest", finding_state::notice, "name", "libc.prx"));
    CHECK(has(findings, "verify.directory", finding_state::failed, "name", "PS4"));
    CHECK(has(findings, "verify.directory", finding_state::notice, "name", "FLUX"));
    CHECK(has(findings, "verify.directory", finding_state::passed, "name", "CROSS"));
    CHECK(!fs::exists(f.marker()));
    write(f.request.base / "PS4/asset.bin", "1234");
    CHECK(f.run().finished());
    write(f.request.base / "sce_module/libSceFace.prx", "x");
    const auto invalid = f.run();
    CHECK(has(invalid.stages[index(setup_stage::verify)].findings, "verify.moduleSize", finding_state::failed));
    CHECK(!fs::exists(f.marker()));
}

TEST(verify_runs_the_executable_hash_again_and_failed_publication_leaves_no_marker)
{
    fixture f;
    const auto report = f.run([&](const setup_report& progress)
    {
        if (progress.stages[index(setup_stage::verify)].state == stage_state::running)
            write(f.request.base / "eboot.bin", "xyz");
    });
    CHECK(has(report.stages[index(setup_stage::verify)].findings, "verify.executable", finding_state::failed));
    CHECK(!fs::exists(f.marker()));
    write(f.request.base / "eboot.bin", "abc");
    f.options.remember = [](const auto&) { return false; };
    CHECK(!f.run().finished());
    CHECK(fs::exists(f.record()) && !fs::exists(f.marker()));
    f.options.remember = {};
    CHECK(f.run().finished());
}

TEST(wine_mount_accepts_only_self_pointing_deck_paths)
{
    using namespace utils::nt;
    constexpr mount_id id{7, 0x100000002ull};
    for (const auto path : {LR"(Z:\)", LR"(Z:\home)", LR"(Z:\home\deck)", LR"(Z:\run)", LR"(Z:\run\media)"})
        CHECK(same_wine_mount(true, IO_REPARSE_TAG_MOUNT_POINT, path, id, path, id));
    constexpr auto path = LR"(Z:\home)";
    CHECK(same_wine_mount(true, IO_REPARSE_TAG_MOUNT_POINT, path, id, LR"(z:\HOME)", id));
    CHECK(!same_wine_mount(false, IO_REPARSE_TAG_MOUNT_POINT, path, id, path, id));
    CHECK(!same_wine_mount(true, IO_REPARSE_TAG_SYMLINK, path, id, path, id));
    CHECK(!same_wine_mount(true, 0x80000042, path, id, path, id));
    CHECK(!same_wine_mount(true, IO_REPARSE_TAG_MOUNT_POINT, path, id, LR"(Z:\mnt)", id));
    CHECK(!same_wine_mount(true, IO_REPARSE_TAG_MOUNT_POINT, path, id, path, {8, id.index}));
    CHECK(!same_wine_mount(true, IO_REPARSE_TAG_MOUNT_POINT, path, id, path, {7, 2}));
    CHECK(!same_wine_mount(true, IO_REPARSE_TAG_MOUNT_POINT, path, id, path, {7, id.index + 1}));
    CHECK(!same_wine_mount(true, IO_REPARSE_TAG_MOUNT_POINT, {}, id, {}, id));
}

TEST(wine_mount_refuses_c_drive_link_to_linux_mount_root)
{
    using namespace utils::nt;
    constexpr mount_id id{7, 42};
    CHECK(!same_wine_mount(true, IO_REPARSE_TAG_MOUNT_POINT, LR"(C:\Games)", id, LR"(Z:\mnt\d)", id));
}

TEST(verify_refuses_junctions_and_setup_does_not_write_through_install_junctions)
{
    fixture f;
    const auto outside = f.root / "unrelated";
    write(outside / "extra", "data");
    const auto link = f.request.base / "PS4" / "linked";
    CHECK(junction(link, outside));
    CHECK(input_paths::inspect(link).error == input_paths::path_error::reparse);
    std::vector<finding> findings;
    verify_folder(f.request.base, false, f.options.inputs.base, f.options.base, findings);
    CHECK(has(findings, "verify.tree", finding_state::failed));
    CHECK(!has(findings, "verify.directory", finding_state::notice, "name", "PS4"));
    CHECK(fs::remove(link));
    fs::create_directory(f.request.install);
    CHECK(junction(f.request.install / "data", f.request.base));
    CHECK(!f.run().finished());
    CHECK(!fs::exists(f.marker()));
    CHECK(!fs::exists(f.request.base / "games"));
    CHECK(fs::remove(f.request.install / "data"));
    CHECK(f.run().finished());
}

TEST(game_record_readiness_checks_saved_executable_size_without_hashing_and_reports_missing_paths)
{
    fixture f;
    CHECK(f.run().finished());
    write(f.request.base / "eboot.bin", "xyz");
    CHECK(inspect_game(f.request.install).state == record_state::ready);
    write(f.request.base / "eboot.bin", "too long");
    CHECK(inspect_game(f.request.install).state == record_state::invalid);
    fs::rename(f.request.base, f.root / "removed");
    const auto lost = inspect_game(f.request.install);
    CHECK(lost.state == record_state::invalid && input_paths::contains(lost.source_path, f.request.base));
    auto json = read(f.record());
    json.replace(json.find("in_place"), 8, "invalid");
    write(f.record(), json);
    const auto invalid = inspect_game(f.request.install);
    CHECK(invalid.state == record_state::invalid && !invalid.record && input_paths::contains(invalid.source_path, f.request.base));
}

TEST(game_record_copied_package_requires_both_local_folders_and_their_fingerprints)
{
    fixture f;
    const auto game = input_fixtures::package_title();
    const auto previous = f.root / "Previous Install";
    const auto old = game_directory(previous);
    const auto local = game_directory(f.request.install);
    const auto base = local / "base";
    const auto update = local / "update";
    fixture::game(base, false);
    fixture::game(update, true);
    game_record record{{old / "base", "1.00", 3, std::string(abc_hash), {4, 4, 4, 4}},
        game_folder{old / "update", "1.21", 3, std::string(abc_hash), {4, 4, 4, 4}}, "2026-11-20T12:00:00Z", true};
    write(f.record(), encode_game(record));
    std::string original;
    const auto offer = [&] { return package_copy(f.request.install, previous, game, original); };
    const auto check = [&]
    {
        const auto copy = offer();
        return copy && verify_package_copy(*copy, game);
    };
    CHECK(!offer());
    write(f.marker(), game.ready_text);
    CHECK(check());
    CHECK(!inspect_game(f.request.install).record);
    const auto original_record = read(f.record());
    CHECK(original_record == original);
    const auto alias = L"\\\\?\\" + (f.root / L"PREVIOUS INSTALL").native() + L"\\";
    CHECK(package_copy(f.request.install, alias, game, original));
    record.base.path = L"\\\\?\\" + (old / "BASE").native() + L"\\";
    write(f.record(), encode_game(record));
    CHECK(offer());
    record.base.path = old / "base";
    write(f.record(), original_record);
    const auto missing = f.root / "PREVIO~1";
    CHECK(!package_copy(f.request.install, missing, game, original));
    auto other_drive = previous.native();
    other_drive[0] = other_drive[0] == L'Z' ? L'Y' : L'Z';
    CHECK(!package_copy(f.request.install, other_drive, game, original));
    auto ambiguous = record;
    ambiguous.base.path = game_directory(missing) / "base";
    ambiguous.update->path = game_directory(missing) / "update";
    write(f.record(), encode_game(ambiguous));
    CHECK(!package_copy(f.request.install, missing, game, original));
    write(f.record(), original_record);
    fs::create_directories(old / "base");
    fs::create_directories(old / "update");
    std::wstring short_name(32768, L'\0');
    const auto count = GetShortPathNameW(previous.c_str(), short_name.data(), static_cast<DWORD>(short_name.size()));
    if (count && count < short_name.size())
    {
        short_name.resize(count);
        CHECK(package_copy(f.request.install, short_name, game, original));
    }
    fs::remove(old / "base");
    CHECK(junction(old / "base", base));
    CHECK(!offer());
    CHECK(fs::remove(old / "base"));
    write(update / "eboot.bin", "xy");
    CHECK(!offer());
    write(update / "eboot.bin", "xyz");
    CHECK(offer() && !check());
    write(update / "eboot.bin", "abc");
    write(base / "PS4/desktop.ini", "extra");
    CHECK(check());
    fs::remove(base / "PS4/desktop.ini");
    fs::remove(base / "PS4/asset.bin");
    CHECK(offer() && !check());
    write(base / "PS4/asset.bin", "123");
    CHECK(offer() && !check());
    write(base / "PS4/asset.bin", "1234");
    fs::rename(update, f.root / "unfinished");
    CHECK(!offer());
    fs::rename(f.root / "unfinished", update);
    fs::rename(base, f.root / "outside");
    CHECK(junction(base, f.root / "outside"));
    CHECK(!offer());
    CHECK(fs::remove(base));
    fs::rename(f.root / "outside", base);
    CHECK(check());
    CHECK(read(f.record()) == original_record);
    record.update->path = f.root / "external";
    write(f.record(), encode_game(record));
    CHECK(!offer());
    record.update->path = old / "update";
    record.base.executable_sha256.assign(64, '0');
    write(f.record(), encode_game(record));
    CHECK(!check());
}

TEST(check_inputs_budgets_two_gib_total_for_an_in_place_base_and_update)
{
    fixture f;
    f.request.update = f.root / "update";
    fixture::game(*f.request.update, true);
    const auto accepted = check_inputs(f.request, f.options.inputs);
    CHECK(accepted.passed() && accepted.needed_bytes == allowance);
    CHECK(has(accepted.findings, "install.space", finding_state::passed, "kind", "in_place"));
    f.options.inputs.free_space = [](const auto&) { return allowance - 1; };
    CHECK(!check_inputs(f.request, f.options.inputs).passed());
}
