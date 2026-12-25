#include "std_include.hpp"
#include "show26_progress.hpp"

#include "show23/input_paths.hpp"
#include "tools/archive.hpp"
#include "updater/release_channel.hpp"

#include <utils/finally.hpp>
#include <utils/string.hpp>
#include <versions/records.hpp>

#include <rapidjson/document.h>
#include <rapidjson/prettywriter.h>

#include <algorithm>
#include <array>
#include <map>
#include <set>

namespace show26_progress
{
    namespace
    {
        namespace paths = show23::input_paths;

        constexpr std::size_t record_limit = 4 * 1024 * 1024;
        constexpr std::size_t file_limit = 20'000;
        constexpr std::uint64_t reserve_bytes = 1024ull * 1024 * 1024;

        std::string text_of(const fs::path& path)
        {
            auto text = path.generic_u8string();
            return {text.begin(), text.end()};
        }

        fs::path path_of(const std::string_view text)
        {
            return fs::path(std::u8string(text.begin(), text.end())).make_preferred();
        }

        bool digest(const std::string_view value)
        {
            return value.size() == 64 && value.find_first_not_of("0123456789abcdef") == value.npos;
        }

        bool plain_id(const std::string_view value)
        {
            return !value.empty() && value.size() <= 64 && value.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyz-") == value.npos;
        }

        // play26.py and carry26.py lock the first byte of this file for as long as they use the run.
        class run_lock
        {
        public:
            explicit run_lock(const fs::path& run)
                : file_(CreateFileW(paths::extended(run / ".play26.lock").c_str(), GENERIC_READ | GENERIC_WRITE,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS,
                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr))
            {
                locked_ = file_ && LockFile(file_.get(), 0, 0, 1, 0);
            }
            ~run_lock()
            {
                if (locked_) UnlockFile(file_.get(), 0, 0, 1, 0);
            }
            run_lock(const run_lock&) = delete;
            run_lock& operator=(const run_lock&) = delete;
            explicit operator bool() const { return locked_; }

        private:
            paths::handle file_;
            bool locked_{};
        };

        const char* name(const ending value)
        {
            return std::array{"closed", "stopped", "crashed", "replaced"}[static_cast<std::size_t>(value)];
        }

        std::optional<ending> ending_of(const std::string_view value)
        {
            for (const auto end : {ending::closed, ending::stopped, ending::crashed, ending::replaced})
                if (value == name(end)) return end;
            return std::nullopt;
        }

        fs::path blob(const fs::path& store, const std::string& sha256)
        {
            return store / "files" / sha256;
        }

        bool blob_intact(const fs::path& store, const file& value)
        {
            const auto there = paths::inspect(blob(store, value.sha256), true, true);
            return there.error == paths::path_error::none && there.present && !there.directory && there.links == 1 &&
                there.length == value.size && paths::sha256(there) == value.sha256;
        }

        bool copy_file(const paths::location& input, const fs::path& folder, const fs::path& relative)
        {
            const auto output = archive::create_output(folder, relative);
            if (!output.file) return false;
            std::array<char, 64 * 1024> buffer;
            for (std::uint64_t offset = 0; offset < input.length;)
            {
                const auto count = static_cast<std::size_t>((std::min<std::uint64_t>)(buffer.size(), input.length - offset));
                if (!paths::read_at(input.pins.back().get(), offset, std::span(buffer).first(count)) ||
                    !output.write(buffer.data(), count)) return false;
                offset += count;
            }
            return FlushFileBuffers(output.file.get()) != FALSE;
        }

        bool move(const fs::path& from, const fs::path& to)
        {
            return MoveFileExW(paths::extended(from).c_str(), paths::extended(to).c_str(), MOVEFILE_WRITE_THROUGH) != FALSE;
        }

        // An inspected path stays open, so nothing can move or delete it. This only answers and lets go.
        enum class found { nothing, file, folder, unclear };
        found look(const fs::path& path)
        {
            const auto there = paths::inspect(path, true);
            return there.error != paths::path_error::none ? found::unclear : !there.present ? found::nothing :
                there.directory ? found::folder : found::file;
        }

        void remove_tree(const fs::path& path)
        {
            std::error_code ignored;
            fs::remove_all(paths::extended(path), ignored);
        }

        bool ready(const fs::path& path)
        {
            const auto folder = paths::ensure_directory(path);
            return folder.directory && folder.error == paths::path_error::none;
        }

