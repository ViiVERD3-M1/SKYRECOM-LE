# SKYRECOM LE — PCRECOMP CAPABILITIES AUDIT
**Revision:** 1.0  
**Upstream Commit:** `7c07a0b42059b6dc4313d9b4ebded6f7a72db8f3`  
**Date:** 2026-11-23

---

## 1. Inventory Summary
The pinned PCRecomp checkout contains 118 Python modules, 13 tool categories, and comprehensive support for x86-32 analysis and C-lifting:

1. **`tools/pe/` (PE Analysis & Import Catalog):**
   - `pe_analyze.py`: Full PE32 structural analysis (headers, sections, imports, delay imports, resources, TLS, relocations).
   - `catalog.py`: Function catalog schema and management.
   - `extract_imports.py` & `delay_imports.py`: Import address table and delay-load resolution.
   - `stdcall_argc.py`: Argument count recovery for Win32 stdcall functions.
   - `rsrc.py`, `rebase.py`, `pdb_ref.py`, `pdb2_ref.py`: Resource inspection, base relocation, PDB reference helpers.

2. **`tools/disasm/` (Disassembly & Recovery):**
   - `disasm32.py`: Recursive-descent x86-32 disassembler with candidate scanning, prologue matching, discovery rounds, and tail-jump heuristics.
   - `callgraph.py`: Callgraph builder from disasm instructions.
   - `fpu_decode.py`: x87 FPU instruction decoder.
   - `score_recovery.py`: Recovery quality scoring.

3. **`tools/lift/` (C-Code Lifter & Differential Testing):**
   - `lift32.py`: Core x86-32 instruction lifter to C. Uses Burnout3 global register pattern (`g_eax`, `g_ecx`, etc.), stack macros (`PUSH32`, `POP32`), memory accesses (`MEM32`, `MEM16`, `MEM8`), and condition generation.
   - `lift32_cpu.py`: ALU, shift, multiplication, division, BSWAP, and control flow lifting.
   - `lift32_sse.py`: MMX, SSE, SSE2, SSE3 vector instruction lifting.
   - `eh32.py`: MSVC structured and C++ exception handling lifter.
   - `recover.py`: Intermediate block and jump recovery.
   - `difftest.py`: Differential testing harness executing lifted C functions against Unicorn x86 emulator.

4. **`tools/cpp/` (MSVC C++ RTTI & VTables):**
   - `rtti.py`: MSVC C++ RTTI parser (`.rdata` type descriptors, complete object locators, class hierarchies).
   - `parse_vtables.js` / manglers: Virtual table extraction and MSVC symbol demangling.

5. **`tools/classify/` (Function & Stub Classification):**
   - `classify_functions.py`: Heuristics for leaf functions, CRT stubs, trampoline thunks, virtual calls.
   - `resolve_stubs.py`: Matching runtime and import forwarding.

6. **`tools/ghidra/` (Headless Automation Scripts):**
   - `ExportFunctions.java`: Exports functions, entrypoints, thunks, bounds, and calling conventions.
   - `DumpBounds.java`: Exports precise function bounding boxes `[min_rva, max_rva]`.
   - `DecompileAll.java` & `DecompAddrs.java`: Batch decompilation headless exporters.
   - `FindRefs.java` & `GhidraStats.java`: Cross-reference and memory statistics exporter.

---

## 2. Adaptation Guidelines
- Upstream PCRecomp files remain strictly unmodified in `tools/pcrecomp`.
- Project-specific adaptations, batch orchestrators, cache mechanisms, and Clang/NDK wrappers reside in `project/scripts` and `project/analysis`.
