"""
SKYRECOM LE — Build PGO-Optimized Production APK (-fprofile-use)
Recompiles the 1,478 profiled hot AOT chunks + all 27 ARM64 runtime files with
-fprofile-use=<pgo_skyrim.profdata> into an isolated dir (project/recomp/pgo_use/),
applies override symbol patches, links a zero-instrumentation libTESV.so with
hot_symbol_order.txt + ThinLTO cache, and packages skyrecom-le-pgo-optimized.apk
(preserving untouched baseline objects & APK for clean A/B verification).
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

HOT_SRC       = os.path.join(WORKSPACE, "project", "recomp", "hot_src")
MASS_OBJ      = os.path.join(WORKSPACE, "project", "recomp", "objects", "mass")
RT_SRC        = os.path.join(WORKSPACE, "project", "runtime", "src")
RT_OBJ_PRD    = os.path.join(WORKSPACE, "project", "runtime", "obj_arm64")
INC_OVR       = os.path.join(WORKSPACE, "project", "runtime", "include", "recomp_override")
INC_RT        = os.path.join(WORKSPACE, "project", "runtime", "include")
SHIM_DIR      = os.path.join(INC_RT, "d3d9_shim")
DIRECTX_INC   = os.path.join(INC_RT, "directx")
INC_HDR       = os.path.join(WORKSPACE, "project", "recomp", "headers")
CACHE_DIR     = os.path.join(WORKSPACE, "project", "recomp", "cache")
INC_PC32      = os.path.join(WORKSPACE, "tools", "pcrecomp", "runtime", "recomp32")
INC_PCCPU     = os.path.join(WORKSPACE, "tools", "pcrecomp", "runtime", "recomp32_cpu")
INC_ZYDIS     = os.path.join(WORKSPACE, "project", "third_party", "zydis", "amalgamated-dist")
INC_FAUDIO    = os.path.join(WORKSPACE, "project", "third_party", "FAudio", "include")
SRC_FAUDIO    = os.path.join(WORKSPACE, "project", "third_party", "FAudio", "src")
ORDER_FILE    = os.path.join(WORKSPACE, "project", "recomp", "link", "hot_symbol_order.txt")
PROD_SO       = os.path.join(WORKSPACE, "project", "recomp", "link", "libTESV.so")
ANDROID_BUILD = os.path.join(WORKSPACE, "project", "android", "build")
PROD_APK      = os.path.join(ANDROID_BUILD, "skyrecom-le-exp-malvyr9-ab-m1.apk")
PGO_OPT_APK   = os.path.join(ANDROID_BUILD, "skyrecom-le-pgo-optimized.apk")

PGO_GEN_DIR   = os.path.join(WORKSPACE, "project", "recomp", "pgo_gen")
PGO_GEN_AOT   = os.path.join(PGO_GEN_DIR, "aot_obj")
PROFDATA      = os.path.join(PGO_GEN_DIR, "pgo_skyrim.profdata")

PGO_USE_DIR   = os.path.join(WORKSPACE, "project", "recomp", "pgo_use")
PGO_USE_AOT   = os.path.join(PGO_USE_DIR, "aot_obj")
PGO_USE_RT    = os.path.join(PGO_USE_DIR, "rt_obj")
PGO_USE_SO    = os.path.join(PGO_USE_DIR, "libTESV.so")
PGO_USE_RSP   = os.path.join(PGO_USE_DIR, "pgo_use_objects.rsp")

OBJCOPY       = os.path.join(NDK_BIN, "llvm-objcopy.exe")
LLVM_NM       = os.path.join(NDK_BIN, "llvm-nm.exe")
READELF       = os.path.join(NDK_BIN, "llvm-readelf.exe")
HOME_DIR      = str(Path.home())

assert os.path.isfile(PROFDATA), f"Missing merged profdata: {PROFDATA}"

PGO_USE_FLAGS = [
    f"-fprofile-use={PROFDATA}",
    "-Wno-profile-instr-unprofiled",
    "-Wno-profile-instr-out-of-date",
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
    *PGO_USE_FLAGS,
    "-fPIC",
    f"-ffile-prefix-map={WORKSPACE}=.",
    f"-ffile-prefix-map={HOME_DIR}=.",
    f"-fmacro-prefix-map={WORKSPACE}=.",
    f"-fmacro-prefix-map={HOME_DIR}=.",
    f"-I{PGO_USE_DIR}",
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
    *PGO_USE_FLAGS,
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


def build_pch():
    pch_h = os.path.join(PGO_USE_DIR, "pgo_use_pch.h")
    pch_out = os.path.join(PGO_USE_DIR, "pgo_use_pch.h.pch")
    with open(pch_h, "w", encoding="utf-8") as f:
        f.write('#define RECOMP_GENERATED_CODE\n#include "recomp_types.h"\n#include "recomp_funcs_swift.h"\n#include <math.h>\n#include <string.h>\n')
    r = subprocess.run([NDK_CLANG, *AOT_CFLAGS, "-x", "c-header", pch_h, "-o", pch_out],
                       capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError(f"PCH failed:\n{r.stderr}")
    return pch_out


def compile_one_aot(fn, pch_out):
    src = os.path.join(HOT_SRC, fn)
    dst = os.path.join(PGO_USE_AOT, fn[:-2] + ".o")
    if os.path.isfile(dst) and os.path.getsize(dst) > 100:
        return ("cached", fn, "")
    cmd = [NDK_CLANG, *AOT_CFLAGS, "-include-pch", pch_out, "-c", src, "-o", dst]
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=30)
    except subprocess.TimeoutExpired:
        if os.path.exists(dst):
            try: os.remove(dst)
            except OSError: pass
        return ("timeout", fn, "timeout >30s")
    if r.returncode != 0:
        if os.path.exists(dst):
            try: os.remove(dst)
            except OSError: pass
        return ("error", fn, r.stderr[:400])
    return ("ok", fn, "")


def compile_one_rt(fn):
    src = os.path.join(RT_SRC, fn)
    dst = os.path.join(PGO_USE_RT, fn[:-2] + ".o")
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


def patch_overrides_in_pgo_use():
    apply_path = os.path.join(WORKSPACE, "project", "scripts", "apply_override_syms.py")
    src = open(apply_path, "r", encoding="utf-8").read()
    ns = {"__file__": apply_path}
    cut = src.index("GEN_DIR =")
    exec(src[:cut], ns)
    weaken = set(ns["WEAKEN"])
    redefine = set(ns["REDEFINE"])
    target_syms = weaken | redefine
    # Ensure any non-profiled ELF chunk containing an override (e.g. recomp_0540.o for zlib) is staged
    # into PGO_USE_AOT before patching so MASS_OBJ remains untouched and overrides always win at link time.
    known_files = ns.get("KNOWN_FILES", {})
    for sym in target_syms:
        kfn = known_files.get(sym)
        if not kfn:
            continue
        dst_obj = os.path.join(PGO_USE_AOT, kfn)
        src_obj = os.path.join(MASS_OBJ, kfn)
        if not os.path.isfile(dst_obj) and os.path.isfile(src_obj):
            with open(src_obj, "rb") as _f:
                if _f.read(4) == b"\x7fELF":
                    shutil.copy2(src_obj, dst_obj)

    patched = 0
    for obj_fn in sorted(os.listdir(PGO_USE_AOT)):
        if not obj_fn.endswith(".o"):
            continue
        obj_path = os.path.join(PGO_USE_AOT, obj_fn)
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
                    raise RuntimeError(f"PGO-USE patch: cannot locate FUNC {sym} in {obj_fn}")
                sec, val = loc
                subprocess.run([OBJCOPY, f"--weaken-symbol={sym}",
                                f"--add-symbol={orig}={sec}:0x{val:x},function,global", obj_path], check=True)
                patched += 1
        if weak_flags:
            subprocess.run([OBJCOPY, *weak_flags, obj_path], check=True)
    print(f"[PGO-USE] Patched {patched} override symbols in {PGO_USE_AOT}", flush=True)


def main():
    t0 = time.time()
    os.makedirs(PGO_USE_AOT, exist_ok=True)
    os.makedirs(PGO_USE_RT, exist_ok=True)

    # Compile the exact set of 1,478 hot chunks that were successfully instrumented in pgo_gen/aot_obj
    profiled_chunks = sorted([fn[:-2] + ".c" for fn in os.listdir(PGO_GEN_AOT) if fn.endswith(".o")])
    print("=== SKYRECOM LE: BUILD PGO-OPTIMIZED APK (-fprofile-use) ===", flush=True)
    print(f"Profdata: {PROFDATA} ({os.path.getsize(PROFDATA):,} bytes)", flush=True)
    print(f"Hot AOT chunks with PGO profile: {len(profiled_chunks)} + {len(RT_SRC_FILES)} runtime files", flush=True)

    print("[1/5] Building PGO-USE PCH...", flush=True)
    pch_out = build_pch()

    print(f"[2/5] Compiling {len(profiled_chunks)} hot AOT chunks + {len(RT_SRC_FILES)} runtime files (5 workers)...", flush=True)
    t_c0 = time.time()
    errs = []
    timeouts = []
    ok_n = cached_n = 0
    with ThreadPoolExecutor(max_workers=5) as ex:
        futs = [ex.submit(compile_one_rt, fn) for fn in RT_SRC_FILES]
        futs += [ex.submit(compile_one_aot, fn, pch_out) for fn in profiled_chunks]
        done = 0
        total = len(futs)
        for fut in as_completed(futs):
            done += 1
            st, fn, msg = fut.result()
            if st == "error":
                errs.append((fn, msg))
            elif st == "timeout":
                timeouts.append(fn)
            elif st == "cached":
                cached_n += 1
            else:
                ok_n += 1
            if done % 150 == 0 or done == total:
                print(f"  Progress {done}/{total} (ok={ok_n} cached={cached_n} timeout={len(timeouts)} err={len(errs)}) [{time.time() - t_c0:.1f}s]", flush=True)
    if errs:
        for fn, msg in errs[:10]:
            print(f"ERROR compiling {fn}:\n{msg}", flush=True)
        sys.exit(1)

    print("[3/5] Applying override symbol patches on PGO-USE AOT objects...", flush=True)
    patch_overrides_in_pgo_use()

    print("[4/5] Linking PGO-optimized libTESV.so (zero instrumentation)...", flush=True)
    pgo_aot_set = set(os.listdir(PGO_USE_AOT))
    pgo_rt_set  = set(os.listdir(PGO_USE_RT))
    all_objs = []
    for fn in sorted(os.listdir(RT_OBJ_PRD)):
        if not fn.endswith(".o"):
            continue
        p = os.path.join(PGO_USE_RT, fn) if fn in pgo_rt_set else os.path.join(RT_OBJ_PRD, fn)
        all_objs.append(p.replace("\\", "/"))
    for fn in sorted(os.listdir(MASS_OBJ)):
        if not fn.endswith(".o"):
            continue
        p = os.path.join(PGO_USE_AOT, fn) if fn in pgo_aot_set else os.path.join(MASS_OBJ, fn)
        all_objs.append(p.replace("\\", "/"))

    with open(PGO_USE_RSP, "w", encoding="utf-8") as f:
        for p in all_objs:
            f.write(f'"{p}"\n')

    thinlto_cache = os.path.join(WORKSPACE, "project", "recomp", "cache", "thinlto_cache")
    os.makedirs(thinlto_cache, exist_ok=True)
    cmd_link = [
        NDK_CLANG,
        "--target=aarch64-linux-android28",
        "-shared",
        f"@{PGO_USE_RSP}",
        "-o", PGO_USE_SO,
        "-Wl,-soname,libTESV.so",
        "-Wl,-Bsymbolic",
        "-Wl,-z,max-page-size=16384",
        "-Wl,--no-undefined",
        "-Wl,--lto-O3",
        "-Wl,--thinlto-jobs=5",
        f"-Wl,--thinlto-cache-dir={thinlto_cache}",
        f"-Wl,--symbol-ordering-file={ORDER_FILE}",
        "-Wl,--no-warn-symbol-ordering",
        "-lm", "-lc", "-ldl", "-lz",
    ]
    t_l0 = time.time()
    r = subprocess.run(cmd_link, capture_output=True, text=True)
    if r.returncode != 0:
        print("LINK FAILED:\n" + r.stderr[:2500], flush=True)
        sys.exit(1)
    print(f"  Linked {PGO_USE_SO} ({os.path.getsize(PGO_USE_SO):,} bytes) in {time.time() - t_l0:.2f}s", flush=True)

    print("[5/5] Packaging skyrecom-le-pgo-optimized.apk...", flush=True)
    bak_so = PROD_SO + ".pgo_use_bak"
    bak_apk = PROD_APK + ".pgo_use_bak"
    shutil.copy2(PROD_SO, bak_so)
    if os.path.exists(PROD_APK):
        shutil.copy2(PROD_APK, bak_apk)
    try:
        shutil.copy2(PGO_USE_SO, PROD_SO)
        r_apk = subprocess.run([sys.executable, os.path.join(WORKSPACE, "project", "scripts", "build_android_apk.py")],
                               check=False)
        if r_apk.returncode != 0:
            raise RuntimeError(f"build_android_apk.py failed with rc={r_apk.returncode}")
        shutil.copy2(PROD_APK, PGO_OPT_APK)
    finally:
        shutil.move(bak_so, PROD_SO)
        if os.path.exists(bak_apk):
            shutil.move(bak_apk, PROD_APK)

    print(f"\nSUCCESS: {PGO_OPT_APK} ({os.path.getsize(PGO_OPT_APK):,} bytes) in {time.time() - t0:.1f}s", flush=True)


if __name__ == "__main__":
    main()
