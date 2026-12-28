#include "std_include.hpp"
#include "launch.hpp"

#include "show23/input_paths.hpp"

#include <array>
#include <atomic>
#include <chrono>

namespace outside
{
    namespace
    {
        namespace paths = show23::input_paths;

        constexpr std::size_t kept_logs = 5;

        struct choice
        {
            std::string_view name;
            std::string play_settings::* value;
            std::vector<std::string_view> allowed;
        };

        const std::vector<choice>& known_choices()
        {
            static const std::vector<choice> values{
                {"window", &play_settings::window, {"window", "fullscreen"}},
                {"resolution", &play_settings::resolution, {"720p", "900p", "1080p", "1440p", "4k"}},
                {"vsync", &play_settings::vsync, {"on", "off"}},
                {"frameLimit", &play_settings::frame_limit, {"on", "off"}},
                {"filtering", &play_settings::filtering, {"0", "2", "4", "8", "16"}},
                {"fastGeometry", &play_settings::fast_geometry, {"on", "off"}},
            };
            return values;
        }

        bool ready(const fs::path& path)
        {
            const auto folder = paths::ensure_directory(path);
            return folder.directory && folder.error == paths::path_error::none;
        }

        // play-20261224-101500-1234-1.log, and the oldest ones removed. The last number tells two starts in
        // the same second apart; support/log_bundle.hpp groups runs by this ending.
        fs::path next_log(const fs::path& folder)
        {
            for (const auto* kind : {L"play-", L"server-"})
            {
                std::vector<fs::path> old;
                std::error_code error;
                for (fs::directory_iterator entry(folder, error), end; !error && entry != end; entry.increment(error))
                {
                    const auto file = entry->path().filename().native();
                    if (file.starts_with(kind) && file.ends_with(L".log") && entry->is_regular_file(error)) old.push_back(entry->path());
                }
                std::ranges::sort(old);
                for (std::size_t i = 0; i + kept_logs - 1 < old.size(); ++i) fs::remove(old[i], error);
            }
            static std::atomic_uint serial{};
            SYSTEMTIME now{};
            GetSystemTime(&now);
            return folder / std::format("play-{:04}{:02}{:02}-{:02}{:02}{:02}-{}-{}.log", now.wYear, now.wMonth, now.wDay, now.wHour,
                                        now.wMinute, now.wSecond, GetCurrentProcessId(), ++serial);
        }

        // Whether the log has a line that starts with "ERROR:". Only its first megabyte is read: the
        // program reports these errors before the game starts.
        bool has_error_line(const fs::path& log)
        {
            const auto file = paths::inspect(log, false, true, true);
            if (file.error != paths::path_error::none || !file.length) return false;
            std::string text(static_cast<std::size_t>((std::min)(file.length, std::uint64_t{1024 * 1024})), '\0');
            return paths::read_at(file.pins.back().get(), 0, text) && (text.starts_with("ERROR:") || text.find("\nERROR:") != text.npos);
        }

        struct window_search
        {
            const show23::child_process* program;
            bool found;
        };

        BOOL CALLBACK close_window(const HWND window, const LPARAM data)
        {
            auto& search = *reinterpret_cast<window_search*>(data);
            DWORD pid{};
            GetWindowThreadProcessId(window, &pid);
            if (pid && pid == search.program->id() && IsWindowVisible(window))
            {
                search.found = true;
                PostMessageW(window, WM_CLOSE, 0, 0);
            }
            return TRUE;
        }
    }

    bool set_choice(play_settings& settings, const std::string_view name, const std::string_view value)
    {
        for (const auto& known : known_choices())
        {
            if (known.name != name) continue;
            if (std::ranges::find(known.allowed, value) == known.allowed.end()) return false;
            settings.*known.value = value;
            return true;
        }
        return false;
    }

    std::vector<std::pair<std::string, std::string>> choices(const play_settings& settings)
    {
        std::vector<std::pair<std::string, std::string>> result;
        for (const auto& known : known_choices()) result.emplace_back(known.name, settings.*known.value);
        return result;
    }

