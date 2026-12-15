#include "std_include.hpp"
#include "test.hpp"
#include "games/show24/online.hpp"
#include "updater/part_store.hpp"
#include "updater/set_manifest.hpp"
#include <utils/property_keys.hpp>

#include <map>

namespace
{
    using namespace show24::online;

    std::string show24_set(const std::string& capabilities)
    {
        std::string parts;
        for (const auto* part : {"emulator", "server", "profile"})
            parts += std::format(R"({}{{"part":"{}","version":"0.2.0","name":"show24-{}-0.2.0.zip","size":10,"sha256":"{}"}})",
                                 parts.empty() ? "" : ",", part, part, std::string(64, 'a'));
        return std::format(R"({{"schema":1,"game":"show24","version":"0.2.0","channel":"stable","min_launcher":"1.5.0",{}"parts":[{}]}})",
                           capabilities, parts);
    }

    std::map<std::wstring, std::wstring> by_name(const std::vector<show23::environment_entry>& entries)
    {
        std::map<std::wstring, std::wstring> result;
        for (const auto& [name, value] : entries) CHECK(result.emplace(name, value).second);
        return result;
    }
}

TEST(show24_online_parses_friend_runtime_env_strictly)
{
    const auto good = parse_runtime_env("BB_LOCAL_ACCOUNT_ID=1234567\nBB_USER_NAME=Local_Batter\n", "Local_Batter");
    CHECK(good && good->account_id == "1234567" && good->user_name == "Local_Batter");
    // Windows text output, either order, and the largest 64-bit value.
    CHECK(parse_runtime_env("BB_USER_NAME=Abc\r\nBB_LOCAL_ACCOUNT_ID=18446744073709551615\r\n", "Abc"));
    CHECK(parse_runtime_env("BB_LOCAL_ACCOUNT_ID=2147483647\r\nBB_USER_NAME=a-b_9\r\n", "a-b_9"));
    for (const auto* output : {
        "",                                                                     // nothing
        "BB_LOCAL_ACCOUNT_ID=1234567\n",                                        // name missing
        "BB_USER_NAME=Local_Batter\n",                                          // account missing
        "BB_LOCAL_ACCOUNT_ID=1234567\nBB_USER_NAME=Local_Batter",               // last line unfinished
        "BB_LOCAL_ACCOUNT_ID=1234567\nBB_USER_NAME=Local_Batter\nEXTRA=1\n",    // extra line
        "BB_LOCAL_ACCOUNT_ID=1234567\nBB_USER_NAME=Local_Batter\n\n",           // empty line
        "note\nBB_LOCAL_ACCOUNT_ID=1234567\nBB_USER_NAME=Local_Batter\n",       // text before
        "BB_LOCAL_ACCOUNT_ID=1\nBB_LOCAL_ACCOUNT_ID=1\nBB_USER_NAME=Local_Batter\n", // twice
        "BB_LOCAL_ACCOUNT_ID=0\nBB_USER_NAME=Local_Batter\n",                   // zero
        "BB_LOCAL_ACCOUNT_ID=01\nBB_USER_NAME=Local_Batter\n",                  // leading zero
        "BB_LOCAL_ACCOUNT_ID=-5\nBB_USER_NAME=Local_Batter\n",                  // sign
        "BB_LOCAL_ACCOUNT_ID=+5\nBB_USER_NAME=Local_Batter\n",
        "BB_LOCAL_ACCOUNT_ID=12x4\nBB_USER_NAME=Local_Batter\n",                // not a number
        "BB_LOCAL_ACCOUNT_ID= 5\nBB_USER_NAME=Local_Batter\n",
        "BB_LOCAL_ACCOUNT_ID=\nBB_USER_NAME=Local_Batter\n",
        "BB_LOCAL_ACCOUNT_ID=18446744073709551616\nBB_USER_NAME=Local_Batter\n",  // above 64 bits
        "BB_LOCAL_ACCOUNT_ID=123456789012345678901\nBB_USER_NAME=Local_Batter\n",
        "BB_LOCAL_ACCOUNT_ID=5\nBB_USER_NAME=Other_Name\n",                     // another name
        "BB_LOCAL_ACCOUNT_ID=5\nBB_USER_NAME=Local_Batter \n",
        "bb_local_account_id=5\nBB_USER_NAME=Local_Batter\n",                   // key spelling
        "BB_LOCAL_ACCOUNT_ID=5\rBB_USER_NAME=Local_Batter\n",
    })
        CHECK(!parse_runtime_env(output, "Local_Batter"));
    CHECK(!parse_runtime_env(std::string(2048, 'A') + "\n", "Local_Batter"));
    // A name the server rule refuses is refused even when it matches.
    CHECK(!parse_runtime_env("BB_LOCAL_ACCOUNT_ID=5\nBB_USER_NAME=ab\n", "ab"));
}

