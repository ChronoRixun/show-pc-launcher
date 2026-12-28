#include "std_include.hpp"
#include "test.hpp"

#include "outside/package.hpp"

#include <Windows.h>
#include <miniz.h>

#include <cstdlib>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <thread>

#include <utils/cryptography.hpp>
#include <utils/finally.hpp>

// Installing an outside game's one ZIP (docs/outside-games.md) with made-up archives.
namespace
{
    namespace fs = std::filesystem;
    using entries = std::vector<std::pair<std::string, std::string>>;

    struct folder
    {
        fs::path path = fs::temp_directory_path() / std::format("outside-test-{}-{}", GetCurrentProcessId(), GetTickCount64());
        fs::path root = path / "game";
        folder() { fs::remove_all(path); fs::create_directories(path); }
        ~folder() { std::error_code error; fs::remove_all(path, error); }
    };

    std::string read(const fs::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(file), {}};
    }

    void write(const fs::path& path, const std::string_view text)
    {
        std::ofstream(path, std::ios::binary).write(text.data(), static_cast<std::streamsize>(text.size()));
    }

    // Lower-case, as the signed list has it. Another spelling would be refused before the ZIP is looked at.
    std::string digest_of(const std::string& bytes)
    {
        utils::cryptography::sha256::stream hash;
        hash.update(bytes.data(), bytes.size());
        return hash.finish_hex();
    }

    // Whether the install got as far as the archive itself and refused it.
    bool refused_the_archive(const std::string& failure)
    {
        return !failure.empty() && failure != "The listed version is invalid." && failure.find("signed list") == failure.npos &&
            failure.find("another size") == failure.npos;
    }

    // Writes the ZIP and the entry the signed list would have for it.
    outside::release make_zip(const fs::path& path, const std::string& version, const entries& files)
    {
        mz_zip_archive writer{};
        std::FILE* file{};
        CHECK(_wfopen_s(&file, path.c_str(), L"wb") == 0 && mz_zip_writer_init_cfile(&writer, file, 0));
        // The writer refuses a name that starts with '/': such a name goes in under a stand-in.
        const auto stand_in = [](std::string name)
        {
            if (name.starts_with('/')) name.front() = '#';
            return name;
        };
        for (const auto& [name, text] : files)
            CHECK(mz_zip_writer_add_mem(&writer, stand_in(name).c_str(), text.data(), text.size(), MZ_BEST_SPEED));
        CHECK(mz_zip_writer_finalize_archive(&writer) && mz_zip_writer_end(&writer));
        std::fclose(file);
        auto bytes = read(path);
        for (const auto& [name, text] : files)
        {
            if (!name.starts_with('/')) continue;
            std::size_t replaced{};
            for (auto at = bytes.find(stand_in(name)); at != bytes.npos; at = bytes.find(stand_in(name), at), ++replaced) bytes[at] = '/';
            CHECK(replaced == 2); // in the entry and in the directory
        }
        write(path, bytes);
        return {version, version, "Example.zip", digest_of(bytes), "1.9.16", bytes.size()};
    }

    entries program(const std::string& text)
    {
        return {{"Example.exe", text}, {"README.md", "read me"}, {"data/empty.txt", ""}, {"data/table.bin", "1234"}};
    }

    std::string install(const folder& temp, const std::string& version, const entries& files)
    {
        const auto zip = temp.path / (version + ".zip");
        const auto listed = make_zip(zip, version, files);
        return outside::install(temp.root, listed, zip, "Example.exe");
    }
}

TEST(outside_package_remembers_how_its_server_is_started)
{
    const folder temp;
    const auto zip = temp.path / "with.zip";
    auto listed = make_zip(zip, "0.5.0", program("five"));
    listed.server = outside::local_server{"data/server.exe", {"-B", "{program}/data/server.py", "--port", "{port}"}, "/health", {"--online"},
                                          {"items.xml"}, {"-B", "{program}/data/read.py", "--dump", "{game}"}, {"-B", "{read_image}", "{game}", "{content}"}};
    listed.copies_data = false;
    CHECK(outside::install(temp.root, listed, zip, "Example.exe").empty());
    const auto record = outside::read_package(temp.root, "0.5.0");
    CHECK(record && record->server == listed.server && !record->copies_data && record->files.size() == 4);
    // A version without one, and records from before, have none.
    CHECK(install(temp, "0.6.0", program("six")).empty());
    const auto without = outside::read_package(temp.root, "0.6.0");
    CHECK(without && !without->server && without->copies_data);
}

