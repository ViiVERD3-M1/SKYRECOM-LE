import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import os
import re

gen_dir = _os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'generated', 'pilot')
c_files = [f for f in os.listdir(gen_dir) if f.startswith("recomp_") and f.endswith(".c") and not f.endswith("part.c")]

funcs = set()
fn_pattern = re.compile(r"void (sub_[0-9A-Fa-f]{8})\(void\)")

for cf in c_files:
    with open(os.path.join(gen_dir, cf), "r", encoding="utf-8") as f:
        for line in f:
            if line.startswith("void sub_"):
                m = fn_pattern.match(line)
                if m:
                    funcs.add(m.group(1))

header_path = os.path.join(gen_dir, "recomp_funcs.h")
with open(header_path, "w", encoding="utf-8", newline="\n") as f:
    f.write("#pragma once\n")
    f.write('#include "recomp_types.h"\n\n')
    f.write("#ifdef __cplusplus\nextern \"C\" {\n#endif\n\n")
    for fn in sorted(funcs):
        f.write(f"void {fn}(void);\n")
    f.write("\n#ifdef __cplusplus\n}\n#endif\n")

print(f"Generated clean recomp_funcs.h with {len(funcs)} function prototypes.")
