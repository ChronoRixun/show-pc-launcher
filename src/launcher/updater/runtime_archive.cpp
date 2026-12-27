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
            const std::function<bool()>& cancelled;
            const std::function<void(std::uint64_t)>& wrote;
        };

        size_t write_entry(void* opaque, mz_uint64, const void* data, const size_t size)
        {
            auto& output = *static_cast<sink*>(opaque);
            if ((output.cancelled && output.cancelled()) || size > output.remaining ||
                !output.output.write(data, size)) return 0;
            output.hash.update(data, size);
            output.remaining -= size;
            if (output.wrote) output.wrote(size);
            return size;
        }
    }

    std::string runtime_archive::load(const std::filesystem::path& source, const set_manifest::manifest& set, const parts::id part)
    {
        constexpr auto unlimited = (std::numeric_limits<std::uint64_t>::max)();
        archive::zip_limits limits;
        limits.file_bytes = unlimited;
        limits.total_bytes = unlimited;
        limits.reserve_bytes = 0;
        if (auto error = load(source, limits, {}); !error.empty()) return error;
        std::string error;
        if (!parts::parse(set_manifest::part_manifest_json(set, part, files_), error))
        {
            ready_ = false;
            return "A runtime package holds an unsafe file list: " + error;
        }
        return {};
    }

    std::string runtime_archive::load(const std::filesystem::path& source, const archive::zip_limits& limits,
                                     const std::function<bool(std::string_view)>& allowed)
    {
        ready_ = false;
        const auto opened = reader_.open(source, limits);
        if (opened == archive::zip_open::too_many_entries) return "A runtime ZIP contains too many entries.";
        if (opened == archive::zip_open::metadata_limit) return "A runtime ZIP central directory is too large.";
        if (opened != archive::zip_open::success) return "A runtime package is not a readable ZIP.";
        const auto count = reader_.count();
        if (count > limits.entries) return "A runtime ZIP contains too many entries.";
        for (mz_uint index = 0; index < count; ++index)
        {
            auto item = reader_.entry(index, static_cast<bool>(allowed));
            if (!item) return "A runtime package contains an invalid or unsafe entry.";
            if (item->directory) continue;
            if (allowed && !allowed(item->name)) return "A runtime ZIP contains an unexpected file: " + item->name;
            if (item->size > limits.file_bytes || item->size > limits.total_bytes - expanded_)
                return "A runtime package has an invalid expanded size.";
            expanded_ += item->size;
            entries_.push_back({index, std::move(item->relative)});
            files_.push_back({std::move(item->name), item->size, std::string(64, '0')});
        }
        ready_ = true;
        return {};
    }

    std::string runtime_archive::extract(const std::filesystem::path& folder, const std::function<bool()>& cancelled,
                                         const std::function<void(std::uint64_t)>& wrote)
    {
        if (!ready_) return "The runtime ZIP has not passed validation.";
        for (std::size_t i = 0; i < entries_.size(); ++i)
        {
            if (cancelled && cancelled()) return "cancelled";
            auto& file = files_[i];
            const auto output = archive::create_output(folder, entries_[i].relative);
            if (!output.file) return "Could not create " + file.path + " in a runtime package.";
            sink writer{output, file.size, {}, cancelled, wrote};
            if (!reader_.extract(entries_[i].index, write_entry, &writer) || writer.remaining != 0)
                return cancelled && cancelled() ? "cancelled" : "Could not extract " + file.path + " from a runtime package.";
            file.sha256 = writer.hash.finish_hex();
        }
        return {};
    }
}
