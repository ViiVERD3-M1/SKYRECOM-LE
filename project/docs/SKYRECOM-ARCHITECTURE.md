# SKYRECOM LE — Official Consolidated Architecture Specification

**Document ID:** SKYRECOM-ARCH-001  
**Mission:** M05-C (Architectural Consolidation, Semantic Integrity & Definitive Foundation Cleanup)  
**Date:** 2026-11-24  
**Status:** Active Official Architecture Baseline  

---

## 1. Preserved Baseline & Verified Hashes

Before any modification under Mission M05-C, the workspace baseline was verified and preserved:

| Artifact | Path | Size (Bytes) | SHA-256 |
| :--- | :--- | ---: | :--- |
| Original Guest PE (Read-Only) | `The Elder Scrolls V Skyrim - Legendary Edition/TESV.exe.unpacked.exe` | 17,462,064 | `d97eb0cc0ceef0923d2234d42b382c0d033853356528b271bc043542b1f5e605` |
| Baseline Shared Library | `project/recomp/link/libTESV.so` | 141,064,056 | `7c028fedc7dbe69ec15ed8319f716ad1789da8a7e45db3d306fc35c7adc95c26` |
| Upstream PCRecomp | `tools/pcrecomp` | Git HEAD `7c07a0b` | Clean working copy (0 local diffs) |
| Duplicate Header (Headers) | `project/recomp/generated/headers/recomp_funcs.h` | 2,417,626 | `34e313f467bee37b...` |
| Duplicate Header (Pilot) | `project/recomp/generated/pilot/recomp_funcs.h` | 2,417,626 | Identical to `headers/recomp_funcs.h` |

Baseline structural counts verified directly from `libTESV.so`:
- **69,493** guest functions in `.symtab` (`69,443` `STB_GLOBAL` + `50` `STB_LOCAL` originating from 5 chunks compiled with `-fvisibility=hidden`).
- **6,923** linked AArch64 objects (`6,913` guest AOT objects + `10` runtime Win32 HLE objects).
- **400** batch-recovered functions in `recomp_batch_recovered.c` / `.o` (10,919 CRT roots, 12,745 visited vertices, 20,561 direct edges).
- **ELF64 AArch64**, zero `TEXTREL`, 16 KiB segment alignment (`0x4000`), `--no-undefined`.

---

## 2. Inventory of Existing Architecture & Confirmed Defects

Every finding from Independent Audit M05-FINAL was verified directly against workspace source files and binaries:

### 2.1 Native AOT Dispatcher (`project/runtime/src/dispatcher.c`)
- **Confirmed Defect:** `skyrecom_dispatcher_init()` is an empty stub (`return 0;`). Zero guest functions are registered natively (`s_func_count == 0`).
- **Confirmed Defect:** `project/scripts/run_controlled_winmain.py` hooks `recomp_lookup_manual` in Unicorn and resolves every indirect call via a Python dictionary extracted from ELF `.symtab`/`.dynsym`.
- **Confirmed Defect:** `recomp_lookup()` lazily calls `qsort()` without synchronization (not thread-safe); `recomp_lookup_import()` performs an O(N) linear scan; `recomp_lookup_manual()` contains a hardcoded override for `0x00F56723`.
- **Confirmed Defect:** 50 guest functions are `STB_LOCAL` in `libTESV.so` (absent from `.dynsym`), though they remain `STB_GLOBAL + STV_HIDDEN` in their `.o` files.

### 2.2 Flow Integrity & Fail-Fast (`tools/pcrecomp/runtime/recomp32/recomp_types.h`, `run_controlled_winmain.py`)
- **Confirmed Defect:** In upstream `recomp_types.h`, `RECOMP_ITAIL` calls `RECOMP_RESOLVE_SITE(_va)` **before** checking `if (_va == RECOMP_RETADDR)`. Any fail-fast resolution breaks legitimate returns jumping to `RECOMP_RETADDR` (`0xDEAD0000`).
- **Confirmed Defect:** On unresolved indirect call, `RECOMP_ICALL_P` prints a warning, forces `eax = 0`, and continues silently. `RECOMP_ITAIL` prints via `recomp_itail_miss` and returns silently.
- **Confirmed Defect:** In `run_controlled_winmain.py`, `on_lookup_manual` and `on_fail_fast` raise Python `RuntimeError` inside Unicorn C callbacks without calling `uc.emu_stop()`, risking swallowed exceptions or continued emulation.

### 2.3 Validation Infrastructure (`differential_m04f.py`, `isolated_regressions_astra.py`)
- **Confirmed Defect:** `differential_m04f.py` **only executes x86** (Unicorn `UC_ARCH_X86`) for up to 50 instructions and never loads `libTESV.so` or executes ARM64 code; any moving EIP or INT3 was marked `PASS` (invalidating the prior 37/128 "PASS" figures as differential equivalence).
- **Confirmed Defect:** `isolated_regressions_astra.py` tests 3, 4, and 6 were weakened:
  - Test 3 only parses PE headers in Python; never executes static PE TLS setup or `sub_00FC5020` in ARM64.
  - Test 4 only checks `.symtab` symbol presence; never executes recovered CRT callbacks.
  - Test 6 only calls `bridge_MultiByteToWideChar` with `cchWc = 0` (size query), not real conversion or host-service isolation.

