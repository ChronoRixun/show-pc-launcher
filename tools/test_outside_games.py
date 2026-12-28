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
import subprocess
import tempfile
from types import SimpleNamespace
import unittest
import zipfile

HERE = Path(__file__).resolve().parent
_spec = importlib.util.spec_from_file_location("outside_games", HERE / "outside-games.py")
tool = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(tool)
mirror = tool.MIRROR

NOW = "2026-12-24T12:00:00Z"
SEED = bytes([21]) * 32


def made_up_zip(files):
    stream = io.BytesIO()
    with zipfile.ZipFile(stream, "w", zipfile.ZIP_DEFLATED) as archive:
        for name, data in files:
            entry = name if isinstance(name, zipfile.ZipInfo) else zipfile.ZipInfo(name)
            archive.writestr(entry, data)
    return stream.getvalue()


# As the authors' packaging scripts write it: empty folders are entries of their own.
ORDINARY = [("Example.exe", b"program"), ("README.md", b"read me"), ("vfs/dev_hdd0/", b""), ("gamedata/trophies/", b"")]
PACKAGE = made_up_zip(ORDINARY)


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

    def test_needs_are_known_words_each_once(self):
        def change(needs):
            games = copy.deepcopy(self.games)
            games[0]["releases"][0]["needs"] = needs
            return games
        for good in ([], ["directx12"], ["avx2", "fma", "directx12"]):
            tool.check_games(change(good))
        for wrong in (None, "avx2", ["AVX2"], ["avx2", "avx2"], ["avx512"], [7], [["avx2"]]):
            with self.assertRaises(tool.Failure, msg=repr(wrong)):
                tool.check_games(change(wrong))

    SERVER = {"program": "server/python/python.exe", "arguments": ["-B", "{program}/server/server.py", "--port", "{port}", "--profile-dir", "{progress}"],
              "ready": "/health", "game_arguments": ["--online", "--server-port={port}"], "content": ["items.xml"],
              "from_folder": ["-B", "{program}/server/read.py", "--dump", "{game}", "--out", "{content}"], "from_image": []}

    def test_a_server_follows_the_launchers_rules(self):
        def change(**values):
            games = copy.deepcopy(self.games)
            games[0]["releases"][0]["server"] = {**self.SERVER, **values}
            return games
        tool.check_games(change())
        tool.check_games(change(content=[], from_folder=[]))
        tool.check_games(change(from_image=["-B", "{read_image}", "{game}", "{content}"]))
        script = "{program}/server/server.py"
        for code in (["-c", "print(1)"], ["-B", "-c", "print(1)", script], ["-m", "http.server"], ["-"], ["-B", "-X", "dev", script], ["-B", "{game}/x.py"], ["-B"],
                     [script], ["-B", "{program}/../x.py"], ["-B", "x.py"], ["-B", "{program}/x.py"], ["-B", "{program}/server/python/timeit.py"], ["-B", "{program}/server/server"]):
            for wrong in ({"arguments": [*code, "{progress}"]}, {"from_folder": code}):
                with self.assertRaisesRegex(tool.Failure, "must start with -B and a script of the ZIP", msg=repr(wrong)):
                    tool.check_games(change(**wrong))
            with self.assertRaisesRegex(tool.Failure, "the launcher's own reader"):
                tool.check_games(change(from_image=code))
        for word in ("\\\\pc\\share", "//pc/share", "/x", "C:/x", "{content}/../x", "--out={program}/server", "--out=/x"):
            for wrong in ({"arguments": ["-B", script, "{progress}", word]}, {"from_folder": ["-B", script, word]}):
                with self.assertRaisesRegex(tool.Failure, "may not name another place", msg=repr(wrong)):
                    tool.check_games(change(**wrong))
        for wrong in ({"arguments": ["-B", script, "{progress}", "--dump", "{game}"]}, {"from_folder": ["-B", script, "--out", "{game}"]},
                      {"from_folder": ["-B", script, "--log-file={game}/x"]}):
            with self.assertRaisesRegex(tool.Failure, "may only read the player's copy", msg=repr(wrong)):
                tool.check_games(change(**wrong))
        for word in ("--data=x", "--server-host=example.org", "--server-port=80", "--online-id=x", "/x", "{port}", "--server-port={progress}"):
            with self.assertRaisesRegex(tool.Failure, "game_arguments may have", msg=word):
                tool.check_games(change(game_arguments=[word]))
        for wrong in ({"program": "../python.exe"}, {"program": "server/start.bat"}, {"program": "/python.exe"}, {"ready": "health"},
                      {"arguments": "-B"}, {"arguments": ["{progress}", "{later}"]}, {"arguments": ["{progress}", 'a"b']}, {"arguments": ["{progress}", ""]},
                      {"arguments": ["--port", "{port}"]}, {"from_folder": ["{port}"]}, {"content": ["../items.xml"]}, {"from_folder": []},
                      {"game_arguments": ["{"]}, {"later": 1}):
            with self.assertRaises(tool.Failure, msg=repr(wrong)):
                tool.check_games(change(**wrong))
        without = change()
        del without[0]["releases"][0]["server"]["ready"]
        with self.assertRaises(tool.Failure):
            tool.check_games(without)

    def test_copies_data_is_true_or_false(self):
        for value, right in ((True, True), (False, True), (0, False), ("no", False), (None, False)):
            games = copy.deepcopy(self.games)
            games[0]["releases"][0]["copies_data"] = value
            if right:
                tool.check_games(games)
            else:
                self.assertRaises(tool.Failure, tool.check_games, games)

    def test_check_zip_looks_for_the_servers_files(self):
        package = self.temp / "with-server.zip"
        names = ["Example.exe", "server/python/python.exe", "server/server.py", "server/read.py"]
        def write(files):
            with zipfile.ZipFile(package, "w") as archive:
                for name in files:
                    archive.writestr(name, "x")
        write(names)
        tool.check_server_files(package, self.SERVER)
        for missing in names[1:]:
            write([name for name in names if name != missing])
            with self.assertRaisesRegex(tool.Failure, missing):
                tool.check_server_files(package, self.SERVER)

    def test_check_zip_compares_name_size_and_hash(self):
        package = self.temp / "Example-0.5.0-win64.zip"
        check = lambda: run("check-zip", "--approved", self.approved, "--game", "fixture1", "--version", "0.5.0",
                            "--program", "Example.exe", package)
        package.write_bytes(PACKAGE)
        self.assertEqual(check()[0], 0)
        package.write_bytes(PACKAGE[:-1] + b"X")
        code, text = check()
        self.assertEqual(code, 1)
        self.assertIn("sha256", text)
        self.assertEqual(run("check-zip", "--approved", self.approved, "--game", "fixture1", "--version", "0.6.0", package)[0], 1)

    def test_check_zip_applies_the_launchers_rules(self):
        def problem(files):
            path = self.temp / "case.zip"
            path.write_bytes(made_up_zip(files))
            try:
                return tool.check_archive(path, "Example.exe")
            except mirror["Failure"] as error:
                return str(error)

        self.assertEqual(problem(ORDINARY), [])
        program = ("Example.exe", b"program")
        for name in ("../x", "/x", "a//x", "C:/x", "x.", "x ", "CON.txt", "com1", "a/nul", "x:y", "a\x01"):
            self.assertIn("unsafe name", problem([program, (name, b"x")]), name)
        # zipfile writes '/' for a backslash, so this name is put into the finished file.
        path = self.temp / "backslash.zip"
        path.write_bytes(made_up_zip([program, ("a#x", b"x")]).replace(b"a#x", b"a\\x"))
        with self.assertRaisesRegex(mirror["Failure"], "unsafe name"):
            tool.check_archive(path, "Example.exe")
        self.assertIn("isn't at the top", problem([("bin/Example.exe", b"x")]))
        self.assertIn("isn't at the top", problem([("Example.exe", b"")]))
        self.assertIn("twice", problem([program, ("EXAMPLE.EXE", b"x")]))
        self.assertIn("twice", problem([program, ("data", b"x"), ("Data/", b"")]))
        self.assertIn("is a file", problem([program, ("data", b"x"), ("Data/x", b"x")]))
        link = zipfile.ZipInfo("link")
        link.create_system, link.external_attr = 3, 0o120777 << 16
        self.assertIn("link", problem([program, (link, b"target")]))
        for name in ("game/EBOOT.ELF", "disc.dkey", "disc.iso", "a.sdat"):
            self.assertIn("part of a game or a key", problem([program, (name, b"x")]), name)
        value = b"a1" * 16
        found = problem([program, ("Play.bat", b"set KEY=" + value), ("notes.txt", b"c" * 64)])
        self.assertEqual(found, ["Play.bat: has a value shaped like a disc key", "Play.bat: a second program or script"])
        self.assertNotIn(value.decode(), " ".join(found))

    def test_names_have_to_be_stored_as_utf8(self):
        file = self.temp / "example.zip"
        with zipfile.ZipFile(file, "w") as archive:
            archive.writestr("Example.exe", b"program")
            archive.writestr("L\u00e9eme.txt", b"read me")
        self.assertEqual(tool.check_archive(file, "Example.exe")[0:0], [])
        data = file.read_bytes()
        name = "L\u00e9eme.txt".encode()
        # As an old packer writes it: without the UTF-8 flag and in the DOS code page, one byte shorter.
        self.assertIn(name, data)
        old = made_up_zip([("Example.exe", b"program"), ("LXeme.txt", b"read me")]).replace(b"LXeme.txt", b"L\x82eme.txt")
        file.write_bytes(old)
        with self.assertRaisesRegex(tool.Failure, "isn't stored as UTF-8"):
            tool.check_archive(file, "Example.exe")

    def test_key_shaped_values_are_counted_in_files_of_any_size(self):
        value, longer = b"a1" * 16, b"c" * 64
        controller = b"03000000" + b"5" * 24 + b",Example Pad,a:b0,b:b1,platform:Windows,"
        text = b"\0".join([value, longer, controller, b"x" * 700, value + b",", controller, b"y" * 900, longer, value])
        for size in (1, 7, 200, 401, 4096):  # every way a value can be cut in two
            self.assertEqual(tool.key_values(io.BytesIO(text), size), (5, 2), size)
        self.assertEqual(tool.key_values(io.BytesIO(b"")), (0, 0))
        large = io.BytesIO(b"\0" * (33 * 1024 ** 2) + value)
        self.assertEqual(tool.key_values(large), (1, 0))

    def test_a_program_with_its_own_discord_status_is_named(self):
        file = self.temp / "example.zip"
        for text, expected in ((b"\\\\?\\pipe\\Discord-ipc-0", True), ("DISCORD".encode("utf-16-le"), True), (b"disco record", False)):
            with zipfile.ZipFile(file, "w", zipfile.ZIP_DEFLATED) as archive:
                archive.writestr("Example.exe", b"\0" * 4093 + text + b"\0" * 99)
            with zipfile.ZipFile(file) as archive:
                for size in (4096, 1 << 20):
                    self.assertEqual(tool.mentions(archive, archive.infolist()[0], b"discord", size), expected, (text, size))

    def test_the_known_programs_come_from_the_launcher(self):
        programs = tool.known_programs()
        self.assertEqual({key: entry[1:] for key, entry in programs.items()}, {"show15": ("MLB15Recomp.exe", True), "show16": ("MLB16Recomp.exe", False)})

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


