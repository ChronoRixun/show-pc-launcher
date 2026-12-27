"""Build the versioned portable archive from local build, engine and server files."""
import argparse
import csv
import hashlib
import json
import re
import shutil
import sys
from contextlib import contextmanager
from uuid import uuid4
from pathlib import Path, PurePosixPath
from zipfile import ZIP_DEFLATED, ZipFile

# Isolated mode (python -I) and runpy leave this folder out of the search path.
sys.path.insert(0, str(Path(__file__).resolve().parent))
from engine_notices import check_utf8_range_notice  # noqa: E402

REPO = Path(__file__).resolve().parents[1]
FIRST_VERSIONED = (0, 1, 3)
FIRST_NATIVE = "0.2.0"
BRAND = dict(re.findall(r'^#define LAUNCHER_BRAND_(\w+) "([^"]+)"$',
                        (REPO / "src/common/brand.hpp").read_text(encoding="utf-8"), re.MULTILINE))
EXE = BRAND["SLOT_EXE"]
MARKERS = ("LAUNCHER_FIXTURE_PORT", "LAUNCHER_UPDATE_FIXTURE", "show-pc-update-fixture-",
           "fixture-mode", "fixture-before-image")
# Compiled only into a rehearsal build with test hooks (src/launcher/test_hooks/test_env.cpp).
TEST_HOOKS_MARKER = "LAUNCHER_TEST_HOOKS_BUILD"
PARTS = {"emulator": "emulator", "server": "server", "profile": "tools/profile"}
# The bundled Show 23 runtime has its own version line (docs/game-channel.md). It is always given
# explicitly and never taken from the launcher version: an install's server floor follows it.

# The top folder of the second ZIP, the one for new players.
NEW_PLAYER_FOLDER = "launcher"


def version(value, floor=FIRST_VERSIONED):
    match = re.fullmatch(r"(0|[1-9]\d{0,8})\.(0|[1-9]\d{0,8})\.(0|[1-9]\d{0,8})(?:-beta\.(0|[1-9]\d{0,8}))?", value, re.ASCII)
    if not match:
        raise ValueError("Expected a versioned stable or numbered Beta tag.")
    core = tuple(int(part) for part in match.groups()[:3])
    if core < floor:
        raise ValueError(f"A versioned tag starts at {'.'.join(map(str, floor))}.")
    return (*core, match[4] is None, int(match[4] or 0))


def digest(path):
    with path.open("rb") as source:
        result = hashlib.sha256()
        for block in iter(lambda: source.read(1024 * 1024), b""):
            result.update(block)
        return result.hexdigest()


def safe_path(name):
    if not name or len(name) > 240:
        return False
    for item in name.split("/"):
        if not re.fullmatch(r"[a-zA-Z0-9_.+ -]+", item) or item in {".", ".."} or item[0] == " " or item[-1] in " .":
            return False
        stem = item.split(".", 1)[0].rstrip().lower()
        if re.fullmatch(r"con|prn|aux|nul|com\d|lpt\d", stem):
            return False
    return True


def tree(folder):
    attr = getattr(folder.lstat(), "st_file_attributes", 0)
    if not folder.is_dir() or folder.is_symlink() or attr & 1024:
        raise ValueError(f"Expected an ordinary directory: {folder}")
    result = {}
    folded = set()
    for path in sorted(folder.rglob("*")):
        attr = getattr(path.lstat(), "st_file_attributes", 0)
        name = path.relative_to(folder).as_posix()
        if path.is_symlink() or attr & 1024 or not safe_path(name) or name.lower() in folded:
            raise ValueError(f"Unsafe or duplicate package path: {name}")
        folded.add(name.lower())
        if path.is_file():
            result[name] = path
    return result


