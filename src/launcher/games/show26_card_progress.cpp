#include "std_include.hpp"
#include "show26_card_progress.hpp"
#include "show26.hpp"
#include "show23/input_paths.hpp"

#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>
#include <versions/records.hpp>

#include <set>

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

        rapidjson::Document read_card_json(const std::filesystem::path& file, std::size_t limit)
        {
            rapidjson::Document doc;
            const auto bytes = versions::read_record(file, limit);
            if (bytes.find('\0') != bytes.npos) return doc;
            doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(bytes.data(), bytes.size());
            if (doc.HasParseError() || !doc.IsObject()) doc.SetNull();
            return doc;
        }

        std::string_view field(const rapidjson::Value& doc, const char* name)
        {
            const auto value = doc.FindMember(name);
            return value != doc.MemberEnd() && value->value.IsString() ?
                std::string_view(value->value.GetString(), value->value.GetStringLength()) : std::string_view{};
        }

        std::optional<card_import_stamp> read_import_stamp(const std::filesystem::path& manifest,
            const std::filesystem::path& record, std::uint64_t pictures)
        {
            const auto source = read_card_json(manifest, 64 * 1024);
            if (!source.IsObject()) return std::nullopt;
            const auto fetched = field(source, "fetched_utc");
            const auto count = source.FindMember("item_count");
            constexpr unsigned max_cards = 1000000;
            if (!show23::valid_card_timestamp(fetched) || count == source.MemberEnd() ||
                !count->value.IsUint() || count->value.GetUint() > max_cards) return std::nullopt;
            const auto cards = count->value.GetUint();
            const card_import_stamp fallback{cards, std::string(fetched), std::string(fetched), std::nullopt};
            if (record.empty()) return fallback;

            const auto saved = read_card_json(record, 1024);
            if (!saved.IsObject() || field(saved, "fetched_utc") != fetched) return fallback;
            const auto complete = saved.FindMember("complete"), stored_cards = saved.FindMember("cards"),
                stored_pictures = saved.FindMember("pictures"), changed = saved.FindMember("changed");
            const auto finished = field(saved, "finished_utc");
            // The package may have replaced the cache since the launcher last checked it.
            if (complete == saved.MemberEnd() || !complete->value.IsTrue() ||
                stored_cards == saved.MemberEnd() || !stored_cards->value.IsUint() || stored_cards->value.GetUint() != cards ||
                stored_pictures == saved.MemberEnd() || !stored_pictures->value.IsUint64() ||
                stored_pictures->value.GetUint64() != pictures || changed == saved.MemberEnd() || !changed->value.IsBool() ||
                !show23::valid_card_timestamp(finished) || field(saved, "date") != finished.substr(0, 10)) return fallback;
            return card_import_stamp{cards, std::string(finished), std::string(fetched), changed->value.GetBool()};
        }
    }

    card_content read_card_content(const std::filesystem::path& package, const std::filesystem::path& run,
        const std::filesystem::path& record)
    {
        const auto content = card_content_root(package);
        const auto catalogue = paths::inspect(content / "cards" / "items-mlb_card.json");
        const auto art = paths::inspect(run / "card-art", true);
        // Match olserver.py: a run's card-art directory takes precedence, even when empty.
        const auto count = art.error == paths::path_error::none && !art.directory
            ? picture_count(paths::inspect(content / "card-art" / "packages", true), special_card_texture)
            : picture_count(art, special_card_texture);
        const auto has_catalogue = catalogue.error == paths::path_error::none && !catalogue.directory && catalogue.length > 0;
        const auto pictures = count.value_or(0);
        return {has_catalogue, pictures, has_catalogue ?
            read_import_stamp(content / "cards/manifest.json", record, pictures) : std::nullopt};
    }

    std::filesystem::path managed_card_import_record(const std::filesystem::path& install)
    {
        return install / "launcher-card-import.json";
    }

    card_content read_managed_card_content(const std::filesystem::path& install)
    {
        const auto cache = install / "import-cache";
        const auto catalogue = paths::inspect(cache / "cards" / "items-mlb_card.json");
        const auto has_catalogue = catalogue.error == paths::path_error::none && !catalogue.directory && catalogue.length > 0;
        const auto selection = read_card_json(install / "selection.json", 64 * 1024);
        const auto art_key = selection.IsObject() ? field(selection, "art_key") : std::string_view{};
        const auto pictures = art_key.size() == 64 && art_key.find_first_not_of("0123456789abcdef") == art_key.npos ?
            picture_count(paths::inspect(cache / "textures" / art_key, true), special_card_texture).value_or(0) : 0;
        return {has_catalogue, pictures, has_catalogue ?
            read_import_stamp(cache / "cards/manifest.json", managed_card_import_record(install), pictures) : std::nullopt};
    }

    bool write_card_import(const std::filesystem::path& record, const card_content& previous,
        const card_content& current, std::chrono::sys_seconds when)
    {
        if (!current.imported) return false;
        const auto& imported = *current.imported;
        const bool changed = !previous.imported || previous.imported->cards != imported.cards ||
            previous.pictures != current.pictures;
        const auto finished = std::format("{:%FT%TZ}", when);
        rapidjson::StringBuffer buffer;
        rapidjson::Writer writer(buffer);
        writer.StartObject();
        writer.Key("complete"); writer.Bool(true);
        writer.Key("cards"); writer.Uint(imported.cards);
        writer.Key("date"); writer.String(finished.data(), 10);
        writer.Key("finished_utc"); writer.String(finished.c_str());
        writer.Key("fetched_utc"); writer.String(imported.fetched.c_str());
        writer.Key("pictures"); writer.Uint64(current.pictures);
        writer.Key("changed"); writer.Bool(changed);
        writer.EndObject();
        return paths::atomically_write(paths::inspect(record.parent_path()), record.filename(),
            std::string(buffer.GetString(), buffer.GetSize()) + '\n');
    }

    std::string_view card_state_name(const card_state state)
    {
        switch (state)
        {
        case card_state::complete: return "complete";
        case card_state::incomplete: return "incomplete";
        default: return "unknown";
        }
    }

    card_state read_card_state(const std::filesystem::path& record, const std::string_view install)
    {
        const auto text = versions::read_record(record, 256);
        const auto separator = text.find('\n');
        if (separator == text.npos || std::string_view(text).substr(0, separator) != install)
            return card_state::unknown;
        const auto state = std::string_view(text).substr(separator + 1);
        if (state == "complete\n") return card_state::complete;
        if (state == "incomplete\n") return card_state::incomplete;
        return card_state::unknown;
    }

    bool write_card_state(const std::filesystem::path& record, const std::string_view install, const card_state state)
    {
        return paths::atomically_write(paths::inspect(record.parent_path()), record.filename(),
            std::string(install) + '\n' + std::string(card_state_name(state)) + '\n');
    }

    namespace
    {
        bool unique_object(const rapidjson::Value& value)
        {
            if (!value.IsObject()) return false;
            std::set<std::string_view> names;
            for (auto member = value.MemberBegin(); member != value.MemberEnd(); ++member)
                if (!names.emplace(member->name.GetString(), member->name.GetStringLength()).second) return false;
            return true;
        }

        bool count_field(const rapidjson::Value& value, const char* name)
        {
            const auto member = value.FindMember(name);
            return member != value.MemberEnd() && member->value.IsUint();
        }

        bool date_field(const rapidjson::Value& value, const char* name)
        {
            const auto member = value.FindMember(name);
            return member != value.MemberEnd() &&
                (member->value.IsNull() || show23::valid_card_timestamp(field(value, name)));
        }

        bool valid_verify(rapidjson::Document& doc, unsigned exit_code)
        {
            const auto list = field(doc, "list");
            if ((list != "ok" && list != "missing" && list != "damaged") ||
                !date_field(doc, "list_date") || !count_field(doc, "cards") || !doc.HasMember("prepared") ||
                !doc.HasMember("pictures") || !doc.HasMember("items") || !doc["items"].IsArray()) return false;
            const auto prepared = field(doc, "prepared");
            if (!doc["prepared"].IsNull() && prepared != "ok" && prepared != "missing" && prepared != "damaged")
                return false;
            const auto& counts = doc["pictures"];
            if (!unique_object(counts) || !count_field(counts, "needed") || !count_field(counts, "present") ||
                !count_field(counts, "missing") || !count_field(counts, "damaged")) return false;
            const auto missing = counts["missing"].GetUint(), damaged = counts["damaged"].GetUint();
            const auto needed = counts["needed"].GetUint();
            const auto issues = std::uint64_t{missing} + damaged;
            if (counts["present"].GetUint() + issues != needed || needed > doc["cards"].GetUint() ||
                (list == "ok" && doc["list_date"].IsNull()) ||
                (list != "ok" && (doc["cards"].GetUint() || needed || !doc["prepared"].IsNull())) ||
                (needed && doc["prepared"].IsNull())) return false;
            auto& items = doc["items"];
            const bool truncated = doc.HasMember("items_truncated");
            if (truncated && !doc["items_truncated"].IsTrue()) return false;
            if (items.Size() > issues) return false;
            for (const auto& item : items.GetArray())
            {
                if (!unique_object(item) || field(item, "card").empty()) return false;
                const auto state = field(item, "state");
                if (state != "missing" && state != "damaged") return false;
            }
            if (items.Size() > 200) items.Erase(items.Begin() + 200, items.End());
            const bool attention = list != "ok" || issues || prepared == "missing" || prepared == "damaged";
            if (!truncated && items.Size() < issues)
                doc.AddMember("items_truncated", true, doc.GetAllocator());
            return exit_code == (attention ? 3u : 0u);
        }
    }

    rapidjson::Document read_card_check(std::string_view line, const unsigned exit_code, const card_check check)
    {
        rapidjson::Document doc;
        if (line.find("\n[launcher] ") != line.npos) line = last_task_log_line(line);
        if ((exit_code != 0 && exit_code != 3) || line.empty() || line.size() > card_result_limit ||
            line.find_first_of(std::string_view("\0\r\n", 3)) != line.npos) return doc;
        doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(line.data(), line.size());
        if (doc.HasParseError() || !unique_object(doc) || !count_field(doc, "schema") || doc["schema"].GetUint() != 1)
            doc.SetNull();
        else if (check == card_check::verify)
        {
            if (!valid_verify(doc, exit_code)) doc.SetNull();
        }
        else if (!count_field(doc, "local_cards") || !count_field(doc, "remote_cards") || !count_field(doc, "new_cards") ||
            !date_field(doc, "local_list_date") || !doc.HasMember("series_changed") || !doc["series_changed"].IsBool() ||
            doc["new_cards"].GetUint() > doc["remote_cards"].GetUint() ||
            exit_code != (doc["new_cards"].GetUint() || doc["series_changed"].GetBool() ? 3u : 0u))
            doc.SetNull();
        return doc;
    }

    bool card_check_can_repair(const rapidjson::Value& result)
    {
        if (!result.IsObject() || field(result, "list") != "ok") return false;
        const auto prepared = field(result, "prepared");
        return (prepared == "missing" || prepared == "damaged") &&
            result["pictures"]["missing"].GetUint() == 0 && result["pictures"]["damaged"].GetUint() == 0;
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
