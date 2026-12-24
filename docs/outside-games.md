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
     "sha256": "<64 lowercase hex>", "min_launcher": "1.9.16"}
   ],
   "withdrawn": ["0.4.9"]
  }
 ]
}
~~~

- Every object has exactly the fields shown, each once. At most 64 KiB, 32 games, 10 releases and 100 withdrawn versions per game.
- `game` and `repo` must both match the compiled-in pair, or the game isn't offered. A game this launcher doesn't know is ignored.
- `version` has three plain numbers, and `tag` is the version, with or without a `v`. `name` is one plain ZIP name. The launcher makes the address from these and the compiled-in repository, so the list has no addresses.
- `offered: false` switches a game off without a launcher release.
- `withdrawn` names versions that turned out to be broken. A player who has one is told, and is offered the newest listed version even when it's older. A version can't be listed and withdrawn at once.

The signature is Ed25519, with the release index's keys. It covers the line `show-pc-outside-games-v1` with its line break, followed by the exact bytes of the file. So a signed release index or test kit can't pass as this list, and this list can't pass as one of them.

The launcher checks the size, the signature, the format, the expiry by this PC's clock, and then the sequence, which must not be lower than the highest one seen (`outside-games-sequence`). After any failure nothing new is offered. Installed versions stay playable.

## Adding a version

1. The author says which release is ready for players.
2. Check the ZIP without starting it: its file list, a virus scan, no game files, no keys, licence texts.
3. Add the entry to the approved file by hand and compare the ZIP with it: `python tools/outside-games.py check-zip --approved approved.json --game <key> --version <version> <file.zip>`.
4. `python tools/outside-games.py build`, `sign` and `verify`. The tool never reads GitHub's release list, so nothing is added by itself.

There is no upload command yet, because outside games are switched off. The list expires after 14 days, like the release index.

A signature proves that a download is the file that was checked. It doesn't prove that the program is free of faults.