TEST(show24_online_parses_abandoned_match_status)
{
    for (const std::string_view mode : {"online_rated", "dd_casual", "dd_friend", "ranked_seasons",
                                        "events", "battle_royale"})
    {
        const auto body = std::format(R"({{"state":"abandoned","mode":"{}","since":1765100000,"label":"fixture","message":"fixture","match":"ab12cd34"}})", mode);
        const auto match = parse_match_status(body);
        CHECK(match && match->mode == mode && match->since == 1765100000);
    }
    const std::string good = R"({"state":"abandoned","mode":"events","since":0})";
    CHECK(parse_match_status(good + std::string(4096 - good.size(), ' ')));
    CHECK(!parse_match_status(good + std::string(4097 - good.size(), ' ')));
    CHECK(!parse_match_status(good + '\0' + "junk"));
    for (const auto* body : {
        "", "{}", R"({"state":"none"})", "[]", R"({"state":"abandoned")", R"({"state":false})",
        R"({"state":"finished","mode":"events","since":1})",
        R"({"state":"abandoned","mode":"wrong","since":1})",
        R"({"state":"abandoned","mode":"events\u0000","since":1})",
        R"({"state":"abandoned","mode":"events","since":"1"})",
        R"({"state":"abandoned","mode":"events","since":-1})",
        R"({"state":"abandoned","mode":"events","since":1.0})",
        R"({"state":"abandoned","mode":"events","since":18446744073709551616})",
        R"({"state":"abandoned","mode":"events"})",
        R"({"state":"abandoned","mode":"events","since":1,"state":"none"})",
        R"({"state":"abandoned","mode":"events","mode":"events","since":1})",
        R"({"state":"abandoned","mode":"events","since":1,"since":2})"})
        CHECK(!parse_match_status(body));
}

TEST(show24_online_names_follow_the_server_rule)
{
    for (const auto* name : {"Abc", "Local_Batter", "a-b", "123", "_x-", "ABCDEFGHIJKLMNOP"}) CHECK(valid_name(name));
    for (const auto* name : {"", "ab", "ABCDEFGHIJKLMNOPQ", "Local Batter", "Bätter", "a.b", "a=b", "abc\n"})
        CHECK(!valid_name(name));
}

namespace
{
    // The switch and its one-time default, without the launcher's real properties file.
    struct memory_properties
    {
        std::map<std::string, std::string> values;
        int writes{};
        property_load load() { return [this](const std::string& key) -> std::optional<std::string> {
            const auto found = values.find(key);
            return found == values.end() ? std::nullopt : std::optional{found->second};
        }; }
        property_store store() { return [this](const std::string& key, const std::string& value) {
            values[key] = value;
            ++writes;
        }; }
    };
}

TEST(show24_online_switch_is_on_when_unset_and_follows_a_saved_setting)
{
    memory_properties properties;
    CHECK(enabled(properties.load()));
    properties.values[property_keys::SHOW24_PLAY_ONLINE] = "true";
    CHECK(enabled(properties.load()));
    properties.values[property_keys::SHOW24_PLAY_ONLINE] = "false";
    CHECK(!enabled(properties.load()));
}

