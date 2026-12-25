#include "std_include.hpp"
#include "show26_cache.hpp"
#include "show26_run_lock.hpp"

namespace show26_cache
{
    namespace
    {
        namespace paths = show23::input_paths;

        // Answers and lets go again: an inspected path that stays open can't be moved.
        std::optional<bool> is_folder(const fs::path& path)
        {
            const auto there = paths::inspect(path, true);
            if (there.error != paths::path_error::none || (there.present && !there.directory)) return std::nullopt;
            return there.present;
        }

        bool move(const fs::path& from, const fs::path& to)
        {
            return MoveFileExW(paths::extended(from).c_str(), paths::extended(to).c_str(), MOVEFILE_WRITE_THROUGH) != FALSE;
        }
    }

    fs::path aside_folder(const fs::path& run)
    {
        auto folder = run;
        folder += ".old-graphics-cache";
        return folder;
    }

    std::string set_aside(const fs::path& run)
    {
        if (is_folder(run) != true) return "failed";
        const show26::byte_lock lock(show26::run_lock(run));
        if (!lock) return "playing";
        const auto cache = run / "_PipelineCache", aside = aside_folder(run);
        const auto there = is_folder(cache), earlier = is_folder(aside);
        if (!there || !earlier) return "failed";
        if (!*there) return "none";
        auto last = aside;
        last += "-last";
        std::error_code ignored;
        fs::remove_all(paths::extended(last), ignored); // left by a rebuild that was cut off
        if (*earlier && !move(aside, last)) return "failed";
        if (!move(cache, aside))
        {
            if (*earlier) move(last, aside);
            return "failed";
        }
        // The one before. What can't be deleted now doesn't matter to the game.
        if (*earlier) fs::remove_all(paths::extended(last), ignored);
        return {};
    }
}
