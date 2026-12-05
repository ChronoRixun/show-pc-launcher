# Agent guidance for The Show PC Launcher

These instructions apply to work in this repository and to pull-request review.

## Sources of truth

Start with [README.md](README.md), [design](docs/design.md), [game channels](docs/game-channel.md), [release manifest](docs/release-manifest.md) and [Show 26 setup](docs/show26.md). Read the relevant `src/launcher/` backend, `src/launcher-ui/` frontend and the native/UI tests. `premake5.lua` and [build CI](.github/workflows/build.yml) define build and test entry points.

Use `main`. If a change also requires an engine or server update, link the companion PR and describe the minimum compatible versions. Preserve source credits, third-party notices and licence boundaries.

## Content and privacy

Use the [contribution rules](CONTRIBUTING.md#what-belongs-in-git) for every file, test, log and attachment. Keep all game and firmware content, keys, disassembly/decompiler output, shader dumps, captures, game text beyond a few words, and personal data outside the tree. Use synthetic fixtures and document observable formats and behaviour in your own words. Keep original and modified game files, including mod packs built from them, out of this repository's pull requests, issues and attachments. See the [mod contribution rules](CONTRIBUTING.md#mods) and the launcher's [mod format documentation](docs/mods.md).

Run `python tools/check_no_game_content.py --staged` before every commit and review the staged content and its provenance yourself. Review exact-path allowlist entries against the Git blob and its provenance.

## Implementation and review

- Review update and rollback together. Preserve hashes, set selection and the `set.json` contract, including legacy and multipart sets. Check partial download, stale manifest, interrupted staging and install recovery.
- Preserve Windows path handling for spaces, Unicode and different drives. Check archive paths, portable installs, settings migration and separation of caches from user data.
- Use isolated test instances with separate data, locks and processes. Never close the user's launcher during testing. Close only the test process you started and identified by PID. Ask before any test that opens windows or launches a game.
- Preserve keyboard, controller and mouse navigation when changing the UI. Review compatibility with existing engine/server sets as well as companion releases.

Review the code along its normal call paths. For a finding, give the file and line, trigger and consequence. Keep test data synthetic and report the tests, skips and remaining uncertainty. Get the maintainer's approval for publishing, releases, deployment, desktop testing or game launches.

## Validation

Use Windows x64 with Visual Studio 2022 C++ tools, Windows SDK, ATL, Premake 5, Node.js and Python. See [Build from source](README.md#build-from-source). From the root in a Visual Studio developer shell:

~~~powershell
.\generate.bat
msbuild build/show-pc.sln /m /p:Configuration=Release /p:Platform=x64
.\build\bin\x64\Release\show-pc-tests.exe
node src/tests/ui/run.js
python -B src/tests/package_golden.py
~~~

[Build CI](.github/workflows/build.yml) generates with `.\generate.bat --update-fixture` and `LAUNCHER_BUILD_UPDATE_FIXTURE=1` for `python -B tools/dev/check_features.py`. The feature suite runs fixture launcher instances. Keep their files and processes separate from the player's launcher. Record which checks used real windows or hardware.

~~~bash
python tools/check_no_game_content.py --self-test
python tools/check_no_game_content.py --staged
python tools/check_no_game_content.py --all
~~~
