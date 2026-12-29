#include <std_include.hpp>
#include <brand.hpp>
#include "versioned_start.hpp"

#include "cef/cef_ui.hpp"
#include "commands/commands.hpp"
#include "cef/cef_ui_handler.hpp"

#include <utils/nt.hpp>
#include <utils/properties.hpp>
#include <utils/property_keys.hpp>
#include <utils/test_instance.hpp>

#ifdef _WIN64
using number = double;
#else
using number = float;
#endif

namespace cef
{
    namespace
    {
        using window_enumerator = std::function<bool(HWND)>;
        constexpr UINT_PTR play_window_timer = 0x53485057;

        bool has_game_window(DWORD pid)
        {
            struct search { DWORD pid; bool found{}; } game{pid};
            EnumWindows([](HWND window, LPARAM data) -> BOOL
            {
                auto& game = *reinterpret_cast<search*>(data);
                DWORD owner{};
                GetWindowThreadProcessId(window, &owner);
                game.found = owner == game.pid && IsWindowVisible(window) && !GetWindow(window, GW_OWNER);
                return !game.found;
            }, reinterpret_cast<LPARAM>(&game));
            return game.found;
        }

        BOOL child_window_enumerator(const HWND window, const LPARAM data)
        {
            return (*reinterpret_cast<const window_enumerator*>(data))(window) ? TRUE : FALSE;
        }

        void enum_child_windows(const HWND window, const window_enumerator& callback)
        {
            EnumChildWindows(window, &child_window_enumerator, reinterpret_cast<LPARAM>(&callback));
        }

        number get_last_dpi_scale(const HWND window)
        {
            const auto result = GetPropA(window, brand::prop_dpi_scale);
            if (!result)
            {
                return static_cast<number>(1.0);
            }

            return *reinterpret_cast<const number*>(&result);
        }

        void store_dpi_scale(const HWND window, const number dpi_scale)
        {
            SetPropA(window, brand::prop_dpi_scale, *reinterpret_cast<const HANDLE*>(&dpi_scale));
        }

        number get_dpi_scale(const HWND window)
        {
            const utils::nt::library user32{"user32.dll"};
            const auto get_dpi = user32 ? user32.get_proc<UINT(WINAPI *)(HWND)>("GetDpiForWindow") : nullptr;

            if (!get_dpi)
            {
                return 1.0;
            }

            constexpr auto unaware_dpi = USER_DEFAULT_SCREEN_DPI * 1.0;
            const auto dpi = get_dpi(window);
            return static_cast<number>(dpi / unaware_dpi);
        }

        // Maps a screen point to a resize-border hit code, or HTNOWHERE if not on a border.
        // Needed because WM_NCCALCSIZE removes the native frame and CEF's child render window
        // covers the client area, so the OS can't hit-test the sizing border on its own.
        LRESULT hit_test_resize(const HWND root_window, const LPARAM l_param)
        {
            if (IsZoomed(root_window))
            {
                return HTNOWHERE;
            }

            RECT rect;
            GetWindowRect(root_window, &rect);

            const POINT point{static_cast<short>(LOWORD(l_param)), static_cast<short>(HIWORD(l_param))};
            const auto border = std::max(6, static_cast<int>(8 * get_dpi_scale(root_window)));

            const bool left = point.x >= rect.left && point.x < rect.left + border;
            const bool right = point.x < rect.right && point.x >= rect.right - border;
            const bool top = point.y >= rect.top && point.y < rect.top + border;
            const bool bottom = point.y < rect.bottom && point.y >= rect.bottom - border;

            if (top && left) return HTTOPLEFT;
            if (top && right) return HTTOPRIGHT;
            if (bottom && left) return HTBOTTOMLEFT;
            if (bottom && right) return HTBOTTOMRIGHT;
            if (left) return HTLEFT;
            if (right) return HTRIGHT;
            if (top) return HTTOP;
            if (bottom) return HTBOTTOM;
            return HTNOWHERE;
        }

