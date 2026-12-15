# SPDX-FileCopyrightText: 2026 PSala
# SPDX-License-Identifier: GPL-3.0-only

"""Exercise release preparation, GitHub CLI transport and publication locally."""

import contextlib
from http.server import BaseHTTPRequestHandler, HTTPServer
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from threading import Thread
import tomllib
import unittest
from unittest.mock import patch
from urllib.parse import parse_qs, urlsplit

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import release

INITIAL_RELEASE_NOTE = "- Original entries."


class RemoteApiTest(unittest.TestCase):
    def setUp(self):
        temp = self.enterContext(tempfile.TemporaryDirectory())
        self.temp = Path(temp)
        self.requests = []
        self.response = (200, "application/json", b"[]")
        fixture = self

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def request(self):
                if self.headers.get("Transfer-Encoding") == "chunked":
                    # gh streams --input - from the stdin pipe without a known size.
                    chunks = []
                    while size := int(self.rfile.readline().strip(), 16):
                        chunks.append(self.rfile.read(size))
                        self.rfile.readline()
                    self.rfile.readline()
                    body = b"".join(chunks)
                else:
                    body = self.rfile.read(int(self.headers.get("Content-Length", 0)))
                fixture.requests.append((self.command, self.path, self.headers, body))
                status, content_type, payload = fixture.response
                self.send_response(status)
                self.send_header("Content-Type", content_type)
                self.end_headers()
                self.wfile.write(payload)

            do_GET = do_POST = do_PATCH = request

        server = self.enterContext(HTTPServer(("127.0.0.1", 0), Handler))
        self.proxy = f"http://127.0.0.1:{server.server_port}"
        worker = Thread(target=server.serve_forever, kwargs={"poll_interval": 0.01})
        worker.start()
        self.addCleanup(worker.join)
        self.addCleanup(server.shutdown)
        # gh uses HTTP for github.localhost. Capture its requests with a loopback-only proxy.
        self.enterContext(patch.dict(os.environ, {
            "GH_HOST": "github.localhost", "GH_TOKEN": "unit-test-fake-credential", "GH_CONFIG_DIR": temp,
            "GH_DEBUG": "", "GH_FORCE_TTY": "", "NO_COLOR": "1", "GH_TELEMETRY": "false",
            "HTTP_PROXY": self.proxy, "HTTPS_PROXY": self.proxy, "NO_PROXY": "",
            "GITHUB_REPOSITORY": "example/save-anywhere", "GITHUB_SERVER_URL": "https://github.com",
        }))
        self.remote = release.Remote()

    def request(self, method, path):
        [(actual_method, url, headers, body)] = self.requests
        route = urlsplit(url)
        self.assertEqual((actual_method, route.path), (method, path))
        self.assertEqual(headers["X-GitHub-Api-Version"], "2022-11-28")
        return route, headers, body

    def test_get_has_no_request_body(self):
        self.assertEqual(self.remote.pages(self.remote.endpoint), [])
        route, _, body = self.request("GET", f"/{self.remote.endpoint}")
        self.assertEqual(route.query, "per_page=100")
        self.assertEqual(body, b"")

    def test_draft_post_sends_utf8_json(self):
        draft = {"tag_name": "v1.0.0", "target_commitish": "a" * 64, "name": "Save Anywhere v1.0.0",
                 "body": "Termina — déjà vu 🌙", "draft": True, "prerelease": False, "make_latest": "false"}
        self.response = (201, "application/json", b'{"id":1,"draft":true}')
        self.assertEqual(json.loads(self.remote.api(self.remote.endpoint, "--method", "POST", data=draft)),
                         {"id": 1, "draft": True})
        _, headers, body = self.request("POST", f"/{self.remote.endpoint}")
        self.assertEqual(headers["Content-Type"], "application/json")
        self.assertEqual(json.loads(body.decode("utf-8")), draft)

    def test_publication_patch_sends_utf8_json(self):
        endpoint = f"{self.remote.endpoint}/1"
        data = {"draft": False, "make_latest": "true"}
        self.response = (200, "application/json", b'{"id":1,"draft":false}')
        self.assertEqual(json.loads(self.remote.api(endpoint, "--method", "PATCH", data=data)),
                         {"id": 1, "draft": False})
        _, headers, body = self.request("PATCH", f"/{endpoint}")
        self.assertEqual(headers["Content-Type"], "application/json")
        self.assertEqual(json.loads(body.decode("utf-8")), data)

    def test_upload_sends_the_binary_file_as_the_request_body(self):
        asset = self.temp / "Save Anywhere.zip"
        payload = b"PK\x00\xff\r\n\x1b[31m"
        asset.write_bytes(payload)
        path = f"/{self.remote.endpoint}/1/assets"
        self.response = (201, "application/json", b'{"id":42}')
        output = self.remote.api(f"{self.proxy}{path}?name=Save+Anywhere.zip", "--method", "POST", "-H",
                                 "Content-Type: application/octet-stream", "--input", str(asset))
        self.assertEqual(json.loads(output), {"id": 42})
        route, headers, body = self.request("POST", path)
        self.assertEqual(parse_qs(route.query), {"name": [asset.name]})
        self.assertEqual(headers["Content-Type"], "application/octet-stream")
        self.assertEqual(int(headers["Content-Length"]), len(payload))
        self.assertEqual(body, payload)

    def test_download_returns_binary_bytes(self):
        endpoint = f"{self.remote.endpoint}/assets/42"
        payload = b"PK\x00\xff\r\n\x1b[31m"
        self.response = (200, "application/octet-stream", payload)
        self.assertEqual(self.remote.api(endpoint, "-H", "Accept: application/octet-stream"), payload)
        _, headers, body = self.request("GET", f"/{endpoint}")
        self.assertEqual(headers["Accept"], "application/octet-stream")
        self.assertEqual(body, b"")

    def test_http_failure_propagates(self):
        self.response = (422, "application/json", b'{"message":"Validation failed"}')
        with self.assertRaises(subprocess.CalledProcessError) as failure:
            self.remote.api(self.remote.endpoint, "--method", "POST", data={"draft": True})
        self.assertNotEqual(failure.exception.returncode, 0)
        self.request("POST", f"/{self.remote.endpoint}")

    def test_subprocess_start_failure_propagates(self):
        with patch.dict(os.environ, PATH=str(self.temp)), self.assertRaises(FileNotFoundError):
            self.remote.api(self.remote.endpoint)
        self.assertEqual(self.requests, [])


