# Signed release index

GitHub allows 60 unauthenticated API requests an hour per public address, and players behind a shared address can reach that limit together. So before the launcher asks `api.github.com` for a repository's releases, it reads a small signed index of those releases from `https://releases.aethyrion.org/v1/`, which GitHub Pages serves from the [ChronoRixun/show-pc-releases](https://github.com/ChronoRixun/show-pc-releases) repository. Every download still comes from GitHub (`github.com/<owner>/<repo>/releases/download/<tag>/<file>`) and is checked as before. A compromised index host can only delay updates. It cannot send players to other files.

## Files

There is one index per repository. Each one has a detached signature next to it:

| Repository | Index | Signature |
| --- | --- | --- |
| `ChronoRixun/show-pc-launcher` | `show-pc-launcher.json` | `show-pc-launcher.json.sig` |
| `ChronoRixun/show20-pc` | `show20-pc.json` | `show20-pc.json.sig` |
| `ChronoRixun/show21-pc` | `show21-pc.json` | `show21-pc.json.sig` |
| `ChronoRixun/show22-pc` | `show22-pc.json` | `show22-pc.json.sig` |
| `ChronoRixun/show23-pc` | `show23-pc.json` | `show23-pc.json.sig` |
| `ChronoRixun/show24-pc` | `show24-pc.json` | `show24-pc.json.sig` |
| `ChronoRixun/show24IC-pc` | `show24IC-pc.json` | `show24IC-pc.json.sig` |
| `ChronoRixun/show26-pc` | `show26-pc.json` | `show26-pc.json.sig` |

The `.sig` file is the base64 text of a 64-byte Ed25519 signature over the exact bytes of the `.json` file. Trailing white space is allowed. The launcher compiles in two public keys, "current" and "next" (`src/launcher/updater/release_index_keys.hpp`), and accepts a signature made with either key. Signing can then move to the next key without a launcher release, and a later release retires the old key. The private keys stay offline on the maintainer's PC and are never stored on the web host.

## Format

UTF-8 JSON, at most 256 KiB, schema 1:

~~~json
{
 "schema": 1,
 "repo": "ChronoRixun/show23-pc",
 "sequence": 12,
 "generated": "2026-12-09T08:00:00Z",
 "expires": "2026-12-23T08:00:00Z",
 "releases": [
  {
   "tag": "set-v0.2.10",
   "version": "0.2.10",
   "prerelease": false,
   "draft": false,
   "published": "2026-12-08T19:30:00Z",
   "assets": [
    {"name": "set.json", "size": 1234, "sha256": "<64 lowercase hex>",
     "url": "https://github.com/ChronoRixun/show23-pc/releases/download/set-v0.2.10/set.json"}
   ]
  }
 ]
}
~~~

- Every object has exactly the fields shown, each once. An unknown, missing or duplicate field fails the index.
- `repo` is `owner/name`, and the file is named `<name>.json`.
- `sequence` is an integer from 0 to 2^53 - 1 that grows with each published index.
- `generated` and `expires` are UTC times in exactly the form `YYYY-MM-DDTHH:MM:SSZ`. `expires` is later than `generated` and at most 31 days after it. The tool sets 14 days.
- `releases` lists at most 30 releases, newest first, as GitHub lists them. Drafts and tags that are not versions are left out. `tag` names `version` in the way GitHub release tags do: `v<version>`, or `set-v<version>` for a game's runtime set. Versions follow the launcher's release rules ([release manifests](release-manifest.md)). No tag appears twice, and `draft` is always `false`.
- `assets` lists at most 64 assets per release. `name` is a plain file name and appears once per release. `size` is the size in bytes. `sha256` is the file's SHA-256, or `null` for a file over 64 MiB that no checksum file of the release lists. `url` is GitHub's download address.

## What the launcher does

The launcher self-update lookup and each game's runtime check (`release_source::resolve`, `resolve_set` and `resolve_show26`) first fetch `<name>.json` and `<name>.json.sig`. The fetch uses HTTPS only, follows no redirects and uses no proxy. Each file has a 10-second limit and the 256 KiB cap. The launcher sends nothing but the request. It then checks, in this order:

1. both files arrived (HTTP 200) within the size caps;
2. the signature verifies with the current or the next key;
3. the index parses under the rules above;
4. `repo` is the repository being checked;
5. the index has not expired by this PC's clock;
6. `sequence` is not lower than the highest this launcher has accepted for the repository (the `release-index-sequence-<owner>/<name>` setting). An equal sequence is fine. A higher one is stored.

