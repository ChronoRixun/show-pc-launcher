#include "ui.hpp"
#include <brand.hpp>
#include "process.hpp"
#include <versions/update_fixture.hpp>
#include <utils/test_instance.hpp>

#include <commctrl.h>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <mutex>

#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace bootstrap
{
    void log(const versions::fs::path& root, const std::string_view line)
    {
        const auto file = root / "bootstrap.log";
        if (!versions::plain_path(file, true)) return;
        SYSTEMTIME now{};
        GetSystemTime(&now);
        const auto pad = [](unsigned n) { return (n < 10 ? "0" : "") + std::to_string(n); };
        const auto text = std::to_string(now.wYear) + "-" + pad(now.wMonth) + "-" + pad(now.wDay) + " " +
            pad(now.wHour) + ":" + pad(now.wMinute) + ":" + pad(now.wSecond) + "Z " + std::string(line) + "\r\n";
        std::error_code error;
        if (const auto size = versions::fs::file_size(file, error); !error && size + text.size() > 256 * 1024)
        {
            const auto rotated = root / "bootstrap.log.old";
            if (!versions::plain_path(rotated, true) ||
                !MoveFileExW(file.c_str(), rotated.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return;
        }
        const handle stream(CreateFileW(file.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ,
            nullptr, OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!stream) return;
        DWORD count{};
        WriteFile(stream.get(), text.data(), static_cast<DWORD>(text.size()), &count, nullptr);
    }

    answer dialog(const versions::fs::path& root, std::wstring title, std::wstring detail, std::string_view newest,
        bool can_wait, std::string_view previous, bool can_retry, bool release_page)
    {
        detail += L"\n\nYour games, saves and settings are not affected.\nSee bootstrap.log in the versions folder.";
        log(root, narrow(title + L" " + detail));
#ifdef LAUNCHER_UPDATE_FIXTURE
        if (versions::fixture::enabled(root.parent_path()))
        {
            const auto choice = versions::fixture::setting("LAUNCHER_FIXTURE_DIALOG");
            if (choice == "retry" && can_retry) return answer::retry;
            if (choice == "previous" && !previous.empty()) return answer::previous;
            return answer::close;
        }
#endif
        if (utils::test_instance::current().requested) return answer::close;
        constexpr int wait = 100, prior = 101, retry = 102, folder = 103, release = 104;
        const auto previous_label = L"Start " + widen(previous);
        std::vector<TASKDIALOG_BUTTON> buttons;
        if (can_wait) buttons.push_back({wait, L"Keep waiting"});
        if (!previous.empty()) buttons.push_back({prior, previous_label.c_str()});
        if (can_retry) buttons.push_back({retry, L"Try again"});
        buttons.push_back({folder, L"Open folder"});
        if (release_page) buttons.push_back({release, L"Launcher downloads"});
        TASKDIALOGCONFIG config{};
        config.cbSize = sizeof(config);
        config.hInstance = GetModuleHandleW(nullptr);
        config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION;
        config.dwCommonButtons = TDCBF_CLOSE_BUTTON;
        config.pszWindowTitle = L"" LAUNCHER_BRAND_ROOT;
        config.pszMainInstruction = title.c_str();
        config.pszContent = detail.c_str();
        config.pButtons = buttons.data();
        config.cButtons = static_cast<UINT>(buttons.size());
        config.nDefaultButton = can_wait ? wait : IDCLOSE;
        int selected{};
        if (FAILED(TaskDialogIndirect(&config, &selected, nullptr, nullptr)))
        {
            MessageBoxW(nullptr, detail.c_str(), title.c_str(), MB_OK | MB_ICONWARNING);
            return answer::close;
        }
        if (selected == folder)
            ShellExecuteW(nullptr, L"open", root.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        if (selected == release)
        {
            auto url = widen(brand::releases_url);
            if (versions::valid_version(newest)) url += L"/tag/v" + widen(newest);
            ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        if (selected == wait) return answer::wait;
        if (selected == prior) return answer::previous;
        if (selected == retry) return answer::retry;
        return answer::close;
    }

    namespace
    {
        struct file_check
        {
            const versions::fs::path& folder;
            versions::trial_snapshot& snapshot;
            bool interrupted;
            versions::verification result{{}, "version.txt"};
            handle worker{nullptr};
            std::atomic_bool cancelled{};
            std::mutex progress_mutex;
            versions::verification_progress progress;
            int shown_percent{-1};
            std::size_t shown_files{}, shown_total{};
        };

        DWORD WINAPI verify_files(void* context)
        {
            auto& task = *static_cast<file_check*>(context);
            try
            {
                task.result = versions::verify_trial(task.folder, task.snapshot, [&](const auto& progress) {
                    const std::lock_guard lock(task.progress_mutex);
                    task.progress = progress;
                    return !task.cancelled;
                });
            }
            catch (...) {}
            return 0;
        }

        constexpr wchar_t interrupted_message[] = L"The last start didn't finish. Checking files again.\n\n";

        HRESULT CALLBACK show_file_progress(HWND window, UINT event, WPARAM, LPARAM, LONG_PTR context)
        {
            auto& task = *reinterpret_cast<file_check*>(context);
            if (event == TDN_CREATED)
                SendMessageW(window, TDM_SET_PROGRESS_BAR_RANGE, 0, MAKELPARAM(0, 100));
            if (event == TDN_TIMER)
            {
                if (WaitForSingleObject(task.worker.get(), 0) == WAIT_OBJECT_0)
                {
                    SendMessageW(window, TDM_SET_PROGRESS_BAR_POS, task.result ? 100 : task.shown_percent, 0);
                    PostMessageW(window, TDM_CLICK_BUTTON, IDCANCEL, 0);
                    return S_OK;
                }
                if (task.cancelled) return S_OK;
                versions::verification_progress progress;
                {
                    const std::lock_guard lock(task.progress_mutex);
                    progress = task.progress;
                }
                if (!progress.total_files) return S_OK;
                const auto percent = progress.total_bytes
                    ? std::min(99, static_cast<int>(100 * progress.bytes / progress.total_bytes)) : 0;
                if (percent != task.shown_percent || progress.files != task.shown_files ||
                    progress.total_files != task.shown_total)
                {
                    task.shown_percent = percent;
                    task.shown_files = progress.files;
                    task.shown_total = progress.total_files;
                    const auto label = std::wstring(task.interrupted ? interrupted_message : L"") +
                        std::to_wstring(percent) + L"% · " + std::to_wstring(progress.files) +
                        L" of " + std::to_wstring(progress.total_files) + L" files checked";
                    SendMessageW(window, TDM_SET_PROGRESS_BAR_POS, percent, 0);
                    SendMessageW(window, TDM_SET_ELEMENT_TEXT, TDE_CONTENT, reinterpret_cast<LPARAM>(label.c_str()));
                }
            }
            if (event == TDN_BUTTON_CLICKED && WaitForSingleObject(task.worker.get(), 0) == WAIT_TIMEOUT)
            {
                task.cancelled = true;
                CancelSynchronousIo(task.worker.get());
                SendMessageW(window, TDM_ENABLE_BUTTON, IDCANCEL, FALSE);
                SendMessageW(window, TDM_SET_ELEMENT_TEXT, TDE_CONTENT, reinterpret_cast<LPARAM>(L"Cancelling file check…"));
                return S_FALSE;
            }
            return S_OK;
        }
    }

    versions::verification check_trial(const versions::fs::path& folder, versions::trial_snapshot& snapshot,
        bool quiet, bool interrupted)
    {
        if (quiet || utils::test_instance::active())
            return versions::verify_trial(folder, snapshot);
        file_check task{folder, snapshot, interrupted};
        task.worker.reset(CreateThread(nullptr, 0, verify_files, &task, 0, nullptr));
        if (!task.worker) return versions::verify_trial(folder, snapshot);
        const auto initial = std::wstring(interrupted ? interrupted_message : L"") + L"Reading the file list…";
        TASKDIALOGCONFIG config{};
        config.cbSize = sizeof(config);
        config.dwFlags = TDF_SHOW_PROGRESS_BAR | TDF_CALLBACK_TIMER;
        config.dwCommonButtons = TDCBF_CANCEL_BUTTON;
        config.pszWindowTitle = L"" LAUNCHER_BRAND_ROOT;
        config.pszMainInstruction = L"Checking files…";
        config.pszContent = initial.c_str();
        config.lpCallbackData = reinterpret_cast<LONG_PTR>(&task);
        config.pfCallback = show_file_progress;
        TaskDialogIndirect(&config, nullptr, nullptr, nullptr);
        WaitForSingleObject(task.worker.get(), INFINITE);
        if (task.cancelled) throw file_check_cancelled{};
        return task.result;
    }

    bool print_folder(std::string_view folder)
    {
        auto output = GetStdHandle(STD_OUTPUT_HANDLE);
        if (!output || output == INVALID_HANDLE_VALUE)
        {
            if (!AttachConsole(ATTACH_PARENT_PROCESS)) return false;
            output = GetStdHandle(STD_OUTPUT_HANDLE);
        }
        const auto line = std::string(folder) + "\r\n";
        DWORD count{};
        return WriteFile(output, line.data(), static_cast<DWORD>(line.size()), &count, nullptr) && count == line.size();
    }
}