class FixtureRemote(release.Remote):
    """Use a disposable local Git remote and an in-memory GitHub release API."""

    def __init__(self, path):
        super().__init__()
        self.git_url = str(path)
        self.releases = []
        self.assets = {}
        self.data = {}
        self.fail_create_response = False
        self.fail_upload = None
        self.fail_publish = False
        self.calls = []

    def api(self, endpoint, *args, data=None):
        parsed = urlsplit(endpoint)
        path = parsed.path.lstrip("/")
        method = args[args.index("--method") + 1] if "--method" in args else "GET"
        self.calls.append((method, path))
        if path == self.endpoint:
            if method == "POST":
                assert data["draft"] and data["make_latest"] == "false"
                assert not any(item["tag_name"] == data["tag_name"] for item in self.releases)
                self.releases.append(data | {"id": 1, "html_url": f"{self.web}/releases/1"})
                if self.fail_create_response:
                    raise subprocess.CalledProcessError(1, ["gh", "api"])
                return json.dumps(self.releases[-1])
            assert "--paginate" in args and "--slurp" in args
            return json.dumps([self.releases[:1], self.releases[1:]])
        if path == f"{self.endpoint}/1":
            if method == "PATCH":
                assert data == {"draft": False, "make_latest": "true"}
                assert len(self.assets) == 5 and all(asset["state"] == "uploaded" for asset in self.assets.values())
                if self.fail_publish:
                    raise subprocess.CalledProcessError(1, ["gh", "api"])
                self.releases[0].update(data)
            return json.dumps(self.releases[0])
        if path == f"{self.endpoint}/1/assets" and method == "GET":
            return json.dumps([list(self.assets.values())])
        if path == f"{self.endpoint}/1/assets" and method == "POST":
            assert parsed.netloc == "uploads.github.com" and self.releases[0]["draft"]
            name = parse_qs(parsed.query)["name"][0]
            contents = Path(args[args.index("--input") + 1])
            assert name == contents.name and name not in self.assets
            asset = {"id": len(self.data) + 1, "name": name, "size": contents.stat().st_size,
                     "digest": f"sha256:{release.file_digest(contents)}", "state": "uploaded"}
            self.assets[name] = asset
            self.data[asset["id"]] = contents.read_bytes()
            if self.fail_upload == name:
                asset.update(state="starter", size=0)
                raise subprocess.CalledProcessError(1, ["gh", "api"])
            return json.dumps(asset)
        if path.startswith(f"{self.endpoint}/assets/"):
            asset_id = int(path.rsplit("/", 1)[-1])
            if method == "DELETE":
                name, asset = next((name, asset) for name, asset in self.assets.items() if asset["id"] == asset_id)
                assert self.releases[0]["draft"] and asset["state"] == "starter"
                del self.assets[name]
                return b""
            assert args == ("-H", "Accept: application/octet-stream")
            return self.data[asset_id]
        raise AssertionError((endpoint, args, data))


