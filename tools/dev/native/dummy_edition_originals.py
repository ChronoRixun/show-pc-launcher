"""Synthetic International Classic builder for the off-screen launcher checks."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import stat
import sys
import tempfile
import time


FILE_COUNT = 160
PAYLOADS = tuple(f"Synthetic original {i}\n".encode() for i in range(FILE_COUNT))
TOTAL_BYTES = sum(map(len, PAYLOADS))
MENUS = ("FRONTEND.PS4", "FRONTEND.LANG_EN", "HELP-FE.PS4_EN", "DYNAMICLOADINGSCREENS.LANG_EN",
         "PRESOSDS1.PS4", "PRESOSDS2.PS4")


def fixtures():
    groups = ("rosters",) * 10 + ("logos",) * 30 + ("uniforms",) * 114 + ("menus",) * 6
    return [(f"fixture-originals/{MENUS[i - 154] if group == 'menus' else f'input-{i:03d}.bin'}", group)
            for i, group in enumerate(groups)]


def items():
    return ((name, group, payload) for (name, group), payload in zip(fixtures(), PAYLOADS))


def digest(data):
    return hashlib.sha256(data).hexdigest()


def reparse(info):
    return stat.S_ISLNK(info.st_mode) or bool(getattr(info, "st_file_attributes", 0) & 0x400)


def ensure_plain_path(path):
    for component in (*reversed(path.parents), path):
        try:
            info = component.lstat()
        except FileNotFoundError:
            break
        if reparse(info):
            raise ValueError("Synthetic builder found a linked path")


def probe(root, name, expected):
    if root is None:
        return "missing", None, None
    path = root / name
    try:
        ensure_plain_path(path)
        info = path.lstat()
        if not stat.S_ISREG(info.st_mode) or info.st_nlink != 1:
            return "unreadable", None, None
        data = path.read_bytes()
    except FileNotFoundError:
        return "missing", None, None
    except (OSError, ValueError):
        return "unreadable", None, None
    found = digest(data)
    return ("original", found, data) if data == expected else ("changed", found, None)


def atomically_write(path, payload):
    ensure_plain_path(path)
    if path.exists() and path.lstat().st_nlink != 1:
        raise ValueError("Synthetic builder found a linked file")
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent, prefix="collect-", delete=False) as partial:
        temp = Path(partial.name)
        partial.write(payload)
    try:
        with temp.open("rb") as file:
            found = hashlib.file_digest(file, "sha256").hexdigest()
        if found != digest(payload):
            raise OSError("Synthetic copy verification failed")
        os.replace(temp, path)
    finally:
        temp.unlink(missing_ok=True)


def json_file(path, obj):
    atomically_write(path, json.dumps(obj, ensure_ascii=False).encode("utf-8"))


def original_modes(args):
    if args.report is None or (args.collect and args.originals is None):
        raise ValueError("Synthetic builder received incomplete arguments")
    for path in (args.game, args.source, args.originals, args.report):
        if path is not None:
            ensure_plain_path(path)
    for source in (args.game, args.source):
        dest = args.originals
        if dest is not None and source is not None and (dest.is_relative_to(source) or source.is_relative_to(dest)):
            raise ValueError("Synthetic builder found overlapping folders")
    mode = "collect" if args.collect else "check"
    print(f"Synthetic originals {mode} log {os.environ.get('USERPROFILE', '')}", file=sys.stderr)
    done = 0
    missing, inventory = [], []
    for index, (name, group, expected) in enumerate(items(), 1):
        saved = probe(args.originals, name, expected)[2]
        data = saved
        if data is None:
            state, found, data = probe(args.game, name, expected)
        if data is None:
            source_state, _, data = probe(args.source, name, expected)
            if data is None:
                row = dict(path=name, group=group, state=state, expected=digest(expected), found=found,
                           size=len(expected), where=str(args.game / name))
                if args.source is not None:
                    row["source_state"] = source_state
                missing.append(row)
        if data is not None and args.collect and saved is None:
            atomically_write(args.originals / name, data)
        inventory.append(dict(path=name, sha256=digest(expected), size=len(expected)))
        done += len(expected)
        print(f"originals {index}/{FILE_COUNT} {done}/{TOTAL_BYTES}", flush=True)
        pause = os.environ.get("LAUNCHER_FIXTURE_ORIGINALS_PAUSE")
        if args.collect and index == 1 and pause and Path(pause).is_file():
            time.sleep(90)
    if args.collect and not missing:
        json_file(args.originals / "originals.json",
                  {"schema": 1, "complete": True, "bytes": TOTAL_BYTES, "files": inventory})
    json_file(args.report, dict(schema=1, complete=not missing, checked=len(inventory), bytes=TOTAL_BYTES, files=missing))
    return 3 if missing else 0


def build(args):
    if args.out is None or args.source or args.report:
        raise ValueError("Synthetic builder received incomplete build arguments")
    with Path(os.environ["LAUNCHER_FIXTURE_BUILDS"]).open("a", encoding="utf-8") as calls:
        calls.write("store\n" if args.originals else "legacy\n")
    if args.originals:
        print(f"Synthetic edition build log {os.environ.get('USERPROFILE', '')}", file=sys.stderr)
    root = args.originals or args.game
    if args.originals and not (args.originals / "originals.json").is_file():
        raise ValueError("Synthetic originals inventory is missing")
    pack = dict(edition="intl-classic", revision="originals-fixture", base=[], files=[])
    for name, group, expected in items():
        if group == "menus":
            continue
        if probe(root, name, expected)[2] is None:
            raise ValueError("Synthetic build input failed verification")
        payload = f"Synthetic overlay for {name}\n".encode()
        atomically_write(args.out / "files" / name, payload)
        pack["base"].append(dict(path=name, sha256=digest(expected)))
        pack["files"].append(dict(path=name, size=len(payload), sha256=digest(payload)))
    json_file(args.out / "pack.json", pack)
    return 0


def main():
    parser = argparse.ArgumentParser()
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--check", action="store_true")
    modes.add_argument("--collect", action="store_true")
    parser.add_argument("--game", type=Path, required=True)
    for name in ("originals", "source", "report", "out"):
        parser.add_argument("--" + name, type=Path)
    args = parser.parse_args()
    try:
        if any(key.startswith("BB_") for key in os.environ):
            raise ValueError("Unexpected inherited engine variable")
        return original_modes(args) if args.check or args.collect else build(args)
    except (OSError, ValueError) as error:
        print(error, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
