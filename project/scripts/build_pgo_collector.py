"""
SKYRECOM LE — Build Instrumented PGO Collector APK (-fprofile-generate)
Compiles ONLY the hot AOT chunks (from hot_symbol_order.txt, ~1,517 chunks covering 2,660 hot functions)
and the 27 ARM64 runtime objects into an isolated staging dir (project/recomp/pgo_gen/), leaving ALL
production .o files and production libTESV.so untouched, then packages skyrecom-le-pgo-collector.apk.
"""
import os
import re
import sys
import time
import shutil
import subprocess
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from toolchain_paths import WORKSPACE, NDK_BIN, NDK_CLANG

HOT_SRC    = os.path.join(WORKSPACE, "project", "recomp", "hot_src")
MASS_OBJ   = os.path.join(WORKSPACE, "project", "recomp", "objects", "mass")
RT_SRC     = os.path.join(WORKSPACE, "project", "runtime", "src")
RT_OBJ_PRD = os.path.join(WORKSPACE, "project", "runtime", "obj_arm64")
INC_OVR    = os.path.join(WORKSPACE, "project", "runtime", "include", "recomp_override")
INC_RT     = os.path.join(WORKSPACE, "project", "runtime", "include")
SHIM_DIR   = os.path.join(INC_RT, "d3d9_shim")
DIRECTX_INC= os.path.join(INC_RT, "directx")
INC_HDR    = os.path.join(WORKSPACE, "project", "recomp", "headers")
CACHE_DIR  = os.path.join(WORKSPACE, "project", "recomp", "cache")
INC_PC32   = os.path.join(WORKSPACE, "tools", "pcrecomp", "runtime", "recomp32")
INC_PCCPU  = os.path.join(WORKSPACE, "tools", "pcrecomp", "runtime", "recomp32_cpu")
INC_ZYDIS  = os.path.join(WORKSPACE, "project", "third_party", "zydis", "amalgamated-dist")
INC_FAUDIO = os.path.join(WORKSPACE, "project", "third_party", "FAudio", "include")
SRC_FAUDIO = os.path.join(WORKSPACE, "project", "third_party", "FAudio", "src")
ORDER_FILE = os.path.join(WORKSPACE, "project", "recomp", "link", "hot_symbol_order.txt")
PROD_SO    = os.path.join(WORKSPACE, "project", "recomp", "link", "libTESV.so")
ANDROID_BUILD = os.path.join(WORKSPACE, "project", "android", "build")
PROD_APK   = os.path.join(ANDROID_BUILD, "skyrecom-le-exp-malvyr9-ab-m1.apk")
PGO_APK    = os.path.join(ANDROID_BUILD, "skyrecom-le-pgo-collector.apk")

PGO_DIR    = os.path.join(WORKSPACE, "project", "recomp", "pgo_gen")
PGO_AOT    = os.path.join(PGO_DIR, "aot_obj")
PGO_RT     = os.path.join(PGO_DIR, "rt_obj")
PGO_SO     = os.path.join(PGO_DIR, "libTESV.so")
PGO_RSP    = os.path.join(PGO_DIR, "pgo_objects.rsp")

OBJCOPY    = os.path.join(NDK_BIN, "llvm-objcopy.exe")
LLVM_NM    = os.path.join(NDK_BIN, "llvm-nm.exe")
READELF    = os.path.join(NDK_BIN, "llvm-readelf.exe")
HOME_DIR   = str(Path.home())

# Locate NDK 29 clang_rt profile static library for aarch64-android
_NDK_LLVM_ROOT = os.path.dirname(NDK_BIN)
PROFILE_RT_LIB = None
for _r, _, _fs in os.walk(os.path.join(_NDK_LLVM_ROOT, "lib", "clang")):
    for _fn in _fs:
        if _fn == "libclang_rt.profile-aarch64-android.a":
            PROFILE_RT_LIB = os.path.join(_r, _fn)
            break
    if PROFILE_RT_LIB:
        break
