#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>

// The highest number (sequence) of each signed list this launcher has accepted. Shared by the lists that
// have one. A number counts from the launcher's settings and from this run, whichever is higher.
//
// No files or Windows here: the caller gives it the settings, and the unit tests a double.
namespace release_index
{
    class seen_sequences
    {
    public:
        struct settings
        {
            std::function<std::optional<std::string>(const std::string& key)> load;
            // Compares and writes in one step (utils::properties::store_if_higher with max_sequence as its
            // limit): a number read a moment ago may be missing only because the settings were busy.
            std::function<void(const std::string& key, std::uint64_t value)> store_if_higher;
            // False when the settings are there but can't be read; load() alone can't tell that from "never stored".
            std::function<bool()> readable;
            std::function<void(const std::string& line)> note;
        };

        explicit seen_sequences(settings values);

        // The number a list must reach. nullopt when none is known: then any valid list is accepted, also
        // with unreadable settings, so that such a player still gets updates. That case is noted.
        std::optional<std::uint64_t> highest(const std::string& key);
        // Remembers an accepted list. Never stores less than what was seen before.
        void accepted(const std::string& key, std::uint64_t sequence);

        // Hold this from highest() to accepted(), so that two checks can't cross.
        std::unique_lock<std::mutex> lock() { return std::unique_lock(mutex_); }

    private:
        std::optional<std::uint64_t> stored(const std::string& key);

        settings settings_;
        std::map<std::string, std::uint64_t> run_;
        std::set<std::string> damaged_; // noted once per run
        std::mutex mutex_;
    };
}
