#pragma once

#include <Windows.h>
#include <shellapi.h>

namespace cef
{
    // Keeps a minimized launcher window in the notification area instead of the taskbar.
    // Every call comes from the window's own thread.
    class tray_icon
    {
    public:
        // The window was minimized. It is hidden once Windows has finished minimizing it.
        void minimized(HWND window) const;
        // The window was shown again, by the icon, a second start or the end of a game.
        void restored(HWND window);
        void remove(HWND window);
        // True when the message was for the icon.
        bool handle(HWND window, UINT message, LPARAM l_param);

    private:
        bool add(HWND window);
        void hide(HWND window);

        bool shown_{};
    };
}
