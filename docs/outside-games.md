# Outside games

Outside games are made, published and supported by other authors. The launcher lists them, checks their download and starts them. The files stay in the author's own GitHub releases, under the author's name. This project doesn't host, repack or mirror them.

**Switched off.** Only a build made with the Premake option `--outside-games` (define `LAUNCHER_OUTSIDE_GAMES`) has outside games. A fixture build has them in its test instances. Every other build asks for nothing and lists nothing.

## The signed list

`https://releases.aethyrion.org/v1/outside-games.json` and `outside-games.json.sig` name the versions the maintainer has checked. It is a file of its own next to the [release index](release-index.md), and older launchers never read it.

| | Release index | Outside games |
| --- | --- | --- |
| Contents | Every release of our repositories | Only versions added by hand |
| Size and SHA-256 | Informational; `set.json` is binding | Binding; the authors' releases have no `set.json` |
| List missing, refused or expired | The launcher asks GitHub | Nothing new is offered. GitHub is never asked |
| Repository | From the list's request | Compiled in (`src/launcher/outside/games.hpp`) |

~~~json
{
 "schema": 1,
 "kind": "show-pc-outside-games",
 "sequence": 5,
 "generated": "2026-12-24T12:00:00Z",
 "expires": "2027-01-07T12:00:00Z",
 "games": [
  {
   "game": "fixture1",
   "repo": "example-owner/example-game",
   "offered": true,
   "releases": [
    {"tag": "0.5.0", "version": "0.5.0", "name": "Example-0.5.0-win64.zip", "size": 1234,
     "sha256": "<64 lowercase hex>", "min_launcher": "1.9.16",
     "needs": ["avx2", "fma", "directx12"]}
   ],
   "withdrawn": ["0.4.9"]
  }
 ]
}
~~~

