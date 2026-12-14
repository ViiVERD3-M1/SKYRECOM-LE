import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import json

with open(_os.path.join(_SKYRECOM_WS, 'project', 'audit', 'runtime', 'pe_imports_catalog.json')) as f:
    cat = json.load(f)

apis_needed = {
    'GetLastError', 'QueryPerformanceCounter', 'GetProcAddress', 'TlsSetValue',
    'TlsFree', 'TlsGetValue', 'TlsAlloc', 'GetTickCount', 'GetCurrentProcessId',
    'GetEnvironmentStringsW', 'FreeEnvironmentStringsW', 'GetEnvironmentStrings',
    'FreeEnvironmentStringsA', 'GetFileType', 'SetHandleCount', 'HeapCreate',
    'GetStdHandle', 'GetModuleHandleW', 'GetStartupInfoA', 'GetSystemTimeAsFileTime',
    'WideCharToMultiByte', 'GetCurrentThreadId', 'GetCommandLineA', 'GetModuleFileNameA'
}

matches = []
for dll, imps in cat['imports_by_dll'].items():
    for imp in imps:
        if imp['name'] in apis_needed:
            matches.append((int(imp['address'], 16), imp['name'], dll))

for addr, name, dll in sorted(matches):
    print(f"0x{addr:08X}: {dll}!{name}")
