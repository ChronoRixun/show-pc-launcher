"""Run launcher feature checks against a disposable, off-screen fixture."""

import argparse
import contextlib
import ctypes
from ctypes import wintypes
import hashlib
import json
import os
from pathlib import Path
import shutil
import socket
import struct
import subprocess
import sys
import traceback
import uuid

from launcher_cdp import LOOPBACK, session
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import launcher_brand as brand  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "src/tests/fixtures"))
import show23_028_install  # noqa: E402


ROOT = Path(__file__).resolve().parents[2]
NATIVE = Path(__file__).with_name("native")
RELEASE = ROOT / "build/bin/x64/Release"
CEF = ROOT / "build/runtime/x64/Release/cef"


def write(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def stage_bundle(data):
    version = (ROOT / "tools/release-version.txt").read_text().strip()
    emulator = {name: b"Synthetic fixture\n" for name in (
        "MANIFEST.tsv", "bbport.ini", "input.ini", "prep/prepare.py",
        "prep/link_modules.py", "prep/link_libc.py", "prep/content_profile.py")}
    script = (NATIVE / "dummy_server.py").read_bytes()
    emulator.update({"bb-probe.exe": (RELEASE / "dummy-engine.exe").read_bytes(), "prepare.py": script})
    base = Path(sys.base_prefix)
    server = {name: b"Synthetic fixture\n" for name in (
        "roster_decode.py", "manual_mode.py", "card_import.py", "tables/ol-messages.csv", "replies/fixture.txt")}
    server.update({"olserver.py": script, "python/python.exe": (base / "python.exe").read_bytes()})
    for pattern in ("python3*.dll", "vcruntime140*.dll"):
        for path in base.glob(pattern):
            server[f"python/{path.name}"] = path.read_bytes()
    abi = f"{sys.version_info.major}{sys.version_info.minor}"
    server[f"python/python{abi}._pth"] = f"{base / 'Lib'}\n{base / 'DLLs'}\n".encode("utf-8")
    layouts = {
        "emulator": ("emulator", emulator),
        "server": ("server", server),
        "profile": ("tools/profile", {"defaults.txt": b"Synthetic fixture\n"}),
    }
    for part, (directory, files) in layouts.items():
        manifest = {
            "schema": 1, "part": part, "version": version, "channel": "beta" if "-" in version else "stable",
            "min_launcher": "0.2.0",
            "files": [{"path": name, "size": len(payload), "sha256": hashlib.sha256(payload).hexdigest()}
                      for name, payload in sorted(files.items())],
            "compatibility": {other: "*" for other in ("launcher", *layouts) if other != part},
        }
        for name, payload in files.items():
            write(data / "runtime" / version / directory / name, payload)
        write(data / "manifests" / version / f"{part}.json", json.dumps(manifest).encode("ascii"))
    write(data / "manifests/runtime.txt", (version + "\n").encode("ascii"))


def available_ports():
    with contextlib.ExitStack() as stack:
        ports = []
        for _ in range(3):
            sock = stack.enter_context(socket.socket())
            sock.bind((LOOPBACK, 0))
            ports.append(sock.getsockname()[1])
        return ports


def visible_windows(pid):
    user32 = ctypes.WinDLL("user32")
    callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    user32.GetWindowThreadProcessId.argtypes = (wintypes.HWND, ctypes.POINTER(wintypes.DWORD))
    user32.IsWindowVisible.argtypes = (wintypes.HWND,)
    user32.GetWindowRect.argtypes = (wintypes.HWND, ctypes.POINTER(wintypes.RECT))
    user32.GetForegroundWindow.restype = wintypes.HWND
    user32.EnumWindows.argtypes = (callback_type, wintypes.LPARAM)
    foreground = user32.GetForegroundWindow()
    found = []

    @callback_type
    def visit(window, _):
        owner = wintypes.DWORD()
        user32.GetWindowThreadProcessId(window, ctypes.byref(owner))
        if owner.value != pid:
            return True
        bounds = wintypes.RECT()
        on_screen = (user32.IsWindowVisible(window) and user32.GetWindowRect(window, ctypes.byref(bounds))
                     and bounds.right > bounds.left and bounds.bottom > bounds.top)
        if window == foreground or on_screen:
            found.append(window)
        return True

    user32.EnumWindows(visit, 0)
    return found


def test_mutex(name):
    kernel = ctypes.WinDLL("kernel32")
    kernel.OpenMutexW.argtypes = (wintypes.DWORD, wintypes.BOOL, wintypes.LPCWSTR)
    kernel.OpenMutexW.restype = wintypes.HANDLE
    kernel.CloseHandle.argtypes = (wintypes.HANDLE,)
    handle = kernel.OpenMutexW(0x100000, False, name)
    if handle:
        kernel.CloseHandle(handle)
    return bool(handle)


class Report:
    def __init__(self, root):
        self.root = root
        self.rows = []

    def check(self, name, check):
        path = self.root / (name + ".json")
        try:
            details = check()
            status = "pass"
        except Exception as error:
            details = {"error": str(error) or type(error).__name__, "traceback": traceback.format_exc()}
            status = "fail"
        path.write_text(json.dumps(details, indent=2) + "\n", encoding="utf-8")
        self.rows.append((name, status, str(path)))

    def finish(self):
        for name, status, path in [("Feature", "Result", "Evidence file"), *self.rows]:
            print(f"{name:28} {status:8} {path}")
        return int(any(status != "pass" for _, status, _ in self.rows))


def expect(value, wanted):
    assert value == wanted, f"Expected {wanted!r}, got {value!r}"
    return value


def tree_digest(root, skip=()):
    files = {}
    for path in sorted(root.rglob("*")):
        rel = path.relative_to(root).as_posix()
        if path.is_file() and rel not in skip:
            files[rel] = hashlib.sha256(path.read_bytes()).hexdigest()
    return files


def show23_existing_install(work, exe, env, name, packager):
    """The Show 23 tile reads an install in the 0.2.8 layout as set up and ready, without changing it."""
    instance = f"{name}-s23"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    install = show23_028_install.write_install(work / "show23-028", packager, "0.2.8")
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    write(data / "user/properties.json", (json.dumps({"show23-install": str(install)}, indent=2) + "\n").encode())
    # The shared runtime lease may create manifests/runtime.lock; nothing else may change.
    skip = {"manifests/runtime.lock"}
    before = tree_digest(install, skip)
    port = available_ports()[0]
    shot = work / "show23-028-install.png"
    with session(instance, port, exe, env) as launcher:
        state = launcher.wait_command("get-show23", lambda state: not state["checkingRuntime"])
        assert state["ready"] and state["setUp"] and not state["gameMissing"], state
        assert Path(state["folder"]) == install and state["version"] == "1.00", state
        launcher.evaluate("document.getElementById('show23').click()")
        page = launcher.wait_command("get-show23", lambda _: launcher.evaluate(
            "!document.getElementById('play').hidden && !document.getElementById('play').disabled"))
        launcher.screenshot(shot)
        play_label = launcher.evaluate("document.getElementById('play').textContent.trim()")
        game_state = launcher.evaluate("document.getElementById('game-state').textContent.trim()")
        windows = visible_windows(launcher.pid)
        assert not windows, windows
    after = tree_digest(install, skip)
    assert before == after, sorted(set(before.items()) ^ set(after.items()))
    return {"instance": instance, "install": str(install), "packager": str(packager), "state": page,
            "page": {"play": play_label, "gameState": game_state}, "screenshot": str(shot),
            "installFiles": len(before), "visibleOrForegroundWindows": windows}


def tiles_independent(work, exe, env, name, packager):
    """Two tiles on one instance: Play started from the fixture tile leaves the Show 23 tile Ready."""
    instance = f"{name}-tiles"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    install = show23_028_install.write_install(work / "tiles-show23", packager, "0.2.8")
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    stage_bundle(data / "fixture-bundle")
    # A saved player name: Play starts without the first-Play name prompt.
    properties = {"show23-install": str(install), "show23-player-name": "Tile Player"}
    write(data / "user/properties.json", (json.dumps(properties, indent=2) + "\n").encode())
    engine_log = work / "tiles-engine.json"
    port, first, second = available_ports()
    env = dict(env, LAUNCHER_FIXTURE_ENGINE_OUTPUT=str(engine_log), LAUNCHER_FIXTURE_SERVER_PORTS=f"{first},{second}")
    shots = {}

    def shot(label):
        path = work / f"tiles-{len(shots) + 1}-{label}.png"
        launcher.screenshot(path)
        shots[label] = str(path)

    def page(expression, timeout=20):
        return launcher.wait_command("get-games", lambda _: launcher.evaluate(expression), timeout=timeout)

    def text(element_id):
        return launcher.evaluate(f"document.getElementById('{element_id}').textContent.trim()")

    show23_ready = ("document.getElementById('hero-title').textContent === 'MLB The Show 23' && "
                    "document.getElementById('game-state').textContent === 'Ready' && "
                    "!document.getElementById('play').hidden && !document.getElementById('play').disabled")
    with session(instance, port, exe, env) as launcher:
        games = launcher.command("get-games")
        expect([game["key"] for game in games], ["show23", "fixture"])
        launcher.wait_command("get-show23", lambda state: state["ready"] and not state["checkingRuntime"])
        page("document.querySelectorAll('#game-list [data-game]').length === 2 && " + show23_ready)
        expect(text("games-caption").lower(), "games")
        shot("show23-ready")

        expect(launcher.command("get-settings")["playerName"], "Tile Player")
        expect(launcher.command("setup-fixture", {"kind": "folder"}), {"busy": True})
        setup_state = launcher.wait_command("get-fixture-setup", lambda state: not state["busy"])
        assert setup_state["stages"]["finish"]["state"] == "done", setup_state
        launcher.wait_command("get-fixture", lambda state: state["ready"] and not state["checkingRuntime"])
        launcher.evaluate("document.getElementById('fixture').click()")
        page("document.getElementById('hero-title').textContent === 'Fixture' && "
             "document.getElementById('game-state').textContent === 'Ready' && !document.getElementById('play').disabled")
        shot("fixture-ready")

        launcher.evaluate("document.getElementById('play').click()")
        # The click starts Play asynchronously: wait for the session, or for the page to report why it did not start.
        refused = "document.getElementById('play-result-text').textContent"
        try:
            playing = launcher.wait_command("get-fixture-play", lambda state: state["phase"] == "playing" or
                                            "result" in state or launcher.evaluate(refused))
        except TimeoutError:
            playing = launcher.command("get-fixture-play")
        if playing["phase"] != "playing":
            shot("play-refused")
            raise AssertionError((playing, launcher.evaluate(
                "JSON.stringify({state: document.getElementById('game-state').textContent, result: "
                "document.getElementById('play-result-text').textContent, toasts: "
                "document.getElementById('toast-container').textContent, nameDialog: "
                "!document.getElementById('player-name-dialog').hidden})")))
        launcher.wait_command("get-fixture-play", lambda _: engine_log.exists())
        trace = json.loads(engine_log.read_bytes())
        assert Path(trace["argv"][0]).name == "bb-probe.exe" and "TEST00000" in trace["argv"][1], trace
        assert trace["environment"]["BB_USER_NAME"] == "Tile Player", trace
        page("document.getElementById('game-state').textContent.startsWith('Playing') && "
             "!document.getElementById('stop-play').hidden")
        shot("fixture-playing")

        launcher.evaluate("document.getElementById('show23').click()")
        page(show23_ready + " && document.getElementById('stop-play').hidden && "
             "document.querySelector('#fixture .nav-state').classList.contains('accent')")
        show23_state = launcher.command("get-show23")
        assert show23_state["ready"] and not show23_state["runtimeInUse"], show23_state
        expect(launcher.command("get-play")["phase"], "idle")
        expect(launcher.command("get-fixture-play")["phase"], "playing")
        page_state = {"title": text("hero-title"), "gameState": text("game-state"), "play": text("play"),
                      "fixtureTitle": launcher.evaluate("document.getElementById('fixture').title")}
        shot("show23-ready-while-fixture-plays")
        windows = visible_windows(launcher.pid) + visible_windows(trace["pid"])
        assert not windows, windows

        launcher.evaluate("document.getElementById('fixture').click()")
        page("document.getElementById('game-state').textContent.startsWith('Playing')")
        launcher.evaluate("document.getElementById('stop-play').click()")
        stopped = launcher.wait_command("get-fixture-play", lambda state: state["phase"] == "idle")
        assert stopped["result"] == "stopped", stopped
        page("document.getElementById('stop-play').hidden && "
             "document.getElementById('play-result-text').textContent !== ''")
        shot("fixture-stopped")
        expect(launcher.command("get-play")["phase"], "idle")
    return {"instance": instance, "install": str(install), "games": games, "setup": setup_state["stages"]["finish"],
            "trace": trace, "show23": show23_state, "page": page_state, "stopped": stopped,
            "screenshots": shots, "visibleOrForegroundWindows": windows}


def versus_engine(install):
    """Give an install the stand-in engine that answers the capability query, listed in its manifest."""
    data = (RELEASE / "dummy-engine.exe").read_bytes()
    release = (install / "manifests/runtime.txt").read_text().strip()
    (install / "runtime" / release / "emulator/bb-probe.exe").write_bytes(data)
    path = install / "manifests" / release / "emulator.json"
    manifest = json.loads(path.read_bytes())
    for entry in manifest["files"]:
        if entry["path"] == "bb-probe.exe":
            entry.update(size=len(data), sha256=hashlib.sha256(data).hexdigest())
    path.write_bytes(json.dumps(manifest).encode("ascii"))


def show23_match_data(work, exe, env, name, packager):
    """Match data for a 0.2.8 install: the same digest from -selftest, from the page and from a second
    start; the same digest for a second install in another folder; another one with a versus engine."""
    instance = f"{name}-md"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    root = work / "match-data"
    first = show23_028_install.write_install(root / "first", packager, "0.2.8")
    second = show23_028_install.write_install(root / "second place", packager, "0.2.8")
    versus = show23_028_install.write_install(root / "versus", packager, "0.2.8")
    versus_engine(versus)

    def selftest(install):
        report = root / f"{install.parent.name}.json"
        result = subprocess.run([exe, "-selftest", "fingerprint", install, report], capture_output=True, env=env,
                                timeout=60, creationflags=subprocess.CREATE_NO_WINDOW)
        assert result.returncode == 0, (result.returncode, result.stdout, result.stderr)
        printed = json.loads(result.stdout)
        assert printed == json.loads(report.read_bytes()) and printed["selftest"] == "fingerprint", printed
        assert printed["ready"] and len(printed["digest"]) == 64, printed
        assert printed["digest"] == hashlib.sha256(printed["text"].encode("utf-8")).hexdigest(), printed
        words = printed["text"] + "".join(part["value"] + part["source"] for part in printed["parts"])
        assert str(root) not in words and ":" not in words, printed
        return printed

    skip = {"manifests/runtime.lock"}
    before = tree_digest(first, skip)
    one, two, three = selftest(first), selftest(second), selftest(versus)
    expect(one["digest"], two["digest"])
    expect(one["text"], two["text"])
    expect(one["versus"], 0)
    expect(three["versus"], 1)
    assert three["digest"] != one["digest"], three
    assert not (exe.parent / brand.ROOT).exists()
    missing = subprocess.run([exe, "-selftest", "fingerprint", root / "nothing here"], capture_output=True, env=env,
                             timeout=30, creationflags=subprocess.CREATE_NO_WINDOW)
    expect(missing.returncode, 1)
    expect(json.loads(missing.stdout)["problem"], "setup")
    assert not (root / "nothing here").exists()

    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    write(data / "user/properties.json", (json.dumps({"show23-install": str(first)}, indent=2) + "\n").encode())
    starts = []
    for start in (1, 2):
        port = available_ports()[0]
        shot = work / f"show23-match-data-{start}.png"
        with session(instance, port, exe, env) as launcher:
            launcher.wait_command("get-show23", lambda state: not state["checkingRuntime"] and state["ready"])
            expect(launcher.command("get-match-data", {"game": "fixture"}), {"supported": False})
            assert launcher.command("get-match-data", {"game": "show23", "refresh": True})["busy"]
            page = launcher.wait_command("get-match-data", lambda state: not state["busy"], {"game": "show23"}, timeout=30)
            launcher.evaluate("document.getElementById('match-data-open').click()")
            shown = launcher.wait_command("get-match-data", lambda _: launcher.evaluate(
                "!document.getElementById('match-data-digest').hidden"), {"game": "show23"}, timeout=30)
            view = {
                "status": launcher.evaluate("document.getElementById('match-data-status').textContent"),
                "digest": launcher.evaluate("document.getElementById('match-data-digest').textContent"),
                "rows": launcher.evaluate("document.querySelectorAll('#match-data-parts tr').length"),
            }
            launcher.screenshot(shot)
            windows = visible_windows(launcher.pid)
            assert not windows, windows
        expect(page["digest"], one["digest"])
        expect(shown["digest"], one["digest"])
        expect(page["parts"], one["parts"])
        assert " ".join(one["digest"][i:i + 8] for i in range(0, 64, 8)) in view["digest"], view
        expect(view["status"], "This game engine cannot play head-to-head.")
        expect(view["rows"], len(one["parts"]))
        starts.append({"digest": page["digest"], "view": view, "screenshot": str(shot)})
    expect(starts[0]["digest"], starts[1]["digest"])
    after = tree_digest(first, skip)
    assert before == after, sorted(set(before.items()) ^ set(after.items()))
    return {"instance": instance, "digest": one["digest"], "text": one["text"], "parts": one["parts"],
            "secondInstallDigest": two["digest"], "versusInstall": {"digest": three["digest"], "versus": three["versus"]},
            "starts": starts}


def run(out, packager):
    work = out / f"run-{uuid.uuid4().hex[:12]}"
    work.mkdir()
    name = work.name
    report = Report(work)
    top = work / "launcher"
    top.mkdir()
    exe = top / brand.ENTRY
    data = top / f"{brand.ROOT}-test-{name.lower()}"
    install = data / "fixture-install"
    engine_log = work / "engine.json"
    temp = work / "temp"
    temp.mkdir()
    shutil.copyfile(RELEASE / exe.name, exe)
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    stage_bundle(data / "fixture-bundle")
    port, first, second = available_ports()
    env = {key: value for key, value in os.environ.items() if not key.upper().startswith("LAUNCHER_FIXTURE_")}
    env.update(TEMP=str(temp), TMP=str(temp), LAUNCHER_FIXTURE_ENGINE_OUTPUT=str(engine_log),
               LAUNCHER_FIXTURE_SERVER_PORTS=f"{first},{second}")

    def dry_run(game, folder, *, test=True):
        flags = ["-portable", "-test-instance", name] if test else []
        result = subprocess.run([exe, "-dry-run-play", game, folder, *flags],
                                capture_output=True, env=env, timeout=15)
        assert result.returncode == 0, result.stderr.decode("utf-8", errors="replace")
        return json.loads(result.stdout)

    def show23_dry_run():
        folder = work / "Uncreated Show 23 install"
        plan = dry_run("show23", folder, test=False)
        assert Path(plan["executable"]).name == "bb-probe.exe"
        assert "<cache-key>" in plan["arguments"][0]
        assert plan["environment"]["BB_USER_NAME"] == "Player"
        assert not folder.exists()
        assert not (top / brand.ROOT).exists()
        return plan

    report.check("show23-dry-run", show23_dry_run)

    def dummy_engine_exit():
        guest = work / "guest args.txt"
        guest_text = 'fixture argument\n"quoted value"\né\n'
        guest.write_bytes(guest_text.encode("utf-8"))
        trace = work / "stand-in-exit.json"
        process = subprocess.run([RELEASE / "dummy-engine.exe", "--output", trace, "--guest-args", guest, "--exit-code", "19"],
                                 env=env, creationflags=subprocess.CREATE_NO_WINDOW, timeout=10)
        expect(process.returncode, 19)
        recorded = json.loads(trace.read_bytes())
        expect(recorded["guestArguments"], guest_text)
        return {"exitCode": process.returncode, "trace": recorded}

    report.check("dummy-engine-exit", dummy_engine_exit)
    try:
        with session(name, port, exe, env) as launcher:
            def isolation():
                assert launcher.evaluate("document.querySelector('#fixture .nav-label')?.textContent") == "Fixture"
                span = launcher.evaluate("({width: innerWidth, height: innerHeight})")
                shot = work / "page.png"
                launcher.screenshot(shot)
                with shot.open("rb") as stream:
                    signature = stream.read(24)
                assert signature[:8] == b"\x89PNG\r\n\x1a\n"
                width, height = struct.unpack("!II", signature[16:])
                assert width >= 960 and height >= 600, (width, height)
                assert launcher.command("get-settings")["offline"] is True
                assert launcher.command("get-settings")["portable"] is True
                launcher.command("show")
                expect(launcher.command("is-maximized"), False)
                expect(launcher.command("use-this-copy"), {"desktop": False, "startMenu": False})
                windows = visible_windows(launcher.pid)
                assert not windows, windows
                mutex = f"{brand.ROOT}-test-{name}"
                assert test_mutex(mutex), mutex
                assert not (top / brand.ROOT).exists()
                return {"instance": name, "mutex": mutex, "viewport": span,
                        "pageCapture": [width, height], "visibleOrForegroundWindows": windows}

            def setup():
                before = launcher.command("get-fixture")
                assert not before["setUp"], before
                expect(launcher.command("setup-fixture", {"kind": "folder", "install": str(install)}), {"busy": True})
                setup_state = launcher.wait_command("get-fixture-setup", lambda state: not state["busy"])
                assert setup_state["stages"]["finish"]["state"] == "done", setup_state
                state = launcher.wait_command("get-fixture", lambda state: not state["checkingRuntime"])
                assert state["ready"] and state["setUp"], state
                record = json.loads((install / "data/games/TEST00000/game.json").read_bytes())
                assert record["title_id"] == "TEST00000", record
                return {"setup": setup_state, "game": state, "record": record}

            def fixture_dry_run():
                plan = dry_run("fixture", install)
                assert "TEST00000" in plan["arguments"][0]
                assert Path(plan["workingDirectory"]).parent.name == plan["executable"].split("\\")[-3]
                hidden = subprocess.run([exe, "-dry-run-play", "fixture", install], env=env,
                                        capture_output=True, timeout=15)
                assert hidden.returncode == 2 and not hidden.stdout
                return plan

            def play_start():
                expect(launcher.command("play-fixture", {"playerName": "Fixture Player"}), True)
                phase = launcher.wait_command("get-fixture-play", lambda state: state["phase"] in ("playing", "idle"))
                assert phase["phase"] == "playing", phase
                launcher.wait_command("get-fixture-play", lambda state: engine_log.exists())
                trace = json.loads(engine_log.read_bytes())
                assert Path(trace["argv"][0]).name == "bb-probe.exe", trace
                assert trace["argv"][2] == "--content-profile" and trace["environment"]["BB_USER_NAME"] == "Fixture Player", trace
                assert "TEST00000" in trace["argv"][1], trace
                assert not visible_windows(trace["pid"])
                return {"state": phase, "trace": trace}

            def busy():
                setup_state = launcher.command("setup-fixture", {"kind": "folder"})
                assert setup_state["stages"]["check"]["findings"][0]["id"] == "check.busy", setup_state
                return {"setup": setup_state, "play": expect(launcher.command("play-fixture"), False),
                        "verify": expect(launcher.command("verify-fixture"), False),
                        "repair": expect(launcher.command("repair-fixture-runtime"), False)}

            def play_stop():
                expect(launcher.command("stop-fixture-play"), True)
                state = launcher.wait_command("get-fixture-play", lambda state: state["phase"] == "idle")
                assert state["result"] == "stopped", state
                for server_port in (first, second):
                    with socket.socket() as sock:
                        sock.settimeout(1)
                        assert sock.connect_ex((LOOPBACK, server_port)) != 0
                return state

            def verify():
                def verification():
                    expect(launcher.command("verify-fixture"), True)
                    return launcher.wait_command("get-fixture-verify", lambda state: not state["busy"])
                intact = verification()
                assert intact["message"].startswith("Verified "), intact
                assert [row["state"] for row in intact["findings"]] == ["passed"], intact
                source = install / "data/games/TEST00000/base/eboot.bin"
                source.write_bytes(b"Damaged fixture\n")
                damaged = verification()
                assert [row["state"] for row in damaged["findings"]] == ["failed"], damaged
                return {"intact": intact, "damaged": damaged}

            def show23_no_game():
                state = launcher.command("get-show23")
                assert not state["setUp"] and state["folder"] == "", state
                setup_state = launcher.command("setup-show23", {"kind": "invalid"})
                assert setup_state["stages"]["check"]["findings"][0]["id"] == "check.selection", setup_state
                expect(launcher.command("play-show23"), True)
                play = launcher.wait_command("get-play", lambda state: state["phase"] == "idle")
                assert play["result"] == "paths", play
                expect(launcher.command("verify-show23"), True)
                verify_state = launcher.wait_command("get-verify", lambda state: not state["busy"])
                assert verify_state["findings"] == [], verify_state
                diagnostics = launcher.command("get-support-diagnostics")
                assert diagnostics, diagnostics
                return {"setup": setup_state, "play": play, "verify": verify_state,
                        "diagnosticsFields": sorted(diagnostics)}

            def show23_offline_commands():
                cards = launcher.command("get-card-import")
                expect(cards["blocked"], "offline")
                expect(launcher.command("start-card-import"), "offline")
                mods = launcher.command("get-mods", {"game": "show23"})
                expect(mods, {"installed": False, "running": False, "mods": []})
                expect(launcher.command("browse-file"), None)
                expect(launcher.command("browse-folder"), None)
                expect(launcher.command("copy-to-clipboard", {"text": "Fixture diagnostics"}), {"success": False})
                expect(launcher.command("check-parts"), False)
                expect(launcher.command("start-launcher-update"), False)
                expect(launcher.command("save-setting", {"key": "playerName", "value": "Fixture Player"}), True)
                settings = launcher.command("get-settings")
                expect(settings["playerName"], "Fixture Player")
                return {"cards": cards, "mods": mods, "settings": settings}

            for feature, check in (
                ("test-instance-and-page", isolation), ("fixture-setup", setup), ("fixture-dry-run", fixture_dry_run),
                ("fixture-play-start", play_start), ("fixture-commands-busy", busy),
                ("fixture-play-stop", play_stop), ("fixture-verify-files", verify), ("show23-without-game", show23_no_game),
                ("show23-offline-commands", show23_offline_commands),
            ):
                report.check(feature, check)
    except Exception as error:
        def startup_failure():
            log = data / "test-error.txt"
            raise RuntimeError(f"{error} {log.read_text(errors='replace') if log.is_file() else ''}") from error
        report.check("launcher-session", startup_failure)
    report.check("show23-existing-install", lambda: show23_existing_install(work, exe, env, name, packager))
    report.check("tiles-independent", lambda: tiles_independent(work, exe, env, name, packager))
    report.check("show23-match-data", lambda: show23_match_data(work, exe, env, name, packager))
    return report.finish()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, default=ROOT / "build/feature-checks")
    parser.add_argument("--show23-packager", type=Path, default=ROOT / "tools/package-versioned.py",
                        help="Packager that stages the runtime of the existing Show 23 install (for example 0.2.8's)")
    args = parser.parse_args()
    out = args.out.resolve()
    out.mkdir(exist_ok=True, parents=True)
    return run(out, args.show23_packager.resolve())


if __name__ == "__main__":
    sys.exit(main())
