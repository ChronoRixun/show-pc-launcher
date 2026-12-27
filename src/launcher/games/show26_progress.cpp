#include "std_include.hpp"
#include "show26_progress.hpp"
#include "show26_careers.hpp"
#include "show26_run_lock.hpp"

#include "show23/input_paths.hpp"
#include "tools/archive.hpp"
#include "updater/release_channel.hpp"

#include <utils/finally.hpp>
#include <utils/retry_access.hpp>
#include <utils/string.hpp>
#include <versions/records.hpp>

#include <rapidjson/document.h>
#include <rapidjson/prettywriter.h>

#include <algorithm>
#include <array>
#include <format>
#include <fstream>
#include <map>
#include <mutex>
#include <ranges>
#include <set>
#include <sstream>
#include <utility>

namespace show26_progress
{
    namespace
    {
        namespace paths = show23::input_paths;
        using show26::byte_lock;
        using show26::run_lock;

        // Names in lower case; carry26.py has the same lists.
        constexpr std::array save_folders{"_sd", "_sd_mem", "_sd_backup", "_trophy"};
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

        // A file below _sd, _sd_mem or _sd_backup, by its path in the run. PLYA is the player's name and SETT the
        // settings: every start makes them.
        bool counts(const std::string_view lower)
        {
            return !lower.starts_with("_sd/kept/") && lower != "_sd/savedata.blocks" && lower != "_sd/savedata.param" &&
                !lower.starts_with("_sd/savedata/plya") && !lower.starts_with("_sd/savedata/sett");
        }

        bool progress_state(const std::string_view lower)
        {
            return lower.starts_with("dd-state.") && lower.ends_with(".json");
        }

        // The game's own save keeper has the last complete version of each save in there. It belongs to the game:
        // not progress of its own, never copied, never touched.
        constexpr std::string_view keeper = "_sd/kept/";

        bool digest(const std::string_view value)
        {
            return value.size() == 64 && value.find_first_not_of("0123456789abcdef") == value.npos;
        }

        bool plain_id(const std::string_view value)
        {
            return !value.empty() && value.size() <= 64 && value.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyz-") == value.npos;
        }

        fs::path store_lock(const fs::path& store) { return store / ".lock"; }
        constexpr unsigned store_tries = 200; // 20 seconds: another launcher's copy is done long before

        const char* name(const ending value)
        {
            return std::array{"closed", "stopped", "crashed"}[static_cast<std::size_t>(value)];
        }

        std::optional<ending> ending_of(const std::string_view value)
        {
            for (const auto end : {ending::closed, ending::stopped, ending::crashed})
                if (value == name(end)) return end;
            return std::nullopt;
        }

        fs::path blob(const fs::path& store, const std::string& sha256)
        {
            return store / "files" / sha256;
        }

        enum class condition { whole, damaged, unclear }; // unclear: can't be read right now
        condition blob_condition(const fs::path& store, const file& value, const bool remember = false)
        {
            const auto path = blob(store, value.sha256);
            const auto there = paths::inspect(path, true, true);
            if (there.error != paths::path_error::none) return condition::unclear;
            if (!there.present || there.directory || there.links != 1 || there.length != value.size) return condition::damaged;
            const auto verify = [&] {
                const auto hash = paths::sha256(there);
                return !hash ? condition::unclear : *hash == value.sha256 ? condition::whole : condition::damaged;
            };
            if (!remember) return verify();

            // Only the page remembers checks across polls. Deleting and restoring copies always read the bytes again.
            struct checked_blob
            {
                std::uint64_t size;
                FILETIME written;
                condition state;
            };
            static std::mutex mutex;
            static std::map<fs::path, checked_blob> cache;
            BY_HANDLE_FILE_INFORMATION info{};
            if (!GetFileInformationByHandle(there.pins.back().get(), &info)) return condition::unclear;
            std::lock_guard lock(mutex);
            const auto found = cache.find(path);
            if (found != cache.end() && found->second.size == there.length &&
                CompareFileTime(&found->second.written, &info.ftLastWriteTime) == 0) return found->second.state;
            const auto state = verify();
            if (state != condition::unclear) cache.insert_or_assign(path, checked_blob{there.length, info.ftLastWriteTime, state});
            return state;
        }

        bool blob_intact(const fs::path& store, const file& value)
        {
            return blob_condition(store, value) == condition::whole;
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
            return paths::move_finished(paths::extended(from), paths::extended(to));
        }

