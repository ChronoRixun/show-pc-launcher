#include "std_include.hpp"
#include "test.hpp"

#include "outside/ps3_copy.hpp"

#include <Windows.h>

#include <cwchar>
#include <fstream>
#include <map>
#include <set>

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
            write(game / "USRDIR" / "MLBPS3_GD.WAD", "x");
            write(game / "USRDIR" / "MLBPS3_EXT.WAD", "x");
            write(game / "USRDIR" / "EBOOT.ELF", elf(reference.executable));
            write(root / "EBOOT.ELF", elf(reference.executable)); // beside the images
        }
        ~copy() { std::error_code error; fs::remove_all(root, error); }

        static void write(const fs::path& path, const std::string& text)
        {
            std::ofstream(path, std::ios::binary).write(text.data(), static_cast<std::streamsize>(text.size()));
        }

        std::map<std::wstring, std::pair<std::uintmax_t, fs::file_time_type>> contents() const
        {
            std::map<std::wstring, std::pair<std::uintmax_t, fs::file_time_type>> found;
            // The date comes from the file or folder itself. A folder's date in the listing above it can be an old
            // one: Windows only brings it up to date when somebody opens the folder, and that looked like a change.
            for (const auto& entry : fs::recursive_directory_iterator(root))
                found[entry.path().native()] = {entry.is_directory() ? 0 : entry.file_size(), fs::last_write_time(entry.path())};
            return found;
        }

        outside::copy_result check(const fs::path& eboot = {}) const { return outside::check_copy(root, eboot, reference); }
    };

    // A made-up disc image with the structure of a PS3 disc and no content of one: short names, long names
    // (Joliet) unless switched off, and the first large file in two parts.
    struct made_image
    {
        std::vector<std::pair<std::string, std::string>> fields{{"APP_VER", "01.00"}, {"TITLE_ID", "TEST00016"}, {"VERSION", "01.00"}};
        std::vector<std::string> left_out;
        bool long_names{true}, lower_case{};
        // The files' first bytes are the ones real discs have.
        bool real_starts{};
        // Files behind the ones the check asks for: in the game's folder, and in a folder of its own beside it.
        std::string last_game_file, update_file;

        static constexpr std::size_t sector = 2048;

        std::string build() const
        {
            struct file { std::string name; std::string text; std::size_t at{}; bool more{}; };
            std::vector<file> top{{"PARAM.SFO", sfo(fields)}};
            std::vector<file> inner{{"SPECIALWAD.SDAT", "archive"}, {"SPECIALWADHDR.SDAT", "table"}, {"MLBPS3_GD.WAD", std::string(3 * sector, 'g'), 0, true},
                                    {"MLBPS3_GD.WAD", std::string(700, 'G')}, {"MLBPS3_EXT.WAD", std::string(5000, 'e')}};
            if (!last_game_file.empty()) inner.push_back({"SOUNDS.BIN", last_game_file});
            std::vector<file> update{{"PS3UPDAT.PUP", update_file}};
            if (real_starts) inner[0].text = std::string("NPD\0", 4) + "archive";
            for (auto* list : {&top, &inner})
                std::erase_if(*list, [&](const file& entry) { return std::ranges::find(left_out, entry.name) != left_out.end(); });
            std::string disc(40 * sector, '\0');
            for (auto* list : {&top, &inner, &update})
                for (auto& entry : *list)
                {
                    entry.at = disc.size() / sector;
                    disc += entry.text;
                    disc.resize((disc.size() + sector - 1) / sector * sector, '\0');
                }
            const auto both = [](const std::uint64_t value) { return number(value, 4, false) + number(value, 4, true); };
            const auto record = [&](std::string name, const std::size_t at, const std::size_t size, const int flags, const bool wide)
            {
                if (lower_case) for (auto& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (name.size() > 1 && !(flags & 2)) name += ";1";
                if (wide && name.size() > 1)
                {
                    std::string text;
                    for (const auto c : name) text += std::string(1, '\0') + c;
                    name = text;
                }
                std::string text = std::string(1, '\0') + both(at) + both(size) + std::string(7, '\0') + static_cast<char>(flags) + std::string(2, '\0') +
                    number(1, 2, false) + number(1, 2, true) + static_cast<char>(name.size()) + name;
                if (text.size() % 2 == 0) text += '\0';
                return static_cast<char>(text.size() + 1) + text;
            };
            const auto put = [&](const std::size_t at, const std::string& text) { disc.replace(at * sector, text.size(), text); };
            // The folders with short names are at 20 to 22, the ones with long names at 24 to 26.
            for (const bool wide : {false, true})
            {
                const std::size_t root = wide ? 24 : 20, game = root + 1, data = root + 2;
                const auto dots = [&](const std::size_t self, const std::size_t parent)
                {
                    return record(std::string(1, '\0'), self, sector, 2, wide) + record("\1", parent, sector, 2, wide);
                };
                std::string listing = dots(game, root);
                for (const auto& entry : top) listing += record(entry.name, entry.at, entry.text.size(), 0, wide);
                put(root, dots(root, root) + record("PS3_GAME", game, sector, 2, wide) +
                              (update_file.empty() ? "" : record("PS3UPDAT.PUP", update[0].at, update_file.size(), 0, wide)));
                put(game, listing + record("USRDIR", data, sector, 2, wide));
                listing = dots(data, game);
                for (const auto& entry : inner) listing += record(entry.name, entry.at, entry.text.size(), entry.more ? 0x80 : 0, wide);
                put(data, listing);
                if (wide && !long_names) break;
                std::string volume = std::string(1, wide ? '\2' : '\1') + "CD001\1";
                volume.resize(88, '\0');
                if (wide) volume += "%/E";
                volume.resize(156, '\0');
                put(wide ? 17 : 16, volume + record(std::string(1, '\0'), root, sector, 2, false));
            }
            put(long_names ? 18 : 17, "\xff" "CD001\1");
            return disc;
        }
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
    // A copy that stopped early, or a stick that can't hold such large files.
    for (const auto* name : {"MLBPS3_GD.WAD", "MLBPS3_EXT.WAD"})
    {
        copy::write(player.game / "USRDIR" / name, "");
        CHECK(player.check().problem == "incomplete" && player.check().found == name);
        fs::remove(player.game / "USRDIR" / name);
        CHECK(player.check().problem == "incomplete" && player.check().found == name);
        copy::write(player.game / "USRDIR" / name, "x");
    }
    CHECK(player.check().problem.empty());
    fs::remove(player.game / "USRDIR" / "EBOOT.ELF");
    CHECK(player.check().problem == "eboot");
    fs::remove(player.game / "PARAM.SFO");
    CHECK(player.check().problem == "noGame");
}

TEST(outside_copy_accepts_a_plain_disc_image_and_changes_nothing)
{
    const copy player;
    const auto file = player.root / "Example Game (USA).iso";
    for (const bool long_names : {true, false})
        for (const bool lower_case : {false, true})
        {
            copy::write(file, made_image{.long_names = long_names, .lower_case = lower_case}.build());
            const auto before = player.contents();
            const auto found = outside::check_copy(file, {}, reference);
            CHECK(found.problem.empty() && found.image && fs::equivalent(found.folder, file) && fs::equivalent(found.eboot, player.root / "EBOOT.ELF"));
            CHECK(outside::check_copy(file, player.game / "USRDIR" / "EBOOT.ELF", reference).problem.empty());
            CHECK(player.contents() == before);
        }
    CHECK(!player.check().image);
    // The executable stays a file of its own; without it the image alone isn't enough.
    fs::remove(player.root / "EBOOT.ELF");
    CHECK(outside::check_copy(file, {}, reference).problem == "eboot");
}

TEST(outside_copy_names_what_is_wrong_with_a_disc_image)
{
    const copy player;
    const auto file = player.root / "example.iso";
    const auto check = [&](const made_image& image)
    {
        copy::write(file, image.build());
        const auto found = outside::check_copy(file, {}, reference);
        return found.problem + "|" + found.found;
    };
    CHECK(check({}) == "|");
    CHECK(check({.fields = {{"TITLE_ID", "TEST00015"}, {"VERSION", "01.00"}}}) == "otherGame|TEST00015");
    CHECK(check({.fields = {{"APP_VER", "01.10"}, {"TITLE_ID", "TEST00016"}, {"VERSION", "01.00"}}}) == "otherVersion|01.10");
    CHECK(check({.fields = {{"TITLE_ID", "TEST00016"}}}) == "damaged|");
    CHECK(check({.left_out = {"PARAM.SFO"}}) == "noGame|");
    for (const auto* name : {"SPECIALWAD.SDAT", "SPECIALWADHDR.SDAT", "MLBPS3_GD.WAD", "MLBPS3_EXT.WAD"})
        CHECK(check({.left_out = {name}}) == std::string("incomplete|") + name);
}

TEST(outside_copy_refuses_images_it_cannot_use_with_one_answer)
{
    const copy player;
    const auto file = player.root / "example.iso";
    const auto problem = [&](const std::string& bytes)
    {
        copy::write(file, bytes);
        return outside::check_copy(file, {}, reference).problem;
    };
    const auto good = made_image{}.build();
    CHECK(problem(good).empty());
    CHECK(problem(number(3, 4, true) + good.substr(4)) == "image"); // encrypted
    CHECK(problem("") == "image" && problem(std::string(4096, '\0')) == "image" && problem(std::string(200'000, '\0')) == "image");
    CHECK(problem("PK\3\4" + std::string(100'000, 'x')) == "image");
    // Cut off anywhere: the last file isn't whole any more. (The last sector is only filled up with zeros.)
    for (const std::size_t kept : {good.size() - 3 * 2048, good.size() / 2, std::size_t{60'000}, std::size_t{36'000}, std::size_t{34'816}})
        CHECK(problem(good.substr(0, kept)) == "image");
    // Folders that point at themselves or far outside.
    auto circle = good;
    for (const std::size_t folder : {21u, 25u}) circle.replace(folder * 2048, 2048, good.substr((folder - 1) * 2048, 2048));
    CHECK(problem(circle) == "noGame");
    auto outside_of_it = good;
    for (const std::size_t volume : {16u, 17u}) outside_of_it.replace(volume * 2048 + 156 + 2, 4, "\xff\xff\xff\xff");
    CHECK(problem(outside_of_it) == "image");
    auto huge = good;
    for (const std::size_t volume : {16u, 17u}) huge.replace(volume * 2048 + 156 + 10, 4, "\xff\xff\xff\x7f");
    CHECK(problem(huge) == "image");
}

TEST(outside_copy_notices_an_image_cut_off_behind_the_files_it_asks_for)
{
    const copy player;
    const auto file = player.root / "example.iso";
    const auto problem = [&](const std::string& bytes)
    {
        copy::write(file, bytes);
        return outside::check_copy(file, {}, reference).problem;
    };
    const auto good = made_image{.last_game_file = std::string(9000, 's')}.build();
    CHECK(problem(good).empty());
    CHECK(problem(good.substr(0, good.size() - 5 * 2048)) == "image"); // the sounds are gone, everything asked for is there
    CHECK(problem(good.substr(0, good.size() - 2 * 2048)) == "image");
    // The console's own update isn't needed by the game, so an image that was shortened there still fits.
    const auto with_update = made_image{.last_game_file = std::string(9000, 's'), .update_file = std::string(50'000, 'u')}.build();
    CHECK(problem(with_update).empty() && problem(with_update.substr(0, with_update.size() - 40'000)).empty());
}

TEST(outside_copy_says_encrypted_only_when_that_is_certain)
{
    const copy player;
    const auto file = player.root / "example.iso";
    const auto problem = [&](const std::string& bytes)
    {
        copy::write(file, bytes);
        return outside::check_copy(file, {}, reference).problem;
    };
    using areas = std::vector<std::pair<std::uint32_t, std::uint32_t>>;
    const auto with_list = [](std::string disc, const areas& open)
    {
        std::string list = number(open.size(), 4, true) + number(0, 4, true);
        for (const auto& [first, last] : open) list += number(first, 4, true) + number(last, 4, true);
        return disc.replace(0, list.size(), list);
    };
    const auto closed = [](std::string disc, const areas& open, const auto& byte)
    {
        for (std::size_t at = 0; at < disc.size(); ++at)
            if (std::ranges::none_of(open, [&](const auto& area) { return at / 2048 >= area.first && at / 2048 <= area.second; })) disc[at] = byte(at);
        return disc;
    };
    unsigned random = 7;
    const auto noise = [&](std::size_t) { return random = random * 1664525u + 1013904223u, static_cast<char>(random >> 16); };
    for (const bool long_names : {true, false})
    {
        const auto good = made_image{.long_names = long_names, .real_starts = true}.build();
        const auto end = static_cast<std::uint32_t>(good.size() / 2048 - 1);
        // The folders lie in an open area and the files don't, or the folders don't either.
        for (const areas& open : {areas{{0, 27}, {end, end}}, areas{{0, 19}, {end, end}}, areas{{0, 27}, {42, 42}, {end, end}}})
        {
            CHECK(problem(with_list(closed(good, open, noise), open)) == "encryptedImage");
            // The same list, but everything can be read: decrypted, and the authors' reader still takes it for encrypted.
            CHECK(problem(with_list(good, open)) == "image");
            // The same list over an image that was never written completely, or was filled with something else.
            CHECK(problem(with_list(closed(good, open, [](std::size_t) { return '\0'; }), open)) == "image");
            CHECK(problem(with_list(closed(good, open, [](const std::size_t at) { return static_cast<char>('a' + at % 26); }), open)) == "image");
        }
        // Not a list at all: one area, areas in the wrong order, one that starts too late, far too many.
        const areas usual{{0, 27}, {end, end}};
        const auto unreadable = closed(good, usual, noise);
        for (const areas& wrong : {areas{{0, end}}, areas{{0, 27}, {20, end}}, areas{{0, 27}, {end, 30}}, areas{{5, 27}, {end, end}}})
            CHECK(problem(with_list(unreadable, wrong)) == "image");
        CHECK(problem(number(0x7fffffff, 4, true) + unreadable.substr(4)) == "image");
        CHECK(problem(std::string("Rar!") + unreadable.substr(4)) == "image");
        // One readable witness is enough to be uncertain.
        auto mixed = with_list(unreadable, usual);
        const auto archive = good.find(std::string("NPD\0", 4));
        mixed.replace(archive, 2048, good.substr(archive, 2048));
        CHECK(problem(mixed) == "image");
    }
    std::string any(300'000, '\0');
    for (auto& c : any) c = noise(0);
    CHECK(problem(any) == "image" && problem(with_list(any, {{0, 27}, {100, 140}})) == "image"); // no disc structure
}

TEST(outside_copy_survives_any_damage_to_a_disc_image)
{
    // Every byte of the volume descriptors and folders gets other values. Whatever comes out, it has to come
    // back with one of the known answers and never read outside its buffers.
    const copy player;
    const auto file = player.root / "example.iso";
    const auto good = made_image{}.build();
    const std::set<std::string> known{"", "image", "encryptedImage", "noGame", "damaged", "otherGame", "otherVersion", "incomplete"};
    unsigned random = 20261226;
    const auto next = [&] { return random = random * 1664525u + 1013904223u, random >> 8; };
    for (int round = 0; round < 1500; ++round)
    {
        auto bytes = good;
        for (int change = 0; change < 1 + round % 6; ++change)
        {
            const std::size_t sectors[]{0, 16, 17, 18, 20, 21, 22, 24, 25, 26};
            const auto at = sectors[next() % std::size(sectors)] * 2048 + next() % (round % 2 ? 420 : 2048);
            bytes[at] = static_cast<char>(round % 3 ? next() : 0xff);
        }
        copy::write(file, bytes);
        CHECK(known.contains(outside::check_copy(file, {}, reference).problem));
    }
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
