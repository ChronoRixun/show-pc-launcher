#include "std_include.hpp"
#include "test.hpp"

#include "updater/release_index.hpp"
#include "updater/seen_sequences.hpp"

#include <map>

namespace
{
    struct fake_settings
    {
        std::map<std::string, std::string> values;
        std::vector<std::string> notes;
        bool readable{true}, writable{true};

        release_index::seen_sequences::settings use()
        {
            return {
                [this](const std::string& key) -> std::optional<std::string>
                {
                    const auto found = values.find(key);
                    return !readable || found == values.end() ? std::nullopt : std::optional(found->second);
                },
                // As utils::properties::store_if_higher: it reads for itself, whatever load() said before.
                [this](const std::string& key, const std::uint64_t value)
                {
                    if (!writable) return;
                    const auto found = values.find(key);
                    std::uint64_t number{};
                    const bool known = found != values.end() && !found->second.empty() &&
                        found->second.find_first_not_of("0123456789") == std::string::npos && found->second.size() <= 16;
                    if (known) number = std::stoull(found->second);
                    if (!known || number > release_index::max_sequence || value > number) values[key] = std::to_string(value);
                },
                [this] { return readable; },
                [this](const std::string& line) { notes.push_back(line); },
            };
        }
    };
}

TEST(seen_sequences_keep_the_highest_number_of_each_list)
{
    fake_settings saved;
    release_index::seen_sequences seen(saved.use());
    CHECK(!seen.highest("a") && saved.notes.empty()); // nothing stored yet is normal
    seen.accepted("a", 6);
    seen.accepted("b", 0);
    CHECK(seen.highest("a") == 6u && seen.highest("b") == 0u && saved.values["a"] == "6" && saved.values["b"] == "0");
    seen.accepted("a", 5);
    CHECK(seen.highest("a") == 6u && saved.values["a"] == "6");
    seen.accepted("a", 7);
    release_index::seen_sequences next_run(saved.use());
    CHECK(next_run.highest("a") == 7u);
    saved.values["a"] = "9"; // another launcher window accepted a newer one
    CHECK(seen.highest("a") == 9u);
}

TEST(seen_sequences_count_this_run_when_the_settings_lose_their_number)
{
    fake_settings saved;
    release_index::seen_sequences seen(saved.use());
    seen.accepted("a", 6);
    for (const auto* lost : {"", "damaged", "-1", "6x", "99999999999999999"})
    {
        saved.values["a"] = lost;
        CHECK(seen.highest("a") == 6u);
    }
    saved.values.clear();
    CHECK(seen.highest("a") == 6u);
    seen.accepted("a", 6);
    CHECK(saved.values["a"] == "6"); // put back, never a lower one
}

TEST(seen_sequences_unreadable_settings_still_allow_a_list_and_say_so)
{
    fake_settings saved;
    saved.values["a"] = "6";
    saved.readable = saved.writable = false;
    release_index::seen_sequences seen(saved.use());
    CHECK(!seen.highest("a") && saved.notes.size() == 1 && saved.notes.front().find("can't be read") != std::string::npos);
    seen.accepted("a", 5);
    CHECK(seen.highest("a") == 5u && saved.notes.size() == 1);
    saved.readable = saved.writable = true; // the stored number counts again and isn't lowered
    CHECK(seen.highest("a") == 6u);
    seen.accepted("a", 6);
    CHECK(saved.values["a"] == "6");
}

TEST(seen_sequences_a_short_read_failure_never_lowers_the_stored_number)
{
    fake_settings saved;
    saved.values["a"] = "6";
    saved.readable = false; // busy for a moment, while writing works again right after
    release_index::seen_sequences seen(saved.use());
    CHECK(!seen.highest("a"));
    seen.accepted("a", 5);
    CHECK(saved.values["a"] == "6");
    seen.accepted("a", 7);
    CHECK(saved.values["a"] == "7");
}

TEST(seen_sequences_name_a_damaged_number_once_without_its_value)
{
    fake_settings saved;
    saved.values["a"] = "6x";
    release_index::seen_sequences seen(saved.use());
    CHECK(!seen.highest("a") && !seen.highest("a"));
    CHECK(saved.notes.size() == 1 && saved.notes.front().find("damaged") != std::string::npos);
    CHECK(saved.notes.front().find("6x") == std::string::npos);
    seen.accepted("a", 5);
    CHECK(saved.values["a"] == "5");

    // Only digits, but more than a list number can be: damaged as well, and replaced.
    for (const auto* text : {"9007199254740992", "99999999999999999"})
    {
        fake_settings large;
        large.values["a"] = text;
        release_index::seen_sequences numbers(large.use());
        CHECK(!numbers.highest("a") && large.notes.size() == 1);
        numbers.accepted("a", 5);
        CHECK(large.values["a"] == "5" && numbers.highest("a") == 5u);
    }
}
