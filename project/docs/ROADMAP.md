# SKYRECOM LE — Roadmap de Marcos Oficiais

## Marcos Concluídos e Congelados

### **SKYRECOM LE 0.1b** (Congelada — `project/audit/runtime/release_0_1b_frozen/`)
- Primeira build jogável completa no POCO X6 Pro (Dimensity 8300-Ultra / Mali-G615 MC6 / Vulkan 1.1).
- Renderização 3D real via DXVK Sarek Native + SDL3, áudio/diálogos via FAudio + F3DAudio + LGPL WMAv2, controles físicos/virtuais e carregamento de saves validado (correção do crash por corrupção de pilha/save).
- Guardian Checkpoint `18/18 PASS`, backup imutável preservado.

### **SKYRECOM LE 0.2b** (Congelada — `project/audit/runtime/release_0_2b_frozen/`)
Consolida três missões validadas ao vivo no POCO X6 Pro:
1. **OPT-01:** Afinidade seletiva de threads (desbloqueio do Prime `cpu7`), eliminação de `__emutls_get_address` (`TPIDR_EL0`), cache lock-free 64-bit no dispatcher, state cache spec-safe na ponte D3D9 (**57,4% hit / 67,58M chamadas eliminadas**) e `WaitForMultipleObjects` orientado a eventos (workers ociosos `13,6% → 0,0%` CPU).
2. **OPT-02:** Rebuild completo dos 7.063 objetos AOT (`-DRECOMP_NO_ICALL_TRACE`, `skyrecom_resolve_fast` unificado, `TPIDR_EL0` inline sem GOT, `_mem_base` local em `x20`) — redução de **-15,88 MB** em `libTESV.so` e salto de **20,96 → 27,00 FPS (+28,8%)** na Ponte de Riften (`p50: 50 → 33 ms`, `GPU: 43–44% → 55–56%`).
3. **BINK-AOT:** Suporte condicional clean-room a vídeos Bink via `libskyrecom_bink_aot.so` (`538` funções, `0` bytes proprietários no APK, `.rdata`/`.data` mapeadas em runtime de `<GAME_ROOT>/binkw32.dll`, áudio dedicado em FAudio via `waveOut*`, auto-skip automático quando ausente e toggle no Launcher).
- Validação diferencial `0 MISMATCH` (TESV canônica + M07 + BINK-AOT) e **Guardian Checkpoint `18/18 PASS`**.

---

## Próxima Etapa

### **OPT-03 — Profiling `simpleperf` na Thread `Main` (Alvo: 30+ FPS Constantes em Áreas Pesadas)**
- Coletar perfil de amostragem de ciclos/instruções (`simpleperf`) na thread `Main` e nos 2 workers paralelos na Ponte de Riften / Whiterun.
- Atacar os maiores consumidores reais em ARM64 (hot AOT functions, trampolins Win32/D3D9 remanescentes e stalls de cache/memória) mantendo intacta a semântica x86, a física original e a compatibilidade com Vulkan 1.1.
