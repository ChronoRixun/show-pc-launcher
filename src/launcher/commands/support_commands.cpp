#include "std_include.hpp"
#include "support_commands.hpp"
#include "cef/cef_ui.hpp"
#include "show26_preview.hpp"

#include "support/diagnostics.hpp"
#include "show23/resolution.hpp"
#include "support/log_bundle.hpp"
#include "support/settings_files.hpp"
#include "outside/list_source.hpp"
#include "outside/package.hpp"
#include "games/game.hpp"
#include "games/show26.hpp"
#include "games/show26_install.hpp"
#include "show23/player_name.hpp"
#include "show23/game_record.hpp"
#include "updater/game_channel.hpp"
#include "updater/launcher_update.hpp"
#include "updater/part_store.hpp"
#include "updater/release_source.hpp"

#include <brand.hpp>
#include <shellapi.h>
#include <utils/flags.hpp>
#include <utils/gpu.hpp>
#include <utils/logger.hpp>
#include <utils/properties.hpp>
#include <utils/property_keys.hpp>
#include <utils/string.hpp>
#include <utils/test_instance.hpp>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

#include <algorithm>
#include <array>
#include <cwchar>
#include <mutex>
#include <optional>
#include <tuple>

namespace commands::support_commands
{
    namespace
    {
        namespace fs = std::filesystem;

        struct setup_check
        {
            std::string report;
            fs::path install;
        };
        std::mutex setup_checks_mutex;
        std::map<std::string, setup_check, std::less<>> setup_checks;

        void set_success(rapidjson::Document& response, const bool success)
        {
            response.SetObject();
            response.AddMember("success", success, response.GetAllocator());
        }

        std::string string_value(const rapidjson::Value& value, const char* key)
        {
            if (!value.IsObject()) return {};
            const auto member = value.FindMember(key);
            if (member == value.MemberEnd() || !member->value.IsString()) return {};
            return {member->value.GetString(), member->value.GetStringLength()};
        }

        bool bool_value(const rapidjson::Value& value, const char* key)
        {
            if (!value.IsObject()) return false;
            const auto member = value.FindMember(key);
            return member != value.MemberEnd() && member->value.IsBool() && member->value.GetBool();
        }

        rapidjson::Value text_value(const std::string& text, rapidjson::Document::AllocatorType& allocator)
        {
            return rapidjson::Value(text.data(), static_cast<rapidjson::SizeType>(text.size()), allocator);
        }

        // ---- the header's facts ----

        std::string windows_version()
        {
            struct version_info
            {
                ULONG size, major, minor, build, platform;
                WCHAR service_pack[128];
            };
            using rtl_get_version = LONG(WINAPI*)(version_info*);
            const auto ntdll = GetModuleHandleW(L"ntdll.dll");
            const auto get_version = ntdll
                ? reinterpret_cast<rtl_get_version>(GetProcAddress(ntdll, "RtlGetVersion"))
                : nullptr;
            version_info info{};
            info.size = sizeof(info);
            if (!get_version || get_version(&info) != 0) return {};
            if (info.major == 10 && info.build >= 22000)
                return "Windows 11 (build " + std::to_string(info.build) + ")";
            if (info.major == 10)
                return "Windows 10 (build " + std::to_string(info.build) + ")";
            return "Windows " + std::to_string(info.major) + "." + std::to_string(info.minor) +
                " (build " + std::to_string(info.build) + ")";
        }

        std::string registry_text(HKEY key, const wchar_t* name)
        {
            DWORD type = 0;
            DWORD bytes = 0;
            if (RegQueryValueExW(key, name, nullptr, &type, nullptr, &bytes) != ERROR_SUCCESS ||
                type != REG_SZ || bytes < sizeof(wchar_t)) return {};
            std::wstring text(bytes / sizeof(wchar_t), L'\0');
            if (RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<BYTE*>(text.data()), &bytes) != ERROR_SUCCESS)
                return {};
            text.resize(std::wcslen(text.c_str()));
            return utils::string::convert(text);
        }

