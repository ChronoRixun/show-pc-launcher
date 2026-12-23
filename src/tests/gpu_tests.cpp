#include "std_include.hpp"
#include "test.hpp"

#include <dxgi.h>
#include <fstream>
#include <thread>

#include "games/show26.hpp"
#include "show23/child_process.hpp"
#include <utils/finally.hpp>
#include <utils/gpu.hpp>
#include <utils/string.hpp>
#include <versions/records.hpp>

namespace
{
    constexpr std::uint64_t mib = 1024ull * 1024ull;

    utils::gpu::adapter card(std::wstring name, std::uint64_t dedicated_mib, std::uint32_t vendor = 0x10de,
        std::uint32_t device = 0x2182, std::uint32_t flags = 0)
    {
        return {std::move(name), dedicated_mib * mib, vendor, device, flags};
    }

    utils::gpu::detection found(std::string name, std::uint64_t dedicated_mib)
    {
        return {.found = true, .name = std::move(name), .dedicated_mib = dedicated_mib, .vendor_id = 0x10de,
            .chosen_by = "largest-dedicated"};
    }

    const utils::gpu::detection missing{.error = "no hardware graphics card found"};

    // A package that offers all four sizes and marks none experimental.
    show26::render_support all_sizes()
    {
        return show26::read_render_support("0.1.14",
            R"({"schema":1,"render_sizes":["full","1080p","900p","720p"],"experimental_render_sizes":[]})", false);
    }

    // 0.1.11 to 0.1.14-beta.2 offer all four sizes and mark 900p and 720p experimental.
    show26::render_support experimental_small_sizes()
    {
        return show26::read_render_support("0.1.11",
            R"({"schema":1,"render_sizes":["full","1080p","900p","720p"],"experimental_render_sizes":["900p","720p"]})", false);
    }
}

TEST(gpu_selection_prefers_the_largest_dedicated_hardware_card)
{
    const std::vector adapters{
        card(L"Intel(R) UHD Graphics 630", 128, 0x8086, 0x3e92),
        card(L"NVIDIA GeForce GTX 1660 Ti", 6144),
        card(L"Microsoft Basic Render Driver", 65536, 0x1414, 0x8c),
        card(L"Software rasterizer", 99999, 0x1234, 0x1, DXGI_ADAPTER_FLAG_SOFTWARE)};
    const auto chosen = utils::gpu::select(adapters, L"");
    CHECK(chosen.found);
    CHECK(chosen.name == "NVIDIA GeForce GTX 1660 Ti");
    CHECK(chosen.dedicated_mib == 6144);
    CHECK(chosen.vendor_id == 0x10de);
    CHECK(chosen.chosen_by == "largest-dedicated");
    CHECK(chosen.error.empty());
    CHECK(utils::gpu::software(adapters[2]));
    CHECK(utils::gpu::software(adapters[3]));
    CHECK(!utils::gpu::software(adapters[0]));
}

TEST(gpu_selection_follows_anyps5_gpu_case_insensitively_and_skips_software)
{
    const std::vector adapters{
        card(L"Microsoft Basic Render Driver", 0, 0x1414, 0x8c),
        card(L"Fixture Basic Card", 0, 0x1234, 0x1, DXGI_ADAPTER_FLAG_SOFTWARE),
        card(L"NVIDIA GeForce RTX 4070", 12282),
        card(L"Intel(R) Arc(TM) A380 Graphics", 6000, 0x8086, 0x56a5)};
    const auto arc = utils::gpu::select(adapters, L"arc(tm) a380");
    CHECK(arc.found && arc.name == "Intel(R) Arc(TM) A380 Graphics" && arc.dedicated_mib == 6000);
    CHECK(arc.vendor_id == 0x8086 && arc.chosen_by == "ANYPS5_GPU");
    // The first hardware match wins; software adapters never match.
    const auto basic = utils::gpu::select(adapters, L"BASIC");
    CHECK(!basic.found && !basic.error.empty() && basic.error.find("ANYPS5_GPU") != std::string::npos);
    const auto rtx = utils::gpu::select(adapters, L"rtx");
    CHECK(rtx.found && rtx.name == "NVIDIA GeForce RTX 4070" && rtx.chosen_by == "ANYPS5_GPU");
    // The game refuses a name that matches no card, so the launcher reports no card either.
    const auto none = utils::gpu::select(adapters, L"Radeon");
    CHECK(!none.found && none.name.empty() && none.dedicated_mib == 0);
}

