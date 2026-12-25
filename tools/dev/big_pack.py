"""Make a mod pack with one file over 4 GiB, as a folder and as ZIPs from different programs.

    python tools/dev/big_pack.py FOLDER [--bytes N]
    set LAUNCHER_TEST_BIG_PACKS=FOLDER, then run show-pc-tests.exe --filter mod_pack_real_files_over_4_gib

FOLDER must not exist yet and needs about 25 GB; the test needs another 6 GB there. Everything is made up.
The default size is the one of Show 26's largest sound file.
"""

import argparse
import json
from pathlib import Path
import random
import shutil
import subprocess
import time
import zipfile

SIZE = 5_109_214_208


def write_file(path, size):
    """Data that packs to roughly half: a random megabyte, then its first half repeated with a counter."""
    block = random.Random(26).randbytes(1 << 20)
    with open(path, "wb") as sink:
        for number in range((size + (1 << 20) - 1) >> 20):
            half = number.to_bytes(8, "little") + block[8:1 << 19]
            sink.write((half + bytes(1 << 19))[: size - (number << 20)])


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("folder", type=Path)
    parser.add_argument("--bytes", type=int, default=SIZE)
    args = parser.parse_args()
    pack = args.folder / "Big"
    pack.mkdir(parents=True)
    (pack / "pack.json").write_text(json.dumps({"game": "show26", "files": [{"path": "data/big.dat", "source": "one.dat"}]}), encoding="utf-8")
    write_file(pack / "one.dat", args.bytes)
    for name, method in (("python-stored", zipfile.ZIP_STORED), ("python-deflated", zipfile.ZIP_DEFLATED)):
        started = time.monotonic()
        with zipfile.ZipFile(args.folder / f"{name}.zip", "w", method, compresslevel=1) as archive:
            for file in sorted(pack.iterdir()):
                archive.write(file, f"Big/{file.name}")
        print(f"{name}.zip {(args.folder / f'{name}.zip').stat().st_size} bytes, {time.monotonic() - started:.0f} s", flush=True)
    seven = shutil.which("7z") or next((path for path in (r"C:\Program Files\7-Zip\7z.exe",) if Path(path).exists()), None)
    commands = {"windows-tar": [r"C:\Windows\System32\tar.exe", "-a", "-cf", "windows-tar.zip", "Big"]}
    if seven:
        commands["7zip-stored"] = [seven, "a", "-tzip", "-mx0", "-bso0", "-bsp0", "7zip-stored.zip", "Big"]
        commands["7zip-deflated"] = [seven, "a", "-tzip", "-mx1", "-bso0", "-bsp0", "7zip-deflated.zip", "Big"]
    for name, command in commands.items():
        started = time.monotonic()
        code = subprocess.run(command, cwd=args.folder, check=False).returncode
        file = args.folder / f"{name}.zip"
        print(f"{name}.zip exit {code}, {file.stat().st_size if file.exists() else 0} bytes, {time.monotonic() - started:.0f} s", flush=True)


if __name__ == "__main__":
    main()
