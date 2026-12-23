#include "std_include.hpp"
#include "show26.hpp"
#include "show23/input_paths.hpp"
#include "updater/release_channel.hpp"

#include <array>
#include <charconv>
#include <cstdlib>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <sstream>

#include <utils/cryptography.hpp>
#include <utils/properties.hpp>
#include <utils/string.hpp>
#include <versions/records.hpp>

namespace show26
{
    std::optional<render_size> parse_render_size(const std::string_view value)
    {
        const auto found = std::ranges::find(render_sizes, value);
        if (found == render_sizes.end()) return {};
        return static_cast<render_size>(found - render_sizes.begin());
    }

    render_support read_render_support(const std::string_view version, const std::string_view output,
                                       const bool option_rejected)
    {
        render_support support;
        support.card_checks = version == "0.1.17-beta.1";
        if (option_rejected && versions::valid_version(version))
        {
            support.legacy = true;
            support.sizes[1] = release_channel::compare(version, "0.1.3") >= 0;
            support.sizes[2] = support.sizes[3] = release_channel::compare(version, "0.1.9") >= 0;
            support.experimental[2] = support.experimental[3] = support.sizes[2];
            return support;
        }
        if (output.empty()) return support;
        rapidjson::Document doc;
        doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(output.data(), output.size());
        if (doc.HasParseError() || !doc.IsObject() || !doc.HasMember("schema") || !doc["schema"].IsInt() ||
            doc["schema"].GetInt() != 1) return support;
        const auto capabilities = doc.FindMember("capabilities");
        const auto has_capability = [&](std::string_view name)
        {
            return capabilities != doc.MemberEnd() && capabilities->value.IsArray() &&
                std::ranges::any_of(capabilities->value.GetArray(), [name](const auto& entry)
                {
                    return entry.IsString() && std::string_view(entry.GetString(), entry.GetStringLength()) == name;
                });
        };
        support.start_over = has_capability("start-over-v1");
        support.card_checks |= has_capability("card-checks-v1");
        if (!doc.HasMember("render_sizes") || !doc["render_sizes"].IsArray() ||
            !doc.HasMember("experimental_render_sizes") || !doc["experimental_render_sizes"].IsArray()) return support;
        support.reported = true;
        const auto read = [](const rapidjson::Value& list, auto& sizes)
        {
            for (const auto& entry : list.GetArray())
            {
                if (!entry.IsString()) continue;
                if (const auto size = parse_render_size({entry.GetString(), entry.GetStringLength()}))
                    sizes[static_cast<unsigned>(*size)] = true;
            }
        };
        read(doc["render_sizes"], support.sizes);
        read(doc["experimental_render_sizes"], support.experimental);
        if (const auto shadows = doc.FindMember("shadow_scale"); shadows != doc.MemberEnd() && shadows->value.IsArray())
        {
            std::array<bool, shadow_settings.size()> listed{};
            for (const auto& entry : shadows->value.GetArray())
                if (entry.IsString())
                    if (const auto setting = parse_shadow_setting({entry.GetString(), entry.GetStringLength()}))
                        listed[static_cast<unsigned>(*setting)] = true;
            support.shadow_scale = std::ranges::all_of(listed, [](bool value) { return value; });
        }
        support.mod_overlay = has_capability("mod-overlay-v1");
        support.spread_lighting = output.find('\0') == output.npos && has_capability("spread-lighting-v1") &&
            std::ranges::all_of(capabilities->value.GetArray(), [](const auto& entry) { return entry.IsString(); });
        return support;
    }

    std::vector<std::wstring> render_flags(const render_support& support, const render_size size,
        const bool prepare, const bool clear_inherited)
    {
        const auto effective = support.supports(size) ? size : render_size::full;
        switch (effective)
        {
        case render_size::p1080: return {L"--render-1080p"};
        case render_size::p900: return {L"--render-height", L"900"};
        case render_size::p720: return {L"--render-height", L"720"};
        case render_size::full:
            if (prepare && clear_inherited)
            {
                if (support.reported || support.supports(render_size::p720)) return {L"--render-height", L"0"};
                if (support.supports(render_size::p1080)) return {L"--no-render-1080p"};
            }
            return {};
        }
        return {};
    }

    render_size prepared_render_size(const fs::path& run)
    {
        const auto bytes = versions::read_record(run / "preview26.json", 1024 * 1024);
        rapidjson::Document doc;
        doc.Parse<rapidjson::kParseIterativeFlag>(bytes.data(), bytes.size());
        if (!doc.IsObject() || !doc.HasMember("inputs") || !doc["inputs"].IsObject()) return render_size::full;
        const auto& inputs = doc["inputs"];
        if (inputs.HasMember("render_1080p") && inputs["render_1080p"].IsTrue()) return render_size::p1080;
        if (inputs.HasMember("render_height") && inputs["render_height"].IsUint())
        {
            if (inputs["render_height"].GetUint() == 900) return render_size::p900;
            if (inputs["render_height"].GetUint() == 720) return render_size::p720;
        }
        return render_size::full;
    }

    namespace
    {
        constexpr auto pipeline_manifest = "PPSA30630_01.018.000.kpm";

