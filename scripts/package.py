# SPDX-FileCopyrightText: 2026 PSala
# SPDX-License-Identifier: GPL-3.0-only

"""Build both packages from one validated source snapshot and verify every member."""
import argparse
import gzip
import hashlib
import io
import json
import os
from pathlib import Path
import re
import shlex
import struct
import subprocess
import sys
import tarfile
import tempfile
import tomllib
import zipfile

BUILD = Path("build")
VERSION = tomllib.loads(Path("mod.toml").read_text())["manifest"]["version"]
PREFIX = f"Save_Anywhere-{VERSION}"
SOURCE = f"{PREFIX}-Source.tar.gz"
NRM = "save_anywhere.nrm"
SIDECAR = "save_anywhere_storage"
LINUX = f"{SIDECAR}.so"
WINDOWS = f"{SIDECAR}.dll"
INFO = "BUILD-INFO.json"
ICON = "icon.png"
THUMBNAIL = "thumb.png"
README = "README.md"
REPOSITORY = "polsala/Majoras-Save-Anyware-Mod"
NRM_FILES = {"mod.json", "mod_binary.bin", "mod_syms.bin", THUMBNAIL}
LICENSES = {
    "LICENSE",
    "licenses/GCC-Runtime-Exception-3.1.txt",
    "licenses/MMRecompModTemplate-CC0.txt",
    "licenses/N64Recomp-MIT.txt",
}
WINDOWS_LICENSES = {
    "licenses/MinGW-w64-AUTHORS.txt",
    "licenses/MinGW-w64-ZPL-2.1.txt",
    "licenses/MinGW-w64-component-notices.txt",
    "licenses/MinGW-w64-winpthreads.txt",
}
DOCS = {README, "CHANGELOG.md", "THIRD_PARTY_NOTICES.md", "docs/distribution.md", "docs/legal.md"}
INPUT_HASHES = "scripts/release-inputs.sha256"
DEPENDENCIES = "scripts/dependencies.lock"
VENDOR = {
    "vendor/MMRecompModTemplate/include/modding.h",
    "vendor/MMRecompModTemplate/include/recompconfig.h",
    "vendor/MMRecompModTemplate/include/recompui.h",
    "vendor/MMRecompModTemplate/include/recompui_event_structs.h",
    "vendor/MMRecompModTemplate/include/recomputils.h",
    "vendor/MMRecompModTemplate/include/dummy_headers/code/sub_s/sub_s.h",
    "vendor/MMRecompModTemplate/include/dummy_headers/objects/gameplay_keep/gameplay_keep.h",
    "vendor/N64Recomp/include/recomp.h",
}
GUEST_ABI = {
    "include/sa_abi/actors.h", "include/sa_abi/checks.h", "include/sa_abi/constants.h",
    "include/sa_abi/guest.h", "include/sa_abi/play.h", "include/sa_abi/save.h",
    "include/sa_abi/sdk/PR/ultratypes.h", "include/sa_abi/types.h",
}
GUEST_SDK = {name for name in VENDOR if Path(name).parent.as_posix() == "vendor/MMRecompModTemplate/include"}
GUEST_SOURCES = {"src/actors.c", "src/checkpoint.c", "src/main.c", "src/participants.c", "src/restore.c", "src/ui.c"}
GUEST_HEADERS = GUEST_ABI | GUEST_SDK | {
    "include/sa_deferred.h", "include/sa_format.h", "include/sa_game.h",
    "include/sa_participant.h", "include/sa_restore.h", "include/sa_scene_bounds.h",
}
SOURCE_FILES = LICENSES | WINDOWS_LICENSES | DOCS | VENDOR | {
    ".github/workflows/build.yml",
    "CONTRIBUTING.md", "Makefile", "mod.ld", "mod.toml", ICON,
    "abi/mm.us.rev1.datasyms.toml", "abi/mm.us.rev1.syms.toml",
    "docs/actors.md", "docs/architecture.md", "docs/compatibility.md", "docs/release-report.md",
    "docs/snapshot-format.md", "docs/testing.md",
    "include/objects/object_box/object_box.h",
    "native/bridge.cpp", "native/exports.map", "native/storage.cpp", "native/storage.hpp",
    "scripts/bootstrap.sh", "scripts/entrance_table.py", "scripts/inspect_recovery.py", "scripts/package.py",
    "scripts/reference_symbols.py", DEPENDENCIES, INPUT_HASHES,
} | GUEST_HEADERS | GUEST_SOURCES
BASE_ZIP = LICENSES | DOCS | {NRM, INFO, SOURCE, ICON, "docs/actors.md", "docs/compatibility.md"}
ZIPS = {
    f"{PREFIX}-Linux-x64.zip": BASE_ZIP | {LINUX},
    f"{PREFIX}-Windows-x64.zip": BASE_ZIP | WINDOWS_LICENSES | {WINDOWS},
    f"{PREFIX}-Thunderstore.zip": BASE_ZIP | WINDOWS_LICENSES | {LINUX, WINDOWS, "manifest.json"},
}
ARTIFACTS = set(ZIPS) | {NRM, LINUX, WINDOWS, SOURCE}
AUDIT_FILES = ("mod.elf", "mod.map", "mod_binary.bin", "mod_syms.bin", "windows.map")
GPL_SHA256 = "3972dc9744f6499f0f9b2dbf76696f2ae7ad8af9b23dde66d6af86c9dfb36986"


