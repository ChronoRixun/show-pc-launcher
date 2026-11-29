# Repeat the Windows updater matrix

Run from the launcher source root in a Visual Studio 2022 developer shell. Use x64 CPython and the source build prerequisites in the README. The four fixture applications use the **same source revision** at four different embedded versions. The versioned fixture bootstrap and the payloads are generated together.

## Build the four fixture applications

With the dependencies already cached and `premake5.exe` on PATH:

```powershell
$env:LAUNCHER_BUILD_UPDATE_FIXTURE = '1'
premake5 --update-fixture vs2022
if ($LASTEXITCODE) { throw 'Could not generate the solution.' }
$inputs = New-Item -ItemType Directory -Force build/update-e2e/inputs
foreach ($version in '0.1.3-beta.1', '0.1.3-beta.2', '0.1.3', '0.1.4-beta.1') {
    $env:LAUNCHER_PACKAGE_VERSION = $version
    msbuild build/show-pc.sln /m:1 /p:Configuration=Release /p:Platform=x64 /p:TrackFileAccess=false /p:UseStructuredOutput=false
    if ($LASTEXITCODE) { throw "Build failed for $version." }
    Copy-Item build/bin/x64/Release/show-pc.exe (Join-Path $inputs.FullName "$version.exe")
    if ($version -eq '0.1.3-beta.1') {
        Copy-Item build/bin/x64/Release/show-pc-bootstrap.exe (Join-Path $inputs.FullName 'bootstrap.exe')
    }
}
Remove-Item Env:LAUNCHER_PACKAGE_VERSION
Remove-Item Env:LAUNCHER_BUILD_UPDATE_FIXTURE
```

On a fresh checkout, use `generate.bat --update-fixture` for the generation step. Dependency acquisition requires internet access. The matrix generates sealed payloads, manifests and save sentinels itself. Its runtime tests use synthetic files and a local interpreter captured from a cached legacy ZIP or from the running x64 CPython installation.

## Run the headless cases

Use a new `--work` directory every time. The updater uses loopback HTTP for download and publication cases. The headless matrix assigns an isolated test instance to each disposable portable copy.

```powershell
$inputs = (Resolve-Path build/update-e2e/inputs).Path
$common = @(
    '--bootstrap', (Join-Path $inputs 'bootstrap.exe'),
    '--old', (Join-Path $inputs '0.1.3-beta.1.exe'),
    '--new', (Join-Path $inputs '0.1.3-beta.2.exe'),
    '--stable', (Join-Path $inputs '0.1.3.exe'),
    '--next-beta', (Join-Path $inputs '0.1.4-beta.1.exe')
)
$work = "build/update-e2e/headless-$([guid]::NewGuid().ToString('N'))"
python -B tools/update-e2e.py @common --work $work --cases E1,E2,E3,E4,E5,E6,E7,E8,E12,E13,E14-shortcuts,E15,E16,S8,R1,R2,R3,R6,M6,M7
```

Read `results.json` under `--work` for case results and paths. Add or remove case families with `--cases`. `--cases E1` runs the local extraction, confirmation and staging case without fetching a release.

## Game runtime channel cases

G1 to G11 and V1 ([game-channel.md](../../docs/game-channel.md)) need a fifth fixture build at the version in `tools/release-version.txt`. Build it with the recipe above (`$env:LAUNCHER_PACKAGE_VERSION = (Get-Content -Raw tools/release-version.txt).Trim()`), copy it to `build/update-e2e/inputs/<version>.exe`, and add `--game-launcher <that exe>` and `G1,G2,G3,G4,G5,G6,G7,G8,G9,G10,G11,V1` to the headless command. The cases build their runtime sets with `tools/package-runtime.py`, serve them as the game repository's release list on loopback, and check fresh setup, update, engine-only update (one download), a bad SHA-256, restore, a crash at each step, offline use of the cache, a second game's update leaving the first untouched, pruning, Repair with a newer set present, that a game following the launcher asks its feed on the launcher's current channel, and that the bundled runtime keeps its own version on a 0.2.8 install.

## Cases that need extra inputs

| Case | Inputs and invocation |
| --- | --- |
| E14-window | Add `--cases E14-window --normal-zip <0.1.3-beta.1 native portable ZIP> --capture-tool <window capture script>` to the common arguments, with a new work directory. It checks normal visible startup, direct-start handoff and foreground restoration. Use a desktop approved for visible interaction. |
| E9â€“E11 | Add `--archived-legacy --cases E9,E10,E11 --legacy-zip <0.1.0 portable ZIP> --normal-zip <0.1.3-beta.1 native portable ZIP> --legacy-exe <0.1.2 headless updater fixture exe> --legacy-source <matching archived updater source> --legacy-runtime-probe <0.1.x runtime probe exe> --normal-runtime-probe <0.1.3-beta.1 runtime probe exe>` to the common arguments. The Beta ZIP needs its matching `launcher.json` and `SHA256SUMS.txt` beside it. These cases use archived binaries, visible launchers and a loopback release feed. |
| E17 | Use `--cases E17 --bootstrap <fixture bootstrap> --old <0.2.0 fixture launcher> --new <incoming fixture launcher> --native-zip <published 0.2.0 native portable ZIP> --native-install <disposable copy of prepared 0.2.0 install> --native-runtime <staged incoming runtime>`, with a new work directory. The incoming version is read from `tools/release-version.txt`. This case needs readable Show 23 source folders referenced by the recorded install. |

For the normal E14 ZIP, regenerate without `--update-fixture`, set `LAUNCHER_PACKAGE_VERSION=0.1.3-beta.1`, and build Release x64. Package with local engine and server inputs:

```powershell
python -B tools/package-versioned.py --version 0.1.3-beta.1 --min-launcher 0.1.3-beta.1 --engine $engine --server $server --manual-mode $manual --server-license $license --out build/update-e2e/normal
```

E9â€“E11 test the archived release artifacts and probes. The source check for E10 pins the archived updater's Git blob. Use the original archived inputs for those cases.

For E17, build and preserve the two fixture launchers using the first build recipe with versions `0.2.0` and the incoming version. Stage the incoming runtime using a new output directory:

```powershell
$incoming = (Get-Content tools/release-version.txt -Raw).Trim()
python -B tools/package-versioned.py --stage-only --version $incoming --engine $engine --server $server --manual-mode $manual --server-license $license --out build/update-e2e/native-runtime
```

`$engine` is the unpacked Windows native engine package with its inventory. `$server` is the staged Windows server folder with its local interpreter. `$manual` and `$license` identify the matching manual script and server licence. See the README's packaging instructions for the layout.

## Fixture browser checks

Build Release x64 with `--update-fixture` and the current `tools/release-version.txt` version. Run `python -B tools/dev/check_features.py`. This stages the browser, synthetic runtime and stand-ins under `build/feature-checks`, runs the real command bridge off screen, and prints the evidence file for every check.

To attach to an already running test instance, pass its name and port to `python -B tools/dev/launcher_cdp.py --instance <name> --port <port> --command get-fixture`. To start a staged launcher, also pass `--exe <path>`. Its assets live in the adjacent `show-pc-test-<name>/data` tree. Use `--payload <JSON>` for command data or `--screenshot <path>` for an off-screen page capture.

For a standalone plan, run `show-pc.exe -dry-run-play show23 <install>` against the built launcher binary. The command uses the selected runtime and recorded base when available, with default Play settings and a `<cache-key>` placeholder for the file generated by preparation.
