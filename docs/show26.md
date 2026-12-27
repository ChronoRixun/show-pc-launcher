# MLB The Show 26

Choose **Set up**, select your PS5 app0 folder for `PPSA30630` version `01.018.000` (choose it, or type or paste its path), and choose **Continue**. The launcher first checks the game folder. It downloads a package as needed, verifies it, and runs its `prepare26.py` against the dump in place. To point Setup at an extracted package, open **Use a package folder you already have** and choose a trusted package.

**Set up** shows a warning above **Continue** when the launcher's data folder path is longer than 80 characters (counted on the plain path, without a long-path prefix). Prepare copies files about 160 characters below the data root, and Windows without long paths stops at 259, so a deeper folder can make Prepare fail with a file-not-found error. The warning names the folder to move: for a portable launcher, the folder that holds `show-pc.exe`; otherwise, the data folder. Close the launcher, move the whole launcher folder to a short path such as `C:\show-pc`, and start it from there. The warning does not block Set up.

**MLB The Show 26 > Settings > Updates** shows the confirmed package version, available downloads and space used by kept versions. Show 26 follows the launcher's Stable or Beta channel by default and supports its own setting. Choose **Set up > Updates > Update channel** on the Show 26 page to start with Beta.

The **Cards** panel offers **Download special cards**. With a package that supports card checks, **Update cards** asks before refreshing the list after a complete download. The refresh downloads only the pictures it needs. **Verify card files** checks the local files offline. Use **Repair** in a managed install when the check finds that only the game's copies of the pictures need rebuilding.

If the local server reports a problem with the imported card list during online Play, the Show 26 tile explains what happened. The notice stays until an online Play of that install starts its server without the problem, a card import succeeds, or you restart the launcher.

## Multipart updates

Starting with launcher 1.4.0 and package 0.1.7, **Download** fetches the missing package parts. Choose **Update** to prepare the new version. The launcher keeps the old set available while the update is pending. Start the game and reach the interactive title menu to confirm the trial. When the new package has a different server part, choose **Play** so the local Diamond Dynasty server is also checked. **Play offline** can confirm a trial when the server part is unchanged.

**Restore previous package** can cancel a pending update or return to the preceding package after confirmation. Switching between multipart releases uses the same saves, Diamond Dynasty state and cards. Prepare resets the primary and peer shader caches when switching packages. **Verify Files** checks the package inventory and asks Prepare to verify the selected run.

The first multipart update can carry over validated saves and imported catalogue, artwork and texture data from the selected legacy run. That run remains available through the trial and as the first rollback target. Returning to it reopens its original save snapshot. Once the rollback window has moved to another multipart release, accounted-for legacy runs can be removed. Runs with distinct recognized saves are kept under `data/games/show26/legacy-archives/`. Runs with unrecognized data are kept for review.

Each archive contains the run and an `origin.txt` with its original path, app0 folder and package version. Keep a copy of the archive when recovering it. The archived run can be moved outside the persistent install and used as a carry-over source with the corresponding verified legacy package and original app0 folder.

While **Set up**, **Update** and **Restore** run Prepare, the launcher follows its output for lines of the form `prepare: progress <percent> <step> [<done>/<total>]`. The steps are `check` and `cards` (1 of 4), `files` (2), `images` (3), `verify` and `finish` (4). The bar never goes back and shows 100% only after Prepare ended without an error. Every other line is ignored. A package without such lines gets a moving bar without a number. Unpacking the parts after a download has its own percent, of the bytes written.

## Multipart contract

The Show 26 repository publishes `set.json` in the same `v<version>` release that can supply the legacy index. The schema 2 index identifies the selected version, channel, minimum launcher and ordered ZIP parts. The parts are runtime, server, tools, Python and optional immutable content. Each row records the version in which the ZIP last changed, the release asset name, length and lowercase SHA-256. Matching source is a manually downloaded release asset.

The cache uses `packages/show26-sets/<version>/` for assembled sets and `packages/show26-sets/downloads/<sha256>.zip` for verified ZIPs. The launcher checks case-sensitive role allowlists and rejects file and directory name conflicts across parts. It generates the format 1 `show26-package.json` and sorted `SHA256SUMS.txt` at assembly. Kept sets reference the ZIPs that can be reused for subsequent updates.

The persistent install is under `data/games/show26/`. The game uses `run/`, imported cards and texture generations use `import-cache/`, and prepared files use `prepared/<input-key>/`. The package owns `selection.json` and the install lock. The launcher stores its current, previous and pending versions in `launcher-selection.json`. Play confirms a trial with the package's atomically written readiness receipt, tied to the selected version, package fingerprint, run and mode.

## Legacy full-ZIP releases

