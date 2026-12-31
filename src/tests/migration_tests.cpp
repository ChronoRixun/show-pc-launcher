#include "std_include.hpp"
#include "test.hpp"
#include "migration/import.hpp"
#include "input_fixtures.hpp"
#include "show23/game_record.hpp"
#include "show23/input_paths.hpp"
#include "show23/player_name.hpp"
#include "show23/setup_run.hpp"
#include "show23/unpacker.hpp"

#include <utils/property_keys.hpp>
#include <utils/properties.hpp>

#include <utils/cryptography.hpp>
#include <utils/string.hpp>

#include <Windows.h>

#include <atomic>
#include <fstream>
#include <map>
#include <thread>

// Import from show23-pc (migration/import.hpp) on a synthetic old launcher tree in the 0.2.8 layout
// and a synthetic install: the install and the old tree stay byte for byte the same, the settings are
// copied by the rules, a second run changes nothing, and every refusal writes nothing.
namespace
{
    namespace fs = std::filesystem;
    constexpr auto launcher_version = "1.0.0-beta.1";

    std::string sha(const std::string& bytes)
    {
        utils::cryptography::sha256::stream hash;
        hash.update(bytes.data(), bytes.size());
        return hash.finish_hex();
    }

    void put(const fs::path& path, const std::string& bytes)
    {
        fs::create_directories(path.parent_path());
        std::ofstream(path, std::ios::binary) << bytes;
    }

    std::string get(const fs::path& path)
    {
        std::ifstream stream(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(stream), {}};
    }

    // Every file and folder under a root, with the files' SHA-256.
    std::map<std::string, std::string> tree(const fs::path& root)
    {
        std::map<std::string, std::string> entries;
        if (!fs::exists(root)) return entries;
        for (const auto& entry : fs::recursive_directory_iterator(root))
        {
            const auto name = utils::string::path_to_utf8(entry.path().lexically_relative(root));
            entries[name] = entry.is_directory() ? std::string("<folder>") : sha(get(entry.path()));
        }
        return entries;
    }

    std::string manifest(const std::string& part, const std::string& version, const std::string& files)
    {
        std::string rules;
        for (const auto* other : {"launcher", "emulator", "server", "profile"})
            if (part != other) rules += std::format(R"({}"{}":"*")", rules.empty() ? "" : ",", other);
        return std::format(R"({{"schema":1,"part":"{}","version":"{}","channel":"stable","min_launcher":"0.2.0","files":[{}],"compatibility":{{{}}}}})",
                           part, version, files, rules);
    }

    // A tree with an old launcher's data root (portable, as 0.2.8 leaves it) and the install it uses.
    struct fixture
    {
        fs::path root, top, old_root, install, base, new_root;
        std::map<std::string, std::string> settings; // this launcher's properties
        std::string channel = "stable";              // this launcher's update channel
        unsigned channel_writes{};

        explicit fixture(const std::string& label)
        {
            static unsigned sequence{};
            root = fs::absolute("build") / std::format("migration-{}-{}-{}-{}", label, GetCurrentProcessId(),
                GetTickCount64(), ++sequence);
            top = root / "Old Launcher";
            old_root = top / "show23-pc";
            install = root / "Show 23 Install";
            base = root / "base";
            new_root = root / "New Launcher" / "show-pc";

            const std::string executable = "Stand-in executable; not a game file.\n";
            put(base / "eboot.bin", executable);
            for (const auto* name : {"PS4", "CROSS", "FLUX", "FRONTEND"}) fs::create_directories(base / name);
            show23::game_record record{{base, "1.00", executable.size(), sha(executable), {}}, std::nullopt,
                "2026-11-20T12:00:00Z", false};
            put(install / "data/games/CUSA35521/game.json", show23::encode_game(record));
            put(install / "manifests/game-ready.txt", "CUSA35521\n");
            put(install / "manifests/server-state-version.txt", "0.2.8\n");
            put(install / "data/profiles/default/server/progress.json", "{\"stubs\":5000}\n");
            write_runtime("0.2.8", {"bb-probe.exe", "MANIFEST.tsv", "bbport.ini", "input.ini", "prepare.py", "prep/prepare.py",
                                    "prep/link_modules.py", "prep/link_libc.py", "prep/content_profile.py"});

            put(old_root / "portable.marker", "");
            put(old_root / "versions/channel.txt", "show23-pc channel 1\nbeta\n");
            put(old_root / "versions/0.2.8/show23-pc-launcher.exe", "MZ stand-in\n");
            put(old_root / "unpacker/orbis-unpkg.exe", "MZ stand-in unpacker\n");
            put(old_root / "unpacker/tools/readme.txt", "stand-in notes\n");
            write_properties({
                {"launcher-auto-shortcuts", "true"},
                {"launcher-language", "fr"},
                {"launcher-offline-mode", "false"},
                {"launcher-shortcut-created", "true"},
                {"launcher-start-menu-shortcut-created", "true"},
                {"launcher-update-channel", "stable"},
                {"launcher-window-x", "120"},
                {"release-cache-stable-ChronoRixun/show23-pc-launcher", "{\"tag\":\"v0.2.8\"}"},
                {"show23-cards-offered", "true"},
                {"show23-fullscreen", "true"},
                {"show23-install", utils::string::path_to_utf8(install)},
                {"show23-player-name", "Old Player"},
                {"show23-resolution", "720p"},
                {"show23-unpacker", ""},
                {"show23-unpacker-consent", "0123:" + utils::string::path_to_utf8(old_root / "unpacker/orbis-unpkg.exe")},
            });
        }

        ~fixture()
        {
            std::error_code ignored;
            fs::remove_all(root, ignored);
        }

