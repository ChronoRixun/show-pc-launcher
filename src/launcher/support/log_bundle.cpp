#include "std_include.hpp"
#include "log_bundle.hpp"
#include "settings_files.hpp"

#include "mods/pack_order.hpp"
#include "show23/input_paths.hpp"

#include <brand.hpp>
#include <miniz.h>
#include <utils/string.hpp>

#include <cstdio>
#include <ctime>
#include <fstream>
#include <map>
#include <sstream>

namespace support
{
    namespace
    {
        namespace fs = std::filesystem;

        // A shortened log starts with this line; its last part follows.
        constexpr std::string_view trim_marker = "[... earlier lines trimmed by the launcher ...]\n";
        // What one file may contribute before the size pass starts shrinking the largest ones.
        constexpr std::uint64_t initial_tail = 4 * 1024 * 1024;
        // Never shrink a log below this (the marker and a few lines stay readable).
        constexpr std::size_t minimum_tail = 512;
        constexpr std::size_t default_limit = 9000000;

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
            WIN32_FIND_DATAW data{};
            const auto search = show23::input_paths::extended(folder / L"*");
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
                item.path = folder / data.cFileName;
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

        bool read_tail(const fs::path& path, const std::uint64_t limit, std::string& out, bool& trimmed,
                       std::uint64_t& original)
        {
            out.clear();
            trimmed = false;
            original = 0;
            const auto file = CreateFileW(show23::input_paths::extended(path).c_str(), GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (file == INVALID_HANDLE_VALUE) return false;
            BY_HANDLE_FILE_INFORMATION info{};
            if (!GetFileInformationByHandle(file, &info) || info.nNumberOfLinks != 1 ||
                (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
            {
                CloseHandle(file);
                return false;
            }
            LARGE_INTEGER size{};
            const bool have_size = GetFileSizeEx(file, &size) != FALSE;
            if (have_size) original = static_cast<std::uint64_t>(size.QuadPart);
            const auto take = have_size ? (std::min)(original, limit) : limit;
            if (take)
            {
                LARGE_INTEGER at{};
                at.QuadPart = have_size ? static_cast<LONGLONG>(original - take) : 0;
                if (!SetFilePointerEx(file, at, nullptr, FILE_BEGIN))
                {
                    CloseHandle(file);
                    return false;
                }
                out.resize(static_cast<std::size_t>(take));
                std::size_t done = 0;
                while (done < out.size())
                {
                    DWORD read = 0;
                    const auto wanted = static_cast<DWORD>((std::min)(out.size() - done, std::size_t{1} << 20));
                    if (!ReadFile(file, out.data() + done, wanted, &read, nullptr) || !read) break;
                    done += read;
                }
                out.resize(done);
                trimmed = done < original;
                // A cut can land inside a path such as C:\Users\<name>\...: the rest of the name would no longer
                // match a redaction. Start the kept part at the next line instead.
                if (trimmed)
                {
                    const auto line = out.find('\n');
                    out.erase(0, line == std::string::npos ? out.size() : line + 1);
                }
            }
            CloseHandle(file);
            return true;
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
        out << "Game runtime: " << (facts.runtime.empty() ? "not installed" : facts.runtime);
        if (!facts.runtime_channel.empty()) out << " (" << facts.runtime_channel << ")";
        out << "\n";
        out << "Windows: " << (facts.windows.empty() ? "unknown" : facts.windows) << "\n";
        out << "Graphics card: " << (facts.gpu.empty() ? "not detected" : facts.gpu) << "\n";
        out << "Included: launcher logs and this game's newest run";
        if (selection.runs > 1) out << " (up to " << selection.runs << " runs)";
        if (selection.since_hours) out << "; earlier runs limited to the last " << selection.since_hours << " hours";
        out << "\n";
        out << "Settings files: ";
        if (selection.settings) out << "included";
        else if (selection.settings_requested) out << "not included (none of the allowlisted files were found)";
        else out << "not included";
        out << "\n";
        out << "Redaction: home folder, user name and computer name; IPv4 addresses replaced with x.x.x.x "
            "except loopback (127.x.x.x). Player and team names become Player A, Player B, etc. "
            "Account IDs become account-1, account-2, etc. Protocol bodies are removed.\n";
        out << "Files (" << files.size() << "):\n";
        for (const auto& file : files)
        {
            out << "  " << file.name << " - " << file.bundled << " bytes";
            if (file.trimmed) out << " (earlier lines trimmed; original " << file.original << " bytes)";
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
        const auto folder = show23::input_paths::inspect(options.logs_folder);
        if (folder.error != show23::input_paths::path_error::none || !folder.directory)
        {
            result.code = "no-logs";
            result.error = "The game's logs folder is missing or is not a plain folder.";
            return result;
        }

        auto prefixes = options.prefixes;
        for (auto& prefix : prefixes) prefix = lower(prefix);
        std::sort(prefixes.begin(), prefixes.end(), [](const auto& a, const auto& b) { return a.size() > b.size(); });

        std::vector<candidate> found;
        collect(folder.path, prefixes, options.group_by_suffix, found);
        if (found.empty())
        {
            result.code = "no-logs";
            result.error = "No log files of this game were found.";
            return result;
        }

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
        const auto wanted = (std::min)((std::max)(options.runs, std::size_t{1}), std::size_t{5});

        std::vector<const candidate*> selected;
        for (const auto& [prefix, log] : edition_logs) selected.push_back(log);
        std::size_t kept_runs = 0;
        for (std::size_t i = 0; i < order.size() && kept_runs < wanted; ++i)
        {
            // The newest run always goes in; older ones only when they are within `since_hours`.
            if (kept_runs && cutoff && unix_from_filetime(runs[order[i]].order) < cutoff) continue;
            auto files = run_files[order[i]];
            std::sort(files.begin(), files.end(), [](const candidate* a, const candidate* b) { return a->name < b->name; });
            for (const auto* file : files) selected.push_back(file);
            ++kept_runs;
        }

        struct entry
        {
            std::string name; // a log's bare name, or a settings entry's full ZIP name
            std::string tail;
            bool trimmed{};
            std::uint64_t original{};
            bool run_log{};  // a Show 26 run log, shrunk before any launcher log
            bool settings{}; // an allowlisted settings file, never shrunk
        };
        redactor privacy(options.redactions);
        std::vector<entry> entries;
        for (const auto* file : selected)
        {
            entry item;
            item.name = file->name;
            if (!read_tail(file->path, initial_tail, item.tail, item.trimmed, item.original)) continue;
            item.tail = privacy.apply(item.tail);
            entries.push_back(std::move(item));
        }
        if (entries.empty())
        {
            result.code = "no-logs";
            result.error = "The game's log files could not be read.";
            return result;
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
            const auto folder_wanted = (std::min)((std::max)(options.run_logs_folders, std::size_t{1}), std::size_t{5});
            std::size_t kept_folders = 0;
            for (std::size_t i = 0; i < folders.size() && kept_folders < folder_wanted; ++i)
            {
                if (kept_folders && cutoff && unix_from_filetime(folders[i].time) < cutoff) continue;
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
                    if (!read_tail(file.path, initial_tail, item.tail, item.trimmed, item.original)) continue;
                    item.tail = privacy.apply(item.tail);
                    entries.push_back(std::move(item));
                    included = true;
                }
                ++kept_folders;
                if (included) run_logs.ids.push_back(folders[i].name);
            }
        }

        // The caller's allowlist: small text files only, redacted like the logs, each capped at 64 KiB.
        constexpr std::uint64_t settings_limit = 64 * 1024;
        bool settings_included = false;
        for (const auto& extra : options.settings)
        {
            entry item;
            item.name = extra.name;
            item.settings = true;
            if (!extra.path.empty())
            {
                if (!read_small(extra.path, settings_limit, item.tail, item.original)) continue;
            }
            else
            {
                if (extra.text.size() > settings_limit) continue;
                item.tail = extra.text;
                item.original = extra.text.size();
            }
            item.tail = privacy.apply(item.tail);
            entries.push_back(std::move(item));
            settings_included = true;
        }

        const auto saved_utc = utc_iso(saved);
        const auto stamp = utc_stamp(saved);

        bundle_selection selection;
        selection.runs = (std::min)(kept_runs, wanted);
        selection.since_hours = options.since_hours;
        selection.settings = settings_included;
        selection.settings_requested = options.settings_requested;

        if (options.plan)
        {
            result.success = true;
            result.plan = true;
            for (const auto& item : entries)
            {
                const auto name = item.settings ? item.name : "logs/" + item.name;
                const auto bytes = item.tail.size() + (item.trimmed ? trim_marker.size() : 0);
                result.planned.push_back({name, bytes, item.original, item.trimmed});
                result.total_bytes += bytes;
            }
            return result;
        }

        fs::path output;
        std::string folder_kind;
        if (!resolve_output(options, output, folder_kind))
        {
            result.code = folder_kind == "no-folder" ? "no-folder" : "write-failed";
            result.error = folder_kind == "no-folder" ? "No Downloads or Desktop folder was found." :
                "The output folder could not be created.";
            return result;
        }

        const std::uint64_t limit = options.max_zip_bytes ? options.max_zip_bytes : default_limit;
        std::vector<std::size_t> keep;
        for (const auto& item : entries) keep.push_back(item.tail.size());

        std::string zip;
        bool fits = false;
        for (unsigned attempt = 0; attempt < 512 && !fits; ++attempt)
        {
            std::vector<readme_file> listing;
            std::vector<std::pair<std::string, std::string>> contents;
            for (std::size_t i = 0; i < entries.size(); ++i)
            {
                const auto& item = entries[i];
                const bool trimmed = item.trimmed || keep[i] < item.tail.size();
                std::string bytes;
                if (trimmed) bytes.append(trim_marker);
                bytes.append(item.tail, item.tail.size() - keep[i], keep[i]);
                const auto name = item.settings ? item.name : "logs/" + item.name;
                contents.emplace_back(name, std::move(bytes));
                listing.push_back({name, contents.back().second.size(), item.original, trimmed});
            }
            auto readme = make_readme(options.facts, listing, saved_utc, run_logs, selection);
            readme = privacy.apply(readme);
            if (!build_zip(readme, contents, zip))
            {
                result.code = "write-failed";
                result.error = "The ZIP file could not be built.";
                return result;
            }
            if (zip.size() <= limit)
            {
                fits = true;
                break;
            }
            // Shrink the largest file that still has room above the minimum; the game's run logs give
            // way first so the launcher's own logs stay whole.
            std::size_t victim = entries.size();
            std::size_t largest = 0;
            for (std::size_t i = 0; i < keep.size(); ++i)
            {
                if (entries[i].settings || !entries[i].run_log || keep[i] <= minimum_tail || keep[i] < largest) continue;
                victim = i;
                largest = keep[i];
            }
            if (victim == entries.size())
            {
                for (std::size_t i = 0; i < keep.size(); ++i)
                {
                    if (entries[i].settings || keep[i] <= minimum_tail || keep[i] < largest) continue;
                    victim = i;
                    largest = keep[i];
                }
            }
            if (victim == entries.size())
            {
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
            const bool trimmed = entries[i].trimmed || keep[i] < entries[i].tail.size();
            result.total_bytes += keep[i] + (trimmed ? trim_marker.size() : 0);
            if (entries[i].settings) continue;
            result.files.push_back(entries[i].name);
            if (trimmed) result.trimmed.push_back(entries[i].name);
        }
        return result;
    }

    std::vector<extra_file> settings_files(const settings_source& source)
    {
        std::vector<extra_file> files;
        if (source.show26)
        {
            std::ostringstream text;
            text << "Show 26 render size: " << (source.render_size.empty() ? "not set" : source.render_size) << "\n";
            text << "Lighter shadows: " << (source.shadows.empty() ? "not set" : source.shadows) << "\n";
            files.push_back({"settings/settings.txt", {}, text.str()});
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
