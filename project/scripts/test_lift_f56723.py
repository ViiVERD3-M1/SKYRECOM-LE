import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import sys
sys.path.insert(0, _os.path.join(_SKYRECOM_WS, 'project', 'scripts'))
from wave_lifter import WaveLifter

PE_PATH = _os.path.join(_SKYRECOM_WS, 'The Elder Scrolls V Skyrim - Legendary Edition', 'TESV.exe.unpacked.exe')

def main():
    lifter = WaveLifter(PE_PATH)
    va = 0x00F56723
    body, addr, name, err = lifter.lift_single_function(va, {va})
    print(f"Name: {name}, Error: {err}, Body length: {len(body)}")
    print("Body preview (first 500 chars):")
    print(body[:500])

if __name__ == "__main__":
    main()
