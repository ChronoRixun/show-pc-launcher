#include "std_include.hpp"
#include "test.hpp"
#include "presence/presence.hpp"

#include <atomic>
#include <array>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <versions/records.hpp>
#include <string>
#include <thread>
#include <vector>

// Discord Rich Presence: the frames and JSON Discord expects, the settings' defaults, the pipe names a
// test instance may use, and the worker's state changes against a fake pipe server of our own.

namespace
{
    using namespace std::chrono_literals;

    struct fake_frame
    {
        std::uint32_t op{};
        std::string json;
    };

    std::wstring unique_pipe_base()
    {
        static std::atomic<int> counter{};
        return L"\\\\.\\pipe\\show-pc-test-presence-" + std::to_wstring(GetCurrentProcessId()) + L"-"
            + std::to_wstring(++counter) + L"-";
    }

    // A Discord pipe of our own: op 0 handshake in, READY out, then every frame it receives is kept
    // for the test. With close_after_ready it drops the connection right after READY, so the worker
    // has to notice a broken pipe.
    class fake_discord
    {
    public:
        explicit fake_discord(const std::wstring& base, const bool close_after_ready = false)
            : name_(base + L"0"), close_after_ready_(close_after_ready)
        {
            stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            listening_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            thread_ = std::jthread([this](const std::stop_token stop) { serve(stop); });
            // The first pipe instance is there before a worker can try to open it.
            WaitForSingleObject(listening_, 2000);
        }

        ~fake_discord()
        {
            thread_.request_stop();
            SetEvent(stop_);
            thread_.join();
            CloseHandle(stop_);
            CloseHandle(listening_);
        }

        int connections() const
        {
            std::lock_guard lock(mutex_);
            return connections_;
        }

        std::vector<fake_frame> frames() const
        {
            std::lock_guard lock(mutex_);
            return frames_;
        }

        bool wait_frames(const std::size_t count, const std::chrono::milliseconds timeout)
        {
            std::unique_lock lock(mutex_);
            return frames_ready_.wait_for(lock, timeout, [&] { return frames_.size() >= count; });
        }

        bool wait_connections(const int count, const std::chrono::milliseconds timeout)
        {
            std::unique_lock lock(mutex_);
            return connected_.wait_for(lock, timeout, [&] { return connections_ >= count; });
        }

    private:
        enum class io
        {
            ok,
            timeout,
            closed,
        };

        std::wstring name_;
        bool close_after_ready_;
        HANDLE stop_{};
        HANDLE listening_{};
        std::jthread thread_;
        mutable std::mutex mutex_;
        std::condition_variable frames_ready_;
        std::condition_variable connected_;
        int connections_{};
        std::vector<fake_frame> frames_;

        static io read_some(const HANDLE pipe, const HANDLE event, std::string& out)
        {
            char buffer[16 * 1024];
            OVERLAPPED overlapped{};
            overlapped.hEvent = event;
            ResetEvent(event);
            DWORD done = 0;
            const BOOL started = ReadFile(pipe, buffer, sizeof(buffer), &done, &overlapped);
            if (!started)
            {
                if (GetLastError() != ERROR_IO_PENDING)
                {
                    return io::closed;
                }
                if (WaitForSingleObject(event, 100) != WAIT_OBJECT_0)
                {
                    CancelIoEx(pipe, &overlapped);
                    // A message that arrived just before the cancel is still a message.
                    if (!GetOverlappedResult(pipe, &overlapped, &done, TRUE) || done == 0) return io::timeout;
                    out.assign(buffer, done);
                    return io::ok;
                }
                if (!GetOverlappedResult(pipe, &overlapped, &done, FALSE))
                {
                    return io::closed;
                }
            }
            if (done == 0)
            {
                return io::closed;
            }
            out.assign(buffer, done);
            return io::ok;
        }

        static bool write_all(const HANDLE pipe, const HANDLE event, const std::string_view bytes)
        {
            std::size_t written = 0;
            while (written < bytes.size())
            {
                OVERLAPPED overlapped{};
                overlapped.hEvent = event;
                ResetEvent(event);
                DWORD done = 0;
                const BOOL started = WriteFile(pipe, bytes.data() + written,
                    static_cast<DWORD>(bytes.size() - written), &done, &overlapped);
                if (!started)
                {
                    if (GetLastError() != ERROR_IO_PENDING)
                    {
                        return false;
                    }
                    if (WaitForSingleObject(event, 1000) != WAIT_OBJECT_0)
                    {
                        CancelIoEx(pipe, &overlapped);
                        WaitForSingleObject(event, 100);
                        GetOverlappedResult(pipe, &overlapped, &done, TRUE);
                        return false;
                    }
                    if (!GetOverlappedResult(pipe, &overlapped, &done, FALSE))
                    {
                        return false;
                    }
                }
                if (done == 0)
                {
                    return false;
                }
                written += done;
            }
            return true;
        }

