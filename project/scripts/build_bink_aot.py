#!/usr/bin/env python3
"""
SKYRECOM LE — BINK-AOT Clean-Room Static Recompilation Builder (binkw32.dll -> libskyrecom_bink_aot.so)

Strict Clean-Room & Licensing Contract:
  - Reads user-provided reference binkw32.dll strictly read-only on host PC during build.
  - Emits ONLY translated C/ARM64 control-flow & instruction code (bink_sub_XXXXXXXX).
  - NEVER embeds .rdata, .data, BINKCONS, BINKDATA, RADDATA, RADCONST, or .bik bytes.
  - At runtime on Android, .rdata/.data/constants are mapped directly from <GAME_ROOT>/binkw32.dll
    into guest VA 0x10000000..0x10047000; if binkw32.dll is absent, auto-skip engages cleanly.
  - Compiles with NDK r29 / Clang 21 (-O2, -fno-slp-vectorize, -DRECOMP_LOCAL_REGS,
    -DRECOMP_NO_ICALL_TRACE, 16 KiB align, 0 TEXTREL, <=5 workers).
"""

import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
_sys.path.insert(0, _os.path.join(_SKYRECOM_WS, "project", "scripts"))
from toolchain_paths import NDK_BIN as _NDK_BIN
import hashlib
import json
import os
import re
import struct
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor, as_completed

import pefile
from capstone import CS_ARCH_X86, CS_MODE_32, Cs
from elftools.elf.elffile import ELFFile

WORKSPACE = _SKYRECOM_WS
BINK_DLL_PATH = os.path.join(WORKSPACE, "The Elder Scrolls V Skyrim - Legendary Edition", "binkw32.dll")
PCRECOMP_DIR = os.path.join(WORKSPACE, "tools", "pcrecomp")
CLANG_PATH = _os.path.join(_NDK_BIN, 'clang.exe')
READELF_PATH = _os.path.join(_NDK_BIN, 'llvm-readelf.exe')

BINK_AOT_DIR = os.path.join(WORKSPACE, "project", "recomp", "bink_aot")
GEN_DIR = os.path.join(BINK_AOT_DIR, "generated")
OBJ_DIR = os.path.join(BINK_AOT_DIR, "obj_arm64")
OUT_SO = os.path.join(WORKSPACE, "project", "recomp", "link", "libskyrecom_bink_aot.so")
LIBTESV_SO = os.path.join(WORKSPACE, "project", "recomp", "link", "libTESV.so")
MANIFEST_JSON = os.path.join(WORKSPACE, "project", "audit", "aot_objects", "bink_aot_manifest.json")

INC_OVERRIDE = os.path.join(WORKSPACE, "project", "runtime", "include", "recomp_override")
INC_RUNTIME = os.path.join(WORKSPACE, "project", "runtime", "include")
INC_RECOMP32 = os.path.join(PCRECOMP_DIR, "runtime", "recomp32")
INC_RECOMP32_CPU = os.path.join(PCRECOMP_DIR, "runtime", "recomp32_cpu")

sys.path.insert(0, os.path.join(PCRECOMP_DIR, "tools", "pe"))
sys.path.insert(0, os.path.join(PCRECOMP_DIR, "tools", "disasm"))
sys.path.insert(0, os.path.join(PCRECOMP_DIR, "tools", "lift"))

from lift32 import Lifter  # noqa: E402
from generate import EXTENT_REACH, lift_function_linear, linear_disassemble_function, true_extent  # noqa: E402

SUB_RE = re.compile(r"\bsub_([0-9A-Fa-f]{8})\b")
ITAIL_CONST_RE = re.compile(r"\bRECOMP_ITAIL\(0x([0-9A-Fa-f]{6,8})u?\)")
UNIMPL_SSE2_RE = re.compile(
    r"; /\* UNIMPLEMENTED: (packssdw|punpcklwd|punpckhwd|punpckldq|psubw|pmulhw|pmullw|paddw) \*/ "
    r"/\* (0x[0-9A-Fa-f]+): (\w+) xmm([0-7]), (xmm([0-7])|xmmword ptr \[ebp - 0x([0-9A-Fa-f]+)\]) \*/"
)


