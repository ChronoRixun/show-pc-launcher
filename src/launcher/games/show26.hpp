#pragma once

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <initializer_list>
#include <utility>
#include <vector>

namespace show26
{
    namespace fs = std::filesystem;

    inline constexpr auto key = "show26";
    inline constexpr auto title = "MLB The Show 26";
    inline constexpr auto title_id = "PPSA30630";
    inline constexpr auto game_version = "01.018.000";
    inline constexpr auto max_inventory_bytes = 2 * 1024 * 1024;

    struct package
    {
        fs::path root, python, prepare, play, sums;
        std::string version, fingerprint, checksums, error;
        bool carry_over{};
        bool multipart{};
    };

    enum class render_size { full, p1080, p900, p720 };
    inline constexpr std::array<std::string_view, 4> render_sizes{"full", "1080p", "900p", "720p"};

    struct render_support
    {
        std::array<bool, render_sizes.size()> sizes{true};
        std::array<bool, render_sizes.size()> experimental{};
        bool reported{};
        bool legacy{};

        bool supports(render_size size) const { return sizes[static_cast<unsigned>(size)]; }
        bool recognized() const { return reported || legacy; }
    };

    std::optional<render_size> parse_render_size(std::string_view value);
    render_support read_render_support(std::string_view version, std::string_view output, bool option_rejected);
    std::vector<std::wstring> render_flags(const render_support& support, render_size size,
        bool prepare, bool clear_inherited = false);
    render_size prepared_render_size(const fs::path& run);

    package read_package(const fs::path& root);
    std::string verify_package(const package& runtime,
        std::initializer_list<fs::path> additional_files = {});
    // A missing optional field yields an empty list. An unreadable or malformed receipt yields nullopt.
    std::optional<std::vector<std::string>> read_metadata_acceptances(const fs::path& run);
    std::pair<std::wstring, std::wstring> player_name_environment(const std::string& name);
    // Play passes the launcher's Fullscreen setting. It replaces any inherited value.
    std::pair<std::wstring, std::wstring> fullscreen_environment(bool fullscreen);
}