        void record(const fake_frame& frame)
        {
            {
                std::lock_guard lock(mutex_);
                frames_.push_back(frame);
            }
            frames_ready_.notify_all();
        }

        void serve_client(const HANDLE pipe, const std::stop_token stop)
        {
            const auto event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!event)
            {
                return;
            }
            const auto ready = discord_ipc::encode(discord_ipc::op_frame,
                "{\"cmd\":\"DISPATCH\",\"evt\":\"READY\",\"data\":{\"v\":1},\"nonce\":null}");
            const bool sent = write_all(pipe, event, ready);
            std::string inbox;
            while (sent && !close_after_ready_ && !stop.stop_requested())
            {
                std::string chunk;
                const auto result = read_some(pipe, event, chunk);
                if (result == io::closed)
                {
                    break;
                }
                if (result == io::timeout)
                {
                    continue;
                }
                inbox += chunk;
                for (;;)
                {
                    std::size_t used = 0;
                    const auto frame = discord_ipc::decode(inbox, used);
                    if (!frame)
                    {
                        break;
                    }
                    inbox.erase(0, used);
                    record({frame->op, frame->json});
                    if (frame->op == discord_ipc::op_ping)
                    {
                        write_all(pipe, event, discord_ipc::encode(discord_ipc::op_pong, frame->json));
                    }
                }
            }
            CloseHandle(event);
        }

        void serve(const std::stop_token stop)
        {
            while (!stop.stop_requested())
            {
                const auto pipe = CreateNamedPipeW(name_.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
                    PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, 1, 64 * 1024, 64 * 1024, 0, nullptr);
                if (pipe == INVALID_HANDLE_VALUE)
                {
                    return;
                }
                SetEvent(listening_);
                const auto event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
                OVERLAPPED overlapped{};
                overlapped.hEvent = event;
                bool connected = ConnectNamedPipe(pipe, &overlapped) != FALSE;
                if (!connected)
                {
                    const auto error = GetLastError();
                    connected = error == ERROR_PIPE_CONNECTED;
                    if (!connected && error == ERROR_IO_PENDING)
                    {
                        while (!stop.stop_requested() && WaitForSingleObject(event, 100) != WAIT_OBJECT_0)
                        {
                        }
                        DWORD ignored = 0;
                        connected = GetOverlappedResult(pipe, &overlapped, &ignored, FALSE) != FALSE;
                    }
                }
                if (connected)
                {
                    {
                        std::lock_guard lock(mutex_);
                        ++connections_;
                    }
                    connected_.notify_all();
                    serve_client(pipe, stop);
                }
                CancelIoEx(pipe, nullptr);
                DisconnectNamedPipe(pipe);
                CloseHandle(pipe);
                CloseHandle(event);
            }
        }
    };

    presence::options worker_options(const std::wstring& base, const bool& enabled,
                                     std::vector<std::string>& log)
    {
        presence::options options;
        options.pipe_base = base;
        options.pid = 4321;
        options.handshake_timeout = 1500ms;
        options.send_timeout = 500ms;
        options.enabled = [&enabled] { return enabled; };
        options.log = [&log](const std::string_view line) { log.emplace_back(line); };
        return options;
    }

    bool contains(const std::string& text, const std::string_view part)
    {
        return text.find(part) != std::string::npos;
    }
}

