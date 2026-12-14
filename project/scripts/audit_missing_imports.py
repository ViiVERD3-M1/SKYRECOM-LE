import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import os
import re
import json

c_path = _os.path.join(_SKYRECOM_WS, 'project', 'runtime', 'src', 'win32_imports.c')
pe_path = _os.path.join(_SKYRECOM_WS, 'project', 'analysis', 'pe', 'pe_imports.json')

with open(c_path, "r", encoding="utf-8") as f:
    c_text = f.read()

# Find registered imports: skyrecom_dispatcher_register_import(0x..., ...);
reg_matches = set(f"0x{int(m.rstrip('uU'), 16):08X}" for m in re.findall(r"skyrecom_dispatcher_register_import\(\s*(0x[0-9A-Fa-f]+u?)", c_text))

with open(pe_path, "r", encoding="utf-8") as f:
    pe_data = json.load(f)

total_funcs = 0
missing = []
for dll_name, fn_list in pe_data.items():
    for fn in fn_list:
        total_funcs += 1
        va = f"0x{int(fn['address'], 16):08X}"
        if va not in reg_matches:
            missing.append((dll_name, fn['name'], va))

print(f"Total PE imports in JSON: {total_funcs}")
print(f"Registered in dispatcher: {len(reg_matches)}")
print(f"Missing from dispatcher: {len(missing)}")
for d, n, va in missing[:30]:
    print(f"  {va}: {d}::{n}")
