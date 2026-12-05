"""Stand-in package command for the launcher's managed-install feature check."""

import hashlib
import json
import msvcrt
import shutil
import sys
import time
from pathlib import Path


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def write_json(path, value):
    temporary = path.with_suffix(".new")
    temporary.write_text(json.dumps(value), encoding="utf-8")
    temporary.replace(path)


def prepare():
    dump, run = (Path(arg).resolve() for arg in sys.argv[1:3])
    flags = sys.argv[3:]
    root = run.parent
    cache = Path(flags[flags.index("--import-cache") + 1]).resolve()
    assert run == root / "run" and cache == root / "import-cache"
    package = Path(__file__).resolve().parents[1]
    manifest, sums = package / "show26-package.json", package / "SHA256SUMS.txt"
    version = json.loads(manifest.read_bytes())["version"]
    inputs = {"dump": str(dump), "title": "PPSA30630", "version": "01.018.000", "h2h": False}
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
        assert json.loads(selection.read_bytes())["package"]["version"] == version
        (cache / "card-art").mkdir(exist_ok=True)
        (cache / "card-art/card.webp").write_bytes(b"cached artwork")
        print("import: done 1 cards", flush=True)
        return
    assert "--update-in-place" in flags or "--carry-from" in flags
    old = json.loads(selection.read_bytes()) if selection.exists() else {}
    runtime = package / "runtime"
    runtime_files = [runtime / "relinker.exe"]
    runtime_files.extend(path for path in (runtime / "libs").glob("*") if path.is_file())
    runtime_hashes = {path.relative_to(runtime).as_posix(): sha(path) for path in runtime_files}
    run.mkdir(parents=True, exist_ok=True)
    cache.mkdir(parents=True, exist_ok=True)
    (root / ".install26.lock").touch()
    # The fixture uses its dump/render key for the prepared images and hashes the stand-in runtime files.
    if old and (old["input_key"] != key or prior_stamp.get("runtime_hashes") != runtime_hashes):
        for shaders in (run / "_PipelineCache", run / "peer/_PipelineCache"):
            if shaders.exists():
                shutil.rmtree(shaders)
    generation = root / "prepared" / key
    generation.mkdir(parents=True, exist_ok=True)
    write_json(stamp, {"inputs": inputs, "runtime_hashes": runtime_hashes})
    write_json(selection, {"schema": 1, "input_key": key, "inventory_sha256": sha(run / "preview26.json"),
        "package": {"version": version, "path": str(package), "manifest_sha256": sha(manifest),
                    "sums_sha256": sha(sums)}, "import_cache": str(cache), "art_key": None})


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
