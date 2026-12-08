"""Self-test for feature_runs: pruning, keeping evidence and never following links. Uses a temporary folder."""

import _winapi
import os
from pathlib import Path
import sys
import tempfile
import time
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import feature_runs  # noqa: E402


def put(path, data=b"x"):
    target = Path(feature_runs.extended(path))
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(data)


def exists(path):
    return os.path.lexists(feature_runs.extended(path))


class FeatureRuns(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory(prefix="feature-runs-", ignore_cleanup_errors=True)
        self.root = Path(self.folder.name)
        # Outside every run folder: links that point here must survive.
        self.outside = self.root / "outside"
        put(self.outside / "precious.txt", b"keep me")
        self.out = self.root / "feature-checks"
        self.out.mkdir()

    def tearDown(self):
        feature_runs.remove_tree(self.root)
        self.folder.cleanup()

    def junction(self, link):
        link.parent.mkdir(parents=True, exist_ok=True)
        _winapi.CreateJunction(str(self.outside), str(link))

    def assert_outside_intact(self):
        self.assertEqual((self.outside / "precious.txt").read_bytes(), b"keep me")

    def test_prune_keeps_the_newest_two_runs_and_ignores_other_names(self):
        names = [f"run-{index:012x}" for index in range(4)]
        for age, name in enumerate(names):
            put(self.out / name / "line.json")
            stamp = time.time() - 1000 * (age + 1)
            os.utime(self.out / name, (stamp, stamp))
        put(self.out / "capture-0123456789ab" / "kept.png")
        put(self.out / "run-notes" / "kept.txt")
        self.junction(self.out / "run-ffffffffffff")
        removed, errors = feature_runs.prune_runs(self.out)
        self.assertEqual(errors, [])
        self.assertEqual(removed, [names[3], names[2]])
        self.assertEqual(sorted(path.name for path in self.out.iterdir()),
                         sorted(["capture-0123456789ab", "run-notes", "run-ffffffffffff", names[0], names[1]]))
        self.assert_outside_intact()

    def test_passing_run_keeps_only_top_evidence_and_launcher_logs(self):
        run = self.out / "run-0123456789ab"
        put(run / "fixture-setup.json")
        put(run / "page.png")
        put(run / "render-play-mode.txt")
        put(run / "fixture-roster.zip")
        put(run / "launcher" / "show-pc.exe")
        put(run / "launcher" / "launcher-test-run.log")
        put(run / "launcher" / "show-pc-test-run" / "data" / "logs" / "show-pc.log")
        put(run / "launcher" / "show-pc-test-run" / "data" / "cef" / "release" / "libcef.dll")
        put(run / "launcher" / "show-pc-test-run" / "user" / "cef-data" / "cache" / "000003.log")
        put(run / "show23-028" / "manifests" / "runtime.json")
        self.junction(run / "launcher" / "show-pc-test-run" / "linked")
        self.assertEqual(feature_runs.keep_evidence(run, passed=True), [])
        left = sorted(path.relative_to(run).as_posix() for path in run.rglob("*") if path.is_file())
        self.assertEqual(left, ["fixture-setup.json", "launcher/launcher-test-run.log",
                                "launcher/show-pc-test-run/data/logs/show-pc.log", "page.png", "render-play-mode.txt"])
        self.assert_outside_intact()

    def test_failing_run_also_keeps_small_evidence_but_drops_copies_and_large_files(self):
        run = self.out / "run-0123456789ab"
        put(run / "friend-match.json")
        put(run / "friend-match" / "host" / "match-result.json")
        put(run / "friend-match" / "host" / "huge.log", b"x" * (feature_runs.SMALL_FILE + 1))
        put(run / "launcher" / "show-pc-test-run-vh" / "logs" / "show23" / "engine.log")
        put(run / "launcher" / "show-pc-test-run-vh" / "data" / "launcher-ui" / "assets" / "img" / "art.png")
        put(run / "launcher" / "show-pc-test-run-vh" / "data" / "cef" / "release" / "libcef.dll")
        self.junction(run / "friend-match" / "linked")
        self.assertEqual(feature_runs.keep_evidence(run, passed=False), [])
        left = sorted(path.relative_to(run).as_posix() for path in run.rglob("*") if path.is_file())
        self.assertEqual(left, ["friend-match.json", "friend-match/host/match-result.json",
                                "launcher/show-pc-test-run-vh/logs/show23/engine.log"])
        self.assert_outside_intact()

    def test_long_paths_are_removed_and_a_linked_run_root_is_only_unlinked(self):
        run = self.out / "run-0123456789ab"
        deep = run / "launcher" / ("p" * 120) / ("q" * 120) / ("r" * 40)
        put(deep / "data.bin")
        self.assertGreater(len(str(deep / "data.bin")), 260)
        self.assertEqual(feature_runs.remove_tree(run), [])
        self.assertFalse(exists(run))
        linked = self.out / "run-ffffffffffff"
        self.junction(linked)
        self.assertEqual(feature_runs.remove_tree(linked), [])
        self.assertFalse(exists(linked))
        self.assert_outside_intact()

    def test_free_space_problem_names_the_drive_and_the_need(self):
        self.assertIsNone(feature_runs.free_space_problem(self.out, minimum=1))
        message = feature_runs.free_space_problem(self.out, minimum=1 << 62)
        self.assertIn("GB is free", message)
        self.assertIn(str(self.out), message)


if __name__ == "__main__":
    unittest.main()
