import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import os
import sys
import json
import time
import pefile
import unicorn
from unicorn.arm64_const import *
from elftools.elf.elffile import ELFFile

SO_PATH = _os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'link', 'libTESV.so')
PE_PATH = _os.path.join(_SKYRECOM_WS, 'The Elder Scrolls V Skyrim - Legendary Edition', 'TESV.exe.unpacked.exe')
OUT_SNAPSHOT_JSON = _os.path.join(_SKYRECOM_WS, 'project', 'audit', 'runtime', 'winmain_execution_snapshot.json')
OUT_REPORT_MD = _os.path.join(_SKYRECOM_WS, 'project', 'reports', 'MISSION-05-CONSOLIDATED-REPORT.md')
OUT_MANIFEST_JSON = _os.path.join(_SKYRECOM_WS, 'project', 'audit', 'mission_05_manifest.json')

def run_single_campaign(run_number, va_to_func, symbols, pe):
    print("=" * 80)
    print(f"    SKYRECOM LE — OPERAÇÃO WINMAIN: EXECUÇÃO CONTROLADA #{run_number} (ARM64)    ")
    print("=" * 80)

    t0 = time.time()
    uc = unicorn.Uc(unicorn.UC_ARCH_ARM64, unicorn.UC_MODE_ARM)

    # 1. Map libTESV.so (160 MB, 64KB aligned)
    SO_MAP_BASE = 0x00000000
    SO_MAP_SIZE = 0x0A000000
    uc.mem_map(SO_MAP_BASE, SO_MAP_SIZE, unicorn.UC_PROT_ALL)

    with open(SO_PATH, "rb") as fp:
        elf = ELFFile(fp)
        for seg in elf.iter_segments():
            if seg['p_type'] == 'PT_LOAD':
                vaddr = SO_MAP_BASE + seg['p_vaddr']
                uc.mem_write(vaddr, seg.data())
        rela_plt = elf.get_section_by_name('.rela.plt')
        got_relocs = [(rel['r_offset'], rel['r_info_sym']) for rel in rela_plt.iter_relocations()] if rela_plt else []
        dynsym = elf.get_section_by_name('.dynsym')
        got_names = {offset: dynsym.get_symbol(sym_idx).name for offset, sym_idx in got_relocs}

    # 2. Setup Host AArch64 Stack (8 MB at 0x7000000000)
    AARCH64_STACK_BASE = 0x7000000000
    AARCH64_STACK_SIZE = 0x0000800000
    uc.mem_map(AARCH64_STACK_BASE, AARCH64_STACK_SIZE, unicorn.UC_PROT_ALL)
    AARCH64_SP = AARCH64_STACK_BASE + AARCH64_STACK_SIZE - 0x1000

    # Host Heap Pool (256 MB at 0x7100000000)
    HOST_HEAP_BASE = 0x7100000000
    HOST_HEAP_SIZE = 0x10000000
    uc.mem_map(HOST_HEAP_BASE, HOST_HEAP_SIZE, unicorn.UC_PROT_ALL)
    host_heap_ptr = HOST_HEAP_BASE
    host_heap_blocks = {}

    # 3. Setup Host Execution Stubs
    STUB_GENERIC         = 0x00020000
    MEMSET_STUB          = 0x00021000
    MEMCPY_STUB          = 0x00022000
    RET_ZERO_STUB        = 0x00023000
    RET_ONE_STUB         = 0x00024000
    STRLEN_STUB          = 0x00025000
    MALLOC_STUB          = 0x00026000
    FREE_STUB            = 0x00027000
    REALLOC_STUB         = 0x00028000
    STRNCMP_STUB         = 0x00029000
    STRNCPY_STUB         = 0x0002A000
    FAIL_FAST_STUB       = 0x0002B000

    for s_addr in [STUB_GENERIC, MEMSET_STUB, MEMCPY_STUB,
                   STRLEN_STUB, MALLOC_STUB, FREE_STUB, REALLOC_STUB, STRNCMP_STUB,
                   STRNCPY_STUB, FAIL_FAST_STUB]:
        uc.mem_write(s_addr, b"\xc0\x03\x5f\xd6") # ret (hooked)

    uc.mem_write(RET_ZERO_STUB, b"\x00\x00\x80\xd2\xc0\x03\x5f\xd6") # mov x0, #0; ret
    uc.mem_write(RET_ONE_STUB,  b"\x20\x00\x80\xd2\xc0\x03\x5f\xd6") # mov x0, #1; ret

    ret_zero_syms = {
        'mprotect', 'madvise', 'mmap', 'munmap',
        'pthread_mutex_lock', 'pthread_mutex_unlock', 'pthread_mutex_init',
        'pthread_cond_init', 'pthread_cond_broadcast', 'pthread_cond_signal',
        'pthread_cond_wait', 'pthread_cond_timedwait',
        'pthread_key_delete', 'sched_yield',
        '__cxa_atexit', '__cxa_finalize', '__register_atfork',
        'snprintf', 'fprintf', 'printf', 'puts', 'putchar'
    }

    for got_offset, sym_name in got_names.items():
        if sym_name == 'memset':
            uc.mem_write(got_offset, MEMSET_STUB.to_bytes(8, 'little'))
        elif sym_name in ('memcpy', 'memmove'):
            uc.mem_write(got_offset, MEMCPY_STUB.to_bytes(8, 'little'))
        elif sym_name == 'strlen':
            uc.mem_write(got_offset, STRLEN_STUB.to_bytes(8, 'little'))
        elif sym_name == 'malloc':
            uc.mem_write(got_offset, MALLOC_STUB.to_bytes(8, 'little'))
        elif sym_name == 'free':
            uc.mem_write(got_offset, FREE_STUB.to_bytes(8, 'little'))
        elif sym_name == 'realloc':
            uc.mem_write(got_offset, REALLOC_STUB.to_bytes(8, 'little'))
        elif sym_name == 'strncmp':
            uc.mem_write(got_offset, STRNCMP_STUB.to_bytes(8, 'little'))
        elif sym_name == 'strncpy':
            uc.mem_write(got_offset, STRNCPY_STUB.to_bytes(8, 'little'))
        elif sym_name in ret_zero_syms:
            uc.mem_write(got_offset, RET_ZERO_STUB.to_bytes(8, 'little'))
        elif sym_name == 'pthread_self':
            uc.mem_write(got_offset, RET_ONE_STUB.to_bytes(8, 'little'))
        else:
            uc.mem_write(got_offset, FAIL_FAST_STUB.to_bytes(8, 'little'))

    STOP_ADDR = 0xDEAD0000
    uc.mem_map(STOP_ADDR & ~0xFFFF, 0x10000, unicorn.UC_PROT_ALL)
    uc.mem_write(STOP_ADDR, b'\x00\x00\x00\x00')

    # 4. Setup Guest 4GB Memory Space (NULL page 0x00000000..0x0000FFFF intentionally UNMAPPED)
    GUEST_BASE = 0x100000000 # 4 GB
    uc.mem_write(symbols['g_mem_base'], GUEST_BASE.to_bytes(8, 'little'))

    # Low Guest Region: 0x00010000 - 0x00400000 (Stack, TEB, TLS; NULL page unmapped!)
    uc.mem_map(GUEST_BASE + 0x00010000, 0x003F0000, unicorn.UC_PROT_READ | unicorn.UC_PROT_WRITE)

    # PE Image Region: 0x00400000 - 0x01E00000 (26 MB; loaded RW then protected per-section)
    PE_VADDR_START = 0x00400000
    PE_SIZE_ALIGNED = 0x01A00000
    uc.mem_map(GUEST_BASE + PE_VADDR_START, PE_SIZE_ALIGNED, unicorn.UC_PROT_READ | unicorn.UC_PROT_WRITE)

    # Guest Dynamic Heap Pool: 0x20000000 - 0x60000000 (1024 MB RW, non-executable)
    uc.mem_map(GUEST_BASE + 0x20000000, 0x40000000, unicorn.UC_PROT_READ | unicorn.UC_PROT_WRITE)

    # Load PE Sections into guest memory
    with open(PE_PATH, "rb") as fp:
        fp.seek(0)
        uc.mem_write(GUEST_BASE + PE_VADDR_START, fp.read(0x1000))
        for sec in pe.sections:
            sec_va = pe.OPTIONAL_HEADER.ImageBase + sec.VirtualAddress
            fp.seek(sec.PointerToRawData)
            sec_data = fp.read(sec.SizeOfRawData)
            uc.mem_write(GUEST_BASE + sec_va, sec_data)
            if sec.Misc_VirtualSize > sec.SizeOfRawData:
                bss_size = sec.Misc_VirtualSize - sec.SizeOfRawData
                uc.mem_write(GUEST_BASE + sec_va + sec.SizeOfRawData, b'\x00' * bss_size)

    # Bind all 266 IAT entries before applying read-only section protection on .rdata
    for entry in pe.DIRECTORY_ENTRY_IMPORT:
        for imp in entry.imports:
            uc.mem_write(GUEST_BASE + imp.address, imp.address.to_bytes(4, 'little'))

    # Enforce per-section PE memory protections (no blanket RWX)
    uc.mem_protect(GUEST_BASE + PE_VADDR_START, 0x1000, unicorn.UC_PROT_READ)
    for sec in pe.sections:
        sec_va = pe.OPTIONAL_HEADER.ImageBase + sec.VirtualAddress
        sec_sz = (max(sec.Misc_VirtualSize, sec.SizeOfRawData) + 0xFFF) & ~0xFFF
        is_w = bool(sec.Characteristics & 0x80000000)
        prot = unicorn.UC_PROT_READ | (unicorn.UC_PROT_WRITE if is_w else 0)
        uc.mem_protect(GUEST_BASE + sec_va, sec_sz, prot)

    # Setup TEB at 0x00180000
    TEB_VA = 0x00180000
    uc.mem_write(GUEST_BASE + TEB_VA + 0x00, (0xFFFFFFFF).to_bytes(4, 'little'))
    uc.mem_write(GUEST_BASE + TEB_VA + 0x04, (0x00200000).to_bytes(4, 'little')) # StackBase
    uc.mem_write(GUEST_BASE + TEB_VA + 0x08, (0x00100000).to_bytes(4, 'little')) # StackLimit
    uc.mem_write(GUEST_BASE + TEB_VA + 0x18, TEB_VA.to_bytes(4, 'little'))       # Self
    uc.mem_write(GUEST_BASE + TEB_VA + 0x20, (0x1337).to_bytes(4, 'little'))     # ProcessId
    uc.mem_write(GUEST_BASE + TEB_VA + 0x24, (1).to_bytes(4, 'little'))          # ThreadId

    # Clear TLS slots (0xE10..0xF10)
    uc.mem_write(GUEST_BASE + TEB_VA + 0xE10, b'\x00' * (64 * 4))

    # PE Static TLS Preparation (Astra Audit Compliance)
    TLS_TEMPLATE_VA = 0x00191000
    TLS_VECTOR_VA   = 0x00190000
    tls_template_data = uc.mem_read(GUEST_BASE + 0x01BC2000, 0x2600)
    uc.mem_write(GUEST_BASE + TLS_TEMPLATE_VA, bytes(tls_template_data))
    uc.mem_write(GUEST_BASE + TLS_VECTOR_VA, TLS_TEMPLATE_VA.to_bytes(4, 'little'))
    uc.mem_write(GUEST_BASE + TEB_VA + 0x2C, TLS_VECTOR_VA.to_bytes(4, 'little')) # ThreadLocalStoragePointer
    uc.mem_write(GUEST_BASE + 0x01BBEB54, (0).to_bytes(4, 'little'))             # AddressOfIndex = 0

    # Bind g_main_cpu_ctx offsets for G05 per-thread CPU context layout
    if "g_main_cpu_ctx" in symbols:
        _cb = symbols["g_main_cpu_ctx"]
        for _rk, _ro in (
            ("g_eax", 0x00), ("g_ecx", 0x04), ("g_edx", 0x08), ("g_ebx", 0x0C),
            ("g_esp", 0x10), ("g_ebp", 0x14), ("g_esi", 0x18), ("g_edi", 0x1C),
            ("g_flag_k", 0x20), ("g_flag_a", 0x24), ("g_flag_b", 0x28), ("g_flag_cf", 0x2C),
            ("g_fs_base", 0x30), ("g_gs_base", 0x34), ("g_cur_func", 0x38), ("g_backedges", 0x3C),
        ):
            symbols[_rk] = _cb + _ro

    # Write g_fs_base into libTESV.so
    uc.mem_write(symbols['g_fs_base'], TEB_VA.to_bytes(4, 'little'))

    # Setup Guest Stack
    INIT_ESP = 0x001FFFF0
    uc.mem_write(GUEST_BASE + INIT_ESP, (0xDEADBEEF).to_bytes(4, 'little'))
    uc.mem_write(symbols['g_esp'], INIT_ESP.to_bytes(4, 'little'))
    for reg in ['g_eax', 'g_ebx', 'g_ecx', 'g_edx', 'g_esi', 'g_edi', 'g_ebp']:
        uc.mem_write(symbols[reg], (0).to_bytes(4, 'little'))
    uc.mem_write(symbols['g_cur_func'], (0x00F568A1).to_bytes(4, 'little'))

    # 5. Initialize Native AOT Dispatcher & Win32 Import Subsystem (ZERO Python dispatch!)
    uc.reg_write(UC_ARM64_REG_SP, AARCH64_SP)
    uc.reg_write(UC_ARM64_REG_X30, STOP_ADDR)
    uc.emu_start(symbols['skyrecom_dispatcher_init'], STOP_ADDR)
    uc.reg_write(UC_ARM64_REG_SP, AARCH64_SP)
    uc.reg_write(UC_ARM64_REG_X30, STOP_ADDR)
    uc.emu_start(symbols['skyrecom_win32_imports_init'], STOP_ADDR)

    # 7. Execution Tracking and Fail-Fast Trap Hooks (native C dispatcher handles all lookups)
    WINMAIN_ADDR = symbols['sub_0069D1D0']
    ENTRYPOINT_ADDR = symbols['sub_00F568A1']
    COOKIE_ADDR = symbols['sub_00F690D5']
    CRT_STARTUP_ADDR = symbols['sub_00F56723']

    milestones = []
    snapshot = {}
    reached_winmain = False
    fatal_error = {"triggered": False, "message": None}

    def on_memset(uc, address, size, user_data):
        dst = uc.reg_read(UC_ARM64_REG_X0)
        val = uc.reg_read(UC_ARM64_REG_X1) & 0xFF
        cnt = int(uc.reg_read(UC_ARM64_REG_X2) & 0xFFFFFFFF)
        if cnt > 0:
            uc.mem_write(dst, bytes([val]) * cnt)
        lr = uc.reg_read(UC_ARM64_REG_X30)
        uc.reg_write(UC_ARM64_REG_PC, lr)

    def on_memcpy(uc, address, size, user_data):
        dst = uc.reg_read(UC_ARM64_REG_X0)
        src = uc.reg_read(UC_ARM64_REG_X1)
        cnt = int(uc.reg_read(UC_ARM64_REG_X2) & 0xFFFFFFFF)
        if cnt > 0:
            data = bytes(uc.mem_read(src, cnt))
            uc.mem_write(dst, data)
        lr = uc.reg_read(UC_ARM64_REG_X30)
        uc.reg_write(UC_ARM64_REG_PC, lr)

    def on_fatal_unresolved(uc, address, size, user_data):
        target_va = int(uc.reg_read(UC_ARM64_REG_W0))
        caller_va = int(uc.reg_read(UC_ARM64_REG_W1))
        fatal_error["triggered"] = True
        fatal_error["message"] = f"Native AOT fail-fast: unresolved target 0x{target_va:08X} from caller 0x{caller_va:08X}"
        print(f"\n[FATAL FAIL-FAST] {fatal_error['message']}")
        uc.emu_stop()

    def on_strlen(uc, address, size, user_data):
        str_ptr = uc.reg_read(UC_ARM64_REG_X0)
        cnt = 0
        while True:
            b = uc.mem_read(str_ptr + cnt, 1)[0]
            if b == 0:
                break
            cnt += 1
        uc.reg_write(UC_ARM64_REG_X0, cnt)
        lr = uc.reg_read(UC_ARM64_REG_X30)
        uc.reg_write(UC_ARM64_REG_PC, lr)

    def on_malloc(uc, address, size, user_data):
        nonlocal host_heap_ptr
        req_size = uc.reg_read(UC_ARM64_REG_X0)
        alloc_size = (req_size + 15) & ~15
        if alloc_size == 0:
            alloc_size = 16
        ptr = host_heap_ptr
        host_heap_ptr += alloc_size
        host_heap_blocks[ptr] = req_size
        uc.reg_write(UC_ARM64_REG_X0, ptr)
        lr = uc.reg_read(UC_ARM64_REG_X30)
        uc.reg_write(UC_ARM64_REG_PC, lr)

    def on_free(uc, address, size, user_data):
        ptr = uc.reg_read(UC_ARM64_REG_X0)
        host_heap_blocks.pop(ptr, None)
        lr = uc.reg_read(UC_ARM64_REG_X30)
        uc.reg_write(UC_ARM64_REG_PC, lr)

    def on_realloc(uc, address, size, user_data):
        nonlocal host_heap_ptr
        ptr = uc.reg_read(UC_ARM64_REG_X0)
        new_size = uc.reg_read(UC_ARM64_REG_X1)
        if ptr == 0:
            alloc_size = (new_size + 15) & ~15
            if alloc_size == 0:
                alloc_size = 16
            new_ptr = host_heap_ptr
            host_heap_ptr += alloc_size
            host_heap_blocks[new_ptr] = new_size
            uc.reg_write(UC_ARM64_REG_X0, new_ptr)
        elif new_size == 0:
            host_heap_blocks.pop(ptr, None)
            uc.reg_write(UC_ARM64_REG_X0, 0)
        else:
            old_size = host_heap_blocks.get(ptr, 0)
            alloc_size = (new_size + 15) & ~15
            new_ptr = host_heap_ptr
            host_heap_ptr += alloc_size
            copy_len = min(old_size, new_size)
            if copy_len > 0:
                data = uc.mem_read(ptr, copy_len)
                uc.mem_write(new_ptr, bytes(data))
            host_heap_blocks.pop(ptr, None)
            host_heap_blocks[new_ptr] = new_size
            uc.reg_write(UC_ARM64_REG_X0, new_ptr)
        lr = uc.reg_read(UC_ARM64_REG_X30)
        uc.reg_write(UC_ARM64_REG_PC, lr)

    def on_strncmp(uc, address, size, user_data):
        s1 = uc.reg_read(UC_ARM64_REG_X0)
        s2 = uc.reg_read(UC_ARM64_REG_X1)
        n = uc.reg_read(UC_ARM64_REG_X2)
        diff = 0
        for i in range(n):
            b1 = uc.mem_read(s1 + i, 1)[0]
            b2 = uc.mem_read(s2 + i, 1)[0]
            if b1 != b2:
                diff = b1 - b2
                break
            if b1 == 0:
                break
        uc.reg_write(UC_ARM64_REG_X0, diff & 0xFFFFFFFF)
        lr = uc.reg_read(UC_ARM64_REG_X30)
        uc.reg_write(UC_ARM64_REG_PC, lr)

    def on_strncpy(uc, address, size, user_data):
        dst = uc.reg_read(UC_ARM64_REG_X0)
        src = uc.reg_read(UC_ARM64_REG_X1)
        n = uc.reg_read(UC_ARM64_REG_X2)
        null_seen = False
        for i in range(n):
            if not null_seen:
                b = uc.mem_read(src + i, 1)[0]
                uc.mem_write(dst + i, bytes([b]))
                if b == 0:
                    null_seen = True
            else:
                uc.mem_write(dst + i, b'\x00')
        uc.reg_write(UC_ARM64_REG_X0, dst)
        lr = uc.reg_read(UC_ARM64_REG_X30)
        uc.reg_write(UC_ARM64_REG_PC, lr)

    def on_fail_fast(uc, address, size, user_data):
        pc = uc.reg_read(UC_ARM64_REG_PC)
        lr = uc.reg_read(UC_ARM64_REG_X30)
        fatal_error["triggered"] = True
        fatal_error["message"] = f"Unimplemented host PLT function invoked! PC=0x{pc:08X}, LR=0x{lr:08X}"
        print(f"\n[FATAL FAIL-FAST] {fatal_error['message']}")
        uc.emu_stop()

    def on_entrypoint(uc, address, size, user_data):
        if 'M1_ENTRYPOINT' not in milestones:
            milestones.append('M1_ENTRYPOINT')
            print("  [MILESTONE 1] PE EntryPoint (sub_00F568A1 / 0x00F568A1) alcancado.")

    def on_cookie(uc, address, size, user_data):
        if 'M2_COOKIE_INIT' not in milestones:
            milestones.append('M2_COOKIE_INIT')
            print("  [MILESTONE 2] __security_init_cookie (sub_00F690D5 / 0x00F690D5) alcancado.")

    def on_crt_startup(uc, address, size, user_data):
        if 'M3_CRT_STARTUP' not in milestones:
            milestones.append('M3_CRT_STARTUP')
            print("  [MILESTONE 3] __tmainCRTStartup (sub_00F56723 / 0x00F56723) alcancado via tail dispatch.")

    def on_initterm(uc, address, size, user_data):
        eax = int.from_bytes(uc.mem_read(symbols['g_eax'], 4), 'little')
        esp = int.from_bytes(uc.mem_read(symbols['g_esp'], 4), 'little')
        ebp = int.from_bytes(uc.mem_read(symbols['g_ebp'], 4), 'little')
        arg_end = int.from_bytes(uc.mem_read(GUEST_BASE + esp + 4, 4), 'little')
        ret_addr = int.from_bytes(uc.mem_read(GUEST_BASE + esp, 4), 'little')
        print(f"\n[ENTER _initterm (sub_00F5895D)]")
        print(f"  start (eax) = 0x{eax:08X}")
        print(f"  end ([esp+4]) = 0x{arg_end:08X}")
        print(f"  ret_addr = 0x{ret_addr:08X}, esp = 0x{esp:08X}, ebp = 0x{ebp:08X}")
        if eax < arg_end and arg_end - eax < 0x20000:
            count = (arg_end - eax) // 4
            print(f"  Iterating {count} function pointers:")
            for i in range(min(count, 15)):
                fn_ptr = int.from_bytes(uc.mem_read(GUEST_BASE + eax + i * 4, 4), 'little')
                print(f"    [{i}] @ 0x{eax + i * 4:08X} = 0x{fn_ptr:08X}")
            if count > 15:
                print(f"    ... and {count - 15} more")

    INITTERM_ADDR = symbols['sub_00F5895D']
    uc.hook_add(unicorn.UC_HOOK_CODE, on_initterm, begin=INITTERM_ADDR, end=INITTERM_ADDR)

    def on_initterm_e(uc, address, size, user_data):
        esp = int.from_bytes(uc.mem_read(symbols['g_esp'], 4), 'little')
        start = int.from_bytes(uc.mem_read(GUEST_BASE + esp + 4, 4), 'little')
        end = int.from_bytes(uc.mem_read(GUEST_BASE + esp + 8, 4), 'little')
        print(f"\n[ENTER _initterm_e (sub_00F5897A)] start=0x{start:08X}, end=0x{end:08X}")
        count = (end - start) // 4
        for i in range(count):
            fn_ptr = int.from_bytes(uc.mem_read(GUEST_BASE + start + i * 4, 4), 'little')
            print(f"  [{i}] @ 0x{start + i * 4:08X} = 0x{fn_ptr:08X}")

    if 'sub_00F5897A' in symbols:
        uc.hook_add(unicorn.UC_HOOK_CODE, on_initterm_e, begin=symbols['sub_00F5897A'], end=symbols['sub_00F5897A'])

    def on_amsg_exit(uc, address, size, user_data):
        esp = int.from_bytes(uc.mem_read(symbols['g_esp'], 4), 'little')
        ret_addr = int.from_bytes(uc.mem_read(GUEST_BASE + esp, 4), 'little')
        rterrnum = int.from_bytes(uc.mem_read(GUEST_BASE + esp + 4, 4), 'little')
        cur_fn = int.from_bytes(uc.mem_read(symbols['g_cur_func'], 4), 'little')
        print("\n" + "!" * 80)
        print(f"  [ENTER _amsg_exit (sub_00F5D36D)]")
        print(f"    Caller Return Address: 0x{ret_addr:08X} (in func 0x{cur_func:08X})")
        print(f"    Runtime Error Code: {rterrnum} (0x{rterrnum:X})")
        print("!" * 80 + "\n")
        esp = int.from_bytes(uc.mem_read(symbols['g_esp'], 4), 'little')
        ret_addr = int.from_bytes(uc.mem_read(GUEST_BASE + esp, 4), 'little')
        rterrnum = int.from_bytes(uc.mem_read(GUEST_BASE + esp + 4, 4), 'little')
        cur_func = int.from_bytes(uc.mem_read(symbols['g_cur_func'], 4), 'little')
        print("\n" + "!" * 80)
        print(f"  [ENTER _amsg_exit (sub_00F5D36D)]")
        print(f"    Caller Return Address: 0x{ret_addr:08X} (in func 0x{cur_func:08X})")
        print(f"    Runtime Error Code: {rterrnum} (0x{rterrnum:X})")
        print("!" * 80 + "\n")

    uc.hook_add(unicorn.UC_HOOK_CODE, on_amsg_exit, begin=symbols['sub_00F5D36D'], end=symbols['sub_00F5D36D'])

    def on_winmain(uc, address, size, user_data):
        nonlocal snapshot, reached_winmain
        reached_winmain = True
        milestones.append('M4_WINMAIN')
        print("\n" + "=" * 80)
        print("  >>> [SUCESSO] ENTRADA DA WINMAIN (sub_0069D1D0 / 0x0069D1D0) ALCANCADA! <<<")
        print("=" * 80)

        eax = int.from_bytes(uc.mem_read(symbols['g_eax'], 4), 'little')
        ebx = int.from_bytes(uc.mem_read(symbols['g_ebx'], 4), 'little')
        ecx = int.from_bytes(uc.mem_read(symbols['g_ecx'], 4), 'little')
        edx = int.from_bytes(uc.mem_read(symbols['g_edx'], 4), 'little')
        esi = int.from_bytes(uc.mem_read(symbols['g_esi'], 4), 'little')
        edi = int.from_bytes(uc.mem_read(symbols['g_edi'], 4), 'little')
        ebp = int.from_bytes(uc.mem_read(symbols['g_ebp'], 4), 'little')
        esp = int.from_bytes(uc.mem_read(symbols['g_esp'], 4), 'little')

        # Read stack arguments
        ret_addr       = int.from_bytes(uc.mem_read(GUEST_BASE + esp, 4), 'little')
        hInstance      = int.from_bytes(uc.mem_read(GUEST_BASE + esp + 4, 4), 'little')
        hPrevInstance  = int.from_bytes(uc.mem_read(GUEST_BASE + esp + 8, 4), 'little')
        lpCmdLine_ptr  = int.from_bytes(uc.mem_read(GUEST_BASE + esp + 12, 4), 'little')
        nCmdShow       = int.from_bytes(uc.mem_read(GUEST_BASE + esp + 16, 4), 'little')

        cmdline_str = ""
        if lpCmdLine_ptr != 0:
            try:
                raw_str = uc.mem_read(GUEST_BASE + lpCmdLine_ptr, 128)
                zero_idx = raw_str.find(b'\x00')
                cmdline_str = raw_str[:zero_idx].decode('latin1', errors='replace') if zero_idx != -1 else ""
            except Exception:
                cmdline_str = "<unreadable>"

        snapshot = {
            "run_number": run_number,
            "timestamp": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
            "target_reached": "WinMain (0x0069D1D0)",
            "guest_registers": {
                "EAX": f"0x{eax:08X}",
                "EBX": f"0x{ebx:08X}",
                "ECX": f"0x{ecx:08X}",
                "EDX": f"0x{edx:08X}",
                "ESI": f"0x{esi:08X}",
                "EDI": f"0x{edi:08X}",
                "EBP": f"0x{ebp:08X}",
                "ESP": f"0x{esp:08X}"
            },
            "winmain_arguments": {
                "return_address": f"0x{ret_addr:08X}",
                "hInstance": f"0x{hInstance:08X}",
                "hPrevInstance": f"0x{hPrevInstance:08X}",
                "lpCmdLine_ptr": f"0x{lpCmdLine_ptr:08X}",
                "lpCmdLine_content": cmdline_str,
                "nCmdShow": nCmdShow
            },
            "milestones_achieved": milestones
        }

        print(f"  Registradores Guest na Entrada da WinMain:")
        print(f"    EAX: 0x{eax:08X}   EBX: 0x{ebx:08X}   ECX: 0x{ecx:08X}   EDX: 0x{edx:08X}")
        print(f"    ESI: 0x{esi:08X}   EDI: 0x{edi:08X}   EBP: 0x{ebp:08X}   ESP: 0x{esp:08X}")
        print(f"\n  Argumentos da WinMain na Pilha Guest:")
        print(f"    RetAddr:       0x{ret_addr:08X}")
        print(f"    hInstance:     0x{hInstance:08X} (Base do Modulo PE)")
        print(f"    hPrevInstance: 0x{hPrevInstance:08X}")
        print(f"    lpCmdLine:     0x{lpCmdLine_ptr:08X} ('{cmdline_str}')")
        print(f"    nCmdShow:      {nCmdShow} (SW_SHOWDEFAULT / SW_SHOWNORMAL)")
        print("\n  [INTERRUPCAO DE CONTROLE] Execucao pausada estritamente na entrada da WinMain.")
        print("  Conforme limites expressos da Missao 05: Gameplay e graficos estao proibidos.")
        
        # Stop emulation immediately
        uc.emu_stop()

    def on_ret_zero(uc, address, size, user_data):
        uc.reg_write(UC_ARM64_REG_X0, 0)
    def on_ret_one(uc, address, size, user_data):
        uc.reg_write(UC_ARM64_REG_X0, 1)

    uc.hook_add(unicorn.UC_HOOK_CODE, on_ret_zero, begin=RET_ZERO_STUB, end=RET_ZERO_STUB)
    uc.hook_add(unicorn.UC_HOOK_CODE, on_ret_one, begin=RET_ONE_STUB, end=RET_ONE_STUB)
    uc.hook_add(unicorn.UC_HOOK_CODE, on_memset, begin=MEMSET_STUB, end=MEMSET_STUB)
    uc.hook_add(unicorn.UC_HOOK_CODE, on_memcpy, begin=MEMCPY_STUB, end=MEMCPY_STUB)
    uc.hook_add(unicorn.UC_HOOK_CODE, on_strlen, begin=STRLEN_STUB, end=STRLEN_STUB)
    uc.hook_add(unicorn.UC_HOOK_CODE, on_malloc, begin=MALLOC_STUB, end=MALLOC_STUB)
    uc.hook_add(unicorn.UC_HOOK_CODE, on_free, begin=FREE_STUB, end=FREE_STUB)
    uc.hook_add(unicorn.UC_HOOK_CODE, on_realloc, begin=REALLOC_STUB, end=REALLOC_STUB)
    uc.hook_add(unicorn.UC_HOOK_CODE, on_strncmp, begin=STRNCMP_STUB, end=STRNCMP_STUB)
    uc.hook_add(unicorn.UC_HOOK_CODE, on_strncpy, begin=STRNCPY_STUB, end=STRNCPY_STUB)
    uc.hook_add(unicorn.UC_HOOK_CODE, on_fail_fast, begin=FAIL_FAST_STUB, end=FAIL_FAST_STUB)

    if 'skyrecom_fatal_unresolved_target' in symbols:
        fatal_addr = symbols['skyrecom_fatal_unresolved_target']
        uc.hook_add(unicorn.UC_HOOK_CODE, on_fatal_unresolved, begin=fatal_addr, end=fatal_addr)
    uc.hook_add(unicorn.UC_HOOK_CODE, on_entrypoint, begin=ENTRYPOINT_ADDR, end=ENTRYPOINT_ADDR)
    uc.hook_add(unicorn.UC_HOOK_CODE, on_cookie, begin=COOKIE_ADDR, end=COOKIE_ADDR)
    uc.hook_add(unicorn.UC_HOOK_CODE, on_crt_startup, begin=CRT_STARTUP_ADDR, end=CRT_STARTUP_ADDR)
    uc.hook_add(unicorn.UC_HOOK_CODE, on_winmain, begin=WINMAIN_ADDR, end=WINMAIN_ADDR)

    # 8. Start Execution at PE EntryPoint (sub_00F568A1)
    print("\nIniciando execucao em sub_00F568A1 (PE EntryPoint)...")
    uc.reg_write(UC_ARM64_REG_SP, AARCH64_SP)
    uc.reg_write(UC_ARM64_REG_X30, STOP_ADDR)

    def on_unmapped_access(uc, access, address, size, value, user_data):
        pc = uc.reg_read(UC_ARM64_REG_PC)
        lr = uc.reg_read(UC_ARM64_REG_X30)
        x8 = uc.reg_read(UC_ARM64_REG_X8)
        w10 = uc.reg_read(UC_ARM64_REG_W10)
        cur_func = int.from_bytes(uc.mem_read(symbols['g_cur_func'], 4), 'little')
        cur_esp = int.from_bytes(uc.mem_read(symbols['g_esp'], 4), 'little')
        access_type = "READ" if access == unicorn.UC_MEM_READ_UNMAPPED else ("WRITE" if access == unicorn.UC_MEM_WRITE_UNMAPPED else "FETCH")
        print(f"\n[STRICT UNMAPPED ACCESS VIOLATION] Type: {access_type}, Address: 0x{address:016X}, Size: {size}")
        print(f"  PC: 0x{pc:08X}, LR: 0x{lr:08X}, cur_func: 0x{cur_func:08X}, esp: 0x{cur_esp:08X}")
        print(f"  X8 (mem_base?): 0x{x8:016X}, W10: 0x{w10:08X}")
        for r in range(16):
            val = uc.reg_read(UC_ARM64_REG_X0 + r)
            print(f"  X{r:02d}: 0x{val:016X}", end="\n" if r % 4 == 3 else "  ")
        return False
        print(f"  PC: 0x{pc:08X}, LR: 0x{lr:08X}, cur_func: 0x{cur_func:08X}, esp: 0x{cur_esp:08X}")
        print(f"  X8 (mem_base?): 0x{x8:016X}, W10: 0x{w10:08X}")
        for r in range(16):
            val = uc.reg_read(UC_ARM64_REG_X0 + r)
            print(f"  X{r:02d}: 0x{val:016X}", end="\n" if r % 4 == 3 else "  ")
        return False

    uc.hook_add(unicorn.UC_HOOK_MEM_READ_UNMAPPED | unicorn.UC_HOOK_MEM_WRITE_UNMAPPED | unicorn.UC_HOOK_MEM_FETCH_UNMAPPED, on_unmapped_access)

    try:
        uc.emu_start(ENTRYPOINT_ADDR, STOP_ADDR, timeout=0)
    except Exception as e:
        if fatal_error["triggered"]:
            raise RuntimeError(f"Execucao #{run_number} abortada por FAIL-FAST: {fatal_error['message']}") from e
        if not reached_winmain:
            pc = uc.reg_read(UC_ARM64_REG_PC)
            lr = uc.reg_read(UC_ARM64_REG_X30)
            sp = uc.reg_read(UC_ARM64_REG_SP)
            cur_func = int.from_bytes(uc.mem_read(symbols['g_cur_func'], 4), 'little')
            cur_esp = int.from_bytes(uc.mem_read(symbols['g_esp'], 4), 'little')
            print(f"\n[ERRO] Emulacao abortada com {e} em PC=0x{pc:08X}, LR=0x{lr:08X}, SP=0x{sp:016X}")
            print(f"       g_cur_func=0x{cur_func:08X}, g_esp=0x{cur_esp:08X}")
            raise

    if fatal_error["triggered"]:
        raise RuntimeError(f"Execucao #{run_number} abortada por FAIL-FAST: {fatal_error['message']}")

    if not reached_winmain:
        pc = uc.reg_read(UC_ARM64_REG_PC)
        cur_func = int.from_bytes(uc.mem_read(symbols['g_cur_func'], 4), 'little')
        cur_esp = int.from_bytes(uc.mem_read(symbols['g_esp'], 4), 'little')
        raise RuntimeError(f"Execucao #{run_number} nao alcancou WinMain! PC=0x{pc:08X}, cur_func=0x{cur_func:08X}, esp=0x{cur_esp:08X}")

    elapsed = time.time() - t0
    print(f"Execucao #{run_number} concluida com sucesso em {elapsed:.2f}s.\n")
    return snapshot

