#include "std_include.hpp"
#include <brand.hpp>
#include "diagnostics.hpp"
#include "report_rules.hpp"
#include "commands/show26_preview.hpp"
#include "games/show24/edition.hpp"
#include "games/show24/originals.hpp"
#include "games/show26.hpp"
#include "games/game.hpp"
#include "show23/game_record.hpp"
#include "show23/input_paths.hpp"
#include "updater/game_channel.hpp"
#include "updater/launcher_update.hpp"
#include "updater/part_store.hpp"
#include "updater/release_source.hpp"

#include <utils/flags.hpp>
#include <utils/nt.hpp>
#include <utils/properties.hpp>
#include <utils/string.hpp>

namespace support
{
    namespace
    {
        display_mode read_mode(const DWORD which)
        {
            DEVMODEW dm{};
            dm.dmSize = sizeof(dm);
            // nullptr: the display device of the primary monitor.
            if (!EnumDisplaySettingsW(nullptr, which, &dm)) return {};
            return {static_cast<int>(dm.dmPelsWidth), static_cast<int>(dm.dmPelsHeight),
                    dm.dmDisplayFrequency > 1 ? static_cast<int>(dm.dmDisplayFrequency) : 0};
        }

        int primary_monitor_dpi()
        {
            const utils::nt::library shcore{"shcore.dll"};
            if (const auto get_dpi = shcore ? shcore.get_proc<HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*)>("GetDpiForMonitor") : nullptr)
            {
                UINT dpi_x = 0, dpi_y = 0;
                const auto monitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
                if (SUCCEEDED(get_dpi(monitor, 0 /*MDT_EFFECTIVE_DPI*/, &dpi_x, &dpi_y))) return static_cast<int>(dpi_x);
            }
            return 0;
        }

        int system_dpi()
        {
            const utils::nt::library user32{"user32.dll"};
            if (const auto get = user32 ? user32.get_proc<UINT(WINAPI*)()>("GetDpiForSystem") : nullptr) return static_cast<int>(get());
            return 0;
        }

        struct remembered_display
        {
            std::mutex mutex;
            display_mode mode;
            int dpi{};
        };

        remembered_display& remembered()
        {
            static remembered_display value;
            return value;
        }

        display_facts read_display()
        {
            display_facts facts;
            facts.desktop = read_mode(ENUM_REGISTRY_SETTINGS);
            facts.current = read_mode(ENUM_CURRENT_SETTINGS);
            facts.monitor_dpi = primary_monitor_dpi();
            facts.system_dpi = system_dpi();
            auto& memory = remembered();
            std::lock_guard lock(memory.mutex);
            // The desktop mode is in use now: what the monitor says is right; keep it for later reads.
            if (facts.desktop.valid() && facts.current.same_size(facts.desktop) && facts.monitor_dpi > 0)
            {
                memory.mode = facts.desktop;
                memory.dpi = facts.monitor_dpi;
            }
            facts.remembered_mode = memory.mode;
            facts.remembered_dpi = memory.dpi;
            return facts;
        }

        struct report_value
        {
            std::string text;
            const char* translation{};
            std::string argument;
            const char* argument_translation{};
        };

        // The same headings and rows feed the stable English text and the renderer's
        // localized report. Only fixed labels/statuses and checked values enter either.
        class diagnostics_report
        {
            rapidjson::Document::AllocatorType& allocator_;
            rapidjson::Value sections_{rapidjson::kArrayType};
            std::string text_;

            void add_text(rapidjson::Value& item, const char* key, std::string_view text)
            {
                item.AddMember(rapidjson::StringRef(key),
                    rapidjson::Value(text.data() ? text.data() : "", static_cast<rapidjson::SizeType>(text.size()), allocator_),
                    allocator_);
            }

        public:
            explicit diagnostics_report(rapidjson::Document& out) : allocator_(out.GetAllocator()) {}

