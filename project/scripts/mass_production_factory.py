"""
SKYRECOM LE — M05-C10 / GUARDIAN G06.3 Consolidated AOT Factory, PCH & Content-Hash Cache.

Key invariants:
  - Maximum 5 parallel compilation workers (hardware-safe cap).
  - Canonical header include precedence:
      1. project/runtime/include/recomp_override   (local reproducible PCRecomp fixes FIRST)
      2. tools/pcrecomp/runtime/recomp32           (upstream PCRecomp runtime, read-only)
      3. tools/pcrecomp/runtime/recomp32_cpu
      4. project/recomp/generated/headers          (single canonical recomp_funcs.h)
      5. project/runtime/include                   (skyrecom/cpu_context.h etc.)
  - Content-hash build cache (project/recomp/cache/aot_build_cache.json) invalidating on:
      * TESV.exe.unpacked.exe SHA-256
      * Upstream PCRecomp git HEAD commit
      * Compiler version string + target ABI + compiler flags
      * Content SHA-256 of ALL local override, cpu_context.h, PCRecomp runtime, and canonical recomp_funcs.h headers
      * Source .c content SHA-256
      * Output .o existence and SHA-256 verification
  - Clang PCH acceleration keyed strictly to env_hash (automatically rebuilt on any env/header/flag change).
"""

import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
_sys.path.insert(0, _os.path.join(_SKYRECOM_WS, "project", "scripts"))
from toolchain_paths import NDK_BIN as _NDK_BIN
import argparse
import glob
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor, as_completed

WORKSPACE = _SKYRECOM_WS
sys.path.insert(0, os.path.join(WORKSPACE, "tools", "pcrecomp", "tools", "pe"))
sys.path.insert(0, os.path.join(WORKSPACE, "tools", "pcrecomp", "tools", "disasm"))
sys.path.insert(0, os.path.join(WORKSPACE, "tools", "pcrecomp", "tools", "lift"))

PE_PATH = os.path.join(WORKSPACE, "The Elder Scrolls V Skyrim - Legendary Edition", "TESV.exe.unpacked.exe")
CERTIFIED_PATH = os.path.join(WORKSPACE, "project", "discovery", "certified", "certified_functions.json")
AUDIT_AOT_PATH = os.path.join(WORKSPACE, "project", "audit", "aot_objects", "aot_object_audit.json")
PCRECOMP_DIR = os.path.join(WORKSPACE, "tools", "pcrecomp")

CLANG_PATH = _os.path.join(_NDK_BIN, 'clang.exe')
READELF_PATH = _os.path.join(_NDK_BIN, 'llvm-readelf.exe')

INC_OVERRIDE = os.path.join(WORKSPACE, "project", "runtime", "include", "recomp_override")
INC_RECOMP32 = os.path.join(WORKSPACE, "tools", "pcrecomp", "runtime", "recomp32")
INC_RECOMP32_CPU = os.path.join(WORKSPACE, "tools", "pcrecomp", "runtime", "recomp32_cpu")
INC_HEADERS = os.path.join(WORKSPACE, "project", "recomp", "generated", "headers")
INC_RUNTIME = os.path.join(WORKSPACE, "project", "runtime", "include")

PILOT_GEN_DIR = os.path.join(WORKSPACE, "project", "recomp", "generated", "pilot")
GEN_DIR = os.path.join(WORKSPACE, "project", "recomp", "generated", "campaign")
MASS_OBJ_DIR = os.path.join(WORKSPACE, "project", "recomp", "objects", "mass")
CACHE_DIR = os.path.join(WORKSPACE, "project", "recomp", "cache")
CACHE_JSON = os.path.join(CACHE_DIR, "aot_build_cache.json")
MANIFEST_DIR = os.path.join(WORKSPACE, "project", "recomp", "manifests")
CHECKPOINT_DIR = os.path.join(WORKSPACE, "project", "recomp", "checkpoints")
QUARANTINE_DIR = os.path.join(WORKSPACE, "project", "recomp", "quarantine")

