#include "std_include.hpp"
#include "test.hpp"
#include "tools/checked_download.hpp"

#ifdef LAUNCHER_UPDATE_FIXTURE
#include <winsock2.h>
#include <ws2tcpip.h>
#include <utils/finally.hpp>
#include <versions/records.hpp>
#include <atomic>
#include <cstdlib>
#include <cstdio>
#include <mutex>
#include <span>
#include <thread>

namespace
{
    constexpr std::size_t mib = 1024 * 1024;
    constexpr std::size_t asset_size = 32 * mib;

    struct request
    {
        std::size_t first{}, last{};
        bool range{};
        std::string if_range;
    };

    class server
    {
    public:
        std::string body = [] {
            std::string bytes(asset_size, '\0');
            for (std::size_t i = 0; i < bytes.size(); ++i)
                bytes[i] = static_cast<char>((i / 65536 + i % 251) % 256);
            return bytes;
        }();
        bool ranges = true;
        unsigned throttle_ms{}, simultaneous{};
        std::atomic_int generation{1};
        std::atomic_int drops{};
        std::atomic_bool corrupt{};
        std::atomic_bool corrupt_once{};
        std::atomic_uint active{}, peak{};
        std::mutex mutex;
        std::vector<request> requests;

        server()
        {
            WSADATA data{};
            if (WSAStartup(MAKEWORD(2, 2), &data)) throw std::runtime_error("WSAStartup");
            listening_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            int length = sizeof(address);
            if (listening_ == INVALID_SOCKET ||
                bind(listening_, reinterpret_cast<sockaddr*>(&address), length) ||
                listen(listening_, SOMAXCONN) ||
                getsockname(listening_, reinterpret_cast<sockaddr*>(&address), &length))
                throw std::runtime_error("Could not start loopback server");
            port_ = ntohs(address.sin_port);
            _putenv_s("LAUNCHER_FIXTURE_PORT", std::to_string(port_).c_str());
            accept_ = std::jthread([this](std::stop_token stop)
            {
                while (!stop.stop_requested())
                {
                    fd_set sockets;
                    FD_ZERO(&sockets);
                    FD_SET(listening_, &sockets);
                    timeval interval{0, 50000};
                    if (select(0, &sockets, nullptr, nullptr, &interval) <= 0) continue;
                    const auto client = accept(listening_, nullptr, nullptr);
                    if (client != INVALID_SOCKET) clients_.emplace_back([this, client] { serve(client); });
                }
            });
        }

        ~server()
        {
            accept_.request_stop();
            accept_.join();
            closesocket(listening_);
            clients_.clear();
            _putenv_s("LAUNCHER_FIXTURE_PORT", "");
            WSACleanup();
        }

        std::string url() const { return std::format("http://127.0.0.1:{}/asset.zip", port_); }

        static bool probe(const request& r) { return r.range && r.first == 0 && r.last == 0; }

    private:
        SOCKET listening_{INVALID_SOCKET};
        unsigned short port_{};
        std::jthread accept_;
        std::vector<std::jthread> clients_;

        static bool send_all(SOCKET client, std::string_view bytes)
        {
            while (!bytes.empty())
            {
                const auto sent = send(client, bytes.data(), static_cast<int>(bytes.size()), 0);
                if (sent <= 0) return false;
                bytes.remove_prefix(sent);
            }
            return true;
        }