        // An inspected path stays open, so nothing can move or delete it. This only answers and lets go.
        enum class found { nothing, file, folder, unclear };
        found look(const fs::path& path)
        {
            const auto there = paths::inspect(path, true);
            if (there.error == paths::path_error::not_directory) return found::nothing; // a file is where its folder would be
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
            return utils::replace_file(paths::extended(stage).c_str(), paths::extended(blob(store, value.sha256)).c_str());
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
            writer.Key("number");
            writer.Uint64(value.number);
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

        std::optional<copy> parse(const fs::path& path, const std::string& json)
        {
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
                number = doc.FindMember("number"),
                files = doc.FindMember("files");
            const auto end = ending_of(text(doc, "ending"));
            if (schema == doc.MemberEnd() || !schema->value.IsUint() || schema->value.GetUint() != 1 || text(doc, "game") != "show26" ||
                made == doc.MemberEnd() || !made->value.IsInt64() || number == doc.MemberEnd() || !number->value.IsUint64() ||
                sound == doc.MemberEnd() || !sound->value.IsBool() || !end ||
                files == doc.MemberEnd() || !files->value.IsArray() || files->value.Empty() || files->value.Size() > file_limit)
                return std::nullopt;
            copy result{text_of(path.parent_path().filename()), text_of(path.stem()), text(doc, "version"), made->value.GetInt64(), number->value.GetUint64(), *end,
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

        bool json_object(const fs::path& path)
        {
            const auto json = versions::read_record(path, 64 * 1024 * 1024);
            rapidjson::Document doc;
            doc.Parse<rapidjson::kParseIterativeFlag>(json.data(), json.size());
            return !doc.HasParseError() && doc.IsObject() && !doc.ObjectEmpty();
        }

        // The Diamond Dynasty progress has to be one whole JSON object, and no save that held something in the
        // copy before may be empty or gone: that happens when a program is ended while it writes. A player can
        // delete a save, too, so this is compared with the newest copy only and the one after it is good again.
        bool looks_whole(const fs::path& run, const std::vector<file>& files, const std::vector<copy>& earlier)
        {
            if (!earlier.empty())
                for (const auto& before : earlier.front().files)
                {
                    const auto lower = utils::string::to_lower(before.path);
                    const bool save = lower == "dd-state.json" || std::ranges::any_of(save_folders,
                        [&](const std::string_view folder) { return lower.starts_with(std::string(folder) + "/"); });
                    if (!before.size || !save || lower.starts_with(keeper)) continue;
                    const auto now = std::ranges::find(files, before.path, &file::path);
                    if (now == files.end() || !now->size) return false;
                }
            return std::ranges::all_of(files, [&](const file& item)
            {
                return !progress_state(utils::string::to_lower(item.path)) || json_object(run / path_of(item.path));
            });
        }

        // Whether every file of a copy is there with its hash. Each one is read once, however many copies have it.
        class conditions
        {
        public:
            explicit conditions(const fs::path& store, const bool remember = false) : store_(store), remember_(remember) {}
            condition operator()(const copy& value)
            {
                auto result = condition::whole;
                for (const auto& item : value.files)
                {
                    const auto now = (*this)(item);
                    if (now == condition::damaged) return now;
                    if (now == condition::unclear) result = now;
                }
                return result;
            }
            condition operator()(const file& item)
            {
                const auto [entry, added] = known_.try_emplace({item.sha256, item.size});
                if (added) entry->second = blob_condition(store_, item, remember_);
                const auto state = entry->second;
                if (state == condition::unclear) known_.erase(entry);
                return state;
            }

        private:
            const fs::path& store_;
            const bool remember_;
            std::map<std::pair<std::string, std::uint64_t>, condition> known_;
        };

        constexpr std::array save_kinds{"carr", "fran", "plyf", "rost", "cply", "cteam", "logo", "stad", "slid"};
        constexpr std::string_view savedata = "_sd/savedata/";

        bool real_kind(const std::string_view name)
        {
            if (name.size() <= 16 || name.substr(name.size() - 16).find_first_not_of("0123456789abcdef") != name.npos) return false;
            return std::ranges::find(save_kinds, name.substr(0, name.size() - 16)) != save_kinds.end();
        }

        bool earned_trophy(const std::string_view path)
        {
            if (!path.starts_with("_trophy/") || !path.ends_with(".txt")) return false;
            const auto name = path.substr(8, path.size() - 12);
            const auto split = name.find('_');
            return split != name.npos && split != 0 && split + 1 < name.size() &&
                name.substr(0, split).find_first_not_of("0123456789") == name.npos &&
                name.substr(split + 1).find_first_not_of("0123456789") == name.npos;
        }

        enum class contents { real, unclear, nothing };

        contents team_in(const fs::path& store, const file& item)
        {
            constexpr std::array keys{"version", "starting_stubs", "welcome_claimed", "packs", "next_pack_id", "owned_items", "no_sell_items"};
            constexpr std::array cards{"541001", "541002", "541003", "541004"};
            if (!item.size || item.size > 64 * 1024 * 1024) return contents::real;
            const auto text = versions::read_record(blob(store, item.sha256), 64 * 1024 * 1024);
            if (text.size() != item.size) return contents::unclear;
            rapidjson::Document doc;
            doc.Parse<rapidjson::kParseIterativeFlag | rapidjson::kParseValidateEncodingFlag>(text.data(), text.size());
            if (doc.HasParseError() || !doc.IsObject()) return contents::real;
            for (auto member = doc.MemberBegin(); member != doc.MemberEnd(); ++member)
            {
                const std::string_view key(member->name.GetString(), member->name.GetStringLength());
                if (std::ranges::find(keys, key) == keys.end()) return contents::real;
                if (key != "owned_items") continue;
                if (!member->value.IsObject()) return contents::real;
                for (auto card = member->value.MemberBegin(); card != member->value.MemberEnd(); ++card)
                    if (std::ranges::find(cards, std::string_view(card->name.GetString(), card->name.GetStringLength())) == cards.end())
                        return contents::real;
            }
            return contents::nothing;
        }

        // Check names first, then verify empty records and candidates for the page.
        contents names_in(const fs::path& store, const copy& value, conditions& check)
        {
            auto result = contents::nothing;
            for (const auto& item : value.files)
            {
                const auto path = utils::string::to_lower(item.path);
                if (path.starts_with(keeper)) continue;
                if (item.size && earned_trophy(path)) return contents::real;
                if (path == "dd-state.json")
                {
                    const auto team = team_in(store, item);
                    if (team == contents::real) return team;
                    if (team == contents::unclear) result = team;
                }
                else if (progress_state(path)) result = contents::unclear;
                if (path.starts_with(savedata))
                {
                    const auto name = std::string_view(path).substr(savedata.size());
                    if (name.starts_with("plya") || name.starts_with("sett")) continue;
                    const auto slash = name.find('/');
                    if (item.size && slash != name.npos && name.substr(slash + 1) == "save_000" &&
                        real_kind(name.substr(0, slash))) return contents::real;
                    result = contents::unclear;
                }
                else if ((path.starts_with("_sd/") && path != "_sd/savedata.blocks" && path != "_sd/savedata.param") ||
                    path.starts_with("_sd_mem/") || path.starts_with("_sd_backup/")) result = contents::unclear;
            }
            // Only a verified copy can be discarded as empty. Old keeper files are skipped on restore.
            if (result == contents::nothing)
                for (const auto& item : value.files)
                    if (!utils::string::to_lower(item.path).starts_with(keeper) && check(item) != condition::whole)
                        return contents::unclear;
            return result;
        }

        // The saves in a copy, each by its folder below _sd/savedata: careers, franchises, sliders. Not the
        // player's name and the settings, which every start makes. And the Diamond Dynasty progress.
        // `proven`: META holds the SHA-256 of SAVE_000, the progress is a whole JSON object. `present`: there is
        // something. `likely`, for the page: like proven, but if nothing in the copy fits, the name and the settings
        // neither, a game update has changed the check, and having a save is enough.
        enum class having { present, likely, proven };
        struct found_saves
        {
            std::set<std::string> names;
            bool unclear{}; // something that would prove a save can't be read right now
        };
        found_saves saves_of(const fs::path& store, const copy& value, const having how, conditions& check)
        {
            struct parts { const file* save{}; const file* meta{}; bool other{}; };
            std::map<std::string, parts> folders;
            found_saves result;
            const auto readable = [&](const file& item)
            {
                const auto now = check(item);
                result.unclear |= now == condition::unclear;
                return now == condition::whole;
            };
            for (const auto& item : value.files)
            {
                const auto lower = utils::string::to_lower(item.path);
                // An incomplete copy can still have the whole team.
                if (item.size && lower == "dd-state.json" &&
                    (how == having::present || value.sound || (readable(item) && json_object(blob(store, item.sha256)))))
                    result.names.insert("dd-state");
                if (!item.size || !lower.starts_with(savedata)) continue;
                const auto rest = std::string_view(lower).substr(savedata.size());
                const auto slash = rest.find('/');
                if (slash == rest.npos) continue;
                const auto leaf = rest.substr(slash + 1);
                if (leaf == "save_000") folders[std::string(rest.substr(0, slash))].save = &item;
                else if (leaf == "meta") folders[std::string(rest.substr(0, slash))].meta = &item;
                else if (leaf.starts_with("save_")) folders[std::string(rest.substr(0, slash))].other = true;
            }
            const auto fits = [&](const parts& found)
            {
                if (!found.save || !found.meta || found.meta->size != 32 || !readable(*found.meta)) return false;
                std::array<unsigned char, 32> bytes{};
                std::ifstream input(paths::extended(blob(store, found.meta->sha256)), std::ios::binary);
                if (!input.read(reinterpret_cast<char*>(bytes.data()), bytes.size())) return !(result.unclear = true);
                std::string text;
                for (const auto byte : bytes) text += std::format("{:02x}", byte);
                return text == found.save->sha256;
            };
            const bool any = how == having::present ||
                (how == having::likely && std::ranges::none_of(folders, [&](const auto& folder) { return fits(folder.second); }));
            for (const auto& [name, found] : folders)
                if (!name.starts_with("plya") && !name.starts_with("sett") &&
                    ((found.save && (any || fits(found))) || (found.other && how == having::present))) result.names.insert(name);
            return result;
        }

        struct last_copies
        {
            std::set<std::string> whole;   // for every save that the newest copy lacks: the newest whole copy that has it
            std::set<std::string> unclear; // could be one, but can't be read right now
        };

        // `trusted`: the newest copy can be put back itself, so what it has is still there.
        last_copies last_of_lost(const fs::path& store, const std::vector<copy>& line, const having how, const bool trusted, conditions& check)
        {
            last_copies result;
            if (line.empty()) return result;
            std::set<std::string> there, aside;
            if (trusted)
            {
                there = saves_of(store, line.front(), how, check).names;
                // Start over sets the progress aside under another name: that is no loss.
                for (const auto& item : line.front().files)
                    if (const auto lower = utils::string::to_lower(item.path); progress_state(lower) && lower.find(".before-reset-") != lower.npos)
                        aside.insert(item.sha256);
            }
            for (const auto& value : line | std::views::drop(1))
            {
                auto [more, unclear] = saves_of(store, value, how, check);
                if (unclear) result.unclear.insert(value.id);
                std::erase_if(more, [&](const std::string& save) { return there.contains(save); });
                const auto state = std::ranges::find(value.files, "dd-state.json", &file::path);
                if (state != value.files.end() && aside.contains(state->sha256)) more.erase("dd-state");
                if (more.empty()) continue;
                const auto now = check(value);
                if (now == condition::unclear) result.unclear.insert(value.id);
                if (now != condition::whole) continue;
                result.whole.insert(value.id);
                there.merge(more);
            }
            return result;
        }

        std::vector<copy> of_line(const std::vector<copy>& all, const std::string& line)
        {
            std::vector<copy> result;
            std::ranges::copy_if(all, std::back_inserter(result), [&](const copy& value) { return value.line == line; });
            return result;
        }

        // Every readable copy, newest first. nullopt when a record or a folder can't be read right now: then
        // nobody can say which copy is the newest or which files are needed. A record that can be read but
        // isn't one of ours is left alone.
        std::optional<std::vector<copy>> inventory(const fs::path& store)
        {
            std::vector<copy> result;
            const auto root = look(store / "copies");
            if (root == found::nothing) return result;
            if (root != found::folder) return std::nullopt;
            std::error_code error;
            for (fs::directory_iterator line(store / "copies", error), end; !error && line != end; line.increment(error))
            {
                const auto kind = look(line->path());
                if (kind == found::unclear) return std::nullopt;
                if (kind != found::folder) continue;
                std::error_code inner;
                for (fs::directory_iterator it(line->path(), inner), stop; !inner && it != stop; it.increment(inner))
                {
                    if (it->path().extension() != L".json") continue;
                    const auto pinned = paths::inspect(it->path(), false, true); // nobody can lock it while it is read
                    if (pinned.error != paths::path_error::none) return std::nullopt;
                    if (!pinned.length || pinned.length > record_limit) continue;
                    const auto json = versions::read_record(it->path(), record_limit);
                    if (json.empty()) return std::nullopt; // a program can also lock only the content
                    if (auto value = parse(it->path(), json)) result.push_back(std::move(*value));
                }
                if (inner) return std::nullopt;
            }
            if (error) return std::nullopt;
            std::ranges::sort(result, [](const copy& a, const copy& b) { return std::tie(a.number, a.id) > std::tie(b.number, b.id); });
            return result;
        }

        void prune(const fs::path& store, const std::string& made)
        {
            const auto known_copies = inventory(store);
            if (!known_copies) return;
            const auto& all = *known_copies;
            conditions check(store);
            std::map<std::string, std::size_t> good, other;
            std::set<std::string> kept_empty;
            std::map<std::string, std::set<std::string>> lost;
            for (const auto& value : all)
            {
                if (lost.contains(value.line)) continue;
                const auto line = of_line(all, value.line);
                // Only a proven save lets go of the last proven one before it. Beside that, the last copy with one
                // that can't be proven stays when the save is gone altogether. So the page's guess decides nothing here.
                const bool trusted = check(value) == condition::whole;
                auto& stay = lost[value.line];
                for (const auto how : {having::present, having::likely, having::proven})
                {
                    auto last = last_of_lost(store, line, how, trusted, check);
                    stay.merge(last.whole);
                    stay.merge(last.unclear);
                }
            }
            for (const auto& value : all)
            {
                bool stays{};
                if (names_in(store, value, check) == contents::nothing)
                    stays = kept_empty.insert(value.line).second;
                else if (value.good())
                {
                    auto& count = good[value.line];
                    stays = count < kept_good;
                    // A damaged one stays as long as there is room, but the ten behind it are ten whole ones.
                    if (stays && check(value) == condition::whole) ++count;
                }
                else
                    stays = other[value.line]++ < kept_other;
                // The last copy with a save that has disappeared since stays until the save is back.
                stays |= value.id == made || lost[value.line].contains(value.id);
                if (!stays) DeleteFileW(paths::extended(store / "copies" / value.line / (value.id + ".json")).c_str());
            }
            // A copy this launcher can't read may still need its files.
            std::error_code error;
            std::size_t records{};
            for (fs::recursive_directory_iterator it(paths::extended(store / "copies"), error), end; !error && it != end; it.increment(error))
                records += it->path().extension() == L".json";
            const auto left = inventory(store);
            if (error || !left || records != left->size()) return;
            std::set<std::string> used;
            for (const auto& value : *left) for (const auto& item : value.files) used.insert(item.sha256);
            for (fs::directory_iterator it(paths::extended(store / "files"), error), end; !error && it != end; it.increment(error))
            {
                const auto leaf = text_of(it->path().filename());
                if (used.contains(leaf) || !(digest(leaf) || leaf.starts_with(".new-"))) continue;
                DeleteFileW(it->path().c_str());
            }
        }

        kept keep_locked(const fs::path& store, const fs::path& run, const std::string& line, const std::string& version, const ending end,
                         const std::int64_t now)
        {
            // Half put back: neither the old progress nor the new. Or a career is being changed and may be missing.
            if (look(work_folder(run)) != found::nothing || show26_careers::under_way(run)) return kept::busy;
            const auto files = player_files(run);
            if (!files) return kept::busy;
            if (!has_progress(run)) return kept::nothing;
            const auto known_copies = inventory(store);
            if (!known_copies) return kept::failed;
            const auto& all = *known_copies;
            const auto earlier = of_line(all, line);
            if (!earlier.empty() && earlier.front().files == *files && intact(store, earlier.front())) return kept::unchanged;
            if (!plain_id(line) || !versions::valid_version(version) || !ready(store / "files") || !ready(store / "copies" / line)) return kept::failed;
            std::uint64_t bytes{};
            for (const auto& item : *files) bytes += item.size;
            const auto space = paths::free_space(store);
            if (!space) return kept::failed;
            if (*space < bytes + reserve_bytes) return kept::space;
            copy value{line, std::format("{}-{}", now, versions::request_id()), version, now,
                all.empty() ? 1 : all.front().number + 1, end, true, *files};
            value.sound = looks_whole(run, *files, earlier);
            for (const auto& item : *files) if (!store_file(store, run, item)) return kept::failed;
            // The same again: nothing was written meanwhile.
            if (player_files(run) != files) return kept::busy;
            const auto folder = paths::inspect(store / "copies" / line);
            if (folder.error != paths::path_error::none || !folder.directory ||
                !paths::atomically_write(folder, value.id + ".json", record(value), paths::write_policy::create_only)) return kept::failed;
            const auto written = folder.path / (value.id + ".json");
            if (!parse(written, versions::read_record(written, record_limit))) return kept::failed;
            prune(store, value.id);
            return kept::made;
        }

        // Leftovers beside the run: staged files, and what a finished change replaced. Only names that leftover()
        // makes; a player's own "run.progress-backup" stays.
        void tidy(const fs::path& run)
        {
            const auto prefix = work_folder(run).filename().wstring() + L"-";
            std::vector<fs::path> leftovers;
            std::error_code error;
            for (fs::directory_iterator it(run.parent_path(), error), end; !error && it != end; it.increment(error))
            {
                const auto name = it->path().filename().wstring();
                if (name.starts_with(prefix) && name.size() == prefix.size() + 16 &&
                    name.find_first_not_of(L"0123456789abcdef", prefix.size()) == name.npos) leftovers.push_back(it->path());
            }
            for (const auto& path : leftovers) remove_tree(path);
        }

        // A file goes where a folder was, and that folder is empty by now. One with a file in it stays, and the move fails.
        bool move_into(const fs::path& from, const fs::path& root, const fs::path& relative)
        {
            const auto target = root / relative;
            if (look(target) == found::folder)
            {
                std::vector<fs::path> folders{target};
                std::error_code error;
                for (fs::recursive_directory_iterator it(target, error), end; !error && it != end; it.increment(error))
                    if (it->is_directory()) folders.push_back(it->path());
                    else return false;
                if (error) return false;
                for (const auto& folder : folders | std::views::reverse)
                    if (!RemoveDirectoryW(paths::extended(folder).c_str())) return false;
            }
            return ready(target.parent_path()) && move(from, target);
        }

        // Every file below a folder, relative to it. nullopt when it can't be read.
        std::optional<std::vector<fs::path>> files_below(const fs::path& folder)
        {
            std::vector<fs::path> result;
            const auto kind = look(folder);
            if (kind == found::nothing) return result;
            if (kind != found::folder) return std::nullopt;
            std::error_code error;
            for (fs::recursive_directory_iterator it(folder, error), end; !error && it != end; it.increment(error))
                if (!it->is_directory()) result.push_back(it->path().lexically_relative(folder));
            return error ? std::nullopt : std::optional(std::move(result));
        }

        // The files in the run that count as progress (has_progress). nullopt when they can't be read.
        std::optional<std::vector<fs::path>> progress_files(const fs::path& run)
        {
            std::vector<fs::path> result;
            std::error_code error;
            for (fs::directory_iterator it(run, error), end; !error && it != end; it.increment(error))
                if (progress_state(utils::string::to_lower(text_of(it->path().filename())))) result.push_back(it->path().filename());
            if (error) return std::nullopt;
            for (const auto* folder : {"_sd", "_sd_mem", "_sd_backup"})
            {
                const auto files = files_below(run / folder);
                if (!files) return std::nullopt;
                for (const auto& relative : *files)
                    if (counts(utils::string::to_lower(text_of(folder / relative)))) result.push_back(folder / relative);
            }
            return result;
        }

        fs::path leftover(const fs::path& run)
        {
            auto path = work_folder(run);
            path += "-" + versions::request_id();
            return path;
        }

        // Whether each of these files is in the store with the same content, whichever copy has it. Everything that
        // Put it back has brought is. nullopt when that can't be read right now.
        std::optional<bool> all_stored(const fs::path& store, const fs::path& root, const std::vector<fs::path>& files)
        {
            const auto all = inventory(store);
            if (!all) return std::nullopt;
            for (const auto& relative : files)
            {
                const auto item = paths::inspect(root / relative, false, true);
                const auto hash = paths::sha256(item);
                if (!hash) return std::nullopt;
                const file value{text_of(relative), *hash, item.length};
                if (std::ranges::none_of(*all, [&](const copy& one) { return std::ranges::find(one.files, value) != one.files.end(); }))
                    return false;
                const auto state = blob_condition(store, value);
                if (state != condition::whole) return state == condition::unclear ? std::nullopt : std::optional(false);
            }
            return true;
        }

        // The work folder appears complete, by one rename: "new" with every file of the copy, an empty "old" for
        // what the run had, and "list" with the copy's names. While it exists the run is neither one nor the
        // other. Another rename takes it away, after everything is in place or everything is back.
        // The game can have been started meanwhile, past the launcher. So progress in the run that isn't in the
        // store has been made since: then the run stays as it is (`played`). And the work folder is deleted only when
        // everything that was taken out again is in the store, else it stays beside the run under a name of its own.
        bool undo(const fs::path& store, const fs::path& run, bool& played)
        {
            const auto work = work_folder(run);
            const auto there = look(work);
            const auto aside = [&] { return fs::path(work) += "-kept-" + versions::request_id(); };
            if (there == found::folder)
            {
                std::istringstream text(versions::read_record(work / "list", record_limit));
                std::vector<std::string> names;
                for (std::string name; std::getline(text, name);) names.push_back(std::move(name));
                if (names.size() < 2 || names.back() != std::format("*{}", names.size() - 1)) return false; // not readable now
                names.pop_back();
                std::error_code error;
                std::vector<fs::path> taken;
                for (fs::recursive_directory_iterator it(work / "old", error), end; !error && it != end; it.increment(error))
                    if (it->is_regular_file()) taken.push_back(it->path().lexically_relative(work / "old"));
                if (error) return false;
                const auto progress = progress_files(run);
                const auto known = progress ? all_stored(store, run, *progress) : std::nullopt;
                if (!known) return false;
                if (!*known)
                {
                    if (!move(work, aside())) return false;
                    played = true;
                    tidy(run);
                    return true;
                }
                // First what was put in goes out again, then what was taken out comes back. Each step can be repeated.
                for (const auto& name : names)
                {
                    const auto relative = path_of(name);
                    const auto target = paths::relative_child(run, relative);
                    if (!target) return false;
                    const auto staged = look(work / "new" / relative);
                    if (staged == found::file) continue; // never put in, or out again
                    const auto placed = look(*target);
                    if (staged != found::nothing || placed == found::unclear) return false;
                    if (placed == found::file &&
                        !move_into(*target, work / "new", relative)) return false;
                }
                // A start writes the name and the settings again, where these were. A folder of its own for each try: this
                // can be cut off as well, and the game started again.
                const auto since = work / "since" / versions::request_id();
                for (const auto& relative : taken)
                {
                    if (look(run / relative) == found::file && !move_into(run / relative, since, relative)) return false;
                    if (!move_into(work / "old" / relative, run, relative)) return false;
                }
                const auto out = files_below(work / "new");
                const auto stored = out ? all_stored(store, work / "new", *out) : std::nullopt;
                if (!stored || !move(work, *stored && look(work / "since") == found::nothing ? leftover(run) : aside())) return false;
            }
            else if (there != found::nothing) return false;
            tidy(run);
            return true;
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
        constexpr std::array folders{"_sd", "_sd_mem", "_sd_backup", "_trophy", "download0", "data", "user"};
        constexpr std::array half_written{"_sd_backup_tmp", "_sd_backup_old", "_sd_restore_tmp", "_sd_restore_old"};
        constexpr std::array made_again{"ui_download", "player_default_rosters.zip", "player_live_rosters.zip", "texture_cache.xml", "debug"};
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
        bool state{}, unfinished{};
        for (fs::directory_iterator it(run, error), end; !error && it != end; it.increment(error))
        {
            const auto lower = utils::string::to_lower(text_of(it->path().filename()));
            if (one_of(half_written, lower)) return std::nullopt;
            state |= lower == "dd-state.json";
            unfinished |= lower.starts_with(".dd-state-");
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
                if ((entry.depth() == 0 && lower == "download0" && one_of(made_again, leaf)) || relative == "user/av_contents/content_tmp")
                {
                    entry.disable_recursion_pending();
                    continue;
                }
                if (attributes & FILE_ATTRIBUTE_DIRECTORY)
                {
                    if (entry.depth() == 0 && relative + "/" == keeper) entry.disable_recursion_pending();
                    continue;
                }
                // name.tmp.<number>.<number>, or a trophy file's .txt.tmp: a save that was cut off.
                if (one_of(save_folders, lower) && (leaf.find(".tmp.") != leaf.npos || leaf.ends_with(".txt.tmp"))) return std::nullopt;
                if (!add(entry->path())) return std::nullopt;
            }
            if (error) return std::nullopt;
        }
        // The server swaps a finished file in. Without the real one, the temporary one is all there is.
        if (error || (unfinished && !state)) return std::nullopt;
        std::ranges::sort(result, {}, &file::path);
        return result;
    }

    namespace
    {
        // TITLE, META and SAVE_000, nothing else, and META is the SHA-256 of SAVE_000. What another program holds
        // right now can be whole, so it counts: only a save that is read and doesn't fit is none.
        bool may_be_whole(const fs::path& folder)
        {
            const auto kind = look(folder);
            if (kind != found::folder) return kind == found::unclear;
            std::set<std::string> names;
            std::error_code error;
            for (fs::directory_iterator it(folder, error), end; !error && it != end; it.increment(error))
                names.insert(utils::string::to_lower(text_of(it->path().filename())));
            if (error) return true;
            if (names != std::set<std::string>{"meta", "save_000", "title"}) return false;
            const auto meta = paths::inspect(folder / "META", false, true), save = paths::inspect(folder / "SAVE_000", false, true);
            if (meta.error != paths::path_error::none || save.error != paths::path_error::none) return true;
            if (meta.directory || save.directory || meta.length != 32) return false;
            std::string bytes(32, '\0');
            if (!paths::read_at(meta.pins.back().get(), 0, bytes)) return true;
            std::string text;
            for (const auto byte : bytes) text += std::format("{:02x}", static_cast<unsigned char>(byte));
            const auto hash = paths::sha256(save);
            return !hash || *hash == text;
        }
    }

    // The game deleted a save, or it was cut off, and its save keeper brings the last whole version back at the
    // next start. A name with a dot is something else (deleted by the player, damaged, ...), but for one that a
    // power cut has left half renamed.
    bool keeper_brings_back(const fs::path& run)
    {
        const auto root = run / "_sd" / "kept";
        const auto kind = look(root);
        if (kind == found::nothing || kind == found::file) return false;
        std::set<std::string> names;
        std::error_code error;
        for (fs::directory_iterator it(root, error), end; !error && it != end; it.increment(error))
        {
            auto name = utils::string::to_lower(text_of(it->path().filename()));
            if (name.ends_with(".new") || name.ends_with(".old")) name.resize(name.size() - 4);
            if (name.find('.') == name.npos && !name.starts_with("plya") && !name.starts_with("sett")) names.insert(name);
        }
        if (error) return true; // can't be read: nothing may be put there
        return std::ranges::any_of(names, [&](const std::string& name)
        {
            const auto last = root / path_of(name), fresh = root / path_of(name + ".new"), old = root / path_of(name + ".old");
            return may_be_whole(last) || may_be_whole(fresh) ||
                (look(last) == found::nothing && look(fresh) == found::nothing && may_be_whole(old));
        });
    }

    bool has_progress(const fs::path& run, const bool with_keeper)
    {
        std::error_code error;
        for (fs::directory_iterator it(run, error), end; !error && it != end; it.increment(error))
            if (progress_state(utils::string::to_lower(text_of(it->path().filename()))) &&
                look(it->path()) != found::nothing) return true;
        if (error) return look(run) != found::nothing; // can't be read: nothing may be put there
        for (const auto* folder : {"_sd", "_sd_mem", "_sd_backup"})
        {
            if (look(run / folder) == found::nothing) continue;
            for (fs::recursive_directory_iterator it(run / folder, error), end; !error && it != end; it.increment(error))
            {
                if (it->is_directory()) continue;
                // <kind><number>/...: PLYA is the player's name and SETT the settings. A career or a franchise
                // has a kind of its own.
                const auto name = utils::string::to_lower(text_of(it->path().lexically_relative(run)));
                if (counts(name)) return true;
            }
            if (error) return true;
        }
        // Nothing in savedata: whatever the keeper has comes back.
        return with_keeper && keeper_brings_back(run);
    }

    std::string line_of(const std::string_view launcher_id, const fs::path& install)
    {
        return versions::sha256(std::string(launcher_id) + '\n' +
            utils::string::to_lower(text_of(install.lexically_normal()))).substr(0, 16);
    }

    kept keep(const fs::path& store, const fs::path& run, const std::string& line, const std::string& version, const ending end,
              const std::int64_t now)
    {
        const byte_lock lock(run_lock(run));
        if (!lock) return kept::busy;
        if (!ready(store)) return kept::failed;
        const byte_lock ours(store_lock(store), store_tries);
        return ours ? keep_locked(store, run, line, version, end, now) : kept::failed;
    }

    std::vector<copy> copies(const fs::path& store)
    {
        return inventory(store).value_or(std::vector<copy>{});
    }

    ending unseen(const fs::path& store, const std::string& line)
    {
        return std::ranges::any_of(copies(store), [&](const copy& value) { return value.line == line; }) ? ending::crashed : ending::closed;
    }

    bool newest_has(const fs::path& store, const std::string& line, const std::vector<file>& files)
    {
        const auto mine = of_line(copies(store), line);
        return !mine.empty() && std::ranges::all_of(files, [&](const file& item)
        {
            return std::ranges::find(mine.front().files, item) != mine.front().files.end() && blob_intact(store, item);
        });
    }

    std::set<std::string> with_lost_saves(const fs::path& store, const std::vector<copy>& all, const std::string& line)
    {
        const auto mine = of_line(all, line);
        if (mine.size() < 2) return {};
        conditions check(store, true);
        return last_of_lost(store, mine, having::likely, true, check).whole;
    }

    page_info for_page(const fs::path& store, const std::vector<copy>& all, const std::string& line, const std::string& version)
    {
        page_info page;
        conditions check(store, true);
        page.lost = last_of_lost(store, of_line(all, line), having::likely, true, check).whole;
        std::vector<std::pair<const copy*, contents>> candidates;
        for (const auto& value : all)
        {
            const auto names = names_in(store, value, check);
            if (names == contents::nothing) page.empty.insert(value.id);
            else if (!version.empty() && release_channel::compare(value.version, version) <= 0)
                candidates.emplace_back(&value, names);
        }

        // A candidate that can't be read now comes last. A damaged one could never be put back.
        std::string unreadable;
        for (const auto kind : {contents::real, contents::unclear})
            for (const bool good : {true, false})
                for (auto& [value, names] : candidates)
                {
                    if (names != kind || value->good() != good) continue;
                    auto wanted = *value;
                    std::erase_if(wanted.files, [](const file& item) { return utils::string::to_lower(item.path).starts_with(keeper); });
                    const auto state = check(wanted);
                    if (state == condition::damaged) continue;
                    if (state == condition::unclear)
                    {
                        if (unreadable.empty()) unreadable = value->id;
                        continue;
                    }
                    if (kind == contents::real)
                    {
                        const auto saves = saves_of(store, wanted, having::likely, check);
                        const bool other = std::ranges::any_of(wanted.files, [&](const file& item)
                        {
                            const auto path = utils::string::to_lower(item.path);
                            return (item.size && earned_trophy(path)) || (path == "dd-state.json" && team_in(store, item) == contents::real);
                        });
                        if (!other && !std::ranges::any_of(saves.names, real_kind))
                        {
                            names = contents::unclear;
                            continue;
                        }
                    }
                    page.preferred = value->id;
                    return page;
                }
        page.preferred = unreadable;
        return page;
    }

    bool intact(const fs::path& store, const copy& value)
    {
        return std::ranges::all_of(value.files, [&](const file& item) { return blob_intact(store, item); });
    }

    fs::path work_folder(const fs::path& run)
    {
        auto folder = run;
        folder += ".progress";
        return folder;
    }

    bool recover(const fs::path& store, const fs::path& run, bool* const played)
    {
        if (look(work_folder(run)) == found::nothing) return true;
        const byte_lock lock(run_lock(run));
        bool since{};
        const bool done = lock && undo(store, run, since);
        if (played) *played = done && since;
        return done;
    }

    std::string put_back(const fs::path& store, const fs::path& run, const std::string& id, const std::string& version, const bool with_keeper)
    {
        const byte_lock lock(run_lock(run));
        if (!lock) return "playing";
        if (show26_careers::under_way(run)) return "failed";
        bool played{};
        if (!undo(store, run, played)) return "failed";
        if (has_progress(run, with_keeper)) return "progress";
        if (!paths::inspect(store, true).directory) return "missing";
        const byte_lock ours(store_lock(store), store_tries);
        if (!ours) return "failed";
        const auto all = copies(store);
        const auto chosen = std::ranges::find(all, id, &copy::id);
        if (chosen == all.end()) return "missing";
        // An earlier launcher copied the keeper's folder as well. What is there now stays.
        std::optional wanted(*chosen);
        std::erase_if(wanted->files, [](const file& item) { return utils::string::to_lower(item.path).starts_with(keeper); });
        if (!intact(store, *wanted)) return "damaged";
        // An older server may not read what a newer one wrote.
        if (!versions::valid_version(version) || release_channel::compare(wanted->version, version) > 0) return "newer";
        // What a start without playing has left makes room, except for a setting that the copy doesn't have.
        auto current = player_files(run);
        if (!current) return "failed";
        auto expected = wanted->files;
        const auto setting = std::ranges::find(*current, "unlock-all-cards.json", &file::path);
        if (setting != current->end() && std::ranges::find(expected, setting->path, &file::path) == expected.end())
        {
            expected.push_back(*setting);
            std::ranges::sort(expected, {}, &file::path);
            current->erase(setting);
        }
        const auto space = paths::free_space(run);
        if (!space || *space < wanted->bytes() + reserve_bytes) return "space";

        const auto staging = leftover(run), work = work_folder(run);
        const auto stage = [&](const file& item)
        {
            const auto relative = path_of(item.path);
            const auto input = paths::inspect(blob(store, item.sha256), false, true);
            if (input.error != paths::path_error::none || !copy_file(input, staging / "new", relative)) return false;
            const auto written = paths::inspect(staging / "new" / relative, false, true);
            return written.error == paths::path_error::none && written.length == item.size && paths::sha256(written) == item.sha256;
        };
        const auto write_list = [&]
        {
            std::string names;
            for (const auto& item : wanted->files) names += item.path + '\n';
            names += std::format("*{}\n", wanted->files.size());
            return names.size() <= record_limit && paths::atomically_write(paths::inspect(staging), "list", names);
        };
        const auto step = [&](const fs::path& from, const fs::path& to, const std::string& path)
        {
            const auto relative = path_of(path);
            return move_into(from / relative, to, relative);
        };
        const bool placed = ready(staging / "new") && ready(staging / "old") && std::ranges::all_of(wanted->files, stage) &&
            write_list() && move(staging, work) &&
            std::ranges::all_of(*current, [&](const file& item) { return step(run, work / "old", item.path); }) &&
            std::ranges::all_of(wanted->files, [&](const file& item) { return step(work / "new", run, item.path); }) &&
            player_files(run) == expected && move(work, leftover(run));
        undo(store, run, played); // takes everything back, or only tidies up
        return placed ? "" : "failed";
    }
}
