#pragma once

#include "release_channel.hpp"
#include "tools/checked_download.hpp"

namespace show26_packages
{
    namespace fs = std::filesystem;
    inline constexpr auto set_file = "show26-set.json";
    inline constexpr auto manifest_limit = 64 * 1024;

    struct manifest
    {
        std::string version, min_launcher, name, sha256;
        release_channel::channel channel{};
        std::uint64_t size{};
    };

    std::optional<manifest> parse(std::string_view json);
    std::string offer_error(const manifest& set, const release_channel::release& release,
                            release_channel::channel channel, std::string_view launcher);

    struct offer
    {
        manifest set;
        std::string json, url;
    };

    struct cached_package
    {
        manifest set;
        std::string fingerprint;
        bool carry_over{};
    };

    fs::path folder(const fs::path& root, std::string_view version);
    std::optional<cached_package> cached(const fs::path& root, std::string_view version);
    std::optional<cached_package> newest(const fs::path& root, release_channel::channel channel, std::string_view launcher);
    std::uint64_t missing_bytes(const fs::path& root, const manifest& set);
    std::uint64_t kept_bytes(const fs::path& root);
    void retire_extracted(const fs::path& root, std::string_view version, const fs::path& import_cache);

    using download = decltype(checked_download::download_file)*;
    struct progress
    {
        checked_download::progress_callback bytes;
        checked_download::cancel_check cancelled;
        std::function<void()> verifying;
    };
    struct result { fs::path package; std::string error; };

    // Shared by the full-ZIP and multipart routes. The ZIP must be a single-link ordinary file.
    fs::path digest_zip(const fs::path& directory, std::string_view digest);
    bool holds_zip(const fs::path& zip, std::uint64_t size, std::string_view digest);
    std::string retain_zip(const fs::path& directory, std::string_view digest, std::uint64_t size,
                           const std::string& url, const progress& report, download transport);
    void clear_partial_downloads(const fs::path& directory);

    // Fetches a specific offer, or uses its extracted cache. Offline never calls the transport.
    result fetch(const fs::path& root, const offer& offered, bool offline, const fs::path& active,
                 const progress& report, download transport);
}
