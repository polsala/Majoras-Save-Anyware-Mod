# SPDX-FileCopyrightText: 2026 PSala
# SPDX-License-Identifier: GPL-3.0-only

"""Prepare a Save Anywhere release and publish its verified Actions artifact."""

import argparse
import base64
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import tomllib
from urllib.parse import urlencode

SEMVER = r"(?:0|[1-9][0-9]*)\.(?:0|[1-9][0-9]*)\.(?:0|[1-9][0-9]*)"
TAG = re.compile(rf"v{SEMVER}")
SHA = re.compile(r"[0-9a-f]{40}|[0-9a-f]{64}")
HEADING = re.compile(r"^##[ \t]+([^\n]+)$", re.MULTILINE)
VERSION_HEADING = re.compile(rf"(?:\[v?(?P<link>{SEMVER})\]|v?(?P<plain>{SEMVER}))(?=\s|$)")
MAIN = "refs/heads/main"
BOT = ("-c", "user.name=github-actions[bot]", "-c",
       "user.email=41898282+github-actions[bot]@users.noreply.github.com")
MANIFEST = Path("mod.toml")
CHANGELOG = Path("CHANGELOG.md")


def require(condition, message):
    if not condition:
        raise ValueError(message)


def version_key(tag):
    return tuple(int(part) for part in tag[1:].split("."))


def git(*args):
    return subprocess.check_output(["git", *args], text=True).strip()


class Remote:
    def __init__(self):
        self.repo = os.environ["GITHUB_REPOSITORY"]
        self.web = f'{os.environ["GITHUB_SERVER_URL"]}/{self.repo}'
        self.git_url = self.web + ".git"
        self.endpoint = f"repos/{self.repo}/releases"

    def git(self, command, *args, **env):
        # Match the checkout header without installing a credential helper or storing the token.
        auth = base64.b64encode(f'x-access-token:{os.environ["GH_TOKEN"]}'.encode()).decode()
        return subprocess.check_output(
            ["git", f"--config-env=http.{self.git_url}.extraheader=SA_GIT_AUTH", command, *args],
            text=True,
            env=os.environ | {
                "SA_GIT_AUTH": f"Authorization: Basic {auth}", "GIT_TERMINAL_PROMPT": "0", **env,
            },
        )

    def api(self, endpoint, *args, data=None):
        command = ["gh", "api", endpoint, "-H", "X-GitHub-Api-Version: 2022-11-28", *args]
        if data is not None:
            command += ["-H", "Content-Type: application/json", "--input", "-"]
        return subprocess.check_output(
            command, input=json.dumps(data).encode("utf-8") if data is not None else None,
            env=os.environ | {"GH_PROMPT_DISABLED": "1"},
        )

    def pages(self, endpoint):
        pages = json.loads(self.api(f"{endpoint}?per_page=100", "--paginate", "--slurp"))
        return [item for page in pages for item in page]

    def current_tag(self, tag, commit):
        ref = f"refs/tags/{tag}"
        lines = self.git("ls-remote", "--symref", self.git_url, "HEAD", MAIN, ref, f"{ref}^{{}}")
        lines = lines.splitlines()
        refs = {name: value for value, name in (line.split("\t") for line in lines)}
        require(refs.get(MAIN) == commit, "main changed after checkout or preparation. Start a new release run from main.")
        require(f"ref: {MAIN}\tHEAD" in lines, "The remote default branch must be main.")
        if ref not in refs:
            return None
        target = refs.get(f"{ref}^{{}}", refs[ref])
        require(target == commit, f"Existing tag {tag} points to {target}, expected {commit}.")
        require(f"{ref}^{{}}" in refs, f"Existing tag {tag} is lightweight. An annotated release tag is required.")
        return refs[ref]

    def push_main(self, base, commit):
        # Check the ref advertised during this push, including a concurrent rewind.
        # The server then compares that advertised ref when applying the normal push.
        with tempfile.TemporaryDirectory() as hooks:
            hook = Path(hooks, "pre-push")
            hook.write_text(
                '#!/bin/sh\nset -eu\n'
                'read -r local_ref local_sha remote_ref remote_sha\n'
                'if [ "$remote_ref" != refs/heads/main ] || [ "$remote_sha" != "$SA_BASE_COMMIT" ]; then\n'
                '  echo "main changed during release preparation." >&2\n'
                '  exit 1\n'
                'fi\n'
            )
            hook.chmod(0o700)
            self.git("-c", f"core.hooksPath={hooks}", "push", self.git_url, f"{commit}:{MAIN}",
                     SA_BASE_COMMIT=base)


