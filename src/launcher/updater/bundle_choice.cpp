#include "std_include.hpp"
#include "game_channel.hpp"
#include "part_store.hpp"
#include "test_kit.hpp"

#include <Windows.h>
#include <versions/records.hpp>
#include <utils/wine_mount.hpp>

// Choosing among a game's bundle folders, and naming where its active runtime came from. Kept apart
// from game_channel.cpp (downloads, settings) so that the native tests can use it on plain folders.
namespace game_channel
{
    namespace
    {
        bool plain_directory(const fs::path& path)
        {
            const auto attributes = GetFileAttributesW(path.c_str());
            return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) &&
                (!(attributes & FILE_ATTRIBUTE_REPARSE_POINT) || utils::nt::is_wine_mount(path.c_str()));
        }
    }

    std::string release_of(const fs::path& folder)
    {
        const auto runtime = parts::read_runtime(folder);
        return runtime.error.empty() && !runtime.root.empty() ? runtime.root.filename().string() : std::string{};
    }

    fs::path select_bundle(const fs::path& root, std::string_view game, const fs::path& launcher_bundle,
                           std::string_view release, release_channel::channel selected)
    {
        auto best = launcher_bundle;
        auto best_version = release_of(launcher_bundle);
        if (!release.empty() && best_version == release) return best;
        if (!release.empty()) best.clear();
        const auto prefix = std::string(game) + "-";
        std::error_code error;
        if (!plain_directory(root)) return best;
        for (fs::directory_iterator entry(root, error), end; !error && entry != end; entry.increment(error))
        {
            const auto name = entry->path().filename().string();
            if (!name.starts_with(prefix)) continue;
            const auto version = name.substr(prefix.size());
            if (!parts::is_version(version) || test_kit::reserved_version(version) || !plain_directory(entry->path())) continue;
            if (release_of(entry->path()) != version) continue;
            if (!release.empty())
            {
                if (version == release) return entry->path();
                continue;
            }
            if (selected == release_channel::channel::stable)
            {
                std::string parse_error;
                const auto set = set_manifest::parse(versions::read_record(entry->path() / "set.json", 64 * 1024), parse_error);
                if (!set || set->game != game || set->version != version || set->channel != selected) continue;
            }
            if (best_version.empty() || release_channel::compare(version, best_version) > 0)
            {
                best = entry->path();
                best_version = version;
            }
        }
        return best;
    }

    runtime_source source_of(const fs::path& root, std::string_view game, const fs::path& launcher_bundle,
                             const fs::path& install, release_channel::channel selected)
    {
        const auto active = install.empty() ? std::string{} : release_of(install);
        if (active.empty())
        {
            const auto chosen = select_bundle(root, game, launcher_bundle, {}, selected);
            if (chosen.empty() || release_of(chosen).empty()) return runtime_source::none;
            return chosen == launcher_bundle ? runtime_source::launcher : runtime_source::channel;
        }
        if (active == release_of(launcher_bundle)) return runtime_source::launcher;
        if (!select_bundle(root, game, launcher_bundle, active).empty()) return runtime_source::channel;
        return runtime_source::install;
    }

    std::string_view source_name(runtime_source source)
    {
        switch (source)
        {
            case runtime_source::launcher: return "launcher";
            case runtime_source::channel: return "channel";
            case runtime_source::install: return "install";
            default: return "";
        }
    }
}
