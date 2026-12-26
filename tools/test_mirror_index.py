"""Tests for tools/mirror-index.py with synthetic releases and test keys in a temporary folder.

    python -I tools/test_mirror_index.py
"""

import base64
import contextlib
import hashlib
import importlib.util
import io
import json
import os
import re
from pathlib import Path
import subprocess
import tempfile
from types import SimpleNamespace
import unittest

HERE = Path(__file__).resolve().parent
_spec = importlib.util.spec_from_file_location("mirror_index", HERE / "mirror-index.py")
mirror = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(mirror)

REPO = "example-owner/example-sets"
NOW = "2026-12-09T08:00:00Z"
BIG = 70 * 1024 * 1024


def run(*argv):
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        code = mirror.main([str(arg) for arg in argv])
    return code, out.getvalue() + err.getvalue()


def openssl():
    try:
        return mirror.find_openssl()
    except mirror.Failure:
        return None


HOTFIX = "0.1.15" + ".1"  # four numbers: a release tag compares with them, the launcher installs only three


class Ed25519(unittest.TestCase):
    def test_rfc_8032_vectors(self):
        cases = [
            ("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60",
             "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", "",
             "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b"),
            ("4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb",
             "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", "72",
             "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00"),
        ]
        for seed, public, message, signature in cases:
            seed, public, message, signature = (bytes.fromhex(x) for x in (seed, public, message, signature))
            self.assertEqual(mirror.ed25519_public_key(seed), public)
            self.assertEqual(mirror.ed25519_sign(seed, message), signature)
            self.assertTrue(mirror.ed25519_verify(public, message, signature))
            self.assertFalse(mirror.ed25519_verify(public, message + b"x", signature))
            self.assertFalse(mirror.ed25519_verify(public, message, signature[:63] + bytes([signature[63] ^ 1])))

    def test_versions_follow_the_launcher(self):
        self.assertEqual(mirror.version_of("set-v0.2.10"), "0.2.10")
        self.assertEqual(mirror.version_of("v1.8.0-beta.2"), "1.8.0-beta.2")
        self.assertEqual(mirror.version_of("v1.8.0-Beta.2"), "")
        self.assertEqual(mirror.version_of("v01.8.0"), "")
        self.assertEqual(mirror.version_of("nightly"), "")
        self.assertEqual(mirror.version_of("v1.2.3.4.5"), "")
        self.assertEqual(mirror.version_of("v1.0.0-beta.01"), "")

    def test_installable_versions_follow_the_launchers_package_rule(self):
        for version in ("0.1.16", "0.1.17-beta.1", "10.20.30", "1.0.0-rc-1.x", "1.0.0-" + "a" * 42):
            self.assertTrue(mirror.installable_version(version), version)
        for version in (HOTFIX, HOTFIX + "-beta.1", "0.1", "1", "", "0.01.2", "1.0.0-Beta.1", "1.0.0-beta.01", "1.0.0-",
                        "1.0.0+build", "1.0.0-" + "a" * 43, "1.2.1234567890"):
            self.assertFalse(mirror.installable_version(version), version)