def release_state(remote, tag, current_version):
    releases = remote.pages(remote.endpoint)
    matches = [release for release in releases if release["tag_name"] == tag]
    require(all(release["draft"] for release in matches), f"{tag} has already been published.")
    require(len(matches) <= 1, f"Multiple drafts exist for {tag}.")
    stable = [release["tag_name"] for release in releases
              if not release["draft"] and not release["prerelease"] and TAG.fullmatch(release["tag_name"])]
    previous = max(stable, key=version_key, default=None)
    require(version_key(tag) >= version_key(f"v{current_version}"), f"{tag} is lower than manifest version {current_version}.")
    require(previous is None or version_key(tag) > version_key(previous), f"{tag} is lower than published release {previous}.")
    return (matches[0] if matches else None), previous


def marker(commit):
    return f"<!-- save-anywhere-release-commit: {commit} -->"


def check_draft(draft, tag, commit, tag_oid):
    require(draft["draft"] and not draft["prerelease"] and draft["tag_name"] == tag
            and tag_oid and marker(commit) in (draft["body"] or "").splitlines(),
            f"Draft #{draft['id']} cannot be matched to the verified commit and annotated tag {tag}.")


def manifest_version(text, version):
    original = tomllib.loads(text)
    if original["manifest"]["version"] == version:
        return text
    table = re.search(r"^\[manifest\][ \t]*(?:#[^\n]*)?\n(.*?)(?=^\[|\Z)", text, re.MULTILINE | re.DOTALL)
    require(table is not None, "Missing [manifest] table.")
    fields, count = re.subn(rf'(^[ \t]*version[ \t]*=[ \t]*"){SEMVER}(")', rf'\g<1>{version}\2',
                            table[1], flags=re.MULTILINE)
    require(count == 1, "Expected one version field in [manifest].")
    updated = text[:table.start(1)] + fields + text[table.end(1):]
    original["manifest"]["version"] = version
    require(tomllib.loads(updated) == original, "Manifest update changed fields other than the version.")
    return updated


def sections(text):
    headings = list(HEADING.finditer(text))
    return [(heading, headings[index + 1].start() if index + 1 < len(headings) else len(text))
            for index, heading in enumerate(headings)]


def release_section(text, version):
    found = []
    for heading, end in sections(text):
        match = VERSION_HEADING.match(heading[1].strip())
        if match and (match["link"] or match["plain"]) == version:
            found.append(text[heading.end():end].strip())
    require(len(found) <= 1, f"Changelog has duplicate {version} sections.")
    return found[0] if found else None


def has_entries(body):
    visible = re.sub(r"<!--.*?-->", "", body, flags=re.DOTALL)
    return any(line.strip() and not line.lstrip().startswith("#") for line in visible.splitlines())


def prepare_changelog(text, version, date, fallback):
    if release_section(text, version) is not None:
        return text
    headings = sections(text)
    unreleased = [(heading, end) for heading, end in headings
                  if heading[1].strip().lower() in {"unreleased", "[unreleased]"}]
    require(len(unreleased) <= 1, "Changelog has duplicate Unreleased sections.")
    if unreleased:
        heading, end = unreleased[0]
        body = text[heading.end():end].strip()
        if has_entries(body):
            return f"{text[:heading.end()]}\n\n## {version} — {date}\n\n{body}\n\n{text[end:]}"
        insertion = end
    else:
        insertion = headings[0][0].start() if headings else len(text)
    return f"{text[:insertion].rstrip()}\n\n## {version} — {date}\n\n{fallback()}\n\n{text[insertion:]}".rstrip() + "\n"