### 2.4 Memory, Heap & PE Loader (`memory.c`, `pe_loader.c`, `win32_imports.c`, `run_controlled_winmain.py`)
- **Confirmed Defect:** `memory.c` uses a function-local `static uint32_t s_dynamic_alloc_cursor` never reset on cleanup, performs no overlap/collision checks, does not distinguish `MEM_RESERVE` vs `MEM_COMMIT`, does not guard the NULL page (`0x00000000..0x0000FFFF`), has no mutex protection, leaks committed byte accounting on `MEM_RELEASE`, and hardcodes `*lpflOldProtect = PAGE_READWRITE` in `skyrecom_virtual_protect()`.
- **Confirmed Defect:** `pe_loader.c` maps the entire PE image (`0x00400000`, 26 MB) as `PAGE_EXECUTE_READWRITE` instead of enforcing per-section protections.
- **Confirmed Defect:** `run_controlled_winmain.py` maps all memory regions as `UC_PROT_ALL` (RWX), including guest address `0x00000000` (NULL page).
- **Confirmed Defect:** `win32_imports.c` implements a duplicate naive heap tracker (`s_heap_tracker[32768]`) with `bridge_HeapCreate` always returning `0x10000000`, `bridge_HeapFree` returning `TRUE` on unknown pointers, `bridge_HeapReAlloc` failing to preserve Win32 edge cases (`lpMem == NULL`, `HEAP_REALLOC_IN_PLACE_ONLY`, invalid heap), and `bridge_HeapDestroy` never registered.

### 2.5 Threads, TLS, TEB & Synchronization (`cpu_state.c`, `tls.c`, `sync.c`, `win32_imports.c`)
- **Confirmed Defect:** `bridge_CreateThread` returns a fake handle `0x1001` and fake thread ID `0x2001` without creating any thread (invoked 7 times during CRT/constructors).
- **Confirmed Defect:** Static PE TLS is not initialized by `tls.c` (`ThreadLocalStoragePointer` stays 0); it was patched only in Python inside `run_controlled_winmain.py`.
- **Confirmed Defect:** `g_fs_base` and all CPU registers are single process-wide globals without per-thread context save/restore or thread-local TEB lookup.
- **Confirmed Defect:** `sync.c` truncates `pthread_self()` to `uint32_t` for `CRITICAL_SECTION.OwningThread` (and fails to compile cleanly on Windows for CS without platform abstraction); `skyrecom_wait_for_single_object()` only waits on `HANDLE_TYPE_EVENT` and silently returns `WAIT_OBJECT_0` for Mutex and Semaphore without acquiring or decrementing!
- **Confirmed Defect:** `bridge_InterlockedCompareExchange` and `bridge_InterlockedExchangeAdd` in `win32_imports.c` perform non-atomic C read-modify-write instead of calling `skyrecom_interlocked_*`.
- **Confirmed Defect:** Handle namespaces collide between `vfs.c` (1..256) and `sync.c` (`(gen<<16)|idx`), and `bridge_CloseHandle` only closes VFS handles.

### 2.6 Manual Modifications in Generated Code & PCRecomp Defects
- **Confirmed Defect:** 14 generated C files were modified on 2026-11-24 (`recomp_1976.c`, `recomp_5606.c`, `recomp_5609.c`, `recomp_5610.c`, `recomp_5618.c`, `recomp_5621.c`, `recomp_6910.c`, `recomp_0782.c`, `recomp_0783.c`, `recomp_0784.c`, `recomp_0793.c`, `recomp_0794.c`, `recomp_recovered_crt.c`, `recomp_batch_recovered.c`).
- **Confirmed Defect:** `sub_00F5D961` (`recomp_5609.c`) passes a 64-bit host pointer `(void*)ADDR(ptd)` into `skyrecom_tls_set_value`, causing 64-to-32 bit truncation!
- **Confirmed Defect:** `sub_0069D1D0` (`recomp_1976.c`, WinMain) has an unconditional `skyrecom_winmain_intercept(); return;` inserted at label `L_0069D1D0`, making the original recompiled body unreachable.
- **Confirmed Defect:** Semantic divergence reported in `sub_00F5E7A3` and related CRT routines requires full differential verification against `TESV.exe` and root-cause fixing in local PCRecomp patches/overrides.

### 2.7 Win32 HLE Runtime (`win32_imports.c`)
- **Confirmed Defect:** Artificial / masking stubs: `MessageBoxA` silently returns `IDOK`, `SetFilePointer` returns `0` (disconnected from `vfs.c`), `LoadLibraryA` always returns `0x70000000`, `GetModuleHandleA/W` ignores arguments and returns `0x00400000`, `GetProcAddress` always returns `0`, `ExitProcess`/`TerminateProcess`/`RaiseException` return normally, `QueryPerformanceCounter`/`GetSystemTimeAsFileTime`/`GetLocalTime` return hardcoded constants, `GetModuleFileNameA`/`GetCurrentDirectoryA` hardcode `<WORKSPACE>`.
- **Confirmed Defect:** `bridge_VirtualProtect`, `bridge_TryEnterCriticalSection`, and `bridge_HeapDestroy` exist in code but are unregistered. Log message hardcodes `"Registered 93"` while actually registering 95 entries.

