import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import os
import sys
import json
import time
from elftools.elf.elffile import ELFFile

MASS_DIR = _os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'objects', 'mass')
CENSUS_PATH = _os.path.join(_SKYRECOM_WS, 'project', 'discovery', 'candidates', 'unified_census.json')
ANGR_FUNCS_PATH = _os.path.join(_SKYRECOM_WS, 'project', 'audit', 'independent', 'angr_functions.json')
OUT_AUDIT_JSON = _os.path.join(_SKYRECOM_WS, 'project', 'audit', 'aot_objects', 'full_post_campaign_audit.json')
OUT_FEEDBACK_JSON = _os.path.join(_SKYRECOM_WS, 'project', 'discovery', 'realimentacao_destinos_pendentes.json')

def main():
    t0 = time.time()
    print(f"Scanning all relocatable objects in {MASS_DIR}...")
    obj_files = sorted([f for f in os.listdir(MASS_DIR) if f.startswith("recomp_") and f.endswith(".o")])
    total_objs = len(obj_files)
    print(f"Found {total_objs:,} objects.")

    defined_symbols = set()
    referenced_symbols = set()
    symbol_call_counts = {}
    total_aarch64_code_bytes = 0
    valid_elf64_arm64_count = 0
    empty_func_count = 0

    for idx, f_name in enumerate(obj_files):
        if idx % 1000 == 0:
            print(f"  Inspecting object {idx:,}/{total_objs:,}...")
        f_path = os.path.join(MASS_DIR, f_name)
        with open(f_path, "rb") as fp:
            elf = ELFFile(fp)
            h = elf.header
            if h['e_machine'] == 'EM_AARCH64' and elf.elfclass == 64 and h['e_type'] == 'ET_REL' and elf.little_endian:
                valid_elf64_arm64_count += 1

            symtab = elf.get_section_by_name('.symtab')
            if symtab:
                for s in symtab.iter_symbols():
                    s_name = s.name
                    if s_name.startswith("sub_"):
                        if s['st_shndx'] != 'SHN_UNDEF':
                            defined_symbols.add(s_name)
                            total_aarch64_code_bytes += s['st_size']
                            if s['st_size'] == 0:
                                empty_func_count += 1
                        else:
                            referenced_symbols.add(s_name)
                            symbol_call_counts[s_name] = symbol_call_counts.get(s_name, 0) + 1

    unresolved_symbols = referenced_symbols - defined_symbols
    print(f"\nSymbol Audit Summary:")
    print(f"  Total Valid AArch64 Objects: {valid_elf64_arm64_count:,} / {total_objs:,}")
    print(f"  Total Defined Functions: {len(defined_symbols):,}")
    print(f"  Total Distinct Guest References: {len(referenced_symbols):,}")
    print(f"  Resolved Internally Between Objects: {len(referenced_symbols & defined_symbols):,}")
    print(f"  ACTUALLY UNRESOLVED (References - Definitions): {len(unresolved_symbols):,}")
    print(f"  Total Native ARM64 Code Size: {total_aarch64_code_bytes:,} bytes ({total_aarch64_code_bytes/(1024*1024):.2f} MB)")
    print(f"  Empty Functions: {empty_func_count}")

    # Load census & angr data to investigate the unresolved symbols
    print("\nCross-referencing unresolved symbols against Discovery Census & angr...")
    with open(CENSUS_PATH, "r", encoding="utf-8") as f:
        census = json.load(f)["candidates"]
    with open(ANGR_FUNCS_PATH, "r", encoding="utf-8") as f:
        angr_funcs = set(json.load(f).keys())

    unresolved_analysis = {
        "total_unresolved": len(unresolved_symbols),
        "in_candidates_pool": 0,
        "matched_by_angr": 0,
        "categories_in_census": {},
        "top_called_unresolved": []
    }

    realimentacao_entries = []

    for s_name in sorted(list(unresolved_symbols)):
        va_str = "0x" + s_name.replace("sub_", "").upper()
        calls = symbol_call_counts.get(s_name, 1)
        
        # Match against census candidates
        cand_key = f"TESV.exe:{s_name.replace('sub_', '0x')}"
        cand_data = census.get(cand_key)
        
        in_angr = va_str in angr_funcs
        if in_angr:
            unresolved_analysis["matched_by_angr"] += 1

        category = "OUTSIDE_KNOWN_CENSUS"
        if cand_data:
            unresolved_analysis["in_candidates_pool"] += 1
            category = cand_data.get("category", "UNKNOWN")
            unresolved_analysis["categories_in_census"][category] = (
                unresolved_analysis["categories_in_census"].get(category, 0) + 1
            )

        realimentacao_entries.append({
            "symbol": s_name,
            "va": va_str,
            "call_references_count": calls,
            "category_in_census": category,
            "confirmed_by_angr": in_angr
        })

    # Top called unresolved
    realimentacao_entries.sort(key=lambda x: x["call_references_count"], reverse=True)
    unresolved_analysis["top_called_unresolved"] = realimentacao_entries[:50]

    print(f"  Unresolved found in Discovery Census: {unresolved_analysis['in_candidates_pool']:,} / {len(unresolved_symbols):,}")
    print(f"  Unresolved corroborated by angr CFGFast: {unresolved_analysis['matched_by_angr']:,} / {len(unresolved_symbols):,}")
    print(f"  Census breakdown: {unresolved_analysis['categories_in_census']}")

    # Save outputs
    audit_data = {
        "timestamp": time.strftime("%Y-%m-%d %H:%M:%S"),
        "total_objects": total_objs,
        "valid_elf64_arm64_objects": valid_elf64_arm64_count,
        "total_defined_functions": len(defined_symbols),
        "total_referenced_symbols": len(referenced_symbols),
        "total_unresolved_symbols": len(unresolved_symbols),
        "total_aarch64_code_bytes": total_aarch64_code_bytes,
        "unresolved_analysis": unresolved_analysis,
        "audit_duration_sec": time.time() - t0
    }

    with open(OUT_AUDIT_JSON, "w", encoding="utf-8") as f:
        json.dump(audit_data, f, indent=2)

    with open(OUT_FEEDBACK_JSON, "w", encoding="utf-8") as f:
        json.dump({
            "total_unresolved_targets": len(realimentacao_entries),
            "generated_at": time.strftime("%Y-%m-%d %H:%M:%S"),
            "targets": realimentacao_entries
        }, f, indent=2)

    print(f"\nSaved full audit to {OUT_AUDIT_JSON}")
    print(f"Saved realimentacao feedback catalog to {OUT_FEEDBACK_JSON}")

if __name__ == "__main__":
    main()
