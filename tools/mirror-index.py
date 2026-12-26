#!/usr/bin/env python3
"""Build, sign, verify and upload the signed release index (docs/release-index.md).

The launcher reads https://releases.aethyrion.org/v1/<name>.json and <name>.json.sig before it
asks GitHub's release API. The files are served by GitHub Pages from ChronoRixun/show-pc-releases. This tool writes those files from GitHub's own release list.

Commands:
  build   --repo ChronoRixun/<name> --out DIR [--sequence N] [--previous FILE|URL]
          Reads `gh api repos/<repo>/releases?per_page=30` (authenticated) and writes DIR/<name>.json.
          sequence = max(previous published sequence + 1, N). The previous index is --previous, else
          DIR/<name>.json when it exists. generated = now, expires = now + 14 days. A stale
          DIR/<name>.json.sig is removed.
          sha256 of each asset, in this order: the release's own checksum files (SHA256SUMS.txt,
          set.json, set-v3.json, show26-set.json; those small files are downloaded and hashed themselves), then the
          digest GitHub reports for the asset, then the asset itself when it is 64 MiB or smaller
          (downloaded and hashed). A larger asset that no checksum file lists gets sha256 null. Sources
          that disagree stop the build. So does a version the launcher cannot install (check-version).
  sign    --key KEY.pem (--pass-file FILE | --pass-dpapi FILE) INDEX.json
          Signs the exact bytes with `openssl pkeyutl -sign -rawin` and writes INDEX.json.sig (base64
          of the 64-byte Ed25519 signature). openssl reads the passphrase from the file itself
          (-passin file:), so it never appears on a command line. --pass-dpapi decrypts a
          DPAPI-protected passphrase (CurrentUser) into a temporary owner-only file that is deleted
          right after.
  verify  --pub KEY [--pub KEY] [--repo R] [--now ISO] [--min-sequence N] INDEX.json
          The launcher's rules: signature (by any --pub: a public key PEM, a file holding base64, or
          base64 text), schema, size caps, repository, expiry, sequence, asset addresses.
  upload  --site CHECKOUT --pub KEY [--base-url URL] [--wait SECONDS] [--dry-run] FILES...
          Verifies each index, refuses a site checkout with uncommitted changes, pulls it, copies each
          index and its .sig into CHECKOUT/v1/, commits them with the checkout's own local user.name and
          user.email (it refuses a checkout without them) and pushes. Then it fetches
          both back over HTTPS until GitHub Pages serves the new bytes (up to --wait, default 300 s)
          and checks the signature. --dry-run prints the steps and addresses without running them.
  check-version --tag TAG [SET.json ...]
          Run before publishing: fails when no launcher could install a release with this tag, or when a
          set file (set.json, set-v3.json, show26-set.json) names another version than the tag or one it refuses.
          Release tags compare with up to four numbers, but packages need exactly three: a hotfix
          ".1" after 0.1.15 would be offered to players and then refused.
  check-live --repo ChronoRixun/<name> [--base URL] [--pub KEY] [--releases-json FILE]
          The "publish is done" check, run after every release: fetches <base>/<name>.json and its .sig,
          verifies them (with --pub, else the keys in src/launcher/updater/release_index_keys.hpp) and
          fails unless the index lists the newest GitHub release (`gh api`, drafts and non-version tags
          left out) with every one of its assets. A valid index wins over GitHub's API in the launcher,
          so until this passes, players do not see the new release.
  resign-all --keys-dir DIR [--key key-1] --out DIR --site CHECKOUT [--repo R ...] [--log FILE]
          build, sign (with DIR/<key>.key.pem and its DPAPI passphrase) and verify the index of each of
          the five repositories, upload them in one commit, then check-live each. The weekly scheduled
          task runs this so that `expires` stays ahead. --log appends each step to a file.
  keygen  --out-dir DIR [--name release-index]
          Writes DIR/<name>.key.pem (encrypted PKCS#8, AES-256), its random 32-byte passphrase
          DPAPI-protected (CurrentUser) as DIR/<name>.pass.dpapi, and the public key as
          DIR/<name>.pub.pem, DIR/<name>.pub.b64 (raw 32 bytes) and the C++ array to paste into
          src/launcher/updater/release_index_keys.hpp (DIR/<name>.pub.hpp.txt). Refuses to overwrite.

Python standard library only, plus the openssl 3 command line tool for sign and keygen (--openssl,
the OPENSSL environment variable, PATH, or Git for Windows' copy).
"""

import argparse
import base64
import ctypes
import datetime
import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import shlex
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request

BASE_URL = "https://releases.aethyrion.org/v1"
SITE_FOLDER = "v1"  # the folder of the site checkout that BASE_URL serves
MAX_INDEX = 256 * 1024
MAX_SIGNATURE = 1024
MAX_RELEASES = 30
MAX_ASSETS = 64
MAX_LIFETIME = 31 * 24 * 3600
MAX_SEQUENCE = (1 << 53) - 1
SMALL_ASSET = 64 * 1024 * 1024
SET_FILES = ("set.json", "set-v3.json", "show26-set.json")
CHECKSUM_FILES = ("SHA256SUMS.txt", *SET_FILES)
CHECKSUM_LIMIT = 1024 * 1024
DEFAULT_DAYS = 14
USER_AGENT = "show-pc-mirror-index"
SPKI_PREFIX = bytes.fromhex("302a300506032b6570032100")


class Failure(Exception):
    pass


# ---- Ed25519 (RFC 8032), for verifying and for test fixtures; release signing uses openssl ----

