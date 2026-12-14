import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
_sys.path.insert(0, _os.path.join(_SKYRECOM_WS, "project", "scripts"))
from toolchain_paths import NDK_BIN as _NDK_BIN
import os
import sys
import subprocess
from elftools.elf.elffile import ELFFile

SO_PATH = _os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'link', 'libTESV_diagnostic.so')
LLVM_READELF = _os.path.join(_NDK_BIN, 'llvm-readelf.exe')

def main():
    print(f"=== AUDITORIA DA BIBLIOTECA DIAGNÓSTICA: {SO_PATH} ===")
    sz = os.path.getsize(SO_PATH)
    print(f"Tamanho total: {sz:,} bytes ({sz/(1024*1024):.2f} MB)")
    
    with open(SO_PATH, "rb") as f:
        elf = ELFFile(f)
        h = elf.header
        print(f"ELF Class: {elf.elfclass}-bit")
        print(f"Machine: {h['e_machine']}")
        print(f"Type: {h['e_type']} (ET_DYN = {'ET_DYN' == h['e_type']})")
        
        print("\nSegmentos de Memória (Program Headers):")
        for seg in elf.iter_segments():
            p_type = seg['p_type']
            p_vaddr = seg['p_vaddr']
            p_memsz = seg['p_memsz']
            p_align = seg['p_align']
            print(f"  {p_type:<14} VA: 0x{p_vaddr:08X} MemSz: {p_memsz:>10,} Align: 0x{p_align:X} ({p_align} bytes)")

    # Run llvm-readelf for dynamic tags (TEXTREL check)
    r_dyn = subprocess.run([LLVM_READELF, "-d", SO_PATH], capture_output=True, text=True)
    print("\nDynamic Section:")
    has_textrel = "TEXTREL" in r_dyn.stdout
    print(f"Possui TEXTREL (Inseguro no Android): {has_textrel}")
    for line in r_dyn.stdout.splitlines():
        if "NEEDED" in line or "SONAME" in line or "FLAGS" in line:
            print(" ", line.strip())

if __name__ == "__main__":
    main()
