#!/usr/bin/env python3
"""
SKYRECOM LE — Mission 06 Desktop Lab Native Host Builder (Windows x64 Clang)

Compiles the EXACT canonical 6,914 AOT C chunks + 11 canonical runtime C modules
+ m06_host_lab_driver.c with Clang PCH, content-hash cache, and <= 5 workers,
producing project/runtime/bin/skyrecom_host_lab.exe.
"""

import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import argparse
import glob
import hashlib
import json
import os
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor, as_completed

WORKSPACE = _SKYRECOM_WS
HOST_CLANG = r"C:\Program Files\LLVM\bin\clang.exe"

INC_OVERRIDE = os.path.join(WORKSPACE, "project", "runtime", "include", "recomp_override")
INC_RECOMP32 = os.path.join(WORKSPACE, "tools", "pcrecomp", "runtime", "recomp32")
INC_RECOMP32_CPU = os.path.join(WORKSPACE, "tools", "pcrecomp", "runtime", "recomp32_cpu")
INC_HEADERS = os.path.join(WORKSPACE, "project", "recomp", "generated", "headers")
INC_RUNTIME = os.path.join(WORKSPACE, "project", "runtime", "include")

PILOT_GEN_DIR = os.path.join(WORKSPACE, "project", "recomp", "generated", "pilot")
GEN_DIR = os.path.join(WORKSPACE, "project", "recomp", "generated", "campaign")
MASS_OBJ_DIR = os.path.join(WORKSPACE, "project", "recomp", "objects", "mass")
HOST_OBJ_DIR = os.path.join(WORKSPACE, "project", "recomp", "objects_host")
CACHE_JSON = os.path.join(WORKSPACE, "project", "recomp", "cache", "host_lab_cache.json")
OUT_EXE = os.path.join(WORKSPACE, "project", "runtime", "bin", "skyrecom_host_lab.exe")
DRIVER_C = os.path.join(WORKSPACE, "project", "runtime", "tests", "m06_host_lab_driver.c")
RUNTIME_SRC_DIR = os.path.join(WORKSPACE, "project", "runtime", "src")
RUNTIME_SRCS = [
    "memory.c", "tls.c", "cpu_state.c", "dispatcher.c", "dispatch_table_gen.c",
    "sync.c", "vfs.c", "window.c", "bink.c", "d3d9_bridge.c", "d3dx9_math.c", "launcher_config.c", "win32_imports.c", "pe_loader.c", "winmain_interceptor.c", "are_engine.c",
]

HOST_CFLAGS = [
    "-O0",
    "-D_CRT_SECURE_NO_WARNINGS",
    "-DRECOMP_LOCAL_REGS",
    "-DRECOMP_TRACE",
    "-Wno-everything",
]


def sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while chunk := f.read(65536):
            h.update(chunk)
    return h.hexdigest()


def compute_env_hash() -> str:
    hdrs = []
    for d in (INC_OVERRIDE, INC_RECOMP32, INC_RECOMP32_CPU):
        if os.path.isdir(d):
            hdrs.extend(glob.glob(os.path.join(d, "*.h")))
    hdrs.append(os.path.join(INC_RUNTIME, "skyrecom", "cpu_context.h"))
    hdrs.append(os.path.join(INC_HEADERS, "recomp_funcs.h"))
    payload = {
        "cflags": HOST_CFLAGS,
        "clang": subprocess.run([HOST_CLANG, "--version"], capture_output=True, text=True).stdout.splitlines()[0],
        "headers": {os.path.normpath(p): sha256_file(p) for p in sorted(set(hdrs)) if os.path.isfile(p)},
    }
    return hashlib.sha256(json.dumps(payload, sort_keys=True).encode()).hexdigest()


def discover_pairs():
    pilot_c = {os.path.basename(p): p for p in glob.glob(os.path.join(PILOT_GEN_DIR, "recomp_*.c"))}
    camp_c = {os.path.basename(p): p for p in glob.glob(os.path.join(GEN_DIR, "recomp_*.c"))}
    all_c = {}
    all_c.update(pilot_c)
    all_c.update(camp_c)
    mass_o = sorted(f for f in os.listdir(MASS_OBJ_DIR) if f.startswith("recomp_") and f.endswith(".o"))
    pairs = []
    for oname in mass_o:
        cname = oname[:-2] + ".c"
        if cname not in all_c:
            raise RuntimeError(f"Missing C source for {oname}")
        pairs.append((all_c[cname], os.path.join(HOST_OBJ_DIR, cname[:-2] + ".obj")))
    return pairs


def build_pch(env_hash: str) -> str:
    pch_dir = os.path.join(HOST_OBJ_DIR, "_pch")
    os.makedirs(pch_dir, exist_ok=True)
    pch_h = os.path.join(pch_dir, f"host_{env_hash[:12]}.h")
    pch_out = pch_h + ".pch"
    if os.path.isfile(pch_out):
        return pch_out
    with open(pch_h, "w", encoding="utf-8") as f:
        f.write('#define RECOMP_GENERATED_CODE\n#include "recomp_types.h"\n#include "recomp_funcs.h"\n#include <math.h>\n#include <string.h>\n')
    cmd = [
        HOST_CLANG, "-x", "c-header", *HOST_CFLAGS,
        f"-I{INC_OVERRIDE}", f"-I{INC_RUNTIME}", f"-I{INC_RECOMP32}", f"-I{INC_RECOMP32_CPU}", f"-I{INC_HEADERS}",
        pch_h, "-o", pch_out,
    ]
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(f"PCH failed:\n{res.stderr}")
    return pch_out