def _lower_bink_sse2_unimplemented(body):
    """Deterministically lower the 8 SSE2 integer PCM instructions used by binkw32.dll audio
    (float->s16le stereo interleave & 128-sample overlap-add windowing) without modifying tools/pcrecomp."""
    def repl(m):
        op = m.group(1)
        va = m.group(2)
        d = int(m.group(4))
        src_raw = m.group(5)
        if m.group(6) is not None:
            s_expr = f"_xmm[{int(m.group(6))}]"
        else:
            disp = int(m.group(7), 16)
            s_expr = f"xmm_ld(ebp + (-0x{disp:X}))"

        if op == "packssdw":
            code = (
                f"{{ xmm_t _d = _xmm[{d}], _s = {s_expr}, _r; "
                f"for (int _k = 0; _k < 4; _k++) {{ "
                f"int32_t _a = _d.i32[_k]; _r.i16[_k] = (int16_t)(_a > 32767 ? 32767 : (_a < -32768 ? -32768 : _a)); "
                f"int32_t _b = _s.i32[_k]; _r.i16[_k + 4] = (int16_t)(_b > 32767 ? 32767 : (_b < -32768 ? -32768 : _b)); "
                f"}} _xmm[{d}] = _r; }}"
            )
        elif op == "punpcklwd":
            code = (
                f"{{ xmm_t _d = _xmm[{d}], _s = {s_expr}, _r; "
                f"for (int _k = 0; _k < 4; _k++) {{ _r.u16[2*_k] = _d.u16[_k]; _r.u16[2*_k+1] = _s.u16[_k]; }} "
                f"_xmm[{d}] = _r; }}"
            )
        elif op == "punpckhwd":
            code = (
                f"{{ xmm_t _d = _xmm[{d}], _s = {s_expr}, _r; "
                f"for (int _k = 0; _k < 4; _k++) {{ _r.u16[2*_k] = _d.u16[_k+4]; _r.u16[2*_k+1] = _s.u16[_k+4]; }} "
                f"_xmm[{d}] = _r; }}"
            )
        elif op == "punpckldq":
            code = (
                f"{{ xmm_t _d = _xmm[{d}], _s = {s_expr}, _r; "
                f"_r.u32[0] = _d.u32[0]; _r.u32[1] = _s.u32[0]; _r.u32[2] = _d.u32[1]; _r.u32[3] = _s.u32[1]; "
                f"_xmm[{d}] = _r; }}"
            )
        elif op == "psubw":
            code = (
                f"{{ xmm_t _s = {s_expr}; "
                f"for (int _k = 0; _k < 8; _k++) _xmm[{d}].u16[_k] = (uint16_t)(_xmm[{d}].u16[_k] - _s.u16[_k]); }}"
            )
        elif op == "paddw":
            code = (
                f"{{ xmm_t _s = {s_expr}; "
                f"for (int _k = 0; _k < 8; _k++) _xmm[{d}].u16[_k] = (uint16_t)(_xmm[{d}].u16[_k] + _s.u16[_k]); }}"
            )
        elif op == "pmulhw":
            code = (
                f"{{ xmm_t _s = {s_expr}; "
                f"for (int _k = 0; _k < 8; _k++) _xmm[{d}].i16[_k] = (int16_t)(((int32_t)_xmm[{d}].i16[_k] * (int32_t)_s.i16[_k]) >> 16); }}"
            )
        elif op == "pmullw":
            code = (
                f"{{ xmm_t _s = {s_expr}; "
                f"for (int _k = 0; _k < 8; _k++) _xmm[{d}].u16[_k] = (uint16_t)((int32_t)_xmm[{d}].i16[_k] * (int32_t)_s.i16[_k]); }}"
            )
        else:
            return m.group(0)
        return f"{code} /* {va}: {op} xmm{d}, {src_raw} */"

    return UNIMPL_SSE2_RE.sub(repl, body)