_P = 2 ** 255 - 19
_L = 2 ** 252 + 27742317777372353535851937790883648493
_D = -121665 * pow(121666, _P - 2, _P) % _P
_I = pow(2, (_P - 1) // 4, _P)


def _recover_x(y, sign):
    x2 = (y * y - 1) * pow(_D * y * y + 1, _P - 2, _P) % _P
    if x2 == 0:
        return None if sign else 0
    x = pow(x2, (_P + 3) // 8, _P)
    if (x * x - x2) % _P:
        x = x * _I % _P
    if (x * x - x2) % _P:
        return None
    if (x & 1) != sign:
        x = _P - x
    return x


_BY = 4 * pow(5, _P - 2, _P) % _P
_BX = _recover_x(_BY, 0)
_B = (_BX, _BY, 1, _BX * _BY % _P)
_ZERO = (0, 1, 1, 0)


def _add(p, q):
    a = (p[1] - p[0]) * (q[1] - q[0]) % _P
    b = (p[1] + p[0]) * (q[1] + q[0]) % _P
    c = 2 * p[3] * q[3] * _D % _P
    d = 2 * p[2] * q[2] % _P
    e, f, g, h = b - a, d - c, d + c, b + a
    return (e * f % _P, g * h % _P, f * g % _P, e * h % _P)


def _multiply(scalar, point):
    result = _ZERO
    while scalar:
        if scalar & 1:
            result = _add(result, point)
        point = _add(point, point)
        scalar >>= 1
    return result


def _same(p, q):
    return (p[0] * q[2] - q[0] * p[2]) % _P == 0 and (p[1] * q[2] - q[1] * p[2]) % _P == 0


def _compress(point):
    z = pow(point[2], _P - 2, _P)
    x, y = point[0] * z % _P, point[1] * z % _P
    return (y | ((x & 1) << 255)).to_bytes(32, "little")


def _decompress(data):
    if len(data) != 32:
        return None
    y = int.from_bytes(data, "little")
    sign, y = y >> 255, y & ((1 << 255) - 1)
    if y >= _P:
        return None
    x = _recover_x(y, sign)
    return None if x is None else (x, y, 1, x * y % _P)


def _expand(seed):
    digest = hashlib.sha512(seed).digest()
    scalar = int.from_bytes(digest[:32], "little")
    scalar &= (1 << 254) - 8
    scalar |= 1 << 254
    return scalar, digest[32:]


def ed25519_public_key(seed):
    return _compress(_multiply(_expand(seed)[0], _B))


def ed25519_sign(seed, message):
    """Signs with a raw 32-byte seed. Only for test keys; release keys stay in openssl's encrypted file."""
    scalar, prefix = _expand(seed)
    public = _compress(_multiply(scalar, _B))
    r = int.from_bytes(hashlib.sha512(prefix + message).digest(), "little") % _L
    encoded_r = _compress(_multiply(r, _B))
    h = int.from_bytes(hashlib.sha512(encoded_r + public + message).digest(), "little") % _L
    return encoded_r + ((r + h * scalar) % _L).to_bytes(32, "little")


def ed25519_verify(public, message, signature):
    if len(public) != 32 or len(signature) != 64:
        return False
    a = _decompress(public)
    r = _decompress(signature[:32])
    s = int.from_bytes(signature[32:], "little")
    if a is None or r is None or s >= _L:
        return False
    h = int.from_bytes(hashlib.sha512(signature[:32] + public + message).digest(), "little") % _L
    return _same(_multiply(s, _B), _add(r, _multiply(h, a)))


# ---- versions: the launcher's rules (src/launcher/updater/release_channel.cpp) ----

_IDENTIFIER = re.compile(r"[0-9A-Za-z-]+")


def is_version(text):
    if not text or len(text) > 64:
        return False
    if "+" in text:
        text, _, build = text.partition("+")
        if any(not _IDENTIFIER.fullmatch(part) for part in build.split(".")):
            return False
    core, dash, pre = text.partition("-")
    parts = core.split(".")
    if len(parts) > 4 or any(not part.isascii() or not part.isdigit() or len(part) > 9 for part in parts):
        return False
    if dash:
        for part in pre.split("."):
            if not _IDENTIFIER.fullmatch(part) or (part.isdigit() and len(part) > 1 and part[0] == "0"):
                return False
    return True


def tag_version(tag):
    if tag[:1] in ("v", "V"):
        tag = tag[1:]
    if any("A" <= c <= "Z" for c in tag):
        return ""
    ends = [i for i in (tag.find("-"), tag.find("+")) if i >= 0]
    core = tag[:min(ends)] if ends else tag
    if any(len(part) > 1 and part[0] == "0" for part in core.split(".")):
        return ""
    return tag if is_version(tag) else ""


def version_of(tag):
    """The version a release tag names: "v<version>" or a runtime set's "set-v<version>"."""
    version = tag_version(tag)
    if not version and tag.startswith("set-"):
        version = tag_version(tag[4:])
    return version


def installable_version(version):
    """The stricter rule for what the launcher installs (versions::valid_version, src/common/versions/records.cpp)."""
    if not is_version(version) or len(version) > 48 or "+" in version or version != version.lower():
        return False
    core = version.partition("-")[0].split(".")
    return len(core) == 3 and all(len(part) == 1 or part[0] != "0" for part in core)


def check_set_version(tag, name, data):
    """A set file must name its release's version, and only versions the launcher installs."""
    try:
        document = json.loads(data)
    except ValueError:
        raise Failure(f"{tag}/{name} is not JSON") from None
    if not isinstance(document, dict):
        raise Failure(f"{tag}/{name} is not an object")
    if "version" in document and document["version"] != version_of(tag):
        raise Failure(f"{tag}/{name} is for version {document['version']!r}; the launcher refuses a set that differs from its tag")
    if name in ("show26-set.json", "set-v3.json") or document.get("game") == "show26":
        schema, required = {"show26-set.json": (1, "1.2.1"), "set.json": (2, "1.4.0"),
                            "set-v3.json": (3, None)}[name]
        if document.get("game") != "show26" or not _uint(document.get("schema")) or document["schema"] != schema:
            raise Failure(f"{tag}/{name} requires Show 26 schema {schema}")
        minimum = document.get("min_launcher")
        if required and minimum != required:
            raise Failure(f"{tag}/{name} requires min_launcher {required}")
        if not isinstance(minimum, str) or not installable_version(minimum):
            raise Failure(f"{tag}/{name} has an invalid min_launcher")
    parts = document.get("parts")
    for part in parts if isinstance(parts, list) else []:
        version = part.get("version") if isinstance(part, dict) else None
        if version is not None and not (isinstance(version, str) and installable_version(version)):
            raise Failure(f"{tag}/{name} has a part with version {version!r}, which the launcher refuses")


def check_release_version(tag):
    if not installable_version(version_of(tag)):
        raise Failure(f"{tag}: the launcher cannot install this version. It needs exactly three numbers, such as 0.1.16 or "
                      "0.1.17-beta.1. Players would be offered the release and then refused it, with no fallback to the "
                      "one before. Remove it or publish it under another version")


def utc(seconds):
    return datetime.datetime.fromtimestamp(seconds, datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def parse_utc(text):
    if not isinstance(text, str) or not re.fullmatch(r"\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z", text):
        return None
    try:
        moment = datetime.datetime.strptime(text, "%Y-%m-%dT%H:%M:%SZ").replace(tzinfo=datetime.timezone.utc)
    except ValueError:
        return None
    return int(moment.timestamp()) if moment.year >= 1970 else None


def repo_name(repo):
    match = re.fullmatch(r"([A-Za-z0-9._-]+)/([A-Za-z0-9_-][A-Za-z0-9._-]{0,99})", repo or "")
    return match[2] if match else None


def download_prefix(repo):
    return f"https://github.com/{repo}/releases/download/"


# ---- the index's strict reading (the launcher's release_index::parse and check) ----

def _no_duplicates(pairs):
    seen = {}
    for key, value in pairs:
        if key in seen:
            raise Failure("a field appears twice")
        seen[key] = value
    return seen


def _reject_constant(name):
    raise Failure(f"{name} is not JSON the launcher reads")


def _exact(obj, names, where):
    if not isinstance(obj, dict):
        raise Failure(f"{where} is not an object")
    if set(obj) != set(names):
        raise Failure(f"{where} must have exactly the fields {', '.join(names)}")


def _uint(value, limit=(1 << 64) - 1):
    return type(value) is int and 0 <= value <= limit


def parse_index(body):
    """The index as the launcher reads it (raises Failure)."""
    if not body or len(body) > MAX_INDEX:
        raise Failure("the index is empty or larger than 256 KiB")
    try:
        document = json.loads(body.decode("utf-8"), object_pairs_hook=_no_duplicates, parse_constant=_reject_constant)
    except (UnicodeDecodeError, json.JSONDecodeError) as error:
        raise Failure(f"not valid JSON: {error}") from None
    _exact(document, ("schema", "repo", "sequence", "generated", "expires", "releases"), "the index")
    if not _uint(document["schema"]) or document["schema"] != 1:
        raise Failure("schema must be 1")
    repo = document["repo"]
    if not isinstance(repo, str) or len(repo) > 200 or not repo_name(repo):
        raise Failure("repo must be owner/name")
    if not _uint(document["sequence"], MAX_SEQUENCE):
        raise Failure("sequence must be an integer from 0 to 2^53 - 1")
    generated, expires = parse_utc(document["generated"]), parse_utc(document["expires"])
    if generated is None or expires is None or expires <= generated or expires - generated > MAX_LIFETIME:
        raise Failure("generated and expires must be UTC times, expires after generated and at most 31 days later")
    releases = document["releases"]
    if not isinstance(releases, list) or len(releases) > MAX_RELEASES:
        raise Failure("releases must be a list of at most 30")
    tags = set()
    for release in releases:
        _exact(release, ("tag", "version", "prerelease", "draft", "published", "assets"), "a release")
        tag, version = release["tag"], release["version"]
        if not (isinstance(tag, str) and len(tag) <= 128 and isinstance(version, str) and len(version) <= 64 and
                type(release["prerelease"]) is bool and type(release["draft"]) is bool and
                isinstance(release["published"], str) and len(release["published"]) <= 32 and
                parse_utc(release["published"]) is not None and isinstance(release["assets"], list)):
            raise Failure(f"release {tag!r} has a field of the wrong type")
        if release["draft"]:
            raise Failure(f"release {tag} is a draft")
        if not is_version(version) or version not in (tag_version(tag), tag_version(tag[4:]) if tag.startswith("set-") else ""):
            raise Failure(f"release {tag}'s tag does not name its version {version!r}")
        if tag in tags:
            raise Failure(f"tag {tag} is listed twice")
        tags.add(tag)
        if len(release["assets"]) > MAX_ASSETS:
            raise Failure(f"release {tag} lists more than 64 assets")
        names = set()
        for asset in release["assets"]:
            _exact(asset, ("name", "size", "sha256", "url"), "an asset")
            name, digest, url = asset["name"], asset["sha256"], asset["url"]
            if not (isinstance(name, str) and 0 < len(name.encode("utf-8")) <= 255 and _uint(asset["size"]) and
                    isinstance(url, str) and len(url.encode("utf-8")) <= 2048 and
                    (digest is None or (isinstance(digest, str) and re.fullmatch(r"[0-9a-f]{64}", digest)))):
                raise Failure(f"an asset of {tag} has a field of the wrong type")
            if name in (".", "..") or any(c in name for c in "/\\:\x7f") or any(ord(c) < 0x20 for c in name) or name in names:
                raise Failure(f"asset name {name!r} of {tag} is not a plain file name, or is listed twice")
            names.add(name)
    return document


def read_public_keys(values):
    keys = []
    for value in values:
        path = Path(value)
        text = path.read_text(encoding="ascii") if path.is_file() else value
        if "-----BEGIN PUBLIC KEY-----" in text:
            der = base64.b64decode("".join(line for line in text.splitlines() if line and not line.startswith("-----")))
            if len(der) != 44 or not der.startswith(SPKI_PREFIX):
                raise Failure(f"{value} is not an Ed25519 public key")
            keys.append(der[12:])
            continue
        try:
            raw = base64.b64decode(text.strip(), validate=True)
        except ValueError:
            raise Failure(f"{value} is neither a PEM public key nor base64") from None
        if len(raw) != 32:
            raise Failure(f"{value} is not 32 bytes")
        keys.append(raw)
    return keys


def decode_signature(text):
    if len(text) > MAX_SIGNATURE:
        raise Failure("the signature file is larger than allowed")
    try:
        raw = base64.b64decode(text.rstrip(b" \t\r\n"), validate=True)
    except ValueError:
        raise Failure("the signature is not base64") from None
    if len(raw) != 64:
        raise Failure("the signature is not 64 bytes")
    return raw


def check_index(body, signature_text, keys, *, repo=None, now=None, min_sequence=None):
    """The launcher's whole check; returns (document, problems for releases it would skip)."""
    if len(body) > MAX_INDEX:
        raise Failure("the index is larger than 256 KiB")
    signature = decode_signature(signature_text)
    if not any(ed25519_verify(key, body, signature) for key in keys):
        raise Failure("the signature does not verify with the given public keys")
    document = parse_index(body)
    if repo is not None and document["repo"] != repo:
        raise Failure(f"the index is for {document['repo']}, not {repo}")
    now = int(datetime.datetime.now(datetime.timezone.utc).timestamp()) if now is None else now
    if now >= parse_utc(document["expires"]):
        raise Failure(f"the index expired at {document['expires']}")
    if min_sequence is not None and document["sequence"] < min_sequence:
        raise Failure(f"sequence {document['sequence']} is lower than {min_sequence}")
    skipped = [f"release {release['tag']} would be skipped: asset {asset['name']} is not under {download_prefix(document['repo'])}"
               for release in document["releases"] for asset in release["assets"]
               if not asset["url"].startswith(download_prefix(document["repo"]))]
    return document, skipped


# ---- openssl, DPAPI and owner-only files ----

def find_openssl(explicit=None):
    candidates = [explicit, os.environ.get("OPENSSL"), shutil.which("openssl"),
                  "C:/Program Files/Git/mingw64/bin/openssl.exe", "C:/Program Files/Git/usr/bin/openssl.exe"]
    for candidate in candidates:
        if candidate and Path(candidate).is_file():
            version = subprocess.run([candidate, "version"], capture_output=True, text=True, check=False).stdout
            match = re.match(r"OpenSSL (\d+)\.", version)
            if match and int(match[1]) >= 3:
                return candidate
    raise Failure("OpenSSL 3 was not found: pass --openssl or set OPENSSL")


def openssl(tool, *arguments, stdin=None):
    result = subprocess.run([tool, *arguments], input=stdin, capture_output=True, check=False)
    if result.returncode:
        # openssl's own message; it never contains the passphrase (read from a file).
        raise Failure(f"openssl {arguments[0]} failed: {result.stderr.decode(errors='replace').strip()}")
    return result.stdout


class _Blob(ctypes.Structure):
    _fields_ = [("size", ctypes.c_ulong), ("data", ctypes.POINTER(ctypes.c_ubyte))]


_LIBRARIES = None


def _windows():
    """Private handles to the Windows libraries (their prototypes don't touch ctypes.windll's)."""
    global _LIBRARIES
    if os.name != "nt":
        raise Failure("DPAPI and owner-only files need Windows")
    if _LIBRARIES is None:
        class Libraries:
            crypt32 = ctypes.WinDLL("crypt32")
            advapi32 = ctypes.WinDLL("advapi32")
            kernel32 = ctypes.WinDLL("kernel32")
        _LIBRARIES = Libraries
    return _LIBRARIES


def dpapi(data, protect):
    windll = _windows()
    crypt32, kernel32 = windll.crypt32, windll.kernel32
    for function in (crypt32.CryptProtectData, crypt32.CryptUnprotectData):
        function.argtypes = [ctypes.POINTER(_Blob), ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p,
                             ctypes.c_ulong, ctypes.POINTER(_Blob)]
    kernel32.LocalFree.argtypes = [ctypes.c_void_p]
    buffer = ctypes.create_string_buffer(data, len(data))
    source = _Blob(len(data), ctypes.cast(buffer, ctypes.POINTER(ctypes.c_ubyte)))
    target = _Blob()
    function = crypt32.CryptProtectData if protect else crypt32.CryptUnprotectData
    ui_forbidden = 0x1
    if not function(ctypes.byref(source), None, None, None, None, ui_forbidden, ctypes.byref(target)):
        raise Failure("DPAPI could not " + ("protect" if protect else "decrypt") + " the passphrase (CurrentUser)")
    try:
        return ctypes.string_at(target.data, target.size)
    finally:
        kernel32.LocalFree(ctypes.cast(target.data, ctypes.c_void_p))


def _user_sid():
    windll = _windows()
    advapi32, kernel32 = windll.advapi32, windll.kernel32
    kernel32.GetCurrentProcess.restype = ctypes.c_void_p
    advapi32.OpenProcessToken.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.POINTER(ctypes.c_void_p)]
    advapi32.GetTokenInformation.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_void_p, ctypes.c_ulong,
                                             ctypes.POINTER(ctypes.c_ulong)]
    advapi32.ConvertSidToStringSidW.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_wchar_p)]
    kernel32.CloseHandle.argtypes = [ctypes.c_void_p]
    kernel32.LocalFree.argtypes = [ctypes.c_void_p]
    token = ctypes.c_void_p()
    if not advapi32.OpenProcessToken(kernel32.GetCurrentProcess(), 0x0008, ctypes.byref(token)):
        raise Failure("could not read this process's user")
    try:
        size = ctypes.c_ulong()
        advapi32.GetTokenInformation(token, 1, None, 0, ctypes.byref(size))
        buffer = ctypes.create_string_buffer(size.value)
        if not advapi32.GetTokenInformation(token, 1, buffer, size, ctypes.byref(size)):
            raise Failure("could not read this process's user")
        sid = ctypes.cast(buffer, ctypes.POINTER(ctypes.c_void_p))[0]
        text = ctypes.c_wchar_p()
        if not advapi32.ConvertSidToStringSidW(ctypes.c_void_p(sid), ctypes.byref(text)):
            raise Failure("could not read this process's user")
        try:
            return text.value
        finally:
            kernel32.LocalFree(ctypes.cast(text, ctypes.c_void_p))
    finally:
        kernel32.CloseHandle(token)


