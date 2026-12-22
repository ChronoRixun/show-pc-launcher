#include "std_include.hpp"
#include "start_over.hpp"

#include "show23/card_import.hpp"
#include "show23/child_process.hpp"
#include "show23/server_paths.hpp"
#include "updater/part_store.hpp"

#include <utils/logger.hpp>
#include <utils/named_mutex.hpp>
#include <utils/string.hpp>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <mutex>
#include <utility>

namespace start_over
{
    namespace
    {
        namespace fs = std::filesystem;
        namespace paths = show23::input_paths;
        using namespace std::chrono_literals;
        constexpr std::size_t output_limit = 64 * 1024;
        std::atomic<const char*> active{};

        fs::path server_folder(const fs::path& install)
        {
            return install / "data/profiles/default/server";
        }

        std::string_view view(const rapidjson::Value& value)
        {
            return {value.GetString(), value.GetStringLength()};
        }

        bool safe_text(std::string_view text, std::size_t limit)
        {
            if (text.empty() || text.size() > limit || text.find_first_not_of(' ') == text.npos ||
                text.find_first_of("/\\") != text.npos) return false;
            return std::ranges::none_of(utils::string::convert(std::string(text)), [](wchar_t ch)
            {
                return ch < 32 || (ch >= 127 && ch <= 159) || ch == 0x2028 || ch == 0x2029;
            });
        }

        bool known_backup(std::string_view name, std::string_view stem)
        {
            if (!name.starts_with(stem) || !name.ends_with(".json")) return false;
            name.remove_prefix(stem.size());
            name.remove_suffix(5);
            for (const std::string_view copy : {".previous", ".backup", ".unsaved"})
                if (name.starts_with(copy)) { name.remove_prefix(copy.size()); break; }
            constexpr std::string_view prefix = ".before-reset-";
            if (!name.starts_with(prefix)) return false;
            name.remove_prefix(prefix.size());
            return name.size() == 15 && name[8] == '-' &&
                name.substr(0, 8).find_first_not_of("0123456789") == name.npos &&
                name.substr(9).find_first_not_of("0123456789") == name.npos;
        }

        result invoke(const fs::path& python, const fs::path& directory, std::span<const std::wstring> args,
                      std::span<const show23::environment_entry> environment, std::wstring_view ignored_prefix,
                      std::string_view game, std::string_view stem, const fs::path& folder, std::stop_token stop,
                      std::chrono::milliseconds limit = 30s)
        {
            auto answer = [&]() -> result
            {
                if (stop.stop_requested()) return {};
                SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
                HANDLE read{}, write{};
                if (!CreatePipe(&read, &write, &inherit, 0)) return {};
                const paths::handle reader(read);
                paths::handle writer(write);
                const paths::handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                    &inherit, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
                // The server's structured reply is the only output that can enter launcher logs.
                const paths::handle errors(CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                    &inherit, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
                show23::child_process child;
                const auto deadline = std::chrono::steady_clock::now() + limit;
                if (!input || !errors || !child.start(python, directory, args, input.get(), writer.get(),
                    errors.get(), true, environment, ignored_prefix)) return {};
                writer = {};
                std::string output;
                std::array<char, 4096> bytes{};
                while (!stop.stop_requested() && std::chrono::steady_clock::now() < deadline)
                {
                    // Check exit first so a process that just wrote and exited cannot lose its final bytes.
                    const auto code = child.exit_code();
                    DWORD ready{};
                    if (!PeekNamedPipe(reader.get(), nullptr, 0, nullptr, &ready, nullptr))
                    {
                        if (GetLastError() == ERROR_BROKEN_PIPE)
                        {
                            if (code) return parse_answer(output, code, stem);
                            Sleep(25);
                            continue;
                        }
                        break;
                    }
                    if (ready)
                    {
                        if (ready > output_limit - output.size()) break;
                        DWORD count{};
                        if (!ReadFile(reader.get(), bytes.data(), std::min(ready, static_cast<DWORD>(bytes.size())),
                            &count, nullptr)) break;
                        output.append(bytes.data(), count);
                    }
                    else Sleep(25);
                }
                child.stop();
                return {};
            }();
            answer.folder = folder;
            utils::logger::write("{} start-over: {}", game,
                answer.log_line.empty() ? answer.status : answer.log_line);
            return answer;
        }
    }

    bool supports_game(std::string_view game) { return game == "show20" || game == "show23" || game == "show24"; }
    bool busy() { return active.load() != nullptr; }
    bool busy_for(std::string_view game)
    {
        const auto current = active.load();
        return current && game == current;
    }

    bool begin(const char* game)
    {
        const char* idle{};
        return active.compare_exchange_strong(idle, game);
    }

    void finish() { active = nullptr; }

    fs::path progress_folder(std::string_view game, const fs::path& install)
    {
        return game == "show20" ? server_folder(install) / "profiles" : server_folder(install);
    }

    std::vector<std::wstring> show20_command(const fs::path& script, const fs::path& install)
    {
        return {L"-B", L"-X", L"utf8", L"-u", script.native(), L"start-over", L"--json",
            server_folder(install).native(), L"--profile", L"player"};
    }

    // -B: no bytecode files in the installed runtime, whose files Verify Files and Restore compare.
    std::vector<std::wstring> show23_command(const fs::path& script, const fs::path& install)
    {
        return {L"-B", L"-X", L"utf8", L"-u", script.native(), L"start-over", L"--json", L"--install", install.native()};
    }

