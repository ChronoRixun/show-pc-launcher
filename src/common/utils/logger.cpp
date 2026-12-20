#include "logger.hpp"
#include <brand.hpp>
#include "flags.hpp"
#include "nt.hpp"
#include "test_instance.hpp"

#include <fstream>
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
            static bool started{};

            // A failed open is retried on the next line. After any successful open, even the
            // main process must append when recovering from a failed write or flush.
            if (!log_file_stream.is_open())
            {
                // Only the launcher's own process may start a new log file. The browser's child
                // processes are the same executable (see is_subprocess in launcher/main.cpp), and a
                // truncating open in one of them would erase the lines the launcher already wrote.
                const bool truncate = !started && !flags::has_flag("-" LAUNCHER_BRAND_SUBPROCESS_SWITCH);
                log_file_stream.clear();
                log_file_stream.open(brand::log_file, std::ios_base::out |
                    (truncate ? std::ios_base::trunc : std::ios_base::app));
                if (log_file_stream.is_open()) started = true;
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
