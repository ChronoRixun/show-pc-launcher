#include "std_include.hpp"
#include "test.hpp"
#include "updater/set_manifest.hpp"
#include "updater/part_store.hpp"

#include <initializer_list>
#include <tuple>

namespace
{
    std::string package(const std::string& part, const std::string& version = "0.2.9", const std::string& name = {},
                        const std::string& size = "10", const std::string& sha = std::string(64, 'a'))
    {
        return std::format(R"({{"part":"{}","version":"{}","name":"{}","size":{},"sha256":"{}"}})", part, version,
                           name.empty() ? "show23-" + part + "-" + version + ".zip" : name, size, sha);
    }

    std::string set_json(const std::string& version = "0.2.9", const std::string& channel = "stable",
                         const std::string& packages = {}, const std::string& extra = {})
    {
        const auto listed = packages.empty() ? package("emulator") + "," + package("server") + "," + package("profile") : packages;
        return std::format(R"({{"schema":1,"game":"show23","version":"{}","channel":"{}","min_launcher":"0.2.9",{}"parts":[{}]}})",
                           version, channel, extra, listed);
    }
}

TEST(set_manifest_accepts_the_strict_schema)
{
    std::string error;
    const auto parsed = set_manifest::parse(set_json(), error);
    CHECK(parsed && error.empty());
    CHECK(parsed && parsed->game == "show23" && parsed->version == "0.2.9" && parsed->min_launcher == "0.2.9");
    CHECK(parsed && parsed->packages[1].part == parts::id::server && parsed->packages[1].name == "show23-server-0.2.9.zip");
    CHECK(parsed && parsed->packages[2].size == 10 && parsed->packages[2].sha256 == std::string(64, 'a'));
    // A part kept from an earlier set names that set's version.
    CHECK(set_manifest::parse(set_json("0.2.10", "stable", package("emulator", "0.2.10") + "," + package("server") + "," +
                                       package("profile")), error));
    CHECK(set_manifest::parse(set_json("0.2.10-beta.1", "beta"), error));
}

TEST(set_manifest_rejects_unknown_shapes_and_unsafe_packages)
{
    std::string error;
    const auto ordered = [](const std::string& a, const std::string& b, const std::string& c) { return a + "," + b + "," + c; };
    for (const auto& invalid : {
             "null"s, "[]"s, set_json() + "junk", set_json() + '\0',
             set_json("0.2.9", "stable", {}, R"("extra":1,)"),                     // unknown field
             set_json("0.2.9", "beta"), set_json("0.2.9-beta.1", "stable"),        // channel and version disagree
             set_json("0.2"),                                                     // not three numbers
             set_json("0.2.9", "stable", ordered(package("server"), package("emulator"), package("profile"))),
             set_json("0.2.9", "stable", package("emulator") + "," + package("server")),
             set_json("0.2.9", "stable", ordered(package("emulator", "0.2.10"), package("server"), package("profile"))),
             set_json("0.2.9", "stable", ordered(package("emulator", "0.2.9", "../x.zip"), package("server"), package("profile"))),
             set_json("0.2.9", "stable", ordered(package("emulator", "0.2.9", "a/b.zip"), package("server"), package("profile"))),
             set_json("0.2.9", "stable", ordered(package("emulator", "0.2.9", "engine.exe"), package("server"), package("profile"))),
             set_json("0.2.9", "stable", ordered(package("emulator", "0.2.9", "same.zip"), package("server", "0.2.9", "same.zip"),
                                                 package("profile"))),
             set_json("0.2.9", "stable", ordered(package("emulator", "0.2.9", {}, "0"), package("server"), package("profile"))),
             set_json("0.2.9", "stable", ordered(package("emulator", "0.2.9", {}, "-1"), package("server"), package("profile"))),
             set_json("0.2.9", "stable", ordered(package("emulator", "0.2.9", {}, "10", std::string(64, 'A')), package("server"),
                                                 package("profile"))),
             set_json("0.2.9", "stable", ordered(package("emulator", "0.2.9", {}, "10", std::string(63, 'a')), package("server"),
                                                 package("profile"))),
         })
        CHECK(!set_manifest::parse(invalid, error) && !error.empty());
}

