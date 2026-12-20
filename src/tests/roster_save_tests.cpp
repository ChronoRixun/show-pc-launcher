#include "std_include.hpp"
#include "test.hpp"
#include "games/game.hpp"
#include "mods/roster_saves.hpp"
#include "show23/input_paths.hpp"
#include "tools/archive.hpp"
#include "updater/part_store.hpp"

#include <ShlObj.h>
#include <atlbase.h>
#include <miniz.h>
#include <fstream>
#include <regex>
#include <utils/finally.hpp>
#include <utils/string.hpp>
#include <versions/records.hpp>

namespace
{
    namespace fs = std::filesystem;
    namespace rosters = roster_saves;
    constexpr auto first = "ROST0123456789ABCDEF";
    constexpr auto second = "ROST1111111111111111";
    constexpr auto meta = "ROST0123456789ABCDEF.sce_sys";

    struct fixture
    {
        fs::path work = fs::temp_directory_path() / ("r-" + versions::request_id());
        fs::path source = work / L"Roster source \u00e9";
        fs::path target = work / "saves";
        fs::path zip = work / "rosters.zip";

        fixture() { fs::create_directories(work); }
        ~fixture() { std::error_code ignored; fs::remove_all(show23::input_paths::extended(work), ignored); }
    };

    void write(const fs::path& path, std::string_view bytes)
    {
        fs::create_directories(show23::input_paths::extended(path.parent_path()));
        CHECK(static_cast<bool>(std::ofstream(fs::path(show23::input_paths::extended(path)), std::ios::binary) << bytes));
    }

    std::string read(const fs::path& path)
    {
        std::ifstream file(fs::path(show23::input_paths::extended(path)), std::ios::binary);
        return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    }

    std::string param(std::string_view text)
    {
        std::string bytes(1328, '\0');
        bytes.replace(0, text.size(), text);
        return bytes;
    }

    void zip_file(const fs::path& path, const std::vector<std::pair<std::string, std::string>>& entries,
                  mz_uint flags = 0)
    {
        FILE* file{};
        CHECK(_wfopen_s(&file, path.c_str(), L"wb") == 0);
        const auto close = utils::finally([&] { fclose(file); });
        mz_zip_archive zip{};
        CHECK(mz_zip_writer_init_cfile(&zip, file, flags));
        const auto end = utils::finally([&] { mz_zip_writer_end(&zip); });
        for (const auto& [name, bytes] : entries)
            CHECK(mz_zip_writer_add_mem(&zip, name.c_str(), bytes.data(), bytes.size(), 0));
        CHECK(mz_zip_writer_finalize_archive(&zip));
    }
    void padded_deflate_zip(const fs::path& path, unsigned blocks)
    {
        zip_file(path, {{std::string(first) + "/SAVE_000.dat", "synthetic"}});
        auto bytes = read(path);
        auto directory = bytes.find("PK\x01\x02");
        const auto data = 30 + std::string(first).size() + std::string("/SAVE_000.dat").size();
        std::string compressed;
        for (unsigned i = 0; i < blocks; ++i) compressed.append("\0\0\0\xff\xff", 5);
        compressed.append("\x01\x09\0\xf6\xff", 5);
        compressed += "synthetic";
        bytes.replace(data, 9, compressed);
        directory += compressed.size() - 9;
        const auto put32 = [&](size_t offset, std::uint32_t value) { std::memcpy(bytes.data() + offset, &value, 4); };
        bytes[8] = 8;
        bytes[directory + 10] = 8;
        put32(18, static_cast<std::uint32_t>(compressed.size()));
        put32(directory + 20, static_cast<std::uint32_t>(compressed.size()));
        put32(bytes.size() - 6, static_cast<std::uint32_t>(directory));
        write(path, bytes);
    }

}

namespace
{
    std::string directory_id(const fs::path& path)
    {
        const auto folder = show23::input_paths::inspect(path);
        BY_HANDLE_FILE_INFORMATION info{};
        CHECK(folder.directory && GetFileInformationByHandle(folder.pins.back().get(), &info));
        return std::format("{:08x}{:08x}{:08x}", info.dwVolumeSerialNumber, info.nFileIndexHigh, info.nFileIndexLow);
    }

    struct orphan_crash
    {
        fixture f;
        std::string nonce;
        fs::path stage = f.target / (".roster-" + nonce);
        fs::path backup = f.target / (".roster-orphan-" + nonce + "-" + first);
        fs::path original = f.target / "rost0123456789abcdef.SCE_SYS";
        std::string record;
        explicit orphan_crash(std::string id = "0123456789abcdef") : nonce(std::move(id))
        {
            write(original / "param.bin", param("old orphan"));
            write(stage / first / "SAVE_000.dat", "new payload");
            write(stage / meta / "param.bin", param("new title"));
            record = "P " + nonce + " " + first + " " + first + " " + original.filename().string() +
                " " + backup.filename().string() + " " + directory_id(original) + " " + directory_id(stage / first) +
                " " + directory_id(stage / meta);
            write(f.target / ".roster-orphan", record);
        }
        // The names a refused recovery reports, from the resolved roster folder.
        std::string journal() const
        {
            return utils::string::path_to_utf8(show23::input_paths::inspect(f.target).path / ".roster-orphan");
        }
        std::string backup_name() const
        {
            return utils::string::path_to_utf8(show23::input_paths::inspect(f.target).path / backup.filename());
        }
        std::string publish_name() const
        {
            return utils::string::path_to_utf8(show23::input_paths::inspect(f.target).path / ".roster-publish");
        }
    };

    // Simulates a volume whose folder identities change when a folder moves (FAT32/exFAT):
    // the identity follows the current path. A null file-system name keeps real detection.
    struct moving_ids
    {
        explicit moving_ids(const wchar_t* file_system)
        {
            if (file_system) rosters::test_hooks::file_system = [name = std::wstring(file_system)](const fs::path&) { return name; };
            rosters::test_hooks::identity = [](const fs::path& path)
            {
                auto text = path.native();
                CharLowerBuffW(text.data(), static_cast<DWORD>(text.size()));
                return std::format("{:016x}{:08x}", std::hash<std::wstring>{}(text), 0u);
            };
        }
        ~moving_ids()
        {
            rosters::test_hooks::file_system = nullptr;
            rosters::test_hooks::identity = nullptr;
        }
        moving_ids(const moving_ids&) = delete;
        moving_ids& operator=(const moving_ids&) = delete;
    };

    // Recovery modes: real NTFS identities, and name-only recovery with identities that move.
    constexpr std::array<const wchar_t*, 2> recovery_modes{nullptr, L"exFAT"};

    std::unique_ptr<moving_ids> recovery_mode(const wchar_t* file_system)
    {
        return file_system ? std::make_unique<moving_ids>(file_system) : nullptr;
    }

    bool backup_left(const fs::path& target)
    {
        return std::ranges::any_of(fs::directory_iterator(target), [](const fs::directory_entry& item)
            { return item.path().filename().string().starts_with(".roster-orphan-"); });
    }

    // Read-only search of the Recycle Bin's top-level item names.
    bool recycled(std::wstring_view name)
    {
        const auto initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (FAILED(initialized)) return false;
        const auto uninitialize = utils::finally([] { CoUninitialize(); });
        CComPtr<IShellItem> bin;
        CComPtr<IEnumShellItems> items;
        if (FAILED(SHGetKnownFolderItem(FOLDERID_RecycleBinFolder, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&bin))) ||
            FAILED(bin->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&items)))) return false;
        for (CComPtr<IShellItem> item; items->Next(1, &item, nullptr) == S_OK; item.Release())
        {
            for (const auto form : {SIGDN_NORMALDISPLAY, SIGDN_PARENTRELATIVEEDITING})
            {
                PWSTR display{};
                if (FAILED(item->GetDisplayName(form, &display))) continue;
                const bool match = std::wstring_view(display) == name;
                CoTaskMemFree(display);
                if (match) return true;
            }
        }
        return false;
    }
}

TEST(roster_save_check_reports_the_first_failure_without_slot_names)
{
    fixture f;
    const rosters::library store{f.work / "active", f.work / "inactive"};
    CHECK(rosters::list(store).log_detail().empty());
    write(store.inactive / ".roster-choice", std::string("A0 ") + first);
    CHECK(rosters::list(store).log_detail() ==
        "reason=recovery area=inactive file=.roster-choice operation=resolve-slot win32=n/a");
    write(store.inactive / ".roster-transfer", "invalid");
    CHECK(rosters::list(store).log_detail() ==
        "reason=recovery area=inactive file=.roster-transfer operation=validate win32=n/a");
    write(store.active / ".roster-publish", "invalid");
    CHECK(rosters::list(store).log_detail() ==
        "reason=recovery area=active file=.roster-publish operation=validate win32=n/a");
}

TEST(roster_save_recovers_orphan_at_each_crash_boundary)
{
    // Snapshots after marker, quarantine, metadata publish, payload publish, and backup retirement.
    for (const auto mode : recovery_modes)
    for (unsigned step = 0; step != 5; ++step)
    {
        orphan_crash crash;
        const auto ids = recovery_mode(mode);
        if (step >= 1) fs::rename(crash.original, crash.backup);
        if (step >= 2) fs::rename(crash.stage / meta, crash.f.target / meta);
        if (step >= 3) fs::rename(crash.stage / first, crash.f.target / first);
        if (step >= 4)
        {
            crash.record[0] = 'C';
            write(crash.f.target / ".roster-orphan", crash.record);
            fs::remove_all(crash.backup);
        }
        const auto listed = rosters::list(crash.f.target);
        CHECK(listed.error.empty());
        CHECK(!fs::exists(crash.f.target / ".roster-orphan"));
        CHECK(!fs::exists(crash.backup));
        CHECK(read((step < 3 ? crash.original : crash.f.target / meta) / "param.bin") ==
            param(step < 3 ? "old orphan" : "new title"));
        CHECK(fs::exists(crash.f.target / first) == (step >= 3));
        CHECK(rosters::list(crash.f.target).error.empty()); // Repeated recovery is harmless.
    }
}

