"""Check the portable package layout using deterministic local inputs."""
import csv
import difflib
import hashlib
from io import BytesIO
import json
from pathlib import Path
import re
import runpy
import shutil
import subprocess
import sys
from zipfile import ZipFile
from unittest.mock import patch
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
                 "src/launcher-ui/assets/fonts/OFL.txt", "tools/engine-source.txt", "tools/manual/README.txt",
                 "tools/notices/utf8_range-MIT.txt"):
        write(root, path, b"fixture notice\n")
    write(root, "tools/player-readme.txt", b"Release @VERSION@\n")
    for name in (brand.ENTRY, brand.BOOTSTRAP_BUILD):
        write(root, f"build/bin/x64/Release/{name}", b"MZ fixture " + (TAG + "\0").encode("utf-16-le"))
    write(root, "build/runtime/x64/Release/cef/libcef.dll", b"browser fixture")
    write(root, "src/launcher-ui/main.html", b"<title>Fixture</title>\n")
    engine = root / "engine"
    fixture_engine(engine)
    server = root / "server"
    for path in ("olserver.py", "roster_decode.py", "card_import.py", "python/python.exe", "tables/ol-messages.csv",
                 "replies/fixture.bin", "manual_mode.py", "LICENSE.txt"):
        write(server, path, path.encode() + b"\n")
    return engine, server


def fixture_engine(engine, wrapper=b"prepare.py\n", source=b"SOURCE.txt\n", *, extra=None):
    engine.mkdir(exist_ok=True)
    payload = ("bb-probe.exe", "bbport.ini", "input.ini", "LICENSE", "prepare.py", "prep/prepare.py",
               "prep/link_modules.py", "prep/link_libc.py", "prep/content_profile.py", "play.py",
               "LICENSES/fixture.txt", "SOURCE.txt")
    extra = extra or {}
    with engine.joinpath("MANIFEST.tsv").open("w", encoding="utf-8", newline="") as stream:
        writer = csv.writer(stream, delimiter="\t", lineterminator="\n")
        writer.writerow(("file", "sha256", "msys2_package", "license"))
        for path in (*payload, *extra):
            data = {"prepare.py": wrapper, "SOURCE.txt": source, **extra}.get(path, path.encode() + b"\n")
            write(engine, path, data)
            writer.writerow((path, hashlib.sha256(data).hexdigest(), "", "fixture"))


def check_notice_licenses(packager, root):
    """Only the notices copy names utf8_range's licence; other rows and the runtime's inventory are untouched."""
    path = root / "DEPENDENCIES.tsv"
    path.write_text("file\tsha256\tdependency\tlicense\n"
                    "libutf8_validity.dll\tab\tmingw-w64-clang-x86_64-protobuf\tspdx:BSD-3-Clause\n"
                    "libprotobuf.dll\tcd\tmingw-w64-clang-x86_64-protobuf\tspdx:BSD-3-Clause\n", encoding="utf-8")
    packager["correct_notice_licenses"](path)
    rows = [line.split("\t") for line in path.read_text(encoding="utf-8").splitlines()]
    assert rows[1][3] == "spdx:MIT (LICENSES/utf8_range.txt)", rows
    assert rows[2][3] == "spdx:BSD-3-Clause", rows
    print("The notices copy lists libutf8_validity.dll under its MIT licence")


UTF8_ERROR = ("libutf8_validity.dll requires its MIT licence. "
              "Add a non-empty licenses/msys2-protobuf-utf8_range-LICENSE.txt to the engine.")


