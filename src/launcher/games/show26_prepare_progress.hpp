#pragma once

#include "show23/input_paths.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

// How far the package's Prepare is. It says so in its output, one line at a time:
//   prepare: progress <percent> <step> [<done>/<total>]
// Older packages print no such line, and every other line is left alone.
namespace show26
{
    struct prepare_position
    {
        unsigned percent{};
        unsigned step{}; // 1 to 4: checking, copying, getting the game ready, final check
        bool operator==(const prepare_position&) const = default;
    };

    std::optional<prepare_position> parse_prepare_line(std::string_view line);

    class prepare_progress
    {
    public:
        // The output in pieces of any size. A line counts once its end is there.
        void append(std::string_view bytes);
        // Only this makes 100: Prepare's program has ended without an error.
        void succeeded();
        // Never goes back. Empty until a line said something, so an older package gets no number.
        const std::optional<prepare_position>& position() const { return position_; }

    private:
        std::string line_;
        bool skipping_{};
        std::optional<prepare_position> position_;
    };

    // Reads what was added to Prepare's log since the last look, a limited amount each time.
    class prepare_log
    {
    public:
        static constexpr std::size_t poll_limit = 128 * 1024;

        explicit prepare_log(std::filesystem::path file) : file_(std::move(file)) {}
        void poll();
        void succeeded() { progress_.succeeded(); }
        const std::optional<prepare_position>& position() const { return progress_.position(); }

    private:
        std::filesystem::path file_;
        show23::input_paths::handle reader_;
        prepare_progress progress_;
    };
}