TEST(discord_presence_frames_encode_and_decode)
{
    const auto bytes = discord_ipc::encode(discord_ipc::op_frame, "{\"a\":1}");
    CHECK(bytes.size() == 8 + 7);
    CHECK(static_cast<unsigned char>(bytes[0]) == discord_ipc::op_frame);
    CHECK(bytes[1] == 0 && bytes[2] == 0 && bytes[3] == 0);
    CHECK(static_cast<unsigned char>(bytes[4]) == 7);
    CHECK(bytes.substr(8) == "{\"a\":1}");

    std::size_t used = 0;
    const auto one = discord_ipc::decode(bytes, used);
    CHECK(one && one->op == discord_ipc::op_frame && one->json == "{\"a\":1}");
    CHECK(used == bytes.size());

    // Split across reads, and two frames back to back.
    used = 999;
    CHECK(!discord_ipc::decode(bytes.substr(0, 5), used) && used == 0);
    used = 999;
    CHECK(!discord_ipc::decode(bytes.substr(0, 12), used) && used == 0);
    const auto two = discord_ipc::encode(discord_ipc::op_ping, "{}") + discord_ipc::encode(discord_ipc::op_pong, "{}");
    used = 0;
    const auto first = discord_ipc::decode(two, used);
    CHECK(first && first->op == discord_ipc::op_ping && used == 10);
    const auto second = discord_ipc::decode(std::string_view(two).substr(10), used);
    CHECK(second && second->op == discord_ipc::op_pong && used == 10);

    // A frame longer than Discord ever sends is not trusted.
    std::string huge(8, '\0');
    huge[0] = 1;
    huge[4] = static_cast<char>(0xff);
    huge[5] = static_cast<char>(0xff);
    huge[6] = 1;
    used = 0;
    CHECK(!discord_ipc::decode(huge, used));
    CHECK(used == huge.size());
}

TEST(discord_presence_json_is_what_discord_expects)
{
    CHECK(presence::handshake_json() == "{\"v\":1,\"client_id\":\"1581873832975794228\"}");

    CHECK(presence::set_activity_json(4321, presence::game::show23, 1700000000, "7")
        == "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":4321,\"activity\":{\"details\":\"Playing MLB The Show 23\","
           "\"timestamps\":{\"start\":1700000000},\"assets\":{\"large_image\":\"show23\","
           "\"large_text\":\"MLB The Show 23\",\"small_image\":\"launcher\",\"small_text\":\"show-pc launcher\"},"
           "\"buttons\":[{\"label\":\"Get the launcher\","
           "\"url\":\"https://github.com/ChronoRixun/show-pc-launcher/releases/latest\"},"
           "{\"label\":\"Join the community\",\"url\":\"https://discord.gg/JBuaZCGhxF\"}]}},\"nonce\":\"7\"}");

    CHECK(presence::clear_activity_json(4321, "8")
        == "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":4321},\"nonce\":\"8\"}");

    const std::array games{presence::game::show20, presence::game::show21, presence::game::show22,
        presence::game::show23, presence::game::show24, presence::game::show24intl, presence::game::show26};
    for (const auto which : games)
    {
        const auto title = std::string(presence::title_of(which));
        const auto json = presence::set_activity_json(99, which, 1700000000, "1");
        CHECK(contains(json, "\"details\":\"Playing " + title + "\""));
        CHECK(contains(json, "\"large_image\":\"" + std::string(presence::image_of(which)) + "\""));
        CHECK(contains(json, "\"large_text\":\"" + title + "\""));
        CHECK(contains(json, "\"small_image\":\"launcher\""));
        CHECK(contains(json, "\"small_text\":\"show-pc launcher\""));
        CHECK(contains(json, "\"label\":\"Get the launcher\""));
        CHECK(contains(json, "\"label\":\"Join the community\""));
    }
    CHECK(presence::image_of(presence::game::show20) == "show20");
    CHECK(presence::image_of(presence::game::show21) == "show21");
    CHECK(presence::image_of(presence::game::show22) == "show22");
    CHECK(presence::image_of(presence::game::show24) == "show24");
    CHECK(presence::image_of(presence::game::show24intl) == "show24intl");
    CHECK(presence::image_of(presence::game::show26) == "show26");
    CHECK(presence::details_of(presence::game::show21) == "Playing MLB The Show 21");
    CHECK(presence::details_of(presence::game::show22) == "Playing MLB The Show 22");
    CHECK(presence::details_of(presence::game::show24intl) == "Playing MLB The Show 24 International Classic");
    CHECK(presence::details_of(presence::game::show26) == "Playing MLB The Show 26");

    CHECK(presence::game_of("show20") == presence::game::show20);
    CHECK(presence::game_of("show21") == presence::game::show21);
    CHECK(presence::game_of("show22") == presence::game::show22);
    CHECK(presence::game_of("show23") == presence::game::show23);
    CHECK(presence::game_of("show24") == presence::game::show24);
    CHECK(presence::game_of("show24intl") == presence::game::show24intl);
    CHECK(presence::game_of("show26") == presence::game::show26);
    CHECK(presence::game_of("show15") == presence::game::show15);
    CHECK(presence::game_of("show16") == presence::game::show16);
    CHECK(presence::game_of("fixture") == presence::game::show23);
    CHECK(!presence::game_of("something-else"));

    const auto no_timer = presence::set_activity_json(99, presence::game::show23, 0, "1");
    CHECK(!contains(no_timer, "timestamps"));
}