        std::string bounded_play_log(HANDLE file, std::size_t limit)
        {
            LARGE_INTEGER size{};
            if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0 ||
                static_cast<std::uint64_t>(size.QuadPart) > limit) return {};
            std::string text(static_cast<std::size_t>(size.QuadPart), '\0');
            if (!show23::input_paths::read_at(file, 0, text) || !text.ends_with('\n') ||
                text.find('\0') != text.npos) return {};
            return text;
        }

        std::string_view next_log_line(std::string_view& text)
        {
            const auto end = text.find('\n');
            auto line = text.substr(0, end);
            text = end == text.npos ? std::string_view{} : text.substr(end + 1);
            if (line.ends_with('\r')) line.remove_suffix(1);
            return line;
        }

        std::string log_path(const fs::path& path)
        {
            auto text = utils::string::path_to_utf8(path);
            std::replace(text.begin(), text.end(), '\\', '/');
            return text;
        }

        bool nonzero_decimal(std::string_view text)
        {
            std::int64_t number{};
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
            return error == std::errc{} && end == text.data() + text.size() && number != 0;
        }

        // The beta.8 wrapper is UTF-8 and prints absolute Windows paths. Treat paths as text only.
        bool file_check_text(std::string_view text)
        {
            return !text.empty() && std::ranges::none_of(text, [](unsigned char ch) { return ch < 32 || ch == 127; }) &&
                MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0) > 0;
        }

        bool file_check_path(std::string_view path)
        {
            const bool unc = path.starts_with(R"(\\?\UNC\)") ||
                (path.starts_with(R"(\\)") && !path.starts_with(R"(\\?\)"));
            if (unc) path.remove_prefix(path.starts_with(R"(\\?\UNC\)") ? 8 : 2);
            else if (path.starts_with(R"(\\?\)")) path.remove_prefix(4);
            if (path.empty() || path.find_first_of("<>\"|?*") != path.npos) return false;
            if (!unc && path.size() >= 3 && ((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) &&
                path[1] == ':' && (path[2] == '\\' || path[2] == '/'))
                return path.find(':', 2) == path.npos;
            const auto share = path.find('\\');
            return unc && path.find(':') == path.npos && share != 0 && share != path.npos &&
                path.substr(0, share) != "." && share + 1 < path.size() && path[share + 1] != '\\';
        }

        bool file_problems(std::string_view list, bool at_start = false)
        {
            for (unsigned rows = 1; rows <= 5; ++rows)
            {
                const auto end = list.find("), ");
                const auto row = list.substr(0, end == list.npos ? end : end + 1);
                const auto problem = row.rfind(" (");
                if (problem == row.npos || row.substr(0, problem).find_first_not_of(' ') == row.npos) return false;
                const auto label = row.substr(problem);
                if (label != " (missing)" && label != " (wrong size)" && label != " (cannot be read)" &&
                    !(at_start && label == " (folder missing or cannot be opened)")) return false;
                if (end == list.npos) return true;
                list.remove_prefix(end + 3);
                if (rows == 5)
                {
                    if (list.size() <= 9 || !list.starts_with("and ") || !list.ends_with(" more")) return false;
                    const auto count = list.substr(4, list.size() - 9);
                    return !count.empty() && count.front() != '0' &&
                        count.find_first_not_of("0123456789") == count.npos && nonzero_decimal(count);
                }
            }
            return false;
        }

        constexpr std::string_view file_warning_prefix = "Warning: some game files are missing or have the wrong size: ";
        constexpr std::string_view start_file_failure = "Play failed: The game files are incomplete or damaged";
        constexpr std::string_view exit_file_failure = "Play failed: Some game files are missing or damaged, which can make the game close";
        constexpr std::string_view retry_suffix = ", then press Play again.";

        std::string play_log_leaf(std::string_view wrapper, const fs::path& run, std::wstring_view mode,
            bool require_game_failure = true)
        {
            constexpr std::string_view run_logs = "Run logs ", game_pid = "Game PID ",
                failed = "Play failed:", side_a = "Play failed: side a exited with code ";
            const auto folder_prefix = log_path(run / "logs") + '/';
            const std::regex leaf_format("[0-9]{8}-[0-9]{6}-" + utils::string::convert(std::wstring(mode)) +
                "-[a-z0-9_]{8}");
            std::string leaf, folder;
            bool game{};
            while (!wrapper.empty())
            {
                const auto line = next_log_line(wrapper);
                // The newer wrapper can diagnose the game files both before launch and after exit.
                if (require_game_failure && (line.starts_with("Warning: some game files are missing") ||
                    line.starts_with("The game files could not be checked:"))) return {};
                auto normalized = std::string(line);
                std::replace(normalized.begin(), normalized.end(), '\\', '/');
                auto entry = std::string_view(normalized);
                if (entry.starts_with(run_logs))
                {
                    entry.remove_prefix(run_logs.size());
                    if (!leaf.empty() || !entry.starts_with(folder_prefix)) return {};
                    leaf = entry.substr(folder_prefix.size());
                    if (leaf.size() > 32 || !std::regex_match(leaf, leaf_format)) return {};
                    if (!require_game_failure) return leaf;
                    folder = entry;
                }
                else if (entry.starts_with(game_pid))
                {
                    entry.remove_prefix(game_pid.size());
                    const auto separator = entry.find(". Log ");
                    const auto pid = entry.substr(0, separator);
                    if (leaf.empty() || game || separator == entry.npos || pid.empty() ||
                        pid.find_first_not_of("0123456789") != pid.npos || !nonzero_decimal(pid) ||
                        entry.substr(separator + 6) != folder + "/a-game.log") return {};
                    game = true;
                }
                else if (entry.starts_with(failed))
                {
                    const auto separator = entry.find(". See ", side_a.size());
                    if (!game || !entry.starts_with(side_a) || separator == entry.npos ||
                        !nonzero_decimal(entry.substr(side_a.size(), separator - side_a.size())) ||
                        entry.substr(separator + 6) != folder ||
                        (!wrapper.empty() && wrapper != task_log_footer("Play", 1, false, false))) return {};
                    return leaf;
                }
            }
            return {};
        }

        std::string play_log_prefix(HANDLE file, std::size_t limit)
        {
            LARGE_INTEGER size{};
            if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0) return {};
            std::string text(static_cast<std::size_t>(std::min<LONGLONG>(size.QuadPart, limit)), '\0');
            if (!show23::input_paths::read_at(file, 0, text)) return {};
            const auto end = text.rfind('\n');
            if (end == text.npos) return {};
            text.resize(end + 1);
            return text;
        }

        bool server_log_message(std::string_view& line, std::string_view message)
        {
            const auto offset = line.find(message);
            if (offset > 48) return false;
            const auto prefix = line.substr(0, offset);
            if (!prefix.empty() && prefix.back() != ' ' && prefix.back() != '\t') return false;
            if (std::ranges::any_of(prefix, [](unsigned char ch)
            {
                return (ch != '\t' && ch < 32) || ch >= 127 || (ch >= 'a' && ch <= 'z') ||
                    (ch >= 'A' && ch <= 'Z' && ch != 'T' && ch != 'Z');
            })) return false;
            line.remove_prefix(offset + message.size());
            return true;
        }

        card_use_notice describe_card_use_notice(std::string_view reason)
        {
            if (reason == "the list could not be read") return {"unreadable"};
            if (reason == "the list is damaged or cut off") return {"damaged"};
            if (reason == "the list does not fit the cards in the save") return {"saveMismatch"};
            if (reason == "the list has data that the server does not understand") return {"unsupported"};
            constexpr std::string_view ending = " have the same local number", and_names = " and ";
            if (reason.ends_with(ending))
            {
                const auto names = reason.substr(0, reason.size() - ending.size());
                const auto middle = names.find(and_names);
                if (middle != names.npos && middle > 0 && middle + and_names.size() < names.size())
                    return {"duplicate", std::string(names.substr(0, middle)),
                        std::string(names.substr(middle + and_names.size()))};
            }
            // The line is valid UTF-8. Count the leading bytes so the limit keeps whole characters.
            unsigned characters{};
            std::size_t end{};
            for (; end < reason.size(); ++end)
                if ((static_cast<unsigned char>(reason[end]) & 0xc0) != 0x80 && ++characters > 200) break;
            return {"unknown", std::string(reason.substr(0, end))};
        }

        bool unchanged_since_launch(HANDLE file, const FILETIME& started)
        {
            FILETIME created{}, written{};
            return GetFileTime(file, &created, nullptr, &written) &&
                CompareFileTime(&created, &started) <= 0 && CompareFileTime(&written, &started) <= 0;
        }

        bool packaged_preflight(HANDLE stamp, const FILETIME& started)
        {
            if (!unchanged_since_launch(stamp, started)) return false;
            // A valid stamp field makes play26.py verify the packaged file before it starts the game.
            const auto text = bounded_play_log(stamp, 1024 * 1024);
            rapidjson::Document doc;
            doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(text.data(), text.size());
            if (!doc.IsObject() || !doc.HasMember("inputs") || !doc["inputs"].IsObject()) return false;
            const auto& inputs = doc["inputs"];
            const auto field = [&](const char* name) -> std::string_view
            {
                const auto item = inputs.FindMember(name);
                if (item == inputs.MemberEnd() || !item->value.IsString()) return {};
                return {item->value.GetString(), item->value.GetStringLength()};
            };
            const auto digest = field("pipeline_sha256");
            return field("title") == title_id && field("version") == game_version &&
                digest.size() == 64 && digest.find_first_not_of("0123456789abcdef") == digest.npos;
        }

        bool fresh(HANDLE file, const FILETIME& started, const FILETIME& finished)
        {
            FILETIME created{}, written{};
            return GetFileTime(file, &created, nullptr, &written) &&
                CompareFileTime(&created, &started) >= 0 && CompareFileTime(&written, &created) >= 0 &&
                CompareFileTime(&written, &finished) <= 0;
        }

        bool local_manifest_failure(std::string_view game, const fs::path& run)
        {
            using namespace std::string_view_literals;
            constexpr auto manifest = "Pipeline manifest: "sv;
            const auto shipped = log_path(run / "assets" / "pipelines" / pipeline_manifest);
            const auto rejected = std::string(manifest) + "ignoring _PipelineCache/" + pipeline_manifest + " (another format)";
            const auto load_suffix = " in " + shipped + " (loaded in ";
            static const std::regex counts("[1-9][0-9]{0,9} modules, [1-9][0-9]{0,9} pipelines");
            static const std::regex load_time("[0-9]{1,10}\\.[0-9] ms\\)");
            static const std::regex release(
                "\\[kyty-startup\\] manifest_release monotonic_ns=[0-9]{1,20} result=partial elapsed_s="
                "[0-9]{1,10}\\.[0-9]{2} jobs_finished=([1-9][0-9]{0,9}) jobs_total=\\1");
            static const std::regex startup_pipelines(
                "Pipeline manifest: startup modules [0-9]{1,10} built, [0-9]{1,10} cached, 0 failed; "
                "graphics pipelines [0-9]{1,10} built, [0-9]{1,10} known, 0 failed; "
                "compute pipelines [0-9]{1,10} built, [0-9]{1,10} cached, 0 failed");
            static const std::regex idle(
                "Pipeline manifest: idle at [0-9]{1,10}\\.[0-9] s: [0-9]{1,10} modules compiled \\([0-9]{1,10} ms\\), "
                "[0-9]{1,10} compiled already, 0 failed, 0 waiting for their shaders; [0-9]{1,10} pipelines and "
                "[0-9]{1,10} compute pipelines created \\([0-9]{1,10} ms\\), [0-9]{1,10} created already, 0 failed; "
                "0 compute failed; 0 records dropped after a fatal error");
            enum class marker { release, unresolved, totals, partial, failure, done };
            auto expected = marker::release;
            bool shipped_loaded{}, local_rejected{};
            std::string jobs;
            while (!game.empty())
            {
                const auto line = next_log_line(game);
                if (line.starts_with(manifest) && line.find(" pipelines in ") != line.npos)
                {
                    auto normalized = std::string(line.substr(manifest.size()));
                    std::replace(normalized.begin(), normalized.end(), '\\', '/');
                    const auto load = normalized.find(load_suffix);
                    if (expected != marker::release || shipped_loaded || load == normalized.npos ||
                        !std::regex_match(normalized.begin(), normalized.begin() + load, counts) ||
                        !std::regex_match(normalized.begin() + load + load_suffix.size(), normalized.end(), load_time))
                        return false;
                    shipped_loaded = true;
                }
                else if (line.starts_with("Pipeline manifest: ignoring"))
                {
                    auto normalized = std::string(line);
                    std::replace(normalized.begin(), normalized.end(), '\\', '/');
                    if (expected != marker::release || local_rejected || normalized != rejected) return false;
                    local_rejected = true;
                }
                else if (line.starts_with("[kyty-startup] manifest_release"))
                {
                    std::match_results<std::string_view::const_iterator> match;
                    if (expected != marker::release || !shipped_loaded || !local_rejected ||
                        !std::regex_match(line.begin(), line.end(), match, release))
                        return false;
                    jobs = match[1].str();
                    expected = marker::unresolved;
                }
                else if (line.starts_with("[kyty-startup] unresolved"))
                {
                    if (expected != marker::unresolved ||
                        line != "[kyty-startup] unresolved modules=0 graphics_dependencies=0 unsupported=0 unreadable=1")
                        return false;
                    expected = marker::totals;
                }
                else if (line.starts_with("Pipeline manifest: startup modules"))
                {
                    if (expected != marker::totals || !std::regex_match(line.begin(), line.end(), startup_pipelines))
                        return false;
                    expected = marker::partial;
                }
                else if (line.starts_with("[kyty-startup] preparation_failed"))
                {
                    if (expected != marker::partial || line != "[kyty-startup] preparation_failed reason=partial jobs_finished=" +
                        jobs + " jobs_total=" + jobs) return false;
                    expected = marker::failure;
                }
                else if (line.find("Shader preparation incomplete. Verify the game files and retry.") != line.npos)
                {
                    if (expected != marker::failure) return false;
                    expected = marker::done;
                }
                else if (line.starts_with("Pipeline manifest: idle at"))
                {
                    if (!std::regex_match(line.begin(), line.end(), idle)) return false;
                }
                else if (line.starts_with("Pipeline manifest: stopped at") ||
                    line.starts_with("Pipeline manifest: left out") || line.starts_with("Pipeline manifest: dropping") ||
                    (line.starts_with(manifest) && line.find(" failed:") != line.npos) ||
                    line.find("draw or dispatch skipped") != line.npos ||
                    line.find("skipped while") != line.npos || line.find("compile dropped") != line.npos ||
                    line.find("compile ahead dropped") != line.npos ||
                    line.find("pipeline manifest record dropped") != line.npos || line.find("Shader preparation ") != line.npos)
                    return false;
            }
            return expected == marker::done;
        }
    }

    std::string task_log_footer(std::string_view task, unsigned exit_code, bool cancelled, bool closing)
    {
        const auto status = cancelled ? (closing ? "stopped: the launcher closed" : "cancelled by the player") :
            exit_code ? std::format("failed (exit code {})", exit_code) : "finished";
        return std::format("{}{}: {}\n", task_log_prefix, task, status);
    }

    std::string_view last_task_log_line(std::string_view text, bool complete_first_line)
    {
        while (!text.empty())
        {
            if (text.ends_with('\n')) text.remove_suffix(1);
            if (text.ends_with('\r')) text.remove_suffix(1);
            const auto end = text.rfind('\n');
            const auto line = end == text.npos ? text : text.substr(end + 1);
            if (!line.starts_with(task_log_prefix))
                return end == text.npos && !complete_first_line ? std::string_view{} : line;
            if (end == text.npos) return {};
            text = text.substr(0, end);
        }
        return {};
    }

    wrapper_diagnostic read_wrapper_diagnostic(std::string_view log, bool preparing, bool details)
    {
        wrapper_diagnostic result;
        const std::string_view prefix = preparing ? "Prepare failed:" : "Play failed:";
        while (!log.empty())
        {
            const auto line = next_log_line(log);
            if (line.starts_with(task_log_prefix)) continue;
            if (line.starts_with(prefix)) result.message = line;
            else if (preparing && line.starts_with("accepted: ")) result.metadata_acceptances.emplace_back(line);
            else if (details && (line.find(": expected SHA-256 ") != line.npos ||
                line.ends_with(": unexpected file for this version") ||
                line.starts_with("sce_sys/param.json: ") || line.starts_with("sce_sys/playgo-chunk.dat: ")))
            {
                if (!result.prepare_details.empty()) result.prepare_details += '\n';
                result.prepare_details += line;
            }
        }
        return result;
    }

    play_file_failure describe_play_file_failure(std::string_view line, bool complete)
    {
        const bool at_start = line.starts_with(start_file_failure);
        if (!at_start && !line.starts_with(exit_file_failure)) return {};
        const auto prefix = at_start ? start_file_failure : exit_file_failure;
        play_file_failure result{std::string(prefix) + '.'};
        auto payload = line.substr(prefix.size());
        if (!payload.starts_with(':')) return {};
        const bool formatted = complete && payload.starts_with(": ") && file_check_text(line);
        if (payload.starts_with(": ")) payload.remove_prefix(2);
        auto body = payload;
        bool original_valid = at_start;
        if (!at_start)
        {
            const auto split = payload.rfind(", then press Play again. (side ");
            if (split == payload.npos) return result;
            body = payload.substr(0, split + retry_suffix.size());
            auto original = payload.substr(body.size() + 2);
            constexpr std::string_view side = "side ", exited = " exited with code ", see = ". See ";
            const auto separator = original.find(see);
            const auto number = side.size() + 1 + exited.size();
            if (separator == original.npos || separator <= number ||
                (!original.starts_with("side a exited with code ") && !original.starts_with("side b exited with code ")) ||
                !nonzero_decimal(original.substr(number, separator - number))) return result;
            result.message += " " + std::string(original.substr(0, separator)) + ".";
            original_valid = original.ends_with(')') && original.size() > separator + see.size() + 1 &&
                file_check_path(original.substr(separator + see.size(), original.size() - separator - see.size() - 1));
        }
        const std::string_view instruction = at_start
            ? ". Check that the drive is connected, or copy your complete PS5 app0 folder back to "
            : ". Copy your complete PS5 app0 folder back to ";
        const auto split = body.find(instruction);
        result.warning = formatted && original_valid && split != body.npos && body.ends_with(retry_suffix) &&
            body.size() > split + instruction.size() + retry_suffix.size() &&
            file_check_path(body.substr(split + instruction.size(), body.size() - split - instruction.size() - retry_suffix.size())) &&
            file_problems(body.substr(0, split), at_start);
        return result;
    }

    void play_file_check::append(std::string_view bytes)
    {
        constexpr std::size_t line_limit = 256 * 1024;
        constexpr std::string_view instruction =
            ". Parts of the game may look wrong, or it may close. To fix this, copy your complete PS5 app0 folder back to ";
        while (!bytes.empty())
        {
            const auto end = bytes.find('\n');
            const auto part = bytes.substr(0, end);
            const auto count = std::min(part.size(), line_limit - line_.size());
            line_.append(part.substr(0, count));
            overlong_ |= count != part.size();
            if (end == bytes.npos) break;
            auto line = std::string_view(line_);
            if (line.ends_with('\r')) line.remove_suffix(1);
            constexpr std::string_view game_prefix = "Game PID ";
            if (!game_pid_ && !overlong_ && line.starts_with(game_prefix))
            {
                const auto separator = line.find(". Log ", game_prefix.size());
                if (separator != line.npos && separator + 6 < line.size())
                {
                    DWORD pid{};
                    const auto last = line.data() + separator;
                    const auto parsed = std::from_chars(line.data() + game_prefix.size(), last, pid);
                    if (parsed.ec == std::errc{} && parsed.ptr == last) game_pid_ = pid;
                }
            }
            if (!warning_ && !overlong_ && line.starts_with(file_warning_prefix) && line.ends_with('.') &&
                file_check_text(line))
            {
                line.remove_prefix(file_warning_prefix.size());
                const auto split = line.find(instruction);
                warning_ = split != line.npos && line.size() > split + instruction.size() + 1 &&
                    file_check_path(line.substr(split + instruction.size(), line.size() - split - instruction.size() - 1)) &&
                    file_problems(line.substr(0, split));
            }
            else if (line.starts_with("Play failed:"))
            {
                auto failure = describe_play_file_failure(line, !overlong_);
                private_failure_ = std::move(failure.message);
                warning_ |= failure.warning;
            }
            line_.clear();
            overlong_ = false;
            bytes.remove_prefix(end + 1);
        }
    }

    std::optional<card_use_notice> read_play_card_notice(const fs::path& run, std::wstring_view mode,
        HANDLE wrapper_log) noexcept
    {
        try
        {
            if (mode != L"online") return std::nullopt;
            const auto leaf = play_log_leaf(play_log_prefix(wrapper_log, 256 * 1024), run, mode, false);
            if (leaf.empty()) return std::nullopt;
            const auto server = show23::input_paths::inspect(run / "logs" / leaf / "server.log", false, true, true);
            if (server.error != show23::input_paths::path_error::none || server.directory || server.links != 1)
                return std::nullopt;
            const auto file = server.pins.back().get();
            FILE_ATTRIBUTE_TAG_INFO attributes{};
            if (GetFileType(file) != FILE_TYPE_DISK ||
                !GetFileInformationByHandleEx(file, FileAttributeTagInfo, &attributes, sizeof(attributes)) ||
                (attributes.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) return std::nullopt;

            const auto text = play_log_prefix(file, 1024 * 1024);
            std::string_view lines = text;
            bool listening{};
            while (!lines.empty())
            {
                auto line = next_log_line(lines);
                if (server_log_message(line, "The imported cards could not be used: ") && file_check_text(line))
                    return describe_card_use_notice(line);
                if (server_log_message(line, "PPSA30630 listening on ") && file_check_text(line)) listening = true;
            }
            if (listening) return card_use_notice{};
        }
        catch (const std::exception&) {} // A log read must never interrupt Play.
        return std::nullopt;
    }

    play_diagnostic diagnose_managed_play(const fs::path& run, std::wstring_view mode, HANDLE wrapper_log,
        const FILETIME& started, const FILETIME& finished) noexcept
    {
        try
        {
            namespace paths = show23::input_paths;
            if (mode != L"online" && mode != L"offline") return play_diagnostic::none;
            const auto wrapper = bounded_play_log(wrapper_log, 256 * 1024);
            const auto leaf = play_log_leaf(wrapper, run, mode);
            if (leaf.empty()) return play_diagnostic::none;

            // Use only the validated leaf. The paths printed by the wrapper are corroboration.
            const auto folder = run / "logs" / leaf;
            const auto game = paths::inspect(folder / "a-game.log", false, true);
            if (game.error != paths::path_error::none || game.directory || game.links != 1 ||
                !fresh(game.pins[game.pins.size() - 2].get(), started, finished) ||
                !fresh(game.pins.back().get(), started, finished)) return play_diagnostic::none;
            const auto cache = paths::inspect(run / "_PipelineCache" / pipeline_manifest);
            if (cache.error != paths::path_error::none || cache.directory || cache.links != 1 ||
                !unchanged_since_launch(cache.pins.back().get(), started))
                return play_diagnostic::none;
            const auto stamp = paths::inspect(run / "preview26.json", false, true);
            if (stamp.error != paths::path_error::none || stamp.directory || stamp.links != 1 ||
                !packaged_preflight(stamp.pins.back().get(), started)) return play_diagnostic::none;
            const auto log = bounded_play_log(game.pins.back().get(), 2 * 1024 * 1024);
            if (local_manifest_failure(log, run)) return play_diagnostic::local_pipeline_manifest_unreadable;
        }
        catch (const std::exception&) {} // The original Play outcome remains available.
        return play_diagnostic::none;
    }

    std::optional<render_size> automatic_render_size(const utils::gpu::detection& card, const render_support& support)
    {
        if (!card.found) return std::nullopt;
        const auto wanted = card.dedicated_mib <= small_card_mib ? render_size::p900 :
            card.dedicated_mib <= medium_card_mib ? render_size::p1080 : render_size::full;
        constexpr std::array<int, render_sizes.size()> heights{2160, 1080, 900, 720};
        const auto target = heights[static_cast<unsigned>(wanted)];
        std::optional<render_size> best;
        for (unsigned index = 0; index < render_sizes.size(); ++index)
        {
            // Never pick a size the package marks experimental: the player can still choose one.
            if (!support.sizes[index] || support.experimental[index]) continue;
            const auto distance = std::abs(heights[index] - target);
            if (!best) { best = static_cast<render_size>(index); continue; }
            const auto current = heights[static_cast<unsigned>(*best)];
            const auto best_distance = std::abs(current - target);
            if (distance < best_distance || (distance == best_distance && heights[index] > current))
                best = static_cast<render_size>(index);
        }
        return best.value_or(render_size::full);
    }

    std::optional<render_size> first_render_size(const std::optional<std::string>& saved, const render_support& support,
        const bool requires_carry, const utils::gpu::detection& card)
    {
        if ((saved && parse_render_size(*saved)) || !support.recognized() || requires_carry ||
            std::ranges::count(support.sizes, true) < 2) return std::nullopt;
        return automatic_render_size(card, support);
    }

    std::optional<shadow_setting> parse_shadow_setting(const std::string_view value)
    {
        const auto found = std::ranges::find(shadow_settings, value);
        if (found == shadow_settings.end()) return std::nullopt;
        return static_cast<shadow_setting>(found - shadow_settings.begin());
    }

    shadow_choice resolve_shadows(const shadow_setting setting, const utils::gpu::detection& card)
    {
        shadow_choice choice;
        if (setting != shadow_setting::automatic)
        {
            choice.on = setting == shadow_setting::on;
            choice.reason = choice.on ? "launcher setting: on" : "launcher setting: off";
            return choice;
        }
        if (!card.found)
        {
            choice.reason = utils::gpu::printable("launcher auto: graphics card not detected (" + card.error + ")",
                max_shadow_reason);
            return choice;
        }
        choice.on = card.dedicated_mib <= light_shadow_card_mib;
        choice.reason = utils::gpu::printable("launcher auto: " + card.name + ", " + std::to_string(card.dedicated_mib) +
            " MB", max_shadow_reason);
        return choice;
    }

    std::vector<std::pair<std::wstring, std::wstring>> shadow_environment(const shadow_choice& choice)
    {
        return {{L"KYTY_SHADOW_SCALE", choice.on ? L"2" : L"0"},
            {L"KYTY_SHADOW_SCALE_REASON", utils::string::convert(utils::gpu::printable(choice.reason, max_shadow_reason))}};
    }

    std::optional<bool> parse_spread_lighting(const std::string_view value)
    {
        if (value == "on") return true;
        if (value == "off") return false;
        return std::nullopt;
    }

    bool saved_spread_lighting()
    {
        return parse_spread_lighting(utils::properties::load(spread_lighting_property).value_or("")).value_or(false);
    }

    const wchar_t* spread_lighting_environment(const bool offered, const bool enabled)
    {
        if (!offered) return nullptr;
        return enabled ? L"1" : L"0";
    }

    std::pair<std::wstring, std::wstring> player_name_environment(const std::string& name)
    {
        return {L"BB_USER_NAME", name.empty() ? L"Player" : utils::string::convert(name)};
    }

    std::pair<std::wstring, std::wstring> fullscreen_environment(const bool fullscreen)
    {
        return {L"ANYPS5_FULLSCREEN", fullscreen ? L"1" : L"0"};
    }

    namespace
    {
        namespace paths = show23::input_paths;

        std::string field(const rapidjson::Value& value, const char* name)
        {
            const auto item = value.FindMember(name);
            if (item == value.MemberEnd() || !item->value.IsString()) return {};
            return {item->value.GetString(), item->value.GetStringLength()};
        }

        std::optional<fs::path> child(const fs::path& root, const std::string_view relative, std::size_t maximum = 240)
        {
            if (!versions::safe_relative(relative, maximum)) return {};
            return paths::relative_child(root, utils::string::utf8_to_path(std::string(relative)));
        }
    }

    std::optional<std::vector<std::string>> read_metadata_acceptances(const fs::path& run)
    {
        const auto bytes = versions::read_record(run / "preview26.json", 1024 * 1024);
        rapidjson::Document doc;
        doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(bytes.data(), bytes.size());
        if (!doc.IsObject() || !doc.HasMember("inputs") || !doc["inputs"].IsObject()) return std::nullopt;
        const auto& inputs = doc["inputs"];
        const auto metadata = inputs.FindMember("dump_metadata");
        std::vector<std::string> lines;
        if (metadata == inputs.MemberEnd()) return lines;
        if (!metadata->value.IsObject()) return std::nullopt;

        std::map<std::string_view, std::string> ordered;
        const auto& entries = metadata->value;
        for (auto entry = entries.MemberBegin(); entry != entries.MemberEnd(); ++entry)
        {
            const std::string_view path{entry->name.GetString(), entry->name.GetStringLength()};
            const auto& item = entry->value;
            if (!versions::safe_relative(path) || !item.IsObject()) return std::nullopt;
            const auto hash = field(item, "sha256");
            auto acceptance = field(item, "acceptance");
            if (hash.size() != 64 || hash.find_first_not_of("0123456789abcdefABCDEF") != hash.npos ||
                acceptance.empty() || acceptance.find_first_of("\r\n\0", 0, 3) != acceptance.npos ||
                !ordered.try_emplace(path, std::move(acceptance)).second) return std::nullopt;
        }
        lines.reserve(ordered.size());
        for (auto& entry : ordered) lines.push_back(std::move(entry.second));
        return lines;
    }

    package read_package(const fs::path& root)
    {
        package result;
        const auto folder = paths::inspect(root);
        result.error = "Choose the extracted Show 26 package folder.";
        if (!folder.directory || folder.error != paths::path_error::none) return result;
        result.root = folder.path;
        const auto text = versions::read_record(result.root / "show26-package.json");
        rapidjson::Document doc;
        doc.Parse<rapidjson::kParseValidateEncodingFlag>(text.data(), text.size());
        if (!doc.IsObject()) return result;
        const auto format = doc.FindMember("format");
        const auto version = field(doc, "version");
        if (format == doc.MemberEnd() || !format->value.IsInt() || format->value.GetInt() != 1 ||
            !versions::valid_version(version)) return result;

        const auto python = child(result.root, field(doc, "python"));
        const auto prepare = child(result.root, field(doc, "prepare"));
        const auto play = child(result.root, field(doc, "play"));
        const auto sums = child(result.root, field(doc, "sums"));
        if (!python || !paths::inspect(*python).present)
        {
            result.error = "Python 3.12 or later is required. Choose a Show 26 package with its bundled Python.";
            return result;
        }
        result.error = "The Show 26 package manifest is incomplete or invalid.";
        const auto carry = doc.FindMember("carry_over");
        if (carry != doc.MemberEnd() && (!carry->value.IsUint() || carry->value.GetUint() != 1)) return result;
        if (python->filename() != L"python.exe" || !prepare || prepare->filename() != L"prepare26.py" ||
            !play || play->filename() != L"play26.py" || !sums || sums->filename() != L"SHA256SUMS.txt") return result;

        const auto index = paths::inspect(result.root / "set.json", true);
        const bool multipart = index.present && !index.directory && index.error == paths::path_error::none;
        result.error = "The Show 26 package checksum list is missing or unreadable.";
        std::string checksums, fingerprint;
        if (multipart)
        {
            const auto file = paths::inspect(*sums, false, true);
            if (file.error != paths::path_error::none || file.directory || file.links != 1 ||
                !file.length || file.length > max_inventory_bytes) return result;
            utils::cryptography::sha256::stream hash;
            hash.update(text.data(), text.size());
            std::array<char, 64 * 1024> bytes;
            for (std::uint64_t offset = 0; offset < file.length;)
            {
                const auto count = static_cast<std::size_t>((std::min<std::uint64_t>)(bytes.size(), file.length - offset));
                if (!paths::read_at(file.pins.back().get(), offset, std::span(bytes).first(count))) return result;
                hash.update(bytes.data(), count);
                offset += count;
            }
            fingerprint = hash.finish_hex();
        }
        else
        {
            checksums = versions::read_record(*sums, max_inventory_bytes);
            if (checksums.empty()) return result;
            fingerprint = versions::sha256(text + checksums);
        }
        return {result.root, *python, *prepare, *play, *sums, version, std::move(fingerprint),
            std::move(checksums), {}, carry != doc.MemberEnd(), multipart};
    }

    std::string verify_package(const package& runtime,
        const std::initializer_list<fs::path> additional_files)
    {
        if (!runtime.error.empty()) return runtime.error;
        constexpr auto malformed = "The Show 26 package checksum list is invalid.";
        std::set<std::string> checked;
        std::istringstream legacy(runtime.checksums);
        const auto sums = runtime.multipart ? paths::inspect(runtime.sums, false, true) : paths::location{};
        std::ifstream managed;
        utils::cryptography::sha256::stream combined;
        if (runtime.multipart)
        {
            if (sums.error != paths::path_error::none || sums.directory || sums.links != 1 ||
                sums.length > max_inventory_bytes) return malformed;
            managed.open(paths::extended(sums.path), std::ios::binary);
            if (!managed) return malformed;
            const auto descriptor = versions::read_record(runtime.root / "show26-package.json");
            combined.update(descriptor.data(), descriptor.size());
        }
        std::istream& lines = runtime.multipart ? static_cast<std::istream&>(managed) : legacy;
        std::string previous;
        for (std::string line; std::getline(lines, line);)
        {
            if (!runtime.multipart && line.ends_with('\r')) line.pop_back();
            if (line.size() < 67 || line[64] != ' ' || (line[65] != ' ' && line[65] != '*')) return malformed;
            const auto digest = utils::string::to_lower(line.substr(0, 64));
            if (digest.find_first_not_of("0123456789abcdef") != std::string::npos) return malformed;
            const auto relative = line.substr(66);
            if (runtime.multipart)
            {
                if (lines.eof() || line[65] != ' ' || !line.starts_with(digest) || relative <= previous ||
                    relative == "set.json" || relative == "SHA256SUMS.txt") return malformed;
                line += '\n';
                combined.update(line.data(), line.size());
                previous = relative;
            }
            const auto target = child(runtime.root, relative, runtime.multipart ? 32760 : 240);
            if (!target || !checked.insert(utils::string::to_lower(relative)).second) return malformed;
            const auto file = paths::inspect(*target, false, true);
            if (file.links != 1 || paths::sha256(file) != digest)
                return "Show 26 package file is missing or changed: " + relative;
        }
        const auto listed = [&](const fs::path& file)
        {
            return checked.contains(utils::string::to_lower(utils::string::convert(file.lexically_relative(runtime.root).generic_wstring())));
        };
        if (!listed(runtime.python) || !listed(runtime.prepare) || !listed(runtime.play) ||
            !std::ranges::all_of(additional_files, listed))
            return "The Show 26 package checksum list omits a required file.";
        if (runtime.multipart)
        {
            if (!lines.eof() || combined.finish_hex() != runtime.fingerprint || !checked.contains("show26-package.json"))
                return malformed;
            std::error_code error;
            for (fs::recursive_directory_iterator it(paths::extended(runtime.root), error), end;
                !error && it != end; it.increment(error))
            {
                const auto attrs = GetFileAttributesW(it->path().c_str());
                if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
                    return "The Show 26 set contains a redirected file or folder.";
                if (attrs & FILE_ATTRIBUTE_DIRECTORY) continue;
                const auto name = utils::string::convert(it->path().lexically_relative(
                    paths::extended(runtime.root)).generic_wstring());
                if (name != "set.json" && name != "SHA256SUMS.txt" && !checked.contains(utils::string::to_lower(name)))
                    return "The Show 26 set contains an unexpected file: " + name;
            }
            if (error) return "Could not verify the files in the Show 26 set.";
        }
        return {};
    }
}
