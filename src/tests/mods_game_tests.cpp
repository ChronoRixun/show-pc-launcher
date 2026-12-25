#include "test.hpp"
#include "mods/game_mods.hpp"
#include "tools/archive.hpp"
#include "show23/input_paths.hpp"

#include <miniz.h>
#include <versions/records.hpp>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <format>
#include <stdexcept>

// Per-game rules and edition overlays. All packs and game files are synthetic.
namespace
{
    namespace fs = std::filesystem;

    constexpr auto redirect_json = R"("redirects":[{"path":"PS5/UI/FRONTEND/FRONTEND.LANG_EN",)"
        R"("source":"PS5/UI/FRONTEND/FRONTEND.LANG_EN"}])";
    constexpr auto folder_json = R"("files":[{"path":"PS5/UI/FRONTEND","source":"heads"}])";

    struct mods_fixture
    {
        fs::path root = fs::temp_directory_path() / ("mods-game-" + versions::request_id());
        fs::path install = root / "install";
        fs::path base = root / "base";
        fs::path mods = game_mods::mods_folder(install);

        mods_fixture()
        {
            if (!fs::create_directory(root)) throw std::runtime_error("Could not create the mods fixture.");
            write("base/PS5/UI/FRONTEND/FRONTEND.LANG_EN", "stock text");
            write("base/PS4/UNIFORMS/AL/BOS/HOME", "stock home");
            write("base/PS4/UNIFORMS/AL/BOS/AWAY", "stock away");
        }

        ~mods_fixture()
        {
            std::error_code error;
            fs::remove_all(root, error);
        }

        void write(const fs::path& relative, std::string_view data)
        {
            const auto path = root / relative;
            fs::create_directories(path.parent_path());
            std::ofstream file(path, std::ios::binary);
            file << data;
            if (!file) throw std::runtime_error("Could not write the mods fixture.");
        }

        static std::string pack(std::string_view game, std::string_view body)
        {
            std::string result{"{"};
            if (!game.empty()) result += std::string("\"game\":\"") + std::string(game) + "\",";
            result += std::string(body);
            result += "}";
            return result;
        }

        void installed(std::string_view name, std::string_view json)
        {
            write(fs::path("install/data/mods") / std::string(name) / "pack.json", json);
        }

        fs::path source(std::string_view name) const { return root / "source" / std::string(name); }

        void source_pack(std::string_view name, std::string_view json)
        {
            write(fs::path("source") / std::string(name) / "pack.json", json);
        }
    };

    const game_mods::mod_info* find(const std::vector<game_mods::mod_info>& mods, std::string_view name)
    {
        for (const auto& mod : mods)
            if (mod.name == std::string(name)) return &mod;
        return nullptr;
    }

    std::string entry(std::string_view field, std::string_view path, std::string_view source)
    {
        return std::format(R"("{}":[{{"path":"{}","source":"{}"}}])", field, path, source);
    }

    bool path_error(const game_mods::error_detail& detail, std::string_view code, std::string_view path)
    {
        if (detail.code == code && detail.values == decltype(detail.values){{"path", std::string(path)}})
            return true;
        std::printf("        %.*s: expected %.*s, got %s\n", static_cast<int>(path.size()), path.data(),
            static_cast<int>(code.size()), code.data(), detail.code.empty() ? "(no error)" : detail.code.c_str());
        return false;
    }
}

TEST(mod_pack_paths_protect_program_files_on_each_game)
{
    for (const auto game : {"show23", "show24", "show26"})
    {
        mods_fixture fixture;
        const char* const paths[] = {
            "data/item.prx", "data/item.PRX", "data/item.sprx", "data/item.SPRX",
            "data/item.dll", "data/item.DLL", "data/item.exe", "data/item.EXE",
            "data/item.elf", "data/item.ELF", "data/item.self", "data/item.SELF",
            "eboot.bin", "data/EBOOT.BIN/child.dat", "sce_module/child.dat",
            "data/SCE_MODULE/child.dat", "data/sce_modules/child.dat", "SCE_MODULES/child.dat",
            "libs/item.dat", "LIBS/item.dat", "fakelib/item.dat", "FAKELIB/item.dat",
            "sce_sys/item.dat", "SCE_SYS/item.dat"
        };
        for (std::size_t i = 0; i < std::size(paths); ++i)
        {
            const auto name = std::format("Pack-{}", i);
            fixture.installed(name, mods_fixture::pack(game, entry("files", paths[i], "asset.dat")));
            fixture.write(fs::path("install/data/mods") / name / "asset.dat", "synthetic data");
        }
        fixture.installed("Forward", mods_fixture::pack(game,
            entry("redirects", R"(nested\\Sce_Module\\asset.dat)", "PS4/UNIFORMS/AL/BOS/HOME")));
        fixture.installed("Directory", mods_fixture::pack(game, entry("redirects", "Libs", "PS4/UNIFORMS")));
        fixture.installed("Automatic", mods_fixture::pack(game, R"("name":"Automatic")"));
        fixture.write("install/data/mods/Automatic/PS4/item.DLL", "synthetic data");

        const auto mods = game_mods::list(fixture.install, fixture.base, game);
        for (std::size_t i = 0; i < std::size(paths); ++i)
        {
            const auto* mod = find(mods, std::format("Pack-{}", i));
            CHECK(mod && path_error(mod->detail, "programFile", paths[i]));
        }
        const auto* forward = find(mods, "Forward");
        CHECK(forward && path_error(forward->detail, "programFile", "nested/Sce_Module/asset.dat"));
        const auto* directory = find(mods, "Directory");
        CHECK(directory && path_error(directory->detail, "programFile", "Libs"));
        const auto* automatic = find(mods, "Automatic");
        CHECK(automatic && path_error(automatic->detail, "programFile", "PS4/item.DLL"));
    }
}

