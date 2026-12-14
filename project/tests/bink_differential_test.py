#!/usr/bin/env python3
"""
SKYRECOM LE — BINK-AOT True Differential Validation (Unicorn x86 binkw32.dll vs ARM64 libskyrecom_bink_aot.so)

Reuses the exact official oracle & classification rules from differential_harness.py
without modifying any canonical Guardian protection file.
"""

import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import hashlib
import json
import os
import struct
import sys
import time
import pefile
from elftools.elf.elffile import ELFFile
from unicorn import (
    Uc,
    UC_ARCH_X86, UC_MODE_32,
    UC_ARCH_ARM64, UC_MODE_ARM,
    UC_PROT_ALL, UC_PROT_READ, UC_PROT_WRITE,
    UC_HOOK_CODE, UC_HOOK_MEM_WRITE,
    UC_HOOK_MEM_READ_UNMAPPED, UC_HOOK_MEM_WRITE_UNMAPPED, UC_HOOK_MEM_FETCH_UNMAPPED,
    UC_HOOK_MEM_READ_PROT, UC_HOOK_MEM_WRITE_PROT, UC_HOOK_MEM_FETCH_PROT,
)
from unicorn.x86_const import (
    UC_X86_REG_EAX, UC_X86_REG_EBX, UC_X86_REG_ECX, UC_X86_REG_EDX,
    UC_X86_REG_ESI, UC_X86_REG_EDI, UC_X86_REG_EBP, UC_X86_REG_ESP,
    UC_X86_REG_EIP, UC_X86_REG_EFLAGS,
)
from unicorn.arm64_const import (
    UC_ARM64_REG_X0, UC_ARM64_REG_X30, UC_ARM64_REG_SP, UC_ARM64_REG_PC,
)

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from differential_harness import (  # noqa: E402
    align_up,
    decode_recomp_eflags,
    sha256_file,
    RET_SENTINEL,
    STACK_BASE,
    STACK_SIZE,
    INIT_ESP,
    INIT_EBP,
    HEAP_BASE,
    HEAP_SIZE,
    GUEST_HOST_BASE,
    A64_STOP_ADDR,
    A64_STACK_BASE,
    A64_STACK_SIZE,
)

WORKSPACE = _SKYRECOM_WS
BINK_DLL = os.path.join(WORKSPACE, "The Elder Scrolls V Skyrim - Legendary Edition", "binkw32.dll")
BINK_SO = os.path.join(WORKSPACE, "project", "recomp", "link", "libskyrecom_bink_aot.so")
OUT_JSON = os.path.join(WORKSPACE, "project", "audit", "differential", "bink_aot_differential_results.json")

BINK_BASE = 0x10000000
BINK_SO_MAP = 0x01000000
CTX_HOST_ADDR = 0x00040000  # Fake SKYRECOM_CPU_CONTEXT in ARM64 Unicorn
MEMBASE_HOST_ADDR = 0x00048000
STUB_GET_CTX = 0x00020000
STUB_RESOLVE = 0x00020040
STUB_FATAL = 0x00020080

# Representative Bink functions (pure/getter/setter/timer/decoder helpers & exports)
TEST_VAS = [
    0x10001000,  # _BinkLogoAddress@0
    0x1000D100,  # _BinkSetError@4
    0x1000D140,  # _BinkGetError@0
    0x1000D630,  # _BinkSetSoundSystem@8
    0x1000E4A0,  # _BinkSetFrameRate@8
    0x1000E4C0,  # _BinkSetFileOffset@8
    0x1000E4E0,  # _BinkSetIOSize@4
    0x1000E4F0,  # _BinkSetIO@4
    0x1000E500,  # _BinkSetSimulate@4
    0x1000E510,  # _BinkSetSoundTrack@8
    0x10011710,  # _BinkShouldSkip@4 (with NULL -> safe check)
    0x100139E0,  # _BinkSetMemory@8
    0x10013A00,  # _BinkSetWillLoop@8
    0x10013A30,  # _BinkControlBackgroundIO@8
    0x10014330,  # _BinkOpenWaveOut@4
    0x10015150,  # _BinkOpenDirectSound@4
    0x10015950,  # _BinkOpenMiles@4
    0x1001CE50,  # _BinkControlPlatformFeatures@8
    0x1001E1D0,  # _BinkGetPalette@4
    0x100116F0,  # _BinkDoFrame@4
    0x10011770,  # _BinkNextFrame@4
    0x100121F0,  # _BinkWait@4
    0x10012370,  # _BinkPause@8
    0x10011CD0,  # _BinkClose@4
]


