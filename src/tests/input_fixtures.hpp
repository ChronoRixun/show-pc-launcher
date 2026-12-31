#pragma once

#include "show23/setup_verification.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace input_fixtures
{
    inline constexpr std::string_view content = "UP9000-CUSA35521_00-MLBTHESHOW23SHIP";

    // The normal Show 23 record and runtime, with "abc" binaries and four bytes per directory.
    inline games::game_descriptor package_title()
    {
        constexpr games::executable_reference binary{3, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"};
        static constexpr show23::folder_reference folder{{4, 4, 4, 4}, {binary, binary, binary, binary, binary}};
        const auto& game = games::show23;
        return {
            .title_id = game.title_id,
            .base = {"1.00", "01.00", binary, folder},
            .update = {"1.21", "01.21", binary, folder},
            .directory_names = game.directory_names, .module_names = game.module_names,
            .source_executable = game.source_executable, .game_directory = game.game_directory,
            .record_file = game.record_file, .ready_marker = game.ready_marker, .ready_text = game.ready_text,
            .server_script = game.server_script, .server_files = game.server_files,
            .setup_packages = true, .inspect = game.inspect,
        };
    }

    inline void put(std::string& bytes, std::size_t at, std::uint64_t value, std::size_t width, bool big = false)
    {
        for (std::size_t n = 0; n < width; ++n)
        {
            const auto shift = (big ? width - n - 1 : n) * 8;
            bytes.at(at + n) = static_cast<char>((value >> shift) & 0xff);
        }
    }

    // Text fields, then number fields, in the layout of a param.sfo.
    inline std::string parameters(const std::vector<std::pair<std::string, std::string>>& fields,
                                  const std::vector<std::pair<std::string, std::uint32_t>>& numbers = {})
    {
        const auto count = fields.size() + numbers.size();
        std::string table(20 + count * 16, '\0');
        std::string keys;
        std::string values;
        table.replace(0, 4, "\0PSF", 4);
        put(table, 4, 0x101, 4);
        put(table, 8, table.size(), 4);
        put(table, 16, count, 4);
        for (std::size_t i = 0; i < fields.size(); ++i)
        {
            const auto& [key, value] = fields[i];
            const auto index = 20 + i * 16;
            put(table, index, keys.size(), 2);
            put(table, index + 2, 0x0204, 2);
            put(table, index + 4, value.size() + 1, 4);
            put(table, index + 8, value.size() + 1, 4);
            put(table, index + 12, values.size(), 4);
            keys += key;
            keys.push_back('\0');
            values += value;
            values.push_back('\0');
        }
        for (std::size_t i = 0; i < numbers.size(); ++i)
        {
            const auto index = 20 + (fields.size() + i) * 16;
            put(table, index, keys.size(), 2);
            put(table, index + 2, 0x0404, 2);
            put(table, index + 4, 4, 4);
            put(table, index + 8, 4, 4);
            put(table, index + 12, values.size(), 4);
            keys += numbers[i].first;
            keys.push_back('\0');
            values.append(4, '\0');
            put(values, values.size() - 4, numbers[i].second, 4);
        }
        put(table, 12, table.size() + keys.size(), 4);
        return table + keys + values;
    }

    inline std::string sfo(bool update = false, std::string title = "CUSA35521",
                           std::string version = {}, std::string id = std::string(content))
    {
        return parameters({
            {"TITLE_ID", std::move(title)}, {"CATEGORY", update ? "gp" : "gd"},
            {"APP_VER", version.empty() ? (update ? "01.21" : "01.00") : std::move(version)}, {"CONTENT_ID", std::move(id)}
        });
    }

    inline std::string package(std::string metadata = sfo())
    {
        constexpr std::size_t table = 0x440;
        constexpr std::size_t body = 0x480;
        constexpr std::size_t image_size = 17;
        const auto image = body + metadata.size();
        std::string bytes(image + image_size, '\0');
        put(bytes, 0, 0x7f434e54, 4, true);
        put(bytes, 0x10, 1, 4, true);
        put(bytes, 0x18, table, 4, true);
        put(bytes, 0x20, body, 8, true);
        put(bytes, 0x28, metadata.size(), 8, true);
        bytes.replace(0x40, content.size(), content);
        put(bytes, 0x74, 0x1a, 4, true);
        put(bytes, 0x410, image, 8, true);
        put(bytes, 0x418, image_size, 8, true);
        put(bytes, table, 0x1000, 4, true);
        put(bytes, table + 16, body, 4, true);
        put(bytes, table + 20, metadata.size(), 4, true);
        bytes.replace(body, metadata.size(), metadata);
        return bytes;
    }
}
