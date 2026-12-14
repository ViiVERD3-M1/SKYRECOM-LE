# SKYRECOM LE — TOOLCHAIN MANIFEST
**Revision:** 1.0  
**Date:** 2026-11-23  
**Status:** Certified (Gate G0 & G1)

---

## 1. Host Environment
- **Operating System:** Microsoft Windows 11 (build 10.0.26100) x86_64
- **Host Clang/LLVM:** Clang version 23.1.4 (target: `x86_64-pc-windows-msvc`)
- **Python Runtime:** Python 3.12.10 (isolated in `<WORKSPACE>\environment\venv`)
- **JDK Runtime:** OpenJDK 17.0.20.1+1 (Temurin-17.0.20.1+1, 64-bit)
- **CMake:** CMake version 4.4.4
- **Git:** Git version 2.56.0.windows.4

---

## 2. Target Toolchains & Cross-Compilers
- **Target Architecture:** ARM64 (`aarch64-linux-android`)
- **Target API Level:** Android API 28 (compatible with Android 9.0+)
- **Android NDK:** NDK version 29.0.14206865
  - **Toolchain Path:** `<ANDROID_SDK>\ndk\29.0.14206865\toolchains\llvm\prebuilt\windows-x86_64\bin`
  - **NDK Clang:** `clang.exe` version 21.0.0 (r563880c)
  - **Target Triple Flag:** `--target=aarch64-linux-android28`
  - **NDK LLD Linker:** `lld.exe` / `ld.lld.exe` version 21.0.0
- **Relocatable Object Standard:** ELF64 (`ET_REL`, `EM_AARCH64`)

---

## 3. Python Analysis & Discovery Packages (Isolated venv)
- **pefile:** 2024.8.26
- **capstone:** 5.0.9 (win_amd64 wheel)
- **lief:** 1.0.0 (win_amd64 wheel)
- **unicorn:** 2.1.4 (win_amd64 wheel)
- **angr:** 10.0.7
- **pyvex:** 10.0.7
- **archinfo:** 10.0.7
- **z3-solver:** 5.3.3.0

---

## 4. Reverse Engineering & Binary Analysis Engines
- **PCRecomp (upstream clone):**
  - **Upstream Repository:** `https://github.com/sp00nznet/pcrecomp.git`
  - **Pinned Commit:** `7c07a0b42059b6dc4313d9b4ebded6f7a72db8f3`
  - **Local Location:** `<WORKSPACE>\tools\pcrecomp`
  - **Integrity Rule:** Upstream remains unmodified.
- **Ghidra:**
  - **Version:** Ghidra 11.2.1 PUBLIC (build 20241105)
  - **Installation Path:** `<WORKSPACE>\tools\ghidra`
  - **Headless Analyzer:** `support\analyzeHeadless.bat`
  - **Scripts Dir:** `<WORKSPACE>\tools\pcrecomp\tools\ghidra` + `project\scripts`
- **Dyninst / DDisasm Assessment:**
  - Evaluated on Windows x86_64 host without WSL/Docker: DDisasm/GTIRB require Linux ELF toolchain; Dyninst ParseAPI requires native compilation against specific MSVC versions. Static analysis coverage is fulfilled natively by Ghidra 11.2.1, angr 10.0.7, PCRecomp disasm32, Capstone 5.0.9, pefile and LIEF without security or permission bypass.

---

## 5. Input PE32 Executable Verification
- **Path:** `<WORKSPACE>\The Elder Scrolls V Skyrim - Legendary Edition\TESV.exe.unpacked.exe`
- **File Size:** 17,462,064 bytes
- **File Attribute:** Read-Only (`IsReadOnly = True`)
- **Calculated SHA-256:** `d97eb0cc0ceef0923d2234d42b382c0d033853356528b271bc043542b1f5e605`
- **Expected SHA-256:** `d97eb0cc0ceef0923d2234d42b382c0d033853356528b271bc043542b1f5e605`
- **Hash Status:** MATCH (Verified identical)
- **Format:** PE32, Intel 80386 (x86 32-bit), Subsystem: Windows GUI (2)
- **ImageBase:** `0x00400000`
- **AddressOfEntryPoint:** `0x00B568A1` (Entry Point VA: `0x00F568A1`)
- **Linker Version:** 9.00 (MSVC 2008 / Visual C++ 9.0)
- **Number of Sections:** 6 (`.text`, `.rdata`, `.data`, `.tls`, `.rsrc`, `.reloc`)
