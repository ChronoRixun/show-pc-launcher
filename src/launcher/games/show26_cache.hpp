#pragma once

#include <filesystem>
#include <string>

// The game's own graphics cache (run/_PipelineCache). A damaged list in it stops MLB The Show 26 while it
// starts, at every start. The game makes a new cache when there is none. It holds no saves, cards or settings.
namespace show26_cache
{
    namespace fs = std::filesystem;

    // Beside the run, not in it: the package's install26.py knows every name in a run.
    fs::path aside_folder(const fs::path& run);

    // Moves the cache aside. Only the last one is kept. "" on success, else a code for the page:
    // none (there is no cache), playing, failed. Then the cache is where it was.
    std::string set_aside(const fs::path& run);
}
