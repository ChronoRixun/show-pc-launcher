#include "test.hpp"
#include "games/show24/faces.hpp"
#include "mods/game_mods.hpp"
#include "mods/pack_order.hpp"
#include "show23/input_paths.hpp"

#include <versions/records.hpp>

#include <algorithm>
#include <fstream>
#include <format>
#include <stdexcept>

// Show 24's face import: the built-in pack, its folder entry and its checks. All data is synthetic.
namespace
{
    namespace fs = std::filesystem;
    namespace faces = show24::faces;

    constexpr auto base_sha = "cae662172fd450bb0cd710a769079c05bfc5d8e35efa6576edc7d0377afdd4a2";
    constexpr auto update_sha = "2937013f2181810606b2a799b05bda2849f3e369a20982a4138f0e0a55984ce4";
    // The documented listing digests of the pack faces_fixture writes (computed independently).
    constexpr auto rosters_sha = "7f29e3f6a99687eb317fea261561e75a522ab152b5b0b3552c062984443c5f4c";
    constexpr auto pack_sha = "9aa0192b1e2b51f40a124814594171d49a5d6e936350f497191301a4520b16e0";
    constexpr auto pack_json = R"({"name":"Faces","files":[{"path":"PS4/CHARACTERS/HEADS","source":"heads"},)"
        R"({"path":"FRONTEND/STATS/PLAYERS.BIN","source":"rosters/PLAYERS.BIN"},)"
        R"({"path":"FRONTEND/STATS/ROSTER.DAT","source":"rosters/ROSTER.DAT"},)"
        R"({"path":"FRONTEND/STATS/ROSTER_LIVE.DAT","source":"rosters/ROSTER_LIVE.DAT"}]})";

    std::string report_json(std::string_view server = "0.2.0", std::string_view source = "base")
    {
        return std::string(R"({"version":1,"inputs":{"base_eboot_sha256":")") + base_sha +
            R"(","update_eboot_sha256":")" + update_sha + R"(","server_version":")" + std::string(server) +
            R"(","roster_source":")" + std::string(source) + R"("},)"
            R"("counts":{"updated":1,"new_matched":1,"new_skipped":2,"files":6,"bytes":31},)"
            R"("new_heads":[{"stem":"NEW_ONE","player_id":1,"online_id":2,"files":["heads/NEW_ONE/NEW_ONE_HEAD.PS4"]}],)"
            R"("rosters_sha256":")" + rosters_sha + R"(","pack_sha256":")" + pack_sha + R"("})";
    }

    struct faces_fixture
    {
        fs::path root = fs::temp_directory_path() / ("show24-faces-" + versions::request_id());
        fs::path install = root / "install";
        fs::path base = root / "base";
        fs::path mods = game_mods::mods_folder(install);
        fs::path pack = mods / std::string(pack_order::builtin_faces);

        faces_fixture()
        {
            if (!fs::create_directory(root)) throw std::runtime_error("Could not create the faces fixture.");
            write("base/PS4/CHARACTERS/HEADS/OLD_ONE/OLD_ONE_HEAD.PS4", "stock");
            write("base/FRONTEND/STATS/PLAYERS.BIN", "stock");
            write("base/FRONTEND/STATS/ROSTER.DAT", "stock");
            write("base/FRONTEND/STATS/ROSTER_LIVE.DAT", "stock");
        }

        ~faces_fixture()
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
            if (!file) throw std::runtime_error("Could not write the faces fixture.");
        }

        // A generated pack in `folder` (relative to the root).
        void generated(const fs::path& folder, std::string_view report = {})
        {
            write(folder / "pack.json", pack_json);
            write(folder / "heads/NEW_ONE/NEW_ONE_HEAD.PS4", "head");
            write(folder / "heads/OLD_ONE/OLD_ONE_HEAD.PS4", "old");
            write(folder / "rosters/PLAYERS.BIN", "players");
            write(folder / "rosters/ROSTER.DAT", "roster");
            write(folder / "rosters/ROSTER_LIVE.DAT", "live");
            write(folder / "report.json", report.empty() ? report_json() : report);
        }

        fs::path relative(const fs::path& path) const
        {
            return path.lexically_relative(root);
        }

        show23::game_record record() const
        {
            show23::game_record result;
            result.base.path = base;
            result.base.executable_sha256 = base_sha;
            result.update = show23::game_folder{};
            result.update->path = root / "update";
            result.update->executable_sha256 = update_sha;
            return result;
        }
    };

    std::string swapped(std::string text, std::string_view from, std::string_view to)
    {
        const auto at = text.find(from);
        if (at == text.npos) throw std::runtime_error("The faces fixture has no such text.");
        return text.replace(at, from.size(), to);
    }

    game_mods::builtin_policy passing()
    {
        return {true, [](const fs::path&) { return std::string{}; }};
    }
}

