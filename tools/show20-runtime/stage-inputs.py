"""Prepare Show 20 engine and server inputs for package-versioned.py --stage-only."""

import argparse
import csv
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
from zipfile import ZipFile


HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
sys.path.insert(0, str(HERE.parent))
from engine_notices import UTF8_VALIDITY_DLL, check_utf8_range_notice  # noqa: E402

SERVER_MODULES = (
    "server", "april_content", "card_import", "cards", "collection_content", "conquest", "cpu", "dd", "exchanges",
    "may_content", "moments", "moment_content", "pack_types", "progression", "protocol", "rosters", "shop", "showdown_entry",
    "topps_content",
)
# The progress saves every game's server shares, and starting over; servers from before them do not have these.
OPTIONAL_MODULES = ("progress_file", "start_over")
PREP_SCRIPTS = ("prepare.py", "link_modules.py", "link_libc.py", "content_profile.py")


def copy(source, target):
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, target)


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def dll_imports(executable, clang, overrides=None):
    """DLLs the executable needs. `overrides` maps lowercase DLL names to files used instead of
    MSYS2's (for example an own FFmpeg build); their own imports are followed the same way."""
    overrides = overrides or {}
    names = {}
    pending = [executable]
    system = Path(os.environ["SystemRoot"]) / "System32"
    while pending:
        image = pending.pop()
        report = subprocess.check_output([clang / "bin/llvm-readobj.exe", "--coff-imports", image], text=True)
        for name in re.findall(r"^\s*Name: (.*?\.dll)\s*$", report, re.M | re.I):
            dll = overrides.get(name.casefold(), clang / "bin" / name)
            if dll.is_file():
                key = name.casefold()
                if key not in names:
                    names[key] = dll
                    pending.append(dll)
            elif not (name.casefold().startswith(("api-ms-win-", "ext-ms-win-")) or (system / name).is_file()):
                raise ValueError(f"Unresolved import in {image.name}: {name}")
    return names


def package_files(msys, names):
    for database in sorted((msys / "var/lib/pacman/local").glob("mingw-w64-clang-x86_64-*")):
        files = (database / "files").read_text(encoding="utf-8").splitlines()
        dlls = [Path(name).name.casefold() for name in files if name.startswith("clang64/bin/")]
        selected = set(dlls) & names.keys()
        if not selected:
            continue
        metadata = (database / "desc").read_text(encoding="utf-8")
        license_names = metadata.split("%LICENSE%\n", 1)[1].split("\n\n", 1)[0].splitlines()
        licenses = [msys / name for name in files
                    if name.startswith("clang64/share/licenses/") and not name.endswith("/")]
        yield database.name, ", ".join(license_names), selected, licenses


FFMPEG_DLLS = ("avcodec-63.dll", "avformat-63.dll", "avutil-61.dll", "swresample-7.dll", "swscale-10.dll")


def msys2_name(database):
    """mingw-w64-clang-x86_64-ffmpeg-9.1-1 -> ffmpeg"""
    return re.sub(r"-[^-]+-[^-]+$", "", database.removeprefix("mingw-w64-clang-x86_64-"))


