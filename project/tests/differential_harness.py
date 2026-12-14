#!/usr/bin/env python3
"""
SKYRECOM LE — Official True Differential Validation Harness (x86 vs ARM64)
Mission M05-C02

Executes the original x86 32-bit code from TESV.exe.unpacked.exe and the
statically recompiled AArch64 code from libTESV.so from semantically equivalent
initial states, comparing:
  - All 8 GPRs (EAX, EBX, ECX, EDX, ESI, EDI, EBP, ESP)
  - Defined x86 EFLAGS (CF, PF, ZF, SF, OF) decoded from PCRecomp lazy flags
  - Live guest stack memory [ESP_final .. ESP_init + 0x80]
  - All written guest memory bytes (heap, .data, .tls, TEB)
  - Return value (EAX) and calling-convention stack delta (ESP)
  - Side effects & first relevant divergence

Official Classifications ONLY:
  PASS | MISMATCH | INCONCLUSIVE | INFRASTRUCTURE_ERROR | NOT_TESTED
"""

import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import argparse
import hashlib
import json
import os
import platform
import struct
import sys
import time
import pefile
import unicorn
from elftools.elf.elffile import ELFFile
from unicorn import (
    Uc,
    UC_ARCH_X86, UC_MODE_32,
    UC_ARCH_ARM64, UC_MODE_ARM,
    UC_PROT_NONE, UC_PROT_READ, UC_PROT_WRITE, UC_PROT_EXEC, UC_PROT_ALL,
    UC_HOOK_CODE, UC_HOOK_INTR, UC_HOOK_MEM_WRITE,
    UC_HOOK_MEM_READ_UNMAPPED, UC_HOOK_MEM_WRITE_UNMAPPED, UC_HOOK_MEM_FETCH_UNMAPPED,
    UC_HOOK_MEM_READ_PROT, UC_HOOK_MEM_WRITE_PROT, UC_HOOK_MEM_FETCH_PROT,
)
from unicorn.x86_const import (
    UC_X86_REG_EAX, UC_X86_REG_EBX, UC_X86_REG_ECX, UC_X86_REG_EDX,
    UC_X86_REG_ESI, UC_X86_REG_EDI, UC_X86_REG_EBP, UC_X86_REG_ESP,
    UC_X86_REG_EIP, UC_X86_REG_EFLAGS, UC_X86_REG_FS, UC_X86_REG_GDTR,
    UC_X86_REG_CS, UC_X86_REG_DS, UC_X86_REG_ES, UC_X86_REG_SS,
)
from unicorn.arm64_const import (
    UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2, UC_ARM64_REG_W0,
    UC_ARM64_REG_X30, UC_ARM64_REG_SP, UC_ARM64_REG_PC,
)

PE_PATH = _os.path.join(_SKYRECOM_WS, 'The Elder Scrolls V Skyrim - Legendary Edition', 'TESV.exe.unpacked.exe')
SO_PATH = _os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'link', 'libTESV.so')
OUT_JSON = _os.path.join(_SKYRECOM_WS, 'project', 'audit', 'differential', 'm05c_differential_results.json')

# Guest memory layout (NULL page 0x00000000..0x0000FFFF intentionally UNMAPPED)
GDT_BASE        = 0x000F0000
GDT_SIZE        = 0x00010000
STACK_BASE      = 0x00100000
STACK_SIZE      = 0x00100000   # 1 MB: 0x00100000..0x00200000 (TEB & TLS at 0x00180000..0x00198000, stack top at 0x001FFF00)
TEB_VA          = 0x00180000
TLS_VECTOR_VA   = 0x00190000
TLS_TEMPLATE_VA = 0x00191000
INIT_ESP        = 0x001FFF00
INIT_EBP        = 0x001FFF80
HEAP_BASE       = 0x00300000
HEAP_SIZE       = 0x00040000   # 256 KB deterministic scratch heap
VALLOC_BASE     = 0x20000000   # Scratch arena for VirtualAlloc when iat_stubs=True
VALLOC_SIZE     = 0x00400000   # 4 MB
RET_SENTINEL    = 0xDEAD0000   # Matches RECOMP_RETADDR

PE_IMAGE_BASE   = 0x00400000
PE_TLS_SRC_VA   = 0x01BC2000
PE_TLS_SRC_SIZE = 0x2600
PE_TLS_IDX_VA   = 0x01BBEB54
IAT_START_VA    = 0x0106B000
IAT_END_VA      = 0x0106B500

# Host ARM64 Unicorn virtual layout
SO_MAP_BASE       = 0x00000000
SO_MAP_SIZE       = 0x0A000000
A64_STOP_ADDR     = 0x00010000
A64_STUB_BASE     = 0x00020000
GUEST_HOST_BASE   = 0x100000000
A64_STACK_BASE    = 0x7000000000
A64_STACK_SIZE    = 0x0000400000
A64_HOST_HEAP     = 0x7100000000
A64_HOST_HEAP_SZ  = 0x0004000000

# PCRecomp lazy flag constants (must match tools/pcrecomp/runtime/recomp32/recomp_types.h)
FK_NONE   = 0
FK_CMP    = 1
FK_ADD    = 2
FK_TEST   = 3
FK_BT     = 4
FK_FCOM   = 5
FK_INC    = 6
FK_DEC    = 7
FK_EFLAGS = 8

FLAG_CF = 0x0001
FLAG_PF = 0x0004
FLAG_AF = 0x0010
FLAG_ZF = 0x0040
FLAG_SF = 0x0080
FLAG_DF = 0x0400
FLAG_OF = 0x0800


def sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while chunk := f.read(1 << 20):
            h.update(chunk)
    return h.hexdigest()


def align_up(v: int, a: int) -> int:
    return (v + a - 1) & ~(a - 1)


def align_down(v: int, a: int) -> int:
    return v & ~(a - 1)


def parity8(x: int) -> int:
    x &= 0xFF
    x ^= x >> 4
    x ^= x >> 2
    x ^= x >> 1
    return (~x) & 1


def decode_recomp_eflags(kind_raw: int, a: int, b: int, cf_in: int):
    """
    Decode PCRecomp lazy flag tuple (g_flag_k, g_flag_a, g_flag_b, g_flag_cf)
    into (eflags_value, defined_mask) matching recomp_eflags() in recomp_types.h.
    Returns (eflags_bits, mask_of_comparable_bits).
    """
    sh = (kind_raw >> 8) & 0xFF
    kind = kind_raw & 0xFF
    a &= 0xFFFFFFFF
    b &= 0xFFFFFFFF
    cf = cf_in & 1
    of = 0

    if kind == FK_NONE or kind == FK_FCOM:
        # Arithmetic flags were not updated by any flag-writing op (or fcom only).
        return (0x202 | cf, 0)

    if kind == FK_EFLAGS:
        e = (a & (FLAG_CF | FLAG_PF | FLAG_ZF | FLAG_SF | FLAG_OF)) | 0x202
        return (e, FLAG_CF | FLAG_PF | FLAG_ZF | FLAG_SF | FLAG_OF)

    if kind in (FK_ADD, FK_INC):
        r = (a + b) & 0xFFFFFFFF
        if kind == FK_ADD:
            cf = 1 if r < a else 0
        of = ((~(a ^ b) & (a ^ r)) >> 31) & 1
        mask = FLAG_CF | FLAG_PF | FLAG_ZF | FLAG_SF | FLAG_OF
    elif kind == FK_TEST:
        r = (a & b) & 0xFFFFFFFF
        # Logic/shift ops define ZF, SF, PF, CF (OF is undefined for multi-bit shifts, 0 for logic)
        mask = FLAG_CF | FLAG_PF | FLAG_ZF | FLAG_SF
    elif kind == FK_BT:
        r = 0
        cf = (a >> (b & 31)) & 1
        return (0x202 | cf, FLAG_CF)
    else:  # FK_CMP, FK_DEC
        r = (a - b) & 0xFFFFFFFF
        if kind == FK_CMP:
            cf = 1 if a < b else 0
        of = (((a ^ b) & (a ^ r)) >> 31) & 1
        mask = FLAG_CF | FLAG_PF | FLAG_ZF | FLAG_SF | FLAG_OF

    zf = 1 if r == 0 else 0
    sf = (r >> 31) & 1
    pf = parity8((r >> sh) & 0xFF) if sh else parity8(r & 0xFF)
    e = 0x202 | (cf * FLAG_CF) | (pf * FLAG_PF) | (zf * FLAG_ZF) | (sf * FLAG_SF) | (of * FLAG_OF)
    return (e, mask)


def make_gdt_entry(base: int, limit: int, access: int, flags: int) -> bytes:
    """Build an 8-byte x86 32-bit GDT descriptor."""
    desc = (limit & 0xFFFF)
    desc |= (base & 0xFFFFFF) << 16
    desc |= (access & 0xFF) << 40
    desc |= ((limit >> 16) & 0xF) << 48
    desc |= (flags & 0xF) << 52
    desc |= ((base >> 24) & 0xFF) << 56
    return struct.pack("<Q", desc)