TEST(outside_package_installs_updates_and_goes_back)
{
    const folder temp;
    CHECK(outside::read_selection(temp.root).current.empty());
    CHECK(install(temp, "0.4.0", program("four")).empty());
    auto selected = outside::read_selection(temp.root);
    CHECK(selected.current == "0.4.0" && selected.previous.empty());
    const auto first = outside::read_package(temp.root, "0.4.0");
    CHECK(first && first->files.size() == 4 && outside::verify(*first).empty());
    CHECK(first && read(first->folder / "Example.exe") == "four" && read(first->folder / "data" / "table.bin") == "1234");

    CHECK(install(temp, "0.5.0", program("five")).empty());
    selected = outside::read_selection(temp.root);
    CHECK(selected.current == "0.5.0" && selected.previous == "0.4.0");

    CHECK(outside::restore(temp.root, {}).empty());
    selected = outside::read_selection(temp.root);
    CHECK(selected.current == "0.4.0" && selected.previous == "0.5.0");
    CHECK(outside::restore(temp.root, {}).empty());

    // Only the selected version and the one before stay.
    CHECK(install(temp, "0.6.0", program("six")).empty());
    selected = outside::read_selection(temp.root);
    CHECK(selected.current == "0.6.0" && selected.previous == "0.5.0");
    CHECK(!fs::exists(temp.root / "versions" / "0.4.0"));
}

TEST(outside_package_takes_zips_as_common_tools_make_them)
{
    const folder temp;
    const auto path = temp.path / "ordinary.zip";
    mz_zip_archive writer{};
    std::FILE* file{};
    CHECK(_wfopen_s(&file, path.c_str(), L"wb") == 0 && mz_zip_writer_init_cfile(&writer, file, 0));
    // Entries for empty and for filled folders, as Python's zipfile, 7-Zip and Info-ZIP write them.
    for (const auto* name : {"vfs/", "vfs/dev_hdd0/", "data/"}) CHECK(mz_zip_writer_add_mem(&writer, name, nullptr, 0, MZ_NO_COMPRESSION));
    // Info-ZIP's timestamp (0x5455) and owner (0x7875) fields, and NTFS times (0x000a) as Explorer and 7-Zip write them.
    const std::string unix_times("UT\x05\x00\x03\x00\x00\x00\x00" "ux\x0b\x00\x01\x04\x00\x00\x00\x00\x04\x00\x00\x00\x00", 24);
    std::string windows_times("\x0a\x00\x20\x00\x00\x00\x00\x00\x01\x00\x18\x00", 12);
    windows_times += std::string(24, '\x01');
    MZ_TIME_T now = 1'700'000'000;
    const auto add = [&](const char* name, const std::string& text, const std::string& extra)
    {
        CHECK(mz_zip_writer_add_mem_ex_v2(&writer, name, text.data(), text.size(), nullptr, 0, static_cast<mz_uint>(MZ_BEST_SPEED), 0, 0, &now,
                                          extra.data(), static_cast<mz_uint>(extra.size()), extra.data(), static_cast<mz_uint>(extra.size())));
    };
    add("Example.exe", "ordinary", unix_times);
    add("data/table.bin", "1234", windows_times);
    CHECK(mz_zip_writer_finalize_archive(&writer) && mz_zip_writer_end(&writer));
    std::fclose(file);
    const auto bytes = read(path);
    const outside::release listed{"0.5.0", "0.5.0", "ordinary.zip", digest_of(bytes), "1.9.16", bytes.size()};
    CHECK(outside::install(temp.root, listed, path, "Example.exe").empty());
    const auto installed = outside::read_package(temp.root, "0.5.0");
    CHECK(installed && installed->files.size() == 2 && outside::verify(*installed).empty());
    CHECK(installed && read(installed->folder / "data" / "table.bin") == "1234");
}

