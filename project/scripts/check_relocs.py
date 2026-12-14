import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
from elftools.elf.elffile import ELFFile

with open(_os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'link', 'libTESV.so'), "rb") as fp:
    elf = ELFFile(fp)
    rel_dyn = elf.get_section_by_name('.rela.dyn')
    if rel_dyn:
        print(f"Found .rela.dyn with {rel_dyn.num_relocations()} relocations")
        for i, rel in enumerate(rel_dyn.iter_relocations()):
            if i < 10:
                print(f"  Reloc {i}: offset=0x{rel['r_offset']:X}, type={rel['r_info_type']}, addend={rel['r_addend']}")
    else:
        print("No .rela.dyn found")
