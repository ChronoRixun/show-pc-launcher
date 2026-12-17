"""Check the portable package layout using deterministic local inputs."""
import csv
import difflib
import hashlib
import json
from pathlib import Path
import runpy
import shutil
import subprocess
import sys
from zipfile import ZipFile
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import launcher_brand as brand  # noqa: E402


REPO = Path(__file__).resolve().parents[2]
GOLDEN = Path(__file__).resolve().parent / "golden"
TAG = "0.2.8"
ARCHIVE = f"{brand.ROOT}-0.2.8-win64-native-portable"


def write(root, path, data):
    destination = root / path
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_bytes(data)


def fixture(root):
    scripts = ("play.cmd", "setup.cmd", "import-cards.cmd")
    for folder, names in (("manual", scripts), ("manual-forwarders", (*scripts, "select-version.ps1"))):
        for name in names:
            write(root, f"tools/{folder}/{name}", b"# fixture\n")
    for path in ("LICENSE", "deps/cef/LICENSE.txt", "deps/curl/COPYING", "deps/rapidjson/license.txt",
                 "deps/miniz/LICENSE", "deps/libtomcrypt/LICENSE", "deps/libtommath/LICENSE",
                 "src/launcher-ui/assets/fonts/OFL.txt", "tools/engine-source.txt", "tools/manual/README.txt"):
        write(root, path, b"fixture notice\n")
    write(root, "tools/player-readme.txt", b"Release @VERSION@\n")
    for name in (brand.ENTRY, brand.BOOTSTRAP_BUILD):
        write(root, f"build/bin/x64/Release/{name}", b"MZ fixture " + (TAG + "\0").encode("utf-16-le"))
    write(root, "build/runtime/x64/Release/cef/libcef.dll", b"browser fixture")
    write(root, "src/launcher-ui/main.html", b"<title>Fixture</title>\n")
    engine = root / "engine"
    payload = ("bb-probe.exe", "bbport.ini", "input.ini", "LICENSE", "prepare.py", "prep/prepare.py",
               "prep/link_modules.py", "prep/link_libc.py", "prep/content_profile.py", "play.py",
               "LICENSES/fixture.txt", "SOURCE.txt")
    with engine.joinpath("MANIFEST.tsv").open("w", encoding="utf-8", newline="") as stream:
        writer = csv.writer(stream, delimiter="\t", lineterminator="\n")
        writer.writerow(("file", "sha256", "msys2_package", "license"))
        for path in payload:
            data = path.encode() + b"\n"
            write(engine, path, data)
            writer.writerow((path, hashlib.sha256(data).hexdigest(), "", "fixture"))
    server = root / "server"
    for path in ("olserver.py", "roster_decode.py", "card_import.py", "python/python.exe", "tables/ol-messages.csv",
                 "replies/fixture.bin", "manual_mode.py", "LICENSE.txt"):
        write(server, path, path.encode() + b"\n")
    return engine, server


def check(name, actual):
    expected = (GOLDEN / name).read_bytes()
    if expected != actual:
        diff = difflib.unified_diff(expected.decode().splitlines(), actual.decode().splitlines(),
                                    fromfile=name, tofile="package output", lineterm="")
        raise AssertionError("\n".join(diff))