REQUIRED_TESV_EXPORTS = {
    "_BinkOpen@8": 0x10010690,
    "_BinkOpenDirectSound@4": 0x10015150,
    "_BinkOpenWaveOut@4": 0x10014330,
    "_BinkNextFrame@4": 0x10011770,
    "_BinkWait@4": 0x100121F0,
    "_BinkPause@8": 0x10012370,
    "_BinkSetSoundSystem@8": 0x1000D630,
    "_BinkDoFrame@4": 0x100116F0,
    "_BinkCopyToBufferRect@44": 0x100108D0,
    "_BinkClose@4": 0x10011CD0,
}


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while chunk := f.read(65536):
            h.update(chunk)
    return h.hexdigest()


def discover_and_lift():
    if not os.path.isfile(BINK_DLL_PATH):
        raise FileNotFoundError(f"Reference binkw32.dll not found at {BINK_DLL_PATH}")

    bink_sha = sha256_file(BINK_DLL_PATH)
    pe = pefile.PE(BINK_DLL_PATH)
    base = pe.OPTIONAL_HEADER.ImageBase
    size_of_image = pe.OPTIONAL_HEADER.SizeOfImage
    entry_va = base + pe.OPTIONAL_HEADER.AddressOfEntryPoint
    mapped = pe.get_memory_mapped_image()

    exec_ranges = []
    for s in pe.sections:
        if s.Characteristics & 0x20000000:
            va0 = base + s.VirtualAddress
            va1 = va0 + max(s.Misc_VirtualSize, s.SizeOfRawData)
            exec_ranges.append((va0, va1, s.Name.rstrip(b"\x00").decode("ascii", errors="ignore")))

    cs = min(r[0] for r in exec_ranges)
    ce = max(r[1] for r in exec_ranges)
    code = mapped[cs - base : ce - base]

    def in_exec(va):
        return any(a <= va < b for a, b, _ in exec_ranges)

    def read_mem(va, n):
        off = va - base
        if 0 <= off and off + n <= len(mapped):
            return mapped[off : off + n]
        return None

    iat = {}
    if hasattr(pe, "DIRECTORY_ENTRY_IMPORT"):
        for entry in pe.DIRECTORY_ENTRY_IMPORT:
            dll = entry.dll.decode("ascii", errors="ignore")
            for imp in entry.imports:
                nm = imp.name.decode("ascii", errors="ignore") if imp.name else f"ord_{imp.ordinal}"
                iat[imp.address] = f"{dll}!{nm}"

    exports_map = {}
    seeds = {entry_va}
    if hasattr(pe, "DIRECTORY_ENTRY_EXPORT"):
        for sym in pe.DIRECTORY_ENTRY_EXPORT.symbols:
            nm = sym.name.decode("ascii", errors="ignore") if sym.name else f"ord_{sym.ordinal}"
            va = base + sym.address
            exports_map[nm] = va
            if in_exec(va):
                seeds.add(va)

    for req_nm, req_va in REQUIRED_TESV_EXPORTS.items():
        actual_va = exports_map.get(req_nm)
        if actual_va != req_va:
            raise RuntimeError(f"Export {req_nm} mismatch: expected 0x{req_va:08X}, got {actual_va}")

    reloc_targets = set()
    if hasattr(pe, "DIRECTORY_ENTRY_BASERELOC"):
        for block in pe.DIRECTORY_ENTRY_BASERELOC:
            for rel in block.entries:
                if rel.type == 3:  # IMAGE_REL_BASED_HIGHLOW
                    rva = rel.rva
                    if 0 <= rva <= len(mapped) - 4:
                        val = struct.unpack_from("<I", mapped, rva)[0]
                        if in_exec(val):
                            reloc_targets.add(val)

    md = Cs(CS_ARCH_X86, CS_MODE_32)
    md.detail = True
    lifter = Lifter(iat_map=iat, precise_carry=True, precise_sbb=True)

    discovered = set(seeds) | reloc_targets
    lifted = {}
    errors = {}

    for round_idx in range(12):
        pending = sorted(discovered - set(lifted.keys()) - set(errors.keys()))
        if not pending:
            break
        new_targets = set()
        for va in pending:
            try:
                reached, behind, called = set(), set(), set()
                end, clean = true_extent(
                    md, code, cs, va, min(va + EXTENT_REACH, ce),
                    discovered, reached=reached, behind=behind, called=called, read=read_mem
                )
                lo = min(reached) if reached else va
                insns, leaders = (
                    linear_disassemble_function(md, code, cs, lo, end, reached=reached)
                    if end > va else ([], None)
                )
                if leaders is not None:
                    leaders.add(va)
                if not insns:
                    # Non-code / embedded jump-table data address discovered from dead tail ref
                    errors[va] = "non_code_skipped"
                    continue
                body = lift_function_linear(lifter, f"bink_sub_{va:08X}", insns, leaders, va)
                # Rename internal sub_10xxxxxx calls to bink_sub_10xxxxxx (zero collision with TESV.exe)
                for m in SUB_RE.finditer(body):
                    c = int(m.group(1), 16)
                    if in_exec(c) and c not in discovered:
                        new_targets.add(c)
                for m in ITAIL_CONST_RE.finditer(body):
                    c = int(m.group(1), 16)
                    if in_exec(c) and c not in discovered:
                        new_targets.add(c)
                for c in called:
                    if in_exec(c) and c not in discovered:
                        new_targets.add(c)
                body = SUB_RE.sub(lambda m: f"bink_sub_{m.group(1).upper()}", body)
                body = _lower_bink_sse2_unimplemented(body)
                # Wave 13: uniform swiftcall 8-GPR register ABI for Bink AOT
                body = re.sub(r"void (bink_sub_[0-9A-Fa-f]{8})\(void\)\s*\{", r"SKYRECOM_AOT_DECL(\1) {", body)
                body = body.replace("RECOMP_REGS_OUT(); return;", "SKYRECOM_AOT_RET();")
                body = re.sub(r"\breturn;", "SKYRECOM_AOT_RET();", body)
                lifted[va] = body
            except Exception as exc:
                errors[va] = str(exc)
        print(f"  [ARE/Lift] Round {round_idx}: lifted={len(lifted)} errors={len(errors)} new={len(new_targets)}")
        discovered |= new_targets

    real_errors = {k: v for k, v in errors.items() if v != "non_code_skipped"}
    if real_errors:
        raise RuntimeError(f"Bink AOT lifting had {len(real_errors)} errors: {list(real_errors.items())[:5]}")
    assert 0x10001E25 in lifted, "Expected _chkstk tail target 0x10001E25 to be lifted!"

    return {
        "bink_sha256": bink_sha,
        "image_base": base,
        "size_of_image": size_of_image,
        "entry_va": entry_va,
        "iat_count": len(iat),
        "exports": exports_map,
        "lifted": lifted,
    }


