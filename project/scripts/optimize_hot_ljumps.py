"""
SKYRECOM LE — Exact PE Jump-Table Devirtualizer for Hot AOT Chunks (CPU Wave 19)

Replaces lifter-generated giant `switch (_itail_tgt)` blocks (up to 4,669 fake
instruction-label cases per function!) with exact inline `switch (idx)` tables
verified directly against read-only TESV.exe.unpacked.exe, preserving
`default: RECOMP_ITAIL(...);` as an exact safety net.

Outputs cleaned C copies to `project/recomp/pgo_use/opt_src/` (never modifying
`project/recomp/hot_src/`) and compiles them into `project/recomp/pgo_use/aot_obj/`
with the exact build_pgo_use.py `-O2 -fprofile-use` flags.
"""
import os
import re
import sys
import time
import struct
import subprocess
from concurrent.futures import ThreadPoolExecutor, as_completed

sys.path.insert(0, r"D:\SKYRECOM LE EXP\project\scripts")
import build_pgo_use as bpu

EXE_CANDIDATES = [
    r"D:\SKYRECOM LE EXP\The Elder Scrolls V Skyrim - Legendary Edition\TESV.exe.unpacked.exe",
    r"D:\SKYRECOM LE\The Elder Scrolls V Skyrim - Legendary Edition\TESV.exe.unpacked.exe",
]
OPT_SRC_DIR = os.path.join(bpu.PGO_USE_DIR, "opt_src")

TARGET_CHUNKS = [
    "recomp_3123.c",            # sub_0094C050 (4.54% TOTAL — 5.40% Main + 5.66% W!)
    "recomp_5347.c",            # sub_00E5FFF0 (0.97% W), sub_00E5C320, sub_00E5BBC0, sub_00E5B0A0
    "recomp_5459.c",            # sub_00EBF040 (1.07% W), sub_00EBDDB0
    "recomp_5457.c",            # sub_00EBB250 (0.28% W), sub_00EB9540 (0.25% W), sub_00EB82A0 (0.25% W)
    "recomp_5466.c",            # sub_00ECCD00 (0.63% W), sub_00ECC210 (0.30% W)
    "recomp_5202.c",            # sub_00DF4410 (0.36% W), sub_00DF3CD0, sub_00DF5260, sub_00DF56E0
    "recomp_4621.c",            # sub_00CA2610 (0.81% Main), sub_00CA20B0 (0.31% Main)
    "recomp_4694.c",            # sub_00CD7C20 (0.50% Main — pure external tail call!)
    "recomp_3052.c",            # sub_0092A150 (0.24% W), sub_00929F40
    "recomp_are_incremental.c", # sub_00C93840 (0.93% Main)
]

# Pure external tail-call functions where `_ljump` never targets an internal label
PURE_EXT_TAIL_FUNCS = {"sub_00CD7C20"}


class PEImage:
    def __init__(self, path):
        self.data = open(path, "rb").read()
        e_lfanew = struct.unpack_from("<I", self.data, 0x3C)[0]
        nsect = struct.unpack_from("<H", self.data, e_lfanew + 6)[0]
        opt_sz = struct.unpack_from("<H", self.data, e_lfanew + 20)[0]
        image_base = struct.unpack_from("<I", self.data, e_lfanew + 24 + 28)[0]
        sect_off = e_lfanew + 24 + opt_sz
        self.sects = []
        for i in range(nsect):
            off = sect_off + i * 40
            vsize, vaddr, rsize, rptr = struct.unpack_from("<IIII", self.data, off + 8)
            self.sects.append((image_base + vaddr, image_base + vaddr + max(vsize, rsize), rptr))

    def read_u32(self, va):
        for s, e, rp in self.sects:
            if s <= va < e:
                return struct.unpack_from("<I", self.data, rp + (va - s))[0]
        return None