@contextlib.contextmanager
def repository(fmt="sha1", files=None):
    original = Path.cwd()
    with tempfile.TemporaryDirectory() as temp:
        private = Path(temp)
        bare = private / "remote.git"
        working = private / "work"
        output = private / "output"
        env = {"GH_TOKEN": "dummy", "GITHUB_REPOSITORY": "example/save-anywhere",
               "GITHUB_SERVER_URL": "https://github.com", "GITHUB_OUTPUT": str(output)}
        with patch.dict(os.environ, env):
            release.git("init", "--quiet", "--bare", "--initial-branch=main", f"--object-format={fmt}", str(bare))
            release.git("init", "--quiet", "--initial-branch=main", f"--object-format={fmt}", str(working))
            os.chdir(working)
            try:
                if files is None:
                    files = {
                        "mod.toml": b'[manifest]\nid = "polsala_save_anywhere"\nversion = "1.0.0"\n'
                                    b'minimum_recomp_version = "1.2.2"\n\n'
                                    b'[inputs]\nmod_filename = "save_anywhere"\n',
                        "CHANGELOG.md": f"# Changelog\n\n## 1.0.0\n\n{INITIAL_RELEASE_NOTE}\n".encode(),
                        "scripts/dependencies.lock": (ROOT / "scripts/dependencies.lock").read_bytes(),
                    }
                for name, data in files.items():
                    path = Path(name)
                    path.parent.mkdir(parents=True, exist_ok=True)
                    path.write_bytes(data)
                release.git("add", ".")
                release.git(*release.BOT, "commit", "-m", "Original project history")
                release.git("push", str(bare), "HEAD:refs/heads/main")
                yield FixtureRemote(bare), output
            finally:
                os.chdir(original)


