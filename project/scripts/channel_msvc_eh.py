import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import os
import struct
import json
import pefile

PE_PATH = _os.path.join(_SKYRECOM_WS, 'The Elder Scrolls V Skyrim - Legendary Edition', 'TESV.exe.unpacked.exe')
OUT_JSON = _os.path.join(_SKYRECOM_WS, 'project', 'discovery', 'raw', 'msvc_eh_discovery.json')

def parse_msvc_eh():
    pe = pefile.PE(PE_PATH, fast_load=False)
    image_base = pe.OPTIONAL_HEADER.ImageBase
    
    text_sec = None
    rdata_sec = None
    for s in pe.sections:
        name = s.Name.decode('utf-8', errors='ignore').rstrip('\x00')
        if name == '.text':
            text_sec = s
        elif name == '.rdata':
            rdata_sec = s
            
    text_start_va = image_base + text_sec.VirtualAddress
    text_end_va = text_start_va + text_sec.Misc_VirtualSize
    
    rdata_start_va = image_base + rdata_sec.VirtualAddress
    rdata_end_va = rdata_start_va + rdata_sec.Misc_VirtualSize
    rdata_data = rdata_sec.get_data()
    
    print(f".text VA:  [0x{text_start_va:08X}, 0x{text_end_va:08X})")
    print(f".rdata VA: [0x{rdata_start_va:08X}, 0x{rdata_end_va:08X})")
    
    def read_rdata_dword(va):
        if rdata_start_va <= va <= rdata_end_va - 4:
            off = va - rdata_start_va
            return struct.unpack_from("<I", rdata_data, off)[0]
        return None
        
    def read_rdata_int(va):
        if rdata_start_va <= va <= rdata_end_va - 4:
            off = va - rdata_start_va
            return struct.unpack_from("<i", rdata_data, off)[0]
        return None

    # Magic numbers for MSVC 32-bit FuncInfo:
    # 0x19930520, 0x19930521, 0x19930522
    EH_MAGICS = {0x19930520, 0x19930521, 0x19930522}
    
    func_infos = {}
    eh_funclets = set()
    catch_handlers = set()
    unwind_handlers = set()
    
    # Scan .rdata for FuncInfo structures
    for off in range(0, len(rdata_data) - 24, 4):
        magic = struct.unpack_from("<I", rdata_data, off)[0]
        if magic in EH_MAGICS:
            max_state = struct.unpack_from("<i", rdata_data, off + 4)[0]
            pUnwindMap = struct.unpack_from("<I", rdata_data, off + 8)[0]
            nTryBlocks = struct.unpack_from("<I", rdata_data, off + 12)[0]
            pTryBlockMap = struct.unpack_from("<I", rdata_data, off + 16)[0]
            
            # Sanity checks on FuncInfo
            if -1 <= max_state < 1000 and nTryBlocks < 200:
                fi_va = rdata_start_va + off
                fi_record = {
                    "fi_va": f"0x{fi_va:08X}",
                    "magic": hex(magic),
                    "max_state": max_state,
                    "n_try_blocks": nTryBlocks,
                    "unwind_entries": [],
                    "try_blocks": []
                }
                
                # Check UnwindMap
                if pUnwindMap != 0 and rdata_start_va <= pUnwindMap < rdata_end_va:
                    # Array of (toState: int, action: VA)
                    valid_unwind = True
                    for i in range(max_state if max_state > 0 else 0):
                        entry_va = pUnwindMap + i * 8
                        to_state = read_rdata_int(entry_va)
                        action_va = read_rdata_dword(entry_va + 4)
                        if action_va is not None and action_va != 0:
                            if text_start_va <= action_va < text_end_va:
                                unwind_handlers.add(action_va)
                                fi_record["unwind_entries"].append(f"0x{action_va:08X}")
                                
                # Check TryBlockMap
                if nTryBlocks > 0 and pTryBlockMap != 0 and rdata_start_va <= pTryBlockMap < rdata_end_va:
                    # Array of _s__TryBlockMapEntry (20 bytes each in 32-bit):
                    # tryLow (int), tryHigh (int), catchHigh (int), nCatches (int), pHandlerArray (VA)
                    for b in range(nTryBlocks):
                        tb_va = pTryBlockMap + b * 20
                        if tb_va + 20 <= rdata_end_va:
                            try_low, try_high, catch_high, n_catches, pHandlerArray = struct.unpack_from(
                                "<iiiiI", rdata_data, tb_va - rdata_start_va
                            )
                            if 0 < n_catches < 50 and rdata_start_va <= pHandlerArray < rdata_end_va:
                                # HandlerArray: array of _s__HandlerType (16 bytes each):
                                # adjectives (DWORD), pType (DWORD), catchDisp (int), addressOfHandler (DWORD)
                                for c in range(n_catches):
                                    h_va = pHandlerArray + c * 16
                                    if h_va + 16 <= rdata_end_va:
                                        adj, pType, catchDisp, handler_va = struct.unpack_from(
                                            "<IIiI", rdata_data, h_va - rdata_start_va
                                        )
                                        if text_start_va <= handler_va < text_end_va:
                                            catch_handlers.add(handler_va)
                                            fi_record["try_blocks"].append(f"0x{handler_va:08X}")
                                            
                func_infos[f"0x{fi_va:08X}"] = fi_record

    all_eh_targets = unwind_handlers.union(catch_handlers)
    print(f"Discovered {len(func_infos)} MSVC FuncInfo structures")
    print(f"Discovered {len(unwind_handlers)} Unwind funclet entries")
    print(f"Discovered {len(catch_handlers)} Catch handler entries")
    print(f"Total unique EH code targets: {len(all_eh_targets)}")
    
    result = {
        "num_func_infos": len(func_infos),
        "num_unwind_funclets": len(unwind_handlers),
        "num_catch_handlers": len(catch_handlers),
        "total_unique_eh_targets": len(all_eh_targets),
        "unwind_funclets": [f"0x{x:08X}" for x in sorted(unwind_handlers)],
        "catch_handlers": [f"0x{x:08X}" for x in sorted(catch_handlers)],
        "all_eh_targets": [f"0x{x:08X}" for x in sorted(all_eh_targets)]
    }
    
    with open(OUT_JSON, "w", encoding="utf-8") as f:
        json.dump(result, f, indent=2)
        
    print(f"Saved MSVC EH discovery to {OUT_JSON}")

if __name__ == "__main__":
    parse_msvc_eh()
