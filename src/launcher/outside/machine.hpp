#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

// What a listed version needs from the PC ("needs" in the signed list, docs/outside-games.md): "avx2" and
// "fma" of the processor, "directx12" for a graphics card with DirectX 12 (feature level 11_0). Without them
// the program would only close, so the launcher says it before the download.
//
// Only a clear "no" stops a download. Whatever can't be found out, or a need this launcher doesn't know,
// goes to the log and leaves the choice to the player.
namespace outside
{
    enum class has { unknown, no, yes };

    struct machine
    {
        has avx2{}, fma{}, directx12{};
        bool operator==(const machine&) const = default;
    };

    // The processor's answers: cpuid's four registers (EAX, EBX, ECX, EDX) for a leaf, and which registers
    // Windows saves (XCR0). XCR0 is only asked for when the processor allows it.
    struct processor
    {
        std::function<std::array<std::uint32_t, 4>(std::uint32_t leaf)> cpuid;
        std::function<std::uint64_t()> xcr0;
    };
    void look_at_processor(const processor& asked, machine& result);

    // One graphics card, and Windows' answer (an HRESULT) to "would DirectX 12 work on it?".
    struct card
    {
        bool software{};
        long answer{};
    };
    // nullopt: Windows couldn't list the cards.
    has directx12(const std::optional<std::vector<card>>& cards);

    // This PC, looked at once per run. It asks the graphics driver, so only worker threads call it.
    const machine& this_machine();

    struct shortfall
    {
        std::vector<std::string> missing, unknown;
        bool operator==(const shortfall&) const = default;
    };
    shortfall compare(std::span<const std::string> needs, const machine& pc);
}