TEST(mod_pack_paths_allow_data_names_and_unused_pack_files)
{
    for (const auto game : {"show23", "show24", "show26"})
    {
        mods_fixture fixture;
        fixture.write("base/folder/sce_module/asset.dat", "stock data");
        fixture.installed("Data", mods_fixture::pack(game, R"("files":[
            {"path":"data/libs/item.dat","source":"asset.dat"},
            {"path":"data/fakelib/item.dat","source":"asset.dat"},
            {"path":"data/sce_sys/item.dat","source":"asset.dat"},
            {"path":"data/myeboot.bin","source":"asset.dat"},
            {"path":"data/sce_modules_extra/item.dat","source":"asset.dat"},
            {"path":"data/data.prx.txt","source":"asset.dat"},
            {"path":"data/FILELIST_PS5.BIN","source":"asset.dat"}],
            "redirects":[{"path":"PS4/UNIFORMS","source":"folder"}])"));
        fixture.write("install/data/mods/Data/asset.dat", "synthetic data");
        fixture.write("install/data/mods/Data/unused.exe", "unused synthetic data");
        const auto mods = game_mods::list(fixture.install, fixture.base, game);
        CHECK(mods.size() == 1 && mods.front().error.empty());
    }
}

TEST(mod_pack_paths_reject_windows_aliases)
{
    mods_fixture fixture;
    std::string error;
    game_mods::error_detail detail;
    fixture.write("source/Pack/asset.dat", "synthetic data");
    for (const auto path : {"data/item.dll.", "data/item.dll ", "data/item.dll:stream", "sce_module./asset.dat"})
    {
        fixture.source_pack("Pack", mods_fixture::pack("show26", entry("files", path, "asset.dat")));
        CHECK(!game_mods::import(fixture.install, fixture.source("Pack"), false, error, fixture.base,
            nullptr, &detail, false, "show26"));
        CHECK(detail.code == "unsafePath");
    }
}

TEST(mod_pack_paths_reserve_the_show26_root_file_list)
{
    for (const auto game : {"show23", "show24", "show26"})
    {
        mods_fixture fixture;
        fixture.write("source/Pack/asset.dat", "synthetic data");
        for (const auto path : {"FILELIST_PS5.BIN", "filelist_ps5.bin"})
        {
            fixture.source_pack("Pack", mods_fixture::pack(game, entry("files", path, "asset.dat")));
            std::string error;
            game_mods::error_detail detail;
            const auto imported = game_mods::import(fixture.install, fixture.source("Pack"), false, error, fixture.base,
                nullptr, &detail, false, game);
            if (std::string_view(game) == "show26")
            {
                CHECK(!imported);
                CHECK(path_error(detail, "fileList", path));
            }
            else CHECK(imported && error.empty() && detail.code.empty());
        }
    }
}

TEST(mod_pack_paths_check_folder_entry_children)
{
    for (const auto game : {"show23", "show24", "show26"})
    {
        mods_fixture fixture;
        fixture.installed("Folder", mods_fixture::pack(game, folder_json));
        fixture.write("install/data/mods/Folder/heads/team/item.PrX", "synthetic data");
        const auto mods = game_mods::list(fixture.install, fixture.base, game, std::string_view(game) == "show24");
        CHECK(mods.size() == 1 &&
            path_error(mods.front().detail, "programFile", "PS5/UI/FRONTEND/team/item.PrX"));
    }
}

