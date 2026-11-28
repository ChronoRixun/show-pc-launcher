"""Write a small MLB The Show 23 install in the layout show23-pc 0.2.8 leaves after an in-place Setup.

There are no game files: the "base game" folder holds one stand-in eboot.bin. The runtime is staged
by a packager's stage_runtime() from tiny stand-in inputs and then placed in the install the way Setup
places it (runtime/<version>, manifests/<version>, server-state-version.txt, runtime.txt). The game
record and ready marker use the byte format of 0.2.8 (pinned by the native golden tests).

    python -B src/tests/fixtures/show23_028_install.py --out <new folder> [--packager <package-versioned.py>]

--packager defaults to this tree's tools/package-versioned.py; pass the 0.2.8 packager to have the
runtime staged by the 0.2.8 code.
"""
import argparse
import csv
import hashlib
import json
from pathlib import Path
import runpy
import shutil
import sys

REPO = Path(__file__).resolve().parents[3]
TITLE = "CUSA35521"
DIRECTORIES = ("PS4", "CROSS", "FLUX", "FRONTEND")
CREATED = "2026-11-20T12:00:00Z"


def write(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def stand_in_inputs(root):
    engine, server = root / "engine", root / "server"
    payload = ("bb-probe.exe", "bbport.ini", "input.ini", "LICENSE", "prepare.py", "prep/prepare.py",
               "prep/link_modules.py", "prep/link_libc.py", "prep/content_profile.py")
    engine.mkdir(parents=True)
    with (engine / "MANIFEST.tsv").open("w", encoding="utf-8", newline="") as stream:
        rows = csv.writer(stream, delimiter="\t", lineterminator="\n")
        rows.writerow(("file", "sha256", "msys2_package", "license"))
        for name in payload:
            data = f"stand-in {name}\n".encode()
            write(engine / name, data)
            rows.writerow((name, hashlib.sha256(data).hexdigest(), "", "fixture"))
    for name in ("olserver.py", "roster_decode.py", "card_import.py", "python/python.exe",
                 "tables/ol-messages.csv", "replies/fixture.bin", "manual_mode.py", "LICENSE.txt"):
        write(server / name, f"stand-in {name}\n".encode())
    write(root / "tools/engine-source.txt", b"Stand-in engine source notice.\n")
    return engine, server


def encode_game(base, executable):
    # The member order and spacing of show23::encode_game (rapidjson Writer, no whitespace).
    record = {"schema": 1, "title_id": TITLE, "mode": "in_place",
              "base": {"path": str(base), "version": "1.00",
                       "executable": {"sha256": hashlib.sha256(executable).hexdigest(), "size": len(executable)},
                       "directory_bytes": {name: 0 for name in DIRECTORIES}},
              "created_utc": CREATED}
    return (json.dumps(record, separators=(",", ":"), ensure_ascii=False) + "\n").encode("utf-8")


def write_install(out, packager, version):
    if out.exists():
        raise SystemExit(f"Choose a new folder: {out}")
    scratch, base, install = out / "inputs", out / "base", out / "install"
    engine, server = stand_in_inputs(scratch)
    tools = runpy.run_path(str(packager))
    stage = tools["stage_runtime"]
    stage.__globals__["REPO"] = scratch          # engine-source.txt and notices come from the stand-ins
    bundle = scratch / "bundle"
    stage(bundle, version, engine, server)

    executable = b"Stand-in executable; not a game file.\n"
    write(base / "eboot.bin", executable)
    for name in DIRECTORIES:
        (base / name).mkdir()
    shutil.copytree(bundle / "runtime" / version, install / "runtime" / version)
    shutil.copytree(bundle / "manifests" / version, install / "manifests" / version)
    server_manifest = json.loads((bundle / "manifests" / version / "server.json").read_bytes())
    write(install / "manifests/server-state-version.txt", (server_manifest["version"] + "\n").encode("ascii"))
    write(install / "manifests/runtime.txt", (version + "\n").encode("ascii"))
    write(install / "data/games" / TITLE / "game.json", encode_game(base, executable))
    write(install / "manifests/game-ready.txt", (TITLE + "\n").encode("ascii"))
    shutil.rmtree(scratch)
    return install


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--packager", type=Path, default=REPO / "tools/package-versioned.py")
    parser.add_argument("--version", default="0.2.8")
    args = parser.parse_args()
    print(write_install(args.out.resolve(), args.packager.resolve(), args.version))


if __name__ == "__main__":
    sys.exit(main())
