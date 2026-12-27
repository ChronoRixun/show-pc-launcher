"""Stand-in for preparation and the local server's gen-certs, run, import-cards, import-faces and friend-runtime-env
commands."""

import argparse
import contextlib
from datetime import datetime, timezone
import hashlib
import json
import os
import sys
from pathlib import Path
import selectors
import socket
import time


def serve(host, ports, stop_file=None):
    """Listen until killed, or until stop_file appears (run --stop-file): then write <output>.stopped
    and exit 0, as olserver.py does after an orderly stop."""
    match_file = os.environ.get("LAUNCHER_FIXTURE_MATCH_FILE")
    failure = Path(os.environ.get("LAUNCHER_FIXTURE_SERVER_OUTPUT", "") + ".fail")
    if failure.is_file():  # a start that fails with these last words
        print(failure.read_text(encoding="utf-8"), file=sys.stderr, flush=True)
        return 1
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
        if stop_file and os.path.exists(stop_file):
            os.remove(stop_file)  # a stop file left from an earlier run does not stop this one
        stop_deadline = None
        while True:
            if stop_deadline is None and stop_file and os.path.exists(stop_file):
                linger = float(os.environ.get("LAUNCHER_FIXTURE_SERVER_STOP_SECONDS", "0"))
                if linger < 0:
                    while True:  # never stops by itself: the launcher must terminate it after its wait
                        time.sleep(1)
                stop_deadline = time.monotonic() + linger
            if stop_deadline is not None and time.monotonic() >= stop_deadline:
                output = os.environ.get("LAUNCHER_FIXTURE_SERVER_OUTPUT")
                if output:
                    Path(output + ".stopped").write_text(json.dumps({"stopFile": stop_file}), encoding="utf-8")
                return 0
            for key, _ in selector.select(0.1):
                if key.data == "hung match":
                    data = b""
                    with contextlib.suppress(ConnectionResetError):
                        data = key.fileobj.recv(4096)
                    if not data:
                        selector.unregister(key.fileobj)
                        key.fileobj.close()
                        with Path(match_file + ".disconnects").open("ab") as log:
                            log.write(b"disconnected\n")
                    continue
                connection, _ = key.fileobj.accept()
                with connection:
                    connection.settimeout(0.25)
                    with contextlib.suppress(OSError):
                        match_port = match_file and key.fileobj.getsockname()[1] == ports[1]
                        if match_port:
                            with connection.makefile("rb") as request:
                                line = request.readline(4096)
                                if line.startswith(b"GET /__pvp/match HTTP/"):
                                    while request.readline(4096) not in (b"", b"\r\n"):
                                        pass
                        else:
                            line = connection.recv(4096)
                        if match_port and line.startswith(b"GET /__pvp/match HTTP/"):
                            with Path(match_file + ".requests").open("ab") as requests:
                                requests.write(b"GET /__pvp/match\n")
                            body = Path(match_file).read_bytes()
                            if body == b"hang":
                                # Keep this connection open while the server continues checking its stop file.
                                hanging = stack.enter_context(connection.dup())
                                selector.register(hanging, selectors.EVENT_READ, "hung match")
                                with Path(match_file + ".hangs").open("ab") as log:
                                    log.write(b"hanging\n")
                                continue
                            headers = ("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                                       f"Cache-Control: no-store\r\nContent-Length: {len(body)}\r\n"
                                       "Connection: close\r\n\r\n")
                            connection.sendall(headers.encode("ascii") + body)
                        elif line:
                            connection.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n"
                                               b"Connection: close\r\n\r\nready")


def import_cards(install):
    """What the card importer prints and writes, with no network: three pages, then the manifest in the
    folder of the UTC day and "import: done". LAUNCHER_FIXTURE_IMPORT_PAGE_SECONDS paces the pages;
    LAUNCHER_FIXTURE_IMPORT_LINGER keeps the process running after "done", as the real one does while
    it closes its files. LAUNCHER_FIXTURE_IMPORT_PLAN names a JSON file read at each import: "pictures"
    downloads counted as the current importer prints them ("import: pictures N/M"), "pictureSeconds"
    apart; "quietSeconds" of silence after the pages, as the 0.2.9 runtime's importer downloads them."""
    pages, cards = 3, 4101
    pace = float(os.environ.get("LAUNCHER_FIXTURE_IMPORT_PAGE_SECONDS", "0.2"))
    plan = {}
    if os.environ.get("LAUNCHER_FIXTURE_IMPORT_PLAN"):
        with contextlib.suppress(OSError, ValueError):
            plan = json.loads(Path(os.environ["LAUNCHER_FIXTURE_IMPORT_PLAN"]).read_bytes())
    checkpoint = install / "data/import-cache/fixture-pages"
    done = 0
    if plan.get("resumePages"):
        checkpoint.parent.mkdir(parents=True, exist_ok=True)
        if checkpoint.is_file():
            done = int(checkpoint.read_text())
            print(f"import: reused {done} pages from an earlier import", flush=True)
        print(f"fixture: importer {os.getpid()}", flush=True)
    for page in range(done + 1, pages + 1):
        time.sleep(pace)
        if plan.get("resumePages"):
            temporary = checkpoint.with_suffix(".tmp")
            temporary.write_text(str(page))
            temporary.replace(checkpoint)
        print(f"import: page {page}/{pages}", flush=True)
    time.sleep(float(plan.get("quietSeconds", 0)))
    if "pictures" in plan:
        total = int(plan["pictures"])
        print(f"import: pictures 0/{total} 0 bytes", flush=True)
        for done in range(1, total + 1):
            time.sleep(float(plan.get("pictureSeconds", 0.05)))
            print(f"import: pictures {done}/{total} {done * 51200} bytes", flush=True)
    if plan.get("networkError"):
        print("import: network error: fixture connection failed", file=sys.stderr, flush=True)
        return 2
    finished = datetime.now(timezone.utc)
    day = finished.strftime("%Y-%m-%d")
    folder = install / "data/import-cache" / day
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "items-mlb_card.json").write_text(json.dumps({"items": [], "fixture": True}), encoding="utf-8")
    (folder / "manifest.json").write_text(json.dumps({
        "complete": True, "cards": cards, "date": day, "finished_utc": finished.isoformat(),
        "pages": pages, "source": "fixture"}), encoding="utf-8")
    print(f"import: done {cards} cards", flush=True)
    time.sleep(float(os.environ.get("LAUNCHER_FIXTURE_IMPORT_LINGER", "0")))
    return 0