TEST(gpu_selection_without_hardware_cards_is_an_error)
{
    const auto empty = utils::gpu::select({}, L"");
    CHECK(!empty.found && !empty.error.empty() && empty.name.empty() && empty.chosen_by.empty());
    const std::vector software_only{card(L"Microsoft Basic Render Driver", 0, 0x1414, 0x8c)};
    const auto basic = utils::gpu::select(software_only, L"");
    CHECK(!basic.found && !basic.error.empty());
}

TEST(gpu_names_are_printable_utf8_and_capped)
{
    const std::vector adapters{card(L"  Fixture\tCard\x0007  \x00e9" + std::wstring(300, L'X'), 4096)};
    const auto chosen = utils::gpu::select(adapters, L"");
    CHECK(chosen.found);
    CHECK(chosen.name.starts_with("Fixture Card \xc3\xa9X"));
    CHECK(utils::string::convert(chosen.name).size() == utils::gpu::max_name);
    for (const auto c : chosen.name) CHECK(static_cast<unsigned char>(c) >= 0x20 && c != 0x7f);
    const auto unnamed = utils::gpu::select(std::vector{card(L"\x0001\x0002", 1024)}, L"");
    CHECK(unnamed.found && unnamed.name == "Unnamed graphics card");
}

TEST(gpu_detection_is_cached_for_the_launcher_lifetime)
{
    const auto& first = utils::gpu::detect();
    const auto& second = utils::gpu::detect();
    CHECK(&first == &second);
    CHECK(first.found != !first.error.empty());
    CHECK(first.name.size() <= utils::gpu::max_name * 4);
    const auto ready = utils::gpu::ready();
    CHECK(ready && ready->name == first.name && ready->dedicated_mib == first.dedicated_mib);
}

TEST(show26_reads_the_shadow_scale_capability)
{
    const auto with = show26::read_render_support("0.1.12",
        R"({"schema":1,"render_sizes":["full"],"experimental_render_sizes":[],"shadow_scale":["auto","on","off"]})", false);
    CHECK(with.reported && with.shadow_scale);
    CHECK(!all_sizes().shadow_scale);
    const auto partial = show26::read_render_support("0.1.12",
        R"({"schema":1,"render_sizes":["full"],"experimental_render_sizes":[],"shadow_scale":["on","off"]})", false);
    CHECK(partial.reported && !partial.shadow_scale);
    const auto wrong = show26::read_render_support("0.1.12",
        R"({"schema":1,"render_sizes":["full"],"experimental_render_sizes":[],"shadow_scale":"auto"})", false);
    CHECK(wrong.reported && !wrong.shadow_scale);
    CHECK(!show26::read_render_support("0.1.8", "", true).shadow_scale);
    CHECK(show26::parse_shadow_setting("auto") == show26::shadow_setting::automatic);
    CHECK(show26::parse_shadow_setting("on") == show26::shadow_setting::on);
    CHECK(show26::parse_shadow_setting("off") == show26::shadow_setting::off);
    CHECK(!show26::parse_shadow_setting("On"));
    CHECK(!show26::parse_shadow_setting(""));
}

TEST(show26_requires_a_valid_spread_lighting_capability)
{
    const auto advertised = R"({"schema":1,"render_sizes":["full"],"experimental_render_sizes":[],"capabilities":["spread-lighting-v1"]})";
    CHECK(show26::read_render_support("0.1.14", advertised, false).spread_lighting);
    CHECK(!all_sizes().spread_lighting);
    CHECK(!show26::read_render_support("0.1.14", advertised, true).spread_lighting);
    CHECK(!show26::read_render_support("0.1.14", "", false).spread_lighting);
    CHECK(!show26::read_render_support("0.1.14", std::string_view(advertised).substr(1), false).spread_lighting);
    CHECK(!show26::read_render_support("0.1.14",
        R"({"schema":2,"render_sizes":["full"],"experimental_render_sizes":[],"capabilities":["spread-lighting-v1"]})",
        false).spread_lighting);
    CHECK(!show26::read_render_support("0.1.14",
        R"({"schema":1,"render_sizes":["full"],"experimental_render_sizes":[],"capabilities":"spread-lighting-v1"})",
        false).spread_lighting);
    CHECK(!show26::read_render_support("0.1.14",
        R"({"schema":1,"render_sizes":["full"],"experimental_render_sizes":[],"capabilities":["spread-lighting-v1",false]})",
        false).spread_lighting);
    CHECK(!show26::read_render_support("0.1.14",
        R"({"schema":1,"render_sizes":["full"],"experimental_render_sizes":[],"capabilities":["spread-lighting-v2"]})",
        false).spread_lighting);
}