class _SecurityAttributes(ctypes.Structure):
    _fields_ = [("length", ctypes.c_ulong), ("descriptor", ctypes.c_void_p), ("inherit", ctypes.c_int)]


def write_owner_only(path, data):
    """Creates `path` (it must not exist) readable and writable only by the current user."""
    windll = _windows()
    advapi32, kernel32 = windll.advapi32, windll.kernel32
    advapi32.ConvertStringSecurityDescriptorToSecurityDescriptorW.argtypes = [
        ctypes.c_wchar_p, ctypes.c_ulong, ctypes.POINTER(ctypes.c_void_p), ctypes.c_void_p]
    kernel32.CreateFileW.argtypes = [ctypes.c_wchar_p, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_void_p, ctypes.c_ulong,
                                     ctypes.c_ulong, ctypes.c_void_p]
    kernel32.CreateFileW.restype = ctypes.c_void_p
    kernel32.WriteFile.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_ulong, ctypes.POINTER(ctypes.c_ulong), ctypes.c_void_p]
    kernel32.CloseHandle.argtypes = [ctypes.c_void_p]
    kernel32.LocalFree.argtypes = [ctypes.c_void_p]
    descriptor = ctypes.c_void_p()
    if not advapi32.ConvertStringSecurityDescriptorToSecurityDescriptorW(f"D:P(A;;FA;;;{_user_sid()})", 1,
                                                                          ctypes.byref(descriptor), None):
        raise Failure("could not build an owner-only security descriptor")
    try:
        attributes = _SecurityAttributes(ctypes.sizeof(_SecurityAttributes), descriptor, 0)
        handle = kernel32.CreateFileW(str(path), 0x40000000, 0, ctypes.byref(attributes), 1, 0x80, None)
        if handle in (None, ctypes.c_void_p(-1).value):
            raise Failure(f"could not create {path}")
        try:
            written = ctypes.c_ulong()
            if not kernel32.WriteFile(handle, data, len(data), ctypes.byref(written), None) or written.value != len(data):
                raise Failure(f"could not write {path}")
        finally:
            kernel32.CloseHandle(handle)
    finally:
        kernel32.LocalFree(descriptor)