def verify_build(exe, release):
    image = exe.read_bytes()
    if image[:2] != b"MZ":
        raise ValueError(f"Expected a Windows executable: {exe.name}")
    if TEST_HOOKS_MARKER.encode() in image or TEST_HOOKS_MARKER.encode("utf-16-le") in image:
        raise ValueError(f"A test-hooks (rehearsal) build cannot be packaged for release: {exe.name}")
    for marker in MARKERS:
        if marker.encode() in image or marker.encode("utf-16-le") in image:
            raise ValueError(f"Update fixture executable cannot be packaged: {exe.name}")
    # Both executables embed the exact tag in VERSIONINFO.
    if (release + "\0").encode("utf-16-le") not in image:
        raise ValueError(f"Rebuild {exe.name} with LAUNCHER_PACKAGE_VERSION={release}.")


ENGINE_REQUIRED = {
    "bb-probe.exe", "bbport.ini", "input.ini", "LICENSE", "prepare.py", "prep/prepare.py",
    "prep/link_modules.py", "prep/link_libc.py", "prep/content_profile.py",
}
SERVER_REQUIRED = {"olserver.py", "roster_decode.py", "card_import.py", "python/python.exe",
                   "tables/ol-messages.csv"}
# Development launch wrappers and build provenance are replaced by the portable entry points and notice.
ENGINE_DEVELOPMENT_FILES = {"play.py", "play.ps1", "SOURCE.txt"}
# What each game's staged runtime must hold (--stage-only --game). Show 23's runtime also travels in the
# launcher package, whose LICENSES folder carries the engine's notices and source offer. Show 24's comes
# only from its channel (docs/game-channel.md), so its engine part keeps SOURCE.txt and its server part
# its own licence, and it has no manual commands. Its version line starts at 0.1.0. "server" and
# "server_folders" hold at least what the launcher asks of the game's server part (its descriptor's
# server_files; a folder needs a file in it).
# A module any game's server may ship: the shared progress saves.
PROGRESS_MODULE = "progress_file.py"
# Show 20's part of "Start over in Diamond Dynasty"; the other games have it in olserver.py.
START_OVER_MODULE = "start_over.py"
IMPORTS_PROGRESS = re.compile(rb"^[ \t]*(?:import|from)[ \t]+progress_file\b", re.MULTILINE)

GAMES = {
    "show23": {"floor": FIRST_VERSIONED, "engine_kept": frozenset(), "server": SERVER_REQUIRED,
               "server_folders": ("replies/",),
               "server_extra": {"manual_mode.py", "LICENSE", "LICENSE.txt"}, "manual": True, "notices": True},
    "show24": {"floor": (0, 1, 0), "engine_kept": frozenset({"SOURCE.txt"}),
               "server": {"olserver.py", "roster_decode.py", "showdown_covers.py", "card_import.py",
                          "python/python.exe", "tables/ol-messages-CUSA43942-0100.csv", "LICENSE.txt"},
               "server_folders": ("replies/", "content/CUSA43942/r21/", "content/CUSA43942/r19/",
                                  "content/CUSA43942/r7/"),
               "server_extra": {"pvp_match.py", "br_draft.py", "SOURCE.txt"}, "manual": False, "notices": False},
    "show20": {"floor": (0, 1, 0), "engine_kept": frozenset({"SOURCE.txt"}),
               "server": {"server.py", "launcher_server.py", "cards.py", "conquest.py", "cpu.py", "dd.py",
                          "collection_content.py", "exchanges.py", "moments.py", "moment_content.py", "pack_types.py", "progression.py",
                          "protocol.py", "rosters.py", "shop.py", "showdown_entry.py", "python/python.exe",
                          "LICENSE.txt"},
               "server_folders": ("vendor/Crypto/",),
               "server_extra": {"card_import.py", "april_content.py", "may_content.py", "topps_content.py"},
               "manual": False, "notices": False},
}
# The offline sets share Show 20's engine inputs and server, but verify their own 01.00 base.
GAMES["show21"] = {**GAMES["show20"], "base": (
    "CUSA25016", 35_551_414, "9ffac9b25df0cf0674fcbfa5ef7aacc82efef252d4efd0561be21c1eb0bd7661")}
GAMES["show22"] = {**GAMES["show20"], "base": (
    "CUSA29733", 38_000_697, "e12d9c755385948776b5c7af88852a9b9fdd356a94a461c7b8332258be3ffeae")}