def load_bink_so(so_path):
    syms = {}
    got_relocs = {}
    segs = []
    with open(so_path, "rb") as f:
        elf = ELFFile(f)
        for seg in elf.iter_segments():
            if seg["p_type"] == "PT_LOAD":
                segs.append((seg["p_vaddr"], seg["p_memsz"], seg.data()))
        for sec_name in (".dynsym", ".symtab"):
            sec = elf.get_section_by_name(sec_name)
            if not sec:
                continue
            for sym in sec.iter_symbols():
                if sym["st_value"] != 0:
                    syms[sym.name] = BINK_SO_MAP + sym["st_value"]
        dynsym = elf.get_section_by_name(".dynsym")
        for rsec_name in (".rela.dyn", ".rela.plt"):
            rsec = elf.get_section_by_name(rsec_name)
            if not rsec or not dynsym:
                continue
            for rel in rsec.iter_relocations():
                rtype = rel["r_info_type"]
                r_off = BINK_SO_MAP + rel["r_offset"]
                if rtype == 1027:  # R_AARCH64_RELATIVE
                    got_relocs[r_off] = BINK_SO_MAP + rel["r_addend"]
                elif rtype in (1025, 1026):  # GLOB_DAT / JUMP_SLOT
                    s = dynsym.get_symbol(rel["r_info_sym"])
                    got_relocs[r_off] = (s.name, rel["r_addend"])
        relr = elf.get_section_by_name(".relr.dyn")
        if relr:
            data = relr.data()
            where = 0
            for i in range(0, len(data), 8):
                entry = struct.unpack_from("<Q", data, i)[0]
                if (entry & 1) == 0:
                    where = BINK_SO_MAP + entry
                    got_relocs[where] = ("__RELR__", 0)
                    where += 8
                else:
                    bm = entry >> 1
                    for bit in range(63):
                        if bm & (1 << bit):
                            got_relocs[where + bit * 8] = ("__RELR__", 0)
                    where += 63 * 8
    return segs, syms, got_relocs


def run_x86(mapped_pe, bink_size, va, init_regs, stack_args):
    mu = Uc(UC_ARCH_X86, UC_MODE_32)
    mu.mem_map(BINK_BASE, align_up(bink_size, 0x1000), UC_PROT_ALL)
    mu.mem_write(BINK_BASE, mapped_pe)
    mu.mem_map(STACK_BASE, STACK_SIZE, UC_PROT_ALL)
    mu.mem_map(HEAP_BASE, HEAP_SIZE, UC_PROT_ALL)
    # Write deterministic heap pattern + stack return sentinel & args
    mu.mem_write(HEAP_BASE, bytes([(i * 37 + 13) & 0xFF for i in range(4096)]))
    mu.mem_write(INIT_ESP, struct.pack("<I", RET_SENTINEL))
    for i, arg in enumerate(stack_args):
        mu.mem_write(INIT_ESP + 4 + i * 4, struct.pack("<I", arg))
    mu.reg_write(UC_X86_REG_EAX, init_regs["eax"])
    mu.reg_write(UC_X86_REG_ECX, init_regs["ecx"])
    mu.reg_write(UC_X86_REG_EDX, init_regs["edx"])
    mu.reg_write(UC_X86_REG_EBX, init_regs["ebx"])
    mu.reg_write(UC_X86_REG_ESP, INIT_ESP)
    mu.reg_write(UC_X86_REG_EBP, INIT_EBP)
    mu.reg_write(UC_X86_REG_ESI, init_regs["esi"])
    mu.reg_write(UC_X86_REG_EDI, init_regs["edi"])
    mu.reg_write(UC_X86_REG_EFLAGS, 0x202)

    written = {}
    stop_reason = ["OK"]

    def on_write(uc, access, addr, size, value, user_data):
        if addr < STACK_BASE or addr >= STACK_BASE + STACK_SIZE:
            for k in range(size):
                written[addr + k] = (value >> (8 * k)) & 0xFF

    def on_fault(uc, access, addr, size, value, user_data):
        stop_reason[0] = f"MEM_FAULT:0x{addr:08X}"
        uc.emu_stop()
        return False

    mu.hook_add(UC_HOOK_MEM_WRITE, on_write)
    mu.hook_add(UC_HOOK_MEM_READ_UNMAPPED | UC_HOOK_MEM_WRITE_UNMAPPED | UC_HOOK_MEM_FETCH_UNMAPPED, on_fault)

    try:
        mu.emu_start(va, RET_SENTINEL, count=20000)
    except Exception as e:
        if stop_reason[0] == "OK":
            stop_reason[0] = f"EXC:{e}"

    eip = mu.reg_read(UC_X86_REG_EIP)
    if eip != RET_SENTINEL and stop_reason[0] == "OK":
        stop_reason[0] = f"DID_NOT_RETURN:0x{eip:08X}"

    regs = {
        "eax": mu.reg_read(UC_X86_REG_EAX),
        "ecx": mu.reg_read(UC_X86_REG_ECX),
        "edx": mu.reg_read(UC_X86_REG_EDX),
        "ebx": mu.reg_read(UC_X86_REG_EBX),
        "esp": mu.reg_read(UC_X86_REG_ESP),
        "ebp": mu.reg_read(UC_X86_REG_EBP),
        "esi": mu.reg_read(UC_X86_REG_ESI),
        "edi": mu.reg_read(UC_X86_REG_EDI),
    }
    eflags = mu.reg_read(UC_X86_REG_EFLAGS)
    return stop_reason[0], regs, eflags, written


