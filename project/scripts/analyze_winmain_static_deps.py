"""
SKYRECOM LE — M05-C11 Static-Only WinMain (sub_0069D1D0) Dependency Analyzer.

Strictly static analysis (ZERO execution of WinMain or Skyrim!):
  - Disassembles TESV.exe.unpacked.exe starting from WinMain (0x0069D1D0) up to controlled depth.
  - Cross-references all direct callees against libTESV.so .symtab.
  - Catalogs all IAT calls referenced in WinMain and reachable callees against iat_266_imports_catalog.json.
  - Classifies indirect calls, vtable dispatches, and future external dependencies:
      Graphics (D3D9 / D3DX9 -> DXVK Sarek / MALVYR 9), Audio (XAudio/DSound/X3DAudio),
      Video (binkw32), Steam (steam_api), Input/Windowing (USER32/GDI32/DINPUT8/XINPUT1_3).
"""

import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import json
import os
import time
from collections import deque
import pefile
from capstone import Cs, CS_ARCH_X86, CS_MODE_32, CS_OP_IMM, CS_OP_MEM, CS_OP_REG
from elftools.elf.elffile import ELFFile

WORKSPACE = _SKYRECOM_WS
PE_PATH = os.path.join(WORKSPACE, "The Elder Scrolls V Skyrim - Legendary Edition", "TESV.exe.unpacked.exe")
SO_PATH = os.path.join(WORKSPACE, "project", "recomp", "link", "libTESV.so")
IAT_CATALOG_PATH = os.path.join(WORKSPACE, "project", "audit", "runtime", "iat_266_imports_catalog.json")
OUT_JSON = os.path.join(WORKSPACE, "project", "audit", "runtime", "winmain_static_deps.json")
OUT_MD = os.path.join(WORKSPACE, "project", "reports", "M05-C11-WINMAIN-STATIC-DEPS.md")

WINMAIN_VA = 0x0069D1D0
MAX_DEPTH = 5
MAX_BYTES_PER_FUNC = 8192


def classify_dll_domain(dll_upper):
    if dll_upper in ("D3D9.DLL", "D3DX9_42.DLL", "OPENGL32.DLL"):
        return "GRAPHICS_D3D9_FUTURE (DXVK Sarek / MALVYR 9)"
    if dll_upper in ("X3DAUDIO1_7.DLL", "DSOUND.DLL", "WINMM.DLL"):
        return "AUDIO_FUTURE"
    if dll_upper in ("BINKW32.DLL",):
        return "VIDEO_BINK_FUTURE"
    if dll_upper in ("STEAM_API.DLL",):
        return "STEAM_API_FUTURE"
    if dll_upper in ("USER32.DLL", "GDI32.DLL", "DINPUT8.DLL", "XINPUT1_3.DLL", "SHELL32.DLL", "OLE32.DLL", "COMCTL32.DLL"):
        return "WINDOWING_INPUT_SHELL"
    return "WIN32_CORE_OS"