# Show 21's other server part (a set with card-import-v1): a server that runs beside the game. It replaces the
# entries above when the staged server has olserver.py.
GAMES["show21"]["service"] = {
    "server": {"olserver.py", "card_import.py", "card_link.py", "manual_mode.py", PROGRESS_MODULE, "pvp_match.py",
               "roster_decode.py", "python/python.exe", "README.md", "LICENSE.txt"},
    "server_folders": ("content/CUSA25016/", "replies/", "tables/"), "server_extra": frozenset(),
    "server_roots": {"python", "content", "replies", "tables"}}
# Show 22's has the same files with its own content.
GAMES["show22"]["service"] = {**GAMES["show21"]["service"], "server_folders": ("content/CUSA29733/", "replies/", "tables/")}
# The International Classic carries a published Show 24 server part unchanged, face import included.
GAMES["show24intl"] = {**GAMES["show24"], "server_extra": GAMES["show24"]["server_extra"] | {"face_import.py"}}


def offline_wrapper(game, base):
    """Use the unchanged Show 20 wrapper as the template, including its cache and SFO checks."""
    title, size, sha = base
    template = Path(__file__).with_name("show20-runtime") / "prepare.py"
    source = template.read_text(encoding="utf-8").replace("Show 20", f"Show {game[4:]}")
    if 'TITLE = "CUSA17357"' not in source:
        raise ValueError("Unexpected title in the Show 20 preparation wrapper.")
    source = source.replace("CUSA17357", title)
    for key, value in (("EB_SIZE", f"{size:_}"), ("EB_SHA", f'"{sha}"')):
        source, count = re.subn(rf"^{key} = .+$", f"{key} = {value}", source, flags=re.MULTILINE)
        if count != 1:
            raise ValueError(f"Expected one {key} in the Show 20 preparation wrapper.")
    return source.encode("utf-8")


def offline_source(game, tag):
    template = Path(__file__).with_name("show20-runtime") / "SOURCE.txt.in"
    return template.read_text(encoding="ascii").format(
        year=game[4:], tag=f" tag set-v{tag}", base_reference="Its").encode("ascii")


# Licences the MSYS2 package metadata gets wrong for a single file. Only the notices copy is corrected:
# the runtime's own MANIFEST.tsv stays byte for byte as built.
NOTICE_LICENSES = {"libutf8_validity.dll": "spdx:MIT (LICENSES/utf8_range.txt)"}


def correct_notice_licenses(path):
    with path.open(encoding="utf-8", newline="") as stream:
        rows = list(csv.reader(stream, delimiter="\t"))
    for row in rows[1:]:
        if row and row[0] in NOTICE_LICENSES:
            row[3] = NOTICE_LICENSES[row[0]]
    with path.open("w", encoding="utf-8", newline="") as stream:
        csv.writer(stream, delimiter="\t", lineterminator="\n").writerows(rows)


def copy_engine(package_root, target, notices, kept=frozenset(), *, replacements=None, bundled=False):
    files = tree(package_root)
    if not bundled:
        check_utf8_range_notice(files)
    inventory_path = files.pop("MANIFEST.tsv", None)
    if inventory_path is None:
        raise ValueError("The engine package needs MANIFEST.tsv.")
    with inventory_path.open(encoding="utf-8", newline="") as stream:
        reader = csv.DictReader(stream, delimiter="\t")
        fields = {"file", "sha256", "msys2_package", "license"}
        if not reader.fieldnames or not fields.issubset(reader.fieldnames) or len(reader.fieldnames) != len(set(reader.fieldnames)):
            raise ValueError("Invalid engine inventory columns.")
        verified = {}
        for row in reader:
            name, checksum = row["file"], row["sha256"]
            if name in verified or name not in files or checksum != digest(files[name]):
                raise ValueError(f"Invalid or damaged engine inventory entry: {name}")
            verified[name] = (checksum, row["msys2_package"], row["license"])
    if verified.keys() != files.keys() or not (ENGINE_REQUIRED | kept).issubset(files):
        raise ValueError("The engine inventory must list the entire payload, including the executable, defaults and preparation scripts.")
    output = []
    for name, (checksum, dependency, license_name) in sorted(verified.items()):
        if name in ENGINE_DEVELOPMENT_FILES - kept:
            continue
        installed = target / name
        copy_file(files[name], installed)
        if digest(installed) != checksum:
            raise ValueError(f"The engine file changed while it was being copied: {name}")
        if replacements and name in replacements:
            installed.write_bytes(replacements[name])
            checksum = digest(installed)
        output.append((name, checksum, dependency or "", license_name or ""))
    with (target / "MANIFEST.tsv").open("w", encoding="utf-8", newline="") as stream:
        writer = csv.writer(stream, delimiter="\t", lineterminator="\n")
        writer.writerow(["file", "sha256", "dependency", "license"])
        writer.writerows(output)
    if notices is None:
        return
    copy_file(target / "MANIFEST.tsv", notices / "DEPENDENCIES.tsv")
    correct_notice_licenses(notices / "DEPENDENCIES.tsv")
    copy_file(files["LICENSE"], notices / "GPL-2.0.txt")
    copy_file(REPO / "tools/engine-source.txt", notices / "SOURCE.txt")
    if any(name.startswith("LICENSES/") for name in files):
        copy_tree(target / "LICENSES", notices / "third-party")


