#include "std_include.hpp"
#include "test.hpp"

#include "outside/games.hpp"
#include "outside/list_source.hpp"
#include "outside/package.hpp"
#include "presence/presence.hpp"

#include <array>
#include <map>
#include <set>

#include <tomcrypt.h>

// The signed list of outside games (docs/outside-games.md) against made-up lists signed with test
// keys made here, and an in-memory host.
namespace
{
    constexpr outside::source fixture{"fixture1", "example-owner/example-game"};
    constexpr outside::source other{"fixture2", "example-owner/other-game"};
    constexpr auto base = "https://list.example/v1";
    constexpr auto now_text = "2026-12-24T12:00:00Z";
    constexpr auto launcher = "1.9.16";

    struct test_key
    {
        std::array<unsigned char, 32> seed{};
        release_index::public_key pub{};
    };

    test_key make_key(const unsigned char fill)
    {
        register_hash(&sha512_desc);
        test_key key;
        key.seed.fill(fill);
        curve25519_key imported{};
        if (ed25519_import_raw(key.seed.data(), 32, PK_PRIVATE, &imported) == CRYPT_OK) std::copy_n(imported.pub, 32, key.pub.begin());
        return key;
    }

    const test_key current = make_key(11);
    const test_key next = make_key(12);
    const test_key stranger = make_key(13);

    std::string sign_bytes(const test_key& key, const std::string_view message)
    {
        curve25519_key imported{};
        CHECK(ed25519_import_raw(key.seed.data(), 32, PK_PRIVATE, &imported) == CRYPT_OK);
        std::array<unsigned char, 64> signature{};
        unsigned long length = 64;
        CHECK(ed25519_sign(reinterpret_cast<const unsigned char*>(message.data()), static_cast<unsigned long>(message.size()),
                           signature.data(), &length, &imported) == CRYPT_OK);
        std::string text(136, '\0');
        length = static_cast<unsigned long>(text.size());
        CHECK(base64_encode(signature.data(), 64, text.data(), &length) == CRYPT_OK);
        text.resize(length);
        return text + "\n";
    }

    std::string sign(const test_key& key, const std::string_view body)
    {
        return sign_bytes(key, std::string(outside::domain) + std::string(body));
    }

    std::string release(const std::string& version, const std::string& min_launcher = "1.9.16")
    {
        return std::format(R"({{"tag":"{0}","version":"{0}","name":"Example-{0}-win64.zip","size":10,"sha256":"{1}","min_launcher":"{2}"}})",
                           version, std::string(64, 'a'), min_launcher);
    }

    std::string joined(const std::vector<std::string>& values, const bool quoted = false)
    {
        std::string text;
        for (const auto& value : values) text += (text.empty() ? "" : ",") + (quoted ? '"' + value + '"' : value);
        return text;
    }

    std::string game(const std::vector<std::string>& releases, const std::vector<std::string>& withdrawn = {}, const bool offered = true,
                     const outside::source& source = fixture)
    {
        return std::format(R"({{"game":"{}","repo":"{}","offered":{},"releases":[{}],"withdrawn":[{}]}})",
                           source.game, source.repo, offered, joined(releases), joined(withdrawn, true));
    }

    std::string list(const std::vector<std::string>& games, const std::uint64_t sequence = 5,
                     const std::string& generated = "2026-12-24T00:00:00Z", const std::string& expires = "2027-01-07T00:00:00Z")
    {
        return std::format(R"({{"schema":1,"kind":"show-pc-outside-games","sequence":{},"generated":"{}","expires":"{}","games":[{}]}})",
                           sequence, generated, expires, joined(games));
    }

    outside::document parsed(const std::string& body)
    {
        std::string error;
        const auto result = outside::parse(body, error);
        CHECK(result && error.empty());
        return result.value_or(outside::document{});
    }

    struct host
    {
        std::map<std::string, outside::http_answer> answers;
        std::map<std::string, std::string> properties;
        std::vector<std::string> asked, notes;
        std::int64_t now = *release_index::parse_utc(now_text);
        bool readable{true};
        release_index::seen_sequences seen{{
            [this](const std::string& key) -> std::optional<std::string>
            {
                const auto found = properties.find(key);
                return !readable || found == properties.end() ? std::nullopt : std::optional(found->second);
            },
            [this](const std::string& key, const std::uint64_t value) { if (readable) properties[key] = std::to_string(value); },
            [this] { return readable; },
            [this](const std::string& line) { notes.push_back(line); },
        }};

        void publish(const std::string& body, const std::string& signature)
        {
            answers[std::string(base) + "/outside-games.json"] = {true, {}, 200, body};
            answers[std::string(base) + "/outside-games.json.sig"] = {true, {}, 200, signature};
        }

