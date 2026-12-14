import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import os
from elftools.elf.elffile import ELFFile

MASS_DIR = _os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'objects', 'mass')
target = "sub_00F56723"

found = False
for f in os.listdir(MASS_DIR):
    if f.endswith(".o"):
        with open(os.path.join(MASS_DIR, f), "rb") as fp:
            elf = ELFFile(fp)
            symtab = elf.get_section_by_name('.symtab')
            if symtab:
                s = symtab.get_symbol_by_name(target)
                if s and s[0]['st_shndx'] != 'SHN_UNDEF':
                    print(f"Target {target} defined in: {f} (size {s[0]['st_size']} bytes)")
                    found = True
                    break
if not found:
    print(f"Target {target} NOT FOUND in objects!")
