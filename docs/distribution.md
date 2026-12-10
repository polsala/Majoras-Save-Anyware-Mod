# Distribution

Save Anywhere is an unofficial fan-made mod for Majora's Mask: Recompiled, independent of Nintendo and the Zelda64Recomp project and without their endorsement or sponsorship. The packages exclude the original game ROM and Nintendo-owned game assets. Supply your own lawfully obtained compatible copy and a separate Zelda64Recomp installation. [GPL v3](../LICENSE) · [Third-party notices](../THIRD_PARTY_NOTICES.md)

## Packages

The Linux and Windows x86-64 ZIPs each contain the NRM, the platform's native library, documentation, applicable notices and the matching source archive. Install the NRM with the sidecar from the same package. [Manual installation](../README.md#installation)

The Thunderstore format adds a manifest, an original clock icon and both native libraries. For manual installation, extract the NRM and the native library for your platform. Standalone NRM and sidecar files are build outputs for verification and downstream packaging with their notices and matching source.

## Publish a release

1. Open **GitHub Actions** and select **Release Save Anywhere**.
2. Open **Run workflow**, select **main**, enter a stable version including the `v` prefix, and click **Run workflow**.
3. Check the completed run and inspect the published release and its downloads. Release notes remain editable on GitHub. [Releases](https://github.com/polsala/Majoras-Save-Anyware-Mod/releases)

```bash
gh workflow run release.yml --ref main -f version=v1.0.0
```

The workflow rejects invalid versions, downgrades and versions already released. It updates `mod.toml` and the changelog on current `main`, using the optional `## Unreleased` entries or commit subjects since the previous published tag. It reuses existing version sections, including the initial 1.0.0 section. A release commit is pushed only when files change.

The same Linux and native Windows jobs used for CI build and verify that exact commit. The Actions artifact contains all three ZIPs, the corresponding source archive, the NRM, both native libraries and the full checksum ledger. After both jobs pass, the publisher verifies the candidate again, creates an annotated tag, uploads the four archives and a public `SHA256SUMS` to a draft, then verifies each upload before marking the release as published and latest. The Thunderstore ZIP is available on GitHub for a separate Thunderstore upload.

If a build or test fails, the release commit can remain on `main`. Retry the same unpublished version after resolving the failure. If upload or publication fails, the tag and draft may remain. Review the publication log, then rerun the failed jobs to use the verified artifacts from the same run. A new dispatch can also resume when `main`, the tag and any draft still match. Leave the draft's commit marker intact while retrying. If a draft has unexpected or conflicting uploaded assets, inspect and resolve them in the draft before retrying. Once a version is tagged, recovery requires that same commit to be the tip of `main`. Coordinate other changes to the branch, tag or draft while publication is in progress.

Actions must be enabled and repository rules must permit the built-in token to push the release commit, create the release tag and manage releases with `contents: write`. Build jobs use `contents: read`. Keep `main` as the default branch. Releases in a private repository are accessible only to users with repository access. Make the repository public to offer downloads to players without a GitHub account.

## Build from source

On Linux, use Git, Make, CMake, ZIP, binutils, Clang and LLD 19, GCC 11 C++, x86-64 MinGW-w64 C++, and Python 3.11 or newer. Run the following in a checkout or in the extracted `Save_Anywhere-X.Y.Z` source directory.

```sh
./scripts/bootstrap.sh --release
make -j2 package NATIVE_CXX=g++-11 WINDOWS_CXX=x86_64-w64-mingw32-g++
python3 scripts/package.py --verify dist
(cd dist && sha256sum -c SHA256SUMS)
```

Release bootstrap fetches the pinned RecompModTool and submodules. The source archive includes the guest interface, the licensed SDK headers, linker and build scripts, and the numeric scene bounds and symbol maps for US revision 1. You can build and package it without a ROM or the original game headers. Developer reference validation uses a repository checkout and a separate bootstrap with the pinned game reference. [Interface provenance](legal.md)

Use a fresh output directory with `SA_DIST_DIR` if `dist` contains other artifacts, and point both verification commands to that directory. If `python3` is older than 3.11, set `PYTHON=python3.11` (or a newer interpreter) when running Make and invoke the verifier with the same interpreter. CI uses `WINDOWS_CXX=x86_64-w64-mingw32-g++-posix` and tests the resulting packaged DLL on Windows.

For byte-for-byte reproduction, match the compiler, binutils, C++ runtime, MinGW-w64 CRT, Python and zlib versions used for the package. Each ZIP's `BUILD-INFO.json` records compiler commands and versions, pinned revisions, the production guest headers and source hashes. A build from a matching clean checkout can record its Git commit. A source archive rebuild identifies the same inputs by their hashes. The packager builds in a fresh directory populated from the source archive and checks include resolution, license hashes, archive contents, source binding and native exports.

## Corresponding source

Each ZIP includes its exact `Save_Anywhere-X.Y.Z-Source.tar.gz`. Offer that archive and `SHA256SUMS` alongside the binary downloads. Provide the matching source at no further charge and keep it available for recipients as required by the GPL.

For the host integration, give recipients equivalent access to the matching runtime source, its build scripts and the exact nested submodule revisions. Keep the source directions beside the binary downloads. If an upstream source location stops providing equivalent access, restore access before continuing to offer the affected binaries. [Pinned Zelda64Recomp 1.2.2 source](https://github.com/Zelda64Recomp/Zelda64Recomp/tree/54950a10408599d1d63802ee21cc2c4b05bfd378) · [Pinned runtime build instructions](https://github.com/Zelda64Recomp/Zelda64Recomp/blob/54950a10408599d1d63802ee21cc2c4b05bfd378/BUILDING.md) · [N64ModernRuntime source](https://github.com/N64Recomp/N64ModernRuntime/tree/df7e820d8c55e4fcb4616c210cbb2c01b25cd48c) · [RT64 source](https://github.com/rt64/rt64/tree/23cab603c4f9f4a8b369b38e036f1aa484603878) · [GPL v3 §§ 1 and 6](../LICENSE)
