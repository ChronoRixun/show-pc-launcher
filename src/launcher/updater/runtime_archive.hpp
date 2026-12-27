#pragma once

#include "set_manifest.hpp"
#include "tools/archive.hpp"

namespace game_channel
{
    class runtime_archive
    {
    public:
        std::string load(const std::filesystem::path& source, const set_manifest::manifest& set, parts::id part);
        std::string load(const std::filesystem::path& source, const archive::zip_limits& limits,
                         const std::function<bool(std::string_view)>& allowed);
        std::string extract(const std::filesystem::path& folder, const std::function<bool()>& cancelled = {},
                            const std::function<void(std::uint64_t)>& wrote = {});

        const std::vector<parts::file>& files() const { return files_; }
        std::uint64_t expanded_size() const { return expanded_; }

    private:
        struct entry
        {
            mz_uint index;
            std::filesystem::path relative;
        };
        archive::zip_reader reader_;
        std::vector<entry> entries_;
        std::vector<parts::file> files_;
        std::uint64_t expanded_{};
        bool ready_{};
    };
}