        // One file into the store, read back before it gets its name.
        bool store_file(const fs::path& store, const fs::path& run, const file& value)
        {
            if (blob_intact(store, value)) return true;
            const auto input = paths::inspect(run / path_of(value.path), false, true);
            if (input.error != paths::path_error::none || input.directory || input.length != value.size) return false;
            const auto staged = fs::path(L".new-" + utils::string::convert(versions::request_id()));
            const auto stage = store / "files" / staged;
            const auto clean = utils::finally([&] { DeleteFileW(paths::extended(stage).c_str()); });
            if (!copy_file(input, store / "files", staged)) return false;
            {
                const auto written = paths::inspect(stage, false, true);
                if (written.error != paths::path_error::none || written.length != value.size || paths::sha256(written) != value.sha256) return false;
            }
            // Over a damaged one of the same name.
            return MoveFileExW(paths::extended(stage).c_str(), paths::extended(blob(store, value.sha256)).c_str(),
                MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
        }

        std::string record(const copy& value)
        {
            rapidjson::StringBuffer buffer;
            rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
            writer.SetIndent(' ', 1);
            const auto string = [&](const char* key, const std::string_view text)
            {
                writer.Key(key);
                writer.String(text.data(), static_cast<rapidjson::SizeType>(text.size()));
            };
            writer.StartObject();
            writer.Key("schema");
            writer.Uint(1);
            string("game", "show26");
            string("version", value.version);
            writer.Key("made");
            writer.Int64(value.made);
            string("ending", name(value.end));
            writer.Key("sound");
            writer.Bool(value.sound);
            writer.Key("files");
            writer.StartArray();
            for (const auto& item : value.files)
            {
                writer.StartObject();
                string("path", item.path);
                writer.Key("size");
                writer.Uint64(item.size);
                string("sha256", item.sha256);
                writer.EndObject();
            }
            writer.EndArray();
            writer.EndObject();
            return std::string(buffer.GetString(), buffer.GetSize()) + "\n";
        }

        std::optional<copy> read(const fs::path& path)
        {
            const auto json = versions::read_record(path, record_limit);
            rapidjson::Document doc;
            doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(json.data(), json.size());
            if (doc.HasParseError() || !doc.IsObject()) return std::nullopt;
            const auto text = [](const rapidjson::Value& object, const char* key) -> std::string
            {
                const auto field = object.FindMember(key);
                return field != object.MemberEnd() && field->value.IsString() ?
                    std::string(field->value.GetString(), field->value.GetStringLength()) : std::string{};
            };
            const auto schema = doc.FindMember("schema"), made = doc.FindMember("made"), sound = doc.FindMember("sound"),
                files = doc.FindMember("files");
            const auto end = ending_of(text(doc, "ending"));
            if (schema == doc.MemberEnd() || !schema->value.IsUint() || schema->value.GetUint() != 1 || text(doc, "game") != "show26" ||
                made == doc.MemberEnd() || !made->value.IsInt64() || sound == doc.MemberEnd() || !sound->value.IsBool() || !end ||
                files == doc.MemberEnd() || !files->value.IsArray() || files->value.Empty() || files->value.Size() > file_limit)
                return std::nullopt;
            copy result{text_of(path.parent_path().filename()), text_of(path.stem()), text(doc, "version"), made->value.GetInt64(), *end,
                        sound->value.GetBool(), {}};
            if (!plain_id(result.line) || !plain_id(result.id) || !versions::valid_version(result.version)) return std::nullopt;
            for (const auto& item : files->value.GetArray())
            {
                if (!item.IsObject()) return std::nullopt;
                const auto size = item.FindMember("size");
                file value{text(item, "path"), text(item, "sha256")};
                if (size == item.MemberEnd() || !size->value.IsUint64() || !digest(value.sha256) || value.path.empty() ||
                    !paths::relative_child(L"C:\\", path_of(value.path))) return std::nullopt;
                value.size = size->value.GetUint64();
                result.files.push_back(std::move(value));
            }
            return result;
        }

        // The Diamond Dynasty progress has to be one whole JSON object, and nothing that held something in the
        // last good copy may be empty now: both happen when a program is ended while it writes.
        bool looks_whole(const fs::path& run, const std::vector<file>& files, const std::vector<copy>& earlier)
        {
            const auto last = std::ranges::find_if(earlier, &copy::good);
            for (const auto& item : files)
            {
                if (progress_state(utils::string::to_lower(item.path)))
                {
                    const auto json = versions::read_record(run / path_of(item.path), 64 * 1024 * 1024);
                    rapidjson::Document doc;
                    doc.Parse<rapidjson::kParseIterativeFlag>(json.data(), json.size());
                    if (doc.HasParseError() || !doc.IsObject() || doc.ObjectEmpty()) return false;
                }
                if (item.size || last == earlier.end()) continue;
                if (std::ranges::any_of(last->files, [&](const file& before) { return before.path == item.path && before.size; })) return false;
            }
            return true;
        }

        std::vector<copy> of_line(const std::vector<copy>& all, const std::string& line)
        {
            std::vector<copy> result;
            std::ranges::copy_if(all, std::back_inserter(result), [&](const copy& value) { return value.line == line; });
            return result;
        }

        bool progress_state(const std::string_view lower)
        {
            return lower.starts_with("dd-state.") && lower.ends_with(".json");
        }

        void prune(const fs::path& store, const std::string& wanted)
        {
            const auto all = copies(store);
            std::map<std::string, bool> known; // every file is hashed once, however many copies have it
            const auto whole = [&](const copy& value)
            {
                return std::ranges::all_of(value.files, [&](const file& item)
                {
                    const auto [entry, added] = known.try_emplace(item.sha256);
                    if (added) entry->second = blob_intact(store, item);
                    return entry->second;
                });
            };
            std::map<std::string, std::size_t> good, crashed, replaced;
            std::set<std::string> used;
            bool complete = true;
            for (const auto& value : all)
            {
                bool stays{};
                if (value.good())
                {
                    auto& count = good[value.line];
                    stays = count < kept_good;
                    // A damaged one stays as long as there is room, but the ten behind it are ten whole ones.
                    if (stays && whole(value)) ++count;
                }
                else
                {
                    auto& count = value.end == ending::replaced ? replaced[value.line] : crashed[value.line];
                    stays = count++ < kept_other;
                }
                stays |= value.id == wanted;
                if (!stays && DeleteFileW(paths::extended(store / "copies" / value.line / (value.id + ".json")).c_str())) continue;
                complete &= stays;
                for (const auto& item : value.files) used.insert(item.sha256);
            }
            // A copy this launcher can't read may still need its files.
            std::error_code error;
            std::size_t records{};
            for (fs::recursive_directory_iterator it(paths::extended(store / "copies"), error), end; !error && it != end; it.increment(error))
                records += it->path().extension() == L".json";
            const auto left = copies(store);
            if (error || !complete || records != left.size()) return;
            for (fs::directory_iterator it(paths::extended(store / "files"), error), end; !error && it != end; it.increment(error))
            {
                const auto leaf = text_of(it->path().filename());
                if (used.contains(leaf) || !(digest(leaf) || leaf.starts_with(".new-"))) continue;
                DeleteFileW(it->path().c_str());
            }
        }

        kept keep_locked(const fs::path& store, const fs::path& run, const std::string& line, const std::string& version, const ending end,
                         const std::int64_t now, const std::string& wanted = {})
        {
            const auto files = player_files(run);
            if (!files) return kept::busy;
            if (files->empty() || (end != ending::replaced && !has_progress(run))) return kept::nothing;
            const auto earlier = of_line(copies(store), line);
            const bool proper = end == ending::closed || end == ending::stopped;
            if (!earlier.empty() && earlier.front().files == *files && (!proper || earlier.front().good()) &&
                intact(store, earlier.front())) return kept::unchanged;
            if (!plain_id(line) || !versions::valid_version(version) || !ready(store / "files") || !ready(store / "copies" / line)) return kept::failed;
            std::uint64_t bytes{};
            for (const auto& item : *files) bytes += item.size;
            const auto space = paths::free_space(store);
            if (!space || *space < bytes + reserve_bytes) return kept::failed;
            copy value{line, std::format("{}-{}", now, versions::request_id()), version, now, end, true, *files};
            value.sound = looks_whole(run, *files, earlier);
            for (const auto& item : *files) if (!store_file(store, run, item)) return kept::failed;
            // The same again: nothing was written meanwhile.
            if (player_files(run) != files) return kept::busy;
            const auto folder = paths::inspect(store / "copies" / line);
            if (folder.error != paths::path_error::none || !folder.directory ||
                !paths::atomically_write(folder, value.id + ".json", record(value), paths::write_policy::create_only)) return kept::failed;
            if (!read(folder.path / (value.id + ".json"))) return kept::failed;
            prune(store, wanted);
            return kept::made;
        }

        // While a copy is put in place, <work>/list names its files. All of them are in <work>/new before the list
        // is written, what the run had goes to <work>/old, and deleting the list is what completes the change.
        bool undo(const fs::path& run, const fs::path& work)
        {
            const auto there = look(work);
            if (there == found::nothing) return true;
            if (there != found::folder) return false;
            const auto list = look(work / "list");
            if (list == found::unclear || list == found::folder) return false;
            if (list == found::file)
            {
                // First what was put in goes out again, then what was taken out comes back. Each step can be repeated.
                const auto text = versions::read_record(work / "list", record_limit);
                if (text.empty()) return false; // it is there and never empty, so it can't be read right now
                std::istringstream names(text);
                for (std::string name; std::getline(names, name);)
                {
                    const auto relative = path_of(name);
                    const auto target = paths::relative_child(run, relative);
                    if (!target) return false;
                    const auto staged = look(work / "new" / relative), placed = look(*target);
                    if (staged == found::unclear || placed == found::unclear) return false;
                    if (staged == found::nothing && placed == found::file &&
                        (!ready((work / "new" / relative).parent_path()) || !move(*target, work / "new" / relative))) return false;
                }
                std::error_code error;
                std::vector<fs::path> taken;
                for (fs::recursive_directory_iterator it(work / "old", error), end; !error && it != end; it.increment(error))
                    if (it->is_regular_file()) taken.push_back(it->path().lexically_relative(work / "old"));
                if (error) return false;
                for (const auto& relative : taken)
                    if (!ready((run / relative).parent_path()) || !move(work / "old" / relative, run / relative)) return false;
                if (!DeleteFileW(paths::extended(work / "list").c_str())) return false;
            }
            remove_tree(work);
            return look(work) == found::nothing;
        }
    }