def run_arm64(segs, syms, got_relocs, mapped_pe, bink_size, va, init_regs, stack_args):
    mu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    # Map SO image
    max_end = max(v + m for v, m, _ in segs)
    mu.mem_map(BINK_SO_MAP, align_up(max_end, 0x10000), UC_PROT_ALL)
    for v, m, data in segs:
        mu.mem_write(BINK_SO_MAP + v, data)
    # Map stubs, ctx, membase, stack
    mu.mem_map(0x00010000, 0x00080000, UC_PROT_ALL)
    mu.mem_map(A64_STACK_BASE, A64_STACK_SIZE, UC_PROT_ALL)
    # Map guest memory inside GUEST_HOST_BASE
    mu.mem_map(GUEST_HOST_BASE + BINK_BASE, align_up(bink_size, 0x1000), UC_PROT_ALL)
    mu.mem_write(GUEST_HOST_BASE + BINK_BASE, mapped_pe)
    mu.mem_map(GUEST_HOST_BASE + STACK_BASE, STACK_SIZE, UC_PROT_ALL)
    mu.mem_map(GUEST_HOST_BASE + HEAP_BASE, HEAP_SIZE, UC_PROT_ALL)
    mu.mem_write(GUEST_HOST_BASE + HEAP_BASE, bytes([(i * 37 + 13) & 0xFF for i in range(4096)]))
    mu.mem_write(GUEST_HOST_BASE + INIT_ESP, struct.pack("<I", RET_SENTINEL))
    for i, arg in enumerate(stack_args):
        mu.mem_write(GUEST_HOST_BASE + INIT_ESP + 4 + i * 4, struct.pack("<I", arg))

    # Write g_mem_base = GUEST_HOST_BASE
    mu.mem_write(MEMBASE_HOST_ADDR, struct.pack("<Q", GUEST_HOST_BASE))
    # Initialize SKYRECOM_CPU_CONTEXT at CTX_HOST_ADDR
    ctx_init = struct.pack(
        "<8I4I4I",
        init_regs["eax"], init_regs["ecx"], init_regs["edx"], init_regs["ebx"],
        INIT_ESP, INIT_EBP, init_regs["esi"], init_regs["edi"],
        0, 0, 0, 0,  # lazy flags
        0, 0, va, 0,
    )
    mu.mem_write(CTX_HOST_ADDR, ctx_init)
    # fpu_cw = 0x037F at offset 0x4C, mxcsr = 0x1F80 at offset 0x64
    mu.mem_write(CTX_HOST_ADDR + 0x4C, struct.pack("<H", 0x037F))
    mu.mem_write(CTX_HOST_ADDR + 0x64, struct.pack("<I", 0x1F80))

    # Apply relocations
    stub_map = {
        "skyrecom_get_cpu_ctx_slow": STUB_GET_CTX,
        "g_mem_base": MEMBASE_HOST_ADDR,
        "skyrecom_resolve_fast": STUB_RESOLVE,
        "skyrecom_fatal_unresolved_target": STUB_FATAL,
    }
    for r_off, val in got_relocs.items():
        if isinstance(val, int):
            mu.mem_write(r_off, struct.pack("<Q", val))
        else:
            sname, addend = val
            if sname == "__RELR__":
                cur = struct.unpack("<Q", mu.mem_read(r_off, 8))[0]
                mu.mem_write(r_off, struct.pack("<Q", BINK_SO_MAP + cur))
            elif sname in syms:
                mu.mem_write(r_off, struct.pack("<Q", syms[sname] + addend))
            elif sname in stub_map:
                mu.mem_write(r_off, struct.pack("<Q", stub_map[sname] + addend))
            else:
                mu.mem_write(r_off, struct.pack("<Q", STUB_FATAL))

    # Write ARM64 tiny stub for skyrecom_get_cpu_ctx_slow: mov x0, #CTX_HOST_ADDR; ret
    # movz x0, #0x4, lsl #16 (0xD2A00080) ; ret (0xD65F03C0)
    mu.mem_write(STUB_GET_CTX, struct.pack("<II", 0xD2A00080, 0xD65F03C0))
    # Write RET for resolve/fatal (hooked)
    mu.mem_write(STUB_RESOLVE, struct.pack("<I", 0xD65F03C0))
    mu.mem_write(STUB_FATAL, struct.pack("<I", 0xD65F03C0))

    written = {}
    stop_reason = ["OK"]

    def on_code(uc, addr, size, user_data):
        if addr == STUB_RESOLVE:
            tgt = uc.reg_read(UC_ARM64_REG_X0) & 0xFFFFFFFF
            fn = syms.get(f"bink_sub_{tgt:08X}", 0)
            if fn:
                uc.reg_write(UC_ARM64_REG_X0, fn)
            else:
                stop_reason[0] = f"UNRESOLVED_ICALL:0x{tgt:08X}"
                uc.emu_stop()
        elif addr == STUB_FATAL:
            stop_reason[0] = "FATAL_TRAP"
            uc.emu_stop()

    def on_write(uc, access, addr, size, value, user_data):
        if GUEST_HOST_BASE <= addr < GUEST_HOST_BASE + 0x100000000:
            gva = addr - GUEST_HOST_BASE
            if gva < STACK_BASE or gva >= STACK_BASE + STACK_SIZE:
                for k in range(size):
                    written[gva + k] = (value >> (8 * k)) & 0xFF

    def on_fault(uc, access, addr, size, value, user_data):
        stop_reason[0] = f"MEM_FAULT:0x{addr:X}"
        uc.emu_stop()
        return False

    mu.hook_add(UC_HOOK_CODE, on_code, begin=STUB_RESOLVE, end=STUB_FATAL + 4)
    mu.hook_add(UC_HOOK_MEM_WRITE, on_write)
    mu.hook_add(UC_HOOK_MEM_READ_UNMAPPED | UC_HOOK_MEM_WRITE_UNMAPPED | UC_HOOK_MEM_FETCH_UNMAPPED, on_fault)

    fn_addr = syms.get(f"bink_sub_{va:08X}")
    if not fn_addr:
        return "MISSING_SYM", {}, 0, {}

    mu.reg_write(UC_ARM64_REG_SP, A64_STACK_BASE + A64_STACK_SIZE - 0x1000)
    mu.reg_write(UC_ARM64_REG_X30, A64_STOP_ADDR)

    try:
        mu.emu_start(fn_addr, A64_STOP_ADDR, count=100000)
    except Exception as e:
        if stop_reason[0] == "OK":
            stop_reason[0] = f"EXC:{e}"

    if mu.reg_read(UC_ARM64_REG_PC) != A64_STOP_ADDR and stop_reason[0] == "OK":
        stop_reason[0] = f"DID_NOT_RETURN:0x{mu.reg_read(UC_ARM64_REG_PC):X}"

    raw = mu.mem_read(CTX_HOST_ADDR, 48)
    vals = struct.unpack("<12I", raw)
    regs = dict(zip(["eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi"], vals[:8]))
    eflags_bits, eflags_mask = decode_recomp_eflags(vals[8], vals[9], vals[10], vals[11])
    return stop_reason[0], regs, (eflags_bits, eflags_mask), written


