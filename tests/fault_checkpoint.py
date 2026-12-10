# SPDX-FileCopyrightText: 2026 PSala
# SPDX-License-Identifier: GPL-3.0-only

"""Create a disposable v1 checkpoint with valid CRC and an in-bounds point far above the scene."""
import argparse
import pathlib
import struct
import zlib

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("source", type=pathlib.Path)
parser.add_argument("output", type=pathlib.Path)
args = parser.parse_args()

record = bytearray(args.source.read_bytes())
crc = struct.unpack_from(">I", record, 20)[0]
struct.pack_into(">I", record, 20, 0)
if record[:8] != b"MMSAVE\r\n" or zlib.crc32(record) != crc:
    raise SystemExit("source is not a valid test checkpoint")
version, header = struct.unpack_from(">HH", record, 8)
if version != 1 or header != 208 or record[59] != 1:
    raise SystemExit("expected a stationary v1 checkpoint")
position = header
for expected in range(1, 5):
    section, schema, size = struct.unpack_from(">HHI", record, position)
    if section != expected or schema != 1 or position + 8 + size > len(record):
        raise SystemExit("unexpected section schema")
    position += 8 + size
struct.pack_into(">fff", record, position - 12, 30000.0, 30000.0, 30000.0)
struct.pack_into(">I", record, 20, zlib.crc32(record))
with args.output.open("xb") as stream:
    stream.write(record)