def compile_one(args):
    c_path, obj_path, env_hash, prev, pch_path = args
    src_sha = sha256_file(c_path)
    if prev and prev.get("env_hash") == env_hash and prev.get("src_sha256") == src_sha and os.path.isfile(obj_path):
        return ("CACHED", c_path, obj_path, src_sha)
    cmd = [
        HOST_CLANG, *HOST_CFLAGS,
        "-include-pch", pch_path,
        f"-I{INC_OVERRIDE}", f"-I{INC_RUNTIME}", f"-I{INC_RECOMP32}", f"-I{INC_RECOMP32_CPU}", f"-I{INC_HEADERS}",
        "-c", c_path, "-o", obj_path,
    ]
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0:
        return ("FAIL", c_path, obj_path, res.stderr)
    return ("COMPILED", c_path, obj_path, src_sha)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--workers", type=int, default=5)
    parser.add_argument("--runtime-only", action="store_true", help="Only recompile runtime C + driver and relink")
    args = parser.parse_args()
    workers = min(args.workers, 5)

    os.makedirs(HOST_OBJ_DIR, exist_ok=True)
    os.makedirs(os.path.dirname(OUT_EXE), exist_ok=True)
    os.makedirs(os.path.dirname(CACHE_JSON), exist_ok=True)

    t0 = time.time()
    pairs = discover_pairs()

    if not args.runtime_only:
        env_hash = compute_env_hash()
        cache = {"env_hash": env_hash, "units": {}}
        if os.path.isfile(CACHE_JSON):
            try:
                with open(CACHE_JSON, "r", encoding="utf-8") as f:
                    cache = json.load(f)
            except Exception:
                pass
        units = cache.get("units", {})
        pch_path = build_pch(env_hash)
        tasks = [(c, o, env_hash, units.get(o), pch_path) for c, o in pairs]

        compiled = 0
        cached = 0
        failed = []
        done = 0
        with ThreadPoolExecutor(max_workers=workers) as ex:
            futs = [ex.submit(compile_one, t) for t in tasks]
            for fut in as_completed(futs):
                st, c_path, o_path, extra = fut.result()
                done += 1
                if st == "CACHED":
                    cached += 1
                elif st == "COMPILED":
                    compiled += 1
                    units[o_path] = {"env_hash": env_hash, "src_sha256": extra, "c_path": c_path}
                else:
                    failed.append((c_path, extra))
                if done % 1000 == 0 or done == len(tasks):
                    print(f"  [{done}/{len(tasks)}] compiled={compiled} cached={cached} failed={len(failed)} ({time.time()-t0:.1f}s)")

        cache["env_hash"] = env_hash
        cache["units"] = units
        with open(CACHE_JSON, "w", encoding="utf-8") as f:
            json.dump(cache, f)
        if failed:
            print(f"ERROR: {len(failed)} host objects failed to compile! First: {failed[0][0]}\n{failed[0][1]}")
            sys.exit(1)

    # Compile runtime C + driver
    rt_objs = []
    rt_sources = [os.path.join(RUNTIME_SRC_DIR, s) for s in RUNTIME_SRCS] + [DRIVER_C]
    for src in rt_sources:
        obj = os.path.join(HOST_OBJ_DIR, os.path.basename(src)[:-2] + ".obj")
        # Rebuild runtime object if missing or source/headers newer
        need = not os.path.isfile(obj) or os.path.getmtime(src) > os.path.getmtime(obj)
        if not need:
            for h in glob.glob(os.path.join(INC_RUNTIME, "skyrecom", "*.h")):
                if os.path.getmtime(h) > os.path.getmtime(obj):
                    need = True
                    break
        if need:
            cmd = [
                HOST_CLANG, "-O2", "-D_CRT_SECURE_NO_WARNINGS", "-DRECOMP_LOCAL_REGS",
                f"-I{INC_OVERRIDE}", f"-I{os.path.join(INC_RUNTIME, 'd3d9_shim')}",
                r"-I<workspace>\project\third_party\dxvk_candidate_v0_1\include\directx",
                f"-I{INC_RUNTIME}", f"-I{INC_RECOMP32}", f"-I{INC_RECOMP32_CPU}",
                "-c", src, "-o", obj,
            ]
            res = subprocess.run(cmd, capture_output=True, text=True)
            if res.returncode != 0:
                print(f"FAILED runtime {src}:\n{res.stderr}")
                sys.exit(1)
        rt_objs.append(obj)

    rsp_path = os.path.join(HOST_OBJ_DIR, "host_lab_objects.rsp")
    all_objs = [o for _, o in pairs] + rt_objs
    with open(rsp_path, "w", encoding="utf-8") as f:
        for o in all_objs:
            o_posix = o.replace("\\", "/")
            f.write(f'"{o_posix}"\n')

    t_link = time.time()
    link_cmd = [
        HOST_CLANG, f"@{rsp_path}",
        "-luser32", "-lkernel32", "-ladvapi32", "-lgdi32",
        "-Xlinker", "/STACK:8388608",
        "-o", OUT_EXE,
    ]
    lres = subprocess.run(link_cmd, capture_output=True, text=True)
    if lres.returncode != 0:
        print(f"LINK FAILED:\n{lres.stderr}")
        sys.exit(1)
    print(f"SUCCESS: {OUT_EXE} ({os.path.getsize(OUT_EXE):,} B) linked in {time.time()-t_link:.2f}s (total {time.time()-t0:.1f}s)")


if __name__ == "__main__":
    main()