        outside::io io()
        {
            return {
                [this](const std::string& url)
                {
                    asked.push_back(url);
                    const auto found = answers.find(url);
                    return found == answers.end() ? outside::http_answer{false, "no connection", 0, {}} : found->second;
                },
                [] { return std::string(base); },
                [this] { return now; },
                [] { return std::vector{current.pub, next.pub}; },
                &seen,
                [this](const std::string& line) { notes.push_back(line); },
            };
        }

        std::optional<outside::document> fetch()
        {
            std::string error;
            return outside::fetch(io(), error);
        }

        // Only the list and its signature were ever asked for.
        bool asked_only_the_list() const
        {
            return std::ranges::all_of(asked, [](const std::string& url)
            {
                return url == std::string(base) + "/outside-games.json" || url == std::string(base) + "/outside-games.json.sig";
            });
        }
    };

    std::string replaced(std::string text, const std::string& from, const std::string& to)
    {
        const auto at = text.find(from);
        CHECK(at != text.npos);
        return at == text.npos ? text : text.replace(at, from.size(), to);
    }
}

TEST(outside_games_are_switched_off_in_an_ordinary_build)
{
#ifndef LAUNCHER_OUTSIDE_GAMES
    CHECK(!outside::built_in());
#endif
}

TEST(outside_games_whose_author_is_not_ready_stay_out_of_public_builds)
{
    std::vector<std::string> players, all;
    for (const auto& entry : outside::known_games)
    {
        if (outside::shown(entry, false)) players.emplace_back(entry.game);
        if (outside::shown(entry, true)) all.emplace_back(entry.game);
    }
    // Changing this line is the decision that players get a game: its author's yes and our go come first.
    CHECK(players == std::vector<std::string>{"show15"});
    CHECK(all.size() == outside::known_games.size());
}

TEST(outside_known_games_have_distinct_keys_and_valid_repositories)
{
    std::set<std::string_view> keys;
    for (const auto& entry : outside::known_games)
    {
        CHECK(keys.insert(entry.game).second);
        CHECK(!release_index::file_name(entry.repo).empty());
        CHECK(outside::known_game(entry.game) == &entry);
        // In one list with ours, so the number stands in the same place.
        CHECK(std::string_view(entry.name).starts_with("MLB The Show ") && std::string_view(entry.name) != entry.original);
        // Discord shows the tile's title, and a picture of its own key.
        const auto shown = presence::game_of(entry.game);
        CHECK(shown && presence::title_of(*shown) == entry.name && presence::image_of(*shown) == entry.game);
    }
    CHECK(!outside::known_game("show23"));
}

TEST(outside_list_offers_the_newest_checked_version)
{
    host server;
    const auto body = list({game({release("0.4.4"), release("0.10.0"), release("0.5.0")})});
    server.publish(body, sign(current, body));
    const auto found = server.fetch();
    CHECK(found && found->sequence == 5);
    CHECK(server.asked_only_the_list() && server.asked.size() == 2);
    CHECK(server.properties[outside::sequence_key] == "5");
    if (!found) return;
    const auto offer = outside::choose(*found, fixture, {}, launcher);
    CHECK(offer.state == outside::status::available && offer.found && offer.found->version == "0.10.0");
    CHECK(offer.found && offer.found->sha256 == std::string(64, 'a') && offer.found->size == 10);
    CHECK(offer.found && outside::download_url(fixture, *offer.found) ==
          "https://github.com/example-owner/example-game/releases/download/0.10.0/Example-0.10.0-win64.zip");
    // The key a later launcher signs with is accepted as well.
    server.publish(body, sign(next, body));
    CHECK(server.fetch().has_value());
}

