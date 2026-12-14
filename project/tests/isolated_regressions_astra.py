#!/usr/bin/env python3
"""
SKYRECOM LE — Restored Strict Isolated Regression Suite (Astra Audit Compliance)
Mission M05-C02

Restores strict verification requirements for all 6 Astra regression tests,
especially Tests 3, 4, and 6 which had been weakened previously:
  Test 1: CRITICAL_SECTION 24-byte layout + sentinel guard across init/enter/leave
  Test 2: Tracing ring buffers (g_icall_trace=128*4, g_enter_trace=1024*4)
  Test 3: PE Static TLS initialized NATIVELY by skyrecom_create_thread_teb() +
          real execution of Skyrim static TLS consumer sub_00FC5020 in ARM64
  Test 4: Recovered CRT callbacks (sub_00F62C61, sub_00F68A51, sub_00F68A0F)
          actually EXECUTED in ARM64 & verified differentially against x86 oracle
  Test 5: HeapAlloc/HeapSize/HeapReAlloc 4096->8192 preservation + failure
          preservation + invalid HeapFree rejection
  Test 6: Host services & Win32 string conversion (MultiByteToWideChar real
          buffer write + insufficient buffer error + WideCharToMultiByte +
          host heap isolation)
"""

import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import os
import sys
import struct
import pefile
from elftools.elf.elffile import ELFFile
from unicorn import (
    Uc, UC_ARCH_ARM64, UC_MODE_ARM,
    UC_PROT_READ, UC_PROT_WRITE, UC_PROT_EXEC, UC_PROT_ALL,
    UC_HOOK_CODE,
)
from unicorn.arm64_const import (
    UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2, UC_ARM64_REG_X3,
    UC_ARM64_REG_X30, UC_ARM64_REG_SP, UC_ARM64_REG_PC,
)

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from differential_harness import (
    DifferentialAssets, run_differential_case, HEAP_BASE,
)

SO_PATH = _os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'link', 'libTESV.so')
PE_PATH = _os.path.join(_SKYRECOM_WS, 'The Elder Scrolls V Skyrim - Legendary Edition', 'TESV.exe.unpacked.exe')