TEST(mod_pack_paths_refuse_single_files_on_base_folders)
{
    for (const auto game : {"show23", "show24", "show26"})
    {
        mods_fixture fixture;
        fixture.installed("File", mods_fixture::pack(game, entry("files", "ps4/UNIFORMS", "asset.dat")));
        fixture.write("install/data/mods/File/asset.dat", "synthetic data");
        fixture.installed("Redirect", mods_fixture::pack(game,
            entry("redirects", "PS4/UNIFORMS", "PS4/UNIFORMS/AL/BOS/HOME")));
        fixture.installed("Automatic", mods_fixture::pack(game, R"("name":"Automatic")"));
        fixture.write("install/data/mods/Automatic/PS4/UNIFORMS", "synthetic data");
        const auto mods = game_mods::list(fixture.install, fixture.base, game);
        const auto* file = find(mods, "File");
        const auto* redirect = find(mods, "Redirect");
        const auto* automatic = find(mods, "Automatic");
        CHECK(file && path_error(file->detail, "folderName", "ps4/UNIFORMS"));
        CHECK(redirect && path_error(redirect->detail, "folderName", "PS4/UNIFORMS"));
        CHECK(automatic && path_error(automatic->detail, "folderName", "PS4/UNIFORMS"));
        const auto unknown_base = game_mods::list(fixture.install, {}, game);
        CHECK(find(unknown_base, "File") && find(unknown_base, "File")->error.empty());
        CHECK(find(unknown_base, "Redirect") && find(unknown_base, "Redirect")->error.empty());
    }
}

TEST(mod_pack_paths_refuse_program_destinations_on_zip_import)
{
    mods_fixture fixture;
    const auto zip = fixture.root / "Pack.zip";
    const auto json = mods_fixture::pack("show24", entry("files", "PS4/item.elf", "asset.dat"));
    FILE* file{};
    CHECK(_wfopen_s(&file, zip.c_str(), L"wb") == 0);
    if (!file) return;
    mz_zip_archive writer{};
    CHECK(mz_zip_writer_init_cfile(&writer, file, 0));
    CHECK(mz_zip_writer_add_mem(&writer, "pack.json", json.data(), json.size(), 0));
    CHECK(mz_zip_writer_add_mem(&writer, "asset.dat", "data", 4, 0));
    CHECK(mz_zip_writer_finalize_archive(&writer));
    CHECK(mz_zip_writer_end(&writer));
    std::fclose(file);

    std::string error;
    game_mods::error_detail detail;
    CHECK(!game_mods::import(fixture.install, zip, true, error, fixture.base, nullptr, &detail, false, "show24"));
    CHECK(path_error(detail, "programFile", "PS4/item.elf"));
    CHECK(game_mods::list(fixture.install, fixture.base, "show24").empty());
}

TEST(mod_pack_paths_skip_only_the_invalid_pack_at_play)
{
    mods_fixture fixture;
    fixture.installed("Bad", mods_fixture::pack("show26", R"("files":[
        {"path":"data/first.dat","source":"asset.dat"},{"path":"data/item.self","source":"asset.dat"}])"));
    fixture.write("install/data/mods/Bad/asset.dat", "synthetic data");
    fixture.installed("Good", mods_fixture::pack("show26", redirect_json));
    std::string error;
    const auto overlay = game_mods::build_overlay(fixture.install, fixture.base, error, nullptr, "show26");
    CHECK(overlay && error.empty());
    CHECK(overlay && overlay->packs == std::vector<std::string>{"Good"});
    CHECK(overlay && overlay->manifest == "BBMODS1\nR\tPS5/UI/FRONTEND/FRONTEND.LANG_EN\tPS5/UI/FRONTEND/FRONTEND.LANG_EN\n");
    CHECK(overlay && overlay->skipped.size() == 1 && overlay->skipped[0].name == "Bad" &&
        overlay->skipped[0].code == "programFile" &&
        path_error(overlay->skipped[0].detail, "programFile", "data/item.self"));
    CHECK(game_mods::set_enabled(fixture.install, "Bad", false, error, fixture.base, false, "show26"));
    CHECK(!game_mods::set_enabled(fixture.install, "Bad", true, error, fixture.base, false, "show26"));
    const auto mods = game_mods::list(fixture.install, fixture.base, "show26");
    const auto* bad = find(mods, "Bad");
    CHECK(bad && !bad->enabled && path_error(bad->detail, "programFile", "data/item.self"));
}

