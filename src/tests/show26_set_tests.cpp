#include "std_include.hpp"
#include "test.hpp"
#include "held_file.hpp"

#include "updater/show26_sets.hpp"
#include "updater/set_manifest.hpp"
#include "updater/update_notice.hpp"
#include "games/show26_install.hpp"
#include "show23/input_paths.hpp"
#include "tools/archive.hpp"

#include <array>
#include <fstream>
#include <sddl.h>
#include <winioctl.h>
#include <versions/records.hpp>
#include <utils/string.hpp>

namespace
{
    std::string index_json(std::string_view version = "0.1.7-fixture", std::string_view channel = "beta")
    {
        std::string rows;
        for (const auto role : {"runtime", "server", "tools", "python"})
        {
            if (!rows.empty()) rows += ',';
            rows += std::format(R"({{"part":"{}","version":"{}","name":"show26-{}-{}.zip","size":1,"sha256":"{}"}})",
                role, version, role, version, std::string(64, 'a'));
        }
        return std::format(R"({{"schema":2,"game":"show26","version":"{}","channel":"{}","min_launcher":"1.4.0","parts":[{}]}})",
            version, channel, rows);
    }

    namespace fs = std::filesystem;
    namespace paths = show23::input_paths;

    struct set_fixture
    {
        fs::path root = fs::temp_directory_path() / ("show26-sets-" + versions::request_id());
        std::array<fs::path, 4> archives;
        set_fixture() { fs::create_directories(root); }
        ~set_fixture()
        {
            std::error_code ignored;
            fs::remove_all(root, ignored);
        }

        static void put(const fs::path& file, std::string_view bytes)
        {
            fs::create_directories(file.parent_path());
            std::ofstream output(file, std::ios::binary);
            output << bytes;
        }

        void zip(unsigned part, std::initializer_list<std::string_view> names, std::string_view bytes = "fixture",
                 bool extra = false)
        {
            mz_zip_archive archive{};
            CHECK(mz_zip_writer_init_heap(&archive, 0, 0));
            for (const auto file : names)
            {
                if (extra)
                {
                    const char field[]{'X', 'X', 1, 0, 'a'};
                    CHECK(mz_zip_writer_add_mem_ex_v2(&archive, std::string(file).c_str(), bytes.data(), bytes.size(),
                        nullptr, 0, 6, 0, 0, nullptr, field, sizeof(field), field, sizeof(field)));
                }
                else
                    CHECK(mz_zip_writer_add_mem(&archive, std::string(file).c_str(), bytes.data(), bytes.size(), 6));
            }
            void* raw{};
            std::size_t size{};
            CHECK(mz_zip_writer_finalize_heap_archive(&archive, &raw, &size));
            archives[part] = root / (std::to_string(part) + ".zip");
            put(archives[part], {static_cast<const char*>(raw), size});
            mz_free(raw);
            CHECK(mz_zip_writer_end(&archive));
        }

        void fill()
        {
            zip(0, {"runtime/relinker.exe", "runtime/libs/sys.prx"});
            zip(1, {"server/olserver.py"});
            zip(2, {"tools/prepare26.py", "tools/play26.py", "runtime/tools/cert_write.exe", "runtime/tools/gen_key.exe"});
            zip(3, {"python/python.exe"});
        }

        show26_sets::offer offer(std::string_view version, std::string_view prior = {})
        {
            unsigned at{};
            std::string rows;
            std::vector<std::string> urls;
            for (const auto role : {"runtime", "server", "tools", "python"})
            {
                if (!rows.empty()) rows += ',';
                const auto changed = !prior.empty() && at != 1 ? prior : version;
                const auto file = paths::inspect(archives[at], false, true);
                rows += std::format(R"({{"part":"{}","version":"{}","name":"show26-{}-{}.zip","size":{},"sha256":"{}"}})",
                    role, changed, role, changed, file.length, paths::sha256(file).value_or(""));
                urls.push_back(utils::string::path_to_utf8(archives[at++]));
            }
            auto json = std::format(R"({{"schema":2,"game":"show26","version":"{}","channel":"beta","min_launcher":"1.4.0","parts":[{}]}})", version, rows);
            const auto set = show26_sets::parse(json);
            CHECK(set.has_value());
            return {set.value_or(show26_sets::manifest{}), std::move(json), std::move(urls)};
        }
    };

    std::vector<fs::path> downloads;
    std::string copy_download(const std::string& url, const fs::path& destination, std::uint64_t,
        std::string_view expected, const checked_download::progress_callback&, const checked_download::cancel_check&,
        const checked_download::verification_callback&)
    {
        const auto source = utils::string::utf8_to_path(url);
        downloads.push_back(source.filename());
        if (paths::sha256(paths::inspect(source, false, true)) != expected) return "Fixture ZIP SHA-256 mismatch.";
        return fs::copy_file(source, destination) ? std::string{} : "Fixture download failed.";
    }
}

TEST(show26_set_requires_the_contract_fields_and_versions)
{
    CHECK(show26_sets::parse(index_json()).has_value());
    CHECK(show26_sets::parse(index_json("0.1.7")).has_value());
    CHECK(show26_sets::parse(index_json("0.1.7", "stable")).has_value());
    CHECK(!show26_sets::parse(index_json("0.1.7-fixture", "stable")));
    CHECK(!show26_sets::parse(index_json("0.1.7-fixture.01")));
    CHECK(!show26_sets::parse(index_json("0.1.7-FIXTURE")));
    CHECK(!show26_sets::parse(index_json("00.1.7")));
    CHECK(!show26_sets::parse(index_json().insert(1, "\"schema\":2,")));
    auto bad = index_json();
    bad.replace(bad.find("show26-server"), 13, "show26-source");
    CHECK(!show26_sets::parse(bad));
}

TEST(show26_set_enforces_the_role_path_allowlists)
{
    using show26_sets::allowed;
    using show26_sets::role;
    CHECK(allowed(role::runtime, "runtime/relinker.exe"));
    CHECK(allowed(role::runtime, "licenses/runtime/alphabetical/License 1.txt"));
    CHECK(allowed(role::tools, "runtime/tools/cert_write.exe"));
    CHECK(allowed(role::python, "python-packages/pillow-12.2.1.dist-info/licenses/LICENSE"));
    CHECK(allowed(role::content, "content/PPSA30630/immutable.dat"));
    CHECK(!allowed(role::server, "server/Server.PY"));
    CHECK(!allowed(role::server, "server/sub/server.py"));
    CHECK(!allowed(role::python, "python/COM1.zip"));
    CHECK(!allowed(role::python, "python/ leading.txt"));
    CHECK(!allowed(role::tools, "patches/../a.json"));
    CHECK(!allowed(role::tools, "tools/sub.py:stream"));
    CHECK(!allowed(role::tools, "show26-package.json"));
    CHECK(!allowed(role::runtime, "runtime/tools/launch.py"));
}

