#include "std_include.hpp"
#include "test.hpp"
#include "support/log_bundle.hpp"
#include "support/redact.hpp"

#include <miniz.h>
#include <versions/records.hpp>

#include <Windows.h>

#include <filesystem>
#include <chrono>
#include <fstream>
#include <stdexcept>
#include <string_view>

// Support > Save logs for support (support/log_bundle.hpp). Synthetic logs in temp folders only: the
// profile roots are put together here, as support_redact_tests does, so the content guard's personal-path
// rule does not take these fixtures for someone's real folder.
namespace
{
    namespace fs = std::filesystem;

    const std::string users = std::string("C:") + "\\" + "Users\\";
    const std::string guest = users + "FixtureUser";

    struct bundle_fixture
    {
        fs::path root = fs::temp_directory_path() / ("show-pc-logs-" + versions::request_id());

        bundle_fixture()
        {
            if (!fs::create_directory(root)) throw std::runtime_error("Could not create log bundle fixture.");
        }

        ~bundle_fixture()
        {
            std::error_code error;
            fs::remove_all(root, error);
        }

        fs::path logs() const
        {
            const auto folder = root / "logs";
            fs::create_directories(folder);
            return folder;
        }

        fs::path output() const { return root / "output"; }

        fs::path run_logs() const
        {
            const auto folder = root / "run" / "logs";
            fs::create_directories(folder);
            return folder;
        }


        static void write(const fs::path& path, std::string_view bytes)
        {
            fs::create_directories(path.parent_path());
            std::ofstream file(path, std::ios::binary | std::ios::trunc);
            file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        }
    };

    support::bundle_facts fixture_facts()
    {
        support::bundle_facts facts;
        facts.launcher_version = "9.9.9-test";
        facts.launcher_channel = "beta";
        facts.windows = "Windows 11 (build 99999)";
        facts.gpu = "Fixture Card, 16384 MB, driver 1.2.3";
        facts.game = "fixture";
        facts.game_name = "Fixture Game";
        facts.runtime = "0.5.0";
        facts.runtime_channel = "stable";
        facts.report = "Launcher report line\n";
        return facts;
    }

    support::bundle_options options_for(const bundle_fixture& fixture, const std::vector<std::string>& prefixes = {
                                            "engine", "server-console", "server-certs", "prepare",
                                            "card-import", "ratings-import", "face-import", "unpack"})
    {
        support::bundle_options options;
        options.logs_folder = fixture.logs();
        options.output_folder = fixture.output();
        options.facts = fixture_facts();
        options.prefixes = prefixes;
        options.redactions = support::make_redactions(guest, "FixtureUser", "FIXTURE-PC", "");
        options.unix_seconds = 1799999999; // 2027-01-15T07:59:59Z
        return options;
    }

    std::string noise(const std::size_t size, std::uint32_t seed)
    {
        std::string bytes(size, '\0');
        std::uint32_t value = seed ? seed : 1;
        for (auto& byte : bytes)
        {
            value ^= value << 13;
            value ^= value >> 17;
            value ^= value << 5;
            byte = static_cast<char>(value & 0xff);
        }
        return bytes;
    }

    // Sets a folder's last-write time a number of hours in the past, so the newest run folders are known.
    void set_folder_time(const fs::path& path, const int hours)
    {
        fs::last_write_time(path, fs::file_time_type::clock::now() - std::chrono::hours(hours));
    }

    std::vector<std::string> zip_names(const fs::path& path)
    {
        std::vector<std::string> names;
        mz_zip_archive zip{};
        if (!mz_zip_reader_init_file(&zip, path.string().c_str(), 0)) return names;
        for (mz_uint index = 0; index < mz_zip_reader_get_num_files(&zip); ++index)
        {
            const auto length = mz_zip_reader_get_filename(&zip, index, nullptr, 0);
            std::string name(length, '\0');
            if (mz_zip_reader_get_filename(&zip, index, name.data(), length) == length)
            {
                name.resize(length ? length - 1 : 0);
                names.push_back(std::move(name));
            }
        }
        mz_zip_reader_end(&zip);
        return names;
    }

