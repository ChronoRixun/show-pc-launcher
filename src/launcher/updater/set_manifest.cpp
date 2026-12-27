#include "std_include.hpp"
#include "set_manifest.hpp"
#include "test_kit.hpp"

#include <initializer_list>
#include <unordered_set>
#include <rapidjson/prettywriter.h>

namespace set_manifest
{
    namespace
    {
        constexpr std::size_t maximum_manifest = 64 * 1024;
        constexpr std::uint64_t maximum_package = 8ull * 1024 * 1024 * 1024;

        bool object_has_keys(const rapidjson::Value& object, const std::initializer_list<std::string_view> keys)
        {
            if (!object.IsObject() || object.MemberCount() != keys.size()) return false;
            for (const auto key : keys)
            {
                std::size_t count = 0;
                for (auto member = object.MemberBegin(); member != object.MemberEnd(); ++member)
                    if (key == std::string_view(member->name.GetString(), member->name.GetStringLength())) ++count;
                if (count != 1) return false;
            }
            return true;
        }

        std::string_view field(const rapidjson::Value& value)
        {
            if (!value.IsString()) return {};
            return {value.GetString(), value.GetStringLength()};
        }

        bool valid_game(std::string_view key)
        {
            return !key.empty() && key.size() <= 32 && key.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789") == key.npos;
        }

        bool valid_asset(std::string_view name)
        {
            return name.size() > 4 && name.size() <= 128 && name.ends_with(".zip") && name.front() != '.' &&
                name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._+-") == name.npos;
        }

        bool valid_sha256(std::string_view hash)
        {
            return hash.size() == 64 && hash.find_first_not_of("0123456789abcdef") == hash.npos;
        }
    }

    std::optional<manifest> parse(const std::string_view json, std::string& error)
    {
        const auto invalid = [&error](const char* reason) -> std::optional<manifest>
        {
            error = reason;
            return std::nullopt;
        };
        error.clear();
        if (json.empty() || json.size() > maximum_manifest || json.find('\0') != json.npos)
            return invalid("The runtime set is empty, too large or contains a null byte.");

        rapidjson::Document doc;
        doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(json.data(), json.size());
        if (doc.HasParseError() || !doc.IsObject())
            return invalid("Expected a schema 1 runtime set with unique, known fields.");
        const auto capabilities = doc.FindMember("capabilities");
        const auto known_fields = capabilities == doc.MemberEnd()
            ? object_has_keys(doc, {"schema", "game", "version", "channel", "min_launcher", "parts"})
            : object_has_keys(doc, {"schema", "game", "version", "channel", "min_launcher", "parts", "capabilities"});
        if (!known_fields ||
            !doc["schema"].IsUint() || doc["schema"].GetUint() != 1)
            return invalid("Expected a schema 1 runtime set with unique, known fields.");

        const auto game = field(doc["game"]);
        const auto version = field(doc["version"]);
        const auto min_launcher = field(doc["min_launcher"]);
        if (!valid_game(game) || !parts::is_version(version) || !parts::is_version(min_launcher))
            return invalid("The runtime set has an invalid game or version.");
        const auto channel_text = field(doc["channel"]);
        if ((channel_text != "stable" && channel_text != "beta") ||
            (channel_text == "beta") != release_channel::is_prerelease(version))
            return invalid("The runtime set's channel does not match its version.");

        manifest result{std::string(game), std::string(version), release_channel::parse_channel(channel_text),
                        std::string(min_launcher), {}};
        if (capabilities != doc.MemberEnd())
        {
            if (!capabilities->value.IsArray()) return invalid("Runtime set capabilities must be an array.");
            std::unordered_set<std::string_view> listed;
            for (const auto& item : capabilities->value.GetArray())
            {
                const auto capability = field(item);
                if (capability.empty() || capability.size() > 64 ||
                    capability.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") != capability.npos ||
                    !listed.insert(capability).second)
                    return invalid("Runtime set capabilities must be unique lowercase identifiers.");
            }
            result.mod_overlay = listed.contains("mod-overlay-v1");
            result.ratings_import = result.game == "show20" && listed.contains("ratings-import-v1");
            result.pvp_online = (result.game == "show23" || result.game == "show24") &&
                listed.contains("pvp-online-v1");
            result.pvp_dd_modes = result.game == "show24" && listed.contains("pvp-dd-modes-v1");
            result.mod_folder_files = result.game == "show24" && listed.contains("mod-folder-files-v1");
            result.start_over = (result.game == "show20" || result.game == "show23" || result.game == "show24") &&
                listed.contains("start-over-v1");
            result.face_import = result.game == "show24" && listed.contains("face-import-v1");
            result.offline_only = listed.contains("offline-only-v1");
            result.card_import = (result.game == "show21" || result.game == "show22") && listed.contains("card-import-v1");
            result.art_overlay_108 = result.game == "show20" && listed.contains("art-overlay-108-v1");
        }
        const auto& packages = doc["parts"];
        if (!packages.IsArray() || packages.Size() != runtime_parts.size())
            return invalid("The runtime set must list the engine, server and profile packages.");
        for (rapidjson::SizeType i = 0; i < packages.Size(); ++i)
        {
            const auto& item = packages[i];
            if (!object_has_keys(item, {"part", "version", "name", "size", "sha256"}))
                return invalid("A runtime set package must have part, version, name, size and sha256.");
            const auto part = runtime_parts[i];
            const auto package_version = field(item["version"]);
            const auto name = field(item["name"]);
            const auto hash = field(item["sha256"]);
            if (field(item["part"]) != parts::name(part))
                return invalid("The runtime set must list emulator, server and profile in that order.");
            if (!parts::is_version(package_version) || release_channel::compare(package_version, version) > 0)
                return invalid("A runtime set package has an invalid version.");
            if (!valid_asset(name) || !item["size"].IsUint64() || !item["size"].GetUint64() ||
                item["size"].GetUint64() > maximum_package || !valid_sha256(hash))
                return invalid("A runtime set package has an unsafe name, invalid size or invalid SHA-256.");
            for (rapidjson::SizeType j = 0; j < i; ++j)
                if (result.packages[j].name == name) return invalid("Two runtime set packages have the same name.");
            result.packages[i] = {part, std::string(package_version), std::string(name), item["size"].GetUint64(), std::string(hash)};
        }
        return result;
    }