class DifferentialAssets:
    """Loads TESV.exe and libTESV.so once and shares immutable images across test cases."""

    def __init__(self, pe_path: str = PE_PATH, so_path: str = SO_PATH):
        self.pe_path = pe_path
        self.so_path = so_path
        self.pe_sha256 = sha256_file(pe_path)
        self.so_sha256 = sha256_file(so_path)
        self.so_size = os.path.getsize(so_path)

        # Load PE sections and full mapped image
        self.pe = pefile.PE(pe_path, fast_load=True)
        self.pe.parse_data_directories(directories=[
            pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_IMPORT'],
            pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_TLS'],
        ])
        self.image_base = self.pe.OPTIONAL_HEADER.ImageBase
        self.pe_mapped = self.pe.get_memory_mapped_image()
        self.pe_sections = []
        for s in self.pe.sections:
            name = s.Name.rstrip(b'\x00').decode('ascii', errors='replace')
            va = self.image_base + s.VirtualAddress
            vsize = max(s.Misc_VirtualSize, s.SizeOfRawData)
            chars = s.Characteristics
            prot = UC_PROT_READ
            if chars & 0x80000000:  # IMAGE_SCN_MEM_WRITE
                prot |= UC_PROT_WRITE
            if chars & 0x20000000:  # IMAGE_SCN_MEM_EXECUTE
                prot |= UC_PROT_EXEC
            self.pe_sections.append((name, va, align_up(vsize, 0x1000), prot))

        self.tls_template = self.pe_mapped[
            PE_TLS_SRC_VA - self.image_base : PE_TLS_SRC_VA - self.image_base + PE_TLS_SRC_SIZE
        ]

        self.iat_slots = set()
        if hasattr(self.pe, 'DIRECTORY_ENTRY_IMPORT'):
            for entry in self.pe.DIRECTORY_ENTRY_IMPORT:
                for imp in entry.imports:
                    self.iat_slots.add(imp.address)

        # Load ELF segments, symbols, GOT relocations
        self.elf_segments = []
        self.symbols = {}
        self.got_names = {}
        self.va_to_func = {}
        self.writable_elf_segments = []
        with open(so_path, "rb") as fp:
            elf = ELFFile(fp)
            for seg in elf.iter_segments():
                if seg['p_type'] == 'PT_LOAD':
                    tup = (seg['p_vaddr'], seg['p_memsz'], seg['p_flags'], seg.data())
                    self.elf_segments.append(tup)
                    if seg['p_flags'] & 2:  # PF_W
                        self.writable_elf_segments.append(tup)
            for sec_name in ('.dynsym', '.symtab'):
                sec = elf.get_section_by_name(sec_name)
                if sec:
                    for sym in sec.iter_symbols():
                        if sym.name:
                            self.symbols[sym.name] = sym['st_value']
            rela_plt = elf.get_section_by_name('.rela.plt')
            dynsym = elf.get_section_by_name('.dynsym')
            if rela_plt and dynsym:
                for rel in rela_plt.iter_relocations():
                    sym = dynsym.get_symbol(rel['r_info_sym'])
                    self.got_names[rel['r_offset']] = sym.name

        for name, val in self.symbols.items():
            if name.startswith("sub_") and len(name) == 12:
                try:
                    self.va_to_func[int(name[4:], 16)] = val
                except ValueError:
                    pass
        # Mission GUARDIAN G05: bind g_main_cpu_ctx fixed _Static_assert offsets (0x00..0x3C)
        if "g_main_cpu_ctx" in self.symbols:
            ctx_base = self.symbols["g_main_cpu_ctx"]
            for reg_name, off in (
                ("g_eax", 0x00), ("g_ecx", 0x04), ("g_edx", 0x08), ("g_ebx", 0x0C),
                ("g_esp", 0x10), ("g_ebp", 0x14), ("g_esi", 0x18), ("g_edi", 0x1C),
                ("g_flag_k", 0x20), ("g_flag_a", 0x24), ("g_flag_b", 0x28), ("g_flag_cf", 0x2C),
                ("g_fs_base", 0x30), ("g_gs_base", 0x34), ("g_cur_func", 0x38), ("g_backedges", 0x3C),
            ):
                self.symbols[reg_name] = ctx_base + off
        self._a64_uc = None
        self._a64_state = None


def build_initial_memory_blobs(assets: DifferentialAssets, stack_args=None, heap_seed=None):
    """Build deterministic initial stack, TEB/TLS, and scratch heap contents."""
    # TEB + static PE TLS block
    teb = bytearray(0x1000)
    struct.pack_into("<I", teb, 0x00, 0xFFFFFFFF)  # ExceptionList
    struct.pack_into("<I", teb, 0x04, STACK_BASE + STACK_SIZE)  # StackBase
    struct.pack_into("<I", teb, 0x08, STACK_BASE)  # StackLimit
    struct.pack_into("<I", teb, 0x18, TEB_VA)      # Self
    struct.pack_into("<I", teb, 0x20, 0x1337)      # ProcessId
    struct.pack_into("<I", teb, 0x24, 1)           # ThreadId
    struct.pack_into("<I", teb, 0x2C, TLS_VECTOR_VA)

    tls_vec = struct.pack("<I", TLS_TEMPLATE_VA)

    # Scratch heap: deterministic non-zero pattern unless overridden
    if heap_seed is not None:
        heap_blob = bytes(heap_seed).ljust(HEAP_SIZE, b'\x00')[:HEAP_SIZE]
    else:
        # Fill first 4 KB with deterministic pattern (0x11, 0x22, ...), rest zero
        pat = bytes(((i * 37 + 13) & 0xFF) for i in range(4096))
        heap_blob = pat + b'\x00' * (HEAP_SIZE - 4096)

    # Stack frame at INIT_ESP
    if stack_args is None:
        stack_args = [HEAP_BASE + 0x10, 0x00000002, 0x00000004, 0x00000008, 0x00000010, 0x00000020]
    stack_frame = struct.pack("<I", RET_SENTINEL)
    for arg in stack_args:
        stack_frame += struct.pack("<I", arg & 0xFFFFFFFF)

    return bytes(teb), tls_vec, heap_blob, stack_frame


def _exec_iat_stub(iat_va: int, read_u32, write_u32, read_esp, write_esp, write_eax,
                   set_eip, teb_va: int, state: dict, record_write_range):
    """Deterministic cross-ISA Win32 stdcall semantics for differential --iat-stubs testing."""
    esp = read_esp()
    args = [read_u32(esp + 4 + i * 4) for i in range(4)]
    pop_bytes = 4
    ret_eax = 0
    if iat_va == 0x0106B058:  # GetLastError()
        pop_bytes = 4
        ret_eax = read_u32(teb_va + 0x34)
    elif iat_va == 0x0106B198:  # SetLastError(err)
        pop_bytes = 8
        write_u32(teb_va + 0x34, args[0])
        record_write_range(teb_va + 0x34, 4)
        ret_eax = 0
    elif iat_va in (0x0106B070, 0x0106B074):  # Enter/LeaveCriticalSection(lpCS)
        pop_bytes = 8
        ret_eax = 0
    elif iat_va == 0x0106B130:  # TlsGetValue(dwTlsIndex)
        pop_bytes = 8
        idx = args[0]
        if idx < 64:
            write_u32(teb_va + 0x34, 0)
            record_write_range(teb_va + 0x34, 4)
            ret_eax = read_u32(teb_va + 0xE10 + idx * 4)
        else:
            write_u32(teb_va + 0x34, 87)
            record_write_range(teb_va + 0x34, 4)
            ret_eax = 0
    elif iat_va == 0x0106B110:  # TlsSetValue(dwTlsIndex, lpTlsValue)
        pop_bytes = 12
        idx, val = args[0], args[1]
        if idx < 64:
            write_u32(teb_va + 0xE10 + idx * 4, val)
            record_write_range(teb_va + 0xE10 + idx * 4, 4)
            ret_eax = 1
        else:
            ret_eax = 0
    elif iat_va == 0x0106B134:  # TlsAlloc()
        pop_bytes = 4
        nxt = state.get("tls_cursor", 1)
        if nxt >= 64:
            ret_eax = 0xFFFFFFFF
        else:
            state["tls_cursor"] = nxt + 1
            ret_eax = nxt
    elif iat_va == 0x0106B1CC:  # HeapAlloc(hHeap, dwFlags, dwBytes)
        pop_bytes = 16
        sz = align_up(max(args[2], 16), 16)
        cur = state.get("heap_alloc_cursor", VALLOC_BASE + 0x200000)
        if cur + sz <= VALLOC_BASE + VALLOC_SIZE:
            state["heap_alloc_cursor"] = cur + sz
            state.setdefault("heap_sizes", {})[cur] = args[2]
            if (args[1] & 0x8) != 0:  # HEAP_ZERO_MEMORY
                for off in range(0, sz, 4):
                    write_u32(cur + off, 0)
                record_write_range(cur, sz)
            ret_eax = cur
        else:
            ret_eax = 0
    elif iat_va == 0x0106B1C8:  # HeapSize(hHeap, dwFlags, lpMem)
        pop_bytes = 16
        ret_eax = state.get("heap_sizes", {}).get(args[2], 0xFFFFFFFF)
    elif iat_va == 0x0106B20C:  # GetCurrentThreadId()
        pop_bytes = 4
        ret_eax = read_u32(teb_va + 0x24)
    elif iat_va == 0x0106B1C4:  # GetModuleHandleW(lpModuleName)
        pop_bytes = 8
        ret_eax = PE_IMAGE_BASE if args[0] == 0 else 0
    elif iat_va == 0x0106B148:  # Sleep(dwMilliseconds)
        pop_bytes = 8
        ret_eax = 0
    elif iat_va == 0x0106B14C:  # InterlockedCompareExchange(dst, exch, comp)
        pop_bytes = 16
        dst, exch, comp = args[0], args[1], args[2]
        cur = read_u32(dst)
        if cur == comp:
            write_u32(dst, exch)
            record_write_range(dst, 4)
        ret_eax = cur
    elif iat_va == 0x0106B150:  # InterlockedIncrement(dst)
        pop_bytes = 8
        dst = args[0]
        cur = (read_u32(dst) + 1) & 0xFFFFFFFF
        write_u32(dst, cur)
        record_write_range(dst, 4)
        ret_eax = cur
    elif iat_va == 0x0106B154:  # InterlockedDecrement(dst)
        pop_bytes = 8
        dst = args[0]
        cur = (read_u32(dst) - 1) & 0xFFFFFFFF
        write_u32(dst, cur)
        record_write_range(dst, 4)
        ret_eax = cur
    elif iat_va == 0x0106B268:  # VirtualAlloc(lpAddr, dwSize, flAlloc, flProt)
        pop_bytes = 20
        lp_addr, sz = args[0], args[1]
        if lp_addr != 0:
            ret_eax = lp_addr if (VALLOC_BASE <= lp_addr < VALLOC_BASE + VALLOC_SIZE) else 0
        else:
            cur = state.get("valloc_cursor", VALLOC_BASE)
            aligned = align_up(max(sz, 0x10000), 0x10000)
            if cur + aligned <= VALLOC_BASE + VALLOC_SIZE:
                state["valloc_cursor"] = cur + aligned
                ret_eax = cur
            else:
                ret_eax = 0
    else:
        return False
    write_eax(ret_eax)
    write_esp((esp + pop_bytes) & 0xFFFFFFFF)
    if set_eip is not None:
        set_eip(read_u32(esp))
    return True


