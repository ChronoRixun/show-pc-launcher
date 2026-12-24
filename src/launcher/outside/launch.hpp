#pragma once

#include "show23/child_process.hpp"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Starting an outside game's program (docs/outside-games.md#play): its arguments, its environment, its
// log and what its exit code means.
namespace outside
{
    namespace fs = std::filesystem;

    // The player's choices. Every value is one of a fixed list, so nothing free reaches the command line.
    struct play_settings
    {
        std::string window = "window";     // window, fullscreen
        std::string resolution = "1080p";  // 720p, 900p, 1080p, 1440p, 4k
        std::string vsync = "on";          // on, off
        std::string frame_limit = "on";    // on, off: only for a program that has the option
        std::string filtering = "8";       // 0, 2, 4, 8, 16
        std::string fast_geometry = "on";  // on, off: off only for troubleshooting
    };

    // Sets `name` to `value` when both are known; false otherwise.
    bool set_choice(play_settings& settings, std::string_view name, std::string_view value);
    // Every choice as name and value, in the page's order.
    std::vector<std::pair<std::string, std::string>> choices(const play_settings& settings);

    struct play_request
    {
        fs::path program;     // the checked program file
        fs::path game, eboot; // the player's checked copy
        fs::path saves;       // this game's own folder, outside every installed version
        fs::path cache;       // graphics caches; may be deleted at any time
        fs::path logs;
        play_settings settings;
        bool has_frame_limit{}; // the program knows --unlock-fps
    };

    std::vector<std::wstring> arguments(const play_request& request);
    std::vector<show23::environment_entry> environment(const play_request& request);
    // Inherited variables that would change what the program does, a disc key's among them, never reach it.
    const std::vector<std::wstring>& ignored_prefixes();

    enum class play_end
    {
        finished,   // the player closed the game
        stopped,    // Stop, or the launcher closed
        memory,     // 1: no memory for the game
        eboot,      // 2: EBOOT.ELF is missing or unreadable
        copy,       // 3: the game copy wasn't found or can't be opened
        unexpected, // anything else
        library,    // a program file lies at the top of the saves folder; nothing was started
        launch,     // Windows could not start the program
        files       // a folder or the log can't be used
    };
    const char* name(play_end value);

    // The codes 1 to 3 can also come from the game itself later on, so they only count when the program
    // wrote an "ERROR:" line.
    play_end classify(std::uint32_t code, bool error_line);

    struct play_result
    {
        play_end end{};
        std::uint32_t code{};
        fs::path log;
        std::string found; // with `library`: the file's name
    };

    // The first file at the top of `folder` that Windows could load as a program or library, by its name or
    // its first bytes, and any link; "" when there is none. The saves folder is the program's working folder,
    // and Windows also looks there for a library it finds nowhere else. A pack of saves from somebody else
    // must not bring one.
    std::string loadable_file(const fs::path& folder);

    struct play_options
    {
        std::function<bool()> stop;
        // How long the program may take to close its window after Stop before it is ended.
        std::chrono::milliseconds close_wait{std::chrono::seconds(10)};
        std::function<void()> started;
    };

    play_result play(const play_request& request, const play_options& options);
}