TEST(mod_pack_paths_check_source_read_access_at_play)
{
    mods_fixture fixture;
    fixture.installed("File", mods_fixture::pack("show24", entry("files", "data/asset.dat", "asset.dat")));
    fixture.write("install/data/mods/File/asset.dat", "synthetic data");
    fixture.installed("Folder", mods_fixture::pack("show24", folder_json));
    fixture.write("install/data/mods/Folder/heads/team/head.dat", "synthetic data");
    fixture.installed("Good", mods_fixture::pack("show24", entry("files", "data/good.dat", "good.dat")));
    fixture.write("install/data/mods/Good/good.dat", "synthetic data");
    fixture.write("install/data/mods/Good/unused.dat", "unused synthetic data");

    std::string error;
    const game_mods::builtin_policy policy{.folder_files = true};
    {
        const auto deny_read = [&](const wchar_t* path) {
            return show23::input_paths::handle(CreateFileW((fixture.mods / path).c_str(),
                GENERIC_WRITE, FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        };
        const auto file = deny_read(L"File/asset.dat");
        const auto child = deny_read(L"Folder/heads/team/head.dat");
        const auto unused = deny_read(L"Good/unused.dat");
        const auto writer = show23::input_paths::handle(CreateFileW((fixture.mods / "Good/good.dat").c_str(),
            GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        CHECK(file && child && unused && writer);

        const auto mods = game_mods::list(fixture.install, fixture.base, "show24", true);
        CHECK(mods.size() == 3 && std::ranges::all_of(mods, [](const auto& mod) { return mod.error.empty(); }));
        CHECK(game_mods::set_enabled(fixture.install, "File", true, error, fixture.base, true, "show24"));
        const auto overlay = game_mods::build_overlay(fixture.install, fixture.base, error, &policy, "show24");
        CHECK(overlay && error.empty() && overlay->packs == std::vector<std::string>{"Good"});
        CHECK(overlay && overlay->manifest == "BBMODS1\nF\tdata/good.dat\tGood/good.dat\n");
        CHECK(overlay && overlay->skipped.size() == 2);
        CHECK(overlay && overlay->skipped.size() == 2 && overlay->skipped[0].name == "File" &&
            overlay->skipped[0].code == "sourceLocked" &&
            path_error(overlay->skipped[0].detail, "sourceLocked", "asset.dat"));
        CHECK(overlay && overlay->skipped.size() == 2 && overlay->skipped[1].name == "Folder" &&
            overlay->skipped[1].code == "sourceLocked" &&
            path_error(overlay->skipped[1].detail, "sourceLocked", "heads/team/head.dat"));
    }
    const auto unlocked = game_mods::build_overlay(fixture.install, fixture.base, error, &policy, "show24");
    CHECK(unlocked && error.empty() && unlocked->packs.size() == 3 && unlocked->skipped.empty());
}

TEST(mod_pack_game_key_is_required_on_show26)
{
    mods_fixture fixture;
    fixture.installed("Keyless", mods_fixture::pack("", redirect_json));
    fixture.installed("Named", mods_fixture::pack("show26", redirect_json));
    fixture.installed("NotString", R"({"game":26,"redirects":[]})");
    fixture.installed("Other", mods_fixture::pack("show23", redirect_json));

    const auto mods = game_mods::list(fixture.install, fixture.base, "show26");
    const auto* keyless = find(mods, "Keyless");
    const auto* named = find(mods, "Named");
    const auto* not_string = find(mods, "NotString");
    const auto* other = find(mods, "Other");
    CHECK(keyless && keyless->error.find("game\": \"show26\"") != std::string::npos);
    CHECK(keyless && keyless->detail.code == "gameRequired");
    CHECK(named && named->error.empty());
    CHECK(not_string && not_string->detail.code == "gameShape");
    CHECK(other && other->detail.code == "gameMismatch");
    CHECK(other && other->error.find("MLB The Show 23") != std::string::npos);
    CHECK(other && other->error.find("MLB The Show 26") != std::string::npos);
    CHECK(other && other->detail.values.size() == 2);
}

TEST(mod_pack_game_key_refuses_another_game_but_allows_a_keyless_pack_on_show23_and_24)
{
    mods_fixture fixture;
    fixture.installed("Keyless", mods_fixture::pack("", redirect_json));
    fixture.installed("Show26", mods_fixture::pack("show26", redirect_json));

    for (const auto game : {"show23", "show24", "show20"})
    {
        const auto mods = game_mods::list(fixture.install, fixture.base, game);
        const auto* keyless = find(mods, "Keyless");
        const auto* show26 = find(mods, "Show26");
        CHECK(keyless && keyless->error.empty());
        CHECK(show26 && show26->detail.code == "gameMismatch");
        CHECK(show26 && show26->error.find("MLB The Show 26") != std::string::npos);
        CHECK(show26 && show26->error.find("This game is MLB The Show") != std::string::npos);
    }
}

TEST(mod_pack_game_key_is_checked_on_import_and_enable)
{
    mods_fixture fixture;
    fixture.source_pack("Keyless", mods_fixture::pack("", redirect_json));
    fixture.source_pack("Other", mods_fixture::pack("show24", redirect_json));

    std::string error;
    game_mods::error_detail detail;
    CHECK(!game_mods::import(fixture.install, fixture.source("Keyless"), false, error, fixture.base,
        nullptr, &detail, false, "show26"));
    CHECK(detail.code == "gameRequired");
    CHECK(!game_mods::import(fixture.install, fixture.source("Other"), false, error, fixture.base,
        nullptr, &detail, false, "show26"));
    CHECK(detail.code == "gameMismatch");
    const auto imported = game_mods::import(fixture.install, fixture.source("Keyless"), false, error, fixture.base,
        nullptr, &detail, false, "show24");
    CHECK(imported && *imported == "Keyless");
    CHECK(detail.code.empty());

    fixture.installed("Show23", mods_fixture::pack("show23", redirect_json));
    CHECK(!game_mods::set_enabled(fixture.install, "Show23", true, error, fixture.base, false, "show24"));
    CHECK(error.find("MLB The Show 23") != std::string::npos);
    CHECK(!game_mods::set_enabled(fixture.install, "Keyless", true, error, {}, false, "show26"));
    CHECK(game_mods::set_enabled(fixture.install, "Keyless", true, error, fixture.base, false, "show24"));
}

TEST(show26_play_skips_a_pack_without_its_game_key)
{
    mods_fixture fixture;
    fixture.installed("Keyless", mods_fixture::pack("", redirect_json));
    fixture.installed("Named", mods_fixture::pack("show26", redirect_json));

    std::string error;
    const auto overlay = game_mods::build_overlay(fixture.install, fixture.base, error, nullptr, "show26");
    CHECK(overlay && error.empty());
    CHECK(overlay && overlay->manifest == "BBMODS1\nR\tPS5/UI/FRONTEND/FRONTEND.LANG_EN\tPS5/UI/FRONTEND/FRONTEND.LANG_EN\n");
    CHECK(overlay && overlay->skipped.size() == 1);
    CHECK(overlay && overlay->skipped[0].name == "Keyless");
    CHECK(overlay && overlay->skipped[0].detail.code == "gameRequired");
}

TEST(show26_refuses_folder_entries_but_keeps_directory_redirects)
{
    mods_fixture fixture;
    fixture.installed("Folder", mods_fixture::pack("show26", folder_json));
    fixture.installed("Redirect", mods_fixture::pack("show26", redirect_json));
    fixture.write("install/data/mods/Folder/heads/face.bin", "pack head");

    const auto mods = game_mods::list(fixture.install, fixture.base, "show26");
    const auto* folder = find(mods, "Folder");
    const auto* redirect = find(mods, "Redirect");
    CHECK(folder && folder->detail.code == "folderShow26");
    CHECK(folder && folder->error.find("does not read them") != std::string::npos);
    CHECK(redirect && redirect->error.empty());

    fixture.source_pack("Folder", mods_fixture::pack("show26", folder_json));
    fixture.write("source/Folder/heads/face.bin", "pack head");
    std::string error;
    game_mods::error_detail detail;
    CHECK(!game_mods::import(fixture.install, fixture.source("Folder"), false, error, fixture.base,
        nullptr, &detail, false, "show26"));
    CHECK(detail.code == "folderShow26");

    // On Show 23 a pack that names Show 26 is refused for the game before its folder entry is read.
    const auto listed = game_mods::list(fixture.install, fixture.base, "show23");
    CHECK(find(listed, "Folder") && find(listed, "Folder")->detail.code == "gameMismatch");

    const auto overlay = game_mods::build_overlay(fixture.install, fixture.base, error, nullptr, "show26");
    CHECK(overlay && overlay->manifest == "BBMODS1\nR\tPS5/UI/FRONTEND/FRONTEND.LANG_EN\tPS5/UI/FRONTEND/FRONTEND.LANG_EN\n");
    CHECK(overlay && overlay->skipped.size() == 1 && overlay->skipped[0].detail.code == "folderShow26");

    // A keyless pack with a folder entry still gets Show 23's own folder-entry message there.
    fixture.installed("KeylessFolder", mods_fixture::pack("", folder_json));
    fixture.write("install/data/mods/KeylessFolder/heads/face.bin", "pack head");
    const auto keyless = game_mods::list(fixture.install, fixture.base, "show23");
    CHECK(find(keyless, "KeylessFolder") && find(keyless, "KeylessFolder")->detail.code == "folderNeedsUpdate");
}

TEST(international_classic_packs_require_their_game_key)
{
    mods_fixture fixture;
    fixture.source_pack("Keyless", mods_fixture::pack("", redirect_json));
    fixture.source_pack("Stock", mods_fixture::pack("show24", redirect_json));
    fixture.source_pack("Edition", mods_fixture::pack("show24intl", redirect_json));
    std::string error;
    game_mods::error_detail detail;
    const auto add = [&](std::string_view name, std::string_view game)
    {
        return game_mods::import(fixture.install, fixture.source(name), false, error,
            fixture.base, nullptr, &detail, false, game);
    };
    CHECK(!add("Keyless", "show24intl") && detail.code == "gameRequired");
    CHECK(error.find("\"show24intl\"") != std::string::npos);
    CHECK(!add("Stock", "show24intl") && detail.code == "gameMismatch");
    CHECK(!add("Edition", "show24") && detail.code == "gameMismatch");
    CHECK(add("Edition", "show24intl") == "Edition");
    const auto stock = game_mods::list(fixture.install, fixture.base, "show24");
    CHECK(find(stock, "Edition") && find(stock, "Edition")->detail.code == "gameMismatch");
}

TEST(international_classic_overlay_orders_packs_and_skips_menus_case_insensitively)
{
    mods_fixture fixture;
    fixture.installed("Alpha", R"({"game":"show24intl","files":[
        {"path":"ps4/asset.bin","source":"asset.bin"},
        {"path":"ps4/menu.bin","source":"asset.bin"}]})");
    fixture.installed("Zulu", R"({"game":"show24intl","files":[{"path":"PS4/asset.bin","source":"top.bin"}]})");
    fixture.write("install/data/mods/Alpha/asset.bin", "alpha");
    fixture.write("install/data/mods/Zulu/top.bin", "zulu");
    const game_mods::edition_files files{{"PS4/asset.bin", "PS4/other.bin"}, {"PS4/MENU.BIN"}};

    std::string error;
    CHECK(game_mods::set_order(fixture.install, {"Zulu", "Alpha"}, error));
    const auto mods = game_mods::list(fixture.install, fixture.base, "show24intl", false, &files);
    const auto* alpha = find(mods, "Alpha");
    // The skipped menu entry counts as skipped only, not as a replacement.
    CHECK(alpha && alpha->edition_replacements == 1 && alpha->edition_menus == 1);
    const auto overlay = game_mods::build_overlay(fixture.install, fixture.base, error, nullptr, "show24intl", &files, "0.1.3");
    CHECK(overlay && overlay->edition_menus == 1 && !overlay->edition_limit);
    CHECK(overlay && overlay->manifest == "BBMODS1\n"
        "F\tPS4/asset.bin\tedition-pack/0.1.3/files/PS4/asset.bin\n"
        "F\tPS4/other.bin\tedition-pack/0.1.3/files/PS4/other.bin\n"
        "F\tPS4/asset.bin\tmods/Zulu/top.bin\n"
        "F\tps4/asset.bin\tmods/Alpha/asset.bin\n");

    CHECK(game_mods::set_enabled(fixture.install, "Zulu", false, error));
    CHECK(game_mods::set_enabled(fixture.install, "Alpha", false, error));
    const auto disabled = game_mods::build_overlay(fixture.install, fixture.base, error, nullptr, "show24intl", &files, "0.1.3");
    CHECK(disabled && disabled->manifest.empty() && disabled->edition_menus == 0);
}

TEST(international_classic_overlay_reserves_its_built_records_and_excludes_menus_from_limit)
{
    mods_fixture fixture;
    fixture.installed("Pack", R"({"game":"show24intl","files":[
        {"path":"PS4/asset.bin","source":"asset.bin"},
        {"path":"PS4/menu.bin","source":"asset.bin"}]})");
    fixture.write("install/data/mods/Pack/asset.bin", "player");
    game_mods::edition_files files{{}, {"PS4/menu.bin"}};
    for (unsigned i = 0; i < 4095; ++i) files.built.push_back(std::format("PS4/built-{}.bin", i));

    std::string error;
    const auto full = game_mods::build_overlay(fixture.install, fixture.base, error, nullptr, "show24intl", &files, "0.1.3");
    CHECK(full && !full->edition_limit && full->edition_menus == 1);
    CHECK(full && full->manifest.ends_with("F\tPS4/asset.bin\tmods/Pack/asset.bin\n"));
    files.built.emplace_back("PS4/last.bin");
    const auto over = game_mods::build_overlay(fixture.install, fixture.base, error, nullptr, "show24intl", &files, "0.1.3");
    CHECK(over && over->edition_limit && over->manifest.empty());
}