class ReleaseTest(unittest.TestCase):
    def test_strict_version_input(self):
        for tag in ("v0.0.0", "v1.0.1", "v1.10.0", "v2.0.0"):
            self.assertIsNotNone(release.TAG.fullmatch(tag))
        for tag in ("1.0.0", "v1.0", "v1.0.00", "v01.1.1", "v1.01.0", " v1.0.0", "v1.0.0\n",
                    "v1.0.0-rc.1", "v1.0.0+x", "v1.0.0;exit", "v１.0.0", "v1.0.0/extra"):
            with self.subTest(tag=tag), patch.dict(os.environ, SA_REQUESTED_VERSION=tag), \
                    patch.object(sys, "argv", ["release.py", "prepare"]), patch.object(release, "Remote") as remote:
                with self.assertRaisesRegex(SystemExit, "stable release version"):
                    release.main()
                remote.assert_not_called()

    def test_downgrades_and_published_duplicates(self):
        with repository() as (remote, _):
            published = {"tag_name": "v1.9.9", "draft": False, "prerelease": False}
            remote.releases += [published | {"tag_name": "v99.0.0-rc.1", "prerelease": True}, published]
            self.assertEqual(release.release_state(remote, "v1.10.0", "1.9.9"), (None, "v1.9.9"))
            for tag, current, expected in (("v1.9.9", "1.9.9", "already been published"),
                                           ("v1.9.8", "1.0.0", "lower than published"),
                                           ("v1.10.0", "1.11.0", "lower than manifest")):
                with self.subTest(tag=tag), self.assertRaisesRegex(ValueError, expected):
                    release.release_state(remote, tag, current)

    def test_initial_release_and_unpublished_tag_retry_in_both_object_formats(self):
        for fmt in ("sha1", "sha256"):
            with self.subTest(format=fmt), repository(fmt) as (remote, output):
                commit = release.git("rev-parse", "HEAD")
                release.prepare(remote, "v1.0.0")
                self.assertEqual(output.read_text(), f"tag=v1.0.0\ncommit={commit}\n")
                self.assertEqual(release.git("status", "--short"), "")
                self.assertEqual(release.git("rev-parse", "HEAD"), commit)
                self.assertEqual(release.git("tag"), "")
                release.git(*release.BOT, "tag", "-am", "initial", "v1.0.0")
                release.git("push", remote.git_url, "refs/tags/v1.0.0:refs/tags/v1.0.0")
                release.prepare(remote, "v1.0.0")
                self.assertEqual(release.git("rev-parse", "HEAD"), commit)

    def test_patch_minor_major_preparation_and_fallback_commit_notes(self):
        for tag in ("v1.0.1", "v1.1.0", "v2.0.0"):
            with self.subTest(tag=tag), repository() as (remote, output):
                original = tomllib.loads(release.MANIFEST.read_text())
                release.git(*release.BOT, "tag", "-am", "initial", "v1.0.0")
                release.git("push", remote.git_url, "refs/tags/v1.0.0:refs/tags/v1.0.0")
                remote.releases.append({"tag_name": "v1.0.0", "draft": False, "prerelease": False})
                release.git(*release.BOT, "commit", "--allow-empty", "-m", "Document the controls")
                release.git("push", remote.git_url, "HEAD:refs/heads/main")
                release.prepare(remote, tag)
                commit = release.git("rev-parse", "HEAD")
                self.assertEqual(output.read_text(), f"tag={tag}\ncommit={commit}\n")
                self.assertEqual(release.git("-C", remote.git_url, "rev-parse", "main"), commit)
                self.assertEqual(release.git("show", "-s", "--format=%s"), f"chore(release): {tag}")
                original["manifest"]["version"] = tag[1:]
                self.assertEqual(tomllib.loads(release.MANIFEST.read_text()), original)
                changelog = release.CHANGELOG.read_text()
                self.assertIn(f"## 1.0.0\n\n{INITIAL_RELEASE_NOTE}", changelog)
                self.assertRegex(changelog, rf"(?m)^## {tag[1:]} — \d{{4}}-\d\d-\d\d$")
                changes = release.release_section(changelog, tag[1:])
                self.assertIn("Document the controls", changes)
                self.assertNotIn("Original project history", changes)
                release.prepare(remote, tag)
                self.assertEqual(release.git("rev-parse", "HEAD"), commit)
                self.assertEqual(release.CHANGELOG.read_text(), changelog)

    def test_unreleased_promotion_keeps_history_and_prepared_versions(self):
        history = "## 1.0.0 — Initial release\n\n- Original entries.\n"
        changelog = f"# Changelog\n\n## [Unreleased]\n\n### Fixed\n\n- Actual entry.\n\n{history}"
        fallback = unittest.mock.Mock(return_value="- Fallback subject")
        prepared = release.prepare_changelog(changelog, "1.0.1", "2026-12-10", fallback)
        self.assertIn("## [Unreleased]\n\n## 1.0.1 — 2026-12-10\n\n### Fixed\n\n- Actual entry.", prepared)
        self.assertTrue(prepared.endswith(history))
        self.assertEqual(release.prepare_changelog(prepared, "1.0.1", "2026-12-11", fallback), prepared)
        fallback.assert_not_called()
        empty = f"# Changelog\n\n## Unreleased\n\n<!-- Add entries here. -->\n\n{history}"
        self.assertIn("<!-- Add entries here. -->\n\n## 1.0.1 — 2026-12-10",
                      release.prepare_changelog(empty, "1.0.1", "2026-12-10", fallback))
        fallback.assert_called_once()

    def test_mismatched_tag_and_concurrent_main(self):
        with repository() as (remote, _):
            original = release.git("rev-parse", "HEAD")
            release.git(*release.BOT, "tag", "-am", "wrong commit", "v1.0.1")
            release.git(*release.BOT, "commit", "--allow-empty", "-m", "New main")
            base = release.git("rev-parse", "HEAD")
            release.git("push", remote.git_url, "HEAD:refs/heads/main", "refs/tags/v1.0.1")
            with self.assertRaisesRegex(ValueError, "points to"):
                release.prepare(remote, "v1.0.1")
            release.git(*release.BOT, "commit", "--allow-empty", "-m", "New candidate")
            release.git("-C", remote.git_url, "update-ref", "refs/heads/main", original, base)
            with self.assertRaisesRegex(ValueError, "main changed"):
                remote.current_tag("v1.0.0", base)
            # Even a remote rewind that would allow a normal fast-forward is rejected.
            with self.assertRaises(subprocess.CalledProcessError):
                remote.push_main(base, release.git("rev-parse", "HEAD"))
            self.assertEqual(release.git("-C", remote.git_url, "rev-parse", "main"), original)

    def test_publication_requires_verified_assets_and_retries_the_same_draft(self):
        with repository("sha256") as (remote, output):
            commit = release.git("rev-parse", "HEAD")
            paths = {f"asset-{i}": output.parent / f"asset-{i}" for i in range(5)}
            for name, path in paths.items():
                path.write_bytes(name.encode())
            with patch.dict(os.environ, SA_RELEASE_COMMIT=commit, SA_WINDOWS_ARCHIVE_SHA256="dummy"), \
                    patch.object(release, "public_assets", side_effect=ValueError("Invalid archive")):
                with self.assertRaisesRegex(ValueError, "Invalid archive"):
                    release.publish(remote, "v1.0.0", output.parent)
                self.assertIsNone(remote.current_tag("v1.0.0", commit))
            with patch.dict(os.environ, SA_RELEASE_COMMIT=commit, SA_WINDOWS_ARCHIVE_SHA256="dummy"), \
                    patch.object(release, "public_assets", return_value=paths):
                remote.fail_create_response = True
                remote.fail_upload = "asset-2"
                with self.assertRaises(subprocess.CalledProcessError):
                    release.publish(remote, "v1.0.0", output.parent)
                tag_oid = remote.current_tag("v1.0.0", commit)
                self.assertTrue(tag_oid and remote.releases[0]["draft"])
                self.assertIn("Save Anywhere v1.0.0", remote.releases[0]["name"])
                self.assertIn(f"## Changes\n\n{INITIAL_RELEASE_NOTE}\n", remote.releases[0]["body"])
                self.assertIn(release.marker(commit), remote.releases[0]["body"])
                self.assertEqual(remote.assets["asset-2"]["state"], "starter")
                self.assertEqual(remote.calls.count(("PATCH", f"{remote.endpoint}/1")), 0)
                notes = remote.releases[0]["body"]
                remote.releases[0]["body"] = notes.replace(release.marker(commit), release.marker("0" * 64))
                with self.assertRaisesRegex(ValueError, "cannot be matched"):
                    release.publish(remote, "v1.0.0", output.parent)
                remote.releases[0]["body"] = notes
                remote.fail_upload = None
                remote.fail_publish = True
                remote.assets["asset-0"]["digest"] = None  # Exercise binary download verification.
                with self.assertRaisesRegex(ValueError, "still a draft"):
                    release.publish(remote, "v1.0.0", output.parent)
                self.assertEqual(remote.assets.keys(), paths.keys())
                remote.fail_publish = False
                wrong_hash = remote.assets["asset-1"]["digest"]
                remote.assets["asset-1"]["digest"] = "sha256:" + "0" * 64
                with self.assertRaisesRegex(ValueError, "different checksum"):
                    release.publish(remote, "v1.0.0", output.parent)
                remote.assets["asset-1"]["digest"] = wrong_hash
                release.publish(remote, "v1.0.0", output.parent)
                self.assertFalse(remote.releases[0]["draft"])
                self.assertEqual(remote.current_tag("v1.0.0", commit), tag_oid)
                self.assertEqual(remote.calls.count(("POST", remote.endpoint)), 1)
                self.assertEqual(remote.calls.count(("POST", f"{remote.endpoint}/1/assets")), 6)
                with self.assertRaisesRegex(ValueError, "already been published"):
                    release.publish(remote, "v1.0.0", output.parent)

    def test_public_asset_selection_and_version_binding(self):
        import importlib.util
        spec = importlib.util.spec_from_file_location("package", ROOT / "scripts/package.py")
        package = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(package)
        files = package.read_source()
        files["mod.toml"] = release.manifest_version(files["mod.toml"].decode(), "1.10.2").encode()
        with repository("sha256", files) as (_, output), patch.dict(sys.modules, package=package):
            spec.loader.exec_module(package)
            commit = release.git("rev-parse", "HEAD")
            source = package.source_tar(files)
            nrm_manifest = {"id": "polsala_save_anywhere", "game_id": "mm", "version": "1.10.2",
                            "minimum_recomp_version": "1.2.2",
                            "native_libraries": {package.SIDECAR: ["save_anywhere_storage"]}}
            nrm = package.archived({"mod.json": json.dumps(nrm_manifest).encode(), "mod_binary.bin": b"MIPS",
                                    "mod_syms.bin": b"N64RSYMS\x01\x00\x00\x00",
                                    package.THUMBNAIL: files[package.ICON]})
            info = {"version": "1.10.2", "license": "GPL-3.0-only", "git_commit": commit,
                    "source_archive": package.SOURCE, "source_sha256": package.digest(source),
                    "source_files_sha256": package.digest(package.ledger(files)),
                    "dependencies": package.dependency_pins(files), "guest_headers": sorted(package.GUEST_HEADERS)}
            all_files = files | {package.SOURCE: source, package.NRM: nrm, package.LINUX: b"so",
                                 package.WINDOWS: b"dll", package.INFO: json.dumps(info).encode(),
                                 "manifest.json": package.thunderstore_manifest()}
            artifacts = {name: all_files[name] for name in package.ARTIFACTS - set(package.ZIPS)}
            for name, allowed in package.ZIPS.items():
                members = {member: all_files[member] for member in allowed}
                if "manifest.json" in members:
                    members[package.README] = package.thunderstore_readme(members[package.README])
                    self.assertIn(b"](https://raw.githubusercontent.com/polsala/Majoras-Save-Anyware-Mod/main/icon.png)",
                                  members[package.README])
                artifacts[name] = package.archived(members)
            candidate = output.parent / "candidate"
            candidate.mkdir()
            for name, payload in (artifacts | {"SHA256SUMS": package.ledger(artifacts)}).items():
                (candidate / name).write_bytes(payload)
            public = output.parent / "public"
            public.mkdir()
            windows = release.file_digest(candidate / "Save_Anywhere-1.10.2-Windows-x64.zip")
            with patch.dict(os.environ, SA_RELEASE_COMMIT=commit), patch.object(package, "validate_native"):
                selected = release.public_assets(candidate, public, "v1.10.2", commit, windows)
                expected = {*package.ZIPS, package.SOURCE}
                self.assertEqual(selected.keys(), expected | {"SHA256SUMS"})
                self.assertEqual(selected["SHA256SUMS"].read_bytes(), package.ledger({n: artifacts[n] for n in expected}))
                self.assertEqual((candidate / "SHA256SUMS").read_bytes(), package.ledger(artifacts))
                with self.assertRaisesRegex(ValueError, "differs from the manifest"):
                    release.public_assets(candidate, public, "v1.10.3", commit, windows)
                with self.assertRaisesRegex(ValueError, "Windows did not validate"):
                    release.public_assets(candidate, public, "v1.10.2", commit, "0" * 64)
                with self.assertRaisesRegex(ValueError, "differs from the release commit"):
                    release.MANIFEST.write_text(release.MANIFEST.read_text() + "\n# edit\n")
                    release.git(*release.BOT, "commit", "-am", "Changed source")
                    newer = release.git("rev-parse", "HEAD")
                    release.public_assets(candidate, public, "v1.10.2", newer, windows)
                with patch.dict(os.environ, SA_RELEASE_COMMIT="0" * 64), \
                        self.assertRaisesRegex(ValueError, "Unexpected Git revision"):
                    release.public_assets(candidate, public, "v1.10.2", commit, windows)

                thunderstore = "Save_Anywhere-1.10.2-Thunderstore.zip"
                contents = package.read_zip(artifacts[thunderstore], package.ZIPS[thunderstore])
                for member, payload, error in (
                    ("manifest.json", contents["manifest.json"].replace(b"1.10.2", b"1.10.3"),
                     "Unexpected Thunderstore manifest"),
                    (package.ICON, b"wrong icon", r"icon\.png differs"),
                ):
                    with self.subTest(member=member):
                        wrong = artifacts | {thunderstore: package.archived(contents | {member: payload})}
                        (candidate / thunderstore).write_bytes(wrong[thunderstore])
                        (candidate / "SHA256SUMS").write_bytes(package.ledger(wrong))
                        with self.assertRaisesRegex(ValueError, error):
                            release.public_assets(candidate, public, "v1.10.2", commit, windows)
                (candidate / thunderstore).write_bytes(artifacts[thunderstore])
                nrm_members = package.read_zip(nrm, package.NRM_FILES)
                wrong = artifacts | {package.NRM: package.archived(nrm_members | {package.THUMBNAIL: b"wrong icon"})}
                (candidate / package.NRM).write_bytes(wrong[package.NRM])
                (candidate / "SHA256SUMS").write_bytes(package.ledger(wrong))
                with self.assertRaisesRegex(ValueError, "NRM thumbnail differs from the source icon"):
                    release.public_assets(candidate, public, "v1.10.2", commit, windows)
                (candidate / package.NRM).write_bytes(nrm)
                (candidate / "SHA256SUMS").write_bytes(package.ledger(artifacts))
                (candidate / package.WINDOWS).write_bytes(b"tampered")
                with self.assertRaisesRegex(ValueError, "Release checksums differ"):
                    release.public_assets(candidate, public, "v1.10.2", commit, windows)


if __name__ == "__main__":
    unittest.main()
