#include "std_include.hpp"
#include "list.hpp"

#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

#include <initializer_list>
#include <array>
#include <limits>
#include <set>

namespace outside
{
    namespace
    {
        // All of `names`, and nothing twice. A field this launcher doesn't know is ignored: it is signed, and
        // refusing it would take the whole list from older launchers, withdrawn versions included. What an older
        // launcher must not offer without knowing a field gets a higher min_launcher.
        bool has_fields(const rapidjson::Value& object, const std::initializer_list<std::string_view> names)
        {
            if (!object.IsObject()) return false;
            std::set<std::string_view> seen;
            std::size_t found{};
            for (auto member = object.MemberBegin(); member != object.MemberEnd(); ++member)
            {
                const std::string_view name(member->name.GetString(), member->name.GetStringLength());
                if (!seen.insert(name).second) return false;
                found += std::ranges::find(names, name) != names.end();
            }
            return found == names.size();
        }

        std::string_view text(const rapidjson::Value& object, const char* name)
        {
            const auto& value = object[name];
            return value.IsString() ? std::string_view(value.GetString(), value.GetStringLength()) : std::string_view{};
        }

        bool only(const std::string_view value, const std::string_view allowed, const std::size_t limit)
        {
            return !value.empty() && value.size() <= limit && value.find_first_not_of(allowed) == value.npos;
        }

        bool game_key(const std::string_view value)
        {
            return only(value, "abcdefghijklmnopqrstuvwxyz0123456789", 32);
        }

