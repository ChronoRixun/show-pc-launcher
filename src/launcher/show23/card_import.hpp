#pragma once

#include "setup.hpp"
#include "games/game.hpp"

#include <utils/named_mutex.hpp>

#include <chrono>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace parts { struct installed_runtime; }

namespace show23
{
    struct card_status
    {
        unsigned cards{};
        std::string date;     // the server's UTC day, which names the folder
        std::string finished; // when the import finished, UTC (ISO 8601), when the manifest says
        fs::path folder; // data/import-cache/<date>
        unsigned missing_pictures{}; // the cards are complete, but the picture download stopped early
    };

    enum class card_step { cards, ratings };

    // The next unfinished step for an install. The launcher stores the record; the importer owns
    // its cache. A pending request is eligible once at startup and once after each pause for Play.
    class card_download_request
    {
    public:
        explicit card_download_request(std::string_view saved = {});
        std::string record() const;
        void begin(const fs::path& install);
        void clear();
        bool forget_other_install(const std::optional<fs::path>& install);
        bool take_resume(bool blocked);
        void pause_for_play();
        void play_ended() { paused_ = false; }
        void cards_finished() { step_ = card_step::ratings; }
        bool wanted() const { return !install_.empty(); }
        bool paused() const { return paused_; }
        bool resume_pending() const { return resume_; }
        card_step step() const { return step_; }

    private:
        fs::path install_;
        card_step step_{card_step::cards};
        bool paused_{}, resume_{};
    };

    struct card_progress
    {
        unsigned page{};
        unsigned total{};
        unsigned reused_pages{};
        unsigned cards{};
        // After the pages the importer downloads the missing card pictures. One that says how many
        // ("import: pictures N/M") sets counted; an older importer prints nothing until it is done.
        unsigned pictures{};
        unsigned picture_total{};
        bool counted{};
        unsigned pictures_missing{}; // "import: pictures incomplete N"
        bool done{};
        std::optional<unsigned> eta_seconds;
    };

    bool parse_card_progress(std::string_view line, card_progress& progress, card_step step = card_step::cards);

    class card_progress_lines
    {
    public:
        using reporter = std::function<void(const card_progress&)>;
        explicit card_progress_lines(card_step step = card_step::cards) : step_(step) {}
        void append(std::string_view bytes, const reporter& report);
        void finish(const reporter& report);
        bool completed() const { return progress_.done; }
        const card_progress& progress() const { return progress_; }

    private:
        card_step step_;
        std::string line_;
        bool discard_{};
        card_progress progress_;
    };

    // Whether the installed server part can import special cards, for a game whose first server parts could not.
    bool cards_available(const parts::installed_runtime& runtime, const games::game_descriptor& game);
    std::optional<card_status> read_card_status(const fs::path& install, const games::game_descriptor& game = games::show23);
    bool valid_card_timestamp(std::string_view utc);
    bool ratings_import_complete(const fs::path& install);

    // What the Cards panel shows of an install's finished imports. The importer replaces its manifest.json at the end
    // of a step, which Windows refuses while anybody has that file open, this launcher's status check included. So
    // while our own importer is at a step, that step's manifest stays closed and the last status read stands.
    class card_status_cache
    {
    public:
        // `running` is the step our own importer is at in `install`, if any. Each step writes only its own manifest.
        std::optional<card_status> cards(const fs::path& install, const games::game_descriptor& game,
                                         std::optional<card_step> running);
        bool ratings(const fs::path& install, std::optional<card_step> running);

    private:
        std::optional<fs::path> cards_install_, ratings_install_; // the installs of the values below, once read
        std::optional<card_status> cards_;
        bool ratings_{};
    };

    // How an importer that wasn't canceled ended. Exit code 2 has two meanings: with the line and the manifest
    // of a picture download that stopped early the cards are complete and usable ("picturesMissing");
    // otherwise the connection failed before the cards were ("network"). The same for every game's importer.
    const char* card_exit_status(std::optional<unsigned long> code, const card_progress& progress,
                                 const std::optional<card_status>& status);

    // The importer's arguments after Python itself.
    std::vector<std::wstring> card_import_arguments(const fs::path& script, const fs::path& install,
        const games::game_descriptor& game, card_step step = card_step::cards);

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
        const games::game_descriptor& game = games::show23, card_step step = card_step::cards);
}