TEST(roster_save_recovers_orphan_with_durable_publish_in_progress)
{
    for (const auto mode : recovery_modes)
    for (unsigned step = 0; step != 3; ++step)
    {
        orphan_crash crash;
        const auto ids = recovery_mode(mode);
        fs::rename(crash.original, crash.backup);
        write(crash.f.target / ".roster-publish", std::string("0123456789abcdef ") + first + " " + first + " 1");
        if (step >= 1) fs::rename(crash.stage / meta, crash.f.target / meta);
        if (step >= 2) fs::rename(crash.stage / first, crash.f.target / first);
        CHECK(rosters::list(crash.f.target).error.empty());
        CHECK(read(crash.f.target / first / "SAVE_000.dat") == "new payload");
        CHECK(read(crash.f.target / meta / "param.bin") == param("new title"));
        CHECK(!fs::exists(crash.backup) && !fs::exists(crash.f.target / ".roster-orphan"));
        CHECK(!fs::exists(crash.f.target / ".roster-publish"));
    }
}

TEST(roster_save_orphan_recovery_stops_without_changes_on_conflict)
{
    for (const auto mode : recovery_modes)
    for (const bool durable : {false, true})
    {
        orphan_crash crash;
        const auto ids = recovery_mode(mode);
        fs::rename(crash.original, crash.backup);
        write(crash.original / "param.bin", param("external replacement"));
        if (durable) write(crash.f.target / ".roster-publish", std::string("0123456789abcdef ") + first + " " + first + " 1");
        // The refusal names the journal, the backup and a pending publish record; the payload is
        // present, so no way out is offered.
        const auto listing = rosters::list(crash.f.target);
        CHECK(listing.error == "journal:" + crash.journal() + "|" + crash.backup_name() +
            (durable ? "|" + crash.publish_name() : ""));
        CHECK(listing.log_detail() == "reason=journal area=active file=.roster-orphan operation=recover win32=n/a");
        CHECK(rosters::restore_backup({crash.f.target, {}}, crash.journal(), false) == "recovery");
        CHECK(read(crash.original / "param.bin") == param("external replacement"));
        CHECK(read(crash.backup / "param.bin") == param("old orphan"));
        CHECK(read(crash.f.target / ".roster-orphan") == crash.record);
        CHECK(read(crash.stage / first / "SAVE_000.dat") == "new payload");
        CHECK(!fs::exists(crash.f.target / first));
    }
}

TEST(roster_save_invalid_inventory_never_uses_metadata_title_or_time)
{
    fixture f;
    write(f.target / first / "SAVE_000.dat", "synthetic");
    write(f.target / first / "unexpected", "synthetic");
    auto bytes = param("unvalidated title");
    const std::int64_t timestamp = 1234567890;
    std::memcpy(bytes.data() + 1288, &timestamp, sizeof(timestamp));
    write(f.target / meta / "param.bin", bytes);
    const auto listed = rosters::list(f.target);
    CHECK(listed.saves.size() == 1);
    if (listed.saves.empty()) return;
    CHECK(listed.saves[0].invalid && listed.saves[0].title == first);
    CHECK(listed.saves[0].mtime != timestamp);
}

TEST(roster_save_recycles_deep_and_unexpected_members)
{
    fixture f;
    write(f.target / first / "a/b/c/d/e/extra", "synthetic");
    write(f.target / meta / "unexpected", "synthetic");
    CHECK(rosters::remove(f.target, first, false).empty());
    CHECK(!fs::exists(f.target / first) && !fs::exists(f.target / meta));
}

TEST(roster_save_recycle_refuses_links_and_excess_entries)
{
    fixture f;
    write(f.target / first / "a/b/c/d/extra", "synthetic");
    const auto linked = f.target / first / "a/b/c/d/link";
    CHECK(CreateHardLinkW(linked.c_str(), (f.target / first / "a/b/c/d/extra").c_str(), nullptr));
    CHECK(rosters::remove(f.target, first, false) == "unsafe");
    CHECK(fs::exists(linked));
    fs::remove(linked);
    for (unsigned i = 0; i < 10001; ++i)
        CHECK(CreateDirectoryW(show23::input_paths::extended(f.target / first / std::to_string(i)).c_str(), nullptr));
    CHECK(rosters::remove(f.target, first, false) == "recycle");
    CHECK(fs::exists(f.target / first / "10000"));
}

TEST(show24_roster_recycles_invalid_inactive_save_without_touching_memory)
{
    fixture f;
    const rosters::library store{f.work / "active", f.work / "inactive"};
    write(store.inactive / first / "a/b/c/d/unexpected", "synthetic");
    write(store.inactive / meta / "extra", "synthetic");
    write(store.inactive.parent_path() / "CUSA43942.memory/untouched", "synthetic memory");
    CHECK(rosters::remove(store, first, true, false).empty());
    CHECK(!fs::exists(store.inactive / first) && !fs::exists(store.inactive / meta));
    CHECK(read(store.inactive.parent_path() / "CUSA43942.memory/untouched") == "synthetic memory");
    CHECK(rosters::remove(store, "CUSA43942.memory", true, false) == "missing");
}

TEST(roster_save_rejects_local_zip_size_and_name_disagreement)
{
    fixture f;
    for (const bool size : {true, false})
    {
        zip_file(f.zip, {{std::string(first) + "/SAVE_000.dat", "synthetic"}});
        auto bytes = read(f.zip);
        if (size) bytes[18] = 100;
        else bytes[30] = 'X';
        write(f.zip, bytes);
        const auto result = rosters::install(f.target, f.zip, true);
        CHECK(result.installed == 0 && result.skipped.size() == 1);
        if (!result.skipped.empty()) CHECK(result.skipped[0].reason == "zip");
        CHECK(!fs::exists(f.target / first));
    }
}

TEST(roster_save_rejects_deflate_stream_beyond_declared_compressed_size)
{
    fixture f;
    padded_deflate_zip(f.zip, 40000);
    auto bytes = read(f.zip);
    const auto central = bytes.find("PK\x01\x02");
    const std::uint32_t short_size = 10;
    std::memcpy(bytes.data() + 18, &short_size, 4);
    std::memcpy(bytes.data() + central + 20, &short_size, 4);
    write(f.zip, bytes);
    const auto result = rosters::install(f.target, f.zip, true);
    CHECK(result.installed == 0 && result.skipped.size() == 1);
    if (!result.skipped.empty()) CHECK(result.skipped[0].reason == "zip");
    CHECK(!fs::exists(f.target / first));
}

TEST(roster_save_accepts_local_zip64_sizes_and_streaming_placeholders)
{
    fixture f;
    for (const bool placeholder : {false, true})
    {
        zip_file(f.zip, {{std::string(first) + "/SAVE_000.dat", "synthetic"}});
        auto bytes = read(f.zip);
        const auto central = bytes.find("PK\x01\x02") + 20;
        const auto data = 30 + std::string(first).size() + std::string("/SAVE_000.dat").size();
        std::string extra(20, '\0');
        extra[0] = 1; extra[2] = 16;
        extra[4] = extra[12] = placeholder ? 0 : 9;
        bytes[28] = 20;
        std::fill(bytes.begin() + 18, bytes.begin() + 26, char(-1));
        bytes.insert(data, extra);
        const auto offset = static_cast<std::uint32_t>(central);
        std::memcpy(bytes.data() + bytes.size() - 6, &offset, 4);
        write(f.zip, bytes);
        const auto target = f.work / (placeholder ? "streaming" : "sized");
        CHECK(rosters::install(target, f.zip, true).installed == 1);
        CHECK(read(target / first / "SAVE_000.dat") == "synthetic");
    }
}

TEST(roster_save_rejects_an_oversized_zip_before_indexing)
{
    fixture f;
    write(f.zip, "");
    fs::resize_file(f.zip, (1ull << 30) + 1);
    CHECK(rosters::install(f.target, f.zip, true).error == "limits");
    CHECK(!fs::exists(f.target));
}

TEST(roster_save_rejects_a_zip_entry_over_the_compressed_budget_before_staging)
{
    fixture f;
    padded_deflate_zip(f.zip, 1700000);
    CHECK(rosters::install(f.target, f.zip, true).error == "limits");
    CHECK(!fs::exists(f.target));
}

TEST(roster_save_rejects_deep_folder_and_zip_paths)
{
    fixture f;
    auto folder = f.source;
    std::string zip_name;
    for (unsigned i = 0; i < 64; ++i)
    {
        folder /= "x";
        zip_name += "x/";
    }
    write(folder / "fixture", "synthetic");
    zip_file(f.zip, {{zip_name + "fixture", "synthetic"}});
    CHECK(rosters::install(f.target, f.source, false).error == "limits");
    CHECK(rosters::install(f.target, f.zip, true).error == "limits");
    CHECK(!fs::exists(f.target));
}

TEST(roster_save_refuses_unexpected_members_and_invalid_file_sizes)
{
    fixture f;
    write(f.source / first / "SAVE_000.dat", "synthetic");
    const auto extra_payload = f.source / first / "extra.txt";
    write(extra_payload, "synthetic");
    CHECK(rosters::install(f.target, f.source, false).error == std::string("unexpected:") + first + "/extra.txt");
    fs::remove(extra_payload);
    write(f.source / meta / "param.bin", std::string(1328, '\0'));
    const auto extra_metadata = f.source / meta / "extra.txt";
    write(extra_metadata, "synthetic");
    CHECK(rosters::install(f.target, f.source, false).error == std::string("unexpected:") + meta + "/extra.txt");
    fs::remove(extra_metadata);
    const auto child = f.source / first / "subfolder";
    fs::create_directory(child);
    CHECK(rosters::install(f.target, f.source, false).error == std::string("unexpected:") + first + "/subfolder");
    fs::remove(child);
    write(f.source / meta / "param.bin", "wrong length");
    CHECK(rosters::install(f.target, f.source, false).error == std::string("size:") + meta + "/param.bin");
    write(f.source / meta / "param.bin", std::string(1328, '\0'));
    fs::resize_file(f.source / first / "SAVE_000.dat", (8ull << 20) + 1);
    CHECK(rosters::install(f.target, f.source, false).error == std::string("size:") + first + "/SAVE_000.dat");
}

