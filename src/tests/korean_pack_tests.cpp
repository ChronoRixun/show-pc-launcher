#include "test.hpp"
#include "mods/korean_pack.hpp"
#include "show23/input_paths.hpp"

#include <miniz.h>
#include <versions/records.hpp>

#include <algorithm>
#include <cstdio>
#include <format>
#include <fstream>
#include <stdexcept>

// The Korean community's ZIP (mods/korean_pack.hpp). Synthetic archives and packs only.
namespace
{
    namespace fs = std::filesystem;
    using korean_pack::archive_kind;

    constexpr std::string_view same_format = R"({"schema":"mlb26-ui067/v1","title_id":"PPSA30630","files":[]})";

    struct korean_fixture
    {
        fs::path root = fs::temp_directory_path() / ("korean-pack-" + versions::request_id());

        korean_fixture()
        {
            if (!fs::create_directory(root)) throw std::runtime_error("Could not create the Korean pack fixture.");
        }

        ~korean_fixture()
        {
            std::error_code error;
            fs::remove_all(root, error);
        }

        static void write(const fs::path& path, std::string_view data)
        {
            fs::create_directories(path.parent_path());
            std::ofstream file(path, std::ios::binary);
            file << data;
            if (!file) throw std::runtime_error("Could not write the Korean pack fixture.");
        }

        fs::path zip(const std::vector<std::pair<std::string, std::string>>& files) const
        {
            const auto path = root / (versions::request_id() + ".zip");
            FILE* file{};
            CHECK(_wfopen_s(&file, path.c_str(), L"wb") == 0);
            mz_zip_archive writer{};
            CHECK(mz_zip_writer_init_cfile(&writer, file, 0));
            for (const auto& [name, data] : files)
                CHECK(mz_zip_writer_add_mem(&writer, name.c_str(), data.data(), data.size(), 6));
            CHECK(mz_zip_writer_finalize_archive(&writer));
            CHECK(mz_zip_writer_end(&writer));
            std::fclose(file);
            return path;
        }
    };
}

TEST(korean_pack_recognises_only_the_pinned_manifest)
{
    korean_fixture fixture;
    const std::string manifest = R"({"schema":"mlb26-ui066/v1","title_id":"PPSA30630"})";
    const auto sha = versions::sha256(manifest);
    const auto kind = [&](const std::vector<std::pair<std::string, std::string>>& files)
    {
        return korean_pack::identify(fixture.zip(files), sha);
    };
    CHECK(kind({{"KR_066/apply.bat", "x"}, {"KR_066/manifest.json", manifest}}) == archive_kind::supported);
    CHECK(kind({{"manifest.json", manifest}}) == archive_kind::supported);
    // The community's format with other contents, and everything that only looks similar.
    CHECK(kind({{"KR_067/manifest.json", std::string(same_format)}}) == archive_kind::other_version);
    CHECK(kind({{"KR_067/manifest.json", "\xef\xbb\xbf" + std::string(same_format)}}) == archive_kind::other_version);
    CHECK(kind({{"pack.json", "{}"}, {"manifest.json", R"({"schema":"other","title_id":"PPSA30630"})"}}) == archive_kind::unrelated);
    CHECK(kind({{"my-manifest.json", manifest}, {"manifest.json.txt", manifest}}) == archive_kind::unrelated);
    CHECK(kind({{"manifest.json", "not json"}}) == archive_kind::unrelated);
    const auto broken = fixture.root / "broken.zip";
    korean_fixture::write(broken, "no archive");
    CHECK(korean_pack::identify(broken, sha) == archive_kind::unrelated);
    CHECK(korean_pack::identify(fixture.root / "missing.zip", sha) == archive_kind::unrelated);
}

TEST(korean_pack_reads_the_tools_progress)
{
    CHECK(korean_pack::parse_progress("Building the Korean translation: 0%") == 0u);
    CHECK(korean_pack::parse_progress("Building the Korean translation: 100%\r") == 100u);
    for (const auto* line : {"Building the Korean translation: 101%", "Building the Korean translation: %",
                             "Building the Korean translation: 4x%", "Built 418 files, 2.1 GB: D:/x", ""})
        CHECK(!korean_pack::parse_progress(line));
}