TEST(discord_presence_of_a_game_by_another_author_is_ours_plus_the_name)
{
    // What our own game shows, with the other title, picture and one more half sentence in the hover text.
    const auto json = [](const presence::activity& shown) { return presence::set_activity_json(4321, shown, "7"); };
    for (const auto& [which, year] : {std::pair{presence::game::show15, "15"}, std::pair{presence::game::show16, "16"}})
    {
        auto expected = json({.which = presence::game::show23, .start_unix = 1700000000});
        const auto replace = [&](const std::string& from, const std::string& to)
        {
            for (auto at = expected.find(from); at != expected.npos; at = expected.find(from, at + to.size())) expected.replace(at, from.size(), to);
        };
        replace("The Show 23", std::string("The Show ") + year);
        replace("show23", std::string("show") + year);
        CHECK(json({.which = which, .start_unix = 1700000000}) == expected);
        const auto title = std::string("\"large_text\":\"MLB The Show ") + year;
        replace(title + "\"", title + ", PC version by Example Author\"");
        const auto named = json({.which = which, .start_unix = 1700000000, .author = "Example Author"});
        CHECK(named == expected && !contains(named, "\"state\""));
    }
    CHECK(contains(json({.which = presence::game::show15, .author = "A \"B\""}), "PC version by A \\\"B\\\"\""));
}

TEST(discord_presence_end_of_one_game_leaves_another_ones_status)
{
    const auto base = unique_pipe_base();
    bool enabled = true;
    std::vector<std::string> log;
    fake_discord server(base);
    presence::worker worker(worker_options(base, enabled, log));

    worker.started({.which = presence::game::show16, .start_unix = 1700000000, .author = "Example Author"});
    CHECK(server.wait_frames(2, 3000ms) && worker.wait_idle(2000ms) && worker.present());
    CHECK(contains(server.frames().back().json, "\"details\":\"Playing MLB The Show 16\""));

    // Another game starts meanwhile: its status replaces this one, and this one's end doesn't clear it.
    worker.started(presence::game::show24, 1700000100);
    CHECK(server.wait_frames(3, 3000ms) && worker.wait_idle(2000ms));
    worker.ended(presence::game::show16);
    CHECK(worker.wait_idle(2000ms) && worker.present());
    CHECK(server.frames().size() == 3 && contains(server.frames().back().json, "Playing MLB The Show 24"));

    worker.ended(presence::game::show24);
    CHECK(server.wait_frames(4, 3000ms) && worker.wait_idle(2000ms));
    CHECK(!worker.present() && !contains(server.frames().back().json, "\"activity\""));
    // Its end again, or an end without a start, sends nothing.
    worker.ended(presence::game::show24);
    CHECK(worker.wait_idle(2000ms) && server.frames().size() == 4);

    // Turned off: nothing is shown for these games either.
    enabled = false;
    worker.started({.which = presence::game::show15, .start_unix = 1700000200, .author = "Example Author"});
    CHECK(worker.wait_idle(2000ms) && !worker.present() && server.frames().size() == 4);
}

TEST(discord_presence_setting_defaults_to_on)
{
    CHECK(presence::enabled_from(std::nullopt));
    CHECK(presence::enabled_from(std::string("true")));
    CHECK(!presence::enabled_from(std::string("false")));

    CHECK(presence::notice_pending(true, std::nullopt));
    CHECK(presence::notice_pending(true, std::string("shown")));
    CHECK(!presence::notice_pending(true, std::string("dismissed")));
    CHECK(!presence::notice_pending(false, std::nullopt));
}