def check_engine_licence_gate(root, package, server):
    runtime_packager = str(REPO / "tools/package-runtime.py")
    for tool in ("package-versioned.py", "package-runtime.py", "show20-runtime/stage-inputs.py"):
        result = subprocess.run([sys.executable, "-I", "-B", str(REPO / "tools" / tool), "--help"],
                                capture_output=True, text=True, cwd=root)
        assert result.returncode == 0, f"{tool} does not start in isolated mode: {result.stderr}"
    failures = []
    notice = "LICENSES/msys2-protobuf-utf8_range-LICENSE.txt"
    for label, files, refused in (
        ("missing", {"bin/LIBUTF8_VALIDITY.DLL": b"dll fixture"}, True),
        ("flat", {"libutf8_validity.dll": b"dll fixture", notice: b"MIT fixture"}, False),
        ("nested", {"bin/LIBUTF8_VALIDITY.DLL": b"dll fixture",
                    "LICENSES/msys2/protobuf/utf8_range-LICENSE": b"MIT fixture"}, False),
        ("empty", {"libutf8_validity.dll": b"dll fixture", notice: b""}, True),
        ("no-dll", {}, False),
    ):
        source, slot = root / f"source-{label}", root / f"slot-{label}"
        fixture_engine(source, extra=files)
        result = subprocess.run([sys.executable, "-B", str(REPO / "tools/package-versioned.py"),
                                 "--stage-only", "--version", TAG, "--engine", str(source),
                                 "--server", str(server), "--out", str(slot)],
                                capture_output=True, text=True)
        if refused:
            if result.returncode != 1 or result.stderr.strip() != UTF8_ERROR or slot.exists():
                failures.append(f"{label}: staging exited {result.returncode}, stderr={result.stderr.strip()!r}")
        else:
            assert result.returncode == 0, result.stderr
            result = subprocess.run([sys.executable, "-B", runtime_packager, "--runtime", str(slot),
                                     "--version", TAG, "--out", str(root / f"set-{label}")],
                                    capture_output=True, text=True)
            assert result.returncode == 0, result.stderr

    # The launcher keeps its old runtime bytes. Repacking that runtime as a separate game set is refused.
    legacy_engine, legacy_out = root / "legacy-engine", root / "legacy-out"
    dll = "libutf8_validity.dll"
    fixture_engine(legacy_engine, extra={dll: b"legacy dll fixture"})
    package(TAG, "0.2.0", legacy_engine, server, legacy_out, runtime=TAG)
    prefix = f"{ARCHIVE}/{brand.ROOT}/versions/{TAG}/"
    with ZipFile(legacy_out / (ARCHIVE + ".zip")) as archive:
        assert archive.read(prefix + f"runtime/{TAG}/emulator/{dll}") == (legacy_engine / dll).read_bytes()
        assert archive.read(prefix + "LICENSES/utf8_range.txt") == b"fixture notice\n"
        assert b"\t\tfixture\n" in next(line for line in archive.read(
            prefix + f"runtime/{TAG}/emulator/MANIFEST.tsv").splitlines(keepends=True) if line.startswith(dll.encode()))
        archive.extractall(legacy_out)
    legacy_slot = legacy_out / prefix
    set_out = legacy_out / "set"
    result = subprocess.run([sys.executable, "-B", runtime_packager, "--runtime", str(legacy_slot),
                             "--version", TAG, "--out", str(set_out)],
                            capture_output=True, text=True)
    if result.returncode != 1 or result.stderr.strip() != UTF8_ERROR or set_out.exists():
        failures.append(f"existing slot: set packaging exited {result.returncode}, stderr={result.stderr.strip()!r}")
    return failures