def commit_notes(previous, commit):
    revisions = commit
    if previous:
        base = git("rev-parse", "--verify", f"refs/tags/{previous}^{{commit}}")
        require(subprocess.run(["git", "merge-base", "--is-ancestor", base, commit]).returncode == 0,
                f"Published tag {previous} is outside the release commit's history.")
        revisions = f"{base}..{commit}"
    notes = []
    for line in git("log", "--format=%h%x09%s", revisions).splitlines():
        sha, _, subject = line.partition("\t")
        if re.fullmatch(rf"chore\(release\): v{SEMVER}", subject):
            continue
        subject = re.sub(r"([\\`*_{}\[\]<>#!|~])", r"\\\1", subject).replace("@", "&#64;")
        notes.append(f"- `{sha}` {subject or '(No commit subject)'}")
    return "\n".join(notes) or "No additional commits since the previous release."


def prepare(remote, tag):
    commit = git("rev-parse", "HEAD")
    manifest = MANIFEST.read_text(encoding="utf-8")
    current = tomllib.loads(manifest)["manifest"]["version"]
    require(TAG.fullmatch(f"v{current}"), "Manifest must contain a stable semantic version.")
    draft, previous = release_state(remote, tag, current)
    tag_oid = remote.current_tag(tag, commit)
    if draft:
        check_draft(draft, tag, commit, tag_oid)
    version = tag[1:]
    updated_manifest = manifest_version(manifest, version)
    changelog = CHANGELOG.read_text(encoding="utf-8")
    date = datetime.now(timezone.utc).date().isoformat()
    updated_changelog = prepare_changelog(changelog, version, date, lambda: commit_notes(previous, commit))
    require(release_section(updated_changelog, version) is not None, "Missing prepared changelog section.")
    if (updated_manifest, updated_changelog) != (manifest, changelog):
        require(not tag_oid, f"Preparation would change the commit already tagged as {tag}.")
        MANIFEST.write_text(updated_manifest, encoding="utf-8")
        CHANGELOG.write_text(updated_changelog, encoding="utf-8")
        git("diff", "--check")
        git("add", "--", str(MANIFEST), str(CHANGELOG))
        git(*BOT, "commit", "-m", f"chore(release): {tag}", "--", str(MANIFEST), str(CHANGELOG))
        candidate = git("rev-parse", "HEAD")
        require(not remote.current_tag(tag, commit), f"{tag} was tagged during preparation.")
        remote.push_main(commit, candidate)
        commit = candidate
    remote.current_tag(tag, commit)
    print(f"Prepared {tag} at {commit}.")
    with Path(os.environ["GITHUB_OUTPUT"]).open("a", encoding="utf-8") as output:
        output.write(f"tag={tag}\ncommit={commit}\n")


def file_digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def public_assets(candidate, staging, tag, commit, windows_hash):
    import package  # The packager reads the version from the checked-out manifest.

    require(tag == f"v{package.VERSION}", "Release tag differs from the manifest version.")
    package.verify(candidate)
    source = package.read_source_tar((candidate / package.SOURCE).read_bytes())
    require(package.git_tree_matches(Path.cwd(), commit, source), "Source archive differs from the release commit's tree.")
    windows = candidate / f"{package.PREFIX}-Windows-x64.zip"
    require(windows_hash == file_digest(windows), "Windows did not validate the candidate's exact Windows ZIP.")
    names = set(package.ZIPS) | {package.SOURCE}
    ledger = (candidate / "SHA256SUMS").read_text(encoding="ascii").splitlines(keepends=True)
    public_ledger = staging / "SHA256SUMS"
    public_ledger.write_text(
        "".join(line for line in ledger if line.rstrip("\n").split("  ", 1)[1] in names), encoding="ascii",
    )
    return {path.name: path for path in [*(candidate / name for name in sorted(names)), public_ledger]}


