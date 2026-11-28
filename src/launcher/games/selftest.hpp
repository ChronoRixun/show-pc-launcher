#pragma once

namespace games
{
    // show-pc.exe -selftest fingerprint <install> [<report.json>]
    // show-pc.exe -selftest migration <show23-pc folder> [<report.json>]: Import from show23-pc as a
    // dry run (the checks and the plan; nothing is written but the report).
    // Prints a JSON report (and writes it to the report file when one is named). Exit code 0 when the
    // check passed, 1 when it found a problem, 2 for a usage error.
    int run_selftest();
}
