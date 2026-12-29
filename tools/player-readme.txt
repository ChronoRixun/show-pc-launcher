show-pc launcher @VERSION@

A launcher for PC ports of MLB The Show games, one tile per game. Play your own copy of MLB The Show 23 or 24 for PS4 or MLB The Show 26 for PS5 on Windows. Diamond Dynasty uses a small server that runs on your PC.

Already using show23-pc? Close it, then use Settings > Advanced > Import from show23-pc. Your settings come over, and your MLB The Show 23 install is used where it is: nothing in it moves. To go back, close this launcher and start show23-pc.exe; that works until this launcher installs a newer engine and server and you play with them. Do not run both launchers at the same time.

This is an unofficial fan project. It is not affiliated with or endorsed by Sony Interactive Entertainment, San Diego Studio, Major League Baseball or the MLB Players Association. Names are used only to identify what the software works with. You need your own legally obtained copy of the game. This download contains no game files and no card art.

Requirements
Windows 10 or 11 x64, a Vulkan-capable GPU, and your own copy of the game.
MLB The Show 23 (PS4, CUSA35521, 1.00): an unpacked folder, or a game package plus an unpacker program of your own (orbis-unpkg.exe or ps4-pkg-tool.exe). The 1.21 update is optional. Unpacking a package needs about 60 GB of free space.
MLB The Show 24 (PS4, CUSA43942, 1.00): an unpacked folder (packages are not offered for this game yet). The 1.21 update folder is optional.
MLB The Show 26 (PS5, PPSA30630, 01.018.000): the unpacked app0 folder and the extracted package from https://github.com/ChronoRixun/show26-pc/releases.

Set up
Extract the entire zip and run show-pc.exe. For MLB The Show 23 or 24, choose its tile, select Set up, choose your game and optional update, and pick a fresh install folder. The launcher checks your files and, for MLB The Show 23, copies the bundled engine and server into that install. For MLB The Show 26, select Set up and choose the app0 folder and extracted package. The launcher uses unpacked game folders in place.
MLB The Show 24's engine and server are not in this download. After Set up, choose Download engine and server on the game's page (about 41 MB, from https://github.com/ChronoRixun/show24-pc/releases). Play is off until then.

Use ⋯ > Set up again on a configured tile. Verify Files checks the current game and runtime. Manage updates on the game's page shows its updates.

Play
For MLB The Show 23 and 24, select Play. Choose a local player name: 3 to 16 letters (A-Z), digits, hyphens or underscores. The game shows any other character, a space included, as X, so a name saved earlier with a space gets an underscore instead (Home tells you). The first launch prepares files and can take a few minutes. A fresh save shows the game's first-launch tutorial. Closing the game stops the local server. Play always starts game version 1.00, even when the 1.21 update is set up (the update is used for card pictures).
Fullscreen is in Settings > All games. For Shows 20 to 24 and International Classic, Window size is on the game's page under Settings > Graphics. The default is 1080p (1920x1080). Choose 720p (1280x720) if you prefer. The new window size applies the next time you press Play. Fullscreen uses the desktop dimensions. Show 26 uses its own render size setting.
In MLB The Show 23's Diamond Dynasty you start with a 26-player squad of Common cards from the game's roster and 5,000 Stubs. Packs, exchanges, programs, Showdown, Mini Seasons and Conquest work. The Community Market and buying Stubs are off, and there is no play against other people.
MLB The Show 24 plays version 1.00 with its own local server: a team from your game's rosters, packs, Conquest, Mini Seasons, programs, Team Affinity, Showdown and Moments. Its first start prepares the game and compiles shaders, which takes a couple of minutes. Download special cards and Unlock all cards are available with an updated local server.

On the MLB The Show 26 tile, Play starts the local server for Diamond Dynasty. Play offline starts without the local server. The Cards panel can download special cards for the prepared run.

To set up or play from a Windows command prompt, follow manual/README.txt.

Mods (MLB The Show 23, 24 and 26)
With a version that supports mods, close the game and open Mods on its tile.
Choose Add mod (.zip) or Add mod folder, turn packs on or off, and use the arrows to order
them. A pack lower in the list wins when two packs replace the same game path.
Changes apply the next time you press Play. Packs live in that game's data/mods
folder, and Verify Files continues to check the original game files.
Never distribute the game's files in a shared pack. Use redirects to point to
content already in each player's own copy, and include only files you have
permission to share.



Download special cards (optional, MLB The Show 23)
Download special cards in the Show 23 Cards panel makes your PC download the card list, and only the pictures your game files lack, from the publisher's public website (a few minutes with the 1.21 update; without it the first import can take about an hour). It adds about 1,775 special cards with their designed art, mostly from your own 1.21 update files, and 40 event packs (Chase Packs, Diamond Duos). Stop the game and turn off Offline mode first. It runs only when you press the button; please be aware of that website's terms. Without it you have the Live roster cards with player photos. Once your Show 23 profile is available, Unlock all cards in this panel lets you play with the full local catalogue. It applies the next time you Play.

Your files (inside each game's install folder)
Saves and settings: data/profiles/default/engine
Diamond Dynasty progress: data/profiles/default/server
Logs: data/logs
Back up data/profiles and manifests to keep your progress and runtime records.

In the portable launcher folder
Launcher settings and browser logs: show-pc/user
Launcher log: show-pc/data/logs (Support > Open logs folder)
Startup and version-selection log: show-pc/versions/bootstrap.log

Known limits
- Small stutters, and games do not hold a steady 60 frames a second.
- A full CPU game has not yet been played start to finish in this release.
- About 211 special cards are left out because they could not be matched to a roster player.
- Trophy tracking is off.

Problems
If show-pc.exe is missing, re-extract the ZIP or copy show-pc/versions/@VERSION@/bootstrap/show-pc.exe to the top folder next to this README. Existing game saves stay in your separate install folder.
Open an issue at https://github.com/ChronoRixun/show-pc-launcher/issues with the text from Support > Copy diagnostics and the newest logs. Never post game files, keys or accounts.

Credits
The native game engines are based on mlb_pc by victorgbd and its contributors (https://github.com/victorgbd/mlb_pc). The bundled MLB The Show 23 engine has the changes for that game in https://github.com/ChronoRixun/show23-pc (folder engine/) and is distributed under GPL-2.0. The MLB The Show 24 engine comes from https://github.com/ChronoRixun/show24-pc with its own source notice and licences. The FFmpeg build uses LGPL-2.1-or-later. See show-pc/versions/@VERSION@/LICENSES for the engine source, dependency list and licences.