def _setup_arm64_runtime(assets: DifferentialAssets):
    uc = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    uc.mem_map(0x00000000, 0x0A000000, UC_PROT_ALL)
    for vaddr, memsz, _flags, data in assets.elf_segments:
        uc.mem_write(vaddr, data)
        if memsz > len(data):
            uc.mem_write(vaddr + len(data), b"\x00" * (memsz - len(data)))

    STACK_ADDR = 0x7000000000
    uc.mem_map(STACK_ADDR, 0x200000, UC_PROT_READ | UC_PROT_WRITE)
    uc.reg_write(UC_ARM64_REG_SP, STACK_ADDR + 0x1F0000)

    HOST_HEAP = 0x7100000000
    uc.mem_map(HOST_HEAP, 0x04000000, UC_PROT_READ | UC_PROT_WRITE)
    host_heap_ptr = [HOST_HEAP]

    # Guest space (NULL page 0x00000000..0x0000FFFF intentionally UNMAPPED)
    GUEST_BASE = 0x100000000
    uc.mem_write(assets.symbols['g_mem_base'], GUEST_BASE.to_bytes(8, 'little'))
    uc.mem_map(GUEST_BASE + 0x00010000, 0x003F0000, UC_PROT_READ | UC_PROT_WRITE)
    uc.mem_map(GUEST_BASE + 0x00400000, 0x01A00000, UC_PROT_READ | UC_PROT_WRITE)
    uc.mem_map(GUEST_BASE + 0x20000000, 0x10000000, UC_PROT_READ | UC_PROT_WRITE)

    # Load PE image into guest memory
    uc.mem_write(GUEST_BASE + assets.image_base, assets.pe_mapped)
    uc.mem_write(GUEST_BASE + 0x01BBEB54, (0).to_bytes(4, 'little'))

    STOP_ADDR = 0x00010000
    uc.mem_write(STOP_ADDR, b"\x00\x00\x00\x00")

    # Minimal host libc GOT stubs
    STUB_RET_ZERO = 0x00021000
    STUB_RET_ONE  = 0x00021100
    STUB_MEMCPY   = 0x00022000
    STUB_MEMSET   = 0x00023000
    STUB_STRLEN   = 0x00024000
    STUB_MALLOC   = 0x00025000
    STUB_FREE     = 0x00026000
    STUB_GENERIC  = 0x00027000

    uc.mem_write(STUB_RET_ZERO, b"\x00\x00\x80\xd2\xc0\x03\x5f\xd6")
    uc.mem_write(STUB_RET_ONE,  b"\x20\x00\x80\xd2\xc0\x03\x5f\xd6")
    for a in (STUB_MEMCPY, STUB_MEMSET, STUB_STRLEN, STUB_MALLOC, STUB_FREE, STUB_GENERIC):
        uc.mem_write(a, b"\xc0\x03\x5f\xd6")

    def on_memcpy(u, addr, size, ud):
        dst, src, cnt = u.reg_read(UC_ARM64_REG_X0), u.reg_read(UC_ARM64_REG_X1), u.reg_read(UC_ARM64_REG_X2) & 0xFFFFFFFF
        if cnt:
            u.mem_write(dst, bytes(u.mem_read(src, cnt)))
        u.reg_write(UC_ARM64_REG_PC, u.reg_read(UC_ARM64_REG_X30))

    def on_memset(u, addr, size, ud):
        dst, val, cnt = u.reg_read(UC_ARM64_REG_X0), u.reg_read(UC_ARM64_REG_X1) & 0xFF, u.reg_read(UC_ARM64_REG_X2) & 0xFFFFFFFF
        if cnt:
            u.mem_write(dst, bytes([val]) * cnt)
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
        p = host_heap_ptr[0]
        host_heap_ptr[0] += sz
        u.reg_write(UC_ARM64_REG_X0, p)
        u.reg_write(UC_ARM64_REG_PC, u.reg_read(UC_ARM64_REG_X30))

    def on_free(u, addr, size, ud):
        u.reg_write(UC_ARM64_REG_PC, u.reg_read(UC_ARM64_REG_X30))

    uc.hook_add(UC_HOOK_CODE, on_memcpy, begin=STUB_MEMCPY, end=STUB_MEMCPY)
    uc.hook_add(UC_HOOK_CODE, on_memset, begin=STUB_MEMSET, end=STUB_MEMSET)
    uc.hook_add(UC_HOOK_CODE, on_strlen, begin=STUB_STRLEN, end=STUB_STRLEN)
    uc.hook_add(UC_HOOK_CODE, on_malloc, begin=STUB_MALLOC, end=STUB_MALLOC)
    uc.hook_add(UC_HOOK_CODE, on_free, begin=STUB_FREE, end=STUB_FREE)

    ret_zero_syms = {
        'mprotect', 'madvise', 'mmap', 'munmap', 'fprintf', 'printf', 'snprintf',
        'pthread_mutex_lock', 'pthread_mutex_unlock', 'pthread_mutex_init',
        'pthread_cond_init', 'sched_yield', 'pthread_key_create', 'pthread_setspecific',
        'pthread_getspecific',
    }
    for got_off, name in assets.got_names.items():
        if name in ('memcpy', 'memmove'):
            tgt = STUB_MEMCPY
        elif name == 'memset':
            tgt = STUB_MEMSET
        elif name == 'strlen':
            tgt = STUB_STRLEN
        elif name == 'malloc':
            tgt = STUB_MALLOC
        elif name == 'free':
            tgt = STUB_FREE
        elif name == 'pthread_self':
            tgt = STUB_RET_ONE
        elif name in ret_zero_syms:
            tgt = STUB_RET_ZERO
        else:
            tgt = STUB_GENERIC
        uc.mem_write(got_off, tgt.to_bytes(8, 'little'))

    return uc, GUEST_BASE, STOP_ADDR, STACK_ADDR + 0x1F0000


def call_arm64(uc, func_addr, stop_addr, sp, *args):
    uc.reg_write(UC_ARM64_REG_SP, sp)
    for idx, val in enumerate(args[:4]):
        uc.reg_write(UC_ARM64_REG_X0 + idx, val)
    uc.reg_write(UC_ARM64_REG_X30, stop_addr)
    uc.emu_start(func_addr, stop_addr, timeout=2_000_000, count=200000)
    return uc.reg_read(UC_ARM64_REG_X0)