class OwnerOnlySecret:
    """A temporary owner-only file holding `data`, overwritten and deleted on exit."""

    def __init__(self, data):
        self.data = data

    def __enter__(self):
        self.folder = Path(tempfile.mkdtemp(prefix="mirror-index-"))
        self.path = self.folder / "pass.txt"
        try:
            write_owner_only(self.path, self.data)
        except BaseException:
            self.__exit__()
            raise
        return self.path

    def __exit__(self, *_):
        try:
            if self.path.exists():
                self.path.write_bytes(b"\0" * len(self.data))
                self.path.unlink()
        finally:
            shutil.rmtree(self.folder, ignore_errors=True)


# ---- build ----

def fetch(url, limit):
    if not url.startswith("https://github.com/"):
        raise Failure(f"refusing to download {url}: not a GitHub release address")
    request = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(request, timeout=60) as response:
        data = response.read(limit + 1)
    if len(data) > limit:
        raise Failure(f"{url} is larger than expected")
    return data


class AssetSource:
    """Asset bytes: from GitHub, or for offline runs and tests from DIR/<tag>/<name>."""

    def __init__(self, folder=None):
        self.folder = Path(folder) if folder else None
        self.downloaded = []

    def read(self, tag, asset, limit):
        self.downloaded.append(f"{tag}/{asset['name']}")
        if self.folder:
            path = self.folder / tag / asset["name"]
            if not path.is_file() or path.stat().st_size > limit:
                raise Failure(f"{path} is missing or larger than expected")
            return path.read_bytes()
        return fetch(asset["browser_download_url"], limit)