def copy_server(source, target, manual_mode, game="show23", *, require_card_importer=False):
    files = tree(source)
    layout = GAMES[game]
    roots = {"python", "vendor"} if game in ("show20", "show21", "show22") else {"python", "vendor", "tables", "replies", "content"}
    if "service" in layout and "olserver.py" in files:
        layout = {**layout, **layout["service"]}
        roots = layout["server_roots"]
    required = layout["server"]
    if require_card_importer and "card_import.py" not in files:
        raise ValueError("Show 20 server 0.1.1 and newer need card_import.py.")
    if PROGRESS_MODULE not in files:
        users = [name for name, path in files.items()
                 if "/" not in name and name.endswith(".py") and IMPORTS_PROGRESS.search(path.read_bytes())]
        if users:
            raise ValueError(f"{users[0]} needs {PROGRESS_MODULE}, which the staged server does not have.")
    for name, path in files.items():
        allowed = required | layout["server_extra"] | {PROGRESS_MODULE}
        if "launcher_server.py" in required:
            allowed |= {START_OVER_MODULE}
        if name not in allowed and name.split("/")[0] not in roots:
            raise ValueError(f"Unexpected file in the staged server: {name}")
        if "__pycache__" in name.split("/") or path.suffix.lower() in {".pyc", ".key", ".pem", ".log"}:
            raise ValueError(f"Unexpected generated or private server file: {name}")
        copy_file(path, target / name)
    if not required.issubset(files) or not all(any(name.startswith(folder) for name in files)
                                               for folder in layout["server_folders"]):
        raise ValueError("Supply a staged server with its embedded Python, tables and protocol replies.")
    if not layout["manual"]:
        if manual_mode is not None:
            raise ValueError(f"The {game} server has no manual commands: leave out --manual-mode.")
        return
    if manual_mode is not None:
        copy_file(manual_mode, target / "manual_mode.py")
    if not (target / "manual_mode.py").is_file():
        raise ValueError("Supply the current standalone manual script with --manual-mode.")


def copy_file(source, destination):
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, destination)


