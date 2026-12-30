#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace own_cover
{
    inline constexpr std::size_t max_body = 3 * 1024 * 1024;
    inline constexpr std::size_t max_bytes = (max_body - 1024) * 3 / 4;

    std::string_view route_key(std::string_view path);
    bool valid_jpeg(std::string_view bytes);
    bool exists(const std::filesystem::path& root, std::string_view key);
    bool save(const std::filesystem::path& root, std::string_view key, std::string_view bytes);
    std::string read(const std::filesystem::path& root, std::string_view key);
    bool remove(const std::filesystem::path& root, std::string_view key);
}
