# Game runtime channel and package cache

Each game's runtime (for Show 23: game engine, local server and profile) has its own version line and its own release feed. The launcher's version only labels the launcher. Show 23 runtime versions continue the show23-pc numbering (0.2.9 and up), so an install's `manifests/server-state-version.txt` never moves above what the show23-pc launchers accept.

The activation machinery is unchanged: `parts::inspect_bundled_runtime`, `stage_bundled_runtime`, `change_runtime` and `repair_bundled_runtime` take a *bundle* folder with the slot shape (`manifests/runtime.txt`, `manifests/<version>/{emulator,server,profile}.json`, `runtime/<version>/{emulator,server,tools/profile}`). The channel only produces more bundle folders. Lease, server floor, history, restore and repair work as before.

Each of them also takes the game's `server_files` (from its descriptor, `src/launcher/games`): the paths its local server reads besides `python/python.exe` and `olserver.py`, which the bundle's server manifest must list before anything is installed, activated or repaired from it (a path ending in `/` asks for at least one file in that folder). Show 23 (and the fixture game): `roster_decode.py`, `manual_mode.py`, `card_import.py`, `tables/ol-messages.csv`, `replies/`. Show 24: `roster_decode.py`, `showdown_covers.py`, `tables/ol-messages-CUSA43942-0100.csv`, `replies/`, `content/CUSA43942/r21/` (the active content), `content/CUSA43942/r19/` and `content/CUSA43942/r7/` (the earlier Conquest boards saved runs continue on). `tools/package-versioned.py --stage-only --game` refuses a server folder that lacks its game's files.

Show 21 and Show 22 each have two server parts, and the installed one decides (`parts::server_shape`, the only place that chooses). A set with `offline-only-v1` carries Show 20's server (`server.py` and its files), which never starts. A set with `card-import-v1` carries `olserver.py`, `card_import.py`, `card_link.py`, `manual_mode.py`, `progress_file.py`, `pvp_match.py`, `roster_decode.py`, `content/`, `replies/` and `tables/`, and its server runs beside the game. The descriptor (`games::show21`, `games::show22`) describes the first, its `service_shape` the second (script, files, ports, start arguments, launch plan). A set that names neither or both is refused before the download, and a server part that carries neither or both flags (`offline_only_v1`, `card_import_v1`) is not installed, activated or played. Another game gets a second server part by naming a `service_shape` and adding its key to the two checks in `set_manifest.cpp`.

Show 24 server parts 0.1.1 and newer also require `card_import.py` in the manifest and enable both Cards controls. The assembler records the set version in each installed part manifest. The launcher reads the installed server manifest version because Show 24 sets from 0.1.1 onward always carry the 0.1.1 server or newer. The 0.1.0 package already contains an older copy of the module.

## Set release

A game's repository publishes one release per runtime set, tagged `set-v<version>` (for example `set-v0.2.9` in `ChronoRixun/show23-pc`). Its assets are `set.json`, one ZIP per part and `SHA256SUMS.txt` for people. The launcher reads the release list (the [signed release index](release-index.md), else `releases?per_page=30`) on both channels: Stable takes the newest final `set-v*` release, Beta also takes pre-releases. Other tags in the repository are ignored.

