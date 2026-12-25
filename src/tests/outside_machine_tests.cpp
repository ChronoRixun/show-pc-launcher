#include "std_include.hpp"
#include "test.hpp"

#include "outside/machine.hpp"

#include <dxgi.h>
#include <iostream>

// What an outside game's program needs from the PC (docs/outside-games.md), with made-up processors and cards.
namespace
{
    using outside::has;

    constexpr std::uint32_t bit_fma = 1u << 12, bit_xsave = 1u << 27, bit_avx = 1u << 28, bit_avx2 = 1u << 5;

    outside::machine processor(const std::uint32_t highest, const std::uint32_t features, const std::uint32_t extended,
                               const std::uint64_t saved = 0x7, bool* asked = nullptr)
    {
        outside::machine result;
        outside::look_at_processor({[=](const std::uint32_t leaf) -> std::array<std::uint32_t, 4>
        {
            if (leaf == 0) return {highest, 0, 0, 0};
            if (leaf == 1) return {0, 0, features, 0};
            CHECK(leaf == 7 && highest >= 7); // a leaf the processor doesn't have answers something else
            return {0, extended, 0, 0};
        }, [=]
        {
            if (asked) *asked = true;
            return saved;
        }}, result);
        return result;
    }

    outside::shortfall compare(const std::vector<std::string>& needs, const outside::machine& pc)
    {
        return outside::compare(needs, pc);
    }
}

TEST(outside_machine_knows_made_up_processors)
{
    // A present one, one that can do more, and an old one with AVX but neither of the two.
    const auto now = processor(0xd, bit_fma | bit_xsave | bit_avx, bit_avx2);
    CHECK(now.avx2 == has::yes && now.fma == has::yes && now.directx12 == has::unknown);
    const auto more = processor(0x20, 0xffffffff, 0xffffffff, 0xe7);
    CHECK(more.avx2 == has::yes && more.fma == has::yes);
    const auto old = processor(0xd, bit_xsave | bit_avx, 0);
    CHECK(old.avx2 == has::no && old.fma == has::no);
    // Each one alone: some processors have FMA without AVX2.
    const auto only_fma = processor(0xd, bit_fma | bit_xsave | bit_avx, 0);
    CHECK(only_fma.avx2 == has::no && only_fma.fma == has::yes);
    const auto only_avx2 = processor(0xd, bit_xsave | bit_avx, bit_avx2);
    CHECK(only_avx2.avx2 == has::yes && only_avx2.fma == has::no);
    // Too old to be asked about AVX2 at all.
    const auto short_list = processor(0x6, bit_fma | bit_xsave | bit_avx, bit_avx2);
    CHECK(short_list.avx2 == has::no && short_list.fma == has::yes);
}

TEST(outside_machine_needs_windows_to_save_the_wide_registers)
{
    // Windows didn't switch them on: asking for the saved registers would end the launcher itself.
    bool asked{};
    const auto off = processor(0xd, bit_fma | bit_avx, bit_avx2, 0x7, &asked);
    CHECK(off.avx2 == has::no && off.fma == has::no && !asked);
    // Switched on, but only the narrow half is saved.
    const auto narrow = processor(0xd, bit_fma | bit_xsave | bit_avx, bit_avx2, 0x3, &asked);
    CHECK(narrow.avx2 == has::no && narrow.fma == has::no && asked);
    // No answer at all.
    CHECK((processor(0, 0, 0) == outside::machine{}));
}

TEST(outside_machine_knows_made_up_cards)
{
    using outside::directx12;
    const auto cards = [](const std::vector<outside::card>& list) { return directx12(list); };
    CHECK(cards({{false, S_FALSE}}) == has::yes && cards({{false, S_OK}}) == has::yes);
    // One good card is enough, whatever the others say.
    CHECK(cards({{false, DXGI_ERROR_UNSUPPORTED}, {true, S_OK}, {false, S_FALSE}}) == has::yes);
    CHECK(cards({{false, E_FAIL}, {false, S_FALSE}}) == has::yes);
    // Too old, or without a driver: then Windows only has its own software card.
    CHECK(cards({{false, DXGI_ERROR_UNSUPPORTED}, {true, S_OK}}) == has::no);
    CHECK(cards({{false, E_NOINTERFACE}}) == has::no);
    CHECK(cards({{true, S_OK}}) == has::no && cards({}) == has::no);
    // Nothing certain: a driver in trouble, or no list of cards at all.
    CHECK(cards({{false, DXGI_ERROR_DEVICE_REMOVED}}) == has::unknown && cards({{false, E_OUTOFMEMORY}, {false, DXGI_ERROR_UNSUPPORTED}}) == has::unknown);
    CHECK(directx12(std::nullopt) == has::unknown);
}

TEST(outside_machine_stops_only_what_is_certainly_missing)
{
    const outside::machine good{has::yes, has::yes, has::yes}, bad{has::no, has::no, has::no};
    const std::vector<std::string> all{"avx2", "fma", "directx12"};
    CHECK((compare(all, good) == outside::shortfall{}));
    CHECK(compare(all, bad) == (outside::shortfall{all, {}}));
    CHECK(compare(all, {}) == (outside::shortfall{{}, all}));
    CHECK((compare({}, bad) == outside::shortfall{}));
    // Only what the version needs counts.
    CHECK((compare({"directx12"}, {has::no, has::no, has::yes}) == outside::shortfall{}));
    CHECK(compare({"directx12", "avx2"}, {has::no, has::no, has::yes}) == (outside::shortfall{{"avx2"}, {}}));
    // A word from a later list: the launcher can't judge it, so it doesn't stop anybody.
    CHECK(compare({"avx512", "fma"}, good) == (outside::shortfall{{}, {"avx512"}}));
}

TEST(outside_machine_this_pc_can_run_the_games)
{
    // Every PC that builds and tests the launcher has all three; without a graphics card (a build server) the
    // answer about the card may be another one, but the processor's is certain.
    const auto& pc = outside::this_machine();
    const auto name = [](const has value) { return value == has::yes ? "yes" : value == has::no ? "no" : "unknown"; };
    std::cout << "  this PC: avx2 " << name(pc.avx2) << ", fma " << name(pc.fma) << ", directx12 " << name(pc.directx12) << "\n";
    CHECK(pc.avx2 != has::unknown && pc.fma != has::unknown);
    CHECK((pc.avx2 == has::yes) == (IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE) != 0));
    CHECK(&pc == &outside::this_machine());
}