            void section(std::string_view title, const char* channel = nullptr)
            {
                rapidjson::Value item(rapidjson::kObjectType);
                add_text(item, "title", title);
                item.AddMember("rows", rapidjson::Value(rapidjson::kArrayType), allocator_);
                if (!text_.empty()) text_ += '\n';
                text_ += title;
                if (channel)
                {
                    add_text(item, "channel", channel);
                    text_ += std::format(" ({})", channel);
                }
                text_ += '\n';
                sections_.PushBack(item, allocator_);
            }

            void row(const char* label, std::string_view english, const report_value& value)
            {
                rapidjson::Value item(rapidjson::kObjectType);
                add_text(item, "label", label);
                if (value.translation)
                {
                    add_text(item, "valueKey", value.translation);
                    if (!value.argument.empty()) add_text(item, "argument", value.argument);
                    if (value.argument_translation) add_text(item, "argumentKey", value.argument_translation);
                }
                else add_text(item, "value", value.text);
                sections_[sections_.Size() - 1]["rows"].PushBack(item, allocator_);
                text_ += std::format("{}: {}\n", english, value.text);
            }

            void finish(rapidjson::Document& out)
            {
                add_text(out, "text", text_);
                out.AddMember("sections", sections_, allocator_);
            }
        };

        report_value setup_status(std::string_view state)
        {
            if (state == "setUp") return {"set up", "support.report.setUp"};
            if (state == "missing") return {"missing or invalid", "support.report.setupMissing"};
            return {"not set up", "support.report.notSetUp"};
        }

        void game_channel_row(diagnostics_report& report, const std::string& setting, const char* launcher_channel)
        {
            const std::string_view effective = setting.empty() ? launcher_channel : std::string_view{setting};
            const auto key = effective == "beta" ? "updateChannel.beta" : "updateChannel.stable";
            if (setting.empty())
                report.row("gameChannel", "Game channel",
                    {std::format("follows launcher ({})", effective), "support.report.follow", {}, key});
            else
                report.row("gameChannel", "Game channel", {setting, key});
        }

        const report_value not_installed{"not installed", "support.report.notInstalled"};