assert PROFILE_RT_LIB and os.path.isfile(PROFILE_RT_LIB), "Missing libclang_rt.profile-aarch64-android.a"

PGO_FLAGS = [
    "-fprofile-generate",
    "-fprofile-update=atomic",
]

AOT_CFLAGS = [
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
    *PGO_FLAGS,
    "-fPIC",
    f"-ffile-prefix-map={WORKSPACE}=.",
    f"-ffile-prefix-map={HOME_DIR}=.",
    f"-fmacro-prefix-map={WORKSPACE}=.",
    f"-fmacro-prefix-map={HOME_DIR}=.",
    f"-I{PGO_DIR}",
    f"-I{CACHE_DIR}",
    f"-I{INC_OVR}",
    f"-I{INC_RT}",
    f"-I{INC_HDR}",
    f"-I{INC_PC32}",
    f"-I{INC_PCCPU}",
    "-Wno-implicit-function-declaration",
    "-Wno-macro-redefined",
]

RT_SRC_FILES = [
    "memory.c", "tls.c", "cpu_state.c", "dispatcher.c",
    "sync.c", "vfs.c", "window.c", "bink.c", "input.c",
    "audio.c", "d3d9_bridge.c", "d3dx9_hlsl.c", "d3dx9_math.c", "launcher_config.c",
    "win32_imports.c", "win32_pe_bridges.c", "pe_dll_loader.c", "zydis_wrapper.c",
    "x86_vm.c", "x86_vm_fpu_sse.c", "x86_jit_arm64.c", "text_patch_tracker.c",
    "pe_loader.c", "winmain_interceptor.c", "are_engine.c", "neon_overrides.c", "skse_bridge.c",
]

RT_CFLAGS = [
    "--target=aarch64-linux-android28",
    "-march=armv8-a",
    "-mtune=generic",
    "-O3",
    "-ffunction-sections",
    "-fno-asynchronous-unwind-tables",
    "-fno-unwind-tables",
    "-fno-math-errno",
    "-fomit-frame-pointer",
    "-moutline-atomics",
    "-ffixed-x27",
    "-ffixed-x28",
    *PGO_FLAGS,
    "-fPIC",
    f"-ffile-prefix-map={WORKSPACE}=.",
    f"-ffile-prefix-map={HOME_DIR}=.",
    f"-fmacro-prefix-map={WORKSPACE}=.",
    f"-fmacro-prefix-map={HOME_DIR}=.",
    f"-I{INC_OVR}",
    f"-I{SHIM_DIR}",
    f"-I{DIRECTX_INC}",
    f"-I{INC_FAUDIO}",
    f"-I{SRC_FAUDIO}",
    f"-I{INC_RT}",
    f"-I{INC_ZYDIS}",
    f"-I{INC_PC32}",
    f"-I{INC_PCCPU}",
]


def discover_hot_chunks():
    hot_txt = open(ORDER_FILE, "r", encoding="utf-8").read().splitlines()
    hot_subs = set(s.strip() for s in hot_txt if s.strip().startswith("sub_"))
    pat = re.compile(r"SKYRECOM_AOT_DECL\((sub_[0-9A-Fa-f]{8})\)\s*\{")
    hot_chunks = []
    for fn in sorted(os.listdir(HOT_SRC)):
        if not fn.endswith(".c"):
            continue
        p = os.path.join(HOT_SRC, fn)
        txt = open(p, "r", encoding="utf-8", errors="ignore").read()
        for m in pat.finditer(txt):
            if m.group(1) in hot_subs:
                hot_chunks.append(fn)
                break
    return hot_chunks