### 2.8 ARE & AOT Factory (`are_engine.c`, `mass_production_factory.py`, `run_m04h_consolidated_link.py`)
- **Confirmed Defect:** `are_engine.c` is completely disconnected from the runtime dispatcher / failure path; `skyrecom_are_capture()` is never called at runtime.
- **Confirmed Defect:** `mass_production_factory.py` invalidates cache only by `mtime` of two headers (missing `pilot/recomp_funcs.h` which precedes `headers/recomp_funcs.h` in `-I` order, missing compiler flags/version, PE hash, PCRecomp commit, local patches).
- **Confirmed Defect:** Duplicate `recomp_funcs.h` exists in both `project/recomp/generated/headers/` and `project/recomp/generated/pilot/`.
- **Confirmed Defect:** `project/scripts/` contains ~40 ad-hoc diagnostic one-off scripts (`check_*.py`, `inspect_*.py`, `compile_chunk_690*.py`, `test_lift_*.py`, `debug_trace_init.py`, etc.) mixed with production pipeline scripts.

---

## 3. Consolidated Target Architecture (Single Source of Truth)

Each responsibility is owned by **exactly one** canonical module:

```mermaid
flowchart TD
    PE["TESV.exe.unpacked.exe (Read-Only Reference)"] --> FACTORY["AOT Factory & Local PCRecomp Patches\n(project/scripts/aot_factory.py + wave_lifter.py)"]
    FACTORY --> GEN["Generated AOT C + Local Overrides\n(project/recomp/generated/ + headers/recomp_funcs.h)"]
    GEN --> OBJS["AArch64 ET_REL Objects\n(project/recomp/objects/mass/)"]
    OBJS --> DISPGEN["Build-Time Dispatch Table Generator\n(project/scripts/generate_dispatch_table.py)"]
    DISPGEN --> DISPTAB["Generated Static Dispatch Table\n(project/runtime/src/dispatch_table.c)"]
    DISPTAB --> LINK["Consolidated Linker\n(project/scripts/run_m04h_consolidated_link.py)"]
    RUNTIME["Consolidated Win32 HLE Runtime\n(project/runtime/src/*.c)"] --> LINK
    LINK --> LIBSO["libTESV.so (ELF64 AArch64, 16KB, 0 TEXTREL)"]
    LIBSO --> VAL["Official Validation & True Differential Harness\n(project/tests/differential_harness.py + isolated_regressions_astra.py)"]
    RUNTIME --> ARE["ARE Runtime Capture -> Offline Batch Recovery\n(are_engine.c -> run_m05_are_batch.py)"]
```

### Canonical Subsystem Ownership

| Responsibility | Canonical Owner | Replaced / Eliminated Duplication |
| :--- | :--- | :--- |
| Guest VA & Win32 Virtual/Heap Memory | `runtime/src/memory.c` + `include/skyrecom/memory.h` | Removes duplicate `s_heap_tracker` in `win32_imports.c` |
| PE Image Loading & Per-Section Protections | `runtime/src/pe_loader.c` + `include/skyrecom/pe_layout.h` | Single PE layout + section protection enforcement |
| Unified Handle Table (File/Event/Mutex/Sem/Thread) | `runtime/src/handles.c` + `include/skyrecom/handles.h` (or consolidated in `sync.c`/`vfs.c` via central handle tag registry) | Eliminates VFS vs Sync handle ID collisions |
| Native AOT Dispatcher | `runtime/src/dispatcher.c` + build-generated `dispatch_table.c` | Eliminates Python `on_lookup_manual` resolution |
| Fail-Fast Policy & ARE Capture | `runtime/src/are_engine.c` + `dispatcher.c` + local `recomp_types_local.h` | Eliminates silent `eax=0` / silent `recomp_itail_miss` |
| Threads, CPU Context Switching, TEB & PE Static/Dynamic TLS | `runtime/src/tls.c` + `runtime/src/cpu_state.c` + `runtime/src/sync.c` | Eliminates fake `CreateThread` and Python-only static TLS |
| Win32 HLE Bridges & 266-API Registry | `runtime/src/win32_imports.c` + `project/audit/runtime/iat_266_imports_catalog.json` | Eliminates hardcoded counts and fake masking returns |
| Controlled WinMain Gate | `runtime/src/winmain_interceptor.c` + guarded entry in `recomp_1976.c` | Eliminates unconditional unreachable body |
| Official Generated Funcs Header | `project/recomp/generated/headers/recomp_funcs.h` | Deprecates duplicate `pilot/recomp_funcs.h` |
| True Differential & Regression Suite | `project/tests/differential_harness.py` + `project/tests/isolated_regressions_astra.py` | Replaces x86-only `differential_m04f.py` |
| Reproducible AOT Factory & Linker | `project/scripts/mass_production_factory.py` + `run_m04h_consolidated_link.py` + `build_and_test_runtime.py` | Content-hash cache invalidation |

---

## 4. Script Classification (Production vs Historical/Diagnostic)

All historical scripts are preserved untouched for audit traceability; official entrypoints are standardized:

- **Official Production / Validation Scripts:**
  - `project/scripts/build_and_test_runtime.py` — Host unit tests + ARM64 runtime compilation
  - `project/scripts/generate_dispatch_table.py` (to be added in M05-C03) — Build-time AOT dispatch table generator
  - `project/scripts/run_m04h_consolidated_link.py` — Strict LLD link + ELF verification
  - `project/scripts/mass_production_factory.py` + `wave_lifter.py` — Reproducible AOT factory (5 workers)
  - `project/scripts/run_m05_are_batch.py` — Offline ARE dependency closure & batch recovery
  - `project/scripts/audit_iat_266_imports.py` — Automated 266-API classification audit
  - `project/tests/differential_harness.py` (to be added in M05-C02) — True x86 vs ARM64 differential verifier
  - `project/tests/isolated_regressions_astra.py` — Restored Astra regression suite
