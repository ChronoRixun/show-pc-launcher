#include "test.hpp"
#include "mods/game_mods.hpp"

#include <versions/records.hpp>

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
