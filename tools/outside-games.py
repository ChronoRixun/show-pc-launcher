#!/usr/bin/env python3
"""Build, sign and verify the signed list of outside games (docs/outside-games.md).

The input is APPROVED.json, written by hand: only versions somebody has checked are in it. This tool
never asks GitHub for a list of releases, so nothing gets on the list by itself.

Commands:
  build   --approved APPROVED.json --out DIR [--previous FILE] [--days N]
          Writes DIR/outside-games.json. sequence = that of --previous (default: the list already in
          DIR) + 1. generated = now, expires = now + 14 days. Removes a stale signature.
  sign    --key KEY.pem (--pass-file FILE | --pass-dpapi FILE) DIR/outside-games.json
          Signs with the release list's key (tools/mirror-index.py). The signature covers a fixed
          first line and the file's bytes, so it can't be used for any other signed file.
  verify  --pub KEY [--pub KEY] [--min-sequence N] DIR/outside-games.json
          The launcher's rules.
  check-zip --approved APPROVED.json --game KEY --version VERSION FILE.zip
          Compares a local ZIP's name, size and SHA-256 with its entry, then applies the launcher's rules
          to its file list, so that no version gets listed which players can't install. Refuses files
          that look like parts of a game or like a disc key, and names every file to look at by hand.
          Reads only: nothing is unpacked to disk or started, and a value is never printed.

APPROVED.json: {"games": [{"game", "repo", "offered", "releases": [{"tag", "version", "name", "size",
"sha256", "min_launcher"}], "withdrawn": ["0.4.9"]}]}
A release can also have "needs": what the author's notes ask of the PC, of "avx2", "fma" and "directx12".
"""

import argparse
import datetime
import hashlib
import json
from pathlib import Path
import re
import runpy
import sys
import tempfile
import zipfile

MIRROR = runpy.run_path(str(Path(__file__).with_name("mirror-index.py")))
Failure = MIRROR["Failure"]

DOMAIN = b"show-pc-outside-games-v1\n"
# What a version can ask of the PC (src/launcher/outside/machine.hpp).
NEEDS = ("avx2", "fma", "directx12")
FILE_NAME = "outside-games.json"
MAX_LIST = 64 * 1024
MAX_GAMES = 32
MAX_RELEASES = 10
MAX_WITHDRAWN = 100
MAX_PACKAGE = 2 * 1024 ** 3
NUMBER = r"(0|[1-9][0-9]{0,8})"
VERSION = re.compile(rf"{NUMBER}\.{NUMBER}\.{NUMBER}")
GAME = re.compile(r"[a-z0-9]{1,32}")
ZIP = re.compile(r"(?!\.)(?!.*\.\.)[A-Za-z0-9._-]{1,124}\.zip")
HASH = re.compile(r"[0-9a-f]{64}")
GAMES_HEADER = Path(__file__).resolve().parents[1] / "src/launcher/outside/games.hpp"
MAX_FILES = 4096
MAX_EXPANDED = 4 * 1024 ** 3
RESERVED = re.compile(r"(CON|PRN|AUX|NUL|CONIN\$|CONOUT\$|(COM|LPT)[0-9\u00b9\u00b2\u00b3])", re.I)
GAME_FILES = (".iso", ".elf", ".self", ".sprx", ".prx", ".sdat", ".edat", ".wad", ".pkg", ".dkey", ".rif", ".rap")
KEY_VALUE = re.compile(rb"(?<![0-9A-Za-z])[0-9A-Fa-f]{32}(?![0-9A-Za-z])")
# SDL's list of game controllers, which many programs contain: "<id>,<name>,a:b0,b:b1,..."
CONTROLLER = re.compile(rb",[^,\0]{1,120},[a-z+-]+:")


def _text(value, pattern):
    return isinstance(value, str) and pattern.fullmatch(value) is not None


