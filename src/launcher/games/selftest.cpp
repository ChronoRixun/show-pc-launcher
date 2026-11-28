#include "std_include.hpp"
#include "selftest.hpp"
#include "show23/fingerprint.hpp"
#include "show23/setup.hpp"
#include "migration/import.hpp"
#include "updater/launcher_update.hpp"

#include <shellapi.h>
#include <utils/finally.hpp>
#include <utils/io.hpp>

namespace games
{
    namespace
    {
        bool write(const DWORD descriptor, const std::string_view text)
        {
            auto stream = GetStdHandle(descriptor);
            if (!stream || stream == INVALID_HANDLE_VALUE)
            {
                AttachConsole(ATTACH_PARENT_PROCESS);
                stream = GetStdHandle(descriptor);
            }
            const auto size = static_cast<DWORD>(text.size());
            DWORD written{};
            return WriteFile(stream, text.data(), size, &written, nullptr) && written == size;
        }

        int fingerprint(const std::filesystem::path& install, const std::filesystem::path& report)
        {
            const auto result = ::show23::fingerprint::compute_leased(install);
            auto json = ::show23::fingerprint::to_json(result);
            json.insert(1, R"("selftest":"fingerprint",)");
            if (!report.empty() && !utils::io::write_file(report, json)) return 1;
            return write(STD_OUTPUT_HANDLE, json) && result.problem.empty() ? 0 : 1;
        }

        // What "Import from show23-pc" would do with this folder, without writing anything.
        int migration(const std::filesystem::path& picked, const std::filesystem::path& report)
        {
            const auto root = ::migration::data_root(picked);
            ::migration::options how;
            how.launcher_version = launcher_update::running_version();
            how.dry_run = true;
            auto result = root ? ::migration::run(*root, {}, how) : ::migration::report{};
            if (!root)
            {
                result.dry_run = true;
                result.source = picked;
                result.problem = "source";
            }
            auto json = ::migration::to_json(result);
            json.insert(1, R"("selftest":"migration",)");
            if (!report.empty() && !utils::io::write_file(report, json)) return 1;
            return write(STD_OUTPUT_HANDLE, json) && result.problem.empty() ? 0 : 1;
        }
    }

    int run_selftest()
    {
        int count{};
        const auto args = CommandLineToArgvW(GetCommandLineW(), &count);
        if (!args) return 2;
        const auto release = utils::finally([&] { LocalFree(args); });
        for (int i = 1; i + 2 < count; ++i)
        {
            if (_wcsicmp(args[i], L"-selftest") != 0) continue;
            const std::wstring_view mode = args[i + 1];
            if ((mode != L"fingerprint" && mode != L"migration") || !*args[i + 2]) break;
            try
            {
                const auto install = std::filesystem::absolute(args[i + 2]).lexically_normal();
                std::filesystem::path report;
                if (i + 3 < count && args[i + 3][0] != L'-') report = std::filesystem::absolute(args[i + 3]);
                if (::show23::is_local_path(install))
                    return mode == L"migration" ? migration(install, report) : fingerprint(install, report);
            }
            catch (const std::exception& error)
            {
                write(STD_ERROR_HANDLE, std::string(error.what()) + '\n');
                return 1;
            }
            break;
        }
        write(STD_ERROR_HANDLE, "Usage: -selftest fingerprint <local install folder> [<report.json>]\n");
        return 2;
    }
}
