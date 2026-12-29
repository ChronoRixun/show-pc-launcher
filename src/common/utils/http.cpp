#include <WinSock2.h>
#include <WS2tcpip.h>
#include "http.hpp"
#include <algorithm>
#include <chrono>
#include <mutex>
#include <thread>
#include <string_view>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <span>
#include "finally.hpp"
#include "test_instance.hpp"

#pragma comment(lib, "ws2_32.lib")

namespace utils::http
{
    std::optional<std::string> get_loopback_data(const char* host, const std::uint16_t port,
                                               const std::string_view path, const std::size_t limit,
                                               const long timeout_seconds, const std::stop_token stop)
    {
        in_addr address{};
        if (stop.stop_requested() || !port || !path.starts_with('/') || !host ||
            inet_pton(AF_INET, host, &address) != 1 || (ntohl(address.s_addr) >> 24) != 127)
            return std::nullopt;
        auto* curl = curl_easy_init();
        if (!curl) return std::nullopt;
        const auto cleanup = finally([&] { curl_easy_cleanup(curl); });
        const auto url = "http://" + std::string(host) + ":" + std::to_string(port) + std::string(path);
        std::string body(limit, '\0');
        std::span<char> remaining(body);
        const auto write = +[](char* bytes, std::size_t size, std::size_t count, void* context) -> std::size_t
        {
            auto& space = *static_cast<std::span<char>*>(context);
            const auto length = size * count;
            if (length > space.size()) return 0;
            std::memcpy(space.data(), bytes, length);
            space = space.subspan(length);
            return length;
        };
        if (curl_easy_setopt(curl, CURLOPT_URL, url.c_str()) != CURLE_OK ||
            curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http") != CURLE_OK ||
            curl_easy_setopt(curl, CURLOPT_PROXY, "") != CURLE_OK ||
            curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L) != CURLE_OK ||
            curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout_seconds) != CURLE_OK ||
            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write) != CURLE_OK ||
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &remaining) != CURLE_OK)
            return std::nullopt;
        auto* multi = curl_multi_init();
        if (!multi) return std::nullopt;
        const auto cleanup_multi = finally([&] { curl_multi_cleanup(multi); });
        if (curl_multi_add_handle(multi, curl) != CURLM_OK) return std::nullopt;
        const auto remove = finally([&] { curl_multi_remove_handle(multi, curl); });
        while (!stop.stop_requested())
        {
            int running{};
            if (curl_multi_perform(multi, &running) != CURLM_OK) break;
            if (!running)
            {
                int messages{};
                const auto* done = curl_multi_info_read(multi, &messages);
                long status{};
                if (!done || done->msg != CURLMSG_DONE || done->data.result != CURLE_OK ||
                    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status) != CURLE_OK || status != 200)
                    break;
                body.resize(limit - remaining.size());
                return body;
            }
            // Recheck cancellation even if the server sends nothing.
            if (curl_multi_poll(multi, nullptr, 0, 50, nullptr) != CURLM_OK) break;
        }
        return std::nullopt;
    }

#ifdef LAUNCHER_UPDATE_FIXTURE
    std::string fixture_origin()
    {
        if (!test_instance::active() && !test_instance::process_object_suffix().starts_with("-native-tests-")) return {};
        char raw[16]{};
        std::size_t length{};
        if (getenv_s(&length, raw, "LAUNCHER_FIXTURE_PORT") || length < 2) return {};
        const std::string_view input(raw, length - 1);
        unsigned int port = 0;
        const auto [end, error] = std::from_chars(input.data(), input.data() + input.size(), port);
        if (end != input.data() + input.size() || error != std::errc{} || port == 0 || port > 65535) return {};
        return "http://127.0.0.1:" + std::to_string(port);
    }
