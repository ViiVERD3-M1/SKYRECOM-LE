#!/usr/bin/env python3
"""
SKYRECOM LE — Mission 06 Controlled ARM64 Lab Runner (Unicorn ARM64 on libTESV.so)

Uses ONLY the official C runtime inside libTESV.so:
  - skyrecom_memory_init()
  - skyrecom_vfs_init()
  - skyrecom_pe_load_image()
  - skyrecom_tls_system_init() + skyrecom_create_thread_teb()
  - skyrecom_dispatcher_init()
  - skyrecom_win32_imports_init()
  - skyrecom_win32_set_paths()
  - skyrecom_winmain_set_gate_mode()

Only Android Bionic libc/POSIX dynamic imports (.dynsym SHN_UNDEF) are shimmed
at the GOT boundary; ZERO Python hooks replace Win32 APIs or AOT dispatch.
"""

import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
from collections import deque
import argparse
import hashlib
import json
import math
import os
import re
import struct
import sys
import time
from pathlib import Path
import unicorn
from unicorn.arm64_const import (
    UC_ARM64_REG_PC, UC_ARM64_REG_SP, UC_ARM64_REG_X30,
    UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2, UC_ARM64_REG_X3,
    UC_ARM64_REG_X4, UC_ARM64_REG_X5, UC_ARM64_REG_X6, UC_ARM64_REG_X7,
    UC_ARM64_REG_X8, UC_ARM64_REG_W0, UC_ARM64_REG_W1, UC_ARM64_REG_W2,
    UC_ARM64_REG_W10, UC_ARM64_REG_D0, UC_ARM64_REG_D1,
)
from elftools.elf.elffile import ELFFile

SO_PATH = _os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'link', 'libTESV.so')
PE_PATH = _os.path.join(_SKYRECOM_WS, 'The Elder Scrolls V Skyrim - Legendary Edition', 'TESV.exe.unpacked.exe')
GAME_DIR = _os.path.join(_SKYRECOM_WS, 'The Elder Scrolls V Skyrim - Legendary Edition')

GATE_LOCKED_HALT = 0
GATE_LOCKED_RETURN = 1
GATE_ALLOW_EXEC = 2


def sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while chunk := f.read(1 << 20):
            h.update(chunk)
    return h.hexdigest()