def write_sources(info):
    os.makedirs(GEN_DIR, exist_ok=True)
    os.makedirs(OBJ_DIR, exist_ok=True)
    for f in os.listdir(GEN_DIR):
        if f.endswith(".c") or f.endswith(".h"):
            os.remove(os.path.join(GEN_DIR, f))

    vas = sorted(info["lifted"].keys())

    # 1. bink_funcs.h (declarations + cross-DSO skyrecom_cpu_ctx() redirect)
    hdr_path = os.path.join(GEN_DIR, "bink_funcs.h")
    with open(hdr_path, "w", encoding="utf-8") as f:
        f.write("#ifndef SKYRECOM_BINK_FUNCS_H\n#define SKYRECOM_BINK_FUNCS_H\n\n")
        f.write("#include \"skyrecom/cpu_context.h\"\n")
        f.write("#include \"skyrecom/dispatcher.h\"\n")
        f.write("/* Cross-DSO AOT module: g_skyrecom_tp_map is hidden in libTESV.so; use exported TPIDR_EL0 accessor */\n")
        f.write("#define skyrecom_cpu_ctx() skyrecom_get_cpu_ctx_slow()\n")
        f.write("#include \"recomp_types.h\"\n\n")
        for va in vas:
            f.write(f"SKYRECOM_AOT_DECL(bink_sub_{va:08X});\n")
        f.write("\n#endif /* SKYRECOM_BINK_FUNCS_H */\n")

    # 2. Split into chunks of 32 functions for fast parallel Clang compilation
    chunk_files = []
    chunk_size = 32
    for idx in range(0, len(vas), chunk_size):
        chunk_vas = vas[idx : idx + chunk_size]
        c_path = os.path.join(GEN_DIR, f"bink_chunk_{idx // chunk_size:02d}.c")
        with open(c_path, "w", encoding="utf-8") as f:
            f.write("#define RECOMP_GENERATED_CODE 1\n")
            f.write("#include \"bink_funcs.h\"\n\n")
            for va in chunk_vas:
                f.write(info["lifted"][va])
                f.write("\n")
        chunk_files.append(c_path)

    # 3. bink_aot_dispatch.c (dispatch table + runtime registration entrypoint)
    disp_path = os.path.join(GEN_DIR, "bink_aot_dispatch.c")
    with open(disp_path, "w", encoding="utf-8") as f:
        f.write("#include \"bink_funcs.h\"\n")
        f.write("#include \"skyrecom/memory.h\"\n")
        f.write("#include \"skyrecom/dispatcher.h\"\n")
        f.write("#include \"skyrecom/bink.h\"\n")
        f.write("#include <stddef.h>\n\n")
        f.write("const recomp_entry_t g_skyrecom_bink_aot_table[] = {\n")
        for va in vas:
            f.write(f"    {{ 0x{va:08X}u, (recomp_func_t)bink_sub_{va:08X} }},\n")
        f.write("};\n\n")
        f.write("const uint32_t g_skyrecom_bink_aot_count = {0}u;\n\n".format(len(vas)))
        f.write("#if defined(__aarch64__) && !defined(_WIN32)\n")
        f.write("__attribute__((visibility(\"hidden\"))) ptrdiff_t g_skyrecom_mem_base_local = 0;\n")
        f.write("#endif\n\n")
        f.write("int skyrecom_bink_aot_bind_module(void) {\n")
        f.write("#if defined(__aarch64__) && !defined(_WIN32)\n")
        f.write("    g_skyrecom_mem_base_local = g_mem_base;\n")
        f.write("#endif\n")
        f.write("    for (uint32_t i = 0u; i < g_skyrecom_bink_aot_count; ++i) {\n")
        f.write("        if (skyrecom_dispatcher_register_aot_function(g_skyrecom_bink_aot_table[i].va,\n")
        f.write("                                                      (recomp_aot_func_t)g_skyrecom_bink_aot_table[i].func) != 0) {\n")
        f.write("            return -1;\n")
        f.write("        }\n")
        f.write("    }\n")
        f.write("    return (int)g_skyrecom_bink_aot_count;\n")
        f.write("}\n")
    chunk_files.append(disp_path)
    return chunk_files, vas


