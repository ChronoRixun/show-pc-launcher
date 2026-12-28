#pragma once

// Discord Rich Presence for the launcher: while a game runs, the player's Discord profile
// shows "Playing MLB The Show <n>", the time since Play, our own art for that game and two buttons.
// The activity is driven by the existing Play start and end of each game; a single worker thread sends
// only on state changes, never blocks the UI or Play, and gives up on the next Play after any pipe
// error. Nothing is sent while no game is running, and the setting (on by default) can turn it off.
//
// Games by other authors (docs/outside-games.md) show the same and nothing more: the launcher knows when it
// started their program and when that ended. Nothing is read from the program or told to it.
//
// The pipe carries the game name, its author for such a game, optional Show 26 mode, start time, art keys and two button URLs.
// No player or online name, path, PC name, account or mod information.

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "discord_ipc.hpp"
#include "show26_mode.hpp"

#include <utils/logger.hpp>
#include <utils/properties.hpp>
#include <utils/property_keys.hpp>
#include <utils/test_instance.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

namespace presence
{
    // "The Show PC" in the Discord Developer Portal: a public application id, no secret is used.
    inline constexpr std::string_view client_id = "1581873832975794228";
    // The small image (the launcher logo) and its hover text.
    inline constexpr std::string_view small_image = "launcher";
    inline constexpr std::string_view small_image_text = "show-pc launcher";
    inline constexpr std::string_view launcher_url = "https://github.com/ChronoRixun/show-pc-launcher/releases/latest";
    // The dedicated invite: shown only here, nowhere else in the launcher.
    inline constexpr std::string_view community_url = "https://discord.gg/JBuaZCGhxF";

    enum class game
    {
        show15,
        show16,
        show20,
        show21,
        show22,
        show23,
        show24,
        show24intl,
        show26,
    };

    // The game a launcher tile plays. The synthetic fixture stands in for Show 23.
    inline std::optional<game> game_of(const std::string_view key)
    {
        if (key == "show15") return game::show15;
        if (key == "show16") return game::show16;
        if (key == "show20") return game::show20;
        if (key == "show21") return game::show21;
        if (key == "show22") return game::show22;
        if (key == "show23" || key == "fixture") return game::show23;
        if (key == "show24") return game::show24;
        if (key == "show24intl") return game::show24intl;
        if (key == "show26") return game::show26;
        return std::nullopt;
    }

    inline std::string_view title_of(const game which)
    {
        switch (which)
        {
        case game::show15: return "MLB The Show 15";
        case game::show16: return "MLB The Show 16";
        case game::show20: return "MLB The Show 20";
        case game::show21: return "MLB The Show 21";
        case game::show22: return "MLB The Show 22";
        case game::show23: return "MLB The Show 23";
        case game::show24: return "MLB The Show 24";
        case game::show24intl: return "MLB The Show 24 International Classic";
        case game::show26: return "MLB The Show 26";
        }
        return "MLB The Show";
    }

    // The large image key uploaded to the application for that game.
    inline std::string_view image_of(const game which)
    {
        switch (which)
        {
        case game::show15: return "show15";
        case game::show16: return "show16";
        case game::show20: return "show20";
        case game::show21: return "show21";
        case game::show22: return "show22";
        case game::show23: return "show23";
        case game::show24: return "show24";
        case game::show24intl: return "show24intl";
        case game::show26: return "show26";
        }
        return "launcher";
    }

    inline std::string details_of(const game which)
    {
        return "Playing " + std::string(title_of(which));
    }

    // Discord's activity types the launcher may use. Phase 1 always plays; phase 2 can mark online and
    // competitive modes as competing.
    enum class activity_type
    {
        playing = 0,
        competing = 5,
    };

    // What Discord shows while a game runs. Show 26 can replace the details and timer during Play.
    struct activity
    {
        game which{game::show23};
        std::int64_t start_unix{};    // Unix seconds; 0: no timer
        std::string details;          // "": "Playing MLB The Show <n>"
        std::string state;            // "": no second line
        activity_type type{activity_type::playing};
        std::string author;           // "": ours; else named in the large picture's hover text

        bool operator==(const activity&) const = default;
    };

    // A JSON string body: quotes, backslashes and control characters escaped (the text is UTF-8).
    inline std::string json_escape(const std::string_view text)
    {
        std::string out;
        out.reserve(text.size());
        for (const char c : text)
        {
            const auto byte = static_cast<unsigned char>(c);
            if (c == '"' || c == '\\')
            {
                out += '\\';
                out += c;
            }
            else if (byte < 0x20)
            {
                constexpr char hex[] = "0123456789abcdef";
                out += "\\u00";
                out += hex[byte >> 4];
                out += hex[byte & 0xf];
            }
            else
            {
                out += c;
            }
        }
        return out;
    }