    std::string zip_entry(const fs::path& path, const std::string& name)
    {
        mz_zip_archive zip{};
        if (!mz_zip_reader_init_file(&zip, path.string().c_str(), 0)) return {};
        const int index = mz_zip_reader_locate_file(&zip, name.c_str(), nullptr, 0);
        std::string bytes;
        if (index >= 0)
        {
            std::size_t size = 0;
            if (void* raw = mz_zip_reader_extract_to_heap(&zip, static_cast<mz_uint>(index), &size, 0))
            {
                bytes.assign(static_cast<const char*>(raw), size);
                mz_free(raw);
            }
        }
        mz_zip_reader_end(&zip);
        return bytes;
    }

    bool has(const std::string& text, const std::string& part)
    {
        return text.find(part) != std::string::npos;
    }

    bool has_name(const std::vector<std::string>& names, const std::string& name)
    {
        return std::find(names.begin(), names.end(), name) != names.end();
    }

    std::string lower_copy(std::string text)
    {
        for (auto& c : text)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        return text;
    }
}

TEST(log_bundle_groups_runs_and_keeps_the_three_newest)
{
    bundle_fixture fixture;
    const auto logs = fixture.logs();
    // Four Play runs with two files each, and one import log whose run time is the file's own (now).
    for (const auto* suffix : {"20250101-010101-10-1", "20250102-020202-11-1",
                               "20250103-030303-12-1", "20250104-040404-13-1"})
    {
        bundle_fixture::write(fs::path(fixture.logs()) / ("engine-" + std::string(suffix) + ".log"), "engine " + std::string(suffix) + "\n");
        bundle_fixture::write(fs::path(fixture.logs()) / ("server-console-" + std::string(suffix) + ".log"), "server\n");
    }
    bundle_fixture::write(logs / "card-import-12345-6789012-1.log", "import\n");

    const auto options = options_for(fixture);
    const auto result = support::create_bundle(options);
    CHECK(result.success);
    CHECK(result.files.size() == 5);
    CHECK(has_name(result.files, "card-import-12345-6789012-1.log"));
    CHECK(has_name(result.files, "engine-20250104-040404-13-1.log"));
    CHECK(has_name(result.files, "server-console-20250104-040404-13-1.log"));
    CHECK(has_name(result.files, "engine-20250103-030303-12-1.log"));
    CHECK(has_name(result.files, "server-console-20250103-030303-12-1.log"));
    CHECK(!has_name(result.files, "engine-20250102-020202-11-1.log"));
    CHECK(!has_name(result.files, "engine-20250101-010101-10-1.log"));
    CHECK(zip_names(result.path) == std::vector<std::string>({"README.txt",
        "logs/card-import-12345-6789012-1.log", "logs/engine-20250104-040404-13-1.log",
        "logs/server-console-20250104-040404-13-1.log", "logs/engine-20250103-030303-12-1.log",
        "logs/server-console-20250103-030303-12-1.log"}));
}

TEST(log_bundle_reads_only_plain_log_files_of_the_logs_folder)
{
    bundle_fixture fixture;
    const auto logs = fixture.logs();
    bundle_fixture::write(logs / "engine-20261210-180531-100-1.log", "valid\n");
    // A subfolder, even one whose name looks like a log, is never entered.
    bundle_fixture::write(logs / "nested/engine-20261210-180532-101-1.log", "nested\n");
    fs::create_directory(logs / "folder-20261210-180533-102-1.log");
    // Other extensions and unknown prefixes are not this game's logs.
    bundle_fixture::write(logs / "event.json", "{}");
    bundle_fixture::write(logs / "savegame.dat", "save");
    bundle_fixture::write(logs / "unknown-20261210-180536-103-1.log", "unknown\n");
    // A link with a log name is a reparse point and is skipped.
    const auto link = logs / "engine-20261210-180537-104-1.log";
    const auto target = fixture.root / "harmless.txt";
    bundle_fixture::write(target, "target\n");
    // CreateSymbolicLinkW is not in every SDK's headers the test project uses; the runtime has it.
    using create_symbolic_link = unsigned char(*)(const wchar_t*, const wchar_t*, unsigned long);
    const auto create_link = reinterpret_cast<create_symbolic_link>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "CreateSymbolicLinkW"));
    // 2 = SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE. Without Developer Mode this may fail, and
    // then the link assertion is skipped on this machine (the folder checks above still run).
    const bool linked = create_link && create_link(link.c_str(), target.c_str(), 2) != 0;

    const auto result = support::create_bundle(options_for(fixture));
    CHECK(result.success);
    CHECK(result.files == std::vector<std::string>({"engine-20261210-180531-100-1.log"}));
    CHECK(!has_name(result.files, "event.json"));
    CHECK(!has_name(result.files, "savegame.dat"));
    CHECK(!has_name(result.files, "unknown-20261210-180536-103-1.log"));
    CHECK(!has_name(result.files, "folder-20261210-180533-102-1.log"));
    // Some test machines cannot create a symlink without elevation; the rest of the check still stands.
    CHECK(!linked || !has_name(result.files, "engine-20261210-180537-104-1.log"));
}