namespace
{
    constexpr std::uint64_t gib = 1024ull * 1024 * 1024;

    // A file of any size that takes no room on the drive.
    void sparse(const fs::path& path, const std::uint64_t size)
    {
        fs::create_directories(path.parent_path());
        const show23::input_paths::handle file(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr));
        DWORD count{};
        LARGE_INTEGER end;
        end.QuadPart = static_cast<LONGLONG>(size);
        if (!file || !DeviceIoControl(file.get(), FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &count, nullptr) ||
            !SetFilePointerEx(file.get(), end, nullptr, FILE_BEGIN) || !SetEndOfFile(file.get()))
            throw std::runtime_error("Could not make a sparse file.");
    }

    // A ZIP whose entries hold three bytes each and claim any size, in ZIP64 fields where it needs them.
    void claiming_zip(const fs::path& path, const std::vector<std::pair<std::string, std::uint64_t>>& entries)
    {
        const std::string packed{"\x4b\x4c\x4a\x06\x00", 5}; // "abc", deflated
        const auto put = [](std::string& out, const std::uint64_t value, const int bytes)
        {
            for (int i = 0; i < bytes; ++i) out += static_cast<char>(value >> (8 * i));
        };
        const auto crc = static_cast<std::uint32_t>(mz_crc32(MZ_CRC32_INIT, reinterpret_cast<const unsigned char*>("abc"), 3));
        std::string body, directory;
        for (const auto& [name, size] : entries)
        {
            const bool large = size >= UINT32_MAX;
            const auto offset = body.size();
            const auto common = [&](std::string& out)
            {
                put(out, 45, 2); put(out, 0, 2); put(out, 8, 2); put(out, 0, 4); put(out, crc, 4);
                put(out, large ? UINT32_MAX : packed.size(), 4); put(out, large ? UINT32_MAX : size, 4);
                put(out, name.size(), 2); put(out, large ? 20 : 0, 2);
            };
            const auto extra = [&](std::string& out)
            {
                if (!large) return;
                put(out, 1, 2); put(out, 16, 2); put(out, size, 8); put(out, packed.size(), 8);
            };
            put(body, 0x04034b50, 4); common(body); body += name; extra(body); body += packed;
            put(directory, 0x02014b50, 4); put(directory, 45, 2); common(directory);
            put(directory, 0, 2); put(directory, 0, 2); put(directory, 0, 2); put(directory, 0, 4); put(directory, offset, 4);
            directory += name; extra(directory);
        }
        const auto start = body.size();
        body += directory;
        put(body, 0x06054b50, 4); put(body, 0, 4); put(body, entries.size(), 2); put(body, entries.size(), 2);
        put(body, directory.size(), 4); put(body, start, 4); put(body, 0, 2);
        std::ofstream file(path, std::ios::binary);
        file << body;
        if (!file) throw std::runtime_error("Could not write the claiming ZIP.");
    }

    // Nothing of a refused import stays, not even its hidden folder.
    bool nothing_left(const mods_fixture& fixture)
    {
        std::error_code error;
        return !fs::exists(fixture.mods, error) || fs::is_empty(fixture.mods, error);
    }

    std::string value_of(const game_mods::error_detail& detail, std::string_view name)
    {
        for (const auto& [key, value] : detail.values) if (key == name) return value;
        return {};
    }
}

