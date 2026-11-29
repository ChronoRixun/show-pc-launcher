#include "std_include.hpp"
#include "runtime_archive.hpp"

#include <utils/cryptography.hpp>
#include <limits>

namespace game_channel
{
    namespace
    {
        struct sink
        {
            const archive::output_file& output;
            std::uint64_t remaining;
            utils::cryptography::sha256::stream hash;
        };

        size_t write_entry(void* opaque, mz_uint64, const void* data, const size_t size)
        {
            auto& output = *static_cast<sink*>(opaque);
            if (size > output.remaining || !output.output.write(data, size)) return 0;
            output.hash.update(data, size);
            output.remaining -= size;
            return size;
        }
    }

    std::string runtime_archive::load(const std::filesystem::path& source, const set_manifest::manifest& set, const parts::id part)
    {
        ready_ = false;
        if (!reader_.open(source)) return "A runtime package is not a readable ZIP.";
        const auto count = reader_.count();
        for (mz_uint index = 0; index < count; ++index)
        {
            auto item = reader_.entry(index);
            if (!item) return "A runtime package contains an invalid or unsafe entry.";
            if (item->directory) continue;
            if (item->size > (std::numeric_limits<std::uint64_t>::max)() - expanded_)
                return "A runtime package has an invalid expanded size.";
            expanded_ += item->size;
            entries_.push_back({index, std::move(item->relative)});
            files_.push_back({std::move(item->name), item->size, std::string(64, '0')});
        }
        std::string error;
        if (!parts::parse(set_manifest::part_manifest_json(set, part, files_), error))
            return "A runtime package holds an unsafe file list: " + error;
        ready_ = true;
        return {};
    }

    std::string runtime_archive::extract(const std::filesystem::path& folder)
    {
        if (!ready_) return "The runtime ZIP has not passed validation.";
        for (std::size_t i = 0; i < entries_.size(); ++i)
        {
            auto& file = files_[i];
            const auto output = archive::create_output(folder, entries_[i].relative);
            if (!output.file) return "Could not create " + file.path + " in a runtime package.";
            sink writer{output, file.size, {}};
            if (!reader_.extract(entries_[i].index, write_entry, &writer) || writer.remaining != 0)
                return "Could not extract " + file.path + " from a runtime package.";
            file.sha256 = writer.hash.finish_hex();
        }
        return {};
    }
}
