#include "std_include.hpp"
#include "import.hpp"

#include <brand.hpp>
#include <versions/records.hpp>
#include "show23/game_record.hpp"
#include "games/game.hpp"
#include "show23/input_paths.hpp"
#include "show23/player_name.hpp"
#include "show23/resolution.hpp"
#include "show23/setup.hpp"
#include "updater/part_store.hpp"

#include <utils/property_keys.hpp>
#include <utils/string.hpp>
#include <utils/test_instance.hpp>

#include <rapidjson/writer.h>

#include <Windows.h>

#include <map>

namespace migration
{
    namespace
    {
        constexpr std::size_t properties_limit = 4 * 1024 * 1024;

        std::string utf8(const fs::path& path) { return utils::string::path_to_utf8(path); }

        bool same_folder(const fs::path& a, const fs::path& b)
        {
            std::error_code error;
            const auto equal = fs::equivalent(a, b, error);
            return !error && equal;
        }

        bool is_file(const fs::path& path)
        {
            std::error_code error;
            return fs::is_regular_file(fs::symlink_status(path, error)) && !error;
        }

        bool has_properties(const fs::path& root)
        {
            return versions::plain_path(root) && is_file(root / "user" / "properties.json");
        }

        std::string now_utc()
        {
            SYSTEMTIME now{};
            GetSystemTime(&now);
            return std::format("{:04}-{:02}-{:02}T{:02}:{:02}:{:02}Z", now.wYear, now.wMonth, now.wDay,
                               now.wHour, now.wMinute, now.wSecond);
        }

        // The string members of the old properties.json, by name.
        std::optional<std::map<std::string, std::string>> read_properties(const fs::path& root)
        {
            const auto bytes = versions::read_record(root / "user" / "properties.json", properties_limit);
            if (bytes.empty()) return std::nullopt;
            rapidjson::Document document;
            if (document.Parse(bytes.data(), bytes.size()).HasParseError() || !document.IsObject()) return std::nullopt;
            std::map<std::string, std::string> values;
            for (auto member = document.MemberBegin(); member != document.MemberEnd(); ++member)
                if (member->name.IsString() && member->value.IsString())
                    values[{member->name.GetString(), member->name.GetStringLength()}] =
                        {member->value.GetString(), member->value.GetStringLength()};
            return values;
        }

        // Copied: ordinary settings only, each by name, when this launcher knows the value. The show23-pc
        // launcher (0.1 to 0.2.8) keeps show23-install, show23-player-name, show23-resolution,
        // show23-fullscreen, show23-cards-offered, show23-unpacker and show23-unpacker-consent; the last two
        // choose and approve a program to run and are never copied: an old tree is not trusted to say what
        // runs here (Setup asks again for its path and SHA-256). Not copied either: any other key (release
        // caches, shortcut flags, window placement, the channel key; the channel is handled on its own).
        // Returns whether the key is one to copy; `valid` says whether its value is one this launcher takes.
        bool copied_key(const std::string& name, const std::string& value, bool& valid)
        {
            const auto one_of = [&](std::initializer_list<std::string_view> values)
            {
                return std::ranges::find(values, std::string_view(value)) != values.end();
            };
            valid = true;
            if (name == property_keys::INSTALL || name == property_keys::PLAYER_NAME) return true;
            if (name == property_keys::RESOLUTION) valid = show23::find_resolution(value) != nullptr;
            else if (name == property_keys::FULLSCREEN || name == property_keys::OFFLINE_MODE) valid = one_of({"true", "false"});
            else if (name == property_keys::CARDS_OFFERED) valid = one_of({"true", "false"});
            else if (name == property_keys::LANGUAGE) valid = one_of({"en", "fr", "es", "ru"});
            else return false;
            return true;
        }

        // Keys the old launcher keeps that are left out on purpose: listed as skipped in the report.
        bool refused_key(const std::string& name)
        {
            return name == property_keys::UNPACKER || name == property_keys::UNPACKER_CONSENT;
        }

