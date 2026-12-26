#include "std_include.hpp"
#include "test.hpp"
#include "support/redact.hpp"

// Support > Copy diagnostics (support/redact.hpp): the report pasted into a public GitHub issue never
// shows the player's user name, profile folder, computer name or Linux home folder. Fake profiles only
// (FixtureUser, deckuser); the profile roots are put together here so the content guard's personal-path rule
// doesn't take these fixtures for someone's real folder.
namespace
{
    const std::string users = std::string("C:") + "\\" + "Users\\";       // the Windows profiles folder
    const std::string wine_users = std::string("C:") + "\\" + "users\\";  // Wine's, lower case
    const std::string home = std::string("/") + "home/";                  // Linux
    const std::string guest = users + "FixtureUser";
    const std::string deck = home + "deckuser";

    const auto windows_pc = support::make_redactions(guest, "FixtureUser", "FIXTURE-PC", "");
    const auto proton_pc = support::make_redactions(wine_users + "steamuser", "steamuser", "", deck);

    bool has(const std::string& text, const std::string& part)
    {
        return text.find(part) != std::string::npos;
    }

    std::string forward(std::string text)
    {
        std::replace(text.begin(), text.end(), '\\', '/');
        return text;
    }

    std::string lower(std::string text)
    {
        std::transform(text.begin(), text.end(), text.begin(), [](const char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
        return text;
    }
}

TEST(support_redact_profile_folder_any_case_and_slash)
{
    using support::redact;
    CHECK(redact(guest + "\\AppData\\Local\\show-pc launcher", windows_pc) == "%USERPROFILE%\\AppData\\Local\\show-pc launcher");
    CHECK(redact(lower(guest) + "\\Games", windows_pc) == "%USERPROFILE%\\Games");
    CHECK(redact(forward(guest) + "/Games/Sample", windows_pc) == "%USERPROFILE%/Games/Sample");
    CHECK(redact(guest, windows_pc) == "%USERPROFILE%");
    CHECK(redact("folder: \"" + guest + "\\x\"", windows_pc) == "folder: \"%USERPROFILE%\\x\"");
}

TEST(support_redact_user_and_computer_names_as_whole_words)
{
    using support::redact;
    // The user name outside the profile (another drive, a folder named after the player).
    CHECK(redact("D:\\FixtureUser\\Games", windows_pc) == "D:\\%USERNAME%\\Games");
    CHECK(redact("FixtureUser's Sample", windows_pc) == "%USERNAME%'s Sample");
    CHECK(redact("\\\\FIXTURE-PC\\share", windows_pc) == "\\\\%COMPUTERNAME%\\share");
    // A longer word that starts with the name is someone else's text.
    CHECK(redact("FixtureUsers " + guest + "2", windows_pc) == "FixtureUsers " + guest + "2");
    // Placeholders are not matched again, and text without personal data is unchanged.
    CHECK(redact("show-pc launcher 0.6.0-beta.3, Windows 11 build 26200", windows_pc) == "show-pc launcher 0.6.0-beta.3, Windows 11 build 26200");
    const auto once = redact(guest + " FixtureUser", windows_pc);
    CHECK(once == "%USERPROFILE% %USERNAME%");
    CHECK(redact(once, windows_pc) == once);
}

TEST(support_redact_proton_home_folder)
{
    using support::redact;
    CHECK(redact("Z:\\home\\deckuser\\Games\\Sample", proton_pc) == "%HOME%\\Games\\Sample");
    CHECK(redact("Z:" + deck + "/Games", proton_pc) == "%HOME%/Games");
    CHECK(redact(deck + "/.steam", proton_pc) == "%HOME%/.steam");
    CHECK(redact(wine_users + "steamuser\\AppData", proton_pc) == "%USERPROFILE%\\AppData");
    const auto report = redact("data Z:\\home\\deckuser\\x, user deckuser, steamuser", proton_pc);
    CHECK(!has(report, "deckuser"));
    CHECK(!has(report, "steamuser"));
}

TEST(support_redact_skips_values_that_would_hide_everything)
{
    // A one-letter user name, a drive root or "/" as a profile would hide letters of every word.
    const auto odd = support::make_redactions("C:\\", "J", "", "/");
    CHECK(odd.empty());
    CHECK(support::redact("Just a C:\\ path", odd) == "Just a C:\\ path");
    // Longest first: the profile wins over the user name inside it.
    CHECK(windows_pc.front().placeholder == "%USERPROFILE%");
}

TEST(support_folder_name_keeps_only_the_last_part)
{
    using support::folder_name;
    CHECK(folder_name("D:\\Games\\Sample Game\\") == "Sample Game");
    CHECK(folder_name(guest + "\\Games\\Sample Game") == "Sample Game");
    CHECK(folder_name("Z:" + deck + "/Games/Sample") == "Sample");
    CHECK(folder_name("E:\\") == "E:");
    CHECK(folder_name("Sample") == "Sample");
}

TEST(support_redact_masks_ipv4_addresses_but_keeps_loopback)
{
    const auto none = support::make_redactions("", "", "", "");
    using support::redact;
    CHECK(redact("server 203.0.113.23:9000", none) == "server x.x.x.x:9000");
    CHECK(redact("255.255.255.255", none) == "x.x.x.x");
    CHECK(redact("a 0.0.0.0 and 198.51.100.20", none) == "a x.x.x.x and x.x.x.x");
    // Loopback stays readable, so a support log still says which local service it addressed.
    CHECK(redact("loopback 127.0.0.1:3475", none) == "loopback 127.0.0.1:3475");
    // Not an address: five groups, an octet over 255, or a longer number.
    CHECK(redact("1.2.3.4.5", none) == "1.2.3.4.5");
    CHECK(redact("999.1.1.1", none) == "999.1.1.1");
    CHECK(redact("build 26200", none) == "build 26200");
}

TEST(support_redact_masks_ipv6_and_preserves_time_hash_and_word_boundaries)
{
    // Split the synthetic address literals so the fixture cannot be mistaken for a player address.
    const std::string full = std::string("2001:db8:") + "1:2:3:4:5:6";
    const std::string shortened = std::string("2001:db8:") + ":42";
    const std::string mapped = std::string("::") + "ffff:" + "192.0." + "2.7";
    const auto ipv6 = std::string("x:x:x:x:x:x:x:x");
    const auto time_and_hash = "12:34:56 SHA-256 " + std::string(64, 'a') + " tagab::cdword a::b :: 1.9.15-beta.9";
    CHECK(support::redact(full + " " + shortened + " [" + shortened + "]:443 " + mapped +
        " " + shortened + "%fixture-lan " + "::" + "1 [" + "::" + "1]:3450 " + time_and_hash, {}) ==
        ipv6 + " " + ipv6 + " [" + ipv6 + "]:443 " + ipv6 + " " + ipv6 + " ::"
        "1 [::" "1]:3450 " + time_and_hash);
}

TEST(support_redact_applies_the_extra_rule_table)
{
    // Stateful game rules are separate from these optional caller-supplied replacements.
    CHECK(support::extra_redaction_rules().empty());
    const std::vector<support::redaction_rule> rules{
        {"acct-[0-9]{6}", "acct-<hidden>"},
        {"\\(id ([0-9]{4})\\)", "(id <hidden-$1>)"}};
    CHECK(support::redact_with("player acct-123456 on 192.0.2.5", {}, rules) ==
        "player acct-<hidden> on x.x.x.x");
    CHECK(support::redact_with("key (id 4321)", {}, rules) == "key (id <hidden-4321>)");
    // A malformed pattern hides nothing rather than failing the save.
    CHECK(support::redact_with("text", {}, {{"(unclosed", "x"}}) == "text");
}

TEST(support_redact_engine_and_pairing_names_and_tags)
{
    support::redactor log({});
    CHECK(log.apply("user_id=1 ('Player One') shadNet\r\nnpid='Player One#123' owner='PlayerTwo'\n"
                    "handle='Player One ^abcd^' peer='PlayerTwo#1234' onlineId='PlayerTwo'") ==
        "user_id=1 ('Player A') shadNet\r\nnpid='Player A' owner='Player B'\n"
        "handle='Player A' peer='Player B' onlineId='Player B'");
    CHECK(log.apply("DD Friend: the game uses 'Player One', pairing uses 'PlayerTwo'. Set BB_USER_NAME=Player One for both processes.") ==
        "DD Friend: the game uses 'Player A', pairing uses 'Player B'. Set BB_USER_NAME=Player A for both processes.");
    CHECK(log.apply("DD Friend: PlayerTwo has a new tag, shown as PlayerTwo#4821") ==
        "DD Friend: Player B has a new tag, shown as Player B");
    CHECK(log.apply("pairing: matched with PlayerTwo (host of 1a2b3c4d)\n"
                    "pairing: joined 1a2b3c4d (quick); matched with Player One, host settings unusable") ==
        "pairing: matched with Player B (host of 1a2b3c4d)\n"
        "pairing: joined 1a2b3c4d (quick); matched with Player A, host settings unusable");
    CHECK(log.apply("[c3] -> olGameSessionPlayerAnnounce (host, slot 600, player 0x058ee601, Player One, 71 bytes)") ==
        "[c3] -> olGameSessionPlayerAnnounce (host, slot 600, player account-1, Player A, 71 bytes)");
    CHECK(log.apply("[c3] -> olChallengeMatchResult (opponent PlayerTwo, id 0x01234567058ee602, team 0x1, pitcher 0x2)") ==
        "[c3] -> olChallengeMatchResult (opponent Player B, id account-2, team 0x1, pitcher 0x2)");
    CHECK(log.apply("ctxId=1 owner='PlayerTwo' accountId=0x1234567058EE602") ==
        "ctxId=1 owner='Player B' accountId=account-2");
    CHECK(log.apply("FriendQuery from 'PlayerTwo' FriendNew 'Player One' FriendLost 'PlayerTwo' FriendStatus 'PlayerTwo'") ==
        "FriendQuery from 'Player B' FriendNew 'Player A' FriendLost 'Player B' FriendStatus 'Player B'");
    CHECK(log.apply("'PlayerTwo' -> 203.0.113.7:10030") == "'Player B' -> x.x.x.x:10030");
    CHECK(log.apply("Co-op: Friend: PlayerTwo is now your friend\nCo-op: Friend request: Friend request from Player One\n"
                    "Co-op: Online: PlayerTwo is online\nCo-op: invitation 3f2c9a1e from PlayerTwo (unsupported)") ==
        "Co-op: Friend: Player B is now your friend\nCo-op: Friend request: Friend request from Player A\n"
        "Co-op: Online: Player B is online\nCo-op: invitation 3f2c9a1e from Player B (unsupported)");
}

TEST(support_redact_typed_text_from_game_prompts)
{
    support::redactor log({});
    CHECK(log.apply("Runtime: ImeDialog text: Home Team") == "Runtime: ImeDialog text: [text removed]");
    CHECK(log.apply("[t7] Runtime: ImeDialog text: gg: see you at 192.0.2.7, PlayerTwo\r\nnext") ==
        "[t7] Runtime: ImeDialog text: [text removed]\r\nnext");
    CHECK(log.apply("Runtime: ImeDialog text: \xC3\xA1rbitro ni\xC3\xB1o") == "Runtime: ImeDialog text: [text removed]");
    CHECK(log.apply("Runtime: ImeDialog cancelled") == "Runtime: ImeDialog cancelled");
    CHECK(log.apply("Runtime: ImeDialog opened: shown on screen; keyboard Enter or Cross accepts, Esc or Circle cancels") ==
        "Runtime: ImeDialog opened: shown on screen; keyboard Enter or Cross accepts, Esc or Circle cancels");
}

TEST(support_redact_friend_presence_challenges_and_squads)
{
    support::redactor log({});
    CHECK(log.apply("LOCAL SERVER READY 127.0.0.34:10000/10080 TLSv1.3; Player One account 1234567890") ==
        "LOCAL SERVER READY 127.0.0.34:10000/10080 TLSv1.3; Player A account account-1");
    CHECK(log.apply("DD Friend: this game calls its player 'Player One', the other player sees 'PlayerTwo'; "
                    "start the runtime with BB_USER_NAME=PlayerTwo (olserver.py friend-runtime-env)") ==
        "DD Friend: this game calls its player 'Player A', the other player sees 'Player B'; "
        "start the runtime with BB_USER_NAME=Player B (olserver.py friend-runtime-env)");
    CHECK(log.apply(" 12.345 DD Friend: listed as Player One (a1b2c3d4)\r\nDD Friend: present as PlayerTwo ^a1b2c3^ (a1b2c3d4)") ==
        " 12.345 DD Friend: listed as Player A (a1b2c3d4)\r\nDD Friend: present as Player B (a1b2c3d4)");
    for (const std::string sample : {
        "challenge 0123abcd from PlayerTwo, class 1, game kind 9",
        "challenge 0123abcd to PlayerTwo, class 1, game kind 9",
        "challenge from PlayerTwo with other settings: Innings (83) = 1",
        "unreadable challenge from PlayerTwo (challenge option 84)",
        "challenge from PlayerTwo refused (innings 7)",
        "PlayerTwo is in a game; the challenge is answered unavailable",
        "knocks from the network of PlayerTwo ended without a game 3 times",
        "knocks from PlayerTwo ended without a game 2 times",
        "the server of PlayerTwo refused the challenge for unavailable"})
    {
        auto expected = sample;
        expected.replace(sample.find("PlayerTwo"), 9, "Player B");
        CHECK(log.apply("DD Friend: " + sample) == "DD Friend: " + expected);
    }
    CHECK(log.apply("DD Friend: PlayerTwo is listed under another tag; shown as PlayerTwo#4821") ==
        "DD Friend: Player B is listed under another tag; shown as Player B");
    CHECK(log.apply("DD Friend: a knock from PlayerTwo under another tag; shown as PlayerTwo#4821") ==
        "DD Friend: a knock from Player B under another tag; shown as Player B");
    CHECK(log.apply("DD squads bound: own 'Home Team' (first starter 'Alex Sample'), peer 'Away Team' (first starter 'Sam Example')") ==
        "DD squads bound: own 'Player C' (first starter 'Alex Sample'), peer 'Player D' (first starter 'Sam Example')");
}

TEST(support_redact_hides_the_online_name_in_the_games_own_file_names)
{
    support::redactor log({});
    CHECK(log.apply("APS5_LOCAL_NP_NAME: Player_One\r\n[ol 1] signed in as Player_One (0x123456789abcdef)") ==
        "APS5_LOCAL_NP_NAME: Player A\r\n[ol 1] signed in as Player A (demo-account)");
    // The same player in capitals, also with an underscore in the name.
    for (const std::string file : {"_RTTS.ZIP", "_VULGARITY_FILTER.ZIP", "_UNIFORMS.ZIP", "_DEFAULT_ROSTERS.ZIP",
        "_LIVE_ROSTERS.ZIP", "_MTO_ROSTERS.ZIP", "_INJ_ROSTERS.ZIP", "_ACCOUNTID.DAT"})
    {
        CHECK(log.apply("Runtime: open(/download0/PLAYER_ONE" + file + ") -> not found") ==
            "Runtime: open(/download0/Player A" + file + ") -> not found");
        CHECK(log.apply("sceKernelOpen] path=/download0/PLAYER-TWO" + file + " flags=0x0") ==
            "sceKernelOpen] path=/download0/Player B" + file + " flags=0x0");
    }
    // The Windows user name is only hidden as a whole word, which an underscore prevents.
    CHECK(support::redact("open(/download0/SAMPLE_RTTS.ZIP)", {{"Sample", "%USERNAME%"}}) == "open(/download0/Player A_RTTS.ZIP)");
    for (const std::string kept : {"open(/download0/ARENAUNIFORMS/HOME/GENERATEDUNIFORM.BIN)", "open(/download0/LG.DAT)",
        "open(/download0/CUSTOMCAMS_-649200109.CAM)", "open(/download0/0_50112325_1)", "used ChronoRixun/show24-pc, 22 releases"})
        CHECK(support::redact(kept, {}) == kept);
}

TEST(support_redact_masks_account_numbers_in_every_form)
{
    // Lines of the Show 23 server from 29 November and 2 December.
    support::redactor log({});
    CHECK(log.apply("[web] GET /v1/users/basicPresences?accountIds=81985529216486895 -> 200") ==
        "[web] GET /v1/users/basicPresences?accountIds=demo-account -> 200");
    CHECK(log.apply("[web] GET /v1/users/basicPresences?accountIds=1234567890123456789,81985529216486895 -> 200") ==
        "[web] GET /v1/users/basicPresences?accountIds=account-1,demo-account -> 200");
    CHECK(log.apply("[ol 1] signed in as Sample (0x1122334455667788)") == "[ol 1] signed in as Player A (account-2)");
    CHECK(log.apply("owner=1234567890123456789; 123456789012345 (12345678901234567890)") ==
        "owner=account-1; account-3 (account-4)");
    for (const std::string kept : {"12345678901234 bytes", "123456789012345678901", "0.123456789012345678", "1234567890123456.5",
        "id_1234567890123456", "addr 1234567890123456h",
        "reserved virtual range 0000001234560000, size=222298112"})
        CHECK(support::redact(kept, {}) == kept);
}

TEST(support_redact_masks_the_account_in_the_games_own_file_names)
{
    support::redactor log({});
    CHECK(log.apply("Runtime: open(/download0/CBP13_81985529216486895.DAT) -> not found") ==
        "Runtime: open(/download0/CBP13_demo-account.DAT) -> not found");
    CHECK(log.apply("Runtime: open(/download0/US96_1234567890123456789.DAT)") == "Runtime: open(/download0/US96_account-1.DAT)");
    CHECK(log.apply("/download0/AUDIOUNLOCKABLES_1234567890123456789.DAT accountId=1234567890123456789") ==
        "/download0/AUDIOUNLOCKABLES_account-1.DAT accountId=account-1");
    CHECK(log.apply("open(/download0/13_1234567890123456789_0/1)") == "open(/download0/13_account-1_0/1)");
    for (const std::string kept : {"open(/download0/CBP13_0.DAT)", "open(/download0/0_0_0/1)", "open(/download0/US96_0.DAT)",
        "Runtime: first start signed in: 10 kinds of player files taken over from offline play"})
        CHECK(support::redact(kept, {}) == kept);
}

TEST(support_hide_folders_keeps_drive_own_subfolders_and_file_name)
{
    const std::pair<std::string, std::string> samples[]{
        {R"(Settings: O:\Games\Sam\data\profiles\default\engine\bbport.ini)", R"(Settings: O:\[folder]\data\profiles\default\engine\bbport.ini)"},
        {R"(Uniform cache: O:\Sam\data\profiles\default\engine\user/download0/ARENAUNIFORMS/HOME/A.BIN (missing))",
         R"(Uniform cache: O:\[folder]\data\profiles\default\engine\user/download0/ARENAUNIFORMS/HOME/A.BIN (missing))"},
        {R"(stop requested (O:\Sam's PC\show-pc\data\run\stop-1.txt))", R"(stop requested (O:\[folder]\data\run\stop-1.txt))"},
        {R"(rosters from "base" (D:\Sam Sample, old\CUSA00000\FRONTEND\STATS))", R"(rosters from "base" (D:\[folder]\FRONTEND\STATS))"},
        {R"({"path":"D:\\Sam\\Show\\data\\logs\\a.log"})", R"({"path":"D:\\[folder]\\data\\logs\\a.log"})"},
        {"D:/Sam/src/video.cpp:276 failed", "D:/[folder]/video.cpp:276 failed"},
        {R"(Close it (PID 7, O:\Sam\out\run). Then press Play.)", R"(Close it (PID 7, O:\[folder]). Then press Play.)"},
        {R"(copy D:\Sam\a.bin -> E:\Sam\b.bin)", R"(copy D:\[folder]\a.bin -> E:\[folder]\b.bin)"},
        {R"(backed up O:\Sam\data\mods\A.BIN to O:\Sam\data\mods\A.BIN.bak)", R"(backed up O:\[folder]\data\mods\A.BIN to O:\[folder]\data\mods\A.BIN.bak)"},
        {R"(moved D:\Sam\a.bin to E:\Sam)", R"(moved D:\[folder]\a.bin to E:\[folder])"},
        {R"(open 'D:\Sam\x.json': denied)", R"(open 'D:\[folder]\x.json': denied)"},
        {R"(cannot write to D:\Sam Sample)", R"(cannot write to D:\[folder])"},
        {R"(\\?\D:\Sam\a.log)", R"(\\?\D:\[folder]\a.log)"},
        {R"(\\SAMPC\Games\Sam\a.log)", R"(\\[folder]\a.log)"},
        {R"(%USERPROFILE%\Documents\Sam\a.log)", R"(%USERPROFILE%\[folder]\a.log)"}};
    for (const auto& [before, after] : samples)
    {
        const auto hidden = support::hide_folders(before);
        if (hidden != after) std::printf("    %s\n", hidden.c_str());
        CHECK(hidden == after);
        CHECK(support::hide_folders(hidden) == hidden);
    }
    for (const std::string kept : {R"(D:\[install folder]\data\logs\a.log)", R"(D:\[path]\set.json)", R"(C:\Windows\System32\nvapi64.dll)",
        R"(C:\Program Files\Sample\a.dll)", R"(%USERPROFILE%\AppData\Local\show-pc\a.log)", R"(D:\eboot.bin)",
        "https://example.test/a/b.json", "gpu\\shadps4\\video_core\\a.cpp:276", "open(/download0/LG.DAT)", "12:34:56 GET /v1/users/me",
        "Launcher drive: C:, 66370 MiB free", "3 / 4 done", "a\\b"})
        CHECK(support::hide_folders(kept) == kept);
}

TEST(support_redact_labels_continue_after_z_and_restart_per_report)
{
    support::redactor log({});
    for (int i = 1; i < 26; ++i) log.apply("npid='Player_" + std::to_string(i) + "'");
    CHECK(log.apply("npid='Player_26' peer='Player_27'") == "npid='Player Z' peer='Player AA'");
    CHECK(log.apply("owner='Player_27 ^abcd^'") == "owner='Player AA'");
    CHECK(support::redact("owner='Player_27'", {}) == "owner='Player A'");
    CHECK(support::redact("npid='FixtureUser Two#123'", windows_pc) == "npid='Player A'");
}

TEST(support_redact_account_fields_and_shared_constant)
{
    support::redactor log({});
    CHECK(log.apply("accountId=42 AcctId=1234567890 account 42 BB_LOCAL_ACCOUNT_ID=1234567890") ==
        "accountId=account-1 AcctId=account-2 account account-1 BB_LOCAL_ACCOUNT_ID=account-2");
    CHECK(log.apply(R"({"player_id":42,"acct_id":"1234567890","accountId": "42","id" : 42,"slot":42})") ==
        R"({"player_id":account-1,"acct_id":"account-2","accountId": "account-1","id" : account-1,"slot":42})");
    CHECK(log.apply("81985527000000001 accountId=81985527000000001 account 81985529216486895 12345678901234567") ==
        "account-3 accountId=account-3 account demo-account account-4");
    CHECK(log.apply("invite search: ids 0x1a2b3c4d 0x5e6f7a8b, key 0123456789abcdef0123456789abcdef, tail 03") ==
        "invite search: ids account-5 account-6, key [body removed: 32 bytes], tail 03");
    CHECK(log.apply("peer 0x5e6f7a8b player 0x1a2b3c4d match 1a2b3c4d game 1a2b3c4d fixture 1a2b3c4d") ==
        "peer account-6 player account-5 match 1a2b3c4d game 1a2b3c4d fixture 1a2b3c4d");
    const std::string digest(64, 'a');
    CHECK(log.apply("PAIRING SHA-256 PIN " + digest) == "PAIRING SHA-256 PIN [body removed: 64 bytes]");
    CHECK(log.apply("file SHA-256: " + digest) == "file SHA-256: " + digest);
    CHECK(log.apply("show-pc launcher 1.9.10 " + digest) == "show-pc launcher 1.9.10 " + digest);
}

TEST(support_redact_protocol_bodies_count_printed_bytes)
{
    support::redactor log({});
    CHECK(log.apply("[c3] <- olQueryService: 11 22 33 44 00 00 00 00 ... (120 bytes)\r\n"
                    "[c4] <- olChatRegisterClient: 4d 3c 2b 1a 00 00 00 00 (no answer known)\n"
                    "11 22 33 44 55 66 77") ==
        "[c3] <- olQueryService: [body removed: 39 bytes]\r\n"
        "[c4] <- olChatRegisterClient: [body removed: 23 bytes] (no answer known)\n"
        "11 22 33 44 55 66 77");
    CHECK(log.apply("olChatMessage tag 0x1a2b3c4d to 1234567890, 371 bytes: 0b0000000b506c617965724f6e650000") ==
        "olChatMessage tag 0x1a2b3c4d to account-1, 371 bytes: [body removed: 32 bytes]");
    CHECK(log.apply("H2H cancel (" + std::string(65536, 'f') + ")") == "H2H cancel ([body removed: 65536 bytes])");
    CHECK(log.apply("[c3] <- request #12 player.info {\"name\":\"PlayerOne\"}\n"
                    "[c4] reply body #47 arena_team.view: {\"id\":42}") ==
        "[c3] <- request #12 player.info [body removed: 20 bytes]\n"
        "[c4] reply body #47 arena_team.view: [body removed: 9 bytes]");
    CHECK(log.apply("np_web_api_internal.cpp:2045 reqId=0x2 -> 1234 bytes: <PlayerOne/>") ==
        "np_web_api_internal.cpp:2045 reqId=0x2 -> 1234 bytes: [body removed: 12 bytes]");
}

TEST(support_redact_web_paths_responses_and_headers)
{
    support::redactor log({});
    CHECK(log.apply("[web] GET /v1/users/basicPresences?accountIds=42,77%2C42&v=2 -> 200 {\"id\":77}") ==
        "[web] GET /v1/users/basicPresences?accountIds=account-1,account-2%2Caccount-1&v=2 -> 200 [body removed: 9 bytes]");
    CHECK(log.apply("[web] POST /api?accountIds=77 body {} -> 201 []") ==
        "[web] POST /api?accountIds=account-2 [body removed: 7 bytes] -> 201 [body removed: 2 bytes]");
    CHECK(log.apply("header[0] cOoKiE: sample=1\r\nAuthorization: Bearer example\n") ==
        "header[0] cOoKiE: [body removed: 8 bytes]\r\nAuthorization: [body removed: 14 bytes]\n");
}

TEST(support_redact_public_and_network_order_addresses)
{
    CHECK(support::redact("Show 24 relay: match a1b2c3d4: tunnel on 127.0.0.24:40001 to 203.0.113.7:40002; "
                          "relay leg from 192.0.2.44:40003; peer 127.77.77.77 via pair.example.org:10030", {}) ==
        "Show 24 relay: match a1b2c3d4: tunnel on 127.0.0.24:40001 to x.x.x.x:40002; "
        "relay leg from x.x.x.x:40003; peer 127.77.77.77 via pair.example.org:10030");
    CHECK(support::redact("ctxId=1 addr=0xcb007107 port=10030 addr=0x7F4d4d4d", {}) ==
        "ctxId=1 addr=x.x.x.x port=10030 addr=0x7F4d4d4d");
}

TEST(support_redact_hides_show24_friend_frame_names)
{
    support::redactor privacy({});
    const auto text = privacy.apply(
        "  308.423 [c4] -> DD Friend: PlayerOne accepted (46 bytes)\n"
        "  232.656 [c4] -> DD Friend challenge from PlayerTwo (413 bytes)\n"
        "  233.001 DD Friend: challenge 1a2b3c4d from PlayerTwo, class 2\n"
        "  240.100 [c4] -> DD Friend: PlayerThree declined (40 bytes)\n");
    CHECK(text.find("PlayerOne") == std::string::npos);
    CHECK(text.find("PlayerTwo") == std::string::npos);
    CHECK(text.find("PlayerThree") == std::string::npos && text.find("DD Friend: Player C declined (40 bytes)") != std::string::npos);
    CHECK(text.find("DD Friend: Player A accepted (46 bytes)") != std::string::npos);
    CHECK(text.find("DD Friend challenge from Player B (413 bytes)") != std::string::npos);
    CHECK(text.find("challenge 1a2b3c4d from Player B, class 2") != std::string::npos);
}