TEST(mod_pack_limits_are_8_gib_a_file_and_16_in_all_and_only_for_packs)
{
    CHECK(game_mods::pack_file_bytes == 8 * gib && game_mods::pack_total_bytes == 16 * gib);
    // Roster ZIPs, updates and editions keep theirs.
    CHECK(archive::zip_limits{}.file_bytes == 4 * gib && archive::zip_limits{}.total_bytes == 16 * gib);

    const auto json = mods_fixture::pack("show26", entry("files", "data/big.dat", "one.dat"));
    // With more to keep free than any drive has, a pack of an allowed size stops at the space check.
    const game_mods::import_extras no_room{.reserve_bytes = UINT64_MAX / 2};
    const std::vector<std::pair<std::vector<std::uint64_t>, std::string>> folders{
        {{8 * gib}, "diskSpace"}, {{8 * gib + 1}, "packTooLarge"}, {{8 * gib, 8 * gib - 4096}, "diskSpace"}, {{8 * gib, 8 * gib}, "packTooLarge"}};
    for (const auto& [sizes, expected] : folders)
    {
        mods_fixture fixture;
        fixture.source_pack("Big", json);
        for (std::size_t i = 0; i < sizes.size(); ++i) sparse(fixture.source("Big") / (i ? "two.dat" : "one.dat"), sizes[i]);
        std::string error;
        game_mods::error_detail detail;
        CHECK(!game_mods::import(fixture.install, fixture.source("Big"), false, error, fixture.base, nullptr, &detail, false, "show26", no_room));
        CHECK(detail.code == expected && nothing_left(fixture));
        std::uint64_t total = json.size();
        for (const auto size : sizes) total += size;
        if (expected == "diskSpace") CHECK(value_of(detail, "bytes") == std::to_string(total + no_room.reserve_bytes));
    }

    const std::vector<std::pair<std::vector<std::uint64_t>, std::string>> zips{
        {{8 * gib}, "diskSpace"}, {{8 * gib + 1}, "fileTooLarge"}, {{8 * gib, 8 * gib}, "diskSpace"}, {{8 * gib, 8 * gib, 1}, "tooMuchData"}};
    for (const auto& [sizes, expected] : zips)
    {
        mods_fixture fixture;
        std::vector<std::pair<std::string, std::uint64_t>> entries;
        std::uint64_t total{};
        for (std::size_t i = 0; i < sizes.size(); ++i)
        {
            entries.emplace_back(std::format("Big/{}.dat", i), sizes[i]);
            total += sizes[i];
        }
        claiming_zip(fixture.root / "Big.zip", entries);
        std::string error;
        game_mods::error_detail detail;
        CHECK(!game_mods::import(fixture.install, fixture.root / "Big.zip", true, error, fixture.base, nullptr, &detail, false, "show26", no_room));
        CHECK(detail.code == expected && nothing_left(fixture));
        if (expected == "diskSpace") CHECK(value_of(detail, "bytes") == std::to_string(total + no_room.reserve_bytes));
    }
}