        // The install's active runtime: `release` in runtime\ with its three part manifests.
        void write_runtime(const std::string& release, const std::vector<std::string>& engine_files,
                           const std::string& engine_version = {}, bool full_server = false)
        {
            put(install / "manifests/runtime.txt", release + "\n");
            const auto runtime = install / "runtime" / release;
            std::map<std::string, std::vector<std::string>> parts{
                {"emulator", engine_files},
                {"server", {"olserver.py", "python/python.exe"}},
                {"profile", {"defaults.txt"}},
            };
            if (full_server)
                parts["server"].insert(parts["server"].end(), {"roster_decode.py", "manual_mode.py", "card_import.py",
                    "tables/ol-messages.csv", "replies/example.txt"});
            for (const auto& [part, files] : parts)
            {
                std::string listed;
                const auto folder = part == "profile" ? runtime / "tools/profile" : runtime / part;
                for (const auto& name : files)
                {
                    const auto bytes = "stand-in " + part + " " + name + "\n";
                    put(folder / name, bytes);
                    listed += std::format(R"({}{{"path":"{}","size":{},"sha256":"{}"}})", listed.empty() ? "" : ",",
                        name, bytes.size(), sha(bytes));
                }
                const auto version = part == "emulator" && !engine_version.empty() ? engine_version : release;
                put(install / "manifests" / release / (part + ".json"), manifest(part, version, listed));
            }
        }

        // The install as show23-pc 0.1.0 left it: the emulator layout (shadPS4.exe), no server floor yet.
        void old_engine()
        {
            fs::remove_all(install / "runtime");
            fs::remove_all(install / "manifests/0.2.8");
            fs::remove(install / "manifests/server-state-version.txt");
            write_runtime("0.1.0", {"shadPS4.exe"});
        }

        // The 0.2.8 launcher writes properties.json with rapidjson's PrettyWriter (4 spaces, ASCII).
        void write_properties(const std::vector<std::pair<std::string, std::string>>& values, const fs::path& at = {})
        {
            std::string json = "{\n";
            for (std::size_t i = 0; i < values.size(); ++i)
            {
                std::string value;
                for (const auto c : values[i].second)
                {
                    if (c == '"' || c == '\\') value += '\\';
                    value += c;
                }
                json += std::format("    \"{}\": \"{}\"{}\n", values[i].first, value, i + 1 < values.size() ? "," : "");
            }
            put((at.empty() ? old_root : at) / "user/properties.json", json + "}");
        }

        migration::target target()
        {
            migration::target into;
            into.root = new_root;
            into.load = [this](const std::string& key) -> std::optional<std::string>
            {
                const auto it = settings.find(key);
                return it == settings.end() ? std::nullopt : std::optional(it->second);
            };
            into.store = [this](const std::string& key, const std::string& value)
            {
                settings[key] = value;
                return true;
            };
            into.channel = [this] { return channel; };
            into.set_channel = [this](const std::string& value)
            {
                channel = value;
                ++channel_writes;
                return true;
            };
            return into;
        }

        migration::report run(migration::options how = {}, const fs::path& source = {})
        {
            how.launcher_version = launcher_version;
            // Names no real show23-pc uses: a show23-pc launcher open on this PC does not change the results.
            if (how.guard.empty()) how.guard = {unique_mutex("app"), unique_mutex("bootstrap")};
            if (how.time.empty()) how.time = "2026-11-28T12:00:00Z";
            return migration::run(source.empty() ? old_root : source, target(), how);
        }

        static std::string unique_mutex(const char* role)
        {
            return std::format("show23-pc-unit-{}-{}", role, GetCurrentProcessId());
        }
    };

    std::string action(const migration::report& report, const std::string& key)
    {
        for (const auto& row : report.keys)
            if (row.name == key) return row.action;
        return "absent";
    }
}

TEST(copied_launcher_distinguishes_moves_from_aliases_and_first_start)
{
    fixture f("copy");
    fs::create_directories(f.new_root);
    const auto now = migration::root_stamp(f.new_root);
    CHECK(!now.empty());
    CHECK(migration::moved_from({}, now).empty());
    CHECK(migration::moved_from(now, now).empty());
    CHECK(migration::moved_from(migration::root_stamp(L"\\\\?\\" + f.new_root.native()), now).empty());
    CHECK(migration::moved_from(migration::root_stamp(f.new_root.parent_path() / "SHOW-PC"), now).empty());
    const auto old = migration::root_stamp(f.old_root);
    CHECK(migration::moved_from(old, now) == f.top);
    auto relabel = now;
    relabel[0] = now[0] == 'Z' ? 'Y' : 'Z';
    CHECK(migration::moved_from(relabel, now).empty());
    const auto current = f.new_root.parent_path();
    using utils::string::path_to_utf8;
    CHECK(migration::moved_install(f.top, current, current / "Games").empty());
    CHECK(migration::moved_install(f.top, current, f.install) == path_to_utf8(f.install) + "\n");
    const auto nested = f.top / L"Games" / L"\u00e1";
    const auto expected = path_to_utf8(nested) + "\n" + path_to_utf8(current / L"Games" / L"\u00e1");
    CHECK(migration::moved_install(f.top, current, nested) == expected);
    fs::rename(f.old_root, f.top / "moved");
    CHECK(migration::moved_from(old, now) == f.top);
}

TEST(portable_install_location_includes_missing_folders_and_respects_directory_boundaries)
{
    fixture f("location");
    const auto launcher = f.new_root.parent_path();
    fs::create_directories(launcher);
    CHECK(!migration::outside_launcher(launcher, {}));
    CHECK(!migration::outside_launcher(launcher, launcher));
    CHECK(!migration::outside_launcher(launcher, launcher / L"Games with spaces" / L"\u00e1"));
    CHECK(migration::outside_launcher(launcher, launcher.wstring() + L"-other"));
    CHECK(migration::outside_launcher(launcher, f.install));
    const auto other_drive = launcher.root_name() == L"Z:" ? L"Y:\\Missing" : L"Z:\\Missing";
    CHECK(migration::outside_launcher(launcher, other_drive));
}

