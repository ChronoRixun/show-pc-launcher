#include "std_include.hpp"
#include "update_notice.hpp"
#include "part_manifest.hpp"

#include <rapidjson/writer.h>

namespace update_notice
{
    namespace
    {
        constexpr std::size_t maximum_entry = 1024;

        bool exact_keys(const rapidjson::Value& object)
        {
            constexpr std::string_view keys[]{"channel", "version", "needsLauncher", "size", "checkedAt"};
            if (!object.IsObject() || object.MemberCount() != std::size(keys)) return false;
            for (const auto key : keys)
                if (!object.HasMember(rapidjson::StringRef(key.data(), static_cast<rapidjson::SizeType>(key.size()))))
                    return false;
            return true;
        }

        std::optional<std::string> version_field(const rapidjson::Value& value)
        {
            if (!value.IsString()) return std::nullopt;
            std::string text(value.GetString(), value.GetStringLength());
            if (!text.empty() && !parts::is_version(text)) return std::nullopt;
            return text;
        }
    }

    std::string key(const std::string_view game)
    {
        return std::string(game) + "-update-check";
    }

    std::string serialize(const entry& value)
    {
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
        const auto text = [&](const std::string_view item)
        {
            writer.String(item.data(), static_cast<rapidjson::SizeType>(item.size()));
        };
        writer.StartObject();
        writer.Key("channel");
        text(release_channel::channel_name(value.channel));
        writer.Key("version");
        text(value.version);
        writer.Key("needsLauncher");
        text(value.needs_launcher);
        writer.Key("size");
        writer.Uint64(value.size);
        writer.Key("checkedAt");
        writer.Int64(value.checked_at);
        writer.EndObject();
        return {buffer.GetString(), buffer.GetSize()};
    }

    std::optional<entry> parse(const std::string_view text)
    {
        if (text.empty() || text.size() > maximum_entry || text.find('\0') != text.npos) return std::nullopt;
        rapidjson::Document doc;
        doc.Parse<rapidjson::kParseValidateEncodingFlag>(text.data(), text.size());
        if (doc.HasParseError() || !exact_keys(doc)) return std::nullopt;
        const auto& channel = doc["channel"];
        if (!channel.IsString()) return std::nullopt;
        const std::string_view name(channel.GetString(), channel.GetStringLength());
        if (name != "stable" && name != "beta") return std::nullopt;
        auto version = version_field(doc["version"]);
        auto needs = version_field(doc["needsLauncher"]);
        if (!version || !needs || (!needs->empty() && version->empty())) return std::nullopt;
        if (!doc["size"].IsUint64() || !doc["checkedAt"].IsInt64() || doc["checkedAt"].GetInt64() <= 0) return std::nullopt;
        return entry{release_channel::parse_channel(name), std::move(*version), std::move(*needs),
                     doc["size"].GetUint64(), doc["checkedAt"].GetInt64()};
    }

    bool needs_newer_launcher(const entry& cached, const std::string_view running_launcher)
    {
        return !cached.needs_launcher.empty() && (!parts::is_version(running_launcher) ||
            release_channel::compare(running_launcher, cached.needs_launcher) < 0);
    }

    bool should_check(const std::optional<entry>& cached, const release_channel::channel selected, const std::int64_t now_ms,
                      const bool offline, const bool forced, const std::string_view running_launcher)
    {
        if (offline) return false;
        if (forced || !cached || cached->channel != selected) return true;
        // The launcher was updated since: the set it waited for can be offered now.
        if (!cached->needs_launcher.empty() && !running_launcher.empty() && !needs_newer_launcher(*cached, running_launcher))
            return true;
        return cached->checked_at > now_ms || now_ms - cached->checked_at >= recheck_after_ms;
    }

    std::int64_t now_ms()
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
    }
}
