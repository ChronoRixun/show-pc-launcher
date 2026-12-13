#include "test.hpp"
#include "mods/game_mods.hpp"
#include "show23/input_paths.hpp"
#include "tools/archive.hpp"
#include "updater/runtime_archive.hpp"
#include "updater/versioned_update_files.hpp"

#include <versions/records.hpp>
#include <Windows.h>
#include <miniz.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <stdexcept>
#include <utility>

namespace
{
    namespace fs = std::filesystem;
    namespace update = versioned_update_files;

    struct update_fixture
    {
        fs::path root = fs::temp_directory_path() / ("show23-update-" + versions::request_id());

        update_fixture()
        {
            if (!fs::create_directory(root)) throw std::runtime_error("Could not create update fixture.");
        }

        ~update_fixture()
        {
            std::error_code error;
            fs::remove_all(root, error);
        }

        void write(std::string_view name, std::string_view data)
        {
            const auto path = root / name;
            fs::create_directories(path.parent_path());
            std::ofstream file(path, std::ios::binary);
            file << data;
            if (!file) throw std::runtime_error("Could not write update fixture.");
        }

        static std::string inventory_for(std::string_view launcher)
        {
            return versions::encode(versions::inventory{"0.1.4", "stable", 1,
                {{versions::launcher_exe, versions::sha256(launcher), launcher.size()}}, {}});
        }

        void complete(std::string_view name, std::string_view launcher = "exe")
        {
            const auto folder = std::string(name) + '/';
            write(folder + versions::launcher_exe, launcher);
            write(folder + "version.txt", inventory_for(launcher));
        }

        fs::path zip(std::initializer_list<std::pair<std::string, std::string>> entries, mz_uint flags = 0)
        {
            const auto path = root / ".download-12/archive.zip";
            fs::create_directories(path.parent_path());
            FILE* file{};
            if (_wfopen_s(&file, path.c_str(), L"wb") != 0 || !file)
                throw std::runtime_error("Could not create fixture ZIP.");
            mz_zip_archive archive{};
            bool good = mz_zip_writer_init_cfile(&archive, file, flags);
            if (good)
            {
                for (const auto& [name, bytes] : entries)
                    good = good && mz_zip_writer_add_mem(&archive, name.c_str(), bytes.data(), bytes.size(), 0);
                good = good && mz_zip_writer_finalize_archive(&archive);
                mz_zip_writer_end(&archive);
            }
            fclose(file);
            if (!good) throw std::runtime_error("Could not write fixture ZIP.");
            return path;
        }

        fs::path launcher_zip()
        {
            const std::string slot = "show-pc-0.1.4-win64-native-portable/show-pc/versions/0.1.4/";
            return zip({{slot + versions::launcher_exe, "exe"}, {slot + "version.txt", inventory_for("exe")}});
        }
    };

    bool allow_case_variants(const fs::path& folder)
    {
        const auto access = FILE_WRITE_ATTRIBUTES | FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY | FILE_DELETE_CHILD;
        const show23::input_paths::handle directory(CreateFileW(folder.c_str(), access,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS, nullptr));
        ULONG sensitive = 1;
        return SetFileInformationByHandle(directory.get(), FileCaseSensitiveInfo, &sensitive, sizeof(sensitive)) != FALSE;
    }
}

TEST(versioned_updates_include_archive_expansion_and_round_up_disk_margin)
{
    CHECK(!update::has_space(110, 60, 41));
    CHECK(!update::has_space(111, 60, 41));
    CHECK(update::has_space(112, 60, 41));
    CHECK(!update::has_space(std::numeric_limits<std::uint64_t>::max(),
        std::numeric_limits<std::uint64_t>::max(), 1));
}

TEST(versioned_updates_reuse_only_fully_verified_slots)
{
    update_fixture fixture;
    fixture.complete("0.1.4");
    fixture.complete("0.1.4~2");
    CHECK(update::verified_slot(fixture.root, "0.1.4") == "0.1.4");
    fixture.write("0.1.4/show-pc-launcher.exe", "bad");
    CHECK(update::verified_slot(fixture.root, "0.1.4") == "0.1.4~2");
    fixture.write("0.1.4~2/extra.txt", "unlisted");
    CHECK(!update::verified_slot(fixture.root, "0.1.4"));
}

