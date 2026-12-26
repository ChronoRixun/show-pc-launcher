#include "std_include.hpp"
#include "test_kit.hpp"
#include "release_index_keys.hpp"

#include <map>
#include <tuple>
#include <utils/string.hpp>
#include <versions/records.hpp>

#include <rapidjson/document.h>
#include <utils/cryptography.hpp>
#include <utils/http.hpp>

namespace test_kit
{
    namespace
    {
        namespace paths = show23::input_paths;
        constexpr std::size_t manifest_limit = 4096;
        constexpr std::size_t signature_limit = 128;
        constexpr std::size_t set_limit = 64 * 1024;

        std::vector<release_index::public_key> keys()
        {
            std::vector<release_index::public_key> result{release_index_keys::current, release_index_keys::next};
#ifdef LAUNCHER_UPDATE_FIXTURE
            if (!utils::http::fixture_origin().empty()) result.push_back(release_index_keys::fixture);
#endif
            return result;
        }

        std::string read_record(const std::filesystem::path& name, std::size_t limit)
        {
            const auto file = paths::inspect(name, false, true);
            if (file.error != paths::path_error::none || file.directory || file.links != 1 ||
                !file.length || file.length > limit) return {};
            std::string bytes(static_cast<std::size_t>(file.length), '\0');
            return paths::read_at(file.pins.back().get(), 0, bytes) ? bytes : std::string{};
        }

        std::string field(const rapidjson::Value& doc, const char* key)
        {
            const auto entry = doc.FindMember(key);
            if (entry == doc.MemberEnd() || !entry->value.IsString()) return {};
            return {entry->value.GetString(), entry->value.GetStringLength()};
        }

        bool keys_are(const rapidjson::Value& doc, std::initializer_list<const char*> names)
        {
            return doc.IsObject() && doc.MemberCount() == names.size() &&
                   std::ranges::all_of(names, [&](const char* name) { return doc.HasMember(name); });
        }

        bool plain_title(std::string_view title)
        {
            if (title.empty()) return false;
            // RapidJSON has already validated UTF-8. Count code points and reject controls.
            std::size_t chars{};
            for (std::size_t i = 0; i < title.size(); ++i)
            {
                const auto ch = static_cast<unsigned char>(title[i]);
                if (ch < 32 || ch == 127 ||
                    (ch == 0xc2 && i + 1 < title.size() &&
                     static_cast<unsigned char>(title[i + 1]) >= 0x80 &&
                     static_cast<unsigned char>(title[i + 1]) <= 0x9f)) return false;
                if ((ch & 0xc0) != 0x80) ++chars;
            }
            return chars <= 80;
        }

        struct stream
        {
            std::uint64_t remaining;
            const archive::output_file* output{};
            std::string* text{};
            utils::cryptography::sha256::stream digest;

            static size_t write(void* opaque, mz_uint64, const void* data, size_t size)
            {
                auto& sink = *static_cast<stream*>(opaque);
                if (size > sink.remaining || (sink.output && !sink.output->write(data, size))) return 0;
                sink.remaining -= size;
                if (sink.text) sink.text->append(static_cast<const char*>(data), size);
                sink.digest.update(data, size);
                return size;
            }
        };
    }

    bool supported_game(std::string_view game)
    {
        constexpr std::array games{"show20", "show21", "show22", "show23", "show24", "show24intl"};
        return std::ranges::find(games, game) != games.end();
    }

    bool reserved_version(std::string_view version)
    {
        if (!parts::is_version(version)) return false;
        const auto parsed = release_channel::parse_version(version);
        const auto& pre = parsed->pre;
        const auto number = [](std::string_view s)
        {
            return !s.empty() && s.find_first_not_of("0123456789") == s.npos;
        };
        const bool shape = (pre.size() == 4 && pre[0] == "beta" && number(pre[1])) ||
                           (pre.size() == 3 && pre[0] == "0");
        return shape && pre[pre.size() - 2] == "test" && number(pre.back()) && pre.back() != "0";
    }

    bool version_for(std::string_view version, std::string_view base)
    {
        if (!reserved_version(version) || !parts::is_version(base) || reserved_version(base)) return false;
        const auto parsed = release_channel::parse_version(version);
        const auto original = release_channel::parse_version(base);
        if (!original->pre.empty())
            return original->pre.size() == 2 && original->pre[0] == "beta" &&
                   version.starts_with(std::string(base) + ".test.") && parsed->pre.size() == 4;
        return parsed->pre.size() == 3 && parsed->core[0] == original->core[0] &&
               parsed->core[1] == original->core[1] && parsed->core[2] == original->core[2] + 1;
    }

    std::optional<metadata> verify(std::string_view body, std::string_view signature,
                                   std::span<const release_index::public_key> public_keys)
    {
        if (body.empty() || body.size() > manifest_limit || body.find('\0') != body.npos ||
            signature.empty() || signature.size() > signature_limit ||
            !release_index::verify(std::string(domain) + std::string(body), signature, public_keys)) return {};
        rapidjson::Document doc;
        doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(body.data(), body.size());
        if (doc.HasParseError() ||
            !keys_are(doc, {"schema", "kind", "game", "version", "base", "title", "created", "set"}) ||
            !doc["schema"].IsUint() || doc["schema"].GetUint() != 1 || field(doc, "kind") != "show-pc-test-kit" ||
            !release_index::parse_utc(field(doc, "created"))) return {};
        const auto& set = doc["set"];
        if (!keys_are(set, {"size", "sha256"}) || !set["size"].IsUint64()) return {};
        metadata info{field(doc, "game"), field(doc, "version"), field(doc, "base"), field(doc, "title"),
                      field(set, "sha256"), set["size"].GetUint64()};
        if (!supported_game(info.game) || !version_for(info.version, info.base) || !plain_title(info.title) ||
            !info.set_size || info.set_size > set_limit || info.set_hash.size() != 64 ||
            info.set_hash.find_first_not_of("0123456789abcdef") != info.set_hash.npos) return {};
        return info;
    }