        std::string old_channel(const fs::path& root, const std::map<std::string, std::string>& properties)
        {
            // The bootstrap's record in the portable tree; a non-portable data root has none, and the
            // launcher-update-channel key is what that launcher used then.
            const auto record = versions::read_record(root / "versions" / "channel.txt", 64);
            for (const auto* name : {"stable", "beta"})
                if (record == std::string(old_record_prefix) + " channel 1\n" + name + "\n") return name;
            const auto saved = properties.find(old_channel_key);
            if (saved != properties.end() && (saved->second == "stable" || saved->second == "beta")) return saved->second;
            return {};
        }

        const char* game_state(const show23::record_state state)
        {
            return state == show23::record_state::absent ? "absent" : "invalid";
        }

        // How far a source got before it was refused: the one that came closest is the one shown.
        int progress(const std::string& problem)
        {
            constexpr const char* order[] = {"source", "properties", "noInstall", "installNotReady", "runtime",
                                             "oldRuntime", "runtimeVerify"};
            if (problem.empty()) return static_cast<int>(std::size(order));
            for (std::size_t i = 0; i < std::size(order); ++i)
                if (problem == order[i]) return static_cast<int>(i);
            return -1;
        }

        // The engine of an install that show23-pc 0.1 set up (the emulator layout): its release, or its
        // engine manifest's version, is below the first native runtime, or the engine part lists the
        // emulator and not the native engine. Empty when it is not one.
        std::string old_engine(const parts::installed_runtime& runtime)
        {
            const auto release = utf8(runtime.root.filename());
            const auto& engine = runtime.manifests[parts::index(parts::id::emulator)];
            if (engine && parts::is_version(engine->version) && release_channel::compare(engine->version, first_native_runtime) < 0)
                return engine->version;
            if (parts::is_version(release) && release_channel::compare(release, first_native_runtime) < 0) return release;
            if (!engine) return {};
            const auto lists = [&](const std::string_view path)
            {
                return std::ranges::any_of(engine->files, [&](const auto& file) { return file.path == path; });
            };
            if (lists("shadPS4.exe") && !lists(brand::engine_executable)) return engine->version;
            return {};
        }

        // verify_play_runtime without the SHA-256: the layout, the server floor, compatibility, and every
        // listed file there at its listed size. Empty when all of that holds.
        std::string quick_verify(const parts::installed_runtime& runtime, const std::string_view launcher_version,
                                 std::string_view script = "olserver.py")
        {
            auto message = parts::play_layout_error(runtime, script);
            if (!message.empty()) return message;
            message = parts::server_state_error(runtime.root.parent_path().parent_path(),
                                                runtime.manifests[parts::index(parts::id::server)]->version);
            if (!message.empty()) return message;
            message = parts::compatibility_error(runtime.manifests, launcher_version);
            if (!message.empty()) return message;
            std::size_t checked{}, failed{};
            std::string first;
            for (const auto part : parts::all)
            {
                if (part == parts::id::launcher) continue;
                const auto& item = runtime.manifests[parts::index(part)];
                if (!item) return "A runtime manifest is missing.";
                const auto folder = parts::component_folder(runtime, part);
                for (const auto& file : item->files)
                {
                    ++checked;
                    const auto input = show23::input_paths::inspect(folder / file.path);
                    if (input.present && !input.directory && input.error == show23::input_paths::path_error::none &&
                        input.length == file.size) continue;
                    if (first.empty()) first = std::format("{} / {}", parts::display_name(part), file.path);
                    ++failed;
                }
            }
            if (!failed) return {};
            return std::format("{} of {} runtime files failed verification (first: {}).", failed, checked, first);
        }

        struct source_contents
        {
            std::map<std::string, std::string> properties;
            fs::path install;
            parts::installed_runtime runtime;
        };

