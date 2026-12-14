import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
from elftools.elf.elffile import ELFFile

with open(_os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'link', 'libTESV.so'), "rb") as fp:
    elf = ELFFile(fp)
    for seg in elf.iter_segments():
        if seg['p_type'] == 'PT_LOAD':
            print(f"LOAD: vaddr=0x{seg['p_vaddr']:08X}, filesz=0x{seg['p_filesz']:08X}, memsz=0x{seg['p_memsz']:08X}, align=0x{seg['p_align']:X}, flags={seg['p_flags']}")