class Arm64LabRunner:
    def __init__(self, so_path=SO_PATH, pe_path=PE_PATH, game_dir=GAME_DIR, verbose_libc=False):
        self.so_path = so_path
        self.pe_path = pe_path
        self.game_dir = game_dir
        self.verbose_libc = verbose_libc
        self.user_root = Path(__file__).resolve().parents[1] / "lab_userdata" / "arm64" / "SKYRECOM"

        self.symbols = {}
        self.got_names = {}
        self.uc = unicorn.Uc(unicorn.UC_ARCH_ARM64, unicorn.UC_MODE_ARM)

        # Layout
        self.SO_MAP_BASE = 0x00000000
        self.SO_MAP_SIZE = 0x0A000000  # 160 MB
        self.STUB_BASE = 0x7300000000
        self.STUB_SIZE = 0x0000100000  # 1 MB dedicated to libc/stop stubs & scratch
        self.STOP_ADDR = self.STUB_BASE + 0x0000
        self.RET_ZERO_STUB = self.STUB_BASE + 0x0800
        self.STUB_PAGE = self.STUB_BASE + 0x1000
        self.GUEST_BASE = 0x100000000  # 4 GiB space
        self.A64_STACK_BASE = 0x7000000000
        self.A64_STACK_SIZE = 0x0000800000  # 8 MB
        self.A64_SP = self.A64_STACK_BASE + self.A64_STACK_SIZE - 0x1000
        self.HOST_HEAP_BASE = 0x7100000000
        self.HOST_HEAP_SIZE = 0x08000000  # 128 MB
        self.host_heap_ptr = self.HOST_HEAP_BASE
        self.host_heap_blocks = {}

        # Track mapped guest 4 KiB pages inside [0x100000000, 0x200000000)
        self.mapped_guest_pages = set()

        # Host file table for libc fopen/fread/fseek/stat
        self.files = {}
        self.file_events = deque(maxlen=80)
        self.next_file_handle = 0x7200000010
        self.fd_to_handle = {}
        self.next_fd = 100
        self.errno_addr = self.STUB_BASE + 0x8000
        self.stderr_addr = self.STUB_BASE + 0x8010
        self.stdout_addr = self.STUB_BASE + 0x8020
        self.strerror_buf = self.STUB_BASE + 0x8100

        self.stub_addrs = {}
        self.milestones = []
        self.iat_calls = []
        self.iat_call_counts = {}
        self.fatal_error = None
        self.reached_winmain = False
        self.winmain_blocked = False
        self.exited = False
        self.exit_code = None
        self.insn_limit_hit = False
        self.thread_create_requests = []
        self.unmapped_fault = None

    def read_cstr(self, addr: int, max_len: int = 4096) -> str:
        if addr == 0:
            return ""
        out = bytearray()
        for i in range(max_len):
            try:
                b = self.uc.mem_read(addr + i, 1)[0]
            except Exception:
                break
            if b == 0:
                break
            out.append(b)
        return out.decode("utf-8", errors="replace")

    def write_cstr(self, addr: int, text: str) -> int:
        data = text.encode("utf-8") + b"\x00"
        self.uc.mem_write(addr, data)
        return addr

    def alloc_host(self, size: int) -> int:
        sz = max(16, (size + 15) & ~15)
        ptr = self.host_heap_ptr
        self.host_heap_ptr += sz
        self.host_heap_blocks[ptr] = size
        return ptr

    def load_elf_and_setup(self):
        self.uc.mem_map(self.SO_MAP_BASE, self.SO_MAP_SIZE, unicorn.UC_PROT_ALL)
        with open(self.so_path, "rb") as fp:
            elf = ELFFile(fp)
            for seg in elf.iter_segments():
                if seg["p_type"] == "PT_LOAD":
                    self.uc.mem_write(self.SO_MAP_BASE + seg["p_vaddr"], seg.data())
            for s_name in (".dynsym", ".symtab"):
                sec = elf.get_section_by_name(s_name)
                if sec:
                    for sym in sec.iter_symbols():
                        if sym.name:
                            self.symbols[sym.name] = sym["st_value"]
            dynsym = elf.get_section_by_name(".dynsym")
            for rel_sec_name in (".rela.plt", ".rela.dyn"):
                rel_sec = elf.get_section_by_name(rel_sec_name)
                if rel_sec:
                    for rel in rel_sec.iter_relocations():
                        sym_idx = rel["r_info_sym"]
                        if sym_idx:
                            sym = dynsym.get_symbol(sym_idx)
                            if sym.name and sym["st_shndx"] == "SHN_UNDEF":
                                self.got_names[rel["r_offset"]] = sym.name

        self.uc.mem_map(self.A64_STACK_BASE, self.A64_STACK_SIZE, unicorn.UC_PROT_ALL)
        self.uc.mem_map(self.HOST_HEAP_BASE, self.HOST_HEAP_SIZE, unicorn.UC_PROT_ALL)
        self.uc.mem_map(self.STUB_BASE, self.STUB_SIZE, unicorn.UC_PROT_ALL)
        self.uc.mem_write(self.STOP_ADDR, b"\x00\x00\x00\x00")
        self.uc.mem_write(self.RET_ZERO_STUB, b"\x00\x00\x80\xd2\xc0\x03\x5f\xd6")  # mov x0, #0; ret
        self.uc.mem_write(self.errno_addr, (0).to_bytes(4, "little"))

        # Populate GOT for undefined dynsyms
        self._install_libc_stubs()

        # Hook unmapped accesses
        def on_unmapped(uc, access, address, size, value, user_data):
            pc = uc.reg_read(UC_ARM64_REG_PC)
            lr = uc.reg_read(UC_ARM64_REG_X30)
            cur_func = self.read_u32(self.symbols["g_main_cpu_ctx"] + 0x38) if "g_main_cpu_ctx" in self.symbols else 0
            cur_esp = self.read_u32(self.symbols["g_main_cpu_ctx"] + 0x10) if "g_main_cpu_ctx" in self.symbols else 0
            kind = {
                unicorn.UC_MEM_READ_UNMAPPED: "READ_UNMAPPED",
                unicorn.UC_MEM_WRITE_UNMAPPED: "WRITE_UNMAPPED",
                unicorn.UC_MEM_FETCH_UNMAPPED: "FETCH_UNMAPPED",
                unicorn.UC_MEM_READ_PROT: "READ_PROT",
                unicorn.UC_MEM_WRITE_PROT: "WRITE_PROT",
                unicorn.UC_MEM_FETCH_PROT: "FETCH_PROT",
            }.get(access, f"MEM_{access}")
            self.unmapped_fault = {
                "kind": kind,
                "address": f"0x{address:016X}",
                "guest_va": f"0x{(address - self.GUEST_BASE) & 0xFFFFFFFF:08X}" if self.GUEST_BASE <= address < self.GUEST_BASE + 0x100000000 else None,
                "size": size,
                "pc": f"0x{pc:08X}",
                "lr": f"0x{lr:08X}",
                "cur_func": f"0x{cur_func:08X}",
                "cur_esp": f"0x{cur_esp:08X}",
            }
            print(f"\n[MEM FAULT] {self.unmapped_fault}")
            uc.emu_stop()
            return False

        self.uc.hook_add(
            unicorn.UC_HOOK_MEM_READ_UNMAPPED
            | unicorn.UC_HOOK_MEM_WRITE_UNMAPPED
            | unicorn.UC_HOOK_MEM_FETCH_UNMAPPED
            | unicorn.UC_HOOK_MEM_READ_PROT
            | unicorn.UC_HOOK_MEM_WRITE_PROT
            | unicorn.UC_HOOK_MEM_FETCH_PROT,
            on_unmapped,
        )

        # Hook fatal unresolved target & ARE capture in libTESV.so
        if "skyrecom_fatal_unresolved_target" in self.symbols:
            addr = self.symbols["skyrecom_fatal_unresolved_target"]
            def on_fatal(uc, address, size, user_data):
                tgt = uc.reg_read(UC_ARM64_REG_W0)
                caller = uc.reg_read(UC_ARM64_REG_W1)
                self.fatal_error = {
                    "type": "UNRESOLVED_TARGET",
                    "target_va": f"0x{tgt:08X}",
                    "caller_va": f"0x{caller:08X}",
                }
                print(f"\n[AOT FAIL-FAST] Unresolved target 0x{tgt:08X} from caller 0x{caller:08X}")
                # Let skyrecom_fatal_unresolved_target finish or stop after capturing
            self.uc.hook_add(unicorn.UC_HOOK_CODE, on_fatal, begin=addr, end=addr)

        if "skyrecom_winmain_gate_entry" in self.symbols:
            addr = self.symbols["skyrecom_winmain_gate_entry"]
            def on_gate(uc, address, size, user_data):
                self.reached_winmain = True
                self.milestones.append("WINMAIN_GATE_ENTRY")
            self.uc.hook_add(unicorn.UC_HOOK_CODE, on_gate, begin=addr, end=addr)

    def _install_libc_stubs(self):
        native_ret_zero_syms = {
            "munmap", "madvise", "usleep",
            "pthread_mutex_lock", "pthread_mutex_unlock", "pthread_mutex_init", "pthread_mutex_destroy",
            "pthread_cond_init", "pthread_cond_destroy", "pthread_cond_broadcast", "pthread_cond_signal",
            "pthread_cond_wait", "pthread_cond_timedwait", "pthread_key_create", "pthread_key_delete",
            "pthread_setspecific", "pthread_getspecific", "pthread_detach", "sched_yield",
            "__cxa_atexit", "__cxa_finalize", "__register_atfork", "__system_property_get", "getauxval",
        }
        # Allocate 8-byte stub slots at STUB_PAGE + i*8 for hooked symbols only
        unique_syms = sorted(set(self.got_names.values()))
        hook_idx = 0
        for name in unique_syms:
            if name in native_ret_zero_syms:
                self.stub_addrs[name] = self.RET_ZERO_STUB
                continue
            stub_va = self.STUB_PAGE + hook_idx * 8
            hook_idx += 1
            self.stub_addrs[name] = stub_va
            self.uc.mem_write(stub_va, b"\xc0\x03\x5f\xd6\x00\x00\x00\x00")  # ret
            self._attach_libc_hook(name, stub_va)

        for got_off, sym_name in self.got_names.items():
            if sym_name in ("stderr",):
                self.uc.mem_write(got_off, self.stderr_addr.to_bytes(8, "little"))
            elif sym_name in ("stdout",):
                self.uc.mem_write(got_off, self.stdout_addr.to_bytes(8, "little"))
            else:
                self.uc.mem_write(got_off, self.stub_addrs[sym_name].to_bytes(8, "little"))

    def _format_printf_args(self, fmt_addr: int, first_vararg_reg: int) -> str:
        fmt = self.read_cstr(fmt_addr, 2048)
        regs = [
            self.uc.reg_read(UC_ARM64_REG_X0 + i) for i in range(8)
        ]
        sp = self.uc.reg_read(UC_ARM64_REG_SP)
        arg_idx = first_vararg_reg
        def next_arg():
            nonlocal arg_idx
            if arg_idx < 8:
                v = regs[arg_idx]
            else:
                v = int.from_bytes(self.uc.mem_read(sp + (arg_idx - 8) * 8, 8), "little")
            arg_idx += 1
            return v

        out = []
        i = 0
        while i < len(fmt):
            if fmt[i] != "%" or i + 1 >= len(fmt):
                out.append(fmt[i])
                i += 1
                continue
            if fmt[i + 1] == "%":
                out.append("%")
                i += 2
                continue
            m = re.match(r"%([-+ #0]*)(\d+|\*)?(?:\.(\d+|\*))?(hh|h|ll|l|z|j|t)?([diuoxXfFeEgGaAcspn])", fmt[i:])
            if not m:
                out.append(fmt[i])
                i += 1
                continue
            flags, width, prec, length, spec = m.groups()
            if width == "*":
                width = str(next_arg() & 0xFFFFFFFF)
            if prec == "*":
                prec = str(next_arg() & 0xFFFFFFFF)
            val = next_arg()
            if spec == "s":
                s = self.read_cstr(val, 512) if val else "(null)"
                out.append(s)
            elif spec == "c":
                out.append(chr(val & 0xFF))
            elif spec == "p":
                out.append(f"0x{val:x}")
            elif spec in ("d", "i"):
                if length in ("ll", "l", "z"):
                    sv = val - (1 << 64) if (val & (1 << 63)) else val
                else:
                    v32 = val & 0xFFFFFFFF
                    sv = v32 - (1 << 32) if (v32 & (1 << 31)) else v32
                out.append(str(sv))
            elif spec in ("u", "x", "X", "o"):
                v = val if length in ("ll", "l", "z") else (val & 0xFFFFFFFF)
                pyfmt = f"%{flags or ''}{width or ''}{'.'+prec if prec else ''}{spec}"
                try:
                    out.append(pyfmt % v)
                except Exception:
                    out.append(hex(v))
            else:
                out.append("?")
            i += len(m.group(0))
        return "".join(out)

    def _ensure_guest_pages_mapped(self, start_addr: int, size: int, uc_prot: int):
        p_start = start_addr & ~0xFFF
        p_end = (start_addr + size + 0xFFF) & ~0xFFF
        # Collect contiguous unmapped runs
        run_start = None
        for p in range(p_start, p_end, 0x1000):
            if p not in self.mapped_guest_pages:
                if run_start is None:
                    run_start = p
                self.mapped_guest_pages.add(p)
            else:
                if run_start is not None:
                    self.uc.mem_map(run_start, p - run_start, unicorn.UC_PROT_READ | unicorn.UC_PROT_WRITE)
                    run_start = None
        if run_start is not None:
            self.uc.mem_map(run_start, p_end - run_start, unicorn.UC_PROT_READ | unicorn.UC_PROT_WRITE)
        self.uc.mem_protect(p_start, p_end - p_start, uc_prot)

    def _attach_libc_hook(self, name: str, va: int):
        uc = self.uc

        def ret(val=0):
            uc.reg_write(UC_ARM64_REG_X0, val & 0xFFFFFFFFFFFFFFFF)
            uc.reg_write(UC_ARM64_REG_PC, uc.reg_read(UC_ARM64_REG_X30))

        if name == "mmap":
            def fn(u, a, s, ud):
                addr = u.reg_read(UC_ARM64_REG_X0)
                length = u.reg_read(UC_ARM64_REG_X1)
                prot = u.reg_read(UC_ARM64_REG_X2)
                if addr == 0 and length == 0x100000000:
                    # 4 GiB guest space reservation -> return GUEST_BASE lazily without 4GB RAM commit!
                    ret(self.GUEST_BASE)
                else:
                    p = self.alloc_host(length)
                    ret(p)
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name == "mprotect":
            def fn(u, a, s, ud):
                addr = u.reg_read(UC_ARM64_REG_X0)
                length = u.reg_read(UC_ARM64_REG_X1)
                prot = u.reg_read(UC_ARM64_REG_X2) & 7
                if self.GUEST_BASE <= addr < self.GUEST_BASE + 0x100000000:
                    uc_prot = unicorn.UC_PROT_NONE
                    if prot & 1:
                        uc_prot |= unicorn.UC_PROT_READ
                    if prot & 2:
                        uc_prot |= unicorn.UC_PROT_WRITE
                    if prot & 4:
                        uc_prot |= unicorn.UC_PROT_EXEC
                    if uc_prot != unicorn.UC_PROT_NONE:
                        self._ensure_guest_pages_mapped(addr, length, uc_prot)
                    else:
                        # Only protect pages that are actually mapped
                        p_start = addr & ~0xFFF
                        p_end = (addr + length + 0xFFF) & ~0xFFF
                        for p in range(p_start, p_end, 0x1000):
                            if p in self.mapped_guest_pages:
                                u.mem_protect(p, 0x1000, unicorn.UC_PROT_NONE)
                ret(0)
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name in ("munmap", "madvise"):
            uc.hook_add(unicorn.UC_HOOK_CODE, lambda u, a, s, ud: ret(0), begin=va, end=va)

        elif name == "malloc":
            uc.hook_add(unicorn.UC_HOOK_CODE, lambda u, a, s, ud: ret(self.alloc_host(u.reg_read(UC_ARM64_REG_X0))), begin=va, end=va)

        elif name == "free":
            def fn(u, a, s, ud):
                self.host_heap_blocks.pop(u.reg_read(UC_ARM64_REG_X0), None)
                u.reg_write(UC_ARM64_REG_PC, u.reg_read(UC_ARM64_REG_X30))
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name == "realloc":
            def fn(u, a, s, ud):
                ptr = u.reg_read(UC_ARM64_REG_X0)
                nsz = u.reg_read(UC_ARM64_REG_X1)
                if ptr == 0:
                    ret(self.alloc_host(nsz))
                elif nsz == 0:
                    self.host_heap_blocks.pop(ptr, None)
                    ret(0)
                else:
                    osz = self.host_heap_blocks.get(ptr, 0)
                    np = self.alloc_host(nsz)
                    clen = min(osz, nsz)
                    if clen > 0:
                        u.mem_write(np, bytes(u.mem_read(ptr, clen)))
                    self.host_heap_blocks.pop(ptr, None)
                    ret(np)
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name == "memset":
            def fn(u, a, s, ud):
                dst = u.reg_read(UC_ARM64_REG_X0)
                val = u.reg_read(UC_ARM64_REG_X1) & 0xFF
                cnt = u.reg_read(UC_ARM64_REG_X2) & 0xFFFFFFFF
                if cnt > 0:
                    u.mem_write(dst, bytes([val]) * cnt)
                ret(dst)
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name in ("memcpy", "memmove"):
            def fn(u, a, s, ud):
                dst = u.reg_read(UC_ARM64_REG_X0)
                src = u.reg_read(UC_ARM64_REG_X1)
                cnt = u.reg_read(UC_ARM64_REG_X2) & 0xFFFFFFFF
                if cnt > 0:
                    u.mem_write(dst, bytes(u.mem_read(src, cnt)))
                ret(dst)
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name == "strlen":
            def fn(u, a, s, ud):
                p = u.reg_read(UC_ARM64_REG_X0)
                c = 0
                while u.mem_read(p + c, 1)[0] != 0:
                    c += 1
                ret(c)
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name == "strcmp":
            def fn(u, a, s, ud):
                s1 = self.read_cstr(u.reg_read(UC_ARM64_REG_X0), 4096)
                s2 = self.read_cstr(u.reg_read(UC_ARM64_REG_X1), 4096)
                ret(0 if s1 == s2 else (-1 if s1 < s2 else 1))
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name == "strncmp":
            def fn(u, a, s, ud):
                p1 = u.reg_read(UC_ARM64_REG_X0)
                p2 = u.reg_read(UC_ARM64_REG_X1)
                n = u.reg_read(UC_ARM64_REG_X2)
                diff = 0
                for i in range(n):
                    b1 = u.mem_read(p1 + i, 1)[0]
                    b2 = u.mem_read(p2 + i, 1)[0]
                    if b1 != b2:
                        diff = b1 - b2
                        break
                    if b1 == 0:
                        break
                ret(diff & 0xFFFFFFFF)
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name == "strncpy":
            def fn(u, a, s, ud):
                dst = u.reg_read(UC_ARM64_REG_X0)
                src = u.reg_read(UC_ARM64_REG_X1)
                n = u.reg_read(UC_ARM64_REG_X2)
                zero = False
                for i in range(n):
                    if not zero:
                        b = u.mem_read(src + i, 1)[0]
                        u.mem_write(dst + i, bytes([b]))
                        if b == 0:
                            zero = True
                    else:
                        u.mem_write(dst + i, b"\x00")
                ret(dst)
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name == "fopen":
            def fn(u, a, s, ud):
                path = self.read_cstr(u.reg_read(UC_ARM64_REG_X0))
                mode = self.read_cstr(u.reg_read(UC_ARM64_REG_X1))
                try:
                    py_mode = mode
                    if "b" not in py_mode:
                        py_mode += "b"
                    if any(flag in py_mode for flag in "wax+") and not Path(path).resolve().is_relative_to(self.user_root.resolve()):
                        raise PermissionError(f"Lab writes are confined to {self.user_root}")
                    fobj = open(path, py_mode)
                    self.file_events.append({"path": path, "mode": mode, "opened": True})
                    h = self.next_file_handle
                    self.next_file_handle += 8
                    fd = self.next_fd
                    self.next_fd += 1
                    self.files[h] = {"fp": fobj, "fd": fd, "path": path}
                    self.fd_to_handle[fd] = h
                    if self.verbose_libc:
                        print(f"[libc:fopen] '{path}' ({mode}) -> 0x{h:X}")
                    ret(h)
                except OSError as e:
                    self.file_events.append({"path": path, "mode": mode, "opened": False, "errno": e.errno})
                    if self.verbose_libc:
                        print(f"[libc:fopen] FAIL '{path}' ({mode}): {e}")
                    ret(0)
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name == "fclose":
            def fn(u, a, s, ud):
                h = u.reg_read(UC_ARM64_REG_X0)
                info = self.files.pop(h, None)
                if info:
                    self.fd_to_handle.pop(info["fd"], None)
                    info["fp"].close()
                    ret(0)
                else:
                    ret(0xFFFFFFFF)
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name == "fread":
            def fn(u, a, s, ud):
                ptr = u.reg_read(UC_ARM64_REG_X0)
                sz = u.reg_read(UC_ARM64_REG_X1)
                nmemb = u.reg_read(UC_ARM64_REG_X2)
                h = u.reg_read(UC_ARM64_REG_X3)
                info = self.files.get(h)
                if not info or sz == 0 or nmemb == 0:
                    ret(0)
                    return
                data = info["fp"].read(sz * nmemb)
                if data:
                    u.mem_write(ptr, data)
                ret(len(data) // sz)
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name == "fwrite":
            def fn(u, a, s, ud):
                ptr = u.reg_read(UC_ARM64_REG_X0)
                sz = u.reg_read(UC_ARM64_REG_X1)
                nmemb = u.reg_read(UC_ARM64_REG_X2)
                h = u.reg_read(UC_ARM64_REG_X3)
                data = bytes(u.mem_read(ptr, sz * nmemb))
                if h in (self.stderr_addr, self.stdout_addr):
                    sys.stderr.write(data.decode("utf-8", errors="replace"))
                    ret(nmemb)
                elif h in self.files:
                    self.files[h]["fp"].write(data)
                    ret(nmemb)
                else:
                    ret(0)
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name in ("fseek", "fseeko"):
            def fn(u, a, s, ud):
                h = u.reg_read(UC_ARM64_REG_X0)
                off = u.reg_read(UC_ARM64_REG_X1)
                if off & (1 << 63):
                    off -= 1 << 64
                whence = u.reg_read(UC_ARM64_REG_X2) & 0xFFFFFFFF
                info = self.files.get(h)
                if not info:
                    ret(0xFFFFFFFF)
                    return
                info["fp"].seek(off, whence)
                ret(0)
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name == "ftello":
            def fn(u, a, s, ud):
                h = u.reg_read(UC_ARM64_REG_X0)
                info = self.files.get(h)
                ret(info["fp"].tell() if info else 0xFFFFFFFFFFFFFFFF)
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name == "rewind":
            def fn(u, a, s, ud):
                h = u.reg_read(UC_ARM64_REG_X0)
                info = self.files.get(h)
                if info:
                    info["fp"].seek(0, os.SEEK_SET)
                u.reg_write(UC_ARM64_REG_PC, u.reg_read(UC_ARM64_REG_X30))
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name == "fileno":
            def fn(u, a, s, ud):
                h = u.reg_read(UC_ARM64_REG_X0)
                info = self.files.get(h)
                ret(info["fd"] if info else 0xFFFFFFFF)
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name in ("stat", "fstat"):
            def fn(u, a, s, ud):
                if name == "stat":
                    path = self.read_cstr(u.reg_read(UC_ARM64_REG_X0))
                    st_ptr = u.reg_read(UC_ARM64_REG_X1)
                    try:
                        st = os.stat(path)
                    except OSError:
                        ret(0xFFFFFFFF)
                        return
                else:
                    fd = u.reg_read(UC_ARM64_REG_X0) & 0xFFFFFFFF
                    st_ptr = u.reg_read(UC_ARM64_REG_X1)
                    h = self.fd_to_handle.get(fd)
                    if not h or h not in self.files:
                        ret(0xFFFFFFFF)
                        return
                    st = os.fstat(self.files[h]["fp"].fileno())
                # Android AArch64 struct stat (128 bytes): st_mode @ 16 (u32), st_size @ 48 (i64), st_mtime @ 88 (i64)
                buf = bytearray(128)
                struct.pack_into("<I", buf, 16, st.st_mode)
                struct.pack_into("<q", buf, 48, st.st_size)
                struct.pack_into("<q", buf, 88, int(st.st_mtime))
                u.mem_write(st_ptr, bytes(buf))
                ret(0)
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name == "fflush":
            def fn(u, a, s, ud):
                h = u.reg_read(UC_ARM64_REG_X0)
                if h in self.files:
                    self.files[h]["fp"].flush()
                ret(0)
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name == "fprintf":
            def fn(u, a, s, ud):
                stream = u.reg_read(UC_ARM64_REG_X0)
                fmt_ptr = u.reg_read(UC_ARM64_REG_X1)
                msg = self._format_printf_args(fmt_ptr, 2)
                if stream in self.files:
                    self.files[stream]["fp"].write(msg.encode("utf-8"))
                else:
                    sys.stderr.write(msg)
                ret(len(msg))
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name == "snprintf":
            def fn(u, a, s, ud):
                dst = u.reg_read(UC_ARM64_REG_X0)
                maxlen = u.reg_read(UC_ARM64_REG_X1)
                fmt_ptr = u.reg_read(UC_ARM64_REG_X2)
                msg = self._format_printf_args(fmt_ptr, 3)
                if maxlen > 0 and dst != 0:
                    encoded = msg.encode("utf-8")[: max(0, maxlen - 1)] + b"\x00"
                    u.mem_write(dst, encoded)
                ret(len(msg))
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name == "fputc":
            def fn(u, a, s, ud):
                ch = u.reg_read(UC_ARM64_REG_X0) & 0xFF
                stream = u.reg_read(UC_ARM64_REG_X1)
                if stream in self.files:
                    self.files[stream]["fp"].write(bytes([ch]))
                else:
                    sys.stderr.write(chr(ch))
                ret(ch)
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name == "gettimeofday":
            def fn(u, a, s, ud):
                tv = u.reg_read(UC_ARM64_REG_X0)
                t = time.time()
                sec = int(t)
                usec = int((t - sec) * 1_000_000)
                if tv:
                    u.mem_write(tv, struct.pack("<qq", sec, usec))
                ret(0)
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name == "clock_gettime":
            def fn(u, a, s, ud):
                ts = u.reg_read(UC_ARM64_REG_X1)
                t = time.monotonic()
                sec = int(t)
                nsec = int((t - sec) * 1_000_000_000)
                if ts:
                    u.mem_write(ts, struct.pack("<qq", sec, nsec))
                ret(0)
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name == "localtime_r":
            def fn(u, a, s, ud):
                t_ptr = u.reg_read(UC_ARM64_REG_X0)
                tm_ptr = u.reg_read(UC_ARM64_REG_X1)
                t_val = int.from_bytes(u.mem_read(t_ptr, 8), "little", signed=True)
                lt = time.localtime(t_val)
                # struct tm (Bionic AArch64: 9 ints + long tm_gmtoff + const char* tm_zone)
                buf = struct.pack("<9i", lt.tm_sec, lt.tm_min, lt.tm_hour, lt.tm_mday,
                                  lt.tm_mon - 1, lt.tm_year - 1900, (lt.tm_wday + 1) % 7,
                                  lt.tm_yday - 1, lt.tm_isdst) + b"\x00" * 16
                u.mem_write(tm_ptr, buf)
                ret(tm_ptr)
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name == "usleep":
            uc.hook_add(unicorn.UC_HOOK_CODE, lambda u, a, s, ud: ret(0), begin=va, end=va)

        elif name == "pthread_create":
            def fn(u, a, s, ud):
                start_routine = u.reg_read(UC_ARM64_REG_X2)
                arg = u.reg_read(UC_ARM64_REG_X3)
                self.thread_create_requests.append({"start_routine": f"0x{start_routine:08X}", "arg": f"0x{arg:016X}"})
                print(f"\n[UNICORN:POSIX] pthread_create(routine=0x{start_routine:08X}, arg=0x{arg:016X}) — stopping single-thread Unicorn lab cleanly.")
                u.emu_stop()
                ret(11)  # EAGAIN
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name in ("abort", "exit"):
            def fn(u, a, s, ud):
                code = u.reg_read(UC_ARM64_REG_W0) if name == "exit" else -1
                self.exited = True
                self.exit_code = code
                print(f"\n[LIBC:{name.upper()}] code={code}")
                u.emu_stop()
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name == "__errno":
            uc.hook_add(unicorn.UC_HOOK_CODE, lambda u, a, s, ud: ret(self.errno_addr), begin=va, end=va)

        elif name == "strerror":
            def fn(u, a, s, ud):
                self.write_cstr(self.strerror_buf, f"errno({u.reg_read(UC_ARM64_REG_W0)})")
                ret(self.strerror_buf)
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name in (
            "pthread_mutex_lock", "pthread_mutex_unlock", "pthread_mutex_init", "pthread_mutex_destroy",
            "pthread_cond_init", "pthread_cond_destroy", "pthread_cond_broadcast", "pthread_cond_signal",
            "pthread_cond_wait", "pthread_cond_timedwait", "pthread_key_create", "pthread_key_delete",
            "pthread_setspecific", "pthread_detach", "sched_yield",
            "__cxa_atexit", "__cxa_finalize", "__register_atfork", "__system_property_get", "getauxval",
        ):
            uc.hook_add(unicorn.UC_HOOK_CODE, lambda u, a, s, ud: ret(0), begin=va, end=va)

        elif name == "pthread_getspecific":
            uc.hook_add(unicorn.UC_HOOK_CODE, lambda u, a, s, ud: ret(0), begin=va, end=va)

        elif name == "pthread_once":
            def fn(u, a, s, ud):
                once_ptr = u.reg_read(UC_ARM64_REG_X0)
                init_fn = u.reg_read(UC_ARM64_REG_X1)
                val = int.from_bytes(u.mem_read(once_ptr, 4), "little")
                if val == 0:
                    u.mem_write(once_ptr, (1).to_bytes(4, "little"))
                    # Call init_fn synchronously using current stack
                    lr = u.reg_read(UC_ARM64_REG_X30)
                    # Push lr? Better to just redirect if needed, or run subcall
                    u.reg_write(UC_ARM64_REG_PC, init_fn)
                    return
                ret(0)
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name in ("sin", "cos", "tan", "exp2", "log", "fmod", "atan2", "frexp", "ldexp", "sincos"):
            def fn(u, a, s, ud):
                d0 = struct.unpack("<d", u.reg_read(UC_ARM64_REG_D0).to_bytes(8, "little"))[0]
                d1 = struct.unpack("<d", u.reg_read(UC_ARM64_REG_D1).to_bytes(8, "little"))[0]
                try:
                    if name == "sin": res = math.sin(d0)
                    elif name == "cos": res = math.cos(d0)
                    elif name == "tan": res = math.tan(d0)
                    elif name == "exp2": res = math.pow(2.0, d0)
                    elif name == "log": res = math.log(d0) if d0 > 0 else float("-inf")
                    elif name == "fmod": res = math.fmod(d0, d1) if d1 != 0 else float("nan")
                    elif name == "atan2": res = math.atan2(d0, d1)
                    elif name == "frexp":
                        m, e = math.frexp(d0)
                        exp_ptr = u.reg_read(UC_ARM64_REG_X0)
                        if exp_ptr:
                            u.mem_write(exp_ptr, struct.pack("<i", e))
                        res = m
                    elif name == "ldexp":
                        exp = u.reg_read(UC_ARM64_REG_W0)
                        if exp & 0x80000000:
                            exp -= 0x100000000
                        res = math.ldexp(d0, exp)
                    elif name == "sincos":
                        sin_p = u.reg_read(UC_ARM64_REG_X0)
                        cos_p = u.reg_read(UC_ARM64_REG_X1)
                        if sin_p:
                            u.mem_write(sin_p, struct.pack("<d", math.sin(d0)))
                        if cos_p:
                            u.mem_write(cos_p, struct.pack("<d", math.cos(d0)))
                        u.reg_write(UC_ARM64_REG_PC, u.reg_read(UC_ARM64_REG_X30))
                        return
                    else:
                        res = 0.0
                except ValueError:
                    res = float("nan")
                u.reg_write(UC_ARM64_REG_D0, int.from_bytes(struct.pack("<d", res), "little"))
                u.reg_write(UC_ARM64_REG_PC, u.reg_read(UC_ARM64_REG_X30))
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        elif name == "longjmp":
            def fn(u, a, s, ud):
                # Trigger clean stop if longjmp called (e.g. WinMain gate LOCKED_HALT)
                self.winmain_blocked = True
                print("[LIBC:LONGJMP] longjmp invoked (WinMain gate or bailout) — halting cleanly.")
                u.emu_stop()
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

        else:
            def fn(u, a, s, ud, sym=name):
                self.fatal_error = {"type": "UNIMPLEMENTED_LIBC", "symbol": sym}
                print(f"\n[FATAL] Unimplemented libc symbol called: {sym}")
                u.emu_stop()
            uc.hook_add(unicorn.UC_HOOK_CODE, fn, begin=va, end=va)

    def call_c(self, sym_name: str, args=(), max_insns=5_000_000):
        fn_addr = self.symbols[sym_name]
        self.uc.reg_write(UC_ARM64_REG_SP, self.A64_SP)
        self.uc.reg_write(UC_ARM64_REG_X30, self.STOP_ADDR)
        for i, v in enumerate(args):
            self.uc.reg_write(UC_ARM64_REG_X0 + i, v)
        self.uc.emu_start(fn_addr, self.STOP_ADDR, count=max_insns)
        if self.uc.reg_read(UC_ARM64_REG_PC) != self.STOP_ADDR:
            raise RuntimeError(f"{sym_name} did not return: {self.fatal_error or self.unmapped_fault or 'instruction budget'}")
        return self.uc.reg_read(UC_ARM64_REG_X0)

    def read_u32(self, addr: int) -> int:
        return int.from_bytes(self.uc.mem_read(addr, 4), "little")

    def write_u32(self, addr: int, val: int):
        self.uc.mem_write(addr, (val & 0xFFFFFFFF).to_bytes(4, "little"))

    def init_official_runtime(self, gate_mode: int):
        # Allocate temporary host strings for C init calls
        pe_str = self.write_cstr(self.alloc_host(512), self.pe_path)
        game_str = self.write_cstr(self.alloc_host(512), self.game_dir)
        exe_win_str = self.write_cstr(self.alloc_host(512), r"C:\TESV.exe")
        cwd_win_str = self.write_cstr(self.alloc_host(512), "C:\\")
        cmd_str = self.write_cstr(self.alloc_host(512), '"TESV.exe"')

        assert self.call_c("skyrecom_memory_init") == 0
        assert self.call_c("skyrecom_tls_system_init") == 0
        assert self.call_c("skyrecom_dispatcher_init") == 0
        if "skyrecom_sync_init" in self.symbols:
            self.call_c("skyrecom_sync_init")
        assert self.call_c("skyrecom_vfs_init", [game_str]) == 0
        assert self.call_c("skyrecom_win32_imports_init") == 0
        docs = self.user_root / "Documents" / "Skyrim"
        docs.mkdir(parents=True, exist_ok=True)
        for source, name in (("Skyrim_default.ini", "Skyrim.ini"), ("Skyrim/SkyrimPrefs.ini", "SkyrimPrefs.ini")):
            template = Path(self.game_dir) / source
            if template.is_file() and not (docs / name).exists():
                data = template.read_bytes()
                try:
                    with (docs / name).open("xb") as seed:
                        seed.write(data)
                except FileExistsError:
                    pass
        user_str = self.write_cstr(self.alloc_host(512), self.user_root.as_posix())
        self.call_c("skyrecom_vfs_set_user_root", [user_str])
        self.call_c("skyrecom_win32_set_paths", [exe_win_str, cwd_win_str, cmd_str])
        assert self.call_c("skyrecom_pe_load_image", [pe_str]) == 0

        # Allocate official guest stack at 0x00100000..0x00200000 via skyrecom_virtual_alloc
        stack_va = self.call_c("skyrecom_virtual_alloc", [0x00100000, 0x00100000, 0x3000, 0x04])
        assert stack_va == 0x00100000, f"stack_va=0x{stack_va:X}"

        # Create official TEB + static PE TLS for thread 1
        teb_host = self.call_c("skyrecom_create_thread_teb", [1, 0x00200000, 0x00100000])
        assert teb_host != 0

        # Initialize g_main_cpu_ctx cleanly
        ctx_va = self.symbols["g_main_cpu_ctx"]
        init_esp = 0x001FFFF0
        self.write_u32(self.GUEST_BASE + init_esp, 0xDEAD0000)
        for off in range(0, 0x40, 4):
            self.write_u32(ctx_va + off, 0)
        teb_self = self.read_u32(teb_host + 0x18)
        self.write_u32(ctx_va + 0x10, init_esp)  # r_esp
        self.write_u32(ctx_va + 0x30, teb_self)  # fs_base
        self.write_u32(ctx_va + 0x38, 0x00F568A1)  # cur_func

        # Set WinMain gate mode
        self.call_c("skyrecom_winmain_set_gate_mode", [gate_mode])
        if gate_mode == GATE_LOCKED_HALT:
            # Install halt callback so longjmp isn't needed from abort()
            pass

    def run_guest_entrypoint(self, max_insns=50_000_000, trace_iat=True):
        # Optional IAT tracking hook on recomp_lookup_import
        if trace_iat and "recomp_lookup_import" in self.symbols:
            lkp_addr = self.symbols["recomp_lookup_import"]
            def on_iat_lookup(uc, address, size, user_data):
                slot_va = uc.reg_read(UC_ARM64_REG_W0)
                cur_func = self.read_u32(self.symbols["g_main_cpu_ctx"] + 0x38)
                self.iat_call_counts[slot_va] = self.iat_call_counts.get(slot_va, 0) + 1
                if len(self.iat_calls) < 500:
                    self.iat_calls.append((f"0x{slot_va:08X}", f"0x{cur_func:08X}"))
            self.uc.hook_add(unicorn.UC_HOOK_CODE, on_iat_lookup, begin=lkp_addr, end=lkp_addr)

        # Track CRT milestones
        for sym_name, label in [
            ("sub_00F568A1", "M06_ENTRYPOINT"),
            ("sub_00F690D5", "M06_SECURITY_COOKIE"),
            ("sub_00F56723", "M06_CRT_STARTUP"),
            ("sub_00F5895D", "M06_INITTERM"),
            ("sub_0069D1D0", "M06_WINMAIN_ENTRY"),
        ]:
            if sym_name in self.symbols:
                s_addr = self.symbols[sym_name]
                def make_cb(lbl):
                    def cb(u, a, s, ud):
                        if lbl not in self.milestones:
                            self.milestones.append(lbl)
                            print(f"  [MILESTONE] {lbl} reached")
                    return cb
                self.uc.hook_add(unicorn.UC_HOOK_CODE, make_cb(label), begin=s_addr, end=s_addr)

        # Note: if LOCKED_HALT is active, hook abort() too (already sets self.exited)
        ep_addr = self.symbols["sub_00F568A1"]
        self.uc.reg_write(UC_ARM64_REG_SP, self.A64_SP)
        self.uc.reg_write(UC_ARM64_REG_X30, self.STOP_ADDR)

        t0 = time.time()
        exception = None
        try:
            self.uc.emu_start(ep_addr, self.STOP_ADDR, count=max_insns)
        except Exception as e:
            exception = str(e)
            print(f"[UNICORN STOP EXCEPTION] {e}")
        elapsed = time.time() - t0

        pc = self.uc.reg_read(UC_ARM64_REG_PC)
        ctx_va = self.symbols["g_main_cpu_ctx"]
        regs = {
            "eax": f"0x{self.read_u32(ctx_va + 0x00):08X}",
            "ebx": f"0x{self.read_u32(ctx_va + 0x0C):08X}",
            "ecx": f"0x{self.read_u32(ctx_va + 0x04):08X}",
            "edx": f"0x{self.read_u32(ctx_va + 0x08):08X}",
            "esi": f"0x{self.read_u32(ctx_va + 0x18):08X}",
            "edi": f"0x{self.read_u32(ctx_va + 0x1C):08X}",
            "ebp": f"0x{self.read_u32(ctx_va + 0x14):08X}",
            "esp": f"0x{self.read_u32(ctx_va + 0x10):08X}",
            "fs_base": f"0x{self.read_u32(ctx_va + 0x30):08X}",
            "cur_func": f"0x{self.read_u32(ctx_va + 0x38):08X}",
        }
        try:
            stack = bytes(self.uc.mem_read(self.GUEST_BASE + int(regs["esp"], 16), 64)).hex()
        except unicorn.UcError:
            stack = None
        return {
            "main_thread_stack_hex": stack,
            "file_events_tail": list(self.file_events),
            "exception": exception,
            "instruction_limit": max_insns,
            "instruction_limit_hit": bool(max_insns and pc != self.STOP_ADDR and not any((
                exception, self.fatal_error, self.unmapped_fault, self.exited, self.winmain_blocked,
                self.thread_create_requests))),
            "elapsed_sec": round(elapsed, 3),
            "stop_pc": f"0x{pc:08X}",
            "milestones": self.milestones,
            "reached_winmain": self.reached_winmain,
            "winmain_blocked": self.winmain_blocked,
            "exited": self.exited,
            "exit_code": self.exit_code,
            "fatal_error": self.fatal_error,
            "unmapped_fault": self.unmapped_fault,
            "thread_create_requests": self.thread_create_requests,
            "regs": regs,
            "unique_iat_slots_called": len(self.iat_call_counts),
            "iat_call_counts": {f"0x{k:08X}": v for k, v in sorted(self.iat_call_counts.items())},
            "iat_call_sequence_head": self.iat_calls[:60],
            "iat_call_sequence_tail": self.iat_calls[-40:],
        }


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--gate", choices=["locked_halt", "locked_return", "allow_exec"], default="locked_halt")
    parser.add_argument("--max-insns", type=int, default=0)
    parser.add_argument("--trace-iat", action="store_true")
    parser.add_argument("--verbose-libc", action="store_true")
    parser.add_argument("--out-json", default="")
    args = parser.parse_args()

    mode_map = {
        "locked_halt": GATE_LOCKED_HALT,
        "locked_return": GATE_LOCKED_RETURN,
        "allow_exec": GATE_ALLOW_EXEC,
    }
    print(f"=== SKYRECOM M06 ARM64 LAB RUNNER (gate={args.gate}, max_insns={args.max_insns:,}, trace_iat={args.trace_iat}) ===")
    runner = Arm64LabRunner(verbose_libc=args.verbose_libc)
    binding = {key: sha256_file(path) for key, path in (
        ("libtesv_sha256", runner.so_path), ("pe_sha256", runner.pe_path), ("runner_sha256", __file__))}
    runner.load_elf_and_setup()
    try:
        runner.init_official_runtime(mode_map[args.gate])
    except (RuntimeError, AssertionError, unicorn.UcError) as err:
        res = {"initialization_error": str(err) or type(err).__name__, "fatal_error": runner.fatal_error,
               "unmapped_fault": runner.unmapped_fault, "reached_winmain": False}
    else:
        res = runner.run_guest_entrypoint(max_insns=args.max_insns, trace_iat=args.trace_iat)
    res.update(binding=binding, gate=args.gate)
    print("\n=== RESULT SUMMARY ===")
    print(json.dumps(res, indent=2))
    if args.out_json:
        os.makedirs(os.path.dirname(os.path.abspath(args.out_json)), exist_ok=True)
        with open(args.out_json, "w", encoding="utf-8") as f:
            json.dump(res, f, indent=2)
    if "initialization_error" in res:
        sys.exit(2)


if __name__ == "__main__":
    main()