TEST(outside_list_problems_never_ask_anybody_else)
{
    const auto good = list({game({release("0.5.0")})});
    const auto refused = [](host& server, const std::string& why)
    {
        std::string error;
        CHECK(!outside::fetch(server.io(), error));
        CHECK(error.find(why) != error.npos);
        CHECK(server.asked_only_the_list());
        CHECK(!server.notes.empty() && server.notes.back().ends_with("; nothing new is offered"));
    };
    host unreachable;
    refused(unreachable, "unreachable");

    host missing;
    missing.answers[std::string(base) + "/outside-games.json"] = {true, {}, 404, "not found"};
    refused(missing, "HTTP 404");

    host without_signature;
    without_signature.answers[std::string(base) + "/outside-games.json"] = {true, {}, 200, good};
    refused(without_signature, "the signature is unreachable");

    host foreign;
    foreign.publish(good, sign(stranger, good));
    refused(foreign, "the signature does not verify");
    CHECK(foreign.properties.empty());

    host changed;
    changed.publish(replaced(good, std::string(64, 'a'), std::string(64, 'b')), sign(current, good));
    refused(changed, "the signature does not verify");

    // A signature of the same bytes made for the release index does not count here, nor the reverse.
    host borrowed;
    borrowed.publish(good, sign_bytes(current, good));
    refused(borrowed, "the signature does not verify");
    const std::array<release_index::public_key, 1> keys{current.pub};
    CHECK(!release_index::verify(good, sign(current, good), keys));

    host expired;
    expired.publish(good, sign(current, good));
    expired.now = *release_index::parse_utc("2027-01-07T00:00:00Z");
    refused(expired, "it has expired");

    host replayed;
    replayed.properties[outside::sequence_key] = "6";
    replayed.publish(good, sign(current, good));
    refused(replayed, "is lower than 6");
    CHECK(replayed.properties[outside::sequence_key] == "6");

    host large;
    const std::string filler(outside::max_list_bytes + 1, ' ');
    large.publish(filler, sign(current, filler));
    refused(large, "larger than allowed");

    host unconfigured;
    auto io = unconfigured.io();
    io.base = [] { return std::string{}; };
    std::string error;
    CHECK(!outside::fetch(io, error) && unconfigured.asked.empty());
}

TEST(outside_list_uses_the_numbers_seen_so_far)
{
    const auto serve = [](host& server, const std::uint64_t sequence)
    {
        const auto body = list({game({release("0.5.0")})}, sequence);
        server.publish(body, sign(current, body));
        return server.fetch().has_value();
    };
    host server;
    CHECK(serve(server, 6) && server.properties[outside::sequence_key] == "6");
    server.properties.clear();
    CHECK(!serve(server, 5) && server.notes.back().find("is lower than 6") != std::string::npos);
    CHECK(serve(server, 6) && server.properties[outside::sequence_key] == "6");

    // A player whose settings can't be read still gets a valid list, and the log says so.
    host unreadable;
    unreadable.readable = false;
    CHECK(serve(unreadable, 6) && std::ranges::any_of(unreadable.notes, [](const std::string& line) { return line.find("can't be read") != line.npos; }));
    CHECK(!serve(unreadable, 5));
}

TEST(outside_list_is_strict)
{
    const auto good = list({game({release("0.5.0")}, {"0.4.9"}), game({}, {}, true, other)});
    std::string error;
    CHECK(outside::parse(good, error).has_value());
    const auto refused = [&](const std::string& from, const std::string& to)
    {
        CHECK(!outside::parse(replaced(good, from, to), error) && !error.empty());
    };
    refused("\"schema\":1", "\"schema\":2");
    refused("show-pc-outside-games", "show-pc-test-kit");
    refused("\"sequence\":5", "\"sequence\":-5");
    refused("\"sequence\":5", "\"sequence\":5,\"sequence\":5");
    refused("\"sequence\":5", "\"sequence\":5,\"extra\":1,\"extra\":1");
    refused("2027-01-07", "2027-03-07");                                 // valid for too long
    refused("\"game\":\"fixture2\"", "\"game\":\"fixture1\"");             // a game twice
    refused("[\"0.4.9\"]", "[\"0.5.0\"]");                                 // listed and withdrawn
    refused("[\"0.4.9\"]", "[\"0.4.9\",\"0.4.9\"]");
    CHECK(!outside::parse(list({game({release("0.5.0"), release("0.5.0")})}), error)); // a release twice

    // What this launcher can't read is left out, and only that: the other game, the other releases and what was
    // withdrawn still count.
    const auto two = list({game({release("0.5.0"), release("0.4.4")}, {"0.4.9"}), game({}, {}, true, other)});
    const auto left_out = [&](const std::string& from, const std::string& to)
    {
        const auto found = outside::parse(replaced(two, from, to), error);
        CHECK(found && found->games.size() == 2 && found->games.front().releases.size() == 1 &&
              found->games.front().releases.front().version == "0.4.4" && found->games.front().withdrawn == std::vector<std::string>{"0.4.9"});
    };
    left_out("\"tag\":\"0.5.0\"", "\"tag\":\"0.5.1\"");                     // another tag than the version
    left_out("\"tag\":\"0.5.0\"", "\"tag\":\"../0.5.0\"");
    left_out("\"version\":\"0.5.0\"", "\"version\":\"0.5\"");
    left_out("\"version\":\"0.5.0\"", "\"version\":\"0.5.0-beta.1\"");
    left_out("Example-0.5.0-win64.zip", "../Example.zip");
    left_out("Example-0.5.0-win64.zip", "a/b.zip");
    left_out("Example-0.5.0-win64.zip", "Example.exe");
    left_out("Example-0.5.0-win64.zip", "a?b.zip");
    left_out("\"size\":10", "\"size\":0");
    left_out("\"size\":10", "\"size\":99999999999");
    left_out("\"size\":10", "\"size\":\"10\"");
    left_out("\"size\":10", "\"later\":1,\"later\":1,\"size\":10");
    left_out(std::string(64, 'a'), std::string(64, 'A'));
    left_out(std::string(64, 'a'), std::string(63, 'a'));
    left_out("\"min_launcher\":\"1.9.16\"", "\"min_launcher\":\"\"");
    for (const auto& [from, to] : std::vector<std::pair<std::string, std::string>>{{"\"offered\":true", "\"offered\":1"},
        {"\"game\":\"fixture1\"", "\"game\":\"../x\""}, {"example-owner/example-game", "example-owner"}})
    {
        const auto found = outside::parse(replaced(two, from, to), error);
        CHECK(found && found->games.size() == 1 && found->games.front().game == "fixture2");
    }
    for (const auto* odd : {"7", "\"0.4\"", "\"0.6.0-beta.1\""})
    {
        const auto found = outside::parse(replaced(two, "[\"0.4.9\"]", std::string("[") + odd + ",\"0.4.9\"]"), error);
        CHECK(found && found->games.front().withdrawn == std::vector<std::string>{"0.4.9"} && found->games.front().releases.size() == 2);
    }
    CHECK(!outside::parse("", error));
    CHECK(!outside::parse("[]", error));

    // A field of a later launcher, anywhere, takes nothing away from this one.
    for (const auto* place : {"\"sequence\":5", "\"offered\":true", "\"size\":10"})
    {
        const auto later = outside::parse(replaced(good, place, std::string("\"later\":{\"x\":[1]},") + place), error);
        CHECK(later && later->games.size() == 2 && later->games.front().releases.size() == 1 &&
              later->games.front().withdrawn == std::vector<std::string>{"0.4.9"});
    }
    CHECK(!outside::parse(good + "x", error));

    const auto with_v = replaced(good, "\"tag\":\"0.5.0\"", "\"tag\":\"v0.5.0\"");
    CHECK(outside::parse(with_v, error).has_value());
    std::vector<std::string> many;
    for (std::size_t i = 0; i <= outside::max_releases; ++i) many.push_back(release("0.5." + std::to_string(i)));
    CHECK(outside::parse(list({game(many)}), error)->games.empty());
}

