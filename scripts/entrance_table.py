# SPDX-FileCopyrightText: 2026 PSala
# SPDX-License-Identifier: GPL-3.0-only

"""Regenerate the numeric validator bounds from the pinned reference inputs."""
import pathlib
import re
import sys
import xml.etree.ElementTree as ET

source = pathlib.Path(sys.argv[1]).read_text()
tables = {
    name: re.findall(r"\bs\w+Entrance\w*\b", entries)
    for name, entries in re.findall(
        r"static EntranceTableEntry\* (\w+)\[\] = \{(.*?)\};", source, re.S
    )
}
layers = {
    name: entries.count("{")
    for name, entries in re.findall(
        r"(?:static )?EntranceTableEntry (\w+)\[\] = \{(.*?)\};", source, re.S
    )
}
scene_table = source.split("static SceneEntranceTableEntry sSceneEntranceTable[] = {", 1)[1]
scene_table = scene_table.split("};", 1)[0]
rows = re.findall(r"/\* 0x([\dA-Fa-f]+) \*/\s*SCENE_ENTRANCE(?:_NONE)?\((\w*)", scene_table)
assert len(rows) == 110
print("""// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

/* Numeric US rev 1 validation bounds. Regenerate with scripts/entrance_table.py. */
#ifndef SA_SCENE_BOUNDS_H
#define SA_SCENE_BOUNDS_H

static const u8 entrance_layers[][32] = {""")
for index, (scene, table) in enumerate(rows):
    assert int(scene, 16) == index
    counts = [layers[name] for name in tables.get(table, [])]
    assert len(counts) <= 32 and all(0 < n <= 16 for n in counts)
    values = ", ".join(map(str, counts)) or "0"
    print(f"    {{ {values} }},")
print("};")

# Room extraction descriptors enumerate the stable ROM's room indices for each scene.
scene_source = pathlib.Path(sys.argv[2])
xml_root = pathlib.Path(sys.argv[3])
print("static const u8 scene_room_counts[SCENE_MAX] = {")
for scene, name in re.findall(r"^/\* (0x[\dA-Fa-f]+) \*/ DEFINE_SCENE\((\w+),", scene_source.read_text(), re.M):
    descriptor = ET.parse(xml_root / name / f"{name}.xml")
    indices = sorted(int(room.attrib["Name"].rsplit("_room_", 1)[1]) for room in descriptor.findall(".//Room"))
    if not indices or indices != list(range(len(indices))) or len(indices) > 64:
        raise ValueError(f"noncontiguous room ids in {name}")
    print(f"    [{scene}] = {len(indices)},")
print("};")
print("\n#endif")
