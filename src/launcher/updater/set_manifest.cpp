#include "std_include.hpp"
#include "set_manifest.hpp"

#include <initializer_list>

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
        if (doc.HasParseError() || !object_has_keys(doc, {"schema", "game", "version", "channel", "min_launcher", "parts"}) ||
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
                            const bool prerelease, const std::string_view running_launcher, const release_channel::channel selected)
    {
        if (set.game != game) return "The runtime set belongs to another game.";
        if (set.version != release_version || (set.channel == release_channel::channel::beta) != prerelease)
            return "The runtime set does not match its release.";
        if (selected == release_channel::channel::stable && set.channel == release_channel::channel::beta)
            return "Stable does not install pre-releases.";
        if (!parts::is_version(running_launcher) || release_channel::compare(running_launcher, set.min_launcher) < 0)
            return "This runtime set requires launcher " + set.min_launcher + " or newer.";
        return {};
    }

    std::string part_manifest_json(const manifest& set, const parts::id part, const std::vector<parts::file>& files)
    {
        // json.dumps(value, indent=2) + "\n" of the same object. Every string here is plain ASCII
        // without quotes or backslashes (versions, rules and manifest paths), so none needs escaping.
        std::string out = "{\n  \"schema\": 1,\n";
        out += std::format("  \"part\": \"{}\",\n  \"version\": \"{}\",\n  \"channel\": \"{}\",\n  \"min_launcher\": \"{}\",\n",
                           parts::name(part), set.version, release_channel::channel_name(set.channel), set.min_launcher);
        out += "  \"files\": [";
        for (std::size_t i = 0; i < files.size(); ++i)
        {
            out += std::format("{}\n    {{\n      \"path\": \"{}\",\n      \"size\": {},\n      \"sha256\": \"{}\"\n    }}",
                               i ? "," : "", files[i].path, files[i].size, files[i].sha256);
        }
        out += files.empty() ? "],\n" : "\n  ],\n";
        out += std::format("  \"compatibility\": {{\n    \"launcher\": \">={}\"", set.min_launcher);
        for (const auto other : runtime_parts)
            if (other != part) out += std::format(",\n    \"{}\": \"={}\"", parts::name(other), set.version);
        out += "\n  }\n}\n";
        return out;
    }
}
