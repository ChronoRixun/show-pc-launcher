#include "std_include.hpp"
#include <brand.hpp>
#include "cef/cef_ui.hpp"
#include "commands/commands.hpp"
#include "commands/show26_preview.hpp"
#include "games/dry_run.hpp"
#include "games/game.hpp"
#include "games/show24/online.hpp"
#include "games/show26.hpp"
#include "games/selftest.hpp"
#include "show23/shortcuts.hpp"
#include "updater/launcher_update.hpp"
#include "versioned_start.hpp"
#include "show23/child_process.hpp"
#include "show23/card_import.hpp"
#include "show23/play_session.hpp"
#include "show23/server_paths.hpp"
#include "updater/game_channel.hpp"
#include "updater/part_store.hpp"
#include "updater/preload_stable.hpp"
#include "updater/release_source.hpp"
#include "test_hooks/test_env.hpp"
#include "show23/game_record.hpp"
#include <versions/records.hpp>
#include <versions/update_fixture.hpp>
#include <utils/finally.hpp>
#ifdef LAUNCHER_UPDATE_FIXTURE
#include <utils/http.hpp>
#endif
#include <versions/instance.hpp>

#include <utils/flags.hpp>
#include <utils/named_mutex.hpp>
#include <utils/properties.hpp>
#include <utils/property_keys.hpp>
#include <utils/io.hpp>
#include <utils/logger.hpp>
#include <utils/nt.hpp>
#include <utils/test_instance.hpp>

#include <crtdbg.h>
#include <shellapi.h>
#include <thread>

namespace
{
    void set_working_directory()
    {
        const auto appdata = utils::properties::get_appdata_path();

        std::filesystem::create_directories(appdata / "data" / "logs");

        std::filesystem::current_path(appdata);
    }

    void enable_dpi_awareness()
    {
        const utils::nt::library user32{"user32.dll"};

        const auto set_dpi_awareness_context = user32
            ? user32.get_proc<BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT)>("SetProcessDpiAwarenessContext")
            : nullptr;

        // Minimum: Windows 10, version 1703
        if (set_dpi_awareness_context)
        {
            set_dpi_awareness_context(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
            return;
        }

        const utils::nt::library shcore{"shcore.dll"};

        const auto set_dpi_awareness = shcore
            ? shcore.get_proc<HRESULT(WINAPI*)(PROCESS_DPI_AWARENESS)>("SetProcessDpiAwareness")
            : nullptr;

        // Minimum: Windows 8.1
        if (set_dpi_awareness)
        {
            set_dpi_awareness(PROCESS_PER_MONITOR_DPI_AWARE);
            return;
        }

        // Call vista function if nothing else was not resolved
        SetProcessDPIAware();
    }

    bool remove_data_root(const std::filesystem::path& root)
    {
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
        return !std::filesystem::exists(root, ec);
    }

    // Finishes a Settings data move: the new root carries the move marker, the old root gets deleted.
    void remove_previous_data_root()
    {
        const auto current = utils::properties::get_appdata_path();
        const auto move_marker = utils::properties::get_move_marker(current);

        std::error_code ec;
        if (!std::filesystem::exists(move_marker, ec)) return;

        const auto previous = utils::properties::is_portable() ? utils::properties::get_local_root() : utils::properties::get_portable_root();
        const bool can_delete = !utils::io::is_inside_folder(previous, current) &&
                                !utils::io::is_inside_folder(current, previous);

        std::thread([previous, move_marker, can_delete]
        {
            // The old instance's CEF subprocesses hold files open for a few seconds after it exits.
            auto done = !can_delete;
            for (auto attempt = 0; !done && attempt < 15; ++attempt)
            {
                done = remove_data_root(previous);
                if (!done) std::this_thread::sleep_for(1s);
            }

            if (done)
            {
                utils::io::remove_file(move_marker);
            }
        }).detach();
    }

    utils::named_mutex& singleton_mutex()
    {
        static utils::named_mutex mutex{versioned_start::layout() ? versions::launcher_mutex_name : versions::bootstrap_mutex_name};
        return mutex;
    }

    bool try_become_singleton()
    {
        return singleton_mutex().try_lock(3s);
    }

    bool is_subprocess()
    {
        return utils::flags::has_flag("-" LAUNCHER_BRAND_SUBPROCESS_SWITCH);
    }

