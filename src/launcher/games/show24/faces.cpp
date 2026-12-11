#include "std_include.hpp"
#include "faces.hpp"

#include "games/game.hpp"
#include "mods/game_mods.hpp"
#include "mods/pack_order.hpp"
#include "show23/card_import.hpp"
#include "show23/child_process.hpp"
#include "show23/input_paths.hpp"
#include "show23/play_session.hpp"
#include "show23/server_paths.hpp"

#include <utils/cryptography.hpp>
#include <utils/finally.hpp>
#include <utils/string.hpp>

#include <rapidjson/document.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <format>

namespace show24::faces
{
    namespace
    {
        namespace paths = show23::input_paths;

        constexpr std::uint64_t report_limit = 4ull * 1024 * 1024;
        constexpr std::uint64_t pack_json_limit = 64ull * 1024;
        constexpr std::size_t head_limit = 4096;
        constexpr std::size_t files_per_head = 64;
        constexpr std::size_t path_limit = 480;
        constexpr std::size_t listing_limit = 32768;
        constexpr std::string_view heads_destination = "PS4/CHARACTERS/HEADS";
        constexpr std::string_view heads_source = "heads";
        constexpr std::array<std::string_view, 3> roster_destinations{
            "FRONTEND/STATS/PLAYERS.BIN", "FRONTEND/STATS/ROSTER.DAT", "FRONTEND/STATS/ROSTER_LIVE.DAT"};

        bool digest(std::string_view text)
        {
            return text.size() == 64 && text.find_first_not_of("0123456789abcdef") == text.npos;
        }

        std::string_view text(const rapidjson::Value& object, const char* key)
        {
            const auto value = object.FindMember(key);
            if (value == object.MemberEnd() || !value->value.IsString()) return {};
            return {value->value.GetString(), value->value.GetStringLength()};
        }

        // A pack-relative path: '/'-separated plain components, no "." or "..", within the pack.
        bool relative(std::string_view value)
        {
            if (value.empty() || value.size() > path_limit) return false;
            for (;;)
            {
                const auto slash = value.find('/');
                const auto part = value.substr(0, slash);
                if (part.empty() || part == "." || part == ".." || !paths::component_from_utf8(part)) return false;
                if (slash == value.npos) return true;
                value.remove_prefix(slash + 1);
            }
        }

        std::optional<std::string> read_small(const fs::path& path, std::uint64_t limit)
        {
            const auto file = paths::inspect(path, false, true);
            if (!file.present || file.directory || file.error != paths::path_error::none || file.length > limit)
                return std::nullopt;
            std::string bytes(static_cast<std::size_t>(file.length), '\0');
            if (!paths::read_at(file.pins.back().get(), 0, bytes)) return std::nullopt;
            return bytes;
        }

        std::optional<paths::location> pack_file(const fs::path& pack, std::string_view relative_path)
        {
            const auto child = paths::relative_child(pack, utils::string::utf8_to_path(std::string(relative_path)));
            if (!child) return std::nullopt;
            auto file = paths::inspect(*child, false, true);
            if (!file.present || file.directory || file.error != paths::path_error::none) return std::nullopt;
            return file;
        }

        std::optional<std::uint64_t> unsigned_field(const rapidjson::Value& object, const char* key)
        {
            const auto value = object.FindMember(key);
            if (value == object.MemberEnd() || !value->value.IsUint64()) return std::nullopt;
            return value->value.GetUint64();
        }

        struct coded_reason
        {
            std::string code;
            std::string reason;
            std::vector<std::pair<std::string, std::string>> values;
        };

        coded_reason quick_check_coded(const fs::path& pack)
        {
            std::string error;
            const auto json = read_small(pack / L"pack.json", pack_json_limit);
            const auto found = read_report(pack, error);
            if (!json || !expected_pack_json(*json) || !found)
                return {"incomplete", "The face import is incomplete. Run it again.", {}};
            for (const auto& head : found->new_heads)
                for (const auto& file : head.files)
                    if (!pack_file(pack, file))
                        return {"filesMissing", std::format("The face files for {} are missing. Run the face import again.", head.stem),
                            {{"name", head.stem}}};
            const auto rosters = listing_sha256(pack, {roster_files.begin(), roster_files.end()});
            if (!rosters || *rosters != found->rosters_sha256)
                return {"rostersChanged", "The face import's rosters changed. Run it again.", {}};
            return {};
        }

