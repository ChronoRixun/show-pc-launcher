# Building from source

This page is for builders and developers. Players only need the portable ZIP from the [Releases page](https://github.com/ChronoRixun/show-pc-launcher/releases). The short [README](../README.md) links here.

## Build from source

Use Windows x64, Visual Studio 2022 or its Build Tools with the Desktop development with C++ workload, Windows SDK and C++ ATL, Premake 5 with Visual Studio 2022 support, and PowerShell. Put `premake5.exe` on PATH or set `LAUNCHER_PREMAKE` to its full path. The generator obtains pinned dependency sources and the Chromium Embedded Framework (CEF) runtime, approximately 260 MB. A plain source archive without git history also builds.

~~~bat
generate.bat
msbuild build\show-pc.sln /m /p:Configuration=Release /p:Platform=x64
build\bin\x64\Release\show-pc-tests.exe
node src\tests\ui\run.js
~~~

Every build lists the MLB The Show 24 tile. `generate.bat --hide-show24-tile` (Premake option `--hide-show24-tile`, define `LAUNCHER_HIDE_SHOW24_TILE`) makes a build that lists it only in test instances; releases are built without it ([design.md](design.md#show-24-tile)). The Show 24 engine and server are not packaged with the launcher; they are published as `set-v<version>` releases of ChronoRixun/show24-pc ([game-channel.md](game-channel.md#show-24)).

Rehearsal builds only: `generate.bat --test-hooks` with `LAUNCHER_BUILD_TEST_HOOKS=1` (define `LAUNCHER_BUILD_TEST_HOOKS`) adds `--test-env <file>` for a launcher started as `-portable -test-instance <name>`. The file holds UTF-8 lines `NAME=VALUE`, at most 4 KiB, and may set only the engine variables `BB_PAD_FILE`, `BB_AUDIO`, `BB_IME_TEXT`, `BB_FULLSCREEN`, `BB_WINDOW_SIZE`, `BB_VBLANK_HZ`, `BB_LOG_BUFFER`, `BB_FRAME_DUMP_TRIGGER` and `BB_DUMP_DIR`, plus one server variable, `SHOW24_PVP_INNINGS` (a whole number from 1 to 9). The server variable reaches the local server only with Show 24 online play. Anything else stops the launcher at start with the reason, and the log lists only the names. `package-release.ps1` and the packager refuse such a build. Other builds compile none of it.

Every build also lists the MLB The Show 20 tile. Use `generate.bat --hide-show20-tile` to list it only in test instances. Set up uses an unpacked PS4 game folder, with version 1.00 used for Play. A local Show 20 runtime set can be staged in the [package cache](game-channel.md#show-20).

The build produces the real launcher at `build\bin\x64\Release\show-pc.exe` and the bootstrap at `build\bin\x64\Release\show-pc-bootstrap.exe`. For an offline runtime staging check, use `tools\stage-runtime.ps1` with the same local inputs as the packager. For a launcher test, extract the portable ZIP and use Setup. In a release ZIP, browser files are kept with their version and the Settings data location control moves user settings only.

For source setup, `generate.bat` fetches the five repositories listed in `.gitmodules` from GitHub when initialized as submodules. In a plain source directory it fetches the pinned source archives from `https://codeload.github.com/<owner>/<repo>/zip/<commit>`. CEF is fetched from `https://cef-builds.spotifycdn.com/<cef-build>.tar.bz2`. These are developer build-time contacts.

## Tile art

The game cards and sidebar thumbs in `src/launcher-ui/assets/img` are original artwork drawn by `art/tiles/build.py` from shapes, gradients and noise filters, with the numbers set in Oswald. Each game keeps the same layout in the colours of its year. To change them, edit the script and run `python art/tiles/build.py`; it writes the SVG sources next to itself and the PNG files the launcher loads, and needs Chrome or Edge and Pillow.

## Package the playable release

Set `LAUNCHER_PACKAGE_VERSION` from `tools/release-version.txt` before building Release x64. After the build, supply the engine package and staged Windows server. If the matching manual script or server licence is outside the server folder, pass its path explicitly.

```powershell
$env:LAUNCHER_PACKAGE_VERSION = (Get-Content -Raw tools/release-version.txt).Trim()
msbuild build/show-pc.sln /m /p:Configuration=Release /p:Platform=x64
.\tools\package-release.ps1 -RuntimeVersion 0.2.9 -EnginePackage $engine -ServerFolder $server -ManualMode $manual -ServerLicense $serverLicense
```

The bundled Show 23 runtime is labelled with its own version, which you give with `-RuntimeVersion` (it continues the show23-pc numbering, for example 0.2.9) and which is never taken from the launcher version. To publish a runtime set for the game's update channel, see [Game runtime channel](game-channel.md).

The engine folder supplies `MANIFEST.tsv`, the executable, DLLs, defaults and preparation scripts. The server folder supplies the Python program, its replies and tables, embedded Python, and optional local Pillow files. The packager reads local files and creates the portable archive, `launcher.json` and `SHA256SUMS.txt`. `package-portable.ps1` accepts the same inputs. To stage a runtime without an archive, use `stage-runtime.ps1` with those inputs, the runtime `-Version` and a fresh `-OutDir`.

Before publishing, fill in the corresponding-source link in `tools/engine-source.txt`. Provide the bundled libraries' required licence texts and notices under `LICENSES/` in the engine input and list them in its manifest. For later releases, use `-MinLauncher` to name the oldest compatible native launcher when offering an in-app update.
