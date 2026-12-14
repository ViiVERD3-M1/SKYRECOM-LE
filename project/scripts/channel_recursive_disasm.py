import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import os
import struct
import json
import pefile
from capstone import Cs, CS_ARCH_X86, CS_MODE_32

PE_PATH = _os.path.join(_SKYRECOM_WS, 'The Elder Scrolls V Skyrim - Legendary Edition', 'TESV.exe.unpacked.exe')
OUT_JSON = _os.path.join(_SKYRECOM_WS, 'project', 'discovery', 'raw', 'disasm_callgraph_discovery.json')

def scan_text_calls_and_prologues():
    pe = pefile.PE(PE_PATH, fast_load=False)
    image_base = pe.OPTIONAL_HEADER.ImageBase
    entry_point_va = image_base + pe.OPTIONAL_HEADER.AddressOfEntryPoint
    
    text_sec = None
    for s in pe.sections:
        name = s.Name.decode('utf-8', errors='ignore').rstrip('\x00')
        if name == '.text':
            text_sec = s
            break
            
    text_start_va = image_base + text_sec.VirtualAddress
    text_end_va = text_start_va + text_sec.Misc_VirtualSize
    text_data = text_sec.get_data()
    text_len = len(text_data)
    
    print(f".text VA: [0x{text_start_va:08X}, 0x{text_end_va:08X}), size: {text_len} bytes")
    print(f"EntryPoint VA: 0x{entry_point_va:08X}")
    
    call_targets = {} # target_va -> count
    tail_jmp_targets = {}
    prologue_matches = set()
    
    # 1. Fast byte scan for CALL (0xE8) and JMP (0xE9)
    # E8 rel32: next_ip = cur_va + 5 + rel32
    print("Scanning direct CALL (0xE8) and JMP (0xE9) instructions...")
    i = 0
    while i < text_len - 5:
        b = text_data[i]
        if b == 0xE8: # CALL rel32
            rel32 = struct.unpack_from("<i", text_data, i + 1)[0]
            cur_va = text_start_va + i
            target_va = cur_va + 5 + rel32
            if text_start_va <= target_va < text_end_va:
                call_targets[target_va] = call_targets.get(target_va, 0) + 1
        elif b == 0xE9: # JMP rel32
            rel32 = struct.unpack_from("<i", text_data, i + 1)[0]
            cur_va = text_start_va + i
            target_va = cur_va + 5 + rel32
            if text_start_va <= target_va < text_end_va:
                tail_jmp_targets[target_va] = tail_jmp_targets.get(target_va, 0) + 1
        i += 1
        
    print(f"Found {len(call_targets)} unique direct CALL targets")
    print(f"Found {len(tail_jmp_targets)} unique direct JMP targets")
    
    # 2. Scanning prologues
    # Patterns:
    # 55 8B EC                 push ebp; mov ebp, esp
    # 55 8B EC 83 EC          push ebp; mov ebp, esp; sub esp, imm8
    # 55 8B EC 81 EC          push ebp; mov ebp, esp; sub esp, imm32
    # 83 EC                   sub esp, imm8 (often preceded by CC or 90 or C3)
    # 81 EC                   sub esp, imm32
    # 53 56 57                push ebx; push esi; push edi
    # 56 57                   push esi; push edi
    # 6A xx 68 xx xx xx xx 64 A1 00 00 00 00 50 64 89 25 00 00 00 00 (SEH prologue)
    print("Scanning prologue signatures...")
    for idx in range(text_len - 4):
        cur_va = text_start_va + idx
        # Pattern 1: 55 8B EC
        if text_data[idx:idx+3] == b"\x55\x8B\xEC":
            prologue_matches.add(cur_va)
        # Pattern 2: 56 8B F1 (push esi; mov esi, ecx - standard thiscall)
        elif text_data[idx:idx+3] == b"\x56\x8B\xF1":
            prologue_matches.add(cur_va)
        # Pattern 3: 53 8B D9 (push ebx; mov ebx, ecx)
        elif text_data[idx:idx+3] == b"\x53\x8B\xD9":
            prologue_matches.add(cur_va)
        # Pattern 4: SEH prologue: 6A xx 68 (push imm8; push imm32; mov eax, fs:[0])
        elif idx < text_len - 20 and text_data[idx] == 0x6A and text_data[idx+2] == 0x68 and text_data[idx+7:idx+13] == b"\x64\xA1\x00\x00\x00\x00":
            prologue_matches.add(cur_va)
            
    print(f"Found {len(prologue_matches)} prologue signature matches")
    
    # Combine: EntryPoint + CALL targets + Prologues
    all_starts = set(call_targets.keys())
    all_starts.add(entry_point_va)
    
    result = {
        "entry_point_va": f"0x{entry_point_va:08X}",
        "unique_call_targets_count": len(call_targets),
        "unique_jmp_targets_count": len(tail_jmp_targets),
        "prologue_matches_count": len(prologue_matches),
        "call_targets": {f"0x{k:08X}": v for k, v in sorted(call_targets.items())},
        "jmp_targets": {f"0x{k:08X}": v for k, v in sorted(tail_jmp_targets.items())},
        "prologues": [f"0x{x:08X}" for x in sorted(prologue_matches)]
    }
    
    with open(OUT_JSON, "w", encoding="utf-8") as f:
        json.dump(result, f, indent=2)
        
    print(f"Saved disasm/callgraph discovery to {OUT_JSON}")

if __name__ == "__main__":
    scan_text_calls_and_prologues()
