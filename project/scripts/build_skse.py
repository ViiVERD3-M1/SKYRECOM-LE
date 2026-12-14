#!/usr/bin/env python3
"""
SKYRECOM LE — SKSE-01-CORE Builder & Host Test Runner

1. Compiles & runs host C++ test suite (`test_skse_core.exe`) against SKYRECOM runtime.
2. Compiles native Android ARM64 `libskyrecom_skse.so` linked against `libTESV.so`
   with `-march=armv8-a -mtune=generic -O2 -fPIC -shared -Wl,-z,max-page-size=16384`.
3. Verifies ELF invariants: 16 KiB PT_LOAD alignment, zero TEXTREL, exported entrypoints.
"""

import os
import subprocess
import sys
import time
from pathlib import Path
from elftools.elf.elffile import ELFFile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from toolchain_paths import WORKSPACE, NDK_CLANGXX as NDK_CLANGPP, find_host_clang

HOST_CC     = find_host_clang()
HOST_CLANG  = HOST_CC[:-4] + "++.exe" if HOST_CC.lower().endswith(".exe") else HOST_CC + "++"
HOME_DIR    = str(Path.home())

RUNTIME_INC = os.path.join(WORKSPACE, "project", "runtime", "include")
RUNTIME_SRC = os.path.join(WORKSPACE, "project", "runtime", "src")
SKSE_DIR    = os.path.join(WORKSPACE, "project", "skse")
SKSE_INC    = os.path.join(SKSE_DIR, "include")
SKSE_SRC    = os.path.join(SKSE_DIR, "src")
SKSE_TESTS  = os.path.join(SKSE_DIR, "tests")
SKSE_BIN    = os.path.join(SKSE_DIR, "bin")
SKSE_OBJ    = os.path.join(SKSE_DIR, "obj_arm64")
LINK_DIR    = os.path.join(WORKSPACE, "project", "recomp", "link")
LIBTESV_SO  = os.path.join(LINK_DIR, "libTESV.so")
OUT_SO      = os.path.join(LINK_DIR, "libskyrecom_skse.so")

SKSE_SRCS = [
    "skse_core.cpp",
    "skse_papyrus.cpp",
    "skse_papyrus_full.cpp",
    "skse_scaleform.cpp",
    "skse_serialization.cpp",
    "skse_tasks_events.cpp",
    "skse_plugin_manager.cpp",
    "skse_plugins_native.cpp",
    "skse_nioverride_hdt.cpp",
]

HOST_RUNTIME_SRCS = [
    "memory.c",
    "tls.c",
    "cpu_state.c",
    "dispatcher.c",
    "are_engine.c",
    "input.c",
    "skse_bridge.c",
]


def run(cmd, cwd=None):
    print("+", " ".join(cmd))
    res = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
    if res.returncode != 0:
        if res.stdout:
            print(res.stdout)
        if res.stderr:
            print(res.stderr)
        sys.exit(res.returncode)
    return res


def verify_elf(so_path):
    with open(so_path, "rb") as f:
        elf = ELFFile(f)
        load_align_ok = all(s["p_align"] == 0x4000 for s in elf.iter_segments() if s["p_type"] == "PT_LOAD")
        has_textrel = False
        dyn = elf.get_section_by_name(".dynamic")
        if dyn:
            for t in dyn.iter_tags():
                if t.entry.d_tag in ("DT_TEXTREL",) or (t.entry.d_tag == "DT_FLAGS" and (t.entry.d_val & 0x4)):
                    has_textrel = True
        dynsym = elf.get_section_by_name(".dynsym")
        exports = set()
        if dynsym:
            for sym in dynsym.iter_symbols():
                if sym["st_shndx"] != "SHN_UNDEF" and sym["st_info"]["bind"] == "STB_GLOBAL":
                    exports.add(sym.name)
    required = {"skyrecom_skse_init", "skyrecom_skse_shutdown", "skyrecom_skse_get_version", "skyrecom_skse_get_release_idx"}
    missing = required - exports
    print(f"  ELF verify {os.path.basename(so_path)}: size={os.path.getsize(so_path):,} B | 16KiB_align={load_align_ok} | textrel={has_textrel} | missing_exports={sorted(missing)}")
    if not load_align_ok or has_textrel or missing:
        sys.exit(1)


