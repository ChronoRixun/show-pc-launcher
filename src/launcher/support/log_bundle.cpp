#include "std_include.hpp"
#include "log_bundle.hpp"
#include "settings_files.hpp"
#include "show23/play_session.hpp"

#include "mods/pack_order.hpp"
#include "games/show26_install.hpp"
#include "games/show26.hpp"
#include "games/show26_run_lock.hpp"
#include "show23/input_paths.hpp"

#include <brand.hpp>
#include <miniz.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>
#include <utils/finally.hpp>
#include <utils/string.hpp>

#include <charconv>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <map>
#include <limits>
#include <set>
#include <sstream>

namespace support
{
    namespace
    {
        namespace fs = std::filesystem;

        // A long log keeps its beginning (versions and settings) and its end. The size pass shortens the
        // largest ends first.
        constexpr std::uint64_t head_bytes = 300 * 1024;
        constexpr std::uint64_t tail_bytes = 4 * 1024 * 1024;
        // Never shrink the end of a log below this (a few lines stay readable).
        constexpr std::size_t minimum_tail = 512;
        constexpr std::size_t default_limit = 9000000;

        bool slash(char c)
        {
            return c == '\\' || c == '/';
        }

        bool name_char(char c)
        {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                c == '_' || static_cast<unsigned char>(c) >= 128;
        }

        bool drive_path(std::string_view text)
        {
            return text.size() >= 3 && ((text[0] >= 'A' && text[0] <= 'Z') || (text[0] >= 'a' && text[0] <= 'z')) &&
                text[1] == ':' && slash(text[2]);
        }

        bool linux_path(std::string_view text, bool wine)
        {
            constexpr std::string_view roots[] = {"/home", "/var/home", "/root", "/run/media", "/mnt", "/media"};
            return std::ranges::any_of(roots, [&](std::string_view root)
            {
                if (text.size() < root.size()) return false;
                for (std::size_t i = 0; i < root.size(); ++i)
                {
                    const auto c = wine && text[i] >= 'A' && text[i] <= 'Z' ? text[i] + ('a' - 'A') : text[i];
                    if (c != root[i] && !(wine && root[i] == '/' && slash(text[i]))) return false;
                }
                return text.size() == root.size() || slash(text[root.size()]) ||
                    std::string_view(" \t\r\n\"'<>|?*").find(text[root.size()]) != text.npos;
            });
        }

        struct private_path
        {
            std::size_t length{};
            char drive{};
            bool linux{};
            std::string_view filename;
        };

        private_path path_at(std::string_view text, bool single_quoted)
        {
            auto body = text;
            const bool unc = body.size() >= 2 && slash(body[0]) && slash(body[1]);
            if (unc && body.size() >= 4 && (body[2] == '?' || body[2] == '.') && slash(body[3]))
                body.remove_prefix(4);

            const bool drive = drive_path(body);
            const bool linux = drive && (body[0] == 'Z' || body[0] == 'z') ? linux_path(body.substr(2), true) :
                !unc && linux_path(body, false);
            if (!unc && !drive && !linux) return {};
            std::size_t end = drive ? 3 : unc && body.size() == text.size() ? 2 : 0;
            for (; end < body.size(); ++end)
            {
                const auto c = body[end];
                if (static_cast<unsigned char>(c) < 32 || std::string_view("\"<>|?*:").find(c) != text.npos)
                    break;
                // An apostrophe inside a name (O'Brien) is part of the path.
                if (single_quoted && c == '\'' && (end + 1 == body.size() || !name_char(body[end + 1])))
                    break;
            }
            const auto taken = body.substr(0, end);
            const auto separator = taken.find_last_of("/\\");
            const auto filename = separator == text.npos ? std::string_view{} : taken.substr(separator + 1);
            constexpr std::string_view files[] = {"properties.json", "set.json", "pack.json", "eboot.bin",
                "param.json", "param.sfo", "show-pc.log", "show-pc.previous.log"};
            return {text.size() - body.size() + taken.size(), drive && !linux ? body[0] : '\0', linux,
                std::ranges::find(files, filename) != std::end(files) ? filename : std::string_view{}};
        }

        std::string redact_log_text(std::string_view text, const std::vector<redaction>& packs = {}, bool check_value = false)
        {
            std::string out;
            out.reserve(text.size());
            bool single_quoted = false;
            for (std::size_t at = 0; at < text.size();)
            {
                const auto rest = text.substr(at);
                const bool boundary = !at || !name_char(text[at - 1]);
                const auto scheme = rest.starts_with("https://") ? 8u : rest.starts_with("http://") ? 7u : 0u;
                if (boundary && scheme)
                {
                    const auto end = rest.find_first_of(" \t\r\n\"'<>");
                    const auto url = rest.substr(0, end);
                    out.append(url.substr(0, url.find_first_of("?#", scheme)));
                    at += url.size();
                    continue;
                }
                if (const auto path = boundary || drive_path(rest) ? path_at(rest, single_quoted) : private_path{}; path.length)
                {
                    const bool whole_value = check_value && at == 0 && path.length == text.size();
                    if (path.drive && !whole_value)
                    {
                        out.push_back(path.drive);
                        out += ":\\";
                    }
                    out += whole_value ? "<redacted>" : "[path]";
                    if (!path.filename.empty())
                    {
                        out += path.linux ? '/' : '\\';
                        out.append(path.filename);
                    }
                    at += path.length;
                    continue;
                }
                const auto pack = std::ranges::find_if(packs, [&](const redaction& name)
                {
                    return rest.starts_with(name.value) && (boundary || !name_char(name.value.front())) &&
                        (rest.size() == name.value.size() || !name_char(rest[name.value.size()]) || !name_char(name.value.back()));
                });
                if (pack != packs.end())
                {
                    out.append(pack->placeholder);
                    at += pack->value.size();
                    continue;
                }
                if (rest.front() == '\'' && (boundary || rest.size() == 1 || !name_char(rest[1])))
                    single_quoted = !single_quoted;
                out += text[at++];
            }
            return out;
        }

        std::string redact_checks(std::string_view json)
        {
            rapidjson::Document doc;
            doc.Parse<rapidjson::kParseIterativeFlag | rapidjson::kParseValidateEncodingFlag>(json.data(), json.size());
            if (!doc.IsArray()) return "[check details redacted]";
            for (auto& row : doc.GetArray())
            {
                if (!row.IsObject()) return "[check details redacted]";
                const auto values = row.FindMember("values");
                if (values == row.MemberEnd() || !values->value.IsObject()) continue;
                // Not GetObject(): windows.h defines that name as a macro.
                for (auto field = values->value.MemberBegin(); field != values->value.MemberEnd(); ++field)
                {
                    auto& value = field->value;
                    if (!value.IsString()) continue;
                    const auto safe = redact_log_text({value.GetString(), value.GetStringLength()}, {}, true);
                    value.SetString(safe.data(), static_cast<rapidjson::SizeType>(safe.size()), doc.GetAllocator());
                }
            }
            rapidjson::StringBuffer output;
            rapidjson::Writer<rapidjson::StringBuffer> writer(output);
            doc.Accept(writer);
            return {output.GetString(), output.GetSize()};
        }

        template <typename Handle>
        void for_log_lines(std::string_view text, Handle handle)
        {
            while (!text.empty())
            {
                const auto end = text.find('\n');
                auto line = text.substr(0, end);
                const bool cr = line.ends_with('\r');
                if (cr) line.remove_suffix(1);
                handle(line, end == text.npos ? (cr ? "\r" : "") : (cr ? "\r\n" : "\n"));
                if (end == text.npos) break;
                text.remove_prefix(end + 1);
            }
        }