def check(condition, message):
    if not condition:
        raise ValueError(message)


def digest(content):
    return hashlib.sha256(content).hexdigest()


def ledger(members):
    return "".join(f"{digest(content)}  {name}\n" for name, content in sorted(members.items())).encode()


def read_source():
    for directory in ("src", "native", "include", "licenses", "vendor", "abi"):
        found = {str(path) for path in Path(directory).rglob("*") if path.is_file() or path.is_symlink()}
        check(found <= SOURCE_FILES, f"Unexpected production input: {sorted(found - SOURCE_FILES)}")
    files = {}
    root = Path.cwd()
    for name in sorted(SOURCE_FILES):
        path = Path(name)
        check(path.is_file() and path.resolve() == root / path, f"Expected a regular source file: {name}")
        files[name] = path.read_bytes()
    validate_source(files)
    return files


def validate_source(files):
    png_header = b"\x89PNG\r\n\x1a\n" + struct.pack(">I4sII", 13, b"IHDR", 256, 256)
    check(files[ICON].startswith(png_header), f"Expected a 256×256 PNG: {ICON}")
    for name, content in files.items():
        if name == ICON:
            continue
        check(b"\0" not in content, f"Expected a text source file: {name}")
        content.decode("utf-8")
    check(digest(files["LICENSE"]) == GPL_SHA256, "LICENSE differs from the official GNU GPL v3 text")
    pins = LICENSES | WINDOWS_LICENSES | VENDOR | {"mod.ld"}
    check(files[INPUT_HASHES] == ledger({name: files[name] for name in pins}), "License or vendored SDK checksum mismatch")


def source_tar(files):
    data = io.BytesIO()
    with gzip.GzipFile(fileobj=data, mode="wb", mtime=0) as compressed:
        with tarfile.open(fileobj=compressed, mode="w") as archive:
            for name, content in sorted(files.items()):
                entry = tarfile.TarInfo(f"{PREFIX}/{name}")
                entry.size = len(content)
                entry.mode = 0o755 if name == "scripts/bootstrap.sh" else 0o644
                archive.addfile(entry, io.BytesIO(content))
    return data.getvalue()


def read_source_tar(contents):
    with tarfile.open(fileobj=io.BytesIO(contents), mode="r:gz") as archive:
        members = archive.getmembers()
        expected = {f"{PREFIX}/{name}" for name in SOURCE_FILES}
        check({item.name for item in members} == expected and len(members) == len(expected),
              "Unexpected or duplicate source archive member")
        check(all(item.isfile() for item in members), "Source members must be regular files")
        files = {item.name.removeprefix(f"{PREFIX}/"): archive.extractfile(item).read() for item in members}
    validate_source(files)
    return files


