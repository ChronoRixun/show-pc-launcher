#include "std_include.hpp"
#include "test.hpp"
#include "show23/input_paths.hpp"
#include "show23/card_import.hpp"
#include "updater/part_store.hpp"
#include "updater/game_channel.hpp"
#include "updater/update_notice.hpp"
#include <format>
#include "games/game.hpp"
#include "games/dry_run.hpp"
#include "show23/server_paths.hpp"
#include <Windows.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <future>
#include <io.h>
#include <iterator>
#include <optional>
#include <regex>
#include <thread>
#include <rapidjson/writer.h>
#include <utils/finally.hpp>

namespace
{
    namespace fs = std::filesystem;
    // The descriptor list these Show 23-shaped fixtures satisfy.
    const parts::server_files show23_server = games::show23.server_files;
    constexpr auto digest = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    void write(const fs::path& path, std::string_view data)
    {
        fs::create_directories(path.parent_path());
        std::ofstream file(path, std::ios::binary);
        if (!file.write(data.data(), static_cast<std::streamsize>(data.size())))
            throw std::runtime_error("Could not write runtime fixture");
    }

    std::string read(const fs::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file) throw std::runtime_error("Could not read runtime fixture");
        return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    }

    // Runs action with stdout sent to file and returns what it wrote. The logger also writes its
    // lines to stdout when the test has no launcher data directory.
    std::string capture_log(const fs::path& file, const std::function<void()>& action)
    {
        {
            std::FILE* output{};
            CHECK(_wfopen_s(&output, file.c_str(), L"wb") == 0);
            if (!output) return "(not captured)";
            const auto close = utils::finally([&] { std::fclose(output); });
            const auto console = _fileno(stdout);
            const auto saved = _dup(console);
            CHECK(saved >= 0);
            if (saved < 0) return "(not captured)";
            const auto restore = utils::finally([&]
            {
                std::fflush(stdout);
                _dup2(saved, console);
                _close(saved);
            });
            std::fflush(stdout);
            const auto redirected = _dup2(_fileno(output), console) == 0;
            CHECK(redirected);
            if (!redirected) return "(not captured)";
            action();
        }
        auto log = read(file);
        std::fputs(log.c_str(), stdout);
        return log;
    }

    struct fixture
    {
        fs::path root, bundle, install;
        std::string version;
        explicit fixture(std::string release = "0.1.0") : version(std::move(release))
        {
            static unsigned serial{};
            root = fs::current_path() / "build" / ("bundle fixture " + std::to_string(GetCurrentProcessId()) +
                " " + std::to_string(GetTickCount64()) + " " + std::to_string(++serial));
            bundle = root / "source";
            install = root / "install";
            write(bundle / "manifests/runtime.txt", version + "\n");
            engine();
            part("server", "server", {"python/python.exe", "olserver.py", "roster_decode.py", "card_import.py", "manual_mode.py",
                "tables/ol-messages.csv", "replies/fixture.xml"});
            part("profile", "tools/profile", {"defaults.txt"});
            write(install / "data/profiles/default/user/save", "preserve");
        }
        ~fixture()
        {
            std::error_code error;
            fs::remove_all(root, error);
        }
        void engine(std::initializer_list<const char*> extra = {})
        {
            std::vector<const char*> files{"bb-probe.exe", "MANIFEST.tsv", "bbport.ini", "input.ini", "prepare.py",
                "prep/prepare.py", "prep/link_modules.py", "prep/link_libc.py", "prep/content_profile.py"};
            files.insert(files.end(), extra);
            part("emulator", "emulator", files);
        }

        void part(std::string_view name, std::string_view directory, const std::vector<const char*>& files)
        {
            for (auto file : files) write(bundle / "runtime" / version / directory / file, "abc");
            rapidjson::StringBuffer buf;
            rapidjson::Writer<rapidjson::StringBuffer> out(buf);
            out.StartObject();
            out.Key("schema"); out.Int(1);
            out.Key("part"); out.String(name.data(), static_cast<rapidjson::SizeType>(name.size()));
            out.Key("version"); out.String(version.c_str());
            out.Key("channel"); out.String(release_channel::is_prerelease(version) ? "beta" : "stable");
            out.Key("min_launcher"); out.String(version.c_str());
            out.Key("files"); out.StartArray();
            for (auto file : files)
            {
                out.StartObject();
                out.Key("path"); out.String(file);
                out.Key("size"); out.Int(3);
                out.Key("sha256"); out.String(digest);
                out.EndObject();
            }
            out.EndArray();
            out.Key("compatibility"); out.StartObject();
            for (auto other : {"launcher", "emulator", "server", "profile"})
                if (name != other) { out.Key(other); out.String("*"); }
            out.EndObject();
            out.EndObject();
            write(bundle / "manifests" / version / (std::string(name) + ".json"), buf.GetString());
        }
    };
}

TEST(show24intl_runtime_requires_its_profile_and_builder_through_rollback)
{
    fixture old("0.2.0"), next("0.2.1");
    auto pilot = show23_server;
    pilot.international_classic = true;
    CHECK(!parts::stage_bundled_runtime(old.bundle, old.install, next.version, pilot));
    const auto mark = [](const fixture& f)
    {
        const auto path = f.bundle / "manifests" / f.version / "profile.json";
        write(path, read(path).insert(1, R"("edition":"intl-classic",)"));
    };
    mark(old);
    CHECK(!parts::stage_bundled_runtime(old.bundle, old.install, next.version, pilot));
    for (auto* f : {&old, &next})
    {
        f->part("profile", "tools/profile", {"defaults.txt", parts::edition_builder});
        mark(*f);
    }
    CHECK(!parts::stage_bundled_runtime(old.bundle, old.install, next.version, show23_server));
    CHECK(parts::stage_bundled_runtime(old.bundle, old.install, next.version, pilot));
    CHECK(!parts::inspect_bundled_runtime(next.bundle, old.install, next.version, show23_server).ready);
    CHECK(parts::change_runtime(next.bundle, old.install, next.version, pilot, parts::runtime_change::update).empty());
    CHECK(parts::change_runtime(next.bundle, old.install, next.version, pilot, parts::runtime_change::rollback).empty());
    CHECK(parts::inspect_bundled_runtime(old.bundle, old.install, next.version, pilot).ready);
}

TEST(runtime_update_commits_a_verified_slot_and_preserves_the_previous_one)
{
    fixture old("0.2.0"), next("0.2.1");
    CHECK(parts::stage_bundled_runtime(old.bundle, old.install, old.version, show23_server));
    const auto state = old.install / "data/profiles/default/server/state.json";
    const auto floor = old.install / "manifests/server-state-version.txt";
    write(state, "player progress");
    const auto status = parts::inspect_bundled_runtime(next.bundle, old.install, next.version, show23_server);
    CHECK(status.ready && status.update_version == next.version && status.rollback_version.empty());
    CHECK(parts::change_runtime(next.bundle, old.install, next.version, show23_server, parts::runtime_change::update).empty());
    std::string details;
    CHECK(parts::verify_play_runtime(parts::read_runtime(old.install), next.version, details));
    CHECK(read(old.install / "manifests/runtime.txt") == "0.2.1\n");
    CHECK(fs::exists(old.install / "runtime/0.2.0/emulator/bb-probe.exe"));
    CHECK(read(state) == "player progress" && read(floor) == "0.2.0\n");
    CHECK(parts::inspect_bundled_runtime(next.bundle, old.install, next.version, show23_server).rollback_version == old.version);
    CHECK(parts::change_runtime(next.bundle, old.install, next.version, show23_server, parts::runtime_change::rollback).empty());
    CHECK(read(old.install / "manifests/runtime.txt") == "0.2.0\n");
}

TEST(runtime_update_whose_new_runtime_fails_its_check_can_be_undone)
{
    fixture old("0.2.0"), next("0.2.1");
    CHECK(parts::stage_bundled_runtime(old.bundle, old.install, old.version, show23_server));
    // Damage without an earlier runtime: nothing to undo, only Repair.
    write(old.install / "runtime/0.2.0/emulator/bb-probe.exe", "damaged");
    CHECK(parts::inspect_bundled_runtime(old.bundle, old.install, old.version, show23_server).undo_version.empty());
    write(old.install / "runtime/0.2.0/emulator/bb-probe.exe", "abc");
    CHECK(parts::inspect_bundled_runtime(old.bundle, old.install, old.version, show23_server).ready);
    CHECK(parts::change_runtime(next.bundle, old.install, next.version, show23_server, parts::runtime_change::update).empty());
    write(old.install / "runtime/0.2.1/emulator/bb-probe.exe", "damaged");
    const auto failed = parts::inspect_bundled_runtime(next.bundle, old.install, next.version, show23_server);
    CHECK(!failed.ready && failed.rollback_version.empty() && failed.undo_version == old.version);
    CHECK(parts::change_runtime(next.bundle, old.install, next.version, show23_server, parts::runtime_change::rollback,
                                old.version).empty());
    CHECK(read(old.install / "manifests/runtime.txt") == "0.2.0\n");
    const auto restored = parts::inspect_bundled_runtime(next.bundle, old.install, next.version, show23_server);
    CHECK(restored.ready && restored.undo_version.empty());
}

TEST(runtime_preserves_ratings_capability_across_staging_repair_and_restore)
{
    fixture old("0.1.1"), capable("0.1.2"), next("0.1.3");
    const auto relative = fs::path("manifests/0.1.2/server.json");
    const auto plain = read(capable.bundle / relative);
    write(capable.bundle / relative, R"({"ratings_import_v1":true,)" + plain.substr(1));
    const auto enabled = [&] { return parts::supports_ratings_import(parts::read_runtime(old.install)); };
    CHECK(parts::stage_bundled_runtime(old.bundle, old.install, old.version, show23_server));
    CHECK(!enabled());
    CHECK(parts::change_runtime(capable.bundle, old.install, capable.version, show23_server, parts::runtime_change::update).empty());
    CHECK(enabled());
    write(old.install / relative, plain);
    write(old.install / "runtime/0.1.2/server/olserver.py", "bad");
    CHECK(parts::repair_bundled_runtime(capable.bundle, old.install, capable.version, show23_server).empty());
    CHECK(enabled());
    CHECK(parts::change_runtime(next.bundle, old.install, next.version, show23_server, parts::runtime_change::update).empty());
    CHECK(!enabled());
    CHECK(parts::change_runtime(next.bundle, old.install, next.version, show23_server, parts::runtime_change::rollback).empty());
    CHECK(enabled());
}