def check_games(games):
    """The launcher's rules for the games; raises Failure."""
    exact, uint = MIRROR["_exact"], MIRROR["_uint"]
    if not isinstance(games, list) or len(games) > MAX_GAMES:
        raise Failure(f"games must be a list of at most {MAX_GAMES}")
    keys = set()
    for game in games:
        exact(game, ("game", "repo", "offered", "releases", "withdrawn"), "a game")
        key, repo = game["game"], game["repo"]
        if not _text(key, GAME) or key in keys:
            raise Failure(f"game {key!r} is not a plain key, or is listed twice")
        keys.add(key)
        if not isinstance(repo, str) or len(repo) > 200 or not MIRROR["repo_name"](repo):
            raise Failure(f"{key}: repo must be owner/name")
        if type(game["offered"]) is not bool:
            raise Failure(f"{key}: offered must be true or false")
        if not isinstance(game["releases"], list) or len(game["releases"]) > MAX_RELEASES:
            raise Failure(f"{key}: releases must be a list of at most {MAX_RELEASES}")
        if not isinstance(game["withdrawn"], list) or len(game["withdrawn"]) > MAX_WITHDRAWN:
            raise Failure(f"{key}: withdrawn must be a list of at most {MAX_WITHDRAWN}")
        versions = set()
        for version in game["withdrawn"]:
            if not _text(version, VERSION) or version in versions:
                raise Failure(f"{key}: withdrawn version {version!r} is not three plain numbers, or is there twice")
            versions.add(version)
        for release in game["releases"]:
            fields = ("tag", "version", "name", "size", "sha256", "min_launcher")
            exact(release, fields + (("needs",) if isinstance(release, dict) and "needs" in release else ()), f"{key}: a release")
            version = release["version"]
            if not _text(version, VERSION):
                raise Failure(f"{key}: version {version!r} is not three plain numbers")
            if version in versions:
                raise Failure(f"{key}: {version} is listed twice, or listed and withdrawn")
            versions.add(version)
            if release["tag"] not in (version, "v" + version):
                raise Failure(f"{key} {version}: the tag must be the version, with or without a v")
            if not _text(release["name"], ZIP):
                raise Failure(f"{key} {version}: {release['name']!r} is not a plain ZIP name")
            if not uint(release["size"], MAX_PACKAGE) or not release["size"]:
                raise Failure(f"{key} {version}: size must be 1 byte to 2 GiB")
            if not _text(release["sha256"], HASH):
                raise Failure(f"{key} {version}: sha256 must be 64 lowercase hex digits")
            if not isinstance(release["min_launcher"], str) or not MIRROR["is_version"](release["min_launcher"]):
                raise Failure(f"{key} {version}: min_launcher is not a version")
            needs = release.get("needs", [])
            if (not isinstance(needs, list) or not all(isinstance(need, str) and need in NEEDS for need in needs)
                    or len(set(needs)) != len(needs)):
                raise Failure(f"{key} {version}: needs may only name {', '.join(NEEDS)}, each once")


def load(data, where):
    try:
        return json.loads(data.decode("utf-8"), object_pairs_hook=MIRROR["_no_duplicates"],
                          parse_constant=MIRROR["_reject_constant"])
    except ValueError as error:
        raise Failure(f"{where} is not valid JSON: {error}") from None


def parse_list(body):
    if not body or len(body) > MAX_LIST or b"\0" in body:
        raise Failure("the list is empty, larger than 64 KiB or contains a null byte")
    document = load(body, "the list")
    MIRROR["_exact"](document, ("schema", "kind", "sequence", "generated", "expires", "games"), "the list")
    if type(document["schema"]) is not int or document["schema"] != 1 or document["kind"] != "show-pc-outside-games":
        raise Failure("the list is not schema 1 of the outside games")
    if not MIRROR["_uint"](document["sequence"], MIRROR["MAX_SEQUENCE"]):
        raise Failure("sequence must be an integer from 0 to 2^53 - 1")
    generated, expires = (MIRROR["parse_utc"](document[name]) for name in ("generated", "expires"))
    if generated is None or expires is None or not 0 < expires - generated <= MIRROR["MAX_LIFETIME"]:
        raise Failure("generated and expires must be UTC times, expires after generated and at most 31 days later")
    check_games(document["games"])
    return document


def check_list(body, signature, keys, *, now=None, min_sequence=None):
    """The launcher's whole check."""
    raw = MIRROR["decode_signature"](signature)
    if not any(MIRROR["ed25519_verify"](key, DOMAIN + body, raw) for key in keys):
        raise Failure("the signature does not verify with the given public keys")
    document = parse_list(body)
    now = int(datetime.datetime.now(datetime.timezone.utc).timestamp()) if now is None else now
    if now >= MIRROR["parse_utc"](document["expires"]):
        raise Failure(f"the list expired at {document['expires']}")
    if min_sequence is not None and document["sequence"] < min_sequence:
        raise Failure(f"sequence {document['sequence']} is lower than {min_sequence}")
    return document


def read_approved(path):
    document = load(Path(path).read_bytes(), str(path))
    MIRROR["_exact"](document, ("games",), "the approved file")
    check_games(document["games"])
    return document["games"]


