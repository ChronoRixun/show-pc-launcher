#pragma once

#include "port.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace show23
{
    struct folder_reference;
    struct game_presence;
    struct game_record;
    struct finding;
    struct setup_request;
    struct setup_options;
    struct setup_report;
    struct play_request;
    struct play_options;
    struct play_result;
    struct launch_paths;
    struct launch_plan;
}

namespace games
{
    struct server_requirements
    {
        std::span<const char* const> files;
        // Only a version-gated server can omit card_import.py in its older parts.
        std::string_view minimum_card_server{};
        bool international_classic{};

        template <std::size_t Count>
        constexpr server_requirements(const std::array<const char*, Count>& required,
                                      std::string_view minimum = {}) : files(required), minimum_card_server(minimum)
        {
        }
    };

    struct executable_reference
    {
        std::uint64_t size;
        std::string_view sha256;
    };

    // An environment variable the launcher sets for a game's local server.
    struct server_variable
    {
        const wchar_t* name;
        const wchar_t* value;
    };

    struct input_version
    {
        const char* version;
        const char* metadata_version;
        executable_reference executable;
        const show23::folder_reference& folder;
    };

    struct roster_save_layout
    {
        const char* user_relative_path;
        bool single_active{};
    };

    struct game_descriptor
    {
        const char* key;
        const char* title_id;
        const char* display_name;
        const char* card_art;
        const char* banner_art;
        const char* thumb_art;
        const char* content_id;
        input_version base, update;
        const char* playable_version;
        std::span<const char* const> directory_names, module_names;
        const char* source_executable;
        std::array<const wchar_t*, 2> unpackers;

        const char* game_directory;
        const char* record_file;
        const char* ready_marker;
        const char* ready_text;
        const char* engine_cache;
        const char* import_cache;
        const char* activity_mutex;
        const char* setup_mutex;

        const char* runtime_repo;
        const char* engine_executable;
        const char* preparer;
        const char* server_python;
        const char* server_script;
        // What the game's server reads besides server_python and server_script: a runtime's server part
        // must list each before the launcher installs, activates or repairs from it. A path ending in '/'
        // asks for at least one file in that folder.
        server_requirements server_files;
        std::array<std::uint16_t, 2> ports; // Zero entries are unused.
        // The loopback address the game's engine resolves its online services to (each title has its
        // own, so two games' servers can listen on the same ports).
        const char* server_host;
        // Set for the server; inherited variables starting with server_ignored_prefix are dropped
        // (several prefixes are separated by semicolons).
        std::span<const server_variable> server_environment;
        const wchar_t* server_ignored_prefix;

        bool card_import;
        // The card importer's script in the server part (null: server_script), and whether it also
        // downloads card pictures.
        const char* card_script = nullptr;
        bool card_pictures = true;
        bool unlock_all_cards;
        bool mods;
        bool manual_commands;
        // Set up from a game package (.pkg) with an unpacker, besides an unpacked folder.
        bool setup_packages;
        // Head-to-head friend matches (the engine's --show23-versus option) and the match code prefix.
        bool versus;
        const char* code_prefix;

        std::optional<std::filesystem::path> (*install_folder)();
        show23::game_presence (*inspect)(const std::filesystem::path&);
        show23::setup_report (*setup)(const show23::setup_request&, const show23::setup_options&,
            const std::function<void(const show23::setup_report&)>&);
        std::vector<show23::finding> (*verify)(const show23::game_record&, const std::function<bool()>&);
        show23::play_result (*play)(const show23::play_request&, const show23::play_options&);
        show23::launch_plan (*build_launch_plan)(const show23::play_request&, const show23::launch_paths&);
        const char* server_credentials = "ca.pem";
        std::vector<std::wstring> (*build_server_arguments)(const show23::play_request&,
            const std::filesystem::path&, std::uint16_t, bool) = nullptr;
        std::optional<roster_save_layout> roster_saves{};
        // A game whose sets come with either of two server parts: this descriptor is the game with the
        // offline-only-v1 part, service_shape the same game with the card-import-v1 part, whose server runs
        // beside the game. parts::server_shape picks one by the installed server part.
        const game_descriptor* service_shape = nullptr;
        port_info port{};
    };

    extern const game_descriptor show23;
    // MLB The Show 24 on the ChronoRixun/show24-pc engine. Listed in every build; a build made with the
    // hide-show24-tile option lists it only in a test instance (docs/design.md, Show 24 tile).
    extern const game_descriptor show24;
    bool show24_listed();
    extern const game_descriptor show20;
    bool show20_listed();
    extern const game_descriptor show21;
    extern const game_descriptor show21_service; // show21's service_shape, not a game of its own
    bool show21_listed();
    extern const game_descriptor show22;
    extern const game_descriptor show22_service; // show22's service_shape, not a game of its own
    bool show22_listed();
    extern const game_descriptor show24intl;
    bool show24intl_listed();
#ifdef LAUNCHER_UPDATE_FIXTURE
    extern const game_descriptor fixture;
#endif
}
