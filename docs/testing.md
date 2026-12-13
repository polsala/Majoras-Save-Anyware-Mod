# Validation

Run developer validation from a repository checkout. The host codec tests and gameplay probes use the reference headers and fixtures. Release packaging uses the separate production interface.

```sh
./scripts/bootstrap.sh
make test test-game test-bridge stress sanitize sanitize-game analyze \
  check-production-deps check-scene-bounds check-reference-symbols check-reference-abi
```

`check-reference-abi` checks guest sizes, field offsets and types, numeric values and function declarations under Clang's big-endian MIPS o32 target. It builds the same six C sources through the pinned reference, then compares both NRM payload files. Host codec fixtures exercise legacy and current checkpoint semantics using host layouts. The clean production archive build and checksum commands are in [distribution](distribution.md).

## Linux gameplay harness

The Linux integration harness uses Xvfb, xdotool, ImageMagick, Python 3.11 or newer, the installed Zelda64Recomp 1.2.2, a locally supplied ROM and a disposable flash fixture. It copies flash files into an isolated profile, installs the package, checks captured payloads against the committed slot, and compares pre-update and first-update diagnostics. It checks continued movement by creating a second checkpoint and compares original flash hashes around the checkpoint operations. It terminates the child process and deletes the temporary profile. Evidence contains logs, hashes and screenshots when requested by the harness. Store it outside release archives.

Set `PACKAGE` to the path of the Linux ZIP you want to test.

```sh
python3.11 tests/ordinary_gameplay.py --game "$GAME" --rom "$ROM" --flash "$DISPOSABLE_FLASH" \
  --package "$PACKAGE" --evidence /tmp/save-anywhere-ordinary
```

The ordinary suite uses stock gameplay inputs, the matching packaged NRM and sidecar, and a private copy of the original flash. It records each shortcut once, tests a normal shutdown and restart, checks the recovery copies and verifies empty and damaged checkpoints. Add `--virtual-controller` with the SDL fixture to run the same shortcuts through the runtime's controller mapping.

Build the read-only observer with `make game-probe`. In `--mode defaults`, the harness starts without a Save Anywhere configuration file and leaves diagnostics off. It checks the committed checkpoint against observed gameplay, moves away, and requires one scene initialization followed by stable samples at the saved position and clock before testing movement again. It checks the displayed UI and hashes both native flash files. The diagnostics-enabled ordinary suite remains available.

Run `--mode upgrade --previous-package "$PUBLISHED_100"` with the published 1.0.0 Linux ZIP and the candidate `--package`. Use `--upgrade-config` with `missing`, `on`, `off`, `custom-shortcut` and `notifications-off`. Each run writes two generations under 1.0.0 and replaces the NRM and sidecar in place. It checks the effective Quick Load behavior and compares checkpoint generations, native flash, original identity and settings after restart.

Use the same disposable native autosave in `--mode vanilla-progression` and `--mode progression`. The fixture should start as Deku Link with magic and existing progress. The test spends magic through the stock controls. The modded run takes one checkpoint, spends magic again and restores the earlier amount. Both runs wait for a natural autosave, reopen the same slot without Save Anywhere and play the Song of Time. Pass the stock run's `result.json` as `--stock-result` to compare decoded fields. Use `--mode vanilla-owl` and `--mode owl-save` with a disposable Woodfall Owl save and the same comparison option to check Owl Statue persistence. The decoder uses pinned game layout and stock file-load observations. Song of Time resets cycle-specific progress, and Zelda64Recomp 1.2.2 can reopen outdoor autosaves at South Clock Town.

For `--mode notifications`, compile the Linux storage-delay fixture and pass it as `--storage-delay`. The fixture holds the worker on a disposable Quick Save read or write. The scenario covers silent success, visible errors, cancellation, timeout, late completion and scene changes while checking that gameplay resumes and overlays clear.

```sh
cc -Wall -Wextra -Werror -O2 -shared -fPIC tests/storage_delay.c -ldl -o build/sa_storage_delay.so
```