    inline std::string handshake_json(const std::string_view id)
    {
        return "{\"v\":1,\"client_id\":\"" + std::string(id) + "\"}";
    }

    inline std::string handshake_json()
    {
        return handshake_json(client_id);
    }

    // The activity object Discord shows for `shown`.
    inline std::string activity_json(const activity& shown)
    {
        const auto which = shown.which;
        std::string json;
        if (shown.type != activity_type::playing)
        {
            json += "\"type\":" + std::to_string(static_cast<int>(shown.type)) + ",";
        }
        json = "{" + json + "\"details\":\"" + json_escape(shown.details.empty() ? details_of(which) : shown.details) + "\"";
        if (!shown.state.empty())
        {
            json += ",\"state\":\"" + json_escape(shown.state) + "\"";
        }
        if (shown.start_unix > 0)
        {
            json += ",\"timestamps\":{\"start\":" + std::to_string(shown.start_unix) + "}";
        }
        json += ",\"assets\":{\"large_image\":\"" + std::string(image_of(which)) + "\",\"large_text\":\""
            + std::string(title_of(which)) + (shown.author.empty() ? "" : ", PC version by " + json_escape(shown.author)) + "\",\"small_image\":\"" + std::string(small_image)
            + "\",\"small_text\":\"" + std::string(small_image_text) + "\"}";
        json += ",\"buttons\":[{\"label\":\"Get the launcher\",\"url\":\"" + std::string(launcher_url)
            + "\"},{\"label\":\"Join the community\",\"url\":\"" + std::string(community_url) + "\"}]";
        json += "}";
        return json;
    }

    // Phase 1: "Playing MLB The Show <n>" from `start_unix`.
    inline std::string activity_json(const game which, const std::int64_t start_unix)
    {
        return activity_json(activity{which, start_unix});
    }

    inline std::string set_activity_json(const unsigned long pid, const activity& shown, const std::string_view nonce)
    {
        return "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":" + std::to_string(pid) + ",\"activity\":"
            + activity_json(shown) + "},\"nonce\":\"" + std::string(nonce) + "\"}";
    }

    inline std::string set_activity_json(const unsigned long pid, const game which, const std::int64_t start_unix,
                                        const std::string_view nonce)
    {
        return set_activity_json(pid, activity{which, start_unix}, nonce);
    }

