"""Stand-in package command for the launcher's managed-install feature check."""

from contextlib import ExitStack
from datetime import datetime, timezone
import hashlib
import json
import msvcrt
import runpy
import shutil
import sys
from tempfile import TemporaryDirectory
import time
from pathlib import Path


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def write_json(path, value):
    temporary = path.with_suffix(".new")
    temporary.write_text(json.dumps(value), encoding="utf-8")
    temporary.replace(path)


def prepared_cache_inputs(dump, package, height):
    # Model the relinker's output. Its own bytes do not affect these images unless
    # the stand-in patch changes the emitted base image.
    patch = package / "patches/fixture-relink-output.json"
    base = b"fixture base executable" + (patch.read_bytes() if patch.is_file() else b"")
    images = {name: base + name.encode() for name in ("app.exe", "app-online.exe")}
    inputs = dict(images, **{"app0/eboot.bin": (dump / "eboot.bin").read_bytes()})
    libc = dump / "sce_module/libc.prx"
    if libc.is_file():
        inputs["app0/sce_module/libc.prx.guest.prx"] = libc.read_bytes()
    for path in (package / "runtime/libs").iterdir():
        if path.is_file() and path.suffix.lower() in (".prx", ".dll"):
            inputs[f"libs/{path.name}"] = path.read_bytes()
    prepared = dict(inputs)
    if height:
        for name, image in images.items():
            variant = f"{Path(name).stem}-{height}.exe"
            prepared[variant] = image + f": fixture render table {height}".encode()
    return inputs, prepared


def publish_switch(root, replacements, removals):
    # Keep both cache directories in the same switch as the fixture's prepared
    # files and selection. Restore them if a replacement fails.
    with TemporaryDirectory(dir=root, prefix=".fixture-switch-") as folder, ExitStack() as rollback:
        transaction = Path(folder)
        for index, path in enumerate(removals):
            if path.exists():
                backup = transaction / f"removed-{index}"
                path.replace(backup)
                rollback.callback(backup.replace, path)
        for index, (path, contents) in enumerate(replacements.items()):
            staged = transaction / f"new-{index}"
            staged.write_bytes(contents)
            path.parent.mkdir(parents=True, exist_ok=True)
            if path.exists():
                backup = transaction / f"old-{index}"
                shutil.copyfile(path, backup)
                staged.replace(path)
                rollback.callback(backup.replace, path)
            else:
                staged.replace(path)
                rollback.callback(path.unlink)
        rollback.pop_all()