def strip_ljump_block(body):
    m = re.search(r"[ \t]*_ljump:\s*switch \(_itail_tgt\) \{", body)
    if not m:
        return body
    i = m.end() - 1  # at '{'
    depth = 0
    while i < len(body):
        if body[i] == "{":
            depth += 1
        elif body[i] == "}":
            depth -= 1
            if depth == 0:
                end = i + 1
                if end < len(body) and body[end] == "\n":
                    end += 1
                return body[:m.start()] + body[end:]
        i += 1
    raise RuntimeError("Unbalanced braces in _ljump block")


def optimize_function(sym, body, pe):
    if "switch (_itail_tgt)" not in body or "goto _ljump;" not in body:
        return body, None

    labels = set(int(x, 16) for x in re.findall(r"^L_([0-9A-Fa-f]{8}):", body, re.M))
    old_cases = len(re.findall(r"case 0x[0-9A-Fa-f]+u: goto L_", body))

    # Case 1: verified pure external tail call (e.g. sub_00CD7C20)
    if sym in PURE_EXT_TAIL_FUNCS:
        lj_pat = re.compile(r"\{ _itail_tgt = \(uint32_t\)\(([^;]+)\); goto _ljump; \}")
        matches = list(lj_pat.finditer(body))
        if len(matches) != 1:
            return body, None
        expr = matches[0].group(1)
        new_body = lj_pat.sub(
            f"{{ _itail_tgt = (uint32_t)({expr}); RECOMP_ITAIL(_itail_tgt); {{ SKYRECOM_AOT_RET(); }} }}",
            body,
        )
        new_body = strip_ljump_block(new_body)
        assert "goto _ljump;" not in new_body and "switch (_itail_tgt)" not in new_body
        return new_body, f"{sym}: external tail call ({old_cases} fake cases -> 0)"

    # Case 2: Every goto _ljump in this function is a direct jump table MEM32(reg * 4 + 0xTABLE)
    all_ljumps = re.findall(r"\{ _itail_tgt = [^;]+; goto _ljump; \}", body)
    tbl_pat = re.compile(
        r"\{ _itail_tgt = \(uint32_t\)\(MEM32\(([a-z]{3}) \* 4 \+ 0x([0-9A-Fa-f]+)\)\); goto _ljump; \}"
    )
    tbl_matches = list(tbl_pat.finditer(body))
    if not tbl_matches or len(tbl_matches) != len(all_ljumps):
        return body, None

    repl_info = []
    def repl(m):
        reg = m.group(1)
        tva = int(m.group(2), 16)
        entries = []
        va = tva
        while len(entries) < 512:
            v = pe.read_u32(va)
            if v in labels:
                entries.append(v)
                va += 4
            else:
                break
        assert len(entries) >= 2, f"{sym}: jump table 0x{tva:08X} had <2 valid targets!"
        repl_info.append((tva, len(entries), len(set(entries))))
        lines = [f"{{ switch ({reg}) {{"]
        for idx, tgt in enumerate(entries):
            lines.append(f"      case {idx}u: goto L_{tgt:08X};")
        lines.append(
            f"      default: {{ _itail_tgt = (uint32_t)(MEM32({reg} * 4 + 0x{tva:X}u)); RECOMP_ITAIL(_itail_tgt); {{ SKYRECOM_AOT_RET(); }} }}"
        )
        lines.append("    } }")
        return "\n".join(lines)

    new_body = tbl_pat.sub(repl, body)
    new_body = strip_ljump_block(new_body)
    assert "goto _ljump;" not in new_body, f"{sym}: leftover goto _ljump!"
    assert "switch (_itail_tgt)" not in new_body, f"{sym}: leftover switch (_itail_tgt)!"
    tot_entries = sum(x[1] for x in repl_info)
    tot_uniq = sum(x[2] for x in repl_info)
    return new_body, f"{sym}: {len(repl_info)} tbl(s), {old_cases} fake cases -> {tot_entries} direct cases ({tot_uniq} uniq)"


