#include "std_include.hpp"
#include "test.hpp"
#include "held_file.hpp"
#include "show23/sfo.hpp"
#include "input_fixtures.hpp"
#include "show23/input_checks.hpp"
#include "show23/input_paths.hpp"
#include "show23/setup_run.hpp"
#include <utils/string.hpp>
#include <versions/records.hpp>

#include <Windows.h>
#include <atomic>
#include <fstream>
#include <thread>

namespace
{
    using show23::finding_state;
    using show23::source_kind;
    namespace fs = std::filesystem;
    constexpr std::uint64_t allowance = 2ull * 1024 * 1024 * 1024;
    // SHA-256 of the three synthetic bytes used as the executable.
    constexpr std::string_view abc_hash = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

    struct fixture
    {
        fs::path root;
        show23::input_check_options options;

        fixture()
        {
            static std::atomic_uint32_t sequence{};
            const auto directory = fs::current_path() / L"build";
            fs::create_directories(directory);
            root = directory / (L"check-inputs-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(++sequence));
            if (!fs::create_directory(root)) throw std::runtime_error("Could not create an isolated fixture folder");
            options.base = {3, abc_hash};
            options.update = {3, abc_hash};
            options.free_space = [](const fs::path&) { return 8 * allowance; };
        }

        ~fixture()
        {
            std::error_code error;
            fs::remove_all(root, error);
        }

        fs::path file(const fs::path& name, std::string_view data)
        {
            const auto path = root / name;
            fs::create_directories(path.parent_path());
            std::ofstream stream(path, std::ios::binary);
            if (!stream.write(data.data(), static_cast<std::streamsize>(data.size())) || !stream.flush())
                throw std::runtime_error("Could not write a fixture");
            return path;
        }

        fs::path folder(const fs::path& name = L"base", std::string metadata = input_fixtures::sfo(), std::string_view executable = "abc")
        {
            file(name / L"sce_sys" / L"param.sfo", metadata);
            file(name / L"eboot.bin", executable);
            return root / name;
        }

        show23::checked_inputs check(const fs::path& base, std::optional<fs::path> update = std::nullopt,
                                    source_kind type = source_kind::automatic)
        {
            return show23::check_inputs({type, base, std::move(update), root / L"destination"}, options);
        }
    };

    const show23::finding* find(const show23::checked_inputs& check, std::string_view id)
    {
        const auto row = std::find_if(check.findings.begin(), check.findings.end(), [id](const auto& entry) { return entry.id == id; });
        return row == check.findings.end() ? nullptr : &*row;
    }

    bool state(const show23::checked_inputs& check, std::string_view id, finding_state expected)
    {
        const auto row = find(check, id);
        return row && row->state == expected;
    }

    bool reason(const show23::checked_inputs& check, std::string_view id, std::string_view expected)
    {
        const auto row = find(check, id);
        if (!row) return false;
        const auto field = row->values.find("reason");
        return field != row->values.end() && std::get<std::string>(field->second) == expected;
    }
}

namespace
{
    std::optional<std::string> suggestion(const show23::checked_inputs& check)
    {
        const auto row = find(check, "base.metadata");
        if (!row) return std::nullopt;
        const auto field = row->values.find("suggest");
        if (field == row->values.end()) return std::nullopt;
        return std::get<std::string>(field->second);
    }