def listing_sha256(root, paths):
    """The face import's listing digest: "<path>\t<sha256>\n" lines sorted by the path's bytes, hashed."""
    lines = "".join(f"{path}\t{hashlib.sha256((root / path).read_bytes()).hexdigest()}\n"
                    for path in sorted(paths, key=lambda path: path.encode("utf-8")))
    return hashlib.sha256(lines.encode("utf-8")).hexdigest()


def import_faces(base, update, out, server_version):
    """What olserver.py import-faces writes, with synthetic files: a heads folder, three rosters, pack.json
    and report.json, with "faces: copied N/M" lines and "faces: done". LAUNCHER_FIXTURE_FACES_PLAN names a
    JSON file: "refuse" writes report.json with that reason and exits 1; "seconds" paces the copies."""
    plan = {}
    if os.environ.get("LAUNCHER_FIXTURE_FACES_PLAN"):
        with contextlib.suppress(OSError, ValueError):
            plan = json.loads(Path(os.environ["LAUNCHER_FIXTURE_FACES_PLAN"]).read_bytes())
    if not out.is_dir() or any(out.iterdir()):
        sys.exit("faces: expected an empty output folder")
    if plan.get("refuse"):
        (out / "report.json").write_text(json.dumps({"version": 1, "ok": False, "reason": plan["refuse"]}), encoding="utf-8")
        return 1
    # The launcher passes the installed server part's version; it must match this part's manifest.
    script = Path(__file__).resolve()
    release = script.parents[1].name
    server_manifest = script.parents[3] / "manifests" / release / "server.json"
    if server_version != json.loads(server_manifest.read_bytes())["version"]:
        sys.exit("faces: expected --server-version with the installed server part's version")
    files = {
        "heads/NEW_ONE/NEW_ONE_HEAD.PS4": b"Synthetic new head\n",
        "heads/NEW_ONE/NEW_ONE_HAIR.PS4": b"Synthetic new hair\n",
        "heads/OLD_ONE/OLD_ONE_HEAD.PS4": b"Synthetic updated head\n",
        "rosters/PLAYERS.BIN": b"Synthetic players\n",
        "rosters/ROSTER.DAT": b"Synthetic roster\n",
        "rosters/ROSTER_LIVE.DAT": b"Synthetic live roster\n",
    }
    for index, (path, payload) in enumerate(files.items(), 1):
        time.sleep(float(plan.get("seconds", 0)))
        (out / path).parent.mkdir(parents=True, exist_ok=True)
        (out / path).write_bytes(payload)
        print(f"faces: copied {index}/{len(files)}", flush=True)
    rosters = ("PLAYERS.BIN", "ROSTER.DAT", "ROSTER_LIVE.DAT")
    (out / "pack.json").write_text(json.dumps({"name": "Faces from the 1.21 update", "files": [
        {"path": "PS4/CHARACTERS/HEADS", "source": "heads"},
        *({"path": f"FRONTEND/STATS/{name}", "source": f"rosters/{name}"} for name in rosters)]}), encoding="utf-8")
    report = {
        "version": 1,
        "inputs": {"base_eboot_sha256": hashlib.sha256((base / "eboot.bin").read_bytes()).hexdigest(),
                   "update_eboot_sha256": hashlib.sha256((update / "eboot.bin").read_bytes()).hexdigest(),
                   "server_version": server_version, "roster_source": "base"},
        "counts": {"updated": 1, "new_matched": 1, "new_skipped": 2, "files": len(files),
                   "bytes": sum(map(len, files.values()))},
        "new_heads": [{"stem": "NEW_ONE", "player_id": 1, "online_id": 2,
                       "files": ["heads/NEW_ONE/NEW_ONE_HAIR.PS4", "heads/NEW_ONE/NEW_ONE_HEAD.PS4"]}],
        "rosters_sha256": listing_sha256(out, [f"rosters/{name}" for name in rosters]),
        "pack_sha256": listing_sha256(out, [*files, "pack.json"]),
    }
    (out / "report.json").write_text(json.dumps(report), encoding="utf-8")
    print("faces: done", flush=True)
    return 0