TEST(set_manifest_offer_checks_game_release_channel_and_launcher)
{
    std::string error;
    const auto set = *set_manifest::parse(set_json(), error);
    const auto beta = *set_manifest::parse(set_json("0.2.10-beta.1", "beta"), error);
    using release_channel::channel;
    CHECK(set_manifest::offer_error(set, "show23", "0.2.9", false, "1.0.0-beta.1", channel::stable).empty());
    CHECK(!set_manifest::offer_error(set, "show24", "0.2.9", false, "1.0.0-beta.1", channel::stable).empty());
    CHECK(!set_manifest::offer_error(set, "show23", "0.2.10", false, "1.0.0-beta.1", channel::stable).empty());
    CHECK(!set_manifest::offer_error(set, "show23", "0.2.9", true, "1.0.0-beta.1", channel::stable).empty());
    CHECK(!set_manifest::offer_error(set, "show23", "0.2.9", false, "0.2.8", channel::stable).empty());
    CHECK(set_manifest::offer_error(beta, "show23", "0.2.10-beta.1", true, "1.0.0-beta.1", channel::beta).empty());
    CHECK(!set_manifest::offer_error(beta, "show23", "0.2.10-beta.1", true, "1.0.0-beta.1", channel::stable).empty());
}

TEST(set_manifest_carries_overlay_support_only_to_the_emulator)
{
    std::string error;
    const std::vector<parts::file> files{{"fixture.bin", 1, std::string(64, 'a')}};
    const auto capable = set_manifest::parse(set_json("0.2.9", "stable", {},
        R"("capabilities":["some-future-capability","mod-overlay-v1"],)"), error);
    CHECK(capable && error.empty());
    if (!capable) return;
    for (const auto part : set_manifest::runtime_parts)
    {
        const auto manifest = parts::parse(set_manifest::part_manifest_json(*capable, part, files), error);
        CHECK(manifest && manifest->mod_overlay == (part == parts::id::emulator));
    }
    const auto legacy = set_manifest::parse(set_json(), error);
    const auto legacy_emulator = parts::parse(set_manifest::part_manifest_json(*legacy, parts::id::emulator, files), error);
    CHECK(legacy_emulator && !legacy_emulator->mod_overlay);
    const auto unknown = set_manifest::parse(set_json("0.2.9", "stable", {},
        R"("capabilities":["mod-overlay-v2"],)"), error);
    const auto unknown_emulator = parts::parse(set_manifest::part_manifest_json(*unknown, parts::id::emulator, files), error);
    CHECK(unknown_emulator && !unknown_emulator->mod_overlay);
    for (const auto extra : {
        R"("capabilities":"mod-overlay-v1",)",
        R"("capabilities":[42],)",
        R"("capabilities":["mod-overlay-v1","mod-overlay-v1"],)",
        R"("capabilities":[],"capabilities":["mod-overlay-v1"],)"
    })
        CHECK(!set_manifest::parse(set_json("0.2.9", "stable", {}, extra), error));
}

TEST(set_manifest_carries_start_over_only_to_supported_server_parts)
{
    const std::vector<parts::file> files{{"fixture.bin", 1, std::string(64, 'a')}};
    for (const std::string_view game : {"show20", "show21", "show22", "show23", "show24", "show24intl"})
    {
        for (const auto* caps : {R"("capabilities":["start-over-v1","future-v1","offline-only-v1"],)",
            R"("capabilities":["start-over-v2","offline-only-v1"],)", ""})
        {
            std::string error;
            auto source = set_json("0.2.9", "stable", {}, caps);
            for (auto at = source.find("show23"); at != source.npos; at = source.find("show23", at + game.size()))
                source.replace(at, 6, game);
            const auto set = set_manifest::parse(source, error);
            CHECK(set);
            if (!set) continue;
            const bool available = (game == "show20" || game == "show23" || game == "show24") &&
                std::string_view(caps).find("\"start-over-v1\"") != std::string_view::npos;
            CHECK(set->start_over == available);
            parts::installed_runtime runtime;
            for (const auto part : set_manifest::runtime_parts)
            {
                auto manifest = parts::parse(set_manifest::part_manifest_json(*set, part, files), error);
                CHECK(manifest && manifest->start_over == (available && part == parts::id::server));
                runtime.manifests[parts::index(part)] = std::move(manifest);
            }
            CHECK(parts::supports_start_over(runtime) == available);
        }
    }
}

