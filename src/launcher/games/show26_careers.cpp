#include "std_include.hpp"
#include "show26_careers.hpp"
#include "show26_progress.hpp"
#include "show26_run_lock.hpp"

#include "show23/input_paths.hpp"
#include "tools/archive.hpp"

#include <utils/cryptography.hpp>
#include <utils/finally.hpp>
#include <utils/retry_access.hpp>
#include <utils/string.hpp>
#include <versions/records.hpp>

#include <rapidjson/document.h>
#include <rapidjson/writer.h>

#include <TlHelp32.h>
#include <miniz.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <format>
#include <map>
#include <set>
#include <utility>

// THE RULE: only a click moves a career, a checked copy is put aside before anything moves, nothing is ever deleted.
// 1. An entry counts if something has moved ("old" is in it, or "new" has left it) or it is finished. Whenever the
//    launcher looks, and right before Play: if the place holds what the newest open entry was to bring there, it is
//    finished; if it holds what was there before, nothing was changed and it no longer counts. Only a mark in the entry
//    is written. What it is and what it takes back is in the entry's name, so no lost file can change that.
// 2. Undo leads to the career from before the newest Set that counts and that no finished Undo has ended: every
//    interrupted one, and of the finished ones only the very latest. An interrupted Undo is no target.
// 3. The page says something only if the newest entry that counts isn't finished and the place holds neither the
//    career from before nor the one it was meant to get.
namespace show26_careers
{
    namespace
    {
        namespace paths = show23::input_paths;
        using namespace std::chrono_literals;

        constexpr std::array names{"TITLE", "META", "SAVE_000"};
        enum { title, meta, save };
        constexpr std::size_t packed_limit = 32 * 1024 * 1024; // a career has 1.7 to 3.5 MB
        constexpr std::size_t title_limit = 64 * 1024;
        constexpr std::size_t careers_limit = 500;
        constexpr std::size_t files_limit = 100; // in one folder. A career has three
        constexpr std::uint64_t reserve_bytes = 64ull * 1024 * 1024;
        constexpr auto first_record = "change.json";
        constexpr auto second_record = "change-2.json"; // the same once more: one lost file changes nothing
        constexpr auto done_name = "done", unchanged_name = "unchanged"; // marks: only that they are there counts

        using hashes = std::array<std::string, names.size()>; // no title: it was missing. The game writes that one anew

        // ---- the folders ----

        bool career_id(const std::string_view name)
        {
            return name.size() == 20 && name.starts_with("CARR") && name.find_first_not_of("0123456789ABCDEF", 4) == name.npos;
        }

        fs::path saves(const fs::path& run) { return run / "_sd" / "savedata"; }

        fs::path beside(const fs::path& run, const std::string& ending)
        {
            auto folder = run;
            folder += ending;
            return folder;
        }

        fs::path undo_folder(const fs::path& run, const std::string& id) { return beside(run, ".tokens-undo") / id; }

        // An inspected path stays open, so nothing can move it. This only answers and lets go.
        enum class found { nothing, file, folder, unclear };
        found look(const fs::path& path)
        {
            const auto there = paths::inspect(path, true);
            if (there.error == paths::path_error::not_directory) return found::nothing;
            return there.error != paths::path_error::none ? found::unclear : !there.present ? found::nothing :
                there.directory ? found::folder : found::file;
        }

        bool ready(const fs::path& path)
        {
            const auto folder = paths::ensure_directory(path);
            return folder.directory && folder.error == paths::path_error::none;
        }

        bool move(const fs::path& from, const fs::path& to)
        {
            return paths::move_finished(paths::extended(from), paths::extended(to));
        }

        // The names in a folder; nullopt when it can't be read or has more than `limit`.
        std::optional<std::vector<std::string>> entries(const fs::path& folder, const std::size_t limit)
        {
            std::vector<std::string> result;
            std::error_code error;
            for (fs::directory_iterator it(paths::extended(folder), error), end; !error && it != end; it.increment(error))
            {
                if (result.size() == limit) return std::nullopt;
                result.push_back(utils::string::path_to_utf8(it->path().filename()));
            }
            return error ? std::nullopt : std::optional(std::move(result));
        }

        // ---- is the game closed? ----

        // A process whose program lies in the run. One that has the game's name but not a path we may read counts.
        bool game_runs(const fs::path& run)
        {
            const paths::handle processes(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
            PROCESSENTRY32W entry{};
            entry.dwSize = sizeof(entry);
            if (!processes || !Process32FirstW(processes.get(), &entry)) return true;
            const auto folder = paths::inspect(run, true);
            std::wstring image(32768, L'\0');
            do
            {
                const auto name = utils::string::to_lower(utils::string::convert(std::wstring(entry.szExeFile)));
                const bool named = name == "app.exe" || (name.starts_with("app-") && name.ends_with(".exe"));
                const paths::handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID));
                if (!process)
                {
                    if (named && GetLastError() != ERROR_INVALID_PARAMETER) return true; // that error: it has ended meanwhile
                    continue;
                }
                auto length = static_cast<DWORD>(image.size());
                if (!QueryFullProcessImageNameW(process.get(), 0, image.data(), &length))
                {
                    // One that has ended stays in the list, without a path, as long as another program holds on to it.
                    DWORD code{};
                    if (named && (!GetExitCodeProcess(process.get(), &code) || code == STILL_ACTIVE)) return true;
                    continue;
                }
                std::wstring_view path(image.data(), length);
                if (path.starts_with(L"\\\\?\\")) path.remove_prefix(4);
                if (paths::contains(run, fs::path(path)) || paths::contains(folder.path, fs::path(path))) return true;
            } while (Process32NextW(processes.get(), &entry));
            return GetLastError() != ERROR_NO_MORE_FILES;
        }

