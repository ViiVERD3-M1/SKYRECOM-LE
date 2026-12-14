import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import os
import sys
import unicorn
from unicorn.arm64_const import *
from elftools.elf.elffile import ELFFile

SO_PATH = _os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'link', 'libTESV.so')

def main():
    uc = unicorn.Uc(unicorn.UC_ARCH_ARM64, unicorn.UC_MODE_ARM)
    SO_MAP_BASE = 0x00000000
    SO_MAP_SIZE = 0x08200000
    uc.mem_map(SO_MAP_BASE, SO_MAP_SIZE, unicorn.UC_PROT_ALL)

    with open(SO_PATH, "rb") as fp:
        elf = ELFFile(fp)
        for seg in elf.iter_segments():
            if seg['p_type'] == 'PT_LOAD':
                vaddr = SO_MAP_BASE + seg['p_vaddr']
                uc.mem_write(vaddr, seg.data())
        symtab = elf.get_section_by_name('.dynsym') or elf.get_section_by_name('.symtab')
        symbols = {sym.name: sym['st_value'] for sym in symtab.iter_symbols() if sym.name}
        rela_plt = elf.get_section_by_name('.rela.plt')

    # Setup Host Stack
    AARCH64_STACK_BASE = 0x7000000000
    AARCH64_STACK_SIZE = 0x0000800000
    uc.mem_map(AARCH64_STACK_BASE, AARCH64_STACK_SIZE, unicorn.UC_PROT_ALL)
    AARCH64_SP = AARCH64_STACK_BASE + AARCH64_STACK_SIZE - 0x1000

    # Setup Generic Return Stub
    STUB_ADDR = 0x00020000
    uc.mem_write(STUB_ADDR, b"\xc0\x03\x5f\xd6") # ret

    # Bind all 67 GOT entries to STUB_ADDR
    with open(SO_PATH, "rb") as fp:
        elf = ELFFile(fp)
        rela_plt = elf.get_section_by_name('.rela.plt')
        if rela_plt:
            for rel in rela_plt.iter_relocations():
                got_offset = rel['r_offset']
                uc.mem_write(got_offset, STUB_ADDR.to_bytes(8, 'little'))
            print(f"Bound {rela_plt.num_relocations()} GOT entries to stub at 0x{STUB_ADDR:08X}")

    STOP_ADDR = 0xDEAD0000
    uc.mem_map(STOP_ADDR & ~0xFFFF, 0x10000, unicorn.UC_PROT_ALL)
    uc.mem_write(STOP_ADDR, b'\x00\x00\x00\x00')

    try:
        uc.reg_write(UC_ARM64_REG_SP, AARCH64_SP)
        uc.reg_write(UC_ARM64_REG_X30, STOP_ADDR)
        uc.emu_start(symbols['skyrecom_win32_imports_init'], STOP_ADDR)
        print("skyrecom_win32_imports_init executed successfully!")
    except Exception as e:
        pc = uc.reg_read(UC_ARM64_REG_PC)
        print(f"Failed with {e} at PC=0x{pc:08X}")

if __name__ == "__main__":
    main()