TEST(outside_list_says_what_a_version_needs)
{
    std::string error;
    const auto needs = [&](const std::string& value) -> std::optional<std::vector<std::string>>
    {
        const auto body = list({game({replaced(release("0.5.0"), "\"min_launcher\":\"1.9.16\"", "\"min_launcher\":\"1.9.16\",\"needs\":" + value)})});
        const auto parsed = outside::parse(body, error);
        return parsed && !parsed->games.front().releases.empty() ? std::optional(parsed->games.front().releases.front().needs) : std::nullopt;
    };
    CHECK(needs(R"(["avx2","fma","directx12"])") == (std::vector<std::string>{"avx2", "fma", "directx12"}));
    CHECK(needs("[]") == std::vector<std::string>{});
    // A word of a later launcher is kept, so that it can be named in the log.
    CHECK(needs(R"(["avx512"])") == std::vector<std::string>{"avx512"});
    for (const auto* wrong : {"null", "\"avx2\"", "[7]", "[\"\"]", "[\"AVX2\"]", "[\"a b\"]", "[\"avx2\",\"avx2\"]", R"(["avx2"],"needs":["fma"])",
                              R"(["a","b","c","d","e","f","g","h","i"])"})
        CHECK(!needs(wrong)); // only this version is left out

    // Another need is another offer: the player gets to see it before the download.
    outside::offer answer{outside::status::available};
    answer.found = outside::release{"0.5.0", "0.5.0", "Example-0.5.0-win64.zip", std::string(64, 'a'), "1.9.16", 10, {"directx12"}};
    auto seen = *answer.found;
    CHECK(outside::still_offers(answer, seen));
    seen.needs.clear();
    CHECK(!outside::still_offers(answer, seen));
}

TEST(outside_list_says_whether_a_version_copies_the_large_files)
{
    std::string error;
    const auto copies = [&](const std::string& more) -> std::optional<bool>
    {
        const auto parsed = outside::parse(list({game({replaced(release("0.5.0"), "\"min_launcher\":\"1.9.16\"", "\"min_launcher\":\"1.9.16\"" + more)})}), error);
        return parsed && !parsed->games.front().releases.empty() ? std::optional(parsed->games.front().releases.front().copies_data) : std::nullopt;
    };
    CHECK(copies("") == true && copies(",\"copies_data\":true") == true && copies(",\"copies_data\":false") == false);
    CHECK(copies(",\"copies_data\":false,\"needs\":[\"avx2\"]") == false);
    for (const auto* wrong : {",\"copies_data\":0", ",\"copies_data\":\"no\"", ",\"copies_data\":true,\"copies_data\":true"}) CHECK(!copies(wrong));
}