def listed_hashes(name, data):
    found = {}
    if name == "SHA256SUMS.txt":
        for line in data.decode("utf-8", errors="replace").splitlines():
            match = re.fullmatch(r"([0-9A-Fa-f]{64}) [ *](.+)", line.rstrip("\r"))
            if match:
                found[match[2].strip()] = match[1].lower()
        return found

    def walk(value):
        if isinstance(value, dict):
            if isinstance(value.get("name"), str) and isinstance(value.get("sha256"), str) and \
                    re.fullmatch(r"[0-9A-Fa-f]{64}", value["sha256"]):
                found[value["name"]] = value["sha256"].lower()
            for item in value.values():
                walk(item)
        elif isinstance(value, list):
            for item in value:
                walk(item)
    try:
        walk(json.loads(data))
    except ValueError:
        raise Failure(f"{name} is not JSON") from None
    return found


def release_entry(repo, release, source, log):
    tag = release["tag_name"]
    check_release_version(tag)
    assets = release.get("assets") or []
    if len(assets) > MAX_ASSETS:
        raise Failure(f"{tag} has more than 64 assets")
    by_name = {asset["name"]: asset for asset in assets}
    known, hashes = {}, {}

    def agree(name, value, origin):
        value = value.lower()
        if name in hashes and hashes[name] != value:
            raise Failure(f"{tag}/{name}: {origin} gives {value}, another source {hashes[name]}")
        hashes[name] = value

    for name in CHECKSUM_FILES:
        asset = by_name.get(name)
        if not asset:
            continue
        data = source.read(tag, asset, min(CHECKSUM_LIMIT, max(asset["size"], 0)))
        if len(data) != asset["size"]:
            raise Failure(f"{tag}/{name} is {len(data)} bytes, GitHub lists {asset['size']}")
        if name in SET_FILES:
            check_set_version(tag, name, data)
        agree(name, hashlib.sha256(data).hexdigest(), "its own bytes")
        for listed, digest in listed_hashes(name, data).items():
            if listed in by_name:
                known.setdefault(listed, set()).add(digest)
    for name, digests in known.items():
        if len(digests) > 1:
            raise Failure(f"{tag}/{name}: the checksum files disagree")
        agree(name, next(iter(digests)), "a checksum file")
    for asset in assets:
        digest = asset.get("digest")
        if isinstance(digest, str) and digest.startswith("sha256:") and re.fullmatch(r"[0-9a-fA-F]{64}", digest[7:]):
            agree(asset["name"], digest[7:], "GitHub's digest")
    for asset in assets:
        if asset["name"] in hashes:
            continue
        if asset["size"] <= SMALL_ASSET:
            data = source.read(tag, asset, asset["size"])
            if len(data) != asset["size"]:
                raise Failure(f"{tag}/{asset['name']} is {len(data)} bytes, GitHub lists {asset['size']}")
            agree(asset["name"], hashlib.sha256(data).hexdigest(), "its own bytes")
        else:
            log(f"note: {tag}/{asset['name']} is over 64 MiB and no checksum file lists it: sha256 null")

    entries = []
    for asset in assets:
        url = asset["browser_download_url"]
        if not url.startswith(download_prefix(repo)):
            raise Failure(f"{tag}/{asset['name']} is not under {download_prefix(repo)}")
        entries.append({"name": asset["name"], "size": asset["size"], "sha256": hashes.get(asset["name"]), "url": url})
    return {"tag": tag, "version": version_of(tag), "prerelease": bool(release.get("prerelease")), "draft": False,
            "published": release["published_at"], "assets": entries}


def previous_sequence(previous, default_path):
    if previous and previous.startswith("https://"):
        request = urllib.request.Request(previous, headers={"User-Agent": USER_AGENT})
        try:
            with urllib.request.urlopen(request, timeout=30) as response:
                body = response.read(MAX_INDEX + 1)
        except urllib.error.HTTPError as error:
            if error.code == 404:
                return None
            raise
    else:
        path = Path(previous) if previous else default_path
        if not path.is_file():
            if previous:
                raise Failure(f"{path} does not exist")
            return None
        body = path.read_bytes()
    return parse_index(body)["sequence"]


def github_releases(repo, releases_json=None):
    """GitHub's release list, newest first: `gh api`, or a saved copy for offline runs and tests."""
    if releases_json:
        listing = json.loads(Path(releases_json).read_bytes())
    else:
        gh = shutil.which("gh") or "gh"
        result = subprocess.run([gh, "api", f"repos/{repo}/releases?per_page=30"], capture_output=True, check=False)
        if result.returncode:
            raise Failure("gh api failed: " + result.stderr.decode(errors="replace").strip())
        listing = json.loads(result.stdout)
    if not isinstance(listing, list):
        raise Failure("the release list is not a list")
    return listing


