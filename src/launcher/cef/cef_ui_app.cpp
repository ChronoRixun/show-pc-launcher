#include <std_include.hpp>
#include <brand.hpp>

#include "cef/cef_ui_app.hpp"

#include <utils/flags.hpp>
#include <utils/test_instance.hpp>

namespace cef
{
    cef_ui_app::cef_ui_app() = default;

    void cef_ui_app::OnContextInitialized()
    {
        CEF_REQUIRE_UI_THREAD();
    }

    void cef_ui_app::OnBeforeChildProcessLaunch(CefRefPtr<CefCommandLine> command_line)
    {
        command_line->AppendSwitch(brand::subprocess_switch);

        // Propagate -portable so child processes resolve the same data dir.
        if (utils::flags::has_flag("portable"))
        {
            command_line->AppendArgument("-portable");
        }
        if (utils::test_instance::active())
        {
            command_line->AppendArgument("-test-instance");
            command_line->AppendArgument(utils::test_instance::current().name);
        }
    }

    void cef_ui_app::OnBeforeCommandLineProcessing(const CefString& /*process_type*/,
                                                   CefRefPtr<CefCommandLine> command_line)
    {
        if (!utils::test_instance::active() &&
            (command_line->HasSwitch("remote-debugging-port") || command_line->HasSwitch("remote-debugging-pipe")))
        {
            CefCommandLine::SwitchMap switches;
            CefCommandLine::ArgumentList arguments;
            command_line->GetSwitches(switches);
            command_line->GetArguments(arguments);
            switches.erase("remote-debugging-port");
            switches.erase("remote-debugging-pipe");
            command_line->Reset();
            for (const auto& [key, value] : switches) command_line->AppendSwitchWithValue(key, value);
            for (const auto& argument : arguments) command_line->AppendArgument(argument);
        }
        if (utils::test_instance::active())
        {
            command_line->AppendSwitchWithValue("remote-debugging-address", "127.0.0.1");
            // One process starts fastest (the updater checks time the window), but in it a Play started
            // from the page can end the launcher after some seconds; the feature checks opt out.
            bool separate{};
#ifdef LAUNCHER_UPDATE_FIXTURE
            char value[4]{};
            separate = GetEnvironmentVariableA("LAUNCHER_FIXTURE_MULTI_PROCESS", value, sizeof(value)) == 1 && value[0] == '1';
#endif
#ifdef LAUNCHER_BUILD_TEST_HOOKS
            // A rehearsal test instance plays real games from the page: keep the page in its own processes.
            separate = true;
#endif
            if (!separate)
            {
                command_line->AppendSwitch("single-process");
                // The launcher is built with /CETCOMPAT, so Windows checks its return addresses against a
                // shadow stack. V8's compiled code replaces return addresses (on-stack replacement of a busy
                // loop, deoptimization), which ends the process with a fail-fast. Chromium starts renderers
                // without the shadow stack, but in a single process the page runs in the launcher: keep V8
                // to its interpreter there.
                command_line->AppendSwitchWithValue("js-flags", "--jitless");
            }
            command_line->AppendSwitch("disable-gpu");
        }
        command_line->AppendSwitch("disable-background-networking");
        command_line->AppendSwitch("no-pings");
        command_line->AppendSwitchWithValue("host-resolver-rules", "MAP * ~NOTFOUND");
        command_line->AppendSwitch("in-process-gpu");
        command_line->AppendSwitchWithValue("default-encoding", "utf-8");
    }
}
