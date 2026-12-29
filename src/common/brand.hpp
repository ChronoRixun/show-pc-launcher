#pragma once

// Also used by the Windows resources, the portable packager and the test scripts
// (tools/launcher_brand.py reads the LAUNCHER_BRAND_* defines below).
#define LAUNCHER_BRAND_ROOT "show-pc"
#define LAUNCHER_BRAND_NAME "show-pc launcher"
#define LAUNCHER_BRAND_CONTRIBUTORS "show-pc launcher contributors"
#define LAUNCHER_BRAND_DEBUG_NAME "show-pc launcher (DEBUG)"
#define LAUNCHER_BRAND_ENTRY_EXE "show-pc.exe"
#define LAUNCHER_BRAND_BOOTSTRAP_BUILD_EXE "show-pc-bootstrap.exe"
#define LAUNCHER_BRAND_SLOT_EXE "show-pc-launcher.exe"
#define LAUNCHER_BRAND_REPOSITORY "ChronoRixun/show-pc-launcher"
#define LAUNCHER_BRAND_PROJECT_URL "https://github.com/ChronoRixun/show-pc-launcher"
#define LAUNCHER_BRAND_COMMUNITY_URL "https://discord.gg/uJ729Q9TYJ"
#define LAUNCHER_BRAND_RECORD_PREFIX "show-pc"
#define LAUNCHER_BRAND_VERSIONS "versions"
#define LAUNCHER_BRAND_ARCHIVE_SUFFIX "-win64-native-portable"
#define LAUNCHER_BRAND_PORTABLE_MARKER "portable.marker"
#define LAUNCHER_BRAND_UI_HOST "show-pc.invalid"
#define LAUNCHER_BRAND_WINDOW_PROP_PREFIX "show_pc_"
#define LAUNCHER_BRAND_SUBPROCESS_SWITCH "show-pc-subprocess"
#define LAUNCHER_BRAND_LOG_FILE "data/logs/show-pc.log"

#ifndef RC_INVOKED
#include <string>
#include <string_view>

namespace brand
{
    inline constexpr auto name = LAUNCHER_BRAND_NAME;
    inline constexpr auto portable_root = LAUNCHER_BRAND_ROOT;
    inline constexpr auto appdata_folder = LAUNCHER_BRAND_ROOT;
    inline constexpr auto entry_executable = LAUNCHER_BRAND_ENTRY_EXE;
    inline constexpr auto slot_executable = LAUNCHER_BRAND_SLOT_EXE;
    inline constexpr auto versions_folder = LAUNCHER_BRAND_VERSIONS;
    inline constexpr auto portable_versions_path = LAUNCHER_BRAND_ROOT "/" LAUNCHER_BRAND_VERSIONS;
    inline constexpr auto portable_marker = LAUNCHER_BRAND_PORTABLE_MARKER;
    inline constexpr auto bootstrap_mutex = LAUNCHER_BRAND_ROOT;
    inline constexpr auto launcher_mutex = LAUNCHER_BRAND_ROOT "-app";
    inline constexpr auto properties_mutex = LAUNCHER_BRAND_ROOT "-properties-lock";
    inline constexpr auto app_user_model_id = L"" LAUNCHER_BRAND_ROOT ".launcher";
    inline constexpr auto shortcut_file = L"" LAUNCHER_BRAND_NAME ".lnk";
    inline constexpr auto shortcut_folder = L"" LAUNCHER_BRAND_NAME;
    inline constexpr auto shortcut_description = "Launch " LAUNCHER_BRAND_NAME;
    inline constexpr auto log_file = LAUNCHER_BRAND_LOG_FILE;
    inline constexpr auto previous_log_file = "data/logs/show-pc.previous.log";
    inline constexpr auto cef_data = R"(user\cef-data)";
    inline constexpr auto ui_host = LAUNCHER_BRAND_UI_HOST;
    inline constexpr auto ui_origin = "http://" LAUNCHER_BRAND_UI_HOST "/";
    inline constexpr auto ui_main_page = "http://" LAUNCHER_BRAND_UI_HOST "/main.html";
    inline constexpr auto subprocess_switch = LAUNCHER_BRAND_SUBPROCESS_SWITCH;
    inline constexpr auto user_agent = LAUNCHER_BRAND_ROOT "-launcher";
    inline constexpr auto launcher_repository = LAUNCHER_BRAND_REPOSITORY;
    inline constexpr auto releases_url = LAUNCHER_BRAND_PROJECT_URL "/releases";
    inline constexpr auto community_url = L"" LAUNCHER_BRAND_COMMUNITY_URL;

    // Window properties the launcher sets on its own windows; a second start finds the
    // running window through them, so they must differ between products.
    inline constexpr auto prop_root_window = LAUNCHER_BRAND_WINDOW_PROP_PREFIX "root_window";
    inline constexpr auto prop_closing = LAUNCHER_BRAND_WINDOW_PROP_PREFIX "closing";
    inline constexpr auto prop_ui_handler = LAUNCHER_BRAND_WINDOW_PROP_PREFIX "ui_handler";
    inline constexpr auto prop_proc_handler = LAUNCHER_BRAND_WINDOW_PROP_PREFIX "proc_handler";
    inline constexpr auto prop_maximized = LAUNCHER_BRAND_WINDOW_PROP_PREFIX "maximized";
    inline constexpr auto prop_start_maximized = LAUNCHER_BRAND_WINDOW_PROP_PREFIX "start_maximized";
    // Set while the window is hidden behind its icon in the notification area; a second start may then open it.
    inline constexpr auto prop_in_tray = LAUNCHER_BRAND_WINDOW_PROP_PREFIX "in_tray";
    inline constexpr auto prop_dpi_scale = LAUNCHER_BRAND_WINDOW_PROP_PREFIX "dpi_scale";

    // Kept exactly as the Show 23 launcher writes it: existing installs' load-order.txt
    // starts with this line.
    inline constexpr auto load_order_comment = "# Content pack order, managed by show23-pc launcher.\r\n";

    // The Show 23 runtime (engine, server, profile) is published from this repository.
    inline constexpr auto runtime_repository = "ChronoRixun/show23-pc";

    // Names stored in existing runtime installs and used by bundled manifests.
    inline constexpr auto runtime_lease_file = "runtime.lock";
    inline constexpr auto runtime_selection_file = "runtime.txt";
    inline constexpr auto runtime_history = "manifests/runtime-history";
    inline constexpr auto server_state_version_file = "server-state-version.txt";
    inline constexpr auto fresh_runtime_header = "show23-fresh-runtime-v1\n";
    inline constexpr auto repair_stage_prefix = ".show23-repair-";
    inline constexpr auto engine_executable = "bb-probe.exe";
    inline constexpr auto engine_preparer = "prepare.py";
    inline constexpr auto server_python = "python/python.exe";
    inline constexpr auto server_script = "olserver.py";

    inline std::string archive_stem(std::string_view version)
    {
        return std::string(LAUNCHER_BRAND_ROOT "-").append(version).append(LAUNCHER_BRAND_ARCHIVE_SUFFIX);
    }

    inline std::string archive_slot_prefix(std::string_view version)
    {
        return (archive_stem(version) + "/" LAUNCHER_BRAND_ROOT "/" LAUNCHER_BRAND_VERSIONS "/")
            .append(version).append("/");
    }
}
#endif
