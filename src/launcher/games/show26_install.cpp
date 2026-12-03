#include "std_include.hpp"
#include "show26_install.hpp"
#include "show23/input_paths.hpp"
#include "updater/show26_sets.hpp"

#include <array>
#include <map>
#include <rapidjson/writer.h>
#include <set>
#include <utils/finally.hpp>
#include <utils/string.hpp>
#include <versions/records.hpp>

namespace show26_install
{
    namespace
    {
        namespace paths = show23::input_paths;
        using utils::string::path_to_utf8;
        using utils::string::utf8_to_path;
        constexpr auto journal = "launcher-selection.json";

        rapidjson::Document record(const fs::path& path, const std::uint64_t max = 64 * 1024)
        {
            const auto bytes = versions::read_record(path, max);
            rapidjson::Document doc;
            doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(bytes.data(), bytes.size());
            if (!doc.IsObject() || doc.HasParseError())
            {
                doc.SetNull();
                return doc;
            }
            std::set<std::string_view> keys;
            for (auto member = doc.MemberBegin(); member != doc.MemberEnd(); ++member)
            {
                if (keys.emplace(member->name.GetString(), member->name.GetStringLength()).second) continue;
                doc.SetNull();
                break;
            }
            return doc;
        }

        const rapidjson::Value& get(const rapidjson::Value& object, const char* name)
        {
            static const rapidjson::Value absent;
            if (!object.IsObject()) return absent;
            const auto found = object.FindMember(name);
            return found != object.MemberEnd() ? found->value : absent;
        }

        std::string_view text(const rapidjson::Value& object, const char* name)
        {
            const auto& value = get(object, name);
            return value.IsString() ? std::string_view(value.GetString(), value.GetStringLength()) : std::string_view{};
        }

        bool digest(const std::string_view hash)
        {
            return hash.size() == 64 && hash.find_first_not_of("0123456789abcdef") == hash.npos;
        }

        bool schema_one(const rapidjson::Value& document)
        {
            const auto& schema = get(document, "schema");
            return schema.IsUint() && schema.GetUint() == 1;
        }

        bool same_path(const fs::path& first, const fs::path& second)
        {
            // Resolve aliases in existing components even if the import cache is not created yet.
            const auto a = paths::inspect(first, true);
            const auto b = paths::inspect(second, true);
            return a.error == paths::path_error::none && b.error == paths::path_error::none &&
                paths::contains(a.path, b.path) && paths::contains(b.path, a.path);
        }

        bool read_slot(const rapidjson::Value& value, slot& out)
        {
            if (value.IsNull()) return true;
            const auto version = text(value, "version"), fingerprint = text(value, "fingerprint"),
                input = text(value, "input_key");
            if (!versions::valid_version(version) || !digest(fingerprint) || !digest(input)) return false;
            out = {std::string(version), std::string(fingerprint), std::string(input)};
            return true;
        }

        bool date_time(std::string_view value)
        {
            // The package writes UTC RFC 3339, using Z or an explicit zero offset.
            if (value.ends_with('Z')) value.remove_suffix(1);
            else if (value.ends_with("+00:00")) value.remove_suffix(6);
            else return false;
            if (value.size() < 19 || value[4] != '-' || value[7] != '-' || value[10] != 'T' ||
                value[13] != ':' || value[16] != ':') return false;
            const auto number = [](std::string_view field)
            {
                unsigned value{};
                for (const auto c : field)
                {
                    if (c < '0' || c > '9') return 10000u;
                    value = 10 * value + static_cast<unsigned>(c - '0');
                }
                return value;
            };
            const auto year = number(value.substr(0, 4));
            const std::chrono::year_month_day day(std::chrono::year(static_cast<int>(year)),
                std::chrono::month(number(value.substr(5, 2))), std::chrono::day(number(value.substr(8, 2))));
            if (!year || year > 9999 || !day.ok() || number(value.substr(11, 2)) > 23 ||
                number(value.substr(14, 2)) > 59 || number(value.substr(17, 2)) > 60) return false;
            if (value.size() == 19) return true;
            return value.size() > 20 && value[19] == '.' &&
                value.substr(20).find_first_not_of("0123456789") == value.npos;
        }

