# Changelog

## 1.9.17-beta.6 (Beta)

- **Updates name both versions:** when an update is ready, the launcher says which version you have and which one is new, and the button says **Play 0.1.18**, for example, instead of "Play this version". A tester's misunderstanding showed how unclear that was.
- **Moved or copied launcher:** MLB The Show 23, set up from a package file, can now be switched to the new folder, too. The launcher checks the copied game first. The old folder and the saves aren't changed.
- **"This game uses: ...":** a game's page says so when the game lives outside the launcher's own folder.
- **MLB The Show 26, Save logs for support:** the ZIP also includes a small list of the graphics your game has prepared, so that we can prepare them in advance for everyone. It holds no names, folders or game code, and it's left out while the game is open.
- **Play online** for MLB The Show 23 and 24: a shorter explanation.

## 1.9.17-beta.5 (Beta)

- **Minimize to the tray, by Reversia:** with **Settings > All games > Minimize to the tray** on, the launcher moves to a small icon next to the clock when you minimize it. A click on the icon brings it back. It's off until you turn it on.
- **Your own cover pictures:** on a game's page, **Settings > Choose picture** puts your own picture on that game, and **Back to the original picture** brings ours back. Your own file isn't changed. The idea came from Reversia, too. Not yet for MLB The Show 15.
- **Moved or copied launcher:** a game's page now tells you when that game still uses the launcher's old folder, and offers the new one. For that you have to have opened this version once before you copy or move it.
- **Which key does what:** a list in the game's **Settings > Controls**, for every game except MLB The Show 15.
- Every game except MLB The Show 15 has its **Settings** button before **Set up**, too.
- **Closing while it's minimized:** if the launcher has to ask you something before it closes, for example because a game is still running, it comes back to the screen first.
- **MLB The Show 26, Road to the Show tokens:** a click on **Undo** or **Set tokens** no longer gets lost when the list is refreshed at that very moment.

## 1.9.17-beta.4 (Beta)

- **MLB The Show 26, Road to the Show tokens:** in **MLB The Show 26 > Settings** you can set the tokens of a career, from 0 to 25,000, and spend them in the game. **Undo** brings back the career from before. The launcher makes a checked copy first and never deletes a career. It needs MLB The Show 26 0.1.18 or newer.
- **Console tags:** every game shows in the menu and on its page which console it comes from: PS3, PS4 or PS5. The idea came from Kelvin Quida.
- **Window size:** the setting "Resolution" of MLB The Show 20 to 24 and International Classic is now called what it is. It sets the size of the game's window; full screen uses the desktop's size. Your choice stays as it was.
- **Small windows:** the menu on the left scrolls when it doesn't fit, and the top of a game's page is no longer cut off.
- **PS4 games:** before **Set up**, their pages say that you need your unpacked PS4 game folder.
- **Closing while it checks for updates:** closed at the wrong moment of an MLB The Show 26 check, the launcher could keep running without a window and then didn't open again. It now ends properly.
- After a change of language, the author's name in the menu follows at once.

## 1.9.17-beta.3 (Beta)

- **MLB The Show 15, by Kelvin Quida (Beta):** its own page in the launcher, with Diamond Dynasty to play alone on your PC. The download comes straight from Kelvin Quida's GitHub page; the launcher checks that it's exactly the version we looked at.
- **About this port:** every game's page says who makes the PC version and what its engine is based on, with links to those projects.

## 1.9.17-beta.2 (Beta)

- **MLB The Show 22, Diamond Dynasty (Beta):** ready for a coming MLB The Show 22 beta that brings its own local Diamond Dynasty server. **MLB The Show 22 > Cards** downloads the card list from the publisher's public website.
- **MLB The Show 26, updates:** after the download, a bar shows how far unpacking and preparing are. It needs a Show 26 package that reports its progress.
- **Files held by another program:** if a virus scanner or a backup has a file open just when the launcher wants to replace or move it, the launcher now tries again for up to two seconds, also in **Set up**, updates and mods.
- **MLB The Show 26, Put it back:** safer when it gets interrupted.
- **International Classic:** its page now mentions the tournament in the Beta.

## 1.9.17-beta.1 (Beta)