        void apply_window_style(const HWND window)
        {
            const auto base = reinterpret_cast<HINSTANCE>(GetWindowLongPtrA(window, GWLP_HINSTANCE));

            const auto icon = LPARAM(LoadIconA(base, MAKEINTRESOURCEA(IDI_ICON_1)));
            PostMessageA(window, WM_SETICON, ICON_SMALL, icon);
            PostMessageA(window, WM_SETICON, ICON_BIG, icon);

            // Doesn't work in combination with rounded corners :(
            //static const MARGINS shadow{ 1,1,1,1 };
            //DwmExtendFrameIntoClientArea(window, &shadow);
            //SetWindowPos(window, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE);

            // This causes issues for now :(
            //const auto class_style = GetClassLongW(window, GCL_STYLE);
            //SetClassLongW(window, GCL_STYLE, class_style | CS_DROPSHADOW);

            //SetWindowLong(window, GWL_EXSTYLE, GetWindowLong(window, GWL_EXSTYLE) | WS_EX_LAYERED);

            PostMessageA(window, WM_DELAYEDDPICHANGE, 0, 0);
        }
    }

    cef_ui_handler::cef_ui_handler()
    {
        this->draggable_region_ = CreateRectRgn(0, 0, 0, 0);
    }

    cef_ui_handler::~cef_ui_handler()
    {
        DeleteObject(this->draggable_region_);
    }

    bool cef_ui_handler::OnBeforeBrowse(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, CefRefPtr<CefRequest> request,
                                           bool, bool)
    {
        return !frame || !frame->IsMain() || request->GetURL().ToString() != brand::ui_main_page;
    }

    CefRefPtr<CefResourceRequestHandler> cef_ui_handler::GetResourceRequestHandler(CefRefPtr<CefBrowser>,
        CefRefPtr<CefFrame>, CefRefPtr<CefRequest> request, bool, bool, const CefString&, bool& disable_default_handling)
    {
        disable_default_handling = !request->GetURL().ToString().starts_with(brand::ui_origin);
        return nullptr;
    }

    void cef_ui_handler::OnAfterCreated(CefRefPtr<CefBrowser> browser)
    {
        CEF_REQUIRE_UI_THREAD();
        this->browser_list.push_back(browser);

        const auto window = browser->GetHost()->GetWindowHandle();
        if (!window) return;
        this->setup_event_handler(window, true);
        apply_window_style(window);
    }

    void cef_ui_handler::OnBeforeClose(CefRefPtr<CefBrowser> browser)
    {
        CEF_REQUIRE_UI_THREAD();

        for (auto bit = this->browser_list.begin(); bit != this->browser_list.end(); ++bit)
        {
            if ((*bit)->IsSame(browser))
            {
                this->browser_list.erase(bit);
                break;
            }
        }

        if (this->browser_list.empty())
        {
            CefQuitMessageLoop();
        }
    }

    void cef_ui_handler::watch_game(HWND window, show23::input_paths::handle process)
    {
        if ((!IsWindowVisible(window) && !GetPropA(window, brand::prop_in_tray)) ||
            GetPropA(window, brand::prop_closing)) return;
        const auto pid = GetProcessId(process.get());
        if (!pid || WaitForSingleObject(process.get(), 0) != WAIT_TIMEOUT) return;
        if (watched_games_.empty() && !SetTimer(window, play_window_timer, 100, nullptr)) return;
        watched_games_.push_back({std::move(process), pid});
    }

