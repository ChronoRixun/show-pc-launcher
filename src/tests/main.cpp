#include "std_include.hpp"
#include "m4_runtime_proof.hpp"
#include "test.hpp"
#include "check_inputs_cli.hpp"
#include "package_setup_tests.hpp"
#include "play_session_tests.hpp"
#include "outside_play_tests.hpp"
#include "versions_tests.hpp"
#include <versions/records.hpp>
#include "show23/card_import.hpp"
#include "updater/part_store.hpp"
#include <utils/flags.hpp>
#include <utils/properties.hpp>
#include <utils/property_keys.hpp>
#include <utils/string.hpp>
#include <utils/test_instance.hpp>
#include "version.hpp"
#include "tools/archive.hpp"

#include <atomic>
#include <Windows.h>

#include <cstdio>

namespace tests
{
    namespace
    {
        int failures = 0;
    }

    std::vector<test_case>& registry()
    {
        static std::vector<test_case> cases;
        return cases;
    }

    void check(const bool ok, const char* expression, const char* file, const int line)
    {
        if (!ok)
        {
            ++failures;
            std::printf("    FAIL  %s (%s:%d)\n", expression, file, line);
        }
    }
}

namespace
{
    std::atomic_bool import_canceled{};
    BOOL WINAPI stop_import(DWORD event)
    {
        if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT) return FALSE;
        import_canceled = true;
        return TRUE;
    }

    int card_import_cli(std::span<wchar_t*> args)
    {
        if (args.size() != 3 || std::wstring_view(args[1]) != L"--install" || !*args[2])
        {
            std::fputs("Usage: show-pc-tests.exe --import-cards --install <install>\n", stderr);
            return 1;
        }

        if (utils::flags::has_flag("offline") || utils::properties::load(property_keys::OFFLINE_MODE) == "true")
        {
            std::fputs("Turn off Offline mode to import special cards.\n", stderr);
            return 1;
        }
        try
        {
            const show23::fs::path install = args[2];
            const auto runtime = parts::read_runtime(install);
            std::string message;
            const auto version = release_channel::launcher_build(GIT_DESCRIBE, GIT_TAG, VERSION_PRODUCT).version;
            if (!parts::verify_card_import_runtime(runtime, version, message))
            {
                std::fprintf(stderr, "%s\n", message.c_str());
                return 1;
            }
            if (!SetConsoleCtrlHandler(stop_import, TRUE))
            {
                std::fputs("Could not register the cancel handler.\n", stderr);
                return 1;
            }
            const auto result = show23::import_cards(install, parts::component_folder(runtime, parts::id::server),
                [] { return import_canceled.load(); }, [](const show23::card_progress& progress)
                {
                    if (progress.done) std::printf("import: done %u cards\n", progress.cards);
                    else if (progress.counted) std::printf("import: pictures %u/%u\n", progress.pictures, progress.picture_total);
                    else std::printf("import: page %u/%u\n", progress.page, progress.total);
                    std::fflush(stdout);
                });
            SetConsoleCtrlHandler(stop_import, FALSE);
            const auto log = utils::string::path_to_utf8(result.log);
            if (!log.empty()) std::fprintf(stderr, "Import log: %s\n", log.c_str());
            const std::string_view outcome = result.status;
            if (outcome == "complete") return 0;
            if (outcome == "network")
            {
                std::fputs("Network failure. Try again; finished pages and pictures are kept.\n", stderr);
                return 2;
            }
            std::fprintf(stderr, "Import stopped: %s\n", result.status);
        }
        catch (const std::exception& ex) { std::fprintf(stderr, "Import failed: %s\n", ex.what()); }
        return 1;
    }
}

std::optional<int> fake_bootstrap_job_child(std::span<wchar_t*> args);
std::optional<int> fake_card_importer(std::span<wchar_t*> args);
std::optional<int> career_child(std::span<wchar_t*> args);
int logger_probe(std::wstring_view scenario);
void configure_properties_fixture();
int write_properties_fixture(std::wstring_view writer);
bool run_properties_fixture(const std::filesystem::path& image, const char* test);