class Tool(unittest.TestCase):
    PUBLISHER = ("Site Publisher", "publisher@example.com")

    def setUp(self):
        self.temp = Path(tempfile.mkdtemp(prefix="mirror-index-test-"))
        self.assets = self.temp / "assets"
        self.out = self.temp / "out"
        self.releases = self.temp / "releases.json"
        self.write_feed()

    def tearDown(self):
        import shutil
        shutil.rmtree(self.temp, ignore_errors=True)

    def asset(self, tag, name, data=None, size=None, digest=None):
        if data is not None:
            path = self.assets / tag / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
        entry = {"name": name, "size": len(data) if data is not None else size,
                 "browser_download_url": f"https://github.com/{REPO}/releases/download/{tag}/{name}"}
        if digest:
            entry["digest"] = digest
        return entry

    def write_feed(self, digest_of_part=None):
        part = b"part zip bytes"
        sums = f"{hashlib.sha256(part).hexdigest()}  example-part-0.2.11.zip\n{'b' * 64} *example-large.zip\n".encode()
        set_json = json.dumps({"schema": 1, "parts": [{"name": "example-part-0.2.11.zip", "sha256": hashlib.sha256(part).hexdigest()}]}).encode()
        tag = "set-v0.2.11-beta.1"
        self.feed = [
            {"tag_name": "set-v0.2.12", "draft": True, "prerelease": False, "published_at": None, "assets": []},
            {"tag_name": tag, "draft": False, "prerelease": True, "published_at": "2026-12-08T10:00:00Z", "assets": [
                self.asset(tag, "set.json", set_json),
                self.asset(tag, "SHA256SUMS.txt", sums),
                self.asset(tag, "example-part-0.2.11.zip", part, digest=digest_of_part),
                self.asset(tag, "example-large.zip", size=BIG),
                self.asset(tag, "example-unlisted-large.zip", size=BIG),
            ]},
            {"tag_name": "nightly", "draft": False, "prerelease": True, "published_at": "2026-12-07T10:00:00Z", "assets": []},
            {"tag_name": "v0.3.0", "draft": False, "prerelease": False, "published_at": "2026-12-06T10:00:00Z", "assets": [
                self.asset("v0.3.0", "engine-notes.txt", b"small engine file"),
                self.asset("v0.3.0", "engine-digest.bin", size=BIG, digest="sha256:" + "c" * 64),
            ]},
        ]
        self.releases.write_text(json.dumps(self.feed), encoding="utf-8")

    def build(self, *extra, now=NOW):
        return run("build", "--repo", REPO, "--out", self.out, "--releases-json", self.releases, "--asset-dir", self.assets,
                   *(("--now", now) if now else ()), *extra)

    def index(self):
        return json.loads((self.out / "example-sets.json").read_bytes())

    def test_build_from_a_canned_release_list(self):
        code, output = self.build()
        self.assertEqual(code, 0, output)
        document = self.index()
        self.assertEqual(list(document), ["schema", "repo", "sequence", "generated", "expires", "releases"])
        self.assertEqual((document["schema"], document["repo"], document["sequence"]), (1, REPO, 1))
        self.assertEqual((document["generated"], document["expires"]), (NOW, "2026-12-23T08:00:00Z"))
        self.assertEqual([r["tag"] for r in document["releases"]], ["set-v0.2.11-beta.1", "v0.3.0"])
        self.assertIn("'nightly' is not a version tag", output)
        sets, engine = document["releases"]
        self.assertEqual((sets["version"], sets["prerelease"], sets["draft"]), ("0.2.11-beta.1", True, False))
        hashes = {a["name"]: a["sha256"] for a in sets["assets"]}
        self.assertEqual(hashes["example-part-0.2.11.zip"], hashlib.sha256(b"part zip bytes").hexdigest())
        self.assertEqual(hashes["example-large.zip"], "b" * 64)  # from SHA256SUMS.txt, never downloaded
        self.assertIsNone(hashes["example-unlisted-large.zip"])
        self.assertIn("example-unlisted-large.zip is over 64 MiB", output)
        engine_hashes = {a["name"]: a["sha256"] for a in engine["assets"]}
        self.assertEqual(engine_hashes, {"engine-notes.txt": hashlib.sha256(b"small engine file").hexdigest(),
                                         "engine-digest.bin": "c" * 64})
        self.assertTrue(all(a["url"].startswith(f"https://github.com/{REPO}/releases/download/") for r in document["releases"]
                            for a in r["assets"]))
        mirror.parse_index((self.out / "example-sets.json").read_bytes())

    def test_sources_that_disagree_stop_the_build(self):
        self.write_feed(digest_of_part="sha256:" + "d" * 64)
        code, output = self.build()
        self.assertEqual(code, 1)
        self.assertIn("example-part-0.2.11.zip", output)
        self.assertFalse((self.out / "example-sets.json").exists())

    def test_a_version_the_launcher_refuses_stops_the_build(self):
        self.feed.insert(0, {"tag_name": "v" + HOTFIX, "draft": False, "prerelease": False,
                             "published_at": "2026-12-08T11:00:00Z", "assets": []})
        self.releases.write_text(json.dumps(self.feed), encoding="utf-8")
        code, output = self.build()
        self.assertEqual(code, 1)
        self.assertIn(f"v{HOTFIX}: the launcher cannot install this version", output)
        self.assertFalse((self.out / "example-sets.json").exists())
        self.feed[0]["draft"] = True  # not published yet: nothing to refuse
        self.releases.write_text(json.dumps(self.feed), encoding="utf-8")
        self.assertEqual(self.build()[0], 0)

    def test_a_set_file_must_agree_with_its_release(self):
        tag = "v0.3.1"
        for name in mirror.SET_FILES:
            for document, message in (({"version": "0.3.0"}, "differs from its tag"),
                                      ({"version": "0.3.1", "parts": [{"version": HOTFIX}]}, "which the launcher refuses"),
                                      ({"version": "0.3.1", "parts": [{"version": 3}]}, "which the launcher refuses"),
                                      ([], "is not an object"),
                                      ({"version": "0.3.1", "parts": [{"version": "0.3.0-beta.7"}]}, None)):
                with self.subTest(name=name, document=document):
                    if isinstance(document, dict) and name != "set.json":
                        schema, minimum = (3, "1.9.16-beta.8") if name == "set-v3.json" else (1, "1.2.1")
                        document = dict(document, game="show26", schema=schema, min_launcher=minimum)
                    data = json.dumps(document).encode()
                    release = {"tag_name": tag, "draft": False, "prerelease": False, "published_at": "2026-12-08T11:00:00Z",
                               "assets": [self.asset(tag, name, data)]}
                    self.releases.write_text(json.dumps([release]), encoding="utf-8")
                    code, output = self.build()
                    self.assertEqual(code, 1 if message else 0, output)
                    if message:
                        self.assertIn(message, output)
                    file = self.temp / name
                    file.write_bytes(data)
                    code, output = run("check-version", "--tag", tag, file)
                    self.assertEqual(code, 1 if message else 0, output)

    def test_show26_index_names_and_minimum_launchers(self):
        for name, game, schema, minimum, valid in (
            ("set.json", "show26", 2, "1.4.0", True),
            ("set.json", "show26", 2, "1.9.16-beta.8", False),
            ("set.json", "show26", 3, "1.4.0", False),
            ("show26-set.json", "show26", 1, "1.2.1", True),
            ("show26-set.json", "show26", 1, "1.4.0", False),
            ("set-v3.json", "show26", 3, "1.9.16-beta.8", True),
            ("set-v3.json", "show26", 2, "1.4.0", False),
            ("set-v3.json", "show26", 3, "broken", False),
            ("set-v3.json", "show26", 3, "1.9", False),
            ("set-v3.json", "show26", 3, "1.9.16+build", False),
            ("set.json", "show24intl", 1, "1.9.15", True),
        ):
            with self.subTest(name=name, game=game, schema=schema, minimum=minimum):
                path = self.temp / name
                path.write_text(json.dumps({"game": game, "version": "0.1.16", "schema": schema,
                                            "min_launcher": minimum}), encoding="utf-8")
                code, output = run("check-version", "--tag", "v0.1.16", path)
                self.assertEqual(code, 0 if valid else 1, output)

    def test_show26_rejects_both_multipart_index_names(self):
        tag = "v0.1.16"
        files = []
        for name, schema in (("set.json", 2), ("set-v3.json", 3)):
            path = self.temp / name
            path.write_text(json.dumps({"schema": schema, "game": "show26", "version": "0.1.16",
                                        "min_launcher": "1.4.0"}), encoding="utf-8")
            files.append(path)
        code, output = run("check-version", "--tag", tag, *files)
        self.assertEqual(code, 1)
        self.assertIn("use set-v3.json alone", output)

    def test_new_index_supplies_part_checksums(self):
        tag = "v0.1.16"
        digest = "a" * 64
        data = json.dumps({"schema": 3, "game": "show26", "version": "0.1.16", "min_launcher": "1.9.16-beta.8",
                           "parts": [{"name": "part.zip", "sha256": digest}]}).encode()
        release = {"tag_name": tag, "draft": False, "prerelease": False, "published_at": "2026-12-08T11:00:00Z",
                   "assets": [self.asset(tag, "set-v3.json", data), self.asset(tag, "part.zip", size=BIG)]}
        self.releases.write_text(json.dumps([release]), encoding="utf-8")
        code, output = self.build()
        self.assertEqual(code, 0, output)
        assets = self.index()["releases"][0]["assets"]
        self.assertEqual(next(item for item in assets if item["name"] == "part.zip")["sha256"], digest)

    def test_check_version_before_publishing(self):
        for tag in ("v0.1.16", "set-v0.3.1-beta.4"):
            self.assertEqual(run("check-version", "--tag", tag)[0], 0)
        for tag in ("v" + HOTFIX, f"set-v{HOTFIX}-beta.1", "nightly", "v0.1"):
            self.assertEqual(run("check-version", "--tag", tag)[0], 1, tag)
        other = self.temp / "notes.json"
        other.write_text("{}")
        self.assertEqual(run("check-version", "--tag", "v0.1.16", other)[0], 1)

    def test_sequence_only_grows(self):
        self.assertEqual(self.build()[0], 0)
        self.assertEqual(self.index()["sequence"], 1)
        (self.out / "example-sets.json.sig").write_text("stale\n")
        self.assertEqual(self.build()[0], 0)
        self.assertEqual(self.index()["sequence"], 2)
        self.assertFalse((self.out / "example-sets.json.sig").exists(), "a stale signature is removed")
        self.assertEqual(self.build("--sequence", 10)[0], 0)
        self.assertEqual(self.index()["sequence"], 10)
        self.assertEqual(self.build("--sequence", 3)[0], 0)
        self.assertEqual(self.index()["sequence"], 11)
        previous = self.temp / "published.json"
        previous.write_bytes((self.out / "example-sets.json").read_bytes().replace(b'"sequence": 11', b'"sequence": 40'))
        self.assertEqual(self.build("--previous", previous)[0], 0)
        self.assertEqual(self.index()["sequence"], 41)

    def test_strict_reading(self):
        self.assertEqual(self.build()[0], 0)
        body = (self.out / "example-sets.json").read_bytes()
        mirror.parse_index(body)
        bad = [
            body.replace(b'"schema": 1,', b'"schema": 1, "schema": 1,'),
            body.replace(b'"schema": 1,', b'"schema": 1, "extra": 0,'),
            body.replace(b'"schema": 1,', b'"schema": 2,'),
            body.replace(b'"draft": false', b'"draft": true', 1),
            body.replace(b'"version": "0.3.0"', b'"version": "0.3.1"'),
            body.replace(b'"expires": "2026-12-23T08:00:00Z"', b'"expires": "2027-01-23T08:00:00Z"'),
            body.replace(b'"sequence": 1', b'"sequence": 1.0'),
            body + b" " * mirror.MAX_INDEX,
        ]
        for text in bad:
            with self.assertRaises(mirror.Failure):
                mirror.parse_index(text)
        document = json.loads(body)
        document["releases"] = [dict(document["releases"][1], tag=f"v1.0.{i}", version=f"1.0.{i}") for i in range(31)]
        with self.assertRaises(mirror.Failure):
            mirror.parse_index(json.dumps(document).encode())

    @unittest.skipUnless(openssl(), "OpenSSL 3 is not installed")
    def test_sign_verify_tamper_and_expiry(self):
        tool = openssl()
        self.assertEqual(self.build()[0], 0)
        index = self.out / "example-sets.json"
        # A test key encrypted with a known passphrase, read from a file by openssl.
        passphrase = self.temp / "pass.txt"
        passphrase.write_text("test passphrase only\n", encoding="ascii")
        key = self.temp / "test.key.pem"
        subprocess.run([tool, "genpkey", "-algorithm", "ED25519", "-aes-256-cbc", "-pass", f"file:{passphrase}", "-out", str(key)],
                       check=True, capture_output=True)
        self.assertIn(b"ENCRYPTED PRIVATE KEY", key.read_bytes())
        public_pem = self.temp / "test.pub.pem"
        subprocess.run([tool, "pkey", "-in", str(key), "-passin", f"file:{passphrase}", "-pubout", "-out", str(public_pem)],
                       check=True, capture_output=True)
        code, output = run("sign", "--key", key, "--pass-file", passphrase, index)
        self.assertEqual(code, 0, output)
        self.assertNotIn("test passphrase only", output)
        signature = (self.out / "example-sets.json.sig").read_bytes()
        self.assertTrue(signature.endswith(b"\n") and len(base64.b64decode(signature)) == 64)

        # openssl's signature is the RFC 8032 one: the same bytes as this module's signer with that seed.
        der = subprocess.run([tool, "pkey", "-in", str(key), "-passin", f"file:{passphrase}", "-outform", "DER"],
                             check=True, capture_output=True).stdout
        seed = der[-32:]
        self.assertEqual(mirror.ed25519_sign(seed, index.read_bytes()), base64.b64decode(signature))
        public_b64 = base64.b64encode(mirror.ed25519_public_key(seed)).decode()

        verify = ("verify", "--now", "2026-12-10T00:00:00Z")
        self.assertEqual(run(*verify, "--pub", public_pem, index)[0], 0)
        self.assertEqual(run(*verify, "--pub", public_b64, "--repo", REPO, index)[0], 0)
        # Either of two keys (current and next).
        other = base64.b64encode(mirror.ed25519_public_key(b"\1" * 32)).decode()
        self.assertEqual(run(*verify, "--pub", other, "--pub", public_b64, index)[0], 0)
        self.assertEqual(run(*verify, "--pub", other, index)[0], 1)
        self.assertEqual(run(*verify, "--pub", public_b64, "--repo", "example-owner/other", index)[0], 1)
        self.assertEqual(run(*verify, "--pub", public_b64, "--min-sequence", 2, index)[0], 1)
        self.assertEqual(run(*verify, "--pub", public_b64, "--min-sequence", 1, index)[0], 0)
        # Expired: at and after `expires`.
        code, output = run("verify", "--now", "2026-12-23T08:00:00Z", "--pub", public_b64, index)
        self.assertEqual(code, 1)
        self.assertIn("expired", output)
        # Tampered: one byte changed.
        original = index.read_bytes()
        index.write_bytes(original.replace(b'"sequence": 1', b'"sequence": 9'))
        code, output = run(*verify, "--pub", public_b64, index)
        self.assertEqual(code, 1)
        self.assertIn("signature does not verify", output)
        index.write_bytes(original)
        # An asset outside the repository's download addresses: the launcher would skip that release.
        moved = original.replace(f"https://github.com/{REPO}/releases/download/v0.3.0/".encode(),
                                 b"https://example.invalid/v0.3.0/")
        index.write_bytes(moved)
        (self.out / "example-sets.json.sig").write_bytes(base64.b64encode(mirror.ed25519_sign(seed, moved)) + b"\n")
        code, output = run(*verify, "--pub", public_b64, index)
        self.assertEqual(code, 1)
        self.assertIn("would be skipped", output)

        # A signature made here verifies with openssl too.
        index.write_bytes(original)
        raw = self.temp / "sig.bin"
        raw.write_bytes(mirror.ed25519_sign(seed, original))
        checked = subprocess.run([tool, "pkeyutl", "-verify", "-pubin", "-inkey", str(public_pem), "-rawin", "-in", str(index),
                                  "-sigfile", str(raw)], capture_output=True)
        self.assertEqual(checked.returncode, 0, checked.stderr)

    @unittest.skipUnless(os.name == "nt" and openssl(), "needs Windows DPAPI and OpenSSL 3")
    def test_keygen_and_dpapi_signing(self):
        keys = self.temp / "keys"
        code, output = run("keygen", "--out-dir", keys, "--name", "test")
        self.assertEqual(code, 0, output)
        for suffix in ("key.pem", "pass.dpapi", "pub.pem", "pub.b64", "pub.hpp.txt"):
            self.assertTrue((keys / f"test.{suffix}").is_file(), suffix)
        self.assertIn(b"ENCRYPTED PRIVATE KEY", (keys / "test.key.pem").read_bytes())
        passphrase = mirror.dpapi((keys / "test.pass.dpapi").read_bytes(), protect=False)
        self.assertEqual(len(passphrase), 64)
        self.assertNotIn(passphrase, (keys / "test.pass.dpapi").read_bytes())
        self.assertIn("inline constexpr release_index::public_key", (keys / "test.pub.hpp.txt").read_text())
        # Owner-only: one access entry.
        acl = subprocess.run(["icacls", str(keys / "test.key.pem")], capture_output=True, text=True).stdout
        self.assertEqual(sum(":(" in line for line in acl.splitlines()), 1, acl)
        # Never overwrites.
        self.assertEqual(run("keygen", "--out-dir", keys, "--name", "test")[0], 1)

        self.assertEqual(self.build()[0], 0)
        index = self.out / "example-sets.json"
        temp_before = set(Path(tempfile.gettempdir()).glob("mirror-index-*"))
        code, output = run("sign", "--key", keys / "test.key.pem", "--pass-dpapi", keys / "test.pass.dpapi", index)
        self.assertEqual(code, 0, output)
        self.assertEqual(set(Path(tempfile.gettempdir()).glob("mirror-index-*")) - temp_before, set(),
                         "the decrypted passphrase file is gone")
        self.assertNotIn(passphrase.decode(), output)
        public = (keys / "test.pub.b64").read_text().strip()
        self.assertEqual(run("verify", "--now", "2026-12-10T00:00:00Z", "--pub", public, index)[0], 0)
        self.assertEqual(run("verify", "--now", "2026-12-10T00:00:00Z", "--pub", keys / "test.pub.pem", index)[0], 0)

    def test_a_failed_secret_file_leaves_nothing_behind(self):
        before = set(Path(tempfile.gettempdir()).glob("mirror-index-*"))
        original = mirror.write_owner_only

        def failing(path, data):
            Path(path).write_bytes(data[:1])
            raise mirror.Failure("simulated failure")
        mirror.write_owner_only = failing
        try:
            with self.assertRaises(mirror.Failure):
                with mirror.OwnerOnlySecret(b"secret"):
                    pass
        finally:
            mirror.write_owner_only = original
        self.assertEqual(set(Path(tempfile.gettempdir()).glob("mirror-index-*")) - before, set())

    def signed_index(self):
        self.assertEqual(self.build(now=None)[0], 0)  # upload checks expiry against this PC's clock
        index = self.out / "example-sets.json"
        seed = b"\2" * 32
        (self.out / "example-sets.json.sig").write_bytes(base64.b64encode(mirror.ed25519_sign(seed, index.read_bytes())) + b"\n")
        return index, base64.b64encode(mirror.ed25519_public_key(seed)).decode()

    def site(self):
        """A release list site checkout whose origin is a local bare repository."""
        origin, site = self.out / "origin.git", self.out / "site"
        quiet = {"capture_output": True, "check": True}
        subprocess.run(["git", "init", "--quiet", "--bare", "-b", "main", str(origin)], **quiet)
        subprocess.run(["git", "clone", "--quiet", str(origin), str(site)], **quiet)
        (site / "CNAME").write_text("releases.example\n")
        subprocess.run(["git", "-C", str(site), "add", "CNAME"], **quiet)
        subprocess.run(["git", "-C", str(site), "-c", "user.name=Someone", "-c", "user.email=someone@example.com",
                        "commit", "--quiet", "-m", "Site"], **quiet)
        subprocess.run(["git", "-C", str(site), "push", "--quiet", "origin", "HEAD:main"], **quiet)
        subprocess.run(["git", "-C", str(site), "branch", "--quiet", "--set-upstream-to=origin/main"], **quiet)
        subprocess.run(["git", "-C", str(site), "config", "--local", "user.name", self.PUBLISHER[0]], **quiet)
        subprocess.run(["git", "-C", str(site), "config", "--local", "user.email", self.PUBLISHER[1]], **quiet)
        return origin, site

    def test_upload_dry_run_prints_and_runs_nothing(self):
        index, public = self.signed_index()
        _, site = self.site()
        calls = []
        original = mirror.subprocess.run
        mirror.subprocess.run = lambda *a, **k: calls.append(a) or (_ for _ in ()).throw(AssertionError("ran a command"))
        try:
            code, output = run("upload", "--site", site, "--pub", public, "--dry-run", index, self.out / "example-sets.json.sig")
        finally:
            mirror.subprocess.run = original
        self.assertEqual(code, 0, output)
        self.assertEqual(calls, [])
        self.assertIn("would run: git push --quiet origin HEAD", output)
        self.assertIn("would fetch and verify: https://releases.aethyrion.org/v1/example-sets.json", output)
        self.assertIn("would fetch and verify: https://releases.aethyrion.org/v1/example-sets.json.sig", output)
        self.assertFalse((site / "v1").exists())
        # A folder that is not the site checkout is refused.
        code, output = run("upload", "--site", self.out, "--pub", public, "--dry-run", index)
        self.assertEqual(code, 1)
        self.assertIn("--site must be the checkout", output)
        # An index with a bad signature is refused before anything.
        (self.out / "example-sets.json.sig").write_bytes(base64.b64encode(b"\0" * 64) + b"\n")
        self.assertEqual(run("upload", "--site", site, "--pub", public, "--dry-run", index)[0], 1)

    def test_upload_commits_as_the_publisher_pushes_and_waits_for_the_site(self):
        index, public = self.signed_index()
        origin, site = self.site()
        signature = self.out / "example-sets.json.sig"
        served = {}  # what the fake site serves: nothing for the first two polls
        polls = []

        def fetch(url):
            polls.append(url)
            if len(polls) <= 2:
                raise mirror.urllib.error.URLError("not yet")
            return served[url]

        served["https://releases.example/v1/example-sets.json"] = index.read_bytes()
        served["https://releases.example/v1/example-sets.json.sig"] = signature.read_bytes()
        args = SimpleNamespace(pub=[public], files=[str(index)], site=str(site), base_url="https://releases.example/v1",
                               wait=60, dry_run=False)
        lines = []
        naps = []
        mirror.upload(args, log=lines.append, fetch=fetch, sleep=naps.append)
        self.assertEqual(naps, [10, 10])  # two polls before the site served the files
        self.assertTrue(any(line.startswith("published https://releases.example/v1/example-sets.json") for line in lines), lines)
        shown = subprocess.run(["git", "-C", str(origin), "log", "-1", "--format=%an <%ae>|%cn <%ce>|%B", "main"],
                               capture_output=True, text=True, check=True).stdout
        who = f"{self.PUBLISHER[0]} <{self.PUBLISHER[1]}>"
        self.assertTrue(shown.startswith(f"{who}|{who}|"), shown)
        self.assertIn("Update release lists: example-sets", shown)
        # The commit message carries no trailer lines at all.
        self.assertFalse([line for line in shown.splitlines() if re.match(r"(?i)^[a-z-]+-by:", line)], shown)
        files = subprocess.run(["git", "-C", str(origin), "ls-tree", "-r", "--name-only", "main"],
                               capture_output=True, text=True, check=True).stdout.split()
        self.assertEqual(sorted(files), [".nojekyll", "CNAME", "v1/example-sets.json", "v1/example-sets.json.sig"])
        self.assertEqual((site / "v1/example-sets.json").read_bytes(), index.read_bytes())
        # The same bytes again push nothing.
        lines.clear()
        mirror.upload(args, log=lines.append, fetch=lambda url: served[url], sleep=naps.append)
        self.assertIn("the site already holds these bytes; nothing to push", lines)
        # A site that never serves the new bytes fails after --wait, and uncommitted changes are refused.
        args.wait = 20
        with self.assertRaises(mirror.Failure):
            mirror.upload(args, log=lines.append, fetch=lambda url: b"old", sleep=naps.append)
        # A checkout without its own identity is refused before anything is copied.
        subprocess.run(["git", "-C", str(site), "config", "--local", "--unset", "user.email"], capture_output=True, check=True)
        with self.assertRaisesRegex(mirror.Failure, "no local user.email"):
            mirror.upload(args, log=lines.append, fetch=lambda url: served[url], sleep=naps.append)
        subprocess.run(["git", "-C", str(site), "config", "--local", "user.email", self.PUBLISHER[1]], capture_output=True, check=True)
        (site / "stray.txt").write_text("x")
        with self.assertRaisesRegex(mirror.Failure, "uncommitted changes"):
            mirror.upload(args, log=lines.append, fetch=lambda url: served[url], sleep=naps.append)


    def test_resign_all_signs_every_repository_uploads_once_and_checks_each(self):
        calls = []
        names = ("build", "sign", "verify", "upload", "check_live")
        originals = {name: getattr(mirror, name) for name in names}
        for name in names:
            setattr(mirror, name, lambda args, log=print, name=name: calls.append((name, vars(args).copy())))
        log = self.out / "resign.log"
        try:
            code, output = run("resign-all", "--keys-dir", self.out / "keys", "--out", self.out / "index", "--site",
                               self.out / "site", "--log", log)
        finally:
            for name, function in originals.items():
                setattr(mirror, name, function)
        self.assertEqual(code, 0, output)
        self.assertEqual([name for name, _ in calls], ["build", "sign", "verify"] * len(mirror.REPOS) + ["upload"] + ["check_live"] * len(mirror.REPOS))
        self.assertEqual([args["repo"] for name, args in calls if name == "build"], list(mirror.REPOS))
        signing = [args for name, args in calls if name == "sign"]
        self.assertTrue(all(args["key"].endswith("key-1.key.pem") and args["pass_dpapi"].endswith("key-1.pass.dpapi")
                            and args["pass_file"] is None for args in signing))
        upload = next(args for name, args in calls if name == "upload")
        self.assertEqual([Path(name).name for name in upload["files"]], [f"{mirror.repo_name(repo)}.json" for repo in mirror.REPOS])
        self.assertEqual(upload["base_url"], mirror.BASE_URL)
        written = log.read_text(encoding="utf-8").splitlines()
        self.assertTrue(written[0].endswith(f"resign-all: {len(mirror.REPOS)} repositories, key key-1") and written[-1].endswith("resign-all: done"))
        # A failure is logged and stops the run with a non-zero exit.
        mirror.build = lambda args, log=print: (_ for _ in ()).throw(mirror.Failure("gh failed"))
        try:
            code, _ = run("resign-all", "--keys-dir", self.out / "keys", "--out", self.out / "index", "--site",
                          self.out / "site", "--log", log)
        finally:
            mirror.build = originals["build"]
        self.assertEqual(code, 1)
        self.assertTrue(log.read_text(encoding="utf-8").splitlines()[-1].endswith("FAILED: gh failed"))


