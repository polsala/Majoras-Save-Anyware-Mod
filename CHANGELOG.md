# Changelog

## Unreleased

- Clear operation notifications on completion and scene changes. Successful Quick Saves and Quick Loads respect the notification setting. Errors and timeouts remain visible briefly.
- Document upgrading from 1.0.0 and cover stored preferences, both checkpoint generations, and the fresh Quick Load defaults using the distributed package.
- Verify native health, magic, rupees, inventory and progression flags after autosaving, using an Owl Statue or playing the Song of Time, with stock runtime comparisons.

## 1.0.1 — 2026-12-12

- Quick Load defaults to a single press. Optional confirmation identifies the Quick Save in a dedicated dialog.
- Recognize one shortcut per deliberate D-pad press and reject ambiguous directions. Report pending, completed and failed checkpoint operations. A Quick Load can wait briefly for a temporary interaction to finish.
- During the native-save integrity investigation, removed whole-structure replacement from checkpoint restoration. Restore preserves native identity and metadata, verifies live gameplay over multiple updates and blocks native writes while that state is unresolved.
- Reproduced the reported Woodfall-to-South Clock Town spawn in unmodified Zelda64Recomp 1.2.2 with a checksum-valid native autosave. The runtime keeps its original spawn rules.
- Require a verified, durable native FlashROM recovery copy before restoration. Recovery generations are stored separately from checkpoints and never applied automatically.

## 1.0.0 — Initial release

- Independent persistent checkpoints with Quick Save, Quick Load, four manual slots and optional rotating automatic checkpoints.
- In-game save management with names, descriptions, sorting, protection, deletion and backup recovery.
- Restore grounded Human, Deku, Goron and Zora Link after a restart or across supported scenes and rooms. Checkpoints include the gameplay clock, inventory, equipment, quest and dungeon progress, and supported actor state.
- Keep checkpoints separate from original saves. Verify the destination before resuming gameplay and attempt a verified rollback on restore failure.
- Linux and Windows x86-64 packages for Zelda64Recomp 1.2.2 and Majora's Mask North American US revision 1. Save Anywhere is open source under GPL-3.0-only, with matching source in each ZIP.
- Capture requires a supported gameplay state. Camera and animation restart, and unsupported actors rebuild. See [restoration scope](docs/compatibility.md#restoration-scope).