TEST(runtime_update_refuses_busy_incompatible_or_corrupt_targets)
{
    fixture old("0.2.0"), next("0.2.1");
    CHECK(parts::stage_bundled_runtime(old.bundle, old.install, old.version, show23_server));
    const auto update = [&] { return parts::change_runtime(next.bundle, old.install, next.version, show23_server, parts::runtime_change::update); };
    {
        const parts::runtime_lease playing(old.install, false);
        CHECK(playing);
        CHECK(update() == "in-use");
    }
    {
        const show23::activity_lock playing;
        CHECK(playing);
        CHECK(update() == "in-use");
    }
    const auto manifest = next.bundle / "manifests/0.2.1/server.json";
    const auto original = read(manifest);
    auto incompatible = original;
    const auto rule = incompatible.find("\"launcher\":\"*\"");
    CHECK(rule != std::string::npos);
    if (rule == std::string::npos) return;
    incompatible.replace(rule, std::string_view("\"launcher\":\"*\"").size(), "\"launcher\":\">=9.0.0\"");
    write(manifest, incompatible);
    CHECK(!update().empty());
    write(manifest, original);
    write(next.bundle / "runtime/0.2.1/server/olserver.py", "bad");
    CHECK(!update().empty());
    CHECK(read(old.install / "manifests/runtime.txt") == "0.2.0\n");
    CHECK(!fs::exists(old.install / "runtime/0.2.1"));
}

TEST(runtime_changes_retry_a_brief_exclusive_lease_and_report_a_persistent_one)
{
    fixture old("0.2.0"), next("0.2.1");
    CHECK(parts::stage_bundled_runtime(old.bundle, old.install, old.version, show23_server));
    const auto marker = old.install / "manifests/runtime.txt";
    const auto update = [&]
    {
        return parts::change_runtime(next.bundle, old.install, next.version, show23_server, parts::runtime_change::update);
    };
    {
        const parts::runtime_lease held(old.install, true);
        CHECK(held);
        const auto start = std::chrono::steady_clock::now();
        CHECK(update() == "in-use");
        CHECK(std::chrono::steady_clock::now() - start >= std::chrono::seconds(3));
        CHECK(read(marker) == "0.2.0\n");
    }

    const auto with_brief_lease = [&](const auto& change)
    {
        std::promise<bool> opened;
        auto ready = opened.get_future();
        std::jthread holder([&]
        {
            const parts::runtime_lease held(old.install, true);
            opened.set_value(static_cast<bool>(held));
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
        });
        CHECK(ready.get());
        CHECK(change().empty());
    };

    const auto damaged = old.install / "runtime/0.2.0/emulator/bb-probe.exe";
    write(damaged, "bad");
    with_brief_lease([&] { return parts::repair_bundled_runtime(old.bundle, old.install, old.version, show23_server); });
    CHECK(read(damaged) == "abc");
    const auto log = capture_log(old.root / "lease.log", [&] { with_brief_lease(update); });
    CHECK(read(marker) == "0.2.1\n");
    CHECK(std::regex_match(log, std::regex(R"(runtime lease: update waited [0-9]+ ms \(acquired\)\r?\n)")));
}

TEST(named_shared_leases_wait_only_for_an_exclusive_holder)
{
    using namespace std::chrono;
    const fixture f;
    fs::create_directories(f.install / "manifests");
    const auto started = [&](const auto& run) { const auto start = steady_clock::now(); run(); return steady_clock::now() - start; };

    // A status probe holds the exclusive lease for about 500 ms while Play starts.
    {
        std::promise<bool> opened;
        auto ready = opened.get_future();
        std::jthread probe([&]
        {
            const parts::runtime_lease held(f.install, true);
            opened.set_value(static_cast<bool>(held));
            std::this_thread::sleep_for(milliseconds(500));
        });
        CHECK(ready.get());
        bool acquired{};
        nanoseconds waited{};
        const auto log = capture_log(f.root / "play-brief.log", [&]
        {
            waited = started([&] { acquired = static_cast<bool>(parts::runtime_lease(f.install, false, "play")); });
        });
        CHECK(acquired);
        CHECK(waited >= milliseconds(400) && waited < seconds(2));
        CHECK(std::regex_match(log, std::regex(R"(runtime lease: play waited [0-9]+ ms \(acquired\)\r?\n)")));
    }

    // A holder that keeps it (a Repair or update in progress) is refused after the window.
    {
        const parts::runtime_lease repair(f.install, true);
        CHECK(repair);
        std::optional<parts::runtime_lease> play;
        nanoseconds waited{};
        const auto log = capture_log(f.root / "play-held.log", [&]
        {
            waited = started([&] { play.emplace(f.install, false, "play"); });
        });
        CHECK(!*play && play->busy());
        CHECK(waited >= milliseconds(2900) && waited < seconds(5));
        CHECK(std::regex_match(log, std::regex(R"(runtime lease: play waited [0-9]+ ms \(still in use\)\r?\n)")));
    }

    // A running game holds a shared lease for its whole session; another shared taker never waits on it,
    // and a Repair still waits for it and is refused.
    {
        const parts::runtime_lease game(f.install, false);
        CHECK(game);
        bool acquired{};
        nanoseconds waited{};
        const auto log = capture_log(f.root / "play-shared.log", [&]
        {
            waited = started([&] { acquired = static_cast<bool>(parts::runtime_lease(f.install, false, "card import")); });
        });
        CHECK(acquired);
        CHECK(waited < seconds(1)); // a busy PC opens files slowly; the empty log says that it did not wait
        CHECK(log.empty());
        std::optional<parts::runtime_lease> repair;
        waited = started([&] { repair.emplace(f.install, true, "repair"); });
        CHECK(!*repair && repair->busy());
        CHECK(waited >= milliseconds(2900));
    }
    CHECK(parts::runtime_lease(f.install, true));
}

TEST(a_stopped_play_ends_its_lease_wait_at_once)
{
    using namespace std::chrono;
    const fixture f;
    fs::create_directories(f.install / "manifests");
    const parts::runtime_lease repair(f.install, true);
    CHECK(repair);
    std::atomic_bool stop{};
    steady_clock::time_point stopped_at;
    std::jthread player([&]
    {
        std::this_thread::sleep_for(milliseconds(200));
        stopped_at = steady_clock::now();
        stop = true;
    });
    std::optional<parts::runtime_lease> play;
    steady_clock::time_point ended;
    const auto log = capture_log(f.root / "play-stop.log", [&]
    {
        play.emplace(f.install, false, "play", [&] { return stop.load(); });
        ended = steady_clock::now();
    });
    player.join();
    CHECK(!*play);
    CHECK(ended >= stopped_at && ended - stopped_at < milliseconds(100));
    CHECK(std::regex_match(log, std::regex(R"(runtime lease: play waited [0-9]+ ms \(stopped\)\r?\n)")));
    // Stop already pressed: no wait at all.
    const auto start = steady_clock::now();
    CHECK(!parts::runtime_lease(f.install, false, "play", [] { return true; }));
    CHECK(steady_clock::now() - start < milliseconds(100));
}

TEST(runtime_update_retries_each_inactive_publication_state)
{
    for (const unsigned reached : {0u, 1u, 2u, 3u})
    {
        fixture old("0.2.0"), next("0.2.1");
        CHECK(parts::stage_bundled_runtime(old.bundle, old.install, old.version, show23_server));
        if (reached >= 1) fs::copy(next.bundle / "manifests/0.2.1", old.install / "manifests/0.2.1", fs::copy_options::recursive);
        if (reached >= 2) fs::copy(next.bundle / "runtime/0.2.1", old.install / "runtime/0.2.1", fs::copy_options::recursive);
        if (reached >= 3) write(old.install / "manifests/runtime-history/0.2.1.txt", "0.2.0\n");
        std::string details;
        CHECK(read(old.install / "manifests/runtime.txt") == "0.2.0\n");
        CHECK(parts::verify_play_runtime(parts::read_runtime(old.install), next.version, details));
        if (reached >= 2)
        {
            const auto file = old.install / "runtime/0.2.1/server/olserver.py";
            write(file, "bad");
            CHECK(!parts::change_runtime(next.bundle, old.install, next.version, show23_server, parts::runtime_change::update).empty());
            CHECK(read(file) == "bad" && read(old.install / "manifests/runtime.txt") == "0.2.0\n");
            write(file, "abc");
        }
        CHECK(parts::change_runtime(next.bundle, old.install, next.version, show23_server, parts::runtime_change::update).empty());
        CHECK(read(old.install / "manifests/runtime.txt") == "0.2.1\n");
    }
}

TEST(runtime_restore_does_not_require_an_external_bundle)
{
    fixture old("0.2.0"), next("0.2.1");
    CHECK(parts::stage_bundled_runtime(old.bundle, old.install, old.version, show23_server));
    CHECK(parts::change_runtime(next.bundle, old.install, next.version, show23_server, parts::runtime_change::update).empty());
    CHECK(parts::change_runtime({}, old.install, next.version, show23_server, parts::runtime_change::rollback, old.version).empty());
    CHECK(read(old.install / "manifests/runtime.txt") == "0.2.0\n");
}

TEST(runtime_rollback_refuses_an_older_server_after_the_floor_advances)
{
    fixture old("0.2.0"), next("0.2.1");
    CHECK(parts::stage_bundled_runtime(old.bundle, old.install, old.version, show23_server));
    CHECK(parts::change_runtime(next.bundle, old.install, next.version, show23_server, parts::runtime_change::update).empty());
    CHECK(parts::remember_server_state_version(old.install, next.version));
    const auto status = parts::inspect_bundled_runtime(next.bundle, old.install, next.version, show23_server);
    CHECK(status.rollback_version.empty() && status.rollback_blocked);
    CHECK(!parts::change_runtime(next.bundle, old.install, next.version, show23_server, parts::runtime_change::rollback).empty());
    CHECK(read(old.install / "manifests/runtime.txt") == "0.2.1\n");
}

