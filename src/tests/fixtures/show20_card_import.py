"""Stand-in for the Show 20 server's standalone card importer."""

from datetime import datetime, timezone
import json
import os
from pathlib import Path
import subprocess
import sys
import time


def progress(step, done, total, eta):
    print("progress: " + json.dumps({"step": step, "done": done, "total": total, "failed": 0,
                                     "eta_s": eta, "elapsed_s": done}), flush=True)


def publish_manifest(install, count_field, count, *, ratings=False):
    finished = datetime.now(timezone.utc)
    day = finished.date().isoformat()
    cache = install / "data/import-cache"
    folder = cache / "ratings" / day if ratings else cache / day
    folder.mkdir(parents=True, exist_ok=True)
    temporary = folder / "manifest.tmp"
    temporary.write_text(json.dumps({"complete": True, count_field: count, "date": day,
                                     "finished_utc": finished.isoformat()}), encoding="utf-8")
    os.replace(temporary, folder / "manifest.json")


def import_ratings(install):
    mode = (install / "fixture-ratings-mode.txt").read_text().strip()
    print(f"fixture: importer {os.getpid()}", flush=True)
    saved = install / "data/import-cache/ratings/pages.txt"
    saved.parent.mkdir(parents=True, exist_ok=True)
    if saved.is_file():
        print(f"import: reused {saved.read_text()} ratings pages", flush=True)
    else:
        saved.write_text("27")
    progress("ratings", 27, 470, 931)
    if mode == "pause":
        time.sleep(60)
    if mode == "network":
        return 2
    assert mode in {"complete", "no-record"}
    progress("ratings", 470, 470, 0)
    if mode == "complete":
        publish_manifest(install, "ratings", 1700, ratings=True)
    print("import: done 1700 ratings", flush=True)
    return 0


def main():
    assert Path.cwd() == Path(__file__).resolve().parent
    assert not sys.stdin.read(1)
    assert sys.argv[2] == "--install"
    install = Path(sys.argv[3])
    if sys.argv[1] == "import-ratings":
        assert len(sys.argv) == 4
        return import_ratings(install)
    assert sys.argv[1] == "import-cards" and sys.argv[4:] == ["--pictures"]
    mode = (install / "fixture-card-mode.txt").read_text().strip()
    print("import: reused 100 pages from an earlier import", flush=True)
    for page in range(1, 101):
        print(f"import: page {page}/380", flush=True)
        progress("cards", page, 380, (380 - page) * 5)
    if mode == "cancel":
        child = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(60)"],
                                 creationflags=subprocess.CREATE_NO_WINDOW)
        print(f"fixture: child {child.pid}", flush=True)
        time.sleep(1)
        print("import: page 101/380", flush=True)
        progress("cards", 101, 380, 1395)
        time.sleep(1)
        print("import: page 102/380", flush=True)
        progress("cards", 102, 380, 1390)
        time.sleep(60)
    if mode == "network":
        print("import: network error: fixture", file=sys.stderr, flush=True)
        return 2
    assert mode == "complete"
    print("import: page 380/380", flush=True)
    progress("cards", 380, 380, 0)
    publish_manifest(install, "cards", 3800)
    print("import: done 3800 cards", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
