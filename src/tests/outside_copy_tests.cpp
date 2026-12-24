#include "std_include.hpp"
#include "test.hpp"

#include "outside/ps3_copy.hpp"

#include <Windows.h>

#include <cwchar>
#include <fstream>
#include <map>

// The check of a player's PS3 copy (docs/outside-games.md) against made-up folders. The executables
// here are headers with zeros behind them; nothing in them comes from a game.
namespace
{
    namespace fs = std::filesystem;

    constexpr outside::copy_reference reference{"TEST00016", "01.00", {0x20040, {{{0x10000, 0x300, 0x300}, {0x20000, 0x100, 0x900}}}}};

    std::string number(std::uint64_t value, const std::size_t width, const bool big)
    {
        std::string text(width, '\0');
        for (std::size_t i = 0; i < width; ++i, value >>= 8) text[big ? width - 1 - i : i] = static_cast<char>(value & 0xff);
        return text;
    }

    std::string sfo(const std::vector<std::pair<std::string, std::string>>& fields)
    {
        std::string table, keys, data;
        for (const auto& [name, value] : fields)
        {
            table += number(keys.size(), 2, false) + number(0x0204, 2, false) + number(value.size() + 1, 4, false) +
                number(value.size() + 1, 4, false) + number(data.size(), 4, false);
            keys += name + '\0';
            data += value + '\0';
        }
        const auto start = 20 + table.size();
        return std::string("\0PSF", 4) + number(0x0101, 4, false) + number(start, 4, false) + number(start + keys.size(), 4, false) +
            number(fields.size(), 4, false) + table + keys + data;
    }

    std::string elf(const outside::elf_layout& layout, const std::uint64_t machine = 21, const bool big = true)
    {
        std::string text("\x7f" "ELF\x02", 5);
        text += big ? '\x02' : '\x01';
        text += std::string(10, '\0') + number(2, 2, true) + number(machine, 2, true) + number(1, 4, true) + number(layout.entry, 8, true) +
            number(64, 8, true) + number(0, 8, true) + number(0, 4, true) + number(64, 2, true) + number(56, 2, true) + number(4, 2, true) +
            std::string(6, '\0');
        std::uint64_t offset = 0x200;
        const auto part = [&](const std::uint64_t type, const outside::elf_segment& segment)
        {
            text += number(type, 4, true) + number(0, 4, true) + number(offset, 8, true) + number(segment.address, 8, true) +
                number(segment.address, 8, true) + number(segment.file_size, 8, true) + number(segment.memory_size, 8, true) + number(1, 8, true);
        };
        for (const auto& segment : layout.segments)
        {
            part(1, segment);
            offset += segment.file_size;
        }
        part(1, {0, 0, 0}); // an empty loaded part, as PS3 executables have
        part(7, {0x20000, 0, 0x10});
        text.resize(static_cast<std::size_t>(offset), '\0');
        return text;
    }

    struct copy
    {
        fs::path root = fs::temp_directory_path() / std::format("outside-copy-{}-{}", GetCurrentProcessId(), GetTickCount64());
        fs::path game = root / "PS3_GAME";

        copy()
        {
            fs::remove_all(root);
            fs::create_directories(game / "USRDIR");
            write(game / "PARAM.SFO", sfo({{"APP_VER", "01.00"}, {"TITLE", "Fixture"}, {"TITLE_ID", "TEST00016"}, {"VERSION", "01.00"}}));
            write(game / "USRDIR" / "SPECIALWAD.SDAT", "x");
            write(game / "USRDIR" / "SPECIALWADHDR.SDAT", "x");
            write(game / "USRDIR" / "EBOOT.ELF", elf(reference.executable));
        }
        ~copy() { std::error_code error; fs::remove_all(root, error); }

        static void write(const fs::path& path, const std::string& text)
        {
            std::ofstream(path, std::ios::binary).write(text.data(), static_cast<std::streamsize>(text.size()));
        }

        std::map<std::wstring, std::pair<std::uintmax_t, fs::file_time_type>> contents() const
        {
            std::map<std::wstring, std::pair<std::uintmax_t, fs::file_time_type>> found;
            for (const auto& entry : fs::recursive_directory_iterator(root))
                found[entry.path().native()] = {entry.is_directory() ? 0 : entry.file_size(), entry.last_write_time()};
            return found;
        }

        outside::copy_result check(const fs::path& eboot = {}) const { return outside::check_copy(root, eboot, reference); }
    };
}

TEST(outside_copy_accepts_the_right_folder_and_changes_nothing)
{
    const copy player;
    const auto before = player.contents();
    const auto found = player.check();
    CHECK(found.problem.empty() && fs::equivalent(found.folder, player.root) && fs::equivalent(found.eboot, player.game / "USRDIR" / "EBOOT.ELF"));
    // PS3_GAME itself is fine as well, and so is an executable kept somewhere else.
    const auto inner = outside::check_copy(player.game, {}, reference);
    CHECK(inner.problem.empty() && fs::equivalent(inner.folder, player.root));
    copy::write(player.root / "own.elf", elf(reference.executable));
    fs::remove(player.root / "own.elf.bak");
    CHECK(player.check(player.root / "own.elf").problem.empty());
    fs::remove(player.root / "own.elf");
    auto after = player.contents();
    CHECK(before.size() == after.size() && std::ranges::equal(before, after, {}, [](const auto& e) { return e.second.first; },
                                                            [](const auto& e) { return e.second.first; }));
}

