# Architecture

Save Anywhere owns the game-side transaction on the graph thread. `checkpoint.c` owns the explicit big-endian codec, semantic checks and capture policy. `restore.c` owns the scene handoff and bounded recovery. `main.c` runs the manager and disk protocol. The sidecar receives a bounded copy of guest bytes and never accesses the game from a worker thread.

## Restore lifecycle

| Phase | Entry and owned state | Exit and deadline |
| --- | --- | --- |
| Idle | No gameplay mutation. A matching read must pass structural and semantic validation. The current gameplay frame must pass the same snapshot and collision checks. Encode recovery and record its digest before requesting a transition. | Ineligible targets or current frames leave gameplay running. Reads can be abandoned before the transition. |
| Back up original | Close FlashROM write admission, read the runtime's complete flash image under its save-buffer lock and send the copied bytes to the sidecar. | Require a byte match with the committed native file and a durable, reread recovery generation. Failure or cancellation before handoff resumes the current gameplay. |
| Await destroy | The coordinator owns the outgoing `PlayState` pointer, target entrance, snapshot ID, operation ID and session generation. Call the verified `TRANS_MODE_INSTANT` branch of `Play_UpdateTransition` after `Play_Update`. | The matching `Play_Destroy` advances the session. A synchronous transition refusal restores the original transition variables, or quarantines a failed rollback. |
| Await init | Only the matched handoff may consume the recovery or target image. | Require the expected entrance, original identity and profile within three seconds at the next callback. |
| Initialize world | Install save fields before `Play_Init`, check room bounds before DMA, and seed temporary flags at the player-spawn boundary of `Actor_InitContext`. Reassert the clock after scene time commands. | Require a valid scene, room and player at completion. An explicit hook catches early returns. |
| Verify | Reconcile supported actors and logical support references as room objects become available. Verify collision, participant state and canonical gameplay fields at entry to `Play_Main`. | Run controlled, input-free updates before resuming normal gameplay. |
| Stabilize | Validate actor simulation, clock, collision, room, health, transitions and the original-save guard across three updates. | Report success and release gameplay only if the checks pass. |
| Rollback | Reuse the same phases with the verified recovery image. Gameplay stays suspended. | One attempt. A mismatch or unexpected handoff enters recovery required. |
| Recovery required | A dedicated screen displays the failed stage. Normal gameplay and original flash writes stay guarded. | Retry the previous image once or return to the title screen when the state can dispatch safely. |

A synchronous stall within upstream `Play_Init`, including its room DMA wait loop, prevents all game-thread callbacks. A callback deadline can detect a late return and cannot interrupt that loop. The preflight checks keep unvalidated room and entrance indices out of the loader.

### Runtime boundaries

