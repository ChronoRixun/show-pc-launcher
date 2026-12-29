#include "test.hpp"
#include "cef/tray_icon.hpp"

namespace
{
    // The real class and a real window; only the taskbar and its notification area are stand-ins.
    class stand_in final : public cef::tray_icon
    {
    public:
        bool has_icon{}, has_button{true}, icons_work{true}, delete_works{true};

    private:
        bool icon(HWND, bool shown) override
        {
            if (shown && has_icon) return false;
            has_icon = shown && icons_work;
            return !shown || icons_work;
        }

        bool taskbar_button(HWND, bool shown) override
        {
            if (!shown && !delete_works) return false;
            has_button = shown;
            return true;
        }
    };

    struct test_window
    {
        HWND handle = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"", WS_POPUP | WS_MINIMIZEBOX,
            -30000, -30000, 10, 10, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);

        ~test_window() { DestroyWindow(handle); }

        void minimize(cef::tray_icon& tray) const
        {
            ShowWindow(handle, SW_SHOWNOACTIVATE);
            ShowWindow(handle, SW_SHOWMINNOACTIVE);
            tray.minimized(handle);
            MSG message;
            while (PeekMessageW(&message, handle, WM_USER, 0x7FFF, PM_REMOVE))
                tray.handle(handle, message.message, message.lParam);
        }
    };
}

TEST(tray_icon_replaces_the_button_and_a_second_start_still_finds_the_window)
{
    stand_in tray;
    const test_window window;
    window.minimize(tray);
    CHECK(tray.has_icon);
    CHECK(!tray.has_button);
    // What every show-pc.exe looks for, also one that is older than the tray icon.
    CHECK(IsWindowVisible(window.handle));
    CHECK(IsIconic(window.handle));

    ShowWindow(window.handle, SW_SHOWNOACTIVATE);
    tray.restored(window.handle);
    CHECK(!tray.has_icon);
    CHECK(tray.has_button);
}

TEST(tray_icon_that_windows_refuses_leaves_the_taskbar_button)
{
    stand_in tray;
    tray.icons_work = false;
    const test_window window;
    window.minimize(tray);
    CHECK(!tray.has_icon);
    CHECK(tray.has_button);
}

TEST(tray_icon_survives_a_new_taskbar_or_gives_the_button_back)
{
    const auto taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    stand_in tray;
    const test_window window;
    window.minimize(tray);
    tray.has_icon = false;
    tray.has_button = true;
    tray.handle(window.handle, taskbar_created, 0);
    CHECK(tray.has_icon);
    CHECK(!tray.has_button);

    tray.handle(window.handle, taskbar_created, 0);
    CHECK(tray.has_icon);
    CHECK(!tray.has_button);
    tray.icons_work = false;
    tray.handle(window.handle, taskbar_created, 0);
    tray.handle(window.handle, taskbar_created, 0);
    CHECK(!tray.has_icon);
    CHECK(tray.has_button);
}

TEST(tray_icon_restores_missing_button_when_delete_tab_fails)
{
    stand_in tray;
    const test_window window;
    window.minimize(tray);
    CHECK(!tray.has_button);
    tray.delete_works = false;
    const auto message = RegisterWindowMessageW(L"TaskbarCreated");
    for (int i = 0; i < 2; ++i)
    {
        tray.handle(window.handle, message, 0);
        CHECK(!tray.has_icon);
        CHECK(tray.has_button);
    }
}
