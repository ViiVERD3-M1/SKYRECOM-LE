import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import json
import os
import pefile
import capstone

PE_PATH = _os.path.join(_SKYRECOM_WS, 'The Elder Scrolls V Skyrim - Legendary Edition', 'TESV.exe.unpacked.exe')
CENSUS_PATH = _os.path.join(_SKYRECOM_WS, 'project', 'discovery', 'candidates', 'unified_census.json')
GHIDRA_PATH = _os.path.join(_SKYRECOM_WS, 'project', 'analysis', 'ghidra', 'TESV.unpacked_functions.txt')
ANGR_FUNCS_PATH = _os.path.join(_SKYRECOM_WS, 'project', 'audit', 'independent', 'angr_functions.json')
OUT_MAP_PATH = _os.path.join(_SKYRECOM_WS, 'project', 'audit', 'classification', 'coverage_map.json')
OUT_GHIDRA_AUDIT = _os.path.join(_SKYRECOM_WS, 'project', 'audit', 'classification', 'ghidra_delta_detailed.json')

def main():
    print("Loading PE...")
    pe = pefile.PE(PE_PATH)
    image_base = pe.OPTIONAL_HEADER.ImageBase
    text_sec = None
    for s in pe.sections:
        if s.Name.decode('latin1').strip('\x00') == '.text':
            text_sec = s
            break
            
    text_start_va = image_base + text_sec.VirtualAddress
    text_end_va = text_start_va + text_sec.Misc_VirtualSize
    text_raw_size = text_sec.SizeOfRawData
    text_bytes = text_sec.get_data()
    print(f".text VA: 0x{text_start_va:08X} - 0x{text_end_va:08X} (Virtual: {text_sec.Misc_VirtualSize}, Raw: {text_raw_size})")

    # Load census
    print("Loading unified census...")
    with open(CENSUS_PATH, 'r', encoding='utf-8') as f:
        census_data = json.load(f)
    candidates = census_data['candidates']

    # Load angr
    print("Loading angr functions...")
    with open(ANGR_FUNCS_PATH, 'r', encoding='utf-8') as f:
        angr_funcs = json.load(f)

    # Load Ghidra
    print("Loading Ghidra functions...")
    ghidra_funcs = set()
    with open(GHIDRA_PATH, 'r', encoding='utf-8') as f:
        for line in f:
            parts = line.strip().split()
            if len(parts) >= 2:
                try:
                    va = int(parts[0], 16)
                    ghidra_funcs.add(va)
                except ValueError:
                    continue

    print(f"Total Ghidra funcs: {len(ghidra_funcs):,}, Total angr funcs: {len(angr_funcs):,}")

    # Byte classification array (0=unknown, 1=instruction, 2=padding, 3=data/jt)
    byte_types = bytearray(len(text_bytes)) # index = VA - text_start_va
    
    # Identify padding sequences (3 or more 0xCC or 0x90)
    print("Scanning for padding sequences...")
    i = 0
    padding_count = 0
    while i < len(text_bytes):
        b = text_bytes[i]
        if b in (0xCC, 0x90):
            j = i
            while j < len(text_bytes) and text_bytes[j] == b:
                j += 1
            if (j - i) >= 2 or (j < len(text_bytes) and (text_start_va + j) % 16 == 0):
                for k in range(i, j):
                    byte_types[k] = 2 # PADDING
                padding_count += (j - i)
            i = j
        else:
            i += 1
            
    print(f"Identified {padding_count:,} padding bytes.")

    # Disassemble known functions to mark instruction bytes
    print("Disassembling known functions with Capstone...")
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
    md.detail = False

    # Collect all verified starting points
    func_starts = set()
    for cand in candidates.values():
        if cand.get('category') in ('FUNCTION_START', 'THUNK_ALIAS'):
            func_starts.add(int(cand['va'], 16))
            
    print(f"Disassembling from {len(func_starts):,} certified roots...")
    disasm_bytes = 0
    instructions_count = 0
    
    # Fast linear sweep across functions bounded by next function or padding
    sorted_starts = sorted(list(func_starts))
    for idx, start_va in enumerate(sorted_starts):
        offset = start_va - text_start_va
        if offset < 0 or offset >= len(text_bytes):
            continue
            
        next_va = sorted_starts[idx + 1] if idx + 1 < len(sorted_starts) else text_end_va
        max_len = min(next_va - start_va, 65536)
        
        # Disassemble until RET, JMP or padding
        chunk = text_bytes[offset:offset + max_len]
        curr_offset = offset
        for insn in md.disasm(chunk, start_va):
            insn_len = insn.size
            rel_idx = insn.address - text_start_va
            if rel_idx < 0 or rel_idx >= len(text_bytes):
                break
            if byte_types[rel_idx] == 2: # Hit padding
                break
            for b_idx in range(rel_idx, min(rel_idx + insn_len, len(text_bytes))):
                byte_types[b_idx] = 1 # INSTRUCTION
            instructions_count += 1
            disasm_bytes += insn_len
            if insn.mnemonic in ('ret', 'retf') or (insn.mnemonic == 'jmp' and not insn.op_str.startswith('0x')):
                break

    print(f"Marked {disasm_bytes:,} instruction bytes ({instructions_count:,} instructions).")

    # Analyze remaining bytes
    unknown_bytes = byte_types.count(0)
    inst_bytes = byte_types.count(1)
    pad_bytes = byte_types.count(2)
    data_bytes = 0

    print(f"Instructions: {inst_bytes:,} ({inst_bytes/len(text_bytes)*100:.2f}%)")
    print(f"Padding: {pad_bytes:,} ({pad_bytes/len(text_bytes)*100:.2f}%)")
    print(f"Unclassified/Gaps: {unknown_bytes:,} ({unknown_bytes/len(text_bytes)*100:.2f}%)")

    # Now detailed audit of the 8,132 Ghidra-exclusive functions
    print("Auditing Ghidra-exclusive functions...")
    census_vas = {int(d['va'], 16) for d in candidates.values()}
    ghidra_exclusive = ghidra_funcs - census_vas
    print(f"Ghidra functions total: {len(ghidra_funcs):,}, exclusive to Ghidra: {len(ghidra_exclusive):,}")

    ghidra_audit = {
        "total_exclusive": len(ghidra_exclusive),
        "with_angr_match": 0,
        "with_boundary_byte": 0,
        "with_valid_prologue": 0,
        "first_insn_types": {},
        "size_distribution": {"<16B": 0, "16-64B": 0, "64-256B": 0, ">256B": 0}
    }

    angr_vas = {int(k, 16) for k in angr_funcs.keys()}

    for g_va in ghidra_exclusive:
        if g_va in angr_vas:
            ghidra_audit["with_angr_match"] += 1
        
        rel = g_va - text_start_va
        if rel > 0 and rel < len(text_bytes):
            prev_b = text_bytes[rel - 1]
            if prev_b in (0xC3, 0xC2, 0xCC, 0x90):
                ghidra_audit["with_boundary_byte"] += 1
                
        if 0 <= rel < len(text_bytes) - 8:
            prefix = text_bytes[rel:rel+4]
            # Standard prologs
            if prefix[:3] == b"\x55\x8b\xec" or prefix[:3] == b"\x56\x8b\xf1" or prefix[:3] == b"\x53\x8b\xd9":
                ghidra_audit["with_valid_prologue"] += 1
                
            insns = list(md.disasm(text_bytes[rel:rel+16], g_va, count=1))
            if insns:
                m = insns[0].mnemonic
                ghidra_audit["first_insn_types"][m] = ghidra_audit["first_insn_types"].get(m, 0) + 1

    print("Ghidra Exclusive Audit Results:")
    print(f"  Total exclusive: {ghidra_audit['total_exclusive']:,}")
    print(f"  Matched by angr CFGFast: {ghidra_audit['with_angr_match']:,} ({ghidra_audit['with_angr_match']/max(1, len(ghidra_exclusive))*100:.1f}%)")
    print(f"  Preceded by boundary byte: {ghidra_audit['with_boundary_byte']:,} ({ghidra_audit['with_boundary_byte']/max(1, len(ghidra_exclusive))*100:.1f}%)")
    print(f"  With conventional prologue: {ghidra_audit['with_valid_prologue']:,}")

    # Build discrete intervals
    print("Building interval coverage map...")
    intervals = []
    curr_type = byte_types[0]
    curr_start = text_start_va
    type_names = {0: "GAP_OR_DATA", 1: "INSTRUCTIONS", 2: "PADDING"}

    for idx, bt in enumerate(byte_types):
        if bt != curr_type:
            intervals.append({
                "start_va": f"0x{curr_start:08X}",
                "end_va": f"0x{text_start_va + idx:08X}",
                "size": (text_start_va + idx) - curr_start,
                "type": type_names[curr_type]
            })
            curr_type = bt
            curr_start = text_start_va + idx

    intervals.append({
        "start_va": f"0x{curr_start:08X}",
        "end_va": f"0x{text_start_va + len(byte_types):08X}",
        "size": (text_start_va + len(byte_types)) - curr_start,
        "type": type_names[curr_type]
    })

    print(f"Total discrete intervals: {len(intervals):,}")

    coverage_summary = {
        "section": ".text",
        "start_va": f"0x{text_start_va:08X}",
        "end_va": f"0x{text_end_va:08X}",
        "raw_size": text_raw_size,
        "virtual_size": text_sec.Misc_VirtualSize,
        "instruction_bytes": inst_bytes,
        "instruction_percentage": round(inst_bytes / len(text_bytes) * 100, 2),
        "padding_bytes": pad_bytes,
        "padding_percentage": round(pad_bytes / len(text_bytes) * 100, 2),
        "unclassified_or_data_bytes": unknown_bytes,
        "unclassified_percentage": round(unknown_bytes / len(text_bytes) * 100, 2),
        "total_intervals": len(intervals),
        "sample_intervals": intervals[:25]
    }

    with open(OUT_MAP_PATH, "w", encoding="utf-8") as f:
        json.dump(coverage_summary, f, indent=2)

    with open(OUT_GHIDRA_AUDIT, "w", encoding="utf-8") as f:
        json.dump(ghidra_audit, f, indent=2)

    print(f"Saved coverage map to {OUT_MAP_PATH}")
    print(f"Saved ghidra audit to {OUT_GHIDRA_AUDIT}")

if __name__ == "__main__":
    main()
