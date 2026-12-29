#include "std_include.hpp"
#include "test.hpp"
#include <utils/http.hpp>

#ifdef LAUNCHER_UPDATE_FIXTURE
#include <winsock2.h>
#include <ws2tcpip.h>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <curl/curl.h>
#include <thread>

using namespace std::chrono_literals;

namespace
{
    // Answers every request with `reply`, then keeps the connection open without another byte.
    class silent_server
    {
    public:
        std::atomic_int requests{};

        explicit silent_server(std::string reply) : reply_(std::move(reply))
        {
            WSADATA data{};
            if (WSAStartup(MAKEWORD(2, 2), &data)) throw std::runtime_error("WSAStartup");
            listening_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            int length = sizeof(address);
            if (listening_ == INVALID_SOCKET || bind(listening_, reinterpret_cast<sockaddr*>(&address), length) ||
                listen(listening_, SOMAXCONN) || getsockname(listening_, reinterpret_cast<sockaddr*>(&address), &length))
                throw std::runtime_error("Could not start loopback server");
            port_ = ntohs(address.sin_port);
            _putenv_s("LAUNCHER_FIXTURE_PORT", std::to_string(port_).c_str());
            accept_ = std::jthread([this](std::stop_token stop)
            {
                std::vector<SOCKET> clients;
                while (!stop.stop_requested())
                {
                    fd_set sockets;
                    FD_ZERO(&sockets);
                    FD_SET(listening_, &sockets);
                    timeval interval{0, 20000};
                    if (select(0, &sockets, nullptr, nullptr, &interval) <= 0) continue;
                    const auto client = accept(listening_, nullptr, nullptr);
                    if (client == INVALID_SOCKET) continue;
                    clients.push_back(client);
                    char request[4096];
                    if (recv(client, request, sizeof(request), 0) <= 0) continue;
                    ++requests;
                    if (!reply_.empty()) send(client, reply_.data(), static_cast<int>(reply_.size()), 0);
                }
                for (const auto client : clients) closesocket(client);
            });
        }

        ~silent_server()
        {
            accept_.request_stop();
            accept_.join();
            closesocket(listening_);
            _putenv_s("LAUNCHER_FIXTURE_PORT", "");
            WSACleanup();
        }

        std::string url() const { return "http://127.0.0.1:" + std::to_string(port_) + "/set.json"; }

    private:
        std::string reply_;
        SOCKET listening_{INVALID_SOCKET};
        std::uint16_t port_{};
        std::jthread accept_;
    };
}

// Closing the launcher while an update check reads a small file: stop has to end the request, not start it again.
TEST(http_stop_while_the_answer_arrives_ends_the_request)
{
    silent_server server("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\n{}");
    std::atomic_bool stop{};
    int asked{};
    const auto answer = utils::http::get_data_stream(server.url(), {}, {}, {},
        [&](const char*, std::size_t) { stop = true; return false; },
        [&] { return stop && ++asked < 20; }, 8, 0);
    CHECK(answer && answer->code == CURLE_ABORTED_BY_CALLBACK);
    CHECK(server.requests == 1);
}

TEST(http_stop_while_the_server_is_silent_ends_the_request)
{
    silent_server server("");
    const auto start = std::chrono::steady_clock::now();
    const auto answer = utils::http::get_data_stream(server.url(), {}, {}, {}, [](const char*, std::size_t) { return true; },
        [&] { return std::chrono::steady_clock::now() - start > 300ms; }, 8, 0);
    CHECK(answer && answer->code == CURLE_ABORTED_BY_CALLBACK);
    CHECK(std::chrono::steady_clock::now() - start < 4s);
    CHECK(server.requests == 1);
}
#endif
