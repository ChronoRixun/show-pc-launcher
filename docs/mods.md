# Mod packs for MLB The Show 23 and 24

## Mod pack layout

Put `pack.json` at the root of the pack folder or ZIP. A ZIP may also contain
one top-level wrapper folder. The metadata fields `name`, `version`, `author` and
`description` are optional.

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

If `pack.json` has neither a `files` nor a `redirects` key, the launcher
automatically maps files whose top-level folder matches a folder in the
playable game. For example, put a translation at
`PS4/UI/FRONTEND/FRONTEND.LANG_EN` inside the pack to replace the file at
the same path in the game. The Mods page shows how many files it mapped.
Either key takes precedence over automatic mapping, including an empty
array. A pack that replaces nothing displays a notice on the Mods page
and is skipped at Play if it has zero entries.

An explicit `files` entry that does not match a stock file gets a warning
on the Mods page. For example, use `PS4/UI/FRONTEND/FRONTEND.LANG_EN`,
including the `PS4/` prefix. If all file entries miss and there are no
redirects, the page also shows the notice that the pack replaces nothing.
Play still passes those entries to the engine so packs can add new files.

Use relative paths with forward slashes. The launcher also accepts backslashes
in destination paths and converts them to forward slashes. Each path is limited to 480 UTF-8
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
launcher pins the manifest read-only until the engine and local server stop,
then removes it. The game engine serves the overlay on guest file reads.
Verify Files uses the original game files. Play skips an invalid
enabled pack as a whole, logs its name and reason, and shows a notice on the
game tile. On a supporting engine, Show 23 Match data hashes the selected
packs with overlay entries in load order. It omits skipped packs. Show 23
keeps its existing Match data format for legacy engines.

## Rosters

Put only files you authored in a roster pack. To reuse an original roster,
ship a `pack.json` redirect to the player's own copy. When you change or
remove a pack, the game downloads a fresh roster on the next Play. Friend
Match compares the effective rosters, so both players need the same roster
packs. Renaming a player can replace his face scan with a generic face, as
seen in Show 24.

### MLB The Show 23

Show 23 roster packs can replace `FRONTEND/STATS/ROSTER_LIVE.DAT`,
`FRONTEND/STATS/ROSTER.DAT` or `FRONTEND/STATS/ROSTER_MTO.DAT` through the
existing `files` and `redirects` entries.

An invalid or stale startup manifest uses stock. If an overlay source later
disappears, becomes unsafe or hides a roster behind a directory, the server
logs the affected source and serves stock for that roster.

Roster packs change the rosters for Exhibition, new Franchises (Current
Rosters) and new March to October saves. Existing saves keep their rosters,
and Diamond Dynasty uses its own card catalogue, so it isn't affected.

Use `FRONTEND/STATS/ROSTER_LIVE.DAT` for Exhibition and new Franchises
(Current Rosters), and `FRONTEND/STATS/ROSTER_MTO.DAT` for new March to
October saves. A `FRONTEND/STATS/ROSTER.DAT` pack currently has no confirmed
visible effect. The three files share one format, so a pack can map the same
source file to more than one of these paths.

| Mode | Roster used |
| --- | --- |
| Play Now > Exhibition | The active roster: the Live roster (`FRONTEND/STATS/ROSTER_LIVE.DAT`) the game gets from the local server at sign-in. A change applies after Play is restarted. |
| Franchise > Start New, Current Rosters | A copy of the active roster in the new save. Existing franchises keep their own copy. |
| Franchise > Start New, Default Rosters | The original rosters. A `FRONTEND/STATS/ROSTER.DAT` pack does not change them (partly verified). |
| March to October | `FRONTEND/STATS/ROSTER_MTO.DAT`, copied into the new save. |
| Road to the Show | Not verified yet. |
| Diamond Dynasty | Not affected. It uses the local server's card catalogue. |

