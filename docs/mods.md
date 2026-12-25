# Mod packs for MLB The Show 23, 24, International Classic and 26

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

### The `game` key

`pack.json` may name the game the pack belongs to: `show20`, `show23`,
`show24`, `show24intl` or `show26`. The launcher compares it with the game whose Mods page
opens the pack.

- On MLB The Show 26 and International Classic the key is required. A pack
  without it, or one naming another game, is refused and the message says so.
- On MLB The Show 23 and 24 a pack that names another game is refused, and the
  message names both games. A pack without the key is still accepted, so packs
  made before the key existed keep working. The same check applies when a pack
  is imported, listed, enabled, or revalidated before Play; a pack already in
  the list shows the message and a play skips it whole.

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
array. A pack with no entries displays the notice that it replaces nothing
on the Mods page, and Play skips it.

An explicit `files` entry that does not match a stock file is listed on the
Mods page under one folded line that says how many files the pack adds. The
line lists every path that does not match, and its **Copy list** button copies
them one per line for a report. For
example, use `PS4/UI/FRONTEND/FRONTEND.LANG_EN`, including the `PS4/` prefix.
Play still passes those entries to the engine so packs can add new files. The
notice that a pack replaces nothing is for a pack with no entries at all,
which Play does not pass to the engine.

Use relative paths with forward slashes. The launcher also accepts backslashes
in destination paths and converts them to forward slashes. Each path is limited to 480 UTF-8
bytes, including the installed pack name for a file source; for a folder entry,
every file below it must also keep its destination path within that limit. Absolute paths,
parent components, Windows device names, alternate streams, names ending in a
dot or space, links and case-insensitive duplicate destinations within one pack
are refused.

Mod packs may only replace game data. Game paths, including for files inside a
folder entry, cannot end in `.prx`, `.sprx`, `.dll`, `.exe`, `.elf` or `.self`,
contain a component named `eboot.bin`, `sce_module` or `sce_modules`, or start
with `libs`, `fakelib` or `sce_sys` as the first component. Show 26 also reserves
`FILELIST_PS5.BIN` at the top level. These checks ignore case. A single file
cannot replace a game folder. At Play, every pack file the overlay uses must
be readable, including files inside folder entries.

A folder entry may not contain, or be contained in, another entry of the same
pack. A pack may contain up to 32,768 files
and folders, 16 GiB in total and 8 GiB per file (4 GiB per file in launchers up to
1.9.16-beta.5, which refuse a larger one). `pack.json` is limited to 4 MiB
and the combined enabled overlay to 4,096 entries; a folder entry counts as one
entry. An import needs room for the unpacked pack plus 1 GiB on the drive with the
mods folder; that is checked before anything is written, and the ZIP or folder it
comes from stays where it is. The page shows how far a large pack is. Make a ZIP
larger than 2 GiB with 7-Zip or Windows, or add the folder: the launcher can't open
most compressed ZIPs between 2 and 4 GiB that Python wrote. The Mods
page reports validation errors, including sources missing from the selected game's
playable base.

### ZIP files