#endif
    namespace
    {
        bool release_host(const std::string_view url)
        {
#ifdef LAUNCHER_UPDATE_FIXTURE
            if (const auto loopback = fixture_origin(); !loopback.empty()) return url.starts_with(loopback + "/");
#endif
            return url.starts_with("https://api.github.com/") ||
                   url.starts_with("https://github.com/") ||
                   url.starts_with("https://release-assets.githubusercontent.com/") ||
                   url.starts_with("https://objects.githubusercontent.com/");
        }

        size_t check_redirect(char* bytes, const size_t size, const size_t items, void*)
        {
            const auto length = size * items;
            auto header = std::string_view(bytes, length);
            constexpr std::string_view location = "location:";
            if (header.size() < location.size() || !std::equal(location.begin(), location.end(), header.begin(),
                [](char expected, char actual) { return expected == actual || expected - ('a' - 'A') == actual; }))
                return length;
            header.remove_prefix(location.size());
            const auto first = header.find_first_not_of(" \t");
            const auto last = header.find_last_not_of(" \t\r\n");
            if (first == header.npos || last == header.npos) return 0;
            const auto target = header.substr(first, last - first + 1);
            if (target.find_first_of("\\\r\n\t ") != target.npos) return 0;
            return release_host(target) || (target.starts_with('/') && !target.starts_with("//")) ? length : 0;
        }

        void configure_redirects(CURL* curl, const std::string& url)
        {
#ifdef LAUNCHER_UPDATE_FIXTURE
            const auto loopback = fixture_origin();
            if (!loopback.empty() && url.starts_with(loopback + "/"))
            {
                curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http");
                curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
                curl_easy_setopt(curl, CURLOPT_PROXY, "");
                return;
            }
#else
            (void)url;
#endif
            curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
            curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 3L);
            curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https");
            curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "https");
            curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, check_redirect);
            curl_easy_setopt(curl, CURLOPT_PROXY, "");
        }

        struct asset_transfer
        {
            CURL* curl{};
            const std::function<bool(const asset_response&, const char*, std::size_t)>& write;
            const std::function<bool()>& cancelled;
            asset_response reply{};
            std::chrono::steady_clock::time_point last_data = std::chrono::steady_clock::now();
            curl_off_t received{};
            std::exception_ptr exception{};
        };

        size_t asset_header(char* bytes, size_t size, size_t items, void* context)
        {
            const auto length = check_redirect(bytes, size, items, nullptr);
            if (!length) return 0;
            auto& transfer = *static_cast<asset_transfer*>(context);
            const std::string_view header(bytes, length);
            try
            {
                if (header.starts_with("HTTP/")) transfer.reply = {};
                const auto name_end = header.find(':');
                if (name_end == header.npos) return length;
                const auto name = header.substr(0, name_end);
                const auto first = header.find_first_not_of(" \t", name_end + 1);
                const auto last = header.find_last_not_of(" \t\r\n");
                if (first == header.npos || last < first) return length;
                const auto value = header.substr(first, last - first + 1);
                const auto matches = [&](std::string_view key)
                {
                    return std::ranges::equal(key, name, [](char expected, char actual)
                    {
                        return expected == actual || expected - ('a' - 'A') == actual;
                    });
                };
                if (matches("etag") && value.size() <= 512) transfer.reply.etag = value;
                if (matches("content-range") && value.size() <= 128) transfer.reply.content_range = value;
            }
            catch (...)
            {
                transfer.exception = std::current_exception();
                return 0;
            }
            return length;
        }

        size_t asset_body(char* bytes, size_t size, size_t items, void* context)
        {
            auto& transfer = *static_cast<asset_transfer*>(context);
            curl_easy_getinfo(transfer.curl, CURLINFO_RESPONSE_CODE, &transfer.reply.status);
            if (transfer.reply.status != 200 && transfer.reply.status != 206) return 0;
            try
            {
                return transfer.write(transfer.reply, bytes, size * items) ? size * items : 0;
            }
            catch (...)
            {
                transfer.exception = std::current_exception();
                return 0;
            }
        }

        int asset_progress(void* context, curl_off_t, curl_off_t received, curl_off_t, curl_off_t)
        {
            auto& transfer = *static_cast<asset_transfer*>(context);
            const auto now = std::chrono::steady_clock::now();
            if (received != transfer.received)
            {
                transfer.received = received;
                transfer.last_data = now;
            }
            try
            {
                return (transfer.cancelled && transfer.cancelled()) ||
                    now - transfer.last_data > std::chrono::seconds(90) ? 1 : 0;
            }
            catch (...)
            {
                transfer.exception = std::current_exception();
                return 1;
            }
        }

        struct progress_helper
        {
            const std::function<bool(size_t, size_t, size_t)>* callback{};
            const std::function<bool()>* stop{};
            std::exception_ptr exception{};
            std::chrono::high_resolution_clock::time_point start{};
        };

        struct stream_helper
        {
            const std::function<bool(const char*, size_t)>* callback{};
            std::exception_ptr exception{};
            curl_off_t bytes_written{};  // Track total bytes written across retries for resume support
            bool aborted_by_callback{};  // Distinct from a real write failure so the caller can skip retry
            CURL* curl{};                // Needed to read the response code from inside the write callback
            bool resume_requested{};     // Whether this attempt asked the server to resume
            bool response_checked{};     // One-shot guard, reset per attempt
            bool range_ignored{};        // Resume asked for, but the server restarted the body at byte 0
        };

        int progress_callback(void* clientp, const curl_off_t dltotal, const curl_off_t dlnow, const curl_off_t /*ultotal*/, const curl_off_t /*ulnow*/)
        {
            auto* helper = static_cast<progress_helper*>(clientp);

            try
            {
                const auto now = std::chrono::high_resolution_clock::now();
                const auto count = std::max(1, static_cast<int>(std::chrono::duration_cast<
                    std::chrono::seconds>(now - helper->start).count()));
                const auto speed = dlnow / count;

                // Asked about once a second, also while the server sends nothing.
                if (helper->stop && *helper->stop && (*helper->stop)()) return 1;

                if (*helper->callback)
                {
                    // Callback returns false to abort
                    if (!(*helper->callback)(dlnow, dltotal, speed))
                    {
                        return 1; // Abort transfer
                    }
                }
            }
            catch (...)
            {
                helper->exception = std::current_exception();
                return -1;
            }

            return 0;
        }

        size_t write_callback(void* contents, const size_t size, const size_t nmemb, void* userp)
        {
            auto* buffer = static_cast<std::string*>(userp);

            const auto total_size = size * nmemb;
            buffer->append(static_cast<char*>(contents), total_size);
            return total_size;
        }

        size_t write_callback_stream(void* contents, const size_t size, const size_t nmemb, void* userp)
        {
            const auto total_size = size * nmemb;
            auto* write_helper = static_cast<stream_helper*>(userp);

            // A server that ignores Range answers 200 with the whole entity; appending that to an
            // existing partial would silently corrupt it, so bail before a single byte reaches the caller.
            if (!write_helper->response_checked)
            {
                write_helper->response_checked = true;

                if (write_helper->resume_requested && write_helper->curl)
                {
                    long response_code = 0;
                    curl_easy_getinfo(write_helper->curl, CURLINFO_RESPONSE_CODE, &response_code);
                    if (response_code == 200)
                    {
                        write_helper->range_ignored = true;
                        return 0;
                    }
                }
            }

            try
            {
                if (*write_helper->callback)
                {
                    // Callback returns false to abort
                    if (!(*write_helper->callback)(static_cast<char*>(contents), total_size))
                    {
                        write_helper->aborted_by_callback = true;
                        return 0; // Abort transfer
                    }
                }
                // Track bytes written for resume support across retries
                write_helper->bytes_written += total_size;
            }
            catch (...)
            {
                write_helper->exception = std::current_exception();
                return 0; // Abort on exception
            }

            return total_size;
        }

        // Pools connections, DNS and TLS sessions across downloads so each file skips the handshake. Never freed:
        // a download thread still running at exit would otherwise hit a destroyed share.
        CURLSH* get_download_share()
        {
            static auto* share = []()
            {
                static auto* locks = new std::mutex[CURL_LOCK_DATA_LAST];

                auto* handle = curl_share_init();
                if (!handle)
                {
                    return handle;
                }

                curl_share_setopt(handle, CURLSHOPT_LOCKFUNC, +[](CURL*, curl_lock_data data, curl_lock_access, void*)
                {
                    locks[data].lock();
                });
                curl_share_setopt(handle, CURLSHOPT_UNLOCKFUNC, +[](CURL*, curl_lock_data data, void*)
                {
                    locks[data].unlock();
                });
                curl_share_setopt(handle, CURLSHOPT_SHARE, CURL_LOCK_DATA_CONNECT);
                curl_share_setopt(handle, CURLSHOPT_SHARE, CURL_LOCK_DATA_DNS);
                curl_share_setopt(handle, CURLSHOPT_SHARE, CURL_LOCK_DATA_SSL_SESSION);
                return handle;
            }();

            return share;
        }

        bool should_retry_request(const CURLcode code, const unsigned int response_code)
        {
            // Don't retry user cancellations
            if (code == CURLE_ABORTED_BY_CALLBACK)
            {
                return false;
            }

            // Don't retry if request succeeded (200-299 or 206 Partial Content)
            if (code == CURLE_OK && response_code >= 200 && response_code < 300)
            {
                return false;
            }

            // Don't retry HTTP 416 Range Not Satisfiable - caller should delete partial and start fresh
            if (code == CURLE_OK && response_code == 416)
            {
                return false;
            }

            // Client errors are deterministic; only timeouts and rate limits are worth another attempt
            if (code == CURLE_OK && response_code >= 400 && response_code < 500 &&
                response_code != 408 && response_code != 429)
            {
                return false;
            }

            return true;
        }
    }

    std::optional<result> get_release_asset(const std::string& url, const headers& request_headers,
        const std::function<bool(const asset_response&, const char*, std::size_t)>& write,
        const std::function<bool()>& cancelled)
    {
        if (!release_host(url)) return std::nullopt;
        auto* curl = curl_easy_init();
        if (!curl) return std::nullopt;
        curl_slist* headers = nullptr;
        const auto clean = utils::finally([&]
        {
            curl_easy_cleanup(curl);
            curl_slist_free_all(headers);
        });
        for (const auto& [name, value] : request_headers)
        {
            const auto line = name + ": " + value;
            auto* next = curl_slist_append(headers, line.c_str());
            if (!next) return std::nullopt;
            headers = next;
        }
        asset_transfer transfer{curl, write, cancelled};
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        configure_redirects(curl, url);
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, asset_header);
        curl_easy_setopt(curl, CURLOPT_HEADERDATA, &transfer);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, asset_body);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &transfer);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, asset_progress);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &transfer);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        // Separate connections for range workers. The old shared connection pool is used by
        // serial metadata requests and cannot be used across concurrent curl easy handles.
        curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 30L);
        // Track stalls by idle time above so that even very slow transfers can keep running.
        const auto code = curl_easy_perform(curl);
        if (transfer.exception) std::rethrow_exception(transfer.exception);
        long status{};
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
        return result{code, static_cast<unsigned int>(status)};
    }

    std::optional<result> get_small(const std::string& url, const std::string_view origin, const std::size_t limit, const long timeout_seconds)
    {
        bool loopback = false;
#ifdef LAUNCHER_UPDATE_FIXTURE
        const auto local = fixture_origin();
        loopback = !local.empty() && origin == local;
#endif
        if (origin.empty() || !url.starts_with(std::string(origin) + "/") || (!loopback && !origin.starts_with("https://")) ||
            url.find_first_of("\\\r\n\t ") != url.npos)
            return std::nullopt;
        auto* curl = curl_easy_init();
        if (!curl) return std::nullopt;
        const auto cleanup = finally([&] { curl_easy_cleanup(curl); });
        struct sink
        {
            std::string body;
            std::size_t limit{};
            bool too_large{};
        } received{{}, limit};
        const auto write = +[](char* bytes, std::size_t size, std::size_t count, void* context) -> std::size_t
        {
            auto& into = *static_cast<sink*>(context);
            const auto length = size * count;
            if (length > into.limit - into.body.size())
            {
                into.too_large = true;
                return 0;
            }
            into.body.append(bytes, length);
            return length;
        };
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, loopback ? "http" : "https");
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
        curl_easy_setopt(curl, CURLOPT_PROXY, "");
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, (std::min)(timeout_seconds, 5L));
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout_seconds);
        curl_easy_setopt(curl, CURLOPT_MAXFILESIZE_LARGE, static_cast<curl_off_t>(limit));
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &received);
        result answer{};
        answer.code = curl_easy_perform(curl);
        if (received.too_large) answer.code = CURLE_FILESIZE_EXCEEDED;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &answer.response_code);
        answer.buffer = std::move(received.body);
        return answer;
    }

    std::optional<result> get_data(const std::string& url, const std::string& fields,
        const headers& headers, const std::function<bool(size_t, size_t, size_t)>& callback, int timeout, uint32_t retries)
    {
        if (!release_host(url)) return std::nullopt;
        curl_slist* header_list = nullptr;
        auto* curl = curl_easy_init();
        if (!curl)
        {
            return {};
        }

        auto _ = utils::finally([&]()
        {
            curl_slist_free_all(header_list);
            curl_easy_cleanup(curl);
        });

        for (const auto& header : headers)
        {
            auto data = header.first + ": " + header.second;
            header_list = curl_slist_append(header_list, data.data());
        }

        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, header_list);
        curl_easy_setopt(curl, CURLOPT_URL, url.data());
        configure_redirects(curl, url);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout);

        // Connection timeout - fail if can't connect within 30 seconds
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 30L);

        // Stall detection - abort if speed drops below 1000 bytes/sec for 60 seconds
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1000L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 60L);

        if (!fields.empty())
        {
            curl_easy_setopt(curl, CURLOPT_POSTFIELDS, fields.data());
        }

        CURLcode last_code = CURLE_OK;
        unsigned int last_response_code = 0;
        std::string last_buffer{};

        // Retry loop
        for (auto i = 0u; i < retries + 1; ++i)
        {
            std::string buffer{};
            progress_helper helper{};
            helper.callback = &callback;

            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &buffer);
            curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, progress_callback);
            curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &helper);
            curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0);

            const auto code = curl_easy_perform(curl);
            unsigned int response_code{};
            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response_code);

            // Track last error for reporting if all retries fail
            last_code = code;
            last_response_code = response_code;

            if (helper.exception)
            {
                std::rethrow_exception(helper.exception);
            }

            // Check if we should retry this request
            if (!should_retry_request(code, response_code))
            {
                result result;
                result.code = code;
                result.response_code = response_code;
                result.buffer = std::move(buffer);
                return result;
            }

            last_buffer = std::move(buffer);

            // If we have more retries left, wait a bit before trying again
            if (i < retries)
            {
                printf("HTTP request failed for %s (code: %d, response: %u), retrying in 1s... (attempt %u/%u)\n",
                    url.data(), code, response_code, i + 1, retries);
                std::this_thread::sleep_for(std::chrono::milliseconds(1000));
            }
        }

        // All retries failed - return the last error with its body so callers can read the server's reason
        result result;
        result.code = last_code;
        result.response_code = last_response_code;
        result.buffer = std::move(last_buffer);
        return result;
    }

    std::optional<result> get_data_stream(const std::string& url, const headers& headers,
        const std::string& fields, const std::function<bool(size_t, size_t, size_t)>& progress_callback_,
        const std::function<bool(const char*, size_t)>& stream_callback, const std::function<bool()>& on_abort,
        int timeout, uint32_t retries, uint64_t initial_offset)
    {
        if (!release_host(url)) return std::nullopt;
        curl_slist* header_list = nullptr;
        auto* curl = curl_easy_init();
        if (!curl)
        {
            return {};
        }

        auto _ = utils::finally([&]()
        {
            curl_slist_free_all(header_list);
            curl_easy_cleanup(curl);
        });

        // Set up headers
        for (const auto& header : headers)
        {
            auto data = header.first + ": " + header.second;
            header_list = curl_slist_append(header_list, data.data());
        }

        // Set common curl options
        if (auto* share = get_download_share())
        {
            curl_easy_setopt(curl, CURLOPT_SHARE, share);
        }
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, header_list);
        curl_easy_setopt(curl, CURLOPT_URL, url.data());
        configure_redirects(curl, url);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout);

        // Connection timeout - fail if can't connect within 30 seconds
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 30L);

        // Stall detection - abort if speed drops below 1000 bytes/sec for 60 seconds
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1000L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 60L);

        if (!fields.empty())
        {
            curl_easy_setopt(curl, CURLOPT_POSTFIELDS, fields.data());
        }

        CURLcode last_code = CURLE_OK;
        unsigned int last_response_code = 0;

        // Keep stream_helper outside retry loop so bytes_written accumulates across retries
        stream_helper write_helper{};
        write_helper.callback = &stream_callback;
        write_helper.curl = curl;
        // Seeded by the caller from bytes already on disk, so resume survives a launcher restart
        write_helper.bytes_written = static_cast<curl_off_t>(initial_offset);

        // Manual counter so callback aborts (pause) don't burn retry slots
        uint32_t attempt = 0;
        while (true)
        {
            progress_helper helper{};
            helper.callback = &progress_callback_;
            helper.stop = &on_abort;
            helper.start = std::chrono::high_resolution_clock::now();

            write_helper.response_checked = false;
            write_helper.resume_requested = write_helper.bytes_written > 0;

            // Resume from bytes already on disk, plus anything written by an earlier internal retry
            if (write_helper.resume_requested)
            {
                curl_easy_setopt(curl, CURLOPT_RESUME_FROM_LARGE, write_helper.bytes_written);
            }

            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback_stream);
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &write_helper);
            curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, progress_callback);
            curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &helper);
            curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0);

            const auto code = curl_easy_perform(curl);
            unsigned int response_code{};
            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response_code);

            last_code = code;
            last_response_code = response_code;

            if (helper.exception)
            {
                std::rethrow_exception(helper.exception);
            }

            if (write_helper.exception)
            {
                std::rethrow_exception(write_helper.exception);
            }

            // libcurl rejects a resume answered without Content-Range before our write callback ever runs;
            // the callback guard covers the rest (a bogus Content-Range that still restarts at byte 0).
            const auto range_refused = write_helper.range_ignored ||
                (write_helper.resume_requested && code == CURLE_RANGE_ERROR);

            // Not retryable here: the partial on disk is unusable, so only the caller can recover
            if (range_refused)
            {
                result result;
                result.code = code;
                result.response_code = response_code;
                result.range_ignored = true;
                return result;
            }

            // Stream-callback abort surfaces as CURLE_WRITE_ERROR, progress-callback abort as CURLE_ABORTED_BY_CALLBACK
            if (write_helper.aborted_by_callback || code == CURLE_ABORTED_BY_CALLBACK)
            {
                result result;
                result.code = CURLE_ABORTED_BY_CALLBACK;
                result.response_code = response_code;
                return result;
            }

            if (!should_retry_request(code, response_code))
            {
                result result;
                result.code = code;
                result.response_code = response_code;
                return result;
            }

            if (attempt >= retries)
            {
                break;
            }

            printf("HTTP stream request failed for %s (code: %d, response: %u), retrying in 1s... (attempt %u/%u)\n",
                url.data(), code, response_code, attempt + 1, retries);
            std::this_thread::sleep_for(std::chrono::milliseconds(1000));
            ++attempt;
        }

        // All retries failed - return the actual last error
        result result;
        result.code = last_code;
        result.response_code = last_response_code;
        return result;
    }

    std::future<std::optional<result>> get_data_async(const std::string& url, const std::string& fields,
        const headers& headers, const std::function<int(size_t, size_t, size_t)>& callback, uint32_t retries)
    {
        return std::async(std::launch::async, [url, fields, headers, callback, retries]()
            {
                return get_data(url, fields, headers, callback, 0, retries);
            });
    }
}