- **Superseded / Obsolete Diagnostic Scripts (retained read-only for audit trail, NOT used in production):**
  - `differential_m04f.py`, `differential_validation_suite.py`, `expand_differential_suite.py` (x86-only legacy harnesses)
  - `check_f56723.py`, `check_guest_regs.py`, `check_infr.py`, `check_insns.py`, `check_relocs.py`, `compile_chunk_6908.py`, `compile_chunk_6909.py`, `compile_chunk_6910.py`, `debug_trace_init.py`, `disasm_init.py`, `find_winmain_call.py`, `find_winmain_obj.py`, `inspect_*.py`, `test_lift_*.py`, `test_runner_prototype.py`, `test_strict_with_bsymbolic.py`, `test_unicorn_load.py`, `trace_crt_to_winmain.py`.

---

## 5. Safe Implementation Order

1. **M05-C02:** Build true x86 vs ARM64 differential validation + mutation detection + restored Astra regressions (before major code edits).
2. **M05-C03:** Implement build-time generated native AOT dispatcher (69,493 entries, zero Python dependency, handles `STB_LOCAL`/`STV_HIDDEN`).
3. **M05-C04:** Enforce fail-fast policy, fix `RECOMP_RETADDR` resolution order, fix Unicorn callback halt integrity, wire ARE capture.
4. **M05-C05:** Consolidate virtual memory, NULL-page guard, per-section PE protections, and unified multi-heap allocator.
5. **M05-C06:** Implement real guest threads (`CreateThread`), per-thread CPU context + stack + TEB + static PE TLS + dynamic TLS + fixed Mutex/Semaphore/CS/Wait synchronization.
6. **M05-C07:** Audit all 21 manual modifications + fix `sub_00F5E7A3` divergence & PCRecomp local patches with differential proof.
7. **M05-C08:** Consolidate Win32 HLE runtime & reconcile all 266 IAT entries from live inventory.
8. **M05-C09:** Connect ARE runtime capture to offline recovery pipeline with strict target classification.
9. **M05-C10:** Upgrade AOT factory cache invalidation to content-hash + full transitive dependencies.
10. **M05-C11:** Replace unconditional WinMain interception with controlled runtime gate (kept locked) + static WinMain dependency analysis.

---

## 6. Mission GUARDIAN Extensions (Persistent Memory, Guardian & Real Multicore)

> Machine-readable contracts, canonical file ownership, dependencies, invariants, and evidence pointers for all 21 subsystems are maintained in [`project/docs/architecture_index.json`](architecture_index.json). Session bootstrap rules live in [`AGENTS.md`](../../AGENTS.md) and [`project/docs/SESSION-HANDOFF.md`](SESSION-HANDOFF.md).

### 6.1 Persistent Architectural Memory
- **Human-readable concepts & design decisions:** `SKYRECOM-ARCHITECTURE.md`, `AGENTS.md`, `SESSION-HANDOFF.md`.
- **Machine-verifiable live inventories (single source of truth, auto-derived — never hand-duplicated):**
  - `project/docs/architecture_index.json` (21-component contract registry)
  - `project/audit/m05c_checkpoints.json` (canonical checkpoint ledger across M05-C and Mission GUARDIAN)
  - `project/audit/link/consolidated_link_manifest.json` (live ELF `.symtab` counts, SHA-256, TEXTREL, 16 KiB align)
  - `project/audit/aot_objects/native_dispatch_inventory.json` (native build-time dispatch table inventory)
  - `project/audit/runtime/iat_266_imports_catalog.json` (266 PE IAT classification)
  - `project/audit/differential/m05c_differential_results.json` (artifact-hash-bound x86 vs ARM64 differential results)
  - `project/recomp/cache/aot_build_cache.json` (content-hash build provenance for every AOT `.o`)
  - `project/audit/runtime/multicore_benchmark.json` (host multicore parallelism & scaling measurements)

### 6.2 Automated Guardian Layer (`project/scripts/guardian.py`)
- Deterministic, AI-independent, zero gameplay overhead (runs strictly in the development/audit environment).
- Inspects existing infrastructure without duplicating any runtime, dispatcher, ARE, factory, or differential harness.
- Four economic modes: `quick` (fast structural + targeted contracts), `component` (subsystem + differential/concurrency tests), `checkpoint` (full promotion gate), `audit` (isolated artifact-bound verification + protection-file tamper/change detection).
- Blocks promotion on stale hashes, unilateral differential claims, `INCONCLUSIVE -> PASS` inflation, incomplete dispatchers, missing/fake callbacks, global serialization mislabeled as multicore, untracked overrides, or weakened tests.

### 6.3 Real Multicore CPU Context & ARM64 Memory Ordering
- **Canonical Per-Thread Context (`include/skyrecom/cpu_context.h` + `src/cpu_state.c`):**
  - Every guest thread executes with its own 64-byte-aligned `SKYRECOM_CPU_CONTEXT` containing GPRs (`eax..edi`), lazy flags (`flag_k/a/b/cf`), segment bases (`fs_base`..`ss_base`), `cur_func`, `backedges`, x87 FPU stack + `int64_t` shadow (`st[8]`, `st_i64[8]`, `fp_top`, `fpu_cw`), MMX (`mm[8]`), SSE/XMM (`xmm[8]`, `mxcsr`), and per-thread diagnostic rings (`icall_trace[128]`, `enter_trace[1024]`).
  - Thread 0 (main thread & Unicorn single-thread harness) uses `g_main_cpu_ctx` with a 2-instruction fast path (`g_skyrecom_mt_active == 0`). When `CreateThread` activates multithreading, `skyrecom_cpu_ctx()` returns each OS thread's `_Thread_local` context pointer **once per function entry** inside `RECOMP_REGS_LOCALS`, while `-DRECOMP_LOCAL_REGS` keeps guest GPRs in ARM64 hardware registers throughout function bodies.
  - **Elimination of `s_cpu_lock`:** No global execution mutex serializes guest worker threads; locks exist strictly around shared OS tables (memory regions, heaps, TLS bitmap, handle table, per-object sync mutexes).