- **MLB The Show 21, Diamond Dynasty (Beta):** ready for a coming MLB The Show 21 beta that brings its own local Diamond Dynasty server. **MLB The Show 21 > Cards** downloads the card list from the publisher's public website.
- **MLB The Show 26, protection for your game files:** some tools (PowerShell, robocopy) take files out of your own game folder when they move the launcher's folder to another drive. The launcher never deletes such files, and it starts nothing until they are back.
- **Folder names:** the local servers of MLB The Show 21, 23 and 24 now also start from folders with letters your Windows language doesn't have.
- **MLB The Show 21 and 22:** their pages no longer call them tech demos.
- **Downloads:** if a virus scanner or another program holds a finished file for a moment, the launcher tries again instead of stopping with an error.
- **Support logs** hide account numbers in the games' own file names too.

## 1.9.16

- **MLB The Show 26, your progress:** after every session the launcher keeps a copy of your Show 26 progress on your PC, outside its own folder, the newest ten that hold a save, a team or trophies. After a new **Set up** the game's page offers to put the newest one back, before you play for the first time. **MLB The Show 26 > Settings** lists the copies and marks one that has a save you've lost since.
- **MLB The Show 26, protection for your game files:** some tools (PowerShell, robocopy) take files out of your own game folder when they move the launcher's folder to another drive. The launcher never deletes such files, and it starts nothing until they are back.
- **MLB The Show 26, graphics cache:** a damaged graphics cache can stop the game at every start. The launcher recognises it and offers **Rebuild the graphics cache**, also in **MLB The Show 26 > Settings**. Saves, cards and settings stay as they are.
- **MLB The Show 26:** new setting **Shorter pause before pitches (experimental)**, off by default. With it on, the stadium lighting can change up to a few minutes of game time late. It appears when your Show 26 package supports it, from 0.1.18-beta.4 on.
- **MLB The Show 26:** the **Cards** panel says why imported cards could not be used or why the card list could not be updated, when your package reports it. Cleaning up old copies archives saves that would otherwise be lost.
- **MLB The Show 26, Korean translation:** **Add mod (.zip)** takes the Korean PS5 community's own ZIP (통합 한글패치 066) and makes the mod on your PC from it and your own, unpatched game folder. It needs a Show 26 package that carries the tool.
- **Settings per game:** every game page has a **Settings** button. Graphics and updates of a game are on its own page now; the main **Settings** page keeps what applies to all games and the launcher itself. Your current choices are kept, and **Resolution** can be different for each PS4 game.
- **Set up** pages show the game's update channel and engine download, so you can choose **Beta** before the first setup.
- **Updates:** **Play** offers a new version also right after opening the launcher. After you go back to **Stable** with **Restore previous engine and server**, the beta is no longer offered.
- **Start over in Diamond Dynasty** appears in a game's **⋯** menu when its installed version supports it. Your old progress is kept as a copy.
- **Mods:** a mod pack can no longer replace a game's program files. A damaged, locked or refused pack is skipped and named; your other packs stay on. Files of up to 8 GiB (before: 4 GiB), progress while a large mod is installed, and the free space it needs is checked first.
- **Special cards:** if only some pictures are missing, the launcher says so and offers to download them.
- **Stop** and closing the launcher during a game: if the game wrote a save within the last second, the launcher waits until it is done, up to three seconds.
- **Save logs for support** takes every game run from the last 24 hours with one click, at least the 3 newest, at most 10, also when a game's Set up has not finished. Your online name, folder names and account numbers are replaced with placeholders.
- **Settings** are saved more safely: a full disk or a locked file can no longer empty them.
- **Minimize the launcher while a game runs:** new option in **Settings > Launcher**, off by default.
- **Quiver Launcher and RecompLauncher:** **MLB The Show 26 > Settings** says when uninstalling the launcher there would also remove your saves.
- **Downloads:** new players can use `show-pc-<version>.zip`, which extracts to a folder with a short name. Updates work as before.
- **Fixed:** with MLB The Show 26 set up, the launcher could crash while closing if you closed it within seconds of opening it.

## 1.9.15