    std::string offer_error(const manifest& set, const std::string_view game, const std::string_view release_version,
                            const bool prerelease, const std::string_view running_launcher, const release_channel::channel selected,
                            std::string* const needs_launcher)
    {
        if (needs_launcher) needs_launcher->clear();
        if (set.game != game) return "The runtime set belongs to another game.";
        if (test_kit::reserved_version(set.version)) return "Test kits must be installed from a downloaded file.";
        if (set.version != release_version || (set.channel == release_channel::channel::beta) != prerelease)
            return "The runtime set does not match its release.";
        if (selected == release_channel::channel::stable && set.channel == release_channel::channel::beta)
            return "Stable does not install pre-releases.";
        if (!parts::is_version(running_launcher) || release_channel::compare(running_launcher, set.min_launcher) < 0)
        {
            if (needs_launcher) *needs_launcher = set.min_launcher;
            return "This runtime set requires launcher " + set.min_launcher + " or newer.";
        }
        // Show 21's and 22's server parts have two shapes (games::game_descriptor::service_shape); a set names one.
        if ((set.game == "show21" || set.game == "show22") && set.offline_only == set.card_import)
            return "The runtime set must declare either offline-only play or card import.";
        return {};
    }

    std::string part_manifest_json(const manifest& set, const parts::id part, const std::vector<parts::file>& files,
                                   std::string_view kit_base)
    {
        const auto version_for = [&](parts::id id) -> std::string_view
        {
            return id == parts::id::server && !kit_base.empty() ? kit_base : std::string_view(set.version);
        };
        rapidjson::StringBuffer buffer;
        rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
        writer.SetIndent(' ', 2);
        const auto string = [&](const std::string_view value)
        {
            writer.String(value.data(), static_cast<rapidjson::SizeType>(value.size()));
        };

        writer.StartObject();
        writer.Key("schema");
        writer.Uint(1);
        writer.Key("part");
        string(parts::name(part));
        writer.Key("version");
        string(version_for(part));
        writer.Key("channel");
        string(release_channel::is_prerelease(version_for(part)) ? "beta" : "stable");
        writer.Key("min_launcher");
        string(set.min_launcher);
        if (part == parts::id::profile && set.game == "show24intl")
        {
            writer.Key("edition");
            string("intl-classic");
        }
        if (part == parts::id::emulator && set.mod_overlay)
        {
            writer.Key("mod_overlay_v1");
            writer.Bool(true);
        }
        if (part == parts::id::server && set.ratings_import)
        {
            writer.Key("ratings_import_v1");
            writer.Bool(true);
        }
        if (part == parts::id::server && set.pvp_online)
        {
            writer.Key("pvp_online_v1");
            writer.Bool(true);
        }
        if (part == parts::id::server && set.pvp_dd_modes)
        {
            writer.Key("pvp_dd_modes_v1");
            writer.Bool(true);
        }
        // Both the engine and the server read folder entries in the mods manifest.
        if ((part == parts::id::emulator || part == parts::id::server) && set.mod_folder_files)
        {
            writer.Key("mod_folder_files_v1");
            writer.Bool(true);
        }
        if (part == parts::id::server && set.start_over)
        {
            writer.Key("start_over_v1");
            writer.Bool(true);
        }
        if (part == parts::id::server && set.face_import)
        {
            writer.Key("face_import_v1");
            writer.Bool(true);
        }
        if (part == parts::id::server && set.art_overlay_108)
        {
            writer.Key("art_overlay_108_v1");
            writer.Bool(true);
        }
        if (part == parts::id::server && set.offline_only)
        {
            writer.Key("offline_only_v1");
            writer.Bool(true);
        }
        if (part == parts::id::server && set.card_import)
        {
            writer.Key("card_import_v1");
            writer.Bool(true);
        }
        writer.Key("files");
        writer.StartArray();
        for (const auto& file : files)
        {
            writer.StartObject();
            writer.Key("path");
            string(file.path);
            writer.Key("size");
            writer.Uint64(file.size);
            writer.Key("sha256");
            string(file.sha256);
            writer.EndObject();
        }
        writer.EndArray();
        writer.Key("compatibility");
        writer.StartObject();
        writer.Key("launcher");
        string(">=" + set.min_launcher);
        for (const auto other : runtime_parts)
        {
            if (other == part) continue;
            writer.Key(parts::name(other));
            string("=" + std::string(version_for(other)));
        }
        writer.EndObject();
        writer.EndObject();
        return std::string(buffer.GetString(), buffer.GetSize()) + '\n';
    }
}
