import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
from elftools.elf.elffile import ELFFile

with open(_os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'link', 'libTESV.so'), "rb") as fp:
    elf = ELFFile(fp)
    rela_plt = elf.get_section_by_name('.rela.plt')
    dynsym = elf.get_section_by_name('.dynsym')
    if rela_plt:
        print(f"Found .rela.plt with {rela_plt.num_relocations()} relocations")
        for i, rel in enumerate(rela_plt.iter_relocations()):
            sym_idx = rel['r_info_sym']
            sym = dynsym.get_symbol(sym_idx)
            print(f"  GOT[0x{rel['r_offset']:08X}] -> {sym.name}")