TEST(outside_list_describes_the_server_beside_a_game)
{
    std::string error;
    const std::string good = R"({"program":"server/python/python.exe","arguments":["-B","{program}/server/server.py","--port","{port}"],"ready":"/health",)"
        R"("game_arguments":["--online"],"content":["items.xml"],"from_folder":["-B","{program}/server/read.py","--dump","{game}"],"from_image":[]})";
    const auto server = [&](const std::string& value) -> std::optional<outside::local_server>
    {
        const auto body = list({game({replaced(release("0.5.0"), "\"min_launcher\":\"1.9.16\"", "\"min_launcher\":\"1.9.16\",\"server\":" + value)})});
        const auto parsed = outside::parse(body, error);
        return parsed && !parsed->games.front().releases.empty() ? parsed->games.front().releases.front().server : std::nullopt;
    };
    const auto found = server(good);
    CHECK(found && found->program == "server/python/python.exe" && found->arguments.size() == 4 && found->arguments[3] == "{port}");
    CHECK(found && found->ready == "/health" && found->game_arguments == std::vector<std::string>{"--online"} && found->from_image.empty());
    // As it is written into an installed version's record, and back.
    rapidjson::Document again;
    again.Parse(outside::to_json(*found).c_str());
    CHECK(outside::parse_server(again) == found);
    // A field or a word of a later launcher doesn't take the whole list away; the word only counts at the start.
    CHECK(server(replaced(good, "{\"program\"", "{\"later\":1,\"program\"")) == found);
    CHECK(server(replaced(good, "{port}", "{later}")).has_value());

    for (const auto& [from, to] : std::vector<std::pair<std::string, std::string>>{
        {"server/python/python.exe", "../python.exe"}, {"server/python/python.exe", "C:/python.exe"}, {"server/python/python.exe", "server//python.exe"},
        {"server/python/python.exe", "server/python"}, {"server/python/python.exe", ""}, {"server/python/python.exe", "/python.exe"},
        {"/health", "health"}, {"/health", "/he alth"}, {"/health", "/x\\r\\nHost"}, {"items.xml", "../items.xml"}, {"items.xml", ""},
        {"\"-B\"", "7"}, {"\"-B\"", "\"a\\\"b\""}, {"\"-B\"", "\"\\u00e9\""}, {"\"-B\"", "\"\""}, {"[\"--online\"]", "\"--online\""},
        {"\"from_image\":[]", "\"from_image\":[],\"from_image\":[]"}, {",\"from_image\":[]", ""}})
        CHECK(!server(replaced(good, from, to)));
    CHECK(!server("null") && !server("[]"));

    // The list can start files of the checked ZIP, never code of its own.
    const std::string script = "\"-B\",\"{program}/server/server.py\"";
    for (const auto* code : {"\"-c\",\"print(1)\"", "\"-cprint(1)\"", "\"-B\",\"-c\",\"print(1)\",\"{program}/server/server.py\"", "\"-Bc\",\"print(1)\"",
                             "\"-m\",\"http.server\"", "\"-\"", "\"-i\",\"{program}/server/server.py\"", "\"-X\",\"importtime\",\"{program}/server/server.py\"", "\"-X\",\"dev\",\"{program}/server/server.py\"",
                             "\"--version\"", "\"{game}/server.py\"", "\"{progress}/server.py\"", "\"{content}/server.py\"", "\"C:/server.py\"", "\"server.py\"",
                             "\"{program}/../server.py\"", "\"{program}//server.py\"", "\"{program}/\"", "\"{program}server.py\"", "\"{read_image}\"",
                             "\"{program}/server.py\"", "\"{program}/server/python/timeit.py\"", "\"{program}/server/python/python313.zip\"", "\"{program}/server/server\"",
                             "\"{program}/other/server.py\"", "\"{program}/server/server.pyc\""})
    {
        CHECK(!server(replaced(good, script, code)));
        CHECK(!server(replaced(good, "\"-B\",\"{program}/server/read.py\"", code)));
        if (std::string_view(code) != "\"{read_image}\"") CHECK(!server(replaced(good, "\"from_image\":[]", std::string("\"from_image\":[") + code + "]")));
    }
    CHECK(!server(replaced(good, "[" + script + ",\"--port\",\"{port}\"]", "[]")));
    // No word after it names another place on this PC, in the network or beside the program.
    for (const auto* word : {"\\\\\\\\pc\\\\share", "//pc/share", "/etc", "C:/x", "file://x", "{content}/../x", "--out={program}/server", "{program}", "--out=/x"})
    {
        CHECK(!server(replaced(good, "\"--port\"", std::string("\"") + word + "\"")));
        CHECK(!server(replaced(good, "\"--online\"", std::string("\"") + word + "\"")));
        CHECK(!server(replaced(good, "\"{game}\"]", std::string("\"{game}\",\"") + word + "\"]")));
        CHECK(!server(replaced(good, "\"from_image\":[]", std::string("\"from_image\":[\"{read_image}\",\"") + word + "\",\"{content}\"]")));
    }
    for (const auto* own : {"--game={content}", "--eboot=x", "--data=x"}) CHECK(!server(replaced(good, "\"--online\"", std::string("\"") + own + "\"")));
    // A disc image is read by the launcher's own reader or not at all.
    for (const auto* reader : {"\"-B\",\"{read_image}\",\"{game}\",\"{content}\",\"x\"", "\"{read_image}\",\"{game}\",\"{content}\"", "\"-B\",\"{read_image}\",\"{content}\",\"{game}\"",
                               "\"-B\",\"{program}/server/read.py\",\"--dump\",\"{game}\"", "\"-B\",\"{program}/server/read.py\""})
        CHECK(!server(replaced(good, "\"from_image\":[]", std::string("\"from_image\":[") + reader + "]")));
    // Without -B Python would write files beside the program, and it would count as changed ever after.
    CHECK(!server(replaced(good, "\"-B\",\"{program}/server/server.py\"", "\"{program}/server/server.py\"")));
    CHECK(!server(replaced(good, "\"-B\",\"{program}/server/read.py\"", "\"{program}/server/read.py\"")));
    CHECK(!server(replaced(good, "\"-B\",\"{program}/server/server.py\"", "\"-B\",\"-B\",\"{program}/server/server.py\"")));
    // The player's copy is only read, never a place to write to.
    for (const auto* words : {"\"--out\",\"{game}\"", "\"--out\",\"{game}/x\"", "\"--log-file={game}/x\"", "\"{game}\"", "\"--dump\",\"{game}/x\""})
    {
        CHECK(!server(replaced(good, "\"--dump\",\"{game}\"", words)));
        CHECK(!server(replaced(good, "\"--port\",\"{port}\"", words)));
    }
    CHECK(!server(replaced(good, "\"--port\",\"{port}\"", "\"--dump\",\"{game}\"")));
    for (const auto* word : {"--server-host=example.org", "--server-host={port}.example.org", "--server-host", "--server-port=80", "--online-id=x", "--online-trace", "--fullscreen",
                             "{port}", "={port}", "--Data={port}", "--server-port={port}0", "--server-port={progress}", "online"})
        CHECK(!server(replaced(good, "\"--online\"", std::string("\"") + word + "\"")));
    for (const auto* word : {"--online", "--server-port={port}", "--fls-port={port2}"}) CHECK(server(replaced(good, "\"--online\"", std::string("\"") + word + "\"")).has_value());
    // What comes after the file is the file's own business. A disc image is read by the launcher's own reader.
    CHECK(server(replaced(good, "\"--port\"", "\"-c\"")).has_value());
    CHECK(server(replaced(good, "\"from_image\":[]", "\"from_image\":[\"-B\",\"{read_image}\",\"{game}\",\"{content}\"]")).has_value());

    // Another server is another offer.
    outside::offer answer{outside::status::available};
    answer.found = outside::release{"0.5.0", "0.5.0", "Example-0.5.0-win64.zip", std::string(64, 'a'), "1.9.16", 10, {}, found};
    auto seen = *answer.found;
    CHECK(outside::still_offers(answer, seen));
    seen.server->arguments.pop_back();
    CHECK(!outside::still_offers(answer, seen));
}

