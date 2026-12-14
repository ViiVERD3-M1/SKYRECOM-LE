# SKYRECOM LE

**SKYRECOM LE** é um projeto independente de recompilação estática AOT pura, runtime Win32 HLE, carregador universal PE32 com VM x86-32 + JIT nativo ARM64 e launcher Android para *The Elder Scrolls V: Skyrim — Legendary Edition* (`1.9.32.0`, Win32 x86 → Android ARM64 / `aarch64`), renderizado nativamente via **MALVYR 9** (Vulkan 1.1) + **MALVYR Texture Engine (MTE)**.

> **Aviso Legal e de Não-Afiliação**
> - Este repositório contém **apenas** código-fonte aberto original do runtime, pontes, launcher e ferramentas, licenciado sob a **GNU General Public License v3.0 (GPLv3)** (veja [`LICENSE`](LICENSE) e [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)).
> - **Nenhum arquivo protegido por direitos autorais do jogo, executável, asset, arquivo BSA/ESM/ESP, script, código AOT recompilado ou binário do SKSE é incluído neste repositório ou no APK.**
> - O usuário deve fornecer sua própria cópia legal de PC de *The Elder Scrolls V: Skyrim — Legendary Edition* (`1.9.32.0`) e, opcionalmente, o **SKSE 1.7.3 oficial** obtido diretamente da Silverlock.
> - O SKYRECOM LE é um projeto independente de código aberto e **não** é afiliado, endossado ou associado à Bethesda Game Studios, ZeniMax Media Inc., Valve Corporation / Steam ou à equipe do SKSE.

## Visão Geral da Arquitetura

- **`project/runtime/`** — Runtime Win32 HLE em C puro para Android ARM64:
  - Arena de memória virtual guest de 32 bits e multi-heap (`memory.c`)
  - `SKYRECOM_CPU_CONTEXT` isolado por thread, TEB, TLS PE estático/dinâmico, paralelismo multicore real e sincronização (`cpu_state.c`, `tls.c`, `sync.c`)
  - Despachante nativo AOT O(1) e diagnósticos de exceção ARE (`dispatcher.c`, `are_engine.c`)
  - Carregador universal de DLLs Win32 PE32 (32 bits), rastreador de patches `.text` em O(1), ponte Win32/CRT/PSAPI/INI, VM x86-32 (Zydis MIT) e compilador JIT nativo ARM64 + NEON para execução do SKSE 1.7.3 oficial e plugins fornecidos pelo usuário (`pe_dll_loader.c`, `win32_pe_bridges.c`, `text_patch_tracker.c`, `x86_vm.c`, `x86_vm_fpu_sse.c`, `x86_jit_arm64.c`)
  - Sistema de arquivos virtual (VFS) case-insensitive para Android com cache de diretórios e INI (`vfs.c`)
  - Ponte COM D3D9 / D3DX9 32↔64 bits e integração nativa com o motor gráfico **MALVYR 9** Vulkan 1.1 (`d3d9_bridge.c`, `d3dx9_hlsl.c`, `d3dx9_math.c`)
  - Áudio nativo via FAudio / XAudio2 / X3DAudio / WMA (`audio.c`)
  - Entrada unificada para controles físicos USB/Bluetooth, controles virtuais na tela, câmera por toque com proteção anti-palma e DirectInput8 (`input.c`, `window.c`)
  - Acelerações nativas ARM64 NEON em rotinas matemáticas e de renderização (`neon_overrides.c`)
- **`project/android/`** — Host nativo JNI (`skyrecom_android_host.c`, `skyrecom_archive_jni.c`) e Launcher Android completo em 4 idiomas (`PT-BR`, `EN-US`, `ES-ES`, `RU-RU`), com Gerenciador de Mods (ZIP/7z/RAR + assistente FOMOD), ordem de plugins, carregamento direto de saves, personalização de controles virtuais/físicos, detecção automática de preset GPU/CPU e suporte a drivers Vulkan customizados.
- **`project/scripts/`** — Scripts portáteis de compilação, testes, linkagem consolidada, verificação ELF (alinhamento 16 KiB / zero `TEXTREL`), auditoria de privacidade e empacotamento do APK (`toolchain_paths.py`).
- **`project/docs/`** — Especificação arquitetural e contratos.

## Repositórios Relacionados

- **[MALVYR 9](https://github.com/ViiVERD3-M1/MALVYR-9)** — Motor gráfico nativo Direct3D 9 → Vulkan 1.1 para Android ARM64 (Mali / Adreno / Xclipse).
- **[MALVYR Texture Engine (MTE)](https://github.com/ViiVERD3-M1/MALVYR-Texture-Engine)** — Motor de transcodificação de texturas BC1/BC2/BC3 → ASTC 4x4 (NEON + Vulkan Compute).

## Licença e Componentes de Terceiros

Copyright (C) 2026 ViiVERD3 — Colaboradores do SKYRECOM LE.

O código-fonte original do SKYRECOM LE é licenciado sob a **GNU General Public License v3.0 (GPLv3)** — consulte [`LICENSE`](LICENSE).

Todas as bibliotecas de terceiros vinculadas mantêm suas respectivas licenças de código aberto compatíveis com a GPLv3 — consulte [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) para a matriz completa (`MALVYR 9`, `MTE`, `Zydis`, `astc-encoder`, `volk`, `shaderc`, `PCRecomp`, `SDL3`, `FAudio`, `FFmpeg LGPL-2.1+`, `libarchive`, `XZ/liblzma`, `libadrenotools`, `zlib`, `libc++_shared`).