    void cef_ui_handler::update_play_window(HWND window)
    {
        const bool test = utils::test_instance::active();
        std::erase_if(watched_games_, [](const auto& game)
        {
            return WaitForSingleObject(game.process.get(), 0) != WAIT_TIMEOUT;
        });
        if (watched_games_.empty()) KillTimer(window, play_window_timer);
        if (GetPropA(window, brand::prop_closing)) return;

        for (auto& game : watched_games_)
        {
            if (game.opened_window || !has_game_window(game.pid)) continue;
            game.opened_window = WaitForSingleObject(game.process.get(), 0) == WAIT_TIMEOUT;
            const bool enabled = utils::properties::load(property_keys::MINIMIZE_ON_PLAY) == "true";
            if (play_window_.should_minimize(enabled, game.opened_window, IsIconic(window) != FALSE))
            {
                // If the game already has focus, leave it there.
                ShowWindow(window, !test && GetForegroundWindow() == window ? SW_MINIMIZE : SW_SHOWMINNOACTIVE);
                play_window_.minimized(IsIconic(window) != FALSE);
            }
        }
        if (std::ranges::none_of(watched_games_, &watched_game::opened_window) &&
            play_window_.game_ended(IsIconic(window) != FALSE))
            ShowWindow(window, test ? SW_SHOWNOACTIVATE : SW_RESTORE);
    }

    bool cef_ui_handler::DoClose(CefRefPtr<CefBrowser> browser)
    {
        if (const auto window = browser->GetHost()->GetWindowHandle()) SetParent(window, nullptr);
        return false;
    }

    void cef_ui_handler::OnBeforeContextMenu(CefRefPtr<CefBrowser> /*browser*/, CefRefPtr<CefFrame> /*frame*/,
                                             CefRefPtr<CefContextMenuParams> params, CefRefPtr<CefMenuModel> model)
    {
        model->Clear();

        const auto type = params->GetTypeFlags();
        const auto edit = params->GetEditStateFlags();
        if (type & CM_TYPEFLAG_EDITABLE)
        {
            model->AddItem(MENU_ID_CUT, "Cut");
            model->SetEnabled(MENU_ID_CUT, (edit & CM_EDITFLAG_CAN_CUT) != 0);
            model->AddItem(MENU_ID_COPY, "Copy");
            model->SetEnabled(MENU_ID_COPY, (edit & CM_EDITFLAG_CAN_COPY) != 0);
            model->AddItem(MENU_ID_PASTE, "Paste");
            model->SetEnabled(MENU_ID_PASTE, (edit & CM_EDITFLAG_CAN_PASTE) != 0);
            model->AddSeparator();
            model->AddItem(MENU_ID_SELECT_ALL, "Select All");
            model->SetEnabled(MENU_ID_SELECT_ALL, (edit & CM_EDITFLAG_CAN_SELECT_ALL) != 0);
        }
        else if (type & CM_TYPEFLAG_SELECTION)
        {
            model->AddItem(MENU_ID_COPY, "Copy");
        }

#if DEBUG
        if (model->GetCount() > 0)
        {
            model->AddSeparator();
        }
        model->AddItem(MENU_ID_USER_FIRST + 1, "Inspect Element");
        model->AddSeparator();
        model->AddItem(MENU_ID_USER_FIRST + 2, "Reload");
#endif
    }

    bool cef_ui_handler::OnContextMenuCommand(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> /*frame*/,
                                              CefRefPtr<CefContextMenuParams> /*params*/, int command_id,
                                              CefContextMenuHandler::EventFlags /*event_flags*/)
    {
        switch (command_id)
        {
        case MENU_ID_USER_FIRST + 1: // Inspect Element
            {
                CefWindowInfo window_info;
                window_info.SetAsPopup(browser->GetHost()->GetWindowHandle(), "Developer Tools");

                CefBrowserSettings browser_settings;
                browser->GetHost()->ShowDevTools(window_info, nullptr, browser_settings, CefPoint());
                return true;
            }
        case MENU_ID_USER_FIRST + 2: // Reload
            browser->Reload();
            return true;
        default:
            return false;
        }
    }

    void cef_ui_handler::OnContextMenuDismissed(CefRefPtr<CefBrowser> /*browser*/, CefRefPtr<CefFrame> /*frame*/)
    {
    }

