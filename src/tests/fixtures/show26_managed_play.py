"""Publish a synthetic receipt without launching a game or server."""

import hashlib
import json
import os
import sys
import time
from datetime import datetime, timezone
from pathlib import Path

assert sys.argv[1] == "--run" and sys.argv[3] == "--import-cache"
run, cache = Path(sys.argv[2]).resolve(), Path(sys.argv[4]).resolve()
assert cache == run.parent / "import-cache"
package = Path(__file__).resolve().parents[1]
mode = sys.argv[-1]
assert mode in ("online", "offline")
assert os.environ["BB_USER_NAME"] == "Fixture_Player"
control = Path(os.environ["LAUNCHER_FIXTURE_SHOW26_PLAY"])
behavior = control.read_text()
if behavior == "fail":
    sys.exit("Play failed: stand-in stopped before readiness")
if behavior == "exit":
    sys.exit(0)
if behavior == "wait":
    time.sleep(30)
    sys.exit(1)
if sys.argv[5:6] == ["--ready-receipt"]:
    receipt = Path(sys.argv[6])
    assert not receipt.exists()
    manifest = (package / "show26-package.json").read_bytes()
    fingerprint = hashlib.sha256(manifest + (package / "SHA256SUMS.txt").read_bytes()).hexdigest()
    now = datetime.now(timezone.utc).isoformat()
    data = {"schema": 1, "set_version": json.loads(manifest)["version"], "package_fingerprint": fingerprint,
            "run": str(run), "mode": mode, "milestone": "interactive-title-menu",
            "started_at": now, "ready_at": now, "game_pid": os.getpid(),
            "server_pid": os.getpid() if mode == "online" else None}
    temporary = receipt.with_suffix(".tmp")
    temporary.write_text(json.dumps(data), encoding="utf-8")
    temporary.replace(receipt)
