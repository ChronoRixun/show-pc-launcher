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

When Set up finishes without an engine and local server, the launcher opens Home at the download controls. It checks the game's selected channel online. **Download engine and server** downloads the offered set and installs it for that game. Home shows progress, a Cancel button during transfer and a Retry button after an error. The ZIP import link opens the game’s **Settings > Updates**. Show 26 downloads or locates a package as part of its own Set up flow.


## Game tiles

The sidebar lists the games that `get-games` returns, one row per game descriptor ([game.hpp](../src/launcher/games/game.hpp)) with its name, art, features and the names of its commands. Home, Set up, Mods and game Settings each show the selected tile. Each tile keeps its own status, Set up choices and progress, Play session, Verify Files result and runtime messages, so starting Set up or Play on one tile leaves the other tiles as they were, and switching back returns to the view the tile was left on. A descriptor names a card for Home, an optional banner behind it and a small thumb for the sidebar (the sidebar shows the card scaled down when there is no thumb); a game without art gets a plain card with its initials. The tile art is original and is drawn by [art/tiles/build.py](../art/tiles/build.py): one layout for every game, in the colours of that year's game. The game page's version strip shows the active version and opens the game's **Updates** section through **Manage updates**. The launcher moves the selected game's update controls between **Set up > Updates** and **Settings > Updates**, using the same channel and update state in both places ([game-channel.md](game-channel.md#channel-and-settings)). Test instances of fixture builds also list the synthetic Fixture game.

### Show 24 tile

MLB The Show 24 (CUSA43942) has its own descriptor ([show24.cpp](../src/launcher/games/show24.cpp)) and module ([show24/](../src/launcher/games/show24/)). Setup, Verify Files, the game record, the ready marker and Play are the Show 23 code with this game's names: the record is `data/games/CUSA43942/game.json`, the marker `manifests/game-ready.txt` holds `CUSA43942`, the engine cache is `data/engine-cache/CUSA43942`, the locks are `show24-game-setup` and `show24-local-server-activity`, and the install folder is the property `show24-install`. One install folder per game, as for every tile.

**Listed** in every build since 1.1.0. A build whose solution comes from the Premake option `--hide-show24-tile` (define `LAUNCHER_HIDE_SHOW24_TILE`) lists it only in test instances; releases are built without that option, so no packaging step has to remember a flag to show the tile. `-dry-run-play show24 <install>` follows the same rule (exit code 2 where the tile is not listed).

**Set up** takes the unpacked 01.00 base folder and, optionally, the unpacked 01.21 update folder, in place. Packages are not offered yet (the page hides the choice and the command refuses `package` with `check.selection`). The checks are Show 23's with Show 24's title, content ID `UP9000-CUSA43942_00-MLBTHESHOW24SHIP`, versions 01.00 and 01.21, and the two `eboot.bin` builds the engine's local service supports (01.00: 45,843,193 bytes; 01.21: 46,209,529 bytes; SHA-256 in the descriptor). The update folder of a Show 24 dump has no `sce_module`, so its modules are not checked. A test instance of a fixture build can replace the references with the JSON file named by `LAUNCHER_FIXTURE_SHOW24_REFERENCE`, so a tiny synthetic folder sets up.

**Runtime.** The launcher package carries no Show 24 runtime. It comes from the game's channel (`ChronoRixun/show24-pc`, [game-channel.md](game-channel.md#show-24)); until one is downloaded (or while none is published), a set-up tile says so and Play stays off (status field `runtimeUnavailable`). Show 24's **Updates** section uses its runtime channel and never says "Included with the launcher". Show 24 has no Versions rows. A test instance stages its synthetic runtime at `<data>\show24-bundle`.

**Play** plays the 1.00 base (tile field `playableVersion`); with the 1.21 update recorded the page reads "Game 1.00 (1.21 update found; Play runs 1.00)". The local server is started as for Show 23 (`python olserver.py gen-certs|run --install <install>`) with `SHOW24_BUILD=0100` and without any other inherited `SHOW24_*` variable; Play waits for it on the title's own loopback address, `127.0.0.24`, ports 10000 and 10080, so a Show 23 server on 127.0.0.1 is unaffected. The engine command line is the one the port's `tools/play.sh` starts through `run.py`:

| | Show 24 launch plan |
| --- | --- |
| Arguments | `<cache>\boot-linked.bin --content-profile <cache>\content.bin --app0 <base> --user <profile>\engine\user --timeout 0 [--trophies <cache>\trophy] --local-service-ca <profile>\server\ca.pem` |
| From `run.py` | `BB_CONFIG`, `BB_INPUT_CONFIG` (the install's engine profile), `BB_GPU_USER_DIR`, `BB_VBLANK_HZ=60`, `BB_READBACK_SMALL_BUFFERS=1`, `BB_READBACK_SMALL_GATE=1`, `BB_READBACK_SMALL_MAX=4096`, `BB_READBACK_TARGETS=256x512`, `BB_EXE=eboot.bin`, `BB_LOADEXEC_FILE` (in `data\logs`) |
| From `dev-run.sh` | `BB_LOG_BUFFER=1` |
| From the launcher | `BB_WINDOW_SIZE`, `BB_FULLSCREEN`, `BB_USER_NAME` (the player name; the engine's text box starts with it, where `play.sh` presets `BB_IME_TEXT`. The game shows it like a PSN online ID: letters, digits, `-` and `_` stay, anything else, a space included, becomes `X`, so the launcher accepts only those, 3 to 16), `TEMP`/`TMP` in `data\logs` |

`--trophies` is added when the preparation wrote `<cache>\trophy\trophies.txt`. Not set: `BB_RESTART_COMMAND` (the game's Apply and restart ends the game; Play starts it again), Show 23's `BB_FPS_LIMIT`, `BB_PRESENT_MODE` and `BB_UPNP` (the local service turns UPnP off). The engine part of a Show 24 runtime set must therefore hold, besides `bb-probe.exe` and its libraries, default `bbport.ini` and `input.ini` and a `prepare.py` that speaks the launcher's preparation protocol (`prepare.py <install> --launcher-result <file>` writes `<engine cache>\<key>\{boot-linked.bin,content.bin}` and the key); the server part holds `python\python.exe`, `olserver.py` with its `tables` and `replies`.

**Cards** requires Show 24 server 0.1.1 or newer. It can download the catalogue and missing pictures and offers the Unlock all cards switch.

**Not yet:** match data, head-to-head, packages and Play on 01.21, which needs a merged base and update folder that Setup does not build.

### Show 20 tile

MLB The Show 20 (CUSA17357) has its own install and runtime channel. Its Cards panel enables **Download special cards** when the active server is 0.1.1 or newer and includes the manifest-listed `card_import.py` beside `server.py`. The launcher runs the standalone importer with the embedded Python and reads its page progress and completion record. Its archived catalogue import keeps finished pages for the next run. The Show 20 tile offers catalogue import, with Unlock all cards, mods and head-to-head unavailable. See the [Show 20 runtime contract](game-channel.md#show-20).

## Resolution

The PS4 games read their own valid `resolution-<game key>`, then the old shared `show23-resolution`, then the default of 1080p. Changing Window size in a game's Settings writes only its own key. Startup leaves the old key in place for earlier launchers. Import from show23-pc can still supply the shared starting value. Play, dry run and diagnostics use the same lookup.

## Card downloads

For Show 20, 21, 22, 23 and 24, Play pauses the import for that game. The Play worker waits for the importer process tree to exit and release the local-server activity lock before starting the game. Friend Match pauses the import before Host or Join reads the match fingerprint. When play or the lobby ends, the launcher checks the install and runtime and resumes the unfinished import. The sidebar tile shows page or picture progress and marks downloads paused for play.

The launcher records the selected install and next unfinished step in `user/<game>-card-download` under its own data folder. It replaces the record atomically. A paused or interrupted download can resume once at startup when the launcher is online and the same install still supports it. Completion, Cancel and changing the selected install clear the request. The importer keeps completed pages and pictures in its cache. The cards count as soon as every page is in. If only the picture download stops early, the importer ends with exit code 2, prints `import: pictures incomplete N` and leaves `"complete": true` with `"pictures": {"state": "partial", "missing": N}` in its manifest. The launcher reports this as `picturesMissing`, for every game: the cards are ready, N pictures are missing, and the button downloads the rest. Exit code 2 without both signs stays a failed connection. Set up, Verify Files, runtime changes and launcher restarts wait for downloads to stop. Closing the window asks first during Play, a download, Set up or Verify Files. Set up and Verify Files must be restarted after closing.

Show 21 and Show 22 have cards only when the installed server part belongs to a set with `card-import-v1`. With an offline set the Cards panel stays hidden, without a note. The importer runs as `olserver.py import-cards --install <install>`, without `--pictures` (`card_pictures` in the game's descriptor): it reads the card list and downloads no pictures, so the panel never mentions them. `get-games` then sends `cardPictures: false`. For Show 22 `card_pictures` is the only switch: turned on, the importer gets `--pictures` and the page shows their progress, the general wording and **Download the missing pictures**. It keeps its pages and the finished list in `data/import-cache/<day>`. Exit codes 0, 2 and 1 mean done, failed connection and any other failure.

Show 20 runtime sets with the `ratings-import-v1` capability add Live ratings after the cards. The launcher carries the capability in the installed server manifest and records the next step when the cards finish. The cards and ratings importers keep their own caches. The Cards panel uses the importer's ETA when available. Older runtimes download the cards alone. Show 26 estimates the time left from the observed picture download pace when the importer reports `import: pictures N/M`. Without a total it shows elapsed time.

Pausing and resuming Show 26 downloads is a follow-up that needs a restart-safe cache in its importer. Downloading cards while a game runs is a possible follow-up for each game whose local server can support it.

## Save logs for support

For Show 26, both save and review check the selected run’s exact pipeline manifest after Play closes, validate its record format and privacy, and keep the entire list when trimming logs.

The Support page's **Save logs for support** button asks `save-support-logs` for one game and writes a ZIP to the player's Downloads folder (Desktop when that folder is unavailable). Every listed game can be selected, including games that are still in setup. If none is set up, the button defaults to the last game the player tried to set up in this session, or the selected tile. Setup failures offer a button to open Support for that game. A test instance writes to its own data folder instead. The UTC name format is `show-pc-logs-<game>-<YYYYMMDD-HHMMSS>.zip`. A second save in the same second gets `-2`, `-3` and so on. The file is written under a temporary name and moved to its final name only when complete.

For Show 20, 23 and 24 the source is the install's `data/logs` folder. Play and its local server write `engine-`, `server-console-`, `server-certs-` and `prepare-` logs with the suffix `YYYYMMDD-HHMMSS-<pid>-<n>.log` ([play_session.cpp](../src/launcher/show23/play_session.cpp)); files with the same suffix form one run. The import logs `card-import-`, `ratings-import-` and `face-import-<pid>-<time>-<n>.log` are runs of their own, and the setup logs `unpack-…` are ordered by their file time. Show 26 writes `<id>.log` files into `<appdata>/logs/show26`, so there each file is a run. The ZIP takes the runs from the last 24 hours, at least the three newest and at most ten, ordered by the suffix time and else by the file's write time.

Only plain `.log` files directly in those folders are read. An unfinished PS4 setup can also contribute logs from its last attempted install folder. The collector skips subfolders, links, junctions and file names outside the game's known prefixes. It opens files with sharing so Play can keep writing. The contents use the Copy diagnostics redactor ([redact.cpp](../src/launcher/support/redact.cpp)).

Every bundle includes the available launcher logs from the launcher data folder, `data/logs/show-pc.log` and `data/logs/show-pc.previous.log`. The main launcher rotates the current log on its first write. Browser child processes and a launcher that cannot rotate append to the current file. Both files appear in **Files to save** with the same plain-file and size checks as the game logs.

Launcher logs keep diagnostic text such as GPU names, HTTP errors and runtime versions. The export masks absolute Windows paths and Linux paths under home and mount directories, including Proton paths. It keeps Windows drive letters and a few known file names. Release URLs remain readable with the query and fragment removed. Pack names use the same **Pack 1**, **Pack 2** labels in both launcher logs. The export keeps the online play error code and removes subprocess stderr from that event. It keeps only the count for merged folder names and the labels for test environment messages. The shared redactor then removes the user name, profile folder and computer name and masks other recognized personal fields.

For Show 26 the bundle also carries the game's own run logs: the plain folders under `<run_logs>/<run-id>` go in as `logs/run/<run-id>/...`, chosen by the same rule and counted separately (a folder without a log takes no place); they are redacted and trimmed like the launcher logs, they give way first when the ZIP would pass 9,000,000 bytes so the launcher logs stay whole, and the README lists which run folders were included (or states that none were found).

### Choosing what to save

The plain button keeps the one-click behaviour above. **Choose what to include** opens an inline panel with the game, the always-on launcher logs and game runs, and settings files. The panel sends optional fields to `save-support-logs`: `settings` (the allowlist below) and `plan` (list only). Without them the command saves what the one-click button saves. **Settings files** sends `settings: true`. **Review** sends `plan: true` and shows each file with its size after redaction and trimming plus the total; **Save** then writes the same selection. With `plan: true` no output folder is needed and nothing is written.

The settings allowlist is `support::settings_files` ([settings_files.hpp](../src/launcher/support/settings_files.hpp)): the engine profile `bbport.ini` and `input.ini` under `<install>/data/profiles/default/engine` for PS4 games; the game's `selection.json` for Show 26, whose render size and lighter-shadows setting are in the README, like a PS4 game's resolution; and a generated `mods.txt` with the pack names and their on/off state for every game with a Mods page. Each is read whole only when it is a regular file of at most 64 KiB, then redacted; missing files are skipped. Saves, game files, keys, certificates, tokens, server data folders and `properties.json` are never offered.

The launcher saves `user/properties.json` by flushing and replacing a file in the same folder, and skips the save if it cannot read existing settings. Before replacing damaged settings it keeps a dated copy in the same folder, retaining the three newest copies, and recovers from the last valid settings this process saw when available.

The README lists what was included, says `Settings files: not included` when they were left out (or that none of the allowlisted files were found), and explains the redaction rules. Along with the profile folder, user name and computer name, the launcher masks player and team names (Player A, Player B, ...) in known game log formats, also in the files the games name after the online name (`download0/<NAME>_RTTS.ZIP`), and account IDs (account-1, account-2, ...), including any whole number of 15 to 20 digits. `demo-account` is the shared account of every offline game. Folder names are hidden in every file: the launcher, install, game and update folders become `D:\[install folder]` and so on, any other path keeps its drive letter, the launcher's and the game's own subfolders and the file name (`D:\[folder]\data\logs\a.log`), and Windows' own folders stay. Labels are consistent within one ZIP and start over on the next save. The launcher removes protocol body dumps, cookies, authorization headers, invite keys and pairing pins. It masks IPv4 and IPv6 addresses in bundle text, including IPv6 zone IDs. IPv4 loopback and IPv6 loopback stay readable, as do ports and host names.

The first ZIP entry is `README.txt`. It contains the launcher and runtime versions and channels, game, Windows version, GPU and driver when known, UTC save time, redaction rules, included files and sizes, and the Copy diagnostics report. The README also has the last setup check in this session, including check IDs, states, reason codes and values. A setup value that is itself an absolute path becomes `<redacted>` with its file name retained when known. Paths embedded in a value are masked in place. Failed checks are written to the launcher log so they can still be shared after a restart. An unfinished setup with no game logs can still save the ZIP. The ZIP limit is 9,000,000 bytes. A log longer than about 4.3 MB keeps its first 300 KiB and its last 4 MiB, both in whole lines, with a line between them that says about how much was left out. When the ZIP is too large, the longest ends are shortened first, then beginnings are dropped. **Show file** reveals the ZIP in Explorer.

The README also includes processor and logical core count, total and available physical memory, free space by drive letter, the length of the launcher, install, game and update folder paths and whether they have spaces, characters outside English or lie in a synced folder, the read-only Windows long-path setting and mod pack counts. The additional metadata probe has a 900 ms wait budget. The README gives the selected PS4 game’s effective resolution. For Show 26, it gives render size, its automatic selection flag and lighter shadows even when settings files were left out.

Progress metadata comes from the selected install's progress directory, or the selected managed or legacy Show 26 run. The launcher checks for the primary file and reads directory metadata for neighboring copy names. It lists known copy types with an optional numeric or timestamp suffix, at most 20, newest first, with byte counts and UTC write times. Other matching filenames contribute only a count. The launcher skips links and directories and never opens or copies a progress file. Each Show 26 wrapper log gets a launcher status line after its process tree stops. Play diagnosis and the card and Prepare readers ignore these lines.

## Package setup

Package setup extracts into a uniquely named staging folder beneath the selected install's game directory. After the same folder verification used for an in-place install, it moves the verified base and optional update into the game directory, writes a record with mode "installed", and publishes the ready marker last. The previous installed copy is moved aside during publication and the launcher rolls it back if publication fails. The Home removal action applies only to an installed copy and keeps the original packages, profiles, logs and other launcher data.

Choosing a player-supplied unpacker is a trust decision. Before running it, the launcher shows the full path and asks for consent to run the executable with the player's permissions. Consent is remembered for that path and SHA-256, and only this launcher's own Setup writes it (Import from show23-pc never brings an approval over). A bundled program uses the release's trust and needs no separate consent; a program counts as bundled only when its SHA-256 is one the launcher records for the programs its package ships (`show23::shipped_unpackers`, none today), never because a file of the right name is in the folder. The job controls process lifetime, and the launcher validates the extraction result and checks for direct sibling writes. This is not a filesystem sandbox.

The supplied program takes precedence over a program in the unpacker folder. For portable releases, put unpacker/orbis-unpkg.exe or unpacker/ps4-pkg-tool.exe in the show-pc data directory beside the launcher executable. For installed mode, put it in %LOCALAPPDATA%/show-pc/unpacker. If both are there, the launcher tries orbis-unpkg.exe first. A program placed there by hand is offered by default, and Setup asks for consent before its first run as for any other.


## Play and the bundled runtime

Shows 20–24 and International Classic pass a validated profile `engine/speed-switch.txt` to the engine through `BB_TOGGLE_FILE` and report its current status in support logs.

The playable portable release ships the runtime under the launcher's portable data root. The launcher verifies the bundle, stages only manifest-listed runtime files into the chosen install, and activates the version through manifests/runtime.txt after verification. A verified active runtime takes precedence. Setup's data directory stays outside publication. Release discovery for runtime parts is separate from this bundled installation.

Setup and Play can stage the native runtime in a fresh install. Verify Files and Home status report a damaged runtime without changing it. Repair is a deliberate same-version replacement from the verified bundle. GUI and Windows command-line Play hold the same shared lease. Staging and Repair use the exclusive lease.

Play rechecks the active runtime. The embedded interpreter prepares and verifies the boot and content cache under `data/engine-cache/CUSA35521` from the recorded 1.00 base. The game uses `data/profiles/default/engine` for its settings and saves. If needed, the server generates the local CA. After the server opens both loopback listeners, Play starts the native engine from its component directory. The engine exiting, Stop, or confirmed launcher close ends the server job. The optional 1.21 update is used by the local server for card art.

In Show 23 and Show 24, when the engine declares `mod-overlay-v1` and enabled packs produce an overlay, Play gives the engine and the `olserver.py run` process the same absolute `BB_MODS_MANIFEST` path. Play pins that snapshot read-only until both process trees stop, then removes it. Pack changes take effect on the next Play. With an empty overlay, the variable is absent from the engine environment and empty in the server environment. A supporting server uses stock rosters in that case. Older servers ignore the variable.

Fresh setup records the initial server version in `manifests/server-state-version.txt`. It refuses an existing server state file. The launcher updater changes its own version folder independently of the selected runtime. Runtime activation holds the exclusive lease and Play activity lock, publishes the verified new slot and its predecessor record, and replaces `runtime.txt` last. Before that replacement, the preceding slot continues to work. Retrying can reuse matching inactive files.

Play raises the server floor before starting a newer server. Manual Play records it before handing off to the timed session. Runtime restoration, Play, card import and Repair enforce this floor. Runtime activation and restoration write only runtime files and manifests. Standalone server executables still need their own check of the state file's writer version.


A set-up game offers **Start over in Diamond Dynasty…** in the tile’s **⋯** menu when its installed runtime declares `start-over-v1`. Shows 20, 23 and 24 carry the capability in their installed server manifest. Show 26 reports it through `play26.py --capabilities`. The launcher holds the game’s activity lock while the server command sets progress files aside, limits the command to 30 seconds, and uses the validated reply and exit code to report the result. An unconfirmed result offers the progress folder and launcher logs.

## Discord presence

While a game runs, the launcher keeps one Discord Rich Presence activity: "Playing MLB The Show <20, 23, 24 or 26>", the elapsed time since Play, the launcher's square art for that game, the launcher logo (hover text "show-pc launcher") and two buttons, "Get the launcher" (the latest release page) and "Join the community" (a dedicated invite). Nothing is shown while no game runs. A game by another author ([outside games](outside-games.md)) shows the same, with its author in the picture's hover text ("MLB The Show 15, PC version by <author>"); the launcher sets it when it has started the program and clears it when that ended, and reads nothing from the program. The activity is driven by the existing Play start and end of each game (`src/launcher/commands/commands.cpp` for Show 20, 23 and 24, `show26_preview.cpp` for Show 26) through one background thread (`src/launcher/presence/presence.hpp`), which sends only on state changes and never blocks Play or the UI. The transport is Discord's local RPC pipe (`src/launcher/presence/discord_ipc.hpp`, a port of the same owner's XML2 Fix client): frames of opcode and length with JSON, a HANDSHAKE with the application id, then SET_ACTIVITY with the launcher's pid; every read and write has a timeout.

The application is "The Show PC"; its public id is in `presence::client_id`. The art keys are `show15`, `show16`, `show20`, `show23`, `show24`, `show26` and `launcher`. Discord not running, a busy or refused pipe, or a timeout: one line in the launcher's log, no activity, and no new attempt until the next Play. The setting **Settings > All games > Show what you're playing on Discord** is on unless saved as "false"; turning it off clears any activity at once. The first Play after the update shows a one-line notice with a dismiss control, remembered in `launcher-discord-presence-notice`.

During Show 26 online Play, the worker checks `run/presence.json` every three seconds while connected. It ignores files older than Play and keeps the current card on a failed or incomplete read. Three recognized combinations select a launcher translation for the main menu, Exhibition vs. CPU or Diamond Dynasty and use the reported mode start time. A missing file or unknown combination restores the game title and Play timer. The launcher sends only these fixed labels, the game name, start time, art keys and two URLs ([privacy](privacy.md)). A test instance never reaches the player's Discord pipes: in a fixture build it uses only the pipe base name in `LAUNCHER_FIXTURE_DISCORD_PIPE` (plus 0..9), and with no variable presence is off. `src/tests/presence_tests.cpp` checks the frames and JSON, the state machine and the pipe rules against a fake pipe server; `tools/dev/check_features.py` runs the same over the fixture game with a fake Discord pipe, and again with no pipe to show Play still works.

## Offline bundle preload

`show-pc.exe -preload-stable` is a hidden command-line mode used only by the bundle builder. Without a window it downloads, verifies and assembles the Latest stable runtime set of MLB The Show 20, 23, 24, 24 International Classic and 26, in that order (not 21 or 22), into the launcher's package cache (`packages/<game>-<version>` for 20, 23, 24 and International Classic and `packages/show26-sets/<version>` for Show 26), whatever update channel the launcher or a game is set to; it writes nothing into an install folder and never runs Set up. Each game's result is printed and also written to `data/logs/preload-stable.log`, and the process exits 0 only when all of them succeed.

## Import from show23-pc

The show23-pc launcher (0.2.x) and this one share the Show 23 install format, so an install set up by show23-pc is adopted where it is, by path ([import.cpp](../src/launcher/migration/import.cpp)). Saves, Diamond Dynasty progress, imported cards and the runtime records stay in the install; the import writes nothing there and repairs nothing.

**Source.** Every show23-pc data folder there is, in this order: the one `show-pc\user\migrate-from.txt` names (first line: the old data root, written by a show23-pc update that moves players over), the `show23-pc` folder beside this launcher's portable folder, `%LOCALAPPDATA%\show23-pc`. Each is checked as the import would check it from the old tree and its install alone (`check_source`: settings, install ready, runtime readable, not the 0.1 engine, layout, compatibility, server floor, every listed file there at its size; no SHA-256, so the page can ask often). Import without a chosen folder takes the first one that passes; when none does, the one that came closest. Settings > Import from show23-pc shows that folder and the install it names before Import, and what an import of it would refuse (Import stays off then). It also takes a folder the player picks: the old data root, or the folder that holds `show23-pc.exe` and `show23-pc\`. A test instance looks for the old launcher's test instance of the same name and never at the real `%LOCALAPPDATA%`; a fixture build can redirect it with `LAUNCHER_FIXTURE_LOCALAPPDATA`.

**Refusals, before anything is written.** The show23-pc launcher or its bootstrap is running (the `show23-pc-app` and `show23-pc` mutexes, with the test-instance suffix in a test instance); the folder has no readable `user\properties.json`; it is this launcher's own folder; it names no local `show23-install`; the install is not set up and ready (`inspect_game`); its active runtime does not read (`read_runtime`), is still the show23-pc 0.1 engine (the release or the engine manifest below 0.2.0, or an engine part that lists `shadPS4.exe` and not `bb-probe.exe`: `oldRuntime`, "open it in show23-pc and update it first"; not adopted), is in use, or does not verify as Verify Files checks it (`verify_play_runtime`, including the server-state floor); this launcher already uses another install that is set up, unless the player chooses to switch; Show 23 Setup, Play, card import, Verify Files or a runtime change is running. A refusal about the folder or its install names both and offers Choose folder in place, in Settings and on the Home card.

**Copied.** From the old `user\properties.json`, read only, a list by name, each when this launcher knows the value: `show23-install`, `show23-player-name`, `show23-resolution`, `show23-fullscreen`, `show23-cards-offered`, `launcher-language`, `launcher-offline-mode`. The update channel from the old `versions\channel.txt` (`show23-pc channel 1`), or the old `launcher-update-channel` key when that record is missing (a non-portable data root), applied as the Settings channel choice. Not copied: `show23-unpacker` and `show23-unpacker-consent` (they choose and approve a program to run; an old tree is not trusted to say what runs here), the old `unpacker\` folder, the `release-cache-*` keys, the shortcut flags, the window placement, any other key. `show23-install` is written last.

**Finished.** `user\migrated.txt` (`show-pc migrated 1`, then `time`, `source`, `install`, `runtime`, one `key` line per copied key, `channel`) is written when something was copied or the file is missing. A second import of the same tree finds every value the same and writes nothing. The request in `migrate-from.txt` runs once on its own at the first start without `migrated.txt`; it waits up to 60 seconds for the show23-pc launcher to close, and Home shows the result, with Try again after a refusal. `-selftest migration <folder> [<report.json>]` runs the same checks and prints the plan without writing.

**While show23-pc runs.** Show 23 Play, Setup, card import, Remove game copy and runtime changes (Repair, Update engine and server, Restore previous engine and server) are refused and Home says why. The shared install locks (the activity and setup mutexes and `runtime.lock`) are unchanged.

**Rollback.** Close this launcher and start `show23-pc.exe`: both use the same install. Once this launcher activates a newer engine and server and that server has written progress, the raised `server-state-version.txt` floor makes the older show23-pc runtime refuse the install; before that, Restore previous engine and server brings the old one back. The Settings text and the Home card say this.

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
| `versus <n>` | `bb-probe.exe --show23-capabilities` (`versus 1` or higher), asked only after the executable matched its manifest and started in the launcher's `data\engine-probe` folder, because the engine makes a `user` folder in its working directory and the install must stay as it is; `0` without the capability |

The `get-match-data` command reads the parts on a worker inside a shared runtime lease and the Home page's Match data view shows the digest, each part and its source. `show-pc.exe -selftest fingerprint <install> [<report.json>]` prints the same reading as JSON and exits 0 when every part was read. A part that cannot be read (`setup`, `runtime`, `runtimeInUse`, `packs`, `cards`) gives no digest.

## Friend match

The friend match is a developer and test tool: players are meant to start matches from the game's menus later. With **Settings > Advanced > Developer: head-to-head test page** on (property `launcher-developer-versus`, off by default, always on in a test instance), a tile whose descriptor has `versus` and whose engine answers `versus 1` shows **Head-to-head** ([friend_match.cpp](../src/launcher/pvp/friend_match.cpp), page `versus-view.js`). One player hosts, the other joins with the host's full match code; both launchers then start Play with the engine's head-to-head option.

**Match code.** `S23-<a.b.c.d>[:<port>]-<8 hex>-<32 hex>` ([match_code.cpp](../src/launcher/pvp/match_code.cpp)) carries the game prefix, IPv4 address, optional port, match-data fingerprint prefix and a random 128-bit invitation. The host page lists one code per usable address. A new hosting session rotates the invitation. Share the code privately with the player you intend to invite.

**Lobby.** A TCP conversation on the same port number as the game's UDP port (3450 by default). Protocol 2 uses UTF-8 JSON lines ([lobby.hpp](../src/launcher/pvp/lobby.hpp)).

| Direction | Message |
| --- | --- |
| host → joiner | `challenge` contains a fresh nonce for this connection. |
| joiner → host | `hello` contains the joiner's identity, match-data parts, nonce and invitation proof. |
| host → joiner | `accept` contains the host's identity and invitation proof, or `refuse` gives a reason and the first differing part when applicable. |
| host → joiner | `start` follows the host's engine launch on the approved connection. |
| joiner → host | `leave` releases the connection. |

HMAC-SHA-256 proofs bind each greeting, its role and the two nonces to the invitation. Each side verifies the proof, title and full match-data digest before it accepts the other. The host also checks the joiner's digest against its canonical list of parts. The transport carries lobby labels and match data in plaintext.

The lobby allows one peer at a time, 16 KiB per line, 20 KiB pending input and one 4 KiB read per poll. The handshake has a 10-second deadline. An accepted player has 60 seconds for host approval, which identifies the exact displayed connection. Losing that connection during launch stops the corresponding Play run.


**Start.** The host presses **Start match** after a player joined. Both launchers start Play with

- host: `--show23-versus host:<joiner address>` (the address the lobby connection came from), `--show23-versus-port <n>` when the port is not 3450;
- joiner: `--show23-versus join:<host address>[:<port>]`;
- both: `--show23-versus-result <install>\data\logs\pvp-<time>.json`.

Inside the Play lease the fingerprint is read again; if it no longer matches what the lobby compared, Play is not started (`versusChanged`) and the other player hears `changed`. The joiner starts when it hears `start`. The page follows the result file (connected, end reason) and shows the end in player words: the game finished, the opponent quit, you quit, the connection was lost, the game was closed, or no result.

**Refusals before the lobby.** Play, card import, Set up, Verify Files or a runtime change active; the game not set up or its runtime not ready; no `versus` capability; the match data unreadable; the UDP port in use (from the UDP table, nothing is bound to check it); the TCP port in use; the show23-pc launcher running (its named mutexes).

**Tests.** A test instance never listens or connects beyond loopback: its own address is 127.0.0.1, or in a fixture build the loopback address in `LAUNCHER_FIXTURE_VERSUS_ADDRESS`, which is also passed to the engine as `BB_SHOW23_BIND`. Loopback peers are allowed there; only the instance's own address counts as "this PC". `tools/dev/check_features.py` runs two such instances (host 127.0.0.2, joiner 127.0.0.3) with the stand-in engine, which writes a result file and ends with the reason written to `LAUNCHER_FIXTURE_ENGINE_FINISH`.