def release_notes(remote, tag, commit, previous):
    manifest = tomllib.loads(MANIFEST.read_text(encoding="utf-8"))["manifest"]
    changes = release_section(CHANGELOG.read_text(encoding="utf-8"), manifest["version"])
    if changes is None or not has_entries(changes):
        changes = commit_notes(previous, commit)
    # Anchor relative links from the changelog to the released documentation.
    docs = f"{remote.web}/blob/{tag}"
    changes = re.sub(r"(?<=\]\()(?=(?:docs/|README\.md))", f"{docs}/", changes)
    runtime = manifest["minimum_recomp_version"]
    game_pin = next(line.split() for line in Path("scripts/dependencies.lock").read_text().splitlines()
                    if line.startswith("game "))
    upstream = game_pin[1].removesuffix(".git")
    return f"""## Changes

{changes}

## Install

1. Download the Linux x86-64 or Windows x86-64 ZIP and close Zelda64Recomp.
2. Extract `save_anywhere.nrm` and its matching sidecar (`.so` on Linux or `.dll` on Windows) into the runtime's `mods` directory.
3. Enable **Save Anywhere** in **Mods** and start the game. [Installation]({docs}/README.md#installation) · [Controls]({docs}/README.md#controls)

This release targets Zelda64Recomp **{runtime}** and Majora's Mask **North American US revision 1**. On Steam Deck, use the Linux ZIP with a compatible x86-64 runtime and system libraries. Physical Steam Deck gameplay remains untested. [Compatibility]({docs}/docs/compatibility.md)

## License and source

Save Anywhere is GPL-3.0-only. The matching source archive is included in each ZIP and available as a separate download. For the host integration, use the pinned Zelda64Recomp source, build instructions and exact submodule revisions. [Corresponding-source directions]({docs}/docs/distribution.md#corresponding-source) · [Runtime source]({upstream}/tree/{game_pin[2]}) · [Runtime build instructions]({upstream}/blob/{game_pin[2]}/BUILDING.md)

{marker(commit)}
"""


def verify_asset(remote, asset, path):
    name = path.name
    require(asset["state"] == "uploaded" and asset["size"] == path.stat().st_size,
            f"Draft asset {name} has an unexpected state or size.")
    actual = asset.get("digest")
    if not actual:
        content = remote.api(f"{remote.endpoint}/assets/{asset['id']}", "-H", "Accept: application/octet-stream")
        actual = f"sha256:{hashlib.sha256(content).hexdigest()}"
    require(actual == f"sha256:{file_digest(path)}", f"Draft asset {name} has a different checksum.")


def draft_assets(remote, endpoint, expected):
    assets = remote.pages(f"{endpoint}/assets")
    by_name = {asset["name"]: asset for asset in assets}
    require(len(by_name) == len(assets) and by_name.keys() <= expected.keys(),
            "Draft has unexpected or duplicate assets.")
    return by_name


def upload_assets(remote, draft, endpoint, expected, tag, commit, tag_oid):
    existing = draft_assets(remote, endpoint, expected)
    for name, asset in existing.items():
        if asset["state"] != "starter":
            verify_asset(remote, asset, expected[name])
    for name, path in expected.items():
        asset = existing.get(name)
        if asset and asset["state"] != "starter":
            continue
        check_draft(json.loads(remote.api(endpoint)), tag, commit, tag_oid)
        if asset:
            # GitHub can leave an empty starter asset after an upstream upload failure.
            remote.api(f"{remote.endpoint}/assets/{asset['id']}", "--method", "DELETE")
        upload_url = f"https://uploads.github.com/{endpoint}/assets?{urlencode({'name': name})}"
        remote.api(upload_url, "--method", "POST", "-H", "Content-Type: application/octet-stream",
                   "--input", str(path))
        print(f"Uploaded {name} to draft #{draft['id']}.", flush=True)


