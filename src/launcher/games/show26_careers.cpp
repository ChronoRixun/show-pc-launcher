#include "std_include.hpp"
#include "show26_careers.hpp"
#include "show26_progress.hpp"
#include "show26_run_lock.hpp"

#include "show23/input_paths.hpp"
#include "tools/archive.hpp"

#include <utils/cryptography.hpp>
#include <utils/finally.hpp>
#include <utils/logger.hpp>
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

// THE RULE, for every interruption (settle):
// 1. A whole career in the game's folder stays. Only its hash says whether it is the one from before or after.
// 2. If there is none, or a certainly broken one, ours goes in: the old one, else the new one, checked first and read
//    again afterwards. A broken one is moved aside. A later one that the game keeps itself comes before ours.
// 3. A change is under way as long as <run>.tokens is there, whichever file in it is lost.
// 4. Nothing of a player's is deleted, only our own unused copy, and that while the career from before is in its place.
// 5. In doubt nothing is moved. Without any career in its place the game isn't started.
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
        constexpr std::uint64_t reserve_bytes = 64ull * 1024 * 1024;
        constexpr auto record_name = "change.json";
        constexpr auto older_name = "older"; // in a kept career: an older one was in its place afterwards

        using hashes = std::array<std::string, names.size()>;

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

        std::vector<fs::path> leftovers(const fs::path& run)
        {
            const auto prefix = change_folder(run).filename().wstring() + L"-";
            std::vector<fs::path> result;
            std::error_code error;
            for (fs::directory_iterator it(run.parent_path(), error), end; !error && it != end; it.increment(error))
            {
                const auto name = it->path().filename().wstring();
                if (name.starts_with(prefix) && name.size() == prefix.size() + 16 &&
                    name.find_first_not_of(L"0123456789abcdef", prefix.size()) == name.npos) result.push_back(it->path());
            }
            return result;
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
            unsigned tokens{}, days{}; // days played, counted on over the seasons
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
            const auto id = single(blocks[0], "D_GAME_OPTIONS", "UUID_STR", 40), tokens = single(blocks[1], "D_CR_TRNG_DATA", "SHOW_TOKENS", 2),
                days = single(blocks[1], "D_CR_HISTORY", "DAYS_PLAYED", 2);
            if (!id || !tokens || !days) return "damaged";
            result.id = career_uuid(data.substr(*id, 40));
            result.tokens_at = *tokens;
            result.tokens = number(data, *tokens, 2);
            result.days = number(data, *days, 2);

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
            std::array<std::uint64_t, names.size()> sizes{};
            std::string title;
            std::int64_t saved{};
            std::uint64_t written{}; // the time of SAVE_000, exactly
            bool broken{};           // certainly: a file is missing, or META isn't the hash of SAVE_000
            contents inside;
            std::string data; // unpacked, only when asked for
        };

        std::int64_t unix_time(const FILETIME& time)
        {
            return ((static_cast<std::int64_t>(time.dwHighDateTime) << 32 | time.dwLowDateTime) - 116'444'736'000'000'000) / 10'000'000;
        }

        std::optional<std::int64_t> saved_at(const fs::path& folder, std::uint64_t* const exact = nullptr)
        {
            const auto file = paths::inspect(folder / names[save]);
            FILETIME written{};
            if (file.error != paths::path_error::none || file.directory ||
                !GetFileTime(file.pins.back().get(), nullptr, nullptr, &written)) return std::nullopt;
            if (exact) *exact = static_cast<std::uint64_t>(written.dwHighDateTime) << 32 | written.dwLowDateTime;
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
            const auto there = entries(folder, names.size());
            if (!there) return "damaged"; // a fourth file
            for (const auto& name : *there) if (std::ranges::find(names, name) == names.end()) return "damaged";
            result.broken = there->size() < names.size();
            if (result.broken) return "damaged";

            std::array<std::string, names.size()> bytes;
            for (std::size_t i = 0; i < names.size(); ++i)
            {
                if (auto error = read_file(folder / names[i], i == save ? packed_limit : title_limit, bytes[i]); !error.empty()) return error;
                result.sha256[i] = sha256(bytes[i]);
                result.sizes[i] = bytes[i].size();
            }
            result.title = bytes[title].substr(0, bytes[title].find('\0'));
            const auto time = saved_at(folder, &result.written);
            if (!time) return "failed";
            result.saved = *time;
            result.broken = bytes[meta] != raw_digest(result.sha256[save]);
            if (result.broken) return "damaged";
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
            if (!there || there->size() != names.size()) return false;
            for (std::size_t i = 0; i < names.size(); ++i)
                if (paths::sha256(paths::inspect(folder / names[i], false, true)) != wanted[i]) return false;
            return true;
        }

        // Surely the later one of the same career: more or as many days played, and the file was written later. There
        // is no time of saving inside a career, and the time of the file alone changes when somebody copies it.
        bool later(const loaded& one, const loaded& than)
        {
            return !one.inside.id.empty() && one.inside.id == than.inside.id && one.inside.days >= than.inside.days && one.written > than.written;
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

        // ---- what a change is about ----

        // Written before any other file of ours.
        struct change_record
        {
            bool undo{};
            std::string id, time; // the career's own ID; when, in UTC, as the game's save keeper writes it
            hashes before, after;
        };

        std::string utc_now()
        {
            SYSTEMTIME now{};
            GetSystemTime(&now);
            return std::format("{:04}{:02}{:02}{:02}{:02}{:02}{:03}", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond, now.wMilliseconds);
        }

        bool digits(const std::string_view text, const std::size_t size)
        {
            return text.size() == size && text.find_first_not_of("0123456789") == text.npos;
        }

        std::string record_text(const std::string& slot, const change_record& value)
        {
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
            const auto text = [&](const char* key, const std::string_view content)
            {
                writer.Key(key);
                writer.String(content.data(), static_cast<rapidjson::SizeType>(content.size()));
            };
            writer.StartObject();
            writer.Key("schema");
            writer.Uint(2);
            text("kind", value.undo ? "undo" : "set");
            text("slot", slot);
            text("id", value.id);
            text("time", value.time);
            for (std::size_t i = 0; i < names.size(); ++i)
            {
                text((std::string("before ") + names[i]).c_str(), value.before[i]);
                text((std::string("after ") + names[i]).c_str(), value.after[i]);
            }
            writer.EndObject();
            return {buffer.GetString(), buffer.GetSize()};
        }

        std::optional<change_record> read_record(const fs::path& home, const std::string& slot)
        {
            if (look(home / record_name) != found::file) return std::nullopt;
            const auto json = versions::read_record(home / record_name);
            rapidjson::Document doc;
            doc.Parse<rapidjson::kParseIterativeFlag>(json.data(), json.size());
            if (doc.HasParseError() || !doc.IsObject()) return std::nullopt;
            const auto text = [&](const std::string& key)
            {
                const auto entry = doc.FindMember(key.c_str());
                return entry != doc.MemberEnd() && entry->value.IsString() ? std::string(entry->value.GetString(), entry->value.GetStringLength()) : std::string("?");
            };
            const auto schema = doc.FindMember("schema");
            const auto kind = text("kind");
            change_record result{kind == "undo", text("id"), text("time")};
            if (schema == doc.MemberEnd() || !schema->value.IsUint() || schema->value.GetUint() != 2 || text("slot") != slot ||
                (kind != "set" && kind != "undo") || result.id == "?" || !digits(result.time, 17)) return std::nullopt;
            for (std::size_t i = 0; i < names.size(); ++i)
                for (auto* const hash : {&(result.before[i] = text(std::string("before ") + names[i])), &(result.after[i] = text(std::string("after ") + names[i]))})
                    if (hash->size() != 64 || hash->find_first_not_of("0123456789abcdef") != hash->npos) return std::nullopt;
            return result;
        }

        // Our own unused copy: goes only with a record of ours, nothing else beside it, and while the career from
        // before is in its place. Never through a link. Folders go only when they are empty.
        bool unused(const fs::path& run, const fs::path& home, const std::string& slot)
        {
            const auto record = look(home) == found::folder ? read_record(home, slot) : std::nullopt;
            const auto there = record ? entries(home, 2) : std::nullopt;
            if (!there || std::ranges::any_of(*there, [](const std::string& name) { return name != "new" && name != record_name; })) return false;
            const auto fresh = look(home / "new");
            // The title can be another one: the game and the player write it.
            const auto place = saves(run) / slot;
            auto before = record->before;
            before[title] = paths::sha256(paths::inspect(place / names[title], false, true)).value_or("");
            return (fresh == found::folder || fresh == found::nothing) && same_files(place, before);
        }

        void discard(const fs::path& run, const fs::path& work)
        {
            if (look(work) != found::folder) return;
            for (const auto& slot : entries(work, careers_limit).value_or(std::vector<std::string>{}))
            {
                const auto home = work / slot;
                if (!career_id(slot) || look(home) != found::folder) continue;
                if (unused(run, home, slot))
                {
                    {
                        // Held open meanwhile, so that no link can take its place.
                        const auto pinned = paths::inspect(home / "new", true);
                        if (pinned.error != paths::path_error::none) continue;
                        if (pinned.directory) for (const auto* name : names) DeleteFileW(paths::extended(home / "new" / name).c_str());
                    }
                    RemoveDirectoryW(paths::extended(home / "new").c_str());
                    if (look(home / "new") == found::nothing) DeleteFileW(paths::extended(home / record_name).c_str());
                }
                RemoveDirectoryW(paths::extended(home).c_str());
            }
            RemoveDirectoryW(paths::extended(work).c_str());
        }

        // ---- the careers from before ----

        std::vector<unsigned> kept_numbers(const fs::path& run, const std::string& slot)
        {
            std::vector<unsigned> result;
            for (const auto& name : entries(undo_folder(run, slot), 1'000'000).value_or(std::vector<std::string>{}))
            {
                unsigned value{};
                if (digits(name, 6) && std::from_chars(name.data(), name.data() + name.size(), value).ec == std::errc{}) result.push_back(value);
            }
            std::ranges::sort(result, std::greater{});
            return result;
        }

        struct kept_career
        {
            fs::path folder;
            std::string number, id;
            hashes sha256;
            bool older{};
        };

        // The career from before the newest change, if its record can be read, it is still whole and it has an ID. None
        // after an Undo: that isn't undone again, unless an older career was in the place afterwards.
        std::optional<kept_career> way_back(const fs::path& run, const std::string& slot)
        {
            const auto numbers = kept_numbers(run, slot);
            if (numbers.empty()) return std::nullopt;
            const auto number = std::format("{:06}", numbers.front());
            const auto home = undo_folder(run, slot) / number;
            const auto record = read_record(home, slot);
            const bool older = look(home / older_name) == found::file;
            if (!record || record->id.empty() || (record->undo && !older) || !same_files(home / "old", record->before)) return std::nullopt;
            return kept_career{home / "old", number, record->id, record->before, older};
        }

        // ---- ending a change ----

        // What is known afterwards. From before to unknown a whole career is in the game's folder.
        enum class outcome
        {
            none,         // there was no change
            before,       // the career from before is there
            after,        // the changed one is there
            played_on,    // surely a later one of the same career
            older,        // one of the same career, but not surely later: the player has to know
            another,      // another career
            unknown,      // a whole one, but ours can't say which
            deleted,      // none: the player has deleted it in the game, or the whole run
            game_first,   // none: the game keeps a later one than ours and brings it back at its start. Still under way
            not_whole,    // one that can't be read, and none of ours is certain. Still under way
            blocked       // none, and none of ours is whole or can be read now. Still under way: no start
        };

        // The game's save keeper names a career that the player has deleted by the time.
        bool deleted_since(const fs::path& run, const std::string& slot, const std::string& time)
        {
            const auto mark = slot + ".deleted.";
            for (const auto& name : entries(run / "_sd" / "kept", 10'000).value_or(std::vector<std::string>{}))
                if (name.starts_with(mark) && digits(std::string_view(name).substr(mark.size()), 17) && name.substr(mark.size()) > time) return true;
            return false;
        }

        // The change is over for this career. Ours stays with the ones from before, everything that is in it.
        void file_away(const fs::path& run, const std::string& slot, const bool older)
        {
            const auto home = change_folder(run) / slot;
            if (unused(run, home, slot))
            {
                const auto rest = beside(run, ".tokens-" + versions::request_id());
                if (ready(rest)) move(home, rest / slot);
                return;
            }
            if (older && look(home / older_name) == found::nothing) write_file(home, older_name, "older");
            const auto numbers = kept_numbers(run, slot);
            const auto next = numbers.empty() ? 1u : numbers.front() + 1;
            const auto folder = undo_folder(run, slot);
            if (next <= 999'999 && ready(folder)) move(home, folder / std::format("{:06}", next));
        }

        // Ends the change of one career, or says why not. Only while the game is closed. Can be cut off anywhere and done
        // again. The table is in docs/show26.md#show-tokens; the first line that fits counts.
        outcome settle(const fs::path& run, const std::string& slot, const format& known, const probe& test)
        {
            const auto step = [&](const std::string_view name) { if (test.step) test.step(name); };
            const auto home = change_folder(run) / slot, place = saves(run) / slot, kept = run / "_sd" / "kept" / slot;
            const auto there = look(place), old = look(home / "old");
            if (look(home) != found::folder || there == found::unclear || old == found::unclear || look(home / "new") == found::unclear)
                return outcome::blocked; // a link, or not to be opened now
            const auto record = read_record(home, slot);
            const auto over = [&](const outcome result)
            {
                file_away(run, slot, result == outcome::older);
                step("back-filed");
                return result;
            };

            loaded live;
            const bool whole = there != found::nothing && load(place, known, live).empty();
            if (there != found::nothing && !whole && !live.broken) return outcome::not_whole;
            if (whole)
            {
                // The game can have written the title again, so SAVE_000 alone says which one it is.
                if (!record) return over(outcome::unknown);
                if (live.sha256[save] == record->after[save]) return over(outcome::after);
                if (live.sha256[save] == record->before[save]) return over(outcome::before);
                if (old == found::nothing) return over(outcome::unknown); // never touched by us, and played since
                if (record->id.empty() || live.inside.id != record->id) return over(outcome::another);
                loaded mine;
                return over(load(home / "old", known, mine).empty() && later(live, mine) ? outcome::played_on : outcome::older);
            }
            if (there == found::nothing && (look(run / "_sd") == found::nothing || (record && deleted_since(run, slot, record->time))))
                return over(outcome::deleted);

            const auto nothing_done = there == found::nothing ? outcome::blocked : outcome::not_whole;
            for (const bool first : {true, false})
            {
                const auto folder = home / (first ? "old" : "new");
                loaded mine, games;
                const auto problem = load(folder, known, mine);
                if (problem == "failed") return nothing_done; // perhaps only for now
                if (!problem.empty() || (record && mine.sha256 != (first ? record->before : record->after))) continue;
                if (load(kept, known, games).empty() && later(games, mine)) return outcome::game_first;
                step("back-before");
                if (there != found::nothing)
                {
                    unsigned number = 1;
                    while (look(home / std::format("broken-{}", number)) != found::nothing) ++number;
                    if (!move(place, home / std::format("broken-{}", number))) return outcome::not_whole;
                    step("back-aside");
                }
                if (!ready(saves(run)) || !move(folder, place)) return outcome::blocked;
                step("back-moved");
                if (!same_files(place, mine.sha256)) return outcome::blocked;
                return over(first ? outcome::before : outcome::after);
            }
            return nothing_done;
        }

        // Every change that is under way; in fact there is one at most. `kept`: when the career that Undo leads to was saved.
        outcome end_change(const fs::path& run, const format& known, const probe& test, std::int64_t* const kept = nullptr)
        {
            const auto work = change_folder(run);
            const auto kind = look(work);
            auto result = outcome::none;
            if (kind != found::nothing && kind != found::folder) return outcome::blocked;
            if (kind == found::folder)
            {
                const auto slots = entries(work, careers_limit);
                if (!slots) return outcome::blocked;
                for (const auto& slot : *slots)
                {
                    if (!career_id(slot)) continue;
                    result = (std::max)(result, settle(run, slot, known, test));
                    if (const auto before = kept && result == outcome::older ? way_back(run, slot) : std::nullopt) *kept = saved_at(before->folder).value_or(0);
                }
                RemoveDirectoryW(paths::extended(work).c_str()); // only when nothing is left in it
            }
            for (const auto& path : leftovers(run)) discard(run, path);
            return result;
        }

        // For the page: the career as it is now, in one word.
        std::string state_of(const hashes& value) { return sha256(value[title] + value[meta] + value[save]); }

        std::string shown_title(const loaded& value)
        {
            // Whatever is in there reaches the page as valid text without control characters.
            auto wide = utils::string::convert(value.title.substr(0, 400));
            std::erase_if(wide, [](const wchar_t c) { return c < 32 || (c >= 127 && c < 160); });
            auto text = utils::string::convert(wide);
            return text.empty() && !value.inside.last.empty() ? value.inside.first + ' ' + value.inside.last : text;
        }
    }

    fs::path change_folder(const fs::path& run) { return beside(run, ".tokens"); }

    bool under_way(const fs::path& run) { return look(change_folder(run)) != found::nothing; }

    ended bring_back(const fs::path& run, const format& known, const probe& test, std::int64_t* const kept)
    {
        const bool waits = under_way(run);
        if (!waits && leftovers(run).empty()) return ended::nothing;
        const closed_game closed(run);
        if (!closed) return waits ? ended::blocked : ended::nothing;
        switch (end_change(run, known, test, kept))
        {
        case outcome::before: return ended::taken_back;
        case outcome::older: return ended::older;
        case outcome::another: return ended::another;
        case outcome::game_first: return ended::game_first;
        case outcome::not_whole: return ended::not_whole;
        case outcome::blocked: return ended::blocked;
        default: return ended::nothing;
        }
    }

    std::optional<std::vector<career>> list(const fs::path& run, const format& known)
    {
        const closed_game closed(run);
        if (!closed) return std::nullopt;
        std::vector<career> result;
        for (const auto& id : entries(saves(run), 10'000).value_or(std::vector<std::string>{}))
        {
            if (!career_id(id) || look(saves(run) / id) == found::file) continue;
            if (result.size() == careers_limit) break;
            loaded value;
            career item{id};
            item.problem = load(saves(run) / id, known, value);
            if (item.problem.empty()) item.tokens = value.inside.tokens;
            item.title = shown_title(value);
            item.saved = value.saved ? value.saved : saved_at(saves(run) / id).value_or(0);
            item.state = state_of(value.sha256);
            if (const auto before = way_back(run, id))
            {
                item.undo = saved_at(before->folder);
                item.copy = before->number;
                item.older = before->older;
            }
            result.push_back(std::move(item));
        }
        std::ranges::sort(result, [](const career& a, const career& b) { return std::tie(b.saved, a.id) < std::tie(a.saved, b.id); });
        return result;
    }

    std::string change(const install& at, const request& wish, const std::int64_t now, const format& known, const probe& test)
    {
        using enum show26_progress::kept;
        const auto step = [&](const std::string_view name) { if (test.step) test.step(name); };
        const auto& run = at.run;
        const auto& slot = wish.id;
        const auto& tokens = wish.tokens;
        if (!career_id(slot)) return "failed";
        if (tokens && *tokens > most_tokens) return "number";
        const auto keep = [&](const show26_progress::ending end)
        {
            return show26_progress::keep(at.store, run, at.line, at.version, end, now);
        };
        const auto still_open = [](const outcome last) { return last == outcome::game_first ? "game" : "blocked"; };
        {
            const closed_game closed(run);
            if (!closed) return "playing";
            const auto last = end_change(run, known, test);
            if (under_way(run)) return still_open(last);
        }
        // The whole progress first, as before each Play. No copy, no change.
        if (const auto copied = keep(show26_progress::unseen(at.store, at.line)); copied != made && copied != unchanged)
            return copied == space ? "space" : "failed";
        step("copied");
        auto result = outcome::none;
        bool started{};
        {
            const closed_game closed(run);
            if (!closed) return "playing";
            if (under_way(run)) return "blocked";
            const auto place = saves(run) / slot;
            loaded present;
            if (auto error = load(place, known, present, tokens.has_value()); !error.empty()) return error;
            if (tokens && *tokens == present.inside.tokens) return {};

            std::vector<show26_progress::file> files;
            for (std::size_t i = 0; i < names.size(); ++i)
                files.push_back({std::format("_sd/savedata/{}/{}", slot, names[i]), present.sha256[i], present.sizes[i]});
            if (!show26_progress::newest_has(at.store, at.line, files)) return "failed";

            auto source = place;
            if (!tokens)
            {
                // The player said yes to this copy in the place of this career, as the page showed both.
                const auto before = way_back(run, slot);
                if (!before || before->number != wish.copy || state_of(present.sha256) != wish.state) return "failed";
                loaded earlier;
                if (auto error = load(before->folder, known, earlier); !error.empty()) return error;
                if (earlier.sha256 != before->sha256) return "failed";
                // The game can have saved another career into the same place. The name says nothing: many keep the game's own.
                if (present.inside.id != before->id || earlier.inside.id != before->id) return "another";
                source = before->folder;
            }
            const auto room = test.free ? test.free : paths::free_space(run);
            if (!room) return "failed";
            if (*room < present.sizes[save] * 3 + reserve_bytes) return "space";

            // Everything is made here first, so that the record of it can be the first thing on the drive.
            std::array<std::string, names.size()> bytes;
            const std::array value{static_cast<char>(tokens.value_or(0) & 0xff), static_cast<char>(tokens.value_or(0) >> 8)};
            for (const auto i : {title, meta, save})
                if (!(tokens && i != title) && !read_file(source / names[i], i == save ? packed_limit : title_limit, bytes[i]).empty()) return "failed";
            if (tokens)
            {
                const auto spot = present.data.data() + present.inside.tokens_at;
                const std::array original{spot[0], spot[1]};
                std::ranges::copy(value, spot);
                bytes[save] = pack(present.data);
                std::ranges::copy(original, spot);
                if (bytes[save].empty()) return "failed";
                bytes[meta] = raw_digest(sha256(bytes[save]));
            }
            change_record record{!tokens, present.inside.id, utc_now(), present.sha256, {}};
            for (std::size_t i = 0; i < names.size(); ++i) record.after[i] = sha256(bytes[i]);

            // In a folder that isn't in use yet, and read back.
            const auto staging = beside(run, ".tokens-" + versions::request_id());
            const auto fresh = staging / slot / "new", work = change_folder(run) / slot;
            const auto clean = utils::finally([&] { discard(run, staging); });
            if (auto error = write_file(staging / slot, record_name, record_text(slot, record)); !error.empty()) return error;
            step("recorded");
            for (const auto i : {title, meta, save})
            {
                if (auto error = write_file(fresh, names[i], bytes[i]); !error.empty()) return error;
                step(i == title ? "title-written" : i == meta ? "meta-written" : "written");
            }
            bytes = {};
            if (tokens && !holds(fresh, present.data, present.inside.tokens_at, value, record.after[save])) return "failed";
            present.data = {};
            const auto again = read_record(staging / slot, slot);
            if (!same_files(fresh, record.after) || !again || again->before != record.before || again->after != record.after) return "failed";
            step("read-back");
            if (!copy_times(source, fresh)) return "failed";
            // Still the career that was read and copied.
            if (!same_files(place, record.before)) return "failed";
            step("staged");

            if (!move(staging, change_folder(run))) return "failed";
            step("under-way");
            // The game can be started by hand, past our lock. This is the last moment to notice.
            started = game_runs(run);
            if (!started && move(place, work / "old"))
            {
                step("old-out");
                // Looked at once more: something can have taken a part of it away. Then the old one goes back.
                if (same_files(work / "new", record.after) && move(work / "new", place)) step("new-in");
            }
            // Whatever has happened: only what is really there now counts.
            for (unsigned i = 0; i < 5; ++i)
            {
                if (i) Sleep(200);
                result = end_change(run, known, {});
                if (result != outcome::blocked && result != outcome::not_whole) break;
            }
            step("over");
        }
        if (result != outcome::after)
            return started && result == outcome::before ? "playing" : result == outcome::before ? "failed" : result == outcome::another ? "another" :
                result == outcome::older || result == outcome::played_on || result == outcome::unknown ? "other" : still_open(result);
        // Without this one, the next Play would take the change for what a crash has left.
        auto copied = keep(show26_progress::ending::closed);
        for (unsigned i = 0; i < 3 && copied == busy; ++i)
        {
            Sleep(300);
            copied = keep(show26_progress::ending::closed);
        }
        if (copied != made && copied != unchanged) utils::logger::write("Show 26 careers: changed, but the copy of the progress afterwards couldn't be made");
        step("copied-again");
        return {};
    }
}
