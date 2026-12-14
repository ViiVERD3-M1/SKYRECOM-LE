import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import capstone
import pefile
from elftools.elf.elffile import ELFFile
import os

PE_PATH = _os.path.join(_SKYRECOM_WS, 'The Elder Scrolls V Skyrim - Legendary Edition', 'TESV.exe.unpacked.exe')
MASS_DIR = _os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'objects', 'mass')

def main():
    pe = pefile.PE(PE_PATH, fast_load=True)
    img_base = pe.OPTIONAL_HEADER.ImageBase
    ep_rva = pe.OPTIONAL_HEADER.AddressOfEntryPoint
    ep_va = img_base + ep_rva
    
    print(f"AddressOfEntryPoint: 0x{ep_va:08X}")
    
    # Check if sub_00F568A1 is in our objects
    target_sym = f"sub_{ep_va:08X}"
    found_obj = None
    for f in os.listdir(MASS_DIR):
        if f.endswith(".o"):
            with open(os.path.join(MASS_DIR, f), "rb") as fp:
                elf = ELFFile(fp)
                symtab = elf.get_section_by_name('.symtab')
                if symtab:
                    s = symtab.get_symbol_by_name(target_sym)
                    if s and s[0]['st_shndx'] != 'SHN_UNDEF':
                        found_obj = f
                        break
                        
    print(f"Símbolo {target_sym} encontrado em: {found_obj}")
    
    # Disassemble entrypoint x86 code
    mapped = pe.get_memory_mapped_image()
    offset = ep_va - img_base
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
    md.detail = True
    
    print(f"\nDisassembly x86 a partir do EntryPoint (0x{ep_va:08X}):")
    insns = list(md.disasm(mapped[offset:offset+128], ep_va))
    for ins in insns[:25]:
        print(f"  0x{ins.address:08X}: {ins.mnemonic:<8} {ins.op_str}")

if __name__ == "__main__":
    main()
