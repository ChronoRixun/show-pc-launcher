"""Stand-in for the Show 20 server's standalone card importer."""

from datetime import datetime, timezone
import json
import os
from pathlib import Path
import subprocess
import sys
import time


def progress(step, done, total, eta, failed=0):
    print(f"import: page {done + failed}/{total}", flush=True)
    print("progress: " + json.dumps({"step": step, "done": done, "total": total, "failed": failed,
                                     "eta_s": eta, "elapsed_s": done}, separators=(",", ":")), flush=True)


def replay(step, count, total):
    if count:
        print(f"import: reused {count} pages from an earlier import", flush=True)
    for page in range(1, count + 1):
        progress(step, page, total, None)


def finish(install, step, done, total, count, *, code=0, write_record=True):
    if done < total:
        print(f"import: {done} of {total} {step} pages done, run again to get the rest", flush=True)
    if code == 0 and write_record:
        publish_manifest(install, step, count, total - done, total)
    print(f"import: done {count} {step}", flush=True)
    return code


def publish_manifest(install, step, count, missing, total):
    finished = datetime.now(timezone.utc)
    day = finished.date().isoformat()
    cache = install / "data/import-cache"
    folder = cache / "ratings" / day if step == "ratings" else cache / day
    folder.mkdir(parents=True, exist_ok=True)
    temporary = folder / "manifest.tmp"
    manifest = {"complete": True, step: count, "date": day, "finished_utc": finished.isoformat(),
                "missing": missing, "records": count, "pages": total, "partial": bool(missing),
                "records_file": "fixture-records.json", "source": "fixture"}
    if step == "cards":
        manifest["cards_by_version"] = {"1.00": count, "1.08": count}
    temporary.write_text(json.dumps(manifest), encoding="utf-8")
    for attempt in range(20):  # refused while the launcher's status check has the old one open, as in the real importer
        try:
            os.replace(temporary, folder / "manifest.json")
            break
        except PermissionError:
            if attempt == 19:
                raise
            time.sleep(.1)


def import_ratings(install):
    mode = (install / "fixture-ratings-mode.txt").read_text().strip()
    print(f"fixture: importer {os.getpid()}", flush=True)
    total = 464
    if mode == "no-record":
        return finish(install, "ratings", total, total, total, write_record=False)
    saved = install / "data/import-cache/showzone-live-pages/fixture-count.txt"
    saved.parent.mkdir(parents=True, exist_ok=True)
    cached = int(saved.read_text()) if saved.is_file() else 0
    replay("ratings", cached, total)
    for page in range(cached + 1, 28):
        progress("ratings", page, total, 931)
    done = max(cached, 27)
    temporary = saved.with_suffix(".tmp")
    temporary.write_text(str(done))
    os.replace(temporary, saved)
    if mode == "pause":
        while not (install / "fixture-next-rating.txt").is_file():
            time.sleep(0.05)
        temporary.write_text(str(done + 1))
        os.replace(temporary, saved)
        progress("ratings", done + 1, total, 931)
        time.sleep(60)
    if mode == "network":
        progress("ratings", done, total, None, failed=1)
        return finish(install, "ratings", done, total, done, code=2)
    assert mode == "complete"
    for page in range(done + 1, total):
        progress("ratings", page, total, total - page)
    progress("ratings", total - 1, total, 0, failed=1)
    return finish(install, "ratings", total - 1, total, total - 1)


def main():
    assert Path.cwd() == Path(__file__).resolve().parent
    assert not sys.stdin.read(1)
    assert sys.argv[2] == "--install"
    install = Path(sys.argv[3])
    assert sys.argv[4:] in ([], ["--pictures"])
    if sys.argv[1] == "import-ratings":
        return import_ratings(install)
    assert sys.argv[1] == "import-cards"
    mode = (install / "fixture-card-mode.txt").read_text().strip()
    total = 360
    replay("cards", 100, total)
    if mode == "cancel":
        child = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(60)"],
                                 creationflags=subprocess.CREATE_NO_WINDOW)
        print(f"fixture: child {child.pid}", flush=True)
        time.sleep(1)
        progress("cards", 101, total, 1295)
        time.sleep(1)
        progress("cards", 102, total, 1290)
        time.sleep(60)
    if mode == "network":
        print("import: network error: fixture", file=sys.stderr, flush=True)
        progress("cards", 100, total, None, failed=1)
        return finish(install, "cards", 100, total, 100, code=2)
    assert mode == "complete"
    for page in range(101, total):
        progress("cards", page, total, total - page)
    progress("cards", total - 1, total, 0, failed=1)
    return finish(install, "cards", total - 1, total, 3800)


if __name__ == "__main__":
    sys.exit(main())