- **x86 TSO → ARM64 Weak Memory Ordering:**
  - `Interlocked*` and locked RMW primitives use `__ATOMIC_SEQ_CST` (`ldaxr`/`stlxr` or LSE + full barrier semantics on ARMv8.0-A baseline).
  - `CRITICAL_SECTION` uses `__ATOMIC_ACQ_REL` / `__ATOMIC_ACQUIRE` / `__ATOMIC_RELEASE`.
  - Thread-private stack/context accesses incur zero barriers; explicit `SKYRECOM_MEMORY_BARRIER()`, `SKYRECOM_LOAD_ACQUIRE32()`, and `SKYRECOM_STORE_RELEASE32()` helpers are provided without blanket barriers on normal loads/stores.
- **Heterogeneous ARM CPUs (Future Optimization Hook):** Thread priority hints and worker role tags are preserved in thread metadata without hardcoding core affinity or boosting priorities prior to real Android device profiling.

---

## 7. Mission 06 Extensions (Bootstrap Real, Desktop Lab, VFS/INI, Windowing, Bink & Graphics Boundary)

- **PE Section Raw Offsets (`src/pe_loader.c`):** Dynamic `IMAGE_SECTION_HEADER` `PointerToRawData` parsing + corrected static `g_skyrecom_pe_sections` (`0xC69800` for `.rdata`, etc.), verified byte-for-byte against `TESV.exe.unpacked.exe`.
- **Win32 64 KiB Allocation Granularity (`src/memory.c`):** `find_free_va_locked()` aligns dynamic `VirtualAlloc(NULL, ...)` base VAs to `SKYRECOM_GUEST_ALLOC_GRAN` (`0x10000`), preserving Skyrim's `SmallBlockAllocator` (`0x00A4EAC0` / `0x00A4EC90`) 64 KiB slab mask invariants (`and eax, 0xFFFF0000`).
- **Dual Execution Validation (`run_m06_arm64_lab.py` & `skyrecom_host_lab.exe`):**
  - *Unicorn ARM64 Lab:* Calls only official C runtime initialization in `libTESV.so` (zero Python Win32/dispatch hooks) and proves single-thread ARM64 execution advances cleanly from `EntryPoint` (`0x00F568A1`) through `_initterm` up to `pthread_create` inside `sub_00A5B050`.
  - *Windows Desktop Lab Host:* Compiles the canonical 6,914 AOT C chunks + 13 runtime modules (`-DRECOMP_LOCAL_REGS -DRECOMP_TRACE`, Clang PCH + cache, `<= 5` workers) into `skyrecom_host_lab.exe` to execute real multi-threaded `WinMain` (`--allow-winmain`, default remains `SKYRECOM_WINMAIN_GATE_LOCKED_HALT`).
- **VFS Enumeration, Large BSAs & Managed User Root (`src/vfs.c`):** Added `FindFirstFileA`/`FindNextFileA`/`FindClose` (`0x21xxxxxx` handles), 64-bit `_stat64`/`_fstat64` sizes (`>2 GiB` BSAs), `GetPrivateProfile*`/`WritePrivateProfileStringA`, and isolated user-data root (`skyrecom_vfs_set_user_root`).
- **Desktop Lab Windowing (`include/skyrecom/window.h` + `src/window.c`):** Canonical User32/GDI32 subsystem registering classes, creating real Win32 `HWND`s on `_WIN32` Desktop Lab (headless fallback on Android/tests) with `host_wndproc_trampoline` dispatching into guest `lpfnWndProc`.
- **Thread Lifecycle & MSVC Exception Protocol:** Added `ExitThread` (`setjmp`/`longjmp` thread cleanup), `SetThreadPriority`/`AffinityMask`/`IdealProcessor` hints in `src/sync.c`, and `MS_VC_EXCEPTION` (`0x406D1388` `SetThreadName`) support in `src/win32_imports.c` without masking real fatal exceptions.
- **Bink Optional AOT + Auto-Management Policy (`include/skyrecom/bink.h` + `src/bink.c`):**
  - `TESV.exe` contains zero `.bik` files inside its 15 `.bsa` archives; only `Data\Video\BGS_Logo.bik` (`1,809,540 B`) exists on disk (`[General] sIntroSequence=BGS_Logo.bik`).
  - Decision: Do **not** pull FFmpeg or `libbinkdec` (`EXTERNAL_DEPENDENCY_FUTURE` / optional AOT `binkw32` module). `bink.c` provides clean `binkw32` availability detection, missing-DLL / missing-`.bik` automatic skip without fake frames, optional AOT provider callbacks, and `[General] sIntroSequence=` INI synchronization.
