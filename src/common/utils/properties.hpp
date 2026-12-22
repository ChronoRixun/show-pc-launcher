#pragma once

#include "named_mutex.hpp"
#include <mutex>
#include <optional>
#include <filesystem>
#include <initializer_list>
#include <string_view>
#include <utility>
#include <vector>

namespace utils::properties
{
    std::filesystem::path get_appdata_path();

    // Portable mode: -portable flag or a marker file inside the exe-side data folder.
    bool is_portable();
    std::filesystem::path get_portable_root();
    void set_portable_root(std::filesystem::path path);
    std::filesystem::path get_local_root();
    std::filesystem::path get_portable_marker();
    // Left in the new root by a data move; its presence tells the next start to delete the other root.
    std::filesystem::path get_move_marker(const std::filesystem::path& root);

    std::unique_lock<named_mutex> lock();

    std::optional<std::string> load(const std::string& name);
    std::vector<std::optional<std::string>> load_many(std::initializer_list<std::string_view> names);
    bool store(const std::string& name, const std::string& value);
    bool store_many(std::initializer_list<std::pair<std::string_view, std::string_view>> entries);
}
