#include "rapidjson_config.hpp"
#include <brand.hpp>
#include "properties.hpp"

#include "finally.hpp"

#include <rapidjson/document.h>
#include <rapidjson/prettywriter.h>
#include <rapidjson/stringbuffer.h>

#include "io.hpp"
#include "com.hpp"
#include "string.hpp"
#include "nt.hpp"
#include "flags.hpp"

namespace utils::properties
{
    namespace
    {
        std::filesystem::path get_properties_file()
        {
            static auto props = get_appdata_path() / "user" / "properties.json";
            return props;
        }

        rapidjson::Document load_properties()
        {
            rapidjson::Document default_doc{};
            default_doc.SetObject();

            std::string data{};
            const auto& props = get_properties_file();
            if (!io::read_file(props, &data))
            {
                return default_doc;
            }

            rapidjson::Document doc{};
            const rapidjson::ParseResult result = doc.Parse(data);

            if (!result || !doc.IsObject())
            {
                return default_doc;
            }

            return doc;
        }

        void store_properties(const rapidjson::Document& doc)
        {
            rapidjson::StringBuffer buffer{};
            rapidjson::PrettyWriter<rapidjson::StringBuffer, rapidjson::Document::EncodingType, rapidjson::ASCII<>>
                writer(buffer);
            doc.Accept(writer);

            const std::string json{ buffer.GetString(), buffer.GetLength() };

            const auto& props = get_properties_file();
            io::write_file(props, json);
        }
    }

    namespace
    {
        std::filesystem::path& portable_root()
        {
            static auto portable = nt::library{}.get_folder() / brand::portable_root;
            return portable;
        }
    }

    std::filesystem::path get_portable_root() { return portable_root(); }

    void set_portable_root(std::filesystem::path path) { portable_root() = std::move(path); }

    std::filesystem::path get_portable_marker()
    {
        return get_portable_root() / brand::portable_marker;
    }

    std::filesystem::path get_move_marker(const std::filesystem::path& root)
    {
        return root / "user" / "data-moved.marker";
    }

    std::filesystem::path get_local_root()
    {
        PWSTR path;
        if (!SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &path)))
        {
            throw std::runtime_error("Failed to read APPDATA path!");
        }

        auto _ = finally([&path]
        {
            CoTaskMemFree(path);
        });

#ifdef DEBUG
        static auto appdata = std::filesystem::path(path) / brand::appdata_folder;
#else
        static auto appdata = std::filesystem::path(path) / brand::appdata_folder;
#endif
        return appdata;
    }

    bool is_portable()
    {
        // Decided once: the data root must not move mid-process.
        static const bool portable = []
        {
            if (flags::has_flag("portable")) return true;
            std::error_code ec;
            return std::filesystem::exists(get_portable_marker(), ec);
        }();
        return portable;
    }

    std::filesystem::path get_appdata_path()
    {
        // Portable writes launcher data next to the exe instead of %LOCALAPPDATA%
        return is_portable() ? get_portable_root() : get_local_root();
    }

    std::unique_lock<named_mutex> lock()
    {
        static named_mutex mutex{brand::properties_mutex};
        std::unique_lock lock{mutex};
        return lock;
    }

    std::optional<std::string> load(const std::string& name)
    {
        const auto _ = lock();
        const auto doc = load_properties();

        if (!doc.HasMember(name))
        {
            return {};
        }

        const auto& value = doc[name];
        if (!value.IsString())
        {
            return {};
        }

        return { std::string{ value.GetString(), value.GetStringLength() } };
    }

    void store(const std::string& name, const std::string& value)
    {
        const auto _ = lock();
        auto doc = load_properties();

        while (doc.HasMember(name))
        {
            doc.RemoveMember(name);
        }

        rapidjson::Value key{};
        key.SetString(name, doc.GetAllocator());

        rapidjson::Value member{};
        member.SetString(value, doc.GetAllocator());

        doc.AddMember(key, member, doc.GetAllocator());

        store_properties(doc);
    }
}
