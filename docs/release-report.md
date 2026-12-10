# Save Anywhere 1.0.0 validation report

The test target was Zelda64Recomp 1.2.2 with North American US revision 1 of Majora's Mask. Interactive gameplay evidence comes from Linux x86-64. Windows x86-64 coverage comes from native CI.

## Linux gameplay evidence

The main matrix exercised 56 scenarios and verified 147 restorations through the first simulated update. This evidence predates the final production guest interface. The gameplay-tested Linux archive and the final local 1.0.0 build have byte-identical MIPS code, symbol payload and Linux sidecar. A separate smoke test of the final 1.0.0 Linux ZIP verified ordinary capture in South Clock Town, two repeated restores, a cold restart, continued movement and a new checkpoint.

- The matrix exercised Human, Deku, Goron and Zora Link, including grounded movement and analog turning. It covered same-scene, cross-scene and supported cross-room restoration in Woodfall, Snowhead, Great Bay, Stone Tower and Inverted Stone Tower, including traversal through stock shutters and a stock exit.
- Actor cases covered settled chests and doors, small keys and collectibles before and after pickup, floor, eye and crystal switches, a settled push block, a lift and a temporarily cleared Fire Keese room. Some scenarios placed stock actor implementations through a test probe. Separate cases verified collision support on Stone Tower switches and a settled chest's reference to Link.
- Checkpoint-only operations preserved the before and after hashes of both disposable original flash files. Separate tests exercised native autosaving, Owl Statue saves and the time songs. Owl and Song of Time saves reopened with the mod removed. Stock file copy, erase and recreation tests verified slot isolation and checked that a copied file could not load the source slot's checkpoint.
- Repeated and cold loads preserved the first-update checks. Twelve collision-triggered faults exercised verified rollback. Actor set mismatches and invalid participant progression also triggered rejection and rollback. A dual-failure case exercised recovery, including retry and return to title. A damaged primary exercised backup review, confirmation and successful recovery.
- Save manager tests covered keyboard, mouse and virtual controller input, confirmation, protection, deletion, sorting and multiple window sizes. Legacy stationary and grounded checkpoint records loaded in place.

## Final implementation and package checks

- The final implementation passed the storage, checkpoint codec and bridge tests, 10,000 native storage write/read pairs, AddressSanitizer and UndefinedBehaviorSanitizer checks for storage and the game codec, and static analysis of the native code. CI checks the triggering Git revision before using it as build provenance. The checkout regression covers both Git object formats.
- Guest checks verified sizes, offsets, signatures, scene bounds and reduced symbol maps against the pinned developer references. A reference build produced identical `mod_binary.bin` and `mod_syms.bin`. The production include audit resolved 19 project and vendored headers and rejected an unexpected reference header.
- Package tests verified the archive allowlists, integrity, licenses and SHA-256 checksums, and matched the source archive and metadata to every binary ZIP. Building from an extracted source archive with the same toolchain reproduced the executable outputs. ZIP member contents also matched, apart from the checkout's Git identity in build metadata. The Linux bridge test loaded the packaged sidecar.
- Under the same local toolchain, the documentation and licensing cleanup preserved both MIPS payloads, the production NRM and both native sidecars byte for byte. The source archive and ZIP checksums changed with their contents.
- The 1.0.0 GitHub Actions workflow passed on Linux and native Windows. On Windows, it ran the storage and bridge suites against native builds and loaded the exact DLL extracted from the Windows ZIP. It verified the package and component hashes, source identity, exports and runtime bridge operation. Those results apply to the artifacts produced by that run. The job and artifact provenance are recorded in [GitHub Actions](https://github.com/polsala/Majoras-Save-Anyware-Mod/actions) and `BUILD-INFO.json`.

Interactive Windows gameplay and physical Steam Deck gameplay remain untested. See the [validation guide](testing.md) for reproduction and the [distribution guide](distribution.md) for package verification.

## Performance measurements

The Linux gameplay archive was measured on one machine using the same runtime, save fixture, scene, window size, software Vulkan renderer, native observer and 30 Hz renderer setting. Each paired idle configuration supplied three 16-second windows.

| Idle measurement | Disabled | Enabled |
| --- | ---: | ---: |
| Median CPU usage (cores) | 1.672 | 1.680 |
| Guest frames sampled | 959 | 960 |
| Guest frame interval, median / p95 / p99 (ms) | 49.998 / 50.162 / 50.329 | 49.998 / 50.154 / 50.773 |
| Guest update, median / p95 / p99 (ms) | 0.285 / 0.414 / 0.614 | 0.285 / 0.377 / 0.633 |
| Peak RSS (KiB) | 843,672 | 843,952 |

Separate Mesa presentation measurements used a hidden overlay with per-frame logging. The median was 33.334 ms. The p95 and p99 were 33.336 and 33.343 ms for the comparison build, 61.525 and 103.842 ms with the gameplay archive enabled, and 33.336 and 89.954 ms with Save Anywhere disabled. One disabled window reached a p95 of 64.442 ms. Extra CPU time in slow windows was concentrated in graphics and llvmpipe threads, with no increase in the CPU package thermal-throttle counter. The variable software-renderer results leave the mod's contribution to the presentation spikes and hardware-rendered frame timing uncertain.

| Operation | Count | Median / p95 / p99 |
| --- | ---: | ---: |
| Gameplay capture | 121 | 69 / 88 / 116 µs |
| Actor capture | 121 | 12 / 20 / 24 µs |
| Checkpoint encoding | 121 | 114 / 137 / 575 µs |
| Checkpoint validation | 121 | 25 / 36 / 61 µs |
| In-game storage completion, including worker and polling latency | 121 | 66 / 150 / 194 ms |
| Main matrix restore through verification | 147 | 199 / 299 / 431 ms |
| Consecutive Stone Tower room 2 restores | 150 | 133 / 283 / 375 ms |
| Native storage write/read pair | 10,000 | 0.193 / 0.222 / 0.272 ms |

The 12 collision-triggered rollbacks took a median of 483 ms, ranging from 405 to 602 ms. The extended Stone Tower run added 16 KiB RSS from the first to the 150th restore, reaching 888,880 KiB. It also passed cold restart and continued gameplay with both disposable original-save hashes unchanged.