def archived(members):
    data = io.BytesIO()
    with zipfile.ZipFile(data, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as output:
        for name, content in sorted(members.items()):
            info = zipfile.ZipInfo(name, (1980, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o100644 << 16
            output.writestr(info, content)
    return data.getvalue()


def read_zip(contents, expected):
    with zipfile.ZipFile(io.BytesIO(contents)) as archive:
        entries = archive.infolist()
        check({entry.filename for entry in entries} == expected and len(entries) == len(expected),
              f"Unexpected, missing or duplicate ZIP members: {archive.namelist()}")
        check(all(not entry.is_dir() and entry.external_attr >> 28 in (0, 8) for entry in entries),
              "ZIP members must be regular files")
        check(archive.testzip() is None, "ZIP CRC check failed")
        return {name: archive.read(name) for name in expected}


def validate_nrm(members, icon):
    manifest = json.loads(members["mod.json"])
    check(manifest["id"] == "polsala_save_anywhere" and manifest["game_id"] == "mm"
          and manifest["version"] == VERSION and manifest["minimum_recomp_version"] == "1.2.2",
          "Unexpected NRM manifest identity")
    check(manifest["native_libraries"] == {SIDECAR: ["save_anywhere_storage"]}, "Unexpected NRM native libraries")
    check(members["mod_syms.bin"].startswith(b"N64RSYMS\x01\x00\x00\x00"), "Unsupported symbol metadata")
    check(bool(members["mod_binary.bin"]), "Missing MIPS payload")
    check(members[THUMBNAIL] == icon, "NRM thumbnail differs from the source icon")


def validate_native(build):
    linux = (build / LINUX).read_bytes()
    windows = (build / WINDOWS).read_bytes()
    check(linux[:6] == b"\x7fELF\x02\x01" and linux[18:20] == b"\x3e\x00", "Expected an x86-64 ELF sidecar")
    pe = int.from_bytes(windows[60:64], "little")
    check(windows[:2] == b"MZ" and windows[pe : pe + 6] == b"PE\0\0\x64\x86", "Expected an x86-64 DLL")
    linux_exports = subprocess.check_output(["nm", "-D", "--defined-only", build / LINUX], text=True)
    windows_info = subprocess.check_output(["objdump", "-p", build / WINDOWS], text=True)
    windows_exports = windows_info.split("[Ordinal/Name Pointer] Table", 1)[1].split("\n\n", 1)[0].splitlines()
    exports = {"recomp_api_version", SIDECAR}
    check({line.split()[-1] for line in linux_exports.splitlines()} == exports, "Unexpected Linux exports")
    check({line.split()[-1] for line in windows_exports if line.lstrip().startswith("[")} == exports,
          "Unexpected Windows exports")
    return linux, windows


def git_tree_matches(directory, revision, files):
    tree = subprocess.check_output(["git", "-C", directory, "ls-tree", "-rz", revision])
    blobs = {}
    for entry in tree.split(b"\0")[:-1]:
        metadata, name = entry.split(b"\t", 1)
        mode, kind, oid = metadata.split()
        if kind == b"blob" and mode in (b"100644", b"100755"):
            blobs[os.fsdecode(name)] = oid.decode()
    algorithm = "sha1" if len(revision) == 40 else "sha256"
    return all(
        blobs.get(name) == hashlib.new(algorithm, f"blob {len(content)}\0".encode() + content).hexdigest()
        for name, content in files.items()
    )


def git_revision(files):
    probe = subprocess.run(["git", "rev-parse", "--show-toplevel"], capture_output=True, text=True)
    if probe.returncode != 0 or Path(probe.stdout.strip()) != Path.cwd():
        return None
    revision = subprocess.check_output(["git", "rev-parse", "HEAD"], text=True).strip()
    return revision if git_tree_matches(Path.cwd(), revision, files) else None


def dependency_pins(files):
    return {
        name: {"url": url, "commit": commit}
        for line in files[DEPENDENCIES].decode().splitlines() if line and not line.startswith("#")
        for name, url, commit in [line.split()]
    }


def verify_build_dependencies(deps, pins):
    checkout = deps / "recompiler"
    git = ["git", "-C", checkout]
    top = subprocess.check_output([*git, "rev-parse", "--show-toplevel"], text=True).strip()
    head = subprocess.check_output([*git, "rev-parse", "HEAD"], text=True).strip()
    status = subprocess.check_output([*git, "status", "--porcelain", "--untracked-files=all", "--ignore-submodules=none"])
    submodules = subprocess.check_output([*git, "submodule", "status", "--recursive"], text=True)
    check(Path(top) == checkout and head == pins["recompiler"]["commit"] and not status
          and all(line.startswith(" ") for line in submodules.splitlines()),
          "Build dependency differs from its clean pinned recompiler and submodule revisions")
    tool = deps / "tool-build" / "RecompModTool"
    check(tool.is_file() and os.access(tool, os.X_OK), "Run scripts/bootstrap.sh to build RecompModTool")
    return digest(tool.read_bytes())


def guest_headers(build):
    headers = set()
    root = Path.cwd()
    for source in sorted(GUEST_SOURCES):
        depfile = build / Path(source).with_suffix(".d").name
        # Clang -MD emits every header. Read the primary rule before the -MP stubs.
        rule = depfile.read_text().replace("\\\n", " ").splitlines()[0]
        inputs = set(shlex.split(rule.split(": ", 1)[1]))
        unexpected = inputs - GUEST_HEADERS - {source}
        check(not unexpected, f"Unexpected guest dependencies in {depfile}: {sorted(unexpected)}")
        check({source, "include/sa_abi/guest.h", "include/sa_abi/checks.h"} <= inputs,
              f"Missing production source or ABI in {depfile}")
        check(all(Path(name).resolve(strict=True) == root / name for name in inputs),
              f"Guest dependencies must resolve inside the approved source tree: {depfile}")
        headers.update(inputs - {source})
    check(headers == GUEST_HEADERS, f"Missing production headers: {sorted(GUEST_HEADERS - headers)}")
    return sorted(headers)


def build_info(args, files, source):
    revision = git_revision(files)
    expected = os.environ.get("SA_RELEASE_COMMIT")
    check(not expected or expected == revision, "Source input differs from the requested Git revision")
    compilers = {
        "MIPS_CC": args.mips_cc, "MIPS_LD": args.mips_ld,
        "NATIVE_CXX": args.native_cxx, "WINDOWS_CXX": args.windows_cxx,
    }
    compiler_versions = {
        name: subprocess.check_output([*shlex.split(command), "--version"], text=True).splitlines()[0]
        for name, command in compilers.items()
    }
    return {
        "version": VERSION,
        "license": "GPL-3.0-only",
        "git_commit": revision,
        "source_files_sha256": digest(ledger(files)),
        "source_archive": SOURCE,
        "source_sha256": digest(source),
        "compiler_commands": compilers,
        "compiler_versions": compiler_versions,
        "dependencies": dependency_pins(files),
    }


def thunderstore_manifest():
    return json.dumps({
        "name": "Save_Anywhere",
        "version_number": VERSION,
        "website_url": "",
        "description": "Independent grounded gameplay checkpoints for Majora's Mask: Recompiled.",
        "dependencies": [],
    }, indent=2).encode()


def thunderstore_readme(readme):
    readme = readme.decode("utf-8").removeprefix('<div align="center">\n\n').replace("\n</div>\n", "", 1)
    icon_url = f"https://raw.githubusercontent.com/{REPOSITORY}/main/{ICON}"
    readme = readme.replace(f"]({ICON})", f"]({icon_url})")
    return re.sub(r"\]\((docs/[^)]+|LICENSE|THIRD_PARTY_NOTICES\.md)\)",
                  rf"](https://github.com/{REPOSITORY}/blob/main/\1)", readme).encode()


def verify(directory):
    expected = ARTIFACTS | {"SHA256SUMS"}
    check({path.name for path in directory.iterdir()} == expected, "Unexpected or missing release artifact")
    check(all((directory / name).is_file() and not (directory / name).is_symlink() for name in expected),
          "Release artifacts must be regular files")
    artifacts = {name: (directory / name).read_bytes() for name in ARTIFACTS}
    check((directory / "SHA256SUMS").read_bytes() == ledger(artifacts), "Release checksums differ")
    files = read_source_tar(artifacts[SOURCE])
    nrm = read_zip(artifacts[NRM], NRM_FILES)
    validate_nrm(nrm, files[ICON])
    first_info = None
    for name, expected_zip in ZIPS.items():
        members = read_zip(artifacts[name], expected_zip)
        info = json.loads(members[INFO])
        check(info["version"] == VERSION and info["license"] == "GPL-3.0-only"
              and info["source_archive"] == SOURCE and info["source_sha256"] == digest(artifacts[SOURCE])
              and info["source_files_sha256"] == digest(ledger(files))
              and info["dependencies"] == dependency_pins(files)
              and info["guest_headers"] == sorted(GUEST_HEADERS), f"Invalid source binding in {name}")
        revision = info["git_commit"]
        check(revision is None or re.fullmatch(r"[a-f0-9]{40}|[a-f0-9]{64}", revision), f"Invalid Git revision in {name}")
        expected_commit = os.environ.get("SA_RELEASE_COMMIT")
        check(not expected_commit or revision == expected_commit, f"Unexpected Git revision in {name}")
        check(first_info is None or first_info == members[INFO], f"Build metadata differs in {name}")
        first_info = members[INFO]
        thunderstore = "manifest.json" in members
        for member in expected_zip & (SOURCE_FILES | ARTIFACTS):
            expected_member = files[member] if member in files else artifacts[member]
            if thunderstore and member == README:
                expected_member = thunderstore_readme(expected_member)
            check(members[member] == expected_member, f"{member} differs in {name}")
        if thunderstore:
            check(members["manifest.json"] == thunderstore_manifest(), "Unexpected Thunderstore manifest")
    validate_native(directory)
    print(f"Verified {VERSION} archives and source SHA-256 {digest(artifacts[SOURCE])}")


def package(args):
    files = read_source()
    source = source_tar(files)
    info = build_info(args, files, source)
    tool_hash = verify_build_dependencies(args.deps, info["dependencies"])
    BUILD.mkdir(exist_ok=True)
    args.output.parent.mkdir(exist_ok=True, parents=True)
    check(not args.output.exists() or {path.name for path in args.output.iterdir()} <= ARTIFACTS | {"SHA256SUMS"},
          f"Unexpected existing files in {args.output}. Choose a fresh SA_DIST_DIR.")
    with tempfile.TemporaryDirectory(prefix="release-", dir=BUILD) as temporary:
        temp = Path(temporary).resolve()
        work = temp / "source"
        for name, content in read_source_tar(source).items():
            path = work / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(content)
        excluded = {"MAKEFLAGS", "MAKEOVERRIDES", "MFLAGS", "CPATH", "C_INCLUDE_PATH", "CPLUS_INCLUDE_PATH"}
        env = {name: value for name, value in os.environ.items() if name not in excluded}
        subprocess.run(
            [args.make, "all", "windows", f"DEPS={args.deps}", f"PYTHON={sys.executable}",
             *(f"{name}={command}" for name, command in info["compiler_commands"].items())],
            cwd=work, env=env, check=True,
        )
        check(tool_hash == verify_build_dependencies(args.deps, info["dependencies"]),
              "Build tool changed during packaging")
        built = work / "build"
        info["guest_headers"] = guest_headers(built)
        nrm = read_zip((built / NRM).read_bytes(), NRM_FILES)
        validate_nrm(nrm, files[ICON])
        linux, windows = validate_native(built)
        content = files | {
            NRM: archived(nrm), LINUX: linux, WINDOWS: windows, SOURCE: source,
            INFO: json.dumps(info, indent=2, sort_keys=True).encode() + b"\n",
            "manifest.json": thunderstore_manifest(),
        }
        artifacts = {name: content[name] for name in ARTIFACTS - set(ZIPS)}
        for name, allowed in ZIPS.items():
            members = {member: content[member] for member in allowed}
            if "manifest.json" in members:
                members[README] = thunderstore_readme(members[README])
            artifacts[name] = archived(members)

        with tempfile.TemporaryDirectory(prefix=".release-", dir=args.output.parent) as staged:
            candidate = Path(staged)
            for name, data in artifacts.items():
                (candidate / name).write_bytes(data)
            (candidate / "SHA256SUMS").write_bytes(ledger(artifacts))
            verify(candidate)
            args.output.mkdir(exist_ok=True)
            for name in sorted(artifacts):
                (candidate / name).replace(args.output / name)
            (candidate / "SHA256SUMS").replace(args.output / "SHA256SUMS")
        audit = BUILD / "release-audit"
        audit.mkdir(exist_ok=True)
        for name in AUDIT_FILES:
            (audit / name).write_bytes((built / name).read_bytes())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--verify", type=Path)
    mode.add_argument("--audit-guest", type=Path)
    parser.add_argument("--output", type=Path, default=Path(os.environ.get("SA_DIST_DIR", "dist")))
    parser.add_argument("--make", default="make")
    parser.add_argument("--deps", type=Path, default=Path(".deps"))
    parser.add_argument("--mips-cc", default="clang-19")
    parser.add_argument("--mips-ld", default="ld.lld-19")
    parser.add_argument("--native-cxx", default="c++")
    parser.add_argument("--windows-cxx", default="x86_64-w64-mingw32-g++")
    args = parser.parse_args()
    args.deps = args.deps.resolve()
    try:
        if args.verify:
            verify(args.verify)
        elif args.audit_guest:
            print(f"Verified {len(guest_headers(args.audit_guest))} production guest headers")
        else:
            package(args)
    except (OSError, ValueError, KeyError, IndexError, EOFError, tarfile.TarError,
            zipfile.BadZipFile, subprocess.CalledProcessError) as error:
        sys.exit(f"Release validation failed: {error}")


if __name__ == "__main__":
    main()
