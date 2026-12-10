# Save Anywhere

Save Anywhere is a free, open-source community mod for Majora's Mask: Recompiled. Create a checkpoint when real life needs your attention and pick up later without having to reach an Owl Statue. Speedrunners can also use checkpoints to practise specific sections of the game.

**[Download Save Anywhere from GitHub Releases](https://github.com/polsala/Majoras-Save-Anyware-Mod/releases/latest)**

## Features

- Quick Save, Quick Load, four manual slots and up to three optional rotating automatic checkpoints. The save manager lets you name, describe, sort, protect and delete checkpoints.
- Resume after closing Recompiled. Load in the same scene, across scenes or across supported rooms.
- Restore Human, Deku, Goron and Zora Link during ordinary grounded play, including position, the game clock, inventory, equipment, quest and dungeon progress, and supported actors.
- Keep checkpoints separate from the original save. Recover from a previous checkpoint generation when the primary is damaged. The mod verifies each restore before returning control and attempts to roll back to the previous location if verification fails.

## Supported platforms

Save Anywhere targets Zelda64Recomp **1.2.2** and the **North American US revision 1** of Majora's Mask.

| Platform | Validation |
| --- | --- |
| Linux x86-64 | Primary gameplay-tested platform. Requires glibc 2.34 and libstdc++ with `GLIBCXX_3.4.29` or later. |
| Windows x86-64 | CI builds and tests the native DLL on Windows, including loading the DLL from the package. |
| Steam Deck | Expected to work with the Linux package and compatible runtime and libraries. Physical Steam Deck gameplay remains untested. |

See [compatibility and restoration scope](docs/compatibility.md) for platform and mod details.

## Installation

1. Download the asset ending in `-Linux-x64.zip` for Linux x86-64 or Steam Deck with a compatible Linux runtime and libraries. On Windows x86-64, choose the asset ending in `-Windows-x64.zip`. [Latest release](https://github.com/polsala/Majoras-Save-Anyware-Mod/releases/latest)
2. Close Zelda64Recomp and extract the ZIP.
3. Copy `save_anywhere.nrm` and its matching sidecar from the ZIP into the runtime profile's `mods` directory. Use `save_anywhere_storage.so` on Linux or Steam Deck and `save_anywhere_storage.dll` on Windows.
4. Open Recompiled, choose **Mods**, enable **Save Anywhere**, and start Majora's Mask.

The usual mod directories are `~/.config/Zelda64Recompiled/mods` on Linux and Steam Deck desktop mode and `%LOCALAPPDATA%\Zelda64Recompiled\mods` on Windows. Use the corresponding configuration directory for Flatpak or a portable installation.

## Controls

| Default shortcut | Action |
| --- | --- |
| Hold **L + Z**, press **D-Pad Up** | Open the save manager |
| Hold **L + Z**, press **D-Pad Right** | Quick Save |
| Hold **L + Z**, press **D-Pad Down** | Quick Load |
| Hold **L + Z**, press **D-Pad Left** | Cancel a deferred save |

Keyboard shortcuts follow the same buttons in Recompiled's **Control Settings**. The manager supports the mouse and regular menu navigation. In the mod configuration you can switch to **L + R**, disable the shortcuts, or change Quick Load confirmation, notifications and automatic checkpoints. Automatic checkpoints are off by default.

## How checkpoints work

The mod keeps checkpoint files in a separate directory beside Recompiled's original save file. After a restart, open the **same original file** in Recompiled and reach ordinary gameplay, then choose your checkpoint. Loading replaces any unsaved progress in the current session. The usual Owl Statue, Song of Time and native autosave rules apply once verified gameplay resumes.

Use **Manage Saves** to edit a slot's name and description, protect it or delete it. Names and descriptions use plain ASCII. If a valid backup is available for a damaged checkpoint, the manager lets you review it before loading.

## Important limitations

Save Anywhere reconstructs logical gameplay state. Camera motion, animations and some actors rebuild when the scene loads. Finish combat, land from a jump or leave the water before saving. Climbing and active cutscenes also defer capture. The manager shows capture eligibility. A deferred save can capture a later moment within ten seconds.

See [restoration scope](docs/compatibility.md#restoration-scope) and [actor coverage](docs/actors.md) for the supported states and recovery options.

## Building from source

From a repository checkout or the extracted source archive, use the toolchain listed in [distribution](docs/distribution.md).

```sh
./scripts/bootstrap.sh --release
make -j2 package NATIVE_CXX=g++-11 WINDOWS_CXX=x86_64-w64-mingw32-g++
```

The build uses the included guest interface and requires neither a ROM nor the original game headers.

## Contributing

Bug reports and contributions are welcome. See the [contributor guide](https://github.com/polsala/Majoras-Save-Anyware-Mod/blob/main/CONTRIBUTING.md) and [1.0.0 validation report](https://github.com/polsala/Majoras-Save-Anyware-Mod/blob/main/docs/release-report.md).

## License

Save Anywhere is Copyright (c) 2026 PSala and is distributed under the GNU General Public License version 3 only (GPL-3.0-only). Third-party components remain subject to their respective licenses. [GPL v3](LICENSE) · [Third-party notices](THIRD_PARTY_NOTICES.md)

Save Anywhere is an unofficial fan-made modification for Majora's Mask: Recompiled, independent of Nintendo and the Zelda64Recomp project and without their endorsement or sponsorship. The mod excludes the original game ROM and Nintendo-owned game assets. Supply your own lawfully obtained compatible copy of Majora's Mask and a separate Zelda64Recomp installation.