def game_environment():
    keys = {"BB_MODS_MANIFEST"}
    if os.environ.get("LAUNCHER_FIXTURE_SHOW23_CONNECTED") == "1":
        keys.update(("BB_USER_NAME", "BB_LOCAL_ACCOUNT_ID"))
    return {key: value for key, value in os.environ.items()
            if key.upper().startswith(("SHOW23_", "SHOW24_")) or key in keys}


def started_with():
    """The command line after Python itself, and the names of inherited test and engine settings, for the
    records in LAUNCHER_FIXTURE_SERVER_OUTPUT (run) and LAUNCHER_FIXTURE_IMPORT_OUTPUT (import-cards)."""
    return {"command": sys.orig_argv[1:], "inherited": sorted(key for key in os.environ if key.upper().startswith(
        ("OLSERVER_", "SHAD_", "SHOW23_", "CARD_IMPORT_", "BB_")))}


def friend_runtime_env(install):
    """What olserver.py friend-runtime-env prints for the switch on. LAUNCHER_FIXTURE_ONLINE_OUTPUT records
    the command line and the game variables; a file named by LAUNCHER_FIXTURE_ONLINE_MODE_FILE that says
    "fail" makes it exit as the server does when it cannot configure the friend account."""
    output = os.environ.get("LAUNCHER_FIXTURE_ONLINE_OUTPUT")
    if output:
        record = {"argv": sys.argv[1:], "flags": sys.flags.dont_write_bytecode,
                  "environment": game_environment()}
        Path(output).write_text(json.dumps(record), encoding="utf-8")
    mode = os.environ.get("LAUNCHER_FIXTURE_ONLINE_MODE_FILE")
    if mode and Path(mode).read_text(encoding="ascii").strip() == "fail":
        sys.exit("cannot configure the friend runtime: fixture friend key unreadable")
    if (install / "data/games/CUSA35521/game.json").is_file():
        print("BB_LOCAL_ACCOUNT_ID=1234567")
        print(f"BB_USER_NAME={os.environ.get('BB_USER_NAME', 'ScoutLocal')}")
        return 0
    if not os.environ.get("SHOW24_PVP_SERVICE") or not (install / "data/games/CUSA43942/game.json").is_file():
        sys.exit("cannot configure the friend runtime: friend play needs SHOW24_PVP_SERVICE")
    print("BB_LOCAL_ACCOUNT_ID=1234567")
    print(f"BB_USER_NAME={os.environ.get('SHOW24_PVP_NAME', 'ScoutLocal')}")
    return 0


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("action", nargs="?", default="run")
    parser.add_argument("--install", type=Path)
    parser.add_argument("--launcher-result", type=Path)
    parser.add_argument("--pictures", action="store_true")
    parser.add_argument("--stop-file")
    parser.add_argument("--online", choices=("off",))
    parser.add_argument("--base", type=Path)
    parser.add_argument("--update", type=Path)
    parser.add_argument("--out", type=Path)
    parser.add_argument("--server-version")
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
    elif args.action == "import-cards" and args.install:
        if os.environ.get("LAUNCHER_FIXTURE_IMPORT_OUTPUT"):
            Path(os.environ["LAUNCHER_FIXTURE_IMPORT_OUTPUT"]).write_text(json.dumps(started_with()), encoding="utf-8")
        if os.environ.get("LAUNCHER_FIXTURE_IMPORT_TITLE") == "CUSA43942":
            if (not args.pictures or not (args.install / "data/games/CUSA43942/game.json").is_file()
                    or os.environ.get("SHOW24_BUILD") != "0100" or "SHOW24_BASE" in os.environ):
                sys.exit("import: expected the Show 24 install, build and --pictures")
        sys.exit(import_cards(args.install))
    elif args.action == "import-faces" and args.install and args.out:
        # As the real server: python -B -X utf8 -u, and the folders from the install's game record.
        if (os.environ.get("SHOW24_BUILD") != "0100" or "SHOW24_BASE" in os.environ or
                not sys.flags.dont_write_bytecode or not sys.flags.utf8_mode):
            sys.exit("faces: expected the Show 24 build and python -B -X utf8")
        record = json.loads((args.install / "data/games/CUSA43942/game.json").read_bytes())
        sys.exit(import_faces(Path(record["base"]["path"]), Path(record["update"]["path"]), args.out, args.server_version))
    elif args.action == "friend-runtime-env" and args.install:
        sys.exit(friend_runtime_env(args.install))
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
                      "environment": game_environment(), **started_with()}
            Path(output).write_text(json.dumps(record), encoding="utf-8")
        sys.exit(serve(host, ports, args.stop_file))
    else:
        parser.error("Expected gen-certs --install <path>, import-cards --install <path> or run.")


if __name__ == "__main__":
    main()
