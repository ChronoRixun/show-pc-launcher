#pragma once

#include <string>
#include <vector>

// Support > Copy diagnostics must not carry personal data: the report players paste into a public
// GitHub issue never shows their user name, user profile folder, computer name or Linux home folder.
// support::diagnostics runs every string of the report through redact(); a game's folder is shown by
// its name only (folder_name). Pure string code: the native tests run it against fake profiles.
//
// Save logs for support adds two rules on top: every IPv4 address becomes x.x.x.x (127.0.0.1 stays
// readable, so a loopback service address still says what it is), and the table of extra name/account-id
// patterns below, empty until the game sessions supply the exact patterns.
namespace support
{
    struct redaction
    {
        std::string value;       // what to hide (the profile folder, %USERPROFILE%); matched without regard to ASCII case, '/' = '\'
        std::string placeholder; // what to show instead ("%USERPROFILE%")
    };

    // One regex -> replacement pair for names and account ids the game logs. Applied after the literal
    // values, in table order; `replacement` follows std::regex_replace ($1 for a group).
    struct redaction_rule
    {
        std::string pattern;
        std::string replacement;
    };

    // The extra rules for the game sessions' name and account-id formats. Empty for now.
    const std::vector<redaction_rule>& extra_redaction_rules();

    // The redactions for this PC's values, longest first: the profile folder, the Linux home folder Wine
    // shows (as $HOME and as Z: followed by it), the user name and the computer name. Empty or one-character values
    // are skipped (a one-letter user name would hide letters of every word).
    std::vector<redaction> make_redactions(const std::string& profile, const std::string& user, const std::string& computer,
                                           const std::string& unix_home);

    // `text` with every occurrence of a redaction's value replaced. A value only matches as a whole:
    // the characters next to it must not be letters, digits or '_' ("Guest" hides "Guest's Sample" and
    // %USERPROFILE%\Games, not "Guestt"). One pass: placeholders are never matched again.
    std::string redact(const std::string& text, const std::vector<redaction>& redactions);

    // redact() with `redactions` and `rules` only (the tests prove a rule is applied). IPv4 masks apply as
    // in redact().
    std::string redact_with(const std::string& text, const std::vector<redaction>& redactions,
                            const std::vector<redaction_rule>& rules);

    // The last component of a UTF-8 path ("D:\Games\Sample Game\" -> "Sample Game"); a drive root as is.
    std::string folder_name(const std::string& path);
}
