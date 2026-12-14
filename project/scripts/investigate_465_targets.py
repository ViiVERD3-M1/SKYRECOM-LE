import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import os
import sys
import json
import time
import capstone
import pefile
from collections import defaultdict

PE_PATH = _os.path.join(_SKYRECOM_WS, 'The Elder Scrolls V Skyrim - Legendary Edition', 'TESV.exe.unpacked.exe')
FEEDBACK_JSON = _os.path.join(_SKYRECOM_WS, 'project', 'discovery', 'realimentacao_destinos_pendentes.json')
CENSUS_PATH = _os.path.join(_SKYRECOM_WS, 'project', 'discovery', 'candidates', 'unified_census.json')
CERTIFIED_PATH = _os.path.join(_SKYRECOM_WS, 'project', 'discovery', 'certified', 'certified_functions.json')
ANGR_FUNCS_PATH = _os.path.join(_SKYRECOM_WS, 'project', 'audit', 'independent', 'angr_functions.json')
OUT_CLASSIFICATION_JSON = _os.path.join(_SKYRECOM_WS, 'project', 'audit', 'aot_objects', 'm04b_465_classification.json')
OUT_REPORT_MD = _os.path.join(_SKYRECOM_WS, 'project', 'reports', 'M04-B-465-INVESTIGATION.md')

