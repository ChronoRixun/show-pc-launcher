#include "std_include.hpp"
#include "test.hpp"
#include "support/log_bundle.hpp"
#include "support/redact.hpp"
#include "support/settings_files.hpp"
#include "games/show26.hpp"
#include "games/show26_run_lock.hpp"

#include <miniz.h>
#include <versions/records.hpp>

#include <Windows.h>

#include <filesystem>
#include <chrono>
#include <ctime>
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
    CHECK(has(entry, "open %USERPROFILE%\\[folder]\n"));
    CHECK(has(entry, "player %USERNAME% on %COMPUTERNAME%"));
    CHECK(has(entry, "share \\\\[folder]\n"));

    const auto readme = zip_entry(result.path, "README.txt");
    CHECK(!has(lower_copy(readme), lower_copy("FixtureUser")));
    CHECK(!has(lower_copy(readme), lower_copy("FIXTURE-PC")));
    CHECK(has(readme, "%USERPROFILE%"));
    CHECK(has(readme, "%COMPUTERNAME%"));
    CHECK(has(readme, "%USERNAME%"));
}

TEST(log_bundle_shares_player_and_account_labels_across_every_entry)
{
    bundle_fixture fixture;
    const std::string engine = "engine-20261210-180531-200-1.log";
    const std::string server = "server-console-20261210-180531-200-1.log";
    bundle_fixture::write(fixture.logs() / engine,
        "npid='PlayerOne' accountId=42\r\npeer='PlayerTwo' accountId=77\r\n");
    bundle_fixture::write(fixture.logs() / server,
        "DD Friend: PlayerTwo#4821 is in a game; the challenge is answered unavailable\n"
        "LOCAL SERVER READY 127.0.0.24:10000/10080 TLSv1.3; PlayerOne account 42\n"
        "[web] GET /v1/users/basicPresences?accountIds=77 -> 200 {\"id\":77}\n");
    auto options = options_for(fixture);
    options.run_logs_root = fixture.run_logs();
    const std::string run = "20261212-170237-online-h3sdxvw4";
    bundle_fixture::write(options.run_logs_root / run / "game.log", "handle='PlayerTwo' AcctId=77");
    options.settings.push_back({"settings/bbport.ini", {}, "BB_USER_NAME=PlayerTwo\naccountId=77"});
    options.facts.report = "owner='PlayerTwo ^abcd^' account 77\n";

    const auto result = support::create_bundle(options);
    CHECK(result.success);
    CHECK(zip_entry(result.path, "logs/" + engine) ==
        "npid='Player A' accountId=account-1\r\npeer='Player B' accountId=account-2\r\n");
    CHECK(zip_entry(result.path, "logs/" + server) ==
        "DD Friend: Player B is in a game; the challenge is answered unavailable\n"
        "LOCAL SERVER READY 127.0.0.24:10000/10080 TLSv1.3; Player A account account-1\n"
        "[web] GET /v1/users/basicPresences?accountIds=account-2 -> 200 [body removed: 9 bytes]\n");
    CHECK(zip_entry(result.path, "logs/run/" + run + "/game.log") == "handle='Player B' AcctId=account-2");
    CHECK(zip_entry(result.path, "settings/bbport.ini") == "BB_USER_NAME=Player B\naccountId=account-2");
    const auto readme = zip_entry(result.path, "README.txt");
    CHECK(has(readme, "owner='Player B' account account-2\n"));
    CHECK(has(readme, "Player A, Player B") && has(readme, "account-1, account-2"));
    CHECK(has(readme, "except loopback") && has(readme, "Protocol bodies are removed"));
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
    CHECK(has(readme, " left out; original 1572864 bytes)"));
    for (const auto& name : result.trimmed)
        CHECK(has(zip_entry(result.path, "logs/" + name), " of this log left out here by the launcher ...]\n"));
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
    CHECK(has(readme, "Processor: unknown"));
    CHECK(has(readme, "Logical cores: unknown"));
    CHECK(has(readme, "Memory: unknown total, unknown free"));
    CHECK(has(readme, "Launcher drive: unknown"));
    CHECK(!has(readme, "Launcher folder: "));
    CHECK(has(readme, "Windows long paths: unknown"));
    CHECK(has(readme, "Mod packs: unknown"));
    CHECK(has(readme, "Progress file: unknown"));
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

TEST(log_bundle_reports_current_speed_switch_status_only_for_ps4)
{
    bundle_fixture fixture;
    auto options = options_for(fixture);
    options.facts.game = "show24intl";
    options.facts.speed_switch_install = fixture.root;
    const auto file = fixture.root / "data/profiles/default/engine/speed-switch.txt";
    const auto readme = [&]
    {
        const auto result = support::create_bundle(options);
        CHECK(result.success);
        return zip_entry(result.path, "README.txt");
    };
    CHECK(has(readme(), "Speed switch file: none\n"));
    bundle_fixture::write(file, "42\r\n");
    CHECK(has(readme(), "Speed switch file: in use\n"));
    bundle_fixture::write(file, "private");
    const auto ignored = readme();
    CHECK(has(ignored, "Speed switch file: ignored (invalid decimal)\n"));
    CHECK(!has(ignored, "private"));
    CHECK(!has(ignored, "speed-switch.txt"));
    options.facts.game = "show26";
    CHECK(!has(readme(), "Speed switch file:"));
}

TEST(log_bundle_reports_system_and_show26_settings_with_fake_values)
{
    bundle_fixture fixture;
    auto options = options_for(fixture);
    options.facts.game = "show26";
    constexpr std::uint64_t mib = 1024ULL * 1024ULL;
    auto& hardware = options.facts.system;
    hardware.processor = "Fixture CPU";
    hardware.logical_cores = 16;
    hardware.memory_total = 32768 * mib;
    hardware.memory_free = 10240 * mib;
    hardware.launcher_drive = {'D', 80000 * mib};
    hardware.game_drive = support::drive_space{'E', 41000 * mib};
    options.facts.folders = {{"launcher folder", L"D:\\Sam's launcher\\" + std::wstring(75, L'x')},
        {"install folder", L"E:\\OneDrive\\Fälle"}, {"game folder", L"E:\\Games\\Sample"}, {"update folder", {}}};
    hardware.long_paths = false;
    hardware.packs_enabled = 2;
    hardware.packs_installed = 4;
    hardware.progress.present = true;
    hardware.progress.copies.push_back({"dd-state-backup.json", 12, (11644473600ULL + 1799999999ULL) * 10'000'000ULL});

    auto result = support::create_bundle(options);
    CHECK(result.success);
    auto readme = zip_entry(result.path, "README.txt");
    CHECK(has(readme, "Show 26 render size: not set\n"));
    CHECK(has(readme, "Show 26 render size picked automatically: unknown"));
    CHECK(has(readme, "Lighter shadows: unknown (\"Half-size shadows\" in the game's own log)\n"));
    CHECK(has(readme, "Shorter pause before pitches: unknown\n"));

    options.facts.render_size = "1080p";
    options.facts.shadows = "off";
    options.facts.spread_lighting = "on";
    hardware.automatic_render = true;
    result = support::create_bundle(options);
    CHECK(result.success);
    readme = zip_entry(result.path, "README.txt");
    for (const auto* line : {"Processor: Fixture CPU", "Logical cores: 16", "Memory: 32768 MiB total, 10240 MiB free",
        "Launcher drive: D:, 80000 MiB free", "Game drive: E:, 41000 MiB free", "Launcher folder: D:, 93 characters (long), spaces: yes, characters outside English: no, synced folder: no\n",
        "Install folder: E:, 17 characters, spaces: no, characters outside English: yes, synced folder: OneDrive\n",
        "Game folder: E:, 15 characters, spaces: no, characters outside English: no, synced folder: no\n",
        "Windows long paths: off", "Show 26 render size: 1080p", "Show 26 render size picked automatically: yes",
        "Lighter shadows: off", "Shorter pause before pitches: on", "Mod packs: 2 enabled, 4 installed", "Progress file: present",
        "dd-state-backup.json - 12 bytes - 2027-01-15T07:59:59Z"})
        CHECK(has(readme, line));
    CHECK(!has_name(zip_names(result.path), "settings/settings.txt"));
    CHECK(!has_name(zip_names(result.path), "settings/mods.txt"));
}

TEST(log_bundle_takes_show21s_card_import_log_without_personal_folders)
{
    bundle_fixture fixture;
    const auto name = std::string("card-import-4242-1000000-1.log");
    // Python prints a path in an error with doubled backslashes.
    std::string folder;
    for (const char c : guest + "\\Show 21\\data\\import-cache") folder.append(c == '\\' ? 2 : 1, c);
    bundle_fixture::write(fixture.logs() / name,
        "import: page 1/125\r\nimport: page 2/125\r\nimport: network error: timed out\r\n"
        "import: [WinError 5] Access is denied: '" + folder + "'\r\n"
        "import: cards done 3115 cards\r\nimport: done 3115 cards\r\n");
    // The downloaded card list is no log and stays on the player's PC.
    bundle_fixture::write(fixture.root / "import-cache/2026-12-26/items-mlb_card.json", "[]");

    const auto result = support::create_bundle(options_for(fixture));
    CHECK(result.success);
    CHECK(zip_names(result.path) == std::vector<std::string>({"README.txt", "logs/" + name}));
    const auto entry = zip_entry(result.path, "logs/" + name);
    CHECK(has(entry, "import: page 2/125\r\nimport: network error: timed out\r\n"));
    CHECK(has(entry, "import: cards done 3115 cards\r\nimport: done 3115 cards\r\n"));
    CHECK(!has(lower_copy(entry), lower_copy("FixtureUser")));
}

TEST(log_bundle_names_every_progress_copy_the_servers_write)
{
    bundle_fixture fixture;
    const auto folder = fixture.root / "copies";
    const char* const known[]{"backup.json", "previous.json", "unsaved.json", "damaged-20261222-072023.json",
        "unsaved-20261222-072023-2.json", "backup-20261222-072023.json", "before-reset-20261222-072023.json",
        "backup.before-reset-20261222-072023.json", "unsaved-20261222-072023.before-reset-20261222-080000-3.json"};
    for (const std::string stem : {"state", "player", "dd-state"})
    {
        bundle_fixture::write(folder / (stem + ".json"), "{}");
        for (const auto name : known) bundle_fixture::write(folder / (stem + "." + name), "{}");
        // Not names a server uses: they could say anything, so they are only counted.
        for (const auto name : {".backup.Sample Player.json", ".backupsample.json", ".backup..json", "-old friend.json"})
            bundle_fixture::write(folder / (stem + name), "{}");
        const auto found = support::inspect_progress(folder, std::wstring(stem.begin(), stem.end()));
        CHECK(found.present == true);
        CHECK(found.copies.size() == std::size(known));
        for (const auto name : known)
            CHECK(std::ranges::any_of(found.copies, [&](const auto& copy) { return copy.name == stem + "." + name; }));
        CHECK(found.other == 4 && !found.omitted);
    }
}

TEST(log_bundle_progress_metadata_lists_only_the_newest_safe_copies)
{
    bundle_fixture fixture;
    const auto folder = fixture.root / "server";
    const auto canonical = folder / "state.json";
    bundle_fixture::write(canonical, "fixture progress contents");
    bundle_fixture::write(folder / "state-backup-Fixture Person.json", "fixture data");
    bundle_fixture::write(folder / "state_previous.json", "fixture data");
    bundle_fixture::write(folder / "other.json", "unrelated");
    fs::create_directory(folder / "state-damaged.json");
    const auto time = fs::file_time_type::clock::now() - std::chrono::hours(1);
    for (int i = 0; i < 30; ++i)
    {
        const auto file = folder / ("state-backup-" + std::to_string(i) + ".json");
        bundle_fixture::write(file, "fixture progress contents");
        fs::last_write_time(file, time + std::chrono::seconds(i));
    }
    using create_symbolic_link = unsigned char(*)(const wchar_t*, const wchar_t*, unsigned long);
    const auto create_link = reinterpret_cast<create_symbolic_link>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "CreateSymbolicLinkW"));
    const auto linked_file = folder / "state-before-reset.json";
    if (create_link && create_link(linked_file.c_str(), fixture.root.c_str(), 1 | 2))
        CHECK(!support::inspect_progress(linked_file, L"state").present.has_value());

    auto options = options_for(fixture);
    auto& progress = options.facts.system.progress;
    progress = support::inspect_progress(folder, L"state");
    CHECK(progress.present == true);
    CHECK(progress.other == 2);
    CHECK(progress.omitted == 10);
    CHECK(progress.copies.size() == 20);
    CHECK(progress.copies.front().name == "state-backup-29.json");
    CHECK(progress.copies.back().name == "state-backup-10.json");
    const auto saved = support::create_bundle(options);
    CHECK(saved.success);
    CHECK(zip_names(saved.path) == std::vector<std::string>{"README.txt"});
    const auto readme = zip_entry(saved.path, "README.txt");
    CHECK(!has(readme, "fixture progress contents"));
    CHECK(!has(readme, "Fixture Person"));
    CHECK(!has(readme, "state-damaged.json"));
    CHECK(!has(readme, "state-before-reset.json"));
    CHECK(has(readme, "other files: 2"));
    CHECK(has(readme, "older copies omitted: 10"));
    CHECK(support::inspect_progress(folder / "no-profile", L"player").present == false);
}

