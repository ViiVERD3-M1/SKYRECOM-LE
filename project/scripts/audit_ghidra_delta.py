import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import os
import json
import pefile
from capstone import Cs, CS_ARCH_X86, CS_MODE_32

PE_PATH = _os.path.join(_SKYRECOM_WS, 'The Elder Scrolls V Skyrim - Legendary Edition', 'TESV.exe.unpacked.exe')
CENSUS_JSON = _os.path.join(_SKYRECOM_WS, 'project', 'discovery', 'candidates', 'unified_census.json')
GHIDRA_EXPORT = _os.path.join(_SKYRECOM_WS, 'project', 'analysis', 'ghidra', 'TESV.unpacked_functions.txt')
OUT_AUDIT_JSON = _os.path.join(_SKYRECOM_WS, 'project', 'audit', 'ghidra', 'ghidra_delta_audit.json')

def audit_ghidra_delta():
    pe = pefile.PE(PE_PATH, fast_load=False)
    image_base = pe.OPTIONAL_HEADER.ImageBase
    text_sec = [s for s in pe.sections if s.Name.decode().strip('\x00') == '.text'][0]
    text_start_va = image_base + text_sec.VirtualAddress
    text_end_va = text_start_va + text_sec.Misc_VirtualSize
    text_data = text_sec.get_data()
    text_len = len(text_data)
    
    md = Cs(CS_ARCH_X86, CS_MODE_32)
    md.detail = True
    
    with open(CENSUS_JSON, "r", encoding="utf-8") as f:
        census = json.load(f)
        
    candidates = census["candidates"]
    
    # Identify entries where has_ghidra is True, but all other raw channels were False
    ghidra_exclusive = []
    ghidra_shared = []
    
    for k, item in candidates.items():
        ev = item["evidence"]
        has_other = (ev["has_call"] or ev["has_jmp"] or ev["has_prologue"] or 
                     ev["has_data_ptr"] or ev["has_rtti"] or ev["has_eh"] or ev["is_entrypoint"])
        if ev["has_ghidra"]:
            if not has_other:
                ghidra_exclusive.append(item)
            else:
                ghidra_shared.append(item)
                
    print(f"Total Ghidra entries in census: {len(ghidra_exclusive) + len(ghidra_shared)}")
    print(f"Ghidra shared with other channels: {len(ghidra_shared)}")
    print(f"Ghidra-EXCLUSIVE entries: {len(ghidra_exclusive)}")
    
    # Audit the Ghidra-exclusive entries:
    # 1. Byte boundary check (is preceded by RET, INT3, NOP?)
    # 2. Can Capstone disassemble valid instruction flow?
    # 3. Does it end cleanly with RET or unconditional JMP?
    # 4. Is it a leaf function?
    boundary_backed = 0
    clean_terminator = 0
    valid_disasm = 0
    padding_false_positives = 0
    
    for item in ghidra_exclusive:
        va = int(item["va"], 16)
        off = va - text_start_va
        if off <= 0 or off >= text_len:
            continue
            
        prev_byte = text_data[off - 1]
        has_boundary = prev_byte in (0xCC, 0x90, 0xC3, 0xC2)
        if has_boundary:
            boundary_backed += 1
            
        # Disassemble forward up to 64 bytes
        chunk = text_data[off:min(text_len, off + 64)]
        insns = list(md.disasm(chunk, va))
        if insns:
            valid_disasm += 1
            if insns[0].bytes[0] in (0xCC, 0x90):
                padding_false_positives += 1
            for insn in insns:
                if insn.mnemonic in ("ret", "retf"):
                    clean_terminator += 1
                    break
                elif insn.mnemonic == "jmp" and not insn.op_str.startswith("0x"): # indirect jmp or table
                    clean_terminator += 1
                    break

    res = {
        "total_ghidra_functions": 52648,
        "ghidra_shared_with_native_channels": len(ghidra_shared),
        "ghidra_exclusive_count": len(ghidra_exclusive),
        "audit_ghidra_exclusive": {
            "valid_disassembly": valid_disasm,
            "boundary_backed": boundary_backed,
            "clean_terminator_within_64b": clean_terminator,
            "padding_false_positives": padding_false_positives
        }
    }
    
    with open(OUT_AUDIT_JSON, "w", encoding="utf-8") as f:
        json.dump(res, f, indent=2)
        
    print(f"Audit completed: {boundary_backed}/{len(ghidra_exclusive)} Ghidra-exclusive entries are preceded by RET/INT3/NOP boundary.")
    print(f"Clean terminators: {clean_terminator}, Padding false positives: {padding_false_positives}")

if __name__ == "__main__":
    audit_ghidra_delta()