`set.json` is strict schema 1. Unknown and duplicate fields are rejected.
Launcher 1.5.0 adds an optional `capabilities` array. See the
[mod overlay runtime contract](mods.md#runtime-sets) for Show 23 and Show 24.

~~~json
{
  "schema": 1,
  "game": "show23",
  "version": "0.2.9",
  "channel": "stable",
  "min_launcher": "0.2.9",
  "parts": [
    {"part": "emulator", "version": "0.2.9", "name": "show23-emulator-0.2.9.zip", "size": 123, "sha256": "<64 hex>"},
    {"part": "server", "version": "0.2.9", "name": "show23-server-0.2.9.zip", "size": 456, "sha256": "<64 hex>"},
    {"part": "profile", "version": "0.2.9", "name": "show23-profile-0.2.9.zip", "size": 78, "sha256": "<64 hex>"}
  ]
}
~~~

- `version` equals the tag's version; `channel` is `beta` exactly for a pre-release version, as in part manifests.
- `min_launcher` is the oldest launcher that may install the set.
- `parts` lists emulator, server and profile, in that order. A part's `version` is the set in which its ZIP last changed. `name` is the release asset, a plain file name ending in `.zip`.
- A part ZIP holds the part's files at their paths in the component folder, and nothing else.

The launcher writes each part manifest of the assembled bundle itself: version and channel from the set, `min_launcher` from the set, `compatibility.launcher` `>=<min_launcher>`, the other parts `=<set version>`, and the files in ZIP order with their sizes and SHA-256. `tools/package-versioned.py` writes the bundled runtime's manifests with the same rules and byte format, so a set and a launcher package of the same version give identical manifests (and the same match fingerprint).

## Package cache

Under the launcher data folder (portable `show-pc\`, else `%LOCALAPPDATA%\show-pc`):

| Path | Contents |
| --- | --- |
| `packages\<game>-downloads\<sha256>.zip` | Verified part ZIPs, named by content. Rehashed before each use; a mismatch is deleted. |
| `packages\<game>-<version>\` | An assembled set: the slot shape above plus the `set.json` it came from. Published by one rename of a finished temporary folder. |
| `packages\.<game>-*` | Temporaries; removed at the next fetch. |

A part whose SHA-256 is already cached is not downloaded again, so an engine-only update downloads one ZIP. Offline, the assembled sets on disk are still offered. A download needs room for the missing ZIPs plus 10%, and assembly room for the ZIPs' expanded size plus 10%. After a new set is assembled, only that set and the set of the install's active release stay assembled, and only the ZIPs those two list stay cached.

## Selection

The bundle for a game is the newest of the launcher's own bundled runtime and the assembled sets of that game; a tie keeps the launcher's bundle. Setup, Play, Update engine and server and Restore use that choice. When the active runtime is damaged and the newest bundle is another release, the status check and Repair use the bundle of the active release instead, so Repair still works after a newer set was downloaded.

## Channel and Settings

A game follows the launcher's update channel unless `<game>-runtime-channel` (`stable` or `beta`) says otherwise. Open that game's **Settings > Updates**, or **Set up > Updates** before setup, to choose its channel. The first option, **Same as the launcher (Stable)** or **Same as the launcher (Beta)**, names the launcher's current channel. The launcher reads each choice again when its own channel changes and when its first start is confirmed. A result belongs to the channel it checked. When that channel changes, the launcher discards the old result.

The game's **Updates** section has its installed engine and server or package version, check status, download size and progress, **Download**, **Update**, **Restore previous**, and **Use a downloaded file…** when available. **Download** fetches and assembles the set. **Update engine and server** activates it. **Check for updates** in the game's **Updates** section checks that game's feed. **Settings > Launcher > Check for updates** checks the launcher and all game feeds. Downloads wait while Play, Setup, card import, Verify Files or a runtime change runs, and those wait while a download runs.

The Show 23 **Engine and server** row and the game page's version strip show where the active runtime came from (`get-parts` `source`). **Included with the launcher** is its own bundle. **Downloaded update** is an assembled set. **From the install folder** is a release already present, such as one set up by show23-pc. Before setup, the row describes the bundle Setup would use. The Show 24 row describes its own runtime channel.

## Update notice

After its own update check, the launcher checks each playable game's channel in sequence while online and the game is idle. It never downloads in the background. The last successful result is kept as `<game>-update-check` with the channel, the offered version, any required launcher version, the download size and the time of the check. The start-up check asks again when the cache is three hours old or the launcher has no usable result for that channel. **Settings > Launcher > Check for updates** still checks every game's feed. Home also has a Check for updates button by the version line. It checks that game only, with at least ten seconds between requests, and is disabled offline, while the game runs or while a check is in progress. A successful Home check refreshes the badge or briefly says "Up to date". Network and rate-limit errors keep the last good result, and technical details go to the launcher log. Test instances run automatic checks only with `LAUNCHER_FIXTURE_UPDATE_NOTICE=1`.

`get-game-channel` reports the notice as `update`: `kind` is `available` (a newer set than any downloaded), `ready` (a downloaded runtime newer than the active one), `needsLauncher` (the newest set needs launcher `minLauncher` or newer) or empty, with `version`, `size` and `due`. Each check also reports `needsLauncher` and `needsVersion` beside its error text. The notice is compared with what the PC has now, so it disappears after an update from Settings as well. The game list shows "Update available" or "Update launcher". Home shows "Update available" with the version, or "Update the launcher first". Nothing shows offline, while the game runs, or before the game has a playable runtime (Set up and the first download on Home cover that). The offer is compared with the newest runtime the PC has, the active one included. After Restore previous engine and server (or Restore for Show 26), the version the player went back from is kept as `<game>-update-declined`: neither it nor an older one is offered again until a newer one appears or an update is made, and the next prompt for that game focuses the button for the installed version.

Play, Host and Join share a thirty-minute interval per game. They request a fresh result when due and give the check up to five seconds. A failed or slow check lets the game start with the installed version. The prompt names both versions when the launcher knows which one is installed. For example, a player on 0.1.18 can choose "Update and play" or "Play 0.1.18". If the installed version is unknown, the button reads "Play this version". Update and play downloads the set when needed (after a fresh check when the offer came from an earlier start), switches to it like Update engine and server (the click confirms the switch and keeps the previous runtime for Restore), lets the runtime check pass, and then plays. A bar above the page shows the progress and Cancel while it downloads. A cancelled or failed download switches nothing, and the download resumes next time. A failed switch keeps the previous runtime active and does not play. When the switch succeeds but the new runtime then fails its check, the launcher restores the runtime it replaced (`runtimeUndoVersion`), says the update was undone, and offers to play the previous version. If that is not possible it says the new version failed its check and points to Repair and Restore previous. A failed download or switch offers the installed version and Try again. A set that needs a newer launcher offers Update launcher or the installed version. There is no prompt during Set up, Verify Files or a card download, and Verify Files and card downloads wait while an update runs. Show 26 uses its own download and switch (`update-show26-package`) for a set-up multipart run and says that its download is large.

## Show 20

MLB The Show 20 (CUSA17357) uses its own engine and local server set. Set up accepts an unpacked version 1.00 folder and an optional 1.08 update folder. Play uses the 1.00 base. When the active set declares `art-overlay-108-v1` (carried as `art_overlay_108_v1` on the server part) and the recorded 1.08 folder still holds `PS4/LIVECONTENT`, Play passes that folder to the engine as `BB_SHOW20_OVERLAY_DIR` and starts the server with `--art-108`; otherwise neither, with one line in the launcher log. The launcher has a separate install folder and update channel for this game.

Show 20 server parts 0.1.1 and newer ship `card_import.py` next to `server.py` and list it in the server manifest. The launcher checks the active server version, manifest entry and script before enabling **Download special cards**. The 0.1.0 server still supports Play. Card import downloads the archived catalogue, preserves finished pages if interrupted and records completion under `data\import-cache\`. The first download can take about 30 minutes.

To provide a local set offline, put its assembled slot and `set.json` under `packages\show20-<version>\` in the launcher data folder. Keep the three part ZIPs by SHA-256 under `packages\show20-downloads\`. **Set up > Updates** names the cached version. The normal runtime checks verify the set when preparing the install.

## Show 21 and Show 22

With a `card-import-v1` set, Play starts `python/python.exe -B olserver.py run --install <install> --stop-file=<path>` on 127.0.0.1 ports 10000 and 10080, after `gen-certs --install <install>` when `data/profiles/default/server/ca.pem` is missing, and gives the engine `--show21-local-ca <ca.pem>` or `--show22-local-ca <ca.pem>`. Waiting for the ports, stopping through the file and the messages are Show 23's. There is no online play: the launcher sets no pairing variables and no account. Inherited variables that start with `OLSERVER_`, `SHAD_`, `SHOW23_`, `CARD_IMPORT_` or `BB_` never reach the server.

The first Play records the server version in `manifests/server-state-version.txt`, so **Restore previous engine and server** leads back to an offline set only before it. An `offline-only-v1` set plays without a server and records nothing. No update, restore or repair touches `data/profiles/default/server` (team, cards, packs, Stubs) or `data/import-cache`.

## Show 24

Show 24's channel is `ChronoRixun/show24-pc` with the same `set-v<version>` releases and strict schema-1 `set.json` (`"game": "show24"`). The launcher package carries no Show 24 runtime, so a set-up tile plays only once a set is downloaded from that channel. While the channel has no set, the game’s **Updates** section says so (`unpublished`, or `offline` in offline mode) and the tile cannot play. Schema 1 lists part ZIPs of the one release, so the engine ZIP built from the show24-pc engine and the server ZIP from the Show 24 server must both be uploaded to that release. Taking the engine from a release of another repository needs a schema 2 (a `repo` and `tag` per part, each checked against its own download allow-list); it is not defined yet.

Show 24's runtime versions start at 0.1.0 and are staged with `tools/package-versioned.py --stage-only --game show24`. The parts hold:

| Part | Files |
| --- | --- |
| Game engine | `bb-probe.exe` and its DLLs, `MANIFEST.tsv` (each file's licence and package), `LICENSE`, `SOURCE.txt` (the source offer; no launcher package carries Show 24's notices), `licenses/`, default `bbport.ini` and `input.ini`, `prepare.py` ([tools/show24-runtime/prepare.py](../tools/show24-runtime/prepare.py)) and the engine's `prep/prepare.py`, `prep/link_modules.py`, `prep/link_libc.py`, `prep/content_profile.py` |
| Local server | `olserver.py`, `roster_decode.py`, `showdown_covers.py`, `card_import.py`, `LICENSE.txt`, `tables/ol-messages-CUSA43942-<build>.csv`, `replies/`, `content/`, the embedded `python/` and `vendor/` (Pillow). No `manual_mode.py` or `tables/ol-messages.csv`: the tile has no manual commands and the server reads the per-build table |
| Game profile | `defaults.txt` |

Show 24 sets name a `min_launcher` of `1.0.0` or earlier (set-v0.1.0 names `1.0.0`; `package-runtime.py --min-launcher`): every show-pc launcher carries the Show 24 channel reader and the per-game server check. Launchers before 1.1.0 list the tile only in test instances, so for players the tile and its sets start with 1.1.0.

`prepare.py` checks the recorded 01.00 base (`game.json`, `param.sfo` `APP_VER` 01.00, the `eboot.bin` size and SHA-256) and builds `boot-linked.bin` and `content.bin` into `data\engine-cache\CUSA43942\v1-<eboot sha256>-<16 hex>` as the port's `run.py` does; the key covers the eboot, `param.sfo`, `libc.prx`, `libSceFios2.prx`, `PS4\ffmpeg.prx` and the scripts. It prepares no trophies: the engine's trophy reader carries a decryption key, so it is not packaged (as for Show 23), and the launch plan leaves `--trophies` out.

## International Classic originals

An International Classic set with originals support lists a nonempty `edition/originals-v1.json` in its installed profile part. The marker records schema 1, file count and byte total. The release set can advertise `edition-originals-v1`. The installed profile keeps the same part-manifest format and lists the marker as an ordinary file.

When the set and recorded base are both present, the launcher checks the copies under `data/edition-originals` in the background. An incomplete store starts the installed builder in check mode. If the builder finds all the files and the install drive has room, the launcher runs collect mode. Both actions can use a folder selected by the player. The builder writes a fresh report for each action, and the game page lists unavailable originals.

Play verifies the stored files and holds them open through the session. The launcher passes `--originals` when it builds the pack and checks the pack against the store. The engine receives the store path through `BB_EDITION_ORIGINALS`. The game executable and modules still come from the recorded base. Sets without the marker continue to build and verify from the base folder.

## Show 26

Show 26 publishes schema 2 of the multipart index as `set.json` on its `v<version>` releases. Launcher 1.4.0 reads the ordered runtime, server, tools and Python parts, plus optional immutable content. It verifies each ZIP by digest and size, applies the role's path allowlist, and stages the combined package before publication. The source ZIP is available on the release page as a separate download.

The Show 26 row uses **Download** for the missing parts and **Update** to prepare a trial. The launcher confirms the trial when the package reports the interactive title menu and, for Diamond Dynasty, a listening local server. The previous package remains available for restore. Full-ZIP releases use the schema 1 `show26-set.json` index. [Show 26 setup and package contract](show26.md)

## Launcher package

The portable package still carries one Show 23 runtime so that Setup works offline, labelled with the Show 23 runtime version given explicitly (`--runtime-version`, required), never with the launcher version.

## PS4 test kits

A test kit is one stored ZIP under 2 GiB, with exactly `kit.json`, `kit.json.sig`, `set.json` and the three part ZIPs named by `set.json`. The schema 1 kit description has kind `show-pc-test-kit`, game, version, base, a plain title of up to 80 characters, an ISO UTC `created` timestamp, and a `set` object containing size and SHA-256 for the exact `set.json` bytes. The signature uses the release-index keys over the UTF-8 bytes `show-pc-test-kit-v1\n` followed by the exact kit description. The set authenticates its parts.

The base must match the installed set. Use `X.Y.Z-beta.N.test.K` on `X.Y.Z-beta.N` or `X.Y.(Z+1)-0.test.K` on stable `X.Y.Z`. The kit must keep the base server files and capabilities. Its server manifest retains the base version so the progress floor allows Restore after Play. Kit bundles are kept separately from channel bundles. Play copies `bbport.ini` and `input.ini` into a profile only when they are missing or empty, so a kit that only changes those defaults does nothing for a player who has already played. Put the change in the engine, or tell the player which setting to edit.

Build with `python -B tools/package-test-kit.py --folder <set-folder> --base <installed-version> --title <title> --key <key.pem> --pass-file <passphrase-file> --out <kit.zip>`. The tool also accepts `--pass-dpapi`. Use its suggested `test-<game>-<slug>` pre-release tag so release discovery skips it.

## Publishing a set

For Show 20, 21 and 22, `tools/package-versioned.py --stage-only --game <game>` stages `emulator/prepare.py` with the selected game's title ID, `eboot.bin` size and SHA-256. Use the same `--game` when packaging the set.
For Show 21 and 22, staging also writes `emulator/SOURCE.txt` with the game's own repository, its `set-v<version>` tag and the upstream engine base. Sets with `offline-only-v1` carry the Show 20 server unchanged and never start it. When the staged server has `olserver.py`, its own file list applies instead. A Show 21 or Show 22 set needs exactly one of `--capability offline-only-v1` and `--capability card-import-v1`, and `tools/package-runtime.py` checks that the server part has the matching entry file.

`tools/package-runtime.py --runtime <slot-shaped runtime folder> --version <set version> [--game show24] --out <new folder> [--previous <earlier set.json>]` writes `set.json`, the part ZIPs and `SHA256SUMS.txt`. Output is deterministic: the same inputs give the same bytes. With `--previous`, a part whose ZIP is byte-identical to the earlier set's keeps its earlier part version and asset name. Upload every file of the output folder to the `set-v<version>` release.

Use `--capability NAME` once for each capability in the set. Names must be unique and contain 1 to 64 lowercase ASCII letters, digits or hyphens. `--mod-overlay` adds `mod-overlay-v1` for Show 23 and Show 24. Give that capability only once. Any set that declares capabilities requires `--min-launcher 1.5.0` or later because older launchers reject the `capabilities` field. For Show 20, `--capability ratings-import-v1` declares support for the separate Live ratings import used by launcher 1.6.3.

For Show 23 and Show 24, `--capability pvp-online-v1` declares online play. The launcher records it as `"pvp_online_v1": true` in the installed server part manifest. On such a set, the launcher always starts the server with `--stop-file=<path>` and stops it by creating that file. It waits up to 75 seconds before ending the process. Sets without this capability keep their previous launch arguments and hide the switch.

For Show 23, launcher 1.9.11 recognizes this capability starting with set 0.3.1-beta.2. **Play online** defaults to on independently of Show 24. With the switch off, Offline mode on or no network, the launcher adds `--online=off` to `run`. Otherwise the server uses its own `pvp.json` and Play asks `friend-runtime-env` for the account and name. If the lookup fails, Play continues with the usual player name.

For Show 24, with the game page's **Play online** switch on, Play also runs `olserver.py friend-runtime-env` and starts the server with the pairing service variables. **Play online** is on for new installs; a setting a player already has is kept. If online play can't start, the game starts offline and says why. Sets without the capability play exactly as before.

Show 24 sets with Wave 2 support declare `--capability pvp-dd-modes-v1` alongside `--capability pvp-online-v1`. Set `--min-launcher` to a launcher release that supports both capabilities. The launcher records `"pvp_dd_modes_v1": true` in the installed server manifest. When **Play online** is on and the launcher is connected, it sets `SHOW24_PVP_DD_RANKED`, `SHOW24_PVP_DD_EVENTS` and `SHOW24_PVP_DD_BR` to `1` for both server commands. Players choose the mode in the game. Support diagnostics reports whether the server profile contains `pvp-events.json` or `pvp-battle-royale.json` and gives their sizes. Those files can change the player's matchmaking queue.

Show 24 sets whose engine and server read a pack folder as one mods manifest entry declare `--capability mod-folder-files-v1` alongside `--mod-overlay`. Sets whose server provides `olserver.py import-faces` declare `--capability face-import-v1`. `tools/package-runtime.py` accepts both only for Show 24 and requires `mod-overlay-v1` with `mod-folder-files-v1`. Older launchers accept the names and ignore them, so the set's `--min-launcher` can stay unchanged. Launcher 1.9.0 and later offer the face import with both capabilities. [Mods](mods.md#folder-entries-and-the-show-24-face-import) describes the contract.
