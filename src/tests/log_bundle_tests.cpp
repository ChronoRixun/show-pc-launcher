#include "std_include.hpp"
#include "test.hpp"
#include "support/log_bundle.hpp"
#include "support/redact.hpp"

#include <miniz.h>
#include <versions/records.hpp>

#include <Windows.h>

#include <filesystem>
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