TEST(versioned_updates_clean_only_idle_recognized_work_directories)
{
    update_fixture fixture;
    fixture.complete("0.1.4");
    fixture.write("0.1.5.partial/.writing", "");
    fixture.write("0.1.6.partial/.writing", "");
    fixture.write(".download-12/archive.zip", "partial bytes");
    fixture.write(".download-personal/keep.txt", "keep");
    fixture.write("mine.partial/keep.txt", "keep");
    const auto marker = fixture.root / "0.1.6.partial/.writing";
    const auto handle = CreateFileW(marker.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(handle != INVALID_HANDLE_VALUE);
    update::cleanup(fixture.root);
    CHECK(fs::exists(marker));
    if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
    CHECK(!fs::exists(fixture.root / "0.1.5.partial"));
    CHECK(!fs::exists(fixture.root / ".download-12"));
    CHECK(fs::exists(fixture.root / "0.1.4/version.txt"));
    CHECK(fs::exists(fixture.root / ".download-personal/keep.txt"));
    CHECK(fs::exists(fixture.root / "mine.partial/keep.txt"));
    update::cleanup(fixture.root);
    CHECK(!fs::exists(marker));
}

TEST(versioned_updates_publish_only_the_verified_subtree_beside_a_damaged_slot)
{
    update_fixture fixture;
    fixture.write("0.1.4/show-pc-launcher.exe", "old");
    fixture.write("0.1.4~/sentinel", "outside");
    fixture.write("manual/player.txt", "keep");
    fixture.write(".download-12/launcher.json", "receipt");
    const std::string dll = "runtime/0.1.4/emulator/libc++.dll";
    const versions::inventory inventory{"0.1.4", "stable", 1,
        {{versions::launcher_exe, versions::sha256("exe"), 3}, {dll, versions::sha256("dll"), 3}}, {}};
    const std::string prefix = "show-pc-0.1.4-win64-native-portable/";
    const auto slot = prefix + "show-pc/versions/0.1.4/";
    const auto zip = fixture.zip({{prefix + "manual/player.txt", "new"}, {prefix + "show-pc.exe", "new"},
        {slot + versions::launcher_exe, "exe"}, {slot + dll, "dll"}, {slot + "version.txt", versions::encode(inventory)}});

    update::partial_slot partial(fixture.root, "0.1.4");
    CHECK(partial.extract(zip, [] { return false; }).empty());
    CHECK(fs::exists(fixture.root / "0.1.4.partial/.writing"));
    update::remove_transient(fixture.root / "0.1.4.partial");
    CHECK(fs::exists(fixture.root / "0.1.4.partial/.writing"));
    CHECK(!fs::exists(fixture.root / "0.1.4.partial/manual/player.txt"));
    CHECK(!fs::exists(fixture.root / "0.1.4.partial/show-pc.exe"));

    std::string folder;
    CHECK(partial.publish(fixture.root / ".download-12/launcher.json", {}, folder).empty());
    CHECK(folder == "0.1.4~2");
    CHECK(versions::verify(fixture.root / "0.1.4~2", versions::check_mode::full));
    CHECK(versions::read_record(fixture.root / "0.1.4~2" / dll) == "dll");
    CHECK(versions::read_record(fixture.root / "0.1.4~2.launcher.json") == "receipt");
    CHECK(versions::read_record(fixture.root / "0.1.4/show-pc-launcher.exe") == "old");
    CHECK(versions::read_record(fixture.root / "manual/player.txt") == "keep");
    CHECK(!fs::exists(fixture.root / "0.1.4.partial"));
}

TEST(versioned_updates_reject_an_unsafe_file_in_the_selected_subtree)
{
    update_fixture fixture;
    const std::string slot = "show-pc-0.1.4-win64-native-portable/show-pc/versions/0.1.4/";
    const auto zip = fixture.zip({{slot + "../user.txt", "injected"}});
    update::partial_slot partial(fixture.root, "0.1.4");
    CHECK(!partial.extract(zip, [] { return false; }).empty());
    CHECK(!fs::exists(fixture.root / "user.txt"));
    CHECK(!fs::exists(fixture.root / "0.1.4.partial"));
}

TEST(versioned_updates_validate_names_in_skipped_entries_before_creating_the_slot)
{
    update_fixture fixture;
    const std::string slot = "show-pc-0.1.4-win64-native-portable/show-pc/versions/0.1.4/";
    const auto zip = fixture.zip({{slot + versions::launcher_exe, "exe"}, {slot + "version.txt", fixture.inventory_for("exe")},
        {"manual/reserved/NUL.txt", ""}});
    update::partial_slot partial(fixture.root, "0.1.4");
    CHECK(!partial.extract(zip, [] { return false; }).empty());
    CHECK(!fs::exists(fixture.root / "0.1.4.partial"));
}

TEST(runtime_zip_checks_all_names_before_any_output)
{
    update_fixture fixture;
    const set_manifest::manifest set{"show23", "1.0.0", release_channel::channel::stable, "0.2.9", {}};
    const auto output = fixture.root / "stage" / "server";
    for (const auto* name : {"team\\jerseys.bin", "team:stream", "D:/folder", "team/../jerseys.bin", "team/./jerseys.bin",
                            "team//jerseys.bin", "team/PRN .txt", "team/COM\xc2\xb9.txt", "team/CONOUT$", "team/trailing./",
                            "team/trailing /", "team/line\nbreak", "team/del\x7f", "team/invalid\xff"})
    {
        const auto zip = fixture.zip({{"olserver.py", "fixture"}, {name, ""}});
        {
            game_channel::runtime_archive runtime;
            CHECK(runtime.load(zip, set, parts::id::server) == "A runtime package contains an invalid or unsafe entry.");
            CHECK(!runtime.extract(output).empty());
        }
        CHECK(!fs::exists(output.parent_path()));
        // The launcher's own archives keep strict UTF-8 names with '/' separators; the message names the entry.
        CHECK(archive::extract_zip(zip, output).starts_with("The mod ZIP contains "));
        CHECK(!fs::exists(output.parent_path()));
    }
    const auto zip = fixture.zip({{"replies/", ""}, {"replies/content.bin", "fixture"}});
    game_channel::runtime_archive runtime;
    CHECK(runtime.load(zip, set, parts::id::server).empty());
    CHECK(runtime.extract(output).empty());
    CHECK(versions::read_record(output / "replies/content.bin") == "fixture");
}

TEST(mod_zip_preflights_each_budget_and_preserves_destination_space)
{
    update_fixture fixture;
    const auto zip = fixture.zip({{"pack.json", "{}"}, {"uniforms/home.bin", "abc"}, {"uniforms/away.bin", "def"}});
    const auto staging = fixture.root / "mods" / ".import-fixture";
    for (const auto limits : {archive::zip_limits{2, 3, 8, 0}, archive::zip_limits{3, 2, 8, 0},
                             archive::zip_limits{3, 3, 7, 0}, archive::zip_limits{3, 3, 8, UINT64_MAX}})
    {
        CHECK(!archive::extract_zip(zip, staging, limits).empty());
        CHECK(!fs::exists(staging.parent_path()));
    }
    CHECK(archive::extract_zip(zip, staging, {3, 3, 8, 0}).empty());
    CHECK(versions::read_record(staging / "uniforms/home.bin") == "abc");
}

TEST(zip_reader_caps_metadata_and_entries_for_zip_and_zip64)
{
    for (const auto flags : {0u, static_cast<mz_uint>(MZ_ZIP_FLAG_WRITE_ZIP64)})
    {
        update_fixture fixture;
        const auto zip = fixture.zip({{"one", "a"}, {"two", "b"}}, flags);
        archive::zip_limits limits;
        limits.entries = 1;
        archive::zip_reader counted;
        CHECK(counted.open(zip, limits) == archive::zip_open::too_many_entries);
        CHECK(counted.count() == 0);
        limits.entries = 2;
        limits.metadata_bytes = 97;
        archive::zip_reader bounded;
        CHECK(bounded.open(zip, limits) == archive::zip_open::metadata_limit);
        CHECK(bounded.count() == 0);
        limits.metadata_bytes = 98;
        const auto staging = fixture.root / "unpacked";
        CHECK(archive::extract_zip(zip, staging, limits).empty());
        CHECK(versions::read_record(staging / "two") == "b");
    }
}

TEST(zip_reader_rejects_a_central_directory_offset_outside_the_file)
{
    update_fixture fixture;
    const auto zip = fixture.zip({{"one", "a"}});
    std::fstream file(zip, std::ios::in | std::ios::out | std::ios::binary);
    file.seekp(-6, std::ios::end);
    const char outside[] = {0, 0, 1, 0};
    file.write(outside, sizeof(outside));
    file.close();
    archive::zip_reader reader;
    CHECK(reader.open(zip) == archive::zip_open::invalid);
    CHECK(reader.count() == 0);
}

TEST(mod_import_rejects_an_out_of_budget_zip_directory_declaration)
{
    update_fixture fixture;
    const auto zip = fixture.zip({{"New/pack.json", "{}"}, {"New/content.bin", "abc"}});
    std::fstream file(zip, std::ios::in | std::ios::out | std::ios::binary);
    file.seekp(-10, std::ios::end);
    const char beyond_budget[] = {1, 0, 0, 1};
    file.write(beyond_budget, sizeof(beyond_budget));
    file.close();
    const auto install = fixture.root / "install";
    fs::create_directory(install);
    std::string error;
    CHECK(!game_mods::import(install, zip, true, error));
    CHECK(error == "The mod ZIP central directory is too large.");
}

TEST(mod_import_removes_owned_staging_after_refusal_and_accepts_a_pack)
{
    update_fixture fixture;
    const auto install = fixture.root / "install";
    const auto mods = game_mods::mods_folder(install);
    fixture.write("install/data/mods/Installed/pack.json", "{}");
    std::string error;
    const auto invalid = fixture.zip({{"New/pack.json", "{}"}, {"New/content.bin", "abc"},
        {"New/content.bin", "duplicate"}});
    CHECK(!game_mods::import(install, invalid, true, error));
    CHECK(!error.empty());
    CHECK(std::distance(fs::directory_iterator(mods), fs::directory_iterator()) == 1);
    CHECK(versions::read_record(mods / "Installed" / "pack.json") == "{}");
    const auto valid = fixture.zip({{"New/pack.json", "{}"}, {"New/content.bin", "abc"}});
    CHECK(game_mods::import(install, valid, true, error) == "New");
    CHECK(versions::read_record(mods / "New" / "content.bin") == "abc");
}

TEST(mod_loader_builds_a_relative_ordered_manifest_and_accepts_legacy_metadata)
{
    update_fixture fixture;
    const auto install = fixture.root / "install";
    const auto base = fixture.root / "base";
    fixture.write("base/Pool/Cuba/home.tex", "cuba");
    fixture.write("install/data/mods/Alpha/pack.json",
        R"({"name":"Translation","files":[{"path":"PS4/text.bin","source":"es/text.bin"}]})");
    fixture.write("install/data/mods/Alpha/es/text.bin", "translated");
    fixture.write("install/data/mods/Beta/pack.json",
        R"({"redirects":[{"path":"PS4/Text.bin","source":"Pool/Cuba/home.tex"},{"path":"PS4/BOS","source":"Pool/Cuba"}]})");
    fixture.write("install/data/mods/Legacy/pack.json", R"({"name":"Legacy metadata"})");
    fixture.write("install/data/mods/load-order.txt", "+Beta\n+Legacy\n+Alpha\n");
    std::string error;
    CHECK(game_mods::build_overlay(install, base, error)->manifest ==
        "BBMODS1\nR\tPS4/Text.bin\tPool/Cuba/home.tex\nR\tPS4/BOS\tPool/Cuba\nF\tPS4/text.bin\tAlpha/es/text.bin\n");
    CHECK(game_mods::set_enabled(install, "Beta", false, error, base));
    CHECK(game_mods::build_overlay(install, base, error)->manifest == "BBMODS1\nF\tPS4/text.bin\tAlpha/es/text.bin\n");
    CHECK(game_mods::set_enabled(install, "Alpha", false, error, base));
    CHECK(game_mods::build_overlay(install, base, error)->manifest.empty());
}

TEST(mod_loader_maps_game_shaped_metadata_packs_in_stable_order)
{
    update_fixture fixture;
    const auto install = fixture.root / "install";
    const auto base = fixture.root / "base";
    fixture.write("base/PS4/stock.bin", "stock");
    fixture.write("base/CROSS/stock.bin", "stock");
    fixture.write("base/notes", "not a game folder");
    fixture.write("install/data/mods/Auto/pack.json", R"({"name":"Translation"})");
    fixture.write("install/data/mods/Auto/ps4/UI/FRONTEND/FRONTEND.LANG_EN", "translated");
    fixture.write("install/data/mods/Auto/cross/other.bin", "replacement");
    fixture.write("install/data/mods/Auto/notes/readme.txt", "not an overlay");
    fixture.write("install/data/mods/Auto/readme.txt", "not an overlay");

    const auto packs = game_mods::list(install, base);
    CHECK(packs.size() == 1 && packs[0].files == 5 && packs[0].auto_mapped == 2 && !packs[0].no_op);
    std::string error;
    const auto selected = game_mods::build_overlay(install, base, error);
    CHECK(selected && selected->manifest == "BBMODS1\nF\tcross/other.bin\tAuto/cross/other.bin\n"
        "F\tps4/UI/FRONTEND/FRONTEND.LANG_EN\tAuto/ps4/UI/FRONTEND/FRONTEND.LANG_EN\n");
    CHECK(selected && selected->packs == std::vector<std::string>{"Auto"} && selected->skipped.empty());
}

TEST(mod_loader_reports_no_op_packs_without_selecting_them_for_match_data)
{
    update_fixture fixture;
    const auto install = fixture.root / "install";
    const auto base = fixture.root / "base";
    fixture.write("base/PS4/stock.bin", "stock");
    fixture.write("install/data/mods/Empty/pack.json", "{}");
    fixture.write("install/data/mods/Empty/notes/readme.txt", "outside the game layout");
    fixture.write("install/data/mods/Explicit/pack.json", R"({"files":[]})");
    fixture.write("install/data/mods/Explicit/PS4/replacement.bin", "never auto-map");
    fixture.write("install/data/mods/Redirects/pack.json", R"({"redirects":[]})");
    fixture.write("install/data/mods/Redirects/PS4/replacement.bin", "never auto-map");

    const auto packs = game_mods::list(install, base);
    CHECK(packs.size() == 3);
    for (const auto& pack : packs)
        CHECK(pack.no_op && !pack.auto_mapped && pack.error.empty());
    std::string error;
    const auto selected = game_mods::build_overlay(install, base, error);
    CHECK(selected && selected->manifest.empty() && selected->packs.empty());
    CHECK(selected && selected->skipped.size() == 3);
    if (selected)
        for (const auto& pack : selected->skipped)
            CHECK(pack.no_op && pack.reason.find("doesn't replace any game files") != std::string::npos);
    CHECK(game_mods::set_enabled(install, "Explicit", false, error, base));
    CHECK(game_mods::set_enabled(install, "Explicit", true, error, base));
}

TEST(mod_loader_rejects_unsafe_auto_mapped_paths)
{
    update_fixture fixture;
    const auto install = fixture.root / "install";
    const auto base = fixture.root / "base";
    const auto pack = std::string("install/data/mods/Unsafe/");
    fixture.write("base/PS4/stock.bin", "stock");
    fixture.write(pack + "pack.json", "{}");
    fixture.write(pack + "PS4/good.bin", "valid");
    // Each component is legal on Windows but the complete game-relative path exceeds 480 bytes.
    const auto component = std::string(120, 'a') + '/';
    const auto long_path = fs::path(show23::input_paths::extended(
        fixture.root / (pack + "PS4/" + component + component + component + component + "bad.bin")));
    fs::create_directories(long_path.parent_path());
    { std::ofstream output(long_path); output << "unsafe path"; CHECK(output.good()); }

    const auto packs = game_mods::list(install, base);
    CHECK(packs.size() == 1 && packs[0].error.find("unsafe path") != std::string::npos && !packs[0].no_op);
    std::string error;
    const auto selected = game_mods::build_overlay(install, base, error);
    CHECK(selected && selected->manifest.empty() && selected->skipped.size() == 1);
    std::error_code ignored;
    fs::remove_all(fs::path(show23::input_paths::extended(fixture.root / pack)), ignored);
}

TEST(mod_loader_rejects_case_insensitive_duplicates_in_an_auto_mapped_tree)
{
    update_fixture fixture;
    const auto install = fixture.root / "install";
    const auto base = fixture.root / "base";
    fixture.write("base/PS4/stock.bin", "stock");
    fixture.write("install/data/mods/Duplicate/pack.json", "{}");
    const auto tree = game_mods::mods_folder(install) / "Duplicate/PS4";
    fs::create_directories(tree);
    if (!allow_case_variants(tree))
    {
        // Volumes without case-sensitive directories still exercise the import refusal.
        const auto zip = fixture.zip({{"pack.json", "{}"}, {"PS4/Text.bin", "one"}, {"PS4/text.bin", "two"}});
        std::string error;
        CHECK(!game_mods::import(install, zip, true, error, base));
        return;
    }
    fixture.write("install/data/mods/Duplicate/PS4/Text.bin", "one");
    fixture.write("install/data/mods/Duplicate/PS4/text.bin", "two");
    CHECK(std::distance(fs::directory_iterator(tree), fs::directory_iterator()) == 2);
    std::string error;
    const auto selected = game_mods::build_overlay(install, base, error);
    CHECK(selected && selected->manifest.empty() && selected->skipped.size() == 1 &&
        selected->skipped.front().reason.find("more than once") != std::string::npos);
}

TEST(mod_loader_warns_about_missing_explicit_destinations_without_dropping_entries)
{
    update_fixture fixture;
    const auto install = fixture.root / "install";
    const auto base = fixture.root / "base";
    fs::create_directories(base / "PS4");
    allow_case_variants(base / "PS4");
    fixture.write("base/PS4/Stock.bin", "stock");
    const auto add = [&](const std::string& name, std::string_view json)
    {
        const auto prefix = "install/data/mods/" + name + '/';
        fixture.write(prefix + "pack.json", json);
        fixture.write(prefix + "file.bin", "pack payload");
    };
    add("All", R"({"files":[{"path":"PS4/a","source":"file.bin"},{"path":"PS4/b","source":"file.bin"},
        {"path":"PS4/c","source":"file.bin"},{"path":"PS4/d","source":"file.bin"}]})");
    add("Case", R"({"files":[{"path":"ps4/sTOCK.bin","source":"file.bin"}]})");
    add("Mixed", R"({"files":[{"path":"PS4/Stock.bin","source":"file.bin"},
        {"path":"PS4/new.bin","source":"file.bin"}]})");
    add("One", R"({"files":[{"path":"UI/FRONTEND/FRONTEND.LANG_EN","source":"file.bin"}]})");
    add("Redirect", R"({"files":[{"path":"PS4/new.bin","source":"file.bin"}],
        "redirects":[{"path":"PS4/Redirect.bin","source":"PS4/Stock.bin"}]})");
    // More missing paths than the old preview showed: the list now carries every one of them.
    add("Many", R"({"files":[{"path":"PS4/m0","source":"file.bin"},{"path":"PS4/m1","source":"file.bin"},
        {"path":"PS4/m2","source":"file.bin"},{"path":"PS4/m3","source":"file.bin"},
        {"path":"PS4/m4","source":"file.bin"},{"path":"PS4/m5","source":"file.bin"},
        {"path":"PS4/m6","source":"file.bin"},{"path":"PS4/m7","source":"file.bin"}]})");

    const auto packs = game_mods::list(install, base);
    // Load order is alphabetical here: All, Case, Many, Mixed, One, Redirect.
    const std::array<std::uint32_t, 6> counts{4, 0, 8, 1, 1, 1};
    CHECK(packs.size() == counts.size());
    for (std::size_t i = 0; i < (std::min)(packs.size(), counts.size()); ++i)
    {
        CHECK(packs[i].missing_destination_count == counts[i]);
        CHECK(packs[i].missing_destinations.size() == counts[i]);
        CHECK(packs[i].no_op == (i == 0 || i == 2 || i == 4));
        CHECK(packs[i].error.empty());
    }
    std::string error;
    const auto selected = game_mods::build_overlay(install, base, error);
    CHECK(selected && selected->packs.size() == counts.size() && selected->skipped.empty());
    CHECK(selected && selected->manifest.find("F\tUI/FRONTEND/FRONTEND.LANG_EN\tOne/file.bin\n") != std::string::npos);
    CHECK(selected && selected->manifest.find("F\tPS4/d\tAll/file.bin\n") != std::string::npos);
}