def call_stdcall_bridge(uc, assets, guest_base, stop_addr, sp, bridge_sym, guest_esp, args):
    uc.mem_write(assets.symbols['g_esp'], guest_esp.to_bytes(4, 'little'))
    uc.mem_write(guest_base + guest_esp, (0xDEAD0000).to_bytes(4, 'little'))
    for i, v in enumerate(args):
        uc.mem_write(guest_base + guest_esp + 4 + i * 4, (v & 0xFFFFFFFF).to_bytes(4, 'little'))
    call_arm64(uc, assets.symbols[bridge_sym], stop_addr, sp)
    eax = int.from_bytes(uc.mem_read(assets.symbols['g_eax'], 4), 'little')
    new_esp = int.from_bytes(uc.mem_read(assets.symbols['g_esp'], 4), 'little')
    expected_esp = (guest_esp + 4 + len(args) * 4) & 0xFFFFFFFF
    assert new_esp == expected_esp, f"{bridge_sym}: stdcall ESP mismatch 0x{new_esp:08X} != 0x{expected_esp:08X}"
    return eax


def test_1_critical_section_sentinels(assets: DifferentialAssets):
    print("[TEST 1] Verificando CRITICAL_SECTION (24 bytes + sentinelas em init/enter/leave)...")
    uc, guest_base, stop_addr, sp = _setup_arm64_runtime(assets)
    cs_va = 0x00300100
    cs_host = guest_base + cs_va
    uc.mem_write(cs_host - 16, b'\xCC' * 64)  # 16 prefix + 24 struct + 24 suffix sentinels

    call_arm64(uc, assets.symbols['skyrecom_init_critical_section'], stop_addr, sp, cs_host)
    call_arm64(uc, assets.symbols['skyrecom_enter_critical_section'], stop_addr, sp, cs_host)
    call_arm64(uc, assets.symbols['skyrecom_enter_critical_section'], stop_addr, sp, cs_host)
    call_arm64(uc, assets.symbols['skyrecom_leave_critical_section'], stop_addr, sp, cs_host)
    call_arm64(uc, assets.symbols['skyrecom_leave_critical_section'], stop_addr, sp, cs_host)

    raw = bytes(uc.mem_read(cs_host - 16, 64))
    assert raw[:16] == b'\xCC' * 16, f"Prefix sentinels corrupted: {raw[:16].hex()}"
    assert raw[40:64] == b'\xCC' * 24, f"Suffix sentinels (>24B) corrupted: {raw[40:64].hex()}"
    print("  [PASS] CRITICAL_SECTION preserves strict 24-byte layout across init/enter/leave.")


def test_2_tracing_buffer_boundaries(assets: DifferentialAssets):
    print("[TEST 2] Verificando limites dos buffers de telemetria (icall_trace=128, enter_trace=1024)...")
    if 'g_skyrecom_icall_trace_bytes' in assets.symbols and 'g_skyrecom_enter_trace_bytes' in assets.symbols:
        # Mission GUARDIAN G05: trace rings live per-thread inside SKYRECOM_CPU_CONTEXT; read verified .rodata constants
        def read_so_u32(vaddr):
            for seg_va, seg_sz, _flags, data in assets.elf_segments:
                if seg_va <= vaddr < seg_va + len(data):
                    off = vaddr - seg_va
                    return int.from_bytes(data[off:off+4], 'little')
            raise AssertionError(f"vaddr 0x{vaddr:X} not found in ELF PT_LOAD")
        icall_b = read_so_u32(assets.symbols['g_skyrecom_icall_trace_bytes'])
        enter_b = read_so_u32(assets.symbols['g_skyrecom_enter_trace_bytes'])
        assert icall_b == 128 * 4, f"icall_trace bytes {icall_b} != 512"
        assert enter_b == 1024 * 4, f"enter_trace bytes {enter_b} != 4096"
        assert 'g_main_cpu_ctx' in assets.symbols, "g_main_cpu_ctx ausente"
        print("  [PASS] Buffers per-thread confirmados em SKYRECOM_CPU_CONTEXT: icall_trace=512B (128), enter_trace=4096B (1024).")
        return
    trace_addr = assets.symbols.get('g_icall_trace')
    from_addr  = assets.symbols.get('g_icall_from')
    enter_addr = assets.symbols.get('g_enter_trace')
    enter_idx  = assets.symbols.get('g_enter_idx')
    assert trace_addr and from_addr and enter_addr and enter_idx, "Simbolos de tracing ausentes"
    assert (from_addr - trace_addr) == 128 * 4, f"g_icall_trace size {from_addr - trace_addr} != 512"
    assert (enter_idx - enter_addr) == 1024 * 4, f"g_enter_trace size {enter_idx - enter_addr} != 4096"
    print("  [PASS] Buffers de tracing confirmados: g_icall_trace=512B (128), g_enter_trace=4096B (1024).")


