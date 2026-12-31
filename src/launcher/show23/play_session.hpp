#pragma once

#include "games/save_quiet.hpp"
#include "resolution.hpp"
#include "child_process.hpp"
#include "games/game.hpp"

#include <array>
#include <chrono>
#include <functional>

namespace show24::online { class match_poller; }
namespace show24::originals { struct progress; struct outcome; }
namespace game_mods { struct overlay; }

namespace show23
{
    // saving: a server with a stop file is still finishing after about a second (a match result).
    enum class play_phase { idle, checking, preparing, certificates, server, playing, stopping, saving, editionBuild, editionOriginals };

    struct play_result
    {
        const char* message{};
        std::uint32_t number{};
        std::string log;
    };

    // The International Classic engine's own refusal in its log, or nothing. The engine refuses as it starts,
    // and may crash while closing: the line can be far above the end of the log.
    std::string edition_refusal(const fs::path& engine_log);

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

    // Extra variables for the local server and friend-runtime-env, and the expected player name.
    // Show 23 can fall back to the name saved by the engine.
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
        // Show 20 only, not empty: the player's own 1.08 update folder; the engine overlays its art
        // (BB_SHOW20_OVERLAY_DIR) and the server serves the 1.08 art (--art-108). Both or neither.
        fs::path art_overlay;
        bool offline_only{};
        fs::path edition_originals;
    };

    struct play_options
    {
        std::array<std::uint16_t, 2> ports = games::show23.ports;
        std::chrono::milliseconds ready_timeout{std::chrono::seconds(60)};
        // How long Play waits for the game's activity lock (an import or runtime change that is finishing).
        std::chrono::milliseconds activity_wait{std::chrono::seconds(5)};
        std::function<bool()> stop;
        // How long Stop lets the game finish a save that it is writing.
        saves::quiet_times save_quiet;
        std::function<void(play_phase)> phase;
        std::function<void(const child_process&)> engine_started;
        // The owning launcher session's match cache and worker, used only for online Show 24.
        show24::online::match_poller* online_match{};
        // With a stop file: how long the server may take to exit after the file appears (olserver.py
        // LAUNCHER_STOP_WAIT), and how long friend-runtime-env may take.
        std::chrono::milliseconds server_stop_wait{std::chrono::seconds(75)};
        std::chrono::milliseconds online_timeout{std::chrono::seconds(30)};
        // Cuts that wait short (the player closes the launcher anyway): the server is stopped at once.
        std::function<bool()> stop_now;
        // Called when the wait passed and the server had to be stopped.
        std::function<void()> server_stop_timed_out;
        // Called once a started server has ended: its exit code, or nullopt when the launcher ended it.
        std::function<void(std::optional<DWORD>)> server_ended;
        // Online setup failed but Play continues offline: the reason code (onlineExit, ...).
        std::function<void(const char*)> online_fallback;
        std::function<void(const show24::originals::progress&)> originals_progress;
        std::function<void(const show24::originals::outcome&)> originals_status;
        std::function<void(game_mods::overlay&&)> mod_status;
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
    std::string speed_switch(const fs::path& install, launch_plan* plan = nullptr);
    enum class server_stop { exited, timed_out, cut, no_file };
    // Creates stop_file and waits up to `wait` for the server to exit. `slow` is called once if it is still
    // running after about a second; `cut` ends the wait early. The caller then stops (terminates) what is left.
    server_stop stop_server_with_file(const child_process& server, const fs::path& stop_file, std::chrono::milliseconds wait,
                                      const std::function<void()>& slow = {}, const std::function<bool()>& cut = {});
    bool local_server_ports_available(const games::game_descriptor& game = games::show23);
    const char* phase_name(play_phase phase);
    // How long Play waits for the local server's ports. Under Wine a first start can build the
    // server's roster cache over a slow drive link (about 90 s measured), so it waits longer there,
    // as it does for a server that builds its cards from the disc at its first start.
    std::chrono::milliseconds server_ready_timeout(bool slow);

    play_result run_play(const play_request& request, const play_options& options);
    // Play for another game's descriptor: its own activity lock is the caller's. A test instance of a
    // fixture build may move the server's ports (LAUNCHER_FIXTURE_SERVER_PORTS).
    play_result run_game_play(const games::game_descriptor& game, const play_request& request, const play_options& options);
#ifdef LAUNCHER_UPDATE_FIXTURE
    play_result run_fixture_play(const play_request& request, const play_options& options);
#endif
}