TEST(mod_loader_warns_about_enabled_roster_packs_per_game_without_dropping_entries)
{
    update_fixture fixture;
    const auto install = fixture.root / "install";
    const auto base = fixture.root / "base";
    fixture.write("base/FRONTEND/STATS/ROSTER.DAT", "default");
    fixture.write("base/FRONTEND/STATS/ROSTER_LIVE.DAT", "live");
    fixture.write("base/FRONTEND/STATS/ROSTER_MTO.DAT", "mto");
    const auto add = [&](std::string_view name, std::string_view json)
    {
        const auto prefix = "install/data/mods/" + std::string(name) + '/';
        fixture.write(prefix + "pack.json", json);
    };
    add("Automatic Default", "{}");
    fixture.write("install/data/mods/Automatic Default/Frontend/Stats/Roster.Dat", "pack payload");
    add("Both", R"({"files":[{"path":"FRONTEND/STATS/ROSTER.DAT","source":"file.bin"}],
        "redirects":[{"path":"frontend/stats/roster_live.dat","source":"FRONTEND/STATS/ROSTER_MTO.DAT"}]})");
    fixture.write("install/data/mods/Both/file.bin", "pack payload");
    add("Default Redirect", R"({"redirects":[{"path":"frontend\\stats\\roster.dat",
        "source":"FRONTEND/STATS/ROSTER_MTO.DAT"}]})");
    add("Disabled", R"({"redirects":[{"path":"FRONTEND/STATS/ROSTER.DAT","source":"FRONTEND/STATS/ROSTER_MTO.DAT"}]})");
    add("Live Redirect", R"({"redirects":[{"path":"FRONTEND/STATS/ROSTER_LIVE.DAT",
        "source":"FRONTEND/STATS/ROSTER_MTO.DAT"}]})");
    add("Other Paths", R"({"redirects":[
        {"path":"FRONTEND/STATS/ROSTER_MTO.DAT","source":"FRONTEND/STATS/ROSTER_MTO.DAT"},
        {"path":"PS4/FRONTEND/STATS/ROSTER.DAT","source":"FRONTEND/STATS/ROSTER_MTO.DAT"}]})");

    std::string error;
    CHECK(game_mods::set_enabled(install, "Disabled", false, error, base));
    constexpr std::array names{"Automatic Default", "Both", "Default Redirect", "Disabled", "Live Redirect", "Other Paths"};
    const auto check = [&](std::string_view game, const std::array<bool, names.size()>& warnings)
    {
        const auto packs = game_mods::list(install, base, game);
        CHECK(packs.size() == names.size());
        for (std::size_t i = 0; i < (std::min)(packs.size(), names.size()); ++i)
        {
            CHECK(packs[i].name == names[i]);
            CHECK(packs[i].error.empty());
            CHECK(packs[i].roster_warning == warnings[i]);
        }
    };
    check("show23", {true, false, true, false, false, false});
    check("show24", {true, false, true, false, true, false});
    const auto selected = game_mods::build_overlay(install, base, error);
    CHECK(selected && selected->skipped.empty() && selected->packs.size() == names.size() - 1);
    CHECK(selected && selected->manifest.find("R\tfrontend/stats/roster.dat\tFRONTEND/STATS/ROSTER_MTO.DAT\n") != std::string::npos);
}