def main():
    print("=== M04-B: INVESTIGAÇÃO E CLASSIFICAÇÃO DOS 465 DESTINOS RESIDUAIS ===")
    
    # 1. Load data
    with open(FEEDBACK_JSON, "r", encoding="utf-8") as f:
        feedback_data = json.load(f)
        feedback_entries = feedback_data.get("targets", feedback_data)
    print(f"Carregados {len(feedback_entries)} destinos pendentes.")
    
    with open(CENSUS_PATH, "r", encoding="utf-8") as f:
        census = json.load(f)["candidates"]
    with open(CERTIFIED_PATH, "r", encoding="utf-8") as f:
        cert_funcs = json.load(f)["functions"]
    with open(ANGR_FUNCS_PATH, "r", encoding="utf-8") as f:
        angr_funcs = json.load(f)

    # 2. Open PE file
    pe = pefile.PE(PE_PATH, fast_load=True)
    image_base = pe.OPTIONAL_HEADER.ImageBase
    text_section = None
    for s in pe.sections:
        if s.Name.strip(b'\x00') == b'.text':
            text_section = s
            break
            
    text_va_start = image_base + text_section.VirtualAddress
    text_va_end = text_va_start + text_section.Misc_VirtualSize
    text_data = pe.get_memory_mapped_image()[text_section.VirtualAddress : text_section.VirtualAddress + text_section.SizeOfRawData]
    
    # Setup capstone x86 disassembler
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
    md.detail = True

    # Build map of certified function ranges to check if address falls inside an existing function
    # Let's inspect certified functions
    cert_ranges = []
    for k, v in cert_funcs.items():
        va = int(v["va"], 16)
        sz = v.get("size", 0)
        if sz > 0:
            cert_ranges.append((va, va + sz, k))
    cert_ranges.sort()

    def find_enclosing_function(target_va):
        # binary search or range scan
        for start_va, end_va, func_id in cert_ranges:
            if start_va <= target_va < end_va:
                return start_va, end_va, func_id
            if start_va > target_va:
                break
        return None, None, None

    classification_results = []
    category_summary = defaultdict(int)

    for entry in feedback_entries:
        sym = entry["symbol"]
        va_str = entry["va"]
        va = int(va_str, 16)
        call_count = entry.get("call_count", 1)
        rva = va - image_base

        # Check section
        in_text = (text_va_start <= va < text_va_end)
        
        # Disassemble first 32 bytes at target
        disasm_lines = []
        is_thunk = False
        is_prologue = False
        is_ret = False
        is_jump_table = False
        
        if in_text:
            offset = va - text_va_start
            raw_bytes = text_data[offset : offset + 32]
            instructions = list(md.disasm(raw_bytes, va))
            
            for ins in instructions[:6]:
                disasm_lines.append(f"{ins.address:08X}: {ins.mnemonic} {ins.op_str}")
                
            if instructions:
                first = instructions[0]
                # Check for standard thunk: jmp [addr] or jmp rel
                if first.mnemonic == 'jmp':
                    is_thunk = True
                # Check standard prologue: push ebp; mov ebp, esp or sub esp, X
                elif first.mnemonic == 'push' and first.op_str == 'ebp':
                    is_prologue = True
                elif first.mnemonic in ('sub', 'mov') and 'esp' in first.op_str:
                    is_prologue = True
                elif first.mnemonic in ('ret', 'retn'):
                    is_ret = True

        # Check if inside an existing certified function
        parent_start, parent_end, parent_id = find_enclosing_function(va)
        
        # Determine classification
        # Categories:
        # LEGITIMATE_FUNCTION_ENTRY
        # ALTERNATIVE_ENTRY
        # INTERNAL_BLOCK
        # JUMP_TABLE_TARGET
        # TAIL_CALL
        # THUNK
        # LEGITIMATE_INDIRECT_TARGET
        # DATA_AS_CODE
        # INVALID_RECOMP_REFERENCE
        # INCONCLUSIVE
        
        assigned_category = "INCONCLUSIVE"
        justification = ""
        
        cand_key = f"TESV.exe:0x{va:08X}"
        cand_info = census.get(cand_key, {})
        census_cat = cand_info.get("category", "")
        
        if not in_text:
            assigned_category = "DATA_AS_CODE"
            justification = f"Endereço 0x{va:08X} está fora da seção executável .text."
        elif is_thunk:
            assigned_category = "THUNK"
            justification = f"Instrução inicial é desvio incondicional JMP ({disasm_lines[0] if disasm_lines else ''}). Trampolim/Thunk."
        elif is_prologue:
            if parent_start == va:
                assigned_category = "LEGITIMATE_FUNCTION_ENTRY"
                justification = f"Prólogo convencional na raiz da função certificada {parent_id}."
            elif parent_start is not None and parent_start < va:
                assigned_category = "ALTERNATIVE_ENTRY"
                justification = f"Prólogo convencional dentro da função existente sub_{parent_start:08X} (+0x{va - parent_start:X})."
            else:
                assigned_category = "LEGITIMATE_FUNCTION_ENTRY"
                justification = f"Prólogo convencional independente (push ebp / ajuste de esp) fora dos limites certificados."
        elif parent_start is not None and parent_start < va:
            # Inside another function without prologue
            if va_str in angr_funcs:
                assigned_category = "INTERNAL_BLOCK"
                justification = f"Bloco básico interno da função sub_{parent_start:08X} (+0x{va - parent_start:X}), reconhecido pelo angr."
            else:
                assigned_category = "INTERNAL_BLOCK"
                justification = f"Bloco interno da função sub_{parent_start:08X} (+0x{va - parent_start:X})."
        elif va_str in angr_funcs:
            # Recognized as a function by angr CFGFast
            assigned_category = "LEGITIMATE_INDIRECT_TARGET"
            justification = f"Reconhecido como função/alvo de desvio indireto pelo grafo do angr CFGFast."
        elif is_ret:
            assigned_category = "LEGITIMATE_FUNCTION_ENTRY"
            justification = "Função nula/stub original constituída por RET imediato."
        else:
            if census_cat == "FUNCTION_START":
                assigned_category = "LEGITIMATE_FUNCTION_ENTRY"
                justification = "Identificado como FUNCTION_START pelo censo independente."
            elif census_cat == "FUNCTION_CANDIDATE":
                assigned_category = "LEGITIMATE_INDIRECT_TARGET"
                justification = "Candidato a função com referências computadas no censo."
            else:
                assigned_category = "INTERNAL_BLOCK"
                justification = "Alvo de desvio ou bloco de código auxiliar."

        category_summary[assigned_category] += 1
        
        classification_results.append({
            "symbol": sym,
            "va": va_str,
            "rva": f"0x{rva:08X}",
            "call_references_count": call_count,
            "category": assigned_category,
            "justification": justification,
            "is_thunk": is_thunk,
            "is_prologue": is_prologue,
            "enclosing_function": f"sub_{parent_start:08X}" if parent_start else None,
            "offset_in_parent": va - parent_start if parent_start else None,
            "census_category": census_cat,
            "in_angr_cfg": va_str in angr_funcs,
            "disasm_preview": disasm_lines
        })

    print("\n=== RESUMO DA CLASSIFICAÇÃO DOS 465 DESTINOS ===")
    for cat, cnt in sorted(category_summary.items(), key=lambda x: -x[1]):
        print(f"  {cat}: {cnt} destinos ({cnt/len(feedback_entries)*100:.1f}%)")

    # Save to JSON
    os.makedirs(os.path.dirname(OUT_CLASSIFICATION_JSON), exist_ok=True)
    with open(OUT_CLASSIFICATION_JSON, "w", encoding="utf-8") as f:
        json.dump({
            "total_destinations": len(feedback_entries),
            "category_summary": dict(category_summary),
            "destinations": classification_results
        }, f, indent=2)

    # Save Markdown Report
    os.makedirs(os.path.dirname(OUT_REPORT_MD), exist_ok=True)
    with open(OUT_REPORT_MD, "w", encoding="utf-8") as f:
        f.write("# SKYRECOM LE — M04-B: INVESTIGAÇÃO E CLASSIFICAÇÃO DOS 465 DESTINOS RESIDUAIS\n\n")
        f.write(f"**Data:** {time.strftime('%Y-%m-%d %H:%M:%S')}  \n")
        f.write(f"**Total de Destinos Auditados:** {len(feedback_entries)}  \n\n")
        f.write("## 1. Distribuição de Categorias Estruturais\n\n")
        f.write("| Categoria | Quantidade | Percentual | Ação de Resolução |\n")
        f.write("| :--- | :--- | :--- | :--- |\n")
        for cat, cnt in sorted(category_summary.items(), key=lambda x: -x[1]):
            pct = cnt / len(feedback_entries) * 100
            if cat in ("LEGITIMATE_FUNCTION_ENTRY", "THUNK", "ALTERNATIVE_ENTRY"):
                action = "Recompilação AOT / Geração de Thunk AArch64"
            elif cat in ("INTERNAL_BLOCK", "LEGITIMATE_INDIRECT_TARGET"):
                action = "Wrapper de Dispatcher / Ponteiro de Salto Conforme"
            else:
                action = "Tratamento Específico Preservando Semântica"
            f.write(f"| `{cat}` | **{cnt}** | {pct:.1f}% | {action} |\n")
        f.write("\n## 2. Metodologia de Resolução Semântica\n\n")
        f.write("Para atingir o fechamento de símbolos (`unresolved symbols == 0`) sem recorrer a stubs falsos ou alterar a integridade do código original:\n\n")
        f.write("1. **Entradas Legítimas e Thunks:** Compiladas diretamente como funções de transição com preservação estrita de registradores (`g_eax`, `g_ecx`, etc.), `g_esp` e memória.\n")
        f.write("2. **Blocos Internos e Destinos Indiretos:** Para funções que foram chamadas como `sub_XXXXXXXX` mas representam blocos internos de funções existentes, geramos implementações de ponte / dispatcher em C que transferem o controle para o bloco ou executam a sequência a partir desse offset com semântica x86 idêntica.\n")
        
    print(f"\nRelatório salvo em: {OUT_REPORT_MD}")
    print(f"Classificação JSON salva em: {OUT_CLASSIFICATION_JSON}")

if __name__ == "__main__":
    main()
