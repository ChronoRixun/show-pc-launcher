#include "std_include.hpp"
#include "archive.hpp"

#include <array>
#include <share.h>
#include <utils/finally.hpp>

namespace archive
{
    namespace
    {
        namespace fs = std::filesystem;
        namespace paths = show23::input_paths;

        std::optional<fs::path> zip_path(std::string_view name, const bool directory)
        {
            if (directory && name.ends_with('/')) name.remove_suffix(1);
            fs::path result;
            for (;;)
            {
                const auto slash = name.find('/');
                const auto component = paths::component_from_utf8(name.substr(0, slash));
                if (!component) return std::nullopt;
                result /= *component;
                if (slash == name.npos) return result;
                name.remove_prefix(slash + 1);
            }
        }

        unsigned zip_u16(const unsigned char* bytes)
        {
            return bytes[0] | (bytes[1] << 8);
        }

        bool zip64_marker(const unsigned char* bytes)
        {
            return std::all_of(bytes, bytes + 4, [](unsigned char byte) { return byte == 0xff; });
        }

        bool zip64_extra(mz_zip_archive& archive, const mz_uint64 offset, const unsigned size, const unsigned values)
        {
            if (!size) return values == 0;
            std::array<unsigned char, 28> extra{};
            return values && size == 4 + 8 * values && size <= extra.size() &&
                mz_zip_read_archive_data(&archive, offset, extra.data(), size) == size &&
                zip_u16(extra.data()) == 1 && zip_u16(extra.data() + 2) == size - 4;
        }

        bool space_for(const fs::path& directory, const std::uint64_t bytes, const std::uint64_t reserve)
        {
            const auto free = paths::free_space(directory);
            return free && *free >= reserve && bytes <= *free - reserve;
        }

        struct zip_sink
        {
            const output_file& output;
            std::uint64_t remaining;
            std::uint64_t& total_remaining;
            std::uint64_t reserve;
            const std::function<bool()>& cancelled;
            bool disk_full{};
        };

        size_t write_to_file(void* opaque, mz_uint64, const void* bytes, const size_t size)
        {
            auto& sink = *static_cast<zip_sink*>(opaque);
            if ((sink.cancelled && sink.cancelled()) || size > sink.remaining || size > sink.total_remaining) return 0;
            if (!space_for(sink.output.parent.path, size, sink.reserve))
            {
                sink.disk_full = true;
                return 0;
            }
            if (!sink.output.write(bytes, size)) return 0;
            sink.remaining -= size;
            sink.total_remaining -= size;
            return size;
        }
    }

    zip_reader::~zip_reader()
    {
        if (opened_) mz_zip_reader_end(&zip_);
        if (file_) fclose(file_);
    }

    bool zip_reader::open(const fs::path& source)
    {
        if (file_) return false;
        std::error_code error;
        const auto path = source.is_absolute() ? show23::input_paths::extended(source) : source.native();
        const auto size = fs::file_size(path, error);
        if (error) return false;
        file_ = _wfsopen(path.c_str(), L"rb", _SH_DENYWR);
        if (!file_) return false;
        opened_ = mz_zip_reader_init_cfile(&zip_, file_, size, 0);
        return opened_;
    }

    mz_uint zip_reader::count()
    {
        return mz_zip_reader_get_num_files(&zip_);
    }