def stage_runtime(release, tag, engine, server, manual_mode=None, server_license=None, game="show23",
                  *, min_launcher=None, edition=None, bundled=False):
    if (game == "show24intl") != (edition is not None):
        raise ValueError("Supply --edition only and always for show24intl.")
    layout = GAMES[game]
    tag_version = version(tag, layout["floor"])
    floor = min_launcher or tag
    version(floor, (0, 0, 0))
    channel = "beta" if "-beta." in tag else "stable"
    runtime = release / "runtime" / tag
    manifests = release / "manifests" / tag
    manifests.mkdir(parents=True)
    replacements = {}
    if "base" in layout:
        replacements["prepare.py"] = offline_wrapper(game, layout["base"])
        replacements["SOURCE.txt"] = offline_source(game, tag)
    # The original part key and path are kept for existing manifests and release interfaces.
    copy_engine(engine, runtime / PARTS["emulator"], release / "LICENSES/engine" if layout["notices"] else None,
                layout["engine_kept"], replacements=replacements, bundled=bundled)
    server_target = runtime / PARTS["server"]
    copy_server(server, server_target, manual_mode, game,
                require_card_importer=game == "show20" and tag_version >= version("0.1.1", layout["floor"]))
    if not layout["notices"] and server_license is not None:
        raise ValueError(f"The {game} server carries its licence in its part: leave out --server-license.")
    if server_license is None and layout["notices"]:
        server_license = next((server_target / name for name in ("LICENSE", "LICENSE.txt")
                               if (server_target / name).is_file()), None)
    if server_license is not None:
        copy_file(server_license, release / "LICENSES/server.txt")
    profile = runtime / PARTS["profile"]
    profile.mkdir(parents=True)
    (profile / "defaults.txt").write_bytes(b"The game creates its profile at first start.\n")
    if edition is not None:
        # A dedicated recipe source directory, never a generated pack.
        recipe = tree(edition)
        if not recipe.get("build_overlay.py") or not recipe["build_overlay.py"].stat().st_size or any(
                name.lower() == "pack.json" or name.lower().startswith("files/") for name in recipe):
            raise ValueError("Expected build_overlay.py and authored recipe data only.")
        for name, source in recipe.items():
            copy_file(source, profile / "edition" / name)
    for part, folder in PARTS.items():
        files = tree(runtime / folder)
        if len(files) > 2048 or any(len(name) > 200 or " " in name for name in files):
            raise ValueError(f"Invalid component inventory: {part}")
        entries = [{"path": name, "size": path.stat().st_size, "sha256": digest(path)} for name, path in files.items()]
        save_json(manifests / (part + ".json"), {
            "schema": 1, "part": part, "version": tag, "channel": channel,
            **({"edition": "intl-classic"} if edition and part == "profile" else {}),
            "min_launcher": floor, "files": entries, "compatibility": {
                "launcher": ">=" + floor, **{other: "=" + tag for other in PARTS if other != part},
            },
        })
        if (manifests / (part + ".json")).stat().st_size > 256 * 1024:
            raise ValueError("Component inventory exceeds 256 KiB.")
    (release / "manifests/runtime.txt").write_bytes((tag + "\n").encode("ascii"))


def launcher_notices(release):
    licenses = {
        "launcher-GPL-3.0.txt": "LICENSE", "browser.txt": "deps/cef/LICENSE.txt",
        "curl.txt": "deps/curl/COPYING", "rapidjson.txt": "deps/rapidjson/license.txt",
        "miniz.txt": "deps/miniz/LICENSE", "libtomcrypt.txt": "deps/libtomcrypt/LICENSE",
        "libtommath.txt": "deps/libtommath/LICENSE",
        "OFL.txt": "src/launcher-ui/assets/fonts/OFL.txt",
        # The engine's libutf8_validity.dll (protobuf's utf8_range, MSYS2 package protobuf): MIT.
        "utf8_range.txt": "tools/notices/utf8_range-MIT.txt",
    }
    for name, relative in licenses.items():
        copy_file(REPO / relative, release / "LICENSES" / name)


def inventory(release, tag, channel):
    lines = [f"{BRAND['RECORD_PREFIX']} version 1\nversion {tag}\nchannel {channel}\nbootstrap 1\n"]
    files = tree(release)
    if len(files) > 8192 or any(name.lower() in {"version.txt", ".writing"} for name in files):
        raise ValueError("Version inventory exceeds its limits or contains a reserved entry.")
    for name, file in files.items():
        lines.append(f"file {digest(file)} {file.stat().st_size} {name}\n")
    data = "".join(lines).encode("ascii")
    data += f"end {hashlib.sha256(data).hexdigest()}\n".encode()
    if len(data) > 2 * 1024 * 1024:
        raise ValueError("Version inventory exceeds 2 MiB.")
    (release / "version.txt").write_bytes(data)


