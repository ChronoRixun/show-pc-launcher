#pragma once

#include "games/game.hpp"
#include "show23/child_process.hpp"

#include <chrono>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// Show 24 online play (PvP Beta 1): the friend challenge, Online Rated and DD Casual from the game's own
// menus. The "Play online" switch is offered for a runtime set that declares pvp-online-v1. With the
// switch on, Play gives the local server the pairing service and this player's name, asks it for the
// runtime's account variables (olserver.py friend-runtime-env) and passes them to the engine. A server
// of such a set is always started with --stop-file and stopped through that file.
namespace show24::online
{
    namespace fs = std::filesystem;

    // The set capability (docs/game-channel.md). The assembler records it in the server part manifest.
    inline constexpr std::string_view capability = "pvp-online-v1";

    // Beta 1: the project's own pairing service and the SHA-256 of its certificate. Kept here only.
    inline constexpr std::string_view default_service = "showpc.aethyrion.org:10030";
    inline constexpr std::string_view default_tls_pin = "73536ba3d7d95956eb19dc840d49a143b299b441883de596cae022cb2f111973";

    // After creating the stop file, Play waits this long for the server to exit before terminating it
    // (olserver.py LAUNCHER_STOP_WAIT: an orderly stop takes at most 65 s).
    inline constexpr std::chrono::seconds stop_wait{75};
    // How long friend-runtime-env may take.
    inline constexpr std::chrono::seconds runtime_env_timeout{30};

    struct service
    {
        std::string address; // host:port
        std::string tls_pin;
    };

    // The Beta 1 defaults. Only a test instance of a fixture build may name another service
    // (LAUNCHER_FIXTURE_SHOW24_PVP_SERVICE and LAUNCHER_FIXTURE_SHOW24_PVP_PIN, both or neither);
    // other builds read nothing from the environment. nullopt for an unusable override.
    std::optional<service> active_service();

    // The server's rule for SHOW24_PVP_NAME: 3 to 16 ASCII letters, digits, '_' or '-'.
    bool valid_name(std::string_view name);

    // What one Play does. capable: the active set declares pvp-online-v1. enabled: the saved switch.
    // connected: the launcher is not in Offline mode and the PC has a network.
    struct choice
    {
        bool stop_file{}; // start the server with --stop-file and stop it through the file
        bool online{};    // PvP variables and friend-runtime-env
    };
    choice choose(bool capable, bool enabled, bool connected);

    // The property readers Play and the switch use; a test passes its own store.
    using property_load = std::function<std::optional<std::string>(const std::string&)>;
    using property_store = std::function<void(const std::string&, const std::string&)>;

    // Show 23 and Show 24 each default to on. Only Show 24 migrates older installs.
    bool enabled(const games::game_descriptor& game);
    bool enabled(const property_load& load, const games::game_descriptor& game = games::show24);
    bool store_enabled(const games::game_descriptor& game, bool value);
    // One-time migration for this launcher version: an install made earlier (property show24-install)
    // whose switch was never touched keeps its old, effectively off, setting. New installs stay on.
    void apply_default_once();
    void apply_default_once(const property_load& load, const property_store& store);

    // An adapter that is up has a usable IPv4 address (not loopback or link-local).
    bool network_available();
    // Online play can be used: the launcher is not offline (launcher_offline: the -offline flag or the
    // saved Offline mode) and the PC has a network. A test instance is always offline; with the fixture
    // service override it counts only the saved Offline mode and needs no network (the fake is loopback).
    // In a test-hooks (rehearsal) build a test instance counts the saved Offline mode and the network.
    bool connected(bool launcher_offline);

    // The variables Play adds to the server's environment with the switch on (and to friend-runtime-env).
    // DD Ranked, Events and Battle Royale also require pvp-dd-modes-v1 on the installed set.
    std::vector<show23::environment_entry> server_variables(const service& pairing, const fs::path& engine,
                                                            std::string_view name, bool dd_modes);

    struct runtime_values
    {
        std::string account_id; // BB_LOCAL_ACCOUNT_ID
        std::string user_name;  // BB_USER_NAME
    };
    // friend-runtime-env's standard output: exactly the lines BB_LOCAL_ACCOUNT_ID=<decimal> and
    // BB_USER_NAME=<name>, once each, with LF or CRLF endings. Show 23 can use the server's
    // saved name and accepts only positive 31-bit accounts. Show 24 must echo the requested name.
    std::optional<runtime_values> parse_runtime_env(std::string_view output, std::string_view expected_name,
                                                    const games::game_descriptor& game = games::show24);

    struct abandoned_match
    {
        std::string_view mode; // one of the fixed names in the server contract
        std::uint64_t since;
    };
    std::optional<abandoned_match> parse_match_status(std::string_view body);
    std::optional<abandoned_match> get_match_status(std::uint16_t web_port, std::stop_token stop = {});

    class match_poller
    {
    public:
        // Play owns the worker. Cancel before stopping the processes and join once they have stopped.
        void start(std::uint16_t web_port);
        void cancel();
        void join();

        bool active() const;
        std::optional<abandoned_match> cached() const;

    private:
        void poll(std::uint16_t web_port, std::stop_token stop);

        mutable std::mutex mutex_;
        bool active_{};
        std::optional<abandoned_match> cached_;
        std::jthread worker_;
    };
}