    // The suggestion names this folder (the checker shows the resolved path with backslashes).
    bool suggests(const show23::checked_inputs& check, const fs::path& folder)
    {
        const auto shown = suggestion(check);
        std::error_code error;
        return shown && shown->find('/') == std::string::npos &&
            fs::equivalent(utils::string::utf8_to_path(*shown), folder, error);
    }
}

TEST(check_inputs_accepts_a_package_and_defers_its_executable)
{
    fixture f;
    const auto pkg = f.file(L"base.pkg", input_fixtures::package());
    const auto report = f.check(pkg, std::nullopt, source_kind::package);
    CHECK(report.passed());
    CHECK(report.base_version == "1.00" && !report.has_update);
    CHECK(report.needed_bytes == allowance + 24);
    CHECK(report.available_bytes == 8 * allowance);
    CHECK(state(report, "base.complete", finding_state::passed));
    CHECK(state(report, "base.executable", finding_state::later));
    CHECK(state(report, "install.writable", finding_state::passed));
    CHECK(!fs::exists(f.root / L"destination"));
    CHECK(std::distance(fs::directory_iterator(f.root), fs::directory_iterator{}) == 1);
}

TEST(check_inputs_rejects_the_wrong_title_content_category_or_version)
{
    fixture f;
    const auto path = f.file(L"inputs.pkg", input_fixtures::package(input_fixtures::sfo(false, "CUSA00000")));
    CHECK(state(f.check(path), "base.title", finding_state::failed));
    f.file(L"inputs.pkg", input_fixtures::package(input_fixtures::sfo(true)));
    CHECK(state(f.check(path), "base.category", finding_state::failed));
    f.file(L"inputs.pkg", input_fixtures::package(input_fixtures::sfo(false, "CUSA35521", "01.19")));
    CHECK(state(f.check(path), "base.version", finding_state::failed));
    auto bytes = input_fixtures::package();
    bytes[0x40] = 'X';
    f.file(L"inputs.pkg", bytes);
    CHECK(state(f.check(path), "base.content", finding_state::failed));
    input_fixtures::put(bytes, 0x74, 0x26, 4, true);
    f.file(L"inputs.pkg", bytes);
    CHECK(state(f.check(path), "base.type", finding_state::failed));
}

TEST(check_inputs_requires_metadata_keys_and_reports_truncation)
{
    fixture f;
    auto bytes = input_fixtures::sfo();
    bytes[84] = 'X';
    const auto missing = f.file(L"missing.pkg", input_fixtures::package(bytes));
    CHECK(state(f.check(missing), "base.title", finding_state::failed));

    bytes = input_fixtures::package();
    bytes.pop_back();
    const auto incomplete = f.file(L"incomplete.pkg", bytes);
    CHECK(reason(f.check(incomplete), "base.complete", "truncated"));
}

TEST(check_inputs_streams_known_folder_executables_and_budgets_install_space)
{
    fixture f;
    const auto base = f.folder();
    f.file(L"base/data/extra.bin", "12345");
    const auto accepted = f.check(base, std::nullopt, source_kind::folder);
    CHECK(accepted.passed());
    CHECK(state(accepted, "base.executable", finding_state::passed));
    CHECK(accepted.needed_bytes == allowance);

    f.file(L"base/eboot.bin", "def");
    const auto rejected = f.check(base);
    CHECK(!rejected.passed());
    CHECK(reason(rejected, "base.executable", "digest"));
}

TEST(check_inputs_rejects_folders_without_the_required_files)
{
    fixture f;
    const auto base = f.folder();
    fs::remove(base / L"eboot.bin");
    CHECK(reason(f.check(base), "base.executable", "missing"));
    fs::remove(base / L"sce_sys" / L"param.sfo");
    CHECK(reason(f.check(base), "base.metadata", "folderMissing"));
    CHECK(state(f.check(base, std::nullopt, source_kind::package), "base.kind", finding_state::failed));
    CHECK(state(f.check(f.root / L"not-there"), "base.kind", finding_state::failed));
}

TEST(check_inputs_accepts_both_update_input_types_and_explains_offline_support)
{
    fixture f;
    const auto base = f.file(L"base.pkg", input_fixtures::package());
    const auto pkg = f.file(L"update.pkg", input_fixtures::package(input_fixtures::sfo(true)));
    const auto pkg_check = f.check(base, pkg);
    CHECK(pkg_check.passed() && pkg_check.has_update && pkg_check.update_version == "1.21");
    CHECK(pkg_check.needed_bytes == 2 * allowance + 48);
    CHECK(state(pkg_check, "update.matches", finding_state::passed));
    CHECK(state(pkg_check, "update.executable", finding_state::later));
    CHECK(state(pkg_check, "update.offline", finding_state::notice));

    const auto folder = f.folder(L"update", input_fixtures::sfo(true));
    const auto folder_check = f.check(base, folder);
    CHECK(folder_check.passed());
    CHECK(state(folder_check, "update.executable", finding_state::passed));
    CHECK(state(folder_check, "update.offline", finding_state::notice));
}

TEST(check_inputs_rejects_a_base_as_update_and_reports_update_identity_mismatch)
{
    fixture f;
    const auto base = f.folder();
    const auto wrong_role = f.folder(L"wrong-role");
    CHECK(state(f.check(base, wrong_role), "update.category", finding_state::failed));

    const auto wrong_title = f.folder(L"wrong-title", input_fixtures::sfo(true, "CUSA00000"));
    const auto wrong_content = f.folder(L"wrong-id", input_fixtures::sfo(true, "CUSA35521", "01.21", "SYNTHETIC-ID"));
    for (const auto& candidate : {wrong_title, wrong_content})
    {
        const auto result = f.check(base, candidate);
        CHECK(state(result, "update.matches", finding_state::failed));
        CHECK(find(result, "update.offline") == nullptr);
    }
}

TEST(check_inputs_refuses_destination_overlap_in_both_directions)
{
    fixture f;
    const auto base = f.folder();
    const auto inspect = [&](const fs::path& dest)
    {
        return show23::check_inputs({source_kind::folder, base, std::nullopt, dest}, f.options);
    };
    CHECK(state(inspect(base / L"child"), "install.overlap", finding_state::failed));
    CHECK(state(inspect(f.root), "install.overlap", finding_state::failed));
    CHECK(state(inspect(f.root / L"BASE" / L"sibling"), "install.overlap", finding_state::failed));
    CHECK(inspect(f.root / L"base-other").passed());
}

TEST(check_inputs_refuses_non_local_non_folders_and_unwritable_destinations)
{
    fixture f;
    const auto base = f.folder();
    const auto bad = f.file(L"file.txt", "x");
    CHECK(state(show23::check_inputs({source_kind::folder, base, std::nullopt, L"relative"}, f.options),
                "install.local", finding_state::failed));
    CHECK(state(show23::check_inputs({source_kind::folder, base, std::nullopt, bad}, f.options),
                "install.writable", finding_state::failed));
    f.options.writable = [](const fs::path&, bool creating) { CHECK(creating); return false; };
    CHECK(reason(f.check(base), "install.writable", "unwritable"));
}

TEST(check_inputs_checks_space_against_the_estimate_with_an_injected_answer)
{
    fixture f;
    const auto base = f.folder();
    f.options.free_space = [](const fs::path&) { return allowance - 1; };
    const auto too_little = f.check(base);
    CHECK(!too_little.passed() && too_little.needed_bytes > too_little.available_bytes);
    CHECK(state(too_little, "install.space", finding_state::failed));
    f.options.free_space = [](const fs::path&) -> std::optional<std::uint64_t> { return std::nullopt; };
    CHECK(reason(f.check(base), "install.space", "unreadable"));
}

TEST(check_inputs_probes_existing_destinations_without_leaving_a_file)
{
    fixture f;
    const auto base = f.folder();
    const auto destination = f.root / L"destination";
    fs::create_directory(destination);
    CHECK(f.check(base).passed());
    CHECK(fs::is_empty(destination));
}

TEST(check_inputs_explains_a_folder_without_metadata_and_suggests_the_game_folder)
{
    fixture f;
    // The player picked the folder that holds the game folder: the one game folder inside is suggested.
    const auto game = f.folder(L"Games/CUSA00000-app");
    f.file(L"Games/notes.txt", "x");
    f.file(L"Games/Other/readme.txt", "x");
    const auto parent = f.check(f.root / L"Games", std::nullopt, source_kind::folder);
    CHECK(state(parent, "base.metadata", finding_state::failed));
    CHECK(reason(parent, "base.metadata", "folderMissing"));
    CHECK(suggests(parent, game));

    // The player picked sce_sys itself: its parent is suggested.
    const auto inner = f.check(game / L"sce_sys", std::nullopt, source_kind::folder);
    CHECK(reason(inner, "base.metadata", "folderMissing"));
    CHECK(suggests(inner, game));

    // Two game folders: no guess.
    f.folder(L"Games/Second");
    const auto two = f.check(f.root / L"Games", std::nullopt, source_kind::folder);
    CHECK(reason(two, "base.metadata", "folderMissing"));
    CHECK(!suggestion(two));

    // Nothing usable nearby: the message without a suggestion.
    f.file(L"Empty/readme.txt", "x");
    const auto empty = f.check(f.root / L"Empty", std::nullopt, source_kind::folder);
    CHECK(reason(empty, "base.metadata", "folderMissing"));
    CHECK(!suggestion(empty));

    // A package without metadata keeps its own reason.
    const auto bare = f.file(L"bare.pkg", input_fixtures::package(""));
    CHECK(!reason(f.check(bare, std::nullopt, source_kind::package), "base.metadata", "folderMissing"));
}

TEST(offline_demos_check_the_title_content_and_base_build_and_refuse_other_inputs)
{
    for (const auto* game : {&games::show21, &games::show22})
    {
        fixture f;
        f.options.game = game;
        const auto check = [&](const char* title, const char* version, const char* content)
        {
            return f.check(f.folder(L"base", input_fixtures::sfo(false, title, version, content)), {}, source_kind::folder);
        };
        CHECK(check(game->title_id, "01.00", game->content_id).passed());
        CHECK(state(check("CUSA00000", "01.00", game->content_id), "base.title", finding_state::failed));
        CHECK(state(check(game->title_id, "01.01", game->content_id), "base.version", finding_state::failed));
        CHECK(state(check(game->title_id, "01.00", "SYNTHETIC-ID"), "base.content", finding_state::failed));
        for (const auto& request : {show23::setup_request{source_kind::package},
                                    show23::setup_request{source_kind::folder, {}, L"update"}})
        {
            const auto report = game->setup(request, {}, {});
            CHECK(report.stages.front().state == show23::stage_state::failed);
            CHECK(report.stages.front().findings.front().id == "check.selection");
        }
    }
}

TEST(offline_demos_require_seven_digests_the_metadata_fields_and_both_data_floors)
{
    for (const auto* game : {&games::show21, &games::show22})
    {
        fixture f;
        using texts = std::vector<std::pair<std::string, std::string>>;
        using numbers = std::vector<std::pair<std::string, std::uint32_t>>;
        const auto& metadata = game->base.folder.required.metadata;
        CHECK(metadata.attribute == 0x20800002);
        const texts text{{"TITLE_ID", game->title_id}, {"CONTENT_ID", game->content_id}, {"CATEGORY", "gd"},
                         {"APP_VER", "01.00"}, {"TITLE", std::string(metadata.title)}};
        const numbers number{{"ATTRIBUTE", metadata.attribute}};
        const auto good = input_fixtures::parameters(text, number);
        const auto base = f.folder(L"base", good);
        f.file(L"base/PS4/ffmpeg.prx", "abc");
        for (const auto* name : game->module_names) f.file(fs::path(L"base/sce_module") / name, "abc");
        auto reference = game->base.folder;
        reference.modules.fill(f.options.base);
        reference.required = {metadata, f.options.base, 7, 21};
        std::vector<show23::finding> findings;
        const auto valid = [&]
        {
            findings.clear();
            show23::verify_folder(base, false, f.options.base, reference, findings, *game);
            return show23::findings_pass(findings);
        };
        CHECK(valid());

        // Only the fields the runtime reads count: package details may be there, different or gone.
        const auto with = [&](texts more, numbers more_numbers)
        {
            more.insert(more.begin(), text.begin(), text.end());
            more_numbers.insert(more_numbers.begin(), number.begin(), number.end());
            f.file(L"base/sce_sys/param.sfo", input_fixtures::parameters(more, more_numbers));
            return valid();
        };
        CHECK(with({{"PUBTOOLINFO", "c_date=20210418"}, {"VERSION", "01.00"}}, {{"PUBTOOLVER", 0x3870000}, {"SYSTEM_VER", 1}}));
        const auto refused = [&](const char* field)
        {
            return !valid() && std::ranges::count_if(findings, [&](const auto& row)
            {
                return row.state == show23::finding_state::failed;
            }) == 1 && std::ranges::any_of(findings, [&](const auto& row)
            {
                return row.id == "verify.metadataField" && std::get<std::string>(row.values.at("name")) == field;
            });
        };
        for (std::size_t i = 0; i < text.size(); ++i)
        {
            auto changed = text;
            changed[i].second += "X";
            f.file(L"base/sce_sys/param.sfo", input_fixtures::parameters(changed, number));
            CHECK(refused(text[i].first.c_str()));
            changed[i] = {text[i].first, text[i].second + std::string("\0X", 2)};
            f.file(L"base/sce_sys/param.sfo", input_fixtures::parameters(changed, number));
            CHECK(refused(text[i].first.c_str()));
            changed = text;
            changed.push_back(text[i]);
            f.file(L"base/sce_sys/param.sfo", input_fixtures::parameters(changed, number));
            CHECK(refused(text[i].first.c_str()));
            changed = text;
            changed.erase(changed.begin() + static_cast<std::ptrdiff_t>(i));
            f.file(L"base/sce_sys/param.sfo", input_fixtures::parameters(changed, number));
            CHECK(refused(text[i].first.c_str()));
        }
        for (const numbers& changed : {numbers{}, numbers{{"ATTRIBUTE", metadata.attribute ^ 0x2000}}})
        {
            f.file(L"base/sce_sys/param.sfo", input_fixtures::parameters(text, changed));
            CHECK(refused("ATTRIBUTE"));
        }
        for (const auto* name : {"USER_DEFINED_PARAM_1", "USER_DEFINED_PARAM_2", "USER_DEFINED_PARAM_3", "USER_DEFINED_PARAM_4"})
        {
            CHECK(!with({}, {{name, 0}}));
            CHECK(refused(name));
        }
        CHECK(!with({{"INSTALL_DIR_SAVEDATA", "CUSA00000"}}, {}));
        CHECK(refused("INSTALL_DIR_SAVEDATA"));
        for (const auto& broken : {std::string("abc"), good.substr(0, good.size() - 1), std::string(show23::sfo_limit + 1, 'a')})
        {
            f.file(L"base/sce_sys/param.sfo", broken);
            CHECK(!valid());
            CHECK(std::ranges::any_of(findings, [](const auto& row) { return row.id == "verify.metadataUnreadable"; }));
        }
        f.file(L"base/sce_sys/param.sfo", good);
        CHECK(valid());
        f.file(L"base/sce_sys/extra.bin", "ignored");
        ++reference.required.files;
        CHECK(!valid());
        --reference.required.files;
        ++reference.required.bytes;
        CHECK(!valid());
        --reference.required.bytes;
        std::vector<std::filesystem::path> code{L"base/PS4/ffmpeg.prx", L"base/eboot.bin"};
        for (const auto* name : game->module_names) code.push_back(std::filesystem::path(L"base/sce_module") / name);
        for (const auto& file : code)
        {
            f.file(file, "abd");
            CHECK(!valid());
            f.file(file, "abc");
        }
        CHECK(valid());
    }
}

TEST(small_records_are_replaced_once_another_program_lets_go)
{
    using namespace std::chrono_literals;
    using clock = std::chrono::steady_clock;
    namespace paths = show23::input_paths;
    fixture f;
    f.file(L"records/selection.json", "old");
    f.file(L"records/pointer.txt", "old");
    const auto folder = f.root / "records", selection = folder / "selection.json", pointer = folder / "pointer.txt";
    const auto text = [](const fs::path& file)
    {
        std::ifstream input(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(input), {});
    };
    const auto only_two = [&] { return std::distance(fs::directory_iterator(folder), fs::directory_iterator{}) == 2; };
    const auto held = [&](const fs::path& file, const auto how_long, const auto& write)
    {
        tests::held_file other([&] { return file; });
        other.sharing = FILE_SHARE_READ;
        other();
        CHECK(other.file != INVALID_HANDLE_VALUE);
        std::jthread release([&] { std::this_thread::sleep_for(how_long); other.release(); });
        return write();
    };
    const auto by_name = [&](const char* value) { return paths::atomically_write(paths::inspect(folder), "selection.json", value); };
    const auto record = [&](const char* value) { return versions::write_record(pointer, value); };

    // Held for a moment: the new text is there.
    CHECK(held(selection, 700ms, [&] { return by_name("new"); }) && text(selection) == "new");
    CHECK(held(pointer, 700ms, [&] { return record("new"); }) && text(pointer) == "new");
    // Held for longer: the old text stays whole and nothing is left beside it.
    auto start = clock::now();
    CHECK(!held(selection, 3500ms, [&] { return by_name("newer"); }) && text(selection) == "new");
    CHECK(!held(pointer, 3500ms, [&] { return record("newer"); }) && text(pointer) == "new");
    CHECK(clock::now() - start < 12s && only_two());
    // Any other reason ends it at once: a place with a second name is never replaced.
    CHECK(CreateHardLinkW((f.root / "second").c_str(), selection.c_str(), nullptr));
    start = clock::now();
    CHECK(!by_name("newer") && clock::now() - start < 1s && text(selection) == "new" && only_two());
}

TEST(finished_files_and_folders_are_renamed_once_another_program_lets_go)
{
    using namespace std::chrono_literals;
    using clock = std::chrono::steady_clock;
    using show23::input_paths::move_finished;
    fixture f;
    f.file(L"stage/part.bin", "finished");
    f.file(L"part.zip", "ZIP");
    const auto stage = f.root / "stage", target = f.root / "0.1.0", zip = f.root / "part.zip", kept = f.root / "kept.zip";
    const auto inside = [&] { return stage / "part.bin"; };
    const auto whole = [&] { return zip; };

    // Held longer than the limit, or canceled meanwhile: nothing is lost and nothing is published.
    {
        tests::held_file folder(inside), file(whole);
        file.sharing = FILE_SHARE_READ;
        folder();
        file();
        CHECK(!move_finished(stage, target, {}, 200ms) && GetLastError() == ERROR_ACCESS_DENIED);
        CHECK(!move_finished(zip, kept, {}, 200ms) && GetLastError() == ERROR_SHARING_VIOLATION);
        const auto start = clock::now();
        CHECK(!move_finished(stage, target, [] { return true; }, 10s));
        CHECK(clock::now() - start < 1s);
        CHECK(fs::exists(stage / "part.bin") && fs::exists(zip) && !fs::exists(target) && !fs::exists(kept));
    }
    // Canceled while it waits, and let go before the next try: still nothing is published.
    {
        tests::held_file folder(inside);
        folder();
        std::atomic_bool canceled{};
        std::jthread other([&] { std::this_thread::sleep_for(15ms); canceled = true; folder.release(); });
        CHECK(!move_finished(stage, target, [&] { return canceled.load(); }, 10s));
        CHECK(fs::exists(stage / "part.bin") && !fs::exists(target));
    }
    // Held for a moment.
    {
        tests::held_file folder(inside), file(whole);
        file.sharing = FILE_SHARE_READ;
        folder();
        file();
        CHECK(move_finished(stage, target, std::ref(folder)) && folder.released);
        CHECK(move_finished(zip, kept, std::ref(file)) && file.released);
        CHECK(fs::exists(target / "part.bin") && fs::exists(kept) && !fs::exists(stage) && !fs::exists(zip));
    }
    // Any other error ends it at once, and what is already there stays.
    f.file(L"part.zip", "newer");
    f.file(L"stage/part.bin", "newer");
    const auto start = clock::now();
    CHECK(!move_finished(zip, kept, {}, 10s) && !move_finished(stage, target, {}, 10s));
    CHECK(!move_finished(f.root / "missing", f.root / "other", {}, 10s));
    CHECK(clock::now() - start < 1s);
    CHECK(fs::file_size(kept) == 3 && fs::file_size(target / "part.bin") == 8);
}
