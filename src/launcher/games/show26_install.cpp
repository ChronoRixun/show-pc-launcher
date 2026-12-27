#include "std_include.hpp"
#include "show26_install.hpp"
#include "show23/input_paths.hpp"
#include "tools/archive.hpp"
#include "updater/show26_sets.hpp"

#include <array>
#include <map>
#include <rapidjson/writer.h>
#include <set>
#include <tuple>
#include <utils/finally.hpp>
#include <utils/logger.hpp>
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

        // Prepare copies "data\games\show26\prepared\<64-hex key>\libs\
        // libSceAppDbShellCoreClientForSystemService.prx" (143 characters) and adds ".build-xxxxxxxx\"
        // (16) while it runs: 159 characters below the data root. Windows without long paths stops at
        // 259, so data root + "\" + 159 <= 259 means the data root must be at most 99 characters.
        constexpr std::size_t setup_path_bytes = 159;
        constexpr std::size_t max_path_bytes = 259;
        constexpr std::size_t max_data_root = max_path_bytes - 1 - setup_path_bytes;
        static_assert(max_data_root == 99);
        static_assert(path_warning_length < max_data_root);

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

        // A prepared generation's folder under prepared/: its full 64-hex input key or, from the Show 26 tools
        // with the long-path fix, the shortest unique prefix of that key (16 to 56 lowercase hex, in steps of 8)
        // when the full name would not fit. The keys themselves are always stored in full. Prepare's own
        // entries (.b-*, .s-*, .switch, .record-*) and anything else are not generations and are left alone.
        bool generation_name(const std::string_view name)
        {
            return name.size() >= 16 && name.size() <= 64 && name.size() % 8 == 0 &&
                name.find_first_not_of("0123456789abcdef") == name.npos;
        }

        // The generation folder `name` belongs to `key` (a full input key; empty: no generation).
        bool names_key(const std::string_view name, const std::string_view key)
        {
            return digest(key) && key.starts_with(name);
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
                bool complete = true;
                for (fs::directory_iterator it(extended, error), end; !error && it != end; it.increment(error))
                    if (!remove_tree(path / it->path().filename())) complete = false;
                if (!complete || error) return false;
            }
            return RemoveDirectoryW(extended.c_str()) != 0;
        }

        struct player_file
        {
            fs::path relative;
            std::string hash;
            auto operator<=>(const player_file&) const = default;
        };
        using save_inventory = std::map<std::string, player_file>;

        bool generated_sidecar(std::string_view name)
        {
            if (name.starts_with("app.")) name.remove_prefix(4);
            else if (name.starts_with("app-h2h.")) name.remove_prefix(8);
            else return false;
            for (const std::string_view suffix : {"registry.json", "needed.json"})
            {
                if (name == suffix) return true;
                if (name.size() <= suffix.size() + 1 || !name.ends_with(suffix)) continue;
                const auto module = name.substr(0, name.size() - suffix.size());
                if (module.ends_with('.') && module.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.") == name.npos)
                    return true;
            }
            return false;
        }

        // The local server keeps its progress as dd-state.json, with copies beside it: dd-state.backup.json,
        // dd-state.unsaved.json, dd-state.damaged-<time>.json and the like. All of them can hold progress.
        bool progress_file(const std::string_view lower)
        {
            return lower.starts_with("dd-state.") && lower.ends_with(".json");
        }

        // What the server leaves behind when it is stopped while saving: its lock and unfinished files.
        bool progress_leftover(const std::string_view lower)
        {
            return lower == "dd-state.lock" || (lower.starts_with("dd-state.") && lower.ends_with(".json.part"));
        }

        std::optional<save_inventory> legacy_saves(const fs::path& run, const rapidjson::Value& stamp, bool& retry)
        {
            constexpr std::array save_folders{"_sd", "_sd_mem", "_sd_backup", "_trophy", "data", "user", "download0"};
            constexpr std::array transient_downloads{"ui_download", "player_default_rosters.zip",
                "player_live_rosters.zip", "texture_cache.xml", "debug"};
            constexpr std::array generated{"app0", "_pipelinecache", "card-art", "logs", ".play26.lock",
                "preview26.json", "carry-over.json", "libs", "certs", "ssl", "cpu-reports", "temp0",
                "pad.txt", "prepare.log", "launch.pid", "launch.stop", "launch.capture", ".test-active.json",
                ".olserver.pid", "app.exe", "app-online.exe", "app-1080.exe", "app-online-1080.exe"};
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
                const bool is_player_file = progress_file(lower) || lower == "unlock-all-cards.json";
                const bool player_folder = std::ranges::find(save_folders, lower) != save_folders.end();
                if (!is_player_file && !player_folder)
                {
                    if (std::ranges::find(generated, lower) != generated.end() ||
                        generated_folders.contains(lower) || files.HasMember(name.c_str()) ||
                        generated_sidecar(lower) || progress_leftover(lower)) continue;
                    return {}; // Unknown top-level data or an interrupted save transaction.
                }
                const auto collect = [&](const fs::path& file)
                {
                    const auto item = paths::inspect(file, false, true);
                    if (item.error == paths::path_error::access) retry = true;
                    if (item.error != paths::path_error::none || item.directory || item.links != 1) return false;
                    const auto digest = paths::sha256(item);
                    if (!digest) retry = true;
                    const auto relative = utils::string::convert(file.lexically_relative(run).generic_wstring());
                    return digest && saves.emplace(utils::string::to_lower(relative),
                        player_file{file.lexically_relative(run), *digest}).second;
                };
                if (is_player_file)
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
        constexpr std::string_view retiring = ".retiring-";
        constexpr auto trash_name = ".show26-retired";
        constexpr auto archive_name = "archive";

        std::string legacy_version(const fs::path& package)
        {
            const auto name = path_to_utf8(package.filename());
            return name.starts_with("show26-") && versions::valid_version(name.substr(7)) ? name.substr(7) : "";
        }

        bool run_name(const std::string_view name)
        {
            return name.starts_with("launcher-") && name.size() == 25 &&
                name.find_first_not_of("0123456789abcdef", 9) == name.npos;
        }

        bool move(const fs::path& from, const fs::path& to)
        {
            return MoveFileExW(paths::extended(from).c_str(), paths::extended(to).c_str(), MOVEFILE_WRITE_THROUGH);
        }

        // Files of the player's game may be the only copy: the folder stays, and trying again later changes nothing.
        bool keep_game_files(const fs::path& folder, cleanup_result& result)
        {
            auto held = holds_game_files(folder);
            if (held.empty()) return false;
            utils::logger::write("show26: {} is kept: it holds files where only a link to the game belongs", path_to_utf8(held));
            ++result.review;
            if (result.held.empty()) result.held = std::move(held);
            return true;
        }

        void sweep_trash(const fs::path& folder, cleanup_result& result)
        {
            const auto directory = paths::inspect(folder, true);
            if (directory.error != paths::path_error::none || (directory.present && !directory.directory))
            {
                result.retry = true;
                return;
            }
            if (!directory.present) return;
            std::error_code error;
            for (fs::directory_iterator it(directory.path, error), end; !error && it != end; it.increment(error))
            {
                const auto name = path_to_utf8(it->path().filename());
                if (name.size() == 16 && name.find_first_not_of("0123456789abcdef") == name.npos &&
                    !keep_game_files(it->path(), result) && !remove_tree(it->path())) result.retry = true;
            }
            if (error) result.retry = true;
        }

        // A failed deletion leaves a disposable tree here. Its original manifest and saves
        // are no longer needed to identify it when cleanup retries.
        bool discard(const fs::path& source, const fs::path& parent, cleanup_result& result)
        {
            if (keep_game_files(source, result)) return true;
            const auto trash = paths::ensure_directory(parent / trash_name);
            if (trash.error != paths::path_error::none || !trash.directory) return false;
            {
                const auto plain = paths::inspect(source);
                if (plain.error != paths::path_error::none || !plain.directory) return false;
            }
            const auto target = trash.path / versions::request_id();
            if (!move(source, target)) return false;
            if (!remove_tree(target)) result.retry = true;
            return true;
        }

        bool copy_player_file(const fs::path& run, const fs::path& stage, const player_file& file)
        {
            const auto input = paths::inspect(run / file.relative, false, true);
            if (input.error != paths::path_error::none || input.directory || input.links != 1) return false;
            {
                const auto output = archive::create_output(stage, file.relative);
                if (!output.file) return false;
                std::array<char, 64 * 1024> buffer;
                for (std::uint64_t offset = 0; offset < input.length;)
                {
                    const auto count = static_cast<std::size_t>((std::min<std::uint64_t>)(buffer.size(), input.length - offset));
                    if (!paths::read_at(input.pins.back().get(), offset, std::span(buffer).first(count)) ||
                        !output.write(buffer.data(), count)) return false;
                    offset += count;
                }
                if (!FlushFileBuffers(output.file.get())) return false;
            }
            const auto copied = paths::inspect(stage / file.relative, false, true);
            return copied.error == paths::path_error::none && copied.links == 1 &&
                copied.length == input.length && paths::sha256(copied) == file.hash;
        }

        bool archive_player_files(const fs::path& install, const fs::path& run, const fs::path& origin,
                                  const std::string_view version, const save_inventory& saves)
        {
            const auto parent = paths::ensure_directory(install / archive_name);
            if (parent.error != paths::path_error::none || !parent.directory) return false;
            const auto source = path_to_utf8(origin);
            std::string inventory = source + '\n';
            for (const auto& [name, file] : saves) inventory += file.hash + "  " + name + '\n';
            const auto id = std::string(version) + "-" + versions::sha256(inventory).substr(0, 24);
            const auto archive = parent.path / id;
            {
                const auto existing = paths::inspect(archive, true);
                if (existing.error != paths::path_error::none) return false;
                if (existing.present)
                {
                    if (!existing.directory || versions::read_record(archive / "origin.txt", 128 * 1024) != source + '\n')
                        return false;
                    return std::ranges::all_of(saves, [&](const auto& entry)
                    {
                        const auto& file = entry.second;
                        const auto copy = paths::inspect(archive / file.relative, false, true);
                        return copy.error == paths::path_error::none && copy.links == 1 && paths::sha256(copy) == file.hash;
                    });
                }
            }
            const auto temp = paths::ensure_directory(install / trash_name);
            if (temp.error != paths::path_error::none || !temp.directory) return false;
            const auto stage = temp.path / versions::request_id();
            if (!CreateDirectoryW(paths::extended(stage).c_str(), nullptr)) return false;
            auto clean = utils::finally([&] { remove_tree(stage); });
            for (const auto& [name, file] : saves)
                if (!copy_player_file(run, stage, file)) return false;
            {
                const auto directory = paths::inspect(stage);
                if (!paths::atomically_write(directory, "origin.txt", source + '\n')) return false;
            }
            if (!move(stage, archive)) return false;
            clean.cancel();
            return true;
        }

        std::optional<save_inventory> inspect_run(const fs::path& run, const std::string_view version, bool& retry)
        {
            const auto stamp = record(run / "preview26.json", 1024 * 1024);
            const auto& inputs = get(stamp, "inputs");
            if (text(inputs, "title") != show26::title_id || text(inputs, "version") != show26::game_version ||
                text(inputs, "package_version") != version || !get(inputs, "h2h").IsFalse()) return {};
            return legacy_saves(run, stamp, retry);
        }

        using migrated_inventory = std::map<std::string, std::string>;

        migrated_inventory migrated_saves(const fs::path& install)
        {
            const auto receipt = record(install / "run" / "carry-over.json", 1024 * 1024);
            const auto& files = get(receipt, "files");
            const auto origin = text(receipt, "from_run");
            if (!schema_one(receipt) || text(receipt, "result") != "ok" || !files.IsArray() ||
                origin.empty() || origin.find('\0') != origin.npos ||
                !versions::valid_version(text(receipt, "from_package_version")) ||
                !versions::valid_version(text(receipt, "to_package_version"))) return {};
            migrated_inventory result;
            for (const auto& entry : files.GetArray())
            {
                const auto path = text(entry, "path"), hash = text(entry, "sha256");
                if (!versions::safe_relative(path, 32760) || !digest(hash) || !get(entry, "size").IsUint64() ||
                    !result.emplace(utils::string::to_lower(std::string(path)), hash).second) return {};
            }
            return result;
        }

        // Whether the managed run already has this progress: the same bytes, or a save that grew from them.
        // A save that was carried over and is gone now is not accounted for, so the old copy is archived.
        bool accounted_for(const fs::path& install, const save_inventory& saves, const migrated_inventory& migrated)
        {
            return std::ranges::all_of(saves, [&](const auto& entry)
            {
                const auto& [name, file] = entry;
                const auto current = paths::inspect(install / "run" / file.relative, false, true);
                if (current.error != paths::path_error::none || current.directory || current.links != 1) return false;
                const auto copied = migrated.find(name);
                return (copied != migrated.end() && copied->second == file.hash) || paths::sha256(current) == file.hash;
            });
        }

        void retire_run(const fs::path& install, fs::path run, const std::string_view version,
                        const migrated_inventory& migrated, cleanup_result& result)
        {
            const auto name = path_to_utf8(run.filename());
            const bool staged = name.starts_with(retiring);
            const auto original_name = staged ? std::string_view(name).substr(retiring.size()) : std::string_view(name);
            if (!run_name(original_name)) { ++result.review; return; }
            const auto origin = run.parent_path() / original_name;
            if (!staged)
            {
                {
                    const install_lock lock(run, L".play26.lock", true);
                    if (!lock) { result.retry = true; return; }
                    if (!inspect_run(run, version, result.retry)) { ++result.review; return; }
                }
                const auto target = run.parent_path() / (std::string(retiring) + name);
                if (!move(run, target)) { result.retry = true; return; }
                run = target;
            }

            {
                const install_lock lock(run, L".play26.lock", true);
                if (!lock) { result.retry = true; return; }
                const auto saves = inspect_run(run, version, result.retry);
                if (!saves) { ++result.review; return; }
                if (!accounted_for(install, *saves, migrated) && !archive_player_files(install, run, origin, version, *saves))
                {
                    result.retry = true;
                    return;
                }
            }
            if (!discard(run, install, result)) result.retry = true;
        }

        // Launcher 1.4.0 moved complete divergent runs to legacy-archives. Compact those
        // too, even if the current managed save has since changed to match.
        void compact_legacy_archives(const fs::path& install, cleanup_result& result)
        {
            const auto legacy = paths::inspect(install / "legacy-archives", true);
            if (legacy.error != paths::path_error::none || (legacy.present && !legacy.directory))
            {
                ++result.review;
                return;
            }
            if (!legacy.present) return;
            std::error_code error;
            for (fs::directory_iterator entry(legacy.path, error), end; !error && entry != end; entry.increment(error))
            {
                const auto folder = entry->path();
                {
                    const auto checked = paths::inspect(folder);
                    if (checked.error != paths::path_error::none || !checked.directory) { ++result.review; continue; }
                    const auto record = versions::read_record(folder / "origin.txt", 128 * 1024);
                    const auto first = record.find('\n');
                    const auto second = first == record.npos ? record.npos : record.find('\n', first + 1);
                    if (second == record.npos || record.find('\0') != record.npos || !record.ends_with('\n'))
                    {
                        ++result.review;
                        continue;
                    }
                    const auto version = std::string_view(record).substr(second + 1, record.size() - second - 2);
                    const auto run = folder / "run";
                    const auto origin = utf8_to_path(record.substr(0, first));
                    if (!versions::valid_version(version) || !origin.is_absolute() ||
                        !run_name(path_to_utf8(origin.filename())) ||
                        !std::ranges::all_of(fs::directory_iterator(folder, error), [&](const auto& item)
                        {
                            return item.path().filename() == "origin.txt" || item.path().filename() == "run";
                        }) || error)
                    {
                        ++result.review;
                        continue;
                    }
                    const install_lock lock(run, L".play26.lock", true);
                    if (!lock) { result.retry = true; continue; }
                    const auto saves = inspect_run(run, version, result.retry);
                    if (!saves) { ++result.review; continue; }
                    if (!archive_player_files(install, run, origin, version, *saves))
                    {
                        result.retry = true;
                        continue;
                    }
                }
                if (!discard(folder, install, result)) result.retry = true;
            }
            if (error) result.retry = true;
        }

        struct usage
        {
            std::set<std::tuple<DWORD, DWORD, DWORD>> hard_links;
            std::uint64_t bytes{};
            void add(const fs::path& folder)
            {
                const auto plain = paths::inspect(folder);
                if (plain.error != paths::path_error::none || !plain.directory) return;
                std::error_code error;
                for (fs::recursive_directory_iterator it(paths::extended(plain.path), error), end;
                     !error && it != end; it.increment(error))
                {
                    const auto attrs = GetFileAttributesW(it->path().c_str());
                    if (attrs == INVALID_FILE_ATTRIBUTES || attrs & FILE_ATTRIBUTE_REPARSE_POINT)
                    {
                        it.disable_recursion_pending();
                        continue;
                    }
                    if (attrs & FILE_ATTRIBUTE_DIRECTORY) continue;
                    paths::handle file(CreateFileW(it->path().c_str(), FILE_READ_ATTRIBUTES,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                        FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
                    BY_HANDLE_FILE_INFORMATION info{};
                    if (!file || !GetFileInformationByHandle(file.get(), &info) ||
                        info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
                    if (info.nNumberOfLinks > 1 &&
                        !hard_links.emplace(info.dwVolumeSerialNumber, info.nFileIndexHigh, info.nFileIndexLow).second)
                        continue;
                    bytes += (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
                }
            }
        };
    }

    set_update set_channel(const selection& state, update_notice::local here, const std::string_view offer,
                           const std::optional<update_notice::entry>& saved, const bool offline)
    {
        set_update result;
        // A saved notice can light the badge. Only a live offer can supply the ZIPs.
        if (state.trial) here.active = state.trial.version;
        const auto newer = [&](const std::string_view version)
        {
            return !version.empty() && (here.active.empty() || release_channel::compare(version, here.active) > 0);
        };
        result.available = state.valid && !offline && newer(offer) &&
            (here.newest.empty() || release_channel::compare(offer, here.newest) > 0);
        result.ready = state.valid && newer(here.newest);
        if (result.available) result.phase = "available";
        else if (result.ready) result.phase = "ready";
        else if (state.trial) result.phase = "pending";
        result.latest = result.available ? offer :
            result.phase == "pending" || here.newest.empty() ? here.active : here.newest;
        if (state.valid && !offline && state.selected()) result.notice = update_notice::classify(saved, here);
        return result;
    }

    bool selection::stage(slot prepared, const bool has_legacy)
    {
        if (prepared.input_key.empty()) return false;
        if (current.version == prepared.version && !trial) current = std::move(prepared);
        else
        {
            trial = std::move(prepared);
            if (!current && has_legacy)
            {
                previous = {};
                previous_legacy = true;
            }
        }
        return true;
    }

    void selection::restore(slot prepared)
    {
        if (!trial)
        {
            previous = current;
            previous_legacy = false;
        }
        current = std::move(prepared);
        trial = {};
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

    std::optional<std::size_t> path_too_long(const fs::path& data_root)
    {
        // The plain path, without any \\?\ prefix: that prefix is what long-path builds would add.
        const auto length = data_root.wstring().size();
        return length > path_warning_length ? std::optional<std::size_t>(length) : std::nullopt;
    }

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

    selection_error check_selection(const selection& state, const fs::path* requested_dump)
    {
        if (!state.valid)
            return {"The Show 26 launcher selection is damaged.", "show26.selectionDamaged", {}};
        if (requested_dump && !state.dump.empty() &&
            !(paths::contains(state.dump, *requested_dump) && paths::contains(*requested_dump, state.dump)))
            return {"This Show 26 install uses another PS5 app0 folder or its launcher selection is damaged.",
                "show26.otherApp0", path_to_utf8(state.dump)};
        return {};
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

    std::uint64_t kept_bytes(const fs::path& install, const fs::path& packages)
    {
        usage size;
        size.add(install);
        const auto directory = paths::inspect(packages);
        if (directory.error != paths::path_error::none || !directory.directory) return size.bytes;
        std::error_code error;
        for (fs::directory_iterator it(directory.path, error), end; !error && it != end; it.increment(error))
        {
            const auto name = it->path().filename();
            if (name == "show26-sets" || name == "show26-downloads" || name == trash_name ||
                !legacy_version(it->path()).empty()) size.add(it->path());
        }
        return size.bytes;
    }

    bool can_clean(const selection& state)
    {
        return state.valid && state.current && state.previous && state.current.version != state.previous.version &&
            !state.previous_legacy && !state.trial;
    }

    bool has_archives(const fs::path& install)
    {
        const auto folder = paths::inspect(install / archive_name);
        if (folder.error != paths::path_error::none || !folder.directory) return false;
        std::error_code error;
        for (fs::directory_iterator it(folder.path, error), end; !error && it != end; it.increment(error))
            if (!versions::read_record(it->path() / "origin.txt", 128 * 1024).empty()) return true;
        return false;
    }

    // Prepare makes these folders of an app0 as links into the player's game. Some programs take the game's own
    // files along when they move the launcher's folder to another drive: the only copy then lies where a link
    // was. Looks at these few folders only, never into the game.
    fs::path holds_game_files(const fs::path& folder)
    {
        enum class kind { missing, folder, other, unreadable };
        const auto look = [](const fs::path& path)
        {
            const auto attrs = GetFileAttributesW(paths::extended(path).c_str());
            if (attrs != INVALID_FILE_ATTRIBUTES)
                return (attrs & FILE_ATTRIBUTE_DIRECTORY) && !(attrs & FILE_ATTRIBUTE_REPARSE_POINT) ? kind::folder : kind::other;
            const auto error = GetLastError();
            return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? kind::missing : kind::unreadable;
        };
        const auto filled = [&](const fs::path& path)
        {
            const auto found = look(path);
            std::error_code error;
            return found == kind::unreadable || (found == kind::folder &&
                (fs::directory_iterator(paths::extended(path), error) != fs::directory_iterator{} || error));
        };
        for (const auto& home : {folder, folder / "run"})
            for (const auto& app : {home / "app0", home / "peer" / "app0"})
            {
                const auto found = look(app);
                if (found == kind::unreadable) return app;
                if (found != kind::folder) continue;
                for (const auto* name : {"BOOT", "CROSS", "FLUX", "PS4", "PS5", "sce_sys", "_DUPLEX_", "fakelib"})
                    if (filled(app / name)) return app / name;
                const auto frontend = app / "FRONTEND";
                const auto menus = look(frontend);
                if (menus == kind::unreadable) return frontend;
                if (menus != kind::folder) continue;
                std::error_code error;
                for (fs::directory_iterator it(paths::extended(frontend), error), end; !error && it != end; it.increment(error))
                    if (filled(frontend / it->path().filename())) return frontend / it->path().filename();
                if (error) return frontend;
            }
        return {};
    }

    fs::path held_game_files(const fs::path& install)
    {
        if (auto held = holds_game_files(install / "run"); !held.empty()) return held;
        const auto prepared = install / "prepared";
        std::error_code error;
        for (fs::directory_iterator it(paths::extended(prepared), error), end; !error && it != end; it.increment(error))
        {
            // A cut-off switch keeps what it replaces and what it brings in .switch/old and .switch/new.
            const auto folder = prepared / it->path().filename();
            for (const auto& place : {folder, folder / "old" / "run", folder / "new" / "run"})
                if (auto held = holds_game_files(place); !held.empty()) return held;
        }
        if (error && error != std::errc::no_such_file_or_directory) return prepared;
        return {};
    }

    cleanup_result cleanup(const fs::path& install, const fs::path& packages, const bool keep_newer)
    {
        cleanup_result result;
        const install_lock lock(install, L".install26.lock");
        if (!lock) { result.retry = true; return result; }
        const auto state = read(install);
        if (!state.valid || !state.current || state.trial) return result;
        const auto directory = paths::inspect(packages);
        const auto prepared = paths::inspect(install / "prepared");
        if (directory.error != paths::path_error::none || !directory.directory ||
            prepared.error != paths::path_error::none || !prepared.directory ||
            paths::contains(directory.path, state.dump) || paths::contains(install, state.dump) ||
            paths::contains(state.dump, directory.path) || paths::contains(state.dump, install)) return result;
        for (const auto* retained : {&state.current, &state.previous})
        {
            if (!*retained) continue;
            if (!show26_sets::cached(packages, retained->version) ||
                show26::read_package(show26_sets::folder(packages, retained->version)).fingerprint != retained->fingerprint) return result;
        }
        const auto package = show26::read_package(show26_sets::folder(packages, state.current.version));
        if (!digest(state.current.input_key) || prepared_key(install, package) != state.current.input_key)
        {
            result.retry = true;
            return result;
        }

        const auto before = kept_bytes(install, packages);
        sweep_trash(install / trash_name, result);
        sweep_trash(packages / trash_name, result);
        std::error_code error;
        if (can_clean(state))
        {
            compact_legacy_archives(install, result);
            const auto migrated = migrated_saves(install);
            for (fs::directory_iterator it(directory.path, error), end; !error && it != end; it.increment(error))
            {
                const auto version = legacy_version(it->path());
                if (version.empty()) continue;
                if (!show26_packages::cached(packages, version)) { ++result.review; continue; }
                const auto run_home = it->path() / "out";
                {
                    const auto legacy = paths::inspect(it->path());
                    if (legacy.error != paths::path_error::none || !legacy.directory) { ++result.review; continue; }
                    const auto out = paths::inspect(run_home, true);
                    if (out.error != paths::path_error::none || (out.present && !out.directory))
                    {
                        ++result.review;
                        continue;
                    }
                    if (out.present)
                    {
                        std::error_code entries;
                        std::vector<fs::path> runs;
                        for (fs::directory_iterator run(out.path, entries), stop; !entries && run != stop; run.increment(entries))
                            runs.push_back(run->path());
                        if (entries) { result.retry = true; continue; }
                        for (const auto& run : runs) retire_run(install, run, version, migrated, result);
                    }
                }
                if (!RemoveDirectoryW(paths::extended(run_home).c_str()))
                {
                    const auto why = GetLastError();
                    if (why != ERROR_FILE_NOT_FOUND && why != ERROR_PATH_NOT_FOUND)
                    {
                        if (why != ERROR_DIR_NOT_EMPTY) result.retry = true;
                        continue;
                    }
                }
                if (!show26_packages::retirable(packages, version)) { ++result.review; continue; }
                if (!discard(it->path(), packages, result)) result.retry = true;
            }
            if (error || !show26_packages::prune_downloads(packages)) result.retry = true;
        }

        const auto keep = state.retained_versions();
        const auto newer = keep_newer ? std::string_view(state.current.version) : std::string_view{};
        if (!show26_sets::prune(packages, keep, [&](const fs::path& folder)
            {
                return discard(folder, packages, result);
            }, newer)) result.retry = true;

        error.clear();
        for (fs::directory_iterator it(prepared.path, error), end; !error && it != end; it.increment(error))
        {
            const auto name = path_to_utf8(it->path().filename());
            if (!generation_name(name) || names_key(name, state.current.input_key) ||
                names_key(name, state.previous.input_key)) continue;
            if (!discard(it->path(), install, result)) result.retry = true;
        }
        if (error) result.retry = true;

        const auto after = kept_bytes(install, packages);
        result.kept = after;
        result.removed = before > after ? before - after : 0;
        return result;
    }
}
