import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
from elftools.elf.elffile import ELFFile

with open(_os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'link', 'libTESV.so'), "rb") as fp:
    elf = ELFFile(fp)
    symtab = elf.get_section_by_name('.dynsym') or elf.get_section_by_name('.symtab')
    names = ['g_eax', 'g_ebx', 'g_ecx', 'g_edx', 'g_esi', 'g_edi', 'g_ebp', 'g_esp', 'g_cur_func', 'g_mem_base', 'g_winmain_reached']
    for sym in symtab.iter_symbols():
        if sym.name in names:
            print(f"{sym.name:<20}: 0x{sym['st_value']:08X} (size {sym['st_size']})")