def process_chunk(fn, pe):
    src_path = os.path.join(bpu.HOT_SRC, fn)
    txt = open(src_path, encoding="utf-8").read()
    # Split into header + per-function segments
    parts = re.split(r"(?=^SKYRECOM_AOT_DECL\(sub_[0-9A-Fa-f]{8}\) \{)", txt, flags=re.M)
    out_parts = [parts[0]]
    logs = []
    for part in parts[1:]:
        m = re.match(r"^SKYRECOM_AOT_DECL\((sub_[0-9A-Fa-f]{8})\) \{", part)
        if not m:
            out_parts.append(part)
            continue
        sym = m.group(1)
        # In recomp_are_incremental.c, optimize only sub_00C93840 (and any clean table funcs)
        if fn == "recomp_are_incremental.c" and sym != "sub_00C93840":
            out_parts.append(part)
            continue
        new_part, msg = optimize_function(sym, part, pe)
        out_parts.append(new_part)
        if msg:
            logs.append(msg)
    out_path = os.path.join(OPT_SRC_DIR, fn)
    with open(out_path, "w", encoding="utf-8") as f:
        f.write("".join(out_parts))
    return out_path, logs


def compile_opt_chunk(fn, src_path, pch_out):
    dst = os.path.join(bpu.PGO_USE_AOT, fn[:-2] + ".o")
    cmd = [bpu.NDK_CLANG, *bpu.AOT_CFLAGS, "-include-pch", pch_out, "-c", src_path, "-o", dst]
    t0 = time.time()
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=180)
    dt = time.time() - t0
    if r.returncode != 0:
        return ("error", fn, dt, r.stderr[:1200])
    return ("ok", fn, dt, f"{os.path.getsize(dst):,} bytes")


def main():
    exe_path = next((p for p in EXE_CANDIDATES if os.path.isfile(p)), None)
    assert exe_path, "TESV.exe.unpacked.exe not found!"
    pe = PEImage(exe_path)
    os.makedirs(OPT_SRC_DIR, exist_ok=True)
    os.makedirs(bpu.PGO_USE_AOT, exist_ok=True)

    print("=== CPU Wave 19 Part A: Exact PE Jump-Table Devirtualizer ===", flush=True)
    pch_out = bpu.build_pch()

    opt_paths = {}
    for fn in TARGET_CHUNKS:
        out_p, logs = process_chunk(fn, pe)
        opt_paths[fn] = out_p
        print(f"[PRUNE] {fn}:", flush=True)
        for lg in logs:
            print(f"    {lg}", flush=True)

    print(f"\n[COMPILE] Compiling {len(TARGET_CHUNKS)} devirtualized hot chunks into {bpu.PGO_USE_AOT} (5 workers)...", flush=True)
    errs = []
    with ThreadPoolExecutor(max_workers=5) as ex:
        futs = [ex.submit(compile_opt_chunk, fn, opt_paths[fn], pch_out) for fn in TARGET_CHUNKS]
        for fut in as_completed(futs):
            st, fn, dt, info = fut.result()
            print(f"  {fn:28s}: {st:5s} ({dt:5.1f}s) {info}", flush=True)
            if st != "ok":
                errs.append((fn, info))
    if errs:
        sys.exit(1)

    # Measure new ARM64 code size of sub_0094C050!
    nm = subprocess.run([bpu.LLVM_NM, "-S", os.path.join(bpu.PGO_USE_AOT, "recomp_3123.o")],
                        capture_output=True, text=True, check=True).stdout
    for line in nm.splitlines():
        if " sub_0094C050" in line:
            sz = int(line.split()[1], 16)
            print(f"\n[WIN!] sub_0094C050 code size: 451,852 B -> {sz:,} B ({451852/max(sz,1):.2f}x smaller!)", flush=True)


if __name__ == "__main__":
    main()
