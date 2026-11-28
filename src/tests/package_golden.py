"""Check the portable package layout using deterministic local inputs."""
import csv
import difflib
import hashlib
from pathlib import Path
import runpy
import sys
from zipfile import ZipFile
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import launcher_brand as brand  # noqa: E402


REPO = Path(__file__).resolve().parents[2]
GOLDEN = Path(__file__).resolve().parent / "golden"
TAG = "0.2.8"
ARCHIVE = f"{brand.ROOT}-0.2.8-win64-native-portable"


def write(root, path, data):
    destination = root / path
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_bytes(data)


def fixture(root):
    scripts = ("play.cmd", "setup.cmd", "import-cards.cmd")
    for folder, names in (("manual", scripts), ("manual-forwarders", (*scripts, "select-version.ps1"))):
        for name in names:
            write(root, f"tools/{folder}/{name}", b"# fixture\n")
    for path in ("LICENSE", "deps/cef/LICENSE.txt", "deps/curl/COPYING", "deps/rapidjson/license.txt",
                 "deps/miniz/LICENSE", "deps/libtomcrypt/LICENSE", "deps/libtommath/LICENSE",
                 "src/launcher-ui/assets/fonts/OFL.txt", "tools/engine-source.txt", "tools/manual/README.txt"):
        write(root, path, b"fixture notice\n")
    write(root, "tools/player-readme.txt", b"Release @VERSION@\n")
    for name in (brand.ENTRY, brand.BOOTSTRAP_BUILD):
        write(root, f"build/bin/x64/Release/{name}", b"MZ fixture " + (TAG + "\0").encode("utf-16-le"))
    write(root, "build/runtime/x64/Release/cef/libcef.dll", b"browser fixture")
    write(root, "src/launcher-ui/main.html", b"<title>Fixture</title>\n")
    engine = root / "engine"
    payload = ("bb-probe.exe", "bbport.ini", "input.ini", "LICENSE", "prepare.py", "prep/prepare.py",
               "prep/link_modules.py", "prep/link_libc.py", "prep/content_profile.py", "play.py",
               "LICENSES/fixture.txt")
    with engine.joinpath("MANIFEST.tsv").open("w", encoding="utf-8", newline="") as stream:
        writer = csv.writer(stream, delimiter="\t", lineterminator="\n")
        writer.writerow(("file", "sha256", "msys2_package", "license"))
        for path in payload:
            data = path.encode() + b"\n"
            write(engine, path, data)
            writer.writerow((path, hashlib.sha256(data).hexdigest(), "", "fixture"))
    server = root / "server"
    for path in ("olserver.py", "roster_decode.py", "card_import.py", "python/python.exe", "tables/ol-messages.csv",
                 "replies/fixture.bin", "manual_mode.py", "LICENSE.txt"):
        write(server, path, path.encode() + b"\n")
    return engine, server


def check(name, actual):
    expected = (GOLDEN / name).read_bytes()
    if expected != actual:
        diff = difflib.unified_diff(expected.decode().splitlines(), actual.decode().splitlines(),
                                    fromfile=name, tofile="package output", lineterm="")
        raise AssertionError("\n".join(diff))


def main():
    packager = runpy.run_path(str(REPO / "tools/package-versioned.py"))
    package = packager["package"]
    scratch = REPO / "build"
    scratch.mkdir(exist_ok=True)
    with packager["staging"](scratch) as root:
        (root / "engine").mkdir()
        engine, server = fixture(root)
        package.__globals__["REPO"] = root
        out = root / "out"
        package(TAG, "0.2.0", engine, server, out, runtime=TAG)
        with ZipFile(out / (ARCHIVE + ".zip")) as archive:
            paths = archive.namelist()
            check("portable-paths.txt", ("\n".join(paths) + "\n").encode())
            check("portable-inventory.txt", archive.read(f"{ARCHIVE}/{brand.ROOT}/versions/{TAG}/version.txt"))
        print(f"{len(paths)} package paths and the sealed inventory match the golden files")


if __name__ == "__main__":
    sys.exit(main())
