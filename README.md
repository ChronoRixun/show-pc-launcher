# show-pc launcher

A Windows launcher for PC ports of MLB The Show games. Play your own copies of **MLB The Show 20**, **21**, **22**, **23** and **24** (PS4) and **MLB The Show 26** (PS5) on PC, plus **International Classic**, our edition of Show 24 with 16 national teams. Each game has its own tile. The launcher sets each game up from your own game files and starts a native game engine. Games with Diamond Dynasty also use a local server. It is an unofficial, non-commercial fan project. It is not affiliated with or endorsed by Sony Interactive Entertainment, San Diego Studio, Major League Baseball or the MLB Players Association. The launcher never downloads or distributes game files: you need your own copy of each game you play.

Download [Stable](https://github.com/ChronoRixun/show-pc-launcher/releases/latest) for regular play. To try the launcher beta after installation, open **Settings > Launcher**, set **Update channel** to **Beta** and choose **Check for updates**. Choose **Update** and **Restart now** when offered.

<a href="https://recomplauncher.com/game/show-pc-launcher"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

Read [Known limits](#known-limits) before you start.

## What you need

- Windows 10 or 11, 64-bit. Linux and Steam Deck are experimental: see [Known limits](#known-limits).
- A graphics card with Vulkan support and current drivers.
- Your own, legally obtained copy of each game you want to play. See [Games](#games) for what each one takes.
- For MLB The Show 23 from a package file: an unpacker program of your own (`orbis-unpkg.exe` or `ps4-pkg-tool.exe`) and about 60 GB of free disk space for the unpacked copy.

## Install

1. Download the Stable launcher ZIP from the [Releases page](https://github.com/ChronoRixun/show-pc-launcher/releases/latest): `show-pc-VERSION.zip` if the release has it, otherwise `show-pc-VERSION-win64-native-portable.zip` (VERSION is the release number). Both hold the same files; the first extracts to a folder with a shorter name.
2. Extract the whole ZIP to a short folder such as `C:\show-pc`, with `show-pc.exe` and the `show-pc` folder next to each other. A long path can make MLB The Show 26 Prepare fail.
3. Run `show-pc.exe`.
4. Pick a game and choose **Set up**. Follow the prompts for that game.
5. If the game page offers **Download engine and server**, choose it. If you see **Install engine and server** instead, choose that.
6. Press **Play**.

The launcher offers updates in the bar at the top of its window (**Update**).

## Games

### MLB The Show 20

PS4 (`CUSA17357`), version 1.00 as an unpacked folder; the 1.08 update folder is optional, and Play uses the 1.00 base. Show 20 has its own engine and server set. **Manage updates** on its page shows the updates. [Show 20 details](docs/player-guide.md#mlb-the-show-20).

### MLB The Show 21

PS4 (`CUSA25016`), version 1.00 as an unpacked folder. Stable offers offline Exhibition. For solo Diamond Dynasty, use the Beta launcher and [choose Beta for Show 21](docs/player-guide.md#updates). [Show 21 details](https://github.com/ChronoRixun/show21-pc#readme).

### MLB The Show 22

PS4 (`CUSA29733`), version 1.00 as an unpacked folder. Stable offers offline Exhibition. For solo Diamond Dynasty, use the Beta launcher and [choose Beta for Show 22](docs/player-guide.md#updates). [Show 22 details](https://github.com/ChronoRixun/show22-pc#readme).

### MLB The Show 23

PS4 (`CUSA35521`), version 1.00: an unpacked folder, or a package file plus your own unpacker. The 1.21 update is optional; with it, most special-card pictures come from it. [Show 23 details](docs/player-guide.md#mlb-the-show-23).

### MLB The Show 24

PS4 (`CUSA43942`), version 1.00 as an unpacked folder; the 1.21 update folder is optional, and package files are not offered yet. Its engine and server are not in the launcher download; after setup, choose **Download engine and server** on the game's page. [Show 24 details](docs/player-guide.md#mlb-the-show-24).

### International Classic (MLB The Show 24)

An unofficial edition of MLB The Show 24 with 16 national teams. Stable offers offline Exhibition. Beta adds a tournament against the computer. It has its own tile, install, settings, saves and **Mods** page. You need your own unpacked version 1.00 folder of MLB The Show 24 (`CUSA43942`), which stays unchanged. [International Classic details](https://github.com/ChronoRixun/show24IC-pc#readme).

### MLB The Show 26

PS5 (`PPSA30630`), version `01.018.000`: your own app0 folder. The launcher downloads, verifies and prepares the package in its data folder. [Show 26 details](docs/player-guide.md#mlb-the-show-26) and [Show 26 setup and package details](docs/show26.md).

## Mods

Set up MLB The Show 23, 24, International Classic or 26 with a version that supports mods, close the game, open its **Mods** page and choose **Add mod (.zip)** or **Add mod folder**. Packs lower in the list win when they replace the same path, and changes apply at the next Play. Never include the game's files in a shared pack. See [pack format and examples](docs/mods.md).

## Help

For help and news, join [The Show PC Community on Discord](https://discord.gg/uJ729Q9TYJ). To share logs, use **Support > Save logs for support** in the launcher. For reproducible bugs, use the [GitHub issue form](https://github.com/ChronoRixun/show-pc-launcher/issues/new/choose) with what you did, what happened and the newest logs. Never post game files, keys or accounts.

### Known limits

- Frame rate: menus run smoothly, but games have small stutters and do not hold a steady 60 frames a second.
- A small number of MLB The Show 23 special cards are left out of the import because they can't be matched to a player in the game's roster.
- MLB The Show 24: no Marketplace listings or Storylines. Online play is in beta: see [Show 24 online play](docs/player-guide.md#show-24-online-play-beta). Play runs 1.00 and Set up takes unpacked folders.
- Linux and Steam Deck, through Proton, are experimental for MLB The Show 20, 21, 22, 23 and 24. So far, we have reports from two Linux PCs with NVIDIA cards, both for MLB The Show 24: a few innings of Exhibition on one, and several Road to the Show games on the other, with an occasional freeze. There are no player reports yet for the other games, the Steam Deck or AMD cards on Linux. MLB The Show 26 is Windows only.
- The game engines target 64-bit Windows. Trophy tracking is off in this release.
- You need your own legally obtained copy of each game. Nothing here contains game files or card art.

## Build from source

Build requirements, commands, tile art and packaging: [docs/building.md](docs/building.md).

## Privacy

The launcher does not send game paths, game files, saves, content packs or diagnostics. See [docs/privacy.md](docs/privacy.md) for the addresses it contacts and when.

## Legal

This is an unofficial fan project. See [docs/legal.md](docs/legal.md) for the full disclaimer and [LEGAL.md](LEGAL.md) for the project's content rules.

## Credits

Engine, server and bundled third-party notices: [docs/credits.md](docs/credits.md).

## Licence

The launcher is licensed under the [GNU General Public License v3.0](LICENSE). The interface bundles Oswald under the [SIL Open Font License 1.1](src/launcher-ui/assets/fonts/OFL.txt). The game engine and the server are separate programs under their own licences.