TEST(outside_copy_names_another_game_or_version)
{
    const copy player;
    const auto with = [&](const std::vector<std::pair<std::string, std::string>>& fields)
    {
        copy::write(player.game / "PARAM.SFO", sfo(fields));
        return player.check();
    };
    auto found = with({{"APP_VER", "01.00"}, {"TITLE_ID", "TEST00015"}, {"VERSION", "01.00"}});
    CHECK(found.problem == "otherGame" && found.found == "TEST00015");
    found = with({{"APP_VER", "01.10"}, {"TITLE_ID", "TEST00016"}, {"VERSION", "01.00"}});
    CHECK(found.problem == "otherVersion" && found.found == "01.10");
    CHECK(with({{"TITLE_ID", "TEST00016"}, {"VERSION", "01.00"}}).problem.empty());
    CHECK(with({{"APP_VER", "01.00"}, {"TITLE_ID", "TEST00016"}}).problem.empty());
    CHECK(with({{"TITLE_ID", "TEST00016"}}).problem == "damaged");
    CHECK(with({{"TITLE_ID", "TEST00016"}, {"TITLE_ID", "TEST00016"}, {"VERSION", "01.00"}}).problem == "damaged");
    copy::write(player.game / "PARAM.SFO", "not an info file");
    CHECK(player.check().problem == "damaged");
}

TEST(outside_copy_names_what_is_missing)
{
    const copy player;
    CHECK(outside::check_copy(player.root / "nowhere", {}, reference).problem == "folder");
    CHECK(outside::check_copy({}, {}, reference).problem == "folder");
    CHECK(outside::check_copy(player.game / "USRDIR", {}, reference).problem == "noGame");
    fs::remove(player.game / "USRDIR" / "SPECIALWADHDR.SDAT");
    CHECK(player.check().problem == "incomplete" && player.check().found == "SPECIALWADHDR.SDAT");
    copy::write(player.game / "USRDIR" / "SPECIALWADHDR.SDAT", "x");
    fs::remove(player.game / "USRDIR" / "EBOOT.ELF");
    CHECK(player.check().problem == "eboot");
    fs::remove(player.game / "PARAM.SFO");
    CHECK(player.check().problem == "noGame");
}

TEST(outside_copy_tells_disc_images_apart_and_takes_none)
{
    const copy player;
    copy::write(player.root / "plain.iso", std::string(4096, '\0'));
    copy::write(player.root / "locked.iso", number(3, 4, true) + std::string(4092, '\0'));
    CHECK(outside::check_copy(player.root / "plain.iso", {}, reference).problem == "image");
    CHECK(outside::check_copy(player.root / "locked.iso", {}, reference).problem == "encryptedImage");
}

TEST(outside_copy_checks_the_executable)
{
    const copy player;
    const auto with = [&](const std::string& bytes)
    {
        copy::write(player.root / "test.elf", bytes);
        return player.check(player.root / "test.elf").problem;
    };
    CHECK(with(elf(reference.executable)).empty());
    CHECK(with(std::string("SCE\0", 4) + std::string(4096, '\0')) == "ebootEncrypted");
    CHECK(with("") == "ebootFormat");
    CHECK(with("MZ") == "ebootFormat");
    CHECK(with(elf(reference.executable, 62)) == "ebootFormat");        // another processor
    CHECK(with(elf(reference.executable, 21, false)) == "ebootFormat"); // another byte order
    CHECK(with(elf(reference.executable).substr(0, 0x280)) == "ebootFormat"); // cut off
    auto updated = reference.executable;
    updated.segments[0].file_size += 0x10;
    updated.segments[0].memory_size += 0x10;
    CHECK(with(elf(updated)) == "ebootOther");
    updated = reference.executable;
    updated.entry += 8;
    CHECK(with(elf(updated)) == "ebootOther");
}

TEST(outside_paths_must_reach_the_program_unchanged)
{
    CHECK(outside::passable_path(L"D:\\Games\\MLB The Show 16 (USA)"));
    CHECK(!outside::passable_path({}));
    CHECK(!outside::passable_path(L"D:\\" + std::wstring(200, L'a')));
    // The launcher runs with UTF-8, which holds every name; the author's program gets the system's code page.
    const std::wstring western(L"D:\\Juegos \u00e9\u00f1"), cyrillic(L"D:\\\u0418\u0433\u0440\u044b"), korean(L"D:\\\uac8c\uc784");
    CHECK(outside::passable_path(western, 1252) && !outside::passable_path(cyrillic, 1252) && !outside::passable_path(korean, 1252));
    CHECK(outside::passable_path(cyrillic, 1251) && !outside::passable_path(western, 1251));
    CHECK(outside::passable_path(korean, 949) && !outside::passable_path(korean, 932));
    CHECK(outside::passable_path(cyrillic, CP_UTF8) && outside::passable_path(korean, CP_UTF8));
    // Similar characters aren't the same: 1252 would turn this one into a plain "A".
    CHECK(!outside::passable_path(L"D:\\\u0100", 1252));
    // Japanese: the second byte of this character is the byte of a backslash.
    CHECK(outside::passable_path(L"D:\\\u91ce", 932) && !outside::passable_path(L"D:\\\u8868", 932));
    // Longer in bytes than in characters.
    CHECK(!outside::passable_path(L"D:\\" + std::wstring(100, L'\uac8c'), 949));
    const auto page = outside::system_code_page();
    CHECK(page && IsValidCodePage(page));
}