        // The old tree's settings, its install and the install's runtime, read up to the runtime's
        // records (nothing hashed). On a refusal `result` says why and nullopt is returned.
        std::optional<source_contents> read_source(const fs::path& source, report& result)
        {
            const auto refuse = [&](const char* problem, std::string detail = {}) -> std::optional<source_contents>
            {
                result.problem = problem;
                result.detail = std::move(detail);
                return std::nullopt;
            };
            if (!source.is_absolute() || !has_properties(source)) return refuse("source");
            auto properties = read_properties(source);
            if (!properties) return refuse("properties");
            const auto saved_install = properties->find(property_keys::INSTALL);
            if (saved_install == properties->end()) return refuse("noInstall");
            const auto install = utils::string::utf8_to_path(saved_install->second);
            result.install = install;
            if (!show23::is_local_path(install)) return refuse("noInstall");

            // Adoption: set up, with a runtime that reads and verifies as Verify Files checks it. Nothing is
            // repaired here; Home offers Repair later if the player wants it. An install still on the 0.1
            // engine is not adopted: show23-pc updates it.
            const auto game = show23::inspect_game(install);
            if (game.state != show23::record_state::ready) return refuse("installNotReady", game_state(game.state));
            auto runtime = parts::read_runtime(install);
            if (runtime.root.empty()) return refuse("runtime", runtime.error.empty() ? "No active runtime." : runtime.error);
            result.runtime = utf8(runtime.root.filename());
            if (const auto old = old_engine(runtime); !old.empty()) return refuse("oldRuntime", old);
            if (!runtime.error.empty()) return refuse("runtime", runtime.error);
            return source_contents{std::move(*properties), install, std::move(runtime)};
        }
    }