TEST(show26_spread_lighting_saved_values_are_on_or_off)
{
    CHECK(show26::parse_spread_lighting("on") == true);
    CHECK(show26::parse_spread_lighting("off") == false);
    CHECK(!show26::parse_spread_lighting("auto").has_value());
    CHECK(!show26::parse_spread_lighting("On").has_value());
    CHECK(!show26::parse_spread_lighting(std::string_view("on\0", 3)).has_value());
    CHECK(!show26::parse_spread_lighting("").has_value());
}

TEST(show26_auto_shadows_resolve_in_the_launcher_at_the_8192_mib_boundary)
{
    using show26::shadow_setting;
    const auto six_gb = show26::resolve_shadows(shadow_setting::automatic, found("NVIDIA GeForce GTX 1660 Ti", 6144));
    CHECK(six_gb.on && six_gb.reason == "launcher auto: NVIDIA GeForce GTX 1660 Ti, 6144 MB");
    CHECK(show26::resolve_shadows(shadow_setting::automatic, found("Card", 7169)).on);
    const auto eight_gb = show26::resolve_shadows(shadow_setting::automatic, found("NVIDIA GeForce RTX 5060 Ti", 7948));
    CHECK(eight_gb.on && eight_gb.reason == "launcher auto: NVIDIA GeForce RTX 5060 Ti, 7948 MB");
    CHECK(show26::resolve_shadows(shadow_setting::automatic, found("Card", 8192)).on);
    CHECK(!show26::resolve_shadows(shadow_setting::automatic, found("Card", 8193)).on);
    const auto large = show26::resolve_shadows(shadow_setting::automatic, found("NVIDIA GeForce RTX 4070", 12282));
    CHECK(!large.on && large.reason == "launcher auto: NVIDIA GeForce RTX 4070, 12282 MB");
    const auto failed = show26::resolve_shadows(shadow_setting::automatic, missing);
    CHECK(!failed.on && failed.reason.starts_with("launcher auto: graphics card not detected"));

    // On and Off ignore the card entirely.
    const auto on = show26::resolve_shadows(shadow_setting::on, found("Card", 24576));
    CHECK(on.on && on.reason == "launcher setting: on");
    const auto off = show26::resolve_shadows(shadow_setting::off, found("Card", 2048));
    CHECK(!off.on && off.reason == "launcher setting: off");
    CHECK(show26::resolve_shadows(shadow_setting::on, missing).on);
    CHECK(!show26::resolve_shadows(shadow_setting::off, missing).on);
}

TEST(show26_shadow_environment_is_explicit_sanitised_and_capped)
{
    using show26::shadow_setting;
    const auto on = show26::shadow_environment(show26::resolve_shadows(shadow_setting::on, missing));
    CHECK(on.size() == 2);
    CHECK(on[0].first == L"KYTY_SHADOW_SCALE" && on[0].second == L"2");
    CHECK(on[1].first == L"KYTY_SHADOW_SCALE_REASON" && on[1].second == L"launcher setting: on");
    const auto off = show26::shadow_environment(show26::resolve_shadows(shadow_setting::off, missing));
    CHECK(off[0].second == L"0" && off[1].second == L"launcher setting: off");
    const auto failed = show26::shadow_environment(show26::resolve_shadows(shadow_setting::automatic, missing));
    CHECK(failed[0].second == L"0");

    const auto noisy = show26::shadow_environment({true, "launcher auto:\r\n\tFake\x01 Card" + std::string(400, 'Z')});
    CHECK(noisy[0].second == L"2");
    CHECK(noisy[1].second.size() == show26::max_shadow_reason);
    CHECK(noisy[1].second.starts_with(L"launcher auto: Fake CardZ"));
    for (const auto c : noisy[1].second) CHECK(c >= 0x20 && c != 0x7f);
    const auto long_name = show26::resolve_shadows(shadow_setting::automatic, found(std::string(300, 'N'), 4096));
    CHECK(utils::string::convert(long_name.reason).size() <= show26::max_shadow_reason);
}