def build(args, log=print):
    name = repo_name(args.repo)
    if not name:
        raise Failure("--repo must be owner/name")
    listing = github_releases(args.repo, args.releases_json)
    source = AssetSource(args.asset_dir)
    releases = []
    for release in listing:
        if release.get("draft") or not version_of(release.get("tag_name") or ""):
            if not release.get("draft"):
                log(f"note: {release.get('tag_name')!r} is not a version tag; left out")
            continue
        if len(releases) == MAX_RELEASES:
            break
        releases.append(release_entry(args.repo, release, source, log))

    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    target = out / f"{name}.json"
    previous = previous_sequence(args.previous, target)
    sequence = max((previous + 1) if previous is not None else 0, args.sequence)
    if sequence > MAX_SEQUENCE:
        raise Failure("sequence is too large")
    if not 1 <= args.days <= 31:
        raise Failure("--days must be 1 to 31")
    now = parse_utc(args.now) if args.now else int(datetime.datetime.now(datetime.timezone.utc).timestamp())
    if now is None:
        raise Failure("--now must look like 2026-12-09T08:00:00Z")
    document = {"schema": 1, "repo": args.repo, "sequence": sequence, "generated": utc(now),
                "expires": utc(now + args.days * 86400), "releases": releases}
    body = (json.dumps(document, indent=1, ensure_ascii=True) + "\n").encode("ascii")
    parse_index(body)
    stale = target.with_name(target.name + ".sig")
    if stale.exists():
        stale.unlink()
    target.write_bytes(body)
    log(f"wrote {target}: sequence {sequence}, {len(releases)} releases, expires {document['expires']}")
    return target


# ---- check-version ----

def check_version(args, log=print):
    if not version_of(args.tag):
        raise Failure(f"{args.tag!r} is not a release tag")
    check_release_version(args.tag)
    names = {Path(path).name for path in args.files}
    if {"set.json", "set-v3.json"} <= names:
        raise Failure("A release cannot carry both multipart indexes; use set-v3.json alone")
    for path in map(Path, args.files):
        if path.name not in SET_FILES:
            raise Failure(f"{path} is not a set file ({', '.join(SET_FILES)})")
        check_set_version(args.tag, path.name, path.read_bytes())
    log(f"OK {args.tag}: the launcher can install version {version_of(args.tag)}"
        + (f"; checked {', '.join(Path(path).name for path in args.files)}" if args.files else ""))


# ---- check-live ----

KEYS_HEADER = Path(__file__).resolve().parent.parent / "src/launcher/updater/release_index_keys.hpp"


def launcher_keys(header=KEYS_HEADER):
    """The Ed25519 public keys a release launcher is built with (never the fixture build's key)."""
    text = re.sub(r"#ifdef LAUNCHER_UPDATE_FIXTURE.*?#endif", "", header.read_text(encoding="utf-8"), flags=re.S)
    keys = [bytes(int(byte, 16) for byte in re.findall(r"0x([0-9a-fA-F]{2})", body))
            for body in re.findall(r"public_key\s+\w+\s*\{([^}]*)\}", text)]
    keys = [key for key in keys if len(key) == 32]
    if not keys:
        raise Failure(f"no public key found in {header}")
    return keys


def fetch_live(url):
    if not url.startswith("https://"):
        raise Failure(f"refusing to fetch {url}: not an https:// address")
    request = urllib.request.Request(url, headers={"User-Agent": USER_AGENT, "Cache-Control": "no-cache"})
    with urllib.request.urlopen(request, timeout=30) as response:
        data = response.read(MAX_INDEX + 1)
    if len(data) > MAX_INDEX:
        raise Failure(f"{url} is larger than an index can be")
    return data


def check_live(args, log=print):
    name = repo_name(args.repo)
    if not name:
        raise Failure("--repo must be owner/name")
    newest = next((release for release in github_releases(args.repo, args.releases_json)
                   if not release.get("draft") and version_of(release.get("tag_name") or "")), None)
    if newest is None:
        raise Failure(f"{args.repo} has no published release with a version tag")
    tag = newest["tag_name"]
    address = f"{args.base.rstrip('/')}/{name}.json"
    body = fetch_live(address)
    signature = fetch_live(address + ".sig")
    now = parse_utc(args.now) if args.now else None
    if args.now and now is None:
        raise Failure("--now must look like 2026-12-09T08:00:00Z")
    keys = read_public_keys(args.pub) if args.pub else launcher_keys()
    document, skipped = check_index(body, signature, keys, repo=args.repo, now=now)
    if skipped:
        raise Failure(f"{address}: " + "; ".join(skipped))
    entry = next((release for release in document["releases"] if release["tag"] == tag), None)
    if entry is None:
        raise Failure(f"{address} (sequence {document['sequence']}) does not list {tag}, the newest release of "
                      f"{args.repo}; players cannot see it. Run build, sign and upload for {args.repo}")
    missing = sorted({asset.get("name") for asset in newest.get("assets") or []} - {asset["name"] for asset in entry["assets"]})
    if missing:
        raise Failure(f"{address} lists {tag} without {', '.join(missing)}. Run build, sign and upload for {args.repo}")
    log(f"OK {address}: sequence {document['sequence']} lists {tag}, the newest release, with all "
        f"{len(entry['assets'])} assets; expires {document['expires']}")
    return document


# ---- sign, verify, upload, keygen ----

def sign_message(args, message_file, body):
    tool = find_openssl(args.openssl)
    if bool(args.pass_file) == bool(args.pass_dpapi):
        raise Failure("give exactly one of --pass-file and --pass-dpapi")

    def run(pass_path):
        signature = openssl(tool, "pkeyutl", "-sign", "-rawin", "-inkey", str(args.key), "-passin", f"file:{pass_path}",
                            "-in", str(message_file))
        der = openssl(tool, "pkey", "-in", str(args.key), "-passin", f"file:{pass_path}", "-pubout", "-outform", "DER")
        return signature, der

    if args.pass_file:
        signature, der = run(args.pass_file)
    else:
        with OwnerOnlySecret(dpapi(Path(args.pass_dpapi).read_bytes(), protect=False)) as pass_path:
            signature, der = run(pass_path)
    if len(der) != 44 or not der.startswith(SPKI_PREFIX) or len(signature) != 64:
        raise Failure("the key is not an Ed25519 key")
    public = der[12:]
    if not ed25519_verify(public, body, signature):
        raise Failure("the new signature does not verify")
    return base64.b64encode(signature) + b"\n", public


def sign(args, log=print):
    index = Path(args.index)
    body = index.read_bytes()
    parse_index(body)
    signature, public = sign_message(args, index, body)
    target = index.with_name(index.name + ".sig")
    target.write_bytes(signature)
    log(f"wrote {target} (public key {base64.b64encode(public).decode()})")
    return target


