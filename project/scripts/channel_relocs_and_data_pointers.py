import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import os
import struct
import json
import pefile

PE_PATH = _os.path.join(_SKYRECOM_WS, 'The Elder Scrolls V Skyrim - Legendary Edition', 'TESV.exe.unpacked.exe')
OUT_JSON = _os.path.join(_SKYRECOM_WS, 'project', 'discovery', 'raw', 'data_pointers_discovery.json')

def discover_relocs_and_pointers():
    pe = pefile.PE(PE_PATH, fast_load=False)
    image_base = pe.OPTIONAL_HEADER.ImageBase
    
    # Locate .text section bounds
    text_sec = None
    data_secs = []
    for s in pe.sections:
        name = s.Name.decode('utf-8', errors='ignore').rstrip('\x00')
        if name == '.text':
            text_sec = s
        elif name in ['.rdata', '.data']:
            data_secs.append(s)
            
    if not text_sec:
        raise RuntimeError("Could not find .text section")
        
    text_start_va = image_base + text_sec.VirtualAddress
    text_end_va = text_start_va + text_sec.Misc_VirtualSize
    print(f".text VA bounds: [0x{text_start_va:08X}, 0x{text_end_va:08X})")
    
    # 1. Collect all PE Relocations pointing into .text
    relocs_into_text = set()
    if hasattr(pe, 'DIRECTORY_ENTRY_BASERELOC'):
        for base_reloc in pe.DIRECTORY_ENTRY_BASERELOC:
            for entry in base_reloc.entries:
                if entry.type == pefile.RELOCATION_TYPE['IMAGE_REL_BASED_HIGHLOW']:
                    reloc_rva = entry.rva
                    # Read the DWORD at this RVA
                    try:
                        val = pe.get_dword_at_rva(reloc_rva)
                        if text_start_va <= val < text_end_va:
                            relocs_into_text.add((reloc_rva, val))
                    except Exception:
                        pass
                        
    print(f"Total relocations pointing into .text: {len(relocs_into_text)}")
    
    # 2. Extract function pointers located in .rdata and .data
    # For every relocation that resides in .rdata or .data and points into .text,
    # the target value is a candidate function pointer (or jump table entry).
    data_ptrs_into_text = {}
    for reloc_rva, target_va in relocs_into_text:
        reloc_va = image_base + reloc_rva
        # Determine source section
        sec_name = "unknown"
        for s in data_secs:
            s_start = image_base + s.VirtualAddress
            s_end = s_start + s.Misc_VirtualSize
            if s_start <= reloc_va < s_end:
                sec_name = s.Name.decode('utf-8', errors='ignore').rstrip('\x00')
                break
        if sec_name in ['.rdata', '.data']:
            if target_va not in data_ptrs_into_text:
                data_ptrs_into_text[target_va] = {
                    "target_va": f"0x{target_va:08X}",
                    "target_rva": f"0x{target_va - image_base:08X}",
                    "sources": []
                }
            data_ptrs_into_text[target_va]["sources"].append({
                "source_va": f"0x{reloc_va:08X}",
                "section": sec_name
            })
            
    print(f"Unique function/code targets referenced from data: {len(data_ptrs_into_text)}")
    
    result = {
        "text_start_va": f"0x{text_start_va:08X}",
        "text_end_va": f"0x{text_end_va:08X}",
        "count_relocs_into_text": len(relocs_into_text),
        "unique_targets_from_data": len(data_ptrs_into_text),
        "targets": list(data_ptrs_into_text.values())
    }
    
    with open(OUT_JSON, "w", encoding="utf-8") as f:
        json.dump(result, f, indent=2)
        
    print(f"Saved data pointer discovery to {OUT_JSON}")

if __name__ == "__main__":
    discover_relocs_and_pointers()