    bool cef_ui_handler::RunContextMenu(CefRefPtr<CefBrowser> /*browser*/, CefRefPtr<CefFrame> /*frame*/,
                                        CefRefPtr<CefContextMenuParams> /*params*/, CefRefPtr<CefMenuModel> /*model*/,
                                        CefRefPtr<CefRunContextMenuCallback> /*callback*/)
    {
        return false;
    }

    void cef_ui_handler::OnDraggableRegionsChanged(CefRefPtr<CefBrowser> browser, [[maybe_unused]] CefRefPtr<CefFrame> frame,
                                                   const std::vector<CefDraggableRegion>& regions)
    {
        const auto window = browser->GetHost()->GetWindowHandle();
        if (!window) return;

        this->draggable_regions_ = regions;
        this->update_drag_regions(window);
        this->setup_event_handler(window, true);
    }

    bool cef_ui_handler::is_closed(CefRefPtr<CefBrowser> browser)
    {
        for (const auto& browser_entry : this->browser_list)
        {
            if (browser_entry == browser)
            {
                return false;
            }
        }

        return true;
    }

    void cef_ui_handler::update_drag_regions(const HWND window) const
    {
        SetRectRgn(this->draggable_region_, 0, 0, 0, 0);

        for (auto& region : this->draggable_regions_)
        {
            RECT rect
            {
                region.bounds.x, region.bounds.y,
                region.bounds.x + region.bounds.width,
                region.bounds.y + region.bounds.height
            };

            const auto dpi_scale = get_dpi_scale(window);
            rect.left = static_cast<LONG>(rect.left * dpi_scale);
            rect.top = static_cast<LONG>(rect.top * dpi_scale);
            rect.right = static_cast<LONG>(rect.right * dpi_scale);
            rect.bottom = static_cast<LONG>(rect.bottom * dpi_scale);

            const auto sub_region = CreateRectRgn(rect.left, rect.top, rect.right, rect.bottom);

            CombineRgn(this->draggable_region_, this->draggable_region_, sub_region,
                       region.draggable ? RGN_OR : RGN_DIFF);
            DeleteObject(sub_region);
        }
    }

    void cef_ui_handler::apply_window_region(const HWND window) const
    {
        // Rounded corners look wrong on a maximized window and leave gaps at the screen corners.
        if (utils::nt::is_wine_environment() || IsZoomed(window))
        {
            SetWindowRgn(window, nullptr, TRUE);
            return;
        }

        RECT rect;
        GetWindowRect(window, &rect);
        const auto round_rect = CreateRoundRectRgn(0, 0, rect.right - rect.left, rect.bottom - rect.top, 15, 15);
        SetWindowRgn(window, round_rect, TRUE);
        DeleteObject(round_rect);
    }

    void cef_ui_handler::save_window_placement(const HWND window) const
    {
        if (!versioned_start::unlocked()) return;
        // Once closing, ignore saves: teardown un-maximizes the window (WM_SIZE/SIZE_RESTORED),
        // which would otherwise clobber the maximized flag we saved when the user maximized.
        if (GetPropA(window, brand::prop_closing))
        {
            return;
        }

        WINDOWPLACEMENT placement{sizeof(placement)};
        if (!GetWindowPlacement(window, &placement))
        {
            return;
        }

        const bool maximized = placement.showCmd == SW_SHOWMAXIMIZED || IsZoomed(window);

        RECT rect;
        if (maximized)
        {
            rect = placement.rcNormalPosition; // restore size/pos to use when un-maximized
        }
        else
        {
            GetWindowRect(window, &rect);
        }

        utils::properties::store_many({
            {"launcher-window-x", std::to_string(rect.left)},
            {"launcher-window-y", std::to_string(rect.top)},
            {"launcher-window-w", std::to_string(rect.right - rect.left)},
            {"launcher-window-h", std::to_string(rect.bottom - rect.top)},
            {"launcher-window-maximized", maximized ? "1" : "0"},
        });
    }