TEST(log_bundle_masks_ipv6_in_readme_and_log_text)
{
    bundle_fixture fixture;
    const auto ip = std::string("2001:db8:") + ":7";
    auto options = options_for(fixture);
    options.facts.report = "peer [" + ip + "]:443\n";
    options.launcher_data = fixture.root / "launcher";
    bundle_fixture::write(options.launcher_data / "data/logs/show-pc.log", options.facts.report);
    bundle_fixture::write(options.logs_folder / "engine-20261210-180531-5-1.log", options.facts.report);
    options.settings = {{"settings/bbport.ini", {}, options.facts.report}};
    const auto saved = support::create_bundle(options);
    CHECK(saved.success);
    const auto names = zip_names(saved.path);
    CHECK(names.size() == 4);
    for (const auto& name : names)
    {
        const auto text = zip_entry(saved.path, name);
        CHECK(!has(text, ip));
        CHECK(has(text, "[x:x:x:x:x:x:x:x]:443"));
    }
}

TEST(log_bundle_saves_the_launcher_report_without_game_logs)
{
    bundle_fixture fixture;
    const auto options = options_for(fixture);
    fs::remove(options.logs_folder);
    const auto result = support::create_bundle(options);
    CHECK(result.success);
    CHECK(has(zip_entry(result.path, "README.txt"), "Launcher report line"));
}

