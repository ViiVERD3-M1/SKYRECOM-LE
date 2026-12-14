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

    offset = 0x00F567B4 - img_base
    print("--- Disassembly from 0x00F567B4 onwards (finding WinMain call) ---")
    insns = list(md.disasm(mapped[offset:offset+512], 0x00F567B4))
    for ins in insns:
        call_str = ""
        if ins.mnemonic == 'call':
            call_str = f" <--- FUNCTION CALL to {ins.op_str}"
        print(f"  0x{ins.address:08X}: {ins.mnemonic:<8} {ins.op_str}{call_str}")
        if "exit" in ins.op_str or ins.mnemonic == 'ret':
            # keep printing a bit more
            pass

if __name__ == "__main__":
    main()