To check a roster pack, close the game, press Play again and look at the
pregame lineup of an Exhibition game. Team Select is not a reliable check,
because the team logos are separate artwork. The local server's log,
`data\logs\server-console-*` in the game folder, shows a line like
`content LIVE_ROSTERS: <source> -> ...` when it serves a roster from a pack.

### MLB The Show 24

Replace both `FRONTEND/STATS/ROSTER.DAT` (Default) and
`FRONTEND/STATS/ROSTER_LIVE.DAT` (Live). The game reads the Default file
for the visible lineup, even when you load the Live Roster. A pack that
replaces only the Live file downloads but leaves the lineup stock.

To check a pack, start Play, then choose
**Settings > File Management > Load > Rosters > Live Roster**. Check the
lineup under **Create > Roster Control > Lineups**.

This was verified on game version 1.00. The local server also serves
`FRONTEND/STATS/ROSTER_MTO.DAT` and the injury roster file. Their effects
in-game are unverified. Show 24 roster packs need launcher 1.6.2 together with
Show 24 engine and server version 0.1.6-beta.3 or newer. Earlier launchers
use stock rosters in Show 24.

## Sharing rosters

In MLB The Show 23 and 24, a roster save holds the teams and players you saved
with the in-game roster editor. Open **Mods > Roster saves** and choose
**Install roster save…** to import a ZIP or a folder containing one or
more roster save folders. Keep each optional matching
`ROST….sce_sys` folder with its `ROST…` folder to carry over the name and
icon. If a slot already exists, **Install as a new copy** keeps both saves.

Use **Export…** to make a ZIP another player can install directly.
**Open folder** shows the save files. **Remove** moves the save and its
metadata to the Windows Recycle Bin. Close the game before removing a save.
If an interrupted install leaves only metadata, the row is marked
**Incomplete** and you can remove it or install the save again.

In game, go to **Settings > File Management > Load > Rosters > Saved Rosters**
and load the roster. Load it again each session. You can install while the
game is running. Reopen **Saved Rosters** to refresh the list. No confirmation
appears after loading: check a team’s lineup to see that it worked. Loading the
Live Roster afterwards replaces it with the stock roster.

Tested with saves made in the PC version only. Saves from a real PS4 or
other emulators are untested.

### Français

Dans MLB The Show 23 et 24, installez et partagez les sauvegardes depuis
**Mods > Sauvegardes d’effectifs**. Chargez l’effectif dans **Effectifs sauvegardés**
à chaque session. Aucune confirmation ne s’affiche : vérifiez la composition
d’une équipe. Charger ensuite l’effectif en direct le remplace par l’effectif d’origine.

### Español

En MLB The Show 23 y 24, instala y comparte las plantillas desde
**Mods > Plantillas guardadas**. Carga la plantilla desde **Plantillas guardadas**
en cada sesión. No aparece ninguna confirmación: comprueba la alineación
de un equipo. Cargar después la plantilla en vivo la sustituye por la plantilla original.

### Русский

В MLB The Show 23 и 24 устанавливайте сохранения и делитесь ими через
**Моды > Сохранённые составы**. Загружайте состав через **Сохранённые составы**
в каждом сеансе. Подтверждение не появляется: проверьте состав команды.
Последующая загрузка актуального состава заменяет его исходным составом.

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

For a nonempty overlay, Play gives the engine and the local server in Show 23
and Show 24 the same absolute path to the pinned manifest in `BB_MODS_MANIFEST`.
The engine reads the UTF-8 text
header `BBMODS1` followed by tab-separated `F` (pack file) or `R` (base
redirect) records with destination and source fields. An invalid manifest
is rejected as a whole with a diagnostic and the engine reads stock files.
If an individual source goes missing during use, that read falls back to the
stock file. With no overlay, Play leaves the variable unset for the engine
and sets it to an empty value for the local server in both games, which
serves stock. Older servers ignore the variable. The existing
`mod-overlay-v1` engine capability controls whether Play writes an overlay.
With a legacy engine, packs stay in the list and the Mods page directs
players to **Settings > Updates** for an engine and server update.