    void run_watchdog()
    {
        std::thread([]()
        {
            const auto parent = utils::nt::get_parent_pid();
            if (utils::nt::wait_for_process(parent))
            {
                std::this_thread::sleep_for(3s);
                utils::nt::terminate();
            }
        }).detach();
    }

    std::filesystem::path browser_path(const std::filesystem::path& data)
    {
        const auto& layout = versioned_start::layout();
        return (layout ? layout.release : data / "data") / "cef" / CONFIG_NAME;
    }

    int run_subprocess(const utils::nt::library& process, const std::filesystem::path& path)
    {
        const cef::cef_ui cef_ui{process, path, browser_path(path)};
        return cef_ui.run_process();
    }

    void show_window(const utils::nt::library& process, const std::filesystem::path& path)
    {
        cef::cef_ui cef_ui{process, path, browser_path(path)};
        commands::register_all_commands(cef_ui);
        const auto& layout = versioned_start::layout();
        cef_ui.create(layout ? layout.release / "ui" : path / "data" / "launcher-ui", "main.html");
        if (!utils::test_instance::active()) versioned_start::set_taskbar_target(cef_ui.get_window());

        cef::cef_ui::work();
        commands::stop_workers();
        launcher_update::stop();
    }

    enum class manual_action { setup, play, import_cards, update_runtime };