int wmain(const int argc, wchar_t** argv)
{
    const bool properties_fixture = argc == 3 && std::wstring_view(argv[1]) == L"--properties-fixture";
    if (properties_fixture)
    {
        configure_properties_fixture();
        const std::wstring_view action = argv[2];
        if (action == L"first" || action == L"second") return write_properties_fixture(action);
        if (!action.starts_with(L"properties_")) return 2;
    }
    if (argc > 1 && std::wstring_view(argv[1]).starts_with(L"--game=")) return outside_program(argc, argv);
    // Also behind "-c", as the launcher's own reader of a disc image starts.
    for (int i = 1; i < argc && i < 3; ++i)
        if (std::wstring_view(argv[i]).starts_with(L"--outside-server=")) return outside_server_program(argc, argv);
    if (argc >= 3 && std::wstring_view(argv[1]) == L"--logger-probe") return logger_probe(argv[2]);
    if (argc == 4 && std::wstring_view(argv[1]) == L"--open-zip")
    {
        archive::zip_limits limits;
        const auto count = std::wcstoul(argv[2], nullptr, 10);
        if (!count || count > UINT32_MAX) return 2;
        limits.entries = static_cast<mz_uint>(count);
        archive::zip_reader zip;
        const auto result = zip.open(argv[3], limits);
        std::printf("open=%d entries=%u limit=%u metadata_budget=%llu\n", static_cast<int>(result),
            zip.count(), limits.entries, static_cast<unsigned long long>(limits.metadata_bytes));
        return result == archive::zip_open::success ? 0 : 1;
    }
    // Prints the named environment variables as the child of a test saw them.
    if (argc >= 3 && std::wstring_view(argv[1]) == L"--print-environment")
    {
        for (int i = 2; i < argc; ++i)
        {
            std::wstring value(32767, L'\0');
            const auto length = GetEnvironmentVariableW(argv[i], value.data(), static_cast<DWORD>(value.size()));
            value.resize(length < value.size() ? length : 0);
            std::printf("%s=%s|", utils::string::convert(argv[i]).c_str(),
                length ? utils::string::convert(value).c_str() : "<unset>");
        }
        return 0;
    }
    // Unpacks a ZIP into a new folder with every local-header and read-bound check.
    if (argc == 5 && std::wstring_view(argv[1]) == L"--extract-zip")
    {
        archive::zip_limits limits;
        const auto count = std::wcstoul(argv[2], nullptr, 10);
        if (!count || count > UINT32_MAX) return 2;
        limits.entries = static_cast<mz_uint>(count);
        const auto error = archive::extract_zip(argv[3], argv[4], limits, "probe ZIP");
        std::printf("extract=%s\n", error.empty() ? "ok" : error.c_str());
        return error.empty() ? 0 : 1;
    }
    const bool filtered = properties_fixture || (argc == 3 && std::wstring_view(argv[1]) == L"--filter");
    const auto filter = filtered ? utils::string::convert(std::wstring(argv[2])) : std::string{};
    if (argc > 1 && std::wstring_view(argv[1]) == L"--m4-runtime-proof") return m4_runtime_proof(argc, argv);
    const auto args = std::span(argv, static_cast<std::size_t>(argc));
    if (argc == 3 && std::wstring_view(argv[1]) == L"--verify-version-folder")
    {
        const auto result = versions::verify(argv[2], versions::check_mode::full);
        if (!result) std::fprintf(stderr, "Version verification failed: %s\n", result.bad_file.c_str());
        else std::printf("Verified version: %s\n", result.fingerprint.c_str());
        return result ? 0 : 1;
    }
    if (const auto fake = fake_bootstrap_child(args)) return *fake;
    if (const auto fake = fake_bootstrap_job_child(args)) return *fake;
    if (const auto fake = fake_play_child(args)) return *fake;
    if (const auto fake = fake_card_importer(args)) return *fake;
    if (const auto result = career_child(args)) return *result;
    if (const auto fake = fake_unpacker(args)) return *fake;
    if (argc > 1 && std::wstring_view(argv[1]) == L"--import-cards") return card_import_cli(args.subspan(1));
    if (argc > 1 && !filtered) return run_check_inputs_cli(args.subspan(1));
    // The tests take the games' activity, setup and settings locks; under their real names they would
    // refuse Play, Setup or card import in a launcher running on the same PC. The modes above work on
    // real installs and keep the real names.
    if (!properties_fixture)
        utils::test_instance::process_object_suffix() = "-native-tests-" + std::to_string(GetCurrentProcessId());
    auto failed_tests = 0;
    unsigned run_tests = 0;
    for (const auto& test : tests::registry())
    {
        if (filtered && std::string_view(test.name).find(filter) == std::string_view::npos) continue;
        ++run_tests;
        const auto before = tests::failures;
        if (!properties_fixture && std::string_view(test.name).starts_with("properties_"))
            CHECK(run_properties_fixture(std::filesystem::absolute(argv[0]), test.name));
        else
            test.body();
        const auto ok = tests::failures == before;
        failed_tests += !ok;
        std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", test.name);
        std::fflush(stdout);
    }
    std::printf("%u tests, %d failed\n", run_tests, failed_tests);
    return !run_tests || failed_tests ? 1 : 0;
}