Names inside a ZIP may use UTF-8 (the ZIP's UTF-8 flag), an Info-ZIP Unicode Path
field, or the old DOS code page (CP437) that WinRAR, 7-Zip and Windows use when a
name has no characters outside that code page. A name that is already valid UTF-8
is kept. Backslashes between folders, as Windows PowerShell 5.1 writes them, count
as `/`. All path checks above apply to the decoded name. Folders in a mod ZIP
whose names differ only in case are merged into one, as Windows treats them as the
same folder. Two files whose paths differ only in case, and a file and a folder
with the same name, are refused. When a name can't be used, the Mods page names
the entry.

A mod ZIP may be protected with a password using WinZip AES encryption (AES-128,
AES-192 or AES-256, as 7-Zip and WinRAR write it). **Add mod (.zip)** asks for the
password when an entry is encrypted; one password unlocks all of them. The launcher
checks each encrypted file's authentication code before it unpacks anything, keeps
the password in memory for that import only, and never stores or logs it. Old
ZipCrypto encryption is refused because it is not safe: re-zip with AES-256 in
7-Zip or WinRAR. Roster save ZIPs can't be password-protected.

### The Korean translation of MLB The Show 26

**Add mod (.zip)** on the MLB The Show 26 **Mods** page also takes the ZIP of the Korean PS5
community translation, version 066 (`MLB26_KR_066_FINAL.zip`), although it has no `pack.json`. The
launcher recognises it by the SHA-256 of its `manifest.json` and runs `tools/korean26.py` of the
installed Show 26 package, which makes a pack from the ZIP and your own game folder. The game folder
is only read, and the scripts in the ZIP are never run. You need an original, unpatched game folder
and about 3 GB of free space. The finished pack contains parts of the game: don't share it. The first
Show 26 package with this tool is 0.1.16-beta.1; the Stable 0.1.16 does not have it.

- The password protects the ZIP file. After import the pack is stored unencrypted on this PC.
- ZIP passwords protect the files' contents; file names inside the ZIP stay visible.
- The launcher clears the password from its own memory after import; it can't guarantee the browser component's copies are wiped immediately.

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

The launcher can only tell that a game is running when it was started from the launcher; close a game started another way before removing or switching saves.

In MLB The Show 23 and 24, a roster save holds the teams and players you saved
with the in-game roster editor. Open **Mods > Roster saves** and choose
**Install roster save…** to import a ZIP or folder containing one or more saves.
Each `ROST<16 hex digits>` folder must contain only `SAVE_000.dat` (at most 8 MiB).
The optional `.sce_sys` sibling must contain `param.bin` (exactly 1,328 bytes)
and may contain `icon0.png` (at most 1 MiB). Subfolders and other files are refused.
Names are accepted without regard to case and written in the engine’s standard case.
Payload-only saves are supported.

Keep each optional matching `ROST….sce_sys` folder with its `ROST…` folder
so the title and icon travel with the save. A name clash offers **Install as a
new copy**, which preserves the existing save and gives the incoming pair a new slot.

- **Show 23:** keep several saves installed and pick one from the list in
  **Saved Rosters**. The list uses the titles from the saves. This chooser needs
  Show 23 engine 0.2.15 or newer. Show 23 has no inactive folder.
- **Show 24:** only the **Active** save is visible to the game. Other saves are
  **Inactive**. Choose **Make active** to park the current save and activate the
  selected one, or **Make inactive** to park a save. With no active save, an
  import becomes active. Otherwise, installation offers **Make it active** or
  **Keep the current one active**. For a batch, the first imported save becomes
  active and the others stay inactive. If saves were copied in manually and
  several are active, the list says so; choose **Make active** on one to park
  the others.

Use **Export…** on either an active or inactive save to make an installable ZIP.
**Open save folder** shows its files. **Remove** asks for confirmation and moves the
payload and metadata together to the Windows Recycle Bin. If Windows refuses,
the pair is restored and an error explains how to remove it manually. The Windows
Shell’s Recycle Bin takes only paths shorter than 260 characters. Remove checks every
path first, and a save whose path is too long keeps its files and gets its own error.
For a normal save that happens from an install folder path of 128 characters for Show 24's
inactive saves, and from 134 for active saves. Close the game before removing
any save or changing Show 24's active save. Show 23 imports and explicitly inactive
Show 24 imports remain available while playing. When Show 24 is running, choose
**Keep the current one active** to import without changing the game’s save.

In game, go to **Settings > File Management > Load > Rosters > Saved Rosters**.
Show 23 lets you pick a save. Show 24 loads the active save without a chooser.
No confirmation appears: check a team’s lineup to see that it worked. Load the
roster again each session. Loading the Live Roster afterwards replaces it with
the stock roster. Reopen **Saved Rosters** to refresh Show 23's list.

Show 23 saves are under `data/profiles/default/engine/user/savedata/1/CUSA35521`.
Show 24's active save is under `data/profiles/default/engine/user/savedata/1/CUSA43942`;
inactive pairs are under `data/profiles/default/engine/roster-saves-inactive/CUSA43942`,
outside the game's savedata. The launcher finishes interrupted moves when listing
Show 24 saves or before Play. Stale import staging is cleaned on the next import.
Metadata without a payload is marked **Incomplete** and can be removed or safely
replaced by reinstalling the same slot. Conflicting external edits are reported
instead of overwriting or merging saves.

Replacing **Incomplete** metadata keeps the old metadata as a backup until the new
pair is in place, then moves it to the Recycle Bin. If Windows refuses, the backup
stays in the save folder and the list names it. If an interrupted replacement
can be neither finished nor undone, the list names its journal file, backup folder
and any pending publish record.
When the new save is gone, **Restore backup and discard journal** asks for
confirmation, returns the backup to its original name and deletes the journal;
nothing else changes. Only NTFS keeps folder IDs stable when a folder moves; on
FAT32, exFAT and ReFS drives (including Dev Drive), recovery relies on the unique
names of these folders.

Tested with saves made in the PC version only. Saves from a real PS4 or other
emulators are untested. Keep shared saves and game content out of this repository.

### Français

Dans MLB The Show 23 et 24, utilisez **Mods > Sauvegardes d’effectifs** pour
installer, exporter ou supprimer une sauvegarde avec sa confirmation.
**Show 23** conserve plusieurs sauvegardes : choisissez-en une dans la liste
**Effectifs sauvegardés** (moteur 0.2.15 ou ultérieur). Les titres permettent
de les reconnaître. Il n’y a pas de dossier inactif.
**Show 24** charge uniquement l’effectif **Actif**, sans liste de choix.
Les sauvegardes **Inactives** sont rangées hors du dossier du jeu. **Activer**
met l’effectif actuel de côté ; **Désactiver** le rend inactif. À l’installation,
choisissez **Activer ce nouvel effectif** ou **Garder l’effectif actuel actif**.
Sans effectif actif, le nouvel import est activé. Pour un lot, seul le premier
est activé. Si plusieurs sont actifs après une copie manuelle, activez-en un
pour mettre les autres de côté. Exportation et suppression fonctionnent dans les
deux états ; la suppression utilise la Corbeille. Si Windows refuse, les deux
dossiers sont conservés ; ouvrez le dossier pour supprimer la sauvegarde manuellement.
Les chemins très longs peuvent dépasser les limites de la Corbeille Windows. Fermez le jeu avant de changer
l’effectif actif ou de supprimer une sauvegarde. L’import inactif reste possible
pendant le jeu. Une collision de nom permet de conserver une nouvelle copie.

Rechargez l’effectif dans **Effectifs sauvegardés** à chaque session.
Aucune confirmation ne s’affiche : vérifiez la composition d’une équipe.
Charger ensuite l’effectif en direct le remplace par l’effectif d’origine.
Rouvrez la liste de Show 23 pour l’actualiser. Les déplacements interrompus sont
récupérés ; une sauvegarde incomplète peut être réinstallée ou supprimée.

### Español

En MLB The Show 23 y 24, usa **Mods > Plantillas guardadas** para instalar,
exportar o eliminar una plantilla con confirmación. **Show 23** conserva varias:
elígela por su título en la lista de **Plantillas guardadas** (motor 0.2.15 o
posterior). No usa una carpeta de plantillas inactivas.
**Show 24** carga solo la plantilla **Activa**, sin selector. Las **Inactivas**
se guardan fuera de la carpeta de partidas del juego. **Activar** guarda la
actual aparte; **Desactivar** la vuelve inactiva. Al instalar, elige **Activar
esta plantilla** o **Mantener activa la actual**. Si no hay ninguna activa,
se activa la importada. En un lote, solo se activa la primera. Si una copia
manual deja varias activas, activa una para guardar las demás aparte.
Puedes exportar o eliminar ambos estados; eliminar usa la Papelera de reciclaje.
Si Windows lo rechaza, se conservan ambas carpetas; abre la carpeta para eliminar
la plantilla manualmente. Las rutas muy largas pueden superar los límites de la Papelera.
Cierra el juego antes de cambiar la activa o eliminar una plantilla. Puedes
importar una inactiva mientras juegas. Ante un nombre repetido, puedes instalar
una copia nueva sin sobrescribir la anterior.

Carga la plantilla desde **Plantillas guardadas** en cada sesión. No aparece
ninguna confirmación: comprueba la alineación de un equipo. Cargar después la
plantilla en vivo la sustituye por la plantilla original. Vuelve a abrir la lista
de Show 23 para actualizarla. Los traslados interrumpidos se recuperan; puedes
reinstalar o eliminar una plantilla incompleta.

### Русский

В MLB The Show 23 и 24 используйте **Моды > Сохранённые составы** для установки,
экспорта и удаления с подтверждением. **Show 23** хранит несколько сохранений:
выбирайте нужное по названию из списка **Сохранённые составы** (движок 0.2.15
или новее). Отдельной папки неактивных сохранений нет.
**Show 24** загружает только **Активный** состав без выбора. **Неактивные**
сохранения хранятся вне игровой папки сохранений. **Сделать активным** переносит
текущий состав отдельно; **Сделать неактивным** убирает его из игры. При установке
выберите **Активировать новый состав** или **Оставить текущий активным**.
Если активного нет, импортируемый станет активным. При импорте нескольких
активируется только первое сохранение. Если ручное копирование оставило несколько
активных, активируйте одно, чтобы перенести остальные отдельно. Экспорт и удаление
работают в обоих состояниях; удаление перемещает файлы в Корзину. Если Windows
отказывает, обе папки сохраняются; откройте папку для удаления вручную. Очень
длинные пути могут превышать ограничения Корзины Windows. Закройте игру
перед сменой активного состава или удалением. Импорт неактивного доступен во время
игры. При совпадении имени можно установить новую копию без замены старой.

Загружайте состав через **Сохранённые составы** в каждом сеансе. Подтверждение
не появляется: проверьте состав команды. Последующая загрузка актуального состава
заменяет его исходным составом. Для обновления списка Show 23 откройте его заново.
Прерванные переносы восстанавливаются; неполное сохранение можно переустановить
или удалить.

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
players to the game’s **Settings > Updates** for an engine and server update.

### Folder entries and the Show 24 face import

Show 24 sets can also declare `mod-folder-files-v1` and `face-import-v1`.
The launcher records `"mod_folder_files_v1": true` in both the emulator and
server part manifests. It records `"face_import_v1": true` in the server part
manifest. Declare `mod-folder-files-v1` only together with `mod-overlay-v1`,
and only when both the engine and the server accept the folder record. An
engine without it rejects the whole manifest.

With `mod-folder-files-v1`, an `F` record can name a pack folder instead of a
file. Write it as a normal `files` entry whose `source` is a folder inside the
pack:

```json
{
  "files": [
    {
      "path": "PS4/CHARACTERS/HEADS",
      "source": "heads"
    }
  ]
}
```

The destination must be a folder of the playable base. The engine and server
read the folder like a folder redirect: the pack's files replace stock files
below the destination (a file at `heads/team/face.bin` has the game path
`PS4/CHARACTERS/HEADS/team/face.bin`), and stock files fill in the rest. When
two records cover the same file, the later record wins, so a later pack
overrides an earlier one. A folder entry counts as one overlay entry, but the
pack's own limits of 32,768 files, 16 GiB in total and 8 GiB per file still
apply to every file it holds. Every file inside the folder needs a safe game
path of at most 480 UTF-8 bytes, and a folder entry may not contain, or be
contained in, another entry of the same pack. Two different packs may overlap;
load order decides.

Folder entries for player packs need the MLB The Show 24 Beta engine and
server set `set-v0.1.8-beta.4` or newer, which declares
`mod-folder-files-v1`. On an older set, and for MLB The Show 20, 23 and 26,
the launcher refuses the pack or skips it at Play with a message that asks for
the newer engine; a folder entry is never written to an engine that would
reject the whole manifest. Before the first Play of a new MLB The Show 24 install
there is no installed engine to check yet, so the pack installs and Play decides.
The face import below uses the same kind of record
for its heads folder.

With `face-import-v1`, the Mods page offers **Import faces** for an install
whose Setup recorded the 1.21 update. With the local server stopped, and
under the same activity lock as a card import, the launcher runs
`python -B -X utf8 -u olserver.py import-faces --install <install> --out <folder> --server-version <version>`
from the server part, with the installed server part's version, which the
report records. The server reads the 1.00 and 1.21 folders from the
install's game record. The output goes to a staging folder inside the mods
folder, whose name starts with `.faces-`. The server prints
`faces: copied N/M` while it copies and `faces: done` when it finishes.
Exit code 0 means the pack is written. Exit code 1 means the server refused,
and `report.json` holds only `"ok": false` and a `reason` the page shows.
Other exit codes are errors without a report. The launcher never passes a
roster source, so the server uses the base rosters and the report records
`"roster_source": "base"`. The
launcher checks `report.json` and the files against its digests, then
publishes the result as `_builtin-faces-121`. The load order always keeps
that pack first, so player packs override single faces. Imports never use
that name, and the **Remove** button does not apply to it. The face import
panel has its own **Remove**.

Before each Play, the launcher checks that each new player's head files are
present and that the three roster files match their digest. It also checks
that the game record, the installed server version and the roster source
still match the import. If a check fails, the runtime lacks
`mod-folder-files-v1` or another enabled pack replaces a roster file, Play
skips the whole face pack and says why. The face pack is never used in part.

## International Classic

Add `"game": "show24intl"` to an International Classic pack's `pack.json`.
Use International Classic's **Mods** page to manage packs and their order under
its install's `data/mods` folder. Show 24 keeps its own packs and order. The
International Classic page manages content packs only.

Play loads the edition's generated pack first, then your enabled packs in the
order shown on the Mods page. Later records take priority. The total limit is
4,096 records, including the records the installed edition builds. If the
enabled packs exceed the remaining space, turn off a pack before trying Play again.

The Mods page warns when a pack targets an edition-built file. Replacing
rosters, shields or uniforms can change how the 16 teams look or play. Remove
the pack to restore the edition's files. The page also counts entries for the
six protected menu files. Play skips those entries and uses International
Classic's verified menu files.

See the edition's modding guide for the team slots, generated files, roster rules
and the protected menu files. [International Classic modding guide](https://github.com/ChronoRixun/show24IC-pc/blob/main/docs/MODDING.md).

## MLB The Show 26

Show 26 packs live in `data/mods` under the install folder, which is
`data/games/show26/data/mods` under the launcher's data folder (for example
`%LOCALAPPDATA%\show-pc\data\games\show26\data\mods`, or beside `show-pc.exe`
in a portable install). The Mods page writes and reads that folder. A pack's
redirects and added files are validated against the PS5 app0 folder recorded at
**Set up**.

The Mods page appears only when the selected Show 26 package declares
`mod-overlay-v1` in its `--capabilities` answer. A package that does not list
the capability, or lists no capability list at all, has no Mods page and no
overlay; this is not decided by a version number. When the page is open, each
`pack.json` must name `"game": "show26"` (see above).

Show 26 reads file (`F`) and base-redirect (`R`) records. It does not read
folder entries: a folder entry is refused when the pack is added and skipped
when Play revalidates an existing pack, with a message that says Show 26 does
not read them. A redirect whose source is a whole folder still merges that
folder as it does on the other games.

Play revalidates the enabled packs in load order, writes the engine's
`BBMODS1` manifest inside the Show 26 `data/mods` folder, pins it read-only,
and gives the path in `BB_MODS_MANIFEST` to `play26.py`, the game and the local
server. With no enabled pack that applies, the variable is left unset. The
launcher removes the manifest once the game and the server have stopped. An
invalid enabled pack is skipped whole with its name and reason, which the Play
page shows. Play is refused while a pack import is running.

On Show 26 the launcher has no roster-saves page and no roster warning, and it
does no Match data hashing and no online gating for packs; the Mods page lists
packs only. Packs can still replace the roster files
`FRONTEND/STATS/PLAYERS.BIN`, `ROSTERS.BIN` and `STATS.BIN` and their live
versions `PLAYERS_LIVE.BIN`, `ROSTERS_LIVE.BIN` and `STATS_LIVE.BIN` (these sit
at the top of the app0 folder, without a `PS5/` prefix), like any other game file.
