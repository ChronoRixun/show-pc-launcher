"""Synthetic card commands for the managed launcher fixture."""

import json
from pathlib import Path
import sys
import time


def run_check(action, dump, run, flags):
    assert len(flags) == 3 and flags[0] == "--import-cache"
    assert Path(flags[1]) == run.parent / "import-cache" and run.name == "run"
    mode = (dump.parent / "card-check.txt").read_text(encoding="ascii")
    if mode in ("hang", "cancel"):
        time.sleep(90)
    if mode == "error":
        sys.exit(1)
    date = "2026-12-21T08:00:00+00:00"
    if action == "--check-new-cards":
        new = 16 if mode == "new" else 0
        print(json.dumps(dict(schema=1, local_cards=42, remote_cards=42 + new, new_cards=new,
                              local_list_date=date, series_changed=False)))
        sys.exit(3 if new else 0)
    print("verify: card list", flush=True)
    print("verify: pictures 1/20", flush=True)
    list_status = "missing" if mode == "list-missing" else "ok"
    missing = 12 if mode == "missing-many" else 1 if mode in ("missing", "mixed") else 201 if mode == "truncated" else 0
    damaged = int(mode in ("damaged", "mixed"))
    total = 0 if list_status == "missing" else max(20, missing)
    prepared = None if total == 0 else "damaged" if mode in ("textures", "mixed") else "ok"
    items = [{"card": f"<b>Fixture {i + 1}</b>", "state": "missing"} for i in range(min(missing, 200))]
    if damaged:
        items.append({"card": "Fixture damaged", "state": "damaged"})
    check = dict(schema=2 if mode == "schema" else 1, list=list_status, list_date=date if total else None,
                 cards=max(42, total) if total else 0, prepared=prepared, items=items,
                 pictures=dict(needed=total, present=total - missing - damaged, missing=missing, damaged=damaged))
    if mode == "truncated":
        check["items_truncated"] = True
    if mode == "oversize":
        check["padding"] = "x" * (64 * 1024)
    print(json.dumps(check))
    if mode == "garbage":
        print("unrecognized last line")
    if mode == "blank":
        print()
    sys.exit(3 if missing or damaged or list_status != "ok" or prepared == "damaged" or mode == "wrong-exit" else 0)