TEST(log_bundle_reviews_and_redacts_both_launcher_logs)
{
    bundle_fixture fixture;
    auto options = options_for(fixture);
    options.launcher_data = fixture.root / "launcher";
    options.facts.set_up = false;
    options.facts.setup_checks =
        R"([{"id":"base.metadata","state":"failed","reason":"folderMissing","values":{"suggest":"Q:/Fixture folder"}})"
        R"(,{"id":"base.version","state":"failed","reason":"failed","values":{"version":"1.00"}})"
        R"(,{"id":"install.space","state":"failed","reason":"failed","values":{"available":512,"drive":"Q:","kind":"in_place","needed":4096}})"
        R"(,{"id":"verify.moduleSize","state":"failed","reason":"failed","values":{"actual":12,"expected":16,"name":"modules/fixture.prx","part":"base"}})"
        R"(,{"id":"show26.prepare","state":"failed","reason":"show26.otherApp0","values":{"path":"Q:/Fixture folder/param.json","message":"Read 'Q:/Fixture folder/eboot.bin' first."}}])";
    const auto redacted_checks =
        R"([{"id":"base.metadata","state":"failed","reason":"folderMissing","values":{"suggest":"<redacted>"}})"
        R"(,{"id":"base.version","state":"failed","reason":"failed","values":{"version":"1.00"}})"
        R"(,{"id":"install.space","state":"failed","reason":"failed","values":{"available":512,"drive":"Q:","kind":"in_place","needed":4096}})"
        R"(,{"id":"verify.moduleSize","state":"failed","reason":"failed","values":{"actual":12,"expected":16,"name":"modules/fixture.prx","part":"base"}})"
        R"(,{"id":"show26.prepare","state":"failed","reason":"show26.otherApp0","values":{"path":"<redacted>\\param.json","message":"Read 'Q:\\[path]\\eboot.bin' first."}}])";
    const auto current = options.launcher_data / "data/logs/show-pc.log";
    const auto previous = options.launcher_data / "data/logs/show-pc.previous.log";
    const auto sha = std::string(64, 'a');
    const std::pair<std::string, std::string> lines[] = {
        {"launcher: started", {}},
        {"Earlier note: Team 2 replaced Team.", "Earlier note: Pack 2 replaced Pack 1."},
        {"launcher: cannot write to the data folder D:\\Fixture Folder", "launcher: cannot write to the data folder D:\\[path]"},
        {"Show 20 1.08 art not used: update missing", {}},
        {"show24: skipped mod Team: 'Team 2' also replaces sample.bin; the face import is off for this session.",
         "show24: skipped mod Pack 1: 'Pack 2' also replaces sample.bin; the face import is off for this session."},
        {"show23 update check: HTTP 403", {}},
        {"show24 update check: Read 'D:/Sample Folder/set.json' failed. Try again.",
         "show24 update check: Read 'D:\\[path]\\set.json' failed. Try again."},
        {"import from show23-pc: write \\\\fixture-server\\shared folder\\install", "import from show23-pc: write [path]"},
        {"show24: face import done (Q:/Fälle Folder/show-pc.log)", "show24: face import done (Q:\\[path]"},
        {"Show 26 render size set automatically to 1080p for Fixture GPU, 8024 MB", {}},
        {"Show 26 update check: HTTP 403", {}},
        {"Show 26 update check: Read \"\\\\?\\D:\\Fälle Folder\\set.json\" failed. Try again.",
         "Show 26 update check: Read \"D:\\[path]\\set.json\" failed. Try again."},
        {"Show 26 Prepare: could not read metadata acceptances from preview26.json.", {}},
        {"Show 26 Prepare: preview26.json has no metadata acceptances.", {}},
        {"Show 26 lighter shadows: on (launcher auto: Fixture GPU, 8024 MB)", {}},
        {"show26: skipped mod Team 2: uses 'Z:\\mnt\\Sample Disk\\pack.json' today",
         "show26: skipped mod Pack 2: uses '[path]/pack.json' today"},
        {"Show 26 lighter shadows setting: auto", {}},
        {"setup check show23: " + options.facts.setup_checks, std::string("setup check show23: ") + redacted_checks},
        {"LAUNCHER_TEST_HOOKS_BUILD: --test-env merges into the engine environment: BB_PAD_FILE",
         "LAUNCHER_TEST_HOOKS_BUILD: --test-env merges into the engine environment"},
        {"LAUNCHER_TEST_HOOKS_BUILD: --test-env gives the server with online play: SHOW24_PVP_INNINGS",
         "LAUNCHER_TEST_HOOKS_BUILD: --test-env gives the server with online play"},
        {"launcher: exiting (code 0)", {}},
        {"Discord presence: Discord closed the connection", {}},
        {"show23: friend-runtime-env unavailable (onlineOutput)", {}},
        {"show24: online play could not start (onlineExit): arbitrary stderr with account 12345",
         "show24: online play could not start (onlineExit)"},
        {"show24: roster check failed: reason=journal area=active file=.roster-orphan operation=recover win32=n/a", {}},
        {"LAUNCHER_TEST_HOOKS_BUILD: engine environment from --test-env: BB_AUDIO",
         "LAUNCHER_TEST_HOOKS_BUILD: engine environment from --test-env"},
        {"mod ZIP: merged folders whose names differ only in case: “Fixture A” with “fixture a” and 2 more",
         "mod ZIP: merged folders whose names differ only in case: 6 names"},
        {"mod ZIP: merged folders whose names differ only in case: 2 names (“Fixture A” with “fixture a”)",
         "mod ZIP: merged folders whose names differ only in case: 2 names"},
        {"runtime lease: play waited 101 ms (acquired)", {}},
        {"runtime set manifest: HTTP 403, No error", {}},
        {"runtime set: removed 0.8.2-beta.1", {}},
        {"runtime set: assembled show24 0.8.2-beta.1", {}},
        {"runtime set: downloaded engine.zip (SHA-256 " + sha + ")", {}},
        {"launcher update: waiting to record the update request for 1.9.15-beta.9", {}},
        {"launcher update: verified 1.9.15-beta.9 (SHA-256 " + sha + ")", {}},
        {"launcher update cleanup: Could not remove \\\\.\\D:\\O'Brien folder; retry later",
         "launcher update cleanup: Could not remove D:\\[path]"},
        {"launcher update 1.9.15-beta.9: HTTP 403 for https://github.com/ChronoRixun/show-pc-launcher/releases/download/v1.9.15-beta.9/file.zip?fixture=1",
         "launcher update 1.9.15-beta.9: HTTP 403 for https://github.com/ChronoRixun/show-pc-launcher/releases/download/v1.9.15-beta.9/file.zip"},
        {"release index: ChronoRixun/show26-pc: used, sequence 42, 3 releases", {}},
        {"release channel: ChronoRixun/show-pc-launcher (beta): HTTP 403 - using the last release found, 1.9.15-beta.9", {}},
        {"runtime set: ChronoRixun/show24-pc (stable): HTTP 403", {}},
        {"Older notice: /mnt/fixture disk/input", "Older notice: [path]"},
        {"Older notice: /var/home/sample player/input", "Older notice: [path]"},
        {"Older notice: '/run/media/fixture disk/param.sfo' then ready", "Older notice: '[path]/param.sfo' then ready"},
        {"Older notice: '//fixture-server/shared folder/set.json' then ready", "Older notice: '[path]\\set.json' then ready"},
        {"Older notice: 'Q:/Example folder/file.bin': sample", "Older notice: 'Q:\\[path]': sample"},
        {"Older notice: FixtureUser using FIXTURE-PC", "Older notice: %USERNAME% using %COMPUTERNAME%"},
        {"Older notice: reading " + guest + "\\Fixture Folder", "Older notice: reading C:\\[path]"},
        {"Older notice: 'D:\\O'Brien folder\\set.json' was read.", "Older notice: 'D:\\[path]\\set.json' was read."},
        {"2026-12-10 18:05:31 UTC", {}}
    };
    std::string text, expected;
    for (const auto& [line, exported] : lines)
    {
        text += line + "\n";
        expected += (exported.empty() ? line : exported) + "\n";
    }
    bundle_fixture::write(current, text);
    bundle_fixture::write(previous, "show26: skipped mod Team 2: no files changed\nEarlier note: Team.\n");
    options.plan = true;
    const auto plan = support::create_bundle(options);
    CHECK(plan.success && plan.planned.size() == 2);
    options.plan = false;
    const auto saved = support::create_bundle(options);
    CHECK(saved.success);
    for (const auto& file : plan.planned)
    {
        const auto log = zip_entry(saved.path, file.name);
        CHECK(log.size() == file.bundled);
        CHECK(log == (file.name == "logs/show-pc.log" ? expected :
            "show26: skipped mod Pack 2: no files changed\nEarlier note: Pack 1.\n"));
    }
    const auto readme = zip_entry(saved.path, "README.txt");
    CHECK(has(readme, redacted_checks));
    CHECK(has(readme, "No game logs yet: setup is not finished."));
    CHECK(!has(readme, "Fixture folder"));

    const auto outside = fixture.root / "outside.log";
    fs::rename(previous, outside);
    fs::create_hard_link(outside, previous);
    options.plan = true;
    const auto linked = support::create_bundle(options);
    CHECK(linked.success && linked.planned.size() == 1);
    CHECK(linked.planned.front().name == "logs/show-pc.log");
}

