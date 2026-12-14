import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import capstone
import pefile

PE_PATH = _os.path.join(_SKYRECOM_WS, 'The Elder Scrolls V Skyrim - Legendary Edition', 'TESV.exe.unpacked.exe')

def main():
    pe = pefile.PE(PE_PATH, fast_load=True)
    img_base = pe.OPTIONAL_HEADER.ImageBase
    mapped = pe.get_memory_mapped_image()
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
    md.detail = True

    def disasm_func(va, count=30):
        print(f"\n--- Disassembly at 0x{va:08X} ---")
        offset = va - img_base
        for ins in list(md.disasm(mapped[offset:offset+256], va))[:count]:
            print(f"  0x{ins.address:08X}: {ins.mnemonic:<8} {ins.op_str}")

    # 1. 0x00F690D5 (__security_init_cookie)
    disasm_func(0x00F690D5, count=20)

    # 2. 0x00F56723 (__tmainCRTStartup)
    disasm_func(0x00F56723, count=45)

if __name__ == "__main__":
    main()
