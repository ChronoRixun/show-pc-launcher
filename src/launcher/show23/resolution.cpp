#include "std_include.hpp"
#include "resolution.hpp"

#include <utils/properties.hpp>
#include <utils/property_keys.hpp>

namespace show23
{
    namespace
    {
        bool supports_resolution(std::string_view game)
        {
            constexpr std::string_view games[]{"show20", "show21", "show22", "show23", "show24", "show24intl"};
            return std::ranges::find(games, game) != std::end(games);
        }
    }

    std::optional<resolution> load_game_resolution(std::string_view game)
    {
        if (!supports_resolution(game)) return std::nullopt;
        const auto values = utils::properties::load_many({"resolution-" + std::string(game), property_keys::RESOLUTION});
        for (const auto& value : values)
            if (value)
                if (const auto* preset = find_resolution(*value)) return *preset;
        return default_resolution;
    }

    bool store_game_resolution(std::string_view game, const std::string& id)
    {
        return supports_resolution(game) && find_resolution(id) &&
            utils::properties::store("resolution-" + std::string(game), id);
    }

    const resolution* find_resolution(std::string_view id)
    {
        const auto found = std::ranges::find(resolutions, id, &resolution::id);
        return found == std::end(resolutions) ? nullptr : &*found;
    }
}
