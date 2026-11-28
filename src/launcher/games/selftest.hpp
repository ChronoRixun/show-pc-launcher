#pragma once

namespace games
{
    // show-pc.exe -selftest fingerprint <install> [<report.json>]
    // Prints a JSON report (and writes it to the report file when one is named). Exit code 0 when the
    // check passed, 1 when it found a problem, 2 for a usage error.
    int run_selftest();
}