If any check fails, the launcher asks GitHub's API exactly as launchers before the index do. A lower sequence counts as a failure, because it means an older index was replayed. Each check writes one log line: `release index: <repo>: used, sequence N, M releases`, or `not used, <reason>; asking GitHub`.

An accepted index replaces only the release list. A release with any asset outside `https://github.com/<owner>/<name>/releases/download/` (the existing download allow-list) is skipped. The remaining releases go through the same selection as GitHub's answers:

- Beta takes the highest version with the files the check needs.
- Stable, for the launcher, takes the newest final release, which must already have its files. That release is GitHub's `releases/latest` when releases are published in version order.
- Stable, for runtime sets, takes the newest final `set-v*` release.

Everything after the selection is unchanged: `set.json`, `SHA256SUMS.txt`, `min_launcher`, sizes and hashes. The launcher also compares the bytes of `set.json`, `show26-set.json` and `launcher.json` with the index's `sha256`; these files name the checksums of the ZIPs. A game's version that differs isn't offered. The launcher's own is still shown as available, but its update stops before the ZIP is fetched. A `null`, or a release list from GitHub, leaves only the size to compare.

Offline mode and `-offline` contact neither host. A test instance reads the index only from its loopback fixture in a fixture build (`LAUNCHER_FIXTURE_PORT`). That build also trusts a fixture key whose seed is public. Any other test instance never contacts the index host.

## Publishing

Run `tools/mirror-index.py` after every `gh release create` or `gh release edit` in one of the five repositories. Also run it at least weekly when nothing was released, so that `expires` stays ahead:

~~~bash
python tools/mirror-index.py build --repo ChronoRixun/show23-pc --out <index folder>
python tools/mirror-index.py sign --key <key.pem> --pass-dpapi <key.pass.dpapi> <index folder>/show23-pc.json
python tools/mirror-index.py verify --pub <current.pub.pem> --pub <next.pub.pem> <index folder>/show23-pc.json
python tools/mirror-index.py upload --site <show-pc-releases checkout> --pub <current.pub.pem> <index folder>/show23-pc.json
python tools/mirror-index.py check-live --repo ChronoRixun/show23-pc
~~~

**Before publishing**, check the version. Release tags compare with up to four numbers, but the launcher installs only versions with exactly three (`0.1.16`, `0.1.17-beta.1`). It would offer a fourth number (a hotfix `.1` after `0.1.15`) and then refuse it, without falling back to the release before:

~~~bash
python tools/mirror-index.py check-version --tag v0.1.16 <staged folder>/set.json
~~~

`build` applies the same check to every published release and to the versions in its set files. It stops instead of listing a release players cannot install; `resign-all` then updates no list until that release is removed or published under another version.

**Risk:** a valid index wins over the GitHub API. A release published without re-uploading the index stays invisible to players until the index is updated, at most 14 days. Run `tools/mirror-index.py` build, sign and upload for that repository right after every release; the publish is not done until the new index is live and verifies. `check-live` is that final check: it fetches the live index and its signature, verifies them with the launcher's own keys (or `--pub`), and exits non-zero unless the index lists the newest GitHub release (`gh api`, drafts and non-version tags left out) with all of its assets.

`build` reads the release list with `gh api` (authenticated, so GitHub's limit for unauthenticated requests does not apply) and takes the next sequence after the previous index in the output folder. `sign` uses `openssl pkeyutl -sign -rawin` with the encrypted key. openssl reads the passphrase from a file, and `--pass-dpapi` decrypts it into a temporary owner-only file that is deleted afterwards. `upload` refuses a site checkout with uncommitted changes, pulls it, copies the index and its signature into its `v1` folder, commits them with the checkout's own local `user.name` and `user.email` (it refuses a checkout without them) and pushes. It then fetches both back over HTTPS until GitHub Pages serves the new bytes (up to `--wait`, 300 seconds by default) and checks the signature. `keygen` makes a new encrypted key and prints the C++ array for `release_index_keys.hpp`. `python tools/mirror-index.py --help` explains each command and how `build` fills in `sha256`.

If the index host is down, launchers fall back to GitHub's API. If an index is not synced after a release, players see the update when the next index is published or the current one expires. If the current key is lost or leaked, sign with the next key and ship a launcher release that replaces the old key.
