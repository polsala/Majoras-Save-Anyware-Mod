# Actor restoration

The checkpoint's scene and room qualify every actor record. Setup records use the original room-list index, actor ID, parameters and transform captured before initialization. Door records use the transition-list index and placement. Two actors of the same type can have different keys even when they share coordinates. A player standing on supported dynamic geometry references a setup record by its index rather than a collision slot.

The restore applies permanent, cycle and temporary flags before dependent initialization. It lets the engine spawn actors and load their objects, then reconciles the recorded instances before the controlled update. Before and after the update, Save Anywhere checks the records against live actors and scans the live placements for unexpected instances, duplicates and collected items that reappeared. An explicitly rebuilt placement preserves its logical identity while the engine supplies its behavior.

| State recorded | Restore boundary |
| --- | --- |
| Ordinary fixed chests | Stable closed and open phases, treasure flag, placement and solid collision. Special spawn, trapped and fairy behavior have narrower eligibility. |
| Knob doors and shutters | Stable door action and lock state. Room and switch flags drive stock initialization. In-progress doorway transitions are omitted. |
| Fixed pickups | Flagged rupees and small keys. An already collected pickup must be absent. |
| Floor switches | Supported settled floor and large floor switches, collision and reset-switch release time. |
| Eye and crystal switches | Settled, unfrozen projectile switches, crystal hit lockout and attack or overlap collider registration. |
| Push blocks | Resting blocks on static ground, including updated position and push cooldown. Stacking and a block in flight are outside this serializer. |
| Stone Tower square elevators | Verified waiting and travel phases, timer, direction, position and collision. Riding a moving elevator is outside player capture support. |
| Cleared rooms | Stock permanent-clear spawn rules apply. To reconstruct a temporary clear with a recorded absent group, the same spawn check skips fixed, ordinary Deku Babas and visible Keese with verified placement parameters. A surviving progression-relevant enemy rejects the absence contract. |

NPC schedules and other unsupported gameplay actors run their normal initialization. The manager exposes omitted puzzle, combat, NPC and other actor categories. An omitted actor can still change gameplay after the controlled frame. The type-specific serializers and live checks are in `src/actors.c` in the matching source archive.
