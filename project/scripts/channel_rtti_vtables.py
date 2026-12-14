import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import os
import struct
import json
import pefile

PE_PATH = _os.path.join(_SKYRECOM_WS, 'The Elder Scrolls V Skyrim - Legendary Edition', 'TESV.exe.unpacked.exe')
OUT_JSON = _os.path.join(_SKYRECOM_WS, 'project', 'discovery', 'raw', 'rtti_vtables_discovery.json')

def parse_rtti_and_vtables():
    pe = pefile.PE(PE_PATH, fast_load=False)
    image_base = pe.OPTIONAL_HEADER.ImageBase
    
    text_sec = None
    rdata_sec = None
    data_sec = None
    for s in pe.sections:
        name = s.Name.decode('utf-8', errors='ignore').rstrip('\x00')
        if name == '.text':
            text_sec = s
        elif name == '.rdata':
            rdata_sec = s
        elif name == '.data':
            data_sec = s
            
    text_start_va = image_base + text_sec.VirtualAddress
    text_end_va = text_start_va + text_sec.Misc_VirtualSize
    
    rdata_start_va = image_base + rdata_sec.VirtualAddress
    rdata_end_va = rdata_start_va + rdata_sec.Misc_VirtualSize
    rdata_data = rdata_sec.get_data()
    
    data_start_va = image_base + data_sec.VirtualAddress
    data_end_va = data_start_va + data_sec.Misc_VirtualSize
    data_data = data_sec.get_data()
    
    print(f".text VA:  [0x{text_start_va:08X}, 0x{text_end_va:08X})")
    print(f".rdata VA: [0x{rdata_start_va:08X}, 0x{rdata_end_va:08X}), size: {len(rdata_data)} bytes")
    print(f".data VA:  [0x{data_start_va:08X}, 0x{data_end_va:08X}), size: {len(data_data)} bytes")
    
    def read_rdata_dword(va):
        if rdata_start_va <= va <= rdata_end_va - 4:
            off = va - rdata_start_va
            return struct.unpack_from("<I", rdata_data, off)[0]
        return None
        
    def read_data_string(va, max_len=128):
        if data_start_va <= va < data_end_va:
            off = va - data_start_va
            end = data_data.find(b'\x00', off, off + max_len)
            if end != -1:
                return data_data[off:end].decode('utf-8', errors='ignore')
        return None

    # Step 1: Scan .rdata for Complete Object Locators
    # struct _RTTICompleteObjectLocator {
    #     DWORD signature; // 0
    #     DWORD offset; // offset of this vtable in complete class
    #     DWORD cdOffset; // constructor disp
    #     DWORD pTypeDescriptor; // VA in .data
    #     DWORD pClassHierarchyDescriptor; // VA in .rdata
    # }
    col_map = {} # col_va -> info
    
    for off in range(0, len(rdata_data) - 20, 4):
        sig, offset, cdOffset, pTypeDesc, pClassDesc = struct.unpack_from("<IIIII", rdata_data, off)
        if sig == 0:
            if data_start_va <= pTypeDesc < data_end_va:
                # Name is at pTypeDesc + 8
                name = read_data_string(pTypeDesc + 8, 128)
                if name and name.startswith(".?A"):
                    col_va = rdata_start_va + off
                    col_map[col_va] = {
                        "class_name": name,
                        "type_desc_va": hex(pTypeDesc),
                        "offset": offset,
                        "col_va": hex(col_va)
                    }

    print(f"Found {len(col_map)} Complete Object Locators in .rdata")
    
    # Step 2: In .rdata, find vtables.
    # A vtable is preceded by a pointer to a COL.
    vtables = {}
    virtual_functions = {}
    
    for off in range(0, len(rdata_data) - 8, 4):
        ptr = struct.unpack_from("<I", rdata_data, off)[0]
        if ptr in col_map:
            col_info = col_map[ptr]
            vtable_start_va = rdata_start_va + off + 4
            class_name = col_info["class_name"]
            
            # Read contiguous pointers to .text
            methods = []
            cur_va = vtable_start_va
            while cur_va < rdata_end_va - 4:
                fn_va = read_rdata_dword(cur_va)
                if fn_va is not None and text_start_va <= fn_va < text_end_va:
                    methods.append(f"0x{fn_va:08X}")
                    if fn_va not in virtual_functions:
                        virtual_functions[fn_va] = []
                    virtual_functions[fn_va].append({
                        "class_name": class_name,
                        "vtable_va": f"0x{vtable_start_va:08X}",
                        "slot": len(methods) - 1
                    })
                    cur_va += 4
                else:
                    break
                    
            if methods:
                vtables[f"0x{vtable_start_va:08X}"] = {
                    "vtable_va": f"0x{vtable_start_va:08X}",
                    "class_name": class_name,
                    "num_methods": len(methods),
                    "methods": methods
                }
                
    # Also find vtables without RTTI (plain arrays of function pointers in .rdata >= 3 functions)
    # where vtable is referenced by pointers in .text (e.g. `mov dword ptr [ecx], offset vtable`)
    print(f"Discovered {len(vtables)} RTTI-backed vtables")
    print(f"Discovered {len(virtual_functions)} unique virtual function entries from RTTI")
    
    result = {
        "num_col": len(col_map),
        "num_vtables": len(vtables),
        "num_virtual_functions": len(virtual_functions),
        "vtables": vtables,
        "virtual_functions": {f"0x{k:08X}": v for k, v in virtual_functions.items()}
    }
    
    with open(OUT_JSON, "w", encoding="utf-8") as f:
        json.dump(result, f, indent=2)
        
    print(f"Saved RTTI/vtable discovery to {OUT_JSON}")

if __name__ == "__main__":
    parse_rtti_and_vtables()