TEST(copied_launcher_accepts_only_complete_matching_installs_even_with_missing_source)
{
    fixture f("choose");
    const auto valid = [&] { return migration::complete_install(f.install, games::show23, launcher_version); };
    f.write_runtime("0.2.8", {"bb-probe.exe", "MANIFEST.tsv", "bbport.ini", "input.ini", "prepare.py", "prep/prepare.py",
        "prep/link_modules.py", "prep/link_libc.py", "prep/content_profile.py"}, {}, true);
    const auto before = tree(f.install);
    CHECK(valid());
    CHECK(!migration::complete_install(f.install, games::show24, launcher_version));
    CHECK(!migration::complete_install(f.install, games::show24intl, launcher_version));
    CHECK(tree(f.install) == before);
    fs::remove(f.base / "eboot.bin");
    CHECK(valid());
    CHECK(show23::inspect_game(f.install).state == show23::record_state::invalid);
    fs::remove(f.install / "runtime/0.2.8/server/olserver.py");
    CHECK(!valid());
    put(f.install / "runtime/0.2.8/server/olserver.py", "stand-in server olserver.py\n");
    CHECK(valid());
    fs::remove(f.install / "manifests/runtime.txt");
    CHECK(!valid());
    put(f.install / "manifests/runtime.txt", "0.2.8\n");
    fs::remove(f.install / "manifests/game-ready.txt");
    CHECK(!valid());
    put(f.install / "manifests/game-ready.txt", "CUSA35521\n");
    put(f.install / "data/games/CUSA35521/game.json", "{}");
    CHECK(!valid());
}

TEST(copied_package_choice_backs_up_only_in_the_copy_and_can_be_retried)
{
    using result = migration::install_choice::result;
    const auto game = input_fixtures::package_title();
    for (const bool updated : {false, true})
    {
        fixture f("package");
        f.write_runtime("0.2.8", {"bb-probe.exe", "MANIFEST.tsv", "bbport.ini", "input.ini", "prepare.py", "prep/prepare.py",
            "prep/link_modules.py", "prep/link_libc.py", "prep/content_profile.py"}, {}, true);
        const auto folder = [&](bool update)
        {
            const auto path = show23::game_directory(f.install) / (update ? "update" : "base");
            put(path / "eboot.bin", "abc");
            put(path / "sce_sys/param.sfo", input_fixtures::sfo(update));
            put(path / (update ? "PATCHLIST.BIN" : "FILELIST.BIN"), "list");
            if (!update) fs::create_directory(path / "BOOT");
            for (const auto name : game.directory_names) put(path / name / "asset.bin", "1234");
            for (const auto name : game.module_names) put(path / "sce_module" / name, "abc");
            return show23::game_folder{path, update ? "1.21" : "1.00", 3, sha("abc"), {4, 4, 4, 4}};
        };
        show23::game_record record{folder(false), {}, "2026-11-20T12:00:00Z", true};
        if (updated) record.update = folder(true);
        const auto relative = fs::path(game.game_directory) / game.record_file;
        const auto original = "  " + show23::encode_game(record);
        put(f.install / relative, original);
        const auto copy = f.root / L"B\u00e9isbol \u00f1" / L"\uc57c\uad6c Install";
        fs::create_directories(copy.parent_path());
        fs::copy(f.install, copy, fs::copy_options::recursive);
        put(f.install / "data/profiles/default/server/progress.json", "later progress");
        const auto old = tree(f.install);
        auto expected = tree(copy);
        const auto check = [&] { return migration::complete_install(copy, game, launcher_version, f.install); };
        CHECK(!game.inspect(copy).record);
        CHECK(check());
        CHECK(tree(copy) == expected && tree(f.install) == old);
        CHECK(!migration::complete_install(copy, game, launcher_version, f.base));
        CHECK(!migration::complete_install(copy, games::show24, launcher_version, f.install));

        // Closing midway through verification leaves both trees intact, even the backup.
        const auto pending = check();
        unsigned polls = 0;
        CHECK(pending && pending->apply(game, [&] { return ++polls >= 4; }) == result::busy);
        CHECK(polls >= 4 && tree(copy) == expected && tree(f.install) == old);

        // Status can offer a copy whose executables are present before the data copy finishes.
        const auto asset = copy / game.game_directory / (updated ? "update" : "base") / "PS4/asset.bin";
        put(asset, "12");
        const auto short_copy = tree(copy);
        const auto offered = check();
        CHECK(offered && offered->apply(game) == result::invalid);
        CHECK(tree(copy) == short_copy && tree(f.install) == old);
        put(asset, "1234");

        const auto file = copy / relative;
        fs::remove(file);
        fs::create_hard_link(f.install / relative, file);
        CHECK(!check());
        fs::remove(file);
        fs::copy_file(f.install / relative, file);
        const auto backup = file.parent_path() / "game.json.before-move";
        const auto blocked = [&]
        {
            const auto before = tree(copy);
            const auto choice = check();
            CHECK(choice && choice->apply(game) == result::busy);
            CHECK(tree(copy) == before && tree(f.install) == old);
        };
        fs::create_directory(backup);
        blocked();
        fs::remove(backup);
        fs::create_hard_link(f.install / relative, backup);
        blocked();
        fs::remove(backup);
        if (updated) put(backup, original); // Interrupted just after the backup.
        if (!updated) fs::rename(f.install, f.root / "old drive gone");
        {
            // A read pin prevents replacing the identical backup.
            const auto pin = show23::input_paths::inspect(backup, true, true);
            CHECK(pin.present == updated);
            const auto choice = check();
            CHECK(choice && choice->apply(game) == result::ok);
        }
        CHECK(get(backup) == original);
        expected[utils::string::path_to_utf8(backup.lexically_relative(copy))] = sha(original);
        record.base.path = show23::game_directory(copy) / "base";
        if (updated) record.update->path = show23::game_directory(copy) / "update";
        expected[utils::string::path_to_utf8(relative)] = sha(show23::encode_game(record));
        CHECK(tree(copy) == expected);
        CHECK(game.inspect(copy).state == show23::record_state::ready);
        // Settings still point at the previous install. Retrying must need no second write.
        const auto retry = check();
        CHECK(retry && retry->record.empty() && retry->apply(game) == result::ok);
        CHECK(tree(copy) == expected);
        if (!updated) fs::rename(f.root / "old drive gone", f.install);
        CHECK(tree(f.install) == old);
        if (updated)
        {
            fs::remove(copy / game.game_directory / "update/PS4/asset.bin");
            const auto damaged = check();
            CHECK(damaged && damaged->apply(game) == result::invalid);
            put(asset, "1234");
            CHECK(show23::remove_game_copy(copy));
            CHECK(get(backup) == original && !fs::exists(file));
            CHECK(tree(f.install) == old);
        }
        else
        {
            // A -> B -> C carries A's backup into C. Replace it with the exact record from B.
            const auto third = f.root / "Third install";
            const auto third_backup = third / backup.lexically_relative(copy);
            fs::copy(copy, third, fs::copy_options::recursive);
            CHECK(get(third_backup) == original);
            const auto onward = migration::complete_install(third, game, launcher_version, copy);
            CHECK(onward && onward->apply(game) == result::ok);
            CHECK(get(third_backup) == get(file));
            CHECK(game.inspect(third).state == show23::record_state::ready);
            CHECK(tree(copy) == expected && tree(f.install) == old);

            // Copy C back over B's record, leaving B's existing backup in place.
            const auto state = tree(third);
            const auto from_third = get(third / relative);
            put(file, from_third);
            CHECK(get(backup) == original);
            const auto back = migration::complete_install(copy, game, launcher_version, third);
            CHECK(back && back->apply(game) == result::ok);
            CHECK(get(backup) == from_third && game.inspect(copy).state == show23::record_state::ready);
            CHECK(tree(third) == state && tree(f.install) == old);
        }
    }
}

