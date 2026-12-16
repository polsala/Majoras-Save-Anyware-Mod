<div align="center">

![An owl holding a golden floppy disk beneath the purple moon](icon.png)

# Save Anywhere

**A free, open-source checkpoint mod for Majora's Mask: Recompiled**

**[Download the latest release](https://github.com/polsala/Majoras-Save-Anyware-Mod/releases/latest)** · [Installation](#installation) · [Controls](#controls)

</div>

Create a checkpoint when real life needs your attention and pick up later without having to reach an Owl Statue. Speedrunners can also use checkpoints to practise specific sections of the game.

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

### Upgrading from 1.0.0

Close Zelda64Recomp and replace both `save_anywhere.nrm` and the matching storage library in the same profile's `mods` directory. Keep the profile's `saves` and `mod_config` directories. Your original saves, checkpoints, checkpoint backups and saved preferences carry over. Reopen the same original file and slot to access its checkpoints.

A fresh installation loads a Quick Save directly. Zelda64Recomp keeps any stored **Confirm Quick Load** value during an upgrade, including `On` saved by 1.0.0. With `On`, Quick Load opens a dedicated confirmation dialog. To load directly, open **Mods → Save Anywhere → Configure** and set **Confirm Quick Load** to **Off**.

## Controls

| Default shortcut | Action |
| --- | --- |
| Hold **L + Z**, press **D-Pad Up** | Open the save manager |
| Hold **L + Z**, press **D-Pad Right** | Quick Save |
| Hold **L + Z**, press **D-Pad Down** | Quick Load |
| Hold **L + Z**, press **D-Pad Left** | Cancel a queued save or a load before restoration starts |

Keyboard shortcuts follow the same buttons in Recompiled's **Control Settings**. On the default keyboard mapping, hold **E + Q** and press **I**, **L**, **K** or **J**. The manager supports the mouse and regular menu navigation. Quick Load confirmation and automatic checkpoints default to off. Enable confirmation in the mod configuration to review the selected Quick Save in a small dialog.

## How checkpoints work

The mod keeps checkpoint files in a separate directory beside Recompiled's original save file. After a restart, open the **same original file** in Recompiled and reach ordinary gameplay, then choose your checkpoint. Loading replaces unsaved progress in the current session. Each restore first verifies and stores a separate native recovery copy. The usual Owl Statue, Song of Time and native autosave rules apply once verified gameplay resumes. Zelda64Recomp 1.2.2 opens many outdoor native autosaves at South Clock Town. [Native save behavior and recovery](docs/compatibility.md#native-save-behavior-and-recovery)

Use **Manage Saves** to edit a slot's name and description, protect it or delete it. Names and descriptions use plain ASCII. If the newest Quick Save fails its storage integrity check and a valid previous generation is available, Quick Load uses that generation.

## Important limitations

Save Anywhere reconstructs logical gameplay state. Camera motion, animations and some actors rebuild when the scene loads. Finish combat, land from a jump or leave the water before saving. Climbing and active cutscenes also defer capture. The manager shows capture eligibility. A queued save can capture a later supported frame within three seconds.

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