        void serve(const SOCKET client)
        {
            const auto close = utils::finally([&] { closesocket(client); });
            const DWORD timeout = 2000;
            setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
            setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
            std::string head;
            char buffer[2048]{};
            while (!head.ends_with("\r\n\r\n") && head.size() < 8192)
            {
                const auto received = recv(client, buffer, sizeof(buffer), 0);
                if (received <= 0) return;
                head.append(buffer, received);
            }
            request r{0, body.size() - 1};
            if (const auto range = head.find("\r\nRange: bytes="); range != head.npos)
            {
                const auto start = range + 15;
                const auto dash = head.find('-', start);
                const auto end = head.find('\r', dash);
                if (dash == head.npos || end == head.npos) return;
                r.range = true;
                r.first = std::stoull(head.substr(start, dash - start));
                if (end != dash + 1) r.last = std::stoull(head.substr(dash + 1, end - dash - 1));
            }
            if (const auto validator = head.find("\r\nIf-Range: "); validator != head.npos)
            {
                const auto first = validator + 12;
                r.if_range = head.substr(first, head.find('\r', first) - first);
            }
            {
                std::lock_guard lock(mutex);
                requests.push_back(r);
            }
            const auto etag = std::format("\"fixture-{}\"", generation.load());
            const auto partial = ranges && r.range && (r.if_range.empty() || r.if_range == etag);
            const auto first = partial ? r.first : 0;
            const auto last = partial ? r.last : body.size() - 1;
            if (last < first || last >= body.size()) return;
            const auto length = last - first + 1;
            auto response = std::format("HTTP/1.1 {}\r\nETag: {}\r\nContent-Length: {}\r\nConnection: close\r\n",
                partial ? "206 Partial Content" : "200 OK", etag, length);
            if (partial) response += std::format("Content-Range: bytes {}-{}/{}\r\n", first, last, body.size());
            const auto count = ++active;
            auto previous = peak.load();
            while (count > previous && !peak.compare_exchange_weak(previous, count)) {}
            const auto count_done = utils::finally([&] { --active; });
            if (partial && !probe(r) && simultaneous)
            {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
                while (peak < simultaneous && std::chrono::steady_clock::now() < deadline)
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            if (!send_all(client, response + "\r\n")) return;
            bool drop = false;
            if (partial && !probe(r))
            {
                auto pending = drops.load();
                while (pending > 0 && !drops.compare_exchange_weak(pending, pending - 1)) {}
                drop = pending > 0;
            }
            const auto corrupt_body = !probe(r) && (corrupt || corrupt_once.exchange(false));
            for (std::size_t done = 0; done < length;)
            {
                const auto chunk = std::min<std::size_t>(256 * 1024, length - done);
                const auto bytes = std::string_view(body).substr(first + done, chunk);
                if (throttle_ms && !probe(r)) std::this_thread::sleep_for(std::chrono::milliseconds(throttle_ms));
                if (corrupt_body && done == 0)
                {
                    const auto bad = static_cast<char>(bytes.front() ^ 1);
                    if (!send_all(client, {&bad, 1}) || !send_all(client, bytes.substr(1))) return;
                }
                else if (!send_all(client, bytes)) return;
                done += chunk;
                if (drop && done >= mib) return;
            }
        }
    };

    struct transfer
    {
        std::filesystem::path folder = std::filesystem::temp_directory_path() / ("asset-test-" + versions::request_id());
        std::filesystem::path file = folder / "download.part";
        transfer() { std::filesystem::create_directory(folder); }
        ~transfer() { std::error_code ignored; std::filesystem::remove_all(folder, ignored); }

