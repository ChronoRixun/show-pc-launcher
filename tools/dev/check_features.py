"""Run launcher feature checks against a disposable, off-screen fixture."""

import argparse
import base64
import contextlib
import ctypes
from ctypes import wintypes
import hashlib
import importlib.util
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from io import BytesIO
import json
import msvcrt
import os
from pathlib import Path
import random
import re
import runpy
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time
import traceback
import uuid
from datetime import datetime
from types import SimpleNamespace
from zipfile import ZIP_DEFLATED, ZIP_STORED, ZipFile, ZipInfo

import feature_runs
import outside_games_check
import winzip_aes
from launcher_cdp import LOOPBACK, TIMEOUT_SCALE, attach, scaled, session
from native import dummy_edition_originals
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import launcher_brand as brand  # noqa: E402
from update_e2e_game import feed as game_feed  # noqa: E402
from update_e2e_game import RUNTIME_SET  # noqa: E402
from update_e2e_game import GAME_REPO  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "src/tests/fixtures"))
import show23_028_install  # noqa: E402


ROOT = Path(__file__).resolve().parents[2]
NATIVE = Path(__file__).with_name("native")
RELEASE = ROOT / "build/bin/x64/Release"
SCREENSHOTS = None  # --screenshots: a folder that also receives the friend-match and import pictures
CEF = ROOT / "build/runtime/x64/Release/cef"


def write(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def diagnostic_section(text, title):
    for section in text.strip().split("\n\n"):
        heading, _, rows = section.partition("\n")
        if heading == title:
            return rows.splitlines()
    raise AssertionError(f"Missing diagnostics section {title!r} in {text!r}")


# The server files each game's descriptor asks for (games::game_descriptor::server_files), as placeholders.
SERVER_FILES = {
    "show23": ("roster_decode.py", "manual_mode.py", "card_import.py", "tables/ol-messages.csv", "replies/fixture.txt"),
    "show20": ("launcher_server.py", "cards.py", "collection_content.py", "conquest.py", "cpu.py", "dd.py",
               "exchanges.py", "moments.py", "moment_content.py", "pack_types.py", "progression.py",
               "protocol.py", "rosters.py", "shop.py", "showdown_entry.py", "vendor/Crypto/__init__.py"),
    "show24": ("roster_decode.py", "showdown_covers.py", "card_import.py",
               "tables/ol-messages-CUSA43942-0100.csv", "replies/fixture.txt",
               "content/CUSA43942/r21/manifest.json", "content/CUSA43942/r19/manifest.json",
               "content/CUSA43942/r7/manifest.json"),
}
SERVER_FILES["show24intl"] = SERVER_FILES["show24"]
SERVER_FILES["show21"] = SERVER_FILES["show22"] = SERVER_FILES["show20"]
# Show 21's and 22's other server parts, which run beside the game (games::show21_service, games::show22_service).
SERVER_FILES["show21-service"] = ("card_import.py", "card_link.py", "manual_mode.py", "progress_file.py", "pvp_match.py",
                                  "roster_decode.py", "content/CUSA25016/r1/manifest.json", "replies/fixture.txt",
                                  "tables/fixture.csv")
SERVER_FILES["show22-service"] = tuple(name.replace("CUSA25016", "CUSA29733") for name in SERVER_FILES["show21-service"])


def stage_bundle(data, version=None, game="show23", *, server_script=None, card_importer=None, flags=None, edition_builder=None,
                 service=False):
    """A synthetic runtime in a data folder; flags adds capability fields to the named part manifests.
    service stages Show 21's or 22's server part that runs beside the game instead of the offline one."""
    version = version or (ROOT / "tools/release-version.txt").read_text().strip()
    emulator = {name: b"Synthetic fixture\n" for name in (
        "MANIFEST.tsv", "bbport.ini", "input.ini", "prep/prepare.py",
        "prep/link_modules.py", "prep/link_libc.py", "prep/content_profile.py")}
    script = (NATIVE / "dummy_server.py").read_bytes()
    emulator.update({"bb-probe.exe": (RELEASE / "dummy-engine.exe").read_bytes(), "prepare.py": script})
    base = Path(sys.base_prefix)
    server = {name: b"Synthetic fixture\n" for name in SERVER_FILES[f"{game}-service" if service else game]}
    server_entry = "server.py" if game in ("show20", "show21", "show22") and not service else "olserver.py"
    server.update({server_entry: script if server_script is None else server_script,
                   "python/python.exe": (base / "python.exe").read_bytes()})
    if card_importer is not None:
        server["card_import.py"] = card_importer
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
    if edition_builder is not None:
        layouts["profile"][1].update({f"edition/{name}": body for name, body in edition_builder.items()})
    for part, (directory, files) in layouts.items():
        manifest = {
            "schema": 1, "part": part, "version": version, "channel": "beta" if "-" in version else "stable",
            "min_launcher": "0.2.0",
            "files": [{"path": name, "size": len(payload), "sha256": hashlib.sha256(payload).hexdigest()}
                      for name, payload in sorted(files.items())],
            "compatibility": {other: "*" for other in ("launcher", *layouts) if other != part},
        }
        manifest.update((flags or {}).get(part, {}))
        for name, payload in files.items():
            write(data / "runtime" / version / directory / name, payload)
        write(data / "manifests" / version / f"{part}.json", json.dumps(manifest).encode("ascii"))
    write(data / "manifests/runtime.txt", (version + "\n").encode("ascii"))


def fixture_environment():
    """The caller's environment without fixture overrides or a graphics card choice, and one known large
    card for the launcher's automatic choices (Full render size, Auto shadows off) unless a check names another."""
    env = {key: value for key, value in os.environ.items()
           if not key.upper().startswith(("LAUNCHER_FIXTURE_", "KYTY_SHADOW_SCALE"))
           and key.upper() not in ("ANYPS5_GPU", "KYTY_SPREAD_STADIUM_LIGHTING")}
    env["LAUNCHER_FIXTURE_GPU"] = "Fixture Large Card|16384"
    return env


def available_ports():
    with contextlib.ExitStack() as stack:
        ports = []
        for _ in range(3):
            sock = stack.enter_context(socket.socket())
            sock.bind((LOOPBACK, 0))
            ports.append(sock.getsockname()[1])
        return ports


@contextlib.contextmanager
def held_port(port):
    """Keep a loopback port taken. A program on this PC that already has it does the same."""
    with socket.socket() as sock:
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
        with contextlib.suppress(OSError):
            sock.bind((LOOPBACK, port))
        yield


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


def running(pid):
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.OpenProcess.restype = wintypes.HANDLE
    handle = kernel32.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
    if not handle:
        return False
    try:
        code = wintypes.DWORD()
        return bool(kernel32.GetExitCodeProcess(wintypes.HANDLE(handle), ctypes.byref(code))) and code.value == 259
    finally:
        kernel32.CloseHandle(wintypes.HANDLE(handle))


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
    def __init__(self, root, checks=()):
        self.root = root
        self.checks = set(checks)
        self.rows = []

    def check(self, name, check):
        if self.checks and name not in self.checks and name != "launcher-session":
            return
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
        # A runner keeps the evidence only as an artifact; put each failure's reason in the log as well.
        for name, status, path in self.rows:
            if status != "pass":
                details = json.loads(Path(path).read_text(encoding="utf-8"))
                print()
                print(f"{name}: {details.get('error')}")
                print(details.get("traceback", ""))
        missing = self.checks - {name for name, _, _ in self.rows}
        if missing:
            print(f"No results for requested checks: {', '.join(sorted(missing))}", file=sys.stderr)
        return int(bool(missing) or any(status != "pass" for _, status, _ in self.rows))


def expect(value, wanted):
    assert value == wanted, f"Expected {wanted!r}, got {value!r}"
    return value


def confirm_card_download(launcher, button, text=None):
    launcher.evaluate(f"document.getElementById({json.dumps(button)}).click()")
    body = launcher.evaluate("document.querySelector('#message-box.visible .mb-content')?.textContent || ''")
    if text:
        assert text in body, body
    if body:
        assert "keep using your PC" in body and "cancel at any time" in body, body
        expect(launcher.evaluate("""(() => {
            const button = [...document.querySelectorAll('#message-box.visible button')]
                .find(button => button.textContent === 'Download');
            if (!button) return false;
            button.click();
            return true;
        })()"""), True)
    return body


def tree_digest(root, skip=()):
    files = {}
    for path in sorted(root.rglob("*")):
        rel = path.relative_to(root).as_posix()
        if path.is_file() and rel not in skip:
            files[rel] = hashlib.sha256(path.read_bytes()).hexdigest()
    return files


def test_instance_hot_script(work, exe, env, name):
    """A test instance in one browser process (the default; the other checks use separate ones) runs the page
    inside the launcher. The launcher is built with /CETCOMPAT, so V8's on-stack replacement of a busy loop
    would end it with a shadow stack fail-fast. The launcher stays up through a busy page script."""
    instance = f"{name}-one"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    single = {key: value for key, value in env.items() if key.upper() != "LAUNCHER_FIXTURE_MULTI_PROCESS"}
    port = available_ports()[0]
    with session(instance, port, exe, single) as launcher:
        loop = "(() => { let s = 0; for (let i = 0; i < 30000000; i++) s = (s + i * 7) % 1000003; return s; })()"
        try:
            value = expect(launcher.evaluate(loop), 28665)
        except OSError as error:
            raise AssertionError(f"The launcher ended during a busy page script: {error}") from error
        time.sleep(1)
        assert running(launcher.pid), "The launcher ended after a busy page script."
        expect(launcher.command("get-test-instance"), instance.lower())
    return {"instance": instance, "loop": value, "running": True}


def show23_existing_install(work, exe, env, name, packager):
    """The Show 23 tile reads an install in the 0.2.8 layout as set up and ready, without changing it."""
    instance = f"{name}-s23"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    install = show23_028_install.write_install(work / "show23-028", packager, "0.2.8")
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    write(data / "user/properties.json", (json.dumps({"show23-install": str(install)}, indent=2) + "\n").encode())
    mods = install / "data/mods"
    pack = mods / "Fixture Pack"
    write(pack / "pack.json", b"{}\n")
    write(mods / "readme.txt", b"fixture\n")
    write(mods / "load-order.txt", f"+{pack.name}\n".encode())
    # The shared runtime lease may create manifests/runtime.lock; nothing else may change.
    skip = {"manifests/runtime.lock"}
    before = tree_digest(install, skip)
    port = available_ports()[0]
    shot = work / "show23-028-install.png"
    with session(instance, port, exe, env) as launcher:
        state = launcher.wait_command("get-show23", lambda state: not state["checkingRuntime"])
        assert state["ready"] and state["setUp"] and not state["gameMissing"], state
        assert Path(state["folder"]) == install and state["version"] == "1.00", state
        folder_requests = [
            ({"game": "show23"}, True),
            ({"game": "show23", "name": pack.name}, True),
            ({"game": "show23", "name": "readme.txt"}, False),
            ({"game": "show23", "path": str(install)}, False),
        ]
        for request, allowed in folder_requests:
            expect(launcher.command("open-folder", request), allowed)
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
            "installFiles": len(before), "visibleOrForegroundWindows": windows,
            "openFolder": [allowed for _, allowed in folder_requests]}


GAME_TILES = ["show20", "show21", "show22", "show23", "show24", "show24intl", "show26", "fixture"]
# Games by other authors (docs/outside-games.md) stand after ours in the test build. They have no runtime channel.
OUTSIDE_TILES = ["show15", "show16"]
SHOWN_TILES = [*GAME_TILES[:-1], *OUTSIDE_TILES, "fixture"]
PAGE_TILES = [*OUTSIDE_TILES, *GAME_TILES]  # the page sorts them by the number in their name


def check_ic_sidebar(launcher):
    """The full edition name must fit beside the thumbnail and the status dot."""
    rows = launcher.evaluate("""(async () => {
        await document.fonts.ready;
        return ['show24', 'show24intl'].map(key => {
            const button = document.getElementById(key);
            const label = button.querySelector('.nav-label');
            const row = button.getBoundingClientRect(), box = label.getBoundingClientRect();
            return {text: label.textContent, visible: box.width > 0 && box.height > 0 &&
                    label.scrollWidth <= label.clientWidth && box.top >= row.top && box.bottom <= row.bottom};
        });
    })()""")
    expect(rows, [{"text": "MLB The Show 24", "visible": True},
                  {"text": "MLB The Show 24 International Classic", "visible": True}])


def check_short_sidebar(launcher):
    """Every entry and the version can be reached with the mouse wheel in a short window, and nothing moves for the bar."""
    seen = {}
    # The smallest window with Windows' text size at 132 %, a 1366x768 screen at 125 %, and the default size.
    for width, height in ((727, 455), (1093, 566), (1480, 930)):
        launcher.call("Emulation.setDeviceMetricsOverride", width=width, height=height, deviceScaleFactor=1, mobile=False)
        launcher.evaluate("document.querySelector('.sidebar').scrollTop = 0")
        launcher.call("Input.dispatchMouseEvent", type="mouseWheel", x=100, y=200, deltaX=0, deltaY=2000)
        cut = """['settings', 'support', 'footer-version'].filter(id => {
            const row = document.getElementById(id).getBoundingClientRect();
            return row.bottom > Math.min(innerHeight, document.querySelector('.sidebar').getBoundingClientRect().bottom) + 1;
        })"""
        launcher.wait_command("get-games", lambda _: launcher.evaluate(cut) == [])
        seen[f"{width}x{height}"] = launcher.evaluate("document.getElementById('support').getBoundingClientRect().width")
    assert len(set(seen.values())) == 1, seen
    launcher.evaluate("document.querySelector('.sidebar').scrollTop = 0")
    launcher.call("Emulation.clearDeviceMetricsOverride")


def own_cover_round_trip(launcher):
    """Exercise the real file-change handler, Chromium decoder, command bridge and image routes."""
    def sizes():
        return launcher.evaluate("""['#hero-card', '#show23 img'].map(selector => {
            const image = document.querySelector(selector);
            return image && [image.naturalWidth, image.naturalHeight];
        })""")

    def wait_for(wanted):
        launcher.wait_command("get-games", lambda _: sizes() == wanted)

    def reload_page():
        launcher.evaluate("window.beforeCoverReload = true")
        launcher.call("Page.reload")
        deadline = time.monotonic() + scaled(20)
        while time.monotonic() < deadline:
            with contextlib.suppress(RuntimeError):
                if launcher.evaluate("!window.beforeCoverReload && !!document.getElementById('fixture')"):
                    launcher.evaluate("document.getElementById('show23').click()")
                    return
            time.sleep(0.1)
        raise TimeoutError("Cover fixture did not reload")

    launcher.evaluate("document.getElementById('show23').click()")
    launcher.wait_command("get-games", lambda _: all(size and size[0] for size in sizes()))
    original = sizes()
    launcher.evaluate("document.getElementById('game-settings-open').click()")
    launcher.evaluate("""(() => {
        const canvas = document.createElement('canvas');
        canvas.width = 512;
        canvas.height = 768;
        const ctx = canvas.getContext('2d');
        const pixels = ctx.createImageData(canvas.width, canvas.height);
        let seed = 1;
        for (let i = 0; i < pixels.data.length; i++) {
            seed = (Math.imul(seed, 1664525) + 1013904223) >>> 0;
            pixels.data[i] = i % 4 === 3 ? 255 : seed >>> 24;
        }
        ctx.putImageData(pixels, 0, 0);
        const send = window.executeCommand;
        window.executeCommand = (command, data) => {
            if (command === 'save-cover') window.coverBytes = JSON.stringify({command, data}).length;
            return send(command, data);
        };
        const files = new DataTransfer();
        const png = atob(canvas.toDataURL().split(',')[1]);
        files.items.add(new File([Uint8Array.from(png, c => c.charCodeAt(0))], 'noise.png', {type: 'image/png'}));
        const input = document.getElementById('cover-file');
        input.files = files.files;
        input.dispatchEvent(new Event('change'));
    })()""")
    expected = [[512, 768], [512, 768]]
    wait_for(expected)
    length = launcher.evaluate("window.coverBytes")
    assert 128 * 1024 < length <= 3 * 1024 * 1024, length
    settings = launcher.command("get-settings", {"game": "show23", "options": [{"nested": [True, 1]}]})
    assert "language" in settings, settings
    reload_page()
    wait_for(expected)
    launcher.evaluate("document.getElementById('game-settings-open').click()")
    launcher.evaluate("document.getElementById('cover-reset').click()")
    wait_for(original)
    reload_page()
    wait_for(original)
    result = {"jsonBytes": length, "saved": expected, "restored": original}
    try:
        from PIL import Image, features
    except ImportError:
        result["skipped"] = "Pillow unavailable"
        return result

    rgb = Image.new("RGB", (60, 90), "red")
    exif = Image.Exif()
    exif[274] = 6
    cases = [
        ("rotated", rgb, "JPEG", {"exif": exif}, [40, 60]),
        ("CMYK", rgb.convert("CMYK"), "JPEG", {}, [60, 90]),
        ("16-bit", Image.new("I;16", rgb.size, 32000), "PNG", {}, [60, 90]),
    ]
    animation = {"save_all": True, "append_images": [Image.new("RGB", rgb.size, "blue")], "duration": 100}
    cases.append(("APNG", rgb, "PNG", animation, [60, 90]))
    if features.check("webp"):
        cases.append(("animated WebP", rgb, "WEBP", animation, [60, 90]))
    else:
        result["skipped"] = "Pillow WebP unavailable"
    for label, image, fmt, options, wanted in cases:
        encoded = BytesIO()
        image.save(encoded, format=fmt, **options)
        data = base64.b64encode(encoded.getvalue()).decode("ascii")
        actual = launcher.evaluate(f"""(async () => {{
            const bytes = Uint8Array.from(atob('{data}'), c => c.charCodeAt(0));
            const jpeg = await window.OwnCover.encode(new File([bytes], 'sample'));
            const image = new Image();
            image.src = 'data:image/jpeg;base64,' + jpeg;
            await image.decode();
            return [image.naturalWidth, image.naturalHeight];
        }})()""")
        result[label] = expect(actual, wanted)
    return result


def about_port(launcher):
    """Follow the page buttons through the test bridge, which returns the address instead of opening it."""
    games = {row["key"]: row for row in launcher.command("get-games")}
    launcher.wait_command("get-games", lambda _: launcher.evaluate("!!document.getElementById('fixture')"))
    expect(launcher.evaluate("document.getElementById('about-port').matches('.home-details > :last-child')"), True)
    launcher.evaluate("""(() => {
        const send = window.executeCommand;
        window.executeCommand = (name, data) => {
            const result = send(name, data);
            if (name === 'open-project') window.projectClick = result.then(url => ({data, url}));
            return result;
        };
    })()""")

    def click(line, game, repo, base=False):
        result = launcher.evaluate(f"""(() => {{
            window.projectClick = null;
            document.querySelector('#{line} button').click();
            return window.projectClick;
        }})()""")
        expect(result, {"data": {"game": game, "base": base}, "url": "https://github.com/" + repo})
        return result["url"]

    opened = {}
    for key in ("show20", "show21", "show22", "show23", "show24", "show24intl", "show26"):
        row = games[key]
        expect(row["author"], "ChronoRixun")
        launcher.evaluate(f"document.getElementById('{key}').click()")
        expect(launcher.evaluate("document.getElementById('about-port').hidden"), False)
        expect(launcher.evaluate("document.getElementById('about-author').textContent"),
               row["displayName"] + " for PC is made by ChronoRixun.")
        repo = "ChronoRixun/" + ("show24IC" if key == "show24intl" else key) + "-pc"
        opened[key] = click("about-star", key, repo)
        base, author, base_repo = (("AnyKyty", "simnJS", "simnJS/AnyPS5") if key == "show26"
                                   else ("mlb_pc", "victorgbd", "victorgbd/mlb_pc"))
        expect(launcher.evaluate("document.getElementById('about-base').hidden"), False)
        expect(launcher.evaluate("document.getElementById('about-base').textContent"),
               f"The engine is based on {base} by {author}.")
        opened[key + "-base"] = click("about-base", key, base_repo, True)
    launcher.evaluate("document.getElementById('support').click()")
    opened["launcher"] = click("launcher-star", "launcher", "ChronoRixun/show-pc-launcher")
    launcher.evaluate("document.getElementById('fixture').click()")
    expect(launcher.evaluate("document.getElementById('about-port').hidden"), True)
    expect(launcher.command("open-project", {"game": "fixture", "base": True}), False)
    for key in ("fixture", "unknown", "https://github.com/other/project"):
        expect(launcher.command("open-project", {"game": key}), False)
    expect(launcher.command("open-project", {"game": "show26", "url": "https://example.org/"}), opened["show26"])
    return opened


def open_game_updates(launcher, game):
    launcher.evaluate(
        f"document.getElementById({json.dumps(game)}).click(); document.getElementById('manage-updates').click()")
    launcher.wait_command("get-games", lambda _: launcher.evaluate(
        f"!!document.querySelector('[data-game-group={game}]')?.getClientRects().length"))


def open_game_graphics(launcher, game):
    launcher.evaluate(f"document.getElementById({json.dumps(game)}).click()")
    launcher.wait_command(f"get-{game}", lambda _: launcher.evaluate(
        "!document.getElementById('game-settings-open').hidden"))
    launcher.evaluate("document.getElementById('game-settings-open').click()")


def settings_per_game(work, exe, env, name, packager):
    """Each game has a separate Updates section, while launcher updates and the shared check stay in Settings."""
    instance = f"{name}-rows"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    install = show23_028_install.write_install(work / "rows-show23", packager, "0.2.8")
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    write(data / "user/properties.json", (json.dumps({"show23-install": str(install)}, indent=2) + "\n").encode())
    shots, layouts = {}, {}
    only_show23 = """(() => {
        const fetch = window.fetch.bind(window);
        window.fetch = async (url, init) => {
            const response = await fetch(url, init);
            if (url !== '/command' || JSON.parse(init.body).command !== 'get-games') return response;
            const games = (await response.json()).filter(game => game.key === 'show23');
            return new Response(JSON.stringify(games), { headers: { 'Content-Type': 'application/json' } });
        };
    })();"""
    layout = """JSON.stringify({
        launcher: [...document.querySelectorAll('#launcher-update-row button')].map(button => button.id),
        // The list of keys is the only table here.
        tables: document.querySelectorAll('.page:not([hidden]) table:not(#game-keys table)').length,
        groups: [...document.querySelectorAll('.page:not([hidden]) [data-game-group]')].map(group => ({
            game: group.dataset.gameGroup, heading: document.getElementById(group.getAttribute('aria-labelledby')).textContent,
            channel: group.querySelector('select')?.id,
            version: group.querySelector('[id^="game-channel-version-"]')?.textContent,
            primary: [...group.querySelectorAll('.update-controls button')].map(button => button.id),
            // Downloaded-file actions are nested before the row's own Restore button.
            restore: group.querySelector('.update-details > button')?.id})),
        shared: [...document.querySelectorAll('#settings-launcher #check-parts')].map(button => button.id),
        tiles: [...document.querySelectorAll('#game-list [data-game]')].map(tile => tile.dataset.game)})"""

    def settings(launcher, label, games):
        launcher.wait_command("get-show23", lambda state: state["ready"] and not state["checkingRuntime"])
        launcher.wait_command("get-games", lambda _: launcher.evaluate(
            f"document.querySelectorAll('#game-list [data-game]').length === {len(games)}"))
        launcher.evaluate("document.getElementById('settings').click()")
        main = json.loads(launcher.evaluate(layout))
        expect(main["groups"], [])
        expect(main["tiles"], games)
        expect(main["launcher"], ["launcher-settings-update", "switch-stable", "retry-launcher-version", "check-parts"])
        expect(main["shared"], ["check-parts"])
        groups = []
        for game in (game for game in games if game not in (*OUTSIDE_TILES, "fixture")):
            open_game_updates(launcher, game)
            launcher.wait_command("get-game-channel", lambda _: launcher.evaluate(
                f"!!document.getElementById('game-channel-status-{game}').textContent"), {"game": game})
            current = json.loads(launcher.evaluate(layout))
            expect(current["tables"], 0)
            expect([group["game"] for group in current["groups"]], [game])
            group = current["groups"][0]
            assert f"game-check-parts-{game}" in group["primary"], group
            group["primary"].remove(f"game-check-parts-{game}")
            panel = "game-settings-updates" if game == "show23" else "setup-game-updates"
            expect(launcher.evaluate(f"!document.getElementById('{panel}').hidden && "
                                     f"document.getElementById('{panel}').contains(document.getElementById('game-channel-{game}'))"), True)
            groups.append(group)
        open_game_updates(launcher, "show23")
        expect(launcher.evaluate("document.getElementById('game-channel-status-show23').textContent"),
               "From the install folder")
        path = work / f"settings-per-game-{label}.png"
        launcher.screenshot(path)
        shots[label] = str(path)
        if SCREENSHOTS:
            SCREENSHOTS.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(path, SCREENSHOTS / path.name)
        layouts[label] = {**main, "groups": groups}
        return layouts[label]

    runtime = {"game": "show23", "heading": "MLB The Show 23", "channel": "game-channel-show23",
               "version": "Engine and server 0.2.8",
               "primary": ["game-channel-download-show23", "settings-update-runtime-show23"], "restore": "settings-rollback-runtime-show23"}
    shared = {"launcher": ["launcher-settings-update", "switch-stable", "retry-launcher-version", "check-parts"], "shared": ["check-parts"], "tables": 0}
    with session(instance, available_ports()[0], exe, env) as launcher:
        tile = next(tile for tile in launcher.command("get-games") if tile["key"] == "show20")
        expect(tile["updateVersion"], "1.08")
        all_games = settings(launcher, "six-games", PAGE_TILES)
        check_ic_sidebar(launcher)
        check_short_sidebar(launcher)
        expect(all_games, {**shared, "tiles": PAGE_TILES, "groups": [
            *[{"game": f"show{year}", "heading": f"MLB The Show {year}", "channel": f"game-channel-show{year}",
               "version": "Engine and server —", "restore": f"settings-rollback-runtime-show{year}",
               "primary": [f"game-channel-download-show{year}", f"settings-update-runtime-show{year}"]} for year in (20, 21, 22)],
            runtime,
            {"game": "show24", "heading": "MLB The Show 24", "channel": "game-channel-show24",
                      "version": "Engine and server —", "restore": "settings-rollback-runtime-show24",
                      "primary": ["game-channel-download-show24", "settings-update-runtime-show24"]},
            {"game": "show24intl", "heading": "MLB The Show 24 International Classic", "channel": "game-channel-show24intl",
             "version": "Engine and server —", "restore": "settings-rollback-runtime-show24intl",
             "primary": ["game-channel-download-show24intl", "settings-update-runtime-show24intl"]},
            {"game": "show26", "heading": "MLB The Show 26", "channel": "game-channel-show26",
             "version": "Package version —", "restore": "settings-restore-show26",
             "primary": ["game-channel-download-show26"]}]})
        launcher.call("Page.enable")  # without it the script is not added to the reloaded page
        launcher.call("Page.addScriptToEvaluateOnNewDocument", source=only_show23)
        launcher.call("Page.reload")
        # Until the page has loaded again there is no window.executeCommand to wait with.
        deadline = time.monotonic() + scaled(20)
        while True:
            with contextlib.suppress(RuntimeError):  # the old page's context may go away mid-call
                if launcher.evaluate("document.readyState === 'complete' && typeof window.executeCommand === 'function' "
                                     "&& !!window.GameChannelView"):
                    break
            assert time.monotonic() < deadline, "the page did not load again"
            time.sleep(0.1)
        one = settings(launcher, "one-game", ["show23"])
        expect(one, {**shared, "tiles": ["show23"], "groups": [runtime]})
        windows = visible_windows(launcher.pid)
        assert not windows, windows
    return {"instance": instance, "install": str(install), "layouts": layouts, "screenshots": shots,
            "visibleOrForegroundWindows": windows}


def settings_channel_follow(work, exe, env, name, packager):
    """Set up > Updates on a launcher set to Beta: each game's Updates section
    reads "Same as the launcher (Beta)" and the backend resolves Beta for it; switching the launcher to
    Stable renames both rows at once and the backend resolves Stable; a game's own choice stays its own."""
    instance = f"{name}-chan"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    write(data / "user/properties.json", (json.dumps({"launcher-update-channel": "beta"}, indent=2) + "\n").encode())
    games = [game for game in GAME_TILES if game != "fixture"]
    rows = "JSON.stringify(Object.fromEntries(%s.map(game => [game, {value: document.getElementById('game-channel-' + game)?.value, " \
           "follow: document.getElementById('game-channel-' + game)?.querySelectorAll('option')[0]?.textContent}])))" % json.dumps(list(games))

    def labels(launcher, channel):
        wanted = f"Same as the launcher ({channel.title()})"
        launcher.wait_command("get-settings", lambda _: all(row["follow"] == wanted for row in json.loads(launcher.evaluate(rows)).values()))
        return json.loads(launcher.evaluate(rows))

    def resolved(launcher):
        return {game: launcher.command("get-game-channel", {"game": game})["channel"] for game in games}

    shots = {}
    with session(instance, available_ports()[0], exe, env) as launcher:
        launcher.wait_command("get-games", lambda _: launcher.evaluate(
            f"document.querySelectorAll('#game-channels .game-group').length === {len(games)}"))
        launcher.wait_command("get-games", lambda _: launcher.evaluate(
            "document.querySelector('#game-list [aria-current=page]')?.dataset.game === 'show23'"))
        launcher.evaluate("document.getElementById('settings').click()")
        expect(launcher.command("get-settings")["channel"], "beta")
        beta = labels(launcher, "beta")
        expect(beta, {game: {"value": "", "follow": "Same as the launcher (Beta)"} for game in games})
        beta_resolved = expect(resolved(launcher), dict.fromkeys(games, "beta"))
        open_game_updates(launcher, "show23")
        shots["beta"] = str(work / "settings-channel-beta.png")
        launcher.screenshot(Path(shots["beta"]))

        launcher.evaluate("document.getElementById('settings').click()")
        launcher.evaluate("document.getElementById('channel-stable').click()")
        stable = labels(launcher, "stable")
        expect(launcher.command("get-settings")["channel"], "stable")
        stable_resolved = expect(resolved(launcher), dict.fromkeys(games, "stable"))
        open_game_updates(launcher, "show23")
        shots["stable"] = str(work / "settings-channel-stable.png")
        launcher.screenshot(Path(shots["stable"]))

        # Show 23 on its own Beta channel: its row keeps Beta, Show 24 keeps following the launcher.
        expect(launcher.command("set-game-channel", {"game": "show23", "channel": "beta"}), True)
        own = expect(resolved(launcher), {**dict.fromkeys(games, "stable"), "show23": "beta"})
        expect(launcher.command("set-game-channel", {"game": "show23", "channel": ""}), True)
        launcher.evaluate("document.getElementById('settings').click()")
        launcher.evaluate("document.getElementById('channel-beta').click()")
        back = labels(launcher, "beta")
        expect(resolved(launcher), dict.fromkeys(games, "beta"))
        windows = visible_windows(launcher.pid)
        assert not windows, windows
    return {"instance": instance, "beta": beta, "betaResolved": beta_resolved, "stable": stable,
            "stableResolved": stable_resolved, "ownChoice": own, "backToBeta": back, "screenshots": shots,
            "visibleOrForegroundWindows": windows}


def tiles_independent(work, exe, env, name, packager):
    """Two tiles on one instance: Play started from the fixture tile leaves the Show 23 tile Ready."""
    instance = f"{name}-tiles"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    install = show23_028_install.write_install(work / "tiles-show23", packager, "0.2.8")
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    stage_bundle(data / "fixture-bundle")
    # A saved player name: Play starts without the first-Play name prompt.
    properties = {"show23-install": str(install), "show23-player-name": "Tile Player", "launcher-last-game": "removed"}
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
        expect([game["key"] for game in games], SHOWN_TILES)
        launcher.wait_command("get-show23", lambda state: state["ready"] and not state["checkingRuntime"])
        page(f"document.querySelectorAll('#game-list [data-game]').length === {len(games)} && " + show23_ready)
        expect(text("games-caption").lower(), "games")
        shot("show23-ready")

        # A name saved with a space (the game shows it as X) is replaced once, and the page is told.
        named = launcher.command("get-settings")
        expect(named["lastGame"], "removed")
        expect(launcher.command("save-setting", {"key": "lastGame", "value": "unknown"}), False)
        expect((named["playerName"], named["playerNameReplaced"]), ("Tile_Player", "Tile Player"))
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
        assert trace["environment"]["BB_USER_NAME"] == "Tile_Player", trace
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
        launcher.wait_command("get-settings", lambda settings: settings["lastGame"] == "fixture")
    # The remembered tile wins over Show 23, the first set-up game in this instance.
    with session(instance, available_ports()[0], exe, env) as launcher:
        page("document.querySelector('#game-list [aria-current=page]')?.dataset.game === 'fixture'")
    return {"instance": instance, "install": str(install), "games": games, "setup": setup_state["stages"]["finish"],
            "trace": trace, "show23": show23_state, "page": page_state, "stopped": stopped,
            "screenshots": shots, "visibleOrForegroundWindows": windows}


SHOW24_CONTENT = "UP9000-CUSA43942_00-MLBTHESHOW24SHIP"
SHOW24_DIRECTORIES = ("PS4", "CROSS", "FLUX", "FRONTEND")
SHOW24_MODULES = ("libc.prx", "libSceFace.prx", "libSceFios2.prx", "libSceHand.prx", "libSceS3DConversion.prx")


def param_sfo(update, title="CUSA43942", content=SHOW24_CONTENT, name=None, attribute=0x20800002):
    """A param.sfo with the four fields every game needs (as src/tests/input_fixtures.hpp builds it).
    With name, also the TITLE and ATTRIBUTE fields that Show 21 and 22 check."""
    fields = [("TITLE_ID", title), ("CATEGORY", "gp" if update else "gd"),
              ("APP_VER", "01.21" if update else "01.00"), ("CONTENT_ID", content)]
    if name:
        fields += [("TITLE", name), ("ATTRIBUTE", attribute)]
    table = bytearray(20 + len(fields) * 16)
    keys, values = b"", b""
    table[0:4] = b"\0PSF"
    struct.pack_into("<IIII", table, 4, 0x101, len(table), 0, len(fields))
    for i, (key, value) in enumerate(fields):
        number = isinstance(value, int)
        data = struct.pack("<I", value) if number else value.encode("utf-8") + b"\0"
        struct.pack_into("<HHIII", table, 20 + i * 16, len(keys), 0x0404 if number else 0x0204, len(data), len(data), len(values))
        keys += key.encode("ascii") + b"\0"
        values += data
    struct.pack_into("<I", table, 12, len(table) + len(keys))
    return bytes(table) + keys + values


def show24_game_folder(root, update):
    """A tiny unpacked Show 24 folder in the layout of the real dumps (the update has no sce_module).
    Returns its references for LAUNCHER_FIXTURE_SHOW24_REFERENCE."""
    eboot = b"Synthetic Show 24 " + (b"update\n" if update else b"base\n")
    write(root / "eboot.bin", eboot)
    write(root / "sce_sys/param.sfo", param_sfo(update))
    write(root / ("PATCHLIST.BIN" if update else "FILELIST.BIN"), b"list\n")
    if not update:
        (root / "BOOT").mkdir(parents=True, exist_ok=True)
    directories = []
    for name in SHOW24_DIRECTORIES:
        write(root / name / "asset.bin", name.encode("ascii"))
        directories.append(len(name))
        if name == "FRONTEND" and not update:
            roster = b"Synthetic stock roster\n"
            write(root / name / "STATS/ROSTER.DAT", roster)
            directories[-1] += len(roster)
    reference = {"executable": {"size": len(eboot), "sha256": hashlib.sha256(eboot).hexdigest()},
                 "directories": directories}
    if not update:
        modules = []
        for name in SHOW24_MODULES:
            data = b"Synthetic module " + name.encode("ascii")
            write(root / "sce_module" / name, data)
            modules.append({"size": len(data), "sha256": hashlib.sha256(data).hexdigest()})
        reference["modules"] = modules
    return reference


def listening(host, port):
    with socket.socket() as sock:
        sock.settimeout(1)
        return sock.connect_ex((host, port)) == 0


def show26_package_members(files, version, carry=False):
    manifest = {"format": 1, "version": version, "python": "python/python.exe",
                "prepare": "tools/prepare26.py", "play": "tools/play26.py", "sums": "SHA256SUMS.txt"}
    if carry:
        manifest["carry_over"] = 1
    base = Path(sys.base_prefix)
    members = dict(files, **{"show26-package.json": json.dumps(manifest).encode(),
                            "python/python.exe": (base / "python.exe").read_bytes()})
    for pattern in ("python3*.dll", "vcruntime140*.dll"):
        for path in base.glob(pattern):
            members[f"python/{path.name}"] = path.read_bytes()
    abi = f"{sys.version_info.major}{sys.version_info.minor}"
    members[f"python/python{abi}._pth"] = f"{base / 'Lib'}\n{base / 'DLLs'}\n".encode()
    checksum = "".join(f"{hashlib.sha256(content).hexdigest()}  {path}\n"
                       for path, content in sorted(members.items()))
    return dict(members, **{"SHA256SUMS.txt": checksum.encode()})


def range_zip(name, rows, *, delay=0):
    """Serve one ZIP with a strong ETag and record each requested interval."""
    etag = '"loopback-asset-1"'

    def send(handler, payload):
        if handler.path.rsplit("/", 1)[-1] != name:
            return False
        size = len(payload)
        header = handler.headers.get("Range")
        match = re.fullmatch(r"bytes=(\d+)-(\d+)", header or "")
        validator = handler.headers.get("If-Range")
        first, last = (int(value) for value in match.groups()) if match else (0, size - 1)
        partial = bool(match and 0 <= first <= last < size and validator in (None, etag))
        if not partial:
            first, last = 0, size - 1
        rows.append({"status": 206 if partial else 200, "first": first, "last": last, "ifRange": validator})
        handler.send_response(206 if partial else 200)
        if partial:
            handler.send_header("Content-Range", f"bytes {first}-{last}/{size}")
        handler.send_header("ETag", etag)
        handler.send_header("Content-Length", str(last - first + 1))
        handler.end_headers()
        try:
            view = memoryview(payload)
            for offset in range(first, last + 1, 256 * 1024):
                if delay and first != last:
                    time.sleep(delay)
                handler.wfile.write(view[offset:min(last + 1, offset + 256 * 1024)])
        except (ConnectionAbortedError, BrokenPipeError, ConnectionResetError):
            pass
        return True

    return send


def assert_resumed_ranges(rows, size):
    assert rows[0] == {"status": 206, "first": 0, "last": 0, "ifRange": None}, rows
    assert all(r["status"] == 206 and r["ifRange"] == '"loopback-asset-1"' for r in rows[1:]), rows
    edges = [size * lane // 4 for lane in range(5)]
    assert any(r["first"] not in edges[:-1] for r in rows[1:]), rows
    assert all(r["last"] + 1 in edges[1:] for r in rows[1:]), rows
    return sum(r["last"] - r["first"] + 1 for r in rows[1:])


def show26_part_feed(version, payload, *, runnable=False, card_checks=False, tools=None):
    members = {
        "runtime": {"runtime/relinker.exe": b"fixture", "runtime/libs/transfer.prx": payload},
        "server": {"server/olserver.py": b"pass"},
        "tools": {"tools/prepare26.py": b"pass", "tools/play26.py": b"pass",
                  "runtime/tools/cert_write.exe": b"fixture", "runtime/tools/gen_key.exe": b"fixture"},
        "python": {"python/python.exe": b"fixture"},
    }
    if runnable:
        scripts = ROOT / "src/tests/fixtures"
        members["server"].update({f"server/{name}.py": b"# Card fixture\n"
                                  for name in ("card_import26", "card_art26", "card_art_runtime")})
        members["tools"].update({f"tools/{name}26.py": (scripts / f"show26_managed_{name}.py").read_bytes()
                                 for name in ("prepare", "play")})
        members["python"] = {path: data for path, data in show26_package_members({}, version).items()
                             if path.startswith("python/")}
    if card_checks:
        members["tools"]["tools/show26_card_checks.py"] = (scripts / "show26_card_checks.py").read_bytes()
        members["tools"]["tools/play26.py"] = b"""import sys
assert sys.argv[1:] == ['--capabilities']
print('{"schema":1,"render_sizes":["full"],"experimental_render_sizes":[],"capabilities":["card-checks-v1"]}')
"""
    members["tools"].update(tools or {})
    assets, parts = {}, []
    compression = ZIP_DEFLATED if runnable else ZIP_STORED
    for role, files in members.items():
        leaf = f"show26-{role}-{version}.zip"
        with BytesIO() as stream:
            with ZipFile(stream, "w") as archive:
                for path, contents in files.items():
                    # Keep unchanged parts byte-identical across independently built releases.
                    archive.writestr(ZipInfo(path), contents, compress_type=compression)
            assets[leaf] = stream.getvalue()
        parts.append({"part": role, "version": version, "name": leaf, "size": len(assets[leaf]),
                      "sha256": hashlib.sha256(assets[leaf]).hexdigest()})
    assets["set.json"] = json.dumps({"schema": 2, "game": "show26", "version": version, "channel": "stable",
                                   "min_launcher": "1.4.0", "parts": parts}).encode()
    fixture = SimpleNamespace(repo="ChronoRixun/show26-pc", sets={version: assets}, tampered={})
    return fixture, parts


def seed_show26_shader_caches(run):
    caches = {run / "_PipelineCache": b"primary shaders", run / "peer/_PipelineCache": b"peer shaders"}
    for directory, content in caches.items():
        write(directory / "compiled", content)
    return caches


def expect_show26_shader_caches(caches, *, kept):
    for directory, content in caches.items():
        if kept:
            compiled = directory / "compiled"
            assert compiled.is_file(), f"Shader cache was removed: {directory}"
            expect(compiled.read_bytes(), content)
        else:
            assert not directory.exists(), directory


def show26_shader_cache_inputs(work):
    """Exercise the stand-in Prepare's cache inputs independently of the launcher."""
    from unittest.mock import patch

    root = work / "shader-cache-inputs"
    package, dump, run = root / "package", root / "dump", root / "install/run"
    prepare = package / "tools/prepare26.py"
    write(prepare, (ROOT / "src/tests/fixtures/show26_managed_prepare.py").read_bytes())
    write(package / "show26-package.json", b'{"version":"0.1.11"}')
    write(package / "SHA256SUMS.txt", b"fixture inventory")
    write(package / "runtime/relinker.exe", b"relinker v1")
    write(package / "runtime/libs/transfer.prx", b"translator v1")
    write(dump / "eboot.bin", b"copied executable v1")
    write(dump / "sce_module/libc.prx", b"guest libc v1")
    write(dump / "sce_sys/param.json", b"{}")

    def switch(height):
        result = subprocess.run([sys.executable, "-B", prepare, dump, run, "--update-in-place",
                                 "--import-cache", run.parent / "import-cache", "--render-height", str(height)],
                                capture_output=True, text=True, timeout=15, creationflags=subprocess.CREATE_NO_WINDOW)
        assert result.returncode == 0, result.stderr

    switch(720)
    caches = seed_show26_shader_caches(run)
    switch(900)
    expect_show26_shader_caches(caches, kept=True)
    cases = {"render-size-only": "kept"}
    for label, path, data, height, kept in (
        ("tools-only", package / "tools/helper.py", b"# updated tool", 900, True),
        ("identical-relink", package / "runtime/relinker.exe", b"relinker v2", 720, True),
        ("base-image", package / "patches/fixture-relink-output.json", b'{"image":"patched"}', 720, False),
        ("copied-eboot", dump / "eboot.bin", b"copied executable v2", 720, False),
        ("guest-libc", dump / "sce_module/libc.prx", b"guest libc v2", 720, False),
        ("translator", package / "runtime/libs/transfer.prx", b"translator v2", 720, False),
        ("repaired-cap", run / "app-online-720.exe", b"corrupt cap", 900, False),
        ("missing-active-input", run / "libs/transfer.prx", None, 900, False),
    ):
        caches = seed_show26_shader_caches(run)
        if data is None:
            path.unlink()
        else:
            write(path, data)
        switch(height)
        expect_show26_shader_caches(caches, kept=kept)
        cases[label] = "kept" if kept else "cleared"
    expect((run / "libs/transfer.prx").read_bytes(), b"translator v2")
    caches = seed_show26_shader_caches(run)
    selection = run.parent / "selection.json"
    prior_selection = selection.read_bytes()
    target = run / "app.exe"
    prior_image = target.read_bytes()
    replace = Path.replace

    def refuse_selection(path, destination):
        if destination == selection and path.name.startswith("new-"):
            raise PermissionError("Fixture: selection could not be published")
        return replace(path, destination)

    publish = runpy.run_path(str(prepare))["publish_switch"]
    with patch.object(Path, "replace", refuse_selection):
        try:
            publish(run.parent, {target: b"new image", selection: b"new selection"}, caches)
        except PermissionError as error:
            expect(str(error), "Fixture: selection could not be published")
        else:
            raise AssertionError("The fixture switch should have failed")
    expect(selection.read_bytes(), prior_selection)
    expect(target.read_bytes(), prior_image)
    expect_show26_shader_caches(caches, kept=True)
    cases["failed-switch"] = "restored"
    return cases


def show26_render_update(work, exe, env, name, *, capture=None):
    first, second = "0.1.8", "0.1.9"
    old, _ = show26_part_feed(first, b"old fixture runtime", runnable=True)
    updated, parts = show26_part_feed(second, b"new fixture runtime", runnable=True)
    game = {"game": "show26"}
    dump = work / "render-app0"
    write(dump / "eboot.bin", b"synthetic executable")
    write(dump / "sce_sys/param.json", b'{"titleId":"PPSA30630","contentVersion":"01.018.000"}')
    control = work / "render-play-mode.txt"
    control.write_text("ready")
    evidence = {}
    for fresh in (False, True):
        instance = name + ("-s26-fresh" if fresh else "-s26-render")
        data = exe.parent / f"{brand.ROOT}-test-{instance}"
        shutil.copytree(CEF, data / "data/cef/release")
        shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
        install = data / "data/games/show26"
        run = install / "run"
        flags = ("-fixture-capture-window",) if capture else ()
        fixture = SimpleNamespace(repo=old.repo, sets=dict(updated.sets if fresh else old.sets), tampered={})
        with game_feed(fixture, tag_prefix="") as (port, requests), session(
                instance, available_ports()[0], exe,
                dict(env, LAUNCHER_FIXTURE_PORT=str(port), LAUNCHER_FIXTURE_SHOW26_PLAY=str(control)),
                flags=flags) as launcher:
            def channel(phase):
                return launcher.wait_command("get-game-channel", lambda value: value["phase"] == phase, game)

            def download(version):
                expect(launcher.command("check-game-channel", game), True)
                expect(channel("available")["latest"], version)
                expect(launcher.command("download-game-channel", {**game, "version": version}), True)
                channel("ready")

            def setup(version):
                expect(launcher.command("setup-show26", {"dump": str(dump), "packageVersion": version})["busy"], True)
                result = launcher.wait_command("get-show26-setup", lambda value: not value["busy"])
                assert result["succeeded"], result
                channel("pending")

            def rendered():
                return launcher.command("get-show26-render-size")

            def journal():
                path = install / "launcher-selection.json"
                return json.loads(path.read_bytes()) if path.exists() else {}

            def play():
                expect(launcher.command("play-show26", {"mode": "online"}), True)
                result = launcher.wait_command("get-show26-play", lambda value: value["phase"] == "idle")
                expect(result["message"], "")

            def shown(condition, label=None):
                deadline = time.monotonic() + scaled(12)
                while not launcher.evaluate(condition):
                    assert time.monotonic() < deadline, (condition, rendered(), journal())
                    time.sleep(0.1)
                if capture and label:
                    launcher.evaluate("document.getElementById('show26-render-row').scrollIntoView({block:'center'})")
                    capture(launcher, f"show26-render-{label}")

            select = "document.getElementById('show26-render-size')"
            reason = "document.getElementById('show26-render-result').textContent"
            capability_trace = control.with_suffix(".capabilities")
            prior_probes = capability_trace.read_text().splitlines().count(second) if capability_trace.exists() else 0
            if fresh:
                shown("!!document.querySelector('#game-list [data-game=show26]')")
                shown("!document.getElementById('game-settings-open').hidden && "
                      "document.getElementById('game-settings-page').hidden")
                render_status = launcher.command("get-show26-render-size")
                expect((render_status["blocked"], render_status["reason"]), (True, "setupRequired"))
                open_game_updates(launcher, "show26")
                shown("!document.getElementById('setup').hidden && "
                      "!document.getElementById('setup-game-updates').hidden")
            expect(launcher.command("save-setting", {"key": "playerName", "value": "Fixture_Player"}), True)
            download(second if fresh else first)
            setup(second if fresh else first)
            if not fresh:
                play()
                expect(channel("up-to-date")["installed"], first)
                expect(journal()["current"]["version"], first)
                write(run / "_sd/save.dat", b"progress from 0.1.8")
                (run / "play-args.json").unlink()
                open_game_graphics(launcher, "show26")
                shown(f"!{select}.disabled && {select}.options[3].disabled")
                launcher.evaluate("document.querySelector('#game-list [data-game=show26]').click()")
                fixture.sets.update(updated.sets)
                download(second)
                control.write_text("probe-error")
                shaders = seed_show26_shader_caches(run)
                expect(launcher.command("update-show26-package", {"version": second}), True)
                channel("pending")
                downloaded = [path.rsplit("/", 1)[-1] for path in requests if f"/v{second}/" in path and path.endswith(".zip")]
                expect(downloaded, [part["name"] for part in parts if part["part"] == "runtime"])
                expect_show26_shader_caches(shaders, kept=False)
                open_game_graphics(launcher, "show26")
            if fresh:
                open_game_graphics(launcher, "show26")
            pending = journal()
            expect(pending["trial"]["version"], second)
            assert not (run / "play-args.json").exists()
            shown(f"!{select}.disabled && !{select}.options[3].disabled",
                  "fresh-pending" if fresh else "update-pending")
            deadline = time.monotonic() + scaled(12)
            while capability_trace.read_text().splitlines().count(second) < prior_probes + 2:
                assert time.monotonic() < deadline, capability_trace.read_text()
                time.sleep(0.1)
            if not fresh:
                (install / "pause-prepare").touch()
                expect(launcher.command("verify-show26")["busy"], True)
                expect(rendered()["blocked"], False)
            shaders = seed_show26_shader_caches(run)
            launcher.evaluate(f"(() => {{ const size = {select}; size.value = '720p'; "
                              "size.dispatchEvent(new Event('change')); })()")
            if not fresh:
                shown(f"{select}.disabled && /Preparing/.test({reason})", "preparing")
            shown(f"!{select}.disabled && {select}.value === '720p'", None if fresh else "pending-720p")
            prepared = journal()
            expect(prepared["current"], pending["current"])
            expect(prepared["previous"], pending["previous"])
            expect(prepared["trial"]["version"], second)
            assert prepared["trial"]["input_key"] != pending["trial"]["input_key"]
            expect(json.loads((run / "preview26.json").read_bytes())["inputs"]["render_height"], 720)
            expect_show26_shader_caches(shaders, kept=True)
            expect(json.loads((install / "prepare-args.json").read_bytes())[-2:], ["--render-height", "720"])
            assert not (run / "play-args.json").exists()
            (install / "pause-prepare").unlink(missing_ok=True)
            if not fresh:
                expect((run / "_sd/save.dat").read_bytes(), b"progress from 0.1.8")
            play()
            expect(channel("up-to-date")["installed"], second)
            expect(journal()["current"], prepared["trial"])
            expect(journal()["trial"], None)
            shown(f"!{select}.disabled && {select}.value === '720p'", None if fresh else "confirmed-720p")
            if not fresh:
                control.write_text("hold")
                expect(launcher.command("play-show26", {"mode": "offline"}), True)
                launcher.wait_command("get-show26-play", lambda value: value["phase"] == "playing")
                shown(f"{select}.disabled && /Close MLB The Show 26/.test({reason})", "running")
                expect(launcher.command("set-show26-render-size", {"value": "full"})["pending"], "")
                control.write_text("ready")
                launcher.wait_command("get-show26-play", lambda value: value["phase"] == "idle")
                shown(f"!{select}.disabled && {select}.value === '720p'")
            evidence["fresh" if fresh else "update"] = {"trialBefore": pending["trial"],
                "trialAfter": prepared["trial"], "current": journal()["current"], "changedWithoutPlay": True,
                "renderChangeKeptShaderCaches": True,
                "probesFor019": capability_trace.read_text().splitlines().count(second) - prior_probes}
            if not fresh:
                evidence["update"]["runtimeUpdateClearedShaderCaches"] = True
    return evidence


def show26_close_during_check(work, exe, env, name):
    """Close the windowless page with its own button while its managed render probe awaits shutdown."""
    version = "0.1.12"
    game = {"game": "show26"}
    fixture, _ = show26_part_feed(version, b"synthetic probe data\n" * 131072, runnable=True)
    root = work / "close-during-check"
    root.mkdir()
    launcher_exe = root / brand.ENTRY
    shutil.copyfile(exe, launcher_exe)
    instance = name + "-s26-close"
    data = root / f"{brand.ROOT}-test-{instance}"
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    write(data / "user/properties.json", b'{"launcher-auto-shortcuts":"false","launcher-last-game":"show26"}\n')
    dump = root / "app0"
    write(dump / "eboot.bin", b"synthetic executable")
    write(dump / "sce_sys/param.json", b'{"titleId":"PPSA30630","contentVersion":"01.018.000"}')
    control = root / "play-fixture.txt"
    control.write_text("ready", encoding="ascii")
    log = data / "data/logs/show-pc.log"
    results = []
    entered = "Show 26 close check: verification returned"
    finished = "Show 26 close check: finished after stop"
    exited = "launcher: exiting (code 0)"

    def lines():
        try:
            return log.read_text(encoding="utf-8", errors="replace").splitlines()
        except FileNotFoundError:
            return []

    with game_feed(fixture, tag_prefix="") as (feed, _):
        local = dict(env, LAUNCHER_FIXTURE_PORT=str(feed), LAUNCHER_FIXTURE_SHOW26_PLAY=str(control))
        with session(instance, available_ports()[0], launcher_exe, local) as launcher:
            expect(launcher.command("save-setting", {"key": "playerName", "value": "Fixture_Player"}), True)
            expect(launcher.command("check-game-channel", game), True)
            launcher.wait_command("get-game-channel", lambda s: s["phase"] == "available", game)
            expect(launcher.command("download-game-channel", {**game, "version": version}), True)
            launcher.wait_command("get-game-channel", lambda s: s["phase"] == "ready", game)
            expect(launcher.command("setup-show26", {"dump": str(dump), "packageVersion": version})["busy"], True)
            assert launcher.wait_command("get-show26-setup", lambda s: not s["busy"])["succeeded"]
            launcher.wait_command("get-show26-render-size", lambda s: s["phase"] == "" and len(s["sizes"]) > 1)

        for attempt in range(1, 4):
            # The launcher's own log is cleared so no evidence can leak from an earlier attempt.
            log.unlink(missing_ok=True)
            port = available_ports()[0]
            args = [str(launcher_exe), "-portable", "-test-instance", instance, "--remote-debugging-port", str(port)]
            with (root / f"close-{attempt}.log").open("wb") as output:
                process = subprocess.Popen(
                    args, cwd=root, env=dict(local, LAUNCHER_FIXTURE_SHOW26_CLOSE_CHECK="1"),
                    stdin=subprocess.DEVNULL, stdout=output, stderr=subprocess.STDOUT,
                    creationflags=subprocess.CREATE_NO_WINDOW | subprocess.BELOW_NORMAL_PRIORITY_CLASS)
                try:
                    launcher = attach(instance, port, process)
                    try:
                        status = launcher.wait_command("get-show26-render-size",
                                                       lambda s: s["phase"] == "checking" and entered in lines())
                        before = lines()
                        assert finished not in before and exited not in before, before
                        # The title bar's own button, pressed after the observer has detached.
                        launcher.evaluate("setTimeout(() => document.getElementById('close-button').click(), 500); true")
                    finally:
                        launcher.connection.close()
                    start = time.monotonic()
                    try:
                        code = process.wait(timeout=scaled(25))
                    except subprocess.TimeoutExpired as error:
                        raise AssertionError(f"Close {attempt} timed out while checking: {lines()[-20:]}") from error
                    trace = lines()
                    row = {"attempt": attempt, "phaseBeforeClose": status["phase"], "debugConnectionClosed": True,
                           "exitCode": code,
                           "exitCodeHex": f"0x{code & 0xffffffff:08X}",
                           "closeSeconds": round(time.monotonic() - start, 3), "logTail": trace[-20:]}
                    results.append(row)
                    assert "Show 26 close check: timed out" not in trace, row
                    # The probe has to end while the launcher still shuts down in order. Without the join its
                    # line comes after the exit line, or never.
                    assert trace.count(entered) == trace.count(finished) == 1, row
                    assert trace.index(entered) < trace.index(finished), row
                    if code & 0xffffffff == 0x80000003:
                        # A windowless test copy can stop inside libcef's own shutdown, before the exit line.
                        assert exited not in trace, row
                    else:
                        assert code == 0 and trace.count(exited) == 1, row
                        assert trace.index(finished) < trace.index(exited) == len(trace) - 1, row
                finally:
                    if process.poll() is None:
                        process.kill()
                        process.wait(timeout=scaled(5))
    return {"closes": results}


def show26_shadows(work, exe, env, name):
    """Lighter shadows, spread lighting and the automatic render size, with the fixture's graphics card."""
    plain, shadows = "0.1.11", "0.1.12"
    old, _ = show26_part_feed(plain, b"sizes-only fixture runtime", runnable=True)
    new, _ = show26_part_feed(shadows, b"shadow fixture runtime", runnable=True)
    game = {"game": "show26"}
    dump = work / "shadow-app0"
    write(dump / "eboot.bin", b"synthetic executable")
    write(dump / "sce_sys/param.json", b'{"titleId":"PPSA30630","contentVersion":"01.018.000"}')
    control = work / "shadow-play-mode.txt"
    control.write_text("ready")
    instance = name + "-s26-shadows"
    data = exe.parent / f"{brand.ROOT}-test-{instance}"
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    run = data / "data/games/show26/run"
    fixture = SimpleNamespace(repo=old.repo, sets=dict(old.sets), tampered={})
    evidence = {"sizesOnlyPackage": {}, "shadowPackage": {}, "layout": {}}
    small = "NVIDIA GeForce GTX 1660 Ti|6144"
    # Values the launcher inherited: a package with the option must never see them.
    inherited = {"KYTY_SHADOW_SCALE": "9", "KYTY_SHADOW_SCALE_REASON": "inherited",
                 "KYTY_SPREAD_STADIUM_LIGHTING": "1"}
    row = "document.getElementById('show26-shadows-row')"
    lighting_row = "document.getElementById('show26-spread-lighting-row')"
    auto_line = "document.getElementById('show26-shadows-auto')"
    render_line = "document.getElementById('show26-render-auto')"

    def open_session(port, card):
        session_env = {key: value for key, value in env.items() if key.upper() != "ANYPS5_GPU"}
        session_env.update(inherited, LAUNCHER_FIXTURE_PORT=str(port), LAUNCHER_FIXTURE_SHOW26_PLAY=str(control),
                           LAUNCHER_FIXTURE_GPU=card)
        return session(instance, available_ports()[0], exe, session_env)

    with game_feed(fixture, tag_prefix="") as (port, requests):
        with open_session(port, small) as launcher:
            def channel(phase):
                return launcher.wait_command("get-game-channel", lambda value: value["phase"] == phase, game)

            def download(version):
                expect(launcher.command("check-game-channel", game), True)
                expect(channel("available")["latest"], version)
                expect(launcher.command("download-game-channel", {**game, "version": version}), True)
                channel("ready")

            def play():
                expect(launcher.command("play-show26", {"mode": "online"}), True)
                result = launcher.wait_command("get-show26-play", lambda value: value["phase"] == "idle")
                expect(result["message"], "")
                return (json.loads((run / "play-args.json").read_bytes()),
                        json.loads((run / "play-env.json").read_bytes()))

            def shown(condition):
                deadline = time.monotonic() + scaled(12)
                while not launcher.evaluate(condition):
                    assert time.monotonic() < deadline, (condition, launcher.command("get-show26-render-size"))
                    time.sleep(0.1)

            def open_settings():
                # Leave Settings long enough for its poll to stop, so the next visit starts afresh.
                launcher.evaluate("document.querySelector('#game-list [data-game=show26]').click()")
                time.sleep(0.6)
                open_game_graphics(launcher, "show26")

            def choose_lighting(choice):
                button = f"document.getElementById('show26-spread-lighting-choice-{choice}')"
                launcher.evaluate(f"{button}.click()")
                launcher.wait_command("get-show26-render-size", lambda value: value["spreadLighting"]["value"] == choice)
                shown(f"{button}.getAttribute('aria-checked') === 'true'")

            expect(launcher.command("save-setting", {"key": "playerName", "value": "Fixture_Player"}), True)
            download(plain)
            expect(launcher.command("setup-show26", {"dump": str(dump), "packageVersion": plain})["busy"], True)
            assert launcher.wait_command("get-show26-setup", lambda value: not value["busy"])["succeeded"]
            channel("pending")
            # The first Play after the package reports its sizes sets 1080p for a 6 GB card, as if chosen: the
            # fixture package marks 900p and 720p experimental, and Auto never picks an experimental size.
            args, environment = play()
            expect(args[-2:], ["--render-1080p", "online"])
            # A package without the capability shows no option and gets no value from the launcher.
            expect(environment, {"scale": "9", "reason": "inherited", "spreadLighting": None})
            open_settings()
            # The page shows the automatic size once and acknowledges it at once, so the backend may already
            # have dropped autoSize by the time it is asked: the line on the page is the proof that it was sent.
            shown(f"{render_line}.textContent === 'Set to 1080p for your 6 GB graphics card; change it here. For smoother play, try 720p.' && "
                  f"!{render_line}.hidden && {row}.hidden && {lighting_row}.hidden")
            sizes = launcher.command("get-show26-render-size")
            expect(sizes["value"], "1080p")
            expect(sizes["shadows"]["offered"], False)
            expect(sizes["spreadLighting"], {"offered": False, "value": "off"})
            evidence["sizesOnlyPackage"] = {"autoRender": "1080p", "environment": environment, "optionShown": False}
            open_settings()
            shown(f"{render_line}.hidden")
            assert "autoSize" not in launcher.command("get-show26-render-size")

            fixture.sets.update(new.sets)
            download(shadows)
            expect(launcher.command("update-show26-package", {"version": shadows}), True)
            channel("pending")
            open_settings()
            offered = launcher.wait_command("get-show26-render-size",
                                            lambda value: value["shadows"]["offered"] and not value["shadows"]["auto"]["checking"])
            expect((offered["value"], offered["shadows"]["value"]), ("1080p", "auto"))
            expect(offered["spreadLighting"], {"offered": True, "value": "off"})
            expect({key: offered["shadows"]["auto"][key] for key in ("on", "detected", "name", "mib")},
                   {"on": True, "detected": True, "name": "NVIDIA GeForce GTX 1660 Ti", "mib": 6144})
            shown(f"!{row}.hidden && !{lighting_row}.hidden && {auto_line}.textContent === 'Auto: On (GTX 1660 Ti, 6 GB)'")
            results = {}
            for choice, expected in (("auto", {"scale": "2", "reason": "launcher auto: NVIDIA GeForce GTX 1660 Ti, 6144 MB"}),
                                     ("off", {"scale": "0", "reason": "launcher setting: off"}),
                                     ("on", {"scale": "2", "reason": "launcher setting: on"})):
                if choice != "auto":
                    open_settings()
                    shown(f"!{row}.hidden")
                    launcher.evaluate(f"document.getElementById('show26-shadows-choice-{choice}').click()")
                    launcher.wait_command("get-show26-render-size", lambda value: value["shadows"]["value"] == choice)
                    shown(f"document.getElementById('show26-shadows-choice-{choice}').getAttribute('aria-checked') === 'true'"
                          f" && {auto_line}.hidden")
                    choose_lighting("on" if choice == "off" else "off")
                args, environment = play()
                expect(environment, {**expected, "spreadLighting": "1" if choice == "off" else "0"})
                assert args[-2:] == ["--render-1080p", "online"], args
                results[choice] = environment

            # The panel at the launcher's minimum window size, in every language.
            launcher.evaluate("document.getElementById('show26-shadows-choice-auto').click()")
            launcher.wait_command("get-show26-render-size", lambda value: value["shadows"]["value"] == "auto")
            choose_lighting("on")
            # One query without an answer: the options this same package has already named stay.
            capability_trace = control.with_suffix(".capabilities")
            asked = capability_trace.read_text(encoding="utf-8").splitlines().count(shadows)
            control.write_text("probe-error", encoding="ascii")
            open_settings()
            deadline = time.monotonic() + scaled(30)
            while capability_trace.read_text(encoding="utf-8").splitlines().count(shadows) <= asked:
                assert time.monotonic() < deadline, "the package was not asked again"
                time.sleep(0.1)
            launcher.wait_command("get-show26-render-size", lambda value: value["phase"] == "")
            kept = launcher.command("get-show26-render-size")
            expect((control.read_text(encoding="ascii"), kept["spreadLighting"], kept["shadows"]["offered"]),
                   ("ready", {"offered": True, "value": "on"}, True))
            shown(f"!{row}.hidden && !{lighting_row}.hidden")
            invalid = launcher.command("set-show26-spread-lighting", {"value": "auto"})
            expect(invalid["accepted"], False)
            expect(invalid["spreadLighting"]["value"], "on")
            bundle = launcher.command("save-support-logs", {"game": "show26", "settings": True})
            assert bundle["success"], bundle
            with ZipFile(Path(bundle["path"])) as archive:
                readme = archive.read("README.txt").decode("utf-8")
            assert "Shorter pause before pitches: on\n" in readme, readme
            log = (data / "data/logs/show-pc.log").read_text(encoding="utf-8", errors="replace")
            lines = [line.strip() for line in log.splitlines()]
            expect([line for line in lines if line.startswith("Show 26 spread lighting: ")],
                   ["Show 26 spread lighting: off", "Show 26 spread lighting: on",
                    "Show 26 spread lighting: off"])
            expect([line for line in lines if line.startswith("Show 26 spread lighting setting: ")],
                   ["Show 26 spread lighting setting: on", "Show 26 spread lighting setting: off",
                    "Show 26 spread lighting setting: on"])
            launcher.call("Emulation.setDeviceMetricsOverride", width=960, height=600, deviceScaleFactor=1, mobile=False)
            for language in ("en", "fr", "es", "ru"):
                launcher.evaluate(f"window.LauncherI18n.setLanguage('{language}'); "
                                  "window.LauncherI18n.applyStaticTranslations()")
                time.sleep(0.6)
                launcher.evaluate(f"{row}.scrollIntoView({{block: 'center'}})")
                measured = launcher.evaluate("""(() => {
                    const row = document.getElementById('show26-shadows-row');
                    const panel = row.closest('.panel');
                    const box = element => element.getBoundingClientRect();
                    const buttons = [...row.querySelectorAll('.toggle-btn')];
                    return {
                        row: box(row).right, panel: box(panel).right, left: box(row).left, panelLeft: box(panel).left,
                        group: box(document.getElementById('show26-shadows')).right,
                        fits: buttons.every(button => button.scrollWidth <= button.clientWidth + 1 &&
                            button.scrollHeight <= button.clientHeight + 1),
                        lines: ['show26-shadows-label', 'show26-shadows-help', 'show26-shadows-auto'].map(id => {
                            const element = document.getElementById(id);
                            return {right: box(element).right, text: element.textContent,
                                    overflow: element.scrollWidth > element.clientWidth + 1};
                        }),
                        width: window.innerWidth,
                    };
                })()""")
                assert measured["width"] == 960, measured
                assert measured["fits"], measured
                assert measured["group"] <= measured["panel"] + 0.5 and measured["row"] <= measured["panel"] + 0.5, measured
                assert all(not line["overflow"] and line["right"] <= measured["panel"] + 0.5 and line["text"]
                           for line in measured["lines"]), measured
                evidence["layout"][language] = measured["lines"][2]["text"]
            launcher.call("Emulation.clearDeviceMetricsOverride")
            evidence["shadowPackage"]["smallCard"] = results

        # A large card and no card: Auto turns the option off; the saved render size stays as it was.
        for card, expected, line in (("NVIDIA GeForce RTX 4070|12282",
                                      {"scale": "0", "reason": "launcher auto: NVIDIA GeForce RTX 4070, 12282 MB"},
                                      "Auto: Off (RTX 4070, 12 GB)"),
                                     ("fail", {"scale": "0", "reason": "launcher auto: graphics card not detected "
                                                                      "(fixture: no graphics card)"},
                                      "Auto: Off (graphics card not detected)")):
            with open_session(port, card) as launcher:
                # A fresh launcher draws its game list a moment after the page loads: wait for the tile.
                tile = "document.querySelector('#game-list [data-game=show26]')"
                deadline = time.monotonic() + scaled(12)
                while not launcher.evaluate(f"!!{tile}"):
                    assert time.monotonic() < deadline, "no MLB The Show 26 tile in the game list"
                    time.sleep(0.1)
                launcher.evaluate(f"{tile}.click()")
                time.sleep(0.6)
                open_game_graphics(launcher, "show26")
                state = launcher.wait_command("get-show26-render-size",
                                              lambda value: value["shadows"]["offered"] and not value["shadows"]["auto"]["checking"])
                expect((state["value"], state["shadows"]["value"], "autoSize" in state), ("1080p", "auto", False))
                expect(state["spreadLighting"], {"offered": True, "value": "on"})
                deadline = time.monotonic() + scaled(12)
                while launcher.evaluate(f"{auto_line}.textContent") != line:
                    assert time.monotonic() < deadline, launcher.evaluate(f"{auto_line}.textContent")
                    time.sleep(0.1)
                expect(launcher.command("play-show26", {"mode": "online"}), True)
                result = launcher.wait_command("get-show26-play", lambda value: value["phase"] == "idle")
                expect(result["message"], "")
                environment = json.loads((run / "play-env.json").read_bytes())
                expect(environment, {**expected, "spreadLighting": "1"})
                expect(json.loads((run / "play-args.json").read_bytes())[-2:], ["--render-1080p", "online"])
                evidence["shadowPackage"]["largeCard" if card != "fail" else "noCard"] = environment
    return evidence


KOREAN_TOOL = b"""import json, pathlib, sys, time
archive, game, pack = map(pathlib.Path, sys.argv[1:])
assert (game / 'eboot.bin').is_file() and not pack.exists() and pack.parent.is_dir(), sys.argv
wish = archive.with_suffix('.txt')
if wish.is_file():
    message, _, reason = wish.read_text().partition('|')
    sys.stderr.write('Korean translation import failed: ' + message + '\\n' + (f'[korean26] reason={reason}\\n' if reason else ''))
    raise SystemExit(1)
for percent in range(0, 101, 10):
    print(f'Building the Korean translation: {percent}%')
    time.sleep(0.15)
target = pack / 'PS5/UI/FRONTEND/FRONTEND.LANG_EN'
target.parent.mkdir(parents=True)
target.write_text('translated')
(pack / 'pack.json').write_text(json.dumps({'name': 'Korean', 'version': '066', 'game': 'show26', 'files': [
    {'path': 'PS5/UI/FRONTEND/FRONTEND.LANG_EN', 'source': 'PS5/UI/FRONTEND/FRONTEND.LANG_EN'}]}))
"""


def show26_korean_zip(work, exe, env, name):
    """The Korean community's ZIP through Add mod: the package's tool makes the pack, with progress, errors and a refusal
    from a package that has no tool. A stand-in tool and a synthetic manifest; the real ones are tested by hand."""
    # A Korean player's folders: spaces and square brackets everywhere.
    root = work / "MLB THE SHOW [KR 066]"
    dump = root / "Show 26 [app0]"
    write(dump / "eboot.bin", b"synthetic executable")
    write(dump / "sce_sys/param.json", b'{"titleId":"PPSA30630","contentVersion":"01.018.000"}')
    write(dump / "PS5/UI/FRONTEND/FRONTEND.LANG_EN", b"original text")
    before = tree_digest(dump)
    manifest = b'{"schema":"mlb26-fixture/v1","title_id":"PPSA30630"}'

    def archive(leaf, contents):
        path = root / leaf
        with ZipFile(path, "w") as target:
            target.writestr("KR_066_FINAL/apply.bat", "exit 1")
            target.writestr("KR_066_FINAL/manifest.json", contents)
        return path

    good, other = archive("MLB26_KR_066 [final] 1.zip", manifest), archive("MLB26_KR_067 [new].zip", manifest.replace(b"v1", b"v2"))
    game = {"game": "show26"}
    evidence = {}
    for version, tools in (("0.1.9", None), ("0.1.10", {"tools/korean26.py": KOREAN_TOOL})):
        feed, _ = show26_part_feed(version, b"korean fixture runtime", runnable=True, tools=tools)
        instance = f"{name}-s26-ko{len(evidence)}"
        data = exe.parent / f"{brand.ROOT}-test-{instance}"
        shutil.copytree(CEF, data / "data/cef/release")
        shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
        mods = data / "data/games/show26/data/mods"
        with game_feed(feed, tag_prefix="") as (port, _), session(
                instance, available_ports()[0], exe,
                dict(env, LAUNCHER_FIXTURE_PORT=str(port),
                     LAUNCHER_FIXTURE_KOREAN_MANIFEST=hashlib.sha256(manifest).hexdigest())) as launcher:
            expect(launcher.command("check-game-channel", game), True)
            launcher.wait_command("get-game-channel", lambda value: value["phase"] == "available", game)
            expect(launcher.command("download-game-channel", {**game, "version": version}), True)
            launcher.wait_command("get-game-channel", lambda value: value["phase"] == "ready", game)
            expect(launcher.command("setup-show26", {"dump": str(dump), "packageVersion": version})["busy"], True)
            assert launcher.wait_command("get-show26-setup", lambda value: not value["busy"])["succeeded"]

            def add(path):
                expect(launcher.command("import-mod", {**game, "kind": "zip", "path": str(path)})["success"], True)
                percents = set()

                def finished(job):
                    percents.add(job.get("koreanPercent"))
                    return not job["active"]

                return launcher.wait_command("get-mod-import", finished, game), percents

            if not tools:
                expect(add(good)[0]["errorCode"], "koreanNeedsPackage")
                evidence["without the tool"] = "koreanNeedsPackage"
                continue
            expect(add(other)[0]["errorCode"], "koreanVersion")
            wish = good.with_suffix(".txt")
            for message, code, values in (
                ("your game file PS5/UI/LIVE.TEX is not the original one, so the translation cannot be applied to it",
                 "koreanGameFile", {"file": "PS5/UI/LIVE.TEX"}),
                ("not enough free space: about 2.6 GB is needed", "koreanSpace", {"size": "2.6 GB"}),
                ("a later sentence|zip-damaged", "koreanZip", {}),
            ):
                wish.write_text(message)
                job, _ = add(good)
                expect((job["errorCode"], job.get("errorValues")), (code, values))
                expect(launcher.command("get-mods", game)["mods"], [])
            wish.unlink()
            # A half import from a launcher that was closed: gone as soon as the page lists the mods.
            write(mods / ".staging-0a1b2c3d/korean-translation-066/PS5/A.TXT", b"half")
            expect(launcher.command("get-mods", game)["mods"], [])
            assert not (mods / ".staging-0a1b2c3d").exists(), list(mods.iterdir())
            job, percents = add(good)
            expect((job["name"], job.get("errorCode")), ("korean-translation-066", None))
            assert len(percents - {None, 0}) >= 3, percents
            listed = launcher.command("get-mods", game)["mods"]
            expect([(mod["name"], mod["enabled"], mod["files"]) for mod in listed], [("korean-translation-066", True, 2)])
            again = add(good)[0]
            expect((again["errorCode"], again["errorValues"]), ("koreanInstalled", {"name": "korean-translation-066"}))
            # The same pack made by hand under another folder name is recognised, not installed twice.
            (mods / "korean-translation-066").rename(mods / "korean-066")
            pack = json.loads((mods / "korean-066/pack.json").read_text())
            (mods / "korean-066/pack.json").write_text(json.dumps({**pack, "author": "Korean PS5 community",
                                                                   "name": "Korean PS5 community translation (066)"}))
            again = add(good)[0]
            expect((again["errorCode"], again["errorValues"]), ("koreanInstalled", {"name": "korean-066"}))
            expect([mod["name"] for mod in launcher.command("get-mods", game)["mods"]], ["korean-066"])
            assert not list(mods.glob(".staging-*")), list(mods.iterdir())
            evidence["with the tool"] = {"percent": sorted(value for value in percents if value is not None), "mods": listed}
    expect(tree_digest(dump), before)
    return evidence


@contextlib.contextmanager
def held_open(path):
    """As another program that lets nobody else read this file."""
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.CreateFileW.restype = wintypes.HANDLE
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    handle = kernel.CreateFileW(str(path), 0x80000000, 0, None, 3, 0, None)
    assert handle != wintypes.HANDLE(-1).value, (path, ctypes.get_last_error())
    try:
        yield
    finally:
        kernel.CloseHandle(handle)


def show26_tokens(work, exe, env, name):
    """Road to the Show tokens in Settings, on the page of a running launcher: the list, a change, Undo, an open game, a cut
    between the two renames, an update and a clean-up. Made-up careers (show26_careers_tests.cpp) and a stand-in package."""
    import zlib

    form = json.loads((ROOT / "src/tests/fixtures/show26_careers/cases.json").read_text(encoding="utf-8"))["format"]
    cases = work / "career-cases"
    subprocess.run([RELEASE / "show-pc-tests.exe", "--career-cases", cases], check=True, creationflags=subprocess.CREATE_NO_WINDOW)
    first, second = "0.1.9", "0.1.11"
    # The stand-in package, which also says that it brings missing saves back by itself.
    script = (ROOT / "src/tests/fixtures/show26_managed_play.py").read_bytes()
    keeper = script.replace(b'["mod-overlay-v1"]', b'["mod-overlay-v1", "save-keeper-v1"]')
    assert keeper != script
    feeds = {version: show26_part_feed(version, version.encode(), runnable=True, tools={"tools/play26.py": keeper})[0]
             for version in (first, second)}
    root = work / "tokens"
    dump, control = root / "app0", root / "play.txt"
    write(dump / "eboot.bin", b"synthetic executable")
    write(dump / "sce_sys/param.json", b'{"titleId":"PPSA30630","contentVersion":"01.018.000"}')
    control.write_text("ready")
    instance = f"{name}-s26-tokens"
    data = exe.parent / f"{brand.ROOT}-test-{instance}"
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    write(data / "user/properties.json", b'{"launcher-auto-shortcuts":"false","launcher-last-game":"show26"}\n')
    install = data / "data/games/show26"
    run, saves = install / "run", install / "run/_sd/savedata"
    mine, broken = "CARR00000000000000AB", "CARR00000000000000CD"
    game = {"game": "show26"}
    evening = datetime(2026, 12, 26, 20, 2).timestamp()

    def put(slot, case, title, at):
        folder = saves / slot
        for _ in range(100):  # the launcher may just be reading it
            shutil.rmtree(folder, ignore_errors=True)
            if not folder.exists():
                break
            time.sleep(0.05)
        shutil.copytree(cases / case, folder)
        (folder / "TITLE").write_bytes(title.encode() + b"\0")
        for path in (*folder.iterdir(), folder):
            os.utime(path, (at, at))

    def cut_off(count, step):
        """A change that ends hard at this step."""
        ended = subprocess.run([RELEASE / "show-pc-tests.exe", "--career", "made-up", run, work / "cut-store", mine, str(count), step],
                               creationflags=subprocess.CREATE_NO_WINDOW, stdout=subprocess.DEVNULL)
        expect(ended.returncode, 111)

    def tokens(folder=None):
        packed = ((folder or saves / mine) / "SAVE_000").read_bytes()
        expect(((folder or saves / mine) / "META").read_bytes(), hashlib.sha256(packed).digest())
        return struct.unpack_from("<H", zlib.decompress(packed), form["tokens_at"])[0]

    fixture = SimpleNamespace(repo=feeds[first].repo, sets=dict(feeds[first].sets), tampered={})
    evidence, logs = {}, []
    with game_feed(fixture, tag_prefix="") as (port, _):
        settings = dict(env, LAUNCHER_FIXTURE_PORT=str(port), LAUNCHER_FIXTURE_SHOW26_PLAY=str(control),
                        LAUNCHER_FIXTURE_SHOW26_CAREERS=f"{form['size']} {form['players']} {form['layout']}")

        @contextlib.contextmanager
        def opened():
            with session(instance, available_ports()[0], exe, settings) as launcher:
                def shown(condition):
                    deadline = time.monotonic() + scaled(20)
                    while not launcher.evaluate(condition):
                        assert time.monotonic() < deadline, (condition, launcher.command("get-show26-careers"),
                                                             launcher.evaluate("document.getElementById('show26-tokens-row').textContent"))
                        time.sleep(0.1)

                def picture(label, element="show26-tokens-row"):
                    if not SCREENSHOTS:
                        return
                    launcher.evaluate(f"document.getElementById('{element}').scrollIntoView({{block:'center'}})")
                    launcher.evaluate("document.querySelectorAll('.toast').forEach(toast => toast.remove())")
                    time.sleep(0.5)
                    SCREENSHOTS.mkdir(parents=True, exist_ok=True)
                    launcher.screenshot(SCREENSHOTS / f"tokens-{label}.png")

                def click(element):
                    # Test and click in the same browser task, before a refresh can replace the button.
                    shown(f"""(() => {{
                        const button = document.getElementById({json.dumps(element)});
                        if (!button || button.disabled || button.closest('[hidden], [inert]')) return false;
                        button.click();
                        return true;
                    }})()""")

                def result(text):
                    shown(f"document.getElementById('show26-tokens-result').textContent === {json.dumps(text)}")

                def lines(expected):
                    shown("JSON.stringify([...document.querySelectorAll('#show26-tokens-list .career-line > span')]"
                          f".map(line => line.textContent)) === {json.dumps(json.dumps(expected, ensure_ascii=False, separators=(',', ':')))}")

                yield launcher, SimpleNamespace(shown=shown, picture=picture, click=click, result=result, lines=lines)
            # Each start begins a new log.
            logs.append((data / "data/logs/show-pc.log").read_text(encoding="utf-8", errors="replace"))

        def download(launcher, version):
            expect(launcher.command("check-game-channel", game), True)
            launcher.wait_command("get-game-channel", lambda value: value["phase"] == "available", game)
            expect(launcher.command("download-game-channel", {**game, "version": version}), True)
            launcher.wait_command("get-game-channel", lambda value: value["phase"] == "ready", game)

        def play(launcher):
            expect(launcher.command("play-show26", {"mode": "online"}), True)
            expect(launcher.wait_command("get-show26-play", lambda value: value["phase"] == "idle")["message"], "")

        def careers(launcher):
            launcher.wait_command("get-show26-careers", lambda value: value["offered"] and not value["reading"])
            launcher.command("get-show26-careers", {"refresh": True})
            return launcher.wait_command("get-show26-careers", lambda value: value["read"] and not value["reading"])["careers"]

        with opened() as (launcher, on):
            expect(launcher.command("save-setting", {"key": "playerName", "value": "Fixture_Player"}), True)
            download(launcher, first)
            expect(launcher.command("setup-show26", {"dump": str(dump), "packageVersion": first})["busy"], True)
            assert launcher.wait_command("get-show26-setup", lambda value: not value["busy"])["succeeded"]
            play(launcher)
            launcher.evaluate("location.reload()")
            time.sleep(1)
            open_game_graphics(launcher, "show26")
            on.shown("document.getElementById('show26-tokens-list').textContent === 'Start a career in the game first.'")
            on.picture("none-en")

        for language, date, words in (
            ("en", "26 December, 20:02", ("Saved: 25,000 tokens.", "Your career from 26 December, 20:02 is back.",
                                          "This career can't be read. Nothing was changed.", "Enter a whole number from 0 to 25,000.",
                                          "Go back to your career from 26 December, 20:02? Games played since then are lost.",
                                          "Close MLB The Show 26 first, then try again.", "has a save that is missing now")),
            ("es", "26 de diciembre, 20:02", ("Guardado: 25,000 tokens.", "Tu carrera del 26 de diciembre, 20:02 está de vuelta.",
                                              "No se puede leer esta carrera. No se cambió nada.", "Escribe un número entero de 0 a 25,000.",
                                              "¿Quieres volver a tu carrera del 26 de diciembre, 20:02? Se pierden los partidos jugados desde entonces.",
                                              "Primero cierra MLB The Show 26 y vuelve a intentarlo.", "tiene una partida que ahora falta"))):
            saved, back, damaged, number, question, playing, missing = words
            shutil.rmtree(install / "run.tokens-undo", ignore_errors=True)
            put(mine, "good", "Joe Random, Catcher, Spring Game 2", evening)
            put(broken, "meta-wrong", "Sam Sample, Pitcher, Double-A", evening - 86400)
            other = "25" + date[2:]
            before = tokens()
            with opened() as (launcher, on):
                expect(launcher.command("save-setting", {"key": "language", "value": language}), True)
                launcher.evaluate("location.reload()")
                time.sleep(1)
                open_game_graphics(launcher, "show26")
                on.lines([f"Joe Random, Catcher, Spring Game 2 · {date} · 300 tokens", f"Sam Sample, Pitcher, Double-A · {other}"])
                on.picture(f"list-{language}")
                on.click("show26-career-0-set")
                on.shown("!document.getElementById('tokens-dialog').hidden && document.getElementById('tokens-number').value === '25,000'")
                on.picture(f"window-{language}")
                launcher.evaluate("document.getElementById('tokens-number').value = '30000'")
                on.click("tokens-save")
                on.shown(f"document.getElementById('tokens-error').textContent === {json.dumps(number)}")
                on.picture(f"window-number-{language}")
                launcher.evaluate("document.getElementById('tokens-number').value = '25000'")
                on.click("tokens-save")
                on.result(saved)
                on.lines([f"Joe Random, Catcher, Spring Game 2 · {date} · 25,000 tokens", f"Sam Sample, Pitcher, Double-A · {other}"])
                expect((before, tokens(), (saves / mine).stat().st_mtime), (300, 25000, evening))
                expect(sorted(path.name for path in install.glob("run.tokens*")), ["run.tokens-undo"])
                on.picture(f"saved-{language}")
                # Another program holds both copies: no Undo at the moment, and that is said.
                kept = next((install / "run.tokens-undo" / mine).iterdir())
                again = "window.dispatchEvent(new Event('focus'))"
                with held_open(kept / "before/SAVE_000"), held_open(kept / "old/SAVE_000"):
                    launcher.evaluate(again)
                    on.shown("!document.getElementById('show26-career-0-undo') && document.getElementById('show26-tokens-list')"
                             ".textContent.includes(window.LauncherI18n.t('show26Tokens.held'))")
                    on.picture(f"held-{language}")
                launcher.evaluate(again)
                on.shown("!!document.getElementById('show26-career-0-undo')")
                on.click("show26-career-1-set")
                on.result(damaged)
                on.picture(f"error-{language}")
                on.click("show26-career-0-undo")
                on.shown("document.getElementById('message-box').classList.contains('visible') && "
                         f"document.getElementById('message-box-content').textContent === [{json.dumps(question)}, "
                         "window.LauncherI18n.t('show26Tokens.aside')].filter(Boolean).join('\\n')")
                on.picture(f"undo-question-{language}")
                launcher.evaluate("document.querySelector('#message-box .mb-buttons button').click()")
                on.result(back)
                expect(tokens(), 300)
                on.shown("!document.getElementById('show26-career-0-undo')")
                on.picture(f"undone-{language}")
                # The game is open: the page says so, nothing is started, and nothing is read meanwhile.
                control.write_text("hold")
                expect(launcher.command("play-show26", {"mode": "offline"}), True)
                launcher.wait_command("get-show26-play", lambda value: value["phase"] == "playing")
                launcher.wait_command("get-show26-careers", lambda value: value["playing"], {"refresh": True})
                expect(launcher.command("set-show26-tokens", {"id": mine, "tokens": "5", "state": "x"}), False)
                on.click("show26-career-0-set")
                on.click("tokens-save")
                on.result(playing)
                on.picture(f"playing-{language}")
                control.write_text("ready")
                launcher.wait_command("get-show26-play", lambda value: value["phase"] == "idle")
                expect(tokens(), 300)
            # A power cut between the two renames: the launcher moves nothing by itself, says so, and Play isn't blocked.
            cut_off(4321, "old-out")
            assert not (saves / mine).exists()
            with opened() as (launcher, on):
                notice = ("[window.LauncherI18n.t('show26Tokens.notice'), window.LauncherI18n.t('show26Tokens.noticeUndo', "
                          f"{{date: {json.dumps(date)}}})].join(' ')")
                on.shown("!document.getElementById('show26-tokens-notice').hidden && "
                         f"document.getElementById('show26-tokens-notice-text').textContent === {notice}")
                on.picture(f"notice-{language}", "show26-tokens-notice")
                assert not (saves / mine).exists()
                open_game_graphics(launcher, "show26")
                on.lines([f"Joe Random, Catcher, Spring Game 2 · {date} · {missing}", f"Sam Sample, Pitcher, Double-A · {other}"])
                on.picture(f"missing-{language}")
                play(launcher)
                # The game has put an older version there meanwhile.
                put(mine, "good-0-tokens", "Joe Random, Catcher, Spring Game 1", evening - 2 * 86400)
                expect(careers(launcher)[1]["notice"], True)
                launcher.evaluate("location.reload()")
                time.sleep(1)
                open_game_graphics(launcher, "show26")
                on.shown("document.getElementById('show26-tokens-list').textContent.endsWith(" + notice + ")")
                on.picture(f"older-{language}")
                expect(tokens(), 0)
                on.click("show26-career-1-undo")  # the older one comes after the other career
                on.shown("document.getElementById('message-box').classList.contains('visible')")
                on.picture(f"undo-interrupted-{language}")
                launcher.evaluate("document.querySelector('#message-box .mb-buttons button').click()")
                on.result(back)
                expect((tokens(), (saves / mine).stat().st_mtime), (300, evening))
                on.shown("document.getElementById('show26-tokens-notice').hidden")
            # Cut after both: it has worked, and Play writes that down before the career changes.
            cut_off(4321, "new-in")
            newest = max((install / "run.tokens-undo" / mine).iterdir())
            assert not (newest / "done").exists()
            with opened() as (launcher, on):
                play(launcher)
                assert (newest / "done").exists()
                put(mine, "good-same-career-later", "Joe Random, Catcher, Spring Game 9", evening + 86400)
                expect([(entry.get("undo"), entry.get("notice")) for entry in careers(launcher)], [(int(evening), None), (None, None)])
            evidence[language] = {"set": 25000, "cutIsSaid": True, "undone": 300}

        # An update and a clean-up leave the careers from before alone, and Undo still works.
        with opened() as (launcher, on):
            put(mine, "good", "Joe Random, Catcher, Spring Game 2", evening)
            listed = careers(launcher)
            expect([entry.get("tokens") for entry in listed], [300, None])
            expect(launcher.command("set-show26-tokens", {"id": mine, "tokens": "778"}), False)  # without what the page has shown
            expect(launcher.command("set-show26-tokens", {"id": mine, "tokens": "777", "state": listed[0]["state"]}), True)
            expect(launcher.wait_command("get-show26-careers", lambda value: not value["busy"])["result"], "")
            expect(tokens(), 777)
            fixture.sets.update(feeds[second].sets)
            download(launcher, second)
            expect(launcher.command("update-show26-package", {"version": second}), True)
            launcher.wait_command("get-game-channel", lambda value: value["phase"] == "pending", game)
            play(launcher)
            cleaned = launcher.wait_command("get-game-channel", lambda value: value["phase"] == "up-to-date" and not value["busy"], game)
            expect((cleaned["installed"], cleaned["canClean"]), (second, True))
            launcher.command("cleanup-show26")
            launcher.wait_command("get-show26", lambda value: not value["busy"])
            expect(tokens(), 777)
            listed = careers(launcher)
            expect([(entry.get("tokens"), entry.get("undo")) for entry in listed], [(777, int(evening)), (None, None)])
            shown = {key: listed[0][key] for key in ("id", "copy", "state")}
            # Without what the page has shown, or for something else than that, nothing happens.
            expect(launcher.command("undo-show26-tokens", {"id": mine}), False)
            expect(launcher.command("undo-show26-tokens", {**shown, "state": "0" * 64}), True)
            expect(launcher.wait_command("get-show26-careers", lambda value: not value["busy"])["result"], "failed")
            expect(tokens(), 777)
            expect(launcher.command("undo-show26-tokens", shown), True)
            expect(launcher.wait_command("get-show26-careers", lambda value: not value["busy"])["result"], "")
            expect(tokens(), 300)
            evidence["afterUpdateAndCleanUp"] = 300

            # The answers that the page tests (show26_tokens.test.js) work with come from here.
            def click(command, **what):
                shown = next(entry for entry in careers(launcher) if entry["id"] == mine)
                expect(launcher.command(command, {"id": mine, "state": shown["state"], "copy": "1", **what}), True)
                return launcher.wait_command("get-show26-careers", lambda value: not value["busy"])["result"]

            def answer(name, refreshed=True):
                if refreshed:
                    careers(launcher)
                reply = launcher.command("get-show26-careers")
                reply["careers"] = [{**entry, **{key: entry[key] - int(evening) for key in ("saved", "undo") if key in entry}}
                                    for entry in reply["careers"] if entry["id"] == mine]
                replies[name] = reply

            replies = {}
            shutil.rmtree(install / "run.tokens-undo")
            put(mine, "good", "Joe Random, Catcher, Spring Game 2", evening)
            expect(click("set-show26-tokens", tokens="900"), "")
            answer("finished")
            shutil.rmtree(saves / mine)
            answer("missing")
            launcher.command("save-setting", {"key": "language", "value": "en"})
            launcher.evaluate("location.reload()")
            time.sleep(1)
            open_game_graphics(launcher, "show26")
            on.shown("!!document.getElementById('show26-career-1-undo') || !!document.getElementById('show26-career-0-undo')")
            on.picture("gone-en")
            launcher.command("save-setting", {"key": "language", "value": "es"})
            launcher.evaluate("location.reload()")
            time.sleep(1)
            open_game_graphics(launcher, "show26")
            on.shown("!!document.getElementById('show26-career-1-undo') || !!document.getElementById('show26-career-0-undo')")
            on.picture("gone-es")
            put(mine, "good-other-career-same-name", "Joe Random, Catcher, Spring Game 2", evening)
            answer("another")
            expect(click("undo-show26-tokens"), "another")
            put(mine, "good-same-career-later", "Joe Random, Catcher, Spring Game 9", evening + 86400)
            answer("later")
            # A program in the game's folder: nothing can be read, and what was offered before is not offered any more.
            shutil.copy2(RELEASE / "show-pc-tests.exe", run / "in-the-way.exe")
            other = subprocess.Popen([run / "in-the-way.exe", "--career", "made-up", "x", "x", "x", "wait"], creationflags=subprocess.CREATE_NO_WINDOW)
            try:
                launcher.command("get-show26-careers", {"refresh": True})
                launcher.wait_command("get-show26-careers", lambda value: value["playing"] and not value["reading"])
                answer("unread", refreshed=False)
            finally:
                other.kill()
                other.wait()
            for attempt in range(50):
                try:
                    (run / "in-the-way.exe").unlink()
                    break
                except OSError:
                    time.sleep(0.1)
            # "Put it back" was cut off: a click only tidies that up. The career it was for isn't there any more.
            shown = next(entry for entry in careers(launcher) if entry["id"] == mine)
            play(launcher)  # a copy of the progress has this career
            names = [f"_sd/savedata/{mine}/{name}" for name in ("TITLE", "META", "SAVE_000")]
            (install / "run.progress/new").mkdir(parents=True)
            (install / "run.progress/old").mkdir()
            listed = "".join(name + "\n" for name in names).encode()
            write(install / "run.progress/list", listed)  # its end is missing: it can't be tidied up yet, and that isn't claimed
            request = {"id": mine, "tokens": "5", "state": shown["state"]}
            expect(launcher.command("set-show26-tokens", request), True)
            expect(launcher.wait_command("get-show26-careers", lambda value: not value["busy"])["result"], "error")
            write(install / "run.progress/list", listed + b"*3\n")
            count = len(list((install / "run.tokens-undo" / mine).iterdir()))
            expect(launcher.command("set-show26-tokens", request), True)
            expect(launcher.wait_command("get-show26-careers", lambda value: not value["busy"])["result"], "put-back")
            expect(len(list((install / "run.tokens-undo" / mine).iterdir())), count)
            assert not (install / "run.progress").exists()
            recorded = ROOT / "src/tests/fixtures/show26_careers/replies.json"
            text = json.dumps(replies, indent=1, ensure_ascii=False) + "\n"
            if os.environ.get("RECORD_CAREER_REPLIES"):
                recorded.write_text(text, encoding="utf-8", newline="\n")
            expect(json.loads(recorded.read_text(encoding="utf-8")), replies)
        log = "\n".join(logs)
        expect([log.count("Show 26 careers: " + text) for text in ("set tokens, done", "undo, done", "undo, failed", "undo, another")], [4, 5, 1, 1])
        for private in ("Joe Random", "Sam Sample", "MADE", "TESTER"):
            assert private not in log, private
    return evidence


def show26_mods(work, exe, env, name):
    """Show 26 mods: the capability gate, BBMODS1 in data/mods with BB_MODS_MANIFEST, and its removal."""
    version = "0.1.9"
    feed, _ = show26_part_feed(version, b"mods fixture runtime", runnable=True)
    game = {"game": "show26"}
    dump = work / "mods-app0"
    write(dump / "eboot.bin", b"synthetic executable")
    write(dump / "sce_sys/param.json", b'{"titleId":"PPSA30630","contentVersion":"01.018.000"}')
    write(dump / "PS5/UI/FRONTEND/FRONTEND.LANG_EN", b"synthetic translated text")
    control = work / "mods-play-mode.txt"
    control.write_text("ready")
    instance = name + "-s26-mods"
    data = exe.parent / f"{brand.ROOT}-test-{instance}"
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    install = data / "data/games/show26"
    run, mods = install / "run", install / "data/mods"
    echo = run / "play-mods.json"
    redirect = "R\tPS5/UI/FRONTEND/FRONTEND.LANG_EN\tPS5/UI/FRONTEND/FRONTEND.LANG_EN\n"
    evidence = {}
    with game_feed(feed, tag_prefix="") as (port, requests), session(
            instance, available_ports()[0], exe,
            dict(env, LAUNCHER_FIXTURE_PORT=str(port), LAUNCHER_FIXTURE_SHOW26_PLAY=str(control))) as launcher:
        def channel(phase):
            return launcher.wait_command("get-game-channel", lambda value: value["phase"] == phase, game)

        def play(mode="offline"):
            expect(launcher.command("play-show26", {"mode": mode}), True)
            result = launcher.wait_command("get-show26-play", lambda value: value["phase"] == "idle")
            expect(result["message"], "")
            expect(result.get("result", ""), "")
            return result

        def mods_env():
            return json.loads(echo.read_bytes())["manifest"]

        def shown(condition, detail=""):
            deadline = time.monotonic() + scaled(12)
            while not launcher.evaluate(condition):
                assert time.monotonic() < deadline, (condition, detail, mods_env())
                time.sleep(0.1)

        expect(launcher.command("save-setting", {"key": "playerName", "value": "Fixture_Player"}), True)
        expect(launcher.command("check-game-channel", game), True)
        expect(channel("available")["latest"], version)
        expect(launcher.command("download-game-channel", {**game, "version": version}), True)
        channel("ready")
        expect(launcher.command("setup-show26", {"dump": str(dump), "packageVersion": version})["busy"], True)
        assert launcher.wait_command("get-show26-setup", lambda value: not value["busy"])["succeeded"]

        # The package lists mod-overlay-v1: the Mods button appears on the tile.
        shown("!document.getElementById('mods').hidden", "mods button")
        # No enabled pack: Play leaves BB_MODS_MANIFEST unset and writes no manifest.
        play()
        expect(mods_env(), None)
        assert not list(mods.glob(".overlay-*")), list(mods.glob(".overlay-*"))

        write(mods / "Redirect/pack.json", json.dumps({
            "game": "show26",
            "redirects": [{"path": "PS5/UI/FRONTEND/FRONTEND.LANG_EN",
                           "source": "PS5/UI/FRONTEND/FRONTEND.LANG_EN"}]}).encode("utf-8"))
        listed = launcher.command("get-mods", game)
        expect(listed["supported"], True)
        expect([(mod["name"], mod["enabled"]) for mod in listed["mods"]], [("Redirect", True)])

        echo.unlink()
        control.write_text("hold")
        expect(launcher.command("play-show26", {"mode": "online"}), True)
        launcher.wait_command("get-show26-play", lambda value:
                              value["phase"] in ("playing", "confirming") and echo.is_file())
        manifest = mods_env()
        assert manifest, "The modded Play did not receive BB_MODS_MANIFEST"
        path = Path(manifest)
        expect((path.parent, path.name.startswith(".overlay-")), (mods, True))
        expect(path.read_text(encoding="utf-8"), "BBMODS1\n" + redirect)
        try:
            open(path, "ab")
        except PermissionError:
            pinned = True
        else:
            raise AssertionError("BB_MODS_MANIFEST was not pinned read-only")
        control.write_text("ready")
        state = launcher.wait_command("get-show26-play", lambda value: value["phase"] == "idle")
        expect(state["message"], "")
        deadline = time.monotonic() + scaled(5)
        while path.exists():
            assert time.monotonic() < deadline, path
            time.sleep(0.1)
        evidence = {"gate": "shown", "manifest": str(path), "records": "BBMODS1" + redirect, "pinned": pinned,
                    "removedAfterStop": True, "unsetWithoutPacks": True}

        # Turn the pack off: Play leaves the variable unset again.
        expect(launcher.command("set-mod-enabled", {**game, "name": "Redirect", "enabled": False})["success"], True)
        echo.unlink()
        play()
        expect(mods_env(), None)
    return evidence


def show26_update_and_play(work, exe, env, name, release=None):
    """Update and play for Show 26 (docs/game-channel.md#update-notice). Synthetic: a set-up 0.1.8 run and
    a newer 0.1.9 set built from the runnable stand-ins; Play finds the release and Update
    and play downloads the parts, switches with update-show26-package, and Play confirms the trial.
    With `release` (a folder holding a published set.json and its part ZIPs, read only), that real set
    is then served the same way: check, download, verification and assembly of the real parts, then the
    switch with the real package tools against the synthetic app0 folder. The page's Play request is
    recorded and refused there, so the real game engine never starts."""
    first, second = "0.1.8", "0.1.9"
    old, _ = show26_part_feed(first, b"old fixture runtime", runnable=True)
    updated, parts = show26_part_feed(second, b"new fixture runtime", runnable=True)
    game = {"game": "show26"}
    root = work / "show26-update"
    dump = root / "app0"
    write(dump / "eboot.bin", b"synthetic executable")
    write(dump / "sce_sys/param.json", b'{"titleId":"PPSA30630","contentVersion":"01.018.000"}')
    control = root / "play-mode.txt"
    control.write_text("ready")
    instance = name + "-s26-upd"
    data = exe.parent / f"{brand.ROOT}-test-{instance}"
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    install = data / "data/games/show26"
    fixture = SimpleNamespace(repo=old.repo, sets=dict(old.sets), tampered={})
    evidence = {}

    def journal():
        path = install / "launcher-selection.json"
        return json.loads(path.read_bytes()) if path.exists() else {}

    def shown(launcher, expression, timeout=120):
        try:
            return launcher.wait_command("get-games", lambda _: launcher.evaluate(
                "(() => { const $ = id => document.getElementById(id); return !!(" + expression + "); })()"), timeout=timeout)
        except TimeoutError as error:
            raise AssertionError((expression, launcher.command("get-game-channel", game), journal(), launcher.evaluate(
                "JSON.stringify({badge: document.getElementById('game-update-badge-text').textContent, "
                "bar: document.getElementById('game-update-text').textContent, "
                "box: document.getElementById('message-box').textContent})"))) from error

    def prompt(launcher):
        shown(launcher, "$('message-box').classList.contains('visible')", timeout=900)
        return json.loads(launcher.evaluate("""JSON.stringify({
            body: document.getElementById('message-box-content').textContent,
            buttons: [...document.querySelectorAll('#message-box .mb-buttons button')].map(b => b.textContent),
            focus: [...document.querySelectorAll('#message-box .mb-buttons button')].findIndex(b => b.hasAttribute('data-autofocus'))})"""))

    def choose(launcher, label):
        launcher.evaluate("[...document.querySelectorAll('#message-box .mb-buttons button')]"
                          f".find(b => b.textContent === {json.dumps(label)}).click()")

    def set_cached_check_age(minutes=None):
        path = data / "user/properties.json"
        stored = json.loads(path.read_bytes())
        last = json.loads(stored.pop("show26-update-check"))
        if minutes is not None:
            last["checkedAt"] = int(time.time() * 1000) - minutes * 60 * 1000
            stored["show26-update-check"] = json.dumps(last)
        path.write_bytes((json.dumps(stored, indent=4) + "\n").encode("ascii"))

    limited = False

    def listing_override(handler):
        if not limited:
            return False
        handler.send_error(403, "API rate limit exceeded")
        return True

    run_env = dict(env, LAUNCHER_FIXTURE_SHOW26_PLAY=str(control), LAUNCHER_FIXTURE_UPDATE_NOTICE="1")
    with game_feed(fixture, tag_prefix="", serve_listing=listing_override) as (port, requests):
        run_env["LAUNCHER_FIXTURE_PORT"] = str(port)
        # A set-up, confirmed 0.1.8 run.
        with session(instance, available_ports()[0], exe, run_env) as launcher:
            expect(launcher.command("save-setting", {"key": "playerName", "value": "Fixture_Player"}), True)
            expect(launcher.command("check-game-channel", game), True)
            launcher.wait_command("get-game-channel", lambda value: value["phase"] == "available" and not value["busy"], game)
            expect(launcher.command("download-game-channel", {**game, "version": first}), True)
            launcher.wait_command("get-game-channel", lambda value: value["phase"] == "ready", game)
            expect(launcher.command("setup-show26", {"dump": str(dump), "packageVersion": first})["busy"], True)
            result = launcher.wait_command("get-show26-setup", lambda value: not value["busy"], timeout=120)
            assert result["succeeded"], result
            expect(launcher.command("play-show26", {"mode": "online"}), True)
            expect(launcher.wait_command("get-show26-play", lambda value: value["phase"] == "idle", timeout=60)["message"], "")
            expect(journal()["current"]["version"], first)

        # The next start can use the cache (younger than the start-up check's three hours, older than
        # Play's thirty minutes). Publish 0.1.9 while the launcher is open.
        set_cached_check_age(40)
        listing = f"/repos/{fixture.repo}/releases?per_page=30"
        before = requests.count(listing)
        with session(instance, available_ports()[0], exe, run_env) as launcher:
            launcher.wait_command("get-show26", lambda value: value.get("ready"), timeout=60)
            # The backend can be ready before the page has drawn the game list.
            launcher.wait_command("get-games", lambda _: launcher.evaluate(
                "!!document.querySelector('#game-list [data-game=show26]')"))
            launcher.evaluate("document.querySelector('#game-list [data-game=show26]').click()")
            shown(launcher, "$('game-update-badge').hidden && !$('play').disabled")
            assert requests.count(listing) == before, requests
            fixture.sets.update(updated.sets)
            launcher.evaluate("document.getElementById('play').click()")
            asked = prompt(launcher)
            expect(requests.count(listing), before + 1)
            shown(launcher, f"$('game-update-badge-text').textContent === {json.dumps('Update available · ' + second)}"
                            " && $('show26').querySelector('.nav-update-status').textContent === 'Update available'")
            notice = launcher.command("get-game-channel", game)["update"]
            expect((notice["kind"], notice["version"], notice["due"]), ("available", second, False))
            assert asked["body"].startswith(f"You have MLB The Show 26 {first}. {second} is available (about "), asked
            assert asked["body"].endswith("This is a large download."), asked
            expect(asked["buttons"], ["Update and play", f"Play {first}", "Cancel"])
            choose(launcher, "Cancel")
            shown(launcher, "!$('play').disabled && !$('message-box').classList.contains('visible')")

            # Exercise the real Play prompt with page-only versions, leaving the fixture feed and install alone.
            launcher.call("Emulation.setDeviceMetricsOverride", width=727, height=455, deviceScaleFactor=1, mobile=False)
            launcher.evaluate("""(() => {
                const send = window.executeCommand, view = window.GameChannelView, info = view.info;
                window.restorePromptFixture = () => {
                    view.info = info;
                    window.executeCommand = send;
                    window.LauncherI18n.setLanguage('en');
                    window.LauncherI18n.applyStaticTranslations();
                    document.dispatchEvent(new CustomEvent('game-runtime-ready', {detail: {game: 'show26'}}));
                };
                window.executeCommand = async (command, data) => {
                    const result = await send(command, data);
                    return command === 'get-show26' ? {...result, runtimeVersion: '0.1.19-beta.9'} : result;
                };
                view.info = key => {
                    const result = info(key);
                    return key === 'show26' ? {...result, update: {...result.update, version: '0.1.19-beta.10'}} : result;
                };
                window.LauncherI18n.setLanguage('ru');
                window.LauncherI18n.applyStaticTranslations();
                document.dispatchEvent(new CustomEvent('game-runtime-ready', {detail: {game: 'show26'}}));
            })()""")
            shown(launcher, "$('scorebug-runtime').textContent === '0.1.19-beta.9' && !$('play').disabled")
            launcher.evaluate("document.getElementById('play').click()")
            russian = prompt(launcher)
            assert russian["body"].startswith("У вас MLB The Show 26 0.1.19-beta.9. Доступна версия 0.1.19-beta.10 ("), russian
            expect(russian["buttons"], ["Обновить и играть", "Играть в 0.1.19-beta.9", "Отмена"])
            launcher.evaluate("document.fonts.ready.then(() => true)")
            assert launcher.evaluate("""(() => {
                const dialog = document.querySelector('#message-box .dialog');
                const buttons = [...dialog.querySelectorAll('button')];
                return innerWidth === 727 && innerHeight === 455 &&
                    [dialog, dialog.querySelector('.mb-content'), dialog.querySelector('.mb-buttons'), ...buttons].every(el => {
                        const rect = el.getBoundingClientRect();
                        return rect.width > 0 && rect.height > 0 && rect.left >= 0 && rect.top >= 0 &&
                            rect.right <= innerWidth && rect.bottom <= innerHeight &&
                            el.scrollWidth <= el.clientWidth && el.scrollHeight <= el.clientHeight;
                    }) && buttons.every(button => {
                        const rect = button.getBoundingClientRect();
                        button.focus();
                        return !button.disabled && document.activeElement === button &&
                            button.contains(document.elementFromPoint(rect.x + rect.width / 2, rect.y + rect.height / 2));
                    });
            })()"""), russian
            choose(launcher, "Отмена")
            launcher.evaluate("window.restorePromptFixture()")
            launcher.call("Emulation.clearDeviceMetricsOverride")
            shown(launcher, f"$('scorebug-runtime').textContent === '{first}' && !$('play').disabled")
            launcher.evaluate("document.getElementById('play').click()")
            expect(prompt(launcher), asked)
            launcher.evaluate("""(() => {
                const send = window.executeCommand;
                window.__updatePlayAccepted = null;
                window.executeCommand = async (command, data) => {
                    const reply = await send(command, data);
                    if (command === 'play-show26') window.__updatePlayAccepted = reply === true;
                    return reply;
                };
            })()""")
            choose(launcher, "Update and play")
            launcher.wait_command("get-show26-play", lambda _: launcher.evaluate(
                "window.__updatePlayAccepted !== null || document.querySelector('#message-box.visible') !== null"),
                timeout=180)
            assert launcher.evaluate("window.__updatePlayAccepted === true"), (
                launcher.command("get-game-channel", game),
                launcher.evaluate("document.getElementById('message-box-content').textContent"))
            played = launcher.wait_command("get-show26-play", lambda value: value["phase"] == "idle", timeout=60)
            expect(played["message"], "")
            state = journal()
            expect((state["current"]["version"], state["trial"]), (second, None))
            shown(launcher, "$('game-update-badge').hidden && $('game-update-bar').hidden")
            # An explicit 403 immediately after a successful update leaves Settings' status intact.
            launcher.evaluate("document.getElementById('manage-updates').click()")
            current = " $('game-channel-status-show26').textContent === 'Up to date' "
            shown(launcher, current)
            limited = True
            launcher.evaluate("document.getElementById('check-parts').click()")
            failed = launcher.wait_command("get-game-channel", lambda value: value.get("checkFailed") and not value["busy"], game)
            expect((failed["phase"], failed["error"], failed["installed"]), ("up-to-date", "", second))
            expect(failed["update"]["checkedAt"], notice["checkedAt"])
            shown(launcher, current + " && $('show26-update-note').hidden")
            limited = False
            downloaded = [path.rsplit("/", 1)[-1] for path in requests if f"/v{second}/" in path and path.endswith(".zip")]
            evidence["synthetic"] = {"prompt": asked, "notice": notice, "downloaded": downloaded,
                                     "statusAfter403": failed["phase"],
                                     "current": journal()["current"]["version"],
                                     "played": json.loads((install / "run/play-args.json").read_bytes())}
            assert not visible_windows(launcher.pid)

        if release is None:
            return evidence
        # The published set, served over loopback exactly as GitHub would list it.
        index = json.loads((release / "set.json").read_bytes())
        version = index["version"]
        assets = {"set.json": (release / "set.json").read_bytes()}
        for part in index["parts"]:
            payload = (release / part["name"]).read_bytes()
            assert len(payload) == part["size"] and hashlib.sha256(payload).hexdigest() == part["sha256"], part["name"]
            assets[part["name"]] = payload
        fixture.sets[version] = assets
        set_cached_check_age()
        with session(instance, available_ports()[0], exe, run_env) as launcher:
            launcher.wait_command("get-show26", lambda value: value.get("ready"), timeout=60)
            # The backend can be ready before the page has drawn the game list.
            launcher.wait_command("get-games", lambda _: launcher.evaluate(
                "!!document.querySelector('#game-list [data-game=show26]')"))
            launcher.evaluate("document.querySelector('#game-list [data-game=show26]').click()")
            shown(launcher, f"$('game-update-badge-text').textContent === {json.dumps('Update available · ' + version)}")
            notice = launcher.command("get-game-channel", game)["update"]
            # The page may ask for Play, but the real engine does not start here.
            launcher.evaluate("""(() => { const send = window.executeCommand; window.__playRequests = [];
                window.executeCommand = (command, data) => command === 'play-show26' ?
                    (window.__playRequests.push(data), Promise.resolve(false)) : send(command, data); })()""")
            launcher.evaluate("document.getElementById('play').click()")
            asked = prompt(launcher)
            assert asked["body"].endswith("This is a large download."), asked
            choose(launcher, "Update and play")
            # Either the switch finishes (the trial waits for Play) or the real tools refuse the synthetic folder.
            outcome = launcher.wait_command("get-game-channel", lambda _: launcher.evaluate(
                "window.__playRequests.length > 0 || document.getElementById('message-box').classList.contains('visible')"),
                game, timeout=1800)
            requested = json.loads(launcher.evaluate("JSON.stringify(window.__playRequests)"))
            failure = None if requested else prompt(launcher)
            if failure:
                choose(launcher, "Cancel")
            channel = launcher.wait_command("get-game-channel", lambda value: not value["busy"], game, timeout=120)
            assembled = data / "packages/show26-sets" / version
            real = {"version": version, "notice": notice, "prompt": asked, "playRequests": requested,
                    "failure": failure, "channel": {key: channel.get(key) for key in ("phase", "installed", "bundled", "error")},
                    "journal": journal(), "assembled": assembled.is_dir(),
                    "downloaded": [path.rsplit("/", 1)[-1] for path in requests if f"/v{version}/" in path and path.endswith(".zip")],
                    "windows": visible_windows(launcher.pid)}
            # A large part may be fetched in more than one ranged request.
            expect(sorted(set(real["downloaded"])), sorted(part["name"] for part in index["parts"]))
            assert real["assembled"], real
            if requested:
                expect(journal()["trial"]["version"], version)
            else:
                expect((journal()["current"]["version"], journal().get("trial")), (second, None))
            assert not real["windows"], real["windows"]
            evidence["real"] = real
    return evidence


def show26_play_diagnostic(work, exe, env, name):
    """Exercise the managed wrapper, request log, Play response and UI without a real game."""
    version, game = "0.1.9", {"game": "show26"}
    instance = name + "-s26-cache"
    data = exe.parent / f"{brand.ROOT}-test-{instance}"
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    dump = work / "show26-diagnostic/app0"
    write(dump / "eboot.bin", b"synthetic executable")
    write(dump / "sce_sys/param.json", b'{"titleId":"PPSA30630","contentVersion":"01.018.000"}')
    write(dump / "fixture-pipeline", b"synthetic packaged manifest")
    control = dump.parent / "play-mode.txt"
    control.write_text("ready")
    fixture, _ = show26_part_feed(version, b"synthetic engine", runnable=True)
    results = {}
    with game_feed(fixture, tag_prefix="") as (port, _), session(instance, available_ports()[0], exe, dict(
            env, LAUNCHER_FIXTURE_PORT=str(port), LAUNCHER_FIXTURE_SHOW26_PLAY=str(control))) as launcher:
        expect(launcher.command("save-setting", {"key": "playerName", "value": "Fixture_Player"}), True)
        expect(launcher.command("check-game-channel", game), True)
        launcher.wait_command("get-game-channel", lambda s: s["phase"] == "available" and not s["busy"], game, 60)
        expect(launcher.command("download-game-channel", {**game, "version": version}), True)
        launcher.wait_command("get-game-channel", lambda s: s["phase"] == "ready", game, 60)
        expect(launcher.command("setup-show26", {"dump": str(dump), "packageVersion": version})["busy"], True)
        setup = launcher.wait_command("get-show26-setup", lambda s: not s["busy"], timeout=120)
        assert setup["succeeded"], setup
        cache = data / "data/games/show26/run/_PipelineCache/PPSA30630_01.018.000.kpm"
        write(cache, b"synthetic unreadable manifest")
        launcher.wait_command("get-show26", lambda s: s.get("ready"))
        launcher.evaluate("document.querySelector('#game-list [data-game=show26]').click()")
        text_script = "document.getElementById('play-result-text').textContent"
        warning_script = "!document.getElementById('play-file-warning').hidden"

        def start(behavior, button="play"):
            control.write_text(behavior)
            launcher.wait_command("get-show26", lambda _: launcher.evaluate(
                f"!document.getElementById('{button}').disabled"))
            launcher.evaluate(f"document.getElementById('{button}').click()")

        previous = ""
        unrelated = "Play failed: synthetic unrelated launch error"
        for behavior, button, code, warned, message in (
            ("cache-rejected", "show26-play-offline", "localPipelineManifestUnreadable", False, None),
            ("compile-failed", "play", "", False, None),
            ("files-warn-fail", "play", "", True, unrelated),
            ("files-empty", "play", "", False, "The Show 26 preview command failed. See its log."),
            ("files-malformed", "play", "", False, unrelated),
            ("files-truncated", "play", "", False, "The Show 26 preview command failed. See its log."),
            ("files-cannot-check", "play", "", False, unrelated),
            ("files-start-fail", "show26-play-offline", "", True,
             "Play failed: The game files are incomplete or damaged."),
            ("files-exit-fail", "play", "", True,
             "Play failed: Some game files are missing or damaged, which can make the game close. "
             "side a exited with code 7."),
        ):
            start(behavior, button)
            reply = launcher.wait_command("get-show26-play", lambda s: s["phase"] == "idle" and
                                          s.get("log") and s["log"] != previous, timeout=60)
            previous = reply["log"]
            expect(reply["result"], code)
            expect(reply.get("warning"), "show26GameFiles" if warned else None)
            if message is None:
                assert reply["message"].startswith("Play failed: side a exited with code 7."), reply
            else:
                expect(reply["message"], message)
            launcher.wait_command("get-show26-play", lambda _: launcher.evaluate(
                text_script).endswith(reply["message"]) and launcher.evaluate(warning_script) == warned)
            text = launcher.evaluate(text_script)
            expect(launcher.evaluate("!document.getElementById('play-result-cache').hidden"), bool(code))
            assert text.startswith("The graphics cache of MLB The Show 26 is damaged") == bool(code), text
            expect(launcher.evaluate("document.getElementById('play-result-log').textContent"), reply["log"])
            if warned:
                warning_text = launcher.evaluate("document.getElementById('play-file-warning').textContent")
                assert "PS5 app0" in warning_text
                for private in ("private fixture", "Fixture café", "Fixture private run"):
                    assert private not in (text + warning_text + json.dumps(reply, ensure_ascii=False)), reply
                assert "private fixture" in Path(reply["log"]).read_text(encoding="utf-8")
            expect(cache.read_bytes(), b"synthetic unreadable manifest")
            results[behavior] = reply
        for behavior, stopped in (("files-warn-hold", False), ("files-clean-hold", False), ("files-warn-hold", True)):
            warned = behavior == "files-warn-hold"
            started = control.with_suffix(".started")
            started.unlink(missing_ok=True)
            start(behavior)
            wanted = "show26GameFiles" if warned else None
            launcher.wait_command("get-show26-play", lambda s: started.exists() and s["phase"] == "playing" and
                                  s.get("warning") == wanted and launcher.evaluate(warning_script) == warned)
            if stopped:
                expect(launcher.command("stop-show26-play"), True)
            else:
                control.write_text("ready")
            reply = launcher.wait_command("get-show26-play", lambda s: s["phase"] == "idle")
            expect(reply.get("warning"), None if stopped else wanted)
            launcher.wait_command("get-show26-play", lambda _: launcher.evaluate(warning_script) == (warned and not stopped))
            expect(launcher.evaluate(text_script), "")
            results["files-stopped" if stopped else behavior] = reply
        # The button on the message: the cache goes beside the run, and the message with it.
        start("cache-rejected")
        launcher.wait_command("get-show26-play", lambda s: s["phase"] == "idle" and launcher.evaluate(
            "!document.getElementById('play-result-cache').hidden"), timeout=60)
        launcher.evaluate("document.getElementById('show26-cache-now').click()")
        launcher.wait_command("get-show26-cache", lambda s: not s["busy"] and not cache.exists() and launcher.evaluate(
            "document.getElementById('play-result').hidden && !document.getElementById('play').disabled"))
        expect((cache.parent.parent.with_name("run.old-graphics-cache") / cache.name).read_bytes(), b"synthetic unreadable manifest")
        assert not visible_windows(launcher.pid)
    return results


def show26_newer_while_pending(work, exe, env, name):
    """A newer download can replace an unconfirmed trial. Restore still targets the confirmed run."""
    first, trial, newer = "0.1.15-beta.2", "0.1.15-beta.3", "0.1.15-beta.7"
    game = {"game": "show26"}
    instance = name + "-s26-pending"
    data = exe.parent / f"{brand.ROOT}-test-{instance}"
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    selection = data / "data/games/show26/launcher-selection.json"
    dump = work / "show26-pending/app0"
    write(dump / "eboot.bin", b"synthetic executable")
    write(dump / "sce_sys/param.json", b'{"titleId":"PPSA30630","contentVersion":"01.018.000"}')
    control = dump.parent / "play-mode.txt"
    control.write_text("ready")

    def beta(version):
        feed, _ = show26_part_feed(version, version.encode(), runnable=True)
        assets = feed.sets[version]
        index = json.loads(assets["set.json"])
        index["channel"] = "beta"
        assets["set.json"] = json.dumps(index).encode()
        return feed

    def selected(pending):
        state = json.loads(selection.read_bytes())
        expect((state["current"]["version"], state["trial"] and state["trial"]["version"]), (first, pending))

    def wait(predicate, description, command="get-game-channel", timeout=60):
        try:
            return launcher.wait_command(command, predicate, game if command == "get-game-channel" else None, timeout)
        except TimeoutError as error:
            page = launcher.evaluate("""(() => {
                const row = document.querySelector('[data-game-group=show26]');
                return {row: row?.innerText, buttons: [...(row?.querySelectorAll('button') || [])]
                    .map(b => [b.textContent, b.hidden, b.disabled]),
                    badge: document.querySelector('#show26 .nav-update-status')?.outerHTML};
            })()""")
            raise AssertionError((description, page, launcher.command("get-game-channel", game))) from error

    def shown(expression):
        script = ("(() => { const $ = id => document.getElementById(id); "
                  "const badge = $('show26')?.querySelector('.nav-update-status'); return !!(" + expression + "); })()")
        wait(lambda _: launcher.evaluate(script), expression)

    def download(version):
        expect(launcher.command("check-game-channel", game), True)
        wait(lambda s: s["phase"] == "available" and s["latest"] == version, version)
        expect(launcher.command("download-game-channel", {**game, "version": version}), True)
        wait(lambda s: s["phase"] == "ready", "ready")

    fixture = beta(first)
    with game_feed(fixture, tag_prefix="") as (port, _), session(instance, available_ports()[0], exe, dict(
            env, LAUNCHER_FIXTURE_PORT=str(port), LAUNCHER_FIXTURE_SHOW26_PLAY=str(control),
            LAUNCHER_FIXTURE_UPDATE_NOTICE="1")) as launcher:
        expect(launcher.command("save-setting", {"key": "playerName", "value": "Fixture_Player"}), True)
        expect(launcher.command("set-game-channel", {**game, "channel": "beta"}), True)
        download(first)
        expect(launcher.command("setup-show26", {"dump": str(dump), "packageVersion": first})["busy"], True)
        setup = wait(lambda s: not s["busy"], "setup", "get-show26-setup", 120)
        assert setup["succeeded"], setup
        expect(launcher.command("play-show26", {"mode": "online"}), True)
        expect(wait(lambda s: s["phase"] == "idle", "play", "get-show26-play")["message"], "")
        selected(None)
        fixture.sets.update(beta(trial).sets)
        download(trial)
        expect(launcher.command("update-show26-package", {"version": trial}), True)
        wait(lambda s: s["phase"] == "pending", trial)
        selected(trial)  # No Play receipt for this update.

        fixture.sets.update(beta(newer).sets)
        launcher.evaluate("document.getElementById('show26').click()")
        launcher.evaluate("document.getElementById('manage-updates').click()")
        launcher.evaluate("window.GameChannelView.checkGame('show26')")
        offer = launcher.command("get-game-channel", game)
        expect((offer["phase"], offer["latest"]), ("available", newer))
        shown("$('game-channel-download-show26').getClientRects().length && !$('game-channel-download-show26').disabled"
              f" && $('game-channel-download-show26').textContent === 'Download {newer}'")
        shown(f"badge && !badge.hidden && badge.title === 'Update available · {newer}'")
        shown(f"!$('show26-confirmation').hidden && $('show26-confirmation').textContent.includes('{trial}')")
        launcher.evaluate("document.getElementById('game-channel-download-show26').click()")
        shown("$('settings-update-show26') && !$('settings-update-show26').disabled")
        launcher.evaluate("document.getElementById('settings-update-show26').click()")
        pending = wait(lambda s: s["phase"] == "pending" and s["trialVersion"] == newer, newer)
        selected(newer)
        expect(pending["restore"], first)
        shown("!$('settings-restore-show26').hidden && !$('settings-restore-show26').disabled"
              f" && $('settings-restore-show26').innerText.includes('{first}')")
        launcher.evaluate("document.getElementById('settings-restore-show26').click()")
        wait(lambda s: not s["busy"] and not s["trialVersion"], "restore")
        selected(None)
        assert not visible_windows(launcher.pid)
    return {"confirmed": first, "pending": trial, "offered": offer["latest"], "restored": pending["restore"]}


def show26_downloaded_zip(work, exe, env, name):
    version = "0.1.97"
    fixture, parts = show26_part_feed(version, b"runtime")
    game = {"game": "show26", "version": version}
    instance = name + "-zip26"
    data = exe.parent / f"{brand.ROOT}-test-{instance}"
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    files = []
    for index, part in enumerate(reversed(parts)):
        path = work / f"renamed-{index}.zip"
        write(path, fixture.sets[version][part["name"]])
        files.append(str(path))
    wrong = work / parts[0]["name"]
    write(wrong, b"x" * parts[0]["size"])
    cache = data / "packages/show26-sets/downloads"

    with game_feed(fixture, tag_prefix="") as (port, requests), session(
            instance, available_ports()[0], exe, dict(env, LAUNCHER_FIXTURE_PORT=str(port))) as launcher:
        expect(launcher.command("check-game-channel", game), True)
        available = launcher.wait_command("get-game-channel", lambda state: state["phase"] == "available", game)
        expect(available["downloadAssets"], [{key: part[key] for key in ("name", "size")} for part in parts])
        before = list(requests)
        expect(launcher.command("download-game-channel", {**game, "downloadFiles": [str(wrong)]}), True)
        mismatch = launcher.wait_command("get-game-channel", lambda state: state.get("importError") == "mismatch", game)
        assert not list(cache.glob("*.zip"))
        expect(launcher.command("download-game-channel", {**game, "downloadFiles": files[:1]}), True)
        launcher.wait_command("get-game-channel", lambda state: state.get("importError") == "missing", game)
        expect(len(list(cache.glob("*.zip"))), 1)

        launcher.evaluate(f"""(() => {{
            const native = window.executeCommand;
            window.executeCommand = (name, payload) => name === 'browse-zip-files'
                ? Promise.resolve({json.dumps(files[1:])}) : native(name, payload);
        }})()""")
        open_game_updates(launcher, "show26")
        launcher.evaluate("window.GameChannelView.reread()")
        launcher.evaluate("document.querySelector('#game-channel-import-show26 button').click()")
        ready = launcher.wait_command("get-game-channel", lambda state: state["phase"] == "ready", game)
        expect(ready["latest"], version)
        # Opening Settings may also check for launcher updates; only Show 26 requests must not change.
        show26_only = lambda seen: [path for path in seen if "/show26-pc/" in path]
        expect(show26_only(requests), show26_only(before))
        for part in parts:
            expect(hashlib.sha256((cache / (part["sha256"] + ".zip")).read_bytes()).hexdigest(), part["sha256"])

    return {"offered": available["downloadAssets"], "refused": mismatch["importError"],
            "phase": ready["phase"], "verifiedParts": len(parts), "requestsAfterOffer": requests[len(before):]}


def show26_part_resume(exe, env, name):
    version = "0.1.98"
    fixture, parts = show26_part_feed(version, b"r" * (32 * 1024**2))
    runtime = parts[0]
    ranges = []
    game = {"game": "show26"}
    instance = name + "-range26"
    data = exe.parent / f"{brand.ROOT}-test-{instance}"
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    serve = range_zip(runtime["name"], ranges, delay=0.05)
    with game_feed(fixture, tag_prefix="", serve_zip=serve) as (port, _), session(
            instance, available_ports()[0], exe, dict(env, LAUNCHER_FIXTURE_PORT=str(port))) as launcher:
        expect(launcher.command("check-game-channel", game), True)
        launcher.wait_command("get-game-channel", lambda state: state["phase"] == "available" and not state["busy"], game)
        expect(launcher.command("download-game-channel", {**game, "version": version}), True)
        progress = launcher.wait_command("get-game-channel", lambda state: state.get("speed", 0) > 0, game)
        expect(launcher.command("cancel-game-channel", game), True)
        launcher.wait_command("get-game-channel", lambda state: state["phase"] == "available", game)
        partials = data / "packages/show26-sets/downloads"
        assert list(partials.glob("*.resume")), list(partials.iterdir())
        before = len(ranges)
        expect(launcher.command("download-game-channel", {**game, "version": version}), True)
        launcher.wait_command("get-game-channel", lambda state: state["phase"] == "ready", game)
        requested = assert_resumed_ranges(ranges[before:], runtime["size"])
        assert requested < runtime["size"] and progress["done"] <= runtime["size"] - requested
        assert not list(partials.glob(".asset-*"))
        cached = partials / (runtime["sha256"] + ".zip")
        expect(hashlib.sha256(cached.read_bytes()).hexdigest(), runtime["sha256"])
    return {"assetBytes": runtime["size"], "resumeBytes": requested, "beforeCancel": progress,
            "rangeRequests": ranges, "verifiedZip": runtime["sha256"]}


def launcher_update_resume(work, exe):
    updater = runpy.run_path(str(ROOT / "tools/update-e2e.py"))
    old = os.environ.get("LAUNCHER_PACKAGE_VERSION") or (ROOT / "tools/release-version.txt").read_text(encoding="ascii").strip()
    major, minor, patch = old.split("-", 1)[0].split(".")
    new = f"{major}.{minor}.{int(patch) + 1}"
    ctx = SimpleNamespace(root=work, old=exe, bootstrap=RELEASE / brand.BOOTSTRAP_BUILD)
    copy = updater["Copy"](ctx, "launcher-range", initial=old)
    copy.start()
    copy.stage_target(new)
    files = updater["release_files"](new, exe.read_bytes())
    files.pop("version.txt")
    leaf = "ui/transfer-fixture.bin"
    files[leaf] = random.Random(117).randbytes(32 * 1024**2)
    files = updater["seal_files"](new, files)
    ranges = []
    name = updater["asset_name"](new) + ".zip"
    with updater["feed"](new, files, floor=old, serve_zip=range_zip(name, ranges, delay=0.02)) as (port, _, manifest):
        size = manifest["files"][0]["size"]
        copy.start(port=port, action="update", cut="U2-download", expect=111, SHOW_PC_DOWNLOAD_CONNECTIONS="4")
        updater["expect_current"](copy, old)
        assert list(copy.versions.glob("*.resume"))
        before = len(ranges)
        copy.start(port=port, action="update", SHOW_PC_DOWNLOAD_CONNECTIONS="4",
                   LAUNCHER_FIXTURE_CONFIRM_TARGET_FOLDER="1")
        requested = assert_resumed_ranges(ranges[before:], size)
        assert requested < size
        assert not list(copy.versions.glob(".asset-*")) and not updater["transient"](copy)
        assert (copy.versions / new / leaf).read_bytes() == files[leaf]
        pointer = updater["expect_current"](copy, new, old)
    return {"assetBytes": size, "resumeBytes": requested, "rangeRequests": ranges, "pointer": pointer}


@contextlib.contextmanager
def show26_fixture_feed(directory, feed_path):
    requests = []

    class Handler(SimpleHTTPRequestHandler):
        def __init__(self, *args, **kwargs):
            super().__init__(*args, directory=directory, **kwargs)

        def do_GET(self):
            requests.append(self.path)
            super().do_GET()

        def log_message(self, *_):
            pass

    with ThreadingHTTPServer((LOOPBACK, 0), Handler) as service:
        port = service.server_port
        for name in ("initial", "updated"):
            path = directory / "feeds" / f"{name}.json"
            json_text = path.read_text(encoding="utf-8").replace(f"{LOOPBACK}:8177/", f"{LOOPBACK}:{port}/")
            path.write_text(json_text, encoding="utf-8")
        shutil.copyfile(directory / "feeds/initial.json", feed_path)
        thread = threading.Thread(target=service.serve_forever, daemon=True)
        thread.start()
        try:
            yield requests, port
        finally:
            service.shutdown()
            thread.join()


def sized_fixture(path, mib):
    """Give a stand-in its production-scale logical size without allocating gigabytes."""
    import msvcrt
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("wb") as file:
        count = wintypes.DWORD()
        assert ctypes.windll.kernel32.DeviceIoControl(
            wintypes.HANDLE(msvcrt.get_osfhandle(file.fileno())), 0x900C4, None, 0, None, 0,
            ctypes.byref(count), None), path  # FSCTL_SET_SPARSE
        file.truncate(mib * 1024 * 1024)


def show26_multipart(work, exe, env, name, fixtures, *, capture=None, runnable=False, legacy=None, cleanup_fixture=False):
    """Use the publisher's two versions, optionally adding executable fixture commands."""
    first, second = "0.1.7-fixture", "0.1.7-fixture.1"
    repo = "ChronoRixun/show26-pc"
    case = "cleanup" if cleanup_fixture else f"migrate-{legacy}" if legacy else "managed" if runnable else "published"
    directory = work / case
    shutil.copytree(fixtures, directory)
    feed_path = directory / "repos" / repo / "releases"
    assets = directory / repo / "releases/download"
    if cleanup_fixture:
        # Reuse the publisher's stand-ins under the two production version numbers.
        tags = {first: "0.1.7", second: "0.1.8"}
        def retag(value):
            return value.replace(second, tags[second]).replace(first, tags[first])

        for version, tag in tags.items():
            old, new = assets / f"v{version}", assets / f"v{tag}"
            old.rename(new)
            for asset in list(new.iterdir()):
                if version in asset.name or first in asset.name:
                    asset.rename(asset.with_name(retag(asset.name)))
            for index in ("set.json", "show26-set.json"):
                path = new / index
                if path.is_file():
                    path.write_text(retag(path.read_text(encoding="utf-8")), encoding="utf-8")
        for feed_name in ("initial", "updated"):
            path = directory / "feeds" / f"{feed_name}.json"
            path.write_text(retag(path.read_text(encoding="utf-8")), encoding="utf-8")
        first, second = tags[first], tags[second]
    suffix = "cleanup" if cleanup_fixture else "m15" if legacy == "0.1.5" else "m16" if legacy else case
    instance = f"{name}-s26-{suffix}"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    dump = work / f"{case}-app0"
    write(dump / "eboot.bin", b"synthetic executable")
    write(dump / "sce_sys/param.json", b'{"titleId":"PPSA30630","contentVersion":"01.018.000"}')
    control = work / f"{case}-play-mode.txt"
    control.write_text("ready")
    flags = ("-fixture-capture-window",) if capture else ()
    game = {"game": "show26"}
    install = data / "data/games/show26"
    run, cache = install / "run", install / "import-cache"

    def legacy_record(package, version):
        write(package / "show26-set.json", json.dumps({"schema": 1, "game": "show26",
            "version": version, "channel": "beta", "min_launcher": "1.2.1",
            "package": {"name": f"show26-pc-{version}.zip", "size": 1,
                        "sha256": hashlib.sha256(version.encode()).hexdigest()}}).encode())

    if legacy:
        previous = data / "packages" / f"show26-{legacy}"
        legacy_run = previous / "out/launcher-0123456789abcdef"
        legacy_cache = previous / "server/content/PPSA30630"
        members = show26_package_members({"tools/prepare26.py": b"pass\n", "tools/play26.py": b"pass\n",
                                          "server/olserver.py": b"pass\n"},
                                         legacy, carry=True)
        for path, content in members.items():
            write(previous / path, content)
        legacy_record(previous, legacy)
        fingerprint = hashlib.sha256(members["show26-package.json"] + members["SHA256SUMS.txt"]).hexdigest()
        image_paths = {"app.exe": b"synthetic", "app-online.exe": b"synthetic"}
        for kept, save in ((legacy_run, b"legacy save"),
                           (previous / "out/launcher-f123456789abcdef", b"distinct save")):
            write(kept / "_sd/save.dat", save)
            for path, content in image_paths.items():
                write(kept / path, content)
            stamp = {"inputs": {"dump": str(dump), "title": "PPSA30630", "version": "01.018.000", "h2h": False,
                                "package_version": legacy},
                     "files": {path: hashlib.sha256(content).hexdigest() for path, content in image_paths.items()}}
            write(kept / "preview26.json", json.dumps(stamp).encode())
            (kept / "app0").mkdir()
            result = subprocess.run(["cmd.exe", "/d", "/c", "mklink", "/J", str(kept / "app0/dump-assets"), str(dump)],
                                    capture_output=True, text=True, creationflags=subprocess.CREATE_NO_WINDOW)
            assert not result.returncode, result.stderr
        if cleanup_fixture:
            # Keep one older snapshot covered by the carry receipt and one with no player files.
            for version, mib in (("0.1.4", 1839), ("0.1.5", 2327), (legacy, 1946)):
                package = data / "packages" / f"show26-{version}"
                older = package / "out/launcher-0123456789abcdef"
                if version != legacy:
                    legacy_record(package, version)
                    for path, content in show26_package_members(
                            {"tools/prepare26.py": b"pass\n", "tools/play26.py": b"pass\n",
                                          "server/olserver.py": b"pass\n"},
                            version, carry=True).items():
                        write(package / path, content)
                    stamp = json.loads((legacy_run / "preview26.json").read_bytes())
                    stamp["inputs"]["package_version"] = version
                    write(older / "preview26.json", json.dumps(stamp).encode())
                    if version == "0.1.4":
                        write(older / "_sd/save.dat", b"legacy save")
                    write(package / "server/content/PPSA30630/card-art/card.webp", b"older cache")
                sized_fixture(older / "_PipelineCache/compiled", mib - (650 if version == legacy else 0))
            other_run = previous / "out/launcher-f123456789abcdef"
            sized_fixture(other_run / "_PipelineCache/compiled", 650)
            write(other_run / "app.registry.json", b"generated relinker registry")
            write(other_run / "app.libc.needed.json", b"generated relinker dependency list")
            write(other_run / "dd-state.json", b'{"fixture":"distinct"}')
            write(other_run / "user/profile.dat", b"distinct user")
            sized_fixture(data / "packages/show26-downloads" / ("a" * 64 + ".zip"), 1800)
        write(legacy_cache / "cards/items-mlb_card.json", b'{"legacy":"catalogue"}')
        picture = legacy_cache / "card-art/card.webp"
        write(picture, b"legacy artwork")
        if "-beta" in legacy:
            os.link(picture, work / f"{case}-other-link.webp")
        write(data / "user/show26.json", json.dumps({"dump": str(dump), "runtime": str(previous),
            "run": "0123456789abcdef", "version": legacy, "fingerprint": fingerprint}).encode())

    if runnable:
        scripts = ROOT / "src/tests/fixtures"
        tools = {"tools/prepare26.py": (scripts / "show26_managed_prepare.py").read_bytes(),
                 "tools/play26.py": (scripts / "show26_managed_play.py").read_bytes()}
        py = {path: contents for path, contents in show26_package_members({}, first).items() if path.startswith("python/")}
        cards = {f"server/{name}.py": b"# Card fixture\n"
                 for name in ("card_import26", "card_art26", "card_art_runtime")}
        for version in (first, second):
            path = assets / f"v{version}" / "set.json"
            index = json.loads(path.read_bytes())
            for row in index["parts"]:
                role = row["part"]
                if role in ("tools", "python", "server"):
                    zip_path = path.parent / row["name"]
                    with ZipFile(zip_path) as original:
                        members = {member: original.read(member) for member in original.namelist()}
                    members.update({"tools": tools, "python": py, "server": cards}[role])
                    with ZipFile(zip_path, "w", ZIP_DEFLATED) as archive:
                        for member, payload in sorted(members.items()):
                            entry = ZipInfo(member)
                            if member == "python/python.exe":
                                entry.compress_type = ZIP_DEFLATED
                                with archive.open(entry, "w", force_zip64=True) as output:
                                    output.write(payload)
                            else:
                                archive.writestr(entry, payload, compress_type=ZIP_DEFLATED)
                    row["size"] = zip_path.stat().st_size
                    row["sha256"] = hashlib.sha256(zip_path.read_bytes()).hexdigest()
            path.write_text(json.dumps(index), encoding="utf-8")
        for feed_name in ("initial", "updated"):
            file = directory / "feeds" / f"{feed_name}.json"
            releases = json.loads(file.read_bytes())
            for release in releases:
                for asset in release["assets"]:
                    asset["size"] = (assets / release["tag_name"] / asset["name"]).stat().st_size
            file.write_text(json.dumps(releases), encoding="utf-8")

    initial = json.loads((assets / f"v{first}/set.json").read_bytes())
    updated = json.loads((assets / f"v{second}/set.json").read_bytes())
    changed = [part for part in updated["parts"] if part not in initial["parts"]]
    assert [part["part"] for part in changed] == ["server"], changed
    def launcher_session(port):
        run_env = dict(env, LAUNCHER_FIXTURE_PORT=str(port), LAUNCHER_FIXTURE_SHOW26_PLAY=str(control))
        return session(instance, available_ports()[0], exe, run_env, flags=flags)

    downloaded = []
    render_scenario = runnable and not legacy and not cleanup_fixture
    render_evidence = {}

    with show26_fixture_feed(directory, feed_path) as (requests, port), launcher_session(port) as launcher:
        def wait_for(phase):
            return launcher.wait_command("get-game-channel", lambda value: value["phase"] == phase, game)

        def check(version, bytes_to_fetch):
            expect(launcher.command("check-game-channel", game), True)
            offer = wait_for("available")
            expect((offer["latest"], offer["missing"]), (version, bytes_to_fetch))
            return offer

        def download(version, names):
            before = len(requests)
            expect(launcher.command("download-game-channel", {**game, "version": version}), True)
            wait_for("ready")
            used = [path.rsplit("/", 1)[-1] for path in requests[before:] if path.endswith(".zip")]
            expect(used, names)
            downloaded.append(used)

        def shot(state):
            if not capture:
                return
            open_game_updates(launcher, "show26")
            launcher.evaluate("window.GameChannelView.reread()")
            launcher.evaluate("document.querySelector('[data-game-group=show26]').scrollIntoView({block:'center'})")
            capture(launcher, f"show26-multipart-{state}")

        def play(mode):
            expect(launcher.command("play-show26", {"mode": mode}), True)
            return launcher.wait_command("get-show26-play", lambda value: value["phase"] == "idle")

        def render_ready():
            return launcher.wait_command("get-show26-render-size", lambda value: not value["phase"] and not value["blocked"])

        def set_render(size):
            return launcher.command("set-show26-render-size", {"value": size})

        def render_shot(label, condition):
            if capture:
                open_game_graphics(launcher, "show26")
                deadline = time.monotonic() + scaled(8)
                while not launcher.evaluate(condition):
                    assert time.monotonic() < deadline, condition
                    time.sleep(0.1)
                launcher.evaluate("document.getElementById('show26-render-row').scrollIntoView({block:'center'})")
                capture(launcher, f"show26-render-{label}")

        expect(launcher.command("set-game-channel", {**game, "channel": "beta"}), True)
        check(first, sum(part["size"] for part in initial["parts"]))
        shot("first-download")
        download(first, [part["name"] for part in initial["parts"]])
        if runnable:
            expect(launcher.command("save-setting", {"key": "playerName", "value": "Fixture_Player"}), True)
            if legacy:
                expect(launcher.command("update-show26-package", {"version": first}), True)
            else:
                payload = {"dump": str(dump), "packageVersion": first}
                write(dump / "eboot.bin", b"refused executable")
                expect(launcher.command("setup-show26", payload)["busy"], True)
                refused = launcher.wait_command("get-show26-setup", lambda value: not value["busy"])
                expect(refused["succeeded"], False)
                expect(refused["prepareDetails"], f"eboot.bin: expected SHA-256 {'a' * 64}, found SHA-256 {'b' * 64}")
                write(dump / "eboot.bin", b"synthetic executable")
                expect(launcher.command("setup-show26", payload)["busy"], True)
                setup = launcher.wait_command("get-show26-setup", lambda value: not value["busy"])
                assert setup["succeeded"], setup
                expect(setup["metadataAcceptances"], ["accepted: sce_sys/param.json differs only in pubtools"])
            wait_for("pending")
            if legacy:
                expect((run / "_sd/save.dat").read_bytes(), b"legacy save")
                expect((cache / "card-art/card.webp").read_bytes(), b"legacy artwork")
                expect((cache / "card-art/card.webp").stat().st_nlink, 1)
            play("online")
            confirmed = wait_for("up-to-date")
            expect(confirmed["installed"], first)
            if legacy:
                expect(confirmed["restore"], legacy)
                assert legacy_run.is_dir()
                expect(launcher.command("restore-show26-package", {"version": legacy}), True)
                expect(wait_for("ready")["installed"], legacy)
                expect((legacy_run / "_sd/save.dat").read_bytes(), b"legacy save")
                expect(launcher.command("update-show26-package", {"version": first}), True)
                wait_for("pending")
                play("online")
                expect(wait_for("up-to-date")["restore"], legacy)
            else:
                expect(launcher.command("fetch-show26-cards")["busy"], True)
                cards = launcher.wait_command("get-show26-cards", lambda value: not value["busy"])
                assert cards["result"] == "complete", cards
            shaders = seed_show26_shader_caches(run)
            if render_scenario:
                expect(render_ready()["sizes"], ["full", "1080p"])
                assert set_render("720p")["message"]
                render_shot("older-package",
                    "!document.getElementById('show26-render-needs').hidden")
                expect(set_render("1080p")["pending"], "1080p")
                expect(render_ready()["value"], "1080p")
                assert "--render-1080p" in json.loads((install / "prepare-args.json").read_bytes())
                expect_show26_shader_caches(shaders, kept=True)
            write(run / "_sd/save.dat", b"save after the first confirmed version")

        shutil.copyfile(directory / "feeds/updated.json", feed_path)
        check(second, changed[0]["size"])
        shot("server-download")
        download(second, [changed[0]["name"]])
        if runnable:
            shot("update")
            if cleanup_fixture:
                journal = json.loads((install / "launcher-selection.json").read_bytes())
                key = journal["current"]["input_key"]
                sized_fixture(install / "prepared" / key / "fixture-prepared.exe", 811)
                sized_fixture(install / "prepared" / ("c" * 64) / "stale.exe", 91)
                sized_fixture(run / "fixture-runtime.dat", 812)
                sized_fixture(cache / "fixture-cache.dat", 454)
                sized_fixture(data / "packages/show26-sets/downloads" / ("b" * 64 + ".zip"), 1300)
                os.link(install / "prepared" / key / "fixture-prepared.exe", run / "shared-prepared.exe")
            expect(launcher.command("update-show26-package", {"version": second}), True)
            pending = wait_for("pending")
            if render_scenario:
                assert "--render-1080p" in json.loads((install / "prepare-args.json").read_bytes())
            expect((pending["installed"], pending["restore"], pending["requiresOnline"]), (first, first, True))
            if cleanup_fixture:
                assert 11_350 * 1024**2 < pending["keptBytes"] < 11_500 * 1024**2, pending
                expect(launcher.command("cleanup-show26"), False)
                assert not pending["canClean"]
                assert all((data / "packages" / f"show26-{version}").is_dir()
                           for version in ("0.1.4", "0.1.5", legacy))
            shot("pending")
            expect_show26_shader_caches(shaders, kept=True)
            play("offline")
            expect(wait_for("pending")["installed"], first)
            control.write_text("fail")
            assert play("online")["message"].startswith("Play failed:")
            expect(wait_for("pending")["restore"], first)
            control.write_text("exit")
            play("online")
            expect((wait_for("pending")["installed"], wait_for("pending")["restore"]), (first, first))
            control.write_text("wait")
            expect(launcher.command("play-show26", {"mode": "online"}), True)
            launcher.wait_command("get-show26-play", lambda value: value["phase"] == "confirming")
            expect(wait_for("confirming")["restore"], first)
            expect(launcher.command("stop-show26-play"), True)
            launcher.wait_command("get-show26-play", lambda value: value["phase"] == "idle")
            expect(wait_for("pending")["installed"], first)
            control.write_text("ready")
            play("online")
            confirmed = wait_for("up-to-date")
            expect((confirmed["installed"], confirmed["restore"]), (second, first))
            if render_scenario:
                expect(render_ready()["experimental"], ["900p", "720p"])
                request_count = len(requests)
                (run / "play-args.json").unlink()
                control.write_text("hold")
                expect(launcher.command("play-show26", {"mode": "offline"}), True)
                launcher.wait_command("get-show26-play", lambda value: value["phase"] == "playing")
                deadline = time.monotonic() + scaled(5)
                while not (run / "play-args.json").is_file():
                    assert time.monotonic() < deadline
                    time.sleep(0.05)
                original = json.loads((install / "selection.json").read_bytes())["input_key"]
                refused = set_render("720p")
                expect((refused["phase"], refused["pending"]), ("running", ""))
                render_shot("running",
                    "/Close MLB The Show 26/.test(document.getElementById('show26-render-result').textContent)")
                expect(json.loads((install / "selection.json").read_bytes())["input_key"], original)
                if capture:
                    (install / "pause-prepare").touch()
                control.write_text("ready")
                launcher.wait_command("get-show26-play", lambda value: value["phase"] == "idle")
                expect(set_render("720p")["pending"], "720p")
                render_shot("preparing",
                    "/Preparing MLB The Show 26/.test(document.getElementById('show26-render-result').textContent)")
                expect(render_ready()["value"], "720p")
                expect_show26_shader_caches(shaders, kept=True)
                (install / "pause-prepare").unlink(missing_ok=True)
                arguments = json.loads((install / "prepare-args.json").read_bytes())
                expect(arguments[0], "--update-in-place")
                expect(arguments[-2:], ["--render-height", "720"])
                assert json.loads((install / "selection.json").read_bytes())["input_key"] != original
                render_shot("720p",
                    "document.getElementById('show26-render-size').value === '720p' && "
                    "!document.getElementById('show26-render-size').disabled")
                for mode in ("online", "offline"):
                    expect(play(mode)["message"], "")
                    expect(json.loads((run / "play-args.json").read_bytes()), ["--render-height", "720", mode])
                expect(launcher.command("verify-show26")["busy"], True)
                verified = launcher.wait_command("get-show26-verify", lambda value: not value["busy"])
                assert "verified" in verified["message"], verified
                expect(json.loads((install / "prepare-args.json").read_bytes())[-2:], ["--render-height", "720"])
                # Emulate a stand-alone Play holding the OS byte-range lock beyond the launcher session.
                with (install / ".install26.lock").open("r+b") as external:
                    msvcrt.locking(external.fileno(), msvcrt.LK_NBLCK, 1)
                    expect(set_render("full")["pending"], "full")
                    time.sleep(1.1)
                    expect(launcher.command("get-show26-render-size")["pending"], "full")
                    expect(json.loads((run / "preview26.json").read_bytes())["inputs"]["render_height"], 720)
                expect(render_ready()["value"], "full")
                expect_show26_shader_caches(shaders, kept=True)
                expect(json.loads((install / "prepare-args.json").read_bytes())[-2:], ["--render-height", "0"])
                expect(play("offline")["message"], "")
                expect(json.loads((run / "play-args.json").read_bytes()), ["offline"])
                expect(set_render("900p")["pending"], "900p")
                expect(render_ready()["value"], "900p")
                expect_show26_shader_caches(shaders, kept=True)
                expect(play("online")["message"], "")
                expect(json.loads((run / "play-args.json").read_bytes()), ["--render-height", "900", "online"])
                expect(len(requests), request_count)
                render_evidence = {"lockedDuringPlay": True, "waitedOnInstallLock": True,
                                   "prepare": arguments, "play": ["--render-height", "720"],
                                   "fullReset": True, "networkRequests": len(requests) - request_count}
            cleanup_evidence = {}
            if cleanup_fixture:
                packages = data / "packages"
                assert not any((packages / f"show26-{version}").exists() for version in ("0.1.4", "0.1.5", legacy))
                assert not (packages / "show26-downloads" / ("a" * 64 + ".zip")).exists()
                assert not (packages / "show26-sets/downloads" / ("b" * 64 + ".zip")).exists()
                assert not (install / "prepared" / ("c" * 64)).exists()
                assert all((packages / "show26-sets" / version).is_dir() for version in (first, second))
                assert (install / "prepared" / key / "fixture-prepared.exe").is_file()
                expect(confirmed["legacyReview"], 0)
                assert confirmed["archivedSaves"] and confirmed["canClean"] and not confirmed["cleanupRetry"], confirmed
                assert 9_250 * 1024**2 < int(confirmed["cleanupNotice"]) < 9_450 * 1024**2, confirmed
                assert 2_000 * 1024**2 < confirmed["keptBytes"] < 2_150 * 1024**2, confirmed
                archive, = list((install / "archive").iterdir())
                archived_files = sorted(path.relative_to(archive).as_posix() for path in archive.rglob("*") if path.is_file())
                expect(archived_files, ["_sd/save.dat", "dd-state.json", "origin.txt", "user/profile.dat"])
                expect((archive / "dd-state.json").read_bytes(), b'{"fixture":"distinct"}')
                expect((archive / "user/profile.dat").read_bytes(), b"distinct user")
                cleanup_evidence = {"pending": pending, "confirmed": confirmed, "archiveFiles": archived_files}
            if legacy:
                assert not legacy_run.exists()
                saved = list((install / "archive").glob(f"{legacy}-*/_sd/save.dat"))
                assert len(saved) == 1 and saved[0].read_bytes() == b"distinct save", saved
                expect((dump / "eboot.bin").read_bytes(), b"synthetic executable")
            shot("confirmed")
            if cleanup_fixture:
                manual_zip = data / "packages/show26-downloads" / ("e" * 64 + ".zip")
                sized_fixture(manual_zip, 5)
                if capture:
                    open_game_updates(launcher, "show26")
                    launcher.evaluate("document.getElementById('settings-cleanup-show26').click()")
                    capture(launcher, "show26-cleanup-confirmation")
                    launcher.evaluate("document.querySelector('#message-box button[data-escape]').click()")
                    assert manual_zip.exists()
                expect(launcher.command("cleanup-show26"), True)
                manual = wait_for("up-to-date")
                assert not manual_zip.exists() and int(manual["cleanupNotice"]) >= 5 * 1024**2, manual
                cleanup_evidence["manual"] = manual
            def refused_with_game_files(command, payload, status, done, request=None):
                """Files where only a link to the game belongs: neither Prepare nor Play may start."""
                started = [install / "prepare-args.json", run / "play-args.json"]
                for held in (run / "app0/PS5", install / "prepared" / ("d" * 64) / "app0/BOOT",
                             install / "prepared/.switch/old/run/app0/FRONTEND/STATS"):
                    write(held / "only-copy.bin", b"the player's own file")
                    for path in started:
                        path.unlink(missing_ok=True)
                    selected = (install / "selection.json").read_bytes()
                    answer = launcher.command(command, payload)
                    assert answer is True or answer["busy"], answer
                    reply = launcher.wait_command(status, done, *([request] if request else []))
                    expect((reply["code"], Path(reply["path"])), ("show26.gameFilesInside", held))
                    assert not any(path.exists() for path in started), command
                    expect((held / "only-copy.bin").read_bytes(), b"the player's own file")
                    expect((install / "selection.json").read_bytes(), selected)
                    shutil.rmtree(held)
                shutil.rmtree(install / "prepared" / ("d" * 64))
                shutil.rmtree(install / "prepared/.switch")

            if render_scenario:
                refused_with_game_files("play-show26", {"mode": "offline"}, "get-show26-play",
                                        lambda value: value["phase"] == "idle")
                refused_with_game_files("setup-show26", {"dump": str(dump)}, "get-show26-setup",
                                        lambda value: not value["busy"])
                refused_with_game_files("restore-show26-package", {"version": first}, "get-game-channel",
                                        lambda value: value["phase"] == "error", game)
                # An empty folder left of a link, and a real link, are no reason to stop.
                (run / "app0/PS5").mkdir(parents=True)
                expect(play("offline")["message"], "")
                (run / "app0/PS5").rmdir()
                result = subprocess.run(["cmd.exe", "/d", "/c", "mklink", "/J", str(run / "app0/PS5"), str(dump)],
                                        capture_output=True, text=True, creationflags=subprocess.CREATE_NO_WINDOW)
                assert not result.returncode, result.stderr
                expect(play("offline")["message"], "")
                (run / "app0/PS5").rmdir()
                expect((dump / "eboot.bin").read_bytes(), b"synthetic executable")
            expect(launcher.command("restore-show26-package", {"version": first}), True)
            expect(wait_for("ready")["installed"], first)
            if render_scenario:
                refused_with_game_files("update-show26-package", {"version": second}, "get-game-channel",
                                        lambda value: value["phase"] == "error", game)
                expect(launcher.command("get-game-channel", game)["installed"], first)
            # Both fixture packages use the same cache-aware Prepare, including a fallback to full size.
            expect_show26_shader_caches(shaders, kept=True)
            expect((run / "_sd/save.dat").read_bytes(), b"save after the first confirmed version")
            expect((cache / "card-art/card.webp").read_bytes(), b"legacy artwork" if legacy else b"cached artwork")
            expect(launcher.command("verify-show26")["busy"], True)
            verified = launcher.wait_command("get-show26-verify", lambda value: not value["busy"])
            assert "verified" in verified["message"], verified
            if render_scenario:
                expect(render_ready()["value"], "900p")
                expect(play("offline")["message"], "")
                expect(json.loads((run / "play-args.json").read_bytes()), ["offline"])
            if cleanup_fixture:
                cleanup_evidence["restored"] = first
                cleanup_evidence["verified"] = verified["message"]
                return cleanup_evidence
        else:
            for version in (first, second):
                assembled = data / "packages/show26-sets" / version
                expect((assembled / "set.json").read_bytes(), (assets / f"v{version}/set.json").read_bytes())
                descriptor = json.loads((assembled / "show26-package.json").read_bytes())
                expect(descriptor["version"], version)
                assert "show26-package.json" in (assembled / "SHA256SUMS.txt").read_text()
        if not capture:
            assert not visible_windows(launcher.pid)
    return {"versions": [first, second], "zipRequests": downloaded, "changedBytes": changed[0]["size"],
            "assembly": True, "simulatedReadiness": runnable, "cardsKept": runnable, "restored": runnable,
            "serverUpdateKeptShaderCaches": runnable, "rollbackKeptShaderCaches": runnable,
            "migrated": legacy, "archivedDistinctSave": bool(legacy), "renderSize": render_evidence}


def show26_card_import(work, exe, env, name, *, capture=None):
    """Run contract, silent and failing card imports without running Play."""
    instance = f"{name}-s26cards"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    root = work / "show26-cards"
    dump, legacy, reporting = root / "app0", root / "package-0.1.5", root / "package-0.1.6"
    failure_flag = root / "fail-card-import"
    art = legacy / "server/content/PPSA30630/card-art"
    write(dump / "eboot.bin", b"Synthetic fixture")
    write(dump / "sce_sys/param.json", b'{"titleId":"PPSA30630","contentVersion":"01.018.000"}')
    write(art / "existing.png", b"Cached before the fixture import")
    files = {
        "tools/play26.py": b"raise AssertionError('Play must not run in the card fixture')\n",
        "tools/prepare26.py": b"""import json
import os
from pathlib import Path
import random
import re
import runpy
import sys
import time

app0, run = (Path(arg) for arg in sys.argv[1:3])
content = Path(__file__).resolve().parents[1] / 'server/content/PPSA30630'
catalogue = Path('cards/items-mlb_card.json')
args = sys.argv[3:]

def save_cards(first, last):
    (content / catalogue).parent.mkdir(parents=True, exist_ok=True)
    (content / catalogue).write_text('[{"uuid":"00000000000000000000000000000001"}]')
    textures = run / 'card-art'
    textures.mkdir(exist_ok=True)
    for index in range(first, last):
        (textures / f'{index:032x}.zip').write_bytes(b'Stand-in texture')

if args == ['--fetch-card-art']:
    if Path(os.environ['LAUNCHER_FIXTURE_SHOW26_CARD_FAILURE']).exists():
        sys.exit('Prepare failed: fixture card download')
    if REPORT_PROGRESS:
        for page in range(1, 4):
            print(f'import: page {page}/3', flush=True)
            time.sleep(0.45)
        print('import: reused 1 pictures', flush=True)
        print('import: pictures 0/8 0 bytes', flush=True)
        time.sleep(0.45)
        for done in range(1, 9):
            print(f'import: pictures {done}/8 {done * 4096} bytes', flush=True)
            time.sleep(0.45)
        save_cards(CARRIED_PICTURES, CARRIED_PICTURES + 8)
        print('import: done 42 cards', flush=True)
    else:
        art = Path(__file__).resolve().parents[1] / 'server/content/PPSA30630/card-art'
        (art / 'existing.png').write_bytes(b'Replacement is already counted at task start')
        for first, last in ((0, 8), (8, 15)):
            for index in range(first, last):
                (art / f'fixture-{index}.jpg').write_bytes(b'Picture fixture')
            time.sleep(2)
        save_cards(0, CARRIED_PICTURES)
    sys.exit(0)
run.mkdir(parents=True, exist_ok=True)
if args:
    assert len(args) == 2 and args[0] == '--carry-from'
    source = Path(args[1])
    previous = source.parents[1] / 'server/content/PPSA30630' / catalogue
    assert previous.is_file()
    assert len(list((source / 'card-art').glob('*.zip'))) == CARRIED_PICTURES
    save_cards(0, CARRIED_PICTURES)
    (run / 'carry-over.json').write_text('{"result":"ok"}')
(run / 'preview26.json').write_text(json.dumps({'inputs': {
    'dump': str(app0), 'title': 'PPSA30630', 'version': '01.018.000', 'h2h': False}}))
for image in ('app.exe', 'app-online.exe'):
    (run / image).write_text('Stand-in. Never executed.')
""",
        **{f"server/{path}": b"# Fixture\n" for path in
           ("card_import26.py", "card_art26.py", "card_art_runtime.py")}
    }
    carried_pictures = 3374 if capture else 16
    for version, package, contract in (("0.1.5", legacy, b"False"), ("0.1.6", reporting, b"True")):
        members = dict(files)
        members["tools/prepare26.py"] = (files["tools/prepare26.py"].replace(b"REPORT_PROGRESS", contract)
                                        .replace(b"CARRIED_PICTURES", str(carried_pictures).encode()))
        for path, content in show26_package_members(members, version, carry=package == reporting).items():
            write(package / path, content)

    cdp, feed, _ = available_ports()
    run_env = dict(env, LAUNCHER_FIXTURE_PORT=str(feed), LAUNCHER_FIXTURE_SHOW26_CARD_FAILURE=str(failure_flag))
    flags = ("-fixture-capture-window",) if capture else ()
    with session(instance, cdp, exe, run_env, flags=flags) as launcher:
        def shown(expression):
            return launcher.wait_command("get-show26-cards", lambda _: launcher.evaluate(
                "(() => { const $ = id => document.getElementById(id); return !!(" + expression + "); })()"))

        def start():
            shown("!$('show26-fetch-cards').disabled")
            return confirm_card_download(launcher, "show26-fetch-cards")

        def shot(label):
            if capture:
                launcher.evaluate("document.getElementById('cards-panel').scrollIntoView({block: 'center'})")
                capture(launcher, label)

        def setup(package, version):
            expect(launcher.command("setup-show26", {
                "dump": str(dump), "runtime": str(package)})["busy"], True)
            result = launcher.wait_command("get-show26-setup", lambda state: not state["busy"])
            assert result["succeeded"], result
            expect(launcher.command("get-show26")["runtimeVersion"], version)
            launcher.evaluate("document.getElementById('show26').click()")
            shown("!$('show26-cards-panel').hidden && !$('show26-fetch-cards').disabled")

        setup(legacy, "0.1.5")
        expect(launcher.command("get-show26")["cardContent"], {"catalogue": False, "pictures": 0})
        shown("$('show26-cards-status').hidden")
        notice = start()
        assert "30 minutes or more" in notice and "continues" not in notice, notice
        shown("!$('show26-cancel-cards').hidden && !$('show26-cancel-cards').disabled")
        launcher.evaluate("document.getElementById('show26-cancel-cards').click()")
        shown("/card download was canceled/i.test($('show26-cards-result').textContent) && "
              "$('show26-cancel-cards').hidden && !$('show26-fetch-cards').disabled")
        assert start(), "A canceled first download still needs confirmation."
        shown("/Pictures saved: 8 · Elapsed 0:0[1-3]/.test($('show26-cards-fallback').textContent) && "
              "$('show26-cards-pictures-row').hidden && $('show26-cards-progress-row').hidden")
        shot("show26-silent")
        shown("/Pictures saved: 15 · Elapsed/.test($('show26-cards-fallback').textContent)")
        shown("$('show26-cards-fallback').hidden && !$('show26-fetch-cards').disabled && "
              f"$('show26-cards-status').textContent === 'Card data and pictures are ready ({carried_pictures:,} pictures).'")
        assert "cards" not in launcher.command("get-show26-cards")

        setup(reporting, "0.1.6")
        expect(launcher.command("get-show26")["cardContent"], {"catalogue": True, "pictures": carried_pictures})
        shown(f"$('show26-cards-status').textContent === 'Card data and pictures are ready ({carried_pictures:,} pictures).'")
        shot("show26-carried-cards")
        expect(start(), "")
        shown("/Page [12] of 3/.test($('show26-cards-progress-text').textContent) && "
              "!$('show26-cards-progress-row').hidden && $('show26-cards-fallback').hidden")
        shown("!$('show26-cards-pictures-row').hidden && $('show26-cards-pictures').max === 8 && "
              "$('show26-cards-pictures').value >= 3 && $('show26-cards-fallback').hidden")
        shot("show26-contract")
        shown(f"/{carried_pictures + 8:,} pictures/.test($('show26-cards-status').textContent) && "
              "$('show26-cards-pictures-row').hidden")
        expect(launcher.command("get-show26-cards")["cards"], 42)

        failure_flag.touch()
        expect(start(), "")
        shown("/Prepare failed: fixture card download/.test($('show26-cards-result').textContent)")
        failed = launcher.command("get-show26-cards")
        expect(failed["result"], "failed")
        expect(launcher.command("get-show26")["cardContent"], {"catalogue": True, "pictures": carried_pictures + 8})
        assert "fixture card download" in Path(failed["log"]).read_text(), failed
        assert capture or not visible_windows(launcher.pid)
    evidence = {"contractVersion": "0.1.6", "contractCards": 42, "silentVersion": "0.1.5", "silentPictureCounts": [8, 15],
                "carriedPictures": carried_pictures, "existingPictureExcluded": True, "failureLog": failed["log"]}
    if not capture:
        evidence["managed"] = show26_card_completion(exe, env, name, dump)
    return evidence


def show26_card_completion(exe, env, name, dump):
    """Check both completion messages in a managed install through the live Cards panel."""
    instance = name + "-s26cardrecord"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    version = "0.1.9"
    fixture, _ = show26_part_feed(version, b"synthetic runtime", runnable=True)
    game = {"game": "show26"}
    button = "show26-fetch-cards"
    status = "document.getElementById('show26-cards-status')"
    control = dump.parent / "managed-card-play-mode.txt"
    control.write_text("ready", encoding="ascii")
    lines = []
    layouts = {}
    with game_feed(fixture, tag_prefix="") as (port, _), session(
            instance, available_ports()[0], exe, dict(env, LAUNCHER_FIXTURE_PORT=str(port),
                LAUNCHER_FIXTURE_SHOW26_PLAY=str(control))) as launcher:
        expect(launcher.command("check-game-channel", game), True)
        launcher.wait_command("get-game-channel", lambda value: value["phase"] == "available" and not value["busy"], game)
        expect(launcher.command("download-game-channel", {**game, "version": version}), True)
        launcher.wait_command("get-game-channel", lambda value: value["phase"] == "ready", game)
        expect(launcher.command("setup-show26", {"dump": str(dump), "packageVersion": version})["busy"], True)
        result = launcher.wait_command("get-show26-setup", lambda value: not value["busy"])
        assert result["succeeded"], result
        launcher.evaluate("document.getElementById('show26').click()")
        launcher.evaluate("window.__cardsPage = true")
        for changed, template in [(True, "Imported 3,633 cards on {} (1 picture)"),
                                  (False, "Checked on {}: up to date")]:
            before = datetime.now()
            launcher.wait_command("get-show26", lambda _: not launcher.evaluate(
                f"document.getElementById('{button}').disabled"))
            notice = confirm_card_download(launcher, button)
            expect(bool(notice), changed)
            deadline = time.monotonic() + scaled(12)
            while True:
                line = launcher.evaluate(f"{status}.textContent")
                dates = {f"{dt.day} {dt:%b %Y}" for dt in (before, datetime.now())}
                if any(line == template.format(date) for date in dates):
                    break
                assert time.monotonic() < deadline, (line, template, sorted(dates), launcher.command("get-show26-cards"))
                time.sleep(0.1)
            lines.append(line)
            report = launcher.command("get-show26")["cardContent"]["import"]
            expect((report["cards"], report["changed"]), (3633, changed))
            expect(launcher.evaluate("window.__cardsPage"), True)
            if changed:
                # Exercise a narrow panel in the fixture page, with no desktop resizing.
                launcher.evaluate(f"{status}.parentElement.style.maxWidth = '210px'")
                for language, prefix in (("en", "Imported "), ("fr", "3\u202f633 cartes importées "),
                                         ("es", "Se importaron "), ("ru", "Импортировано карточек: ")):
                    launcher.evaluate(f"""(() => {{ const el = document.getElementById('language');
                        el.value = '{language}'; el.dispatchEvent(new Event('change')); }})()""")
                    launcher.wait_command("get-show26", lambda _: launcher.evaluate(
                        f"{status}.textContent.startsWith({json.dumps(prefix)})"))
                    layout = json.loads(launcher.evaluate(f"""JSON.stringify((() => {{
                        const line = {status};
                        const range = document.createRange();
                        range.selectNodeContents(line);
                        return {{widest: Math.max(...Array.from(range.getClientRects(), row => row.width)),
                                width: line.clientWidth, height: line.clientHeight, scrollHeight: line.scrollHeight}};
                    }})())"""))
                    assert 0 < layout["widest"] <= layout["width"], (language, layout)
                    assert 0 < layout["scrollHeight"] <= layout["height"], (language, layout)
                    layouts[language] = layout
                launcher.evaluate("""(() => { const el = document.getElementById('language');
                    el.value = 'en'; el.dispatchEvent(new Event('change')); })()""")
                launcher.wait_command("get-show26", lambda _: launcher.evaluate(f"{status}.textContent.startsWith('Imported ')"))
        assert not visible_windows(launcher.pid)
    return {"lines": lines, "layouts": layouts}


def show26_card_checks(work, exe, env, name, *, capture=None):
    """Check a capability-aware managed install without running Play."""
    instance = name + "-s26checks"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    dump = work / "app0"
    write(dump / "eboot.bin", b"Synthetic fixture")
    write(dump / "sce_sys/param.json", b'{"titleId":"PPSA30630","contentVersion":"01.018.000"}')
    control = work / "card-check.txt"
    install = data / "data/games/show26"
    version = "0.1.18"
    fixture, _ = show26_part_feed(version, b"synthetic runtime", runnable=True, card_checks=True)
    cases = {}

    def mode(value):
        control.write_text(value, encoding="ascii")

    def wait(launcher, expression, timeout=20):
        launcher.wait_command("get-show26", lambda _: launcher.evaluate(
            "(() => { const $ = id => document.getElementById(id); return !!(" + expression + "); })()"), timeout=timeout)

    def click(launcher, button):
        wait(launcher, f"!$('{button}').disabled && !$('{button}').hidden")
        launcher.evaluate(f"document.getElementById('{button}').click()")

    def finished(launcher, command, *, timeout=20):
        return launcher.wait_command(command, lambda value: not value["busy"], timeout=timeout)

    def card_state(launcher):
        return launcher.command("get-show26")["cardContent"]["state"]

    def verify(launcher, scenario, expect_result="checked"):
        mode(scenario)
        click(launcher, "show26-verify-cards")
        result = finished(launcher, "get-show26-card-verify")
        expect(result["result"], expect_result)
        cases[scenario] = result.get("check", {}).get("pictures", result["result"])
        wait(launcher, "!$('show26-verify-cards').disabled")
        return result

    def staged_download(launcher, scenario):
        mode(scenario)
        assert launcher.command("fetch-show26-cards")["busy"]
        launcher.wait_command("get-show26-cards", lambda result: result.get("page") == 1)

    def page(launcher):
        launcher.evaluate("document.getElementById('show26').click()")
        wait(launcher, "!$('show26-cards-panel').hidden")

    game = {"game": "show26"}
    flags = ("-fixture-capture-window",) if capture else ()
    with game_feed(fixture, tag_prefix="") as (port, _):
        run_env = dict(env, LAUNCHER_FIXTURE_PORT=str(port))
        mode("complete")
        with session(instance, available_ports()[0], exe, run_env, flags=flags) as launcher:
            expect(launcher.command("check-game-channel", game), True)
            launcher.wait_command("get-game-channel", lambda value: value["phase"] == "available" and not value["busy"], game)
            expect(launcher.command("download-game-channel", {**game, "version": version}), True)
            launcher.wait_command("get-game-channel", lambda value: value["phase"] == "ready", game)
            assert launcher.command("setup-show26", {"dump": str(dump), "packageVersion": version})["busy"]
            assert finished(launcher, "get-show26-setup")["succeeded"]
            launcher.wait_command("get-show26", lambda s: s["cardChecks"])
            page(launcher)
            wait(launcher, "$('show26-verify-cards').hidden")
            for language in (("en", "fr", "es", "ru") if capture else ("en",)):
                launcher.evaluate(f"""(() => {{ const el = document.getElementById('language');
                    el.value = '{language}'; el.dispatchEvent(new Event('change')); }})()""")
                wait(launcher, f"document.documentElement.lang === '{language}'")
                click(launcher, "show26-fetch-cards")
                wait(launcher, "document.querySelector('#message-box').classList.contains('visible')")
                text = launcher.evaluate("document.querySelector('.mb-content').textContent")
                if language == "en":
                    assert "whole card list" in text and not re.search(r"\d+ minutes", text), text
                if capture and language in ("en", "fr"):
                    capture(launcher, f"first-{language}-960", (960, 600))
                if capture:
                    assert launcher.evaluate("""(() => {
                        const box = document.querySelector('.mb-content').getBoundingClientRect();
                        const buttons = document.querySelector('.mb-buttons').getBoundingClientRect();
                        return box.left >= 0 && box.right <= innerWidth && box.top >= 0 && buttons.bottom <= innerHeight;
                    })()"""), language
                launcher.evaluate("window.FocusNav.press('Escape', 'pad')")
                wait(launcher, "!document.querySelector('#message-box').classList.contains('visible')")
            selection_path = install / "selection.json"
            mismatched = json.loads(selection_path.read_bytes())
            mismatched["input_key"] = "0" * 64
            selection_path.write_text(json.dumps(mismatched), encoding="utf-8")
            assert launcher.command("fetch-show26-cards")["busy"]
            expect(finished(launcher, "get-show26-cards")["result"], "complete")
            assert json.loads(selection_path.read_bytes())["input_key"] != mismatched["input_key"]
            page(launcher)
            expect(card_state(launcher), "complete")
            selection = (install / "selection.json").read_bytes()
            launch_selection = (install / "launcher-selection.json").read_bytes()

            for scenario, option in (("none", 0), ("new", 1)):
                for language in (("en", "fr") if capture else ("en",)):
                    launcher.evaluate(f"""(() => {{ const el = document.getElementById('language');
                        el.value = '{language}'; el.dispatchEvent(new Event('change')); }})()""")
                    wait(launcher, f"document.documentElement.lang === '{language}'")
                    mode(scenario)
                    click(launcher, "show26-fetch-cards")
                    wait(launcher, "document.querySelector('#message-box').classList.contains('visible')")
                    assert not launcher.command("get-show26-cards")["busy"]
                    if capture:
                        for size in ((1480, 930), (960, 600)):
                            capture(launcher, f"{scenario}-{language}-{size[0]}", size)
                    expect(launcher.evaluate(
                        "Array.from(document.querySelectorAll('#message-box .mb-buttons button'))"
                        ".findIndex(button => button.hasAttribute('data-escape'))"), option)
                    launcher.evaluate("window.FocusNav.press('Escape', 'pad')")
                    wait(launcher, "document.activeElement === $('show26-fetch-cards')")
                    expect(launcher.command("get-show26-cards")["result"], "complete")
            if capture:
                return {"questions": 2, "languages": 2, "sizes": 2}

            for scenario in ("complete", "missing", "missing-many", "damaged", "mixed", "truncated", "list-missing", "textures"):
                result = verify(launcher, scenario)
                expect(result["canRepair"], scenario == "textures")
                if scenario == "truncated":
                    expect(len(result["check"]["items"]), 200)
                    expect(result["check"]["items_truncated"], True)
                if scenario == "missing":
                    wait(launcher, "document.activeElement === $('show26-card-details')")
                    launcher.evaluate("window.FocusNav.press('Enter', 'key')")
                    wait(launcher, "$('show26-card-items').textContent.includes('<b>Fixture 1</b>') && "
                         "!$('show26-card-items').hidden && !$('show26-card-items').querySelector('b')")
                    tree = launcher.call("Accessibility.getFullAXTree")["nodes"]
                    assert any(node.get("role", {}).get("value") == "status" and
                               any(p["name"] == "live" and p["value"].get("value") == "polite"
                                   for p in node.get("properties", [])) for node in tree)
                    assert any("<b>Fixture 1</b>" in node.get("name", {}).get("value", "") for node in tree)
            for scenario in ("error", "wrong-exit", "garbage", "blank", "oversize", "schema"):
                verify(launcher, scenario, "failed")
                wait(launcher, "$('show26-cards-result').textContent === 'The check didn’t finish.'")
            verify(launcher, "complete")
            expect((install / "selection.json").read_bytes(), selection)
            expect((install / "launcher-selection.json").read_bytes(), launch_selection)

            mode("cancel")
            click(launcher, "show26-fetch-cards")
            launcher.wait_command("get-show26-card-check", lambda result: result["busy"])
            expect(launcher.command("get-show26-play")["phase"], "idle")
            click(launcher, "show26-cancel-cards")
            expect(finished(launcher, "get-show26-card-check")["result"], "canceled")
            expect(card_state(launcher), "complete")

            mode("hang")
            click(launcher, "show26-fetch-cards")
            started = time.monotonic()
            launcher.wait_command("get-show26-card-check", lambda result: result["busy"])
            expect(finished(launcher, "get-show26-card-check", timeout=75)["result"], "failed")
            cases["deadlineSeconds"] = round(time.monotonic() - started, 1)
            assert 55 <= cases["deadlineSeconds"] <= 70, cases
            assert not launcher.command("get-show26-cards")["busy"]
            wait(launcher, "$('show26-cancel-cards').hidden")

            mode("list-fail")
            assert launcher.command("fetch-show26-cards")["busy"]
            failed = finished(launcher, "get-show26-cards")
            expect((failed["code"], failed["message"]),
                   ("listFailed", "Prepare failed: The website did not send its card list (error 503)."))
            expect(card_state(launcher), "complete")
            staged_download(launcher, "stop-list")
            expect(launcher.command("cancel-show26-cards"), True)
            expect(finished(launcher, "get-show26-cards")["result"], "canceled")
            expect(card_state(launcher), "complete")
            staged_download(launcher, "stop-pictures")
            launcher.wait_command("get-show26-cards", lambda result: result.get("pictureTotal") == 2)
            expect(launcher.command("cancel-show26-cards"), True)
            expect(finished(launcher, "get-show26-cards")["result"], "canceled")
            expect(card_state(launcher), "incomplete")
            page(launcher)
            verify(launcher, "complete")
            expect(card_state(launcher), "complete")
            assert launcher.command("setup-show26", {"dump": str(dump), "packageVersion": version})["busy"]
            assert finished(launcher, "get-show26-setup")["succeeded"]
            expect(card_state(launcher), "unknown")
            page(launcher)
            verify(launcher, "complete")
            staged_download(launcher, "stop-pictures")
            launcher.wait_command("get-show26-cards", lambda result: result.get("pictureTotal") == 2)
            assert (install / "launcher-card-state.txt").read_text().endswith("incomplete\n")
            assert not visible_windows(launcher.pid)
            expect(launcher.process.pid, launcher.pid)
            launcher.process.kill()
            launcher.process.wait(timeout=10)

        with session(instance, available_ports()[0], exe, run_env, flags=("-offline",)) as launcher:
            launcher.wait_command("get-show26", lambda s: s["cardChecks"])
            page(launcher)
            expect(card_state(launcher), "incomplete")
            wait(launcher, "$('show26-fetch-cards').disabled && !$('show26-verify-cards').disabled")
            result = verify(launcher, "textures")
            assert result["canRepair"], result
            click(launcher, "show26-card-repair")
            result = finished(launcher, "get-show26-card-repair")
            expect(result["check"]["prepared"], "ok")
            expect(card_state(launcher), "complete")
            assert not visible_windows(launcher.pid)
    return dict(cases, interruptedLauncherPersisted=True, listFailureRestored=True, repairVerifiedOffline=True,
                mismatchedSelectionRecovered=True,
                selectionUnchangedByChecks=True, setupAgainClearedState=True,
                keyboardDetails=True, controllerCancel=True, accessibilityTree=True)


def show26_tile(work, exe, env, name, *, capture=None, capture_imports_only=False):
    """Exercise automatic Show 26 Setup against a loopback feed with stand-in packages."""
    instance = f"{name}-26"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    package = work / "Show 26 preview package"
    dump = work / "PS5 app0 fixture"
    write(dump / "eboot.bin", b"fixture app0\n")
    executable = dump / "eboot.bin"
    files = {
        "tools/prepare26.py": br"""import hashlib
import json
import os
from pathlib import Path
import random
import re
import runpy
import sys

assert 'BB_USER_NAME' not in os.environ
app0, output = (Path(arg) for arg in sys.argv[1:3])
carry = sys.argv[3:]
render_inputs = {}
if '--render-1080p' in carry:
    carry.remove('--render-1080p')
    render_inputs['render_1080p'] = True
if '--render-height' in carry:
    index = carry.index('--render-height')
    render_inputs['render_height'] = int(carry[index + 1])
    del carry[index:index+2]
mode = (app0 / 'eboot.bin').read_text().strip()
profile = 'C:' + r'\Users\Fixture Person'
errors = {
    'wrong title': 'expected title PPSA30630 version 01.018.000 in app0/sce_sys/param.json',
    'wrong version': 'expected title PPSA30630 version 01.018.000 in app0/sce_sys/param.json',
    'wrong executable': 'eboot.bin SHA-256 does not match the supported dump',
    'log only': 'the relinker refused ' + profile + r'\Games\app0',
}
if mode in ('wrong executable', 'log only'):
    output.mkdir(parents=True, exist_ok=True)
    log = '[relink input] eboot.bin SHA-256 ' + 'c' * 64 + ' in ' + profile + r'\Games\app0\eboot.bin'
    (output / 'prepare.log').write_text(('early preparation output\n' * 500) + log + '\n', encoding='utf-8')
if mode == 'wrong executable':
    print('eboot.bin: expected SHA-256 ' + 'a' * 64 + ', found SHA-256 ' + 'b' * 64, file=sys.stderr)
    print('sce_module/fixture.prx: expected SHA-256 ' + 'd' * 64 + ', file missing', file=sys.stderr)
    print('accepted: sce_sys/param.json differs only in pubtools', file=sys.stderr)
if mode in errors:
    sys.exit('Prepare failed: ' + errors[mode])
if carry:
    option, previous = carry
    assert option == '--carry-from'
    control = app0.parent / 'show26-carry-mode.txt'
    mode = control.read_text() if control.exists() else 'ok'
    if mode == 'exit':
        sys.exit('Prepare failed: stand-in save copy failed')
output.mkdir(parents=True, exist_ok=True)
(output / 'preview26.json').write_text(json.dumps({'inputs': {
    'dump': str(app0), 'title': 'PPSA30630', 'version': '01.018.000', 'h2h': False,
    **render_inputs,
    'dump_metadata': {'sce_sys/param.json': {
        'sha256': hashlib.sha256((app0 / 'sce_sys/param.json').read_bytes()).hexdigest(),
        'acceptance': 'accepted: sce_sys/param.json differs only in pubtools'}}}}))
for image in ('app.exe', 'app-online.exe'):
    (output / image).write_text('Stand-in. Never executed.')
if carry:
    (output / 'save.txt').write_bytes((Path(previous) / 'save.txt').read_bytes())
    (output / 'carry-over.json').write_text(json.dumps({'result': mode}))
""",
        "tools/play26.py": b"""import json
import os
from pathlib import Path
import random
import re
import runpy
import sys
import time

args = sys.argv[1:]
if args == ['--capabilities']:
    manifest = Path(__file__).resolve().parents[1] / 'show26-package.json'
    hold = manifest.parent / 'out/hold-render-probe'
    while hold.exists():
        time.sleep(0.05)
    if json.loads(manifest.read_bytes()).get('carry_over'):
        print(json.dumps({'schema': 1, 'render_sizes': ['full', '1080p', '900p', '720p'],
                          'experimental_render_sizes': ['900p', '720p']}))
        sys.exit(0)
    print('play26.py: error: unrecognized arguments: --capabilities', file=sys.stderr)
    sys.exit(2)
check = args[0] == '--dry-run'
switch, run, *flags, mode = args[1:] if check else args
assert switch == '--run' and mode in ('offline', 'online')
inputs = json.loads((Path(run) / 'preview26.json').read_bytes())['inputs']
if inputs.get('render_1080p'):
    assert flags == ['--render-1080p']
elif inputs.get('render_height'):
    assert flags == ['--render-height', str(inputs['render_height'])]
else:
    assert not flags
if check:
    image = Path(run) / ('app-online.exe' if mode == 'online' else 'app.exe')
    if image.read_text() != 'Stand-in. Never executed.':
        sys.exit('Play failed: prepared image changed')
else:
    (Path(run) / (mode + '.json')).write_text(json.dumps({
        'args': args, 'playerName': os.environ.get('BB_USER_NAME'),
        'fullscreen': os.environ.get('ANYPS5_FULLSCREEN')}))
""",
    }

    def release(version, carry=False):
        with BytesIO() as stream:
            with ZipFile(stream, "w", ZIP_DEFLATED) as archive:
                for path, content in show26_package_members(files, version, carry).items():
                    archive.writestr(path, content)
            payload = stream.getvalue()
        zip_name = f"show26-pc-{version}.zip"
        manifest = {"schema": 1, "game": "show26", "version": version,
                    "channel": "beta" if "-" in version else "stable", "min_launcher": "1.2.1",
                    "package": {"name": zip_name, "size": len(payload), "sha256": hashlib.sha256(payload).hexdigest()}}
        return {"show26-set.json": json.dumps(manifest).encode(), zip_name: payload}

    stable, beta = "0.1.4", "0.1.5-beta.1"
    for path, content in show26_package_members(files, "0.1.3").items():
        write(package / path, content)
    source = SimpleNamespace(repo="ChronoRixun/show26-pc", sets={stable: release(stable), beta: release(beta, carry=True), "9.9.9": {}},
                             tampered={})
    port = available_ports()[0]
    cache = data / "packages"
    stable_dir = cache / f"show26-{stable}"
    stable_zip = f"show26-pc-{stable}.zip"

    def prepared_stable_runs():
        return [receipt.parent for receipt in (stable_dir / "out").glob("*/preview26.json")]

    metadata = dump / "sce_sys/param.json"
    write(metadata, json.dumps({"titleId": "PPSA30630", "contentVersion": "01.018.000"}).encode())
    original_dump = tree_digest(dump)
    game = {"game": "show26"}

    def page(launcher, expression):
        launcher.wait_command("get-games", lambda _: launcher.evaluate(expression))

    def click(launcher, element):
        launcher.evaluate(f"document.getElementById({json.dumps(element)}).click()")

    def wait_setup(launcher, success):
        state = launcher.wait_command("get-show26-setup", lambda state: not state["busy"])
        expect(state["succeeded"], success)
        page(launcher, "!document.getElementById('setup-progress').hidden && "
             "!document.getElementById('setup-failure-actions').hidden && "
             f"!document.getElementById('{('setup-done' if success else 'setup-retry')}').hidden")
        return state

    def settings(launcher, phase):
        open_game_updates(launcher, "show26")
        state = launcher.wait_command("get-game-channel", lambda state: state["phase"] == phase, game)
        launcher.evaluate("window.GameChannelView.reread()")
        launcher.evaluate("document.querySelector('.page:not([hidden]) [data-game-group=show26]').scrollIntoView()")
        return state

    def shot(launcher, label):
        if capture:
            capture(launcher, label)

    with game_feed(source, tag_prefix="", zip_chunk_delay=0.15 if capture else 0.05) as (feed, requests):
        run_env = {key: value for key, value in env.items() if key.upper() != "BB_USER_NAME"}
        run_env["LAUNCHER_FIXTURE_PORT"] = str(feed)
        # The launcher's Fullscreen setting must replace a value it inherited.
        run_env["ANYPS5_FULLSCREEN"] = "1"
        flags = ("-fixture-capture-window",) if capture else ()
        with session(instance, port, exe, run_env, flags=flags) as launcher:
            shown = launcher.command("get-games")
            expect([tile["key"] for tile in shown], SHOWN_TILES)
            show26 = next(tile for tile in shown if tile["key"] == "show26")
            expect((show26["titleId"], show26["features"]["versus"]), ("PPSA30630", False))
            expect(show26["art"], {"card": "show26-card.png", "banner": "show23-banner.png", "thumb": "show26-thumb.png"})
            page(launcher, "!!document.querySelector('#show26 img')")
            expect(launcher.command("get-show26")["setUp"], False)
            # The test data root includes this checkout's path. Warn exactly when it passes the same
            # 80-character limit, and name the folder that holds show-pc.exe (portable data is beside it).
            root = str(data)
            deep = launcher.command("get-show26").get("deepFolder")
            if len(root) > 80:
                expect(deep, {"path": str(data.parent), "length": len(root), "limit": 80})
            else:
                expect(deep, None)
            # The page listens for the click once it has read every game.
            launcher.evaluate("window.GameChannelView.ready")
            click(launcher, "settings")
            click(launcher, "check-parts")
            available = settings(launcher, "available")
            expect(available["latest"], stable)
            expect(available["missing"], len(source.sets[stable][stable_zip]))

            click(launcher, "show26")
            page(launcher, "document.getElementById('hero-title').textContent === 'MLB The Show 26'")
            click(launcher, "setup-open")
            page(launcher, "!document.getElementById('show26-setup-picker').hidden")
            shot(launcher, "setup")
            launcher.evaluate(f"""(() => {{
                const selected = {json.dumps([str(dump), str(package)])};
                const native = window.executeCommand;
                window.executeCommand = (name, payload) => {{
                    if (name === 'browse-folder') return Promise.resolve(selected.shift());
                    if (name === 'copy-to-clipboard') {{
                        window.copiedSetupDetails = payload.text;
                        return Promise.resolve({{success: true}});
                    }}
                    return native(name, payload);
                }};
            }})()""")
            click(launcher, "show26-dump-pick")
            page(launcher, "!document.getElementById('show26-setup-start').disabled")
            launcher.evaluate("document.getElementById('show26-advanced').open = true")
            click(launcher, "show26-runtime-pick")
            page(launcher, f"document.getElementById('show26-runtime-path').value === {json.dumps(str(package))}")
            shot(launcher, "advanced")
            click(launcher, "show26-runtime-clear")
            launcher.evaluate("document.getElementById('show26-advanced').open = false")

            refusals = []
            for title, version in (("OTHER", "01.018.000"), ("PPSA30630", "01.001.000")):
                metadata.write_text(json.dumps({"titleId": title, "contentVersion": version}))
                click(launcher, "show26-setup-start")
                stopped = wait_setup(launcher, False)
                expect(stopped["step"], 0)
                assert "PPSA30630" in stopped["message"], stopped
                click(launcher, "setup-edit")
                refusals.append(stopped["message"])
            metadata.write_text(json.dumps({"titleId": "PPSA30630", "contentVersion": "01.018.000"}))

            payload = source.sets[stable][stable_zip]
            source.tampered[stable_zip] = payload[:-1] + bytes([payload[-1] ^ 1])
            click(launcher, "show26-setup-start")
            launcher.wait_command("get-show26-setup", lambda state: state["done"] > 0 and state["busy"], timeout=12)
            page(launcher, "Number(document.getElementById('setup-pending').getAttribute('aria-valuenow')) > 0")
            shot(launcher, "download-progress")
            click(launcher, "cancel-unpack")
            canceled = launcher.wait_command("get-show26-setup", lambda state: not state["busy"])
            expect(canceled["canceled"], True)
            page(launcher, "!document.getElementById('show26-setup-picker').hidden")
            assert not stable_dir.exists()
            assert not list((cache / "show26-downloads").iterdir())

            click(launcher, "show26-setup-start")
            stopped = wait_setup(launcher, False)
            expect(stopped["step"], 2)
            assert "SHA-256" in stopped["message"], stopped
            expect(launcher.command("get-show26")["setUp"], False)
            assert not stable_dir.exists()
            assert not list((cache / "show26-downloads").iterdir())
            shot(launcher, "bad-hash")
            del source.tampered[stable_zip]

            manual_path = work / "browser-download.zip"
            write(manual_path, payload[:-1] + bytes([payload[-1] ^ 1]))
            before_manual = list(requests)
            launcher.evaluate(f"""(() => {{
                const native = window.executeCommand;
                window.executeCommand = (name, payload) => name === 'browse-zip-files'
                    ? Promise.resolve([{json.dumps(str(manual_path))}]) : native(name, payload);
            }})()""")
            launcher.evaluate("document.querySelector('#setup-zip-import button').click()")
            mismatch = launcher.wait_command("get-show26-setup", lambda state: state.get("importError") == "mismatch")
            expect(mismatch["downloadAssets"], [{"name": stable_zip, "size": len(payload)}])
            page(launcher, "document.getElementById('setup-zip-import').textContent.includes('This isn’t')")
            shot(launcher, "downloaded-file-mismatch")
            write(manual_path, payload)
            executable.write_text("wrong executable")
            launcher.evaluate("document.querySelector('#setup-zip-import button').click()")
            refused_dump = wait_setup(launcher, False)
            expect(refused_dump["step"], 3)
            expect(requests, before_manual)
            assert "eboot.bin SHA-256" in refused_dump["message"], refused_dump
            acceptance = "accepted: sce_sys/param.json differs only in pubtools"
            expect(refused_dump["metadataAcceptances"], [acceptance])
            click(launcher, "copy-setup")
            copied = launcher.evaluate("window.copiedSetupDetails")
            assert f"eboot.bin: expected SHA-256 {'a' * 64}, found SHA-256 {'b' * 64}" in copied, copied
            assert f"sce_module/fixture.prx: expected SHA-256 {'d' * 64}, file missing" in copied, copied
            assert acceptance in copied and "[relink input]" not in copied, copied
            assert "Fixture Person" not in copied, copied

            executable.write_text("log only")
            click(launcher, "setup-retry")
            fallback = wait_setup(launcher, False)
            expect(fallback["step"], 3)
            page(launcher, "document.getElementById('setup-stop-note').textContent.includes('the relinker refused')")
            click(launcher, "copy-setup")
            copied = launcher.evaluate("window.copiedSetupDetails")
            assert f"[relink input] eboot.bin SHA-256 {'c' * 64} in %USERPROFILE%" in copied, copied
            assert "Fixture Person" not in copied, copied
            assert len(copied) < 9000, len(copied)
            executable.write_bytes(b"fixture app0\n")
            click(launcher, "setup-retry")
            expect(wait_setup(launcher, True)["metadataAcceptances"], [acceptance])
            shot(launcher, "success")
            expect(tree_digest(dump), original_dump)
            preview = launcher.command("get-show26")
            expect((preview["ready"], preview["runtimeVersion"], preview["runtimePath"]), (True, stable, str(stable_dir)))
            click(launcher, "setup-done")
            page(launcher, "document.getElementById('game-state').textContent === 'Ready' && "
                 "!document.getElementById('show26-play-offline').disabled && "
                 "document.getElementById('versus-open').hidden && document.getElementById('match-data-open').hidden")
            run, = prepared_stable_runs()
            expect(launcher.command("verify-show26")["busy"], True)
            verified = launcher.wait_command("get-show26-verify", lambda state: not state["busy"])
            assert "verified" in verified["message"], verified
            expect(launcher.command("play-show26", {"mode": "h2h-host"}), False)
            def check_player_name(expected_name, fullscreen="0"):
                for mode, button in (("online", "play"), ("offline", "show26-play-offline")):
                    played = run / f"{mode}.json"
                    played.unlink(missing_ok=True)
                    page(launcher, f"!document.getElementById('{button}').disabled")
                    click(launcher, button)
                    result = launcher.wait_command(
                        "get-show26-play", lambda state: state["phase"] == "idle" and played.is_file())
                    expect(result["message"], "")
                    expect(json.loads(played.read_bytes()),
                           {"args": ["--run", str(run), mode], "playerName": expected_name,
                            "fullscreen": fullscreen})

            def switch_fullscreen(on):
                launcher.evaluate("document.getElementById('fullscreen').click()")
                launcher.wait_command("get-settings", lambda state: state["fullscreen"] is on)

            expect((launcher.command("get-settings")["playerName"], launcher.command("get-settings")["fullscreen"]),
                   ("", False))
            check_player_name("Player")
            switch_fullscreen(True)
            check_player_name("Player", "1")
            expect(launcher.command("save-setting", {"key": "playerName", "value": "  Batter-26_A "}), True)
            check_player_name("Batter-26_A", "1")
            switch_fullscreen(False)
            check_player_name("Batter-26_A")

            (run / "app-online.exe").write_text("tampered")
            (run / "online.json").unlink()
            expect(launcher.command("play-show26", {"mode": "online"}), True)
            refused = launcher.wait_command("get-show26-play", lambda state: state["phase"] == "idle")
            expect(refused["message"], "Play failed: prepared image changed")
            assert not (run / "online.json").exists()
            (run / "save.txt").write_text("previous save")
            expect(launcher.command("setup-show26", {"dump": str(dump), "freshRun": True})["busy"], True)
            repl = launcher.wait_command("get-show26-setup", lambda state: not state["busy"])
            expect(repl["succeeded"], True)
            expect((run / "save.txt").read_text(), "previous save")
            assert len(prepared_stable_runs()) == 2
            current_run, = (path for path in prepared_stable_runs() if path != run)
            (current_run / "save.txt").write_text("active save")

            settings(launcher, "up-to-date")
            shot(launcher, "settings-up-to-date")
            expect(launcher.command("set-game-channel", {**game, "channel": "beta"}), True)
            expect(launcher.command("check-game-channel", game), True)
            update = settings(launcher, "available")
            expect((update["latest"], update["installed"]), (beta, stable))
            if capture_imports_only:
                page(launcher, "!document.getElementById('game-channel-import-show26').hidden && "
                     "!document.querySelector('#toast-container .toast.visible')")
                launcher.evaluate("""document.querySelector('[data-game-group="show26"]').scrollIntoView({block: 'center'})""")
            shot(launcher, "settings-available")
            if capture_imports_only:
                return {"asset": stable_zip, "wrongFile": mismatch["importError"], "settingsVersion": update["latest"]}
            click(launcher, "game-channel-download-show26")
            settings(launcher, "downloading")
            shot(launcher, "settings-downloading")
            ready = settings(launcher, "ready")
            expect((ready["latest"], ready["carryOver"]), (beta, True))
            expect(launcher.evaluate("document.getElementById('show26-update-note').textContent"),
                   f"Set up again to switch to {beta}. Your saves and progress are copied over; {stable} stays as it was.")
            shot(launcher, "settings-downloaded")
            expect(launcher.command("get-show26")["runtimeVersion"], stable)
            assert (run / "save.txt").is_file()
            layout = show26_update_layout(launcher, capture)
            if not capture:
                assert not visible_windows(launcher.pid)

        # The same isolated data is reopened with networking disabled by the test instance.
        before = list(requests)
        with session(instance, port, exe, env) as launcher:
            expect(launcher.command("get-game-channel", game)["setting"], "beta")
            expect(launcher.command("check-game-channel", game), False)
            blocked = launcher.command("fetch-show26-cards")
            assert not blocked["busy"] and "offline mode" in blocked["message"], blocked
            switch = {"dump": str(dump), "packageVersion": beta}
            control = dump.parent / "show26-carry-mode.txt"
            carry_failures = []
            for mode, message in (("exit", "stand-in save copy failed"), ("refused", "carry-over.json receipt")):
                control.write_text(mode)
                expect(launcher.command("setup-show26", switch)["busy"], True)
                failed = launcher.wait_command("get-show26-setup", lambda state: not state["busy"])
                assert failed["carrying"] and not failed["succeeded"] and message in failed["message"], failed
                expect(launcher.command("get-show26")["runtimeVersion"], stable)
                expect((current_run / "save.txt").read_text(), "active save")
                carry_failures.append(failed["message"])
            control.unlink()
            expect(launcher.command("setup-show26", switch)["busy"], True)
            updated = launcher.wait_command("get-show26-setup", lambda state: not state["busy"])
            expect(updated["succeeded"], True)
            expect(updated["carrying"], True)
            expect(launcher.command("get-show26")["runtimeVersion"], beta)
            expect((run / "save.txt").read_text(), "previous save")
            beta_dir = cache / f"show26-{beta}"
            selected = json.loads((data / "user/show26.json").read_bytes())
            beta_run = beta_dir / "out" / f"launcher-{selected['run']}"
            expect((beta_run / "save.txt").read_text(), "active save")
            (beta_run / "save.txt").write_text("new progress")
            legacy_before = len(requests)
            previous_run = beta_run
            for size, render_flags in (("1080p", ["--render-1080p"]), ("900p", ["--render-height", "900"]),
                                ("720p", ["--render-height", "720"]), ("full", [])):
                expect(launcher.command("set-show26-render-size", {"value": size})["pending"], size)
                setting = launcher.wait_command("get-show26-render-size", lambda value: not value["phase"])
                expect((setting["value"], setting["message"]), (size, ""))
                state = json.loads((data / "user/show26.json").read_bytes())
                current = beta_dir / "out" / f"launcher-{state['run']}"
                expect(state["previousRender"]["run"], previous_run.name.removeprefix("launcher-"))
                assert current != previous_run and previous_run.is_dir()
                expect((current / "save.txt").read_text(), "new progress")
                expect(launcher.command("verify-show26")["busy"], True)
                verified = launcher.wait_command("get-show26-verify", lambda value: not value["busy"])
                assert "verified" in verified["message"], verified
                for mode in ("online", "offline"):
                    expect(launcher.command("play-show26", {"mode": mode}), True)
                    played = launcher.wait_command("get-show26-play", lambda value: value["phase"] == "idle")
                    expect(played["message"], "")
                    expect(json.loads((current / f"{mode}.json").read_bytes())["args"],
                           ["--run", str(current), *render_flags, mode])
                previous_run = current
            expect(len(requests), legacy_before)
            expect(launcher.command("set-game-channel", {**game, "channel": "stable"}), True)
            expect(launcher.command("get-game-channel", game)["reopen"], True)
            expect(launcher.command("setup-show26", {**switch, "packageVersion": stable})["busy"], True)
            reopened = launcher.wait_command("get-show26-setup", lambda state: not state["busy"])
            assert reopened["succeeded"] and not reopened["carrying"], reopened
            expect(launcher.command("get-show26")["runtimeVersion"], stable)
            expect((current_run / "save.txt").read_text(), "active save")
            expect((beta_run / "save.txt").read_text(), "new progress")
            (stable_dir / "tools/play26.py").write_text("damaged")
            expect(launcher.command("verify-show26")["busy"], True)
            corrupt = launcher.wait_command("get-show26-verify", lambda state: not state["busy"])
            assert "tools/play26.py" in corrupt["message"], corrupt
            write(stable_dir / "tools/play26.py", files["tools/play26.py"])
        expect(requests, before)
        unsupported = "0.1.6"
        source.sets[unsupported] = release(unsupported)
        with session(instance, port, exe, run_env, flags=flags) as launcher:
            # Settings can check capabilities while an unrelated package download starts.
            hold_probe = stable_dir / "out/hold-render-probe"
            hold_probe.touch()
            expect(launcher.command("check-game-channel", game), True)
            try:
                expect(launcher.wait_command("get-game-channel", lambda state: state["phase"] == "available", game)["latest"],
                       unsupported)
                # The tile may have checked the package already (its Mods button needs the answer): ask again.
                expect(launcher.command("get-show26-render-size", {"refresh": True})["phase"], "checking")
                expect(launcher.command("download-game-channel", {**game, "version": unsupported}), True)
            finally:
                hold_probe.unlink()
            expect(settings(launcher, "ready")["carryOver"], False)
            expect(launcher.evaluate("document.getElementById('show26-update-note').textContent"),
                   "Set up again to use the new package. Your previous run and its saves stay in the old package folder.")
            shot(launcher, "settings-downloaded-no-carry")
            switch = {"dump": str(dump), "packageVersion": unsupported}
            expect(launcher.command("setup-show26", switch)["busy"], True)
            pending = launcher.wait_command("get-show26-setup", lambda state: not state["busy"])
            assert pending["confirmFresh"] and pending["previousVersion"] == stable and not pending["succeeded"], pending
            expect(launcher.command("get-show26")["runtimeVersion"], stable)
            expect(launcher.command("setup-show26", {**switch, "confirmFresh": pending["confirmFresh"]})["busy"], True)
            fresh = launcher.wait_command("get-show26-setup", lambda state: not state["busy"])
            assert fresh["succeeded"] and not fresh["carrying"], fresh
            expect(launcher.command("get-show26")["runtimeVersion"], unsupported)
            expect((current_run / "save.txt").read_text(), "active save")

    return {"visibleAtStartup": True, "title": show26["titleId"], "refusals": refusals,
            "stable": stable, "beta": beta, "badHash": stopped["message"], "canceledDownload": True,
            "manualImport": {"asset": stable_zip, "mismatch": mismatch["importError"], "zipRequestsAfterOffer": 0},
            "preparedImageDamage": refused["message"], "packageDamage": corrupt["message"],
            "modes": ["offline", "online"], "playerNames": ["Player", "Batter-26_A"],
            "fullscreen": {"inherited": "1", "off": "0", "on": "1"},
            "dumpUnchanged": True, "offlineSetup": True,
            "channelSurvivedRestart": True, "freshRunKeepsPreviousSave": True, "feedRequests": requests,
            "carryOverFailures": carry_failures, "carryOverSucceeded": True,
            "renderSizes": {"legacy": ["full", "1080p", "900p", "720p"], "networkRequests": 0},
            "downgradeReopenedRun": True, "noCarryRequiredConsent": True, "updateLayout": layout}


def show26_update_layout(launcher, capture):
    # Compare the separate game pages at the same viewport sizes, including multipart confirmation.
    launcher.evaluate("""(() => {
        const native = window.executeCommand;
        window.executeCommand = async (command, data) => {
            const reply = await native(command, data);
            if (command === 'get-game-channel') {
                if (data?.game === 'show20')
                    return { ...reply, installed: '0.1.0', phase: 'up-to-date' };
                if (data?.game === 'show23')
                    return { ...reply, installed: '0.2.9', phase: 'up-to-date' };
                if (data?.game === 'show24')
                    return { ...reply, installed: '0.1.2', phase: 'available', latest: '0.1.3', missing: 2048 };
                if (data?.game === 'show26' && window.testPendingShow26)
                    return { ...reply, multipart: true, phase: 'pending', installed: '0.1.7',
                        latest: '0.1.8', restore: '0.1.7', requiresOnline: true,
                        keptBytes: 2048, legacyReview: 2 };
            }
            if (command === 'get-show23')
                return { ...reply, runtimeUpdateVersion: '0.2.10', runtimeRollbackBlocked: true };
            if (command === 'get-show24')
                return { ...reply, runtimeRollbackVersion: '0.1.1' };
            return reply;
        };
    })()""")
    launcher.evaluate("document.getElementById('show24').click()")
    launcher.wait_command("get-games", lambda _: launcher.evaluate("!document.getElementById('settings-rollback-runtime-show24').hidden"))
    launcher.evaluate("document.getElementById('show23').click()")
    launcher.wait_command("get-games", lambda _: launcher.evaluate("!document.getElementById('settings-runtime-note-show23').hidden"))
    launcher.evaluate("window.GameChannelView.reread()")
    geometry = """(() => {
        const measure = document.createElement('canvas').getContext('2d');
        const rect = element => {
            const {x, y, right, bottom, width, height} = element.getBoundingClientRect();
            return {x, y, right, bottom, width, height};
        };
        return [...document.querySelectorAll('.page:not([hidden]) [data-game-group]')].map(row => {
            const group = row.querySelector('.update-controls');
            const channel = row.querySelector('.game-channel-row');
            const details = row.querySelector('.update-details');
            const status = row.querySelector('[id^="game-channel-status-"]:not([hidden])') ||
                row.querySelector('.update-version');
            const sizes = (element, source = element) => {
                const style = getComputedStyle(element);
                measure.font = style.font;
                const options = [...(source.options || [])];
                const needed = options.length ? Math.max(...options.map(option => measure.measureText(option.text).width))
                    + parseFloat(style.paddingLeft) + parseFloat(style.paddingRight) : element.scrollWidth;
                return {...rect(element), id: element.id, nowrap: style.whiteSpace === 'nowrap', fits: element.clientWidth + 3 >= needed};
            };
            return {
                game: row.dataset.gameGroup, row: rect(row), label: rect(channel.firstElementChild),
                versionLabel: rect(details.parentElement), channel: rect(channel),
                group: rect(group), select: sizes(channel.querySelector('[role=combobox]') || channel.querySelector('select'),
                    channel.querySelector('select')),
                details: rect(details), status: rect(status),
                names: [...row.querySelectorAll('.game-group-h, .update-version')].map(sizes),
                actions: [...group.querySelectorAll('button')]
                    .filter(element => element.getBoundingClientRect().width).map(sizes),
                notes: [...row.querySelectorAll('.update-details > :not([hidden])')]
                    .filter(note => note.getClientRects().length).map(note => note.id),
            };
        });
    })()"""
    widths = {}
    for state in (("ready",) if capture else ("ready", "pending")):
        if state == "pending":
            launcher.evaluate("window.testPendingShow26 = true; window.GameChannelView.reread()")
        widths[state] = {}
        for width, height, label in ((960, 600, "minimum"), (1480, 930, "1480x930"), (1920, 1080, "maximized")):
            if not capture:
                launcher.call("Emulation.setDeviceMetricsOverride", width=width, height=height, deviceScaleFactor=1, mobile=False)
            measured = []
            for game in (game for game in GAME_TILES if game != "fixture"):
                open_game_updates(launcher, game)
                launcher.evaluate("document.querySelector('.page:not([hidden]) [data-game-group]').scrollIntoView()")
                if capture:
                    capture(launcher, f"settings-restore-{game}-{label}",
                            size="maximized" if label == "maximized" else (width, height))
                one = launcher.evaluate(geometry)
                expect([row["game"] for row in one], [game])
                measured.extend(one)
            rows = {row["game"]: row for row in measured}
            assert list(rows) == [game for game in GAME_TILES if game != "fixture"], measured
            assert rows["show20"]["notes"] == [] and rows["show20"]["details"]["height"] == 0, rows["show20"]
            actions = {game: {item["id"] for item in row["actions"]} for game, row in rows.items()}
            assert "settings-runtime-note-show23" in rows["show23"]["notes"], rows["show23"]
            assert "settings-update-runtime-show23" in actions["show23"], rows["show23"]
            assert "settings-rollback-runtime-show24" in rows["show24"]["notes"], rows["show24"]
            assert "game-channel-download-show24" in actions["show24"], rows["show24"]
            if state == "pending":
                assert {"settings-restore-show26", "show26-confirmation", "show26-kept-space", "show26-legacy-review"} <= set(rows["show26"]["notes"]), rows["show26"]
            else:
                assert "show26-update-note" in rows["show26"]["notes"], rows["show26"]
                assert {"settings-setup-show26", "settings-update-show26"} & actions["show26"], rows["show26"]
            # Set up is wider than a game's own Settings, so only the width is the same everywhere; the
            # right edge is checked per row below.
            assert len({row["select"]["width"] for row in measured}) == 1, measured
            for row in measured:
                select = row["select"]
                assert all(item["nowrap"] and item["fits"] for item in [*row["names"], select, *row["actions"]]), row
                assert row["details"]["x"] == row["versionLabel"]["x"] and row["details"]["y"] >= row["status"]["bottom"], row
                if select["y"] >= row["label"]["bottom"]:
                    assert select["x"] == row["label"]["x"], row
                else:
                    assert select["x"] >= row["label"]["right"] and select["right"] == row["channel"]["right"], row
                for action in row["actions"]:
                    assert action["y"] >= select["bottom"] and action["right"] <= row["row"]["right"], row
                    assert action["right"] == row["group"]["right"], row
            widths[state][width] = measured
    return widths


def show24_tile(work, exe, env, name, packager, *, capture=None):
    """The Show 24 tile beside a ready Show 23 tile: set up from a tiny synthetic game folder, a plain
    "no engine and server yet" until a runtime exists, then Play with the stand-ins: the engine gets the
    Show 24 command line and the server runs on 127.0.0.24 with SHOW24_BUILD; Show 23 stays Ready."""
    instance = f"{name}-s24"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    root = work / "show24"
    show23_install = show23_028_install.write_install(root / "show23 install", packager, "0.2.8")
    game = root / "Show 24 game"
    references = {"base": show24_game_folder(game / "base", False),
                  "update": show24_game_folder(game / "update", True)}
    reference_file = root / "references.json"
    write(reference_file, json.dumps(references).encode("ascii"))
    install = root / "Show 24 install"
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    properties = {"show23-install": str(show23_install), "show23-player-name": "Show24-Player"}
    write(data / "user/properties.json", (json.dumps(properties, indent=2) + "\n").encode())
    engine_log, server_log = root / "engine.json", root / "server.json"
    port, first, second = available_ports()
    env = dict(env, LAUNCHER_FIXTURE_ENGINE_OUTPUT=str(engine_log), LAUNCHER_FIXTURE_SERVER_OUTPUT=str(server_log),
               LAUNCHER_FIXTURE_SERVER_PORTS=f"{first},{second}", LAUNCHER_FIXTURE_SERVER_HOST="127.0.0.24",
               LAUNCHER_FIXTURE_SHOW24_REFERENCE=str(reference_file),
               # A development variable of the port: the launcher must not hand it to the server.
               SHOW24_BASE=str(root / "not the install"), BB_MODS_MANIFEST=str(root / "stale overlay.txt"))
    skip = {"manifests/runtime.lock"}
    show23_before = tree_digest(show23_install, skip)
    shots = {}

    def shot(label):
        path = work / f"show24-tile-{len(shots) + 1}-{label}.png"
        launcher.screenshot(path)
        shots[label] = str(path)
        if SCREENSHOTS:
            SCREENSHOTS.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(path, SCREENSHOTS / path.name)

    def page(expression, timeout=20):
        return launcher.wait_command("get-games", lambda _: launcher.evaluate(expression), timeout=timeout)

    def text(element_id):
        return launcher.evaluate(f"document.getElementById('{element_id}').textContent.trim()")

    show23_ready = ("document.getElementById('hero-title').textContent === 'MLB The Show 23' && "
                    "document.getElementById('game-state').textContent === 'Ready' && "
                    "!document.getElementById('play').hidden && !document.getElementById('play').disabled")
    show24_shown = "document.getElementById('hero-title').textContent === 'MLB The Show 24'"

    def loaded(selector):
        # An image that is shown and whose file was found and decoded.
        return (f"(e => !!e && !e.hidden && e.complete && e.naturalWidth > 0)"
                f"(document.querySelector(\"{selector}\"))")
    windows = []
    flags = ("-fixture-capture-window",) if capture else ()
    with session(instance, port, exe, env, flags=flags) as launcher:
        games = launcher.command("get-games")
        expect([game["key"] for game in games], SHOWN_TILES)
        tile = next(game for game in games if game["key"] == "show24")
        expect((tile["displayName"], tile["titleId"], tile["state"]), ("MLB The Show 24", "CUSA43942", "notSetUp"))
        expect(tile["art"], {"card": "show24-card.png", "banner": "show23-banner.png", "thumb": "show24-thumb.png"})
        art23 = next(game["art"] for game in games if game["key"] == "show23")
        expect(art23, {"card": "show23-card.png", "banner": "show23-banner.png", "thumb": "show23-thumb.png"})
        expect({key: tile["features"][key] for key in
                ("cardImport", "unlockAllCards", "mods", "matchData", "versus", "setupPackages")},
               {"cardImport": True, "unlockAllCards": True, "mods": True, "matchData": False,
                "versus": False, "setupPackages": False})
        expect(tile["commands"]["play"], "play-show24")
        launcher.wait_command("get-show23", lambda state: state["ready"] and not state["checkingRuntime"])
        page(show23_ready)
        # The tile art files exist and decode: both sidebar thumbs and the Show 23 card.
        page(f"{loaded('#show23 img.nav-thumb')} && {loaded('#show24 img.nav-thumb')} && {loaded('#hero-card')}")
        art_shot = work / "show24-tile-0-show23-art.png"
        launcher.screenshot(art_shot)
        if SCREENSHOTS:
            SCREENSHOTS.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(art_shot, SCREENSHOTS / art_shot.name)

        before = launcher.command("get-show24")
        assert not before["setUp"] and before["folder"] == "", before
        launcher.evaluate("document.getElementById('show24').click()")
        page(show24_shown + " && document.getElementById('game-state').textContent === 'Not set up'")
        page(f"{loaded('#hero-card')} && document.getElementById('hero-card').getAttribute('src').endsWith('show24-card.png') "
             "&& document.getElementById('home-hero').style.backgroundImage.includes('show23-banner.png')")
        expect(launcher.evaluate("document.querySelector('#show24 .nav-thumb-blank')"), None)
        shot("not-set-up")
        launcher.evaluate("document.getElementById('setup-open').click()")
        page("!document.getElementById('setup').hidden && document.getElementById('base-kind').hidden && "
             "document.getElementById('update-package').hidden && !document.getElementById('update-folder').hidden")
        expect(text("setup-title"), "Set up MLB The Show 24")
        shot("setup-folders-only")

        # Packages are refused by the native side as well.
        refused = launcher.command("setup-show24", {"kind": "package", "base": str(game / "base"), "install": str(install)})
        if refused.get("busy"):
            refused = launcher.wait_command("get-show24-setup", lambda state: not state["busy"])
        expect(refused["stages"]["check"]["findings"][0]["id"], "check.selection")
        expect(launcher.command("setup-show24", {"kind": "folder", "base": str(game / "base"),
                                                 "update": str(game / "update"), "install": str(install)}), {"busy": True})
        setup_state = launcher.wait_command("get-show24-setup", lambda state: not state["busy"])
        assert setup_state["stages"]["finish"]["state"] == "done", setup_state
        record = json.loads((install / "data/games/CUSA43942/game.json").read_bytes())
        expect(record["title_id"], "CUSA43942")
        expect((install / "manifests/game-ready.txt").read_bytes(), b"CUSA43942\n")
        stored = json.loads((data / "user/properties.json").read_bytes())
        assert Path(stored["show24-install"]) == install and Path(stored["show23-install"]) == show23_install, stored

        # Set up, and no engine and server exist yet: the page says so plainly and Play stays off.
        waiting = launcher.wait_command("get-show24", lambda state: not state["checkingRuntime"])
        assert waiting["setUp"] and not waiting["ready"] and not waiting["runtimeFresh"], waiting
        expect(waiting.get("runtimeUnavailable"), True)
        launcher.evaluate("document.getElementById('setup-done').click()")
        notice = "Connect to the internet to download the engine and local server for MLB The Show 24."
        page(show24_shown + f" && document.getElementById('game-source-notice').textContent.startsWith('{notice}') && "
             "document.getElementById('home-runtime-action').hidden && "
             "document.getElementById('play').disabled")
        assert launcher.evaluate("document.getElementById('game-meta').textContent").startswith("Game 1.00")
        assert "1.21 update found; Play runs 1.00" in launcher.evaluate(
            "document.getElementById('game-source-notice').textContent")
        shot("no-runtime-yet")
        # Its channel row in Settings > Updates: a test instance is offline, so nothing is asked.
        launcher.command("check-game-channel", {"game": "show24"})
        channel = launcher.wait_command("get-game-channel", lambda state: not state["busy"], {"game": "show24"})
        expect(channel["phase"], "offline")
        expect((channel["installed"], channel["bundled"]), ("", ""))
        open_game_updates(launcher, "show24")
        row = "document.getElementById('game-channel-status-show24')"
        page(f"{row} && {row}.textContent !== ''")
        settings_row = launcher.evaluate(f"{row}.textContent")
        assert "Included with the launcher" not in settings_row, settings_row
        shot("settings-row")
        launcher.evaluate("document.getElementById('show24').click()")

        # A runtime arrives (here the synthetic one a test instance reads from its data folder); Verify
        # Files makes the tile look again.
        stage_bundle(data / "show24-bundle", game="show24")
        expect(launcher.command("verify-show24"), True)
        verified = launcher.wait_command("get-show24-verify", lambda state: not state["busy"])
        assert verified["findings"] and all(row["state"] == "passed" for row in verified["findings"]), verified
        prepared = launcher.wait_command("get-show24", lambda state: not state["checkingRuntime"] and
                                         (state["ready"] or state["runtimeFresh"]))
        assert "runtimeUnavailable" not in prepared, prepared
        # The page reads the tile again when the tile is chosen.
        launcher.evaluate("document.getElementById('show24').click()")
        page(show24_shown + " && !document.getElementById('play').disabled")
        shot("ready")

        dry = subprocess.run([exe, "-dry-run-play", "show24", install, "-portable", "-test-instance", instance],
                             capture_output=True, env=env, timeout=15, creationflags=subprocess.CREATE_NO_WINDOW)
        assert dry.returncode == 0, dry.stderr
        plan = json.loads(dry.stdout)
        expect(plan["arguments"][-2:], ["--local-service-ca", str(install / "data/profiles/default/server/ca.pem")])

        mod = install / "data/mods/Fixture Redirect"
        write(mod / "pack.json", json.dumps({"redirects": [
            {"path": "PS4/asset.bin", "source": "CROSS/asset.bin"}
        ]}).encode("utf-8"))
        automatic = mod.parent / "Automatic Translation"
        write(automatic / "pack.json", b'{"name":"Automatic Translation"}')
        write(automatic / "ps4/UI/FRONTEND/FRONTEND.LANG_EN", b"fixture translation")
        roster = mod.parent / "Default Roster"
        write(roster / "pack.json", b'{"redirects":[{"path":"FRONTEND/STATS/ROSTER.DAT","source":"CROSS/asset.bin"}]}')
        no_op = mod.parent / "Empty Pack"
        write(no_op / "pack.json", b'{"files":[]}')
        write(no_op / "PS4/unused.bin", b"explicit empty list takes precedence")
        missing = mod.parent / "New File"
        write(missing / "pack.json", b'{"files":[{"path":"UI/FRONTEND/FRONTEND.LANG_EN","source":"new.bin"}]}')
        write(missing / "new.bin", b"intentional new file")
        packs = launcher.command("get-mods", {"game": "show24"})
        by_name = {pack["name"]: pack for pack in packs["mods"]}
        assert by_name[mod.name]["enabled"] and not by_name[mod.name].get("error"), packs
        expect(by_name[automatic.name]["autoMapped"], 1)
        expect(by_name[roster.name]["rosterWarning"], True)
        expect(by_name[no_op.name]["noOp"], True)
        assert not by_name[no_op.name].get("error"), packs
        expect(by_name[missing.name]["missingDestinations"], ["UI/FRONTEND/FRONTEND.LANG_EN"])
        expect(by_name[missing.name]["missingDestinationCount"], 1)
        expect(by_name[missing.name]["noOp"], True)
        assert not by_name[missing.name].get("error"), packs
        assert not launcher.command("get-mods", {"game": "show23"})["mods"], packs
        expect(packs["supported"], False)

        def mod_page(supported):
            launcher.evaluate("document.getElementById('mods').click()")
            panel = "document.getElementById('show24-mods-panel')"
            notice = "Packs lower in the list take priority" if supported else "Mods need a newer game engine and server"
            page(f"{panel}.textContent.includes({json.dumps(notice)})")
            page(f"{panel}.textContent.includes('1 file mapped automatically') && "
                 f"{panel}.textContent.includes('This pack doesn’t replace any game files.')")
            page(f"{panel}.textContent.includes('Adds 1 file the game doesn’t have')")
            page(f"{panel}.textContent.includes('Replace both ROSTER.DAT and ROSTER_LIVE.DAT.')")
            if capture:
                capture(launcher, "show24-mods-" + ("supporting-engine" if supported else "old-engine"))
            launcher.evaluate("document.getElementById('show24').click()")
            page(show24_shown + " && !document.getElementById('play').disabled")

        mod_page(False)
        launcher.evaluate("document.getElementById('play').click()")
        legacy = launcher.wait_command("get-show24-play",
            lambda state: (state["phase"] == "playing" and engine_log.exists()) or "result" in state)
        expect(legacy["phase"], "playing")
        legacy_trace = json.loads(engine_log.read_bytes())
        assert "BB_MODS_MANIFEST" not in legacy_trace["environment"], legacy_trace
        legacy_server = json.loads(server_log.read_bytes())
        expect(legacy_server["environment"], {"SHOW24_BUILD": "0100", "BB_MODS_MANIFEST": ""})
        assert not list(mod.parent.glob(".overlay-*.txt"))
        expect(launcher.command("stop-show24-play"), True)
        launcher.wait_command("get-show24-play", lambda state: state["phase"] == "idle")
        engine_log.unlink()
        server_log.unlink()

        declare_fixture_overlay(install)
        expect(launcher.command("get-mods", {"game": "show24"})["supported"], True)
        mod_page(True)
        launcher.evaluate("document.getElementById('play').click()")
        try:
            playing = launcher.wait_command("get-show24-play", lambda state: state["phase"] == "playing" or "result" in state)
        except TimeoutError:
            playing = launcher.command("get-show24-play")
        if playing["phase"] != "playing":
            shot("play-refused")
            raise AssertionError(playing)
        launcher.wait_command("get-show24-play", lambda _: engine_log.exists() and server_log.exists())
        trace = json.loads(engine_log.read_bytes())
        server = json.loads(server_log.read_bytes())
        argv = trace["argv"]
        assert Path(argv[0]).name == "bb-probe.exe", trace
        assert "CUSA43942" in argv[1] and argv[1].endswith("boot-linked.bin"), argv
        expect(argv[2], "--content-profile")
        expect(Path(argv[argv.index("--app0") + 1]), game / "base")
        expect(argv[-2:], ["--local-service-ca", str(install / "data/profiles/default/server/ca.pem")])
        assert not any(argument.startswith("--show23") for argument in argv), argv
        environment = trace["environment"]
        expect({key: environment.get(key) for key in ("BB_USER_NAME", "BB_VBLANK_HZ", "BB_EXE", "BB_LOG_BUFFER")},
               {"BB_USER_NAME": "Show24-Player", "BB_VBLANK_HZ": "60", "BB_EXE": "eboot.bin", "BB_LOG_BUFFER": "1"})
        overlay = Path(environment["BB_MODS_MANIFEST"])
        expect(overlay.parent, install / "data/mods")
        overlay_bytes = overlay.read_bytes()
        expect(overlay_bytes, b"BBMODS1\nF\tps4/UI/FRONTEND/FRONTEND.LANG_EN\t"
               b"Automatic Translation/ps4/UI/FRONTEND/FRONTEND.LANG_EN\n"
               b"R\tFRONTEND/STATS/ROSTER.DAT\tCROSS/asset.bin\nR\tPS4/asset.bin\tCROSS/asset.bin\n"
               b"F\tUI/FRONTEND/FRONTEND.LANG_EN\tNew File/new.bin\n")
        expect((playing["modsSkipped"], playing["modName"], playing["modNoOp"]), (1, no_op.name, True))
        page("document.getElementById('play-mods-skipped').textContent.includes("
             "'This pack doesn’t replace any game files.')")
        expect(Path(environment["BB_LOADEXEC_FILE"]), install / "data/logs/loadexec.txt")
        assert not {"BB_FPS_LIMIT", "BB_UPNP", "BB_IME_TEXT"} & environment.keys(), environment
        expect(server["argv"], ["run", "--install", str(install)])
        expect(server["host"], "127.0.0.24")
        expect(server["environment"], {"SHOW24_BUILD": "0100", "BB_MODS_MANIFEST": environment["BB_MODS_MANIFEST"]})
        assert listening("127.0.0.24", first) and listening("127.0.0.24", second)
        assert not listening(LOOPBACK, first) and not listening(LOOPBACK, second)
        page(show24_shown + " && document.getElementById('game-state').textContent.startsWith('Playing')")
        expect(launcher.command("save-setting", {"game": "show24", "key": "unlockAllCards", "value": "true"}), False)
        assert not (install / "data/profiles/default/server/unlock-all-cards.json").exists()
        shot("playing")

        launcher.evaluate("document.getElementById('show23').click()")
        page(show23_ready + " && document.getElementById('stop-play').hidden && "
             "document.querySelector('#show24 .nav-state').classList.contains('accent')")
        show23_state = launcher.command("get-show23")
        assert show23_state["ready"] and not show23_state["runtimeInUse"], show23_state
        expect(launcher.command("get-play")["phase"], "idle")
        expect(launcher.command("get-show24-play")["phase"], "playing")
        shot("show23-ready-while-show24-plays")
        windows = ([] if capture else visible_windows(launcher.pid)) + visible_windows(trace["pid"])
        assert not windows, windows

        expect(launcher.command("stop-show24-play"), True)
        stopped = launcher.wait_command("get-show24-play", lambda state: state["phase"] == "idle")
        expect(stopped["result"], "stopped")
        assert not overlay.exists(), overlay
        expect((game / "base/PS4/asset.bin").read_bytes(), b"PS4")
        assert not listening("127.0.0.24", first) and not listening("127.0.0.24", second)
        launcher.evaluate("document.getElementById('show24').click()")
        page(show24_shown + " && document.getElementById('stop-play').hidden")
        shot("stopped")
        after = launcher.command("get-show23")
        assert after["ready"], after
    show23_after = tree_digest(show23_install, skip)
    assert show23_before == show23_after, sorted(set(show23_before.items()) ^ set(show23_after.items()))
    # Outside a test instance the build lists the tile too (only a build made with --hide-show24-tile
    # keeps it to test instances): the dry run answers with the same command line.
    listed = subprocess.run([exe, "-dry-run-play", "show24", install], capture_output=True, env=env, timeout=15,
                            creationflags=subprocess.CREATE_NO_WINDOW)
    assert listed.returncode == 0, (listed.returncode, listed.stderr)
    expect(json.loads(listed.stdout)["arguments"][-2:], plan["arguments"][-2:])
    return {"instance": instance, "install": str(install), "tile": tile, "setup": setup_state["stages"]["finish"],
            "record": record, "waiting": waiting, "channel": channel, "verify": verified, "plan": plan,
            "trace": trace, "server": server, "show23": show23_state, "stopped": stopped, "screenshots": shots,
            "artScreenshot": str(art_shot),
            "visibleOrForegroundWindows": windows, "legacyTrace": legacy_trace, "legacyServer": legacy_server,
            "modManifest": overlay_bytes.decode("utf-8")}


FACE_IMPORT_FLAGS = {"emulator": {"mod_overlay_v1": True, "mod_folder_files_v1": True},
                     "server": {"mod_folder_files_v1": True, "face_import_v1": True}}


def show24_face_import(work, exe, env, name):
    """Show 24's face import with the stand-in server: offered only with the 1.21 update and both capabilities;
    a refusal shows its reason; an import publishes the built-in pack first in the order; Play hands the
    engine and server one folder record for the heads; a changed roster file makes Play skip the whole
    pack and say why; Run again repairs it and Remove deletes it."""
    instance = f"{name}-s24faces"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    root = work / "show24-faces"
    game = root / "Show 24 game"
    references = {"base": show24_game_folder(game / "base", False),
                  "update": show24_game_folder(game / "update", True)}
    reference_file = root / "references.json"
    write(reference_file, json.dumps(references).encode("ascii"))
    install = root / "Show 24 install"
    pack = install / "data/mods/_builtin-faces-121"
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    engine_log, server_log, plan = root / "engine.json", root / "server.json", root / "faces-plan.json"
    port, first, second = available_ports()
    env = dict(env, LAUNCHER_FIXTURE_ENGINE_OUTPUT=str(engine_log), LAUNCHER_FIXTURE_SERVER_OUTPUT=str(server_log),
               LAUNCHER_FIXTURE_SERVER_PORTS=f"{first},{second}", LAUNCHER_FIXTURE_SERVER_HOST="127.0.0.24",
               LAUNCHER_FIXTURE_SHOW24_REFERENCE=str(reference_file), LAUNCHER_FIXTURE_FACES_PLAN=str(plan))
    game_request = {"game": "show24"}
    with session(instance, port, exe, env) as launcher:
        expect(launcher.command("setup-show24", {"kind": "folder", "base": str(game / "base"),
                                                 "update": str(game / "update"), "install": str(install)}), {"busy": True})
        setup = launcher.wait_command("get-show24-setup", lambda state: not state["busy"])
        assert setup["stages"]["finish"]["state"] == "done", setup
        # The heads folder the face pack maps onto (empty: the synthetic game has no heads).
        (game / "base/PS4/CHARACTERS/HEADS").mkdir(parents=True)
        stage_bundle(data / "show24-bundle", game="show24", flags=FACE_IMPORT_FLAGS)
        expect(launcher.command("verify-show24"), True)
        launcher.wait_command("get-show24-verify", lambda state: not state["busy"])
        launcher.wait_command("get-show24", lambda state: not state["checkingRuntime"] and
                              (state["ready"] or state["runtimeFresh"]))

        def play():
            for log in (engine_log, server_log):
                log.unlink(missing_ok=True)
            expect(launcher.command("play-show24", {}), True)
            playing = launcher.wait_command("get-show24-play", lambda state: state["phase"] == "playing" or "result" in state)
            assert playing["phase"] == "playing", playing
            launcher.wait_command("get-show24-play", lambda _: engine_log.exists() and server_log.exists())
            trace, server = json.loads(engine_log.read_bytes()), json.loads(server_log.read_bytes())
            manifest = trace["environment"].get("BB_MODS_MANIFEST")
            overlay = Path(manifest).read_bytes() if manifest else b""
            expect(server["environment"].get("BB_MODS_MANIFEST"), manifest or "")
            playing = launcher.command("get-show24-play")
            expect(launcher.command("stop-show24-play"), True)
            launcher.wait_command("get-show24-play", lambda state: state["phase"] == "idle")
            return overlay, playing

        # The first Play installs the runtime the faces need.
        play()
        manifests = install / "manifests" / (install / "manifests/runtime.txt").read_text().strip()
        expect(json.loads((manifests / "server.json").read_bytes())["face_import_v1"], True)
        faces = launcher.command("get-mods", game_request)["faces"]
        expect((faces["available"], faces["needsUpdate"], faces["present"]), (True, False, False))

        def run_import():
            expect(launcher.command("start-face-import", game_request)["success"], True)
            return launcher.wait_command("get-mods", lambda state: state["faces"]["job"]["finished"] and
                                         not state["faces"]["job"]["active"], game_request, timeout=60)["faces"]

        write(plan, json.dumps({"refuse": "Not enough free space for the face import."}).encode())
        refused = run_import()
        expect((refused["job"]["status"], refused["job"]["reason"]), ("refused", "Not enough free space for the face import."))
        assert not pack.exists() and not list(pack.parent.glob(".faces-*")), list(pack.parent.iterdir())

        write(plan, json.dumps({"seconds": 0.1}).encode())
        imported = run_import()
        expect(imported["job"]["status"], "complete")
        expect((imported["present"], imported["updated"], imported["newMatched"], imported["skipped"], imported["stale"]),
               (True, 1, 1, 2, False))
        assert not list(pack.parent.glob(".faces-*")), list(pack.parent.iterdir())
        mods = launcher.command("get-mods", game_request)["mods"]
        expect((mods[0]["name"], mods[0].get("builtin"), mods[0]["enabled"]), ("_builtin-faces-121", True, True))
        expect(launcher.command("uninstall-mod", {**game_request, "name": "_builtin-faces-121"})["success"], False)

        overlay, playing = play()
        expect(overlay, b"BBMODS1\nF\tPS4/CHARACTERS/HEADS\t_builtin-faces-121/heads\n"
               b"F\tFRONTEND/STATS/PLAYERS.BIN\t_builtin-faces-121/rosters/PLAYERS.BIN\n"
               b"F\tFRONTEND/STATS/ROSTER.DAT\t_builtin-faces-121/rosters/ROSTER.DAT\n"
               b"F\tFRONTEND/STATS/ROSTER_LIVE.DAT\t_builtin-faces-121/rosters/ROSTER_LIVE.DAT\n")
        assert "modsSkipped" not in playing, playing

        # A roster file that no longer matches the report: Play leaves the whole pack out and says why.
        write(pack / "rosters/ROSTER.DAT", b"edited by hand\n")
        overlay, playing = play()
        expect(overlay, b"")
        expect((playing["modsSkipped"], playing["modName"], playing.get("modCode")), (1, "_builtin-faces-121", "facesRepair"))

        repaired = run_import()
        expect((repaired["job"]["status"], repaired["present"]), ("complete", True))
        overlay, _ = play()
        assert overlay.startswith(b"BBMODS1\nF\tPS4/CHARACTERS/HEADS\t_builtin-faces-121/heads\n"), overlay

        expect(launcher.command("remove-face-import", game_request)["success"], True)
        assert not pack.exists()
        removed = launcher.command("get-mods", game_request)
        expect((removed["faces"]["present"], removed["mods"]), (False, []))
    return {"instance": instance, "refused": refused["job"], "imported": imported, "repaired": repaired["job"]}


def user_folder_entry(work, exe, env, name):
    """A player pack with one folder entry: with mod-folder-files-v1 it installs, the Mods page
    counts its folder, and Play writes the single F record to the engine and server manifest."""
    instance = f"{name}-s24folder"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    root = work / "user-folder-entry"
    game = root / "Show 24 game"
    references = {"base": show24_game_folder(game / "base", False),
                  "update": show24_game_folder(game / "update", True)}
    reference_file = root / "references.json"
    write(reference_file, json.dumps(references).encode("ascii"))
    install = root / "Show 24 install"
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    engine_log, server_log = root / "engine.json", root / "server.json"
    port, first, second = available_ports()
    env = dict(env, LAUNCHER_FIXTURE_ENGINE_OUTPUT=str(engine_log), LAUNCHER_FIXTURE_SERVER_OUTPUT=str(server_log),
               LAUNCHER_FIXTURE_SERVER_PORTS=f"{first},{second}", LAUNCHER_FIXTURE_SERVER_HOST="127.0.0.24",
               LAUNCHER_FIXTURE_SHOW24_REFERENCE=str(reference_file))
    game_request = {"game": "show24"}
    source = root / "Synthetic Heads"
    write(source / "pack.json", b'{"name":"Synthetic heads","files":[{"path":"PS4/CHARACTERS/HEADS","source":"heads"}]}')
    write(source / "heads/NEW_FACE/NEW_FACE_HEAD.PS4", b"synthetic face")
    with session(instance, port, exe, env) as launcher:
        expect(launcher.command("setup-show24", {"kind": "folder", "base": str(game / "base"),
                                                 "update": str(game / "update"), "install": str(install)}), {"busy": True})
        setup = launcher.wait_command("get-show24-setup", lambda state: not state["busy"])
        assert setup["stages"]["finish"]["state"] == "done", setup
        # The destination folder the folder entry maps onto.
        (game / "base/PS4/CHARACTERS/HEADS").mkdir(parents=True, exist_ok=True)
        stage_bundle(data / "show24-bundle", game="show24", flags=FACE_IMPORT_FLAGS)
        expect(launcher.command("verify-show24"), True)
        launcher.wait_command("get-show24-verify", lambda state: not state["busy"])
        launcher.wait_command("get-show24", lambda state: not state["checkingRuntime"] and
                              (state["ready"] or state["runtimeFresh"]))

        # The first Play installs the runtime that reads folder entries.
        expect(launcher.command("play-show24", {}), True)
        playing = launcher.wait_command("get-show24-play", lambda state: state["phase"] == "playing" or "result" in state)
        assert playing["phase"] == "playing", playing
        expect(launcher.command("stop-show24-play"), True)
        launcher.wait_command("get-show24-play", lambda state: state["phase"] == "idle")

        expect(launcher.command("import-mod", {**game_request, "kind": "folder", "path": str(source)}), {"success": True})
        imported = launcher.wait_command("get-mod-import", lambda state: state["finished"] and not state["active"],
                                         game_request, timeout=30)
        assert imported["name"] == "Synthetic Heads", imported
        mods = launcher.command("get-mods", game_request)["mods"]
        folder = next(row for row in mods if row["name"] == "Synthetic Heads")
        # The pack lists pack.json and the one head file, and one folder entry.
        expect((folder["folders"], folder["files"], folder.get("error")), (1, 2, None))

        for log in (engine_log, server_log):
            log.unlink(missing_ok=True)
        expect(launcher.command("play-show24", {}), True)
        playing = launcher.wait_command("get-show24-play", lambda state: state["phase"] == "playing" or "result" in state)
        assert playing["phase"] == "playing", playing
        launcher.wait_command("get-show24-play", lambda _: engine_log.exists() and server_log.exists())
        trace, server = json.loads(engine_log.read_bytes()), json.loads(server_log.read_bytes())
        manifest = trace["environment"].get("BB_MODS_MANIFEST")
        overlay = Path(manifest).read_bytes() if manifest else b""
        expect(overlay, b"BBMODS1\nF\tPS4/CHARACTERS/HEADS\tSynthetic Heads/heads\n")
        expect(server["environment"].get("BB_MODS_MANIFEST"), manifest or "")
        expect(launcher.command("stop-show24-play"), True)
        launcher.wait_command("get-show24-play", lambda state: state["phase"] == "idle")
    return {"instance": instance, "mod": folder, "manifest": overlay.decode("utf-8")}


def declare_fixture_overlay(install):
    """Mark a synthetic installed emulator the way the set assembler marks a mod-aware emulator."""
    version = (install / "manifests/runtime.txt").read_text().strip()
    path = install / "manifests" / version / "emulator.json"
    manifest = json.loads(path.read_bytes())
    manifest["mod_overlay_v1"] = True
    write(path, json.dumps(manifest).encode("ascii"))


SHOW24_ONLINE_CASES = ("show24-online-gated", "show24-online-off", "show24-online-env-fails", "show24-online-on",
                       "show24-online-wave2", "show24-online-rule-diagnostics")
WAVE_TWO_SWITCHES = ("SHOW24_PVP_DD_RANKED", "SHOW24_PVP_DD_EVENTS", "SHOW24_PVP_DD_BR")
WAVE_TWO_OVERRIDES = ("SHOW24_PVP_EVENTS_FILE", "SHOW24_PVP_EVENT", "SHOW24_PVP_BR_FILE")


TEST_HOOKS_MARKER = b"LAUNCHER_TEST_HOOKS_BUILD"


def test_env_hooks(work, exe, env, name):
    """--test-env: in a test-hooks build, an allowlisted engine variable reaches the stand-in engine, the
    launcher log lists only its name, nothing reaches the server, and a file with another name stops the
    launcher at start with the reason. In any other build the option is unknown and changes nothing."""
    image = exe.read_bytes()
    hooks = TEST_HOOKS_MARKER in image or TEST_HOOKS_MARKER.decode().encode("utf-16-le") in image
    instance = f"{name}-hooks"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    root = work / "test-env"
    install = data / "fixture-install"  # the fixture game always installs there
    engine_log, server_log = root / "engine.json", root / "server.json"
    pad = root / "pad script.txt"
    write(pad, b"fixture pad\n")
    env_file = root / "test env.txt"
    write(env_file, f"BB_AUDIO=none\r\nBB_PAD_FILE={pad}\r\n".encode("utf-8"))
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    stage_bundle(data / "fixture-bundle")
    port, first, second = available_ports()
    env = dict(env, LAUNCHER_FIXTURE_ENGINE_OUTPUT=str(engine_log), LAUNCHER_FIXTURE_SERVER_OUTPUT=str(server_log),
               LAUNCHER_FIXTURE_SERVER_PORTS=f"{first},{second}", LAUNCHER_FIXTURE_MULTI_PROCESS="1",
               BB_AUDIO="inherited", BB_PAD_FILE="inherited")
    with session(instance, port, exe, env, flags=("--test-env", str(env_file))) as launcher:
        expect(launcher.command("setup-fixture", {"kind": "folder", "install": str(install)}), {"busy": True})
        setup_state = launcher.wait_command("get-fixture-setup", lambda state: not state["busy"])
        assert setup_state["stages"]["finish"]["state"] == "done", setup_state
        launcher.wait_command("get-fixture", lambda state: not state["checkingRuntime"] and state["ready"])
        expect(launcher.command("play-fixture", {"playerName": "Fixture_Player"}), True)
        launcher.wait_command("get-fixture-play", lambda state: (state["phase"] == "playing" and engine_log.exists())
                              or "result" in state)
        trace = json.loads(engine_log.read_bytes())
        server = json.loads(server_log.read_bytes())
        expect(launcher.command("stop-fixture-play"), True)
        launcher.wait_command("get-fixture-play", lambda state: state["phase"] == "idle")
    engine_vars = {key: trace["environment"].get(key) for key in ("BB_AUDIO", "BB_PAD_FILE")}
    log_file = data / "data/logs/show-pc.log"  # written only when the launcher logs something
    log = log_file.read_text(encoding="utf-8", errors="replace") if log_file.exists() else ""
    if not hooks:
        # Unknown to this build: the engine keeps the launcher's own environment (the launcher drops
        # the BB_ variables it inherited, as before).
        expect(engine_vars, {"BB_AUDIO": None, "BB_PAD_FILE": None})
        assert "test-env" not in log, log
        return {"hooks": False, "engine": engine_vars}
    expect(engine_vars, {"BB_AUDIO": "none", "BB_PAD_FILE": str(pad)})
    assert "BB_AUDIO" not in json.dumps(server["environment"]), server
    lines = [line for line in log.splitlines() if "--test-env" in line]
    assert lines and all(line.rstrip().endswith("BB_AUDIO, BB_PAD_FILE") for line in lines), lines
    assert str(pad) not in log, log

    # A name outside the allowlist: the launcher refuses at start and says why.
    refused_instance = f"{name}-hooksbad"
    refused_data = exe.parent / f"{brand.ROOT}-test-{refused_instance.lower()}"
    bad_file = root / "server env.txt"
    write(bad_file, b"BB_AUDIO=none\nSHOW24_PVP_SERVICE=127.0.0.1:1\n")
    result = subprocess.run([exe, "-portable", "-test-instance", refused_instance, "--test-env", str(bad_file)],
                            env=env, capture_output=True, timeout=60, creationflags=subprocess.CREATE_NO_WINDOW)
    message = (refused_data / "test-error.txt").read_text(encoding="utf-8", errors="replace")
    expect(result.returncode, 1)
    assert "SHOW24_PVP_SERVICE is not an allowed engine variable" in message, message
    # The one server variable takes a whole number of innings from 1 to 9; anything else stops the start.
    innings = {}
    for value in ("0", "10", "x"):
        bad_innings = root / f"innings {value}.txt"
        write(bad_innings, f"SHOW24_PVP_INNINGS={value}\n".encode("ascii"))
        bad_instance = f"{name}-inn{value}"
        bad_data = exe.parent / f"{brand.ROOT}-test-{bad_instance.lower()}"
        run = subprocess.run([exe, "-portable", "-test-instance", bad_instance, "--test-env", str(bad_innings)],
                             env=env, capture_output=True, timeout=60, creationflags=subprocess.CREATE_NO_WINDOW)
        text = (bad_data / "test-error.txt").read_text(encoding="utf-8", errors="replace")
        expect(run.returncode, 1)
        assert "SHOW24_PVP_INNINGS must be a whole number from 1 to 9" in text, text
        innings[value] = text
    return {"hooks": True, "engine": engine_vars, "log": lines, "refused": message, "innings": innings}


DISCORD_PIPE_DUPLEX = 0x00000003
DISCORD_PIPE_OVERLAPPED = 0x40000000
DISCORD_ERROR_IO_PENDING = 997
DISCORD_ERROR_PIPE_CONNECTED = 535
DISCORD_WAIT_OBJECT_0 = 0


class DiscordOverlapped(ctypes.Structure):
    _fields_ = [("Internal", ctypes.c_size_t), ("InternalHigh", ctypes.c_size_t),
                ("Offset", wintypes.DWORD), ("OffsetHigh", wintypes.DWORD), ("hEvent", wintypes.HANDLE)]


class FakeDiscordPipe:
    """A Discord RPC pipe of the check's own (name in LAUNCHER_FIXTURE_DISCORD_PIPE plus 0): answers the
    handshake with READY and keeps every frame it receives. pywin32 is not available, so ctypes only."""

    def __init__(self):
        self.base = f"\\\\.\\pipe\\show-pc-fixture-discord-ipc-{uuid.uuid4().hex[:10]}-"
        self.frames = []
        self.connections = 0
        self._lock = threading.Condition()
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._serve, daemon=True)
        self._k32 = ctypes.WinDLL("kernel32", use_last_error=True)
        k32 = self._k32
        k32.CreateNamedPipeW.restype = wintypes.HANDLE
        k32.CreateNamedPipeW.argtypes = (wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, wintypes.DWORD,
                                         wintypes.DWORD, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p)
        k32.ConnectNamedPipe.argtypes = (wintypes.HANDLE, ctypes.POINTER(DiscordOverlapped))
        k32.CreateEventW.restype = wintypes.HANDLE
        k32.CreateEventW.argtypes = (ctypes.c_void_p, wintypes.BOOL, wintypes.BOOL, wintypes.LPCWSTR)
        k32.WaitForSingleObject.argtypes = (wintypes.HANDLE, wintypes.DWORD)
        k32.GetOverlappedResult.argtypes = (wintypes.HANDLE, ctypes.POINTER(DiscordOverlapped),
                                           ctypes.POINTER(wintypes.DWORD), wintypes.BOOL)
        k32.ReadFile.argtypes = (wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD,
                                 ctypes.POINTER(wintypes.DWORD), ctypes.POINTER(DiscordOverlapped))
        k32.WriteFile.argtypes = (wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD,
                                  ctypes.POINTER(wintypes.DWORD), ctypes.POINTER(DiscordOverlapped))
        k32.CancelIoEx.argtypes = (wintypes.HANDLE, ctypes.POINTER(DiscordOverlapped))
        k32.DisconnectNamedPipe.argtypes = (wintypes.HANDLE,)
        k32.ResetEvent.argtypes = (wintypes.HANDLE,)
        k32.CloseHandle.argtypes = (wintypes.HANDLE,)

    def start(self):
        self._thread.start()
        return self

    def close(self):
        self._stop.set()
        self._thread.join(timeout=5)

    def wait_frames(self, count, timeout=15):
        with self._lock:
            return self._lock.wait_for(lambda: len(self.frames) >= count, scaled(timeout))

    def frames_snapshot(self):
        with self._lock:
            return list(self.frames)

    def _note_connection(self):
        with self._lock:
            self.connections += 1
            self._lock.notify_all()

    def _record(self, op, payload):
        with self._lock:
            self.frames.append({"op": op, "json": json.loads(payload)})
            self._lock.notify_all()

    def _read(self, pipe, event):
        buffer = ctypes.create_string_buffer(65536)
        done = wintypes.DWORD()
        overlapped = DiscordOverlapped()
        overlapped.hEvent = event
        self._k32.ResetEvent(event)
        started = self._k32.ReadFile(pipe, buffer, 65536, ctypes.byref(done), ctypes.byref(overlapped))
        if not started:
            if ctypes.get_last_error() != DISCORD_ERROR_IO_PENDING:
                return None
            if self._k32.WaitForSingleObject(event, 100) != DISCORD_WAIT_OBJECT_0:
                self._k32.CancelIoEx(pipe, ctypes.byref(overlapped))
                self._k32.WaitForSingleObject(event, 100)
                self._k32.GetOverlappedResult(pipe, ctypes.byref(overlapped), ctypes.byref(done), True)
                return b""
            if not self._k32.GetOverlappedResult(pipe, ctypes.byref(overlapped), ctypes.byref(done), False):
                return None
        return buffer.raw[:done.value]

    def _write(self, pipe, event, data):
        done = wintypes.DWORD()
        overlapped = DiscordOverlapped()
        overlapped.hEvent = event
        self._k32.ResetEvent(event)
        started = self._k32.WriteFile(pipe, data, len(data), ctypes.byref(done), ctypes.byref(overlapped))
        if not started:
            if ctypes.get_last_error() != DISCORD_ERROR_IO_PENDING:
                return False
            if self._k32.WaitForSingleObject(event, 1000) != DISCORD_WAIT_OBJECT_0:
                self._k32.CancelIoEx(pipe, ctypes.byref(overlapped))
                self._k32.WaitForSingleObject(event, 100)
                self._k32.GetOverlappedResult(pipe, ctypes.byref(overlapped), ctypes.byref(done), True)
                return False
            if not self._k32.GetOverlappedResult(pipe, ctypes.byref(overlapped), ctypes.byref(done), False):
                return False
        return done.value == len(data)

    def _serve_client(self, pipe, event):
        reply = json.dumps({"cmd": "DISPATCH", "evt": "READY", "data": {"v": 1}, "nonce": None},
                           separators=(",", ":")).encode("utf-8")
        if not self._write(pipe, event, struct.pack("<II", 1, len(reply)) + reply):
            return
        inbox = b""
        while not self._stop.is_set():
            chunk = self._read(pipe, event)
            if chunk is None:
                return
            if not chunk:
                continue
            inbox += chunk
            while len(inbox) >= 8:
                op, length = struct.unpack("<II", inbox[:8])
                if length > 64 * 1024 or len(inbox) < 8 + length:
                    break
                payload = inbox[8:8 + length]
                inbox = inbox[8 + length:]
                self._record(op, payload)
                if op == 3:  # PING wants a PONG with the same body.
                    self._write(pipe, event, struct.pack("<II", 4, len(payload)) + payload)

    def _serve(self):
        k32 = self._k32
        while not self._stop.is_set():
            pipe = k32.CreateNamedPipeW(self.base + "0", DISCORD_PIPE_DUPLEX | DISCORD_PIPE_OVERLAPPED,
                                        0, 1, 65536, 65536, 0, None)
            if pipe == wintypes.HANDLE(-1).value:
                return
            event = k32.CreateEventW(None, True, False, None)
            overlapped = DiscordOverlapped()
            overlapped.hEvent = event
            connected = bool(k32.ConnectNamedPipe(pipe, ctypes.byref(overlapped)))
            if not connected:
                error = ctypes.get_last_error()
                connected = error == DISCORD_ERROR_PIPE_CONNECTED
                if not connected and error == DISCORD_ERROR_IO_PENDING:
                    while not self._stop.is_set() and k32.WaitForSingleObject(event, 100) != DISCORD_WAIT_OBJECT_0:
                        pass
                    done = wintypes.DWORD()
                    connected = bool(k32.GetOverlappedResult(pipe, ctypes.byref(overlapped), ctypes.byref(done), False))
            if connected:
                self._note_connection()
                self._serve_client(pipe, event)
            k32.CancelIoEx(pipe, None)
            k32.DisconnectNamedPipe(pipe)
            k32.CloseHandle(pipe)
            k32.CloseHandle(event)


def discord_presence(work, exe, env, name):
    """Discord presence: while the fixture (Show 23's stand-in) plays, the launcher's own worker connects
    to a fake Discord pipe named by LAUNCHER_FIXTURE_DISCORD_PIPE, sends the handshake and one
    SET_ACTIVITY with the game's name, art and buttons, and clears it on Stop. With the pipe gone, Play
    still works; turning the setting off clears and sends nothing."""
    instance = f"{name}-discord"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    root = work / "discord-presence"
    root.mkdir(parents=True, exist_ok=True)
    install = data / "fixture-install"
    engine_log = root / "engine.json"
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    stage_bundle(data / "fixture-bundle")
    port, first, second = available_ports()
    server = FakeDiscordPipe().start()
    env = dict(env, LAUNCHER_FIXTURE_DISCORD_PIPE=server.base,
               LAUNCHER_FIXTURE_ENGINE_OUTPUT=str(engine_log),
               LAUNCHER_FIXTURE_SERVER_OUTPUT=str(root / "server.json"),
               LAUNCHER_FIXTURE_SERVER_PORTS=f"{first},{second}", LAUNCHER_FIXTURE_MULTI_PROCESS="1")
    result = {"instance": instance, "frames": None, "clear": None}
    try:
        with session(instance, port, exe, env) as launcher:
            expect(launcher.command("setup-fixture", {"kind": "folder", "install": str(install)}), {"busy": True})
            launcher.wait_command("get-fixture-setup", lambda state: not state["busy"])
            launcher.wait_command("get-fixture", lambda state: not state["checkingRuntime"] and state["ready"])

            settings = launcher.command("get-settings")
            expect(settings["discordPresence"], True)
            expect(settings["discordPresenceNotice"], True)

            expect(launcher.command("play-fixture", {"playerName": "Fixture_Player"}), True)
            assert launcher.wait_command("get-fixture-play", lambda state: state["phase"] == "playing")["phase"] == "playing"
            assert server.wait_frames(2, 15), server.frames_snapshot()
            frames = server.frames_snapshot()
            assert [frame["op"] for frame in frames[:2]] == [0, 1], frames
            expect(frames[0]["json"], {"v": 1, "client_id": "1581873832975794228"})
            set_activity = frames[1]["json"]
            expect(set_activity["cmd"], "SET_ACTIVITY")
            expect(set_activity["args"]["pid"], launcher.pid)
            activity = set_activity["args"]["activity"]
            expect(activity["details"], "Playing MLB The Show 23")
            assert isinstance(activity["timestamps"]["start"], int) and activity["timestamps"]["start"] > 0, activity
            expect(activity["assets"]["large_image"], "show23")
            expect(activity["assets"]["large_text"], "MLB The Show 23")
            expect(activity["assets"]["small_image"], "launcher")
            expect(activity["assets"]["small_text"], "show-pc launcher")
            expect([button["label"] for button in activity["buttons"]], ["Get the launcher", "Join the community"])
            expect([button["url"] for button in activity["buttons"]],
                   ["https://github.com/ChronoRixun/show-pc-launcher/releases/latest",
                    "https://discord.gg/JBuaZCGhxF"])
            shared = json.dumps(set_activity)
            assert "Fixture_Player" not in shared and str(install).lower() not in shared.lower(), shared
            result["frames"] = frames

            expect(launcher.command("stop-fixture-play"), True)
            launcher.wait_command("get-fixture-play", lambda state: state["phase"] == "idle")
            assert server.wait_frames(3, 15), server.frames_snapshot()
            clear = server.frames_snapshot()[2]["json"]
            expect(clear["cmd"], "SET_ACTIVITY")
            expect(clear["args"], {"pid": launcher.pid})
            assert "activity" not in clear["args"], clear
            result["clear"] = clear

            # With no pipe any more, Play still works; the worker logs one line and waits for the next Play.
            server.close()
            expect(launcher.command("play-fixture", {"playerName": "Fixture_Player"}), True)
            assert launcher.wait_command("get-fixture-play", lambda state: state["phase"] == "playing")["phase"] == "playing"
            expect(launcher.command("stop-fixture-play"), True)
            launcher.wait_command("get-fixture-play", lambda state: state["phase"] == "idle")

            # Setting off: the launcher saves it and clears; the notice is remembered once dismissed.
            expect(launcher.command("save-setting", {"key": "discordPresence", "value": "false"}), True)
            settings = launcher.command("get-settings")
            expect(settings["discordPresence"], False)
            expect(launcher.command("save-setting", {"key": "discordPresenceNotice", "value": "dismissed"}), True)
            expect(launcher.command("save-setting", {"key": "discordPresence", "value": "true"}), True)
            settings = launcher.command("get-settings")
            expect(settings["discordPresence"], True)
            expect(settings["discordPresenceNotice"], False)

            # The failed connect above left one line in the launcher's log.
            log_file = data / "data/logs/show-pc.log"
            log = log_file.read_text(encoding="utf-8", errors="replace") if log_file.exists() else ""
            assert "Discord presence:" in log, log
            result["log"] = [line for line in log.splitlines() if "Discord presence:" in line]
    finally:
        server.close()
    result["show26"] = discord_show26_presence(root, data, instance, exe, env)
    return result


def discord_show26_presence(root, data, instance, exe, env):
    """Reuse the disposable launcher with a synthetic Show 26 package and a fresh private pipe."""
    version = "0.1.9"
    feed, _ = show26_part_feed(version, b"presence fixture runtime", runnable=True)
    game = {"game": "show26"}
    dump = root / "app0"
    write(dump / "eboot.bin", b"synthetic executable")
    write(dump / "sce_sys/param.json", b'{"titleId":"PPSA30630","contentVersion":"01.018.000"}')
    control = root / "play-mode.txt"
    control.write_text("ready")
    with game_feed(feed, tag_prefix="") as (port, _), contextlib.closing(FakeDiscordPipe().start()) as server, session(
            instance, available_ports()[0], exe, dict(env, LAUNCHER_FIXTURE_PORT=str(port),
            LAUNCHER_FIXTURE_DISCORD_PIPE=server.base, LAUNCHER_FIXTURE_SHOW26_PLAY=str(control))) as launcher:
        expect(launcher.command("save-setting", {"key": "playerName", "value": "Fixture_Player"}), True)
        expect(launcher.command("check-game-channel", game), True)
        launcher.wait_command("get-game-channel", lambda value: value["phase"] == "available" and not value["busy"], game)
        expect(launcher.command("download-game-channel", {**game, "version": version}), True)
        launcher.wait_command("get-game-channel", lambda value: value["phase"] == "ready", game)
        expect(launcher.command("setup-show26", {"dump": str(dump), "packageVersion": version})["busy"], True)
        assert launcher.wait_command("get-show26-setup", lambda value: not value["busy"])["succeeded"]

        # Confirm the package before asking the stand-in to hold an ordinary Play open.
        expect(launcher.command("save-setting", {"key": "discordPresence", "value": "false"}), True)
        expect(launcher.command("play-show26", {"mode": "online"}), True)
        expect(launcher.wait_command("get-show26-play", lambda value: value["phase"] == "idle")["message"], "")
        expect(server.frames_snapshot(), [])
        expect(launcher.command("save-setting", {"key": "discordPresence", "value": "true"}), True)
        control.write_text("hold")
        try:
            expect(launcher.command("play-show26", {"mode": "online"}), True)
            launcher.wait_command("get-show26-play", lambda value: value["phase"] == "playing")
            assert server.wait_frames(2), server.frames_snapshot()
            expect(server.frames_snapshot()[1]["json"]["args"]["activity"]["details"], "Playing MLB The Show 26")
            path = data / "data/games/show26/run/presence.json"
            temp = path.with_suffix(".json.tmp")
            temp.write_text(json.dumps({"v": 1, "game": "show26", "status_id": 9, "activity": "vsCpu",
                                        "since": 1700000001}), encoding="utf-8")
            temp.replace(path)
            assert server.wait_frames(3), server.frames_snapshot()
            card = server.frames_snapshot()[2]["json"]["args"]["activity"]
            expect(card["details"], "Exhibition vs. CPU")
            expect(card["timestamps"]["start"], 1700000001)
            expect(card["assets"]["large_image"], "show26")
        finally:
            control.write_text("ready")
        launcher.wait_command("get-show26-play", lambda value: value["phase"] == "idle")
        assert server.wait_frames(4), server.frames_snapshot()
        expect(server.frames_snapshot()[3]["json"]["args"], {"pid": launcher.pid})
        return card


def declare_fixture_online(install, enabled=True):
    """Mark the installed server part the way the set assembler marks a pvp-online-v1 set (or unmark it)."""
    version = (install / "manifests/runtime.txt").read_text().strip()
    path = install / "manifests" / version / "server.json"
    manifest = json.loads(path.read_bytes())
    if enabled:
        manifest["pvp_online_v1"] = True
    else:
        manifest.pop("pvp_online_v1", None)
    write(path, json.dumps(manifest).encode("ascii"))


def show23_online(work, exe, env, name, packager):
    """Check legacy Play, account lookup, a failed lookup and a saved opt-out on loopback."""
    instance = f"{name}-s23online"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    root = work / "show23-online"
    install = playable_show23_install(show23_028_install.write_install(root, packager, "0.2.8"))
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    player = "Online_Fixture"
    write(data / "user/properties.json", json.dumps(
        {"show23-install": str(install), "show23-player-name": player}).encode())
    engine_log, server_log, query_log = root / "engine.json", root / "server.json", root / "online.json"
    stopped = Path(str(server_log) + ".stopped")
    mode = root / "online-mode.txt"
    port, first, second = available_ports()
    env = dict(env, LAUNCHER_FIXTURE_ENGINE_OUTPUT=str(engine_log), LAUNCHER_FIXTURE_SERVER_OUTPUT=str(server_log),
               LAUNCHER_FIXTURE_SERVER_PORTS=f"{first},{second}", LAUNCHER_FIXTURE_SHOW23_CONNECTED="1",
               LAUNCHER_FIXTURE_ONLINE_OUTPUT=str(query_log), LAUNCHER_FIXTURE_ONLINE_MODE_FILE=str(mode))
    results = {}
    with session(instance, port, exe, env) as launcher:
        launcher.wait_command("get-show23", lambda state: state["ready"] and not state["checkingRuntime"])
        for case in ("legacy", "default", "fail", "off"):
            for path in (engine_log, server_log, query_log, stopped):
                path.unlink(missing_ok=True)
            write(mode, case.encode("ascii"))
            if case == "default":
                declare_fixture_online(install)
            if case == "off":
                expect(launcher.command("set-show23-online", {"enabled": False}), True)
            offered = case != "legacy"
            # Ending a Play or re-marking the set can start a runtime check; Play waits for it.
            launcher.wait_command("get-show23", lambda state: state["ready"] and not state["checkingRuntime"])
            online = launcher.command("get-show23")["online"]
            expect(online, {"offered": True, "enabled": case != "off", "connected": True}
                   if offered else {"offered": False})
            expect(launcher.command("play-show23", {"playerName": player}), True)
            playing = launcher.wait_command("get-play", lambda state:
                (state["phase"] == "playing" and engine_log.exists() and server_log.exists())
                or state.get("result") not in (None, "stopped"))
            expect(playing["phase"], "playing")
            assert "onlineNotice" not in playing, playing
            engine = json.loads(engine_log.read_bytes())
            server = json.loads(server_log.read_bytes())
            args = ["run", "--install", str(install)]
            if offered:
                stop_file = Path(playing["serverStopFile"])
                expect(stop_file.parent, data / "data/run")
                assert stop_file.is_absolute() and stop_file.match("show23-server-stop-*-*.txt"), stop_file
                args.append(f"--stop-file={stop_file}")
            if case == "off":
                args.append("--online=off")
            expect(server["argv"], args)
            expect(query_log.exists(), case in ("default", "fail"))
            if query_log.exists():
                query = json.loads(query_log.read_bytes())
                expect(query["argv"], ["friend-runtime-env", "--install", str(install)])
                expect(query["environment"]["BB_USER_NAME"], player)
                assert not any(key.startswith("SHOW24_") for key in query["environment"]), query
            assert not any(key.startswith("SHOW24_") for key in server["environment"]), server
            assert "--show24-pvp" not in engine["argv"], engine
            expect(engine["environment"]["BB_USER_NAME"], player)
            expect(engine["environment"].get("BB_LOCAL_ACCOUNT_ID"), "1234567" if case == "default" else None)
            if case == "default":
                expect(server["environment"]["BB_LOCAL_ACCOUNT_ID"], "1234567")
            expect(launcher.command("stop-play"), True)
            ended = launcher.wait_command("get-play", lambda state: state["phase"] == "idle", timeout=90)
            expect(ended["result"], "stopped")
            expect(stopped.exists(), offered)
            if offered:
                expect(ended["serverExitCode"], 0)
                expect(json.loads(stopped.read_bytes()), {"stopFile": str(stop_file)})
                assert not stop_file.exists(), stop_file
            results[case] = {"server": args, "query": query_log.exists(), "stoppedByFile": stopped.exists()}
    return results


def show24_online(work, exe, env, name):
    """Show 24 online play against a loopback fake service: (c) a set without pvp-online-v1 offers no switch
    and plays exactly as before; (b) a capable set has Play online on by default for a new install, and with
    the switch off adds only --stop-file and is stopped through that file; (d) a failing friend-runtime-env
    still starts Play, offline, with the reason on the page; (a) the switch on gives the server the online
    variables and the engine the account and name; Stop and closing the launcher stop the server through
    the file (exit 0, no terminate). A second set declares the Wave 2 capability and enables the three modes
    through the same switch. Support diagnostics reports rule files."""
    instance = f"{name}-s24online"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    root = work / "show24-online"
    game = root / "Show 24 game"
    references = {"base": show24_game_folder(game / "base", False),
                  "update": show24_game_folder(game / "update", True)}
    reference_file = root / "references.json"
    write(reference_file, json.dumps(references).encode("ascii"))
    install = root / "Show 24 install"
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    player = "Online_Fixture"
    write(data / "user/properties.json", json.dumps({"show23-player-name": player}).encode())
    engine_log, server_log, online_log = root / "engine.json", root / "server.json", root / "online.json"
    stopped_marker = Path(str(server_log) + ".stopped")
    online_mode = root / "online-mode.txt"
    match_file = root / "match.json"
    match_requests = Path(str(match_file) + ".requests")
    match_hangs = Path(str(match_file) + ".hangs")
    match_disconnects = Path(str(match_file) + ".disconnects")
    match_banner = "document.getElementById('show24-abandoned-match')"
    abandoned_text = "Your online game stopped responding. Press Stop to leave; nothing is recorded."
    write(online_mode, b"ok")
    write(match_file, b'{"state":"none"}')
    port, first, second = available_ports()
    service_port = available_ports()[0]  # nothing listens there: the fake server never connects
    service = f"127.0.0.1:{service_port}"
    pin = "ab" * 32
    env = dict(env, LAUNCHER_FIXTURE_ENGINE_OUTPUT=str(engine_log), LAUNCHER_FIXTURE_SERVER_OUTPUT=str(server_log),
               LAUNCHER_FIXTURE_SERVER_PORTS=f"{first},{second}", LAUNCHER_FIXTURE_SERVER_HOST="127.0.0.24",
               LAUNCHER_FIXTURE_SHOW24_REFERENCE=str(reference_file), LAUNCHER_FIXTURE_ONLINE_OUTPUT=str(online_log),
               LAUNCHER_FIXTURE_ONLINE_MODE_FILE=str(online_mode),
               LAUNCHER_FIXTURE_MATCH_FILE=str(match_file),
               LAUNCHER_FIXTURE_SHOW24_PVP_SERVICE=service, LAUNCHER_FIXTURE_SHOW24_PVP_PIN=pin,
               # Inherited game variables never reach the server, whatever the switch says.
               SHOW24_PVP_SERVICE="198.51.100.1:1",
               **dict.fromkeys(WAVE_TWO_SWITCHES + WAVE_TWO_OVERRIDES, "fixture-inherited"),
               # The fake server settles for 5 s after its stop file, as a server finishing a match result.
               LAUNCHER_FIXTURE_SERVER_STOP_SECONDS="5")
    results = {}
    show24_shown = "document.getElementById('hero-title').textContent === 'MLB The Show 24'"

    def clear():
        for path in (engine_log, server_log, online_log, stopped_marker):
            path.unlink(missing_ok=True)

    def page(launcher, expression, timeout=20):
        return launcher.wait_command("get-games", lambda _: launcher.evaluate(expression), timeout=timeout)

    def open_tile(launcher):
        launcher.evaluate("document.getElementById('show24').click()")
        page(launcher, show24_shown + " && !document.getElementById('play').disabled")

    def play(launcher):
        # A result left from the session before (stopped, or the refusal of case d) is not this Play's.
        earlier = (None, "stopped", launcher.command("get-show24-play").get("result"))
        page(launcher, "!document.getElementById('play').hidden && !document.getElementById('play').disabled")
        launcher.evaluate("document.getElementById('play').click()")
        state = launcher.wait_command("get-show24-play", lambda state: (
            state["phase"] == "playing" and engine_log.exists() and server_log.exists()) or
            state.get("result") not in earlier)
        assert state["phase"] == "playing", state
        return json.loads(engine_log.read_bytes()), json.loads(server_log.read_bytes())

    def stop(launcher):
        expect(launcher.command("stop-show24-play"), True)
        return launcher.wait_command("get-show24-play", lambda state: state["phase"] == "idle", timeout=90)

    def change_runtime(launcher, operation, version, offered):
        launcher.wait_command("get-show24", lambda state: state.get(offered) == version)
        expect(launcher.command("change-show24-runtime", {"operation": operation, "version": version}), True)
        changed = launcher.wait_command("get-show24-runtime-repair", lambda state: not state["busy"])
        assert changed["success"], changed
        if operation == "rollback":
            # The direct command bypasses the page's refresh after a runtime change.
            launcher.evaluate("window.GameChannelView.refresh()")

    def game_variables(record):
        return {key: value for key, value in record["environment"].items() if key != "BB_MODS_MANIFEST"}

    def no_match_polling(launcher):
        expect(launcher.command("get-show24-play")["online"], False)
        expect(launcher.command("get-show24-match"), {"state": "none"})
        time.sleep(7)  # allow a full poll interval while the page follows Play
        expect(launcher.command("get-show24-play")["phase"], "playing")
        expect(launcher.evaluate(match_banner + ".hidden"), True)
        assert not match_requests.exists(), match_requests
        return 0

    def wait_match_count(path, count, *, within=None):
        deadline = time.monotonic() + (scaled(10) if within is None else within)
        while not path.exists() or len(path.read_bytes().splitlines()) < count:
            if time.monotonic() >= deadline:
                raise AssertionError(f"Timed out waiting for {count} entries in {path.name}")
            time.sleep(0.02)

    def fast_command(launcher, name, check):
        start = time.monotonic()
        value = launcher.command(name)
        elapsed = time.monotonic() - start
        assert elapsed < 0.3, f"{name} took {elapsed * 1000:.0f} ms with the match request hung"
        check(value)
        return round(elapsed * 1000, 1)

    # A test-hooks (rehearsal) build also takes --test-env: its one server variable, the innings, reaches
    # the server with online play only.
    image = exe.read_bytes()
    hooks = TEST_HOOKS_MARKER in image or TEST_HOOKS_MARKER.decode().encode("utf-16-le") in image
    flags = ()
    if hooks:
        innings_file = root / "test env.txt"
        write(innings_file, b"SHOW24_PVP_INNINGS=3\n")
        flags = ("--test-env", str(innings_file))
    innings = {"SHOW24_PVP_INNINGS": "3"} if hooks else {}
    with session(instance, port, exe, env, flags=flags) as launcher:
        expect(launcher.command("setup-show24", {"kind": "folder", "base": str(game / "base"),
                                                 "update": str(game / "update"), "install": str(install)}), {"busy": True})
        setup_state = launcher.wait_command("get-show24-setup", lambda state: not state["busy"])
        assert setup_state["stages"]["finish"]["state"] == "done", setup_state
        stage_bundle(data / "show24-bundle", game="show24")
        expect(launcher.command("verify-show24"), True)
        launcher.wait_command("get-show24-verify", lambda state: not state["busy"])
        # The runtime is installed by the first Play.
        launcher.wait_command("get-show24", lambda state: not state["checkingRuntime"] and
                              (state["ready"] or state["runtimeFresh"]))

        # (c) A set without the capability: no switch, and Play exactly as before.
        status = launcher.command("get-show24")
        expect(status["online"], {"offered": False})
        open_tile(launcher)
        expect(launcher.evaluate("document.getElementById('online-panel').hidden"), True)
        engine, server = play(launcher)
        expect(server["argv"], ["run", "--install", str(install)])
        expect(game_variables(server), {"SHOW24_BUILD": "0100"})
        assert "BB_LOCAL_ACCOUNT_ID" not in engine["environment"], engine
        assert "--show24-pvp" not in engine["argv"], engine["argv"]
        expect(engine["environment"]["BB_USER_NAME"], player)
        assert not online_log.exists()
        polls = no_match_polling(launcher)
        expect(stop(launcher)["result"], "stopped")
        assert not stopped_marker.exists(), "A server without the capability is stopped as before"
        results["show24-online-gated"] = {"status": status["online"], "server": server["argv"], "matchRequests": polls}
        clear()

        # (b) A pvp-online-v1 set with the switch off: only --stop-file, and the stop goes through the file.
        declare_fixture_online(install)
        status = launcher.wait_command("get-show24", lambda state: state["online"]["offered"])
        # A new install has Play online on by default; this check turns it off first.
        expect(status["online"], {"offered": True, "enabled": True, "connected": True})
        open_tile(launcher)
        page(launcher, "document.getElementById('online-play').checked && !document.getElementById('online-play').disabled")
        launcher.evaluate("document.getElementById('online-play').click()")
        status = launcher.wait_command("get-show24", lambda state: not state["online"]["enabled"])
        expect(status["online"], {"offered": True, "enabled": False, "connected": True})
        page(launcher, "!document.getElementById('online-panel').hidden && "
             "!document.getElementById('online-play').checked && !document.getElementById('online-play').disabled")
        expect(launcher.evaluate("document.getElementById('online-name').value"), player)
        panel = launcher.evaluate("document.getElementById('online-panel').textContent")
        assert "Play online" in panel and "the friend challenge, Online Rated and DD Casual, plus Ranked Seasons, Events and Battle Royale" in panel, panel
        launcher.evaluate("document.getElementById('online-panel').scrollIntoView()")
        launcher.screenshot(work / "show24-online-panel.png")
        engine, server = play(launcher)
        expect(server["argv"][:3], ["run", "--install", str(install)])
        expect(len(server["argv"]), 4)
        stop_option = server["argv"][3]
        assert stop_option.startswith("--stop-file="), server
        stop_file = Path(stop_option.split("=", 1)[1])
        expect(stop_file.parent, data / "data/run")
        expect(game_variables(server), {"SHOW24_BUILD": "0100"})
        assert "BB_LOCAL_ACCOUNT_ID" not in engine["environment"], engine
        assert "--show24-pvp" not in engine["argv"], engine["argv"]
        assert not online_log.exists()
        polls = no_match_polling(launcher)
        expect(stop(launcher)["result"], "stopped")
        expect(json.loads(stopped_marker.read_bytes()), {"stopFile": str(stop_file)})
        assert not stop_file.exists(), stop_file
        results["show24-online-off"] = {"status": status["online"], "server": server["argv"], "matchRequests": polls}
        clear()

        # (d) The switch on and friend-runtime-env fails: Play still starts, offline, and says why.
        page(launcher, "!document.getElementById('online-play').disabled && !document.getElementById('play').disabled")
        launcher.evaluate("document.getElementById('online-play').click()")
        launcher.wait_command("get-show24", lambda state: state["online"]["enabled"])
        page(launcher, "document.getElementById('online-play').checked && document.getElementById('online-status').hidden")
        write(online_mode, b"fail")
        page(launcher, "!document.getElementById('play').disabled")
        engine, server = play(launcher)
        # The server got no online variables, the engine no session argument, and the page says why.
        expect(game_variables(server), {"SHOW24_BUILD": "0100"})
        assert "BB_LOCAL_ACCOUNT_ID" not in engine["environment"], engine
        assert "--show24-pvp" not in engine["argv"], engine["argv"]
        expect(len(server["argv"]), 4)
        assert server["argv"][3].startswith("--stop-file="), server
        notice = launcher.command("get-show24-play")
        expect((notice["online"], notice.get("onlineNotice")), (False, "onlineExit"))
        expect(json.loads(online_log.read_bytes())["argv"], ["friend-runtime-env", "--install", str(install)])
        page(launcher, "document.getElementById('play-online-notice').textContent.includes('Playing offline this time')")
        results["show24-online-env-fails"] = {"result": "offline", "code": notice.get("onlineNotice"),
                                              "message": launcher.evaluate(
                                                  "document.getElementById('play-online-notice').textContent")}
        expect(stop(launcher)["result"], "stopped")
        clear()

        # (a) The switch on: the online variables, the account and name, a busy switch, Stop through the file.
        write(online_mode, b"ok")
        engine, server = play(launcher)
        query = json.loads(online_log.read_bytes())
        expect(query["argv"], ["friend-runtime-env", "--install", str(install)])
        expect(query["flags"], 1)  # python -B
        variables = game_variables(server)
        expect(variables, {"SHOW24_BUILD": "0100", "SHOW24_PVP_SERVICE": service, "SHOW24_PVP_TLS_PIN": pin,
                           "SHOW24_PVP_ENGINE": engine["argv"][0], "SHOW24_PVP_DD_CASUAL": "1",
                           "SHOW24_PVP_DD_FRIEND": "1", "SHOW24_PVP_NAME": player, **innings})
        # Online play: the engine also gets --show24-pvp (its session and relay hooks), last.
        expect(engine["argv"][-3:], ["--local-service-ca", str(install / "data/profiles/default/server/ca.pem"),
                                     "--show24-pvp"])
        expect(Path(engine["argv"][0]).name, "bb-probe.exe")
        assert not set(WAVE_TWO_SWITCHES + WAVE_TWO_OVERRIDES) & set(server["environment"]), server
        expect(game_variables(query), variables)
        expect((engine["environment"]["BB_LOCAL_ACCOUNT_ID"], engine["environment"]["BB_USER_NAME"]), ("1234567", player))
        stop_file = Path(server["argv"][3].split("=", 1)[1])
        expect(launcher.command("set-show24-online", {"enabled": False}), False)
        page(launcher, "document.getElementById('online-play').disabled && "
             "document.getElementById('online-status').textContent === 'Changes apply the next time you Play.'")
        expect(launcher.command("get-show24")["online"]["enabled"], True)
        expect(launcher.command("get-show24-play")["online"], True)
        page(launcher, match_banner + ".hidden")
        launcher.wait_command("get-show24-play", lambda _: match_requests.exists())
        write(match_file, b"hang")
        # A command issued while the fake hangs must still return, even when the banner polls too.
        launcher.evaluate("void window.executeCommand('get-show24-match').catch(console.error)")
        wait_match_count(match_hangs, 1)
        match_ms = fast_command(launcher, "get-show24-match", lambda value: expect(value, {"state": "none"}))
        games_ms = fast_command(launcher, "get-games",
                                lambda value: expect(any(game["key"] == "show24" for game in value), True))
        assert not match_disconnects.exists(), "The first hung request already ended"
        write(match_file, b'{"state":"abandoned","mode":"dd_casual","since":1765100000,'
                          b'"message":"Fixture server message","label":"Fixture label","match":"ab12cd34"}')
        page(launcher, f"!{match_banner}.hidden && {match_banner}.textContent === {json.dumps(abandoned_text)}")
        match_status = {"state": "abandoned", "mode": "dd_casual", "since": 1765100000}
        expect(launcher.command("get-show24-match"), match_status)
        write(match_file, b'{"state":"none"}')
        page(launcher, match_banner + ".hidden")
        write(match_file, json.dumps(match_status).encode("ascii"))
        page(launcher, "!" + match_banner + ".hidden")
        write(match_file, b"hang")
        wait_match_count(match_hangs, 2)
        wait_match_count(match_disconnects, 1)
        expect(len(match_disconnects.read_bytes().splitlines()), 1)
        # Stop: after about a second the page says the server is saving and Play stays unavailable.
        stop_start = time.monotonic()
        stop_ms = fast_command(launcher, "stop-show24-play", lambda value: expect(value, True))
        while not stop_file.exists() and time.monotonic() - stop_start < 0.7:
            time.sleep(0.02)
        assert stop_file.exists(), "The stop file was delayed by the hung match request"
        stop_file_ms = round((time.monotonic() - stop_start) * 1000, 1)
        wait_match_count(match_disconnects, 2, within=0.7)
        page(launcher, match_banner + ".hidden")
        expect(launcher.command("get-show24-match"), {"state": "none"})
        launcher.wait_command("get-show24-play", lambda state: state["phase"] == "saving", timeout=20)
        page(launcher, "document.getElementById('stop-play').textContent === 'Saving your match result…' && "
             "document.getElementById('stop-play').disabled && document.getElementById('play').hidden && "
             "document.getElementById('play-saving').textContent.includes('finishing the last online game')")
        launcher.screenshot(work / "show24-online-saving.png")
        ended = launcher.wait_command("get-show24-play", lambda state: state["phase"] == "idle", timeout=90)
        expect((ended["result"], ended.get("serverStopTimedOut")), ("stopped", None))
        # Internal status: the server's exit code and the stop file in use.
        expect((ended.get("serverExitCode"), ended.get("serverTerminated"), ended.get("serverStopFile")),
               (0, None, str(stop_file)))
        expect(json.loads(stopped_marker.read_bytes()), {"stopFile": str(stop_file)})
        assert not stop_file.exists(), stop_file
        write(match_file, b"hang")
        clear()

        # Confirm closing with a request hung. The launcher cancels it, shows saving, then closes.
        engine, server = play(launcher)
        stop_file = Path(server["argv"][3].split("=", 1)[1])
        wait_match_count(match_hangs, 3)
        launcher.evaluate("void window.requestLauncherClose()")
        page(launcher, "!!document.querySelector('#message-box.visible')")
        expect(launcher.evaluate("document.querySelector('#message-box.visible .mb-content')?.textContent || ''"),
               "Closing stops the game and local server.")
        expect(len(match_disconnects.read_bytes().splitlines()), 2)
        launcher.evaluate("""(() => {
            const buttons = [...document.querySelectorAll('#message-box.visible button')];
            buttons.find(button => button.textContent === 'Stop and close').click();
        })()""")
        wait_match_count(match_disconnects, 3, within=0.7)
        closing = page(launcher, "document.getElementById('play-saving').textContent.includes("
                       "'The launcher closes when this is done.')", timeout=20)
        assert launcher.process.poll() is None, "The launcher closed before the server finished"
        launcher.screenshot(work / "show24-online-closing.png")
        expect(launcher.command("get-show24-play")["phase"], "saving")
        launcher.process.wait(timeout=scaled(90))
        expect(json.loads(stopped_marker.read_bytes()), {"stopFile": str(stop_file)})
        results["show24-online-on"] = {"server": variables, "engine": {
            key: engine["environment"][key] for key in ("BB_LOCAL_ACCOUNT_ID", "BB_USER_NAME")}, "closed": True,
            "match": {"status": match_status, "banner": abandoned_text, "clearedOnNone": True, "clearedOnStop": True,
                      "requests": len(match_requests.read_bytes().splitlines()), "recoveredAfterTimeout": True,
                      "hungMatchMs": match_ms, "hungGamesMs": games_ms, "hungStopMs": stop_ms,
                      "stopFileMs": stop_file_ms, "cancelledOnClose": True}}

    # Publish a synthetic set over loopback so the real assembler writes the installed capability.
    write(match_file, b'{"state":"none"}')
    beta_one = (install / "manifests/runtime.txt").read_text().strip()
    wave_two = "2.0.0"
    draft = root / "wave2-draft"
    stage_bundle(draft, wave_two, game="show24")
    assets = RUNTIME_SET["build"](draft, wave_two, "show24", "1.7.0",
                                  capabilities=["pvp-online-v1", "pvp-dd-modes-v1"])
    source = SimpleNamespace(repo="ChronoRixun/show24-pc", sets={wave_two: assets}, tampered={})
    game_channel = {"game": "show24"}
    with game_feed(source) as (feed_port, _), session(
            instance, available_ports()[0], exe, dict(env, LAUNCHER_FIXTURE_PORT=str(feed_port)), flags=flags) as launcher:
        expect(launcher.command("check-game-channel", game_channel), True)
        offer = launcher.wait_command("get-game-channel", lambda state: not state["busy"], game_channel)
        expect((offer["phase"], offer["latest"]), ("available", wave_two))
        launcher.wait_command("get-show24", lambda state: not state["checkingRuntime"], timeout=40)
        expect(launcher.command("download-game-channel", {**game_channel, "version": wave_two}), True)
        fetched = launcher.wait_command("get-game-channel", lambda state: not state["busy"], game_channel, timeout=45)
        expect(fetched["phase"], "ready")
        change_runtime(launcher, "update", wave_two, "runtimeUpdateVersion")
        installed_manifest = install / "manifests" / wave_two / "server.json"
        expect(json.loads(installed_manifest.read_bytes())["pvp_dd_modes_v1"], True)

        # Roll back before Play reserves the profile for the newer server version.
        change_runtime(launcher, "rollback", beta_one, "runtimeRollbackVersion")
        open_tile(launcher)
        clear()
        engine, server = play(launcher)
        expect(game_variables(server), {**variables, "SHOW24_PVP_ENGINE": engine["argv"][0]})
        expect(game_variables(json.loads(online_log.read_bytes())), game_variables(server))
        expect(stop(launcher)["result"], "stopped")
        change_runtime(launcher, "update", wave_two, "runtimeUpdateVersion")

        open_tile(launcher)
        clear()
        engine, server = play(launcher)
        wave_two_env = dict.fromkeys(WAVE_TWO_SWITCHES, "1")
        expect(game_variables(server), {**variables, "SHOW24_PVP_ENGINE": engine["argv"][0], **wave_two_env})
        expect(game_variables(json.loads(online_log.read_bytes())), game_variables(server))
        expect(stop(launcher)["result"], "stopped")
        launcher.wait_command("get-show24", lambda state: state.get("runtimeRollbackBlocked", False))

        expect(launcher.command("set-show24-online", {"enabled": False}), True)
        clear()
        _, server = play(launcher)
        expect(game_variables(server), {"SHOW24_BUILD": "0100"})
        assert not online_log.exists()
        expect(stop(launcher)["result"], "stopped")

        expect(launcher.command("set-show24-online", {"enabled": True}), True)
        expect(launcher.command("save-setting", {"key": "offline", "value": "true"}), True)
        expect(launcher.command("get-show24")["online"], {"offered": True, "enabled": True, "connected": False})
        clear()
        _, server = play(launcher)
        expect(game_variables(server), {"SHOW24_BUILD": "0100"})
        assert not online_log.exists()
        expect(stop(launcher)["result"], "stopped")
        absent, present = [], []
        for filename, contents in (("pvp-events.json", b"fixture event"), ("pvp-battle-royale.json", b"fixture rules")):
            rule = install / "data/profiles/default/server" / filename
            absent.append(f"Show 24 {filename}: absent")
            present.append(f"Show 24 {filename}: present ({len(contents)} bytes)")
            report = launcher.command("get-support-diagnostics")["text"]
            assert absent[-1] in diagnostic_section(report, "MLB The Show 24"), report
            write(rule, contents)
            report = launcher.command("get-support-diagnostics")["text"]
            assert present[-1] in diagnostic_section(report, "MLB The Show 24"), report
            assert contents.decode("ascii") not in report, report
        results["show24-online-rule-diagnostics"] = {"absent": absent, "present": present}

        results["show24-online-wave2"] = {"online": wave_two_env, "switchOff": {}, "offline": {},
                                          "afterRollback": {}, "rollbackBlockedAfterPlay": True}
    return results


def show24_online_checks(report, work, exe, env, name):
    outcome = {}

    def run_all():
        try:
            outcome.update(show24_online(work, exe, env, name))
        except Exception as error:
            outcome["error"] = error
        return outcome

    def case(label):
        if not outcome:
            run_all()
        if label in outcome:
            return outcome[label]
        raise outcome.get("error") or AssertionError(f"{label} did not run")

    for label in SHOW24_ONLINE_CASES:
        report.check(label, lambda label=label: case(label))


def roster_command(launcher, command, payload):
    result = launcher.command(command, payload)
    if result.get("pending"):
        return launcher.wait_command("get-roster-job", lambda reply: not reply.get("pending"),
                                     {"game": payload["game"], "id": result["pending"]})
    return result


def show23_roster_saves(work, exe, env, name):
    instance = f"{name}-s23roster"
    data = exe.parent / f"{brand.ROOT}-test-{instance}"
    install = work / "roster-install"
    install.mkdir()
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    write(data / "user/properties.json", json.dumps({"show23-install": str(install)}).encode())
    slot = "ROST0123456789ABCDEF"
    payload = "Synthetic lineup".encode()
    source = work / "shared"
    target = install / "data/profiles/default/engine/user/savedata/1/CUSA35521"
    exported = work / "fixture-roster.zip"
    write(source / slot / "SAVE_000.dat", payload)
    write(source / f"{slot}.sce_sys/icon0.png", b"Synthetic icon")
    write(source / f"{slot}.sce_sys/param.bin", bytes(1328))
    port, _, _ = available_ports()
    game = {"game": "show23"}
    with session(instance, port, exe, env) as launcher:
        tiles = launcher.command("get-games")
        expect([tile["key"] for tile in tiles if tile["features"].get("rosterSaves")], ["show23", "show24"])
        expect(launcher.command("get-mods", game)["rosterSaves"]["saves"], [])
        expect("rosterSaves" in launcher.command("get-mods", {"game": "show20"}), False)
        expect(launcher.command("get-mods", {"game": "show24"})["rosterSaves"]["singleActive"], True)
        imported = roster_command(launcher, "install-roster-save", {**game, "path": str(source), "kind": "folder"})
        expect(imported["installed"], 1)
        saves = launcher.command("get-mods", game)["rosterSaves"]["saves"]
        expect([(row["name"], row["title"], row["size"]) for row in saves], [(slot, slot, len(payload) + 14 + 1328)])
        expect(roster_command(launcher, "export-roster-save", {**game, "name": slot, "path": str(exported)})["success"], True)
        with ZipFile(exported) as archive:
            expect(archive.read(f"{slot}/SAVE_000.dat"), payload)
            expect(archive.read(f"{slot}.sce_sys/icon0.png"), b"Synthetic icon")
        expect(roster_command(launcher, "remove-roster-save", {**game, "name": slot}), {"success": True})
        expect(launcher.command("get-mods", game)["rosterSaves"]["saves"], [])
        expect((target / slot).exists(), False)
        expect((target / f"{slot}.sce_sys").exists(), False)
        stage = target / ".roster-remove-0123456789abcdef"
        write(stage / slot / "SAVE_000.dat", payload)
        with (install / "manifests/runtime.lock").open("r+b"):
            during_play = launcher.command("get-mods", game)["rosterSaves"]
            expect(during_play["running"], True)
            expect(during_play["saves"], [])
            blocked = roster_command(launcher, "install-roster-save", {**game, "path": str(source), "kind": "folder"})
            expect(blocked["error"], "playing")
            expect((target / slot).exists(), False)
        expect(len(launcher.command("get-mods", game)["rosterSaves"]["saves"]), 1)
        expect(roster_command(launcher, "remove-roster-save", {**game, "name": slot})["success"], True)
    return {"installed": imported["installed"], "listed": len(saves), "exportBytes": len(payload), "removed": True}


def show24_roster_saves(work, exe, env, name):
    instance = f"{name}-s24roster"
    data = exe.parent / f"{brand.ROOT}-test-{instance}"
    install = work / "show24-roster-install"
    install.mkdir()
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    write(data / "user/properties.json", json.dumps({"show24-install": str(install)}).encode())
    first, second = "ROST0123456789ABCDEF", "ROST1111111111111111"
    source, other = work / "s24-source", work / "s24-other"
    active = install / "data/profiles/default/engine/user/savedata/1/CUSA43942"
    inactive = install / "data/profiles/default/engine/roster-saves-inactive/CUSA43942"
    write(source / first / "SAVE_000.dat", b"Synthetic first")
    write(source / f"{first}.sce_sys/param.bin", b"Synthetic first metadata".ljust(1328, b"\0"))
    write(other / second / "SAVE_000.dat", b"Synthetic second")
    write(other / f"{second}.sce_sys/param.bin", b"Synthetic second metadata".ljust(1328, b"\0"))
    port, _, _ = available_ports()
    game = {"game": "show24"}
    with session(instance, port, exe, env) as launcher:
        def rows():
            return launcher.command("get-mods", game)["rosterSaves"]
        expect(rows()["singleActive"], True)
        expect(roster_command(launcher, "install-roster-save", {**game, "path": str(source), "kind": "folder"})["installed"], 1)
        expect(rows()["saves"][0]["active"], True)
        offer = roster_command(launcher, "install-roster-save", {**game, "path": str(other), "kind": "folder"})
        expect(offer["needsChoice"], True)
        expect((active / second).exists(), False)
        expect(roster_command(launcher, "install-roster-save", {**game, "path": str(other), "kind": "folder", "activation": "inactive"})["installed"], 1)
        expect([(row["name"], row["active"]) for row in rows()["saves"]], [(first, True), (second, False)])
        expect((inactive / second / "SAVE_000.dat").read_bytes(), b"Synthetic second")
        # Holding the same shared lease as Play exercises the native command guard without a game.
        with (install / "manifests/runtime.lock").open("r+b"):
            expect(rows()["running"], True)
            for command in ("make-roster-active", "park-roster-save", "remove-roster-save"):
                expect(roster_command(launcher, command, {**game, "name": second, "inactive": True})["error"], "playing")
            expect(roster_command(launcher, "install-roster-save", {**game, "path": str(source), "kind": "folder", "activation": "active"})["error"], "playing")
            clash = roster_command(launcher, "install-roster-save", {**game, "path": str(source), "kind": "folder", "activation": "inactive"})
            expect(clash["clashes"], [first])
            copied = roster_command(launcher, "install-roster-save", {**game, "path": str(source), "kind": "folder", "activation": "inactive", "approvedClashes": [first]})
            expect((copied["installed"], copied["renamed"]), (1, 1))
        expect(roster_command(launcher, "make-roster-active", {**game, "name": second})["success"], True)
        expect((active / second / "SAVE_000.dat").read_bytes(), b"Synthetic second")
        expect((inactive / first / "SAVE_000.dat").read_bytes(), b"Synthetic first")
        for name_, parked in ((first, True), (second, False)):
            output = work / f"{name_}-show24.zip"
            expect(roster_command(launcher, "export-roster-save", {**game, "name": name_, "inactive": parked, "path": str(output)})["success"], True)
            with ZipFile(output) as archive:
                expect(archive.read(f"{name_}/SAVE_000.dat"), b"Synthetic first" if parked else b"Synthetic second")
        # A manual extra save is reported; choosing one parks every other active slot.
        manual = "ROST2222222222222222"
        write(active / manual / "SAVE_000.dat", b"Synthetic manual")
        expect(rows()["multipleActive"], True)
        expect(roster_command(launcher, "make-roster-active", {**game, "name": second})["success"], True)
        expect(rows().get("multipleActive", False), False)
        for row in rows()["saves"]:
            expect(roster_command(launcher, "remove-roster-save", {**game, "name": row["name"], "inactive": not row["active"]})["success"], True)
        expect(rows()["saves"], [])
    return {"activeInactive": True, "swap": True, "bothExports": True, "runningBlocked": True, "inactiveInstallDuringPlay": True, "multipleActive": True, "removed": True}


def show23_mod_overlay(work, exe, env, name, packager):
    """Play the same enabled packs against both kinds of Show 23 runtime."""
    instance = f"{name}-s23mods"
    data = exe.parent / f"{brand.ROOT}-test-{instance}"
    root = work / "show23-mods"
    install = playable_show23_install(show23_028_install.write_install(root, packager, "0.2.8"))
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    write(data / "user/properties.json", json.dumps(
        {"show23-install": str(install), "show23-player-name": "Fixture_Player"}).encode("utf-8"))
    base = root / "base"
    mods = install / "data/mods"
    write(base / "PS4/uniform.bin", b"original")
    write(base / "CROSS/away.bin", b"redirect")
    write(base / "FRONTEND/STATS/ROSTER.DAT", b"Synthetic stock roster")
    write(base / "FRONTEND/STATS/ROSTER_MTO.DAT", b"Synthetic roster redirect")
    write(mods / "Translation/pack.json", b'{"files":[{"path":"PS4/uniform.bin","source":"uniform.txt"}]}')
    write(mods / "Translation/uniform.txt", b"replacement")
    write(mods / "Uniform/pack.json", b'{"redirects":[{"path":"PS4/uniform.bin","source":"CROSS/away.bin"},'
          b'{"path":"FRONTEND/STATS/ROSTER.DAT","source":"FRONTEND/STATS/ROSTER_MTO.DAT"}]}')
    broken = mods / "Broken/pack.json"
    invalid = (b'{"redirects":[{"path":"PS4/valid.bin","source":"CROSS/away.bin"},'
               b'{"path":"PS4/invalid.bin","source":"CROSS/missing.bin"}]}')
    write(broken, invalid)
    write(mods / "load-order.txt", b"+Translation\n+Broken\n+Uniform\n")
    trace_file = root / "engine.json"
    port, first, second = available_ports()
    env = dict(env, LAUNCHER_FIXTURE_ENGINE_OUTPUT=str(trace_file),
               LAUNCHER_FIXTURE_SERVER_PORTS=f"{first},{second}", BB_MODS_MANIFEST=str(root / "ignored.txt"))

    def fingerprint():
        result = subprocess.run([exe, "-selftest", "fingerprint", install], capture_output=True, env=env,
                                timeout=30, creationflags=subprocess.CREATE_NO_WINDOW)
        assert result.returncode == 0, result.stdout
        return json.loads(result.stdout)

    rounds = {}
    for capable in (False, True):
        if capable:
            declare_fixture_overlay(install)
            included = fingerprint()
            expect([row["value"] for row in included["parts"] if row["key"] == "packs"], ["2"])
            broken.unlink()
            expect(fingerprint()["digest"], included["digest"])
            write(broken, invalid)
        with session(instance, port, exe, env) as launcher:
            listed = launcher.command("get-mods", {"game": "show23"})
            expect(listed["supported"], capable)
            expect(next(row for row in listed["mods"] if row["name"] == "Uniform")["rosterWarning"], True)
            launcher.wait_command("get-show23", lambda state: state["ready"] and not state["checkingRuntime"])
            launcher.evaluate("document.getElementById('show23').click()")
            expect(launcher.command("play-show23", {"playerName": "Fixture_Player"}), True)
            playing = launcher.wait_command("get-play", lambda state:
                (state["phase"] == "playing" and trace_file.exists()) or state.get("result") not in (None, "stopped"))
            expect(playing["phase"], "playing")
            if capable:
                slot = "ROST1234567890ABCDEF"
                source = root / "shared"
                write(source / slot / "SAVE_000.dat", b"Synthetic lineup during Play")
                request = {"game": "show23", "name": slot}
                expect(roster_command(launcher, "install-roster-save", {**request, "path": str(source), "kind": "folder"})["installed"], 1)
                expect(launcher.command("remove-roster-save", request)["error"], "playing")
            trace = json.loads(trace_file.read_bytes())
            assert not visible_windows(trace["pid"]), trace
            if capable:
                manifest = Path(trace["environment"]["BB_MODS_MANIFEST"])
                expect(manifest.parent, mods)
                expect(manifest.read_bytes(), b"BBMODS1\nF\tPS4/uniform.bin\tTranslation/uniform.txt\n"
                       b"R\tPS4/uniform.bin\tCROSS/away.bin\n"
                       b"R\tFRONTEND/STATS/ROSTER.DAT\tFRONTEND/STATS/ROSTER_MTO.DAT\n")
                expect((playing["modsSkipped"], playing["modName"]), (1, "Broken"))
                assert "missing.bin" in playing["modReason"], playing
            else:
                assert "BB_MODS_MANIFEST" not in trace["environment"], trace
                assert "modsSkipped" not in playing, playing
            expect(launcher.command("stop-play"), True)
            stopped = launcher.wait_command("get-play", lambda state: state["phase"] == "idle")
            expect(stopped["result"], "stopped")
            assert not list(mods.glob(".overlay-*.txt"))
            trace_file.unlink()
            rounds["supporting" if capable else "legacy"] = {"playing": playing, "trace": trace}
    expect((base / "PS4/uniform.bin").read_bytes(), b"original")
    assert not listening(LOOPBACK, first) and not listening(LOOPBACK, second)
    return {"rounds": rounds, "matchData": included, "packContentUnchanged": True}


def mod_zip_import(work, exe, env, name, packager):
    """Add mod (.zip) from the Mods page: legacy-code-page names as WinRAR writes them, then a WinZip
    AES pack with a wrong and then the right password."""
    instance = f"{name}-modzip"
    data = exe.parent / f"{brand.ROOT}-test-{instance}"
    root = work / "mod-zip"
    install = playable_show23_install(show23_028_install.write_install(root, packager, "0.2.8"))
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    write(data / "user/properties.json", json.dumps(
        {"show23-install": str(install), "show23-player-name": "Fixture_Player"}).encode("utf-8"))
    mods = install / "data/mods"
    pack = b'{"name":"Synthetic translation","files":[{"path":"PS4/text.bin","source":"es/text.bin"}]}'
    top = "Traducci\u00f3n en espa\u00f1ol 1.01"
    legacy = root / f"{top}.zip"
    legacy.write_bytes(winzip_aes.zip_bytes([
        winzip_aes.entry(f"{top}/pack.json".encode("cp437"), pack, method=0),
        winzip_aes.entry(f"{top}/es/text.bin".encode("cp437"), b"synthetic text", method=8),
        winzip_aes.entry(f"{top}/es/a\u00f1o.txt".encode("cp437"), b"synthetic", method=0)]))
    password = "fixture-pass"
    locked = root / "Locked pack.zip"
    locked.write_bytes(winzip_aes.zip_bytes([
        winzip_aes.entry(b"Locked/pack.json", pack, password=password, strength=1, version=1, method=8),
        winzip_aes.entry(b"Locked/es/text.bin", b"synthetic secret", password=password, strength=3, version=2, method=0, seed=9),
        winzip_aes.entry(b"Locked/readme.txt", b"plain", method=8)]))
    port = available_ports()[0]
    shots = {}
    with session(instance, port, exe, env) as launcher:
        def page(expression, timeout=20):
            return launcher.wait_command("get-games", lambda _: launcher.evaluate(expression), timeout=timeout)

        def mods_listed(wanted):
            return launcher.wait_command("get-mods", lambda state: wanted in [row["name"] for row in state["mods"]],
                                         {"game": "show23"})

        launcher.wait_command("get-show23", lambda state: state["ready"] and not state["checkingRuntime"])
        launcher.evaluate("document.getElementById('show23').click()")
        launcher.evaluate("document.getElementById('mods').click()")
        panel = "document.getElementById('show23-mods-panel')"
        add = f"{panel}.querySelector('.content-packs-add-zip')"
        page(f"!!{add}")
        launcher.evaluate(f"""(() => {{
            const picks = {json.dumps([str(legacy), str(locked)])};
            const native = window.executeCommand;
            window.executeCommand = (name, payload) => name === 'browse-file' ? Promise.resolve(picks.shift()) : native(name, payload);
        }})()""")
        launcher.evaluate(f"{add}.click()")
        mods_listed(top)
        expect((mods / top / "es" / "a\u00f1o.txt").read_bytes(), b"synthetic")
        expect((mods / top / "es/text.bin").read_bytes(), b"synthetic text")

        dialog = "document.getElementById('zip-password-dialog')"
        error = "document.getElementById('zip-password-error')"
        # The list redraws after an install: click the new button, not the one it replaced.
        page(f"{panel}.querySelector('[data-name=\"' + {json.dumps(top)} + '\"]') !== null && !!{add}")
        launcher.evaluate(f"{add}.click()")
        status = f"{panel}.querySelector('.content-packs-status')"
        try:
            page(f"!{dialog}.hidden")
        except TimeoutError:
            seen = launcher.evaluate(f"({{dialog: {dialog}.hidden, status: {status}.textContent, "
                                     "focus: document.activeElement && document.activeElement.id})")
            raise AssertionError(f"No password dialog: {seen}")
        focused = launcher.evaluate("document.activeElement && document.activeElement.id")
        expect(focused, "zip-password")
        intro = launcher.evaluate("document.getElementById('zip-password-intro').textContent")
        assert "Locked pack.zip" in intro, intro
        shot = work / "mod-zip-password.png"
        launcher.screenshot(shot)
        shots["dialog"] = str(shot)
        launcher.evaluate("document.getElementById('zip-password').value = 'wrong-pass';"
                          "document.getElementById('zip-password-submit').click()")
        page(f"!{dialog}.hidden && !{error}.hidden && {error}.textContent.includes('That password is wrong') && "
             "document.getElementById('zip-password').value === ''")
        assert not (mods / "Locked").exists()
        assert not [path for path in mods.iterdir() if path.name.startswith(".staging-")]
        shot = work / "mod-zip-wrong-password.png"
        launcher.screenshot(shot)
        shots["wrong"] = str(shot)
        launcher.evaluate(f"document.getElementById('zip-password').value = {json.dumps(password)};"
                          "document.getElementById('zip-password-submit').click()")
        mods_listed("Locked")
        page(f"{dialog}.hidden && document.getElementById('zip-password').value === ''")
        expect((mods / "Locked/es/text.bin").read_bytes(), b"synthetic secret")
        expect((mods / "Locked/readme.txt").read_bytes(), b"plain")
        expect((mods / "Locked/pack.json").read_bytes(), pack)
    # The password is never written to the instance's files or the install.
    secret = password.encode("utf-8")
    leaked = [str(path) for folder in (data, install) for path in folder.rglob("*")
              if path.is_file() and path.stat().st_size < 64 * 1024**2 and secret in path.read_bytes()]
    expect(leaked, [])
    return {"legacyNames": top, "aesInstalled": "Locked", "wrongPasswordAskedAgain": True, "passwordInFiles": leaked,
            "captures": shots}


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


def playable_show23_install(install):
    """Make a Show 23 install in the 0.2.8 layout playable with the stand-ins: the dummy engine (it
    answers the capability query with "versus 1"), the dummy preparation and server and this Python,
    each listed in the install's manifests; plus the profile and log folders Setup creates."""
    release = (install / "manifests/runtime.txt").read_text().strip()
    script = (NATIVE / "dummy_server.py").read_bytes()
    base = Path(sys.base_prefix)
    server = {"olserver.py": script, "python/python.exe": (base / "python.exe").read_bytes()}
    for pattern in ("python3*.dll", "vcruntime140*.dll"):
        for path in base.glob(pattern):
            server[f"python/{path.name}"] = path.read_bytes()
    abi = f"{sys.version_info.major}{sys.version_info.minor}"
    server[f"python/python{abi}._pth"] = f"{base / 'Lib'}\n{base / 'DLLs'}\n".encode("utf-8")
    parts = {"emulator": {"bb-probe.exe": (RELEASE / "dummy-engine.exe").read_bytes(), "prepare.py": script},
             "server": server}
    for part, files in parts.items():
        path = install / "manifests" / release / f"{part}.json"
        manifest = json.loads(path.read_bytes())
        listed = {entry["path"]: entry for entry in manifest["files"]}
        for name, payload in files.items():
            write(install / "runtime" / release / part / name, payload)
            entry = listed.get(name)
            if entry is None:
                entry = {"path": name}
                manifest["files"].append(entry)
            entry.update(size=len(payload), sha256=hashlib.sha256(payload).hexdigest())
        path.write_bytes(json.dumps(manifest).encode("ascii"))
    for folder in ("data/profiles/default/server", "data/logs"):
        (install / folder).mkdir(parents=True, exist_ok=True)
    return install


def create_mutex(name):
    kernel = ctypes.WinDLL("kernel32")
    kernel.CreateMutexW.argtypes = (wintypes.LPVOID, wintypes.BOOL, wintypes.LPCWSTR)
    kernel.CreateMutexW.restype = wintypes.HANDLE
    kernel.CloseHandle.argtypes = (wintypes.HANDLE,)
    handle = kernel.CreateMutexW(None, False, name)
    assert handle, name
    return contextlib.closing(type("Mutex", (), {"close": lambda self: kernel.CloseHandle(handle)})())


def show23_028_portable_tree(top, install, extra=None):
    """The data folder show23-pc 0.2.8 keeps beside show23-pc.exe after Setup: properties.json as its
    rapidjson PrettyWriter writes it, the bootstrap's channel record, a version folder and the unpacker folder."""
    old = top / "show23-pc"
    write(top / "show23-pc.exe", b"MZ stand-in bootstrap\n")
    write(old / "portable.marker", b"")
    write(old / "versions/channel.txt", b"show23-pc channel 1\nbeta\n")
    write(old / "versions/0.2.8/show23-pc-launcher.exe", b"MZ stand-in launcher\n")
    write(old / "unpacker/orbis-unpkg.exe", b"MZ stand-in unpacker\n")
    properties = {
        "launcher-shortcut-created": "true", "launcher-start-menu-shortcut-created": "true",
        "launcher-auto-shortcuts": "true", "launcher-language": "fr", "launcher-offline-mode": "false",
        "launcher-window-x": "200", "launcher-window-maximized": "0",
        "release-cache-beta-ChronoRixun/show23-pc-launcher": json.dumps({"tag": "v0.2.8", "checked": 1}),
        "show23-install": str(install), "show23-player-name": "7Old Player", "show23-resolution": "720p",
        "show23-fullscreen": "false", "show23-cards-offered": "true", "show23-unpacker": "",
        "show23-unpacker-consent": "0" * 64 + ":" + str(old / "unpacker/orbis-unpkg.exe"),
        **(extra or {}),
    }
    write(old / "user/properties.json", json.dumps(properties, indent=4).encode("ascii"))
    return old


def show23_import(work, exe, env, name, packager):
    """Import from show23-pc: a 0.2.8 portable tree and an install whose runtime the 0.2.8 packager staged.
    The self-test plans it without writing; the first start with migrate-from.txt imports on its own and the
    Show 23 tile is Ready; the install and the old tree are unchanged; the old launcher's mutex refuses the
    import, Play and Setup; a second import and a second start change nothing; %LOCALAPPDATA% (redirected)."""
    instance = f"{name}-import"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    root = work / "import"
    install = show23_028_install.write_install(root / "show23-028", packager, "0.2.8")
    old = show23_028_portable_tree(root / "Old Launcher", install)
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    write(data / "user/migrate-from.txt", (str(old) + "\r\n").encode("utf-8"))
    skip = {"manifests/runtime.lock"}  # the tile's runtime checks may open the shared lease
    install_before, old_before = tree_digest(install, skip), tree_digest(old.parent)
    shots = {}

    def shot(launcher, label):
        path = work / f"stage5-{label}.png"
        launcher.screenshot(path)
        shots[label] = str(path)
        if SCREENSHOTS:
            shutil.copyfile(path, SCREENSHOTS / path.name)

    # The dry run: the plan, and nothing written anywhere.
    report = root / "selftest-migration.json"
    planned = subprocess.run([exe, "-selftest", "migration", old.parent, report, "-portable", "-test-instance", instance],
                             capture_output=True, env=env, timeout=60, creationflags=subprocess.CREATE_NO_WINDOW)
    assert planned.returncode == 0, (planned.returncode, planned.stdout, planned.stderr)
    plan = json.loads(planned.stdout)
    assert plan == json.loads(report.read_bytes()) and plan["selftest"] == "migration", plan
    assert plan["ready"] and plan["dryRun"] and not plan["imported"] and not plan["recorded"], plan
    expect(Path(plan["source"]), old)
    expect(Path(plan["install"]), install)
    expect(plan["runtime"], "0.2.8")
    expect(sorted(row["name"] for row in plan["keys"] if row["action"] == "copy"),
           ["launcher-language", "launcher-offline-mode", "show23-cards-offered", "show23-fullscreen", "show23-install",
            "show23-player-name", "show23-resolution"])
    # The unpacker choice and its approval decide what runs: never imported.
    expect(sorted(row["name"] for row in plan["keys"] if row["action"] == "skipped"),
           ["show23-unpacker", "show23-unpacker-consent"])
    expect(plan["channel"], {"name": "beta", "action": "copy"})
    assert "unpacker" not in plan, plan
    assert not (data / "user/migrated.txt").exists() and not (data / "user/properties.json").exists()
    missing = subprocess.run([exe, "-selftest", "migration", root / "nothing here"], capture_output=True, env=env,
                             timeout=30, creationflags=subprocess.CREATE_NO_WINDOW)
    expect(missing.returncode, 1)
    expect(json.loads(missing.stdout)["problem"], "source")

    tile_ready = ("document.getElementById('hero-title').textContent === 'MLB The Show 23' && "
                  "document.getElementById('game-state').textContent === 'Prêt' && "
                  "!document.getElementById('play').hidden && !document.getElementById('play').disabled")
    with session(instance, available_ports()[0], exe, env) as launcher:
        status = launcher.wait_command("get-import-show23-pc", lambda state: state["imported"] and not state["busy"]
                                       and state["result"] is not None, timeout=60)
        result = status["result"]
        assert result["imported"] and result["problem"] == "" and result["recorded"] and result["changed"], result
        assert not status["pending"] and status["requested"] and status["origin"] == "request", status
        game = launcher.wait_command("get-show23", lambda state: state["ready"] and not state["checkingRuntime"])
        expect(Path(game["folder"]), install)
        # The imported language (fr) is the page's language now.
        launcher.wait_command("get-show23", lambda _: launcher.evaluate(
            tile_ready + " && !document.getElementById('migration-card').hidden && "
            "document.getElementById('migration-card-text').textContent.startsWith('Importé depuis show23-pc')"))
        card = launcher.evaluate("document.getElementById('migration-card').textContent")
        assert "show23-pc.exe" in card and str(install) in card, card
        shot(launcher, "import-home")
        launcher.evaluate("document.getElementById('settings').click()")
        launcher.wait_command("get-settings", lambda _: launcher.evaluate(
            "!document.getElementById('settings-page').hidden && "
            "document.getElementById('import-source').textContent.includes('show23-pc')"))
        launcher.evaluate("document.getElementById('settings-import').scrollIntoView()")
        shot(launcher, "import-settings")
        settings = launcher.command("get-settings", {"game": "show23"})
        expect((settings["playerName"], settings["resolution"], settings["language"], settings["channel"]),
               ("Old_Player", "720p", "fr", "beta"))
        expect(settings["playerNameReplaced"], "7Old Player")

        saved = json.loads((data / "user/properties.json").read_bytes())
        for key in ("show23-install", "show23-player-name", "show23-resolution", "show23-fullscreen",
                    "show23-cards-offered", "launcher-language",
                    "launcher-offline-mode"):
            expected = json.loads((old / "user/properties.json").read_bytes())[key]
            # Import repairs the leading digit and space and stores the original for the notice.
            expect(saved.get(key), "Old_Player" if key == "show23-player-name" else expected)
        expect(saved.get("show23-player-name-replaced"), "7Old Player")
        for key in saved:
            assert not key.startswith(("release-cache-", "launcher-shortcut", "launcher-start-menu", "launcher-auto",
                                       "launcher-window")), key
        assert "show23-unpacker" not in saved and "show23-unpacker-consent" not in saved, saved
        assert not (data / "unpacker").exists()
        done = (data / "user/migrated.txt").read_text(encoding="utf-8")
        assert done.startswith("show-pc migrated 1\ntime ") and f"\nsource {old}\n" in done, done
        assert f"\ninstall {install}\n" in done and "\nchannel beta\n" in done and "release-cache" not in done, done

        # The old launcher is running: import, Play and Setup are refused, and Home says why.
        with create_mutex(f"show23-pc-app-test-{instance.lower()}"):
            expect(launcher.command("import-show23-pc"), {"started": True})
            refused = launcher.wait_command("get-import-show23-pc", lambda state: not state["busy"])
            expect(refused["result"]["problem"], "oldLauncher")
            assert refused["oldLauncher"], refused
            expect(launcher.command("play-show23"), True)
            play = launcher.wait_command("get-play", lambda state: state["phase"] == "idle")
            expect(play["result"], "oldLauncher")
            setup = launcher.command("setup-show23", {"kind": "folder"})
            expect(setup["stages"]["check"]["findings"][0]["id"], "check.oldLauncher")
            expect(launcher.command("repair-runtime"), False)
            blocked = launcher.wait_command("get-show23", lambda state: state.get("sharedInstallBlock") == "oldLauncher")
            launcher.evaluate("document.getElementById('show23').click()")
            launcher.wait_command("get-show23", lambda _: launcher.evaluate(
                "document.getElementById('play').disabled && document.getElementById('game-source-notice')"
                ".textContent.startsWith('Le lanceur show23-pc est ouvert')"))
            shot(launcher, "old-launcher-running")
        launcher.wait_command("get-show23", lambda state: "sharedInstallBlock" not in state)

        # A second import of the same tree: the same result, nothing written.
        properties_bytes = (data / "user/properties.json").read_bytes()
        done_bytes = (data / "user/migrated.txt").read_bytes()
        expect(launcher.command("import-show23-pc"), {"started": True})
        again = launcher.wait_command("get-import-show23-pc", lambda state: not state["busy"])["result"]
        assert again["problem"] == "" and not again["changed"] and not again["recorded"], again
        assert all(row["action"] == ("skipped" if row["name"].startswith("show23-unpacker") else "same")
                   for row in again["keys"]) and again["channel"]["action"] == "same", again
        expect((data / "user/properties.json").read_bytes(), properties_bytes)
        expect((data / "user/migrated.txt").read_bytes(), done_bytes)
        windows = visible_windows(launcher.pid)
        assert not windows, windows

    # A second start: migrated.txt is there, so nothing is imported on its own.
    with session(instance, available_ports()[0], exe, env) as launcher:
        second = launcher.wait_command("get-import-show23-pc", lambda state: state["imported"])
        assert not second["pending"] and second["result"] is None and not second["busy"], second
        launcher.wait_command("get-show23", lambda state: state["ready"] and not state["checkingRuntime"])
        launcher.wait_command("get-show23", lambda _: launcher.evaluate(
            tile_ready + " && document.getElementById('migration-card').hidden"))
    expect((data / "user/properties.json").read_bytes(), properties_bytes)
    expect((data / "user/migrated.txt").read_bytes(), done_bytes)
    after = tree_digest(install, skip)
    assert install_before == after, sorted(set(install_before.items()) ^ set(after.items()))
    expect(tree_digest(old.parent), old_before)

    # Non-portable show23-pc: its data under %LOCALAPPDATA%\show23-pc, here a redirected test folder.
    local_instance = f"{name}-local"
    local_data = exe.parent / f"{brand.ROOT}-test-{local_instance.lower()}"
    local_base = root / "LocalAppData"
    local_install = show23_028_install.write_install(root / "local-028", packager, "0.2.8")
    local_old = local_base / "show23-pc"
    write(local_old / "user/properties.json", json.dumps({
        "launcher-update-channel": "beta", "show23-install": str(local_install),
        "show23-player-name": "Local Player"}, indent=4).encode("ascii"))
    shutil.copytree(CEF, local_data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", local_data / "data/launcher-ui")
    local_env = dict(env, LAUNCHER_FIXTURE_LOCALAPPDATA=str(local_base))
    with session(local_instance, available_ports()[0], exe, local_env) as launcher:
        found = launcher.command("get-import-show23-pc")
        assert not found["pending"] and found["result"] is None, found
        expect((Path(found["source"]), found["origin"]), (local_old, "local"))
        expect(launcher.command("import-show23-pc"), {"started": True})
        local = launcher.wait_command("get-import-show23-pc", lambda state: not state["busy"])["result"]
        assert local["problem"] == "" and local["recorded"], local
        expect(local["channel"], {"name": "beta", "action": "copied"})
        launcher.wait_command("get-show23", lambda state: state["ready"] and not state["checkingRuntime"])
        expect(launcher.command("get-settings")["playerName"], "Local_Player")
    return {"instance": instance, "install": str(install), "oldTree": str(old), "packager": str(packager),
            "plan": plan, "import": result, "second": again, "refusal": refused["result"], "play": play,
            "blockedTile": blocked, "local": local, "installFiles": len(install_before), "screenshots": shots,
            "visibleOrForegroundWindows": windows}


def owned_mutex(name):
    """Hold a named mutex as another program would (owned by this thread until the block ends)."""
    kernel = ctypes.WinDLL("kernel32")
    kernel.CreateMutexW.argtypes = (wintypes.LPVOID, wintypes.BOOL, wintypes.LPCWSTR)
    kernel.CreateMutexW.restype = wintypes.HANDLE
    kernel.WaitForSingleObject.argtypes = (wintypes.HANDLE, wintypes.DWORD)
    kernel.ReleaseMutex.argtypes = (wintypes.HANDLE,)
    kernel.CloseHandle.argtypes = (wintypes.HANDLE,)
    handle = kernel.CreateMutexW(None, False, name)
    assert handle and kernel.WaitForSingleObject(handle, 0) in (0, 0x80), name

    class Held:
        def close(self):
            if self.handle:
                kernel.ReleaseMutex(self.handle)
                kernel.CloseHandle(self.handle)
                self.handle = None
    held = Held()
    held.handle = handle
    return contextlib.closing(held)


# games::show23.activity_mutex (src/launcher/games/show23.cpp)
SHOW23_ACTIVITY_MUTEX = "show23-pc-local-server-activity"


def show23_play_after_cards(work, exe, env, name, packager):
    """The steps of a player report: special cards imported (stand-in importer), Verify Files, then Play
    pressed the moment the page shows each one finished; also Play right after an import and right after
    Verify alone. Each Play starts. The import is dated by this PC's day. Play pressed while another program
    holds the game's activity lock waits, then says so, and starts when that program lets go within the wait."""
    instance = f"{name}-pc"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    install = playable_show23_install(show23_028_install.write_install(work / "play-after-cards", packager, "0.2.8"))
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    write(data / "user/properties.json", (json.dumps(
        {"show23-install": str(install), "show23-player-name": "Cards_Player", "show23-cards-offered": "true"},
        indent=2) + "\n").encode())
    cdp, feed, _ = available_ports()
    server = available_ports()
    trace = work / "play-after-cards-engine.json"
    plan = work / "play-after-cards-import.json"
    # A loopback release feed that nothing answers keeps the instance online (card import needs it)
    # while every release request stays on this PC.
    run_env = dict(env, LAUNCHER_FIXTURE_PORT=str(feed), LAUNCHER_FIXTURE_SERVER_PORTS=f"{server[0]},{server[1]}",
                   LAUNCHER_FIXTURE_ENGINE_OUTPUT=str(trace), LAUNCHER_FIXTURE_IMPORT_LINGER="0.4",
                   LAUNCHER_FIXTURE_IMPORT_PLAN=str(plan))
    rounds = []
    with session(instance, cdp, exe, run_env) as launcher:
        def idle_tile():
            return launcher.wait_command("get-show23", lambda s: s["ready"] and not s["checkingRuntime"], timeout=30)

        def page_state():
            return launcher.evaluate("""(() => { const $ = id => document.getElementById(id);
                return {importDisabled: $('import-cards').disabled, blocked: $('cards-blocked').textContent,
                        progressHidden: $('cards-progress-row').hidden, cards: $('cards-status').textContent,
                        result: $('cards-result').textContent, verifyDisabled: $('verify').disabled,
                        playDisabled: $('play').disabled, gameState: $('game-state').textContent,
                        notice: $('game-source-notice').textContent}; })()""")

        def shown(expression, timeout=30):
            try:
                return launcher.wait_command("get-games", lambda _: launcher.evaluate(
                    "(() => { const $ = id => document.getElementById(id); return !!(" + expression + "); })()"),
                    timeout=timeout)
            except TimeoutError as error:
                raise AssertionError({"waitingFor": expression, "page": page_state(),
                                      "cards": launcher.command("get-card-import"),
                                      "startup": launcher.command("get-startup"),
                                      "play": launcher.command("get-play"),
                                      "game": launcher.command("get-show23")}) from error

        def play_text():
            return launcher.evaluate("document.getElementById('play-result-text').textContent")

        def press_play_when(button, done):
            # The page has painted the last Play's end (its buttons follow the session every 250 ms).
            shown(f"!$('{button}').disabled && !$('play').disabled")
            before = launcher.command("get-play")  # the last round's end, still there until this Play begins
            start = f"$('{button}').click()"
            # In the page: start the task, and press Play in the same tick the page shows it finished.
            launcher.evaluate("""(() => {
                const $ = id => document.getElementById(id);
                window.__pressed = null;
                let seen = false;
                %s;
                const timer = setInterval(() => {
                    if (!seen) { seen = !(%s); return; }
                    if ((%s) && !$('play').disabled) {
                        clearInterval(timer);
                        window.__pressed = Date.now();
                        $('play').click();
                    }
                }, 5);
            })()""" % (start, done, done))
            shown("window.__pressed !== null", timeout=60)
            play = launcher.wait_command("get-play", lambda s: s["phase"] == "playing" or
                                         (s["phase"] == "idle" and "result" in s and s != before), timeout=60)
            assert play["phase"] == "playing", (play, play_text())
            expect(launcher.command("stop-play"), True)
            stopped = launcher.wait_command("get-play", lambda s: s["phase"] == "idle", timeout=30)
            expect(stopped["result"], "stopped")
            idle_tile()
            return play

        cards_done = "$('cards-progress-row').hidden && /4,101/.test($('cards-status').textContent)"
        verify_done = "!$('verify').disabled"
        idle_tile()
        expect(launcher.command("get-settings")["offline"], False)
        launcher.evaluate("document.getElementById('show23').click()")
        shown("!$('import-cards').disabled && !$('play').disabled")

        # The report: import, then Verify Files, then Play. The first import asks first.
        confirm_card_download(launcher, "import-cards", "about an hour")
        shown(cards_done, timeout=60)
        expect(launcher.command("get-card-import")["result"], "complete")
        rounds.append({"steps": "cards, verify, play", "play": press_play_when("verify", verify_done)})
        rounds.append({"steps": "cards, play", "play": press_play_when("import-cards", cards_done)})
        rounds.append({"steps": "verify, play", "play": press_play_when("verify", verify_done)})

        # Press Play while the importer is still alive. Prove the same install is used, the
        # importer is gone before the game runs, and a new importer then reuses the saved pages.
        write(plan, b'{"resumePages": true, "quietSeconds": 60}')
        shown("!$('import-cards').disabled && !$('play').disabled")
        launcher.evaluate("document.getElementById('import-cards').click()")
        shown("!$('cards-progress-row').hidden && !$('play').disabled && $('verify').disabled")
        launcher.wait_command("get-card-import", lambda s: s["busy"] and s.get("page", 0) > 0)
        log = max((install / "data/logs").glob("card-import-*.log"), key=lambda path: path.stat().st_mtime_ns)
        importer = int(re.search(r"fixture: importer (\d+)", log.read_text(encoding="utf-8"))[1])
        assert running(importer), importer
        launcher.evaluate("document.getElementById('play').click()")
        play = launcher.wait_command("get-play", lambda s: s["phase"] == "playing", timeout=60)
        paused = launcher.command("get-card-import")
        assert paused["paused"] and not paused["busy"] and not running(importer), paused
        shown("$('show23').querySelector('.nav-card-status').textContent === 'Cards paused'")
        cached = int((install / "data/import-cache/fixture-pages").read_text())
        write(plan, b'{"resumePages": true}')
        expect(launcher.command("stop-play"), True)
        launcher.wait_command("get-play", lambda s: s["phase"] == "idle", timeout=30)
        resumed = launcher.wait_command("get-card-import", lambda s: s.get("result") == "complete", timeout=45)
        resumed_log = Path(resumed["log"])
        assert resumed_log != log
        assert f"import: reused {cached} pages" in resumed_log.read_text(encoding="utf-8")
        assert not (data / "user/show23-card-download").read_bytes()
        rounds.append({"steps": "download, play, resume", "play": play, "stoppedImporter": importer,
                       "reusedPages": cached, "resumedLog": str(resumed_log)})

        # The day the import finished here, as the page shows it (en-GB "28 Nov 2026").
        cards = launcher.command("get-card-import")
        manifest = json.loads((install / "data/import-cache" / cards["date"] / "manifest.json").read_bytes())
        expect(cards["finished"], manifest["finished_utc"])
        local = datetime.fromisoformat(manifest["finished_utc"]).astimezone()
        day = f"{local.day} {local.strftime('%b')} {local.year}"
        status = launcher.evaluate("document.getElementById('cards-status').textContent")
        assert day in status, (status, day)

        # Another program holds the game's activity lock: Play waits, then says so.
        lock = f"{SHOW23_ACTIVITY_MUTEX}-test-{instance.lower()}"
        shown("!$('play').disabled")
        with owned_mutex(lock):
            started = time.monotonic()
            launcher.evaluate("document.getElementById('play').click()")
            launcher.wait_command("get-play", lambda s: s["phase"] != "idle", timeout=10)
            refused = launcher.wait_command("get-play", lambda s: s["phase"] == "idle", timeout=30)
            waited = time.monotonic() - started
            expect(refused["result"], "busyOther")
            assert waited >= 4, waited
            shown("/another program/i.test($('play-result-text').textContent)")
            refusal = play_text()
        idle_tile()
        shown("!$('play').disabled")
        # ...and starts when it lets go within the wait.
        with owned_mutex(lock) as held:
            launcher.evaluate("document.getElementById('play').click()")
            launcher.wait_command("get-play", lambda s: s["phase"] != "idle", timeout=10)
            time.sleep(1)
            held.close()
            play = launcher.wait_command("get-play", lambda s: s["phase"] == "playing" or
                                         (s["phase"] == "idle" and "result" in s), timeout=60)
            assert play["phase"] == "playing", (play, play_text())
        expect(launcher.command("stop-play"), True)
        launcher.wait_command("get-play", lambda s: s["phase"] == "idle", timeout=30)
        shown("!$('play').hidden && !$('play').disabled")
        shot = work / "show23-play-after-cards.png"
        launcher.screenshot(shot)
        windows = visible_windows(launcher.pid)
        assert not windows, windows
    return {"instance": instance, "rounds": rounds, "cardsStatus": status, "localDay": day,
            "refusal": {"result": refused["result"], "waitedSeconds": round(waited, 2), "text": refusal},
            "screenshot": str(shot)}


def show23_card_pictures(work, exe, env, name, packager, *, capture=None, confirmation_only=False):
    """The Cards panel after the last page (stand-in importer). One that counts its picture downloads
    shows them with the time left, and Cancel stops it; one that prints nothing while it downloads (the
    0.2.9 runtime's) shows a moving bar instead of a frozen last page. The install has no 1.21 update,
    so the note says the first import can take about an hour."""
    instance = f"{name}-pics"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    install = playable_show23_install(show23_028_install.write_install(work / "card-pictures", packager, "0.2.8"))
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    write(data / "user/properties.json", (json.dumps(
        {"show23-install": str(install), "show23-player-name": "Cards_Player", "show23-cards-offered": "true"},
        indent=2) + "\n").encode())
    plan = work / "card-pictures-plan.json"
    cdp, feed, _ = available_ports()
    server = available_ports()
    # A loopback release feed that nothing answers keeps the instance online (card import needs it).
    run_env = dict(env, LAUNCHER_FIXTURE_PORT=str(feed), LAUNCHER_FIXTURE_SERVER_PORTS=f"{server[0]},{server[1]}",
                   LAUNCHER_FIXTURE_IMPORT_PLAN=str(plan), LAUNCHER_FIXTURE_IMPORT_PAGE_SECONDS="0.45")
    shots, seen = {}, {}
    flags = ("-fixture-capture-window",) if capture else ()
    with session(instance, cdp, exe, run_env, flags=flags) as launcher:
        def text(element):
            return launcher.evaluate(f"document.getElementById('{element}').textContent")

        def shown(expression, timeout=30):
            try:
                return launcher.wait_command("get-games", lambda _: launcher.evaluate(
                    "(() => { const $ = id => document.getElementById(id); return !!(" + expression + "); })()"),
                    timeout=timeout)
            except TimeoutError as error:
                raise AssertionError({"waitingFor": expression, "cards": launcher.command("get-card-import"),
                                      "blocked": text("cards-blocked"), "game": launcher.command("get-show23"),
                                      "pictures": text("cards-pictures-text"), "pages": text("cards-progress-text"),
                                      "result": text("cards-result")}) from error

        def shot(label):
            launcher.evaluate("document.getElementById('cards-panel').scrollIntoView({block: 'center'})")
            if capture:
                if label == "counted":
                    capture(launcher, "show23-pictures")
                return
            path = work / f"card-pictures-{label}.png"
            launcher.screenshot(path)
            shots[label] = str(path)
            if SCREENSHOTS:
                shutil.copyfile(path, SCREENSHOTS / path.name)

        def import_with(steps):
            write(plan, json.dumps(steps).encode())
            shown("!$('import-cards').disabled")
            return confirm_card_download(launcher, "import-cards")

        def cancel():
            launcher.evaluate("document.getElementById('cancel-card-import').click()")
            shown("$('cards-pictures-row').hidden && /canceled/i.test($('cards-result').textContent)")
            expect(launcher.command("get-card-import")["result"], "canceled")
            return text("cards-result")

        launcher.wait_command("get-show23", lambda s: s["ready"] and not s["checkingRuntime"], timeout=30)
        launcher.evaluate("document.getElementById('show23').click()")
        shown("!$('import-cards').disabled")
        expect(launcher.command("get-card-import")["gameUpdate"], False)
        seen["note"] = text("cards-note")
        assert "1.21" in seen["note"] and "about an hour" in seen["note"], seen

        if confirmation_only:
            launcher.evaluate("document.getElementById('import-cards').scrollIntoView({block: 'center'})")
            launcher.evaluate("document.getElementById('import-cards').click()")
            shown("document.querySelector('#message-box.visible .mb-content')?.textContent.includes('about an hour')")
            capture(launcher, "show23-card-confirmation")
            return {"gameUpdate": False}

        # Counted: thousands to fetch, about 70 a minute at first; Cancel ends it.
        notice = import_with({"pictures": 3961, "pictureSeconds": 0.001 if capture else 0.25})
        assert "about an hour" in notice and "continues where it left off" in notice, notice
        shown("/Page [12] of 3/.test($('cards-progress-text').textContent) && $('cards-pictures-row').hidden")
        shown("/^Card pictures: [0-9,]+ of 3,961 · about [0-9]+ min left$/.test($('cards-pictures-text').textContent)")
        shown(f"$('cards-pictures').value >= {900 if capture else 1} && $('cards-pictures').max === 3961")
        shot("counted")
        seen["counted"] = {"pages": text("cards-progress-text"), "pictures": text("cards-pictures-text")}
        cards = launcher.command("get-card-import")
        assert cards["busy"] and cards["pictureTotal"] == 3961 and cards["page"] == cards["total"] == 3, cards
        seen["counted-cancel"] = cancel()
        assert "pages and pictures are kept" in seen["counted-cancel"], seen

        # Counted to the end.
        import_with({"pictures": 20, "pictureSeconds": 0.05})
        shown("$('cards-progress-row').hidden && /4,101/.test($('cards-status').textContent)")
        expect(launcher.command("get-card-import")["result"], "complete")

        # Not counted: a moving bar after the last page, not "Page 3 of 3" alone.
        expect(import_with({"quietSeconds": 60}), "")
        shown("!$('cards-pictures-row').hidden && !$('cards-pictures').hasAttribute('value') && "
              "$('cards-pictures-text').textContent === 'Downloading card pictures…'")
        cards = launcher.command("get-card-import")
        assert cards["busy"] and "pictureTotal" not in cards and cards["page"] == cards["total"] == 3, cards
        shot("waiting")
        seen["waiting"] = {"pages": text("cards-progress-text"), "pictures": text("cards-pictures-text")}
        seen["waiting-cancel"] = cancel()
        windows = visible_windows(launcher.pid)
        assert capture or not windows, windows
    return {"instance": instance, "panel": seen, "screenshots": shots}


def show24intl_folder(work, exe, env, name):
    """Only the regular game's 1.00 base is a candidate for the edition picker."""
    instance = name + "-ic-folder"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    root = work / instance
    base, update, stock, edition = (root / leaf for leaf in ("base ü", "update", "stock", "edition"))
    refs = root / "references.json"
    write(refs, json.dumps({"base": show24_game_folder(base, False),
                            "update": show24_game_folder(update, True)}).encode())
    sources = tree_digest(base), tree_digest(update)
    with session(instance, available_ports()[0], exe, dict(env, LAUNCHER_FIXTURE_SHOW24_REFERENCE=str(refs))) as launcher:
        def setup(key, target, source, **extra):
            expect(launcher.command("setup-" + key, {"kind": "folder", "base": str(source),
                                                     "install": str(target), **extra}), {"busy": True})
            return launcher.wait_command(f"get-{key}-setup", lambda reply: not reply["busy"])["stages"]

        expect(launcher.command("get-show24intl-base"), {})
        expect(setup("show24", stock, base, update=str(update))["finish"]["state"], "done")
        record = stock / "data/games/CUSA43942/game.json"
        original = record.read_bytes()
        for part in ("update", "base"):
            invalid = json.loads(original)
            invalid[part]["path"] = str(root / "missing")
            write(record, json.dumps(invalid).encode())
            expect(launcher.command("get-show24intl-base"), {})
        invalid = json.loads(original)
        invalid["base"]["version"] = "1.21"
        write(record, json.dumps(invalid).encode())
        expect(launcher.command("get-show24intl-base"), {})
        write(record, original)
        write(stock / "data/profiles/default/engine/user/fixture.txt", b"stock save")
        before = tree_digest(stock)
        candidate = launcher.command("get-show24intl-base")
        expect(candidate, {"path": str(base), "installedCopy": False})
        launcher.wait_command("get-games", lambda _: launcher.evaluate("!!document.getElementById('show24intl')"))
        launcher.evaluate("document.getElementById('show24intl').click()")
        launcher.wait_command("get-games", lambda _: launcher.evaluate(
            "document.getElementById('home-hero').dataset.game === 'show24intl' && "
            "!document.getElementById('setup-open').disabled"))
        launcher.evaluate("document.getElementById('setup-open').click()")
        launcher.wait_command("get-games", lambda _: launcher.evaluate(
            "document.getElementById('base-show24').getClientRects().length > 0"))
        expect(launcher.evaluate("document.getElementById('base-path').value"), "")
        launcher.evaluate("document.getElementById('base-show24').click()")
        launcher.wait_command("get-games", lambda _: launcher.evaluate("document.getElementById('base-path').value"))
        chosen = launcher.evaluate("document.getElementById('base-path').value")
        expect(chosen, str(base))
        expect(launcher.evaluate("document.getElementById('install-path').value"), "")
        expect(launcher.evaluate("document.getElementById('setup-continue').disabled"), True)
        refused = setup("show24intl", stock, chosen)["check"]["findings"]
        assert any(s["id"] == "install.overlap" and s["state"] == "failed" for s in refused), refused
        expect(setup("show24intl", edition, update)["check"]["state"], "failed")
        expect(setup("show24intl", edition, chosen)["finish"]["state"], "done")
        saved = json.loads((edition / "data/games/CUSA43942/game.json").read_bytes())
        expect(saved["base"]["path"], str(base))
        assert "update" not in saved
        properties = json.loads((data / "user/properties.json").read_bytes())
        expect(Path(properties["show24-install"]), stock)
        expect(Path(properties["show24intl-install"]), edition)
        assert not (edition / "data/profiles/default/engine/user/fixture.txt").exists()
        expect(tree_digest(stock), before)
        expect((tree_digest(base), tree_digest(update)), sources)
        assert not visible_windows(launcher.pid)
    return {"base": chosen, "install": str(edition), "stockUnchanged": True, "sourcesUnchanged": True}


def show24intl_pilot(work, exe, env, name, *, with_mods=False):
    """Exercise both server policies and a required, locally generated overlay in isolated installs. The recipe
    has a second module: the server's embedded Python doesn't look in the script's folder by itself."""
    builder = {"recipe_names.py": b"EDITION, REVISION = 'intl-classic', 'fixture-r1'\n", "build_overlay.py": b"""
import argparse, hashlib, json, os, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
from recipe_names import EDITION, REVISION
parser = argparse.ArgumentParser()
parser.add_argument('--game', type=Path, required=True)
parser.add_argument('--out', type=Path, required=True)
args = parser.parse_args()
with Path(os.environ['LAUNCHER_FIXTURE_BUILDS']).open('a') as counter:
    counter.write('x')
path = 'PS4/asset.bin'
source = args.game / path
if not source.exists():
    print('Synthetic progress')
    sys.exit('Synthetic input missing')
payload = b'overlay'
target = args.out / 'files' / path
target.parent.mkdir(parents=True, exist_ok=True)
target.write_bytes(payload)
pack = {'edition': EDITION, 'revision': REVISION,
        'base': [{'path': path, 'sha256': hashlib.sha256(source.read_bytes()).hexdigest()}],
        'files': [{'path': path, 'size': len(payload), 'sha256': hashlib.sha256(payload).hexdigest()}]}
(args.out / 'pack.json').write_text(json.dumps(pack))
"""}
    if with_mods:
        builder["menu_originals.inc"] = b'// Synthetic menu rule\nEDITION_MENU(FIXTURE, "PS4/menu.bin", 1, "fixture")\n'
    for offline in ((False,) if with_mods else (True, False)):
        instance = f"{name}-intl-mods" if with_mods else f"{name}-intl-{int(offline)}"
        root = work / instance
        data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
        base, install, stock = root / "base ü", root / "pilot install", root / "stock install"
        engine, server, builds = root / "engine.json", root / "server.json", root / "builds"
        refs = root / "references.json"
        write(refs, json.dumps({"base": show24_game_folder(base, False),
                                "update": show24_game_folder(root / "update", True)}).encode())
        shutil.copytree(CEF, data / "data/cef/release")
        shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
        write(data / "user/properties.json", json.dumps({"show24intl-runtime-channel": "beta"}).encode())
        bundle = data / "show24intl-bundle"
        flags = {"profile": {"edition": "intl-classic"}, "server": {"offline_only_v1": offline}}
        stage_bundle(bundle, "0.1.0", "show24intl", flags=flags, edition_builder=builder)
        assets = RUNTIME_SET["build"](bundle, "0.1.0", "show24intl", "1.9.13",
                                      capabilities=["offline-only-v1"] if offline else [])
        write(bundle / "set.json", assets["set.json"])
        port, first, second = available_ports()
        local = dict(env, LAUNCHER_FIXTURE_ENGINE_OUTPUT=str(engine), LAUNCHER_FIXTURE_SERVER_OUTPUT=str(server),
                     LAUNCHER_FIXTURE_SERVER_PORTS=f"{first},{second}", LAUNCHER_FIXTURE_SERVER_HOST="127.0.0.24",
                     LAUNCHER_FIXTURE_SHOW24_REFERENCE=str(refs), LAUNCHER_FIXTURE_BUILDS=str(builds),
                     BB_EDITION="stale", BB_EDITION_TEAMS="99", BB_EDITION_ORIGINALS="stale", BB_MODS_MANIFEST="stale")
        with session(instance, port, exe, local) as launcher:
            tile = next(row for row in launcher.command("get-games") if row["key"] == "show24intl")
            assert tile["features"]["mods"] and tile["features"]["runtimeChannel"], tile
            assert not tile["features"].get("rosterSaves"), tile
            expect(launcher.command("get-game-channel", {"game": "show24intl"})["channel"], "beta")
            expect(launcher.command("get-game-channel", {"game": "show24"})["channel"], "stable")

            def setup(key, target):
                expect(launcher.command("setup-" + key, {"kind": "folder", "base": str(base),
                                                         "install": str(target)}), {"busy": True})
                return launcher.wait_command(f"get-{key}-setup", lambda row: not row["busy"])["stages"]

            expect(setup("show24", stock)["finish"]["state"], "done")
            write(stock / "data/profiles/default/engine/user/fixture.txt", b"untouched")
            for folder in (stock, install):
                write(folder / "data/mods/load-order.txt", b"+Other\n")
                write(folder / "data/mods/Other/pack.json", b'{"redirects":[{"path":"PS4/asset.bin","source":"CROSS/asset.bin"}]}')
            if with_mods:
                # Listing stock mods initializes the stock roster library's lock files.
                launcher.command("get-mods", {"game": "show24"})
            before = tree_digest(stock)
            for target in (stock, stock / "inside", root, base / "inside"):
                checks = setup("show24intl", target)["check"]["findings"]
                assert any(item["id"] == "install.overlap" and item["state"] == "failed" for item in checks), checks
            expect(setup("show24intl", install)["finish"]["state"], "done")
            launcher.wait_command("get-show24intl", lambda state: state["ready"] and not state["checkingRuntime"])
            out = install / "data/edition-pack/0.1.0"
            overlay = out / "files/PS4/asset.bin"
            manifest = out / "overlay.txt"

            def play(count):
                engine.unlink(missing_ok=True)
                expect(launcher.command("play-show24intl", {}), True)
                state = launcher.wait_command("get-show24intl-play", lambda row:
                    (row["phase"] == "playing" and engine.exists()) or "result" in row)
                assert state["phase"] == "playing", state
                trace = json.loads(engine.read_bytes())
                values = trace["environment"]
                expect(values["BB_EDITION"], "intl-classic")
                assert "BB_EDITION_TEAMS" not in values and "--show24-pvp" not in trace["argv"], trace
                assert "BB_EDITION_ORIGINALS" not in values
                expect(Path(values["BB_MODS_MANIFEST"]), manifest)
                expect(Path(values["BB_GPU_USER_DIR"]), install / "data/profiles/default/engine/user")
                expect(manifest.read_bytes(), b"BBMODS1\nF\tPS4/asset.bin\tfiles/PS4/asset.bin\n")
                expect(overlay.read_bytes(), b"overlay")
                expect(builds.read_text(), "x" * count)
                expect(server.exists(), not offline)
                expect("--local-service-ca" in trace["argv"], not offline)
                expect(launcher.command("stop-show24intl-play"), True)
                launcher.wait_command("get-show24intl-play", lambda row: row["phase"] == "idle")

            play(1)
            if with_mods:
                results = check_show24intl_mods(launcher, install, stock, engine, server, manifest)
                expect(tree_digest(stock), before)
                assert not visible_windows(launcher.pid)
                return results
            if offline:
                modified = manifest.stat().st_mtime_ns
                play(1)
                overlay.write_bytes(b"damaged")
                play(2)
                expect(manifest.stat().st_mtime_ns, modified)
                source = base / "PS4/asset.bin"
                source.write_bytes(b"new")
                play(3)
                source.unlink()
                engine.unlink()
                expect(launcher.command("play-show24intl", {}), True)
                refused = launcher.wait_command("get-show24intl-play", lambda row: "result" in row)
                expect(refused["result"], "editionFailed")
                assert not engine.exists()
                report = launcher.command("get-support-diagnostics")["text"]
                assert "International Classic pack: build refused" in diagnostic_section(
                    report, "MLB The Show 24 International Classic"), report
                assert "fixture-r1" not in report and "Synthetic input missing" not in report, report
            expect(tree_digest(stock), before)
            assert not visible_windows(launcher.pid)
    return {"serverPolicies": 2, "successfulPlays": 5, "refusals": 1}


def check_show24intl_mods(launcher, install, stock, engine, server, edition_manifest):
    game = {"game": "show24intl"}
    data = install / "data"
    mods = data / "mods"
    for folder, payload in (("Béta", b"first player pack"), ("Alpha", b"last player pack")):
        entries = [{"path": "PS4/asset.bin", "source": "sample.bin"}]
        if folder == "Alpha":
            entries.append({"path": "ps4/MENU.bin", "source": "sample.bin"})
        write(mods / folder / "pack.json", json.dumps({"game": game["game"], "files": entries}).encode())
        write(mods / folder / "sample.bin", payload)
    expect(launcher.command("set-mod-order", {**game, "names": ["Béta", "Alpha", "Other"]})["success"], True)
    listing = launcher.command("get-mods", game)
    expect(Path(listing["folder"]), mods)
    expect(listing["supported"], True)
    assert "faces" not in listing and "rosterSaves" not in listing, listing
    packs = listing["mods"]
    expect([pack["name"] for pack in packs], ["Béta", "Alpha", "Other"])
    # A skipped menu entry is not counted as a replacement.
    expect((packs[0]["editionReplacements"], packs[1]["editionReplacements"], packs[1]["editionMenus"]), (1, 1, 1))
    expect(packs[2]["errorCode"], "gameRequired")

    edition_bytes = edition_manifest.read_bytes()
    engine.unlink()
    server.unlink()
    expect(launcher.command("play-show24intl", {}), True)
    playing = launcher.wait_command("get-show24intl-play", lambda state:
        (state["phase"] == "playing" and engine.exists() and server.exists()) or "result" in state)
    expect(playing["phase"], "playing")
    expect(playing["editionMenus"], 1)
    engine_trace = json.loads(engine.read_bytes())
    server_trace = json.loads(server.read_bytes())
    manifest = Path(engine_trace["environment"]["BB_MODS_MANIFEST"])
    expect(Path(server_trace["environment"]["BB_MODS_MANIFEST"]), manifest)
    expect(manifest.parent, data)
    expect(manifest.read_text(encoding="utf-8").splitlines(), [
        "BBMODS1",
        "F\tPS4/asset.bin\tedition-pack/0.1.0/files/PS4/asset.bin",
        "F\tPS4/asset.bin\tmods/Béta/sample.bin",
        "F\tPS4/asset.bin\tmods/Alpha/sample.bin",
    ])
    payloads = []
    for record in manifest.read_text(encoding="utf-8").splitlines()[1:]:
        _, _, relative = record.split("\t")
        source = (manifest.parent / relative).resolve(strict=True)
        assert source.is_relative_to(data), source
        payloads.append(source.read_bytes())
    expect(payloads, [b"overlay", b"first player pack", b"last player pack"])
    try:
        with manifest.open("ab"):
            raise AssertionError("The combined overlay was not pinned against writes")
    except PermissionError:
        pass
    assert not visible_windows(engine_trace["pid"])
    expect(launcher.command("stop-show24intl-play"), True)
    launcher.wait_command("get-show24intl-play", lambda state: state["phase"] == "idle")
    assert not manifest.exists(), manifest
    expect(edition_manifest.read_bytes(), edition_bytes)
    stock_listing = launcher.command("get-mods", {"game": "show24"})
    expect(Path(stock_listing["folder"]), stock / "data/mods")
    expect([pack["name"] for pack in stock_listing["mods"]], ["Other"])
    return {"records": len(payloads), "menusSkipped": 1, "engineAndServer": True, "pinnedAndRemoved": True}


def show24intl_originals(work, exe, env, name):
    """Activate a fixture set after Setup, then exercise the originals contract off-screen."""
    version = "0.1.3"
    root = work / "intl-originals"
    draft = root / "draft"
    marker = dict(schema=1, files=dummy_edition_originals.FILE_COUNT, bytes=dummy_edition_originals.TOTAL_BYTES)
    stage_bundle(draft, version, "show24intl",
                 flags={"profile": {"edition": "intl-classic"}, "server": {"offline_only_v1": True}},
                 edition_builder={"build_overlay.py": (NATIVE / "dummy_edition_originals.py").read_bytes(),
                                  "originals-v1.json": json.dumps(marker).encode("ascii")})
    assets = RUNTIME_SET["build"](draft, version, "show24intl", "1.9.13",
                                  capabilities=["edition-originals-v1", "offline-only-v1"])
    source = SimpleNamespace(repo="ChronoRixun/show24IC-pc", sets={version: assets}, tampered={})
    original_name = dummy_edition_originals.fixtures()[0][0]
    digests = []
    for modded in (False, True):
        instance = f"{name}-originals-{int(modded)}"
        case = root / instance
        base, install = case / "base ü", case / "install ü"
        wrong, good = case / "wrong folder", case / "good folder"
        pause, engine, builds, refs = (case / leaf for leaf in ("pause", "engine.json", "builds", "refs.json"))
        store = install / "data/edition-originals"
        inventory = store / "originals.json"
        report = install / "data/edition-pack/originals-report.json"
        data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
        shutil.copytree(CEF, data / "data/cef/release")
        shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
        write(refs, json.dumps({"base": show24_game_folder(base, False),
                                "update": show24_game_folder(case / "update", True)}).encode())
        for i, (path, _, body) in enumerate(dummy_edition_originals.items()):
            if i % 40 == 0:
                write(good / path, body)
            write(base / path, b"Synthetic modified input" if modded and i % 40 == 0 else body)
        write(wrong / "unrelated.txt", b"Synthetic backup")
        if not modded:
            write(pause, b"pause first collect")
        inputs = (base, wrong, good)
        before = list(map(tree_digest, inputs))
        port, first, second = available_ports()
        game = {"game": "show24intl"}
        local = dict(env, LAUNCHER_FIXTURE_SERVER_PORTS=f"{first},{second}",
            LAUNCHER_FIXTURE_SHOW24_REFERENCE=str(refs), LAUNCHER_FIXTURE_BUILDS=str(builds),
            LAUNCHER_FIXTURE_ORIGINALS_PAUSE=str(pause), LAUNCHER_FIXTURE_ENGINE_OUTPUT=str(engine),
            BB_EDITION_ORIGINALS="stale")
        with game_feed(source) as (feed, _), session(instance, port, exe, dict(
            local, LAUNCHER_FIXTURE_PORT=str(feed))) as launcher:
            def checked(state):
                return launcher.wait_command("get-show24intl", lambda row: not row["checkingRuntime"] and
                    row.get("originals", {}).get("state") == state and not row["originals"]["busy"], timeout=90)

            def play():
                engine.unlink(missing_ok=True)
                launcher.wait_command("get-show24intl", lambda row: row["ready"] and not row["checkingRuntime"])
                expect(launcher.command("play-show24intl", {}), True)
                row = launcher.wait_command("get-show24intl-play", lambda state:
                    state["phase"] == "playing" and engine.exists() or "result" in state, timeout=90)
                assert row["phase"] == "playing", row
                trace = json.loads(engine.read_bytes())
                expect(Path(trace["environment"]["BB_EDITION_ORIGINALS"]), store)
                expect(builds.read_text().splitlines(), ["store"])
                assert not visible_windows(trace["pid"])
                expect(launcher.command("stop-show24intl-play"), True)
                launcher.wait_command("get-show24intl-play", lambda state: state["phase"] == "idle")

            expect(launcher.command("setup-show24intl", {"kind": "folder", "base": str(base),
                                                         "install": str(install)}), {"busy": True})
            done = launcher.wait_command("get-show24intl-setup", lambda row: not row["busy"])
            expect(done["stages"]["finish"]["state"], "done")
            waiting = launcher.wait_command("get-show24intl", lambda row: not row["checkingRuntime"])
            assert waiting["setUp"] and "originals" not in waiting and not report.is_file(), waiting
            expect(launcher.command("check-game-channel", game), True)
            offered = launcher.wait_command("get-game-channel", lambda row: not row["busy"], game)
            expect(offered["latest"], version)
            expect(launcher.command("download-game-channel", {**game, "version": version, "activate": True}), True)
            installed = launcher.wait_command("get-game-channel", lambda row: not row["busy"], game, timeout=75)
            expect(installed["installed"], version)
            profile = json.loads((install / f"manifests/{version}/profile.json").read_bytes())
            expect(set(profile), {"schema", "part", "version", "channel", "min_launcher", "files", "compatibility", "edition"})
            assert any(row["path"] == "edition/originals-v1.json" and row["size"] > 0 for row in profile["files"])
            if modded:
                missing = checked("missing")["originals"]["files"]
                expect(len(missing), 4)
                expect(missing[0]["where"], str(base / original_name))
                launcher.evaluate("document.getElementById('show24intl').click()")
                launcher.wait_command("get-show24intl", lambda _: launcher.evaluate(
                    "!document.getElementById('originals-panel').hidden && document.getElementById('play').disabled"))
                expect(launcher.command("play-show24intl", {}), True)
                refused = launcher.wait_command("get-show24intl-play", lambda row: "result" in row)
                expect(refused["result"], "originalsMissing")
                assert not engine.exists()
                launcher.wait_command("get-show24intl", lambda row: not row["checkingRuntime"])
                expect(launcher.command("check-show24intl-originals", {"source": str(wrong)}), True)
                expect([row["sourceState"] for row in checked("missing")["originals"]["files"]], ["missing"] * 4)
                expect(launcher.command("check-show24intl-originals", {"source": str(good)}), True)
                checked("complete")
            else:
                active = launcher.wait_command("get-show24intl", lambda row:
                    row.get("originals", {}).get("filesDone") == 1 and (store / original_name).is_file(), timeout=90)
                assert active["originals"]["busy"] and not inventory.exists(), active
                expect(launcher.command("cancel-show24intl-originals"), True)
                checked("notChecked")
                partial = (store / original_name).stat().st_mtime_ns
                pause.unlink()
                expect(launcher.command("check-show24intl-originals"), True)
                checked("complete")
                expect((store / original_name).stat().st_mtime_ns, partial)
            saved = json.loads(inventory.read_bytes())
            expect((len(saved["files"]), saved["bytes"]), (marker["files"], marker["bytes"]))
            play()
            expect(list(map(tree_digest, inputs)), before)
            digests.append(tree_digest(install / f"data/edition-pack/{version}/files"))
            if not modded:
                original = base / original_name
                original.write_bytes(b"Synthetic mod after collect")
                play()
                original.write_bytes(next(dummy_edition_originals.items())[2])
                write(store / original_name, b"damaged stored original")
                play()
                expect((store / original_name).read_bytes(), original.read_bytes())
                expect(tree_digest(base), before[0])
            answer = launcher.command("save-support-logs", game)
            assert answer["success"], answer
            with ZipFile(answer["path"]) as archive:
                logs = archive.namelist()
                expect(sum(leaf.startswith("logs/edition-originals-") for leaf in logs), 1)
                expect(sum(leaf.startswith("logs/edition-") and not leaf.startswith("logs/edition-originals-")
                           for leaf in logs), 1)
                assert not any("edition-pack" in leaf or "originals.json" in leaf or "fixture-originals" in leaf for leaf in logs)
                contents = b"\n".join(archive.read(leaf) for leaf in logs)
                assert b"fixture-originals" not in contents, contents
                profile_path = os.environ.get("USERPROFILE", "")
                if profile_path:
                    assert profile_path.encode("utf-8").lower() not in contents.lower()
            diagnostics = diagnostic_section(launcher.command("get-support-diagnostics")["text"],
                                             "MLB The Show 24 International Classic")
            assert "International Classic originals: complete" in diagnostics, diagnostics
            assert not visible_windows(launcher.pid)
        if not modded:
            legacy_out = case / "legacy-pack"
            legacy_args = [sys.executable, "-B", NATIVE / "dummy_edition_originals.py",
                           "--game", base, "--out", legacy_out]
            legacy_env = {key: value for key, value in env.items() if not key.upper().startswith("BB_")}
            legacy_env["LAUNCHER_FIXTURE_BUILDS"] = str(case / "legacy-builds")
            legacy = subprocess.run(legacy_args, env=legacy_env, capture_output=True,
                                    creationflags=subprocess.CREATE_NO_WINDOW, timeout=30)
            expect((legacy.returncode, legacy.stdout, legacy.stderr), (0, b"", b""))
            expect(tree_digest(legacy_out / "files"), digests[0])
            built = install / f"data/edition-pack/{version}/pack.json"
            expect((legacy_out / "pack.json").read_bytes(), built.read_bytes())
            # A same-size edit can only be caught by a content read. Automatic startup
            # leaves it in place and starts no builder. An explicit retry repairs it.
            stored = store / original_name
            modified = b"X" * stored.stat().st_size
            stored.write_bytes(modified)
            logs = install / "data/logs"
            previous = sorted(logs.glob("edition-originals-*.log"))
            with session(instance, available_ports()[0], exe, local) as restarted:
                restarted.wait_command("get-show24intl", lambda row:
                    row.get("originals", {}).get("state") == "complete" and not row["originals"]["busy"])
                expect(sorted(logs.glob("edition-originals-*.log")), previous)
                expect(stored.read_bytes(), modified)
                expect(restarted.command("check-show24intl-originals"), True)
                restarted.wait_command("get-show24intl", lambda row:
                    row.get("originals", {}).get("state") == "complete" and not row["originals"]["busy"])
                expect(stored.read_bytes(), (base / original_name).read_bytes())
                assert len(list(logs.glob("edition-originals-*.log"))) > len(previous)
    expect(digests[0], digests[1])
    return {"originals": marker["files"], "originalBytes": marker["bytes"], "overlayFiles": 154, "successfulPlays": 4,
            "missingFiles": 4, "partialCopyResumed": True, "setInstalledAfterSetup": 2,
            "inputTreesUnchanged": 6, "startupMetadataOnly": True, "legacyOverlayIdentical": True, "offscreen": True}


def write_offline_base(base):
    """The files of a Show 21 or 22 game folder that LAUNCHER_FIXTURE_OFFLINE_BASE accepts, without its param.sfo."""
    for path in ("eboot.bin", "PS4/ffmpeg.prx", "sce_module/libc.prx", "sce_module/libSceFace.prx",
                 "sce_module/libSceFios2.prx", "sce_module/libSceHand.prx", "sce_module/libSceS3DConversion.prx"):
        write(base / path, b"abc")


def offline_exhibition(work, exe, env, name, year):
    """Set up a synthetic base, prepare it and run only the stand-in engine."""
    game = f"show{year}"
    title = {21: "CUSA25016", 22: "CUSA29733"}[year]
    instance = f"{name}-s{year}"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    root = work / game
    base, install = root / "base ü", root / "demo install"
    engine_log, server_log = root / "engine.json", root / "server-started"
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    write(data / "user/properties.json", json.dumps({"launcher-language": "en", f"{game}-runtime-channel": "beta"}).encode())
    content, shown = f"UP9000-{title}_00-MLBTHESHOW{year}SHIP", f"MLB\u00ae The Show\u2122 {year}"
    write(base / "sce_sys/param.sfo", param_sfo(False, title, content, shown, 0x20802002))
    write_offline_base(base)
    bundle = data / f"{game}-bundle"
    trap = b"import os\nopen(os.environ['LAUNCHER_FIXTURE_SERVER_OUTPUT'], 'w').close()\nraise SystemExit(1)\n"
    stage_bundle(bundle, "0.1.0", game, server_script=trap, flags={"server": {"offline_only_v1": True}})
    assets = RUNTIME_SET["build"](bundle, "0.1.0", game, "1.9.13", capabilities=["offline-only-v1"])
    write(bundle / "set.json", assets["set.json"])
    env = dict(env, LAUNCHER_FIXTURE_ENGINE_OUTPUT=str(engine_log), LAUNCHER_FIXTURE_SERVER_OUTPUT=str(server_log),
               LAUNCHER_FIXTURE_OFFLINE_BASE="1", BB_SHOW20_PORT="stale", BB_SHOW20_PUBLIC_KEY="stale")
    with session(instance, available_ports()[0], exe, env) as launcher:
        tile = next(row for row in launcher.command("get-games") if row["key"] == game)
        expect((tile["titleId"], tile["updateVersion"], tile["features"]["setupPackages"]), (title, "", False))
        expect(launcher.command("get-game-channel", {"game": game})["channel"], "beta")
        expect(launcher.command("get-game-channel", {"game": "show20"})["channel"], "stable")
        launcher.evaluate(f"document.getElementById('{game}').click()")
        launcher.evaluate("document.getElementById('setup-open').click()")
        launcher.wait_command("get-games", lambda _: launcher.evaluate(
            "!document.getElementById('setup').hidden && document.getElementById('setup-update').hidden && "
            "document.getElementById('setup-lede').textContent.includes('plays offline')"))
        payload = {"kind": "folder", "base": str(base), "install": str(install)}
        expect(launcher.command(f"setup-{game}", payload), {"busy": True})
        refused = launcher.wait_command(f"get-{game}-setup", lambda state: not state["busy"])["stages"]["verify"]
        failed = [(row["id"], row["values"]["name"]) for row in refused["findings"] if row["state"] == "failed"]
        expect((refused["state"], failed), ("failed", [("verify.metadataField", "ATTRIBUTE")]))
        write(base / "sce_sys/param.sfo", param_sfo(False, title, content, shown))
        expect(launcher.command(f"setup-{game}", payload), {"busy": True})
        setup = launcher.wait_command(f"get-{game}-setup", lambda state: not state["busy"])
        assert setup["stages"]["finish"]["state"] == "done", setup
        record = json.loads((install / f"data/games/{title}/game.json").read_bytes())
        assert record["title_id"] == title and "update" not in record, record
        expect(Path(json.loads((data / "user/properties.json").read_bytes())[f"{game}-install"]), install)
        launcher.wait_command(f"get-{game}", lambda state: state["ready"] and not state["checkingRuntime"])
        # Fresh staging records the server floor even before Play. Offline Play must leave it alone.
        floor = install / "manifests/server-state-version.txt"
        before = floor.read_bytes(), floor.stat().st_mtime_ns
        expect(launcher.command(f"play-{game}", {}), True)
        playing = launcher.wait_command(f"get-{game}-play", lambda state: state["phase"] == "playing" or "result" in state)
        assert playing["phase"] == "playing", playing
        launcher.wait_command(f"get-{game}-play", lambda _: engine_log.exists())
        trace = json.loads(engine_log.read_bytes())
        assert "--app0" in trace["argv"] and str(base) in trace["argv"], trace
        assert not any("local-ca" in arg or "service-ca" in arg for arg in trace["argv"]), trace
        assert not any(trace["environment"].get(key) for key in ("BB_SHOW20_PORT", "BB_SHOW20_PUBLIC_KEY")), trace
        expect(launcher.command(f"stop-{game}-play"), True)
        launcher.wait_command(f"get-{game}-play", lambda state: state["phase"] == "idle")
        assert not server_log.exists() and not list((install / "data/logs").glob("server-*"))
        expect((floor.read_bytes(), floor.stat().st_mtime_ns), before)
        # Verify Files knows this game's server by its own entry file (server.py, not olserver.py).
        expect(launcher.command(f"verify-{game}"), True)
        verified = launcher.wait_command(f"get-{game}-verify", lambda state: not state["busy"])
        assert verified["findings"] and all(row["state"] == "passed" for row in verified["findings"]), verified
        assert re.fullmatch(r"Verified [1-9][0-9]* runtime files\.", verified["message"]), verified
        assert not visible_windows(launcher.pid)
    return {"game": game, "version": "0.1.0", "serverStarted": False, "verified": verified["message"]}


def diamond_dynasty_beta(work, exe, env, name, key):
    """Show 21 or 22 (key) from its offline set 0.1.2 to a Diamond Dynasty beta and back, with stand-ins for both
    servers and the engine. First install: set up 0.1.2 (no Cards panel), update, download the cards (connection lost, then
    done), and with the game back on Stable verify, repair, Play and Stop, then a server that fails to start. All
    of it from a folder no Windows language has every letter of. Second install: update, a Play refused for the
    server's own port, Restore, which takes the Cards panel away and the beta out of the offers, and the
    update again: the server's own folder and the card list stay as they were."""
    number = key.removeprefix("show")
    title, stable, beta = {"show21": "CUSA25016", "show22": "CUSA29733"}[key], "0.1.2", "0.2.0-beta.1"
    player = "Cards_Player"
    instance = f"{name}-s{number}dd"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    root = work / f"{key}-dd"
    base, first_install, second_install = root / "base", root / "B\u00e9isbol \u91ce\u7403", root / "second install"
    engine_log, server_log, import_log = root / "engine.json", root / "server.json", root / "import.json"
    stopped, plan = Path(str(server_log) + ".stopped"), root / "import-plan.json"
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    write(data / "user/properties.json", json.dumps(
        {"launcher-language": "en", f"{key}-runtime-channel": "beta", "show23-player-name": player}).encode())
    write_offline_base(base)
    write(base / "sce_sys/param.sfo", param_sfo(False, title, f"UP9000-{title}_00-MLBTHESHOW{number}SHIP",
                                                f"MLB\u00ae The Show\u2122 {number}"))
    # 0.1.2 is staged beside the launcher; the beta comes from the feed. The offline set's server never starts.
    bundle, draft = data / f"{key}-bundle", root / "draft"
    # The public one has Show 20's importer in it, for nothing.
    stage_bundle(bundle, stable, key, server_script=b"raise SystemExit('The offline server must not start')\n",
                 card_importer=b"raise SystemExit('The offline importer must not start')\n",
                 flags={"server": {"offline_only_v1": True}})
    stage_bundle(draft, beta, key, service=True)
    source = SimpleNamespace(repo=f"ChronoRixun/{key}-pc", tampered={}, sets={
        stable: RUNTIME_SET["build"](bundle, stable, key, "1.9.13", capabilities=["offline-only-v1"]),
        beta: RUNTIME_SET["build"](draft, beta, key, "1.9.13", capabilities=["card-import-v1"])})
    cdp, first, second = available_ports()
    game = {"game": key}
    env = dict(env, LAUNCHER_FIXTURE_OFFLINE_BASE="1", LAUNCHER_FIXTURE_ENGINE_OUTPUT=str(engine_log),
               LAUNCHER_FIXTURE_SERVER_OUTPUT=str(server_log), LAUNCHER_FIXTURE_IMPORT_OUTPUT=str(import_log),
               LAUNCHER_FIXTURE_IMPORT_PLAN=str(plan), LAUNCHER_FIXTURE_IMPORT_PAGE_SECONDS="0.1",
               # A tester's settings: neither the server, the importer nor the engine may see one.
               OLSERVER_CPU_TEST_INNINGS="1", SHAD_SCOUT_CAPTURE_ARM="1", SHOW23_NO_UPDATE_ART="1",
               CARD_IMPORT_ONCE="1", BB_LOCAL_ACCOUNT_ID="1")
    cards_shown = "!$('cards-panel').hidden && !$('cards-download').hidden && $('offline-demo').hidden"
    cards_gone = "$('cards-panel').hidden && !$('offline-demo').hidden"

    def status(launcher, predicate=lambda _: True):
        return launcher.wait_command(f"get-{key}", lambda state: not state["checkingRuntime"] and predicate(state),
                                     timeout=40)

    def shown(launcher, expression):
        return launcher.wait_command("get-games", lambda _: launcher.evaluate(
            "(() => { const $ = id => document.getElementById(id); return !!(" + expression + "); })()"))

    def open_page(launcher, expression):
        # Commands sent past the page do not repaint it; choosing the tile does.
        status(launcher, lambda state: state["ready"])
        launcher.evaluate("document.getElementById('" + key + "').click()")
        shown(launcher, "$('hero-title').textContent === 'MLB The Show " + number + "' && " + expression)

    def set_up(launcher, install):
        expect(launcher.command(f"setup-{key}", {"kind": "folder", "base": str(base), "install": str(install)}),
               {"busy": True})
        setup = launcher.wait_command(f"get-{key}-setup", lambda state: not state["busy"], timeout=40)
        assert setup["stages"]["finish"]["state"] == "done", setup
        status(launcher, lambda state: state["ready"])
        expect((install / "manifests/runtime.txt").read_text().strip(), stable)

    def set_channel(launcher, channel):
        expect(launcher.command("set-game-channel", {**game, "channel": channel}), True)
        return status(launcher, lambda state: state["ready"])

    def check_channel(launcher):
        expect(launcher.command("check-game-channel", game), True)
        return launcher.wait_command("get-game-channel", lambda state: not state["busy"], game)

    def runtime_job(launcher, command, payload=None):
        expect(launcher.command(command, payload), True)
        done = launcher.wait_command(f"get-{key}-runtime-repair", lambda state: not state["busy"], timeout=60)
        assert done["success"], done

    def change(launcher, operation, version, install):
        offered = {"update": "runtimeUpdateVersion", "rollback": "runtimeRollbackVersion"}[operation]
        status(launcher, lambda state: state.get(offered) == version)
        runtime_job(launcher, f"change-{key}-runtime", {"operation": operation, "version": version})
        expect((install / "manifests/runtime.txt").read_text().strip(), version)

    def verify(launcher):
        status(launcher)
        expect(launcher.command(f"verify-{key}"), True)
        return launcher.wait_command(f"get-{key}-verify", lambda state: not state["busy"], timeout=40)["message"]

    results = {}
    with game_feed(source) as (feed, _):
        env["LAUNCHER_FIXTURE_PORT"] = str(feed)
        with session(instance, cdp, exe, dict(env, LAUNCHER_FIXTURE_SERVER_PORTS=f"{first},{second}")) as launcher:
            install = first_install
            server_part = install / "runtime" / beta / "server"
            # 0.1.2: no word about cards.
            set_up(launcher, install)
            open_page(launcher, cards_gone)
            expect(launcher.command("get-card-import", game), {"supported": False, "blocked": "unsupported"})
            expect(launcher.command("start-card-import", game), "unsupported")

            # The update brings the other server part and with it the Cards panel.
            offered = check_channel(launcher)
            expect((offered["phase"], offered["latest"]), ("available", beta))
            expect(launcher.command("download-game-channel", {**game, "version": beta}), True)
            fetched = launcher.wait_command("get-game-channel", lambda state: not state["busy"], game, timeout=60)
            assert fetched["phase"] == "ready", fetched
            change(launcher, "update", beta, install)
            manifest = json.loads((install / "manifests" / beta / "server.json").read_bytes())
            assert manifest["card_import_v1"] is True and "offline_only_v1" not in manifest, manifest
            open_page(launcher, cards_shown + " && !$('import-cards').disabled && $('start-over').hidden")

            # The connection drops: the pages stay, and the next try goes on from them.
            write(plan, b'{"resumePages": true, "networkError": true}')
            notice = confirm_card_download(launcher, "import-cards", "about 2 to 3 minutes")
            assert "continues where it left off" in notice and "picture" not in notice.lower(), notice
            lost = launcher.wait_command("get-card-import", lambda state: state.get("result") == "network", game)
            assert lost["wanted"] and "date" not in lost and (lost["page"], lost["total"]) == (3, 3), lost
            shown(launcher, "!$('import-cards').disabled && /connection failed.*Finished pages are kept/"
                            ".test($('cards-result').textContent)")
            write(plan, b'{"resumePages": true}')
            confirm_card_download(launcher, "import-cards", "about 2 to 3 minutes")
            done = launcher.wait_command("get-card-import", lambda state: state.get("result") == "complete", game)
            assert "import: reused 3 pages" in Path(done["log"]).read_text(encoding="utf-8"), done
            assert (install / "data/import-cache" / done["date"] / "manifest.json").is_file(), done
            assert not (data / f"user/{key}-card-download").read_bytes()
            shown(launcher, "$('cards-status').textContent.includes('4,101') && $('cards-pictures-row').hidden && "
                            "!$('import-cards').disabled")
            importer = json.loads(import_log.read_bytes())
            command = importer["command"]
            expect((command[:2], command[3:5], len(command)), (["-B", "-u"], ["import-cards", "--install"], 6))
            assert Path(command[2]).samefile(server_part / "olserver.py") and Path(command[5]).samefile(install), command
            expect(importer["inherited"], [])

            # Stable again, with the beta active: nothing older is offered, and Verify Files and Repair know it.
            set_channel(launcher, "stable")
            on_stable = check_channel(launcher)
            expect((on_stable["phase"], on_stable["latest"], on_stable["installed"], on_stable["update"]["kind"]),
                   ("up-to-date", stable, beta, ""))
            expect(status(launcher)["runtimeUpdateVersion"], "")
            verified = verify(launcher)
            assert re.fullmatch(r"Verified [1-9][0-9]* runtime files\.", verified), verified
            write(server_part / "card_link.py", b"damaged\n")
            damaged = verify(launcher)
            assert "failed verification" in damaged and "card_link.py" in damaged, damaged
            assert not status(launcher, lambda state: state["runtimeRepairable"])["ready"]
            runtime_job(launcher, f"repair-{key}-runtime")
            expect(verify(launcher), verified)

            # Play: certificate, server and engine, all from the installed part.
            assert not server_log.exists() and not engine_log.exists()
            status(launcher, lambda state: state["ready"])
            expect(launcher.command(f"play-{key}", {"playerName": player}), True)
            playing = launcher.wait_command(f"get-{key}-play", lambda state: "result" in state or (
                state["phase"] == "playing" and engine_log.exists() and server_log.exists()), timeout=40)
            assert playing["phase"] == "playing", playing
            server, engine = json.loads(server_log.read_bytes()), json.loads(engine_log.read_bytes())
            stop_file = Path(playing["serverStopFile"])
            expect(stop_file.parent, data / "data/run")
            assert stop_file.match(f"{key}-server-stop-*-*.txt"), stop_file
            command = server["command"]
            expect((command[:4], Path(command[4]), command[5:]),
                   (["-B", "-X", "utf8", "-u"], server_part / "olserver.py", ["run", "--install", str(install), f"--stop-file={stop_file}"]))
            expect(server["inherited"], [])
            certificate = install / "data/profiles/default/server/ca.pem"
            expect(certificate.read_bytes(), b"Synthetic fixture CA\n")
            argv = engine["argv"]
            assert Path(argv[0]).samefile(install / "runtime" / beta / "emulator/bb-probe.exe"), argv
            assert Path(argv[argv.index("--app0") + 1]).samefile(base), argv
            assert argv[-2] == f"--{key}-local-ca" and Path(argv[-1]).samefile(certificate), argv
            expect(engine["environment"]["BB_USER_NAME"], player)
            assert "BB_LOCAL_ACCOUNT_ID" not in engine["environment"], engine
            expect(launcher.command("start-card-import", game), "playing")

            # Stop goes through the file. The server has run, so the way back is closed.
            expect(launcher.command(f"stop-{key}-play"), True)
            ended = launcher.wait_command(f"get-{key}-play", lambda state: state["phase"] == "idle", timeout=90)
            expect((ended["result"], ended["serverExitCode"]), ("stopped", 0))
            expect(json.loads(stopped.read_bytes()), {"stopFile": str(stop_file)})
            assert not stop_file.exists() and not running(engine["pid"])
            after = status(launcher, lambda state: state.get("runtimeRollbackBlocked"))
            expect((after["ready"], after["runtimeRollbackVersion"], after["runtimeUpdateVersion"]), (True, "", ""))
            expect((install / "manifests/server-state-version.txt").read_text().strip(), beta)
            open_page(launcher, cards_shown)

            # A server that fails: the page shows its last words, the folder's name included.
            last_words = f"Could not open {install}"
            write(Path(str(server_log) + ".fail"), last_words.encode("utf-8"))
            launcher.evaluate("document.getElementById('play').click()")
            failed = launcher.wait_command(f"get-{key}-play", lambda state: state["phase"] == "idle" and
                                           state.get("result") not in (None, "stopped"), timeout=60)
            expect((failed["result"], failed["code"], failed["log"]), ("serverExit", 1, last_words))
            shown(launcher, "!$('play-result').hidden && $('play-result-text').textContent === "
                            "'The local server exited with code 1.' && !$('play-result-log').hidden && "
                            f"$('play-result-log').textContent === {json.dumps(last_words)}")
            Path(str(server_log) + ".fail").unlink()
            assert not visible_windows(launcher.pid)
            results.update(failed=failed["log"], cards=done["cards"], lost=lost["result"], onStable=on_stable["phase"], verified=verified,
                           server=server["command"], engine=argv[-2:], stopped=ended["serverExitCode"])

        # Without LAUNCHER_FIXTURE_SERVER_PORTS the ports are the ones the launcher chose for the installed part.
        server_log.unlink()
        engine_log.unlink()
        env.pop("LAUNCHER_FIXTURE_SERVER_PORTS", None)
        with session(instance, cdp, exe, env) as launcher:
            install = second_install
            status(launcher, lambda state: state["ready"])
            set_up(launcher, install)
            open_page(launcher, cards_gone)
            set_channel(launcher, "beta")
            change(launcher, "update", beta, install)
            open_page(launcher, cards_shown)
            # What the server and the importer keep for the player, as a round in this version leaves it.
            kept = {install / "data/profiles/default/server/state.json": b"team, cards, packs and Stubs",
                    install / "data/profiles/default/server/state.backup.json": b"the last good save",
                    install / "data/import-cache/2026-12-27/manifest.json": b'{"complete": true}'}
            for path, contents in kept.items():
                write(path, contents)
            untouched = lambda: {path: path.read_bytes() for path in kept} == kept
            with held_port(10000):
                expect(launcher.command(f"play-{key}", {"playerName": player}), True)
                refused = launcher.wait_command(f"get-{key}-play", lambda state: state["phase"] == "idle" and
                                                "result" in state, timeout=40)
            expect((refused["result"], refused["code"]), ("port", 10000))
            assert not server_log.exists() and not engine_log.exists()

            # Nothing ran, so Restore is still open. It takes the cards away, and the beta is not offered again.
            change(launcher, "rollback", stable, install)
            open_page(launcher, cards_gone)
            assert untouched(), "Restore changed the player's progress"
            expect(launcher.command("get-card-import", game), {"supported": False, "blocked": "unsupported"})
            left = check_channel(launcher)["update"]
            expect((left["kind"], left["declined"]), ("", beta))
            expect(set_channel(launcher, "stable")["runtimeUpdateVersion"], "")
            restored = check_channel(launcher)
            expect((restored["phase"], restored["latest"], restored["installed"], restored["update"]["kind"]),
                   ("up-to-date", stable, stable, ""))
            set_channel(launcher, "beta")
            change(launcher, "update", beta, install)
            assert untouched(), "Updating again changed the player's progress"
            assert not visible_windows(launcher.pid)
            results.update(portRefused=refused["code"], restored=restored["installed"], declined=left["declined"])
    return results


def show20_fixture_install(root):
    base, install = root / "base", root / "install"
    executable = b"Stand-in executable; never run."
    write(base / "eboot.bin", executable)
    record = {"schema": 1, "title_id": "CUSA17357", "mode": "in_place", "created_utc": "2026-12-05T00:00:00Z",
              "base": {"path": str(base), "version": "1.00",
                       "executable": {"sha256": hashlib.sha256(executable).hexdigest(), "size": len(executable)},
                       "directory_bytes": {"PS4": 0, "FRONTEND": 0, "SNDPS4": 0}}}
    write(install / "data/games/CUSA17357/game.json", json.dumps(record).encode())
    write(install / "manifests/game-ready.txt", b"CUSA17357\n")
    return install


def show20_card_import(work, exe, env, name, *, capture=None, staged_sets=None):
    """Exercise the standalone importer in a disposable Show 20 install, without starting Play."""
    instance = f"{name}-s20cards"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    install = show20_fixture_install(work / "show20-cards")
    write(data / "user/properties.json", json.dumps({"show20-install": str(install), "launcher-language": "en"}).encode())
    server = b"raise AssertionError('Cards must invoke card_import.py directly')\n"
    def stage_importer():
        stage_bundle(install, "0.1.1", "show20", server_script=server,
                     card_importer=(ROOT / "src/tests/fixtures/show20_card_import.py").read_bytes())

    if staged_sets:
        shutil.copytree(staged_sets / "runtime-0.1.0", install, dirs_exist_ok=True)
        release = {path.name: path.read_bytes() for path in (staged_sets / "set-v0.1.1").iterdir() if path.is_file()}
        source = SimpleNamespace(repo="ChronoRixun/show20-pc", sets={"0.1.1": release}, tampered={})
        feed_context = game_feed(source)
    else:
        if capture:
            stage_importer()
        else:
            stage_bundle(install, "0.1.0", "show20", server_script=server)
        feed_context = contextlib.nullcontext(None)
    cdp, feed, _ = available_ports()
    first, second, _ = available_ports()
    env = dict(env, LAUNCHER_FIXTURE_SERVER_PORTS=f"{first},{second}")
    game = {"game": "show20"}
    mode = install / "fixture-card-mode.txt"
    flags = ("-fixture-capture-window",) if capture else ()

    with feed_context as fixture_feed, session(
            instance, cdp, exe, dict(env, LAUNCHER_FIXTURE_PORT=str(fixture_feed[0] if fixture_feed else feed)),
            flags=flags) as launcher:
        def shown(expression):
            return launcher.wait_command("get-card-import", lambda _: launcher.evaluate(
                "(() => { const $ = id => document.getElementById(id); return !!(" + expression + "); })()"), game)

        def select_game():
            launcher.wait_command("get-show20", lambda state: state["ready"] and not state["checkingRuntime"])
            launcher.evaluate("document.getElementById('show20').click()")

        select_game()
        if capture:
            shown("!$('import-cards').disabled && !$('cards-download').hidden")
            launcher.evaluate("document.getElementById('import-cards').scrollIntoView({block: 'center'})")
            launcher.evaluate("document.getElementById('import-cards').click()")
            shown("document.querySelector('#message-box.visible .mb-content')?.textContent.includes('about 30 minutes')")
            capture(launcher, "show20-card-confirmation")
            return {"server": "0.1.1"}

        expect(launcher.command("get-card-import", game), {"supported": False, "blocked": "unsupported"})
        expect(launcher.command("start-card-import", game), "unsupported")
        shown("!$('cards-unavailable').hidden && $('cards-download').hidden && "
              "$('cards-unavailable').textContent.includes('MLB The Show 20')")
        if staged_sets:
            expect(launcher.command("check-game-channel", game), True)
            offered = launcher.wait_command("get-game-channel", lambda state: not state["busy"], game)
            expect((offered["phase"], offered["latest"]), ("available", "0.1.1"))
            expect(launcher.command("download-game-channel", {**game, "version": "0.1.1"}), True)
            fetched = launcher.wait_command("get-game-channel", lambda state: not state["busy"], game, timeout=60)
            expect(fetched["phase"], "ready")
            launcher.wait_command("get-show20", lambda state: state.get("runtimeUpdateVersion") == "0.1.1")
            expect(launcher.command("change-show20-runtime", {"operation": "update", "version": "0.1.1"}), True)
            changed = launcher.wait_command("get-show20-runtime-repair", lambda state: not state["busy"], timeout=60)
            assert changed["success"], changed
            select_game()
            shown("$('cards-unavailable').hidden && !$('cards-download').hidden && !$('import-cards').disabled")
            expect(launcher.command("get-card-import", game)["supported"], True)
            assert not visible_windows(launcher.pid)
            return {"oldServerGated": "0.1.0", "setAcceptedAndActivated": "0.1.1", "cardsEnabled": True}

        stage_importer()
        select_game()
        shown("$('cards-unavailable').hidden && !$('cards-download').hidden && !$('import-cards').disabled && "
              "$('unlock-all-cards-row').hidden && $('mods').hidden && $('versus-open').hidden")
        expect(launcher.command("get-card-import", game)["supported"], True)

        write(mode, b"cancel")
        notice = confirm_card_download(launcher, "import-cards", "about 30 minutes")
        assert "continues where it left off" in notice, notice
        progress = launcher.wait_command("get-card-import", lambda state: state.get("page", 0) >= 101, game)
        expect(progress["total"], 360)
        expect(progress["reusedPages"], 100)
        assert "pictureTotal" not in progress
        shown("/Page 10[12] of 360 · about [0-9]+ min left/.test($('cards-progress-text').textContent) && "
              "$('cards-pictures-row').hidden && !$('cancel-card-import').hidden")
        expect(launcher.command("verify-show20"), False)
        expect(launcher.command("setup-show20", {"kind": "folder"})["stages"]["check"]["findings"][0]["id"], "check.busy")
        launcher.evaluate("document.getElementById('cancel-card-import').click()")
        canceled = launcher.wait_command("get-card-import", lambda state: state.get("result") == "canceled", game)
        assert not (data / "user/show20-card-download").read_bytes()
        log = Path(canceled["log"]).read_text(encoding="utf-8")
        assert "import: reused 100 pages" in log
        child = int(re.search(r"fixture: child ([0-9]+)", log)[1])
        assert not running(child), child
        shown("!$('import-cards').disabled && $('cards-result').textContent.includes('Finished pages are kept')")

        write(mode, b"network")
        confirm_card_download(launcher, "import-cards", "about 30 minutes")
        failed = launcher.wait_command("get-card-import", lambda state: state.get("result") == "network", game)
        failed_log = Path(failed["log"]).read_text(encoding="utf-8")
        assert failed["wanted"] and "date" not in failed, failed
        assert "import: 100 of 360 cards pages done, run again to get the rest" in failed_log
        assert failed_log.strip().endswith("import: done 100 cards")
        shown("!$('import-cards').disabled && $('cards-result').textContent.includes('connection failed') && "
              "$('cards-result').textContent.includes('continues where it left off')")

        write(mode, b"complete")
        confirm_card_download(launcher, "import-cards", "about 30 minutes")
        completed = launcher.wait_command("get-card-import", lambda state: state.get("result") == "complete", game)
        manifest = json.loads((install / "data/import-cache" / completed["date"] / "manifest.json").read_bytes())
        expect(completed["cards"], 3800)
        expect((manifest["cards_by_version"]["1.00"], manifest["missing"]), (3800, 1))
        expect(completed["finished"], manifest["finished_utc"])
        shown("$('cards-status').textContent.includes('3,800') && !$('import-cards').disabled")
        expect(confirm_card_download(launcher, "import-cards"), "")
        launcher.wait_command("get-card-import", lambda state: state.get("result") == "complete", game)
        assert not visible_windows(launcher.pid)
    return {"oldServer": "0.1.0", "supportedServer": "0.1.1", "totalPages": progress["total"],
            "canceledChild": child, "network": failed["result"], "cards": completed["cards"]}


def show20_ratings_queue(work, exe, env, name):
    """Activate a capability-bearing set and close mid-ratings. Only the online restart resumes."""
    instance = f"{name}-s20ratings"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    root = work / "show20-ratings"
    install = show20_fixture_install(root)
    write(data / "user/properties.json", json.dumps({"show20-install": str(install), "launcher-language": "en"}).encode())
    importer = (ROOT / "src/tests/fixtures/show20_card_import.py").read_bytes()
    server = b"raise AssertionError('Cards and ratings must invoke card_import.py directly')\n"
    stage_bundle(install, "0.1.1", "show20", server_script=server, card_importer=importer)
    draft = root / "draft"
    version = "0.1.2"
    stage_bundle(draft, version, "show20", server_script=server, card_importer=importer)
    assets = RUNTIME_SET["build"](draft, version, "show20", "1.5.0", capabilities=["ratings-import-v1"])
    source = SimpleNamespace(repo="ChronoRixun/show20-pc", sets={version: assets}, tampered={})
    request = data / "user/show20-card-download"
    mode = install / "fixture-ratings-mode.txt"
    cdp, first, second = available_ports()
    game = {"game": "show20"}

    def ready(launcher):
        return launcher.wait_command("get-show20", lambda s: s["ready"] and not s["checkingRuntime"], timeout=40)

    def shown(launcher, expression):
        return launcher.wait_command("get-games", lambda _: launcher.evaluate(
            "(() => { const $ = id => document.getElementById(id); return !!(" + expression + "); })()"))

    with game_feed(source) as (feed, _):
        fixture_env = dict(env, LAUNCHER_FIXTURE_PORT=str(feed), LAUNCHER_FIXTURE_SERVER_PORTS=f"{first},{second}")
        with session(instance, cdp, exe, fixture_env) as launcher:
            ready(launcher)
            assert "ratings" not in launcher.command("get-card-import", game)
            expect(launcher.command("check-game-channel", game), True)
            offered = launcher.wait_command("get-game-channel", lambda s: not s["busy"], game)
            expect((offered["phase"], offered["latest"]), ("available", version))
            expect(launcher.command("download-game-channel", {**game, "version": version}), True)
            fetched = launcher.wait_command("get-game-channel", lambda s: not s["busy"], game, timeout=60)
            expect(fetched["phase"], "ready")
            launcher.wait_command("get-show20", lambda s: s.get("runtimeUpdateVersion") == version)
            expect(launcher.command("change-show20-runtime", {"operation": "update", "version": version}), True)
            changed = launcher.wait_command("get-show20-runtime-repair", lambda s: not s["busy"], timeout=60)
            assert changed["success"], changed
            manifest = install / "manifests" / version / "server.json"
            expect(json.loads(manifest.read_bytes())["ratings_import_v1"], True)
            ready(launcher)
            launcher.evaluate("document.getElementById('show20').click()")
            shown(launcher, "$('hero-title').textContent === 'MLB The Show 20' && !$('import-cards').disabled")
            write(install / "fixture-card-mode.txt", b"complete")
            write(mode, b"no-record")
            notice = confirm_card_download(launcher, "import-cards", "about 20 minutes for the cards")
            assert "about 25 to 30 minutes for the Live ratings" in notice
            failed = launcher.wait_command("get-card-import", lambda s: s.get("result") == "failed", game)
            assert failed["step"] == "ratings" and not failed["ratingsReady"], failed
            assert request.read_bytes().startswith(b"ratings\n")
            shown(launcher, "!$('import-cards').disabled && $('cards-result').textContent.includes('Live ratings')")
            write(mode, b"network")
            confirm_card_download(launcher, "import-cards", "about 20 minutes for the cards")
            network = launcher.wait_command("get-card-import", lambda s: s.get("result") == "network", game)
            assert network["wanted"] and network["step"] == "ratings" and not network["ratingsReady"], network
            expect(network["ratingsPage"], 28)
            assert "ratingsEtaSeconds" not in network
            gap_log = Path(network["log"]).read_text(encoding="utf-8")
            assert "import: 27 of 464 ratings pages done, run again to get the rest" in gap_log
            assert gap_log.strip().endswith("import: done 27 ratings")
            assert request.read_bytes().startswith(b"ratings\n")
            shown(launcher, "$('cards-result').textContent.includes('continues where it left off')")
            write(mode, b"pause")
            confirm_card_download(launcher, "import-cards", "about 20 minutes for the cards")
            replay = launcher.wait_command("get-card-import", lambda s: s.get("ratingsPage") == 27, game)
            expect(replay["ratingsReusedPages"], 27)
            assert "ratingsEtaSeconds" not in replay
            shown(launcher, "$('cards-ratings-text').textContent.includes('page 27 of 464 · Estimating time left')")
            write(install / "fixture-next-rating.txt", b"continue")
            progress = launcher.wait_command("get-card-import", lambda s: s.get("ratingsPage") == 28, game)
            expect((progress["cards"], progress["step"], progress["ratingsTotal"], progress["ratingsEtaSeconds"]),
                   (3800, "ratings", 464, 931))
            assert request.read_text(encoding="utf-8").startswith("ratings\n")
            shown(launcher, "!$('cards-ratings-row').hidden && "
                  "$('cards-ratings-text').textContent.includes('Live ratings: page 28 of 464 · about 16 min left')")
            paused_log = max((install / "data/logs").glob("ratings-import-*.log"),
                             key=lambda path: path.stat().st_mtime_ns)
            child = int(re.search(r"fixture: importer (\d+)", paused_log.read_text(encoding="utf-8"))[1])
            assert running(child), child
            launcher.evaluate("window.requestLauncherClose(); null")
            shown(launcher, "document.querySelector('#message-box.visible .mb-content')?.textContent.includes('next time')")
            assert not visible_windows(launcher.pid)
            with contextlib.suppress(OSError, RuntimeError):
                launcher.evaluate("""[...document.querySelectorAll('#message-box.visible button')]
                    .find(button => button.textContent === 'Stop and close').click(); null""")
            expect(launcher.process.wait(timeout=scaled(6)), 0)
            assert not running(child), child

        pending = request.read_bytes()
        assert pending.startswith(b"ratings\n")
        before = len(list((install / "data/logs").glob("ratings-import-*.log")))
        with session(instance, cdp, exe, fixture_env, flags=("-offline",)) as offline:
            ready(offline)
            state = offline.command("get-card-import", game)
            assert not state["busy"] and state["blocked"] == "offline"
            assert request.read_bytes() == pending
            expect(len(list((install / "data/logs").glob("ratings-import-*.log"))), before)

        write(mode, b"complete")
        with session(instance, cdp, exe, fixture_env) as launcher:
            complete = launcher.wait_command("get-card-import", lambda s: s.get("result") == "complete", game, timeout=45)
            assert complete["ratingsReady"] and complete["step"] == "ratings", complete
            log = Path(complete["log"])
            output = log.read_text(encoding="utf-8")
            assert "import: reused 28 pages from an earlier import" in output
            assert output.strip().endswith("import: done 463 ratings")
            rated_manifest, = list((install / "data/import-cache/ratings").glob("*/manifest.json"))
            ratings = json.loads(rated_manifest.read_bytes())
            expect((ratings["ratings"], ratings["missing"], ratings["partial"]), (463, 1, True))
            assert not request.read_bytes()
            expect(len(list((install / "data/logs").glob("card-import-*.log"))), 1)
            expect(len(list((install / "data/logs").glob("ratings-import-*.log"))), before + 1)
            assert not visible_windows(launcher.pid)
    return {"legacy": "0.1.1", "capability": "ratings-import-v1", "missingCompletionRecord": failed["result"],
            "networkStepWanted": network["wanted"], "archiveGapsOnSuccess": ratings["missing"],
            "pausedAt": progress["ratingsPage"], "stoppedImporter": child, "offlineBlocked": state["blocked"],
            "cardsRuns": 1, "resumedLog": str(log)}


def home_runtime_download(work, exe, env, name):
    """A setup with no bundled runtime can install the selected channel from Home."""
    instance = f"{name}-home-runtime"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    root = work / "home-runtime"
    base, install = root / "base", root / "install"
    references = root / "references.json"
    write(references, json.dumps({"base": show24_game_folder(base, False),
                                  "update": show24_game_folder(root / "patch", True)}).encode("ascii"))
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    version = "0.1.1-beta.1"
    draft = root / "draft"
    stage_bundle(draft, version, game="show24")
    source = SimpleNamespace(repo="ChronoRixun/show24-pc",
                             sets={version: RUNTIME_SET["build"](draft, version, "show24", "1.1.0")}, tampered={})
    cdp, first, second = available_ports()
    game = {"game": "show24"}
    with game_feed(source, zip_chunk_delay=0.05) as (feed, requests), session(instance, cdp, exe, dict(
            env, LAUNCHER_FIXTURE_PORT=str(feed), LAUNCHER_FIXTURE_SERVER_PORTS=f"{first},{second}",
            LAUNCHER_FIXTURE_SHOW24_REFERENCE=str(references))) as launcher:
        expect(launcher.command("set-game-channel", {**game, "channel": "beta"}), True)
        expect(launcher.command("setup-show24", {"kind": "folder", "base": str(base),
                                                 "install": str(install)}), {"busy": True})
        setup = launcher.wait_command("get-show24-setup", lambda s: not s["busy"], timeout=40)
        expect(setup["stages"]["finish"]["state"], "done")
        launcher.wait_command("get-show24", lambda s: s.get("runtimeUnavailable") and not s["checkingRuntime"])
        launcher.evaluate("document.getElementById('show24').click()")

        def shown(expression):
            return launcher.wait_command("get-games", lambda _: launcher.evaluate(
                "(() => { const $ = id => document.getElementById(id); return !!(" + expression + "); })()"), timeout=35)

        shown("!$('home-runtime-download').hidden && !$('home-runtime-action').disabled && "
              "$('home-runtime-action').textContent.includes('0.1.1-beta.1') && $('play').disabled")
        offered = launcher.command("get-game-channel", game)
        assert offered["phase"] == "available" and offered["channel"] == "beta" and offered["missing"] > 0, offered
        assert not any(path.endswith(".zip") for path in requests), requests
        launcher.evaluate("document.getElementById('home-runtime-action').click()")
        shown("!$('home-runtime-progress-row').hidden && !$('home-runtime-cancel').hidden")
        active = launcher.wait_command("get-show24", lambda s: s["ready"], timeout=60)
        shown("$('home-runtime-download').hidden && !$('play').disabled")
        expect((install / "manifests/runtime.txt").read_text().strip(), version)
        assert not visible_windows(launcher.pid)
    return {"channel": offered["channel"], "version": version, "size": offered["missing"],
            "active": active["ready"], "zipRequests": [path for path in requests if path.endswith(".zip")]}


def home_runtime_after_settings_download(work, exe, env, name):
    """Set up with no runtime, then download the set from Settings (no install): Home still offers the install."""
    instance = f"{name}-home-runtime-settings"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    root = work / "home-runtime-settings"
    base, install = root / "base", root / "install"
    references = root / "references.json"
    write(references, json.dumps({"base": show24_game_folder(base, False),
                                  "update": show24_game_folder(root / "patch", True)}).encode("ascii"))
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    version = "0.1.1-beta.1"
    draft = root / "draft"
    stage_bundle(draft, version, game="show24")
    source = SimpleNamespace(repo="ChronoRixun/show24-pc",
                             sets={version: RUNTIME_SET["build"](draft, version, "show24", "1.1.0")}, tampered={})
    cdp, first, second = available_ports()
    game = {"game": "show24"}
    with game_feed(source) as (feed, requests), session(instance, cdp, exe, dict(
            env, LAUNCHER_FIXTURE_PORT=str(feed), LAUNCHER_FIXTURE_SERVER_PORTS=f"{first},{second}",
            LAUNCHER_FIXTURE_SHOW24_REFERENCE=str(references))) as launcher:
        expect(launcher.command("set-game-channel", {**game, "channel": "beta"}), True)
        expect(launcher.command("setup-show24", {"kind": "folder", "base": str(base),
                                                 "install": str(install)}), {"busy": True})
        setup = launcher.wait_command("get-show24-setup", lambda s: not s["busy"], timeout=40)
        expect(setup["stages"]["finish"]["state"], "done")
        # The player downloads the set from Settings > Updates: a plain download installs nothing.
        expect(launcher.command("check-game-channel", game), True)
        launcher.wait_command("get-game-channel", lambda s: s["phase"] == "available" and not s["busy"], game)
        launcher.wait_command("get-show24", lambda s: not s.get("checkingRuntime"), timeout=40)
        expect(launcher.command("download-game-channel", {**game, "version": version}), True)
        downloaded = launcher.wait_command("get-game-channel", lambda s: not s["busy"] and s["phase"] != "downloading", game,
                                           timeout=60)
        assert not (install / "manifests/runtime.txt").exists(), "a Settings download must not install"
        # The game page must still offer the install (the player-facing bug: the download hid it).
        status = launcher.wait_command("get-show24", lambda s: not s["checkingRuntime"])
        expect(status.get("runtimeUnavailable"), True)
        # Play would stage the downloaded set as well, so both routes stay open.
        expect((status["ready"], status.get("runtimeFresh"), status.get("runtimeFreshSource")), (False, True, "channel"))
        expect((downloaded["phase"], downloaded["installed"], downloaded["cached"], downloaded.get("firstInstall")),
               ("up-to-date", "", version, True))
        launcher.evaluate("document.getElementById('show24').click()")

        def shown(expression):
            try:
                return launcher.wait_command("get-games", lambda _: launcher.evaluate(
                    "(() => { const $ = id => document.getElementById(id); return !!(" + expression + "); })()"), timeout=35)
            except TimeoutError:
                page = launcher.evaluate(
                    "(() => { const $ = id => document.getElementById(id); return JSON.stringify({"
                    "section: !$('home-runtime-download').hidden, action: $('home-runtime-action').textContent, "
                    "actionHidden: $('home-runtime-action').hidden, actionDisabled: $('home-runtime-action').disabled, "
                    "status: $('home-runtime-status').textContent, play: !$('play').disabled, "
                    "channel: window.GameChannelView?.info('show24') || null}); })()")
                raise AssertionError(f"Never held: {expression}. Page: {page}. "
                                     f"Game: {launcher.command('get-show24')}") from None

        shown("!$('home-runtime-download').hidden && !$('home-runtime-action').disabled && "
              "$('home-runtime-action').textContent.includes('Install engine and server 0.1.1-beta.1') && !$('play').disabled")
        zips = len([path for path in requests if path.endswith(".zip")])
        launcher.evaluate("document.getElementById('home-runtime-action').click()")
        active = launcher.wait_command("get-show24", lambda s: s["ready"], timeout=60)
        shown("$('home-runtime-download').hidden && !$('play').disabled")
        expect((install / "manifests/runtime.txt").read_text().strip(), version)
        expect(len([path for path in requests if path.endswith(".zip")]), zips)  # installed from the download
        assert not visible_windows(launcher.pid)
    return {"version": version, "phaseAfterSettingsDownload": downloaded["phase"], "active": active["ready"]}


@contextlib.contextmanager
def preload_stable_feed(directory, releases):
    """A loopback feed of game release lists and their assets, for the hidden -preload-stable mode.

    `releases` maps (repository, tag) to (prerelease, {asset name: bytes}). The launcher asks the API
    shape of a fixture feed (/repos/<repo>/releases) and downloads by tag from /<repo>/releases/download/.
    """
    directory.mkdir(parents=True, exist_ok=True)
    requests = []

    class Handler(SimpleHTTPRequestHandler):
        def __init__(self, *args, **kwargs):
            super().__init__(*args, directory=str(directory), **kwargs)

        def do_GET(self):
            requests.append(self.path)
            if self.path.endswith(".zip"):
                time.sleep(0.02)  # keep the process observable for the no-window check
            super().do_GET()

        def log_message(self, *_):
            pass

    with ThreadingHTTPServer((LOOPBACK, 0), Handler) as service:
        port = service.server_port
        origin = f"http://{LOOPBACK}:{port}"
        by_repo = {}
        for (repo, tag), (prerelease, assets) in releases.items():
            for name, data in assets.items():
                write(directory / repo / "releases/download" / tag / name, data)
            by_repo.setdefault(repo, []).append({
                "tag_name": tag, "prerelease": prerelease, "draft": False,
                "assets": [{"name": name, "size": len(data),
                            "browser_download_url": f"{origin}/{repo}/releases/download/{tag}/{name}"}
                           for name, data in assets.items()]})
        for repo, entries in by_repo.items():
            write(directory / "repos" / repo / "releases", (json.dumps(entries[::-1]) + "\n").encode("ascii"))
        thread = threading.Thread(target=service.serve_forever, daemon=True)
        thread.start()
        try:
            yield requests, port
        finally:
            service.shutdown()
            thread.join()


def preload_stable_mode(work, exe, env, name):
    """The hidden -preload-stable mode (docs/design.md#offline-bundle-preload): with the launcher and
    every game set to Beta and a newer Beta set published, one windowless run downloads and assembles
    only the Latest stable set of Show 20, 23, 24, International Classic and 26 (not 21 or 22), prints and
    logs one line per game, writes no channel setting and exits 0; -offline then fails every game without
    a request."""
    instance = f"{name}-preload"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    root = work / "preload-stable"
    stable = {"show20": "0.1.3", "show23": "0.1.3", "show24": "0.1.3", "show24intl": "0.1.2", "show26": "0.1.5"}
    beta = {game: "0.2.0-beta.1" for game in stable}
    repos = {"show20": "ChronoRixun/show20-pc", "show23": GAME_REPO, "show24": "ChronoRixun/show24-pc",
             "show24intl": "ChronoRixun/show24IC-pc", "show26": "ChronoRixun/show26-pc"}
    releases = {}
    for game in ("show20", "show23", "show24", "show24intl"):
        edition = game == "show24intl"
        for version, prerelease in ((stable[game], False), (beta[game], True)):
            draft = root / f"{game}-{version}"
            stage_bundle(draft, version, game=game, flags={"profile": {"edition": "intl-classic"},
                                                          "server": {"offline_only_v1": True}} if edition else None,
                         edition_builder={"build_overlay.py": b"# Synthetic edition builder\n"} if edition else None)
            releases[(repos[game], f"set-v{version}")] = (prerelease, RUNTIME_SET["build"](
                draft, version, game, "1.9.13" if edition else "1.1.0",
                **({"capabilities": ["offline-only-v1"]} if edition else {})))
    for version, selected in ((stable["show26"], "stable"), (beta["show26"], "beta")):
        fixture, _ = show26_part_feed(version, b"fixture runtime")
        assets = dict(fixture.sets[version])
        index = json.loads(assets["set.json"])
        index["channel"] = selected
        assets["set.json"] = json.dumps(index).encode("ascii")
        releases[(repos["show26"], f"v{version}")] = (selected == "beta", assets)

    settings = {"launcher-update-channel": "beta", "show20-runtime-channel": "beta",
                "show23-runtime-channel": "beta", "show24-runtime-channel": "beta",
                "show24intl-runtime-channel": "beta", "show26-runtime-channel": "beta"}
    write(data / "user/properties.json", (json.dumps(settings, indent=2) + "\n").encode())

    def run_mode(arguments, feed_port, run_instance):
        process = subprocess.Popen([exe, "-portable", "-test-instance", run_instance, *arguments],
                                   cwd=exe.parent, env=dict(env, LAUNCHER_FIXTURE_PORT=str(feed_port)),
                                   stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                   creationflags=subprocess.CREATE_NO_WINDOW)
        windows = []
        finished = threading.Event()

        def watch():
            while process.poll() is None and not finished.is_set():
                windows.extend(visible_windows(process.pid))
                time.sleep(0.005)

        watcher = threading.Thread(target=watch, daemon=True)
        watcher.start()
        try:
            output, error = process.communicate(timeout=180)
        finally:
            finished.set()
            watcher.join(5)
        assert not windows, windows
        return process.returncode, output.decode("utf-8", errors="replace"), error.decode("utf-8", errors="replace")

    with preload_stable_feed(root / "feed", releases) as (requests, port):
        code, output, error = run_mode(["-preload-stable"], port, instance)
        offline_code, offline_output, offline_error = run_mode(
            ["-preload-stable", "-offline"], port, f"{instance}-offline")

    expected = [f"preload {game} {stable[game]}: ok" for game in stable] + [f"preload done: {len(stable)} ok, 0 failed"]
    # The launcher's own log lines (release index, downloads) reach stdout too; these are the mode's lines.
    reported = [line for line in output.splitlines() if line.startswith("preload ")]
    assert code == 0, (code, output, error)
    assert reported == expected, reported

    packages = data / "packages"
    assembled = [packages / f"{game}-{stable[game]}" for game in ("show20", "show23", "show24", "show24intl")]
    assembled.append(packages / "show26-sets" / stable["show26"])
    for folder in assembled:
        assert (folder / "set.json").is_file(), folder
    for game in stable:
        assert not (packages / f"{game}-{beta[game]}").exists(), game
        assert not (packages / "show26-sets" / beta[game]).exists(), game

    stored = json.loads((data / "user/properties.json").read_bytes())
    for key, value in settings.items():
        expect(stored.get(key), value)
    log = (data / "data/logs/preload-stable.log").read_text(encoding="utf-8")
    assert log.splitlines() == expected, log

    zips = [path for path in requests if path.endswith(".zip")]
    assert zips and not any(beta[game] in path for path in zips for game in beta), zips
    offline_expected = [f"preload {game}: failed: offline mode" for game in stable] + [f"preload done: 0 ok, {len(stable)} failed"]
    reported_offline = [line for line in offline_output.splitlines() if line.startswith("preload ")]
    assert offline_code == 1, (offline_code, offline_output, offline_error)
    assert reported_offline == offline_expected, reported_offline
    return {"exitCode": code, "lines": expected, "assembled": [folder.name for folder in assembled],
            "zipRequests": len(zips), "offline": {"exitCode": offline_code, "lines": offline_expected},
            "channelSettings": settings}


def game_update_notice(work, exe, env, name, packager):
    """The start-up update check and Update and play (docs/game-channel.md#update-notice), against the
    fixture game feed: (a) a newer Show 23 set shows Update available on the tile and Home, and Play's
    Update and play downloads it, switches to it and starts the stand-in engine from the new version;
    (b) a set that needs a newer launcher says Update the launcher first, Play 0.2.8 plays the
    installed runtime, and a second start reuses the stored result without asking the feed; (c) after an
    update from Settings (not played, so the older server may still run) and Restore previous, the version
    left is not offered again and Play plays the restored runtime. Also exercise fresh startup
    caches followed by Play, the Home check, and a rate-limited feed."""
    results = {}
    cases = {"newer": ("0.2.10", "1.1.0"), "launcher": ("0.2.11", "99.0.0"), "restore": ("0.2.10", "1.1.0")}
    cases.update(dict.fromkeys(("play", "home", "limited"), ("0.2.10", "1.1.0")))
    for case, (version, minimum) in cases.items():
        instance = f"{name}-upd-{case}"
        data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
        root = work / f"update-notice-{case}"
        install = playable_show23_install(show23_028_install.write_install(root, packager, "0.2.8"))
        shutil.copytree(CEF, data / "data/cef/release")
        shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
        properties = data / "user/properties.json"
        staged_after_start = case in ("play", "home", "limited")
        settings = {"show23-install": str(install), "show23-player-name": "Fixture_Player"}
        if staged_after_start:
            settings["show23-update-check"] = json.dumps({"channel": "stable",
                "version": version if case == "limited" else "0.2.8", "needsLauncher": "",
                "size": 4096 if case == "limited" else 0,
                "checkedAt": int(time.time() * 1000) - (1 if case == "home" else 40) * 60 * 1000})
        write(properties, (json.dumps(settings, indent=2) + "\n").encode())
        draft = root / "draft"
        stage_bundle(draft, version)
        offer = {version: RUNTIME_SET["build"](draft, version, "show23", minimum)}
        source = SimpleNamespace(repo=GAME_REPO, sets={} if staged_after_start else offer, tampered={})
        trace_file = root / "engine.json"
        cdp, first, second = available_ports()
        case_env = dict(env, LAUNCHER_FIXTURE_ENGINE_OUTPUT=str(trace_file), LAUNCHER_FIXTURE_SERVER_PORTS=f"{first},{second}",
                        LAUNCHER_FIXTURE_UPDATE_NOTICE="1")
        listing = f"/repos/{source.repo}/releases?per_page=30"

        def shown(launcher, expression, timeout=90):
            try:
                return launcher.wait_command("get-games", lambda _: launcher.evaluate(
                    "(() => { const $ = id => document.getElementById(id); return !!(" + expression + "); })()"), timeout=timeout)
            except TimeoutError as error:
                raise AssertionError((expression, launcher.command("get-game-channel", {"game": "show23"}),
                                      launcher.command("get-show23"), launcher.evaluate(
                    "JSON.stringify({badge: document.getElementById('game-update-badge').outerHTML, "
                    "bar: document.getElementById('game-update-bar').textContent, "
                    "box: document.getElementById('message-box').textContent})"))) from error

        def prompt(launcher):
            shown(launcher, "$('message-box').classList.contains('visible')")
            return json.loads(launcher.evaluate("""JSON.stringify({
                title: document.getElementById('message-box-title').textContent,
                body: document.getElementById('message-box-content').textContent,
                buttons: [...document.querySelectorAll('#message-box .mb-buttons button')].map(b => b.textContent)})"""))

        def choose(launcher, label):
            launcher.evaluate("[...document.querySelectorAll('#message-box .mb-buttons button')]"
                              f".find(b => b.textContent === {json.dumps(label)}).click()")

        def playing(launcher):
            state = launcher.wait_command("get-play", lambda s: (s["phase"] == "playing" and trace_file.exists()) or
                                          s.get("result") not in (None, "stopped"), timeout=120)
            assert state["phase"] == "playing", (state, launcher.command("get-game-channel", {"game": "show23"}))
            return state, json.loads(trace_file.read_bytes())

        def stop(launcher):
            expect(launcher.command("stop-play"), True)
            stopped = launcher.wait_command("get-play", lambda s: s["phase"] == "idle", timeout=30)
            expect(stopped["result"], "stopped")
            trace_file.unlink()

        def listing_override(handler):
            if case != "limited":
                return False
            handler.send_error(403, "API rate limit exceeded")
            return True

        badge = "Update the launcher first" if case == "launcher" else "Update available · " + version
        sidebar = "Update launcher" if case == "launcher" else "Update available"
        with game_feed(source, zip_chunk_delay=0.02, serve_listing=listing_override) as (feed, requests):
            run_env = dict(case_env, LAUNCHER_FIXTURE_PORT=str(feed))
            with session(instance, cdp, exe, run_env) as launcher:
                launcher.wait_command("get-show23", lambda s: s["ready"] and not s["checkingRuntime"])
                if staged_after_start:
                    shown(launcher, "!$('play').disabled && !$('game-update-check').disabled")
                    cached = launcher.command("get-game-channel", {"game": "show23"})["update"]
                    expect((cached["due"], cached["kind"]), (False, "available" if case == "limited" else ""))
                    assert listing not in requests, requests
                    source.sets.update(offer)
                    if case == "home":
                        launcher.evaluate("document.getElementById('game-update-check').click()")
                        shown(launcher, "$('game-update-badge-text').textContent === " + json.dumps(badge) +
                              " && $('show23').querySelector('.nav-update-status').textContent === 'Update available'")
                        expect(launcher.command("check-game-channel", {"game": "show23", "reason": "home"}), False)
                        assert requests.count(listing) == 1, requests
                        results[case] = {"badge": badge, "listings": requests.count(listing)}
                    else:
                        launcher.evaluate("document.getElementById('play').click()")
                        asked = prompt(launcher)
                        expect(asked["buttons"], ["Update and play", "Play 0.2.8", "Cancel"])
                        choose(launcher, "Play 0.2.8")
                        _, trace = playing(launcher)
                        shown(launcher, "$('game-update-check').disabled && !$('message-box').classList.contains('visible')")
                        channel = launcher.command("get-game-channel", {"game": "show23"})
                        if case == "limited":
                            assert channel["checkFailed"] and not channel["error"], channel
                            expect(channel["update"]["checkedAt"], cached["checkedAt"])
                            expect(channel["update"]["version"], cached["version"])
                            expect(json.loads(properties.read_bytes())["show23-update-check"], settings["show23-update-check"])
                        expect(Path(trace["argv"][0]).parent.parent.name, "0.2.8")
                        assert not visible_windows(launcher.pid) + visible_windows(trace["pid"])
                        stop(launcher)
                        results[case] = {"prompt": asked, "failedCheck": channel["checkFailed"], "notice": channel["update"]}
                    assert requests.count(listing) == 1, requests
                    assert not any(path.endswith(".zip") for path in requests), requests
                    continue
                shown(launcher, f"!$('game-update-badge').hidden && $('game-update-badge-text').textContent === {json.dumps(badge)}"
                      f" && $('show23').querySelector('.nav-update-status').textContent === "
                      f"{json.dumps(sidebar)}")
                channel = launcher.command("get-game-channel", {"game": "show23"})
                notice = channel["update"]
                expect((notice["kind"], notice["version"], notice["due"]),
                       ("needsLauncher" if case == "launcher" else "available", version, False))
                if case == "launcher":
                    expect((notice["minLauncher"], channel["needsLauncher"], channel["needsVersion"]), (minimum, minimum, version))
                assert requests.count(listing) == 1, requests
                assert not any(path.endswith(".zip") for path in requests), "nothing is downloaded in the background"
                stored = json.loads((data / "user/properties.json").read_bytes())
                expect(json.loads(stored["show23-update-check"])["version"], version)

                if case == "restore":
                    # Update from Settings (download, then Update engine and server) without playing.
                    expect(launcher.command("download-game-channel", {"game": "show23", "version": version}), True)
                    launcher.wait_command("get-game-channel", lambda c: c["phase"] == "ready" and not c["busy"],
                                          {"game": "show23"}, timeout=120)
                    # The page's own download announces a ready set, and the tile then reads its status again
                    # (which offers the downloaded runtime); the command above does not, so announce it here.
                    launcher.evaluate("document.dispatchEvent(new CustomEvent('game-runtime-ready', "
                                      "{detail: {game: 'show23'}}))")
                    open_game_updates(launcher, "show23")
                    shown(launcher, "!$('settings-update-runtime-show23').hidden && !$('settings-update-runtime-show23').disabled", timeout=120)
                    launcher.evaluate("document.getElementById('settings-update-runtime-show23').click()")
                    shown(launcher, "$('message-box').classList.contains('visible')")
                    launcher.evaluate("document.querySelector('#message-box .mb-buttons .btn-primary').click()")
                    updated = launcher.wait_command("get-runtime-repair", lambda s: not s["busy"] and
                        (install / "manifests/runtime.txt").read_text().strip() == version, timeout=60)
                    assert updated["success"], updated
                    # Restore previous: the version left is not offered again.
                    launcher.wait_command("get-show23", lambda s: s["runtimeRollbackVersion"] == "0.2.8" and not s["checkingRuntime"],
                                          timeout=120)
                    shown(launcher, "!$('settings-rollback-runtime-show23').hidden && !$('settings-rollback-runtime-show23').disabled")
                    launcher.evaluate("document.getElementById('settings-rollback-runtime-show23').click()")
                    shown(launcher, "$('message-box').classList.contains('visible')")
                    launcher.evaluate("document.querySelector('#message-box .mb-buttons .btn-primary').click()")
                    restore = launcher.wait_command("get-runtime-repair", lambda s: not s["busy"] and
                        (install / "manifests/runtime.txt").read_text().strip() == "0.2.8", timeout=60)
                    assert restore["success"], restore
                    launcher.evaluate("document.getElementById('show23').click()")
                    launcher.wait_command("get-show23", lambda s: s["ready"] and not s["checkingRuntime"])
                    after = launcher.command("get-game-channel", {"game": "show23"})["update"]
                    expect((after["kind"], after["declined"]), ("", version))
                    shown(launcher, "$('game-update-badge').hidden && !$('play').disabled")
                    launcher.evaluate("document.getElementById('play').click()")
                    state, trace = playing(launcher)
                    assert not launcher.evaluate("document.getElementById('message-box').classList.contains('visible')")
                    assert Path(trace["argv"][0]).parent.parent.name == "0.2.8", trace["argv"][0]
                    windows = visible_windows(launcher.pid) + visible_windows(trace["pid"])
                    assert not windows, windows
                    stop(launcher)
                    results[case] = {"notice": notice, "afterRestore": after, "trace": trace["argv"][0],
                                     "zipRequests": [path.rsplit("/", 1)[1] for path in requests if path.endswith(".zip")],
                                     "runtime": (install / "manifests/runtime.txt").read_text().strip()}
                    continue
                launcher.evaluate("document.getElementById('play').click()")
                asked = prompt(launcher)
                if case == "newer":
                    expect(asked["title"], "Update available")
                    assert asked["body"].startswith(f"You have MLB The Show 23 0.2.8. {version} is available (about "), asked
                    expect(asked["buttons"], ["Update and play", "Play 0.2.8", "Cancel"])
                    choose(launcher, "Update and play")
                    shown(launcher, "!$('game-update-bar').hidden && /Downloading MLB The Show 23/.test($('game-update-text').textContent)"
                          " || $('game-update-text').textContent.startsWith('Installing') || "
                          "$('game-update-text').textContent.startsWith('Starting')")
                    state, trace = playing(launcher)
                    expect((install / "manifests/runtime.txt").read_text().strip(), version)
                    assert Path(trace["argv"][0]).parent.parent.name == version, trace["argv"][0]
                    previous = launcher.command("get-show23")["runtimeRollbackVersion"]
                    expect(previous, "0.2.8")
                    shown(launcher, "$('game-update-badge').hidden && $('game-update-bar').hidden")
                else:
                    expect(asked["body"], f"You have MLB The Show 23 0.2.8. {version} needs launcher {minimum} or newer, "
                           "so update the launcher first.")
                    expect(asked["buttons"], ["Update launcher", "Play 0.2.8", "Cancel"])
                    choose(launcher, "Play 0.2.8")
                    state, trace = playing(launcher)
                    expect((install / "manifests/runtime.txt").read_text().strip(), "0.2.8")
                    assert Path(trace["argv"][0]).parent.parent.name == "0.2.8", trace["argv"][0]
                windows = visible_windows(launcher.pid) + visible_windows(trace["pid"])
                assert not windows, windows
                stop(launcher)
                zips = [path.rsplit("/", 1)[1] for path in requests if path.endswith(".zip")]
                if case == "launcher":
                    assert not zips, zips
                    # Playing the installed version keeps the notice.
                    shown(launcher, f"$('game-update-badge-text').textContent === {json.dumps(badge)}")
            result = {"notice": notice, "prompt": asked, "trace": trace["argv"][0], "zipRequests": zips,
                      "runtime": (install / "manifests/runtime.txt").read_text().strip()}
            if case == "launcher":
                # A second start within three hours shows the stored result and asks the feed nothing.
                before = len(requests)
                with session(instance, available_ports()[0], exe, run_env) as launcher:
                    launcher.wait_command("get-show23", lambda s: s["ready"] and not s["checkingRuntime"])
                    shown(launcher, f"$('game-update-badge-text').textContent === {json.dumps(badge)}")
                    expect(launcher.command("get-game-channel", {"game": "show23"})["update"]["due"], False)
                    time.sleep(2)
                    asked = [path for path in requests[before:] if source.repo in path]
                    assert not asked, asked
                result["secondStartGameRequests"] = len([path for path in requests[before:] if source.repo in path])
            results[case] = result
    return results


def signed_test_kit(work, exe, env, name, packager):
    """Use a fixture-signed kit with the stand-in engine and keep the server floor through Restore."""
    instance = f"{name}-kit"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    base, kit_version, next_version = "0.2.8", "0.2.9-0.test.1", "0.2.9"
    install = playable_show23_install(show23_028_install.write_install(work / "kit-install", packager, base))
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    write(data / "user/properties.json", json.dumps({"show23-install": str(install),
        "show23-runtime-channel": "stable", "show23-player-name": "Fixture_Player"}).encode())
    kit_assets = RUNTIME_SET["build"](install, kit_version, "show23", "1.1.0")
    assert [name for name in kit_assets if name.endswith(".zip")]
    tool = runpy.run_path(str(ROOT / "tools/package-test-kit.py"))
    mirror = tool["MIRROR"]
    seed = hashlib.sha256(b"show-pc release index fixture key").digest()

    def signed_zip(path, assets, base_version=base):
        set_bytes = assets["set.json"]
        runtime = json.loads(set_bytes)
        body = json.dumps({"schema": 1, "kind": "show-pc-test-kit", "game": runtime["game"],
            "version": runtime["version"], "base": base_version, "title": "Fixture test kit",
            "created": "2026-12-09T00:00:00Z",
            "set": {"size": len(set_bytes), "sha256": hashlib.sha256(set_bytes).hexdigest()}}).encode()
        signature = base64.b64encode(mirror["ed25519_sign"](seed, tool["DOMAIN"] + body)) + b"\n"
        with ZipFile(path, "x", ZIP_STORED) as archive:
            archive.writestr("kit.json", body)
            archive.writestr("kit.json.sig", signature)
            archive.writestr("set.json", set_bytes)
            for part in runtime["parts"]:
                archive.writestr(part["name"], assets[part["name"]])
        return path

    kit = signed_zip(work / "test-show23-fixture.zip", kit_assets)
    wrong_base = signed_zip(work / "wrong-base.zip",
        RUNTIME_SET["build"](install, "0.2.8-0.test.1", "show23", "1.1.0"), "0.2.7")
    changed = dict(kit_assets)
    changed_set = json.loads(changed["set.json"])
    part = changed_set["parts"][1]
    changed_zip = BytesIO()
    with ZipFile(BytesIO(changed[part["name"]])) as source_zip, ZipFile(changed_zip, "w", ZIP_STORED) as replacement:
        for name in source_zip.namelist():
            contents = source_zip.read(name)
            replacement.writestr(name, contents + b"\n# Fixture change\n" if name == "olserver.py" else contents)
    changed[part["name"]] = changed_zip.getvalue()
    part.update(size=len(changed_zip.getvalue()), sha256=hashlib.sha256(changed_zip.getvalue()).hexdigest())
    changed["set.json"] = json.dumps(changed_set).encode()
    changed_server = signed_zip(work / "changed-server.zip", changed)

    draft = work / "regular-set"
    stage_bundle(draft, next_version)
    source = SimpleNamespace(repo=GAME_REPO, sets={next_version: RUNTIME_SET["build"](
        draft, next_version, "show23", "1.1.0")}, tampered={})
    trace = work / "kit-engine.json"
    port, first, second = available_ports()
    run_env = dict(env, LAUNCHER_FIXTURE_ENGINE_OUTPUT=str(trace), LAUNCHER_FIXTURE_SERVER_PORTS=f"{first},{second}")
    floor = install / "manifests/server-state-version.txt"
    selected = install / "manifests/runtime.txt"

    def play(launcher, version):
        expect(launcher.command("play-show23", {"skipUpdate": True}), True)
        launcher.wait_command("get-play", lambda row: row["phase"] == "playing" and trace.is_file(), timeout=120)
        report = json.loads(trace.read_bytes())
        expect(Path(report["argv"][0]).parent.parent.name, version)
        expect(visible_windows(launcher.pid) + visible_windows(report["pid"]), [])
        expect(launcher.command("stop-play"), True)
        launcher.wait_command("get-play", lambda row: row["phase"] == "idle", timeout=30)
        trace.unlink()

    game = {"game": "show23"}

    def request(launcher, action, **fields):
        return launcher.command("game-test-kit", {**game, "action": action, **fields})

    def ready(launcher):
        return launcher.wait_command("get-show23", lambda row: row["ready"] and not row["checkingRuntime"])

    def kit_result(launcher, phases):
        answer = launcher.wait_command("game-test-kit", lambda row: row["phase"] in phases,
                                       payload={**game, "action": "status"})
        launcher.wait_command("get-game-channel", lambda row: not row["busy"], payload=game)
        return answer

    with game_feed(source) as (feed, requests):
        run_env["LAUNCHER_FIXTURE_PORT"] = str(feed)
        with session(instance, port, exe, run_env, flags=("-offline",)) as launcher:
            ready(launcher)
            count = len(requests)
            channel = launcher.command("get-game-channel", game)
            expect((channel["channel"], channel["kitAccess"]), ("stable", True))
            expect(request(launcher, "inspect", downloadFiles=[str(wrong_base)]), True)
            expect(kit_result(launcher, ("error",))["error"], "This test kit needs installed runtime 0.2.7.")
            expect(request(launcher, "inspect", downloadFiles=[str(changed_server)]), True)
            rejected = kit_result(launcher, ("confirm", "error"))
            expect(request(launcher, "confirm", ticket=rejected["ticket"]), True)
            assert "changes the local server" in kit_result(launcher, ("error",))["error"]
            expect(selected.read_text().strip(), base)
            expect(request(launcher, "inspect", downloadFiles=[str(kit)]), True)
            offer = kit_result(launcher, ("confirm", "error"))
            expect(offer["phase"], "confirm")
            expect((offer["title"], offer["version"], offer["base"]), ("Fixture test kit", kit_version, base))
            expect(request(launcher, "confirm", ticket="stale"), False)
            expect(selected.read_text().strip(), base)
            # Hold this fixture's pointer open across the commit, then retry the same signed kit.
            with selected.open("rb"):
                expect(request(launcher, "confirm", ticket=offer["ticket"]), True)
                blocked = kit_result(launcher, ("installed", "error"))
                expect(blocked["error"], "Could not select the new runtime.")
                expect(selected.read_text().strip(), base)
                assert (install / "runtime" / kit_version).is_dir()
            expect(request(launcher, "inspect", downloadFiles=[str(kit)]), True)
            offer = kit_result(launcher, ("confirm", "error"))
            expect(request(launcher, "confirm", ticket=offer["ticket"]), True)
            result = kit_result(launcher, ("installed", "error"))
            expect(result["phase"], "installed")
            ready(launcher)
            expect(launcher.command("get-game-channel", game)["testBuild"], True)
            expect(len(requests), count)
            play(launcher, kit_version)
            expect(floor.read_text().strip(), base)
        with session(instance, available_ports()[0], exe, run_env) as launcher:
            status = ready(launcher)
            expect(status["runtimeRollbackVersion"], base)
            damaged = install / "runtime" / kit_version / "emulator/bbport.ini"
            original = damaged.read_bytes()
            damaged.write_bytes(b"Fixture damage")
            expect(launcher.command("verify-show23"), True)
            launcher.wait_command("get-verify", lambda row: not row["busy"])
            launcher.wait_command("get-show23", lambda row: row.get("runtimeRepairable"))
            expect(launcher.command("repair-runtime"), True)
            launcher.wait_command("get-runtime-repair", lambda row: not row["busy"] and row["success"])
            expect(damaged.read_bytes(), original)
            ready(launcher)
            expect(launcher.command("change-runtime", {"operation": "rollback", "version": base}), True)
            launcher.wait_command("get-runtime-repair", lambda row: not row["busy"] and row["success"])
            ready(launcher)
            play(launcher, base)
            expect(selected.read_text().strip(), base)
            expect(launcher.command("get-game-channel", game)["update"]["kind"], "")
            assert not (data / "test-kits" / ("show23-" + kit_version)).exists()
            expect(launcher.command("check-game-channel", game), True)
            launcher.wait_command("get-game-channel", lambda row: row["phase"] == "available" and not row["busy"], payload=game)
            # The launcher looks at the installed runtime again after Play and refuses a download meanwhile.
            ready(launcher)
            expect(launcher.command("download-game-channel", {**game, "version": next_version}), True)
            launcher.wait_command("get-game-channel", lambda row: row["phase"] == "ready", payload=game)
            launcher.wait_command("get-show23", lambda row: row.get("runtimeUpdateVersion") == next_version)
            expect(launcher.command("change-runtime", {"operation": "update", "version": next_version}), True)
            launcher.wait_command("get-runtime-repair", lambda row: not row["busy"] and row["success"])
            expect(selected.read_text().strip(), next_version)
        assert all(kit.name not in path and kit_version not in path for path in requests), requests
    return {"kit": kit_version, "restored": base, "updated": next_version, "kitNetworkRequests": 0,
            "repairedActiveKit": True, "recoveredAfterBlockedCommit": True}


def release_index_fallback(work, exe, env, name, packager):
    """The signed release index (docs/release-index.md) against the fixture game feed, from Home's Check
    for updates: (a) a signed index while GitHub's API answers 403: the update is found through the index
    and the API is not asked, and a set.json that isn't the listed one is refused; (b) the same index with a bad signature: the launcher asks the API, which
    now lists a newer set; (c) a bad signature and the API's 403: the calm failed check (the last result
    stands, no error). The fixture signs with the fixture build's test key (seed SHA-256 of
    "show-pc release index fixture key"), using tools/mirror-index.py's Ed25519."""
    spec = importlib.util.spec_from_file_location("mirror_index", ROOT / "tools/mirror-index.py")
    mirror = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mirror)
    seed = hashlib.sha256(b"show-pc release index fixture key").digest()
    instance = f"{name}-relidx"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    root = work / "release-index"
    install = playable_show23_install(show23_028_install.write_install(root, packager, "0.2.8"))
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    properties = data / "user/properties.json"
    write(properties, (json.dumps({"show23-install": str(install), "show23-player-name": "Fixture_Player",
        "show23-update-check": json.dumps({"channel": "stable", "version": "0.2.8", "needsLauncher": "", "size": 0,
                                           "checkedAt": int(time.time() * 1000) - 60 * 1000})}, indent=2) + "\n").encode())
    offers = {}
    for version in ("0.2.10", "0.2.11"):
        draft = root / f"draft-{version}"
        stage_bundle(draft, version)
        offers[version] = RUNTIME_SET["build"](draft, version, "show23", "1.1.0")
    source = SimpleNamespace(repo=GAME_REPO, sets={"0.2.10": offers["0.2.10"]}, tampered={})
    listing = f"/repos/{source.repo}/releases?per_page=30"
    index_path = f"/releases/v1/{source.repo.split('/')[1]}.json"
    state = {"api": "limited", "signature": "good"}
    served = {}

    def serve_index(handler):
        if handler.path not in (index_path, index_path + ".sig"):
            return False
        body = served["body"] if handler.path == index_path else served[state["signature"]]
        handler.send_response(200)
        handler.send_header("Content-Length", str(len(body)))
        handler.end_headers()
        handler.wfile.write(body)
        return True

    def listing_override(handler):
        if state["api"] != "limited":
            return False
        handler.send_error(403, "API rate limit exceeded")
        return True

    def shown(launcher, expression, timeout=90):
        try:
            return launcher.wait_command("get-games", lambda _: launcher.evaluate(
                "(() => { const $ = id => document.getElementById(id); return !!(" + expression + "); })()"), timeout=timeout)
        except TimeoutError as error:
            raise AssertionError((expression, launcher.command("get-game-channel", {"game": "show23"}), launcher.evaluate(
                "JSON.stringify({badge: document.getElementById('game-update-badge').outerHTML, "
                "status: document.getElementById('game-update-status').textContent, "
                "box: document.getElementById('message-box').textContent})"))) from error

    def check_from_home(launcher):
        shown(launcher, "!$('game-update-check').disabled")
        launcher.evaluate("document.getElementById('game-update-check').click()")
        return launcher.wait_command("get-game-channel", lambda c: not c["busy"] and c["phase"] != "checking",
                                     {"game": "show23"}, timeout=60)

    results = {}
    with game_feed(source, serve_listing=listing_override, serve_index=serve_index) as (feed, requests):
        origin = f"http://127.0.0.1:{feed}"
        now = int(time.time())
        releases = [{"tag": f"set-v{version}", "version": version, "prerelease": "-" in version, "draft": False,
                     "published": mirror.utc(now - 3600),
                     "assets": [{"name": file, "size": len(payload), "sha256": hashlib.sha256(payload).hexdigest(),
                                 "url": f"{origin}/{source.repo}/releases/download/set-v{version}/{file}"}
                                for file, payload in assets.items()]}
                    for version, assets in source.sets.items()]
        releases.append({"tag": "v0.2.8", "version": "0.2.8", "prerelease": False, "draft": False,
                         "published": mirror.utc(now - 7200), "assets": []})
        document = {"schema": 1, "repo": source.repo, "sequence": 5, "generated": mirror.utc(now - 3600),
                    "expires": mirror.utc(now + 14 * 86400), "releases": releases}
        served["body"] = (json.dumps(document, indent=1) + "\n").encode("ascii")
        served["good"] = base64.b64encode(mirror.ed25519_sign(seed, served["body"])) + b"\n"
        served["bad"] = base64.b64encode(mirror.ed25519_sign(seed, served["body"] + b" ")) + b"\n"
        mirror.parse_index(served["body"])

        run_env = dict(env, LAUNCHER_FIXTURE_PORT=str(feed))
        log_file = data / "data/logs/show-pc.log"
        with session(instance, available_ports()[0], exe, run_env) as launcher:
            launcher.wait_command("get-show23", lambda s: s["ready"] and not s["checkingRuntime"])
            shown(launcher, "!$('play').disabled && !$('game-update-check').disabled")
            assert index_path not in requests and listing not in requests, requests

            # (a) The index while the API is limited.
            check_from_home(launcher)
            shown(launcher, "$('game-update-badge-text').textContent === 'Update available · 0.2.10'")
            channel = launcher.command("get-game-channel", {"game": "show23"})
            expect((channel["update"]["kind"], channel["update"]["version"], channel["checkFailed"]), ("available", "0.2.10", False))
            expect((requests.count(index_path), requests.count(index_path + ".sig"), requests.count(listing)), (1, 1, 0))
            stored = json.loads(properties.read_bytes())
            expect(stored.get(f"release-index-sequence-{source.repo}"), "5")
            results["index"] = {"notice": channel["update"], "requests": [path for path in requests if source.repo in path or
                                                                           path.startswith("/releases/v1/")]}

            # A set.json of the right name and size whose bytes are not the listed ones: no offer from it.
            honest = offers["0.2.10"]["set.json"]
            digest = json.loads(honest)["parts"][0]["sha256"].encode()
            changed = honest.replace(digest, bytes([ord("0") if digest[0] != ord("0") else ord("1")]) + digest[1:])
            assert changed != honest and len(changed) == len(honest)
            source.sets["0.2.10"] = {**offers["0.2.10"], "set.json": changed}
            time.sleep(10.5)  # Home's Check for updates waits ten seconds between requests
            check_from_home(launcher)
            refused = launcher.wait_command("get-game-channel", lambda c: c.get("checkFailed") and not c["busy"], {"game": "show23"})
            expect((refused["error"], refused["update"]["version"], refused["update"]["checkedAt"]),
                   ("", "0.2.10", channel["update"]["checkedAt"]))
            source.sets["0.2.10"] = offers["0.2.10"]
            time.sleep(10.5)
            check_from_home(launcher)
            channel = launcher.wait_command("get-game-channel", lambda c: not c.get("checkFailed") and not c["busy"], {"game": "show23"})
            expect((channel["update"]["version"], requests.count(listing)), ("0.2.10", 0))
            results["changedSet"] = {"checkFailed": refused["checkFailed"], "notice": refused["update"]}

            # (b) A bad signature: the API, which now lists 0.2.11 too.
            state.update(api="ok", signature="bad")
            source.sets["0.2.11"] = offers["0.2.11"]
            time.sleep(10.5)  # Home's Check for updates waits ten seconds between requests
            check_from_home(launcher)
            shown(launcher, "$('game-update-badge-text').textContent === 'Update available · 0.2.11'")
            channel = launcher.command("get-game-channel", {"game": "show23"})
            expect((channel["update"]["version"], channel["checkFailed"]), ("0.2.11", False))
            expect((requests.count(index_path), requests.count(index_path + ".sig"), requests.count(listing)), (4, 4, 1))
            results["badSignature"] = {"notice": channel["update"]}

            # (c) Both fail: the last result stands, without an error.
            state["api"] = "limited"
            time.sleep(10.5)
            failed = check_from_home(launcher)
            failed = launcher.wait_command("get-game-channel", lambda c: c.get("checkFailed") and not c["busy"], {"game": "show23"})
            expect((failed["checkFailed"], failed["error"], failed["update"]["version"], failed["update"]["checkedAt"]),
                   (True, "", "0.2.11", channel["update"]["checkedAt"]))
            expect((requests.count(index_path), requests.count(listing)), (5, 2))
            shown(launcher, "$('game-update-badge-text').textContent === 'Update available · 0.2.11' && "
                            "!$('message-box').classList.contains('visible')")
            assert not any(path.endswith(".zip") for path in requests), requests
            assert not visible_windows(launcher.pid)
            results["bothFail"] = {"checkFailed": failed["checkFailed"], "error": failed["error"], "notice": failed["update"]}
        # The launcher logs while it shuts down, and it writes the log through a buffered stream; on a
        # loaded machine the last line can land a moment after the process exits. Read until the note
        # we need is there or the wait expires.
        deadline = time.monotonic() + scaled(5)
        while True:
            log = log_file.read_text(encoding="utf-8", errors="replace") if log_file.exists() else ""
            lines = [line.split("release index: ", 1)[1] for line in log.splitlines() if "release index: " in line]
            if any(line.startswith(f"{source.repo}: used, sequence 5") for line in lines):
                break
            if time.monotonic() > deadline:
                break
            time.sleep(0.2)
        assert any(line.startswith(f"{source.repo}: used, sequence 5") for line in lines), lines
        assert sum(f"{source.repo}: not used, the signature does not verify; asking GitHub" in line for line in lines) >= 2, lines
        assert str(data) not in log and "127.0.0.1" not in "\n".join(lines), lines
        results["log"] = lines
    return results


def show24_card_import(work, exe, env, name, *, capture=None):
    """Install two synthetic Show 24 sets and exercise Cards without starting the game."""
    instance = f"{name}-s24cards"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    root = work / "show24-cards"
    base, install, plan = root / "game", root / "install", root / "import-plan.json"
    reference_file = root / "references.json"
    references = {"base": show24_game_folder(base, False),
                  "update": show24_game_folder(root / "update", True)}
    write(reference_file, json.dumps(references).encode("ascii"))
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    old, new = "0.1.0", "0.1.1"
    draft = root / "draft"
    stage_bundle(draft, old, game="show24", server_script=b"# Older synthetic server\n")
    old_assets = RUNTIME_SET["build"](draft, old, "show24", "1.1.0")
    previous = root / "old-set.json"
    write(previous, old_assets["set.json"])
    stage_bundle(draft, new, game="show24")
    new_assets = RUNTIME_SET["build"](draft, new, "show24", "1.5.0", previous, mod_overlay=True)
    expect({entry["part"]: entry["version"] for entry in json.loads(new_assets["set.json"])["parts"]},
           {"emulator": old, "server": new, "profile": old})
    source = SimpleNamespace(repo="ChronoRixun/show24-pc", sets={old: old_assets}, tampered={})
    port, first, second = available_ports()
    env = dict(env, LAUNCHER_FIXTURE_SERVER_PORTS=f"{first},{second}",
               LAUNCHER_FIXTURE_SHOW24_REFERENCE=str(reference_file), LAUNCHER_FIXTURE_IMPORT_PLAN=str(plan),
               LAUNCHER_FIXTURE_IMPORT_TITLE="CUSA43942", LAUNCHER_FIXTURE_IMPORT_PAGE_SECONDS="0.45",
               SHOW24_BASE=str(root / "not the install"))
    game = {"game": "show24"}
    unlock = {**game, "key": "unlockAllCards"}
    settings = install / "data/profiles/default/server/unlock-all-cards.json"
    flags = ("-fixture-capture-window",) if capture else ()
    with game_feed(source) as (feed_port, _), session(
            instance, port, exe, dict(env, LAUNCHER_FIXTURE_PORT=str(feed_port)), flags=flags) as launcher:
        def shown(expression):
            return launcher.wait_command("get-games", lambda _: launcher.evaluate(
                "(() => { const $ = id => document.getElementById(id); return !!(" + expression + "); })()"))

        def select_game():
            launcher.evaluate("document.getElementById('show24').click()")
            shown("$('hero-title').textContent === 'MLB The Show 24'")

        def shot(label):
            if capture:
                launcher.evaluate("document.getElementById('cards-panel').scrollIntoView({block: 'center'})")
                capture(launcher, label)

        def download(version, final_phase):
            expect(launcher.command("check-game-channel", game), True)
            offer = launcher.wait_command("get-game-channel", lambda state: not state["busy"], game)
            expect((offer["phase"], offer["latest"]), ("available", version))
            expect(launcher.command("download-game-channel", {**game, "version": version}), True)
            fetched = launcher.wait_command("get-game-channel", lambda state: not state["busy"], game, timeout=45)
            assert fetched["phase"] == final_phase, fetched
            manifest = data / "packages" / f"show24-{version}" / "manifests" / version / "server.json"
            expect(json.loads(manifest.read_bytes())["version"], version)

        download(old, "up-to-date")
        expect(launcher.command("setup-show24", {"kind": "folder", "base": str(base),
                                                 "install": str(install)}), {"busy": True})
        setup = launcher.wait_command("get-show24-setup", lambda state: not state["busy"])
        expect(setup["stages"]["finish"]["state"], "done")
        launcher.wait_command("get-show24", lambda state: state["ready"] and not state["checkingRuntime"])
        expect(launcher.command("get-mods", game)["supported"], False)
        select_game()
        shown("!$('cards-panel').hidden && !$('cards-unavailable').hidden && "
              "$('cards-download').hidden && $('unlock-all-cards-row').hidden")
        expect(launcher.command("get-card-import", game), {"supported": False, "blocked": "unsupported"})
        expect(launcher.command("start-card-import", game), "unsupported")
        expect(launcher.command("save-setting", {**unlock, "value": "true"}), False)
        assert (install / "runtime/0.1.0/server/card_import.py").is_file() and not settings.exists()
        shot("unsupported")

        source.sets = {old: old_assets, new: new_assets}
        download(new, "ready")
        launcher.wait_command("get-show24", lambda state: state.get("runtimeUpdateVersion") == new)
        expect(launcher.command("change-show24-runtime", {"operation": "update", "version": new}), True)
        changed = launcher.wait_command("get-show24-runtime-repair", lambda state: not state["busy"])
        assert changed["success"], changed
        expect(launcher.command("get-mods", game)["supported"], True)
        emulator = install / "manifests" / new / "emulator.json"
        expect(json.loads(emulator.read_bytes())["mod_overlay_v1"], True)
        select_game()
        shown("$('cards-unavailable').hidden && !$('cards-download').hidden && "
              "!$('import-cards').disabled && !$('unlock-all-cards').disabled")
        shot("ready")

        expect(launcher.command("save-setting", {**unlock, "value": "true"}), True)
        expect(json.loads(settings.read_bytes()), {"unlock_all_cards": True})
        expect(launcher.command("get-settings", game)["unlockAllCards"], True)
        expect(launcher.command("get-settings")["unlockAllCards"], False)
        expect(launcher.command("save-setting", {**unlock, "value": "false"}), True)
        assert not settings.exists()

        write(plan, b'{"pictures": 80, "pictureSeconds": 0.2}')
        notice = confirm_card_download(launcher, "import-cards", "30 minutes or more")
        assert "continues where it left off" in notice, notice
        shown("/Page [12] of 3/.test($('cards-progress-text').textContent) && $('cards-pictures-row').hidden")
        progress = launcher.wait_command("get-card-import", lambda state: state["busy"] and
                                         state.get("pictureTotal") == 80, game)
        expect(progress["page"], 3)
        shown("!$('cards-pictures-row').hidden && !$('cancel-card-import').hidden && "
              "$('cards-pictures').value > 0 && $('cards-pictures').max === 80 && "
              "/Card pictures: [1-9][0-9]* of 80/.test($('cards-pictures-text').textContent)")
        if capture:
            shown("$('cards-pictures').value >= 20")
        shot("show24-pictures")
        launcher.evaluate("document.getElementById('cancel-card-import').click()")
        launcher.wait_command("get-card-import", lambda state: state.get("result") == "canceled", game)
        shown("$('cards-pictures-row').hidden && /canceled/i.test($('cards-result').textContent) && "
              "!$('import-cards').disabled")

        write(plan, b'{"pictures": 8, "pictureSeconds": 0.2}')
        confirm_card_download(launcher, "import-cards", "30 minutes or more")
        done = launcher.wait_command("get-card-import", lambda state: state.get("result") == "complete", game)
        expect(done["cards"], 4101)
        shown("/4,101/.test($('cards-status').textContent) && !$('import-cards').disabled")
        published = install / "data/import-cache" / done["date"] / "manifest.json"
        catalogue = published.read_bytes()
        assert "cards" not in launcher.command("get-card-import")

        write(plan, b'{"networkError": true}')
        expect(confirm_card_download(launcher, "import-cards"), "")
        failed = launcher.wait_command("get-card-import", lambda state: state.get("result") == "network", game)
        assert "import: network error:" in Path(failed["log"]).read_text(encoding="utf-8"), failed
        expect(published.read_bytes(), catalogue)
        shown("/connection failed/.test($('cards-result').textContent)")

        expect(launcher.command("save-setting", {"key": "offline", "value": "true"}), True)
        expect(launcher.command("start-card-import", game), "offline")
        expect(launcher.command("change-show24-runtime", {"operation": "rollback", "version": old}), True)
        restored = launcher.wait_command("get-show24-runtime-repair", lambda state: not state["busy"])
        assert restored["success"], restored
        select_game()
        shown("!$('cards-unavailable').hidden && $('cards-download').hidden && $('unlock-all-cards-row').hidden")
        assert capture or not visible_windows(launcher.pid)
    return {"unsupportedServer": old, "readyServer": new, "cards": done["cards"],
            "canceledDuringPictures": True, "networkError": failed["result"], "publishedCataloguePreserved": True,
            "unlockFileRemoved": True, "rollbackGatesCards": True}


def show23_010_install(out, packager):
    """An install as show23-pc 0.1.0 left it: the emulator layout (one engine file, shadPS4.exe, in 0.1.0
    manifests) and no server floor yet. Made from the 0.2.8 fixture install; the game record is the same."""
    install = show23_028_install.write_install(out, packager, "0.2.8")
    (install / "manifests/0.2.8").rename(install / "manifests/0.1.0")
    (install / "runtime/0.2.8").rename(install / "runtime/0.1.0")
    shutil.rmtree(install / "runtime/0.1.0/emulator")
    engine = b"MZ stand-in emulator\n"
    write(install / "runtime/0.1.0/emulator/shadPS4.exe", engine)
    for part in ("emulator", "server", "profile"):
        path = install / "manifests/0.1.0" / f"{part}.json"
        manifest = json.loads(path.read_bytes())
        manifest["version"] = "0.1.0"
        if part == "emulator":
            manifest["files"] = [{"path": "shadPS4.exe", "size": len(engine), "sha256": hashlib.sha256(engine).hexdigest()}]
        path.write_bytes(json.dumps(manifest).encode("ascii"))
    (install / "manifests/server-state-version.txt").unlink()
    write(install / "manifests/runtime.txt", b"0.1.0\n")
    return install


def show23_import_source(work, exe, env, name, packager):
    """Import from show23-pc picks the right source and says which: a stale non-portable profile (in
    %LOCALAPPDATA%, redirected to a test folder) names an install still on the 0.1 engine, and a good portable
    show23-pc. With the good one beside the launcher it is found and imported on its own; with only the stale
    one, the panel names its folder and install and says the old engine, Import stays off, and the good one,
    chosen by folder, imports. Neither install nor either old tree is changed."""
    root = work / "import-source"
    good_install = show23_028_install.write_install(root / "good", packager, "0.2.8")
    old_install = show23_010_install(root / "old 0.1", packager)
    local_base = root / "LocalAppData"
    stale = local_base / "show23-pc"
    write(stale / "user/properties.json", json.dumps({
        "launcher-update-channel": "stable", "show23-install": str(old_install),
        "show23-player-name": "Stale_Profile"}, indent=4).encode("ascii"))
    good_top = root / "Real show23-pc"
    good = show23_028_portable_tree(good_top, good_install)
    skip = {"manifests/runtime.lock"}
    before = {"good": tree_digest(good_install, skip), "old": tree_digest(old_install, skip),
              "stale": tree_digest(stale), "tree": tree_digest(good_top)}
    local_env = dict(env, LAUNCHER_FIXTURE_LOCALAPPDATA=str(local_base))
    shots = {}

    def prepare(instance):
        data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
        shutil.copytree(CEF, data / "data/cef/release")
        shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
        return data

    def panel(launcher, label, ready):
        launcher.evaluate("document.getElementById('settings').click()")
        launcher.wait_command("get-import-show23-pc", lambda _: launcher.evaluate(
            "!document.getElementById('settings-page').hidden && " + ready))
        launcher.evaluate("document.getElementById('settings-import').scrollIntoView()")
        path = work / f"import-source-{label}.png"
        launcher.screenshot(path)
        shots[label] = str(path)
        if SCREENSHOTS:
            shutil.copyfile(path, SCREENSHOTS / path.name)
        return launcher.evaluate("({source: document.getElementById('import-source').textContent, "
                                 "install: document.getElementById('import-install').textContent, "
                                 "result: document.getElementById('import-result').hidden ? '' : "
                                 "document.getElementById('import-result').textContent, "
                                 "importDisabled: document.getElementById('import-show23-pc').disabled, "
                                 "pickOffered: !document.getElementById('import-pick-row').hidden})")

    # The good show23-pc beside the launcher (its portable folder, test-instance name), the stale one in
    # %LOCALAPPDATA%: the good one is found, the stale one is listed with its problem.
    instance = f"{name}-src-auto"
    prepare(instance)
    beside = exe.parent / f"show23-pc-test-{instance.lower()}"
    shutil.copytree(good, beside)
    with session(instance, available_ports()[0], exe, local_env) as launcher:
        auto_found = launcher.command("get-import-show23-pc")
        expect((Path(auto_found["source"]), auto_found["origin"], Path(auto_found["install"]), auto_found["problem"]),
               (beside, "portable", good_install, ""))
        expect([(Path(row["source"]), row["origin"], row["problem"], row["detail"]) for row in auto_found["candidates"]],
               [(beside, "portable", "", ""), (stale, "local", "oldRuntime", "0.1.0")])
        auto_panel = panel(launcher, "auto", "!document.getElementById('import-install').hidden")
        expect(auto_panel["source"], f"Found: {beside}")
        expect(auto_panel["install"], f"Install: {good_install}")
        assert not auto_panel["importDisabled"] and not auto_panel["pickOffered"] and not auto_panel["result"], auto_panel
        expect(launcher.command("import-show23-pc"), {"started": True})
        auto = launcher.wait_command("get-import-show23-pc", lambda state: not state["busy"] and state["result"])["result"]
        assert auto["problem"] == "" and auto["recorded"], auto
        expect((Path(auto["source"]), Path(auto["install"])), (beside, good_install))
        launcher.wait_command("get-show23", lambda state: state["ready"] and not state["checkingRuntime"])
        expect(launcher.command("get-settings")["playerName"], "Old_Player")
        windows = visible_windows(launcher.pid)
        assert not windows, windows

    # Only the stale profile is found: the panel names it and its install and says the old engine; Import
    # without a folder is refused the same way and names them; the good tree chosen by folder imports.
    instance = f"{name}-src-choose"
    data = prepare(instance)
    with session(instance, available_ports()[0], exe, local_env) as launcher:
        found = launcher.command("get-import-show23-pc")
        expect((Path(found["source"]), found["origin"], Path(found["install"]), found["problem"], found["detail"]),
               (stale, "local", old_install, "oldRuntime", "0.1.0"))
        stale_panel = panel(launcher, "old-engine", "document.getElementById('import-show23-pc').disabled && "
                            "!document.getElementById('import-pick-row').hidden")
        expect(stale_panel["source"], f"Found: {stale}")
        expect(stale_panel["install"], f"Install: {old_install}")
        expect(stale_panel["result"],
               "This install still has the old 0.1 engine. Open it in show23-pc and update it first, then import.")
        expect(launcher.command("import-show23-pc"), {"started": True})
        refused = launcher.wait_command("get-import-show23-pc", lambda state: not state["busy"] and state["result"])["result"]
        expect((refused["problem"], refused["detail"], Path(refused["source"]), Path(refused["install"])),
               ("oldRuntime", "0.1.0", stale, old_install))
        saved = data / "user/properties.json"
        assert not (data / "user/migrated.txt").exists()
        assert not saved.exists() or "show23-install" not in json.loads(saved.read_bytes())
        launcher.evaluate("window.MigrationView.refresh(); true")
        launcher.wait_command("get-import-show23-pc", lambda _: launcher.evaluate(
            "document.getElementById('import-result').textContent.includes('show23-pc folder:')"))
        named = launcher.evaluate("document.getElementById('import-result').textContent")
        expect(named, "This install still has the old 0.1 engine. Open it in show23-pc and update it first, then import. "
                      f"show23-pc folder: {stale}. Install: {old_install}.")
        # Choose folder: the page sends the folder the dialog returned (a test instance has no dialog).
        expect(launcher.command("import-show23-pc", {"folder": str(good_top)}), {"started": True})
        chosen = launcher.wait_command("get-import-show23-pc", lambda state: not state["busy"])["result"]
        assert chosen["problem"] == "" and chosen["recorded"], chosen
        expect((Path(chosen["source"]), Path(chosen["install"])), (good, good_install))
        game = launcher.wait_command("get-show23", lambda state: state["ready"] and not state["checkingRuntime"])
        expect(Path(game["folder"]), good_install)
        done = (data / "user/migrated.txt").read_text(encoding="utf-8")
        assert f"\nsource {good}\n" in done and f"\ninstall {good_install}\n" in done, done
        windows += visible_windows(launcher.pid)
        assert not windows, windows

    after = {"good": tree_digest(good_install, skip), "old": tree_digest(old_install, skip),
             "stale": tree_digest(stale), "tree": tree_digest(good_top)}
    expect(after, before)
    return {"goodInstall": str(good_install), "oldInstall": str(old_install), "staleProfile": str(stale),
            "goodTree": str(good), "auto": {"found": auto_found, "import": auto, "panel": auto_panel},
            "choose": {"found": found, "panel": stale_panel, "refusal": refused, "named": named, "import": chosen},
            "screenshots": shots, "visibleOrForegroundWindows": windows}


def lobby_line(source, host, port=3450, send=b""):
    """Connect to the disposable lobby and read its challenge or refusal."""
    with socket.socket() as client:
        client.settimeout(5)
        client.bind((source, 0))
        client.connect((host, port))
        with client.makefile("rb") as stream:
            first = json.loads(stream.readline(16 * 1024 + 1))
            if not send:
                return first
            expect(first["type"], "challenge")
            client.sendall(send)
            return json.loads(stream.readline(16 * 1024 + 1))


def friend_match(work, exe, env, name, packager):
    """Two test instances on one PC host and join a friend match over loopback addresses with the
    stand-in engine and server: refusals, a match data mismatch on both sides, a full match from
    lobby to end reason, and match data that changes before the start."""
    host_address, join_address = "127.0.0.2", "127.0.0.3"
    root = work / "friend-match"
    sides = {}
    cdp_ports = available_ports()
    server_ports = available_ports() + available_ports()
    feed = available_ports()[0]
    for index, (role, address, player) in enumerate((("host", host_address, "Host_Player"),
                                                     ("join", join_address, "Join_Player"))):
        instance = f"{name}-v{role[0]}"
        data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
        install = playable_show23_install(show23_028_install.write_install(root / role, packager, "0.2.8"))
        shutil.copytree(CEF, data / "data/cef/release")
        shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
        write(data / "user/properties.json", (json.dumps(
            {"show23-install": str(install), "show23-player-name": player}, indent=2) + "\n").encode())
        trace, finish = root / f"{role}-engine.json", root / f"{role}-finish.txt"
        plan = root / f"{role}-import.json"
        sides[role] = {
            "instance": instance, "install": install, "address": address, "trace": trace, "finish": finish, "plan": plan,
            "port": cdp_ports[index],
            "env": dict(env, LAUNCHER_FIXTURE_ENGINE_OUTPUT=str(trace), LAUNCHER_FIXTURE_ENGINE_FINISH=str(finish),
                        LAUNCHER_FIXTURE_VERSUS_ADDRESS=address,
                        LAUNCHER_FIXTURE_PORT=str(feed), LAUNCHER_FIXTURE_IMPORT_PLAN=str(plan),
                        LAUNCHER_FIXTURE_SERVER_PORTS=f"{server_ports[2 * index]},{server_ports[2 * index + 1]}")}
    shots, steps = [], {}

    with contextlib.ExitStack() as stack:
        for role, side in sides.items():
            side["ui"] = stack.enter_context(session(side["instance"], side["port"], exe, side["env"]))
        host, join = sides["host"]["ui"], sides["join"]["ui"]

        def state(ui):
            return ui.command("get-versus", {"game": "show23"})

        def until(ui, predicate, timeout=30):
            return ui.wait_command("get-versus", predicate, {"game": "show23"}, timeout=timeout)

        def shown(ui, expression, timeout=20):
            return ui.wait_command("get-games", lambda _: ui.evaluate(expression), timeout=timeout)

        def text(ui, element):
            return ui.evaluate(f"document.getElementById('{element}').textContent.trim()")

        def page(ui):
            return {key: text(ui, key) for key in ("versus-status", "versus-alert-text", "versus-host-state",
                                                    "versus-teams-text", "versus-match-text")}

        def shot(step):
            for role in ("host", "join"):
                path = work / f"stage9-{len(steps) + 1:02}-{step}-{role}.png"
                sides[role]["ui"].screenshot(path)
                shots.append(str(path))
                if SCREENSHOTS:
                    shutil.copyfile(path, SCREENSHOTS / path.name)
            steps[step] = {role: page(sides[role]["ui"]) for role in ("host", "join")}

        def click(ui, element, value=None):
            # A button the page has disabled (while it waits for an answer) ignores clicks.
            shown(ui, f"(e => e && !e.hidden && !e.disabled)(document.getElementById('{element}'))")
            if value is not None:
                ui.evaluate(f"document.getElementById('{element}').value = {json.dumps(value)}")
            ui.evaluate(f"document.getElementById('{element}').click()")

        def failed(ui, reason, timeout=30):
            return until(ui, lambda s: s["phase"] == "idle" and s["error"] == reason, timeout)

        def unlock(ui, value):
            expect(ui.command("save-setting", {"key": "unlockAllCards", "value": "true" if value else "false"}), True)

        for side in sides.values():
            # The page is a developer setting, always on in a test instance.
            settings = side["ui"].command("get-settings")
            assert settings["developerVersus"] and settings["testInstance"], settings
            side["ui"].wait_command("get-show23", lambda s: s["ready"] and not s["checkingRuntime"])
            until(side["ui"], lambda s: s["capability"] == 1 and not s["checking"])
            shown(side["ui"], "!document.getElementById('versus-open').hidden")
            click(side["ui"], "versus-open")
            shown(side["ui"], "!document.getElementById('versus-panel').hidden && "
                              "document.getElementById('versus-status').textContent.startsWith('Host a match')")
        shot("ready")

        # Refusals before anything listens or starts.
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as busy_udp:
            busy_udp.bind((host_address, 3450))
            click(host, "versus-host")
            failed(host, "udpPort")
        with socket.socket() as busy_tcp:
            busy_tcp.bind((host_address, 3450))
            busy_tcp.listen()
            click(host, "versus-host")
            failed(host, "lobbyPort")
        with create_mutex(f"show23-pc-app-test-{sides['host']['instance'].lower()}"):
            until(host, lambda s: s["blocked"] == "oldLauncher")
            # The page keeps Host disabled and says why; the command refuses too.
            shown(host, "document.getElementById('versus-host').disabled && document.getElementById('versus-status')"
                        ".textContent === 'The show23-pc launcher is running. Close it first.'")
            expect(host.command("host-versus", {"game": "show23"}), {"started": True})
            failed(host, "oldLauncher")
        until(host, lambda s: s["blocked"] == "")

        expect(join.command("play-show23", {"playerName": "Join_Player"}), True)
        join.wait_command("get-play", lambda s: s["phase"] == "playing", timeout=60)
        until(join, lambda s: s["blocked"] == "play")
        shown(join, "document.getElementById('versus-join').disabled && "
                    "document.getElementById('versus-status').textContent === 'Stop Play first.'")
        example = f"S23-{host_address}-00000000-{'0' * 32}"
        expect(join.command("join-versus", {"game": "show23", "target": example}), {"started": True})
        failed(join, "play")
        shown(join, "document.getElementById('versus-alert-text').textContent === 'Stop Play first.'")
        shot("busy-refusals")
        plain_trace = json.loads(sides["join"]["trace"].read_bytes())
        assert "--show23-versus" not in plain_trace["argv"], plain_trace
        expect(join.command("stop-play"), True)
        join.wait_command("get-play", lambda s: s["phase"] == "idle", timeout=30)
        sides["join"]["trace"].unlink()
        until(join, lambda s: s["blocked"] == "")

        expect(join.command("join-versus", {"game": "show23", "target": host_address}),
               {"started": False, "error": "code"})
        expect(join.command("join-versus", {"game": "show23", "target": example.replace("S23-", "S24-")}),
               {"started": False, "error": "otherGame"})
        expect(join.command("join-versus", {"game": "show23", "target": "not a code"}), {"started": False, "error": "code"})

        # Different match data: refused early by the code, then by the lobby on both screens.
        click(host, "versus-host")
        hosting = until(host, lambda s: s["phase"] == "hosting")
        code = hosting["addresses"][0]["code"]
        prefix, address, fingerprint, invitation = code.split("-")
        expect((prefix, address, fingerprint), ("S23", host_address, hosting["fingerprint"]))
        assert len(invitation) == 32 and all(c in "0123456789abcdef" for c in invitation)
        expect(join.command("join-versus", {"game": "show23", "target": code.replace(host_address, join_address)}),
               {"started": True})
        failed(join, "address")
        unlock(join, True)
        click(join, "versus-target", code)
        click(join, "versus-join")
        failed(join, "codeMismatch")
        join.command("get-match-data", {"game": "show23", "refresh": True})
        local = join.wait_command("get-match-data", lambda state: not state["busy"] and state["ready"],
                                  {"game": "show23"}, timeout=30)
        click(join, "versus-target", f"S23-{host_address}-{local['digest'][:8]}-{invitation}")
        click(join, "versus-join")
        mismatch = failed(join, "fingerprint")
        expect(mismatch["errorPart"], "unlock-all-cards")
        turned = until(host, lambda s: s.get("refused", {}).get("reason") == "fingerprint")
        expect(turned["refused"], {"reason": "fingerprint", "part": "unlock-all-cards", "address": join_address, "count": 1})
        expect(turned["phase"], "hosting")
        shown(join, "document.getElementById('versus-alert-text').textContent.includes('Unlock all cards differs')")
        shown(host, "document.getElementById('versus-host-state').textContent.includes('turned away')")
        shot("different-match-data")
        unlock(join, False)

        # The host turns away its own address and another lobby version.
        expect(lobby_line(host_address, host_address), {"lobby": 2, "type": "refuse", "reason": "address"})
        expect(lobby_line("127.0.0.4", host_address, send=b'{"lobby":1,"type":"hello"}\n'),
               {"lobby": 2, "type": "refuse", "reason": "protocol"})
        until(host, lambda s: s.get("refused", {}).get("reason") == "protocol" and s["refused"]["count"] == 3)

        # Exercise the absolute handshake timeout while the listener is also servicing a busy reply.
        with socket.socket() as incomplete:
            incomplete.settimeout(12)
            incomplete.bind(("127.0.0.4", 0))
            incomplete.connect((host_address, 3450))
            with incomplete.makefile("rb") as stream:
                expect(json.loads(stream.readline(16 * 1024 + 1))["type"], "challenge")
                incomplete.sendall(b"{")
                expect(lobby_line("127.0.0.5", host_address), {"lobby": 2, "type": "refuse", "reason": "busy"})
                expect(json.loads(stream.readline(16 * 1024 + 1))["reason"], "timeout")
        until(host, lambda s: s.get("refused", {}).get("reason") == "timeout")
        expect(lobby_line("127.0.0.4", host_address, send=b"invalid\n")["reason"], "invalid")
        until(host, lambda s: s.get("refused", {}).get("reason") == "invalid")

        # Both sides are importing when they Host/Join. Neither has published a new catalogue,
        # and they keep the same fingerprint through the lobby and engine handoff.
        expect(host.command("cancel-versus", {"game": "show23"}), True)
        until(host, lambda s: s["phase"] == "idle")
        for side in sides.values():
            write(side["plan"], b'{"resumePages": true, "quietSeconds": 90}')
            side["ui"].wait_command("get-show23", lambda s: s["ready"] and not s["checkingRuntime"])
            # An idle lobby can still be releasing its card-import reservation.
            side["ui"].wait_command("get-card-import", lambda s: s.get("blocked") != "playing")
            expect(side["ui"].command("start-card-import"), "started")
            side["ui"].wait_command("get-card-import", lambda s: s["busy"] and s.get("page", 0) > 0)
        click(host, "versus-host")
        hosting = until(host, lambda s: s["phase"] == "hosting")
        code, fingerprint = hosting["addresses"][0]["code"], hosting["fingerprint"]
        expect(host.command("get-card-import")["paused"], True)
        click(join, "versus-target", code)
        click(join, "versus-join")
        joined = until(join, lambda s: s["phase"] == "accepted")
        expect(join.command("get-card-import")["paused"], True)
        expect(joined["peer"], {"address": host_address, "player": "Host_Player"})
        accepted = until(host, lambda s: s["phase"] == "accepted")
        expect({k: accepted["peer"][k] for k in ("address", "player")}, {"address": join_address, "player": "Join_Player"})
        old_connection = accepted["peer"]["connection"]
        expect(join.command("cancel-versus", {"game": "show23"}), True)
        until(join, lambda s: s["phase"] == "idle")
        until(host, lambda s: s["phase"] == "hosting")
        join.wait_command("get-card-import", lambda s: s["busy"] and not s["paused"])
        click(join, "versus-target", code)
        click(join, "versus-join")
        until(join, lambda s: s["phase"] == "accepted")
        replacement = until(host, lambda s: s["phase"] == "accepted")
        assert replacement["peer"]["connection"] != old_connection
        expect(host.command("start-versus", {"game": "show23", "connection": old_connection}), False)
        expect(host.command("get-play")["phase"], "idle")
        shown(host, "window.VersusView.state()?.peer?.connection === " + json.dumps(replacement["peer"]["connection"]))
        for ui in (host, join):
            shown(ui, "!document.getElementById('versus-teams').hidden")
            cards = ui.command("get-card-import")
            assert cards["paused"] and not cards["busy"] and "date" not in cards, cards
            ui.command("get-match-data", {"game": "show23", "refresh": True})
            live = ui.wait_command("get-match-data", lambda s: not s["busy"], {"game": "show23"})
            assert live["ready"], live
            expect(live["digest"][:8], fingerprint)
        assert text(host, "versus-teams-text").startswith("Home: Host_Player (host). Away: Join_Player (joiner)."), page(host)
        assert text(join, "versus-teams-text").startswith("Home: Host_Player (host). Away: Join_Player (joiner)."), page(join)
        shot("joined")
        click(host, "versus-start")
        until(host, lambda s: s["phase"] == "playing" and s["playPhase"] == "playing", 60)
        until(join, lambda s: s["phase"] == "playing" and s["playPhase"] == "playing", 60)
        traces = {}
        for role, side in sides.items():
            side["ui"].wait_command("get-play", lambda _: side["trace"].exists(), timeout=30)
            traces[role] = json.loads(side["trace"].read_bytes())
            assert not visible_windows(traces[role]["pid"]), role
        host_argv, join_argv = traces["host"]["argv"], traces["join"]["argv"]
        expect(host_argv[12:16], ["--show23-versus", f"host:{join_address}", "--show23-versus-result", host_argv[15]])
        expect(join_argv[12:16], ["--show23-versus", f"join:{host_address}", "--show23-versus-result", join_argv[15]])
        assert len(host_argv) == 16 and len(join_argv) == 16, (host_argv, join_argv)
        for role, argv in (("host", host_argv), ("join", join_argv)):
            result = Path(argv[15])
            expect(result.parent, sides[role]["install"] / "data/logs")
            assert result.name.startswith("pvp-") and result.suffix == ".json" and result.is_file(), result
        expect(host_argv[10], "--show23-local-ca")
        with socket.socket() as probe:
            probe.settimeout(2)
            assert probe.connect_ex((host_address, 3450)) != 0, "the host closes the lobby once its game runs"
        for ui in (host, join):
            shown(ui, "document.getElementById('versus-match-text').textContent === 'The two games are connected.'")
        shot("playing")

        # Prove restart after natural engine exit while keeping the fingerprint unchanged for the
        # later mismatch scenario. The stand-in reconnects, reuses its pages and reports a network error.
        for side in sides.values():
            write(side["plan"], b'{"resumePages": true, "networkError": true}')
        sides["host"]["finish"].write_text("QUIT_ON")
        sides["join"]["finish"].write_text("QUIT")
        host_over = until(host, lambda s: s["phase"] == "idle" and s["outcome"], 30)
        join_over = until(join, lambda s: s["phase"] == "idle" and s["outcome"], 30)
        expect((host_over["outcome"], host_over["match"]["endReason"], host_over["match"]["final"]), ("opponentQuit", "QUIT_ON", True))
        expect((join_over["outcome"], join_over["match"]["endReason"], join_over["match"]["final"]), ("youQuit", "QUIT", True))
        shown(host, "document.getElementById('versus-match-text').textContent === 'Match over: your opponent quit.'")
        shown(join, "document.getElementById('versus-match-text').textContent === 'Match over: you quit the game.'")
        expect(host.command("get-play")["result"], "finished")
        for side in sides.values():
            resumed = side["ui"].wait_command("get-card-import", lambda s: s.get("result") == "network", timeout=40)
            assert "import: reused " in Path(resumed["log"]).read_text(encoding="utf-8")
            expect(side["ui"].command("cancel-card-import"), True)
        shot("over")

        # Match data that changes after the lobby compared it: the start is refused on both sides.
        for ui in (host, join):
            click(ui, "versus-done")
        for side in sides.values():
            side["trace"].unlink()
            side["finish"].unlink()
        write(sides["host"]["plan"], b'{"resumePages": true, "quietSeconds": 90}')
        expect(host.command("start-card-import"), "started")
        host.wait_command("get-card-import", lambda s: s["busy"])
        click(host, "versus-host")
        new_code = until(host, lambda s: s["phase"] == "hosting")["addresses"][0]["code"]
        assert new_code != code and new_code.rsplit("-", 1)[0] == code.rsplit("-", 1)[0]
        click(join, "versus-target", code)
        click(join, "versus-join")
        failed(join, "invitation")
        refused = until(host, lambda s: s.get("refused", {}).get("reason") == "invitation")
        expect(refused["phase"], "hosting")
        click(join, "versus-target", new_code)
        click(join, "versus-join")
        until(host, lambda s: s["phase"] == "accepted")
        until(join, lambda s: s["phase"] == "accepted")
        unlock(host, True)
        write(sides["host"]["plan"], b'{"resumePages": true, "networkError": true}')
        click(host, "versus-start")
        changed = failed(host, "changed", 60)
        failed(join, "changed")
        expect(host.command("get-play")["result"], "versusChanged")
        resumed_after_failure = host.wait_command("get-card-import", lambda s: s.get("result") == "network", timeout=40)
        assert "import: reused " in Path(resumed_after_failure["log"]).read_text(encoding="utf-8")
        expect(host.command("cancel-card-import"), True)
        assert not sides["host"]["trace"].exists() and not sides["join"]["trace"].exists()
        for ui in (host, join):
            shown(ui, "document.getElementById('versus-alert-text').textContent === "
                      "'The match data changed before the start. Host or join again.'")
        shot("changed-before-start")
        unlock(host, False)
        windows = visible_windows(host.pid) + visible_windows(join.pid)
        assert not windows, windows

    return {"instances": {role: side["instance"] for role, side in sides.items()},
            "staleApprovalRefused": True, "invitationRotated": True, "handshakeTimedOut": True,
            "pausedFingerprint": fingerprint, "resumedAfterCanceledLobby": True, "resumedAfterMatch": True,
            "resumedAfterFailedPlay": resumed_after_failure["result"],
            "hostArguments": host_argv, "joinArguments": join_argv, "hostOver": host_over, "joinOver": join_over,
            "changed": changed, "pages": steps, "screenshots": shots}


def runtime_channel_after_update(work, exe, env, name, packager):
    """Update each game through Settings and read the channel status before and after the switch."""
    results = {}
    for key, version, repo in (("show23", "0.3.1-beta.3", GAME_REPO),
                               ("show20", "0.1.1", "ChronoRixun/show20-pc")):
        root = work / f"runtime-channel-{key}"
        instance = f"{name}-channel-{key}"
        data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
        shutil.copytree(CEF, data / "data/cef/release")
        shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
        draft = root / "draft"
        if key == "show23":
            old = "0.2.8"
            install = show23_028_install.write_install(root / "old", packager, old)
            stage_bundle(draft, version)
        else:
            old = "0.1.0"
            install = show20_fixture_install(root / "old")
            stage_bundle(install, old, key)
            stage_bundle(draft, version, key, card_importer=b"# Synthetic fixture\n")
        write(data / "user/properties.json", json.dumps({
            f"{key}-install": str(install), f"{key}-runtime-channel": "beta", "launcher-language": "en",
        }).encode())
        built = RUNTIME_SET["build"](draft, version, key, "1.5.0")
        source = SimpleNamespace(repo=repo, sets={version: built}, tampered={})
        game = {"game": key}
        with game_feed(source) as (port, _), session(instance, available_ports()[0], exe,
                                                    dict(env, LAUNCHER_FIXTURE_PORT=str(port))) as launcher:
            def shown(expression):
                launcher.wait_command("get-game-channel", lambda _: launcher.evaluate(
                    "(() => { const $ = id => document.getElementById(id); return !!(" + expression + "); })()"), game)

            launcher.wait_command(f"get-{key}", lambda state: state["ready"] and not state["checkingRuntime"])
            expect(launcher.command("check-game-channel", game), True)
            offered = launcher.wait_command("get-game-channel", lambda state: not state["busy"], game)
            expect((offered["phase"], offered["latest"]), ("available", version))
            expect(launcher.command("download-game-channel", {**game, "version": version}), True)
            pending = launcher.wait_command("get-game-channel", lambda state: not state["busy"], game)
            expect(pending["phase"], "ready")
            expect(pending["installed"], old)
            launcher.evaluate(f"document.dispatchEvent(new CustomEvent('game-runtime-ready', "
                              f"{{detail: {{game: '{key}'}}}}))")
            open_game_updates(launcher, key)
            launcher.evaluate("window.GameChannelView.refresh()")
            note = f"document.getElementById('game-channel-status-{key}').textContent"
            shown(f"{note}.includes('is downloaded')")
            waiting = launcher.evaluate(note)

            action = f"settings-update-runtime-{key}"
            shown(f"$('{action}') && !$('{action}').hidden && !$('{action}').disabled")
            launcher.evaluate(f"document.getElementById('{action}').click()")
            confirm = "document.querySelector('#message-box.visible .mb-buttons .btn-primary')"
            shown(confirm)
            launcher.evaluate(f"{confirm}.click()")
            status_command = "get-runtime-repair" if key == "show23" else f"get-{key}-runtime-repair"
            launcher.wait_command(status_command, lambda state: state["success"] and not state["busy"])
            active = launcher.command("get-game-channel", game)
            expect((active["installed"], active["phase"]), (version, "up-to-date"))
            shown(f"$('game-channel-version-{key}').textContent.includes({json.dumps(version)}) && "
                  f"!{note}.includes('is downloaded')")
            assert not visible_windows(launcher.pid)
            results[key] = {"waiting": waiting, "installed": version, "phase": active["phase"],
                            "status": launcher.evaluate(note)}
    return results


def show23_versions_source(work, exe, env, name, packager):
    """The Versions rows name where the active Show 23 runtime came from: an install set up by show23-pc
    0.2.8 says From the install folder; after Update engine and server activates a downloaded set (an
    assembled packages/show23-0.2.10 beside the launcher's own 0.2.9) Settings and the game page's versions
    panel say Downloaded update; Restore brings back the 0.2.8 wording."""
    instance = f"{name}-ver"
    data = exe.parent / f"{brand.ROOT}-test-{instance.lower()}"
    install = show23_028_install.write_install(work / "versions-show23", packager, "0.2.8")
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    stage_bundle(data, "0.2.9")                                # the launcher's own runtime
    assembled = data / "packages/show23-0.2.10"
    stage_bundle(assembled, "0.2.10")                          # a set the channel assembled, with its set.json
    write(assembled / "set.json", RUNTIME_SET["build"](assembled, "0.2.10", "show23", "1.0.0")["set.json"])
    write(data / "user/properties.json", (json.dumps({"show23-install": str(install)}, indent=2) + "\n").encode())
    names = ("emulator", "server", "profile")
    shots = {}

    def rows(launcher):
        return {
            "settings": launcher.evaluate("document.getElementById('game-channel-status-show23').textContent"),
            "hint": launcher.evaluate("document.getElementById('game-channel-status-show23').title"),
            "panel": launcher.evaluate("document.getElementById('scorebug-status').textContent"),
        }

    def showing(launcher, text):
        def matches(_):
            row = rows(launcher)
            return row["settings"] == text and row["panel"] == f"Ready · {text}"
        return matches

    def sources(launcher):
        return {row["part"]: row.get("source") for row in launcher.command("get-parts")["parts"] if row["part"] in names}

    def change(launcher, button, version):
        launcher.wait_command("get-show23", lambda _: launcher.evaluate(
            f"!document.getElementById('{button}').hidden && !document.getElementById('{button}').disabled"))
        launcher.evaluate(f"document.getElementById('{button}').click()")
        launcher.wait_command("get-show23", lambda _: launcher.evaluate(
            "document.getElementById('message-box').classList.contains('visible')"))
        launcher.evaluate("document.querySelector('#message-box .mb-buttons .btn-primary').click()")
        launcher.wait_command("get-show23", lambda _: (install / "manifests/runtime.txt").read_text().strip() == version)
        result = launcher.wait_command("get-runtime-repair", lambda state: not state["busy"], timeout=60)
        assert result["success"], result

    def shot(launcher, label, target="game-settings-updates", block="center"):
        path = work / f"versions-{label}.png"
        launcher.evaluate(f"document.getElementById('{target}').scrollIntoView({{block: '{block}'}})")
        launcher.screenshot(path)
        shots[label] = str(path)
        if SCREENSHOTS:
            SCREENSHOTS.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(path, SCREENSHOTS / path.name)

    with session(instance, available_ports()[0], exe, env) as launcher:
        game = launcher.wait_command("get-show23", lambda state: not state["checkingRuntime"] and
                                     state["runtimeUpdateVersion"] == "0.2.10")
        assert game["ready"], game
        open_game_updates(launcher, "show23")
        launcher.wait_command("get-parts", showing(launcher, "From the install folder"))
        before = {"sources": expect(sources(launcher), dict.fromkeys(names, "install")), "rows": rows(launcher)}
        shot(launcher, "install-folder")
        # The downloaded set waits for Update engine and server, which shows in the Show 23 group, not below.
        launcher.wait_command("get-show23", lambda _: launcher.evaluate(
            "!document.getElementById('settings-update-runtime-show23').hidden"))
        placement = json.loads(launcher.evaluate("""JSON.stringify({
            update: document.getElementById('settings-update-runtime-show23').closest('.game-group')?.dataset.gameGroup || '',
            label: document.getElementById('settings-update-runtime-show23').getAttribute('aria-labelledby'),
            shared: [...document.getElementById('check-parts').parentNode.querySelectorAll('button:not([hidden])')]
                .map(button => button.id)})"""))
        expect(placement, {"update": "show23", "label": "game-group-show23 settings-update-runtime-show23",
                           "shared": ["check-parts"]})
        shot(launcher, "update-ready", "game-settings-updates", "start")

        change(launcher, "settings-update-runtime-show23", "0.2.10")
        launcher.wait_command("get-parts", showing(launcher, "Downloaded update"))
        after = {"sources": expect(sources(launcher), dict.fromkeys(names, "channel")), "rows": rows(launcher)}
        expect(after["rows"]["hint"], "Downloaded by this launcher as an engine and server update.")
        versions = {row["part"]: row["version"] for row in launcher.command("get-parts")["parts"] if row["part"] in names}
        expect(versions, dict.fromkeys(names, "0.2.10"))
        launcher.wait_command("get-show23", lambda _: launcher.evaluate(
            "!document.getElementById('settings-rollback-runtime-show23').hidden"))
        shot(launcher, "downloaded-set", "game-settings-updates", "start")

        change(launcher, "settings-rollback-runtime-show23", "0.2.8")
        launcher.wait_command("get-parts", showing(launcher, "From the install folder"))
        restored = {"sources": expect(sources(launcher), dict.fromkeys(names, "install")), "rows": rows(launcher)}
        windows = visible_windows(launcher.pid)
        assert not windows, windows
    return {"instance": instance, "install": str(install), "before": before, "afterUpdate": after,
            "afterRestore": restored, "placement": placement, "screenshots": shots, "visibleOrForegroundWindows": windows}


def capture_fixtures(out, screenshots, capture_script, *, card_packager=None, multipart=None,
                     card_ready_only=False, cleanup=False, downloaded_zip_only=False, render_only=False,
                     mods_packager=None, confirmation_packager=None):
    work = out / f"capture-{uuid.uuid4().hex[:12]}"
    work.mkdir()
    screenshots.mkdir(parents=True, exist_ok=True)
    exe = work / brand.ENTRY
    shutil.copyfile(RELEASE / exe.name, exe)
    env = fixture_environment()
    env["LAUNCHER_FIXTURE_MULTI_PROCESS"] = "1"
    user32 = ctypes.WinDLL("user32", use_last_error=True)
    user32.GetForegroundWindow.restype = wintypes.HWND
    user32.SetWindowPos.argtypes = (wintypes.HWND, wintypes.HWND, ctypes.c_int, ctypes.c_int,
                                    ctypes.c_int, ctypes.c_int, wintypes.UINT)
    user32.MonitorFromWindow.argtypes = (wintypes.HWND, wintypes.DWORD)
    user32.MonitorFromWindow.restype = wintypes.HANDLE
    user32.GetWindowLongW.argtypes = (wintypes.HWND, ctypes.c_int)
    user32.SetWindowLongW.argtypes = (wintypes.HWND, ctypes.c_int, wintypes.LONG)
    user32.GetDpiForWindow.argtypes = (wintypes.HWND,)
    user32.GetDpiForWindow.restype = wintypes.UINT
    user32.SetThreadDpiAwarenessContext.argtypes = (ctypes.c_void_p,)
    user32.SetThreadDpiAwarenessContext.restype = ctypes.c_void_p

    class MonitorInfo(ctypes.Structure):
        _fields_ = [("size", wintypes.DWORD), ("display", wintypes.RECT), ("work", wintypes.RECT), ("flags", wintypes.DWORD)]

    user32.GetMonitorInfoW.argtypes = (wintypes.HANDLE, ctypes.POINTER(MonitorInfo))
    failures = []

    def capture(launcher, label, size=None):
        if render_only and not label.startswith("show26-render-"):
            return
        if downloaded_zip_only and label not in ("download-progress", "downloaded-file-mismatch", "settings-available"):
            return
        if cleanup and label not in ("show26-multipart-pending", "show26-multipart-confirmed",
                                     "show26-cleanup-confirmation"):
            return
        if card_ready_only and label != "show26-carried-cards":
            return
        if card_packager and label in ("unsupported", "ready"):
            return
        windows = visible_windows(launcher.pid)
        assert len(windows) == 1, windows
        window, = windows
        assert user32.GetForegroundWindow() != window, "The capture window must stay in the background."
        if size:
            dpi_context = user32.SetThreadDpiAwarenessContext(ctypes.c_void_p(-4))
            try:
                if size == "maximized":
                    info = MonitorInfo(size=ctypes.sizeof(MonitorInfo))
                    assert user32.GetMonitorInfoW(user32.MonitorFromWindow(window, 2), ctypes.byref(info))
                    size = (info.work.right - info.work.left, info.work.bottom - info.work.top)
                    style = user32.GetWindowLongW(window, -16)
                    user32.SetWindowLongW(window, -16, style | 0x01000000)
                width, height = size
                if size == (960, 600):
                    scale = user32.GetDpiForWindow(window) / 96
                    width, height = round(width * scale), round(height * scale)
                # Resize only this fixture window; it stays off the virtual desktop and never activates.
                assert user32.SetWindowPos(window, 1, 0, 0, width, height, 0x0002 | 0x0010)
            finally:
                if dpi_context:
                    user32.SetThreadDpiAwarenessContext(dpi_context)
            section = '[data-game-group="show23"]' if label.endswith("-minimum") else '#game-settings-updates'
            launcher.evaluate(f"document.querySelector({json.dumps(section)}).scrollIntoView()")
        launcher.evaluate("new Promise(resolve => setTimeout(resolve, 120))")
        result = subprocess.run([sys.executable, capture_script, "capture", screenshots / f"{label}.png",
                                 "--process", exe.name, "--pid", str(launcher.pid), "--method", "window"],
                                check=False, capture_output=True, text=True, timeout=25,
                                creationflags=subprocess.CREATE_NO_WINDOW)
        print(result.stdout, end="")
        if result.returncode or "WARNING:" in result.stdout or "NOT CAPTURED" in result.stdout:
            failures.append(label)
        assert user32.GetForegroundWindow() != window, "The capture window became foreground."

    report = Report(work)
    if confirmation_packager:
        report.check("show20-card-confirmation", lambda: show20_card_import(work, exe, env, work.name, capture=capture))
        report.check("show23-card-confirmation", lambda: show23_card_pictures(
            work, exe, env, work.name, confirmation_packager, capture=capture, confirmation_only=True))
    elif mods_packager:
        report.check("show24-mods-capture", lambda: show24_tile(work, exe, env, work.name, mods_packager, capture=capture))
    elif render_only:
        report.check("show26-render-update-capture", lambda: show26_render_update(work, exe, env, work.name, capture=capture))
    elif multipart:
        report.check("show26-multipart-capture", lambda: show26_multipart(
            work, exe, env, work.name, multipart, runnable=True, capture=capture,
            legacy="0.1.6-beta" if cleanup else None, cleanup_fixture=cleanup))
    elif card_ready_only:
        report.check("show26-card-ready-capture", lambda: show26_card_import(work, exe, env, work.name, capture=capture))
    elif card_packager:
        report.check("show23-card-capture", lambda: show23_card_pictures(
            work, exe, env, work.name, card_packager, capture=capture))
        report.check("show24-card-capture", lambda: show24_card_import(work, exe, env, work.name, capture=capture))
        report.check("show26-card-capture", lambda: show26_card_import(work, exe, env, work.name, capture=capture))
    else:
        report.check("show26-capture", lambda: show26_tile(work, exe, env, work.name, capture=capture,
                                                          capture_imports_only=downloaded_zip_only))
    status = report.finish()
    if failures:
        print("Could not capture:", ", ".join(failures))
    return int(status or bool(failures))


def support_diagnostics(work, exe, env, name):
    """Exercise Support against synthetic records and failed input checks."""
    instance = name + "-support"
    data = exe.parent / f"{brand.ROOT}-test-{instance}"
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    private = "Fixture Private Player ü"
    base, stock, edition = (work / private / folder for folder in ("base", "stock", "edition"))
    others = {f"show{year}": work / private / str(year) for year in range(20, 24)}
    write(data / "user/properties.json", json.dumps({
        **{key + "-install": str(path) for key, path in others.items()},
        "show24-install": str(stock), "show24intl-install": str(edition), "show23-player-name": private,
        "launcher-update-channel": "beta", "show24-runtime-channel": "stable", "show26-runtime-channel": "stable",
    }).encode())
    stage_bundle(stock, "0.8.1-beta.2", "show24")
    stage_bundle(edition, "0.7.2", "show24intl")
    payload = b"Synthetic stand-in executable"
    write(base / "eboot.bin", payload)
    record = json.loads(show23_028_install.encode_game(base, payload))
    record["title_id"] = "CUSA43942"
    write(stock / "data/games/CUSA43942/game.json", json.dumps(record).encode())
    write(stock / "manifests/game-ready.txt", b"CUSA43942\n")
    server = stock / "manifests/0.8.1-beta.2/server.json"
    write(server, json.dumps({**json.loads(server.read_bytes()), "version": str(base)}).encode())
    profile = edition / "manifests/0.7.2/profile.json"
    write(profile, json.dumps({**json.loads(profile.read_bytes()), "version": "0.7.1"}).encode())
    shutil.rmtree(stock / "runtime/0.8.1-beta.2/tools/profile")
    write(stock / "data/profiles/default/server/pvp-events.json", private.encode())
    write(edition / "manifests/game-ready.txt", private.encode())
    write(edition / "data/edition-pack/edition-status.txt", f"fixture build refused: {private}\n".encode())

    root = data / "data/games/show26"
    journal = root / "launcher-selection.json"
    legacy = data / "user/show26.json"
    previous_package = work / private / "legacy-package"
    legacy_version, current, trial, unused = "0.6.3", "0.6.4", "0.6.5-beta.2", "9.9.9"
    run_id = "1234abcdef567890"
    write(previous_package / "out" / f"launcher-{run_id}" / "preview26.json", json.dumps({"inputs": {
        "title": "PPSA30630", "version": "01.018.000", "h2h": False, "dump": str(base),
    }}).encode())
    legacy_record = {"run": run_id, "version": legacy_version, "dump": str(base),
                     "runtime": str(previous_package), "fingerprint": "c" * 64}
    packages = data / "packages/show26-sets"
    selected_packages = [(previous_package, legacy_version)]
    selected_packages.extend((packages / version, version) for version in (current, trial, unused))
    for folder, version in selected_packages:
        write(folder / "show26-package.json", json.dumps({"format": 1, "version": version}).encode())
    write(root / "run/preview26.json", b"{}")

    with session(instance, available_ports()[0], exe, env, flags=("-offline",)) as launcher:
        tiles = launcher.wait_command("get-games", lambda _: launcher.evaluate("!!document.getElementById('show23')"))
        # The report covers our own games.
        titles = [tile["displayName"] for tile in tiles if tile["key"] not in (*OUTSIDE_TILES, "fixture")]
        expect(titles, ["MLB The Show " + suffix for suffix in
                        ("20", "21", "22", "23", "24", "24 International Classic", "26")])

        def report():
            result = launcher.command("get-support-diagnostics")
            text = result["text"]
            expect([section["title"] for section in result["sections"][1:]], titles)
            expect([section.splitlines()[0] for section in text.strip().split("\n\n")[1:]], titles)
            serialized = json.dumps(result, ensure_ascii=False)
            assert all(value not in serialized for value in (private, unused, run_id, "a" * 64, "c" * 64)), result
            return text

        watched = (stock, edition, root, data / "packages")
        before = [tree_digest(path) for path in watched]
        initial = report()
        expect([tree_digest(path) for path in watched], before)
        unconfigured = [
            "Setup: not set up", "Game channel: follows launcher (beta)", "Window size: 1080p",
            "Game engine: not installed", "Local server: not installed", "Profile: not installed",
        ]
        for title in titles[:4]:
            expect(diagnostic_section(initial, title), unconfigured)
        # Runtime files may still exist after a setup record disappears. Use distinct
        # versions to catch accidentally reading the Show 23 runtime for another game.
        for index, (key, path) in enumerate(others.items()):
            version = f"0.5.{index}"
            stage_bundle(path, version, key)
            expect(diagnostic_section(report(), titles[index]), unconfigured[:3] + [
                f"Game engine: {version}", f"Local server: {version}", f"Profile: {version}"])
        expect(diagnostic_section(initial, "MLB The Show 24"), [
            "Setup: set up", "Game channel: stable", "Window size: 1080p", "Game engine: 0.8.1-beta.2",
            "Local server: not installed",
            "Profile: not installed", f"Show 24 pvp-events.json: present ({len(private.encode())} bytes)",
            "Show 24 pvp-battle-royale.json: absent",
        ])
        expect(diagnostic_section(initial, "MLB The Show 24 International Classic"), [
            "Setup: missing or invalid", "Game channel: follows launcher (beta)", "Window size: 1080p",
            "Game engine: 0.7.2", "Local server: 0.7.2", "Profile: 0.7.1", "International Classic pack: build refused",
            "International Classic originals: not needed",
        ])

        def package(setup, version):
            expect(diagnostic_section(report(), "MLB The Show 26"),
                   [f"Setup: {setup}", "Game channel: stable", f"Selected package: {version}"])

        package("not set up", "not installed")
        missing = work / private / "missing"
        launcher.command("setup-show23", {"kind": "folder", "base": str(missing), "install": str(others["show23"])})
        launcher.wait_command("get-setup-inputs", lambda result: not result["busy"])
        launcher.command("setup-show26", {"dump": str(missing)})
        launcher.wait_command("get-show26-setup", lambda result: not result["busy"])
        launcher_logs = data / "data/logs"
        write(launcher_logs / "show-pc.previous.log",
              f"launcher: cannot write to the data folder {missing}\nlauncher: exiting (code 0)\n".encode())
        for game, finding, game_log in (
            ("show23", "base.kind", others["show23"] / "data/logs/engine-20261210-180531-1-1.log"),
            ("show26", "show26.dump.folder", root / "run/logs/fixture-run/game.log"),
        ):
            for with_game_log in (False, True):
                if with_game_log:
                    write(game_log, b"synthetic log\n")
                plan = launcher.command("save-support-logs", {"game": game, "plan": True})
                assert plan["success"], plan
                names = [item["name"] for item in plan["files"]]
                assert "logs/show-pc.log" in names and "logs/show-pc.previous.log" in names, names
                saved = launcher.command("save-support-logs", {"game": game})
                assert saved["success"], saved
                with ZipFile(saved["path"]) as archive:
                    expect(archive.namelist(), ["README.txt", *names])
                    readme = archive.read("README.txt").decode()
                    assert finding in readme and '"reason":"missing"' in readme, readme
                    assert ("No game logs yet: setup is not finished." in readme) != with_game_log, readme
                    assert private not in readme, readme
                    current_log = archive.read("logs/show-pc.log").decode()
                    assert finding in current_log and private not in current_log, current_log
                    previous_log = archive.read("logs/show-pc.previous.log").decode()
                    assert "launcher: exiting (code 0)" in previous_log and private not in previous_log, previous_log
            game_log.unlink()
        write(legacy, json.dumps(legacy_record).encode())
        package("set up", legacy_version + " (installed)")
        write(legacy, json.dumps({**legacy_record, "version": str(base)}).encode())
        package("missing or invalid", "not installed")
        write(legacy, json.dumps(legacy_record).encode())

        def slot(version):
            return {"version": version, "fingerprint": "a" * 64, "input_key": "b" * 64}

        state = {"schema": 1, "dump": str(base), "current": slot(current), "previous": None,
                 "trial": slot(trial), "previous_legacy": False}
        write(journal, json.dumps(state).encode())
        package("set up", trial + " (pending trial)")
        launcher.evaluate("""(() => {
            const native = window.executeCommand;
            window.executeCommand = (command, data) => {
                if (command !== 'copy-to-clipboard') return native(command, data);
                window.copiedDiagnostics = data.text;
                return Promise.resolve({success: true});
            };
        })()""")
        copies = {}
        for language, label in (("en", f"Selected package: {trial} (pending trial)"),
                                ("es", f"Paquete seleccionado: {trial} (prueba pendiente)"),
                                ("fr", f"Paquet sélectionné: {trial} (essai en attente)"),
                                ("ru", f"Выбранный пакет: {trial} (ожидает пробного запуска)")):
            button = "refresh-diagnostics" if copies else "support"
            launcher.evaluate(f"window.LauncherI18n.setLanguage('{language}'); "
                              f"document.getElementById('{button}').click()")
            launcher.wait_command("get-support-diagnostics", lambda _: launcher.evaluate(
                f"document.getElementById('diagnostics').textContent.includes({json.dumps(label)})"))
            copied = launcher.evaluate("""(() => {
                window.copiedDiagnostics = null;
                document.getElementById('copy-diagnostics').click();
                const lines = [...document.getElementById('diagnostics').children].map(row => row.textContent.trim());
                return { lines, text: window.copiedDiagnostics };
            })()""")
            expect(copied["text"], "\n".join(copied["lines"]) + "\n")
            expect([line for line in copied["lines"] if line in titles], titles)
            assert label in copied["lines"], copied["lines"]
            assert private not in copied["text"] and "support.report." not in copied["text"]
            copies[language] = copied["text"]
        (packages / trial / "show26-package.json").unlink()
        package("set up", trial + " (pending trial, package manifest missing or invalid)")
        write(journal, json.dumps({**state, "trial": None}).encode())
        package("set up", current + " (installed)")
        (root / "run/preview26.json").unlink()
        package("missing or invalid", current + " (installed)")
        (packages / current / "show26-package.json").unlink()
        package("missing or invalid", current + " (package manifest missing or invalid)")
        write(journal, json.dumps({**state, "trial": slot(str(base))}).encode())
        package("missing or invalid", "not installed")
        assert not visible_windows(launcher.pid)

    with session(instance, available_ports()[0], exe, env, flags=("-offline",)) as launcher:
        saved = launcher.command("save-support-logs", {"game": "show23"})
        assert saved["success"], saved
        with ZipFile(saved["path"]) as archive:
            readme = archive.read("README.txt").decode()
            previous_log = archive.read("logs/show-pc.previous.log").decode()
        assert "Last setup checks this session" not in readme, readme
        assert "setup check show23:" in previous_log and "base.kind" in previous_log, previous_log
        assert "setup check show26:" in previous_log and private not in previous_log, previous_log
        assert not visible_windows(launcher.pid)
    return {"games": titles, "readOnly": True, "show26States": 9, "copies": copies, "supportLogs": "saved before and after restart"}


def play_window_cases(launcher, game, args, control, trace, cases):
    """Observe real HWNDs from this process while a fixture engine waits at each boundary."""
    user32 = ctypes.WinDLL("user32")
    user32.IsIconic.argtypes = (wintypes.HWND,)
    user32.GetWindowLongW.argtypes = (wintypes.HWND, ctypes.c_int)
    user32.GetForegroundWindow.restype = wintypes.HWND
    user32.GetWindowThreadProcessId.argtypes = (wintypes.HWND, ctypes.POINTER(wintypes.DWORD))
    user32.ShowWindowAsync.argtypes = (wintypes.HWND, ctypes.c_int)

    def wait_for(predicate, message):
        deadline = time.monotonic() + scaled(15)
        while not predicate():
            assert time.monotonic() < deadline, message
            time.sleep(0.02)

    def no_activate(window, owner):
        assert user32.GetWindowLongW(window, -20) & 0x08000000, f"{owner}: expected WS_EX_NOACTIVATE"
        assert user32.GetForegroundWindow() != window, f"{owner}: foreground during window discovery"

    root, = visible_windows(launcher.pid)
    no_activate(root, "launcher root")
    show = control / "show"
    finish = control / "exit"
    results = {}
    for case, enabled, open_window, restore in cases:
        for path in (trace, show, finish):
            path.unlink(missing_ok=True)
        expect(launcher.command("save-setting", {"key": "minimizeOnPlay", "value": str(enabled).lower()}), True)
        expect(launcher.command("get-settings")["minimizeOnPlay"], enabled)
        expect(bool(user32.IsIconic(root)), False)
        pid = None
        iconic_changes = [False]
        foreground_events = []
        phase = "before stand-in show"
        done = threading.Event()

        def observe():
            last = None
            while not done.is_set():
                iconic = bool(user32.IsIconic(root))
                if iconic != iconic_changes[-1]:
                    iconic_changes.append(iconic)
                foreground = user32.GetForegroundWindow()
                owner = "launcher root" if foreground == root else None
                if foreground and not owner and pid:
                    foreground_pid = wintypes.DWORD()
                    user32.GetWindowThreadProcessId(foreground, ctypes.byref(foreground_pid))
                    if foreground_pid.value == pid:
                        owner = "stand-in"
                event = {"owner": owner, "phase": phase, "launcherIconic": iconic} if owner else None
                if event and event != last:
                    foreground_events.append(event)
                last = event
                done.wait(0.01)

        observer = threading.Thread(target=observe)
        observer.start()
        try:
            expect(launcher.command(f"play-{game}", args), True)
            wait_for(trace.is_file, f"{case}: stand-in did not start")
            pid = json.loads(trace.read_bytes())["pid"]
            # Hold before opening a window for several launcher timer ticks.
            time.sleep(0.4)
            expect(visible_windows(pid), [])
            expect(bool(user32.IsIconic(root)), False)
            if open_window:
                phase = "stand-in show"
                show.touch()
                wait_for(lambda: visible_windows(pid), f"{case}: stand-in did not open its window")
                engine, = visible_windows(pid)
                no_activate(engine, "stand-in")
                if enabled:
                    phase = "launcher minimize"
                    wait_for(lambda: user32.IsIconic(root), f"{case}: launcher did not minimize")
                phase = "stand-in running"
                time.sleep(0.4)
                expect(bool(user32.IsIconic(root)), enabled)
                if restore:
                    phase = "manual launcher restore"
                    # A player's restore, without activating the off-screen launcher.
                    assert user32.ShowWindowAsync(root, 4)  # SW_SHOWNOACTIVATE
                    wait_for(lambda: not user32.IsIconic(root), f"{case}: manual restore failed")
                    time.sleep(0.4)
                expect(bool(user32.IsIconic(root)), enabled and not restore)
            phase = "stand-in exit and launcher restore" if enabled and open_window and not restore else "stand-in exit"
            finish.touch()
            launcher.wait_command(f"get-{game}-play", lambda state: state["phase"] == "idle")
            wait_for(lambda: not user32.IsIconic(root), f"{case}: launcher did not restore on exit")
            expect(visible_windows(pid), [])
            assert not running(pid), f"{case}: stand-in was still running"
            time.sleep(0.3)
        finally:
            finish.touch()
            done.set()
            observer.join()
        expect(iconic_changes, [False, True, False] if enabled and open_window else [False])
        assert not foreground_events, f"{case}: a fixture window took focus: {foreground_events}"
        results[case] = {"iconicChanges": iconic_changes, "standInWindow": open_window,
                         "foregroundEvents": foreground_events}
    return results


def minimize_on_play(work, exe, env, name, *, show26=False):
    instance = name + ("-min26" if show26 else "-min")
    data = exe.parent / f"{brand.ROOT}-test-{instance}"
    scratch = work / instance
    scratch.mkdir()
    trace = scratch / "engine.json"
    env = dict(env, LAUNCHER_FIXTURE_ENGINE_OUTPUT=str(trace), LAUNCHER_FIXTURE_ENGINE_WINDOW=str(scratch))
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    port, first, second = available_ports()
    flags = ("-fixture-capture-window",)
    automatic = ("automatic", True, True, False)
    if not show26:
        stage_bundle(data / "fixture-bundle")
        env["LAUNCHER_FIXTURE_SERVER_PORTS"] = f"{first},{second}"
        with session(instance, port, exe, env, flags=flags) as launcher:
            expect(launcher.command("setup-fixture", {"kind": "folder", "install": str(data / "fixture-install")})["busy"], True)
            launcher.wait_command("get-fixture-setup", lambda state: not state["busy"])
            launcher.wait_command("get-fixture", lambda state: state["ready"] and not state["checkingRuntime"])
            return play_window_cases(launcher, "fixture", {"playerName": "Fixture_Player"}, scratch, trace,
                                     [("off", False, True, False), automatic, ("manual", True, True, True),
                                      ("exit-before-window", True, False, False)])

    version, game = "0.1.9", {"game": "show26"}
    dump = scratch / "app0"
    write(dump / "eboot.bin", b"synthetic executable")
    write(dump / "sce_sys/param.json", b'{"titleId":"PPSA30630","contentVersion":"01.018.000"}')
    control = scratch / "play-mode.txt"
    control.write_text("fixture-window")
    env.update(LAUNCHER_FIXTURE_SHOW26_PLAY=str(control),
               LAUNCHER_FIXTURE_SHOW26_WINDOW_ENGINE=str(RELEASE / "dummy-engine.exe"))
    fixture, _ = show26_part_feed(version, b"synthetic engine", runnable=True)
    with game_feed(fixture, tag_prefix="") as (feed, _), session(instance, port, exe, dict(
            env, LAUNCHER_FIXTURE_PORT=str(feed)), flags=flags) as launcher:
        expect(launcher.command("save-setting", {"key": "playerName", "value": "Fixture_Player"}), True)
        expect(launcher.command("check-game-channel", game), True)
        launcher.wait_command("get-game-channel", lambda state: state["phase"] == "available", game, 60)
        expect(launcher.command("download-game-channel", {**game, "version": version}), True)
        launcher.wait_command("get-game-channel", lambda state: state["phase"] == "ready", game, 60)
        expect(launcher.command("setup-show26", {"dump": str(dump), "packageVersion": version})["busy"], True)
        setup = launcher.wait_command("get-show26-setup", lambda state: not state["busy"], timeout=120)
        assert setup["succeeded"], setup
        launcher.wait_command("get-show26", lambda state: state.get("ready"))
        return play_window_cases(launcher, "show26", {"mode": "offline"}, scratch, trace, [automatic])


def run(out, packager, multipart=None, multipart_only=False, downloads_only=False, mods_only=False, cards_only=False,
        show20_staged_sets=None, show26_release=None, keep_run=False, test_kit_only=False, support_diagnostics_only=False,
        checks=()):
    work = out / f"run-{uuid.uuid4().hex[:12]}"
    work.mkdir()
    name = work.name
    report = Report(work, checks)
    top = work / "launcher"
    top.mkdir()
    exe = top / brand.ENTRY
    window_checks = {"minimize-on-play", "minimize-on-play-show26"}
    one_group = multipart_only or downloads_only or mods_only or cards_only or test_kit_only or support_diagnostics_only
    if (not checks and not one_group) or report.checks & window_checks:
        shutil.copyfile(RELEASE / exe.name, exe)
        env = dict(fixture_environment(), LAUNCHER_FIXTURE_MULTI_PROCESS="1")
        report.check("minimize-on-play", lambda: minimize_on_play(work, exe, env, name))
        report.check("minimize-on-play-show26", lambda: minimize_on_play(work, exe, env, name, show26=True))
        if checks and report.checks <= window_checks:
            return finish_run(report, work, keep_run)
    if one_group:
        shutil.copyfile(RELEASE / exe.name, exe)
        env = fixture_environment()
        env["LAUNCHER_FIXTURE_MULTI_PROCESS"] = "1"
        if support_diagnostics_only:
            report.check("support-diagnostics", lambda: support_diagnostics(work, exe, env, name))
        elif test_kit_only:
            report.check("signed-test-kit", lambda: signed_test_kit(work, exe, env, name, packager))
        elif cards_only:
            report.check("show20-card-import", lambda: show20_card_import(work, exe, env, name))
            report.check("show20-ratings-queue", lambda: show20_ratings_queue(work, exe, env, name))
            report.check("show23-card-pictures", lambda: show23_card_pictures(work, exe, env, name, packager))
            report.check("show24-card-import", lambda: show24_card_import(work, exe, env, name))
            report.check("show26-card-import", lambda: show26_card_import(work, exe, env, name))
            if show20_staged_sets:
                report.check("show20-staged-card-set", lambda: show20_card_import(
                    work / "staged", exe, env, name + "-real", staged_sets=show20_staged_sets))
        elif mods_only:
            report.check("show23-mod-overlay", lambda: show23_mod_overlay(work, exe, env, name, packager))
            report.check("mod-zip-import", lambda: mod_zip_import(work, exe, env, name, packager))
            report.check("show24-tile", lambda: show24_tile(work, exe, env, name, packager))
            report.check("show24intl-mods", lambda: show24intl_pilot(work, exe, env, name, with_mods=True))
            report.check("show24intl-pilot", lambda: show24intl_pilot(work, exe, env, name))
            report.check("show24intl-originals", lambda: show24intl_originals(work, exe, env, name))
            report.check("show23-online", lambda: show23_online(work, exe, env, name, packager))
            show24_online_checks(report, work, exe, env, name)
            report.check("show24-card-import", lambda: show24_card_import(work, exe, env, name))
            report.check("show24-face-import", lambda: show24_face_import(work, exe, env, name))
            report.check("show26-mods", lambda: show26_mods(work, exe, env, name))
            report.check("user-folder-entry", lambda: user_folder_entry(work, exe, env, name))
            report.check("friend-match", lambda: friend_match(work, exe, env, name, packager))
        elif downloads_only:
            release_download_checks(report, work, exe, env, name)
        else:
            show26_multipart_checks(report, work, exe, env, name, multipart)
        return finish_run(report, work, keep_run)
    data = top / f"{brand.ROOT}-test-{name.lower()}"
    install = data / "fixture-install"
    engine_log = work / "engine.json"
    temp = work / "temp"
    temp.mkdir()
    for attempt in range(20):  # Windows can hold the program for a moment after an instance has ended.
        try:
            shutil.copyfile(RELEASE / exe.name, exe)
            break
        except PermissionError:
            if attempt == 19:
                raise
            time.sleep(.5)
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    stage_bundle(data / "fixture-bundle")
    port, first, second = available_ports()
    env = fixture_environment()
    # Separate browser processes: in a single one a Play started from the page can end the launcher.
    env.update(TEMP=str(temp), TMP=str(temp), LAUNCHER_FIXTURE_ENGINE_OUTPUT=str(engine_log), LAUNCHER_FIXTURE_MULTI_PROCESS="1",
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

    def offline_dry_run(year):
        # A test instance lists even hidden tiles. Exercise the default gate without one.
        folder = work / f"Uncreated Show {year} install"
        plan = dry_run(f"show{year}", folder, test=False)
        title = {21: "CUSA25016", 22: "CUSA29733"}[year]
        assert title in Path(plan["arguments"][0]).parts, plan
        assert not folder.exists()
        return plan

    for year in (21, 22):
        report.check(f"show{year}-dry-run", lambda year=year: offline_dry_run(year))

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
    report.check("preload-stable", lambda: preload_stable_mode(work, exe, env, name))
    try:
        with session(name, port, exe, env) as launcher:
            def isolation():
                # The page fills the sidebar after its first commands answer; a slow runner can be asked first.
                label = "document.querySelector('#fixture .nav-label')?.textContent ?? null"
                launcher.wait_command("get-fixture", lambda _: launcher.evaluate(label) is not None)
                expect(launcher.evaluate(label), "Fixture")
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
                expect(launcher.command("play-fixture", {"playerName": "Fixture_Player"}), True)
                phase = launcher.wait_command("get-fixture-play", lambda state: state["phase"] in ("playing", "idle"))
                assert phase["phase"] == "playing", phase
                launcher.wait_command("get-fixture-play", lambda state: engine_log.exists())
                trace = json.loads(engine_log.read_bytes())
                assert Path(trace["argv"][0]).name == "bb-probe.exe", trace
                assert trace["argv"][2] == "--content-profile" and trace["environment"]["BB_USER_NAME"] == "Fixture_Player", trace
                assert "TEST00000" in trace["argv"][1], trace
                assert not visible_windows(trace["pid"])
                return {"state": phase, "trace": trace}

            def busy():
                setup_state = launcher.command("setup-fixture", {"kind": "folder"})
                assert setup_state["stages"]["check"]["findings"][0]["id"] == "check.busy", setup_state
                return {"setup": setup_state, "play": expect(launcher.command("play-fixture"), "busyPlay"),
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
                expect(mods, {"installed": False, "running": False, "mods": [],
                              "rosterSaves": {"installed": False, "running": False, "saves": []}})
                expect(launcher.command("browse-file"), None)
                expect(launcher.command("browse-folder"), None)
                expect(launcher.command("copy-to-clipboard", {"text": "Fixture diagnostics"}), {"success": False})
                expect(launcher.command("check-parts"), False)
                expect(launcher.command("start-launcher-update"), False)
                expect(launcher.command("save-setting", {"key": "playerName", "value": "Fixture_Player"}), True)
                settings = launcher.command("get-settings")
                expect(settings["playerName"], "Fixture_Player")
                return {"cards": cards, "mods": mods, "settings": settings}

            def support_logs():
                # Save logs for support: only this game's .log files, redacted, in one small ZIP.
                logs = install / "data" / "logs"
                logs.mkdir(parents=True, exist_ok=True)
                profile = os.environ.get("USERPROFILE", "")
                computer = os.environ.get("COMPUTERNAME", "")
                body = (f"engine log\nprofile {profile}\\Games\\Sample\n"
                        f"player {os.environ.get('USERNAME', '')} on {computer}\n").encode("utf-8")
                write(logs / "engine-20261210-180531-12345-1.log", body)
                write(logs / "server-console-20261210-180531-12345-1.log", b"server\n")
                write(logs / "secret.json", b"{}\n")
                write(logs / "nested/engine-20261210-180531-12346-1.log", b"nested\n")
                answer = launcher.command("save-support-logs", {"game": "fixture"})
                assert answer["success"], answer
                path = Path(answer["path"])
                assert path.is_file(), answer
                with ZipFile(path) as archive:
                    names = archive.namelist()
                    assert names[0] == "README.txt", names
                    assert "logs/engine-20261210-180531-12345-1.log" in names, names
                    assert not any("secret.json" in name or "nested/" in name for name in names), names
                    readme = archive.read("README.txt").decode("utf-8")
                    log_text = archive.read("logs/engine-20261210-180531-12345-1.log").decode("utf-8")
                for text in (readme, log_text):
                    if profile:
                        assert profile.lower() not in text.lower(), text
                    if computer:
                        assert computer.lower() not in text.lower(), text
                assert "%USERPROFILE%" in log_text, log_text
                assert "Saved (UTC):" in readme and "Launcher:" in readme and "Game: Fixture" in readme, readme
                assert path.stat().st_size <= 9000000, answer
                return {"path": str(path), "files": names, "readme": readme.splitlines()[:6]}

            def support_logs_show26():
                # Show 26: the game's own run logs under <show26 root>/run/logs join the ZIP beside the
                # launcher's Show 26 log.
                root = data / "data" / "games" / "show26"
                dump = work / "Show 26 support app0"
                write(dump / "eboot.bin", b"fixture app0\n")
                run_id = "20261212-170237-online-h3sdxvw4"
                profile = os.environ.get("USERPROFILE", "")
                write(root / "run" / "logs" / run_id / "a-game.log",
                      ("game run\nprofile " + profile + "\\Games\\app0\n").encode("utf-8"))
                write(data / "logs" / "show26" / "20261212-170238-online-launcher.log", b"launcher step\n")
                write(root / "launcher-selection.json", json.dumps({
                    "schema": 1, "dump": str(dump),
                    "current": {"version": "0.1.9", "fingerprint": "a" * 64, "input_key": "b" * 64},
                    "previous": None, "trial": None, "previous_legacy": False,
                }).encode("utf-8"))
                answer = launcher.command("save-support-logs", {"game": "show26"})
                assert answer["success"], answer
                with ZipFile(Path(answer["path"])) as archive:
                    names = archive.namelist()
                    assert f"logs/run/{run_id}/a-game.log" in names, names
                    readme = archive.read("README.txt").decode("utf-8")
                assert f"Game run logs: {run_id}" in readme, readme
                assert "Selected package: 0.1.9 (package manifest missing or invalid)" in diagnostic_section(
                    readme.split("Launcher report\n---------------\n", 1)[1], "MLB The Show 26"), readme
                if profile:
                    assert profile.lower() not in readme.lower(), readme
                return {"path": answer["path"], "files": names, "readme": readme.splitlines()[:8]}

            def support_logs_choose():
                # "Choose what to include": plan first (nothing written), then save the runs and the
                # settings allowlist. Saves, certificates and properties.json never join the ZIP.
                logs = install / "data" / "logs"
                profile = os.environ.get("USERPROFILE", "")
                runs = ("20991210-090000-22344-1", "20991211-090000-22345-1", "20991212-090000-22346-1")
                for suffix in runs:
                    write(logs / f"engine-{suffix}.log", b"engine run\n")
                    write(logs / f"server-console-{suffix}.log", b"server run\n")
                engine = install / "data" / "profiles" / "default" / "engine"
                write(engine / "bbport.ini",
                      ("[engine]\nserver 198.51.100.7:9000\nloopback 127.0.0.1\n"
                       f"profile {profile}\\Games\\Sample\n").encode("utf-8"))
                write(engine / "input.ini", b"pad\n")
                write(install / "data" / "profiles" / "default" / "_sd" / "save.dat", b"save\n")
                write(install / "data" / "profiles" / "default" / "server" / "ca.pem",
                      b"-----BEGIN CERTIFICATE-----\n")
                write(install / "data" / "user" / "properties.json", b'{"secret": true}\n')
                plan = launcher.command("save-support-logs",
                                        {"game": "fixture", "settings": True, "plan": True})
                assert plan["success"] and plan["plan"], plan
                names = [item["name"] for item in plan["files"]]
                assert "settings/bbport.ini" in names and "settings/input.ini" in names, names
                assert not any("save.dat" in name or ".pem" in name or "properties.json" in name
                               for name in names), names
                assert sum(item["bytes"] for item in plan["files"]) == plan["totalBytes"], plan
                answer = launcher.command("save-support-logs",
                                          {"game": "fixture", "settings": True})
                assert answer["success"], answer
                with ZipFile(Path(answer["path"])) as archive:
                    saved = archive.namelist()
                    assert sorted(saved[1:]) == sorted(names), (saved, names)
                    ini = archive.read("settings/bbport.ini").decode("utf-8")
                    readme = archive.read("README.txt").decode("utf-8")
                assert "server x.x.x.x:9000" in ini and "loopback 127.0.0.1" in ini, ini
                assert "Settings files: included" in readme, readme
                assert not any("save.dat" in name or ".pem" in name or "properties.json" in name
                               for name in saved), saved
                assert {f"logs/{part}-{suffix}.log" for suffix in runs for part in ("engine", "server-console")} <= set(saved), saved
                if profile:
                    assert profile.lower() not in ini.lower(), ini
                return {"plan": plan["files"], "saved": saved, "readme": readme.splitlines()[:10]}

            for feature, check in (
                ("test-instance-and-page", isolation), ("fixture-setup", setup), ("fixture-dry-run", fixture_dry_run),
                ("fixture-play-start", play_start), ("fixture-commands-busy", busy),
                ("fixture-play-stop", play_stop), ("fixture-verify-files", verify), ("show23-without-game", show23_no_game),
                ("show23-offline-commands", show23_offline_commands), ("support-logs", support_logs),
                ("support-logs-show26", support_logs_show26), ("support-logs-choose", support_logs_choose),
                ("about-port", lambda: about_port(launcher)),
                ("own-cover", lambda: own_cover_round_trip(launcher)),
            ):
                report.check(feature, check)
    except Exception as error:
        def startup_failure():
            log = data / "test-error.txt"
            raise RuntimeError(f"{error} {log.read_text(errors='replace') if log.is_file() else ''}") from error
        report.check("launcher-session", startup_failure)
    report.check("support-diagnostics", lambda: support_diagnostics(work, exe, env, name))
    report.check("test-instance-hot-script", lambda: test_instance_hot_script(work, exe, env, name))
    report.check("show23-existing-install", lambda: show23_existing_install(work, exe, env, name, packager))
    report.check("show23-versions-source", lambda: show23_versions_source(work, exe, env, name, packager))
    report.check("runtime-channel-after-update", lambda: runtime_channel_after_update(work, exe, env, name, packager))
    for year in (21, 22):
        report.check(f"show{year}-offline", lambda year=year: offline_exhibition(work, exe, env, name, year))
    report.check("show21-diamond-dynasty", lambda: diamond_dynasty_beta(work, exe, env, name, "show21"))
    report.check("show22-diamond-dynasty", lambda: diamond_dynasty_beta(work, exe, env, name, "show22"))
    report.check("show24intl-folder", lambda: show24intl_folder(work, exe, env, name))
    report.check("show24intl-pilot", lambda: show24intl_pilot(work, exe, env, name))
    report.check("show24intl-mods", lambda: show24intl_pilot(work, exe, env, name, with_mods=True))
    report.check("show24intl-originals", lambda: show24intl_originals(work, exe, env, name))
    report.check("tiles-independent", lambda: tiles_independent(work, exe, env, name, packager))
    report.check("settings-per-game", lambda: settings_per_game(work, exe, env, name, packager))
    report.check("settings-channel-follow", lambda: settings_channel_follow(work, exe, env, name, packager))
    report.check("show24-tile", lambda: show24_tile(work, exe, env, name, packager))
    report.check("show23-online", lambda: show23_online(work, exe, env, name, packager))
    show24_online_checks(report, work, exe, env, name)
    report.check("test-env-hooks", lambda: test_env_hooks(work, exe, env, name))
    report.check("discord-presence", lambda: discord_presence(work, exe, env, name))
    report.check("show23-mod-overlay", lambda: show23_mod_overlay(work, exe, env, name, packager))
    report.check("mod-zip-import", lambda: mod_zip_import(work, exe, env, name, packager))
    report.check("show23-roster-saves", lambda: show23_roster_saves(work, exe, env, name))
    report.check("show24-roster-saves", lambda: show24_roster_saves(work, exe, env, name))
    report.check("show20-card-import", lambda: show20_card_import(work, exe, env, name))
    report.check("show20-ratings-queue", lambda: show20_ratings_queue(work, exe, env, name))
    report.check("home-runtime-download", lambda: home_runtime_download(work, exe, env, name))
    report.check("home-runtime-after-settings-download", lambda: home_runtime_after_settings_download(work, exe, env, name))
    report.check("game-update-notice", lambda: game_update_notice(work, exe, env, name, packager))
    report.check("release-index-fallback", lambda: release_index_fallback(work, exe, env, name, packager))
    report.check("show24-card-import", lambda: show24_card_import(work, exe, env, name))
    report.check("show24-face-import", lambda: show24_face_import(work, exe, env, name))
    report.check("user-folder-entry", lambda: user_folder_entry(work, exe, env, name))
    release_download_checks(report, work, exe, env, name)
    report.check("show26-tile", lambda: show26_tile(work, exe, env, name))
    report.check("show26-card-import", lambda: show26_card_import(work, exe, env, name))
    report.check("show26-card-checks", lambda: show26_card_checks(work, exe, env, name))
    report.check("show26-render-update", lambda: show26_render_update(work, exe, env, name))
    report.check("show26-close-during-check", lambda: show26_close_during_check(work, exe, env, name))
    report.check("show26-shadows", lambda: show26_shadows(work, exe, env, name))
    report.check("show26-tokens", lambda: show26_tokens(work, exe, env, name))
    report.check("show26-mods", lambda: show26_mods(work, exe, env, name))
    report.check("show26-korean-zip", lambda: show26_korean_zip(work, exe, env, name))
    report.check("show26-update-and-play", lambda: show26_update_and_play(work, exe, env, name, show26_release))
    report.check("show26-newer-while-pending", lambda: show26_newer_while_pending(work, exe, env, name))
    report.check("show26-play-diagnostic", lambda: show26_play_diagnostic(work, exe, env, name))
    report.check("show26-shader-cache-inputs", lambda: show26_shader_cache_inputs(work))
    if multipart:
        show26_multipart_checks(report, work, exe, env, name, multipart)
    report.check("show23-match-data", lambda: show23_match_data(work, exe, env, name, packager))
    report.check("show23-import", lambda: show23_import(work, exe, env, name, packager))
    report.check("show23-import-source", lambda: show23_import_source(work, exe, env, name, packager))
    report.check("friend-match", lambda: friend_match(work, exe, env, name, packager))
    report.check("show23-play-after-cards", lambda: show23_play_after_cards(work, exe, env, name, packager))
    report.check("show23-card-pictures", lambda: show23_card_pictures(work, exe, env, name, packager))
    report.check("signed-test-kit", lambda: signed_test_kit(work, exe, env, name, packager))
    report.check("outside-games", lambda: outside_games_check.check(work, exe, env, name, SCREENSHOTS))
    return finish_run(report, work, keep_run)


def finish_run(report, work, keep_run):
    status = report.finish()
    if not keep_run:
        # A full run is about 11 GB; keep only its evidence (all small evidence files when a line failed).
        errors = feature_runs.keep_evidence(work, passed=status == 0)
        print(f"Kept only the evidence in {work} (use --keep-run to keep everything).")
        feature_runs.report_errors(errors)
    return status


def release_download_checks(report, work, exe, env, name):
    env = dict(env, SHOW_PC_DOWNLOAD_CONNECTIONS="4")
    report.check("show26-downloaded-zip", lambda: show26_downloaded_zip(work, exe, env, name))
    report.check("show26-part-resume", lambda: show26_part_resume(exe, env, name))
    report.check("launcher-update-resume", lambda: launcher_update_resume(work, exe))


def show26_multipart_checks(report, work, exe, env, name, multipart):
    report.check("show26-multipart-published", lambda: show26_multipart(work, exe, env, name, multipart))
    report.check("show26-multipart-managed", lambda: show26_multipart(work, exe, env, name, multipart, runnable=True))
    for version in ("0.1.5", "0.1.6-beta"):
        report.check(f"show26-multipart-migrate-{version}", lambda: show26_multipart(
            work, exe, env, name, multipart, runnable=True, legacy=version))

    report.check("show26-cleanup", lambda: show26_multipart(
        work, exe, env, name, multipart, runnable=True, legacy="0.1.6-beta", cleanup_fixture=True))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, default=ROOT / "build/feature-checks")
    parser.add_argument("--check", action="append", default=[], metavar="NAME",
                        help="Run a named check (repeat for each check and its setup prerequisites)")
    parser.add_argument("--show23-packager", type=Path, default=ROOT / "tools/package-versioned.py",
                        help="Packager that stages the runtime of the existing Show 23 install (for example 0.2.8's)")
    parser.add_argument("--screenshots", type=Path, help="Also copy the friend-match and import screenshots to this folder")
    captures = parser.add_mutually_exclusive_group()
    captures.add_argument("--show26-capture", type=Path, help="Capture the Show 26 setup and update states off-screen")
    captures.add_argument("--show26-cleanup-capture", type=Path, help="Capture the Show 26 cleanup row and confirmation off-screen")
    captures.add_argument("--show26-multipart-capture", type=Path, help="Capture the Show 26 multipart update row off-screen")
    captures.add_argument("--show26-render-capture", type=Path, help="Capture Show 26 render size states off-screen")
    captures.add_argument("--mods-capture", type=Path, help="Capture the Mods page with legacy and mod-aware runtimes")
    captures.add_argument("--card-progress-capture", type=Path, help="Capture Cards progress for Show 23, 24 and 26 off-screen")
    captures.add_argument("--card-confirmation-capture", type=Path,
                          help="Capture the first card download confirmation for Show 20 and 23 off-screen")
    captures.add_argument("--show26-card-ready-capture", type=Path, help="Capture Show 26 with carried cards off-screen")
    captures.add_argument("--downloaded-zip-capture", type=Path, help="Capture the release ZIP import controls off-screen")
    parser.add_argument("--capture-script", type=Path, help="Path to the window capture command")
    parser.add_argument("--show26-fixtures", type=Path, help="Read-only Show 26 out/fixture-017 directory")
    parser.add_argument("--show26-multipart-only", action="store_true", help="Run only the Show 26 multipart checks")
    parser.add_argument("--test-kit-only", action="store_true", help="Run only the signed test kit fixture")
    parser.add_argument("--downloads-only", action="store_true", help="Run only release download and resume checks")
    parser.add_argument("--mods-only", action="store_true", help="Run mod and related runtime checks")
    parser.add_argument("--cards-only", action="store_true", help="Run only card import checks, without Play")
    parser.add_argument("--show26-card-check", choices=("show26-card-import", "show26-card-checks"),
                        help="Run one Show 26 card check by name")
    parser.add_argument("--show26-close-during-check", action="store_true",
                        help="Run only the Show 26 render probe shutdown check")
    parser.add_argument("--show26-tokens", action="store_true",
                        help="Run only the Show 26 token check (with --screenshots: pictures of its states)")
    parser.add_argument("--support-diagnostics-only", action="store_true", help="Run only the synthetic Support report check")
    parser.add_argument("--show26-release", type=Path,
                        help="Also serve this read-only folder's published Show 26 set.json and parts to Update and play")
    parser.add_argument("--show20-staged-sets", type=Path,
                        help="With --cards-only, verify and activate a read-only staged Show 20 set over loopback")
    parser.add_argument("--keep-run", action="store_true",
                        help="Keep this run's launcher copies and installs, and do not prune older runs (for debugging)")
    parser.add_argument("--min-free-gb", type=float, default=feature_runs.MIN_FREE_BYTES / 1024 ** 3,
                        help="Refuse to start with less free space than this on the output drive (default %(default)s)")
    args = parser.parse_args()
    if TIMEOUT_SCALE > 1.0:
        print(f"Timeouts scaled x{TIMEOUT_SCALE} (LAUNCHER_CHECK_TIMEOUT_SCALE)", flush=True)
    global SCREENSHOTS
    SCREENSHOTS = args.screenshots.resolve() if args.screenshots else None
    out = args.out.resolve()
    out.mkdir(exist_ok=True, parents=True)
    if args.show26_card_check or args.show26_close_during_check or args.show26_tokens:
        work = out / f"run-{uuid.uuid4().hex[:12]}"
        work.mkdir()
        exe = work / brand.ENTRY
        shutil.copyfile(RELEASE / exe.name, exe)
        report = Report(work)
        if args.show26_tokens:
            report.check("show26-tokens", lambda: show26_tokens(work, exe, fixture_environment(), work.name))
        elif args.show26_close_during_check:
            report.check("show26-close-during-check",
                         lambda: show26_close_during_check(work, exe, fixture_environment(), work.name))
        else:
            check = show26_card_checks if args.show26_card_check == "show26-card-checks" else show26_card_import
            report.check(args.show26_card_check, lambda: check(work, exe, fixture_environment(), work.name))
        return finish_run(report, work, args.keep_run)
    if not args.keep_run:
        removed, errors = feature_runs.prune_runs(out)
        if removed:
            print(f"Removed {len(removed)} older run folder(s), oldest first: {', '.join(removed)}", flush=True)
        feature_runs.report_errors(errors)
    if problem := feature_runs.free_space_problem(out, int(args.min_free_gb * 1024 ** 3)):
        print(problem, file=sys.stderr)
        return 2
    multipart = args.show26_fixtures
    if multipart and not (multipart / "feeds/initial.json").is_file():
        parser.error("--show26-fixtures must point to the package team's fixture-017")
    if (args.show26_multipart_only or args.show26_multipart_capture or args.show26_cleanup_capture) and not multipart:
        parser.error("Show 26 multipart checks require --show26-fixtures")
    if args.show20_staged_sets and (not args.cards_only or
            not (args.show20_staged_sets / "set-v0.1.1/set.json").is_file() or
            not (args.show20_staged_sets / "runtime-0.1.0/manifests/runtime.txt").is_file()):
        parser.error("--show20-staged-sets requires --cards-only and the staged Show 20 sets folder")
    screenshots = (args.show26_capture or args.card_progress_capture or args.show26_multipart_capture
                   or args.show26_card_ready_capture or args.show26_cleanup_capture or args.downloaded_zip_capture
                   or args.show26_render_capture or args.mods_capture or args.card_confirmation_capture)
    if screenshots:
        if not args.capture_script or not args.capture_script.is_file():
            parser.error("Window capture requires --capture-script")
        return capture_fixtures(out, screenshots.resolve(), args.capture_script.resolve(),
                                card_packager=args.show23_packager.resolve() if args.card_progress_capture else None,
                                multipart=multipart.resolve() if (args.show26_multipart_capture or
                                    args.show26_cleanup_capture) else None,
                                card_ready_only=bool(args.show26_card_ready_capture), cleanup=bool(args.show26_cleanup_capture),
                                downloaded_zip_only=bool(args.downloaded_zip_capture), render_only=bool(args.show26_render_capture),
                                mods_packager=args.show23_packager.resolve() if args.mods_capture else None,
                                confirmation_packager=args.show23_packager.resolve() if args.card_confirmation_capture else None)
    return run(out, args.show23_packager.resolve(), multipart.resolve() if multipart else None,
               args.show26_multipart_only, args.downloads_only, args.mods_only, args.cards_only, args.show20_staged_sets,
               args.show26_release.resolve() if args.show26_release else None, args.keep_run, args.test_kit_only,
               args.support_diagnostics_only, args.check)


if __name__ == "__main__":
    sys.exit(main())