TEST(outside_versions_have_three_plain_numbers)
{
    for (const auto* good : {"0.5.0", "10.20.30", "0.0.0"}) CHECK(outside::is_version(good));
    for (const auto* bad : {"", "1", "0.5", "0.5.0" ".1", "0.05.0", "0.5.0-beta.1", "0.5.0+1", "v0.5.0", "0..5", ".0.5", "0.5.", "0.5.1234567890"})
        CHECK(!outside::is_version(bad));
}

TEST(outside_choice_never_goes_back_unless_the_version_was_withdrawn)
{
    const auto list_with = [](const std::vector<std::string>& versions, const std::vector<std::string>& withdrawn, const bool offered = true)
    {
        std::vector<std::string> releases;
        for (const auto& version : versions) releases.push_back(release(version));
        return parsed(list({game(releases, withdrawn, offered)}));
    };
    using outside::status;
    const auto normal = list_with({"0.4.4", "0.5.0"}, {});
    CHECK(outside::choose(normal, fixture, "0.5.0", launcher).state == status::up_to_date);
    CHECK(outside::choose(normal, fixture, "0.6.0", launcher).state == status::up_to_date);
    CHECK(outside::choose(normal, fixture, "0.4.4", launcher).state == status::available);

    const auto back = list_with({"0.4.4"}, {"0.5.0"});
    const auto older = outside::choose(back, fixture, "0.5.0", launcher);
    CHECK(older.withdrawn && older.state == status::available && older.found && older.found->version == "0.4.4");
    CHECK(!outside::choose(back, fixture, "0.4.4", launcher).withdrawn);
    CHECK(outside::choose(back, fixture, "0.4.4", launcher).state == status::up_to_date);

    const auto nothing_left = outside::choose(list_with({}, {"0.5.0"}), fixture, "0.5.0", launcher);
    CHECK(nothing_left.withdrawn && nothing_left.state == status::not_offered && !nothing_left.found);

    const auto switched_off = outside::choose(list_with({"0.5.0"}, {"0.4.4"}, false), fixture, "0.4.4", launcher);
    CHECK(switched_off.withdrawn && switched_off.state == status::not_offered && !switched_off.found);
}