        class install_lock
        {
        public:
            install_lock(const fs::path& directory, const wchar_t* name, bool allow_create = false)
                : parent_(paths::inspect(directory))
            {
                if (parent_.error != paths::path_error::none || !parent_.directory) return;
                file_ = paths::handle(CreateFileW(paths::extended(parent_.path / name).c_str(),
                    GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                    allow_create ? OPEN_ALWAYS : OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
                BY_HANDLE_FILE_INFORMATION info{};
                if (!file_ || !GetFileInformationByHandle(file_.get(), &info) || info.nNumberOfLinks != 1 ||
                    (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) return;
                OVERLAPPED offset{};
                locked_ = LockFileEx(file_.get(), LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &offset);
            }
            explicit operator bool() const { return locked_; }
        private:
            paths::location parent_;
            paths::handle file_;
            bool locked_{};
        };

        bool known_junction(const fs::path& path)
        {
            WIN32_FIND_DATAW data{};
            const auto find = FindFirstFileW(paths::extended(path).c_str(), &data);
            if (find == INVALID_HANDLE_VALUE) return false;
            FindClose(find);
            return data.dwReserved0 == IO_REPARSE_TAG_MOUNT_POINT;
        }

        // Remove junction entries themselves without walking the supplied dump paths.
        bool remove_tree(const fs::path& path)
        {
            const auto extended = paths::extended(path);
            const auto attrs = GetFileAttributesW(extended.c_str());
            if (attrs == INVALID_FILE_ATTRIBUTES) return false;
            if (attrs & FILE_ATTRIBUTE_REPARSE_POINT)
                return (attrs & FILE_ATTRIBUTE_DIRECTORY) && known_junction(path) && RemoveDirectoryW(extended.c_str());
            if (!(attrs & FILE_ATTRIBUTE_DIRECTORY)) return DeleteFileW(extended.c_str()) != 0;
            {
                const auto folder = paths::inspect(path);
                if (!folder.directory || folder.error != paths::path_error::none) return false;
                std::error_code error;
                for (fs::directory_iterator it(extended, error), end; !error && it != end; it.increment(error))
                    if (!remove_tree(path / it->path().filename())) return false;
                if (error) return false;
            }
            return RemoveDirectoryW(extended.c_str()) != 0;
        }

        using save_inventory = std::map<std::string, std::string>;

        std::optional<save_inventory> legacy_saves(const fs::path& run, const rapidjson::Value& stamp)
        {
            constexpr std::array save_folders{"_sd", "_sd_mem", "_sd_backup", "_trophy", "data", "user", "download0"};
            constexpr std::array transient_downloads{"ui_download", "player_default_rosters.zip",
                "player_live_rosters.zip", "texture_cache.xml", "debug"};
            constexpr std::array generated{"app0", "_pipelinecache", "card-art", "logs", ".play26.lock",
                "preview26.json", "carry-over.json"};
            const auto& files = get(stamp, "files");
            if (!files.IsObject()) return {};
            std::set<std::string> generated_folders;
            for (auto file = files.MemberBegin(); file != files.MemberEnd(); ++file)
            {
                const std::string_view name(file->name.GetString(), file->name.GetStringLength());
                const auto slash = name.find('/');
                if (slash != name.npos) generated_folders.insert(utils::string::to_lower(std::string(name.substr(0, slash))));
            }
            save_inventory saves;
            std::error_code error;
            for (fs::directory_iterator it(run, error), end; !error && it != end; it.increment(error))
            {
                const auto name = path_to_utf8(it->path().filename());
                const auto lower = utils::string::to_lower(name);
                const bool player_file = lower == "dd-state.json" || lower == "unlock-all-cards.json";
                const bool player_folder = std::ranges::find(save_folders, lower) != save_folders.end();
                if (!player_file && !player_folder)
                {
                    if (std::ranges::find(generated, lower) != generated.end() ||
                        generated_folders.contains(lower) || files.HasMember(name.c_str())) continue;
                    return {}; // Unknown top-level data or an interrupted save transaction.
                }
                const auto collect = [&](const fs::path& file)
                {
                    const auto item = paths::inspect(file, false, true);
                    if (item.error != paths::path_error::none || item.directory || item.links != 1) return false;
                    const auto digest = paths::sha256(item);
                    const auto relative = utils::string::convert(file.lexically_relative(run).generic_wstring());
                    return digest && saves.emplace(utils::string::to_lower(relative), *digest).second;
                };
                if (player_file)
                {
                    if (!collect(it->path())) return {};
                    continue;
                }
                const auto plain = paths::inspect(it->path());
                if (plain.error != paths::path_error::none || !plain.directory) return {};
                for (fs::recursive_directory_iterator entry(it->path(), error), stop; !error && entry != stop; entry.increment(error))
                {
                    const auto& path = entry->path();
                    const auto relative = utils::string::to_lower(utils::string::convert(path.lexically_relative(run).generic_wstring()));
                    const auto leaf = utils::string::to_lower(path_to_utf8(path.filename()));
                    if ((path.parent_path() == it->path() && lower == "download0" &&
                         std::ranges::find(transient_downloads, leaf) != transient_downloads.end()) ||
                        relative == "user/av_contents/content_tmp")
                    {
                        entry.disable_recursion_pending();
                        continue;
                    }
                    const auto attrs = GetFileAttributesW(paths::extended(path).c_str());
                    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) return {};
                    if (!(attrs & FILE_ATTRIBUTE_DIRECTORY) && !collect(path)) return {};
                }
                if (error) return {};
            }
            if (error) return {};
            return saves;
        }
    }

