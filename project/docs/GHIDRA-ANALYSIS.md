# SKYRECOM LE — GHIDRA ANALYSIS CONFIGURATION & AUDIT
**Revision:** 1.1  
**Ghidra Version:** 11.2.1 PUBLIC (build 20241105)  
**JDK Environment:** OpenJDK Temurin 21.0.13.1+2 (isolated in `tools\jdk21`)  
**Project:** `<WORKSPACE>\project\analysis\ghidra\proj\SkyrimProj`  
**Target Executable:** `TESV.exe.unpacked.exe`  
**Date:** 2026-11-23  
**Analysis Status:** COMPLETED (Exit Code 0, 1,501 seconds total analysis time)

---

## 1. Import Configuration & PE32 Parameters
- **Processor:** `x86:LE:32:default` (Intel 80386 / 32-bit little-endian)
- **Compiler Spec:** `windows` (MSVC x86 stdcall / thiscall / cdecl / fastcall conventions)
- **Image Base:** `0x00400000` (matches PE Optional Header)
- **Code Segment:** `.text` (`0x00401000` – `0x0106A400`, size: 13,014,016 bytes)
- **Data Segments:** `.rdata` (`0x0106B000`), `.data` (`0x0123B000`), `.tls` (`0x01BC2000`)
- **TLS Callbacks:** Identified at `0x01076AC4`

---

## 2. Headless Analysis Execution & Performance
- **Command:** `analyzeHeadless.bat <WORKSPACE>\project\analysis\ghidra\proj SkyrimProj -import ... -postScript ExportFunctions.java ...`
- **Execution Profile:**
  - Decompiler Switch Analysis: 298.88 secs
  - Function Start Search: 353.50 secs
  - x86 Constant Reference Analyzer: 171.78 secs
  - Stack Analysis: 164.90 secs
  - X86 Function Callee Purge: 90.86 secs
  - Disassemble: 45.13 secs
  - Reference Analysis: 29.92 secs
  - Total Headless Time: 1,501 seconds (~25 minutes)
- **Exported Function Catalog:**
  - Exported File: `<WORKSPACE>\project\analysis\ghidra\TESV.unpacked_functions.txt`
  - **Total Ghidra Functions Exported:** **52,648**
  - **Named Functions (non-`FUN_`):** 974
  - **Auto-Named Functions (`FUN_`):** 51,674
  - **Thunks:** 291
  - **External Functions:** 0

---

## 3. PDB & Symbol Investigation
- **Result:** No corresponding private PDB file matching the GUID/Age of `TESV.exe.unpacked.exe` exists in the local directory or symbol paths.
- **Methodological Rule:** Symbol paths or partial PDB strings within the PE headers do not certify function counts. All functions are sustained solely by multi-channel reverse engineering evidence (prologue signatures, direct callgraph, RTTI structures, vtables, EH/SEH descriptors, Ghidra export, and Capstone validation).

---

## 4. Multi-Channel Correlation with Ghidra
- Ghidra identified 52,648 functions within `.text`.
- When fused with direct PE callgraph (37,208 targets), RTTI vtable methods (14,706 entries), data relocations (32,830 targets), and prologue boundary validation:
  - **67,325** functions are certified as structurally independent (`FUNCTION_START`).
  - **19,085** functions/targets remain under investigation as `FUNCTION_CANDIDATE`.
  - **1,101** entries classified as `THUNK_ALIAS`.
  - **125** entries classified as `ALTERNATIVE_ENTRY` (EH handlers/funclets).
  - **5,345** entries classified as `INTERNAL_BLOCK` (intra-function loops/branch targets).
  - **38** entries classified as `JUMP_TABLE_DATA_PADDING`.
  - **35** entries classified as `AMBIGUOUS_CONFLICT`.