    std::vector<std::wstring> show24_command(const fs::path& script, const fs::path& install)
    {
        return {L"-B", L"-X", L"utf8", L"-u", script.native(), L"start-over", L"--json", L"--install", install.native()};
    }

    std::vector<std::wstring> show26_command(const fs::path& script, const fs::path& run)
    {
        return {L"-E", L"-s", L"-B", L"-u", L"-X", L"utf8", script.native(),
            L"--run", run.native(), L"start-over", L"--json"};
    }

    result parse_answer(std::string_view output, std::optional<unsigned long> exit_code, std::string_view stem)
    {
        if (!exit_code || *exit_code > 1 || output.empty() || output.size() > output_limit) return {};
        if (output.ends_with('\n'))
        {
            output.remove_suffix(1);
            if (output.ends_with('\r')) output.remove_suffix(1);
        }
        if (output.empty() || output.find_first_of(std::string_view("\r\n\0", 3)) != output.npos) return {};
        rapidjson::Document doc;
        doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(output.data(), output.size());
        if (doc.HasParseError() || !doc.IsObject() || doc.MemberCount() != 6) return {};
        for (const auto* key : {"schema", "command", "ok", "error", "kept", "nothing_to_reset"})
            if (!doc.HasMember(key)) return {};
        if (!doc["schema"].IsUint() || doc["schema"].GetUint() != 1 ||
            !doc["command"].IsString() || view(doc["command"]) != "start-over" ||
            !doc["ok"].IsBool() || !doc["kept"].IsArray() || !doc["nothing_to_reset"].IsBool()) return {};
        const auto ok = doc["ok"].GetBool();
        const auto empty = doc["nothing_to_reset"].GetBool();
        const auto& error = doc["error"];
        const auto& kept = doc["kept"];
        if (ok != (*exit_code == 0) || (ok && (!error.IsNull() || empty != kept.Empty())) ||
            (!ok && (empty || !error.IsString() || !safe_text(view(error), 512)))) return {};
        if (!ok)
        {
            const auto reason = view(error);
            for (std::size_t i = 1; i + 1 < reason.size(); ++i)
                if (reason[i] == ':' && reason[i + 1] != ' ' &&
                    ((reason[i - 1] >= 'A' && reason[i - 1] <= 'Z') || (reason[i - 1] >= 'a' && reason[i - 1] <= 'z')))
                    return {};
        }
        bool known = true;
        for (const auto& item : kept.GetArray())
        {
            if (!item.IsString()) return {};
            const auto name = view(item);
            if (!safe_text(name, 255) || name.find_first_of(":*?\"<>|") != name.npos ||
                name.ends_with('.') || name.ends_with(' ')) return {};
            known &= known_backup(name, stem);
        }
        if (!known) doc.RemoveMember("kept");
        rapidjson::StringBuffer line;
        rapidjson::Writer writer(line);
        doc.Accept(writer);
        return {ok ? empty ? "nothingToReset" : "done" : "error",
            ok ? std::string{} : std::string(view(doc["error"])), {}, std::string(line.GetString(), line.GetSize())};
    }

    result run_ps4(const games::game_descriptor& game, const fs::path& install, std::stop_token stop)
    {
        const std::string_view key = game.key;
        const auto folder = progress_folder(key, install);
        const utils::named_mutex setup_mutex(game.setup_mutex);
        const std::unique_lock setup(setup_mutex, std::try_to_lock);
        if (!setup) return {"busy", {}, folder};
        const parts::runtime_lease lease(install, true);
        if (!lease) return {lease.busy() ? "busy" : "unconfirmed", {}, folder};
        const show23::activity_lock activity(show23::activity::manual, {}, game);
        if (!activity) return {"busy", {}, folder};
        const auto runtime = parts::read_runtime(install);
        if (!supports_game(key) || !parts::supports_start_over(runtime)) return {"unavailable"};
        if (parts::runtime_has_process(runtime)) return {"busy", {}, folder};
        auto server = show23::server_paths(parts::component_folder(runtime, parts::id::server), game);
        if (key == "show20") server.script.replace_filename("launcher_server.py");
        const auto python = paths::inspect(server.python, false, true);
        const auto script = paths::inspect(server.script, false, true);
        if (python.error != paths::path_error::none || python.directory ||
            script.error != paths::path_error::none || script.directory)
        {
            utils::logger::write("{} start-over: server entry point or interpreter unavailable", key);
            return {"unconfirmed", {}, folder};
        }
        const auto args = key == "show20" ? show20_command(script.path, install) :
            key == "show23" ? show23_command(script.path, install) : show24_command(script.path, install);
        std::vector<show23::environment_entry> environment;
        for (const auto& [name, value] : game.server_environment) environment.emplace_back(name, value);
        return invoke(python.path, script.path.parent_path(), args, environment,
            game.server_ignored_prefix ? game.server_ignored_prefix : L"", game.key,
            key == "show20" ? "player" : "state", folder, stop);
    }

    result run_show26(const fs::path& python, const fs::path& script, const fs::path& root,
                      const fs::path& run, std::stop_token stop, std::chrono::milliseconds limit)
    {
        return invoke(python, root, show26_command(script, run), {}, L"PYTHON", "show26", "dd-state", run, stop, limit);
    }
}