    std::string root_stamp(fs::path root)
    {
        root.make_preferred();
        if (root.native().starts_with(L"\\\\?\\")) root = root.native().substr(4);
        if (!show23::is_local_path(root)) return {};
        show23::input_paths::handle folder(CreateFileW(show23::input_paths::extended(root).c_str(), 0,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
        BY_HANDLE_FILE_INFORMATION info{};
        if (!folder || !GetFileInformationByHandle(folder.get(), &info)) return {};
        return std::format("{}\n{}:{}:{}", utf8(root), info.dwVolumeSerialNumber, info.nFileIndexHigh, info.nFileIndexLow);
    }

    fs::path moved_from(const std::string& saved, const std::string& current)
    {
        const auto a = saved.find('\n'), b = current.find('\n');
        if (a == saved.npos || b == current.npos) return {};
        const auto old = utils::string::utf8_to_path(saved.substr(0, a));
        const auto now = utils::string::utf8_to_path(current.substr(0, b));
        const auto same = [](const fs::path& x, const fs::path& y)
        {
            return show23::input_paths::contains(x, y) && show23::input_paths::contains(y, x);
        };
        if (!show23::is_local_path(old) || same(old, now) || same_folder(old, now)) return {};
        // A drive letter can disappear. Only treat the same directory with the same suffix as a relabel.
        if (saved.substr(a) == current.substr(b) && same(old.relative_path(), now.relative_path())) return {};
        return old.parent_path();
    }

    bool outside_launcher(const fs::path& launcher, const fs::path& install)
    {
        if (launcher.empty() || install.empty() || show23::input_paths::contains(launcher, install)) return false;
        for (auto parent = install; parent.has_relative_path(); parent = parent.parent_path())
            if (same_folder(parent, launcher)) return false;
        return true;
    }

    std::string moved_install(const fs::path& old, const fs::path& current, const fs::path& install)
    {
        const auto folder = show23::move_path(install);
        if (old.empty() || folder.empty() || show23::input_paths::contains(current, folder)) return {};
        fs::path suffix;
        for (auto parent = folder; parent.has_relative_path(); parent = parent.parent_path())
        {
            if (same_folder(parent, current)) return {};
            // Up to the old launcher's own place: what lies below it is looked for at the same place in the new one.
            if ((show23::input_paths::contains(old, parent) && show23::input_paths::contains(parent, old)) || same_folder(parent, old))
                return utf8(install) + "\n" + utf8(current / suffix);
            suffix = suffix.empty() ? parent.filename() : parent.filename() / suffix;
        }
        return utf8(install) + "\n";
    }

    install_choice::result install_choice::apply(const games::game_descriptor& game,
                                                 const std::function<bool()>& cancel) const
    {
        if (!package) return result::ok;
        namespace paths = show23::input_paths;
        const auto parent = paths::inspect(package->base.path.parent_path());
        if (!parent.directory || parent.error != paths::path_error::none) return result::invalid;
        const bool verified = show23::verify_package_copy(*package, game, cancel);
        if (cancel && cancel()) return result::busy;
        if (!verified) return result::invalid;
        if (record.empty()) return result::ok;

        // Keep the state just before this move. A retry can reuse an identical backup.
        const auto backup = record.filename().wstring() + L".before-move";
        const auto unchanged = [&](const paths::location& file)
        {
            if (file.error != paths::path_error::none || file.directory || file.links != 1 ||
                file.length != original.size()) return false;
            std::string bytes(original.size(), '\0');
            return paths::read_at(file.pins.back().get(), 0, bytes) && bytes == original;
        };
        {
            const auto current = paths::inspect(record, false, true);
            if (!unchanged(current)) return result::invalid;
            bool reuse;
            {
                const auto saved = paths::inspect(parent.path / backup, true, true);
                if (saved.error != paths::path_error::none || saved.directory || saved.links > 1) return result::busy;
                reuse = saved.present && unchanged(saved);
            }
            if (cancel && cancel()) return result::busy;
            if (!reuse && !paths::atomically_write(parent, backup, original)) return result::busy;
        }
        return paths::atomically_write(parent, record.filename(),
            show23::encode_game(*package, game)) ? result::ok : result::busy;
    }

    std::optional<install_choice> complete_install(const fs::path& install, const games::game_descriptor& game,
                                                   std::string_view version, const fs::path& old_folder)
    {
        if (!show23::is_local_path(install)) return std::nullopt;
        const auto previous = show23::move_path(old_folder);
        const auto current = game.inspect(install);
        if (!current.record && (!game.setup_packages || !show23::is_local_path(previous))) return std::nullopt;
        const auto runtime = parts::read_runtime(install);
        if (runtime.root.empty() || !runtime.error.empty()) return std::nullopt;
        const auto layout = parts::runtime_layout(runtime, game);
        const auto& profile = runtime.manifests[parts::index(parts::id::profile)];
        if (!layout || !profile || profile->international_classic != layout->files.international_classic ||
            !parts::lists_server_files(runtime, layout->files) || !quick_verify(runtime, version, layout->script).empty())
            return std::nullopt;

        // An unpacked source can be offline. An installed copy must be complete here,
        // including on a retry after game.json was replaced but settings were not saved.
        if (current.record && (!current.record->installed || !game.setup_packages)) return install_choice{};
        const auto record = show23::game_directory(install, game) / game.record_file;
        if (!current.record && (show23::input_paths::contains(previous, install) || same_folder(previous, install) ||
            same_folder(show23::game_directory(previous, game), record.parent_path()) ||
            !show23::input_paths::replaceable(record))) return std::nullopt;
        std::string original;
        auto copy = show23::package_copy(install, current.record ? install : previous, game, original);
        if (!copy) return std::nullopt;
        return install_choice{current.record ? fs::path{} : record, std::move(copy), std::move(original)};
    }

    bool old_launcher_running(const std::vector<std::string>& names)
    {
        std::vector<std::string> probed = names;
        if (probed.empty())
            for (const auto* name : old_mutexes) probed.push_back(utils::test_instance::object_name(name));
        for (const auto& name : probed)
        {
            if (const auto handle = OpenMutexA(SYNCHRONIZE, FALSE, name.c_str()))
            {
                CloseHandle(handle);
                return true;
            }
        }
        return false;
    }

    std::optional<fs::path> data_root(const fs::path& picked)
    {
        if (!picked.is_absolute()) return std::nullopt;
        const auto folder = picked.lexically_normal();
        if (has_properties(folder)) return folder;
        if (has_properties(folder / old_root_name)) return folder / old_root_name;
        return std::nullopt;
    }

    std::optional<fs::path> read_request(const fs::path& root)
    {
        auto text = versions::read_record(root / "user" / request_file, 64 * 1024);
        if (text.starts_with("\xEF\xBB\xBF")) text.erase(0, 3);
        const auto end = text.find_first_of("\r\n");
        if (end != std::string::npos) text.resize(end);
        while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.pop_back();
        if (text.empty()) return std::nullopt;
        auto path = utils::string::utf8_to_path(text);
        if (!path.is_absolute()) return std::nullopt;
        return path.lexically_normal();
    }

    bool imported(const fs::path& root)
    {
        return is_file(root / "user" / done_file);
    }

    report check_source(const fs::path& source, const std::string_view launcher_version)
    {
        report result;
        result.dry_run = true;
        result.source = source;
        const auto contents = read_source(source, result);
        if (!contents) return result;
        if (auto message = quick_verify(contents->runtime, launcher_version); !message.empty())
        {
            result.problem = "runtimeVerify";
            result.detail = std::move(message);
        }
        return result;
    }

    std::vector<source_choice> source_candidates(const fs::path& root, const fs::path& portable_root,
                                                 const std::string& portable_name, const std::optional<fs::path>& local_base,
                                                 const std::string_view launcher_version)
    {
        std::vector<source_choice> found;
        const auto add = [&](const fs::path& folder, const char* origin)
        {
            for (const auto& known : found)
                if (known.root == folder || same_folder(known.root, folder)) return;
            const auto checked = check_source(folder, launcher_version);
            found.push_back({folder, origin, checked.install, checked.problem, checked.detail});
        };
        if (const auto requested = read_request(root)) add(*requested, "request");
        const auto beside = portable_root.parent_path() / utils::string::utf8_to_path(portable_name);
        if (!portable_root.parent_path().empty() && has_properties(beside)) add(beside, "portable");
        if (local_base && !local_base->empty() && has_properties(*local_base / old_root_name))
            add(*local_base / old_root_name, "local");
        return found;
    }

    std::optional<source_choice> pick_source(const std::vector<source_choice>& candidates)
    {
        const source_choice* best{};
        for (const auto& candidate : candidates)
        {
            if (candidate.problem.empty()) return candidate;
            if (!best || progress(candidate.problem) > progress(best->problem)) best = &candidate;
        }
        return best ? std::optional(*best) : std::nullopt;
    }

    std::optional<source_choice> find_source(const fs::path& root, const fs::path& portable_root,
                                             const std::string& portable_name, const std::optional<fs::path>& local_base,
                                             const std::string_view launcher_version)
    {
        return pick_source(source_candidates(root, portable_root, portable_name, local_base, launcher_version));
    }

    report run(const fs::path& source, const target& into, const options& how)
    {
        report result;
        result.dry_run = how.dry_run;
        result.source = source;
        const auto refuse = [&](const char* problem, std::string detail = {})
        {
            result.problem = problem;
            result.detail = std::move(detail);
            return result;
        };

        std::vector<std::string> guard = how.guard;
        if (old_launcher_running(guard)) return refuse("oldLauncher");
        if (!source.is_absolute() || !has_properties(source)) return refuse("source");
        if (!into.root.empty() && same_folder(source, into.root)) return refuse("sameRoot");

        const auto contents = read_source(source, result);
        if (!contents) return result;
        const auto& properties = contents->properties;
        const auto& install = contents->install;
        const auto saved_install = properties.find(property_keys::INSTALL);
        if (parts::runtime_in_use(install)) return refuse("runtimeInUse");
        std::string verification;
        if (!parts::verify_play_runtime(contents->runtime, how.launcher_version, verification))
            return refuse("runtimeVerify", verification);

        if (into.load && !how.replace_install)
        {
            const auto current = into.load(property_keys::INSTALL);
            if (current && *current != saved_install->second)
            {
                const auto path = utils::string::utf8_to_path(*current);
                if (show23::is_local_path(path) && !same_folder(path, install) &&
                    show23::inspect_game(path).state == show23::record_state::ready)
                    return refuse("otherInstall", *current);
            }
        }

        // The plan: what differs from this launcher's data now.
        std::vector<std::pair<std::string, std::string>> writes;
        for (const auto& [name, value] : properties)
        {
            bool valid{};
            if (!copied_key(name, value, valid))
            {
                if (refused_key(name)) result.keys.push_back({name, "skipped"});
                continue;
            }
            if (!valid)
            {
                result.keys.push_back({name, "skipped"});
                continue;
            }
            const auto player = name == property_keys::PLAYER_NAME
                ? std::optional{show23::resolve_player_name(value)} : std::nullopt;
            const auto& imported = player ? player->name : value;
            const bool same = into.load && into.load(name) == imported;
            result.keys.push_back({name, same ? "same" : how.dry_run ? "copy" : "copied"});
            if (same) continue;
            if (player)
            {
                const auto notice = into.load ? into.load(property_keys::PLAYER_NAME_REPLACED).value_or("") : "";
                if (notice != player->replaced) writes.emplace_back(property_keys::PLAYER_NAME_REPLACED, player->replaced);
            }
            writes.emplace_back(name, imported);
        }
        // The install last: the tile moves to it only after everything else landed.
        std::ranges::stable_partition(writes, [](const auto& entry) { return entry.first != property_keys::INSTALL; });

        const auto channel = old_channel(source, properties);
        result.channel.name = channel;
        const auto channel_same = !channel.empty() && into.channel && into.channel() == channel;
        result.channel.action = channel.empty() ? "none" : channel_same ? "same" : how.dry_run ? "copy" : "copied";

        // The old unpacker\ folder is not copied: programs to run come from the player, with consent, not
        // from an old tree.
        result.changed = !writes.empty() || result.channel.action == "copied" || result.channel.action == "copy";
        result.time = how.time.empty() ? now_utc() : how.time;
        if (how.dry_run) return result;

        for (const auto& [name, value] : writes)
            if (!into.store || !into.store(name, value)) return refuse("write", name);
        if (result.channel.action == "copied" && (!into.set_channel || !into.set_channel(channel)))
            result.channel.action = "kept";

        const auto done = into.root / "user" / done_file;
        if (result.changed || !is_file(done))
        {
            std::error_code error;
            fs::create_directories(done.parent_path(), error);
            if (error || !versions::write_record(done, encode_done(result))) return refuse("write", done_file);
            result.recorded = true;
        }
        return result;
    }

    std::string encode_done(const report& value)
    {
        std::string text = LAUNCHER_BRAND_RECORD_PREFIX " migrated 1\n";
        text += "time " + value.time + "\n";
        text += "source " + utf8(value.source) + "\n";
        text += "install " + utf8(value.install) + "\n";
        text += "runtime " + value.runtime + "\n";
        for (const auto& key : value.keys)
            if (key.action != "skipped") text += "key " + key.name + "\n";
        if (!value.channel.name.empty()) text += "channel " + value.channel.name + "\n";
        return text;
    }

    std::string to_json(const report& value)
    {
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> json(buffer);
        const auto text = [&](const std::string& string)
        {
            json.String(string.data(), static_cast<rapidjson::SizeType>(string.size()));
        };
        const auto items = [&](const char* name, const std::vector<item>& rows)
        {
            json.Key(name);
            json.StartArray();
            for (const auto& row : rows)
            {
                json.StartObject();
                json.Key("name");
                text(row.name);
                json.Key("action");
                text(row.action);
                json.EndObject();
            }
            json.EndArray();
        };
        json.StartObject();
        json.Key("imported");
        json.Bool(value.problem.empty() && !value.dry_run);
        json.Key("ready");
        json.Bool(value.problem.empty());
        json.Key("dryRun");
        json.Bool(value.dry_run);
        json.Key("problem");
        text(value.problem);
        json.Key("detail");
        text(value.detail);
        json.Key("source");
        text(utf8(value.source));
        json.Key("install");
        text(utf8(value.install));
        json.Key("runtime");
        text(value.runtime);
        items("keys", value.keys);
        json.Key("channel");
        json.StartObject();
        json.Key("name");
        text(value.channel.name);
        json.Key("action");
        text(value.channel.action);
        json.EndObject();
        json.Key("changed");
        json.Bool(value.changed);
        json.Key("recorded");
        json.Bool(value.recorded);
        json.Key("time");
        text(value.time);
        json.EndObject();
        return {buffer.GetString(), buffer.GetSize()};
    }
}
