#pragma once

#include "release_channel.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The signed release index (docs/release-index.md): one small JSON file per repository on the
// launcher's own host, listing what GitHub's release API would, so that an update check does not
// spend GitHub's unauthenticated API allowance. A detached Ed25519 signature covers the file's exact
// bytes; the public keys are compiled in (release_index_keys.hpp). An index that is unsigned, for
// another repository, expired, older than one this launcher has seen, too large or malformed is
// refused, and the caller asks GitHub's API as before. Asset downloads stay on GitHub and keep their
// allow-list, sizes and hashes.
//
// No network, files or Windows here (release_source.cpp fetches): the unit tests build it.
namespace release_index
{
    inline constexpr std::size_t max_index_bytes = 256 * 1024;
    inline constexpr std::size_t max_signature_bytes = 1024;
    inline constexpr std::size_t max_releases = 30;
    inline constexpr std::size_t max_assets = 64;
    // An index is valid for at most this long after it was generated, whatever `expires` says.
    inline constexpr std::int64_t max_lifetime_seconds = 31ll * 24 * 60 * 60;
    // JSON numbers above 2^53 - 1 don't survive every tool that writes the index.
    inline constexpr std::uint64_t max_sequence = (1ull << 53) - 1;

    using public_key = std::array<std::uint8_t, 32>;

    struct document
    {
        std::string repo;
        std::uint64_t sequence{};
        std::int64_t generated{}; // Unix seconds
        std::int64_t expires{};
        std::vector<release_channel::release> releases; // in the file's order
    };

    // "<name>.json" for "owner/name"; empty when `repo` isn't one.
    std::string file_name(std::string_view repo);

    // The launcher property holding the highest sequence seen for `repo`.
    std::string sequence_key(std::string_view repo);

    // "2026-12-09T08:30:00Z" (exactly that form) as Unix seconds.
    std::optional<std::int64_t> parse_utc(std::string_view text);

    // Strict: schema 1, every known field exactly once and nothing else, the size caps above, each
    // release's tag naming its version as release tags do ("v<version>" or "set-v<version>"), no
    // drafts and no tag twice. `error` says why when nullopt.
    std::optional<document> parse(std::string_view json, std::string& error);

    // Whether `signature` (the .sig file: base64 of 64 bytes, trailing white space allowed) is a valid
    // Ed25519 signature of exactly `body` by one of `keys`.
    bool verify(std::string_view body, std::string_view signature, std::span<const public_key> keys);

    struct verdict
    {
        bool usable{};
        std::string error;  // why the index was refused (when !usable)
        std::uint64_t sequence{};
        std::size_t skipped{}; // releases left out because an asset URL isn't allowed
        std::vector<release_channel::release> releases;
    };

    // The whole check, in this order: sizes, signature, parse, repository, expiry (`now` in Unix
    // seconds), then the sequence against `highest_seen` (equal is fine). A release with an asset whose
    // URL `allowed` refuses is left out. The caller stores `sequence` when it is higher than before.
    verdict check(std::string_view repo, std::string_view body, std::string_view signature, std::int64_t now,
                  std::optional<std::uint64_t> highest_seen, std::span<const public_key> keys,
                  const std::function<bool(std::string_view url)>& allowed);

    // The releases a GitHub list read with `tag_prefix` would give (release_channel::parse_releases_json):
    // those whose tag starts with the prefix and names their version after it.
    std::vector<release_channel::release> with_prefix(const std::vector<release_channel::release>& releases, std::string_view tag_prefix);
}
