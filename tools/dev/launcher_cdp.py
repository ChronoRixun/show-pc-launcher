"""Call the launcher page's command bridge over a loopback debugging connection."""

import argparse
import base64
import contextlib
import hashlib
import http.client
import json
import os
from pathlib import Path
import re
import socket
import struct
import subprocess
import time
from urllib.parse import urlsplit
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import launcher_brand as brand  # noqa: E402


PAGE = f"http://{brand.UI_HOST}/main.html"
LOOPBACK = "127.0.0.1"
MAX_FRAME = 16 * 1024 * 1024


class WebSocket:
    def __init__(self, port, path):
        self.socket = socket.create_connection((LOOPBACK, port), timeout=15)
        self.input = self.socket.makefile("rb")
        key = base64.b64encode(os.urandom(16)).decode("ascii")
        expected = base64.b64encode(hashlib.sha1(
            (key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode("ascii")).digest())
        try:
            request = (f"GET {path} HTTP/1.1\r\nHost: {LOOPBACK}:{port}\r\n"
                       f"Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: {key}\r\n"
                       "Sec-WebSocket-Version: 13\r\n\r\n")
            self.socket.sendall(request.encode("ascii"))
            status = self.input.readline(8192).split()
            headers = {}
            while True:
                line = self.input.readline(8192)
                if line == b"\r\n":
                    break
                key, value = line.split(b":", 1)
                headers[key.lower()] = value.strip()
            if status[1:2] != [b"101"] or headers.get(b"sec-websocket-accept") != expected:
                raise ConnectionError("The debugging endpoint refused its WebSocket connection.")
        except BaseException:
            self.close()
            raise

    def close(self):
        self.input.close()
        self.socket.close()

    def send(self, opcode, payload):
        size = len(payload)
        if size < 126:
            header = bytes((0x80 | opcode, 0x80 | size))
        elif size <= 65535:
            header = struct.pack("!BBH", 0x80 | opcode, 0x80 | 126, size)
        else:
            header = struct.pack("!BBQ", 0x80 | opcode, 0x80 | 127, size)
        mask = os.urandom(4)
        self.socket.sendall(header + mask + bytes(byte ^ mask[i % 4] for i, byte in enumerate(payload)))

    def read(self, size):
        data = self.input.read(size)
        if len(data) != size:
            raise ConnectionError("The debugging endpoint closed its connection.")
        return data

    def message(self):
        content = bytearray()
        started = False
        while True:
            first, second = self.read(2)
            opcode = first & 15
            size = second & 127
            if size == 126:
                size, = struct.unpack("!H", self.read(2))
            elif size == 127:
                size, = struct.unpack("!Q", self.read(8))
            if first & 0x70 or second & 0x80 or len(content) + size > MAX_FRAME:
                raise ConnectionError("Unexpected debugging frame.")
            payload = self.read(size)
            if opcode == 8:
                raise ConnectionError("The debugging endpoint closed its session.")
            if opcode == 9:
                self.send(10, payload)
                continue
            if opcode == 10:
                continue
            if opcode != (0 if started else 1):
                raise ConnectionError("Expected a debugging text message.")
            started = True
            content.extend(payload)
            if first & 0x80:
                return json.loads(content)


class Launcher:
    def __init__(self, connection):
        self.connection = connection
        self.sequence = 0

    def call(self, method, **params):
        self.sequence += 1
        request = {"id": self.sequence, "method": method, "params": params}
        self.connection.send(1, json.dumps(request).encode("ascii"))
        while True:
            response = self.connection.message()
            if response.get("id") == self.sequence:
                if "error" in response:
                    raise RuntimeError(response["error"])
                return response["result"]

    def evaluate(self, expression):
        response = self.call("Runtime.evaluate", expression=expression, awaitPromise=True, returnByValue=True)
        if "exceptionDetails" in response:
            raise RuntimeError(response["result"].get("description", response["exceptionDetails"]["text"]))
        return response["result"].get("value")

    def command(self, name, payload=None):
        return self.evaluate(f"window.executeCommand({json.dumps(name)}, {json.dumps(payload)})")

    def screenshot(self, output):
        encoded = self.call("Page.captureScreenshot", format="png")["data"]
        Path(output).write_bytes(base64.b64decode(encoded, validate=True))

    def wait_command(self, name, predicate, payload=None, timeout=20):
        deadline = time.monotonic() + timeout
        while True:
            result = self.command(name, payload)
            if predicate(result):
                return result
            if time.monotonic() >= deadline:
                raise TimeoutError(f"Timed out waiting for {name}. Last response: {result!r}")
            time.sleep(0.1)


def targets(port):
    with contextlib.closing(http.client.HTTPConnection(LOOPBACK, port, timeout=2)) as client:
        client.request("GET", "/json/list")
        response = client.getresponse()
        if response.status != 200:
            raise ConnectionError(f"Could not list debugging targets: {response.status}")
        return json.loads(response.read(MAX_FRAME))


def attach(name, port, process=None, timeout=25):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if process and process.poll() is not None:
            raise RuntimeError(f"The test launcher exited with code {process.returncode}.")
        try:
            pages = targets(port)
        except (OSError, http.client.HTTPException):
            time.sleep(0.15)
            continue
        for page in pages:
            path = urlsplit(page.get("webSocketDebuggerUrl", "")).path
            if page.get("url") != PAGE or not re.fullmatch(r"/devtools/page/[a-fA-F0-9-]+", path):
                continue
            connection = WebSocket(port, path)
            launcher = Launcher(connection)
            try:
                identity = launcher.evaluate(
                    "typeof window.executeCommand === 'function' ? window.executeCommand('get-test-instance') : null")
                if identity == name.lower():
                    return launcher
                if identity is not None:
                    raise RuntimeError(f"The debugging port belongs to a different instance: {identity!r}")
            except BaseException:
                connection.close()
                raise
            connection.close()
        time.sleep(0.15)
    raise TimeoutError(f"The test launcher did not expose its page on loopback port {port}.")


@contextlib.contextmanager
def session(name, port, exe=None, env=None, *, flags=()):
    if not re.fullmatch(r"[A-Za-z0-9_][A-Za-z0-9_-]{0,47}", name) or not 1024 <= port <= 65535:
        raise ValueError("Choose a valid test instance name and debugging port.")
    process = None
    launcher = None
    try:
        if exe is not None:
            exe = Path(exe).resolve(strict=True)
            with socket.socket() as probe:
                probe.bind((LOOPBACK, port))
            log = exe.parent / f"launcher-test-{name.lower()}.log"
            with log.open("wb") as stream:
                process = subprocess.Popen([exe, "-portable", "-test-instance", name, "--remote-debugging-port", str(port), *flags],
                                           cwd=exe.parent, env=env, stdin=subprocess.DEVNULL, stdout=stream,
                                           stderr=subprocess.STDOUT, creationflags=subprocess.CREATE_NO_WINDOW)
        launcher = attach(name, port, process)
        launcher.pid = process.pid if process else None
        launcher.process = process
        yield launcher
    finally:
        try:
            if launcher:
                if process and process.poll() is None:
                    with contextlib.suppress(OSError, RuntimeError):
                        launcher.command("close", {"confirmed": True})
                launcher.connection.close()
        finally:
            if process:
                try:
                    process.wait(timeout=6)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--instance", required=True)
    parser.add_argument("--port", type=int, required=True)
    parser.add_argument("--exe", type=Path, help="Start a prepared test launcher and close it on exit. Omit to attach.")
    parser.add_argument("--command")
    parser.add_argument("--payload", type=json.loads)
    parser.add_argument("--screenshot", type=Path)
    args = parser.parse_args()
    if not (args.command or args.screenshot):
        parser.error("Choose a command or a screenshot.")
    with session(args.instance, args.port, args.exe) as launcher:
        if args.command:
            print(json.dumps(launcher.command(args.command, args.payload)))
        if args.screenshot:
            launcher.screenshot(args.screenshot)


if __name__ == "__main__":
    main()
