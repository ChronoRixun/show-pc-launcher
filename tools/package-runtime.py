"""Build a game's runtime set (set.json, one ZIP per part, SHA256SUMS.txt) from a staged runtime folder.

    python -B tools/package-runtime.py --runtime <folder> --version 0.2.9 --out <new folder> [--previous <set.json>]

The runtime folder has the slot shape that package-versioned.py --stage-only writes: manifests/runtime.txt,
manifests/<release>/{emulator,server,profile}.json and runtime/<release>/{emulator,server,tools/profile}.
Every listed file is verified, and nothing unlisted may be present. The output is deterministic: the same
inputs give the same bytes. With --previous, a part whose ZIP equals the earlier set's keeps that set's
part version and asset name, so a launcher that has it cached does not download it again.
See docs/game-channel.md.
"""
import argparse
import hashlib
from io import BytesIO
import json
from pathlib import Path
import re
import shutil
import sys
from uuid import uuid4
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo

# Isolated mode (python -I) and runpy leave this folder out of the search path.
sys.path.insert(0, str(Path(__file__).resolve().parent))
from engine_notices import check_utf8_range_notice  # noqa: E402

PARTS = {"emulator": "emulator", "server": "server", "profile": "tools/profile"}
VERSION = re.compile(r"(0|[1-9]\d{0,8})\.(0|[1-9]\d{0,8})\.(0|[1-9]\d{0,8})(?:-[0-9a-z]+(?:\.[0-9a-z]+)*)?", re.ASCII)
CAPABILITY = re.compile(r"[a-z0-9-]{1,64}", re.ASCII)
ZIP_TIME = (1980, 1, 1, 0, 0, 0)
# Show 21 and Show 22 have two server parts: the launcher picks one by the capability, so a set names exactly
# one, and its server part has that one's entry file.
SERVER_SHAPES = {"offline-only-v1": "server.py", "card-import-v1": "olserver.py"}


def digest(data):
    return hashlib.sha256(data).hexdigest()


def check_version(value):
    if not VERSION.fullmatch(value):
        raise ValueError(f"Expected a version such as 0.2.9 or 0.2.10-beta.1: {value}")
    return value


def ordinary_tree(folder):
    """Every file below folder, by forward-slash path, refusing links and junctions."""
    found = {}
    for path in folder.rglob("*"):
        attributes = getattr(path.lstat(), "st_file_attributes", 0)
        if path.is_symlink() or attributes & 1024:
            raise ValueError(f"Links are not packaged: {path}")
        if path.is_file():
            found[path.relative_to(folder).as_posix()] = path
    return found


def read_runtime(root):
    """The staged runtime's part manifests and verified file bytes, in manifest order."""
    release = (root / "manifests/runtime.txt").read_text(encoding="ascii").strip()
    check_version(release)
    parts = {}
    for part, folder in PARTS.items():
        manifest = json.loads((root / "manifests" / release / f"{part}.json").read_bytes())
        if manifest.get("schema") != 1 or manifest.get("part") != part or manifest.get("version") != release:
            raise ValueError(f"The {part} manifest does not describe release {release}.")
        component = root / "runtime" / release / folder
        present = ordinary_tree(component)
        listed = [entry["path"] for entry in manifest["files"]]
        if sorted(present) != sorted(listed):
            extra = sorted(set(present) - set(listed))
            missing = sorted(set(listed) - set(present))
            raise ValueError(f"The {part} folder does not match its manifest (extra {extra[:3]}, missing {missing[:3]}).")
        if part == "emulator":
            check_utf8_range_notice(present)
        files = []
        for entry in manifest["files"]:
            data = present[entry["path"]].read_bytes()
            if len(data) != entry["size"] or digest(data) != entry["sha256"]:
                raise ValueError(f"{part}/{entry['path']} does not match its manifest.")
            files.append((entry["path"], data))
        parts[part] = files
    return parts


def part_zip(files):
    """A ZIP of one part's files, in manifest order, with fixed metadata."""
    buffer = BytesIO()
    with ZipFile(buffer, "w") as archive:
        for name, data in files:
            info = ZipInfo(name, date_time=ZIP_TIME)
            info.create_system = 0
            info.external_attr = 0
            info.compress_type = ZIP_DEFLATED
            archive.writestr(info, data, compress_type=ZIP_DEFLATED, compresslevel=9)
    return buffer.getvalue()