TEST(discord_presence_test_instance_uses_only_its_own_pipe)
{
    CHECK(presence::pipe_base_for(false) == L"\\\\.\\pipe\\discord-ipc-");
    // A test instance never reaches the player's Discord: no fixture name, presence is off.
#ifdef LAUNCHER_UPDATE_FIXTURE
    _putenv_s("LAUNCHER_FIXTURE_DISCORD_PIPE", "");
#endif
    CHECK(presence::pipe_base_for(true).empty());
#ifdef LAUNCHER_UPDATE_FIXTURE
    // The fixture build reads it with getenv_s; the CRT's own copy is what _putenv_s changes.
    _putenv_s("LAUNCHER_FIXTURE_DISCORD_PIPE", "\\\\.\\pipe\\show-pc-fixture-discord-ipc-");
    CHECK(presence::pipe_base_for(true) == L"\\\\.\\pipe\\show-pc-fixture-discord-ipc-");
    _putenv_s("LAUNCHER_FIXTURE_DISCORD_PIPE", "not a pipe name");
    CHECK(presence::pipe_base_for(true).empty());
    _putenv_s("LAUNCHER_FIXTURE_DISCORD_PIPE", "");
    CHECK(presence::pipe_base_for(true).empty());
#endif
}

TEST(discord_presence_state_machine)
{
    const auto base = unique_pipe_base();
    bool enabled = true;
    std::vector<std::string> log;
    fake_discord server(base);
    presence::worker worker(worker_options(base, enabled, log));

    CHECK(worker.wait_idle(1000ms));
    CHECK(!worker.present());

    worker.started(presence::game::show24, 1700000000);
    CHECK(server.wait_frames(2, 3000ms));
    CHECK(worker.wait_idle(2000ms));
    CHECK(worker.present());
    CHECK(worker.last_error().empty());
    auto frames = server.frames();
    CHECK(frames.size() >= 2);
    CHECK(frames[0].op == discord_ipc::op_handshake);
    CHECK(frames[0].json == presence::handshake_json());
    CHECK(frames[1].op == discord_ipc::op_frame);
    CHECK(contains(frames[1].json, "\"cmd\":\"SET_ACTIVITY\""));
    CHECK(contains(frames[1].json, "\"pid\":4321"));
    CHECK(contains(frames[1].json, "\"details\":\"Playing MLB The Show 24\""));
    CHECK(contains(frames[1].json, "\"large_image\":\"show24\""));

    // The same state again sends nothing.
    const auto before = frames.size();
    worker.started(presence::game::show24, 1700000000);
    CHECK(worker.wait_idle(2000ms));
    frames = server.frames();
    CHECK(frames.size() == before);

    worker.stopped();
    CHECK(server.wait_frames(before + 1, 3000ms));
    CHECK(worker.wait_idle(2000ms));
    CHECK(!worker.present());
    frames = server.frames();
    CHECK(frames.back().op == discord_ipc::op_frame);
    CHECK(contains(frames.back().json, "\"cmd\":\"SET_ACTIVITY\""));
    CHECK(contains(frames.back().json, "\"args\":{\"pid\":4321}"));
    CHECK(!contains(frames.back().json, "\"activity\""));

    // Off: a Play sends nothing, and turning it off while an activity is set clears it.
    Sleep(300); // the server has its pipe instance back after the clear above
    worker.started(presence::game::show20, 1700000000);
    CHECK(server.wait_frames(frames.size() + 2, 3000ms));
    CHECK(worker.wait_idle(2000ms));
    CHECK(worker.present());
    enabled = false;
    worker.stopped();
    CHECK(server.wait_frames(frames.size() + 3, 3000ms)); // the worker can be idle before the server has read the clear
    CHECK(worker.wait_idle(2000ms));
    CHECK(!worker.present());
    const auto cleared = server.frames().size();
    worker.started(presence::game::show20, 1700000000);
    CHECK(worker.wait_idle(2000ms));
    CHECK(server.frames().size() == cleared);
    CHECK(!worker.present());

    worker.shutdown();
    CHECK(!worker.present());
}

TEST(discord_presence_setting_off_sets_nothing)
{
    const auto base = unique_pipe_base();
    bool enabled = false;
    std::vector<std::string> log;
    fake_discord server(base);
    presence::worker worker(worker_options(base, enabled, log));

    worker.started(presence::game::show26, 1700000000);
    CHECK(worker.wait_idle(2000ms));
    Sleep(300); // longer than the worker's first idle tick
    CHECK(server.connections() == 0);
    CHECK(!worker.present());
    CHECK(server.frames().empty());
}