TEST(face_report_parses_the_generator_shape_and_refuses_others)
{
    std::string error;
    const auto parsed = faces::parse_report(report_json(), error);
    CHECK(parsed && error.empty());
    CHECK(parsed && parsed->updated == 1 && parsed->new_matched == 1 && parsed->new_skipped == 2);
    CHECK(parsed && parsed->new_heads.size() == 1 && parsed->new_heads[0].files[0] == "heads/NEW_ONE/NEW_ONE_HEAD.PS4");
    CHECK(parsed && parsed->inputs.roster_source == "base");

    CHECK(!faces::parse_report(swapped(report_json(), "\"version\":1", "\"version\":2"), error));
    CHECK(!faces::parse_report(swapped(report_json(), "heads/NEW_ONE/NEW_ONE_HEAD", "heads/../NEW_ONE_HEAD"), error));
    CHECK(!faces::parse_report(swapped(report_json(), "heads/NEW_ONE/NEW_ONE_HEAD", "heads/OTHER/NEW_ONE_HEAD"), error));
    CHECK(!faces::parse_report(swapped(report_json(), "\"new_matched\":1", "\"new_matched\":2"), error));
    CHECK(!faces::parse_report(swapped(report_json(), "7f29e3f6", "7F29E3F6"), error));
    CHECK(!faces::parse_report("[]", error));
}

TEST(face_listing_digest_follows_the_documented_method)
{
    faces_fixture fixture;
    fixture.generated(fixture.relative(fixture.pack));
    CHECK(faces::listing_sha256(fixture.pack, {faces::roster_files.begin(), faces::roster_files.end()}) == rosters_sha);
    const auto files = faces::pack_files(fixture.pack);
    CHECK(files && files->size() == 6);
    CHECK(files && faces::listing_sha256(fixture.pack, *files) == pack_sha);
    CHECK(!faces::listing_sha256(fixture.pack, {"rosters/MISSING.BIN"}));
}

TEST(face_checks_find_missing_heads_changed_rosters_and_stale_inputs)
{
    faces_fixture fixture;
    fixture.generated(fixture.relative(fixture.pack));
    const auto record = fixture.record();
    CHECK(faces::quick_check(fixture.pack).empty());
    CHECK(faces::full_check(fixture.pack).empty());
    CHECK(faces::play_check(fixture.pack, record, "0.2.0", std::nullopt).empty());
    CHECK(faces::play_check(fixture.pack, record, "0.2.0", faces::roster_source(fixture.install)).empty());
    CHECK(!faces::play_check(fixture.pack, record, "0.2.1", std::nullopt).empty());
    CHECK(!faces::play_check(fixture.pack, record, "0.2.0", std::string("update")).empty());
    auto without_update = record;
    without_update.update.reset();
    CHECK(!faces::play_check(fixture.pack, without_update, "0.2.0", std::nullopt).empty());

    fixture.write(fixture.relative(fixture.pack / "rosters/ROSTER.DAT"), "edited");
    CHECK(!faces::quick_check(fixture.pack).empty());
    fixture.write(fixture.relative(fixture.pack / "rosters/ROSTER.DAT"), "roster");
    CHECK(faces::quick_check(fixture.pack).empty());
    fs::remove(fixture.pack / "heads/NEW_ONE/NEW_ONE_HEAD.PS4");
    CHECK(!faces::quick_check(fixture.pack).empty());
    fixture.write(fixture.relative(fixture.pack / "heads/NEW_ONE/NEW_ONE_HEAD.PS4"), "head");
    fixture.write(fixture.relative(fixture.pack / "heads/OLD_ONE/extra.bin"), "extra");
    CHECK(faces::quick_check(fixture.pack).empty());
    CHECK(!faces::full_check(fixture.pack).empty());
}

