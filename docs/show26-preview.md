# MLB The Show 26 private preview tile

The **MLB The Show 26** tile appears when you open the launcher. Select it and choose **Set up**. Pick your extracted PS5 `PPSA30630` app0 folder for `01.018.000` and the folder containing the extracted private preview package.

Setup runs the package's `prepare26.py` with the app0 and an output folder under the package's `out` directory. The script validates the title, version and executable. The launcher displays its refusal and records the folder selection after preparation succeeds. The prepared run uses the dump in place. Open **⋯ > Set up again** and choose **Start a fresh run** to prepare in a new folder while keeping a previous run and its saves.

**Verify Files** checks the package inventory and asks preparation to check the existing run's files and junctions. **Play** starts `play26.py` in local-server mode for Diamond Dynasty. **Play offline** starts the offline mode. Play first checks the prepared files using the script's dry-run mode. Online uses the script's loopback server, which stops on game exit. Stop and launcher shutdown close the Windows job that owns the script and its children.

**Download special cards** in the **Cards** panel is optional. It runs the package's `prepare26.py --fetch-card-art` workflow on the selected run only after the player clicks it. The preview package includes the image conversion dependency for this action. Launcher offline mode disables the button.

## Package contract

The private preview uses the local ZIP produced by `package26.py`. Manual package selection keeps distribution with that ZIP until a public release is planned. At that point the runtime can move to a `set-v` feed.

At the extracted root, `show26-package.json` format 1 names the runtime `version`, bundled `python`, `prepare`, `play` and `sums`. Paths are relative to the package root. The launcher verifies each listed SHA-256, including the interpreter and both scripts, before starting a command. Setup needs a trusted preview ZIP with a checksum-listed Python 3.12 or newer. The package owns the runtime, server, interpreter module paths and certificate tooling. The launcher passes the script's standard arguments and keeps the package's data and runtime outside the dump and the launcher data folder.

## Verification

- Build Release x64 with `--update-fixture` and run `show-pc-tests.exe`, `node src/tests/ui/run.js`, and `python -B src/tests/package_golden.py`.
- Run `python -B tools/dev/check_features.py` for the off-screen Show 26 test instance. Its stand-in package exercises tile visibility at startup, preparation refusals, an unchanged dump, verification, both Play modes, damaged-file refusal and fresh-run recovery.
- Run the release tree scanner against this checkout.
- For a smoke check of the 0.1.3 preview ZIP, extract it to a temporary folder. Use its bundled Python to run both scripts with `--help` and import Pillow. Use the off-screen launcher to check the package's preparation messages with synthetic invalid app0 folders.
