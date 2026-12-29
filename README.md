# SKYRECOM LE

![Versão](https://img.shields.io/badge/vers%C3%A3o-v1.3%20r3-blue)
![Plataforma](https://img.shields.io/badge/Android-ARM64%20(API%2028%2B)-3DDC84)
![Foco GPU](https://img.shields.io/badge/Foco%20Principal-ARM%20Mali%20(Vulkan%201.1)-0091BD)
![Renderizador](https://img.shields.io/badge/MALVYR%209%20%2B%20MTE-Vulkan%201.1-AC162C)
![Licença](https://img.shields.io/badge/licen%C3%A7a-GPLv3-orange)

**SKYRECOM LE** é um projeto independente de recompilação estática AOT pura, runtime Win32 HLE, carregador universal PE32 (VM x86-32 + JIT nativo ARM64) e launcher Android para *The Elder Scrolls V: Skyrim — Legendary Edition* (`1.9.32.0`, Win32 x86 → Android ARM64 / `aarch64`), **projetado desde o início com foco especial em dispositivos Android com GPU ARM Mali** (MediaTek Dimensity/Helio, Exynos, Tensor, etc.) usando o renderizador gráfico nativo **MALVYR 9** (Vulkan 1.1) + **MALVYR Texture Engine (MTE)**.

Enquanto soluções tradicionais de emulação costumam sofrer em GPUs Mali por falta de extensões desktop, overhead de tradução de CPU e ausência de compressão BCn nativa, o **SKYRECOM LE** foi construído sob medida para a arquitetura **ARM64 + Mali TBDR**: executa o jogo em **ARM64 nativo pré-compilado (AOT)** com paralelismo multicore real, shaders otimizados em FP16 para Mali e transcodificação nativa BCn → ASTC — mantendo também compatibilidade ampla com GPUs **Snapdragon (Adreno)** e **Xclipse**.

> **Aviso Legal e de Não-Afiliação**
> - Este repositório contém **apenas** código-fonte aberto original do runtime, pontes, launcher e ferramentas, licenciado sob a **GNU General Public License v3.0 (GPLv3)** (consulte [`LICENSE`](LICENSE) e [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)).
> - **Nenhum arquivo protegido por direitos autorais do jogo** (`TESV.exe`, BSAs, ESMs/ESPs, texturas, áudios, scripts ou código AOT recompilado) **e nenhum binário do SKSE** é incluído neste repositório ou nos APKs distribuídos.
> - O usuário deve fornecer sua própria cópia legítima de PC de *The Elder Scrolls V: Skyrim — Legendary Edition* (`1.9.32.0`) adquirida na Steam e, opcionalmente, o **SKSE 1.7.3 oficial** obtido diretamente da Silverlock.
> - O **SKYRECOM LE** é um projeto independente de código aberto e **não** é afiliado, endossado ou associado à Bethesda Game Studios, ZeniMax Media Inc., Valve Corporation / Steam ou à equipe do SKSE.

---

## Principais Recursos

- **Projetado para GPUs ARM Mali (com suporte amplo a Android):**
  - **Renderizador Gráfico Nativo MALVYR 9 (Vulkan 1.1):** desenvolvido especificamente para o pipeline TBDR da Mali (de **Mali-G72** até **Mali-G615 / G715 / Immortalis**), sem depender de extensões exclusivas de desktop/Adreno — com suporte também a **Snapdragon (Adreno)** (incluindo drivers Vulkan customizados via `libadrenotools`) e **Xclipse**.
  - **MALVYR Texture Engine (MTE):** transcodificação nativa em tempo real de texturas BC1/BC2/BC3 → **ASTC 4x4** (CPU/NEON e Vulkan Compute), eliminando gargalos de memória e largura de banda típicos de GPUs Mali.
  - **Shaders sob medida para Mali:** sombras suaves anti-zebra (28/28 shaders do jogo), promoção FP16 nativa por canal, bilinear tap-folding, descarte eficiente de tile TBDR e cache persistente de shaders/pipelines.
- **Execução AOT Pura em ARM64:** paralelismo multicore real por thread (`SKYRECOM_CPU_CONTEXT`, TEB e TLS isolados), acelerações nativas NEON e gerenciamento térmico/de afinidade pensado para SoCs mobile.
- **Suporte a Mods, SKSE Oficial (1.7.3) e Animações Nativas (FNIS / Nemesis / Pandora):**
  - Carregador universal de DLLs Win32 PE32 (32 bits) + VM x86-32 (Zydis MIT) + compilador **JIT nativo ARM64/NEON** (com atômicos nativos LL/SC, `x87 FPU`, `SEH` por hardware e `SKSE Plugin Preloader`) para executar o `skse_1_9_32.dll` oficial e plugins SKSE modernos fornecidos pelo usuário.
  - **Motor de Animações Nativo no Android:** compilação on-device de mods **FNIS**, **Nemesis** e **Pandora** diretamente para `.hkx` 32-bit de Skyrim LE usando **Epimetheus / Pandora LE** + **serde-hkx** integrados à aba **Animações** (sem precisar de PC e sem distribuir arquivos do jogo).
  - **Gerenciador de Mods integrado:** instalação de pacotes `.zip`, `.7z` e `.rar`, assistente interativo **FOMOD**, gerenciamento de ordem de carga de plugins (`plugins.txt`) e verificação de dependências de saves.
- **Controles Completos (Touch e Controle Físico):**
  - Controles virtuais personalizáveis com perfis automáticos (*Gameplay, Inventário, Forja e Gazua rotativa*), câmera na tela com proteção anti-palma e teclas extras mapeáveis para mods (`B, G, H, K, O, U, V`, etc.).
  - Suporte plug-and-play para controles físicos USB e Bluetooth (layouts **Xbox**, **PlayStation**, **NS** e genéricos) com remapeamento interativo e ícones selecionáveis.
- **Launcher Nativo em 4 Idiomas:** Português (BR), Inglês, Espanhol e Russo, temas visuais, carregamento direto de saves, menu lateral rápido in-game e detecção automática de qualidade por GPU/CPU/RAM.
- **Áudio Nativo:** XAudio2 / X3DAudio / WMA via **FAudio** + **FFmpeg (LGPL-2.1+)** com suporte completo a música, vozes e efeitos ambientais.

---

## Vídeo de Demonstração

[![SKYRECOM LE — Demonstração no YouTube](https://img.youtube.com/vi/4efbBuLK2LM/maxresdefault.jpg)](https://youtu.be/4efbBuLK2LM)

[![Assistir no YouTube](https://img.shields.io/badge/YouTube-Assistir%20Demonstra%C3%A7%C3%A3o-FF0000?style=for-the-badge&logo=youtube&logoColor=white)](https://youtu.be/4efbBuLK2LM)

---

## Capturas de Tela

| Gameplay — Whiterun | Gameplay — Riverwood |
| :---: | :---: |
| ![Gameplay em Whiterun](docs/screenshots/gameplay_whiterun.jpg) | ![Gameplay em Riverwood](docs/screenshots/gameplay_riverwood.jpg) |

| Launcher Nativo | Editor de Controles Virtuais |
| :---: | :---: |
| ![SKYRECOM LE — Launcher Nativo](docs/screenshots/launcher.jpg) | ![Editor de Controles Virtuais](docs/screenshots/controls_editor.jpg) |

---

## Requisitos Recomendados (Android)

| Componente | Mínimo | Recomendado |
| :--- | :--- | :--- |
| **Sistema** | Android 9.0 (API 28) — `arm64-v8a` | Android 11+ (`arm64-v8a`, compatível com páginas de 16 KiB) |
| **GPU (Foco Mali)** | ARM Mali-G72+ (Vulkan 1.1) | Mali-G77 / G610 / G615 / Immortalis |
| **Memória RAM** | 4 GB | 6–8 GB ou mais (especialmente com mods e SKSE) |
| **Armazenamento** | Cópia completa de Skyrim LE (PC) + espaço para cache/mods | ~15 GB livres |

---

## Perguntas Frequentes

**Funciona em Snapdragon (Adreno) e em outras GPUs?**  
**Sim!** Embora o **SKYRECOM LE** tenha sido criado com foco especial em GPUs **ARM Mali** (resolvendo limitações históricas em aparelhos MediaTek, Exynos e Tensor), o renderizador gráfico nativo **MALVYR 9** roda em **Vulkan 1.1 padrão** e também funciona em dispositivos **Snapdragon (Adreno)** e **Xclipse**. Diversos dispositivos Snapdragon testados também tiveram ótimo desempenho — e o launcher ainda oferece suporte opcional a drivers Vulkan customizados (como Turnip) para GPUs Adreno.

**Como testar um ZIP do Turnip no Adreno?**

Feche o jogo. No launcher, vá em **Opções → Gráficos/Desempenho → Desempenho**. Em **Driver Gráfico Vulkan**, toque em **Importar (.zip)** e escolha o arquivo compatível sem extrair. Se você usa [Driver Driver](https://github.com/chosen-man/driver-driver/blob/main/docs/start/pt-BR.md) com a pasta Downloads, o ZIP fica em `Driver Driver` na pasta do criador. A importação já seleciona o driver. Para voltar, escolha **Driver do Sistema (Padrão)**. Em GPUs Mali ou Xclipse, não use Turnip.

**Os arquivos do jogo ou o SKSE vêm incluídos no APK?**  
**Não.** Por questões legais e de direitos autorais, você precisa fornecer sua própria cópia legítima de PC de *Skyrim Legendary Edition (1.9.32.0)* adquirida na Steam e, caso queira usar mods com SKSE, o `skse_1_9_32.dll` oficial (1.7.3) da Silverlock.

**Mods de Skyrim Special Edition (SE) / Anniversary Edition (AE) funcionam?**  
**Não.** O port é dedicado exclusivamente a *Skyrim Legendary Edition* (`1.9.32.0`, 32 bits). Plugins SKSE 64-bit (SE/AE) são rejeitados automaticamente.

---

## Guia Rápido de Uso

1. **Prepare os arquivos da sua cópia legítima (PC):** utilize sua cópia legítima de PC de *The Elder Scrolls V: Skyrim — Legendary Edition (1.9.32.0)* adquirida na Steam. Caso o executável `TESV.exe` esteja empacotado com **SteamStub**, desempacote-o localmente no seu PC (com ferramentas como o **Steamless** ou equivalente) para garantir compatibilidade com o carregamento do port.
2. **Copie para o Android:** transfira a pasta completa do jogo (incluindo o executável desempacotado e a pasta `Data`) para o armazenamento interno do aparelho.
3. **Instale e configure o APK:** instale o APK da aba **[Releases](https://github.com/ViiVERD3-M1/SKYRECOM-LE/releases)**, escolha o idioma na primeira configuração, conceda acesso ao armazenamento e selecione a pasta raiz do jogo.
4. **(Opcional — Mods e SKSE):** para usar mods que dependem de SKSE, coloque o arquivo `skse_1_9_32.dll` oficial (versão **1.7.3**) na pasta raiz do jogo e instale seus mods pelo **Gerenciador de Mods** do launcher.
5. **Primeira execução:** aguarde a compilação única do cache de shaders e bom jogo!

---

## Status Atual e Limitações Conhecidas

- O projeto está em desenvolvimento ativo (**`v1.3 r3`**).
- **Apenas mods de Skyrim Legendary Edition (32-bit / `1.9.32.0`):** plugins SKSE compilados para 64-bit (*Special Edition / Anniversary Edition*) são rejeitados automaticamente.
- **Wrappers gráficos de PC (ENB / ReShade):** não são suportados (os efeitos de pós-processamento, nitidez, anti-aliasing e perfil de cor são nativos do renderizador **MALVYR 9**).
- Mods muito pesados que adicionam passagens 3D extras por frame (como minimapas 3D em tempo real ou física pesada) têm impacto natural de GPU/CPU semelhante ao PC.

---

## Estudo Técnico e Ferramentas Utilizadas

O **SKYRECOM LE** é resultado de estudo técnico contínuo em recompilação estática x86→ARM64, engenharia de runtimes Win32 HLE, paralelismo multicore e otimização de pipelines Vulkan 1.1 para GPUs móveis baseadas em tile (**ARM Mali TBDR**).

### Pesquisa, Análise e Recompilação (Ambiente de Desenvolvimento)
- **PCRecomp (`sp00nznet`):** base de cabeçalhos e pipeline de recompilação estática de código Win32 x86 (32 bits) para C nativo.
- **LLVM / Clang + Android NDK (ThinLTO-O3):** compilação nativa para `aarch64-linux-android28` com alinhamento de 16 KiB, zero `TEXTREL`, ordenação de símbolos quentes (L1I/iTLB) e registradores x86 fixados em hardware ARM64.
- **Ghidra, Capstone, pefile e pyelftools:** análise estática offline de estruturas PE32, tabelas de despacho, convenções de chamada e verificação automática de binários ELF.
- **Unicorn Engine:** validação diferencial isolada no host (sem vínculo no APK Android) para garantir fidelidade semântica x86↔ARM64 em instruções críticas de CPU, FPU x87 e SSE.
- **Estudo conceitual clean-room (`sc2-android-recomp` e `ModSanity`):** referências de estudo conceitual para a arquitetura de recompilação estática Win32 x86 → Android ARM64 e para a organização do Gerenciador de Mods / instalador FOMOD (implementação 100% original, sem compartilhamento de código).

### Bibliotecas e Componentes Open-Source Integrados
- **MALVYR 9 & MALVYR Texture Engine (MTE):** renderizador gráfico nativo Direct3D 9 → Vulkan 1.1 e transcodificador BC1/BC2/BC3 → ASTC 4x4 (NEON + Vulkan Compute) desenvolvidos sob medida para o projeto.
- **Epimetheus / Pandora Behaviour Engine+ (GPLv3) e serde-hkx (MIT / Apache-2.0):** motor nativo ARM64 de geração de animações/behaviors (FNIS / Nemesis / Pandora) e serializador `.hkx` 32-bit de Skyrim LE embarcados no launcher (projetos open-source independentes — sem afiliação ou participação direta de seus autores no SKYRECOM LE).
- **Zydis (MIT) & Microsoft STL (Apache-2.0 WITH LLVM-exception):** decodificador x86-32 utilizado pela VM PE32 / JIT ARM64 e runtime C++ padrão open-source (`msvcp140`) carregado sob demanda para plugins SKSE modernos compilados com MSVC.
- **shaderc, glslang, SPIRV-Tools, volk e astc-encoder:** compilação SPIR-V em tempo de execução, carregamento dinâmico de Vulkan 1.1 e codificação ASTC 4x4.
- **SDL3, FAudio e FFmpeg (LGPL-2.1+):** camada de janela/entrada Android, áudio posicional XAudio2/X3DAudio e decodificação dinâmica de WMA.
- **libarchive, XZ/liblzma e zlib:** extração limpa de mods em `.zip`, `.7z` e `.rar` (RAR4/RAR5) diretamente no celular.
- **libadrenotools:** suporte opcional a drivers Vulkan customizados em GPUs Adreno.

---

## Licença e Créditos

Copyright (C) 2026 **ViiVERD3** — Colaboradores do SKYRECOM LE.

O código-fonte original do **SKYRECOM LE** é licenciado sob a **GNU General Public License v3.0 (GPLv3)** — veja [`LICENSE`](LICENSE).

Todas as bibliotecas de terceiros vinculadas mantêm suas respectivas licenças open-source compatíveis com a GPLv3 — consulte [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) para a lista completa (`MALVYR 9`, `MTE`, `Epimetheus / Pandora Behaviour Engine+`, `serde-hkx`, `Zydis`, `astc-encoder`, `volk`, `shaderc`, `PCRecomp`, `SDL3`, `FAudio`, `FFmpeg LGPL-2.1+`, `libarchive`, `XZ/liblzma`, `libadrenotools`, `zlib`, `libc++_shared`). Os autores desses projetos de terceiros não são afiliados ao SKYRECOM LE nem participam diretamente do seu desenvolvimento.