TEST(face_pack_json_must_be_exactly_the_folder_and_three_rosters)
{
    CHECK(faces::expected_pack_json(pack_json));
    CHECK(!faces::expected_pack_json(R"({"files":[{"path":"PS4/CHARACTERS/HEADS","source":"heads"}]})"));
    std::string extra = pack_json;
    extra.insert(extra.size() - 2, R"(,{"path":"PS4/OTHER.BIN","source":"other.bin"})");
    CHECK(!faces::expected_pack_json(extra));
    std::string redirects = pack_json;
    redirects.insert(redirects.size() - 1, R"(,"redirects":[])");
    CHECK(!faces::expected_pack_json(redirects));
}

TEST(face_progress_lines_are_parsed_strictly)
{
    faces::progress state;
    CHECK(faces::parse_progress_line("faces: copied 12/4083\r", state) && state.copied == 12 && state.total == 4083);
    CHECK(!faces::parse_progress_line("faces: copied 13/12", state) && state.copied == 12);
    CHECK(!faces::parse_progress_line("faces: copied x/12", state));
    CHECK(!faces::parse_progress_line("import: page 1/2", state));
    CHECK(faces::parse_progress_line("faces: done", state) && state.done);
}

TEST(builtin_face_pack_maps_its_folder_in_one_entry_and_stays_first)
{
    faces_fixture fixture;
    fixture.generated(fixture.relative(fixture.pack));
    fixture.write(fixture.relative(fixture.mods / "Uniforms/pack.json"),
        R"({"files":[{"path":"PS4/CHARACTERS/HEADS/OLD_ONE/OLD_ONE_HEAD.PS4","source":"head.bin"}]})");
    fixture.write(fixture.relative(fixture.mods / "Uniforms/head.bin"), "player pack");
    fixture.write(fixture.relative(fixture.mods / "load-order.txt"), "+Uniforms\n+_builtin-faces-121\n");

    const auto order = pack_order::current(fixture.mods);
    CHECK(order.size() == 2 && pack_order::is_builtin(order[0].name));
    std::string error;
    CHECK(game_mods::set_order(fixture.install, {"Uniforms", "_builtin-faces-121"}, error));
    CHECK(pack_order::is_builtin(pack_order::current(fixture.mods)[0].name));

    const auto policy = passing();
    const auto overlay = game_mods::build_overlay(fixture.install, fixture.base, error, &policy);
    CHECK(overlay && overlay->skipped.empty());
    CHECK(overlay && overlay->manifest == "BBMODS1\n"
        "F\tPS4/CHARACTERS/HEADS\t_builtin-faces-121/heads\n"
        "F\tFRONTEND/STATS/PLAYERS.BIN\t_builtin-faces-121/rosters/PLAYERS.BIN\n"
        "F\tFRONTEND/STATS/ROSTER.DAT\t_builtin-faces-121/rosters/ROSTER.DAT\n"
        "F\tFRONTEND/STATS/ROSTER_LIVE.DAT\t_builtin-faces-121/rosters/ROSTER_LIVE.DAT\n"
        "F\tPS4/CHARACTERS/HEADS/OLD_ONE/OLD_ONE_HEAD.PS4\tUniforms/head.bin\n");

    const auto listed = game_mods::list(fixture.install, fixture.base, "show24");
    CHECK(listed.size() == 2 && listed[0].builtin && listed[0].error.empty() && !listed[0].missing_destination_count);
    CHECK(!game_mods::uninstall(fixture.install, "_builtin-faces-121", error));
}

TEST(builtin_face_pack_is_skipped_whole_for_old_runtimes_failed_checks_and_roster_conflicts)
{
    faces_fixture fixture;
    fixture.generated(fixture.relative(fixture.pack));
    std::string error;

    auto overlay = game_mods::build_overlay(fixture.install, fixture.base, error);
    CHECK(overlay && overlay->manifest.empty() && overlay->skipped.size() == 1 && overlay->skipped[0].code == "facesNeedsUpdate");
    const game_mods::builtin_policy old_runtime{false, {}};
    overlay = game_mods::build_overlay(fixture.install, fixture.base, error, &old_runtime);
    CHECK(overlay && overlay->manifest.empty() && overlay->skipped[0].code == "facesNeedsUpdate");
    const game_mods::builtin_policy failing{true, [](const fs::path&) { return std::string("missing"); }};
    overlay = game_mods::build_overlay(fixture.install, fixture.base, error, &failing);
    CHECK(overlay && overlay->manifest.empty() && overlay->skipped[0].code == "facesRepair");

    fixture.write(fixture.relative(fixture.mods / "Rosters/pack.json"),
        R"({"files":[{"path":"frontend/stats/roster.dat","source":"r.dat"},{"path":"FRONTEND/STATS/ROSTER_LIVE.DAT","source":"r.dat"}]})");
    fixture.write(fixture.relative(fixture.mods / "Rosters/r.dat"), "player roster");
    const auto policy = passing();
    overlay = game_mods::build_overlay(fixture.install, fixture.base, error, &policy);
    CHECK(overlay && overlay->skipped.size() == 1 && overlay->skipped[0].code == "facesConflict" &&
        overlay->skipped[0].other == "Rosters");
    CHECK(overlay && overlay->packs == std::vector<std::string>{"Rosters"});
}

