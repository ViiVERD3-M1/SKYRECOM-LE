# MALVYR 9 — Guia de Orientação, Contrato ABI e Otimizações Mali para Integração com o SKYRECOM LE

> **Destinatário:** Agente / equipe responsável pelo **MALVYR 9** (novo renderizador D3D9 → Vulkan otimizado para GPUs ARM Mali — Bifrost G52 e Valhall G615).  
> **Origem:** Engenharia de Runtime, AOT e Profiling ao vivo do **SKYRECOM LE** (*The Elder Scrolls V: Skyrim — Legendary Edition*, Win32 x86 recompilado AOT para Android ARM64).  
> **Objetivo:** Permitir integração **drop-in** (sem reescrever o bridge D3D9 32↔64 bits do port) e incorporar desde o início todas as lições reais e gargalos medidos via `simpleperf` no MT6897 / Mali-G615 para superar o DXVK Sarek em FPS, uso de RAM, estabilidade térmica e tempo de frame.

---

## 1. Arquitetura de Integração no SKYRECOM LE (Visão Geral)

O pipeline gráfico atual do port já foi desenhado com suporte explícito a troca de backend A/B (`GRAPHICS_BACKEND_MALVYR_9 = 1` em `project/runtime/include/skyrecom/graphics_interface.h`):

```text
TESV.exe (AOT ARM64 em libTESV.so)
   │  chamadas x86 __stdcall COM 32-bit
   ▼
d3d9_bridge.c (dentro de libTESV.so)
   │  • Tradução de structs/ponteiros 32-bit guest ↔ 64-bit host (LP64)
   │  • State Cache L1 (filtra redundâncias antes do backend!)
   │  • FPS Limiter exato via CLOCK_MONOTONIC
   │  • Mip Cap (MaxTex) + auto-geração de mipmaps D3DX9 (mods sem mips)
   │  • Shadow buffers para Lock/LockRect 32-bit
   ▼  dlopen + dlsym (ABI nativo LP64 C/COM)
libmalvyr9_d3d9.so  (ou drop-in substituindo libskyrecom_dxvk_d3d9.so)
   │  • Tradução D3D9 SM3.0 → SPIR-V + Vulkan 1.1+
   │  • Integração com o novo BCn/ASTC/ETC2 Texture Layer
   ▼
Vulkan Driver (System Mali Vulkan OU driver customizado via libadrenotools)
```

**Regra de ouro para integração facilitada:** o **MALVYR 9** não precisa saber nada sobre memória 32-bit do guest, registradores x86 ou `__stdcall`. Ele expõe uma biblioteca nativa **Android ARM64 (LP64)** implementando `IDirect3D9` / `IDirect3DDevice9` (vtable COM padrão do `d3d9.h` usado pelo Wine/DXVK) + 6 funções auxiliares C `SkyRecomD3D9*`.

---

## 2. Contrato Binário, ELF e Símbolos Exportados (Drop-in ABI)

### 2.1 Requisitos obrigatórios do `.so` no Android (validados pelo auditor do APK)
Todo `.so` empacotado no APK do SKYRECOM LE **precisa** cumprir:
1. **Target:** `--target=aarch64-linux-android28` (API 28+).
2. **Alinhamento de páginas 16 KiB (Android 15/16 obrigatório):** `-Wl,-z,max-page-size=16384` (todos os segmentos `PT_LOAD` com `p_align == 0x4000`).
3. **Zero `TEXTREL`:** compilar com `-fPIC`, verificar ausência de `DT_TEXTREL` e flag `DF_TEXTREL`.
4. **ISA baseline compatível com Mali-G52 e Mali-G615:** `-march=armv8-a` (não exigir extensões ARMv8.2+ obrigatórias sem detecção em runtime).
5. **CRÍTICO — Usar `-mno-outline-atomics`:** medimos ao vivo via `simpleperf` no MT6897 (Android 16 / NDK 29) que `-moutline-atomics` em bibliotecas carregadas por `dlopen` gerou chamadas `bl __aarch64_ldadd4_acq_rel` que ficaram **4× mais lentas** (consumindo **5,70%** da thread `Main` + **3,07%** dos Workers!). Use atômicas inline (`-mno-outline-atomics`) ou detecção explícita fora do caminho quente.
6. **Zero vazamento de caminhos de host (Privacy Scrub do APK):** compilar com `-ffile-prefix-map=<WORKSPACE>=.` e `-fmacro-prefix-map=<WORKSPACE>=.` + `-DNDEBUG` em release (sem `assert()` vazando caminhos absolutos do host), e aplicar `llvm-strip --strip-unneeded` no staging.
7. **Sem dependências licenciadas comercialmente** e sem depender de `libSDL3.so` se não for estritamente necessário (usar `ANativeWindow*` direto em `vkCreateAndroidSurfaceKHR` mantém o backend desacoplado e menor).

