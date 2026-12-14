import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import os
import sys
import json

sys.path.insert(0, _os.path.join(_SKYRECOM_WS, 'tools', 'pcrecomp', 'tools', 'pe'))
sys.path.insert(0, _os.path.join(_SKYRECOM_WS, 'tools', 'pcrecomp', 'tools', 'disasm'))
sys.path.insert(0, _os.path.join(_SKYRECOM_WS, 'tools', 'pcrecomp', 'tools', 'lift'))
from wave_lifter import WaveLifter

PE_PATH = _os.path.join(_SKYRECOM_WS, 'The Elder Scrolls V Skyrim - Legendary Edition', 'TESV.exe.unpacked.exe')
CLASSIFICATION_JSON = _os.path.join(_SKYRECOM_WS, 'project', 'audit', 'aot_objects', 'm04b_465_classification.json')

def main():
    print("Testing lifting on the 465 residual targets...")
    with open(CLASSIFICATION_JSON, "r", encoding="utf-8") as f:
        data = json.load(f)
        destinations = data["destinations"]
        
    lifter = WaveLifter(PE_PATH)
    
    can_lift = []
    cannot_lift = []
    
    catalog_set = {int(d["va"], 16) for d in destinations}
    
    for d in destinations:
        va = int(d["va"], 16)
        sym = d["symbol"]
        body, addr, name, err = lifter.lift_single_function(va, catalog_set)
        if err or "ERROR" in body or len(body.strip()) <= 30: # 30 is roughly 'void sub_...() { }'
            cannot_lift.append((va, sym, err or "Empty body generated"))
        else:
            can_lift.append((va, sym, len(body)))
            
    print(f"Total targets: {len(destinations)}")
    print(f"Successfully lifted: {len(can_lift)}")
    print(f"Cannot lift directly: {len(cannot_lift)}")
    if cannot_lift:
        print("Sample of cannot lift:")
        for va, sym, err in cannot_lift[:10]:
            print(f"  {sym} (0x{va:08X}): {err}")

if __name__ == "__main__":
    main()
