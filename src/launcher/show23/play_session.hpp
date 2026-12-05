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
    };

    struct play_options
    {
        std::array<std::uint16_t, 2> ports = games::show23.ports;
        std::chrono::milliseconds ready_timeout{std::chrono::seconds(60)};
        // How long Play waits for the game's activity lock (an import or runtime change that is finishing).
        std::chrono::milliseconds activity_wait{std::chrono::seconds(5)};
        std::function<bool()> stop;
        std::function<void(play_phase)> phase;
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
