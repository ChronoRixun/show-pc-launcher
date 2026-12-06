#include "std_include.hpp"
#include "test.hpp"
#include "games/game.hpp"
#include "mods/roster_saves.hpp"
#include "updater/part_store.hpp"

#include <miniz.h>
#include <fstream>
#include <regex>
#include <utils/finally.hpp>
#include <versions/records.hpp>

namespace
{
    namespace fs = std::filesystem;
    namespace rosters = roster_saves;
    constexpr auto first = "ROST0123456789ABCDEF";
    constexpr auto second = "ROST1111111111111111";
    constexpr auto meta = "ROST0123456789ABCDEF.sce_sys";

    struct fixture
    {
        fs::path work = fs::temp_directory_path() / ("r-" + versions::request_id());
        fs::path source = work / L"Roster source \u00e9";
        fs::path target = work / "saves";
        fs::path zip = work / "rosters.zip";

        fixture() { fs::create_directories(work); }
        ~fixture() { std::error_code ignored; fs::remove_all(work, ignored); }
    };

    void write(const fs::path& path, std::string_view bytes)
    {
        fs::create_directories(path.parent_path());
        CHECK(static_cast<bool>(std::ofstream(path, std::ios::binary) << bytes));
    }

    std::string read(const fs::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    }

    void zip_file(const fs::path& path, const std::vector<std::pair<std::string, std::string>>& entries)
    {
        FILE* file{};
        CHECK(_wfopen_s(&file, path.c_str(), L"wb") == 0);
        const auto close = utils::finally([&] { fclose(file); });
        mz_zip_archive zip{};
        CHECK(mz_zip_writer_init_cfile(&zip, file, 0));
        const auto end = utils::finally([&] { mz_zip_writer_end(&zip); });
        for (const auto& [name, bytes] : entries)
            CHECK(mz_zip_writer_add_mem(&zip, name.c_str(), bytes.data(), bytes.size(), 0));
        CHECK(mz_zip_writer_finalize_archive(&zip));
    }
}

TEST(roster_save_creates_missing_target_and_imports_a_folder_pair)
{
    fixture f;
    write(f.source / first / "payload", "fixture payload");
    write(f.source / meta / "icon0.png", "synthetic icon");
    CHECK(!fs::exists(f.target));
    const auto result = rosters::install(f.target, f.source, false);
    CHECK(result.error.empty());
    CHECK(result.installed == 1 && result.renamed == 0 && result.skipped.empty());
    CHECK(read(f.target / first / "payload") == "fixture payload");
    CHECK(read(f.target / meta / "icon0.png") == "synthetic icon");
    CHECK(std::distance(fs::directory_iterator(f.target), fs::directory_iterator{}) == 2);
}

TEST(roster_save_discards_staging_from_an_interrupted_copy)
{
    fixture f;
    const auto stage = f.target / ".roster-0123456789abcdef";
    write(stage / first / "payload", "interrupted");
    write(f.target / ".roster-unrelated" / "keep", "unrelated");
    write(f.source / first / "payload", "complete");
    const auto listed = rosters::list(f.target);
    CHECK(listed.error.empty() && listed.saves.empty());

    const auto result = rosters::install(f.target, f.source, false);
    CHECK(result.installed == 1 && result.renamed == 0);
    CHECK(read(f.target / first / "payload") == "complete");
    CHECK(!fs::exists(stage));
    CHECK(read(f.target / ".roster-unrelated" / "keep") == "unrelated");
}

TEST(roster_save_keeps_a_published_payload_when_reinstalling_without_metadata)
{
    fixture f;
    const auto stage = f.target / ".roster-0123456789abcdef";
    write(stage / meta / "old", "interrupted metadata");
    write(f.target / first / "payload", "already playable");
    write(f.source / first / "payload", "reinstall");
    write(f.source / meta / "new", "matching metadata");
    const auto listed = rosters::list(f.target);
    CHECK(listed.error.empty() && listed.saves.size() == 1 && listed.saves[0].name == first);
    const auto clash = rosters::install(f.target, f.source, false);
    CHECK(clash.clashes == std::vector<std::string>{first});
    CHECK(!fs::exists(stage));
    CHECK(read(f.target / first / "payload") == "already playable");

    const auto result = rosters::install(f.target, f.source, false, clash.clashes);
    CHECK(result.installed == 1 && result.renamed == 1);
    CHECK(!fs::exists(f.target / meta));
    CHECK(!fs::exists(stage));
    CHECK(read(f.target / first / "payload") == "already playable");
    const auto saves = rosters::list(f.target);
    CHECK(saves.saves.size() == 2);
    for (const auto& save : saves.saves)
        if (save.name != first)
        {
            CHECK(read(f.target / save.name / "payload") == "reinstall");
            CHECK(read(f.target / (save.name + ".sce_sys") / "new") == "matching metadata");
        }
}

