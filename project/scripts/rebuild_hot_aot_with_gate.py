"""
SKYRECOM LE — Rebuild 7,063 Wave-14 hot_src AOT chunks with the zero-spill 3-instruction
SKYRECOM_TEXT_PATCH_GATE_ENABLED prologue gate (Clang PCH + 5 workers, then apply_override_syms
+ consolidated link of libTESV.so).
"""
import os
import sys
import time
import subprocess
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from toolchain_paths import WORKSPACE, NDK_CLANG

HOT_SRC   = os.path.join(WORKSPACE, "project", "recomp", "hot_src")
MASS_OBJ  = os.path.join(WORKSPACE, "project", "recomp", "objects", "mass")
CACHE_DIR = os.path.join(WORKSPACE, "project", "recomp", "cache")
INC_OVR   = os.path.join(WORKSPACE, "project", "runtime", "include", "recomp_override")
INC_RT    = os.path.join(WORKSPACE, "project", "runtime", "include")
INC_HDR   = os.path.join(WORKSPACE, "project", "recomp", "headers")
INC_PC32  = os.path.join(WORKSPACE, "tools", "pcrecomp", "runtime", "recomp32")
INC_PCCPU = os.path.join(WORKSPACE, "tools", "pcrecomp", "runtime", "recomp32_cpu")
HOME_DIR  = str(Path.home())

CFLAGS = [
    "--target=aarch64-linux-android28",
    "-march=armv8-a",
    "-mtune=generic",
    "-O2",
    "-fno-asynchronous-unwind-tables",
    "-fno-unwind-tables",
    "-fno-math-errno",
    "-fomit-frame-pointer",
    "-fvisibility=hidden",
    "-fno-slp-vectorize",
    "-moutline-atomics",
    "-ffixed-x27",
    "-ffixed-x28",
    "-DSKYRECOM_PINNED_REGS",
    "-DRECOMP_LOCAL_REGS",
    "-DRECOMP_NO_ICALL_TRACE",
    "-DSKYRECOM_TEXT_PATCH_GATE_ENABLED",
    "-fPIC",
    f"-ffile-prefix-map={WORKSPACE}=.",
    f"-ffile-prefix-map={HOME_DIR}=.",
    f"-fmacro-prefix-map={WORKSPACE}=.",
    f"-fmacro-prefix-map={HOME_DIR}=.",
    f"-I{CACHE_DIR}",
    f"-I{INC_OVR}",
    f"-I{INC_RT}",
    f"-I{INC_HDR}",
    f"-I{INC_PC32}",
    f"-I{INC_PCCPU}",
    "-Wno-implicit-function-declaration",
    "-Wno-macro-redefined",
]

def build_pch():
    pch_h = os.path.join(CACHE_DIR, "hot_gate_pch.h")
    pch_out = os.path.join(CACHE_DIR, "hot_gate_pch.h.pch")
    with open(pch_h, "w", encoding="utf-8") as f:
        f.write('#define RECOMP_GENERATED_CODE\n#include "recomp_types.h"\n#include "recomp_funcs_swift.h"\n#include <math.h>\n#include <string.h>\n')
    cmd = [NDK_CLANG, *CFLAGS, "-x", "c-header", pch_h, "-o", pch_out]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        print("PCH FAILED:\n" + r.stderr)
        sys.exit(1)
    print(f"[OK] Built Clang PCH: {pch_out} ({os.path.getsize(pch_out):,} bytes)")
    return pch_out

def compile_one(c_name, pch_out):
    src = os.path.join(HOT_SRC, c_name)
    obj = os.path.join(MASS_OBJ, c_name[:-2] + ".o")
    cmd = [NDK_CLANG, *CFLAGS, "-include-pch", pch_out, "-c", src, "-o", obj]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        return (c_name, r.stderr)
    return (c_name, None)

def main():
    t0 = time.time()
    os.makedirs(MASS_OBJ, exist_ok=True)
    pch_out = build_pch()
    c_files = sorted([f for f in os.listdir(HOT_SRC) if f.startswith("recomp_") and f.endswith(".c")])
    total = len(c_files)
    print(f"Compiling {total:,} hot_src chunks with 5 workers + Clang PCH + SKYRECOM_TEXT_PATCH_GATE_ENABLED...")

    done = 0
    errors = []
    with ThreadPoolExecutor(max_workers=5) as ex:
        futs = [ex.submit(compile_one, fn, pch_out) for fn in c_files]
        for fut in as_completed(futs):
            fn, err = fut.result()
            done += 1
            if err:
                errors.append((fn, err))
                if len(errors) <= 5:
                    print(f"[FAIL] {fn}:\n{err}")
            if done % 500 == 0 or done == total:
                dt = time.time() - t0
                rate = done / max(dt, 0.001)
                eta = (total - done) / max(rate, 0.001)
                print(f"  Progress: {done:,}/{total:,} ({100.0*done/total:.1f}%) | {rate:.1f} obj/s | elapsed {dt:.1f}s | ETA {eta:.0f}s", flush=True)

    if errors:
        print(f"FAILED: {len(errors)} chunk(s) failed to compile.")
        sys.exit(1)

    print(f"\n[OK] All {total:,} chunks compiled cleanly in {time.time() - t0:.1f}s!")

    # Re-apply override symbol aliases (5 runtime UX hooks + 37 hook boundaries) & link libTESV.so
    print("\nRunning apply_override_syms.py...")
    subprocess.run([sys.executable, os.path.join(WORKSPACE, "project", "scripts", "apply_override_syms.py")], check=True)
    print("\nRunning run_m04h_consolidated_link.py...")
    subprocess.run([sys.executable, os.path.join(WORKSPACE, "project", "scripts", "run_m04h_consolidated_link.py")], check=True)
    print(f"\nTOTAL PIPELINE TIME: {time.time() - t0:.1f}s")

if __name__ == "__main__":
    main()
