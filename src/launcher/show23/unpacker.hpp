#pragma once

#include "child_process.hpp"

#include <functional>
#include <string>
#include <vector>

namespace show23
{
    struct unpacker_program
    {
        input_paths::location file;
        bool bundled{};
        bool subfolder{};
        std::string consent;
        const char* error{};
    };

    // The SHA-256 of each unpacker program the launcher package itself ships (in its data folder's unpacker\).
    // Only a file there with one of these digests counts as bundled and runs on the release's trust; any other
    // program, one found in that folder included (copied there by hand or by an older launcher), needs the
    // player's consent for its path and SHA-256. The package ships none today.
    std::vector<std::string> shipped_unpackers();

    // `selected` when set, else the first unpacker name present in the `bundled` folder; `program.consent` is
    // "<sha256>:<path>" for every program found, `program.bundled` only for one in `bundled` whose digest is
    // in `shipped`.
    unpacker_program find_unpacker(const fs::path& selected, const fs::path& bundled,
                                   const std::vector<std::string>& shipped = shipped_unpackers());

    struct extraction_result
    {
        fs::path folder;
        const char* error{};
        std::uint32_t exit_code{};
    };

    extraction_result extract_package(const unpacker_program& program, const fs::path& package,
        const fs::path& output, const fs::path& log, const std::function<bool()>& cancel,
        const std::function<void(std::uint64_t elapsed, std::uint64_t written)>& progress);
}