TEST(mod_loader_rejects_invalid_imports_and_skips_invalid_packs_at_play)
{
    update_fixture fixture;
    const auto install = fixture.root / "install";
    const auto base = fixture.root / "base";
    fixture.write("base/cuba.tex", "stock");
    const std::array bad{
        R"({"files":[{"path":"PS4/name","source":"../outside"}]})",
        R"({"redirects":[{"path":"PS4/name","source":"C:/outside"}]})",
        R"({"redirects":[{"path":"/data/name","source":"cuba.tex"}]})",
        R"({"redirects":[{"path":"PS4/name","source":"NUL.txt"}]})",
        R"({"redirects":[{"path":"PS4/name","source":"missing.tex"}]})",
        R"({"redirects":[{"path":"PS4/BOS","source":"cuba.tex"},{"path":"ps4/bos","source":"cuba.tex"}]})",
        R"({"files":[{"path":"PS4/name","source":"missing.tex"}]})",
        R"({"files":{}})",
        "{"
    };
    std::string error;
    for (const auto* json : bad)
    {
        const auto zip = fixture.zip({{"Bad/pack.json", json}});
        CHECK(!game_mods::import(install, zip, true, error, base));
        CHECK(!error.empty());
    }
    fixture.write("install/data/mods/Edited/pack.json", bad.front());
    fixture.write("install/data/mods/Valid/pack.json",
        R"({"redirects":[{"path":"PS4/name","source":"cuba.tex"}]})");
    const auto selected = game_mods::build_overlay(install, base, error);
    CHECK(selected && error.empty());
    CHECK(selected && selected->manifest == "BBMODS1\nR\tPS4/name\tcuba.tex\n");
    CHECK(selected && selected->packs == std::vector<std::string>{"Valid"});
    CHECK(selected && selected->skipped.size() == 1 && selected->skipped.front().name == "Edited" &&
        !selected->skipped.front().reason.empty());
    const auto mods = game_mods::list(install, base);
    CHECK(mods.size() == 2 && !mods.front().error.empty());
    CHECK(game_mods::set_enabled(install, "Edited", false, error, base));
    CHECK(!game_mods::set_enabled(install, "Edited", true, error, base));
    CHECK(game_mods::build_overlay(install, base, error)->skipped.empty());
}

