#pragma once

#include <string>
#include <unordered_map>
#include <vector>

// Support > Copy diagnostics must not carry personal data: the report players paste into a public
// GitHub issue never shows their user name, user profile folder, computer name or Linux home folder.
// support::diagnostics runs every string of the report through redact(); a game's folder is shown by
// its name only (folder_name). Pure string code: the native tests run it against fake profiles.
namespace support
{
    struct redaction
    {
        std::string value;       // what to hide (the profile folder, %USERPROFILE%); matched without regard to ASCII case, '/' = '\'
        std::string placeholder; // what to show instead ("%USERPROFILE%")
    };

    // One instance per ZIP. Names and account numbers are assigned in first-seen order
    // across all entries. No original values or mappings are saved outside this object.
    class redactor
    {
    public:
        explicit redactor(const std::vector<redaction>& literals);
        std::string apply(const std::string& text);

    private:
        std::vector<redaction> literals_;
        std::unordered_map<std::string, std::string> players_, accounts_;
        std::string player(std::string name);
        std::string account(std::string id);
    };

    // Optional caller-supplied regex replacements ($1 for a group).
    struct redaction_rule
    {
        std::string pattern;
        std::string replacement;
    };

    // No additional stateless replacements are needed for game logs.
    const std::vector<redaction_rule>& extra_redaction_rules();

    // The redactions for this PC's values, longest first: the profile folder, the Linux home folder Wine
    // shows (as $HOME and as Z: followed by it), the user name and the computer name. Empty or one-character values
    // are skipped (a one-letter user name would hide letters of every word).
    std::vector<redaction> make_redactions(const std::string& profile, const std::string& user, const std::string& computer,
                                           const std::string& unix_home);

    // One standalone report, with fresh player and account labels. A value only matches as a whole:
    // the characters next to it must not be letters, digits or '_' ("Guest" hides "Guest's Sample" and
    // %USERPROFILE%\Games, not "Guestt"). One pass: placeholders are never matched again.
    std::string redact(const std::string& text, const std::vector<redaction>& redactions);

    // Check literal values alone. A dotted graphics setting can look like an IPv4 address.
    bool contains_private_value(const std::string& text, const std::vector<redaction>& redactions);

    // redact() with `redactions` and `rules` only (the tests prove a rule is applied). IPv4 masks apply as
    // in redact().
    std::string redact_with(const std::string& text, const std::vector<redaction>& redactions,
                            const std::vector<redaction_rule>& rules);

    // Hides folder names, which can carry a person's name: "D:\Sam's games\Show\data\logs\a.log" becomes
    // "D:\[folder]\data\logs\a.log". The drive letter, the launcher's and the game's own subfolders, Windows'
    // folders and a file's own name stay. Placeholders in square brackets are left alone.
    std::string hide_folders(const std::string& text);

    // Replaces every run of exactly 32 hexadecimal digits by "[hidden value]".
    std::string hide_key_values(const std::string& text);

    // The last component of a UTF-8 path ("D:\Games\Sample Game\" -> "Sample Game"); a drive root as is.
    std::string folder_name(const std::string& path);
}