### 2.2 Símbolos C obrigatórios e opcionais (carregados via `dlsym`)

```c
#ifdef __cplusplus
extern "C" {
#endif

/* === OBRIGATÓRIOS (d3d9_bridge.c falha no init se algum faltar) === */

/* Retorna IDirect3D9* nativo (vtable LP64 compatível com d3d9.h). */
void* Direct3DCreate9(uint32_t SDKVersion);

/* Recebe ANativeWindow* da SurfaceView do Android. Retorna 0 em sucesso. */
int32_t SkyRecomD3D9SetNativeWindow(void* native_window);

/* Recebe SDL_Window* (preferido pelo bridge quando exportado; pode retornar -1 ou
 * delegar para o ANativeWindow* interno caso MALVYR 9 use apenas ANativeWindow*). */
int32_t SkyRecomD3D9SetSDLWindow(void* sdl_window);

/* Opções de profiling/perf do D3D9 (pode ser no-op seguro). */
void D3DPERF_SetOptions(uint32_t dwOptions);

/* === RECOMENDADOS (carregados via dlsym pelo skyrecom_android_host.c) === */

/* Suporte a drivers Vulkan customizados (libadrenotools):
 * O host chama ANTES de Direct3DCreate9() passando o handle dlopen do libvulkan
 * customizado (ou NULL para usar libvulkan.so do sistema). */
void  SkyRecomD3D9SetVulkanLibrary(void* dl_handle);
void* SkyRecomD3D9GetVulkanLibrary(void);

/* Progresso em tempo real da compilação de shaders/pipelines:
 * Alimenta o indicador nórdico in-game e o futuro pré-compilador no Launcher! */
void SkyRecomD3D9GetShaderCacheProgress(
    uint32_t* out_compiled,
    uint32_t* out_queued,
    uint32_t* out_total,
    uint32_t* out_busy
);

/* Controle ao vivo de pós-processamento zero-pass (In-Game Settings Drawer):
 * sharpen_pct: 0..100 (0 = desligado)
 * color_profile: 0 = off, 1 = natural, 2 = vivid, 3 = cool */
void SkyRecomD3D9SetPostFx(int32_t sharpen_pct, int32_t color_profile);

#ifdef __cplusplus
}
#endif
```

### 2.3 Variáveis de ambiente e chaves de configuração já enviadas pelo SKYRECOM
Antes de invocar `Direct3DCreate9`, o host Android e o `launcher_config.c` definem:
- `DXVK_CONFIG_FILE`: caminho de `.../SKYRECOM/Recomp/dxvk.conf`
- `DXVK_STATE_CACHE_PATH`: pasta para cache de shaders/pipelines (`dxvk_state` para driver do sistema; `dxvk_state_custom` para driver customizado)
- `DXVK_BCN_CACHE_PATH`: pasta rápida em armazenamento interno (`getCacheDir()/dxvk_bcn`) para cache de texturas transcodificadas
- `DXVK_BCN_CACHE_BUDGET_MB`: orçamento em MB (em transição para modo sem limitador — tratar `0` como **ilimitado / crescimento sob demanda**, nunca como desabilitado!)
- `DXVK_SHADER_COMPILATION_METHOD`: `"dyasync"` (padrão) ou `"none"` (safe-mode de drivers customizados)

Chaves gravadas em `dxvk.conf` que o MALVYR 9 pode ler diretamente (ou mapear para seu próprio config):
- `d3d9.presentInterval` (`0` = VSync Off, `1` = VSync On)
- `d3d9.maxFrameRate` (**sempre `0`** — ver seção 3.2!)
- `d3d9.samplerAnisotropy` (`-1` = controle do app, ou `2/4/8/16`)
- `d3d9.evictManagedOnUnlock` (`True`)
- `d3d9.maxAvailableMemory` (limite de VRAM reportada ao Skyrim em MB, ex.: `1024..2560`)
- `dxvk.enableStateCache` (`True`)
- `dxvk.postSharpen` (`0..100`) e `dxvk.postColorProfile` (`off` / `natural` / `vivid` / `cool`)

---