def check_stage_inputs_licences(root):
    stage = runpy.run_path(str(REPO / "tools/show20-runtime/stage-inputs.py"))["stage_engine"]
    source, msys = root / "source-inputs", root / "msys"
    for script in stage.__globals__["PREP_SCRIPTS"]:
        write(source, "scripts/" + script, b"script fixture\n")
    for folder in ("gpu/third_party", "third_party"):
        (source / folder).mkdir(parents=True)
    write(source, "LICENSE", b"engine licence fixture\n")
    write(source, "out/bb-probe.exe", b"engine fixture\n")
    dlls = {name.lower(): msys / "clang64/bin" / name for name in ("LIBUTF8_VALIDITY.DLL", "libprotobuf.dll")}
    for dll in dlls.values():
        write(dll.parent, dll.name, b"dll fixture\n")
    package = "mingw-w64-clang-x86_64-protobuf-1.2.3-1"
    database = msys / "var/lib/pacman/local" / package
    generic = "clang64/share/licenses/protobuf/LICENSE"
    notice = "clang64/share/licenses/protobuf/utf8_range-LICENSE"
    write(database, "desc", b"%LICENSE%\nspdx:BSD-3-Clause\n\n")
    listing = [dll.relative_to(msys).as_posix() for dll in dlls.values()] + [generic]
    write(database, "files", ("\n".join(listing) + "\n").encode())
    write(msys, generic, b"protobuf licence fixture\n")
    failures = []
    with patch.dict(stage.__globals__, {"dll_imports": lambda *_: dlls}), patch(
        "subprocess.run", side_effect=lambda command, **_: shutil.copyfile(command[-1], command[-2])
    ):
        try:
            stage(source, msys, root / "inputs-missing")
        except ValueError as error:
            assert str(error) == UTF8_ERROR, error
        else:
            failures.append("stage-inputs accepted the DLL with only the generic protobuf notice")
        write(msys, notice, b"MIT licence fixture\n")
        write(database, "files", ("\n".join([*listing, notice]) + "\n").encode())
        stage(source, msys, root / "inputs-licensed")
    with (root / "inputs-licensed/MANIFEST.tsv").open(encoding="utf-8", newline="") as stream:
        rows = {row["file"]: row for row in csv.DictReader(stream, delimiter="\t")}
    label = rows["LIBUTF8_VALIDITY.DLL"]["license"]
    if label != "spdx:MIT (licenses/msys2/protobuf/utf8_range-LICENSE)":
        failures.append(f"stage-inputs gave the DLL licence label {label!r}")
    assert rows["libprotobuf.dll"]["license"] == "spdx:BSD-3-Clause", rows["libprotobuf.dll"]
    assert all(rows[dll.name]["msys2_package"] == package for dll in dlls.values()), rows
    return failures


def check(name, actual):
    expected = (GOLDEN / name).read_bytes()
    if expected != actual:
        diff = difflib.unified_diff(expected.decode().splitlines(), actual.decode().splitlines(),
                                    fromfile=name, tofile="package output", lineterm="")
        raise AssertionError("\n".join(diff))


def check_offline_text(release, game, title, assets):
    source = "runtime/0.1.0/emulator/SOURCE.txt"
    base = "The base is tag show23-0.2.0 of https://github.com/ChronoRixun/show24-pc"
    # Include extensionless notices, all three parts, the slot manifests and the set metadata.
    files = {p.relative_to(release).as_posix(): p.read_bytes() for p in release.rglob("*")
             if p.is_file() and p.suffix.lower() not in {".exe", ".dll", ".pyd", ".zip", ".cat"}}
    files.update({name: data for name, data in assets.items() if not name.endswith(".zip")})
    for path, data in files.items():
        for number, line in enumerate(data.decode("utf-8", errors="surrogateescape").splitlines(), 1):
            if path == source and line == base:
                continue
            for match in re.findall(r"(?:show|mlb)[ _-]*\d\d|(?:CUSA|PPSA)\d{5}", line, re.I):
                name = re.sub(r"[ _-]", "", match.lower())
                assert name in (game, f"mlb{game[4:]}", title.lower()), f"{game}: {path}:{number}: {match}"
    lines = files[source].decode("ascii").splitlines()
    assert lines[:2] == [f"Show {game[4:]} engine source", f"https://github.com/ChronoRixun/{game}-pc tag set-v0.1.0"]
    assert lines.count(base) == 1


def refuse(action, text, *args, **options):
    try:
        action(*args, **options)
    except ValueError as error:
        assert text in str(error), error
    else:
        raise AssertionError(f"Accepted what should be refused with {text!r}: {args} {options}")


