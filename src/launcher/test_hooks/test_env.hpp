#pragma once

#include "show23/child_process.hpp"

#include <array>
#include <string>
#include <string_view>
#include <vector>

// Rehearsal-only test hooks. A launcher built with LAUNCHER_BUILD_TEST_HOOKS (generate.bat --test-hooks
// with LAUNCHER_BUILD_TEST_HOOKS=1) accepts --test-env <file> when it runs as -portable -test-instance
// <name>: the file's engine variables are added to the game engine's environment at every Play, and its
// one server variable to the local server's with Show 24 online play. Other
// builds compile none of this, and --test-env means nothing to them. The release packager refuses a
// test-hooks build (it finds the marker below in the executable).
namespace test_hooks
{
#ifdef LAUNCHER_BUILD_TEST_HOOKS
    inline constexpr bool compiled = true;

    // Compiled into the executable only with the flag: tools/package-versioned.py and
    // tools/package-release.ps1 refuse an executable that contains it.
    extern const char marker[];

    // The engine variables a test-env file may set. Nothing reaches the local server.
    inline constexpr std::array<std::string_view, 9> engine_allowlist{
        "BB_PAD_FILE", "BB_AUDIO", "BB_IME_TEXT", "BB_FULLSCREEN", "BB_WINDOW_SIZE", "BB_VBLANK_HZ",
        "BB_LOG_BUFFER", "BB_FRAME_DUMP_TRIGGER", "BB_DUMP_DIR"};
    // The one server variable: the innings of Online Rated and DD Casual games (a whole number 1 to 9). It
    // reaches the local server only with Show 24 online play on.
    inline constexpr std::string_view server_innings = "SHOW24_PVP_INNINGS";
    inline constexpr std::size_t maximum_file = 4 * 1024;

    struct parsed
    {
        std::vector<std::pair<std::string, std::string>> entries; // in file order
        std::string error;                                          // empty when the file is accepted
    };

    // UTF-8 lines NAME=VALUE (LF or CRLF; empty lines skipped; an optional UTF-8 BOM). Each NAME is an
    // allowlisted engine variable or SHOW24_PVP_INNINGS, at most once; VALUE is 1 to 1024 bytes without
    // control characters (for SHOW24_PVP_INNINGS a whole number 1 to 9).
    parsed parse(std::string_view text);

    // The --test-env request of this launcher's command line: empty when there is none. Throws
    // std::runtime_error with a message for the player when the request is refused: given twice,
    // without a file, outside a -portable -test-instance launcher, or a file that is not a regular
    // file of at most 4 KiB or does not parse.
    void load(bool test_instance);
    // The same for a given argument list (without the program name); what it accepts replaces what
    // an earlier call accepted.
    void load(const std::vector<std::wstring>& arguments, bool test_instance);
    // What load accepted, as engine environment entries.
    const std::vector<show23::environment_entry>& engine_variables();
    // What load accepted for the local server (SHOW24_PVP_INNINGS), for Show 24 online play only.
    const std::vector<show23::environment_entry>& server_variables();
    // The accepted engine variable names, comma separated (for the log; never the values).
    std::string names();
#else
    inline constexpr bool compiled = false;
#endif
}