TARGET_ABI = "aarch64-linux-android28"
DEFAULT_CFLAGS = [
    f"--target={TARGET_ABI}",
    # Universal ARM64 (Android arm64-v8a baseline: SD665/Cortex-A53/A73 ARMv8.0-A + Cortex-A715 tuning)
    "-march=armv8-a",
    "-mtune=generic",
    "-O2",
    # Onda 2: Eliminate 5.9 MB dead .eh_frame + 3.6 MB exported sub_* .dynsym + free x29 + direct FP math
    "-fno-asynchronous-unwind-tables",
    "-fno-unwind-tables",
    "-fno-math-errno",
    "-fomit-frame-pointer",
    "-fvisibility=hidden",
    # Workaround NDK 29 (LLVM 21) SLPVectorizer miscompilation on movmskps:
    # narrows <2 x i32> lshr 31 into `lshr <2 x i8>, <i8 31, i8 2>` -> `br i1 poison` (e.g., Havok sub_00DB9C50).
    "-fno-slp-vectorize",
    # Runtime-dispatched LSE atomics: uses hardware LSE on ARMv8.1+/8.2+ (Dimensity 8300-Ultra)
    # and safe ARMv8.0 LL/SC fallback on Cortex-A53/A73 (Snapdragon 665 / Moto G8 / Mali-G52) — zero SIGILL!
    "-moutline-atomics",
    # Fase C2 (ARM-1): Pin x27=SKYRECOM_CPU_CONTEXT* and x28=g_mem_base globally across all AOT code
    # (100% ARMv8.0-A universal; read-only in AOT -> zero LLVM callee-save conflicts!)
    "-ffixed-x27",
    "-ffixed-x28",
    "-DSKYRECOM_PINNED_REGS",
    "-DRECOMP_LOCAL_REGS",
    # OPT-02/OPT-03/OPT-04: Disable hot-path icall trace ring & backedge counter + enable 2-slot PIC
    # (ARE fail-fast on unresolved targets remains 100% active).
    "-DRECOMP_NO_ICALL_TRACE",
    "-Wno-error=implicit-function-declaration",
    "-Wno-implicit-function-declaration",
]


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while chunk := f.read(65536):
            h.update(chunk)
    return h.hexdigest()


def verify_aarch64_et_rel(o_path):
    """Fast pure-Python ELF64 little-endian AArch64 ET_REL check (zero subprocess spawn)."""
    try:
        with open(o_path, "rb") as f:
            hdr = f.read(20)
        if len(hdr) < 20:
            return False
        if hdr[:6] != b"\x7fELF\x02\x01":
            return False
        e_type, e_machine = struct.unpack_from("<HH", hdr, 16)
        return e_type == 1 and e_machine == 183
    except OSError:
        return False


def get_compiler_version(clang_path=CLANG_PATH):
    res = subprocess.run([clang_path, "--version"], capture_output=True, text=True)
    return res.stdout.splitlines()[0].strip() if res.stdout else "unknown"


def get_pcrecomp_commit(pcrecomp_dir=PCRECOMP_DIR):
    res = subprocess.run(["git", "-C", pcrecomp_dir, "rev-parse", "HEAD"], capture_output=True, text=True)
    return res.stdout.strip() if res.returncode == 0 else "unknown"


