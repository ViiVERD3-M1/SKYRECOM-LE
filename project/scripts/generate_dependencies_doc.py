import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import os
import json
import pefile

GAME_DIR = _os.path.join(_SKYRECOM_WS, 'The Elder Scrolls V Skyrim - Legendary Edition')
PE_PATH = os.path.join(GAME_DIR, "TESV.exe.unpacked.exe")
OUT_MD = _os.path.join(_SKYRECOM_WS, 'project', 'docs', 'PE-DEPENDENCIES.md')

def generate_pe_dependencies():
    pe = pefile.PE(PE_PATH, fast_load=False)
    
    # 1. Physical directory inventory
    phys_files = os.listdir(GAME_DIR)
    data_dir = os.path.join(GAME_DIR, "Data")
    data_files = os.listdir(data_dir) if os.path.exists(data_dir) else []
    
    # 2. Imports from PE
    imports = {}
    if hasattr(pe, 'DIRECTORY_ENTRY_IMPORT'):
        for entry in pe.DIRECTORY_ENTRY_IMPORT:
            dll_name = entry.dll.decode('utf-8', errors='ignore').lower()
            funcs = []
            for imp in entry.imports:
                name = imp.name.decode('utf-8', errors='ignore') if imp.name else f"Ordinal_{imp.ordinal}"
                funcs.append(name)
            imports[dll_name] = funcs
            
    # Check physical presence of imported DLLs
    dll_status = {}
    for dll in imports.keys():
        present_in_dir = any(f.lower() == dll for f in phys_files)
        dll_status[dll] = "Present in GAME_DIR" if present_in_dir else "System / OS DLL"
        
    # Categorize functions
    categories = {
        "File & Directory I/O": ["CreateFileA", "ReadFile", "WriteFile", "CloseHandle", "FindFirstFileA", "FindNextFileA", "CreateDirectoryA", "SetFilePointer"],
        "Threading & Synchronization": ["CreateThread", "SetThreadPriority", "InitializeCriticalSection", "EnterCriticalSection", "LeaveCriticalSection", "CreateEventA", "SetEvent", "WaitForSingleObject"],
        "Memory Management": ["VirtualAlloc", "VirtualFree", "VirtualProtect", "HeapAlloc", "HeapFree", "GetProcessHeap"],
        "Windowing & Input": ["CreateWindowExA", "ShowWindow", "UpdateWindow", "DefWindowProcA", "PeekMessageA", "DispatchMessageA", "DirectInput8Create"],
        "Direct3D 9 & Rendering": ["D3DPERF_SetOptions", "D3DXCreateTextureFromFileInMemory", "D3DXCompileShader"],
        "Audio & Video": ["X3DAudioInitialize", "X3DAudioCalculate", "_BinkOpen@8", "_BinkDoFrame@4", "_BinkCopyToBufferRect@44"],
        "Network & Sockets": ["socket", "recv", "send", "gethostbyname", "WSAStartup"],
        "Registry & Shell": ["RegOpenKeyExA", "RegQueryValueExA", "SHGetFolderPathA", "ShellExecuteA"],
        "Steam Integration": ["SteamAPI_Init", "SteamAPI_RunCallbacks", "SteamUserStats"]
    }

    doc = []
    doc.append("# SKYRECOM LE — PE DEPENDENCIES & ASSET MATRIX")
    doc.append("**Revision:** 1.0  ")
    doc.append(f"**Target Executable:** `TESV.exe.unpacked.exe`  ")
    doc.append(f"**Date:** 2026-11-23  \n")
    doc.append("---\n")
    doc.append("## 1. Physical Assets in Installation Directory (`GAME_DIR`)")
    doc.append("### Core Game Files:")
    for f in sorted(phys_files):
        if not os.path.isdir(os.path.join(GAME_DIR, f)):
            sz = os.path.getsize(os.path.join(GAME_DIR, f))
            doc.append(f"- `{f}` ({sz:,} bytes)")
            
    doc.append("\n### Data Folder Assets (`GAME_DIR/Data`):")
    for f in sorted(data_files):
        p = os.path.join(data_dir, f)
        if os.path.isdir(p):
            doc.append(f"- `[{f}/]` (directory)")
        else:
            sz = os.path.getsize(p)
            doc.append(f"- `{f}` ({sz:,} bytes)")
            
    doc.append("\n---\n")
    doc.append("## 2. Imported Dynamic Link Libraries (IAT)")
    doc.append("| DLL Name | Function Count | Location Status | Role in Skyrim LE |")
    doc.append("| :--- | :--- | :--- | :--- |")
    for dll, funcs in sorted(imports.items()):
        status = dll_status[dll]
        role = "System"
        if "d3d" in dll: role = "Direct3D 9 Graphics"
        elif "bink" in dll: role = "Bink Video Player"
        elif "x3d" in dll or "winmm" in dll: role = "Audio & Multimedia"
        elif "steam" in dll: role = "Steam DRM/Stats API"
        elif "dinput" in dll or "xinput" in dll: role = "Game Controller / Input"
        elif "wsock" in dll: role = "WinSock Networking"
        elif "shell" in dll or "advapi" in dll: role = "Shell / Registry"
        elif "kernel" in dll: role = "Base Win32 OS Runtime"
        elif "user" in dll or "gdi" in dll: role = "Windowing & UI"
        elif "ole" in dll: role = "COM Runtime"
        doc.append(f"| `{dll}` | {len(funcs)} | {status} | {role} |")

    doc.append("\n---\n")
    doc.append("## 3. Imported Functions by Subsystem")
    for dll, funcs in sorted(imports.items()):
        doc.append(f"\n### `{dll}` ({len(funcs)} imports):")
        for fn in sorted(funcs):
            doc.append(f"- `{fn}`")
            
    with open(OUT_MD, "w", encoding="utf-8") as f:
        f.write("\n".join(doc))
        
    print(f"Generated {OUT_MD} with {len(imports)} DLLs and full asset inventory.")

if __name__ == "__main__":
    generate_pe_dependencies()