TEST(log_bundle_keeps_a_day_of_show26_run_folders_but_at_least_three)
{
    bundle_fixture fixture;
    const auto runs = fixture.run_logs();
    const auto add = [&](const std::string& id, const int hours)
    {
        bundle_fixture::write(runs / id / "a-game.log", id + "\n");
        set_folder_time(runs / id, hours);
    };
    add("20261210-120000-online-aaaaaaaa", 60);
    add("20261211-120000-online-bbbbbbbb", 50);
    add("20261212-120000-online-cccccccc", 40);
    add("20261213-120000-online-dddddddd", 30);
    // A plain file in the run root is not a run folder, and a start without a log takes no place.
    bundle_fixture::write(runs / "stray.log", "stray\n");
    fs::create_directories(runs / "20261214-120000-online-eeeeeeee");

    auto options = options_for(fixture);
    options.run_logs_root = runs;
    options.unix_seconds = static_cast<std::int64_t>(std::time(nullptr));
    const auto old = support::create_bundle(options);
    CHECK(old.success);
    CHECK(old.files == std::vector<std::string>({"run/20261213-120000-online-dddddddd/a-game.log",
        "run/20261212-120000-online-cccccccc/a-game.log", "run/20261211-120000-online-bbbbbbbb/a-game.log"}));
    const auto readme = zip_entry(old.path, "README.txt");
    CHECK(has(readme, "Game run logs: 20261213-120000-online-dddddddd, 20261212-120000-online-cccccccc, 20261211-120000-online-bbbbbbbb\n"));
    CHECK(has(readme, "this game's runs from the last 24 hours, at least the newest 3, at most 10\n"));

    // A busy day: ten starts at most, and none from before it.
    for (int i = 0; i < 12; ++i) add("20261215-1200" + std::to_string(10 + i) + "-online-ffffffff", 13 - i);
    const auto busy = support::create_bundle(options);
    CHECK(busy.success);
    CHECK(busy.files.size() == 10);
    CHECK(busy.files.front() == "run/20261215-120021-online-ffffffff/a-game.log");
    CHECK(busy.files.back() == "run/20261215-120012-online-ffffffff/a-game.log");
}

TEST(log_bundle_keeps_the_beginning_and_the_end_of_a_long_log)
{
    bundle_fixture fixture;
    const auto name = std::string("engine-20261210-180531-650-1.log");
    std::string text = "version 1.2.3, switch on\n";
    while (text.size() < 9 * 1024 * 1024) text += "frame " + std::to_string(text.size()) + " drawn\n";
    text += "last line\n";
    bundle_fixture::write(fixture.logs() / name, text);
    // Exactly what fits stays whole, without a cut line.
    const auto whole_name = std::string("engine-20261211-180531-651-1.log");
    const auto whole = text.substr(0, text.find('\n', 4 * 1024 * 1024) + 1);
    bundle_fixture::write(fixture.logs() / whole_name, whole);

    const auto result = support::create_bundle(options_for(fixture));
    CHECK(result.success);
    CHECK(result.trimmed == std::vector<std::string>({name}));
    CHECK(zip_entry(result.path, "logs/" + whole_name) == whole);
    const auto entry = zip_entry(result.path, "logs/" + name);
    CHECK(entry.starts_with("version 1.2.3, switch on\n"));
    CHECK(entry.ends_with("last line\n"));
    CHECK(entry.size() > 4 * 1024 * 1024 + 290 * 1024 && entry.size() < 4 * 1024 * 1024 + 301 * 1024);
    // Whole lines on both sides, and the line says how much is missing: 9 MiB less 4 MiB and 300 KiB.
    const auto cut = entry.find("[... about 4.9 MB of this log left out here by the launcher ...]\nframe ");
    CHECK(cut != std::string::npos && cut > 290 * 1024 && cut <= 300 * 1024);
    CHECK(entry.substr(cut - 7, 7) == " drawn\n");
    CHECK(has(zip_entry(result.path, "README.txt"),
        name + " - " + std::to_string(entry.size()) + " bytes (about 4.9 MB left out; original " + std::to_string(text.size()) + " bytes)"));
}