TEST(show26_set_fetches_only_the_changed_part_and_prunes_after_confirmation)
{
    set_fixture fixture;
    fixture.fill();
    const auto one = fixture.offer("0.1.7-fixture");
    downloads.clear();
    const auto first = show26_sets::fetch(fixture.root, one, {}, copy_download);
    CHECK(first.error.empty());
    CHECK(downloads.size() == 4);
    CHECK(show26::verify_package(show26::read_package(first.package)).empty());
    CHECK(versions::read_record(first.package / "SHA256SUMS.txt").find("  set.json") == std::string::npos);
    CHECK(versions::read_record(first.package / "show26-package.json").ends_with("  \"version\": \"0.1.7-fixture\"\n}\n"));

    fixture.zip(1, {"server/olserver.py"}, "updated");
    const auto two = fixture.offer("0.1.7-fixture.1", one.set.version);
    CHECK(show26_sets::missing_bytes(fixture.root, two.set) == two.set.parts[1].size);
    downloads.clear();
    const auto second = show26_sets::fetch(fixture.root, two, {}, copy_download);
    CHECK(second.error.empty());
    CHECK(downloads == std::vector<fs::path>{"1.zip"});
    CHECK(show26::read_package(second.package).version == two.set.version);

    fixture.zip(1, {"server/olserver.py"}, "third");
    const auto three = fixture.offer("0.1.7-fixture.2", one.set.version);
    const auto third = show26_sets::fetch(fixture.root, three, {}, copy_download);
    CHECK(third.error.empty());
    show26_install::selection journal;
    const auto slot = [](const fs::path& dir)
    {
        const auto package = show26::read_package(dir);
        return show26_install::slot{package.version, package.fingerprint, std::string(64, 'a')};
    };
    journal.current = slot(second.package);
    journal.previous = slot(first.package);
    journal.trial = slot(third.package);
    CHECK(show26_sets::prune(fixture.root, journal.retained_versions(), [](const fs::path&) { return false; }));
    CHECK(fs::exists(first.package));
    journal.confirm();
    const auto install = fixture.root / "managed";
    const std::string previous_key(64, 'b'), stale_key(64, 'c');
    journal.previous.input_key = previous_key;
    const auto package_path = utils::string::convert(third.package.generic_wstring());
    const auto cache_path = utils::string::convert((install / "import-cache").generic_wstring());
    set_fixture::put(install / "selection.json", std::format(
        R"({{"schema":1,"input_key":"{}","inventory_sha256":"{}","import_cache":"{}",)"
        R"("package":{{"version":"{}","path":"{}","manifest_sha256":"{}","sums_sha256":"{}"}}}})",
        journal.current.input_key, std::string(64, 'd'), cache_path, journal.current.version, package_path,
        versions::sha256(versions::read_record(third.package / "show26-package.json")),
        versions::sha256(versions::read_record(third.package / "SHA256SUMS.txt"))));
    set_fixture::put(install / ".install26.lock", "");
    for (const auto& key : {journal.current.input_key, previous_key, stale_key})
        set_fixture::put(install / "prepared" / key / "image.exe", "stand-in");
    // Short generation names (the Show 26 long-path fix): the shortest unique prefix of the full key, 16 to 56
    // lowercase hex in steps of 8. Kept when the current or previous key starts with it.
    const auto current_short = journal.current.input_key.substr(0, 16);       // a 16-hex current
    const auto previous_collision = previous_key.substr(0, 24);               // a 24-hex name after a collision
    const auto stale_short = stale_key.substr(0, 16);                         // a 16-hex stale generation
    const auto collision_other = journal.current.input_key.substr(0, 16) + std::string(8, 'f'); // prefixes no key
    const auto unknown_short = std::string(16, 'e');                          // prefixes no key
    for (const auto& name : {current_short, previous_collision, stale_short, collision_other, unknown_short})
        set_fixture::put(install / "prepared" / name / "image.exe", "stand-in");
    // Not generations: Prepare's drafts and transaction files, other lengths, upper case.
    const std::array<std::string, 6> others{".b-1a2b3c4d", ".s-5e6f7a8b", ".switch", ".record-1",
        std::string(20, '9'), std::string(16, 'D')}; // (folder names ignore case on Windows: no letter of another name)
    for (const auto& name : others)
        set_fixture::put(install / "prepared" / name / "keep.txt", "not a generation");
    journal.dump = fixture.root.parent_path() / ("external-dump-" + versions::request_id());
    CHECK(show26_install::write(install, journal));
    const auto cleaned = show26_install::cleanup(install, fixture.root);
    CHECK(cleaned.removed > 0);
    CHECK(!cleaned.retry);
    CHECK(!fs::exists(first.package));
    CHECK(fs::exists(second.package));
    CHECK(fs::exists(third.package));
    CHECK(fs::exists(fixture.root / "show26-sets/downloads" / (one.set.parts[0].sha256 + ".zip")));
    CHECK(!fs::exists(fixture.root / "show26-sets/downloads" / (one.set.parts[1].sha256 + ".zip")));
    CHECK(fs::exists(install / "prepared" / journal.current.input_key));
    CHECK(fs::exists(install / "prepared" / previous_key));
    CHECK(!fs::exists(install / "prepared" / stale_key));
    CHECK(fs::exists(install / "prepared" / current_short));
    CHECK(fs::exists(install / "prepared" / previous_collision));
    CHECK(!fs::exists(install / "prepared" / stale_short));
    CHECK(!fs::exists(install / "prepared" / collision_other));
    CHECK(!fs::exists(install / "prepared" / unknown_short));
    for (const auto& name : others) CHECK(fs::exists(install / "prepared" / name / "keep.txt"));
    std::swap(journal.current, journal.previous);
    CHECK(show26_install::write(install, journal));
    CHECK(show26::verify_package(show26::read_package(second.package)).empty());
    CHECK(show26_install::read(install).current.version == two.set.version);
}

TEST(show26_set_rejects_collisions_bad_archives_and_cancelled_assembly)
{
    set_fixture fixture;
    fixture.fill();
    const auto version = "0.1.7-fixture";
    auto offer = fixture.offer(version);
    CHECK(show26_sets::assemble(fixture.root, offer.json, fixture.archives, [] { return true; }) == "cancelled");
    CHECK(!fs::exists(show26_sets::folder(fixture.root, version)));

    set_fixture::put(fixture.archives[0], "not a ZIP");
    CHECK(!show26_sets::assemble(fixture.root, offer.json, fixture.archives).empty()); // Wrong digest
    offer = fixture.offer(version);
    CHECK(!show26_sets::assemble(fixture.root, offer.json, fixture.archives).empty()); // Right digest
    fixture.fill();
    fixture.zip(1, {"server/olserver.py", "server/OLSERVER.py"});
    CHECK(!show26_sets::assemble(fixture.root, fixture.offer(version).json, fixture.archives).empty());
    fixture.zip(1, {"server/olserver.py"}, "fixture", true);
    CHECK(!show26_sets::assemble(fixture.root, fixture.offer(version).json, fixture.archives).empty());
    fixture.fill();
    fixture.zip(0, {"runtime/relinker.exe", "licenses/runtime/FiLe", "licenses/runtime/file/member"});
    CHECK(!show26_sets::assemble(fixture.root, fixture.offer(version).json, fixture.archives).empty());
    CHECK(!fs::exists(show26_sets::folder(fixture.root, version)));
}

