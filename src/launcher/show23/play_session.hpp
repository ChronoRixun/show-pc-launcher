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
    };

    struct play_options
    {
        std::array<std::uint16_t, 2> ports = games::show23.ports;
        std::chrono::milliseconds ready_timeout{std::chrono::seconds(60)};
        std::function<bool()> stop;
        std::function<void(play_phase)> phase;
    };

    // Paths already resolved by the Play session before starting the engine.
    struct launch_paths
    {
        fs::path executable, boot, content, base, engine_profile, user, certificate, logs;
    };

    struct launch_plan
    {
        fs::path executable, directory;
        std::array<std::wstring, 11> arguments;
        std::array<environment_entry, 17> environment;
        std::wstring_view ignored_environment_prefix;
    };

    launch_plan build_launch_plan(const play_request& request, const launch_paths& paths);
    bool local_server_ports_available();
    const char* phase_name(play_phase phase);
    play_result run_play(const play_request& request, const play_options& options);
#ifdef LAUNCHER_UPDATE_FIXTURE
    play_result run_fixture_play(const play_request& request, const play_options& options);
#endif
}