    std::optional<metadata> receipt(const std::filesystem::path& manifests, std::string_view version)
    {
        if (!reserved_version(version)) return {};
        auto result = verify(read_record(manifests / manifest_name, manifest_limit),
                             read_record(manifests / signature_name, signature_limit), keys());
        return result && result->version == version ? std::move(result) : std::nullopt;
    }

    bool same_server(const parts::manifest& candidate, const parts::manifest& base)
    {
        const auto capabilities = [](const parts::manifest& value)
        {
            return std::tie(value.mod_overlay, value.ratings_import, value.pvp_online, value.pvp_dd_modes,
                value.mod_folder_files, value.face_import, value.start_over, value.art_overlay_108, value.offline_only,
                value.card_import, value.international_classic);
        };
        return candidate.part == parts::id::server && base.part == parts::id::server &&
               capabilities(candidate) == capabilities(base) &&
               std::ranges::is_permutation(candidate.files, base.files, [](const auto& a, const auto& b)
               {
                   return a.path == b.path && a.size == b.size && a.sha256 == b.sha256;
               });
    }

    package::kind package::open(const std::filesystem::path& source, std::string_view game,
                                std::string_view launcher, const std::function<bool()>& cancelled)
    {
        source_ = paths::inspect(source, false, true);
        if (!source_.present || source_.error != paths::path_error::none || source_.directory ||
            zip_.open(source_.path) != archive::zip_open::success) return kind::ordinary;
        if (!zip_.has_name(manifest_name) && !zip_.has_name(signature_name)) return kind::ordinary;
        error = "This test kit has an invalid file list or is too large.";
        if (source_.length >= size_limit || zip_.count() != 3 + entries_.size()) return kind::refused;

        std::map<std::string, std::pair<mz_uint, std::uint64_t>> listed;
        for (mz_uint i = 0; i < zip_.count(); ++i)
        {
            const auto entry = zip_.entry(i, true);
            if (!entry || entry->method != 0 || entry->compressed_size != entry->size ||
                entry->name.find('/') != entry->name.npos || !entry->size || entry->size >= size_limit ||
                !listed.emplace(utils::string::to_lower(entry->name), std::pair{i, entry->size}).second)
                return kind::refused;
        }

        const auto member = [&](std::string_view name) -> const std::pair<mz_uint, std::uint64_t>*
        {
            const auto it = listed.find(utils::string::to_lower(std::string(name)));
            if (it == listed.end()) return nullptr;
            const auto entry = zip_.entry(it->second.first, true);
            if (!entry || entry->name != name) return nullptr;
            return &it->second;
        };
        const auto read = [&](const char* name, std::size_t limit, std::string& content)
        {
            const auto item = member(name);
            if (!item || item->second > limit) return false;
            stream sink{item->second, nullptr, &content};
            return zip_.extract(item->first, stream::write, &sink, cancelled) && !sink.remaining;
        };
        if (!read(manifest_name, manifest_limit, body) || !read(signature_name, signature_limit, signature))
            return kind::refused;
        auto checked = verify(body, signature, keys());
        if (!checked)
        {
            error = "This test kit has an invalid signature or description.";
            return kind::refused;
        }
        info = std::move(*checked);
        if (info.game != game)
        {
            error = "This test kit belongs to another game.";
            return kind::refused;
        }
        error = "The test kit's runtime set does not match its signed description.";
        if (!read("set.json", set_limit, set_json) || set_json.size() != info.set_size ||
            versions::sha256(set_json) != info.set_hash) return kind::refused;
        std::string why;
        auto parsed = set_manifest::parse(set_json, why);
        if (!parsed || parsed->version != info.version || parsed->game != game) return kind::refused;
        if (!parts::is_version(launcher) || release_channel::compare(launcher, parsed->min_launcher) < 0)
        {
            error = "This test kit needs launcher " + parsed->min_launcher + " or newer.";
            return kind::refused;
        }
        set = std::move(*parsed);
        error = "A file in this test kit is missing or did not pass verification.";
        for (std::size_t i = 0; i < entries_.size(); ++i)
        {
            const auto& part = set.packages[i];
            const auto item = member(part.name);
            if (!item || item->second != part.size) return kind::refused;
            stream sink{part.size};
            if (!zip_.extract(item->first, stream::write, &sink, cancelled) || sink.remaining ||
                sink.digest.finish_hex() != part.sha256) return kind::refused;
            entries_[i] = item->first;
        }
        error.clear();
        return kind::kit;
    }

    bool package::copy_parts(const std::filesystem::path& folder,
                            std::array<std::filesystem::path, set_manifest::runtime_parts.size()>& paths,
                            const std::function<bool()>& cancelled)
    {
        for (std::size_t i = 0; i < entries_.size(); ++i)
        {
            const auto& part = set.packages[i];
            const auto output = archive::create_output(folder, part.name);
            if (!output.file) return false;
            stream sink{part.size, &output};
            if (!zip_.extract(entries_[i], stream::write, &sink, cancelled) || sink.remaining ||
                sink.digest.finish_hex() != part.sha256) return false;
            paths[i] = folder / part.name;
        }
        return true;
    }
}
