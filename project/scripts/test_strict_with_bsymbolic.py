import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
_sys.path.insert(0, _os.path.join(_SKYRECOM_WS, "project", "scripts"))
from toolchain_paths import NDK_BIN as _NDK_BIN
import subprocess

CLANG_PATH = _os.path.join(_NDK_BIN, 'clang.exe')
RSP_PATH = _os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'link', 'objects.rsp')
OUT_SO_PATH = _os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'link', 'libTESV_diagnostic.so')

cmd = [
    CLANG_PATH,
    "--target=aarch64-linux-android28",
    "-shared",
    f"@{RSP_PATH}",
    "-o", OUT_SO_PATH,
    "-Wl,-Bsymbolic",
    "-Wl,-z,max-page-size=16384",
    "-Wl,--no-undefined",
    "-lm",
    "-lc"
]

res = subprocess.run(cmd, capture_output=True, text=True)
print("Return code:", res.returncode)

undefined_symbols = set()
for line in res.stderr.splitlines():
    if "undefined symbol:" in line:
        sym = line.split("undefined symbol:")[1].strip().split()[0]
        undefined_symbols.add(sym)

print(f"Total undefined symbols: {len(undefined_symbols)}")
for s in sorted(list(undefined_symbols)):
    print(" ", s)