def run_x86_oracle(assets: DifferentialAssets, func_va: int, init_regs: dict,
                   stack_args=None, heap_seed=None, max_insns: int = 50000,
                   pre_write_guest: dict = None, iat_stubs: bool = False):
    """Execute original x86 32-bit function in Unicorn and capture final state."""
    mu = Uc(UC_ARCH_X86, UC_MODE_32)
    teb_blob, tls_vec, heap_blob, stack_frame = build_initial_memory_blobs(assets, stack_args, heap_seed)

    # 1. Map PE image with per-section permissions (NULL page remains UNMAPPED!)
    pe_start = align_down(assets.image_base, 0x1000)
    pe_size = align_up(len(assets.pe_mapped), 0x1000)
    mu.mem_map(pe_start, pe_size, UC_PROT_READ | UC_PROT_WRITE)
    mu.mem_write(assets.image_base, assets.pe_mapped)
    # Apply TLS index = 0 and bind IAT slots to self-VA so IAT calls jump into IAT range
    mu.mem_write(PE_TLS_IDX_VA, struct.pack("<I", 0))
    for iat_va in assets.iat_slots:
        mu.mem_write(iat_va, struct.pack("<I", iat_va))
    # Enforce section protections (headers R, .text RX, .rdata R, .data/.tls RW, etc.)
    mu.mem_protect(pe_start, 0x1000, UC_PROT_READ)
    for _name, s_va, s_sz, s_prot in assets.pe_sections:
        mu.mem_protect(s_va, s_sz, s_prot)

    # 2. Map Stack (RW), Scratch Heap (RW), GDT (R)
    mu.mem_map(STACK_BASE, STACK_SIZE, UC_PROT_READ | UC_PROT_WRITE)
    mu.mem_map(HEAP_BASE, HEAP_SIZE, UC_PROT_READ | UC_PROT_WRITE)
    mu.mem_map(GDT_BASE, GDT_SIZE, UC_PROT_READ | UC_PROT_WRITE)
    if iat_stubs:
        mu.mem_map(VALLOC_BASE, VALLOC_SIZE, UC_PROT_READ | UC_PROT_WRITE)
        mu.mem_protect(IAT_START_VA, 0x1000, UC_PROT_READ | UC_PROT_EXEC)

    # Write TEB, TLS vector, TLS template, Heap, Stack
    mu.mem_write(TEB_VA, teb_blob)
    mu.mem_write(TLS_VECTOR_VA, tls_vec)
    mu.mem_write(TLS_TEMPLATE_VA, assets.tls_template)
    mu.mem_write(HEAP_BASE, heap_blob)
    mu.mem_write(INIT_ESP, stack_frame)

    if pre_write_guest:
        for va, data in pre_write_guest.items():
            mu.mem_write(va, data)

    # 3. Setup GDT so FS base = TEB_VA
    # Index 1 (0x08): flat code, Index 2 (0x10): flat data, Index 3 (0x18): FS -> TEB_VA
    gdt = (
        b'\x00' * 8 +
        make_gdt_entry(0, 0xFFFFF, 0x9A, 0xC) +
        make_gdt_entry(0, 0xFFFFF, 0x92, 0xC) +
        make_gdt_entry(TEB_VA, 0x00FFF, 0x92, 0x4)
    )
    mu.mem_write(GDT_BASE, gdt)
    mu.reg_write(UC_X86_REG_GDTR, (0, GDT_BASE, len(gdt) - 1, 0))
    mu.reg_write(UC_X86_REG_CS, 0x08)
    mu.reg_write(UC_X86_REG_DS, 0x10)
    mu.reg_write(UC_X86_REG_ES, 0x10)
    mu.reg_write(UC_X86_REG_SS, 0x10)
    mu.reg_write(UC_X86_REG_FS, 0x18)

    # 4. Initial registers
    mu.reg_write(UC_X86_REG_EAX, init_regs["eax"] & 0xFFFFFFFF)
    mu.reg_write(UC_X86_REG_EBX, init_regs["ebx"] & 0xFFFFFFFF)
    mu.reg_write(UC_X86_REG_ECX, init_regs["ecx"] & 0xFFFFFFFF)
    mu.reg_write(UC_X86_REG_EDX, init_regs["edx"] & 0xFFFFFFFF)
    mu.reg_write(UC_X86_REG_ESI, init_regs["esi"] & 0xFFFFFFFF)
    mu.reg_write(UC_X86_REG_EDI, init_regs["edi"] & 0xFFFFFFFF)
    mu.reg_write(UC_X86_REG_EBP, init_regs.get("ebp", INIT_EBP) & 0xFFFFFFFF)
    mu.reg_write(UC_X86_REG_ESP, init_regs.get("esp", INIT_ESP) & 0xFFFFFFFF)
    mu.reg_write(UC_X86_REG_EFLAGS, 0x202)

    # 5. Track writes & fail-fast traps
    written_addrs = set()
    stop_reason = {"kind": None, "detail": None}

    def on_write(uc, access, addr, size, value, user_data):
        for off in range(size):
            written_addrs.add(addr + off)

    def on_fault(uc, access, addr, size, value, user_data):
        if addr == RET_SENTINEL:
            stop_reason["kind"] = "RETURNED"
            uc.emu_stop()
            return False
        if IAT_START_VA <= addr < IAT_END_VA:
            stop_reason["kind"] = "IAT_CALL"
            stop_reason["detail"] = f"x86 called Win32 IAT slot 0x{addr:08X}"
        else:
            stop_reason["kind"] = "MEM_FAULT"
            stop_reason["detail"] = f"x86 mem fault access={access} addr=0x{addr:08X} size={size} eip=0x{uc.reg_read(UC_X86_REG_EIP):08X}"
        uc.emu_stop()
        return False

    def on_intr(uc, intno, user_data):
        stop_reason["kind"] = "INTERRUPT"
        stop_reason["detail"] = f"x86 interrupt {intno} at EIP=0x{uc.reg_read(UC_X86_REG_EIP):08X}"
        uc.emu_stop()

    x86_iat_state = {"valloc_cursor": VALLOC_BASE}
    if iat_stubs:
        def on_x86_iat(uc, addr, size, ud):
            handled = _exec_iat_stub(
                addr,
                lambda va: struct.unpack("<I", uc.mem_read(va, 4))[0],
                lambda va, val: uc.mem_write(va, struct.pack("<I", val & 0xFFFFFFFF)),
                lambda: uc.reg_read(UC_X86_REG_ESP),
                lambda val: uc.reg_write(UC_X86_REG_ESP, val & 0xFFFFFFFF),
                lambda val: uc.reg_write(UC_X86_REG_EAX, val & 0xFFFFFFFF),
                lambda eip: uc.reg_write(UC_X86_REG_EIP, eip & 0xFFFFFFFF),
                TEB_VA,
                x86_iat_state,
                lambda va, n: written_addrs.update(range(va, va + n)),
            )
            if not handled:
                stop_reason["kind"] = "IAT_CALL"
                stop_reason["detail"] = f"x86 called unstubbed Win32 IAT slot 0x{addr:08X}"
                uc.emu_stop()
        mu.hook_add(UC_HOOK_CODE, on_x86_iat, begin=IAT_START_VA, end=IAT_END_VA)

    mu.hook_add(UC_HOOK_MEM_WRITE, on_write)
    mu.hook_add(
        UC_HOOK_MEM_READ_UNMAPPED | UC_HOOK_MEM_WRITE_UNMAPPED | UC_HOOK_MEM_FETCH_UNMAPPED |
        UC_HOOK_MEM_READ_PROT | UC_HOOK_MEM_WRITE_PROT | UC_HOOK_MEM_FETCH_PROT,
        on_fault
    )
    mu.hook_add(UC_HOOK_INTR, on_intr)

    # Map RET_SENTINEL as 1 page RX so emu_start(func_va, RET_SENTINEL) stops cleanly on EIP==RET_SENTINEL
    mu.mem_map(RET_SENTINEL, 0x1000, UC_PROT_READ | UC_PROT_EXEC)
    mu.mem_write(RET_SENTINEL, b'\x90\x90\x90\x90')

    try:
        mu.emu_start(func_va, RET_SENTINEL, timeout=2_000_000, count=max_insns)
    except Exception as e:
        if stop_reason["kind"] is None:
            stop_reason["kind"] = "EMU_EXCEPTION"
            stop_reason["detail"] = f"x86 exception: {e} at EIP=0x{mu.reg_read(UC_X86_REG_EIP):08X}"

    fin_eip = mu.reg_read(UC_X86_REG_EIP)
    if stop_reason["kind"] is None:
        if fin_eip == RET_SENTINEL:
            stop_reason["kind"] = "RETURNED"
        else:
            stop_reason["kind"] = "BUDGET_EXCEEDED"
            stop_reason["detail"] = f"x86 did not return within {max_insns} insns (EIP=0x{fin_eip:08X})"

    regs = {
        "eax": mu.reg_read(UC_X86_REG_EAX),
        "ebx": mu.reg_read(UC_X86_REG_EBX),
        "ecx": mu.reg_read(UC_X86_REG_ECX),
        "edx": mu.reg_read(UC_X86_REG_EDX),
        "esi": mu.reg_read(UC_X86_REG_ESI),
        "edi": mu.reg_read(UC_X86_REG_EDI),
        "ebp": mu.reg_read(UC_X86_REG_EBP),
        "esp": mu.reg_read(UC_X86_REG_ESP),
    }
    eflags = mu.reg_read(UC_X86_REG_EFLAGS)

    # Capture written non-dead-stack bytes, full scratch heap, TEB/TLS, and live stack
    live_stack_hi = INIT_ESP + 0x80
    live_stack = bytes(mu.mem_read(regs["esp"], max(0, live_stack_hi - regs["esp"]))) if (STACK_BASE <= regs["esp"] < live_stack_hi) else b""
    heap_final = bytes(mu.mem_read(HEAP_BASE, HEAP_SIZE))
    teb_final = bytes(mu.mem_read(TEB_VA, 0x1000))
    tls_final = bytes(mu.mem_read(TLS_TEMPLATE_VA, PE_TLS_SRC_SIZE))

    written_mem = {}
    for addr in sorted(written_addrs):
        # Skip dead stack bytes below final ESP
        if STACK_BASE <= addr < regs["esp"]:
            continue
        try:
            written_mem[addr] = mu.mem_read(addr, 1)[0]
        except Exception:
            pass

    return {
        "status": stop_reason["kind"],
        "detail": stop_reason["detail"],
        "regs": regs,
        "eflags": eflags,
        "live_stack": live_stack,
        "heap_final": heap_final,
        "teb_final": teb_final,
        "tls_final": tls_final,
        "written_mem": written_mem,
        "uc_read": lambda va, n: bytes(mu.mem_read(va, n)),
    }


