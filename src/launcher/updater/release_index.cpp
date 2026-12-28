#include "std_include.hpp"
#include "release_index.hpp"

#include <chrono>
#include <set>

#include <tomcrypt.h>

namespace release_index
{
    namespace
    {
        using release_channel::release;

        bool hex_digest(const std::string_view text)
        {
            return text.size() == 64 && std::ranges::all_of(text, [](const char c)
            {
                return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
            });
        }

        bool plain_name(const std::string_view name)
        {
            return !name.empty() && name.size() <= 255 && name != "." && name != ".." &&
                std::ranges::none_of(name, [](const char c)
                {
                    return static_cast<unsigned char>(c) < 0x20 || c == '/' || c == '\\' || c == ':' || c == 0x7f;
                });
        }

        // Every member of `object` is one of `names`, each exactly once.
        bool exact_members(const rapidjson::Value& object, const std::initializer_list<std::string_view> names, std::string& error,
                           const std::string_view where)
        {
            if (!object.IsObject())
            {
                error = std::string(where) + " is not an object.";
                return false;
            }
            std::set<std::string_view> seen;
            for (auto member = object.MemberBegin(); member != object.MemberEnd(); ++member)
            {
                const std::string_view name(member->name.GetString(), member->name.GetStringLength());
                if (std::ranges::find(names, name) == names.end())
                {
                    error = std::string(where) + " has an unknown field.";
                    return false;
                }
                if (!seen.insert(name).second)
                {
                    error = std::string(where) + " has a field twice.";
                    return false;
                }
            }
            if (seen.size() != names.size())
            {
                error = std::string(where) + " lacks a field.";
                return false;
            }
            return true;
        }

        std::optional<std::string> text(const rapidjson::Value& object, const char* key, const std::size_t limit)
        {
            const auto& value = object[key];
            if (!value.IsString() || value.GetStringLength() > limit) return std::nullopt;
            return std::string(value.GetString(), value.GetStringLength());
        }

        // How a GitHub list names a release's version: "v<version>" (or any tag tag_version reads),
        // or a runtime set's "set-v<version>".
        bool tag_names_version(const std::string_view tag, const std::string_view version)
        {
            if (version.empty()) return false;
            if (release_channel::tag_version(tag) == version) return true;
            constexpr std::string_view set_prefix = "set-";
            return tag.starts_with(set_prefix) && release_channel::tag_version(tag.substr(set_prefix.size())) == version;
        }

        std::optional<release> parse_release(const rapidjson::Value& value, const std::string& repo, std::string& error)
        {
            if (!exact_members(value, {"tag", "version", "prerelease", "draft", "published", "assets"}, error, "A release"))
                return std::nullopt;
            release result{};
            const auto tag = text(value, "tag", 128);
            const auto version = text(value, "version", 64);
            const auto published = text(value, "published", 32);
            if (!tag || !version || !published || !parse_utc(*published) || !value["prerelease"].IsBool() ||
                !value["draft"].IsBool() || !value["assets"].IsArray())
            {
                error = "A release has a field of the wrong type.";
                return std::nullopt;
            }
            if (value["draft"].GetBool())
            {
                error = "A release is a draft.";
                return std::nullopt;
            }
            if (!release_channel::is_version(*version) || !tag_names_version(*tag, *version))
            {
                error = "A release's tag does not name its version.";
                return std::nullopt;
            }
            result.tag = *tag;
            result.version = *version;
            result.prerelease = value["prerelease"].GetBool();
            result.page = "https://github.com/" + repo + "/releases/tag/" + result.tag;

            const auto& assets = value["assets"];
            if (assets.Size() > max_assets)
            {
                error = "A release lists too many assets.";
                return std::nullopt;
            }
            std::set<std::string> names;
            for (const auto& entry : assets.GetArray())
            {
                if (!exact_members(entry, {"name", "size", "sha256", "url"}, error, "An asset")) return std::nullopt;
                release_channel::asset file{};
                const auto name = text(entry, "name", 255);
                const auto url = text(entry, "url", 2048);
                const auto& digest = entry["sha256"];
                if (!name || !url || !entry["size"].IsUint64() ||
                    !(digest.IsNull() || (digest.IsString() && hex_digest({digest.GetString(), digest.GetStringLength()}))))
                {
                    error = "An asset has a field of the wrong type.";
                    return std::nullopt;
                }
                if (!plain_name(*name) || !names.insert(*name).second)
                {
                    error = "An asset name is not a plain file name, or is listed twice.";
                    return std::nullopt;
                }
                file.name = *name;
                file.url = *url;
                file.size = entry["size"].GetUint64();
                if (digest.IsString()) file.sha256.assign(digest.GetString(), digest.GetStringLength());
                result.assets.push_back(std::move(file));
            }
            return result;
        }