    void selection::confirm()
    {
        if (!trial) return;
        previous = current;
        if (current) previous_legacy = false;
        current = std::exchange(trial, {});
    }

    std::vector<std::string> selection::retained_versions() const
    {
        std::vector<std::string> keep;
        for (const auto* slot : {&current, &previous, &trial})
            if (*slot) keep.push_back(slot->version);
        return keep;
    }

    fs::path root(const fs::path& data) { return data / "data" / "games" / "show26"; }

    selection read(const fs::path& install)
    {
        selection result;
        const auto path = paths::inspect(install / journal, true);
        result.valid = path.error == paths::path_error::none;
        if (!result.valid || !path.present) return result;
        const auto doc = record(path.path);
        const auto dump = text(doc, "dump");
        const auto& legacy = get(doc, "previous_legacy");
        result.valid = schema_one(doc) && doc.MemberCount() == 6 && doc.HasMember("current") &&
            doc.HasMember("previous") && doc.HasMember("trial") && !dump.empty() && dump.find('\0') == dump.npos &&
            legacy.IsBool() && read_slot(get(doc, "current"), result.current) &&
            read_slot(get(doc, "previous"), result.previous) && read_slot(get(doc, "trial"), result.trial);
        if (result.valid)
        {
            result.dump = utf8_to_path(std::string(dump));
            result.previous_legacy = legacy.GetBool();
            result.valid = result.dump.is_absolute() && !(result.previous && result.previous_legacy);
        }
        return result;
    }