- **MLB The Show 24 International Classic** gets its own tile: an offline Exhibition demo with 16 national teams, set up from your own unpacked 1.00 MLB The Show 24 game folder. It has its own install, settings and saves.
- **International Classic** keeps its own copies of the original MLB The Show 24 files it needs (about 370 MB) and checks them before every Play, so mods in your Show 24 folder no longer change it. If some are changed or missing, the **Original files** panel names them.
- **International Classic** has its own **Mods** page and pack order. Packs must say `"game": "show24intl"` in their `pack.json`; Show 24's packs stay with Show 24.
- **Verify Files** works again for MLB The Show 20, 21 and 22. It stopped with "The server manifest does not cover olserver.py", even when every file was fine.
- **MLB The Show 21 and 22** can be set up from a game folder whose `param.sfo` was rewritten by the tool that extracted it.
- **MLB The Show 26:** **Lighter shadows** set to **Auto** now turns on for graphics cards with up to 8 GB of video memory (7 GB before).
- **MLB The Show 26:** Play warns when the game reports missing, unreadable or incorrectly sized files. If the game stops while preparing shaders because of an unreadable local cache file, the launcher names the file to back up.
- **MLB The Show 26:** the **Cards** panel has **Update cards** and **Verify card files** with package 0.1.17-beta.1 or newer.
- Test kits for MLB The Show 20 to 24 and International Classic: when we ask you to try a fix, choose **Use a downloaded file…** on the game's row in **Settings > Updates**. **Restore previous engine and server** goes back.
- **Support** groups diagnostics by game, both on screen and when you copy them.
- Steam Deck, Linux and Proton (experimental): folders on Linux drives (Z:) are accepted for MLB The Show 20 to 24, and Play waits up to 5 minutes for a game's local server. MLB The Show 26 is Windows only.
- After **Update engine and server**, Settings no longer says that the update is downloaded and waiting. The update banner shows the whole message when a chosen ZIP is not the right one.
- If a roster check stops Play, the launcher log identifies the affected file or folder.
- The Spanish interface now uses **Iniciador** consistently.
- The package now includes the license for a small text-checking library it uses.

## 1.9.14

- Games are now listed in order (20, 21, 22, 23, 24, 26), and the launcher opens on the last game you played or selected.
- MLB The Show 21 and MLB The Show 22 get their own tiles: a 0.1.0 tech demo for offline Exhibition, set up from your own unpacked 1.00 game folder. Diamond Dynasty is next. At the main menu the game shows a network error message: choose **OK** to continue.

## 1.9.13

- MLB The Show 26: a newer version is offered in Settings > Updates and on the sidebar even while an earlier update is still waiting to be confirmed by playing it. Installing the newer one replaces the waiting update; **Restore** still goes back to the version you last played.

## 1.9.12

- MLB The Show 20 and 24: if you downloaded the engine and server in Settings > Updates but it isn't installed yet, the game page now offers **Install engine and server**, and the Settings row points you there instead of to a button that wasn't shown.

## 1.9.11

- MLB The Show 23 gets a "Play online" switch (on by default) for engine and server sets that support online play, and Play with Friends passes the player's account to the game.
- Discord shows what you're doing in MLB The Show 26 (main menu, Exhibition vs. CPU, Diamond Dynasty) when the game reports it.
- MLB The Show 26 now explains, in your language, when Set up is pointed at a different PS5 app0 folder than the one it was set up with, and names that folder.
- A desktop or Start menu shortcut you delete is no longer put back each time the launcher starts. **Use this copy for shortcuts** in Settings still creates both.
- **Save logs for support** now also hides text you typed in a game's text prompts (team names, messages).

## 1.9.10

- Opening the launcher "as administrator" now says so on the game page: it doesn't need administrator rights, and files it creates that way can be blocked when the launcher is opened normally. Close it and open it normally.
- If the launcher can't write to its data folder, the game page says which folder and what to do: move the whole launcher folder somewhere you own and open it from there, or fix that folder's permissions.
- Support: **Save logs for support** can now choose what to include and shows the file list first. One click still saves the launcher logs and this game's latest run, redacted.

## 1.9.9

- MLB The Show 26: the storage cleanup also removes old prepared copies that newer Show 26 tools name with a shorter folder name in deep launcher folders, so they no longer pile up.
- MLB The Show 20: if you set the game up with your own 1.08 update, Play shows its newer art (Live Content, player photos and action shots) while 1.00 runs, once your Show 20 runtime set supports it. The launcher never downloads or copies 1.08 files.