        // While this is held and true, the game is closed: its start script can't use the run, and its save keeper
        // can't take the saves for its own. The keeper's lock files are only opened, never made or deleted.
        class closed_game
        {
        public:
            explicit closed_game(const fs::path& run)
            {
                if (look(run) == found::nothing) { closed_ = true; return; }
                lock_.emplace(show26::run_lock(run), 10);
                if (!*lock_ || game_runs(run)) return;
                for (const auto* name : {L"_sd/kept/keeper.lock", L"logs/save-keeper.lock"})
                {
                    const auto path = paths::extended(run / name);
                    const auto error = utils::retry_access(std::chrono::steady_clock::now() + 1s, [&]() -> DWORD
                    {
                        paths::handle file(CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
                        if (!file) return GetLastError();
                        keepers_.push_back(std::move(file));
                        return ERROR_SUCCESS;
                    });
                    if (error != ERROR_SUCCESS && error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) return;
                }
                closed_ = true;
            }
            explicit operator bool() const { return closed_; }

        private:
            std::optional<show26::byte_lock> lock_;
            std::vector<paths::handle> keepers_;
            bool closed_{};
        };

        // ---- a career's contents ----

        std::string sha256(const std::string_view bytes)
        {
            utils::cryptography::sha256::stream hash;
            hash.update(bytes.data(), bytes.size());
            return hash.finish_hex();
        }

        std::string raw_digest(const std::string_view hex)
        {
            std::string bytes(hex.size() / 2, '\0');
            for (std::size_t i = 0; i < bytes.size(); ++i)
            {
                unsigned value{};
                std::from_chars(hex.data() + 2 * i, hex.data() + 2 * i + 2, value, 16);
                bytes[i] = static_cast<char>(value);
            }
            return bytes;
        }

        std::uint32_t number(const std::string_view data, const std::size_t at, const unsigned bytes = 4)
        {
            std::uint32_t value{};
            for (unsigned i = 0; i < bytes; ++i)
                value |= static_cast<std::uint32_t>(static_cast<unsigned char>(data[at + i])) << (8 * i);
            return value;
        }

        std::string_view label(const std::string_view data, const std::size_t at)
        {
            const auto name = data.substr(at, 16);
            return name.substr(0, name.find('\0'));
        }

        struct field { std::uint64_t at{}, size{}; };
        struct table
        {
            std::map<std::string, field, std::less<>> fields;
            std::uint64_t width{};
        };
        struct block
        {
            std::size_t data{}; // behind its [DATA]
            std::map<std::string, table, std::less<>> tables;
        };

        // The three lists of tables. Empty: not the version we know.
        std::vector<block> describe(const std::string_view data, const format& known)
        {
            struct list { std::size_t begin, end; };
            std::vector<list> lists;
            utils::cryptography::sha256::stream hash;
            for (auto at = data.find("[DESC]"); at != data.npos; at = data.find("[DESC]", at + 6))
            {
                const auto end = data.find("[DATA]", at);
                if (end == data.npos || lists.size() == 3) return {};
                std::array<unsigned char, 8> place{};
                for (unsigned i = 0; i < place.size(); ++i) place[i] = static_cast<unsigned char>(std::uint64_t{at} >> (8 * i));
                hash.update(place.data(), place.size());
                hash.update(data.data() + at, end - at);
                lists.push_back({at + 6, end});
            }
            if (lists.size() != 3 || hash.finish_hex() != known.layout) return {};

            std::vector<block> result;
            for (const auto& [begin, end] : lists)
            {
                block next{end + 6, {}};
                for (auto at = begin; at < end;)
                {
                    if (end - at < 24) return {};
                    const auto name = label(data, at);
                    const std::uint64_t count = number(data, at + 20);
                    at += 24;
                    if (count > (end - at) / 32) return {};
                    table value;
                    for (std::uint64_t i = 0; i < count; ++i, at += 32)
                    {
                        const std::uint64_t size = number(data, at + 28);
                        value.fields.insert_or_assign(std::string(label(data, at)), field{value.width, size});
                        value.width += size;
                    }
                    next.tables.insert_or_assign(std::string(name), std::move(value));
                }
                result.push_back(std::move(next));
            }
            return result;
        }

        // The first row of the table with this many rows. There has to be exactly one such table up to the end.
        std::optional<std::size_t> rows_of(const std::string_view data, const block& in, const std::string& name, const unsigned rows)
        {
            const auto entry = in.tables.find(name);
            if (entry == in.tables.end() || name.size() > 16) return std::nullopt;
            auto header = name;
            header.resize(16, '\0');
            for (unsigned i = 0; i < 4; ++i) header += static_cast<char>(rows >> (8 * i));
            const auto at = data.find(header, in.data);
            if (at == data.npos || data.find(header, at + 1) != data.npos) return std::nullopt;
            const auto first = at + header.size();
            if (entry->second.width && rows > (data.size() - first) / entry->second.width) return std::nullopt;
            return first;
        }

