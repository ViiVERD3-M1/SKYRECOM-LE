# SKYRECOM LE — Third-Party Notices & License Compliance

Copyright (C) 2026 ViiVERD3 — SKYRECOM LE Contributors.

SKYRECOM LE original source code (Win32 HLE runtime, clean-room ARM64 SKSE core,
Android launcher, JNI host, build/audit scripts, MALVYR 9 renderer, and MALVYR Texture
Engine) is licensed under the **GNU General Public License v3.0 (GPLv3)** — see [`LICENSE`](LICENSE).

## Proprietary Game IP Non-Inclusion Notice
- **No copyrighted files from *The Elder Scrolls V: Skyrim — Legendary Edition***
  (`TESV.exe`, `.bsa`, `.esm`, `.esp`, `.esl`, `.pex`, `.psc`, `.dds`, `.nif`, `.hkx`, `.bik`, etc.)
  or AOT-translated game outputs (`recomp_*.c`, `libTESV.so`) are included in this repository.
- Users must supply their own legally owned copy of *The Elder Scrolls V: Skyrim — Legendary Edition* (`1.9.32.0`).
- SKYRECOM LE is an independent open-source project and is not affiliated with or endorsed by
  Bethesda Game Studios, ZeniMax Media Inc., Valve Corporation / Steam, the SKSE team,
  the Pandora Behaviour Engine+ / Epimetheus authors, or any upstream third-party project listed below.

## Third-Party Components (All GPLv3-Compatible)

All third-party libraries bundled or linked with SKYRECOM LE retain their original
licenses, each of which is compatible with GNU GPL v3.0:

| Component | Purpose | Upstream License | GPLv3 Compatibility |
|---|---|---|---|
| **MALVYR 9** | Native Direct3D 9 -> Vulkan 1.1 renderer for Android ARM64 | GNU GPL v3.0 | Same license |
| **MALVYR Texture Engine (MTE)** | BC1/BC2/BC3 -> ASTC 4x4 CPU/Vulkan compute transcoder | GNU GPL v3.0 | Same license |
| **astc-encoder** (Arm Limited) | ASTC 4x4 texture encoder (`third_party/astcenc`) | Apache-2.0 | Compatible with GPLv3 |
| **volk** (Arseny Kapoulkine) | Meta-loader for Vulkan (`VK_NO_PROTOTYPES`) | MIT | Compatible with GPLv3 |
| **shaderc / glslang / SPIRV-Tools / Vulkan-Headers** (Google / Khronos) | Runtime SPIR-V compilation and Vulkan API headers | Apache-2.0 / BSD-3-Clause / MIT | Compatible with GPLv3 |
| **Epimetheus / Pandora Behaviour Engine+** (Pandora & Epimetheus Contributors) | Native on-device Android ARM64 behavior patcher (`libskyrecom_epimetheus.so`) + upstream Pandora/Epimetheus MetaPackFile templates (`behavior_templates.7z`) for FNIS, Nemesis & Pandora animation mods | GNU GPL v3.0 | Same license |
| **serde-hkx** (SARDONYX-sard / contributors) | Havok HKX 32-bit LE binary serializer (`libskyrecom_hkxc.so`, Rust) | MIT / Apache-2.0 | Compatible with GPLv3 |
| **Zydis** (Zyantific) | x86-32 instruction decoder for PE32 VM & ARM64 JIT (`SKSE` plugin support) | MIT | Compatible with GPLv3 |
| **PCRecomp** (sp00nz) | Static recompilation toolchain headers (`tools/pcrecomp`, unmodified upstream) | MIT / zlib (`blast`) | Compatible with GPLv3 |
| **SDL3** (Sam Lantinga & contributors) | Android windowing, gamepad/input, and audio backend | zlib | Compatible with GPLv3 |
| **FAudio** (Ethan Lee & FNA-XNA contributors) | XAudio2 / X3DAudio reimplementation | zlib | Compatible with GPLv3 |
| **FFmpeg** (`libavcodec.so`, `libavutil.so`) | Shared dynamic WMAv1/WMAv2/WMAPro decoders (`CONFIG_GPL=0`, `CONFIG_NONFREE=0`, `CONFIG_SHARED=1`) | LGPL-2.1-or-later | Compatible with GPLv3 (LGPL 2.1+ §3) |
| **libarchive** (Tim Kientzle et al.) | Clean-room `.zip`, `.7z`, `.rar` (RAR4/RAR5) mod extractor (no `unrar`) | BSD-2-Clause / BSD-3-Clause / CC0 / Apache-2.0 | Compatible with GPLv3 |
| **XZ Utils / liblzma** (Tukaani Project) | LZMA/LZMA2 decompression library (`liblzma` only) | 0BSD / Public Domain | Compatible with GPLv3 |
| **libadrenotools & linkernsbypass** (Billy Laws) | Custom Vulkan GPU driver loader for Adreno | BSD-2-Clause | Compatible with GPLv3 |
| **zlib** (Jean-loup Gailly & Mark Adler) | Deflate compression/decompression | zlib | Compatible with GPLv3 |
| **Android NDK `libc++_shared`** (LLVM Project) | C++ standard library runtime | Apache-2.0 WITH LLVM-exception | Compatible with GPLv3 |
| **Microsoft STL** (`msvcp140*.dll`, built from open-source `microsoft/STL`) | On-demand x86-32 C++ standard library runtime for MSVC-compiled SKSE plugins | Apache-2.0 WITH LLVM-exception | Compatible with GPLv3 |

Full copies of packaged third-party licenses are distributed inside the Android APK under `assets/licenses/`.

## Host-Only Development & Testing Tools (Not Distributed in APK)
- **LLVM / Clang / Android NDK** (Apache-2.0 WITH LLVM-exception)
- **Ghidra** (Apache-2.0) — offline static analysis
- **Capstone** (BSD-3-Clause), **pefile** (MIT), **pyelftools** (Public Domain)
- **Unicorn Engine** (GPL-2.0, host-only differential unit tests, never linked into Android artifacts)