TEST(versioned_updates_preserve_different_valid_same_tag_bytes_and_their_receipt)
{
    update_fixture fixture;
    fixture.complete("0.1.4", "old");
    fixture.write("0.1.4.launcher.json", "original receipt");
    fixture.write(".download-12/launcher.json", "new receipt");
    CHECK(versions::verify(fixture.root / "0.1.4", versions::check_mode::full));

    update::partial_slot partial(fixture.root, "0.1.4");
    CHECK(partial.extract(fixture.launcher_zip(), [] { return false; }).empty());
    std::string folder;
    versions::pointer arrival;
    arrival.current = "0.1.3";
    arrival.trial = "0.1.4";
    arrival.starts = 1;
    CHECK(partial.publish(fixture.root / ".download-12/launcher.json", &arrival, folder).empty());
    CHECK(folder == "0.1.4~2");
    const auto published = versions::verify(fixture.root / "0.1.4~2", versions::check_mode::full);
    CHECK(published);
    CHECK(versions::read_record(fixture.root / "0.1.4~2.arrival.txt") == published.fingerprint + '\n');
    CHECK(versions::read_record(fixture.root / "0.1.4~2/show-pc-launcher.exe") == "exe");
    CHECK(versions::read_record(fixture.root / "0.1.4~2.launcher.json") == "new receipt");
    CHECK(versions::read_record(fixture.root / "0.1.4/show-pc-launcher.exe") == "old");
    CHECK(versions::read_record(fixture.root / "0.1.4.launcher.json") == "original receipt");
}

