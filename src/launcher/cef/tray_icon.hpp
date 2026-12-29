#pragma once

#include <Windows.h>
#include <shellapi.h>

namespace cef
{
    // Gives a minimized launcher window an icon in the notification area instead of its taskbar button.
    // Every call comes from the window's own thread.
    class tray_icon
    {
    public:
        virtual ~tray_icon() = default;

        // The window was minimized. The icon follows once Windows has finished minimizing it.
        void minimized(HWND window) const;
        // The window was shown again, by the icon, a second start or the end of a game.
        void restored(HWND window);
        void remove(HWND window);
        // True when the message was for the icon.
        bool handle(HWND window, UINT message, LPARAM l_param);

    protected:
        // Windows' part, on its own so that a test can stand in for the taskbar.
        virtual bool icon(HWND window, bool shown);
        virtual bool taskbar_button(HWND window, bool shown);

    private:
        void hide(HWND window);
        void install(HWND window);

        bool shown_{};
    };
}
