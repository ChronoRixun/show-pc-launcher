# Privacy

The launcher does not send game paths, game files, saves, content packs or diagnostics. Diagnostics are displayed locally and can be copied to the clipboard.

After each MLB The Show 26 session, the launcher keeps a copy of your progress on this PC, in a folder of its own that Settings shows. The copies are never sent anywhere and never go into a support ZIP. Delete that folder to remove them.

**Save logs for support** creates a ZIP locally. Its README includes hardware, free space by drive letter, launcher data path length, Show 26 graphics settings and counts of installed and enabled mod packs. It can list the names, byte counts and UTC write times of recognized progress backups. The launcher never opens or copies the progress files. Pack names are included in `mods.txt` when settings files are selected. Skipped pack names in launcher logs become numbered labels. Personal fields in recognized log formats and non-loopback IPv4 and IPv6 addresses are masked. Review the ZIP before sharing it.

For MLB The Show 26, the ZIP can include a small list of the graphics your game has prepared to help us prepare them in advance for everyone, with no names, folders or game code.

| Address | When |
| --- | --- |
| `https://api.github.com/repos/ChronoRixun/show-pc-launcher/releases/latest` on Stable, or `https://api.github.com/repos/ChronoRixun/show-pc-launcher/releases?per_page=30` on Beta | Startup for tagged release builds, a channel change, or a player-requested update check |
| `https://releases.aethyrion.org/v1/<repository>.json` and `<repository>.json.sig` | Before each of the GitHub release checks listed here: the [signed release index](release-index.md) of the launcher, MLB The Show 20, 23, 24 and 26 repositories. Nothing is sent but the request. When it can't be used, the launcher asks `api.github.com` as listed |
| `https://releases.aethyrion.org/v1/outside-games.json` and `outside-games.json.sig` | For MLB The Show 15: when its page opens for the first time after a start, when the player chooses Check for updates or a download, and before Play when the last answer is over an hour old. It is our signed list of checked versions. Nothing is sent but the request |
| `https://github.com/kelvin-quida/mlb-15-recomp/releases/download/<tag>/<asset>` | The MLB The Show 15 program by Kelvin Quida, only after the player chooses Download, Update or Repair. The project's pages open in the default browser when the player chooses them |
| `https://github.com/ChronoRixun/show-pc-launcher/releases/download/<tag>/<asset>` | After the player approves an update. Assets are `launcher.json`, `SHA256SUMS.txt` and `show-pc-<version>-win64-native-portable.zip` |
| `https://api.github.com/repos/ChronoRixun/show23-pc/releases?per_page=30` | When the player chooses Check for updates: the MLB The Show 23 engine and server releases (`set-v<version>`) |
| `https://github.com/ChronoRixun/show23-pc/releases/download/set-v<version>/<asset>` | `set.json` after that check; the engine, server and profile ZIPs only after the player chooses Download |
| `https://api.github.com/repos/ChronoRixun/show24-pc/releases?per_page=30` | When the player chooses Check for updates: the MLB The Show 24 engine and server releases (`set-v<version>`) |
| `https://github.com/ChronoRixun/show24-pc/releases/download/set-v<version>/<asset>` | `set.json` after that check; the engine, server and profile ZIPs only after the player chooses Download |
| `https://release-assets.githubusercontent.com/…` and `https://objects.githubusercontent.com/…` | When GitHub redirects a release asset download |
| `https://github.com/ChronoRixun/show-pc-launcher/releases/tag/v<version>` | Opens the offered version's release page in the default browser when requested from the updater |
| `https://mlb23.theshow.com/apis/items.json?type=mlb_card&page=<n>` and the picture addresses that list names | Only when the player chooses Download special cards. The bundled server makes these requests, at least 750 ms apart, with a generic user agent and nothing about the player |

Release ZIPs of 32 MiB or larger use four parallel connections by default when the server supports byte ranges. Set `SHOW_PC_DOWNLOAD_CONNECTIONS` to a value from 1 to 8 before starting the launcher to change that. Smaller ZIPs and servers without range support use one connection. Interrupted downloads can continue when the server supports ranges and reports the same strong ETag and file size. The launcher checks each ZIP against its release SHA-256 before use and sets no bandwidth cap on release downloads.

With **Show what you're playing on Discord** on (the default), while a game runs the launcher sends the game's name, the time since Play, our art asset keys and two links (the releases page and the community invite) to the Discord desktop app on this PC over its local pipe. For a game by another author it also sends that author's name. When MLB The Show 26 reports a recognized mode during online Play, Discord also receives the mode label in your launcher language and uses the mode start time for its timer. The launcher sends no player or online name, game path, PC name, account or mod information and makes no network request of its own for this. The activity is cleared when the game ends, when the launcher closes, or as soon as the setting is turned off.

On the developer test page, head-to-head uses a direct connection to the other player's PC at the address the joiner typed or pasted and on the chosen port (3450 by default). The launchers exchange the match data parts (versions, hashes and counts, no paths), the player name and the launcher version. The game engines then talk to each other directly.

The public head-to-head beta pairs players and relays match data through `showpc.aethyrion.org`, with no ports to open on either player's PC.

With **Play online** on, the MLB The Show 24 local server contacts the same pairing service at `showpc.aethyrion.org:10030`. It checks the service's certificate against a fixed fingerprint. It sends the online name, a player ID made for that service, and the match data needed to pair players and record results. During online Play, the launcher checks abandoned-match status over loopback with the local server. With the switch off, the local server does not contact the pairing service.

The embedded interface uses `http://show-pc.invalid/` internally. CEF serves that origin from local files and native commands. The default browser and Windows handle their own networking, including certificate validation. Play starts the game's local server on this PC (MLB The Show 23 on 127.0.0.1, MLB The Show 24 on 127.0.0.24) and the game talks only to it. Use `-offline` at startup or enable **Offline mode** in **Settings > Launcher** and restart to disable the launcher's release contacts and the card import.