## 3. O que o `d3d9_bridge.c` já faz + Peculiaridades Reais do Skyrim LE

### 3.1 Não duplicar trabalho que o `d3d9_bridge.c` já eliminou
O `d3d9_bridge.c` já mantém um **State Cache L1** com comparação NEON 128-bit antes de cruzar a fronteira do backend:
- Filtra redundâncias de `SetSamplerState` (**~93% de hit rate** no Skyrim!), `SetRenderState`, `SetTexture`, `SetStreamSource`, `SetIndices`, `SetVertexShader`, `SetPixelShader`, `SetVertexShaderConstantF` e `SetPixelShaderConstantF` (enviando apenas a sub-faixa `[first_dirty .. last_dirty]`).
- **Implicação para o MALVYR 9:** o que chega nas funções `Set*` quase sempre mudou de fato — evite refazer `memcmp` gigante ou hashing criptográfico redundante na thread chamadora.

### 3.2 Regras críticas descobertas no Skyrim LE (`TESV.exe`)
1. **NÃO implemente FPS limiter próprio baseado em `sleep`:** o Launcher força `d3d9.maxFrameRate = 0` e o `d3d9_bridge.c` aplica pacing exato por deadline absoluto (`CLOCK_MONOTONIC`). Limitadores por `nanosleep` no renderizador sofrem timer slack no kernel Android e derrubam 60 FPS para ~53 FPS. Honre apenas `PresentationInterval` (`IMMEDIATE`/`MAILBOX` vs `FIFO`).
2. **Suporte obrigatório a FourCCs do Skyrim em `CheckDeviceFormat` / `CreateTexture`:**
   - **`INTZ`** (`MAKEFOURCC('I','N','T','Z')`) e/ou **`DF24`**: essenciais para amostragem do depth buffer (água, neblina, sombras, efeitos de refração).
   - **`NULL`** (`MAKEFOURCC('N','U','L','L')`): render target dummy usado no pass de shadow map (somente profundidade, zero banda de cor!).
   - **`DXT1` / `DXT3` / `DXT5`**: formato majoritário de todas as texturas do jogo e mods (delegado ao novo BCn/ASTC/ETC2 layer).
   - **Render targets HDR e utilitários:** `A16B16G16R16F`, `R32F`, `G16R16F`, `A8R8G8B8`, `X8R8G8B8`, `R5G6B5`, `A8L8`, `L8`, `A8`, `D24S8`.
3. **Mipmaps e `MaxTex`:** `TESV.exe` (`0x00C7365A`) rejeita texturas sem mipmaps e faz fallback silencioso para `pDefaultNormalMap` 16×16 (bug clássico de mãos/mods!). O `d3d9_bridge.c` já gera cadeias completas de mipmaps em CPU no `D3DXCreateTextureFromFileInMemory` e aplica `MaxTex`, mas `CreateTexture(..., Levels=0, D3DUSAGE_AUTOGENMIPMAP, ...)` e `GenerateMipSubLevels()` também devem ser suportados corretamente no MALVYR 9.
4. **Shadow Maps mesmo com sombras desligadas:** `TESV.exe` (`0x00C6DF76`) sempre aloca a textura de shadow map (mínimo 128×128). `d3d9.lenientClear = True` ajuda em clears parciais/mismatched de RT/DS.
5. **Alpha Test (`D3DRS_ALPHATESTENABLE`, `ALPHAFUNC`, `ALPHAREF`):** usado extensivamente em vegetação, árvores, cabelos (`SGHairPack`) e grades. No Vulkan, emular via `OpKill`/`discard` (ou specialization constant booleana por pipeline para não penalizar shaders opacos!).
6. **Thread-safety de criação/upload de recursos:** `Draw*` e `Present` vêm da thread `Main`, mas o Creation Engine faz streaming de texturas/malhas (`CreateTexture`, `LockRect`, `UnlockRect`, `CreateVertexBuffer`, `Release`) em threads auxiliares de I/O. Proteja criação/upload com lock fino **separado** do caminho quente de renderização da `Main`.
7. **Swapchain robusto em rotação/background:** tratar `VK_ERROR_OUT_OF_DATE_KHR` e `VK_SUBOPTIMAL_KHR` com recriação limpa e retry seguro (sem abortar com `Failed to recreate swap chain` ao alternar foco ou abrir drawer).
8. **Escalonamento BackBuffer → Tela Física:** o jogo roda frequentemente em resolução interna menor (ex.: `1280x720`, `1440x648`) sobre uma `ANativeWindow` Full HD+ (ex.: `2712x1220`). O `Present()` deve escalar diretamente para o swapchain respeitando `StretchToScreen` (ou letterbox) em um único blit/quad final.