TEST(roster_save_export_refuses_an_unexpected_member)
{
    fixture f;
    write(f.target / first / "SAVE_000.dat", "synthetic");
    write(f.target / first / "extra.txt", "synthetic");
    CHECK(rosters::export_zip(f.target, first, f.zip) == std::string("unexpected:") + first + "/extra.txt");
    CHECK(!fs::exists(f.zip));
}

TEST(roster_save_leaves_sibling_memory_data_alone)
{
    fixture f;
    const auto target = rosters::folder(f.work, games::show23);
    const auto memory = target.parent_path() / "CUSA35521.memory" / "memory.dat";
    write(target / first / "SAVE_000.dat", "synthetic");
    write(memory, "synthetic memory");
    CHECK(rosters::list(target).saves.size() == 1);
    CHECK(rosters::export_zip(target, first, f.zip).empty());
    archive::zip_reader zip;
    CHECK(zip.open(f.zip) == archive::zip_open::success);
    CHECK(zip.count() == 2);
    CHECK(rosters::remove(target, first, false).empty());
    CHECK(read(memory) == "synthetic memory");
}

TEST(zip_reader_refuses_a_zip64_extensible_sector_during_preflight)
{
    fixture f;
    zip_file(f.zip, {{"one", "synthetic"}}, MZ_ZIP_FLAG_WRITE_ZIP64);
    {
        archive::zip_reader fixed;
        CHECK(fixed.open(f.zip) == archive::zip_open::success);
    }
    auto bytes = read(f.zip);
    const auto end = bytes.find("PK\x06\x06");
    CHECK(end != bytes.npos && bytes.size() >= end + 56);
    if (end == bytes.npos || bytes.size() < end + 56) return;
    bytes[end + 4] = 45;
    bytes.insert(end + 56, 1, '\0');
    write(f.zip, bytes);
    archive::zip_reader extended;
    // An invalid trailer must win over a later central-directory budget check.
    CHECK(extended.open(f.zip, {.entries = 0}) == archive::zip_open::invalid);
    CHECK(extended.count() == 0);
}

TEST(roster_save_cancels_during_compressed_reads_without_output)
{
    fixture f;
    padded_deflate_zip(f.zip, 40000);
    archive::zip_reader zip;
    CHECK(zip.open(f.zip) == archive::zip_open::success);
    size_t output{};
    const auto sink = [](void* state, mz_uint64, const void*, size_t size) -> size_t
        { *static_cast<size_t*>(state) += size; return size; };
    unsigned reads{};
    const auto start = GetTickCount64();
    CHECK(!zip.extract(0, sink, &output, [&] { return ++reads == 3; }));
    CHECK(reads == 3 && output == 0);
    CHECK(GetTickCount64() - start < 2000);
    CHECK(zip.extract(0, sink, &output)); // The synthetic deflate stream is valid.
    CHECK(output == 9);
}

TEST(roster_save_cancelled_import_leaves_no_published_save)
{
    fixture f;
    zip_file(f.zip, {{std::string(first) + "/SAVE_000.dat", std::string(2 << 20, 'x')}});
    unsigned reads{};
    const auto result = rosters::install(f.target, f.zip, true, {}, {}, false, false, false,
        [&] { return ++reads >= 6; });
    CHECK(result.error == "cancelled" && result.installed == 0);
    CHECK(!fs::exists(f.target / first));
    CHECK(rosters::list(f.target).saves.empty());
}

TEST(roster_save_restores_orphan_metadata_after_publish_failure)
{
    fixture f;
    write(f.source / first / "SAVE_000.dat", "synthetic");
    write(f.target / meta / "param.bin", param("orphan"));
    show23::input_paths::handle pinned;
    const auto result = rosters::install(f.target, f.source, false, {}, {}, false, false, false, [&]
    {
        if (!pinned && fs::exists(f.target))
            for (const auto& item : fs::directory_iterator(f.target))
            {
                const auto file = item.path() / first / "SAVE_000.dat";
                std::error_code ec;
                if (item.path().filename().string().starts_with(".roster-") && fs::file_size(file, ec) == 9 && !ec)
                    pinned = show23::input_paths::handle(CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ,
                        nullptr, OPEN_EXISTING, 0, nullptr));
            }
        return false;
    });
    CHECK(static_cast<bool>(pinned));
    CHECK(result.installed == 0 && result.skipped.size() == 1);
    CHECK(read(f.target / meta / "param.bin") == param("orphan"));
    CHECK(!fs::exists(f.target / first));
}

TEST(roster_save_flags_invalid_inventory_and_accepts_payload_only)
{
    fixture f;
    write(f.source / "rost0123456789abcdef" / "save_000.DAT", "synthetic");
    CHECK(rosters::install(f.target, f.source, false).installed == 1);
    CHECK(read(f.target / first / "SAVE_000.dat") == "synthetic");
    auto rows = rosters::list(f.target);
    CHECK(rows.saves.size() == 1 && !rows.saves.front().invalid && rows.saves.front().title == first);
    write(f.target / meta / "icon0.png", "icon");
    rows = rosters::list(f.target);
    CHECK(rows.saves.size() == 1 && rows.saves.front().invalid);
    CHECK(rosters::export_zip(f.target, first, f.zip).starts_with("missing-param:"));
    write(f.target / meta / "param.bin", param("valid"));
    write(f.target / first / "extra.txt", "unexpected");
    rows = rosters::list(f.target);
    CHECK(rows.saves.size() == 1 && rows.saves.front().invalid);
    CHECK(rosters::install(f.work / "other", f.target, false).error.starts_with("unexpected:"));
}

TEST(roster_save_creates_missing_target_and_imports_a_folder_pair)
{
    fixture f;
    write(f.source / first / "SAVE_000.dat", "fixture payload");
    write(f.source / meta / "icon0.png", "synthetic icon");
    write(f.source / meta / "param.bin", param("metadata"));
    CHECK(!fs::exists(f.target));
    const auto result = rosters::install(f.target, f.source, false);
    CHECK(result.error.empty());
    CHECK(result.installed == 1 && result.renamed == 0 && result.skipped.empty());
    CHECK(read(f.target / first / "SAVE_000.dat") == "fixture payload");
    CHECK(read(f.target / meta / "icon0.png") == "synthetic icon");
    CHECK(std::distance(fs::directory_iterator(f.target), fs::directory_iterator{}) == 2);
}

TEST(roster_save_discards_staging_from_an_interrupted_copy)
{
    fixture f;
    const auto stage = f.target / ".roster-0123456789abcdef";
    write(stage / first / "SAVE_000.dat", "interrupted");
    write(f.target / ".roster-unrelated" / "keep", "unrelated");
    write(f.source / first / "SAVE_000.dat", "complete");
    const auto listed = rosters::list(f.target);
    CHECK(listed.error.empty() && listed.saves.empty());

    const auto result = rosters::install(f.target, f.source, false);
    CHECK(result.installed == 1 && result.renamed == 0);
    CHECK(read(f.target / first / "SAVE_000.dat") == "complete");
    CHECK(!fs::exists(stage));
    CHECK(read(f.target / ".roster-unrelated" / "keep") == "unrelated");
}

TEST(roster_save_keeps_a_published_payload_when_reinstalling_without_metadata)
{
    fixture f;
    const auto stage = f.target / ".roster-0123456789abcdef";
    write(stage / meta / "old", "interrupted metadata");
    write(f.target / first / "SAVE_000.dat", "already playable");
    write(f.source / first / "SAVE_000.dat", "reinstall");
    write(f.source / meta / "param.bin", param("matching metadata"));
    const auto listed = rosters::list(f.target);
    CHECK(listed.error.empty() && listed.saves.size() == 1 && listed.saves[0].name == first);
    const auto clash = rosters::install(f.target, f.source, false);
    CHECK(clash.clashes == std::vector<std::string>{first});
    CHECK(!fs::exists(stage));
    CHECK(read(f.target / first / "SAVE_000.dat") == "already playable");

    const auto result = rosters::install(f.target, f.source, false, clash.clashes);
    CHECK(result.installed == 1 && result.renamed == 1);
    CHECK(!fs::exists(f.target / meta));
    CHECK(!fs::exists(stage));
    CHECK(read(f.target / first / "SAVE_000.dat") == "already playable");
    const auto saves = rosters::list(f.target);
    CHECK(saves.saves.size() == 2);
    for (const auto& save : saves.saves)
        if (save.name != first)
        {
            CHECK(read(f.target / save.name / "SAVE_000.dat") == "reinstall");
            CHECK(read(f.target / (save.name + ".sce_sys") / "param.bin") == param("matching metadata"));
        }
}

TEST(roster_save_reinstalls_over_metadata_from_an_interrupted_publish)
{
    fixture f;
    const auto stage = f.target / ".roster-0123456789abcdef";
    write(stage / first / "SAVE_000.dat", "interrupted");
    write(f.target / meta / "old", "unmatched metadata");
    write(f.source / first / "SAVE_000.dat", "reinstall");
    write(f.source / meta / "param.bin", param("matching metadata"));
    CHECK(rosters::payload_folder(f.target, first).empty());
    const auto listed = rosters::list(f.target);
    CHECK(listed.error.empty() && listed.saves.size() == 1);
    CHECK(listed.saves.size() == 1 && listed.saves[0].incomplete && listed.saves[0].name == first);

    const auto result = rosters::install(f.target, f.source, false);
    CHECK(result.installed == 1 && result.renamed == 0);
    CHECK(read(f.target / first / "SAVE_000.dat") == "reinstall");
    CHECK(read(f.target / meta / "param.bin") == param("matching metadata"));
    CHECK(!fs::exists(f.target / meta / "old"));
    CHECK(!fs::exists(stage));
}

