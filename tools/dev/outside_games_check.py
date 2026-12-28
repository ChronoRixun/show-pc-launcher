"""End-to-end check of outside games (docs/outside-games.md) in an off-screen fixture launcher.

Everything is made up: the list is signed with the public fixture key, the program is the native test
executable, and the player's copy is an info file and an empty executable with the right layout. Nothing
is fetched from anywhere but this script's loopback server.

    python tools/dev/outside_games_check.py [--out DIR] [--screenshots DIR]
"""

import argparse
import base64
import contextlib
import ctypes
from ctypes import wintypes
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import io
import json
import os
from pathlib import Path
import runpy
import shutil
import socket
import struct
import sys
import threading
import time
import uuid
import winreg
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo

from launcher_cdp import LOOPBACK, session

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import launcher_brand as brand  # noqa: E402
from ps3_image import write_image  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
RELEASE = ROOT / "build/bin/x64/Release"
CEF = ROOT / "build/runtime/x64/Release/cef"
TOOL = runpy.run_path(str(ROOT / "tools/outside-games.py"))
MIRROR = TOOL["MIRROR"]
SEED = hashlib.sha256(b"show-pc release index fixture key").digest()
GAME, REPO, PROGRAM = "show16", "kelvin-quida/mlb-16-recomp", "MLB16Recomp.exe"
LAYOUT = (0x10a21c0, ((0x10000, 0x108fe68, 0x108fe68), (0x10a0000, 0xefc00, 0x460808)))


class Feed:
    """The list host and the author's releases, on the loopback address."""

    def __init__(self):
        self.files, self.asked, self.sequence = {}, [], 0
        feed = self

        class Handler(BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"

            def do_GET(self):
                feed.asked.append(self.path)
                body = feed.files.get(self.path)
                if body is None:
                    self.send_response(404)
                    self.send_header("Content-Length", "0")
                    self.end_headers()
                    return
                start, end, wanted = 0, len(body) - 1, self.headers.get("Range")
                if wanted and wanted.startswith("bytes="):
                    first, _, last = wanted[6:].partition("-")
                    start, end = int(first), int(last) if last else end
                self.send_response(206 if wanted else 200)
                if wanted:
                    self.send_header("Content-Range", f"bytes {start}-{end}/{len(body)}")
                self.send_header("ETag", '"' + hashlib.sha256(body).hexdigest()[:16] + '"')
                self.send_header("Accept-Ranges", "bytes")
                self.send_header("Content-Length", str(end - start + 1))
                self.end_headers()
                with contextlib.suppress(OSError):
                    self.wfile.write(body[start:end + 1])

            def log_message(self, *_):
                pass

        self.server = ThreadingHTTPServer((LOOPBACK, 0), Handler)
        self.port = self.server.server_address[1]
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def publish_list(self, releases, withdrawn=()):
        self.sequence += 1
        now = int(time.time())
        body = json.dumps({"schema": 1, "kind": "show-pc-outside-games", "sequence": self.sequence, "generated": MIRROR["utc"](now),
                           "expires": MIRROR["utc"](now + 14 * 24 * 3600), "games": [
                               {"game": GAME, "repo": REPO, "offered": True, "releases": releases, "withdrawn": list(withdrawn)}]}).encode()
        TOOL["parse_list"](body)
        self.files["/releases/v1/outside-games.json"] = body
        self.files["/releases/v1/outside-games.json.sig"] = base64.b64encode(MIRROR["ed25519_sign"](SEED, TOOL["DOMAIN"] + body)) + b"\n"

    def publish_zip(self, version, program):
        stream = io.BytesIO()
        with ZipFile(stream, "w", ZIP_DEFLATED) as archive:
            archive.writestr(PROGRAM, program)
            archive.writestr("README.md", f"made-up version {version}")
            # The authors' packaging scripts write empty folders as entries of their own.
            for folder in ("gamedata/trophies/", "vfs/dev_hdd0/", "vfs/dev_hdd1/"):
                archive.writestr(ZipInfo(folder), b"")
        body, name = stream.getvalue(), f"Example-{version}-win64.zip"
        self.files[f"/{REPO}/releases/download/{version}/{name}"] = body
        return {"tag": version, "version": version, "name": name, "size": len(body), "sha256": hashlib.sha256(body).hexdigest(),
                "min_launcher": "1.0.0"}


def info_file(title):
    fields = (("APP_VER", "01.00"), ("TITLE_ID", title), ("VERSION", "01.00"))
    table, keys, data = b"", b"", b""
    for name, value in fields:
        text = value.encode() + b"\0"
        table += struct.pack("<HHIII", len(keys), 0x0204, len(text), len(text), len(data))
        keys += name.encode() + b"\0"
        data += text
    start = 20 + len(table)
    return b"\0PSF" + struct.pack("<IIII", 0x0101, start, start + len(keys), len(fields)) + table + keys + data


@contextlib.contextmanager
def in_use(path):
    """Holds a file open the way a virus scanner may: nobody else can open it."""
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.CreateFileW.restype = wintypes.HANDLE
    kernel.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, wintypes.LPVOID, wintypes.DWORD, wintypes.DWORD,
                                   wintypes.HANDLE]
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    handle = kernel.CreateFileW(str(path), 0x80000000, 0, None, 3, 0x80, None)
    assert handle != wintypes.HANDLE(-1).value, ctypes.WinError(ctypes.get_last_error())
    try:
        yield
    finally:
        kernel.CloseHandle(handle)


