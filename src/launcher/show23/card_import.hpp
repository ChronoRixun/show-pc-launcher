#pragma once

#include "setup.hpp"
#include "games/game.hpp"

#include <utils/named_mutex.hpp>

#include <chrono>
#include <functional>
#include <string_view>

namespace show23
{
    struct card_status
    {
        unsigned cards{};
        std::string date;     // the server's UTC day, which names the folder
        std::string finished; // when the import finished, UTC (ISO 8601), when the manifest says
        fs::path folder; // data/import-cache/<date>
    };

    struct card_progress
    {
        unsigned page{};
        unsigned total{};
        unsigned cards{};
        // After the pages the importer downloads the missing card pictures. One that says how many
        // ("import: pictures N/M") sets counted; an older importer prints nothing until it is done.
        unsigned pictures{};
        unsigned picture_total{};
        bool counted{};
        bool done{};
    };

    bool parse_card_progress(std::string_view line, card_progress& progress);

    class card_progress_lines
    {
    public:
        using reporter = std::function<void(const card_progress&)>;
        void append(std::string_view bytes, const reporter& report);
        void finish(const reporter& report);
        bool completed() const { return progress_.done; }

    private:
        std::string line_;
        bool discard_{};
        card_progress progress_;
    };

    std::optional<card_status> read_card_status(const fs::path& install, const games::game_descriptor& game = games::show23);

    struct card_import_result
    {
        const char* status;
        fs::path log;
    };

    // What holds Show 23's local-server activity lock in this launcher.
    enum class activity { none, cards, play, runtime, manual };

    // A game's local-server activity: one card import, game session or runtime change at a time, across
    // every launcher and manual command on the PC. A wait lets an activity that is just finishing let go.
    class activity_lock
    {
    public:
        explicit activity_lock(activity what = activity::manual, std::chrono::milliseconds wait = {},
                               const games::game_descriptor& game = games::show23);
        ~activity_lock();
        activity_lock(const activity_lock&) = delete;
        activity_lock& operator=(const activity_lock&) = delete;
        explicit operator bool() const { return held_; }

        // The activity of this launcher that holds the lock; none when it is free here or held by another
        // program (another launcher, a manual command).
        static activity holder();

    private:
        utils::named_mutex mutex_;
        bool track_show23_{};
        bool held_{};
    };

    card_import_result import_cards(const fs::path& install, const fs::path& server_folder,
        const std::function<bool()>& cancel, const std::function<void(const card_progress&)>& report,
        const games::game_descriptor& game = games::show23);
}
