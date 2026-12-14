# SKYRECOM LE

![Versão](https://img.shields.io/badge/vers%C3%A3o-v0.6b%20r5-blue)
![Plataforma](https://img.shields.io/badge/Android-ARM64%20(API%2028%2B)-3DDC84)
![Foco GPU](https://img.shields.io/badge/Foco%20Principal-ARM%20Mali%20(Vulkan%201.1)-0091BD)
![Renderizador](https://img.shields.io/badge/MALVYR%209%20%2B%20MTE-Vulkan%201.1-AC162C)
![Licença](https://img.shields.io/badge/licen%C3%A7a-GPLv3-orange)

**SKYRECOM LE** é um projeto independente de recompilação estática AOT pura, runtime Win32 HLE, carregador universal PE32 (VM x86-32 + JIT nativo ARM64) e launcher Android para *The Elder Scrolls V: Skyrim — Legendary Edition* (`1.9.32.0`, Win32 x86 → Android ARM64 / `aarch64`), **projetado desde o início com foco especial em dispositivos Android com GPU ARM Mali** (MediaTek Dimensity/Helio, Exynos, Tensor, etc.) usando o renderizador gráfico nativo **MALVYR 9** (Vulkan 1.1) + **MALVYR Texture Engine (MTE)**.

Enquanto soluções tradicionais de emulação costumam sofrer em GPUs Mali por falta de extensões desktop, overhead de tradução de CPU e ausência de compressão BCn nativa, o **SKYRECOM LE** foi construído sob medida para a arquitetura **ARM64 + Mali TBDR**: executa o jogo em **ARM64 nativo pré-compilado (AOT)** com paralelismo multicore real, shaders otimizados em FP16 para Mali e transcodificação nativa BCn → ASTC — mantendo também compatibilidade ampla com GPUs **Adreno** (Snapdragon) e **Xclipse**.

> **Aviso Legal e de Não-Afiliação**
> - Este repositório contém **apenas** código-fonte aberto original do runtime, pontes, launcher e ferramentas, licenciado sob a **GNU General Public License v3.0 (GPLv3)** (consulte [`LICENSE`](LICENSE) e [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)).
> - **Nenhum arquivo protegido por direitos autorais do jogo** (`TESV.exe`, BSAs, ESMs/ESPs, texturas, áudios, scripts ou código AOT recompilado) **e nenhum binário do SKSE** é incluído neste repositório ou nos APKs distribuídos.
> - O usuário deve fornecer sua própria cópia legal de PC de *The Elder Scrolls V: Skyrim — Legendary Edition* (`1.9.32.0`) e, opcionalmente, o **SKSE 1.7.3 oficial** obtido diretamente da Silverlock.
> - O **SKYRECOM LE** é um projeto independente de código aberto e **não** é afiliado, endossado ou associado à Bethesda Game Studios, ZeniMax Media Inc., Valve Corporation / Steam ou à equipe do SKSE.

---

## Principais Recursos

- **Projetado para GPUs ARM Mali (com suporte amplo a Android):**
  - **Renderizador Gráfico Nativo MALVYR 9 (Vulkan 1.1):** pensado especificamente para o pipeline TBDR da Mali (de **Mali-G52** até **Mali-G615 / G715 / Immortalis**), sem depender de extensões exclusivas de desktop/Adreno — com suporte também a **Snapdragon (Adreno)** (incluindo drivers Vulkan customizados via `libadrenotools`) e **Xclipse**.
  - **MALVYR Texture Engine (MTE):** transcodificação nativa em tempo real de texturas BC1/BC2/BC3 → **ASTC 4x4** (CPU/NEON e Vulkan Compute), eliminando gargalos de memória e largura de banda típicos de GPUs Mali.
  - **Shaders sob medida para Mali:** sombras suaves anti-zebra (28/28 shaders do jogo), promoção FP16 nativa por canal, bilinear tap-folding, descarte eficiente de tile TBDR e cache persistente de shaders/pipelines.
- **Execução AOT Pura em ARM64:** paralelismo multicore real por thread (`SKYRECOM_CPU_CONTEXT`, TEB e TLS isolados), acelerações nativas NEON e gerenciamento térmico/de afinidade pensado para SoCs mobile.
- **Suporte a Mods e SKSE Oficial (1.7.3):**
  - Carregador universal de DLLs Win32 PE32 (32 bits) + VM x86-32 (Zydis MIT) + compilador **JIT nativo ARM64/NEON** para executar o `skse_1_9_32.dll` oficial e plugins SKSE fornecidos pelo usuário.
  - **Gerenciador de Mods integrado:** instalação de pacotes `.zip`, `.7z` e `.rar`, assistente interativo **FOMOD**, gerenciamento de ordem de carga de plugins (`plugins.txt`) e verificação de dependências de saves.
- **Controles Completos (Touch e Controle Físico):**
  - Controles virtuais personalizáveis com perfis automáticos (*Gameplay, Inventário, Forja e Gazua rotativa*), câmera na tela com proteção anti-palma e teclas extras mapeáveis para mods (`B, G, H, K, O, U, V`, etc.).
  - Suporte plug-and-play para controles físicos USB e Bluetooth (layouts **Xbox**, **PlayStation**, **NS** e genéricos) com remapeamento interativo e ícones selecionáveis.
- **Launcher Nativo em 4 Idiomas:** Português (BR), Inglês, Espanhol e Russo, temas visuais, carregamento direto de saves, menu lateral rápido in-game e detecção automática de qualidade por GPU/CPU/RAM.
- **Áudio Nativo:** XAudio2 / X3DAudio / WMA via **FAudio** + **FFmpeg (LGPL-2.1+)** com suporte completo a música, vozes e efeitos ambientais.

---

## Requisitos Recomendados (Android)

| Componente | Mínimo | Recomendado |
| :--- | :--- | :--- |
| **Sistema** | Android 9.0 (API 28) — `arm64-v8a` | Android 11+ (`arm64-v8a`, compatível com páginas de 16 KiB) |
| **GPU (Foco Mali)** | ARM Mali-G52+ (ou Adreno / Xclipse com Vulkan 1.1) | Mali-G68 / G77 / G610 / G615 / Immortalis (também compatível com Adreno 640+ / Xclipse 920+) |
| **Memória RAM** | 6 GB | 8 GB ou mais (especialmente com mods e SKSE) |
| **Armazenamento** | Cópia completa de Skyrim LE (PC) + espaço para cache/mods | ~15 GB livres |

---

## Perguntas Frequentes

**Funciona em Snapdragon (Adreno) e em outras GPUs?**  
**Sim!** Embora o **SKYRECOM LE** tenha sido criado com foco especial em GPUs **ARM Mali** (resolvendo limitações históricas em aparelhos MediaTek, Exynos e Tensor), o renderizador gráfico nativo **MALVYR 9** roda em **Vulkan 1.1 padrão** e também funciona em dispositivos **Snapdragon (Adreno)** e **Xclipse**. Diversos dispositivos Snapdragon testados também tiveram ótimo desempenho — e o launcher ainda oferece suporte opcional a drivers Vulkan customizados (como Turnip) para GPUs Adreno.

**Os arquivos do jogo ou o SKSE vêm incluídos no APK?**  
**Não.** Por questões legais e de direitos autorais, você precisa fornecer sua própria cópia legal de PC de *Skyrim Legendary Edition (1.9.32.0)* e, caso queira usar mods com SKSE, o `skse_1_9_32.dll` oficial (1.7.3) da Silverlock.

**Mods de Skyrim Special Edition (SE) / Anniversary Edition (AE) funcionam?**  
**Não.** O port é dedicado exclusivamente a *Skyrim Legendary Edition* (`1.9.32.0`, 32 bits). Plugins SKSE 64-bit (SE/AE) são rejeitados automaticamente.

---

## Guia Rápido de Uso

1. Copie a pasta completa da sua instalação legal de PC de *The Elder Scrolls V: Skyrim — Legendary Edition (1.9.32.0)* para o armazenamento do aparelho.
2. Instale o APK da aba **[Releases](https://github.com/ViiVERD3-M1/SKYRECOM-LE/releases)** e abra o launcher.
3. Na primeira configuração, escolha o idioma, conceda acesso ao armazenamento e selecione a pasta do jogo (onde está o `TESV.exe`).
4. *(Opcional — Mods e SKSE)* Para usar mods que dependem de SKSE, coloque o arquivo `skse_1_9_32.dll` oficial (versão **1.7.3**) na pasta raiz do jogo e instale seus mods pelo **Gerenciador de Mods** do launcher.
5. Na primeira abertura, aguarde a compilação única do cache de shaders e bom jogo!

---

## Status Atual e Limitações Conhecidas

- O projeto está em desenvolvimento ativo (**Beta `v0.6b`**).
- **Apenas mods de Skyrim Legendary Edition (32-bit / `1.9.32.0`):** plugins SKSE compilados para 64-bit (*Special Edition / Anniversary Edition*) são rejeitados automaticamente.
- **Wrappers gráficos de PC (ENB / ReShade):** não são suportados (os efeitos de pós-processamento, nitidez, anti-aliasing e perfil de cor são nativos do renderizador **MALVYR 9**).
- Mods muito pesados que adicionam passagens 3D extras por frame (como minimapas 3D em tempo real ou física pesada) têm impacto natural de GPU/CPU semelhante ao PC.

---

## Arquitetura e Ecossistema

| Repositório / Módulo | Responsabilidade |
| :--- | :--- |
| **`project/runtime/`** | Runtime Win32 HLE em C puro (memória 4 GiB, TLS/TEB multicore, VFS, D3D9/D3DX9, FAudio, entrada, loader PE32, VM x86-32 e JIT ARM64) |
| **`project/android/`** | Host nativo JNI, launcher Android, Gerenciador de Mods/FOMOD, controles virtuais/físicos e drawer in-game |
| **`project/scripts/`** | Pipeline de compilação, testes, linkagem consolidada, verificação ELF (16 KiB / 0 `TEXTREL`), auditoria de privacidade e empacotamento APK |
| **[MALVYR 9](https://github.com/ViiVERD3-M1/MALVYR-9)** | Renderizador gráfico nativo Direct3D 9 → Vulkan 1.1 criado com foco em ARM Mali (com suporte a Adreno e Xclipse) |
| **[MALVYR Texture Engine (MTE)](https://github.com/ViiVERD3-M1/MALVYR-Texture-Engine)** | Biblioteca nativa de transcodificação de texturas BC1/BC2/BC3 → ASTC 4x4 (NEON + Vulkan Compute) |

---

## Licença e Créditos

Copyright (C) 2026 **ViiVERD3** — Colaboradores do SKYRECOM LE.

O código-fonte original do **SKYRECOM LE** é licenciado sob a **GNU General Public License v3.0 (GPLv3)** — veja [`LICENSE`](LICENSE).

Todas as bibliotecas de terceiros vinculadas mantêm suas respectivas licenças open-source compatíveis com a GPLv3 — consulte [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) para a lista completa (`MALVYR 9`, `MTE`, `Zydis`, `astc-encoder`, `volk`, `shaderc`, `PCRecomp`, `SDL3`, `FAudio`, `FFmpeg LGPL-2.1+`, `libarchive`, `XZ/liblzma`, `libadrenotools`, `zlib`, `libc++_shared`).