        // The path as logs write it: UTF-8, backslashes, no \\?\ in front and no separator at the end.
        std::string plain_folder(const fs::path& path)
        {
            auto text = utils::string::path_to_utf8(path);
            std::ranges::replace(text, '/', '\\');
            if (text.starts_with("\\\\?\\UNC\\")) text.replace(0, 8, "\\\\");
            else if (text.starts_with("\\\\?\\")) text.erase(0, 4);
            while (text.size() > 3 && text.back() == '\\') text.pop_back();
            return text;
        }

        void find_pack_names(std::string_view text, std::vector<redaction>& packs)
        {
            const auto add = [&](std::string_view name)
            {
                if (!name.empty() && std::ranges::none_of(packs, [&](const redaction& pack) { return pack.value == name; }))
                    packs.push_back({std::string(name), "Pack " + std::to_string(packs.size() + 1)});
            };
            for_log_lines(text, [&](std::string_view line, std::string_view)
            {
                const auto skipped = line.find("skipped mod ");
                if (skipped == line.npos) return;
                line.remove_prefix(skipped + std::string_view("skipped mod ").size());
                const auto reason = line.find(": ");
                if (reason == line.npos) return;
                add(line.substr(0, reason));
                line.remove_prefix(reason + 2);
                const auto other = line.find("' also replaces ");
                if (line.starts_with('\'') && other != line.npos) add(line.substr(1, other - 1));
            });
        }

        std::size_t merged_names(std::string_view text)
        {
            std::size_t count{};
            const auto count_end = std::from_chars(text.data(), text.data() + text.size(), count);
            if (count_end.ec == std::errc{} && text.substr(count_end.ptr - text.data()).starts_with(" names"))
                return count;

            // Older launchers report up to five quoted pairs and the number of remaining pairs.
            constexpr std::string_view pair = "\xe2\x80\x9d with \xe2\x80\x9c";
            constexpr std::string_view more = "\xe2\x80\x9d and ";
            for (auto at = text.find(pair); at != text.npos; at = text.find(pair, at + pair.size())) count += 2;
            if (const auto at = text.rfind(more); at != text.npos)
            {
                std::size_t pairs{};
                const auto extra = std::from_chars(text.data() + at + more.size(), text.data() + text.size(), pairs);
                if (extra.ec == std::errc{} && text.substr(extra.ptr - text.data()) == " more" &&
                    pairs <= ((std::numeric_limits<std::size_t>::max)() - count) / 2)
                    count += pairs * 2;
            }
            return count;
        }

        std::string redact_launcher_log(const std::string& text, const std::vector<redaction>& packs)
        {
            std::string out;
            for_log_lines(text, [&](std::string_view line, std::string_view ending)
            {
                constexpr std::string_view online = "online play could not start (";
                constexpr std::string_view merge = "merged folders whose names differ only in case:";
                auto event = line;
                if (event.starts_with("    ")) event.remove_prefix(4); // Debug message indentation.
                if (event.starts_with("setup check ") && event.find(": ") != event.npos)
                {
                    const auto split = line.find(": ") + 2;
                    out.append(line.substr(0, split)).append(redact_checks(line.substr(split)));
                }
                else if (const auto at = line.find(merge); at != line.npos && line.substr(at + merge.size()).starts_with(' '))
                {
                    const auto split = at + merge.size();
                    const auto count = merged_names(line.substr(split + 1));
                    out.append(redact_log_text(line.substr(0, split), packs));
                    if (count) out.append(" ").append(std::to_string(count)).append(" names");
                }
                else
                {
                    if (const auto start = line.find(online); start != line.npos)
                    {
                        const auto code_end = line.find("):", start + online.size());
                        if (code_end != line.npos) line = line.substr(0, code_end + 1);
                    }
                    // In two parts: the packager refuses any launcher that contains the whole marker.
                    constexpr std::string_view hooks = "LAUNCHER_TEST_HOOKS_";
                    if (event.starts_with(hooks) && event.substr(hooks.size()).starts_with("BUILD:"))
                    {
                        const auto label_end = line.find(':', line.find(':') + 1);
                        if (label_end != line.npos) line = line.substr(0, label_end);
                    }
                    out.append(redact_log_text(line, packs));
                }
                out.append(ending);
            });
            return out;
        }

        std::string lower(std::string text)
        {
            for (char& c : text)
                if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            return text;
        }

        bool ends_with(std::string_view value, std::string_view suffix)
        {
            return value.size() >= suffix.size() &&
                value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
        }

        bool digits(std::string_view text)
        {
            return !text.empty() && text.find_first_not_of("0123456789") == std::string_view::npos;
        }

        unsigned number(std::string_view text)
        {
            unsigned value = 0;
            for (const char c : text) value = value * 10 + static_cast<unsigned>(c - '0');
            return value;
        }

        // engine-20261210-180531-12345-1.log -> rest "20261210-180531-12345-1".
        bool play_suffix(std::string_view rest, std::uint64_t& order)
        {
            if (rest.size() < 19 || rest[8] != '-' || rest[15] != '-') return false;
            if (!digits(rest.substr(0, 8)) || !digits(rest.substr(9, 6))) return false;
            const auto third = rest.find('-', 16);
            if (third == std::string_view::npos || third == 16) return false;
            if (!digits(rest.substr(16, third - 16)) || !digits(rest.substr(third + 1))) return false;
            SYSTEMTIME time{};
            time.wYear = static_cast<WORD>(number(rest.substr(0, 4)));
            time.wMonth = static_cast<WORD>(number(rest.substr(4, 2)));
            time.wDay = static_cast<WORD>(number(rest.substr(6, 2)));
            time.wHour = static_cast<WORD>(number(rest.substr(9, 2)));
            time.wMinute = static_cast<WORD>(number(rest.substr(11, 2)));
            time.wSecond = static_cast<WORD>(number(rest.substr(13, 2)));
            FILETIME stamp{};
            if (!SystemTimeToFileTime(&time, &stamp)) return false;
            order = (static_cast<std::uint64_t>(stamp.dwHighDateTime) << 32) | stamp.dwLowDateTime;
            return true;
        }

        // card-import-12345-6789012-1.log: <pid>-<tick>-<sequence>.
        bool import_suffix(std::string_view rest)
        {
            unsigned groups = 0;
            while (!rest.empty())
            {
                const auto dash = rest.find('-');
                if (!digits(rest.substr(0, dash))) return false;
                ++groups;
                if (dash == std::string_view::npos) break;
                rest.remove_prefix(dash + 1);
            }
            return groups == 3;
        }

        std::uint64_t filetime_value(const FILETIME& value)
        {
            return (static_cast<std::uint64_t>(value.dwHighDateTime) << 32) | value.dwLowDateTime;
        }

        std::string utc_iso(const std::int64_t seconds)
        {
            const std::time_t value = static_cast<std::time_t>(seconds);
            std::tm parts{};
            gmtime_s(&parts, &value);
            char text[32]{};
            std::snprintf(text, sizeof(text), "%04d-%02d-%02dT%02d:%02d:%02dZ",
                parts.tm_year + 1900, parts.tm_mon + 1, parts.tm_mday, parts.tm_hour, parts.tm_min, parts.tm_sec);
            return text;
        }

        std::string utc_stamp(const std::int64_t seconds)
        {
            const std::time_t value = static_cast<std::time_t>(seconds);
            std::tm parts{};
            gmtime_s(&parts, &value);
            char text[32]{};
            std::snprintf(text, sizeof(text), "%04d%02d%02d-%02d%02d%02d",
                parts.tm_year + 1900, parts.tm_mon + 1, parts.tm_mday, parts.tm_hour, parts.tm_min, parts.tm_sec);
            return text;
        }

        struct candidate
        {
            fs::path path;
            std::string name;
            std::string run;
            std::uint64_t order{};
            std::uint64_t size{};
            std::string edition_prefix;
        };

