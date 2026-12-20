#include "std_include.hpp"
#include "originals.hpp"

#include <rapidjson/document.h>
#include <utils/string.hpp>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <format>
#include <mutex>
#include <set>

namespace show24::originals
{
    using namespace show23;
    namespace paths = input_paths;

    namespace
    {
        constexpr std::size_t json_limit = 1024 * 1024;
        constexpr std::size_t row_limit = 4096;
        constexpr std::uint64_t byte_limit = 4ull * 1024 * 1024 * 1024;
        constexpr auto inventory_name = "originals.json";
        constexpr auto report_name = "originals-report.json";
        std::mutex status_mutex;
        fs::path status_runtime;
        std::string status_marker;
        std::string_view last_status = "notChecked";

        bool plain(const paths::location& file)
        {
            return file.error == paths::path_error::none && file.present && !file.directory && file.links == 1;
        }

        std::string read(const fs::path& path, std::size_t limit)
        {
            const auto file = paths::inspect(path, false, true);
            if (!plain(file) || file.length > limit) return {};
            std::string data(static_cast<std::size_t>(file.length), '\0');
            return paths::read_at(file.pins.back().get(), 0, data) ? data : std::string{};
        }

        bool parse_object(rapidjson::Document& doc, std::string_view bytes)
        {
            return !bytes.empty() && bytes.size() <= json_limit && bytes.find('\0') == bytes.npos &&
                !doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(bytes.data(), bytes.size()).HasParseError() &&
                doc.IsObject() && doc.HasMember("schema") && doc["schema"].IsUint() && doc["schema"].GetUint() == 1;
        }

        bool unique_keys(const rapidjson::Value& obj)
        {
            if (!obj.IsObject()) return false;
            std::set<std::string_view> keys;
            for (auto member = obj.MemberBegin(); member != obj.MemberEnd(); ++member)
                if (!keys.emplace(member->name.GetString(), member->name.GetStringLength()).second) return false;
            return true;
        }

        std::string_view value(const rapidjson::Value& obj, const char* key)
        {
            const auto it = obj.FindMember(key);
            if (it == obj.MemberEnd() || !it->value.IsString()) return {};
            return {it->value.GetString(), it->value.GetStringLength()};
        }

        bool hash(std::string_view text)
        {
            return text.size() == 64 && text.find_first_not_of("0123456789abcdef") == text.npos;
        }

        bool hash_or_null(const rapidjson::Value& obj, const char* key)
        {
            return obj.HasMember(key) && (obj[key].IsNull() || hash(value(obj, key)));
        }

        bool state(std::string_view text)
        {
            return text == "changed" || text == "missing" || text == "unreadable";
        }

        std::optional<fs::path> child(const fs::path& root, std::string_view name)
        {
            if (name.empty() || name.find('\\') != name.npos ||
                std::ranges::any_of(name, [](unsigned char c) { return c < 32; })) return {};
            return paths::relative_child(root, utils::string::utf8_to_path(std::string(name)));
        }

        struct path_less
        {
            bool operator()(const fs::path& a, const fs::path& b) const
            {
                return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN;
            }
        };

        bool overlap(const fs::path& a, const fs::path& b)
        {
            return paths::contains(a, b) || paths::contains(b, a);
        }

        struct inventory
        {
            std::vector<outcome::pinned_file> pins;
            std::uint64_t bytes{}, verified_bytes{};
            bool complete{};
        };

        inventory inspect_store(const fs::path& root, specification expected, const play_options& options, bool verify_hash)
        {
            rapidjson::Document doc;
            if (!parse_object(doc, read(root / inventory_name, json_limit)) || !unique_keys(doc) ||
                (doc.HasMember("complete") && (!doc["complete"].IsBool() || !doc["complete"].GetBool())) ||
                !doc.HasMember("bytes") || !doc["bytes"].IsUint64() || doc["bytes"].GetUint64() != expected.bytes ||
                !doc.HasMember("files") || !doc["files"].IsArray() || doc["files"].Size() != expected.files) return {};
            inventory result;
            std::set<fs::path, path_less> seen;
            std::uint64_t files = 0;
            for (const auto& row : doc["files"].GetArray())
            {
                if (!unique_keys(row) || !row.HasMember("size") || !row["size"].IsUint64()) return {};
                const auto name = value(row, "path");
                const auto target = child(root, name);
                const auto sha = value(row, "sha256");
                const auto size = row["size"].GetUint64();
                if (!target || !hash(sha) || !seen.insert(*target).second ||
                    overlap(root / inventory_name, *target) || size > expected.bytes - result.bytes) return {};
                result.bytes += size;
                if (options.stop && options.stop()) return {};
                auto file = paths::inspect(*target, false, verify_hash);
                if (plain(file) && file.length == size && (!verify_hash || paths::sha256(file, options.stop) == sha))
                {
                    result.verified_bytes += size;
                    result.pins.push_back({std::string(name), std::string(sha), std::move(file)});
                }
                ++files;
                if (options.originals_progress && verify_hash)
                    options.originals_progress({files, expected.files, result.bytes, expected.bytes});
            }
            if (result.bytes != expected.bytes) return {};
            result.complete = result.pins.size() == expected.files;
            return result;
        }