---

## 4. Otimizações Prioritárias Baseadas em Profiling Real (`simpleperf` no MT6897 / Mali-G615)

Abaixo estão os **gargalos reais medidos** na cena mais pesada do jogo (**Markarth** — cachoeiras, roda d'água, dezenas de arquiteturas Dwemer, guardas, ~48–50 FPS atuais no MT6897):

- **Perfil atual da CPU em Markarth (`4.376` amostras `simpleperf`, 0 perdidas):**
  - `Main` (Render): **25–28%** do app (**76–85%** de 1 núcleo big @ 2,2–2,3 GHz — **caminho crítico do FPS!**)
  - Dentro da `Main`, o renderizador atual (`libskyrecom_dxvk_d3d9.so`) consome **`10,3–12,5%`**!
  - Thread `dxvk-cs` (gravação Vulkan): **`9,8–10,6%`** do app (**26–37%** de 1 núcleo big).
  - Memória do processo inteiro: `TOTAL PSS ≈ 1,24 GB` (`Graphics ≈ 617 MB`).

### 4.1 Eliminar o desperdício #1 que encontramos no DXVK: **ZERO SHA-1 no caminho quente!**
- **Achado real do `simpleperf` em Markarth parado (cache quente):**
  - `SHA1Transform` (**10,37%**) + `SHA1Pad` (**3,24%**) + `SHA1Final` (**0,43%**) = **`14,04%` de toda a thread `dxvk-cs`** queimando CPU calculando SHA-1 em runtime!
- **Diretriz para o MALVYR 9:**
  - Atribuir **IDs inteiros densos (32/64 bits)** a cada shader, vertex declaration, renderpass e textura na criação (`Create*`).
  - Lookup de pipeline gráfico e descriptor set deve usar chave compacta + **hash de poucos ciclos** (Wyhash / XXH3 / ARMv8 CRC32 `__crc32cd`) — **nunca SHA-1 por draw call**.

### 4.2 Cortar drasticamente o custo CPU na thread `Main` (`Set*` / `Bind*` / `UploadConstantSet`)
No `simpleperf` da `Main` em Markarth, os maiores custos dentro do renderizador foram:
- `SetIndices` + `BindIndices` (**2,77%**)
- `SetStreamSource` + `BindVertexBuffer` (**2,44%**)
- `SetStateTexture` + `BindTexture` (**1,79%**)
- `UploadConstantSet` VS+PS + `DxvkBuffer::allocSlice` (**2,11%**)
- `BindFramebuffer` (**0,57%**)

**Como o MALVYR 9 pode bater isso com folga:**
1. **Constant Buffer Ring Allocator (bump-pointer per-frame, zero `allocSlice`):**
   - Skyrim atualiza constantes VS (`c0..c255`, matrizes/skinning) e PS (`c0..c223`, luzes/materiais) milhares de vezes por frame.
   - Mantenha um ring buffer `HOST_VISIBLE | HOST_COHERENT` mapeado persistentemente por frame em voo (ex.: 4–8 MB em 2–3 frames-in-flight) e suba apenas o bloco necessário via **dynamic UBO offset** (`vkCmdBindDescriptorSets(..., dynamicOffsets)`) ou **Push Constants** (128 B para matrizes pequenas / flags), com zero alocação e zero `vkUpdateDescriptorSets` por draw!
2. **State Tracking por Bitmasks sujas (Lazy Commit no `Draw*`):**
   - `SetStreamSource`, `SetIndices`, `SetTexture`, `SetVertexShader`, `SetPixelShader`, `SetRenderState` devem apenas gravar no estado local (1–2 escritas em struct em L1 + setar 1 bit em `uint64_t dirty_mask`) e retornar imediatamente — **sem lock, sem `AddRef`/`Release` atômico no caminho quente, sem criar comandos individuais para cada `Set*`**.
   - Somente no `DrawIndexedPrimitive` / `DrawPrimitive`, fazer flush do delta marcado por `dirty_mask`.
3. **Descriptor Caching enxuto (ou `VK_KHR_push_descriptor` se disponível no driver Mali):**
   - Evitar recriar/reescrever descriptor sets inteiros quando apenas a textura difusa (`stage 0`) mudou; manter pool/cache LRU pequeno de descriptor sets de texturas por combinação de `imageView + sampler` (hash O(1) sem alocação).
4. **Dynamic Buffers (`D3DLOCK_DISCARD` / `D3DLOCK_NOOVERWRITE`):**
   - Skyrim usa VBs/IBs dinâmicos para partículas, UI/Scaleform, texto e água. Mapear `D3DLOCK_DISCARD` direto para sub-alocação bump-pointer num ring buffer de vértices/índices por frame (zero espera de GPU, zero criação de `VkBuffer`!).

### 4.3 Otimizações Específicas para Arquitetura TBDR da ARM Mali (Bifrost G52 & Valhall G615)
GPUs Mali são **Tile-Based Deferred Renderers (TBDR)** — otimizações pensadas para desktop (IMR) desperdiçam muita banda e aquecem o SoC na Mali:
1. **`RenderPass` sem splits desnecessários (regra #1 em Mali):**
   - **Nunca** misturar uploads de staging (`vkCmdCopyBufferToImage` / `vkCmdCopyBuffer`) no meio de um `RenderPass` ativo. Acumule transferências em um command buffer de pré-pass (ou antes do `vkCmdBeginRenderPass`) para evitar quebras `EndRenderPass (STORE) → Copy → BeginRenderPass (LOAD)` que forçam flush de todos os tiles para a RAM!
2. **`LoadOp` e `StoreOp` mínimos (`DONT_CARE` sempre que válido):**
   - Se o Skyrim chama `Clear()` no RT ou Depth antes de desenhar: usar `VK_ATTACHMENT_LOAD_OP_CLEAR` diretamente no `RenderPass` em vez de `vkCmdClearAttachments` no meio do pass!
   - Para Depth/Stencil que **não** será amostrado depois (não-`INTZ`): usar `VK_ATTACHMENT_STORE_OP_DONT_CARE` (economiza toda a escrita do Z-buffer na DRAM!).
   - Para attachments puramente temporários: tentar `VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT` + `VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT` (fica 100% na SRAM on-chip dos tiles da Mali!).
3. **Otimização de Shaders para Valhall/Bifrost (`RelaxedPrecision` / FP16):**
   - Valhall (Mali-G615) executa FP16 com até **2× o throughput** de FP32 e metade da pressão de registradores.
   - Onde a semântica D3D9 permitir com segurança (ex.: cores LDR, saída de pixel shader LDR, pós-processamento, constantes de cor/neblina, UVs de curta precisão), emitir `Decorate RelaxedPrecision` no SPIR-V (mantendo FP32 estrito para posições, matrizes WVP, profundidade/sombras e coordenadas de mundo!).
4. **Zero `vkCmdWriteTimestamp` em produção:**
   - Só emitir queries de timestamp quando HUD/telemetria explícita estiver ligada (em Mali, timestamp queries aumentam overhead do driver e podem inibir fusão de trabalho).
5. **Consciência de CPU/Scheduling no Android (não disputar core com a `Main`):**
   - No MT6897, o Skyrim já ocupa **3 cores pesados** (`Main` + 2 Workers) + 1 núcleo LITTLE para AAudio.
   - Se o MALVYR 9 usar uma thread separada de gravação Vulkan (`cs-thread`), mantê-la ultraleve (ou oferecer opção de gravação síncrona/direta se o custo por draw for mínimo) para evitar contenção de core com `Main` (que hoje causa quedas de 60 → 48–50 FPS quando `Main` e `dxvk-cs` caem no mesmo núcleo!).
   - Threads de compilação assíncrona de shaders devem rodar com `nice +4` a `+10` e no máximo `2–4` workers (para não roubar núcleos da `Main` nem disparar aquecimento).

### 4.4 Prioridade Absoluta de RAM, Cache e Integração com o Novo BCn Layer
O processo atual do Skyrim + mods roda com `TOTAL PSS ≈ 1,24 GB` (`Graphics ≈ 617 MB`) em celulares de 6–8 GB. O MALVYR 9 deve manter **RAM igual ou menor**:
1. **Eviction imediata de `D3DPOOL_MANAGED`:** assim que os mips forem enviados para a `VkImage`, descartar o espelho de RAM CPU (`d3d9.evictManagedOnUnlock = True`), reconstruindo apenas se o jogo realmente der `LockRect` de leitura (raríssimo no Skyrim).
2. **Alocador Vulkan enxuto:** blocos de memória moderados (16–32 MB), liberando blocos vazios em trocas de área/load save; sem pools gigantes ociosos.
3. **Integração limpa com o novo substituto do BCn Layer:**
   - Desacoplar o transcodificador/decodificador BCn→ASTC/ETC2 (ou BCn nativo quando `textureCompressionBC` existir) atrás de uma interface de upload de textura limpa (`format`, `w`, `h`, `mip`, `src_bytes` → `dst_vk_format`, `dst_bytes`).
   - **Nunca** reter cópia RGBA8 descomprimida na RAM quando a textura já foi convertida para ASTC/ETC2 na GPU.
   - Suportar cache de disco opcional em `DXVK_BCN_CACHE_PATH` (com `DXVK_BCN_CACHE_BUDGET_MB = 0` significando crescimento livre sob demanda).
4. **Pipeline Cache + State Cache pronto para o Pré-compilador Nórdico do Launcher:**
   - Persistir `VkPipelineCache` binário por driver em `DXVK_STATE_CACHE_PATH` (`malvyr9_vk_pipeline.bin` ou `skyrecom_vk_pipeline.bin`) + lista driver-independente das tuplas `(VS, PS, VertexDecl, RenderPassKey, Blend/Depth/RasterState)` encontradas.
   - Expor `SkyRecomD3D9GetShaderCacheProgress(compiled, queued, total, busy)` para que o Launcher possa pré-compilar todos os pipelines conhecidos com barra de progresso nórdica antes de iniciar o jogo (e recompilar tudo de uma vez após troca de driver).
5. **Pós-processamento Zero-Pass no `Present()`:**
   - Implementar `SkyRecomD3D9SetPostFx(sharpen_pct, color_profile)` dentro do mesmo shader de blit/present final (`BackBuffer → Swapchain`), garantindo **0 pass extra** e **0 banda extra** na Mali.

---

## 5. Plano de Integração e Critérios de Aceitação no SKYRECOM LE

A integração do MALVYR 9 no port foi pensada para acontecer de forma **incremental e A/B comparável**, sem nunca quebrar o DXVK Sarek:

### Etapas de integração no `SKYRECOM LE EXP`
1. **Fase M0 — Smoke ABI & ELF:**
   - Entregar `libmalvyr9_d3d9.so` (`arm64-v8a`, `16 KiB align=True`, `TEXTREL=False`, `0 privacy leaks`, `-mno-outline-atomics`).
   - Exportar os 4 símbolos obrigatórios + 4 recomendados da Seção 2.2.
   - Passar o teste de smoke headless (`Direct3DCreate9` → `GetAdapterCount` → `GetAdapterIdentifier` → `CreateDevice` → `Clear` → `Present`).
2. **Fase M1 — Menu, Save Load e Conformidade Visual:**
   - Menu principal + UI Scaleform (SkyUI) + Load Save sem crash ou leak de wrappers.
   - Verificar visualmente: **mãos/normais** (mipmaps corretos), **água/reflexões** (`INTZ`), **sombras** (`NULL` RT + depth sampling), **vegetação/cabelos** (alpha-test), **HDR/bloom** (`A16B16G16R16F`), **sharpening/perfis de cor** ao vivo.
3. **Fase M2 — Benchmark A/B contra Build Congelada em Markarth (MT6897 / Mali-G615):**
   - Baseline congelado atual (`2026-12-06_onda5_neon_aaudio_60fps_markarth50fps`):
     - Cena leve: **60 FPS cravados**
     - Markarth pesada: **48,4–50,3 FPS** (`Main` render DXVK = `10,3%`, `dxvk-cs` = `9,8%`, `Graphics PSS` = `617 MB`)
   - **Metas objetivas do MALVYR 9 para promoção:**
     - Overhead do renderizador dentro da thread `Main` **< 7%** (vs 10,3–12,5% no DXVK)
     - Overhead da thread de gravação Vulkan **< 6%** (vs 9,8–10,6% no DXVK, com **0% de SHA-1**!)
     - `Graphics PSS` **≤ 620 MB** (estável após múltiplos loads/trocas de célula)
     - **≥ 55–60 FPS** em Markarth com **temperatura igual ou menor** (sem depender de ADPF / overclock forçado) e **zero shader stutter** após aquecimento do cache.

---

*Documento de orientação mantido dentro de `<WORKSPACE>\project\docs\MALVYR9-INTEGRATION-GUIDE.md`. Para conectar o MALVYR 9 ao `d3d9_bridge.c`, basta ativar o ramo `GRAPHICS_BACKEND_MALVYR_9` em `skyrecom_graphics_init()` (ou testar em modo drop-in imediato).*