        coded_reason full_check_coded(const fs::path& pack, const std::function<bool()>& cancel)
        {
            if (auto quick = quick_check_coded(pack); !quick.reason.empty()) return quick;
            std::string error;
            const auto found = read_report(pack, error);
            const auto files = pack_files(pack);
            // The digest covers the exact file list: an extra or missing file changes it.
            if (!found || !files)
                return {"filesMismatch", "The face import's files do not match its report. Run it again.", {}};
            const auto all = listing_sha256(pack, *files, cancel);
            if (!all || *all != found->pack_sha256)
                return {"filesMismatch", "The face import's files do not match its report. Run it again.", {}};
            return {};
        }
    }

    std::optional<report> parse_report(const std::string_view json, std::string& error)
    {
        const auto invalid = [&error](const char* reason) -> std::optional<report>
        {
            error = reason;
            return std::nullopt;
        };
        error.clear();
        if (json.empty() || json.size() > report_limit || json.find('\0') != json.npos) return invalid("report.json is empty or too large.");
        rapidjson::Document doc;
        doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(json.data(), json.size());
        if (doc.HasParseError() || !doc.IsObject()) return invalid("report.json is not a JSON object.");

        report result;
        const auto version = unsigned_field(doc, "version");
        if (!version || *version != 1) return invalid("report.json has an unknown version.");
        result.version = 1;

        const auto in = doc.FindMember("inputs");
        if (in == doc.MemberEnd() || !in->value.IsObject()) return invalid("report.json has no inputs.");
        result.inputs = {std::string(text(in->value, "base_eboot_sha256")), std::string(text(in->value, "update_eboot_sha256")),
            std::string(text(in->value, "server_version")), std::string(text(in->value, "roster_source"))};
        if (!digest(result.inputs.base_eboot_sha256) || !digest(result.inputs.update_eboot_sha256) ||
            result.inputs.server_version.empty() || result.inputs.server_version.size() > 64 ||
            result.inputs.roster_source.empty() || result.inputs.roster_source.size() > 64)
            return invalid("report.json has invalid inputs.");

        const auto counts = doc.FindMember("counts");
        if (counts == doc.MemberEnd() || !counts->value.IsObject()) return invalid("report.json has no counts.");
        const auto updated = unsigned_field(counts->value, "updated");
        const auto matched = unsigned_field(counts->value, "new_matched");
        const auto skipped = unsigned_field(counts->value, "new_skipped");
        const auto files = unsigned_field(counts->value, "files");
        const auto bytes = unsigned_field(counts->value, "bytes");
        if (!updated || !matched || !skipped || !files || !bytes || *updated > head_limit || *matched > head_limit ||
            *skipped > head_limit || *files > listing_limit)
            return invalid("report.json has invalid counts.");
        result.updated = static_cast<std::uint32_t>(*updated);
        result.new_matched = static_cast<std::uint32_t>(*matched);
        result.new_skipped = static_cast<std::uint32_t>(*skipped);
        result.files = *files;
        result.bytes = *bytes;

        const auto heads = doc.FindMember("new_heads");
        if (heads == doc.MemberEnd() || !heads->value.IsArray() || heads->value.Size() != result.new_matched)
            return invalid("report.json's new heads do not match its counts.");
        for (const auto& head : heads->value.GetArray())
        {
            if (!head.IsObject()) return invalid("report.json has an invalid new head.");
            new_head entry{std::string(text(head, "stem"))};
            const auto list = head.FindMember("files");
            if (entry.stem.empty() || !paths::component_from_utf8(entry.stem) || list == head.MemberEnd() ||
                !list->value.IsArray() || list->value.Empty() || list->value.Size() > files_per_head)
                return invalid("report.json has an invalid new head.");
            const auto prefix = std::string(heads_source) + '/' + entry.stem + '/';
            for (const auto& file : list->value.GetArray())
            {
                if (!file.IsString()) return invalid("report.json has an invalid head file.");
                std::string path(file.GetString(), file.GetStringLength());
                if (!relative(path) || !path.starts_with(prefix)) return invalid("report.json has an invalid head file.");
                entry.files.push_back(std::move(path));
            }
            if (!result.new_heads.empty() && result.new_heads.back().stem >= entry.stem)
                return invalid("report.json's new heads are not sorted.");
            result.new_heads.push_back(std::move(entry));
        }

        result.rosters_sha256 = text(doc, "rosters_sha256");
        result.pack_sha256 = text(doc, "pack_sha256");
        if (!digest(result.rosters_sha256) || !digest(result.pack_sha256)) return invalid("report.json has invalid digests.");
        return result;
    }

