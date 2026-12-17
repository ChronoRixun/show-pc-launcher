# Contributing to The Show PC Launcher

This is the Windows launcher for Show 20, 23, 24 and 26. The native engines and services have their own repositories and release sets. You can contribute code, documentation, a reproducible bug report or test results. Reports in any language are welcome.

Use `main`. If a change also requires an engine or server update, link the companion PR and describe the minimum compatible versions.

## Send a pull request

1. Fork the repository on GitHub, clone your fork, and make a branch from the matching project branch.
2. Make one focused change. Use synthetic fixtures, record the game and build versions when relevant, and run the applicable tests below.
3. Stage the files, run the content guard, and read your staged diff before committing. Push your own branch to your fork, then open a PR into the branch named above. Describe the change, the tests you ran, and any validation you could not do.
4. Keep your name on your commits. PRs are merged with your name and the changelog credits contributors. Maintainer-authored commits use ChronoRixun and carry no attribution trailers.

## Build and test

Use Windows x64 with Visual Studio 2022 C++ tools, Windows SDK, ATL, Premake 5, Node.js and Python. See [Build from source](README.md#build-from-source). From the root in a Visual Studio developer shell:

~~~powershell
.\generate.bat
msbuild build/show-pc.sln /m /p:Configuration=Release /p:Platform=x64
.\build\bin\x64\Release\show-pc-tests.exe
node src/tests/ui/run.js
python -B src/tests/package_golden.py
~~~

[Build CI](.github/workflows/build.yml) generates with `.\generate.bat --update-fixture` and `LAUNCHER_BUILD_UPDATE_FIXTURE=1` for `python -B tools/dev/check_features.py`. The feature suite runs fixture launcher instances. Keep their files and processes separate from the player's launcher. Record which checks used real windows or hardware.

On a busy PC, set `LAUNCHER_CHECK_TIMEOUT_SCALE` to stretch the harness deadlines (for example, `2` doubles them). Rerun only the failing checks.

## What belongs in Git

The repository holds our code and our words, never anything from the games. These rules apply to every new contribution.

| OK to commit | Keep out of Git and PR attachments |
| --- | --- |
| Code you wrote, original documentation, and third-party code with its licence and attribution | Game executables such as `EBOOT` or `eboot.bin`, PKG/PFS pieces, extracted `param.sfo` or `param.json`, `sce_sys` contents, and game or console firmware `.sprx`, `.prx` and other libraries |
| Format and interoperability facts in your own words, including addresses, offsets, and short guard signatures | Console, game or local install keys and certificates, decompiled or disassembled listings, shader dumps and RenderDoc captures |
| Synthetic fixtures and hashes of known-good inputs | Extracted textures, models, audio, video, card art or catalogues, rosters and content dumps, saves, game text beyond a few words, game screenshots, and links to dumps or ROM sites |
| Version numbers, GPU and driver details, elapsed time, and redacted reproduction steps | User-profile paths, IP addresses, email addresses, account names or PSN IDs, passwords, tokens and other personal data |

Public bug and performance issues may include a small screenshot cropped to the problem. Mask names, IDs, IPs, full paths and tokens. Paste only the relevant, redacted log lines. Keep full albums, screenshots for decoration, raw logs, captures, saves and game files off GitHub.

## Mods

This GitHub repository does not host mod packs. Keep original and modified game files, including mod packs built from them, out of pull requests, issues and their attachments. Use your own copy of the game to test mods.

The launcher's [`docs/mods.md`](docs/mods.md) documents the mod format, including the `BBMODS1` manifest, the `mod-overlay-v1` capability, how directory redirects merge with the base tree, and why broken packs are skipped.

## Run the content guard

Use Git and Python 3.10 or newer from the repository root.

~~~bash
python tools/check_no_game_content.py --staged
python tools/check_no_game_content.py --all
python tools/check_no_game_content.py --self-test
~~~

`--all` checks the tracked Git index. Stage additions and updates first. To check a specific file on disk, pass its path in place of a flag. To run the staged check automatically, install [pre-commit](https://pre-commit.com/) and run `pre-commit install`. GitHub Actions runs the full check and the self-test.

Run the staged check before every commit. The guard looks for common signals. Review the staged content and its provenance yourself. An allowlist change needs maintainer review and names the rule, exact path, SHA-256 of the reviewed Git blob and a reason.

## Questions

For setup help, mod questions and discussion, join [The Show PC Community on Discord](https://discord.gg/uJ729Q9TYJ). Use the GitHub issue forms for reproducible problems or performance reports. Open [LEGAL.md](LEGAL.md) for rights-holder concerns.

## Resumen en español

Puedes informar de errores y hacer preguntas en español. Trabaja desde `main`. Para cambios de instalación, actualización o reversión, usa una instancia de prueba separada.
Crea un fork y una rama para tu cambio. Ejecuta las pruebas aplicables y el control de contenido (`--staged` y `--all`) antes de abrir el PR. Tu contribución conserva tu nombre y aparece en el registro de cambios.

Este repositorio acepta código y documentación. Mantén los archivos del juego, originales o modificados, fuera de los PR, las incidencias y sus archivos adjuntos. Esto incluye los paquetes de mods creados a partir de archivos del juego. Tampoco adjuntes volcados, claves ni datos personales. En un reporte público puedes adjuntar una captura recortada que muestre el fallo y unas líneas del registro, con los datos personales ocultos. Para pedir ayuda, entra en [el Discord de la comunidad](https://discord.gg/uJ729Q9TYJ).