        void ensure_hash()
        {
            // tweetnacl's Ed25519 hashes with the registered SHA-512 (register_hash is idempotent).
            static const bool registered = register_hash(&sha512_desc) != -1;
            (void)registered;
        }

        std::optional<std::array<unsigned char, 64>> decode_signature(std::string_view text)
        {
            while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ' || text.back() == '\t'))
                text.remove_suffix(1);
            if (text.size() != 88) return std::nullopt;
            std::array<unsigned char, 66> decoded{};
            unsigned long length = static_cast<unsigned long>(decoded.size());
            if (base64_strict_decode(text.data(), static_cast<unsigned long>(text.size()), decoded.data(), &length) != CRYPT_OK || length != 64)
                return std::nullopt;
            std::array<unsigned char, 64> signature{};
            std::copy_n(decoded.begin(), 64, signature.begin());
            return signature;
        }
    }

    std::string file_name(const std::string_view repo)
    {
        const auto slash = repo.find('/');
        if (slash == std::string_view::npos || slash == 0 || repo.find('/', slash + 1) != std::string_view::npos) return {};
        const auto name = repo.substr(slash + 1);
        const auto allowed = [](const char c)
        {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
        };
        if (name.empty() || name.size() > 100 || name.front() == '.' || !std::ranges::all_of(name, allowed) ||
            !std::ranges::all_of(repo.substr(0, slash), allowed))
            return {};
        return std::string(name) + ".json";
    }

    std::string sequence_key(const std::string_view repo)
    {
        return "release-index-sequence-" + std::string(repo);
    }

    std::optional<std::int64_t> parse_utc(const std::string_view text)
    {
        // YYYY-MM-DDTHH:MM:SSZ
        if (text.size() != 20 || text[4] != '-' || text[7] != '-' || text[10] != 'T' || text[13] != ':' || text[16] != ':' ||
            text[19] != 'Z')
            return std::nullopt;
        const auto number = [&](const std::size_t at, const std::size_t count) -> std::optional<int>
        {
            int value = 0;
            for (std::size_t i = at; i < at + count; ++i)
            {
                if (text[i] < '0' || text[i] > '9') return std::nullopt;
                value = value * 10 + (text[i] - '0');
            }
            return value;
        };
        const auto year = number(0, 4), month = number(5, 2), day = number(8, 2);
        const auto hour = number(11, 2), minute = number(14, 2), second = number(17, 2);
        if (!year || !month || !day || !hour || !minute || !second || *hour > 23 || *minute > 59 || *second > 59 || *year < 1970)
            return std::nullopt;
        const std::chrono::year_month_day date{std::chrono::year{*year}, std::chrono::month{static_cast<unsigned>(*month)},
                                               std::chrono::day{static_cast<unsigned>(*day)}};
        if (!date.ok()) return std::nullopt;
        const auto days = std::chrono::sys_days{date}.time_since_epoch().count();
        return static_cast<std::int64_t>(days) * 86400 + *hour * 3600 + *minute * 60 + *second;
    }