def main():
    t0 = time.time()
    print("=== M05-C11 STATIC-ONLY WINMAIN (0x0069D1D0) DEPENDENCY ANALYSIS ===")

    pe = pefile.PE(PE_PATH, fast_load=False)
    img_base = pe.OPTIONAL_HEADER.ImageBase
    text_sec = [s for s in pe.sections if s.Name.startswith(b".text")][0]
    text_start = img_base + text_sec.VirtualAddress
    text_end = text_start + text_sec.Misc_VirtualSize
    text_raw = text_sec.PointerToRawData

    # Load ELF .symtab
    so_funcs = set()
    with open(SO_PATH, "rb") as fp:
        elf = ELFFile(fp)
        symtab = elf.get_section_by_name(".symtab")
        if symtab:
            for sym in symtab.iter_symbols():
                if sym.name and sym.name.startswith("sub_") and len(sym.name) == 12 and sym["st_shndx"] != "SHN_UNDEF":
                    try:
                        so_funcs.add(int(sym.name[4:], 16))
                    except ValueError:
                        pass

    # Load M05-C08 IAT catalog
    iat_by_va = {}
    with open(IAT_CATALOG_PATH, "r", encoding="utf-8") as fp:
        cat = json.load(fp)
        for item in cat.get("imports", []):
            va = int(item["iat_va"], 16)
            iat_by_va[va] = {
                "va": item["iat_va"],
                "dll": item["dll"].upper(),
                "name": item["name"],
                "status": item["classification"],
            }

    md = Cs(CS_ARCH_X86, CS_MODE_32)
    md.detail = True

    def read_text(va, nbytes):
        if not (text_start <= va < text_end):
            return b""
        avail = min(nbytes, text_end - va)
        off = va - text_start + text_raw
        return bytes(pe.__data__[off:off + avail])

    # Static BFS from WinMain up to MAX_DEPTH (bounded by known function boundaries)
    sorted_so = sorted(so_funcs)
    import bisect

    def func_span(va):
        idx = bisect.bisect_right(sorted_so, va)
        nxt = sorted_so[idx] if idx < len(sorted_so) else text_end
        return min(nxt - va, MAX_BYTES_PER_FUNC) if nxt > va else 512

    visited = {WINMAIN_VA: 0}
    queue = deque([(WINMAIN_VA, 0)])

    direct_callees_present = set()
    direct_callees_missing = set()
    winmain_direct_callees = []
    iat_refs = {}  # iat_va -> {"min_depth": d, "callers": set()}
    indirect_reg_or_vtable_sites = []

    while queue:
        fn_va, depth = queue.popleft()
        span = func_span(fn_va)
        code = read_text(fn_va, span)
        if not code:
            continue

        for insn in md.disasm(code, fn_va):
            if insn.mnemonic == "int3":
                # Stop at inter-function padding after first instruction
                if insn.address > fn_va:
                    break
            if insn.mnemonic == "call" and len(insn.operands) == 1:
                op = insn.operands[0]
                if op.type == CS_OP_IMM:
                    tgt = op.imm & 0xFFFFFFFF
                    if text_start <= tgt < text_end:
                        if depth == 0:
                            winmain_direct_callees.append(f"0x{tgt:08X}")
                        if tgt in so_funcs:
                            direct_callees_present.add(tgt)
                        else:
                            direct_callees_missing.add(tgt)
                        if depth < MAX_DEPTH and tgt not in visited:
                            visited[tgt] = depth + 1
                            queue.append((tgt, depth + 1))
                elif op.type == CS_OP_MEM and op.mem.base == 0 and op.mem.index == 0:
                    disp = op.mem.disp & 0xFFFFFFFF
                    if disp in iat_by_va:
                        rec = iat_refs.setdefault(disp, {"min_depth": depth, "callers": set()})
                        rec["min_depth"] = min(rec["min_depth"], depth)
                        rec["callers"].add(f"0x{fn_va:08X}")
                    else:
                        indirect_reg_or_vtable_sites.append({
                            "caller_va": f"0x{fn_va:08X}",
                            "insn_va": f"0x{insn.address:08X}",
                            "depth": depth,
                            "insn": f"{insn.mnemonic} {insn.op_str}",
                            "kind": "INDIRECT_MEM_PTR",
                        })
                else:
                    indirect_reg_or_vtable_sites.append({
                        "caller_va": f"0x{fn_va:08X}",
                        "insn_va": f"0x{insn.address:08X}",
                        "depth": depth,
                        "insn": f"{insn.mnemonic} {insn.op_str}",
                        "kind": "VTABLE_OR_REG_CALL" if op.type in (CS_OP_MEM, CS_OP_REG) else "OTHER_INDIRECT",
                    })
            elif insn.mnemonic == "jmp" and len(insn.operands) == 1:
                op = insn.operands[0]
                if op.type == CS_OP_IMM:
                    tgt = op.imm & 0xFFFFFFFF
                    # Interprocedural tail-call jmp rel32: target lies outside current function span
                    if text_start <= tgt < text_end and not (fn_va <= tgt < fn_va + span):
                        if depth == 0:
                            winmain_direct_callees.append(f"0x{tgt:08X}")
                        if tgt in so_funcs:
                            direct_callees_present.add(tgt)
                        else:
                            direct_callees_missing.add(tgt)
                        if depth < MAX_DEPTH and tgt not in visited:
                            visited[tgt] = depth + 1
                            queue.append((tgt, depth + 1))
                elif op.type == CS_OP_MEM and op.mem.base == 0 and op.mem.index == 0:
                    disp = op.mem.disp & 0xFFFFFFFF
                    if disp in iat_by_va:
                        rec = iat_refs.setdefault(disp, {"min_depth": depth, "callers": set()})
                        rec["min_depth"] = min(rec["min_depth"], depth)
                        rec["callers"].add(f"0x{fn_va:08X}")

    # Organize IAT dependencies by status & subsystem domain
    iat_dep_list = []
    status_counts = {}
    domain_counts = {}
    for va, info in sorted(iat_refs.items()):
        cat_item = iat_by_va[va]
        dll = cat_item["dll"]
        st = cat_item["status"]
        dom = classify_dll_domain(dll)
        status_counts[st] = status_counts.get(st, 0) + 1
        domain_counts[dom] = domain_counts.get(dom, 0) + 1
        iat_dep_list.append({
            "va": f"0x{va:08X}",
            "dll": dll,
            "name": cat_item["name"],
            "status": st,
            "domain": dom,
            "min_depth": info["min_depth"],
            "caller_count": len(info["callers"]),
            "sample_callers": sorted(info["callers"])[:5],
        })

    # Full PE external subsystem summary (across all 266 imports for Mission 06 planning)
    all_external_domains = {}
    for va, item in sorted(iat_by_va.items()):
        dom = classify_dll_domain(item["dll"])
        if dom != "WIN32_CORE_OS":
            all_external_domains.setdefault(dom, []).append(f"{item['dll']}!{item['name']} ({item['status']})")

    report = {
        "generated_at": time.strftime("%Y-%m-%d %H:%M:%S"),
        "analysis_mode": "STATIC_ONLY_NO_EXECUTION",
        "root_va": f"0x{WINMAIN_VA:08X}",
        "max_depth": MAX_DEPTH,
        "functions_visited": len(visited),
        "winmain_direct_callee_count": len(set(winmain_direct_callees)),
        "direct_callees_present_in_elf": len(direct_callees_present),
        "direct_callees_missing_in_elf": len(direct_callees_missing),
        "missing_direct_callees": [f"0x{va:08X}" for va in sorted(direct_callees_missing)],
        "indirect_or_vtable_sites_count": len(indirect_reg_or_vtable_sites),
        "indirect_sites_depth0_winmain": [s for s in indirect_reg_or_vtable_sites if s["depth"] == 0],
        "iat_apis_reached_total": len(iat_dep_list),
        "iat_reached_by_status": status_counts,
        "iat_reached_by_domain": domain_counts,
        "iat_dependencies": iat_dep_list,
        "full_pe_future_subsystems": {k: len(v) for k, v in sorted(all_external_domains.items())},
        "elapsed_sec": round(time.time() - t0, 3),
    }

    os.makedirs(os.path.dirname(OUT_JSON), exist_ok=True)
    with open(OUT_JSON, "w", encoding="utf-8") as fp:
        json.dump(report, fp, indent=2)

    os.makedirs(os.path.dirname(OUT_MD), exist_ok=True)
    with open(OUT_MD, "w", encoding="utf-8") as fp:
        fp.write("# SKYRECOM LE — M05-C11: ANÁLISE ESTÁTICA DE DEPENDÊNCIAS DA WINMAIN (`sub_0069D1D0`)\n\n")
        fp.write(f"**Data:** {report['generated_at']}  \n")
        fp.write("**Modo:** Análise estática pura sobre `TESV.exe.unpacked.exe` e `libTESV.so` (**ZERO execução da WinMain ou de Skyrim**).  \n")
        fp.write(f"**Profundidade controlada:** `depth = 0..{MAX_DEPTH}`  \n\n")
        fp.write("## 1. Resumo do Grafo Estático\n\n")
        fp.write("| Métrica | Valor |\n| :--- | ---: |\n")
        fp.write(f"| Funções visitadas (depth <= {MAX_DEPTH}) | {report['functions_visited']:,} |\n")
        fp.write(f"| Callees diretos imediatos de `WinMain` (depth 0) | {report['winmain_direct_callee_count']:,} |\n")
        fp.write(f"| Callees diretos presentes em `libTESV.so` | {report['direct_callees_present_in_elf']:,} |\n")
        fp.write(f"| Callees diretos AUSENTES em `libTESV.so` | {report['direct_callees_missing_in_elf']:,} |\n")
        fp.write(f"| Sítios de chamada indireta / vtable (depth <= {MAX_DEPTH}) | {report['indirect_or_vtable_sites_count']:,} |\n")
        fp.write(f"| APIs Win32/externas alcançadas diretamente via IAT | {report['iat_apis_reached_total']:,} |\n\n")

        fp.write("## 2. APIs IAT Alcançadas por Status (M05-C08)\n\n")
        fp.write("| Status | Quantidade |\n| :--- | ---: |\n")
        for st, n in sorted(status_counts.items()):
            fp.write(f"| `{st}` | {n} |\n")

        fp.write("\n## 3. Dependências Externas Futuras (Missão 06+)\n\n")
        fp.write("| Domínio | Alcançadas em depth <= 5 | Total na IAT de TESV.exe |\n| :--- | ---: | ---: |\n")
        all_doms = sorted(set(domain_counts.keys()) | set(report["full_pe_future_subsystems"].keys()))
        for dom in all_doms:
            fp.write(f"| `{dom}` | {domain_counts.get(dom, 0)} | {report['full_pe_future_subsystems'].get(dom, '-')} |\n")

        fp.write("\n## 4. APIs IAT Alcançadas Diretamente na Própria WinMain (depth = 0)\n\n")
        fp.write("| VA IAT | DLL | API | Status M05-C08 | Domínio |\n| :--- | :--- | :--- | :--- | :--- |\n")
        for item in iat_dep_list:
            if item["min_depth"] == 0:
                fp.write(f"| `{item['va']}` | `{item['dll']}` | `{item['name']}` | `{item['status']}` | `{item['domain']}` |\n")

        if direct_callees_missing:
            fp.write("\n## 5. Callees Diretos Ausentes em `libTESV.so`\n\n")
            for va in sorted(direct_callees_missing)[:50]:
                fp.write(f"- `0x{va:08X}`\n")

    print(f"Visited {report['functions_visited']:,} functions (depth <= {MAX_DEPTH}) in {report['elapsed_sec']}s:")
    print(f"  Direct callees present : {report['direct_callees_present_in_elf']:,}")
    print(f"  Direct callees missing : {report['direct_callees_missing_in_elf']:,}")
    print(f"  Indirect/vtable sites  : {report['indirect_or_vtable_sites_count']:,} (depth 0: {len(report['indirect_sites_depth0_winmain'])})")
    print(f"  IAT APIs reached       : {report['iat_apis_reached_total']:,} -> {status_counts}")
    print(f"  Saved JSON: {OUT_JSON}")
    print(f"  Saved MD  : {OUT_MD}")


if __name__ == "__main__":
    main()
