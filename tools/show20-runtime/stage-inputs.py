"""Prepare Show 20 engine and server inputs for package-versioned.py --stage-only."""

import argparse
import csv
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
from zipfile import ZipFile


HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
SERVER_MODULES = (
    "server", "april_content", "card_import", "cards", "collection_content", "conquest", "cpu", "dd", "exchanges",
    "may_content", "moments", "moment_content", "pack_types", "progression", "protocol", "rosters", "shop", "showdown_entry",
    "topps_content",
)
PREP_SCRIPTS = ("prepare.py", "link_modules.py", "link_libc.py", "content_profile.py")


def copy(source, target):
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, target)


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def dll_imports(executable, clang):
    names = {}
    pending = [executable]
    system = Path(os.environ["SystemRoot"]) / "System32"
    while pending:
        image = pending.pop()
        report = subprocess.check_output([clang / "bin/llvm-readobj.exe", "--coff-imports", image], text=True)
        for name in re.findall(r"^\s*Name: (.*?\.dll)\s*$", report, re.M | re.I):
            dll = clang / "bin" / name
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


def stage_engine(engine, msys, target):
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
    (target / "SOURCE.txt").write_bytes(
        b"Show 20 engine source\n"
        b"https://github.com/ChronoRixun/show20-pc\n"
        b"The engine/BASE file and engine/patches/ series identify the base and changes.\n"
        b"engine/build.sh applies the changes and builds the engine.\n"
        b"The base is tag show23-0.2.0 of https://github.com/ChronoRixun/show24-pc\n"
        b"(commit f27ab5fc7a0e8a1f8b6026a00ca6161cfba7f090), whose LICENSE holds the GPL text.\n"
        b"See MANIFEST.tsv for the MSYS2 runtime dependencies and their versions.\n"
    )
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
    dlls = dll_imports(executable, clang)
    dependency = {}
    missing_notices = []
    for name, license_name, selected, licenses in package_files(msys, dlls):
        for key in sorted(selected):
            dll = dlls[key]
            copy(dll, target / dll.name)
            dependency[dll.name] = (name, license_name)
        for source in licenses:
            relative = source.relative_to(clang / "share/licenses")
            copy(source, notices / "msys2" / relative)
        if not licenses:
            missing_notices.append(f"{name}: {license_name}")
    if len(dependency) != len(dlls):
        raise ValueError(f"Unknown DLL packages: {sorted(set(p.name for p in dlls.values()) - dependency.keys())}")
    if missing_notices:
        copy(REPO / "LICENSE", notices / "GPL-3.0.txt")
        (notices / "msys2-packages-without-notice.txt").write_text(
            "The installed MSYS2 packages below declare these licences in their package metadata.\n"
            "Collect the corresponding upstream notices before distribution.\n\n"
            + "\n".join(missing_notices) + "\n", encoding="utf-8", newline="\n"
        )
    files = sorted(path for path in target.rglob("*") if path.is_file())
    with (target / "MANIFEST.tsv").open("w", encoding="utf-8", newline="") as output:
        manifest = csv.writer(output, delimiter="\t", lineterminator="\n")
        manifest.writerow(("file", "sha256", "msys2_package", "license"))
        for file in files:
            name = file.relative_to(target).as_posix()
            default = ("", "see notice") if name.startswith("licenses/") else ("", "GPL-2.0-or-later")
            manifest.writerow((name, digest(file), *dependency.get(name, default)))


def stage_server(server, server_license, python_zip, target):
    target.mkdir(parents=True)
    found = {path.stem for path in server.glob("*.py") if not path.name.startswith("test_")}
    if found - set(SERVER_MODULES):
        raise SystemExit(f"server modules missing from SERVER_MODULES: {sorted(found - set(SERVER_MODULES))}")
    for module in SERVER_MODULES:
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
    args = parser.parse_args()
    args.out.mkdir()
    stage_engine(args.engine, args.msys, args.out / "engine")
    stage_server(args.server, args.server_license, args.python_zip, args.out / "server")


if __name__ == "__main__":
    main()