def compile_one(src_path):
    base = os.path.splitext(os.path.basename(src_path))[0]
    obj_path = os.path.join(OBJ_DIR, base + ".o")
    cmd = [
        CLANG_PATH,
        "--target=aarch64-linux-android28",
        "-march=armv8-a",
        "-mtune=generic",
        "-O2",
        "-fno-slp-vectorize",
        "-ffixed-x27",
        "-ffixed-x28",
        "-fPIC",
        "-DRECOMP_LOCAL_REGS",
        "-DRECOMP_NO_ICALL_TRACE",
        "-DSKYRECOM_PINNED_REGS",
        "-Wno-error=implicit-function-declaration",
        "-Wno-implicit-function-declaration",
        f"-I{GEN_DIR}",
        f"-I{INC_OVERRIDE}",
        f"-I{INC_RECOMP32}",
        f"-I{INC_RECOMP32_CPU}",
        f"-I{INC_RUNTIME}",
        "-c", src_path,
        "-o", obj_path,
    ]
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0:
        return obj_path, False, res.stderr
    return obj_path, True, ""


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
    if not load_align_ok or has_textrel:
        raise RuntimeError(f"ELF verification failed for {so_path}: 16KiB={load_align_ok}, TEXTREL={has_textrel}")
    re_out = subprocess.run([READELF_PATH, "--dyn-syms", so_path], capture_output=True, text=True).stdout
    if "__emutls_get_address" in re_out:
        raise RuntimeError(f"Unexpected __emutls_get_address found in {so_path}!")
    return load_align_ok, has_textrel


