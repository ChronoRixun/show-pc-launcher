#pragma once

#include "release_index.hpp"

// Where the signed release index lives and the Ed25519 public keys it must be signed with
// (docs/release-index.md). Two keys, so that signing can move to `next` without a launcher release;
// a later release retires the old one.
//
// These are test keys: the release keys are filled in at release time with the output of
// `tools/mirror-index.py keygen` (<name>.pub.hpp.txt). Until then no published index verifies and
// every check asks GitHub's API, as launchers did before the index.
namespace release_index_keys
{
    // Served by GitHub Pages from ChronoRixun/show-pc-releases.
    inline constexpr auto origin = "https://releases.aethyrion.org";
    inline constexpr auto base_url = "https://releases.aethyrion.org/v1";

    // Test key "current": ZU4qvJG75KofGYTno/jiJtPC3i/hYnSBHlgT0EFP2fQ=
    inline constexpr release_index::public_key current{
        0x65, 0x4e, 0x2a, 0xbc, 0x91, 0xbb, 0xe4, 0xaa,
        0x1f, 0x19, 0x84, 0xe7, 0xa3, 0xf8, 0xe2, 0x26,
        0xd3, 0xc2, 0xde, 0x2f, 0xe1, 0x62, 0x74, 0x81,
        0x1e, 0x58, 0x13, 0xd0, 0x41, 0x4f, 0xd9, 0xf4,
    };

    // Test key "next": sT2aZKqOTGzI4mrrFyd4iWDb6C7L4NERcEkmciZrv+Y=
    inline constexpr release_index::public_key next{
        0xb1, 0x3d, 0x9a, 0x64, 0xaa, 0x8e, 0x4c, 0x6c,
        0xc8, 0xe2, 0x6a, 0xeb, 0x17, 0x27, 0x78, 0x89,
        0x60, 0xdb, 0xe8, 0x2e, 0xcb, 0xe0, 0xd1, 0x11,
        0x70, 0x49, 0x26, 0x72, 0x26, 0x6b, 0xbf, 0xe6,
    };

#ifdef LAUNCHER_UPDATE_FIXTURE
    // The feature checks' key, trusted only by a fixture build's test instance with a loopback fixture.
    // Its private half is public on purpose: the 32-byte seed is SHA-256("show-pc release index fixture key")
    // (tools/dev/check_features.py signs with it).
    inline constexpr release_index::public_key fixture{
        0x29, 0x1b, 0xdb, 0x9b, 0xe5, 0xcd, 0x86, 0xa1,
        0x77, 0x35, 0xfe, 0x77, 0x68, 0xfa, 0x7a, 0xc2,
        0xb1, 0xcc, 0xd6, 0xd0, 0xc3, 0x15, 0x25, 0x81,
        0x8f, 0x05, 0xfe, 0x31, 0x62, 0xc3, 0x1b, 0x0e,
    };
#endif
}
