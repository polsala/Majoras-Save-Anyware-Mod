# Snapshot format v1

The representation has a 208-byte header and a bounded uncompressed payload. All integers use big-endian byte order, signed integers use two's complement, and coordinates use IEEE binary32 bits. Arrays store their elements in declared order. The format does not contain addresses, compiler padding, native resources or process clocks.

## Header

| Offset | Length | Field |
| ---: | ---: | --- |
| 0 | 8 | ASCII `MMSAVE` followed by CR LF |
| 8 | 2 | Format version, 1 |
| 10 | 2 | Header size, 208 |
| 12 | 4 | Target runtime version bytes, `00 01 02 02` |
| 16 | 4 | Producer stamp. 1.0.0 writes `00 00 01 01`, the same value as 0.1.1. Legacy 0.1.0 writes `00 00 01 00`. |
| 20 | 4 | IEEE CRC-32 of the entire record with these four bytes treated as zero |
| 24 | 4 | Game identifier, ASCII `MMUS` |
| 28 | 29 | Native slot byte, 8 player-name bytes, 9 lottery digits, 6 Spider House color codes and 5 Bomber code bytes |
| 57 | 1 | Save Anywhere slot index, 0–7 |
| 58 | 1 | Bit 0 protection, bit 1 deletion tombstone |
| 59 | 1 | Fidelity, 0 for deletion, 1 for stationary reconstruction, 2 for reconstruction with grounded movement |
| 60 | 8 | UTC creation timestamp in Unix seconds |
| 68 | 8 | Record ID, also used to reject stale mutation requests |
| 76 | 4 | Payload size, at most 24,576 bytes |
| 80 | 2 | Scene ID |
| 82 | 1 | Room number |
| 83 | 1 | Cycle day |
| 84 | 2 | Internal clock |
| 86 | 1 | Player transformation |
| 87 | 1 | Reserved |
| 88 | 2 | Health in sixteenth-heart units |
| 90 | 2 | Reserved |
| 92 | 33 | NUL-terminated name, zero padded |
| 125 | 81 | NUL-terminated description, zero padded |
| 206 | 1 | US N64 ROM revision, 1 |
| 207 | 1 | Compression, 0 |

A deletion tombstone has no payload. In new tombstones bytes 80–87 contain the generation superseded by deletion. Legacy tombstones use zero there. A successfully published deletion blocks recovery of older content. The original host save basename and its directory namespace the snapshot tree independently of the 29-byte identity. The runtime token identifies the reviewed schema target. The reader obtains the minimum feature requirement from the fidelity byte and mandatory section schemas. The stable mod API does not expose a gameplay-mod manifest to code mods.

## Payload

Each section starts with a 16-bit ID, 16-bit schema version and 32-bit byte length of its section body. The four common version-1 sections appear once each, in order. Fidelity 2 requires version-1 section 5. Optional IDs `0x8000`–`0xffff` may follow in ascending order with a nonzero schema revision and bounded length. Readers skip unknown optional sections. Metadata edits preserve them verbatim. Unknown mandatory sections or required versions are incompatible. The complete ordered, typed field schema is implemented in [checkpoint.c](../src/checkpoint.c) in the functions corresponding to each section.

| ID | Section | Fields |
| ---: | --- | --- |
| 1 | Time | Cycle day, event day count, clock tick, skybox clock, day/night bit, signed time modifier and base scene speed |
| 2 | Core | First cycle and quest state, player statistics, wallet, equipped items, inventory, dungeon items and flags, notebook/cycle events, overworld progress, scores, scarecrow state, horse coordinates and pictograph |
| 3 | Scene | Entrance, scene, room, spawn, respawn descriptors, permanent and cycle flags by scene, live scene flags |
| 4 | Player | Form, facing, shape/world rotation and position |
| 5 | Locomotion | Previous position, velocity, linear velocity and actor speed. Legacy records without section 6 allow Human movement. |
| 6 | Player action | One byte for verified standing, free movement or stationary turning. |
| 7 | Actors | Count, coverage flags and fixed-length records in placement-key order. Each record contains setup or transition origin, ordinal, ID, original parameters, placement position and rotation, state, detail and current position. Revision 2 requires the membership flag and allows a rebuilt placement record. Revision 1 retains the original serialized-actor contract. |
| 8 | Bottle timers | Six remaining centisecond values for hot spring water. Zero denotes an inactive timer. |
| 9 | Participating mods | At most four records with a 32-bit identity, 16-bit schema, required flag, length and up to 64 bytes of validated logical state. |
| 10 | Environment | Weather mode, room scene-time setting and the global gameplay RNG seed. |
| 11 | Player floor reference | Origin and ordinal of a supported collision actor named in section 7. |

The game verifies field bounds and cross-checks metadata before scheduling a scene load. The native reader first bounds file length, checks the header, payload count, identity and CRC, then passes the payload to the game. A validated backup can substitute for a corrupt primary. No decompression step runs. Deliberate external file editing is unsupported.

## Legacy records and migration

Stationary records from development version 0.1.0 use the same common sections. The reader validates their full legacy representation, initializes missing fields deterministically, and opens them in their current slots. There is no conversion write on load. A subsequent user-authorized write or edit creates a new generation through the normal staging and backup protocol. The 0.1.0 reader supports stationary records only. A bugfix changing the producer stamp alone does not affect section compatibility.

## Ownership of game fields

| Game fields | Source on restore |
| --- | --- |
| Player name, file number, new-file marker, lottery, Spider House and Bomber codes | Checked against the active native profile and slot. The decoder reconstructs the marker and identity fields from the validated identity and preserves the engine's active file number. |
| `Save.isOwlSave`, `Save.cutsceneIndex`, `SaveInfo.checksum` | Set up for normal gameplay. Subsequent original saving computes its own checksum. |
| `Save.unk_06` | Short input-suppression countdown. Capture defers until it reaches zero. The decoder starts it at zero. |
| `SaveInfo.unk_DF4`, `unk_E5C`, `unk_E60`, `unk_EA4`, `unk_EB4` | Omitted reserved fields with no gameplay consumers found in the pinned source. Decode initializes them to zero. Mods assigning private semantics to them require integration. |
| `SaveContext` host and file data | Current file number, flash availability and user options belong to the runtime profile. Capture does not overwrite these fields. |
| Timers, accumulators, scripted effects, held actor state | Hot spring water timers restart against the live process clock with the saved time remaining. Other active scripted timers and dependencies defer capture. |
| Entrance and render transition state | Rebuilt through the engine. Weather mode is available before environment initialization. Camera interpolation and rendering resources are recreated by the runtime. |
| Room, collision and actor lists | The engine creates live instances. The actor section binds supported state to original placements and verifies instance behavior and geometry. |

The encoder lists all serialized fields explicitly. `SaCheckpoint` uses the matching guest layouts in memory. The on-disk representation stores only the fields listed in the codec.