TEST(runtime_update_leaves_the_active_slot_when_the_marker_cannot_be_replaced)
{
    fixture old("0.2.0"), next("0.2.1");
    CHECK(parts::stage_bundled_runtime(old.bundle, old.install, old.version, show23_server));
    const auto marker = old.install / "manifests/runtime.txt";
    {
        const show23::input_paths::handle lock(CreateFileW(marker.c_str(), GENERIC_READ, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        CHECK(lock);
        if (!lock) return;
        CHECK(!parts::change_runtime(next.bundle, old.install, next.version, show23_server, parts::runtime_change::update).empty());
        CHECK(read(marker) == "0.2.0\n");
        CHECK(fs::is_directory(old.install / "runtime/0.2.1"));
    }
    CHECK(parts::change_runtime(next.bundle, old.install, next.version, show23_server, parts::runtime_change::update).empty());
    CHECK(read(marker) == "0.2.1\n");
}

TEST(play_verification_requires_listed_engine_files_and_checks_their_hashes)
{
    fixture f;
    std::string message;
    f.part("emulator", "emulator", {"shadPS4.exe"});
    CHECK(parts::verify_runtime(parts::read_runtime(f.bundle), "0.1.0", message));
    CHECK(!parts::verify_play_runtime(parts::read_runtime(f.bundle), "0.1.0", message));
    CHECK(message.find("bb-probe.exe") != std::string::npos);
    CHECK(!parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
    CHECK(fs::remove(f.bundle / "runtime/0.1.0/emulator/shadPS4.exe"));
    f.engine({"fixture-codec.dll"});
    CHECK(parts::verify_play_runtime(parts::read_runtime(f.bundle), "0.1.0", message));
    const auto dll = f.bundle / "runtime/0.1.0/emulator/fixture-codec.dll";
    write(dll, "bad");
    CHECK(!parts::verify_play_runtime(parts::read_runtime(f.bundle), "0.1.0", message));
    CHECK(message.find("fixture-codec.dll") != std::string::npos);
}

TEST(bundled_runtime_stages_and_verifies_files_without_touching_user_data)
{
    fixture f;
    CHECK(parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
    std::string error;
    CHECK(parts::verify_runtime(parts::read_runtime(f.install), "0.1.0", error));
    const auto save = f.install / "data/profiles/default/user/save";
    const auto exe = f.install / "runtime/0.1.0/emulator/bb-probe.exe";
    const auto marker = f.install / "manifests/runtime.txt";
    const auto before = fs::last_write_time(exe);
    const auto before_marker = fs::last_write_time(marker);
    fs::remove_all(f.bundle);
    CHECK(parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
    CHECK(fs::last_write_time(exe) == before && fs::last_write_time(marker) == before_marker);
    std::string content;
    std::ifstream(save) >> content;
    CHECK(content == "preserve");
}

TEST(bundled_runtime_refuses_downgraded_or_unidentified_server_state)
{
    fixture f;
    const auto floor = f.install / "manifests/server-state-version.txt";
    const auto state = f.install / "data/profiles/default/server/state.json";
    write(state, R"({"progress":"preserve"})");
    CHECK(!parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
    CHECK(read(state) == R"({"progress":"preserve"})");
    CHECK(fs::remove(state));
    CHECK(parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
    CHECK(read(floor) == "0.1.0\n");
    write(state, R"({"progress":"newer"})");
    write(floor, "0.2.0\n");
    std::string message;
    CHECK(!parts::verify_play_runtime(parts::read_runtime(f.install), "0.1.0", message));
    CHECK(message.find("newer local server") != std::string::npos);
    CHECK(!parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
    CHECK(!parts::inspect_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server).repairable);
    CHECK(!parts::repair_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server).empty());
    CHECK(read(floor) == "0.2.0\n" && read(state) == R"({"progress":"newer"})");
}

TEST(bundled_runtime_leaves_damage_for_explicit_same_version_repair)
{
    fixture f;
    CHECK(parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
    const auto exe = f.install / "runtime/0.1.0/emulator/bb-probe.exe";
    const auto marker = f.install / "manifests/runtime.txt";
    const auto old_manifest = f.install / "manifests/0.1.0/emulator.json";
    const auto healthy = f.install / "runtime/0.1.0/server/olserver.py";
    const auto extra = f.install / "runtime/0.1.0/emulator/player-notes.txt";
    const auto marker_time = fs::last_write_time(marker);
    const auto manifest = read(old_manifest) + "\n";
    write(old_manifest, manifest);
    const auto manifest_time = fs::last_write_time(old_manifest);
    fs::last_write_time(healthy, fs::last_write_time(healthy) - std::chrono::hours(48));
    const auto healthy_time = fs::last_write_time(healthy);
    write(extra, "keep in slot");
    write(exe, "bad");
    const auto damaged = parts::inspect_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server);
    CHECK(!damaged.ready && !damaged.fresh && damaged.repairable);
    CHECK(damaged.message.find("Game engine / bb-probe.exe") != std::string::npos);
    CHECK(!parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
    CHECK(read(exe) == "bad");
    CHECK(parts::repair_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server).empty());
    CHECK(parts::inspect_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server).ready);
    CHECK(read(exe) == "abc");
    CHECK(fs::last_write_time(marker) == marker_time);
    CHECK(read(old_manifest) == manifest && fs::last_write_time(old_manifest) == manifest_time);
    CHECK(fs::last_write_time(healthy) == healthy_time);
    CHECK(read(extra) == "keep in slot");
    CHECK(read(f.install / "data/profiles/default/user/save") == "preserve");

    write(exe, "more damage");
    CHECK(parts::repair_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server).empty());
    CHECK(read(exe) == "abc");
    CHECK(fs::last_write_time(healthy) == healthy_time);
    CHECK(read(extra) == "keep in slot");
}

TEST(bundled_runtime_keeps_completed_repairs_when_a_later_file_is_locked)
{
    for (const auto* locked_file : {"emulator/support.dll", "server/olserver.py"})
    {
        fixture f;
        f.engine({"support.dll"});
        CHECK(parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
        const auto slot = f.install / "runtime/0.1.0";
        const auto exe = slot / "emulator/bb-probe.exe";
        const auto target = slot / locked_file;
        const auto missing = slot / "tools/profile/defaults.txt";
        write(exe, "bad");
        write(target, "bad");
        CHECK(fs::remove(missing));

        const show23::input_paths::handle directory(CreateFileW(slot.c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
        CHECK(directory);
        {
            const show23::input_paths::handle lock(CreateFileW(target.c_str(), GENERIC_READ, FILE_SHARE_READ,
                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
            CHECK(lock);
            CHECK(!parts::runtime_in_use(f.install));
            CHECK(parts::repair_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server) == "in-use");
            CHECK(read(exe) == "abc");
            CHECK(read(target) == "bad");
            CHECK(!fs::exists(missing));
        }
        fs::last_write_time(exe, fs::last_write_time(exe) - std::chrono::hours(48));
        const auto repaired_time = fs::last_write_time(exe);
        CHECK(parts::repair_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server).empty());
        CHECK(parts::inspect_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server).ready);
        CHECK(fs::last_write_time(exe) == repaired_time);
        CHECK(read(target) == "abc" && read(missing) == "abc");
    }
}

TEST(bundled_runtime_refuses_staging_and_repair_from_a_corrupt_bundle)
{
    fixture f;
    CHECK(parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
    const auto exe = f.install / "runtime/0.1.0/emulator/bb-probe.exe";
    write(exe, "bad");
    write(f.bundle / "runtime/0.1.0/server/python/python.exe", "bad");
    const auto other = f.root / "other";
    CHECK(!parts::stage_bundled_runtime(f.bundle, other, "0.1.0", show23_server));
    CHECK(!fs::exists(other / "manifests/runtime.txt"));
    CHECK(!parts::repair_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server).empty());
    CHECK(read(exe) == "bad");
}

TEST(bundled_runtime_completes_a_markerless_slot_only_with_exact_manifests_and_files)
{
    fixture f;
    CHECK(parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
    const auto marker = f.install / "manifests/runtime.txt";
    const auto manifest = f.install / "manifests/0.1.0/emulator.json";
    const auto exe = f.install / "runtime/0.1.0/emulator/bb-probe.exe";
    CHECK(fs::remove(marker));
    const auto original = read(manifest);
    write(manifest, original + "\n");
    CHECK(!parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
    CHECK(!fs::exists(marker));
    write(manifest, original);
    write(exe, "bad");
    CHECK(!parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
    CHECK(!fs::exists(marker));
    CHECK(read(exe) == "bad");
    write(exe, "abc");
    const auto extra = f.install / "runtime/0.1.0/emulator/unlisted.txt";
    write(extra, "unknown");
    CHECK(!parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
    CHECK(!fs::exists(marker));
    CHECK(read(extra) == "unknown");
    CHECK(fs::remove(extra));
    const auto extra_manifest = f.install / "manifests/0.1.0/unlisted.json";
    write(extra_manifest, "{}");
    CHECK(!parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
    CHECK(read(extra_manifest) == "{}");
    CHECK(fs::remove(extra_manifest));
    const auto before = fs::last_write_time(exe);
    CHECK(parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
    CHECK(read(marker) == "0.1.0\n");
    CHECK(fs::last_write_time(exe) == before);
}

TEST(bundled_runtime_recovers_between_slot_and_manifest_renames)
{
    fixture f;
    CHECK(parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
    const auto marker = f.install / "manifests/runtime.txt";
    const auto manifests = f.install / "manifests/0.1.0";
    const auto private_stage = f.install / "runtime/.bundled-123-456-7";
    const auto partial_stage = f.install / "runtime/.bundled-123-456-8";
    const auto unrelated = f.install / "runtime/.bundled-123-456-9";
    const auto backup = f.install / "runtime/.repair-0.1.0-1";
    const auto exe = f.install / "runtime/0.1.0/emulator/bb-probe.exe";
    CHECK(fs::remove(marker));
    fs::create_directories(private_stage / "manifests");
    fs::rename(manifests, private_stage / "manifests/0.1.0");
    write(private_stage / ".fresh-stage", "show23-fresh-runtime-v1\n0.1.0\n");
    write(partial_stage / ".fresh-stage", "show23-fresh-runtime-v1\n0.1.0\n");
    write(partial_stage / "runtime/0.1.0/emulator/bb-probe.exe", "partial copy");
    write(unrelated / "file", "keep");
    write(backup / "old/file", "keep");

    const auto candidate = private_stage / "manifests/0.1.0/emulator.json";
    const auto expected = read(candidate);
    write(candidate, expected + "\n");
    CHECK(!parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
    CHECK(!fs::exists(marker) && !fs::exists(manifests));
    write(candidate, expected);
    write(exe, "bad");
    CHECK(!parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
    CHECK(!fs::exists(marker) && !fs::exists(manifests));
    write(exe, "abc");
    const auto before = fs::last_write_time(exe);
    CHECK(parts::inspect_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server).fresh);
    CHECK(parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
    CHECK(read(marker) == "0.1.0\n");
    CHECK(read(manifests / "emulator.json") == expected);
    CHECK(fs::last_write_time(exe) == before);
    CHECK(!fs::exists(private_stage) && !fs::exists(partial_stage));
    CHECK(read(unrelated / "file") == "keep");
    CHECK(read(backup / "old/file") == "keep");
}

TEST(bundled_runtime_preserves_unknown_ahead_and_unreadable_install_states)
{
    fixture f;
    const auto unknown = f.install / "runtime/9.1.0/server/preserve";
    const auto marker = f.install / "manifests/runtime.txt";
    write(unknown, "existing");
    CHECK(!parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
    CHECK(!fs::exists(marker));
    CHECK(read(unknown) == "existing");
    write(marker, "9.1.0\n");
    CHECK(!parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
    CHECK(!parts::inspect_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server).repairable);
    CHECK(!parts::repair_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server).empty());
    CHECK(read(marker) == "9.1.0\n");
    write(marker, "?\n");
    CHECK(!parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
    CHECK(!parts::repair_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server).empty());
    CHECK(read(marker) == "?\n");
}

TEST(bundled_runtime_repair_requires_known_exact_part_versions)
{
    fixture f;
    CHECK(parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
    const auto manifest = f.install / "manifests/0.1.0/emulator.json";
    const auto exe = f.install / "runtime/0.1.0/emulator/bb-probe.exe";
    auto ahead = read(manifest);
    const auto version = ahead.find("\"version\":\"0.1.0\"");
    CHECK(version != std::string::npos);
    ahead.replace(version, std::string_view("\"version\":\"0.1.0\"").size(), "\"version\":\"9.1.0\"");
    write(manifest, ahead);
    CHECK(parts::inspect_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server).ready);
    CHECK(parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
    CHECK(!parts::repair_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server).empty());
    write(exe, "bad");
    CHECK(!parts::inspect_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server).repairable);
    CHECK(!parts::repair_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server).empty());
    CHECK(read(manifest) == ahead);
    CHECK(read(exe) == "bad");
    write(manifest, "unreadable");
    CHECK(!parts::inspect_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server).repairable);
    CHECK(!parts::repair_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server).empty());
    CHECK(read(manifest) == "unreadable");
    CHECK(read(exe) == "bad");
}

TEST(bundled_runtime_only_resumes_an_interrupted_repair_on_request)
{
    for (unsigned interruption = 0; interruption <= 3; ++interruption)
    {
        fixture f;
        CHECK(parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
        const auto slot = f.install / "runtime/0.1.0";
        const auto manifests = f.install / "manifests/0.1.0";
        write(slot / "emulator/bb-probe.exe", "bad");
        const auto transaction = f.install / "runtime/.repair-0.1.0-1";
        fs::create_directories(transaction / "new");
        fs::copy(f.bundle / "runtime", transaction / "new/runtime", fs::copy_options::recursive);
        fs::copy(f.bundle / "manifests", transaction / "new/manifests", fs::copy_options::recursive);
        fs::create_directories(transaction / "old/runtime");
        fs::create_directories(transaction / "old/manifests");
        if (interruption >= 1) fs::rename(slot, transaction / "old/runtime/0.1.0");
        if (interruption >= 2) fs::rename(manifests, transaction / "old/manifests/0.1.0");
        if (interruption >= 3) fs::rename(transaction / "new/manifests/0.1.0", manifests);
        CHECK(!parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
        CHECK(fs::exists(slot) == (interruption == 0));
        CHECK(fs::exists(manifests) == (interruption != 2));
        CHECK(parts::inspect_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server).repairable);
        if (interruption == 2)
        {
            // A later in-place Repair may have been interrupted while restoring individual manifests.
            fs::create_directories(manifests);
            fs::copy_file(f.bundle / "manifests/0.1.0/emulator.json", manifests / "emulator.json");
        }
        CHECK(parts::repair_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server).empty());
        CHECK(parts::inspect_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server).ready);
        const auto original = transaction / "old/runtime/0.1.0/emulator/bb-probe.exe";
        CHECK(fs::exists(original) == (interruption >= 1));
        if (interruption >= 1) CHECK(read(original) == "bad");
    }
}

TEST(bundled_runtime_leases_allow_shared_play_and_exclude_repair)
{
    fixture f;
    const auto manifests = f.install / "manifests";
    CHECK(!parts::runtime_in_use(f.install));
    CHECK(!fs::exists(manifests));
    CHECK(parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
    const auto exe = f.install / "runtime/0.1.0/emulator/bb-probe.exe";
    write(exe, "bad");
    {
        const parts::runtime_lease play(f.install, false);
        const parts::runtime_lease manual(f.install, false);
        CHECK(play && manual);
        CHECK(parts::runtime_in_use(f.install));
        CHECK(parts::repair_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server) == "in-use");
        CHECK(read(exe) == "bad");
    }
    CHECK(!parts::runtime_in_use(f.install));
    {
        const parts::runtime_lease repair(f.install, true);
        CHECK(static_cast<bool>(repair));
        const parts::runtime_lease play(f.install, false);
        CHECK(!play);
    }
    CHECK(parts::repair_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server).empty());
}

TEST(bundled_runtime_excludes_unleased_images_from_new_and_interrupted_repair)
{
    const fixture next("0.1.1");
    std::wstring test_image(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, test_image.data(), static_cast<DWORD>(test_image.size()));
    CHECK(length && length < test_image.size());
    if (!length || length >= test_image.size()) return;
    test_image.resize(length);

    for (const bool pending : {false, true})
    {
        fixture f;
        CHECK(parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
        const auto slot = f.install / "runtime/0.1.0";
        const auto damaged = slot / "emulator/bb-probe.exe";
        const auto image = slot / "emulator/fixture-child.exe";
        const auto transaction = f.install / "runtime/.repair-0.1.0-1";
        const auto backup = transaction / "old/runtime/0.1.0";
        fs::copy_file(test_image, image);
        write(damaged, "bad");

        if (pending)
        {
            fs::create_directories(transaction / "new");
            fs::copy(f.bundle / "runtime", transaction / "new/runtime", fs::copy_options::recursive);
            fs::copy(f.bundle / "manifests", transaction / "new/manifests", fs::copy_options::recursive);
            fs::create_directories(transaction / "old/runtime");
            fs::create_directories(transaction / "old/manifests");
        }

        {
            auto command = L"\"" + image.native() + L"\" --fake-child";
            STARTUPINFOW startup{};
            startup.cb = sizeof(startup);
            PROCESS_INFORMATION child{};
            const auto started = CreateProcessW(image.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                nullptr, f.root.c_str(), &startup, &child);
            CHECK(started);
            if (!started) continue;
            CloseHandle(child.hThread);
            const auto cleanup = utils::finally([&]
            {
                TerminateProcess(child.hProcess, 0);
                CHECK(WaitForSingleObject(child.hProcess, 10000) == WAIT_OBJECT_0);
                CloseHandle(child.hProcess);
            });
            CHECK(WaitForSingleObject(child.hProcess, 0) == WAIT_TIMEOUT);
            {
                const parts::runtime_lease exclusive(f.install, true);
                CHECK(exclusive);
            }
            CHECK(parts::inspect_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server).repairable);
            CHECK(parts::runtime_in_use(f.install));
            CHECK(parts::change_runtime(next.bundle, f.install, next.version, show23_server, parts::runtime_change::update) == "in-use");
            CHECK(parts::repair_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server) == "in-use");
            CHECK(fs::exists(damaged) && read(damaged) == "bad");
            CHECK(fs::exists(transaction) == pending);
            CHECK(!fs::exists(backup));
            CHECK(WaitForSingleObject(child.hProcess, 0) == WAIT_TIMEOUT);
        }
        CHECK(!parts::runtime_in_use(f.install));
        const show23::input_paths::handle directory(CreateFileW(slot.c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
        CHECK(directory);
        CHECK(parts::repair_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server).empty());
        CHECK(parts::inspect_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server).ready);
        CHECK(!fs::exists(backup));
        CHECK(fs::exists(image));
    }
}

TEST(bundled_runtime_requires_the_card_importer_in_the_manifest)
{
    fixture f;
    f.part("server", "server", {"python/python.exe", "olserver.py", "roster_decode.py", "manual_mode.py",
        "tables/ol-messages.csv", "replies/fixture.xml"});
    CHECK(!parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
    CHECK(!fs::exists(f.install / "manifests/runtime.txt"));
}

namespace
{
    // A Show 24 server part: its per-build table and content, no manual commands or Show 23 table.
    void show24_server(fixture& f, std::initializer_list<const char*> drop = {})
    {
        fs::remove_all(f.bundle / "runtime" / f.version / "server");
        std::vector<const char*> files;
        for (const auto* file : {"python/python.exe", "olserver.py", "roster_decode.py", "showdown_covers.py",
                                 "card_import.py", "tables/ol-messages-CUSA43942-0100.csv",
                                 "tables/ol-messages-CUSA43942-0121.csv", "replies/policy.view.xml",
                                 "content/CUSA43942/r21/manifest.json", "content/CUSA43942/r19/manifest.json",
                                 "content/CUSA43942/r7/manifest.json", "LICENSE.txt"})
            if (std::ranges::find_if(drop, [&](const char* name) { return std::string_view(name) == file; }) == drop.end())
                files.push_back(file);
        f.part("server", "server", files);
    }
}

TEST(game_descriptors_name_the_server_files_their_servers_read)
{
    const auto names = [](parts::server_files required)
    {
        return std::vector<std::string>(required.files.begin(), required.files.end());
    };
    CHECK(names(games::show23.server_files) == std::vector<std::string>({"roster_decode.py", "manual_mode.py",
        "card_import.py", "tables/ol-messages.csv", "replies/"}));
#ifdef LAUNCHER_UPDATE_FIXTURE
    // The fixture game follows Show 23's layout.
    CHECK(names(games::fixture.server_files) == names(games::show23.server_files));
#endif
    const auto show24 = names(games::show24.server_files);
    CHECK(show24 == std::vector<std::string>({"roster_decode.py", "showdown_covers.py", "card_import.py",
        "tables/ol-messages-CUSA43942-0100.csv", "replies/", "content/CUSA43942/r21/", "content/CUSA43942/r19/",
        "content/CUSA43942/r7/"}));
    CHECK(std::ranges::find(show24, "manual_mode.py") == show24.end());
    CHECK(std::ranges::find(show24, "tables/ol-messages.csv") == show24.end());
}

TEST(show24_cards_require_the_installed_server_part_version)
{
    const auto required = games::show24.server_files;
    fixture f("0.1.1");
    show24_server(f);
    CHECK(!parts::card_server_supported({}, required));
    const auto runtime = parts::read_runtime(f.bundle);
    CHECK(parts::card_server_supported(runtime, required));
    std::string message;
    CHECK(parts::verify_card_import_runtime(runtime, "1.2.1", message, games::show24));
    // The old set already included card_import.py.
    fixture old;
    show24_server(old);
    const auto older = parts::read_runtime(old.bundle);
    CHECK(parts::lists_server_files(older, required));
    CHECK(!parts::card_server_supported(older, required));
    CHECK(!parts::verify_card_import_runtime(older, "1.2.1", message, games::show24));
    auto incomplete = runtime;
    incomplete.manifests[parts::index(parts::id::server)].reset();
    CHECK(!parts::card_server_supported(incomplete, required));
}

TEST(show20_cards_require_server_011_and_a_listed_importer_file)
{
    const auto& game = games::show20;
    CHECK(game.card_import);
    CHECK(!game.unlock_all_cards && !game.mods && !game.versus);
    const auto stage = [&](fixture& f, bool list_importer)
    {
        auto root = f.bundle / "runtime" / f.version / "server";
        std::vector<const char*> files{game.server_python, game.server_script};
        for (const auto* file : game.server_files.files)
        {
            if (std::string_view(file) == "card_import.py") continue;
            files.push_back(std::string_view(file) == "vendor/Crypto/" ? "vendor/Crypto/__init__.py" : file);
        }
        if (list_importer) files.push_back("card_import.py");
        else write(root / "card_import.py", "abc");
        f.part("server", "server", files);
        return parts::read_runtime(f.bundle);
    };
    fixture old, unlisted("0.1.1"), current("0.1.1");
    CHECK(!parts::card_server_supported(stage(old, true), game.server_files));
    CHECK(!parts::card_server_supported(stage(unlisted, false), game.server_files));
    const auto runtime = stage(current, true);
    CHECK(parts::card_server_supported(runtime, game.server_files));
    std::string message;
    CHECK(parts::verify_card_import_runtime(runtime, "1.5.0", message, game));
    CHECK(fs::remove(runtime.root / "server/card_import.py"));
    CHECK(!parts::card_server_supported(runtime, game.server_files));
}

static void cards_need_the_server_with_diamond_dynasty(const games::game_descriptor& game)
{
    // An empty minimum would offer cards without looking at the installed server.
    CHECK(game.card_import && !game.server_files.minimum_card_server.empty());
    CHECK(!show23::cards_available({}, game));

    // 0.1.2 plays offline. Its server part lists card_import.py, which must not bring the cards up.
    fixture offline("0.1.2");
    fs::remove_all(offline.bundle / "runtime" / offline.version / "server");
    offline.part("server", "server", {"python/python.exe", "server.py", "card_import.py"});
    auto old = parts::read_runtime(offline.bundle);
    auto& old_server = old.manifests[parts::index(parts::id::server)];
    CHECK(old_server);
    if (!old_server) return;
    old_server->offline_only = true;
    CHECK(parts::card_server_supported(old, game.server_files));
    CHECK(!show23::cards_available(old, game));

    fixture beta("0.2.0-beta.1");
    fs::remove_all(beta.bundle / "runtime" / beta.version / "server");
    beta.part("server", "server", {"python/python.exe", "olserver.py", "card_import.py", "card_link.py"});
    auto current = parts::read_runtime(beta.bundle);
    CHECK(current.error.empty());
    auto& new_server = current.manifests[parts::index(parts::id::server)];
    CHECK(new_server);
    if (!new_server) return;
    CHECK(!show23::cards_available(current, game)); // it doesn't say which of the two servers it is
    new_server->card_import = true;
    CHECK(show23::cards_available(current, game));
    // A listed importer that is gone from the disk is not offered.
    CHECK(fs::remove(current.root / "server/card_import.py"));
    CHECK(!show23::cards_available(current, game));
}

TEST(show21_cards_need_the_server_with_diamond_dynasty) { cards_need_the_server_with_diamond_dynasty(games::show21); }
TEST(show22_cards_need_the_server_with_diamond_dynasty) { cards_need_the_server_with_diamond_dynasty(games::show22); }

TEST(server_file_check_matches_paths_and_folders)
{
    fixture f;
    const auto runtime = parts::read_runtime(f.bundle);
    constexpr std::array none = std::array<const char*, 0>{};
    CHECK(parts::lists_server_files(runtime, {none}));
    CHECK(parts::lists_server_files(runtime, show23_server));
    constexpr std::array folder{"replies/"};
    CHECK(parts::lists_server_files(runtime, {folder}));
    // A folder needs a file inside it; a file name is matched whole, not as a prefix.
    constexpr std::array other_folder{"content/"};
    CHECK(!parts::lists_server_files(runtime, {other_folder}));
    constexpr std::array partial{"tables/ol-messages"};
    CHECK(!parts::lists_server_files(runtime, {partial}));
    constexpr std::array folder_without_slash{"replies"};
    CHECK(!parts::lists_server_files(runtime, {folder_without_slash}));
    // Without a server manifest nothing is listed.
    CHECK(!parts::lists_server_files(parts::installed_runtime{}, {none}));
}

TEST(show24_runtime_installs_without_show23_server_files)
{
    const parts::server_files show24 = games::show24.server_files;
    fixture f;
    show24_server(f);
    // Show 23's list refuses it (the earlier launcher behaviour); Show 24's own list installs it.
    CHECK(!parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show23_server));
    CHECK(!fs::exists(f.install / "manifests/runtime.txt"));
    CHECK(parts::inspect_bundled_runtime(f.bundle, f.install, "0.1.0", show24).fresh);
    CHECK(parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show24));
    CHECK(read(f.install / "manifests/runtime.txt") == "0.1.0\n");
    CHECK(parts::inspect_bundled_runtime(f.bundle, f.install, "0.1.0", show24).ready);
    CHECK(!fs::exists(f.install / "runtime/0.1.0/server/manual_mode.py"));
    CHECK(fs::exists(f.install / "runtime/0.1.0/server/tables/ol-messages-CUSA43942-0100.csv"));

    // A newer Show 24 set activates and restores under its own list.
    fixture next("0.1.1");
    show24_server(next);
    const auto update = parts::inspect_bundled_runtime(next.bundle, f.install, "0.1.1", show24);
    CHECK(update.update_version == "0.1.1");
    CHECK(!parts::change_runtime(next.bundle, f.install, "0.1.1", show23_server, parts::runtime_change::update).empty());
    CHECK(parts::change_runtime(next.bundle, f.install, "0.1.1", show24, parts::runtime_change::update).empty());
    CHECK(read(f.install / "manifests/runtime.txt") == "0.1.1\n");
    CHECK(parts::change_runtime(next.bundle, f.install, "0.1.1", show24, parts::runtime_change::rollback).empty());
    CHECK(read(f.install / "manifests/runtime.txt") == "0.1.0\n");

    // Repair restores a damaged Show 24 file under the same list.
    write(f.install / "runtime/0.1.0/server/roster_decode.py", "bad");
    CHECK(parts::inspect_bundled_runtime(f.bundle, f.install, "0.1.0", show24).repairable);
    CHECK(parts::repair_bundled_runtime(f.bundle, f.install, "0.1.0", show24).empty());
    CHECK(parts::inspect_bundled_runtime(f.bundle, f.install, "0.1.0", show24).ready);
}

TEST(show24_runtime_needs_each_file_its_server_reads)
{
    const parts::server_files show24 = games::show24.server_files;
    for (const auto* missing : {"roster_decode.py", "showdown_covers.py", "tables/ol-messages-CUSA43942-0100.csv",
                                "replies/policy.view.xml", "content/CUSA43942/r21/manifest.json",
                                "content/CUSA43942/r19/manifest.json", "content/CUSA43942/r7/manifest.json"})
    {
        fixture f;
        show24_server(f, {missing});
        CHECK(!parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show24));
        CHECK(!parts::inspect_bundled_runtime(f.bundle, f.install, "0.1.0", show24).fresh);
        CHECK(!fs::exists(f.install / "manifests/runtime.txt"));
    }
    // The 01.21 table and the card importer are optional for the 01.00 Play.
    fixture f;
    show24_server(f, {"tables/ol-messages-CUSA43942-0121.csv", "card_import.py"});
    CHECK(parts::stage_bundled_runtime(f.bundle, f.install, "0.1.0", show24));

    fixture current("0.1.1");
    show24_server(current, {"card_import.py"});
    CHECK(!parts::stage_bundled_runtime(current.bundle, current.install, "0.1.1", show24));
}

namespace
{
    constexpr auto offline_flag = R"("offline_only_v1":true,)";
    constexpr auto cards_flag = R"("card_import_v1":true,)";
    // Newer than every made-up set here.
    constexpr auto two_shape_launcher = "1.9.17-beta.1";

    const char* service_content(const games::game_descriptor& game)
    {
        return &game == &games::show21 ? "content/CUSA25016/r1/manifest.json" : "content/CUSA29733/r1/manifest.json";
    }

    // A server part of Show 21 or 22: the offline one (Show 20's server, never started) or the one that runs beside
    // the game, with the manifest flags its set declares.
    void two_shape_server(const games::game_descriptor& game, fixture& f, bool service, std::string_view flags,
                          std::string_view drop = {})
    {
        fs::remove_all(f.bundle / "runtime" / f.version / "server");
        std::vector<const char*> files{"python/python.exe"};
        if (service)
            for (const auto* file : {"olserver.py", "card_import.py", "card_link.py", "manual_mode.py", "progress_file.py",
                                     "pvp_match.py", "roster_decode.py", service_content(game),
                                     "replies/policy.view.xml", "tables/ol-messages.csv", "README.md", "LICENSE.txt"})
                files.push_back(file);
        else
        {
            files.push_back("server.py");
            for (const auto* file : game.server_files.files)
                files.push_back(std::string_view(file) == "vendor/Crypto/" ? "vendor/Crypto/__init__.py" : file);
        }
        std::erase_if(files, [&](const char* file) { return file == drop; });
        f.part("server", "server", files);
        const auto manifest = f.bundle / "manifests" / f.version / "server.json";
        write(manifest, read(manifest).insert(1, flags));
    }

    // The set as a download leaves it in the package cache.
    fs::path cache_set(const games::game_descriptor& game, const fs::path& packages, const fixture& source, std::string_view capability)
    {
        const auto path = packages / (std::string(game.key) + "-" + source.version);
        fs::create_directories(packages);
        fs::copy(source.bundle, path, fs::copy_options::recursive);
        std::string listed;
        for (const auto* name : {"emulator", "server", "profile"})
        {
            if (!listed.empty()) listed += ',';
            listed += std::format(R"({{"part":"{}","version":"{}","name":"{}.zip","size":1,"sha256":"{}"}})",
                name, source.version, name, digest);
        }
        write(path / "set.json", std::format(R"({{"schema":1,"game":"{}","version":"{}","channel":"{}","min_launcher":"1.9.13","parts":[{}],"capabilities":["{}"]}})",
            game.key, source.version, release_channel::is_prerelease(source.version) ? "beta" : "stable", listed, capability));
        return path;
    }
}

static void moves_between_its_offline_and_card_import_server_parts(const games::game_descriptor& game)
{
    fixture old("0.1.2"), next("0.2.0-beta.1");
    two_shape_server(game, old, false, offline_flag);
    two_shape_server(game, next, true, cards_flag);
    const auto& install = old.install;
    const auto shape = [&] { return parts::server_shape(parts::read_runtime(install), game); };
    const auto inspect = [&](const fixture& f) { return parts::inspect_bundled_runtime(f.bundle, install, two_shape_launcher, game); };
    const auto change = [&](parts::runtime_change action)
    {
        return parts::change_runtime(next.bundle, install, two_shape_launcher, game, action);
    };
    const auto verified = [&]
    {
        std::string details;
        return parts::verify_play_runtime(parts::read_runtime(install), two_shape_launcher, details, game);
    };
    const auto repairs = [&](const fixture& f, const char* file)
    {
        write(install / "runtime" / f.version / "server" / file, "bad");
        CHECK(!verified() && inspect(f).repairable);
        CHECK(parts::repair_bundled_runtime(f.bundle, install, two_shape_launcher, game).empty());
        CHECK(verified() && inspect(f).ready);
    };

    // What the running server and its importer keep: team, cards, packs, Stubs, certificate, card list. No change
    // of version may touch a byte of it.
    const std::array<std::pair<const char*, const char*>, 4> progress{{
        {"data/profiles/default/server/state.json", "team, cards, packs and Stubs"},
        {"data/profiles/default/server/state.backup.json", "the last good save"},
        {"data/profiles/default/server/ca.pem", "certificate"},
        {"data/import-cache/2026-12-27/manifest.json", "card list"}}};
    const auto kept = [&]
    {
        return std::ranges::all_of(progress, [&](const auto& file) { return read(install / file.first) == file.second; });
    };

    // Set up with either one.
    CHECK(parts::inspect_bundled_runtime(next.bundle, next.install, two_shape_launcher, game).fresh);
    CHECK(parts::stage_bundled_runtime(next.bundle, next.install, two_shape_launcher, game));
    CHECK(parts::server_shape(parts::read_runtime(next.install), game) == game.service_shape);
    CHECK(inspect(old).fresh);
    CHECK(parts::stage_bundled_runtime(old.bundle, install, two_shape_launcher, game));
    CHECK(shape() == &game && verified());
    repairs(old, "server.py");

    // Update, and back before the new server has run.
    CHECK(inspect(next).ready && inspect(next).update_version == next.version);
    CHECK(change(parts::runtime_change::update).empty());
    CHECK(shape() == game.service_shape && verified());
    CHECK(read(install / "manifests/server-state-version.txt") == "0.1.2\n");
    for (const auto& [file, contents] : progress) write(install / file, contents);
    repairs(next, "card_link.py");
    CHECK(kept());
    CHECK(inspect(next).rollback_version == old.version && !inspect(next).rollback_blocked);
    CHECK(change(parts::runtime_change::rollback).empty());
    CHECK(read(install / "manifests/runtime.txt") == "0.1.2\n");
    CHECK(shape() == &game && verified() && kept());

    // Forward again; once Play has recorded the running server, the way back is closed.
    CHECK(change(parts::runtime_change::update).empty() && kept());
    CHECK(parts::remember_server_state_version(install, next.version));
    CHECK(inspect(next).ready && inspect(next).rollback_version.empty() && inspect(next).rollback_blocked);
    CHECK(!change(parts::runtime_change::rollback).empty());
    CHECK(read(install / "manifests/runtime.txt") == "0.2.0-beta.1\n" && verified() && kept());

    // A server part with the other game's content is not this game's.
    fixture other("0.2.0-beta.1");
    two_shape_server(&game == &games::show21 ? games::show22 : games::show21, other, true, cards_flag);
    CHECK(!parts::inspect_bundled_runtime(other.bundle, other.install, two_shape_launcher, game).fresh);
    CHECK(!parts::stage_bundled_runtime(other.bundle, other.install, two_shape_launcher, game));
}

TEST(show21_moves_between_its_offline_and_card_import_server_parts) { moves_between_its_offline_and_card_import_server_parts(games::show21); }
TEST(show22_moves_between_its_offline_and_card_import_server_parts) { moves_between_its_offline_and_card_import_server_parts(games::show22); }

static void beta_keeps_working_on_stable_and_stays_away_after_restore(const games::game_descriptor& game)
{
    using release_channel::channel;
    using parts::runtime_change;
    fixture stable("0.1.2"), beta("0.2.0-beta.1");
    two_shape_server(game, stable, false, offline_flag);
    two_shape_server(game, beta, true, cards_flag);
    const auto packages = stable.root / "packages";
    const auto& install = stable.install;
    const auto cached_stable = cache_set(game, packages, stable, "offline-only-v1");
    const auto cached_beta = cache_set(game, packages, beta, "card-import-v1");
    // The launcher carries no set of its own for these games.
    const auto choose = [&](const channel selected, const std::string& release = {})
    {
        return game_channel::select_bundle(packages, game.key, stable.root / "no bundle", release, selected);
    };
    // As game_channel::inspect: the channel's newest set, else the one of the active release.
    const auto inspect = [&](const channel selected)
    {
        auto status = parts::inspect_bundled_runtime(choose(selected), install, two_shape_launcher, game);
        if (status.ready || status.fresh || status.repairable) return status;
        return parts::inspect_bundled_runtime(choose(selected, game_channel::release_of(install)), install, two_shape_launcher, game);
    };
    const auto change = [&](const channel selected, const runtime_change action, const std::string& target)
    {
        return parts::change_runtime(choose(selected), install, two_shape_launcher, game, action, target);
    };
    const auto shape = [&] { return parts::server_shape(parts::read_runtime(install), game); };
    // What Play and Verify Files ask.
    const auto verified = [&]
    {
        std::string details;
        return parts::verify_play_runtime(parts::read_runtime(install), two_shape_launcher, details, game) &&
            details.starts_with("Verified ");
    };
    const auto notice = [&](const channel selected, const std::string& offered, const std::string& declined)
    {
        const update_notice::entry feed{selected, offered, "", 0, 1};
        const auto active = game_channel::release_of(install);
        const auto newest = game_channel::release_of(choose(selected));
        return update_notice::classify(feed, {active, newest, two_shape_launcher, declined}).version;
    };
    const auto repairs = [&](const char* file)
    {
        const auto server = install / "runtime" / beta.version / "server";
        write(server / file, "bad");
        CHECK(!verified());
        // Stable's newest set is the other server part: it can't repair the beta and leaves it alone.
        CHECK(!parts::inspect_bundled_runtime(cached_stable, install, two_shape_launcher, game).repairable);
        CHECK(!parts::repair_bundled_runtime(cached_stable, install, two_shape_launcher, game).empty());
        CHECK(read(server / file) == "bad" && !fs::exists(server / "server.py"));
        CHECK(inspect(channel::stable).repairable);
        const auto source = choose(channel::stable, game_channel::release_of(install));
        CHECK(source == cached_beta);
        CHECK(parts::repair_bundled_runtime(source, install, two_shape_launcher, game).empty());
        CHECK(read(server / file) == "abc" && !fs::exists(server / "server.py"));
        CHECK(shape() == game.service_shape && verified());
    };

    CHECK(choose(channel::stable) == cached_stable && choose(channel::beta) == cached_beta);
    CHECK(parts::stage_bundled_runtime(choose(channel::stable), install, two_shape_launcher, game));
    CHECK(inspect(channel::stable).ready && inspect(channel::stable).update_version.empty());
    CHECK(inspect(channel::beta).update_version == beta.version);
    CHECK(change(channel::beta, runtime_change::update, beta.version).empty());

    // Back on Stable with the beta active: it plays, and 0.1.2 is there to restore but never as an update.
    CHECK(shape() == game.service_shape && verified());
    const auto status = inspect(channel::stable);
    CHECK(status.ready && status.update_version.empty());
    CHECK(status.rollback_version == stable.version && !status.rollback_blocked);
    CHECK(update_notice::channel_phase(stable.version, stable.version, beta.version) == "up-to-date");
    CHECK(notice(channel::stable, stable.version, "").empty());
    CHECK(!change(channel::stable, runtime_change::update, {}).empty());
    CHECK(read(install / "manifests/runtime.txt") == "0.2.0-beta.1\n");
    repairs("olserver.py");

    // Restore before the first Play. Stable has no beta; Beta leaves the one the player went back from alone.
    CHECK(change(channel::stable, runtime_change::rollback, stable.version).empty());
    CHECK(read(install / "manifests/runtime.txt") == "0.1.2\n");
    CHECK(shape() == &game && verified());
    CHECK(inspect(channel::stable).ready && inspect(channel::stable).update_version.empty());
    CHECK(notice(channel::stable, stable.version, "").empty());
    CHECK(notice(channel::stable, stable.version, beta.version).empty());
    CHECK(notice(channel::beta, beta.version, "") == beta.version);
    CHECK(notice(channel::beta, beta.version, beta.version).empty());
    CHECK(notice(channel::beta, "0.2.0-beta.2", beta.version) == "0.2.0-beta.2");

    // Forward by choice, and played: the way back is closed, Stable still checks and repairs the beta.
    CHECK(change(channel::beta, runtime_change::update, beta.version).empty());
    CHECK(parts::remember_server_state_version(install, beta.version));
    const auto played = inspect(channel::stable);
    CHECK(played.ready && played.update_version.empty() && played.rollback_version.empty() && played.rollback_blocked);
    repairs("card_link.py");
}

TEST(show21_beta_keeps_working_on_stable_and_stays_away_after_restore) { beta_keeps_working_on_stable_and_stays_away_after_restore(games::show21); }
TEST(show22_beta_keeps_working_on_stable_and_stays_away_after_restore) { beta_keeps_working_on_stable_and_stays_away_after_restore(games::show22); }

static void update_cut_off_at_any_stage_never_mixes_its_server_parts(const games::game_descriptor& game)
{
    // How far the update came: 0 nothing, 1 half a copy, 2 the whole copy, 3 its manifests in place,
    // 4 its files in place, 5 the way back recorded, 6 selected.
    for (const unsigned reached : {0u, 1u, 2u, 3u, 4u, 5u, 6u})
    {
        fixture old("0.1.2"), next("0.2.0-beta.1");
        two_shape_server(game, old, false, offline_flag);
        two_shape_server(game, next, true, cards_flag);
        const auto& install = old.install;
        CHECK(parts::stage_bundled_runtime(old.bundle, install, two_shape_launcher, game));
        const auto marker = install / "manifests/runtime.txt";
        const auto manifests = install / "manifests" / next.version;
        const auto files = install / "runtime" / next.version;
        const auto staging = install / "runtime/.bundled-123-456-7";
        const auto new_manifests = next.bundle / "manifests" / next.version;
        const auto new_files = next.bundle / "runtime" / next.version;
        const auto recursive = fs::copy_options::recursive;
        if (reached >= 1 && reached <= 4)
        {
            write(staging / ".fresh-stage", "show23-fresh-runtime-v1\n0.2.0-beta.1\n");
            fs::create_directories(staging / "manifests");
            fs::create_directories(staging / "runtime");
        }
        if (reached == 1) write(staging / "runtime" / next.version / "server/olserver.py", "partial copy");
        if (reached == 2) fs::copy(new_manifests, staging / "manifests" / next.version, recursive);
        if (reached == 2 || reached == 3) fs::copy(new_files, staging / "runtime" / next.version, recursive);
        if (reached >= 3) fs::copy(new_manifests, manifests, recursive);
        if (reached >= 4) fs::copy(new_files, files, recursive);
        if (reached >= 5) write(install / "manifests/runtime-history/0.2.0-beta.1.txt", "0.1.2\n");
        if (reached >= 6) write(marker, "0.2.0-beta.1\n");

        const auto update = [&]
        {
            return parts::change_runtime(next.bundle, install, two_shape_launcher, game, parts::runtime_change::update);
        };
        // One whole version is active: its own server, the matching shape, and nothing of the other.
        const auto plays = [&](const bool service)
        {
            const auto active = parts::read_runtime(install);
            const auto server = parts::component_folder(active, parts::id::server);
            std::string details;
            CHECK(active.root.filename() == (service ? next.version : old.version));
            CHECK(parts::server_shape(active, game) == (service ? game.service_shape : &game));
            CHECK(parts::verify_play_runtime(active, two_shape_launcher, details, game));
            CHECK(fs::exists(server / "olserver.py") == service && fs::exists(server / "server.py") != service);
            CHECK(show23::cards_available(active, game) == service);
        };

        const bool finished = reached == 6;
        plays(finished);
        const auto status = parts::inspect_bundled_runtime(next.bundle, install, two_shape_launcher, game);
        CHECK(status.ready && status.update_version == (finished ? std::string{} : next.version));
        CHECK(status.rollback_version == (finished ? old.version : std::string{}));
        if (!finished)
        {
            if (reached >= 3)
            {
                // Manifests of the new files with the offline flag are not taken over.
                const auto manifest = manifests / "server.json";
                const auto original = read(manifest);
                auto mixed = original;
                const auto flag = mixed.find(cards_flag);
                CHECK(flag != std::string::npos);
                if (flag == std::string::npos) return;
                mixed.replace(flag, std::string_view(cards_flag).size(), offline_flag);
                write(manifest, mixed);
                CHECK(!update().empty());
                CHECK(read(marker) == "0.1.2\n");
                plays(false);
                write(manifest, original);
            }
            if (reached >= 4)
            {
                // Neither is a server folder that holds both servers.
                write(files / "server/server.py", "abc");
                CHECK(!update().empty());
                CHECK(read(marker) == "0.1.2\n");
                plays(false);
                CHECK(fs::remove(files / "server/server.py"));
            }
            CHECK(update().empty());
            CHECK(!fs::exists(staging));
            plays(true);
        }
        // The way back is complete whichever stage it was cut at.
        CHECK(parts::change_runtime({}, install, two_shape_launcher, game, parts::runtime_change::rollback, old.version).empty());
        plays(false);
    }
}

TEST(show21_update_cut_off_at_any_stage_never_mixes_its_server_parts) { update_cut_off_at_any_stage_never_mixes_its_server_parts(games::show21); }
TEST(show22_update_cut_off_at_any_stage_never_mixes_its_server_parts) { update_cut_off_at_any_stage_never_mixes_its_server_parts(games::show22); }

static void update_that_cannot_be_selected_leaves_the_offline_server_part(const games::game_descriptor& game)
{
    fixture old("0.1.2"), next("0.2.0-beta.1");
    two_shape_server(game, old, false, offline_flag);
    two_shape_server(game, next, true, cards_flag);
    const auto& install = old.install;
    const auto marker = install / "manifests/runtime.txt";
    CHECK(parts::stage_bundled_runtime(old.bundle, install, two_shape_launcher, game));
    const auto update = [&]
    {
        return parts::change_runtime(next.bundle, install, two_shape_launcher, game, parts::runtime_change::update);
    };
    const auto shape = [&]
    {
        std::string details;
        const auto active = parts::read_runtime(install);
        return parts::verify_play_runtime(active, two_shape_launcher, details, game) ? parts::server_shape(active, game) : nullptr;
    };
    {
        const show23::input_paths::handle lock(CreateFileW(marker.c_str(), GENERIC_READ, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        CHECK(lock);
        if (!lock) return;
        // Every new file is in place; only the switch itself fails.
        CHECK(!update().empty());
        CHECK(fs::exists(install / "runtime/0.2.0-beta.1/server/olserver.py"));
        CHECK(read(marker) == "0.1.2\n" && shape() == &game);
    }
    CHECK(update().empty());
    CHECK(read(marker) == "0.2.0-beta.1\n" && shape() == game.service_shape);
}

TEST(show21_update_that_cannot_be_selected_leaves_the_offline_server_part) { update_that_cannot_be_selected_leaves_the_offline_server_part(games::show21); }
TEST(show22_update_that_cannot_be_selected_leaves_the_offline_server_part) { update_that_cannot_be_selected_leaves_the_offline_server_part(games::show22); }

static void installed_server_part_decides_script_ports_and_engine_plan(const games::game_descriptor& game)
{
    fixture old("0.1.2"), next("0.2.0-beta.1");
    two_shape_server(game, old, false, offline_flag);
    two_shape_server(game, next, true, cards_flag);
    const auto& install = old.install;
    const auto starts = [&](const bool service, const std::array<std::uint16_t, 2>& ports)
    {
        const auto runtime = parts::read_runtime(install);
        const auto* shape = parts::server_shape(runtime, game);
        CHECK(shape == (service ? game.service_shape : &game));
        if (!shape) return;
        const auto server = show23::server_paths(parts::component_folder(runtime, parts::id::server), *shape);
        CHECK(server.script.filename() == (service ? "olserver.py" : "server.py"));
        CHECK(fs::is_regular_file(server.script) && fs::is_regular_file(server.python));
        CHECK(shape->ports == ports);
        // The plan is asked for the game itself; the installed set alone adds the server's certificate.
        const auto plan = games::dry_run_plan(game, install, "9.9.9");
        CHECK(plan.find("\\\\" + (service ? next.version : old.version) + "\\\\emulator\\\\bb-probe.exe") != std::string::npos);
        CHECK((plan.find(std::format("\"--{}-local-ca\"", game.key)) != std::string::npos) == service);
    };
    CHECK(parts::stage_bundled_runtime(old.bundle, install, two_shape_launcher, game));
    starts(false, {});
    CHECK(parts::change_runtime(next.bundle, install, two_shape_launcher, game, parts::runtime_change::update).empty());
    starts(true, {10000, 10080});
    CHECK(parts::change_runtime({}, install, two_shape_launcher, game, parts::runtime_change::rollback).empty());
    starts(false, {});
}

TEST(show21_installed_server_part_decides_script_ports_and_engine_plan) { installed_server_part_decides_script_ports_and_engine_plan(games::show21); }
TEST(show22_installed_server_part_decides_script_ports_and_engine_plan) { installed_server_part_decides_script_ports_and_engine_plan(games::show22); }

static void refuses_a_server_part_of_neither_or_both_shapes(const games::game_descriptor& game)
{
    const auto both = std::string(offline_flag) + cards_flag;
    for (const bool service : {false, true})
        for (const auto& flags : {std::string{}, both, std::string(service ? offline_flag : cards_flag)})
        {
            fixture old("0.1.2"), next("0.2.0-beta.1");
            two_shape_server(game, next, service, flags);
            CHECK(!parts::inspect_bundled_runtime(next.bundle, next.install, two_shape_launcher, game).fresh);
            CHECK(!parts::stage_bundled_runtime(next.bundle, next.install, two_shape_launcher, game));
            CHECK(!fs::exists(next.install / "manifests/runtime.txt"));
            // As an update it is neither offered nor taken, and the installed runtime stays.
            two_shape_server(game, old, false, offline_flag);
            CHECK(parts::stage_bundled_runtime(old.bundle, old.install, two_shape_launcher, game));
            const auto status = parts::inspect_bundled_runtime(next.bundle, old.install, two_shape_launcher, game);
            CHECK(status.ready && status.update_version.empty());
            CHECK(!parts::change_runtime(next.bundle, old.install, two_shape_launcher, game, parts::runtime_change::update).empty());
            CHECK(read(old.install / "manifests/runtime.txt") == "0.1.2\n");
        }

    // An installed server manifest that lost its flag does not play, says why, and can be repaired.
    fixture f("0.1.2");
    two_shape_server(game, f, false, offline_flag);
    CHECK(parts::stage_bundled_runtime(f.bundle, f.install, two_shape_launcher, game));
    const auto manifest = f.install / "manifests/0.1.2/server.json";
    auto text = read(manifest);
    text.erase(text.find(offline_flag), std::string_view(offline_flag).size());
    write(manifest, text);
    CHECK(!parts::server_shape(parts::read_runtime(f.install), game));
    const auto damaged = parts::inspect_bundled_runtime(f.bundle, f.install, two_shape_launcher, game);
    CHECK(!damaged.ready && damaged.repairable);
    CHECK(damaged.message == "The server manifest must declare either offline-only play or card import.");
    CHECK(parts::repair_bundled_runtime(f.bundle, f.install, two_shape_launcher, game).empty());
    CHECK(parts::server_shape(parts::read_runtime(f.install), game) == &game);
    // Without any runtime the message is the usual one.
    std::string details;
    CHECK(!parts::verify_play_runtime({}, two_shape_launcher, details, game) && details == "No active runtime to verify.");
}

TEST(show21_refuses_a_server_part_of_neither_or_both_shapes) { refuses_a_server_part_of_neither_or_both_shapes(games::show21); }
TEST(show22_refuses_a_server_part_of_neither_or_both_shapes) { refuses_a_server_part_of_neither_or_both_shapes(games::show22); }

static void card_import_server_needs_each_file_it_reads(const games::game_descriptor& game)
{
    for (const auto* missing : {"olserver.py", "card_import.py", "card_link.py", "manual_mode.py", "progress_file.py",
                                "pvp_match.py", "roster_decode.py", service_content(game),
                                "replies/policy.view.xml", "tables/ol-messages.csv", "python/python.exe"})
    {
        fixture f("0.2.0-beta.1");
        two_shape_server(game, f, true, cards_flag, missing);
        CHECK(!parts::stage_bundled_runtime(f.bundle, f.install, two_shape_launcher, game));
        CHECK(!fs::exists(f.install / "manifests/runtime.txt"));
    }
}

TEST(show21_card_import_server_needs_each_file_it_reads) { card_import_server_needs_each_file_it_reads(games::show21); }
TEST(show22_card_import_server_needs_each_file_it_reads) { card_import_server_needs_each_file_it_reads(games::show22); }

static void cards_need_the_card_import_server_part(const games::game_descriptor& game)
{
    fixture offline("0.1.2"), service("0.2.0-beta.1");
    two_shape_server(game, offline, false, offline_flag);
    two_shape_server(game, service, true, cards_flag);
    std::string message;
    // The offline part also lists a card_import.py: Show 20's, which this game never runs.
    CHECK(!parts::card_server_supported(parts::read_runtime(offline.bundle), game));
    CHECK(!parts::verify_card_import_runtime(parts::read_runtime(offline.bundle), two_shape_launcher, message, game));
    CHECK(parts::card_server_supported(parts::read_runtime(service.bundle), game));
    CHECK(parts::verify_card_import_runtime(parts::read_runtime(service.bundle), two_shape_launcher, message, game));
    CHECK(!parts::card_server_supported({}, game));
}

TEST(show21_cards_need_the_card_import_server_part) { cards_need_the_card_import_server_part(games::show21); }
TEST(show22_cards_need_the_card_import_server_part) { cards_need_the_card_import_server_part(games::show22); }

TEST(only_shows_21_and_22_have_a_second_server_shape)
{
    for (const auto* game : {&games::show20, &games::show23, &games::show24, &games::show24intl,
                             &games::show21_service, &games::show22_service})
    {
        CHECK(!game->service_shape);
        CHECK(parts::server_shape({}, *game) == game);
    }
    CHECK(games::show21.service_shape == &games::show21_service);
    CHECK(games::show22.service_shape == &games::show22_service);
}

TEST(show22_offline_sets_update_and_go_back_as_before)
{
    // The public sets 0.1.2 and 0.1.3-beta.1: neither has a server that runs or cards.
    const auto& game = games::show22;
    fixture old("0.1.2"), next("0.1.3-beta.1");
    two_shape_server(game, old, false, offline_flag);
    two_shape_server(game, next, false, offline_flag);
    const auto& install = old.install;
    const auto offline = [&](const std::string& version)
    {
        const auto active = parts::read_runtime(install);
        std::string details;
        return active.root.filename() == version && parts::server_shape(active, game) == &game &&
            parts::offline_only(active) && !show23::cards_available(active, game) &&
            parts::verify_play_runtime(active, two_shape_launcher, details, game);
    };
    CHECK(parts::stage_bundled_runtime(old.bundle, install, two_shape_launcher, game));
    CHECK(offline(old.version));
    CHECK(parts::change_runtime(next.bundle, install, two_shape_launcher, game, parts::runtime_change::update).empty());
    CHECK(offline(next.version));
    // An offline start records nothing, so the way back stays open.
    CHECK(parts::change_runtime({}, install, two_shape_launcher, game, parts::runtime_change::rollback).empty());
    CHECK(offline(old.version));
}

TEST(bundled_part_badge_requires_manifest_and_regular_listed_files)
{
    fixture f;
    const auto server = parts::id::server;
    CHECK(parts::has_bundled_part(parts::read_runtime(f.bundle), server));

    const auto script = f.bundle / "runtime/0.1.0/server/olserver.py";
    CHECK(fs::remove(script));
    CHECK(!parts::has_bundled_part(parts::read_runtime(f.bundle), server));

    CHECK(fs::create_directory(script));
    CHECK(!parts::has_bundled_part(parts::read_runtime(f.bundle), server));
    CHECK(fs::remove(script));
    write(script, "abc");

    write(f.bundle / "manifests/0.1.0/profile.json", "malformed");
    const auto invalid = parts::read_runtime(f.bundle);
    CHECK(!parts::has_bundled_part(invalid, parts::id::profile));
    CHECK(!parts::has_bundled_part(invalid, server));
}

TEST(versions_rows_name_where_the_active_runtime_came_from)
{
    using game_channel::runtime_source;
    fixture launcher("0.2.9"), set("0.2.10"), same("0.2.9");
    const auto packages = launcher.root / "packages";
    const auto install = launcher.install;
    const auto source = [&](const fs::path& root = {}) { return game_channel::source_of(root.empty() ? packages : root,
        "show23", launcher.bundle, install); };
    fs::create_directories(packages);
    fs::copy(set.bundle, packages / "show23-0.2.10", fs::copy_options::recursive);

    // Before Setup: the bundle Setup would use, the newest of the launcher's and the assembled sets.
    CHECK(source(launcher.root / "no packages") == runtime_source::launcher);
    CHECK(source() == runtime_source::channel);
    CHECK(game_channel::source_of(packages, "show23", launcher.root / "no bundle", {}) == runtime_source::channel);
    CHECK(game_channel::source_of(launcher.root / "no packages", "show23", launcher.root / "no bundle", {}) ==
          runtime_source::none);

    // Set up from the launcher's bundle; a newer assembled set does not change the active one's source.
    CHECK(parts::stage_bundled_runtime(launcher.bundle, install, launcher.version, show23_server));
    CHECK(source() == runtime_source::launcher);

    // After activating the downloaded set.
    CHECK(parts::change_runtime(packages / "show23-0.2.10", install, set.version, show23_server, parts::runtime_change::update).empty());
    CHECK(game_channel::release_of(install) == "0.2.10");
    CHECK(source() == runtime_source::channel);

    // Restore brings the launcher's runtime back.
    CHECK(parts::change_runtime(packages / "show23-0.2.10", install, set.version, show23_server, parts::runtime_change::rollback).empty());
    CHECK(source() == runtime_source::launcher);

    // An active release that neither the launcher nor the cache holds was already in the install.
    CHECK(parts::change_runtime(packages / "show23-0.2.10", install, set.version, show23_server, parts::runtime_change::update).empty());
    fs::remove_all(packages / "show23-0.2.10");
    CHECK(source() == runtime_source::install);

    // A set of the launcher's own release: the tie keeps the launcher, as select_bundle does.
    fs::copy(same.bundle, packages / "show23-0.2.9", fs::copy_options::recursive);
    CHECK(game_channel::source_of(packages, "show23", launcher.bundle, same.install) == runtime_source::launcher);
    CHECK(parts::stage_bundled_runtime(packages / "show23-0.2.9", same.install, same.version, show23_server));
    CHECK(game_channel::source_of(packages, "show23", launcher.bundle, same.install) == runtime_source::launcher);
    // Another game's sets are not this game's.
    CHECK(game_channel::source_of(packages, "fixture", launcher.root / "no bundle", {}) == runtime_source::none);

    CHECK(game_channel::source_name(runtime_source::launcher) == "launcher");
    CHECK(game_channel::source_name(runtime_source::channel) == "channel");
    CHECK(game_channel::source_name(runtime_source::install) == "install");
    CHECK(game_channel::source_name(runtime_source::none).empty());
}

TEST(stable_after_restore_skips_cached_beta_but_can_repair_it)
{
    using release_channel::channel;
    fixture stable("0.2.9"), beta("0.2.10-beta.1"), newer("0.2.10");
    const auto packages = stable.root / "packages";
    const auto install = stable.install;
    const auto cache = [&](const fixture& source, const std::string& game)
    {
        const auto path = packages / (game + "-" + source.version);
        fs::create_directories(packages);
        fs::copy(source.bundle, path, fs::copy_options::recursive);
        std::string parts;
        for (const auto* name : {"emulator", "server", "profile"})
        {
            if (!parts.empty()) parts += ',';
            parts += std::format(R"({{"part":"{}","version":"{}","name":"{}.zip","size":1,"sha256":"{}"}})",
                name, source.version, name, digest);
        }
        write(path / "set.json", std::format(R"({{"schema":1,"game":"{}","version":"{}","channel":"{}","min_launcher":"0.1.0","parts":[{}]}})",
            game, source.version, release_channel::is_prerelease(source.version) ? "beta" : "stable", parts));
        return path;
    };
    const auto cached_beta = cache(beta, "show23");
    const auto choose = [&](const channel selected, const std::string& release = {})
    {
        return game_channel::select_bundle(packages, "show23", stable.bundle, release, selected);
    };
    const auto inspect = [&](const channel selected)
    {
        return parts::inspect_bundled_runtime(choose(selected), install, newer.version, show23_server);
    };
    CHECK(choose(channel::stable) == stable.bundle);
    CHECK(game_channel::source_of(packages, "show23", stable.bundle, {}, channel::stable) == game_channel::runtime_source::launcher);
    CHECK(choose(channel::beta) == cached_beta);
    CHECK(parts::stage_bundled_runtime(choose(channel::stable), install, newer.version, show23_server));
    CHECK(game_channel::release_of(install) == stable.version);
    CHECK(parts::change_runtime(choose(channel::beta), install, newer.version, show23_server, parts::runtime_change::update).empty());
    CHECK(inspect(channel::stable).ready && inspect(channel::stable).update_version.empty());
    CHECK(update_notice::channel_phase(stable.version, stable.version, beta.version) == "up-to-date");
    write(cached_beta / "set.json", "{}");
    const auto repair = choose(channel::stable, game_channel::release_of(install));
    CHECK(repair == cached_beta);
    write(install / "runtime" / beta.version / "emulator/bb-probe.exe", "bad");
    CHECK(parts::repair_bundled_runtime(repair, install, newer.version, show23_server).empty());
    CHECK(parts::change_runtime(choose(channel::stable), install, newer.version, show23_server, parts::runtime_change::rollback).empty());

    const update_notice::entry feed{channel::stable, stable.version, "", 0, 1};
    for (const auto& check : {std::optional{feed}, update_notice::parse(update_notice::serialize(feed))})
    {
        const auto active = game_channel::release_of(install);
        const auto newest = game_channel::release_of(choose(channel::stable));
        CHECK(inspect(channel::stable).update_version.empty());
        CHECK(update_notice::channel_phase(feed.version, newest, active) == "up-to-date");
        CHECK(update_notice::classify(check, {active, newest, newer.version, beta.version}).kind.empty());
        CHECK(inspect(channel::beta).update_version == beta.version);
        std::string displayed;
        CHECK(update_notice::channel_phase(feed.version, beta.version, active, &displayed) == "ready");
        CHECK(displayed == beta.version);
    }
    const auto next = cache(newer, "show23");
    CHECK(inspect(channel::stable).update_version == newer.version);
    CHECK(game_channel::select_bundle(packages, "show23", {}, {}, channel::stable) == next);
    CHECK(update_notice::classify(feed, {stable.version, newer.version, newer.version, beta.version}).version == newer.version);
    auto old = read(next / "set.json");
    const std::string field = R"("channel":"stable",)";
    old.erase(old.find(field), field.size());
    write(next / "set.json", old);
    CHECK(choose(channel::stable) == stable.bundle);
    CHECK(choose(channel::stable, newer.version) == next);
    CHECK(choose(channel::beta) == next);
    const auto classic = cache(newer, "show24intl");
    CHECK(game_channel::select_bundle(packages, "show24intl", {}, {}, channel::stable) == classic);
    CHECK(game_channel::select_bundle(packages, "show24", {}, {}, channel::stable).empty());
    fixture kit("0.3.0-beta.1.test.1");
    cache(kit, "show23");
    CHECK(choose(channel::beta) == next);
}