TEST(roster_save_imports_valid_zip_with_one_wrapper_and_reports_case_normalization)
{
    fixture f;
    zip_file(f.zip, {{"Shared Rosters/", ""}, {"Shared Rosters/rost0123456789abcdef/SAVE_000.dat", "fixture"},
        {"Shared Rosters/rost0123456789abcdef.SCE_SYS/param.bin", param("synthetic metadata")}});
    const auto result = rosters::install(f.target, f.zip, true);
    CHECK(result.error.empty());
    CHECK(result.installed == 1 && result.normalized == 1 && result.renamed == 0);
    CHECK(fs::directory_iterator(f.target)->path().filename().string().starts_with("ROST"));
    CHECK(read(f.target / first / "SAVE_000.dat") == "fixture");
    CHECK(read(f.target / meta / "param.bin") == param("synthetic metadata"));
    const auto listed = rosters::list(f.target);
    CHECK(listed.saves.size() == 1 && listed.saves[0].title == "synthetic metadata");
    CHECK(listed.saves[0].mtime > 0);
}

TEST(roster_save_installs_several_saves_from_one_zip_and_summarizes_counts)
{
    fixture f;
    zip_file(f.zip, {{std::string(first) + "/SAVE_000.dat", "one"}, {std::string(second) + "/SAVE_000.dat", "two"}});
    const auto result = rosters::install(f.target, f.zip, true);
    CHECK(result.error.empty());
    CHECK(result.installed == 2 && result.renamed == 0 && result.skipped.empty());
    CHECK(read(f.target / first / "SAVE_000.dat") == "one");
    CHECK(read(f.target / second / "SAVE_000.dat") == "two");
}

TEST(roster_save_import_rejects_an_out_of_budget_zip_directory_declaration)
{
    fixture f;
    zip_file(f.zip, {{std::string(first) + "/SAVE_000.dat", "fixture"}});
    std::fstream file(f.zip, std::ios::in | std::ios::out | std::ios::binary);
    file.seekp(-10, std::ios::end);
    const char beyond_budget[] = {1, 0, 0, 1};
    file.write(beyond_budget, sizeof(beyond_budget));
    file.close();
    CHECK(rosters::install(f.target, f.zip, true).error == "limits");
    CHECK(!fs::exists(f.target));
}

TEST(roster_save_reports_clashes_before_writing_any_save)
{
    fixture f;
    write(f.target / "rost0123456789abcdef" / "SAVE_000.dat", "existing");
    write(f.source / first / "SAVE_000.dat", "new");
    write(f.source / second / "SAVE_000.dat", "another");
    // Cancelling the dialog sends no follow-up request.
    const auto offer = rosters::install(f.target, f.source, false);
    CHECK(offer.error.empty() && offer.installed == 0 && offer.clashes == std::vector<std::string>{first});
    CHECK(read(f.target / first / "SAVE_000.dat") == "existing");
    CHECK(!fs::exists(f.target / second));
    CHECK(std::distance(fs::directory_iterator(f.target), fs::directory_iterator{}) == 1);
}

TEST(roster_save_renames_both_folders_to_the_same_unused_slot)
{
    fixture f;
    write(f.target / first / "SAVE_000.dat", "existing payload");
    write(f.target / meta / "param.bin", param("existing metadata"));
    write(f.source / first / "SAVE_000.dat", "new");
    write(f.source / meta / "param.bin", param("new metadata"));
    const auto offer = rosters::install(f.target, f.source, false);
    CHECK(offer.clashes == std::vector<std::string>{first});
    const auto result = rosters::install(f.target, f.source, false, offer.clashes);
    CHECK(result.error.empty() && result.installed == 1 && result.renamed == 1);
    const auto listed = rosters::list(f.target);
    CHECK(listed.saves.size() == 2);
    const auto name = listed.saves[0].name == first ? listed.saves[1].name : listed.saves[0].name;
    CHECK(name != first && std::regex_match(name, std::regex("ROST[0-9A-F]{16}")));
    CHECK(read(f.target / name / "SAVE_000.dat") == "new");
    CHECK(read(f.target / (name + ".sce_sys") / "param.bin") == param("new metadata"));
    CHECK(read(f.target / meta / "param.bin") == param("existing metadata"));
}

TEST(roster_save_rechecks_new_clashes_before_an_approved_import)
{
    fixture f;
    write(f.target / first / "SAVE_000.dat", "existing");
    write(f.source / first / "SAVE_000.dat", "incoming one");
    write(f.source / second / "SAVE_000.dat", "incoming two");
    const auto offer = rosters::install(f.target, f.source, false);
    write(f.target / second / "SAVE_000.dat", "late arrival");
    const auto result = rosters::install(f.target, f.source, false, offer.clashes);
    CHECK(result.clashes.size() == 2 && result.installed == 0);
    CHECK(read(f.target / second / "SAVE_000.dat") == "late arrival");
}

TEST(roster_save_rejects_parent_absolute_and_device_paths_in_zip)
{
    fixture f;
    for (const auto name : {"ROST0123456789ABCDEF/../fixture", "C:/fixture", "ROST0123456789ABCDEF/CON.txt"})
    {
        zip_file(f.zip, {{name, "fixture"}});
        CHECK(rosters::install(f.target, f.zip, true).error == "unsafe");
        CHECK(!fs::exists(f.target));
    }
}

TEST(roster_save_rejects_wrong_names_extra_entries_orphan_metadata_and_empty_payloads)
{
    fixture f;
    for (const auto& [path, reason] : std::vector<std::pair<std::string, std::string>>{
        {"ROST000000000000000Z/SAVE_000.dat", "layout"}, {"Readme.txt", "layout"}, {"wrapper/deeper/data", "layout"},
        {std::string(meta) + "/param.bin", "orphan"}})
    {
        zip_file(f.zip, {{path, path.ends_with("param.bin") ? param("fixture") : "fixture"}});
        CHECK(rosters::install(f.target, f.zip, true).error == reason);
        CHECK(!fs::exists(f.target));
    }
    fs::create_directories(f.source / first);
    CHECK(rosters::install(f.target, f.source, false).error == "empty");
    write(f.source / first / "SAVE_000.dat", "");
    CHECK(rosters::install(f.target, f.source, false).error == "empty");
    write(f.source / first / "SAVE_000.dat", "fixture");
    write(f.source / "Readme.txt", "other entry");
    CHECK(rosters::install(f.target, f.source, false).error == "layout");
}

TEST(roster_save_refuses_unlisted_files_before_copying)
{
    fixture f;
    for (int i = 0; i < 256; ++i) write(f.source / first / std::to_string(i), "x");
    write(f.source / meta / "param.bin", param("x"));
    CHECK(rosters::install(f.target, f.source, false).error.starts_with("unexpected:"));
    fs::remove(f.source / first / "0");
    fs::resize_file(f.source / first / "1", 64ull * 1024 * 1024);
    CHECK(rosters::install(f.target, f.source, false).error.starts_with("unexpected:"));
    CHECK(!fs::exists(f.target));
}

TEST(roster_save_export_round_trip_keeps_both_folders_byte_identical)
{
    fixture f;
    write(f.source / first / "SAVE_000.dat", "ab\0cd"sv);
    write(f.source / meta / "param.bin", param("metadata"));
    const auto installed = rosters::install(f.target, f.source, false);
    CHECK(installed.installed == 1);
    CHECK(rosters::export_zip(f.target, first, f.zip).empty());
    const auto other = f.work / "other";
    const auto imported = rosters::install(other, f.zip, true);
    CHECK(imported.error.empty() && imported.installed == 1);
    CHECK(read(other / first / "SAVE_000.dat") == "ab\0cd"sv);
    CHECK(read(other / meta / "param.bin") == param("metadata"));
    CHECK(rosters::export_zip(f.target, "../escape", f.zip) == "missing");
    CHECK(rosters::export_zip(f.target, first, f.zip) == "exists");
}

TEST(roster_save_reads_bounded_param_fields_and_uses_fallback_for_invalid_data)
{
    std::string bytes(1328, '\0');
    bytes.replace(0, 14, "Fixture Lineup");
    bytes.replace(1288, 4, "\x00\xf1\x53\x65"sv);
    auto details = rosters::parse_param(bytes);
    CHECK(details.title == "Fixture Lineup" && details.mtime == 1700000000);
    CHECK(rosters::parse_param("short").title.empty());
    const auto overlong = rosters::parse_param(std::string(128, 'X') + bytes.substr(128));
    CHECK(overlong.title.empty() && overlong.mtime == 1700000000);
    bytes[0] = '\xff';
    CHECK(rosters::parse_param(bytes).title.empty());
    CHECK(rosters::parse_param(std::string(1328, '\xff')).mtime == 0);
}

TEST(roster_save_target_is_available_only_to_a_game_with_the_descriptor)
{
    fixture f;
    CHECK(rosters::folder(f.work, games::show23) == f.work / "data/profiles/default/engine/user/savedata/1/CUSA35521");
    CHECK(rosters::folder(f.work, games::show20).empty());
    CHECK(rosters::folder(f.work, games::show20).empty());
}

TEST(roster_save_removal_refuses_an_active_game_and_invalid_slot)
{
    fixture f;
    write(f.target / first / "SAVE_000.dat", "fixture");
    CHECK(rosters::remove(f.target, first, true) == "playing");
    CHECK(rosters::remove(f.target, "../escape", false) == "missing");
    CHECK(read(f.target / first / "SAVE_000.dat") == "fixture");
}

TEST(roster_save_import_does_not_require_an_idle_runtime)
{
    fixture f;
    write(f.source / first / "SAVE_000.dat", "fixture during Play");
    const parts::runtime_lease playing(f.work, false);
    CHECK(playing);
    const parts::runtime_lease idle(f.work, true);
    CHECK(!idle && idle.busy());
    CHECK(rosters::install(f.target, f.source, false).installed == 1);
    CHECK(read(f.target / first / "SAVE_000.dat") == "fixture during Play");
}

