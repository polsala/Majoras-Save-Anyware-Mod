#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 PSala
# SPDX-License-Identifier: GPL-3.0-only

"""Read checkpoint and native recovery headers without changing any files."""

import argparse
from hashlib import sha256
import json
from pathlib import Path
import struct
from zlib import crc32


HEADER = 208
FLASH_SIZE = 0x20000


def number(data, offset, fmt):
    return struct.unpack_from(">" + fmt, data, offset)[0]


def inspect(path):
    recovery = path.suffix == ".saflash"
    limit = HEADER + (FLASH_SIZE if recovery else 24576)
    with path.open("rb") as stream:
        data = bytearray(stream.read(limit + 1))
    result = {"file": str(path), "kind": "native recovery" if recovery else "checkpoint"}
    if not HEADER <= len(data) <= limit or (recovery and len(data) != limit):
        return {**result, "integrity": "wrong size"}
    magic = b"SANATIVE" if recovery else b"MMSAVE\r\n"
    if data[:8] != magic or number(data, 10, "H") != HEADER:
        return {**result, "integrity": "unrecognized header"}
    checksum = number(data, 20, "I")
    data[20:24] = bytes(4)
    if crc32(data) != checksum:
        return {**result, "integrity": "checksum mismatch"}
    if number(data, 8, "H") != 1:
        return {**result, "integrity": "unsupported version"}
    identity = 24 if recovery else 28
    result.update(integrity="checksum verified", original_slot=data[identity] + 1,
                  profile_key=sha256(data[identity:identity + 29]).hexdigest()[:16])
    if recovery:
        result.update(operation=number(data, 56, "I"), session=number(data, 60, "I"),
                      checkpoint_generation=f"{number(data, 64, 'Q'):016x}",
                      generation=f"{number(data, 72, 'Q'):016x}", time_utc=number(data, 80, "Q"))
    else:
        if number(data, 76, "I") != len(data) - HEADER:
            return {**result, "integrity": "payload size mismatch"}
        result.update(slot=data[57], generation=f"{number(data, 68, 'Q'):016x}",
                      time_utc=number(data, 60, "Q"), deleted=bool(data[58] & 2))
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("saves", type=Path, help="Zelda64Recomp saves directory")
    args = parser.parse_args()
    if not args.saves.is_dir():
        parser.error("Expected an existing Zelda64Recomp saves directory")
    for folder, patterns in (("save-anywhere", ("*.mmsave", "*.mmsave.bak")),
                             ("save-anywhere-native-recovery", ("*.saflash",))):
        for pattern in patterns:
            for path in sorted((args.saves / folder).rglob(pattern)):
                try:
                    print(json.dumps(inspect(path)))
                except OSError as err:
                    print(json.dumps({"file": str(path), "integrity": err.strerror}))


if __name__ == "__main__":
    main()
