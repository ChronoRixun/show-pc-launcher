#include "std_include.hpp"
#include "seen_sequences.hpp"
#include "release_index.hpp"

namespace release_index
{
    seen_sequences::seen_sequences(settings values) : settings_(std::move(values))
    {
    }

    std::optional<std::uint64_t> seen_sequences::stored(const std::string& key)
    {
        const auto text = settings_.load ? settings_.load(key) : std::nullopt;
        if (!text) return std::nullopt;
        if (!text->empty() && text->size() <= 16 && std::ranges::all_of(*text, [](const char c) { return c >= '0' && c <= '9'; }))
            if (const auto value = std::stoull(*text); value <= max_sequence) return value;
        if (settings_.note && damaged_.insert(key).second) settings_.note(key + ": the stored number is damaged and isn't used");
        return std::nullopt;
    }

    std::optional<std::uint64_t> seen_sequences::highest(const std::string& key)
    {
        auto value = stored(key);
        if (const auto run = run_.find(key); run != run_.end() && (!value || run->second > *value)) value = run->second;
        if (!value && settings_.readable && !settings_.readable() && settings_.note)
            settings_.note(key + ": the launcher settings can't be read; no earlier number is known");
        return value;
    }

    void seen_sequences::accepted(const std::string& key, const std::uint64_t sequence)
    {
        auto& run = run_[key];
        run = (std::max)(run, sequence);
        if (settings_.store_if_higher) settings_.store_if_higher(key, run);
    }
}