TEST(roster_save_listing_does_not_take_the_runtime_lease_during_play_start)
{
    fixture f;
    write(f.target / first / "SAVE_000.dat", "fixture");
    const auto lock_file = f.work / "manifests/runtime.lock";
    const rosters::library store{f.target, {}};

    // Play is already marked active, but its worker has yet to take the shared runtime lease.
    const auto during_start = rosters::list_for_install(f.work, store, true);
    CHECK(during_start.running && during_start.rosters.saves.size() == 1);
    CHECK(!fs::exists(lock_file));

    const auto idle = rosters::list_for_install(f.work, store, false);
    CHECK(!idle.running && idle.rosters.saves.size() == 1);
    CHECK(fs::exists(lock_file));

    const parts::runtime_lease other_launcher(f.work, false);
    CHECK(other_launcher);
    const auto shared = rosters::list_for_install(f.work, store, false);
    CHECK(shared.running && shared.rosters.saves.size() == 1);
}

TEST(roster_save_recycles_the_payload_and_the_optional_metadata)
{
    fixture f;
    write(f.target / first / "SAVE_000.dat", "fixture");
    write(f.target / meta / "param.bin", param("fixture"));
    CHECK(rosters::remove(f.target, first, false).empty());
    CHECK(fs::is_empty(f.target));
}

TEST(roster_save_recycles_metadata_without_a_payload)
{
    fixture f;
    write(f.target / meta / "param.bin", param("fixture"));
    CHECK(rosters::remove(f.target, first, true) == "playing");
    CHECK(fs::exists(f.target / meta));
    CHECK(rosters::remove(f.target, first, false).empty());
    CHECK(fs::is_empty(f.target));
}

TEST(show24_roster_save_install_list_export_and_remove)
{
    fixture f;
    const auto target = rosters::folder(f.work, games::show24);
    CHECK(target == f.work / "data/profiles/default/engine/user/savedata/1/CUSA43942");
    if (target.empty()) return;
    write(f.source / first / "SAVE_000.dat", "Synthetic Show24 lineup");
    std::string param(1328, '\0');
    param.replace(0, 14, "Fixture Show24");
    write(f.source / meta / "param.bin", param);
    CHECK(rosters::install(target, f.source, false).installed == 1);
    const auto listing = rosters::list(target);
    CHECK(listing.error.empty() && listing.saves.size() == 1);
    if (listing.saves.empty()) return;
    CHECK(listing.saves[0].title == "Fixture Show24");
    CHECK(rosters::export_zip(target, first, f.zip).empty());
    CHECK(rosters::install(f.work / "roundtrip", f.zip, true).installed == 1);
    CHECK(read(f.work / "roundtrip" / first / "SAVE_000.dat") == "Synthetic Show24 lineup");
    CHECK(rosters::remove(target, first, false).empty());
    CHECK(rosters::list(target).saves.empty());
}

TEST(show24_roster_library_keeps_one_active_and_exports_both_states)
{
    fixture f;
    const auto store = rosters::folders(f.work, games::show24);
    CHECK(store.active == f.work / "data/profiles/default/engine/user/savedata/1/CUSA43942");
    CHECK(store.inactive == f.work / "data/profiles/default/engine/roster-saves-inactive/CUSA43942");
    CHECK(games::show23.roster_saves && !games::show23.roster_saves->single_active);
    write(f.source / first / "SAVE_000.dat", "one");
    write(f.source / meta / "param.bin", param("first metadata"));
    CHECK(rosters::install(store, f.source, false).installed == 1);
    CHECK(read(store.active / first / "SAVE_000.dat") == "one");
    const auto source2 = f.work / "second-source";
    write(source2 / second / "SAVE_000.dat", "two");
    write(source2 / (std::string(second) + ".sce_sys") / "param.bin", param("second metadata"));
    CHECK(rosters::install(store, source2, false).needs_choice);
    CHECK(!fs::exists(store.inactive / second));
    CHECK(rosters::install(store, source2, false, {}, rosters::install_mode::inactive).installed == 1);
    CHECK(rosters::list(store).saves.size() == 2);
    CHECK(rosters::export_zip(store, second, true, f.zip).empty());
    CHECK(rosters::make_active(store, second, false).empty());
    CHECK(read(store.active / second / "SAVE_000.dat") == "two");
    CHECK(read(store.inactive / first / "SAVE_000.dat") == "one");
    CHECK(!fs::exists(store.active / first) && !fs::exists(store.active / meta));
    CHECK(rosters::export_zip(store, second, false, f.work / "active.zip").empty());
    CHECK(rosters::remove(store, first, true, false).empty());
    CHECK(rosters::remove(store, second, false, false).empty());
    CHECK(rosters::list(store).saves.empty());
}

TEST(show24_roster_library_checks_clashes_in_both_folders_and_blocks_running_changes)
{
    fixture f;
    const auto store = rosters::folders(f.work, games::show24);
    write(f.source / first / "SAVE_000.dat", "one");
    CHECK(rosters::install(store, f.source, false).installed == 1);
    const auto offer = rosters::install(store, f.source, false, {}, rosters::install_mode::inactive, true);
    CHECK(offer.clashes == std::vector<std::string>{first});
    const auto copy = rosters::install(store, f.source, false, offer.clashes, rosters::install_mode::inactive, true);
    CHECK(copy.installed == 1 && copy.renamed == 1);
    const auto all = rosters::list(store, true);
    CHECK(all.saves.size() == 2);
    const auto inactive = std::ranges::find_if(all.saves, [](const auto& row) { return !row.active; });
    CHECK(inactive != all.saves.end());
    if (inactive == all.saves.end()) return;
    CHECK(rosters::make_active(store, inactive->name, true) == "playing");
    CHECK(rosters::park(store, first, true) == "playing");
    CHECK(rosters::remove(store, inactive->name, true, true) == "playing");
    CHECK(rosters::install(store, f.source, false, {}, rosters::install_mode::active, true).error == "playing");
    CHECK(rosters::park(store, first, false).empty());
    CHECK(rosters::list(store).saves.size() == 2);
    CHECK(rosters::install(store, f.source, false, {}, rosters::install_mode::inactive).clashes == std::vector<std::string>{first});
    CHECK(rosters::list(store).saves.size() == 2);
}

TEST(show24_roster_library_resolves_several_manually_active_saves)
{
    fixture f;
    const auto store = rosters::folders(f.work, games::show24);
    write(store.active / first / "SAVE_000.dat", "one");
    write(store.active / second / "SAVE_000.dat", "two");
    CHECK(rosters::list(store).multiple_active);
    CHECK(rosters::make_active(store, second, false).empty());
    const auto after = rosters::list(store);
    CHECK(after.saves.size() == 2 && !after.multiple_active);
    CHECK(read(store.active / second / "SAVE_000.dat") == "two");
    CHECK(read(store.inactive / first / "SAVE_000.dat") == "one");
}

TEST(show24_roster_library_recovers_each_park_and_publish_move)
{
    for (const char direction : {'P', 'A'}) for (unsigned step = 0; step <= 2; ++step)
    {
        fixture f;
        const auto store = rosters::folders(f.work, games::show24);
        const auto source = direction == 'A' ? store.inactive : store.active;
        const auto target = direction == 'A' ? store.active : store.inactive;
        write(source / first / "SAVE_000.dat", "complete payload");
        write(source / meta / "param.bin", param("matching metadata"));
        fs::create_directories(target);
        write(store.inactive / ".roster-transfer", std::string(1, direction) + "1 " + first);
        if (step >= 1) fs::rename(source / (direction == 'A' ? meta : first), target / (direction == 'A' ? meta : first));
        if (step >= 2) fs::rename(source / (direction == 'A' ? first : meta), target / (direction == 'A' ? first : meta));
        const auto recovered = rosters::list(store);
        CHECK(recovered.error.empty() && recovered.saves.size() == 1);
        CHECK(read(target / first / "SAVE_000.dat") == "complete payload");
        CHECK(read(target / meta / "param.bin") == param("matching metadata"));
        CHECK(!fs::exists(source / first) && !fs::exists(source / meta));
        CHECK(!fs::exists(store.inactive / ".roster-transfer"));
        CHECK(rosters::list(store).saves.size() == 1);
    }
}

TEST(show24_roster_library_recovers_each_make_active_swap_boundary)
{
    for (unsigned step = 0; step <= 6; ++step)
    {
        fixture f;
        const auto store = rosters::folders(f.work, games::show24);
        const auto second_meta = std::string(second) + ".sce_sys";
        write(store.active / first / "SAVE_000.dat", "old");
        write(store.active / meta / "param.bin", param("old metadata"));
        write(store.inactive / second / "SAVE_000.dat", "new");
        write(store.inactive / second_meta / "param.bin", param("new metadata"));
        write(store.inactive / ".roster-choice", std::string("A0 ") + second);
        if (step >= 1) write(store.inactive / ".roster-transfer", std::string("P1 ") + first);
        if (step >= 2) fs::rename(store.active / first, store.inactive / first);
        if (step >= 3) fs::rename(store.active / meta, store.inactive / meta);
        if (step >= 4) { fs::remove(store.inactive / ".roster-transfer"); write(store.inactive / ".roster-transfer", std::string("A1 ") + second); }
        if (step >= 5) fs::rename(store.inactive / second_meta, store.active / second_meta);
        if (step >= 6) fs::rename(store.inactive / second, store.active / second);
        const auto after = rosters::list(store);
        CHECK(after.error.empty() && after.saves.size() == 2 && !after.multiple_active);
        CHECK(read(store.active / second / "SAVE_000.dat") == "new");
        CHECK(read(store.active / second_meta / "param.bin") == param("new metadata"));
        CHECK(read(store.inactive / first / "SAVE_000.dat") == "old");
        CHECK(read(store.inactive / meta / "param.bin") == param("old metadata"));
        CHECK(!fs::exists(store.active / first) && !fs::exists(store.inactive / second));
        CHECK(!fs::exists(store.inactive / ".roster-choice") && !fs::exists(store.inactive / ".roster-transfer"));
    }
}

