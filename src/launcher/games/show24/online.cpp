#include "std_include.hpp"
#include <WinSock2.h>
#include <Windows.h>
#include <iphlpapi.h>

#include "online.hpp"
#include "games/game.hpp"

#include <utils/http.hpp>
#include <utils/properties.hpp>
#include <utils/property_keys.hpp>
#include <utils/string.hpp>
#include <utils/test_instance.hpp>

#include <charconv>
#include <condition_variable>
#include <cstddef>

#pragma comment(lib, "iphlpapi.lib")

namespace show24::online
{
    namespace
    {
        constexpr std::size_t match_body_limit = 4096;

        bool name_character(const char ch)
        {
            return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-';
        }

        bool decimal_account(const std::string_view text, bool show23)
        {
            if (text.empty() || text.size() > 20 || text.front() == '0') return false;
            if (!std::ranges::all_of(text, [](const char ch) { return ch >= '0' && ch <= '9'; })) return false;
            std::uint64_t value{};
            const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
            return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size() && value &&
                (!show23 || value <= 0x7fffffff);
        }

        const char* switch_key(const games::game_descriptor& game)
        {
            return &game == &games::show23 ? property_keys::SHOW23_PLAY_ONLINE : property_keys::SHOW24_PLAY_ONLINE;
        }

#ifdef LAUNCHER_UPDATE_FIXTURE
        std::optional<std::string> fixture_variable(const char* name)
        {
            char value[256]{};
            const auto length = GetEnvironmentVariableA(name, value, sizeof(value));
            if (!length || length >= sizeof(value)) return std::nullopt;
            return std::string(value, length);
        }
#endif
    }

    std::optional<service> active_service()
    {
#ifdef LAUNCHER_UPDATE_FIXTURE
        if (utils::test_instance::active())
        {
            const auto address = fixture_variable("LAUNCHER_FIXTURE_SHOW24_PVP_SERVICE");
            const auto pin = fixture_variable("LAUNCHER_FIXTURE_SHOW24_PVP_PIN");
            if (address || pin)
            {
                // A feature check's loopback fake; nothing else is accepted as an override.
                if (!address || !pin || !address->starts_with("127.") || pin->size() != 64 ||
                    pin->find_first_not_of("0123456789abcdef") != std::string::npos) return std::nullopt;
                return service{*address, *pin};
            }
        }
#endif
        return service{std::string(default_service), std::string(default_tls_pin)};
    }

    bool valid_name(const std::string_view name)
    {
        return name.size() >= 3 && name.size() <= 16 && std::ranges::all_of(name, name_character);
    }

    choice choose(const bool capable, const bool enabled, const bool connected)
    {
        return {capable, capable && enabled && connected};
    }

    bool enabled(const games::game_descriptor& game)
    {
        return enabled(utils::properties::load, game);
    }

    bool enabled(const property_load& load, const games::game_descriptor& game)
    {
        // Only an explicit "false" turns it off: a new install has no saved switch and is on.
        const auto saved = load(switch_key(game));
        return !saved || *saved != "false";
    }

    void apply_default_once()
    {
        apply_default_once(utils::properties::load, utils::properties::store);
    }

    void apply_default_once(const property_load& load, const property_store& store)
    {
        if (load(property_keys::SHOW24_PLAY_ONLINE_DEFAULT)) return;
        // An install made by an earlier version (property show24-install) whose switch was never
        // touched was effectively off; save "false" so the player keeps the behaviour they had. A
        // new install has no show24-install yet, stays unset, and is therefore on. The marker keeps
        // later starts from changing a switch the player already has, including a new install's.
        if (!load(property_keys::SHOW24_PLAY_ONLINE) && load("show24-install"))
            store(property_keys::SHOW24_PLAY_ONLINE, "false");
        store(property_keys::SHOW24_PLAY_ONLINE_DEFAULT, "1");
    }

    bool store_enabled(const games::game_descriptor& game, const bool value)
    {
        const auto text = value ? "true" : "false";
        utils::properties::store(switch_key(game), text);
        return utils::properties::load(switch_key(game)) == text;
    }

