#include "std_include.hpp"
#include "test.hpp"
#include "show23/shortcuts.hpp"

#include <Windows.h>
#include <fstream>

TEST(shortcut_startup_creates_only_absent_or_broken_links)
{
    namespace fs = std::filesystem;
    const auto root = fs::absolute("build") / ("shortcut-fixture-" + std::to_string(GetCurrentProcessId()) +
        "-" + std::to_string(GetTickCount64()));
    fs::create_directories(root);
    const auto link = root / "launcher.lnk";
    const auto here = root / "current.exe";
    const auto other = root / "other.exe";
    auto target = here;
    unsigned reads{};
    const auto read_target = [&](const fs::path& path)
    {
        CHECK(path == link);
        ++reads;
        return target;
    };
    const auto needs_update = [&](bool explicit_choice = false)
    {
        return show23::should_write_shortcut(link, explicit_choice, read_target);
    };

    CHECK(needs_update());
    CHECK(reads == 0);
    std::ofstream(here).put('1');
    std::ofstream(other).put('2');
    std::ofstream(link).put('3');
    CHECK(!needs_update());
    target = other;
    CHECK(!needs_update());
    CHECK(needs_update(true));
    CHECK(reads == 2);
    fs::remove(other);
    CHECK(needs_update());
    target.clear();
    CHECK(!needs_update());
    target = "unresolved.exe";
    CHECK(!needs_update());
    fs::remove(link);
    fs::create_directory(link);
    CHECK(!needs_update());
    CHECK(!needs_update(true));

    std::error_code ignored;
    fs::remove_all(root, ignored);
}

TEST(shortcut_deleted_by_the_player_is_not_recreated_at_startup)
{
    namespace fs = std::filesystem;
    const auto root = fs::absolute("build") / ("shortcut-deleted-" + std::to_string(GetCurrentProcessId()) +
        "-" + std::to_string(GetTickCount64()));
    fs::create_directories(root);
    const auto link = root / "launcher.lnk";
    const auto here = root / "current.exe";
    std::ofstream(here).put('1');
    const auto read_target = [&](const fs::path&) { return here; };

    // Never created here: startup creates it once.
    CHECK(show23::should_write_shortcut(link, false, read_target, false));
    // Created before and now missing: the player deleted it, so startup leaves it alone.
    CHECK(!show23::should_write_shortcut(link, false, read_target, true));
    // "Use this copy for shortcuts" still writes it.
    CHECK(show23::should_write_shortcut(link, true, read_target, true));
    // A shortcut that is still there but points at a launcher that is gone is still repaired.
    std::ofstream(link).put('3');
    const auto gone = [&](const fs::path&) { return root / "moved.exe"; };
    CHECK(show23::should_write_shortcut(link, false, gone, true));
    CHECK(!show23::should_write_shortcut(link, false, read_target, true));

    std::error_code ignored;
    fs::remove_all(root, ignored);
}