def compute_env_fingerprint(extra_include_dirs=None, cflags=None, header_files_override=None):
    """Build deterministic content-hash fingerprint across PE, PCRecomp, compiler, ABI, flags, and all transitive headers."""
    flags = list(cflags) if cflags is not None else list(DEFAULT_CFLAGS)
    compiler_ver = get_compiler_version()
    pcrecomp_rev = get_pcrecomp_commit()
    pe_sha = sha256_file(PE_PATH) if os.path.exists(PE_PATH) else "missing"

    header_paths = []
    if header_files_override is not None:
        header_paths = list(header_files_override)
    else:
        for d in (INC_OVERRIDE, INC_RECOMP32, INC_RECOMP32_CPU):
            if os.path.isdir(d):
                header_paths.extend(glob.glob(os.path.join(d, "*.h")))
        cpu_ctx_h = os.path.join(INC_RUNTIME, "skyrecom", "cpu_context.h")
        if os.path.isfile(cpu_ctx_h):
            header_paths.append(cpu_ctx_h)
        canon_funcs_h = os.path.join(INC_HEADERS, "recomp_funcs.h")
        if os.path.isfile(canon_funcs_h):
            header_paths.append(canon_funcs_h)
        if extra_include_dirs:
            for d in extra_include_dirs:
                if os.path.isdir(d):
                    header_paths.extend(glob.glob(os.path.join(d, "*.h")))

    header_hashes = {}
    for hp in sorted(set(os.path.normpath(p) for p in header_paths)):
        if os.path.isfile(hp):
            header_hashes[hp] = sha256_file(hp)

    payload = {
        "schema_version": 3,
        "target_abi": TARGET_ABI,
        "compiler_version": compiler_ver,
        "cflags": flags,
        "pcrecomp_commit": pcrecomp_rev,
        "tesv_exe_sha256": pe_sha,
        "headers": header_hashes,
    }
    encoded = json.dumps(payload, sort_keys=True).encode("utf-8")
    env_hash = hashlib.sha256(encoded).hexdigest()
    return env_hash, payload


def build_or_get_pch(env_hash, cflags=None, extra_inc=None):
    """Build an env_hash-keyed Clang PCH for standard generated chunks (recomp_types.h + recomp_funcs.h)."""
    os.makedirs(CACHE_DIR, exist_ok=True)
    pch_hdr = os.path.join(CACHE_DIR, f"precomp_{env_hash[:12]}.h")
    pch_out = os.path.join(CACHE_DIR, f"precomp_{env_hash[:12]}.h.pch")
    if os.path.exists(pch_out) and os.path.getsize(pch_out) > 0:
        return pch_out

    with open(pch_hdr, "w", encoding="utf-8") as f:
        f.write("#define RECOMP_GENERATED_CODE\n")
        f.write("#define RECOMP_LOCAL_REGS\n")
        f.write('#include "recomp_types.h"\n')
        f.write('#include "recomp_funcs.h"\n')
        f.write("#include <math.h>\n")
        f.write("#include <string.h>\n")

    flags = list(cflags) if cflags is not None else list(DEFAULT_CFLAGS)
    include_flags = [f"-I{d}" for d in (extra_inc or [])] + [
        f"-I{INC_OVERRIDE}",
        f"-I{INC_RECOMP32}",
        f"-I{INC_RECOMP32_CPU}",
        f"-I{INC_HEADERS}",
        f"-I{INC_RUNTIME}",
    ]
    cmd = [CLANG_PATH, *flags, "-x", "c-header", pch_hdr, "-o", pch_out, *include_flags]
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(f"Failed to build Clang PCH: {res.stderr[:800]}")
    return pch_out


def load_build_cache(cache_path=CACHE_JSON):
    if os.path.exists(cache_path):
        try:
            with open(cache_path, "r", encoding="utf-8") as f:
                data = json.load(f)
                if isinstance(data, dict) and "units" in data:
                    return data
        except (OSError, json.JSONDecodeError):
            pass
    return {"schema_version": 3, "units": {}}


def save_build_cache(cache_data, cache_path=CACHE_JSON):
    os.makedirs(os.path.dirname(cache_path), exist_ok=True)
    tmp = cache_path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(cache_data, f, indent=2, sort_keys=True)
    os.replace(tmp, cache_path)