TEST(properties_migration_failed_write_keeps_the_previous_settings_readable)
{
    namespace props = utils::properties;
    fixture f("settings-write");
    auto into = f.target();
    into.root = props::get_appdata_path();
    const auto file = into.root / "user" / "properties.json";
    put(file, R"({"unrelated":"keep","show23-install":"previous folder"})");
    into.load = props::load;
    unsigned attempts = 0;
    std::string before_failure;
    into.store = [&](const std::string& name, const std::string& value)
    {
        if (++attempts == 1)
        {
            props::store(name, value);
            before_failure = get(file);
            return props::load(name) == value;
        }
        // Let the previous launcher write in place, but deny the read that must precede it.
        const show23::input_paths::handle held(CreateFileW(file.c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        CHECK(held);
        if (!held) return false;
        props::store(name, value);
        return props::load(name) == value;
    };
    migration::options how;
    how.launcher_version = launcher_version;
    how.replace_install = true;
    how.guard = {fixture::unique_mutex("app"), fixture::unique_mutex("bootstrap")};
    const auto report = migration::run(f.old_root, into, how);
    CHECK(report.problem == "write");
    CHECK(report.detail == property_keys::OFFLINE_MODE);
    CHECK(attempts == 2);
    CHECK(!before_failure.empty());
    CHECK(get(file) == before_failure);
    CHECK(props::load("unrelated") == "keep");
    CHECK(props::load(property_keys::INSTALL) == "previous folder");
    CHECK(props::load(property_keys::LANGUAGE) == "fr");
    CHECK(f.channel_writes == 0);
    CHECK(!fs::exists(into.root / "user" / "migrated.txt"));
}

TEST(migration_import_copies_settings_and_adopts_the_install_in_place)
{
    fixture f("copy");
    const auto install_before = tree(f.install);
    const auto old_before = tree(f.root / "Old Launcher");
    const auto report = f.run();
    CHECK(report.problem.empty());
    CHECK(report.detail.empty());
    CHECK(report.install == f.install);
    CHECK(report.runtime == "0.2.8");
    CHECK(tree(f.install) == install_before);
    CHECK(tree(f.root / "Old Launcher") == old_before);

    // Copied: the ordinary settings by name, the language and offline mode.
    CHECK(f.settings.size() == 8u);
    CHECK(f.settings["show23-install"] == utils::string::path_to_utf8(f.install));
    CHECK(f.settings["show23-player-name"] == "Old_Player");
    CHECK(f.settings["show23-player-name-replaced"] == "Old Player");
    CHECK(f.settings["show23-resolution"] == "720p");
    CHECK(f.settings["show23-fullscreen"] == "true");
    CHECK(f.settings["show23-cards-offered"] == "true");
    // Never copied: the unpacker choice and its approval (they decide what runs), listed as skipped.
    CHECK(!f.settings.contains("show23-unpacker") && !f.settings.contains("show23-unpacker-consent"));
    CHECK(action(report, "show23-unpacker") == "skipped" && action(report, "show23-unpacker-consent") == "skipped");
    CHECK(f.settings["launcher-language"] == "fr");
    CHECK(f.settings["launcher-offline-mode"] == "false");
    // Not copied: release caches, shortcut flags, window placement, the channel key.
    for (const auto* key : {"release-cache-stable-ChronoRixun/show23-pc-launcher", "launcher-shortcut-created",
                            "launcher-start-menu-shortcut-created", "launcher-auto-shortcuts", "launcher-window-x",
                            "launcher-update-channel"})
    {
        CHECK(!f.settings.contains(key));
        CHECK(action(report, key) == "absent");
    }
    CHECK(action(report, "show23-install") == "copied");

    // The channel comes from the bootstrap's channel.txt, not from the older key.
    CHECK(report.channel.name == "beta" && report.channel.action == "copied");
    CHECK(f.channel == "beta" && f.channel_writes == 1u);

    // The old unpacker folder is not copied.
    CHECK(!fs::exists(f.new_root / "unpacker"));

    CHECK(report.changed && report.recorded);
    const auto done = get(f.new_root / "user/migrated.txt");
    CHECK(done == migration::encode_done(report));
    CHECK(done.starts_with("show-pc migrated 1\ntime 2026-11-28T12:00:00Z\nsource "));
    CHECK(done.find("\ninstall " + utils::string::path_to_utf8(f.install) + "\n") != std::string::npos);
    CHECK(done.find("\nruntime 0.2.8\n") != std::string::npos);
    CHECK(done.find("\nkey show23-install\n") != std::string::npos);
    CHECK(done.find("\nkey launcher-language\n") != std::string::npos);
    CHECK(done.find("release-cache") == std::string::npos);
    CHECK(done.find("\nchannel beta\n") != std::string::npos);
    CHECK(done.find("unpacker") == std::string::npos);
    CHECK(migration::imported(f.new_root));
    // Only migrated.txt is written into this launcher's folder.
    const auto written = tree(f.new_root);
    CHECK(written.size() == 2u);

    const auto json = migration::to_json(report);
    rapidjson::Document parsed;
    CHECK(!parsed.Parse(json).HasParseError() && parsed["imported"].GetBool() && parsed["problem"] == "");
}

TEST(migration_second_import_changes_nothing)
{
    fixture f("again");
    const auto first = f.run();
    CHECK(first.problem.empty());
    const auto settings = f.settings;
    const auto written = tree(f.new_root);
    const auto install = tree(f.install);
    const auto done = get(f.new_root / "user/migrated.txt");

    migration::options later;
    later.time = "2026-11-29T08:00:00Z";
    const auto second = f.run(later);
    CHECK(second.problem.empty());
    CHECK(!second.changed && !second.recorded);
    for (const auto& row : second.keys) CHECK(row.action == (row.name.starts_with("show23-unpacker") ? "skipped" : "same"));
    CHECK(second.keys.size() == first.keys.size());
    CHECK(second.channel.action == "same" && f.channel_writes == 1u);
    CHECK(f.settings == settings);
    CHECK(tree(f.new_root) == written);
    CHECK(tree(f.install) == install);
    CHECK(get(f.new_root / "user/migrated.txt") == done);

    // Saving the repaired name clears its notice. Reimporting the same name leaves it cleared.
    f.settings["show23-player-name-replaced"] = "";
    const auto repaired = f.run(later);
    CHECK(repaired.problem.empty() && !repaired.changed && !repaired.recorded);
    CHECK(action(repaired, "show23-player-name") == "same" && f.settings["show23-player-name"] == "Old_Player");
    CHECK(f.settings["show23-player-name-replaced"].empty());

    // A key the player changed since is copied again and recorded.
    f.settings["show23-player-name"] = "New Player";
    const auto third = f.run(later);
    CHECK(third.problem.empty() && third.changed && third.recorded);
    CHECK(action(third, "show23-player-name") == "copied" && f.settings["show23-player-name"] == "Old_Player");
    CHECK(f.settings["show23-player-name-replaced"] == "Old Player");
    CHECK(get(f.new_root / "user/migrated.txt").starts_with("show-pc migrated 1\ntime 2026-11-29T08:00:00Z\n"));
}

TEST(migration_adjusts_the_player_name_before_storing_it)
{
    for (const auto* legacy : {"7Batter", "_ab"})
    {
        fixture f("player-name");
        f.write_properties({{"show23-install", utils::string::path_to_utf8(f.install)}, {"show23-player-name", legacy}});
        CHECK(f.run().problem.empty());
        CHECK(f.settings["show23-player-name"] ==
              (legacy == std::string_view("7Batter") ? "Batter" : show23::windows_player_name()));
        CHECK(f.settings["show23-player-name-replaced"] == legacy);

        f.write_properties({{"show23-install", utils::string::path_to_utf8(f.install)}, {"show23-player-name", "NewName"}});
        CHECK(f.run().problem.empty());
        CHECK(f.settings["show23-player-name"] == "NewName");
        CHECK(f.settings["show23-player-name-replaced"].empty());
    }
}

TEST(migration_refuses_while_the_old_launcher_runs)
{
    fixture f("running");
    const auto install = tree(f.install);
    // The defaults are the old launcher's two mutexes (outside a test instance, without a suffix).
    CHECK(std::string(migration::old_mutexes[0]) == "show23-pc-app" && std::string(migration::old_mutexes[1]) == "show23-pc");

    for (const auto* role : {"app", "bootstrap"})
    {
        // Held by another thread, as the old launcher holds its own.
        HANDLE created{};
        std::atomic_bool ready{}, release{};
        std::thread holder([&]
        {
            created = CreateMutexA(nullptr, TRUE, fixture::unique_mutex(role).c_str());
            ready = true;
            while (!release) Sleep(5);
            ReleaseMutex(created);
            CloseHandle(created);
        });
        while (!ready) Sleep(5);
        CHECK(created != nullptr);
        CHECK(migration::old_launcher_running({fixture::unique_mutex(role)}));
        const auto report = f.run();
        CHECK(report.problem == "oldLauncher");
        CHECK(f.settings.empty() && f.channel_writes == 0u && !fs::exists(f.new_root));
        release = true;
        holder.join();
    }
    // An open handle without an owner counts too: the launcher is there.
    const auto open = CreateMutexA(nullptr, FALSE, fixture::unique_mutex("app").c_str());
    CHECK(f.run().problem == "oldLauncher");
    CloseHandle(open);
    CHECK(!migration::old_launcher_running({fixture::unique_mutex("app"), fixture::unique_mutex("bootstrap")}));
    CHECK(tree(f.install) == install);
    CHECK(f.run().problem.empty());
}

TEST(migration_refuses_an_install_that_is_not_ready_and_repairs_nothing)
{
    {
        fixture f("not-ready");
        fs::remove(f.install / "manifests/game-ready.txt");
        const auto install = tree(f.install);
        const auto report = f.run();
        CHECK(report.problem == "installNotReady" && report.detail == "absent");
        CHECK(tree(f.install) == install && f.settings.empty() && !fs::exists(f.new_root));
    }
    {
        fixture f("record");
        put(f.install / "data/games/CUSA35521/game.json", "{}\n");
        const auto report = f.run();
        CHECK(report.problem == "installNotReady" && report.detail == "invalid");
        CHECK(f.settings.empty() && !fs::exists(f.new_root));
    }
    {
        fixture f("no-runtime");
        fs::remove(f.install / "manifests/runtime.txt");
        const auto report = f.run();
        CHECK(report.problem == "runtime");
        CHECK(f.settings.empty() && !fs::exists(f.new_root));
    }
    {
        fixture f("bad-manifest");
        put(f.install / "manifests/0.2.8/server.json", "{\"schema\":1}");
        const auto install = tree(f.install);
        CHECK(f.run().problem == "runtime");
        CHECK(tree(f.install) == install && f.settings.empty());
    }
    {
        fixture f("damaged");
        put(f.install / "runtime/0.2.8/emulator/bb-probe.exe", "damaged\n");
        fs::remove(f.install / "runtime/0.2.8/server/olserver.py");
        const auto install = tree(f.install);
        const auto report = f.run();
        CHECK(report.problem == "runtimeVerify");
        CHECK(report.detail.find("runtime files failed verification") != std::string::npos);
        // Not repaired: the damaged and missing files stay as they were.
        CHECK(tree(f.install) == install);
        CHECK(get(f.install / "runtime/0.2.8/emulator/bb-probe.exe") == "damaged\n");
        CHECK(!fs::exists(f.install / "runtime/0.2.8/server/olserver.py"));
        CHECK(f.settings.empty() && f.channel_writes == 0u && !fs::exists(f.new_root));
    }
    {
        fixture f("newer-floor");
        // A newer server already wrote progress: this runtime would refuse it.
        put(f.install / "manifests/server-state-version.txt", "0.2.9\n");
        CHECK(f.run().problem == "runtimeVerify");
        CHECK(f.settings.empty());
    }
}

TEST(migration_refuses_sources_that_are_not_an_old_launcher)
{
    fixture f("sources");
    CHECK(f.run({}, f.root / "nothing").problem == "source");
    CHECK(f.run({}, f.top).problem == "source");
    CHECK(migration::data_root(f.top) == f.old_root);
    CHECK(migration::data_root(f.old_root) == f.old_root);
    CHECK(!migration::data_root(f.root));
    CHECK(!migration::data_root(fs::path("relative/show23-pc")));

    put(f.old_root / "user/properties.json", "not json");
    CHECK(f.run().problem == "properties");
    f.write_properties({{"show23-player-name", "Old Player"}});
    CHECK(f.run().problem == "noInstall");
    f.write_properties({{"show23-install", "relative\\install"}});
    CHECK(f.run().problem == "noInstall");
    CHECK(f.settings.empty() && !fs::exists(f.new_root));

    // This launcher's own folder is not a source.
    fixture g("self");
    g.write_properties({{"show23-install", utils::string::path_to_utf8(g.install)}}, g.new_root);
    migration::options how;
    how.launcher_version = launcher_version;
    how.guard = {fixture::unique_mutex("app")};
    auto into = g.target();
    CHECK(migration::run(g.new_root, into, how).problem == "sameRoot");
}

TEST(migration_keeps_another_install_unless_asked)
{
    fixture other("other");
    fixture f("replace");
    f.settings["show23-install"] = utils::string::path_to_utf8(other.install);
    const auto report = f.run();
    CHECK(report.problem == "otherInstall" && report.detail == utils::string::path_to_utf8(other.install));
    CHECK(f.settings.size() == 1u && !fs::exists(f.new_root));

    migration::options replace;
    replace.replace_install = true;
    const auto replaced = f.run(replace);
    CHECK(replaced.problem.empty());
    CHECK(f.settings["show23-install"] == utils::string::path_to_utf8(f.install));

    // An install that is gone or not set up is not one to keep.
    fixture g("stale");
    g.settings["show23-install"] = utils::string::path_to_utf8(g.root / "gone");
    CHECK(g.run().problem.empty());
}

TEST(migration_dry_run_writes_nothing)
{
    fixture f("dry");
    const auto install = tree(f.install);
    migration::options how;
    how.dry_run = true;
    const auto report = f.run(how);
    CHECK(report.problem.empty() && report.dry_run && report.changed && !report.recorded);
    CHECK(action(report, "show23-install") == "copy" && report.channel.action == "copy");
    CHECK(f.settings.empty() && f.channel_writes == 0u && !fs::exists(f.new_root));
    CHECK(tree(f.install) == install);

    // The self-test's form: no target at all.
    how.guard = {fixture::unique_mutex("app")};
    how.launcher_version = launcher_version;
    const auto bare = migration::run(f.old_root, {}, how);
    CHECK(bare.problem.empty() && action(bare, "launcher-language") == "copy");
    rapidjson::Document parsed;
    CHECK(!parsed.Parse(migration::to_json(bare)).HasParseError() && parsed["dryRun"].GetBool() &&
          !parsed["imported"].GetBool() && parsed["ready"].GetBool());
}

TEST(migration_skips_values_this_launcher_does_not_know)
{
    fixture f("values");
    f.write_properties({{"show23-install", utils::string::path_to_utf8(f.install)}, {"launcher-language", "de"},
                        {"launcher-offline-mode", "maybe"}});
    fs::remove_all(f.old_root / "unpacker");
    fs::remove(f.old_root / "versions/channel.txt");
    const auto report = f.run();
    CHECK(report.problem.empty());
    CHECK(action(report, "launcher-language") == "skipped" && action(report, "launcher-offline-mode") == "skipped");
    // An unknown show23-* key, a resolution and a fullscreen value it does not know: not copied.
    f.write_properties({{"show23-install", utils::string::path_to_utf8(f.install)}, {"show23-resolution", "8k"},
                        {"show23-fullscreen", "maybe"}, {"show23-something-new", "x"}});
    const auto unknown = f.run();
    CHECK(unknown.problem.empty() && action(unknown, "show23-resolution") == "skipped" &&
          action(unknown, "show23-fullscreen") == "skipped" && action(unknown, "show23-something-new") == "absent");
    CHECK(!f.settings.contains("show23-something-new") && !f.settings.contains("show23-resolution"));
    CHECK(f.settings.size() == 1u);
    CHECK(report.channel.action == "none" && f.channel == "stable");
    CHECK(get(f.new_root / "user/migrated.txt").find("\nkey launcher-language\n") == std::string::npos);
}

TEST(migration_finds_the_source_requested_beside_or_in_local_appdata)
{
    fixture f("find");
    const auto sibling_root = f.top / "show-pc"; // the neutral launcher extracted beside the old tree
    CHECK(!migration::find_source(f.new_root, f.new_root, "show23-pc", std::nullopt, launcher_version));

    const auto beside = migration::find_source(f.new_root, sibling_root, "show23-pc", std::nullopt, launcher_version);
    CHECK(beside && beside->root == f.old_root && beside->origin == "portable");
    // A test instance looks for the old launcher's test instance of the same name.
    CHECK(!migration::find_source(f.new_root, sibling_root, "show23-pc-test-unit", std::nullopt, launcher_version));

    // Non-portable: %LOCALAPPDATA%\show23-pc, here a redirected test folder (never the real one).
    const auto local = f.root / "LocalAppData";
    f.write_properties({{"show23-install", utils::string::path_to_utf8(f.install)}, {"launcher-update-channel", "beta"},
                        {"show23-player-name", "Local Player"}}, local / "show23-pc");
    const auto found = migration::find_source(f.new_root, f.new_root, "show23-pc", local, launcher_version);
    CHECK(found && found->root == local / "show23-pc" && found->origin == "local");
    const auto report = f.run({}, found->root);
    CHECK(report.problem.empty());
    CHECK(f.settings["show23-player-name"] == "Local_Player");
    // No channel.txt in a non-portable data root: the old launcher's channel key.
    CHECK(report.channel.name == "beta" && f.channel == "beta");

    // migrate-from.txt comes first when what it names can be imported; a BOM and a line end are fine.
    put(f.new_root / "user/migrate-from.txt", "\xEF\xBB\xBF" + utils::string::path_to_utf8(f.old_root) + "\r\n");
    const auto requested = migration::find_source(f.new_root, sibling_root, "show23-pc", local, launcher_version);
    CHECK(requested && requested->root == f.old_root && requested->origin == "request");
    CHECK(migration::read_request(f.new_root) == f.old_root);
    put(f.new_root / "user/migrate-from.txt", "relative\\show23-pc\n");
    CHECK(!migration::read_request(f.new_root));
}

TEST(migration_brings_no_unpacker_trust_into_package_setup)
{
    fixture f("unpacker-trust");
    // The old tree: a program that really runs as an unpacker (this test program acts as the fixture unpacker
    // under that name) and the old launcher's choice of it and approval for exactly that file and path.
    wchar_t self[MAX_PATH]{};
    CHECK(GetModuleFileNameW(nullptr, self, MAX_PATH) != 0);
    const auto legacy = f.old_root / "unpacker/orbis-unpkg.exe";
    fs::remove(legacy);
    fs::copy_file(self, legacy);
    const auto legacy_consent = show23::find_unpacker(legacy, {}).consent;
    CHECK(legacy_consent.size() > 65);
    const auto legacy_digest = legacy_consent.substr(0, 64);
    f.write_properties({{"show23-install", utils::string::path_to_utf8(f.install)},
                        {"show23-unpacker", utils::string::path_to_utf8(legacy)},
                        {"show23-unpacker-consent", legacy_consent}});
    const auto report = f.run();
    CHECK(report.problem.empty());
    CHECK(!f.settings.contains(property_keys::UNPACKER) && !f.settings.contains(property_keys::UNPACKER_CONSENT));
    CHECK(action(report, "show23-unpacker") == "skipped" && action(report, "show23-unpacker-consent") == "skipped");
    CHECK(!fs::exists(f.new_root / "unpacker"));

    // Package setup as this launcher runs it after the import: its unpacker folder, the approval it keeps.
    const auto work = f.root / "setup";
    show23::setup_request request{};
    request.kind = show23::source_kind::automatic;
    request.install = work / "install";
    request.base = work / "base ok.pkg";
    put(request.base, input_fixtures::package());
    show23::setup_options options;
    options.inputs.base = options.inputs.update = {3, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"};
    options.inputs.free_space = [](const auto&) { return 16ull * 1024 * 1024 * 1024; };
    options.base.directories.fill(4);
    options.base.modules.fill({3, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"});
    options.update = options.base;
    options.bundled_unpackers = f.new_root / "unpacker";
    options.shipped_unpackers = show23::shipped_unpackers();
    options.trusted_unpacker = f.settings[property_keys::UNPACKER_CONSENT];
    std::vector<std::string> remembered;
    options.remember_unpacker = [&](const std::string& consent)
    {
        remembered.push_back(consent);
        return true;
    };
    const auto finding = [](const show23::setup_report& result) -> std::string
    {
        for (const auto& stage : result.stages)
            for (const auto& item : stage.findings)
                if (item.id.starts_with("unpack.")) return item.id;
        return {};
    };
    CHECK(show23::shipped_unpackers().empty());

    // Nothing chosen: the old folder's program was not brought over, so there is none to run.
    request.unpacker = utils::string::utf8_to_path(f.settings[property_keys::UNPACKER]);
    CHECK(finding(show23::run_setup(request, options)) == "unpack.noProgram");
    // The old launcher's program chosen again by path: asked for, not run.
    request.unpacker = legacy;
    CHECK(finding(show23::run_setup(request, options)) == "unpack.consent");
    CHECK(!fs::exists(request.install / "data/games"));
    // The same bytes in this launcher's own unpacker folder (put there by hand, or by an earlier import): found,
    // but a name in that folder is not the release's trust, and the old approval names another path.
    put(f.new_root / "unpacker/orbis-unpkg.exe", get(legacy));
    request.unpacker.clear();
    options.trusted_unpacker = legacy_consent;
    const auto folder = show23::run_setup(request, options);
    CHECK(finding(folder) == "unpack.consent");
    // The program it asks about is the copy in this launcher's folder, not the old tree's.
    std::string asked;
    for (const auto& stage : folder.stages)
        for (const auto& item : stage.findings)
            if (item.id == "unpack.consent") asked = std::get<std::string>(item.values.at("path"));
    std::error_code same_error;
    CHECK(fs::equivalent(utils::string::utf8_to_path(asked), f.new_root / "unpacker/orbis-unpkg.exe", same_error));
    CHECK(!fs::exists(request.install / "data/games") && remembered.empty());

    // A program the release ships (its digest recorded by the launcher) runs from that folder without a prompt.
    options.shipped_unpackers = {legacy_digest};
    options.trusted_unpacker.clear();
    const auto shipped = show23::run_setup(request, options);
    CHECK(shipped.finished() && remembered.empty());
    CHECK(show23::inspect_game(request.install).state == show23::record_state::ready);
}

TEST(migration_refuses_an_install_still_on_the_0_1_engine_and_changes_nothing)
{
    fixture f("old-engine");
    f.old_engine();
    const auto install = tree(f.install);
    const auto old = tree(f.root / "Old Launcher");
    const auto report = f.run();
    CHECK(report.problem == "oldRuntime" && report.detail == "0.1.0");
    CHECK(report.install == f.install && report.source == f.old_root && report.runtime == "0.1.0");
    // Not adopted and not repaired: nothing written anywhere.
    CHECK(tree(f.install) == install && tree(f.root / "Old Launcher") == old);
    CHECK(f.settings.empty() && f.channel_writes == 0u && !fs::exists(f.new_root));
    const auto checked = migration::check_source(f.old_root, launcher_version);
    CHECK(checked.problem == "oldRuntime" && checked.install == f.install);
    rapidjson::Document parsed;
    CHECK(!parsed.Parse(migration::to_json(report)).HasParseError() && parsed["problem"] == "oldRuntime" &&
          parsed["source"] == utils::string::path_to_utf8(f.old_root) && parsed["install"] == utils::string::path_to_utf8(f.install));

    // A 0.2 release folder whose engine part still lists the emulator and not the native engine is one too.
    fixture g("old-layout");
    fs::remove_all(g.install / "runtime");
    fs::remove_all(g.install / "manifests/0.2.8");
    g.write_runtime("0.2.8", {"shadPS4.exe"});
    CHECK(g.run().problem == "oldRuntime");
    // A 0.2 runtime that is only damaged is not called old: it is the verification that fails.
    fixture h("not-old");
    fs::remove(h.install / "runtime/0.2.8/emulator/bb-probe.exe");
    CHECK(h.run().problem == "runtimeVerify");
}

TEST(migration_check_source_reads_without_hashing)
{
    fixture f("check");
    CHECK(migration::check_source(f.old_root, launcher_version).problem.empty());
    CHECK(migration::check_source(f.root / "nothing", launcher_version).problem == "source");

    // The same size, other bytes: only the import's SHA-256 check finds it.
    put(f.install / "runtime/0.2.8/server/olserver.py", std::string(get(f.install / "runtime/0.2.8/server/olserver.py").size(), 'x'));
    CHECK(migration::check_source(f.old_root, launcher_version).problem.empty());
    CHECK(f.run().problem == "runtimeVerify");

    // A gutted install (files removed) is found before Import.
    fs::remove(f.install / "runtime/0.2.8/emulator/bb-probe.exe");
    const auto gutted = migration::check_source(f.old_root, launcher_version);
    CHECK(gutted.problem == "runtimeVerify" && gutted.detail.find("bb-probe.exe") != std::string::npos);
    CHECK(gutted.install == f.install);
    CHECK(f.settings.empty() && !fs::exists(f.new_root));
}

TEST(migration_prefers_a_show23_pc_whose_install_can_be_imported)
{
    // The owner's case: a stale non-portable profile (in %LOCALAPPDATA%, here a test folder) naming an old
    // 0.1 test install, and the portable show23-pc he plays from.
    fixture good("good");
    fixture stale("stale");
    stale.old_engine();
    const auto local = good.root / "LocalAppData";
    good.write_properties({{"show23-install", utils::string::path_to_utf8(stale.install)}, {"show23-player-name", "Stale"}},
                          local / "show23-pc");
    const auto beside_launcher = good.top / "show-pc"; // the new launcher extracted beside the good tree

    // Only the stale profile is found: it is shown with the folder, the install and its problem.
    const auto alone = migration::source_candidates(good.new_root, good.new_root, "show23-pc", local, launcher_version);
    CHECK(alone.size() == 1u);
    CHECK(alone[0].root == local / "show23-pc" && alone[0].origin == "local" && alone[0].install == stale.install);
    CHECK(alone[0].problem == "oldRuntime" && alone[0].detail == "0.1.0");
    const auto shown = migration::pick_source(alone);
    CHECK(shown && shown->root == local / "show23-pc" && shown->problem == "oldRuntime");

    // The good one beside the launcher too: it is picked, and the stale one is still listed.
    const auto both = migration::source_candidates(good.new_root, beside_launcher, "show23-pc", local, launcher_version);
    CHECK(both.size() == 2u && both[0].origin == "portable" && both[1].origin == "local");
    const auto picked = migration::pick_source(both);
    CHECK(picked && picked->root == good.old_root && picked->origin == "portable" && picked->install == good.install);
    CHECK(picked->problem.empty());

    // Whatever the order: migrate-from.txt naming the stale profile does not win over a good one.
    put(good.new_root / "user/migrate-from.txt", utils::string::path_to_utf8(local / "show23-pc") + "\n");
    const auto requested = migration::find_source(good.new_root, beside_launcher, "show23-pc", local, launcher_version);
    CHECK(requested && requested->root == good.old_root && requested->origin == "portable");
    fs::remove(good.new_root / "user/migrate-from.txt");

    // The stale one beside the launcher, the good one in %LOCALAPPDATA%: the good one.
    fixture flipped("flipped");
    flipped.old_engine();
    const auto other_local = flipped.root / "LocalAppData";
    flipped.write_properties({{"show23-install", utils::string::path_to_utf8(good.install)}}, other_local / "show23-pc");
    const auto local_pick = migration::find_source(flipped.new_root, flipped.top / "show-pc", "show23-pc", other_local,
                                                   launcher_version);
    CHECK(local_pick && local_pick->origin == "local" && local_pick->install == good.install && local_pick->problem.empty());

    // None can be imported: the one that came closest is shown, not the first.
    flipped.write_properties({{"show23-player-name", "No Install"}});
    fixture stale2("stale2");
    stale2.old_engine();
    flipped.write_properties({{"show23-install", utils::string::path_to_utf8(stale2.install)}}, other_local / "show23-pc");
    const auto none = migration::source_candidates(flipped.new_root, flipped.top / "show-pc", "show23-pc", other_local,
                                                   launcher_version);
    CHECK(none.size() == 2u && none[0].problem == "noInstall" && none[1].problem == "oldRuntime");
    const auto closest = migration::pick_source(none);
    CHECK(closest && closest->origin == "local" && closest->problem == "oldRuntime");

    // The good tree, chosen by folder (Choose folder), imports; its install and the stale ones are unchanged.
    const auto good_install = tree(good.install);
    const auto stale_install = tree(stale.install);
    const auto report = good.run({}, *migration::data_root(good.top));
    CHECK(report.problem.empty() && report.source == good.old_root && report.install == good.install);
    CHECK(good.settings["show23-install"] == utils::string::path_to_utf8(good.install));
    CHECK(tree(good.install) == good_install && tree(stale.install) == stale_install);
    CHECK(migration::pick_source({}) == std::nullopt);
}
