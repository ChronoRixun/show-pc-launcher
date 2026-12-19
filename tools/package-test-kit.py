"""Build one manually installed PS4 test kit from a packaged runtime set."""

import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import re
import runpy
import sys
import tempfile
import zipfile


DOMAIN = b"show-pc-test-kit-v1\n"
LIMIT = 2 * 1024**3
GAMES = ("show20", "show21", "show22", "show23", "show24", "show24intl")
MIRROR = runpy.run_path(str(Path(__file__).with_name("mirror-index.py")))
CORE = r"(0|[1-9][0-9]{0,8})\.(0|[1-9][0-9]{0,8})\.(0|[1-9][0-9]{0,8})"
NUMBER = r"(0|[1-9][0-9]*)"
VERSION = re.compile(CORE + rf"(?:-beta\.{NUMBER})?")
ASSET = re.compile(r"[a-zA-Z0-9_+\-][a-zA-Z0-9._+\-]{0,122}\.zip")


def version_for(version, base):
    match = VERSION.fullmatch(base)
    if not match or len(base) > 48 or len(version) > 48:
        return False
    if match[4] is not None:
        prefix = base + ".test."
    else:
        major, minor, patch = map(int, match.groups()[:3])
        if patch == 999999999:
            return False
        prefix = f"{major}.{minor}.{patch + 1}-0.test."
    return re.fullmatch(re.escape(prefix) + r"[1-9][0-9]*", version) is not None


def unique_keys(pairs):
    result = dict(pairs)
    if len(pairs) != len(result):
        raise ValueError("A manifest field appears more than once.")
    return result


def release_tag(game, slug, override=None):
    tag = override if override is not None else f"test-{game}-{slug}"
    if MIRROR["version_of"](tag) or not re.fullmatch(rf"test-{game}-[a-z0-9]+(?:-[a-z0-9]+)*", tag):
        raise ValueError(f"Use a release tag of the form test-{game}-<slug>.")
    if len(tag) > 128:
        raise ValueError("The release tag is too long.")
    return tag


def ordinary(path):
    stat = path.lstat()
    if not path.is_file() or path.is_symlink() or getattr(stat, "st_file_attributes", 0) & 1024:
        raise ValueError(f"{path.name} must be a regular file.")
    return stat.st_size


def build(args):
    manifest = args.folder / "set.json"
    if not 0 < ordinary(manifest) <= 64 * 1024:
        raise ValueError("set.json is too large or empty.")
    set_bytes = manifest.read_bytes()
    if not 0 < len(set_bytes) <= 64 * 1024:
        raise ValueError("set.json changed while opening it.")
    runtime = json.loads(set_bytes, object_pairs_hook=unique_keys)
    if (set(runtime) - {"capabilities"} != {"schema", "game", "version", "channel", "min_launcher", "parts"}
            or runtime["schema"] != 1 or runtime["game"] not in GAMES or runtime["channel"] != "beta"
            or not version_for(runtime["version"], args.base)):
        raise ValueError("Choose a PS4 set with the test version for this base.")
    if (not args.title.strip() or len(args.title) > 80
            or any(ord(ch) < 32 or 127 <= ord(ch) <= 159 for ch in args.title)):
        raise ValueError("Give the test kit a plain title of up to 80 characters.")

    tag = release_tag(runtime["game"], args.slug, args.tag)
    parts = runtime["parts"]
    if [part["part"] for part in parts] != ["emulator", "server", "profile"]:
        raise ValueError("The set must list emulator, server and profile ZIPs in order.")
    names = set()
    total = len(set_bytes)
    for part in parts:
        name = part["name"]
        if (set(part) != {"part", "name", "size", "sha256", "version"} or not ASSET.fullmatch(name)
                or name.lower() in names or not re.fullmatch(r"[0-9a-f]{64}", part["sha256"])):
            raise ValueError("The set has an invalid or repeated ZIP name or checksum.")
        names.add(name.lower())
        if not 0 < part["size"] == ordinary(args.folder / name) < LIMIT:
            raise ValueError(f"{name} does not match the set's file size.")
        total += part["size"]
    if total >= LIMIT:
        raise ValueError("A GitHub release asset must be smaller than 2 GiB.")
    body = json.dumps({
        "schema": 1, "kind": "show-pc-test-kit", "game": runtime["game"], "version": runtime["version"],
        "base": args.base, "title": args.title, "created": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "set": {"size": len(set_bytes), "sha256": hashlib.sha256(set_bytes).hexdigest()},
    }, ensure_ascii=False, separators=(",", ":")).encode("utf-8")

    if args.out.suffix.lower() != ".zip" or args.out.exists():
        raise ValueError("Choose a new output .zip file.")
    with tempfile.TemporaryDirectory() as work:
        payload = Path(work) / "signed-message"
        payload.write_bytes(DOMAIN + body)
        signature, _ = MIRROR["sign_message"](args, payload, DOMAIN + body)
    with tempfile.TemporaryDirectory(dir=args.out.parent) as work:
        output = Path(work) / "kit.zip"
        with zipfile.ZipFile(output, "x", zipfile.ZIP_STORED) as kit:
            kit.writestr("kit.json", body)
            kit.writestr("kit.json.sig", signature)
            kit.writestr("set.json", set_bytes)
            for part in parts:
                name = part["name"]
                digest = hashlib.sha256()
                size = 0
                with (args.folder / name).open("rb") as source, kit.open(name, "w") as member:
                    while block := source.read(1024 * 1024):
                        size += len(block)
                        if size > part["size"]:
                            break
                        digest.update(block)
                        member.write(block)
                if size != part["size"] or digest.hexdigest() != part["sha256"]:
                    raise ValueError(f"{name} does not match the set's checksum.")
        if output.stat().st_size >= LIMIT:
            raise ValueError("A GitHub release asset must be smaller than 2 GiB.")
        # A competing process may have created the destination since the earlier check.
        os.link(output, args.out)
    return tag


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--folder", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--base", required=True)
    parser.add_argument("--title", required=True)
    parser.add_argument("--slug", default="test")
    parser.add_argument("--tag", help="Override the suggested test tag")
    parser.add_argument("--key", required=True, type=Path)
    secret = parser.add_mutually_exclusive_group(required=True)
    secret.add_argument("--pass-file", type=Path)
    secret.add_argument("--pass-dpapi", type=Path)
    parser.add_argument("--openssl")
    args = parser.parse_args()
    try:
        tag = build(args)
    except (OSError, ValueError, KeyError, TypeError, MIRROR["Failure"]) as error:
        print(f"Could not build test kit: {error}", file=sys.stderr)
        return 1
    print(f"Created {args.out.name}. Suggested pre-release tag: {tag}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
