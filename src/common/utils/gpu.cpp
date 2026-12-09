#include "gpu.hpp"
#include "string.hpp"

#include <Windows.h>
#include <dxgi.h>
#include <atlbase.h>

#include <algorithm>
#include <charconv>
#include <future>
#include <mutex>

#ifdef LAUNCHER_UPDATE_FIXTURE
#include "test_instance.hpp"
#endif

#pragma comment(lib, "dxgi.lib")

namespace utils::gpu
{
    namespace
    {
        constexpr std::uint32_t microsoft_vendor = 0x1414;
        constexpr std::uint32_t basic_render_device = 0x8c;
        constexpr std::uint64_t mebibyte = 1024ull * 1024ull;

        std::wstring upper(std::wstring_view text)
        {
            std::wstring result(text);
            if (!result.empty())
                LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, text.data(), static_cast<int>(text.size()),
                    result.data(), static_cast<int>(result.size()), nullptr, nullptr, 0);
            return result;
        }

        detection chosen(const adapter& card, const char* by)
        {
            detection result;
            result.found = true;
            result.name = printable(card.description, max_name);
            if (result.name.empty()) result.name = "Unnamed graphics card";
            result.dedicated_mib = card.dedicated_bytes / mebibyte;
            result.vendor_id = card.vendor_id;
            result.chosen_by = by;
            return result;
        }

        std::wstring environment(const wchar_t* name)
        {
            std::wstring value(32767, L'\0');
            const auto length = GetEnvironmentVariableW(name, value.data(), static_cast<DWORD>(value.size()));
            if (!length || length >= value.size()) return {};
            value.resize(length);
            return value;
        }

#ifdef LAUNCHER_UPDATE_FIXTURE
        // Feature checks describe the card as "name|MiB" (or "fail") in a fixture test instance only.
        std::optional<detection> fixture_card()
        {
            if (!test_instance::active()) return std::nullopt;
            const auto value = string::convert(environment(L"LAUNCHER_FIXTURE_GPU"));
            if (value.empty()) return std::nullopt;
            if (value == "fail") return detection{.error = "fixture: no graphics card"};
            const auto bar = value.rfind('|');
            std::uint64_t mib{};
            if (bar == value.npos) return detection{.error = "fixture: malformed LAUNCHER_FIXTURE_GPU"};
            const auto parsed = std::from_chars(value.data() + bar + 1, value.data() + value.size(), mib);
            if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size())
                return detection{.error = "fixture: malformed LAUNCHER_FIXTURE_GPU"};
            const adapter card{string::convert(value.substr(0, bar)), mib * mebibyte, 0x10de, 1, 0};
            return select(std::span(&card, 1), environment(preferred_variable));
        }
#endif

        detection run()
        {
#ifdef LAUNCHER_UPDATE_FIXTURE
            if (auto card = fixture_card()) return *card;
#endif
            std::string error;
            const auto adapters = enumerate(error);
            if (!error.empty()) return {.error = error};
            return select(adapters, environment(preferred_variable));
        }

        std::shared_future<detection>& pending()
        {
            static std::once_flag once;
            static std::shared_future<detection> result;
            std::call_once(once, [] { result = std::async(std::launch::async, run).share(); });
            return result;
        }
    }

    bool software(const adapter& candidate)
    {
        return (candidate.flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0 ||
            (candidate.vendor_id == microsoft_vendor && candidate.device_id == basic_render_device);
    }

    detection select(const std::span<const adapter> adapters, const std::wstring_view preferred)
    {
        const adapter* best{};
        if (!preferred.empty())
        {
            const auto wanted = upper(preferred);
            for (const auto& candidate : adapters)
                if (!software(candidate) && upper(candidate.description).find(wanted) != std::wstring::npos)
                    return chosen(candidate, "ANYPS5_GPU");
            // The game refuses to start in this case, so the launcher plans for no card at all.
            return {.error = "ANYPS5_GPU=\"" + printable(preferred, 64) + "\" matches no graphics card"};
        }
        for (const auto& candidate : adapters)
            if (!software(candidate) && (!best || candidate.dedicated_bytes > best->dedicated_bytes)) best = &candidate;
        if (!best) return {.error = "no hardware graphics card found"};
        return chosen(*best, "largest-dedicated");
    }

    std::string printable(const std::wstring_view text, const std::size_t maximum)
    {
        std::wstring kept;
        std::size_t count{};
        for (std::size_t i = 0; i < text.size() && count < maximum; ++i)
        {
            const auto c = text[i] == L'\t' || text[i] == L'\r' || text[i] == L'\n' ? L' ' : text[i];
            if (c >= 0xD800 && c <= 0xDBFF)
            {
                if (i + 1 < text.size() && text[i + 1] >= 0xDC00 && text[i + 1] <= 0xDFFF)
                {
                    kept += c;
                    kept += text[++i];
                    ++count;
                }
                continue;
            }
            if ((c >= 0xDC00 && c <= 0xDFFF) || c < 0x20 || (c >= 0x7F && c <= 0x9F) || c == 0xFFFD ||
                c == 0x2028 || c == 0x2029 || (c >= 0x200B && c <= 0x200F) || (c >= 0x202A && c <= 0x202E))
                continue;
            if (c == L' ' && (kept.empty() || kept.back() == L' ')) continue;
            kept += c;
            ++count;
        }
        while (!kept.empty() && kept.back() == L' ') kept.pop_back();
        return string::convert(kept);
    }

    std::string printable(const std::string_view utf8, const std::size_t maximum)
    {
        return printable(string::convert(std::string(utf8)), maximum);
    }

    std::vector<adapter> enumerate(std::string& error)
    {
        std::vector<adapter> result;
        CComPtr<IDXGIFactory1> factory;
        if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))) || !factory)
        {
            error = "could not open DXGI";
            return result;
        }
        for (UINT index = 0; index < 64; ++index)
        {
            CComPtr<IDXGIAdapter1> card;
            const auto status = factory->EnumAdapters1(index, &card);
            if (status == DXGI_ERROR_NOT_FOUND) break;
            DXGI_ADAPTER_DESC1 description{};
            if (FAILED(status) || !card || FAILED(card->GetDesc1(&description))) continue;
            description.Description[std::size(description.Description) - 1] = L'\0';
            result.push_back({description.Description, description.DedicatedVideoMemory,
                description.VendorId, description.DeviceId, description.Flags});
        }
        return result;
    }

    const detection& detect()
    {
        return pending().get();
    }

    std::optional<detection> ready()
    {
        auto& result = pending();
        if (result.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return std::nullopt;
        return result.get();
    }
}