- Every object has the fields shown, each once. Only `needs`, `server` and `copies_data` may be left out. The launcher ignores a field it doesn't know, and leaves out a release, withdrawn version or game it can't read. So a later list still brings older launchers the rest. When it's the newest version that can't be read, no older one is offered in its place: the page says which launcher the new one needs, or that there is no version to download. A list that contradicts itself is refused as a whole. What they must not offer without knowing it gets a higher `min_launcher`. The tool refuses unknown fields, because they are usually slips. At most 64 KiB, 32 games, 10 releases and 100 withdrawn versions per game.
- `game` and `repo` must both match the compiled-in pair, or the game isn't offered. A game this launcher doesn't know is ignored.
- `version` has three plain numbers, and `tag` is the version, with or without a `v`. `name` is one plain ZIP name. The launcher makes the address from these and the compiled-in repository, so the list has no addresses.
- `needs` names what the author's notes for this version ask of the PC: `avx2` and `fma` of the processor, `directx12` for a graphics card and driver with DirectX 12 (feature level 11_0). It stands with each version, so a newer one can ask for something else without a launcher release. At most 8 words; the tool only lets known ones through, and the launcher ignores and logs any other.
- `copies_data: false` says that this version reads the two large files where they are, also from a folder. Then the page doesn't announce the long first start and no room is asked for it. Left out, it is `true`.
- `server` describes a server that comes with this version and runs beside the game, see [Local server](#local-server). `server` and `copies_data` can be corrected without a new version: for an installed version with the listed SHA-256, what the list said last this run counts. Without a connection it's what the list said on the day of the installation.
- `offered: false` switches a game off without a launcher release.
- `withdrawn` names versions that turned out to be broken. A player who has one is told, and is offered the newest listed version even when it's older. A version can't be listed and withdrawn at once.

The signature is Ed25519, with the release index's keys. It covers the line `show-pc-outside-games-v1` with its line break, followed by the exact bytes of the file. So a signed release index or test kit can't pass as this list, and this list can't pass as one of them.

The launcher checks the size, the signature, the format, the expiry by this PC's clock, and then the sequence, which must not be lower than the highest one seen (`outside-games-sequence`). The numbers are kept by `updater/seen_sequences.hpp`. After any failure nothing new is offered. Installed versions stay playable.

## Adding a version

1. The author says which release is ready for players.
2. Check the ZIP without starting it: its file list, a virus scan, no game files, no keys, licence texts.
3. Add the entry to the approved file by hand and compare the ZIP with it: `python tools/outside-games.py check-zip --approved approved.json --game <key> --version <version> <file.zip>`. It also applies the launcher's own rules to the file list, refuses files that look like parts of a game or keys, and names what to look at by hand, for example a value shaped like a disc key (never the value itself).
4. `python tools/outside-games.py build`, `sign` and `verify`. The tool never reads GitHub's release list, so nothing is added by itself.

5. `python tools/outside-games.py upload --site <show-pc-releases checkout> <folder>/outside-games.json` shows what would change for players, line by line, and changes nothing. It refuses a list that isn't signed with one of the launcher's own keys, that has a game the launcher doesn't know, whose sequence isn't higher than the live list's, or whose ZIPs aren't exactly the ones on GitHub. An address that can't be read is an error, never "no list yet". It also refuses to take back a withdrawal (`--unwithdraw <version>` does that on purpose) and to list another file under a number that is already live: launchers go by the number, so whoever has the old file would never get the new one.
6. The dry run prints the list's SHA-256. The same command with `--publish <that SHA-256>` pushes exactly this list and reads it back until the site serves it. Without a complete push it leaves no commit behind.

The list expires after 14 days, like the release index, so it has to be built and signed again before that, with `--previous` and the live list.

**A bad version** is withdrawn with one command: `restore --site <checkout> --out <folder> --withdraw show15:0.9.2`, then sign and upload. Who has it is told on the page and asked before every start; the other versions stay listed. `--off` alone only stops new downloads and warns nobody.

**The way back:** launchers refuse a lower sequence than they have seen, so an old file can't simply be put back. `restore --site <checkout> --out <folder>` writes a new list with the content of the last different one that was live, and `restore --off` one that switches every game off. Versions withdrawn since then stay withdrawn, and the ones that drop out count as withdrawn too, so whoever has one hears about it. Change the approved file the same way afterwards. Sign and upload it as usual. Installed versions stay playable either way.

## Installed files

Each game has its own folder under the launcher's data folder, `outside\<game>`:

| Path | Contents |
| --- | --- |
| `versions\<version>\program\` | The ZIP's files |
| `versions\<version>\package.json` | The ZIP's SHA-256, and the size and SHA-256 of every file |
| `versions\<version>.kept-<date>\` | A replaced or outdated version's folder that had other files in it. The launcher never removes it |
| `selection.json` | The version Play starts and the one before it |
| `downloads\` | The ZIP while it is being downloaded and unpacked |

The launcher downloads the one ZIP the player was shown, from the author's release. Before the download it asks the list again and goes on only when the list still names exactly that file; an answer from earlier in the day isn't enough. Before unpacking it checks size and SHA-256 against the signed list and keeps the file locked until it's unpacked. ZIPs as common tools make them are fine: folder entries, timestamps and other harmless extra fields. Names that would leave the folder, repeat on Windows or aren't plain file names are refused, and so are links and encrypted entries. The new version is unpacked beside the installed ones and selected as the last step, so a failure or Cancel leaves the old one in place. Every new file is written through to the disk before that step. The current version and the one before are kept; leftovers of interrupted downloads and installs go when the next one starts. A lock file in the game's folder (`in-use.lock`) lets only one launcher at a time download, install, go back or play, also when two Windows users share a portable folder.

**Only what came from here is removed.** A repair and the clean-up after an update look at a version's whole folder first. If there is anything the record doesn't have, or no readable record, the folder is renamed and the page says where it is. The usual reason: a player started the author's program by hand once, and it keeps its game data and saves in its own folder then. A repair moves the old folder aside and removes it only when the new one is in place.

**What the PC needs:** when a version is offered, the launcher looks once per run at the processor and the graphics cards (`src/launcher/outside/machine.hpp`). If something the version needs is certainly missing, the page says what, and there is no download. If it can't be found out, the download stays possible and the log says so. An installed version isn't affected.

**Go back** checks the earlier version's files and selects it. The withdrawn versions of the last list are remembered (`outside-<game>-withdrawn`), so a broken version stays marked without a connection, and Go back never leads to one.

## The player's copy

The two known programs were made from the US discs of the PS3 games, version 01.00. Set up takes the unpacked game folder or a plain disc image (`.iso`), and the decrypted `EBOOT.ELF`, checks them and remembers where they are. It reads only: nothing is copied, moved or changed.

| Check | Rule |
| --- | --- |
| Folder | Holds `PS3_GAME`, or is `PS3_GAME` itself, on a local drive |
| `PS3_GAME/PARAM.SFO` | `TITLE_ID` is the program's; `VERSION` and `APP_VER`, each where present, are its version |
| `PS3_GAME/USRDIR` | Has the two `SPECIALWAD` files and the two large archives, none of them empty |
| Disc image | Plain, with the same `PARAM.SFO` and `SPECIALWAD` files inside, and everything below `PS3_GAME` completely in it. Read by `ps3_image.cpp` with the rules of the authors' own reader: ISO 9660, long names (Joliet), files in several parts. Any other image gets one answer, `image`, without a reason |
| `EBOOT.ELF` | A file of its own: in `PS3_GAME/USRDIR`, beside the image, or chosen. A complete 64-bit big-endian PowerPC executable whose entry and loaded parts have the layout of the one build the program was made from. Another version of the game has another layout |
| Paths | Reach the program unchanged: it reads its arguments in the system's code page and into short buffers. The launcher itself runs with UTF-8, so it asks Windows for the system's code page and converts there and back |

The layout numbers in `games.hpp` are the ones the authors publish with their projects. They describe the file; they aren't part of it. A SHA-256 can be added once an author names it.

**No instructions.** The page says that the program needs the decrypted `EBOOT.ELF` from the player's own copy. A player who doesn't have the right one gets one plain sentence and a button to the author's project page. No text names a tool, a key or a step, and a page test checks that in every language.

**Keys play no part.** The launcher never asks for a disc key, looks for one, reads, stores or logs one. An encrypted disc image is refused, and so is an encrypted executable. The page only says that an image is encrypted when that is certain: it starts with the list of its open areas, and the files outside them, whose first bytes are known, are all unreadable and look like random data. A decrypted image can still have the list; the authors' programs don't take it, so it gets the general sentence like every other image that can't be used.

## Play

Play checks everything again, then starts the program, and nothing else: no engine, profile or shell. Only a version whose entry in the list has a `server` gets that beside it.

1. **Withdrawn?** When the last answer of the list is an hour old, Play asks again, with a limit of a few seconds. If the list can't be reached, the game starts and the page says that it couldn't check. A withdrawn version starts only after a question, every time. The command needs the player's answer for exactly that version.
2. **The program's files:** each one has the recorded size and SHA-256. From its check until the game has ended it stays locked against writing, replacing and deleting. A file that another program has open right now isn't a damaged one: the page names it and asks for another try. Only when files stay unreadable for a minute is a repair offered.
3. **Nothing else:** any file or link in the program's folder that wasn't in the ZIP stops the start and is named. Windows would load a foreign library lying beside the program.
4. **The player's copy**, as at Set up.
5. **The saves folder:** no program file, library or link at its top, by name or by its first bytes. It is the program's working folder, and Windows looks there for a library it finds nowhere else. A file there that can't be read right now, for instance during a cloud sync, stops the start too, but the page only asks for another try. This and 3 are checked last, right before the start.

After damage found by 2, or after 3, the page offers **Repair**, which downloads the newest listed version and replaces the folder. When the cause goes away by itself, no repair is needed: opening the page, **Check for updates** and Play look at the files again.

- **Arguments:** `--game=`, `--eboot=` and `--data=` with the checked paths, then the settings. Each setting is one of a fixed list of values, so nothing the player or the page writes reaches the command line. A program without a frame limit option never gets one, and the setting isn't shown.
- **Environment:** inherited variables that would change what the program does are removed, by prefix (`launch.cpp`). Two variables put its graphics caches into `outside\<game>\cache`.
- **If the launcher itself crashes or is ended in the Task Manager,** Windows ends the game in the same moment, as with our own games. Otherwise a second start could use the same saves at the same time.
- **Saves:** `outside-saves\<game>` in the launcher's data folder, beside the installed versions. No download, update, Go back or repair touches it. When the player changes where the launcher keeps its data, the saves move along and are read back; the programs don't, they can be downloaded again, and neither do the two large files from the player's copy, which the program copies again. Without room for everything nothing is begun. Other saves of the same game at the new place are never overwritten or mixed: they are kept beside it as `<game>.kept-<date>-<time>`, and when that isn't possible, nothing moves. That change, like a restart, waits for a running game or download. It is the program's working folder as well, so a file it writes "beside itself" isn't lost either. The program copies some of the game's own files there, so the folder is never part of a support ZIP.
- **What the program adds to the player's folder:** the versions 0.8.2 and 0.5.2 unpack two small archives of the game beside the originals (`SPECIALWAD.SDAT.dec`, `SPECIALWADHDR.SDAT.dec`, 11 MB together) and create three empty folders there. They change nothing that is there. Until both files exist, the page says so. Show 15 since 0.9.0 (`copies_data: false`) adds no file, only the empty folders `game\BCUS00236_R\USRDIR`, seen with a fresh copy; then the page says nothing. The launcher itself writes nothing into the game folder.
- **With a disc image** the program reads the large files inside it, so nothing is copied, and the two points above and below don't apply. By its source it would create three empty folders three levels above `EBOOT.ELF`; the launcher sets the program's own `PS3_VFS_ROOT=vfs`, which puts them into the saves folder.
- **The first start** of a version without `copies_data: false` copies two of the game's large files (`MLBPS3_GD.WAD`, `MLBPS3_EXT.WAD`, about 10 GB together) beside the saves. The program's window doesn't show that. The page says so beforehand, and while it runs it shows how far the copying is, from the sizes of the files: nothing depends on what the program writes into its log. Without enough free space for what is still missing (also by another of these games that is just copying) and 1 GB more, nothing starts. The 1 GB is always asked for, also with a disc image: on a full drive a save that is being written can be lost. Stopping meanwhile needs an answer first; from its source, the program deletes a file of another size at the next start and copies it again.
- **Stop** asks the program to close its window and ends it after ten seconds. Closing the launcher asks first, as for our games.
- **Exit codes:** 0 is a normal end. 1 (memory), 2 (`EBOOT.ELF`) and 3 (the copy) are named only when the program also wrote a line that starts with `ERROR:`, because the game itself can end with these numbers later on. Everything else is an unexpected end, shown with its code and the author's name.
- **Discord:** with the launcher's setting on, Discord shows the game as it shows our own, plus the author in the picture's hover text: title and time since Play, no mode, no score. The launcher does that by itself; the program isn't asked or changed. `check-zip` names a program that mentions Discord, because then there would be two.
- **Logs:** the launcher writes the program's output to `outside\<game>\logs` and keeps the newest five.

**Save logs for support** on the game's page takes those logs and the launcher's own log through the usual redaction. Any value of exactly 32 hexadecimal digits, the shape of a disc key, is hidden as well. The program's folder, its `.ini` files, the saves and the player's copy are never read.

`tools/dev/outside_games_check.py` runs the whole way off screen with a made-up list, program and copy.

## Local server

Some games have a mode that once needed the publisher's servers. A program can bring a small server for it along. How it is started stands in the signed list, with each version (`server`), and in the record of the installed version, so a changed server needs no new launcher (`src/launcher/outside/local_server.hpp`):

~~~json
"server": {
 "program": "server/python/python.exe",
 "arguments": ["-B", "{program}/server/server.py", "--port", "{port}", "--profile-dir", "{progress}", "--roster-source", "{content}"],
 "ready": "/health",
 "game_arguments": ["--online", "--server-port={port}"],
 "content": ["items.xml"],
 "from_folder": ["-B", "{program}/server/read.py", "--dump", "{game}", "--out", "{content}"],
 "from_image": []
}
~~~

- **Words in braces** are filled in at the start: the program's folder, the player's game, the folders for content and progress, and two free ports (`{port}`, `{port2}`). Nothing from the player or the page gets in. The program has to be a file of the checked version. A field the launcher doesn't know is ignored; with a word it doesn't know, the game starts without the server.
- **Content:** what the server needs from the player's own copy is read once per version by its own program (`from_folder` or `from_image`), into `content-<version>`. The list decides which of the author's scripts start and which words they get, but it has no code of its own. `arguments` and `from_folder` start with `-B`, so that Python writes nothing beside the program, and a `.py` directly in the folder the server lies in (`{program}/server/…`). No word after that names a drive, a network place, a folder above or the program's folder, and `{game}` only stands after `--dump`. A disc image is read by the reader compiled into the launcher (`games.hpp`) or not at all: `from_image` is empty or `-B {read_image} {game} {content}`. The game gets `--online` and options with a port, such as `--server-port={port}`; everything else comes from the launcher itself. After reading, and again before the game starts, nothing foreign may lie beside the program. Launcher and tool have the same rules. An empty `from_image` means that this doesn't work from a disc image; the page then says that this mode needs the unpacked folder.
- **Progress** lies with the saves, in `outside-saves\<game>\local-server\progress`, never in the program's folder. So no update, Go back or repair touches it, and it moves along with the launcher's data. Before each start the launcher copies it to `progress-copies`, compares the copy byte for byte, and keeps the newest five that differ, and beyond them the newest one of each of the last seven days: the author's server may change a file at every login, so a few starts would otherwise push out everything older.
- **Start:** the game starts when the server answers its `ready` address with 200, from its own process, and only listens on `127.0.0.1`. Whatever goes wrong before that, the game starts without it, the page says so while the game runs, and the reason is in the log.
- **End:** one second after the game, so that its last request is written. The server runs in a job of its own, so the launcher ends exactly what it started, and Windows ends it if the launcher crashes.
- **Logs:** `server-<date>.log` beside the game's log, also the newest five.

## Games that aren't for players yet

`games.hpp` says for each game whether it is for players (`for_players`). A game whose author isn't ready stays out of a public build completely: no tile, no page, no command, no support ZIP, whatever the signed list says. Only a private test build (`--outside-all`) and a fixture build's test instance have it. A program test names the games players get, so that none slips in.

## The tile

Outside games stand among our own games in the order of the years, with the author's name. They have a page of their own (`outside-view.js`) and commands of their own (`outside_commands.cpp`), so nothing of it runs in our games' tiles. The page says who made the program and that the author supports it. It links to the author's project and issues page, and to the author's notes for the version it speaks of. A version with a local server is announced with one sentence, which names the author as well. The first download asks the player once, because another author's program will run with the player's rights. The page asks the signed list once per run when it is opened, and after that only on request. No tile has the author's or the publisher's artwork.

A signature proves that a download is the file that was checked. It doesn't prove that the program is free of faults.
