"""Game runtime channel cases for update-e2e.py (docs/game-channel.md).

The runtime sets are built by tools/package-runtime.py from runtimes staged by tools/package-versioned.py,
served from a loopback feed in the shape of the game repository's release list, downloaded and assembled
by a fixture launcher and activated with the existing runtime commands.
"""
from contextlib import contextmanager
import csv
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from io import BytesIO
import json
import os
from pathlib import Path, PurePosixPath
import re
import runpy
import shutil
import subprocess
import sys
import threading
from zipfile import ZipFile

from update_e2e_boot import fixture_flags
import launcher_brand as brand

SOURCE = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SOURCE / "src/tests/fixtures"))
sys.path.insert(0, str(SOURCE / "src/tests"))
import show23_028_install  # noqa: E402
import package_golden  # noqa: E402

LAUNCHER = (SOURCE / "tools/release-version.txt").read_text(encoding="ascii").strip()
GAME_REPO = re.search(r'runtime_repository = "([^"]+)"', (SOURCE / "src/common/brand.hpp").read_text(encoding="utf-8"))[1]
PACKAGER = runpy.run_path(str(SOURCE / "tools/package-versioned.py"))
RUNTIME_SET = runpy.run_path(str(SOURCE / "tools/package-runtime.py"))
PARTS = {"emulator": "emulator", "server": "server", "profile": "tools/profile"}
PROTECTED = {
    "data/profiles/default/engine/user/save.dat": b"fixture save\n",
    "data/logs/previous-play.log": b"retained play log\n",
}


def digest(data):
    return hashlib.sha256(data).hexdigest()