        bool safe_tree(const fs::path& root, const std::function<bool()>& cancel)
        {
            std::error_code error;
            for (fs::recursive_directory_iterator it(root, error), end; !error && it != end; it.increment(error))
            {
                if (cancel && cancel()) return false;
                const auto item = paths::inspect(it->path());
                if (item.error != paths::path_error::none || (!item.directory && !plain(item))) return false;
            }
            return !error;
        }

        std::optional<progress> progress_line(std::string_view line)
        {
            if (!line.starts_with("originals ")) return {};
            line.remove_prefix(10);
            progress count;
            const auto number = [&](std::uint64_t& n, char delimiter)
            {
                const auto stop = line.find(delimiter);
                const auto end = line.data() + (stop == line.npos ? line.size() : stop);
                const auto [ptr, error] = std::from_chars(line.data(), end, n);
                if (error != std::errc{} || ptr != end || (delimiter && stop == line.npos)) return false;
                line.remove_prefix(static_cast<std::size_t>(ptr - line.data()) + (delimiter != 0));
                return true;
            };
            if (!number(count.files, '/') || !number(count.total_files, ' ') || !number(count.bytes, '/') ||
                !number(count.total_bytes, 0) || !line.empty() || !count.total_files || count.total_files > row_limit ||
                !count.total_bytes || count.total_bytes > byte_limit ||
                count.files > count.total_files || count.bytes > count.total_bytes) return {};
            return count;
        }

        bool remove_report(const fs::path& path)
        {
            {
                const auto prior = paths::inspect(path, true);
                if (prior.error != paths::path_error::none) return false;
                if (!prior.present) return true;
                if (!plain(prior)) return false;
            }
            // Atomically replace the old report with an empty file. Even a script that
            // exits without writing its report cannot reuse yesterday's result.
            return paths::atomically_write(paths::inspect(path.parent_path()), path.filename(), "");
        }
    }

    std::string marker(const parts::installed_runtime& runtime)
    {
        const auto& profile = runtime.manifests[parts::index(parts::id::profile)];
        if (!runtime.error.empty() || !profile) return {};
        for (const auto& file : profile->files)
            if (file.path == marker_path && file.size) return file.sha256;
        return {};
    }

    std::optional<specification> read_marker(const parts::installed_runtime& runtime)
    {
        rapidjson::Document doc;
        const auto profile = parts::component_folder(runtime, parts::id::profile);
        if (marker(runtime).empty() || !parse_object(doc, read(profile / marker_path, 4096)) ||
            !unique_keys(doc) || doc.MemberCount() != 3 || !doc.HasMember("files") || !doc["files"].IsUint64() ||
            !doc.HasMember("bytes") || !doc["bytes"].IsUint64()) return {};
        const specification spec{doc["files"].GetUint64(), doc["bytes"].GetUint64()};
        if (!spec.files || spec.files > row_limit || !spec.bytes || spec.bytes > byte_limit) return {};
        return spec;
    }

    void remember_status(const parts::installed_runtime& runtime, std::string_view status)
    {
        std::lock_guard lock(status_mutex);
        status_runtime = runtime.root;
        status_marker = marker(runtime);
        last_status = status == "complete" ? "complete" : status == "missing" ? "missing" : "notChecked";
    }

    std::string_view diagnostics(const parts::installed_runtime& runtime)
    {
        const auto id = marker(runtime);
        if (id.empty()) return "notNeeded";
        std::lock_guard lock(status_mutex);
        return status_runtime == runtime.root && status_marker == id ? last_status : "notChecked";
    }

