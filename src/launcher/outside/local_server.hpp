#pragma once

#include "list.hpp"
#include "show23/child_process.hpp"

#include <chrono>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// The server some programs bring along for a mode that once needed the internet
// (docs/outside-games.md#local-server). How it is started stands in the signed list, with each version, so a
// changed server needs no new launcher. It runs only while the game does, and only on this PC.
//
//   <saves>/local-server/progress           what the player has there; the server writes it
//   <saves>/local-server/progress-copies    the newest five dated copies, made before a start
//   <saves>/local-server/content-<version>  read from the player's own copy of the game; can be made again
namespace outside
{
    namespace fs = std::filesystem;

    struct server_request
    {
        local_server how;
        std::string version;
        fs::path program_folder; // the checked version's folder; every file in it is locked while it runs
        fs::path game;           // the player's checked copy
        bool image{};            // `game` is a disc image
        fs::path data;           // <saves>/local-server
        fs::path log;            // written anew at every start
        std::wstring read_image{}; // what {read_image} stands for, or "" when the launcher has no reader
        std::function<bool()> untouched{}; // whether nothing foreign lies beside the program; asked again after reading
        std::chrono::milliseconds prepare_wait{std::chrono::minutes(2)}, start_wait{std::chrono::seconds(30)};
    };

    // Replaces {program}, {game}, {content}, {progress}, {port} and {port2}; nullopt with any other word in
    // braces. What was put in isn't looked at again.
    std::optional<std::wstring> fill_in(std::string_view text, const std::vector<std::pair<std::string_view, std::wstring>>& values);

    // Copies `progress` into `copies`/<date>-<time> when it differs from the newest copy there, compares every
    // byte, and keeps the newest `limit` and the newest of each of the last seven days. True when the newest copy is the same as `progress` afterwards, or
    // there is nothing to copy. Never changes `progress`.
    bool keep_progress(const fs::path& progress, const fs::path& copies, std::size_t limit = 5);

    // The answer of start() when this version's server can't read what it needs from a disc image. Another try
    // changes nothing, the player's folder does.
    inline constexpr std::string_view needs_folder = "it can't read the player's copy from a disc image";

    // Only ever ends what it started itself: the server runs in a job of its own, which ends with this object
    // and, should the launcher crash, with the launcher.
    class running_server
    {
    public:
        ~running_server() { stop(); }
        // Prepares and starts the server and waits until it answers. Empty on success, "cancelled", else an
        // error for the log; then nothing of it runs any more.
        std::string start(const server_request& request, const std::function<bool()>& stop);
        const std::vector<std::wstring>& game_arguments() const { return game_arguments_; }
        void stop() { child_.stop(); }

    private:
        show23::child_process child_;
        std::vector<std::wstring> game_arguments_;
    };
}