TEST(versioned_updates_reuse_a_verified_same_tag_slot_matching_the_download)
{
    update_fixture fixture;
    fixture.complete("0.1.4", "old");
    fixture.complete("0.1.4~2");
    fixture.write(".download-12/launcher.json", "new receipt");

    std::string folder;
    {
        update::partial_slot partial(fixture.root, "0.1.4");
        CHECK(partial.extract(fixture.launcher_zip(), [] { return false; }).empty());
        versions::pointer arrival;
        arrival.current = "0.1.3";
        CHECK(partial.publish(fixture.root / ".download-12/launcher.json", &arrival, folder).empty());
    }
    CHECK(folder == "0.1.4~2");
    CHECK(versions::read_record(fixture.root / "0.1.4~2.launcher.json") == "new receipt");
    const auto reused = versions::verify(fixture.root / "0.1.4~2", versions::check_mode::full);
    CHECK(reused);
    CHECK(versions::read_record(fixture.root / "0.1.4~2.arrival.txt") == reused.fingerprint + '\n');
    CHECK(!fs::exists(fixture.root / "0.1.4.launcher.json"));
    CHECK(!fs::exists(fixture.root / "0.1.4~3"));
    CHECK(!fs::exists(fixture.root / "0.1.4.partial"));
}

TEST(versioned_updates_publish_above_an_eligible_conflicting_suffix)
{
    update_fixture fixture;
    fixture.complete("0.1.4");
    fixture.complete("0.1.4~4", "old");
    fixture.write("0.1.4~4.launcher.json", "original receipt");
    fixture.write(".download-12/launcher.json", "new receipt");

    update::partial_slot partial(fixture.root, "0.1.4");
    CHECK(partial.extract(fixture.launcher_zip(), [] { return false; }).empty());
    versions::pointer arrival;
    arrival.current = "0.1.3";
    std::string folder;
    CHECK(partial.publish(fixture.root / ".download-12/launcher.json", &arrival, folder).empty());
    CHECK(folder == "0.1.4~5");
    CHECK(versions::verify(fixture.root / "0.1.4~5", versions::check_mode::full));
    CHECK(versions::read_record(fixture.root / "0.1.4~5.launcher.json") == "new receipt");
    CHECK(versions::read_record(fixture.root / "0.1.4~4.launcher.json") == "original receipt");
    CHECK(!fs::exists(fixture.root / "0.1.4.launcher.json"));
}

