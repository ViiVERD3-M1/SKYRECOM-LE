import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import os
import sys
import time
import json
import psutil
import angr

PE_PATH = _os.path.join(_SKYRECOM_WS, 'The Elder Scrolls V Skyrim - Legendary Edition', 'TESV.exe.unpacked.exe')
OUT_FUNCS_JSON = _os.path.join(_SKYRECOM_WS, 'project', 'audit', 'independent', 'angr_functions.json')
OUT_STATS_JSON = _os.path.join(_SKYRECOM_WS, 'project', 'audit', 'independent', 'angr_stats.json')

def run_angr():
    process = psutil.Process(os.getpid())
    t0 = time.time()
    
    print(f"Loading angr Project: {PE_PATH}...")
    proj = angr.Project(
        PE_PATH,
        auto_load_libs=False,
        load_debug_info=False
    )
    
    code_start = 0x00401000
    code_end = 0x0106A400
    
    print(f"Starting angr CFGFast on code range [0x{code_start:08X}, 0x{code_end:08X})...")
    # Using CFGFast with efficient parameters for PE32
    cfg = proj.analyses.CFGFast(
        regions=[(code_start, code_end)],
        normalize=False,
        data_references=True,
        cross_references=False,
        resolve_indirect_jumps=True
    )
    
    dt = time.time() - t0
    mem_mb = process.memory_info().rss / (1024 * 1024)
    print(f"CFGFast completed in {dt:.2f} seconds! Memory used: {mem_mb:.1f} MB")
    
    kb_funcs = cfg.kb.functions
    print(f"Total angr recovered functions: {len(kb_funcs)}")
    
    recovered = {}
    jump_tables_found = 0
    total_blocks = 0
    
    for addr, fn in kb_funcs.items():
        if code_start <= addr < code_end:
            num_blocks = len(fn.block_addrs_set)
            total_blocks += num_blocks
            has_jump_table = any(b.has_jump_table for b in fn.blocks if hasattr(b, 'has_jump_table'))
            if has_jump_table:
                jump_tables_found += 1
                
            recovered[f"0x{addr:08X}"] = {
                "va": f"0x{addr:08X}",
                "rva": f"0x{addr - 0x00400000:08X}",
                "name": fn.name,
                "size": fn.size,
                "num_blocks": num_blocks,
                "returning": fn.returning,
                "has_jump_table": has_jump_table
            }
            
    stats = {
        "engine": "angr 10.0.7",
        "analysis": "CFGFast",
        "regions": [f"0x{code_start:08X}-0x{code_end:08X}"],
        "duration_seconds": dt,
        "memory_peak_mb": mem_mb,
        "total_functions_in_code": len(recovered),
        "total_basic_blocks": total_blocks,
        "jump_tables_found": jump_tables_found
    }
    
    with open(OUT_STATS_JSON, "w", encoding="utf-8") as f:
        json.dump(stats, f, indent=2)
        
    with open(OUT_FUNCS_JSON, "w", encoding="utf-8") as f:
        json.dump(recovered, f, indent=2)
        
    print(f"Saved {len(recovered)} functions to {OUT_FUNCS_JSON}")
    print(f"Stats saved to {OUT_STATS_JSON}")

if __name__ == "__main__":
    run_angr()
