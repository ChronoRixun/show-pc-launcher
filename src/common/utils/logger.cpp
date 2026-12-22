#include "logger.hpp"
#include <brand.hpp>
#include "flags.hpp"
#include "nt.hpp"
#include "test_instance.hpp"

#include <fstream>
#include <filesystem>
#include <mutex>
#include <string>

namespace utils::logger
{
    namespace
    {
        std::mutex logger_mutex;

        std::ofstream& get_stream()
        {
            static std::ofstream log_file_stream;
            static bool rotation_attempted{};

            // Rotate once. If the old file is locked, append to it and retain its contents.
            if (!log_file_stream.is_open())
            {
                if (!rotation_attempted && !flags::has_flag("-" LAUNCHER_BRAND_SUBPROCESS_SWITCH))
                {
                    rotation_attempted = true;
                    std::error_code ignored;
                    std::filesystem::rename(brand::log_file, brand::previous_log_file, ignored);
                }
                log_file_stream.clear();
                log_file_stream.open(brand::log_file, std::ios_base::app);
            }

            return log_file_stream;
        }

        void write_to_log(const std::string& line, const std::string& console_line)
        {
            std::unique_lock _(logger_mutex);

            std::fputs(console_line.data(), stdout);
            std::fputc('\n', stdout);
            std::fflush(stdout);

            try
            {
                // Retry this line once. Leave a persistently failing stream closed so a later
                // line can recover without delaying the caller or repeating console output.
                for (int attempt = 0; attempt < 2; ++attempt)
                {
                    auto& stream = get_stream();
                    if (!stream.is_open()) break;
                    stream << line << std::endl;
                    if (stream) break;
                    stream.close();
                }
            }
            catch (const std::exception&)
            {
                if (!test_instance::active())
                    MessageBoxA(nullptr, "Failed to write to the log file.\nSomething is seriously wrong.",
                        nullptr, MB_ICONERROR);
            }
        }
    }

#ifdef _DEBUG
    void log_format(const std::source_location& location, const std::string_view& fmt, std::format_args&& args)
#else
    void log_format(const std::string_view& fmt, std::format_args&& args)
#endif
    {
        const auto message = std::vformat(fmt, args);

#ifdef _DEBUG
        const auto line = std::format("Debug: {}::{}\n    {}", location.file_name(), location.function_name(), message);
#else
        const auto& line = message;
#endif

        write_to_log(line, message);
    }
}
