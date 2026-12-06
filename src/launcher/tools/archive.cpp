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

        std::uint32_t zip_u32(const unsigned char* bytes)
        {
            return zip_u16(bytes) | (static_cast<std::uint32_t>(zip_u16(bytes + 2)) << 16);
        }

        std::uint64_t zip_u64(const unsigned char* bytes)
        {
            return zip_u32(bytes) | (static_cast<std::uint64_t>(zip_u32(bytes + 4)) << 32);
        }

        bool read_zip(FILE* file, std::uint64_t offset, std::span<unsigned char> bytes)
        {
            return _fseeki64(file, static_cast<std::int64_t>(offset), SEEK_SET) == 0 &&
                fread(bytes.data(), 1, bytes.size(), file) == bytes.size();
        }

        zip_open preflight_zip(FILE* file, std::uint64_t size, const zip_limits& limits)
        {
            constexpr std::size_t end_size = 22, locator_size = 20, end64_size = 56;
            constexpr std::uint32_t end_signature = 0x06054b50, locator_signature = 0x07064b50,
                end64_signature = 0x06064b50;
            if (size < end_size) return zip_open::invalid;
            std::vector<unsigned char> tail(static_cast<std::size_t>((std::min)(size, 65535ull + end_size)));
            const auto tail_offset = size - tail.size();
            if (!read_zip(file, tail_offset, tail)) return zip_open::invalid;
            auto index = tail.size() - end_size;
            // Use the same last signature as miniz, including when the comment contains signatures.
            while (zip_u32(tail.data() + index) != end_signature)
            {
                if (index == 0) return zip_open::invalid;
                --index;
            }
            const auto end = tail.data() + index;
            const auto end_offset = tail_offset + index;
            if (zip_u16(end + 4) || zip_u16(end + 6) || zip_u16(end + 20) > size - end_offset - end_size)
                return zip_open::invalid;

            std::uint64_t disk_entries = zip_u16(end + 8), entries = zip_u16(end + 10);
            std::uint64_t directory_size = zip_u32(end + 12), directory_offset = zip_u32(end + 16);
            auto directory_end = end_offset;
            std::array<unsigned char, locator_size> locator{};
            if (end_offset >= locator.size() && !read_zip(file, end_offset - locator.size(), locator))
                return zip_open::invalid;
            if (zip_u32(locator.data()) == locator_signature)
            {
                const auto locator_offset = end_offset - locator.size();
                if (locator_offset < end64_size || zip_u32(locator.data() + 4) || zip_u32(locator.data() + 16) != 1)
                    return zip_open::invalid;
                const auto locator_target = zip_u64(locator.data() + 8);
                // Miniz first checks the fixed-size record next to the locator (including when
                // offsets are relative to a ZIP with a prepended stub), then the explicit offset.
                std::array<unsigned char, end64_size> end64{};
                directory_end = locator_offset - end64.size();
                if (!read_zip(file, directory_end, end64)) return zip_open::invalid;
                if (zip_u32(end64.data()) != end64_signature)
                {
                    if (locator_target > directory_end || !read_zip(file, locator_target, end64) ||
                        zip_u32(end64.data()) != end64_signature) return zip_open::invalid;
                    directory_end = locator_target;
                }
                // Miniz rebases using the fixed trailer size; extensions are unsupported.
                if (zip_u64(end64.data() + 4) != 44 ||
                    zip_u64(end64.data() + 4) != locator_offset - directory_end - 12 ||
                    zip_u32(end64.data() + 16) || zip_u32(end64.data() + 20)) return zip_open::invalid;
                disk_entries = zip_u64(end64.data() + 24);
                entries = zip_u64(end64.data() + 32);
                directory_size = zip_u64(end64.data() + 40);
                directory_offset = zip_u64(end64.data() + 48);
                if (directory_size <= directory_end && directory_offset <= directory_end - directory_size &&
                    locator_target != directory_end && locator_target != directory_offset + directory_size)
                    return zip_open::invalid;
            }
            else if (disk_entries == UINT16_MAX || entries == UINT16_MAX ||
                     directory_size == UINT32_MAX || directory_offset == UINT32_MAX)
            {
                return zip_open::invalid;
            }

            if (disk_entries != entries) return zip_open::invalid;
            if (entries > limits.entries) return zip_open::too_many_entries;
            if (directory_size > limits.metadata_bytes) return zip_open::metadata_limit;
            if (directory_size > directory_end || directory_offset > directory_end - directory_size ||
                entries > directory_size / 46) return zip_open::invalid;
            return zip_open::success;
        }

        bool zip64_marker(const unsigned char* bytes)
        {
            return std::all_of(bytes, bytes + 4, [](unsigned char byte) { return byte == 0xff; });
        }

        // A local header's ZIP64 field may carry both sizes even when only one is flagged.
        bool zip64_extra(mz_zip_archive& archive, const mz_uint64 offset, const unsigned size, const unsigned values,
                         const bool local = false)
        {
            if (!size) return values == 0;
            std::array<unsigned char, 28> extra{};
            return values && (size == 4 + 8 * values || (local && size == 20)) && size <= extra.size() &&
                mz_zip_read_archive_data(&archive, offset, extra.data(), size) == size &&
                zip_u16(extra.data()) == 1 && zip_u16(extra.data() + 2) == size - 4;
        }

        std::optional<std::uint64_t> checked_data_start(FILE* file, const mz_zip_archive_file_stat& info,
                                                       std::string_view name, std::uint64_t archive_size)
        {
            std::array<unsigned char, 30> local{};
            if (info.m_local_header_ofs > archive_size || local.size() > archive_size - info.m_local_header_ofs ||
                !read_zip(file, info.m_local_header_ofs, local) || zip_u32(local.data()) != 0x04034b50 ||
                zip_u16(local.data() + 6) != info.m_bit_flag || zip_u16(local.data() + 8) != info.m_method ||
                zip_u16(local.data() + 26) != name.size()) return std::nullopt;
            const auto variable_start = info.m_local_header_ofs + local.size();
            const auto variable_size = name.size() + zip_u16(local.data() + 28);
            if (variable_size > archive_size - variable_start) return std::nullopt;
            std::vector<unsigned char> variable(variable_size);
            if (!read_zip(file, variable_start, variable) ||
                std::memcmp(variable.data(), name.data(), name.size()) != 0) return std::nullopt;
            std::uint64_t compressed = zip_u32(local.data() + 18), expanded = zip_u32(local.data() + 22);
            const bool need_compressed = compressed == UINT32_MAX, need_expanded = expanded == UINT32_MAX;
            if (need_compressed || need_expanded)
            {
                bool found{};
                for (auto offset = name.size(); offset + 4 <= variable.size();)
                {
                    const auto id = zip_u16(variable.data() + offset), size = zip_u16(variable.data() + offset + 2);
                    offset += 4;
                    if (size > variable.size() - offset) return std::nullopt;
                    if (id == 1)
                    {
                        // APPNOTE 4.5.3: values appear in fixed order (uncompressed, compressed,
                        // header offset, disk), each only when its header field is 0xFFFFFFFF,
                        // but a local header must carry BOTH sizes. A 16-byte or longer field
                        // therefore has the compressed size at +8. A shorter field holds only
                        // the flagged values, in the same order.
                        if (found) return std::nullopt;
                        found = true;
                        const auto field = variable.data() + offset;
                        if (size >= 16)
                        {
                            if (need_expanded) expanded = zip_u64(field);
                            if (need_compressed) compressed = zip_u64(field + 8);
                        }
                        else
                        {
                            if (size < 8u * (unsigned(need_expanded) + unsigned(need_compressed))) return std::nullopt;
                            if (need_expanded) expanded = zip_u64(field);
                            if (need_compressed) compressed = zip_u64(field + (need_expanded ? 8 : 0));
                        }
                    }
                    offset += size;
                }
                if (!found) return std::nullopt;
            }
            // Streaming writers leave zero sizes/CRC in the local header and use a data
            // descriptor. Nonzero declarations still have to match the central directory.
            const bool descriptor = (info.m_bit_flag & 8) != 0;
            if ((!descriptor || compressed) && compressed != info.m_comp_size) return std::nullopt;
            if ((!descriptor || expanded) && expanded != info.m_uncomp_size) return std::nullopt;
            const auto crc = zip_u32(local.data() + 14);
            if ((!descriptor || crc) && crc != info.m_crc32) return std::nullopt;
            const auto start = variable_start + variable_size;
            if (info.m_comp_size > archive_size - start) return std::nullopt;
            return start;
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

    zip_open zip_reader::open(const fs::path& source, const zip_limits& limits)
    {
        if (file_) return zip_open::invalid;
        const auto path = source.is_absolute() ? show23::input_paths::extended(source) : source.native();
        file_ = _wfsopen(path.c_str(), L"rb", _SH_DENYWR);
        if (!file_ || _fseeki64(file_, 0, SEEK_END) != 0) return zip_open::invalid;
        const auto size = _ftelli64(file_);
        if (size < 0) return zip_open::invalid;
        const auto preflight = preflight_zip(file_, size, limits);
        if (preflight != zip_open::success) return preflight;
        if (_fseeki64(file_, 0, SEEK_SET) != 0) return zip_open::invalid;
        opened_ = mz_zip_reader_init_cfile(&zip_, file_, size, 0);
        return opened_ ? zip_open::success : zip_open::invalid;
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
                    zip_u16(local.data() + 28), local_values, true)) return std::nullopt;
            std::string local_name(name.size(), '\0');
            if (mz_zip_read_archive_data(&zip_, info.m_local_header_ofs + local.size(),
                    local_name.data(), local_name.size()) != local_name.size() || local_name != name)
                return std::nullopt;
        }
        if (info.m_is_directory && info.m_uncomp_size != 0) return std::nullopt;
        auto relative = zip_path(name, info.m_is_directory != 0);
        if (!relative) return std::nullopt;
        return zip_entry{std::move(name), std::move(*relative), info.m_uncomp_size, info.m_is_directory != 0, info.m_comp_size};
    }

    bool zip_reader::extract(const mz_uint index, const mz_file_write_func callback, void* state,
                             const std::function<bool()>& cancelled)
    {
        if (cancelled && cancelled()) return false;
        mz_zip_archive_file_stat info{};
        const auto item = entry(index);
        if (!item || !mz_zip_reader_file_stat(&zip_, index, &info)) return false;
        const auto data_start = checked_data_start(file_, info, item->name, zip_.m_archive_size);
        if (!data_start) return false;
        // Check while consuming compressed input, even when deflate produces no output.
        // Enforce both the byte range and cumulative work independently of miniz. Header
        // rereads get a bounded allowance; payload reads cannot pass the declared extent.
        struct reader
        {
            mz_file_read_func read;
            void* opaque;
            const std::function<bool()>& cancelled;
            std::uint64_t header, start, compressed, consumed{}, header_remaining;
        };
        reader input{zip_.m_pRead, zip_.m_pIO_opaque, cancelled, info.m_local_header_ofs, *data_start,
            info.m_comp_size, 0, *data_start - info.m_local_header_ofs + (64ull << 10)};
        const auto restore = utils::finally([&] { zip_.m_pRead = input.read; zip_.m_pIO_opaque = input.opaque; });
        zip_.m_pIO_opaque = &input;
        zip_.m_pRead = [](void* opaque, mz_uint64 offset, void* data, size_t size) -> size_t
        {
            auto& input = *static_cast<reader*>(opaque);
            if (offset < input.header) return 0;
            const auto header_bytes = offset < input.start ? (std::min)(std::uint64_t(size), input.start - offset) : 0;
            const auto payload_bytes = size - header_bytes;
            const auto payload_offset = offset < input.start ? 0 : offset - input.start;
            if (header_bytes > input.header_remaining || payload_offset > input.compressed ||
                payload_bytes > input.compressed - payload_offset ||
                payload_bytes > input.compressed - input.consumed) return 0;
            input.header_remaining -= header_bytes;
            input.consumed += payload_bytes;
            size_t done{};
            while (done < size)
            {
                if (input.cancelled && input.cancelled()) return 0;
                const auto count = (std::min)(size - done, size_t(64 * 1024));
                if (input.read(input.opaque, offset + done, static_cast<char*>(data) + done, count) != count) return 0;
                done += count;
            }
            return done;
        };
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
        const auto opened = zip.open(source, limits);
        if (opened == zip_open::too_many_entries) return explain("contains too many entries");
        if (opened == zip_open::metadata_limit) return std::format("The {} central directory is too large.", label);
        if (opened != zip_open::success) return std::format("Could not open the {}.", label);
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
            if (!zip.extract(index, write_to_file, &sink, cancelled) || sink.remaining != 0)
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