def check_show20_card_manifest(staging, engine, stage):
    server = staging / "show20-server"
    for name in ("server.py", "launcher_server.py", "cards.py", "conquest.py", "cpu.py", "dd.py",
                 "collection_content.py", "exchanges.py", "moments.py", "moment_content.py", "pack_types.py",
                 "progression.py", "protocol.py", "rosters.py", "shop.py", "showdown_entry.py", "python/python.exe",
                 "LICENSE.txt", "vendor/Crypto/__init__.py"):
        write(server, name, b"fixture\n")
    for game in ("show21", "show22"):
        release = staging / game
        stage(release, "0.1.0", engine, server, game=game, min_launcher="1.9.13")
        assert (release / "runtime/0.1.0/emulator/SOURCE.txt").is_file()
        build = runpy.run_path(str(REPO / "tools/package-runtime.py"))["build"]
        assets = build(release, "0.1.0", game, "1.9.13", capabilities=["offline-only-v1"])
        manifest = json.loads(assets["set.json"])
        assert manifest["game"] == game and manifest["capabilities"] == ["offline-only-v1"]
        assert manifest["min_launcher"] == "1.9.13"
        assert [part["part"] for part in manifest["parts"]] == ["emulator", "server", "profile"]
        try:
            build(release, "0.1.0", game, "1.9.13")
        except ValueError as error:
            assert "offline-only-v1" in str(error)
        else:
            raise AssertionError(f"{game} packaged without offline-only-v1")
        print(f"{game} stages the three-part offline demo")
    old, new = staging / "old-show20", staging / "new-show20"
    stage(old, "0.1.0", engine, server, game="show20")
    try:
        stage(staging / "missing-show20-importer", "0.1.1", engine, server, game="show20")
    except ValueError as error:
        assert "card_import.py" in str(error), error
    else:
        raise AssertionError("Show 20 server 0.1.1 accepted a package without card_import.py")
    script = (REPO / "src/tests/fixtures/show20_card_import.py").read_bytes()
    write(server, "card_import.py", script)
    stage(new, "0.1.1", engine, server, game="show20")
    manifest = json.loads((new / "manifests/0.1.1/server.json").read_bytes())
    assert (new / "runtime/0.1.1/server/card_import.py").read_bytes() == script
    assert any(row["path"] == "card_import.py" and row["sha256"] == hashlib.sha256(script).hexdigest()
               for row in manifest["files"])
    print("Show 20 server stages 0.1.0 without the importer and requires and lists it for 0.1.1")
    return new


def check_show24_wave2_server(staging, engine, stage):
    server = staging / "show24-server"
    for name in ("olserver.py", "roster_decode.py", "showdown_covers.py", "card_import.py",
                 "python/python.exe", "tables/ol-messages-CUSA43942-0100.csv", "LICENSE.txt",
                 "replies/fixture.txt", "content/CUSA43942/r21/fixture.txt",
                 "content/CUSA43942/r19/fixture.txt", "content/CUSA43942/r7/fixture.txt"):
        write(server, name, b"fixture\n")
    stage(staging / "legacy-show24", "0.1.7-beta.3", engine, server, game="show24")

    recipe = staging / "authored"
    write(recipe, "build_overlay.py", b"# Synthetic edition builder\n")
    write(recipe, "recipe.json", b"{}")
    pilot = staging / "pilot"
    stage(pilot, "0.1.0", engine, server, game="show24intl", edition=recipe, min_launcher="1.9.13")
    build = runpy.run_path(str(REPO / "tools/package-runtime.py"))["build"]
    for capabilities in ([], ["offline-only-v1"]):
        assets = build(pilot, "0.1.0", "show24intl", "1.9.13", capabilities=capabilities)
        listing = json.loads(assets["set.json"])
        assert listing["game"] == "show24intl" and listing["min_launcher"] == "1.9.13"
        assert len(listing["parts"]) == 3 and listing.get("capabilities", []) == capabilities
    profile = json.loads((pilot / "manifests/0.1.0/profile.json").read_bytes())
    assert profile["edition"] == "intl-classic"
    assert {entry["path"] for entry in profile["files"]} >= {"edition/build_overlay.py", "edition/recipe.json"}
    print("International Classic stages the required recipe with either server policy")

    tag = "0.1.7-beta.4"
    added = {"pvp_match.py", "br_draft.py", "SOURCE.txt"}
    for name in added:
        write(server, name, name.encode("ascii") + b" fixture\n")
    release = staging / "wave2-show24"
    stage(release, tag, engine, server, game="show24")
    manifest = json.loads((release / "manifests" / tag / "server.json").read_bytes())
    assert added <= {entry["path"] for entry in manifest["files"]}, manifest
    for name in added:
        assert (release / "runtime" / tag / "server" / name).read_bytes() == (server / name).read_bytes()
    print("Show 24 staging preserves the Wave 2 server modules and source notice, and accepts older servers")


