#pragma once

#include "set_manifest.hpp"
#include "tools/archive.hpp"

namespace game_channel
{
    class runtime_archive
    {
    public:
        std::string load(const std::filesystem::path& source, const set_manifest::manifest& set, parts::id part);
        std::string extract(const std::filesystem::path& folder);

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