def check_two_shape_service(staging, engine, stage, game, title):
    """Show 21's or 22's server that runs beside the game: its own file list, and card-import-v1 instead of offline-only-v1."""
    build = runpy.run_path(str(REPO / "tools/package-runtime.py"))["build"]
    server = staging / f"{game}-service"
    modules = ("olserver.py", "card_import.py", "card_link.py", "manual_mode.py", "progress_file.py", "pvp_match.py",
               "roster_decode.py", "python/python.exe", "README.md", "LICENSE.txt",
               f"content/{title}/r1/manifest.json", "replies/fixture.xml", "tables/ol-messages.csv")
    for name in modules:
        write(server, name, b"fixture\n")
    tag = "0.2.0-beta.1"
    release = staging / f"{game}-service-staged"
    stage(release, tag, engine, server, game=game, min_launcher="1.9.17")
    listed = json.loads((release / f"manifests/{tag}/server.json").read_bytes())
    assert {row["path"] for row in listed["files"]} == set(modules), listed
    assets = build(release, tag, game, "1.9.17", capabilities=["card-import-v1"])
    manifest = json.loads(assets["set.json"])
    assert (manifest["channel"], manifest["capabilities"]) == ("beta", ["card-import-v1"]), manifest
    refuse(build, "exactly one", release, tag, game, "1.9.17")
    refuse(build, "exactly one", release, tag, game, "1.9.17", capabilities=["offline-only-v1", "card-import-v1"])
    refuse(build, "server.py", release, tag, game, "1.9.17", capabilities=["offline-only-v1"])
    refuse(build, "applies to Show 21", release, tag, "show20", "1.9.17", capabilities=["card-import-v1"])
    for index, name in enumerate(modules):
        if name == "olserver.py":
            continue
        partial = staging / f"{game}-service-partial-{index}"
        shutil.copytree(server, partial)
        (partial / name).unlink()
        refuse(stage, "staged server", staging / f"{game}-service-refused-{index}", tag, engine, partial, game=game)
    for index, name in enumerate(("server.py", "pvp.json", "vendor/Crypto/__init__.py", "start_over.py")):
        extra = staging / f"{game}-service-extra-{index}"
        shutil.copytree(server, extra)
        write(extra, name, b"fixture\n")
        refuse(stage, "Unexpected file", staging / f"{game}-service-extra-refused-{index}", tag, engine, extra, game=game)
    # The other game's content does not make up for this one's.
    other = {"show21": "show22", "show22": "show21"}[game]
    refuse(stage, "staged server", staging / f"{game}-service-as-{other}", tag, engine, server, game=other)
    print(f"{game} stages and packages its card import server with its own file list")


def check_offline_wrappers(staging, engine, server, stage):
    # Pin the 1.00 references independently of the packaging code.
    expected = {
        "show21": ("CUSA25016", "01.00", 35_551_414, "9ffac9b25df0cf0674fcbfa5ef7aacc82efef252d4efd0561be21c1eb0bd7661"),
        "show22": ("CUSA29733", "01.00", 38_000_697, "e12d9c755385948776b5c7af88852a9b9fdd356a94a461c7b8332258be3ffeae"),
    }
    actual = {}
    build = runpy.run_path(str(REPO / "tools/package-runtime.py"))["build"]
    for game in expected:
        release = staging / game
        stage(release, "0.1.0", engine, server, game=game, min_launcher="1.9.13")
        emulator = release / "runtime/0.1.0/emulator"
        wrapper = emulator / "prepare.py"
        fields = runpy.run_path(str(wrapper))
        actual[game] = tuple(fields[key] for key in ("TITLE", "APP_VER", "EB_SIZE", "EB_SHA"))
        with (emulator / "MANIFEST.tsv").open(encoding="utf-8", newline="") as stream:
            inventory = {row["file"]: row["sha256"] for row in csv.DictReader(stream, delimiter="\t")}
        assert inventory["prepare.py"] == hashlib.sha256(wrapper.read_bytes()).hexdigest()
        source = (emulator / "SOURCE.txt").read_bytes()
        assert inventory["SOURCE.txt"] == hashlib.sha256(source).hexdigest()
        assets = build(release, "0.1.0", game, "1.9.13", capabilities=["offline-only-v1"])
        check_offline_text(release, game, expected[game][0], assets)
        manifest = json.loads(assets["set.json"])
        assert manifest["game"] == game and manifest["capabilities"] == ["offline-only-v1"]
        assert manifest["min_launcher"] == "1.9.13"
        assert [part["part"] for part in manifest["parts"]] == ["emulator", "server", "profile"]
        with ZipFile(BytesIO(assets[manifest["parts"][0]["name"]])) as archive:
            assert archive.read("prepare.py") == wrapper.read_bytes()
            assert archive.read("SOURCE.txt") == source
        try:
            build(release, "0.1.0", game, "1.9.13")
        except ValueError as error:
            assert "offline-only-v1" in str(error)
        else:
            raise AssertionError(f"{game} packaged without offline-only-v1")
        for capabilities in (["card-import-v1"], ["offline-only-v1", "card-import-v1"]):
            refuse(build, "card-import-v1", release, "0.1.0", game, "1.9.17", capabilities=capabilities)
        print(f"{game} stages the three-part offline demo")
    assert actual == expected, actual
    print("Show 21 and Show 22 wrappers, source notices and staged text match their games")