class Upload(unittest.TestCase):
    """The whole way out and back with a local Git folder as the site. Nothing here may reach a real address."""
    BASE = "https://releases.example/v1"
    OTHER = bytes([22]) * 32

    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="outside-upload-test-", ignore_cleanup_errors=True)
        self.addCleanup(temp.cleanup)
        self.temp = Path(temp.name)
        # Show 16 stands for any game here, also while it isn't for players.
        self.real_programs = tool.known_programs
        self.addCleanup(setattr, tool, "known_programs", self.real_programs)
        tool.known_programs = lambda: {game: (*entry[:2], True) for game, entry in self.real_programs().items()}
        self.origin, self.site = self.temp / "origin.git", self.temp / "site"
        self.git(None, "init", "--quiet", "--bare", "-b", "main", self.origin)
        self.git(None, "clone", "--quiet", self.origin, self.site)
        for key, value in (("user.name", "Example Publisher"), ("user.email", "publisher@example.com")):
            self.git(self.site, "config", "--local", key, value)
        (self.site / "CNAME").write_text("releases.example\n")
        (self.site / "v1").mkdir()
        (self.site / "v1/other.json").write_text("{}")
        self.git(self.site, "add", ".")
        self.git(self.site, "commit", "--quiet", "-m", "Site")
        self.git(self.site, "push", "--quiet", "origin", "HEAD:main")
        self.git(self.site, "branch", "--quiet", "--set-upstream-to=origin/main")
        self.start = self.head()
        self.keys = [base64.b64encode(mirror["ed25519_public_key"](SEED)).decode()]
        self.approved = self.temp / "approved.json"
        self.on_github = {}
        # Whoever forgets to pass the local stand-ins gets an error instead of the real place.
        for name in ("fetch_live",):
            original = mirror[name]
            mirror[name] = lambda *_: (_ for _ in ()).throw(AssertionError("a test asked the real address"))
            self.addCleanup(mirror.__setitem__, name, original)
        original = tool.github_assets
        tool.github_assets = lambda *_: (_ for _ in ()).throw(AssertionError("a test asked GitHub"))
        self.addCleanup(setattr, tool, "github_assets", original)

    def git(self, folder, *arguments):
        where = ["-C", str(folder)] if folder else []
        return subprocess.run(["git", *where, "-c", "commit.gpgsign=false", *map(str, arguments)], capture_output=True, check=True).stdout

    def head(self):
        return self.git(self.origin, "rev-parse", "main").decode().strip()

    def fetch(self, url):
        """The site: serves what the origin holds, as GitHub Pages does."""
        self.assertTrue(url.startswith(self.BASE + "/"), url)
        try:
            return self.git(self.origin, "show", "main:v1/" + url.rsplit("/", 1)[1])
        except subprocess.CalledProcessError:
            raise tool.urllib.error.HTTPError(url, 404, "Not Found", {}, None) from None

    def version(self, number, game="show16", repo="kelvin-quida/mlb-16-recomp", **more):
        name, digest = f"Example-{number}-win64.zip", hashlib.sha256(number.encode()).hexdigest()
        self.on_github.setdefault((repo, number), {})[name] = (1000, digest)
        return {"tag": number, "version": number, "name": name, "size": 1000, "sha256": digest, "min_launcher": "1.9.17", **more}

    def make(self, releases, withdrawn=(), offered=True, seed=SEED, name="next", previous=True, extra=(), days=14):
        out = self.temp / name
        games = [{"game": "show16", "repo": "kelvin-quida/mlb-16-recomp", "offered": offered, "releases": releases, "withdrawn": list(withdrawn)}, *extra]
        self.approved.write_text(json.dumps({"games": games}), encoding="utf-8")
        live = self.temp / "live.json"
        with contextlib.suppress(tool.urllib.error.HTTPError):
            live.write_bytes(self.fetch(self.BASE + "/outside-games.json"))
        code, text = run("build", "--approved", self.approved, "--out", out, "--days", days, *(["--previous", live] if previous and live.exists() else []))
        self.assertEqual(code, 0, text)
        return self.sign(out / "outside-games.json", seed)

    def sign(self, path, seed=SEED):
        path.with_name(path.name + ".sig").write_bytes(base64.b64encode(mirror["ed25519_sign"](seed, tool.DOMAIN + path.read_bytes())) + b"\n")
        return path

    def upload(self, path, publish=None, fetch=None, wait=20, base=None, pub=None, unwithdraw=None):
        lines = []
        args = SimpleNamespace(list=str(path), site=str(self.site), publish=publish, wait=wait, base_url=base or self.BASE, pub=pub or self.keys,
                               unwithdraw=unwithdraw)
        done = tool.upload(args, fetch=fetch or self.fetch, assets=lambda repo, tag: self.on_github.get((repo, tag), {}),
                           sleep=lambda _: None, log=lines.append)
        return done, "\n".join(lines)

    def publish(self, path):
        done, text = self.upload(path, hashlib.sha256(path.read_bytes()).hexdigest())
        self.assertTrue(done, text)
        return text

    def restore(self, *flags, withdraw=None):
        text = io.StringIO()
        args = SimpleNamespace(site=str(self.site), out=str(self.temp / "back"), off="--off" in flags, withdraw=withdraw, now=None, base_url=self.BASE, pub=self.keys)
        with contextlib.redirect_stdout(text):
            tool.restore(args, fetch=self.fetch)
        path = self.temp / "back/outside-games.json"
        self.assertFalse(path.with_name(path.name + ".sig").exists(), "never signed by itself")
        return path, json.loads(path.read_bytes()), text.getvalue()

    def refused(self, pattern, path, *args, **more):
        before = self.head(), self.git(self.site, "rev-parse", "HEAD"), self.git(self.site, "status", "--porcelain")
        with self.assertRaisesRegex(tool.Failure, pattern):
            self.upload(path, *args, **more)
        self.assertEqual((self.head(), self.git(self.site, "rev-parse", "HEAD"), self.git(self.site, "status", "--porcelain")), before)

    def test_a_game_that_isnt_for_players_never_gets_on_the_list(self):
        tool.known_programs = self.real_programs
        self.refused("show16 isn't for players yet", self.make([self.version("0.5.2")]))

    def test_without_the_word_nothing_changes(self):
        path = self.make([self.version("0.5.2", needs=["avx2"])])
        done, text = self.upload(path)
        digest = hashlib.sha256(path.read_bytes()).hexdigest()
        self.assertFalse(done)
        self.assertIn(f"DRY RUN: nothing was changed. This list's SHA-256, which --publish needs: {digest}", text)
        self.assertIn("would run: git push --quiet origin HEAD", text)
        self.assertIn("+ show16 (kelvin-quida/mlb-16-recomp): version 0.5.2", text)
        self.assertIn("needs avx2", text)
        self.assertEqual((self.head(), self.git(self.site, "status", "--porcelain")), (self.start, b""))
        self.assertFalse((self.site / "v1/outside-games.json").exists())
        # Another list's word, a part of it, or just "yes" isn't enough.
        for word in ("yes", digest[:12], digest.upper(), hashlib.sha256(b"").hexdigest()):
            self.refused("must be the SHA-256 the dry run printed", path, word)

    def test_publish_reads_back_and_the_second_time_does_nothing(self):
        path = self.make([self.version("0.5.2")])
        slow = []

        def fetch(url):  # the site still serves the old state for a while, and the signature comes last
            slow.append(url)
            if len(slow) < 4:
                raise tool.urllib.error.HTTPError(url, 404, "Not Found", {}, None)
            return self.fetch(url)
        done, text = self.upload(path, hashlib.sha256(path.read_bytes()).hexdigest(), fetch=fetch)
        self.assertTrue(done)
        self.assertIn("LIVE and read back: sequence 1", text)
        self.assertEqual(self.fetch(self.BASE + "/outside-games.json"), path.read_bytes())
        files = self.git(self.origin, "show", "--name-only", "--format=%an|%B", "main").decode().split()
        self.assertEqual(files[-2:], ["v1/outside-games.json", "v1/outside-games.json.sig"])
        self.assertNotIn("-by:", " ".join(files).lower())
        after = self.head()
        self.assertEqual(self.upload(path, "anything")[1].split(":")[0], "already live")
        self.assertEqual(self.head(), after)

    def test_a_bad_list_never_gets_to_the_site(self):
        self.publish(self.make([self.version("0.5.1")]))
        good = [self.version("0.5.2")]
        self.refused("signature does not verify", self.make(good, seed=self.OTHER))
        path = self.make(good)
        path.write_bytes(path.read_bytes().replace(b'"offered": true', b'"offered": false'))
        self.refused("signature does not verify", path)
        self.refused("isn't higher than the live list's 1", self.make(good, name="fresh", previous=False))
        stranger = self.make(good, extra=[{"game": "show99", "repo": "a/b", "offered": True, "releases": [], "withdrawn": []}])
        self.refused("doesn't know show99", stranger)
        # GitHub has another file than the one in the list, or none.
        path = self.make(good)
        self.on_github["kelvin-quida/mlb-16-recomp", "0.5.2"] = {good[0]["name"]: (1000, "0" * 64)}
        self.refused("on GitHub", path)
        self.on_github["kelvin-quida/mlb-16-recomp", "0.5.2"] = {}
        self.refused("missing", path)

    def test_an_address_in_trouble_is_not_an_empty_one(self):
        path = self.make([self.version("0.5.2")])
        word = hashlib.sha256(path.read_bytes()).hexdigest()

        def broken(url):
            raise tool.urllib.error.HTTPError(url, 503, "Unavailable", {}, None)
        self.refused("can't be read", path, word, fetch=broken)

        def offline(url):
            raise tool.urllib.error.URLError("no connection")
        self.refused("can't be read", path, word, fetch=offline)

    def test_the_real_address_takes_no_other_key(self):
        path = self.make([self.version("0.5.2")])
        self.refused("only checked with the launcher's own keys", path, base=mirror["BASE_URL"])
        # And with the launcher's own keys this test list is refused before anything is asked.
        with self.assertRaisesRegex(tool.Failure, "signature does not verify"):
            tool.upload(SimpleNamespace(list=str(path), site=str(self.site), publish=None, wait=0, base_url=mirror["BASE_URL"], pub=None))

    def test_a_push_that_fails_leaves_no_commit_behind(self):
        path = self.make([self.version("0.5.2")])
        hook = self.origin / "hooks/pre-receive"
        hook.write_text("#!/bin/sh\nexit 1\n", newline="\n")
        hook.chmod(0o755)
        self.refused("git push", path, hashlib.sha256(path.read_bytes()).hexdigest())
        self.assertFalse((self.site / "v1/outside-games.json").exists())

    def test_a_site_somebody_works_in_is_left_alone(self):
        path = self.make([self.version("0.5.2")])
        word = hashlib.sha256(path.read_bytes()).hexdigest()
        (self.site / "stray.txt").write_text("x")
        self.refused("uncommitted changes", path, word)
        self.git(self.site, "add", "stray.txt")
        self.git(self.site, "commit", "--quiet", "-m", "Not pushed")
        self.refused("never pushed", path, word)

    def test_pushed_but_not_served_is_said(self):
        path = self.make([self.version("0.5.2")])

        def old(url):
            raise tool.urllib.error.HTTPError(url, 404, "Not Found", {}, None)
        with self.assertRaisesRegex(tool.Failure, "pushed, but the site doesn't serve it after 20 s"):
            self.upload(path, hashlib.sha256(path.read_bytes()).hexdigest(), fetch=old)
        self.assertEqual(self.upload(path)[1].split(":")[0], "already live")

    def test_the_way_back_brings_the_last_other_content_with_a_higher_number(self):
        first = [self.version("0.5.1")]
        self.publish(self.make(first))
        self.publish(self.make(first))  # the weekly signing: the same content again
        self.publish(self.make([self.version("0.5.2"), *first], withdrawn=["0.5.0"],
                               extra=[{"game": "show15", "repo": "kelvin-quida/mlb-15-recomp", "offered": True, "withdrawn": ["0.8.1"],
                                       "releases": [self.version("0.8.2", repo="kelvin-quida/mlb-15-recomp")]}]))
        self.publish(self.make([self.version("0.5.2"), *first], withdrawn=["0.5.0"],
                               extra=[{"game": "show15", "repo": "kelvin-quida/mlb-15-recomp", "offered": True, "withdrawn": ["0.8.1"],
                                       "releases": [self.version("0.8.2", repo="kelvin-quida/mlb-15-recomp")]}]))
        path, document, text = self.restore()
        self.assertEqual(document["sequence"], 5)
        self.assertIn("from sequence 4 to the content of sequence 2", text)
        games = {game["game"]: game for game in document["games"]}
        self.assertEqual([release["version"] for release in games["show16"]["releases"]], ["0.5.1"])
        self.assertEqual(games["show16"]["withdrawn"], ["0.5.0", "0.5.2"], "what turned out bad since then stays bad, and so does the reason to go back")
        self.assertIn("0.5.2 counts as withdrawn now", text)
        self.assertIn("change the approved file the same way", text)
        self.assertEqual((games["show15"]["offered"], games["show15"]["withdrawn"]), (False, ["0.8.1"]))
        self.assertIn("LIVE and read back: sequence 5", self.publish(self.sign(path)))

    def test_the_way_back_never_offers_a_version_withdrawn_since(self):
        self.publish(self.make([self.version("0.5.1")]))
        self.publish(self.make([self.version("0.5.2")], withdrawn=["0.5.1"]))
        game = self.restore()[1]["games"][0]
        self.assertEqual((game["releases"], game["withdrawn"]), ([], ["0.5.1", "0.5.2"]))

    def test_the_way_back_isnt_undone_by_the_next_routine_build(self):
        good, bad = self.version("0.5.1"), self.version("0.5.2")
        self.publish(self.make([good]))
        self.publish(self.make([bad, good]))
        self.publish(self.sign(self.restore()[0]))
        # Nobody changed the approved file: the weekly build would offer the bad version again.
        routine = self.make([bad, good])
        self.refused("show16: 0.5.2 is withdrawn in the live list and not in this one", routine, hashlib.sha256(routine.read_bytes()).hexdigest())
        self.refused("0.5.2 is withdrawn in the live list", routine, unwithdraw=["0.5.1"])
        self.assertIn("LIVE", self.publish(self.make([good], withdrawn=["0.5.2"])))
        # On purpose it is possible, by name. And going back twice doesn't bring the bad one again.
        self.assertIn("DRY RUN", self.upload(self.make([bad, good]), unwithdraw=["0.5.2"])[1])
        self.assertNotIn("0.5.2", [release["version"] for release in self.restore()[1]["games"][0]["releases"]])

    def test_the_only_version_can_be_withdrawn_with_one_command(self):
        self.publish(self.make([self.version("0.5.1")]))
        path, document, _ = self.restore(withdraw=["show16:0.5.1"])
        game = document["games"][0]
        self.assertEqual((game["offered"], game["releases"], game["withdrawn"]), (True, [], ["0.5.1"]))
        # Even when the author has taken the file down in the meantime.
        self.on_github.clear()
        self.assertIn("LIVE", self.publish(self.sign(path)))
        with self.assertRaisesRegex(tool.Failure, "no such version"):
            self.restore(withdraw=["show16:0.5.1"])
        with self.assertRaisesRegex(tool.Failure, "no such version"):
            self.restore(withdraw=["show15:0.5.1"])
        # One that isn't listed any more can still be on somebody's PC.
        _, document, text = self.restore(withdraw=["show16:0.5.0"])
        self.assertEqual(document["games"][0]["withdrawn"], ["0.5.1", "0.5.0"])
        self.assertIn("WARNING: show16 0.5.0 isn't listed now", text)

    def test_a_missing_file_holds_up_no_withdrawal_and_is_named(self):
        good, bad = self.version("0.5.1"), self.version("0.5.2")
        live = self.make([bad, good])
        self.publish(live)
        self.on_github.clear()
        self.assertIn("WARNING, already live: show16 0.5.2", self.upload(live)[1])
        text = self.publish(self.sign(self.restore(withdraw=["show16:0.5.2"])[0]))
        self.assertIn("WARNING, already live: show16 0.5.1", text)
        self.assertIn("LIVE", text)

    def test_the_preview_shows_every_changed_field(self):
        first = self.version("0.5.2")
        self.publish(self.make([first]))
        for change in ({"copies_data": False}, {"needs": ["avx2"]}):
            text = self.upload(self.make([{**first, **change}]))[1]
            self.assertNotIn("the same content as the live list", text)

    def test_a_number_never_gets_another_file(self):
        self.publish(self.make([self.version("0.5.2")]))
        changed = {**self.version("0.5.2"), "sha256": "b" * 64}
        self.on_github["kelvin-quida/mlb-16-recomp", "0.5.2"][changed["name"]] = (1000, "b" * 64)
        self.refused("live with another SHA-256", self.make([changed]))

    def test_other_line_ends_in_the_checkout_dont_lock_the_tool(self):
        self.git(self.site, "config", "--local", "core.autocrlf", "true")
        self.publish(self.make([self.version("0.5.1")]))
        listed = self.site / "v1/outside-games.json"
        listed.unlink()
        self.git(self.site, "checkout", "--", "v1/outside-games.json")
        self.assertIn(b"\r\n", listed.read_bytes())
        self.assertIn("LIVE", self.publish(self.make([self.version("0.5.2"), self.version("0.5.1")])))

    def test_the_way_back_passes_over_lists_signed_with_an_old_key(self):
        self.publish(self.make([self.version("0.5.0")]))
        both = self.keys + [base64.b64encode(mirror["ed25519_public_key"](self.OTHER)).decode()]
        self.keys = both
        self.publish(self.make([self.version("0.5.1"), self.version("0.5.0")], seed=self.OTHER))
        self.publish(self.make([self.version("0.5.2"), self.version("0.5.1"), self.version("0.5.0")], seed=self.OTHER))
        self.keys = both[1:]  # the first key isn't used any more
        path, document, text = self.restore()
        self.assertEqual([release["version"] for release in document["games"][0]["releases"]], ["0.5.1", "0.5.0"])
        self.publish(self.sign(path, self.OTHER))
        self.publish(self.make([self.version("0.5.3")], withdrawn=["0.5.2"], seed=self.OTHER))
        self.assertIn("LIVE", self.publish(self.sign(self.restore("--off")[0], self.OTHER)))

    def test_switching_everything_off(self):
        with self.assertRaisesRegex(tool.Failure, "no list is live"):
            self.restore("--off")
        self.publish(self.make([self.version("0.5.2")], withdrawn=["0.5.0"]))
        with self.assertRaisesRegex(tool.Failure, "no earlier list"):
            self.restore()
        path, document, _ = self.restore("--off")
        self.assertEqual([(game["offered"], game["withdrawn"]) for game in document["games"]], [(False, ["0.5.0"])])
        self.on_github.clear()  # the reason may be that the files are gone
        self.publish(self.sign(path))


if __name__ == "__main__":
    unittest.main()