    bool write(const fs::path& install, const selection& state)
    {
        const auto dir = paths::ensure_directory(install);
        if (!dir.directory || dir.error != paths::path_error::none) return false;
        rapidjson::StringBuffer bytes;
        rapidjson::Writer<rapidjson::StringBuffer> writer(bytes);
        const auto string = [&](const std::string_view value)
        {
            writer.String(value.data(), static_cast<rapidjson::SizeType>(value.size()));
        };
        const auto slot = [&](const char* key, const show26_install::slot& value)
        {
            writer.Key(key);
            if (!value) { writer.Null(); return; }
            writer.StartObject();
            writer.Key("version");
            string(value.version);
            writer.Key("fingerprint");
            string(value.fingerprint);
            writer.Key("input_key");
            string(value.input_key);
            writer.EndObject();
        };
        writer.StartObject();
        writer.Key("schema");
        writer.Uint(1);
        writer.Key("dump");
        string(path_to_utf8(state.dump));
        slot("current", state.current);
        slot("previous", state.previous);
        slot("trial", state.trial);
        writer.Key("previous_legacy");
        writer.Bool(state.previous_legacy);
        writer.EndObject();
        return paths::atomically_write(dir, journal, std::string(bytes.GetString(), bytes.GetSize()) + '\n');
    }

    std::string prepared_key(const fs::path& install, const show26::package& package)
    {
        const auto doc = record(install / "selection.json");
        const auto key = text(doc, "input_key");
        const auto& selected = get(doc, "package");
        const auto location = text(selected, "path");
        const auto cache = text(doc, "import_cache");
        const auto manifest = text(selected, "manifest_sha256"), sums = text(selected, "sums_sha256");
        if (!schema_one(doc) || !digest(key) || !digest(text(doc, "inventory_sha256")) || !digest(manifest) ||
            !digest(sums) || text(selected, "version") != package.version || location.empty() || cache.empty() ||
            !same_path(utf8_to_path(std::string(location)), package.root) ||
            !same_path(utf8_to_path(std::string(cache)), install / "import-cache") ||
            manifest != versions::sha256(versions::read_record(package.root / "show26-package.json"))) return {};
        const auto file = paths::inspect(package.sums, false, true);
        if (file.error != paths::path_error::none || file.directory || file.links != 1 || paths::sha256(file) != sums)
            return {};
        return std::string(key);
    }

    bool valid_receipt(const fs::path& receipt, const slot& trial, const fs::path& run, const std::string_view mode)
    {
        const auto file = paths::inspect(receipt, false, true);
        if (file.error != paths::path_error::none || file.directory || file.links != 1) return false;
        const auto doc = record(file.path, 8192);
        const auto requested = text(doc, "run");
        const auto started = text(doc, "started_at"), ready = text(doc, "ready_at");
        const auto& game = get(doc, "game_pid");
        const auto& server = get(doc, "server_pid");
        const auto target = paths::inspect(run);
        if (!trial || !schema_one(doc) || !doc.HasMember("server_pid") || text(doc, "set_version") != trial.version ||
            text(doc, "package_fingerprint") != trial.fingerprint || text(doc, "mode") != mode ||
            text(doc, "milestone") != "interactive-title-menu" || target.error != paths::path_error::none ||
            !target.directory || requested.empty() || requested.find('\0') != requested.npos ||
            !game.IsUint() || !game.GetUint() || !date_time(started) || !date_time(ready) ||
            ready.substr(0, 19) < started.substr(0, 19)) return false;
        const auto reported = utf8_to_path(std::string(requested));
        return reported.is_absolute() && same_path(reported, target.path) &&
            (mode == "online" ? server.IsUint() && server.GetUint() > 0 : server.IsNull());
    }

    bool offline_can_confirm(const std::string_view current_server, const std::string_view trial_server)
    {
        return digest(current_server) && current_server == trial_server;
    }