def _get_or_init_arm64_engine(assets: DifferentialAssets):
    """Initialize reusable ARM64 Unicorn engine once (loads 126 MB .text only once)."""
    if assets._a64_uc is not None:
        return assets._a64_uc, assets._a64_state

    uc = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    uc.mem_map(SO_MAP_BASE, SO_MAP_SIZE, UC_PROT_ALL)
    for vaddr, memsz, _flags, data in assets.elf_segments:
        uc.mem_write(SO_MAP_BASE + vaddr, data)
        if memsz > len(data):
            uc.mem_write(SO_MAP_BASE + vaddr + len(data), b"\x00" * (memsz - len(data)))

    uc.mem_map(A64_STACK_BASE, A64_STACK_SIZE, UC_PROT_READ | UC_PROT_WRITE)
    uc.mem_map(A64_HOST_HEAP, A64_HOST_HEAP_SZ, UC_PROT_READ | UC_PROT_WRITE)
    uc.mem_write(A64_STOP_ADDR, b"\x00\x00\x00\x00")

    pe_start = align_down(assets.image_base, 0x1000)
    pe_size = align_up(len(assets.pe_mapped), 0x1000)
    uc.mem_map(GUEST_HOST_BASE + pe_start, pe_size, UC_PROT_READ | UC_PROT_WRITE)
    uc.mem_write(GUEST_HOST_BASE + assets.image_base, assets.pe_mapped)
    uc.mem_write(GUEST_HOST_BASE + PE_TLS_IDX_VA, struct.pack("<I", 0))
    for iat_va in assets.iat_slots:
        uc.mem_write(GUEST_HOST_BASE + iat_va, struct.pack("<I", iat_va))
    uc.mem_protect(GUEST_HOST_BASE + pe_start, 0x1000, UC_PROT_READ)
    for _name, s_va, s_sz, s_prot in assets.pe_sections:
        host_prot = UC_PROT_READ | (UC_PROT_WRITE if (s_prot & UC_PROT_WRITE) else 0)
        uc.mem_protect(GUEST_HOST_BASE + s_va, s_sz, host_prot)

    uc.mem_map(GUEST_HOST_BASE + STACK_BASE, STACK_SIZE, UC_PROT_READ | UC_PROT_WRITE)
    uc.mem_map(GUEST_HOST_BASE + HEAP_BASE, HEAP_SIZE, UC_PROT_READ | UC_PROT_WRITE)
    uc.mem_map(GUEST_HOST_BASE + VALLOC_BASE, VALLOC_SIZE, UC_PROT_READ | UC_PROT_WRITE)

    STUB_MEMSET   = A64_STUB_BASE + 0x0000
    STUB_MEMCPY   = A64_STUB_BASE + 0x0100
    STUB_STRLEN   = A64_STUB_BASE + 0x0200
    STUB_MALLOC   = A64_STUB_BASE + 0x0300
    STUB_FREE     = A64_STUB_BASE + 0x0400
    STUB_RET_ZERO = A64_STUB_BASE + 0x0500
    STUB_FAILFAST = A64_STUB_BASE + 0x0600
    STUB_IAT_BASE = A64_STUB_BASE + 0x1000

    for a in (STUB_MEMSET, STUB_MEMCPY, STUB_STRLEN, STUB_MALLOC, STUB_FREE, STUB_FAILFAST):
        uc.mem_write(a, b"\xc0\x03\x5f\xd6")
    for off in range(0, 0x800, 4):
        uc.mem_write(STUB_IAT_BASE + off, b"\xc0\x03\x5f\xd6")
    uc.mem_write(STUB_RET_ZERO, b"\x00\x00\x80\xd2\xc0\x03\x5f\xd6")

    state = {
        "host_heap_cursor": A64_HOST_HEAP,
        "valloc_cursor": VALLOC_BASE,
        "iat_stubs": False,
        "stop_reason": {"kind": None, "detail": None},
        "written_addrs": set(),
        "dirty_pe_addrs": set(),
        "stubs": (STUB_MEMSET, STUB_MEMCPY, STUB_STRLEN, STUB_MALLOC, STUB_FREE, STUB_RET_ZERO, STUB_FAILFAST, STUB_IAT_BASE),
    }

    def on_memset(u, addr, size, ud):
        dst = u.reg_read(UC_ARM64_REG_X0)
        val = u.reg_read(UC_ARM64_REG_X1) & 0xFF
        cnt = u.reg_read(UC_ARM64_REG_X2) & 0xFFFFFFFF
        if cnt:
            u.mem_write(dst, bytes([val]) * cnt)
            if GUEST_HOST_BASE <= dst < GUEST_HOST_BASE + 0x100000000:
                gva = dst - GUEST_HOST_BASE
                for off in range(cnt):
                    state["written_addrs"].add(gva + off)
                    if assets.image_base <= gva + off < assets.image_base + len(assets.pe_mapped):
                        state["dirty_pe_addrs"].add(gva + off)
        u.reg_write(UC_ARM64_REG_PC, u.reg_read(UC_ARM64_REG_X30))

    def on_memcpy(u, addr, size, ud):
        dst = u.reg_read(UC_ARM64_REG_X0)
        src = u.reg_read(UC_ARM64_REG_X1)
        cnt = u.reg_read(UC_ARM64_REG_X2) & 0xFFFFFFFF
        if cnt:
            u.mem_write(dst, bytes(u.mem_read(src, cnt)))
            if GUEST_HOST_BASE <= dst < GUEST_HOST_BASE + 0x100000000:
                gva = dst - GUEST_HOST_BASE
                for off in range(cnt):
                    state["written_addrs"].add(gva + off)
                    if assets.image_base <= gva + off < assets.image_base + len(assets.pe_mapped):
                        state["dirty_pe_addrs"].add(gva + off)
        u.reg_write(UC_ARM64_REG_PC, u.reg_read(UC_ARM64_REG_X30))

    def on_strlen(u, addr, size, ud):
        p = u.reg_read(UC_ARM64_REG_X0)
        n = 0
        while u.mem_read(p + n, 1)[0] != 0:
            n += 1
        u.reg_write(UC_ARM64_REG_X0, n)
        u.reg_write(UC_ARM64_REG_PC, u.reg_read(UC_ARM64_REG_X30))

    def on_malloc(u, addr, size, ud):
        sz = max((u.reg_read(UC_ARM64_REG_X0) + 15) & ~15, 16)
        p = state["host_heap_cursor"]
        state["host_heap_cursor"] += sz
        u.reg_write(UC_ARM64_REG_X0, p)
        u.reg_write(UC_ARM64_REG_PC, u.reg_read(UC_ARM64_REG_X30))

    def on_free(u, addr, size, ud):
        u.reg_write(UC_ARM64_REG_PC, u.reg_read(UC_ARM64_REG_X30))

    def on_failfast_plt(u, addr, size, ud):
        lr = u.reg_read(UC_ARM64_REG_X30)
        state["stop_reason"]["kind"] = "HOST_PLT_TRAP"
        state["stop_reason"]["detail"] = f"ARM64 invoked unstubbed host PLT symbol from LR=0x{lr:08X}"
        u.emu_stop()

    def on_guest_write(u, access, addr, size, value, ud):
        if GUEST_HOST_BASE <= addr < GUEST_HOST_BASE + 0x100000000:
            gva = addr - GUEST_HOST_BASE
            for off in range(size):
                state["written_addrs"].add(gva + off)
                if assets.image_base <= gva + off < assets.image_base + len(assets.pe_mapped):
                    state["dirty_pe_addrs"].add(gva + off)

    def on_mem_fault(u, access, addr, size, value, ud):
        pc = u.reg_read(UC_ARM64_REG_PC)
        state["stop_reason"]["kind"] = "MEM_FAULT"
        state["stop_reason"]["detail"] = f"ARM64 mem fault access={access} addr=0x{addr:016X} size={size} PC=0x{pc:08X}"
        u.emu_stop()
        return False

    uc.hook_add(UC_HOOK_CODE, on_memset, begin=STUB_MEMSET, end=STUB_MEMSET)
    uc.hook_add(UC_HOOK_CODE, on_memcpy, begin=STUB_MEMCPY, end=STUB_MEMCPY)
    uc.hook_add(UC_HOOK_CODE, on_strlen, begin=STUB_STRLEN, end=STUB_STRLEN)
    uc.hook_add(UC_HOOK_CODE, on_malloc, begin=STUB_MALLOC, end=STUB_MALLOC)
    uc.hook_add(UC_HOOK_CODE, on_free, begin=STUB_FREE, end=STUB_FREE)
    uc.hook_add(UC_HOOK_CODE, on_failfast_plt, begin=STUB_FAILFAST, end=STUB_FAILFAST)
    uc.hook_add(UC_HOOK_MEM_WRITE, on_guest_write, begin=GUEST_HOST_BASE, end=GUEST_HOST_BASE + 0xFFFFFFFF)
    uc.hook_add(
        UC_HOOK_MEM_READ_UNMAPPED | UC_HOOK_MEM_WRITE_UNMAPPED | UC_HOOK_MEM_FETCH_UNMAPPED |
        UC_HOOK_MEM_READ_PROT | UC_HOOK_MEM_WRITE_PROT | UC_HOOK_MEM_FETCH_PROT,
        on_mem_fault
    )

    if 'recomp_lookup_import' in assets.symbols:
        imp_addr = SO_MAP_BASE + assets.symbols['recomp_lookup_import']
        def on_lookup_import(u, addr, size, ud):
            va = u.reg_read(UC_ARM64_REG_W0)
            if IAT_START_VA <= va < IAT_END_VA:
                if state.get("iat_stubs"):
                    slot_idx = (va - IAT_START_VA) >> 2
                    u.reg_write(UC_ARM64_REG_X0, STUB_IAT_BASE + slot_idx * 4)
                    u.reg_write(UC_ARM64_REG_PC, u.reg_read(UC_ARM64_REG_X30))
                    return
                state["stop_reason"]["kind"] = "IAT_CALL"
                state["stop_reason"]["detail"] = f"ARM64 attempted Win32 IAT call 0x{va:08X}"
                u.emu_stop()
        uc.hook_add(UC_HOOK_CODE, on_lookup_import, begin=imp_addr, end=imp_addr)

        def on_a64_iat_stub(u, addr, size, ud):
            slot_idx = (addr - STUB_IAT_BASE) >> 2
            iat_va = IAT_START_VA + (slot_idx << 2)
            handled = _exec_iat_stub(
                iat_va,
                lambda va: struct.unpack("<I", u.mem_read(GUEST_HOST_BASE + va, 4))[0],
                lambda va, val: u.mem_write(GUEST_HOST_BASE + va, struct.pack("<I", val & 0xFFFFFFFF)),
                lambda: struct.unpack("<I", u.mem_read(assets.symbols['g_esp'], 4))[0],
                lambda val: u.mem_write(assets.symbols['g_esp'], struct.pack("<I", val & 0xFFFFFFFF)),
                lambda val: u.mem_write(assets.symbols['g_eax'], struct.pack("<I", val & 0xFFFFFFFF)),
                None,
                TEB_VA,
                state,
                lambda va, n: state["written_addrs"].update(range(va, va + n)),
            )
            if not handled:
                state["stop_reason"]["kind"] = "IAT_CALL"
                state["stop_reason"]["detail"] = f"ARM64 attempted unstubbed Win32 IAT call 0x{iat_va:08X}"
                u.emu_stop()
        uc.hook_add(UC_HOOK_CODE, on_a64_iat_stub, begin=STUB_IAT_BASE, end=STUB_IAT_BASE + 0x7FC)

    assets._a64_uc = uc
    assets._a64_state = state
    return uc, state


