#include "std_include.hpp"
#include "support_commands.hpp"
#include "cef/cef_ui.hpp"

#include "support/diagnostics.hpp"
#include <brand.hpp>
#include <shellapi.h>
#include <utils/flags.hpp>
#include <utils/test_instance.hpp>

namespace commands::support_commands
{
    namespace
    {
        void set_success(rapidjson::Document& response, const bool success)
        {
            response.SetObject();
            response.AddMember("success", success, response.GetAllocator());
        }
    }

    void register_commands(cef::cef_ui& cef_ui, command_context&)
    {
        support::remember_display();

        cef_ui.add_command("open-community", [](const auto&, rapidjson::Document& response)
        {
            if (utils::flags::has_flag("offline"))
            {
                response.SetBool(false);
                return;
            }
            const auto opened = ShellExecuteW(nullptr, L"open", brand::community_url, nullptr, nullptr, SW_SHOWNORMAL);
            response.SetBool(reinterpret_cast<INT_PTR>(opened) > 32);
        });

        // Support > Copy diagnostics: local facts only, redacted (support/diagnostics.hpp).
        cef_ui.add_command("get-support-diagnostics", [](const rapidjson::Value&, rapidjson::Document& response)
        {
            support::write_diagnostics(response);
        });

        // { text } -> { success }: plain text for the clipboard (the diagnostics report), at most 64 KiB.
        cef_ui.add_command("copy-to-clipboard", [&cef_ui](const rapidjson::Value& value, rapidjson::Document& response)
        {
            const bool valid = value.IsObject() && value.HasMember("text") && value["text"].IsString() && value["text"].GetStringLength() <= 65536;
            set_success(response, valid && !utils::test_instance::active() &&
                support::copy_text(std::string(value["text"].GetString(), value["text"].GetStringLength()), cef_ui.get_window()));
        });
    }
}
