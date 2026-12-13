# SPDX-FileCopyrightText: 2026 PSala
# SPDX-License-Identifier: GPL-3.0-only

"""Read Zelda64Recomp 1.2.2 FlashROM without using the checkpoint codec."""

import struct


def native_progress(data):
    # Save, SaveInfo, SavePlayerData and Inventory in the pinned mm-decomp
    # include/z64save.h. Offsets below are relative to the big-endian Save.
    capacity, health, magic_level, magic, rupees = struct.unpack_from(">hhbbh", data, 0x34)
    magic_acquired, double_magic = data[0x40:0x42]
    inventory = 0x24 + 0x4C
    scene_flags = {}
    for scene, flags in enumerate(struct.iter_unpack(">7I", data[0xF8:0xE18])):
        if any(flags):
            scene_flags[str(scene)] = dict(zip(
                ("chest", "switch0", "switch1", "cleared_room", "collectible", "visited_floors", "rooms"), flags))
    return {
        "max_health": capacity, "health": health, "magic_level": magic_level, "magic": magic,
        "magic_acquired": magic_acquired, "double_magic_acquired": double_magic,
        "magic_capacity": (96 if double_magic else 48) if magic_acquired else 0,
        "rupees": rupees, "owl_flags": struct.unpack_from(">H", data, 0x46)[0],
        "button_items": list(data[0x4C:0x5C]), "c_button_slots": list(data[0x5C:0x6C]),
        "equipment": struct.unpack_from(">H", data, 0x6C)[0],
        "inventory": list(data[inventory:inventory + 24]),
        "masks": list(data[inventory + 24:inventory + 48]),
        "ammo": list(struct.unpack_from(">24b", data, inventory + 0x30)),
        "upgrades": struct.unpack_from(">I", data, inventory + 0x48)[0],
        "quest_items": struct.unpack_from(">I", data, inventory + 0x4C)[0],
        "dungeon_items": list(data[inventory + 0x50:inventory + 0x5A]),
        "dungeon_keys": list(struct.unpack_from(">9b", data, inventory + 0x5A)),
        "permanent_scene_flags": scene_flags,
        "week_event_flags": {str(index): flags for index, flags in enumerate(data[0xEF8:0xF5C]) if flags},
    }


def native_identity(data):
    # The name and per-file codes identify the original even across cycles.
    return (data[0x2C:0x34] + data[0xFEC:0x1000]).hex()


def native_records(path):
    flash = path.read_bytes()
    assert len(flash) == 0x20000
    records = []
    # gFlashSaveStartPages / gFlashSaveSizes and the pinned runtime's autosaving.c.
    for group, offsets, size in (("cycle", (0, 0x2000, 0x4000, 0x6000), 0x100C),
                                 ("owl", (0x8000, 0xC000, 0x10000, 0x14000), 0x3CA0)):
        for index, offset in enumerate(offsets):
            data = flash[offset:offset + size]
            if data[0x24:0x2A] != b"ZELDA3":
                continue
            checksum = struct.unpack_from(">H", data, 0x100A)[0]
            assert (sum(data) - sum(data[0x100A:0x100C])) & 0xFFFF == checksum, hex(offset)
            records.append({"group": group, "offset": offset, "slot": index // 2, "copy": index % 2,
                            "type": data[0x23], "form": data[0x20], "checksum": checksum,
                            "entrance": struct.unpack_from(">I", data)[0],
                            "clock": struct.unpack_from(">H", data, 0x0C)[0],
                            "day": struct.unpack_from(">I", data, 0x18)[0],
                            "identity": native_identity(data), "progress": native_progress(data)})
    return records
