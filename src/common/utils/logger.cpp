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

            // A failed open is retried on the next line: a security scanner can hold the fresh file (or
            // its folder) for a moment. Once the file is open, the mode is never used again, so a retry
            // cannot truncate lines this run has already written.
            if (!started)
            {
                // Only the launcher's own process may start a new log file. The browser's child
                // processes are the same executable (see is_subprocess in launcher/main.cpp), and a
                // truncating open in one of them would erase the lines the launcher already wrote.
                const bool main_process = !flags::has_flag("-" LAUNCHER_BRAND_SUBPROCESS_SWITCH);
                log_file_stream.clear();
                log_file_stream.open(brand::log_file, std::ios_base::out |
                    (main_process ? std::ios_base::trunc : std::ios_base::app));
                started = log_file_stream.is_open();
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
                auto& log_file_stream = get_stream();

                if (log_file_stream.is_open())
                {
                    log_file_stream << line << std::endl;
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
