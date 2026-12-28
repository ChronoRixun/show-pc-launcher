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
  upload  --site CHECKOUT [--publish SHA256] [--wait SECONDS] DIR/outside-games.json
          Without --publish it changes nothing and says what it would do. Either way it first checks the
          signature with the launcher's own keys, that every game is one the launcher knows, that the
          sequence is higher than the live list's, and that each listed ZIP has the same name, size and
          SHA-256 on GitHub. --publish needs the list's own SHA-256, which the dry run prints, so exactly
          the list somebody has looked at goes out. Then it commits and pushes the list with its signature
          in the release list site's checkout, and reads both back until the site serves these bytes.
  restore --site CHECKOUT --out DIR [--off] [--withdraw GAME:VERSION]
          The way back. Writes a new, unsigned list with the content of the last different one that was
          live. Launchers refuse a lower sequence than they have seen, so the old file itself can't come
          back. Versions withdrawn since then stay withdrawn. --off instead keeps the live content and
          switches every game off; who has a version keeps it and isn't warned. --withdraw keeps the live
          content too and withdraws this version: who has it is told and asked before every start. That is
          the quick way when a version is bad, also when it is the only one. Then sign and upload it like any other list.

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
import shlex
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.error
import zipfile

MIRROR = runpy.run_path(str(Path(__file__).with_name("mirror-index.py")))
Failure = MIRROR["Failure"]

DOMAIN = b"show-pc-outside-games-v1\n"
# What a version can ask of the PC (src/launcher/outside/machine.hpp).
NEEDS = ("avx2", "fma", "directx12")
# The server some programs bring along (src/launcher/outside/local_server.hpp): its fields, and the words filled in.
SERVER_FIELDS = ("program", "arguments", "ready", "game_arguments", "content", "from_folder", "from_image")
SERVER_WORDS = {"arguments": {"program", "game", "content", "progress", "port", "port2"}, "from_folder": {"program", "game", "content"}}
SERVER_WORDS["game_arguments"], SERVER_WORDS["from_image"] = SERVER_WORDS["arguments"], SERVER_WORDS["from_folder"] | {"read_image"}
PLAIN_NAME = re.compile(r"(?![.])[A-Za-z0-9._-]{1,64}(?<![.])")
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


def check_server(server, where):
    """The launcher's rules for a local server, and that every word in braces is known where it stands."""
    MIRROR["_exact"](server, SERVER_FIELDS, where)
    program, ready = server["program"], server["ready"]
    if not isinstance(program, str) or not program.endswith(".exe") or not all(PLAIN_NAME.fullmatch(part) for part in program.split("/")):
        raise Failure(f"{where}: program must be an .exe in the ZIP")
    if not _text(ready, re.compile(r"/[A-Za-z0-9/_-]{0,63}")):
        raise Failure(f"{where}: ready must be a plain address like /health")
    for field in SERVER_FIELDS:
        if field in ("program", "ready"):
            continue
        values = server[field]
        if not isinstance(values, list) or len(values) > 32:
            raise Failure(f"{where}: {field} must be a list of at most 32")
        for value in values:
            if field == "content":
                if not _text(value, PLAIN_NAME):
                    raise Failure(f"{where}: content may only have plain file names, not {value!r}")
            elif not _text(value, re.compile(r"[ !#-~]{1,200}")):
                raise Failure(f"{where}: {field} has a text the launcher refuses: {value!r}")
            elif re.search(r"[{}]", re.sub(r"\{(" + "|".join(sorted(SERVER_WORDS[field])) + r")\}", "", value)):
                raise Failure(f"{where}: {field} has a word in braces the launcher doesn't know there: {value!r}")
    # The launcher's rule: the list starts the author's own scripts, which lie in the folder the server lies in, and has
    # no code of its own. -B always stands first: without it Python writes files beside the program. No word after the
    # script names another place on the PC, in the network or beside the program, and {game} only follows --dump.
    folder = "{program}/" + program.split("/")[0] + "/"
    for field in ("arguments", "from_folder"):
        words = server[field]
        if field == "from_folder" and not words:
            continue
        if "/" not in program or len(words) < 2 or words[0] != "-B" or not words[1].startswith(folder) or not words[1].endswith(".py") or \
                not PLAIN_NAME.fullmatch(words[1][len(folder):]):
            raise Failure(f"{where}: {field} must start with -B and a script of the ZIP, {folder}....py")
        for before, word in zip(words[1:], words[2:]):
            if re.search(r"[\\:]|\.\.|//|^/|=/|\{program\}", word):
                raise Failure(f"{where}: {field} may not name another place: {word!r}")
            if "{game}" in word and (field != "from_folder" or word != "{game}" or before != "--dump"):
                raise Failure(f"{where}: {field} may only read the player's copy, with --dump {{game}}: {word!r}")
    if server["from_image"] not in ([], ["-B", "{read_image}", "{game}", "{content}"]):
        raise Failure(f"{where}: from_image is empty or asks for the launcher's own reader: -B {{read_image}} {{game}} {{content}}")
    for word in server["game_arguments"]:
        if word != "--online" and not re.fullmatch(r"--[a-z-]{1,38}=\{port2?\}", word):
            raise Failure(f"{where}: game_arguments may have --online and options with a port, like --server-port={{port}}, not {word!r}")
    if not any("{progress}" in value for value in server["arguments"]):
        raise Failure(f"{where}: without {{progress}} the player's progress would lie in the program's folder")
    if server["content"] and not server["from_folder"] and not server["from_image"]:
        raise Failure(f"{where}: content is needed, but nothing says how to read it")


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
            exact(release, fields + tuple(name for name in ("needs", "server", "copies_data") if isinstance(release, dict) and name in release), f"{key}: a release")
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
            if type(release.get("copies_data", True)) is not bool:
                raise Failure(f"{key} {version}: copies_data must be true or false")
            if "server" in release:
                check_server(release["server"], f"{key} {version}: server")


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
    write_list(out, games, sequence, parse_now(args.now), args.days)


