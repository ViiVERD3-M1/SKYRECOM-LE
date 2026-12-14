import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import capstone
from elftools.elf.elffile import ELFFile

SO_PATH = _os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'link', 'libTESV.so')
PC = 0x07725078

with open(SO_PATH, "rb") as fp:
    elf = ELFFile(fp)
    symtab = elf.get_section_by_name('.dynsym') or elf.get_section_by_name('.symtab')
    # Find enclosing function
    closest_sym = None
    closest_diff = 999999999
    for sym in symtab.iter_symbols():
        val = sym['st_value']
        if val <= PC and (PC - val) < closest_diff:
            closest_diff = PC - val
            closest_sym = sym.name

    print(f"PC 0x{PC:08X} is inside function: {closest_sym} (+0x{closest_diff:X})")

    for seg in elf.iter_segments():
        if seg['p_type'] == 'PT_LOAD' and seg['p_vaddr'] <= PC < seg['p_vaddr'] + seg['p_filesz']:
            offset = PC - seg['p_vaddr']
            data = seg.data()[offset-16:offset+32]
            cs = capstone.Cs(capstone.CS_ARCH_ARM64, capstone.CS_MODE_ARM)
            for ins in cs.disasm(data, PC - 16):
                marker = "===> " if ins.address == PC else "     "
                print(f"{marker}0x{ins.address:08X}: {ins.mnemonic} {ins.op_str}")
            break