def build(runtime, version, game, min_launcher, previous=None, *, mod_overlay=False, capabilities=()):
    """The set's files: {asset name: bytes}, set.json and SHA256SUMS.txt included."""
    check_version(version)
    check_version(min_launcher)
    capabilities = [*capabilities, "mod-overlay-v1"] if mod_overlay else list(capabilities)
    shape = [name for name in SERVER_SHAPES if name in capabilities] if game in ("show21", "show22") else []
    if game in ("show21", "show22") and len(shape) != 1:
        raise ValueError(f"{game} needs exactly one of --capability offline-only-v1 and --capability card-import-v1.")
    if capabilities:
        if any(not CAPABILITY.fullmatch(name) for name in capabilities) or len(set(capabilities)) != len(capabilities):
            raise ValueError("Capabilities must be unique lowercase identifiers of 1 to 64 letters, digits or hyphens.")
        if "mod-overlay-v1" in capabilities and game not in ("show23", "show24", "show24intl"):
            raise ValueError("mod-overlay-v1 applies to Show 23 and Show 24.")
        if "card-import-v1" in capabilities and game not in ("show21", "show22"):
            raise ValueError("card-import-v1 applies to Show 21 and Show 22.")
        for name in ("mod-folder-files-v1", "face-import-v1"):
            if name in capabilities and game != "show24":
                raise ValueError(f"{name} applies to Show 24.")
        if "mod-folder-files-v1" in capabilities and "mod-overlay-v1" not in capabilities:
            raise ValueError("mod-folder-files-v1 needs mod-overlay-v1.")
        core, _, prerelease = min_launcher.partition("-")
        minimum = tuple(map(int, core.split(".")))
        if minimum < (1, 5, 0) or (minimum == (1, 5, 0) and prerelease):
            raise ValueError("Capabilities need --min-launcher 1.5.0 or later.")
    earlier = {}
    if previous is not None:
        listed = json.loads(previous.read_bytes())
        if listed.get("schema") != 1 or listed.get("game") != game:
            raise ValueError("--previous must be an earlier set.json of the same game.")
        earlier = {entry["part"]: entry for entry in listed["parts"]}
    assets, entries = {}, []
    for part, files in read_runtime(runtime).items():
        if part == "profile" and (game == "show24intl") != bool(dict(files).get("edition/build_overlay.py")):
            raise ValueError("Only show24intl requires the edition builder in its profile.")
        if part == "server" and shape:
            entry_files = [name for name in SERVER_SHAPES.values() if name in dict(files)]
            if entry_files != [SERVER_SHAPES[shape[0]]]:
                raise ValueError(f"A {game} set with {shape[0]} needs {SERVER_SHAPES[shape[0]]} as its only server entry file.")
        data = part_zip(files)
        sha = digest(data)
        kept = earlier.get(part)
        if kept and kept["sha256"] == sha and kept["size"] == len(data):
            part_version, name = kept["version"], kept["name"]
        else:
            part_version, name = version, f"{game}-{part}-{version}.zip"
        assets[name] = data
        entries.append({"part": part, "version": part_version, "name": name, "size": len(data), "sha256": sha})
    if len(assets) != len(PARTS):
        raise ValueError("Two parts would share one asset name.")
    channel = "beta" if "-" in version else "stable"
    manifest = {"schema": 1, "game": game, "version": version, "channel": channel,
                "min_launcher": min_launcher, "parts": entries}
    if capabilities:
        manifest["capabilities"] = capabilities
    assets["set.json"] = (json.dumps(manifest, indent=2) + "\n").encode("ascii")
    assets["SHA256SUMS.txt"] = "".join(f"{digest(data)}  {name}\n" for name, data in sorted(assets.items())).encode("ascii")
    return assets


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--runtime", type=Path, required=True, help="Staged runtime folder in the slot shape")
    parser.add_argument("--version", required=True, help="Version of this runtime set, given explicitly")
    parser.add_argument("--game", default="show23")
    parser.add_argument("--min-launcher", help="Oldest launcher that may install the set (default: --version)")
    parser.add_argument("--previous", type=Path, help="set.json of the set this one follows")
    parser.add_argument("--mod-overlay", action="store_true", help="Declare BBMODS1 support in the emulator")
    parser.add_argument("--capability", action="append", default=[], metavar="NAME", help="Declare a set capability (repeatable)")
    parser.add_argument("--out", type=Path, required=True, help="New folder for the release assets")
    args = parser.parse_args()
    try:
        if args.out.exists():
            raise ValueError(f"Choose a new output folder: {args.out}")
        assets = build(args.runtime.resolve(), args.version, args.game, args.min_launcher or args.version,
                       args.previous.resolve() if args.previous else None, mod_overlay=args.mod_overlay,
                       capabilities=args.capability)
        args.out.parent.mkdir(parents=True, exist_ok=True)
        stage = args.out.parent / (".runtime-set-" + uuid4().hex)
        stage.mkdir()
        try:
            for name, data in assets.items():
                (stage / name).write_bytes(data)
            stage.rename(args.out)
        finally:
            if stage.exists():
                shutil.rmtree(stage)
        for name, data in sorted(assets.items()):
            print(f"{args.out / name} ({len(data)} bytes, SHA-256 {digest(data)})")
    except (OSError, ValueError, KeyError, TypeError) as error:
        sys.exit(str(error))


if __name__ == "__main__":
    main()
