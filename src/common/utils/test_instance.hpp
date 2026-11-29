#pragma once

#include <Windows.h>
#include <shellapi.h>

#include <string>
#include <string_view>

namespace utils::test_instance
{
    struct options
    {
        bool requested{};
        std::string name;
        int debug_port{};
    };

    inline const options& current()
    {
        static const auto parsed = []
        {
            options result;
            bool portable{};
            std::wstring name, port;
            int count{};
            const auto args = CommandLineToArgvW(GetCommandLineW(), &count);
            for (int i = 1; args && i < count; ++i)
            {
                if (_wcsicmp(args[i], L"-portable") == 0) portable = true;
                else if (_wcsicmp(args[i], L"-test-instance") == 0)
                {
                    if (result.requested) name.clear();
                    else if (i + 1 < count) name = args[i + 1];
                    result.requested = true;
                }
                else if (_wcsicmp(args[i], L"--remote-debugging-port") == 0 && i + 1 < count)
                    port = args[i + 1];
            }
            if (args) LocalFree(args);
            if (!result.requested || !portable || name.empty() || name.size() > 48) return result;
            for (const auto c : name)
                if (!(c >= L'a' && c <= L'z') && !(c >= L'A' && c <= L'Z') &&
                    !(c >= L'0' && c <= L'9') && c != L'_' && c != L'-') return result;
            if (name.front() == L'-') return result;
            // Windows paths are case insensitive. Use the same namespace for the mutex.
            for (const auto c : name)
                result.name.push_back(static_cast<char>(c >= L'A' && c <= L'Z' ? c - L'A' + L'a' : c));
            if (!port.empty() && port.size() <= 5)
            {
                int number{};
                for (const auto c : port)
                {
                    if (c < L'0' || c > L'9') return result;
                    number = number * 10 + c - L'0';
                }
                if (number >= 1024 && number <= 65535) result.debug_port = number;
            }
            return result;
        }();
        return parsed;
    }

    inline bool active() { return !current().name.empty(); }
    inline std::string suffix() { return active() ? "-test-" + current().name : std::string{}; }

    // A suffix for the named objects of a process that is not a launcher at all: the native test run sets
    // one, so its locks never meet the ones a launcher on the same PC holds (a test holding the Show 23
    // activity lock refused that launcher's Play).
    inline std::string& process_object_suffix()
    {
        static std::string value;
        return value;
    }

    inline std::string object_name(std::string_view name)
    {
        return std::string(name) + (active() ? suffix() : process_object_suffix());
    }
}