TEST(mod_pack_zip_with_false_sizes_leaves_nothing)
{
    // 5 GiB claimed but three bytes there, and the other way round.
    for (const std::uint64_t claimed : {5 * gib, std::uint64_t{4}, std::uint64_t{2}})
    {
        mods_fixture fixture;
        claiming_zip(fixture.root / "Big.zip", {{"Big/one.dat", claimed}});
        std::string error;
        game_mods::error_detail detail;
        CHECK(!game_mods::import(fixture.install, fixture.root / "Big.zip", true, error, fixture.base, nullptr, &detail, false, "show26"));
        // A test PC without 6 GiB of room already stops before unpacking.
        CHECK((detail.code == "unpack" || (claimed > gib && detail.code == "diskSpace")) && nothing_left(fixture));
    }
}

TEST(mod_pack_import_reports_how_far_it_is)
{
    const std::string large(20 * 1024 * 1024, 'x');
    const auto json = mods_fixture::pack("show26", entry("files", "data/big.dat", "one.dat"));
    for (const bool zip : {false, true})
    {
        mods_fixture fixture;
        fixture.write("base/data/big.dat", "stock");
        fixture.source_pack("Big", json);
        fixture.write("source/Big/one.dat", large);
        auto source = fixture.source("Big");
        if (zip)
        {
            source = fixture.root / "Big.zip";
            FILE* file{};
            CHECK(_wfopen_s(&file, source.c_str(), L"wb") == 0);
            if (!file) return;
            mz_zip_archive writer{};
            CHECK(mz_zip_writer_init_cfile(&writer, file, 0));
            CHECK(mz_zip_writer_add_mem(&writer, "Big/pack.json", json.data(), json.size(), 0));
            CHECK(mz_zip_writer_add_mem(&writer, "Big/one.dat", large.data(), large.size(), MZ_BEST_SPEED));
            CHECK(mz_zip_writer_finalize_archive(&writer) && mz_zip_writer_end(&writer));
            std::fclose(file);
        }
        std::vector<std::uint64_t> seen;
        const auto total = large.size() + json.size();
        std::string error;
        const auto name = game_mods::import(fixture.install, source, zip, error, fixture.base, nullptr, nullptr, false, "show26",
            {.progress = [&](const std::uint64_t done, const std::uint64_t whole)
            {
                CHECK(whole == total && done <= whole);
                seen.push_back(done);
            }});
        CHECK(name == "Big" && seen.size() >= 3 && seen.size() < 8 && std::ranges::is_sorted(seen) && seen.back() == total);
        CHECK(fs::file_size(fixture.mods / "Big" / "one.dat") == large.size());
    }
}