    // Clearing: SET_ACTIVITY with no activity.
    inline std::string clear_activity_json(const unsigned long pid, const std::string_view nonce)
    {
        return "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":" + std::to_string(pid) + "},\"nonce\":\""
            + std::string(nonce) + "\"}";
    }

    // Settings > Game "Show what you're playing on Discord": on unless saved as "false".
    inline bool enabled_from(const std::optional<std::string>& saved)
    {
        return !saved || *saved != "false";
    }

    // The one-time notice: only while presence is on, and never after the player dismissed it.
    inline bool notice_pending(const bool enabled, const std::optional<std::string>& dismissed)
    {
        return enabled && dismissed != "dismissed";
    }

    // The Play start Discord's elapsed timer counts from (Unix seconds).
    inline std::int64_t now_unix()
    {
        return static_cast<std::int64_t>(std::time(nullptr));
    }

    // A fixture build's own pipe name from LAUNCHER_FIXTURE_DISCORD_PIPE (for example
    // \\.\pipe\show-pc-fixture-discord-ipc-), or "" when the variable is absent or unusable. Never read
    // outside a fixture build.
    inline std::wstring fixture_pipe_base()
    {
#ifdef LAUNCHER_UPDATE_FIXTURE
        char raw[520]{};
        std::size_t length{};
        if (getenv_s(&length, raw, "LAUNCHER_FIXTURE_DISCORD_PIPE") || length < 2)
        {
            return {};
        }
        const std::string_view text(raw, length - 1);
        constexpr std::string_view prefix = "\\\\.\\pipe\\";
        if (!text.starts_with(prefix))
        {
            return {};
        }
        for (const char c : text)
        {
            const auto byte = static_cast<unsigned char>(c);
            if (byte < 0x20 || byte >= 0x7f)
            {
                return {};
            }
        }
        return std::wstring(text.begin(), text.end());
#else
        return {};
#endif
    }

    // The pipe names presence may connect to. A test instance gets only the fixture build's own name;
    // with none, presence is off for it and the player's Discord is never touched.
    inline std::wstring pipe_base_for(const bool test_instance)
    {
        if (!test_instance)
        {
            return L"\\\\.\\pipe\\discord-ipc-";
        }
        return fixture_pipe_base();
    }

    struct options
    {
        std::wstring pipe_base; // "": presence is off (a test instance with no fixture pipe)
        std::string application_id{std::string(client_id)};
        unsigned long pid{};
        std::chrono::milliseconds handshake_timeout{2000};
        std::chrono::milliseconds send_timeout{1000};
        // Whether the setting is on, asked at each Play start; null: on.
        std::function<bool()> enabled;
        std::function<std::string()> language;
        // One line per pipe error; null: nothing logged.
        std::function<void(std::string_view)> log;
    };

    // What the launcher uses: the normal Discord pipes and the saved setting.
    inline options launcher_options()
    {
        options result;
        result.pipe_base = pipe_base_for(utils::test_instance::active());
        result.pid = GetCurrentProcessId();
        result.enabled = [] { return enabled_from(utils::properties::load(property_keys::DISCORD_PRESENCE)); };
        result.language = [] { return utils::properties::load(property_keys::LANGUAGE).value_or("en"); };
        result.log = [](const std::string_view line) { utils::logger::write("{}", line); };
        return result;
    }

    // The one worker thread: Play start sets the activity, any Play end (or the setting turning off)
    // clears it. Commands are queued, so the caller - the UI or Play - never waits for Discord.
    class worker
    {
    public:
        explicit worker(options config)
            : config_(std::move(config))
        {
            if (config_.pid == 0)
            {
                config_.pid = GetCurrentProcessId();
            }
            if (config_.pipe_base.empty())
            {
                return; // presence is off for this instance
            }
            ready_ = true;
            thread_ = std::jthread([this](const std::stop_token stop) { run(stop); });
        }

        ~worker()
        {
            shutdown();
        }

        worker(const worker&) = delete;
        worker& operator=(const worker&) = delete;

        // Play started: connect if needed and set this game's activity. Only on a change; a no-op while
        // the setting is off. Never blocks the caller.
        void started(const game which, const std::int64_t start_unix)
        {
            started(activity{which, start_unix});
        }

        void started_show26(const std::int64_t start_unix, show26_mode::source source)
        {
            queue(request::set, activity{game::show26, start_unix}, std::move(source));
        }

        // Play started or the mode changed. Sent only if it differs.
        void started(activity shown)
        {
            queue(request::set, std::move(shown));
        }

        // Play ended (any reason), the setting turned off or the launcher closing: clear and close.
        void stopped()
        {
            queue(request::clear, {});
        }

        // The end of one game's Play when another one may be running too: clears only what it showed itself.
        void ended(const game which)
        {
            {
                std::lock_guard lock(mutex_);
                if (last_ && *last_ != which) return;
            }
            stopped();
        }

        // Stops the thread, clearing an activity first; waits at most about one send timeout.
        void shutdown()
        {
            if (!thread_.joinable())
            {
                return;
            }
            thread_.request_stop();
            {
                std::lock_guard lock(mutex_);
            }
            wake_.notify_all();
            thread_.join();
        }

        // Tests: waits until the worker has finished everything queued.
        bool wait_idle(const std::chrono::milliseconds timeout = std::chrono::milliseconds(5000))
        {
            std::unique_lock lock(mutex_);
            return wake_.wait_for(lock, timeout, [&] { return !busy_; });
        }

        // The last pipe error, one line; "" when the last start went well.
        std::string last_error()
        {
            std::lock_guard lock(mutex_);
            return error_;
        }

        // An activity is set on Discord and not cleared yet.
        bool present() const
        {
            return present_.load();
        }

        bool enabled() const
        {
            return !config_.enabled || config_.enabled();
        }

    private:
        enum class request
        {
            none,
            set,
            clear,
        };

        options config_;
        std::jthread thread_;
        bool ready_{};
        mutable std::mutex mutex_;
        std::condition_variable wake_;
        request pending_{request::none};
        std::optional<game> last_; // the game whose activity was asked for last
        activity pending_activity_;
        show26_mode::source pending_source_;
        bool busy_{};
        std::string error_;
        std::atomic_bool present_{};
        activity current_;
        unsigned long long nonce_{};

        void queue(const request kind, activity shown, show26_mode::source source = {})
        {
            if (!ready_)
            {
                return;
            }
            {
                std::lock_guard lock(mutex_);
                pending_ = kind;
                last_ = kind == request::set ? std::optional(shown.which) : std::nullopt;
                pending_activity_ = std::move(shown);
                pending_source_ = std::move(source);
                busy_ = true;
            }
            wake_.notify_one();
        }

        void fail(discord_ipc::connection& pipe, std::string text)
        {
            pipe.close();
            present_ = false;
            {
                std::lock_guard lock(mutex_);
                error_ = std::move(text);
            }
            if (config_.log)
            {
                config_.log("Discord presence: " + last_error());
            }
        }

        void clear_activity(discord_ipc::connection& pipe)
        {
            if (pipe.is_open())
            {
                pipe.send(discord_ipc::op_frame, clear_activity_json(config_.pid, std::to_string(++nonce_)),
                    static_cast<DWORD>(config_.send_timeout.count()));
            }
            pipe.close();
            present_ = false;
        }

        void set_activity(discord_ipc::connection& pipe, const activity& shown)
        {
            if (!enabled())
            {
                clear_activity(pipe);
                return;
            }
            if (present_.load() && current_ == shown)
            {
                return; // the same state: nothing to send
            }
            if (!pipe.is_open())
            {
                std::string name, error;
                if (!pipe.open(config_.pipe_base, handshake_json(config_.application_id),
                    static_cast<DWORD>(config_.handshake_timeout.count()), name, error))
                {
                    fail(pipe, std::move(error));
                    return;
                }
            }
            if (!pipe.send(discord_ipc::op_frame,
                set_activity_json(config_.pid, shown, std::to_string(++nonce_)),
                static_cast<DWORD>(config_.send_timeout.count())))
            {
                fail(pipe, "Discord didn't take the activity");
                return;
            }
            current_ = shown;
            present_ = true;
            std::lock_guard lock(mutex_);
            error_.clear();
        }

        // Keeps an open pipe healthy between Play events: answers PING, notices Discord's end.
        void keep_alive(discord_ipc::connection& pipe)
        {
            if (!present_.load())
            {
                pipe.close();
                return;
            }
            for (;;)
            {
                const auto message = pipe.wait(0);
                if (!message)
                {
                    if (!pipe.is_open())
                    {
                        const auto why = pipe.problem();
                        fail(pipe, why.empty() ? "Discord closed the connection" : why);
                    }
                    return;
                }
                if (message->op == discord_ipc::op_ping)
                {
                    if (!pipe.send(discord_ipc::op_pong, message->json,
                        static_cast<DWORD>(config_.send_timeout.count())))
                    {
                        fail(pipe, "Discord closed the connection");
                        return;
                    }
                }
                else if (message->op == discord_ipc::op_close)
                {
                    fail(pipe, "Discord closed the connection");
                    return;
                }
            }
        }

        void poll_show26(discord_ipc::connection& pipe, const show26_mode::source& source,
                         const std::int64_t play_start, const std::stop_token stop)
        {
            if (!enabled()) return;
            const auto card = show26_mode::read(source, config_.language ? config_.language() : "en");
            if (!card) return;
            {
                std::lock_guard lock(mutex_);
                if (pending_ != request::none || stop.stop_requested()) return;
            }
            set_activity(pipe, activity{game::show26, card->since ? card->since : play_start,
                std::string(card->details)});
        }

        void run(const std::stop_token stop)
        {
            discord_ipc::connection pipe;
            show26_mode::source source;
            std::int64_t play_start{};
            unsigned ticks{};
            for (;;)
            {
                request kind{request::none};
                activity shown;
                {
                    std::unique_lock lock(mutex_);
                    wake_.wait_for(lock, std::chrono::seconds(1),
                        [&] { return pending_ != request::none || stop.stop_requested(); });
                    if (stop.stop_requested())
                    {
                        if (present_.load())
                        {
                            clear_activity(pipe);
                        }
                        busy_ = false;
                        wake_.notify_all();
                        return;
                    }
                    kind = pending_;
                    if (kind != request::none)
                    {
                        shown = std::move(pending_activity_);
                        source = std::move(pending_source_);
                        play_start = shown.start_unix;
                        ticks = 0;
                        pending_ = request::none;
                    }
                }
                switch (kind)
                {
                case request::set: set_activity(pipe, shown); break;
                case request::clear: clear_activity(pipe); break;
                case request::none:
                    keep_alive(pipe);
                    // Only poll an active connection. A pipe failure still waits for the next Play.
                    if (present_ && !source.file.empty() && ++ticks == 3)
                    {
                        ticks = 0;
                        poll_show26(pipe, source, play_start, stop);
                    }
                    break;
                }
                {
                    std::lock_guard lock(mutex_);
                    busy_ = pending_ != request::none;
                }
                wake_.notify_all();
            }
        }
    };

    // The launcher's worker: one per process, built on first use.
    inline worker& shared()
    {
        static worker instance(launcher_options());
        return instance;
    }
}
