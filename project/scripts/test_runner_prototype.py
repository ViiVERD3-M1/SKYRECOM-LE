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
PE_PATH = _os.path.join(_SKYRECOM_WS, 'The Elder Scrolls V Skyrim - Legendary Edition', 'TESV.exe.unpacked.exe')

def main():
    print("=== TEST AARCH64 UNICORN RUNNER PROTOTYPE ===")
    uc = unicorn.Uc(unicorn.UC_ARCH_ARM64, unicorn.UC_MODE_ARM)
    print("Unicorn AArch64 initialized successfully.")

    # 1. Inspect SO segments and symbols
    with open(SO_PATH, "rb") as fp:
        elf = ELFFile(fp)
        print("Parsing ELF symbols...")
        symtab = elf.get_section_by_name('.dynsym') or elf.get_section_by_name('.symtab')
        symbols = {}
        for sym in symtab.iter_symbols():
            if sym.name:
                symbols[sym.name] = sym['st_value']

    ep_addr = symbols.get('sub_00F568A1')
    winmain_addr = symbols.get('sub_0069D1D0')
    crt_addr = symbols.get('sub_00F56723')
    cookie_addr = symbols.get('sub_00F690D5')
    intercept_addr = symbols.get('skyrecom_winmain_intercept')
    mem_base_addr = symbols.get('g_mem_base')

    print(f"sub_00F568A1 (EntryPoint): 0x{ep_addr:08X}")
    print(f"sub_00F690D5 (Cookie):     0x{cookie_addr:08X}")
    print(f"sub_00F56723 (CRT):        0x{crt_addr:08X}")
    print(f"sub_0069D1D0 (WinMain):    0x{winmain_addr:08X}")
    print(f"skyrecom_winmain_intercept:0x{intercept_addr:08X}")
    print(f"g_mem_base symbol:         0x{mem_base_addr:08X}")

if __name__ == "__main__":
    main()
