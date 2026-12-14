import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import os
import hashlib
import json
import pefile

PE_PATH = _os.path.join(_SKYRECOM_WS, 'The Elder Scrolls V Skyrim - Legendary Edition', 'TESV.exe.unpacked.exe')

def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while chunk := f.read(1024 * 1024):
            h.update(chunk)
    return h.hexdigest()

def main():
    print("Hashing PE...")
    sha = sha256_file(PE_PATH)
    print(f"SHA-256: {sha}")
    
    pe = pefile.PE(PE_PATH, fast_load=False)
    
    machine = pe.FILE_HEADER.Machine
    machine_hex = hex(machine)
    is_x86_32 = (machine == 0x014c)
    
    image_base = pe.OPTIONAL_HEADER.ImageBase
    entry_point_rva = pe.OPTIONAL_HEADER.AddressOfEntryPoint
    entry_point_va = image_base + entry_point_rva
    subsystem = pe.OPTIONAL_HEADER.Subsystem
    size_of_image = pe.OPTIONAL_HEADER.SizeOfImage
    
    sections = []
    for s in pe.sections:
        name = s.Name.decode('utf-8', errors='ignore').rstrip('\x00')
        sections.append({
            "name": name,
            "virtual_address": hex(s.VirtualAddress),
            "virtual_size": hex(s.Misc_VirtualSize),
            "raw_size": hex(s.SizeOfRawData),
            "pointer_to_raw_data": hex(s.PointerToRawData),
            "characteristics": hex(s.Characteristics),
            "is_executable": bool(s.Characteristics & 0x20000000),
            "is_readable": bool(s.Characteristics & 0x40000000),
            "is_writable": bool(s.Characteristics & 0x80000000),
        })
        
    imports = {}
    if hasattr(pe, 'DIRECTORY_ENTRY_IMPORT'):
        for entry in pe.DIRECTORY_ENTRY_IMPORT:
            dll_name = entry.dll.decode('utf-8', errors='ignore').lower()
            funcs = []
            for imp in entry.imports:
                funcs.append({
                    "name": imp.name.decode('utf-8', errors='ignore') if imp.name else None,
                    "ordinal": imp.ordinal,
                    "address": hex(imp.address)
                })
            imports[dll_name] = funcs
            
    info = {
        "path": PE_PATH,
        "sha256": sha,
        "machine": machine_hex,
        "is_pe32_x86": is_x86_32,
        "image_base": hex(image_base),
        "entry_point_rva": hex(entry_point_rva),
        "entry_point_va": hex(entry_point_va),
        "subsystem": subsystem,
        "size_of_image": hex(size_of_image),
        "sections": sections,
        "num_imported_dlls": len(imports),
        "imported_dll_names": list(imports.keys())
    }
    
    out_json = _os.path.join(_SKYRECOM_WS, 'project', 'analysis', 'pe', 'pe_header_info.json')
    with open(out_json, "w", encoding="utf-8") as f:
        json.dump(info, f, indent=2)
        
    out_imports_json = _os.path.join(_SKYRECOM_WS, 'project', 'analysis', 'pe', 'pe_imports.json')
    with open(out_imports_json, "w", encoding="utf-8") as f:
        json.dump(imports, f, indent=2)
        
    print(f"Validated: PE32 x86={is_x86_32}, ImageBase={hex(image_base)}, EntryPoint={hex(entry_point_va)}")
    print(f"Sections: {[s['name'] for s in sections]}")
    print(f"Imported DLLs ({len(imports)}): {list(imports.keys())}")

if __name__ == "__main__":
    main()
