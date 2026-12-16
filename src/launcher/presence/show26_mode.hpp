#pragma once

#include "show23/input_paths.hpp"
#include <utils/rapidjson_config.hpp>
#include <rapidjson/document.h>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>

namespace presence::show26_mode
{
    struct source
    {
        std::filesystem::path file; // Empty for offline Play.
        FILETIME started{};
    };

    struct card
    {
        std::string_view details;
        std::int64_t since{};
    };

    inline constexpr std::size_t size_limit = 160; // The v1 writer emits fewer than 160 bytes.

    // nullopt keeps the current activity through a failed read. An empty card restores the Play timer.
    inline std::optional<card> parse(const std::string_view bytes, const std::string_view language)
    {
        if (bytes.empty() || bytes.size() >= size_limit || bytes.find('\0') != bytes.npos) return std::nullopt;
        rapidjson::Document doc;
        doc.Parse<rapidjson::kParseValidateEncodingFlag>(bytes.data(), bytes.size());
        if (doc.HasParseError() || !doc.IsObject() || doc.MemberCount() != 5 ||
            !doc.HasMember("v") || !doc["v"].IsInt() || doc["v"].GetInt() != 1 ||
            !doc.HasMember("game") || doc["game"] != "show26" ||
            !doc.HasMember("status_id") || !doc["status_id"].IsInt64() ||
            !doc.HasMember("since") || !doc["since"].IsInt64() || doc["since"].GetInt64() <= 0 ||
            !doc.HasMember("activity")) return std::nullopt;

        std::string_view id;
        const auto& value = doc["activity"];
        if (!value.IsNull())
        {
            if (!value.IsString() || !value.GetStringLength() || value.GetStringLength() > 32) return std::nullopt;
            id = {value.GetString(), value.GetStringLength()};
            for (const char c : id)
                if (!(c >= 'A' && c <= 'Z') && !(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9'))
                    return std::nullopt;
        }

        // Only an explicit null activity can match a status-only row. Never display an unrecognized id.
        struct row
        {
            std::int64_t status;
            std::string_view activity, en, es, fr, ru;
        };
        static constexpr row modes[]{
            {9, {}, "Main Menu", "Menú principal", "Menu principal", "Главное меню"},
            {9, "vsCpu", "Exhibition vs. CPU", "Exhibición contra la CPU", "Match d'exhibition contre l'IA",
                "Выставочный матч против ИИ"},
            {13, {}, "Diamond Dynasty", "Diamond Dynasty", "Diamond Dynasty", "Diamond Dynasty"},
        };
        for (const auto& mode : modes)
        {
            if (mode.status != doc["status_id"].GetInt64() || mode.activity != id) continue;
            const auto label = language == "es" ? mode.es : language == "fr" ? mode.fr :
                language == "ru" ? mode.ru : mode.en;
            return card{label, doc["since"].GetInt64()};
        }
        return card{};
    }

    inline std::optional<card> read(const source& play, const std::string_view language)
    {
        namespace paths = show23::input_paths;
        // The same handle supplies the time and bytes, and allows the game's atomic replacement.
        const auto file = paths::inspect(play.file, false, true, true);
        if (file.error == paths::path_error::missing) return card{};
        if (file.error != paths::path_error::none || file.directory || file.length >= size_limit) return std::nullopt;
        const auto handle = file.pins.back().get();
        FILETIME modified{};
        if (!GetFileTime(handle, nullptr, nullptr, &modified)) return std::nullopt;
        if (CompareFileTime(&modified, &play.started) < 0) return card{};

        char bytes[size_limit];
        const auto size = static_cast<std::size_t>(file.length);
        if (!paths::read_at(handle, 0, {bytes, size})) return std::nullopt;
        return parse({bytes, size}, language);
    }
}
