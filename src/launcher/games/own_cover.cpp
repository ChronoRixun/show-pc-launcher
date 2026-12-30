#include "own_cover.hpp"
#include "game.hpp"
#include "show26.hpp"
#include "show23/input_paths.hpp"

#include <utils/test_instance.hpp>
#include <versions/records.hpp>

namespace own_cover
{
    namespace
    {
        namespace fs = std::filesystem;
        constexpr std::size_t checksum_size = 64;

        bool known(std::string_view key)
        {
            return key == games::show23.key || key == show26::key ||
                (key == games::show20.key && games::show20_listed()) ||
                (key == games::show21.key && games::show21_listed()) ||
                (key == games::show22.key && games::show22_listed()) ||
                (key == games::show24.key && games::show24_listed()) ||
                (key == games::show24intl.key && games::show24intl_listed())
#ifdef LAUNCHER_UPDATE_FIXTURE
                || (key == games::fixture.key && utils::test_instance::active())
#endif
                ;
        }

        fs::path file(const fs::path& root, std::string_view key)
        {
            return root / "user" / "covers" / (std::string(key) + ".jpg");
        }
    }

    std::string_view route_key(std::string_view path)
    {
        constexpr std::string_view prefix = "/covers/";
        constexpr std::string_view suffix = ".jpg";
        if (!path.starts_with(prefix) || !path.ends_with(suffix)) return {};
        path.remove_prefix(prefix.size());
        path.remove_suffix(suffix.size());
        return known(path) ? path : std::string_view{};
    }

    bool valid_jpeg(std::string_view bytes)
    {
        if (bytes.size() > max_bytes || !bytes.starts_with("\xff\xd8\xff") || !bytes.ends_with("\xff\xd9"))
            return false;
        const auto byte = [&](std::size_t i) { return static_cast<unsigned char>(bytes[i]); };
        const auto word = [&](std::size_t i) { return 256 * byte(i) + byte(i + 1); };
        // Canvas emits baseline JPEG. Walk length-prefixed segments up to the first scan.
        bool frame = false;
        for (std::size_t i = 2; i + 4 <= bytes.size();)
        {
            if (byte(i) != 0xff) return false;
            const auto marker = byte(i + 1);
            const auto length = word(i + 2);
            if (length < 2 || i + 2 + length > bytes.size() - 2) return false;
            if (marker == 0xc0)
            {
                if (frame || length != 17 || byte(i + 4) != 8 || byte(i + 9) != 3) return false;
                const auto height = word(i + 5);
                const auto width = word(i + 7);
                if (!width || !height || width > 1024 || height > 1536 || width * 3 != height * 2) return false;
                frame = true;
            }
            else if (marker == 0xda)
                return frame && length == 12 && i + 2 + length < bytes.size() - 2;
            else if (marker != 0xdb && marker != 0xc4 && marker != 0xdd && marker != 0xfe &&
                     (marker < 0xe0 || marker > 0xef)) return false;
            i += 2 + length;
        }
        return false;
    }

    bool exists(const fs::path& root, std::string_view key)
    {
        if (!known(key)) return false;
        const auto target = file(root, key);
        if (!versions::plain_path(target)) return false;
        const auto attrs = GetFileAttributesW(show23::input_paths::extended(target).c_str());
        return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY);
    }

    bool save(const fs::path& root, std::string_view key, std::string_view bytes)
    {
        if (!known(key) || !valid_jpeg(bytes)) return false;
        const auto target = file(root, key);
        for (const auto& folder : {root / "user", target.parent_path()})
        {
            if (!versions::plain_path(folder, true)) return false;
            std::error_code error;
            fs::create_directory(folder, error);
            if (error) return false;
        }
        // Keep the checksum in the same atomic write. Only the JPEG reaches the page.
        const auto checksum = versions::sha256(bytes);
        if (checksum.size() != checksum_size) return false;
        // The writer creates a unique sibling and renames its own handle. Leave unknown leftovers alone.
        const auto parent = show23::input_paths::inspect(target.parent_path());
        return show23::input_paths::atomically_write(parent, target.filename(), std::string(bytes) + checksum);
    }

    std::string read(const fs::path& root, std::string_view key)
    {
        if (!known(key)) return {};
        auto record = versions::read_record(file(root, key), max_bytes + checksum_size);
        if (record.size() <= checksum_size) return {};
        const auto size = record.size() - checksum_size;
        const auto bytes = std::string_view(record).substr(0, size);
        if (!valid_jpeg(bytes) || versions::sha256(bytes) != record.substr(size)) return {};
        record.resize(size);
        return record;
    }

    bool remove(const fs::path& root, std::string_view key)
    {
        if (!known(key)) return false;
        const auto target = file(root, key);
        if (!versions::plain_path(target, true)) return false;
        if (DeleteFileW(show23::input_paths::extended(target).c_str())) return true;
        return GetLastError() == ERROR_FILE_NOT_FOUND;
    }
}
