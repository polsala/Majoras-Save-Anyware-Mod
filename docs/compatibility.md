# Compatibility and restoration scope

Save Anywhere targets Zelda64Recomp 1.2.2 with Majora's Mask North American US revision 1. Its guest interface matches the game's 32-bit big-endian layout, and the matching sidecar uses the x86-64 native ABI.

## Native save behavior and recovery

Zelda64Recomp 1.2.2 opens most outdoor native autosaves at South Clock Town. This includes Woodfall. Choose the same original game file, then use Quick Load in supported gameplay to resume the mod checkpoint's position and time. Native Owl Statue saves and Song of Time follow the runtime's usual rules. A native autosave may later save the gameplay timeline that you resumed. [Zelda64Recomp autosave spawn rules](https://github.com/Zelda64Recomp/Zelda64Recomp/blob/v1.2.2/patches/autosaving.c#L527-L550)

Before a restore, Save Anywhere captures the whole 128 KiB flash image from the runtime with guest writes blocked. The sidecar checks that the committed native file matches that image and that the selected slot has a valid native record. Failure to confirm either cancels the load before the scene transition. The runtime exposes no host flush call for the active file. A queued write of identical bytes can finish later and leaves the captured image unchanged. Use a single runtime instance for a profile. [Pinned runtime save worker](https://github.com/N64Recomp/N64ModernRuntime/blob/df7e820d8c55e4fcb4616c210cbb2c01b25cd48c/librecomp/src/pi.cpp#L116-L220)

Recovery generations are kept under `saves/save-anywhere-native-recovery/<native filename>/`. The two native slots share the same flash file. Each `.saflash` file records the selected slot, file identity, session, operation, checkpoint generation and checksum of the complete record. To inspect the files, run `python3 scripts/inspect_recovery.py <saves directory>` from the source distribution. The tool reads files and reports their recorded identity and integrity.

For native recovery, close all instances of Zelda64Recomp first. Keep copies of the live `.bin`, its `.bak` and the selected recovery generation. Verify the recovery checksum and test its 128 KiB flash payload in an isolated runtime profile. The payload begins after the first 208 bytes. Reopen the selected original slot in that profile and verify the recovered progress. Keep current data for the other slot and any newer progress when deciding whether to recover the original. Replacement of live native data requires a separately verified offline procedure and explicit approval.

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