- **External Dependency & License Audit Policy:** Every Mission 06 module (`memory.c`, `pe_loader.c`, `sync.c`, `vfs.c`, `window.c`, `bink.c`, `win32_imports.c`, `test_m06_subsystems.c`) is clean first-party C using only standard OS APIs (`Win32 user32/gdi32/kernel32` on Windows Host Lab; POSIX/bionic/NDK on Android ARM64) with zero third-party commercial or copyleft code introduced.
- **First Blocking Graphics Boundary:** Reached authentically in `WinMain` (`0x0069D1D0`) -> `sub_00C6D510` -> `sub_00CD55E0` -> `LoadLibraryA("D3D9.DLL")` returning `NULL`, cleanly triggering `sub_00691030` -> `MessageBoxA("Failed to initialize renderer.\nNo D3D Device description found.")` -> `ExitProcess(0)`. Ready for future DXVK Sarek / MALVYR 9 backend integration.

---

## 8. Mission 07 Extensions (ARE Full Binary Discovery, Coverage & Guardian Anti-Inflation)

- **Canonical PE Binary Map & Byte-Interval Coverage (`project/scripts/are_binary_map.py`):**
  - Generic `PeBinaryAnalyzer` decoupled from `TESV.exe`-specific paths; decodes every lifted instruction `/* 0xVA: ... */` across compiled AOT chunks using Capstone `disasm_lite` to compute exact non-overlapping `.text` byte intervals (`STATE_AOT`), conservative padding (`0xCC`/`0x90` runs & section tails, `STATE_PADDING`), and verified `.text`-resident jump/pointer tables (`STATE_EMBEDDED_DATA`).
  - Produces hash-bound baselines and final coverage reports (`project/audit/are/m07_binary_map_*.json`, `project/audit/are/m07_coverage_*.json`) guaranteeing exact byte partition (`aot + padding + embedded_data + quarantined_gap + discovered_non_aot_gap + unclassified_gap == text_total_vsize`).
- **Generic Multi-Channel Full-Binary Discovery (`project/scripts/are_full_discovery.py`):**
  - `GenericPeDiscoveryEngine` fuses 7 discovery channels (`unified_census.json`, `aot_callee_scan` incl. `RECOMP_ITAIL(0x...u)`, PE TLS + SafeSEH `LoadConfig`, MSVC `FuncInfo` `0x19930520`/`0x19930522` EH handlers, RTTI `CompleteObjectLocator` vtables, PE `.reloc` pointers separating switch jump tables from real code callbacks, and boundary-aware gap sweeps).
  - Applies strict non-overlap & anti-false-positive classification: promotes only verified `ELIGIBLE_CLASSES` (`FUNCTION_ENTRY`, `CALLBACK`, `VIRTUAL_METHOD`, `THUNK`, `TAIL_CALL_TARGET`, `SEH_HANDLER`, `SEH_FINALLY_FUNCLET`), isolates `.text`/`.rdata` switch targets (`JUMP_TABLE_TARGET`), `INTERNAL_BLOCK`, `ALTERNATIVE_ENTRY`, `MID_INSTRUCTION`, `AMBIGUOUS`, `PADDING`, `DATA`, `INVALID`, and `UNRESOLVED` into `project/audit/are/m07_quarantine.json`.
  - Executes multi-round iterative transitive closure (capturing both `sub_XXXXXXXX` calls and constant `RECOMP_ITAIL(0x...u)` tail jumps), enforces `--no-undefined` callee closure, emits grouped C units (`recomp_m07_0001..N.c` declaring local forward prototypes so existing `recomp_funcs.h` / `6,914` cached objects remain warm), and compiles via `mass_production_factory.py` (`<= 5` Clang workers; fixed `discover_all_chunk_pairs()` while excluding `recomp_part.c`).
- **M07 Guardian Integration & Rollback Safety (`project/scripts/are_guardian_checks.py` + `project/tests/test_m07_are_discovery.py`):**
  - Integrated `check_m07_are_integrity` into `guardian.py` (`check_are_integrity`, `component --component are`, `checkpoint`) detecting data-as-function, uncorroborated prologues, mid-instruction targets, promoted internal blocks, fake RTTI `CompleteObjectLocator` vtables, duplicate candidates, inflated/inconsistent byte coverage, and uncompiled/undispatched promotions.
  - M06 rollback metadata preserved in `project/audit/are/m07_rollback_manifest.json` and `project/audit/are/m06_backup/`.

---

## 9. Mission 08 / SLDX-07 Extensions (DXVK Sarek Native ARM64 ABI, Android APK Launcher & `SKYRECOM/` Isolation — In Progress / Handoff to Astra)

- **DXVK Candidate v0.1 Staging (Read-Only Graphics Engine):**
  - Staged `skyrecom-dxvk-integration-candidate-v0.1.zip` verbatim under `project/third_party/dxvk_candidate_v0_1/` (`libskyrecom_dxvk_d3d9.so`, `libc++_shared.so`, `include/skyrecom_d3d9_android.h`, `dxvk.conf`, license notices) without altering `<WORKSPACE> DXVK`.