def build_pch():
    pch_h = os.path.join(PGO_DIR, "pgo_gate_pch.h")
    pch_out = os.path.join(PGO_DIR, "pgo_gate_pch.h.pch")
    with open(pch_h, "w", encoding="utf-8") as f:
        f.write('#define RECOMP_GENERATED_CODE\n#include "recomp_types.h"\n#include "recomp_funcs_swift.h"\n#include <math.h>\n#include <string.h>\n')
    r = subprocess.run([NDK_CLANG, *AOT_CFLAGS, "-x", "c-header", pch_h, "-o", pch_out],
                       capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError(f"PCH failed:\n{r.stderr}")
    return pch_out


def compile_one_aot(fn, pch_out):
    src = os.path.join(HOT_SRC, fn)
    dst = os.path.join(PGO_AOT, fn[:-2] + ".o")
    if os.path.isfile(dst) and os.path.getsize(dst) > 100:
        return ("cached", fn, "")
    cmd = [NDK_CLANG, *AOT_CFLAGS, "-include-pch", pch_out, "-c", src, "-o", dst]
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=20)
    except subprocess.TimeoutExpired:
        if os.path.exists(dst):
            try: os.remove(dst)
            except OSError: pass
        return ("timeout", fn, "LLVM21 PGO pass timeout >20s; falling back to production .o")
    if r.returncode != 0:
        if os.path.exists(dst):
            try: os.remove(dst)
            except OSError: pass
        return ("error", fn, r.stderr[:400])
    return ("ok", fn, "")


def compile_one_rt(fn):
    src = os.path.join(RT_SRC, fn)
    dst = os.path.join(PGO_RT, fn[:-2] + ".o")
    if os.path.isfile(dst) and os.path.getsize(dst) > 100 and os.path.getmtime(dst) >= os.path.getmtime(src):
        return ("cached", fn, "")
    extra = ["-DSKYRECOM_PINNED_REGS"] if fn == "neon_overrides.c" else []
    cmd = [NDK_CLANG, *RT_CFLAGS, *extra, "-c", src, "-o", dst]
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=60)
    except subprocess.TimeoutExpired:
        return ("error", fn, "timeout >60s on runtime file")
    if r.returncode != 0:
        return ("error", fn, r.stderr[:500])
    return ("ok", fn, "")


def _func_location(obj_path, name):
    secs = {}
    out = subprocess.run([READELF, "-SW", obj_path], capture_output=True, text=True, check=True).stdout
    for m in re.finditer(r"\[\s*(\d+)\]\s+(\S+)\s+\S+\s+[0-9a-fA-F]+", out):
        secs[int(m.group(1))] = m.group(2)
    out = subprocess.run([READELF, "-sW", obj_path], capture_output=True, text=True, check=True).stdout
    for line in out.splitlines():
        p = line.split()
        if len(p) >= 8 and p[7] == name and p[3] == "FUNC":
            return secs[int(p[6])], int(p[1], 16)
    return None


def patch_overrides_in_pgo_aot():
    """Apply exact same weaken/alias-hook symbol overrides as apply_override_syms.py ONLY to PGO_AOT .o files."""
    # Parse WEAKEN, REDEFINE, KNOWN_FILES from apply_override_syms.py cleanly without executing its main loop
    apply_path = os.path.join(WORKSPACE, "project", "scripts", "apply_override_syms.py")
    src = open(apply_path, "r", encoding="utf-8").read()
    ns = {"__file__": apply_path}
    # Extract up to GEN_DIR = ...
    cut = src.index("GEN_DIR =")
    exec(src[:cut], ns)
    weaken = set(ns["WEAKEN"])
    redefine = set(ns["REDEFINE"])
    target_syms = weaken | redefine

    patched = 0
    for obj_fn in sorted(os.listdir(PGO_AOT)):
        if not obj_fn.endswith(".o"):
            continue
        obj_path = os.path.join(PGO_AOT, obj_fn)
        nm = subprocess.run([LLVM_NM, obj_path], capture_output=True, text=True, check=True).stdout
        defined = {}
        for line in nm.splitlines():
            parts = line.split()
            if len(parts) >= 3 and (parts[2] in target_syms or parts[2].endswith("_orig")):
                defined[parts[2]] = parts[1]
        if not defined:
            continue
        weak_flags = []
        for sym, kind in defined.items():
            if sym in weaken:
                if kind == "T":
                    weak_flags.append(f"--weaken-symbol={sym}")
                    patched += 1
            elif sym in redefine:
                orig = f"{sym}_orig"
                if defined.get(orig) in ("T", "W") and kind == "W":
                    continue
                loc = _func_location(obj_path, sym)
                if loc is None:
                    raise RuntimeError(f"PGO patch: cannot locate FUNC {sym} in {obj_fn}")
                sec, val = loc
                subprocess.run([OBJCOPY, f"--weaken-symbol={sym}",
                                f"--add-symbol={orig}={sec}:0x{val:x},function,global", obj_path], check=True)
                patched += 1
        if weak_flags:
            subprocess.run([OBJCOPY, *weak_flags, obj_path], check=True)
    print(f"[PGO] Patched {patched} override symbols in {PGO_AOT}")


