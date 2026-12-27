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

        // Removes exactly what this module writes, and folders only when they are empty. Never anything else.
        void discard_career(const fs::path& folder)
        {
            for (const auto* name : names) DeleteFileW(paths::extended(folder / name).c_str());
            RemoveDirectoryW(paths::extended(folder).c_str());
        }

        // A staging folder, or a change that is over: <career>/new and the record. One with an "old" in it holds a
        // career of the player's and stays.
        void discard(const fs::path& work)
        {
            for (const auto& id : entries(work, careers_limit).value_or(std::vector<std::string>{}))
            {
                const auto home = work / id;
                if (!career_id(id) || look(home / "old") != found::nothing) continue;
                discard_career(home / "new");
                DeleteFileW(paths::extended(home / record_name).c_str());
                RemoveDirectoryW(paths::extended(home).c_str());
            }
            RemoveDirectoryW(paths::extended(work).c_str());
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
            unsigned tokens{};
            std::size_t tokens_at{};
            std::string first, last; // the player's name
        };

        // "" , "damaged" or "unknown".
        std::string understand(const std::string_view data, const format& known, contents& result)
        {
            if (data.size() != known.size || !data.starts_with("LE90")) return "unknown";
            const auto blocks = describe(data, known);
            if (blocks.empty()) return "unknown";

            const auto training = rows_of(data, blocks[1], "D_CR_TRNG_DATA", 1);
            if (!training) return "damaged";
            const auto& fields = blocks[1].tables.find("D_CR_TRNG_DATA")->second.fields;
            const auto tokens = fields.find("SHOW_TOKENS");
            if (tokens == fields.end() || tokens->second.size != 2) return "damaged";
            result.tokens_at = *training + static_cast<std::size_t>(tokens->second.at);
            result.tokens = number(data, result.tokens_at, 2);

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
            std::array<std::string, names.size()> sha256;
            std::array<std::uint64_t, names.size()> sizes{};
            std::string title;
            std::int64_t saved{};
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
            auto there = entries(folder, names.size());
            if (!there) return "damaged"; // a fourth file
            std::ranges::sort(*there);
            if (*there != std::vector<std::string>{names[meta], names[save], names[title]}) return "damaged";

            std::array<std::string, names.size()> bytes;
            for (std::size_t i = 0; i < names.size(); ++i)
            {
                if (auto error = read_file(folder / names[i], i == save ? packed_limit : title_limit, bytes[i]); !error.empty()) return error;
                result.sha256[i] = sha256(bytes[i]);
                result.sizes[i] = bytes[i].size();
            }
            result.title = bytes[title].substr(0, bytes[title].find('\0'));
            const auto time = saved_at(folder);
            if (!time) return "failed";
            result.saved = *time;
            if (bytes[meta] != raw_digest(result.sha256[save])) return "damaged";
            if (auto error = unpack(bytes[save], known.size, result.data); !error.empty()) return error;
            bytes = {};
            auto error = understand(result.data, known, result.inside);
            if (!keep_data) result.data = {};
            return error;
        }

        // The three files are still the ones that were read.
        bool same_files(const fs::path& folder, const std::array<std::string, names.size()>& sha256)
        {
            const auto there = entries(folder, names.size());
            if (!there || there->size() != names.size()) return false;
            for (std::size_t i = 0; i < names.size(); ++i)
                if (paths::sha256(paths::inspect(folder / names[i], false, true)) != sha256[i]) return false;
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

        // One zlib stream, as the game's own. `hash`: of the packed file, for META.
        std::string write_packed(const fs::path& folder, const std::string_view data, std::string& hash)
        {
            const auto output = archive::create_output(folder, names[save]);
            if (!output.file) return write_error();
            mz_stream stream{};
            if (mz_deflateInit(&stream, 6) != MZ_OK) return "failed";
            const auto end = utils::finally([&] { mz_deflateEnd(&stream); });
            stream.next_in = reinterpret_cast<const unsigned char*>(data.data());
            stream.avail_in = static_cast<unsigned>(data.size());
            utils::cryptography::sha256::stream sum;
            std::vector<unsigned char> buffer(256 * 1024);
            for (;;)
            {
                stream.next_out = buffer.data();
                stream.avail_out = static_cast<unsigned>(buffer.size());
                const auto result = mz_deflate(&stream, MZ_FINISH);
                if (result != MZ_OK && result != MZ_STREAM_END) return "failed";
                const auto count = buffer.size() - stream.avail_out;
                if (!count && result != MZ_STREAM_END) return "failed";
                sum.update(buffer.data(), count);
                if (!output.write(buffer.data(), count)) return write_error();
                if (result == MZ_STREAM_END) break;
            }
            hash = sum.finish_hex();
            return FlushFileBuffers(output.file.get()) ? "" : write_error();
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

        // ---- the careers from before ----

        std::vector<unsigned> kept_numbers(const fs::path& run, const std::string& id)
        {
            std::vector<unsigned> result;
            for (const auto& name : entries(undo_folder(run, id), 1'000'000).value_or(std::vector<std::string>{}))
            {
                unsigned value{};
                const auto last = name.data() + name.size();
                if (name.size() == 6 && std::from_chars(name.data(), last, value).ptr == last) result.push_back(value);
            }
            std::ranges::sort(result, std::greater{});
            return result;
        }

        // The career from before the newest change. None after an Undo: that isn't undone again.
        std::optional<fs::path> way_back(const fs::path& run, const std::string& id)
        {
            for (const auto value : kept_numbers(run, id))
            {
                const auto home = undo_folder(run, id) / std::format("{:06}", value);
                const auto kind = look(home / "old");
                if (kind == found::unclear) return std::nullopt;
                if (kind != found::folder) continue;
                // Without a readable record it is taken for a change: better one way back too many.
                rapidjson::Document doc;
                const auto json = versions::read_record(home / record_name);
                doc.Parse<rapidjson::kParseIterativeFlag>(json.data(), json.size());
                if (!doc.HasParseError() && doc.IsObject())
                    if (const auto is = doc.FindMember("kind"); is != doc.MemberEnd() && is->value.IsString() &&
                        std::string_view(is->value.GetString(), is->value.GetStringLength()) == "undo") return std::nullopt;
                return home / "old";
            }
            return std::nullopt;
        }

        // The career that a change has replaced goes to the ones that are kept.
        bool put_away(const fs::path& run, const std::string& id)
        {
            const auto numbers = kept_numbers(run, id);
            const auto next = numbers.empty() ? 1u : numbers.front() + 1;
            const auto folder = undo_folder(run, id);
            if (next > 999'999 || !ready(folder)) return false;
            const auto target = folder / std::format("{:06}", next);
            if (!move(change_folder(run) / id, target)) return false;
            discard_career(target / "new");
            return true;
        }

        // Only while the game is closed. False: it can't be ended now; everything is still there.
        bool end_change(const fs::path& run, bool& taken_back, const probe& test)
        {
            const auto step = [&](const std::string_view name) { if (test.step) test.step(name); };
            const auto work = change_folder(run);
            const auto kind = look(work);
            if (kind == found::folder)
            {
                const auto ids = entries(work, careers_limit);
                if (!ids) return false;
                for (const auto& id : *ids)
                {
                    if (!career_id(id)) continue;
                    const auto home = work / id, place = saves(run) / id;
                    const auto fresh = look(home / "new"), old = look(home / "old"), there = look(place), all = look(saves(run));
                    if (fresh == found::unclear || old == found::unclear || there == found::unclear || all == found::unclear) return false;
                    if (old == found::nothing)
                    {
                        // Cut off before the career was touched. If it is gone all the same, this may be the last one.
                        if (there == found::nothing && fresh == found::folder)
                        {
                            if (!move(home / "new", home / "old") || !put_away(run, id)) return false;
                        }
                        else taken_back |= fresh != found::nothing;
                        continue;
                    }
                    if (fresh != found::nothing && there == found::nothing && all == found::folder)
                    {
                        step("back-before");
                        if (!move(home / "old", place)) return false;
                        step("back-moved");
                        taken_back = true;
                        continue;
                    }
                    // Either the change was complete and only this was left, or something else put a career there
                    // meanwhile (the game's save keeper, an older version). It stays, and Undo leads to ours.
                    if (fresh != found::nothing) DeleteFileW(paths::extended(home / record_name).c_str());
                    if (!put_away(run, id)) return false;
                    step("back-put-away");
                }
                // By one rename, so that the run is free again even if a file in there can't be deleted right now.
                const auto rest = beside(run, ".tokens-" + versions::request_id());
                if (!move(work, rest)) return false;
                step("back-over");
            }
            else if (kind != found::nothing) return false;
            for (const auto& path : leftovers(run)) discard(path);
            return true;
        }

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

    ended bring_back(const fs::path& run, const probe& test)
    {
        const bool waits = under_way(run);
        if (!waits && leftovers(run).empty()) return ended::nothing;
        const closed_game closed(run);
        if (!closed) return waits ? ended::failed : ended::nothing;
        bool taken_back{};
        if (!end_change(run, taken_back, test)) return ended::failed;
        return taken_back ? ended::taken_back : ended::nothing;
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
            if (const auto before = way_back(run, id)) item.undo = saved_at(*before);
            result.push_back(std::move(item));
        }
        std::ranges::sort(result, [](const career& a, const career& b) { return std::tie(b.saved, a.id) < std::tie(a.saved, b.id); });
        return result;
    }

    std::string change(const install& at, const std::string& id, const std::optional<unsigned> tokens, const std::int64_t now,
                       const format& known, const probe& test)
    {
        using enum show26_progress::kept;
        const auto step = [&](const std::string_view name) { if (test.step) test.step(name); };
        const auto& run = at.run;
        if (!career_id(id)) return "failed";
        if (tokens && *tokens > most_tokens) return "number";
        const auto keep = [&](const show26_progress::ending end)
        {
            return show26_progress::keep(at.store, run, at.line, at.version, end, now);
        };
        {
            const closed_game closed(run);
            bool taken_back{};
            if (!closed) return "playing";
            if (!end_change(run, taken_back, test)) return "failed";
        }
        // The whole progress first, as before each Play. No copy, no change.
        if (const auto copied = keep(show26_progress::unseen(at.store, at.line)); copied != made && copied != unchanged)
            return copied == space ? "space" : "failed";
        step("copied");
        {
            const closed_game closed(run);
            if (!closed) return "playing";
            if (under_way(run)) return "failed";
            const auto place = saves(run) / id;
            loaded present;
            if (auto error = load(place, known, present, tokens.has_value()); !error.empty()) return error;
            if (tokens && *tokens == present.inside.tokens) return {};

            std::vector<show26_progress::file> files;
            for (std::size_t i = 0; i < names.size(); ++i)
                files.push_back({std::format("_sd/savedata/{}/{}", id, names[i]), present.sha256[i], present.sizes[i]});
            if (!show26_progress::newest_has(at.store, at.line, files)) return "failed";

            const auto before = tokens ? std::nullopt : way_back(run, id);
            loaded earlier;
            if (!tokens)
            {
                if (!before) return "failed";
                if (auto error = load(*before, known, earlier); !error.empty()) return error;
                // The game can have saved another career into the same place.
                if (earlier.inside.first != present.inside.first || earlier.inside.last != present.inside.last) return "another";
            }
            const auto room = test.free ? test.free : paths::free_space(run);
            if (!room) return "failed";
            if (*room < present.sizes[save] * 3 + reserve_bytes) return "space";

            // The new career, complete and read back, in a folder that isn't in use yet.
            const auto staging = beside(run, ".tokens-" + versions::request_id());
            const auto fresh = staging / id / "new", work = change_folder(run) / id;
            const auto clean = utils::finally([&] { discard(staging); });
            std::array<std::string, names.size()> wanted;
            std::string bytes;
            for (const auto i : {title, meta, save})
            {
                if (tokens && i != title) continue;
                if (auto error = read_file((tokens ? place : *before) / names[i], i == save ? packed_limit : title_limit, bytes);
                    !error.empty()) return "failed";
                wanted[i] = sha256(bytes);
                if (wanted[i] != (tokens ? present : earlier).sha256[i]) return "failed";
                if (auto error = write_file(fresh, names[i], bytes); !error.empty()) return error;
            }
            step("title-written");
            if (tokens)
            {
                const std::array value{static_cast<char>(*tokens & 0xff), static_cast<char>(*tokens >> 8)};
                const auto spot = present.data.data() + present.inside.tokens_at;
                const std::array original{spot[0], spot[1]};
                std::ranges::copy(value, spot);
                auto error = write_packed(fresh, present.data, wanted[save]);
                std::ranges::copy(original, spot);
                if (!error.empty()) return error;
                step("packed-written");
                if (error = write_file(fresh, names[meta], raw_digest(wanted[save])); !error.empty()) return error;
                wanted[meta] = sha256(raw_digest(wanted[save]));
                if (!holds(fresh, present.data, present.inside.tokens_at, value, wanted[save])) return "failed";
                present.data = {};
            }
            if (!same_files(fresh, wanted)) return "failed";
            step("read-back");
            if (auto error = write_file(staging / id, record_name, tokens ? R"({"schema":1,"kind":"set"})" : R"({"schema":1,"kind":"undo"})");
                !error.empty()) return error;
            if (!copy_times(tokens ? place : *before, fresh)) return "failed";
            // Still the career that was read and copied.
            if (!same_files(place, present.sha256)) return "failed";
            step("staged");

            const auto give_up = [&]() -> std::string
            {
                // If this fails five times, everything is still there, and the next bring_back() does it.
                bool taken_back{};
                for (unsigned i = 0; i < 5 && !end_change(run, taken_back, {}); ++i) {}
                return "failed";
            };
            if (!move(staging, change_folder(run))) return "failed";
            step("under-way");
            if (!move(place, work / "old")) return give_up();
            step("old-out");
            if (!move(work / "new", place)) return give_up();
            step("new-in");
            if (!same_files(place, wanted) && move(place, work / "new")) return give_up();
            bool taken_back{};
            end_change(run, taken_back, {}); // puts the old one away; if it can't now, the next bring_back() does
            step("over");
        }
        // Without this one, the next Play would take the change for what a crash has left.
        keep(show26_progress::ending::closed);
        step("copied-again");
        return {};
    }
}