- **Canonical Guest x86 (`__stdcall` COM) -> ARM64 LP64 (`libskyrecom_dxvk_d3d9.so`) ABI Bridge (`project/runtime/include/skyrecom/d3d9_guest_abi.h` + `project/runtime/src/d3d9_bridge.c`):**
  - Pure `CINTERFACE` D3D9 wrapper covering all 15 COM interfaces and 297 vtable methods (`_Static_assert` verified slot counts `[17,11,10,17,14,14,22,22,22,5,5,5,6,8,119]`), O(1) trampoline dispatch in `[0x7E000000..0x7E002000)`, 16,384-slot pointer-identity COM table, explicit 32-bit `<->` 64-bit marshaling (`D3DPRESENT_PARAMETERS`, `D3DADAPTER_IDENTIFIER9`, `D3DLOCKED_RECT`, `D3DLOCKED_BOX`, `D3DDEVICE_CREATION_PARAMETERS`), guest lock shadow buffers, `GetNPatchMode` x87 `ST(0)` return, and `HWND <-> ANativeWindow*` mapping (`window.c` + `SkyRecomD3D9SetNativeWindow`).
  - Host `dlopen("libskyrecom_dxvk_d3d9.so")` with `DXVK_STATE_CACHE_PATH` / `DXVK_BCN_CACHE_PATH` wired to `SKYRECOM/Recomp/Cache/`.
- **D3DX9_42 Math IAT Bridges (`project/runtime/include/skyrecom/d3dx9_math.h` + `project/runtime/src/d3dx9_math.c`):**
  - Implemented 9 aliasing-safe `__stdcall` D3DX9 matrix/vector/plane/shader-semantic routines; registered along with D3D9 IAT bridges in `win32_imports.c` (`200` total matched bridges out of `266` PE IATs, `0` VA errors); `skyrecom_bind_iat()` updated to temporarily unprotect `.rdata` (`0x0106B000`) during IAT slot binding; `dispatcher.c` fail-fast `skyrecom_invoke_abort()` helper preserves real `SIGABRT` on OS while preventing Unicorn noreturn fallthrough in Astra Test 3.
- **Canonical `<GAME_ROOT>/SKYRECOM/` Directory Redirection & Config Engine (`project/runtime/include/skyrecom/launcher_config.h` + `src/launcher_config.c` + `src/vfs.c`):**
  - Idempotently initializes `<GAME_ROOT>/SKYRECOM/{Documents/Skyrim/{Saves,Logs/Script},AppData/Local/Skyrim/{plugins.txt,DLCList.txt},Recomp/{Cache/{dxvk_state,dxvk_bcn},Logs,Config,dxvk.conf}}` while keeping original `Data/` read-only and preserving existing saves/INIs across APK updates (`loadorder.txt` omitted per `TESV.exe` binary string audit).
  - Canonical VFS (`vfs.c`) redirects `Documents\My Games\Skyrim`, `%LOCALAPPDATA%\Skyrim`, `.\Plugins.txt`, `DLCList.txt`, and `SkyrimUserData` to `<GAME_ROOT>/SKYRECOM/...`, plus POSIX case-insensitive component resolution fallback (`posix_ci_refine`).
  - Launcher Config Engine persists `SKYRECOM/Recomp/Config/launcher.cfg` and applies real values to `SkyrimPrefs.ini`, `Skyrim.ini` (`iPresentInterval`, `HAVOK.fMaxTime`, Bink `sIntroSequence=` auto-skip), `dxvk.conf` (`presentInterval`, single-limiter `maxFrameRate`, `bcnTargetFormat = Auto`), and `plugins.txt`/`DLCList.txt` — supporting full Skyrim LE Options (Aspect Ratio, 7 Resolutions with 16:9 enforcement, Anisotropic Filtering, Low/Med/High/Ultra presets, Detail tab, View Distance sliders) while strictly disabling MSAA and excluding Windowed Mode/SMAA.
- **Android APK & Hardware Verification Status (`project/android/`):**
  - `com.skyrecom.le` (`project/android/build/skyrecom-le-m08-integration.apk`) packages `MainActivity.java` (Launcher home screen), `libskyrecom_m08_host.so`, `libTESV.so`, `libskyrecom_dxvk_d3d9.so`, `libc++_shared.so`, and licenses.
  - Physical POCO X6 Pro (`<ANDROID_DEVICE_SERIAL>`): Stage 1 DXVK+ABI self-test PASSED on hardware (`AMD Radeon RX 6700 XT`, 3 frames presented, caches generated); Stage 2 real `TESV.exe.unpacked.exe` reached `WinMain(0x0069D1D0+11064) -> sub_00A68770 -> sub_00A67590+216` (`ControlMap.txt` open failure; VFS path/case fixes + expanded Configs Launcher compiled into latest APK `30a7cf61...` and awaiting physical re-test by Astra).

## ASTRA-01 — Diagnóstico offline e contrato do launcher

O coordenador `project/scripts/sar.py` indexa observações em SQLite por classe, localização e evidência. Usa o classificador offline do ARE quando o Desktop Lab registra um alvo ausente com vínculos de PE e ELF. Importa snapshots do Live Monitor e relatórios Guardian como observações da fonte. Para BSAs originais v104, lê as tabelas de pasta/arquivo e verifica os bytes pelo VFS da biblioteca AOT no Desktop Lab. A passagem do índice BSA ao VFS é explícita neste teste. O teste não executa o gerenciador de recursos da engine.

No launcher, a identidade do PE é verificada por SHA-256 em Java. A preparação de Skyrim.ini utiliza o template da instalação e mantém chaves explícitas de arquivo e física. As opções 30/60 escrevem limites positivos e fMaxTime de 0.033333/0.016667. No candidato DXVK `fc7b3d1c…`, D3D9Adapter::GetAdapterIdentifier carrega 0x1002, 0x73df e a descrição de compatibilidade da Radeon RX 6700 XT nas instruções 0x14f42c–0x14f438. O monitor recebe esses campos da interface D3D9. O contrato de validação separado identifica Mali-G615 MC6 no POCO. A seleção Vulkan da sessão M08 específica requer o log do backend daquela sessão.