    void cef_ui_handler::push_maximize_state(const HWND window, const bool maximized) const
    {
        for (const auto& browser : this->browser_list)
        {
            if (browser->GetHost()->GetWindowHandle() != window)
            {
                continue;
            }

            auto frame = browser->GetMainFrame();
            if (frame)
            {
                const std::string code = "if (typeof window.__setMaximized === 'function') { window.__setMaximized("
                    + std::string(maximized ? "true" : "false") + "); }";
                frame->ExecuteJavaScript(code, frame->GetURL(), 0);
            }
            return;
        }
    }

    void cef_ui_handler::setup_event_handler(const HWND window, const bool setup_children, HWND root_window)
    {
        root_window = root_window ? root_window : window;

        const auto target_handler = reinterpret_cast<LONG_PTR>(&cef_ui_handler::static_event_handler);
        const auto proc_handler = GetWindowLongPtrW(window, GWLP_WNDPROC);

        if (proc_handler != target_handler)
        {
            SetPropA(window, brand::prop_root_window, root_window);
            SetPropA(window, brand::prop_ui_handler, this);
            SetPropA(window, brand::prop_proc_handler, reinterpret_cast<HANDLE>(proc_handler));

            SetWindowLongPtrW(window, GWLP_WNDPROC, target_handler);
        }

        if (setup_children)
        {
            enum_child_windows(window, [this, root_window](const HWND child)
            {
                this->setup_event_handler(child, false, root_window);
                return true;
            });
        }
    }

