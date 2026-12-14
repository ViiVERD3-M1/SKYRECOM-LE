import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import capstone
import pefile

pe = pefile.PE(_os.path.join(_SKYRECOM_WS, 'The Elder Scrolls V Skyrim - Legendary Edition', 'TESV.exe.unpacked.exe'), fast_load=True)
mapped = pe.get_memory_mapped_image()
base = pe.OPTIONAL_HEADER.ImageBase
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)

for va in [0x00402E30, 0x00402F10]:
    print(f"\nDisassembly of 0x{va:08X}:")
    offset = va - base
    for ins in md.disasm(mapped[offset:offset+32], va):
        print(f"  0x{ins.address:08X}: {ins.mnemonic} {ins.op_str}")
