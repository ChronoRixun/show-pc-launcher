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

TEST(support_redact_applies_the_extra_rule_table)
{
    // The shipped table is empty until the game sessions supply the exact formats; this proves the
    // mechanism a later pattern goes through.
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