def run_arm64_recompiled(assets: DifferentialAssets, func_va: int, init_regs: dict,
                         stack_args=None, heap_seed=None, max_insns: int = 250000,
                         pre_write_guest: dict = None,
                         use_native_dispatcher: bool = True,
                         post_mutate_fn=None, iat_stubs: bool = False):
    """Execute recompiled AArch64 function sub_<VA> from libTESV.so in Unicorn."""
    sym_name = f"sub_{func_va:08X}"
    if sym_name not in assets.symbols:
        return {"status": "MISSING_SYMBOL", "detail": f"{sym_name} not found in libTESV.so"}

    uc, state = _get_or_init_arm64_engine(assets)
    state["iat_stubs"] = bool(iat_stubs)
    state["valloc_cursor"] = VALLOC_BASE
    if iat_stubs:
        uc.mem_write(GUEST_HOST_BASE + VALLOC_BASE, b"\x00" * 0x10000)
    teb_blob, tls_vec, heap_blob, stack_frame = build_initial_memory_blobs(assets, stack_args, heap_seed)

    # Restore any dirty PE bytes from previous run
    if state["dirty_pe_addrs"]:
        for gva in state["dirty_pe_addrs"]:
            off = gva - assets.image_base
            uc.mem_write(GUEST_HOST_BASE + gva, assets.pe_mapped[off:off+1])
        uc.mem_write(GUEST_HOST_BASE + PE_TLS_IDX_VA, struct.pack("<I", 0))
        state["dirty_pe_addrs"].clear()

    # Reset writable ELF segments (.data / .bss / .got) cleanly
    for vaddr, memsz, _flags, data in assets.writable_elf_segments:
        uc.mem_write(SO_MAP_BASE + vaddr, data)
        if memsz > len(data):
            uc.mem_write(SO_MAP_BASE + vaddr + len(data), b"\x00" * (memsz - len(data)))

    # Re-apply GOT stubs
    STUB_MEMSET, STUB_MEMCPY, STUB_STRLEN, STUB_MALLOC, STUB_FREE, STUB_RET_ZERO, STUB_FAILFAST, _STUB_IAT_BASE = state["stubs"]
    benign_zero = {'fprintf', 'printf', 'snprintf', 'pthread_mutex_lock', 'pthread_mutex_unlock'}
    for got_off, sym_name_plt in assets.got_names.items():
        if sym_name_plt == 'memset':
            tgt = STUB_MEMSET
        elif sym_name_plt in ('memcpy', 'memmove'):
            tgt = STUB_MEMCPY
        elif sym_name_plt == 'strlen':
            tgt = STUB_STRLEN
        elif sym_name_plt == 'malloc':
            tgt = STUB_MALLOC
        elif sym_name_plt == 'free':
            tgt = STUB_FREE
        elif sym_name_plt in benign_zero:
            tgt = STUB_RET_ZERO
        else:
            tgt = STUB_FAILFAST
        uc.mem_write(SO_MAP_BASE + got_off, struct.pack("<Q", tgt))

    state["host_heap_cursor"] = A64_HOST_HEAP
    state["stop_reason"] = {"kind": None, "detail": None}
    state["written_addrs"] = set()
    stop_reason = state["stop_reason"]
    written_addrs = state["written_addrs"]

    a64_sp = A64_STACK_BASE + A64_STACK_SIZE - 0x1000

    # Reset guest stack frame, TEB, TLS, Heap
    uc.mem_write(GUEST_HOST_BASE + INIT_ESP - 0x1000, b"\x00" * 0x1100)
    uc.mem_write(GUEST_HOST_BASE + TEB_VA, teb_blob)
    uc.mem_write(GUEST_HOST_BASE + TLS_VECTOR_VA, tls_vec)
    uc.mem_write(GUEST_HOST_BASE + TLS_TEMPLATE_VA, assets.tls_template)
    uc.mem_write(GUEST_HOST_BASE + HEAP_BASE, heap_blob)
    uc.mem_write(GUEST_HOST_BASE + INIT_ESP, stack_frame)

    if pre_write_guest:
        for va, data in pre_write_guest.items():
            uc.mem_write(GUEST_HOST_BASE + va, data)
            if assets.image_base <= va < assets.image_base + len(assets.pe_mapped):
                for off in range(len(data)):
                    state["dirty_pe_addrs"].add(va + off)

    # 4. Write guest register globals in libTESV.so
    uc.mem_write(assets.symbols['g_mem_base'], struct.pack("<Q", GUEST_HOST_BASE))
    uc.mem_write(assets.symbols['g_fs_base'], struct.pack("<I", TEB_VA))
    uc.mem_write(assets.symbols['g_eax'], struct.pack("<I", init_regs["eax"] & 0xFFFFFFFF))
    uc.mem_write(assets.symbols['g_ebx'], struct.pack("<I", init_regs["ebx"] & 0xFFFFFFFF))
    uc.mem_write(assets.symbols['g_ecx'], struct.pack("<I", init_regs["ecx"] & 0xFFFFFFFF))
    uc.mem_write(assets.symbols['g_edx'], struct.pack("<I", init_regs["edx"] & 0xFFFFFFFF))
    uc.mem_write(assets.symbols['g_esi'], struct.pack("<I", init_regs["esi"] & 0xFFFFFFFF))
    uc.mem_write(assets.symbols['g_edi'], struct.pack("<I", init_regs["edi"] & 0xFFFFFFFF))
    uc.mem_write(assets.symbols['g_ebp'], struct.pack("<I", init_regs.get("ebp", INIT_EBP) & 0xFFFFFFFF))
    uc.mem_write(assets.symbols['g_esp'], struct.pack("<I", init_regs.get("esp", INIT_ESP) & 0xFFFFFFFF))
    uc.mem_write(assets.symbols['g_cur_func'], struct.pack("<I", func_va))
    for flg_sym in ('g_flag_k', 'g_flag_a', 'g_flag_b', 'g_flag_cf'):
        if flg_sym in assets.symbols:
            uc.mem_write(assets.symbols[flg_sym], struct.pack("<I", 0))

    # Initialize native dispatcher if present
    if use_native_dispatcher and 'skyrecom_dispatcher_init' in assets.symbols:
        uc.reg_write(UC_ARM64_REG_SP, a64_sp)
        uc.reg_write(UC_ARM64_REG_X30, A64_STOP_ADDR)
        try:
            uc.emu_start(SO_MAP_BASE + assets.symbols['skyrecom_dispatcher_init'], A64_STOP_ADDR, timeout=1_000_000, count=50000)
        except Exception as e:
            return {"status": "INFRA_ERROR", "detail": f"skyrecom_dispatcher_init failed: {e}"}

    # Execute target AArch64 function
    uc.reg_write(UC_ARM64_REG_SP, a64_sp)
    uc.reg_write(UC_ARM64_REG_X30, A64_STOP_ADDR)
    target_pc = SO_MAP_BASE + assets.symbols[sym_name]

    try:
        uc.emu_start(target_pc, A64_STOP_ADDR, timeout=2_000_000, count=max_insns)
    except Exception as e:
        if stop_reason["kind"] is None:
            stop_reason["kind"] = "EMU_EXCEPTION"
            stop_reason["detail"] = f"ARM64 exception: {e} at PC=0x{uc.reg_read(UC_ARM64_REG_PC):08X}"

    fin_pc = uc.reg_read(UC_ARM64_REG_PC)
    if stop_reason["kind"] is None:
        if fin_pc == A64_STOP_ADDR:
            stop_reason["kind"] = "RETURNED"
        else:
            stop_reason["kind"] = "BUDGET_EXCEEDED"
            stop_reason["detail"] = f"ARM64 did not return within {max_insns} insns (PC=0x{fin_pc:08X})"

    # Optional mutation hook for negative/mutation testing ONLY
    if post_mutate_fn is not None and stop_reason["kind"] == "RETURNED":
        post_mutate_fn(uc, assets)

    regs = {
        r: struct.unpack("<I", uc.mem_read(assets.symbols[f"g_{r}"], 4))[0]
        for r in ("eax", "ebx", "ecx", "edx", "esi", "edi", "ebp", "esp")
    }

    flag_k = struct.unpack("<I", uc.mem_read(assets.symbols['g_flag_k'], 4))[0] if 'g_flag_k' in assets.symbols else 0
    flag_a = struct.unpack("<I", uc.mem_read(assets.symbols['g_flag_a'], 4))[0] if 'g_flag_a' in assets.symbols else 0
    flag_b = struct.unpack("<I", uc.mem_read(assets.symbols['g_flag_b'], 4))[0] if 'g_flag_b' in assets.symbols else 0
    flag_cf = struct.unpack("<I", uc.mem_read(assets.symbols['g_flag_cf'], 4))[0] if 'g_flag_cf' in assets.symbols else 0
    eflags, eflags_mask = decode_recomp_eflags(flag_k, flag_a, flag_b, flag_cf)

    live_stack_hi = INIT_ESP + 0x80
    live_stack = bytes(uc.mem_read(GUEST_HOST_BASE + regs["esp"], max(0, live_stack_hi - regs["esp"]))) if (STACK_BASE <= regs["esp"] < live_stack_hi) else b""
    heap_final = bytes(uc.mem_read(GUEST_HOST_BASE + HEAP_BASE, HEAP_SIZE))
    teb_final = bytes(uc.mem_read(GUEST_HOST_BASE + TEB_VA, 0x1000))
    tls_final = bytes(uc.mem_read(GUEST_HOST_BASE + TLS_TEMPLATE_VA, PE_TLS_SRC_SIZE))

    written_mem = {}
    for gva in sorted(written_addrs):
        if STACK_BASE <= gva < regs["esp"]:
            continue
        try:
            written_mem[gva] = uc.mem_read(GUEST_HOST_BASE + gva, 1)[0]
        except Exception:
            pass

    return {
        "status": stop_reason["kind"],
        "detail": stop_reason["detail"],
        "regs": regs,
        "eflags": eflags,
        "eflags_mask": eflags_mask,
        "flag_tuple": (flag_k, flag_a, flag_b, flag_cf),
        "live_stack": live_stack,
        "heap_final": heap_final,
        "teb_final": teb_final,
        "tls_final": tls_final,
        "written_mem": written_mem,
        "uc_read": lambda va, n: bytes(uc.mem_read(GUEST_HOST_BASE + va, n)),
    }


