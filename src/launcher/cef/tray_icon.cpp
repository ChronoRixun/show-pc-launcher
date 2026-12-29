#include <std_include.hpp>
#include "tray_icon.hpp"
#include <brand.hpp>
#include <shobjidl.h>
#include <wrl/client.h>

namespace cef
{
    namespace
    {
        // Next to WM_DELAYEDDPICHANGE (WM_USER + 0x123).
        constexpr UINT icon_message = WM_USER + 0x124;
        constexpr UINT hide_message = WM_USER + 0x125;
        constexpr UINT icon_id = 1;

        UINT taskbar_created()
        {
            // Explorer broadcasts this after a restart; every icon has to be added again.
            static const auto message = RegisterWindowMessageW(L"TaskbarCreated");
            return message;
        }

        NOTIFYICONDATAW icon_data(HWND window)
        {
            NOTIFYICONDATAW data{};
            data.cbSize = sizeof(data);
            data.hWnd = window;
            data.uID = icon_id;
            return data;
        }
    }

    bool tray_icon::icon(HWND window, bool shown)
    {
        auto data = icon_data(window);
        if (!shown) return Shell_NotifyIconW(NIM_DELETE, &data) != FALSE;
        data.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
        data.uCallbackMessage = icon_message;
        data.hIcon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_ICON_1), IMAGE_ICON,
            GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
        lstrcpynW(data.szTip, L"" LAUNCHER_BRAND_NAME, ARRAYSIZE(data.szTip));
        const bool added = Shell_NotifyIconW(NIM_ADD, &data) != FALSE;
        if (data.hIcon) DestroyIcon(data.hIcon); // the shell keeps its own copy
        return added;
    }

    bool tray_icon::taskbar_button(HWND window, bool shown)
    {
        Microsoft::WRL::ComPtr<ITaskbarList> taskbar;
        if (FAILED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&taskbar))) ||
            FAILED(taskbar->HrInit())) return false;
        return SUCCEEDED(shown ? taskbar->AddTab(window) : taskbar->DeleteTab(window));
    }

    void tray_icon::minimized(HWND window) const
    {
        if (!shown_) PostMessageW(window, hide_message, 0, 0);
    }

    void tray_icon::hide(HWND window)
    {
        if (shown_ || !IsIconic(window) || GetPropA(window, brand::prop_closing)) return;
        install(window);
    }

    void tray_icon::install(HWND window)
    {
        shown_ = icon(window, true);
        if (!shown_)
        {
            taskbar_button(window, true);
            return;
        }
        // Only the button goes. The window stays minimized, not hidden: a second start looks for a visible window,
        // and the show-pc.exe outside the versions folder may be older than this launcher.
        if (!taskbar_button(window, false)) remove(window);
    }

    void tray_icon::restored(HWND window)
    {
        remove(window);
    }

    void tray_icon::remove(HWND window)
    {
        if (!shown_) return;
        shown_ = false;
        icon(window, false);
        taskbar_button(window, true);
    }

    bool tray_icon::handle(HWND window, UINT message, LPARAM l_param)
    {
        if (message == hide_message)
        {
            hide(window);
            return true;
        }
        if (message == icon_message)
        {
            if (l_param == WM_LBUTTONUP || l_param == WM_RBUTTONUP)
            {
                ShowWindow(window, SW_RESTORE); // WM_SIZE then removes the icon
                SetForegroundWindow(window);
            }
            return true;
        }
        if (message == taskbar_created() && shown_)
        {
            // A DPI change can broadcast this while the old icon is still present.
            icon(window, false);
            install(window);
        }
        return false;
    }
}