    bool network_available()
    {
        ULONG size = 16 * 1024;
        std::vector<std::byte> buffer;
        for (int attempt = 0; attempt < 4; ++attempt)
        {
            buffer.resize(size);
            const auto result = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_SKIP_FRIENDLY_NAME, nullptr,
                reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &size);
            if (result == ERROR_BUFFER_OVERFLOW && size <= 4 * 1024 * 1024) continue;
            if (result != NO_ERROR) return false;
            for (auto adapter = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()); adapter; adapter = adapter->Next)
            {
                if (adapter->OperStatus != IfOperStatusUp || adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
                for (auto unicast = adapter->FirstUnicastAddress; unicast; unicast = unicast->Next)
                {
                    const auto* raw = unicast->Address.lpSockaddr;
                    if (!raw || raw->sa_family != AF_INET) continue;
                    const auto value = ntohl(reinterpret_cast<const sockaddr_in*>(raw)->sin_addr.s_addr);
                    if ((value >> 24) == 127 || (value >> 16) == 0xa9fe || !value) continue;
                    return true;
                }
            }
            return false;
        }
        return false;
    }

    bool connected(const bool launcher_offline)
    {
#ifdef LAUNCHER_UPDATE_FIXTURE
        if (utils::test_instance::active() && (fixture_variable("LAUNCHER_FIXTURE_SHOW24_PVP_SERVICE") ||
            fixture_variable("LAUNCHER_FIXTURE_SHOW23_CONNECTED") == "1"))
            return utils::properties::load(property_keys::OFFLINE_MODE) != "true";
#endif
#ifdef LAUNCHER_BUILD_TEST_HOOKS
        // A rehearsal test instance is offline for the launcher's own release checks only (main.cpp adds
        // the flag); online play follows the saved Offline mode and the network.
        if (utils::test_instance::active())
            return utils::properties::load(property_keys::OFFLINE_MODE) != "true" && network_available();
#endif
        return !launcher_offline && network_available();
    }

    std::vector<show23::environment_entry> server_variables(const service& pairing, const fs::path& engine,
                                                            const std::string_view name, const bool dd_modes)
    {
        const auto wide = [](std::string_view text) { return utils::string::convert(std::string(text)); };
        std::vector<show23::environment_entry> variables{
            {L"SHOW24_PVP_SERVICE", wide(pairing.address)},
            {L"SHOW24_PVP_TLS_PIN", wide(pairing.tls_pin)},
            {L"SHOW24_PVP_ENGINE", engine.native()},
            {L"SHOW24_PVP_DD_CASUAL", L"1"},
            {L"SHOW24_PVP_DD_FRIEND", L"1"},
            {L"SHOW24_PVP_NAME", wide(name)},
        };
        if (dd_modes)
        {
            variables.emplace_back(L"SHOW24_PVP_DD_RANKED", L"1");
            variables.emplace_back(L"SHOW24_PVP_DD_EVENTS", L"1");
            variables.emplace_back(L"SHOW24_PVP_DD_BR", L"1");
        }
        return variables;
    }

    std::optional<runtime_values> parse_runtime_env(std::string_view output, const std::string_view expected_name,
                                                    const games::game_descriptor& game)
    {
        if (output.size() > 1024) return std::nullopt;
        const bool server_name = &game == &games::show23 && !valid_name(expected_name);
        std::optional<std::string> account, user;
        while (!output.empty())
        {
            const auto end = output.find('\n');
            if (end == output.npos) return std::nullopt; // every line ends with a newline (print)
            auto line = output.substr(0, end);
            output.remove_prefix(end + 1);
            if (line.ends_with('\r')) line.remove_suffix(1);
            const auto equals = line.find('=');
            if (equals == line.npos) return std::nullopt;
            const auto key = line.substr(0, equals);
            const auto value = line.substr(equals + 1);
            if (key == "BB_LOCAL_ACCOUNT_ID" && !account && decimal_account(value, &game == &games::show23)) account = std::string(value);
            else if (key == "BB_USER_NAME" && !user && valid_name(value) && (server_name || value == expected_name))
                user = std::string(value);
            else return std::nullopt;
        }
        if (!account || !user) return std::nullopt;
        return runtime_values{std::move(*account), std::move(*user)};
    }

    std::optional<abandoned_match> parse_match_status(const std::string_view body)
    {
        if (body.empty() || body.size() > match_body_limit || body.find('\0') != body.npos) return std::nullopt;
        rapidjson::Document doc;
        doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(body.data(), body.size());
        if (doc.HasParseError() || !doc.IsObject()) return std::nullopt;

        const rapidjson::Value *state{}, *mode{}, *since{};
        for (auto field = doc.MemberBegin(); field != doc.MemberEnd(); ++field)
        {
            const std::string_view key(field->name.GetString(), field->name.GetStringLength());
            auto* target = key == "state" ? &state : key == "mode" ? &mode : key == "since" ? &since : nullptr;
            if (!target) continue;
            if (*target) return std::nullopt;
            *target = &field->value;
        }
        const auto equals = [](const rapidjson::Value* value, std::string_view expected)
        {
            return value && value->IsString() &&
                std::string_view(value->GetString(), value->GetStringLength()) == expected;
        };
        if (!equals(state, "abandoned") || !since || !since->IsUint64()) return std::nullopt;

        for (const std::string_view allowed : {"online_rated", "dd_casual", "dd_friend", "ranked_seasons",
                                                "events", "battle_royale"})
            if (equals(mode, allowed)) return abandoned_match{allowed, since->GetUint64()};
        return std::nullopt;
    }

    std::optional<abandoned_match> get_match_status(const std::uint16_t web_port, const std::stop_token stop)
    {
        const auto body = utils::http::get_loopback_data(games::show24.server_host, web_port, "/__pvp/match",
                                                         match_body_limit, 2, stop);
        return body ? parse_match_status(*body) : std::nullopt;
    }

    void match_poller::start(const std::uint16_t web_port)
    {
        {
            std::lock_guard lock(mutex_);
            active_ = true;
            cached_.reset();
        }
        try
        {
            worker_ = std::jthread([this, web_port](std::stop_token stop)
            {
                try { poll(web_port, stop); }
                catch (...)
                {
                    std::lock_guard lock(mutex_);
                    cached_.reset();
                }
            });
        }
        catch (const std::system_error&) {} // Keep Play available if a status worker cannot start.
    }

    void match_poller::cancel()
    {
        worker_.request_stop();
        std::lock_guard lock(mutex_);
        active_ = false;
        cached_.reset();
    }

    void match_poller::join()
    {
        if (worker_.joinable()) worker_.join();
    }

    bool match_poller::active() const
    {
        std::lock_guard lock(mutex_);
        return active_;
    }

    std::optional<abandoned_match> match_poller::cached() const
    {
        std::lock_guard lock(mutex_);
        return cached_;
    }

    void match_poller::poll(const std::uint16_t web_port, const std::stop_token stop)
    {
        std::condition_variable_any wait;
        std::unique_lock lock(mutex_);
        while (!stop.stop_requested())
        {
            const auto next = std::chrono::steady_clock::now() + std::chrono::seconds(6);
            lock.unlock();
            const auto match = get_match_status(web_port, stop);
            lock.lock();
            if (stop.stop_requested()) break;
            cached_ = match;
            wait.wait_until(lock, stop, next, [] { return false; });
        }
    }
}