        bool zip_name(const std::string_view value)
        {
            return only(value, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-", 128) &&
                value.front() != '.' && value.find("..") == value.npos && value.size() > 4 && value.ends_with(".zip");
        }

        bool digest(const std::string_view value)
        {
            return value.size() == 64 && only(value, "0123456789abcdef", 64);
        }

        std::optional<release> parse_release(const rapidjson::Value& value)
        {
            if (!has_fields(value, {"tag", "version", "name", "size", "sha256", "min_launcher"}) ||
                !value["size"].IsUint64()) return std::nullopt;
            release result{std::string(text(value, "tag")), std::string(text(value, "version")), std::string(text(value, "name")),
                           std::string(text(value, "sha256")), std::string(text(value, "min_launcher")), value["size"].GetUint64(), {}, {}};
            // The tag is part of the address: the version itself, or "v" and the version.
            if (!is_version(result.version) || (result.tag != result.version && result.tag != "v" + result.version) ||
                !zip_name(result.name) || !digest(result.sha256) || !release_channel::is_version(result.min_launcher) ||
                !result.size || result.size > max_package_bytes)
                return std::nullopt;
            if (value.HasMember("needs"))
            {
                if (!value["needs"].IsArray() || value["needs"].Size() > max_needs) return std::nullopt;
                for (const auto& entry : value["needs"].GetArray())
                {
                    const std::string need = entry.IsString() ? std::string(entry.GetString(), entry.GetStringLength()) : std::string{};
                    if (!game_key(need) || std::ranges::find(result.needs, need) != result.needs.end()) return std::nullopt;
                    result.needs.push_back(need);
                }
            }
            if (value.HasMember("server") && !(result.server = parse_server(value["server"]))) return std::nullopt;
            if (value.HasMember("copies_data"))
            {
                if (!value["copies_data"].IsBool()) return std::nullopt;
                result.copies_data = value["copies_data"].GetBool();
            }
            return result;
        }

        // What a later list says in a way this launcher can't read is left out, piece by piece: a release, a
        // withdrawn version, a game. The rest counts, above all what was withdrawn. Only a list that contradicts
        // itself is refused as a whole.
        std::optional<listing> parse_listing(const rapidjson::Value& value, bool& contradicts)
        {
            if (!has_fields(value, {"game", "repo", "offered", "releases", "withdrawn"}) || !value["offered"].IsBool() ||
                !value["releases"].IsArray() || value["releases"].Size() > max_releases ||
                !value["withdrawn"].IsArray() || value["withdrawn"].Size() > max_withdrawn)
                return std::nullopt;
            listing result{std::string(text(value, "game")), std::string(text(value, "repo")), value["offered"].GetBool(), {}, {}};
            if (!game_key(result.game) || result.repo.size() > 200 || release_index::file_name(result.repo).empty()) return std::nullopt;
            std::set<std::string> versions;
            for (const auto& entry : value["withdrawn"].GetArray())
            {
                const std::string version = entry.IsString() ? std::string(entry.GetString(), entry.GetStringLength()) : std::string{};
                if (!is_version(version)) continue;
                if (!versions.insert(version).second) contradicts = true;
                result.withdrawn.push_back(version);
            }
            for (const auto& entry : value["releases"].GetArray())
            {
                auto parsed = parse_release(entry);
                if (!parsed)
                {
                    const auto word = [&](const char* name) { return entry.IsObject() && entry.HasMember(name) ? std::string(text(entry, name)) : std::string{}; };
                    unreadable_release later{word("version"), word("min_launcher")};
                    if (!only(later.version, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-", 32)) later.version.clear();
                    if (!release_channel::is_version(later.min_launcher)) later.min_launcher.clear();
                    if (is_version(later.version) && !versions.insert(later.version).second) contradicts = true;
                    result.left_out.push_back(std::move(later));
                    continue;
                }
                // Listed twice, or listed and withdrawn.
                if (!versions.insert(parsed->version).second) contradicts = true;
                result.releases.push_back(std::move(*parsed));
            }
            return result;
        }

    }

    std::optional<local_server> parse_server(const rapidjson::Value& value)
    {
        if (!value.IsObject()) return std::nullopt;
        std::set<std::string_view> seen;
        for (auto member = value.MemberBegin(); member != value.MemberEnd(); ++member)
            if (!seen.emplace(member->name.GetString(), member->name.GetStringLength()).second) return std::nullopt;
        for (const auto* field : {"program", "arguments", "ready", "game_arguments", "content", "from_folder", "from_image"})
            if (!seen.contains(field)) return std::nullopt;

        constexpr std::string_view file_characters = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-";
        const auto plain_name = [&](const std::string_view name) { return only(name, file_characters, 64) && name.front() != '.' && name.back() != '.'; };
        local_server result;
        const auto list = [&](const char* field, std::vector<std::string>& into, const auto& right)
        {
            if (!value[field].IsArray() || value[field].Size() > 32) return false;
            for (const auto& entry : value[field].GetArray())
            {
                if (!entry.IsString()) return false;
                into.emplace_back(entry.GetString(), entry.GetStringLength());
                if (!right(into.back())) return false;
            }
            return true;
        };
        const auto argument = [](const std::string& text)
        {
            return !text.empty() && text.size() <= 200 && std::ranges::all_of(text, [](const char c) { return c >= ' ' && c <= '~' && c != '"'; });
        };
        const auto harmless = [](const std::string& entry)
        {
            return entry.find_first_of("\\:") == entry.npos && entry.find("..") == entry.npos && entry.find("//") == entry.npos && entry.front() != '/' &&
                entry.find("=/") == entry.npos && entry.find("{program}") == entry.npos;
        };
        // The list must not be able to run code of its own, only the author's own scripts. So the second word is a .py
        // directly in the folder the server lies in, where no tools of Python itself are ("server/python/python.exe"
        // starts "{program}/server/x.py"). The first is always -B: without it Python writes files beside the program,
        // which then counts as changed. The words after the script name no other place on this PC or in the network,
        // and not the program's folder. The player's copy is only ever what is read: it follows --dump, nothing else.
        const auto starts_a_script = [&](const std::vector<std::string>& arguments, const bool reader)
        {
            const auto folder = "{program}/" + result.program.substr(0, result.program.find('/') + 1);
            if (arguments.size() < 2 || arguments[0] != "-B" || folder == "{program}/" || !arguments[1].starts_with(folder) ||
                !arguments[1].ends_with(".py") || !plain_name(std::string_view(arguments[1]).substr(folder.size()))) return false;
            for (std::size_t at = 2; at < arguments.size(); ++at)
                if (!harmless(arguments[at]) || (arguments[at].find("{game}") != arguments[at].npos &&
                    (!reader || arguments[at] != "{game}" || arguments[at - 1] != "--dump"))) return false;
            return true;
        };
        // A disc image is only read by the launcher's own reader (games.hpp).
        const std::vector<std::string> own_reader{"-B", std::string(read_image_word), "{game}", "{content}"};
        // The game gets the switch for its server and the server's ports. Everything else it gets from the launcher.
        const auto for_the_game = [](const std::string& entry)
        {
            const auto equals = entry.find('=');
            const auto name = std::string_view(entry).substr(0, equals);
            const auto port = equals == entry.npos ? std::string_view{} : std::string_view(entry).substr(equals);
            return entry == "--online" || (name.starts_with("--") && only(name, "abcdefghijklmnopqrstuvwxyz-", 40) && (port == "={port}" || port == "={port2}"));
        };
        result.program = text(value, "program");
        result.ready = text(value, "ready");
        for (std::size_t start = 0; start <= result.program.size();)
        {
            const auto end = (std::min)(result.program.find('/', start), result.program.size());
            if (!plain_name(std::string_view(result.program).substr(start, end - start))) return std::nullopt;
            start = end + 1;
        }
        if (!result.program.ends_with(".exe") || !result.ready.starts_with('/') ||
            !only(result.ready, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789/_-", 64) ||
            !list("arguments", result.arguments, argument) || !list("game_arguments", result.game_arguments, argument) ||
            !list("from_folder", result.from_folder, argument) || !list("from_image", result.from_image, argument) ||
            !list("content", result.content, plain_name)) return std::nullopt;
        if (!starts_a_script(result.arguments, false) || (!result.from_folder.empty() && !starts_a_script(result.from_folder, true)) ||
            (!result.from_image.empty() && result.from_image != own_reader) || !std::ranges::all_of(result.game_arguments, for_the_game)) return std::nullopt;
        return result;
    }

    std::string to_json(const local_server& value)
    {
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
        const auto string = [&](const std::string& text) { writer.String(text.data(), static_cast<rapidjson::SizeType>(text.size())); };
        const auto list = [&](const char* name, const std::vector<std::string>& texts)
        {
            writer.Key(name);
            writer.StartArray();
            for (const auto& text : texts) string(text);
            writer.EndArray();
        };
        writer.StartObject();
        writer.Key("program");
        string(value.program);
        list("arguments", value.arguments);
        writer.Key("ready");
        string(value.ready);
        list("game_arguments", value.game_arguments);
        list("content", value.content);
        list("from_folder", value.from_folder);
        list("from_image", value.from_image);
        writer.EndObject();
        return {buffer.GetString(), buffer.GetSize()};
    }

    const listing* document::find(const source& game) const
    {
        const auto found = std::ranges::find_if(games, [&](const listing& entry)
        {
            return entry.game == game.game && entry.repo == game.repo;
        });
        return found == games.end() ? nullptr : &*found;
    }

    bool is_version(const std::string_view value)
    {
        std::size_t numbers{}, start{};
        for (;;)
        {
            const auto dot = value.find('.', start);
            const auto part = value.substr(start, dot == value.npos ? value.npos : dot - start);
            if (!only(part, "0123456789", 9) || (part.size() > 1 && part.front() == '0')) return false;
            ++numbers;
            if (dot == value.npos) return numbers == 3;
            start = dot + 1;
        }
    }

    std::optional<document> parse(const std::string_view json, std::string& error)
    {
        const auto invalid = [&](const char* why) -> std::optional<document>
        {
            error = why;
            return std::nullopt;
        };
        error.clear();
        if (json.empty() || json.size() > max_list_bytes || json.find('\0') != json.npos)
            return invalid("the list is empty, too large or contains a null byte");
        rapidjson::Document root;
        root.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(json.data(), json.size());
        if (root.HasParseError() || !has_fields(root, {"schema", "kind", "sequence", "generated", "expires", "games"}))
            return invalid("the list is not valid JSON with all of its fields, each once");
        if (!root["schema"].IsUint() || root["schema"].GetUint() != 1 || text(root, "kind") != "show-pc-outside-games")
            return invalid("the list is not schema 1 of the outside games");
        const auto from = release_index::parse_utc(text(root, "generated"));
        const auto until = release_index::parse_utc(text(root, "expires"));
        if (!from || !until || *until <= *from || *until - *from > release_index::max_lifetime_seconds)
            return invalid("the list's validity period is not valid");
        if (!root["sequence"].IsUint64() || root["sequence"].GetUint64() > release_index::max_sequence ||
            !root["games"].IsArray() || root["games"].Size() > max_games)
            return invalid("the list has a field of the wrong type or size");

        document result{root["sequence"].GetUint64(), *from, *until, {}};
        std::set<std::string> keys;
        for (const auto& value : root["games"].GetArray())
        {
            bool contradicts{};
            auto entry = parse_listing(value, contradicts);
            if (contradicts || (entry && !keys.insert(entry->game).second)) return invalid("the list contradicts itself");
            if (entry) result.games.push_back(std::move(*entry));
        }
        return result;
    }

    std::optional<document> check(const std::string_view body, const std::string_view signature, const std::int64_t now,
                                  const std::optional<std::uint64_t> highest_seen,
                                  const std::span<const release_index::public_key> keys, std::string& error)
    {
        const auto refused = [&](std::string why) -> std::optional<document>
        {
            error = std::move(why);
            return std::nullopt;
        };
        if (body.size() > max_list_bytes || signature.size() > release_index::max_signature_bytes) return refused("larger than allowed");
        if (!release_index::verify(std::string(domain) + std::string(body), signature, keys)) return refused("the signature does not verify");
        auto result = parse(body, error);
        if (!result) return std::nullopt;
        if (now >= result->expires) return refused("it has expired");
        if (highest_seen && result->sequence < *highest_seen)
            return refused(std::format("its sequence {} is lower than {} already seen", result->sequence, *highest_seen));
        return result;
    }

    offer choose(const document& list, const source& game, const std::string_view installed, const std::string_view launcher)
    {
        offer result;
        const auto* entry = list.find(game);
        // A withdrawn version stays marked even while the game is switched off.
        result.listed = entry != nullptr;
        if (entry) result.withdrawn_versions = entry->withdrawn;
        result.withdrawn = entry && std::ranges::find(entry->withdrawn, installed) != entry->withdrawn.end();
        if (entry)
            if (const auto same = std::ranges::find(entry->releases, installed, &release::version); same != entry->releases.end() &&
                release_channel::is_version(launcher) && release_channel::compare(launcher, same->min_launcher) >= 0) result.same = *same;
        if (!entry || !entry->offered)
        {
            result.state = status::not_offered;
            return result;
        }
        // The newest version may be one this launcher can't read. Then nobody gets an older one without a word:
        // it is the same as with a version that needs a newer launcher.
        for (const auto& later : entry->left_out)
        {
            if (is_version(later.version) && std::ranges::any_of(entry->releases, [&](const release& known)
                { return release_channel::compare(known.version, later.version) > 0; })) continue;
            const bool newer = !later.version.empty() && !later.min_launcher.empty() && release_channel::is_version(launcher) &&
                release_channel::compare(launcher, later.min_launcher) < 0;
            result.state = newer ? status::needs_launcher : status::not_offered;
            if (newer)
            {
                result.needs_launcher = later.min_launcher;
                result.needs_version = later.version;
            }
            return result;
        }
        if (entry->releases.empty())
        {
            result.state = status::not_offered;
            return result;
        }
        const auto newest = std::ranges::max_element(entry->releases, [](const release& a, const release& b)
        {
            return release_channel::compare(a.version, b.version) < 0;
        });
        if (!installed.empty() && !result.withdrawn && release_channel::compare(newest->version, installed) <= 0)
        {
            result.state = status::up_to_date;
            return result;
        }
        if (!release_channel::is_version(launcher) || release_channel::compare(launcher, newest->min_launcher) < 0)
        {
            result.state = status::needs_launcher;
            result.needs_launcher = newest->min_launcher;
            result.needs_version = newest->version;
            return result;
        }
        result.state = status::available;
        result.found = *newest;
        return result;
    }

    void withdrawal_news::learn(const offer& answer, const std::chrono::steady_clock::time_point now)
    {
        if (answer.state == status::unavailable || answer.state == status::off) return;
        asked = now;
        if (answer.listed) versions = answer.withdrawn_versions;
    }

    bool withdrawal_news::is_old(const std::chrono::steady_clock::time_point now, const std::chrono::seconds limit) const
    {
        return !asked || now - *asked >= limit;
    }

    std::vector<std::string> withdrawal_news::with(std::vector<std::string> remembered) const
    {
        for (const auto& version : versions)
            if (std::ranges::find(remembered, version) == remembered.end()) remembered.push_back(version);
        return remembered;
    }

    bool still_offers(const offer& answer, const release& shown)
    {
        return answer.state == status::available && answer.found == shown;
    }

    std::string join_versions(const std::vector<std::string>& versions)
    {
        std::string text;
        for (const auto& version : versions) text += (text.empty() ? "" : ",") + version;
        return text;
    }

    std::vector<std::string> split_versions(std::string_view text)
    {
        std::vector<std::string> versions;
        while (!text.empty())
        {
            const auto comma = text.find(',');
            const auto version = text.substr(0, comma);
            if (is_version(version)) versions.emplace_back(version);
            text = comma == text.npos ? std::string_view{} : text.substr(comma + 1);
        }
        return versions;
    }

    std::string download_url(const source& game, const release& value, const std::string_view origin)
    {
        return std::format("{}/{}/releases/download/{}/{}", origin, game.repo, value.tag, value.name);
    }

    std::optional<document> fetch(const io& io, std::string& error)
    {
        const auto refused = [&](const std::string& why) -> std::optional<document>
        {
            error = why;
            if (io.note) io.note("outside games: list not used, " + why + "; nothing new is offered");
            return std::nullopt;
        };
        const auto base = io.base ? io.base() : std::string{};
        if (base.empty() || !io.get || !io.seen) return refused("no list host in this build");
        const auto read = [&](const std::string& name, std::string& body)
        {
            auto answer = io.get(base + "/" + name);
            if (!answer.reached) return "unreachable (" + (answer.reach_error.empty() ? std::string("no connection") : answer.reach_error) + ")";
            if (answer.status != 200) return std::format("HTTP {}", answer.status);
            body = std::move(answer.body);
            return std::string{};
        };
        std::string body, signature;
        if (const auto why = read(file_name, body); !why.empty()) return refused("the list is " + why);
        if (const auto why = read(std::string(file_name) + ".sig", signature); !why.empty()) return refused("the signature is " + why);

        const auto now = io.wall_clock ? io.wall_clock() : (std::numeric_limits<std::int64_t>::max)();
        const auto keys = io.keys ? io.keys() : std::vector<release_index::public_key>{};
        const auto lock = io.seen->lock();
        const auto seen = io.seen->highest(sequence_key);
        std::string why;
        auto result = check(body, signature, now, seen, keys, why);
        if (!result) return refused(why);
        io.seen->accepted(sequence_key, result->sequence);
        if (io.note) io.note(std::format("outside games: list used, sequence {}, {} games", result->sequence, result->games.size()));
        for (const auto& game : result->games)
            if (io.note && !game.left_out.empty()) io.note(std::format("outside games: {}: {} listed versions this launcher can't read", game.game, game.left_out.size()));
        error.clear();
        return result;
    }
}