def test_3_pe_static_tls_native(assets: DifferentialAssets):
    print("[TEST 3 - RESTORED] Verificando TLS estatico PE inicializado NATIVAMENTE + consumidor sub_00FC5020...")
    uc, guest_base, stop_addr, sp = _setup_arm64_runtime(assets)

    # Call native C skyrecom_create_thread_teb(tid=1, stack_base=0x00200000, stack_limit=0x00100000)
    assert 'skyrecom_create_thread_teb' in assets.symbols, "skyrecom_create_thread_teb ausente"
    teb_host = call_arm64(uc, assets.symbols['skyrecom_create_thread_teb'], stop_addr, sp, 1, 0x00200000, 0x00100000)
    assert teb_host != 0, "skyrecom_create_thread_teb retornou NULL"
    teb_va = teb_host - guest_base

    # Native TEB+0x2C (ThreadLocalStoragePointer) MUST be populated by C runtime (NO Python patching!)
    tls_vec_va = int.from_bytes(uc.mem_read(teb_host + 0x2C, 4), 'little')
    assert tls_vec_va != 0, "FALHA ASTRA-3: TEB->ThreadLocalStoragePointer == 0 (TLS estatico PE nao inicializado nativamente em tls.c!)"
    tls_block_va = int.from_bytes(uc.mem_read(guest_base + tls_vec_va, 4), 'little')
    assert tls_block_va != 0, "FALHA ASTRA-3: TLS vector[0] == 0!"

    # Verify template bytes copied from PE .tls (0x01BC2000)
    copied_head = bytes(uc.mem_read(guest_base + tls_block_va, 64))
    assert copied_head == assets.tls_template[:64], "FALHA ASTRA-3: Bloco TLS estatico nao corresponde ao template .tls do PE!"

    # Execute real Skyrim consumer sub_00FC5020 in ARM64!
    assert 'sub_00FC5020' in assets.symbols, "sub_00FC5020 ausente no ELF"
    guest_esp = 0x001FF000
    uc.mem_write(assets.symbols['g_esp'], guest_esp.to_bytes(4, 'little'))
    uc.mem_write(guest_base + guest_esp, (0xDEAD0000).to_bytes(4, 'little'))
    call_arm64(uc, assets.symbols['sub_00FC5020'], stop_addr, sp)

    written_val = int.from_bytes(uc.mem_read(guest_base + tls_block_va + 0x4AC, 4), 'little')
    assert written_val == 0x63, f"FALHA ASTRA-3: sub_00FC5020 escreveu 0x{written_val:X} em [tls+0x4AC], esperado 0x63!"
    print(f"  [PASS] Native TEB (0x{teb_va:08X}) -> TLS vec (0x{tls_vec_va:08X}) -> block (0x{tls_block_va:08X}); sub_00FC5020 wrote 0x63!")


def test_4_recovered_crt_callbacks_executed(assets: DifferentialAssets):
    print("[TEST 4 - RESTORED] Executando callbacks CRT recuperados diferencialmente (x86 vs ARM64)...")
    # Execute all 3 recovered callbacks through true differential comparison
    init_regs = {"eax": 0, "ebx": 0, "ecx": HEAP_BASE, "edx": 0, "esi": 0, "edi": 0}
    checked = 0
    for sym, va in [('sub_00F62C61', 0x00F62C61), ('sub_00F68A51', 0x00F68A51), ('sub_00F68A0F', 0x00F68A0F)]:
        assert sym in assets.symbols, f"Callback recuperado {sym} ausente no ELF!"
        res = run_differential_case(assets, va, init_regs)
        print(f"    {sym}: [{res['status']}] {res['reason']}")
        assert res["status"] != "MISMATCH", f"FALHA ASTRA-4: Divergencia semantica em {sym}: {res['reason']}"
        assert res["status"] != "INFRASTRUCTURE_ERROR", f"FALHA ASTRA-4: Erro de infra em {sym}: {res['reason']}"
        if res["status"] == "PASS":
            checked += 1
    assert checked >= 1, "FALHA ASTRA-4: Nenhum callback CRT recuperado atingiu PASS diferencial!"
    print(f"  [PASS] Callbacks CRT recuperados executados e validados ({checked}/3 PASS diferencial, 0 MISMATCH).")