def main():
    print("=" * 80)
    print("       SKYRECOM LE — MISSAO 05: OPERACAO WINMAIN (AOT EXECUTION)")
    print("=" * 80)

    # 1. Parse symbols and functions
    print("\n[FASE 1] Extraindo simbolos e funcoes guest de libTESV.so...")
    symbols = {}
    with open(SO_PATH, "rb") as fp:
        elf = ELFFile(fp)
        for s_name in ('.dynsym', '.symtab'):
            sec = elf.get_section_by_name(s_name)
            if sec:
                for sym in sec.iter_symbols():
                    if sym.name:
                        symbols[sym.name] = sym['st_value']

    va_to_func = {}
    for name, val in symbols.items():
        if name.startswith('sub_') and len(name) == 12:
            try:
                va = int(name[4:], 16)
                va_to_func[va] = val
            except ValueError:
                pass
    print(f"  Simbolos carregados: {len(symbols):,} | Funcoes guest indexadas: {len(va_to_func):,}")

    pe = pefile.PE(PE_PATH, fast_load=True)
    pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_IMPORT']])

    # 2. Triple Independent Execution Verification
    runs_snapshots = []
    for r in range(1, 4):
        snap = run_single_campaign(r, va_to_func, symbols, pe)
        runs_snapshots.append(snap)

    # 3. Verify Deterministic Register and Argument Reproducibility
    print("=" * 80)
    print("       VERIFICACAO DE DETERMINISMO E REPRODUTIBILIDADE BIT-A-BIT")
    print("=" * 80)
    ref_snap = runs_snapshots[0]
    all_identical = True
    for idx, snap in enumerate(runs_snapshots[1:], start=2):
        regs_match = (snap["guest_registers"] == ref_snap["guest_registers"])
        args_match = (snap["winmain_arguments"] == ref_snap["winmain_arguments"])
        m_match    = (snap["milestones_achieved"] == ref_snap["milestones_achieved"])
        if regs_match and args_match and m_match:
            print(f"  [PASS] Execucao #{idx} identica bit-a-bit a Execucao #1!")
        else:
            print(f"  [FAIL] Divergencia detectada entre Execucao #{idx} e Execucao #1!")
            all_identical = False

    if not all_identical:
        print("\nERRO CRITICO: Execucoes nao sao reproduziveis bit-a-bit!")
        sys.exit(1)
    else:
        print("\n>>> DETERMINISMO PERFEITO CONFIRMADO NAS 3 EXECUCOES INDEPENDENTES! <<<\n")

    # 4. Save Final Snapshot Artifact
    os.makedirs(os.path.dirname(OUT_SNAPSHOT_JSON), exist_ok=True)
    with open(OUT_SNAPSHOT_JSON, "w", encoding="utf-8") as f:
        json.dump({
            "project": "SKYRECOM LE",
            "mission": "MISSAO 05 — OPERACAO WINMAIN",
            "verification_status": "CERTIFIED_PASS",
            "triple_execution_verified": True,
            "deterministic_reproducibility": "BIT_EXACT",
            "runs": runs_snapshots
        }, f, indent=2)
    print(f"Snapshot de execucao salvo em: {OUT_SNAPSHOT_JSON}")

    # 5. Save Manifest
    os.makedirs(os.path.dirname(OUT_MANIFEST_JSON), exist_ok=True)
    with open(OUT_MANIFEST_JSON, "w", encoding="utf-8") as f:
        json.dump({
            "mission": "05",
            "status": "COMPLETED",
            "target": "WinMain (0x0069D1D0)",
            "libTESV_so_bytes": os.path.getsize(SO_PATH),
            "guest_functions_count": len(va_to_func),
            "execution_verified_runs": 3,
            "deterministic_match": True,
            "timestamp": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())
        }, f, indent=2)
    print(f"Manifest da Missao 05 salvo em: {OUT_MANIFEST_JSON}")

if __name__ == "__main__":
    main()