// Every message of the tool (Show 26 package, tools/korean26.py) that a player can cause.
TEST(korean_pack_turns_the_tools_messages_into_codes)
{
    const auto value = [](std::string_view message, std::string_view code, std::string_view name = {}, std::string_view text = {})
    {
        const auto detail = korean_pack::classify(message);
        CHECK(detail.code == code);
        CHECK(name.empty() ? detail.values.empty()
            : detail.values.size() == 1 && detail.values[0].first == name && detail.values[0].second == text);
    };
    value("your game file PS5/UI/LIVE.TEX is not the original one, so the translation cannot be applied to it", "koreanGameFile", "file", "PS5/UI/LIVE.TEX");
    value("your game file PS5/A.TEX is shorter than the original", "koreanGameFile", "file", "PS5/A.TEX");
    value("your game folder has no PS5/UI/LIVE.TEX", "koreanGameFile", "file", "PS5/UI/LIVE.TEX");
    value("choose your PS5 app0 game folder", "koreanGameFolder");
    value("not enough free space: about 2.6 GB is needed", "koreanSpace", "size", "2.6 GB");
    value("payload/x.bin in the ZIP is damaged", "koreanZip");
    value("LICENSE_Galmuri.txt is missing from the ZIP", "koreanZip");
    value("the ZIP is protected with a password", "koreanZip");
    value("Bad CRC-32 for file 'x'", "koreanZip");
    value("[Errno 13] Permission denied", "koreanFailed");
    value("", "koreanFailed");
}

// Packages after 0.1.18-beta.4 add a fixed word. It decides; the sentence only gives the file or the size.
TEST(korean_pack_prefers_the_tools_fixed_word)
{
    const auto check = [](std::string_view message, std::string_view reason, std::string_view code, std::string_view text = {})
    {
        const auto detail = korean_pack::classify(message, reason);
        CHECK(detail.code == code);
        CHECK(text.empty() ? detail.values.empty() : detail.values.size() == 1 && detail.values[0].second == text);
    };
    check("your game file A.TEX is not the original one, so ...", "game-not-original", "koreanGameFile", "A.TEX");
    check("a new sentence", "game-not-original", "koreanGameFile", "app0");
    check("not enough free space: about 2.6 GB is needed", "no-space", "koreanSpace", "2.6 GB");
    check("[Errno 28] No space left on device", "no-space", "koreanSpace", "3 GB");
    check("a new sentence", "game-folder", "koreanGameFolder");
    check("a new sentence", "zip-damaged", "koreanZip");
    check("a new sentence", "other-version", "koreanVersion");
    for (const auto* word : {"other", "target-exists", "a-later-word"})
        check("your game file A.TEX is not the original one", word, "koreanFailed");
}

TEST(korean_pack_uses_only_a_listed_and_unchanged_tool)
{
    korean_fixture fixture;
    const auto package = fixture.root / "package";
    const auto python = package / "python/python.exe", script = package / "tools/korean26.py";
    korean_fixture::write(python, "python");
    korean_fixture::write(script, "tool");
    const auto python_line = versions::sha256("python") + "  python/python.exe\n", script_line = versions::sha256("tool") + "  tools/korean26.py\n";
    CHECK(!korean_pack::find_tool(package, python));
    korean_fixture::write(package / "SHA256SUMS.txt", python_line);
    CHECK(!korean_pack::find_tool(package, python));
    korean_fixture::write(package / "SHA256SUMS.txt", python_line + script_line);
    const auto found = korean_pack::find_tool(package, python);
    CHECK(found && found->script == script && found->python == python);
    korean_fixture::write(script, "tool changed");
    CHECK(!korean_pack::find_tool(package, python));
    fs::remove(script);
    CHECK(!korean_pack::find_tool(package, python));
}