TEST(outside_package_refuses_a_file_the_list_does_not_name)
{
    const folder temp;
    CHECK(install(temp, "0.4.0", program("four")).empty());
    const auto zip = temp.path / "next.zip";
    const auto listed = make_zip(zip, "0.5.0", program("five"));
    const auto unchanged = [&]
    {
        CHECK(outside::read_selection(temp.root).current == "0.4.0");
        CHECK(!fs::exists(temp.root / "versions" / "0.5.0"));
        const auto current = outside::read_package(temp.root, "0.4.0");
        CHECK(current && outside::verify(*current).empty());
    };

    auto other_hash = listed;
    other_hash.sha256 = std::string(64, '0');
    CHECK(!outside::install(temp.root, other_hash, zip, "Example.exe").empty());
    unchanged();
    auto other_size = listed;
    ++other_size.size;
    CHECK(!outside::install(temp.root, other_size, zip, "Example.exe").empty());
    unchanged();
    // The same size, one byte changed after it was listed.
    auto bytes = read(zip);
    bytes[bytes.size() / 2] ^= 1;
    write(zip, bytes);
    CHECK(!outside::install(temp.root, listed, zip, "Example.exe").empty());
    unchanged();
    CHECK(!outside::install(temp.root, listed, temp.path / "missing.zip", "Example.exe").empty());
    unchanged();
}

TEST(outside_package_refuses_unsafe_archives)
{
    const folder temp;
    for (const auto& files : std::vector<entries>{
        {{"README.md", "no program"}},
        {{"Example.exe", ""}},
        {{"bin/Example.exe", "not at the top"}},
        {{"Example.exe", "x"}, {"../outside.txt", "x"}},
        {{"Example.exe", "x"}, {"C:/outside.txt", "x"}},
        {{"Example.exe", "x"}, {"/outside.txt", "x"}},
        {{"Example.exe", "x"}, {"data/../../outside.txt", "x"}},
        {{"Example.exe", "x"}, {"EXAMPLE.EXE", "twice on Windows"}},
        {{"Example.exe", "x"}, {"CON.txt", "x"}},
        {{"Example.exe", "x"}, {"name:stream", "x"}},
        {{"Example.exe", "x"}, {"trailing.", "x"}},
        {{"Example.exe", "x"}, {"folder./file", "x"}},
        {{"Example.exe", "x"}, {"trailing ", "x"}},
        {{"Example.exe", "x"}, {"//server/share/file", "x"}},
        {{"Example.exe", "x"}, {"a//b", "x"}},
        {{"Example.exe", "x"}, {"./file", "x"}},
        {{"Example.exe", "x"}, {"data", "a file"}, {"data/x", "in a file"}}})
    {
        CHECK(refused_the_archive(install(temp, "0.5.0", files)));
        CHECK(outside::read_selection(temp.root).current.empty());
        CHECK(!fs::exists(temp.root / "versions" / "0.5.0"));
        CHECK(!fs::exists(temp.path / "outside.txt") && !fs::exists(temp.root / "outside.txt"));
        // Nothing half unpacked stays behind.
        CHECK(fs::is_empty(temp.root / "versions"));
    }
    write(temp.path / "text.zip", "this is not a ZIP");
    CHECK(refused_the_archive(outside::install(temp.root, {"0.5.0", "0.5.0", "text.zip", digest_of("this is not a ZIP"), "1.9.16", 17},
                                               temp.path / "text.zip", "Example.exe")));
}

TEST(outside_package_verify_finds_changes_and_a_new_install_repairs_them)
{
    const folder temp;
    CHECK(install(temp, "0.5.0", program("five")).empty());
    const auto installed = outside::read_package(temp.root, "0.5.0");
    CHECK(installed.has_value());
    if (!installed) return;
    write(installed->folder / "created-by-the-program.ini", "kept");
    CHECK(outside::verify(*installed).empty());

    write(installed->folder / "Example.exe", "FIVE");
    CHECK(outside::verify(*installed) == "Changed: Example.exe");
    CHECK(install(temp, "0.5.0", program("five")).empty());
    CHECK(outside::verify(*installed).empty());

    fs::remove(installed->folder / "data" / "table.bin");
    CHECK(!outside::verify(*installed).empty());
    CHECK(outside::verify(*installed, [] { return true; }) == "cancelled");
}