        struct contents
        {
            unsigned tokens{};
            std::size_t tokens_at{};
            std::string id;            // every career has its own. Empty when it isn't in the known form
            std::string first, last;   // the player's name: no proof of anything, many keep the game's own
        };

        std::string career_uuid(const std::string_view field)
        {
            constexpr std::string_view form = "xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx";
            const auto text = field.substr(0, form.size());
            for (std::size_t i = 0; i < form.size(); ++i)
                if (form[i] == '-' ? text[i] != '-' : std::string_view("0123456789abcdef").find(text[i]) == std::string_view::npos) return {};
            return field.find_first_not_of('\0', form.size()) == field.npos ? std::string(text) : std::string{};
        }

        // "" , "damaged" or "unknown".
        std::string understand(const std::string_view data, const format& known, contents& result)
        {
            if (data.size() != known.size || !data.starts_with("LE90")) return "unknown";
            const auto blocks = describe(data, known);
            if (blocks.empty()) return "unknown";

            // The one row of a table, and a field in it.
            const auto single = [&](const block& in, const std::string& table_name, const std::string_view name, const std::uint64_t size)
                -> std::optional<std::size_t>
            {
                const auto row = rows_of(data, in, table_name, 1);
                if (!row) return std::nullopt;
                const auto& fields = in.tables.find(table_name)->second.fields;
                const auto entry = fields.find(name);
                return entry != fields.end() && entry->second.size == size ? std::optional(*row + static_cast<std::size_t>(entry->second.at)) : std::nullopt;
            };
            const auto id = single(blocks[0], "D_GAME_OPTIONS", "UUID_STR", 40), tokens = single(blocks[1], "D_CR_TRNG_DATA", "SHOW_TOKENS", 2);
            if (!id || !tokens) return "damaged";
            result.id = career_uuid(data.substr(*id, 40));
            result.tokens_at = *tokens;
            result.tokens = number(data, *tokens, 2);

            // The career player is the last one. Behind each row come small tables of the same player.
            const auto& tables = blocks[2].tables;
            const auto start = rows_of(data, blocks[2], "D_PLR_PROFILE", known.players);
            if (!start || !known.players) return "damaged";
            const auto& profile = tables.find("D_PLR_PROFILE")->second;
            const auto part = [&](const std::string_view name, const std::uint64_t size)
            {
                const auto entry = profile.fields.find(name);
                return entry != profile.fields.end() && entry->second.size == size ? std::optional(entry->second.at) : std::nullopt;
            };
            const auto index = part("DATABASE_INDEX", 2), first = part("FIRST_NAME", 16), last = part("LAST_NAME", 16);
            if (!index || !first || !last) return "damaged";
            std::uint64_t at = *start;
            for (unsigned row = 0; row < known.players; ++row)
            {
                if (at > data.size() || profile.width > data.size() - at ||
                    number(data, static_cast<std::size_t>(at + *index), 2) != row) return "damaged";
                if (row + 1 == known.players) break;
                at += profile.width;
                while (at + 20 <= data.size())
                {
                    const auto child = tables.find(label(data, static_cast<std::size_t>(at)));
                    if (child == tables.end() || child->first.empty()) break;
                    // At most 2^32 rows of a table that is described in less than 2^26 bytes: no overflow.
                    const auto skip = 20 + number(data, static_cast<std::size_t>(at) + 16) * child->second.width;
                    if (child->second.width > data.size() || skip > data.size() - at) return "damaged";
                    at += skip;
                }
            }
            result.first = label(data, static_cast<std::size_t>(at + *first));
            result.last = label(data, static_cast<std::size_t>(at + *last));
            return result.last.empty() ? "damaged" : "";
        }

        std::string unpack(const std::string_view packed, const std::size_t size, std::string& data)
        {
            data.assign(size + 1, '\0'); // one more, to notice a longer one
            mz_stream stream{};
            if (mz_inflateInit(&stream) != MZ_OK) return "failed";
            const auto end = utils::finally([&] { mz_inflateEnd(&stream); });
            stream.next_in = reinterpret_cast<const unsigned char*>(packed.data());
            stream.avail_in = static_cast<unsigned>(packed.size());
            stream.next_out = reinterpret_cast<unsigned char*>(data.data());
            stream.avail_out = static_cast<unsigned>(data.size());
            const auto result = mz_inflate(&stream, MZ_FINISH);
            if (result != MZ_STREAM_END) return result == MZ_BUF_ERROR && !stream.avail_out ? "unknown" : "damaged";
            if (stream.avail_in) return "damaged";
            if (stream.total_out != size) return "unknown";
            data.resize(size);
            return {};
        }

        // ---- a career's folder ----

        struct loaded
        {
            hashes sha256;
            std::string title;
            std::int64_t saved{};
            bool broken{}; // certainly: a file is missing, or META isn't the hash of SAVE_000
            contents inside;
            std::string data; // unpacked, only when asked for
        };