def compile_chunk_worker(args):
    """Compile a single chunk with content-hash cache lookup, optional PCH, and ELF64 AArch64 validation."""
    pch_path = None
    if len(args) == 2:
        c_path, o_path = args
        env_hash, _ = compute_env_fingerprint()
        cached_unit = None
        cflags = list(DEFAULT_CFLAGS)
        extra_inc = []
    elif len(args) == 6:
        c_path, o_path, env_hash, cached_unit, cflags, extra_inc = args
    else:
        c_path, o_path, env_hash, cached_unit, cflags, extra_inc, pch_path = args

    src_sha = sha256_file(c_path)
    unit_key = hashlib.sha256(f"{env_hash}:{src_sha}".encode("utf-8")).hexdigest()

    if (
        cached_unit
        and cached_unit.get("unit_key") == unit_key
        and os.path.exists(o_path)
        and os.path.getsize(o_path) > 0
    ):
        cur_o_sha = sha256_file(o_path)
        if cur_o_sha == cached_unit.get("o_sha256"):
            return {
                "status": "PASS",
                "cached": True,
                "c_path": c_path,
                "o_path": o_path,
                "size": os.path.getsize(o_path),
                "sha256": cur_o_sha,
                "src_sha256": src_sha,
                "unit_key": unit_key,
                "time_sec": 0.001,
            }

    include_flags = [f"-I{d}" for d in (extra_inc or [])] + [
        f"-I{INC_OVERRIDE}",
        f"-I{INC_RECOMP32}",
        f"-I{INC_RECOMP32_CPU}",
        f"-I{INC_HEADERS}",
        f"-I{INC_RUNTIME}",
    ]
    pch_flags = ["-include-pch", pch_path] if pch_path else []
    cmd = [CLANG_PATH, *cflags, *pch_flags, "-c", c_path, "-o", o_path, *include_flags]
    t0 = time.time()
    res = subprocess.run(cmd, capture_output=True, text=True)
    dt = time.time() - t0

    if res.returncode != 0:
        return {
            "status": "FAIL",
            "cached": False,
            "c_path": c_path,
            "o_path": o_path,
            "error": res.stderr,
            "time_sec": dt,
        }

    if not verify_aarch64_et_rel(o_path):
        return {
            "status": "CORRUPT_ELF",
            "cached": False,
            "c_path": c_path,
            "o_path": o_path,
            "error": "ELF header not conforming to AArch64 ET_REL",
            "time_sec": dt,
        }

    sz = os.path.getsize(o_path)
    sha = sha256_file(o_path)
    return {
        "status": "PASS",
        "cached": False,
        "c_path": c_path,
        "o_path": o_path,
        "size": sz,
        "sha256": sha,
        "src_sha256": src_sha,
        "unit_key": unit_key,
        "time_sec": dt,
    }


def discover_all_chunk_pairs():
    """Map every canonical recomp_*.c source (excluding recomp_part.c) to objects/mass/recomp_*.o."""
    pilot_c = {
        os.path.basename(p): p
        for p in glob.glob(os.path.join(PILOT_GEN_DIR, "recomp_*.c"))
        if os.path.basename(p) != "recomp_part.c"
    }
    camp_c = {os.path.basename(p): p for p in glob.glob(os.path.join(GEN_DIR, "recomp_*.c"))}
    overlap = set(pilot_c) & set(camp_c)
    if overlap:
        raise RuntimeError(f"Duplicate recomp chunk filenames between pilot and campaign: {sorted(overlap)[:5]}")
    all_c = {}
    all_c.update(pilot_c)
    all_c.update(camp_c)

    mass_o = sorted(f for f in os.listdir(MASS_OBJ_DIR) if f.startswith("recomp_") and f.endswith(".o"))
    pairs = [
        (all_c[cname], os.path.join(MASS_OBJ_DIR, cname[:-2] + ".o"))
        for cname in sorted(all_c)
    ]
    missing = [oname for oname in mass_o if (oname[:-2] + ".c") not in all_c]
    return pairs, missing