TEST(set_manifest_carries_show20_ratings_support_only_to_the_server)
{
    std::string error;
    const std::vector<parts::file> files{{"card_import.py", 1, std::string(64, 'a')}};
    const auto with_ratings = set_json("0.2.9", "stable", {}, R"("capabilities":["ratings-import-v1"],)");
    auto show20 = with_ratings;
    for (auto at = show20.find("show23"); at != show20.npos; at = show20.find("show23", at + 6))
        show20.replace(at, 6, "show20");
    const auto capable = set_manifest::parse(show20, error);
    const auto other = set_manifest::parse(with_ratings, error);
    const auto legacy = set_manifest::parse(set_json(), error);
    CHECK(capable && capable->ratings_import);
    CHECK(other && !other->ratings_import);
    CHECK(legacy && !legacy->ratings_import);
    if (!capable || !legacy) return;
    parts::installed_runtime runtime;
    for (const auto part : set_manifest::runtime_parts)
    {
        auto manifest = parts::parse(set_manifest::part_manifest_json(*capable, part, files), error);
        CHECK(manifest && manifest->ratings_import == (part == parts::id::server));
        runtime.manifests[parts::index(part)] = std::move(manifest);
    }
    CHECK(parts::supports_ratings_import(runtime));
    runtime.manifests[parts::index(parts::id::server)] =
        parts::parse(set_manifest::part_manifest_json(*legacy, parts::id::server, files), error);
    CHECK(!parts::supports_ratings_import(runtime));
}

TEST(set_manifest_carries_show20_art_overlay_108_only_to_the_server)
{
    std::string error;
    const std::vector<parts::file> files{{"olserver.py", 1, std::string(64, 'a')}};
    const auto with_art = set_json("0.2.9", "stable", {}, R"("capabilities":["ratings-import-v1","art-overlay-108-v1"],)");
    auto show20 = with_art;
    for (auto at = show20.find("show23"); at != show20.npos; at = show20.find("show23", at + 6))
        show20.replace(at, 6, "show20");
    const auto capable = set_manifest::parse(show20, error);
    const auto other = set_manifest::parse(with_art, error);
    const auto legacy = set_manifest::parse(set_json(), error);
    CHECK(capable && capable->art_overlay_108 && capable->ratings_import);
    CHECK(other && !other->art_overlay_108);
    CHECK(legacy && !legacy->art_overlay_108);
    if (!capable || !legacy) return;
    parts::installed_runtime runtime;
    for (const auto part : set_manifest::runtime_parts)
    {
        auto manifest = parts::parse(set_manifest::part_manifest_json(*capable, part, files), error);
        CHECK(manifest && manifest->art_overlay_108 == (part == parts::id::server));
        runtime.manifests[parts::index(part)] = std::move(manifest);
    }
    CHECK(parts::supports_art_overlay_108(runtime));
    runtime.manifests[parts::index(parts::id::server)] =
        parts::parse(set_manifest::part_manifest_json(*legacy, parts::id::server, files), error);
    CHECK(!parts::supports_art_overlay_108(runtime));
    // Only the server part may carry it.
    auto engine = set_manifest::part_manifest_json(*capable, parts::id::emulator, files);
    engine.insert(1, R"("art_overlay_108_v1":true,)");
    CHECK(!parts::parse(engine, error));
}

TEST(set_manifest_writes_part_manifests_in_the_packager_format)
{
    std::string error;
    const auto set = *set_manifest::parse(set_json("0.2.10-beta.1", "beta", package("emulator", "0.2.10-beta.1") + "," +
                                                    package("server", "0.2.10-beta.1") + "," + package("profile")), error);
    const std::vector<parts::file> files{{"olserver.py", 3, std::string(64, 'a')}, {"replies/x.bin", 0, std::string(64, 'b')}};
    // json.dumps(manifest, indent=2) + "\n" from tools/package-versioned.py for the same manifest.
    const auto expected =
        "{\n  \"schema\": 1,\n  \"part\": \"server\",\n  \"version\": \"0.2.10-beta.1\",\n  \"channel\": \"beta\",\n"
        "  \"min_launcher\": \"0.2.9\",\n  \"files\": [\n    {\n      \"path\": \"olserver.py\",\n      \"size\": 3,\n"
        "      \"sha256\": \"" + std::string(64, 'a') + "\"\n    },\n    {\n      \"path\": \"replies/x.bin\",\n"
        "      \"size\": 0,\n      \"sha256\": \"" + std::string(64, 'b') + "\"\n    }\n  ],\n  \"compatibility\": {\n"
        "    \"launcher\": \">=0.2.9\",\n    \"emulator\": \"=0.2.10-beta.1\",\n    \"profile\": \"=0.2.10-beta.1\"\n  }\n}\n";
    const auto json = set_manifest::part_manifest_json(set, parts::id::server, files);
    CHECK(json == expected);
    const auto parsed = parts::parse(json, error);
    CHECK(parsed && parsed->version == "0.2.10-beta.1" && parsed->files.size() == 2 && parsed->min_launcher == "0.2.9");
}

