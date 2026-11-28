# Launcher design

The desktop interface and update model follow the companion project's [launcher design](https://github.com/ChronoRixun/show23-pc/blob/main/docs/launcher.md), [builder design](https://github.com/ChronoRixun/show23-pc/blob/main/builder/README.md) and [architecture](https://github.com/ChronoRixun/show23-pc/blob/main/docs/architecture.md).

| File | Role |
| --- | --- |
| [setup_run.cpp](../src/launcher/show23/setup_run.cpp) | Setup stages and publication order |
| [setup_verification.cpp](../src/launcher/show23/setup_verification.cpp) | Read-only checks shared by setup and Verify Files |
| [game_record.cpp](../src/launcher/show23/game_record.cpp) | Saved game paths and startup readiness |
| [part_manifest.hpp](../src/launcher/updater/part_manifest.hpp) | Part manifest and install admission |
| [part_store.cpp](../src/launcher/updater/part_store.cpp) | Active runtime metadata, Ready state and Verify Files |
| [release-manifest.md](release-manifest.md) | Release assets, compatibility rules and install records |

Setup uses verified unpacked folders in place. The install folder contains launcher files, including `data/games/CUSA35521/game.json`. Setup writes the game record before `manifests/game-ready.txt`, then remembers the install folder. Startup checks that the marker and record are valid and that each recorded executable still exists at the saved size. Verify Files rechecks both folders and checks any installed runtime against its manifests. The bundled runtime can be staged again if its installed files fail verification. Runtime sets can also be downloaded per game ([game-channel.md](game-channel.md)). Mods handles local pack folders and their enabled state. Pack schema validation and loading belong to the runtime.


## Game tiles

The sidebar lists the games that `get-games` returns, one row per game descriptor ([game.hpp](../src/launcher/games/game.hpp)) with its name, art, features and the names of its commands. Home, Set up and Mods are one generic page that shows the selected tile. Each tile keeps its own status, Set up choices and progress, Play session, Verify Files result and runtime messages, so starting Set up or Play on one tile leaves the other tiles as they were, and switching back returns to the view the tile was left on. A game without art gets a plain card with its initials. The versions panel and Settings > Updates show the runtime bundled with the launcher, which is the Show 23 runtime. Test instances of fixture builds also list the synthetic Fixture game.

## Package setup

Package setup extracts into a uniquely named staging folder beneath the selected install's game directory. After the same folder verification used for an in-place install, it moves the verified base and optional update into the game directory, writes a record with mode "installed", and publishes the ready marker last. The previous installed copy is moved aside during publication and the launcher rolls it back if publication fails. The Home removal action applies only to an installed copy and keeps the original packages, profiles, logs and other launcher data.

Choosing a player-supplied unpacker is a trust decision. Before running it, the launcher shows the full path and asks for consent to run the executable with the player's permissions. Consent is remembered for that path and SHA-256. A bundled program uses the release's trust and needs no separate consent. The job controls process lifetime, and the launcher validates the extraction result and checks for direct sibling writes. This is not a filesystem sandbox.

The supplied program takes precedence over a bundled program. For portable releases, put unpacker/orbis-unpkg.exe or unpacker/ps4-pkg-tool.exe in the show-pc data directory beside the launcher executable. For installed mode, put it in %LOCALAPPDATA%/show-pc/unpacker. If both are bundled, the launcher tries orbis-unpkg.exe first.


## Play and the bundled runtime

The playable portable release ships the runtime under the launcher's portable data root. The launcher verifies the bundle, stages only manifest-listed runtime files into the chosen install, and activates the version through manifests/runtime.txt after verification. A verified active runtime takes precedence. Setup's data directory stays outside publication. Release discovery for runtime parts is separate from this bundled installation.

Setup and Play can stage the native runtime in a fresh install. Verify Files and Home status report a damaged runtime without changing it. Repair is a deliberate same-version replacement from the verified bundle. GUI and Windows command-line Play hold the same shared lease. Staging and Repair use the exclusive lease.

Play rechecks the active runtime. The embedded interpreter prepares and verifies the boot and content cache under `data/engine-cache/CUSA35521` from the recorded 1.00 base. The game uses `data/profiles/default/engine` for its settings and saves. If needed, the server generates the local CA. After the server opens both loopback listeners, Play starts the native engine from its component directory. The engine exiting, Stop, or confirmed launcher close ends the server job. The optional 1.21 update is used by the local server for card art.

Fresh setup records the initial server version in `manifests/server-state-version.txt`. It refuses an existing server state file. The launcher updater changes its own version folder independently of the selected runtime. Runtime activation holds the exclusive lease and Play activity lock, publishes the verified new slot and its predecessor record, and replaces `runtime.txt` last. Before that replacement, the preceding slot continues to work. Retrying can reuse matching inactive files.

Play raises the server floor before starting a newer server. Manual Play records it before handing off to the timed session. Runtime restoration, Play, card import and Repair enforce this floor. Runtime activation and restoration write only runtime files and manifests. Standalone server executables still need their own check of the state file's writer version.


## Match data

Head-to-head play needs both players to run the same game. The launcher describes an install by a match fingerprint ([fingerprint.cpp](../src/launcher/games/show23/fingerprint.cpp)): SHA-256 over a canonical text of one `key value` line per part, in a fixed order. Values hold hashes, versions and counts only, never a path, so the same inputs in two install folders give the same digest. The sources shown beside the parts name files relative to the install folder.

| Line | Read from |
| --- | --- |
| `fingerprint 1` | Format of the text |
| `title CUSA35521`, `version 1.00` | The game descriptor |
| `executable <sha256> <size>` | `data/games/CUSA35521/game.json`, base executable |
| `engine`, `server`, `profile` `<version> <sha256>` | `manifests/<release>/<part>.json`: the version and a hash of the manifest bytes, which list every runtime file |
| `packs <n>`, then `pack-<i> <sha256>` | Enabled packs in `data/mods`, in load order as the Mods page reconciles it; each hash covers the pack's relative file names, sizes and file hashes |
| `cards none` or `cards <sha256> <count>` | The newest complete card import: a hash of its `items-mlb_card.json`, the card list the local server reads |
| `unlock-all-cards true` or `false` | `data/profiles/default/server/unlock-all-cards.json` |
| `versus <n>` | `bb-probe.exe --show23-capabilities` (`versus 1` or higher), asked only after the executable matched its manifest; `0` without the capability |

The `get-match-data` command reads the parts on a worker inside a shared runtime lease and the Home page's Match data view shows the digest, each part and its source. `show-pc.exe -selftest fingerprint <install> [<report.json>]` prints the same reading as JSON and exits 0 when every part was read. A part that cannot be read (`setup`, `runtime`, `runtimeInUse`, `packs`, `cards`) gives no digest.
