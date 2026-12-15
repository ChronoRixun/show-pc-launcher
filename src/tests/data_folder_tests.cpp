#include "std_include.hpp"
#include "test.hpp"

#include <utils/io.hpp>
#include <utils/nt.hpp>

#include <Windows.h>

namespace
{
    namespace fs = std::filesystem;

    fs::path scratch_folder()
    {
        static unsigned serial{};
        return fs::current_path() / "build" / ("data folder fixture " + std::to_string(GetCurrentProcessId()) +
            " " + std::to_string(GetTickCount64()) + " " + std::to_string(++serial));
    }
}

TEST(folder_is_writable_accepts_a_missing_folder_it_can_create)
{
    const auto root = scratch_folder();
    const auto folder = root / "user";
    CHECK(!fs::exists(folder));

    CHECK(utils::io::folder_is_writable(folder));
    CHECK(fs::is_directory(folder));
    // The check leaves nothing behind.
    CHECK(utils::io::list_files(folder).empty());

    std::error_code error;
    fs::remove_all(root, error);
}

TEST(folder_is_writable_refuses_a_path_under_a_file)
{
    const auto root = scratch_folder();
    std::error_code error;
    fs::create_directories(root, error);
    const auto file = root / "not a folder";
    CHECK(utils::io::write_file(file, "show-pc"));

    CHECK(!utils::io::folder_is_writable(file / "user"));
    CHECK(utils::io::file_exists(file));

    fs::remove_all(root, error);
}

TEST(elevation_helper_follows_the_process_token)
{
    // The launcher shows its "running as administrator" notice from this helper. Read the token here
    // as well, so an ordinary shell (where it must say false) and an elevated one are both checked
    // against the same answer.
    HANDLE token{};
    const bool opened = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) != FALSE;
    TOKEN_ELEVATION elevation{};
    DWORD size = sizeof(elevation);
    const bool queried = opened &&
        GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size) != FALSE;
    if (token) CloseHandle(token);

    if (queried) CHECK(utils::nt::is_elevated() == (elevation.TokenIsElevated != 0));
}