TEST(outside_an_older_version_is_never_offered_because_the_newest_cant_be_read)
{
    using outside::status;
    const auto good = list({game({release("0.4.4"), release("0.5.0")}, {"0.4.9"})});
    // The file is of a kind this launcher doesn't know, and the entry says which launcher does.
    const auto later = [&](const std::string& version, const std::string& needed)
    {
        auto body = replaced(good, "\"name\":\"Example-0.5.0-win64.zip\"", "\"name\":\"Example-0.5.0-win64.7z\"");
        const auto at = body.find("\"tag\":\"0.5.0\"");
        CHECK(at != body.npos);
        auto entry = body.substr(at);
        entry = replaced(replaced(entry, "\"version\":\"0.5.0\"", "\"version\":\"" + version + "\""), "\"min_launcher\":\"1.9.16\"", "\"min_launcher\":\"" + needed + "\"");
        return parsed(body.substr(0, at) + entry);
    };
    for (const auto* installed : {"", "0.4.4", "0.4.9"})
        for (const auto* version : {"0.5.0", "0.5.0-beta.1"})
        {
            const auto told = outside::choose(later(version, "9.0.0"), fixture, installed, launcher);
            CHECK(told.state == status::needs_launcher && !told.found && told.needs_launcher == "9.0.0" && told.needs_version == version);
            CHECK(told.withdrawn == (std::string_view(installed) == "0.4.9")); // the news about a bad version still comes
            const auto quiet = outside::choose(later(version, "1.0.0"), fixture, installed, launcher);
            CHECK(quiet.state == status::not_offered && !quiet.found);
        }
    CHECK(outside::choose(later("<b>0.5.0</b>", "9.0.0"), fixture, "", launcher).state == status::not_offered);
    // An unreadable older one changes nothing.
    CHECK(outside::choose(later("0.4.0", "9.0.0"), fixture, "", launcher).found->version == "0.4.4");
    // Listed and withdrawn stays a contradiction, also when the entry can't be read.
    std::string error;
    CHECK(!outside::parse(replaced(replaced(good, "Example-0.5.0-win64.zip", "Example.7z"), "[\"0.4.9\"]", "[\"0.5.0\"]"), error));
}

TEST(outside_the_list_corrects_how_an_installed_version_is_started)
{
    const auto now = parsed(list({game({release("0.4.4"), release("0.5.0")})}));
    const auto answer = outside::choose(now, fixture, "0.5.0", launcher);
    CHECK(answer.state == outside::status::up_to_date && answer.same && answer.same->version == "0.5.0");
    CHECK(outside::choose(now, fixture, "0.4.4", launcher).same->version == "0.4.4");
    CHECK(!outside::choose(now, fixture, "0.5.0", "1.0.0").same); // the entry is for later launchers
    CHECK(!outside::choose(now, fixture, "0.4.3", launcher).same && !outside::choose(now, fixture, "", launcher).same);

    auto listed = *answer.same;
    listed.server = outside::local_server{.program = "server/right.exe", .ready = "/health"};
    listed.copies_data = false;
    outside::package installed;
    installed.version = "0.5.0";
    installed.sha256 = listed.sha256;
    installed.server = outside::local_server{.program = "server/wrong.exe", .ready = "/health"};
    auto different = installed;
    outside::correct(installed, listed);
    CHECK(installed.server == listed.server && !installed.copies_data);
    // Another ZIP under the same number isn't what the list describes.
    different.sha256 = std::string(64, 'b');
    outside::correct(different, listed);
    CHECK(different.server->program == "server/wrong.exe" && different.copies_data);
}