    int run_manual(manual_action action)
    {
        AttachConsole(ATTACH_PARENT_PROCESS);
        const auto error = [](std::string_view message)
        {
            const auto text = std::string(message) + "\r\n";
            DWORD written{};
            WriteFile(GetStdHandle(STD_ERROR_HANDLE), text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
            return 1;
        };
        const auto& layout = versioned_start::layout();
        if (!layout) return error("Extract the entire launcher ZIP before using the manual commands.");
        const auto bundle_root = game_channel::select_bundle(games::show23, layout.release);
        int count{};
        const auto args = CommandLineToArgvW(GetCommandLineW(), &count);
        if (!args) return 1;
        const auto release = utils::finally([&] { LocalFree(args); });
        if (utils::test_instance::active())
        {
            // The matrix adds its launcher flags after the manual command's operands.
            auto remaining = (std::min)(count, 3);
            for (int i = remaining; i < count; ++i)
            {
                const std::wstring_view value(args[i]);
                if (value == L"-test-instance") { ++i; continue; }
                if (value == L"-portable" || value == L"--update-fixture") continue;
                args[remaining++] = args[i];
            }
            count = remaining;
        }
        if (count < 3 || !*args[2]) return error("Choose an install folder.");
        const auto install = std::filesystem::absolute(args[2]).lexically_normal();
        if (!show23::is_local_path(install)) return error("Choose a local install folder.");
        const auto version = launcher_update::running_version();

        const auto duplicate = [](DWORD stream)
        {
            HANDLE result{};
            DuplicateHandle(GetCurrentProcess(), GetStdHandle(stream), GetCurrentProcess(), &result,
                0, TRUE, DUPLICATE_SAME_ACCESS);
            return show23::input_paths::handle(result);
        };
        const auto input = duplicate(STD_INPUT_HANDLE), output = duplicate(STD_OUTPUT_HANDLE);
        bool hidden = false;
#ifdef LAUNCHER_UPDATE_FIXTURE
        hidden = !utils::http::fixture_origin().empty() &&
            versions::plain_path(layout.versions.parent_path() / "fixture-mode");
#endif
        const auto launch = [&](const parts::installed_runtime& runtime, const std::vector<std::wstring>& arguments)
        {
            const auto server = show23::server_paths(parts::component_folder(runtime, parts::id::server));
            show23::child_process child;
            if (!input || !output || !child.start(server.python, server.script.parent_path(), arguments,
                                                   input.get(), output.get(), hidden))
                return error("Could not start the manual command.");
            while (child.running()) Sleep(100);
            const auto code = child.exit_code().value_or(1);
            return child.stop() ? static_cast<int>(code) : 1;
        };
        const auto manual_script = [](const parts::installed_runtime& runtime)
        {
            const auto& files = runtime.manifests[parts::index(parts::id::server)]->files;
            return std::ranges::any_of(files, [](const auto& file) { return file.path == "manual_mode.py"; }) ?
                parts::component_folder(runtime, parts::id::server) / "manual_mode.py" : std::filesystem::path{};
        };
        if (action == manual_action::setup)
        {
            if (count < 4 || count > 5) return error("Choose an unpacked base folder and an optional update folder.");
            const auto bundle = parts::read_runtime(bundle_root);
            std::string details;
            if (!parts::verify_play_runtime(bundle, version, details)) return error(details);
            const auto script = manual_script(bundle);
            if (script.empty()) return error("The bundle is missing its manual setup script.");
            std::vector<std::wstring> command{L"-B", L"-X", L"utf8", L"-u", script.native(),
                                              L"setup", install.native(), L"--base", args[3]};
            if (count == 5) command.insert(command.end(), {L"--update", args[4]});
            {
                const parts::runtime_lease lease(install, true, "manual setup");
                if (!lease) return error("The game runtime is in use or its lock cannot be opened.");
                const auto status = parts::inspect_bundled_runtime(bundle_root, install, version, games::show23.server_files);
                if (!status.fresh) return error("Choose a fresh install folder for manual setup.");
                if (const auto code = launch(bundle, command); code) return code;
            }
            if (!parts::stage_bundled_runtime(bundle_root, install, version, games::show23.server_files))
                return error("The game folders were recorded, but the bundled runtime could not be installed.");
            return 0;
        }

        const auto game_record = show23::input_paths::inspect(show23::game_directory(install) / games::show23.record_file);
        if (!game_record.present || game_record.directory || game_record.error != show23::input_paths::path_error::none)
            return error("Run setup for this install folder first.");
        if (action == manual_action::update_runtime)
        {
            const auto rollback = count == 4 && std::wstring_view(args[3]) == L"--rollback";
            if (count != 3 && !rollback) return error("Give an install folder and optional --rollback.");
            const auto result = parts::change_runtime(bundle_root, install, version, games::show23.server_files,
                rollback ? parts::runtime_change::rollback : parts::runtime_change::update);
            if (result == "in-use") return error("Stop Play and close card import before changing the runtime.");
            return result.empty() ? 0 : error(result);
        }
        if (!parts::stage_bundled_runtime(bundle_root, install, version, games::show23.server_files))
            return error(game_channel::inspect(games::show23, layout.release, install, version).message);
        const parts::runtime_lease lease(install, false);
        if (!lease) return error("The game runtime is in use or its lock cannot be opened.");
        const auto runtime = parts::read_runtime(install);
        std::string details;
        if (!parts::verify_play_runtime(runtime, version, details)) return error(details);
        const show23::activity_lock activity;
        if (!activity) return error("Close the active game session or card import before continuing.");
        if (action == manual_action::import_cards)
        {
            if (count != 3) return error("Give one install folder for card import.");
            if (!show23::local_server_ports_available()) return error("The local server is already running or its ports are unavailable.");
            const auto server = show23::server_paths(parts::component_folder(runtime, parts::id::server));
            return launch(runtime, {L"-B", L"-X", L"utf8", L"-u", server.script.native(), L"import-cards",
                                    L"--install", install.native(), L"--pictures"});
        }
        const auto script = manual_script(runtime);
        if (script.empty()) return error("The active runtime is missing its manual play script.");
        if (!parts::remember_server_state_version(install, runtime.manifests[parts::index(parts::id::server)]->version))
            return error("Could not record the local server's progress version.");
        std::vector<std::wstring> command{L"-B", L"-X", L"utf8", L"-u", script.native(), L"play", install.native()};
        for (int i = 3; i < count; ++i) command.emplace_back(args[i]);
        return launch(runtime, command);
    }

#ifdef LAUNCHER_UPDATE_FIXTURE
    int run_update_fixture(const std::filesystem::path& data)
    {
        using versions::fixture::setting;
        const auto& layout = versioned_start::layout();
        const auto target = versions::read_record(data / "fixture-mode", 64);
        if (!layout || !versions::valid_version(target) || utils::http::fixture_origin().empty() ||
            !versions::fixture::enabled(data)) return 2;
        {
            std::ofstream trace(data / "fixture-launches.txt", std::ios::binary | std::ios::app);
            trace << layout.folder << (utils::flags::has_flag("-trial") ? " trial " : " current ")
                  << GetCurrentProcessId() << '\n';
        }

        const auto current = launcher_update::running_version();
        if (setting("LAUNCHER_FIXTURE_BAD_VERSION") == current)
        {
            const auto mode = setting("LAUNCHER_FIXTURE_BAD_MODE");
            if (mode == "crash") TerminateProcess(GetCurrentProcess(), 112);
            if (mode == "hang") { Sleep(5000); return 113; }
        }
        if (!versioned_start::confirm()) return 2;
        while (versioned_start::status() == versioned_start::gate::waiting) Sleep(25);
        if (!versioned_start::unlocked()) return 3;
        launcher_update::cleanup();

        utils::io::write_file(data / "fixture-channel.txt",
            release_channel::channel_name(release_source::current_channel()));
        utils::io::write_file(data / ("fixture-confirmed-" + current + ".txt"), layout.folder);
        const auto action = setting("LAUNCHER_FIXTURE_ACTION");
        if (action == "confirm") return 0;
        const auto install = std::filesystem::path(setting("LAUNCHER_FIXTURE_INSTALL"));
        // LAUNCHER_FIXTURE_GAME=fixture runs the runtime actions for the synthetic game's channel and bundle.
        const auto& tile = setting("LAUNCHER_FIXTURE_GAME") == games::fixture.key ? games::fixture : games::show23;
        const auto launcher_bundle = &tile == &games::show23 ? layout.release : data / "fixture-bundle";
        if (action == "game-fetch")
        {
            // Check the game's runtime channel and download and assemble its newest set.
            const auto checked = game_channel::check(tile, game_channel::channel_for(tile), current);
            game_channel::fetch_result fetched;
            if (checked.found) fetched = game_channel::fetch(tile, *checked.found, current, {}, {}, install);
            rapidjson::Document doc(rapidjson::kObjectType);
            auto& allocator = doc.GetAllocator();
            const auto& message = checked.found ? fetched.error : checked.error;
            doc.AddMember("ok", checked.found && fetched.error.empty(), allocator);
            doc.AddMember("version", rapidjson::Value(checked.found ? checked.found->set.version.c_str() : "", allocator), allocator);
            rapidjson::Value names(rapidjson::kArrayType);
            for (const auto& name : fetched.downloaded) names.PushBack(rapidjson::Value(name.c_str(), allocator), allocator);
            doc.AddMember("downloaded", names, allocator);
            doc.AddMember("message", rapidjson::Value(message.c_str(), allocator), allocator);
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
            doc.Accept(writer);
            utils::io::write_file(data / "fixture-game-result.json", buffer.GetString());
            return 0;
        }
        if (action == "stage" || action == "inspect-runtime" || action == "repair" ||
            action == "activate-runtime" || action == "verify-runtime" || action == "play-floor" ||
            action == "restore-runtime")
        {
            const auto relative = install.lexically_relative(data.parent_path());
            if (relative.empty() || relative == "." || *relative.begin() == ".." ||
                !versions::plain_path(install, true)) return 6;
            const auto bundle = game_channel::select_bundle(tile, launcher_bundle);
            bool ok = true;
            std::string error;
            if (action == "stage") ok = parts::stage_bundled_runtime(bundle, install, current, tile.server_files);
            if (action == "repair")
            {
                error = parts::repair_bundled_runtime(game_channel::repair_bundle(tile, launcher_bundle, install), install, current,
                    tile.server_files);
                ok = error.empty();
            }
            if (action == "activate-runtime")
            {
                error = parts::change_runtime(bundle, install, current, tile.server_files, parts::runtime_change::update);
                ok = error.empty();
            }
            if (action == "restore-runtime")
            {
                error = parts::change_runtime(bundle, install, current, tile.server_files, parts::runtime_change::rollback);
                ok = error.empty();
            }
            if (action == "play-floor")
            {
                // What Play records before it starts the local server.
                const auto runtime = parts::read_runtime(install);
                ok = parts::verify_play_runtime(runtime, current, error) &&
                    parts::remember_server_state_version(install, runtime.manifests[parts::index(parts::id::server)]->version);
            }
            if (action == "verify-runtime")
            {
                ok = parts::verify_play_runtime(parts::read_runtime(install), current, error);
                const auto game = show23::inspect_game(install);
                if (game.state != show23::record_state::ready) ok = false;
                else
                {
                    const auto findings = show23::verify_recorded_game(*game.record);
                    ok = ok && !findings.empty() && std::ranges::none_of(findings, [](const auto& finding)
                    {
                        return finding.state == show23::finding_state::failed;
                    });
                }
            }
            const auto status = game_channel::inspect(tile, launcher_bundle, install, current);
            rapidjson::Document doc(rapidjson::kObjectType);
            auto& allocator = doc.GetAllocator();
            doc.AddMember("ready", status.ready, allocator);
            doc.AddMember("fresh", status.fresh, allocator);
            doc.AddMember("repairable", status.repairable, allocator);
            doc.AddMember("inUse", parts::runtime_in_use(install), allocator);
            doc.AddMember("ok", ok, allocator);
            doc.AddMember("update", rapidjson::Value(status.update_version.c_str(), allocator), allocator);
            doc.AddMember("rollback", rapidjson::Value(status.rollback_version.c_str(), allocator), allocator);
            const auto& message = error.empty() ? status.message : error;
            doc.AddMember("message", rapidjson::Value(message.c_str(), allocator), allocator);
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
            doc.Accept(writer);
            utils::io::write_file(data / "fixture-runtime-result.json", buffer.GetString());
            return 0;
        }
        const auto fixture_channel = setting("LAUNCHER_FIXTURE_CHANNEL");
        if (!fixture_channel.empty() &&
            !launcher_update::channel_changed(release_channel::parse_channel(fixture_channel))) return 6;
        // The release download check reuses one fixture build in both version folders.
        if (current == target || (setting("LAUNCHER_FIXTURE_CONFIRM_TARGET_FOLDER") == "1" &&
            layout.folder == target)) return 0;
        if (action == "retry")
        {
            if (!launcher_update::retry(target)) return 5;
            bool ready = false;
            for (unsigned i = 0; i < 200; ++i)
            {
                rapidjson::Document state;
                launcher_update::write_status(state, state.GetAllocator());
                const std::string_view phase(state["state"].GetString());
                if (phase == "ready") { ready = true; break; }
                if (phase != "downloading") break;
                Sleep(25);
            }
            launcher_update::stop();
            return ready ? 0 : 5;
        }
        if (action == "switch" && !launcher_update::channel_changed(release_channel::channel::stable)) return 6;
        std::optional<parts::runtime_lease> lease;
        if (action == "lease-update")
        {
            const auto selected = show23::install_folder();
            if (!selected || *selected != install) return 7;
            lease.emplace(install, false);
            if (!*lease) return 7;
        }
        launcher_update::check();
        bool requested{};
        auto code = 4;
        for (unsigned i = 0; i < 800; ++i)
        {
            rapidjson::Document state;
            launcher_update::write_status(state, state.GetAllocator());
            const std::string_view phase(state["state"].GetString());
            if (!requested && (phase == "available" || (action == "switch" && phase == "up-to-date")))
                requested = launcher_update::start_download(action == "switch" ? target : std::string{});
            if (phase == "ready")
            {
                if (setting("LAUNCHER_FIXTURE_STOP_WHEN_DEFERRED") == "1" && state["requestDeferred"].GetBool())
                {
                    rapidjson::StringBuffer buffer;
                    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
                    state.Accept(writer);
                    utils::io::write_file(data / "fixture-deferred-request.json", buffer.GetString());
                    code = 0;
                    break;
                }
                std::string error;
                if (lease)
                {
                    if (commands::restart_launcher(error) || error != "busy") { code = 7; break; }
                    utils::io::write_file(data / "fixture-restart-blocked.txt", error);
                    lease.reset();
                }
                if (commands::restart_launcher(error)) code = 75;
                else utils::io::write_file(data / "fixture-error.txt", error);
                break;
            }
            if (phase == "failed" || phase == "check-failed")
            {
                const auto& detail = state["error"];
                utils::io::write_file(data / "fixture-error.txt", detail.GetString());
                break;
            }
            Sleep(50);
        }
        launcher_update::stop();
        return code;
    }
#endif

    int preload_stable_steps()
    {
        AttachConsole(ATTACH_PARENT_PROCESS);
        const auto appdata = utils::properties::get_appdata_path();
        std::error_code error;
        const auto logs = appdata / "data" / "logs";
        std::filesystem::create_directories(logs, error);
        // Normal runs work from the data folder; the launcher's own log follows the same path.
        std::filesystem::current_path(appdata, error);
        std::ofstream log(logs / preload_stable::log_file, std::ios::binary | std::ios::trunc);
        const auto publish = [&log](const std::string& line)
        {
            const auto text = line + "\r\n";
            DWORD written{};
            WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
            if (!log) return;
            log.write(text.data(), static_cast<std::streamsize>(text.size()));
            log.flush();
        };
        const auto version = launcher_update::running_version();
        const auto fetch = [version](const std::string_view game, const release_channel::channel selected,
                                     std::string& set_version) -> std::string
        {
            if (game == show26::key) return commands::show26_preview::download_stable_set(set_version);
            const auto* descriptor = game == games::show20.key ? &games::show20 :
                game == games::show23.key ? &games::show23 :
                game == games::show24intl.key ? &games::show24intl : &games::show24;
            const auto checked = game_channel::check(*descriptor, selected, version);
            if (!checked.found)
            {
                set_version = checked.needs_version;
                return checked.error.empty() ? "No runtime set is available on Stable." : checked.error;
            }
            set_version = checked.found->set.version;
            const auto fetched = game_channel::fetch(*descriptor, *checked.found, version, {}, {}, {});
            if (!fetched.error.empty()) return fetched.error;
            if (fetched.bundle.empty()) return "The runtime set was not assembled.";
            if (game_channel::select_bundle(*descriptor, {}) != fetched.bundle)
                return "The assembled set is not the one the launcher offers.";
            return {};
        };
        // The persistent Settings switch counts as -offline; the mode then fails every game without a request.
        const auto offline = utils::flags::has_flag("offline") ||
            utils::properties::load(property_keys::OFFLINE_MODE) == "true";
        const auto results = preload_stable::run(offline, fetch, [&publish](const auto& result)
        {
            publish(preload_stable::line(result));
        });
        publish(preload_stable::summary(results));
        return preload_stable::exit_code(results);
    }

    int run_preload_stable()
    {
        try
        {
            return preload_stable_steps();
        }
        catch (const std::exception& error)
        {
            const auto text = std::string("preload failed: ") + error.what() + "\r\n";
            DWORD written{};
            WriteFile(GetStdHandle(STD_ERROR_HANDLE), text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
            return 1;
        }
        catch (...)
        {
            constexpr auto text = std::string_view("preload failed: unexpected error\r\n");
            DWORD written{};
            WriteFile(GetStdHandle(STD_ERROR_HANDLE), text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
            return 1;
        }
    }
}

int CALLBACK WinMain(const HINSTANCE instance, HINSTANCE, LPSTR, int)
{
    // Harden DLL search before anything else runs: System32 + AddDllDirectory entries only.
    // Prevents planting via stray DLLs in the launcher's own directory.
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_USER_DIRS);

#ifdef _DEBUG
    // Test runs (tools\run-test-debug.bat passes -no-assert-dialogs): a failed assertion must never
    // leave a modal dialog on the desktop that stops a launcher thread until someone clicks it. It
    // goes to the debugger output instead and the process ends (exit code 3), which the test sees.
    if (utils::flags::has_flag("no-assert-dialogs"))
    {
        _set_error_mode(_OUT_TO_STDERR);
        _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_DEBUG);
        _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_DEBUG);
        _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    }
#endif

