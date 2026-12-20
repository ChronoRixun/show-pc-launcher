#pragma once

#include "show23/play_session.hpp"
#include "updater/part_store.hpp"

namespace show24::originals
{
    inline constexpr auto marker_path = "edition/originals-v1.json";
    constexpr std::uint64_t space_margin = 64 * 1024 * 1024;

    struct specification
    {
        std::uint64_t files{}, bytes{};
    };

    struct row
    {
        std::string path, group, state, expected, found, where, source_state;
    };

    struct report
    {
        bool complete{};
        std::uint64_t checked{}, bytes{};
        std::vector<row> files;
    };

    struct progress
    {
        std::uint64_t files{}, total_files{}, bytes{}, total_bytes{};
    };

    struct outcome
    {
        const char* status = "notChecked";
        std::optional<report> details;
        std::string reason;
        struct pinned_file
        {
            std::string path, sha256;
            show23::input_paths::location file;
        };
        std::vector<pinned_file> pins;
    };

    std::string marker(const parts::installed_runtime& runtime);
    std::optional<specification> read_marker(const parts::installed_runtime& runtime);
    void remember_status(const parts::installed_runtime& runtime, std::string_view status);
    std::string_view diagnostics(const parts::installed_runtime& runtime);
    show23::fs::path store(const show23::fs::path& install);
    std::optional<report> parse_report(std::string_view bytes, const show23::fs::path& base, specification expected);
    bool enough_space(std::optional<std::uint64_t> free, std::uint64_t total, std::uint64_t present);
    outcome prepare(const show23::play_request& request, specification expected, const show23::fs::path& source,
                    const show23::play_options& options, bool hash_store = true);
    std::optional<DWORD> run_builder(const show23::play_request& request, const show23::play_options& options,
                                    std::vector<std::wstring> arguments, const char* log_prefix,
                                    bool report_progress, std::string& reason);
}