The pinned runtime emits its play-init callback before scene selection and its after-init callback on the successful path after player, room and camera setup. Room DMA publishes the room segment before room commands and transition actors run. Asynchronous object and setup-actor initialization can continue after init returns. The update callbacks bracket `Play_Update`. Camera post-processing and stock autosaving follow the after-update callback. Stock autosave callbacks provide start and finish notifications. The restore guard uses the stock eligibility check and the flash worker boundary to enforce write admission. [Play callbacks](https://github.com/Zelda64Recomp/Zelda64Recomp/blob/v1.2.2/patches/play_patches.c) · [Autosave](https://github.com/Zelda64Recomp/Zelda64Recomp/blob/v1.2.2/patches/autosaving.c)

The engine's normal state destruction and initialization rebuild the room and actor allocations. Spawn order and the runtime spawn counter can vary with room entry and scheduling. The mod identifies supported actors by placement and uses scene and cycle flags for durable state. The runtime's actor extensions and mod-owned maps and slot maps use process-local handles. Participating mods can supply their own logical state through the [participant API](../include/sa_participant.h). [Actor coverage](actors.md)

A complete execution snapshot would need restartable guest threads, message queues, DMA, audio, graphics, native allocations and mod-owned state. Zelda64Recomp 1.2.2 exposes scene and update hooks for reconstruction. Its disabled quicksave experiment coordinates in-process guest threads and copies RDRAM, while the host maintains separate thread, audio and graphics resources. [Runtime quicksave experiment](https://github.com/Zelda64Recomp/Zelda64Recomp/blob/v1.2.2/src/game/quicksaving.cpp)

### Original saves and input

A checkpoint uses a sibling directory. The host's 128 KiB flash backing file holds normal and owl saves. Capture refuses pending SRAM status or scripted state. The instant transition dispatcher advances the scene handoff. The pinned runtime allows one guest thread to execute at a time and transfers execution through a semaphore. Save Anywhere records write admission before the stock flash thread starts and keeps the accepted ticket through `SysFlashrom_AwaitResult`. An accepted request prevents destructive restoration. The host save thread writes copies from the runtime-owned flash buffer.

During restoration, the stock worker skips refused writes and returns failure to its caller. The coordinator latches refusal throughout verification, joins unresolved refused work before discarding its scene, and keeps protection through rollback and recovery. Stock saving resumes after verification or the stock title dispatch. Mods that bypass the stock flash worker can access the save file independently. See the [pinned guest thread scheduler](https://github.com/N64Recomp/N64ModernRuntime/blob/df7e820d8c55e4fcb4616c210cbb2c01b25cd48c/ultramodern/src/threads.cpp).

The codec owns the persistent gameplay fields it serializes. File identity, the live save type, checksum and unknown native fields stay with the original context. Stock saving uses `isOwlSave` to choose its SRAM path and assigns the native record type and checksum at serialization. The scene handoff sets `nextCutsceneIndex` to zero, which tells the pinned initializer to load an ordinary scene layer without its native-load entrance rewrites. The saved respawn data replaces the temporary spawn record once the player is initialized.

The manager uses RecompUI input capture and a simulation hold. Update-time camera status, frame advance, controller input and the environment pause value are restored around their respective engine calls. Rendering, host work and an already pending native write can continue. The runtime samples mapped controller state before `Play_Main`. At that callback, the mod reserves the first modifier for one sample, forwards a solitary press, and consumes one D-pad direction when both modifiers are held. Chord buttons stay masked until release.

## Native operations and concurrency

A submission includes command, path length, operation, session and the reviewed slot generation. Workers own copied data and a filesystem path. A single native lane serializes submissions and polling. Linux joins an outstanding worker when destroying the sidecar's future. The Windows worker holds its own DLL reference through `FreeLibraryAndExitThread`. A timeout abandons delivery for the old game operation, and its disk transaction can still finish. A read result is applicable only to its matching operation, session, profile and identity. Disk mutations check the generation again under the profile lock.

## Persistence and security

Each slot has a primary and a previous generation in one locked directory. Staging writes flush and read back the bytes before publish. Linux uses descriptor-relative operations, regular single-link file checks and `fsync` on parent directories. Windows holds directory handles without delete sharing, rejects reparse points and publishes via a write-through rename. Native tests exercise process interruption at each commit boundary. This test simulates process exit while the filesystem remains available.

A delete first publishes a backup tombstone that names the generation it supersedes. A subsequent read honors that tombstone even if the primary update was interrupted. The primary tombstone is then flushed and replicated. A new generation can supersede an earlier tombstone. The format is bounded to one primary, one backup and two replaceable stages per slot. The status distinguishes a confirmed mutation, a precommit failure and an uncertain publish. Reading a previous generation is indicated in the manager.

The profile directory and native slot scope the original-file identity. Files are created with owner-only permissions on POSIX. The sidecar refuses symbolic components in the profile path and limits every read before allocation. The Windows path checks address reparse points in filesystem directories. Other code running as the same user or a mod loaded in the same process can access or alter that user's data and can bypass this isolation. No network service or upload runs in the mod.
