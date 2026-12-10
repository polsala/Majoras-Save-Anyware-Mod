# SPDX-FileCopyrightText: 2026 PSala
# SPDX-License-Identifier: GPL-3.0-only

"""Extract the pinned item tables for host tests and scene alias mapping without referencing extracted game assets."""
import pathlib
import re
import sys

source = pathlib.Path(sys.argv[1]).read_text()
print('#include "global.h"')
for name in ("gEquipMasks", "gEquipShifts", "gItemSlots", "gUpgradeMasks", "gUpgradeShifts", "gUpgradeCapacities"):
    match = re.search(rf"^(?:u8|u16|u32) {name}\[.*?^\}};", source, flags=re.MULTILINE | re.DOTALL)
    if match is None:
        raise ValueError(f"missing pinned game table {name}")
    print(match[0])

scene_source = pathlib.Path(sys.argv[2]).read_text()
original_scene = re.search(r"^s16 Play_GetOriginalSceneId\(s16 sceneId\) \{.*?^\}", scene_source,
                           flags=re.MULTILINE | re.DOTALL)
if original_scene is None:
    raise ValueError("missing pinned game scene alias function")
print(original_scene[0])