TEST(set_manifest_preserves_strings_exactly_when_serializing_json)
{
    std::string error;
    const auto set = set_manifest::parse(set_json(), error);
    CHECK(set);
    if (!set) return;
    const std::string name = "quotes\" backslash\\ tab\t";
    const auto bytes = set_manifest::part_manifest_json(*set, parts::id::server, {{name, 1, std::string(64, 'a')}});
    rapidjson::Document doc;
    doc.Parse(bytes.data(), bytes.size());
    CHECK(!doc.HasParseError());
    if (doc.HasParseError()) return;
    const auto& path = doc["files"][0]["path"];
    CHECK(std::string_view(path.GetString(), path.GetStringLength()) == name);
    CHECK(!parts::parse(bytes, error));
}

TEST(offline_only_is_carried_by_the_active_server_manifest)
{
    std::string error;
    const std::vector<parts::file> files{{"fixture.bin", 1, std::string(64, 'a')}};
    for (const auto* game : {"show21", "show22", "show24intl"})
    {
        auto json = set_json("0.2.9", "stable", {}, R"("capabilities":["offline-only-v1"],)");
        json.replace(json.find("show23"), 6, game);
        const auto set = set_manifest::parse(json, error);
        CHECK(set && set->offline_only);
        if (!set) return;
        parts::installed_runtime active;
        for (const auto part : set_manifest::runtime_parts)
        {
            auto& manifest = active.manifests[parts::index(part)];
            manifest = parts::parse(set_manifest::part_manifest_json(*set, part, files), error);
            CHECK(manifest && manifest->international_classic == (part == parts::id::profile && set->game == "show24intl"));
            CHECK(manifest && manifest->offline_only == (part == parts::id::server));
        }
        CHECK(parts::offline_only(active));
        active.manifests[parts::index(parts::id::server)].reset();
        CHECK(!parts::offline_only(active));
    }
    CHECK(!set_manifest::parse(set_json(), error)->offline_only);
}

TEST(show21_and_show22_sets_declare_either_offline_play_or_card_import)
{
    using release_channel::channel;
    const std::vector<parts::file> files{{"fixture.bin", 1, std::string(64, 'a')}};
    const auto parse = [](const std::string& game, const std::string& capabilities)
    {
        std::string error;
        auto json = set_json("0.2.9", "stable", {}, "\"capabilities\":[" + capabilities + "],");
        json.replace(json.find("show23"), 6, game);
        return set_manifest::parse(json, error);
    };
    const auto offer = [](const set_manifest::manifest& set)
    {
        return set_manifest::offer_error(set, set.game, "0.2.9", false, "1.9.17", channel::stable);
    };
    for (const std::string game : {"show21", "show22"})
    for (const auto& [capabilities, offline, cards] : std::initializer_list<std::tuple<const char*, bool, bool>>{
        {R"("offline-only-v1")", true, false}, {R"("card-import-v1")", false, true},
        {R"("offline-only-v1","card-import-v1")", true, true}, {R"("future-v1")", false, false}})
    {
        const auto set = parse(game, capabilities);
        CHECK(set && set->offline_only == offline && set->card_import == cards);
        if (!set) continue;
        CHECK(offer(*set).empty() == (offline != cards));
        std::string needs;
        CHECK(!set_manifest::offer_error(*set, game, "0.2.9", false, "0.2.8", channel::stable, &needs).empty());
        CHECK(needs == "0.2.9"); // an older launcher is asked to update, whatever the set declares
        for (const auto part : set_manifest::runtime_parts)
        {
            std::string error;
            const auto manifest = parts::parse(set_manifest::part_manifest_json(*set, part, files), error);
            const bool server = part == parts::id::server;
            CHECK(manifest && manifest->offline_only == (server && offline) && manifest->card_import == (server && cards));
        }
    }
    // The other games neither know the name nor get the new check.
    for (const auto* game : {"show20", "show23", "show24", "show24intl"})
    {
        const auto set = parse(game, R"("card-import-v1")");
        CHECK(set && !set->card_import && offer(*set).empty());
    }
    std::string error;
    auto misplaced = set_manifest::part_manifest_json(*parse("show21", R"("offline-only-v1")"), parts::id::emulator, files);
    misplaced.insert(1, R"("card_import_v1":true,)");
    CHECK(!parts::parse(misplaced, error));
}
