#pragma once

#include <brand.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace versions
{
    namespace fs = std::filesystem;
    inline constexpr unsigned bootstrap_version = 1;
    inline constexpr unsigned trial_starts = 2;
    inline constexpr unsigned launch_limit = 4;
    inline constexpr auto launcher_exe = brand::slot_executable;

    struct file
    {
        std::string path, sha256;
        std::uint64_t size{};
        bool operator==(const file&) const = default;
    };

    struct inventory
    {
        std::string version, channel;
        unsigned bootstrap{};
        std::vector<file> files;
        std::string fingerprint;
        bool operator==(const inventory&) const = default;
    };

    struct failure
    {
        std::string folder, fingerprint, reason;
        bool operator==(const failure&) const = default;
    };

    struct pointer
    {
        std::string current, previous, trial;
        unsigned starts{};
        std::string last_request;
        std::vector<failure> failed;
        bool operator==(const pointer&) const = default;
    };

    struct request
    {
        std::string id, trial, reason;
        bool operator==(const request&) const = default;
    };

    bool valid_version(std::string_view text);
    bool valid_folder(std::string_view name);
    std::string_view folder_version(std::string_view name);
    int compare(std::string_view left, std::string_view right);
    bool safe_relative(std::string_view path, std::size_t maximum = 240);

    std::optional<inventory> parse_inventory(std::string_view data);
    std::optional<pointer> parse_pointer(std::string_view data);
    std::optional<request> parse_request(std::string_view data);
    std::string encode(const inventory& value);
    std::string encode(const pointer& value);
    std::string encode(const request& value);

    // These reads and writes are bounded, local and reject linked path components.
    std::string sha256(std::string_view data);
    std::string read_record(const fs::path& file, std::size_t limit = 8192);
    bool write_record(const fs::path& file, std::string_view bytes);
    std::string request_id();

    inline constexpr char notice_file[] = "notice.txt";
    inline constexpr std::string_view notice_ids[] = {"rebuilt", "invalid-request", "ignored-older", "counter-write", "fallback-write"};
    unsigned parse_notices(std::string_view text);
    std::string encode_notices(unsigned mask);
    bool plain_path(const fs::path& path, bool allow_missing_leaf = false);

    enum class update_channel { stable, beta };
    std::optional<update_channel> read_channel(const fs::path& root);
    bool write_channel(const fs::path& root, update_channel value);

    // A confirmation belongs to an exact sealed inventory in a named folder.
    std::string read_confirmation(const fs::path& root, std::string_view folder);
    bool write_confirmation(const fs::path& root, std::string_view folder, std::string_view fingerprint);

    enum class check_mode { quick, startup, full, partial };
    struct verification
    {
        std::string fingerprint, bad_file;
        // Failure is either inconclusive, requires a trial, or identifies damaged content.
        bool retryable{}, needs_confirmation{}, used_cached_metadata{};
        explicit operator bool() const { return bad_file.empty(); }
    };
    verification verify(const fs::path& folder, check_mode mode);
    // A matching legacy stamp still requires a full check. Manual selection can suppress refresh writes.
    verification verify_confirmed(const fs::path& root, std::string_view folder, bool refresh = true);

    struct confirmation_entry
    {
        std::string folder, fingerprint;
        bool operator==(const confirmation_entry&) const = default;
    };
    // Sealed confirmations of retained folders, newest confirmation first. Payload files are not checked here.
    std::vector<confirmation_entry> confirmation_history(const fs::path& root);
    std::string last_confirmed(const fs::path& root);

    namespace detail
    {
        inline constexpr std::size_t confirmation_limit = 3 * 1024 * 1024;

        struct file_stamp
        {
            std::string path;
            std::uint64_t size{}, last_write{}, changed{}, volume{}, index{};
            bool operator==(const file_stamp&) const = default;
        };

        struct confirmation
        {
            std::string fingerprint;
            std::vector<file_stamp> files;
            std::uint64_t confirmed_at{};
        };

        fs::path confirmation_path(const fs::path& root, std::string_view folder);
        std::optional<confirmation> parse_confirmation(std::string_view data, std::string_view folder);
        bool persist_confirmation(const fs::path& root, std::string_view folder, const confirmation& value);
    }

    struct verification_progress
    {
        double bytes{}, total_bytes{};
        std::size_t files{}, total_files{};
    };
    // Return false to stop at the next progress update.
    using progress_callback = std::function<bool(const verification_progress&)>;

    struct trial_snapshot
    {
        fs::path folder;
        std::string fingerprint;
        std::vector<detail::file_stamp> files;
    };

    verification verify_trial(const fs::path& folder, trial_snapshot& snapshot, const progress_callback& progress = {});
    bool capture_confirmation(const fs::path& root, std::string_view folder, std::string_view expected_fingerprint,
        const trial_snapshot* snapshot = nullptr);

    enum class pointer_source { primary, backup, empty };
    struct loaded_pointer
    {
        pointer value;
        pointer_source source{pointer_source::empty};
        bool repair_primary{}, repair_backup{};
    };

    loaded_pointer select_pointer(const std::optional<pointer>& primary, const std::optional<pointer>& backup);
    loaded_pointer load_pointer(const fs::path& root);
    bool repair_pointer(const fs::path& root, const loaded_pointer& loaded);
    bool commit(const fs::path& root, const pointer& old, const pointer& next);
}
