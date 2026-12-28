# Credits and bundled software

- [mlb_pc](https://github.com/victorgbd/mlb_pc) by victorgbd and its contributors is the basis of the native game engines. The bundled MLB The Show 23 engine is built from its source with the changes for that game, in the [`engine/` folder of ChronoRixun/show23-pc](https://github.com/ChronoRixun/show23-pc/tree/main/engine); see `LICENSES/engine/SOURCE.txt` in the portable version folder for the exact commit. The MLB The Show 24 engine is built from [ChronoRixun/show24-pc](https://github.com/ChronoRixun/show24-pc) (branch `show24-local`); its download carries its own `SOURCE.txt`, licence and notices.
- MLB The Show 15 (PC version) and its local Diamond Dynasty server: [Kelvin Quida](https://github.com/kelvin-quida/mlb-15-recomp), BSD-3-Clause. Offered in the launcher, not made or hosted by us.
- This launcher is adapted from [Ultimate Legends](https://github.com/ChronoRixun/ultimate-legends), which descends from the [CB Servers Launcher](https://github.com/CBServers/cb-launcher) and the [XLabs Launcher](https://github.com/XLabsProject/launcher).
- [showdd.io](https://www.showdd.io/), a community card database, was a reference during research for which cards past Chase Packs and Diamond Duos featured. The software does not use it.

## Bundled software

The version folder contains the launcher and MLB The Show 23 engine notices under `LICENSES`. Python and Pillow carry their own notices with the server files. The MLB The Show 24 engine and server are not in the launcher download; their notices come with them.

| Component | Licence | Notice path |
| --- | --- | --- |
| This launcher | GPL-3.0 | `launcher-GPL-3.0.txt` |
| show23-pc server (Show 23 local server) | MIT | `server.txt` |
| Native game engine and preparation scripts | GPL-2.0 | `engine/GPL-2.0.txt`, `engine/SOURCE.txt` |
| Engine dependencies, including FFmpeg (LGPL-2.1-or-later build) | Per library | `engine/DEPENDENCIES.tsv` and bundled notices |
| [Chromium Embedded Framework](https://bitbucket.org/chromiumembedded/cef) 113 with Chromium | BSD-3-Clause; Chromium's components under their own licences | `browser.txt` |
| [libcurl](https://curl.se/) | curl licence | `curl.txt` |
| [RapidJSON](https://github.com/Tencent/rapidjson) | MIT | `rapidjson.txt` |
| [miniz](https://github.com/richgel999/miniz) | MIT | `miniz.txt` |
| [LibTomCrypt](https://github.com/libtom/libtomcrypt) and [LibTomMath](https://github.com/libtom/libtommath) | The LibTom license (public domain) | `libtomcrypt.txt`, `libtommath.txt` |
| [Python](https://www.python.org/) 3.14.7 embeddable | PSF License 2.0, with the notices for its Windows build | `runtime/<version>/server/python/LICENSE.txt` |
| [Pillow](https://python-pillow.org/) 13.0.0 | MIT-CMU, with the notices for the image libraries it bundles | `runtime/<version>/server/vendor/pillow-*.dist-info/licenses/` |
| [Oswald](https://github.com/googlefonts/OswaldFont) font | SIL Open Font License 1.1 | `OFL.txt` |
