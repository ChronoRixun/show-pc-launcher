#include "std_include.hpp"
#include <Windows.h>

#include "test.hpp"
#include "test_hooks/test_env.hpp"

#include <fstream>
#include <iterator>
#include <stdexcept>

namespace
{
    std::filesystem::path sibling(const wchar_t* name)
    {
        wchar_t path[MAX_PATH]{};
        if (!GetModuleFileNameW(nullptr, path, MAX_PATH)) throw std::runtime_error("Could not locate the test executable");
        return std::filesystem::path(path).parent_path() / name;
    }

    // Whether an executable carries the test-hooks marker that the release packager refuses.
    bool carries_marker(const std::filesystem::path& exe)
    {
        std::ifstream stream(exe, std::ios::binary);
        const std::string image{std::istreambuf_iterator<char>(stream), {}};
        const std::string marker = "LAUNCHER_TEST_HOOKS_BUILD";
        std::string wide;
        for (const auto ch : marker) wide += {ch, '\0'};
        return image.find(marker) != image.npos || image.find(wide) != image.npos;
    }
}

TEST(test_hooks_are_compiled_only_with_their_flag)
{
#ifdef LAUNCHER_BUILD_TEST_HOOKS
    CHECK(test_hooks::compiled);
#else
    CHECK(!test_hooks::compiled);
#endif
    // The launcher built beside these tests carries the marker exactly when the flag was set.
    const auto launcher = sibling(L"show-pc.exe");
    if (std::filesystem::exists(launcher)) CHECK(carries_marker(launcher) == test_hooks::compiled);
}

#ifdef LAUNCHER_BUILD_TEST_HOOKS
namespace
{
    struct env_file
    {
        std::filesystem::path path;
        explicit env_file(std::string_view text, std::string_view name = "test env.txt")
        {
            static unsigned serial{};
            const auto folder = std::filesystem::current_path() / "build" /
                ("test-env " + std::to_string(GetCurrentProcessId()) + " " + std::to_string(++serial));
            std::filesystem::create_directories(folder);
            path = folder / name;
            std::ofstream(path, std::ios::binary).write(text.data(), static_cast<std::streamsize>(text.size()));
        }
        ~env_file()
        {
            std::error_code ignored;
            std::filesystem::remove_all(path.parent_path(), ignored);
        }
    };

    std::string refusal(const std::vector<std::wstring>& arguments, bool test_instance)
    {
        try { test_hooks::load(arguments, test_instance); }
        catch (const std::runtime_error& error) { return error.what(); }
        return {};
    }
}

TEST(test_hooks_parse_allowlisted_engine_lines)
{
    const auto good = test_hooks::parse("\xEF\xBB\xBF" "BB_AUDIO=none\r\nBB_PAD_FILE=C:\\mlb\\pad script.txt\n\n"
                                        "BB_WINDOW_SIZE=1280x720\nBB_IME_TEXT=Caf\xC3\xA9\n");
    CHECK(good.error.empty() && good.entries.size() == 4);
    const std::pair<std::string, std::string> audio{"BB_AUDIO", "none"};
    CHECK(good.entries.size() == 4 && good.entries[0] == audio &&
          good.entries[1].second == "C:\\mlb\\pad script.txt" && good.entries[3].second == "Caf\xC3\xA9");
    for (const auto name : test_hooks::engine_allowlist)
        CHECK(test_hooks::parse(std::string(name) + "=1\n").entries.size() == 1);
    CHECK(test_hooks::parse("").error.empty() && test_hooks::parse("").entries.empty());
    for (const auto* text : {
        "BB_AUDIO\n",                          // no '='
        "SHOW24_PVP_DD_RANKED=1\n",            // server variables never
        "SHOW24_LAN_AUDIT=1\n",
        "BB_LOCAL_ACCOUNT_ID=5\n",             // engine, but not on the list
        "BB_USER_NAME=Other\n",
        "bb_audio=none\n",                     // exact spelling
        " BB_AUDIO=none\n",
        "BB_AUDIO=none\nBB_AUDIO=none\n",      // twice
        "BB_AUDIO=\n",                         // empty value
        "BB_AUDIO=no\tne\n",                   // control character
        "BB_AUDIO=\x7f\n",
        "BB_AUDIO=\xC3\x28\n",                 // not UTF-8
    })
        CHECK(!test_hooks::parse(text).error.empty() && test_hooks::parse(text).entries.empty());
    CHECK(!test_hooks::parse("BB_AUDIO=" + std::string(1025, 'a') + "\n").error.empty());
    CHECK(test_hooks::parse("BB_AUDIO=" + std::string(1024, 'a') + "\n").error.empty());
    CHECK(!test_hooks::parse(std::string(4097, '\n')).error.empty());
    CHECK(test_hooks::parse("SHOW24_PVP_DD_RANKED=1\n").error.find("not an allowed engine variable") != std::string::npos);
}

TEST(test_hooks_load_only_in_a_test_instance_and_from_a_regular_file)
{
    const env_file file("BB_AUDIO=none\nBB_LOG_BUFFER=1\n");
    const auto path = file.path.native();
    // No request: nothing, anywhere.
    CHECK(refusal({L"-portable"}, false).empty() && test_hooks::engine_variables().empty());
    // Outside a test instance the request is refused, even with a good file.
    CHECK(refusal({L"--test-env", path}, false).find("-portable -test-instance") != std::string::npos);
    CHECK(test_hooks::engine_variables().empty());
    // In a test instance it is accepted, and only the names go to the log.
    CHECK(refusal({L"-portable", L"-test-instance", L"rehearsal", L"--test-env", path}, true).empty());
    const auto& merged = test_hooks::engine_variables();
    const show23::environment_entry audio{L"BB_AUDIO", L"none"}, buffer{L"BB_LOG_BUFFER", L"1"};
    CHECK(merged.size() == 2 && merged[0] == audio && merged[1] == buffer);
    CHECK(test_hooks::names() == "BB_AUDIO, BB_LOG_BUFFER");
    // Refusals replace what an earlier request accepted.
    CHECK(!refusal({L"--test-env"}, true).empty() && test_hooks::engine_variables().empty());
    CHECK(!refusal({L"--test-env", path, L"--test-env", path}, true).empty());
    CHECK(!refusal({L"--test-env", L"-portable"}, true).empty());
    CHECK(!refusal({L"--test-env", (file.path.parent_path() / "missing.txt").native()}, true).empty());
    CHECK(!refusal({L"--test-env", file.path.parent_path().native()}, true).empty());
    const env_file large(std::string(4097, 'A'));
    CHECK(refusal({L"--test-env", large.path.native()}, true).find("4 KiB") != std::string::npos);
    const env_file server("SHOW24_PVP_SERVICE=127.0.0.1:1\n");
    CHECK(refusal({L"--test-env", server.path.native()}, true).find("SHOW24_PVP_SERVICE") != std::string::npos);
    CHECK(test_hooks::engine_variables().empty());
}
#endif
