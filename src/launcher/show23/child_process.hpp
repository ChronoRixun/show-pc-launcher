#pragma once

#include "input_paths.hpp"

#include <string_view>
#include <utility>

namespace show23
{
    std::wstring quote_process_argument(std::wstring_view argument);
    using environment_entry = std::pair<std::wstring, std::wstring>;

    class child_process
    {
    public:
        // Filters apply to inherited variables before overrides, without changing the parent's environment.
        // ignored_prefix may hold several prefixes, separated by semicolons.
        bool start(const fs::path& executable, const fs::path& directory, std::span<const std::wstring> arguments,
                   HANDLE input, HANDLE output, bool console_hidden,
                   std::span<const environment_entry> overrides = {}, std::wstring_view ignored_prefix = {},
                   std::wstring_view ignored_name = {});
        // As start, with standard error on its own handle (both handles inheritable).
        bool start(const fs::path& executable, const fs::path& directory, std::span<const std::wstring> arguments,
                   HANDLE input, HANDLE output, HANDLE error, bool console_hidden,
                   std::span<const environment_entry> overrides = {}, std::wstring_view ignored_prefix = {},
                   std::wstring_view ignored_name = {});
        // As the first start, without every inherited variable that begins with one of `ignored_prefixes`.
        bool start_filtered(const fs::path& executable, const fs::path& directory, std::span<const std::wstring> arguments,
                            HANDLE input, HANDLE output, bool console_hidden, std::span<const environment_entry> overrides,
                            std::span<const std::wstring> ignored_prefixes);
        bool running() const;
        DWORD id() const;
        input_paths::handle open_job_process(DWORD pid) const;
        std::optional<DWORD> exit_code() const;
        bool stop() noexcept;

    private:
        bool launch(const fs::path& executable, const fs::path& directory, std::span<const std::wstring> arguments,
                    HANDLE input, HANDLE output, HANDLE error, bool console_hidden, std::wstring environment);
        input_paths::handle process_;
        input_paths::handle job_;
    };
}
