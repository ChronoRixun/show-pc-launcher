#pragma once

#include "setup.hpp"

#include <functional>
#include <string_view>

namespace show23
{
    // The game shows the system user name the engine hands it (BB_USER_NAME) like a PSN online ID:
    // letters, digits, '-' and '_' stay as they are; any other character, a space included, is shown
    // as 'X' ("RC Tester" becomes "RCXTester", also in its download file names). So a name is 3 to 16
    // of those characters.
    std::optional<std::string> normalize_player_name(std::string_view name);
    // A saved name from before spaces were refused: each space becomes '_' when the result is a valid name.
    std::optional<std::string> repair_player_name(std::string_view name);
    std::string suggest_player_name(std::wstring_view account);
    std::string windows_player_name();

    struct saved_player_name
    {
        std::string name;     // empty when no valid name is saved
        std::string replaced; // the saved name it replaced automatically, until the player saves a name
    };

    using property_load = std::function<std::optional<std::string>(const std::string&)>;
    using property_store = std::function<void(const std::string&, const std::string&)>;

    // Reads the saved name; a name with spaces is repaired and stored once, and the old one is kept for the notice.
    saved_player_name load_player_name(const property_load& load, const property_store& store);
    saved_player_name load_player_name();
    // Stores a name the player chose (already normalized) and clears the notice of an automatic change.
    bool store_player_name(const std::string& name);
}