    std::uint64_t copy::bytes() const
    {
        std::uint64_t total{};
        for (const auto& item : files) total += item.size;
        return total;
    }

    std::optional<std::vector<file>> player_files(const fs::path& run)
    {
        // Names in lower case; carry26.py has the same lists.
        constexpr std::array folders{"_sd", "_sd_mem", "_sd_backup", "_trophy", "download0", "data", "user"};
        constexpr std::array saves{"_sd", "_sd_mem", "_sd_backup", "_trophy"};
        constexpr std::array half_written{"_sd_backup_tmp", "_sd_backup_old", "_sd_restore_tmp", "_sd_restore_old"};
        constexpr std::array made_again{"ui_download", "texture_cache.xml", "debug"};
        const auto one_of = [](const auto& list, const std::string_view value) { return std::ranges::find(list, value) != list.end(); };

        std::vector<file> result;
        const auto root = paths::inspect(run);
        if (root.error != paths::path_error::none || !root.directory) return std::nullopt;
        const auto add = [&](const fs::path& path)
        {
            const auto item = paths::inspect(path, false, true);
            if (item.error != paths::path_error::none || item.directory || item.links != 1 || result.size() == file_limit) return false;
            const auto hash = paths::sha256(item);
            if (!hash) return false;
            result.push_back({text_of(path.lexically_relative(run)), *hash, item.length});
            return true;
        };
        std::error_code error;
        for (fs::directory_iterator it(run, error), end; !error && it != end; it.increment(error))
        {
            const auto lower = utils::string::to_lower(text_of(it->path().filename()));
            if (one_of(half_written, lower)) return std::nullopt;
            if (progress_state(lower) || lower == "unlock-all-cards.json")
            {
                if (!add(it->path())) return std::nullopt;
                continue;
            }
            if (!one_of(folders, lower)) continue;
            const auto folder = paths::inspect(it->path());
            if (folder.error != paths::path_error::none || !folder.directory) return std::nullopt;
            for (fs::recursive_directory_iterator entry(it->path(), error), stop; !error && entry != stop; entry.increment(error))
            {
                const auto leaf = utils::string::to_lower(text_of(entry->path().filename()));
                const auto relative = utils::string::to_lower(text_of(entry->path().lexically_relative(run)));
                const auto attributes = GetFileAttributesW(paths::extended(entry->path()).c_str());
                if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return std::nullopt;
                if ((entry.depth() == 0 && lower == "download0" && (one_of(made_again, leaf) || leaf.ends_with("_default_rosters.zip") ||
                        leaf.ends_with("_live_rosters.zip"))) || relative == "user/av_contents/content_tmp")
                {
                    entry.disable_recursion_pending();
                    continue;
                }
                if (attributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                // name.tmp.<number>.<number>, or a trophy file's .txt.tmp: a save that was cut off.
                if (one_of(saves, lower) && (leaf.find(".tmp.") != leaf.npos || leaf.ends_with(".txt.tmp"))) return std::nullopt;
                if (!add(entry->path())) return std::nullopt;
            }
            if (error) return std::nullopt;
        }
        if (error) return std::nullopt;
        std::ranges::sort(result, {}, &file::path);
        return result;
    }

    bool has_progress(const fs::path& run)
    {
        std::error_code error;
        for (fs::directory_iterator it(run, error), end; !error && it != end; it.increment(error))
            if (progress_state(utils::string::to_lower(text_of(it->path().filename()))) &&
                paths::inspect(it->path(), true).length) return true;
        error.clear();
        for (fs::recursive_directory_iterator it(run / "_sd", error), end; !error && it != end; it.increment(error))
            if (it->is_regular_file(error) && !error && it->file_size(error)) return true;
        return false;
    }

    std::string line_of(const std::string_view launcher_id, const fs::path& install)
    {
        return versions::sha256(std::string(launcher_id) + '\n' +
            utils::string::to_lower(text_of(install.lexically_normal()))).substr(0, 16);
    }

    kept keep(const fs::path& store, const fs::path& run, const std::string& line, const std::string& version, const ending end,
              const std::int64_t now)
    {
        const run_lock lock(run);
        return lock ? keep_locked(store, run, line, version, end, now) : kept::busy;
    }

    std::vector<copy> copies(const fs::path& store)
    {
        std::vector<copy> result;
        std::error_code error;
        for (fs::directory_iterator line(store / "copies", error), end; !error && line != end; line.increment(error))
        {
            if (paths::inspect(line->path()).directory == false) continue;
            std::error_code inner;
            for (fs::directory_iterator it(line->path(), inner), stop; !inner && it != stop; it.increment(inner))
                if (it->path().extension() == L".json")
                    if (auto value = read(it->path())) result.push_back(std::move(*value));
        }
        std::ranges::sort(result, [](const copy& a, const copy& b) { return std::tie(a.made, a.id) > std::tie(b.made, b.id); });
        return result;
    }

    bool intact(const fs::path& store, const copy& value)
    {
        return std::ranges::all_of(value.files, [&](const file& item) { return blob_intact(store, item); });
    }

    bool recover(const fs::path& run, const fs::path& work)
    {
        if (look(work) == found::nothing) return true;
        const run_lock lock(run);
        return lock && undo(run, work);
    }

    std::string put_back(const fs::path& store, const fs::path& run, const fs::path& work, const std::string& line,
                         const std::string& id, const std::string& version, const std::int64_t now)
    {
        const run_lock lock(run);
        if (!lock) return "playing";
        if (!undo(run, work)) return "failed";
        const auto all = copies(store);
        const auto wanted = std::ranges::find(all, id, &copy::id);
        if (wanted == all.end()) return "missing";
        if (!intact(store, *wanted)) return "damaged";
        // An older server may not read what a newer one wrote.
        if (!versions::valid_version(version) || release_channel::compare(wanted->version, version) > 0) return "newer";
        const auto current = player_files(run);
        if (!current) return "keep";
        if (*current == wanted->files) return {};
        if (!current->empty())
        {
            const auto result = keep_locked(store, run, line, version, ending::replaced, now, id);
            if (result != kept::made && result != kept::unchanged) return "keep";
        }
        const auto space = paths::free_space(run);
        if (!space || *space < wanted->bytes() + reserve_bytes) return "space";

        const auto fail = [&]
        {
            undo(run, work);
            return "failed";
        };
        if (!ready(work / "new") || !ready(work / "old")) return fail();
        std::string names;
        for (const auto& item : wanted->files)
        {
            const auto relative = path_of(item.path);
            const auto input = paths::inspect(blob(store, item.sha256), false, true);
            if (input.error != paths::path_error::none || !copy_file(input, work / "new", relative)) return fail();
            const auto written = paths::inspect(work / "new" / relative, false, true);
            if (written.error != paths::path_error::none || written.length != item.size || paths::sha256(written) != item.sha256) return fail();
            names += item.path + '\n';
        }
        {
            const auto folder = paths::inspect(work);
            if (names.size() > record_limit || !paths::atomically_write(folder, "list", names)) return fail();
        }
        const auto step = [&](const fs::path& from, const fs::path& to, const std::string& path)
        {
            const auto relative = path_of(path);
            return ready((to / relative).parent_path()) && move(from / relative, to / relative);
        };
        if (!std::ranges::all_of(*current, [&](const file& item) { return step(run, work / "old", item.path); }) ||
            !std::ranges::all_of(wanted->files, [&](const file& item) { return step(work / "new", run, item.path); }) ||
            player_files(run) != wanted->files || !DeleteFileW(paths::extended(work / "list").c_str())) return fail();
        remove_tree(work);
        return {};
    }
}