def main():
    t0 = time.time()
    os.makedirs(SKSE_BIN, exist_ok=True)
    os.makedirs(SKSE_OBJ, exist_ok=True)

    print("=== 1. Building & Running Host SKSE-01-CORE Test Suite ===")
    host_objs = []
    for c_fn in HOST_RUNTIME_SRCS:
        c_path = os.path.join(RUNTIME_SRC, c_fn)
        o_path = os.path.join(SKSE_BIN, c_fn.replace(".c", ".host.o"))
        run([
            HOST_CC, "-O2", "-D_CRT_SECURE_NO_WARNINGS",
            f"-I{os.path.join(RUNTIME_INC, 'recomp_override')}",
            f"-I{os.path.join(WORKSPACE, 'tools', 'pcrecomp', 'runtime', 'recomp32')}",
            f"-I{RUNTIME_INC}",
            "-c", c_path, "-o", o_path,
        ])
        host_objs.append(o_path)

    test_exe = os.path.join(SKSE_BIN, "test_skse_core.exe")
    run([
        HOST_CLANG, "-std=c++17", "-O2", "-D_CRT_SECURE_NO_WARNINGS", "-DNOMINMAX",
        "-Wall", "-Wextra",
        f"-I{SKSE_INC}",
        f"-I{RUNTIME_INC}",
        *[os.path.join(SKSE_SRC, s) for s in SKSE_SRCS],
        os.path.join(SKSE_TESTS, "test_skse_core.cpp"),
        *host_objs,
        "-luser32",
        "-o", test_exe,
    ])
    res = run([test_exe], cwd=WORKSPACE)
    print(res.stdout.strip())

    print("\n=== 2. Building Android ARM64 libskyrecom_skse.so ===")
    if not os.path.isfile(LIBTESV_SO):
        print(f"ERROR: {LIBTESV_SO} not found! Link libTESV.so first.")
        sys.exit(1)

    arm_objs = []
    for cpp_fn in SKSE_SRCS:
        cpp_path = os.path.join(SKSE_SRC, cpp_fn)
        o_path = os.path.join(SKSE_OBJ, cpp_fn.replace(".cpp", ".o"))
        run([
            NDK_CLANGPP,
            "--target=aarch64-linux-android28",
            "-march=armv8-a",
            "-mtune=generic",
            "-std=c++17",
            "-O2",
            "-mno-outline-atomics",
            "-ffixed-x27",
            "-ffixed-x28",
            "-fPIC",
            f"-ffile-prefix-map={WORKSPACE}=.",
            f"-ffile-prefix-map={HOME_DIR}=.",
            f"-fmacro-prefix-map={WORKSPACE}=.",
            f"-fmacro-prefix-map={HOME_DIR}=.",
            "-Wall", "-Wextra",
            f"-I{SKSE_INC}",
            f"-I{RUNTIME_INC}",
            "-c", cpp_path,
            "-o", o_path,
        ])
        arm_objs.append(o_path)

    run([
        NDK_CLANGPP,
        "--target=aarch64-linux-android28",
        "-shared",
        *arm_objs,
        f"-L{LINK_DIR}", "-lTESV",
        "-Wl,-soname,libskyrecom_skse.so",
        "-Wl,-rpath,$ORIGIN",
        "-Wl,-z,max-page-size=16384",
        "-Wl,--no-undefined",
        "-llog", "-lm", "-lc",
        "-o", OUT_SO,
    ])
    verify_elf(OUT_SO)
    print(f"\nDONE in {time.time() - t0:.2f}s -> {OUT_SO}")


if __name__ == "__main__":
    main()