## 1.9.8

- Discord can now show which MLB The Show game you're playing and for how long, with our art. It is on by default in Settings > Game; turn **Show what you're playing on Discord** off to stop it.
- Set up: when the selected MLB The Show 20, 23 or 24 folder has no `sce_sys\param.sfo`, the check now says to pick the game's top folder (the one with `eboot.bin` and `sce_sys`) and, when it can tell, which folder to try.
- The online play help opens the project's site at theshowpc.aethyrion.org.
- Mods guide: MLB The Show 26 packs can replace roster files like any other file; only the roster-saves page and roster warning are missing on Show 26.

## 1.9.7

- MLB The Show 26: a **Mods** page for game packages that support mods. Add mod folders or ZIPs, switch packs on and off, order them, and remove them. Play writes the enabled packs' overlay for the game and its local server.
- Mod packs can say which game they are for with a `game` field in `pack.json`. A Show 26 pack must name `show26`; on MLB The Show 23 and 24 a pack that names another game is refused and the message names both games. Packs without the key keep working on Show 23 and 24.
- MLB The Show 26 does not read folder entries in a pack; the launcher says so instead of loading the pack.

## 1.9.6

- Internal: a command-line mode used to build offline bundles; nothing changes for players.

## 1.9.5

- MLB The Show 26: **Set up** warns before Prepare when the launcher folder path is too long for Windows, and names the folder to move, for example to `C:\show-pc`.

## 1.9.4

- Support: **Save logs for support** on MLB The Show 26 now includes the game's own run logs (the newest two runs), and the ZIP's README names them.
- Mods page: a pack that adds files the game doesn't have now lists every path in a scrollable box, with **Copy list** to copy them one per line.

## 1.9.3

- Settings > Updates: the launcher's own row has an **Update** button when a newer launcher is available, so the one-click update is there as well as in the bar at the top.
- Mods page: the On/Off switch stays visible in a 1380×805 window when a pack's notes are long; the pack's text wraps beside it.
- MLB The Show 26: in **Set up** you can type or paste the PS5 app0 folder path as well as choose it.
- MLB The Show 24: the **Play online** help has a **More details** link that opens the online play page for your language in your browser.
- The support log records when the launcher closes.

## 1.9.2

- Mod packs can list a whole folder with one `files` entry, so a large pack no longer needs thousands of file entries. With MLB The Show 24 Beta game files that include the feature, the pack folder's files replace the game's files below the destination and the rest stay stock; a later pack still wins where packs overlap. Folder entries need the newer MLB The Show 24 Beta engine; on older game files the launcher says so instead of loading the pack.
- Mods page: a pack's row shows how many folders and files it contains. Messages for the 4 MiB `pack.json` limit, the 4,096-entry limit and the enabled-pack limit now give the current number and suggest folder entries.
- Face import messages are shown in your language, including when a roster file in the game folder is not the original 1.00 file.
- MLB The Show 24: the **Play online** help text now names the friend challenge, Online Rated, DD Casual, Ranked Seasons, Events and Battle Royale, and says that roster mods and the face import must match on both sides.

## 1.9.1

- MLB The Show 24: **Play online** is on for new installs; your existing setting is kept. If online play can’t start, the game starts offline and says why.
- Support: **Save logs for support** puts the latest logs of the selected game into one small ZIP for Discord. Your Windows user name, home folder and PC name are removed, and the ZIP opens with the launcher, game, Windows and graphics card details support asks for.

## 1.9.0

- MLB The Show 24: **Import faces** on the Mods page brings the player faces from your 1.21 update into the game, with updated faces and new players who match a roster spot. It needs the 1.21 update recorded in Setup and Show 24 game files that support it. The import uses about 1.1 GB. Online matches need the same face import on both sides. Existing franchise and RTTS saves keep their old rosters.
- Mods page: a pack's notes no longer cover the packs below it; each row grows to fit. A pack that adds files the game doesn't have, such as new commentary, now shows one folded line instead of a warning for each file.

## 1.8.2