def parse_now(value):
    now = MIRROR["parse_utc"](value) if value else int(datetime.datetime.now(datetime.timezone.utc).timestamp())
    if now is None:
        raise Failure("--now must look like 2026-12-24T08:00:00Z")
    return now


def build(args):
    games = read_approved(args.approved)
    if not 1 <= args.days <= 31:
        raise Failure("--days must be 1 to 31")
    out = Path(args.out)
    target = out / FILE_NAME
    previous = Path(args.previous) if args.previous else target
    if args.previous and not previous.is_file():
        raise Failure(f"{previous} does not exist")
    sequence = parse_list(previous.read_bytes())["sequence"] + 1 if previous.is_file() else 1
    now = parse_now(args.now)
    document = {"schema": 1, "kind": "show-pc-outside-games", "sequence": sequence, "generated": MIRROR["utc"](now),
                "expires": MIRROR["utc"](now + args.days * 24 * 3600), "games": games}
    body = (json.dumps(document, indent=1, ensure_ascii=True) + "\n").encode("ascii")
    parse_list(body)
    out.mkdir(parents=True, exist_ok=True)
    target.with_name(FILE_NAME + ".sig").unlink(missing_ok=True)
    target.write_bytes(body)
    print(f"wrote {target}: sequence {sequence}, {len(games)} games, expires {document['expires']}")


def sign(args):
    path = Path(args.list)
    body = path.read_bytes()
    parse_list(body)
    with tempfile.TemporaryDirectory(prefix="outside-games-") as work:
        message = Path(work) / "message"
        message.write_bytes(DOMAIN + body)
        signature, _ = MIRROR["sign_message"](args, message, DOMAIN + body)
    target = path.with_name(path.name + ".sig")
    target.write_bytes(signature)
    print(f"wrote {target}")


def verify(args):
    path = Path(args.list)
    document = check_list(path.read_bytes(), path.with_name(path.name + ".sig").read_bytes(), MIRROR["read_public_keys"](args.pub),
                          now=parse_now(args.now), min_sequence=args.min_sequence)
    print(f"OK: sequence {document['sequence']}, expires {document['expires']}")
    for game in document["games"]:
        listed = ", ".join(release["version"] for release in game["releases"]) or "none"
        print(f"  {game['game']} ({game['repo']}): {listed}{'' if game['offered'] else ' (switched off)'}"
              f"{'; withdrawn ' + ', '.join(game['withdrawn']) if game['withdrawn'] else ''}")


def known_programs(header=GAMES_HEADER):
    """The repository and program of every game the launcher knows, from its own table."""
    rows = re.findall(r'known\{\{"([a-z0-9]+)", "([^"]+)"\}, (?:"[^"]*", )*"([^"]+\.exe)"', header.read_text(encoding="utf-8"))
    if not rows:
        raise Failure(f"no game found in {header}")
    return {game: (repo, program) for game, repo, program in rows}


def key_values(stream, size=16 * 1024 ** 2):
    """How many values shaped like a disc key a file has, whatever its size, and how many are controller ids."""
    found = controllers = base = 0
    last, data = -1, b""
    while True:
        block = stream.read(size)
        data += block
        for value in KEY_VALUE.finditer(data):
            if block and value.start() > len(data) - 200:
                break  # judged with the next block, when what follows it is known
            if base + value.start() <= last or (base and not value.start()):
                continue  # counted already, or the rest of a longer number
            last = base + value.start()
            found += 1
            controllers += CONTROLLER.match(data, value.end()) is not None
        if not block:
            return found, controllers
        cut = max(0, len(data) - 400)
        base, data = base + cut, data[cut:]


def mentions(archive, entry, word, size=16 * 1024 ** 2):
    """Whether a file has `word` (lower case) as plain or as wide text, in any case."""
    wide = b"\0".join(bytes([value]) for value in word)
    kept = b""
    with archive.open(entry) as stream:
        while block := stream.read(size):
            data = (kept + block).lower()
            if word in data or wide in data:
                return True
            kept = data[-2 * len(word):]
    return False


def safe_part(part):
    """input_paths.cpp, safe_component."""
    return bool(part) and len(part.encode("utf-16-le")) <= 510 and part[-1] not in ". " and \
        not re.search(r'[<>:"/\\|?*\x00-\x1f\x7f-\x9f]', part) and not RESERVED.fullmatch(part.split(".")[0].rstrip(" "))