TEST(show26_setup_distinguishes_a_different_app0_from_a_damaged_selection)
{
    set_fixture fixture;
    const auto install = fixture.root / "install";
    const auto other = fixture.root / "other" / "app0";
    show26_install::selection state;
    state.dump = fixture.root / L"Juegos & m\u00e1s" / "app0";
    CHECK(show26_install::check_selection(show26_install::read(install), &other).code.empty());
    CHECK(show26_install::write(install, state));
    const auto saved = show26_install::read(install);
    const auto same = show26_install::check_selection(saved, &state.dump);
    CHECK(same.code.empty() && same.message.empty());
    const auto mismatch = show26_install::check_selection(saved, &other);
    CHECK(mismatch.code == "show26.otherApp0");
    CHECK(mismatch.path == utils::string::path_to_utf8(state.dump));

    set_fixture::put(install / "launcher-selection.json", "{");
    const auto damaged = show26_install::check_selection(show26_install::read(install));
    CHECK(damaged.code == "show26.selectionDamaged");
    CHECK(damaged.path.empty());
}

TEST(show26_pending_trial_offers_and_stages_only_newer_sets)
{
    set_fixture f;
    f.fill();
    const auto install = f.root / "managed";
    const auto current = f.offer("0.1.15-beta.2");
    const auto trial = f.offer("0.1.15-beta.3");
    const auto next = f.offer("0.1.15-beta.7");
    const auto fetch = [&](const show26_sets::offer& offer)
    {
        const auto result = show26_sets::fetch(f.root, offer, {}, copy_download);
        CHECK(result.error.empty());
        const auto package = show26::read_package(result.package);
        return show26_install::slot{package.version, package.fingerprint, std::string(64, 'a')};
    };
    show26_install::selection state;
    state.dump = f.root / "dump";
    state.current = fetch(current);
    state.trial = fetch(trial);
    CHECK(show26_install::write(install, state));
    const auto beta = release_channel::channel::beta;
    const auto status = [&](const std::string& version, bool live = true, bool offline = false,
                            std::string_view declined = {})
    {
        const auto cache = show26_sets::newest(f.root, beta, "1.9.12");
        CHECK(cache.has_value());
        const update_notice::entry saved{beta, version, {}, 2048, 1};
        return show26_install::set_channel(state, {state.current.version, cache ? cache->version : "", "1.9.12", declined},
            live ? version : "", saved, offline);
    };
    for (const auto& candidate : {current.set.version, trial.set.version})
    {
        const auto same = status(candidate);
        CHECK(same.phase == "pending" && same.latest == trial.set.version);
        CHECK(!same.available && !same.ready && same.notice.kind.empty());
    }
    const auto saved = status(next.set.version, false);
    CHECK(saved.phase == "pending" && !saved.available && saved.notice.kind == "available");
    const auto offline = status(next.set.version, true, true);
    CHECK(offline.phase == "pending" && !offline.available && offline.notice.kind.empty());
    CHECK(status(next.set.version, true, false, next.set.version).notice.kind.empty());
    state.valid = false;
    const auto damaged = status(next.set.version);
    CHECK(!damaged.available && !damaged.ready && damaged.notice.kind.empty());
    state.valid = true;
    const auto offer = status(next.set.version);
    CHECK(offer.phase == "available" && offer.latest == next.set.version && offer.available);
    CHECK(offer.notice.kind == "available" && offer.notice.version == next.set.version);
    const auto downloaded = fetch(next);
    const auto ready = status(next.set.version);
    CHECK(ready.phase == "ready" && ready.latest == next.set.version && ready.ready && !ready.available);
    CHECK(ready.notice.kind == "ready" && ready.notice.version == next.set.version);

    // Prepare failed to publish a selection for the new package.
    const auto package = show26::read_package(show26_sets::folder(f.root, downloaded.version));
    CHECK(!state.stage({package.version, package.fingerprint, show26_install::prepared_key(install, package)}, false));
    CHECK(state.trial.version == trial.set.version && show26_install::read(install).trial.version == trial.set.version);
    CHECK(state.stage(downloaded, false));
    CHECK(show26_install::write(install, state));
    state = show26_install::read(install);
    CHECK(state.current.version == current.set.version && state.trial.version == next.set.version);
    CHECK(status(next.set.version).phase == "pending");
    auto restored = state;
    CHECK(restored.rollback().version == current.set.version);
    restored.restore(restored.rollback());
    CHECK(!restored.trial && restored.current.version == current.set.version);
    state.confirm();
    CHECK(!state.trial && state.current.version == next.set.version && state.previous.version == current.set.version);

    show26_install::selection migrated;
    CHECK(migrated.stage(fetch(trial), true));
    CHECK(migrated.stage(downloaded, true));
    migrated.confirm();
    CHECK(migrated.previous_legacy && !migrated.previous);
}

TEST(show26_trial_reopens_pending_and_only_exact_ready_receipts_confirm)
{
    set_fixture fixture;
    const auto install = fixture.root / "install";
    const auto run = install / "run";
    fs::create_directories(run);
    show26_install::selection state;
    state.dump = fixture.root / "dump";
    state.current = {"0.1.7", std::string(64, 'c'), std::string(64, 'b')};
    state.trial = {"0.1.8", std::string(64, 'a'), std::string(64, 'b')};
    CHECK(show26_install::write(install, state));
    const auto reopened = show26_install::read(install);
    CHECK(reopened.valid && reopened.current.version == "0.1.7" && reopened.trial.version == "0.1.8");
    const auto receipt = fixture.root / "trial.json";
    CHECK(!show26_install::valid_receipt(receipt, reopened.trial, run, "online"));
    const auto canonical = utils::string::convert(run.generic_wstring());
    std::string ready = std::format(R"({{"schema":1,"set_version":"0.1.8","package_fingerprint":"{}","run":"{}",)"
        R"("mode":"online","milestone":"interactive-title-menu","started_at":"2026-12-03T04:14:21Z",)"
        R"("ready_at":"2026-12-03T04:14:25.123+00:00","game_pid":2,"server_pid":3}})", reopened.trial.fingerprint, canonical);
    set_fixture::put(receipt, ready);
    CHECK(show26_install::valid_receipt(receipt, reopened.trial, run, "online"));
    CHECK(!show26_install::valid_receipt(receipt, reopened.trial, run, "offline"));
    CHECK(!show26_install::valid_receipt(receipt, reopened.current, run, "online"));
    ready.replace(ready.find("\"server_pid\":3"), 14, "\"server_pid\":null");
    set_fixture::put(receipt, ready);
    CHECK(!show26_install::valid_receipt(receipt, reopened.trial, run, "online"));
    CHECK(!show26_install::offline_can_confirm({}, std::string(64, 'b')));
    CHECK(!show26_install::offline_can_confirm(std::string(64, 'a'), std::string(64, 'b')));
    CHECK(show26_install::offline_can_confirm(std::string(64, 'b'), std::string(64, 'b')));
    state.confirm();
    CHECK(state.current.version == "0.1.8" && state.previous.version == "0.1.7" && !state.trial);
    std::swap(state.previous, state.current);
    CHECK(show26_install::write(install, state));
    CHECK(show26_install::read(install).current.version == "0.1.7");
}