    LRESULT cef_ui_handler::event_handler(const HWND window, const UINT message, const WPARAM w_param,
                                          const LPARAM l_param)
    {
        const auto root_window = GetPropA(window, brand::prop_root_window);
        const auto handler = GetPropA(window, brand::prop_proc_handler);
        if (!handler)
        {
            return DefWindowProcW(window, message, w_param, l_param);
        }

        if (message == WM_NCHITTEST)
        {
            const auto hit = hit_test_resize(static_cast<HWND>(root_window), l_param);
            if (hit != HTNOWHERE)
            {
                // The root reports the resize code; children pass the hit through to the root.
                return window == root_window ? hit : HTTRANSPARENT;
            }
        }

        if (message == WM_LBUTTONDOWN)
        {
            const POINTS points = MAKEPOINTS(l_param);
            const POINT point = {points.x, points.y};
            if (PtInRegion(this->draggable_region_, point.x, point.y))
            {
                ReleaseCapture();
                PostMessageA(static_cast<HWND>(root_window), WM_NCLBUTTONDOWN, HTCAPTION, 0);
                return 1;
            }
        }

        if (message == WM_NCCALCSIZE)
        {
            if (w_param == TRUE)
            {
                return 0;
            }
        }

        if (message == WM_GETMINMAXINFO && window == root_window)
        {
            auto* const info = reinterpret_cast<MINMAXINFO*>(l_param);

            const auto monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{sizeof(mi)};
            if (GetMonitorInfoW(monitor, &mi))
            {
                // Maximize to the work area only, so the taskbar stays visible and the frameless
                // window does not overhang the screen edges.
                info->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left;
                info->ptMaxPosition.y = mi.rcWork.top - mi.rcMonitor.top;
                info->ptMaxSize.x = mi.rcWork.right - mi.rcWork.left;
                info->ptMaxSize.y = mi.rcWork.bottom - mi.rcWork.top;

                const auto dpi_scale = get_dpi_scale(window);
                info->ptMinTrackSize.x = static_cast<LONG>(LAUNCHER_WINDOW_MIN_WIDTH * dpi_scale);
                info->ptMinTrackSize.y = static_cast<LONG>(LAUNCHER_WINDOW_MIN_HEIGHT * dpi_scale);
                info->ptMaxTrackSize.x = (std::max)(static_cast<LONG>(LAUNCHER_WINDOW_MAX_WIDTH), info->ptMaxSize.x);
                info->ptMaxTrackSize.y = (std::max)(static_cast<LONG>(LAUNCHER_WINDOW_MAX_HEIGHT), info->ptMaxSize.y);
            }
            return 0;
        }

        if (message == WM_DPICHANGED && window == root_window)
        {
            // Honor the size/position Windows suggests for the new DPI (e.g. moving between
            // monitors with different scaling) instead of forcing a fixed size.
            const auto* const suggested = reinterpret_cast<const RECT*>(l_param);
            if (suggested)
            {
                SetWindowPos(window, nullptr, suggested->left, suggested->top,
                             suggested->right - suggested->left, suggested->bottom - suggested->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
            PostMessageA(window, WM_DELAYEDDPICHANGE, 0, 0);
            return 0;
        }

        if (message == WM_TIMER && window == root_window && w_param == play_window_timer)
        {
            this->update_play_window(window);
            return 0;
        }

        if (window == root_window && tray_icon_.handle(window, message, l_param)) return 0;
        if (message == WM_DESTROY && window == root_window) tray_icon_.remove(window);

        if (message == WM_SIZE && window == root_window)
        {
            if (w_param == SIZE_MINIMIZED)
            {
                if (!utils::test_instance::active() &&
                    utils::properties::load(property_keys::MINIMIZE_TO_TRAY) == "true") tray_icon_.minimized(window);
            }
            else
            {
                tray_icon_.restored(window);
                play_window_.restored();
                PostMessageA(window, WM_DELAYEDDPICHANGE, 0, 0);
            }

            const bool maximized = w_param == SIZE_MAXIMIZED;
            const bool was_maximized = GetPropA(window, brand::prop_maximized) != nullptr;
            if (w_param != SIZE_MINIMIZED && maximized != was_maximized)
            {
                if (maximized)
                {
                    SetPropA(window, brand::prop_maximized, reinterpret_cast<HANDLE>(1));
                }
                else
                {
                    RemovePropA(window, brand::prop_maximized);
                }

                this->push_maximize_state(window, maximized);
                this->save_window_placement(window);
            }
        }

        if (message == WM_EXITSIZEMOVE && window == root_window)
        {
            this->save_window_placement(window);
        }

        if (message == WM_CLOSE && window == root_window)
        {
            if (!GetPropA(window, brand::prop_closing) && commands::active_close_work())
            {
                for (const auto& browser : browser_list)
                {
                    if (browser->GetHost()->GetWindowHandle() != window) continue;
                    const auto frame = browser->GetMainFrame();
                    if (frame) frame->ExecuteJavaScript("window.requestLauncherClose?.()", frame->GetURL(), 0);
                    break;
                }
                return 0;
            }
            commands::begin_shutdown();
            // Mark closing so the teardown resize doesn't overwrite the saved placement.
            SetPropA(window, brand::prop_closing, reinterpret_cast<HANDLE>(1));
        }

        if (message == WM_DELAYEDDPICHANGE && window == root_window)
        {
            this->apply_window_region(window);
            this->update_drag_regions(window);
            return TRUE;
        }

        const auto handler_func = static_cast<decltype(DefWindowProcW)*>(handler);
        return handler_func(window, message, w_param, l_param);
    }

    LRESULT CALLBACK cef_ui_handler::static_event_handler(const HWND window, const UINT message, const WPARAM w_param,
                                                          const LPARAM l_param)
    {
        const auto handler = GetPropA(window, brand::prop_ui_handler);
        if (!handler)
        {
            return DefWindowProcW(window, message, w_param, l_param);
        }

        return static_cast<cef_ui_handler*>(handler)->event_handler(window, message, w_param, l_param);
    }
}