TEST(log_bundle_redacts_user_name_profile_and_computer_name)
{
    bundle_fixture fixture;
    const auto name = std::string("engine-20261210-180531-200-1.log");
    bundle_fixture::write(fixture.logs() / name,
        "open " + guest + "\\Games\\Sample\n"
        "player FixtureUser on FIXTURE-PC\n"
        "share \\\\FIXTURE-PC\\logs\n");
    auto options = options_for(fixture);
    options.facts.report = "Profile " + guest + " on FIXTURE-PC by FixtureUser\n";

    const auto result = support::create_bundle(options);
    CHECK(result.success);
    const auto entry = zip_entry(result.path, "logs/" + name);
    CHECK(!entry.empty());
    CHECK(!has(lower_copy(entry), lower_copy("FixtureUser")));
    CHECK(!has(lower_copy(entry), lower_copy("FIXTURE-PC")));
    CHECK(has(entry, "%USERPROFILE%\\Games\\Sample"));
    CHECK(has(entry, "player %USERNAME% on %COMPUTERNAME%"));
    CHECK(has(entry, "\\\\%COMPUTERNAME%\\logs"));

    const auto readme = zip_entry(result.path, "README.txt");
    CHECK(!has(lower_copy(readme), lower_copy("FixtureUser")));
    CHECK(!has(lower_copy(readme), lower_copy("FIXTURE-PC")));
    CHECK(has(readme, "%USERPROFILE%"));
    CHECK(has(readme, "%COMPUTERNAME%"));
    CHECK(has(readme, "%USERNAME%"));
}

TEST(log_bundle_caps_the_zip_and_marks_trimmed_tails)
{
    bundle_fixture fixture;
    constexpr std::size_t chunk = 1536 * 1024;
    std::uint32_t seed = 7;
    for (const auto* suffix : {"20260201-010101-300-1", "20260202-020202-301-1", "20260203-030303-302-1"})
    {
        for (const auto* prefix : {"engine", "server-console", "server-certs", "prepare"})
        {
            bundle_fixture::write(fixture.logs() / (std::string(prefix) + "-" + suffix + ".log"), noise(chunk, seed++));
        }
    }
    const auto result = support::create_bundle(options_for(fixture));
    CHECK(result.success);
    CHECK(fs::file_size(result.path) <= 9000000);
    CHECK(!result.trimmed.empty());
    const auto readme = zip_entry(result.path, "README.txt");
    CHECK(has(readme, "earlier lines trimmed"));
    const auto marker = std::string("[... earlier lines trimmed by the launcher ...]\n");
    CHECK(zip_entry(result.path, "logs/" + result.trimmed.front()).starts_with(marker));
    for (const auto& name : result.trimmed)
        CHECK(zip_entry(result.path, "logs/" + name).starts_with(marker));
}

TEST(log_bundle_never_overwrites_a_saved_zip)
{
    bundle_fixture fixture;
    bundle_fixture::write(fixture.logs() / "engine-20261210-180531-400-1.log", "one\n");
    const auto options = options_for(fixture);
    const auto first = support::create_bundle(options);
    const auto second = support::create_bundle(options);
    CHECK(first.success);
    CHECK(second.success);
    CHECK(first.path != second.path);
    CHECK(fs::exists(first.path));
    CHECK(fs::exists(second.path));
    CHECK(first.path.filename() == "show-pc-logs-fixture-20270115-075959.zip");
    CHECK(second.path.filename() == "show-pc-logs-fixture-20270115-075959-2.zip");
}