TEST(versioned_updates_do_not_reuse_a_previous_slot_for_implicit_arrival)
{
    update_fixture fixture;
    fixture.complete("0.1.4");
    fixture.write(".download-12/launcher.json", "new receipt");

    update::partial_slot partial(fixture.root, "0.1.4");
    CHECK(partial.extract(fixture.launcher_zip(), [] { return false; }).empty());
    versions::pointer arrival;
    arrival.current = "0.1.3";
    arrival.previous = "0.1.4";
    std::string folder;
    CHECK(partial.publish(fixture.root / ".download-12/launcher.json", &arrival, folder).empty());
    CHECK(folder == "0.1.4~2");
    CHECK(versions::read_record(fixture.root / "0.1.4~2.launcher.json") == "new receipt");
    CHECK(!fs::exists(fixture.root / "0.1.4.launcher.json"));
}

TEST(versioned_updates_preserve_the_retry_gate_for_identical_failed_bytes)
{
    update_fixture fixture;
    fixture.complete("0.1.4");
    fixture.write("0.1.4.launcher.json", "original receipt");
    fixture.write(".download-12/launcher.json", "new receipt");

    update::partial_slot partial(fixture.root, "0.1.4");
    CHECK(partial.extract(fixture.launcher_zip(), [] { return false; }).empty());
    versions::pointer arrival;
    arrival.current = "0.1.3";
    const auto failed = versions::verify(fixture.root / "0.1.4", versions::check_mode::full);
    arrival.failed.push_back({"0.1.4", failed.fingerprint, "failed to start"});
    std::string folder;
    CHECK(!partial.publish(fixture.root / ".download-12/launcher.json", &arrival, folder).empty());
    CHECK(folder.empty());
    CHECK(!fs::exists(fixture.root / "0.1.4~2"));
    CHECK(versions::read_record(fixture.root / "0.1.4.launcher.json") == "original receipt");
}

