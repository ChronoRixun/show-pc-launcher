#pragma once

#include "show23/input_paths.hpp"

namespace commands::folder_actions
{
    show23::input_paths::location mod_folder(const std::filesystem::path& install, std::optional<std::string_view> name);
}
