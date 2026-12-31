#pragma once

#include "port.hpp"

#include <Windows.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <initializer_list>
#include <utility>
#include <vector>

#include <utils/gpu.hpp>

namespace show26
{
    inline constexpr std::string_view task_log_prefix = "[launcher] ";
    inline constexpr std::size_t task_log_footer_limit = 128;
    std::string task_log_footer(std::string_view task, unsigned exit_code, bool cancelled, bool closing);
    std::string_view last_task_log_line(std::string_view text, bool complete_first_line = true);

    struct wrapper_diagnostic
    {
        std::string message, prepare_details;
        std::vector<std::string> metadata_acceptances;
    };
    wrapper_diagnostic read_wrapper_diagnostic(std::string_view log, bool preparing, bool details);
    namespace fs = std::filesystem;

    inline constexpr auto key = "show26";
    inline constexpr games::port_info port{"ChronoRixun", "AnyKyty", "simnJS", "simnJS/AnyPS5", "PS5"};
    inline constexpr auto release_repo = "ChronoRixun/show26-pc";
    inline constexpr auto title = "MLB The Show 26";
    inline constexpr auto title_id = "PPSA30630";
    inline constexpr auto game_version = "01.018.000";
    inline constexpr auto pipeline_manifest = "PPSA30630_01.018.000.kpm";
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
        // play26.py --capabilities lists "shadow_scale": ["auto", "on", "off"].
        bool shadow_scale{};
        bool start_over{};
        // "capabilities" lists "mod-overlay-v1". Only this string gates the Mods page and Play's overlay;
        // a missing key or list means no overlay, whatever the package version.
        bool mod_overlay{};
        bool card_checks{};
        // "save-keeper-v1": the game keeps the last whole version of each save in _sd/kept and brings a missing one back at its start.
        bool save_keeper{};
        bool spread_lighting{};

        bool supports(render_size size) const { return sizes[static_cast<unsigned>(size)]; }
        bool recognized() const { return reported || legacy; }
    };

    std::optional<render_size> parse_render_size(std::string_view value);
    render_support read_render_support(std::string_view version, std::string_view output, bool option_rejected);
    std::vector<std::wstring> render_flags(const render_support& support, render_size size,
        bool prepare, bool clear_inherited = false);
    render_size prepared_render_size(const fs::path& run);

    enum class play_diagnostic { none, local_pipeline_manifest_unreadable };
    // Only called after a managed Play's Python wrapper exits with its failure status.
    play_diagnostic diagnose_managed_play(const fs::path& run, std::wstring_view mode, HANDLE wrapper_log,
        const FILETIME& started, const FILETIME& finished) noexcept;

    struct card_use_notice
    {
        std::string_view reason{};
        std::string first{}, second{};
    };
    // No result until the current online server reports a card problem or starts listening.
    // An empty reason is a successful startup with no card problem in the log.
    std::optional<card_use_notice> read_play_card_notice(const fs::path& run, std::wstring_view mode,
        HANDLE wrapper_log) noexcept;

    struct play_file_failure
    {
        std::string message; // Only the failure reason and, when present, the original side and code.
        bool warning{};
    };
    play_file_failure describe_play_file_failure(std::string_view line, bool complete);

    // One wrapper invocation. Keep partial lines between reads, with a fixed limit on each line.
    class play_file_check
    {
    public:
        void append(std::string_view bytes);
        bool warning() const { return warning_; }
        DWORD game_pid() const { return game_pid_; }
        const std::string& private_failure() const { return private_failure_; }

    private:
        std::string line_, private_failure_;
        DWORD game_pid_{};
        bool overlong_{}, warning_{};
    };

    // Video memory limits (MiB) for the launcher's automatic choices.
    inline constexpr std::uint64_t small_card_mib = 7168;
    inline constexpr std::uint64_t medium_card_mib = 9216;
    // Lighter shadows' Auto, separate from the render sizes. The same limit as SHADOW_AUTO_MAX_MB in the package's play26.py.
    inline constexpr std::uint64_t light_shadow_card_mib = 8192;

    // The render size the launcher sets once for a player who never chose one: 900p up to 7 GB, 1080p up
    // to 9 GB, Full above. A size the package does not offer maps to the nearest offered height (720,
    // 900, 1080, Full as 2160), the larger on a tie. Nothing when the card is unknown.
    std::optional<render_size> automatic_render_size(const utils::gpu::detection& card, const render_support& support);
    // The size to save for a player who never chose one (no saved value): nothing when the player chose,
    // the package offers only Full, changing it would need a newer package, or the card is unknown.
    std::optional<render_size> first_render_size(const std::optional<std::string>& saved, const render_support& support,
        bool requires_carry, const utils::gpu::detection& card);

    // "Lighter shadows (saves video memory)": Auto resolves here, in the launcher, from the card.
    enum class shadow_setting { automatic, on, off };
    inline constexpr std::array<std::string_view, 3> shadow_settings{"auto", "on", "off"};
    inline constexpr auto shadow_property = "show26-shadow-scale";
    inline constexpr std::size_t max_shadow_reason = 160;
    std::optional<shadow_setting> parse_shadow_setting(std::string_view value);
    struct shadow_choice
    {
        bool on{};
        std::string reason;
    };
    shadow_choice resolve_shadows(shadow_setting setting, const utils::gpu::detection& card);
    // KYTY_SHADOW_SCALE (2 on, 0 off) and KYTY_SHADOW_SCALE_REASON. They replace inherited values.
    std::vector<std::pair<std::wstring, std::wstring>> shadow_environment(const shadow_choice& choice);

    inline constexpr auto spread_lighting_property = "show26-spread-lighting";
    inline constexpr auto spread_lighting_variable = L"KYTY_SPREAD_STADIUM_LIGHTING";
    std::optional<bool> parse_spread_lighting(std::string_view value);
    bool saved_spread_lighting();
    const wchar_t* spread_lighting_environment(bool offered, bool enabled);

    package read_package(const fs::path& root);
    std::string verify_package(const package& runtime,
        std::initializer_list<fs::path> additional_files = {});
    // A missing optional field yields an empty list. An unreadable or malformed receipt yields nullopt.
    std::optional<std::vector<std::string>> read_metadata_acceptances(const fs::path& run);
    std::pair<std::wstring, std::wstring> player_name_environment(const std::string& name);
    // Play passes the launcher's Fullscreen setting. It replaces any inherited value.
    std::pair<std::wstring, std::wstring> fullscreen_environment(bool fullscreen);
}
