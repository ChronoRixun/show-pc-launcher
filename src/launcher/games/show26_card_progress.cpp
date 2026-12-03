#include "std_include.hpp"
#include "show26_card_progress.hpp"
#include "show26.hpp"
#include "show23/input_paths.hpp"

#include <versions/records.hpp>

namespace show26
{
    namespace
    {
        namespace paths = show23::input_paths;
        using namespace std::chrono_literals;

        std::filesystem::path card_content_root(const std::filesystem::path& package)
        {
            return package / "server" / "content" / title_id;
        }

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

        bool special_card_texture(std::wstring_view name)
        {
            // The server loads UUID.zip for publisher art and UUID-live.zip for Live portraits.
            return name.size() == 36 &&
                name.substr(0, 32).find_first_not_of(L"0123456789abcdef") == name.npos &&
                CompareStringOrdinal(name.data() + 32, 4, L".zip", 4, TRUE) == CSTR_EQUAL;
        }

        std::optional<std::uint64_t> picture_count(const paths::location& location,
            bool (*matches)(std::wstring_view))
        {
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
                    matches(entry.cFileName)) ++count;
            } while (FindNextFileW(search, &entry));
            const auto error = GetLastError();
            FindClose(search);
            return error == ERROR_NO_MORE_FILES ? std::optional{count} : std::nullopt;
        }
    }

    card_content read_card_content(const std::filesystem::path& package, const std::filesystem::path& run)
    {
        const auto content = card_content_root(package);
        const auto catalogue = paths::inspect(content / "cards" / "items-mlb_card.json");
        const auto art = paths::inspect(run / "card-art", true);
        // Match olserver.py: a run's card-art directory takes precedence, even when empty.
        const auto count = art.error == paths::path_error::none && !art.directory
            ? picture_count(paths::inspect(content / "card-art" / "packages", true), special_card_texture)
            : picture_count(art, special_card_texture);
        return {catalogue.error == paths::path_error::none && !catalogue.directory && catalogue.length > 0,
            count.value_or(0)};
    }

    card_content read_managed_card_content(const std::filesystem::path& install)
    {
        const auto cache = install / "import-cache";
        const auto catalogue = paths::inspect(cache / "cards" / "items-mlb_card.json");
        const auto has_catalogue = catalogue.error == paths::path_error::none && !catalogue.directory && catalogue.length > 0;
        const auto bytes = versions::read_record(install / "selection.json", 64 * 1024);
        rapidjson::Document selection;
        selection.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(bytes.data(), bytes.size());
        if (selection.HasParseError() || !selection.IsObject()) return {has_catalogue, 0};
        const auto art = selection.FindMember("art_key");
        if (art == selection.MemberEnd() || !art->value.IsString()) return {has_catalogue, 0};
        const std::string_view art_key(art->value.GetString(), art->value.GetStringLength());
        if (art_key.size() != 64 || art_key.find_first_not_of("0123456789abcdef") != art_key.npos)
            return {has_catalogue, 0};
        const auto count = picture_count(paths::inspect(cache / "textures" / art_key, true), special_card_texture);
        return {has_catalogue, count.value_or(0)};
    }

    card_download_progress::card_download_progress(const std::filesystem::path& package, clock::time_point now,
                                                   const std::filesystem::path& import_cache)
        : folder_((import_cache.empty() ? card_content_root(package) : import_cache) / "card-art"),
          baseline_(picture_count(paths::inspect(folder_, true), picture_name)),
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
        if (const auto count = picture_count(paths::inspect(folder_, true), picture_name))
            saved_ = *count > *baseline_ ? *count - *baseline_ : 0;
    }
}