TEST(mods_unfinished_imports_are_removed_and_nothing_else)
{
    korean_fixture fixture;
    const auto install = fixture.root / "install", mods = game_mods::mods_folder(install);
    game_mods::remove_unfinished_imports(install);
    for (const auto* name : {".staging-0a1b2c3d/korean-translation-066/PS5/A.TXT", ".staging-ffffffff/x.txt"})
        korean_fixture::write(mods / name, "half");
    const std::vector<std::string> kept{".staging-0a1b2c3", ".staging-0a1b2c3d4", ".staging-0A1B2C3D x", "my .staging-0a1b2c3d", "pack"};
    for (const auto& name : kept) korean_fixture::write(mods / name / "x.txt", "kept");
    korean_fixture::write(mods / ".staging-12345678", "a file");
    game_mods::remove_unfinished_imports(install);
    CHECK(!fs::exists(mods / ".staging-0a1b2c3d") && !fs::exists(mods / ".staging-ffffffff"));
    for (const auto& name : kept) CHECK(fs::exists(mods / name / "x.txt"));
}

// A player may have made the pack with the package's command and moved it into the mods folder.
TEST(korean_pack_finds_a_pack_made_by_hand)
{
    korean_fixture fixture;
    const auto install = fixture.root / "install [KR] 1";
    const auto mods = game_mods::mods_folder(install);
    CHECK(!korean_pack::installed(install));
    const auto pack = [&](const fs::path& folder, std::string_view title, std::string_view author, std::string_view version)
    {
        korean_fixture::write(mods / folder / "PS5/A.TXT", "x");
        korean_fixture::write(mods / folder / "pack.json", std::format(
            R"({{"name":"{}","author":"{}","version":"{}","game":"show26","files":[{{"path":"PS5/A.TXT","source":"PS5/A.TXT"}}]}})", title, author, version));
    };
    pack("other", "Korean uniforms", "Somebody", "066");
    pack("newer", "Korean PS5 community translation (067)", "Korean PS5 community", "067");
    CHECK(!korean_pack::installed(install));
    pack("korean-066", "Korean PS5 community translation (066)", "Korean PS5 community", "066");
    CHECK(korean_pack::installed(install) == "korean-066");
}

TEST(korean_pack_made_packs_pass_the_same_checks)
{
    korean_fixture fixture;
    const auto install = fixture.root / "install", base = fixture.root / "base";
    korean_fixture::write(base / "PS5/UI/TEXT.LANG_EN", "stock");
    const auto mods = game_mods::mods_folder(install);
    std::string error;
    game_mods::error_detail detail;
    const auto made = [&](const std::string_view json)
    {
        return game_mods::import_made(install, korean_pack::folder_name, [&](const fs::path& pack, game_mods::error_detail&)
        {
            CHECK(!fs::exists(pack) && fs::equivalent(pack.parent_path().parent_path(), mods)); // TEMP can hold a short 8.3 name
            korean_fixture::write(pack / "PS5/UI/TEXT.LANG_EN", "translated");
            korean_fixture::write(pack / "pack.json", json);
            return true;
        }, error, base, detail, "show26");
    };
    const auto leftovers = [&]
    {
        return std::ranges::count_if(fs::directory_iterator(mods), [](const auto& entry) { return entry.path().filename().string().starts_with(".staging-"); });
    };
    const auto name = made(R"({"name":"Korean","game":"show26","files":[{"path":"PS5/UI/TEXT.LANG_EN","source":"PS5/UI/TEXT.LANG_EN"}]})");
    CHECK(name == "korean-translation-066" && detail.code.empty());
    const auto listed = game_mods::list(install, base, "show26");
    CHECK(listed.size() == 1 && listed[0].enabled && listed[0].error.empty() && listed[0].name == *name);
    CHECK(leftovers() == 0);

    CHECK(!made(R"({"name":"Korean","game":"show24","files":[{"path":"PS5/UI/TEXT.LANG_EN","source":"PS5/UI/TEXT.LANG_EN"}]})"));
    CHECK(detail.code == "gameMismatch");
    CHECK(!game_mods::import_made(install, korean_pack::folder_name, [](const fs::path&, game_mods::error_detail& reason)
    {
        reason = {"koreanSpace", {{"size", "2.6 GB"}}};
        return false;
    }, error, base, detail, "show26"));
    CHECK(detail.code == "koreanSpace" && leftovers() == 0);
    CHECK(game_mods::list(install, base, "show26").size() == 1);
}