def publish(remote, tag, candidate):
    commit = os.environ["SA_RELEASE_COMMIT"]
    require(SHA.fullmatch(commit) and git("rev-parse", "HEAD") == commit, "Unexpected publication checkout.")
    with tempfile.TemporaryDirectory() as temp:
        expected = public_assets(candidate, Path(temp), tag, commit, os.environ["SA_WINDOWS_ARCHIVE_SHA256"])
        version = tag[1:]
        draft, previous = release_state(remote, tag, version)
        tag_oid = remote.current_tag(tag, commit)
        if draft:
            check_draft(draft, tag, commit, tag_oid)
        else:
            body = release_notes(remote, tag, commit, previous)

        if not tag_oid:
            ref = f"refs/tags/{tag}"
            git(*BOT, "tag", "-a", "-m", f"Save Anywhere {tag}", "--", tag, commit)
            tag_oid = git("rev-parse", ref)
            require(not remote.current_tag(tag, commit), f"{tag} was tagged concurrently.")
            try:
                remote.git("push", remote.git_url, f"{ref}:{ref}")
            except subprocess.CalledProcessError:
                require(remote.current_tag(tag, commit) == tag_oid, f"Could not push release tag {tag}.")
        require(remote.current_tag(tag, commit) == tag_oid, f"Remote tag {tag} changed.")
        print(f"Verified remote annotated tag {tag} at {commit}.", flush=True)

        current, _ = release_state(remote, tag, version)
        require(current == draft, f"A release or draft for {tag} changed during tagging.")
        if draft is None:
            try:
                draft = json.loads(remote.api(remote.endpoint, "--method", "POST", data={
                    "tag_name": tag, "target_commitish": commit, "name": f"Save Anywhere {tag}",
                    "body": body, "draft": True, "prerelease": False, "make_latest": "false",
                }))
            except subprocess.CalledProcessError:
                draft, _ = release_state(remote, tag, version)
                require(draft is not None, f"Tag {tag} is verified, but no release draft could be found.")
        check_draft(draft, tag, commit, tag_oid)
        endpoint = f"{remote.endpoint}/{draft['id']}"
        print(f"Release #{draft['id']} is a draft. Verifying its assets before publication.", flush=True)
        upload_assets(remote, draft, endpoint, expected, tag, commit, tag_oid)

        verified = draft_assets(remote, endpoint, expected)
        require(verified.keys() == expected.keys(), f"Draft #{draft['id']} is missing release assets.")
        for name, asset in verified.items():
            verify_asset(remote, asset, expected[name])
        current, _ = release_state(remote, tag, version)
        require(current and current["id"] == draft["id"], f"Draft #{draft['id']} changed before publication.")
        check_draft(current, tag, commit, tag_oid)
        require(remote.current_tag(tag, commit) == tag_oid, f"Remote tag {tag} changed.")
        try:
            result = json.loads(remote.api(endpoint, "--method", "PATCH", data={"draft": False, "make_latest": "true"}))
        except subprocess.CalledProcessError:
            # A request can succeed even when the runner loses the response.
            result = json.loads(remote.api(endpoint))
            require(not result["draft"], f"Publication failed. Release #{draft['id']} is still a draft.")
        require(result["id"] == draft["id"] and not result["draft"] and result["tag_name"] == tag,
                f"Publication state of release #{draft['id']} could not be confirmed.")
        print(f"Published {result['html_url']}.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("phase", choices=("prepare", "publish"))
    parser.add_argument("candidate", nargs="?", type=Path)
    args = parser.parse_args()
    try:
        tag = os.environ["SA_REQUESTED_VERSION"]
        require(TAG.fullmatch(tag), "Enter a stable release version in the form vX.Y.Z.")
        remote = Remote()
        if args.phase == "prepare":
            prepare(remote, tag)
        else:
            require(args.candidate is not None, "A downloaded candidate directory is required.")
            publish(remote, tag, args.candidate)
    except (ValueError, KeyError, OSError, subprocess.CalledProcessError) as error:
        sys.exit(f"Release {args.phase} failed: {error}")


if __name__ == "__main__":
    main()
