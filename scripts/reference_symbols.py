# SPDX-FileCopyrightText: 2026 PSala
# SPDX-License-Identifier: GPL-3.0-only

"""Regenerate the US rev 1 ABI address lists for the linked production mod."""
import argparse
from pathlib import Path
import re
import subprocess
import tomllib


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("elf", type=Path)
    parser.add_argument("reference", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    symbols = subprocess.check_output(["readelf", "-sW", args.elf], text=True)
    sections = subprocess.check_output(["readelf", "-SW", args.elf], text=True)
    needed = {fields[7] for line in symbols.splitlines() if len(fields := line.split()) == 8 and fields[6] == "UND"}
    needed.update(re.findall(r"\.recomp_hook(?:_return)?\.(\w+)\s+PROGBITS", sections))
    resolved = set()
    for suffix, key in (("syms", "functions"), ("datasyms", "symbols")):
        filename = f"mm.us.rev1.{suffix}.toml"
        reference = tomllib.loads((args.reference / filename).read_text())
        data_sections = tomllib.loads((args.reference / "mm.us.rev1.datasyms.toml").read_text())["section"]
        data_roms = {section.get("rom") for section in data_sections
                     if any(item["name"] in needed for item in section["symbols"])}
        output = [
            "# Majora's Mask US rev 1 ABI addresses used by Save Anywhere.",
            "# See docs/legal.md for provenance.", "",
        ]
        for section in reference["section"]:
            entries = sorted(
                (item for item in section.get(key, []) if item["name"] in needed), key=lambda item: item["name"]
            )
            if not entries and not (key == "functions" and section["rom"] in data_roms):
                continue
            output.extend(("[[section]]", f'name = "{section["name"]}"'))
            for field in ("rom", "vram", "size"):
                if field in section:
                    output.append(f"{field} = 0x{section[field]:X}")
            if "relocs" in section:
                # The tool uses presence as a flag and does not read the upstream records.
                output.append("relocs = []")
            output.append(f"{key} = [")
            for item in entries:
                resolved.add(item["name"])
                fields = [f'name = "{item["name"]}"', f'vram = 0x{item["vram"]:X}']
                if key == "functions":
                    fields.append(f'size = 0x{item["size"]:X}')
                output.append("    { " + ", ".join(fields) + " },")
            output.extend(("]", ""))
        (args.output / filename).write_text("\n".join(output))
    if needed != resolved:
        raise SystemExit(f"Reference does not resolve {sorted(needed - resolved)}")


if __name__ == "__main__":
    main()
