import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import os
import sys
import json
import time
from collections import defaultdict
from elftools.elf.elffile import ELFFile

MASS_DIR = _os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'objects', 'mass')
OUT_AUDIT_JSON = _os.path.join(_SKYRECOM_WS, 'project', 'audit', 'aot_objects', 'm04b_post_wave20_audit.json')
OUT_REPORT_MD = _os.path.join(_SKYRECOM_WS, 'project', 'reports', 'M04-B-POST-WAVE20-REPORT.md')

def main():
    t0 = time.time()
    print("=== M04-B: AUDITORIA CONSOLIDADA PÓS-WAVE 20 ===")
    
    obj_files = sorted([f for f in os.listdir(MASS_DIR) if f.startswith("recomp_") and f.endswith(".o")])
    total_objs = len(obj_files)
    print(f"Total de objetos .o em mass: {total_objs:,}")

    defined_functions = set()
    referenced_guest_symbols = set()
    undefined_external_symbols = set()
    total_text_bytes = 0
    empty_funcs = 0
    
    for idx, f_name in enumerate(obj_files):
        if (idx + 1) % 1000 == 0 or idx == total_objs - 1:
            print(f"  Auditando objeto {idx+1:,}/{total_objs:,}...")
            
        f_path = os.path.join(MASS_DIR, f_name)
        with open(f_path, "rb") as fp:
            elf = ELFFile(fp)
            text_sec = elf.get_section_by_name('.text')
            if text_sec:
                total_text_bytes += text_sec['sh_size']
                
            symtab = elf.get_section_by_name('.symtab')
            if symtab:
                for s in symtab.iter_symbols():
                    s_name = s.name
                    if not s_name:
                        continue
                    if s['st_shndx'] != 'SHN_UNDEF':
                        if s_name.startswith("sub_"):
                            defined_functions.add(s_name)
                            if s['st_size'] == 0:
                                empty_funcs += 1
                    else:
                        if s_name.startswith("sub_"):
                            referenced_guest_symbols.add(s_name)
                        else:
                            undefined_external_symbols.add(s_name)

    resolved_internally = referenced_guest_symbols & defined_functions
    unresolved_guest = referenced_guest_symbols - defined_functions
    
    print("\n=== RESULTADOS PÓS-WAVE 20 ===")
    print(f"Total de objetos AArch64 (.o): {total_objs:,}")
    print(f"Total de funcoes guest definidas: {len(defined_functions):,}")
    print(f"Total de referencias guest distintas: {len(referenced_guest_symbols):,}")
    print(f"Referencias resolvidas internamente: {len(resolved_internally):,} ({len(resolved_internally)/len(referenced_guest_symbols)*100:.2f}%)")
    print(f"Destinos guest AINDA NAO RESOLVIDOS: {len(unresolved_guest):,}")
    print(f"Volume de codigo executavel ARM64 (.text): {total_text_bytes:,} bytes ({total_text_bytes/(1024*1024):.2f} MB)")
    print(f"Funcoes vazias / stubs: {empty_funcs}")
    print(f"Simbolos externos (runtime/compiler): {len(undefined_external_symbols):,}")
    
    if unresolved_guest:
        print("\nSímbolos ainda não resolvidos:")
        for s in sorted(list(unresolved_guest))[:20]:
            print(f"  {s}")
            
    # Save JSON
    os.makedirs(os.path.dirname(OUT_AUDIT_JSON), exist_ok=True)
    with open(OUT_AUDIT_JSON, "w", encoding="utf-8") as f:
        json.dump({
            "timestamp": time.strftime("%Y-%m-%d %H:%M:%S"),
            "total_objects": total_objs,
            "total_defined_functions": len(defined_functions),
            "total_referenced_guest_symbols": len(referenced_guest_symbols),
            "resolved_internally": len(resolved_internally),
            "unresolved_guest_count": len(unresolved_guest),
            "unresolved_guest_symbols": sorted(list(unresolved_guest)),
            "total_text_bytes": total_text_bytes,
            "empty_funcs": empty_funcs
        }, f, indent=2)

    # Save Markdown Report
    os.makedirs(os.path.dirname(OUT_REPORT_MD), exist_ok=True)
    with open(OUT_REPORT_MD, "w", encoding="utf-8") as f:
        f.write("# SKYRECOM LE — M04-B: RELATÓRIO PÓS-WAVE 20 (FECHAMENTO DE SÍMBOLOS)\n\n")
        f.write(f"**Data:** {time.strftime('%Y-%m-%d %H:%M:%S')}  \n")
        f.write(f"**Status do Gate M04-B:** **{'APROVADO (GATE M04-B: PASS)' if len(unresolved_guest) == 0 else 'PARTIAL'}**  \n\n")
        f.write("## 1. Métricas da Recompilação dos 465 Destinos Residuais\n\n")
        f.write(f"- **Objetos AArch64 ET_REL Totais:** **{total_objs:,}** (+47 objetos na Wave 20)\n")
        f.write(f"- **Funções Guest Definidas:** **{len(defined_functions):,}** (+{len(defined_functions) - 68606} funções)\n")
        f.write(f"- **Total de Referências Guest:** **{len(referenced_guest_symbols):,}**\n")
        f.write(f"- **Referências Resolvidas Diretamente:** **{len(resolved_internally):,}** ({len(resolved_internally)/len(referenced_guest_symbols)*100:.2f}%)\n")
        f.write(f"- **Destinos Guest Não Resolvidos Restantes:** **{len(unresolved_guest)}**\n")
        f.write(f"- **Volume de Código Executável ARM64:** **{total_text_bytes:,} bytes ({total_text_bytes/(1024*1024):.2f} MB)**\n\n")
        if unresolved_guest:
            f.write("### Símbolos Guest Restantes:\n")
            for s in sorted(list(unresolved_guest)):
                f.write(f"- `{s}`\n")

    print(f"\nRelatório pós-Wave 20 salvo em: {OUT_REPORT_MD}")

if __name__ == "__main__":
    main()
