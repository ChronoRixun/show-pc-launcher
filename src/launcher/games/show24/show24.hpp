#pragma once

#include "show23/play_session.hpp"
#include "show23/setup_run.hpp"

#include <optional>
#include <string_view>

// MLB The Show 24 (CUSA43942) on the ChronoRixun/show24-pc engine and its local server. The
// descriptor is games::show24 (games/show24.cpp); Setup, Verify Files and Play reuse the Show 23
// machinery with this game's names, references and launch plan.
namespace show24
{
    namespace fs = std::filesystem;

    // What Setup and Verify Files compare a player's unpacked folders with.
    struct references
    {
        show23::executable_reference base_executable, update_executable;
        show23::folder_reference base, update;
    };

    // The descriptor's references. In a test instance of a fixture build, the JSON file named by
    // LAUNCHER_FIXTURE_SHOW24_REFERENCE replaces them (a tiny synthetic game folder); a file that does
    // not parse gives none, and Setup then refuses.
    std::optional<references> active_references();
    // {"base":{"executable":{"size":n,"sha256":hex},"directories":[4 sizes],"files":[4 counts, optional],
    //          "modules":[5 x executable]},
    //  "update":{"executable":{...},"directories":[4 sizes]}}; the update carries no modules.
    std::optional<references> parse_references(std::string_view json);

    // The install folder this launcher uses for Show 24 (property show24-install).
    std::optional<fs::path> saved_install(const char* key);
    bool save_install(const char* key, const fs::path& install);
    std::optional<fs::path> install_folder();
    bool remember_install(const fs::path& install);

    show23::game_presence inspect(const fs::path& install);
    // Folder setup only (no package unpacking yet); the options' cancel and preview choices are kept.
    show23::setup_report setup(const show23::setup_request& request, const show23::setup_options& options,
                               const show23::setup_progress& progress);
    std::vector<show23::finding> verify(const show23::game_record& record, const std::function<bool()>& cancel);
    show23::play_result play(const show23::play_request& request, const show23::play_options& options);

    // The engine command line, as tools/play.sh in the Show 24 port starts it through run.py:
    // boot-linked.bin --content-profile content.bin --app0 <base> --user <user> --timeout 0
    // [--trophies <dir>] --local-service-ca <ca.pem> [--show24-pvp, with online play], with run.py's
    // engine settings.
    show23::launch_plan build_launch_plan(const show23::play_request& request, const show23::launch_paths& paths);
}
