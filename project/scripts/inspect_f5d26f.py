import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import sys
import capstone
import pefile

PE_PATH = _os.path.join(_SKYRECOM_WS, 'The Elder Scrolls V Skyrim - Legendary Edition', 'TESV.exe.unpacked.exe')

def main():
    pe = pefile.PE(PE_PATH, fast_load=True)
    img_base = pe.OPTIONAL_HEADER.ImageBase
    print("ImageBase:", hex(img_base))
    for s in pe.sections:
        name = s.Name.strip(b'\x00').decode('ascii', 'ignore')
        va = img_base + s.VirtualAddress
        sz = s.Misc_VirtualSize
        print(f"Section {name}: 0x{va:08X} - 0x{va+sz:08X} (size {sz})")
        if name == '.text':
            text_sec = s
            
    text_start = img_base + text_sec.VirtualAddress
    mapped = pe.get_memory_mapped_image()
    raw = mapped[text_sec.VirtualAddress : text_sec.VirtualAddress + text_sec.SizeOfRawData]
    
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
    md.detail = True
    
    target_va = 0x00F5D26F
    offset = target_va - text_start
    print(f"Offset for 0x{target_va:08X}: {offset} (raw len: {len(raw)})")
    bytes_at = raw[offset : offset+32]
    print(f"Bytes at target: {bytes_at.hex()}")
    print(f"Disassembly at 0x{target_va:08X}:")
    for ins in md.disasm(bytes_at, target_va):
        print(f"   0x{ins.address:08X}: {ins.mnemonic} {ins.op_str}")

    print("\nAttempting to lift with WaveLifter:")
    sys.path.insert(0, _os.path.join(_SKYRECOM_WS, 'project', 'scripts'))
    from wave_lifter import WaveLifter
    lifter = WaveLifter(PE_PATH)
    body, addr, name, err = lifter.lift_single_function(target_va, {target_va})
    print(f"Name: {name}, Error: {err}")
    print("Lifted body:")
    print(body)

if __name__ == "__main__":
    main()
