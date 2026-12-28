#include "std_include.hpp"
#include "test.hpp"
#include "commands/project.hpp"

#include <brand.hpp>

TEST(community_action_targets_the_project_invite)
{
    CHECK(std::wstring_view(brand::community_url) == L"https://discord.gg/uJ729Q9TYJ");
}

TEST(project_addresses_follow_the_game_records)
{
    for (const auto* game : {&games::show20, &games::show21, &games::show22, &games::show23, &games::show24,
                             &games::show24intl, &games::show21_service, &games::show22_service})
    {
        CHECK(game->port.author && std::string_view(game->port.author) == "ChronoRixun");
        CHECK(commands::project_address(game->key, game, false) == std::string("https://github.com/") + game->runtime_repo);
        CHECK(game->port.base && std::string_view(game->port.base) == "mlb_pc");
        CHECK(game->port.base_author && std::string_view(game->port.base_author) == "victorgbd");
        CHECK(game->port.console && std::string_view(game->port.console) == "PS4");
        CHECK(commands::project_address(game->key, game, true) == "https://github.com/victorgbd/mlb_pc");
    }
    CHECK(commands::project_address(show26::key, nullptr, false) == std::string("https://github.com/") + show26::release_repo);
    CHECK(show26::port.base && std::string_view(show26::port.base) == "AnyKyty");
    CHECK(show26::port.base_author && std::string_view(show26::port.base_author) == "simnJS");
    CHECK(show26::port.console && std::string_view(show26::port.console) == "PS5");
    CHECK(commands::project_address(show26::key, nullptr, true) == "https://github.com/simnJS/AnyPS5");
    auto without_base = games::show20;
    without_base.port = {"Another author"};
    CHECK(commands::project_address(without_base.key, &without_base, true).empty());
    CHECK(commands::project_address("launcher", nullptr, false) == "https://github.com/ChronoRixun/show-pc-launcher");
    CHECK(commands::project_address("launcher", nullptr, false) == std::string("https://github.com/") + brand::launcher_repository);
    CHECK(commands::project_address("launcher", nullptr, true).empty());
    CHECK(commands::project_address("unknown", nullptr, false).empty());
    CHECK(commands::project_address("unknown", &games::show24, false).empty());
#ifdef LAUNCHER_UPDATE_FIXTURE
    CHECK(commands::project_address(games::fixture.key, &games::fixture, false).empty());
    CHECK(commands::project_address(games::fixture.key, &games::fixture, true).empty());
#endif
}

TEST(project_addresses_require_https_and_exact_github_host_without_whitespace_or_controls)
{
    for (const auto* url : {"http://github.com/a/b", "https://example.org/a/b", "https://github.com.example.org/a/b",
                            "https://github.com@example.org/a/b", "https://github.com:443/a/b", "https://github.com/",
                            "https://github.com/a b", "https://github.com/a\tb", "https://github.com/a\nb",
                            "https://github.com/a\x7f" "b"})
        CHECK(games::github_project(url).empty());
    constexpr char embedded_nul[] = "https://github.com/a\0b";
    CHECK(games::github_project(std::string_view(embedded_nul, sizeof(embedded_nul) - 1)).empty());
}

TEST(project_test_instances_report_the_address_without_opening_a_browser)
{
    rapidjson::Document reply;
    unsigned calls = 0;
    const auto open = [&](const std::string&) { ++calls; return true; };
    const auto url = commands::project_address("show24", &games::show24, true);
    commands::open_project(reply, url, true, open);
    CHECK(reply.IsString() && reply.GetString() == url);
    CHECK(calls == 0);
    commands::open_project(reply, {}, false, open);
    CHECK(reply.IsFalse() && calls == 0);
    commands::open_project(reply, url, false, open);
    CHECK(reply.IsTrue() && calls == 1);
}
