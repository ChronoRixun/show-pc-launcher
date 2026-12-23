#include "std_include.hpp"
#include "show23/resolution.hpp"
#include "test.hpp"

#include "games/dry_run.hpp"
#include <utils/io.hpp>
#include <utils/properties.hpp>

TEST(resolution_presets_match_the_engine_window_dimensions)
{
    using namespace show23;
    const auto* hd = find_resolution("720p");
    const auto* full_hd = find_resolution("1080p");
    CHECK(hd && hd->width == 1280 && hd->height == 720);
    CHECK(full_hd && full_hd->width == 1920 && full_hd->height == 1080);
    CHECK(default_resolution.id == "1080p");
    CHECK(!find_resolution("1440p"));
}

TEST(properties_game_resolution_preserves_the_legacy_file_and_saves_independent_choices)
{
    using namespace show23;
    namespace props = utils::properties;
    constexpr std::string_view keys[]{"show20", "show21", "show22", "show23", "show24", "show24intl"};
    const auto file = props::get_appdata_path() / "user" / "properties.json";
    const std::string legacy = R"({"show23-resolution":"720p","show23-player-name":"Test_Player","show23-fullscreen":"true","launcher-language":"es","show24-runtime-channel":"beta","show26-render-size":"900p"})";
    CHECK(utils::io::write_file(file, legacy));
    for (const auto key : keys)
    {
        const auto loaded = load_game_resolution(key);
        CHECK(loaded && loaded->id == "720p");
    }
    CHECK(utils::io::read_file(file) == legacy);
    CHECK(store_game_resolution("show20", "720p"));
    CHECK(props::load("resolution-show20") == "720p");
    CHECK(store_game_resolution("show24", "1080p"));
    CHECK(load_game_resolution("show20")->id == "720p");
    CHECK(load_game_resolution("show24")->id == "1080p");
    CHECK(load_game_resolution("show24intl")->id == "720p");
    CHECK(props::load("show23-resolution") == "720p");
    CHECK(props::load("show23-player-name") == "Test_Player");
    CHECK(props::load("show23-fullscreen") == "true");
    CHECK(props::load("launcher-language") == "es");
    CHECK(props::load("show24-runtime-channel") == "beta");
    CHECK(props::load("show26-render-size") == "900p");
    for (const auto key : {"", "show26", "show26-other", "show23-extra", "unknown"})
    {
        CHECK(!load_game_resolution(key));
        CHECK(!store_game_resolution(key, "720p"));
        CHECK(!props::load(std::string("resolution-") + key));
    }
    CHECK(!store_game_resolution("show24", "1440p"));
    CHECK(load_game_resolution("show24")->id == "1080p");
    CHECK(props::store("resolution-show23", "broken"));
    CHECK(load_game_resolution("show23")->id == "720p");
    CHECK(games::dry_run_plan(games::show23, file.parent_path(), "0.2.8",
        *load_game_resolution("show23")).find(R"("BB_WINDOW_SIZE":"1280x720")") != std::string::npos);
}

TEST(properties_game_resolution_uses_the_default_if_no_valid_value_exists)
{
    CHECK(show23::load_game_resolution("show22")->id == show23::default_resolution.id);
    CHECK(utils::properties::store("show23-resolution", "invalid"));
    CHECK(show23::load_game_resolution("show22")->id == show23::default_resolution.id);
    CHECK(!utils::properties::load("resolution-show22"));
}
