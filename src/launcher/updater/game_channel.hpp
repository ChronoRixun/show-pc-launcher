#pragma once

#include "part_store.hpp"
#include "release_channel.hpp"
#include "set_manifest.hpp"
#include "tools/checked_download.hpp"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace games { struct game_descriptor; }
namespace test_kit { class package; }

// A game's runtime update channel and package cache (docs/game-channel.md). The channel turns a
// published runtime set into a bundle folder with the slot shape; part_store.hpp activates bundles.
namespace game_channel
{
    namespace fs = std::filesystem;

    // <launcher data>/packages
    fs::path packages_root();
    // <root>/<game>-<version>: an assembled set.
    fs::path set_folder(const fs::path& root, std::string_view game, std::string_view version);
    // <root>/<game>-downloads: verified part ZIPs named <sha256>.zip.
    fs::path download_folder(const fs::path& root, std::string_view game);

    // The newest of `launcher_bundle` and the game's assembled sets; a tie keeps `launcher_bundle`.
    // Stable requires a readable stable set.json. With `release`, the one holding exactly that runtime release (empty when none does).
    fs::path select_bundle(const fs::path& root, std::string_view game, const fs::path& launcher_bundle,
                           std::string_view release = {}, release_channel::channel selected = release_channel::channel::beta);
    fs::path select_bundle(const games::game_descriptor& game, const fs::path& launcher_bundle);
    // The runtime release a bundle or install folder selects ("" when none).
    std::string release_of(const fs::path& folder);

    // Where the runtime the Versions rows describe came from: the install's active release, or without
    // one the bundle Setup would use. The release of the launcher's own bundle is `launcher` (a tie keeps
    // the launcher's bundle, as in select_bundle); one assembled in `root` is `channel`; any other active
    // release was already in the install folder (for example set up by show23-pc), `install`.
    enum class runtime_source { none, launcher, channel, install };
    runtime_source source_of(const fs::path& root, std::string_view game, const fs::path& launcher_bundle,
                             const fs::path& install, release_channel::channel selected = release_channel::channel::beta);
    // "launcher", "channel", "install", or "" for none.
    std::string_view source_name(runtime_source source);

    // inspect_bundled_runtime against the newest bundle. When that offers neither Play, a fresh stage
    // nor a repair, a bundle of the install's active release is asked whether it can repair it.
    parts::runtime_check inspect(const games::game_descriptor& game, const fs::path& launcher_bundle,
                                 const fs::path& install, std::string_view launcher_version);
    // Repair uses the bundle of the install's active release, else the newest.
    fs::path repair_bundle(const games::game_descriptor& game, const fs::path& launcher_bundle, const fs::path& install);

    // <game>-runtime-channel: "stable" or "beta", or empty to follow the launcher's channel.
    std::string channel_setting(const games::game_descriptor& game);
    bool set_channel_setting(const games::game_descriptor& game, std::string_view value);
    release_channel::channel channel_for(const games::game_descriptor& game);

    struct offer
    {
        release_channel::release release;
        set_manifest::manifest set;
        std::string set_json;
    };

    struct check_result
    {
        std::optional<offer> found;
        std::string error;
        bool unpublished{};
        // The newest set needs a newer launcher: its version and min_launcher (`error` says so in English).
        std::string needs_version, needs_launcher;
    };

    // Asks the game's repository for its newest runtime set on `selected` and reads its set.json.
    check_result check(const games::game_descriptor& game, release_channel::channel selected, std::string_view launcher_version);

    // Bytes still to download for `set` (cached ZIPs are not counted).
    std::uint64_t missing_bytes(const fs::path& root, const set_manifest::manifest& set);

    struct fetch_result
    {
        std::string error;
        std::vector<std::string> downloaded; // asset names fetched by this call
        fs::path bundle;                     // the assembled set on success
    };

    using checked_download::progress_callback;
    using cancel_check = std::function<bool()>;

    // Downloads the missing part ZIPs of `found` into the cache and assembles the set. Afterwards only
    // that set and the one of `install`'s active release stay assembled.
    fetch_result fetch(const games::game_descriptor& game, const offer& found, std::string_view launcher_version,
                       const progress_callback& progress, const cancel_check& cancelled, const fs::path& install = {},
                       bool cache_only = false);

    // Removes assembled sets other than `keep` and cached ZIPs that no kept set lists.
    void prune(const fs::path& root, std::string_view game, const std::vector<std::string>& keep);

    bool active_kit(const fs::path& install, std::string_view version, std::string_view game);
    void prune_kits(const fs::path& install, std::string_view game);
    std::string install_kit(test_kit::package& kit, const games::game_descriptor& game, const fs::path& install,
                            std::string_view launcher_version, const cancel_check& cancelled);

    // Assembles `set` from verified ZIPs (emulator, server, profile) into set_folder(root, ...).
    // Empty on success, also when that set is already assembled with the same set.json.
    std::string assemble(const fs::path& root, const set_manifest::manifest& set, std::string_view set_json,
                         const std::array<fs::path, set_manifest::runtime_parts.size()>& zips, std::string_view launcher_version,
                         const test_kit::package* kit = nullptr, const parts::manifest* base_server = nullptr,
                         const cancel_check& cancelled = {});
}