        void read_game(diagnostics_report& report, const games::game_descriptor& game, const char* launcher_channel)
        {
            const auto install = game.install_folder();
            const auto presence = install ? game.inspect(*install).state : show23::record_state::absent;
            report.section(game.display_name);
            report.row("setup", "Setup", setup_status(presence == show23::record_state::ready ? "setUp" :
                presence == show23::record_state::invalid ? "missing" : "notSetUp"));
            // Resolve the validated setting against the same launcher channel shown in the header.
            game_channel_row(report, game_channel::channel_setting(game), launcher_channel);

            const auto active = install ? parts::read_runtime(*install) : parts::installed_runtime{};
            for (const auto& [part, label] : {std::pair{parts::id::emulator, "engine"},
                                            std::pair{parts::id::server, "server"},
                                            std::pair{parts::id::profile, "profile"}})
            {
                const auto& manifest = active.manifests[parts::index(part)];
                auto value = not_installed;
                if (manifest && parts::is_version(manifest->version))
                {
                    const auto folder = show23::input_paths::inspect(parts::component_folder(active, part));
                    if (folder.directory && folder.error == show23::input_paths::path_error::none)
                        value = {manifest->version};
                }
                report.row(label, parts::display_name(part), value);
            }

            if (&game == &games::show24)
            {
                const auto add_rule = [&](const char* label, const char* name)
                {
                    const auto file = install
                        ? show23::input_paths::inspect(*install / "data/profiles/default/server" / name)
                        : show23::input_paths::location{};
                    const bool present = file.present && !file.directory && file.links == 1 &&
                        file.error == show23::input_paths::path_error::none;
                    report.row(label, std::string("Show 24 ") + name,
                        present ? report_value{std::format("present ({} bytes)", file.length),
                            "support.report.presentBytes", std::to_string(file.length)}
                            : report_value{"absent", "support.report.absent"});
                };
                add_rule("eventsRule", "pvp-events.json");
                add_rule("battleRoyaleRule", "pvp-battle-royale.json");
            }
            if (&game == &games::show24intl)
            {
                using show24::edition::pack_status;
                const auto status = install ? show24::edition::diagnostics(*install) : pack_status::not_built;
                report_value value;
                switch (status)
                {
                case pack_status::not_built: value = {"not built", "support.report.packNotBuilt"}; break;
                case pack_status::recorded: value = {"build recorded", "support.report.packRecorded"}; break;
                case pack_status::build_refused: value = {"build refused", "support.report.packRefused"}; break;
                case pack_status::verification_failed: value = {"verification failed", "support.report.packFailed"}; break;
                }
                report.row("pack", "International Classic pack", value);
                const auto original = install ? show24::originals::diagnostics(parts::read_runtime(*install)) : "notNeeded";
                if (original == "complete") value = {"complete", "originals.complete"};
                else if (original == "missing") value = {"files missing", "originals.filesMissing"};
                else if (original == "notNeeded") value = {"not needed", "originals.notNeeded"};
                else value = {"not checked", "originals.notChecked"};
                report.row("originals", "International Classic originals", value);
            }
        }
    }

    void remember_display()
    {
        read_display();
    }

    void write_diagnostics(rapidjson::Document& out)
    {
        out.SetObject();
        diagnostics_report report(out);
        const auto display = choose_display(read_display());
        const auto version = launcher_update::running_version();
        const auto channel = release_channel::channel_name(release_source::current_channel());
        report.section(std::format(LAUNCHER_BRAND_NAME " {}", version), channel);
        report.row("mode", "Mode", utils::properties::is_portable()
            ? report_value{"portable", "support.report.portable"} : report_value{"installed", "support.report.installed"});
        report.row("offline", "Offline", utils::flags::has_flag("offline")
            ? report_value{"yes", "support.report.yes"} : report_value{"no", "support.report.no"});
        report.row("display", "Primary display", {std::format("{} x {} @ {} Hz ({}%)", display.desktop.width,
            display.desktop.height, display.desktop.refresh, display.scale)});

        // Same order and listing gates as get-games, excluding its synthetic fixture.
        if (games::show20_listed()) read_game(report, games::show20, channel);
        if (games::show21_listed()) read_game(report, games::show21, channel);
        if (games::show22_listed()) read_game(report, games::show22, channel);
        read_game(report, games::show23, channel);
        if (games::show24_listed()) read_game(report, games::show24, channel);
        if (games::show24intl_listed()) read_game(report, games::show24intl, channel);

        const auto selected = commands::show26_preview::read_diagnostics_selection();
        report.section(show26::title);
        report.row("setup", "Setup", setup_status(selected.setup));
        game_channel_row(report, selected.channel_setting, channel);
        auto package = not_installed;
        if (!selected.version.empty())
        {
            if (selected.trial)
                package = selected.package_manifest
                    ? report_value{std::format("{} (pending trial)", selected.version),
                        "support.report.pendingTrial", selected.version}
                    : report_value{std::format("{} (pending trial, package manifest missing or invalid)", selected.version),
                        "support.report.trialMissing", selected.version};
            else
                package = selected.package_manifest
                    ? report_value{std::format("{} (installed)", selected.version),
                        "support.report.packageInstalled", selected.version}
                    : report_value{std::format("{} (package manifest missing or invalid)", selected.version),
                        "support.report.packageMissing", selected.version};
        }
        report.row("package", "Selected package", package);
        report.finish(out);
    }

    bool copy_text(const std::string& text_utf8, void* owner_window)
    {
        const auto wide = utils::string::convert(text_utf8);
        if (!OpenClipboard(static_cast<HWND>(owner_window))) return false;
        bool ok = false;
        if (EmptyClipboard())
        {
            const auto bytes = (wide.size() + 1) * sizeof(wchar_t);
            if (auto* const memory = GlobalAlloc(GMEM_MOVEABLE, bytes))
            {
                if (auto* const target = GlobalLock(memory))
                {
                    std::memcpy(target, wide.c_str(), bytes);
                    GlobalUnlock(memory);
                    ok = SetClipboardData(CF_UNICODETEXT, memory) != nullptr;
                }
                if (!ok) GlobalFree(memory);
            }
        }
        CloseClipboard();
        return ok;
    }
}
