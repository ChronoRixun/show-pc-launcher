#pragma once

#include "tools/checked_download.hpp"

#include <span>
#include <vector>

namespace downloaded_zip
{
    namespace fs = std::filesystem;

    struct asset
    {
        std::string name, sha256;
        std::uint64_t size{};
    };

    enum class result { ok, mismatch, missing, space, io, cancelled };
    std::string_view code(result failure);
    fs::path cache_file(const fs::path& directory, const asset& expected);

    template <typename Range>
    std::vector<asset> assets(const Range& entries)
    {
        std::vector<asset> out;
        for (const auto& entry : entries) out.push_back({entry.name, entry.sha256, entry.size});
        return out;
    }

    // Import a selection without network access. Valid files are retained if more parts are needed.
    result import(const fs::path& directory, std::span<const asset> expected, std::span<const fs::path> selected,
                  const checked_download::cancel_check& cancelled = {});
}
