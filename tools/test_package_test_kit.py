"""Test the test kit packager with tiny stand-in ZIPs and a disposable signing key."""

import argparse
import base64
import hashlib
import json
from pathlib import Path
import runpy
import tempfile
import unittest
from zipfile import ZIP_STORED, ZipFile


KIT = runpy.run_path(str(Path(__file__).with_name("package-test-kit.py")))
MIRROR = KIT["MIRROR"]


class TestKit(unittest.TestCase):
    def test_versions_and_mirror_exclusion(self):
        self.assertTrue(KIT["version_for"]("0.1.7-0.test.1", "0.1.6"))
        self.assertTrue(KIT["version_for"]("0.1.8-beta.9.test.1", "0.1.8-beta.9"))
        self.assertFalse(KIT["version_for"]("0.1.6-test.1", "0.1.6"))
        self.assertFalse(KIT["version_for"]("0.1.7-0.test.01", "0.1.6"))
        for tag in ("set-v0.1.7-0.test.1", "v0.1.7-0.test.1", "test-show23-fix"):
            if tag.startswith("test-"):
                self.assertEqual(KIT["release_tag"]("show23", "fix", tag), tag)
                self.assertEqual(MIRROR["version_of"](tag), "")
            else:
                with self.assertRaises(ValueError):
                    KIT["release_tag"]("show23", "fix", tag)

    def test_packager_signs_exact_bytes_and_checks_part_hashes(self):
        tool = MIRROR["find_openssl"]()
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            password, key = root / "password", root / "disposable.pem"
            password.write_text("disposable-fixture\n", encoding="ascii")
            MIRROR["openssl"](tool, "genpkey", "-algorithm", "ED25519", "-aes-256-cbc",
                              "-pass", f"file:{password}", "-out", str(key))
            public = MIRROR["openssl"](tool, "pkey", "-in", str(key), "-passin", f"file:{password}",
                                       "-pubout", "-outform", "DER")[-32:]
            parts = []
            for role in ("emulator", "server", "profile"):
                name = f"{role}.zip"
                with ZipFile(root / name, "x", ZIP_STORED) as part:
                    part.writestr("fixture.txt", role.encode())
                data = (root / name).read_bytes()
                parts.append({"part": role, "name": name, "size": len(data),
                              "sha256": hashlib.sha256(data).hexdigest(), "version": "0.1.7-0.test.1"})
            set_bytes = json.dumps({"schema": 1, "game": "show23", "version": "0.1.7-0.test.1",
                                    "channel": "beta", "min_launcher": "1.9.15", "parts": parts}).encode()
            (root / "set.json").write_bytes(set_bytes)
            args = argparse.Namespace(folder=root, out=root / "kit.zip", base="0.1.6", title="Fixture kit",
                                      slug="fix", tag=None, key=key, pass_file=password, pass_dpapi=None, openssl=tool)
            self.assertEqual(KIT["build"](args), "test-show23-fix")
            with ZipFile(args.out) as kit:
                self.assertEqual(kit.namelist(), ["kit.json", "kit.json.sig", "set.json", *(p["name"] for p in parts)])
                self.assertTrue(all(member.compress_type == ZIP_STORED for member in kit.infolist()))
                self.assertEqual(kit.read("set.json"), set_bytes)
                body = kit.read("kit.json")
                signature = base64.b64decode(kit.read("kit.json.sig"))
                self.assertTrue(MIRROR["ed25519_verify"](public, KIT["DOMAIN"] + body, signature))
                self.assertFalse(MIRROR["ed25519_verify"](public, body, signature))
            part = root / "server.zip"
            data = part.read_bytes()
            part.write_bytes(bytes([data[0] ^ 1]) + data[1:])
            args.out = root / "bad.zip"
            with self.assertRaisesRegex(ValueError, "checksum"):
                KIT["build"](args)
            self.assertFalse(args.out.exists())


if __name__ == "__main__":
    unittest.main()
