#include "std_include.hpp"
#include "show23/player_name.hpp"
#include "test.hpp"

#include <map>
#include <utils/property_keys.hpp>

using namespace show23;

TEST(player_name_validation_trims_and_enforces_what_the_game_shows)
{
    CHECK(normalize_player_name("  Batter-7_A ") == "Batter-7_A");
    CHECK(normalize_player_name("A123456789012345") == "A123456789012345");
    CHECK(normalize_player_name("Ab-c_D9-0123456z") == "Ab-c_D9-0123456z");
    // The game shows a space as X ("RC Tester" -> "RCXTester"), so a name has none.
    for (const auto* invalid : {"", "AB", "A1234567890123456", "A\tBC", "Batter!", "\xc3\x89lodie",
         "RC Tester", "A B", "7Batter", "_Batter", "-Batter", "1234567890123456"})
        CHECK(!normalize_player_name(invalid));
    CHECK(suggest_player_name(L"  _Bat!ter  ") == "Batter");
    CHECK(suggest_player_name(L" 7Batter ") == "Batter");
    CHECK(suggest_player_name(L"_ab") == "Player");
    CHECK(suggest_player_name(L"  !  ") == "Player");
    CHECK(suggest_player_name(L"12345678901234567") == "Player");
    CHECK(suggest_player_name(L"12345678901234567Batter") == "Batter");
    CHECK(suggest_player_name(L" Jane  Doe ") == "Jane_Doe");
}

TEST(player_name_repair_removes_leading_nonletters_and_replaces_spaces)
{
    CHECK(repair_player_name("RC Tester") == "RC_Tester");
    CHECK(repair_player_name("  Old Player ") == "Old_Player");
    CHECK(repair_player_name("A  B") == "A__B");
    CHECK(repair_player_name("7Batter") == "Batter");
    CHECK(repair_player_name("_Batter") == "Batter");
    CHECK(repair_player_name(" -7_Old Player ") == "Old_Player");
    CHECK(!repair_player_name("_ab"));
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

TEST(saved_player_name_without_a_leading_letter_is_repaired_and_reported)
{
    for (const auto* stored : {"7Batter", "_Batter", "-Batter", "_ab", "123"})
    {
        fake_properties properties;
        properties.values[property_keys::PLAYER_NAME] = stored;
        const auto expected = std::string_view(stored).ends_with("Batter") ? "Batter" : windows_player_name();
        const auto saved = load_player_name(properties.load(), properties.store());
        CHECK(saved.name == expected && saved.replaced == stored);
        CHECK(properties.values[property_keys::PLAYER_NAME] == expected);
        CHECK(properties.values[property_keys::PLAYER_NAME_REPLACED] == stored);
        CHECK(load_player_name(properties.load(), properties.store()).replaced == stored);
        CHECK(properties.writes == 2);
    }
}

TEST(empty_player_name_is_not_replaced)
{
    fake_properties none;
    CHECK(load_player_name(none.load(), none.store()).name.empty());
    none.values[property_keys::PLAYER_NAME] = " ";
    CHECK(load_player_name(none.load(), none.store()).replaced.empty());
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