    std::optional<document> parse(const std::string_view json, std::string& error)
    {
        error.clear();
        if (json.empty() || json.size() > max_index_bytes)
        {
            error = "The index is empty or larger than allowed.";
            return std::nullopt;
        }
        try
        {
            rapidjson::Document root;
            root.Parse<rapidjson::kParseValidateEncodingFlag>(json.data(), json.size());
            if (root.HasParseError())
            {
                error = "The index is not valid JSON.";
                return std::nullopt;
            }
            if (!exact_members(root, {"schema", "repo", "sequence", "generated", "expires", "releases"}, error, "The index"))
                return std::nullopt;
            if (!root["schema"].IsUint() || root["schema"].GetUint() != 1)
            {
                error = "The index is not schema 1.";
                return std::nullopt;
            }
            document result{};
            const auto repo = text(root, "repo", 200);
            const auto generated = text(root, "generated", 32);
            const auto expires = text(root, "expires", 32);
            if (!repo || file_name(*repo).empty() || !root["sequence"].IsUint64() || root["sequence"].GetUint64() > max_sequence ||
                !generated || !expires || !root["releases"].IsArray())
            {
                error = "The index has a field of the wrong type.";
                return std::nullopt;
            }
            const auto from = parse_utc(*generated);
            const auto until = parse_utc(*expires);
            if (!from || !until || *until <= *from || *until - *from > max_lifetime_seconds)
            {
                error = "The index's validity period is not valid.";
                return std::nullopt;
            }
            result.repo = *repo;
            result.sequence = root["sequence"].GetUint64();
            result.generated = *from;
            result.expires = *until;
            const auto& releases = root["releases"];
            if (releases.Size() > max_releases)
            {
                error = "The index lists too many releases.";
                return std::nullopt;
            }
            std::set<std::string> tags;
            for (const auto& value : releases.GetArray())
            {
                auto entry = parse_release(value, result.repo, error);
                if (!entry) return std::nullopt;
                if (!tags.insert(entry->tag).second)
                {
                    error = "The index lists a tag twice.";
                    return std::nullopt;
                }
                result.releases.push_back(std::move(*entry));
            }
            return result;
        }
        catch (const std::exception&)
        {
            error = "The index is not valid.";
            return std::nullopt;
        }
    }

    bool verify(const std::string_view body, const std::string_view signature, const std::span<const public_key> keys)
    {
        if (body.size() > max_index_bytes || signature.size() > max_signature_bytes) return false;
        const auto decoded = decode_signature(signature);
        if (!decoded) return false;
        ensure_hash();
        static const unsigned char empty = 0;
        const auto* message = body.empty() ? &empty : reinterpret_cast<const unsigned char*>(body.data());
        for (const auto& key : keys)
        {
            curve25519_key imported{};
            if (ed25519_import_raw(key.data(), static_cast<unsigned long>(key.size()), PK_PUBLIC, &imported) != CRYPT_OK) continue;
            int valid = 0;
            if (ed25519_verify(message, static_cast<unsigned long>(body.size()), decoded->data(), static_cast<unsigned long>(decoded->size()),
                               &valid, &imported) == CRYPT_OK && valid == 1)
                return true;
        }
        return false;
    }

    verdict check(const std::string_view repo, const std::string_view body, const std::string_view signature, const std::int64_t now,
                  const std::optional<std::uint64_t> highest_seen, const std::span<const public_key> keys,
                  const std::function<bool(std::string_view url)>& allowed)
    {
        verdict result{};
        if (body.size() > max_index_bytes || signature.size() > max_signature_bytes)
        {
            result.error = "larger than allowed";
            return result;
        }
        if (!verify(body, signature, keys))
        {
            result.error = "the signature does not verify";
            return result;
        }
        std::string error;
        auto parsed = parse(body, error);
        if (!parsed)
        {
            result.error = "not a valid index: " + error;
            return result;
        }
        if (parsed->repo != repo)
        {
            result.error = "it is for another repository";
            return result;
        }
        if (now >= parsed->expires)
        {
            result.error = "it has expired";
            return result;
        }
        if (highest_seen && parsed->sequence < *highest_seen)
        {
            result.error = std::format("its sequence {} is lower than {} already seen", parsed->sequence, *highest_seen);
            return result;
        }
        result.usable = true;
        result.sequence = parsed->sequence;
        for (auto& entry : parsed->releases)
        {
            if (std::ranges::any_of(entry.assets, [&](const release_channel::asset& file) { return !allowed || !allowed(file.url); }))
            {
                ++result.skipped;
                continue;
            }
            result.releases.push_back(std::move(entry));
        }
        return result;
    }

    std::vector<release_channel::release> with_prefix(const std::vector<release_channel::release>& releases, const std::string_view tag_prefix)
    {
        std::vector<release_channel::release> result;
        for (const auto& entry : releases)
        {
            if (entry.tag.starts_with(tag_prefix) && release_channel::tag_version(std::string_view(entry.tag).substr(tag_prefix.size())) == entry.version)
                result.push_back(entry);
        }
        return result;
    }
}
