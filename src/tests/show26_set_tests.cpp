#include "std_include.hpp"
#include "test.hpp"

#include "updater/show26_sets.hpp"
#include "games/show26_install.hpp"
#include "show23/input_paths.hpp"
#include "tools/archive.hpp"

#include <array>
#include <fstream>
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
        const checked_download::progress_callback&, const checked_download::cancel_check&, std::string& digest)
    {
        const auto source = utils::string::utf8_to_path(url);
        downloads.push_back(source.filename());
        if (!fs::copy_file(source, destination)) return "Fixture download failed.";
        digest = paths::sha256(paths::inspect(destination, false, true)).value_or("");
        return {};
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
    show26_sets::prune(fixture.root, journal.retained_versions());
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
    show26_install::prune(install, fixture.root, journal);
    CHECK(!fs::exists(first.package));
    CHECK(fs::exists(second.package));
    CHECK(fs::exists(third.package));
    CHECK(fs::exists(fixture.root / "show26-sets/downloads" / (one.set.parts[0].sha256 + ".zip")));
    CHECK(!fs::exists(fixture.root / "show26-sets/downloads" / (one.set.parts[1].sha256 + ".zip")));
    CHECK(fs::exists(install / "prepared" / journal.current.input_key));
    CHECK(fs::exists(install / "prepared" / previous_key));
    CHECK(!fs::exists(install / "prepared" / stale_key));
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

TEST(show26_retirement_removes_accounted_saves_archives_different_saves_and_keeps_unsafe_runs)
{
    set_fixture fixture;
    const auto install = fixture.root / "managed";
    const auto legacy = fixture.root / "show26-0.1.5" / "out";
    set_fixture::put(install / ".install26.lock", "");
    set_fixture::put(install / "run/_sd/save.dat", "accounted");
    const auto run = [&](const char* id, const char* save)
    {
        const auto root = legacy / id;
        set_fixture::put(root / "preview26.json",
            R"({"inputs":{"title":"PPSA30630","version":"01.018.000","package_version":"0.1.5","h2h":false},"files":{}})");
        set_fixture::put(root / "_sd/save.dat", save);
        return root;
    };
    const auto accounted = run("launcher-0123456789abcdef", "accounted");
    const auto divergent = run("launcher-1123456789abcdef", "other save");
    const auto unfamiliar = run("launcher-2123456789abcdef", "player data");
    set_fixture::put(unfamiliar / "unknown-save.dat", "unclassified");
    const auto linked = run("launcher-3123456789abcdef", "shared save");
    CHECK(CreateHardLinkW((linked / "_sd/extra.dat").c_str(), (linked / "_sd/save.dat").c_str(), nullptr));
    using show26_install::retirement;
    CHECK(show26_install::retire_legacy(install, accounted, "0.1.5") == retirement::removed);
    CHECK(show26_install::retire_legacy(install, divergent, "0.1.5") == retirement::archived);
    CHECK(show26_install::retire_legacy(install, unfamiliar, "0.1.5") == retirement::kept);
    CHECK(show26_install::retire_legacy(install, linked, "0.1.5") == retirement::kept);
    CHECK(!fs::exists(accounted) && !fs::exists(divergent) && fs::exists(unfamiliar) && fs::exists(linked));
    CHECK(versions::read_record(install / "run/_sd/save.dat") == "accounted");
}
