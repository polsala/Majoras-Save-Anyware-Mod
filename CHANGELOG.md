# Changelog

## 1.0.0 — Initial release

- Independent persistent checkpoints with Quick Save, Quick Load, four manual slots and optional rotating automatic checkpoints.
- In-game save management with names, descriptions, sorting, protection, deletion and backup recovery.
- Restore grounded Human, Deku, Goron and Zora Link after a restart or across supported scenes and rooms. Checkpoints include the gameplay clock, inventory, equipment, quest and dungeon progress, and supported actor state.
- Keep checkpoints separate from original saves. Verify the destination before resuming gameplay and attempt a verified rollback on restore failure.
- Linux and Windows x86-64 packages for Zelda64Recomp 1.2.2 and Majora's Mask North American US revision 1. Save Anywhere is open source under GPL-3.0-only, with matching source in each ZIP.
- Capture requires a supported gameplay state. Camera and animation restart, and unsupported actors rebuild. See [restoration scope](docs/compatibility.md#restoration-scope).