def write_list(out, games, sequence, now, days):
    document = {"schema": 1, "kind": "show-pc-outside-games", "sequence": sequence, "generated": MIRROR["utc"](now),
                "expires": MIRROR["utc"](now + days * 24 * 3600), "games": games}
    body = (json.dumps(document, indent=1, ensure_ascii=True) + "\n").encode("ascii")
    parse_list(body)
    target = Path(out) / FILE_NAME
    target.parent.mkdir(parents=True, exist_ok=True)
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
    """The repository and program of every game the launcher knows, from its own table, and whether players have it."""
    rows = re.findall(r'known\{\{"([a-z0-9]+)", "([^"]+)"\}, (?:"[^"]*", )*"([^"]+\.exe)",\s*\{"[^;]*?\}\}\}\}\}, (?:true|false), (true|false)', header.read_text(encoding="utf-8"))
    if not rows:
        raise Failure(f"no game found in {header}")
    return {game: (repo, program, players == "true") for game, repo, program, players in rows}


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
            if not entry.flag_bits & 0x800:
                # Python reads such a name in the old DOS code page. The launcher takes it only when it is UTF-8.
                try:
                    name.encode("cp437").decode("utf-8")
                except UnicodeError:
                    raise Failure(f"{name}: the name isn't stored as UTF-8, so the launcher can't unpack this ZIP") from None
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
        if "server" in entry:
            check_server_files(path, entry["server"])
    except (zipfile.BadZipFile, NotImplementedError, RuntimeError, UnicodeError) as error:
        raise Failure(f"{path.name} can't be read: {error}") from None
    print("OK: the launcher can install it")
    for line in look:
        print(f"LOOK AT {line}")


def check_server_files(path, server):
    """The server's program, and everything its arguments name in the program's folder, is in the ZIP."""
    with zipfile.ZipFile(path) as archive:
        there = {name for name in archive.namelist() if not name.endswith("/")}
    named = [server["program"]] + [value.removeprefix("{program}/") for field in ("arguments", "from_folder", "from_image")
                                   for value in server[field] if value.startswith("{program}/")]
    missing = sorted(set(named) - there)
    if missing:
        raise Failure(f"the server needs {', '.join(missing)}, which isn't in the ZIP")
    print(f"OK: the server's {len(set(named))} files are in the ZIP")


def upload_keys(args):
    """The launcher's own keys. Another key is only for tests, never for the real address."""
    real = args.base_url.rstrip("/") == MIRROR["BASE_URL"]
    if args.pub and real:
        raise Failure("lists for the real address are only checked with the launcher's own keys; leave out --pub")
    return MIRROR["read_public_keys"](args.pub) if args.pub else MIRROR["launcher_keys"]()


def site_checkout(path):
    site = Path(path)
    if not (site / ".git").exists() or not (site / "CNAME").is_file():
        raise Failure(f"--site must be the checkout of the release list site (with CNAME), not {site}")
    return site