def verify(args, log=print):
    index = Path(args.index)
    signature = Path(args.sig) if args.sig else index.with_name(index.name + ".sig")
    now = parse_utc(args.now) if args.now else None
    if args.now and now is None:
        raise Failure("--now must look like 2026-12-09T08:00:00Z")
    document, skipped = check_index(index.read_bytes(), signature.read_bytes(), read_public_keys(args.pub),
                                    repo=args.repo, now=now, min_sequence=args.min_sequence)
    if args.repo is None and f"{repo_name(document['repo'])}.json" != index.name:
        raise Failure(f"{index.name} holds the index of {document['repo']}")
    if skipped:
        raise Failure("; ".join(skipped))
    log(f"OK {document['repo']}: sequence {document['sequence']}, {len(document['releases'])} releases, "
        f"expires {document['expires']}")
    return document


def git(site, *arguments, capture=False, identity=None):
    """Runs git in the site checkout; commits use identity (name, email) and are never signed."""
    command = ["git", "-C", str(site)]
    if identity:
        command += ["-c", f"user.name={identity[0]}", "-c", f"user.email={identity[1]}"]
    command += ["-c", "commit.gpgsign=false", *arguments]
    result = subprocess.run(command, capture_output=True, text=True, check=False)
    if result.returncode:
        raise Failure(f"git {' '.join(arguments[:2])} failed: {(result.stderr or result.stdout).strip()[:300]}")
    return result.stdout if capture else None


def publisher(site):
    """The identity the site checkout itself is configured with (git config --local user.name and
    user.email), so that no address is written into this tool and no global identity is used by mistake."""
    values = []
    for key in ("user.name", "user.email"):
        result = subprocess.run(["git", "-C", str(site), "config", "--local", "--get", key],
                                capture_output=True, text=True, check=False)
        value = result.stdout.strip()
        if result.returncode or not value:
            raise Failure(f"{site} has no local {key}; set it with git -C <site> config {key} <value>")
        values.append(value)
    return tuple(values)


def upload(args, log=print, fetch=None, sleep=None):
    keys = read_public_keys(args.pub)
    pairs = []
    for name in args.files:
        path = Path(name)
        if path.name.endswith(".sig"):
            continue
        signature = path.with_name(path.name + ".sig")
        if not signature.is_file():
            raise Failure(f"{signature} is missing")
        document, skipped = check_index(path.read_bytes(), signature.read_bytes(), keys)
        if skipped or f"{repo_name(document['repo'])}.json" != path.name:
            raise Failure(f"{path} is not ready to publish")
        pairs.append((path, signature))
    if not pairs:
        raise Failure("no index to upload")
    site = Path(args.site)
    # The checkout of the GitHub Pages repository that serves the index (its CNAME names the host).
    if not (site / ".git").exists() or not (site / "CNAME").is_file():
        raise Failure(f"--site must be the checkout of the release list site (with CNAME), not {site}")
    folder = site / SITE_FOLDER
    names = [local.name for path, signature in pairs for local in (path, signature)]
    staged = [f"{SITE_FOLDER}/{name}" for name in names] + [".nojekyll"]
    message = "Update release lists: " + ", ".join(path.name[:-len(".json")] for path, _ in pairs)
    commands = [["pull", "--ff-only", "--quiet"], ["add", "--", *staged], ["commit", "--quiet", "-m", message],
                ["push", "--quiet", "origin", "HEAD"]]
    urls = [f"{args.base_url.rstrip('/')}/{name}" for name in names]
    if args.dry_run:
        for name in names:
            log(f"would copy: {name} -> {folder / name}")
        for command in commands:
            log("would run: git " + " ".join(shlex.quote(part) for part in command))
        for url in urls:
            log(f"would fetch and verify: {url}")
        return commands, urls
    identity = publisher(site)
    if git(site, "status", "--porcelain", capture=True).strip():
        raise Failure(f"{site} has uncommitted changes; commit or discard them first")
    git(site, *commands[0])
    folder.mkdir(exist_ok=True)
    for path, signature in pairs:
        for local in (path, signature):
            shutil.copyfile(local, folder / local.name)
    # GitHub Pages serves the files as they are, without Jekyll processing.
    (site / ".nojekyll").touch()
    git(site, *commands[1])
    if git(site, "diff", "--cached", "--name-only", capture=True).strip():
        git(site, *commands[2], identity=identity)
        git(site, *commands[3])
        log(f"pushed {git(site, 'rev-parse', '--short', 'HEAD', capture=True).strip()}: {message}")
    else:
        log("the site already holds these bytes; nothing to push")
    fetch = fetch or fetch_live
    sleep = sleep or time.sleep
    for path, signature in pairs:
        base = f"{args.base_url.rstrip('/')}/{path.name}"
        expected = [path.read_bytes(), signature.read_bytes()]
        waited = 0
        while True:
            try:
                fetched = [fetch(base), fetch(base + ".sig")]
            except (urllib.error.URLError, OSError):
                fetched = None
            if fetched == expected:
                break
            if waited >= args.wait:
                raise Failure(f"{base} does not serve the uploaded bytes after {args.wait} s; run check-live later")
            sleep(10)
            waited += 10
        document, _ = check_index(fetched[0], fetched[1], keys)
        log(f"published {base}: sequence {document['sequence']}, verified")
    return commands, urls


REPOS = ("ChronoRixun/show-pc-launcher", "ChronoRixun/show20-pc", "ChronoRixun/show21-pc", "ChronoRixun/show22-pc",
         "ChronoRixun/show23-pc", "ChronoRixun/show24-pc", "ChronoRixun/show24IC-pc", "ChronoRixun/show26-pc")


def resign_all(args, log=print):
    """build, sign and verify the index of every repository, upload them in one commit, then check-live each."""
    from types import SimpleNamespace as Arguments

    def say(text):
        log(text)
        if args.log:
            stamp = datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S")
            with open(args.log, "a", encoding="utf-8") as stream:
                stream.write(f"{stamp} {text}\n")

    keys = Path(args.keys_dir)
    key, passphrase, public = (keys / f"{args.key}.{kind}" for kind in ("key.pem", "pass.dpapi", "pub.pem"))
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    repos = args.repo or REPOS
    say(f"resign-all: {len(repos)} repositories, key {args.key}")
    try:
        files = []
        for repo in repos:
            index = out / f"{repo_name(repo)}.json"
            build(Arguments(repo=repo, out=str(out), sequence=1, previous=None, days=DEFAULT_DAYS, now=None,
                            releases_json=None, asset_dir=None), log=say)
            sign(Arguments(key=str(key), pass_file=None, pass_dpapi=str(passphrase), openssl=args.openssl,
                           index=str(index)), log=say)
            verify(Arguments(pub=[str(public)], repo=repo, now=None, min_sequence=None, sig=None, index=str(index)), log=say)
            files.append(str(index))
        upload(Arguments(pub=[str(public)], files=files, site=args.site, base_url=args.base_url, wait=args.wait,
                         dry_run=False), log=say)
        for repo in repos:
            check_live(Arguments(repo=repo, base=args.base_url, pub=None, now=None, releases_json=None), log=say)
    except (Failure, OSError, urllib.error.URLError) as error:
        say(f"FAILED: {error}")
        raise
    say("resign-all: done")