def rebuild_stale_objects(max_workers=5, use_pch=True):
    """Rebuild ONLY objects whose content-hash cache key is missing or stale (strict <=5 workers)."""
    workers = min(max_workers, 5)
    t_start = time.time()
    env_hash, env_meta = compute_env_fingerprint()
    cache = load_build_cache(CACHE_JSON)
    cache["schema_version"] = 3
    cache["env_hash"] = env_hash
    cache["env_meta"] = env_meta

    pairs, missing = discover_all_chunk_pairs()
    if missing:
        print(f"ERROR: {len(missing)} objects have no matching .c source: {missing[:10]}")
        sys.exit(1)

    pch_path = build_or_get_pch(env_hash) if use_pch else None
    print(f"=== SKYRECOM AOT FACTORY: GROUPED REBUILD OF STALE OBJECTS ({len(pairs):,} total, {workers} workers) ===")
    print(f"  env_hash : {env_hash}")
    print(f"  PCH      : {pch_path}")

    tasks = [
        (c_path, o_path, env_hash, cache["units"].get(o_path), list(DEFAULT_CFLAGS), [], pch_path)
        for c_path, o_path in pairs
    ]

    compiled_cnt = 0
    cached_cnt = 0
    failed = []
    done = 0

    with ThreadPoolExecutor(max_workers=workers) as ex:
        futs = {ex.submit(compile_chunk_worker, t): t for t in tasks}
        for fut in as_completed(futs):
            res = fut.result()
            done += 1
            if res["status"] == "PASS":
                if res["cached"]:
                    cached_cnt += 1
                else:
                    compiled_cnt += 1
                cache["units"][res["o_path"]] = {
                    "c_path": res["c_path"],
                    "unit_key": res["unit_key"],
                    "o_sha256": res["sha256"],
                    "src_sha256": res["src_sha256"],
                    "size": res["size"],
                }
            else:
                failed.append(res)
                print(f"  [FAIL] {os.path.basename(res['c_path'])}: {res.get('error', '')[:300]}")

            if done % 500 == 0 or done == len(pairs):
                dt = time.time() - t_start
                rate = done / max(dt, 0.001)
                print(f"  Progress: {done:,}/{len(pairs):,} (compiled={compiled_cnt:,}, cached={cached_cnt:,}, fail={len(failed)}) | {dt:.1f}s ({rate:.1f} units/s)", flush=True)
                save_build_cache(cache, CACHE_JSON)

    save_build_cache(cache, CACHE_JSON)
    dt_total = time.time() - t_start
    print(f"=== REBUILD COMPLETE in {dt_total:.1f}s: compiled={compiled_cnt:,}, cached={cached_cnt:,}, failed={len(failed)} ===")
    if failed:
        sys.exit(1)