def write(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def tree(root):
    return {p.relative_to(root).as_posix(): "dir" if p.is_dir() else digest(p.read_bytes()) for p in sorted(root.rglob("*"))}


def stand_in_inputs(root, engine="1", server="1"):
    """Engine and server inputs for the packager; the tags change the bytes of one file of each."""
    engine_dir, server_dir = show23_028_install.stand_in_inputs(root)
    write(engine_dir / "bb-probe.exe", f"stand-in engine build {engine}\n".encode())
    with (engine_dir / "MANIFEST.tsv").open("w", encoding="utf-8", newline="") as stream:
        rows = csv.writer(stream, delimiter="\t", lineterminator="\n")
        rows.writerow(("file", "sha256", "msys2_package", "license"))
        for path in sorted(engine_dir.rglob("*")):
            if path.is_file() and path.name != "MANIFEST.tsv":
                rows.writerow((path.relative_to(engine_dir).as_posix(), digest(path.read_bytes()), "", "fixture"))
    write(server_dir / "olserver.py", f"# stand-in server build {server}\n".encode())
    return engine_dir, server_dir


def staged_runtime(root, version, engine="1", server="1"):
    """A slot-shaped runtime folder staged by package-versioned.py's stage_runtime."""
    inputs = root / f"inputs-{version}"
    engine_dir, server_dir = stand_in_inputs(inputs, engine, server)
    stage = PACKAGER["stage_runtime"]
    stage.__globals__["REPO"] = inputs
    out = root / f"staged-{version}"
    stage(out, version, engine_dir, server_dir)
    return out


class Releases:
    """Runtime set releases of the game repository, newest last, built with package-runtime.py."""

    def __init__(self, root):
        self.root = root
        self.sets = {}
        self.tampered = {}

    def add(self, version, engine="1", server="1", previous=None):
        runtime = staged_runtime(self.root, version, engine, server)
        earlier = None
        if previous:
            earlier = self.root / f"set-{previous}.json"
        assets = RUNTIME_SET["build"](runtime, version, "show23", version, earlier)
        write(self.root / f"set-{version}.json", assets["set.json"])
        self.sets[version] = assets
        return json.loads(assets["set.json"]), runtime


@contextmanager
def feed(releases):
    requests = []
    listing = f"/repos/{GAME_REPO}/releases?per_page=30"
    downloads = f"/{GAME_REPO}/releases/download/"

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def do_GET(self):
            requests.append(self.path)
            origin = f"http://127.0.0.1:{self.server.server_port}"
            if self.path == listing:
                body = [{"tag_name": "v0.2.8", "prerelease": False, "draft": False, "assets": []}]
                for version, assets in releases.sets.items():
                    tag = "set-v" + version
                    body.append({"tag_name": tag, "prerelease": "-" in version, "draft": False,
                                 "assets": [{"name": name, "size": len(data),
                                             "browser_download_url": f"{origin}{downloads}{tag}/{name}"}
                                            for name, data in assets.items()]})
                contents = (json.dumps(body[::-1]) + "\n").encode()
            elif self.path.startswith(downloads):
                tag, _, name = self.path[len(downloads):].partition("/")
                assets = releases.sets.get(tag.removeprefix("set-v"), {})
                if not tag.startswith("set-v") or name not in assets:
                    self.send_error(404)
                    return
                contents = releases.tampered.get(name, assets[name])
            else:
                self.send_error(404)
                return
            self.send_response(200)
            self.send_header("Content-Length", str(len(contents)))
            self.end_headers()
            try:
                self.wfile.write(contents)
            except (ConnectionAbortedError, BrokenPipeError, ConnectionResetError):
                pass

    with ThreadingHTTPServer(("127.0.0.1", 0), Handler) as host:
        thread = threading.Thread(target=host.serve_forever, daemon=True)
        thread.start()
        try:
            yield host.server_port, requests
        finally:
            host.shutdown()
            thread.join(timeout=5)


def zip_requests(requests):
    return [path.rsplit("/", 1)[1] for path in requests if path.endswith(".zip")]


def seal(version, files):
    channel = "beta" if "-" in version else "stable"
    body = f"{brand.RECORD} version 1\nversion {version}\nchannel {channel}\nbootstrap 1\n"
    body += "".join(f"file {digest(data)} {len(data)} {name}\n" for name, data in sorted(files.items()))
    files["version.txt"] = (body + f"end {digest(body.encode())}\n").encode()
    return files


def launcher_receipt(exe):
    return {"schema": 1, "part": "launcher", "version": LAUNCHER, "channel": "beta" if "-" in LAUNCHER else "stable",
            "min_launcher": "0.2.0", "files": [{"path": brand.SLOT, "size": len(exe), "sha256": digest(exe)}],
            "compatibility": {part: "*" for part in PARTS}}


class Top:
    """A portable launcher tree running the fixture launcher, with one install folder inside it."""

    def __init__(self, ctx, case, slot_files=None):
        self.top = ctx.root / "game channel" / case
        self.data = self.top / brand.ROOT
        self.slot = self.data / "versions" / LAUNCHER
        self.install = self.top / "show23 install"
        self.packages = self.data / "packages"
        exe = ctx.game_launcher.read_bytes()
        if slot_files is None:
            slot_files = {"ui/main.html": b"Game channel fixture\n"}
        files = {**slot_files, brand.SLOT: exe,
                 "manifests/launcher.json": (json.dumps(launcher_receipt(exe), indent=2) + "\n").encode()}
        files.pop("version.txt", None)
        for name, data in seal(LAUNCHER, files).items():
            write(self.slot / name, data)
        write(self.top / brand.ENTRY, ctx.bootstrap.read_bytes())
        write(self.data / "portable.marker", b"")
        write(self.data / "fixture-mode", LAUNCHER.encode())
        self.env = {k: v for k, v in os.environ.items() if not k.upper().startswith("LAUNCHER_FIXTURE_")}

    def fresh_install(self):
        for name, data in PROTECTED.items():
            write(self.install / name, data)
        write(self.install / "data/games/CUSA35521/game.json", b'{"fixture":true}\n')
        write(self.install / "manifests/game-ready.txt", b"CUSA35521\n")

    def action(self, action, port=1, cut=None):
        result = self.data / ("fixture-game-result.json" if action == "game-fetch" else "fixture-runtime-result.json")
        result.unlink(missing_ok=True)
        env = dict(self.env, LAUNCHER_FIXTURE_PORT=str(port), LAUNCHER_FIXTURE_ACTION=action,
                   LAUNCHER_FIXTURE_INSTALL=str(self.install))
        if cut:
            env["LAUNCHER_FIXTURE_KILL_AT"] = cut
        process = subprocess.run([self.top / brand.ENTRY, *fixture_flags(self.top)], cwd=self.top, env=env,
                                 capture_output=True, timeout=120)
        if cut:
            assert process.returncode == 111 and not result.exists(), (cut, process.returncode)
            return None
        detail = self.data / "fixture-error.txt"
        assert process.returncode == 0, (action, process.returncode, detail.read_text() if detail.exists() else process.stderr)
        return json.loads(result.read_bytes())

    def marker(self):
        return (self.install / "manifests/runtime.txt").read_text(encoding="ascii").strip()

    def floor(self):
        return (self.install / "manifests/server-state-version.txt").read_text(encoding="ascii").strip()

    def protected(self):
        assert all((self.install / name).read_bytes() == data for name, data in PROTECTED.items())


def assembled_matches(top, version, staged):
    """The assembled set has the staged runtime's manifests byte for byte and the same files."""
    bundle = top.packages / f"show23-{version}"
    for part in PARTS:
        name = f"manifests/{version}/{part}.json"
        assert (bundle / name).read_bytes() == (staged / name).read_bytes(), name
    assert tree(bundle / "runtime") == tree(staged / "runtime")
    return bundle


def set_up_from_channel(ctx, case, releases):
    """A fresh install set up from the channel's 0.2.9 set alone (the launcher slot carries no runtime)."""
    top = Top(ctx, case)
    top.fresh_install()
    _, staged = releases.add("0.2.9")
    with feed(releases) as (port, requests):
        fetched = top.action("game-fetch", port)
    assert fetched["ok"] and fetched["version"] == "0.2.9", fetched
    assert sorted(zip_requests(requests)) == sorted(fetched["downloaded"]) and len(fetched["downloaded"]) == 3, requests
    assembled_matches(top, "0.2.9", staged)
    state = top.action("inspect-runtime")
    assert state["fresh"] and not state["ready"], state
    assert top.action("stage")["ready"]
    assert top.marker() == "0.2.9" and top.floor() == "0.2.9"
    top.protected()
    return top, requests


def fresh_setup(ctx):
    releases = Releases(ctx.root / "game channel" / "G1-sets")
    top, requests = set_up_from_channel(ctx, "G1", releases)
    verified = top.action("verify-runtime")
    assert verified["message"].startswith("Verified "), verified
    with feed(releases) as (port, again):
        repeat = top.action("game-fetch", port)
    assert repeat["ok"] and repeat["downloaded"] == [] and not zip_requests(again), again
    return {"requests": requests, "repeatRequests": again, "marker": top.marker(), "floor": top.floor(),
            "verified": verified["message"]}


def update(ctx, case="G2", engine_only=False):
    releases = Releases(ctx.root / "game channel" / f"{case}-sets")
    top, _ = set_up_from_channel(ctx, case, releases)
    data_before = tree(top.install / "data")
    old_slot = tree(top.install / "runtime/0.2.9")
    version = "0.2.10"
    _, staged = releases.add(version, engine="2", server="1" if engine_only else "2", previous="0.2.9")
    listed = json.loads(releases.sets[version]["set.json"])
    changed = [entry["name"] for entry in listed["parts"] if entry["version"] == version]
    with feed(releases) as (port, requests):
        fetched = top.action("game-fetch", port)
    assert fetched["ok"] and fetched["version"] == version, fetched
    downloads = zip_requests(requests)
    assert sorted(downloads) == sorted(changed) == sorted(fetched["downloaded"]), (downloads, changed)
    if engine_only:
        assert downloads == [f"show23-emulator-{version}.zip"], downloads
    else:
        assert len(downloads) == 2, downloads   # the profile did not change
    assembled_matches(top, version, staged)
    offered = top.action("inspect-runtime")
    assert offered["ready"] and offered["update"] == version, offered
    activated = top.action("activate-runtime")
    assert activated["ok"] and activated["ready"] and activated["rollback"] == "0.2.9", activated
    assert top.marker() == version
    assert (top.install / "manifests/runtime-history" / f"{version}.txt").read_text().strip() == "0.2.9"
    assert tree(top.install / "runtime/0.2.9") == old_slot
    assert tree(top.install / "data") == data_before
    played = top.action("play-floor")
    assert played["ok"] and top.floor() == version, played
    top.protected()
    return {"downloads": downloads, "feedRequests": requests, "marker": top.marker(), "floor": top.floor(),
            "rollbackOffered": activated["rollback"]}


def bad_sha(ctx):
    releases = Releases(ctx.root / "game channel" / "G4-sets")
    top, _ = set_up_from_channel(ctx, "G4", releases)
    install_before = tree(top.install)
    packages_before = tree(top.packages)
    releases.add("0.2.10", engine="2", server="2", previous="0.2.9")
    name = "show23-server-0.2.10.zip"
    good = releases.sets["0.2.10"][name]
    bad = bytearray(good)
    bad[len(bad) // 2] ^= 0xFF
    releases.tampered[name] = bytes(bad)
    with feed(releases) as (port, requests):
        fetched = top.action("game-fetch", port)
    assert not fetched["ok"] and "SHA-256" in fetched["message"], fetched
    downloads = top.packages / "show23-downloads"
    assert not (top.packages / "show23-0.2.10").exists()
    assert not (downloads / f"{digest(bad)}.zip").exists() and not (downloads / f"{digest(good)}.zip").exists()
    assert not [p.name for p in downloads.iterdir() if p.name.startswith(".")]
    assert not [p.name for p in top.packages.iterdir() if p.name.startswith(".")]
    state = top.action("inspect-runtime")
    assert state["ready"] and state["update"] == "", state
    assert tree(top.install) == install_before
    # Only the verified engine download stays in the cache.
    added = sorted(set(tree(top.packages)) - set(packages_before))
    assert added == [f"show23-downloads/{json.loads(releases.sets['0.2.10']['set.json'])['parts'][0]['sha256']}.zip"], added
    return {"message": fetched["message"], "feedRequests": requests, "cacheAdded": added}


def version_line(ctx):
    """The launcher package's bundled Show 23 runtime keeps the Show 23 version line on a 0.2.8 install."""
    work = ctx.root / "game channel" / "V1-package"
    work.mkdir(parents=True)
    runtime_version = PACKAGER["RUNTIME_VERSION_FILE"].read_text(encoding="ascii").strip()
    with PACKAGER["staging"](work) as root:
        (root / "engine").mkdir()
        engine, server = package_golden.fixture(root)
        for name in (brand.ENTRY, brand.BOOTSTRAP_BUILD):
            write(root / "build/bin/x64/Release" / name, b"MZ fixture " + (LAUNCHER + "\0").encode("utf-16-le"))
        package = PACKAGER["package"]
        package.__globals__["REPO"] = root
        out = work / "out"
        package(LAUNCHER, "0.2.0", engine, server, out, runtime=runtime_version)
        try:
            package(LAUNCHER, "0.2.0", engine, server, work / "refused", runtime=LAUNCHER)
            raise AssertionError("The packager labelled the Show 23 runtime with the launcher version.")
        except ValueError:
            pass
        package.__globals__["REPO"] = SOURCE
    archive = out / f"{brand.archive_stem(LAUNCHER)}.zip"
    prefix = f"{brand.archive_stem(LAUNCHER)}/{brand.ROOT}/versions/{LAUNCHER}/"
    with ZipFile(archive) as zipped:
        slot_files = {name[len(prefix):]: zipped.read(name) for name in zipped.namelist()
                      if name.startswith(prefix) and not name.endswith("/")}
    bundled = slot_files["manifests/runtime.txt"].decode().strip()
    assert bundled == runtime_version != LAUNCHER, bundled
    server_manifest = json.loads(slot_files[f"manifests/{bundled}/server.json"])
    assert server_manifest["version"] == runtime_version, server_manifest["version"]

    top = Top(ctx, "V1", slot_files)
    install = show23_028_install.write_install(top.top / "old", SOURCE / "tools/package-versioned.py", "0.2.8")
    top.install = install
    assert top.marker() == "0.2.8" and top.floor() == "0.2.8"
    data_before = tree(install / "data")
    offered = top.action("inspect-runtime")
    assert offered["ready"] and offered["update"] == runtime_version, offered
    activated = top.action("activate-runtime")
    assert activated["ok"] and activated["rollback"] == "0.2.8", activated
    played = top.action("play-floor")
    assert played["ok"], played
    floor = top.floor()
    assert floor == runtime_version and PACKAGER["version"](floor)[:3] < PACKAGER["RUNTIME_CEILING"], floor
    assert tree(install / "data") == data_before
    return {"launcher": LAUNCHER, "bundledRuntime": bundled, "floorAfterPlay": floor, "rollbackOffered": activated["rollback"],
            "launcherVersionRefused": True}


def run(ctx):
    if not getattr(ctx, "game_launcher", None):
        return
    ctx.record("G1", "Fresh setup from the game channel alone: download, assemble, stage; a second check downloads nothing.",
               lambda: fresh_setup(ctx))
    ctx.record("G2", "An update downloads only the changed part ZIPs and activates through the existing runtime change.",
               lambda: update(ctx))
    ctx.record("G3", "An engine-only update downloads exactly one ZIP.", lambda: update(ctx, "G3", engine_only=True))
    ctx.record("G4", "A part ZIP with a bad SHA-256 is refused; nothing is assembled and the install is unchanged.",
               lambda: bad_sha(ctx))
    ctx.record("V1", "The launcher package's Show 23 runtime keeps a 0.2.8 install's server floor on the Show 23 line.",
               lambda: version_line(ctx))
