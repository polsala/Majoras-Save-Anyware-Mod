# Compatibility and restoration scope

Save Anywhere 1.0.0 targets Zelda64Recomp 1.2.2 with Majora's Mask North American US revision 1. Its guest interface matches the game's 32-bit big-endian layout, and the matching sidecar uses the x86-64 native ABI.

## Platforms

| Platform | Requirements and coverage |
| --- | --- |
| Linux x86-64 | Primary gameplay-tested platform. Install the NRM and matching `.so` together in Recompiled's `mods` directory. The Linux package requires glibc 2.34 and libstdc++ with `GLIBCXX_3.4.29` or later. |
| Windows x86-64 | Install the NRM and matching `.dll` together. GitHub Actions compiles the DLL with MSVC on a native runner, runs storage and bridge tests, and loads the packaged cross-built DLL to check its exports and native ABI. Interactive Windows gameplay remains untested. |
| Steam Deck | Use the Linux package with a compatible x86-64 runtime and system libraries. Physical Steam Deck gameplay remains untested. |
| Other platforms and runtimes | macOS, ARM64 and other runtime versions are outside the validated target. |

See the [installation steps](../README.md#installation) and [upstream runtime instructions](https://github.com/Zelda64Recomp/Zelda64Recomp/blob/v1.2.2/README.md).

## Restoration scope

Checkpoints support ordinary grounded standing, stationary turning and free movement for Human, Deku, Goron and Zora Link. Stable floors can include supported resting collision actors. The [actor coverage table](actors.md) lists which placements and behaviors restore and which rebuild from the game.

Rolls, jumps, falls, combat, swimming, diving, climbing, grappling, mounts, held objects, active cutscenes, boss setups and most timed minigames require a stable boundary before saving. Fierce Deity is outside the verified contract. A deferred save waits for a supported frame for up to ten seconds. Loading also requires a usable current frame so the mod can capture a rollback checkpoint.

The game restarts character animations and reconstructs the camera and unsupported actor behavior, including NPC schedules. Checkpoints preserve the game clock, weather mode, global gameplay RNG and remaining hot spring water time when those sections are present. Other timers, actor-owned RNG, particles and camera interpolation can differ after load.

If both restore and rollback fail, the recovery screen can retry the previous location once or return to the title screen when the game can dispatch a safe transition. If those actions are unavailable, close Recompiled and reopen the original file.

## Other mods

The built-in D-pad mod was enabled in Linux gameplay testing. Mods that change room layouts, actor behavior, camera, timing, player actions, inventory or persistent state can affect capture and restoration. Test combinations on a disposable profile. The stable runtime API provides no complete inventory of active mods and their state.

Mods can use the versioned participant API in `include/sa_participant.h`. Register during `recomp_on_init` after dependencies register, and capture bounded logical state. Save Anywhere checks required participants before the scene transition, restores them in dependency order, and verifies them before and after the first simulated update. Use `sa_register_participant_phased` to validate legitimate progression during that update. Verification callbacks are read-only and the same phases apply to rollback. Randomizer or other private mod state requires integration and joint testing.

The runtime profile and original slot scope the checkpoint identity. An external file placed at the same path with an identical slot, player name and game-generated identity codes presents the same identity.
