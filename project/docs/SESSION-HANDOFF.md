# SKYRECOM LE — Compact Session Handoff (OPT-04 + FIXES AF/LOAD/ASYNC/ULTRAWIDE/BINK)

**Last Updated:** 2026-11-28 23:36 (-03:00)  
**Active Validated Milestone:** **OPT-04-FIXES** (`project/audit/runtime/opt04_after_profile.json`, `project/audit/runtime/opt04_simpleperf_main.txt`)  
**Frozen Rollbacks Preserved Intact:**
- **SKYRECOM LE 0.2b:** `project/audit/runtime/release_0_2b_frozen/RELEASE_0_2B_MANIFEST.json`
- **SKYRECOM LE 0.1b:** `project/audit/runtime/release_0_1b_frozen/RELEASE_0_1B_MANIFEST.json`
- **ASTRA-01:** `project/audit/runtime/astra01_rollback/`
**Target Device Validated:** POCO X6 Pro (`<ANDROID_DEVICE_SERIAL>`, Dimensity 8300-Ultra, Mali-G615 MC6, `2712x1220@60Hz`, Vulkan 1.1)  
**Canonical Device Game Root:** `/storage/emulated/0/Games/Ports/The Elder Scrolls V Skyrim - Legendary Edition`

---

## Entregas Consolidadas na **OPT-04** + **Launcher Fullscreen/LOAD**
1. **Profiling Real Pós-OPT-03 (`simpleperf`, `opt04_simpleperf_main.txt`):**
   - Capturado no **Mercado de Riften** (`~1.987–2.036` draw calls/frame, cena 100% CPU-bound com GPU em `68%`, `Main` em `79,8%`, `128.717` amostras totais, `39.225` na `Main` TID `14338`).
   - Revelou contenção global de `pthread_mutex_lock/unlock` (`1,38%`) + `skyrecom_memory_is_readable` (`0,55%`) = **`1,93%`** em `memory.c`, `skyrecom_interlocked_increment/decrement` (`1,21%`), `recomp_cond_cf` out-of-line (`0,59%`), `dev_SetStreamSource`/`dev_SetIndices` (`1,33%`) e `12.274` misses/frame de `skyrecom_resolve_fast`.
2. **Otimizações Cirúrgicas Aplicadas (`7.063` AOT + Runtime + Bink AOT):**
   - **PIC Lock-Free de 2 Slots (`recomp_types.h`):** 2 slots atômicos de 64 bits (`_ic_s0`/`_ic_s1`) por callsite em `RECOMP_ICALL`/`RECOMP_ITAIL`, elevando a taxa de acerto para **`97,43%`** (`5.887,8` lookups/frame vs. `12.274,4` na OPT-03 = **`-52,0%` misses**).
   - **Flush Preguiçoso x87 + `recomp_cond_cf` Force-Inlined (`recomp_types.h`):** zero flush quando `_xk == 0` e constant-folding completo de `cc` em `recomp_cond_cf` (`0` warnings, `0` UB).
   - **Tabela Lock-Free O(1) de Permissões por Página de 4 KiB (`memory.c`):** elimina `pthread_mutex_lock` + scan linear O(N) em `skyrecom_memory_is_readable`/`writable`.
   - **`Interlocked*` Inline (`win32_imports.c`) & Guest-VA Fast-Hit (`d3d9_bridge.c`):** remove chamadas externas em `Interlocked*` e pula `unwrap_native()` em cache hits de `SetTexture`/`SetStreamSource`/`SetIndices` (`57,9%` hit rate).
   - **Sincronia de Sombras & Cache DXVK (`launcher_config.c`):** sincroniza `iShadowMapResolutionSecondary` e `Skyrim.ini` `iShadowMapResolutionPrimary` + fixa `dxvk.enableStateCache = True`, `dxvk.numCompilerThreads = 4` e teto `60 FPS` (`fMaxTime` preservado).
3. **Launcher Android Tela Cheia + Submenus + LOAD (`.ess`) + AF 16x + Resolução Customizada:**
   - Layout horizontal imersivo em tela cheia com logo **SKYRECOM MALI** transparente à esquerda e botões **JOGAR**, **LOAD (N)**, **OPÇÕES** e **DATA FILES** à direita sobre fundo das montanhas.
   - Submenu **LOAD** com parser binário `.ess` (`EssSaveParser.java`) lendo apenas o cabeçalho + thumbnail RGB24 (`320x200`) e injeção *one-shot* em memória de `sStartingConsoleCommand=load "<save>"` no `vfs.c` (sem alterar `Skyrim.ini` em disco).
   - **Filtro AF até 16x** (`iMaxAnisotropy` + `d3d9.samplerAnisotropy`) e **Resolução Customizada (`W x H`)** em `Opções`.