TEST(show24_roster_library_refuses_unsafe_or_conflicting_recovery_records)
{
    fixture f;
    const auto store = rosters::folders(f.work, games::show24);
    write(store.active / first / "SAVE_000.dat", "original");
    write(store.inactive / first / "SAVE_000.dat", "manual duplicate");
    write(store.inactive / ".roster-transfer", std::string("P0 ") + first);
    CHECK(!rosters::list(store).error.empty());
    CHECK(read(store.active / first / "SAVE_000.dat") == "original");
    CHECK(read(store.inactive / first / "SAVE_000.dat") == "manual duplicate");
    write(store.inactive / ".roster-transfer", "A0 ../../outside");
    CHECK(rosters::list(store).error == "recovery");
    CHECK(read(store.active / first / "SAVE_000.dat") == "original");
}

TEST(show24_roster_library_recovers_each_install_as_active_publish_move)
{
    for (unsigned step = 0; step <= 2; ++step)
    {
        fixture f;
        const auto store = rosters::folders(f.work, games::show24);
        const auto stage = store.inactive / ".roster-0123456789abcdef";
        const auto second_meta = std::string(second) + ".sce_sys";
        write(store.active / first / "SAVE_000.dat", "old active");
        write(stage / second / "SAVE_000.dat", "incoming");
        write(stage / second_meta / "param.bin", param("incoming metadata"));
        write(store.inactive / ".roster-publish", std::string("0123456789abcdef ") + second + " " + second + " 3");
        if (step >= 1) fs::rename(stage / second_meta, store.inactive / second_meta);
        if (step >= 2) fs::rename(stage / second, store.inactive / second);
        const auto after = rosters::list(store);
        CHECK(after.error.empty() && after.saves.size() == 2 && !after.multiple_active);
        CHECK(read(store.active / second / "SAVE_000.dat") == "incoming");
        CHECK(read(store.active / second_meta / "param.bin") == param("incoming metadata"));
        CHECK(read(store.inactive / first / "SAVE_000.dat") == "old active");
        CHECK(!fs::exists(store.inactive / second) && !fs::exists(store.active / first));
        CHECK(!fs::exists(stage) && !fs::exists(store.inactive / ".roster-publish"));
    }
}

TEST(show24_roster_library_defers_active_recovery_while_playing)
{
    fixture f;
    const auto store = rosters::folders(f.work, games::show24);
    write(store.active / first / "SAVE_000.dat", "playing");
    write(store.inactive / ".roster-transfer", std::string("P0 ") + first);
    CHECK(rosters::list(store, true).error == "playing");
    CHECK(read(store.active / first / "SAVE_000.dat") == "playing");
    CHECK(rosters::list(store).error.empty());
    CHECK(read(store.inactive / first / "SAVE_000.dat") == "playing");
}

TEST(roster_save_recycle_refusal_restores_both_folders)
{
    fixture f;
    write(f.target / first / "SAVE_000.dat", "keep payload");
    write(f.target / meta / "param.bin", param("keep metadata"));
    // The payload can move, but the pinned metadata directory cannot. The whole pair must return.
    const auto pinned = show23::input_paths::inspect(f.target / meta);
    CHECK(pinned.directory);
    CHECK(rosters::remove(f.target, first, false) == "recycle");
    CHECK(read(f.target / first / "SAVE_000.dat") == "keep payload");
    CHECK(read(f.target / meta / "param.bin") == param("keep metadata"));
    CHECK(std::distance(fs::directory_iterator(f.target), fs::directory_iterator{}) == 2);
}

TEST(roster_save_recovers_each_interrupted_recycle_staging_move)
{
    for (unsigned step = 0; step <= 2; ++step)
    {
        fixture f;
        const auto stage = f.target / ".roster-remove-0123456789abcdef";
        write(f.target / first / "SAVE_000.dat", "keep payload");
        write(f.target / meta / "param.bin", param("keep metadata"));
        fs::create_directory(stage);
        if (step >= 1) fs::rename(f.target / first, stage / first);
        if (step >= 2) fs::rename(f.target / meta, stage / meta);
        const auto restored = rosters::list(f.target);
        CHECK(restored.error.empty() && restored.saves.size() == 1);
        CHECK(read(f.target / first / "SAVE_000.dat") == "keep payload");
        CHECK(read(f.target / meta / "param.bin") == param("keep metadata"));
        CHECK(!fs::exists(stage));
    }
}

TEST(show24_roster_long_paths_rename_and_recycle_refusal_preserves_the_pair)
{
    fixture f;
    auto install = f.work;
    while ((rosters::folders(install, games::show24).active / first).native().size() < MAX_PATH)
        install /= "long-path-padding";
    const auto store = rosters::folders(install, games::show24);
    CHECK((store.active / first).native().size() >= MAX_PATH);
    write(store.active / first / "SAVE_000.dat", "long payload");
    write(store.active / meta / "param.bin", param("long metadata"));
    CHECK(rosters::park(store, first, false).empty());
    CHECK(rosters::make_active(store, first, false).empty());
    CHECK(rosters::remove(store, first, false, false) == "pathTooLong");
    CHECK(read(store.active / first / "SAVE_000.dat") == "long payload");
    CHECK(read(store.active / meta / "param.bin") == param("long metadata"));
    CHECK(!fs::exists(store.inactive / first) && !fs::exists(store.inactive / meta));
}

TEST(show24_roster_remove_names_a_path_too_long_for_the_recycle_bin)
{
    // An inactive save's deepest staged member is <install>\data\...\roster-saves-inactive\CUSA43942\
    // .roster-remove-<16 hex>\<slot>.sce_sys\icon0.png: 132 characters past the install folder.
    for (const std::size_t length : {128u, 127u})
    {
        fixture f;
        // Measure the long form: TEMP can be an 8.3 alias (as on a hosted CI runner) that the
        // launcher sees in full, which would move the boundary by a few characters.
        std::wstring long_work(32768, L'\0');
        long_work.resize(GetLongPathNameW(f.work.c_str(), long_work.data(), static_cast<DWORD>(long_work.size())));
        CHECK(!long_work.empty());
        if (long_work.empty()) continue;
        const fs::path work(long_work);
        const auto base = work.native().size() + 1;
        CHECK(base < length);
        if (base >= length) continue;
        const auto install = work / std::wstring(length - base, L'p');
        CHECK(install.native().size() == length);
        const auto store = rosters::folders(install, games::show24);
        write(store.inactive / first / "SAVE_000.dat", "kept payload");
        write(store.inactive / meta / "param.bin", param("kept metadata"));
        write(store.inactive / meta / "icon0.png", "kept icon");
        const auto result = rosters::remove(store, first, true, false);
        if (length == 128)
        {
            CHECK(result == "pathTooLong");
            CHECK(read(store.inactive / first / "SAVE_000.dat") == "kept payload");
            CHECK(read(store.inactive / meta / "param.bin") == param("kept metadata"));
            CHECK(read(store.inactive / meta / "icon0.png") == "kept icon");
            // Refused before the removal folder is made.
            for (const auto& item : fs::directory_iterator(show23::input_paths::extended(store.inactive)))
                CHECK(!item.path().filename().native().starts_with(L".roster-remove-"));
        }
        else
        {
            // The launcher's own length check lets this one through. Whether the Shell then recycles it depends
            // on the Recycle Bin of the machine (a hosted CI runner refused it), so either outcome is accepted.
            CHECK(result.empty() || result == "recycle");
            if (result.empty())
            {
                CHECK(!fs::exists(show23::input_paths::extended(store.inactive / first)));
                CHECK(!fs::exists(show23::input_paths::extended(store.inactive / meta)));
            }
            else
            {
                CHECK(read(store.inactive / first / "SAVE_000.dat") == "kept payload");
                CHECK(read(store.inactive / meta / "icon0.png") == "kept icon");
            }
        }
    }
}

TEST(show23_roster_removal_recovery_waits_until_play_stops)
{
    fixture f;
    const auto store = rosters::folders(f.work, games::show23);
    const auto stage = store.active / ".roster-remove-0123456789abcdef";
    write(stage / first / "SAVE_000.dat", "pending removal");
    write(f.source / second / "SAVE_000.dat", "incoming");
    CHECK(rosters::list(store, true).saves.empty());
    CHECK(!fs::exists(store.active / first));
    CHECK(rosters::install(store, f.source, false, {}, rosters::install_mode::automatic, true).error == "playing");
    CHECK(!fs::exists(store.active / first) && !fs::exists(store.active / second));
    CHECK(rosters::list(store).saves.size() == 1);
    CHECK(read(store.active / first / "SAVE_000.dat") == "pending removal");
}

TEST(show24_activation_recovers_pending_removal_before_parking_the_active_set)
{
    fixture f;
    const auto store = rosters::folders(f.work, games::show24);
    const auto stage = store.active / ".roster-remove-0123456789abcdef";
    write(stage / first / "SAVE_000.dat", "old active");
    write(store.inactive / second / "SAVE_000.dat", "chosen");
    CHECK(rosters::make_active(store, second, false).empty());
    const auto after = rosters::list(store);
    CHECK(after.error.empty() && after.saves.size() == 2 && !after.multiple_active);
    CHECK(read(store.active / second / "SAVE_000.dat") == "chosen");
    CHECK(read(store.inactive / first / "SAVE_000.dat") == "old active");
    CHECK(!fs::exists(store.active / first));
}


TEST(show24_roster_memory_is_untouched_by_import_park_activate_export_and_remove)
{
    fixture f;
    const auto store = rosters::folders(f.work, games::show24);
    const auto memory = store.active.parent_path() / "CUSA43942.memory" / "memory.dat";
    write(memory, "synthetic memory");
    write(f.source / first / "SAVE_000.dat", "synthetic");
    CHECK(rosters::install(store, f.source, false).installed == 1);
    CHECK(rosters::list(store).saves.size() == 1);
    CHECK(rosters::park(store, first, false).empty());
    CHECK(rosters::make_active(store, first, false).empty());
    CHECK(rosters::export_zip(store, first, false, f.zip).empty());
    CHECK(rosters::remove(store, first, false, false).empty());
    CHECK(read(memory) == "synthetic memory");
}