def prepare():
    dump, run = (Path(arg).resolve() for arg in sys.argv[1:3])
    flags = sys.argv[3:]
    root = run.parent
    cache = Path(flags[flags.index("--import-cache") + 1]).resolve()
    assert run == root / "run" and cache == root / "import-cache"
    package = Path(__file__).resolve().parents[1]
    card_fixture = package / "tools/show26_card_checks.py"
    if card_fixture.is_file():
        control = dump.parent / "card-check.txt"
        if flags[-1] in ("--verify-cards", "--check-new-cards"):
            runpy.run_path(str(card_fixture))["run_check"](flags[-1], dump, run, flags)
        if "--fetch-card-art" in flags:
            mode = control.read_text(encoding="ascii")
            print("import: page 1/146", flush=True)
            if mode == "list-fail":
                sys.exit("Prepare failed: The website did not send its card list (error 503).")
            if mode == "stop-list":
                time.sleep(90)
            if mode == "stop-pictures":
                (cache / "cards/items-mlb_card.json").write_text("[1]", encoding="ascii")
                print("import: pictures 0/2 0 bytes", flush=True)
                time.sleep(90)
        if "--update-in-place" in flags and control.is_file() and control.read_text(encoding="ascii") == "textures":
            control.write_text("complete", encoding="ascii")
    manifest, sums = package / "show26-package.json", package / "SHA256SUMS.txt"
    version = json.loads(manifest.read_bytes())["version"]
    inputs = {"dump": str(dump), "title": "PPSA30630", "version": "01.018.000", "h2h": False}
    if (dump / "fixture-pipeline").exists():
        inputs["pipeline_sha256"] = sha(dump / "fixture-pipeline")
    inputs["dump_metadata"] = {"sce_sys/param.json": {"sha256": sha(dump / "sce_sys/param.json"),
        "acceptance": "accepted: sce_sys/param.json differs only in pubtools"}}
    if (dump / "eboot.bin").read_bytes() == b"refused executable":
        print(f"eboot.bin: expected SHA-256 {'a' * 64}, found SHA-256 {'b' * 64}", file=sys.stderr)
        sys.exit("Prepare failed: eboot.bin SHA-256 differs")
    key = hashlib.sha256((dump / "eboot.bin").read_bytes()).hexdigest()
    selection = root / "selection.json"
    stamp = run / "preview26.json"
    prior_stamp = json.loads(stamp.read_bytes()) if stamp.exists() else {}
    prior = prior_stamp.get("inputs", {})
    if "--render-height" in flags:
        height = int(flags[flags.index("--render-height") + 1])
        assert height in (0, 720, 900) and "--render-1080p" not in flags
    elif "--render-1080p" in flags:
        height = 1080
    elif "--no-render-1080p" in flags:
        height = 0
    else:
        height = 1080 if prior.get("render_1080p") else prior.get("render_height", 0)
    if height == 1080:
        inputs["render_1080p"] = True
    elif height:
        inputs["render_height"] = height
    if height:
        key = hashlib.sha256(f"{key}:{height}".encode()).hexdigest()
    if "--carry-check" not in flags and "--fetch-card-art" not in flags:
        root.mkdir(parents=True, exist_ok=True)
        write_json(root / "prepare-args.json", flags)
        if (root / "pause-prepare").exists():
            time.sleep(1.5)
    if "--carry-check" in flags or "--carry-from" in flags:
        old_run = Path(flags[flags.index("--carry-from") + 1])
        old_package = Path(flags[flags.index("--legacy-package") + 1])
        assert old_run.parent.parent == old_package and not selection.exists()
        legacy_version = json.loads((old_package / "show26-package.json").read_bytes())["version"]
        old_cache = old_package / "server/content/PPSA30630"
        picture = old_cache / "card-art/card.webp"
        assert picture.stat().st_nlink == (2 if legacy_version == "0.1.6-beta" else 1)
        assert sha(old_run / "_sd/save.dat") == hashlib.sha256(b"legacy save").hexdigest()
        if "--carry-check" in flags:
            assert not run.exists()
            return
        shutil.copytree(old_cache, cache)
        target = run / "_sd"
        target.mkdir(parents=True)
        shutil.copyfile(old_run / "_sd/save.dat", target / "save.dat")
        write_json(run / "carry-over.json", {"schema": 1, "result": "ok",
            "from_run": str(old_run.resolve()), "from_package_version": legacy_version, "to_package_version": version,
            "files": [{"path": "_sd/save.dat", "sha256": sha(target / "save.dat"), "size": 11}],
            "card_cache": {"pictures": {"files": 1}, "copied": 1}})
    if "--verify-only" in flags:
        assert json.loads(selection.read_bytes())["package"]["version"] == version
        assert json.loads(selection.read_bytes())["input_key"] == key
        return
    if "--fetch-card-art" in flags:
        current = json.loads(selection.read_bytes())
        assert current["package"]["version"] == version
        assert current["input_key"] == key
        (cache / "card-art").mkdir(exist_ok=True)
        (cache / "card-art/card.webp").write_bytes(b"cached artwork")
        cards = cache / "cards"
        cards.mkdir(exist_ok=True)
        (cards / "items-mlb_card.json").write_bytes(b"[]")
        write_json(cards / "manifest.json", {"fetched_utc": datetime.now(timezone.utc).isoformat(), "item_count": 3633})
        current["art_key"] = "a" * 64
        textures = cache / "textures" / current["art_key"]
        textures.mkdir(parents=True, exist_ok=True)
        (textures / "00000000000000000000000000000001.zip").write_bytes(b"cached texture")
        write_json(selection, current)
        print("import: done 3633 cards", flush=True)
        return
    assert "--update-in-place" in flags or "--carry-from" in flags
    cache_inputs, prepared = prepared_cache_inputs(dump, package, height)
    cache_hashes = {name: hashlib.sha256(contents).hexdigest() for name, contents in cache_inputs.items()}
    prepared_hashes = {name: hashlib.sha256(contents).hexdigest() for name, contents in prepared.items()}
    prior_files = prior_stamp.get("prepared_files", {})
    active_matches = all((run / name).is_file() and sha(run / name) == digest
                         for name, digest in prior_files.items())
    caches_compatible = active_matches and prior_stamp.get("cache_inputs") == cache_hashes
    run.mkdir(parents=True, exist_ok=True)
    cache.mkdir(parents=True, exist_ok=True)
    (root / ".install26.lock").touch()
    generation = root / "prepared" / key
    generation.mkdir(parents=True, exist_ok=True)
    removals = [run / name for name in prior_files.keys() - prepared.keys()]
    if selection.exists() and not caches_compatible:
        removals.extend((run / "_PipelineCache", run / "peer/_PipelineCache"))
    replacements = {run / name: contents for name, contents in prepared.items()
                    if prior_files.get(name) != prepared_hashes[name] or not active_matches}
    replacements[stamp] = json.dumps({"inputs": inputs, "cache_inputs": cache_hashes,
                                      "prepared_files": prepared_hashes}).encode() + b"\n"
    replacements[selection] = json.dumps({"schema": 1, "input_key": key,
        "inventory_sha256": hashlib.sha256(replacements[stamp]).hexdigest(),
        "package": {"version": version, "path": str(package), "manifest_sha256": sha(manifest),
                    "sums_sha256": sha(sums)}, "import_cache": str(cache), "art_key": None}).encode()
    publish_switch(root, replacements, removals)


if __name__ == "__main__":
    lock_path = Path(sys.argv[2]).resolve().parent / ".install26.lock"
    if lock_path.exists():
        with lock_path.open("r+b") as lock:
            try:
                msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
            except OSError:
                sys.exit(f"Prepare failed: already playing in {lock_path.parent}")
            prepare()
    else:
        prepare()