def check_archive(path, program):
    """The launcher's rules for a ZIP's file list; returns the files to look at by hand."""
    look, seen, total, has_program = [], {}, 0, False
    with zipfile.ZipFile(path) as archive:
        entries = archive.infolist()
        if len(entries) > MAX_FILES:
            raise Failure(f"more than {MAX_FILES} entries")
        for entry in entries:
            # zipfile turns a backslash into '/'; the launcher refuses the stored name.
            name, folder = entry.orig_filename, entry.is_dir()
            parts = (name[:-1] if folder else name).split("/")
            if not all(safe_part(part) for part in parts):
                raise Failure(f"unsafe name {name!r}")
            if entry.flag_bits & 1:
                raise Failure(f"{name} is encrypted")
            if entry.compress_type not in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
                raise Failure(f"{name} uses a compression method the launcher can't read")
            kind = (entry.external_attr >> 16) & 0o170000
            if entry.external_attr & 0x448 or (entry.create_system == 3 and kind not in (0, 0o040000 if folder else 0o100000)):
                raise Failure(f"{name} is a link or a device")
            key = "/".join(parts).lower()
            if seen.get(key, folder) != folder or (key in seen and not folder):
                raise Failure(f"{name} is in the ZIP twice, as Windows sees it")
            seen[key] = folder
            for depth in range(1, len(parts)):
                if seen.setdefault("/".join(parts[:depth]).lower(), True) is not True:
                    raise Failure(f"{name} lies in something that is a file")
            if folder:
                continue
            total += entry.file_size
            if total > MAX_EXPANDED:
                raise Failure("larger than 4 GiB when unpacked")
            has_program |= name == program and entry.file_size > 0
            if name.lower().endswith(GAME_FILES):
                raise Failure(f"{name} looks like a part of a game or a key")
            with archive.open(entry) as stream:
                found, controllers = key_values(stream)
            if name == program and mentions(archive, entry, b"discord"):
                look.append(f"{name}: mentions Discord, which already shows the game through the launcher")
            if found > controllers:
                look.append(f"{name}: has a value shaped like a disc key")
            if name.lower().endswith((".exe", ".dll", ".bat", ".cmd", ".ps1", ".vbs", ".js", ".msi", ".scr", ".com")) and name != program:
                look.append(f"{name}: a second program or script")
    if not has_program:
        raise Failure(f"{program} isn't at the top of the ZIP")
    return look


def check_zip(args):
    entry = next((release for game in read_approved(args.approved) if game["game"] == args.game
                  for release in game["releases"] if release["version"] == args.version), None)
    if entry is None:
        raise Failure(f"{args.game} {args.version} is not in {args.approved}")
    path = Path(args.zip)
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        while block := stream.read(1024 * 1024):
            digest.update(block)
    found = {"name": path.name, "size": path.stat().st_size, "sha256": digest.hexdigest()}
    different = [name for name, value in found.items() if entry[name] != value]
    if different:
        raise Failure(f"{path.name} differs from the approved entry: {', '.join(different)}")
    print(f"OK {path.name}: name, size and SHA-256 match {args.game} {args.version}")
    programs = known_programs() if args.program is None else {args.game: (None, args.program)}
    if args.game not in programs:
        raise Failure(f"the launcher doesn't know {args.game}")
    try:
        look = check_archive(path, programs[args.game][1])
    except (zipfile.BadZipFile, NotImplementedError, RuntimeError, UnicodeError) as error:
        raise Failure(f"{path.name} can't be read: {error}") from None
    print("OK: the launcher can install it")
    for line in look:
        print(f"LOOK AT {line}")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    command = commands.add_parser("build")
    command.add_argument("--approved", required=True)
    command.add_argument("--out", required=True)
    command.add_argument("--previous")
    command.add_argument("--days", type=int, default=14)
    command.add_argument("--now", help=argparse.SUPPRESS)
    command.set_defaults(run=build)
    command = commands.add_parser("sign")
    command.add_argument("--key", required=True)
    command.add_argument("--pass-file")
    command.add_argument("--pass-dpapi")
    command.add_argument("--openssl")
    command.add_argument("list")
    command.set_defaults(run=sign)
    command = commands.add_parser("verify")
    command.add_argument("--pub", action="append", required=True)
    command.add_argument("--min-sequence", type=int)
    command.add_argument("--now", help=argparse.SUPPRESS)
    command.add_argument("list")
    command.set_defaults(run=verify)
    command = commands.add_parser("check-zip")
    command.add_argument("--approved", required=True)
    command.add_argument("--game", required=True)
    command.add_argument("--version", required=True)
    command.add_argument("--program", help=argparse.SUPPRESS)  # tests
    command.add_argument("zip")
    command.set_defaults(run=check_zip)
    args = parser.parse_args(argv)
    try:
        args.run(args)
    except (Failure, OSError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