- Update checks first read a small signed list of releases from releases.aethyrion.org, so players who share an internet connection no longer see "Couldn’t check for updates right now." when GitHub's hourly limit is reached. Downloads still come from GitHub and are checked against their published hashes. If the list can't be used, the launcher asks GitHub as before.
- The launcher checks for updates less often: at start-up once three hours have passed, and on Play, Host or Join once 30 minutes have passed.
- MLB The Show 26: **Lighter shadows (saves video memory)** in Settings, with **Auto**, **On** and **Off**, on game packages that support it (0.1.14-beta.2 and newer). Smaller shadow maps use about 200 MB less video memory and make shadows near objects slightly softer. Auto turns it on for graphics cards with 7 GB of video memory or less.
- MLB The Show 26: if you have never chosen a render size, the launcher picks one once for your graphics card: 1080p with up to 9 GB of video memory, Full above that. It says so under the render size, and on cards with 7 GB or less it suggests 720p for smoother play. A size you chose is never changed.
- Card imports for MLB The Show 20, 23 and 24 no longer end as failed now and then at the last step, when the launcher was checking their progress at that moment.

## 1.8.1

- Mod ZIPs whose file or folder names contain letters like ñ, á or é now import, including ZIPs made with WinRAR, 7-Zip or Windows. If a name still can't be used, the message names it.
- Mod ZIPs can have a password. When a ZIP is protected with AES (in 7-Zip or WinRAR), the launcher asks for the password when you add it. The password protects the ZIP file; after import the pack is stored unencrypted on this PC. ZIPs that use the old ZipCrypto method are refused.
- MLB The Show 26 now follows **Settings > Fullscreen**.
- Mods page messages are now shown in your language.

## 1.8.0

- MLB The Show 24 online play adds Ranked Seasons, Events and Battle Royale, with Show 24 game files that support them. The same **Play online** switch turns them on; pick the mode in the game's own Diamond Dynasty menus.
- After you play with these modes once, **Restore previous engine and server** can no longer go back to the earlier Show 24 Beta game files, because those cannot read your newer progress.
- The game list shows shorter status text, so it fits in every language.
- The MLB The Show 26 Cards panel shows when cards were last imported, or that a check found nothing new.
- Support > Copy diagnostics reports custom Show 24 event or Battle Royale rule files, which put a player in a separate queue.
- The launcher checks for game updates when you press Play, Host or Join, and every game page has a **Check for updates** button. At start-up it checks again once an hour has passed.
- If GitHub can't be reached or is busy, the launcher keeps the last result and says so calmly instead of showing an error.
- Play, Update and play, Update engine and server, and Restore no longer fail now and then with "the game files are in use".
- Removing a roster save from a very deep game folder now says the folder path is too long, instead of a Recycle Bin error.

## 1.7.0

- MLB The Show 24 online play (beta). With Show 24 game files that support it, the game page has a **Play online** switch for the Diamond Dynasty friend challenge, Online Rated and DD Casual against other players, from the game's own menus. Your launcher player name is your online name. Both players need the same Show 24 game files release and the same roster mods.
- After an online game, Stop and closing the launcher wait for the local server to save the match result and show "Saving your match result...". The launcher closes itself when it is done.
- If an online match stops responding, the Show 24 page says so. Press Stop to leave; nothing is recorded.

## 1.6.5

- When a game has an update, its tile and Home show "Update available". Play, Host and Join offer "Update and play", which downloads, installs and checks the update and then starts the game, or "Play this version".
- When an update needs a newer launcher, the tile says so and the prompt offers to update the launcher first.
- If a new version fails its check after installing, the launcher puts the previous version back. After Restore previous, the launcher stops offering the version you left until a newer one is published.
- MLB The Show 20 sets can include the April, May and Topps content modules.

## 1.6.4

- Install, export and remove roster saves from the MLB The Show 23 and 24 Mods pages.
- Keep one Show 24 roster active and switch between saved rosters from the Mods page.
- Interrupted roster imports can be retried, and incomplete saves can be removed from the Mods page.
- ZIP imports and downloads check the size of a ZIP's file list before reading it. Roster saves accept only the files the game writes.

## 1.6.3

- Card downloads pause for Play and Friend Match and continue when the session ends or when you next open the launcher online. The game list shows download progress.
- The launcher asks before closing during a card download, Set up or Verify Files.
- MLB The Show 20 downloads cards followed by Live ratings when its runtime supports both. MLB The Show 26 estimates the time left when its importer reports picture totals.
- If a game needs its engine and local server after Set up, Home checks the selected channel and lets you download and install them in one click.

