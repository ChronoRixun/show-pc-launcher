#pragma once

#include <cstdint>
#include <functional>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace games { struct game_descriptor; }

namespace roster_saves
{
    struct metadata
    {
        std::string title;
        std::int64_t mtime{};
    };

    struct row
    {
        std::string name, title;
        std::int64_t mtime{};
        std::uint64_t size{};
        bool incomplete{};
        bool active = true;
        bool invalid{};
    };

    struct listing
    {
        std::vector<row> saves;
        std::string error;
        // Non-blocking: an old metadata backup the Recycle Bin refused, kept in the roster folder.
        std::string notice;
        bool multiple_active{};
        // Only fixed labels and numeric error codes. error and notice can contain private paths.
        struct diagnostic
        {
            std::string_view area, file, operation;
            std::uint32_t windows_error{};
        } failure{};
        std::string log_detail() const;
    };

    struct skipped_save
    {
        std::string name, reason;
    };

    struct import_result
    {
        std::string error;
        std::vector<std::string> clashes;
        std::vector<skipped_save> skipped;
        unsigned installed{}, renamed{}, normalized{};
        std::vector<std::string> installed_names;
        bool needs_choice{};
    };

    std::filesystem::path folder(const std::filesystem::path& install, const games::game_descriptor& game);
    metadata parse_param(std::string_view bytes);
    listing list(const std::filesystem::path& root, bool recover_removal = true);
    std::filesystem::path payload_folder(const std::filesystem::path& root, std::string_view name);

    // With unapproved clashes, reports all colliding slots without changing the saves.
    import_result install(const std::filesystem::path& root, const std::filesystem::path& source, bool is_zip,
                          std::span<const std::string> approved_clashes = {},
                          std::span<const std::string> reserved_slots = {}, bool durable = false, bool activate_first = false,
                          bool playing = false, const std::function<bool()>& cancelled = {});
    std::string export_zip(const std::filesystem::path& root, std::string_view name, const std::filesystem::path& destination);
    std::string remove(const std::filesystem::path& root, std::string_view name, bool playing);

    struct library { std::filesystem::path active, inactive; };
    enum class install_mode { automatic, active, inactive };
    library folders(const std::filesystem::path& install, const games::game_descriptor& game);
    listing list(const library& store, bool playing = false);
    struct install_listing { listing rosters; bool running; };
    install_listing list_for_install(const std::filesystem::path& install, const library& store, bool playing);
    import_result install(const library& store, const std::filesystem::path& source, bool is_zip,
                          std::span<const std::string> approved = {}, install_mode mode = install_mode::automatic,
                          bool playing = false, const std::function<bool()>& cancelled = {});
    std::string make_active(const library& store, std::string_view name, bool playing);
    std::string park(const library& store, std::string_view name, bool playing);
    std::string remove(const library& store, std::string_view name, bool inactive, bool playing);
    std::string export_zip(const library& store, std::string_view name, bool inactive,
                           const std::filesystem::path& destination);

    // The way out of a refused orphan recovery whose new payload is gone. Acts only on the
    // journal the player confirmed: restores its metadata backup to the original name when
    // that name is free, then deletes the journal. Nothing outside the journal is touched.
    std::string restore_backup(const library& store, std::string_view journal, bool playing);

    // Test seams. Production leaves both empty: the file-system name comes from the volume
    // and directory identities from the file index.
    namespace test_hooks
    {
        inline std::function<std::wstring(const std::filesystem::path&)> file_system;
        inline std::function<std::string(const std::filesystem::path&)> identity;
    }
}
