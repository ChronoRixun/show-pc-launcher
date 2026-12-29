#pragma once

#include <string>
#include <optional>
#include <future>
#include <functional>
#include <cstdint>
#include <string_view>
#include <stop_token>
#include <unordered_map>
#include <curl/curl.h>

namespace utils::http
{
#ifdef LAUNCHER_UPDATE_FIXTURE
    std::string fixture_origin();
#endif

    struct result
    {
        CURLcode code{};
        unsigned int response_code{};
        std::string buffer{};
        bool range_ignored{}; // Server answered a resume request with the whole entity; caller must restart at 0
    };

    using headers = std::unordered_map<std::string, std::string>;

    // One bounded GET to a numeric IPv4 loopback address, with no proxy or redirects.
    std::optional<std::string> get_loopback_data(const char* host, std::uint16_t port, std::string_view path,
                                               std::size_t limit, long timeout_seconds, std::stop_token stop);

    // One GET of a small file under `origin` ("https://host", or the fixture's loopback origin in fixture
    // builds): HTTPS only, no redirects, no proxy, at most `limit` bytes (larger: CURLE_FILESIZE_EXCEEDED),
    // within `timeout_seconds`. No retries.
    std::optional<result> get_small(const std::string& url, std::string_view origin, std::size_t limit, long timeout_seconds);

    std::optional<result> get_data(const std::string& url, const std::string& fields = {},
        const headers& headers = {}, const std::function<bool(size_t, size_t, size_t)>& callback = {}, int timeout = 0, uint32_t retries = 5);

    // `on_abort` is asked while the transfer runs: true ends it with CURLE_ABORTED_BY_CALLBACK, without another try.
    std::optional<result> get_data_stream(const std::string& url, const headers& headers = {},
        const std::string& fields = {}, const std::function<bool(size_t, size_t, size_t)>& progress_callback_ = {},
        const std::function<bool(const char*, size_t)>& stream_callback = {}, const std::function<bool()>& on_abort = {},
        int timeout = 0, uint32_t retries = 5, uint64_t initial_offset = 0);

    struct asset_response
    {
        long status{};
        std::string content_range;
        std::string etag;
    };

    // Streams a single release request and exposes the final response headers before its body.
    std::optional<result> get_release_asset(const std::string& url, const headers& request_headers,
        const std::function<bool(const asset_response&, const char*, std::size_t)>& write,
        const std::function<bool()>& cancelled);

    std::future<std::optional<result>> get_data_async(const std::string& url, const std::string& fields = {},
        const headers& headers = {}, const std::function<int(size_t, size_t)>& callback = {}, uint32_t retries = 5);
}
