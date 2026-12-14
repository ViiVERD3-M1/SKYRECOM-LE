import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import os
import json


def generate_header():
    census_path = _os.path.join(_SKYRECOM_WS, 'project', 'discovery', 'candidates', 'unified_census.json')
    out_canonical = _os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'generated', 'headers', 'recomp_funcs.h')
    out_legacy_shim = _os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'generated', 'pilot', 'recomp_funcs.h')
    os.makedirs(os.path.dirname(out_canonical), exist_ok=True)
    os.makedirs(os.path.dirname(out_legacy_shim), exist_ok=True)

    with open(census_path, "r", encoding="utf-8") as f:
        candidates = json.load(f)["candidates"]

    addrs = sorted({int(v["va"], 16) for v in candidates.values()})

    with open(out_canonical, "w", encoding="utf-8") as f:
        f.write("#pragma once\n")
        f.write('#include "recomp_types.h"\n\n')
        f.write('#ifdef __cplusplus\nextern "C" {\n#endif\n\n')
        for va in addrs:
            f.write(f"void sub_{va:08X}(void);\n")
        f.write('\n#ifdef __cplusplus\n}\n#endif\n')

    with open(out_legacy_shim, "w", encoding="utf-8") as f:
        f.write("#pragma once\n")
        f.write("/* Deprecated duplicate location (M05-C10): forwards to canonical headers/recomp_funcs.h */\n")
        f.write('#include "../headers/recomp_funcs.h"\n')

    print(f"Wrote {len(addrs):,} function prototypes to canonical {out_canonical} (+ forwarding shim in pilot/).")


if __name__ == "__main__":
    generate_header()
