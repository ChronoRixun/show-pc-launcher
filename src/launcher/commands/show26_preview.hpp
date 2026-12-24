#pragma once

#include "commands.hpp"
#include <utils/rapidjson_config.hpp>
#include <rapidjson/document.h>

#include <filesystem>

namespace cef { class cef_ui; }

namespace commands::show26_preview
{
    void register_commands(cef::cef_ui& ui);
    void append_tile(rapidjson::Document& games);

    struct diagnostics_selection
    {
        const char* setup;
        std::string version, channel_setting;
        bool trial{}, package_manifest{};
        std::filesystem::path run, dump; // dump: the player's own app0 folder
    };
    diagnostics_selection read_diagnostics_selection();

    // Where Show 26 content packs live and what they may use: the install root (packs under
    // data/mods), the app0 folder recorded at Set up (validation base) and whether the selected
    // package's capability list allows the overlay. `installed` is false until Set up has a run.
    struct mods_location
    {
        std::filesystem::path install, base;
        bool installed{};
        bool overlay{};
    };
    mods_location mods_place();
    // The selected package's folder and Python for a mod tool it carries; both empty without a usable package.
    struct mods_package
    {
        std::filesystem::path root, python;
    };
    mods_package mods_tools();
    void channel_command(const char* command, const rapidjson::Value& request, rapidjson::Document& response);
    // -preload-stable for Show 26: resolves, downloads, verifies and assembles the newest stable set in
    // the package cache. No selection and no Set up. Returns an error (empty on success); `version`
    // receives the set's version, also when only a newer launcher would allow it.
    std::string download_stable_set(std::string& version);
    void start_over_command(bool start, rapidjson::Document& response);
    std::filesystem::path start_over_folder();
    bool busy();
    bool playing();
    close_work active_close_work();
    void stop();
}
