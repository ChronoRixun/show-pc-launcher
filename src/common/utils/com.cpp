#include "com.hpp"
#include "nt.hpp"
#include "string.hpp"

#include <stdexcept>

#include <ShlObj.h>

#include "finally.hpp"


namespace utils::com
{
    namespace
    {
        [[maybe_unused]] class _
        {
        public:
            _()
            {
                if (FAILED(CoInitialize(nullptr)))
                {
                    throw std::runtime_error("Failed to initialize the component object model");
                }
            }

            ~_()
            {
                CoUninitialize();
            }
        } __;
    }

    namespace
    {
        std::vector<std::string> show_open_dialog(const std::string& title, const std::string& selected_folder,
                              const FILEOPENDIALOGOPTIONS extra_options, const std::vector<file_filter>& filters)
        {
            CComPtr<IFileOpenDialog> file_dialog{};
            if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&file_dialog))))
            {
                throw std::runtime_error("Failed to create co instance");
            }

            DWORD dw_options;
            if (FAILED(file_dialog->GetOptions(&dw_options)))
            {
                throw std::runtime_error("Failed to get options");
            }

            if (FAILED(file_dialog->SetOptions(dw_options | extra_options | FOS_NOCHANGEDIR)))
            {
                throw std::runtime_error("Failed to set options");
            }

            auto wide_title = string::convert(title);
            if (FAILED(file_dialog->SetTitle(wide_title.data())))
            {
                throw std::runtime_error("Failed to set title");
            }

            std::vector<std::wstring> wide_filters{};
            std::vector<COMDLG_FILTERSPEC> specs{};
            if (!filters.empty())
            {
                wide_filters.reserve(filters.size() * 2);
                for (const auto& filter : filters)
                {
                    wide_filters.push_back(string::convert(filter.name));
                    wide_filters.push_back(string::convert(filter.pattern));
                    specs.push_back({wide_filters[wide_filters.size() - 2].data(), wide_filters.back().data()});
                }

                if (FAILED(file_dialog->SetFileTypes(static_cast<UINT>(specs.size()), specs.data())))
                {
                    throw std::runtime_error("Failed to set file types");
                }
            }

            if (!selected_folder.empty())
            {
                file_dialog->ClearClientData();

                auto wide_selected_folder = string::convert(selected_folder);
                for (auto& chr : wide_selected_folder)
                {
                    if (chr == L'/')
                    {
                        chr = L'\\';
                    }
                }

                IShellItem* shell_item = nullptr;
                if (FAILED(SHCreateItemFromParsingName(wide_selected_folder.data(), NULL, IID_PPV_ARGS(&shell_item))))
                {
                    throw std::runtime_error("Failed to create item from parsing name");
                }

                if (FAILED(file_dialog->SetDefaultFolder(shell_item)))
                {
                    throw std::runtime_error("Failed to set default folder");
                }
            }

            const auto result = file_dialog->Show(nullptr);
            if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED))
            {
                return {};
            }

            if (FAILED(result))
            {
                throw std::runtime_error("Failed to show dialog");
            }

            const auto path_of = [](IShellItem* item)
            {
                PWSTR raw_path = nullptr;
                if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &raw_path)))
                    throw std::runtime_error("Failed to get path display name");
                const auto free = finally([&] { CoTaskMemFree(raw_path); });
                return string::convert(std::wstring(raw_path));
            };
            if (!(extra_options & FOS_ALLOWMULTISELECT))
            {
                CComPtr<IShellItem> item{};
                if (FAILED(file_dialog->GetResult(&item))) throw std::runtime_error("Failed to get result");
                return {path_of(item)};
            }
            CComPtr<IShellItemArray> items{};
            DWORD count{};
            if (FAILED(file_dialog->GetResults(&items)) || FAILED(items->GetCount(&count)))
                throw std::runtime_error("Failed to get results");
            std::vector<std::string> paths;
            for (DWORD index = 0; index < count; ++index)
            {
                CComPtr<IShellItem> item{};
                if (FAILED(items->GetItemAt(index, &item))) throw std::runtime_error("Failed to get result");
                paths.push_back(path_of(item));
            }
            return paths;
        }
    }

    bool select_folder(std::string& out_folder, const std::string& title, const std::string& selected_folder)
    {
        auto paths = show_open_dialog(title, selected_folder, FOS_PICKFOLDERS, {});
        if (paths.empty()) return false;
        out_folder = std::move(paths.front());
        return true;
    }

    bool select_file(std::string& out_file, const std::string& title, const std::vector<file_filter>& filters, const std::string& selected_folder)
    {
        auto paths = show_open_dialog(title, selected_folder, FOS_FILEMUSTEXIST | FOS_FORCEFILESYSTEM, filters);
        if (paths.empty()) return false;
        out_file = std::move(paths.front());
        return true;
    }

    std::vector<std::string> select_files(const std::string& title, const std::vector<file_filter>& filters)
    {
        return show_open_dialog(title, {}, FOS_FILEMUSTEXIST | FOS_FORCEFILESYSTEM | FOS_ALLOWMULTISELECT, filters);
    }

    std::string select_zip_destination(const std::string& title, const std::string& filter, const std::string& filename)
    {
        CComPtr<IFileSaveDialog> dialog;
        FILEOPENDIALOGOPTIONS options{};
        const auto wide_filter = string::convert(filter);
        const COMDLG_FILTERSPEC spec{wide_filter.c_str(), L"*.zip"};
        if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))) ||
            FAILED(dialog->GetOptions(&options)) ||
            FAILED(dialog->SetOptions((options | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR) & ~FOS_OVERWRITEPROMPT)) ||
            FAILED(dialog->SetFileTypes(1, &spec)) || FAILED(dialog->SetDefaultExtension(L"zip")) ||
            FAILED(dialog->SetTitle(string::convert(title).c_str())) ||
            FAILED(dialog->SetFileName(string::convert(filename).c_str())))
            throw std::runtime_error("Failed to create save dialog");

        const auto status = dialog->Show(nullptr);
        if (status == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return {};
        CComPtr<IShellItem> item;
        PWSTR path = nullptr;
        if (FAILED(status) || FAILED(dialog->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
            throw std::runtime_error("Failed to get save destination");
        const auto free = finally([&] { CoTaskMemFree(path); });
        return string::convert(std::wstring(path));
    }

    namespace
    {
        std::filesystem::path get_known_folder_path(const KNOWNFOLDERID& folder_id)
        {
            PWSTR path = nullptr;
            if (FAILED(SHGetKnownFolderPath(folder_id, 0, nullptr, &path)))
            {
                return {};
            }

            const auto _ = finally([&path]
            {
                CoTaskMemFree(path);
            });

            return std::filesystem::path(path);
        }
    }

    std::filesystem::path get_desktop_path()
    {
        return get_known_folder_path(FOLDERID_Desktop);
    }

    std::filesystem::path get_downloads_path()
    {
        return get_known_folder_path(FOLDERID_Downloads);
    }

    std::filesystem::path get_start_menu_programs_path()
    {
        return get_known_folder_path(FOLDERID_Programs);
    }

    std::filesystem::path read_shortcut_target(const std::filesystem::path& shortcut_path)
    {
        CComPtr<IShellLinkW> shell_link{};
        if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&shell_link))))
        {
            return {};
        }

        CComPtr<IPersistFile> persist_file{};
        if (FAILED(shell_link->QueryInterface(IID_PPV_ARGS(&persist_file))))
        {
            return {};
        }

        if (FAILED(persist_file->Load(shortcut_path.c_str(), STGM_READ)))
        {
            return {};
        }

        wchar_t target[MAX_PATH]{};
        // SLGP_RAWPATH: read the literal stored target, don't let link-tracking auto-resolve a moved exe
        if (FAILED(shell_link->GetPath(target, MAX_PATH, nullptr, SLGP_RAWPATH)))
        {
            return {};
        }

        return std::filesystem::path(target);
    }

    bool create_shortcut(
        const std::filesystem::path& target_path,
        const std::filesystem::path& shortcut_path,
        const std::string& description,
        const std::filesystem::path& working_directory)
    {
        CComPtr<IShellLinkW> shell_link{};
        if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&shell_link))))
        {
            return false;
        }

        if (FAILED(shell_link->SetPath(target_path.c_str()))) return false;
        shell_link->SetDescription(string::convert(description).data());

        if (!working_directory.empty())
        {
            shell_link->SetWorkingDirectory(working_directory.c_str());
        }
        else
        {
            shell_link->SetWorkingDirectory(target_path.parent_path().c_str());
        }

        CComPtr<IPersistFile> persist_file{};
        if (FAILED(shell_link->QueryInterface(IID_PPV_ARGS(&persist_file))))
        {
            return false;
        }

        if (FAILED(persist_file->Save(shortcut_path.c_str(), TRUE)))
        {
            return false;
        }

        return true;
    }
}
