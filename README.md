# show-pc launcher

A Windows launcher for PC ports of MLB The Show games. Each game has its own tile. This release has **MLB The Show 23** (PS4, `CUSA35521`), **MLB The Show 24** (PS4, `CUSA43942`) and **MLB The Show 26** (PS5, `PPSA30630`). The launcher sets each game up from your own game files and starts a native game engine and local Diamond Dynasty server. The Cards panel can import special cards from the publisher's public website with a compatible local server. The launcher never downloads or distributes game files.

- The **MLB The Show 23** tile includes Setup, Play, Diamond Dynasty against the local server and optional special-card import. Its engine and server come with the launcher.
- The **MLB The Show 24** tile includes Setup and Play with Diamond Dynasty against the local server. Its engine and server are not in the launcher download: the launcher downloads them from the [show24-pc releases](https://github.com/ChronoRixun/show24-pc/releases) when you ask it to ([MLB The Show 24](#mlb-the-show-24)).
- The **MLB The Show 26** tile downloads its package during setup and uses your own PS5 game files. See [MLB The Show 26](#mlb-the-show-26).

Read [Known limits](#known-limits) before you start. For help and news, join [The Show PC Community on Discord](https://discord.gg/uJ729Q9TYJ).

**Already using show23-pc?** Close it, then use **Settings > Advanced > Import from show23-pc**. The launcher copies your show23-pc settings (not the unpacker program or your approval of it: choose it again in Setup, and the launcher asks before running it) and uses your existing MLB The Show 23 install where it is: nothing in the install moves, so saves and Diamond Dynasty progress stay as they are. To go back, close this launcher and start `show23-pc.exe`; that works until this launcher installs a newer engine and server and you play with them. Do not run both launchers at the same time: while show23-pc is open, Play, Set up and engine and server changes wait.

## For players

### What you need

- Windows 10 or 11, 64-bit.
- A graphics card with Vulkan support and current drivers.
- For MLB The Show 23: your own, legally obtained copy for PS4 (`CUSA35521`), version 1.00, either as an unpacked folder or as a package file. The 1.21 update is optional; if you have it, most special-card pictures come from it.
- For MLB The Show 24: your own, legally obtained copy for PS4 (`CUSA43942`), version 1.00, as an unpacked folder ([MLB The Show 24](#mlb-the-show-24)).
- For MLB The Show 26: your own PS5 app0 folder (`PPSA30630`, version `01.018.000`).
- If you set up from a Show 23 package file: an unpacker program of your own (`orbis-unpkg.exe` or `ps4-pkg-tool.exe`) and about 60 GB of free disk space for the unpacked copy. An unpacked folder is used where it is and is not copied.

### Download and set up

1. Download the latest `*-win64-native-portable.zip` from the [Releases page](https://github.com/ChronoRixun/show-pc-launcher/releases) and extract the whole zip to a folder of your choice. Keep `show-pc.exe` and the `show-pc` folder next to each other.
2. Run `show-pc.exe`, choose the **MLB The Show 23** tile and choose **Set up**.
3. Choose your base game: an unpacked 1.00 folder, or a package file together with your unpacker. You can add the 1.21 update the same way (folder with folder, package with package). The first time you use an unpacker, the launcher shows its full path and asks before running it.
4. Pick a fresh install folder. The launcher checks the game files, records where they are and copies the bundled game engine and server into the install. It never writes inside an unpacked game folder.

**Verify Files** checks the game folders and the installed runtime when Play is stopped. On a configured tile, open **⋯ > Set up again** to change the setup. **Remove game copy** appears in that menu for copies the launcher created. **Manage updates** in the tile's version strip opens **Settings > Updates**.

### Downloading on a slow connection

In **Settings > Updates**, check for updates, then open **Release page** on the launcher or game update you want. Show 26 setup also lists the exact release files during the download step and if setup stops.

Save the ZIP files with your browser or download manager. Back in the launcher, choose **Use a downloaded file…** and select the ZIPs. For multipart releases, you can select several files at once or add the parts one at a time. The launcher checks the file size and SHA-256 before copying each ZIP into its cache, then continues once all required parts are available. You can also use **Download** to fetch the remaining parts. Keep the ZIPs intact and leave enough free space for the copies and extracted files.

### Play

Press **Play**. The first launch prepares game files and can take a few minutes. The game creates fresh saves and shows its first-launch tutorial. **Stop** cancels preparation or Play. When you close the game, the local server stops too.

Set the local player name, **Fullscreen**, and **Resolution** in **Settings > Game**. Start the player name with a letter (A–Z) and use 3 to 16 letters, digits, hyphens or underscores in total. When adjusting a saved or imported name, the launcher removes characters before the first letter and replaces spaces with underscores. If the resulting name is invalid, it uses the Windows account suggestion or **Player**. Home and Settings show the change until you save a name. Resolution defaults to **1080p (1920x1080)**. Choose **720p (1280x720)** for a smaller window. Fullscreen uses the desktop dimensions.

To remap controller buttons in Show 20, 23 or 24, edit `data\profiles\default\engine\input.ini` in the game's install folder. If the file is empty, Play restores the engine's default.

Play always starts version 1.00 of the game, also when the 1.21 update is set up. The update is used for card pictures; this release has no way to play 1.21 itself.

Diamond Dynasty uses the local server account. You start with a 26-player squad of Common cards from the game's own roster and 5,000 Stubs. Packs, exchanges, Programs (including Team Affinity), Showdown, Mini Seasons and Conquest all work against the local server. The Community Market and buying Stubs are switched off.

**Head-to-head beta.** Both players switch to the **Beta** channel in **Settings > Updates** and install the MLB The Show 23 engine and server from `set-v0.3.0-beta.7`. Choose **Play** and find a match from the game's own menus. Matches go through a relay, with no ports to open. Testing so far used PCs on the same home network; play between different networks is still being confirmed. [MLB The Show 23 head-to-head beta release](https://github.com/ChronoRixun/show23-pc/releases/tag/set-v0.3.0-beta.7)

### Mods

1. Set up MLB The Show 23 or 24 and install a runtime with mod support.
2. Close the game, open its **Mods** page, then choose **Add ZIP** or **Add folder**.
3. Turn packs on or off with their switches. Use the arrows to set the order.
   Packs lower in the list win when they replace the same path. Press **Play** to apply changes.

Each game keeps its packs in its own `data/mods` folder. Packs overlay game files at
read time. Your unpacked game files stay intact and **Verify Files** still checks them.
Share only your own work or files you have permission to distribute. **Never include
the game's files in a shared pack.** Use redirects to reuse uniforms and other content
from each player's own copy. See [pack format and examples](docs/mods.md).


### MLB The Show 24

The MLB The Show 24 tile works like the MLB The Show 23 one, with these differences:

- **Set up** takes your unpacked 1.00 base folder, and optionally the unpacked 1.21 update folder. Package files are not offered for this game yet. The folders are used where they are and are not copied.
- **Engine and server:** the launcher download does not carry them. After Set up, open **Settings > Updates**, press **Check for updates** and then **Download** in the MLB The Show 24 row (about 41 MB). The launcher fetches them from the [show24-pc releases](https://github.com/ChronoRixun/show24-pc/releases) (`set-v<version>`) and checks every file; the next Play installs them in the game's install folder. Until the download, Home says that the engine and server are not downloaded yet and Play stays off. Later versions arrive the same way.
- **Play** starts version 1.00, also when the 1.21 update is set up. The first start prepares the game and compiles shaders, so it takes a couple of minutes to reach the title screen and the first menus stutter for a while. A new profile first goes through the game's own first-start questions.
- **Diamond Dynasty** runs against its own local server on `127.0.0.24` and includes packs, Conquest, Mini Seasons, Programs, Team Affinity, Showdown and Moments.
- **Cards** offers **Download special cards** and **Unlock all cards** with Show 24 server part 0.1.1 or newer. Install the engine and server update to enable both controls. The download imports the catalogue and missing pictures from `mlb24.theshow.com` and is disabled in Offline mode. Stop Play before changing the unlock switch. It applies on the next Play, and turning it off restores your regular lineup.
- Each tile has its own install folder, progress and **Verify Files**. Starting one game leaves the other tile as it was.

#### Show 24 online play (beta)

With an MLB The Show 24 engine and server release that supports online play, the game page shows an **Online play** panel. Turn on **Play online** to play the Diamond Dynasty friend challenge, Online Rated and DD Casual against other players from the game's own menus. With MLB The Show 24 `set-v0.1.8-beta.1` or newer (which needs launcher 1.8.0), the same switch also turns on Ranked Seasons, Events and Battle Royale; pick the mode in the game's Diamond Dynasty menus. The switch is off by default and applies at the next **Play**. It cannot be changed while the game runs.

- **Online name:** other players see this name. It is the same player name as in **Settings > Game** and follows the same rules. Play asks for a name if none is saved.
- **Same files:** both players need the same engine and server release and the same game version. Roster mods must match too, otherwise the players never see each other.
- **Pairing:** the local server pairs players through the project's own pairing service at `showpc.aethyrion.org`. No ports need to be opened.
- **Offline:** in Offline mode or without a network, Play starts the game without online play and keeps the switch as it is.
- If the local server cannot set up online play, Play stops before the game starts and names the reason. Turn off **Play online** to play offline.
- When a supported local server marks an online game as abandoned, the launcher shows a notice beside **Stop**. Press **Stop** to leave the game. The server records no result for that match.
- When the game closes or you press **Stop**, the launcher asks the local server to finish. It waits up to 75 seconds, so a result from an online game is recorded first. If that takes more than a second, Home shows **Saving your match result…** and Play stays unavailable until it ends. If the server does not finish in time, the launcher stops it and says so.
- Closing the launcher during that wait keeps its window open with the same status. It closes by itself when the server has finished. Closing again asks whether to close at once, which may lose the result.

### MLB The Show 26

Choose **Set up**, select your PS5 app0 folder, and choose **Continue**. The launcher downloads, verifies and prepares the package in its data folder. In offline mode, setup can use a package already prepared for setup by the launcher. You can also open **Use a package folder you already have** and choose an extracted package you trust.

Under **Settings > Updates**, the Show 26 row shows the installed package and lets you choose Stable, Beta, or follow the launcher. With Show 26 package 0.1.7 and launcher 1.4.0, download the missing parts, then choose **Update**. Saves and imported cards stay in the same install. Start the game to confirm the update and use **Restore previous** if you need the earlier version. Full-ZIP releases still use **Set up again**. [Show 26 setup and package details](docs/show26.md)

**Slow on the field?** If field play on a 6 GB GPU is much slower than the menus, choose **1080p** under **Settings > Game > MLB The Show 26 render size**. Compare a second game at the same stadium after the shader cache has warmed. The cap saved about 0.7 GiB of peak dedicated video memory in one RTX 5070 Diamond Dynasty test. A stable frame rate on the GTX 1660 Ti still needs direct testing. Package 0.1.9 adds experimental 900p and 720p options. If field play remains slow, include dedicated and shared GPU memory on the field in your report.

**Automatic render size and Lighter shadows.** If you have never chosen an MLB The Show 26 render size, the launcher chooses one once for your graphics card, at the first Play or Settings visit after the package offers sizes: 900p with up to 7 GB of dedicated video memory, 1080p with up to 9 GB, and Full above that. It never picks a size the package marks experimental and takes the nearest other size instead, so today's packages get 1080p on cards with up to 9 GB. It saves the size as if you had chosen it and says so once under the render size; on cards with up to 7 GB that line also suggests 720p for smoother play. A size you choose yourself is never changed, and if no card is detected the default stays Full. Packages that support it add **Lighter shadows (saves video memory)** with **Auto**, **On** and **Off**: smaller shadow maps use about 200 MB less video memory and make shadows near objects slightly softer. Auto turns it on for cards with up to 7 GB and off for larger cards or when no card is detected, and Settings shows what Auto chose. The launcher picks the card as the game does: the one whose name contains `ANYPS5_GPU` when that variable is set, otherwise the one with the most dedicated video memory.

**Play** starts the local server for Diamond Dynasty. **Play offline** starts without the local server. Show 26 package 0.1.6 or newer uses the player name from **Settings > Game**.

The **Cards** panel offers **Download special cards** for the prepared run. Turn off launcher **Offline mode** in **Settings > Launcher** to use the download.

The Cards panel shows page and picture progress when the package reports those totals. Older Show 26 packages show the number of pictures saved during the download and the elapsed time.

### Download special cards (optional, MLB The Show 23)

Without an import you have the Live roster cards from your game files, with player photos where the game has them. **Download special cards** in the Cards panel on the MLB The Show 23 tile (also offered after setup) adds the special cards:

- Your own PC downloads the card list, and only the pictures your game files lack, from the publisher's public website (`mlb23.theshow.com`). With the 1.21 update that usually takes a few minutes. Without it most pictures must be downloaded, so the first import can take about an hour; the Cards panel shows how many pictures are left and about how long. Later imports fetch only what is new.
- It adds about 1,775 special cards with their designed art, mostly taken from your own 1.21 update files, and 40 event packs (Chase Packs, Diamond Duos and the Lou Gehrig Day pack).
- About 211 special cards are left out because they could not be matched to a player in the game's roster.
- Stop the game first, and turn off Offline mode. You can cancel; finished pages are kept and the next run continues. Use **Download special cards** again to refresh the import.

The import is optional and runs only when you press the button. It uses a website run by the publisher, so please be aware of that site's terms before you use it. Nothing is sent to this project.

The Show 23 **Cards** panel also has **Unlock all cards**. With a Show 23 profile, the switch makes the full local catalogue available on the next Play. Turning it off restores your regular lineup. Earned cards and progress stay yours.

### Head-to-head test page (developers)

This developer-only page starts a direct MLB The Show 23 exhibition between two PCs for testing, including on a LAN. Players looking for a beta match use the game's own menus as described above. Turn on **Settings > Advanced > Developer: head-to-head test page**. When the installed game engine can play head-to-head, the MLB The Show 23 tile then shows **Head-to-head**. One player chooses **Host** and shares one of the match codes the page lists with their friend. The friend pastes the full code under **Join**. Each new hosting session has a new code. The launchers compare their **Match data**, which includes the game version, engine, server, enabled mods, imported special cards and gameplay settings. They must match on both PCs. When the friend has joined, the host presses **Start match** and both games start.

- The game does not share the team choice: both players pick the same two teams in Exhibition, the host on HOME and the joiner on AWAY.
- On the same network or a VPN (Tailscale, ZeroTier and similar), the host allows incoming UDP and TCP on port 3450 on private networks for the game engine and the launcher. Over the internet without a VPN the host forwards UDP and TCP 3450 in the router; a host behind carrier-grade NAT cannot host. Never forward 10000 or 10080.
- Stop the game from Home as usual. The page then shows how the match ended.

### Windows command-line play

The portable release includes `manual/README.txt`. From the extracted folder, run `manual\setup.cmd <install> <base> [update]` with unpacked game folders, then `manual\play.cmd <install> [--fullscreen]`. The launcher window is optional. You can select the same native install later in the launcher.

### Where your files are

Inside each game's install folder:

| What | Where |
|---|---|
| Game saves and settings | `data\profiles\default\engine\` |
| Diamond Dynasty progress (cards, Stubs, modes), this install's certificates | `data\profiles\default\server\` |
| Imported special cards | `data\import-cache\` |
| Preparation, engine, server and card-import logs | `data\logs\` |

Back up `data\profiles` together with the install's `manifests` folder to keep your progress and runtime records. Next to `show-pc.exe`, the launcher keeps its settings and embedded browser logs under `show-pc\user\`. **Support → Open logs folder** opens `show-pc\data\logs\`, which contains the launcher log.

### Known limits

- Frame rate: menus run smoothly, but games have small stutters and do not hold a steady 60 frames a second.
- A full CPU game has not yet been played from start to finish in the release build.
- About 211 MLB The Show 23 special cards are left out of the import because they could not be matched to a roster player.
- MLB The Show 24: no Marketplace listings or Storylines. Head-to-head is in beta (see Show 24 online play). Play runs 1.00 and Set up takes unpacked folders.
- The game engines target 64-bit Windows. Trophy tracking is off in this release.
- You need your own legally obtained copy of each game. Nothing here contains game files or card art.

### Reporting problems

In the launcher, choose **Community** in the sidebar or **Open Discord** on the **Support** page to visit The Show PC Community.

Open an issue on [GitHub](https://github.com/ChronoRixun/show-pc-launcher/issues), or ask on [Discord](https://discord.gg/uJ729Q9TYJ) for quick help. In an issue, say what you did and what happened, paste the text from **Support → Copy diagnostics** (read it first) and attach the newest logs from `data\logs\` in your install. For version selection and startup issues, also attach `show-pc\versions\bootstrap.log` from the portable launcher folder. Please never post game files, keys, accounts or links to them.

## For builders

### Build from source

Use Windows x64, Visual Studio 2022 or its Build Tools with the Desktop development with C++ workload, Windows SDK and C++ ATL, Premake 5 with Visual Studio 2022 support, and PowerShell. Put `premake5.exe` on PATH or set `LAUNCHER_PREMAKE` to its full path. The generator obtains pinned dependency sources and the Chromium Embedded Framework (CEF) runtime, approximately 260 MB. A plain source archive without git history also builds.

~~~bat
generate.bat
msbuild build\show-pc.sln /m /p:Configuration=Release /p:Platform=x64
build\bin\x64\Release\show-pc-tests.exe
node src\tests\ui\run.js
~~~

Every build lists the MLB The Show 24 tile. `generate.bat --hide-show24-tile` (Premake option `--hide-show24-tile`, define `LAUNCHER_HIDE_SHOW24_TILE`) makes a build that lists it only in test instances; releases are built without it ([design.md](docs/design.md#show-24-tile)). The Show 24 engine and server are not packaged with the launcher; they are published as `set-v<version>` releases of ChronoRixun/show24-pc ([game-channel.md](docs/game-channel.md#show-24)).

Rehearsal builds only: `generate.bat --test-hooks` with `LAUNCHER_BUILD_TEST_HOOKS=1` (define `LAUNCHER_BUILD_TEST_HOOKS`) adds `--test-env <file>` for a launcher started as `-portable -test-instance <name>`. The file holds UTF-8 lines `NAME=VALUE`, at most 4 KiB, and may set only the engine variables `BB_PAD_FILE`, `BB_AUDIO`, `BB_IME_TEXT`, `BB_FULLSCREEN`, `BB_WINDOW_SIZE`, `BB_VBLANK_HZ`, `BB_LOG_BUFFER`, `BB_FRAME_DUMP_TRIGGER` and `BB_DUMP_DIR`, plus one server variable, `SHOW24_PVP_INNINGS` (a whole number from 1 to 9). The server variable reaches the local server only with Show 24 online play. Anything else stops the launcher at start with the reason, and the log lists only the names. `package-release.ps1` and the packager refuse such a build. Other builds compile none of it.

Every build also lists the MLB The Show 20 tile. Use `generate.bat --hide-show20-tile` to list it only in test instances. Set up uses an unpacked PS4 game folder, with version 1.00 used for Play. A local Show 20 runtime set can be staged in the [package cache](docs/game-channel.md#show-20).

The build produces the real launcher at `build\bin\x64\Release\show-pc.exe` and the bootstrap at `build\bin\x64\Release\show-pc-bootstrap.exe`. For an offline runtime staging check, use `tools\stage-runtime.ps1` with the same local inputs as the packager. For a launcher test, extract the portable ZIP and use Setup. In a release ZIP, browser files are kept with their version and the Settings data location control moves user settings only.

For source setup, `generate.bat` fetches the five repositories listed in `.gitmodules` from GitHub when initialized as submodules. In a plain source directory it fetches the pinned source archives from `https://codeload.github.com/<owner>/<repo>/zip/<commit>`. CEF is fetched from `https://cef-builds.spotifycdn.com/<cef-build>.tar.bz2`. These are developer build-time contacts.

### Tile art

The game cards and sidebar thumbs in `src/launcher-ui/assets/img` are original artwork drawn by `art/tiles/build.py` from shapes, gradients and noise filters, with the numbers set in Oswald. Each game keeps the same layout in the colours of its year. To change them, edit the script and run `python art/tiles/build.py`; it writes the SVG sources next to itself and the PNG files the launcher loads, and needs Chrome or Edge and Pillow.

### Package the playable release

Set `LAUNCHER_PACKAGE_VERSION` from `tools/release-version.txt` before building Release x64. After the build, supply the engine package and staged Windows server. If the matching manual script or server licence is outside the server folder, pass its path explicitly.

```powershell
$env:LAUNCHER_PACKAGE_VERSION = (Get-Content -Raw tools/release-version.txt).Trim()
msbuild build/show-pc.sln /m /p:Configuration=Release /p:Platform=x64
.\tools\package-release.ps1 -RuntimeVersion 0.2.9 -EnginePackage $engine -ServerFolder $server -ManualMode $manual -ServerLicense $serverLicense
```

The bundled Show 23 runtime is labelled with its own version, which you give with `-RuntimeVersion` (it continues the show23-pc numbering, for example 0.2.9) and which is never taken from the launcher version. To publish a runtime set for the game's update channel, see [Game runtime channel](docs/game-channel.md).

The engine folder supplies `MANIFEST.tsv`, the executable, DLLs, defaults and preparation scripts. The server folder supplies the Python program, its replies and tables, embedded Python, and optional local Pillow files. The packager reads local files and creates the portable archive, `launcher.json` and `SHA256SUMS.txt`. `package-portable.ps1` accepts the same inputs. To stage a runtime without an archive, use `stage-runtime.ps1` with those inputs, the runtime `-Version` and a fresh `-OutDir`.

Before publishing, fill in the corresponding-source link in `tools/engine-source.txt`. Provide the bundled libraries' required licence texts and notices under `LICENSES/` in the engine input and list them in its manifest. For later releases, use `-MinLauncher` to name the oldest compatible native launcher when offering an in-app update.

### Update channels

Stable selects final native releases and Beta includes native pre-releases. The launcher download carries a game engine, local server and profile for MLB The Show 23; MLB The Show 24's come only from its own releases. Newer ones have their own releases: the launcher looks for them at start-up (at most once every three hours) and when you press **Play**, **Host** or **Join**, each game page has a **Check for updates** button, and **Check for updates** in **Settings > Updates** also looks for them; and **Download** fetches them (by default on the launcher's channel; each game can choose Stable or Beta). Then stop Play and choose **Update engine and server** on Home or in **Settings > Updates**. Activation keeps your game install, saves, settings, and Diamond Dynasty progress. **Verify Files** checks the selected slot.

**Restore previous engine and server** on the game's row in **Settings > Updates** is available while the retained version is compatible with your progress. Starting a newer local server can close that rollback window. **Repair runtime** restores damaged files from a matching bundle. See [Release manifests](docs/release-manifest.md).

## Privacy

The launcher does not send game paths, game files, saves, content packs or diagnostics. Diagnostics are displayed locally and can be copied to the clipboard.

| Address | When |
| --- | --- |
| `https://api.github.com/repos/ChronoRixun/show-pc-launcher/releases/latest` on Stable, or `https://api.github.com/repos/ChronoRixun/show-pc-launcher/releases?per_page=30` on Beta | Startup for tagged release builds, a channel change, or a player-requested update check |
| `https://showpc.aethyrion.org/releases/v1/<repository>.json` and `<repository>.json.sig` | Before each of the GitHub release checks listed here: the [signed release index](docs/release-index.md) of the launcher, MLB The Show 20, 23, 24 and 26 repositories. Nothing is sent but the request. When it can't be used, the launcher asks `api.github.com` as listed |
| `https://github.com/ChronoRixun/show-pc-launcher/releases/download/<tag>/<asset>` | After the player approves an update. Assets are `launcher.json`, `SHA256SUMS.txt` and `show-pc-<version>-win64-native-portable.zip` |
| `https://api.github.com/repos/ChronoRixun/show23-pc/releases?per_page=30` | When the player chooses Check for updates: the MLB The Show 23 engine and server releases (`set-v<version>`) |
| `https://github.com/ChronoRixun/show23-pc/releases/download/set-v<version>/<asset>` | `set.json` after that check; the engine, server and profile ZIPs only after the player chooses Download |
| `https://api.github.com/repos/ChronoRixun/show24-pc/releases?per_page=30` | When the player chooses Check for updates: the MLB The Show 24 engine and server releases (`set-v<version>`) |
| `https://github.com/ChronoRixun/show24-pc/releases/download/set-v<version>/<asset>` | `set.json` after that check; the engine, server and profile ZIPs only after the player chooses Download |
| `https://release-assets.githubusercontent.com/…` and `https://objects.githubusercontent.com/…` | When GitHub redirects a release asset download |
| `https://github.com/ChronoRixun/show-pc-launcher/releases/tag/v<version>` | Opens the offered version's release page in the default browser when requested from the updater |
| `https://mlb23.theshow.com/apis/items.json?type=mlb_card&page=<n>` and the picture addresses that list names | Only when the player chooses Download special cards. The bundled server makes these requests, at least 750 ms apart, with a generic user agent and nothing about the player |

Release ZIPs of 32 MiB or larger use four parallel connections by default when the server supports byte ranges. Set `SHOW_PC_DOWNLOAD_CONNECTIONS` to a value from 1 to 8 before starting the launcher to change that. Smaller ZIPs and servers without range support use one connection. Interrupted downloads can continue when the server supports ranges and reports the same strong ETag and file size. The launcher checks each ZIP against its release SHA-256 before use and sets no bandwidth cap on release downloads.

On the developer test page, head-to-head uses a direct connection to the other player's PC at the address the joiner typed or pasted and on the chosen port (3450 by default). The launchers exchange the match data parts (versions, hashes and counts, no paths), the player name and the launcher version. The game engines then talk to each other directly.

The public head-to-head beta pairs players and relays match data through `showpc.aethyrion.org`, with no ports to open on either player's PC.

With **Play online** on, the MLB The Show 24 local server contacts the same pairing service at `showpc.aethyrion.org:10030`. It checks the service's certificate against a fixed fingerprint. It sends the online name, a player ID made for that service, and the match data needed to pair players and record results. During online Play, the launcher checks abandoned-match status over loopback with the local server. With the switch off, the local server does not contact the pairing service.

The embedded interface uses `http://show-pc.invalid/` internally. CEF serves that origin from local files and native commands. The default browser and Windows handle their own networking, including certificate validation. Play starts the game's local server on this PC (MLB The Show 23 on 127.0.0.1, MLB The Show 24 on 127.0.0.24) and the game talks only to it. Use `-offline` at startup or enable **Offline mode** in Settings and restart to disable the launcher's release contacts and the card import.

## Legal

This is an unofficial fan project. It is not affiliated with or endorsed by Sony Interactive Entertainment, San Diego Studio, Major League Baseball or the MLB Players Association. *MLB The Show* and related names are trademarks of their owners and are used only to identify what the software works with. You need your own legally obtained copy of the game; this project redistributes no game files and no card art. The launcher's tile art is original and uses no official artwork or logos.

## Credits

- [mlb_pc](https://github.com/victorgbd/mlb_pc) by victorgbd and its contributors is the basis of the native game engines. The bundled MLB The Show 23 engine is built from its source with the changes for that game, in the [`engine/` folder of ChronoRixun/show23-pc](https://github.com/ChronoRixun/show23-pc/tree/main/engine); see `LICENSES/engine/SOURCE.txt` in the portable version folder for the exact commit. The MLB The Show 24 engine is built from [ChronoRixun/show24-pc](https://github.com/ChronoRixun/show24-pc) (branch `show24-local`); its download carries its own `SOURCE.txt`, licence and notices.
- This launcher is adapted from [Ultimate Legends](https://github.com/ChronoRixun/ultimate-legends), which descends from the [CB Servers Launcher](https://github.com/CBServers/cb-launcher) and the [XLabs Launcher](https://github.com/XLabsProject/launcher).
- [showdd.io](https://www.showdd.io/), a community card database, was a reference during research for which cards past Chase Packs and Diamond Duos featured. The software does not use it.

### Bundled software

The version folder contains the launcher and MLB The Show 23 engine notices under `LICENSES`. Python and Pillow carry their own notices with the server files. The MLB The Show 24 engine and server are not in the launcher download; their notices come with them.

| Component | Licence | Notice path |
| --- | --- | --- |
| This launcher | GPL-3.0 | `launcher-GPL-3.0.txt` |
| show23-pc server (Show 23 local server) | MIT | `server.txt` |
| Native game engine and preparation scripts | GPL-2.0 | `engine/GPL-2.0.txt`, `engine/SOURCE.txt` |
| Engine dependencies, including FFmpeg (LGPL-2.1-or-later build) | Per library | `engine/DEPENDENCIES.tsv` and bundled notices |
| [Chromium Embedded Framework](https://bitbucket.org/chromiumembedded/cef) 113 with Chromium | BSD-3-Clause; Chromium's components under their own licences | `browser.txt` |
| [libcurl](https://curl.se/) | curl licence | `curl.txt` |
| [RapidJSON](https://github.com/Tencent/rapidjson) | MIT | `rapidjson.txt` |
| [miniz](https://github.com/richgel999/miniz) | MIT | `miniz.txt` |
| [LibTomCrypt](https://github.com/libtom/libtomcrypt) and [LibTomMath](https://github.com/libtom/libtommath) | The LibTom license (public domain) | `libtomcrypt.txt`, `libtommath.txt` |
| [Python](https://www.python.org/) 3.14.7 embeddable | PSF License 2.0, with the notices for its Windows build | `runtime/<version>/server/python/LICENSE.txt` |
| [Pillow](https://python-pillow.org/) 13.0.0 | MIT-CMU, with the notices for the image libraries it bundles | `runtime/<version>/server/vendor/pillow-*.dist-info/licenses/` |
| [Oswald](https://github.com/googlefonts/OswaldFont) font | SIL Open Font License 1.1 | `OFL.txt` |

## Licence

The launcher is licensed under the [GNU General Public License v3.0](LICENSE). The interface bundles Oswald under the [SIL Open Font License 1.1](src/launcher-ui/assets/fonts/OFL.txt). The game engine and the server are separate programs under their own licences.