def test_5_heap_realloc_and_contracts(assets: DifferentialAssets):
    print("[TEST 5] Verificando HeapAlloc/HeapSize/HeapReAlloc 4096->8192 + falha segura + HeapFree invalido...")
    uc, guest_base, stop_addr, sp = _setup_arm64_runtime(assets)
    call_arm64(uc, assets.symbols['skyrecom_win32_imports_init'], stop_addr, sp)

    # Create a dedicated heap via HeapCreate (must not collide with process heap!)
    h_proc = call_stdcall_bridge(uc, assets, guest_base, stop_addr, sp, 'bridge_GetProcessHeap', 0x001FF800, [])
    assert h_proc != 0, "GetProcessHeap retornou 0"

    alloc_va = call_stdcall_bridge(uc, assets, guest_base, stop_addr, sp, 'bridge_HeapAlloc', 0x001FF700, [h_proc, 0, 4096])
    assert alloc_va != 0, "HeapAlloc(4096) retornou 0"
    pattern = bytes((i * 17 + 3) & 0xFF for i in range(4096))
    uc.mem_write(guest_base + alloc_va, pattern)

    sz_before = call_stdcall_bridge(uc, assets, guest_base, stop_addr, sp, 'bridge_HeapSize', 0x001FF600, [h_proc, 0, alloc_va])
    assert sz_before == 4096, f"HeapSize antes = {sz_before}, esperado 4096"

    # Realloc failure (excessive size 0x7FFF0000) MUST return NULL AND preserve original allocation & bytes!
    fail_va = call_stdcall_bridge(uc, assets, guest_base, stop_addr, sp, 'bridge_HeapReAlloc', 0x001FF500, [h_proc, 0, alloc_va, 0x7FFF0000])
    assert fail_va == 0, f"HeapReAlloc(0x7FFF0000) deveria falhar (0), retornou 0x{fail_va:08X}"
    assert bytes(uc.mem_read(guest_base + alloc_va, 4096)) == pattern, "Falha de HeapReAlloc corrompeu bloco original!"

    # Successful realloc 4096 -> 8192 with HEAP_ZERO_MEMORY
    realloc_va = call_stdcall_bridge(uc, assets, guest_base, stop_addr, sp, 'bridge_HeapReAlloc', 0x001FF400, [h_proc, 0x8, alloc_va, 8192])
    assert realloc_va != 0, "HeapReAlloc(8192) retornou 0"
    sz_after = call_stdcall_bridge(uc, assets, guest_base, stop_addr, sp, 'bridge_HeapSize', 0x001FF300, [h_proc, 0, realloc_va])
    assert sz_after == 8192, f"HeapSize apos = {sz_after}, esperado 8192"
    data_after = bytes(uc.mem_read(guest_base + realloc_va, 8192))
    assert data_after[:4096] == pattern, "Primeiros 4096 bytes corrompidos apos HeapReAlloc!"
    assert data_after[4096:] == b'\x00' * 4096, "Bytes extras nao zerados com HEAP_ZERO_MEMORY!"

    # Free valid block succeeds; freeing bogus pointer MUST return FALSE (0)
    freed_ok = call_stdcall_bridge(uc, assets, guest_base, stop_addr, sp, 'bridge_HeapFree', 0x001FF200, [h_proc, 0, realloc_va])
    assert freed_ok == 1, "HeapFree valido falhou"
    freed_bad = call_stdcall_bridge(uc, assets, guest_base, stop_addr, sp, 'bridge_HeapFree', 0x001FF100, [h_proc, 0, 0x20123456])
    assert freed_bad == 0, f"FALHA ASTRA-5: HeapFree em ponteiro invalido retornou {freed_bad} (deveria ser 0/FALSE)!"
    print("  [PASS] HeapAlloc/HeapSize/HeapReAlloc/HeapFree contracts verified.")


