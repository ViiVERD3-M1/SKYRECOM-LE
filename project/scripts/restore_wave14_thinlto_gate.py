"""
SKYRECOM LE — Restore Wave 14 ThinLTO-O3 on the Top 900 Hottest Non-Override AOT Chunks
with SKYRECOM_TEXT_PATCH_GATE_ENABLED + Clang PCH (5 workers max).
"""
import os
import re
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

BASE_O3 = [
    "--target=aarch64-linux-android28",
    "-march=armv8-a",
    "-mtune=generic",
    "-O3",
    "-ffunction-sections",
    "-fno-asynchronous-unwind-tables",
    "-fno-unwind-tables",
    "-fno-math-errno",
    "-fomit-frame-pointer",
    "-fvisibility=hidden",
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

def main():
    t0 = time.time()
    aos_txt = Path(os.path.join(WORKSPACE, "project", "scripts", "apply_override_syms.py")).read_text(encoding="utf-8")
    ovr_syms = set(re.findall(r'"(sub_[0-9A-Fa-f]{8})"', aos_txt))

    order_path = os.path.join(WORKSPACE, "project", "recomp", "link", "hot_symbol_order.txt")
    hot_order = [l.strip() for l in Path(order_path).read_text().splitlines() if l.strip().startswith("sub_")]
    hot_rank = {s: i for i, s in enumerate(hot_order)}

    chunk_best = []
    ovr_chunks = set()
    for fn in sorted(os.listdir(HOT_SRC)):
        if not (fn.startswith("recomp_") and fn.endswith(".c")):
            continue
        txt = Path(os.path.join(HOT_SRC, fn)).read_text(errors="ignore")
        decls = re.findall(r"SKYRECOM_AOT_DECL\((sub_[0-9A-Fa-f]{8})\)", txt)
        if any(d in ovr_syms for d in decls):
            ovr_chunks.add(fn)
        ranks = [hot_rank[d] for d in decls if d in hot_rank]
        if ranks:
            chunk_best.append((min(ranks), fn))
    chunk_best.sort()
    selected = [fn for _, fn in chunk_best if fn not in ovr_chunks][:822]

    # Build O3+ThinLTO+SLP Clang PCH
    pch_h = os.path.join(CACHE_DIR, "hot_gate_o3_lto_pch.h")
    pch_slp = os.path.join(CACHE_DIR, "hot_gate_o3_lto_slp.h.pch")
    Path(pch_h).write_text(
        '#define RECOMP_GENERATED_CODE\n#include "recomp_types.h"\n#include "recomp_funcs_swift.h"\n#include <math.h>\n#include <string.h>\n',
        encoding="utf-8"
    )
    r_pch = subprocess.run(
        [NDK_CLANG, *BASE_O3, "-fslp-vectorize", "-flto=thin", "-x", "c-header", pch_h, "-o", pch_slp],
        capture_output=True, text=True
    )
    use_pch = (r_pch.returncode == 0)
    print(f"PCH O3+ThinLTO build ok={use_pch} ({os.path.getsize(pch_slp) if use_pch else 0:,} B)", flush=True)
    if not use_pch:
        print("PCH stderr:", r_pch.stderr[:300], flush=True)

    todo = []
    already_bc = 0
    for fn in selected:
        obj = os.path.join(MASS_OBJ, fn[:-2] + ".o")
        if os.path.exists(obj) and Path(obj).read_bytes()[:4] == b"BC\xc0\xde":
            already_bc += 1
        else:
            todo.append(fn)

    print(f"ThinLTO-O3 restore: already_bc={already_bc}, remaining={len(todo)} (total={len(selected)}, 5 workers, PCH={use_pch})", flush=True)

    def compile_one(fn):
        src = os.path.join(HOT_SRC, fn)
        obj = os.path.join(MASS_OBJ, fn[:-2] + ".o")
        txt = Path(src).read_text(errors="ignore")
        has_unmatched_xmm_shift = bool(re.search(r"_xmm\[\d+\]\.u(?:32|64)\[\d+\]\s*>>\s*(?:31|63)", txt))
        if has_unmatched_xmm_shift:
            cmd = [NDK_CLANG, *BASE_O3, "-fno-slp-vectorize", "-flto=thin", "-c", src, "-o", obj]
            slp = "fb"
        else:
            pch_args = ["-include-pch", pch_slp] if use_pch else []
            cmd = [NDK_CLANG, *BASE_O3, "-fslp-vectorize", "-flto=thin", *pch_args, "-c", src, "-o", obj]
            slp = "slp"
        try:
            r = subprocess.run(cmd, capture_output=True, text=True, timeout=45)
        except subprocess.TimeoutExpired:
            base_o2 = [("-O2" if a == "-O3" else a) for a in BASE_O3]
            cmd_fb = [NDK_CLANG, *base_o2, "-fno-slp-vectorize", "-flto=thin", "-c", src, "-o", obj]
            r = subprocess.run(cmd_fb, capture_output=True, text=True, timeout=180)
            slp = "fb"
        if r.returncode != 0:
            return (fn, slp, r.stderr)
        return (fn, slp, None)

    done = slp_on = slp_fb = 0
    errs = []
    with ThreadPoolExecutor(max_workers=5) as ex:
        futs = [ex.submit(compile_one, fn) for fn in todo]
        for fut in as_completed(futs):
            fn, slp, err = fut.result()
            done += 1
            if err:
                errs.append((fn, err))
            elif slp == "slp":
                slp_on += 1
            else:
                slp_fb += 1
            if done % 100 == 0 or done == len(todo):
                dt = time.time() - t0
                print(f"  ThinLTO-O3 PCH progress: {already_bc + done}/{len(selected)} (new_slp={slp_on}, fb={slp_fb}, fail={len(errs)}) | {dt:.1f}s", flush=True)

    if errs:
        for fn, e in errs[:5]:
            print("FAIL:", fn, e[:400])
        sys.exit(1)
    print(f"DONE: All {len(selected)} Wave 14 ThinLTO-O3 hot chunks restored in {time.time()-t0:.1f}s!", flush=True)

if __name__ == "__main__":
    main()