Select **Set up again** to switch to a downloaded full ZIP. A package that supports save carry-over copies progress from the selected run. Other packages ask before starting fresh. **Reopen run** returns to a previous run when available. **⋯ > Set up again > Start a fresh run** prepares a separate legacy run. You can also choose an extracted package folder in offline setup.

`ChronoRixun/show26-pc` publishes `show26-set.json` on releases tagged `v<version>`. Stable selects the newest final release with this index. Beta also considers pre-releases. Releases without the index are skipped.

```json
{
  "schema": 1,
  "game": "show26",
  "version": "0.1.4",
  "channel": "stable",
  "min_launcher": "1.2.1",
  "package": {
    "name": "show26-pc-0.1.4.zip",
    "size": 527882531,
    "sha256": "6f878d6066923907a87928993827ef26a4babf2cef49a94703133b13d7896c3f"
  }
}
```

The index has exactly the fields shown. `version` matches the release tag. `channel` is `beta` exactly when GitHub marks the release as a pre-release. The package name is a plain ZIP filename and its size must match the release asset. `min_launcher` sets the oldest compatible launcher.

### Legacy cache and preparation

The launcher hashes the ZIP while downloading it and compares the byte count and SHA-256 with the index before caching it as `packages/show26-downloads/<sha256>.zip`. Before using a cached ZIP, it hashes the file again. Download and extraction each require 10% disk-space headroom. Extraction uses a staging folder and publishes the verified package with one rename to `packages/show26-<version>`. Offline setup can use a previously extracted package.

The extracted root has `show26-package.json`, format 1. Its `version`, `python`, `prepare`, `play` and `sums` identify the version and launcher entry points. Paths are relative to the package root. The launcher checks `SHA256SUMS.txt`, including the bundled Python 3.12 or later and both scripts, before running commands.

Setup runs `prepare26.py <app0> <package>/out/launcher-<id>`. If the package declares `"carry_over": 1` and Setup copies forward from the current run, it also passes `--carry-from <previous-run>`. The launcher selects the new run only after preparation succeeds, the prepared files are present, and the new run has a `carry-over.json` receipt with `"result": "ok"`. Reopening a previous version uses that version's recorded run.

The launcher keeps the newest fetched package, the active one, and every package that may hold a run or other changed files. Pruning removes unused ZIPs and older packages whose contents still match their shipped inventory.

## Verification

- Generate with `generate.bat --update-fixture` and build Release x64. Run `show-pc-tests.exe`, `node src/tests/ui/run.js`, and `python -B src/tests/package_golden.py`.
- Run `python -B tools/dev/check_features.py --show26-fixtures <Show 26 fixture-017 folder>`. The checks serve a scratch copy over loopback and verify the initial download and the server-only update. A runnable stand-in adds coverage for preparation, readiness, card retention, migration and restore.

## Progress copies

After each session, once the game and its server have ended, the launcher copies the player's progress to `%LOCALAPPDATA%\show-pc-progress\show26`. That folder is outside the launcher's folder and its data folder, so deleting either one leaves the copies. The game's own run lock is held meanwhile, and a lock of the store, because a second launcher can use the same one. Without confirmation that every process of the session has ended, nothing is copied. A copy is written completely or not at all: every file is read back, compared by hash, and the run is checked again before the copy's record is written. Nothing is copied when nothing changed.

- What is copied: the files that `carry26.py` carries over, by the same lists, and the progress files that Start over set aside. `_sd/kept` belongs to the game's own save keeper: it is not copied, not touched and not progress. One exception: if the package lists `save-keeper-v1` and nothing else is there, a whole save in it (`TITLE`, `META`, `SAVE_000`, not `PLYA` or `SETT`, no dot in the name but `.new` or `.old`) comes back at the game's next start. Then the page says so and offers no copy, because an older save in `savedata` would win. Until the package has answered, neither is shown. An interrupted save (`_sd_backup_tmp` and similar folders, or only a temporary Diamond Dynasty file) means no copy. A file that several copies have is stored once.
- How many: the newest ten after a session that ended properly, for each install. A copy after a crash, or with a save that looks cut off or is missing since the copy before, is kept separately (the newest three), and a damaged copy doesn't count as one of the ten. For every save (a folder below `_sd/savedata` with a `SAVE_…` file, not PLYA or SETT; or the Diamond Dynasty progress) that the newest copy lacks, the newest whole copy that still has it stays, however old, until the save is back and proven whole (`META` holds the SHA-256 of `SAVE_000`; the progress is a whole JSON object). What can't be proven or read right now never lets go of a copy. Sessions the launcher didn't see end are caught up before the next Play, Set up, update or Start over.
- Putting back: only into a setup without progress, so before the first real Play. While there is a usable copy with progress in it, the game's page offers the newest one until the player answers ("Not now" lasts until the launcher is opened again), and Play asks once more. **MLB The Show 26 > Settings > Copies of your progress** lists all of them. A start to the title or the menu leaves a player name, settings, a trophy file and caches: those don't count as progress and make room. Anything that isn't known to be one of them does count, and then the launcher changes nothing. Files are checked before and after, a put-back that was cut off is undone before the next use, progress made after an interrupted **Put it back** is kept (what isn't in the store with the same content is never deleted), and a copy from a newer package is refused.
- Deleting: delete the folder. Settings shows it and opens it. Each Windows account has its own.