    try
    {
        const utils::nt::library lib{instance};
        const auto executable = lib.get_path();
        wchar_t host[2]{};
        const bool recomp = GetEnvironmentVariableW(L"RECOMPLAUNCHER", host, 2) == 1 && host[0] == L'1';
        const auto test = utils::test_instance::active();
        if (utils::test_instance::current().requested && !test) return 2;
        if (utils::flags::has_flag("dry-run-play")) return games::run_dry_run();
        if (utils::flags::has_flag("selftest")) return games::run_selftest();
        versioned_start::initialize(executable);
        const auto versioned = static_cast<bool>(versioned_start::layout());
        if (test)
        {
            if (versioned && !is_subprocess() &&
                !versions::fixture::enabled(versioned_start::layout().versions.parent_path())) return 2;
            if (!versioned)
                utils::properties::set_portable_root(executable.parent_path() /
                    (std::string(brand::portable_root) + utils::test_instance::suffix()));
        }
        if (!versioned && _wcsicmp(executable.filename().c_str(), std::filesystem::path(brand::slot_executable).c_str()) == 0)
            throw std::runtime_error("Extract the entire release ZIP, then start " LAUNCHER_BRAND_ENTRY_EXE " from its top folder.");
        if (utils::flags::has_flag("-manual-play")) return run_manual(manual_action::play);
        if (utils::flags::has_flag("-manual-setup")) return run_manual(manual_action::setup);
        if (utils::flags::has_flag("-manual-import")) return run_manual(manual_action::import_cards);
        if (utils::flags::has_flag("-manual-update")) return run_manual(manual_action::update_runtime);
        if (utils::flags::has_flag("preload-stable") || utils::flags::has_flag("-preload-stable"))
            return run_preload_stable();
        if (is_subprocess())
        {
            set_working_directory();
            run_watchdog();
            return run_subprocess(lib, utils::properties::get_appdata_path());
        }
#ifdef LAUNCHER_BUILD_TEST_HOOKS
        // Rehearsal builds only: --test-env <file> in a -portable -test-instance launcher.
        test_hooks::load(test);
#endif

        if (versioned && !utils::flags::has_flag("-bootstrap"))
        {
            if (versioned_start::hand_over()) return 0;
            throw std::runtime_error("Could not open " LAUNCHER_BRAND_ENTRY_EXE " from the extracted launcher folder.");
        }
        if (versioned && !versioned_start::accept_parent()) return 1;

        if (!try_become_singleton())
        {
            if (test) return 2;
            if (!versions::activate_running_window())
                MessageBoxW(nullptr, L"" LAUNCHER_BRAND_ROOT " is already open.", L"" LAUNCHER_BRAND_ROOT, MB_OK | MB_ICONINFORMATION);
            return 0;
        }

        set_working_directory();
        const auto path = utils::properties::get_appdata_path();
        utils::logger::write("launcher: started");
        if (!test && versioned) versioned_start::check_host(path, utils::properties::is_portable(), recomp);
        enable_dpi_awareness();
#ifdef LAUNCHER_BUILD_TEST_HOOKS
        // The log opens in the data folder: list the names --test-env merges, never their values.
        utils::logger::write("{}: --test-env merges into the engine environment: {}", std::string_view(test_hooks::marker),
            test_hooks::names().empty() ? std::string("nothing") : test_hooks::names());
        if (!test_hooks::server_variables().empty())
            utils::logger::write("{}: --test-env gives the server with online play: SHOW24_PVP_INNINGS",
                std::string_view(test_hooks::marker));
#endif

#if defined(DEBUG)
        if (!test)
        {
            AllocConsole();
            FILE* fp;
            freopen_s(&fp, "CONOUT$", "w", stdout);
            freopen_s(&fp, "CONOUT$", "w", stderr);
            printf("Debug console enabled\n");
        }
#endif

        if (!test && !versioned) remove_previous_data_root();

        // Persistent equivalent of -offline, settable from the Settings page.
        if (utils::properties::load(property_keys::OFFLINE_MODE) == "true") utils::flags::add_flag("offline");
        // Show 24 "Play online" is on for new installs; an older install keeps the setting it had.
        show24::online::apply_default_once();

#ifdef LAUNCHER_UPDATE_FIXTURE
        if (utils::flags::has_flag("-update-fixture")) return run_update_fixture(path);
#endif
        // A test instance stays offline, except in a fixture build pointed at a loopback fixture feed:
        // then every release request goes only to that feed (utils/http.cpp).
        bool fixture_feed = false;
#ifdef LAUNCHER_UPDATE_FIXTURE
        fixture_feed = !utils::http::fixture_origin().empty();
#endif
        if (test && !fixture_feed) utils::flags::add_flag("offline");
        try { if (versioned_start::unlocked()) show23::update_shortcuts(false); }
        catch (...) { printf("Error creating shortcuts\n"); }

        show_window(lib, path);

        const auto exit_code = versioned_start::restarting() ? 75 : 0;
        utils::logger::write("launcher: exiting (code {})", exit_code);
        return exit_code;
    }
    catch (std::exception& e)
    {
#ifdef LAUNCHER_UPDATE_FIXTURE
        const auto& layout = versioned_start::layout();
        if (layout && versions::fixture::enabled(layout.versions.parent_path()))
        {
            utils::io::write_file(layout.versions.parent_path() / "fixture-error.txt", e.what());
            return 1;
        }
#endif
        if (utils::test_instance::current().requested)
        {
            if (utils::test_instance::active() && !versioned_start::layout())
                utils::io::write_file(utils::properties::get_appdata_path() / "test-error.txt", e.what());
            return 1;
        }
        MessageBoxA(nullptr, e.what(), "ERROR", MB_ICONERROR);
    }
    catch (...)
    {
        if (!utils::test_instance::current().requested)
            MessageBoxA(nullptr, "An unknown error occurred", "ERROR", MB_ICONERROR);
    }

    return 1;
}