def _is_legitimate_retaddr_representation(assets: DifferentialAssets, x86_val: int, arm64_val: int) -> bool:
    """
    True ONLY when arm64_val is the AOT dummy return sentinel RECOMP_RETADDR (0xDEAD0000)
    and x86_val is a concrete .text return address immediately following a 5-byte
    `call rel32` (0xE8) instruction in TESV.exe (e.g. MSVC __SEH_epilog4 `pop ecx; ...; push ecx; ret`).
    """
    if arm64_val != RET_SENTINEL:
        return False
    if not (0x00401005 <= x86_val < 0x0106A31A):
        return False
    off = (x86_val - 5) - assets.image_base
    if 0 <= off < len(assets.pe_mapped):
        return assets.pe_mapped[off] == 0xE8
    return False


def compare_states(x86_res: dict, a64_res: dict, assets: DifferentialAssets = None):
    """
    Compare x86 oracle state against ARM64 recompiled state.
    Returns (classification, first_divergence_description, details_dict).
    Official classifications: PASS | MISMATCH | INCONCLUSIVE | INFRASTRUCTURE_ERROR
    """
    if a64_res["status"] == "MISSING_SYMBOL":
        return "INCONCLUSIVE", a64_res["detail"], {}
    if a64_res["status"] == "INFRA_ERROR":
        return "INFRASTRUCTURE_ERROR", a64_res["detail"], {}

    x_st = x86_res["status"]
    a_st = a64_res["status"]

    if x_st != "RETURNED" and a_st != "RETURNED":
        return "INCONCLUSIVE", f"Neither side returned cleanly (x86={x_st}: {x86_res['detail']}; arm64={a_st}: {a64_res['detail']})", {}

    if x_st != "RETURNED" and a_st == "RETURNED":
        # x86 faulted/hit IAT/budget while ARM64 returned!
        if x_st in ("IAT_CALL", "BUDGET_EXCEEDED"):
            return "INCONCLUSIVE", f"x86 did not complete ({x_st}: {x86_res['detail']}); ARM64 returned EAX=0x{a64_res['regs']['eax']:08X}", {}
        return "MISMATCH", f"Control-flow divergence: x86 stopped with {x_st} ({x86_res['detail']}) while ARM64 returned cleanly (EAX=0x{a64_res['regs']['eax']:08X})", {}

    if x_st == "RETURNED" and a_st != "RETURNED":
        if a_st == "IAT_CALL":
            return "MISMATCH", f"ARM64 made unexpected IAT call ({a64_res['detail']}) while x86 returned cleanly", {}
        if a_st == "HOST_PLT_TRAP":
            return "INFRASTRUCTURE_ERROR", a64_res["detail"], {}
        return "MISMATCH", f"Control-flow divergence: x86 returned cleanly (EAX=0x{x86_res['regs']['eax']:08X}) while ARM64 failed with {a_st} ({a64_res['detail']})", {}

    # Both returned cleanly — compare all state dimensions in priority order:
    divergences = []

    # 1. Calling convention / stack pointer (ESP)
    if x86_res["regs"]["esp"] != a64_res["regs"]["esp"]:
        divergences.append(
            f"CALLING_CONVENTION/ESP mismatch: x86=0x{x86_res['regs']['esp']:08X} vs arm64=0x{a64_res['regs']['esp']:08X} "
            f"(delta={a64_res['regs']['esp'] - x86_res['regs']['esp']:+d} bytes)"
        )

    # 2. Return value (EAX)
    if x86_res["regs"]["eax"] != a64_res["regs"]["eax"]:
        divergences.append(
            f"RETURN/EAX mismatch: x86=0x{x86_res['regs']['eax']:08X} vs arm64=0x{a64_res['regs']['eax']:08X}"
        )

    # 3. Other GPRs
    for r in ("ebx", "ecx", "edx", "esi", "edi", "ebp"):
        if x86_res["regs"][r] != a64_res["regs"][r]:
            if (r == "ecx" and assets is not None and
                    _is_legitimate_retaddr_representation(assets, x86_res["regs"][r], a64_res["regs"][r])):
                continue
            divergences.append(
                f"REG/{r.upper()} mismatch: x86=0x{x86_res['regs'][r]:08X} vs arm64=0x{a64_res['regs'][r]:08X}"
            )

    # 4. Defined x86 EFLAGS
    fmask = a64_res["eflags_mask"]
    if fmask != 0:
        x_f = x86_res["eflags"] & fmask
        a_f = a64_res["eflags"] & fmask
        if x_f != a_f:
            diff_bits = x_f ^ a_f
            bit_names = [n for b, n in [(FLAG_CF, "CF"), (FLAG_PF, "PF"), (FLAG_ZF, "ZF"), (FLAG_SF, "SF"), (FLAG_OF, "OF")] if diff_bits & b]
            divergences.append(
                f"EFLAGS mismatch ({','.join(bit_names)}): x86=0x{x_f:04X} vs arm64=0x{a_f:04X} (mask=0x{fmask:04X}, tuple={a64_res['flag_tuple']})"
            )

    # 5. Live guest stack contents
    if x86_res["live_stack"] != a64_res["live_stack"]:
        min_l = min(len(x86_res["live_stack"]), len(a64_res["live_stack"]))
        first_off = next((i for i in range(min_l) if x86_res["live_stack"][i] != a64_res["live_stack"][i]), min_l)
        xb = x86_res["live_stack"][first_off] if first_off < len(x86_res["live_stack"]) else None
        ab = a64_res["live_stack"][first_off] if first_off < len(a64_res["live_stack"]) else None
        divergences.append(
            f"STACK_CORRUPTION at [ESP+0x{first_off:X}] (VA 0x{x86_res['regs']['esp'] + first_off:08X}): x86={xb} vs arm64={ab}"
        )

    # 6. Full scratch heap, TEB, static TLS, and written guest memory union comparison
    for label, base_va, x_blob, a_blob in (
        ("HEAP", HEAP_BASE, x86_res["heap_final"], a64_res["heap_final"]),
        ("TEB", TEB_VA, x86_res["teb_final"], a64_res["teb_final"]),
        ("STATIC_TLS", TLS_TEMPLATE_VA, x86_res["tls_final"], a64_res["tls_final"]),
    ):
        if x_blob != a_blob:
            first_off = next(i for i in range(len(x_blob)) if x_blob[i] != a_blob[i])
            divergences.append(
                f"MEMORY_CORRUPTION ({label}) at VA 0x{base_va + first_off:08X}: "
                f"x86=0x{x_blob[first_off]:02X} vs arm64=0x{a_blob[first_off]:02X}"
            )
            break

    all_written = sorted(set(x86_res["written_mem"].keys()) | set(a64_res["written_mem"].keys()))
    for va in all_written:
        try:
            xv = x86_res["uc_read"](va, 1)[0]
            av = a64_res["uc_read"](va, 1)[0]
            if xv != av:
                divergences.append(
                    f"MEMORY_CORRUPTION at VA 0x{va:08X}: x86=0x{xv:02X} vs arm64=0x{av:02X}"
                )
                break
        except Exception as e:
            divergences.append(f"MEMORY_READ_ERROR at VA 0x{va:08X}: {e}")
            break

    if divergences:
        return "MISMATCH", divergences[0], {
            "all_divergences": divergences,
            "x86_regs": {k: f"0x{v:08X}" for k, v in x86_res["regs"].items()},
            "arm64_regs": {k: f"0x{v:08X}" for k, v in a64_res["regs"].items()},
            "x86_eflags": f"0x{x86_res['eflags']:04X}",
            "arm64_eflags": f"0x{a64_res['eflags']:04X}",
        }

    return "PASS", "Strict equivalence across all 8 GPRs, defined EFLAGS, live stack, and modified guest memory", {
        "x86_regs": {k: f"0x{v:08X}" for k, v in x86_res["regs"].items()},
        "arm64_regs": {k: f"0x{v:08X}" for k, v in a64_res["regs"].items()},
        "eflags_mask": f"0x{fmask:04X}",
        "written_bytes_verified": len(all_written),
    }


