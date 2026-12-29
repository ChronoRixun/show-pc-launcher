#include <std_include.hpp>
#include "tray_icon.hpp"
#include <brand.hpp>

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

    bool tray_icon::add(HWND window)
    {
        auto data = icon_data(window);
        data.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
        data.uCallbackMessage = icon_message;
        data.hIcon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_ICON_1), IMAGE_ICON,
            GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
        lstrcpynW(data.szTip, L"" LAUNCHER_BRAND_NAME, ARRAYSIZE(data.szTip));
        const bool added = Shell_NotifyIconW(NIM_ADD, &data) != FALSE;
        if (data.hIcon) DestroyIcon(data.hIcon); // the shell keeps its own copy
        return added;
    }

    void tray_icon::minimized(HWND window) const
    {
        if (!shown_) PostMessageW(window, hide_message, 0, 0);
    }

    void tray_icon::hide(HWND window)
    {
        if (shown_ || !IsIconic(window) || GetPropA(window, brand::prop_closing)) return;
        // Without an icon there is no way back, so the window then stays in the taskbar.
        if (!add(window)) return;
        shown_ = true;
        SetPropA(window, brand::prop_in_tray, reinterpret_cast<HANDLE>(1));
        ShowWindow(window, SW_HIDE);
    }

    void tray_icon::restored(HWND window)
    {
        remove(window);
    }

    void tray_icon::remove(HWND window)
    {
        if (!shown_) return;
        shown_ = false;
        RemovePropA(window, brand::prop_in_tray);
        auto data = icon_data(window);
        Shell_NotifyIconW(NIM_DELETE, &data);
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
        if (message == taskbar_created() && shown_ && !add(window))
        {
            // The icon cannot come back: put the window back in the taskbar.
            remove(window);
            ShowWindow(window, SW_SHOWMINNOACTIVE);
        }
        return false;
    }
}