def stage_engine(engine, msys, target, ffmpeg=None, msys2_notices=None):
    """`ffmpeg`: folder with the five FFmpeg DLLs of an own build plus its notices in licenses/
    (used instead of MSYS2's ffmpeg). `msys2_notices`: folder with <package>/ licence files for
    MSYS2 packages that ship none. Every shipped DLL must end up with a notice."""
    clang = msys / "clang64"
    executable = engine / "out/bb-probe.exe"
    target.mkdir(parents=True)
    subprocess.run([clang / "bin/llvm-strip.exe", "--strip-debug", "-o", target / executable.name, executable],
                   check=True)
    copy(engine / "LICENSE", target / "LICENSE")
    copy(HERE / "prepare.py", target / "prepare.py")
    for name in PREP_SCRIPTS:
        copy(engine / "scripts" / name, target / "prep" / name)
    for name, contents in {
        "bbport.ini": "# Default engine settings. The engine supplies unset values.\nframe_gen=off\n",
        "input.ini": "# Default keyboard and controller bindings are supplied by the engine.\n",
    }.items():
        (target / name).write_bytes(contents.encode("ascii"))
    source = (HERE / "SOURCE.txt.in").read_text(encoding="ascii").format(
        year=20, tag="", base_reference="(commit f27ab5fc7a0e8a1f8b6026a00ca6161cfba7f090), whose")
    (target / "SOURCE.txt").write_bytes(source.encode("ascii"))
    notices = target / "licenses"
    for source in sorted((engine / "packaging/windows/licenses").glob("*.txt")):
        copy(source, notices / source.name)
    for folder in (engine / "gpu/third_party", engine / "third_party", engine / "gpu/shadps4"):
        components = (folder,) if folder.name == "shadps4" else sorted(folder.iterdir())
        for component in components:
            if component.is_dir():
                for source in sorted(component.glob("LICENSE*")):
                    if source.is_file():
                        copy(source, notices / component.name / source.name)
    overrides = {}
    if ffmpeg:
        for name in FFMPEG_DLLS:
            if not (ffmpeg / name).is_file():
                raise SystemExit(f"--ffmpeg folder lacks {name}")
            overrides[name] = ffmpeg / name
        own = sorted(path for path in (ffmpeg / "licenses").glob("*") if path.is_file())
        if not own:
            raise SystemExit("--ffmpeg folder has no licenses/ notices")
        for source in own:
            copy(source, notices / source.name)
    dlls = dll_imports(executable, clang, overrides)
    if ffmpeg:
        # The override only works when the engine links these exact names (FFmpeg major versions).
        unused = sorted(name for name in overrides if name not in dlls)
        if unused:
            raise SystemExit(f"--ffmpeg: the engine does not import {', '.join(unused)}; "
                             "it links a different FFmpeg version than the folder provides")
    dependency = {}
    missing_notices = []
    for key in overrides:
        if key in dlls:
            copy(dlls[key], target / dlls[key].name)
            dependency[dlls[key].name] = ("FFmpeg (own LGPL build, see licenses/FFMPEG-BUILD.txt)", "LGPL-2.1-or-later")
    for name, license_name, selected, licenses in package_files(msys, {k: v for k, v in dlls.items()
                                                                       if k not in overrides}):
        if ffmpeg and msys2_name(name) == "ffmpeg":
            raise SystemExit(f"--ffmpeg: MSYS2's {name} would still be shipped ({', '.join(sorted(selected))})")
        for key in sorted(selected):
            dll = dlls[key]
            copy(dll, target / dll.name)
            dependency[dll.name] = (name, license_name)
        for source in licenses:
            relative = source.relative_to(clang / "share/licenses")
            copy(source, notices / "msys2" / relative)
        if not licenses:
            supplied = msys2_notices / msys2_name(name) if msys2_notices else None
            texts = sorted(path for path in supplied.glob("*") if path.is_file()) if supplied else []
            for source in texts:
                copy(source, notices / "msys2" / msys2_name(name) / source.name)
            if not texts:
                missing_notices.append(f"{name}: {license_name} ({', '.join(sorted(selected))})")
    if len(dependency) != len(dlls):
        raise ValueError(f"Unknown DLL packages: {sorted(set(p.name for p in dlls.values()) - dependency.keys())}")
    files = {path.relative_to(target).as_posix(): path for path in sorted(target.rglob("*")) if path.is_file()}
    utf8_notice = check_utf8_range_notice(files)
    if missing_notices:
        searched = f"--msys2-notices searched {msys2_notices}" if msys2_notices else "no --msys2-notices folder given"
        raise SystemExit("Shipped DLLs without a licence notice (add them with --msys2-notices or"
                         f" replace the package; {searched}):\n  " + "\n  ".join(missing_notices))
    with (target / "MANIFEST.tsv").open("w", encoding="utf-8", newline="") as output:
        manifest = csv.writer(output, delimiter="\t", lineterminator="\n")
        manifest.writerow(("file", "sha256", "msys2_package", "license"))
        for name, file in files.items():
            default = ("", "see notice") if name.startswith("licenses/") else ("", "GPL-2.0-or-later")
            package, license_name = dependency.get(name, default)
            if name.casefold() == UTF8_VALIDITY_DLL:
                license_name = f"spdx:MIT ({utf8_notice})"
            manifest.writerow((name, digest(file), package, license_name))


def stage_server(server, server_license, python_zip, target):
    target.mkdir(parents=True)
    found = {path.stem for path in server.glob("*.py") if not path.name.startswith("test_")}
    unknown = found - set(SERVER_MODULES) - set(OPTIONAL_MODULES)
    if unknown:
        raise SystemExit(f"server modules missing from SERVER_MODULES: {sorted(unknown)}")
    for module in (*SERVER_MODULES, *(name for name in OPTIONAL_MODULES if name in found)):
        copy(server / f"{module}.py", target / f"{module}.py")
    copy(server_license, target / "LICENSE.txt")
    copy(HERE / "launcher_server.py", target / "launcher_server.py")
    python = target / "python"
    python.mkdir()
    with ZipFile(python_zip) as archive:
        if any(Path(name).name != name for name in archive.namelist()):
            raise ValueError("Expected a flat Windows embedded Python archive")
        archive.extractall(python)
    paths, = python.glob("python*._pth")
    paths.write_text(paths.read_text(encoding="ascii").rstrip() + "\n../vendor\n",
                     encoding="ascii", newline="\n")
    vendor = server / ".deps-3.23"
    for path in sorted((vendor / "Crypto").rglob("*")):
        relative = path.relative_to(vendor)
        if path.is_file() and path.suffix in {".py", ".pyd"} and "SelfTest" not in relative.parts:
            copy(path, target / "vendor" / relative)
    metadata, = vendor.glob("pycryptodome-*.dist-info")
    for name in ("AUTHORS.rst", "LICENSE.rst", "METADATA"):
        copy(metadata / name, target / "vendor" / metadata.name / name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("engine", "msys", "server", "server-license", "python-zip", "out"):
        parser.add_argument(f"--{name}", required=True, type=Path)
    parser.add_argument("--ffmpeg", type=Path, help="own FFmpeg build: the five DLLs and licenses/ notices")
    parser.add_argument("--msys2-notices", type=Path, help="<package>/ licence files for MSYS2 packages without any")
    args = parser.parse_args()
    args.out.mkdir()
    stage_engine(args.engine, args.msys, args.out / "engine", args.ffmpeg, args.msys2_notices)
    stage_server(args.server, args.server_license, args.python_zip, args.out / "server")


if __name__ == "__main__":
    main()
