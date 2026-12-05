"""Stand-in for the Show 20 server's standalone card importer."""

from datetime import datetime, timezone
import json
import os
from pathlib import Path
import subprocess
import sys
import time


def main():
    assert sys.argv[1:3] == ["import-cards", "--install"] and sys.argv[4:] == ["--pictures"]
    assert Path.cwd() == Path(__file__).resolve().parent
    assert not sys.stdin.read(1)
    install = Path(sys.argv[3])
    mode = (install / "fixture-card-mode.txt").read_text().strip()
    print("import: reused 100 pages from an earlier import", flush=True)
    for page in range(1, 101):
        print(f"import: page {page}/380", flush=True)
    if mode == "cancel":
        child = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(60)"],
                                 creationflags=subprocess.CREATE_NO_WINDOW)
        print(f"fixture: child {child.pid}", flush=True)
        time.sleep(1)
        print("import: page 101/380", flush=True)
        time.sleep(1)
        print("import: page 102/380", flush=True)
        time.sleep(60)
    if mode == "network":
        print("import: network error: fixture", file=sys.stderr, flush=True)
        return 2
    assert mode == "complete"
    print("import: page 380/380", flush=True)
    finished = datetime.now(timezone.utc)
    day = finished.date().isoformat()
    folder = install / "data/import-cache" / day
    folder.mkdir(parents=True, exist_ok=True)
    temporary = folder / "manifest.tmp"
    temporary.write_text(json.dumps({"complete": True, "cards": 3800, "date": day,
                                     "finished_utc": finished.isoformat()}), encoding="utf-8")
    os.replace(temporary, folder / "manifest.json")
    print("import: done 3800 cards", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
