#include "std_include.hpp"
#include "test.hpp"
#include "games/game.hpp"
#include "mods/roster_saves.hpp"
#include "show23/input_paths.hpp"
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
        ~fixture() { std::error_code ignored; fs::remove_all(show23::input_paths::extended(work), ignored); }
    };

    void write(const fs::path& path, std::string_view bytes)
    {
        fs::create_directories(show23::input_paths::extended(path.parent_path()));
        CHECK(static_cast<bool>(std::ofstream(fs::path(show23::input_paths::extended(path)), std::ios::binary) << bytes));
    }

    std::string read(const fs::path& path)
    {
        std::ifstream file(fs::path(show23::input_paths::extended(path)), std::ios::binary);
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

TEST(show24_roster_library_keeps_one_active_and_exports_both_states)
{
    fixture f;
    const auto store = rosters::folders(f.work, games::show24);
    CHECK(store.active == f.work / "data/profiles/default/engine/user/savedata/1/CUSA43942");
    CHECK(store.inactive == f.work / "data/profiles/default/engine/roster-saves-inactive/CUSA43942");
    CHECK(games::show23.roster_saves && !games::show23.roster_saves->single_active);
    write(f.source / first / "SAVE_000.dat", "one");
    write(f.source / meta / "param.bin", "first metadata");
    CHECK(rosters::install(store, f.source, false).installed == 1);
    CHECK(read(store.active / first / "SAVE_000.dat") == "one");
    const auto source2 = f.work / "second-source";
    write(source2 / second / "SAVE_000.dat", "two");
    write(source2 / (std::string(second) + ".sce_sys") / "param.bin", "second metadata");
    CHECK(rosters::install(store, source2, false).needs_choice);
    CHECK(!fs::exists(store.inactive / second));
    CHECK(rosters::install(store, source2, false, {}, rosters::install_mode::inactive).installed == 1);
    CHECK(rosters::list(store).saves.size() == 2);
    CHECK(rosters::export_zip(store, second, true, f.zip).empty());
    CHECK(rosters::make_active(store, second, false).empty());
    CHECK(read(store.active / second / "SAVE_000.dat") == "two");
    CHECK(read(store.inactive / first / "SAVE_000.dat") == "one");
    CHECK(!fs::exists(store.active / first) && !fs::exists(store.active / meta));
    CHECK(rosters::export_zip(store, second, false, f.work / "active.zip").empty());
    CHECK(rosters::remove(store, first, true, false).empty());
    CHECK(rosters::remove(store, second, false, false).empty());
    CHECK(rosters::list(store).saves.empty());
}

TEST(show24_roster_library_checks_clashes_in_both_folders_and_blocks_running_changes)
{
    fixture f;
    const auto store = rosters::folders(f.work, games::show24);
    write(f.source / first / "payload", "one");
    CHECK(rosters::install(store, f.source, false).installed == 1);
    const auto offer = rosters::install(store, f.source, false, {}, rosters::install_mode::inactive, true);
    CHECK(offer.clashes == std::vector<std::string>{first});
    const auto copy = rosters::install(store, f.source, false, offer.clashes, rosters::install_mode::inactive, true);
    CHECK(copy.installed == 1 && copy.renamed == 1);
    const auto all = rosters::list(store, true);
    CHECK(all.saves.size() == 2);
    const auto inactive = std::ranges::find_if(all.saves, [](const auto& row) { return !row.active; });
    CHECK(inactive != all.saves.end());
    if (inactive == all.saves.end()) return;
    CHECK(rosters::make_active(store, inactive->name, true) == "playing");
    CHECK(rosters::park(store, first, true) == "playing");
    CHECK(rosters::remove(store, inactive->name, true, true) == "playing");
    CHECK(rosters::install(store, f.source, false, {}, rosters::install_mode::active, true).error == "playing");
    CHECK(rosters::park(store, first, false).empty());
    CHECK(rosters::list(store).saves.size() == 2);
    CHECK(rosters::install(store, f.source, false, {}, rosters::install_mode::inactive).clashes == std::vector<std::string>{first});
    CHECK(rosters::list(store).saves.size() == 2);
}

TEST(show24_roster_library_resolves_several_manually_active_saves)
{
    fixture f;
    const auto store = rosters::folders(f.work, games::show24);
    write(store.active / first / "payload", "one");
    write(store.active / second / "payload", "two");
    CHECK(rosters::list(store).multiple_active);
    CHECK(rosters::make_active(store, second, false).empty());
    const auto after = rosters::list(store);
    CHECK(after.saves.size() == 2 && !after.multiple_active);
    CHECK(read(store.active / second / "payload") == "two");
    CHECK(read(store.inactive / first / "payload") == "one");
}

TEST(show24_roster_library_recovers_each_park_and_publish_move)
{
    for (const char direction : {'P', 'A'}) for (unsigned step = 0; step <= 2; ++step)
    {
        fixture f;
        const auto store = rosters::folders(f.work, games::show24);
        const auto source = direction == 'A' ? store.inactive : store.active;
        const auto target = direction == 'A' ? store.active : store.inactive;
        write(source / first / "payload", "complete payload");
        write(source / meta / "param.bin", "matching metadata");
        fs::create_directories(target);
        write(store.inactive / ".roster-transfer", std::string(1, direction) + "1 " + first);
        if (step >= 1) fs::rename(source / (direction == 'A' ? meta : first), target / (direction == 'A' ? meta : first));
        if (step >= 2) fs::rename(source / (direction == 'A' ? first : meta), target / (direction == 'A' ? first : meta));
        const auto recovered = rosters::list(store);
        CHECK(recovered.error.empty() && recovered.saves.size() == 1);
        CHECK(read(target / first / "payload") == "complete payload");
        CHECK(read(target / meta / "param.bin") == "matching metadata");
        CHECK(!fs::exists(source / first) && !fs::exists(source / meta));
        CHECK(!fs::exists(store.inactive / ".roster-transfer"));
        CHECK(rosters::list(store).saves.size() == 1);
    }
}

TEST(show24_roster_library_recovers_each_make_active_swap_boundary)
{
    for (unsigned step = 0; step <= 6; ++step)
    {
        fixture f;
        const auto store = rosters::folders(f.work, games::show24);
        const auto second_meta = std::string(second) + ".sce_sys";
        write(store.active / first / "payload", "old");
        write(store.active / meta / "param.bin", "old metadata");
        write(store.inactive / second / "payload", "new");
        write(store.inactive / second_meta / "param.bin", "new metadata");
        write(store.inactive / ".roster-choice", std::string("A0 ") + second);
        if (step >= 1) write(store.inactive / ".roster-transfer", std::string("P1 ") + first);
        if (step >= 2) fs::rename(store.active / first, store.inactive / first);
        if (step >= 3) fs::rename(store.active / meta, store.inactive / meta);
        if (step >= 4) { fs::remove(store.inactive / ".roster-transfer"); write(store.inactive / ".roster-transfer", std::string("A1 ") + second); }
        if (step >= 5) fs::rename(store.inactive / second_meta, store.active / second_meta);
        if (step >= 6) fs::rename(store.inactive / second, store.active / second);
        const auto after = rosters::list(store);
        CHECK(after.error.empty() && after.saves.size() == 2 && !after.multiple_active);
        CHECK(read(store.active / second / "payload") == "new");
        CHECK(read(store.active / second_meta / "param.bin") == "new metadata");
        CHECK(read(store.inactive / first / "payload") == "old");
        CHECK(read(store.inactive / meta / "param.bin") == "old metadata");
        CHECK(!fs::exists(store.active / first) && !fs::exists(store.inactive / second));
        CHECK(!fs::exists(store.inactive / ".roster-choice") && !fs::exists(store.inactive / ".roster-transfer"));
    }
}

TEST(show24_roster_library_refuses_unsafe_or_conflicting_recovery_records)
{
    fixture f;
    const auto store = rosters::folders(f.work, games::show24);
    write(store.active / first / "payload", "original");
    write(store.inactive / first / "payload", "manual duplicate");
    write(store.inactive / ".roster-transfer", std::string("P0 ") + first);
    CHECK(!rosters::list(store).error.empty());
    CHECK(read(store.active / first / "payload") == "original");
    CHECK(read(store.inactive / first / "payload") == "manual duplicate");
    write(store.inactive / ".roster-transfer", "A0 ../../outside");
    CHECK(rosters::list(store).error == "recovery");
    CHECK(read(store.active / first / "payload") == "original");
}

TEST(show24_roster_library_recovers_each_install_as_active_publish_move)
{
    for (unsigned step = 0; step <= 2; ++step)
    {
        fixture f;
        const auto store = rosters::folders(f.work, games::show24);
        const auto stage = store.inactive / ".roster-0123456789abcdef";
        const auto second_meta = std::string(second) + ".sce_sys";
        write(store.active / first / "payload", "old active");
        write(stage / second / "payload", "incoming");
        write(stage / second_meta / "param.bin", "incoming metadata");
        write(store.inactive / ".roster-publish", std::string("0123456789abcdef ") + second + " " + second + " 3");
        if (step >= 1) fs::rename(stage / second_meta, store.inactive / second_meta);
        if (step >= 2) fs::rename(stage / second, store.inactive / second);
        const auto after = rosters::list(store);
        CHECK(after.error.empty() && after.saves.size() == 2 && !after.multiple_active);
        CHECK(read(store.active / second / "payload") == "incoming");
        CHECK(read(store.active / second_meta / "param.bin") == "incoming metadata");
        CHECK(read(store.inactive / first / "payload") == "old active");
        CHECK(!fs::exists(store.inactive / second) && !fs::exists(store.active / first));
        CHECK(!fs::exists(stage) && !fs::exists(store.inactive / ".roster-publish"));
    }
}

TEST(show24_roster_library_defers_active_recovery_while_playing)
{
    fixture f;
    const auto store = rosters::folders(f.work, games::show24);
    write(store.active / first / "payload", "playing");
    write(store.inactive / ".roster-transfer", std::string("P0 ") + first);
    CHECK(rosters::list(store, true).error == "playing");
    CHECK(read(store.active / first / "payload") == "playing");
    CHECK(rosters::list(store).error.empty());
    CHECK(read(store.inactive / first / "payload") == "playing");
}

TEST(roster_save_recycle_refusal_restores_both_folders)
{
    fixture f;
    write(f.target / first / "payload", "keep payload");
    write(f.target / meta / "param.bin", "keep metadata");
    // The payload can move, but the pinned metadata directory cannot. The whole pair must return.
    const auto pinned = show23::input_paths::inspect(f.target / meta);
    CHECK(pinned.directory);
    CHECK(rosters::remove(f.target, first, false) == "recycle");
    CHECK(read(f.target / first / "payload") == "keep payload");
    CHECK(read(f.target / meta / "param.bin") == "keep metadata");
    CHECK(std::distance(fs::directory_iterator(f.target), fs::directory_iterator{}) == 2);
}

TEST(roster_save_recovers_each_interrupted_recycle_staging_move)
{
    for (unsigned step = 0; step <= 2; ++step)
    {
        fixture f;
        const auto stage = f.target / ".roster-remove-0123456789abcdef";
        write(f.target / first / "payload", "keep payload");
        write(f.target / meta / "param.bin", "keep metadata");
        fs::create_directory(stage);
        if (step >= 1) fs::rename(f.target / first, stage / first);
        if (step >= 2) fs::rename(f.target / meta, stage / meta);
        const auto restored = rosters::list(f.target);
        CHECK(restored.error.empty() && restored.saves.size() == 1);
        CHECK(read(f.target / first / "payload") == "keep payload");
        CHECK(read(f.target / meta / "param.bin") == "keep metadata");
        CHECK(!fs::exists(stage));
    }
}

TEST(show24_roster_long_paths_rename_and_recycle_refusal_preserves_the_pair)
{
    fixture f;
    const auto store = rosters::folders(f.work / std::string(100, 'x'), games::show24);
    write(store.active / first / "payload", "long payload");
    write(store.active / meta / "param.bin", "long metadata");
    CHECK(rosters::park(store, first, false).empty());
    CHECK(rosters::make_active(store, first, false).empty());
    CHECK(rosters::remove(store, first, false, false) == "recycle");
    CHECK(read(store.active / first / "payload") == "long payload");
    CHECK(read(store.active / meta / "param.bin") == "long metadata");
    CHECK(!fs::exists(store.inactive / first) && !fs::exists(store.inactive / meta));
}

TEST(show23_roster_removal_recovery_waits_until_play_stops)
{
    fixture f;
    const auto store = rosters::folders(f.work, games::show23);
    const auto stage = store.active / ".roster-remove-0123456789abcdef";
    write(stage / first / "payload", "pending removal");
    write(f.source / second / "payload", "incoming");
    CHECK(rosters::list(store, true).saves.empty());
    CHECK(!fs::exists(store.active / first));
    CHECK(rosters::install(store, f.source, false, {}, rosters::install_mode::automatic, true).error == "playing");
    CHECK(!fs::exists(store.active / first) && !fs::exists(store.active / second));
    CHECK(rosters::list(store).saves.size() == 1);
    CHECK(read(store.active / first / "payload") == "pending removal");
}

TEST(show24_activation_recovers_pending_removal_before_parking_the_active_set)
{
    fixture f;
    const auto store = rosters::folders(f.work, games::show24);
    const auto stage = store.active / ".roster-remove-0123456789abcdef";
    write(stage / first / "payload", "old active");
    write(store.inactive / second / "payload", "chosen");
    CHECK(rosters::make_active(store, second, false).empty());
    const auto after = rosters::list(store);
    CHECK(after.error.empty() && after.saves.size() == 2 && !after.multiple_active);
    CHECK(read(store.active / second / "payload") == "chosen");
    CHECK(read(store.inactive / first / "payload") == "old active");
    CHECK(!fs::exists(store.active / first));
}
