#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The graphics card the launcher plans for, picked with the rule the MLB The Show 26 port uses so the
// game and the launcher agree: ANYPS5_GPU (when set and not empty) names the card by part of its
// description, case-insensitively; otherwise the card with the most dedicated video memory wins.
// Software adapters (WARP, the Microsoft Basic Render Driver) are never chosen.
namespace utils::gpu
{
    inline constexpr std::size_t max_name = 128;
    inline constexpr auto preferred_variable = L"ANYPS5_GPU";

    struct adapter
    {
        std::wstring description;
        std::uint64_t dedicated_bytes{};
        std::uint32_t vendor_id{}, device_id{}, flags{};
    };

    struct detection
    {
        bool found{};
        std::string name; // UTF-8, printable, at most max_name characters
        std::uint64_t dedicated_mib{};
        std::uint32_t vendor_id{};
        std::string chosen_by; // "ANYPS5_GPU" or "largest-dedicated"
        std::string error;
    };

    bool software(const adapter& candidate);
    // The selection rule over an adapter list; preferred is the value of ANYPS5_GPU.
    detection select(std::span<const adapter> adapters, std::wstring_view preferred);
    // Printable UTF-8 of at most maximum characters: control characters are dropped and spaces trimmed.
    std::string printable(std::wstring_view text, std::size_t maximum);
    std::string printable(std::string_view utf8, std::size_t maximum);

    // Enumerates the system's adapters with DXGI. Returns nothing and sets error when DXGI fails.
    std::vector<adapter> enumerate(std::string& error);

    // The first call enumerates on a background thread; the result is kept for the launcher's lifetime.
    // detect() waits for it (worker threads only); ready() never waits and is empty until it is known.
    const detection& detect();
    std::optional<detection> ready();
}
