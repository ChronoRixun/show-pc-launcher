"""Publish a synthetic receipt without launching a game or server."""

import hashlib
import json
import os
import subprocess
import sys
import time
from datetime import datetime, timezone
from pathlib import Path

package = Path(__file__).resolve().parents[1]
version = json.loads((package / "show26-package.json").read_bytes())["version"]
if sys.argv[1:] == ["--capabilities"]:
    control = Path(os.environ["LAUNCHER_FIXTURE_SHOW26_PLAY"])
    with control.with_suffix(".capabilities").open("a", encoding="utf-8") as calls:
        print(version, file=calls)
    if version in ("0.1.9", "0.1.12") and control.read_text() == "probe-error":
        control.write_text("ready")
        sys.exit("Fixture: capability probe failed once")
    if version in ("0.1.9", "0.1.11", "0.1.12") or version.endswith("fixture.1"):
        capabilities = {"schema": 1, "render_sizes": ["full", "1080p", "900p", "720p"],
                        "experimental_render_sizes": ["900p", "720p"]}
        # These stand-ins also carry the mod overlay, so the Mods page and Play's BBMODS1 are checked.
        capabilities["capabilities"] = ["mod-overlay-v1"]
        # 0.1.12 stands in for a package with both graphics options.
        if version == "0.1.12":
            capabilities["shadow_scale"] = ["auto", "on", "off"]
            capabilities["capabilities"].append("spread-lighting-v1")
        print(json.dumps(capabilities))
        sys.exit(0)
    print("play26.py: error: the following arguments are required: mode", file=sys.stderr)
    sys.exit(2)

assert sys.argv[1] == "--run" and sys.argv[3] == "--import-cache"
run, cache = Path(sys.argv[2]).resolve(), Path(sys.argv[4]).resolve()
assert cache == run.parent / "import-cache"
mode = sys.argv[-1]
assert mode in ("online", "offline")
assert os.environ["BB_USER_NAME"] == "Fixture_Player"
control = Path(os.environ["LAUNCHER_FIXTURE_SHOW26_PLAY"])
behavior = control.read_text()
flags = sys.argv[5:-1]
inputs = json.loads((run / "preview26.json").read_bytes())["inputs"]
if "--render-1080p" in flags:
    assert inputs["render_1080p"]
if "--render-height" in flags:
    assert inputs["render_height"] == int(flags[flags.index("--render-height") + 1])
(run / "play-args.json").write_text(json.dumps(flags + [mode]), encoding="utf-8")
(run / "play-env.json").write_text(json.dumps({
    "scale": os.environ.get("KYTY_SHADOW_SCALE"), "reason": os.environ.get("KYTY_SHADOW_SCALE_REASON"),
    "spreadLighting": os.environ.get("KYTY_SPREAD_STADIUM_LIGHTING")}),
    encoding="utf-8")
# The mod overlay variable, kept apart from the shadows echo the other checks read.
echo = run / "play-mods.json"
temporary_echo = echo.with_suffix(".new")
temporary_echo.write_text(json.dumps({"manifest": os.environ.get("BB_MODS_MANIFEST")}), encoding="utf-8")
temporary_echo.replace(echo)
if behavior == "files-empty":
    sys.exit(1)
if behavior in ("files-warn-fail", "files-warn-hold", "files-clean-hold", "files-cannot-check",
                "files-malformed", "files-truncated", "files-start-fail", "files-exit-fail"):
    private_app0 = r"E:\Fixture café PS5 files\app0"
    problems = "test/private fixture one.bin (missing), test/private fixture two.bin (wrong size)"
    warning = (f"Warning: some game files are missing or have the wrong size: {problems}. Parts of the game may "
               f"look wrong, or it may close. To fix this, copy your complete PS5 app0 folder back to {private_app0}.")
    if behavior in ("files-warn-fail", "files-warn-hold"):
        # Split both the diagnostic and the CRLF across writes. Follow it with more than one error tail.
        for text in (warning[:48], warning[48:] + "\r", "\n"):
            sys.stdout.buffer.write(text.encode("utf-8"))
            sys.stdout.buffer.flush()
            time.sleep(0.15)
        print("Fixture output after the warning.\n" * 400, end="", flush=True)
    if behavior == "files-warn-fail":
        sys.exit("Play failed: synthetic unrelated launch error")
    if behavior == "files-clean-hold":
        print("Checked 23 game files: none are missing or have the wrong size.", flush=True)
    if behavior == "files-cannot-check":
        print("The game files could not be checked: synthetic list unavailable", file=sys.stderr, flush=True)
        sys.exit("Play failed: synthetic unrelated launch error")
    if behavior == "files-malformed":
        print(warning.replace("(missing)", "(unexpected reason)"), flush=True)
        sys.exit("Play failed: synthetic unrelated launch error")
    if behavior == "files-truncated":
        print(warning, end="", flush=True)
        sys.exit(1)
    if behavior == "files-start-fail":
        # Use a long private field to exercise the bounded scan outside the ordinary error tail.
        sys.exit(f"Play failed: The game files are incomplete or damaged: {'x' * 9000}{problems}. "
                 f"Check that the drive is connected, or copy your complete PS5 app0 folder back to {private_app0}, "
                 "then press Play again.")
    if behavior == "files-exit-fail":
        sys.exit(f"Play failed: Some game files are missing or damaged, which can make the game close: {problems}. "
                 f"Copy your complete PS5 app0 folder back to {private_app0}, then press Play again. "
                 r"(side a exited with code 7. See D:\Fixture private run\logs)")