TEST(folder_entries_are_accepted_for_player_packs_when_the_runtime_reads_them)
{
    faces_fixture fixture;
    fixture.write(fixture.relative(fixture.mods / "Heads/pack.json"),
        R"({"files":[{"path":"PS4/CHARACTERS/HEADS","source":"heads"}]})");
    fixture.write(fixture.relative(fixture.mods / "Heads/heads/OLD_ONE/OLD_ONE_HEAD.PS4"), "player pack");

    std::string error;
    const auto unsupported = game_mods::list(fixture.install, fixture.base, "show24");
    CHECK(unsupported.size() == 1 && unsupported[0].detail.code == "folderNeedsUpdate" && unsupported[0].folders == 1);

    const auto listed = game_mods::list(fixture.install, fixture.base, "show24", true);
    CHECK(listed.size() == 1 && listed[0].error.empty() && listed[0].folders == 1 && listed[0].files == 2);
    CHECK(!listed[0].missing_destination_count);

    // Without a policy Play skips the pack; with folder files it writes one folder record.
    const auto skipped = game_mods::build_overlay(fixture.install, fixture.base, error);
    CHECK(skipped && skipped->manifest.empty() && skipped->skipped.size() == 1 &&
        skipped->skipped[0].code == "folderNeedsUpdate");
    const game_mods::builtin_policy policy{true, {}};
    const auto overlay = game_mods::build_overlay(fixture.install, fixture.base, error, &policy);
    CHECK(overlay && overlay->skipped.empty());
    CHECK(overlay && overlay->manifest == "BBMODS1\nF\tPS4/CHARACTERS/HEADS\tHeads/heads\n");

    // Install refuses the same pack without the capability and accepts it with it.
    fixture.write("source/Pack/pack.json", R"({"files":[{"path":"PS4/CHARACTERS/HEADS","source":"heads"}]})");
    fixture.write("source/Pack/heads/OLD_TWO/OLD_TWO_HEAD.PS4", "another pack");
    game_mods::error_detail detail;
    CHECK(!game_mods::import(fixture.install, fixture.root / "source/Pack", false, error, fixture.base, nullptr, &detail));
    CHECK(detail.code == "folderNeedsUpdate");
    const auto name = game_mods::import(fixture.install, fixture.root / "source/Pack", false, error, fixture.base, nullptr, &detail, true);
    CHECK(name == "Pack" && detail.code.empty());
}

TEST(folder_entries_refuse_unsafe_children_missing_folders_and_overlaps)
{
    {
        faces_fixture fixture;
        fixture.write(fixture.relative(fixture.mods / "Long/pack.json"),
            R"({"files":[{"path":"PS4/CHARACTERS/HEADS","source":"heads"}]})");
        const auto component = std::string(120, 'a');
        const auto child = fixture.mods / "Long/heads" / component / component / component / component / "child.bin";
        const auto extended = fs::path(show23::input_paths::extended(child));
        fs::create_directories(extended.parent_path());
        { std::ofstream output(extended); output << "long"; CHECK(output.good()); }
        const auto listed = game_mods::list(fixture.install, fixture.base, "show24", true);
        CHECK(listed.size() == 1 && listed[0].detail.code == "folderPath");
        CHECK(listed.size() == 1 && !listed[0].detail.values.empty() &&
            listed[0].detail.values.front().first == "path" && listed[0].detail.values.front().second.size() > 480);
    }
    {
        faces_fixture fixture;
        fixture.write(fixture.relative(fixture.mods / "Wrong/pack.json"),
            R"({"files":[{"path":"PS4/NOPE","source":"heads"}]})");
        fixture.write(fixture.relative(fixture.mods / "Wrong/heads/face.bin"), "face");
        const auto listed = game_mods::list(fixture.install, fixture.base, "show24", true);
        CHECK(listed.size() == 1 && listed[0].detail.code == "folderDestination");
    }
    {
        faces_fixture fixture;
        fixture.write(fixture.relative(fixture.mods / "FolderFirst/pack.json"),
            R"({"files":[{"path":"PS4/CHARACTERS/HEADS","source":"heads"},{"path":"PS4/CHARACTERS/HEADS/OLD_ONE/OLD_ONE_HEAD.PS4","source":"child.bin"}]})");
        fixture.write(fixture.relative(fixture.mods / "FolderFirst/heads/face.bin"), "face");
        fixture.write(fixture.relative(fixture.mods / "FolderFirst/child.bin"), "child");
        fixture.write(fixture.relative(fixture.mods / "FileFirst/pack.json"),
            R"({"files":[{"path":"PS4/CHARACTERS/HEADS/OLD_ONE/OLD_ONE_HEAD.PS4","source":"child.bin"},{"path":"PS4/CHARACTERS/HEADS","source":"heads"}]})");
        fixture.write(fixture.relative(fixture.mods / "FileFirst/heads/face.bin"), "face");
        fixture.write(fixture.relative(fixture.mods / "FileFirst/child.bin"), "child");
        const auto listed = game_mods::list(fixture.install, fixture.base, "show24", true);
        CHECK(listed.size() == 2);
        for (const auto& pack : listed) CHECK(pack.detail.code == "folderOverlap");
    }
}

