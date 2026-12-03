#include "std_include.hpp"
#include "show26_card_progress.hpp"
#include "show26.hpp"
#include "show23/input_paths.hpp"

namespace show26
{
    namespace
    {
        namespace paths = show23::input_paths;
        using namespace std::chrono_literals;

        bool picture_name(std::wstring_view name)
        {
            const auto dot = name.rfind(L'.');
            if (dot == name.npos) return false;
            const auto ext = name.substr(dot);
            constexpr std::wstring_view extensions[]{L".jpg", L".jpeg", L".png", L".webp", L".gif", L".avif"};
            return std::ranges::any_of(extensions, [&](std::wstring_view accepted)
            {
                return CompareStringOrdinal(ext.data(), static_cast<int>(ext.size()),
                    accepted.data(), static_cast<int>(accepted.size()), TRUE) == CSTR_EQUAL;
            });
        }

        std::optional<std::uint64_t> picture_count(const std::filesystem::path& folder)
        {
            const auto location = paths::inspect(folder, true);
            if (location.error != paths::path_error::none) return std::nullopt;
            if (!location.present) return 0;
            if (!location.directory) return std::nullopt;

            WIN32_FIND_DATAW entry{};
            const auto search = FindFirstFileExW(paths::extended(location.path / L"*").c_str(),
                FindExInfoBasic, &entry, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
            if (search == INVALID_HANDLE_VALUE)
                return GetLastError() == ERROR_FILE_NOT_FOUND ? std::optional<std::uint64_t>{0} : std::nullopt;
            std::uint64_t count{};
            do
            {
                if (!(entry.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
                    picture_name(entry.cFileName)) ++count;
            } while (FindNextFileW(search, &entry));
            const auto error = GetLastError();
            FindClose(search);
            return error == ERROR_NO_MORE_FILES ? std::optional{count} : std::nullopt;
        }
    }

    card_download_progress::card_download_progress(const std::filesystem::path& package, clock::time_point now,
                                                   const std::filesystem::path& import_cache)
        : folder_(import_cache.empty() ? package / "server" / "content" / title_id / "card-art" : import_cache / "card-art"),
          baseline_(picture_count(folder_)),
          next_sample_(now + 1s)
    {
        if (baseline_) saved_ = 0;
    }

    void card_download_progress::append(std::string_view bytes)
    {
        lines_.append(bytes, [this](const auto& progress) { contract_ = progress; });
    }

    void card_download_progress::finish()
    {
        lines_.finish([this](const auto& progress) { contract_ = progress; });
    }

    void card_download_progress::sample(clock::time_point now)
    {
        if (has_contract() || !baseline_ || now < next_sample_) return;
        next_sample_ = now + 1s;
        if (const auto count = picture_count(folder_))
            saved_ = *count > *baseline_ ? *count - *baseline_ : 0;
    }
}