def part_manifest(tag, channel, floor, file, name):
    return {"schema": 1, "part": "launcher", "version": tag, "channel": channel,
            "min_launcher": floor, "files": [{"path": name, "size": file.stat().st_size, "sha256": digest(file)}],
            "compatibility": {part: "*" for part in PARTS}}


def save_json(path, data):
    path.write_bytes((json.dumps(data, indent=2) + "\n").encode())


SCRIPT_ENDINGS = {".cmd": b"\r\n", ".ps1": b"\r\n", ".sh": b"\n"}


def copy_tree(source, target):
    for name, file in tree(source).items():
        copy_file(file, target / name)


def copy_script(source, target):
    lines = source.read_bytes().replace(b"\r\n", b"\n").replace(b"\r", b"\n")
    target.write_bytes(lines.replace(b"\n", SCRIPT_ENDINGS[source.suffix.lower()]))


def check_script_endings(payload):
    for name, file in tree(payload).items():
        eol = SCRIPT_ENDINGS.get(file.suffix.lower())
        if not eol:
            continue
        data = file.read_bytes()
        if eol == b"\r\n":
            data = data.replace(b"\r\n", b"")
            wrong = b"\r" in data or b"\n" in data
        else:
            wrong = b"\r" in data
        if wrong:
            raise ValueError(f"Wrong script line ending in package: {name}")


@contextmanager
def staging(out):
    root = out / (".release-" + uuid4().hex)
    # Use the output directory's permissions, including its inherited ACL.
    root.mkdir()
    try:
        yield root
    finally:
        shutil.rmtree(root)


