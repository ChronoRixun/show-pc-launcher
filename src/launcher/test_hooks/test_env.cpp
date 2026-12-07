#include "std_include.hpp"
#include <Windows.h>
#include <shellapi.h>

#include "test_env.hpp"

#ifdef LAUNCHER_BUILD_TEST_HOOKS
#include "show23/input_paths.hpp"

#include <utils/finally.hpp>
#include <utils/string.hpp>

#include <stdexcept>

namespace test_hooks
{
    const char marker[] = "LAUNCHER_TEST_HOOKS_BUILD";

    namespace
    {
        std::vector<show23::environment_entry>& accepted()
        {
            static std::vector<show23::environment_entry> value;
            return value;
        }

        std::vector<show23::environment_entry>& accepted_server()
        {
            static std::vector<show23::environment_entry> value;
            return value;
        }

        std::string& accepted_names()
        {
            static std::string value;
            return value;
        }

        bool valid_utf8(const std::string_view text)
        {
            return text.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                static_cast<int>(text.size()), nullptr, 0) > 0;
        }

        [[noreturn]] void refuse(const std::string& reason)
        {
            throw std::runtime_error("--test-env refused: " + reason);
        }
    }

    parsed parse(std::string_view text)
    {
        parsed result;
        const auto fail = [&](std::size_t line, const std::string& reason)
        {
            result.entries.clear();
            result.error = line ? std::format("line {}: {}", line, reason) : reason;
            return result;
        };
        if (text.size() > maximum_file) return fail(0, "the file is larger than 4 KiB");
        if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
        if (!valid_utf8(text)) return fail(0, "the file is not UTF-8 text");
        std::size_t number{};
        while (!text.empty())
        {
            ++number;
            const auto end = text.find('\n');
            auto line = text.substr(0, end);
            text.remove_prefix(end == text.npos ? text.size() : end + 1);
            if (line.ends_with('\r')) line.remove_suffix(1);
            if (line.empty()) continue;
            const auto equals = line.find('=');
            if (equals == line.npos) return fail(number, "expected NAME=VALUE");
            const auto name = line.substr(0, equals);
            const auto value = line.substr(equals + 1);
            const auto server = name == server_innings;
            if (!server && std::ranges::find(engine_allowlist, name) == engine_allowlist.end())
                return fail(number, std::string(name.substr(0, 64)) + " is not an allowed engine variable");
            if (std::ranges::any_of(result.entries, [&](const auto& entry) { return entry.first == name; }))
                return fail(number, std::string(name) + " is set twice");
            if (value.empty() || value.size() > 1024)
                return fail(number, std::string(name) + " needs a value of 1 to 1024 bytes");
            if (std::ranges::any_of(value, [](const unsigned char ch) { return ch < 0x20 || ch == 0x7f; }))
                return fail(number, std::string(name) + " has a control character in its value");
            if (server && (value.size() != 1 || value.front() < '1' || value.front() > '9'))
                return fail(number, std::string(name) + " must be a whole number from 1 to 9");
            result.entries.emplace_back(std::string(name), std::string(value));
        }
        return result;
    }

    void load(const std::vector<std::wstring>& arguments, const bool test_instance)
    {
        accepted().clear();
        accepted_server().clear();
        accepted_names().clear();
        std::optional<std::wstring> requested;
        for (std::size_t i = 0; i < arguments.size(); ++i)
        {
            if (_wcsicmp(arguments[i].c_str(), L"--test-env") != 0) continue;
            if (requested) refuse("give --test-env once.");
            if (i + 1 >= arguments.size() || arguments[i + 1].empty() || arguments[i + 1].front() == L'-')
                refuse("give the file after --test-env.");
            requested = arguments[++i];
        }
        if (!requested) return;
        if (!test_instance) refuse("it works only when the launcher runs as -portable -test-instance <name>.");

        std::error_code error;
        const auto path = std::filesystem::absolute(*requested, error);
        if (error) refuse("the file name is not usable.");
        const auto file = show23::input_paths::inspect(path, false, true);
        if (file.error != show23::input_paths::path_error::none || !file.present || file.directory || file.pins.empty())
            refuse("the file is missing, not a regular file, or behind a link: " + utils::string::path_to_utf8(path));
        if (file.length > maximum_file) refuse("the file is larger than 4 KiB.");
        std::string text(static_cast<std::size_t>(file.length), '\0');
        if (!show23::input_paths::read_at(file.pins.back().get(), 0, text)) refuse("the file could not be read.");
        auto result = parse(text);
        if (!result.error.empty()) refuse(result.error + ".");

        for (const auto& [name, value] : result.entries)
        {
            (name == server_innings ? accepted_server() : accepted())
                .emplace_back(utils::string::convert(name), utils::string::convert(value));
            if (name == server_innings) continue; // listed separately: it goes to the server
            if (!accepted_names().empty()) accepted_names() += ", ";
            accepted_names() += name;
        }
    }

    void load(const bool test_instance)
    {
        int count{};
        const auto arguments = CommandLineToArgvW(GetCommandLineW(), &count);
        if (!arguments) refuse("the command line could not be read.");
        const auto release = utils::finally([&] { LocalFree(arguments); });
        std::vector<std::wstring> list;
        for (int i = 1; i < count; ++i) list.emplace_back(arguments[i]);
        load(list, test_instance);
    }

    const std::vector<show23::environment_entry>& engine_variables()
    {
        return accepted();
    }

    const std::vector<show23::environment_entry>& server_variables()
    {
        return accepted_server();
    }

    std::string names()
    {
        return accepted_names();
    }
}
#endif
