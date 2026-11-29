"""Prepare the verified MLB The Show 20 (CUSA17357) 01.00 base with this package's preparation scripts.

    prepare.py <install> --launcher-result <data/logs/prepare-*.txt>   (what the launcher's Play runs)
    prepare.py <install> --check                                       (inputs and cache path, no writes)

It does what the engine's run.py does before a start: the boot image (prep/prepare.py), the linked
modules (prep/link_modules.py) and the content profile (prep/content_profile.py), from the game folder
recorded in data/games/CUSA17357/game.json. The result goes to data/engine-cache/CUSA17357/<key>/,
which is kept until the game files or the scripts change; the key is written to the result file.
Trophies are not prepared (this package carries no trophy reader); the engine runs without them.
"""

import argparse
from contextlib import contextmanager
import hashlib
import importlib.util
import json
import msvcrt
from pathlib import Path
import shutil
import subprocess
import sys
import time


TITLE = "CUSA17357"
VERSION = "1.00"
APP_VER = "01.00"
# The 01.00 eboot.bin the engine's local service supports (the launcher's Show 20 descriptor).
EB_SIZE = 32_345_058
EB_SHA = "ee76d99e1840575e262127ece75eba82e09ad375ee67256821c2c71bfaf8d38d"
PREPARATION_VERSION = "v1"
PACKAGE = Path(__file__).resolve().parent
PREP = PACKAGE / "prep"
SCRIPTS = ("prepare.py", "link_modules.py", "link_libc.py", "content_profile.py")
MODULES = ("sce_module/libc.prx", "sce_module/libSceFios2.prx")
OPTIONAL_MODULES = ("PS4/ffmpeg.prx",)


def read_json(path):
    with path.open(encoding="utf-8") as stream:
        return json.load(stream)


def sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def signature(path, expected):
    with path.open("rb") as stream:
        return stream.read(len(expected)) == expected


def local_folder(value):
    if not isinstance(value, str):
        raise ValueError("Expected an absolute local game folder in game.json")
    path = Path(value)
    if not path.is_absolute() or len(path.drive) != 2:
        raise ValueError("Expected an absolute local game folder in game.json")
    folder = path.resolve(strict=True)
    if len(folder.drive) != 2 or not folder.is_dir():
        raise ValueError(f"Expected a local game folder: {folder}")
    return folder


def within(root, relative):
    path = root / relative
    if not path.resolve().is_relative_to(root):
        raise ValueError(f"Path resolves outside {root}: {path}")
    return path


def read_sfo(path):
    spec = importlib.util.spec_from_file_location("_engine_prepare", PREP / "prepare.py")
    upstream = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(upstream)
    return upstream.sfo(path.read_bytes())


def check_install(install):
    install = install.resolve(strict=True)
    record = read_json(within(install, f"data/games/{TITLE}/game.json"))
    if not isinstance(record, dict) or type(record.get("schema")) is not int or record["schema"] != 1:
        raise ValueError("Expected game.json schema 1")
    base = record.get("base")
    if record.get("title_id") != TITLE or not isinstance(base, dict) or base.get("version") != VERSION:
        raise ValueError(f"Expected {TITLE} {VERSION} in game.json")
    app0 = local_folder(base.get("path"))
    metadata = read_sfo(app0 / "sce_sys/param.sfo")
    if metadata.get("TITLE_ID") != TITLE or metadata.get("APP_VER") != APP_VER:
        raise ValueError(f"Expected {TITLE} APP_VER {APP_VER} in param.sfo")
    eboot = app0 / "eboot.bin"
    if eboot.stat().st_size != EB_SIZE or sha256(eboot) != EB_SHA:
        raise ValueError(f"Unsupported eboot.bin size or SHA-256. The supported {APP_VER} base is required.")
    return install, app0


def preparation_plan(install):
    install, app0 = check_install(install)
    inputs = {"eboot.bin": EB_SHA, "sce_sys/param.sfo": sha256(app0 / "sce_sys/param.sfo")}
    inputs.update({name: sha256(app0 / name) for name in MODULES})
    inputs.update({name: sha256(app0 / name) for name in OPTIONAL_MODULES if (app0 / name).is_file()})
    scripts = {name: sha256(PREP / name) for name in SCRIPTS}
    scripts["launcher/prepare.py"] = sha256(Path(__file__))
    recipe = {"version": PREPARATION_VERSION, "game": inputs, "scripts": scripts}
    fingerprint = hashlib.sha256(json.dumps(recipe, sort_keys=True).encode("utf-8")).hexdigest()
    cache = within(install, f"data/engine-cache/{TITLE}/{PREPARATION_VERSION}-{EB_SHA}-{fingerprint[:16]}")
    return install, app0, recipe, cache


