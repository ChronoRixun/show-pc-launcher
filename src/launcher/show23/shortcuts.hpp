#pragma once

#include <filesystem>
#include <functional>

namespace show23
{
    // created_before: this launcher already created the shortcut at this place once. A missing shortcut is
    // then one the player deleted, and only an explicit choice writes it again.
    bool should_write_shortcut(const std::filesystem::path& shortcut, bool explicit_choice,
        const std::function<std::filesystem::path(const std::filesystem::path&)>& read_target,
        bool created_before = false);

    struct shortcut_result
    {
        bool desktop{};
        bool start_menu{};
    };

    shortcut_result update_shortcuts(bool explicit_choice);
}