def check_show20_card_manifest(staging, stage):
    engine = staging / "show20-engine"
    wrapper = (REPO / "tools/show20-runtime/prepare.py").read_bytes()
    fixture_engine(engine, wrapper, b"Show 20 engine source\nhttps://github.com/ChronoRixun/show20-pc\n")
    server = staging / "show20-server"
    for name in ("server.py", "launcher_server.py", "cards.py", "conquest.py", "cpu.py", "dd.py",
                 "collection_content.py", "exchanges.py", "moments.py", "moment_content.py", "pack_types.py",
                 "progression.py", "protocol.py", "rosters.py", "shop.py", "showdown_entry.py", "python/python.exe",
                 "LICENSE.txt", "vendor/Crypto/__init__.py"):
        write(server, name, b"fixture\n")
    check_offline_wrappers(staging, engine, server, stage)
    for game, title in (("show21", "CUSA25016"), ("show22", "CUSA29733")):
        check_two_shape_service(staging, engine, stage, game, title)
    old, new = staging / "old-show20", staging / "new-show20"
    stage(old, "0.1.0", engine, server, game="show20")
    assert (old / "runtime/0.1.0/emulator/prepare.py").read_bytes() == wrapper
    assert (old / "runtime/0.1.0/emulator/SOURCE.txt").read_bytes() == (engine / "SOURCE.txt").read_bytes()
    try:
        stage(staging / "missing-show20-importer", "0.1.1", engine, server, game="show20")
    except ValueError as error:
        assert "card_import.py" in str(error), error
    else:
        raise AssertionError("Show 20 server 0.1.1 accepted a package without card_import.py")
    script = (REPO / "src/tests/fixtures/show20_card_import.py").read_bytes()
    write(server, "card_import.py", script)
    stage(new, "0.1.1", engine, server, game="show20")
    manifest = json.loads((new / "manifests/0.1.1/server.json").read_bytes())
    assert (new / "runtime/0.1.1/server/card_import.py").read_bytes() == script
    assert any(row["path"] == "card_import.py" and row["sha256"] == hashlib.sha256(script).hexdigest()
               for row in manifest["files"])
    print("Show 20 server stages 0.1.0 without the importer and requires and lists it for 0.1.1")
    return new