        std::string run(server& feed, const checked_download::progress_callback& report = {},
                        const checked_download::cancel_check& stop = {})
        {
            return checked_download::download_file(feed.url(), file, feed.body.size(), versions::sha256(feed.body), report, stop);
        }
    };
}

TEST(release_asset_uses_four_ranges_and_retries_a_dropped_connection)
{
    server feed;
    feed.drops = 1;
    feed.throttle_ms = 5;
    feed.simultaneous = 4;
    transfer download;
    CHECK(download.run(feed).empty());
    CHECK(versions::read_record(download.file, asset_size) == feed.body);
    std::lock_guard lock(feed.mutex);
    CHECK(std::ranges::count_if(feed.requests, server::probe) == 1);
    CHECK(std::ranges::count_if(feed.requests, [](const auto& r) { return r.range && !server::probe(r); }) == 5);
    CHECK(feed.peak >= 4);
}

TEST(release_asset_falls_back_when_server_ignores_range)
{
    server feed;
    feed.ranges = false;
    transfer download;
    CHECK(download.run(feed).empty());
    CHECK(versions::read_record(download.file, asset_size) == feed.body);
    std::lock_guard lock(feed.mutex);
    CHECK(std::ranges::count_if(feed.requests, server::probe) == 1);
    CHECK(std::ranges::count_if(feed.requests, [](const auto& r) { return !r.range; }) == 1);
}

TEST(release_asset_small_zip_uses_a_single_request)
{
    server feed;
    feed.body.resize(mib);
    transfer download;
    CHECK(download.run(feed).empty());
    CHECK(versions::read_record(download.file, mib) == feed.body);
    std::lock_guard lock(feed.mutex);
    CHECK(feed.requests.size() == 1);
}

TEST(release_asset_resumes_on_cancel_and_restarts_for_a_changed_etag)
{
    for (const auto changed : {false, true})
    {
        server feed;
        feed.throttle_ms = 20;
        transfer download;
        std::atomic_uint64_t progress{};
        std::uint64_t resumed{};
        const auto stopped = download.run(feed, [&](auto done, auto, auto) { progress = done; },
            [&] { return progress >= 2 * mib; });
        CHECK(stopped == "cancelled");
        CHECK(std::filesystem::exists(download.file.string() + ".resume"));
        std::size_t before{};
        {
            std::lock_guard lock(feed.mutex);
            before = feed.requests.size();
        }
        if (changed) ++feed.generation;
        bool first = true;
        CHECK(download.run(feed, [&](auto done, auto, auto) {
            if (first) resumed = done;
            first = false;
        }).empty());
        CHECK(changed ? resumed == 0 : resumed >= progress);
        CHECK(versions::read_record(download.file, asset_size) == feed.body);
        std::lock_guard lock(feed.mutex);
        const auto fresh = std::span(feed.requests).subspan(before);
        const auto expected = changed ? "\"fixture-2\"" : "\"fixture-1\"";
        CHECK(std::ranges::all_of(fresh, [&](const auto& r) { return server::probe(r) || r.if_range == expected; }));
        CHECK(std::ranges::any_of(fresh, [&](const auto& r) {
            return !server::probe(r) && r.first % (8 * mib) != 0;
        }) == !changed);
    }
}

TEST(release_asset_restarts_cleanly_on_sha_mismatch_and_discards_repeated_corruption)
{
    for (const auto repeated : {false, true})
    {
        server feed;
        feed.corrupt = repeated;
        feed.corrupt_once = !repeated;
        transfer download;
        const auto error = download.run(feed);
        if (repeated)
        {
            CHECK(error.find("SHA-256") != error.npos);
            CHECK(std::filesystem::is_empty(download.folder));
        }
        else
        {
            CHECK(error.empty());
            CHECK(versions::read_record(download.file, asset_size) == feed.body);
        }
        std::lock_guard lock(feed.mutex);
        CHECK(std::ranges::count_if(feed.requests, server::probe) == 2);
        CHECK(std::ranges::count_if(feed.requests, [](const auto& r) { return r.range && !server::probe(r); }) == 8);
    }
}

TEST(release_asset_throttled_loopback_uses_one_four_and_eight_connections)
{
    for (const auto connections : {1u, 4u, 8u})
    {
        const auto reset = utils::finally([] { _putenv_s("SHOW_PC_DOWNLOAD_CONNECTIONS", ""); });
        _putenv_s("SHOW_PC_DOWNLOAD_CONNECTIONS", std::to_string(connections).c_str());
        server feed;
        feed.throttle_ms = 24;
        feed.simultaneous = connections;
        transfer download;
        const auto digest = versions::sha256(feed.body);
        const auto start = std::chrono::steady_clock::now();
        double rate{};
        const auto error = checked_download::download_file(feed.url(), download.file, feed.body.size(), digest,
            [&](auto, auto, auto speed) { rate = std::max(rate, speed); }, {});
        const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        std::printf("    %u connection(s), 32 MiB in %.3f s (%.2f MiB/s), peak %u connections\n",
            connections, elapsed, 32 / elapsed, feed.peak.load());
        CHECK(error.empty());
        CHECK(rate > 0);
        CHECK(feed.peak == connections);
    }
}
#endif