TEST(discord_presence_does_not_retry_a_broken_pipe_until_the_next_play)
{
    const auto base = unique_pipe_base();
    bool enabled = true;
    std::vector<std::string> log;
    fake_discord server(base, true); // drops the connection right after READY
    presence::worker worker(worker_options(base, enabled, log));

    worker.started(presence::game::show23, 1700000000);
    CHECK(server.wait_connections(1, 3000ms));
    CHECK(worker.wait_idle(3000ms));
    for (int i = 0; i < 30 && worker.last_error().empty(); ++i)
    {
        Sleep(100);
    }
    CHECK(!worker.last_error().empty());
    CHECK(!worker.present());
    CHECK(log.size() == 1);
    CHECK(contains(log.front(), "Discord presence:"));
    CHECK(!contains(log.front(), "Fixture"));

    // No reconnect on its own, not even after the health tick.
    Sleep(1200);
    CHECK(server.connections() == 1);

    // The next Play asks Discord again.
    worker.started(presence::game::show23, 1700000001);
    CHECK(server.wait_connections(2, 3000ms));
    worker.stopped();
    worker.shutdown();
}

TEST(discord_presence_activity_can_carry_a_mode_for_phase_two)
{
    // Phase 1 sends no type and no state: the plain activity is unchanged.
    const presence::activity plain{presence::game::show24, 5};
    CHECK(presence::activity_json(plain) == presence::activity_json(presence::game::show24, 5));

    presence::activity shown{presence::game::show26, 1700000000};
    shown.details = "Playing Diamond Dynasty";
    shown.state = "Battle Royale 1v1";
    shown.type = presence::activity_type::competing;
    const auto json = presence::activity_json(shown);
    CHECK(json.starts_with("{\"type\":5,\"details\":\"Playing Diamond Dynasty\",\"state\":\"Battle Royale 1v1\","
                           "\"timestamps\":{\"start\":1700000000},"));
    CHECK(json.find("\"large_image\":\"show26\"") != std::string::npos);

    // Text from a server is escaped, never spliced raw into the JSON.
    shown.state = "a \"quoted\" \\ line\n";
    CHECK(presence::activity_json(shown).find("\"state\":\"a \\\"quoted\\\" \\\\ line\\u000a\"") != std::string::npos);

    // A new mode during the same game is a different activity, so the worker sends it.
    presence::activity same_game{presence::game::show26, 1700000000};
    CHECK(!(same_game == shown));
    const presence::activity same_again{presence::game::show26, 1700000000};
    CHECK(same_game == same_again);
}

namespace
{
    constexpr auto menu = R"({"v":1,"game":"show26","status_id":9,"activity":null,"since":111})";
    constexpr auto cpu = R"({"v":1,"game":"show26","status_id":9,"activity":"vsCpu","since":112})";
    constexpr auto dynasty = R"({"v":1,"game":"show26","status_id":13,"activity":null,"since":113})";
    constexpr auto unknown = R"({"v":1,"game":"show26","status_id":9,"activity":"future1","since":114})";

    struct mode_fixture
    {
        const std::filesystem::path root = std::filesystem::temp_directory_path() / ("presence-" + versions::request_id());
        presence::show26_mode::source source{root / "presence.json"};

        mode_fixture() { std::filesystem::create_directory(root); }
        ~mode_fixture()
        {
            std::error_code ignored;
            std::filesystem::remove(source.file, ignored);
            std::filesystem::remove(root, ignored);
        }

        void put(const std::string_view text) const
        {
            std::ofstream file(source.file, std::ios::binary);
            file << text;
            file.close();
            CHECK(file.good());
        }
    };
}

TEST(discord_show26_localized_modes)
{
    using presence::show26_mode::parse;
    const auto check = [](std::string_view input, std::string_view language, std::string_view label, int since)
    {
        const auto result = parse(input, language);
        CHECK(result && result->details == label && result->since == since);
    };
    check(menu, "en", "Main Menu", 111);
    check(cpu, "en", "Exhibition vs. CPU", 112);
    check(dynasty, "en", "Diamond Dynasty", 113);
    check(menu, "es", "Menú principal", 111);
    check(cpu, "es", "Exhibición contra la CPU", 112);
    check(dynasty, "es", "Diamond Dynasty", 113);
    check(menu, "fr", "Menu principal", 111);
    check(cpu, "fr", "Match d'exhibition contre l'IA", 112);
    check(menu, "ru", "Главное меню", 111);
    check(cpu, "ru", "Выставочный матч против ИИ", 112);
    check(unknown, "en", "", 0);
    check(R"({"v":1,"game":"show26","status_id":77,"activity":null,"since":1})", "en", "", 0);
    check(R"({"v":1,"game":"show26","status_id":13,"activity":"vsCpu","since":1})", "en", "", 0);
}

