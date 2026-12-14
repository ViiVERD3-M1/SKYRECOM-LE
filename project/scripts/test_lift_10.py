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

symbols = [
  "sub_006277A0",
  "sub_0062E4A0",
  "sub_00642BA0",
  "sub_008AE820",
  "sub_00C582D0",
  "sub_00F56215",
  "sub_00F59ABB",
  "sub_00F5D208",
  "sub_00F79C99",
  "sub_00F986F2"
]

def main():
    lifter = WaveLifter(PE_PATH)
    vas = [int(s.replace("sub_", ""), 16) for s in symbols]
    for va, s in zip(vas, symbols):
        body, addr, name, err = lifter.lift_single_function(va, set(vas))
        print(f"{name} (0x{va:08X}): err={err}, body_len={len(body)}")

if __name__ == "__main__":
    main()