TEST(log_bundle_readme_has_the_support_facts)
{
    bundle_fixture fixture;
    const auto name = std::string("engine-20261210-180531-500-1.log");
    const std::string content = "hello\n";
    bundle_fixture::write(fixture.logs() / name, content);
    const auto result = support::create_bundle(options_for(fixture));
    CHECK(result.success);
    const auto names = zip_names(result.path);
    CHECK(!names.empty() && names.front() == "README.txt");
    const auto readme = zip_entry(result.path, "README.txt");
    CHECK(has(readme, "Launcher: 9.9.9-test (beta)"));
    CHECK(has(readme, "Game: Fixture Game (fixture)"));
    CHECK(has(readme, "Game runtime: 0.5.0 (stable)"));
    CHECK(has(readme, "Windows: Windows 11 (build 99999)"));
    CHECK(has(readme, "Graphics card: Fixture Card, 16384 MB, driver 1.2.3"));
    CHECK(has(readme, "Saved (UTC): 2027-01-15T07:59:59Z"));
    CHECK(has(readme, "Launcher report line"));
    CHECK(has(readme, "  logs/" + name + " - " + std::to_string(content.size()) + " bytes"));
    CHECK(result.folder == "custom");
}

TEST(log_bundle_reports_when_there_are_no_logs)
{
    bundle_fixture fixture;
    const auto result = support::create_bundle(options_for(fixture));
    CHECK(!result.success);
    CHECK(result.code == "no-logs");
    CHECK(result.path.empty());
}

TEST(log_bundle_includes_the_two_newest_show26_run_folders)
{
    bundle_fixture fixture;
    bundle_fixture::write(fixture.logs() / "engine-20261210-180531-600-1.log", "engine\n");
    const auto runs = fixture.run_logs();
    // Two run folders share a time: the newer name wins the tie, and the older folder is left out.
    bundle_fixture::write(runs / "20261210-120000-online-aaaaaaaa/a-game.log", "oldest\n");
    set_folder_time(runs / "20261210-120000-online-aaaaaaaa", 30);
    bundle_fixture::write(runs / "20261211-120000-online-bbbbbbbb/a-game.log", "second\n");
    set_folder_time(runs / "20261211-120000-online-bbbbbbbb", 20);
    bundle_fixture::write(runs / "20261212-120000-online-cccccccc/a-game.log", "newest\n");
    set_folder_time(runs / "20261212-120000-online-cccccccc", 10);
    // A plain file in the run root is not a run folder.
    bundle_fixture::write(runs / "stray.log", "stray\n");

    auto options = options_for(fixture);
    options.run_logs_root = runs;
    const auto result = support::create_bundle(options);
    CHECK(result.success);
    CHECK(has_name(result.files, "run/20261212-120000-online-cccccccc/a-game.log"));
    CHECK(has_name(result.files, "run/20261211-120000-online-bbbbbbbb/a-game.log"));
    CHECK(!has_name(result.files, "run/20261210-120000-online-aaaaaaaa/a-game.log"));
    CHECK(!has_name(result.files, "run/stray.log"));
    CHECK(has_name(zip_names(result.path), "logs/run/20261212-120000-online-cccccccc/a-game.log"));
    const auto readme = zip_entry(result.path, "README.txt");
    CHECK(has(readme, "Game run logs: 20261212-120000-online-cccccccc, 20261211-120000-online-bbbbbbbb"));
}

