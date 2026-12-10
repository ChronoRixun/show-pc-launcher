#pragma once

#include "release_index.hpp"

// Where the signed release index lives and the Ed25519 public keys it must be signed with
// (docs/release-index.md). Two keys, so that signing can move to `next` without a launcher release;
// a later release retires the old one.
//
// The release keys, made with `tools/mirror-index.py keygen` (<name>.pub.hpp.txt): "current" signs
// today's indexes; "next" is ready for a key change without a launcher release.
namespace release_index_keys
{
    // Served by GitHub Pages from ChronoRixun/show-pc-releases.
    inline constexpr auto origin = "https://releases.aethyrion.org";
    inline constexpr auto base_url = "https://releases.aethyrion.org/v1";

    // "current" (key-1): yn5Ujy3aRMSGa2M3c1NzRMSmFwpriMgHk7Ur0d39EgU=
    inline constexpr release_index::public_key current{
        0xca, 0x7e, 0x54, 0x8f, 0x2d, 0xda, 0x44, 0xc4,
        0x86, 0x6b, 0x63, 0x37, 0x73, 0x53, 0x73, 0x44,
        0xc4, 0xa6, 0x17, 0x0a, 0x6b, 0x88, 0xc8, 0x07,
        0x93, 0xb5, 0x2b, 0xd1, 0xdd, 0xfd, 0x12, 0x05,
    };

    // "next" (key-2): BCKsn/nRo3hRRxf6p/a9MCEFd/5vDK//lXWp4kWpk6o=
    inline constexpr release_index::public_key next{
        0x04, 0x22, 0xac, 0x9f, 0xf9, 0xd1, 0xa3, 0x78,
        0x51, 0x47, 0x17, 0xfa, 0xa7, 0xf6, 0xbd, 0x30,
        0x21, 0x05, 0x77, 0xfe, 0x6f, 0x0c, 0xaf, 0xff,
        0x95, 0x75, 0xa9, 0xe2, 0x45, 0xa9, 0x93, 0xaa,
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