def verify_outputs(folder):
    names = ("boot-linked.bin", "analysis.json", "content.bin", "content-profile.json", "link.json")
    boot, analysis, content, profile, link = (folder / name for name in names)
    info = read_json(analysis)
    profile_info = read_json(profile)
    read_json(link)
    if (info.get("source_sha256") != EB_SHA or info.get("source_bytes") != EB_SIZE or
            profile_info.get("title_id") != TITLE or profile_info.get("sku") != "full" or
            not signature(boot, b"BBPROBE5") or boot.stat().st_size <= EB_SIZE or
            not signature(content, b"BBCONT01") or content.stat().st_size != 28):
        raise ValueError(f"Invalid preparation outputs in {folder}")
    return {name: sha256(folder / name) for name in names}


def valid_cache(folder, recipe):
    try:
        stamp = read_json(folder / "cache.json")
        return stamp["inputs"] == recipe and stamp["outputs"] == verify_outputs(folder)
    except (OSError, ValueError, KeyError, TypeError, AttributeError):
        return False


@contextmanager
def cache_lock(parent):
    # Windows byte-range locks are released by the OS if preparation is interrupted.
    with (parent / ".prepare.lock").open("a+b") as stream:
        deadline = time.monotonic() + 300
        while True:
            stream.seek(0)
            try:
                msvcrt.locking(stream.fileno(), msvcrt.LK_NBLCK, 1)
                break
            except OSError:
                if time.monotonic() >= deadline:
                    raise TimeoutError(f"Another process is preparing {parent}") from None
                time.sleep(0.25)
        try:
            yield
        finally:
            stream.seek(0)
            msvcrt.locking(stream.fileno(), msvcrt.LK_UNLCK, 1)


def run_script(script, app0, out, *extra):
    # Embedded Python's ._pth does not include the script directory: add only prep/ for the imports.
    runner = (
        "import pathlib, runpy, sys; sys.argv.pop(0); "
        "sys.path.insert(0, str(pathlib.Path(sys.argv[0]).parent)); "
        "runpy.run_path(sys.argv[0], run_name='__main__')"
    )
    subprocess.run(
        [sys.executable, "-B", "-X", "utf8", "-c", runner, str(script), str(app0), "--out", str(out), *extra],
        cwd=out.parent, check=True,
    )


def prepare(install):
    install, app0, recipe, cache = preparation_plan(install)
    temp = cache.parent / ".prepare-launcher"
    if not temp.exists() and valid_cache(cache, recipe):
        print(f"Cache hit: {cache}")
        return cache
    cache.parent.mkdir(parents=True, exist_ok=True)
    with cache_lock(cache.parent):
        # The launcher stops the full process tree. Recover staging left by a cancelled run.
        if temp.exists():
            shutil.rmtree(temp)
        if valid_cache(cache, recipe):
            print(f"Cache hit: {cache}")
            return cache
        temp.mkdir()
        try:
            out = temp / "payload"
            print("Preparing the base executable", flush=True)
            run_script(PREP / "prepare.py", app0, out, "--exe", "eboot.bin")
            print("Linking game modules", flush=True)
            run_script(PREP / "link_modules.py", app0, out, "--exe", "eboot.bin")
            print("Preparing the content profile", flush=True)
            run_script(PREP / "content_profile.py", app0, out, "--sku", "full")
            for name in ("boot.bin", "entry.bin", "eboot.elf"):
                (out / name).unlink()
            if preparation_plan(install)[2:] != (recipe, cache):
                raise ValueError("Preparation inputs changed while generating the cache")
            stamp = {"inputs": recipe, "outputs": verify_outputs(out)}
            (out / "cache.json").write_text(json.dumps(stamp, indent=2) + "\n", encoding="utf-8")
            previous = temp / "previous"
            if cache.exists():
                cache.rename(previous)
            try:
                out.rename(cache)
            except OSError:
                if previous.exists():
                    previous.rename(cache)
                raise
        finally:
            shutil.rmtree(temp)
    print(f"Prepared: {cache}")
    return cache


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("install", type=Path)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--check", action="store_true", help="Validate inputs and report the cache path without writes")
    mode.add_argument("--launcher-result", type=Path, help="Prepare and write the cache key to a new result file")
    args = parser.parse_args()
    try:
        if args.check:
            *_, recipe, cache = preparation_plan(args.install)
            print(f"{'Cache hit' if valid_cache(cache, recipe) else 'Would prepare'}: {cache}")
        else:
            result = args.launcher_result
            logs = within(args.install.resolve(strict=True), "data/logs")
            if result.parent.resolve(strict=True) != logs or result.suffix != ".txt":
                raise ValueError("The result must be a .txt file in the install's log directory")
            with result.open("x", encoding="ascii") as stream:
                stream.write(prepare(args.install).name)
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        parser.exit(1, f"engine prepare: {exc}\n")


if __name__ == "__main__":
    # The SFO reader is loaded from prep/ and must not write bytecode into the read-only package.
    sys.dont_write_bytecode = True
    main()
