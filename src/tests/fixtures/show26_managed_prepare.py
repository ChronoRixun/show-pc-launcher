"""Stand-in package command for the launcher's managed-install feature check."""

import hashlib
import json
import shutil
import sys
from pathlib import Path


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def write_json(path, value):
    temporary = path.with_suffix(".new")
    temporary.write_text(json.dumps(value), encoding="utf-8")
    temporary.replace(path)


def main():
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
        return
    if "--fetch-card-art" in flags:
        assert json.loads(selection.read_bytes())["package"]["version"] == version
        (cache / "card-art").mkdir(exist_ok=True)
        (cache / "card-art/card.webp").write_bytes(b"cached artwork")
        print("import: done 1 cards", flush=True)
        return
    assert "--update-in-place" in flags or "--carry-from" in flags
    old = json.loads(selection.read_bytes()) if selection.exists() else {}
    run.mkdir(parents=True, exist_ok=True)
    cache.mkdir(parents=True, exist_ok=True)
    (root / ".install26.lock").touch()
    if old.get("package", {}).get("version") != version:
        for shaders in (run / "_PipelineCache", run / "peer/_PipelineCache"):
            if shaders.exists():
                shutil.rmtree(shaders)
    generation = root / "prepared" / key
    generation.mkdir(parents=True, exist_ok=True)
    write_json(run / "preview26.json", {"inputs": inputs})
    write_json(selection, {"schema": 1, "input_key": key, "inventory_sha256": sha(run / "preview26.json"),
        "package": {"version": version, "path": str(package), "manifest_sha256": sha(manifest),
                    "sums_sha256": sha(sums)}, "import_cache": str(cache), "art_key": None})


if __name__ == "__main__":
    main()