        bool trusted_name(const std::string& name_lower, const std::vector<std::string>& prefixes,
                          const bool group, candidate& out)
        {
            if (!ends_with(name_lower, ".log")) return false;
            const auto stem = std::string_view(name_lower).substr(0, name_lower.size() - 4);
            if (prefixes.empty())
            {
                // The Show 26 folder holds this game's logs only: every file is a run of its own.
                out.run = name_lower;
                return true;
            }
            for (const auto& prefix : prefixes)
            {
                if (stem.size() <= prefix.size() + 1 || !stem.starts_with(prefix) || stem[prefix.size()] != '-') continue;
                const auto rest = stem.substr(prefix.size() + 1);
                if (prefix == "edition" || prefix == "edition-originals")
                {
                    const auto dash = rest.find('-');
                    if (import_suffix(rest) || (prefix == "edition" && dash != rest.npos &&
                        digits(rest.substr(0, dash)) && digits(rest.substr(dash + 1))))
                    {
                        out.edition_prefix = prefix;
                        return true;
                    }
                    continue;
                }
                if (prefix != "unpack")
                {
                    std::uint64_t order = 0;
                    if (group && play_suffix(rest, order))
                    {
                        out.order = order;
                        out.run = std::string(rest);
                        return true;
                    }
                    if (import_suffix(rest))
                    {
                        // One import per run; the run is ordered by the file's own time.
                        out.run = name_lower;
                        return true;
                    }
                    continue;
                }
                // Setup's unpack-<YMDTHMS>-<staging>-<base|update>.log: one run per file.
                out.run = name_lower;
                return true;
            }
            return false;
        }

