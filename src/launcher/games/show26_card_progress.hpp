#pragma once

#include "show23/card_import.hpp"

namespace show26
{
    struct card_import_stamp
    {
        unsigned cards{};
        std::string finished;
        std::string fetched;
        std::optional<bool> changed;
    };

    struct card_content
    {
        bool catalogue{};
        std::uint64_t pictures{};
        std::optional<card_import_stamp> imported;
    };

    card_content read_card_content(const std::filesystem::path& package, const std::filesystem::path& run,
        const std::filesystem::path& record = {});
    card_content read_managed_card_content(const std::filesystem::path& install);
    std::filesystem::path managed_card_import_record(const std::filesystem::path& install);
    bool write_card_import(const std::filesystem::path& record, const card_content& previous,
        const card_content& current, std::chrono::sys_seconds finished =
            std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));

    enum class card_state { unknown, incomplete, complete };
    std::string_view card_state_name(card_state state);
    card_state read_card_state(const std::filesystem::path& record, std::string_view install);
    bool write_card_state(const std::filesystem::path& record, std::string_view install, card_state state);

    enum class card_check { new_cards, verify };
    inline constexpr std::size_t card_result_limit = 64 * 1024;
    // A null document means that the package did not give a valid answer.
    rapidjson::Document read_card_check(std::string_view line, unsigned exit_code, card_check check);
    bool card_check_can_repair(const rapidjson::Value& result);

    class card_download_progress
    {
    public:
        using clock = std::chrono::steady_clock;
        explicit card_download_progress(const std::filesystem::path& package, clock::time_point now = clock::now(),
                                        const std::filesystem::path& import_cache = {});
        void append(std::string_view bytes);
        void finish();
        void sample(clock::time_point now = clock::now());

        const show23::card_progress& contract() const { return contract_; }
        bool has_contract() const { return contract_.total || contract_.counted || contract_.done; }
        std::optional<std::uint64_t> pictures_saved() const { return has_contract() ? std::nullopt : saved_; }

    private:
        std::filesystem::path folder_;
        std::optional<std::uint64_t> baseline_, saved_;
        clock::time_point next_sample_;
        show23::card_progress_lines lines_;
        show23::card_progress contract_;
    };
}
