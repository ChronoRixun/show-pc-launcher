#pragma once

#include "show26.hpp"
#include "updater/update_notice.hpp"

#include <optional>
#include <cstddef>
#include <vector>

namespace show26_install
{
    namespace fs = std::filesystem;

    struct slot
    {
        std::string version, fingerprint, input_key;
        explicit operator bool() const { return !version.empty(); }
    };

    struct selection
    {
        fs::path dump;
        slot current, previous, trial;
        bool previous_legacy{};
        bool valid{true};

        const slot& selected() const { return trial ? trial : current; }
        const slot& rollback() const { return trial ? current : previous; }
        bool stage(slot prepared, bool has_legacy);
        void restore(slot prepared);
        void confirm();
        std::vector<std::string> retained_versions() const;
    };

    struct set_update
    {
        std::string phase, latest;
        bool available{}, ready{};
        update_notice::notice notice;
    };

    set_update set_channel(const selection& state, update_notice::local here, std::string_view offer,
                           const std::optional<update_notice::entry>& saved, bool offline);

    // Windows without long paths stops at 259 characters. Prepare's deepest path is 159 characters
    // below the data root, so a data root over 99 characters can fail; warn with a margin at 80.
    inline constexpr std::size_t path_warning_length = 80;
    std::optional<std::size_t> path_too_long(const fs::path& data_root);

    fs::path root(const fs::path& data);
    selection read(const fs::path& install);
    struct selection_error
    {
        std::string message, code, path;
    };
    selection_error check_selection(const selection& state, const fs::path* requested_dump = nullptr);
    bool write(const fs::path& install, const selection& state);
    std::string prepared_key(const fs::path& install, const show26::package& package);
    bool valid_receipt(const fs::path& receipt, const slot& trial, const fs::path& run, std::string_view mode);
    bool offline_can_confirm(std::string_view current_server, std::string_view trial_server);
    struct cleanup_result
    {
        std::optional<std::uint64_t> kept;
        std::uint64_t removed{};
        unsigned review{};
        bool retry{};
        fs::path held; // The first folder kept because files of the player's game may be in it.
    };

    bool can_clean(const selection& state);
    bool has_archives(const fs::path& install);
    std::uint64_t kept_bytes(const fs::path& install, const fs::path& packages);
    // The first folder that should be a link into the player's game but has something in it, or empty: in one
    // prepared folder or run, and in everything Prepare or Play of this install could clear.
    fs::path holds_game_files(const fs::path& folder);
    fs::path held_game_files(const fs::path& install);
    cleanup_result cleanup(const fs::path& install, const fs::path& packages, bool keep_newer = true);
}
