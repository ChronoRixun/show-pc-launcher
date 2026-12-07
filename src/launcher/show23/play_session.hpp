#pragma once

#include "resolution.hpp"
#include "child_process.hpp"
#include "games/game.hpp"

#include <array>
#include <chrono>
#include <functional>

namespace show23
{
    enum class play_phase { idle, checking, preparing, certificates, server, playing, stopping };

    struct play_result
    {
        const char* message{};
        std::uint32_t number{};
        std::string log;
    };

    // A head-to-head match (the engine's --show23-versus option).
    struct versus_launch
    {
        enum class side { host, join };
        side role = side::host;
        std::string peer;                   // host: the joiner's address; join: the host's (a.b.c.d)
        std::uint16_t peer_port = 3450;     // join: the host's head-to-head port
        std::uint16_t local_port = 3450;    // this copy's head-to-head UDP port
        fs::path result;                    // the engine's result file
        std::string bind;                   // a test instance's own loopback address, else empty
        std::string expected_digest;        // the fingerprint both players compared
    };

    // Show 24 online play (games/show24/online.hpp): what the server and friend-runtime-env get on top of
    // the game's own variables, and the name the runtime's answer must repeat.
    struct online_launch
    {
        std::vector<environment_entry> server_variables;
        std::string name;
    };

    struct play_request
    {
        fs::path install;
        fs::path base;
        fs::path python;
        fs::path server;
        fs::path engine;
        bool fullscreen{};
        std::string player_name;
        resolution display_resolution = default_resolution;
        std::string server_version;
        std::optional<versus_launch> versus;
        std::string mod_manifest;
        // Set: before anything starts, "olserver.py friend-runtime-env" runs with the server's arguments and
        // environment (plus these variables); its account and name go to the engine.
        std::optional<online_launch> online;
        // Not empty: the server gets --stop-file=<this path> and is stopped by creating the file.
        fs::path server_stop_file;
    };

    struct play_options
    {
        std::array<std::uint16_t, 2> ports = games::show23.ports;
        std::chrono::milliseconds ready_timeout{std::chrono::seconds(60)};
        // How long Play waits for the game's activity lock (an import or runtime change that is finishing).
        std::chrono::milliseconds activity_wait{std::chrono::seconds(5)};
        std::function<bool()> stop;
        std::function<void(play_phase)> phase;
        // With a stop file: how long the server may take to exit after the file appears (olserver.py
        // LAUNCHER_STOP_WAIT), and how long friend-runtime-env may take.
        std::chrono::milliseconds server_stop_wait{std::chrono::seconds(75)};
        std::chrono::milliseconds online_timeout{std::chrono::seconds(30)};
    };

    // Paths already resolved by the Play session before starting the engine.
    struct launch_paths
    {
        fs::path executable, boot, content, base, engine_profile, user, certificate, logs;
        fs::path trophies; // the prepared trophy set, or empty
        std::uint16_t server_port{};
    };

    struct launch_plan
    {
        fs::path executable, directory;
        std::vector<std::wstring> arguments;
        std::vector<environment_entry> environment;
        std::wstring_view ignored_environment_prefix;
    };

    launch_plan build_launch_plan(const play_request& request, const launch_paths& paths);
    // Creates stop_file and waits up to `wait` for the server to exit; true when it did. The caller then
    // stops (terminates) what is left.
    bool stop_server_with_file(const child_process& server, const fs::path& stop_file, std::chrono::milliseconds wait);
    bool local_server_ports_available(const games::game_descriptor& game = games::show23);
    const char* phase_name(play_phase phase);
    play_result run_play(const play_request& request, const play_options& options);
    // Play for another game's descriptor: its own activity lock is the caller's. A test instance of a
    // fixture build may move the server's ports (LAUNCHER_FIXTURE_SERVER_PORTS).
    play_result run_game_play(const games::game_descriptor& game, const play_request& request, const play_options& options);
#ifdef LAUNCHER_UPDATE_FIXTURE
    play_result run_fixture_play(const play_request& request, const play_options& options);
#endif
}