TEST(builtin_face_pack_conflicts_with_another_packs_folder_entry)
{
    faces_fixture fixture;
    fixture.generated(fixture.relative(fixture.pack));
    fixture.write(fixture.relative(fixture.mods / "Folder/pack.json"),
        R"({"files":[{"path":"FRONTEND/STATS","source":"stats"}]})");
    fixture.write(fixture.relative(fixture.mods / "Folder/stats/extra.bin"), "face");
    fixture.write(fixture.relative(fixture.mods / "load-order.txt"), "+_builtin-faces-121\n+Folder\n");
    std::string error;
    const auto policy = passing();
    const auto overlay = game_mods::build_overlay(fixture.install, fixture.base, error, &policy);
    CHECK(overlay && overlay->packs == std::vector<std::string>{"Folder"});
    CHECK(overlay && overlay->skipped.size() == 1 && overlay->skipped[0].code == "facesConflict" &&
        overlay->skipped[0].other == "Folder");
}

TEST(face_import_classifies_a_server_roster_refusal)
{
    auto refusal = faces::classify_refusal("The ROSTER.DAT roster cannot be read (invalid section lengths)");
    CHECK(refusal.code == "rosterNotOriginal");
    CHECK(refusal.values.size() == 1 && refusal.values[0].first == "file" && refusal.values[0].second == "ROSTER.DAT");
    refusal = faces::classify_refusal("PLAYERS.BIN Is Invalid");
    CHECK(refusal.code == "rosterNotOriginal" && refusal.values[0].second == "PLAYERS.BIN");
    refusal = faces::classify_refusal("Not enough free space for the face import.");
    CHECK(refusal.code == "serverRefused" && refusal.reason == "Not enough free space for the face import.");
    CHECK(refusal.values.size() == 1 && refusal.values[0].first == "reason");
    refusal = faces::classify_refusal("ROSTER.DAT was copied.");
    CHECK(refusal.code == "serverRefused");
}

TEST(mod_loader_limit_errors_carry_their_values)
{
    const auto value = [](const game_mods::error_detail& detail, const std::string& key)
    {
        for (const auto& [name, text] : detail.values)
            if (name == key) return text;
        return std::string{};
    };
    faces_fixture fixture;
    fixture.write(fixture.relative(fixture.mods / "Big/pack.json"), std::string(6 * 1024 * 1024, 'x'));
    auto listed = game_mods::list(fixture.install, fixture.base, "show24", true);
    CHECK(listed.size() == 1 && listed[0].detail.code == "packJson");
    CHECK(value(listed[0].detail, "size") == "6.0" && value(listed[0].detail, "limit") == "4 MiB");
    std::error_code ignored;
    fs::remove_all(fixture.mods / "Big", ignored);

    std::string rows;
    for (int index = 0; index != 4097; ++index)
    {
        if (index) rows += ',';
        rows += std::format(R"({{"path":"PS4/f{}.bin","source":"f.bin"}})", index);
    }
    fixture.write(fixture.relative(fixture.mods / "Many/pack.json"), "{\"files\":[" + rows + "]}");
    fixture.write(fixture.relative(fixture.mods / "Many/f.bin"), "x");
    listed = game_mods::list(fixture.install, fixture.base, "show24", true);
    CHECK(listed.size() == 1 && listed[0].detail.code == "entryLimit");
    CHECK(value(listed[0].detail, "count") == "4097" && value(listed[0].detail, "limit") == "4,096");
}