## Show Tokens

**MLB The Show 26 > Settings > Road to the Show tokens** lists the careers in `run/_sd/savedata/CARR…`, the one saved last first, and sets their Show Tokens (0 to 25,000). It is there for installs with a multipart package that lists `save-keeper-v1`. The code is `show26_careers.cpp`.

- What is changed: two bytes in the unpacked `SAVE_000`, and `META`, its SHA-256. `TITLE` and the file times stay, because the game goes by them. A career is read only if everything fits: exactly these three files, `META`, one complete zlib stream, the size, the beginning and the list of tables of a known game version. Any other career is refused, so a game update that changes the format can't lead to a wrong write.
- The order: a copy of the whole progress first ([Progress copies](#progress-copies)); no copy, no change. The new career is made in memory, then a staging folder beside the run gets the record (`change.json`: slot, the career's own ID, the time, and the SHA-256 of all three files before and after) and the new career, flushed, read back, unpacked and compared: only the two bytes may differ. The staging folder becomes `run.tokens`. After one more look whether the game runs come two renames: the old career to `run.tokens/<career>/old`, the new one into its place. What is said then goes only by what is really in the game's folder. At last everything goes to `run.tokens-undo/<career>/<number>`, and the progress is copied again. Nothing of this lies below `_sd` (the game takes every folder there for a save) or in the run.
- After a cut: `run.tokens` exists only while a change is under way, whichever file in it is lost. The launcher looks for it when it opens and before anything uses the run. While it exists, no progress is copied and none is put back. *Whole*: exactly three files, `META` fits, known version. *Broken*: a file is missing or `META` doesn't fit. The first line that fits counts:

  | In the game's folder | Otherwise | What happens |
  |---|---|---|
  | anything | a link or something that can't be opened | nothing, not over, no start if nobody is there |
  | can't be read, not broken | | nothing, not over |
  | whole, the changed one or the one from before | | over |
  | whole, nothing of ours moved yet | | over, it was played on |
  | whole, another ID | | stays, ours is kept |
  | whole, surely later than ours | | stays, ours is kept |
  | whole, anything else | | stays, ours is kept, the player is told and **Undo** leads to ours |
  | missing | deleted in the game after the change (`_sd/kept/<save>.deleted.<time>`), or the whole run is gone | over, ours is kept |
  | missing or broken | the game keeps a whole one itself that is surely later than ours | nothing, not over: the game brings it back at its start |
  | missing or broken | `old` is whole and the one in the record | it goes back; a broken one is moved aside |
  | missing or broken | else `new` is | that one goes in |
  | broken | neither | nothing, not over |
  | missing | neither | nothing, not over, no start |

  *Surely later*: the same ID, not fewer `DAYS_PLAYED`, and a later file time of `SAVE_000`. Without a readable record a whole career still goes back, but isn't offered for **Undo**.
- **Undo** puts the career from before the newest change back in the same way, also after more games. The page sends which copy and which career it has shown; if either is another one now, nothing happens. It needs the same career ID on both sides; the player's name proves nothing. It isn't undone itself, but the career it replaces is kept as well. The launcher never deletes anything in `run.tokens-undo`; it goes with the launcher's folder.
- While the game may be open, nothing is read or written: the run lock, the save keeper's lock (`_sd/kept/keeper.lock` or `logs/save-keeper.lock`, opened only if it is there) and a look at the running programs.
- Tests: `show26_careers_tests.cpp` (made-up careers, built in the test; the expected results in `src/tests/fixtures/show26_careers/cases.json` come from another program), `show26_tokens.test.js`, and `python -B tools/dev/check_features.py --show26-tokens`. `show-pc-tests.exe --career real <run> <store> <career> <tokens|undo|back|list>` runs the same code on a copy of a real career.

## Graphics cache

`run\_PipelineCache` is the game's own cache of prepared shaders. Some package versions stop while they start when the list in it (`PPSA30630_01.018.000.kpm`) is damaged, at every start. **Rebuild the graphics cache** moves the folder beside the run (`run.old-graphics-cache`, only the last one is kept), and the game makes a new one. The run's own lock is held meanwhile, and nothing else in the run is touched. The button is always in **MLB The Show 26 > Settings**, and with the message after a failed Play when the log shows this damage: `unresolved` with `unreadable` above 0 and everything else 0, then `preparation_failed reason=partial`, without a failed compilation.