TEST(show24_invalid_inventory_still_counts_as_an_active_payload)
{
    fixture f;
    const auto store = rosters::folders(f.work, games::show24);
    write(store.active / first / "SAVE_000.dat", "existing");
    write(store.active / first / "extra.txt", "unexpected");
    write(f.source / second / "SAVE_000.dat", "incoming");
    const auto offered = rosters::install(store, f.source, false);
    CHECK(offered.needs_choice && offered.installed == 0);
    CHECK(read(store.active / first / "SAVE_000.dat") == "existing");
    CHECK(!fs::exists(store.active / second));
    write(store.active / second / "SAVE_000.dat", "manual second");
    CHECK(rosters::list(store).multiple_active);
}


TEST(roster_save_case_sensitive_folder_cannot_export_duplicate_canonical_files)
{
    fixture f;
    const auto payload = f.source / first;
    fs::create_directories(payload);
    show23::input_paths::handle directory(CreateFileW(payload.c_str(), FILE_WRITE_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    DWORD flags = 1; // FILE_CS_FLAG_CASE_SENSITIVE_DIR, FileCaseSensitiveInfo.
    if (!SetFileInformationByHandle(directory.get(), static_cast<FILE_INFO_BY_HANDLE_CLASS>(23), &flags, sizeof(flags)))
    {
        std::printf("  SKIP  case-sensitive directories unavailable (%lu)\n", GetLastError());
        return;
    }
    write(payload / "SAVE_000.dat", "first");
    write(payload / "save_000.DAT", "second");
    CHECK(std::distance(fs::directory_iterator(payload), fs::directory_iterator{}) == 2);
    CHECK(rosters::install(f.target, f.source, false).error.starts_with("unexpected:"));
    const auto listed = rosters::list(f.source);
    CHECK(listed.saves.size() == 1 && listed.saves.front().invalid);
    CHECK(rosters::export_zip(f.source, first, f.zip).starts_with("unexpected:"));
    CHECK(!fs::exists(f.zip));
}

TEST(roster_save_reads_valid_enumerated_metadata_name_on_case_sensitive_directory)
{
    fixture f;
    write(f.target / first / "SAVE_000.dat", "synthetic");
    fs::create_directories(f.target / meta);
    show23::input_paths::handle directory(CreateFileW((f.target / meta).c_str(), FILE_WRITE_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    DWORD flags = 1;
    if (!SetFileInformationByHandle(directory.get(), static_cast<FILE_INFO_BY_HANDLE_CLASS>(23), &flags, sizeof(flags)))
    {
        std::printf("  SKIP  case-sensitive directories unavailable (%lu)\n", GetLastError());
        return;
    }
    write(f.target / meta / "Param.BIN", param("enumerated title"));
    const auto listed = rosters::list(f.target);
    CHECK(listed.saves.size() == 1);
    if (!listed.saves.empty()) CHECK(!listed.saves[0].invalid && listed.saves[0].title == "enumerated title");
}

TEST(roster_save_orphan_replacement_completes_when_folder_ids_change_on_move)
{
    // FAT32 and exFAT give a moved folder a new identity; ReFS (including Dev Drive) does not
    // guarantee a stable one, and unknown file systems are treated alike.
    for (const auto volume : {L"FAT32", L"exFAT", L"ReFS", L"UDF"})
    {
        fixture f;
        const moving_ids ids(volume);
        write(f.target / "rost0123456789abcdef.SCE_SYS" / "param.bin", param("old orphan"));
        write(f.source / first / "SAVE_000.dat", "new payload");
        write(f.source / meta / "param.bin", param("new title"));
        const auto result = rosters::install(f.target, f.source, false);
        CHECK(result.error.empty() && result.installed == 1 && result.renamed == 0 && result.skipped.empty());
        CHECK(!fs::exists(f.target / ".roster-orphan") && !backup_left(f.target));
        CHECK(read(f.target / first / "SAVE_000.dat") == "new payload");
        CHECK(read(f.target / meta / "param.bin") == param("new title"));
        const auto listed = rosters::list(f.target);
        CHECK(listed.error.empty() && listed.notice.empty() && listed.saves.size() == 1);
        CHECK(rosters::remove(f.target, first, false).empty()); // Later roster actions are not blocked.
    }
}

TEST(roster_save_orphan_identity_matching_is_unchanged_on_ntfs)
{
    // Real NTFS identities: the orphan replacement completes as before.
    {
        fixture f;
        write(f.target / meta / "param.bin", param("old orphan"));
        write(f.source / first / "SAVE_000.dat", "new payload");
        write(f.source / meta / "param.bin", param("new title"));
        const auto result = rosters::install(f.target, f.source, false);
        CHECK(result.error.empty() && result.installed == 1);
        CHECK(!fs::exists(f.target / ".roster-orphan") && !backup_left(f.target));
    }
    // On NTFS (named by the seam, then detected from the real volume) identities still decide:
    // with identities that move, the published payload no longer matches and recovery refuses.
    for (const auto volume : {L"NTFS", static_cast<const wchar_t*>(nullptr)})
    {
        fixture f;
        const moving_ids ids(volume);
        write(f.target / meta / "param.bin", param("old orphan"));
        write(f.source / first / "SAVE_000.dat", "new payload");
        write(f.source / meta / "param.bin", param("new title"));
        const auto result = rosters::install(f.target, f.source, false);
        CHECK(result.error.starts_with("journal:"));
        CHECK(fs::exists(f.target / ".roster-orphan") && backup_left(f.target));
    }
}

TEST(roster_save_refused_orphan_recovery_names_journal_and_backup_and_restores_the_backup)
{
    for (const auto mode : recovery_modes)
    {
        // The new payload is gone after quarantine: the backup can go back to its original name.
        orphan_crash crash;
        const auto ids = recovery_mode(mode);
        fs::rename(crash.original, crash.backup);
        fs::remove_all(crash.stage / first);
        const auto code = "journal-restore:" + crash.journal() + "|" + crash.backup_name();
        CHECK(rosters::list(crash.f.target).error == code);
        const rosters::library store{crash.f.target, {}};
        CHECK(rosters::restore_backup(store, crash.journal() + "x", false) == "changed");
        CHECK(rosters::restore_backup(store, crash.journal(), true) == "playing");
        CHECK(read(crash.f.target / ".roster-orphan") == crash.record);
        CHECK(read(crash.backup / "param.bin") == param("old orphan"));
        CHECK(rosters::restore_backup(store, crash.journal(), false).empty());
        CHECK(read(crash.original / "param.bin") == param("old orphan"));
        CHECK(std::ranges::any_of(fs::directory_iterator(crash.f.target), [&](const fs::directory_entry& item)
            { return item.path().filename() == crash.original.filename(); })); // The original spelling returns.
        CHECK(!fs::exists(crash.backup) && !fs::exists(crash.f.target / ".roster-orphan"));
        CHECK(read(crash.stage / meta / "param.bin") == param("new title")); // Staging is left as it was.
        const auto listed = rosters::list(crash.f.target);
        CHECK(listed.error.empty() && listed.saves.size() == 1 && listed.saves[0].incomplete);
    }
    for (const auto mode : recovery_modes)
    {
        // Interrupted after the backup went back: the way out only discards the journal.
        orphan_crash crash;
        const auto ids = recovery_mode(mode);
        fs::remove_all(crash.stage / first);
        CHECK(rosters::list(crash.f.target).error == "journal-restore:" + crash.journal() + "|" + crash.backup_name());
        CHECK(rosters::restore_backup({crash.f.target, {}}, crash.journal(), false).empty());
        CHECK(read(crash.original / "param.bin") == param("old orphan"));
        CHECK(!fs::exists(crash.f.target / ".roster-orphan"));
    }
    for (const auto mode : recovery_modes)
    {
        // The slot is occupied by something else: no way out, nothing is replaced.
        orphan_crash crash;
        const auto ids = recovery_mode(mode);
        fs::rename(crash.original, crash.backup);
        fs::remove_all(crash.stage / first);
        write(crash.original / "param.bin", param("external"));
        CHECK(rosters::list(crash.f.target).error == "journal:" + crash.journal() + "|" + crash.backup_name());
        CHECK(rosters::restore_backup({crash.f.target, {}}, crash.journal(), false) == "recovery");
        CHECK(read(crash.original / "param.bin") == param("external"));
        CHECK(read(crash.backup / "param.bin") == param("old orphan"));
        CHECK(read(crash.f.target / ".roster-orphan") == crash.record);
    }
    for (const auto mode : recovery_modes)
    {
        // A pending publish record rules out the way out; the refusal names it too.
        orphan_crash crash;
        const auto ids = recovery_mode(mode);
        fs::rename(crash.original, crash.backup);
        fs::remove_all(crash.stage / first);
        const auto record = std::string("0123456789abcdef ") + first + " " + first + " 1";
        write(crash.f.target / ".roster-publish", record);
        CHECK(rosters::list(crash.f.target).error == "journal:" + crash.journal() + "|" + crash.backup_name() + "|" +
            crash.publish_name());
        CHECK(rosters::restore_backup({crash.f.target, {}}, crash.journal(), false) == "recovery");
        CHECK(read(crash.f.target / ".roster-publish") == record);
        CHECK(read(crash.f.target / ".roster-orphan") == crash.record);
        CHECK(read(crash.backup / "param.bin") == param("old orphan"));
    }
    {
        // A damaged journal is named, with no backup and no way out.
        orphan_crash crash;
        write(crash.f.target / ".roster-orphan", "damaged");
        CHECK(rosters::list(crash.f.target).error == "journal:" + crash.journal() + "|");
        CHECK(rosters::restore_backup({crash.f.target, {}}, crash.journal(), false) == "recovery");
        CHECK(read(crash.original / "param.bin") == param("old orphan"));
    }
}

TEST(show24_roster_restore_backup_acts_only_on_the_named_library_folder)
{
    fixture f;
    const auto store = rosters::folders(f.work, games::show24);
    orphan_crash crash;
    // Move the crash fixture's roster folder into the inactive library.
    fs::create_directories(store.inactive.parent_path());
    fs::rename(crash.f.target, store.inactive);
    const auto inactive = show23::input_paths::inspect(store.inactive).path;
    fs::rename(inactive / crash.original.filename(), inactive / crash.backup.filename());
    fs::remove_all(inactive / crash.stage.filename() / first);
    const auto journal = utils::string::path_to_utf8(inactive / ".roster-orphan");
    CHECK(rosters::list(store).error == "journal-restore:" + journal + "|" +
        utils::string::path_to_utf8(inactive / crash.backup.filename()));
    CHECK(rosters::restore_backup(store, journal, false).empty());
    CHECK(read(store.inactive / crash.original.filename() / "param.bin") == param("old orphan"));
    CHECK(rosters::list(store).error.empty());
}

TEST(roster_save_retires_a_committed_orphan_backup_to_the_recycle_bin)
{
    // A unique nonce lets the test find this backup among the Recycle Bin's items.
    orphan_crash crash(versions::request_id());
    fs::rename(crash.original, crash.backup);
    fs::rename(crash.stage / meta, crash.f.target / meta);
    fs::rename(crash.stage / first, crash.f.target / first);
    const auto listed = rosters::list(crash.f.target);
    CHECK(listed.error.empty() && listed.notice.empty());
    CHECK(!fs::exists(crash.backup) && !fs::exists(crash.f.target / ".roster-orphan"));
    CHECK(recycled(crash.backup.filename().native()));
}

TEST(roster_save_keeps_an_orphan_backup_the_recycle_bin_refuses_and_reports_it)
{
    for (const bool shell_refuses : {true, false})
    {
        orphan_crash crash;
        fs::rename(crash.original, crash.backup);
        fs::rename(crash.stage / meta, crash.f.target / meta);
        fs::rename(crash.stage / first, crash.f.target / first);
        const auto linked = crash.backup / "linked";
        // A hard link is refused before the Shell runs; an open file inside the backup makes
        // the Shell refuse the move. Either way nothing is deleted.
        if (!shell_refuses) CHECK(CreateHardLinkW(linked.c_str(), (crash.backup / "param.bin").c_str(), nullptr));
        {
            show23::input_paths::location pinned;
            if (shell_refuses)
            {
                pinned = show23::input_paths::inspect(crash.backup / "param.bin");
                CHECK(pinned.present && !pinned.directory);
            }
            const auto listed = rosters::list(crash.f.target);
            CHECK(listed.error.empty() && listed.saves.size() == 1);
            CHECK(listed.notice == "backup-kept:" + crash.backup_name());
        }
        CHECK(read(crash.backup / "param.bin") == param("old orphan"));
        CHECK(shell_refuses || read(linked) == param("old orphan"));
        CHECK(!fs::exists(crash.f.target / ".roster-orphan"));
        // The import is complete and later actions are not blocked; the kept backup stays reported.
        const auto again = rosters::list(crash.f.target);
        CHECK(again.error.empty() && again.notice == "backup-kept:" + crash.backup_name());
        CHECK(read(crash.f.target / first / "SAVE_000.dat") == "new payload");
        write(crash.f.source / second / "SAVE_000.dat", "another");
        CHECK(rosters::install(crash.f.target, crash.f.source, false).installed == 1);
        CHECK(read(crash.backup / "param.bin") == param("old orphan"));
    }
}

TEST(roster_save_install_defers_orphan_and_publish_recovery_while_playing)
{
    {
        orphan_crash crash;
        fs::rename(crash.original, crash.backup);
        write(crash.f.source / second / "SAVE_000.dat", "incoming");
        const auto playing = rosters::install(crash.f.target, crash.f.source, false, {}, {}, false, false, true);
        CHECK(playing.error == "playing" && playing.installed == 0);
        CHECK(read(crash.f.target / ".roster-orphan") == crash.record);
        CHECK(read(crash.backup / "param.bin") == param("old orphan"));
        CHECK(read(crash.stage / first / "SAVE_000.dat") == "new payload");
        CHECK(!fs::exists(crash.original) && !fs::exists(crash.f.target / second));
        const auto later = rosters::install(crash.f.target, crash.f.source, false);
        CHECK(later.error.empty() && later.installed == 1);
        CHECK(read(crash.original / "param.bin") == param("old orphan"));
    }
    {
        fixture f;
        const auto stage = f.target / ".roster-0123456789abcdef";
        write(stage / first / "SAVE_000.dat", "durable");
        const auto record = std::string("0123456789abcdef ") + first + " " + first + " 0";
        write(f.target / ".roster-publish", record);
        write(f.source / second / "SAVE_000.dat", "incoming");
        CHECK(rosters::install(f.target, f.source, false, {}, {}, false, false, true).error == "playing");
        CHECK(read(f.target / ".roster-publish") == record && !fs::exists(f.target / first));
        CHECK(rosters::install(f.target, f.source, false).installed == 1);
        CHECK(read(f.target / first / "SAVE_000.dat") == "durable");
    }
    {
        // Show 24: the active library folder waits too; the inactive one is never loaded by the game.
        fixture f;
        const auto store = rosters::folders(f.work, games::show24);
        const auto stage = store.active / ".roster-0123456789abcdef";
        write(stage / first / "SAVE_000.dat", "durable");
        write(store.active / ".roster-publish", std::string("0123456789abcdef ") + first + " " + first + " 0");
        CHECK(rosters::list(store, true).error == "playing");
        CHECK(!fs::exists(store.active / first));
        CHECK(rosters::list(store).error.empty());
        CHECK(read(store.active / first / "SAVE_000.dat") == "durable");
    }
}

namespace
{
    // One deflated entry whose local header declares its sizes as given. flags: 1 = uncompressed
    // 0xFFFFFFFF, 2 = compressed 0xFFFFFFFF. The ZIP64 field holds `values`.
    std::pair<std::uint64_t, std::uint64_t> zip64_local_zip(const fs::path& path, unsigned flags,
                                                           const std::vector<std::uint64_t>& values)
    {
        const std::string payload = [] { std::string text; while (text.size() < 4000) text += "synthetic "; return text; }();
        {
            FILE* file{};
            CHECK(_wfopen_s(&file, path.c_str(), L"wb") == 0);
            const auto close = utils::finally([&] { fclose(file); });
            mz_zip_archive zip{};
            CHECK(mz_zip_writer_init_cfile(&zip, file, 0));
            const auto end = utils::finally([&] { mz_zip_writer_end(&zip); });
            const auto name = std::string(first) + "/SAVE_000.dat";
            CHECK(mz_zip_writer_add_mem(&zip, name.c_str(), payload.data(), payload.size(), MZ_DEFAULT_LEVEL));
            CHECK(mz_zip_writer_finalize_archive(&zip));
        }
        auto bytes = read(path);
        const auto central = bytes.find("PK\x01\x02");
        std::uint32_t compressed{}, expanded{};
        std::memcpy(&compressed, bytes.data() + central + 20, 4);
        std::memcpy(&expanded, bytes.data() + central + 24, 4);
        CHECK(compressed < expanded && expanded == payload.size());
        const auto put32 = [&](size_t offset, std::uint32_t value) { std::memcpy(bytes.data() + offset, &value, 4); };
        put32(18, (flags & 2) ? UINT32_MAX : compressed);
        put32(22, (flags & 1) ? UINT32_MAX : expanded);
        if (values.empty())
        {
            write(path, bytes);
            return {expanded, compressed};
        }
        std::string extra(4 + 8 * values.size(), '\0');
        extra[0] = 1;
        extra[2] = static_cast<char>(8 * values.size());
        for (size_t i = 0; i < values.size(); ++i) std::memcpy(extra.data() + 4 + 8 * i, &values[i], 8);
        bytes[28] = static_cast<char>(extra.size());
        bytes.insert(30 + std::string(first).size() + std::string("/SAVE_000.dat").size(), extra);
        put32(bytes.size() - 6, static_cast<std::uint32_t>(central + extra.size()));
        write(path, bytes);
        return {expanded, compressed};
    }
}

TEST(roster_save_reads_zip64_local_sizes_in_spec_order)
{
    fixture f;
    const auto [expanded, compressed] = zip64_local_zip(f.zip, 0, {});
    CHECK(rosters::install(f.work / "zip64-plain", f.zip, true).installed == 1);
    struct variant { unsigned flags; std::vector<std::uint64_t> values; bool accepted; };
    const std::vector<variant> variants{
        {2, {expanded, compressed}, true},   // only compressed flagged; both sizes, compressed at +8
        {2, {compressed}, true},             // only compressed flagged; the flagged value alone
        {1, {expanded, compressed}, true},   // only uncompressed flagged; both sizes
        {1, {expanded}, true},               // only uncompressed flagged; the flagged value alone
        {3, {expanded, compressed}, true},   // both flagged
        {2, {expanded, expanded}, false},    // the compressed size at +8 disagrees with the directory
        {2, {compressed, expanded}, false},  // a 16-byte field is never read from +0 for compressed
        {3, {expanded}, false},              // both flagged but only one value
    };
    for (size_t i = 0; i < variants.size(); ++i)
    {
        zip64_local_zip(f.zip, variants[i].flags, variants[i].values);
        const auto target = f.work / ("zip64-" + std::to_string(i));
        const auto result = rosters::install(target, f.zip, true);
        CHECK(result.error.empty());
        CHECK((result.installed == 1) == variants[i].accepted);
        if (variants[i].accepted) CHECK(read(target / first / "SAVE_000.dat").starts_with("synthetic synthetic"));
        else CHECK(result.skipped.size() == 1 && result.skipped[0].reason == "zip" && !fs::exists(target / first));
    }
}