def run_differential_case(assets: DifferentialAssets, func_va: int, init_regs: dict,
                          stack_args=None, heap_seed=None, pre_write_guest=None,
                          use_native_dispatcher: bool = True, post_mutate_fn=None,
                          iat_stubs: bool = False, max_insns_x86: int = 50000, max_insns_a64: int = 250000):
    x86_res = run_x86_oracle(assets, func_va, init_regs, stack_args=stack_args,
                             heap_seed=heap_seed, max_insns=max_insns_x86,
                             pre_write_guest=pre_write_guest,
                             iat_stubs=iat_stubs)
    a64_res = run_arm64_recompiled(assets, func_va, init_regs, stack_args=stack_args,
                                   heap_seed=heap_seed, max_insns=max_insns_a64,
                                   pre_write_guest=pre_write_guest,
                                   use_native_dispatcher=use_native_dispatcher,
                                   post_mutate_fn=post_mutate_fn,
                                   iat_stubs=iat_stubs)
    status, reason, details = compare_states(x86_res, a64_res, assets=assets)
    return {
        "va": f"0x{func_va:08X}",
        "symbol": f"sub_{func_va:08X}",
        "status": status,
        "reason": reason,
        "details": details,
    }


def run_mutation_self_tests(assets: DifferentialAssets):
    """
    Execute 6 mandatory negative/mutation tests against a known-good PASSing function
    to prove the differential comparator detects every class of semantic defect.
    """
    # Use a simple verified function that writes flags/regs cleanly; first verify baseline PASS
    # 0x00401000 or first PASSing function from small candidates
    candidates = [0x00401000, 0x00401010, 0x00401120, 0x00401130, 0x00401140, 0x00401290, 0x00402800]
    base_regs = {"eax": 0x11223344, "ebx": 0x55667788, "ecx": HEAP_BASE + 0x40, "edx": 0x00000010, "esi": HEAP_BASE + 0x80, "edi": HEAP_BASE + 0xC0}
    anchor_va = None
    for va in candidates:
        r = run_differential_case(assets, va, base_regs)
        if r["status"] == "PASS":
            anchor_va = va
            break

    if anchor_va is None:
        return {"all_detected": False, "error": "No baseline PASS anchor function found", "cases": []}

    def mut_wrong_register(uc, a):
        v = struct.unpack("<I", uc.mem_read(a.symbols['g_ebx'], 4))[0]
        uc.mem_write(a.symbols['g_ebx'], struct.pack("<I", (v ^ 0x1) & 0xFFFFFFFF))

    def mut_wrong_flags(uc, a):
        # Force FK_CMP with a=1, b=1 (ZF=1, CF=0) vs a=1, b=2 (ZF=0, CF=1) guaranteed opposite to x86
        uc.mem_write(a.symbols['g_flag_k'], struct.pack("<I", FK_EFLAGS))
        # Flip ZF and CF relative to whatever was there
        cur_a = struct.unpack("<I", uc.mem_read(a.symbols['g_flag_a'], 4))[0]
        uc.mem_write(a.symbols['g_flag_a'], struct.pack("<I", (cur_a ^ (FLAG_ZF | FLAG_CF)) & 0xFFFFFFFF))

    def mut_stack_corruption(uc, a):
        esp = struct.unpack("<I", uc.mem_read(a.symbols['g_esp'], 4))[0]
        cur = uc.mem_read(GUEST_HOST_BASE + esp + 4, 1)[0]
        uc.mem_write(GUEST_HOST_BASE + esp + 4, bytes([cur ^ 0xFF]))

    def mut_memory_corruption(uc, a):
        cur = uc.mem_read(GUEST_HOST_BASE + HEAP_BASE + 0x10, 1)[0]
        uc.mem_write(GUEST_HOST_BASE + HEAP_BASE + 0x10, bytes([cur ^ 0x5A]))

    def mut_wrong_return(uc, a):
        v = struct.unpack("<I", uc.mem_read(a.symbols['g_eax'], 4))[0]
        uc.mem_write(a.symbols['g_eax'], struct.pack("<I", (v + 1) & 0xFFFFFFFF))

    def mut_calling_conv_esp(uc, a):
        esp = struct.unpack("<I", uc.mem_read(a.symbols['g_esp'], 4))[0]
        uc.mem_write(a.symbols['g_esp'], struct.pack("<I", (esp + 4) & 0xFFFFFFFF))

    mutations = [
        ("MUT_1_WRONG_REGISTER", mut_wrong_register, "REG/EBX"),
        ("MUT_2_WRONG_FLAGS", mut_wrong_flags, "EFLAGS"),
        ("MUT_3_STACK_CORRUPTION", mut_stack_corruption, "STACK_CORRUPTION"),
        ("MUT_4_MEMORY_CORRUPTION", mut_memory_corruption, "MEMORY_CORRUPTION"),
        ("MUT_5_WRONG_RETURN", mut_wrong_return, "RETURN/EAX"),
        ("MUT_6_CALLING_CONVENTION", mut_calling_conv_esp, "CALLING_CONVENTION/ESP"),
    ]

    cases = []
    all_ok = True
    for name, fn, expected_tag in mutations:
        res = run_differential_case(assets, anchor_va, base_regs, post_mutate_fn=fn)
        detected = (res["status"] == "MISMATCH" and expected_tag in res["reason"])
        if not detected:
            all_ok = False
        cases.append({
            "mutation": name,
            "anchor_va": f"0x{anchor_va:08X}",
            "detected": detected,
            "status": res["status"],
            "reason": res["reason"],
        })
    return {"all_detected": all_ok, "anchor_va": f"0x{anchor_va:08X}", "cases": cases}


