#include "std_include.hpp"
#include "archive.hpp"

#include <array>
#include <map>
#include <share.h>
#include <tomcrypt.h>
#include <utils/finally.hpp>
#include <utils/logger.hpp>
#include <utils/string.hpp>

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
            const std::function<void(std::uint64_t remaining)>& written;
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
            if (sink.written) sink.written(sink.total_remaining);
            return size;
        }

        bool valid_utf8(const std::string_view text)
        {
            return text.empty() || (text.size() <= INT_MAX &&
                MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0) > 0);
        }

        // Decodes with a Windows code page (CP437 never fails) or, for display, UTF-8 with
        // replacement characters.
        std::wstring widen(const std::string_view text, const UINT code_page)
        {
            if (text.empty() || text.size() > INT_MAX) return {};
            const auto size = MultiByteToWideChar(code_page, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
            if (size <= 0) return {};
            std::wstring result(static_cast<std::size_t>(size), L'\0');
            MultiByteToWideChar(code_page, 0, text.data(), static_cast<int>(text.size()), result.data(), size);
            return result;
        }

        // Returns the body of the first extra field with this id, if the extra block is well formed.
        std::optional<std::span<const unsigned char>> find_extra(const std::span<const unsigned char> extra, const unsigned id)
        {
            for (std::size_t offset = 0; offset + 4 <= extra.size();)
            {
                const auto field = zip_u16(extra.data() + offset), size = zip_u16(extra.data() + offset + 2);
                offset += 4;
                if (size > extra.size() - offset) return std::nullopt;
                if (field == id) return extra.subspan(offset, size);
                offset += size;
            }
            return std::nullopt;
        }

        constexpr unsigned utf8_flag = 0x800;

        // The UTF-8 form of a central directory name, or nothing for an invalid one. With the
        // UTF-8 flag the bytes must be UTF-8. Player archives otherwise use an Info-ZIP Unicode
        // Path field whose CRC matches the stored name, else keep a name that is already valid
        // UTF-8 (macOS and Linux tools omit the flag), else read the legacy code page CP437, the
        // ZIP default that WinRAR, 7-Zip and Windows use when a name fits the OEM code page.
        std::optional<std::string> decode_name(const std::string& raw, const unsigned flags,
                                               const std::span<const unsigned char> extra, const bool player)
        {
            if ((flags & utf8_flag) || !player) return valid_utf8(raw) ? std::optional(raw) : std::nullopt;
            if (const auto unicode = find_extra(extra, 0x7075); unicode && unicode->size() > 5 && (*unicode)[0] == 1 &&
                zip_u32(unicode->data() + 1) == mz_crc32(MZ_CRC32_INIT, reinterpret_cast<const unsigned char*>(raw.data()), raw.size()))
            {
                std::string name(reinterpret_cast<const char*>(unicode->data() + 5), unicode->size() - 5);
                if (valid_utf8(name)) return name;
            }
            if (valid_utf8(raw)) return raw;
            auto decoded = utils::string::convert(widen(raw, 437));
            if (decoded.empty()) return std::nullopt;
            return decoded;
        }

        // A best-effort reading of a name that decode_name refused, for messages only.
        std::string readable_name(const std::string& raw, const unsigned flags)
        {
            if (valid_utf8(raw)) return raw;
            return utils::string::convert(widen(raw, (flags & utf8_flag) ? CP_UTF8 : 437));
        }

        std::optional<std::string> raw_name(mz_zip_archive& zip, const mz_uint index)
        {
            const auto length = mz_zip_reader_get_filename(&zip, index, nullptr, 0);
            if (length <= 1) return std::nullopt;
            std::string name(length, '\0');
            if (mz_zip_reader_get_filename(&zip, index, name.data(), length) != length) return std::nullopt;
            name.pop_back();
            if (name.find('\0') != name.npos) return std::nullopt;
            return name;
        }

        bool central_extra(mz_zip_archive& zip, const mz_zip_archive_file_stat& info, const std::size_t name_size,
                           std::vector<unsigned char>& extra)
        {
            std::array<unsigned char, 46> central{};
            const auto offset = zip.m_central_directory_file_ofs + info.m_central_dir_ofs;
            if (mz_zip_read_archive_data(&zip, offset, central.data(), central.size()) != central.size() ||
                zip_u32(central.data()) != 0x02014b50 || zip_u16(central.data() + 28) != name_size) return false;
            extra.resize(zip_u16(central.data() + 30));
            return extra.empty() ||
                mz_zip_read_archive_data(&zip, offset + central.size() + name_size, extra.data(), extra.size()) == extra.size();
        }

        // WinZip AES: method 99 and a 7-byte 0x9901 field (version 1 or 2, "AE", strength 1-3,
        // real method stored or deflate).
        std::optional<aes_entry> aes_field(const std::span<const unsigned char> extra)
        {
            const auto field = find_extra(extra, 0x9901);
            if (!field || field->size() != 7) return std::nullopt;
            const auto version = zip_u16(field->data()), method = zip_u16(field->data() + 5);
            const unsigned strength = (*field)[4];
            if ((version != 1 && version != 2) || (*field)[2] != 'A' || (*field)[3] != 'E' || strength < 1 ||
                strength > 3 || (method != 0 && method != 8)) return std::nullopt;
            return aes_entry{version, strength, method};
        }

        unsigned aes_salt(const aes_entry& aes) { return 4 * aes.strength + 4; }
        unsigned aes_key_length(const aes_entry& aes) { return 8 * aes.strength + 8; }
        constexpr unsigned aes_overhead = 2 + 10; // password check value and authentication code

        struct crypto
        {
            int aes = -1, sha1 = -1;
        };

        const crypto& algorithms()
        {
            static const crypto result = []
            {
                crypto value;
                value.aes = register_cipher(&aes_desc);
                value.sha1 = register_hash(&sha1_desc);
                return value;
            }();
            return result;
        }

        bool same_bytes(const unsigned char* left, const unsigned char* right, const std::size_t size)
        {
            unsigned char difference{};
            for (std::size_t i = 0; i < size; ++i) difference |= left[i] ^ right[i];
            return difference == 0;
        }

        // Names in messages: printable, no direction overrides, at most 80 UTF-16 units.
        std::wstring printable(const std::wstring_view name)
        {
            constexpr std::size_t cap = 80;
            std::wstring result;
            for (std::size_t i = 0; i < name.size(); ++i)
            {
                const auto c = name[i];
                const bool high = c >= 0xd800 && c <= 0xdbff, low = c >= 0xdc00 && c <= 0xdfff;
                if (high && i + 1 < name.size() && name[i + 1] >= 0xdc00 && name[i + 1] <= 0xdfff)
                {
                    result += c;
                    result += name[++i];
                }
                else if (high || low) result += L'\ufffd';
                else if (c < 32 || (c >= 127 && c <= 159) || (c >= 0x200b && c <= 0x200f) ||
                         (c >= 0x2028 && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069) || c == 0xfeff) result += L'?';
                else result += c;
            }
            if (result.size() <= cap) return result;
            auto cut = cap - 1;
            if (result[cut - 1] >= 0xd800 && result[cut - 1] <= 0xdbff) --cut;
            result.resize(cut);
            return result + L'\u2026';
        }

        struct path_less
        {
            bool operator()(const fs::path& left, const fs::path& right) const
            {
                return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_LESS_THAN;
            }
        };
    }

    void wipe(void* data, const std::size_t size)
    {
        if (data && size) SecureZeroMemory(data, size);
    }

    secret::secret(const std::string_view value)
    {
        value_.reserve(value.size());
        value_.assign(value);
    }

    secret::~secret()
    {
        wipe();
    }

    secret::secret(secret&& other) noexcept
    {
        value_.reserve(other.value_.size());
        value_.assign(other.value_);
        other.wipe();
    }

    secret& secret::operator=(secret&& other) noexcept
    {
        if (this != &other)
        {
            wipe();
            value_.reserve(other.value_.size());
            value_.assign(other.value_);
            other.wipe();
        }
        return *this;
    }

    void secret::wipe()
    {
        archive::wipe(value_.data(), value_.capacity());
        value_.clear();
    }

    aes_key::~aes_key()
    {
        wipe(key.data(), key.size());
    }

    aes_key::aes_key(aes_key&& other) noexcept : index(other.index), length(other.length), key(other.key)
    {
        wipe(other.key.data(), other.key.size());
    }

    aes_key& aes_key::operator=(aes_key&& other) noexcept
    {
        if (this != &other)
        {
            index = other.index;
            length = other.length;
            key = other.key;
            wipe(other.key.data(), other.key.size());
        }
        return *this;
    }

    std::string display_name(const std::string_view name)
    {
        return utils::string::convert(printable(widen(name, CP_UTF8)));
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

    bool zip_reader::has_name(const char* name)
    {
        return mz_zip_reader_locate_file(&zip_, name, nullptr, 0) >= 0;
    }

    std::optional<zip_entry> zip_reader::entry(const mz_uint index, const bool plain_files_only, entry_issue* issue,
                                               const entry_options options)
    {
        const auto refuse = [&](const entry_problem problem, const std::string& name = {}) -> std::optional<zip_entry>
        {
            if (issue) *issue = {problem, display_name(name)};
            return std::nullopt;
        };
        mz_zip_archive_file_stat info{};
        if (!mz_zip_reader_file_stat(&zip_, index, &info)) return refuse(entry_problem::unsafe);
        auto raw = raw_name(zip_, index);
        if (!raw) return refuse(entry_problem::unsafe);
        std::vector<unsigned char> extra;
        if (!central_extra(zip_, info, raw->size(), extra)) return refuse(entry_problem::unsafe, readable_name(*raw, info.m_bit_flag));
        auto decoded = decode_name(*raw, info.m_bit_flag, extra, options.player_names);
        if (!decoded) return refuse(entry_problem::unsafe, readable_name(*raw, info.m_bit_flag));
        auto name = std::move(*decoded);
        // Windows PowerShell 5.1 writes '\' between folders. Normalise before every check.
        if (options.player_names) std::ranges::replace(name, '\\', '/');

        std::optional<aes_entry> aes;
        if (info.m_bit_flag & 0x40) return refuse(entry_problem::unsupported, name);
        if (info.m_method == 99)
        {
            aes = aes_field(extra);
            if (!(info.m_bit_flag & 1) || !aes) return refuse(entry_problem::unsupported, name);
            if (!options.allow_aes || plain_files_only) return refuse(entry_problem::encrypted, name);
            const auto overhead = std::uint64_t(aes_salt(*aes)) + aes_overhead;
            if (info.m_is_directory || info.m_comp_size < overhead ||
                (aes->method == 0 && info.m_uncomp_size != info.m_comp_size - overhead)) return refuse(entry_problem::unsafe, name);
        }
        else if (info.m_bit_flag & 1) return refuse(entry_problem::zipcrypto, name);
        else if (!info.m_is_supported) return refuse(entry_problem::unsupported, name);

        // A '\'-separated folder entry has no trailing '/' in the stored name, so miniz sees a file.
        const bool directory = info.m_is_directory ||
            (options.player_names && !aes && name.ends_with('/') && raw->ends_with('\\') && info.m_uncomp_size == 0);
        const auto unix_type = (info.m_external_attr >> 16) & 0170000u;
        if (info.m_external_attr & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE | 8)) return refuse(entry_problem::unsafe, name);
        if ((info.m_version_made_by >> 8) == 3 && unix_type != 0 &&
            unix_type != (directory ? 0040000u : 0100000u)) return refuse(entry_problem::unsafe, name);
        if (plain_files_only)
        {
            std::array<unsigned char, 46> central{};
            std::array<unsigned char, 30> local{};
            const auto central_offset = zip_.m_central_directory_file_ofs + info.m_central_dir_ofs;
            if (directory || info.m_is_encrypted || (info.m_method != 0 && info.m_method != 8) ||
                (unix_type && unix_type != 0100000u) ||
                (info.m_external_attr & FILE_ATTRIBUTE_DIRECTORY) ||
                mz_zip_read_archive_data(&zip_, central_offset, central.data(), central.size()) != central.size() ||
                mz_zip_read_archive_data(&zip_, info.m_local_header_ofs, local.data(), local.size()) != local.size() ||
                zip_u16(central.data() + 34) ||
                local[0] != 'P' || local[1] != 'K' || local[2] != 3 || local[3] != 4 ||
                zip_u16(local.data() + 6) != info.m_bit_flag || zip_u16(local.data() + 8) != info.m_method ||
                zip_u16(local.data() + 26) != raw->size()) return refuse(entry_problem::unsafe, name);
            const unsigned central_values = zip64_marker(central.data() + 24) +
                zip64_marker(central.data() + 20) + zip64_marker(central.data() + 42);
            const unsigned local_values = zip64_marker(local.data() + 22) + zip64_marker(local.data() + 18);
            if (!zip64_extra(zip_, central_offset + central.size() + raw->size(), zip_u16(central.data() + 30), central_values) ||
                !zip64_extra(zip_, info.m_local_header_ofs + local.size() + raw->size(),
                    zip_u16(local.data() + 28), local_values, true)) return refuse(entry_problem::unsafe, name);
            std::string local_name(raw->size(), '\0');
            if (mz_zip_read_archive_data(&zip_, info.m_local_header_ofs + local.size(),
                    local_name.data(), local_name.size()) != local_name.size() || local_name != *raw)
                return refuse(entry_problem::unsafe, name);
        }
        if (directory && info.m_uncomp_size != 0) return refuse(entry_problem::unsafe, name);
        auto relative = zip_path(name, directory);
        if (!relative) return refuse(entry_problem::unsafe, name);
        return zip_entry{std::move(name), std::move(*relative), info.m_uncomp_size, directory, info.m_comp_size, aes, info.m_method};
    }

    aes_check zip_reader::unlock(const mz_uint index, const std::string_view password, aes_key& key,
                                 const std::function<bool()>& cancelled)
    {
        mz_zip_archive_file_stat info{};
        const auto raw = raw_name(zip_, index);
        std::vector<unsigned char> extra;
        if (!raw || !mz_zip_reader_file_stat(&zip_, index, &info) || !central_extra(zip_, info, raw->size(), extra))
            return aes_check::damaged;
        const auto aes = aes_field(extra);
        if (info.m_method != 99 || !(info.m_bit_flag & 1) || !aes) return aes_check::damaged;
        const auto salt_size = aes_salt(*aes), key_size = aes_key_length(*aes);
        const auto data_start = checked_data_start(file_, info, *raw, zip_.m_archive_size);
        if (!data_start || info.m_comp_size < salt_size + aes_overhead) return aes_check::damaged;
        if (password.empty() || password.size() > 1024) return aes_check::wrong_password;
        const auto& crypto = algorithms();
        if (crypto.aes < 0 || crypto.sha1 < 0) return aes_check::damaged;

        std::array<unsigned char, 18> header{};
        if (!read_zip(file_, *data_start, std::span(header.data(), salt_size + 2))) return aes_check::damaged;
        std::array<unsigned char, 66> derived{};
        const auto clear = utils::finally([&] { wipe(derived.data(), derived.size()); });
        unsigned long derived_size = 2 * key_size + 2;
        if (pkcs_5_alg2(reinterpret_cast<const unsigned char*>(password.data()), static_cast<unsigned long>(password.size()),
                header.data(), salt_size, 1000, crypto.sha1, derived.data(), &derived_size) != CRYPT_OK ||
            derived_size != 2 * key_size + 2) return aes_check::damaged;
        if (!same_bytes(derived.data() + 2 * key_size, header.data() + salt_size, 2)) return aes_check::wrong_password;

        // Authenticate the whole ciphertext before any of it is decrypted.
        const auto cipher_start = *data_start + salt_size + 2;
        const auto cipher_size = info.m_comp_size - salt_size - aes_overhead;
        hmac_state mac{};
        const auto clear_mac = utils::finally([&] { wipe(&mac, sizeof(mac)); });
        if (hmac_init(&mac, crypto.sha1, derived.data() + key_size, key_size) != CRYPT_OK) return aes_check::damaged;
        std::vector<unsigned char> buffer(64 * 1024);
        for (std::uint64_t done = 0; done < cipher_size;)
        {
            if (cancelled && cancelled()) return aes_check::cancelled;
            const auto count = static_cast<std::size_t>((std::min)(std::uint64_t(buffer.size()), cipher_size - done));
            if (!read_zip(file_, cipher_start + done, std::span(buffer.data(), count)) ||
                hmac_process(&mac, buffer.data(), static_cast<unsigned long>(count)) != CRYPT_OK) return aes_check::damaged;
            done += count;
        }
        std::array<unsigned char, 20> computed{};
        std::array<unsigned char, 10> stored{};
        unsigned long computed_size = static_cast<unsigned long>(computed.size());
        if (hmac_done(&mac, computed.data(), &computed_size) != CRYPT_OK || computed_size != computed.size() ||
            !read_zip(file_, cipher_start + cipher_size, stored) || !same_bytes(computed.data(), stored.data(), stored.size()))
            return aes_check::damaged;
        key.index = index;
        key.length = key_size;
        std::memcpy(key.key.data(), derived.data(), key_size);
        return aes_check::ok;
    }

    bool zip_reader::extract_aes(const mz_uint index, const mz_zip_archive_file_stat& info, const zip_entry& item,
                                 const std::string_view raw, const mz_file_write_func callback, void* state,
                                 const std::function<bool()>& cancelled, const aes_key& key)
    {
        const auto& aes = *item.aes;
        const auto& crypto = algorithms();
        if (key.index != index || key.length != aes_key_length(aes) || crypto.aes < 0) return false;
        const auto data_start = checked_data_start(file_, info, raw, zip_.m_archive_size);
        if (!data_start) return false;
        const auto salt_size = aes_salt(aes);
        const auto cipher_start = *data_start + salt_size + 2;
        const auto cipher_size = info.m_comp_size - salt_size - aes_overhead;

        // WinZip AES-CTR: a 128-bit little-endian counter that starts at 1.
        std::array<unsigned char, 16> counter{1};
        symmetric_CTR ctr{};
        const auto clear = utils::finally([&] { ctr_done(&ctr); wipe(&ctr, sizeof(ctr)); });
        if (ctr_start(crypto.aes, counter.data(), key.key.data(), static_cast<int>(key.length), 0,
                CTR_COUNTER_LITTLE_ENDIAN, &ctr) != CRYPT_OK) return false;

        mz_stream inflater{};
        bool inflating = aes.method == 8, finished = aes.method == 0;
        if (inflating && mz_inflateInit2(&inflater, -MZ_DEFAULT_WINDOW_BITS) != MZ_OK) return false;
        const auto end_inflate = utils::finally([&] { if (inflating) mz_inflateEnd(&inflater); });

        std::vector<unsigned char> input(64 * 1024), output(64 * 1024);
        const auto clear_buffers = utils::finally([&] { wipe(input.data(), input.size()); wipe(output.data(), output.size()); });
        std::uint64_t written{};
        mz_ulong crc = MZ_CRC32_INIT;
        const auto emit = [&](const unsigned char* bytes, const std::size_t size)
        {
            if (!size) return true;
            if (size > item.size - written || callback(state, written, bytes, size) != size) return false;
            crc = mz_crc32(crc, bytes, size);
            written += size;
            return true;
        };

        for (std::uint64_t done = 0; done < cipher_size;)
        {
            if (cancelled && cancelled()) return false;
            const auto count = static_cast<std::size_t>((std::min)(std::uint64_t(input.size()), cipher_size - done));
            if (!read_zip(file_, cipher_start + done, std::span(input.data(), count)) ||
                ctr_decrypt(input.data(), input.data(), static_cast<unsigned long>(count), &ctr) != CRYPT_OK) return false;
            done += count;
            if (!inflating)
            {
                if (!emit(input.data(), count)) return false;
                continue;
            }
            if (finished) return false; // data after the end of the deflate stream
            inflater.next_in = input.data();
            inflater.avail_in = static_cast<unsigned>(count);
            while (inflater.avail_in && !finished)
            {
                inflater.next_out = output.data();
                inflater.avail_out = static_cast<unsigned>(output.size());
                const auto status = mz_inflate(&inflater, MZ_NO_FLUSH);
                if (status != MZ_OK && status != MZ_STREAM_END && status != MZ_BUF_ERROR) return false;
                if (!emit(output.data(), output.size() - inflater.avail_out)) return false;
                finished = status == MZ_STREAM_END;
                if (status == MZ_BUF_ERROR && inflater.avail_in) return false;
            }
            if (finished && inflater.avail_in) return false;
        }
        // Drain output the last input left in the window.
        while (inflating && !finished)
        {
            inflater.next_in = nullptr;
            inflater.avail_in = 0;
            inflater.next_out = output.data();
            inflater.avail_out = static_cast<unsigned>(output.size());
            const auto status = mz_inflate(&inflater, MZ_FINISH);
            if (status != MZ_OK && status != MZ_STREAM_END) return false;
            const auto produced = output.size() - inflater.avail_out;
            if (!emit(output.data(), produced)) return false;
            finished = status == MZ_STREAM_END;
            if (!finished && !produced) return false;
        }
        if (written != item.size) return false;
        // AE-2 leaves the CRC out; the authentication code already covered the data.
        return aes.version != 1 || crc == info.m_crc32;
    }

    bool zip_reader::extract(const mz_uint index, const mz_file_write_func callback, void* state,
                             const std::function<bool()>& cancelled, const aes_key* key, const entry_options options)
    {
        if (cancelled && cancelled()) return false;
        mz_zip_archive_file_stat info{};
        const auto item = entry(index, false, nullptr, options);
        const auto raw = raw_name(zip_, index);
        if (!item || !raw || !mz_zip_reader_file_stat(&zip_, index, &info)) return false;
        if (item->aes) return key && extract_aes(index, info, *item, *raw, callback, state, cancelled, *key);
        const auto data_start = checked_data_start(file_, info, *raw, zip_.m_archive_size);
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
        return extract_zip(source, into, limits, label, cancelled, {}, nullptr);
    }

    std::string extract_zip(const fs::path& source, const fs::path& into, const zip_limits& limits,
                            const std::string_view label, const std::function<bool()>& cancelled,
                            const extract_options& options, zip_failure* failure)
    {
        std::uint64_t needed{};
        const auto fail = [failure, &needed](std::string code, std::string text, std::string name = {})
        {
            if (failure) *failure = {std::move(code), std::move(name), needed};
            return text;
        };
        const auto explain = [label](std::string_view reason) { return std::format("The {} {}.", label, reason); };
        const auto quoted = [](const std::string& name) { return "\xE2\x80\x9C" + name + "\xE2\x80\x9D"; };
        zip_reader zip;
        const auto opened = zip.open(source, limits);
        if (opened == zip_open::too_many_entries) return fail("tooManyEntries", explain("contains too many entries"));
        if (opened == zip_open::metadata_limit)
            return fail("metadataLimit", std::format("The {} central directory is too large.", label));
        if (opened != zip_open::success)
        {
            // The ZIP library also refuses some sound ones of this size (docs/mods.md).
            std::error_code ignored;
            const auto size = fs::file_size(source, ignored);
            if (!ignored && size > 2ull * 1024 * 1024 * 1024)
                return fail("openLarge", std::format("Could not open the large {}. Unpack it and add the folder instead.", label));
            return fail("open", std::format("Could not open the {}.", label));
        }
        const auto count = zip.count();
        if (count > limits.entries) return fail("tooManyEntries", explain("contains too many entries"));

        // Names are decoded first; duplicates, case variants and a file used as a folder are
        // compared on the decoded paths. Folders whose names differ only in case merge, as Windows
        // and the game's overlay ignore case; files whose paths differ only in case are refused.
        enum class node { implied_directory, directory, file };
        std::map<fs::path, node, path_less> nodes;
        std::vector<std::pair<fs::path, fs::path>> merged;
        const auto merge = [&merged](const fs::path& kept, const fs::path& variant)
        {
            if (std::ranges::find(merged, std::pair{kept, variant}) == merged.end()) merged.emplace_back(kept, variant);
        };
        std::vector<zip_entry> entries;
        entries.reserve(count);
        std::uint64_t expanded{};
        bool encrypted{};
        for (mz_uint index = 0; index < count; ++index)
        {
            entry_issue issue;
            auto entry = zip.entry(index, false, &issue, options.entries);
            if (!entry)
            {
                switch (issue.problem)
                {
                case entry_problem::zipcrypto:
                    return fail("zipCrypto", "This ZIP uses old ZipCrypto encryption, which is not safe. "
                        "Re-zip it with AES-256 in 7-Zip or WinRAR.", issue.name);
                case entry_problem::encrypted:
                    return fail("encrypted", std::format("The {} is password-protected.", label), issue.name);
                case entry_problem::unsupported:
                    return fail("unsupportedEntry", std::format("The {} stores {} with a method the launcher can't read.",
                        label, quoted(issue.name)), issue.name);
                default:
                    if (issue.name.empty()) return fail("unsafeEntry", explain("contains an invalid or unsafe entry"));
                    return fail("unsafeEntry", std::format("The {} contains a file or folder name the launcher can't use safely: {}.",
                        label, quoted(issue.name)), issue.name);
                }
            }
            if (entry->size > limits.file_bytes) return fail("fileTooLarge", std::format("A file in the {} is too large.", label));
            if (entry->size > limits.total_bytes - expanded) return fail("tooMuchData", explain("would expand to too much data"));
            const auto duplicate = [&] {
                const auto name = display_name(entry->name);
                return fail("duplicateEntry", std::format("The {} contains {} more than once.", label, quoted(name)), name);
            };
            const auto kind = entry->directory ? node::directory : node::file;
            const auto [at, inserted] = nodes.try_emplace(entry->relative, kind);
            if (!inserted)
            {
                if (kind == node::file || at->second == node::file) return duplicate();
                if (at->first != entry->relative) merge(at->first, entry->relative);
                at->second = kind;
            }
            for (auto parent = entry->relative.parent_path(); !parent.empty(); parent = parent.parent_path())
            {
                const auto [folder, added] = nodes.try_emplace(parent, node::implied_directory);
                if (added) continue;
                if (folder->second == node::file) return duplicate();
                if (folder->first != parent) merge(folder->first, parent);
                break;
            }
            encrypted |= entry->aes.has_value();
            expanded += entry->size;
            entries.push_back(std::move(*entry));
        }
        if (!merged.empty())
        {
            // ZIP-relative names only, in their printable form.
            const auto shown = [&](const fs::path& folder)
            {
                return quoted(display_name(utils::string::path_to_utf8(folder.generic_wstring())));
            };
            constexpr std::size_t listed = 5;
            std::string names;
            for (std::size_t i = 0; i < merged.size() && i < listed; ++i)
                names += std::format("{}{} with {}", i ? ", " : "", shown(merged[i].first), shown(merged[i].second));
            if (merged.size() > listed) names += std::format(" and {} more", merged.size() - listed);
            utils::logger::write("{}: merged folders whose names differ only in case: {} names ({})", label, merged.size() * 2, names);
        }

        // Every encrypted entry is checked against the password and authenticated before any
        // folder is created or any decrypted byte is used.
        std::vector<aes_key> keys;
        if (encrypted)
        {
            if (!options.password || options.password->empty())
                return fail("passwordRequired", std::format("The {} is password-protected. Enter its password.", label));
            // The page sends UTF-8. Some tools encode a non-ASCII password in the ANSI or OEM code page.
            std::vector<secret> candidates;
            candidates.emplace_back(options.password->view());
            const auto text = options.password->view();
            if (std::ranges::any_of(text, [](const char c) { return static_cast<unsigned char>(c) >= 0x80; }))
            {
                auto wide = widen(text, CP_UTF8);
                for (const UINT code_page : {CP_ACP, CP_OEMCP})
                {
                    const auto size = WideCharToMultiByte(code_page, WC_NO_BEST_FIT_CHARS, wide.data(), static_cast<int>(wide.size()),
                        nullptr, 0, nullptr, nullptr);
                    if (size <= 0) continue;
                    std::string bytes(static_cast<std::size_t>(size), '\0');
                    BOOL lossy{};
                    WideCharToMultiByte(code_page, WC_NO_BEST_FIT_CHARS, wide.data(), static_cast<int>(wide.size()), bytes.data(), size,
                        nullptr, &lossy);
                    if (!lossy && std::ranges::none_of(candidates, [&](const secret& seen) { return seen.view() == bytes; }))
                        candidates.emplace_back(bytes);
                    wipe(bytes.data(), bytes.size());
                }
                wipe(wide.data(), wide.size() * sizeof(wchar_t));
            }
            for (mz_uint index = 0; index < count; ++index)
            {
                if (!entries[index].aes) continue;
                auto result = aes_check::wrong_password;
                aes_key key;
                for (const auto& candidate : candidates)
                {
                    const auto check = zip.unlock(index, candidate.view(), key, cancelled);
                    if (check == aes_check::ok || check == aes_check::cancelled) { result = check; break; }
                    if (check == aes_check::damaged) result = check;
                }
                if (result == aes_check::cancelled || (cancelled && cancelled())) return fail("cancelled", "cancelled");
                if (result == aes_check::wrong_password) return fail("wrongPassword", "The password is wrong.");
                if (result == aes_check::damaged)
                {
                    const auto name = display_name(entries[index].name);
                    return fail("damaged", std::format("{} in the {} failed its integrity check. The ZIP is damaged or was changed.",
                        quoted(name), label), name);
                }
                keys.push_back(std::move(key));
            }
        }

        const auto destination = paths::inspect(into, true);
        if (destination.error != paths::path_error::none || destination.present)
            return fail("staging", std::format("The {} staging folder is unsafe or already exists.", label));
        const auto reserve = (std::max)(limits.reserve_bytes,
            expanded / 100 * limits.reserve_percent + (expanded % 100 * limits.reserve_percent + 99) / 100);
        needed = expanded > UINT64_MAX - reserve ? UINT64_MAX : expanded + reserve;
        if (!space_for(destination.existing, expanded, reserve))
            return fail("diskSpace", std::format("There is not enough free disk space to unpack the {} and keep the disk reserve.", label));
        const auto parent = paths::ensure_directory(destination.path.parent_path());
        if (!parent.directory || parent.error != paths::path_error::none)
            return fail("staging", std::format("Could not create the {} parent folder.", label));
        const auto staging = parent.path / destination.path.filename();
        if (!CreateDirectoryW(paths::extended(staging).c_str(), nullptr))
            return fail("staging", std::format("Could not create the {} staging folder.", label));
        auto cleanup = utils::finally([&]
        {
            std::error_code ignored;
            fs::remove_all(staging, ignored);
        });
        const auto root = paths::inspect(staging);
        if (!root.directory || root.error != paths::path_error::none)
            return fail("staging", std::format("The {} staging folder is unsafe.", label));

        auto remaining = expanded;
        std::uint64_t reported{};
        const std::function<void(std::uint64_t)> written = !options.progress ? std::function<void(std::uint64_t)>{} :
            [&](const std::uint64_t left)
            {
                const auto done = expanded - left;
                if (left && done - reported < 8ull * 1024 * 1024) return;
                reported = done;
                options.progress(done, expanded);
            };
        auto key = keys.begin();
        for (mz_uint index = 0; index < count; ++index)
        {
            const auto& entry = entries[index];
            const auto name = display_name(entry.name);
            if (cancelled && cancelled()) return fail("cancelled", "cancelled");
            if (!space_for(root.path, entry.size, reserve))
                return fail("diskSpace", explain("reached the disk free space reserve"));
            if (entry.directory)
            {
                const auto target = paths::relative_child(root.path, entry.relative);
                if (!target || !paths::ensure_directory(*target).directory)
                    return fail("create", std::format("Could not create {} while unpacking the {}.", quoted(name), label), name);
                continue;
            }
            const auto output = create_output(root.path, entry.relative);
            if (!output.file) return fail("create", std::format("Could not create {} while unpacking the {}.", quoted(name), label), name);
            zip_sink sink{output, entry.size, remaining, reserve, cancelled, written};
            const aes_key* entry_key = entry.aes ? &*key++ : nullptr;
            if (!zip.extract(index, write_to_file, &sink, cancelled, entry_key, options.entries) || sink.remaining != 0)
            {
                if (cancelled && cancelled()) return fail("cancelled", "cancelled");
                if (sink.disk_full) return fail("diskSpace", explain("reached the disk free space reserve"));
                return fail("unpack", std::format("Could not unpack {} from the {}.", quoted(name), label), name);
            }
        }
        if (!space_for(root.path, 0, reserve)) return fail("diskSpace", explain("reached the disk free space reserve"));
        cleanup.cancel();
        return {};
    }
}