## 1.6.2

- MLB The Show 24 mod packs can replace rosters with a supporting engine and local server.
- The Mods page warns when a roster pack for MLB The Show 23 or 24 leaves out a file the game uses.
- An empty `input.ini` or `bbport.ini` no longer stops Play.

## 1.6.1

- MLB The Show 23 mod packs can also replace rosters with a supporting engine and local server.
- A mod pack without a files list replaces the files it holds in the game's folder layout (for example PS4/...). The Mods page warns when a pack replaces nothing or lists a file the game doesn't have.

## 1.6.0

- Before a first special-card download, the Cards panel says how long it can take and that you can keep using your PC and cancel at any time. The panel shows the time remaining when the game reports page progress. MLB The Show 26 card downloads can be canceled from the panel.
- MLB The Show 20 can download special cards with engine and server set 0.1.1 or newer, about 30 minutes the first time. Interrupted downloads keep finished pages for the next run.
- After Set up, the game's Home page shows the installed engine and server version right away instead of a dash.

## 1.5.0

- MLB The Show 23 and 24 apply enabled mod packs when the installed engine supports mods. Packs lower in the load order take priority.
- Joining a Friend Match lobby that already has a player says the host is busy instead of unreachable.
- Settings shows that Resolution and Fullscreen apply to MLB The Show 20, 23 and 24. MLB The Show 26 uses its own render size.

## 1.4.3

- The MLB The Show 26 render size can be changed right after an update; when it can't, the row says why.

## 1.4.2

- Added a Show 26 render size setting for lower video memory use, with 1080p and experimental 900p and 720p options on supported packages.

## 1.4.1

- Use a downloaded file in launcher and game updates or Show 26 setup to verify and install release ZIPs saved with a browser or download manager.
- Launcher updates and game packages download large ZIPs over parallel connections, resume interrupted transfers where supported, and show download speed and time remaining.
- Show 26 automatically cleans up obsolete packages after a confirmed multipart update, archives distinct saves and keeps the previous version available. Use **Clean up old files** in Settings > Updates to run cleanup on demand.
- Aligned game channel dropdowns in Settings > Updates and moved restore actions and package notes below each game's version.

## 1.4.0

- Starting with launcher 1.4.0 and MLB The Show 26 package 0.1.7, multipart updates download only the missing parts. Multipart releases share saves and imported cards in one install. Use **Restore previous** to cancel a pending update or return to the previous package.
- With MLB The Show 26 package 0.1.7, setup accepts copies installed from PKG files whose metadata differs harmlessly, and **Copy details** lists what was accepted.
- When MLB The Show 26 setup stops, **Copy details** includes full file hashes from Prepare when available and hides Windows user-profile paths.
- The first multipart update can carry over saves and card art from an existing Show 26 0.1.5 or 0.1.6 run so you can reuse the cards you already downloaded.
- The Show 26 Cards panel detects card data and pictures already on disk, including after an update, and shows how many pictures are available to the selected run.
- The Show 26 Cards panel shows page and picture progress with packages that report it. With older packages, it shows newly saved pictures and elapsed time.
- The MLB The Show 23 and 24 Cards panels show page and picture progress and let you cancel during a download.
- MLB The Show 26 uses the player name from Settings with package 0.1.6 or newer.
- Player names must start with a letter (A–Z). The launcher adjusts a saved name that starts with a digit, hyphen or underscore once and shows the change on Home and in Settings.

## 1.3.0

- Added the MLB The Show 20 tile (PS4, CUSA17357). Set up uses your unpacked game folder and plays version 1.00. Set up can record the optional 1.08 folder for verification. The tile uses the shared Play, Verify Files and version layout and has its own row in Settings > Updates. The launcher can use a Show 20 engine and server set already in its package cache.
- Builders: every build lists the MLB The Show 20 tile. Use `--hide-show20-tile` to list it only in test instances.
- The MLB The Show 24 Cards panel can download special cards and unlock the local catalogue. Both buttons require the MLB The Show 24 engine and server set 0.1.1 or newer, offered under Settings > Updates. Older servers show an update notice in the panel.