def check_set_capabilities(staging, runtime):
    command = [sys.executable, "-B", str(REPO / "tools/package-runtime.py"), "--runtime", str(runtime),
               "--version", "0.1.2", "--game", "show20"]
    destination = staging / "capable-set"
    result = subprocess.run([*command, "--out", str(destination), "--min-launcher", "1.5.0",
                             "--capability", "ratings-import-v1", "--capability", "a" * 64],
                            capture_output=True, text=True, check=False)
    assert result.returncode == 0, result.stderr
    manifest = json.loads((destination / "set.json").read_bytes())
    assert manifest["capabilities"] == ["ratings-import-v1", "a" * 64], manifest
    assert manifest["min_launcher"] == "1.5.0", manifest

    build = runpy.run_path(str(REPO / "tools/package-runtime.py"))["build"]
    overlay = json.loads(build(runtime, "0.1.2", "show24", "1.5.0", mod_overlay=True,
                               capabilities=["future-feature"])["set.json"])
    assert set(overlay["capabilities"]) == {"future-feature", "mod-overlay-v1"}
    legacy = json.loads(build(runtime, "0.1.2", "show20", "1.0.0")["set.json"])
    assert "capabilities" not in legacy
    for names, minimum, overlay_flag in (
        (["ratings-import-v1"], "1.4.9", False),
        (["ratings-import-v1"], "1.5.0-beta.1", False),
        (["ratings-import-v1"] * 2, "1.5.0", False),
        (["mod-overlay-v1"], "1.5.0", True),
        ([""], "1.5.0", False),
        (["Uppercase"], "1.5.0", False),
        (["with_underscore"], "1.5.0", False),
        (["a" * 65], "1.5.0", False),
    ):
        try:
            build(runtime, "0.1.2", "show24", minimum, mod_overlay=overlay_flag, capabilities=names)
        except ValueError:
            pass
        else:
            raise AssertionError(f"Accepted capabilities {names!r} at {minimum}, mod overlay {overlay_flag}")
    print("Runtime set capability flags, compatibility floor, and uniqueness match the launcher schema")


def check_test_hooks_refused(root, package, engine, server):
    """A rehearsal build with test hooks carries LAUNCHER_TEST_HOOKS_BUILD: the packager and the release
    script refuse it (as ASCII or UTF-16 text, in either executable)."""
    marker = "LAUNCHER_TEST_HOOKS_BUILD"
    shutil.copyfile(REPO / "tools/package-release.ps1", root / "tools/package-release.ps1")
    write(root, "src/common/brand.hpp", (REPO / "src/common/brand.hpp").read_bytes())
    for name in (brand.ENTRY, brand.BOOTSTRAP_BUILD):
        exe = root / "build/bin/x64/Release" / name
        original = exe.read_bytes()
        for encoded in (marker.encode(), marker.encode("utf-16-le")):
            exe.write_bytes(original + encoded)
            try:
                package(TAG, "0.2.0", engine, server, root / "refused", runtime=TAG)
            except ValueError as error:
                assert "test-hooks" in str(error), error
            else:
                raise AssertionError(f"The packager accepted a test-hooks {name}")
            assert not (root / "refused" / (ARCHIVE + ".zip")).exists()
            result = subprocess.run(["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File",
                                     str(root / "tools/package-release.ps1"), "-Version", TAG, "-RuntimeVersion", TAG,
                                     "-EnginePackage", str(engine), "-ServerFolder", str(server),
                                     "-OutDir", str(root / "refused")],
                                    capture_output=True, text=True, check=False)
            assert result.returncode != 0 and "test-hooks (rehearsal) build" in result.stdout + result.stderr, result
        exe.write_bytes(original)
    print("The packager and package-release.ps1 refuse a test-hooks build")


def main():
    packager = runpy.run_path(str(REPO / "tools/package-versioned.py"))
    package = packager["package"]
    scratch = REPO / "build"
    scratch.mkdir(exist_ok=True)
    with packager["staging"](scratch) as root:
        (root / "engine").mkdir()
        engine, server = fixture(root)
        package.__globals__["REPO"] = root
        out = root / "out"
        package(TAG, "0.2.0", engine, server, out, runtime=TAG)
        with ZipFile(out / (ARCHIVE + ".zip")) as archive:
            paths = archive.namelist()
            check("portable-paths.txt", ("\n".join(paths) + "\n").encode())
            check("portable-inventory.txt", archive.read(f"{ARCHIVE}/{brand.ROOT}/versions/{TAG}/version.txt"))
        print(f"{len(paths)} package paths and the sealed inventory match the golden files")
        check_set_capabilities(root, check_show20_card_manifest(root, engine, packager["stage_runtime"]))
        check_show24_wave2_server(root, engine, packager["stage_runtime"])
        check_test_hooks_refused(root, package, engine, server)


if __name__ == "__main__":
    sys.exit(main())