    fs::path store(const fs::path& install)
    {
        return install / "data/edition-originals";
    }

    std::optional<report> parse_report(std::string_view bytes, const fs::path& base, specification spec)
    {
        rapidjson::Document doc;
        if (!parse_object(doc, bytes) || !unique_keys(doc) || doc.MemberCount() != 5 ||
            !doc.HasMember("complete") || !doc["complete"].IsBool() ||
            !doc.HasMember("checked") || !doc["checked"].IsUint64() ||
            !doc.HasMember("bytes") || !doc["bytes"].IsUint64() ||
            !doc.HasMember("files") || !doc["files"].IsArray()) return {};
        report result{doc["complete"].GetBool(), doc["checked"].GetUint64(), doc["bytes"].GetUint64()};
        const auto files = doc["files"].GetArray();
        if (result.complete != files.Empty() || files.Size() > row_limit || files.Size() > result.checked ||
            result.checked != spec.files || result.bytes != spec.bytes) return {};
        std::set<fs::path, path_less> seen;
        for (const auto& entry : files)
        {
            if (!unique_keys(entry) || entry.MemberCount() != (entry.HasMember("source_state") ? 8u : 7u)) return {};
            const auto name = value(entry, "path");
            const auto target = child(base, name);
            const auto group = value(entry, "group");
            const auto status = value(entry, "state");
            const auto source = value(entry, "source_state");
            const auto where = value(entry, "where");
            if (!target || !seen.insert(*target).second ||
                (group != "rosters" && group != "logos" && group != "uniforms" && group != "menus") ||
                !state(status) || !entry.HasMember("size") || (!entry["size"].IsNumber() && !entry["size"].IsNull()) ||
                !hash_or_null(entry, "expected") || !hash_or_null(entry, "found") ||
                (entry.HasMember("source_state") && !entry["source_state"].IsNull() && !state(source)) ||
                where.empty() || std::ranges::any_of(where, [](unsigned char c) { return c < 32; })) return {};
            auto absolute = utils::string::utf8_to_path(std::string(where));
            absolute.make_preferred();
            auto expected = *target;
            expected.make_preferred();
            if (!absolute.is_absolute() || path_less{}(absolute, expected) || path_less{}(expected, absolute)) return {};
            result.files.push_back({std::string(name), std::string(group), std::string(status),
                std::string(value(entry, "expected")), std::string(value(entry, "found")), std::string(where), std::string(source)});
        }
        return result;
    }

    bool enough_space(std::optional<std::uint64_t> free, std::uint64_t total, std::uint64_t present)
    {
        return free && *free >= space_margin && *free - space_margin >= total - (std::min)(present, total);
    }