def run_cache_selftest():
    """Isolated verification of content-hash cache hit AND invalidation on header, flag, and source changes."""
    print("=== M05-C10 / G06 CONTENT-HASH BUILD CACHE SELF-TEST ===")
    tmp_dir = os.path.join(CACHE_DIR, "_selftest")
    if os.path.exists(tmp_dir):
        shutil.rmtree(tmp_dir)
    os.makedirs(tmp_dir, exist_ok=True)
    try:
        hdr_path = os.path.join(tmp_dir, "local_test_hdr.h")
        src_path = os.path.join(tmp_dir, "unit_a.c")
        obj_path = os.path.join(tmp_dir, "unit_a.o")
        cache_path = os.path.join(tmp_dir, "selftest_cache.json")

        with open(hdr_path, "w", encoding="utf-8") as f:
            f.write("#define TEST_CONST 0x1111u\n")
        with open(src_path, "w", encoding="utf-8") as f:
            f.write('#include "local_test_hdr.h"\nunsigned int test_fn(unsigned int x) { return x + TEST_CONST; }\n')

        cache = load_build_cache(cache_path)

        env1, _ = compute_env_fingerprint(extra_include_dirs=[tmp_dir])
        r1 = compile_chunk_worker((src_path, obj_path, env1, cache["units"].get(obj_path), list(DEFAULT_CFLAGS), [tmp_dir]))
        assert r1["status"] == "PASS" and r1["cached"] is False, f"Cold build failed: {r1}"
        cache["env_hash"] = env1
        cache["units"][obj_path] = {"unit_key": r1["unit_key"], "o_sha256": r1["sha256"], "src_sha256": r1["src_sha256"]}
        save_build_cache(cache, cache_path)
        print(f"1. [PASS] Cold compile built unit_a.o ({r1['size']} bytes, sha={r1['sha256'][:12]}, cached=False)")

        cache = load_build_cache(cache_path)
        env2, _ = compute_env_fingerprint(extra_include_dirs=[tmp_dir])
        assert env2 == env1
        r2 = compile_chunk_worker((src_path, obj_path, env2, cache["units"].get(obj_path), list(DEFAULT_CFLAGS), [tmp_dir]))
        assert r2["status"] == "PASS" and r2["cached"] is True and r2["sha256"] == r1["sha256"], f"Warm hit failed: {r2}"
        print(f"2. [PASS] Warm compile hit content-hash cache (cached=True, sha unchanged)")

        with open(hdr_path, "w", encoding="utf-8") as f:
            f.write("#define TEST_CONST 0x2222u\n")
        env3, _ = compute_env_fingerprint(extra_include_dirs=[tmp_dir])
        assert env3 != env1
        r3 = compile_chunk_worker((src_path, obj_path, env3, cache["units"].get(obj_path), list(DEFAULT_CFLAGS), [tmp_dir]))
        assert r3["status"] == "PASS" and r3["cached"] is False and r3["sha256"] != r1["sha256"], f"Header invalidation failed: {r3}"
        cache["units"][obj_path] = {"unit_key": r3["unit_key"], "o_sha256": r3["sha256"], "src_sha256": r3["src_sha256"]}
        save_build_cache(cache, cache_path)
        print(f"3. [PASS] Header content change invalidated cache and rebuilt unit_a.o (new sha={r3['sha256'][:12]})")

        alt_flags = [f if f != "-O2" else "-O1" for f in DEFAULT_CFLAGS]
        env4, _ = compute_env_fingerprint(extra_include_dirs=[tmp_dir], cflags=alt_flags)
        assert env4 != env3
        r4 = compile_chunk_worker((src_path, obj_path, env4, cache["units"].get(obj_path), alt_flags, [tmp_dir]))
        assert r4["status"] == "PASS" and r4["cached"] is False, f"Flag invalidation failed: {r4}"
        print(f"4. [PASS] Compiler flag change (-O2 -> -O1) invalidated cache and rebuilt unit_a.o")

        with open(src_path, "w", encoding="utf-8") as f:
            f.write('#include "local_test_hdr.h"\nunsigned int test_fn(unsigned int x) { return (x ^ 0x55u) + TEST_CONST; }\n')
        r5 = compile_chunk_worker((src_path, obj_path, env3, cache["units"].get(obj_path), list(DEFAULT_CFLAGS), [tmp_dir]))
        assert r5["status"] == "PASS" and r5["cached"] is False and r5["sha256"] != r3["sha256"], f"Source invalidation failed: {r5}"
        print(f"5. [PASS] Source content change invalidated cache and rebuilt unit_a.o (new sha={r5['sha256'][:12]})")
        print("=== CONTENT-HASH CACHE SELF-TEST PASSED! ===")
    finally:
        shutil.rmtree(tmp_dir, ignore_errors=True)


def main():
    parser = argparse.ArgumentParser(description="SKYRECOM LE AOT Mass Production Factory (M05-C10 / G06.3)")
    parser.add_argument("--test-cache", action="store_true", help="Run isolated content-hash cache hit & invalidation self-test")
    parser.add_argument("--print-env", action="store_true", help="Print current deterministic build environment fingerprint")
    parser.add_argument("--rebuild-stale", action="store_true", help="Rebuild all stale AOT objects with PCH and <=5 workers")
    parser.add_argument("--workers", type=int, default=5, help="Parallel worker count (strictly capped at 5)")
    args = parser.parse_args()

    if args.test_cache:
        run_cache_selftest()
        return

    if args.print_env:
        h, meta = compute_env_fingerprint()
        print(json.dumps({"env_hash": h, "env_meta": meta}, indent=2))
        return

    if args.rebuild_stale:
        rebuild_stale_objects(max_workers=args.workers, use_pch=True)
        return

    print("Use --test-cache, --print-env, or --rebuild-stale.")


if __name__ == "__main__":
    main()