TEST(show24_online_default_is_applied_once_to_an_earlier_install)
{
    // (a) A fresh profile: the switch stays unset (on) and only the marker is saved.
    memory_properties fresh;
    apply_default_once(fresh.load(), fresh.store());
    CHECK(!fresh.values.contains(property_keys::SHOW24_PLAY_ONLINE));
    CHECK(fresh.values[property_keys::SHOW24_PLAY_ONLINE_DEFAULT] == "1");
    CHECK(enabled(fresh.load()));
    CHECK(fresh.writes == 1);

    // (b) An install made by an earlier version, its switch never touched: it stays off.
    memory_properties earlier;
    earlier.values["show24-install"] = "C:\\Show 24";
    apply_default_once(earlier.load(), earlier.store());
    CHECK(earlier.values[property_keys::SHOW24_PLAY_ONLINE] == "false");
    CHECK(!enabled(earlier.load()));
    CHECK(earlier.values[property_keys::SHOW24_PLAY_ONLINE_DEFAULT] == "1");

    // (c) A switch the player already set is never changed.
    memory_properties chosen;
    chosen.values["show24-install"] = "C:\\Show 24";
    chosen.values[property_keys::SHOW24_PLAY_ONLINE] = "true";
    apply_default_once(chosen.load(), chosen.store());
    CHECK(chosen.values[property_keys::SHOW24_PLAY_ONLINE] == "true");
    CHECK(chosen.values[property_keys::SHOW24_PLAY_ONLINE_DEFAULT] == "1");

    // (d) A second start changes nothing.
    const auto writes = fresh.writes;
    const auto before = fresh.values;
    apply_default_once(fresh.load(), fresh.store());
    CHECK(fresh.values == before);
    CHECK(fresh.writes == writes);
}

TEST(show24_online_gate_decides_the_stop_file_and_the_variables)
{
    // Without the capability nothing changes, whatever the switch says.
    for (const auto enabled : {false, true})
        for (const auto connected : {false, true})
        {
            const auto none = choose(false, enabled, connected);
            CHECK(!none.stop_file && !none.online);
        }
    // A capable set always stops through the file; the switch and a connection add the variables.
    CHECK(choose(true, false, true).stop_file && !choose(true, false, true).online);
    CHECK(choose(true, true, false).stop_file && !choose(true, true, false).online);
    CHECK(choose(true, true, true).stop_file && choose(true, true, true).online);
}

TEST(show24_online_server_variables_follow_the_set_capability)
{
    const auto service = active_service();
    CHECK(service && service->address == "showpc.aethyrion.org:10030" && service->tls_pin == default_tls_pin);
    const show24::online::service pairing{"127.0.0.1:9", std::string(64, 'b')};
    const std::filesystem::path engine(L"C:\\Show 24\\runtime\\0.2.0\\emulator\\bb-probe.exe");
    auto expected = std::map<std::wstring, std::wstring>{
        {L"SHOW24_PVP_SERVICE", L"127.0.0.1:9"}, {L"SHOW24_PVP_TLS_PIN", std::wstring(64, L'b')},
        {L"SHOW24_PVP_ENGINE", engine.native()}, {L"SHOW24_PVP_DD_CASUAL", L"1"}, {L"SHOW24_PVP_DD_FRIEND", L"1"},
        {L"SHOW24_PVP_NAME", L"Local_Batter"}};
    CHECK(by_name(server_variables(pairing, engine, "Local_Batter", false)) == expected);
    expected.insert({{L"SHOW24_PVP_DD_RANKED", L"1"}, {L"SHOW24_PVP_DD_EVENTS", L"1"}, {L"SHOW24_PVP_DD_BR", L"1"}});
    CHECK(by_name(server_variables(pairing, engine, "Local_Batter", true)) == expected);
}