        void collect(const fs::path& folder, const std::vector<std::string>& prefixes, const bool group,
                     std::vector<candidate>& found)
        {
            if (folder.empty()) return;
            const auto directory = show23::input_paths::inspect(folder);
            if (!directory.directory || directory.error != show23::input_paths::path_error::none) return;
            WIN32_FIND_DATAW data{};
            const auto search = show23::input_paths::extended(directory.path / L"*");
            const auto handle = FindFirstFileW(search.c_str(), &data);
            if (handle == INVALID_HANDLE_VALUE) return;
            do
            {
                if (data.cFileName[0] == L'.' && (data.cFileName[1] == L'\0' ||
                    (data.cFileName[1] == L'.' && data.cFileName[2] == L'\0'))) continue;
                // Subfolders (even one named *.log) and links/junctions are never read.
                if (data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
                const std::string name = utils::string::convert(data.cFileName);
                candidate item{};
                if (!trusted_name(lower(name), prefixes, group, item)) continue;
                item.path = directory.path / data.cFileName;
                item.name = name;
                item.size = (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
                if (item.order == 0) item.order = filetime_value(data.ftLastWriteTime);
                found.push_back(std::move(item));
            }
            while (FindNextFileW(handle, &data));
            FindClose(handle);
        }

        // One run folder below the Show 26 run root. Only plain folders are ever listed.
        struct run_folder
        {
            fs::path path;
            std::string name;
            std::uint64_t time{};
        };

        void list_run_folders(const fs::path& root, std::vector<run_folder>& out)
        {
            WIN32_FIND_DATAW data{};
            const auto search = show23::input_paths::extended(root / L"*");
            const auto handle = FindFirstFileW(search.c_str(), &data);
            if (handle == INVALID_HANDLE_VALUE) return;
            do
            {
                if (data.cFileName[0] == L'.' && (data.cFileName[1] == L'\0' ||
                    (data.cFileName[1] == L'.' && data.cFileName[2] == L'\0'))) continue;
                // The run folders themselves: no links or junctions, and nothing below this level.
                if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
                    (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
                out.push_back({root / data.cFileName, utils::string::convert(data.cFileName),
                    filetime_value(data.ftLastWriteTime)});
            }
            while (FindNextFileW(handle, &data));
            FindClose(handle);
        }

        // The plain *.log files directly in one run folder. Names are the ZIP's "run/<id>/<file>".
        void collect_run_files(const run_folder& folder, std::vector<candidate>& found)
        {
            WIN32_FIND_DATAW data{};
            const auto search = show23::input_paths::extended(folder.path / L"*");
            const auto handle = FindFirstFileW(search.c_str(), &data);
            if (handle == INVALID_HANDLE_VALUE) return;
            do
            {
                if (data.cFileName[0] == L'.' && (data.cFileName[1] == L'\0' ||
                    (data.cFileName[1] == L'.' && data.cFileName[2] == L'\0'))) continue;
                if (data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
                const auto name = utils::string::convert(data.cFileName);
                if (!ends_with(lower(name), ".log")) continue;
                candidate item{};
                item.path = folder.path / data.cFileName;
                item.name = "run/" + folder.name + "/" + name;
                item.size = (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
                item.order = filetime_value(data.ftLastWriteTime);
                found.push_back(std::move(item));
            }
            while (FindNextFileW(handle, &data));
            FindClose(handle);
        }

        struct log_text
        {
            std::string head, tail;
            std::uint64_t original{}, omitted{}; // bytes in the file, bytes left out between head and tail
        };

        bool read_part(const HANDLE file, const std::uint64_t from, const std::uint64_t count, std::string& out)
        {
            LARGE_INTEGER at{};
            at.QuadPart = static_cast<LONGLONG>(from);
            if (!SetFilePointerEx(file, at, nullptr, FILE_BEGIN)) return false;
            out.resize(static_cast<std::size_t>(count));
            std::size_t done = 0;
            while (done < out.size())
            {
                DWORD read = 0;
                const auto wanted = static_cast<DWORD>((std::min)(out.size() - done, std::size_t{1} << 20));
                if (!ReadFile(file, out.data() + done, wanted, &read, nullptr) || !read) break;
                done += read;
            }
            out.resize(done);
            return true;
        }

        // Head and tail hold whole lines only. A cut can land inside a name or a path such as
        // C:\Users\<name>\...: the rest of it would no longer match a redaction.
        bool read_log(const fs::path& path, log_text& out)
        {
            out = {};
            const auto file = CreateFileW(show23::input_paths::extended(path).c_str(), GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (file == INVALID_HANDLE_VALUE) return false;
            BY_HANDLE_FILE_INFORMATION info{};
            if (!GetFileInformationByHandle(file, &info) || GetFileType(file) != FILE_TYPE_DISK ||
                (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) || info.nNumberOfLinks != 1)
            {
                CloseHandle(file);
                return false;
            }
            LARGE_INTEGER size{};
            bool ok = GetFileSizeEx(file, &size) != FALSE;
            if (ok)
            {
                out.original = static_cast<std::uint64_t>(size.QuadPart);
                if (out.original > head_bytes)
                {
                    ok = read_part(file, 0, head_bytes, out.head);
                    const auto line = out.head.rfind('\n');
                    out.head.resize(line == std::string::npos ? 0 : line + 1);
                }
                const auto rest = out.original - out.head.size();
                const auto take = (std::min)(rest, tail_bytes);
                ok = ok && read_part(file, out.original - take, take, out.tail);
                if (take < rest)
                {
                    const auto line = out.tail.find('\n');
                    out.tail.erase(0, line == std::string::npos ? out.tail.size() : line + 1);
                }
                out.omitted = rest - (std::min)(rest, static_cast<std::uint64_t>(out.tail.size()));
            }
            CloseHandle(file);
            return ok;
        }

        // The v1 support format. Check the record shape here, leaving shader references and
        // the meaning of values to the reader that merges lists from different graphics cards.
        std::string_view take(std::string_view& rest, char separator)
        {
            const auto end = rest.find(separator);
            const auto token = rest.substr(0, end);
            rest.remove_prefix(end == rest.npos ? rest.size() : end + 1);
            return token;
        }

        bool known_field(std::string_view key, bool module)
        {
            constexpr std::string_view modules[] = {
                "code", "back", "ud", "cur", "rb", "rs", "sb", "si", "ss", "wave", "scratch", "lds", "vsout",
                "ucp", "fa", "fb", "dyn", "iv", "ii", "idraw", "clip", "cscale", "coffset", "mprim", "mops",
                "mppg", "mvpg", "mmaxv", "mmaxp", "mprov", "mfast", "tmh", "ticp", "tocp", "tls", "ths",
                "tpb", "tps", "tdom", "tpart", "ttopo", "attr", "vbuf", "pbmask", "pbtests", "pblend", "sysbase",
                "custom", "center", "sample", "centroid", "smask", "unorm", "uint", "sint", "round", "omode",
                "posx", "posy", "posz", "posw", "face", "faceall", "anc", "noper", "param", "kill", "zexp",
                "mexp", "uac", "sshade", "dual", "primid", "asrc", "early", "emap", "in", "fm", "tid", "wgr",
                "async", "dims", "ldsbuf", "ithreads", "tgsize", "gx", "gy", "gz", "t", "sub", "mt", "mlds",
                "mscratch", "msub", "mwave"
            };
            constexpr std::string_view pipelines[] = {
                "v", "p", "fv", "fp", "plain", "cc", "depth", "stencil", "neg", "noclip", "restart", "sshade",
                "a2c", "pvlast", "topo", "pcp", "ms", "poly", "vb", "va"
            };
            if (module) return std::ranges::find(modules, key) != std::end(modules);
            return std::ranges::find(pipelines, key) != std::end(pipelines) ||
                (key.size() == 2 && (key[0] == 'c' || key[0] == 'm' || key[0] == 'b') && key[1] >= '0' && key[1] <= '7');
        }

        bool valid_graphics_list(std::string_view bytes)
        {
            const auto hex = [](std::string_view value, std::size_t length)
            {
                return value.size() == length && value.find_first_not_of("0123456789abcdef") == value.npos;
            };
            if (!bytes.ends_with('\n')) return false;
            bool modules = false, pipelines = false;
            std::size_t lines = 0;
            while (!bytes.empty())
            {
                auto line = take(bytes, '\n');
                if (line.ends_with('\r')) line.remove_suffix(1);
                if (++lines > 6000 || line.size() > 4096 || line.ends_with(' ')) return false;
                if (lines == 1)
                {
                    if (line != "# kyty pipeline manifest v1") return false;
                    continue;
                }
                if (bytes.empty() && line == "# includes packaged pipeline records") break;
                const bool module = line.starts_with("M ");
                if (!module && !line.starts_with("P ")) return false;
                line.remove_prefix(2);
                if (module)
                {
                    if (!hex(take(line, ' '), 12)) return false;
                    const auto stage = take(line, ' ');
                    if (stage != "vs" && stage != "ps" && stage != "cs") return false;
                    modules = true;
                }
                else pipelines = true;
                std::set<std::string_view> seen;
                while (!line.empty())
                {
                    auto token = take(line, ' ');
                    const bool flag = token.find('=') == token.npos;
                    const auto key = take(token, '=');
                    if (!known_field(key, module) || !seen.insert(key).second) return false;
                    if ((key == "code" || key == "back") && !hex(token, 16)) return false;
                    if (!flag && (token.empty() || token.size() > 3000 ||
                        token.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.,:/+-") != token.npos))
                        return false;
                }
                if (module && !seen.contains("code")) return false;
            }
            return modules && pipelines;
        }

        // A player called "ps", "Float" or "Ace" would be found in every list and theirs would never arrive.
        // Such a word says nothing about a person here: it belongs to the format, or is only a number or code.
        bool ordinary_word(const std::string& name)
        {
            constexpr std::string_view values[] = {
                "vs", "ps", "cs", "st", "sw", "sd", "cf", "ir", "im", "is", "te", "tc", "tm", "d", "f", "m", "n", "t",
                "oob", "empty", "cube", "dg", "fmask", "heap", "r8ao", "1d", "2d", "3d", "float", "uint", "sint",
                "unorm", "snorm", "srgb", "none", "invalid", "unknown", "fill", "line", "point", "rectangle",
                "kyty", "pipeline", "manifest", "includes", "packaged", "records", "v1"
            };
            const auto word = lower(name);
            return word.find_first_not_of("0123456789abcdef") == word.npos || known_field(word, true) ||
                known_field(word, false) || std::ranges::find(values, word) != std::end(values);
        }

        constexpr auto graphics_running = "not included (the game is running)";
        constexpr auto graphics_missing = "not included (missing)";
        constexpr auto graphics_unreadable = "not included (not readable)";
        constexpr auto graphics_invalid = "not included (not in the known form)";
        constexpr auto graphics_large = "not included (too big)";

        std::string_view read_graphics_list(const bundle_options& options, std::string& bytes)
        {
            namespace paths = show23::input_paths;
            if (options.show26_playing) return graphics_running;
            if (options.show26_run.empty()) return graphics_missing;

            // Play tries its lock only once. Probe the existing file and release the byte immediately.
            // A run that has never been played may have no lock file yet.
            const auto lock_path = show26::run_lock(options.show26_run);
            const auto lock = paths::inspect(lock_path, true, true, true);
            if (lock.error != paths::path_error::none || lock.directory || lock.links > 1) return graphics_unreadable;
            OVERLAPPED offset{};
            if (lock.present)
            {
                const auto handle = lock.pins.back().get();
                if (!LockFileEx(handle, LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &offset)) return graphics_running;
                if (!UnlockFileEx(handle, 0, 1, 0, &offset)) return graphics_unreadable;
            }

            const auto path = options.show26_run / "_PipelineCache" / show26::pipeline_manifest;
            const auto file = paths::inspect(path, false, true, true);
            if (file.error == paths::path_error::missing) return graphics_missing;
            if (file.error != paths::path_error::none || file.directory || file.links != 1) return graphics_unreadable;
            if (file.length > 1024 * 1024) return graphics_large;
            if (!file.length) return graphics_invalid;
            const auto handle = file.pins.back().get();
            BY_HANDLE_FILE_INFORMATION before{};
            if (GetFileType(handle) != FILE_TYPE_DISK || !GetFileInformationByHandle(handle, &before) ||
                before.nNumberOfLinks != 1 || before.nFileSizeHigh || before.nFileSizeLow != file.length ||
                (before.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
                return graphics_unreadable;

            bytes.resize(static_cast<std::size_t>(file.length));
            BY_HANDLE_FILE_INFORMATION after{};
            if (!paths::read_at(handle, 0, bytes) || !GetFileInformationByHandle(handle, &after) ||
                after.nNumberOfLinks != 1 || before.nFileSizeHigh != after.nFileSizeHigh ||
                before.nFileSizeLow != after.nFileSizeLow || CompareFileTime(&before.ftLastWriteTime, &after.ftLastWriteTime) ||
                (after.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) return graphics_unreadable;
            if (!lock.present)
            {
                const auto now = paths::inspect(lock_path, true);
                if (now.error != paths::path_error::none || now.present) return graphics_running;
            }
            return {};
        }

        std::string about(const std::uint64_t bytes)
        {
            if (bytes < 1'000'000) return std::to_string((bytes + 999) / 1000) + " KB";
            const auto tenths = (bytes + 50'000) / 100'000;
            return std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + " MB";
        }

        bool build_zip(const std::string& readme, const std::vector<std::pair<std::string, std::string>>& files,
                       std::string& out)
        {
            out.clear();
            mz_zip_archive zip{};
            if (!mz_zip_writer_init_heap(&zip, 0, 0)) return false;
            bool ok = mz_zip_writer_add_mem(&zip, "README.txt", readme.data(), readme.size(),
                static_cast<mz_uint>(6)) != 0;
            for (const auto& [name, bytes] : files)
            {
                if (!ok) break;
                ok = mz_zip_writer_add_mem(&zip, name.c_str(), bytes.data(), bytes.size(),
                    static_cast<mz_uint>(6)) != 0;
            }
            void* raw = nullptr;
            std::size_t size = 0;
            ok = ok && mz_zip_writer_finalize_heap_archive(&zip, &raw, &size) != 0;
            if (ok && raw) out.assign(static_cast<const char*>(raw), size);
            mz_zip_writer_end(&zip);
            if (raw) mz_free(raw);
            return ok && !out.empty();
        }

        // A settings allowlist file: a regular file only, no links, read whole only when it fits the cap.
        bool read_small(const fs::path& path, const std::uint64_t limit, std::string& text, std::uint64_t& size)
        {
            text.clear();
            size = 0;
            const auto attributes = GetFileAttributesW(show23::input_paths::extended(path).c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES ||
                (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) return false;
            const auto file = CreateFileW(show23::input_paths::extended(path).c_str(), GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (file == INVALID_HANDLE_VALUE) return false;
            LARGE_INTEGER length{};
            bool ok = GetFileSizeEx(file, &length) != FALSE && length.QuadPart >= 0 &&
                static_cast<std::uint64_t>(length.QuadPart) <= limit;
            if (ok)
            {
                text.resize(static_cast<std::size_t>(length.QuadPart));
                std::size_t done = 0;
                while (done < text.size())
                {
                    DWORD read = 0;
                    const auto wanted = static_cast<DWORD>((std::min)(text.size() - done, std::size_t{1} << 16));
                    if (!ReadFile(file, text.data() + done, wanted, &read, nullptr) || !read)
                    {
                        ok = false;
                        break;
                    }
                    done += read;
                }
                if (ok) size = text.size();
                else text.clear();
            }
            CloseHandle(file);
            return ok;
        }

        std::int64_t unix_from_filetime(const std::uint64_t ticks)
        {
            constexpr std::uint64_t epoch_difference = 11'644'473'600ULL;
            if (ticks < epoch_difference * 10'000'000ULL) return 0;
            return static_cast<std::int64_t>((ticks - epoch_difference * 10'000'000ULL) / 10'000'000ULL);
        }

        bool resolve_output(const bundle_options& options, fs::path& folder, std::string& kind)
        {
            if (options.output_folder.empty())
            {
                kind = "no-folder";
                return false;
            }
            folder = options.output_folder;
            kind = options.output_kind.empty() ? "custom" : options.output_kind;
            std::error_code error;
            fs::create_directories(folder, error);
            return !error;
        }

        bool write_bytes(const fs::path& path, const std::string& bytes)
        {
            std::ofstream file(path, std::ios::binary | std::ios::trunc);
            if (!file) return false;
            file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            file.close();
            return static_cast<bool>(file);
        }
    }

    progress_facts inspect_progress(const fs::path& folder, std::wstring_view stem)
    {
        if (folder.empty()) return {};
        const auto directory = show23::input_paths::inspect(folder, true);
        if (directory.error != show23::input_paths::path_error::none || (directory.present && !directory.directory)) return {};
        progress_facts result;
        result.present = false;
        if (!directory.present) return result;

        const auto base = utils::string::convert(std::wstring(stem));
        const auto primary = base + ".json";
        WIN32_FIND_DATAW data{};
        const auto search = show23::input_paths::extended(directory.path / (std::wstring(stem) + L"*.json"));
        const auto find = FindFirstFileW(search.c_str(), &data);
        if (find == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND ? result : progress_facts{};
        const auto close = utils::finally([&] { FindClose(find); });
        constexpr std::size_t limit = 20;
        do
        {
            if (data.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) continue;
            const auto name = utils::string::convert(std::wstring(data.cFileName));
            const auto normalized = lower(name);
            if (!normalized.starts_with(base) || !normalized.ends_with(".json")) continue;
            if (normalized == primary)
            {
                result.present = true;
                continue;
            }
            // Copy types can be followed by a number or UTC timestamp. Free-form suffixes may be player names.
            auto suffix = std::string_view(normalized).substr(base.size(), normalized.size() - primary.size());
            const bool separated = suffix.starts_with('.') || suffix.starts_with('-');
            if (separated) suffix.remove_prefix(1);
            constexpr std::string_view kinds[]{"backup", "bak", "previous", "prev", "unsaved", "damaged", "set-aside", "before-reset"};
            // A copy can be set aside again: "backup.before-reset-20261222-072023" names two kinds.
            bool safe = separated;
            for (bool more = safe; more;)
            {
                const auto kind = std::ranges::find_if(kinds, [&](const auto value) { return suffix.starts_with(value); });
                if (kind == std::end(kinds)) { safe = false; break; }
                suffix.remove_prefix(kind->size());
                if (suffix.size() > 1 && (suffix[0] == '-' || suffix[0] == '.') && suffix[1] >= '0' && suffix[1] <= '9')
                    suffix.remove_prefix((std::min)(suffix.find_first_not_of("0123456789-tz", 1), suffix.size()));
                if (suffix.empty()) break;
                more = suffix.size() > 1 && suffix.starts_with('.');
                safe = more;
                if (more) suffix.remove_prefix(1);
            }
            if (!safe)
            {
                ++result.other;
                continue;
            }
            progress_copy copy{name, (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow,
                filetime_value(data.ftLastWriteTime)};
            const auto where = std::ranges::lower_bound(result.copies, copy, [](const auto& a, const auto& b)
            {
                if (a.modified != b.modified) return a.modified > b.modified;
                return a.name < b.name;
            });
            if (result.copies.size() < limit || where != result.copies.end())
                result.copies.insert(where, std::move(copy));
            else ++result.omitted;
            if (result.copies.size() > limit)
            {
                result.copies.pop_back();
                ++result.omitted;
            }
        }
        while (FindNextFileW(find, &data));
        return GetLastError() == ERROR_NO_MORE_FILES ? result : progress_facts{};
    }

    std::string describe_folder(const fs::path& path)
    {
        const auto text = plain_folder(path);
        const auto wide = utils::string::convert(text);
        std::string out;
        if (text.size() > 1 && text[1] == ':') out = text.substr(0, 2) + ", ";
        else out = "network folder, ";
        out += std::to_string(wide.size()) + " characters";
        if (wide.size() > show26_install::path_warning_length) out += " (long)";
        out += std::string(", spaces: ") + (text.find(' ') == text.npos ? "no" : "yes");
        const bool foreign = std::ranges::any_of(text, [](const char c) { return static_cast<unsigned char>(c) > 126; });
        out += std::string(", characters outside English: ") + (foreign ? "yes" : "no");

        // Folders a program keeps in step with a server: files can be locked or missing from the disk.
        const char* synced = "no";
        const auto folded = lower(text) + "\\";
        for (const auto* variable : {L"OneDrive", L"OneDriveConsumer", L"OneDriveCommercial"})
        {
            wchar_t value[1024]{};
            const auto length = GetEnvironmentVariableW(variable, value, 1024);
            if (length > 3 && length < 1024 && folded.starts_with(lower(plain_folder(fs::path(value))) + "\\")) synced = "OneDrive";
        }
        constexpr std::pair<std::string_view, const char*> services[]{{"\\onedrive", "OneDrive"}, {"\\dropbox", "Dropbox"},
            {"\\google drive", "Google Drive"}, {"\\googledrive", "Google Drive"}, {"\\my drive\\", "Google Drive"},
            {"\\icloud", "iCloud"}, {"\\nextcloud", "Nextcloud"}};
        for (const auto& [part, service] : services)
            if (folded.find(part) != folded.npos) synced = service;
        return out + ", synced folder: " + synced;
    }

    std::string make_readme(const bundle_facts& facts, const std::vector<readme_file>& files,
                            const std::string& saved_utc, const readme_run_logs& runs,
                            const bundle_selection& selection)
    {
        std::ostringstream out;
        out << LAUNCHER_BRAND_NAME " support logs\n";
        out << "Saved (UTC): " << saved_utc << "\n";
        out << "Launcher: " << (facts.launcher_version.empty() ? "unknown" : facts.launcher_version)
            << " (" << (facts.launcher_channel.empty() ? "unknown" : facts.launcher_channel) << ")\n";
        out << "Game: " << (facts.game_name.empty() ? facts.game : facts.game_name)
            << " (" << facts.game << ")\n";
        if (!facts.resolution.empty()) out << "Window size: " << facts.resolution << '\n';
        if (facts.speed_switch_install && facts.game != show26::key)
            out << "Speed switch file: " << show23::speed_switch(*facts.speed_switch_install) << '\n';
        out << "Game runtime: " << (facts.runtime.empty() ? "not installed" : facts.runtime);
        if (!facts.runtime_channel.empty()) out << " (" << facts.runtime_channel << ")";
        out << "\n";
        out << "Windows: " << (facts.windows.empty() ? "unknown" : facts.windows) << "\n";
        out << "Graphics card: " << (facts.gpu.empty() ? "not detected" : facts.gpu) << "\n";
        const auto& system = facts.system;
        const auto number_or_unknown = [](const auto& value) { return value ? std::to_string(*value) : "unknown"; };
        const auto mib = [](const std::optional<std::uint64_t>& bytes)
        {
            return bytes ? std::to_string(*bytes / (1024 * 1024)) + " MiB" : "unknown";
        };
        const auto drive = [&](std::string_view label, const drive_space& space)
        {
            out << label << ": ";
            if (space.letter) out << space.letter << ":, " << mib(space.free_bytes) << " free";
            else out << "unknown";
            out << "\n";
        };
        out << "Processor: " << (system.processor.empty() ? "unknown" : redact_log_text(system.processor)) << "\n";
        out << "Logical cores: " << number_or_unknown(system.logical_cores) << "\n";
        out << "Memory: " << mib(system.memory_total) << " total, " << mib(system.memory_free) << " free\n";
        drive("Launcher drive", system.launcher_drive);
        if (system.game_drive) drive("Game drive", *system.game_drive);
        for (const auto& folder : facts.folders)
        {
            if (folder.path.empty()) continue;
            std::string label = folder.name;
            label.front() = static_cast<char>(label.front() - 'a' + 'A');
            out << label << ": " << describe_folder(folder.path) << "\n";
        }
        out << "Windows long paths: " << (!system.long_paths ? "unknown" : *system.long_paths ? "on" : "off") << "\n";
        if (facts.game == "show26")
        {
            out << "Show 26 render size: " << (facts.render_size.empty() ? "not set" : facts.render_size) << "\n";
            out << "Show 26 render size picked automatically: " <<
                (!system.automatic_render ? "unknown" : *system.automatic_render ? "yes" : "no") << "\n";
            out << "Lighter shadows: " << (facts.shadows.empty() ? "unknown" : facts.shadows) <<
                " (\"Half-size shadows\" in the game's own log)\n";
            out << "Shorter pause before pitches: " <<
                (facts.spread_lighting.empty() ? "unknown" : facts.spread_lighting) << "\n";
        }
        out << "Mod packs: ";
        if (system.packs_enabled && system.packs_installed)
            out << *system.packs_enabled << " enabled, " << *system.packs_installed << " installed\n";
        else out << "unknown\n";
        const auto& progress = system.progress;
        out << "Progress file: " << (!progress.present ? "unknown" : *progress.present ? "present" : "missing") << "\n";
        out << "Progress copies:";
        if (!progress.present) out << " unknown";
        else if (progress.copies.empty()) out << " none";
        out << "\n";
        for (const auto& copy : progress.copies)
            out << "  " << copy.name << " - " << copy.bytes << " bytes - " <<
                (copy.modified ? utc_iso(unix_from_filetime(copy.modified)) : "unknown") << "\n";
        if (progress.other) out << "  other files: " << progress.other << "\n";
        if (progress.omitted) out << "  older copies omitted: " << progress.omitted << "\n";
        out << "Included when available: launcher logs and this game's runs";
        if (selection.since_hours)
            out << " from the last " << selection.since_hours << " hours, at least the newest " << selection.minimum_runs;
        out << ", at most " << selection.runs << "\n";
        out << "Settings files: ";
        if (selection.settings) out << "included";
        else if (selection.settings_requested) out << "not included (none of the allowlisted files were found)";
        else out << "not included";
        out << "\n";
        if (!selection.graphics_status.empty()) out << "Graphics list: " << selection.graphics_status << "\n";
        out << "Redaction: home folder, user name and computer name. IPv4 and IPv6 addresses are masked "
            "except loopback (127.x.x.x and ::1). Player and team names become Player A, Player B, etc. "
            "Account IDs become account-1, account-2, etc.; demo-account is the one every offline game uses. "
            "Protocol bodies are removed. Folder names become [install folder], [game folder] or [folder]; "
            "the drive letter and the launcher's and the game's own subfolders stay.\n";
        out << "Files (" << files.size() << "):\n";
        for (const auto& file : files)
        {
            out << "  " << file.name << " - " << file.bundled << " bytes";
            if (file.omitted) out << " (about " << about(file.omitted) << " left out; original " << file.original << " bytes)";
            out << "\n";
        }
        if (runs.requested)
        {
            out << "Game run logs: ";
            if (runs.ids.empty()) out << "none found";
            for (std::size_t i = 0; i < runs.ids.size(); ++i)
            {
                if (i) out << ", ";
                out << runs.ids[i];
            }
            out << "\n";
        }
        if (!facts.set_up && std::ranges::none_of(files, [](const auto& file)
            {
                return file.name.starts_with("logs/") && file.name != "logs/show-pc.log" &&
                    file.name != "logs/show-pc.previous.log";
            }))
            out << "No game logs yet: setup is not finished.\n";
        if (!facts.setup_checks.empty())
            out << "\nLast setup checks this session\n" << redact_checks(facts.setup_checks) << "\n";
        if (!facts.report.empty())
        {
            out << "\nLauncher report\n---------------\n" << facts.report;
            if (facts.report.back() != '\n') out << "\n";
        }
        return out.str();
    }

    std::vector<redaction> current_redactions()
    {
        const auto environment = [](const wchar_t* name)
        {
            wchar_t buffer[32768]{};
            const DWORD length = GetEnvironmentVariableW(name, buffer, 32768);
            return length && length < 32768 ? utils::string::convert(std::wstring(buffer, length)) : std::string{};
        };
        std::string profile = environment(L"USERPROFILE");
        std::string user;
        wchar_t user_buffer[256]{};
        DWORD user_length = 256;
        if (GetUserNameW(user_buffer, &user_length) && user_length)
            user = utils::string::convert(std::wstring(user_buffer, user_length - 1));
        std::string computer;
        wchar_t computer_buffer[256]{};
        DWORD computer_length = 256;
        if (GetComputerNameW(computer_buffer, &computer_length) && computer_length)
            computer = utils::string::convert(std::wstring(computer_buffer, computer_length));
        if (profile.empty()) profile = environment(L"HOMEDRIVE") + environment(L"HOMEPATH");
        return make_redactions(profile, user, computer, "");
    }

    bundle_result create_bundle(const bundle_options& options)
    {
        bundle_result result;

        auto prefixes = options.prefixes;
        for (auto& prefix : prefixes) prefix = lower(prefix);
        std::sort(prefixes.begin(), prefixes.end(), [](const auto& a, const auto& b) { return a.size() > b.size(); });

        std::vector<candidate> found;
        collect(options.attempted_logs_folder, prefixes, options.group_by_suffix, found);
        collect(options.logs_folder, prefixes, options.group_by_suffix, found);
        // A retry can target the remembered folder. Keep one entry per ZIP name.
        std::set<std::string> seen;
        std::erase_if(found, [&](const candidate& file)
        {
            const auto name = lower(file.name);
            return name == "show-pc.log" || name == "show-pc.previous.log" || !seen.insert(name).second;
        });

        struct run
        {
            std::string key;
            std::uint64_t order{};
        };
        std::map<std::string, std::size_t> run_index;
        std::vector<run> runs;
        std::vector<std::vector<const candidate*>> run_files;
        std::map<std::string, const candidate*> edition_logs;
        for (const auto& item : found)
        {
            if (!item.edition_prefix.empty())
            {
                auto& latest = edition_logs[item.edition_prefix];
                if (!latest || item.order > latest->order) latest = &item;
                continue;
            }
            auto [entry, added] = run_index.try_emplace(item.run, runs.size());
            if (added)
            {
                runs.push_back({item.run, item.order});
                run_files.emplace_back();
            }
            auto& slot = runs[entry->second];
            slot.order = (std::max)(slot.order, item.order);
            run_files[entry->second].push_back(&item);
        }
        std::vector<std::size_t> order(runs.size());
        for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
        std::stable_sort(order.begin(), order.end(), [&](const std::size_t a, const std::size_t b)
        {
            if (runs[a].order != runs[b].order) return runs[a].order > runs[b].order;
            return runs[a].key > runs[b].key;
        });

        const std::int64_t saved = options.unix_seconds ? options.unix_seconds :
            static_cast<std::int64_t>(std::time(nullptr));
        const std::int64_t cutoff = options.since_hours
            ? saved - static_cast<std::int64_t>(options.since_hours) * 3600 : 0;
        const auto wanted = (std::max)(options.runs, std::size_t{1});
        const auto always = (std::max)(options.minimum_runs, std::size_t{1});

        std::vector<const candidate*> selected;
        for (const auto& [prefix, log] : edition_logs) selected.push_back(log);
        std::size_t kept_runs = 0;
        for (std::size_t i = 0; i < order.size() && kept_runs < wanted; ++i)
        {
            // The newest `minimum_runs` always go in; older ones only when they are within `since_hours`.
            if (kept_runs >= always && cutoff && unix_from_filetime(runs[order[i]].order) < cutoff) continue;
            auto files = run_files[order[i]];
            std::sort(files.begin(), files.end(), [](const candidate* a, const candidate* b) { return a->name < b->name; });
            for (const auto* file : files) selected.push_back(file);
            ++kept_runs;
        }

        struct entry
        {
            std::string name; // a log's bare name, or a settings entry's full ZIP name
            log_text text;
            bool run_log{};  // a Show 26 run log, shrunk before any launcher log
            bool whole{}; // an allowlisted file with its full ZIP name, never shrunk
        };
        auto literals = options.redactions;
        for (const auto& folder : options.facts.folders)
        {
            auto path = plain_folder(folder.path);
            const auto root = path.size() > 2 && path[1] == ':' ? path.substr(0, 3) : std::string("\\\\");
            if (path.size() <= root.size()) continue; // a whole drive has no name
            if (std::ranges::none_of(literals, [&](const redaction& known) { return known.value == path; }))
                literals.push_back({std::move(path), root + "[" + folder.name + "]"});
        }
        std::ranges::stable_sort(literals, std::greater{}, [](const redaction& known) { return known.value.size(); });
        redactor names(literals);
        const auto clean = [&](const std::string& text)
        {
            const auto hidden = hide_folders(names.apply(text));
            return options.mask_key_values ? hide_key_values(hidden) : hidden;
        };
        // Both parts hold whole lines, and the redactor works line by line.
        const auto clean_log = [&](log_text& log) { log.head = clean(log.head); log.tail = clean(log.tail); };
        std::vector<entry> entries;
        for (const auto* file : selected)
        {
            entry item;
            item.name = file->name;
            if (!read_log(file->path, item.text)) continue;
            clean_log(item.text);
            entries.push_back(std::move(item));
        }
        if (!options.launcher_data.empty())
        {
            const auto folder = show23::input_paths::inspect(
                options.launcher_data / fs::path(brand::log_file).parent_path());
            if (folder.directory && folder.error == show23::input_paths::path_error::none)
            {
                const auto first = entries.size();
                std::vector<redaction> packs;
                for (const auto* relative : {brand::log_file, brand::previous_log_file})
                {
                    entry item;
                    const auto name = fs::path(relative).filename();
                    item.name = name.string();
                    if (!read_log(folder.path / name, item.text)) continue;
                    find_pack_names(item.text.head, packs);
                    find_pack_names(item.text.tail, packs);
                    entries.push_back(std::move(item));
                }
                std::ranges::stable_sort(packs, std::greater{}, [](const redaction& pack) { return pack.value.size(); });
                for (std::size_t i = first; i < entries.size(); ++i)
                {
                    auto& log = entries[i].text;
                    log.head = redact_launcher_log(log.head, packs);
                    log.tail = redact_launcher_log(log.tail, packs);
                    clean_log(log);
                }
            }
        }

        // Show 26's own run logs: the newest plain run folders, one level deep. A missing folder is not
        // an error; the README then says that none were found.
        readme_run_logs run_logs;
        run_logs.requested = !options.run_logs_root.empty();
        if (run_logs.requested)
        {
            std::vector<run_folder> folders;
            list_run_folders(options.run_logs_root, folders);
            std::stable_sort(folders.begin(), folders.end(), [](const run_folder& a, const run_folder& b)
            {
                if (a.time != b.time) return a.time > b.time;
                return a.name > b.name;
            });
            std::size_t kept_folders = 0;
            for (std::size_t i = 0; i < folders.size() && kept_folders < wanted; ++i)
            {
                if (kept_folders >= always && cutoff && unix_from_filetime(folders[i].time) < cutoff) continue;
                std::vector<candidate> files;
                collect_run_files(folders[i], files);
                std::sort(files.begin(), files.end(), [](const candidate& a, const candidate& b)
                {
                    return a.name < b.name;
                });
                bool included = false;
                for (const auto& file : files)
                {
                    entry item;
                    item.name = file.name;
                    item.run_log = true;
                    if (!read_log(file.path, item.text)) continue;
                    clean_log(item.text);
                    entries.push_back(std::move(item));
                    included = true;
                }
                if (!included) continue; // a start that wrote no log takes no place
                ++kept_folders;
                run_logs.ids.push_back(folders[i].name);
            }
        }

        // The caller's allowlist: small text files only, redacted like the logs, each capped at 64 KiB.
        constexpr std::uint64_t settings_limit = 64 * 1024;
        bool settings_included = false;
        for (const auto& extra : options.settings)
        {
            entry item;
            item.name = extra.name;
            item.whole = true;
            if (!extra.path.empty())
            {
                if (!read_small(extra.path, settings_limit, item.text.tail, item.text.original)) continue;
            }
            else
            {
                if (extra.text.size() > settings_limit) continue;
                item.text.tail = extra.text;
                item.text.original = extra.text.size();
            }
            item.text.tail = clean(item.text.tail);
            entries.push_back(std::move(item));
            settings_included = true;
        }

        const auto saved_utc = utc_iso(saved);
        const auto stamp = utc_stamp(saved);

        bundle_selection selection;
        selection.runs = wanted;
        selection.minimum_runs = always;
        selection.since_hours = options.since_hours;
        selection.settings = settings_included;
        selection.settings_requested = options.settings_requested;

        if (options.facts.game == show26::key)
        {
            entry item;
            auto& bytes = item.text.tail;
            selection.graphics_status = read_graphics_list(options, bytes);
            if (selection.graphics_status.empty() && !valid_graphics_list(bytes))
                selection.graphics_status = graphics_invalid;
            if (selection.graphics_status.empty())
            {
                // Check the original bytes. A replacement in a shader ID or setting would change its meaning.
                auto personal = literals;
                personal.push_back({options.show26_player_name, "[player]"});
                std::erase_if(personal, [](const redaction& name) { return ordinary_word(name.value); });
                if (contains_private_value(bytes, personal) || redact_log_text(bytes) != bytes ||
                    bytes.find(":/") != bytes.npos || bytes.find("//") != bytes.npos ||
                    bytes.find("=/") != bytes.npos || bytes.find("=./") != bytes.npos || bytes.find("=../") != bytes.npos)
                    selection.graphics_status = "not included (a personal name or a folder was found in it)";
            }
            if (selection.graphics_status.empty())
            {
                selection.graphics_status = "included (codes and drawing settings only)";
                item.name = std::string("graphics/") + show26::pipeline_manifest;
                item.text.original = bytes.size();
                item.whole = true;
                entries.push_back(std::move(item));
            }
        }

        fs::path output;
        std::string folder_kind;
        if (!options.plan && !resolve_output(options, output, folder_kind))
        {
            result.code = folder_kind == "no-folder" ? "no-folder" : "write-failed";
            result.error = folder_kind == "no-folder" ? "No Downloads or Desktop folder was found." :
                "The output folder could not be created.";
            return result;
        }

        const std::uint64_t limit = options.max_zip_bytes ? options.max_zip_bytes : default_limit;
        std::vector<std::size_t> keep;
        for (const auto& item : entries) keep.push_back(item.text.tail.size());

        std::string zip;
        std::vector<readme_file> listing;
        bool fits = false;
        for (unsigned attempt = 0; attempt < 512 && !fits; ++attempt)
        {
            listing.clear();
            std::vector<std::pair<std::string, std::string>> contents;
            for (std::size_t i = 0; i < entries.size(); ++i)
            {
                const auto& item = entries[i];
                const auto& log = item.text;
                const auto from = log.tail.size() - keep[i];
                const auto omitted = log.omitted + from;
                auto bytes = log.head;
                if (omitted) bytes += "[... about " + about(omitted) + " of this log left out here by the launcher ...]\n";
                bytes.append(log.tail, from);
                const auto name = item.whole ? item.name : "logs/" + item.name;
                contents.emplace_back(name, std::move(bytes));
                listing.push_back({name, contents.back().second.size(), log.original, omitted});
            }
            auto readme = make_readme(options.facts, listing, saved_utc, run_logs, selection);
            readme = clean(readme);
            if (!build_zip(readme, contents, zip))
            {
                result.code = "write-failed";
                result.error = "The ZIP file could not be built.";
                return result;
            }
            if (zip.size() <= limit)
            {
                if (options.plan)
                {
                    result.success = result.plan = true;
                    for (const auto& file : listing) result.total_bytes += file.bundled;
                    result.planned = std::move(listing);
                    return result;
                }
                fits = true;
                break;
            }
            // Shrink the largest file that still has room above the minimum; the game's run logs give
            // way first so the launcher's own logs stay whole.
            std::size_t victim = entries.size();
            std::size_t largest = 0;
            for (std::size_t i = 0; i < keep.size(); ++i)
            {
                if (entries[i].whole || !entries[i].run_log || keep[i] <= minimum_tail || keep[i] < largest) continue;
                victim = i;
                largest = keep[i];
            }
            if (victim == entries.size())
            {
                for (std::size_t i = 0; i < keep.size(); ++i)
                {
                    if (entries[i].whole || keep[i] <= minimum_tail || keep[i] < largest) continue;
                    victim = i;
                    largest = keep[i];
                }
            }
            if (victim == entries.size())
            {
                // Every end is as short as it gets: now the largest beginning goes.
                const auto head = std::ranges::max_element(entries, {}, [](const entry& item) { return item.text.head.size(); });
                if (head != entries.end() && !head->text.head.empty())
                {
                    head->text.omitted += head->text.head.size();
                    head->text.head.clear();
                    continue;
                }
                result.code = "too-large";
                result.error = "The logs could not be reduced enough to fit Discord's upload limit.";
                return result;
            }
            double scale = static_cast<double>(limit) / static_cast<double>(zip.size()) * 0.9;
            if (scale >= 1.0) scale = 0.9;
            auto target = static_cast<std::size_t>(static_cast<double>(keep[victim]) * scale);
            target = (std::min)(target, keep[victim] * 9 / 10);
            target = (std::max)(target, minimum_tail);
            if (target >= keep[victim]) target = (std::max)(minimum_tail, keep[victim] * 3 / 4);
            keep[victim] = target;
        }
        if (!fits)
        {
            result.code = "too-large";
            result.error = "The logs could not be reduced enough to fit Discord's upload limit.";
            return result;
        }

        const auto stem = "show-pc-logs-" + options.facts.game + "-" + stamp;
        const auto temporary = output / (".show-pc-logs-" + std::to_string(GetCurrentProcessId()) + "-" +
            std::to_string(GetTickCount64()) + ".tmp");
        if (!write_bytes(temporary, zip))
        {
            DeleteFileW(show23::input_paths::extended(temporary).c_str());
            result.code = "write-failed";
            result.error = "The ZIP file could not be written.";
            return result;
        }
        fs::path published;
        for (unsigned attempt = 1; attempt < 1000 && result.success == false; ++attempt)
        {
            const auto name = attempt == 1 ? stem + ".zip" : stem + "-" + std::to_string(attempt) + ".zip";
            const auto target = output / name;
            if (MoveFileExW(show23::input_paths::extended(temporary).c_str(),
                show23::input_paths::extended(target).c_str(), MOVEFILE_WRITE_THROUGH))
            {
                published = target;
                result.success = true;
                break;
            }
            const DWORD error = GetLastError();
            if (error != ERROR_FILE_EXISTS && error != ERROR_ALREADY_EXISTS)
            {
                DeleteFileW(show23::input_paths::extended(temporary).c_str());
                result.code = "write-failed";
                result.error = "The ZIP file could not be moved to its final name.";
                return result;
            }
        }
        if (!result.success)
        {
            DeleteFileW(show23::input_paths::extended(temporary).c_str());
            result.code = "write-failed";
            result.error = "No free file name was found for the ZIP.";
            return result;
        }

        result.path = published;
        result.folder = folder_kind;
        result.zip_bytes = zip.size();
        for (std::size_t i = 0; i < entries.size(); ++i)
        {
            result.total_bytes += listing[i].bundled;
            if (entries[i].whole) continue;
            result.files.push_back(entries[i].name);
            if (listing[i].omitted) result.trimmed.push_back(entries[i].name);
        }
        return result;
    }

    std::vector<extra_file> settings_files(const settings_source& source)
    {
        std::vector<extra_file> files;
        if (source.show26)
        {
            if (!source.show26_root.empty())
                files.push_back({"settings/selection.json", source.show26_root / "selection.json", {}});
        }
        else if (!source.install.empty())
        {
            const auto engine = source.install / "data" / "profiles" / "default" / "engine";
            files.push_back({"settings/bbport.ini", engine / "bbport.ini", {}});
            files.push_back({"settings/input.ini", engine / "input.ini", {}});
        }
        if (source.mods)
        {
            std::ostringstream text;
            const auto entries = pack_order::current(source.install / "data" / "mods");
            text << "Mods (load order; + enabled, - disabled):\n";
            if (entries.empty()) text << "none\n";
            for (const auto& entry : entries) text << (entry.enabled ? "+ " : "- ") << entry.name << "\n";
            files.push_back({"settings/mods.txt", {}, text.str()});
        }
        return files;
    }
}