def main():
    t0 = time.time()
    print("=== SKYRECOM LE: BINK-AOT CLEAN-ROOM BUILDER ===")
    info = discover_and_lift()
    chunk_files, vas = write_sources(info)
    print(f"  Generated {len(chunk_files)} C units for {len(vas)} functions (0 proprietary data bytes embedded).")

    objs = []
    with ThreadPoolExecutor(max_workers=5) as ex:
        futs = [ex.submit(compile_one, p) for p in chunk_files]
        for fut in as_completed(futs):
            obj_p, ok, err = fut.result()
            if not ok:
                print(f"ERROR compiling {obj_p}:\n{err}")
                sys.exit(1)
            objs.append(obj_p)
    objs.sort()

    os.makedirs(os.path.dirname(OUT_SO), exist_ok=True)
    cmd_link = [
        CLANG_PATH,
        "--target=aarch64-linux-android28",
        "-shared",
        *objs,
        f"-L{os.path.dirname(LIBTESV_SO)}", "-lTESV",
        "-Wl,-soname,libskyrecom_bink_aot.so",
        "-Wl,-Bsymbolic",
        "-Wl,-rpath,$ORIGIN",
        "-Wl,-z,max-page-size=16384",
        "-Wl,--no-undefined",
        "-lm", "-lc",
        "-o", OUT_SO,
    ]
    res = subprocess.run(cmd_link, capture_output=True, text=True)
    if res.returncode != 0:
        print("LINK ERROR:\n", res.stderr)
        sys.exit(1)

    align_ok, textrel = verify_elf(OUT_SO)
    so_size = os.path.getsize(OUT_SO)
    so_sha = sha256_file(OUT_SO)

    manifest = {
        "module": "libskyrecom_bink_aot.so",
        "clean_room_data_free": True,
        "reference_binkw32_dll_sha256": info["bink_sha256"],
        "image_base": f"0x{info['image_base']:08X}",
        "size_of_image": f"0x{info['size_of_image']:08X}",
        "entry_point_va": f"0x{info['entry_va']:08X}",
        "lifted_functions": len(vas),
        "bink_iat_slots": info["iat_count"],
        "so_size_bytes": so_size,
        "so_sha256": so_sha,
        "elf_16kb_aligned": align_ok,
        "elf_textrel": textrel,
        "required_exports": {k: f"0x{v:08X}" for k, v in REQUIRED_TESV_EXPORTS.items()},
    }
    os.makedirs(os.path.dirname(MANIFEST_JSON), exist_ok=True)
    with open(MANIFEST_JSON, "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=2)

    dt = time.time() - t0
    print(f"SUCCESS: {OUT_SO} ({so_size:,} B, sha256={so_sha[:16]}..., funcs={len(vas)}, 16KiB={align_ok}, TEXTREL={textrel}) in {dt:.2f}s")


if __name__ == "__main__":
    main()