if behavior == "hold":
    while control.read_text() == "hold":
        time.sleep(0.05)
    sys.exit(0)
if behavior == "fixture-window":
    engine = os.environ["LAUNCHER_FIXTURE_SHOW26_WINDOW_ENGINE"]
    with subprocess.Popen([engine], creationflags=subprocess.CREATE_NO_WINDOW) as game:
        print(f"Game PID {game.pid}. Log {run / 'a-game.log'}", flush=True)
        sys.exit(game.wait())
if behavior == "fail":
    sys.exit("Play failed: stand-in stopped before readiness")
if behavior in ("cache-rejected", "compile-failed"):
    import tempfile

    assert "pipeline_sha256" in inputs
    (run / "logs").mkdir(exist_ok=True)
    logs = Path(tempfile.mkdtemp(prefix=datetime.now().strftime("%Y%m%d-%H%M%S-") + mode + "-", dir=run / "logs"))
    log = logs / "a-game.log"
    print(f"Run logs {logs}", flush=True)
    print(f"Game PID {os.getpid()}. Log {log}", flush=True)
    name = "PPSA30630_01.018.000.kpm"
    failed = int(behavior == "compile-failed")
    log.write_text(
        f"Pipeline manifest: 2 modules, 1 pipelines in {run / 'assets/pipelines' / name} (loaded in 0.3 ms)\n"
        f"Pipeline manifest: ignoring _PipelineCache/{name} (another format)\n"
        "[kyty-startup] manifest_release monotonic_ns=123 result=partial elapsed_s=0.45 jobs_finished=3 jobs_total=3\n"
        "[kyty-startup] unresolved modules=0 graphics_dependencies=0 unsupported=0 unreadable=1\n"
        f"Pipeline manifest: startup modules 1 built, 1 cached, {failed} failed; graphics pipelines 1 built, "
        "0 known, 0 failed; compute pipelines 0 built, 0 cached, 0 failed\n"
        "[kyty-startup] preparation_failed reason=partial jobs_finished=3 jobs_total=3\n"
        "Error: Shader preparation incomplete. Verify the game files and retry.\n", encoding="utf-8")
    sys.exit(f"Play failed: side a exited with code 7. See {logs}")
if behavior == "exit":
    sys.exit(0)
if behavior == "wait":
    time.sleep(30)
    sys.exit(1)
if sys.argv[5:6] == ["--ready-receipt"]:
    receipt = Path(sys.argv[6])
    assert not receipt.exists()
    manifest = (package / "show26-package.json").read_bytes()
    fingerprint = hashlib.sha256(manifest + (package / "SHA256SUMS.txt").read_bytes()).hexdigest()
    now = datetime.now(timezone.utc).isoformat()
    data = {"schema": 1, "set_version": json.loads(manifest)["version"], "package_fingerprint": fingerprint,
            "run": str(run), "mode": mode, "milestone": "interactive-title-menu",
            "started_at": now, "ready_at": now, "game_pid": os.getpid(),
            "server_pid": os.getpid() if mode == "online" else None}
    temporary = receipt.with_suffix(".tmp")
    temporary.write_text(json.dumps(data), encoding="utf-8")
    temporary.replace(receipt)
if behavior in ("files-warn-hold", "files-clean-hold"):
    # Let the first trial reach the same playing phase as subsequent launches.
    control.with_suffix(".started").write_text(behavior)
    while control.read_text() == behavior:
        time.sleep(0.05)