def check_progress_module(staging, engine, stage):
    """Every game's server may carry the shared progress module, and must when one of its modules imports it."""
    for game, source in (("show20", "show20-server"), ("show21", "show20-server"), ("show22", "show20-server"),
                         ("show24", "show24-server")):
        server = staging / f"progress-{game}"
        shutil.copytree(staging / source, server)
        entry = "olserver.py" if game == "show24" else "dd.py"
        write(server, entry, b"import os\nimport progress_file\n")
        engine_folder = staging / "show20-engine" if source == "show20-server" else engine
        try:
            stage(staging / f"progress-missing-{game}", "0.2.0", engine_folder, server, game=game)
        except ValueError as error:
            assert "progress_file.py" in str(error), error
        else:
            raise AssertionError(f"{game} packaged a server without the module it imports")
        write(server, "progress_file.py", b"# fixture\n")
        out = staging / f"progress-staged-{game}"
        stage(out, "0.2.0", engine_folder, server, game=game)
        manifest = json.loads((out / "manifests/0.2.0/server.json").read_bytes())
        assert any(row["path"] == "progress_file.py" for row in manifest["files"]), game
    print("Shows 20, 21, 22 and 24 package the shared progress module")

    stage_server = runpy.run_path(str(REPO / "tools/show20-runtime/stage-inputs.py"))
    source = staging / "progress-source"
    for module in stage_server["SERVER_MODULES"]:
        write(source, f"{module}.py", b"# fixture\n")
    write(source, ".deps-3.23/Crypto/__init__.py", b"# fixture\n")
    for name in ("AUTHORS.rst", "LICENSE.rst", "METADATA"):
        write(source, f".deps-3.23/pycryptodome-3.23.0.dist-info/{name}", b"fixture\n")
    write(source, "LICENSE.txt", b"fixture\n")
    python = staging / "progress-python.zip"
    with ZipFile(python, "w") as archive:
        archive.writestr("python.exe", b"fixture")
        archive.writestr("python314._pth", "python314.zip\n.\n")
    for present in (False, True):
        if present:
            write(source, "progress_file.py", b"# fixture\n")
        target = staging / f"progress-inputs-{present}"
        stage_server["stage_server"](source, source / "LICENSE.txt", python, target)
        assert (target / "progress_file.py").is_file() == present
    print("Show 20 inputs stage with and without the shared progress module")

    # "Start over in Diamond Dynasty": the start script hands over to a module only newer servers have.
    write(source, "start_over.py", b"# fixture\n")
    target = staging / "progress-inputs-start-over"
    stage_server["stage_server"](source, source / "LICENSE.txt", python, target)
    assert (target / "start_over.py").is_file()
    server = staging / "progress-show20"
    write(server, "start_over.py", b"# fixture\n")
    out = staging / "progress-start-over"
    stage(out, "0.2.0", staging / "show20-engine", server, game="show20")
    assert (out / "runtime/0.2.0/server/start_over.py").is_file()
    wave = staging / "progress-show24"
    write(wave, "start_over.py", b"# fixture\n")
    try:
        stage(staging / "progress-start-over-24", "0.2.0", engine, wave, game="show24")
    except ValueError as error:
        assert "start_over.py" in str(error), error
    else:
        raise AssertionError("Show 24 packaged Show 20's start-over module")

    run = staging / "start-over-run"
    write(run, "launcher_server.py", (REPO / "tools/show20-runtime/launcher_server.py").read_bytes())
    write(run, "cards.py", b"")
    write(run, "server.py", b"def generate_keys(folder):\n    raise SystemExit('keys were touched')\n")
    state = run / "state folder"
    state.mkdir()
    command = [sys.executable, "-B", str(run / "launcher_server.py"), "start-over", "--json", str(state), "--profile", "player"]
    result = subprocess.run(command, capture_output=True, text=True)
    assert result.returncode and not result.stdout and "start_over" in result.stderr, result
    for code in (0, 1):
        write(run, "start_over.py", f"def start_over_command(state, profile):\n"
              f"    return {code}, {{'schema': 1, 'state': state.name, 'profile': profile}}\n".encode())
        result = subprocess.run(command, capture_output=True, text=True)
        assert result.returncode == code and not result.stderr, result
        assert result.stdout.count("\n") == 1, result
        assert json.loads(result.stdout) == {"schema": 1, "state": "state folder", "profile": "player"}, result
    print("Show 20's start script hands starting over to the server's own module")


