"""Tests for tools/outside-games.py with made-up games and test keys in a temporary folder.

    python -I tools/test_outside_games.py
"""

import base64
import contextlib
import copy
import hashlib
import importlib.util
import io
import json
from pathlib import Path
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
_spec = importlib.util.spec_from_file_location("outside_games", HERE / "outside-games.py")
tool = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(tool)
mirror = tool.MIRROR

NOW = "2026-12-24T12:00:00Z"
SEED = bytes([21]) * 32
PACKAGE = b"made-up package"


def run(*argv):
    text = io.StringIO()
    with contextlib.redirect_stdout(text), contextlib.redirect_stderr(text):
        code = tool.main([str(arg) for arg in argv])
    return code, text.getvalue()


def openssl():
    try:
        return mirror["find_openssl"]()
    except mirror["Failure"]:
        return None


class OutsideGames(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="outside-games-test-")
        self.addCleanup(temp.cleanup)
        self.temp = Path(temp.name)
        self.out = self.temp / "out"
        self.list = self.out / "outside-games.json"
        self.approved = self.temp / "approved.json"
        self.public = base64.b64encode(mirror["ed25519_public_key"](SEED)).decode()
        self.games = [{"game": "fixture1", "repo": "example-owner/example-game", "offered": True, "withdrawn": ["0.4.9"], "releases": [
            {"tag": "0.5.0", "version": "0.5.0", "name": "Example-0.5.0-win64.zip", "size": len(PACKAGE),
             "sha256": hashlib.sha256(PACKAGE).hexdigest(), "min_launcher": "1.9.16"}]}]
        self.write()

    def write(self, games=None):
        self.approved.write_text(json.dumps({"games": self.games if games is None else games}), encoding="utf-8")

    def build(self, *extra):
        return run("build", "--approved", self.approved, "--out", self.out, "--now", NOW, *extra)

    def sign(self, message=None):
        body = self.list.read_bytes()
        signature = mirror["ed25519_sign"](SEED, tool.DOMAIN + body if message is None else message)
        (self.out / "outside-games.json.sig").write_bytes(base64.b64encode(signature) + b"\n")

    def verify(self, *extra, now=NOW):
        return run("verify", "--pub", self.public, "--now", now, *extra, self.list)

    def test_build_and_verify(self):
        self.assertEqual(self.build()[0], 0)
        document = json.loads(self.list.read_bytes())
        self.assertEqual((document["sequence"], document["generated"], document["expires"]), (1, NOW, "2027-01-07T12:00:00Z"))
        self.assertEqual(document["games"], self.games)
        self.sign()
        code, text = self.verify()
        self.assertEqual(code, 0, text)
        self.assertIn("fixture1 (example-owner/example-game): 0.5.0; withdrawn 0.4.9", text)

    def test_every_build_raises_the_sequence_and_drops_the_old_signature(self):
        self.build()
        self.sign()
        self.assertEqual(self.build()[0], 0)
        self.assertEqual(json.loads(self.list.read_bytes())["sequence"], 2)
        self.assertFalse((self.out / "outside-games.json.sig").exists())

    def test_refusals(self):
        self.build()
        self.sign()
        self.assertIn("expired", self.verify(now="2027-01-07T12:00:00Z")[1])
        self.assertIn("lower than 2", self.verify("--min-sequence", "2")[1])
        self.sign(message=self.list.read_bytes())  # as the release index is signed: without the first line
        self.assertIn("does not verify", self.verify()[1])
        self.sign()
        self.list.write_bytes(self.list.read_bytes().replace(b'"offered": true', b'"offered": false'))
        self.assertIn("does not verify", self.verify()[1])

    def test_unapproved_shapes_stop_the_build(self):
        def changed(**fields):
            games = copy.deepcopy(self.games)
            games[0]["releases"][0].update(fields)
            return games
        for fields in ({"tag": "0.5.1"}, {"version": "0.5"}, {"version": "0.5.0-beta.1"}, {"name": "../x.zip"}, {"name": "x.exe"},
                       {"name": "a..b.zip"}, {"size": 0}, {"size": 3 * 1024 ** 3}, {"size": True}, {"sha256": "A" * 64}, {"sha256": None},
                       {"min_launcher": "new"}, {"extra": 1}):
            self.write(changed(**fields))
            self.assertEqual(self.build()[0], 1, fields)
            self.assertFalse(self.list.exists())
        for change in ({"repo": "example-owner"}, {"offered": 1}, {"withdrawn": ["0.5.0"]}, {"withdrawn": ["0.4"]}, {"game": "a/b"}):
            self.write([{**self.games[0], **change}])
            self.assertEqual(self.build()[0], 1, change)
        self.write(self.games * 2)
        self.assertEqual(self.build()[0], 1)

    def test_check_zip_compares_name_size_and_hash(self):
        package = self.temp / "Example-0.5.0-win64.zip"
        check = lambda: run("check-zip", "--approved", self.approved, "--game", "fixture1", "--version", "0.5.0", package)
        package.write_bytes(PACKAGE)
        self.assertEqual(check()[0], 0)
        package.write_bytes(PACKAGE[:-1] + b"X")
        code, text = check()
        self.assertEqual(code, 1)
        self.assertIn("sha256", text)
        self.assertEqual(run("check-zip", "--approved", self.approved, "--game", "fixture1", "--version", "0.6.0", package)[0], 1)

    @unittest.skipUnless(openssl(), "OpenSSL 3 is not installed")
    def test_sign_with_an_encrypted_key(self):
        secret, key = self.temp / "pass", self.temp / "key.pem"
        secret.write_bytes(b"test only")
        key.write_bytes(mirror["openssl"](openssl(), "genpkey", "-algorithm", "ED25519", "-aes-256-cbc", "-pass", f"file:{secret}"))
        der = mirror["openssl"](openssl(), "pkey", "-in", str(key), "-passin", f"file:{secret}", "-pubout", "-outform", "DER")
        self.build()
        code, text = run("sign", "--key", key, "--pass-file", secret, self.list)
        self.assertEqual(code, 0, text)
        self.public = base64.b64encode(der[12:]).decode()
        self.assertEqual(self.verify()[0], 0)
        # The release index's check must not accept this list, whoever signed it.
        with self.assertRaises(mirror["Failure"]):
            mirror["check_index"](self.list.read_bytes(), (self.out / "outside-games.json.sig").read_bytes(), [der[12:]])


if __name__ == "__main__":
    unittest.main()
