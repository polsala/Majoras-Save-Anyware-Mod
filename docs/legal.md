# Licensing and provenance

Save Anywhere's independently authored code is Copyright (c) 2026 PSala and distributed under GPL-3.0-only. The CC0 mod template material and the MIT N64Recomp native ABI header retain their own terms. [GPL v3](../LICENSE) · [Third-party notices](../THIRD_PARTY_NOTICES.md)

## Production guest interface

The production build uses the minimal C interface in `include/sa_abi/`. It targets the US revision 1 big-endian MIPS o32 layout. Its declarations cover the scalar types, record sizes, offsets, array strides, numeric values and function signatures used by the mod. Unused storage is opaque or represented by reserved bytes. The SDK adapter supplies the scalar names expected by the vendored template headers.

The project measured and checked these declarations with Clang 19 against the pinned zeldaret/mm reference, including game, overlay, save, player and collision layouts. The comparison build checks the interface and both NRM payload files. The lift validator uses the stock motion equations and timing constants to check expected state. The original actor code runs in the separately installed host. [Pinned game reference](https://github.com/zeldaret/mm/tree/5607eec18bae68e4cd38ef6d1fa69d7f1d84bfc8)

- `abi/mm.us.rev1.syms.toml` and `abi/mm.us.rev1.datasyms.toml` contain the lookup subset used by the linked mod, including symbol names, virtual addresses, lengths and section metadata. `scripts/reference_symbols.py` derives and checks the subset against the linked ELF and pinned maps. [Pinned symbol reference](https://github.com/Zelda64Recomp/Zelda64RecompSyms/tree/a325f8fa5c48c925616bd43685ef14bbabc29537)
- `include/sa_scene_bounds.h` contains 3,520 entrance-layer count bytes and 113 indexed room-count bytes. `scripts/entrance_table.py` checks these numeric bounds against the pinned scene code, scene index and extraction XML.
- `vendor/MMRecompModTemplate/` supplies the licensed mod and UI headers. The linker script also derives from the template. `vendor/N64Recomp/` supplies the original MIT native ABI header used by the sidecars. [Pinned template](https://github.com/Zelda64Recomp/MMRecompModTemplate/tree/0c3e82c919dc16993ccc32f1dacb8b74ad19f8ac) · [Pinned N64Recomp](https://github.com/N64Recomp/N64Recomp/tree/c1a6dc93bfa5977de0ea256562058be4f1b73353)

Production compilation uses the included interface and SDK headers. The upstream game headers, full symbol maps, XML and source stay in the developer reference checkout. The MIPS linker receives only the six Save Anywhere C objects. Zelda64Recomp resolves the referenced game functions and live data at runtime. The archived NRM holds the mod manifest, linked code and data, and the symbols and relocations needed by the loader. Layout and binary comparisons establish technical compatibility. The licensing terms for shipped components are listed in the [notices](../THIRD_PARTY_NOTICES.md).

## Native components and source

The Linux sidecar uses system libstdc++, libgcc_s, glibc and the loader. The Windows DLL includes GCC and MinGW-w64 runtime and startup code. The local Win32-threaded build imports `KERNEL32.dll` and `msvcrt.dll`. The CI package uses the POSIX-threaded cross-compiler. Build metadata records compiler versions. [GCC 16 source package](https://tracker.debian.org/pkg/gcc-16) · [MinGW-w64 source package](https://tracker.debian.org/pkg/mingw-w64)

The host loads the guest mod and native sidecar in process, and the components share engine structures and guest memory. Corresponding-source delivery covers the mod, sidecar and pinned host integration through the directions in [distribution](distribution.md#corresponding-source). [FSF guidance on plugins](https://www.gnu.org/licenses/gpl-faq.html#GPLAndPlugins)

The allowlisted archives exclude the ROM, original game code and assets, the host executable, reconstructed game source, developer executables and probes, personal saves, memory dumps and private QA evidence. The mod icon is included in the repository as `icon.png`.
