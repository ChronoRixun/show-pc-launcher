# Player guide

This guide has the details behind the short [README](../README.md): what each game needs, how setup and play work, saves, updates, online play and troubleshooting.

## The games at a glance

The launcher lists games by year and opens on the last game you selected or played. If that game is no longer listed or you haven't selected one yet, it opens on the first game you've set up, or on MLB The Show 23 if none are set up.

- The **MLB The Show 20** tile uses its own engine and server set and install folder. **Manage updates** on its page shows the updates ([MLB The Show 20](#mlb-the-show-20)).
- **MLB The Show 21** and **MLB The Show 22** offer offline Exhibition on **Stable**. For solo Diamond Dynasty, update the launcher to the latest beta and [choose Beta for the game](#updates). On Stable, press **OK** if the main menu shows a network error.
- The **MLB The Show 23** tile includes Setup, Play, Diamond Dynasty against the local server and optional special-card import. Its engine and server come with the launcher.
- The **MLB The Show 24** tile includes Setup and Play with Diamond Dynasty against the local server. Its engine and server are not in the launcher download: the launcher downloads them from the [show24-pc releases](https://github.com/ChronoRixun/show24-pc/releases) when you ask it to ([MLB The Show 24](#mlb-the-show-24)).
- **International Classic** uses your Show 24 base folder. It has its own **Mods** page. Beta adds a tournament against the computer.
- The **MLB The Show 26** tile downloads its package during setup and uses your own PS5 game files. See [MLB The Show 26](#mlb-the-show-26).

In **Cards**, choose **Download special cards** where available. Show 20 uses archived pages. Show 21 and 22 download the card list from the publisher's website. Show 23, 24 and 26 can also download pictures.

## Coming from show23-pc

**Already using show23-pc?** Close it, then use **Settings > Advanced > Import from show23-pc**. The launcher copies your show23-pc settings (not the unpacker program or your approval of it: choose it again in Setup, and the launcher asks before running it) and uses your existing MLB The Show 23 install where it is: nothing in the install moves, so saves and Diamond Dynasty progress stay as they are. To go back, close this launcher and start `show23-pc.exe`; that works until this launcher installs a newer engine and server and you play with them. Do not run both launchers at the same time: while show23-pc is open, Play, Set up and engine and server changes wait.

## What you need

- Windows 10 or 11, 64-bit. MLB The Show 20, 21, 22, 23 and 24 can also be tried on Linux and Steam Deck through Proton. This is experimental.
- A graphics card with Vulkan support and current drivers.
- For MLB The Show 23: your own, legally obtained copy for PS4 (`CUSA35521`), version 1.00, either as an unpacked folder or as a package file. The 1.21 update is optional; if you have it, most special-card pictures come from it.
- For MLB The Show 24: your own, legally obtained copy for PS4 (`CUSA43942`), version 1.00, as an unpacked folder ([MLB The Show 24](#mlb-the-show-24)).
- For MLB The Show 26: your own PS5 app0 folder (`PPSA30630`, version `01.018.000`).
- If you set up from a Show 23 package file: an unpacker program of your own (`orbis-unpkg.exe` or `ps4-pkg-tool.exe`) and about 60 GB of free disk space for the unpacked copy. An unpacked folder is used where it is and is not copied.

## Download and set up

1. Download the Stable launcher ZIP from the [Releases page](https://github.com/ChronoRixun/show-pc-launcher/releases/latest) (`show-pc-VERSION.zip` if the release has it, otherwise `show-pc-VERSION-win64-native-portable.zip`) and extract the whole ZIP to a short folder of your choice, such as `C:\show-pc`. The ZIP ending in `-win64-native-portable.zip` holds the same files under a longer folder name; use that one for **Use a downloaded file** in the launcher's own update. Keep `show-pc.exe` and the `show-pc` folder next to each other.
2. Run `show-pc.exe`. For the Show 23 example below, choose the **MLB The Show 23** tile and select **Set up**.
3. Choose your base game: an unpacked 1.00 folder, or a package file together with your unpacker. You can add the 1.21 update the same way (folder with folder, package with package). The first time you use an unpacker, the launcher shows its full path and asks before running it.
4. Pick a fresh install folder. The launcher checks the game files, records where they are and copies the bundled game engine and server into the install. It never writes inside an unpacked game folder.

**Verify Files** checks the game folders and the installed runtime when Play is stopped. On a configured tile, open **⋯ > Set up again** to change the setup. **Remove game copy** appears in that menu for copies the launcher created. **Settings** beside **Mods** opens the selected game’s settings. **Manage updates** in the game’s version strip opens its **Updates** section. Before the game is set up, use **Set up > Updates** to choose an update channel or download files.

## Downloading on a slow connection

Check for updates in **Settings > Launcher** for the launcher, or in the game’s **Settings > Updates** for that game. Then choose **Release page** on the update you want. Show 26 setup also lists the exact release files during the download step and if setup stops.

Save the ZIP files with your browser or download manager. Back in the launcher, choose **Use a downloaded file…** and select the ZIPs. For multipart releases, you can select several files at once or add the parts one at a time. The launcher checks the file size and SHA-256 before copying each ZIP into its cache, then continues once all required parts are available. You can also use **Download** to fetch the remaining parts. Keep the ZIPs intact and leave enough free space for the copies and extracted files.

## Play and settings

Press **Play**. The first launch prepares game files and can take a few minutes. The game creates fresh saves and shows its first-launch tutorial. **Stop** cancels preparation or Play. When you close the game, the local server stops too.

Set the local player name, **Fullscreen**, **Minimize the launcher while a game runs**, and Discord status in **Settings > All games**. Start the player name with a letter (A–Z) and use 3 to 16 letters, digits, hyphens or underscores in total. When adjusting a saved or imported name, the launcher removes characters before the first letter and replaces spaces with underscores. If the resulting name is invalid, it uses the Windows account suggestion or **Player**. Home and Settings show the change until you save a name. On the page for MLB The Show 20, 21, 22, 23, 24 or International Classic, open **Settings > Graphics > Window size**. Each game starts with the size you chose before, or **1080p (1920×1080)** by default. Choose **720p (1280×720)** for a smaller window. Fullscreen uses the desktop dimensions.

To remap controller buttons in Show 20, 23 or 24, edit `data\profiles\default\engine\input.ini` in the game's install folder. If the file is empty, Play restores the engine's default.

**Play** runs the PS4 base game (1.00) for Show 20 through 24. Optional update folders add content. Show 26 uses the PS5 version listed under [What you need](#what-you-need).

## Diamond Dynasty (MLB The Show 23)

Diamond Dynasty uses the local server account. You start with a 26-player squad of Common cards from the game's own roster and 5,000 Stubs. Packs, exchanges, Programs (including Team Affinity), Showdown, Mini Seasons and Conquest all work against the local server. The Community Market and buying Stubs are switched off.

With a supported install of MLB The Show 20, 23, 24 or 26, open the game tile’s **⋯** menu and choose **Start over in Diamond Dynasty…**. Read what will be set aside before confirming. **Open folder** takes you to the old progress files after a successful reset.

## Mods

1. Set up MLB The Show 23, 24, International Classic or 26 and install a version with mod support.
2. Close the game, open its **Mods** page, then choose **Add mod (.zip)** or **Add mod folder**.
3. Turn packs on or off with their switches. Use the arrows to set the order.
   Packs lower in the list win when they replace the same path. Press **Play** to apply changes.

Each game keeps its packs in its own `data/mods` folder. Packs overlay game files at
read time. Your unpacked game files stay intact and **Verify Files** still checks them.
Share only your own work or files you have permission to distribute. **Never include
the game's files in a shared pack.** Use redirects to reuse uniforms and other content
from each player's own copy. See [pack format and examples](mods.md).

## Where your files are

For Show 26, open **Settings > Copies of your progress** on the game page. For Show 15, choose **Open the saves folder**.

For Show 20 through 24, look inside the game's install folder:

| What | Where |
|---|---|
| Game saves and settings | `data\profiles\default\engine\` |
| Diamond Dynasty progress (cards, Stubs, modes), this install's certificates | `data\profiles\default\server\` |
| Imported special cards | `data\import-cache\` |
| Preparation, engine, server and card-import logs | `data\logs\` |

**MLB The Show 15** (by Kelvin Quida) keeps its saves and its Diamond Dynasty progress in the launcher's own data folder, under `outside-saves\show15`. **Open the saves folder** on its page shows it. Copy that folder before you delete or uninstall the launcher. During a game, **Exit** in the pause menu may not react. To leave early, press **Stop** on the game's page in the launcher; that game isn't saved then. After the last out you can leave as usual.

For Show 20 through 24, back up `data\profiles` together with the install's `manifests` folder to keep your progress and runtime records. Always copy the whole `data\profiles` folder. MLB The Show 24 keeps part of March to October outside the saves. Next to `show-pc.exe`, the launcher keeps its settings and embedded browser logs under `show-pc\user\`. **Support → Open logs folder** opens `show-pc\data\logs\`, which contains the launcher log.

## MLB The Show 15

How to play MLB The Show 15 (by Kelvin Quida):

1. Open the launcher and pick **MLB The Show 15** on the left.
2. Choose **Download**.
3. Under **Your copy of the game**, use **Choose folder** for the unpacked folder that contains PS3_GAME, or **Choose .iso** for an .iso of your disc that isn't encrypted.
4. The program also needs the decrypted EBOOT.ELF from your own copy. If it's in PS3_GAME\USRDIR or beside your .iso, leave the field empty.
5. Choose **Check and use this copy**. The launcher tells you if it fits.
6. Choose **Play**. The server for Diamond Dynasty starts and ends with the game, there's nothing to set up.

**Open the saves folder** takes you to your saves.

## MLB The Show 20

MLB The Show 20 (PS4, `CUSA17357`) uses its own engine and local server set. Set up accepts an unpacked version 1.00 folder and an optional 1.08 update folder. Play uses the 1.00 base; with your own 1.08 update set up and a runtime set that supports it, Play also shows the 1.08 art (Live Content, player photos and action shots). The launcher has a separate install folder and update channel for this game.

## MLB The Show 23

### Download special cards (optional)

Without an import you have the Live roster cards from your game files, with player photos where the game has them. **Download special cards** in the Cards panel on the MLB The Show 23 tile (also offered after setup) adds the special cards:

- Your own PC downloads the card list, and only the pictures your game files lack, from the publisher's public website (`mlb23.theshow.com`). With the 1.21 update that usually takes a few minutes. Without it most pictures must be downloaded, so the first import can take about an hour; the Cards panel shows how many pictures are left and about how long. Later imports fetch only what is new.
- It adds about 1,775 special cards with their designed art, mostly taken from your own 1.21 update files, and 40 event packs (Chase Packs, Diamond Duos and the Lou Gehrig Day pack).
- A small number of special cards are left out of the import because they can't be matched to a player in the game's roster.
- Stop the game first, and turn off Offline mode. You can cancel; finished pages are kept and the next run continues. Use **Download special cards** again to refresh the import.

The download is optional. **Play** pauses it. It can resume after play or the next time you open the launcher online. Please check the publisher's terms before downloading. Nothing is sent to this project.

The Show 23 **Cards** panel also has **Unlock all cards**. With a Show 23 profile, the switch makes the full local catalogue available on the next Play. Turning it off restores your regular lineup. Earned cards and progress stay yours.

### Show 23 head-to-head beta

**Head-to-head beta.** Both players need the same Show 23 beta. Open **Manage updates** on the game page and [install the beta](#updates). Turn off **Offline mode** and all mods. Switch on **Play online**, then choose **Play** and find a match from the game's own menus. Matches go through a relay, with no ports to open. Testing so far used PCs on the same home network; play between different networks is still being confirmed. [MLB The Show 23 releases](https://github.com/ChronoRixun/show23-pc/releases)

### Head-to-head test page (developers)

This developer-only page starts a direct MLB The Show 23 exhibition between two PCs for testing, including on a LAN. Players looking for a beta match use the game's own menus as described above. Turn on **Settings > Advanced > Developer: head-to-head test page**. When the installed game engine can play head-to-head, the MLB The Show 23 tile then shows **Head-to-head**. One player chooses **Host** and shares one of the match codes the page lists with their friend. The friend pastes the full code under **Join**. Each new hosting session has a new code. The launchers compare their **Match data**, which includes the game version, engine, server, enabled mods, imported special cards and gameplay settings. They must match on both PCs. When the friend has joined, the host presses **Start match** and both games start.

- The game does not share the team choice: both players pick the same two teams in Exhibition, the host on HOME and the joiner on AWAY.
- On the same network or a VPN (Tailscale, ZeroTier and similar), the host allows incoming UDP and TCP on port 3450 on private networks for the game engine and the launcher. Over the internet without a VPN the host forwards UDP and TCP 3450 in the router; a host behind carrier-grade NAT cannot host. Never forward 10000 or 10080.
- Stop the game from Home as usual. The page then shows how the match ended.

### Windows command-line play

The portable release includes `manual/README.txt`. From the extracted folder, run `manual\setup.cmd <install> <base> [update]` with unpacked game folders, then `manual\play.cmd <install> [--fullscreen]`. The launcher window is optional. You can select the same native install later in the launcher.

## MLB The Show 24

The MLB The Show 24 tile works like the MLB The Show 23 one, with these differences:

- **Set up** takes your unpacked 1.00 base folder, and optionally the unpacked 1.21 update folder. Package files are not offered for this game yet. The folders are used where they are and are not copied.
- **Engine and server:** after setup, choose **Download engine and server** on the game page. If you already downloaded the files, choose **Install engine and server**. For later updates, use **Manage updates**.
- **Play** starts version 1.00, also when the 1.21 update is set up. The first start prepares the game and compiles shaders, so it takes a couple of minutes to reach the title screen and the first menus stutter for a while. A new profile first goes through the game's own first-start questions.
- **Diamond Dynasty** runs against its own local server on `127.0.0.24` and includes packs, Conquest, Mini Seasons, Programs, Team Affinity, Showdown and Moments.
- **Cards** offers **Download special cards** and **Unlock all cards** with Show 24 server part 0.1.1 or newer. Install the engine and server update to enable both controls. The download imports the catalogue and missing pictures from `mlb24.theshow.com` and is disabled in Offline mode. Stop Play before changing the unlock switch. It applies on the next Play, and turning it off restores your regular lineup.
- Each tile has its own install folder, progress and **Verify Files**. Starting one game leaves the other tile as it was.

### Show 24 online play (beta)

For online matches, turn off **Offline mode** and check that **Play online** is on for Show 24 before you press **Play**. Find a match in the game's own menus. Which modes you see depends on your engine and server version.

**Playing March to October, too?** Keep the switch the way it was when you started your campaign. A campaign that was started with **Play online** off and is opened with it on loses its Bonus XP for good.

The switch is on for new installs. An older install keeps it off until you turn it on. A change applies at the next **Play**, and it can't be changed while the game runs.

- **Online name:** other players see this name. It is the same player name as in **Settings > All games** and follows the same rules. Play asks for a name if none is saved.
- **Same files:** both players need the same game, engine and server versions, roster mods, face import and downloaded cards. Differences can keep you from finding each other.
- **Pairing:** the local server pairs players through the project's own pairing service at `showpc.aethyrion.org`. No ports need to be opened.
- **Offline:** in Offline mode or without a network, Play starts the game without online play and keeps the switch as it is.
- If the local server cannot prepare online play, the launcher explains why and starts the game offline.
- When a supported local server marks an online game as abandoned, the launcher shows a notice beside **Stop**. Press **Stop** to leave the game. The server records no result for that match.
- When the game closes or you press **Stop**, the launcher asks the local server to finish. It waits up to 75 seconds, so a result from an online game is recorded first. If that takes more than a second, Home shows **Saving your match result…** and Play stays unavailable until it ends. If the server does not finish in time, the launcher stops it and says so.
- Closing the launcher during that wait keeps its window open with the same status. It closes by itself when the server has finished. Closing again asks whether to close at once, which may lose the result.

### International Classic and your Show 24 folder

With a current launcher and International Classic set, you can use the same 1.00 folder as MLB The Show 24. International Classic keeps its own copies of the original files it needs, about 370 MB. If it cannot find some of them, the **Original files** panel lists them. Put them back and choose **Check again**, or choose **Choose a folder with the originals** to use a backup. The launcher reads from those folders and saves the copies in the International Classic install.

International Classic has its own **Mods** page and pack order. Add packs made for International Classic there. Show 24's packs stay on its own **Mods** page. Other files you changed inside the shared 1.00 folder can still show up in International Classic.

**En español.** Con el iniciador y el conjunto de International Classic actualizados, puedes usar la misma carpeta de la versión 1.00 que MLB The Show 24. International Classic guarda sus propias copias de los archivos originales que necesita, unos 370 MB. Si falta alguno, el panel **Archivos originales** muestra la lista. Restáuralos y elige **Comprobar de nuevo**, o elige **Elegir una carpeta con los originales** para usar una copia de seguridad. El iniciador lee esas carpetas y guarda las copias en la instalación de International Classic.

International Classic tiene su propia página **Mods** y su propio orden de carga. Añade allí los paquetes hechos para International Classic. Los paquetes de Show 24 se quedan en su propia página **Mods**. Los cambios en otros archivos dentro de la carpeta 1.00 compartida pueden seguir apareciendo en International Classic.

## MLB The Show 26

Choose **Set up**, select your PS5 app0 folder, and choose **Continue**. The launcher downloads, verifies and prepares the package in its data folder. In offline mode, setup can use a package already prepared for setup by the launcher. You can also open **Use a package folder you already have** and choose an extracted package you trust.

**Manage updates** on the MLB The Show 26 page shows the installed package and lets you choose Stable, Beta, or follow the launcher. With Show 26 package 0.1.7 and launcher 1.4.0, download the missing parts, then choose **Update**. Saves and imported cards stay in the same install. Start the game to confirm the update and use **Restore previous package** if you need the earlier version. Full-ZIP releases still use **Set up again**. [Show 26 setup and package details](show26.md)

**Copies of your progress.** After each session the launcher keeps a copy of your Show 26 progress outside its own folder, the newest ten. If you deleted the launcher’s folder, set the game up again: its page then offers to put the progress back. That only works before you play for the first time. **MLB The Show 26 > Settings** lists the copies and shows their folder. [Details](show26.md#progress-copies)

**Slow on the field?** If field play on a 6 GB GPU is much slower than the menus, choose **1080p** under **MLB The Show 26 > Settings > Graphics > Render size**. Compare a second game at the same stadium after the shader cache has warmed. The cap saved about 0.7 GiB of peak dedicated video memory in one RTX 5070 Diamond Dynasty test. A stable frame rate on the GTX 1660 Ti still needs direct testing. Package 0.1.9 adds experimental 900p and 720p options. If field play remains slow, include dedicated and shared GPU memory on the field in your report.

**Automatic render size and Lighter shadows.** If you have never chosen an MLB The Show 26 render size, the launcher chooses one once for your graphics card, at the first Play or Settings visit after the package offers sizes: 900p with up to 7 GB of dedicated video memory, 1080p with up to 9 GB, and Full above that. It never picks a size the package marks experimental and takes the nearest other size instead, so today's packages get 1080p on cards with up to 9 GB. It saves the size as if you had chosen it and says so once under the render size; on cards with up to 7 GB that line also suggests 720p for smoother play. A size you choose yourself is never changed, and if no card is detected the default stays Full. Packages that support it add **Lighter shadows (saves video memory)** with **Auto**, **On** and **Off**: smaller shadow maps use about 200 MB less video memory and make shadows near objects slightly softer. Auto turns it on for cards with up to 8 GB and off for larger cards or when no card is detected, and Settings shows what Auto chose. The launcher picks the card as the game does: the one whose name contains `ANYPS5_GPU` when that variable is set, otherwise the one with the most dedicated video memory.

**Shorter pause before pitches (experimental)** is below Lighter shadows when your Show 26 package supports it, and off by default. With it on, the stadium lighting can change up to a few minutes of game time late. It applies the next time you Play.

**Play** starts the local server for Diamond Dynasty. **Play offline** starts without the local server. Show 26 package 0.1.6 or newer uses the player name from **Settings > All games**.

Choose **Download special cards** in the **Cards** panel. A stopped download keeps pictures already on your PC. After a complete download, **Update cards** checks for new cards and asks before refreshing the list. If Verify finds missing or damaged pictures, **Update cards** starts the refresh right away. It downloads only the pictures it needs.

**Verify card files** works in launcher **Offline mode** and lists missing or damaged files. If only the game's copies of the pictures need rebuilding, choose **Repair** in the result. Downloads and updates need **Offline mode** turned off.

## Updates

**Launcher updates.** Open **Settings > Launcher** and choose **Stable** or **Beta** under **Update channel**. Choose **Check for updates** to check the launcher and games. If an update appears, choose **Update** and **Restart now**.

**Game updates.** For Show 20 through 24, International Classic and Show 26, stop the game. On the game page, open **Manage updates**. Pick **Stable** or **Beta** for that game. Choose **Same as the launcher** to follow the launcher’s channel. For a PS4 game you haven't set up yet, use **Set up > Updates**.

1. Choose **Check for updates**. If the game needs a newer launcher, update the launcher first.
2. Choose **Download** for the version you want.
3. For PS4 games, choose **Update engine and server**. For Show 26, choose **Update** if offered. For a full ZIP, choose **Set up again**.

**When you press Play.** If an update appears, choose **Update and play** to install it. To keep playing your installed version, choose **Play** followed by its version number or **Play this version**.

The launcher can check for updates online at startup and when you press **Play**, **Host** or **Join**. Startup checks reuse results for up to three hours. Play, Host and Join can check again after 30 minutes.

**Restore previous engine and server** in the game’s **Settings > Updates** is available while the retained version is compatible with your progress. Starting a newer local server can close that rollback window. **Repair runtime** restores damaged files from a matching bundle. See [Release manifests](release-manifest.md).

### Try a test kit

For a supported PS4 game you already set up, download the test kit ZIP in your browser. On that game’s page, open **Settings > Updates**, choose **Use a downloaded file…** and select the ZIP. The launcher shows the kit’s title, version and the release you can restore. You stay on your current update channel.

The kit must be made for the engine and server version you have installed. While you try the kit, the version in Settings says **Test build**. To go back, choose **Restore previous engine and server**. A newer regular update can also replace the kit.

## Reporting problems

In the launcher, choose **Community** in the sidebar or **Open Discord** on the **Support** page to visit The Show PC Community.

Open an issue on [GitHub](https://github.com/ChronoRixun/show-pc-launcher/issues), or ask on [Discord](https://discord.gg/uJ729Q9TYJ) for quick help. In an issue, say what you did and what happened, paste the text from **Support → Copy diagnostics** (read it first) and attach the ZIP from **Support > Save logs for support**. It holds the launcher logs and every run of the selected game from the last 24 hours, at least the 3 newest and at most 10; save it soon after the problem. A very long log keeps its beginning and its end. Under **Choose what to include** you can pick the game, add settings files and review the list first. For version selection and startup issues, also attach `show-pc\versions\bootstrap.log` from the portable launcher folder. Please never post game files, keys, accounts or links to them.
