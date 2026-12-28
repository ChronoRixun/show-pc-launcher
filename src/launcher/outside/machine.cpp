#include "std_include.hpp"
#include "machine.hpp"

#include <bit>

#include <utils/gpu.hpp>
#include <utils/test_instance.hpp>

#include <atlbase.h>
#include <d3d12.h>
#include <dxgi.h>
#include <immintrin.h>
#include <intrin.h>

namespace outside
{
    namespace
    {
        // XGETBV is an AVX-era instruction. It runs only after cpuid said that Windows has switched it on.
        std::uint64_t saved_registers()
        {
            return _xgetbv(0);
        }

        std::optional<std::vector<card>> list_cards()
        {
            CComPtr<IDXGIFactory1> factory;
            if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))) || !factory) return std::nullopt;
            // Windows versions without DirectX 12 don't have the file. Only Windows' own folder is searched.
            const auto library = LoadLibraryExW(L"d3d12.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            const auto create = library ? reinterpret_cast<PFN_D3D12_CREATE_DEVICE>(GetProcAddress(library, "D3D12CreateDevice")) : nullptr;
            std::vector<card> result;
            for (UINT index = 0; index < 64; ++index)
            {
                CComPtr<IDXGIAdapter1> adapter;
                const auto status = factory->EnumAdapters1(index, &adapter);
                if (status == DXGI_ERROR_NOT_FOUND) break;
                DXGI_ADAPTER_DESC1 about{};
                if (FAILED(status) || !adapter || FAILED(adapter->GetDesc1(&about)))
                {
                    result.push_back({false, E_FAIL});
                    continue;
                }
                const bool software = utils::gpu::software({L"", 0, about.VendorId, about.DeviceId, about.Flags});
                // Without a place for the device Windows only checks whether one could be made.
                const auto answer = software ? S_OK : !create ? DXGI_ERROR_UNSUPPORTED :
                    create(adapter, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), nullptr);
                result.push_back({software, answer});
            }
            return result;
        }

#ifdef LAUNCHER_UPDATE_FIXTURE
        // The off-screen check describes a PC of its own: "avx2=no,fma=yes,directx12=unknown".
        std::optional<machine> fixture_machine()
        {
            char text[128]{};
            std::size_t length{};
            if (!utils::test_instance::active() || getenv_s(&length, text, "LAUNCHER_FIXTURE_OUTSIDE_PC") || length < 2) return std::nullopt;
            const auto value = [&](const std::string& name)
            {
                const std::string all = "," + std::string(text) + ",";
                return all.find("," + name + "=yes,") != all.npos ? has::yes : all.find("," + name + "=no,") != all.npos ? has::no : has::unknown;
            };
            return machine{value("avx2"), value("fma"), value("directx12")};
        }
#endif
    }

    void look_at_processor(const processor& asked, machine& result)
    {
        constexpr std::uint32_t fma = 1u << 12, xsave_on = 1u << 27, avx = 1u << 28; // leaf 1, ECX
        constexpr std::uint32_t avx2 = 1u << 5;                                      // leaf 7, EBX
        constexpr std::uint64_t wide_registers = 0x6;                                // XMM and YMM
        const auto highest = asked.cpuid(0)[0];
        if (!highest) return; // no usable answer
        const auto features = asked.cpuid(1)[2];
        // The processor's part isn't enough: Windows has to save the wide registers, or the first use ends the program.
        const bool usable = (features & xsave_on) && (features & avx) && (asked.xcr0() & wide_registers) == wide_registers;
        result.fma = usable && (features & fma) ? has::yes : has::no;
        result.avx2 = usable && highest >= 7 && (asked.cpuid(7)[1] & avx2) ? has::yes : has::no;
    }

    has directx12(const std::optional<std::vector<card>>& cards)
    {
        if (!cards) return has::unknown;
        auto result = has::no;
        for (const auto& entry : *cards)
        {
            if (entry.software) continue;
            if (SUCCEEDED(entry.answer)) return has::yes;
            // Only these two say that the card or its driver can't do it. Anything else is a passing trouble,
            // such as a driver that is just being updated.
            if (entry.answer != DXGI_ERROR_UNSUPPORTED && entry.answer != E_NOINTERFACE) result = has::unknown;
        }
        return result;
    }

    const machine& this_machine()
    {
        static const machine result = []
        {
#ifdef LAUNCHER_UPDATE_FIXTURE
            if (const auto made_up = fixture_machine()) return *made_up;
#endif
            machine pc;
            look_at_processor({[](const std::uint32_t leaf)
            {
                std::array<int, 4> registers{};
                __cpuidex(registers.data(), static_cast<int>(leaf), 0);
                return std::bit_cast<std::array<std::uint32_t, 4>>(registers);
            }, saved_registers}, pc);
            pc.directx12 = directx12(list_cards());
            return pc;
        }();
        return result;
    }

    shortfall compare(const std::span<const std::string> needs, const machine& pc)
    {
        shortfall result;
        for (const auto& need : needs)
        {
            const auto there = need == "avx2" ? pc.avx2 : need == "fma" ? pc.fma : need == "directx12" ? pc.directx12 : has::unknown;
            if (there == has::no) result.missing.push_back(need);
            else if (there == has::unknown) result.unknown.push_back(need);
        }
        return result;
    }
}