    std::optional<DWORD> run_builder(const play_request& request, const play_options& options,
                                    std::vector<std::wstring> arguments, const char* log_prefix,
                                    bool report_progress, std::string& reason)
    {
        const auto script = paths::inspect(request.engine.parent_path() / "tools/profile" / parts::edition_builder, false, true);
        const auto python = paths::inspect(request.python, false, true);
        const auto logs = paths::inspect(request.install / "data/logs");
        if (!plain(script) || !plain(python) || !logs.directory) return {};
        static std::atomic_uint sequence{};
        const auto log = logs.path / (report_progress ?
            std::format("{}-{}-{}-{}.log", log_prefix, GetCurrentProcessId(), GetTickCount64(), ++sequence) :
            std::format("{}-{}-{}.log", log_prefix, GetCurrentProcessId(), GetTickCount64()));
        SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
        paths::handle reader;
        child_process process;
        {
            paths::handle writer;
            if (report_progress)
            {
                HANDLE read_end{}, write_end{};
                if (!CreatePipe(&read_end, &write_end, &inherit, 0)) return {};
                reader = paths::handle(read_end);
                writer = paths::handle(write_end);
                if (!SetHandleInformation(reader.get(), HANDLE_FLAG_INHERIT, 0)) return {};
            }
            else writer = paths::handle(CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                &inherit, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
            const paths::handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                &inherit, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
            const paths::handle error(CreateFileW(paths::extended(log).c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                &inherit, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
            arguments.insert(arguments.begin(), {L"-B", L"-X", L"utf8", L"-u", script.path.native()});
            if (!input || !writer || !error || !process.start(python.path, script.path.parent_path(), arguments,
                input.get(), writer.get(), error.get(), true, {}, L"BB_")) return {};
        }
        std::string line;
        bool discard = false;
        const auto drain = [&]
        {
            if (!reader) return;
            std::optional<progress> latest;
            char buffer[4096];
            for (int round = 0; round < 16; ++round)
            {
                DWORD available{}, count{};
                if (!PeekNamedPipe(reader.get(), nullptr, 0, nullptr, &available, nullptr) || !available ||
                    !ReadFile(reader.get(), buffer, (std::min)(available, static_cast<DWORD>(sizeof(buffer))), &count, nullptr)) break;
                for (DWORD i = 0; i < count; ++i)
                {
                    const auto c = buffer[i];
                    if (c == '\n')
                    {
                        if (!discard)
                        {
                            if (line.ends_with('\r')) line.pop_back();
                            if (const auto parsed = progress_line(line)) latest = parsed;
                        }
                        line.clear();
                        discard = false;
                    }
                    else if (line.size() < 128 && !discard) line.push_back(c);
                    else discard = true;
                }
            }
            if (latest && options.originals_progress) options.originals_progress(*latest);
        };
        while (process.running() && !(options.stop && options.stop()))
        {
            drain();
            Sleep(30);
        }
        drain();
        const auto code = process.exit_code();
        if (!process.stop() || !code) return {};
        if (*code)
        {
            reason = read(log, 4096);
            reason.resize((std::min)(reason.size(), reason.find_first_of("\r\n")));
            if (reason.size() > 512 || std::ranges::any_of(reason, [](unsigned char c) { return c < 32; }) ||
                !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, reason.data(), static_cast<int>(reason.size()), nullptr, 0))
                reason.clear();
        }
        return code;
    }

    outcome prepare(const play_request& request, specification spec, const fs::path& source, const play_options& options,
                    bool hash_store)
    {
        // The builder may create files below both of these directories. Check the
        // relationships before creating either directory or resetting the report.
        const auto install = paths::inspect(request.install);
        const auto base = paths::inspect(request.base);
        const auto extra = source.empty() ? paths::location{} : paths::inspect(source);
        if (!install.directory || !base.directory || overlap(install.path, base.path) ||
            (!source.empty() && (!extra.directory || overlap(install.path, extra.path)))) return {"error"};
        const auto root = store(install.path);
        const auto existing = paths::inspect(root, true);
        if (existing.error != paths::path_error::none || (existing.present && !existing.directory)) return {"error"};
        if (options.phase) options.phase(play_phase::editionOriginals);
        auto checked = inspect_store(root, spec, options, hash_store);
        if (checked.complete) return {"complete", {}, {}, std::move(checked.pins)};
        const auto present_bytes = checked.verified_bytes;
        if (options.stop && options.stop()) return {"notChecked"};
        if (existing.present && !safe_tree(root, options.stop)) return {"error"};
        const auto pack = paths::ensure_directory(install.path / "data/edition-pack");
        if (!pack.directory) return {"error"};
        const auto report_path = pack.path / report_name;
        const auto run = [&](bool collect) -> outcome
        {
            std::vector<std::wstring> args{collect ? L"--collect" : L"--check", L"--game", base.path.native(),
                L"--originals", root.native(), L"--report", report_path.native()};
            if (!source.empty()) args.insert(args.end(), {L"--source", extra.path.native()});
            if (!remove_report(report_path)) return {"error"};
            std::string reason;
            const auto code = run_builder(request, options, std::move(args), "edition-originals", true, reason);
            if (options.stop && options.stop()) return {"notChecked"};
            if (code != 0 && code != 3) return {"error", {}, std::move(reason)};
            auto details = parse_report(read(report_path, json_limit), base.path, spec);
            if (!details || details->complete != (code == 0)) return {"error"};
            return {details->complete ? "available" : "missing", std::move(details)};
        };
        auto result = run(false);
        if (std::string_view(result.status) != "available") return result;
        checked.pins.clear();
        if (!enough_space(paths::free_space(install.path), result.details->bytes, present_bytes)) return {"space"};
        const auto destination = paths::ensure_directory(root);
        if (!destination.directory) return {"error"};
        result = run(true);
        if (std::string_view(result.status) != "available") return result;
        auto pinned = inspect_store(root, spec, options, hash_store);
        if (!pinned.complete) return {"error"};
        return {"complete", {}, {}, std::move(pinned.pins)};
    }
}
