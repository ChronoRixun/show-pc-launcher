#pragma once

#include "release_channel.hpp"
#include "downloaded_zip.hpp"
#include "tools/checked_download.hpp"

#include <vector>

namespace show26_packages
{
    namespace fs = std::filesystem;
    inline constexpr auto set_file = "show26-set.json";
    inline constexpr auto manifest_limit = 64 * 1024;

    // The first supported index on a release, or an empty name if there is none.
    std::string_view index_for(const release_channel::release& release, bool multipart);
    std::optional<release_channel::release> choose(const std::vector<release_channel::release>& releases,
        release_channel::channel selected, bool multipart);

    struct manifest
    {
        std::string version, min_launcher, name, sha256;
        release_channel::channel channel{};
        std::uint64_t size{};
    };

    std::optional<manifest> parse(std::string_view json);
    // `needs_launcher` (if given) receives the package's min_launcher when only the launcher is too old.
    std::string offer_error(const manifest& set, const release_channel::release& release,
                            release_channel::channel channel, std::string_view launcher,
                            std::string* needs_launcher = nullptr);

    struct offer
    {
        manifest set;
        std::string json, url, tag;
    };

    struct cached_package
    {
        manifest set;
        std::string fingerprint;
        bool carry_over{};
    };

    fs::path folder(const fs::path& root, std::string_view version);
    fs::path download_folder(const fs::path& root);
    std::optional<cached_package> cached(const fs::path& root, std::string_view version);
    std::optional<cached_package> newest(const fs::path& root, release_channel::channel channel, std::string_view launcher);
    std::uint64_t missing_bytes(const fs::path& root, const manifest& set);
    bool retirable(const fs::path& root, std::string_view version);
    bool prune_downloads(const fs::path& root);

    // Bytes written so far and in all, while the parts of a multipart set are unpacked.
    using unpack_callback = std::function<void(std::uint64_t done, std::uint64_t total)>;
    using download = decltype(checked_download::download_file)*;
    struct progress
    {
        checked_download::progress_callback bytes;
        checked_download::cancel_check cancelled;
        std::function<void()> verifying;
        unpack_callback unpacking;
    };
    struct result { fs::path package; std::string error; downloaded_zip::result import_error{}; };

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