4. **Resultado Real no POCO X6 Pro (Mercado de Riften, ~1.840–1.900 draws/frame):**
   - **FPS:** `37,60 → 38,55 FPS` (SF) | `37,06 → 38,19 FPS` (HB) | HUD `38,4–39,5 FPS` **mesmo sob throttling térmico/bateria a 3% (`34→35 °C`, `cpu4..7 = 2100–2300 MHz`, -15% a -20% de clock vs. OPT-03)** (~`45,3 FPS` normalizado a 2700 MHz).
   - **Estabilidade de Frametime:** **`p99: 66 → 33 ms`**, **zero spikes de shader** (`max 36,4–36,9 ms` vs. `358,3 ms` na OPT-03; `99,15%` dos frames em 16–33 ms).
   - **CPU `Main`:** `79,8% → 75,4%` (`-4,4 p.p.`), **`dxvk-cs`: `28,8% → 25,7%`**, **GPU:** `68% → 76–80%`, **`are_traps.jsonl = 0 B`**.

---

## Inventário Atual Validado (**OPT-04-FIXES**)
- **Correções pós-OPT-04 aplicadas e certificadas:**
  1. **AF persistente (`MainActivity.java` + `launcher_config.c`):** corrigido disparo assíncrono de `spQuality.onItemSelected()` que sobrescrevia AF/sombras ao reabrir o Launcher; `d3d9.samplerAnisotropy = -1` quando AF=Off (`2/4/8/16` quando ligado).
  2. **LOAD direto nativo (`vfs.c` + `d3d9_bridge.c`):** Skyrim LE 1.9.32.0 não implementa `sStartingConsoleCommand` (recurso de FO4/SE); substituído por disparo one-shot nativo de `BGSSaveLoadManager::Load` (`sub_00695940` + `sub_006821C0` via `0x01B2E3A8`) na thread `Main` logo após o `MainMenu` enumerar `Saves/*.ess`.
  3. **DXVK Async Shaders (`launcher_config.c` + `MainActivity.java`):** checkbox **DXVK Async Shaders** (ligado por padrão) gravando `dxvk.shaderCompilationMethod = async` e `dxvk.numShaderCompilerThreads = 4` no `dxvk.conf`.
  4. **Ultrawide escalável (`launcher_config.c` + `MainActivity.java` + `window.c`):** presets `360p..1080p` agora respeitam `Tela Cheia Nativa (Ultrawide)` (ex.: `1200x540`, `1600x720` em 20:9 em vez de forçar `2712x1220` = 3,6× pixels), com rótulos dinâmicos e `GetSystemMetrics` sincronizado.
  5. **Bink áudio sem picotes (`audio.c`):** pré-buffer de ~120 ms (3 chunks) antes de `FAudioSourceVoice_Start`, zero `malloc`/`free` em `wo_cb_buf_end` (buffers reutilizáveis), `WAVEOUT_MAX_QUEUED = 64` e `MasteringVoice` a 48 kHz nativo do Android.
- **`TESV.exe.unpacked.exe`:** intacto (`d97eb0cc0ceef0923d2234d42b382c0d033853356528b271bc043542b1f5e605`)
- **`tools/pcrecomp`:** limpo no commit `7c07a0b42059b6dc4313d9b4ebded6f7a72db8f3`
- **`skyrecom-le-m08-integration.apk`:** `159,886,001 B`, SHA-256 `35c69130bc3e945ed480236889155f64b168efec18ea798cdd22ed42aa40fcae`
- **`libTESV.so`:** `130,891,888 B`, SHA-256 `a2516123f7a67acc28eedab069145a8b7434f476db902090f330fc1778135091` (`83,043` funcs, `16 KiB`, `0 TEXTREL`)
- **`libskyrecom_bink_aot.so`:** `1,321,496 B`, SHA-256 `762039dfaeea6aa8b7ad35e0f4f7f2982026082919daafe95dcb730b1037d430` (`538` funcs, `16 KiB`, `0 TEXTREL`)
- **`libskyrecom_m08_host.so`:** `47,568 B`, SHA-256 `d81a85a93a0cd66f76db655b721c0ef8bbc3eda6c983e0662cc391b33d29aa65`
- **Validações:** Host `14/14 PASS`, Astra `6/6 PASS`, Diferencial Canônico `6/6 mutações + 26 PASS / 0 MISMATCH`, M07 `58 PASS / 0 MISMATCH`, BINK-AOT `36 PASS / 0 MISMATCH`, **Guardian Checkpoint `18/18 PASS (promotion_allowed=True)`**.
