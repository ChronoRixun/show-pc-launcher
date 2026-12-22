#include "std_include.hpp"
#include "test.hpp"
#include "show23/child_process.hpp"
#include <brand.hpp>
#include <utils/finally.hpp>
#include <utils/logger.hpp>
#include <versions/records.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

namespace
{
    namespace fs = std::filesystem;
    using show23::input_paths::handle;

    // Each process owns a static log stream. Start a fresh one in a disposable directory.
    void run_probe(const fs::path& root, std::wstring_view scenario, bool subprocess)
    {
        const auto console = root / "stdout.txt";
        {
            SECURITY_ATTRIBUTES inherited{sizeof(inherited), nullptr, TRUE};
            const handle output(CreateFileW(console.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherited,
                CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
            const handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherited,
                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
            CHECK(output && input);
            std::wstring exe(32768, L'\0');
            const auto length = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
            CHECK(length && length < exe.size());
            exe.resize(length);
            std::vector<std::wstring> args{L"--logger-probe", std::wstring(scenario)};
            if (subprocess) args.emplace_back(L"--" LAUNCHER_BRAND_SUBPROCESS_SWITCH);
            show23::child_process child;
            CHECK(child.start(exe, root, args, input.get(), output.get(), true));
            for (int i = 0; i < 300 && child.running(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
            CHECK(child.exit_code() == DWORD{0});
        }
    }

    std::string read_log(const fs::path& path)
    {
        auto actual = versions::read_record(path);
#ifdef _DEBUG
        // Debug log lines include a source location before the message.
        for (auto at = actual.find("Debug: "); at != actual.npos; at = actual.find("Debug: ", at))
        {
            const auto end = actual.find("\r\n    ", at);
            if (end == actual.npos) break;
            actual.erase(at, end + 6 - at);
        }
#endif
        return actual;
    }

    void check_log(std::wstring_view scenario, bool subprocess, std::string_view expected,
                   std::string_view expected_console)
    {
        const auto root = fs::temp_directory_path() / ("show-pc-logger-" + versions::request_id());
        if (!fs::create_directory(root)) throw std::runtime_error("Could not create log fixture.");
        const auto cleanup = utils::finally([&] { std::error_code ec; fs::remove_all(root, ec); });
        run_probe(root, scenario, subprocess);
        const auto actual = read_log(root / brand::log_file);
        if (actual != expected) std::printf("    log bytes: %zu, expected: %zu\n", actual.size(), expected.size());
        CHECK(actual == expected);
        CHECK(versions::read_record(root / "stdout.txt") == expected_console);
    }
}

int logger_probe(std::wstring_view scenario)
{
    const fs::path log = brand::log_file;
    if (scenario == L"start" || scenario == L"next" || scenario == L"child")
    {
        fs::create_directories(log.parent_path());
        utils::logger::write("{}", scenario == L"start" ? "first" : scenario == L"next" ? "second" : "child");
        return 0;
    }
    if (!fs::create_directories(log.parent_path())) return 2;
    const bool first = scenario == L"first";
    const bool append = scenario == L"append";
    if (!first) std::ofstream(log) << "previous\n";
    if (!first && !append) utils::logger::write("start");
    const auto offset = first ? 0 : static_cast<DWORD>(fs::file_size(log));
    if (scenario == L"retry")
    {
        // Another writer appends. Only the old cursor is locked, so reopening at EOF can succeed.
        std::ofstream(log, std::ios::app) << "other\n";
    }
    {
        const handle blocker(CreateFileW(log.c_str(), GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!blocker || !LockFile(blocker.get(), offset, 0, 1, 0)) return 3;
        utils::logger::write("blocked");
        if (!UnlockFile(blocker.get(), offset, 0, 1, 0)) return 4;
    }
    if (scenario == L"reopen")
    {
        // Both writes were blocked. The next open fails too, but must not reset the append mode.
        const handle deny_write(CreateFileW(log.c_str(), GENERIC_READ, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!deny_write) return 5;
        utils::logger::write("unavailable");
    }
    utils::logger::write("after");
    return 0;
}

TEST(logger_recovers_after_an_empty_first_write)
{
    check_log(L"first", false, "after\r\n", "blocked\r\nafter\r\n");
}

TEST(logger_retries_at_end_without_overwriting_another_writer)
{
    check_log(L"retry", false, "start\r\nother\r\nblocked\r\nafter\r\n", "start\r\nblocked\r\nafter\r\n");
}

TEST(logger_exhausted_retry_preserves_prior_lines_and_recovers)
{
    check_log(L"later", false, "start\r\nafter\r\n", "start\r\nblocked\r\nafter\r\n");
}

TEST(logger_subprocess_recovers_without_truncating_the_parent_log)
{
    check_log(L"append", true, "previous\r\nafter\r\n", "blocked\r\nafter\r\n");
}

TEST(logger_failed_reopen_does_not_reset_append_mode)
{
    check_log(L"reopen", false, "start\r\nafter\r\n", "start\r\nblocked\r\nunavailable\r\nafter\r\n");
}

TEST(logger_rotates_once_per_parent_start_and_the_child_only_appends)
{
    const auto root = fs::temp_directory_path() / ("show-pc-logger-" + versions::request_id());
    CHECK(fs::create_directory(root));
    const auto cleanup = utils::finally([&] { std::error_code ec; fs::remove_all(root, ec); });
    const auto current = root / brand::log_file;
    const auto previous = current.parent_path() / "show-pc.previous.log";
    fs::create_directories(current.parent_path());
    std::ofstream(previous) << "older\n";
    std::ofstream(current) << "old\n";
    run_probe(root, L"start", false);
    CHECK(read_log(previous) == "old\r\n");
    run_probe(root, L"next", false);
    CHECK(read_log(previous) == "first\r\n");
    run_probe(root, L"child", true);
    CHECK(read_log(current) == "second\r\nchild\r\n");
    CHECK(read_log(previous) == "first\r\n");
}

TEST(logger_failed_rotation_appends_without_losing_old_lines)
{
    const auto root = fs::temp_directory_path() / ("show-pc-logger-" + versions::request_id());
    CHECK(fs::create_directory(root));
    const auto cleanup = utils::finally([&] { std::error_code ec; fs::remove_all(root, ec); });
    const auto current = root / brand::log_file;
    const auto previous = current.parent_path() / "show-pc.previous.log";
    fs::create_directories(previous); // A directory cannot be replaced by the current log.
    std::ofstream(current) << "old\n";
    run_probe(root, L"next", false);
    CHECK(read_log(current) == "old\r\nsecond\r\n");
    CHECK(fs::is_directory(previous));
}
