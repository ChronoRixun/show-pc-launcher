#pragma once

#include "local_server.hpp"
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
        bool image{};           // `game` is a disc image
        std::optional<local_server> server{}; // runs beside the game
        std::string version{};                // of the program; only used with `server`
        std::wstring read_image{};            // this launcher's own reader of a disc image for it, or ""
    };

    std::vector<std::wstring> arguments(const play_request& request);
    std::vector<show23::environment_entry> environment(const play_request& request);
    // Inherited variables that would change what the program does never reach it.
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
        extra,      // a foreign file lies beside the program since it was checked; nothing was started
        savesBusy,  // a file at the top of the saves folder can't be read right now; nothing was started
        launch,     // Windows could not start the program
        files       // a folder or the log can't be used
    };
    const char* name(play_end value);

    // The codes 1 to 3 can also come from the game itself later on, so they only count when the program
    // wrote an "ERROR:" line.
    play_end classify(std::uint32_t code, bool error_line);

    // On its first start the game copies two of its large files beside the saves, about 10 GB. Its window
    // doesn't show that, so the launcher looks at the sizes of the files.
    struct game_data
    {
        std::uint64_t total{}, done{}; // bytes; both 0 when the player's copy doesn't have the files
        bool copying{};                // one of them is there, but still shorter than in the player's copy

        std::uint64_t missing() const { return total - done; }
        // What the drive with the saves needs before a start. Always with some room for the game's other files:
        // on a full drive a save that is just being written can be lost.
        std::uint64_t needed() const { return missing() + (1ull << 30); }
    };
    // `game` is the checked folder with PS3_GAME, `saves` the folder the program gets as --data.
    game_data look_at_game_data(const fs::path& game, const fs::path& saves, std::string_view title_id);

    // The programs (0.8.2 and 0.5.2) unpack two small archives of the game right beside them, in the player's
    // own game folder, and create three empty folders there. The page says so until both files are there.
    bool will_add_files(const fs::path& game);

    struct play_result
    {
        play_end end{};
        std::uint32_t code{};
        fs::path log;
        std::string found; // with `library` and `savesBusy`: the file's name
    };

    struct saves_check
    {
        play_end end = play_end::finished; // finished: nothing found, else library or savesBusy
        std::string found;                 // the file's name
    };

    // Looks at the top of `folder` for a file that Windows could load as a program or library, by its name or
    // its first bytes, and for any link. A file that can't be read right now, for instance because a cloud
    // sync has it open, could be one too, but is only named as busy when there is no real find. The saves folder is the program's working folder,
    // and Windows also looks there for a library it finds nowhere else. A pack of saves from somebody else
    // must not bring one.
    saves_check check_saves(const fs::path& folder);

    struct play_options
    {
        std::function<bool()> stop;
        // How long the program may take to close its window after Stop before it is ended.
        std::chrono::milliseconds close_wait{std::chrono::seconds(10)};
        std::function<void()> started;
        // Only with a server, before the game starts: `problem` is empty when it is ready, else why the game starts
        // without it. `kept` says whether the player's progress there has a copy.
        std::function<void(const std::string& problem, bool kept)> served;
        // Whether nothing foreign lies beside the program. Asked again before the server starts, when it just read the
        // player's copy, and right before the game.
        std::function<bool()> untouched;
    };

    play_result play(const play_request& request, const play_options& options);
}