DEFAULT_64_ROOTS = [
    0x00401000, 0x00401010, 0x00401120, 0x00401130, 0x00401140, 0x00401290, 0x004012A0,
    0x00402270, 0x004027B0, 0x00402800, 0x00402850, 0x00402870, 0x004028A0, 0x004028C0,
    0x00402920, 0x00402940, 0x00402A00, 0x00402A20, 0x00402A40, 0x00402A60, 0x00402AB0,
    0x00402AF0, 0x00402B10, 0x00402B30, 0x00402B50, 0x00402B70, 0x00402B90, 0x00402BB0,
    0x00402BD0, 0x00402BF0, 0x00402C10, 0x00402C30, 0x00402C50, 0x00402C70, 0x00402C90,
    0x00402CB0, 0x00402CD0, 0x00402CF0, 0x00402D10, 0x00402D30, 0x00402D50, 0x00402D70,
    0x00402D90, 0x00402DB0, 0x00402DD0, 0x00402DF0, 0x00402E10, 0x00402E30, 0x00402E50,
    0x00402E70, 0x00402E90, 0x00402EB0, 0x00402ED0, 0x00402EF0, 0x00402F10, 0x00402F30,
    0x00402F50, 0x00402F70, 0x00402F90, 0x00402FB0, 0x00402FD0, 0x00402FF0, 0x00403010, 0x00403030,
]


def main():
    parser = argparse.ArgumentParser(description="SKYRECOM LE True x86 vs ARM64 Differential Harness")
    parser.add_argument("--self-test", action="store_true", help="Run 6 mutation/negative detection self-tests")
    parser.add_argument("--campaign", action="store_true", help="Run 64-root x 2-scenario differential campaign")
    parser.add_argument("--vas", nargs="*", help="Specific hex VAs to test (e.g. 0x00F5E7A3)")
    parser.add_argument("--iat-stubs", action="store_true", help="Enable deterministic Win32 IAT micro-stubs (diagnostic mode)")
    parser.add_argument("--out", default=OUT_JSON, help="Output JSON report path")
    args = parser.parse_args()

    t0 = time.time()
    assets = DifferentialAssets()
    print("=" * 80)
    print("  SKYRECOM LE — TRUE x86 vs ARM64 DIFFERENTIAL VALIDATION HARNESS (M05-C02)")
    print("=" * 80)
    print(f"  PE SHA-256:     {assets.pe_sha256}")
    print(f"  libTESV SHA256: {assets.so_sha256} ({assets.so_size:,} bytes)")
    print(f"  Unicorn:        {unicorn.__version__} | Python {platform.python_version()} | {platform.platform()}")

    report = {
        "timestamp": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
        "environment": {
            "python": platform.python_version(),
            "platform": platform.platform(),
            "unicorn": unicorn.__version__,
        },
        "artifacts": {
            "pe_path": assets.pe_path,
            "pe_sha256": assets.pe_sha256,
            "so_path": assets.so_path,
            "so_sha256": assets.so_sha256,
            "so_size_bytes": assets.so_size,
        },
        "mutation_self_tests": None,
        "counts": {
            "PASS": 0,
            "MISMATCH": 0,
            "INCONCLUSIVE": 0,
            "INFRASTRUCTURE_ERROR": 0,
            "NOT_TESTED": 0,
        },
        "results": [],
    }

    if args.self_test or (not args.campaign and not args.vas):
        print("\n--- Running 6 Mandatory Negative / Mutation Detection Tests ---")
        mut_res = run_mutation_self_tests(assets)
        report["mutation_self_tests"] = mut_res
        for c in mut_res["cases"]:
            tag = "PASS (DETECTED)" if c["detected"] else "FAIL (MISSED)"
            print(f"  [{tag}] {c['mutation']}: {c['reason']}")
        if not mut_res["all_detected"]:
            print("[FATAL] Mutation self-test failed! Differential comparator is not trustworthy.")
            sys.exit(2)

    scenarios = [
        {"name": "Normal", "eax": 0x00000001, "ecx": HEAP_BASE, "edx": 0x00000010, "ebx": 0x00000020, "esi": HEAP_BASE + 0x10, "edi": HEAP_BASE + 0x20},
        {"name": "Boundary", "eax": 0x7FFFFFFF, "ecx": HEAP_BASE, "edx": 0x00000000, "ebx": 0xFFFFFFFF, "esi": HEAP_BASE + 0x10, "edi": HEAP_BASE + 0x20},
    ]

    vas_to_run = []
    if args.vas:
        vas_to_run.extend(int(v, 16) for v in args.vas)
    if args.campaign:
        vas_to_run.extend(DEFAULT_64_ROOTS)

    if vas_to_run:
        print(f"\n--- Running True Differential Suite ({len(vas_to_run)} VAs x {len(scenarios)} scenarios) ---")
        for va in vas_to_run:
            for sc in scenarios:
                res = run_differential_case(assets, va, sc, iat_stubs=args.iat_stubs)
                res["scenario"] = sc["name"]
                report["results"].append(res)
                report["counts"][res["status"]] += 1
                if res["status"] in ("MISMATCH", "INFRASTRUCTURE_ERROR") or len(vas_to_run) <= 10:
                    print(f"  [{res['status']:20s}] {res['symbol']} ({sc['name']}): {res['reason']}")

        print("\n--- Official Differential Summary ---")
        for k in ("PASS", "MISMATCH", "INCONCLUSIVE", "INFRASTRUCTURE_ERROR", "NOT_TESTED"):
            print(f"  {k:22s}: {report['counts'][k]}")

    os.makedirs(os.path.dirname(args.out), exist_ok=True)
    with open(args.out, "w", encoding="utf-8") as f:
        json.dump(report, f, indent=2)
    print(f"\nSaved differential report ({time.time() - t0:.2f}s) -> {args.out}")


if __name__ == "__main__":
    main()