def check_show24_wave2_server(staging, engine, stage):
    server = staging / "show24-server"
    for name in ("olserver.py", "roster_decode.py", "showdown_covers.py", "card_import.py",
                 "python/python.exe", "tables/ol-messages-CUSA43942-0100.csv", "LICENSE.txt",
                 "replies/fixture.txt", "content/CUSA43942/r21/fixture.txt",
                 "content/CUSA43942/r19/fixture.txt", "content/CUSA43942/r7/fixture.txt"):
        write(server, name, b"fixture\n")
    stage(staging / "legacy-show24", "0.1.7-beta.3", engine, server, game="show24")

    recipe = staging / "authored"
    write(recipe, "build_overlay.py", b"# Synthetic edition builder\n")
    write(recipe, "recipe.json", b"{}")
    pilot = staging / "pilot"
    classic_server = staging / "classic-server"
    shutil.copytree(server, classic_server)
    write(classic_server, "face_import.py", b"fixture\n")
    stage(pilot, "0.1.0", engine, classic_server, game="show24intl", edition=recipe, min_launcher="1.9.13")
    assert (pilot / "runtime/0.1.0/server/face_import.py").read_bytes() == b"fixture\n"
    try:
        stage(staging / "show24-face-import", "0.1.7-beta.3", engine, classic_server, game="show24")
    except ValueError as error:
        assert "face_import.py" in str(error), error
    else:
        raise AssertionError("The Show 24 staging accepted the International Classic server's extra file")
    build = runpy.run_path(str(REPO / "tools/package-runtime.py"))["build"]
    for capabilities in ([], ["offline-only-v1"]):
        assets = build(pilot, "0.1.0", "show24intl", "1.9.13", capabilities=capabilities)
        listing = json.loads(assets["set.json"])
        assert listing["game"] == "show24intl" and listing["min_launcher"] == "1.9.13"
        assert len(listing["parts"]) == 3 and listing.get("capabilities", []) == capabilities
    profile = json.loads((pilot / "manifests/0.1.0/profile.json").read_bytes())
    assert profile["edition"] == "intl-classic"
    assert {entry["path"] for entry in profile["files"]} >= {"edition/build_overlay.py", "edition/recipe.json"}
    print("International Classic stages the required recipe with either server policy")

    tag = "0.1.7-beta.4"
    added = {"pvp_match.py", "br_draft.py", "SOURCE.txt"}
    for name in added:
        write(server, name, name.encode("ascii") + b" fixture\n")
    release = staging / "wave2-show24"
    stage(release, tag, engine, server, game="show24")
    manifest = json.loads((release / "manifests" / tag / "server.json").read_bytes())
    assert added <= {entry["path"] for entry in manifest["files"]}, manifest
    for name in added:
        assert (release / "runtime" / tag / "server" / name).read_bytes() == (server / name).read_bytes()
    print("Show 24 staging preserves the Wave 2 server modules and source notice, and accepts older servers")


def check_set_capabilities(staging, runtime):
    command = [sys.executable, "-B", str(REPO / "tools/package-runtime.py"), "--runtime", str(runtime),
               "--version", "0.1.2", "--game", "show20"]
    destination = staging / "capable-set"
    result = subprocess.run([*command, "--out", str(destination), "--min-launcher", "1.5.0",
                             "--capability", "ratings-import-v1", "--capability", "a" * 64],
                            capture_output=True, text=True, check=False)
    assert result.returncode == 0, result.stderr
    manifest = json.loads((destination / "set.json").read_bytes())
    assert manifest["capabilities"] == ["ratings-import-v1", "a" * 64], manifest
    assert manifest["min_launcher"] == "1.5.0", manifest

    build = runpy.run_path(str(REPO / "tools/package-runtime.py"))["build"]
    overlay = json.loads(build(runtime, "0.1.2", "show24", "1.5.0", mod_overlay=True,
                               capabilities=["future-feature"])["set.json"])
    assert set(overlay["capabilities"]) == {"future-feature", "mod-overlay-v1"}
    legacy = json.loads(build(runtime, "0.1.2", "show20", "1.0.0")["set.json"])
    assert "capabilities" not in legacy
    for names, minimum, overlay_flag in (
        (["ratings-import-v1"], "1.4.9", False),
        (["ratings-import-v1"], "1.5.0-beta.1", False),
        (["ratings-import-v1"] * 2, "1.5.0", False),
        (["mod-overlay-v1"], "1.5.0", True),
        ([""], "1.5.0", False),
        (["Uppercase"], "1.5.0", False),
        (["with_underscore"], "1.5.0", False),
        (["a" * 65], "1.5.0", False),
    ):
        try:
            build(runtime, "0.1.2", "show24", minimum, mod_overlay=overlay_flag, capabilities=names)
        except ValueError:
            pass
        else:
            raise AssertionError(f"Accepted capabilities {names!r} at {minimum}, mod overlay {overlay_flag}")
    print("Runtime set capability flags, compatibility floor, and uniqueness match the launcher schema")