TEST(log_bundle_skips_a_linked_show26_run_folder)
{
    bundle_fixture fixture;
    bundle_fixture::write(fixture.logs() / "engine-20261210-180531-610-1.log", "engine\n");
    const auto runs = fixture.run_logs();
    bundle_fixture::write(fixture.root / "elsewhere" / "a-game.log", "linked\n");
    // CreateSymbolicLinkW is not in every SDK's headers the test project uses; the runtime has it.
    using create_symbolic_link = unsigned char(*)(const wchar_t*, const wchar_t*, unsigned long);
    const auto create_link = reinterpret_cast<create_symbolic_link>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "CreateSymbolicLinkW"));
    // 1 | 2: a directory link that needs no elevation when Developer Mode is on.
    const bool linked = create_link && create_link((runs / "20261212-000000-online-link0000").c_str(),
        (fixture.root / "elsewhere").c_str(), 1 | 2) != 0;

    auto options = options_for(fixture);
    options.run_logs_root = runs;
    const auto result = support::create_bundle(options);
    CHECK(result.success);
    CHECK(!linked || !has_name(result.files, "run/20261212-000000-online-link0000/a-game.log"));
    CHECK(has(zip_entry(result.path, "README.txt"), "Game run logs: none found"));
}

TEST(log_bundle_tail_trims_show26_run_logs_before_launcher_logs)
{
    bundle_fixture fixture;
    constexpr std::size_t chunk = 3 * 1024 * 1024;
    const auto engine_name = std::string("engine-20261210-180531-620-1.log");
    const auto engine = noise(chunk, 11);
    bundle_fixture::write(fixture.logs() / engine_name, engine);
    bundle_fixture::write(fixture.logs() / "prepare-20261210-180531-620-1.log", noise(chunk, 12));
    // 20 MB, so only its last part can be kept; the run log makes way before either launcher log.
    const auto runs = fixture.run_logs();
    const auto id = std::string("20261212-170237-online-h3sdxvw4");
    bundle_fixture::write(runs / id / "a-game.log", noise(20 * 1024 * 1024, 13));

    auto options = options_for(fixture);
    options.run_logs_root = runs;
    const auto result = support::create_bundle(options);
    CHECK(result.success);
    CHECK(fs::file_size(result.path) <= 9000000);
    CHECK(has_name(result.trimmed, "run/" + id + "/a-game.log"));
    CHECK(!has_name(result.trimmed, engine_name));
    CHECK(!has_name(result.trimmed, "prepare-20261210-180531-620-1.log"));
    CHECK(zip_entry(result.path, "logs/" + engine_name) == engine);
    const auto game = zip_entry(result.path, "logs/run/" + id + "/a-game.log");
    CHECK(game.starts_with(std::string("[... earlier lines trimmed by the launcher ...]\n")));
    CHECK(has(zip_entry(result.path, "README.txt"), "logs/run/" + id + "/a-game.log"));
}

TEST(log_bundle_redacts_show26_run_logs)
{
    bundle_fixture fixture;
    bundle_fixture::write(fixture.logs() / "engine-20261210-180531-630-1.log", "engine\n");
    const auto runs = fixture.run_logs();
    const auto id = std::string("20261212-170237-online-h3sdxvw4");
    bundle_fixture::write(runs / id / "a-game.log",
        "open " + guest + "\\Games\\app0\nplayer FixtureUser on FIXTURE-PC\n");
    auto options = options_for(fixture);
    options.run_logs_root = runs;

    const auto result = support::create_bundle(options);
    CHECK(result.success);
    const auto entry = zip_entry(result.path, "logs/run/" + id + "/a-game.log");
    CHECK(!entry.empty());
    CHECK(!has(lower_copy(entry), lower_copy("FixtureUser")));
    CHECK(!has(lower_copy(entry), lower_copy("FIXTURE-PC")));
    CHECK(has(entry, "%USERPROFILE%\\Games\\app0"));
    CHECK(has(entry, "player %USERNAME% on %COMPUTERNAME%"));
}

TEST(log_bundle_says_when_no_show26_run_logs_were_found)
{
    bundle_fixture fixture;
    bundle_fixture::write(fixture.logs() / "engine-20261210-180531-640-1.log", "engine\n");
    auto options = options_for(fixture);
    // A missing run/logs folder is not an error.
    options.run_logs_root = fixture.root / "missing" / "run" / "logs";
    const auto result = support::create_bundle(options);
    CHECK(result.success);
    CHECK(result.files == std::vector<std::string>({"engine-20261210-180531-640-1.log"}));
    CHECK(has(zip_entry(result.path, "README.txt"), "Game run logs: none found"));
}