TEST(outside_package_a_busy_file_is_not_a_damaged_one)
{
    const folder temp;
    CHECK(install(temp, "0.5.0", program("five")).empty());
    const auto installed = outside::read_package(temp.root, "0.5.0");
    CHECK(installed.has_value());
    if (!installed) return;
    const auto busy = [](const fs::path& path)
    {
        return show23::input_paths::handle(CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    };
    {
        const auto other = busy(installed->folder / "Example.exe");
        CHECK(other && outside::verify(*installed) == "Unreadable: Example.exe");
        CHECK(outside::unreadable_record(temp.root, "0.5.0").empty());
    }
    CHECK(outside::verify(*installed).empty());
    {
        // Somebody else locked a part of it: it opens, but reading it fails.
        const show23::input_paths::handle other(CreateFileW((installed->folder / "Example.exe").c_str(), GENERIC_READ, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        CHECK(other && LockFile(other.get(), 0, 0, 1, 0));
        CHECK(outside::verify(*installed) == "Unreadable: Example.exe");
    }
    CHECK(outside::verify(*installed).empty());
    {
        const auto other = busy(temp.root / "versions" / "0.5.0" / "package.json");
        CHECK(!outside::read_package(temp.root, "0.5.0") && outside::unreadable_record(temp.root, "0.5.0") == "package.json");
    }
    {
        const auto other = busy(temp.root / "selection.json");
        CHECK(outside::read_selection(temp.root).current.empty() && outside::unreadable_record(temp.root, "") == "selection.json");
    }
    CHECK(outside::unreadable_record(temp.root, "0.5.0").empty());
    // Missing, changed and replaced files are still damage.
    CHECK(outside::unreadable_record(temp.root, "0.4.0").empty());
    fs::remove(installed->folder / "Example.exe");
    CHECK(outside::verify(*installed) == "Missing or replaced: Example.exe");
    fs::create_directories(installed->folder / "Example.exe");
    CHECK(outside::verify(*installed) == "Missing or replaced: Example.exe");

    using namespace std::chrono;
    outside::reading_trouble trouble;
    const steady_clock::time_point start{hours(5)};
    CHECK(!trouble.lasts(start) && !trouble.lasts(start + seconds(59)) && trouble.lasts(start + seconds(60)));
    trouble.since.reset();
    CHECK(!trouble.lasts(start + hours(1)));
}

TEST(outside_package_going_back_needs_an_intact_version)
{
    const folder temp;
    CHECK(!outside::restore(temp.root, {}).empty());
    CHECK(install(temp, "0.4.0", program("four")).empty());
    CHECK(!outside::restore(temp.root, {}).empty());
    CHECK(install(temp, "0.5.0", program("five")).empty());
    write(temp.root / "versions" / "0.4.0" / "program" / "Example.exe", "FOUR");
    CHECK(!outside::restore(temp.root, {}).empty());
    CHECK(outside::read_selection(temp.root).current == "0.5.0");
}

TEST(outside_package_ignores_damaged_records)
{
    const folder temp;
    CHECK(install(temp, "0.5.0", program("five")).empty());
    const auto record = temp.root / "versions" / "0.5.0" / "package.json";
    const auto good = read(record);
    for (const auto& [from, to] : std::map<std::string, std::string>{
        {"\"version\": \"0.5.0\"", "\"version\": \"0.5.1\""}, {"\"files\"", "\"other\""}, {"\"size\": 4", "\"size\": -4"}})
    {
        auto changed = good;
        const auto at = changed.find(from);
        CHECK(at != changed.npos);
        write(record, changed.replace(at, from.size(), to));
        CHECK(!outside::read_package(temp.root, "0.5.0"));
    }
    // A record that points out of its folder is not followed.
    auto escaping = good;
    escaping.replace(escaping.find("README.md"), 9, "../../x.a");
    write(record, escaping);
    const auto value = outside::read_package(temp.root, "0.5.0");
    CHECK(value && !outside::verify(*value).empty());
    CHECK(!outside::read_package(temp.root, "../0.5.0"));
    write(temp.root / "selection.json", R"({"schema":1,"current":"../../x","previous":""})");
    CHECK(outside::read_selection(temp.root).current.empty());
}

TEST(outside_package_never_goes_back_to_a_withdrawn_version)
{
    // 0.5.0 was installed and then withdrawn; the player switched to 0.4.4, so 0.5.0 is the version before.
    const folder temp;
    CHECK(install(temp, "0.5.0", program("five")).empty());
    CHECK(install(temp, "0.4.4", program("four")).empty());
    CHECK(outside::read_selection(temp.root).previous == "0.5.0");
    CHECK(outside::restore(temp.root, {"0.5.0"}) == "withdrawn");
    CHECK(outside::restore(temp.root, {"0.4.0", "0.5.0"}) == "withdrawn");
    CHECK(outside::read_selection(temp.root).current == "0.4.4");
    CHECK(outside::restore(temp.root, {"0.4.0"}).empty());
    CHECK(outside::read_selection(temp.root).current == "0.5.0");
}

TEST(outside_package_finds_a_foreign_file_and_a_new_install_removes_it)
{
    const folder temp;
    CHECK(install(temp, "0.5.0", program("five")).empty());
    const auto installed = outside::read_package(temp.root, "0.5.0");
    CHECK(installed.has_value());
    if (!installed) return;
    CHECK(outside::extra_file(*installed).empty());
    fs::create_directories(installed->folder / "empty");
    CHECK(outside::extra_file(*installed).empty());
    write(installed->folder / "version.dll", "a foreign library");
    CHECK(outside::verify(*installed).empty()); // the program's own files are fine
    CHECK(outside::extra_file(*installed) == "version.dll");
    CHECK(install(temp, "0.5.0", program("five")).empty());
    CHECK(outside::extra_file(*installed).empty() && !fs::exists(installed->folder / "version.dll"));
    fs::create_directories(installed->folder / "data" / "deep");
    write(installed->folder / "data" / "deep" / "x.dll", "hidden deeper");
    CHECK(!outside::extra_file(*installed).empty());
    // Upper and lower case are the same file on Windows.
    fs::remove_all(installed->folder / "data" / "deep");
    fs::rename(installed->folder / "README.md", installed->folder / "readme.MD");
    CHECK(outside::extra_file(*installed).empty());
}

TEST(outside_package_never_deletes_what_a_player_has_in_a_programs_folder)
{
    const auto kept_in = [](const folder& temp)
    {
        std::vector<fs::path> found;
        for (const auto& entry : fs::directory_iterator(temp.root / "versions"))
            if (entry.path().filename().native().find(L".kept-") != std::wstring::npos) found.push_back(entry.path());
        return found;
    };
    const auto save = fs::path("vfs") / "dev_hdd0" / "home" / "season.sav";
    {
        // Repair: somebody started the program by hand once, and the saves of that game lie beside it.
        const folder temp;
        CHECK(install(temp, "0.5.0", program("five")).empty());
        const auto at = temp.root / "versions" / "0.5.0";
        fs::create_directories((at / "program" / save).parent_path());
        write(at / "program" / save, "a whole season");
        write(at / "program" / "Example.exe", "damaged");
        const auto zip = temp.path / "again.zip";
        const auto listed = make_zip(zip, "0.5.0", program("five"));
        std::vector<fs::path> kept;
        CHECK(outside::install(temp.root, listed, zip, "Example.exe", {}, {}, &kept).empty());
        CHECK(kept.size() == 1 && kept == kept_in(temp) && read(kept.front() / "program" / save) == "a whole season");
        const auto repaired = outside::read_package(temp.root, "0.5.0");
        CHECK(repaired && outside::verify(*repaired).empty() && outside::extra_file(*repaired).empty());
        // Once more, also in the same second: nothing kept is overwritten, and nothing of it is removed later.
        write(at / "program" / "note.txt", "mine");
        CHECK(outside::install(temp.root, listed, zip, "Example.exe", {}, {}, &kept).empty() && kept.size() == 2 && kept_in(temp).size() == 2);
        CHECK(install(temp, "0.6.0", program("six")).empty() && install(temp, "0.7.0", program("seven")).empty() && install(temp, "0.8.0", program("eight")).empty());
        CHECK(kept_in(temp).size() == 2 && read(kept.front() / "program" / save) == "a whole season" && !fs::exists(at));
    }
    {
        // Two updates later the old version goes. A file beside "program" counts as well.
        const folder temp;
        CHECK(install(temp, "0.5.0", program("five")).empty());
        write(temp.root / "versions" / "0.5.0" / "season.sav", "a whole season");
        CHECK(install(temp, "0.6.0", program("six")).empty() && install(temp, "0.7.0", program("seven")).empty());
        CHECK(!fs::exists(temp.root / "versions" / "0.5.0") && kept_in(temp).size() == 1 && read(kept_in(temp).front() / "season.sav") == "a whole season");
        CHECK(install(temp, "0.8.0", program("eight")).empty() && !fs::exists(temp.root / "versions" / "0.6.0") && kept_in(temp).size() == 1);
    }
    {
        // Without a readable record nobody can tell whose files these are.
        const folder temp;
        CHECK(install(temp, "0.5.0", program("five")).empty());
        write(temp.root / "versions" / "0.5.0" / "package.json", "damaged");
        CHECK(install(temp, "0.5.0", program("five")).empty() && kept_in(temp).size() == 1);
    }
}

TEST(outside_package_a_busy_selection_costs_nothing)
{
    const folder temp;
    CHECK(install(temp, "0.4.0", program("four")).empty() && install(temp, "0.5.0", program("five")).empty());
    const auto open = [&](const DWORD sharing)
    {
        return show23::input_paths::handle(CreateFileW((temp.root / "selection.json").c_str(), GENERIC_READ, sharing, nullptr, OPEN_EXISTING, 0, nullptr));
    };
    {
        // Nobody can read it for longer: nothing is installed, and above all the version before stays.
        const auto busy = open(0);
        CHECK(busy && !install(temp, "0.6.0", program("six")).empty());
        CHECK(fs::exists(temp.root / "versions" / "0.4.0") && fs::exists(temp.root / "versions" / "0.5.0"));
    }
    CHECK(outside::read_selection(temp.root).current == "0.5.0" && outside::read_selection(temp.root).previous == "0.4.0");
    // Somebody reads it for a moment, as the page does: selecting waits until that's over.
    std::optional<show23::input_paths::handle> reader(open(FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE));
    {
        std::jthread done([&] { Sleep(150); reader.reset(); });
        CHECK(outside::restore(temp.root, {}).empty());
    }
    CHECK(outside::read_selection(temp.root).current == "0.4.0" && outside::read_selection(temp.root).previous == "0.5.0");
    // A damaged one isn't a busy one: it is written anew.
    write(temp.root / "selection.json", "damaged");
    CHECK(install(temp, "0.6.0", program("six")).empty() && outside::read_selection(temp.root).current == "0.6.0");
}

TEST(outside_package_a_repair_that_cannot_finish_leaves_the_old_copy)
{
    const folder temp;
    CHECK(install(temp, "0.5.0", program("five")).empty());
    const auto at = temp.root / "versions" / "0.5.0" / "program";
    write(at / "README.md", "damaged");
    const auto open = [&]
    {
        return show23::input_paths::handle(CreateFileW((at / "Example.exe").c_str(), GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
    };
    {
        const auto busy = open(); // as a virus scanner has it
        CHECK(busy && !install(temp, "0.5.0", program("five")).empty());
        CHECK(read(at / "Example.exe") == "five" && read(at / "README.md") == "damaged");
    }
    // It lets go after a moment: then the repair goes through.
    std::optional<show23::input_paths::handle> busy(open());
    std::jthread scanner([&] { Sleep(500); busy.reset(); });
    CHECK(install(temp, "0.5.0", program("five")).empty() && read(at / "README.md") == "read me");
    std::size_t folders{};
    for (const auto& entry : fs::directory_iterator(temp.root / "versions")) folders += entry.is_directory();
    CHECK(folders == 1); // nothing left over
}

TEST(outside_package_keeps_checked_files_locked_while_they_are_held)
{
    const folder temp;
    CHECK(install(temp, "0.5.0", program("five")).empty());
    const auto installed = outside::read_package(temp.root, "0.5.0");
    CHECK(installed.has_value());
    if (!installed) return;
    const auto target = installed->folder / "Example.exe";
    const auto changeable = [&]
    {
        const auto handle = CreateFileW(target.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                        OPEN_EXISTING, 0, nullptr);
        if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
        return handle != INVALID_HANDLE_VALUE;
    };
    {
        std::vector<show23::input_paths::location> held;
        CHECK(outside::verify(*installed, {}, &held).empty() && held.size() == installed->files.size());
        std::error_code error;
        fs::rename(target, installed->folder / "moved.exe", error);
        CHECK(error && !changeable());
        fs::remove(target, error);
        CHECK(fs::exists(target) && read(target) == "five");
    }
    CHECK(changeable());
}

TEST(outside_package_folder_has_one_user_at_a_time)
{
    const folder temp;
    auto first = outside::lock_folder(temp.root);
    CHECK(static_cast<bool>(first));
    CHECK(!outside::lock_folder(temp.root)); // the same rule holds between processes and Windows users
    std::string problem;
    CHECK(!outside::lock_folder(temp.root, &problem) && problem == "inUse");
    write(temp.path / "a file", "not a folder");
    CHECK(!outside::lock_folder(temp.path / "a file" / "game", &problem) && problem == "noAccess");
    CHECK(!outside::lock_folder(L"\\\\server\\share\\game", &problem) && problem == "noAccess"); // refused by its form, nothing is asked
    CHECK(static_cast<bool>(outside::lock_folder(temp.path / "another game")));
    first = {};
    CHECK(static_cast<bool>(outside::lock_folder(temp.root)));
}

TEST(outside_package_leftovers_are_cleared_but_the_wanted_download_goes_on)
{
    const folder temp;
    const std::string wanted(64, 'a'), old(64, 'b');
    const auto downloads = outside::downloads_folder(temp.root);
    CHECK(install(temp, "0.5.0", program("five")).empty());
    fs::create_directories(downloads);
    for (const auto& hash : {wanted, old})
        for (const auto* ending : {".part", ".part.resume"}) write(downloads / (".asset-" + hash + ending), "partial");
    const auto stale = temp.root / "versions" / ".staging-1-2-3";
    // A name so long that only the long form of the path can remove it.
    auto deep = show23::input_paths::extended(stale);
    for (int i = 0; i < 4; ++i) deep += L"\\" + std::wstring(80, L'x');
    fs::create_directories(deep);
    write(fs::path(deep) / "file.txt", "left behind");

    outside::clear_leftovers(temp.root, wanted);
    CHECK(fs::exists(downloads / (".asset-" + wanted + ".part")) && fs::exists(downloads / (".asset-" + wanted + ".part.resume")));
    CHECK(!fs::exists(downloads / (".asset-" + old + ".part")) && !fs::exists(downloads / (".asset-" + old + ".part.resume")));
    CHECK(!fs::exists(stale));
    CHECK(outside::read_selection(temp.root).current == "0.5.0");
    outside::clear_leftovers(temp.root);
    CHECK(fs::is_empty(downloads));
}

namespace
{
    // Installs a finished archive after `change` edited its bytes, listed with the hash of the edited file.
    std::string install_edited(const folder& temp, const entries& files, const std::function<void(std::string&)>& change)
    {
        const auto zip = temp.path / "edited.zip";
        auto listed = make_zip(zip, "0.5.0", files);
        auto bytes = read(zip);
        change(bytes);
        write(zip, bytes);
        listed.size = bytes.size();
        listed.sha256 = digest_of(bytes);
        return outside::install(temp.root, listed, zip, "Example.exe");
    }

    void nothing_happened(const folder& temp)
    {
        CHECK(outside::read_selection(temp.root).current.empty());
        CHECK(!fs::exists(temp.root / "versions" / "0.5.0") && !fs::exists(temp.path / "outside.txt"));
    }

    // Replaces every occurrence of a stand-in name by one of the same length; how many there were.
    std::size_t rename_entry(std::string& bytes, const std::string& from, const std::string& to, const std::size_t only = std::string::npos)
    {
        std::size_t count{};
        for (auto at = bytes.find(from); at != bytes.npos; at = bytes.find(from, at + 1), ++count)
            if (only == std::string::npos || only == count) bytes.replace(at, from.size(), to);
        return count;
    }

    bool make_junction(const fs::path& link, const fs::path& target)
    {
        // "mklink /J" needs no rights, unlike a symbolic link.
        const auto command = std::format(L"cmd.exe /d /c mklink /J \"{}\" \"{}\" >nul 2>&1", link.native(), target.native());
        return _wsystem(command.c_str()) == 0 && (GetFileAttributesW(link.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT);
    }
}

TEST(outside_package_refuses_backslashes_and_network_names)
{
    for (const auto* name : {"..\\..\\x.txt", "\\\\srv\\s\\x.t", "data\\xx.txt"})
    {
        const folder temp;
        const std::string wanted(name), stand_in(wanted.size(), 'q');
        CHECK(refused_the_archive(install_edited(temp, {{"Example.exe", "x"}, {stand_in, "x"}}, [&](std::string& bytes)
        {
            CHECK(rename_entry(bytes, stand_in, wanted) == 2);
        })));
        nothing_happened(temp);
    }
}

TEST(outside_package_goes_by_the_directory_when_the_two_names_of_an_entry_differ)
{
    // The entry says "../out.txt" and the directory "qqqqqqqqqq", or the other way round: never outside the folder.
    for (const std::size_t which : {0u, 1u})
    {
        const folder temp;
        const std::string plain(10, 'q'), bad("../out.txt");
        const auto failure = install_edited(temp, {{"Example.exe", "x"}, {plain, "x"}}, [&](std::string& bytes) { rename_entry(bytes, plain, bad, which); });
        CHECK(!fs::exists(temp.root / "versions" / "0.5.0" / "out.txt") && !fs::exists(temp.root / "versions" / "out.txt"));
        CHECK(!fs::exists(temp.root / "out.txt") && !fs::exists(temp.path / "out.txt"));
        if (which == 1) CHECK(refused_the_archive(failure));
        if (failure.empty())
        {
            const auto installed = outside::read_package(temp.root, "0.5.0");
            CHECK(installed && outside::verify(*installed).empty() && outside::extra_file(*installed).empty());
        }
    }
}

TEST(outside_package_refuses_links_in_a_zip)
{
    const folder temp;
    CHECK(refused_the_archive(install_edited(temp, {{"Example.exe", "x"}, {"qlinkq", "C:/Windows"}}, [](std::string& bytes)
    {
        // In the directory entry: made by Unix, and the attributes of a symbolic link.
        const auto name = bytes.rfind("qlinkq");
        CHECK(name != bytes.npos && name >= 46 && bytes.compare(name - 46, 4, "PK\x01\x02") == 0);
        bytes[name - 46 + 5] = 3;
        bytes[name - 46 + 38] = bytes[name - 46 + 39] = 0;
        bytes[name - 46 + 40] = static_cast<char>(0xff);
        bytes[name - 46 + 41] = static_cast<char>(0xa1);
    })));
    nothing_happened(temp);
}

TEST(outside_package_never_follows_a_junction)
{
    // The folder of the versions leads somewhere else.
    const folder temp;
    const auto elsewhere = temp.path / "elsewhere";
    fs::create_directories(elsewhere);
    write(elsewhere / "precious.txt", "keep");
    fs::create_directories(temp.root);
    CHECK(make_junction(temp.root / "versions", elsewhere));
    CHECK(!install(temp, "0.5.0", program("five")).empty());
    CHECK(read(elsewhere / "precious.txt") == "keep" && std::distance(fs::directory_iterator(elsewhere), fs::directory_iterator()) == 1);
    fs::remove(temp.root / "versions");

    // A link among the leftovers and one inside a damaged version are removed as links.
    CHECK(install(temp, "0.5.0", program("five")).empty());
    CHECK(make_junction(temp.root / "versions" / ".staging-9-9-9", elsewhere));
    const auto installed = outside::read_package(temp.root, "0.5.0");
    CHECK(installed && make_junction(installed->folder / "linked", elsewhere));
    CHECK(installed && outside::extra_file(*installed) == "linked");
    outside::clear_leftovers(temp.root);
    CHECK(install(temp, "0.5.0", program("five")).empty());
    CHECK(installed && outside::extra_file(*installed).empty() && !fs::exists(temp.root / "versions" / ".staging-9-9-9"));
    CHECK(read(elsewhere / "precious.txt") == "keep");
}

TEST(outside_package_keeps_to_its_limits)
{
    const folder temp;
    const auto zip = temp.path / "limits.zip";
    const auto listed = make_zip(zip, "0.5.0", program("five")); // four files, 4 + 7 + 0 + 4 bytes
    const auto with = [&](const outside::package_limits& limits) { return outside::install(temp.root, listed, zip, "Example.exe", {}, limits); };
    CHECK(refused_the_archive(with({3, 1000})));
    CHECK(refused_the_archive(with({4096, 14})));
    nothing_happened(temp);
    CHECK(with({4, 15}).empty());
    const outside::package_limits normal;
    CHECK(normal.files == 4096 && normal.bytes == 4ull * 1024 * 1024 * 1024);
}

TEST(outside_package_cancel_leaves_everything_as_it_was)
{
    const folder temp;
    CHECK(install(temp, "0.4.0", program("four")).empty());
    const auto zip = temp.path / "next.zip";
    const auto listed = make_zip(zip, "0.5.0", program("five"));
    // Cancelled at every point where the install asks.
    for (int allowed = 0; allowed < 60; ++allowed)
    {
        int asked{};
        const auto result = outside::install(temp.root, listed, zip, "Example.exe", [&] { return asked++ >= allowed; });
        if (result.empty()) break;
        CHECK(result == "cancelled" && outside::read_selection(temp.root).current == "0.4.0");
        CHECK(!fs::exists(temp.root / "versions" / "0.5.0"));
        CHECK(allowed < 59);
    }
    CHECK(outside::read_selection(temp.root).current == "0.5.0");
}