class CheckLive(unittest.TestCase):
    """check-live with canned GitHub data and a canned web host: nothing leaves this process."""

    asset, write_feed, build, tearDown = Tool.asset, Tool.write_feed, Tool.build, Tool.tearDown

    SEED = bytes(range(32))
    LIVE = "https://mirror.invalid/releases/v1"

    def setUp(self):
        Tool.setUp(self)
        self.served = {}
        self.fetched = []
        original_fetch, original_urlopen = mirror.fetch_live, mirror.urllib.request.urlopen

        def serve(url):
            self.fetched.append(url)
            if url not in self.served:
                raise mirror.urllib.error.HTTPError(url, 404, "Not Found", None, None)
            return self.served[url]

        def refuse(*args, **kwargs):
            raise AssertionError("check-live tests must not open a network connection")

        mirror.fetch_live, mirror.urllib.request.urlopen = serve, refuse
        self.addCleanup(setattr, mirror, "fetch_live", original_fetch)
        self.addCleanup(setattr, mirror.urllib.request, "urlopen", original_urlopen)
        self.public = base64.b64encode(mirror.ed25519_public_key(self.SEED)).decode()

    def publish(self, seed=None):
        body = (self.out / "example-sets.json").read_bytes()
        signature = base64.b64encode(mirror.ed25519_sign(seed or self.SEED, body)) + b"\n"
        self.served = {f"{self.LIVE}/example-sets.json": body, f"{self.LIVE}/example-sets.json.sig": signature}

    def check(self, *extra):
        return run("check-live", "--repo", REPO, "--base", self.LIVE + "/", "--releases-json", self.releases,
                   "--now", "2026-12-10T00:00:00Z", "--pub", self.public, *extra)

    def test_passes_when_the_live_index_lists_the_newest_release(self):
        self.assertEqual(self.build()[0], 0)
        self.publish()
        code, output = self.check()
        self.assertEqual(code, 0, output)
        self.assertIn("lists set-v0.2.11-beta.1, the newest release, with all 5 assets", output)
        self.assertEqual(self.fetched, [f"{self.LIVE}/example-sets.json", f"{self.LIVE}/example-sets.json.sig"])

    def test_fails_when_a_new_release_was_published_without_a_new_index(self):
        self.assertEqual(self.build()[0], 0)
        self.publish()
        self.feed.insert(1, {"tag_name": "set-v0.2.12", "draft": False, "prerelease": False,
                             "published_at": "2026-12-09T12:00:00Z", "assets": [self.asset("set-v0.2.12", "set.json", b"{}")]})
        self.releases.write_text(json.dumps(self.feed), encoding="utf-8")
        code, output = self.check()
        self.assertEqual(code, 1)
        self.assertIn("does not list set-v0.2.12, the newest release", output)
        self.assertIn("Run build, sign and upload", output)

    def test_fails_when_the_newest_release_gained_an_asset_after_the_index(self):
        self.assertEqual(self.build()[0], 0)
        self.publish()
        self.feed[1]["assets"].append(self.asset("set-v0.2.11-beta.1", "late-upload.zip", b"late"))
        self.releases.write_text(json.dumps(self.feed), encoding="utf-8")
        code, output = self.check()
        self.assertEqual(code, 1)
        self.assertIn("without late-upload.zip", output)

    def test_fails_when_the_live_index_is_missing_unsigned_expired_or_for_another_repo(self):
        self.assertEqual(self.build()[0], 0)
        code, output = self.check()
        self.assertEqual(code, 1)
        self.assertIn("404", output)
        self.publish(seed=b"\2" * 32)
        code, output = self.check()
        self.assertEqual(code, 1)
        self.assertIn("signature does not verify", output)
        self.publish()
        self.assertEqual(self.check()[0], 0)
        code, output = run("check-live", "--repo", REPO, "--base", self.LIVE, "--releases-json", self.releases,
                           "--now", "2026-12-24T00:00:00Z", "--pub", self.public)
        self.assertEqual(code, 1)
        self.assertIn("expired", output)
        code, output = run("check-live", "--repo", "example-owner/example-sets-other", "--base", self.LIVE,
                           "--releases-json", self.releases, "--now", "2026-12-10T00:00:00Z", "--pub", self.public)
        self.assertEqual(code, 1)
        self.assertIn("404", output)
        # Without --pub the launcher's own keys decide, and they never trust a test key.
        code, output = run("check-live", "--repo", REPO, "--base", self.LIVE, "--releases-json", self.releases,
                           "--now", "2026-12-10T00:00:00Z")
        self.assertEqual(code, 1)
        self.assertIn("signature does not verify", output)

    def test_reads_the_launcher_keys_but_not_the_fixture_key(self):
        keys = mirror.launcher_keys()
        self.assertEqual(len(keys), 2)
        fixture_seed = hashlib.sha256(b"show-pc release index fixture key").digest()
        self.assertNotIn(mirror.ed25519_public_key(fixture_seed), keys)

    def test_only_https_is_fetched(self):
        with self.assertRaises(mirror.Failure):
            CheckLive.real_fetch("http://mirror.invalid/releases/v1/example-sets.json")


CheckLive.real_fetch = staticmethod(mirror.fetch_live)


if __name__ == "__main__":
    unittest.main(verbosity=2)