TEST(show24_online_capability_reaches_only_the_show24_server_manifest)
{
    std::string error;
    const std::vector<parts::file> files{{"olserver.py", 1, std::string(64, 'a')}};
    const auto capable = set_manifest::parse(show24_set(
        R"("capabilities":["mod-overlay-v1","pvp-online-v1","pvp-dd-modes-v1"],)"), error);
    const auto beta_one = set_manifest::parse(show24_set(R"("capabilities":["pvp-online-v1"],)"), error);
    const auto legacy = set_manifest::parse(show24_set(""), error);
    CHECK(capable && capable->pvp_online && capable->pvp_dd_modes && capable->mod_overlay);
    CHECK(beta_one && beta_one->pvp_online && !beta_one->pvp_dd_modes);
    CHECK(legacy && !legacy->pvp_online && !legacy->pvp_dd_modes);
    CHECK(!set_manifest::parse(show24_set(R"("pvp_dd_modes_v1":true,)"), error));
    // Show 23 also supports online play. Only Show 24 supports the additional DD modes.
    for (const std::string_view game : {"show20", "show23", "show26"})
    {
        auto json = show24_set(R"("capabilities":["pvp-online-v1","pvp-dd-modes-v1"],)");
        json.replace(json.find(R"("game":"show24")"), 15, std::format(R"("game":"{}")", game));
        const auto other = set_manifest::parse(json, error);
        CHECK(other && other->pvp_online == (game == "show23") && !other->pvp_dd_modes);
        if (other)
            CHECK(set_manifest::part_manifest_json(*other, parts::id::server, files).find("pvp_dd_modes_v1") == std::string::npos);
    }
    if (!capable || !legacy) return;
    parts::installed_runtime runtime;
    for (const auto part : set_manifest::runtime_parts)
    {
        const auto json = set_manifest::part_manifest_json(*capable, part, files);
        auto manifest = parts::parse(json, error);
        const bool server = part == parts::id::server;
        CHECK(manifest && manifest->pvp_online == server && manifest->pvp_dd_modes == server);
        CHECK((json.find("pvp_online_v1") != json.npos) == server);
        CHECK((json.find("pvp_dd_modes_v1") != json.npos) == server);
        runtime.manifests[parts::index(part)] = std::move(manifest);
    }
    CHECK(parts::supports_pvp_online(runtime));
    CHECK(parts::supports_pvp_dd_modes(runtime));
    runtime.error = "broken";
    CHECK(!parts::supports_pvp_online(runtime));
    CHECK(!parts::supports_pvp_dd_modes(runtime));
    runtime.error.clear();
    runtime.manifests[parts::index(parts::id::server)] =
        parts::parse(set_manifest::part_manifest_json(*legacy, parts::id::server, files), error);
    CHECK(!parts::supports_pvp_online(runtime));
    CHECK(!parts::supports_pvp_dd_modes(runtime));
}

TEST(show24_online_part_manifest_field_is_strict)
{
    std::string error;
    const std::vector<parts::file> files{{"olserver.py", 1, std::string(64, 'a')}};
    const auto legacy = set_manifest::parse(show24_set(""), error);
    CHECK(legacy.has_value());
    if (!legacy) return;
    const auto manifest = [&](parts::id part, const std::string& extra)
    {
        auto json = set_manifest::part_manifest_json(*legacy, part, files);
        json.insert(json.rfind('}'), extra);
        return json;
    };
    const auto server = parts::parse(manifest(parts::id::server, R"(,"pvp_online_v1":true)"), error);
    CHECK(server && server->pvp_online);
    const auto off = parts::parse(manifest(parts::id::server, R"(,"pvp_online_v1":false)"), error);
    CHECK(off && !off->pvp_online);
    CHECK(!parts::parse(manifest(parts::id::emulator, R"(,"pvp_online_v1":true)"), error));
    CHECK(!parts::parse(manifest(parts::id::profile, R"(,"pvp_online_v1":true)"), error));
    CHECK(!parts::parse(manifest(parts::id::server, R"(,"pvp_online_v1":1)"), error));
    CHECK(!parts::parse(manifest(parts::id::server, R"(,"pvp_online_v1":true,"pvp_online_v1":true)"), error));
    CHECK(!parts::parse(manifest(parts::id::server, R"(,"pvp_online_v2":true)"), error));
    const auto wave_two = parts::parse(manifest(parts::id::server, R"(,"pvp_dd_modes_v1":true)"), error);
    CHECK(wave_two && wave_two->pvp_dd_modes && !wave_two->pvp_online);
    CHECK(!parts::parse(manifest(parts::id::emulator, R"(,"pvp_dd_modes_v1":true)"), error));
    CHECK(!parts::parse(manifest(parts::id::profile, R"(,"pvp_dd_modes_v1":true)"), error));
    CHECK(!parts::parse(manifest(parts::id::server, R"(,"pvp_dd_modes_v1":1)"), error));
    CHECK(!parts::parse(manifest(parts::id::server, R"(,"pvp_dd_modes_v1":true,"pvp_dd_modes_v1":true)"), error));
    CHECK(parts::parse(manifest(parts::id::server, ""), error));
    // An emulator that declares the mod overlay still parses beside a server that declares online play.
    CHECK(parts::parse(manifest(parts::id::emulator, R"(,"mod_overlay_v1":true)"), error));
}