def live_list(args, keys, fetch):
    """The list players get now with its bytes, or (None, None) when there is none yet. An address that can't
    be read is a failure: it must never look like "no list yet"."""
    address = f"{args.base_url.rstrip('/')}/{FILE_NAME}"
    try:
        body = fetch(address)
    except urllib.error.HTTPError as error:
        if error.code == 404:
            return None, None
        raise Failure(f"{address} can't be read: {error}") from None
    except (urllib.error.URLError, OSError) as error:
        raise Failure(f"{address} can't be read: {error}") from None
    try:
        signature = fetch(address + ".sig")
    except (urllib.error.URLError, OSError) as error:
        raise Failure(f"{address}.sig can't be read: {error}") from None
    return check_list(body, signature, keys, now=0), (body, signature)  # an expired one counts too


def github_assets(repo, tag):
    """What GitHub says about a published release's files: name -> (size, SHA-256)."""
    result = subprocess.run(["gh", "api", f"repos/{repo}/releases/tags/{tag}"], capture_output=True, text=True, encoding="utf-8", check=False)
    if result.returncode:
        raise Failure(f"{repo} {tag}: GitHub doesn't show this release: {result.stderr.strip()[:200]}")
    release = json.loads(result.stdout)
    if release.get("draft"):
        raise Failure(f"{repo} {tag} is still a draft")
    return {asset["name"]: (asset["size"], (asset.get("digest") or "").removeprefix("sha256:")) for asset in release.get("assets") or []}


def content(document):
    """What a list offers, version by version, as short lines."""
    lines = []
    for game in document["games"] if document else []:
        head = f"{game['game']} ({game['repo']})"
        lines.append(f"{head}: {'offered' if game['offered'] else 'switched off'}")
        lines += [f"{head}: version {release['version']}, {release['size']} bytes, {release['sha256']}, launcher {release['min_launcher']}, "
                  f"needs {', '.join(release.get('needs', [])) or 'nothing'}, copies the large files: {'yes' if release.get('copies_data', True) else 'no'}, "
                  f"server {json.dumps(release['server'], sort_keys=True) if 'server' in release else 'none'}" for release in game["releases"]]
        lines += [f"{head}: withdrawn {version}" for version in game["withdrawn"]]
    return lines