## 1.2.2

- The launcher opens its file-check window immediately on first start and shows a percentage and file count. Larger reads and reuse of verified file information speed up startup.
- An interrupted first start of the only installed launcher version checks the files again automatically. Repeated startup failures offer recovery from the launcher window.

## 1.2.1

- MLB The Show 26 setup asks only for your PS5 game folder. The launcher downloads the Show 26 package from the show26-pc releases, verifies it and prepares the game, with progress you can cancel. You can still use a package folder you already extracted.
- Settings > Updates has an MLB The Show 26 row with its own Stable or Beta choice, the package version and the disk space kept versions use. New Show 26 versions are offered there.
- Moving to a newer Show 26 version copies your saves and progress when the version supports it; otherwise the launcher says the new version starts fresh and asks first. Older versions and their saves are never moved or deleted.
- Settings > Updates rows keep names and buttons on one line at every window size; controls move below the text when a row runs out of room.

## 1.2.0

- The MLB The Show 26 tile (PS5, PPSA30630). Set it up from your own unpacked PS5 copy (version 01.018.000) and the Show 26 package ZIP from the show26-pc releases, extracted into a new folder. PLAY starts it with its local server for Diamond Dynasty; Play offline starts it without one.
- All game tiles share one layout: PLAY, Verify Files and the game's extras, with Set up again under the ⋯ menu, and the same version strip at the bottom. MLB The Show 26 has its own card and sidebar art, and every tile has the stadium banner.
- Settings has four sections: Game, Updates (one line per game), Launcher and Advanced (collapsed). Unlock all cards moved to the MLB The Show 23 Cards panel.
- Open The Show PC Community on Discord from the sidebar (Community) or the Support page.

## 1.1.0

- The MLB The Show 24 tile (PS4, CUSA43942). Set it up from your own unpacked copy of the game (version 1.00; the 1.21 update folder is optional and not played yet). Its engine and local server are not in the launcher download: after Set up, Settings > Updates > Check for updates offers them, and Download fetches them (about 41 MB) from the show24-pc releases. Then Play starts MLB The Show 24 with Diamond Dynasty against its own local server on this PC. The tile has no special-card import, mods or head-to-head yet.
- A launcher with both games keeps one install folder, Set up, Play, Verify Files and engine and server row per game; starting one game leaves the other tile as it was.
- Developers: test instances (`-test-instance`) run the page's scripts in V8's interpreter (`--js-flags=--jitless`). In the single-process test mode the optimising JIT could end the launcher with a shadow-stack fault (0xC0000409); normal starts were not affected.
- Builders: every build lists the MLB The Show 24 tile; the Premake option `--show24-tile` is replaced by `--hide-show24-tile`, which keeps it to test instances.

## 1.0.0

- First release of show-pc launcher, a launcher with one tile per game. It starts with the MLB The Show 23 tile, which has the same Setup, Play, Diamond Dynasty, special-card import, mods and update features as show23-pc 0.2.8. It keeps its own settings.
- Player names take 3 to 16 letters, digits, hyphens or underscores. The game shows a space as X ("RC Tester" became "RCXTester"), so a space is refused with a message, and a saved or imported name with spaces gets underscores instead; Home and Settings say so until a name is saved.
- Import from show23-pc (Settings): copies the show23-pc settings (a list of ordinary settings; never the unpacker program, its approval or the unpacker folder) and adopts its MLB The Show 23 install in place, without moving or changing it. A show23-pc update can ask for the import, which then runs once at the first start. While show23-pc is running, Show 23 Play, Setup and engine and server changes wait.
- Play right after a special-card import or Verify Files starts. When something still runs, Play waits a few seconds for it and then says what it is (card import, Verify Files, Set up, an engine and server change, or another program). The card import shows the day it finished on this PC.
- The special-card import shows its second step, the card pictures: how many of how many and about how long is left, or a moving bar with a runtime whose importer does not count them yet (0.2.9), instead of the last page for many minutes. The Cards panel says what a first import costs: a few minutes with the 1.21 update, about an hour without it.
- The bundled MLB The Show 23 engine names the game and its maker in its Windows file details (Properties > Details and the firewall prompt) and no longer carries the build computer's folders.
