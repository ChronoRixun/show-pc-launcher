#include "std_include.hpp"
#include "update_notice.hpp"
#include "part_manifest.hpp"

#include <rapidjson/writer.h>

namespace update_notice
{
    namespace
    {
        constexpr std::size_t maximum_entry = 1024;
        constexpr std::int64_t play_gap_ms = 30ll * 60 * 1000;
        constexpr std::int64_t home_gap_ms = 10ll * 1000;

        std::int64_t recent_deadline(std::int64_t at, std::int64_t now, std::int64_t gap)
        {
            return at > 0 && at <= now && now - at < gap ? at + gap : 0;
        }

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

    std::string declined_key(const std::string_view game)
    {
        return std::string(game) + "-update-declined";
    }

    bool declined(const std::string_view version, const std::string_view declined)
    {
        return !version.empty() && parts::is_version(declined) && parts::is_version(version) &&
            release_channel::compare(version, declined) <= 0;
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

    std::optional<std::string> cache_write(const entry& value, const bool has_offer, const bool unpublished)
    {
        if (!has_offer && !unpublished && value.needs_launcher.empty()) return std::nullopt;
        return serialize(value);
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

    std::int64_t check_window::play_after(const std::int64_t now, const std::optional<entry>& cached) const
    {
        return std::max(recent_deadline(last_attempt, now, play_gap_ms),
            cached ? recent_deadline(cached->checked_at, now, play_gap_ms) : 0);
    }

    bool check_window::home_due(const std::int64_t now) const
    {
        return !recent_deadline(last_attempt, now, home_gap_ms);
    }

    std::string held(const std::string_view newest, const std::string_view active)
    {
        if (active.empty()) return std::string(newest);
        return std::string(newest.empty() || release_channel::compare(active, newest) > 0 ? active : newest);
    }

    std::string_view channel_phase(const std::string_view offered, const std::string_view newest,
                                  const std::string_view active, std::string* displayed)
    {
        const auto have = held(newest, active);
        if (displayed) *displayed = offered;
        if (have.empty() || release_channel::compare(offered, have) > 0) return "available";
        if (!active.empty() && release_channel::compare(newest, active) > 0)
        {
            if (displayed) *displayed = newest;
            return "ready";
        }
        return "up-to-date";
    }

    notice classify(const std::optional<entry>& usable, const local& here)
    {
        if (here.active.empty()) return {};
        const auto have = held(here.newest, here.active);
        const auto offered = [&](const std::string_view version)
        {
            return !version.empty() && release_channel::compare(version, have) > 0 && !declined(version, here.declined);
        };
        const bool waiting = usable && !usable->needs_launcher.empty();
        const bool outgrown = waiting && !needs_newer_launcher(*usable, here.running_launcher);
        if (usable && !waiting && offered(usable->version)) return {"available", usable->version, {}, usable->size};
        if (!here.newest.empty() && release_channel::compare(here.newest, here.active) > 0 && !declined(here.newest, here.declined))
            return {"ready", std::string(here.newest), {}, 0};
        if (waiting && !outgrown && offered(usable->version)) return {"needsLauncher", usable->version, usable->needs_launcher, 0};
        return {};
    }

    std::int64_t now_ms()
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
    }
}