        std::string driver_version(const std::string& card_name)
        {
            constexpr auto class_key = L"SYSTEM\\CurrentControlSet\\Control\\Class\\"
                "{4d36e968-e325-11ce-bfc1-08002be10318}";
            HKEY key{};
            if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, class_key, 0, KEY_READ, &key) != ERROR_SUCCESS) return {};
            std::string match, first;
            const auto name = utils::string::to_lower(card_name);
            for (DWORD index = 0; index < 32; ++index)
            {
                wchar_t subkey[16]{};
                swprintf_s(subkey, L"%04u", index);
                HKEY adapter{};
                if (RegOpenKeyExW(key, subkey, 0, KEY_READ, &adapter) != ERROR_SUCCESS) continue;
                const auto version = registry_text(adapter, L"DriverVersion");
                if (!version.empty())
                {
                    if (first.empty()) first = version;
                    const auto description = utils::string::to_lower(registry_text(adapter, L"DriverDesc"));
                    if (!name.empty() && !description.empty() &&
                        (description.find(name) != std::string::npos || name.find(description) != std::string::npos))
                    {
                        match = version;
                    }
                }
                RegCloseKey(adapter);
                if (!match.empty()) break;
            }
            RegCloseKey(key);
            return match.empty() ? first : match;
        }

        // What the setting means on this PC, in the words the Settings page uses.
        std::string shadows_in_words(const std::string& saved)
        {
            const auto setting = show26::parse_shadow_setting(saved.empty() ? "auto" : saved);
            if (!setting) return "unknown";
            if (*setting == show26::shadow_setting::on) return "On";
            if (*setting == show26::shadow_setting::off) return "Off";
            const auto card = utils::gpu::detect();
            if (!card.found) return "Auto, off because the graphics card was not detected";
            return show26::resolve_shadows(*setting, card).on ? "Auto, on for this graphics card" : "Auto, off for this graphics card";
        }

        std::string graphics_card()
        {
            try
            {
                const auto card = utils::gpu::detect();
                if (!card.found || card.name.empty()) return {};
                std::string text = card.name;
                if (card.dedicated_mib) text += ", " + std::to_string(card.dedicated_mib) + " MB";
                if (const auto driver = driver_version(card.name); !driver.empty()) text += ", driver " + driver;
                return text;
            }
            catch (...)
            {
                return {};
            }
        }

        // ---- the game's logs folder ----

        struct logs_target
        {
            std::string key, name, runtime, runtime_channel;
            fs::path folder;
            // Show 26 only: the game's own run logs, <show26 root>/run/logs/<run-id>/*.log.
            fs::path run_logs_root;
            bool set_up{};
            std::vector<std::string> prefixes;
            bool group_by_suffix{true};
            // The settings allowlist (support/settings_files.hpp).
            fs::path install;
            fs::path base, update; // the player's own game folders, as recorded at Set up
            fs::path show26_root;
            bool show26{};
            bool mods{};
            std::string render_size;
            std::string shadows;
            fs::path progress_folder;
            std::wstring_view progress_stem;
            bool spread_lighting{};
            bool outside{}; // another author's program
        };

        std::pair<std::string, std::string> installed_runtime(const fs::path& install)
        {
            const auto runtime = parts::read_runtime(install);
            for (const auto part : {parts::id::server, parts::id::emulator, parts::id::profile})
            {
                const auto& manifest = runtime.manifests[parts::index(part)];
                if (manifest) return {manifest->version, release_channel::channel_name(manifest->channel)};
            }
            return {};
        }

        logs_target descriptor_target(const games::game_descriptor& game)
        {
            logs_target target;
            target.key = game.key;
            target.name = game.display_name;
            target.prefixes = {"engine", "server-console", "server-certs", "prepare",
                "card-import", "ratings-import", "face-import", "unpack"};
            if (&game == &games::show24intl)
                target.prefixes.insert(target.prefixes.end(), {"edition", "edition-originals"});
            if (const auto install = game.install_folder())
            {
                target.folder = *install / "data" / "logs";
                target.install = *install;
                target.mods = game.mods;
                target.progress_folder = *install / "data" / "profiles" / "default" / "server";
                target.progress_stem = &game == &games::show20 ? L"player" : L"state";
                if (&game == &games::show20) target.progress_folder /= "profiles";
                try
                {
                    const auto presence = game.inspect(*install);
                    target.set_up = presence.state == show23::record_state::ready;
                    if (presence.record)
                    {
                        target.base = presence.record->base.path;
                        if (presence.record->update) target.update = presence.record->update->path;
                    }
                    std::tie(target.runtime, target.runtime_channel) = installed_runtime(*install);
                }
                catch (...)
                {
                }
            }
            return target;
        }

        logs_target show26_target()
        {
            logs_target target;
            target.key = show26::key;
            target.name = show26::title;
            target.folder = utils::properties::get_appdata_path() / "logs" / "show26";
            target.group_by_suffix = false;
            try
            {
                const auto root = show26_install::root(utils::properties::get_appdata_path());
                target.run_logs_root = root / "run" / "logs";
                target.show26 = true;
                target.show26_root = root;
                target.install = root;
                target.mods = true;
                target.render_size = utils::properties::load(property_keys::SHOW26_RENDER_SIZE).value_or("");
                target.shadows = utils::properties::load(show26::shadow_property).value_or("");
                const auto selected = show26_preview::read_diagnostics_selection();
                target.base = selected.dump;
                target.progress_folder = selected.run;
                target.progress_stem = L"dd-state";
                target.spread_lighting = show26::saved_spread_lighting();
                target.set_up = std::string_view(selected.setup) == "setUp";
                target.runtime = selected.version;
                const auto& setting = selected.channel_setting;
                const auto channel = setting == "stable" ? release_channel::channel::stable :
                    setting == "beta" ? release_channel::channel::beta : release_source::current_channel();
                target.runtime_channel = release_channel::channel_name(channel);
            }
            catch (...)
            {
            }
            return target;
        }

        // Only the logs the launcher made of the program's output. Its own folder, the saves and the
        // player's copy are never read.
        logs_target outside_target(const outside::known& game)
        {
            logs_target target;
            target.key = game.game;
            target.name = game.name;
            target.outside = true;
            target.install = utils::properties::get_appdata_path() / "outside" / std::string(game.game);
            target.folder = target.install / "logs";
            target.prefixes = {"play", "server"};
            target.runtime = outside::read_selection(target.install).current;
            target.runtime_channel = "stable";
            const auto copy = utils::properties::load("outside-" + target.key + "-folder").value_or("");
            target.set_up = !copy.empty();
            target.base = utils::string::utf8_to_path(copy);
            return target;
        }

        std::optional<logs_target> target_for(const std::string& key)
        {
            if (const auto* game = outside::enabled() ? outside::known_game(key) : nullptr; game && outside::shown(*game, outside::all_games()))
                return outside_target(*game);
            if (key == games::show23.key) return descriptor_target(games::show23);
            if (key == games::show24.key && games::show24_listed()) return descriptor_target(games::show24);
            if (key == games::show20.key && games::show20_listed()) return descriptor_target(games::show20);
            if (key == games::show21.key && games::show21_listed()) return descriptor_target(games::show21);
            if (key == games::show22.key && games::show22_listed()) return descriptor_target(games::show22);
            if (key == games::show24intl.key && games::show24intl_listed()) return descriptor_target(games::show24intl);
            if (key == show26::key) return show26_target();
#ifdef LAUNCHER_UPDATE_FIXTURE
            if (key == games::fixture.key && utils::test_instance::active()) return descriptor_target(games::fixture);
#endif
            return std::nullopt;
        }

        fs::path known_folder(REFKNOWNFOLDERID id)
        {
            PWSTR raw = nullptr;
            if (FAILED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &raw)) || !raw) return {};
            fs::path folder(raw);
            CoTaskMemFree(raw);
            return folder;
        }

        std::string diagnostics_text()
        {
            try
            {
                rapidjson::Document report;
                support::write_diagnostics(report);
                if (report.IsObject() && report.HasMember("text") && report["text"].IsString())
                    return {report["text"].GetString(), report["text"].GetStringLength()};
            }
            catch (...)
            {
            }
            return {};
        }
    }

    void record_setup_checks(std::string_view game, const std::vector<show23::finding>& findings,
                             const fs::path& install)
    {
        const auto encode = [&](const bool failed_only)
        {
            rapidjson::StringBuffer output;
            rapidjson::Writer<rapidjson::StringBuffer> writer(output);
            const auto write = [&](std::string_view value)
            {
                writer.String(value.data() ? value.data() : "", static_cast<rapidjson::SizeType>(value.size()));
            };
            writer.StartArray();
            for (const auto& finding : findings)
            {
                const bool failed = finding.state == show23::finding_state::failed;
                if (failed_only && !failed) continue;
                writer.StartObject();
                writer.Key("id");
                write(finding.id);
                writer.Key("state");
                write(show23::state_name(finding.state));
                writer.Key("reason");
                const auto reason = finding.values.find("reason");
                const auto code = reason != finding.values.end() ? std::get_if<std::string>(&reason->second) : nullptr;
                write(code && !code->empty() ? std::string_view(*code) : failed ? "failed" : "");
                writer.Key("values");
                writer.StartObject();
                for (const auto& [key, value] : finding.values)
                {
                    if (key == "reason") continue;
                    write(key);
                    if (const auto number = std::get_if<std::uint64_t>(&value)) writer.Uint64(*number);
                    else write(std::get<std::string>(value));
                }
                writer.EndObject();
                writer.EndObject();
            }
            writer.EndArray();
            return std::string(output.GetString(), output.GetSize());
        };
        const auto failed = encode(true);
        if (failed != "[]") utils::logger::write("setup check {}: {}", game, failed);
        std::lock_guard lock(setup_checks_mutex);
        setup_checks.insert_or_assign(std::string(game), setup_check{encode(false), install});
    }

    void save_bundle(const rapidjson::Value& request, rapidjson::Document& response)
    {
        const auto key = string_value(request, "game");
        auto target = target_for(key);
        response.SetObject();
        auto& allocator = response.GetAllocator();
        const auto fail = [&](const char* code, const std::string& error)
        {
            response.AddMember("success", false, allocator);
            response.AddMember("code", text_value(code, allocator), allocator);
            response.AddMember("error", text_value(error, allocator), allocator);
        };
        if (!target)
        {
            fail("unsupported-game", "This game is not supported.");
            return;
        }
        support::bundle_options options;
        options.logs_folder = target->folder;
        options.run_logs_root = target->run_logs_root;
        options.launcher_data = utils::properties::get_appdata_path();
        options.facts.set_up = target->set_up;
        {
            std::lock_guard lock(setup_checks_mutex);
            if (const auto check = setup_checks.find(key); check != setup_checks.end())
            {
                options.facts.setup_checks = check->second.report;
                if (!target->set_up && !check->second.install.empty())
                    options.attempted_logs_folder = check->second.install / "data" / "logs";
            }
        }
        if (utils::test_instance::active())
        {
            options.output_folder = utils::properties::get_appdata_path() / "support-logs";
            options.output_kind = "custom";
        }
        else if (const auto downloads = known_folder(FOLDERID_Downloads); !downloads.empty())
        {
            options.output_folder = downloads;
            options.output_kind = "downloads";
        }
        else if (const auto desktop = known_folder(FOLDERID_Desktop); !desktop.empty())
        {
            options.output_folder = desktop;
            options.output_kind = "desktop";
        }
        options.prefixes = target->prefixes;
        options.group_by_suffix = target->group_by_suffix;
        options.redactions = support::current_redactions();
        options.mask_key_values = target->outside;
        options.facts.launcher_version = launcher_update::running_version();
        options.facts.launcher_channel = release_channel::channel_name(release_source::current_channel());
        options.facts.windows = windows_version();
        options.facts.gpu = graphics_card();
        options.facts.game = target->key;
        if (target->key != show26::key && !target->outside)
            options.facts.speed_switch_install = target->install;
        options.facts.game_name = target->name;
        if (const auto resolution = show23::load_game_resolution(target->key))
            options.facts.resolution = resolution->id;
        options.facts.runtime = target->runtime;
        options.facts.runtime_channel = target->runtime_channel;
        options.facts.report = diagnostics_text();
        options.facts.system = support::read_bundle_system(options.launcher_data, target->install,
            target->progress_folder, target->progress_stem, target->mods,
            target->show26 ? std::optional(target->render_size) : std::nullopt);
        options.facts.folders = {{"launcher folder", options.launcher_data}, {"install folder", target->install},
            {"game folder", target->base}, {"update folder", target->update}};
        if (target->show26)
        {
            if (target->set_up) options.show26_run = target->progress_folder;
            options.show26_playing = show26_preview::playing();
            options.show26_player_name = show23::resolve_player_name(
                utils::properties::load(property_keys::PLAYER_NAME).value_or("")).name;
            options.facts.render_size = target->render_size.empty() || show26::parse_render_size(target->render_size)
                ? target->render_size : "unknown";
            options.facts.shadows = shadows_in_words(target->shadows);
            options.facts.spread_lighting = target->spread_lighting ? "on" : "off";
        }

        // The "Choose what to include" panel can add the settings files.
        if (bool_value(request, "settings"))
        {
            support::settings_source source;
            source.show26 = target->show26;
            source.install = target->install;
            source.show26_root = target->show26_root;
            source.mods = target->mods;
            options.settings = support::settings_files(source);
            options.settings_requested = true;
        }
        options.plan = bool_value(request, "plan");

        const auto result = support::create_bundle(options);
        if (!result.success)
        {
            fail(result.code.empty() ? "write-failed" : result.code.c_str(),
                result.error.empty() ? "The logs could not be saved." : result.error);
            return;
        }
        if (result.plan)
        {
            response.AddMember("success", true, allocator);
            response.AddMember("plan", true, allocator);
            rapidjson::Value files(rapidjson::kArrayType);
            for (const auto& file : result.planned)
            {
                rapidjson::Value item(rapidjson::kObjectType);
                item.AddMember("name", text_value(file.name, allocator), allocator);
                item.AddMember("bytes", file.bundled, allocator);
                files.PushBack(item, allocator);
            }
            response.AddMember("files", files, allocator);
            response.AddMember("totalBytes", result.total_bytes, allocator);
            return;
        }
        response.AddMember("success", true, allocator);
        response.AddMember("path", text_value(utils::string::path_to_utf8(result.path), allocator), allocator);
        response.AddMember("name", text_value(utils::string::path_to_utf8(result.path.filename()), allocator), allocator);
        response.AddMember("folder", text_value(result.folder, allocator), allocator);
        response.AddMember("bytes", result.zip_bytes, allocator);
        rapidjson::Value files(rapidjson::kArrayType);
        for (const auto& name : result.files) files.PushBack(text_value(name, allocator), allocator);
        response.AddMember("files", files, allocator);
        rapidjson::Value trimmed(rapidjson::kArrayType);
        for (const auto& name : result.trimmed) trimmed.PushBack(text_value(name, allocator), allocator);
        response.AddMember("trimmed", trimmed, allocator);
    }

    void write_port(rapidjson::Value& tile, rapidjson::Document::AllocatorType& a, const games::port_info& port)
    {
        if (port.console && *port.console) tile.AddMember("console", rapidjson::StringRef(port.console), a);
        if (!port.author || !*port.author) return;
        tile.AddMember("author", rapidjson::StringRef(port.author), a);
        if (!games::project_url(port, nullptr, true).empty())
        {
            tile.AddMember("base", rapidjson::StringRef(port.base), a);
            tile.AddMember("baseAuthor", rapidjson::StringRef(port.base_author), a);
        }
    }

    void register_commands(cef::cef_ui& cef_ui, command_context&)
    {
        support::remember_display();

        cef_ui.add_command("open-community", [](const auto&, rapidjson::Document& response)
        {
            if (utils::flags::has_flag("offline"))
            {
                response.SetBool(false);
                return;
            }
            const auto opened = ShellExecuteW(nullptr, L"open", brand::community_url, nullptr, nullptr, SW_SHOWNORMAL);
            response.SetBool(reinterpret_cast<INT_PTR>(opened) > 32);
        });

        // The online play notes on the project's patch-notes site. The page's link names its language's
        // page; only these four published paths are opened in the browser.
        cef_ui.add_command("open-online-help", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            constexpr std::string_view pages[] = {
                "https://theshowpc.aethyrion.org/online.html",
                "https://theshowpc.aethyrion.org/fr/online.html",
                "https://theshowpc.aethyrion.org/es/online.html",
                "https://theshowpc.aethyrion.org/ru/online.html"
            };
            const auto url = string_value(value, "url");
            if (utils::flags::has_flag("offline") ||
                std::ranges::find(pages, std::string_view{url}) == std::end(pages))
            {
                response.SetBool(false);
                return;
            }
            const auto path = utils::string::utf8_to_path(url);
            const auto opened = ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            response.SetBool(reinterpret_cast<INT_PTR>(opened) > 32);
        });

        // Support > Copy diagnostics: local facts only, redacted (support/diagnostics.hpp).
        cef_ui.add_command("get-support-diagnostics", [](const rapidjson::Value&, rapidjson::Document& response)
        {
            support::write_diagnostics(response);
        });

        // { text, redact? } -> { success }: plain text for the clipboard.
        cef_ui.add_command("copy-to-clipboard", [&cef_ui](const rapidjson::Value& value, rapidjson::Document& response)
        {
            const auto redact = value.IsObject() && value.HasMember("redact") && value["redact"].IsBool() && value["redact"].GetBool();
            const bool valid = value.IsObject() && value.HasMember("text") && value["text"].IsString() &&
                value["text"].GetStringLength() <= (redact ? 2u * 1024 * 1024 : 65536u);
            if (!valid || utils::test_instance::active()) { set_success(response, false); return; }
            std::string text(value["text"].GetString(), value["text"].GetStringLength());
            if (redact) text = support::redact(text, support::current_redactions());
            set_success(response, support::copy_text(text, cef_ui.get_window()));
        });

        // { game, settings?, plan? } -> { success, path, name, folder, bytes, files, trimmed },
        // { success, plan, files: [{ name, bytes }], totalBytes } for plan, or { success: false, code, error }.
        cef_ui.add_command("save-support-logs", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            save_bundle(value, response);
        });

        // { path } -> bool: reveal the saved bundle in Explorer. Only a show-pc log ZIP is opened.
        cef_ui.add_command("open-support-log", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            response.SetBool(false);
            const auto text = string_value(value, "path");
            if (text.empty() || utils::test_instance::active()) return;
            const auto path = utils::string::utf8_to_path(text);
            const auto name = utils::string::to_lower(utils::string::path_to_utf8(path.filename()));
            if (!name.starts_with("show-pc-logs-") || !name.ends_with(".zip")) return;
            std::error_code error;
            if (!fs::is_regular_file(path, error) || error) return;
            const auto parameters = L"/select,\"" + path.wstring() + L"\"";
            const auto opened = ShellExecuteW(nullptr, L"open", L"explorer.exe", parameters.c_str(), nullptr, SW_SHOWNORMAL);
            response.SetBool(reinterpret_cast<INT_PTR>(opened) > 32);
        });
    }
}