TEST(roster_save_reinstalls_over_metadata_from_an_interrupted_publish)
{
    fixture f;
    const auto stage = f.target / ".roster-0123456789abcdef";
    write(stage / first / "payload", "interrupted");
    write(f.target / meta / "old", "unmatched metadata");
    write(f.source / first / "payload", "reinstall");
    write(f.source / meta / "new", "matching metadata");
    CHECK(rosters::payload_folder(f.target, first).empty());
    const auto listed = rosters::list(f.target);
    CHECK(listed.error.empty() && listed.saves.size() == 1);
    CHECK(listed.saves.size() == 1 && listed.saves[0].incomplete && listed.saves[0].name == first);

    const auto result = rosters::install(f.target, f.source, false);
    CHECK(result.installed == 1 && result.renamed == 0);
    CHECK(read(f.target / first / "payload") == "reinstall");
    CHECK(read(f.target / meta / "new") == "matching metadata");
    CHECK(!fs::exists(f.target / meta / "old"));
    CHECK(!fs::exists(stage));
}

TEST(roster_save_imports_valid_zip_with_one_wrapper_and_reports_case_normalization)
{
    fixture f;
    zip_file(f.zip, {{"Shared Rosters/", ""}, {"Shared Rosters/rost0123456789abcdef/payload", "fixture"},
        {"Shared Rosters/rost0123456789abcdef.SCE_SYS/param.bin", "synthetic metadata"}});
    const auto result = rosters::install(f.target, f.zip, true);
    CHECK(result.error.empty());
    CHECK(result.installed == 1 && result.normalized == 1 && result.renamed == 0);
    CHECK(fs::directory_iterator(f.target)->path().filename().string().starts_with("ROST"));
    CHECK(read(f.target / first / "payload") == "fixture");
    CHECK(read(f.target / meta / "param.bin") == "synthetic metadata");
    const auto listed = rosters::list(f.target);
    CHECK(listed.saves.size() == 1 && listed.saves[0].title == first);
    CHECK(listed.saves[0].mtime > 0);
}

TEST(roster_save_installs_several_saves_from_one_zip_and_summarizes_counts)
{
    fixture f;
    zip_file(f.zip, {{std::string(first) + "/payload", "one"}, {std::string(second) + "/payload", "two"}});
    const auto result = rosters::install(f.target, f.zip, true);
    CHECK(result.error.empty());
    CHECK(result.installed == 2 && result.renamed == 0 && result.skipped.empty());
    CHECK(read(f.target / first / "payload") == "one");
    CHECK(read(f.target / second / "payload") == "two");
}

TEST(roster_save_import_rejects_an_out_of_budget_zip_directory_declaration)
{
    fixture f;
    zip_file(f.zip, {{std::string(first) + "/payload", "fixture"}});
    std::fstream file(f.zip, std::ios::in | std::ios::out | std::ios::binary);
    file.seekp(-10, std::ios::end);
    const char beyond_budget[] = {1, 0, 0, 1};
    file.write(beyond_budget, sizeof(beyond_budget));
    file.close();
    CHECK(rosters::install(f.target, f.zip, true).error == "limits");
    CHECK(!fs::exists(f.target));
}

TEST(roster_save_reports_clashes_before_writing_any_save)
{
    fixture f;
    write(f.target / "rost0123456789abcdef" / "payload", "existing");
    write(f.source / first / "payload", "new");
    write(f.source / second / "payload", "another");
    // Cancelling the dialog sends no follow-up request.
    const auto offer = rosters::install(f.target, f.source, false);
    CHECK(offer.error.empty() && offer.installed == 0 && offer.clashes == std::vector<std::string>{first});
    CHECK(read(f.target / first / "payload") == "existing");
    CHECK(!fs::exists(f.target / second));
    CHECK(std::distance(fs::directory_iterator(f.target), fs::directory_iterator{}) == 1);
}

