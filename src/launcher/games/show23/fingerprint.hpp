#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <rapidjson/document.h>

namespace game_mods { struct overlay; }

// The match fingerprint of a Show 23 install: SHA-256 over a canonical text of one "key value" line
// per part, in a fixed order. Two installs that would play the same game give the same digest; a
// part that can change the game changes it. Values never hold a path, so where an install lives does
// not matter, and the sources name files relative to the install folder only.
//
//   fingerprint 1
//   title CUSA35521
//   version 1.00
//   executable <sha256> <size>            game.json, base executable
//   engine <version> <sha256>             manifests/<release>/emulator.json bytes
//   server <version> <sha256>             manifests/<release>/server.json bytes
//   profile <version> <sha256>            manifests/<release>/profile.json bytes
//   packs <count>                         selected content packs, then one line each in load order:
//   pack-<n> <sha256>                     the pack's files (relative path, size, SHA-256)
//   cards none | <sha256> <count>         the imported card list the local server uses
//   unlock-all-cards true | false         gameplay setting
//   versus <n>                            the engine's head-to-head capability, 0 without one

namespace show23::fingerprint
{
    inline constexpr unsigned format = 1;

    struct part
    {
        std::string key;
        std::string value;
        std::string source; // for people: install-relative file and details, not hashed
    };

    struct result
    {
        // Empty when every part was read: "setup", "runtime", "runtimeInUse", "packs" or "cards".
        std::string problem;
        std::vector<part> parts;
        std::string text;   // canonical text, set when problem is empty
        std::string digest; // lower-case SHA-256 of text, set when problem is empty
        unsigned versus{};
    };

    // Called with the engine executable after it matched its manifest entry; answers the
    // "versus <n>" capability (0 when there is none).
    using capability_probe = std::function<unsigned(const std::filesystem::path& engine, const std::string& sha256)>;

    std::string canonical_text(std::span<const part> parts);
    // A pack folder's content hash: SHA-256 over "<relative path>\t<size>\t<sha256>\n" lines sorted
    // by path ('/' separators, UTF-8). Empty when a file can't be read or a link is inside.
    std::string pack_digest(const std::filesystem::path& folder, std::uint64_t* files = nullptr);
    // Runs "<engine> --show23-capabilities" without a window: one stdout line "versus <n>", exit 0.
    // The answer is remembered per executable hash for the launcher's lifetime.
    unsigned query_capability(const std::filesystem::path& engine, const std::string& sha256);

    // Reads the install as it is. The caller holds the runtime lease (see compute_leased).
    result compute(const std::filesystem::path& install, const capability_probe& probe = query_capability,
                   const game_mods::overlay* play_overlay = nullptr);
    // Inside a shared runtime lease, so no runtime change can land while the parts are read. A launch
    // that must start what was compared calls compute() inside its own Play lease instead.
    result compute_leased(const std::filesystem::path& install, const capability_probe& probe = query_capability);

    // Only the engine's head-to-head capability of the install's active runtime (0 when the engine is
    // missing, does not match its manifest or has none). Reads no lease: a hint for the page; a match
    // start reads the whole fingerprint inside the lease.
    unsigned engine_capability(const std::filesystem::path& install, const capability_probe& probe = query_capability);

    void write_json(const result& value, rapidjson::Value& out, rapidjson::Document::AllocatorType& allocator);
    std::string to_json(const result& value);
}