def upload(args, fetch=None, assets=None, sleep=None, log=print):
    fetch, assets, sleep = fetch or MIRROR["fetch_live"], assets or github_assets, sleep or time.sleep
    path = Path(args.list)
    if path.name != FILE_NAME:
        raise Failure(f"the list must be called {FILE_NAME}")
    keys = upload_keys(args)
    body, signature = path.read_bytes(), path.with_name(FILE_NAME + ".sig").read_bytes()
    digest = hashlib.sha256(body).hexdigest()
    document = check_list(body, signature, keys)
    known = known_programs()
    for game in document["games"]:
        if known.get(game["game"], (None,))[0] != game["repo"]:
            raise Failure(f"the launcher doesn't know {game['game']} from {game['repo']}")
        if not known[game["game"]][2]:
            raise Failure(f"{game['game']} isn't for players yet (games.hpp), so the public list must not name it")
    site = site_checkout(args.site)
    live, live_files = live_list(args, keys, fetch)
    def on_github(game, release):
        """Empty when GitHub has exactly the listed file."""
        try:
            found = assets(game["repo"], release["tag"]).get(release["name"])
        except (Failure, OSError) as error:
            return str(error)
        return "" if found == (release["size"], release["sha256"]) else (
            f"{game['game']} {release['version']}: on GitHub {release['name']} is {found or 'missing'}, in the list {(release['size'], release['sha256'])}")

    same_live = [(game["game"], release) for game in live["games"] if game["offered"] for release in game["releases"]] if live else []
    refused = []
    for game in document["games"]:
        for release in game["releases"] if game["offered"] else []:
            if problem := on_github(game, release):
                # What is live anyway gets no worse, and must not hold up a withdrawal.
                if (game["game"], release) in same_live:
                    log(f"WARNING, already live: {problem}. Look at it: perhaps players can't download it any more")
                else:
                    refused.append(problem)
    if live_files == (body, signature):
        log(f"already live: sequence {document['sequence']}, expires {document['expires']}")
        return False
    if live and document["sequence"] <= live["sequence"]:
        raise Failure(f"sequence {document['sequence']} isn't higher than the live list's {live['sequence']}; build it with --previous")
    # What players were told must not be taken back by accident, for instance by building from an approved file
    # that nobody changed after a withdrawal.
    now_listed = {game["game"]: game for game in document["games"]}
    for game in live["games"] if live else []:
        new = now_listed.get(game["game"], {"withdrawn": [], "releases": []})
        lost = [version for version in game["withdrawn"] if version not in new["withdrawn"]]
        if lost and lost != (args.unwithdraw or []):
            raise Failure(f"{game['game']}: {', '.join(lost)} is withdrawn in the live list and not in this one. Correct the approved "
                          f"file, or say it with --unwithdraw {' --unwithdraw '.join(lost)}")
        files = {release["version"]: release["sha256"] for release in game["releases"]}
        for release in new["releases"]:
            if files.get(release["version"], release["sha256"]) != release["sha256"]:
                raise Failure(f"{game['game']} {release['version']} is live with another SHA-256. Who has it would never get the new file, "
                              "because launchers go by the number: the author has to give it a new one")
    if refused:
        raise Failure(refused[0])
    log(f"checked: signature, games, sequence {live['sequence'] if live else 'none'} -> {document['sequence']}, every new ZIP as on GitHub")
    old, new = content(live), content(document)
    for line in [f"- {line}" for line in old if line not in new] + [f"+ {line}" for line in new if line not in old] or ["the same content as the live list"]:
        log(f"  {line}")
    log(f"  valid until {document['expires']}")
    folder = MIRROR["SITE_FOLDER"]
    names = [f"{folder}/{FILE_NAME}", f"{folder}/{FILE_NAME}.sig"]
    commands = [["pull", "--ff-only", "--quiet"], ["add", "--", *names],
                ["commit", "--quiet", "-m", f"Update the list of outside games ({document['sequence']})", "--", *names],
                ["push", "--quiet", "origin", "HEAD"]]
    if not args.publish:
        for command in commands:
            log("would run: git " + shlex.join(command))
        log(f"DRY RUN: nothing was changed. This list's SHA-256, which --publish needs: {digest}")
        return False
    if args.publish != digest:
        raise Failure("--publish must be the SHA-256 the dry run printed for exactly this list; nothing was changed")

    git = MIRROR["git"]
    identity = MIRROR["publisher"](site)
    if git(site, "status", "--porcelain", capture=True).strip():
        raise Failure(f"{site} has uncommitted changes; commit or discard them first")
    git(site, *commands[0])
    if git(site, "rev-list", "--count", "@{upstream}..HEAD", capture=True).strip() != "0":
        raise Failure(f"{site} has commits that were never pushed; look at them first")
    target = site / folder / FILE_NAME
    # The committed bytes: in the working folder Git may have changed the line ends.
    if file_at(site, "HEAD", names[0]) != (live_files[0] if live_files else None):
        raise Failure("the site's checkout and the live list differ; somebody may just be publishing. Nothing was changed")
    before = git(site, "rev-parse", "HEAD", capture=True).strip()
    try:
        target.parent.mkdir(exist_ok=True)
        shutil.copyfile(path, target)
        shutil.copyfile(path.with_name(FILE_NAME + ".sig"), target.with_name(FILE_NAME + ".sig"))
        if (target.read_bytes(), target.with_name(FILE_NAME + ".sig").read_bytes()) != (body, signature):
            raise Failure("the list changed while it was being published")
        for command in commands[1:3]:
            git(site, *command, identity=identity)
        git(site, *commands[3])
    except BaseException:
        # The checkout was clean, so this only takes back what was just added. Otherwise the next upload of
        # another list would push it along.
        git(site, "reset", "--hard", "--quiet", before)
        raise
    log(f"pushed {git(site, 'rev-parse', '--short', 'HEAD', capture=True).strip()}")
    waited = 0
    while True:
        try:
            served = live_list(args, keys, fetch)
        except Failure:
            served = None, None  # the list and its signature don't always change at the same moment
        if served[1] == (body, signature):
            break
        if waited >= args.wait:
            raise Failure(f"pushed, but the site doesn't serve it after {args.wait} s. Run the same command again later: it says so once the list is live")
        sleep(10)
        waited += 10
    check_list(*served[1], keys, min_sequence=document["sequence"])
    log(f"LIVE and read back: sequence {document['sequence']}, valid until {document['expires']}. The way back: restore")
    return True


def file_at(site, commit, name):
    """The exact bytes of a file in an earlier commit, or None."""
    result = subprocess.run(["git", "-C", str(site), "show", f"{commit}:{name}"], capture_output=True, check=False)
    return None if result.returncode else result.stdout


