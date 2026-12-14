import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import os
import sys
import json
import pefile

PE_PATH = _os.path.join(_SKYRECOM_WS, 'The Elder Scrolls V Skyrim - Legendary Edition', 'TESV.exe.unpacked.exe')
OUT_JSON = _os.path.join(_SKYRECOM_WS, 'project', 'audit', 'runtime', 'pe_imports_catalog.json')
OUT_MD = _os.path.join(_SKYRECOM_WS, 'project', 'docs', 'PE-IMPORTS-CLASSIFICATION.md')

def main():
    print("=== D6: CATALOGANDO E CLASSIFICANDO AS 266 IMPORTAÇÕES DO PE ===")
    pe = pefile.PE(PE_PATH, fast_load=True)
    pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_IMPORT']])
    
    total_imports = 0
    dll_imports = {}
    
    for entry in pe.DIRECTORY_ENTRY_IMPORT:
        dll_name = entry.dll.decode('utf-8', 'ignore').upper()
        dll_imports[dll_name] = []
        for imp in entry.imports:
            total_imports += 1
            imp_name = imp.name.decode('utf-8', 'ignore') if imp.name else f"Ordinal_{imp.ordinal}"
            
            # Determine calling convention and priority
            # Win32 APIs are mostly __stdcall (WINAPI)
            call_conv = "__stdcall"
            priority = "MEDIUM"
            status = "NOT_IMPLEMENTED"
            
            # Classify key APIs by functional domain
            if "KERNEL32" in dll_name:
                if any(x in imp_name for x in ["Memory", "Virtual", "Heap", "Alloc", "Free"]):
                    domain = "MEMORY"
                    priority = "CRITICAL"
                elif any(x in imp_name for x in ["Thread", "Process", "Sync", "CriticalSection", "Mutex", "Event", "Wait", "Sleep", "Interlocked"]):
                    domain = "THREAD_SYNC"
                    priority = "CRITICAL"
                elif any(x in imp_name for x in ["File", "Directory", "Path", "Read", "Write", "Seek", "Handle"]):
                    domain = "FILE_IO"
                    priority = "HIGH"
                elif any(x in imp_name for x in ["Tls", "TEB"]):
                    domain = "TLS"
                    priority = "CRITICAL"
                elif any(x in imp_name for x in ["Time", "Tick", "Performance"]):
                    domain = "TIME"
                    priority = "HIGH"
                else:
                    domain = "GENERAL_WIN32"
                    priority = "MEDIUM"
            elif "USER32" in dll_name:
                domain = "WINDOW_INPUT"
                priority = "MEDIUM"
            elif "D3D" in dll_name:
                domain = "GRAPHICS"
                priority = "HIGH"
            elif "XAUDIO" in dll_name or "DSOUND" in dll_name or "X3D" in dll_name:
                domain = "AUDIO"
                priority = "HIGH"
            elif "WSOCK" in dll_name or "WS2" in dll_name:
                domain = "NETWORK"
                priority = "LOW"
            elif "BINK" in dll_name:
                domain = "VIDEO_BINK"
                priority = "MEDIUM"
            else:
                domain = "MISC_SYSTEM"
                priority = "MEDIUM"
                
            dll_imports[dll_name].append({
                "name": imp_name,
                "ordinal": imp.ordinal,
                "address": hex(imp.address),
                "calling_convention": call_conv,
                "domain": domain,
                "priority": priority,
                "status": status
            })

    print(f"Total de DLLs importadas: {len(dll_imports)}")
    print(f"Total de funções de API importadas: {total_imports}")
    for dll, imps in sorted(dll_imports.items()):
        print(f"  {dll:<20}: {len(imps):>3} funções")

    # Save JSON
    os.makedirs(os.path.dirname(OUT_JSON), exist_ok=True)
    with open(OUT_JSON, "w", encoding="utf-8") as f:
        json.dump({
            "total_dlls": len(dll_imports),
            "total_imports": total_imports,
            "imports_by_dll": dll_imports
        }, f, indent=2)

    # Save Markdown
    os.makedirs(os.path.dirname(OUT_MD), exist_ok=True)
    with open(OUT_MD, "w", encoding="utf-8") as f:
        f.write("# SKYRECOM LE — CATÁLOGO E CLASSIFICAÇÃO DAS IMPORTAÇÕES WIN32 (PE)\n\n")
        f.write(f"**Total de DLLs:** {len(dll_imports)}  \n")
        f.write(f"**Total de Funções Importadas:** {total_imports}  \n\n")
        f.write("## 1. Resumo por DLL\n\n")
        f.write("| DLL | Quantidade de APIs | Domínio Funcional Predominante | Prioridade na Fundação |\n")
        f.write("| :--- | :--- | :--- | :--- |\n")
        for dll, imps in sorted(dll_imports.items(), key=lambda x: -len(x[1])):
            dom = imps[0]["domain"]
            prio = imps[0]["priority"]
            f.write(f"| `{dll}` | **{len(imps)}** | {dom} | {prio} |\n")
        f.write("\n## 2. Detalhamento das Importações por DLL\n\n")
        for dll, imps in sorted(dll_imports.items()):
            f.write(f"### {dll} ({len(imps)} APIs)\n\n")
            f.write("| Função | Endereço IAT | Domínio | Prioridade | Estado |\n")
            f.write("| :--- | :--- | :--- | :--- | :--- |\n")
            for imp in imps:
                f.write(f"| `{imp['name']}` | `{imp['address']}` | `{imp['domain']}` | `{imp['priority']}` | `{imp['status']}` |\n")
            f.write("\n")

    print(f"Relatório salvo em: {OUT_MD}")
    print(f"JSON salvo em: {OUT_JSON}")

if __name__ == "__main__":
    main()
