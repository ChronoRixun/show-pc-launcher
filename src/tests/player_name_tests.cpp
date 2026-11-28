#include "std_include.hpp"
#include "show23/player_name.hpp"
#include "test.hpp"

#include <map>
#include <utils/property_keys.hpp>

using namespace show23;

TEST(player_name_validation_trims_and_enforces_what_the_game_shows)
{
    CHECK(normalize_player_name("  Batter-7_A ") == "Batter-7_A");
    CHECK(normalize_player_name("1234567890123456").has_value());
    CHECK(normalize_player_name("Ab-c_D9-0123456z") == "Ab-c_D9-0123456z");
    // The game shows a space as X ("RC Tester" -> "RCXTester"), so a name has none.
    for (const auto* invalid : {"", "AB", "12345678901234567", "A\tBC", "Batter!", "\xc3\x89lodie", "RC Tester", "A B"})
        CHECK(!normalize_player_name(invalid));
    CHECK(suggest_player_name(L"  _Bat!ter  ") == "_Batter");
    CHECK(suggest_player_name(L"  !  ") == "Player");
    CHECK(suggest_player_name(L"12345678901234567") == "1234567890123456");
    CHECK(suggest_player_name(L" Jane  Doe ") == "Jane_Doe");
}

TEST(player_name_repair_replaces_spaces_with_underscores)
{
    CHECK(repair_player_name("RC Tester") == "RC_Tester");
    CHECK(repair_player_name("  Old Player ") == "Old_Player");
    CHECK(repair_player_name("A  B") == "A__B");
    CHECK(repair_player_name("Batter") == "Batter");
    CHECK(!repair_player_name("Bad Name!"));
    CHECK(!repair_player_name("This name is too long"));
    CHECK(!repair_player_name("   "));
}

namespace
{
    struct fake_properties
    {
        std::map<std::string, std::string> values;
        int writes{};
        property_load load() { return [this](const std::string& key) -> std::optional<std::string> {
            const auto found = values.find(key);
            return found == values.end() ? std::nullopt : std::optional{found->second};
        }; }
        property_store store() { return [this](const std::string& key, const std::string& value) {
            values[key] = value;
            ++writes;
        }; }
    };
}

TEST(saved_player_name_with_a_space_is_replaced_once_and_reported)
{
    fake_properties properties;
    properties.values[property_keys::PLAYER_NAME] = "RC Tester";
    auto saved = load_player_name(properties.load(), properties.store());
    CHECK(saved.name == "RC_Tester");
    CHECK(saved.replaced == "RC Tester");
    CHECK(properties.values[property_keys::PLAYER_NAME] == "RC_Tester");
    CHECK(properties.values[property_keys::PLAYER_NAME_REPLACED] == "RC Tester");

    // Later starts keep the new name and the notice, without writing again.
    const auto writes = properties.writes;
    saved = load_player_name(properties.load(), properties.store());
    CHECK(saved.name == "RC_Tester");
    CHECK(saved.replaced == "RC Tester");
    CHECK(properties.writes == writes);

    // The notice ends once a name is saved (store_player_name clears the key).
    properties.values[property_keys::PLAYER_NAME_REPLACED] = "";
    CHECK(load_player_name(properties.load(), properties.store()).replaced.empty());
}

TEST(saved_player_name_that_cannot_be_repaired_is_dropped_without_writes)
{
    for (const auto* stored : {"", "Bad Name!", "This name is too long"})
    {
        fake_properties properties;
        properties.values[property_keys::PLAYER_NAME] = stored;
        const auto saved = load_player_name(properties.load(), properties.store());
        CHECK(saved.name.empty());
        CHECK(saved.replaced.empty());
        CHECK(properties.writes == 0);
    }
    fake_properties none;
    CHECK(load_player_name(none.load(), none.store()).name.empty());
    CHECK(none.writes == 0);
}

TEST(saved_valid_player_name_is_kept_unchanged)
{
    fake_properties properties;
    properties.values[property_keys::PLAYER_NAME] = "Batter-7_A";
    const auto saved = load_player_name(properties.load(), properties.store());
    CHECK(saved.name == "Batter-7_A");
    CHECK(saved.replaced.empty());
    CHECK(properties.writes == 0);
}