## M08-POST-ASTRA01 — Desbloqueio Real da WinMain no POCO X6 Pro, SAR HostLab e Defeito DXVK Android WSI

- **SAR Estendido (`project/scripts/sar.py`):** Adicionados modos `hostlab` (correlacao automatica de logs do Desktop Lab e `runtime_stderr.log` Android com `iat_266_imports_catalog.json` + `AreOfflineAnalyzer`) e `history` (consulta resumida ao `sar.sqlite3`).
- **Desktop Lab D3D9 Opt-In & Captura Android:** `m06_host_lab_driver.c` ganhou `--enable-d3d9` (opt-in sem alterar comportamento padrao dos testes), `d3d9_bridge.c` ganhou trace opt-in via `SKYRECOM_D3D9_TRACE=1`, e `skyrecom_android_host.c` grava `SKYRECOM/Recomp/Logs/runtime_stderr.log` na execucao Android.
- **Execucao Real Validada no POCO X6 Pro (`<ANDROID_DEVICE_SERIAL>`, APK `9602c4e8...`, `libTESV.so` `151b71a2...`):**
  - `TESV.exe.unpacked.exe` passou `EntryPoint`, CRT/TLS, `WinMain`, `ControlMap.txt`/BSAs, `CreateWindowExA`, `LibAudioUpdate`, `LoadLibraryA("D3D9.DLL")`, `Direct3DCreate9(32)` e `GetDeviceCaps(0, HAL) -> S_OK`, inicializando **DXVK-Sarek v1.14.1** sobre **Mali-G615 MC6 (`Vulkan 1.3.247`, `7267 MiB`)** com `dxvk.conf` ativo.
  - **Fronteira Atual Confirmada (`project/reports/DXVK-ANDROID-WSI-DEFECT-01.md`):** O backend Android WSI do DXVK Candidate v0.1 retorna `0` modos em `GetAdapterModeCount(0, fmt=21..25)` e falha em `D3D9Adapter::GetAdapterDisplayModeEx: Failed to enum display settings` (`0x8876086C`), levando a engine a exibir `"Windowed mode not supported on this Adapter."` e encerrar com `ExitProcess(0)` antes de `CreateDevice`.
  - **Alvo ARE Secundario em Encerramento:** Worker `TID=8` reportou `VA=0x008C0C80` (`caller=0x008C0730`, `INTERNAL_BLOCK`) durante shutdown; `cleanup_runtime_if_up()` tambem requer encerramento ordenado das threads guest antes de `skyrecom_sync_cleanup()`.



## ASTRA-02 — Sonda Android WSI

A sonda independente em `project/android/sdl3_probe` inicia uma SDLActivity e cria sua janela e superfície Vulkan 1.1 pelo SDL 3.4.20. O build verifica a procedência do SDK, ABI ARM64 e alinhamento de 16 KiB. Ela observa os modos físicos e o tamanho em pixels em separado. O APK da sonda foi compilado e assinado. A execução física e a conexão dessa autoridade de janela com o candidato DXVK continuam pendentes.

## SKYRECOM LE 0.1b — Marco Oficial Congelado (2026-11-28)

O marco **SKYRECOM LE 0.1b** (`SKYRECOM-LE-0.1b`) encontra-se concluído, validado em hardware real no POCO X6 Pro (`Mali-G615 MC6`, `Vulkan 1.1`, `2712x1220@60Hz`) e congelado como ponto de rollback imutável antes da campanha de redução global de overhead:

- **Capacidades validadas em dispositivo:** renderização 3D real com DXVK Sarek + SDL3 WSI e DXVK HUD, áudio/diálogos/música completos via FAudio + F3DAudio + FFmpeg WMAv2 (LGPL-2.1) e `ReadFileEx`/`WriteFileEx`/`SleepEx` APC, controles físicos (SDL3) e gamepad virtual customizável, além de carregamento completo de saves.
- **Correção de carregamento de saves (`sub_00876D60`):** função de callback empurrada em `0x0087762D` (iniciada com `call 0x688040`, omitida pela passagem P1 e capturada em `are_traps.jsonl` sob `caller=0x00A63D10`) recuperada via `WaveLifter` em `project/recomp/generated/campaign/recomp_p1_are_recovered.c`, recompilada em `recomp_p1_are_recovered.o` e relinkada em `libTESV.so` (`83,043` funções ELF, `16 KiB`, `0 TEXTREL`).
- **Backup físico imutável:** armazenado em `project/audit/runtime/release_0_1b_frozen/` com `RELEASE_0_1B_MANIFEST.json`, APK assinado (`161,573,215 B`) e todas as 8 bibliotecas ARM64 (`.so`), mantendo preservados os rollbacks anteriores (`astra01_rollback` e `dxvk_candidate_v0_1`).
- **Certificação Guardian:** `python project/scripts/guardian.py --mode checkpoint` aprovado com **18/18 PASS** (`promotion_allowed=True`) vinculado ao hash vivo de `libTESV.so` (`cbbace9fc6c7eded9097497926ed550f51b2be300ad5197c5baea8d01254a1b8`).
- **Próxima fase:** Campanha de **Redução Global de Overhead** (otimização de CPU, afinidade de threads em núcleos de performance, redução de custo na ponte D3D9/DXVK e pipeline Vulkan).