// Real files over 4 GiB, made by tools/dev/big_pack.py; too large for every test run. The folder it names
// holds "Big" (a pack folder) and any number of ZIPs of it, made by different programs.
TEST(mod_pack_real_files_over_4_gib)
{
    wchar_t text[MAX_PATH]{};
    if (!GetEnvironmentVariableW(L"LAUNCHER_TEST_BIG_PACKS", text, MAX_PATH)) return;
    const fs::path folder(text);
    namespace input = show23::input_paths;
    const auto wanted = input::sha256(input::inspect(folder / "Big" / "one.dat", false, true));
    CHECK(wanted && fs::file_size(folder / "Big" / "one.dat") > 4 * gib);
    std::vector<fs::path> sources{folder / "Big"};
    for (const auto& item : fs::directory_iterator(folder)) if (item.path().extension() == ".zip") sources.push_back(item.path());
    CHECK(sources.size() >= 3);
    for (const auto& source : sources)
    {
        mods_fixture fixture;
        fixture.write("base/data/big.dat", "stock");
        const auto install = folder / ("install-" + versions::request_id());
        std::string error;
        game_mods::error_detail detail;
        std::uint64_t last{}, calls{};
        const auto started = GetTickCount64();
        const auto name = game_mods::import(install, source, source.extension() == ".zip", error, fixture.base, nullptr, &detail, false, "show26",
            {.progress = [&](const std::uint64_t done, std::uint64_t) { last = done; ++calls; }});
        std::printf("  %s: %s %s, %.1f s, %llu reports\n", source.filename().string().c_str(), name ? "installed" : detail.code.c_str(),
            error.c_str(), (GetTickCount64() - started) / 1000.0, calls);
        // The bundled ZIP library can't open a ZIP of 2 to 4 GiB written by Python whose last files start after 2 GiB
        // (docs/mods.md). It has to say so and leave nothing.
        if (source.filename() == "python-deflated.zip")
        {
            CHECK(!name && detail.code == "openLarge" && game_mods::list(install, fixture.base, "show26").empty());
            CHECK(!fs::exists(game_mods::mods_folder(install)) || fs::is_empty(game_mods::mods_folder(install)));
        }
        else CHECK(name.has_value());
        if (name)
        {
            const auto file = game_mods::mods_folder(install) / fs::path(*name) / "one.dat";
            CHECK(input::sha256(input::inspect(file, false, true)) == wanted && last > 4 * gib && calls > 100);
            const auto listed = game_mods::list(install, fixture.base, "show26");
            CHECK(listed.size() == 1 && listed.front().error.empty());
        }
        std::error_code ignored;
        fs::remove_all(install, ignored);
    }
}