Use the `vanilla`, `enabled` and `after-checkpoint` modes with copies of the same native autosave to compare natural autosaving, then reopen each resulting flash with the mod removed. The stock first-autosave interval can take four minutes. The `interrupted` mode kills the runtime after the native recovery copy commits and checks the original flash after reopening.

```sh
python3 tests/play_game.py --game "$GAME" --rom "$ROM" --flash "$DISPOSABLE_FLASH" \
  --package "$PACKAGE" --fault collision \
  --evidence /tmp/save-anywhere-collision-evidence
```

Build the separate scenario probe to select a vanilla entrance, form and clock without replaying the complete quest. The test still runs capture, restoration and subsequent input through the production game and mod.

```sh
make game-probe
python3 tests/play_game.py --game "$GAME" --rom "$ROM" --flash "$DISPOSABLE_FLASH" \
  --package "$PACKAGE" --probe build/save_anywhere_game_probe.nrm \
  --entrance 0x3000 --scene 27 --form 3 --day 1 \
  --evidence /tmp/save-anywhere-woodfall-evidence
python3 tests/check_gameplay_log.py /tmp/save-anywhere-woodfall-evidence/in-session.log \
  /tmp/save-anywhere-woodfall-evidence/cold-start.log --require-restores 3
```

Use a new evidence directory per run. A run with the final package and no scenario flags checks ordinary capture, restoration, cold restart, continued movement and flash integrity. `--quick-smoke` checks a single same-scene restore and subsequent movement. `--fault actor` corrupts one logical placement while preserving CRC. `--chest` drives a real opening interaction and checks the emitted actor record. `--native-save` invokes the runtime autosave in verified gameplay, verifies the flash changed, and captures an uninstalled replay for visual inspection.

`--native-during-restore` deliberately attempts stock autosaving and a flash write while restoration is unresolved. The harness requires a refusal from the flash worker, a verified rollback and unchanged flash hashes. For restart scenarios, `--fixture-output /tmp/south-clock-town.bin` can prepare a disposable post-intro fixture from a copied original file by saving at entrance `0xd800`. It creates a new file and refuses to overwrite an existing one.

Use `--flash-boundary "Before admission"` and `--flash-boundary "First update"` for the asynchronous flash cases. Use `--participant-update Advance` and `--participant-update Reset` to exercise participant verification. `--fault actor-unexpected` removes a serialized placement and updates its checksum to test live membership and rollback. `--file-lifecycle` exercises native copy, erase and new-file creation and requires an empty second original slot in the disposable fixture.

Use `--mechanic Crystal --entrance 0x2600 --scene 22` for a stock Stone Tower crystal or `--mechanic Combat --entrance 0x9000 --scene 75` for the stock Fire Keese room. Use `--mechanic Block --entrance 0x3c00 --scene 33` or `--mechanic Lift --entrance 0x2600 --scene 22` for stock actor implementations placed by the test fixture. Supply the scenario probe for these cases. The probe stays out of packages.

## CI and performance checks

Run `python3 tests/check_ci_checkout.py` with PyYAML installed to test the workflow's checkout against loopback-only SHA-1 and SHA-256 Git servers with dummy credentials.

Run `python3 tests/check_release.py` to exercise release preparation, archive checks and publication retries with disposable Git repositories. The suite also runs the installed GitHub CLI against a loopback HTTP fixture with a dummy token to check JSON and binary transport. Run just those cases with `python3 tests/check_release.py RemoteApiTest`.

Run `--idle-seconds 16` and then the same command with `--without-save-anywhere`, each with a fresh evidence directory and with no other gameplay runs active. The observer records guest-frame intervals and update time. The harness samples process CPU time and RSS. Renderer frame time is a separate measurement.

| Dungeon | Entrance | Scene |
| --- | --- | ---: |
| Woodfall Temple | `0x3000` | 27 |
| Snowhead Temple | `0x3c00` | 33 |
| Great Bay Temple | `0x8c00` | 73 |
| Stone Tower Temple | `0x2600` | 22 |
| Inverted Stone Tower Temple | `0x2a00` | 24 |

The entrance fixtures test restoration from specific dungeon rooms. Room traversal, puzzle interactions and platform behavior need their own scenarios. See the [1.0.0 validation report](release-report.md) for completed tests and measured results.