        std::int64_t unix_time(const FILETIME& time)
        {
            return ((static_cast<std::int64_t>(time.dwHighDateTime) << 32 | time.dwLowDateTime) - 116'444'736'000'000'000) / 10'000'000;
        }

        std::optional<std::int64_t> saved_at(const fs::path& folder)
        {
            const auto file = paths::inspect(folder / names[save]);
            FILETIME written{};
            if (file.error != paths::path_error::none || file.directory ||
                !GetFileTime(file.pins.back().get(), nullptr, nullptr, &written)) return std::nullopt;
            return unix_time(written);
        }

        // One of the three files, whole. "" or damaged, failed.
        std::string read_file(const fs::path& path, const std::size_t limit, std::string& bytes)
        {
            const auto file = paths::inspect(path, false, true);
            if (file.error == paths::path_error::access) return "failed";
            if (file.error != paths::path_error::none || file.directory || file.length > limit) return "damaged";
            bytes.assign(static_cast<std::size_t>(file.length), '\0');
            return paths::read_at(file.pins.back().get(), 0, bytes) ? "" : "failed";
        }

        // Checks the folder, the hash, the stream and what is inside. "" or damaged, unknown, failed.
        std::string load(const fs::path& folder, const format& known, loaded& result, const bool keep_data = false)
        {
            const auto kind = look(folder);
            if (kind != found::folder) return kind == found::unclear ? "failed" : "damaged";
            const auto there = entries(folder, files_limit);
            if (!there) return "damaged";
            // The game asks for no more than these two that belong together.
            const auto has = [&](const std::size_t i) { return std::ranges::find(*there, names[i]) != there->end(); };
            result.broken = !has(meta) || !has(save);
            if (result.broken) return "damaged";

            std::array<std::string, names.size()> bytes;
            for (std::size_t i = 0; i < names.size(); ++i)
            {
                if (!has(i)) continue;
                if (auto error = read_file(folder / names[i], i == save ? packed_limit : title_limit, bytes[i]); !error.empty()) return error;
                result.sha256[i] = sha256(bytes[i]);
            }
            result.title = bytes[title].substr(0, bytes[title].find('\0'));
            const auto time = saved_at(folder);
            if (!time) return "failed";
            result.saved = *time;
            result.broken = bytes[meta] != raw_digest(result.sha256[save]);
            if (result.broken || std::ranges::any_of(*there, [](const auto& name) { return std::ranges::find(names, name) == names.end(); })) return "damaged";
            if (auto error = unpack(bytes[save], known.size, result.data); !error.empty()) return error;
            bytes = {};
            auto error = understand(result.data, known, result.inside);
            if (!keep_data) result.data = {};
            return error;
        }

        // The three files are the ones with these hashes, and nothing else is there.
        bool same_files(const fs::path& folder, const hashes& wanted)
        {
            const auto there = look(folder) == found::folder ? entries(folder, names.size()) : std::nullopt;
            if (!there || there->size() != static_cast<std::size_t>(std::ranges::count_if(wanted, [](const auto& hash) { return !hash.empty(); }))) return false;
            for (std::size_t i = 0; i < names.size(); ++i)
                if (!wanted[i].empty() && paths::sha256(paths::inspect(folder / names[i], false, true)) != wanted[i]) return false;
            return true;
        }

        // ---- writing ----

        std::string write_error() { return GetLastError() == ERROR_DISK_FULL || GetLastError() == ERROR_HANDLE_DISK_FULL ? "space" : "failed"; }

        std::string write_file(const fs::path& folder, const fs::path& name, const std::string_view bytes)
        {
            const auto output = archive::create_output(folder, name);
            if (!output.file || !output.write(bytes.data(), bytes.size()) || !FlushFileBuffers(output.file.get())) return write_error();
            return {};
        }

        // One zlib stream, as the game's own. Empty: it didn't work.
        std::string pack(const std::string_view data)
        {
            mz_stream stream{};
            if (mz_deflateInit(&stream, 6) != MZ_OK) return {};
            const auto end = utils::finally([&] { mz_deflateEnd(&stream); });
            stream.next_in = reinterpret_cast<const unsigned char*>(data.data());
            stream.avail_in = static_cast<unsigned>(data.size());
            std::string packed;
            std::vector<unsigned char> buffer(256 * 1024);
            for (;;)
            {
                stream.next_out = buffer.data();
                stream.avail_out = static_cast<unsigned>(buffer.size());
                const auto result = mz_deflate(&stream, MZ_FINISH);
                const auto count = buffer.size() - stream.avail_out;
                packed.append(reinterpret_cast<const char*>(buffer.data()), count);
                if (result == MZ_STREAM_END) return packed.size() <= packed_limit ? packed : std::string{};
                if (result != MZ_OK || !count) return {};
            }
        }

        // The packed file on the drive holds `data` with these two token bytes, and nothing else is different.
        bool holds(const fs::path& folder, const std::string_view data, const std::size_t tokens_at, const std::array<char, 2> tokens,
                   const std::string& hash)
        {
            std::string packed, sum;
            if (!read_file(folder / names[save], packed_limit, packed).empty() || sha256(packed) != hash ||
                !read_file(folder / names[meta], 32, sum).empty() || sum != raw_digest(hash)) return false;
            mz_stream stream{};
            if (mz_inflateInit(&stream) != MZ_OK) return false;
            const auto end = utils::finally([&] { mz_inflateEnd(&stream); });
            stream.next_in = reinterpret_cast<const unsigned char*>(packed.data());
            stream.avail_in = static_cast<unsigned>(packed.size());
            std::vector<char> buffer(256 * 1024);
            std::size_t done{};
            for (;;)
            {
                stream.next_out = reinterpret_cast<unsigned char*>(buffer.data());
                stream.avail_out = static_cast<unsigned>(buffer.size());
                const auto result = mz_inflate(&stream, MZ_SYNC_FLUSH);
                if (result != MZ_OK && result != MZ_STREAM_END) return false;
                const auto count = buffer.size() - stream.avail_out;
                if (count > data.size() - done || (!count && result != MZ_STREAM_END)) return false;
                for (std::size_t i = 0; i < tokens.size(); ++i)
                {
                    const auto at = tokens_at + i;
                    if (at < done || at >= done + count) continue;
                    if (buffer[at - done] != tokens[i]) return false;
                    buffer[at - done] = data[at];
                }
                if (std::memcmp(buffer.data(), data.data() + done, count) != 0) return false;
                done += count;
                if (result == MZ_STREAM_END) return done == data.size() && !stream.avail_in;
            }
        }

        // The game goes by the folder's time, so that one is set last.
        bool copy_times(const fs::path& from, const fs::path& to)
        {
            for (const auto* name : {names[title], names[meta], names[save], ""})
            {
                if (*name && look(from / name) == found::nothing) continue;
                const auto source = paths::inspect(*name ? from / name : from);
                FILETIME made{}, used{}, written{}, now{};
                if (source.error != paths::path_error::none || !GetFileTime(source.pins.back().get(), &made, &used, &written)) return false;
                const paths::handle target(CreateFileW(paths::extended(*name ? to / name : to).c_str(),
                    FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                    OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
                if (!target || !SetFileTime(target.get(), &made, &used, &written) ||
                    !GetFileTime(target.get(), nullptr, nullptr, &now) || CompareFileTime(&now, &written) != 0) return false;
            }
            return true;
        }

        // ---- the entries: <run>.tokens-undo/<slot>/<number>-set or <number>-undo-<number of the Set>/ ----

        struct change_record
        {
            std::string id, title;  // the ID and the title of the career that Undo leads to
            std::int64_t saved{};   // and when the game saved it
            hashes before, after;   // what was in the place (empty: nothing whole) and what was to come there
            bool operator==(const change_record&) const = default;
        };

        std::string record_text(const std::string& slot, const change_record& value)
        {
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
            const auto text = [&](const std::string& key, const std::string_view content)
            {
                writer.Key(key.c_str());
                writer.String(content.data(), static_cast<rapidjson::SizeType>(content.size()));
            };
            writer.StartObject();
            writer.Key("schema");
            writer.Uint(4);
            text("slot", slot);
            text("id", value.id);
            text("title", value.title);
            writer.Key("saved");
            writer.Int64(value.saved);
            for (std::size_t i = 0; i < names.size(); ++i)
            {
                text(std::string("before ") + names[i], value.before[i]);
                text(std::string("after ") + names[i], value.after[i]);
            }
            writer.EndObject();
            // Its own hash in a second line: a damaged one is never taken for the truth.
            const std::string line(buffer.GetString(), buffer.GetSize());
            return line + '\n' + sha256(line);
        }

        std::optional<change_record> parse_record(const fs::path& file, const std::string& slot)
        {
            if (look(file) != found::file) return std::nullopt;
            auto json = versions::read_record(file);
            const auto line = json.find('\n');
            if (line == json.npos || json.substr(line + 1) != sha256(json.substr(0, line))) return std::nullopt;
            json.resize(line);
            rapidjson::Document doc;
            doc.Parse<rapidjson::kParseIterativeFlag | rapidjson::kParseValidateEncodingFlag>(json.data(), json.size());
            if (doc.HasParseError() || !doc.IsObject()) return std::nullopt;
            bool good = true;
            const auto text = [&](const std::string& key)
            {
                const auto entry = doc.FindMember(key.c_str());
                good &= entry != doc.MemberEnd() && entry->value.IsString();
                return good ? std::string(entry->value.GetString(), entry->value.GetStringLength()) : std::string{};
            };
            const auto schema = doc.FindMember("schema"), saved = doc.FindMember("saved");
            change_record result{text("id"), text("title")};
            const auto is_hash = [](const std::string& hash) { return hash.size() == 64 && hash.find_first_not_of("0123456789abcdef") == hash.npos; };
            for (std::size_t i = 0; i < names.size(); ++i)
            {
                result.before[i] = text(std::string("before ") + names[i]);
                result.after[i] = text(std::string("after ") + names[i]);
                good &= is_hash(result.after[i]) && (is_hash(result.before[i]) || result.before[i].empty());
            }
            good &= result.before[meta].empty() == result.before[save].empty() && (result.before[title].empty() || !result.before[save].empty());
            if (!good || schema == doc.MemberEnd() || !schema->value.IsUint() || schema->value.GetUint() != 4 || saved == doc.MemberEnd() ||
                !saved->value.IsInt64() || text("slot") != slot) return std::nullopt;
            result.saved = saved->value.GetInt64();
            return result;
        }

        struct entry
        {
            fs::path folder;
            unsigned number{}, ends{}; // an Undo: the number of the Set it takes back
            change_record record;
            bool done{}, moved{};
            // A checked copy of the career from before.
            std::optional<fs::path> before() const
            {
                if (record.before[save].empty()) return std::nullopt;
                for (const auto* name : {"before", "old"}) if (same_files(folder / name, record.before)) return folder / name;
                return std::nullopt;
            }
        };

        std::string shown_title(const loaded& value)
        {
            // Whatever is in there reaches the page as valid text without control characters.
            auto wide = utils::string::convert(value.title.substr(0, 400));
            std::erase_if(wide, [](const wchar_t c) { return c < 32 || (c >= 127 && c < 160); });
            auto text = utils::string::convert(wide);
            return text.empty() && !value.inside.last.empty() ? value.inside.first + ' ' + value.inside.last : text;
        }

        // Which of its two records is right, if they differ, shows by what lies there.
        std::optional<change_record> read_record(const fs::path& folder, const std::string& slot)
        {
            const auto one = parse_record(folder / first_record, slot), two = parse_record(folder / second_record, slot);
            if (!one || !two || *one == *two) return one ? one : two;
            for (const auto& each : {one, two})
                if (each->before[save].empty() ? look(folder / "before") == found::nothing : entry{folder, 0, 0, *each}.before().has_value()) return each;
            return std::nullopt;
        }

        // With both records lost a copy that is whole by itself says what it is.
        std::optional<change_record> record_of_copy(const fs::path& folder, const format& known)
        {
            for (const auto* name : {"before", "old"})
                if (loaded copy; load(folder / name, known, copy).empty())
                    return change_record{copy.inside.id, shown_title(copy), copy.saved, copy.sha256, {}};
            return std::nullopt;
        }

        std::string entry_name(const unsigned number, const unsigned ends)
        {
            return ends ? std::format("{:06}-undo-{:06}", number, ends) : std::format("{:06}-set", number);
        }

        // All of them, the newest first, only by their names.
        std::vector<entry> named(const fs::path& run, const std::string& slot)
        {
            std::vector<entry> result;
            for (const auto& name : entries(undo_folder(run, slot), 1'000'000).value_or(std::vector<std::string>{}))
            {
                entry item{undo_folder(run, slot) / name};
                std::from_chars(name.data(), name.data() + name.size(), item.number);
                if (name.size() == 18) std::from_chars(name.data() + 12, name.data() + name.size(), item.ends);
                if (name == entry_name(item.number, item.ends)) result.push_back(std::move(item));
            }
            std::ranges::sort(result, std::greater{}, &entry::number);
            return result;
        }

        // ---- the place ----

        // What is there now, as the page shows it and a click has to find it again.
        struct occupant
        {
            loaded career;
            std::string problem; // of the career, "" when it is whole
            std::string state;   // "empty", or one word for the files. "" when it can't be read
            bool gone() const { return state == "empty"; }
            // What an Undo may move aside: a whole or a broken career, or nothing. Not what nobody here knows.
            bool known() const { return !state.empty() && (problem.empty() || gone() || career.broken); }
            bool holds(const hashes& value) const { return problem.empty() && career.sha256[save] == value[save]; } // whatever its title
        };

        // The entries that count, the newest first. With `now` the newest open ones are marked if what is there decides
        // them (rule 1). A mark that can't be written is tried again the next time.
        std::vector<entry> history(const fs::path& run, const std::string& slot, const format& known, const occupant* now = nullptr)
        {
            std::vector<entry> result;
            for (auto& item : named(run, slot))
            {
                const auto has = [&](const char* name) { return look(item.folder / name) != found::nothing; };
                if (look(item.folder / unchanged_name) == found::file) continue;
                item.done = look(item.folder / done_name) == found::file;
                item.moved = has("old") || (!has("new") && (has(first_record) || has(second_record)));
                if (!item.done && !item.moved) continue;
                auto record = read_record(item.folder, slot);
                if (!record) record = record_of_copy(item.folder, known);
                if (record) item.record = std::move(*record);
                if (now && !item.done)
                {
                    if (now->holds(item.record.after)) item.done = write_file(item.folder, done_name, "seen").empty();
                    else if (now->holds(item.record.before) && write_file(item.folder, unchanged_name, "seen").empty()) continue;
                }
                now = nullptr; // what is older was over before this one
                result.push_back(std::move(item));
            }
            return result;
        }

        std::string state_of(const fs::path& place)
        {
            const auto kind = look(place);
            if (kind == found::nothing) return "empty";
            auto there = kind == found::folder ? entries(place, files_limit) : std::nullopt;
            if (!there) return {};
            std::ranges::sort(*there);
            std::string all;
            for (const auto& name : *there)
            {
                const auto file = paths::inspect(place / name, false, true);
                const auto hash = file.error == paths::path_error::none && !file.directory ? paths::sha256(file) : std::nullopt;
                if (!hash) return {};
                all += name + '\n' + *hash + '\n';
            }
            return sha256(all);
        }

        occupant look_at(const fs::path& place, const format& known, const bool keep_data = false)
        {
            occupant result;
            result.state = state_of(place);
            result.problem = result.gone() ? "damaged" : load(place, known, result.career, keep_data);
            return result;
        }

        // The career Undo leads to (rule 2), but for one that is there already.
        std::optional<entry> way_back(const std::vector<entry>& all, const occupant& now)
        {
            std::set<unsigned> ended;
            for (const auto& item : all) if (item.done && item.ends) ended.insert(item.ends);
            bool finished{};
            for (const auto& item : all)
            {
                if (item.ends || (item.done && std::exchange(finished, true))) continue;
                if (!ended.contains(item.number) && !now.holds(item.record.before)) return item;
            }
            return std::nullopt;
        }

        bool another(const entry& item, const occupant& now)
        {
            return now.problem.empty() && !item.record.before[save].empty() && (item.record.id.empty() || now.career.inside.id != item.record.id);
        }

        std::string copy_files(const fs::path& from, const fs::path& to, const hashes& wanted)
        {
            std::string bytes;
            for (std::size_t i = 0; i < names.size(); ++i)
            {
                if (wanted[i].empty()) continue;
                if (!read_file(from / names[i], i == save ? packed_limit : title_limit, bytes).empty()) return "failed";
                if (auto error = write_file(to, names[i], bytes); !error.empty()) return error;
            }
            return copy_times(from, to) && same_files(to, wanted) ? "" : "failed";
        }

        // As it is, whatever that is, and read back.
        std::string copy_folder(const fs::path& from, const fs::path& to, const unsigned depth = 0)
        {
            const auto there = entries(from, files_limit);
            if (!there || depth > 3 || !ready(to)) return "failed";
            std::string bytes, back;
            for (const auto& name : *there)
            {
                const auto kind = look(from / name);
                std::string error = kind == found::folder ? copy_folder(from / name, to / name, depth + 1) :
                    kind == found::file ? read_file(from / name, packed_limit, bytes) : "failed";
                if (kind == found::file && error.empty()) error = write_file(to, name, bytes);
                if (kind == found::file && error.empty()) error = read_file(to / name, packed_limit, back);
                if (!error.empty() || (kind == found::file && back != bytes)) return error == "space" ? error : "failed";
            }
            copy_times(from, to); // only for somebody who looks for the right one there later
            return {};
        }

        // What the game's save keeper holds of this career. Into an empty or broken place it would bring that back; with
        // ours in the place it writes over it.
        std::string copy_game(const fs::path& run, const std::string& slot, const fs::path& to)
        {
            for (const auto* ending : {"", ".new", ".old"})
            {
                const auto from = run / "_sd" / "kept" / (slot + ending);
                if (look(from) == found::nothing) continue;
                if (auto error = copy_folder(from, to / (slot + ending)); !error.empty()) return error;
            }
            return {};
        }

    }

    bool any(const fs::path& run) { return look(beside(run, ".tokens-undo")) != found::nothing; }

    std::optional<std::vector<career>> list(const fs::path& run, const format& known)
    {
        const closed_game closed(run);
        if (!closed) return std::nullopt;
        std::set<std::string> slots;
        for (const auto& folder : {saves(run), beside(run, ".tokens-undo")})
            for (const auto& name : entries(folder, 10'000).value_or(std::vector<std::string>{}))
                if (career_id(name) && slots.size() < careers_limit) slots.insert(name);
        std::vector<career> result;
        for (const auto& slot : slots)
        {
            const auto now = look_at(saves(run) / slot, known);
            const auto all = history(run, slot, known, &now);
            const auto before = way_back(all, now);
            const bool open = before && !all.front().done && !now.holds(all.front().record.before) && !now.holds(all.front().record.after);
            career item{slot, shown_title(now.career), now.career.saved};
            if (before)
            {
                item.another = another(*before, now);
                item.notice = open && !item.another;
                if (!item.another && now.known() && before->before()) // only what a click can really bring back
                {
                    item.undo = before->record.saved;
                    item.copy = std::to_string(before->number);
                }
                else if (!item.another) // held by another program: nothing older is offered instead
                    item.held = state_of(before->folder / "before").empty() || state_of(before->folder / "old").empty();
            }
            if ((now.gone() && !item.notice && !item.undo && !item.held) || (all.empty() && look(saves(run) / slot) == found::file)) continue;
            item.state = now.state;
            item.missing = now.gone();
            if (now.problem.empty()) item.tokens = now.career.inside.tokens;
            else item.problem = now.problem;
            if (now.gone())
            {
                item.title = before->record.title;
                item.saved = before->record.saved;
            }
            else if (!item.saved) item.saved = saved_at(saves(run) / slot).value_or(0);
            result.push_back(std::move(item));
        }
        std::ranges::sort(result, [](const career& a, const career& b) { return std::tie(b.saved, a.id) < std::tie(a.saved, b.id); });
        return result;
    }

    void settle(const fs::path& run, const format& known)
    {
        const closed_game closed(run);
        if (!closed) return;
        for (const auto& slot : entries(beside(run, ".tokens-undo"), 10'000).value_or(std::vector<std::string>{}))
            if (career_id(slot))
            {
                const auto now = look_at(saves(run) / slot, known);
                history(run, slot, known, &now);
            }
    }

    std::string change(const install& at, const request& wish, const std::int64_t now, const format& known, const probe& test)
    {
        const auto step = [&](const std::string_view name) { if (test.step) test.step(name); };
        const auto& [slot, tokens, copy, state] = wish;
        const auto place = saves(at.run) / slot;
        if (!career_id(slot)) return "failed";
        if (tokens && *tokens > most_tokens) return "number";
        if (!closed_game(at.run)) return "playing";
        // The copies of the whole progress, as around each session. What this change needs it keeps itself.
        const auto keep = [&](const show26_progress::ending end) { show26_progress::keep(at.store, at.run, at.line, at.version, end, now); };
        keep(show26_progress::unseen(at.store, at.line));
        step("copied");
        {
            const closed_game closed(at.run);
            if (!closed) return "playing";
            step("locked");
            auto present = look_at(place, known, tokens.has_value());
            if (present.state.empty() || present.state != state) return present.problem.empty() || present.gone() ? "failed" : present.problem;
            const bool whole = present.problem.empty();
            if (!present.known() || (!whole && tokens)) return present.problem;
            if (tokens && present.career.sha256[title].empty()) return "damaged"; // to set them everything has to be there
            if (tokens && present.career.inside.id.empty()) return "unknown";                // it couldn't be undone
            if (tokens && *tokens == present.career.inside.tokens) return {};

            const auto room = test.free ? test.free : paths::free_space(at.run);
            if (!room) return "failed";
            if (*room < 4 * packed_limit) return "space";

            // What is to come there, made in memory or read from the entry.
            change_record record{present.career.inside.id, shown_title(present.career), present.career.saved};
            if (whole) record.before = present.career.sha256;
            std::array<std::string, names.size()> bytes;
            auto source = place;
            unsigned ends{};
            if (!tokens)
            {
                const auto target = way_back(history(at.run, slot, known), present);
                if (!target || std::to_string(target->number) != copy) return "failed";
                if (another(*target, present)) return "another";
                const auto from = target->before();
                if (!from) return "failed";
                source = *from;
                record.id = target->record.id;
                record.title = target->record.title;
                record.saved = target->record.saved;
                ends = target->number;
                record.after = target->record.before;
            }
            const std::array value{static_cast<char>(tokens.value_or(0) & 0xff), static_cast<char>(tokens.value_or(0) >> 8)};
            if (tokens)
            {
                const auto spot = present.career.data.data() + present.career.inside.tokens_at;
                const std::array original{spot[0], spot[1]};
                std::ranges::copy(value, spot);
                bytes[save] = pack(present.career.data);
                std::ranges::copy(original, spot);
                if (bytes[save].empty() || !read_file(place / names[title], title_limit, bytes[title]).empty()) return "failed";
                bytes[meta] = raw_digest(sha256(bytes[save]));
                for (std::size_t i = 0; i < names.size(); ++i) record.after[i] = sha256(bytes[i]);
            }

            const auto used = named(at.run, slot);
            const auto home = undo_folder(at.run, slot) / entry_name(used.empty() ? 1u : used.front().number + 1, ends);
            // "new" is there before anything else: only the second move takes it away.
            if (look(home) != found::nothing || !ready(home / "new")) return "failed";
            for (const auto* name : {first_record, second_record})
            {
                if (auto error = write_file(home, name, record_text(slot, record)); !error.empty()) return error;
                step(name);
            }
            if (whole)
                if (auto error = copy_files(place, home / "before", record.before); !error.empty()) return error;
            step("before");
            if (!whole)
            {
                if (auto error = copy_game(at.run, slot, home / "game"); !error.empty()) return error;
                step("game");
            }
            if (!tokens)
            {
                if (auto error = copy_files(source, home / "new", record.after); !error.empty()) return error;
            }
            else
            {
                for (std::size_t i = 0; i < names.size(); ++i)
                    if (auto error = write_file(home / "new", names[i], bytes[i]); !error.empty()) return error;
                if (!holds(home / "new", present.career.data, present.career.inside.tokens_at, value, record.after[save]) ||
                    !copy_times(place, home / "new")) return "failed";
                present.career.data = {};
            }
            step("new");
            // The last look, with everything read back: the entry, the place, and the game, which can be started by hand.
            if (read_record(home, slot) != record || (whole && !same_files(home / "before", record.before)) || !same_files(home / "new", record.after) ||
                state_of(place) != state) return "failed";
            if (game_runs(at.run)) return "playing";

            const bool moved = present.gone() || move(place, home / "old");
            if (moved) step("old-out");
            if (moved && same_files(home / "new", record.after) && ready(saves(at.run)) && move(home / "new", place)) step("new-in");
            if (!moved) return "failed";
            if (!same_files(place, record.after))
            {
                if (look(place) == found::nothing && !present.gone()) move(home / "old", place);
                // Only what is really there now counts.
                return state_of(place) == state ? "failed" : "interrupted";
            }
            write_file(home, done_name, "done");
            step("done");
        }
        keep(show26_progress::ending::closed);
        step("copied-again");
        return {};
    }
}