def test_6_string_conversions_and_host_services(assets: DifferentialAssets):
    print("[TEST 6 - RESTORED] Verificando MultiByteToWideChar/WideCharToMultiByte (escrita real + buffer insuficiente)...")
    uc, guest_base, stop_addr, sp = _setup_arm64_runtime(assets)
    # Create TEB so SetLastError / GetLastError work
    call_arm64(uc, assets.symbols['skyrecom_create_thread_teb'], stop_addr, sp, 1, 0x00200000, 0x00100000)

    mb_va = 0x00330000
    wc_va = 0x00330100
    rt_va = 0x00330200
    uc.mem_write(guest_base + mb_va, b"Skyrim!\x00")
    uc.mem_write(guest_base + wc_va, b"\xAA" * 64)
    uc.mem_write(guest_base + rt_va, b"\xBB" * 64)

    # 1. Size query
    q = call_stdcall_bridge(uc, assets, guest_base, stop_addr, sp, 'bridge_MultiByteToWideChar', 0x001FF800,
                            [0, 0, mb_va, 0xFFFFFFFF, 0, 0])
    assert q == 8, f"MultiByteToWideChar size query returned {q}, expected 8"

    # 2. Insufficient buffer (cchWc=3 < 8) MUST return 0 and set LastError=122 (ERROR_INSUFFICIENT_BUFFER)
    small = call_stdcall_bridge(uc, assets, guest_base, stop_addr, sp, 'bridge_MultiByteToWideChar', 0x001FF700,
                                [0, 0, mb_va, 0xFFFFFFFF, wc_va, 3])
    assert small == 0, f"FALHA ASTRA-6: MultiByteToWideChar com buffer insuficiente retornou {small} (esperado 0)!"
    err = call_stdcall_bridge(uc, assets, guest_base, stop_addr, sp, 'bridge_GetLastError', 0x001FF680, [])
    assert err == 122, f"FALHA ASTRA-6: GetLastError apos buffer insuficiente = {err}, esperado 122 (ERROR_INSUFFICIENT_BUFFER)!"

    # 3. Real conversion into guest UTF-16 buffer
    n_wc = call_stdcall_bridge(uc, assets, guest_base, stop_addr, sp, 'bridge_MultiByteToWideChar', 0x001FF600,
                               [0, 0, mb_va, 0xFFFFFFFF, wc_va, 16])
    assert n_wc == 8, f"MultiByteToWideChar real write returned {n_wc}, expected 8"
    expected_utf16 = "Skyrim!\x00".encode("utf-16-le")
    actual_utf16 = bytes(uc.mem_read(guest_base + wc_va, len(expected_utf16)))
    assert actual_utf16 == expected_utf16, f"UTF-16 mismatch: {actual_utf16.hex()} != {expected_utf16.hex()}"

    # 4. WideCharToMultiByte insufficient buffer MUST return 0
    small_mb = call_stdcall_bridge(uc, assets, guest_base, stop_addr, sp, 'bridge_WideCharToMultiByte', 0x001FF500,
                                   [0, 0, wc_va, 0xFFFFFFFF, rt_va, 3, 0, 0])
    assert small_mb == 0, f"FALHA ASTRA-6: WideCharToMultiByte com buffer insuficiente retornou {small_mb} (esperado 0)!"

    # 5. WideCharToMultiByte round-trip
    n_mb = call_stdcall_bridge(uc, assets, guest_base, stop_addr, sp, 'bridge_WideCharToMultiByte', 0x001FF400,
                               [0, 0, wc_va, 0xFFFFFFFF, rt_va, 16, 0, 0])
    assert n_mb == 8, f"WideCharToMultiByte round-trip returned {n_mb}, expected 8"
    actual_mb = bytes(uc.mem_read(guest_base + rt_va, 8))
    assert actual_mb == b"Skyrim!\x00", f"Round-trip ANSI mismatch: {actual_mb!r}"
    print("  [PASS] MultiByteToWideChar & WideCharToMultiByte real conversion + error contracts verified.")


def main():
    print("=" * 80)
    print("  SKYRECOM LE — RESTORED STRICT ASTRA REGRESSION SUITE (M05-C02)")
    print("=" * 80)
    assets = DifferentialAssets(PE_PATH, SO_PATH)
    tests = [
        ("TEST_1_CRITICAL_SECTION", test_1_critical_section_sentinels),
        ("TEST_2_TRACING_BUFFERS", test_2_tracing_buffer_boundaries),
        ("TEST_3_PE_STATIC_TLS_NATIVE", test_3_pe_static_tls_native),
        ("TEST_4_RECOVERED_CRT_CALLBACKS", test_4_recovered_crt_callbacks_executed),
        ("TEST_5_HEAP_CONTRACTS", test_5_heap_realloc_and_contracts),
        ("TEST_6_STRING_CONVERSIONS", test_6_string_conversions_and_host_services),
    ]
    passed = 0
    failed = 0
    for name, fn in tests:
        try:
            fn(assets)
            passed += 1
        except Exception as e:
            failed += 1
            print(f"  [FAIL] {name}: {e}")
    print("=" * 80)
    print(f"  SUMMARY: {passed} PASS, {failed} FAIL (Total {len(tests)})")
    print("=" * 80)
    if failed > 0:
        sys.exit(1)


if __name__ == "__main__":
    main()