def restore(args, fetch=None):
    keys = upload_keys(args)
    site = site_checkout(args.site)
    live, live_files = live_list(args, keys, fetch or MIRROR["fetch_live"])
    if not live:
        raise Failure("no list is live, so there is nothing to go back from")
    now = parse_now(args.now)
    if args.off or args.withdraw:
        games = [{**game, "offered": game["offered"] and not args.off} for game in live["games"]]
        for word in args.withdraw or []:
            key, _, version = word.partition(":")
            game = next((game for game in games if game["game"] == key), None)
            if not game or not re.fullmatch(r"\d+\.\d+\.\d+", version) or version in game["withdrawn"]:
                raise Failure(f"--withdraw {word}: no such game in the live list, no such version, or already withdrawn; write it like show15:0.9.2")
            if version not in [release["version"] for release in game["releases"]]:
                print(f"WARNING: {key} {version} isn't listed now. If it was before, who still has it is warned")
            game["releases"] = [release for release in game["releases"] if release["version"] != version]
            game["withdrawn"] = [*game["withdrawn"], version]
        if args.off and not args.withdraw:
            print("nobody who has a version is warned. If one is bad, say which: --withdraw GAME:VERSION")
    else:
        name = f"{MIRROR['SITE_FOLDER']}/{FILE_NAME}"
        commits = MIRROR["git"](site, "log", "--format=%H", "--", name, capture=True).split()
        if not commits or file_at(site, commits[0], name) != live_files[0]:
            raise Failure("the site's checkout isn't at the live list; run git pull --ff-only in it first")
        before = None
        for commit in commits[1:]:
            body, signature = file_at(site, commit, name), file_at(site, commit, name + ".sig")
            if body is None or signature is None:
                continue
            try:
                earlier = check_list(body, signature, keys, now=0)
            except Failure as error:
                print(f"skipped {commit[:8]}: {error}")  # signed with a key that isn't used any more, for instance
                continue
            if earlier["games"] != live["games"]:  # signing the same content again every week is no change
                before = earlier
                break
        if not before:
            raise Failure("no earlier list with another content was ever live. --off switches the games off instead")
        # What is live now and wasn't listed then is the reason for going back: who has it has to hear about it.
        later = {game["game"]: game for game in live["games"]}
        games = []
        for game in before["games"]:
            now_live = later.pop(game["game"], {"withdrawn": [], "releases": []})
            listed = [release["version"] for release in game["releases"]]
            dropped = [release["version"] for release in now_live["releases"] if release["version"] not in listed]
            bad = list(dict.fromkeys(game["withdrawn"] + now_live["withdrawn"] + dropped))
            if dropped:
                print(f"{game['game']}: {', '.join(dropped)} counts as withdrawn now")
            games.append({**game, "withdrawn": bad, "releases": [release for release in game["releases"] if release["version"] not in bad]})
        # A game that came later is switched off, not forgotten: who has it still hears about bad versions.
        games += [{**game, "offered": False} for game in later.values()]
        print(f"going back from sequence {live['sequence']} to the content of sequence {before['sequence']}")
    write_list(args.out, games, live["sequence"] + 1, now, 14)
    print("not signed yet: sign it, then upload it (the dry run shows the difference)")
    print("change the approved file the same way, or the next build from it undoes this")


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
    command = commands.add_parser("upload")
    command.add_argument("--site", required=True)
    command.add_argument("--publish", metavar="SHA256")
    command.add_argument("--unwithdraw", action="append", metavar="VERSION")
    command.add_argument("--wait", type=int, default=300)
    command.add_argument("--base-url", default=MIRROR["BASE_URL"], help=argparse.SUPPRESS)  # tests
    command.add_argument("--pub", action="append", help=argparse.SUPPRESS)  # tests
    command.add_argument("list")
    command.set_defaults(run=upload)
    command = commands.add_parser("restore")
    command.add_argument("--site", required=True)
    command.add_argument("--out", required=True)
    command.add_argument("--off", action="store_true")
    command.add_argument("--withdraw", action="append", metavar="GAME:VERSION")
    command.add_argument("--now", help=argparse.SUPPRESS)
    command.add_argument("--base-url", default=MIRROR["BASE_URL"], help=argparse.SUPPRESS)  # tests
    command.add_argument("--pub", action="append", help=argparse.SUPPRESS)  # tests
    command.set_defaults(run=restore)
    args = parser.parse_args(argv)
    try:
        args.run(args)
    except (Failure, OSError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