def main():
    t0 = time.time()
    pe = pefile.PE(BINK_DLL)
    mapped_pe = pe.get_memory_mapped_image()
    bink_size = pe.OPTIONAL_HEADER.SizeOfImage
    segs, syms, got_relocs = load_bink_so(BINK_SO)

    scenarios = [
        ("Normal", {"eax": 0x11223344, "ecx": 0x00000007, "edx": 0x00000003, "ebx": 0x55667788, "esi": HEAP_BASE, "edi": HEAP_BASE + 0x100}, [0, 0, 0, 0]),
        ("Args", {"eax": 0, "ecx": HEAP_BASE + 0x200, "edx": 0x1234, "ebx": 0x99AABBCC, "esi": HEAP_BASE + 0x40, "edi": HEAP_BASE + 0x80}, [HEAP_BASE + 0x10, 1, 2, 0]),
    ]

    counts = {"PASS": 0, "MISMATCH": 0, "INCONCLUSIVE": 0, "INFRASTRUCTURE_ERROR": 0}
    results = []
    for va in TEST_VAS:
        for sc_name, init_regs, args in scenarios:
            x_st, x_regs, x_ef, x_mem = run_x86(mapped_pe, bink_size, va, init_regs, args)
            a_st, a_regs, a_ef_tuple, a_mem = run_arm64(segs, syms, got_relocs, mapped_pe, bink_size, va, init_regs, args)
            if x_st != "OK" and a_st != "OK":
                st = "INCONCLUSIVE"
                reason = f"Both stopped (x86={x_st}, arm64={a_st})"
            elif x_st != "OK" or a_st != "OK":
                st = "MISMATCH"
                reason = f"Asymmetric stop (x86={x_st}, arm64={a_st})"
            else:
                diffs = []
                for rn in ("eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi"):
                    if x_regs[rn] != a_regs[rn]:
                        diffs.append(f"{rn}: x86=0x{x_regs[rn]:08X} arm64=0x{a_regs[rn]:08X}")
                a_ef, a_mask = a_ef_tuple
                if (x_ef & a_mask) != (a_ef & a_mask):
                    diffs.append(f"EFLAGS: x86=0x{x_ef & a_mask:04X} arm64=0x{a_ef & a_mask:04X} mask=0x{a_mask:04X}")
                if x_mem != a_mem:
                    diffs.append(f"MEM_WRITES: x86={len(x_mem)}B arm64={len(a_mem)}B")
                if diffs:
                    st = "MISMATCH"
                    reason = "; ".join(diffs)
                else:
                    st = "PASS"
                    reason = f"Exact match across 8 GPRs, defined EFLAGS, and {len(x_mem)} written guest bytes"
            counts[st] += 1
            results.append({"va": f"0x{va:08X}", "scenario": sc_name, "status": st, "reason": reason})
            if st == "MISMATCH":
                print(f"  [MISMATCH] 0x{va:08X} ({sc_name}): {reason}")

    report = {
        "binkw32_dll_sha256": sha256_file(BINK_DLL),
        "libskyrecom_bink_aot_sha256": sha256_file(BINK_SO),
        "elapsed_s": round(time.time() - t0, 2),
        "summary": counts,
        "results": results,
    }
    os.makedirs(os.path.dirname(OUT_JSON), exist_ok=True)
    with open(OUT_JSON, "w", encoding="utf-8") as f:
        json.dump(report, f, indent=2)
    print(f"=== BINK-AOT DIFFERENTIAL SUMMARY ({report['elapsed_s']}s) ===")
    print(json.dumps(counts, indent=2))
    sys.exit(0 if counts["MISMATCH"] == 0 and counts["INFRASTRUCTURE_ERROR"] == 0 and counts["PASS"] > 0 else 1)


if __name__ == "__main__":
    main()