TEST(show26_launcher_shadow_values_replace_inherited_ones)
{
    const std::array names{L"KYTY_SHADOW_SCALE", L"KYTY_SHADOW_SCALE_REASON"};
    std::array<std::wstring, 2> previous;
    std::array<bool, 2> had{};
    for (unsigned i = 0; i < names.size(); ++i)
    {
        std::wstring value(4096, L'\0');
        const auto length = GetEnvironmentVariableW(names[i], value.data(), static_cast<DWORD>(value.size()));
        had[i] = length > 0 && length < value.size();
        if (had[i]) previous[i] = value.substr(0, length);
    }
    const auto restore = utils::finally([&]
    {
        for (unsigned i = 0; i < names.size(); ++i) SetEnvironmentVariableW(names[i], had[i] ? previous[i].c_str() : nullptr);
    });
    CHECK(SetEnvironmentVariableW(names[0], L"7"));
    CHECK(SetEnvironmentVariableW(names[1], L"inherited from the shell"));

    const auto output = std::filesystem::temp_directory_path() / ("show26-shadow-env-" + versions::request_id() + ".txt");
    const auto remove = utils::finally([&] { std::error_code ignored; std::filesystem::remove(output, ignored); });
    SECURITY_ATTRIBUTES inherited{sizeof(inherited), nullptr, TRUE};
    {
        const show23::input_paths::handle file(CreateFileW(output.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherited,
            CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        const show23::input_paths::handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
            &inherited, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        CHECK(file && input);
        std::array<wchar_t, MAX_PATH> self{};
        CHECK(GetModuleFileNameW(nullptr, self.data(), static_cast<DWORD>(self.size())));
        const std::filesystem::path tests_exe(self.data());
        const std::vector<std::wstring> args{L"--print-environment", L"KYTY_SHADOW_SCALE", L"KYTY_SHADOW_SCALE_REASON"};
        const auto overrides = show26::shadow_environment(
            show26::resolve_shadows(show26::shadow_setting::automatic, found("Fixture Card", 6144)));
        show23::child_process child;
        CHECK(child.start(tests_exe, std::filesystem::temp_directory_path(), args, input.get(), file.get(), true, overrides));
        for (int i = 0; i < 300 && child.running(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        CHECK(child.exit_code() == DWORD{0});
    }
    std::ifstream stream(output, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(stream), {}};
    const std::string expected = "KYTY_SHADOW_SCALE=2|KYTY_SHADOW_SCALE_REASON=launcher auto: Fixture Card, 6144 MB|";
    if (text != expected) std::printf("    child saw: %s\n", text.c_str());
    CHECK(text == expected);
}

TEST(show26_spread_lighting_child_environment_uses_the_supported_setting)
{
    // The filter must remove inherited spellings case-insensitively.
    constexpr auto name = L"Kyty_Spread_Stadium_Lighting";
    std::wstring previous(32767, L'\0');
    SetLastError(ERROR_SUCCESS);
    const auto length = GetEnvironmentVariableW(name, previous.data(), static_cast<DWORD>(previous.size()));
    const bool had = length || GetLastError() != ERROR_ENVVAR_NOT_FOUND;
    CHECK(length < previous.size());
    previous.resize(length);
    const auto restore = utils::finally([&] { SetEnvironmentVariableW(name, had ? previous.c_str() : nullptr); });
    CHECK(SetEnvironmentVariableW(name, L"9"));

    std::array<wchar_t, MAX_PATH> self{};
    CHECK(GetModuleFileNameW(nullptr, self.data(), static_cast<DWORD>(self.size())));
    const auto directory = std::filesystem::temp_directory_path();
    const std::vector<std::wstring> args{L"--print-environment", show26::spread_lighting_variable};
    SECURITY_ATTRIBUTES inherited{sizeof(inherited), nullptr, TRUE};
    const show23::input_paths::handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        &inherited, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    CHECK(input);

    struct test_case { bool offered, enabled; const char* expected; };
    for (const auto& sample : {test_case{true, true, "1"}, test_case{true, false, "0"}, test_case{false, true, "<unset>"}})
    {
        const auto output = directory / ("show26-lighting-env-" + versions::request_id() + ".txt");
        const auto remove = utils::finally([&] { std::error_code ignored; std::filesystem::remove(output, ignored); });
        {
            const show23::input_paths::handle file(CreateFileW(output.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherited,
                CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
            CHECK(file);
            std::vector<show23::environment_entry> overrides;
            if (const auto value = show26::spread_lighting_environment(sample.offered, sample.enabled))
                overrides.emplace_back(show26::spread_lighting_variable, value);
            show23::child_process child;
            CHECK(child.start(self.data(), directory, args, input.get(), file.get(), true, overrides, L"",
                show26::spread_lighting_variable));
            for (int i = 0; i < 300 && child.running(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
            CHECK(child.exit_code() == DWORD{0});
        }
        std::ifstream stream(output, std::ios::binary);
        const std::string text{std::istreambuf_iterator<char>(stream), {}};
        CHECK(text == std::string("KYTY_SPREAD_STADIUM_LIGHTING=") + sample.expected + "|");
    }
}

TEST(show26_automatic_render_size_follows_video_memory)
{
    using show26::render_size;
    const auto support = all_sizes();
    CHECK(show26::automatic_render_size(found("Card", 6144), support) == render_size::p900);
    CHECK(show26::automatic_render_size(found("Card", 7168), support) == render_size::p900);
    CHECK(show26::automatic_render_size(found("Card", 7169), support) == render_size::p1080);
    CHECK(show26::automatic_render_size(found("Card", 9216), support) == render_size::p1080);
    CHECK(show26::automatic_render_size(found("Card", 9217), support) == render_size::full);
    CHECK(show26::automatic_render_size(found("Card", 24576), support) == render_size::full);
    CHECK(!show26::automatic_render_size(missing, support));

    // A package without 900p (0.1.3 to 0.1.8 offer Full and 1080p) gets the nearest offered size.
    const auto legacy = show26::read_render_support("0.1.5", "", true);
    CHECK(show26::automatic_render_size(found("Card", 6144), legacy) == render_size::p1080);
    auto no_1080 = support;
    no_1080.sizes[static_cast<unsigned>(render_size::p1080)] = false;
    CHECK(show26::automatic_render_size(found("Card", 8192), no_1080) == render_size::p900);
    auto only_720 = support;
    only_720.sizes[static_cast<unsigned>(render_size::p900)] = only_720.sizes[static_cast<unsigned>(render_size::p1080)] = false;
    CHECK(show26::automatic_render_size(found("Card", 6144), only_720) == render_size::p720);
}

TEST(show26_automatic_render_size_never_picks_an_experimental_size)
{
    using show26::render_size;
    const auto support = experimental_small_sizes();
    CHECK(show26::automatic_render_size(found("Card", 6144), support) == render_size::p1080);
    CHECK(show26::automatic_render_size(found("Card", 8192), support) == render_size::p1080);
    CHECK(show26::automatic_render_size(found("Card", 12288), support) == render_size::full);
    CHECK(show26::first_render_size(std::nullopt, support, false, found("Card", 6144)) == render_size::p1080);
    // With 1080p gone, the only non-experimental size left is Full.
    auto no_1080 = support;
    no_1080.sizes[static_cast<unsigned>(render_size::p1080)] = false;
    CHECK(show26::automatic_render_size(found("Card", 6144), no_1080) == render_size::full);
}

TEST(show26_first_render_size_never_overrides_a_player_choice)
{
    using show26::render_size;
    const auto support = all_sizes();
    const auto six_gb = found("NVIDIA GeForce GTX 1660 Ti", 6144);
    CHECK(show26::first_render_size(std::nullopt, support, false, six_gb) == render_size::p900);
    CHECK(show26::first_render_size(std::string{}, support, false, six_gb) == render_size::p900);
    CHECK(show26::first_render_size(std::nullopt, support, false, found("Card", 8192)) == render_size::p1080);
    CHECK(show26::first_render_size(std::nullopt, support, false, found("Card", 12282)) == render_size::full);
    // Detection failure keeps today's default and decides nothing.
    CHECK(!show26::first_render_size(std::nullopt, support, false, missing));
    for (const auto chosen : {"full", "1080p", "900p", "720p"})
        CHECK(!show26::first_render_size(std::string(chosen), support, false, six_gb));
    CHECK(!show26::first_render_size(std::nullopt, support, true, six_gb));
    CHECK(!show26::first_render_size(std::nullopt, show26::render_support{}, false, six_gb));
    const auto only_full = show26::read_render_support("0.1.10",
        R"({"schema":1,"render_sizes":["full"],"experimental_render_sizes":[]})", false);
    CHECK(!show26::first_render_size(std::nullopt, only_full, false, six_gb));
}