// Both cuts land inside a line that names the player, at many positions: neither side may keep a piece of it.
TEST(log_bundle_cuts_never_leave_part_of_a_name)
{
    constexpr std::size_t head = 300 * 1024;
    constexpr std::size_t tail = 4 * 1024 * 1024;
    const auto line = "npid='PlayerOne' on FIXTURE-PC opens " + guest + "\\Games\\a.bin\n";
    const auto fill = [](std::string& text, const std::size_t size)
    {
        while (size - text.size() > 4096) text += std::string(4095, '.') + "\n";
        if (text.size() < size) text += std::string(size - text.size() - 1, '.') + "\n";
    };
    std::vector<std::size_t> positions{1, line.size() - 1, line.size()};
    for (std::size_t inside = 0; inside < line.size(); inside += 5) positions.push_back(inside);
    for (const auto inside : positions)
    {
        bundle_fixture fixture;
        const auto name = std::string("engine-20261210-180531-660-1.log");
        std::string text;
        fill(text, head - inside);          // the first cut lands `inside` bytes into this line
        text += line;
        fill(text, head + 256 * 1024);
        text += line;                       // ... and the second one into this line
        std::string last;
        fill(last, tail - (line.size() - inside));
        text += last;
        bundle_fixture::write(fixture.logs() / name, text);

        const auto result = support::create_bundle(options_for(fixture));
        CHECK(result.success);
        const auto entry = zip_entry(result.path, "logs/" + name);
        CHECK(has(entry, " of this log left out here by the launcher ...]\n"));
        // Only whole masked lines may be left beside the dots and the cut line.
        for (std::size_t at = 0; at < entry.size();)
        {
            const auto next = entry.find('\n', at);
            CHECK(next != std::string::npos);
            const auto row = std::string_view(entry).substr(at, next - at);
            CHECK(row.find_first_not_of('.') == row.npos || row.starts_with("[... about ") ||
                (row.starts_with("npid='Player A' on %COMPUTERNAME% opens %USERPROFILE%\\") && row.ends_with("a.bin")));
            at = next + 1;
        }
    }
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
    auto engine = noise(chunk, 11);
    for (char& c : engine) if (c == ':' || c == '\\') c = '-'; // nothing that looks like a path by chance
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
    CHECK(has(game, " MB of this log left out here by the launcher ...]\n"));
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
    CHECK(has(entry, "open %USERPROFILE%\\[folder]\n"));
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

namespace
{
    const std::string graphics_header = "# kyty pipeline manifest v1\n";
    const std::string graphics_modules =
        "M 0123456789ab vs code=0123456789abcdef ud=4\n"
        "M 123456789abc ps code=123456789abcdef0 si=n:Float/d:2D/m:2 ss=-\n";
    const std::string graphics_pipeline = "P v=0123456789ab p=123456789abc fv=c0.0.1 plain cc=1 c0=R8Unorm b0=1.1.0.0";
    const std::string graphics_list = graphics_header + graphics_modules + graphics_pipeline + "\n";
    const std::string graphics_entry = std::string("graphics/") + show26::pipeline_manifest;

    struct graphics_fixture : bundle_fixture
    {
        const fs::path cache = root / "active run" / "_PipelineCache";
        const fs::path manifest = cache / show26::pipeline_manifest;
        support::bundle_options options = options_for(*this);

        graphics_fixture()
        {
            options.facts.game = show26::key;
            options.show26_run = cache.parent_path();
            options.show26_player_name = "FixturePlayer";
            write(logs() / "engine-20261210-180531-940-1.log", "fixture log\n");
        }

        void skipped(const std::string& reason)
        {
            const auto saved = support::create_bundle(options);
            CHECK(saved.success);
            CHECK(!has_name(zip_names(saved.path), graphics_entry));
            CHECK(zip_entry(saved.path, "logs/engine-20261210-180531-940-1.log") == "fixture log\n");
            CHECK(has(zip_entry(saved.path, "README.txt"), "Graphics list: not included (" + reason + ")\n"));
        }

        void included()
        {
            const auto saved = support::create_bundle(options);
            CHECK(saved.success);
            CHECK(has_name(zip_names(saved.path), graphics_entry));
        }
    };
}

TEST(log_bundle_show26_graphics_list_is_whole_and_independent_of_settings)
{
    graphics_fixture fixture;
    auto& options = fixture.options;
    fixture.skipped("missing");
    fixture.write(fixture.root / "old" / "_PipelineCache" / show26::pipeline_manifest, graphics_list);
    fixture.skipped("missing");

    std::string list = graphics_header + graphics_modules;
    for (int i = 0; i < 1200; ++i) list += graphics_pipeline + " pcp=" + std::to_string(i) + "\n";
    list += "# includes packaged pipeline records\n";
    CHECK(list.size() > 64 * 1024);
    fixture.write(fixture.manifest, list);
    options.plan = true;
    const auto plan = support::create_bundle(options);
    CHECK(plan.success && plan.plan);
    CHECK(std::ranges::any_of(plan.planned, [&](const auto& file)
    {
        return file.name == graphics_entry && file.bundled == list.size() && !file.omitted;
    }));
    options.plan = false;
    const auto saved = support::create_bundle(options);
    CHECK(saved.success);
    CHECK(zip_entry(saved.path, graphics_entry) == list);
    CHECK(has(zip_entry(saved.path, "README.txt"), "Graphics list: included (codes and drawing settings only)"));
    CHECK(has(zip_entry(saved.path, "README.txt"), "Settings files: not included\n"));

    options.facts.game = "show24";
    const auto other = support::create_bundle(options);
    CHECK(other.success);
    CHECK(!has_name(zip_names(other.path), graphics_entry));
    CHECK(!has(zip_entry(other.path, "README.txt"), "Graphics list:"));
}

TEST(log_bundle_show26_graphics_list_rejects_bad_records_whole)
{
    graphics_fixture fixture;
    const std::string bad[] = {
        "", "wrong header\n" + graphics_modules + graphics_pipeline + "\n",
        graphics_list + "M 012", graphics_list + "\n", graphics_list + "T mh=1\n",
        graphics_list + "# other comment\n", graphics_list + "# includes packaged pipeline records\n" + graphics_pipeline + "\n",
        graphics_list + std::string("\0\xff\n", 3), graphics_list + "P v=0123456789ab\t\n",
        graphics_list + "P v=0123456789ab name=FixturePlayer\n",
        graphics_list + "P v=0123456789ab cc=1 cc=2\n",
        graphics_list + "P v=0123456789ab cc=\n",
        graphics_list + "P v=0123456789ab c8=1\n",
        graphics_list + "P v=0123456789ab depth=bad@value\n",
        graphics_header + graphics_modules, graphics_header + graphics_pipeline + "\n",
        graphics_header + "M 0123456789ab vs ud=4\nP v=0123456789ab\n",
        graphics_header + "M 0123456789ab vs code=0123456789abcde\nP v=0123456789ab\n",
        graphics_header + "M 0123456789ab vs code=0123456789abcdef back=short\nP v=0123456789ab\n",
        graphics_header + "M 0123456789ab hs code=0123456789abcdef\nP v=0123456789ab\n",
        graphics_list + "P v=0123456789ab vb=" + std::string(4096, '1') + "\n",
        graphics_list + "P v=0123456789ab vb=" + std::string(3001, '1') + "\n"
    };
    for (const auto& sample : bad)
    {
        fixture.write(fixture.manifest, sample);
        fixture.skipped("not in the known form");
    }
    fixture.write(fixture.manifest, std::string(1024 * 1024 + 1, 'x'));
    fixture.skipped("too big");
    std::string many = graphics_header + graphics_modules;
    for (int i = 0; i < 6000; ++i) many += "P v=0123456789ab ms=" + std::to_string(i) + "\n";
    fixture.write(fixture.manifest, many);
    fixture.skipped("not in the known form");

    std::string windows;
    const auto newer = graphics_list + "P v=0123456789ab c0=FutureFormat_2\n";
    for (const char ch : newer) windows += ch == '\n' ? "\r\n" : std::string(1, ch);
    fixture.write(fixture.manifest, windows);
    const auto saved = support::create_bundle(fixture.options);
    CHECK(saved.success);
    CHECK(zip_entry(saved.path, graphics_entry) == windows);
}

TEST(log_bundle_show26_graphics_list_rejects_private_values)
{
    graphics_fixture fixture;
    for (const auto& value : std::vector<std::string>{"FixtureUser", "FIXTURE-PC", "FixturePlayer", std::string("/ho") + "me/guest",
        "D:/private/file", "https://example.invalid"})
    {
        fixture.write(fixture.manifest, graphics_list + "P v=0123456789ab depth=" + value + "\n");
        fixture.skipped("a personal name or a folder was found in it");
    }
    fixture.write(fixture.manifest, graphics_list + "P v=0123456789ab depth=" + guest + "\n");
    fixture.skipped("not in the known form");
    // Words of the format and short codes are in every list: they must not keep a good one out.
    for (const std::string name : {"ps", "VS", "cs", "st", "Float", "early", "cube", "Depth", "2D", "Ace", "dad", "42"})
    {
        fixture.options.show26_player_name = name;
        fixture.write(fixture.manifest, graphics_list + "P v=0123456789ab depth=" + name + "/float/cube:2D/early\n");
        fixture.included();
    }
    // Any other name does, also as a part of a longer value.
    fixture.options.show26_player_name = "Bo";
    fixture.write(fixture.manifest, graphics_list + "P v=0123456789ab depth=n:Float/bo/d:2D\n");
    fixture.skipped("a personal name or a folder was found in it");
    fixture.options.show26_player_name.clear();
    fixture.write(fixture.manifest, graphics_list + "P v=0123456789ab depth=n:Float/FixtureUser\n");
    fixture.options.redactions = support::make_redactions(guest, "FixtureUser", "Fixture-PC", "");
    fixture.skipped("a personal name or a folder was found in it");
    fixture.write(fixture.manifest, graphics_list);
    fixture.options.redactions = support::make_redactions(guest, "early", "2D", "");
    fixture.included();
}

TEST(log_bundle_show26_graphics_list_skips_play_and_locked_files)
{
    graphics_fixture fixture;
    fixture.write(fixture.manifest, graphics_list);
    fixture.options.show26_playing = true;
    fixture.skipped("the game is running");
    fixture.options.show26_playing = false;
    {
        const show26::byte_lock play(show26::run_lock(fixture.options.show26_run));
        CHECK(play);
        fixture.skipped("the game is running");
    }
    {
        const show23::input_paths::handle locked(CreateFileW(fixture.manifest.c_str(), GENERIC_WRITE,
            0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        CHECK(locked);
        fixture.skipped("not readable");
    }
    const show23::input_paths::handle writer(CreateFileW(fixture.manifest.c_str(), GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    CHECK(writer);
    const auto saved = support::create_bundle(fixture.options);
    CHECK(saved.success);
    CHECK(zip_entry(saved.path, graphics_entry) == graphics_list);
}

TEST(log_bundle_show26_graphics_list_stays_whole_when_logs_are_cut)
{
    graphics_fixture fixture;
    std::string list = graphics_header + graphics_modules;
    for (int i = 0; i < 1000; ++i) list += graphics_pipeline + " ms=" + std::to_string(i) + "\n";
    fixture.write(fixture.manifest, list);
    const auto baseline = support::create_bundle(fixture.options);
    CHECK(baseline.success);
    auto log = noise(64 * 1024, 17);
    for (char& ch : log) ch = static_cast<char>('A' + static_cast<unsigned char>(ch) % 26);
    fixture.write(fixture.logs() / "engine-20261210-180531-940-1.log", log);
    fixture.options.max_zip_bytes = baseline.zip_bytes + 4096;
    const auto saved = support::create_bundle(fixture.options);
    CHECK(saved.success && saved.trimmed.size() == 1);
    CHECK(zip_entry(saved.path, graphics_entry) == list);
    fixture.options.plan = true;
    const auto plan = support::create_bundle(fixture.options);
    CHECK(plan.success && plan.plan);
    CHECK(plan.planned.size() == 2 && plan.planned.front().omitted);
    CHECK(plan.planned.back().name == graphics_entry && plan.planned.back().bundled == list.size());
}

TEST(log_bundle_show26_never_collects_neighbouring_code_or_driver_cache)
{
    graphics_fixture fixture;
    const auto stem = fixture.manifest.stem().wstring();
    const auto code = fixture.cache / (stem + L".code");
    const std::string code_marker = "synthetic-code-marker";
    const std::string driver_marker = "synthetic-driver-marker";
    fixture.write(fixture.manifest, graphics_list);
    for (const auto& suffix : {L".code", L".CODE"})
    {
        const auto neighbour = fixture.cache / (stem + suffix);
        const auto driver = fixture.cache / (stem + (suffix[1] == L'C' ? L".BIN" : L".bin"));
        fixture.write(neighbour, code_marker);
        fixture.write(driver, driver_marker);
        const auto saved = support::create_bundle(fixture.options);
        CHECK(saved.success);
        CHECK(zip_entry(saved.path, graphics_entry) == graphics_list);
        for (const auto& name : zip_names(saved.path))
        {
            CHECK(!has(lower_copy(name), ".code") && !has(lower_copy(name), ".bin"));
            const auto content = zip_entry(saved.path, name);
            CHECK(!has(content, code_marker) && !has(content, driver_marker));
        }
        fs::remove(neighbour);
        fs::remove(driver);
    }
    fs::remove(fixture.manifest);
    fixture.write(code, code_marker);
    fs::rename(code, fixture.manifest);
    fixture.skipped("not in the known form");
    fs::rename(fixture.manifest, code);

    CHECK(CreateHardLinkW(fixture.manifest.c_str(), code.c_str(), nullptr));
    fixture.skipped("not readable");
    fs::remove(fixture.manifest);
    using create_link_fn = unsigned char(*)(const wchar_t*, const wchar_t*, unsigned long);
    const auto create_link = reinterpret_cast<create_link_fn>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "CreateSymbolicLinkW"));
    if (create_link && create_link(fixture.manifest.c_str(), code.c_str(), 2))
    {
        fixture.skipped("not readable");
        fs::remove(fixture.manifest);
    }
    // Extended names with trailing punctuation are distinct from the exact leaf.
    for (const auto suffix : {L".", L" "})
    {
        const auto alias = show23::input_paths::extended(fixture.manifest) + suffix;
        {
            const show23::input_paths::handle file(CreateFileW(alias.c_str(), GENERIC_WRITE, 0, nullptr,
                CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
            if (!file) continue;
            DWORD written{};
            CHECK(WriteFile(file.get(), code_marker.data(), static_cast<DWORD>(code_marker.size()), &written, nullptr));
        }
        fixture.skipped("missing");
        CHECK(DeleteFileW(alias.c_str()));
    }

    fixture.write(fixture.manifest, graphics_list);
    const auto stream = fixture.manifest.wstring() + L":fixture.code";
    {
        const show23::input_paths::handle file(CreateFileW(stream.c_str(), GENERIC_WRITE, 0, nullptr,
            CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (file)
        {
            DWORD written{};
            CHECK(WriteFile(file.get(), code_marker.data(), static_cast<DWORD>(code_marker.size()), &written, nullptr));
        }
    }
    const auto saved = support::create_bundle(fixture.options);
    CHECK(saved.success);
    CHECK(zip_entry(saved.path, graphics_entry) == graphics_list);
    for (const auto& name : zip_names(saved.path)) CHECK(!has(zip_entry(saved.path, name), code_marker));

    const auto moved = fixture.root / "moved";
    fs::rename(fixture.cache, moved);
    if (create_link && create_link(fixture.cache.c_str(), moved.c_str(), 1 | 2))
    {
        fixture.skipped("not readable");
        fs::remove(fixture.cache);
    }
}

// ---- Choose what to include: runs, age limit, settings allowlist, plan ----

namespace
{
    bool offered(const std::vector<support::extra_file>& files, const std::string& name)
    {
        return std::any_of(files.begin(), files.end(), [&](const auto& file) { return file.name == name; });
    }

    std::vector<std::string> offered_names(const std::vector<support::extra_file>& files)
    {
        std::vector<std::string> names;
        for (const auto& file : files) names.push_back(file.name);
        return names;
    }
}

TEST(log_bundle_plan_lists_the_same_files_the_bundle_writes)
{
    bundle_fixture fixture;
    bundle_fixture::write(fixture.logs() / "engine-20261210-180531-700-1.log", "one\n");
    bundle_fixture::write(fixture.logs() / "server-console-20261210-180531-700-1.log", "two\n");
    bundle_fixture::write(fixture.root / "install" / "bbport.ini", "server 203.0.113.23\n");
    auto options = options_for(fixture);
    options.settings = {{"settings/bbport.ini", fixture.root / "install" / "bbport.ini", {}}};
    options.settings_requested = true;

    auto plan_options = options;
    plan_options.plan = true;
    const auto plan = support::create_bundle(plan_options);
    CHECK(plan.success);
    CHECK(plan.plan);
    CHECK(plan.path.empty());
    CHECK(!fs::exists(fixture.output()));
    CHECK(plan.planned.size() == 3);
    CHECK(plan.planned[0].name == "logs/engine-20261210-180531-700-1.log");
    CHECK(plan.planned[2].name == "settings/bbport.ini");

    const auto saved = support::create_bundle(options);
    CHECK(saved.success);
    const auto names = zip_names(saved.path);
    CHECK(names.size() == 4); // README.txt and the three planned entries
    std::uint64_t total = 0;
    for (const auto& file : plan.planned)
    {
        CHECK(has_name(names, file.name));
        CHECK(zip_entry(saved.path, file.name).size() == file.bundled);
        total += file.bundled;
    }
    CHECK(total == plan.total_bytes);
}

TEST(log_bundle_runs_option_keeps_the_one_or_three_newest)
{
    bundle_fixture fixture;
    for (const auto* suffix : {"20250101-010101-800-1", "20250102-020202-801-1",
                               "20250103-030303-802-1", "20250104-040404-803-1"})
        bundle_fixture::write(fixture.logs() / ("engine-" + std::string(suffix) + ".log"), "run\n");

    auto one = options_for(fixture);
    one.runs = 1;
    const auto first = support::create_bundle(one);
    CHECK(first.success);
    CHECK(first.files.size() == 1);
    CHECK(has_name(first.files, "engine-20250104-040404-803-1.log"));

    auto three = options_for(fixture);
    three.runs = 3;
    const auto second = support::create_bundle(three);
    CHECK(second.success);
    CHECK(second.files.size() == 3);
    CHECK(has_name(second.files, "engine-20250104-040404-803-1.log"));
    CHECK(has_name(second.files, "engine-20250103-030303-802-1.log"));
    CHECK(has_name(second.files, "engine-20250102-020202-801-1.log"));
    CHECK(!has_name(second.files, "engine-20250101-010101-800-1.log"));
}

TEST(log_bundle_since_hours_excludes_old_runs_but_keeps_the_minimum)
{
    // 2026-06-10T00:00:00Z: the newest run is recent, the other two are older than 24 hours.
    constexpr std::int64_t now = 1781049600;
    bundle_fixture fixture;
    for (const auto* suffix : {"20250101-010101-810-1", "20260601-010101-811-1", "20260609-120000-812-1"})
        bundle_fixture::write(fixture.logs() / ("engine-" + std::string(suffix) + ".log"), "run\n");
    auto options = options_for(fixture);
    options.runs = 5;
    options.minimum_runs = 1;
    options.since_hours = 24;
    options.unix_seconds = now;
    const auto recent = support::create_bundle(options);
    CHECK(recent.success);
    CHECK(recent.files.size() == 1);
    CHECK(has_name(recent.files, "engine-20260609-120000-812-1.log"));

    // The newest run stays even when it is itself old; the one before it does not join.
    bundle_fixture old_fixture;
    bundle_fixture::write(old_fixture.logs() / "engine-20250101-010101-820-1.log", "old\n");
    bundle_fixture::write(old_fixture.logs() / "engine-20250102-010101-821-1.log", "older\n");
    auto old_options = options_for(old_fixture);
    old_options.runs = 5;
    old_options.minimum_runs = 1;
    old_options.since_hours = 24;
    old_options.unix_seconds = now;
    const auto old = support::create_bundle(old_options);
    CHECK(old.success);
    CHECK(old.files.size() == 1);
    CHECK(has_name(old.files, "engine-20250102-010101-821-1.log"));

    old_options.minimum_runs = 3;
    CHECK(support::create_bundle(old_options).files.size() == 2);
}

TEST(log_bundle_settings_allowlist_offers_only_ini_files_and_the_mods_list)
{
    bundle_fixture fixture;
    const auto install = fixture.root / "install";
    bundle_fixture::write(install / "data" / "profiles" / "default" / "engine" / "bbport.ini",
        "[engine]\nserver 203.0.113.23:9000\nloopback 127.0.0.1\n");
    bundle_fixture::write(install / "data" / "profiles" / "default" / "engine" / "input.ini", "pad\n");
    // Never offered: a save, a certificate and the whole properties.json.
    bundle_fixture::write(install / "data" / "profiles" / "default" / "save.dat", "save\n");
    bundle_fixture::write(install / "data" / "profiles" / "default" / "server" / "ca.pem", "pem\n");
    bundle_fixture::write(install / "data" / "profiles" / "default" / "properties.json", "{}\n");
    bundle_fixture::write(install / "data" / "mods" / "Pack A" / "pack.json", "{}\n");
    bundle_fixture::write(install / "data" / "mods" / "Pack B" / "pack.json", "{}\n");
    bundle_fixture::write(install / "data" / "mods" / "load-order.txt", "-Pack A\n+Pack B\n");

    support::settings_source source;
    source.install = install;
    source.mods = true;
    const auto extras = support::settings_files(source);
    CHECK(offered_names(extras) == std::vector<std::string>({
        "settings/bbport.ini", "settings/input.ini", "settings/mods.txt"}));
    CHECK(!offered(extras, "settings/save.dat"));
    CHECK(!offered(extras, "settings/ca.pem"));
    CHECK(!offered(extras, "settings/properties.json"));

    bundle_fixture::write(fixture.logs() / "engine-20261210-180531-830-1.log", "engine\n");
    auto options = options_for(fixture);
    options.settings = extras;
    options.settings_requested = true;
    // A file over the 64 KiB cap is skipped, even when a caller offers it.
    const auto big = install / "big.ini";
    bundle_fixture::write(big, std::string(64 * 1024 + 1, 'x'));
    options.settings.push_back({"settings/big.ini", big, {}});
    const auto result = support::create_bundle(options);
    CHECK(result.success);
    const auto names = zip_names(result.path);
    CHECK(has_name(names, "settings/bbport.ini"));
    CHECK(has_name(names, "settings/input.ini"));
    CHECK(has_name(names, "settings/mods.txt"));
    CHECK(!has_name(names, "settings/big.ini"));
    CHECK(!has_name(names, "settings/save.dat"));
    CHECK(!has_name(names, "settings/ca.pem"));
    CHECK(!has_name(names, "settings/properties.json"));

    const auto ini = zip_entry(result.path, "settings/bbport.ini");
    CHECK(has(ini, "server x.x.x.x:9000"));
    CHECK(has(ini, "loopback 127.0.0.1"));
    const auto mods = zip_entry(result.path, "settings/mods.txt");
    CHECK(has(mods, "- Pack A"));
    CHECK(has(mods, "+ Pack B"));
    const auto readme = zip_entry(result.path, "README.txt");
    CHECK(has(readme, "Settings files: included"));
    CHECK(has(readme, "  settings/mods.txt - "));
}

TEST(log_bundle_settings_show26_render_shadow_and_selection)
{
    bundle_fixture fixture;
    const auto root = fixture.root / "show26";
    bundle_fixture::write(root / "selection.json", "{\"input_key\":\"" + std::string(64, 'a') + "\"}\n");
    support::settings_source source;
    source.show26 = true;
    source.show26_root = root;
    source.install = root;
    const auto extras = support::settings_files(source);
    // The render size and the shadows setting are in the README, once.
    CHECK(offered_names(extras) == std::vector<std::string>({"settings/selection.json"}));
}

TEST(log_bundle_hides_folder_names_in_every_file)
{
    bundle_fixture fixture;
    const auto data = fixture.root / "launcher data";
    bundle_fixture::write(fixture.logs() / "engine-20261210-180531-850-1.log",
        "Settings: O:\\Sam\\Show 24\\data\\profiles\\default\\engine\\bbport.ini\n"
        "base O:/Sam/dump/FRONTEND/STATS/ROSTER.DAT\nold D:\\Sam's disc\\FRONTEND\\STATS\\ROSTER.DAT (missing)\n");
    bundle_fixture::write(fixture.root / "bbport.ini", "folder=O:\\Sam\\Show 24\\data\\mods\n");
    auto options = options_for(fixture);
    options.launcher_data = data;
    options.facts.folders = {{"launcher folder", data}, {"install folder", "O:/Sam/Show 24/"}, {"game folder", "O:\\Sam\\dump"}};
    options.settings = {{"settings/bbport.ini", fixture.root / "bbport.ini", {}}};
    const auto result = support::create_bundle(options);
    CHECK(result.success);
    CHECK(zip_entry(result.path, "logs/engine-20261210-180531-850-1.log") ==
        "Settings: O:\\[install folder]\\data\\profiles\\default\\engine\\bbport.ini\n"
        "base O:\\[game folder]/FRONTEND/STATS/ROSTER.DAT\nold D:\\[folder]\\FRONTEND\\STATS\\ROSTER.DAT (missing)\n");
    CHECK(zip_entry(result.path, "settings/bbport.ini") == "folder=O:\\[install folder]\\data\\mods\n");
    for (const auto& name : zip_names(result.path)) CHECK(!has(zip_entry(result.path, name), "Sam"));
}

TEST(log_bundle_readme_says_when_settings_were_left_out)
{
    bundle_fixture fixture;
    bundle_fixture::write(fixture.logs() / "engine-20261210-180531-840-1.log", "engine\n");
    auto options = options_for(fixture);
    const auto result = support::create_bundle(options);
    CHECK(result.success);
    const auto readme = zip_entry(result.path, "README.txt");
    CHECK(has(readme, "Settings files: not included"));
    CHECK(has(readme, "Redaction: home folder, user name and computer name. IPv4 and IPv6 addresses are masked"));
}