TEST(discord_show26_rejects_incomplete_or_invalid_updates)
{
    using presence::show26_mode::parse;
    CHECK(!parse("", "en"));
    CHECK(!parse(R"({"v":1,"game":"show26",)", "en"));
    CHECK(!parse(R"({"v":1,"game":"show26","status_id":9,"since":1})", "en"));
    CHECK(!parse(std::string(menu) + std::string(160, ' '), "en"));
    CHECK(!parse(std::string(menu) + '\0' + "ignored", "en"));
    const auto invalid = [](std::string_view field, std::string_view replacement)
    {
        std::string input(menu);
        input.replace(input.find(field), field.size(), replacement);
        CHECK(!parse(input, "en"));
    };
    invalid("\"v\":1", "\"v\":2");
    invalid("\"v\":1", "\"v\":1.0");
    invalid("show26", "show24");
    invalid("9", "9.5");
    invalid("9", "\"9\"");
    invalid("null", "false");
    invalid("null", "\"\"");
    invalid("null", "\"bad-id\"");
    invalid("null", "\"vsCpu\\u0000\"");
    invalid("null", "\"123456789012345678901234567890123\"");
    invalid("111", "0");
    invalid("111", "-1");
    invalid("111", "1.5");
    invalid("111", "111,\"since\":112");
}

TEST(discord_show26_reads_only_this_plays_file)
{
    using presence::show26_mode::read;
    mode_fixture fixture;
    const auto missing = read(fixture.source, "en");
    CHECK(missing && missing->details.empty());
    fixture.put(cpu);
    const auto fresh = read(fixture.source, "en");
    CHECK(fresh && fresh->details == "Exhibition vs. CPU" && fresh->since == 112);
    fixture.source.started = {0xffffffffu, 0x7fffffffu};
    const auto stale = read(fixture.source, "en");
    CHECK(stale && stale->details.empty() && !stale->since);
    fixture.source.started = {};
    fixture.put("{");
    CHECK(!read(fixture.source, "en"));
    fixture.put(std::string(menu) + std::string(160, ' '));
    CHECK(!read(fixture.source, "en"));
}

TEST(discord_show26_polls_mode_and_restarts_timer)
{
    mode_fixture fixture;
    fixture.put(menu);
    const auto base = unique_pipe_base();
    std::atomic_bool enabled{true};
    fake_discord server(base);
    presence::options options;
    options.pipe_base = base;
    options.enabled = [&] { return enabled.load(); };
    options.language = [] { return "es"; };
    presence::worker worker(options);
    worker.started_show26(100, fixture.source);
    const auto expect = [&](std::size_t count, std::string_view details, int start)
    {
        CHECK(server.wait_frames(count, 6000ms));
        const auto frames = server.frames();
        CHECK(frames.size() == count);
        if (frames.size() != count) return;
        const auto& json = frames.back().json;
        CHECK(contains(json, "\"details\":\"" + std::string(details) + "\""));
        CHECK(contains(json, "\"timestamps\":{\"start\":" + std::to_string(start) + "}"));
        CHECK(contains(json, "\"large_image\":\"show26\""));
        CHECK(!contains(json, "\"type\"") && !contains(json, "\"state\""));
    };
    expect(2, "Playing MLB The Show 26", 100);
    expect(3, "Menú principal", 111);
    fixture.put(R"({"v":1,"game":"show26","status_id":9,"activity":null,"since":115})");
    expect(4, "Menú principal", 115);
    fixture.put(unknown);
    expect(5, "Playing MLB The Show 26", 100);
    enabled = false;
    worker.stopped();
    CHECK(server.wait_frames(6, 3000ms));
    CHECK(worker.wait_idle());
    fixture.put(cpu);
    worker.started_show26(116, fixture.source);
    CHECK(worker.wait_idle());
    CHECK(!worker.present());
    CHECK(server.connections() == 1);
    CHECK(server.frames().size() == 6);
}
