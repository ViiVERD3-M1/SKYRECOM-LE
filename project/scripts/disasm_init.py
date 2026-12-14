import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import capstone
from elftools.elf.elffile import ELFFile

SO_PATH = _os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'link', 'libTESV.so')

with open(SO_PATH, "rb") as fp:
    elf = ELFFile(fp)
    symtab = elf.get_section_by_name('.dynsym') or elf.get_section_by_name('.symtab')
    addr = None
    for sym in symtab.iter_symbols():
        if sym.name == 'skyrecom_win32_imports_init':
            addr = sym['st_value']
            break
    
    print(f"skyrecom_win32_imports_init at 0x{addr:08X}")
    for seg in elf.iter_segments():
        if seg['p_type'] == 'PT_LOAD' and seg['p_vaddr'] <= addr < seg['p_vaddr'] + seg['p_filesz']:
            offset = addr - seg['p_vaddr']
            data = seg.data()[offset:offset+128]
            cs = capstone.Cs(capstone.CS_ARCH_ARM64, capstone.CS_MODE_ARM)
            for ins in cs.disasm(data, addr):
                print(f"0x{ins.address:08X}: {ins.mnemonic} {ins.op_str}")
            break
