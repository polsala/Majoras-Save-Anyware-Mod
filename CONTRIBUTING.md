# Contributing

Save Anywhere is a community project. Bug reports, documentation fixes and focused patches are welcome.

## Report a bug

Open a [GitHub issue](https://github.com/polsala/Majoras-Save-Anyware-Mod/issues) with the mod and runtime versions, operating system, game revision, enabled mods and steps to reproduce. For a checkpoint issue, include the scene, room, Link's form, what he was doing and whether the problem followed a restart or room change. A short, redacted diagnostic excerpt can help.

Keep ROMs, personal saves and proprietary assets out of issues, pull requests and test fixtures. A short description or a synthetic fixture is enough to share a reproducible case.

## Build and test

Use Zelda64Recomp 1.2.2 and Majora's Mask North American US revision 1 as the compatibility target. Follow the [build instructions](docs/distribution.md#build-from-source) for the toolchain. From a repository checkout, bootstrap the developer references and run the relevant tests.

```sh
./scripts/bootstrap.sh
make test test-game test-bridge
```

See the [testing guide](docs/testing.md) for targeted tests and gameplay checks. Use a disposable copy of the original save for gameplay testing. For changes to capture or restore, consult the [architecture](docs/architecture.md) and [snapshot format](docs/snapshot-format.md).

## Submit a change

Open a pull request describing the change, why it is needed and what you tested. Keep patches focused and match the surrounding code style. Update documentation or covering tests when the change affects the supported checkpoint contract.

Project contributions are licensed under GPL-3.0-only. Preserve existing upstream notices and identify any external code or data in the pull request. [Third-party notices](THIRD_PARTY_NOTICES.md)