TEST(versioned_update_requests_wait_for_the_primary_to_select_the_running_fallback)
{
    update_fixture fixture;
    const versions::request request{"a1389f39d3b84ece", "0.1.3", "switch-to-stable"};
    const auto request_file = fixture.root / "request.txt";
    versions::pointer stale;
    stale.current = "0.1.4-beta.2";
    stale.previous = "0.1.4-beta.1";
    fixture.write("pointer.txt", versions::encode(stale));
    fixture.write("pointer.bak", versions::encode(stale));
    CHECK(update::try_request(fixture.root, stale.previous, request) == update::request_write::pending);
    CHECK(!fs::exists(request_file));

    versions::pointer repaired;
    repaired.current = stale.previous;
    fixture.write("pointer.bak", versions::encode(repaired));
    const auto primary = fixture.root / "pointer.txt";
    const auto lock = CreateFileW(primary.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(lock != INVALID_HANDLE_VALUE);
    const auto pending = update::try_request(fixture.root, repaired.current, request);
    if (lock != INVALID_HANDLE_VALUE) CloseHandle(lock);
    CHECK(pending == update::request_write::pending);
    CHECK(!fs::exists(request_file));

    fixture.write("pointer.txt", versions::encode(repaired));
    CHECK(update::try_request(fixture.root, repaired.current, request) == update::request_write::saved);
    CHECK(versions::parse_request(versions::read_record(request_file)) == request);
}

TEST(versioned_update_requests_retry_when_windows_prevents_replacing_the_request)
{
    update_fixture fixture;
    versions::pointer state;
    state.current = "0.1.4-beta.1";
    fixture.write("pointer.txt", versions::encode(state));
    const versions::request old{"9f914a2f32cb60dd", "0.1.2", "switch-to-stable"};
    const versions::request request{"a1389f39d3b84ece", "0.1.3", "switch-to-stable"};
    fixture.write("request.txt", versions::encode(old));
    const auto request_file = fixture.root / "request.txt";
    const auto lock = CreateFileW(request_file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(lock != INVALID_HANDLE_VALUE);
    const auto pending = update::try_request(fixture.root, state.current, request);
    if (lock != INVALID_HANDLE_VALUE) CloseHandle(lock);
    CHECK(pending == update::request_write::pending);
    CHECK(versions::parse_request(versions::read_record(request_file)) == old);
    CHECK(update::try_request(fixture.root, state.current, request) == update::request_write::saved);
    CHECK(versions::parse_request(versions::read_record(request_file)) == request);
}

TEST(versioned_update_retry_requires_a_failure_for_the_verified_inventory)
{
    update_fixture fixture;
    versions::pointer state;
    state.current = "0.1.4-beta.1";
    const versions::request request{"a1389f39d3b84ece", "0.1.4-beta.2", "retry"};
    state.failed.push_back({request.trial, std::string(64, '1'), "failed to start"});
    fixture.write("pointer.txt", versions::encode(state));
    CHECK(update::try_request(fixture.root, state.current, request, std::string(64, '2')) ==
        update::request_write::rejected);
    CHECK(!fs::exists(fixture.root / "request.txt"));
    CHECK(update::try_request(fixture.root, state.current, request, state.failed.front().fingerprint) ==
        update::request_write::saved);
}

TEST(versioned_update_deadline_defers_a_valid_choice_without_writing_the_pointer)
{
    update_fixture fixture;
    versions::pointer stale;
    stale.current = "0.1.4-beta.2";
    stale.previous = "0.1.4-beta.1";
    const auto fingerprint = std::string(64, '1');
    const versions::request retry{"0123456789abcdef", "0.1.4-beta.3", "retry"};
    stale.failed.push_back({retry.trial, fingerprint, "failed to start"});
    const auto pointer = versions::encode(stale);
    fixture.write("pointer.txt", pointer);
    fixture.write("pointer.bak", pointer);

    const versions::request choice{"a1389f39d3b84ece", "0.1.3", "switch-to-stable"};
    const auto primary = fixture.root / "pointer.txt";
    const auto held = CreateFileW(primary.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(held != INVALID_HANDLE_VALUE);
    if (held == INVALID_HANDLE_VALUE) return;
    const auto file = fixture.root / "request.txt";
    CHECK(update::try_request(fixture.root, stale.previous, choice) == update::request_write::pending);
    CHECK(!fs::exists(file));
    CHECK(update::try_request(fixture.root, stale.previous, choice, {}, true) == update::request_write::deferred);
    CHECK(versions::parse_request(versions::read_record(file)) == choice);
    CHECK(versions::read_record(primary) == pointer);
    CHECK(versions::read_record(fixture.root / "pointer.bak") == pointer);

    const auto held_request = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(held_request != INVALID_HANDLE_VALUE);
    if (held_request != INVALID_HANDLE_VALUE)
    {
        auto later = choice;
        later.id = "9f914a2f32cb60dd";
        CHECK(update::try_request(fixture.root, stale.previous, later, {}, true) == update::request_write::pending);
        CHECK(versions::parse_request(versions::read_record(file)) == choice);
        CloseHandle(held_request);
    }
    CHECK(update::try_request(fixture.root, stale.previous, retry, std::string(64, '2'), true) ==
        update::request_write::rejected);
    CHECK(versions::parse_request(versions::read_record(file)) == choice);
    CHECK(update::try_request(fixture.root, stale.previous, retry, fingerprint, true) ==
        update::request_write::deferred);
    CHECK(versions::parse_request(versions::read_record(file)) == retry);
    CHECK(versions::read_record(primary) == pointer);
    CloseHandle(held);
}