    std::optional<zip_entry> zip_reader::entry(const mz_uint index, const bool plain_files_only)
    {
        mz_zip_archive_file_stat info{};
        if (!mz_zip_reader_file_stat(&zip_, index, &info) || !info.m_is_supported) return std::nullopt;
        const auto name_length = mz_zip_reader_get_filename(&zip_, index, nullptr, 0);
        if (name_length <= 1) return std::nullopt;
        std::string name(name_length, '\0');
        if (mz_zip_reader_get_filename(&zip_, index, name.data(), name_length) != name_length) return std::nullopt;
        name.pop_back();
        if (name.find('\0') != name.npos) return std::nullopt;
        const auto unix_type = (info.m_external_attr >> 16) & 0170000u;
        if (info.m_external_attr & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE | 8)) return std::nullopt;
        if ((info.m_version_made_by >> 8) == 3 && unix_type != 0 &&
            unix_type != (info.m_is_directory ? 0040000u : 0100000u)) return std::nullopt;
        if (plain_files_only)
        {
            std::array<unsigned char, 46> central{};
            std::array<unsigned char, 30> local{};
            const auto central_offset = zip_.m_central_directory_file_ofs + info.m_central_dir_ofs;
            if (info.m_is_directory || info.m_is_encrypted || (info.m_method != 0 && info.m_method != 8) ||
                (unix_type && unix_type != 0100000u) ||
                (info.m_external_attr & FILE_ATTRIBUTE_DIRECTORY) ||
                mz_zip_read_archive_data(&zip_, central_offset, central.data(), central.size()) != central.size() ||
                mz_zip_read_archive_data(&zip_, info.m_local_header_ofs, local.data(), local.size()) != local.size() ||
                zip_u16(central.data() + 34) ||
                local[0] != 'P' || local[1] != 'K' || local[2] != 3 || local[3] != 4 ||
                zip_u16(local.data() + 6) != info.m_bit_flag || zip_u16(local.data() + 8) != info.m_method ||
                zip_u16(local.data() + 26) != name.size()) return std::nullopt;
            const unsigned central_values = zip64_marker(central.data() + 24) +
                zip64_marker(central.data() + 20) + zip64_marker(central.data() + 42);
            const unsigned local_values = zip64_marker(local.data() + 22) + zip64_marker(local.data() + 18);
            if (!zip64_extra(zip_, central_offset + central.size() + name.size(), zip_u16(central.data() + 30), central_values) ||
                !zip64_extra(zip_, info.m_local_header_ofs + local.size() + name.size(),
                    zip_u16(local.data() + 28), local_values)) return std::nullopt;
            std::string local_name(name.size(), '\0');
            if (mz_zip_read_archive_data(&zip_, info.m_local_header_ofs + local.size(),
                    local_name.data(), local_name.size()) != local_name.size() || local_name != name)
                return std::nullopt;
        }
        if (info.m_is_directory && info.m_uncomp_size != 0) return std::nullopt;
        auto relative = zip_path(name, info.m_is_directory != 0);
        if (!relative) return std::nullopt;
        return zip_entry{std::move(name), std::move(*relative), info.m_uncomp_size, info.m_is_directory != 0};
    }

    bool zip_reader::extract(const mz_uint index, const mz_file_write_func callback, void* state)
    {
        return mz_zip_reader_extract_to_callback(&zip_, index, callback, state, 0) != 0;
    }

    bool output_file::write(const void* bytes, const std::size_t size) const
    {
        DWORD written{};
        return size <= MAXDWORD && WriteFile(file.get(), bytes, static_cast<DWORD>(size), &written, nullptr) && written == size;
    }

    output_file create_output(const fs::path& root, const fs::path& relative)
    {
        const auto target = paths::relative_child(root, relative);
        if (!target) return {};
        auto parent = paths::ensure_directory(target->parent_path());
        if (!parent.directory || parent.error != paths::path_error::none) return {};
        paths::handle file(CreateFileW(paths::extended(parent.path / target->filename()).c_str(), GENERIC_WRITE, 0,
            nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        return {std::move(parent), std::move(file)};
    }

    std::string extract_zip(const fs::path& source, const fs::path& into, const zip_limits& limits,
                            const std::string_view label, const std::function<bool()>& cancelled)
    {
        const auto explain = [label](std::string_view reason) { return std::format("The {} {}.", label, reason); };
        zip_reader zip;
        if (!zip.open(source)) return std::format("Could not open the {}.", label);
        const auto count = zip.count();
        if (count > limits.entries) return explain("contains too many entries");

        std::vector<zip_entry> entries;
        entries.reserve(count);
        std::uint64_t expanded{};
        for (mz_uint index = 0; index < count; ++index)
        {
            auto entry = zip.entry(index);
            if (!entry) return explain("contains an invalid or unsafe entry");
            if (entry->size > limits.file_bytes) return std::format("A file in the {} is too large.", label);
            if (entry->size > limits.total_bytes - expanded) return explain("would expand to too much data");
            expanded += entry->size;
            entries.push_back(std::move(*entry));
        }

        const auto destination = paths::inspect(into, true);
        if (destination.error != paths::path_error::none || destination.present)
            return std::format("The {} staging folder is unsafe or already exists.", label);
        const auto reserve = (std::max)(limits.reserve_bytes,
            expanded / 100 * limits.reserve_percent + (expanded % 100 * limits.reserve_percent + 99) / 100);
        if (!space_for(destination.existing, expanded, reserve))
            return std::format("There is not enough free disk space to unpack the {} and keep the disk reserve.", label);
        const auto parent = paths::ensure_directory(destination.path.parent_path());
        if (!parent.directory || parent.error != paths::path_error::none)
            return std::format("Could not create the {} parent folder.", label);
        const auto staging = parent.path / destination.path.filename();
        if (!CreateDirectoryW(paths::extended(staging).c_str(), nullptr))
            return std::format("Could not create the {} staging folder.", label);
        auto cleanup = utils::finally([&]
        {
            std::error_code ignored;
            fs::remove_all(staging, ignored);
        });
        const auto root = paths::inspect(staging);
        if (!root.directory || root.error != paths::path_error::none) return std::format("The {} staging folder is unsafe.", label);

        auto remaining = expanded;
        for (mz_uint index = 0; index < count; ++index)
        {
            const auto& entry = entries[index];
            if (cancelled && cancelled()) return "cancelled";
            if (!space_for(root.path, entry.size, reserve))
                return explain("reached the disk free space reserve");
            if (entry.directory)
            {
                const auto target = paths::relative_child(root.path, entry.relative);
                if (!target || !paths::ensure_directory(*target).directory)
                    return std::format("Could not create a {} directory.", label);
                continue;
            }
            const auto output = create_output(root.path, entry.relative);
            if (!output.file) return std::format("Could not create {} while unpacking the {}.", entry.name, label);
            zip_sink sink{output, entry.size, remaining, reserve, cancelled};
            if (!zip.extract(index, write_to_file, &sink) || sink.remaining != 0)
            {
                if (cancelled && cancelled()) return "cancelled";
                if (sink.disk_full) return explain("reached the disk free space reserve");
                return std::format("Could not unpack {} from the {}.", entry.name, label);
            }
        }
        if (!space_for(root.path, 0, reserve)) return explain("reached the disk free space reserve");
        cleanup.cancel();
        return {};
    }
}
