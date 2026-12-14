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
    print("=== TESTING UNICORN SO LOADING ===")
    uc = unicorn.Uc(unicorn.UC_ARCH_ARM64, unicorn.UC_MODE_ARM)
    
    SO_BASE = 0x10000000 # 256 MB base
    TOTAL_SIZE = 0x08200000 # 130 MB (aligned to 64KB)
    
    print(f"Mapping SO at 0x{SO_BASE:08X} (size 0x{TOTAL_SIZE:08X})...")
    uc.mem_map(SO_BASE, TOTAL_SIZE, unicorn.UC_PROT_ALL)
    
    with open(SO_PATH, "rb") as fp:
        elf = ELFFile(fp)
        for seg in elf.iter_segments():
            if seg['p_type'] == 'PT_LOAD':
                vaddr = SO_BASE + seg['p_vaddr']
                data = seg.data()
                print(f"Writing segment to 0x{vaddr:08X} ({len(data):,} bytes)...")
                uc.mem_write(vaddr, data)
                
    print("SO mapped and loaded successfully!")

if __name__ == "__main__":
    main()
