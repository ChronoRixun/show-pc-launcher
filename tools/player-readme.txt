show-pc launcher @VERSION@

A launcher for PC ports of MLB The Show games, one tile per game. This release has MLB The Show 23: play your own copy (PS4, CUSA35521) on Windows, with Diamond Dynasty kept alive by a small server that runs on your own PC.

Already using show23-pc? Close it, then use Settings > Import from show23-pc. Your settings come over, and your MLB The Show 23 install is used where it is: nothing in it moves. To go back, close this launcher and start show23-pc.exe; that works until this launcher installs a newer engine and server and you play with them. Do not run both launchers at the same time.

This is an unofficial fan project. It is not affiliated with or endorsed by Sony Interactive Entertainment, San Diego Studio, Major League Baseball or the MLB Players Association. Names are used only to identify what the software works with. You need your own legally obtained copy of the game. This download contains no game files and no card art.

Requirements
Windows 10 or 11 x64, a Vulkan-capable GPU, and your own copy of MLB The Show 23 for PS4, version 1.00: an unpacked folder, or a game package plus an unpacker program of your own (orbis-unpkg.exe or ps4-pkg-tool.exe). The 1.21 update is optional. Unpacking a package needs about 60 GB of free space.

Set up
Extract the entire zip and run show-pc.exe. Select Set up, choose your game (and the update if you have it), and pick a fresh install folder. The launcher checks your files and copies the bundled runtime into that install. An unpacked folder is used where it is; nothing is written inside it.

Play
Select Play. Choose a local player name: 3 to 16 letters (A-Z), digits, hyphens or underscores. The game shows any other character, a space included, as X, so a name saved earlier with a space gets an underscore instead (Home tells you). The first launch prepares files and can take a few minutes. A fresh save shows the game's first-launch tutorial. Closing the game stops the local server. Play always starts game version 1.00, even when the 1.21 update is set up (the update is used for card pictures).
Settings has Fullscreen and Resolution. The default is 1080p (1920x1080). Choose 720p (1280x720) if you prefer. The new window size applies the next time you press Play. Fullscreen uses the desktop dimensions.
In Diamond Dynasty you start with a 26-player squad of Common cards from the game's roster and 5,000 Stubs. Packs, exchanges, programs, Showdown, Mini Seasons and Conquest work. The Community Market and buying Stubs are off, and there is no play against other people.

To set up or play from a Windows command prompt, follow manual/README.txt.

Import special cards (optional)
Import special cards on the Home page makes your PC download the card list, and only the pictures your game files lack, from the publisher's public website (a few minutes with the 1.21 update; without it the first import can take about an hour). It adds about 1,775 special cards with their designed art, mostly from your own 1.21 update files, and 40 event packs (Chase Packs, Diamond Duos). Stop the game and turn off Offline mode first. It runs only when you press the button; please be aware of that website's terms. Without it you have the Live roster cards with player photos.

Your files (inside the install folder)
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
- The Captain card feature is unverified.
- About 211 special cards are left out because they could not be matched to a roster player.
- Choice packs are not supported.
- Trophy tracking is off.

Problems
If show-pc.exe is missing, re-extract the ZIP or copy show-pc/versions/@VERSION@/bootstrap/show-pc.exe to the top folder next to this README. Existing game saves stay in your separate install folder.
Open an issue at https://github.com/ChronoRixun/show-pc-launcher/issues with the text from Support > Copy diagnostics and the newest logs. Never post game files, keys or accounts.

Credits
The native game engine is based on mlb_pc by victorgbd and its contributors (https://github.com/victorgbd/mlb_pc), with the changes for this game in https://github.com/ChronoRixun/show23-pc (folder engine/). It is distributed under GPL-2.0. The FFmpeg build uses LGPL-2.1-or-later. See show-pc/versions/@VERSION@/LICENSES for the engine source, dependency list and licences.