TEST(roster_save_renames_both_folders_to_the_same_unused_slot)
{
    fixture f;
    write(f.target / first / "payload", "existing payload");
    write(f.target / meta / "param.bin", "existing metadata");
    write(f.source / first / "payload", "new");
    write(f.source / meta / "param.bin", "new metadata");
    const auto offer = rosters::install(f.target, f.source, false);
    CHECK(offer.clashes == std::vector<std::string>{first});
    const auto result = rosters::install(f.target, f.source, false, offer.clashes);
    CHECK(result.error.empty() && result.installed == 1 && result.renamed == 1);
    const auto listed = rosters::list(f.target);
    CHECK(listed.saves.size() == 2);
    const auto name = listed.saves[0].name == first ? listed.saves[1].name : listed.saves[0].name;
    CHECK(name != first && std::regex_match(name, std::regex("ROST[0-9A-F]{16}")));
    CHECK(read(f.target / name / "payload") == "new");
    CHECK(read(f.target / (name + ".sce_sys") / "param.bin") == "new metadata");
    CHECK(read(f.target / meta / "param.bin") == "existing metadata");
}

TEST(roster_save_rechecks_new_clashes_before_an_approved_import)
{
    fixture f;
    write(f.target / first / "payload", "existing");
    write(f.source / first / "payload", "incoming one");
    write(f.source / second / "payload", "incoming two");
    const auto offer = rosters::install(f.target, f.source, false);
    write(f.target / second / "payload", "late arrival");
    const auto result = rosters::install(f.target, f.source, false, offer.clashes);
    CHECK(result.clashes.size() == 2 && result.installed == 0);
    CHECK(read(f.target / second / "payload") == "late arrival");
}

TEST(roster_save_rejects_parent_absolute_and_device_paths_in_zip)
{
    fixture f;
    for (const auto name : {"ROST0123456789ABCDEF/../fixture", "C:/fixture", "ROST0123456789ABCDEF/CON.txt"})
    {
        zip_file(f.zip, {{name, "fixture"}});
        CHECK(rosters::install(f.target, f.zip, true).error == "unsafe");
        CHECK(!fs::exists(f.target));
    }
}

TEST(roster_save_rejects_wrong_names_extra_entries_orphan_metadata_and_empty_payloads)
{
    fixture f;
    for (const auto& [path, reason] : std::vector<std::pair<std::string, std::string>>{
        {"ROST000000000000000Z/payload", "layout"}, {"Readme.txt", "layout"}, {"wrapper/deeper/data", "layout"},
        {std::string(meta) + "/param.bin", "orphan"}})
    {
        zip_file(f.zip, {{path, "fixture"}});
        CHECK(rosters::install(f.target, f.zip, true).error == reason);
        CHECK(!fs::exists(f.target));
    }
    fs::create_directories(f.source / first);
    CHECK(rosters::install(f.target, f.source, false).error == "empty");
    write(f.source / first / "payload", "");
    CHECK(rosters::install(f.target, f.source, false).error == "empty");
    write(f.source / first / "payload", "fixture");
    write(f.source / "Readme.txt", "other entry");
    CHECK(rosters::install(f.target, f.source, false).error == "layout");
}

TEST(roster_save_checks_the_combined_file_count_and_size_of_a_pair)
{
    fixture f;
    for (int i = 0; i < 256; ++i) write(f.source / first / std::to_string(i), "x");
    write(f.source / meta / "param.bin", "x");
    CHECK(rosters::install(f.target, f.source, false).error == "limits");
    fs::remove(f.source / first / "0");
    fs::resize_file(f.source / first / "1", 64ull * 1024 * 1024);
    CHECK(rosters::install(f.target, f.source, false).error == "limits");
    CHECK(!fs::exists(f.target));
}

TEST(roster_save_export_round_trip_keeps_both_folders_byte_identical)
{
    fixture f;
    write(f.source / first / L"\u00e9" / "payload", "ab\0cd"sv);
    write(f.source / meta / "param.bin", "metadata");
    fs::create_directory(f.source / first / "empty-dir");
    const auto installed = rosters::install(f.target, f.source, false);
    CHECK(installed.installed == 1);
    CHECK(rosters::export_zip(f.target, first, f.zip).empty());
    const auto other = f.work / "other";
    const auto imported = rosters::install(other, f.zip, true);
    CHECK(imported.error.empty() && imported.installed == 1);
    CHECK(read(other / first / L"\u00e9" / "payload") == "ab\0cd"sv);
    CHECK(read(other / meta / "param.bin") == "metadata");
    std::error_code ec;
    CHECK(fs::is_empty(other / first / "empty-dir", ec) && !ec);
    CHECK(rosters::export_zip(f.target, "../escape", f.zip) == "missing");
    CHECK(rosters::export_zip(f.target, first, f.zip) == "exists");
}