TEST(outside_an_old_answer_counts_only_while_the_list_still_says_the_same)
{
    const auto shown = outside::choose(parsed(list({game({release("0.5.0")})})), fixture, {}, launcher);
    CHECK(shown.found.has_value());
    if (!shown.found) return;
    const auto asked_again = [&](const std::string& body) { return outside::still_offers(outside::choose(parsed(body), fixture, {}, launcher), *shown.found); };
    CHECK(asked_again(list({game({release("0.5.0")})}, 6)));
    CHECK(!asked_again(list({game({}, {"0.5.0"})}, 6)));                    // withdrawn
    CHECK(!asked_again(list({game({release("0.5.0")}, {}, false)}, 6)));    // switched off
    CHECK(!asked_again(list({game({release("0.5.0"), release("0.5.1")})}, 6))); // a newer one
    CHECK(!asked_again(replaced(list({game({release("0.5.0")})}, 6), std::string(64, 'a'), std::string(64, 'b'))));
    CHECK(!asked_again(replaced(list({game({release("0.5.0")})}, 6), "\"size\":10", "\"size\":11")));
    CHECK(!outside::still_offers({}, *shown.found));                         // the list couldn't be read
}

TEST(outside_withdrawals_are_learned_again_after_an_hour_and_without_the_settings)
{
    using namespace std::chrono;
    const steady_clock::time_point start{hours(1000)};
    const auto answer = [&](const std::vector<std::string>& withdrawn)
    {
        return outside::choose(parsed(list({game({release("0.4.4")}, withdrawn)})), fixture, "0.5.0", launcher);
    };
    outside::withdrawal_news news;
    CHECK(news.is_old(start) && news.with({}).empty());
    news.learn({}, start); // the list couldn't be read
    CHECK(news.is_old(start));
    news.learn(answer({}), start);
    CHECK(!news.is_old(start) && !news.is_old(start + minutes(59)) && news.is_old(start + minutes(60)));

    // Two hours later the version was withdrawn. It counts even when nothing could be saved.
    news.learn(answer({"0.5.0"}), start + hours(2));
    CHECK(news.with({}) == std::vector<std::string>{"0.5.0"} && !news.is_old(start + hours(2)));
    CHECK(news.with({"0.4.1", "0.5.0"}) == std::vector<std::string>({"0.4.1", "0.5.0"}));
    // An unreadable list, or one without the game, takes nothing back.
    news.learn({}, start + hours(4));
    CHECK(news.is_old(start + hours(4)) && news.with({}).size() == 1);
    news.learn(outside::choose(parsed(list({})), fixture, "0.5.0", launcher), start + hours(4));
    CHECK(!news.is_old(start + hours(4)) && news.with({}).size() == 1);
}

TEST(outside_withdrawn_versions_are_remembered_as_a_whole)
{
    const auto answer = outside::choose(parsed(list({game({release("0.4.4")}, {"0.5.0", "0.4.1"})})), fixture, "0.4.4", launcher);
    CHECK(answer.listed && !answer.withdrawn && answer.withdrawn_versions == std::vector<std::string>({"0.5.0", "0.4.1"}));
    CHECK(!outside::choose(parsed(list({})), fixture, "0.4.4", launcher).listed);
    CHECK(outside::join_versions(answer.withdrawn_versions) == "0.5.0,0.4.1" && outside::join_versions({}).empty());
    CHECK(outside::split_versions("0.5.0,0.4.1") == answer.withdrawn_versions);
    CHECK(outside::split_versions(",x,0.5.0,,../0.4,") == std::vector<std::string>{"0.5.0"} && outside::split_versions("").empty());
}

TEST(outside_choice_keeps_to_the_compiled_in_repository)
{
    const auto moved = parsed(list({game({release("0.5.0")}, {}, true, {fixture.game, "somebody-else/example-game"})}));
    const auto offer = outside::choose(moved, fixture, {}, launcher);
    CHECK(offer.state == outside::status::not_offered && !offer.found);
    CHECK(outside::choose(moved, other, {}, launcher).state == outside::status::not_offered);
}

TEST(outside_choice_names_the_launcher_a_version_needs)
{
    const auto newer = parsed(list({game({release("0.4.4", "1.9.16"), release("0.5.0", "1.9.17")})}));
    const auto offer = outside::choose(newer, fixture, {}, launcher);
    CHECK(offer.state == outside::status::needs_launcher && !offer.found);
    CHECK(offer.needs_launcher == "1.9.17" && offer.needs_version == "0.5.0");
    CHECK(outside::choose(newer, fixture, {}, "1.9.17").state == outside::status::available);
    CHECK(outside::choose(newer, fixture, {}, "not a version").state == outside::status::needs_launcher);
}
