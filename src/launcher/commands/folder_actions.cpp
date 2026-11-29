#include "std_include.hpp"
#include "folder_actions.hpp"
#include "mods/game_mods.hpp"

namespace commands::folder_actions
{
    show23::input_paths::location mod_folder(const std::filesystem::path& install, const std::optional<std::string_view> name)
    {
        namespace paths = show23::input_paths;
        const auto mods = game_mods::mods_folder(install);
        if (!name)
        {
            auto directory = paths::inspect(mods);
            if (directory.error == paths::path_error::none && directory.directory) return directory;
            return {};
        }
        const auto component = paths::component_from_utf8(*name);
        if (!component || component->native().starts_with(L'.')) return {};
        const auto target = paths::relative_child(mods, *component);
        if (!target) return {};
        auto directory = paths::inspect(*target);
        if (!directory.directory || directory.error != paths::path_error::none) return {};
        const auto manifest = paths::inspect(directory.path / "pack.json");
        if (!manifest.present || manifest.directory || manifest.error != paths::path_error::none) return {};
        return directory;
    }
}