namespace
{
    struct cleanup_fixture : set_fixture
    {
        const fs::path packages = root / "packages";
        const fs::path install = root / "managed";
        const fs::path dump = root / "dump";
        show26_install::selection journal;

        cleanup_fixture()
        {
            fill();
            const auto fetch = [&](const char* version)
            {
                const auto candidate = offer(version);
                CHECK(show26_sets::assemble(packages, candidate.json, archives).empty());
                const auto package = show26::read_package(show26_sets::folder(packages, version));
                return show26_install::slot{version, package.fingerprint, std::string(64, 'a')};
            };
            journal.current = fetch("0.1.8");
            journal.previous = fetch("0.1.7");
            journal.dump = dump;
            CHECK(show26_install::write(install, journal));
            const auto package = show26_sets::folder(packages, journal.current.version);
            put(install / "selection.json", std::format(
                R"({{"schema":1,"input_key":"{}","inventory_sha256":"{}","import_cache":"{}",)"
                R"("package":{{"version":"{}","path":"{}","manifest_sha256":"{}","sums_sha256":"{}"}}}})",
                journal.current.input_key, std::string(64, 'b'),
                utils::string::convert((install / "import-cache").generic_wstring()), journal.current.version,
                utils::string::convert(package.generic_wstring()),
                versions::sha256(versions::read_record(package / "show26-package.json")),
                versions::sha256(versions::read_record(package / "SHA256SUMS.txt"))));
            put(install / ".install26.lock", "");
            put(install / "prepared" / journal.current.input_key / "image.exe", "prepared");
            put(dump / "sentinel", "original dump");
        }

        fs::path legacy(const std::string_view version, const char* id = "launcher-0123456789abcdef")
        {
            const auto package = show26_packages::folder(packages, version);
            put(package / "show26-set.json", std::format(
                R"({{"schema":1,"game":"show26","version":"{}","channel":"stable","min_launcher":"1.2.1",)"
                R"("package":{{"name":"old.zip","size":1,"sha256":"{}"}}}})", version, std::string(64, 'd')));
            put(package / "show26-package.json", std::format(
                R"({{"format":1,"version":"{}","python":"python/python.exe","prepare":"tools/prepare26.py",)"
                R"("play":"tools/play26.py","sums":"SHA256SUMS.txt"}})", version));
            std::string sums;
            for (const auto file : {"python/python.exe", "tools/prepare26.py", "tools/play26.py", "show26-package.json"})
            {
                if (std::string_view(file) != "show26-package.json") put(package / file, "fixture");
                sums += versions::sha256(versions::read_record(package / file)) + "  " + file + '\n';
            }
            put(package / "SHA256SUMS.txt", sums);
            const auto run = package / "out" / id;
            put(run / "preview26.json", std::format(
                R"({{"inputs":{{"title":"PPSA30630","version":"01.018.000","package_version":"{}","h2h":false}},"files":{{}}}})",
                version));
            put(run / "libs/sys.prx", "prepared libraries");
            put(run / "app.exe", "prepared executable");
            put(run / "_PipelineCache/compiled", "compiled shader data");
            return run;
        }

        show26_install::cleanup_result clean() const { return show26_install::cleanup(install, packages); }
    };