def package(tag, floor, engine, server, out, manual_mode=None, server_license=None, *, runtime):
    version(runtime)
    if version(floor) > version(tag):
        raise ValueError("The first versioned tag cannot be newer than this release.")
    channel = "beta" if "-beta." in tag else "stable"
    bin_path = REPO / "build/bin/x64/Release"
    launcher = bin_path / BRAND["ENTRY_EXE"]
    bootstrap = bin_path / BRAND["BOOTSTRAP_BUILD_EXE"]
    for exe in (launcher, bootstrap):
        verify_build(exe, tag)

    name = f"{BRAND['ROOT']}-{tag}{BRAND['ARCHIVE_SUFFIX']}"
    out.mkdir(parents=True, exist_ok=True)
    with staging(out) as root:
        payload = root / name
        app = payload / BRAND["ROOT"]
        release = app / BRAND["VERSIONS"] / tag
        release.mkdir(parents=True)
        (app / BRAND["PORTABLE_MARKER"]).touch()
        shutil.copyfile(bootstrap, payload / BRAND["ENTRY_EXE"])
        shutil.copyfile(launcher, release / EXE)
        (release / "bootstrap").mkdir()
        shutil.copyfile(bootstrap, release / "bootstrap" / BRAND["ENTRY_EXE"])
        cef = REPO / "build/runtime/x64/Release/cef"
        ui = REPO / "src/launcher-ui"
        for required in (cef / "libcef.dll", ui / "main.html"):
            if not required.is_file():
                raise ValueError(f"Release build asset missing: {required.name}")
        copy_tree(cef, release / "cef/release")
        copy_tree(ui, release / "ui")
        # The launcher carries the notice in its own LICENSES folder.
        stage_runtime(release, runtime, engine, server, manual_mode, server_license, bundled=True)
        if not (release / "LICENSES/server.txt").is_file():
            raise ValueError("Supply the staged server licence with --server-license.")
        launcher_notices(release)
        readme = (REPO / "tools/player-readme.txt").read_text(encoding="utf-8")
        player = readme.replace("@VERSION@", tag)
        for folder in (payload, release):
            (folder / "README.txt").write_bytes(player.encode())
        for folder, target in (("manual-forwarders", payload / "manual"), ("manual", release / "manual")):
            target.mkdir()
            for script in (REPO / "tools" / folder).iterdir():
                if script.suffix.lower() in (".cmd", ".ps1"):
                    copy_script(script, target / script.name)
        for folder in (payload, release):
            shutil.copyfile(REPO / "tools/manual/README.txt", folder / "manual/README.txt")
        save_json(release / "manifests/launcher.json", part_manifest(tag, channel, floor, launcher, EXE))
        check_script_endings(payload)
        inventory(release, tag, channel)
        sums = [f"{digest(file)}  {rel}\n" for rel, file in tree(payload).items()]
        (payload / "SHA256SUMS.txt").write_bytes("".join(sums).encode())
        pending = root / (name + ".zip")
        with ZipFile(pending, "w", ZIP_DEFLATED, compresslevel=6) as archive:
            for rel, file in tree(payload).items():
                archive.write(file, name + "/" + rel)
        # The same files for new players, with a short folder: Windows' "Extract All" puts the ZIP's own folder
        # into another one named after the ZIP. Launchers update only from the first ZIP, so its names must stay.
        short = root / f"{BRAND['ROOT']}-{tag}.zip"
        with ZipFile(short, "w", ZIP_DEFLATED, compresslevel=6) as archive:
            for rel, file in tree(payload).items():
                archive.write(file, NEW_PLAYER_FOLDER + "/" + rel)
        manifest = part_manifest(tag, channel, floor, pending, pending.name)
        (root / "SHA256SUMS.txt").write_bytes(
            f"{manifest['files'][0]['sha256']}  {pending.name}\n{digest(short)}  {short.name}\n".encode())
        save_json(root / "launcher.json", manifest)
        zip_path = out / pending.name
        pending.replace(zip_path)
        short.replace(out / short.name)
        for leaf in ("SHA256SUMS.txt", "launcher.json"):
            (root / leaf).replace(out / leaf)
    print(f"{zip_path} ({manifest['files'][0]['size']} bytes, SHA-256 {manifest['files'][0]['sha256']})")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--version", help="Launcher version (default: tools/release-version.txt); "
                        "with --stage-only, the runtime version, which must be given")
    parser.add_argument("--min-launcher")
    parser.add_argument("--runtime-version", help="Version of the bundled Show 23 runtime (required to package)")
    parser.add_argument("--engine", type=Path, required=True)
    parser.add_argument("--server", type=Path, required=True)
    parser.add_argument("--edition", type=Path, help="show24intl only. Folder with build_overlay.py and authored recipe data")
    parser.add_argument("--manual-mode", type=Path)
    parser.add_argument("--server-license", type=Path)
    parser.add_argument("--out", type=Path, default=REPO / "dist")
    parser.add_argument("--stage-only", action="store_true", help="Stage only the runtime into a new output folder")
    parser.add_argument("--game", choices=sorted(GAMES), default="show23",
                        help="With --stage-only: the game whose runtime is staged (the launcher package carries show23)")
    args = parser.parse_args()
    try:
        if args.edition and args.game != "show24intl":
            raise ValueError("--edition requires --game show24intl.")
        if args.game != "show23" and not args.stage_only:
            raise ValueError("Only the Show 23 runtime travels in the launcher package; stage other games with --stage-only.")
        if args.stage_only and not args.version:
            raise ValueError("Give the runtime version to stage with --version.")
        if not args.stage_only and not args.runtime_version:
            raise ValueError("Give the bundled runtime's version with --runtime-version; it is never the launcher version.")
        if not args.version:
            args.version = (REPO / "tools/release-version.txt").read_text(encoding="ascii").strip()
        if args.stage_only:
            if args.out.exists():
                raise ValueError("Choose a new output folder for runtime staging.")
            args.out.parent.mkdir(parents=True, exist_ok=True)
            with staging(args.out.parent) as root:
                bundle = root / "bundle"
                stage_runtime(bundle, args.version, args.engine, args.server, args.manual_mode, args.server_license,
                              args.game, min_launcher=args.min_launcher, edition=args.edition)
                bundle.rename(args.out)
            print(f"Staged runtime {args.version} in {args.out}")
        else:
            package(args.version, args.min_launcher or FIRST_NATIVE, args.engine, args.server, args.out,
                    args.manual_mode, args.server_license, runtime=args.runtime_version)
    except (OSError, ValueError, KeyError, TypeError) as error:
        sys.exit(str(error))