def keygen(args, log=print):
    out = Path(args.out_dir)
    out.mkdir(parents=True, exist_ok=True)
    names = {kind: out / f"{args.name}.{kind}" for kind in ("key.pem", "pass.dpapi", "pub.pem", "pub.b64", "pub.hpp.txt")}
    existing = [str(path) for path in names.values() if path.exists()]
    if existing:
        raise Failure("refusing to overwrite " + ", ".join(existing))
    tool = find_openssl(args.openssl)
    passphrase = secrets.token_bytes(32).hex().encode("ascii")
    with OwnerOnlySecret(passphrase) as pass_path:
        key = openssl(tool, "genpkey", "-algorithm", "ED25519", "-aes-256-cbc", "-pass", f"file:{pass_path}")
        write_owner_only(names["key.pem"], key)
        der = openssl(tool, "pkey", "-in", str(names["key.pem"]), "-passin", f"file:{pass_path}", "-pubout", "-outform", "DER")
    write_owner_only(names["pass.dpapi"], dpapi(passphrase, protect=True))
    if len(der) != 44 or not der.startswith(SPKI_PREFIX):
        raise Failure("openssl did not write an Ed25519 key")
    public = der[12:]
    encoded = base64.b64encode(public).decode()
    names["pub.pem"].write_text("-----BEGIN PUBLIC KEY-----\n" + base64.b64encode(der).decode() + "\n-----END PUBLIC KEY-----\n",
                                encoding="ascii")
    names["pub.b64"].write_text(encoded + "\n", encoding="ascii")
    rows = [", ".join(f"0x{byte:02x}" for byte in public[i:i + 8]) for i in range(0, 32, 8)]
    array = "{\n    " + ",\n    ".join(rows) + ",\n}"
    names["pub.hpp.txt"].write_text(f"// {args.name}: {encoded}\ninline constexpr release_index::public_key KEY{array};\n",
                                    encoding="ascii")
    log(f"wrote {out}: {args.name}.key.pem (encrypted), {args.name}.pass.dpapi, public key {encoded}")
    return public


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    command = commands.add_parser("build", help="write <name>.json from GitHub's release list")
    command.add_argument("--repo", required=True)
    command.add_argument("--out", required=True)
    command.add_argument("--sequence", type=int, default=1, help="the lowest sequence to use (default 1)")
    command.add_argument("--previous", help="the previously published index, a file or https:// address")
    command.add_argument("--days", type=int, default=DEFAULT_DAYS, help="validity in days (default 14, at most 31)")
    command.add_argument("--now", help=argparse.SUPPRESS)
    command.add_argument("--releases-json", help="read the release list from this file instead of gh (offline, tests)")
    command.add_argument("--asset-dir", help="read assets from DIR/<tag>/<name> instead of downloading them (offline, tests)")
    command = commands.add_parser("sign", help="write <index>.sig with openssl")
    command.add_argument("--key", required=True)
    command.add_argument("--pass-file")
    command.add_argument("--pass-dpapi")
    command.add_argument("--openssl")
    command.add_argument("index")
    command = commands.add_parser("verify", help="check an index as the launcher does")
    command.add_argument("--pub", action="append", required=True)
    command.add_argument("--repo")
    command.add_argument("--now")
    command.add_argument("--min-sequence", type=int)
    command.add_argument("--sig")
    command.add_argument("index")
    command = commands.add_parser("upload", help="commit indexes to the release list site, push, verify over HTTPS")
    command.add_argument("--site", required=True, help="the checkout of ChronoRixun/show-pc-releases")
    command.add_argument("--pub", action="append", required=True)
    command.add_argument("--base-url", default=BASE_URL)
    command.add_argument("--wait", type=int, default=300, help="seconds to wait for GitHub Pages to serve them (default 300)")
    command.add_argument("--dry-run", action="store_true")
    command.add_argument("files", nargs="+")
    command = commands.add_parser("check-version", help="fail when no launcher could install a release with this tag")
    command.add_argument("--tag", required=True)
    command.add_argument("files", nargs="*", help="the release's set.json, set-v3.json or show26-set.json")
    command = commands.add_parser("check-live", help="fail unless the live index lists the newest GitHub release")
    command.add_argument("--repo", required=True)
    command.add_argument("--base", default=BASE_URL, help=f"the folder that serves the index (default {BASE_URL})")
    command.add_argument("--pub", action="append", help="public key (default: the launcher's own keys)")
    command.add_argument("--now", help=argparse.SUPPRESS)
    command.add_argument("--releases-json", help="read the release list from this file instead of gh (offline, tests)")
    command = commands.add_parser("resign-all", help="build, sign, upload and check-live every repository's index")
    command.add_argument("--keys-dir", required=True, help="the folder keygen wrote")
    command.add_argument("--key", default="key-1", help="the key that signs (default key-1, the launcher's current key)")
    command.add_argument("--out", required=True, help="the folder that keeps the last index of each repository")
    command.add_argument("--site", required=True, help="the checkout of ChronoRixun/show-pc-releases")
    command.add_argument("--repo", action="append", help="only this repository (repeatable; default all five)")
    command.add_argument("--base-url", default=BASE_URL)
    command.add_argument("--wait", type=int, default=300)
    command.add_argument("--openssl")
    command.add_argument("--log", help="append each step to this file (no secrets are written)")
    command = commands.add_parser("keygen", help="make an encrypted Ed25519 signing key")
    command.add_argument("--out-dir", required=True)
    command.add_argument("--name", default="release-index")
    command.add_argument("--openssl")
    args = parser.parse_args(argv)
    try:
        {"build": build, "sign": sign, "verify": verify, "upload": upload, "check-live": check_live,
         "check-version": check_version,
         "keygen": keygen, "resign-all": resign_all}[args.command](args)
    except (Failure, OSError, urllib.error.URLError) as error:
        print(f"mirror-index: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