    bool make_dump_junction(const fs::path& link, const fs::path& target)
    {
        fs::create_directories(link);
        const auto substitute = LR"(\??\)" + target.native();
        const auto offset = static_cast<WORD>((substitute.size() + 1) * sizeof(wchar_t));
        const auto target_size = static_cast<WORD>(target.native().size() * sizeof(wchar_t));
        const auto length = static_cast<WORD>(offset + target_size + sizeof(wchar_t));
        struct header { DWORD tag; WORD length, reserved, substitute_at, substitute_len, print_at, print_len; };
        const header data{IO_REPARSE_TAG_MOUNT_POINT, static_cast<WORD>(8 + length), 0, 0,
            static_cast<WORD>(offset - sizeof(wchar_t)), offset, target_size};
        std::vector<char> buffer(sizeof(data) + length);
        std::memcpy(buffer.data(), &data, sizeof(data));
        std::memcpy(buffer.data() + sizeof(data), substitute.data(), offset);
        std::memcpy(buffer.data() + sizeof(data) + offset, target.c_str(), target_size);
        const paths::handle file(CreateFileW(link.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        DWORD used{};
        return file && DeviceIoControl(file.get(), FSCTL_SET_REPARSE_POINT, buffer.data(),
            static_cast<DWORD>(buffer.size()), nullptr, 0, &used, nullptr);
    }
}

TEST(show26_confirmation_cleanup_keeps_a_newer_download_and_its_parts)
{
    cleanup_fixture f;
    auto pending = f.journal;
    pending.trial = pending.current;
    pending.current = std::exchange(pending.previous, {});
    CHECK(show26_install::write(f.install, pending));
    f.zip(1, {"server/olserver.py"}, "new server");
    const auto next = f.offer("0.1.9");
    const auto result = show26_sets::fetch(f.packages, next, {}, copy_download);
    CHECK(result.error.empty());
    pending.confirm();
    CHECK(show26_install::write(f.install, pending));
    const auto cleaned = f.clean();
    CHECK(cleaned.kept.has_value() && !cleaned.retry);
    CHECK(show26_sets::cached(f.packages, next.set.version).has_value());
    CHECK(show26_sets::missing_bytes(f.packages, next.set) == 0);
}

TEST(show26_cleanup_removes_accounted_and_unused_legacy_packages_only_after_two_confirmations)
{
    cleanup_fixture f;
    const auto recent = f.legacy("0.1.6");
    const auto old = f.legacy("0.1.4");
    f.put(recent / "_sd/other.dat", "matches current");
    f.put(recent / "_sd/save.dat", "copied then superseded");
    f.put(f.install / "run/_sd/other.dat", "matches current");
    f.put(f.install / "run/_sd/save.dat", "new progress");
    f.put(f.install / "run/carry-over.json", std::format(
        R"({{"schema":1,"result":"ok","from_run":"{}","from_package_version":"0.1.6","to_package_version":"0.1.7",)"
        R"("files":[{{"path":"_sd/save.dat","size":22,"sha256":"{}"}}]}})",
        utils::string::convert(recent.generic_wstring()), versions::sha256("copied then superseded")));
    f.put(show26_packages::folder(f.packages, "0.1.4") / "server/content/PPSA30630/card-art/old.webp", "older artwork");
    const auto zip = f.packages / "show26-downloads" / (std::string(64, 'd') + ".zip");
    f.put(zip, "old ZIP");
    auto pending = f.journal;
    pending.trial = std::exchange(pending.current, pending.previous);
    pending.previous = {};
    pending.previous_legacy = true;
    CHECK(show26_install::write(f.install, pending));
    CHECK(!f.clean().kept);
    CHECK(fs::exists(recent) && fs::exists(old) && fs::exists(zip));
    CHECK(show26_install::write(f.install, f.journal));
    const auto result = f.clean();
    CHECK(result.kept && result.removed && !result.review && !result.retry);
    CHECK(!fs::exists(show26_packages::folder(f.packages, "0.1.6")));
    CHECK(!fs::exists(show26_packages::folder(f.packages, "0.1.4")));
    CHECK(!fs::exists(zip));
    CHECK(!show26_install::has_archives(f.install));
    CHECK(versions::read_record(f.install / "run/_sd/save.dat") == "new progress");
}

TEST(show26_cleanup_archives_a_carried_save_that_is_gone_now)
{
    cleanup_fixture f;
    const auto run = f.legacy("0.1.6");
    f.put(run / "_sd/save.dat", "carried then removed");
    f.put(run / "_sd/other.dat", "carried then superseded");
    f.put(f.install / "run/_sd/other.dat", "new progress");
    f.put(f.install / "run/carry-over.json", std::format(
        R"({{"schema":1,"result":"ok","from_run":"{}","from_package_version":"0.1.6","to_package_version":"0.1.7",)"
        R"("files":[{{"path":"_sd/save.dat","size":20,"sha256":"{}"}},{{"path":"_sd/other.dat","size":23,"sha256":"{}"}}]}})",
        utils::string::convert(run.generic_wstring()), versions::sha256("carried then removed"),
        versions::sha256("carried then superseded")));
    const auto result = f.clean();
    CHECK(!result.retry && !result.review);
    CHECK(!fs::exists(show26_packages::folder(f.packages, "0.1.6")));
    CHECK(show26_install::has_archives(f.install));
    if (!show26_install::has_archives(f.install)) return;
    const auto entry = fs::directory_iterator(f.install / "archive");
    CHECK(versions::read_record(entry->path() / "_sd/save.dat") == "carried then removed");
    CHECK(versions::read_record(f.install / "run/_sd/other.dat") == "new progress");
}

TEST(show26_cleanup_archives_every_progress_copy_and_drops_the_leftovers)
{
    cleanup_fixture f;
    const auto run = f.legacy("0.1.6");
    const char* const kept[]{"dd-state.json", "dd-state.backup.json", "dd-state.previous.json", "dd-state.unsaved.json",
        "dd-state.damaged-20261222-072023.json", "dd-state.unsaved-20261222-072023-2.json",
        "dd-state.backup.before-reset-20261222-072023.json"};
    for (const auto name : kept) f.put(run / name, std::string("progress in ") + name);
    f.put(run / "dd-state.lock", "");
    f.put(run / "dd-state.json.part", "unfinished");
    const auto result = f.clean();
    CHECK(!result.retry && !result.review);
    CHECK(!fs::exists(show26_packages::folder(f.packages, "0.1.6")));
    CHECK(show26_install::has_archives(f.install));
    if (!show26_install::has_archives(f.install)) return;
    const auto archive = fs::directory_iterator(f.install / "archive")->path();
    for (const auto name : kept) CHECK(versions::read_record(archive / name) == std::string("progress in ") + name);
    CHECK(!fs::exists(archive / "dd-state.lock") && !fs::exists(archive / "dd-state.json.part"));
}

TEST(show26_cleanup_leaves_a_similar_unknown_name_for_review)
{
    cleanup_fixture f;
    const auto run = f.legacy("0.1.6");
    f.put(run / "dd-state-old.json", "not a name the server uses");
    CHECK(f.clean().review == 1);
    CHECK(versions::read_record(run / "dd-state-old.json") == "not a name the server uses");
}

TEST(show26_cleanup_archives_distinct_player_files_and_unlinks_dump_junction)
{
    cleanup_fixture f;
    const auto run = f.legacy("0.1.5");
    f.put(run / "_sd/Franchise.DAT", "distinct");
    f.put(run / "dd-state.json", "{}");
    f.put(run / "user/player.dat", "profile");
    f.put(run / "download0/debug/trace", "debug artifact");
    f.put(run / "app.registry.json", "relinker output");
    f.put(run / "app.libc.needed.json", "relinker module output");
    CHECK(make_dump_junction(run / "app0/dump", f.dump));
    CHECK(!f.clean().retry);
    CHECK(!fs::exists(show26_packages::folder(f.packages, "0.1.5")));
    CHECK(versions::read_record(f.dump / "sentinel") == "original dump");
    CHECK(show26_install::has_archives(f.install));
    for (const auto& archive : fs::directory_iterator(f.install / "archive"))
    {
        CHECK(versions::read_record(archive.path() / "_sd/Franchise.DAT") == "distinct");
        CHECK(versions::read_record(archive.path() / "dd-state.json") == "{}");
        CHECK(versions::read_record(archive.path() / "user/player.dat") == "profile");
        CHECK(!fs::exists(archive.path() / "download0"));
        CHECK(!fs::exists(archive.path() / "app0"));
        CHECK(!fs::exists(archive.path() / "libs"));
        CHECK(!fs::exists(archive.path() / "app.exe"));
        CHECK(!fs::exists(archive.path() / "app.registry.json"));
        CHECK(!fs::exists(archive.path() / "_PipelineCache"));
    }
}

TEST(show26_cleanup_keeps_folders_that_took_the_games_own_files_along)
{
    // PowerShell's Move-Item to another drive leaves the player's files where Prepare had links into the game.
    cleanup_fixture f;
    const auto generation = [&](const char digit) { return f.install / "prepared" / std::string(64, digit); };
    const std::array<fs::path, 5> moved{generation('1') / "app0/BOOT/eboot.dat", generation('2') / "app0/FRONTEND/STATS/a.dat",
        generation('3') / "peer/app0/PS5/sub/b.dat", f.install / ".show26-retired" / std::string(16, 'a') / "app0/sce_sys/c.dat",
        f.legacy("0.1.5") / "app0/fakelib/d.dat"};
    for (const auto& file : moved) f.put(file, "the only copy");
    // What Explorer leaves of the links, a link itself, and files Prepare writes into FRONTEND: nothing to keep.
    fs::create_directories(generation('4') / "app0/BOOT");
    fs::create_directories(generation('4') / "app0/FRONTEND/STATS");
    f.put(generation('4') / "app0/FRONTEND/size.table", "ours");
    CHECK(make_dump_junction(generation('5') / "app0/PS4", f.dump));

    const auto result = f.clean();
    CHECK(!result.retry && result.review == moved.size() && !result.held.empty());
    for (const auto& file : moved)
    {
        // A legacy run is renamed before its saves are looked at.
        const auto found = fs::exists(file) || std::ranges::any_of(fs::recursive_directory_iterator(f.packages), [&](const auto& entry)
            { return entry.path().filename() == file.filename(); });
        CHECK(found);
    }
    CHECK(!fs::exists(generation('4')) && !fs::exists(generation('5')));
    CHECK(versions::read_record(f.dump / "sentinel") == "original dump");

    // Once the player has moved them back, the rest goes as usual.
    fs::remove_all(generation('1') / "app0/BOOT");
    f.clean();
    CHECK(!fs::exists(generation('1')) && fs::exists(moved[1]));
}

TEST(show26_cleanup_keeps_game_files_in_an_old_full_run_archive)
{
    cleanup_fixture f;
    const auto run = f.legacy("0.1.4");
    f.put(run / "app0/PS4/only.dat", "the only copy");
    const auto old = f.install / "legacy-archives" / "0.1.4-0123456789abcdef";
    f.put(old / "origin.txt", utils::string::path_to_utf8(run) + "\n\n0.1.4\n");
    fs::rename(run, old / "run");
    for (unsigned attempt = 0; attempt < 2; ++attempt)
    {
        const auto result = f.clean();
        CHECK(!result.retry && result.review == 1);
        CHECK(fs::equivalent(result.held, old / "run" / "app0" / "PS4")); // TEMP can be a short 8.3 path
        CHECK(versions::read_record(old / "run/app0/PS4/only.dat") == "the only copy");
    }
}

TEST(show26_cleanup_holds_nothing_back_in_a_normal_install)
{
    cleanup_fixture f;
    const auto old = f.install / "prepared" / std::string(64, '1');
    for (const auto* name : {L"BOOT", L"CROSS", L"FLUX", L"PS4", L"PS5", L"sce_sys", L"_DUPLEX_", L"fakelib", L"FRONTEND\\STATS"})
    {
        f.put(f.dump / name / "game.dat", "original");
        for (const auto& home : {old, f.install / "run"})
            CHECK(make_dump_junction(home / "app0" / name, f.dump / name));
    }
    for (const auto& home : {old, f.install / "run"})
    {
        f.put(home / "app0/FRONTEND/SERVERS.XML", "our copy");
        f.put(home / "app0/sce_module/libc.prx", "our copy");
    }
    // What Explorer leaves of a link after a move to another drive.
    fs::create_directories(f.install / "prepared" / std::string(64, '2') / "app0/PS5");
    CHECK(show26_install::held_game_files(f.install).empty());
    const auto result = f.clean();
    CHECK(!result.retry && !result.review && result.held.empty());
    CHECK(!fs::exists(old) && !fs::exists(f.install / "prepared" / std::string(64, '2')));
    CHECK(versions::read_record(f.dump / "PS5/game.dat") == "original");
    CHECK(versions::read_record(f.dump / "FRONTEND/STATS/game.dat") == "original");
}

TEST(show26_finds_game_files_wherever_prepare_or_play_could_clear_them)
{
    cleanup_fixture f;
    const auto prepared = f.install / "prepared";
    CHECK(show26_install::held_game_files(f.install).empty());
    CHECK(show26_install::held_game_files(f.root / "nothing here").empty());
    for (const auto& folder : {f.install / "run" / "app0" / "PS5", f.install / "run" / "peer" / "app0" / "FLUX",
        f.install / "run" / "app0" / "FRONTEND" / "STATS", prepared / std::string(64, '1') / "app0" / "BOOT",
        prepared / f.journal.current.input_key / "app0" / "CROSS", prepared / ".switch" / "old" / "run" / "app0" / "PS5",
        prepared / ".switch" / "new" / "run" / "app0" / "sce_sys"})
    {
        fs::create_directories(folder);
        CHECK(show26_install::held_game_files(f.install).empty());
        f.put(folder / "only.dat", "the only copy");
        CHECK(show26_install::held_game_files(f.install) == folder);
        CHECK(versions::read_record(folder / "only.dat") == "the only copy");
        fs::remove_all(folder);
    }
}

TEST(show26_keeps_a_folder_it_may_not_look_into)
{
    cleanup_fixture f;
    const auto app = f.install / "prepared" / std::string(64, '1') / "app0";
    const auto boot = app / "BOOT";
    f.put(boot / "only.dat", "the only copy");
    const auto access = [](const fs::path& folder, const wchar_t* rights)
    {
        PSECURITY_DESCRIPTOR value{};
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(rights, SDDL_REVISION_1, &value, nullptr)) return false;
        const auto set = SetFileSecurityW(folder.c_str(), DACL_SECURITY_INFORMATION, value);
        LocalFree(value);
        return set != FALSE;
    };
    // Nobody may read either folder, so Windows does not even say whether BOOT is one.
    CHECK(access(boot, L"D:P") && access(app, L"D:P"));
    CHECK(GetFileAttributesW(boot.c_str()) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_ACCESS_DENIED);
    const auto held = show26_install::holds_game_files(app.parent_path());
    CHECK(access(app, L"D:(A;OICI;FA;;;WD)") && access(boot, L"D:(A;OICI;FA;;;WD)"));
    CHECK(held == boot);
}

TEST(show26_cleanup_retries_a_locked_file_and_keeps_unrecognized_saves)
{
    cleanup_fixture f;
    const auto locked = f.legacy("0.1.4");
    const auto unsafe = f.legacy("0.1.5");
    const auto unknown = f.legacy("0.1.6");
    f.put(locked / "_sd/save.dat", "distinct");
    f.put(unsafe / "_sd/save.dat", "linked");
    f.put(unknown / "unknown-save.dat", "unclassified");
    CHECK(CreateHardLinkW((unsafe / "_sd/linked.dat").c_str(), (unsafe / "_sd/save.dat").c_str(), nullptr));
    {
        const paths::handle hold(CreateFileW(paths::extended(locked / "_sd/save.dat").c_str(), GENERIC_WRITE, 0, nullptr,
            OPEN_EXISTING, 0, nullptr));
        CHECK(hold);
        CHECK(f.clean().retry);
        CHECK(fs::exists(locked));
    }
    const auto retry = f.clean();
    CHECK(retry.review == 2);
    CHECK(!fs::exists(show26_packages::folder(f.packages, "0.1.4")));
    CHECK(show26_install::has_archives(f.install));
    CHECK(versions::read_record(unknown / "unknown-save.dat") == "unclassified");
    CHECK(versions::read_record(unsafe / "_sd/save.dat") == "linked");
}

TEST(show26_kept_space_counts_hard_links_once_across_packages_and_runs)
{
    cleanup_fixture f;
    const auto run = f.legacy("0.1.4");
    const auto file = run / "_PipelineCache/compiled";
    const auto size = show26_install::kept_bytes(f.install, f.packages);
    CHECK(CreateHardLinkW((f.install / "untouched-shared-copy").c_str(), file.c_str(), nullptr));
    CHECK(show26_install::kept_bytes(f.install, f.packages) == size);
    CHECK(f.clean().removed > 0);
    CHECK(versions::read_record(f.install / "untouched-shared-copy") == "compiled shader data");
}

TEST(show26_cleanup_compacts_an_existing_full_run_archive)
{
    cleanup_fixture f;
    const auto run = f.legacy("0.1.4");
    f.put(run / "_sd/save.dat", "archived progress");
    CHECK(make_dump_junction(run / "app0/dump", f.dump));
    const auto old = f.install / "legacy-archives" / "0.1.4-0123456789abcdef";
    f.put(old / "origin.txt", utils::string::path_to_utf8(run) + "\n\n0.1.4\n");
    fs::rename(run, old / "run");
    const auto result = f.clean();
    CHECK(!result.retry && !result.review && result.removed);
    CHECK(!fs::exists(old));
    CHECK(versions::read_record(f.dump / "sentinel") == "original dump");
    CHECK(show26_install::has_archives(f.install));
    const auto entry = fs::directory_iterator(f.install / "archive");
    CHECK(versions::read_record(entry->path() / "_sd/save.dat") == "archived progress");
    CHECK(!fs::exists(entry->path() / "app0"));
    CHECK(!fs::exists(entry->path() / "libs"));
}

TEST(show26_cleanup_retries_an_empty_legacy_out_directory_held_open)
{
    cleanup_fixture f;
    const auto run = f.legacy("0.1.4");
    const auto out = run.parent_path();
    fs::remove_all(run);
    {
        const paths::handle hold(CreateFileW(out.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
        CHECK(hold);
        CHECK(f.clean().retry);
        CHECK(fs::exists(out));
    }
    CHECK(!f.clean().retry);
    CHECK(!fs::exists(out.parent_path()));
}

TEST(show26_cleanup_retries_disposable_files_without_duplicating_archives)
{
    cleanup_fixture f;
    const auto run = f.legacy("0.1.4");
    const auto zip = f.packages / "show26-downloads" / (std::string(64, 'e') + ".zip");
    f.put(run / "_sd/save.dat", "divergent");
    f.put(zip, "locked obsolete ZIP");
    {
        const paths::handle hold(CreateFileW(zip.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
            OPEN_EXISTING, 0, nullptr));
        CHECK(hold);
        CHECK(f.clean().retry);
        CHECK(fs::exists(zip));
        CHECK(show26_install::has_archives(f.install));
    }
    CHECK(!f.clean().retry);
    CHECK(!fs::exists(zip));
    CHECK(std::distance(fs::directory_iterator(f.install / "archive"), fs::directory_iterator{}) == 1);
}

TEST(show26_warns_only_when_the_data_root_is_too_deep_for_prepare)
{
    const auto synthetic = [](const std::size_t length)
    {
        std::wstring text = L"D:\\";
        text.append(length - text.size(), L'a');
        return fs::path(std::move(text));
    };
    CHECK(synthetic(80).wstring().size() == 80);
    CHECK(!show26_install::path_too_long(L"C:\\show-pc"));
    CHECK(!show26_install::path_too_long(synthetic(80)));
    CHECK(show26_install::path_too_long(synthetic(81)) == 81);
    // The player's failing install: a 105-character data root.
    CHECK(show26_install::path_too_long(synthetic(105)) == 105);
}

TEST(show26_selects_the_newest_release_and_prefers_the_original_index)
{
    using release_channel::channel;
    const release_channel::release legacy{"v0.1.5", "0.1.5", false, false, {}, {{"show26-set.json", {}, 1}}};
    const release_channel::release older{"v0.1.6", "0.1.6", false, false, {}, {{"set.json", {}, 1}}};
    release_channel::release newer{"v0.1.7", "0.1.7", false, false, {}, {{"set-v3.json", {}, 1}}};
    CHECK(show26_packages::index_for(legacy, true) == "show26-set.json");
    CHECK(show26_packages::index_for(older, true) == "set.json");
    CHECK(show26_packages::index_for(newer, true) == "set-v3.json");
    const auto chosen = show26_packages::choose({newer, older, legacy}, channel::stable, true);
    CHECK(chosen && chosen->version == newer.version);
    newer.assets.insert(newer.assets.begin(), release_channel::asset{"set.json", {}, 1});
    newer.assets.push_back({"show26-set.json", {}, 1});
    CHECK(show26_packages::index_for(newer, true) == "set.json");
    CHECK(show26_packages::index_for(newer, false) == "show26-set.json");
    newer.prerelease = true;
    const auto stable = show26_packages::choose({older, newer}, channel::stable, true);
    CHECK(stable && stable->version == older.version);
    const auto beta = show26_packages::choose({older, newer}, channel::beta, true);
    CHECK(beta && beta->version == newer.version);
}

TEST(show26_index_name_controls_schema_and_launcher_requirement)
{
    using release_channel::channel;
    const auto old = index_json();
    const auto existing = show26_sets::parse(old, "set.json");
    CHECK(existing && existing->min_launcher == "1.4.0" && existing->parts.size() == 4);
    const auto full = show26_packages::parse(std::format(
        R"({{"schema":1,"game":"show26","version":"0.1.6","channel":"stable","min_launcher":"1.2.1",)"
        R"("package":{{"name":"show26.zip","size":1,"sha256":"{}"}}}})", std::string(64, 'a')));
    CHECK(full && full->min_launcher == "1.2.1" && full->name == "show26.zip");
    for (const auto* game : {"show20", "show21", "show22", "show23", "show24", "show24intl"})
    {
        std::string rows, error;
        for (const auto* part : {"emulator", "server", "profile"})
        {
            if (!rows.empty()) rows += ',';
            rows += std::format(R"({{"part":"{}","version":"0.1.6","name":"{}.zip","size":1,"sha256":"{}"}})",
                part, part, std::string(64, 'a'));
        }
        const auto ps4 = set_manifest::parse(std::format(
            R"({{"schema":1,"game":"{}","version":"0.1.6","channel":"stable","min_launcher":"1.9.15","parts":[{}]}})",
            game, rows), error);
        CHECK(ps4 && ps4->game == game && ps4->min_launcher == "1.9.15" && ps4->packages[2].name == "profile.zip");
    }
    auto json = old;
    json.replace(json.find("1.4.0"), 5, "1.9.16-beta.8");
    CHECK(!show26_sets::parse(json));
    json.replace(json.find("schema") + 8, 1, "3");
    CHECK(!show26_sets::parse(json));
    CHECK(!show26_sets::parse(old, "set-v3.json"));
    CHECK(!show26_sets::parse(json, "show26-set.json"));
    const auto set = show26_sets::parse(json, "set-v3.json");
    CHECK(set && set->min_launcher == "1.9.16-beta.8");
    release_channel::release release{"v" + set->version, set->version, true};
    for (const auto& row : set->parts) release.assets.push_back({row.name, {}, row.size});
    std::string needs;
    CHECK(!show26_sets::offer_error(*set, release, channel::beta, "1.9.16-beta.7", &needs).empty());
    CHECK(needs == "1.9.16-beta.8");
    const update_notice::entry notice{channel::beta, set->version, needs, 0, 1};
    const auto saved = update_notice::cache_write(notice, false, false);
    CHECK(saved);
    const auto restored = update_notice::parse(*saved);
    CHECK(restored && restored->needs_launcher == needs);
    for (const auto& entry : {std::optional{notice}, restored})
    {
        const auto update = update_notice::classify(entry, {"0.1.6", "0.1.6", "1.9.16-beta.7", ""});
        CHECK(update.kind == "needsLauncher" && update.min_launcher == needs);
    }
    CHECK(show26_sets::offer_error(*set, release, channel::beta, "1.9.16-beta.8", &needs).empty());
    CHECK(needs.empty());
    for (const auto* bad : {"invalid", "1.9", "1.9.16+build"})
    {
        auto invalid = json;
        invalid.replace(invalid.find("1.9.16-beta.8"), 13, bad);
        CHECK(!show26_sets::parse(invalid, "set-v3.json"));
    }
}

TEST(show26_download_keeps_the_index_name_and_filters_cached_updates_by_launcher)
{
    using release_channel::channel;
    set_fixture f;
    f.fill();
    const auto older = f.offer("0.1.6");
    CHECK(show26_sets::assemble(f.root, older.json, f.archives).empty());
    auto newer = f.offer("0.1.7");
    newer.json.replace(newer.json.find("schema") + 8, 1, "3");
    newer.json.replace(newer.json.find("1.4.0"), 5, "1.9.16-beta.8");
    const auto parsed = show26_sets::parse(newer.json, "set-v3.json");
    CHECK(parsed);
    newer.set = *parsed;
    const auto fetched = show26_sets::fetch(f.root, newer, {}, copy_download);
    CHECK(fetched.error.empty());
    CHECK(!fs::exists(fetched.package / "set.json"));
    CHECK(versions::read_record(fetched.package / "set-v3.json", 64 * 1024) == newer.json);
    const auto package = show26::read_package(fetched.package);
    CHECK(package.multipart && show26::verify_package(package).empty());
    const auto installed = show26_sets::cached(f.root, newer.set.version);
    CHECK(installed && installed->min_launcher == "1.9.16-beta.8");
    CHECK(show26_sets::activation_error(*installed, "1.9.16-beta.7", {}) ==
        "This Show 26 set requires launcher 1.9.16-beta.8 or newer.");
    CHECK(!show26_sets::activation_error(*installed, "1.9.16-beta.7", older.set.version).empty());
    CHECK(show26_sets::activation_error(*installed, "1.9.16-beta.7", installed->version).empty());
    CHECK(show26_sets::activation_error(*installed, "1.9.16-beta.8", {}).empty());
    const auto before = show26_sets::newest(f.root, channel::beta, "1.9.16-beta.7");
    CHECK(before && before->version == older.set.version);
    const auto after = show26_sets::newest(f.root, channel::beta, "1.9.16-beta.8");
    CHECK(after && after->version == newer.set.version);
    const auto cached = show26_sets::folder(f.root, older.set.version);
    const release_channel::release mixed{"v0.1.6", "0.1.6", true, false, {},
        {{"set-v3.json", {}, 1}, {"set.json", {}, 1}}};
    CHECK(show26_packages::index_for(mixed, true) == older.set.filename);
    CHECK(show26_sets::fetch(f.root, older, {}, copy_download).error.empty());
    CHECK(!fs::exists(cached / "set-v3.json"));
    f.put(cached / "set-v3.json", newer.json);
    const auto both = show26_sets::cached(f.root, older.set.version);
    CHECK(both && both->filename == "set.json");
    CHECK(show26_sets::fetch(f.root, older, {}, copy_download).error.empty());
    f.put(fetched.package / "set-v3.json", older.json);
    CHECK(!show26_sets::cached(f.root, newer.set.version));
}

TEST(show26_set_is_published_once_another_program_lets_go_of_a_new_file)
{
    using namespace std::chrono_literals;
    set_fixture fixture;
    fixture.fill();
    const auto version = "0.1.7-fixture";
    const auto offer = fixture.offer(version);
    const auto target = show26_sets::folder(fixture.root, version);
    const auto staged = [&] { return tests::staged_file(target.parent_path(), L".stage-", "show26-package.json"); };
    {
        tests::held_file scan(staged, 1h);
        CHECK(show26_sets::assemble(fixture.root, offer.json, fixture.archives, std::ref(scan)) ==
            "Could not publish the verified Show 26 set.");
        CHECK(!fs::exists(target));
        CHECK(std::ranges::all_of(fixture.archives, [](const auto& zip) { return fs::exists(zip); }));
    }
    tests::held_file scan(staged);
    CHECK(show26_sets::assemble(fixture.root, offer.json, fixture.archives, std::ref(scan)).empty());
    CHECK(scan.released && show26_sets::cached(fixture.root, version));
}

TEST(show26_unpacking_reports_the_bytes_written_of_all_parts)
{
    set_fixture fixture;
    fixture.fill();
    fixture.zip(0, {"runtime/relinker.exe", "runtime/libs/sys.prx"}, std::string(100'000, 'x'));
    const auto offer = fixture.offer("0.1.7-fixture");
    std::vector<std::pair<std::uint64_t, std::uint64_t>> seen;
    bool verified{}, order = true;
    show26_packages::progress report;
    report.verifying = [&] { verified = true; };
    report.unpacking = [&](const std::uint64_t done, const std::uint64_t total)
    {
        order &= verified && done <= total && (seen.empty() || done >= seen.back().first);
        seen.emplace_back(done, total);
    };
    CHECK(show26_sets::fetch(fixture.root, offer, report, copy_download).error.empty());
    const std::uint64_t all = 2 * 100'000 + 6 * 7; // "fixture" in the six other files
    CHECK(order && seen.size() > 8);
    if (seen.empty()) return;
    CHECK((seen.front() == std::pair<std::uint64_t, std::uint64_t>{0, all}));
    CHECK((seen.back() == std::pair<std::uint64_t, std::uint64_t>{all, all}));

    // Cancel in the middle ends it as before, and nothing is published.
    const auto next = fixture.offer("0.1.7-fixture.1");
    bool stop{};
    report.cancelled = [&] { return stop; };
    report.unpacking = [&](const std::uint64_t done, std::uint64_t) { stop = done > 0; };
    CHECK(show26_sets::fetch(fixture.root, next, report, copy_download).error == "cancelled");
    CHECK(!fs::exists(show26_sets::folder(fixture.root, next.set.version)));
}