    void prune(const fs::path& install, const fs::path& packages, const selection& state)
    {
        const install_lock lock(install, L".install26.lock");
        if (!lock || !state.valid || !state.current || state.trial) return;
        const auto prepared = paths::inspect(install / "prepared");
        if (prepared.error != paths::path_error::none || !prepared.directory) return;
        const auto package = show26::read_package(show26_sets::folder(packages, state.current.version));
        const auto key = prepared_key(install, package);
        if (key.empty()) return;
        const auto keep = state.retained_versions();
        show26_sets::prune(packages, keep);

        std::error_code error;
        for (fs::directory_iterator it(prepared.path, error), end; !error && it != end; it.increment(error))
        {
            const auto name = path_to_utf8(it->path().filename());
            if (!digest(name) || name == key || name == state.current.input_key || name == state.previous.input_key)
                continue;
            const auto attributes = GetFileAttributesW(paths::extended(it->path()).c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
                !(attributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            remove_tree(it->path());
        }
    }

    retirement retire_legacy(const fs::path& install, const fs::path& run, const std::string_view version)
    {
        const install_lock guard(install, L".install26.lock");
        if (!guard) return retirement::kept;
        fs::path moved;
        bool accounted{};
        save_inventory original;
        {
            const install_lock source(run, L".play26.lock", true);
            if (!source) return retirement::kept;
            const auto stamp = record(run / "preview26.json", 1024 * 1024);
            const auto& inputs = get(stamp, "inputs");
            if (text(inputs, "title") != show26::title_id || text(inputs, "version") != show26::game_version ||
                text(inputs, "package_version") != version || !get(inputs, "h2h").IsFalse())
                return retirement::kept;
            const auto saves = legacy_saves(run, stamp);
            if (!saves) return retirement::kept;
            original = *saves;

            // The selected legacy snapshot was verified and copied by Prepare. A different run can
            // also match the received snapshot or the bytes currently in the persistent run.
            const auto receipt = record(install / "run" / "carry-over.json", 1024 * 1024);
            const auto origin = text(receipt, "from_run");
            const auto& unclassified = get(get(receipt, "legacy_cleanup"), "unclassified_run_entries");
            if (!origin.empty() && same_path(utf8_to_path(std::string(origin)), run) &&
                unclassified.IsArray() && !unclassified.Empty()) return retirement::kept;
            save_inventory copied;
            const auto& files = get(receipt, "files");
            if (schema_one(receipt) && text(receipt, "result") == "ok" && files.IsArray())
            {
                for (const auto& entry : files.GetArray())
                {
                    const auto path = text(entry, "path"), hash = text(entry, "sha256");
                    if (!versions::safe_relative(path, 32760) || !digest(hash) ||
                        !copied.emplace(utils::string::to_lower(std::string(path)), hash).second)
                        return retirement::kept;
                }
            }
            accounted = std::ranges::all_of(*saves, [&](const auto& entry)
            {
                const auto& [name, hash] = entry;
                const auto prior = copied.find(name);
                if (prior != copied.end() && prior->second == hash) return true;
                const auto file = paths::inspect(install / "run" / utf8_to_path(name), false, true);
                return file.error == paths::path_error::none && file.links == 1 && paths::sha256(file) == hash;
            });
            const auto archive = paths::ensure_directory(install / "legacy-archives" /
                (std::string(version) + "-" + versions::request_id()));
            if (!archive.directory || archive.error != paths::path_error::none) return retirement::kept;
            const auto origins = path_to_utf8(run) + "\n" + std::string(text(inputs, "dump")) + "\n" + std::string(version) + "\n";
            if (!paths::atomically_write(archive, "origin.txt", origins)) return retirement::kept;
            moved = archive.path / "run";
        }
        // Windows may refuse to move a directory with an open descendant. If a legacy
        // writer starts after the lock closes and completes before the move, the second
        // inventory below preserves its changes in the archive.
        if (!MoveFileExW(paths::extended(run).c_str(), paths::extended(moved).c_str(), MOVEFILE_WRITE_THROUGH))
        {
            remove_tree(moved.parent_path());
            return retirement::kept;
        }
        if (!accounted) return retirement::archived;
        const auto stamp = record(moved / "preview26.json", 1024 * 1024);
        if (legacy_saves(moved, stamp) != original) return retirement::archived;
        return remove_tree(moved.parent_path()) ? retirement::removed : retirement::archived;
    }

    void prune_legacy_package(const fs::path& install, const fs::path& packages, const std::string_view version)
    {
        const install_lock guard(install, L".install26.lock");
        if (guard) show26_packages::retire_extracted(packages, version, install / "import-cache");
    }
}
