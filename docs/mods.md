# Mod packs for MLB The Show 23 and 24

Put `pack.json` at the root of the pack folder or ZIP. A ZIP may also contain
one top-level wrapper folder. The metadata fields `name`, `version`, `author` and
`description` are optional. Existing metadata-only packs still import and appear
in the load order.

```json
{
  "name": "Cuba uniforms for Boston",
  "version": "1.0",
  "redirects": [
    {
      "path": "PS4/UNIFORMS/AL/BOS/HOME",
      "source": "PS4/UNIFORMS/WBC/POOL1/CUB/HOME"
    },
    {
      "path": "PS4/UNIFORMS/AL/BOS/AWAY",
      "source": "PS4/UNIFORMS/WBC/POOL1/CUB/AWAY"
    }
  ]
}
```

This example uses the assets present in The Show 23. A redirect's `path` and
`source` are both relative to the game's app0 folder. The source can be a
file or a directory. A directory redirect merges the source into the
destination. Source files override matching stock files, and children missing
from the source fall back to the stock destination. A later entry can
override an individual child. Redirects read the player's original files
directly. Share the JSON alone when a pack only contains redirects.

To ship your own translated text or artwork, put the files inside the pack
and add a `files` array. Each entry has the game-relative `path` and the
pack-relative `source`. For example, `"files": [{"path": "PS4/text.bin",
"source": "es/text.bin"}]` serves the file you authored at `es/text.bin`
in place of the requested game asset. Use the filename and file format the game
expects. Never publish the game's original files inside a mod.

Use forward slashes and relative paths. Each path is limited to 480 UTF-8
bytes, including the installed pack name for a file source. Absolute paths,
parent components, Windows device names, links and case-insensitive duplicate
destinations within one pack are refused. A pack may contain up to 32,768 files
and folders, 16 GiB in total and 4 GiB per file. `pack.json` is limited to 4 MiB
and the combined enabled overlay to 4,096 entries. ZIP import reserves 1 GiB of
space beyond the expanded contents. The Mods page reports validation errors,
including sources missing from the selected game's playable base.

With a supporting engine, Play revalidates enabled packs in load order and writes the
engine's `BBMODS1` manifest inside this game's `data/mods` folder. File sources
use a path relative to that folder, and redirects use the playable base. The
launcher pins the manifest read-only for the game session and removes it at
the end. The game engine serves the overlay on guest file reads. The local
server and Verify Files use the original game files. Play skips an invalid
enabled pack as a whole, logs its name and reason, and shows a notice on the
game tile. On a supporting engine, Show 23 Match data hashes the selected
packs with overlay entries in load order. It omits skipped packs. Show 23
keeps its existing Match data format for legacy engines.

## Runtime sets

In the release's schema 1 `set.json` for either game, publish these top-level
fields alongside the existing fields when the emulator ZIP includes the
`BBMODS1` overlay reader:

```json
{
  "min_launcher": "1.5.0",
  "capabilities": ["mod-overlay-v1"]
}
```

Use the exact capability name and a minimum launcher version of 1.5.0 or
later. Declare it on each eligible set, including one that reuses an eligible
emulator ZIP. Use `--mod-overlay --min-launcher 1.5.0` with
`tools/package-runtime.py` to generate the index and its checksum. The
launcher writes `"mod_overlay_v1": true` into the assembled
emulator part manifest and keeps it with that runtime through install,
repair and restore.

For a nonempty overlay, Play sets `BB_MODS_MANIFEST` to the absolute path of
the pinned manifest for the engine process. The engine reads the UTF-8 text
header `BBMODS1` followed by tab-separated `F` (pack file) or `R` (base
redirect) records with destination and source fields. An invalid manifest
is rejected as a whole with a diagnostic and the engine reads stock files.
If an individual source goes missing during use, that read falls back to the
stock file. A set without the
capability plays without an overlay file, environment variable or extra
argument. Packs stay in the list and the Mods page directs players to
**Settings > Updates** for an engine and server update.