def player_copy(folder, title="BCUS01089"):
    usrdir = folder / "PS3_GAME/USRDIR"
    usrdir.mkdir(parents=True)
    (folder / "PS3_GAME/PARAM.SFO").write_bytes(info_file(title))
    for name in ("SPECIALWAD.SDAT", "SPECIALWADHDR.SDAT", "MLBPS3_GD.WAD", "MLBPS3_EXT.WAD"):
        (usrdir / name).write_bytes(b"made up")
    entry, segments = LAYOUT
    header = b"\x7fELF\x02\x02\x01" + bytes(9) + struct.pack(">HHIQQQIHHHHHH", 2, 21, 1, entry, 64, 0, 0, 64, 56, len(segments), 0, 0, 0)
    offset = 0x1000
    for address, file_size, memory_size in segments:
        header += struct.pack(">IIQQQQQQ", 1, 5, offset, address, address, file_size, memory_size, 0x10000)
        offset += file_size
    with (usrdir / "EBOOT.ELF").open("wb") as stream:
        stream.write(header)
        stream.truncate(offset)
    return folder


def contents(folder):
    return {str(path.relative_to(folder)): (path.stat().st_size, path.stat().st_mtime_ns) for path in folder.rglob("*")}


def check(work, exe, env, name, screenshots=None):
    feed = Feed()
    program = (RELEASE / "show-pc-tests.exe").read_bytes()
    first, second = feed.publish_zip("0.5.0", program), feed.publish_zip("0.5.1", program + b"\0")
    address = f"/{REPO}/releases/download/0.5.0/{first['name']}"
    right, wrong = player_copy(work / "Games/Right copy"), player_copy(work / "Games/Other game", "BCUS00236")
    untouched = contents(right)

    instance = name + "-outside"
    data = exe.parent / f"{brand.ROOT}-test-{instance}"
    shutil.copytree(CEF, data / "data/cef/release")
    shutil.copytree(ROOT / "src/launcher-ui", data / "data/launcher-ui")
    saves = data / "outside-saves" / GAME
    game = {"game": GAME}
    with socket.socket() as probe:
        probe.bind((LOOPBACK, 0))
        port = probe.getsockname()[1]
    shots = []

    with session(instance, port, exe, dict(env, LAUNCHER_FIXTURE_PORT=str(feed.port), LAUNCHER_FIXTURE_OUTSIDE_LIST_SECONDS="2",
                                               LAUNCHER_FIXTURE_OUTSIDE_PC="avx2=no,fma=yes,directx12=unknown")) as launcher:
        launcher.call("Emulation.setDeviceMetricsOverride", width=1360, height=800, deviceScaleFactor=1, mobile=False)

        def shot(label):
            path = Path(screenshots or work) / f"outside-{label}.png"
            path.parent.mkdir(parents=True, exist_ok=True)
            time.sleep(0.4)
            launcher.screenshot(path)
            shots.append(str(path))

        def click(element, timeout=20):
            lists = feed.asked.count("/releases/v1/outside-games.json")
            # As a player: only a button that is shown and enabled can be clicked.
            end = time.monotonic() + timeout
            launcher.evaluate("window.OutsideView.refresh().then(() => true)")
            while not launcher.evaluate(f"(e => e && !e.hidden && !e.disabled && (e.click(), true))(document.getElementById({json.dumps(element)}))"):
                assert time.monotonic() < end, f"{element} can't be clicked"
                time.sleep(0.1)
            # The page can look the same before and after the question, so the answer to it is waited for.
            while element == "outside-check" and feed.asked.count("/releases/v1/outside-games.json") == lists:
                assert time.monotonic() < end, "the list wasn't asked again"
                time.sleep(0.05)

        def text(element):
            return launcher.evaluate(f"(e => e.hidden ? '' : e.textContent)(document.getElementById({json.dumps(element)}))")

        def status(condition, timeout=60):
            return launcher.wait_command("get-outside", lambda state: state["work"] == "idle" and condition(state), game, timeout)

        def shown(element, part, timeout=20):
            end = time.monotonic() + timeout
            while part not in (found := text(element)):
                assert time.monotonic() < end, f"{element}: expected {part!r}, got {found!r}"
                time.sleep(0.1)

        def play(behaviour):
            saves.mkdir(parents=True, exist_ok=True)
            (saves / "behaviour.txt").write_text(behaviour, encoding="ascii")
            assert launcher.command("play-outside", game) is True

        end = time.monotonic() + 30
        while not launcher.evaluate(f"!!document.getElementById('{GAME}')"):
            assert time.monotonic() < end, "the outside game is not in the list"
            time.sleep(0.1)
        rows = {row["key"]: row for row in launcher.command("get-games")}
        assert rows[GAME]["outside"]["author"] and "outside" not in rows["show23"], rows[GAME]

        # Without a list: nothing is offered, and nobody else is asked.
        click(GAME)
        state = status(lambda state: state["error"] == "list")
        assert state["list"] == "unavailable" and not state["latest"], state
        shown("outside-error", "nothing new to offer")

        # A file that isn't the listed one is refused.
        feed.publish_list([first])
        click("outside-check")
        status(lambda state: state["latest"] == "0.5.0")
        shown("outside-status", "0.5.0 is ready to download")
        shot("1-not-installed")

        # The made-up PC has no AVX2, and nothing is known about its card. Only what is certainly missing stops the download.
        feed.publish_list([{**first, "needs": ["avx2", "fma", "directx12"]}])
        click("outside-check")
        state = status(lambda state: state["lacks"] == ["avx2"])
        shown("outside-status", "Version 0.5.0 can't run on this PC, because it needs a processor with AVX2.")
        assert launcher.evaluate("document.getElementById('outside-download').hidden"), "the download is still offered"
        color = "getComputedStyle(document.getElementById('%s')).color"
        assert launcher.evaluate(color % "outside-status") == launcher.evaluate(color % "outside-error") != launcher.evaluate(
            color % "outside-copy-status"), "the sentence isn't in the warning colour"
        assert launcher.command("download-outside", {**game, "version": "0.5.0"}) is False, "a download that can't work was started"
        shot("1-lacks")
        # The list changes after the page was shown: the click asks again and stops.
        feed.publish_list([first])
        click("outside-check")
        status(lambda state: state["latest"] == "0.5.0" and not state["lacks"])
        feed.publish_list([{**first, "needs": ["avx2"]}])
        before = feed.asked.count(address)
        assert launcher.command("download-outside", {**game, "version": "0.5.0"}) is True
        status(lambda state: state["lacks"] == ["avx2"])
        assert feed.asked.count(address) == before, "the file was asked for"
        feed.publish_list([{**first, "needs": ["fma", "directx12"]}])
        click("outside-check")
        status(lambda state: state["latest"] == "0.5.0" and not state["lacks"])
        shown("outside-status", "0.5.0 is ready to download")
        told = (data / brand.LOG).read_text(encoding="utf-8", errors="replace")
        assert "0.5.0 needs avx2: is missing on this PC" in told and "0.5.0 needs directx12: couldn't be checked" in told, told[-2000:]
        feed.publish_list([first])
        click("outside-check")
        status(lambda state: state["latest"] == "0.5.0")
        good = feed.files[address]
        feed.files[address] = good[:-40] + bytes([good[-40] ^ 1]) + good[-39:]
        assert launcher.command("download-outside", {**game, "version": "0.5.0"}) is True
        state = status(lambda state: state["error"] == "download")
        assert not state["installed"], state
        partial = list((data / "outside" / GAME / "downloads").glob(".asset-*.part"))
        assert len(partial) <= 1, partial
        feed.files[address] = good
        assert launcher.command("download-outside", {**game, "version": "0.5.1"}) is False, "only the shown version"

        # An old answer isn't enough: the version is withdrawn, or the list is gone, before the click.
        asked = feed.asked.count(address)
        feed.publish_list([second], ["0.5.0"])
        assert launcher.command("download-outside", {**game, "version": "0.5.0"}) is True
        status(lambda state: state["error"] == "changed" and state["latest"] == "0.5.1")
        body = feed.files.pop("/releases/v1/outside-games.json")
        assert launcher.command("download-outside", {**game, "version": "0.5.1"}) is True
        status(lambda state: state["error"] == "list" and not state["latest"])
        feed.files["/releases/v1/outside-games.json"] = body
        assert feed.asked.count(address) == asked and not any("0.5.1/" in path for path in feed.asked), "a file was asked for"
        feed.publish_list([first])
        click("outside-check")
        status(lambda state: state["latest"] == "0.5.0")

        # The player is asked before the first download.
        click("outside-download")
        shown("message-box-content", "not by us")
        launcher.evaluate("[...document.querySelectorAll('#message-box button')].find(b => b.textContent === 'Download').click()")
        status(lambda state: state["installed"] == "0.5.0")

        # The player's copy: a wrong one is named, the right one is used and not changed.
        assert launcher.command("setup-outside", {**game, "folder": str(wrong), "eboot": ""}) is True
        state = status(lambda state: state["copyProblem"] == "otherGame")
        assert state["copyFound"] == "BCUS00236" and not state["setUp"], state
        # A folder name the author's program would get garbled is refused at Set up, not at Play. The launcher
        # itself runs with UTF-8, so only a launcher started for real shows this.
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"SYSTEM\CurrentControlSet\Control\Nls\CodePage") as key:
            page = winreg.QueryValueEx(key, "ACP")[0]
        if page != "65001":
            foreign = "\uac8c\uc784" if page != "949" else "\u00e9\u00f1"
            assert launcher.command("setup-outside", {**game, "folder": str(player_copy(work / "Games" / foreign)), "eboot": ""}) is True
            state = status(lambda state: state["copyProblem"] == "path")
            assert not state["setUp"], state
        launcher.evaluate(f"document.getElementById('outside-folder').value = {json.dumps(str(right))}")
        click("outside-setup-start")
        status(lambda state: state["setUp"] and not state["copyProblem"])
        shown("outside-copy-status", "This copy fits")

        # The same made-up game as one disc image. The program gets the image's path, and nothing appears beside it.
        disc = work / "Games" / "Example Disc" / "Example Game (USA).iso"
        disc.parent.mkdir(parents=True)
        write_image(right, disc)
        shutil.copyfile(right / "PS3_GAME/USRDIR/EBOOT.ELF", disc.parent / "EBOOT.ELF")
        with disc.open("rb") as start:
            locked = b"\0\0\0\3" + start.read()[4:]
        (work / "Games" / "locked.iso").write_bytes(locked)
        assert launcher.command("setup-outside", {**game, "folder": str(work / "Games" / "locked.iso"), "eboot": ""}) is True
        state = status(lambda state: state["copyProblem"] == "image")
        assert state["setUp"] and state["folder"] == str(right), state  # the copy from before stays in use
        launcher.evaluate("window.OutsideView.refresh().then(() => true)")
        shown("outside-copy-status", "This disc image can't be used here, but the unpacked folder of the same game works.")
        before = contents(disc.parent)
        launcher.evaluate(f"document.getElementById('outside-folder').value = {json.dumps(str(disc))}; document.getElementById('outside-eboot').value = ''")
        click("outside-setup-start")
        state = status(lambda state: state["image"] and not state["copyProblem"])
        assert not state["addsFiles"] and not state["dataTotal"], state
        shown("outside-copy-status", "This disc image fits")
        shot("2-image")
        play("value 0")
        status(lambda state: state["playEnd"] == "finished")
        assert f"--game={disc}" in (saves / "arguments.txt").read_text(encoding="utf-8").splitlines()
        assert contents(disc.parent) == before, "something changed beside the image"
        launcher.evaluate(f"document.getElementById('outside-folder').value = {json.dumps(str(right))}; document.getElementById('outside-eboot').value = ''")
        click("outside-setup-start")
        status(lambda state: not state["image"] and state["setUp"] and not state["copyProblem"])
        shot("2-ready")
        launcher.evaluate("document.getElementById('outside-help').scrollIntoView({ block: 'end' })")
        shot("2-settings")
        launcher.evaluate("document.getElementById('content').scrollTop = 0")

        # Settings reach the program as arguments; its exit codes become messages.
        assert launcher.command("set-outside", {**game, "name": "resolution", "value": "4k"}) is True
        assert launcher.command("set-outside", {**game, "name": "resolution", "value": "--data=x"}) is False
        play("error 3")
        status(lambda state: state["playEnd"] == "copy" and state["exitCode"] == 3)
        arguments = (saves / "arguments.txt").read_text(encoding="utf-8").splitlines()
        assert "--resolution=4k" in arguments and f"--game={right}" in arguments and f"--data={saves}" in arguments, arguments
        play("value 0")
        status(lambda state: state["playEnd"] == "finished")

        # Stop asks the program to close; the page shows it running meanwhile.
        click("outside-check")
        status(lambda state: state["list"] == "upToDate")
        (saves / "behaviour.txt").write_text("window 0", encoding="ascii")
        click("outside-play")
        launcher.wait_command("get-outside", lambda state: state["work"] == "playing", game)
        end = time.monotonic() + 20
        while not (saves / "window.txt").exists():
            assert time.monotonic() < end, "the made-up program did not open its window"
            time.sleep(0.1)
        shown("outside-status", "The game is running")
        shot("3-playing")
        assert launcher.command("setup-outside", {**game, "folder": str(wrong), "eboot": ""}) is False, "busy while playing"
        # Neither the data location changes nor the launcher restarts under a running game.
        for portable in (True, False):
            assert launcher.command("switch-portable", {"portable": portable}) == {"success": False, "error": "busy"}
        assert launcher.command("relaunch") is False and launcher.command("relaunch-online") is False
        # The first start copies the game's large files beside the saves; the page shows how far it is.
        copied = saves / "dev_hdd0/game" / "BCUS01089_R/USRDIR"
        copied.mkdir(parents=True)
        (copied / "MLBPS3_GD.WAD").write_bytes(b"mad")
        shown("outside-status", "The game is copying its data")
        for name in ("MLBPS3_GD.WAD", "MLBPS3_EXT.WAD"):
            shutil.copyfile(right / "PS3_GAME/USRDIR" / name, copied / name)
        shown("outside-status", "The game is running")
        click("outside-stop")
        status(lambda state: state["playEnd"] == "stopped")
        assert (saves / "saved.txt").read_text() == "finished writing"

        assert launcher.command("switch-portable", {"portable": False})["error"] == "test-instance", "nothing runs any more"

        # A foreign library beside the program: nothing starts, and Repair brings the checked state back.
        folder = data / "outside" / GAME / "versions/0.5.0/program"
        (folder / "version.dll").write_bytes(b"foreign")
        (saves / "arguments.txt").unlink()
        play("exit 0")
        state = status(lambda state: state["playEnd"] == "extra")
        assert state["playFound"] == "version.dll" and state["damaged"] and state["latest"] == "0.5.0", state
        assert not (saves / "arguments.txt").exists(), "the program was started"
        # Removing it by hand is enough too: "Check for updates" looks at the files again. While it is there,
        # that changes nothing.
        click("outside-check")
        status(lambda state: state["damaged"] and state["latest"] == "0.5.0" and state["playEnd"] == "extra")
        (folder / "version.dll").unlink()
        click("outside-check")
        state = status(lambda state: not state["damaged"] and state["list"] == "upToDate")
        assert not state["latest"] and not state["playEnd"], state
        # Without the list Play stays possible, and a start that finds everything right clears it as well.
        body = feed.files.pop("/releases/v1/outside-games.json")
        (folder / "version.dll").write_bytes(b"foreign")
        play("exit 0")
        status(lambda state: state["playEnd"] == "extra" and state["damaged"] and not state["latest"])
        (folder / "version.dll").unlink()
        play("exit 0")
        status(lambda state: state["playEnd"] == "finished" and not state["damaged"])
        (saves / "arguments.txt").unlink()
        feed.files["/releases/v1/outside-games.json"] = body
        (folder / "version.dll").write_bytes(b"foreign")
        time.sleep(2.1)
        play("exit 0")
        status(lambda state: state["playEnd"] == "extra" and state["latest"] == "0.5.0")
        click("outside-download")
        status(lambda state: not state["damaged"] and state["list"] == "upToDate")
        assert not (folder / "version.dll").exists()
        # Nothing that isn't ours is deleted: it went aside, and the page says where.
        kept = list((data / "outside" / GAME / "versions").glob("0.5.0.kept-*"))
        assert len(kept) == 1 and (kept[0] / "program/version.dll").read_bytes() == b"foreign", kept
        shown("outside-kept", str(kept[0]))
        (saves / "version.dll").write_bytes(b"from a pack of saves")
        play("exit 0")
        state = status(lambda state: state["playEnd"] == "library")
        assert state["playFound"] == "version.dll" and not state["damaged"], state
        assert not (saves / "arguments.txt").exists(), "the program was started"
        (saves / "version.dll").unlink()
        # Another program has a file open for a moment: no damage and no download, only another try.
        for name in (folder / PROGRAM, folder.parent / "package.json", data / "outside" / GAME / "selection.json"):
            with in_use(name):
                assert launcher.command("play-outside", game) is True
                state = status(lambda state: state["playEnd"] == "unreadable")
                assert state["playFound"] == name.name and not state["damaged"], state
            assert not (saves / "arguments.txt").exists(), "the program was started"
        # The same for a save, for instance while a cloud sync copies it. It isn't called a program file.
        (saves / "synced.dat").write_bytes(b"progress")
        (saves / "behaviour.txt").write_text("exit 0", encoding="ascii")
        with in_use(saves / "synced.dat"):
            click("outside-play")
            state = status(lambda state: state["playEnd"] == "savesBusy")
            assert state["playFound"] == "synced.dat" and not state["damaged"], state
            shown("outside-error", "can't be read right now (synced.dat)")
        assert not (saves / "arguments.txt").exists(), "the program was started"
        play("exit 0")
        status(lambda state: state["playEnd"] == "finished" and not state["damaged"])
        (saves / "arguments.txt").unlink()
        (folder / PROGRAM).write_bytes(b"swapped")
        play("exit 0")
        status(lambda state: state["playEnd"] == "program" and state["damaged"])
        assert not (saves / "arguments.txt").exists(), "a changed program was started"
        assert launcher.command("download-outside", {**game, "version": "0.5.0"}) is True
        status(lambda state: not state["damaged"] and state["list"] == "upToDate")

        # A withdrawn version is named; an update and going back leave the saves alone.
        (saves / "my-save.dat").write_bytes(b"progress")
        feed.publish_list([second], ["0.5.0"])
        # Nobody pressed "Check for updates". The answer is older than allowed, so Play itself asks again and
        # notices the withdrawal. The launcher can't even save what it learned, and still knows it.
        time.sleep(2.1)
        settings = data / "user/properties.json"
        before = settings.read_bytes()
        settings.chmod(0o444)
        try:
            (saves / "arguments.txt").unlink(missing_ok=True)
            play("exit 0")
            state = status(lambda state: state["playEnd"] == "withdrawn")
            assert state["withdrawn"] and not (saves / "arguments.txt").exists(), state
            assert settings.read_bytes() == before, "the settings could be saved"
        finally:
            settings.chmod(0o666)
        # Without the list the game starts, and the page says that it couldn't ask.
        feed.publish_list([first])
        click("outside-check")
        status(lambda state: state["list"] == "upToDate" and not state["withdrawn"])
        time.sleep(2.1)
        body = feed.files.pop("/releases/v1/outside-games.json")
        play("exit 0")
        state = status(lambda state: state["playEnd"] == "finished")
        assert state["unchecked"] and state["list"] == "upToDate", state
        (saves / "arguments.txt").unlink()  # written by the program: it was started
        feed.files["/releases/v1/outside-games.json"] = body
        feed.publish_list([second], ["0.5.0"])
        click("outside-check")
        status(lambda state: state["withdrawn"] and state["latest"] == "0.5.1")
        shown("outside-status", "We recommend 0.5.1")
        shot("4-withdrawn")
        # It starts only when the player says so for exactly this version.
        play("exit 0")
        status(lambda state: state["playEnd"] == "withdrawn")
        assert launcher.command("play-outside", {**game, "accepted": "0.5.1"}) is True
        status(lambda state: state["playEnd"] == "withdrawn")
        assert not (saves / "arguments.txt").exists(), "a withdrawn version was started"
        assert launcher.command("play-outside", {**game, "accepted": "0.5.0"}) is True
        status(lambda state: state["playEnd"] == "finished")
        assert launcher.command("download-outside", {**game, "version": "0.5.1"}) is True
        state = status(lambda state: state["installed"] == "0.5.1")
        assert state["previous"] == "0.5.0" and not state["withdrawn"], state
        # Going back never leads to the withdrawn version, not even without a connection to the list.
        assert state["previousWithdrawn"], state
        assert launcher.command("restore-outside", game) is True
        state = status(lambda state: state["error"] == "restoreWithdrawn")
        assert state["installed"] == "0.5.1", state
        # A version that reads the copy where it is adds no files there, and the page doesn't say so.
        assert launcher.command("get-outside", game)["addsFiles"], "the made-up copy has archives a program would unpack"
        feed.publish_list([{**second, "copies_data": False}])
        click("outside-check")
        status(lambda state: not state["addsFiles"])
        feed.publish_list([second])
        click("outside-check")
        status(lambda state: not state["previousWithdrawn"] and state["list"] == "upToDate")
        assert launcher.command("restore-outside", game) is True
        status(lambda state: state["installed"] == "0.5.0" and state["latest"] == "0.5.1")
        assert (saves / "my-save.dat").read_bytes() == b"progress"

        # The support ZIP has the program's logs, without saves and without a value shaped like a key.
        # Only the newest five logs are kept, so the program writes such a value once more.
        play("value 0")
        status(lambda state: state["playEnd"] == "finished")
        answer = launcher.command("save-support-logs", game)
        assert answer["success"], answer
        with ZipFile(answer["path"]) as archive:
            names = archive.namelist()
            everything = b"\n".join(archive.read(entry) for entry in names)
        assert any("play-" in entry for entry in names), names
        assert not any("save" in entry or "EBOOT" in entry for entry in names), names
        # The made-up program wrote 32 times "a". The general rules or the ones for outside games hide it.
        assert b"\nvalue [" in everything and b"a" * 32 not in everything, names
        assert b"\nbytes [hidden value] end" in everything and b"AB AB" not in everything, names

        launcher.evaluate("window.LauncherI18n.setLanguage('es'); window.LauncherI18n.applyStaticTranslations(); window.OutsideView.render()")
        shot("5-spanish")

    assert contents(right) == untouched, "the player's copy changed"
    asked = [path for path in feed.asked if "kelvin-quida" in path and "/releases/download/" not in path]
    assert not asked, f"GitHub's release list was asked: {asked}"
    feed.server.shutdown()
    return {"screenshots": shots, "asked": sorted(set(feed.asked)), "zip": names}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--out", type=Path, default=ROOT / "build/feature-checks")
    parser.add_argument("--screenshots", type=Path)
    args = parser.parse_args()
    work = args.out.resolve() / f"run-{uuid.uuid4().hex[:12]}"
    work.mkdir(parents=True)
    exe = work / brand.ENTRY
    shutil.copyfile(RELEASE / exe.name, exe)
    env = {key: value for key, value in os.environ.items() if not key.upper().startswith("LAUNCHER_FIXTURE_")}
    env["LAUNCHER_FIXTURE_GPU"] = "Fixture Large Card|16384"
    print(json.dumps(check(work, exe, env, work.name, args.screenshots), indent=2))


if __name__ == "__main__":
    main()
