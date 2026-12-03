#pragma once

#include "setup.hpp"

#include <functional>
#include <string_view>

namespace show23
{
    // 3 to 16 ASCII characters. Start with a letter, then allow letters, digits, '-' and '_'.
    std::optional<std::string> normalize_player_name(std::string_view name);
    // Drop leading nonletters and replace spaces with '_' if the result is a valid name.
    std::optional<std::string> repair_player_name(std::string_view name);
    std::string suggest_player_name(std::wstring_view account);
    std::string windows_player_name();

    struct saved_player_name
    {
        std::string name;     // empty when no valid name is saved
        std::string replaced; // the saved name it replaced automatically, until the player saves a name
    };

    // Applies the same repair and Windows account fallback to saved and imported names.
    saved_player_name resolve_player_name(std::string_view name);

    using property_load = std::function<std::optional<std::string>(const std::string&)>;
    using property_store = std::function<void(const std::string&, const std::string&)>;

    // Stores an adjusted name once and keeps the original for the notice.
    saved_player_name load_player_name(const property_load& load, const property_store& store);
    saved_player_name load_player_name();
    // Stores a name the player chose (already normalized) and clears the notice of an automatic change.
    bool store_player_name(const std::string& name);
}
