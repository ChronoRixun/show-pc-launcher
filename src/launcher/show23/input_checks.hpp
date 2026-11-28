#pragma once

#include "setup.hpp"
#include "games/game.hpp"

#include <functional>
#include <string_view>

namespace show23
{
    using executable_reference = games::executable_reference;

    struct input_check_options
    {
        // The game whose title, content ID, versions and executable name the inputs must have.
        const games::game_descriptor* game = &games::show23;
        executable_reference base = games::show23.base.executable;
        executable_reference update = games::show23.update.executable;
        std::function<std::optional<std::uint64_t>(const fs::path&)> free_space;
        std::function<bool(const fs::path&, bool creating_folder)> writable;
        std::vector<fs::path> protected_destinations;
    };

    // Console and window use the same checker. This function does not save any settings.
    input_check_options default_input_check_options();
    checked_inputs check_inputs(const setup_request& request, const input_check_options& options);
}