def check_test_hooks_refused(root, package, engine, server):
    """A rehearsal build with test hooks carries LAUNCHER_TEST_HOOKS_BUILD: the packager and the release
    script refuse it (as ASCII or UTF-16 text, in either executable)."""
    marker = "LAUNCHER_TEST_HOOKS_BUILD"
    shutil.copyfile(REPO / "tools/package-release.ps1", root / "tools/package-release.ps1")
    write(root, "src/common/brand.hpp", (REPO / "src/common/brand.hpp").read_bytes())
    for name in (brand.ENTRY, brand.BOOTSTRAP_BUILD):
        exe = root / "build/bin/x64/Release" / name
        original = exe.read_bytes()
        for encoded in (marker.encode(), marker.encode("utf-16-le")):
            exe.write_bytes(original + encoded)
            try:
                package(TAG, "0.2.0", engine, server, root / "refused", runtime=TAG)
            except ValueError as error:
                assert "test-hooks" in str(error), error
            else:
                raise AssertionError(f"The packager accepted a test-hooks {name}")
            assert not (root / "refused" / (ARCHIVE + ".zip")).exists()
            result = subprocess.run(["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File",
                                     str(root / "tools/package-release.ps1"), "-Version", TAG, "-RuntimeVersion", TAG,
                                     "-EnginePackage", str(engine), "-ServerFolder", str(server),
                                     "-OutDir", str(root / "refused")],
                                    capture_output=True, text=True, check=False)
            assert result.returncode != 0 and "test-hooks (rehearsal) build" in result.stdout + result.stderr, result
        exe.write_bytes(original)
    print("The packager and package-release.ps1 refuse a test-hooks build")


def check_new_player_zip(out, paths):
    """The second ZIP: the same files under a short folder. Launchers must still find only the first one."""
    long_name, short_name = ARCHIVE + ".zip", f"{brand.ROOT}-{TAG}.zip"
    assert sorted(file.name for file in out.iterdir()) == sorted(
        [long_name, short_name, "SHA256SUMS.txt", "launcher.json"]), list(out.iterdir())
    with ZipFile(out / long_name) as first, ZipFile(out / short_name) as second:
        assert second.testzip() is None
        assert [name.removeprefix("launcher/") for name in second.namelist()] == \
            [name.removeprefix(ARCHIVE + "/") for name in paths]
        assert all(name.startswith("launcher/") for name in second.namelist())
        for name in paths:
            assert first.read(name) == second.read("launcher/" + name.removeprefix(ARCHIVE + "/")), name
    lines = (out / "SHA256SUMS.txt").read_text(encoding="utf-8").splitlines()
    assert lines == [f"{hashlib.sha256((out / name).read_bytes()).hexdigest()}  {name}" for name in (long_name, short_name)]
    manifest = json.loads((out / "launcher.json").read_text(encoding="utf-8"))
    assert [file["path"] for file in manifest["files"]] == [long_name], manifest["files"]
    print("The short ZIP for new players holds the same files, and updates still name only the long one")


def main():
    packager = runpy.run_path(str(REPO / "tools/package-versioned.py"))
    package = packager["package"]
    scratch = REPO / "build"
    scratch.mkdir(exist_ok=True)
    with packager["staging"](scratch) as root:
        engine, server = fixture(root)
        check_notice_licenses(packager, root)
        package.__globals__["REPO"] = root
        out = root / "out"
        package(TAG, "0.2.0", engine, server, out, runtime=TAG)
        with ZipFile(out / (ARCHIVE + ".zip")) as archive:
            paths = archive.namelist()
            check("portable-paths.txt", ("\n".join(paths) + "\n").encode())
            check("portable-inventory.txt", archive.read(f"{ARCHIVE}/{brand.ROOT}/versions/{TAG}/version.txt"))
        print(f"{len(paths)} package paths and the sealed inventory match the golden files")
        check_new_player_zip(out, paths)
        failures = check_engine_licence_gate(root, package, server) + check_stage_inputs_licences(root)
        assert not failures, "\n" + "\n".join(failures)
        print("Engine licence checks passed for 5 staging cases, the bundled runtime, existing slots and the input manifest")
        check_set_capabilities(root, check_show20_card_manifest(root, packager["stage_runtime"]))
        check_show24_wave2_server(root, engine, packager["stage_runtime"])
        check_progress_module(root, engine, packager["stage_runtime"])
        check_test_hooks_refused(root, package, engine, server)


if __name__ == "__main__":
    sys.exit(main())
