# MLB The Show 26

Choose **Set up**, select your PS5 app0 folder for `PPSA30630` version `01.018.000`, and choose **Continue**. The launcher first checks the game folder. It downloads a package as needed, verifies it, and runs its `prepare26.py` against the dump in place. To point Setup at an extracted package, open **Use a package folder you already have** and choose a trusted package.

**Settings > Updates** shows the selected package version, available or downloaded releases, and disk space used by packages and runs kept in the launcher cache. By default, Show 26 follows the launcher's Stable or Beta channel. You can also choose a channel just for Show 26. **Check for updates** includes Show 26. A download leaves your current run selected.

Choose **Set up again** in the Show 26 update row to use the downloaded package. A newer package that supports save carry-over copies saves and progress from the selected run. A package without that support asks before starting fresh. The previous run and its saves stay in the old package folder. To return to its own saved progress, choose **Reopen run** when Settings offers that version, or use the old package folder in **Set up again**. Each run keeps the progress you make in it. **⋯ > Set up again > Start a fresh run** prepares another run in the chosen package.

**Verify Files** checks the package inventory and asks preparation to check the existing run. **Play** starts `play26.py` in local-server mode for Diamond Dynasty. **Play offline** starts without its local server. Both modes check the prepared files first. **Download special cards** in the Cards panel is optional and unavailable in launcher offline mode.

## Release index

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

## Package cache and preparation

The launcher hashes the ZIP while downloading it and compares the byte count and SHA-256 with the index before caching it as `packages/show26-downloads/<sha256>.zip`. Before using a cached ZIP, it hashes the file again. Download and extraction each require 10% disk-space headroom. Extraction uses a staging folder and publishes the verified package with one rename to `packages/show26-<version>`. Offline setup can use a previously extracted package.

The extracted root has `show26-package.json`, format 1. Its `version`, `python`, `prepare`, `play` and `sums` identify the version and launcher entry points. Paths are relative to the package root. The launcher checks `SHA256SUMS.txt`, including the bundled Python 3.12 or later and both scripts, before running commands.

Setup runs `prepare26.py <app0> <package>/out/launcher-<id>`. If the package declares `"carry_over": 1` and Setup copies forward from the current run, it also passes `--carry-from <previous-run>`. The launcher selects the new run only after preparation succeeds, the prepared files are present, and the new run has a `carry-over.json` receipt with `"result": "ok"`. Reopening a previous version uses that version's recorded run.

The launcher keeps the newest fetched package, the active one, and every package that may hold a run or other changed files. Pruning removes unused ZIPs and older packages whose contents still match their shipped inventory.

## Verification

- Generate with `generate.bat --update-fixture` and build Release x64. Run `show-pc-tests.exe`, `node src/tests/ui/run.js`, and `python -B src/tests/package_golden.py`.
- Run `python -B tools/dev/check_features.py`. Its off-screen checks use a loopback release feed and stand-in packages for setup, cancellation, corrupted ZIP refusal, game file protection, offline reuse, and save carry-over.