def main():
    t0 = time.time()
    os.makedirs(PGO_AOT, exist_ok=True)
    os.makedirs(PGO_RT, exist_ok=True)
    # Resume cleanly: skip chunks already known to timeout in pgo_skipped_chunks.txt
    prev_skip_file = os.path.join(PGO_DIR, "pgo_skipped_chunks.txt")
    prev_skipped = set()
    if os.path.isfile(prev_skip_file):
        prev_skipped = set(x.strip() for x in open(prev_skip_file, "r", encoding="utf-8").read().splitlines() if x.strip())

    print("=== SKYRECOM LE: BUILD PGO COLLECTOR APK (-fprofile-generate) ===", flush=True)
    print(f"Profile RT: {PROFILE_RT_LIB}", flush=True)
    if "--package-only" in sys.argv and os.path.isfile(PGO_SO):
        print(f"=== SKYRECOM LE: PACKAGING EXISTING PGO libTESV.so ({os.path.getsize(PGO_SO):,} bytes) ===", flush=True)
    else:
        hot_chunks = discover_hot_chunks()
        run_chunks = [fn for fn in hot_chunks if fn not in prev_skipped]
        print(f"Hot AOT chunks to instrument: {len(run_chunks)} / {len(hot_chunks)} (prev_skipped={len(prev_skipped)})", flush=True)

        print("[1/5] Building/checking PGO PCH...", flush=True)
        pch_out = os.path.join(PGO_DIR, "pgo_gate_pch.h.pch")
        if not os.path.isfile(pch_out):
            pch_out = build_pch()

        print(f"[2/5] Compiling {len(run_chunks)} hot AOT chunks + {len(RT_SRC_FILES)} runtime files (5 workers, 20s PGO guard)...", flush=True)
        t_c0 = time.time()
        errs = []
        skipped = list(prev_skipped)
        cached_n = 0
        ok_n = 0
        with ThreadPoolExecutor(max_workers=5) as ex:
            futs = [ex.submit(compile_one_rt, fn) for fn in RT_SRC_FILES]
            futs += [ex.submit(compile_one_aot, fn, pch_out) for fn in run_chunks]
            done = 0
            total = len(futs)
            for fut in as_completed(futs):
                done += 1
                st, fn, msg = fut.result()
                if st == "error":
                    errs.append((fn, msg))
                elif st == "timeout":
                    skipped.append(fn)
                elif st == "cached":
                    cached_n += 1
                else:
                    ok_n += 1
                if done % 150 == 0 or done == total:
                    print(f"  Progress {done}/{total} (ok={ok_n} cached={cached_n} skipped={len(skipped)} err={len(errs)}) [{time.time() - t_c0:.1f}s]", flush=True)
        with open(os.path.join(PGO_DIR, "pgo_skipped_chunks.txt"), "w", encoding="utf-8") as sf:
            for fn in sorted(skipped):
                sf.write(fn + "\n")
        print(f"  Summary: instrumented={ok_n + cached_n - len(RT_SRC_FILES)} AOT + {len(RT_SRC_FILES)} runtime | skipped_timeout={len(skipped)}", flush=True)
        if errs:
            for fn, msg in errs[:10]:
                print(f"ERROR compiling {fn}:\n{msg}", flush=True)
            sys.exit(1)

        print("[3/5] Applying override symbol patches on PGO AOT objects...", flush=True)
        patch_overrides_in_pgo_aot()

        print("[4/5] Linking instrumented libTESV.so...", flush=True)
        pgo_aot_set = set(os.listdir(PGO_AOT))
        pgo_rt_set  = set(os.listdir(PGO_RT))
        all_objs = []
        for fn in sorted(os.listdir(RT_OBJ_PRD)):
            if not fn.endswith(".o"):
                continue
            p = os.path.join(PGO_RT, fn) if fn in pgo_rt_set else os.path.join(RT_OBJ_PRD, fn)
            all_objs.append(p.replace("\\", "/"))
        for fn in sorted(os.listdir(MASS_OBJ)):
            if not fn.endswith(".o"):
                continue
            p = os.path.join(PGO_AOT, fn) if fn in pgo_aot_set else os.path.join(MASS_OBJ, fn)
            all_objs.append(p.replace("\\", "/"))

        with open(PGO_RSP, "w", encoding="utf-8") as f:
            for p in all_objs:
                f.write(f'"{p}"\n')

        thinlto_cache = os.path.join(WORKSPACE, "project", "recomp", "cache", "thinlto_cache")
        os.makedirs(thinlto_cache, exist_ok=True)
        cmd_link = [
            NDK_CLANG,
            "--target=aarch64-linux-android28",
            "-shared",
            f"@{PGO_RSP}",
            PROFILE_RT_LIB,
            "-o", PGO_SO,
            "-Wl,-soname,libTESV.so",
            "-Wl,-Bsymbolic",
            "-Wl,-z,max-page-size=16384",
            "-Wl,--no-undefined",
            "-Wl,--lto-O3",
            "-Wl,--thinlto-jobs=5",
            f"-Wl,--thinlto-cache-dir={thinlto_cache}",
            "-Wl,-u,__llvm_profile_write_file",
            "-Wl,-u,__llvm_profile_set_filename",
            "-lm", "-lc", "-ldl",
        ]
        t_l0 = time.time()
        r = subprocess.run(cmd_link, capture_output=True, text=True)
        if r.returncode != 0:
            print("LINK FAILED:\n" + r.stderr[:2500])
            sys.exit(1)
        print(f"  Linked {PGO_SO} ({os.path.getsize(PGO_SO):,} bytes) in {time.time() - t_l0:.2f}s", flush=True)

    print("[5/5] Packaging skyrecom-le-pgo-collector.apk (preserving production libTESV.so & APK)...")
    bak_so = PROD_SO + ".pgo_prod_bak"
    bak_apk = PROD_APK + ".pgo_prod_bak"
    shutil.copy2(PROD_SO, bak_so)
    if os.path.exists(PROD_APK):
        shutil.copy2(PROD_APK, bak_apk)
    try:
        shutil.copy2(PGO_SO, PROD_SO)
        r_apk = subprocess.run([sys.executable, os.path.join(WORKSPACE, "project", "scripts", "build_android_apk.py")],
                               check=False)
        if r_apk.returncode != 0:
            raise RuntimeError(f"build_android_apk.py failed with rc={r_apk.returncode}")
        shutil.copy2(PROD_APK, PGO_APK)
    finally:
        # Always restore untouched production libTESV.so and production APK!
        shutil.move(bak_so, PROD_SO)
        if os.path.exists(bak_apk):
            shutil.move(bak_apk, PROD_APK)

    print(f"\nSUCCESS: {PGO_APK} ({os.path.getsize(PGO_APK):,} bytes) in {time.time() - t0:.1f}s")
    print("Production libTESV.so and skyrecom-le-exp-malvyr9-ab-m1.apk restored untouched.")


if __name__ == "__main__":
    main()