    std::vector<std::wstring> arguments(const play_request& request)
    {
        const auto& chosen = request.settings;
        const auto wide = [](const std::string& text) { return std::wstring(text.begin(), text.end()); };
        std::vector<std::wstring> result{
            L"--game=" + request.game.native(), L"--eboot=" + request.eboot.native(), L"--data=" + request.saves.native(),
            chosen.window == "fullscreen" ? L"--fullscreen" : L"--windowed",
            L"--resolution=" + wide(chosen.resolution)};
        const bool unlocked = request.has_frame_limit && chosen.frame_limit == "off";
        // Without a frame limit the program turns VSync off by itself.
        if (unlocked) result.emplace_back(L"--unlock-fps");
        else if (chosen.vsync == "off")
        {
            result.emplace_back(L"--vsync=off");
            if (request.has_frame_limit) result.emplace_back(L"--flip-pacing=adaptive"); // stays at 60 without VSync
        }
        if (chosen.filtering != "8") result.push_back(L"--aniso=" + wide(chosen.filtering));
        if (chosen.fast_geometry == "off") result.emplace_back(L"--edge-hle=off");
        return result;
    }

    std::vector<show23::environment_entry> environment(const play_request& request)
    {
        std::vector<show23::environment_entry> result{{L"RSX_SHADER_CACHE_DIR", (request.cache / "shaders").native()},
                                                      {L"RSX_PSO_CACHE_DIR", (request.cache / "pipelines").native()}};
        // With an image the program would create its empty folders three levels above EBOOT.ELF. This is its own
        // name for a folder "vfs" in the working folder, and that is the saves folder.
        if (request.image) result.push_back({L"PS3_VFS_ROOT", L"vfs"});
        return result;
    }

    const std::vector<std::wstring>& ignored_prefixes()
    {
        static const std::vector<std::wstring> values{L"PS3_", L"PS3RECOMP_", L"MLB15_", L"MLB16_", L"RECOMPLAUNCHER", L"RSX_", L"D3D12_",
                                                      L"GCM_", L"SPU_", L"SPURS_", L"EDGE_HLE", L"FS_"};
        return values;
    }

    const char* name(const play_end value)
    {
        return std::array{"finished", "stopped", "memory", "eboot", "copy", "unexpected", "library", "extra", "savesBusy", "launch", "files"}[static_cast<std::size_t>(value)];
    }

