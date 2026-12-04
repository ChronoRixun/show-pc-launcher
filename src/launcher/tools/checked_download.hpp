#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace checked_download
{
    using progress_callback = std::function<void(std::uint64_t done, std::uint64_t total, double bytes_per_second)>;
    using cancel_check = std::function<bool()>;
    using verification_callback = std::function<void()>;

    std::filesystem::path staging_file(const std::filesystem::path& directory, std::string_view sha256);
    std::uint64_t additional_disk_bytes(const std::filesystem::path& file, std::uint64_t expected_size);
    // Call after moving the verified staging file into its destination.
    void forget_resume(const std::filesystem::path& file);

    // On success file contains exactly size bytes matching expected. On interruption its completed
    // bytes can be reused if a subsequent request confirms the same strong ETag and total size.
    std::string download_file(const std::string& url, const std::filesystem::path& file, std::uint64_t size,
                              std::string_view expected, const progress_callback& progress, const cancel_check& cancelled,
                              const verification_callback& verifying = {});
}
