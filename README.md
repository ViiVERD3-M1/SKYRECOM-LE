# SKYRECOM LE

**SKYRECOM LE** is an independent, pure-AOT static recompilation runtime, native ARM64 SKSE core, and Android launcher for *The Elder Scrolls V: Skyrim — Legendary Edition* (`1.9.32.0`, Win32 x86 -> Android ARM64 / `aarch64`, rendered natively via **MALVYR 9** Vulkan 1.1 + **MALVYR Texture Engine (MTE)**).

> **Legal & Non-Affiliation Disclaimer**
> - This repository contains **only** original open-source runtime, bridge, launcher, and tooling code licensed under the **GNU General Public License v3.0 (GPLv3)** (see [`LICENSE`](LICENSE) and [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)).
> - **No copyrighted game files, executables, assets, BSA/ESM/ESP archives, scripts, or AOT-recompiled game code are included.**
> - Users must supply their own legally owned copy of *The Elder Scrolls V: Skyrim — Legendary Edition* (`1.9.32.0`).
> - SKYRECOM LE is an independent open-source project and is **not** affiliated with, endorsed by, or associated with Bethesda Game Studios, ZeniMax Media Inc., Valve Corporation / Steam, or the SKSE team.

## Architecture Overview

- **`project/runtime/`** — Pure-C Win32 HLE runtime for ARM64:
  - Guest 32-bit virtual memory arena & multi-heap (`memory.c`)
  - Per-thread isolated `SKYRECOM_CPU_CONTEXT`, TEB, static/dynamic PE TLS, true multicore threads & sync (`cpu_state.c`, `tls.c`, `sync.c`)
  - O(1) native AOT dispatcher & ARE trap diagnostics (`dispatcher.c`, `are_engine.c`)
  - Case-insensitive Android VFS with directory & INI caching (`vfs.c`)
  - D3D9 / D3DX9 32<->64 COM bridge & native **MALVYR 9** Vulkan 1.1 integration (`d3d9_bridge.c`, `d3dx9_hlsl.c`, `d3dx9_math.c`)
  - Native FAudio / XAudio2 / X3DAudio / WMA audio bridge (`audio.c`)
  - Unified SDL3 physical gamepad, virtual touch gamepad, touch-mouse & DirectInput8 bridge (`input.c`, `window.c`)
  - Native ARM64 NEON overrides for hot math/culling/render loops (`neon_overrides.c`)
- **`project/skse/`** — Independent clean-room native ARM64 SKSE 1.7.3 core (`libskyrecom_skse.so`): Papyrus native registration (SkyUI / MCM / RaceMenu / NetImmerse / HDT / ModEvent / UI / StringUtil / Utility / Math / Input / Game / Form), Scaleform bridge, `.skse` co-save serialization, and task/event queues.
- **`project/android/`** — Native Android host JNI (`skyrecom_android_host.c`, `skyrecom_archive_jni.c`) and Android Launcher (`MainActivity.java`, `SkyrimSDLActivity.java`, `InGameSettingsDrawer.java`, `VirtualGamepadView.java`, `ControlCustomizerDialog.java`, `ModManager.java`, `FomodParser.java`, `FomodWizardDialog.java`, `GpuDriverManager.java`, PT-BR / EN-US / ES-ES i18n).
- **`project/scripts/`** — Portable build, test, AOT pipeline, ELF verification, privacy audit gate, and APK packaging scripts (`toolchain_paths.py`).
- **`project/docs/`** — Architecture specification and contracts.

## License & Third-Party Components

Copyright (C) 2026 ViiVERD3 — SKYRECOM LE Contributors.

SKYRECOM LE original source code is licensed under the **GNU General Public License v3.0 (GPLv3)** — see [`LICENSE`](LICENSE).

All bundled and linked third-party libraries retain their respective GPLv3-compatible open-source licenses — see [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) for the complete compliance matrix (`MALVYR 9`, `MTE`, `astc-encoder`, `volk`, `shaderc`, `PCRecomp`, `SDL3`, `FAudio`, `FFmpeg LGPL-2.1+`, `libarchive`, `XZ/liblzma`, `libadrenotools`, `zlib`, `libc++_shared`).