    game_data look_at_game_data(const fs::path& game, const fs::path& saves, const std::string_view title_id)
    {
        // Asks for the size without opening the file for reading: the game is writing it.
        const auto size = [](const fs::path& path) -> std::optional<std::uint64_t>
        {
            WIN32_FILE_ATTRIBUTE_DATA info{};
            if (!GetFileAttributesExW(paths::extended(path).c_str(), GetFileExInfoStandard, &info) || (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                return std::nullopt;
            return (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
        };
        const auto target = saves / "dev_hdd0" / "game" / (std::string(title_id) + "_R") / "USRDIR";
        game_data result;
        for (const auto* name : {"MLBPS3_GD.WAD", "MLBPS3_EXT.WAD"})
        {
            const auto whole = size(game / "PS3_GAME" / "USRDIR" / name);
            if (!whole || !*whole) continue;
            result.total += *whole;
            // The program deletes a copy of another size at its next start, so a longer one counts as none.
            const auto there = size(target / name).value_or(0);
            if (there > *whole) continue;
            result.done += there;
            result.copying |= there && there < *whole;
        }
        return result;
    }

    bool will_add_files(const fs::path& game)
    {
        const auto there = [&](const char* name)
        {
            const auto attributes = GetFileAttributesW(paths::extended(game / "PS3_GAME" / "USRDIR" / name).c_str());
            return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
        };
        return (there("SPECIALWAD.SDAT") && !there("SPECIALWAD.SDAT.dec")) ||
            (there("SPECIALWADHDR.SDAT") && !there("SPECIALWADHDR.SDAT.dec"));
    }

    play_end classify(const std::uint32_t code, const bool error_line)
    {
        if (!code) return play_end::finished;
        if (error_line && code == 1) return play_end::memory;
        if (error_line && code == 2) return play_end::eboot;
        if (error_line && code == 3) return play_end::copy;
        return play_end::unexpected;
    }

    saves_check check_saves(const fs::path& folder)
    {
        const auto named = [](const fs::path& path)
        {
            const auto name = path.filename().u8string();
            return std::string(name.begin(), name.end());
        };
        saves_check busy;
        const auto unreadable = [&](const fs::path& path)
        {
            if (busy.found.empty()) busy = {play_end::savesBusy, named(path)};
        };
        std::error_code error;
        for (fs::directory_iterator entry(paths::extended(folder), error), end; !error && entry != end; entry.increment(error))
        {
            const auto& path = entry->path();
            const auto attributes = GetFileAttributesW(path.c_str());
            if (attributes != INVALID_FILE_ATTRIBUTES)
            {
                if (attributes & FILE_ATTRIBUTE_REPARSE_POINT) return {play_end::library, named(path)};
                if (attributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            }
            for (const auto* extension : {L".dll", L".exe", L".com", L".drv", L".ocx", L".cpl", L".sys", L".local", L".manifest"})
                if (CompareStringOrdinal(path.extension().c_str(), -1, extension, -1, TRUE) == CSTR_EQUAL) return {play_end::library, named(path)};
            // A library can carry any name. A file that can't be read now isn't trusted either.
            const paths::handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                                 OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            char start[2]{};
            DWORD size{};
            if (!file || !ReadFile(file.get(), start, sizeof(start), &size, nullptr)) unreadable(path);
            else if (size == 2 && start[0] == 'M' && start[1] == 'Z') return {play_end::library, named(path)};
        }
        if (error) unreadable(folder);
        return busy;
    }

    play_result play(const play_request& request, const play_options& options)
    {
        const auto stopped = [&] { return options.stop && options.stop(); };
        if (!ready(request.saves) || !ready(request.cache / "shaders") || !ready(request.cache / "pipelines") || !ready(request.logs))
            return {play_end::files};
        const auto log = next_log(request.logs);
        SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
        const paths::handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr));
        const paths::handle output(CreateFileW(paths::extended(log).c_str(), FILE_APPEND_DATA | SYNCHRONIZE, FILE_SHARE_READ, &inherit,
                                               CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!input || !output) return {play_end::files};
        // The pin keeps the checked program unchanged until Windows has loaded it.
        const auto program = paths::inspect(request.program, false, true);
        if (program.error != paths::path_error::none || program.directory) return {play_end::files};
        if (stopped()) return {play_end::stopped, 0, log};

        // Whatever is wrong with the server, the rest of the game works without it. It ends when this function does.
        running_server server;
        bool serving{};
        // The last thing the game told the server may still be on its way to the disk.
        const auto finish_serving = [&] { if (serving) Sleep(1000); };
        auto given = arguments(request);
        if (request.server)
        {
            const auto data = request.saves / "local-server";
            const bool kept = keep_progress(data / "progress", data / "progress-copies");
            const auto problem = server.start({*request.server, request.version, request.program.parent_path(), request.game, request.image, data,
                                               request.logs / (L"server-" + log.filename().native().substr(5)), request.read_image, options.untouched}, options.stop);
            if (problem == "cancelled") return {play_end::stopped, 0, log};
            serving = problem.empty();
            if (options.served) options.served(problem, kept);
            given.insert(given.end(), server.game_arguments().begin(), server.game_arguments().end());
        }

        if (request.server && options.untouched && !options.untouched()) return {play_end::extra, 0, log};
        // As late as possible, right before the start.
        if (auto saves = check_saves(request.saves); saves.end != play_end::finished) return {saves.end, 0, log, std::move(saves.found)};
        show23::child_process child;
        const auto variables = environment(request);
        // The working folder is the saves folder: whatever the program writes beside itself survives an update.
        if (!child.start_filtered(program.path, request.saves, given, input.get(), output.get(), true, variables, ignored_prefixes()))
            return {play_end::launch, GetLastError(), log};
        if (options.started) options.started();
        while (child.running() && !stopped()) Sleep(50);
        if (child.running())
        {
            // Ask first, so that the game can finish what it is writing.
            window_search search{&child, false};
            EnumWindows(close_window, reinterpret_cast<LPARAM>(&search));
            const auto end = std::chrono::steady_clock::now() + (search.found ? options.close_wait : std::chrono::milliseconds(0));
            while (child.running() && std::chrono::steady_clock::now() < end) Sleep(50);
            child.stop();
            finish_serving();
            return {play_end::stopped, 0, log};
        }
        const auto code = child.exit_code().value_or(0);
        child.stop();
        finish_serving();
        return {classify(code, code && has_error_line(log)), code, log};
    }
}
