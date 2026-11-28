"""Stand-in for preparation and the local server's gen-certs and run commands."""

import argparse
import contextlib
import json
import os
import sys
from pathlib import Path
import selectors
import socket


def serve(host, ports):
    with contextlib.ExitStack() as stack:
        selector = stack.enter_context(selectors.DefaultSelector())
        for port in ports:
            listener = stack.enter_context(socket.socket())
            if hasattr(socket, "SO_EXCLUSIVEADDRUSE"):
                listener.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
            listener.bind((host, port))
            listener.listen()
            selector.register(listener, selectors.EVENT_READ)
        print("Ready", *ports, flush=True)
        while True:
            for key, _ in selector.select():
                connection, _ = key.fileobj.accept()
                with connection:
                    connection.settimeout(0.25)
                    with contextlib.suppress(OSError):
                        if connection.recv(4096):
                            connection.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n"
                                               b"Connection: close\r\n\r\nready")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("action", nargs="?", default="run")
    parser.add_argument("--install", type=Path)
    parser.add_argument("--launcher-result", type=Path)
    args = parser.parse_args()
    if args.launcher_result:
        key = "v1-" + "0" * 64 + "-" + "0" * 16
        install = Path(args.action)
        if os.name == "nt" and install.drive and not str(install).startswith("\\"):
            install = Path("\\\\?\\" + str(install))
        # The title the install was set up for (game-ready.txt), so a Show 23 install works too.
        ready = install / "manifests/game-ready.txt"
        title = ready.read_text(encoding="ascii").strip() if ready.is_file() else ""
        cache = install / "data/engine-cache" / (title if title.isalnum() else "TEST00000") / key
        cache.mkdir(parents=True, exist_ok=True)
        for name in ("boot-linked.bin", "content.bin"):
            (cache / name).write_bytes(b"Synthetic fixture\n")
        args.launcher_result.write_text(key, encoding="ascii")
    elif args.action == "gen-certs" and args.install:
        (args.install / "data/profiles/default/server/ca.pem").write_bytes(b"Synthetic fixture CA\n")
    elif args.action == "run":
        ports = tuple(map(int, os.environ.get("LAUNCHER_FIXTURE_SERVER_PORTS", "10000,10080").split(",")))
        if len(ports) != 2 or len(set(ports)) != 2 or any(not 1024 <= port <= 65535 for port in ports):
            parser.error("Choose two distinct loopback ports.")
        # The title's own loopback address, as the real servers bind it (Show 24: 127.0.0.24).
        host = os.environ.get("LAUNCHER_FIXTURE_SERVER_HOST", "127.0.0.1")
        if not host.startswith("127."):
            parser.error("Choose a loopback address.")
        output = os.environ.get("LAUNCHER_FIXTURE_SERVER_OUTPUT")
        if output:
            # What the launcher passed: the command line and the game variables of the environment.
            record = {"argv": sys.argv[1:], "host": host, "ports": ports,
                      "environment": {key: value for key, value in os.environ.items()
                                      if key.upper().startswith(("SHOW23_", "SHOW24_"))}}
            Path(output).write_text(json.dumps(record), encoding="utf-8")
        serve(host, ports)
    else:
        parser.error("Expected gen-certs --install <path> or run.")


if __name__ == "__main__":
    main()