    std::optional<report> read_report(const fs::path& pack, std::string& error)
    {
        const auto bytes = read_small(pack / L"report.json", report_limit);
        if (!bytes)
        {
            error = "report.json is missing or unreadable.";
            return std::nullopt;
        }
        return parse_report(*bytes, error);
    }

    std::optional<std::string> listing_sha256(const fs::path& pack, std::vector<std::string> relative_paths,
                                              const std::function<bool()>& cancel)
    {
        std::ranges::sort(relative_paths); // std::string compares bytes
        if (std::ranges::adjacent_find(relative_paths) != relative_paths.end()) return std::nullopt;
        std::string listing;
        for (const auto& path : relative_paths)
        {
            if (cancel && cancel()) return std::nullopt;
            if (!relative(path)) return std::nullopt;
            const auto file = pack_file(pack, path);
            if (!file) return std::nullopt;
            const auto hash = paths::sha256(*file, cancel);
            if (!hash) return std::nullopt;
            listing += path + '\t' + utils::string::to_lower(*hash) + '\n';
        }
        // The helper writes upper-case hex; the report's digests are lower case.
        return utils::string::to_lower(utils::cryptography::sha256::compute(listing, true));
    }

    std::optional<std::vector<std::string>> pack_files(const fs::path& pack)
    {
        const auto root = paths::inspect(pack);
        if (!root.present || !root.directory || root.error != paths::path_error::none) return std::nullopt;
        const fs::path scan(paths::extended(root.path));
        std::vector<std::string> files;
        std::error_code ec;
        for (auto it = fs::recursive_directory_iterator(scan, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
        {
            const auto attrs = GetFileAttributesW(it->path().c_str());
            if (attrs == INVALID_FILE_ATTRIBUTES || attrs & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) return std::nullopt;
            if (attrs & FILE_ATTRIBUTE_DIRECTORY) continue;
            auto path = utils::string::convert(it->path().lexically_relative(scan).generic_wstring());
            if (path == "report.json") continue;
            if (files.size() == listing_limit) return std::nullopt;
            files.push_back(std::move(path));
        }
        if (ec) return std::nullopt;
        return files;
    }

    bool expected_pack_json(const std::string_view json)
    {
        rapidjson::Document doc;
        doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(json.data(), json.size());
        if (doc.HasParseError() || !doc.IsObject() || doc.HasMember("redirects")) return false;
        const auto files = doc.FindMember("files");
        if (files == doc.MemberEnd() || !files->value.IsArray() || files->value.Size() != 1 + roster_destinations.size())
            return false;
        std::vector<std::pair<std::string_view, std::string_view>> wanted{{heads_destination, heads_source}};
        for (std::size_t index = 0; index != roster_destinations.size(); ++index)
            wanted.emplace_back(roster_destinations[index], roster_files[index]);
        for (const auto& row : files->value.GetArray())
        {
            if (!row.IsObject()) return false;
            const auto found = std::ranges::find(wanted, std::pair{text(row, "path"), text(row, "source")});
            if (found == wanted.end()) return false;
            wanted.erase(found);
        }
        return wanted.empty();
    }

    bool generated(const fs::path& pack)
    {
        std::string error;
        const auto json = read_small(pack / L"pack.json", pack_json_limit);
        return json && expected_pack_json(*json) && read_report(pack, error).has_value();
    }

    std::string quick_check(const fs::path& pack)
    {
        return quick_check_coded(pack).reason;
    }

    std::string full_check(const fs::path& pack, const std::function<bool()>& cancel)
    {
        return full_check_coded(pack, cancel).reason;
    }

    std::optional<std::string> roster_source(const fs::path&)
    {
        // The server's --rosters option picks the source and defaults to the base game's rosters. The
        // launcher never passes it, so its Play always uses "base". A roster choice in the launcher would
        // pass the same value to import-faces as --roster-source.
        return std::string("base");
    }

    bool stale(const report& found, const show23::game_record& record, const std::string_view server_version,
               const std::optional<std::string>& source)
    {
        return !record.update || found.inputs.base_eboot_sha256 != utils::string::to_lower(record.base.executable_sha256) ||
            found.inputs.update_eboot_sha256 != utils::string::to_lower(record.update->executable_sha256) ||
            found.inputs.server_version != server_version || (source && found.inputs.roster_source != *source);
    }

    std::string play_check(const fs::path& pack, const show23::game_record& record, const std::string_view server_version,
                           const std::optional<std::string>& source)
    {
        std::string error;
        const auto found = read_report(pack, error);
        if (!found) return "The face import is incomplete. Run it again.";
        if (stale(*found, record, server_version, source)) return "The face import is out of date. Run it again.";
        return quick_check(pack);
    }

    refusal classify_refusal(const std::string_view reason)
    {
        const auto lower = utils::string::to_lower(std::string(reason));
        const bool unreadable = lower.find("cannot be read") != std::string::npos || lower.find("invalid") != std::string::npos;
        if (unreadable)
        {
            for (const std::string_view name : {"ROSTER.DAT", "ROSTER_LIVE.DAT", "PLAYERS.BIN"})
            {
                if (lower.find(utils::string::to_lower(std::string(name))) != std::string::npos)
                    return {"rosterNotOriginal", std::string(reason), {{"file", std::string(name)}}};
            }
        }
        return {"serverRefused", std::string(reason), {{"reason", std::string(reason)}}};
    }

    bool parse_progress_line(std::string_view line, progress& state)
    {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.remove_suffix(1);
        if (line == "faces: done")
        {
            state.done = true;
            return true;
        }
        constexpr std::string_view prefix = "faces: copied ";
        if (!line.starts_with(prefix)) return false;
        line.remove_prefix(prefix.size());
        const auto slash = line.find('/');
        if (slash == line.npos) return false;
        std::uint64_t copied{}, total{};
        const auto left = line.substr(0, slash), right = line.substr(slash + 1);
        if (std::from_chars(left.data(), left.data() + left.size(), copied).ptr != left.data() + left.size() ||
            std::from_chars(right.data(), right.data() + right.size(), total).ptr != right.data() + right.size() ||
            left.empty() || right.empty() || copied > total)
            return false;
        state.copied = copied;
        state.total = total;
        return true;
    }

    run_result run(const fs::path& install, const fs::path& server_folder, const std::string_view server_version,
                   const show23::game_record& record, const std::function<bool()>& cancel,
                   const std::function<void(const progress&)>& report)
    {
        const auto requested_cancel = [&] { return cancel && cancel(); };
        if (!record.update) return {"refused", "Set up the game with its 1.21 update first.", {}, "needsUpdate"};
        if (server_version.empty() || server_version.size() > 64) return {"runtime"};
        // As a card import: one local-server activity at a time, and never while the server runs.
        const show23::activity_lock lock(show23::activity::cards, {}, games::show24);
        if (!lock) return {"occupied", "Wait until the game and other imports have finished.", {}, "wait"};
        if (!show23::local_server_ports_available(games::show24))
            return {"serverRunning", "Close the game before importing faces.", {}, "closeGame"};
        if (requested_cancel()) return {"canceled"};

        const auto server = show23::server_paths(server_folder, games::show24);
        const auto python = paths::inspect(server.python, false, true);
        const auto script = paths::inspect(server.script, false, true);
        const auto target = paths::inspect(install);
        if (python.error != paths::path_error::none || python.directory || script.error != paths::path_error::none ||
            script.directory || target.error != paths::path_error::none || !target.directory) return {"runtime"};
        const auto logs = paths::ensure_directory(target.path / "data/logs");
        if (logs.error != paths::path_error::none || !logs.directory) return {"logUnavailable"};

        std::string error;
        const auto staging = game_mods::make_builtin_staging(target.path, error);
        if (!staging) return {"failed", std::move(error)};
        bool keep_staging = false;
        const auto cleanup = utils::finally([&]
        {
            if (keep_staging) return;
            std::error_code ignored;
            fs::remove_all(*staging, ignored);
        });

        static std::atomic_uint sequence{};
        const auto log = logs.path / ("face-import-" + std::to_string(GetCurrentProcessId()) + "-" +
            std::to_string(GetTickCount64()) + "-" + std::to_string(++sequence) + ".log");
        const paths::handle logfile(CreateFileW(paths::extended(log).c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
            CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!logfile) return {"logUnavailable"};
        SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
        HANDLE read{}, write{};
        if (!CreatePipe(&read, &write, &inherit, 0)) return {"failed", {}, log};
        paths::handle reader(read), writer(write);
        const paths::handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
            &inherit, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        // The server reads the base and update folders from the install's game record.
        const std::vector<std::wstring> args{L"-B", L"-X", L"utf8", L"-u", script.path.native(), L"import-faces",
            L"--install", target.path.native(), L"--out", staging->native(),
            L"--server-version", utils::string::convert(std::string(server_version))};
        std::vector<show23::environment_entry> environment;
        for (const auto& [name, value] : games::show24.server_environment) environment.emplace_back(name, value);
        show23::child_process child;
        if (!input || !child.start(python.path, script.path.parent_path(), args, input.get(), writer.get(), true,
            environment, games::show24.server_ignored_prefix ? games::show24.server_ignored_prefix : L""))
            return {"failed", {}, log};
        writer = {};

        progress state;
        std::string line;
        DWORD logged{};
        constexpr DWORD limit = 2 * 1024 * 1024;
        const auto drain = [&]
        {
            std::array<char, 4096> bytes{};
            for (unsigned block = 0; block < 32; ++block)
            {
                DWORD pending{}, count{};
                if (!PeekNamedPipe(reader.get(), nullptr, 0, nullptr, &pending, nullptr) || !pending ||
                    !ReadFile(reader.get(), bytes.data(), (std::min)(pending, DWORD(bytes.size())), &count, nullptr) || !count)
                    break;
                if (logged < limit)
                {
                    DWORD written{};
                    if (WriteFile(logfile.get(), bytes.data(), (std::min)(count, limit - logged), &written, nullptr))
                        logged += written;
                }
                for (const char c : std::string_view(bytes.data(), count))
                {
                    if (c != '\n')
                    {
                        if (line.size() < 512) line += c;
                        continue;
                    }
                    if (parse_progress_line(line, state) && report) report(state);
                    line.clear();
                }
            }
        };

        while (!requested_cancel() && child.running())
        {
            drain();
            Sleep(35);
        }
        const bool canceled = requested_cancel();
        const auto code = child.exit_code();
        if (!child.stop()) return {"stopFailed", {}, log};
        drain();
        if (!line.empty() && parse_progress_line(line, state) && report) report(state);
        if (canceled) return {"canceled", {}, log};
        if (code != 0 || !state.done)
        {
            // A refusal leaves a report.json with a reason for the player.
            if (const auto bytes = read_small(*staging / L"report.json", report_limit))
            {
                rapidjson::Document doc;
                doc.Parse(bytes->data(), bytes->size());
                if (!doc.HasParseError() && doc.IsObject())
                    if (const auto reason = text(doc, "reason"); !reason.empty() && reason.size() <= 512)
                    {
                        auto refused = classify_refusal(reason);
                        return {"refused", std::move(refused.reason), log, std::move(refused.code), std::move(refused.values)};
                    }
            }
            return {"failed", {}, log};
        }
        if (auto check = full_check_coded(*staging, cancel); !check.reason.empty())
            return {requested_cancel() ? "canceled" : "failed", std::move(check.reason), log, std::move(check.code),
                std::move(check.values)};
        if (!game_mods::publish_builtin(target.path, *staging, generated, error)) return {"failed", std::move(error), log};
        keep_staging = true; // renamed into place
        return {"complete", {}, log};
    }
}