TEST(roster_save_reads_bounded_param_fields_and_uses_fallback_for_invalid_data)
{
    std::string bytes(1328, '\0');
    bytes.replace(0, 14, "Fixture Lineup");
    bytes.replace(1288, 4, "\x00\xf1\x53\x65"sv);
    auto details = rosters::parse_param(bytes);
    CHECK(details.title == "Fixture Lineup" && details.mtime == 1700000000);
    CHECK(rosters::parse_param("short").title.empty());
    const auto overlong = rosters::parse_param(std::string(128, 'X') + bytes.substr(128));
    CHECK(overlong.title.empty() && overlong.mtime == 1700000000);
    bytes[0] = '\xff';
    CHECK(rosters::parse_param(bytes).title.empty());
    CHECK(rosters::parse_param(std::string(1328, '\xff')).mtime == 0);
}

TEST(roster_save_target_is_available_only_to_a_game_with_the_descriptor)
{
    fixture f;
    CHECK(rosters::folder(f.work, games::show23) == f.work / "data/profiles/default/engine/user/savedata/1/CUSA35521");
    CHECK(rosters::folder(f.work, games::show20).empty());
    CHECK(rosters::folder(f.work, games::show20).empty());
}

TEST(roster_save_removal_refuses_an_active_game_and_invalid_slot)
{
    fixture f;
    write(f.target / first / "payload", "fixture");
    CHECK(rosters::remove(f.target, first, true) == "playing");
    CHECK(rosters::remove(f.target, "../escape", false) == "missing");
    CHECK(read(f.target / first / "payload") == "fixture");
}

TEST(roster_save_import_does_not_require_an_idle_runtime)
{
    fixture f;
    write(f.source / first / "payload", "fixture during Play");
    const parts::runtime_lease playing(f.work, false);
    CHECK(playing);
    const parts::runtime_lease idle(f.work, true);
    CHECK(!idle && idle.busy());
    CHECK(rosters::install(f.target, f.source, false).installed == 1);
    CHECK(read(f.target / first / "payload") == "fixture during Play");
}

TEST(roster_save_recycles_the_payload_and_the_optional_metadata)
{
    fixture f;
    write(f.target / first / "payload", "fixture");
    write(f.target / meta / "param.bin", "fixture");
    CHECK(rosters::remove(f.target, first, false).empty());
    CHECK(fs::is_empty(f.target));
}

TEST(roster_save_recycles_metadata_without_a_payload)
{
    fixture f;
    write(f.target / meta / "param.bin", "fixture");
    CHECK(rosters::remove(f.target, first, true) == "playing");
    CHECK(fs::exists(f.target / meta));
    CHECK(rosters::remove(f.target, first, false).empty());
    CHECK(fs::is_empty(f.target));
}

TEST(show24_roster_save_install_list_export_and_remove)
{
    fixture f;
    const auto target = rosters::folder(f.work, games::show24);
    CHECK(target == f.work / "data/profiles/default/engine/user/savedata/1/CUSA43942");
    if (target.empty()) return;
    write(f.source / first / "SAVE_000.dat", "Synthetic Show24 lineup");
    std::string param(1328, '\0');
    param.replace(0, 14, "Fixture Show24");
    write(f.source / meta / "param.bin", param);
    CHECK(rosters::install(target, f.source, false).installed == 1);
    const auto listing = rosters::list(target);
    CHECK(listing.error.empty() && listing.saves.size() == 1);
    if (listing.saves.empty()) return;
    CHECK(listing.saves[0].title == "Fixture Show24");
    CHECK(rosters::export_zip(target, first, f.zip).empty());
    CHECK(rosters::install(f.work / "roundtrip", f.zip, true).installed == 1);
    CHECK(read(f.work / "roundtrip" / first / "SAVE_000.dat") == "Synthetic Show24 lineup");
    CHECK(rosters::remove(target, first, false).empty());
    CHECK(rosters::list(target).saves.empty());
}