TEST(enabled_packs_over_the_entry_limit_are_skipped_with_the_counts)
{
    faces_fixture fixture;
    std::string rows;
    for (int index = 0; index != 4096; ++index)
    {
        if (index) rows += ',';
        rows += std::format(R"({{"path":"PS4/f{}.bin","source":"f.bin"}})", index);
    }
    fixture.write(fixture.relative(fixture.mods / "Full/pack.json"), "{\"files\":[" + rows + "]}");
    fixture.write(fixture.relative(fixture.mods / "Full/f.bin"), "x");
    fixture.write(fixture.relative(fixture.mods / "One/pack.json"),
        R"({"files":[{"path":"PS4/one.bin","source":"f.bin"}]})");
    fixture.write(fixture.relative(fixture.mods / "One/f.bin"), "x");
    fixture.write(fixture.relative(fixture.mods / "load-order.txt"), "+Full\n+One\n");
    std::string error;
    const game_mods::builtin_policy policy{true, {}};
    const auto overlay = game_mods::build_overlay(fixture.install, fixture.base, error, &policy);
    CHECK(overlay && overlay->packs == std::vector<std::string>{"Full"});
    if (!overlay) return;
    const auto skip = std::ranges::find_if(overlay->skipped, [](const auto& pack) { return pack.name == "One"; });
    CHECK(skip != overlay->skipped.end() && skip->code == "overlayLimit");
    const auto value = [&](const std::string& key)
    {
        if (skip == overlay->skipped.end()) return std::string{};
        for (const auto& [name, text] : skip->detail.values)
            if (name == key) return text;
        return std::string{};
    };
    CHECK(value("count") == "1" && value("used") == "4096" && value("limit") == "4,096" && value("total") == "4097");
}

TEST(publishing_the_face_pack_keeps_a_player_pack_that_used_its_name)
{
    faces_fixture fixture;
    // A pack an older launcher imported under the name before it was reserved.
    fixture.write(fixture.relative(fixture.pack / "pack.json"), R"({"name":"Old faces"})");
    fixture.write(fixture.relative(fixture.mods / "load-order.txt"), "-_builtin-faces-121\n");
    std::string error;
    const auto staging = game_mods::make_builtin_staging(fixture.install, error);
    CHECK(staging && staging->filename().string().starts_with(".faces-"));
    fixture.generated(fixture.relative(*staging));
    CHECK(game_mods::publish_builtin(fixture.install, *staging, faces::generated, error));
    CHECK(faces::generated(fixture.pack));
    CHECK(versions::read_record(fixture.mods / "Faces pack" / "pack.json") == R"({"name":"Old faces"})");
    const auto order = pack_order::current(fixture.mods);
    CHECK(order.size() == 2 && pack_order::is_builtin(order[0].name) && order[0].enabled);
    CHECK(order.size() == 2 && order[1].name == "Faces pack" && !order[1].enabled);

    // A second import replaces the pack and keeps its load-order state.
    CHECK(game_mods::set_enabled(fixture.install, "_builtin-faces-121", false, error, fixture.base));
    const auto again = game_mods::make_builtin_staging(fixture.install, error);
    fixture.generated(fixture.relative(*again));
    CHECK(again && game_mods::publish_builtin(fixture.install, *again, faces::generated, error));
    CHECK(!pack_order::current(fixture.mods)[0].enabled);

    CHECK(game_mods::remove_builtin(fixture.install, error));
    CHECK(!fs::exists(fixture.pack));
    CHECK(pack_order::current(fixture.mods).size() == 1);
}

TEST(mod_import_never_takes_the_face_pack_name)
{
    faces_fixture fixture;
    fixture.write("source/_builtin-faces-121/pack.json", R"({"name":"Imposter"})");
    std::string error;
    const auto name = game_mods::import(fixture.install, fixture.root / "source/_builtin-faces-121", false, error, fixture.base);
    CHECK(name && !pack_order::is_builtin(*name) && name->starts_with("_builtin-faces-121 ("));
    CHECK(!fs::exists(fixture.pack));
}
