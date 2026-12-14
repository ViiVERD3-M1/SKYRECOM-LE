import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import json
import os

CATALOG_PATH = _os.path.join(_SKYRECOM_WS, 'project', 'audit', 'runtime', 'pe_imports_catalog.json')
OUT_C = _os.path.join(_SKYRECOM_WS, 'project', 'runtime', 'src', 'win32_imports.c')

def main():
    with open(CATALOG_PATH, "r", encoding="utf-8") as f:
        cat = json.load(f)

    # Build map of name -> hex address for KERNEL32 and others
    iat_by_name = {}
    for dll, imps in cat["imports_by_dll"].items():
        for imp in imps:
            iat_by_name[imp["name"]] = int(imp["address"], 16)

    print(f"Total IAT entries indexed: {len(iat_by_name)}")

    # Write enhanced win32_imports.c
    c_content = r"""#include "skyrecom/win32_imports.h"
#include "skyrecom/memory.h"
#include "skyrecom/tls.h"
#include "skyrecom/sync.h"
#include "skyrecom/vfs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

/* Guest CPU register references */
extern uint32_t g_eax;
extern uint32_t g_esp;
extern uint32_t g_cur_func;

/* Static guest allocations for CRT startup */
static uint32_t s_cmdline_va = 0;
static uint32_t s_env_a_va = 0;
static uint32_t s_env_w_va = 0;

/* Helper to read 32-bit argument from guest stack */
static inline uint32_t get_arg32(int index) {
    /* [esp] is return address, [esp + 4] is arg 0, [esp + 8] is arg 1, etc. */
    uint32_t arg_va = g_esp + 4 + (index * 4);
    uint32_t* ptr = (uint32_t*)guest_to_host(arg_va);
    return ptr ? *ptr : 0;
}

/* Helper to return from __stdcall function with arg_bytes to pop */
static inline void stdcall_return(uint32_t ret_val, int arg_bytes) {
    g_eax = ret_val;
    /* In x86 __stdcall, caller pushes args, callee pops args with 'ret N'.
       Also the return address was at [esp], so total pop is arg_bytes + 4 */
    g_esp += (arg_bytes + 4);
}

/* === KERNEL32 MEMORY BRIDGES === */
static void bridge_VirtualAlloc(void) {
    uint32_t lpAddr = get_arg32(0);
    uint32_t dwSize = get_arg32(1);
    DWORD flAlloc = get_arg32(2);
    DWORD flProt  = get_arg32(3);
    uint32_t res = skyrecom_virtual_alloc(lpAddr, dwSize, flAlloc, flProt);
    stdcall_return(res, 16);
}

static void bridge_VirtualFree(void) {
    uint32_t lpAddr = get_arg32(0);
    uint32_t dwSize = get_arg32(1);
    DWORD dwFree = get_arg32(2);
    BOOL res = skyrecom_virtual_free(lpAddr, dwSize, dwFree);
    stdcall_return(res, 12);
}

static void bridge_VirtualProtect(void) {
    uint32_t lpAddr = get_arg32(0);
    uint32_t dwSize = get_arg32(1);
    DWORD flNew = get_arg32(2);
    uint32_t lpOldVa = get_arg32(3);
    DWORD* lpOld = (DWORD*)guest_to_host(lpOldVa);
    BOOL res = skyrecom_virtual_protect(lpAddr, dwSize, flNew, lpOld);
    stdcall_return(res, 16);
}

static void bridge_HeapCreate(void) {
    /* HeapCreate(flOptions, dwInitialSize, dwMaximumSize) */
    /* Return pseudo heap handle 0x10000000 */
    stdcall_return(0x10000000, 12);
}

static void bridge_HeapAlloc(void) {
    /* HeapAlloc(hHeap, dwFlags, dwBytes) */
    uint32_t dwBytes = get_arg32(2);
    uint32_t res = skyrecom_virtual_alloc(0, dwBytes, MEM_COMMIT, PAGE_READWRITE);
    stdcall_return(res, 12);
}

static void bridge_HeapFree(void) {
    /* HeapFree(hHeap, dwFlags, lpMem) */
    stdcall_return(1, 12);
}

static void bridge_HeapDestroy(void) {
    /* HeapDestroy(hHeap) */
    stdcall_return(1, 4);
}

/* === KERNEL32 TLS BRIDGES === */
static void bridge_TlsAlloc(void) {
    DWORD idx = skyrecom_tls_alloc();
    stdcall_return(idx, 0);
}

static void bridge_TlsFree(void) {
    DWORD idx = get_arg32(0);
    BOOL res = skyrecom_tls_free(idx);
    stdcall_return(res, 4);
}

static void bridge_TlsGetValue(void) {
    DWORD idx = get_arg32(0);
    LPVOID val = skyrecom_tls_get_value(idx);
    stdcall_return((uint32_t)(uintptr_t)val, 4);
}

static void bridge_TlsSetValue(void) {
    DWORD idx = get_arg32(0);
    uint32_t val = get_arg32(1);
    BOOL res = skyrecom_tls_set_value(idx, (LPVOID)(uintptr_t)val);
    stdcall_return(res, 8);
}

static void bridge_GetLastError(void) {
    DWORD err = skyrecom_get_last_error();
    stdcall_return(err, 0);
}

static void bridge_SetLastError(void) {
    DWORD err = get_arg32(0);
    skyrecom_set_last_error(err);
    stdcall_return(0, 4);
}

/* === KERNEL32 SYNC BRIDGES === */
static void bridge_InitializeCriticalSection(void) {
    uint32_t cs_va = get_arg32(0);
    WIN32_CRITICAL_SECTION* cs = (WIN32_CRITICAL_SECTION*)guest_to_host(cs_va);
    skyrecom_init_critical_section(cs);
    stdcall_return(0, 4);
}

static void bridge_InitializeCriticalSectionAndSpinCount(void) {
    uint32_t cs_va = get_arg32(0);
    DWORD dwSpin = get_arg32(1);
    WIN32_CRITICAL_SECTION* cs = (WIN32_CRITICAL_SECTION*)guest_to_host(cs_va);
    skyrecom_init_critical_section_and_spin_count(cs, dwSpin);
    stdcall_return(1, 8);
}

static void bridge_DeleteCriticalSection(void) {
    uint32_t cs_va = get_arg32(0);
    WIN32_CRITICAL_SECTION* cs = (WIN32_CRITICAL_SECTION*)guest_to_host(cs_va);
    skyrecom_delete_critical_section(cs);
    stdcall_return(0, 4);
}

static void bridge_EnterCriticalSection(void) {
    uint32_t cs_va = get_arg32(0);
    WIN32_CRITICAL_SECTION* cs = (WIN32_CRITICAL_SECTION*)guest_to_host(cs_va);
    skyrecom_enter_critical_section(cs);
    stdcall_return(0, 4);
}

static void bridge_LeaveCriticalSection(void) {
    uint32_t cs_va = get_arg32(0);
    WIN32_CRITICAL_SECTION* cs = (WIN32_CRITICAL_SECTION*)guest_to_host(cs_va);
    skyrecom_leave_critical_section(cs);
    stdcall_return(0, 4);
}

static void bridge_TryEnterCriticalSection(void) {
    uint32_t cs_va = get_arg32(0);
    WIN32_CRITICAL_SECTION* cs = (WIN32_CRITICAL_SECTION*)guest_to_host(cs_va);
    BOOL res = skyrecom_try_enter_critical_section(cs);
    stdcall_return(res, 4);
}

static void bridge_CreateEventA(void) {
    BOOL bManual = (BOOL)get_arg32(1);
    BOOL bInit   = (BOOL)get_arg32(2);
    uint32_t name_va = get_arg32(3);
    const char* name = (const char*)guest_to_host(name_va);
    HANDLE h = skyrecom_create_event(bManual, bInit, name);
    stdcall_return((uint32_t)(uintptr_t)h, 16);
}

static void bridge_SetEvent(void) {
    HANDLE h = (HANDLE)(uintptr_t)get_arg32(0);
    BOOL res = skyrecom_set_event(h);
    stdcall_return(res, 4);
}

static void bridge_ResetEvent(void) {
    HANDLE h = (HANDLE)(uintptr_t)get_arg32(0);
    BOOL res = skyrecom_reset_event(h);
    stdcall_return(res, 4);
}

static void bridge_WaitForSingleObject(void) {
    HANDLE h = (HANDLE)(uintptr_t)get_arg32(0);
    DWORD ms = get_arg32(1);
    DWORD res = skyrecom_wait_for_single_object(h, ms);
    stdcall_return(res, 8);
}

static void bridge_Sleep(void) {
    DWORD ms = get_arg32(0);
    skyrecom_sleep(ms);
    stdcall_return(0, 4);
}

static void bridge_InterlockedIncrement(void) {
    uint32_t ptr_va = get_arg32(0);
    LONG volatile* ptr = (LONG volatile*)guest_to_host(ptr_va);
    LONG res = ptr ? skyrecom_interlocked_increment(ptr) : 0;
    stdcall_return((uint32_t)res, 4);
}

static void bridge_InterlockedDecrement(void) {
    uint32_t ptr_va = get_arg32(0);
    LONG volatile* ptr = (LONG volatile*)guest_to_host(ptr_va);
    LONG res = ptr ? skyrecom_interlocked_decrement(ptr) : 0;
    stdcall_return((uint32_t)res, 4);
}

static void bridge_InterlockedExchange(void) {
    uint32_t ptr_va = get_arg32(0);
    LONG val = (LONG)get_arg32(1);
    LONG volatile* ptr = (LONG volatile*)guest_to_host(ptr_va);
    LONG res = ptr ? skyrecom_interlocked_exchange(ptr, val) : 0;
    stdcall_return((uint32_t)res, 8);
}

/* === KERNEL32 FILE I/O BRIDGES === */
static void bridge_CreateFileA(void) {
    uint32_t name_va = get_arg32(0);
    const char* name = (const char*)guest_to_host(name_va);
    DWORD dwAccess = get_arg32(1);
    DWORD dwShare  = get_arg32(2);
    DWORD dwCreate = get_arg32(4);
    DWORD dwFlags  = get_arg32(5);
    HANDLE h = skyrecom_create_file_a(name, dwAccess, dwShare, NULL, dwCreate, dwFlags, 0);
    stdcall_return((uint32_t)(uintptr_t)h, 28);
}

static void bridge_ReadFile(void) {
    HANDLE h = (HANDLE)(uintptr_t)get_arg32(0);
    uint32_t buf_va = get_arg32(1);
    void* buf = guest_to_host(buf_va);
    DWORD to_read = get_arg32(2);
    uint32_t read_va = get_arg32(3);
    DWORD* p_read = (DWORD*)guest_to_host(read_va);
    BOOL res = skyrecom_read_file(h, buf, to_read, p_read, NULL);
    stdcall_return(res, 20);
}

static void bridge_WriteFile(void) {
    HANDLE h = (HANDLE)(uintptr_t)get_arg32(0);
    uint32_t buf_va = get_arg32(1);
    const void* buf = guest_to_host(buf_va);
    DWORD to_write = get_arg32(2);
    uint32_t write_va = get_arg32(3);
    DWORD* p_write = (DWORD*)guest_to_host(write_va);
    BOOL res = skyrecom_write_file(h, buf, to_write, p_write, NULL);
    stdcall_return(res, 20);
}

static void bridge_CloseHandle(void) {
    HANDLE h = (HANDLE)(uintptr_t)get_arg32(0);
    BOOL res = skyrecom_close_handle(h);
    stdcall_return(res, 4);
}

/* === GENERAL PROCESS / THREAD / CRT STARTUP BRIDGES === */
static void bridge_GetCurrentThreadId(void) {
    WIN32_TEB32* teb = skyrecom_get_current_teb();
    uint32_t tid = teb ? teb->ThreadId : 1;
    stdcall_return(tid, 0);
}

static void bridge_GetCurrentProcessId(void) {
    stdcall_return(0x1337, 0);
}

static void bridge_GetTickCount(void) {
    struct timespec ts;
#if defined(_WIN32)
    DWORD tick = GetTickCount();
#else
    clock_gettime(CLOCK_MONOTONIC, &ts);
    DWORD tick = (DWORD)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
#endif
    stdcall_return(tick, 0);
}

static void bridge_QueryPerformanceCounter(void) {
    /* BOOL QueryPerformanceCounter(LARGE_INTEGER *lpPerformanceCount) */
    uint32_t ptr_va = get_arg32(0);
    uint64_t* ptr = (uint64_t*)guest_to_host(ptr_va);
    if (ptr) {
        *ptr = 100000000ULL;
    }
    stdcall_return(1, 4);
}

static void bridge_GetSystemTimeAsFileTime(void) {
    /* void GetSystemTimeAsFileTime(LPFILETIME lpSystemTimeAsFileTime) */
    uint32_t ptr_va = get_arg32(0);
    uint32_t* ptr = (uint32_t*)guest_to_host(ptr_va);
    if (ptr) {
        ptr[0] = 0x12345678;
        ptr[1] = 0x01D90000;
    }
    stdcall_return(0, 4);
}

static void bridge_GetStartupInfoA(void) {
    /* void GetStartupInfoA(LPSTARTUPINFOA lpStartupInfo) */
    uint32_t ptr_va = get_arg32(0);
    uint8_t* ptr = (uint8_t*)guest_to_host(ptr_va);
    if (ptr) {
        memset(ptr, 0, 68);
        *(uint32_t*)ptr = 68; /* cb = sizeof(STARTUPINFOA) */
        /* dwFlags = 0 */
    }
    stdcall_return(0, 4);
}

static void bridge_GetCommandLineA(void) {
    /* LPSTR GetCommandLineA(void) */
    if (s_cmdline_va == 0) {
        s_cmdline_va = skyrecom_virtual_alloc(0, 256, MEM_COMMIT, PAGE_READWRITE);
        char* str = (char*)guest_to_host(s_cmdline_va);
        if (str) {
            strcpy(str, "\"TESV.exe\"");
        }
    }
    stdcall_return(s_cmdline_va, 0);
}

static void bridge_GetModuleHandleW(void) {
    /* HMODULE GetModuleHandleW(LPCWSTR lpModuleName) */
    stdcall_return(0x00400000, 4);
}

static void bridge_GetModuleHandleA(void) {
    /* HMODULE GetModuleHandleA(LPCSTR lpModuleName) */
    stdcall_return(0x00400000, 4);
}

static void bridge_GetModuleFileNameA(void) {
    /* DWORD GetModuleFileNameA(HMODULE hModule, LPSTR lpFilename, DWORD nSize) */
    uint32_t buf_va = get_arg32(1);
    uint32_t nSize = get_arg32(2);
    char* buf = (char*)guest_to_host(buf_va);
    const char* path = "D:\\SKYRECOM LE\\TESV.exe";
    uint32_t len = (uint32_t)strlen(path);
    if (buf && nSize > len) {
        strcpy(buf, path);
    }
    stdcall_return(len, 12);
}

static void bridge_GetProcAddress(void) {
    /* FARPROC GetProcAddress(HMODULE hModule, LPCSTR lpProcName) */
    stdcall_return(0, 8);
}

static void bridge_GetEnvironmentStringsW(void) {
    /* LPWCH GetEnvironmentStringsW(void) */
    if (s_env_w_va == 0) {
        s_env_w_va = skyrecom_virtual_alloc(0, 64, MEM_COMMIT, PAGE_READWRITE);
        uint16_t* wstr = (uint16_t*)guest_to_host(s_env_w_va);
        if (wstr) {
            wstr[0] = '='; wstr[1] = ':'; wstr[2] = ':'; wstr[3] = '=';
            wstr[4] = ':'; wstr[5] = ':'; wstr[6] = '\\'; wstr[7] = 0;
            wstr[8] = 0;
        }
    }
    stdcall_return(s_env_w_va, 0);
}

static void bridge_FreeEnvironmentStringsW(void) {
    /* BOOL FreeEnvironmentStringsW(LPWCH penv) */
    stdcall_return(1, 4);
}

static void bridge_GetEnvironmentStrings(void) {
    /* LPCH GetEnvironmentStrings(void) */
    if (s_env_a_va == 0) {
        s_env_a_va = skyrecom_virtual_alloc(0, 64, MEM_COMMIT, PAGE_READWRITE);
        char* str = (char*)guest_to_host(s_env_a_va);
        if (str) {
            strcpy(str, "=::=::\\\0");
        }
    }
    stdcall_return(s_env_a_va, 0);
}

static void bridge_FreeEnvironmentStringsA(void) {
    /* BOOL FreeEnvironmentStringsA(LPCH penv) */
    stdcall_return(1, 4);
}

static void bridge_GetFileType(void) {
    /* DWORD GetFileType(HANDLE hFile) */
    stdcall_return(2, 4); /* FILE_TYPE_CHAR */
}

static void bridge_SetHandleCount(void) {
    /* UINT SetHandleCount(UINT uNumber) */
    uint32_t num = get_arg32(0);
    stdcall_return(num, 4);
}

static void bridge_GetStdHandle(void) {
    /* HANDLE GetStdHandle(DWORD nStdHandle) */
    stdcall_return(1, 4);
}

static void bridge_WideCharToMultiByte(void) {
    /* int WideCharToMultiByte(...) */
    stdcall_return(0, 32);
}

/* Diagnostic fallback for any unhandled IAT slot */
static void bridge_diagnostic_stub(void) {
    fprintf(stderr, "[SKYRECOM:IAT] Warning: Unhandled IAT API called from VA 0x%08X!\n", g_cur_func);
    /* Safe default: return 0, pop 0 args */
    g_eax = 0;
    g_esp += 4;
}

int skyrecom_win32_imports_init(void) {
    skyrecom_dispatcher_init();
"""

    # Add dynamic registrations for all known APIs using exact IAT addresses
    bridges = [
        ("VirtualAlloc", "bridge_VirtualAlloc"),
        ("VirtualFree", "bridge_VirtualFree"),
        ("VirtualProtect", "bridge_VirtualProtect"),
        ("HeapCreate", "bridge_HeapCreate"),
        ("HeapAlloc", "bridge_HeapAlloc"),
        ("HeapFree", "bridge_HeapFree"),
        ("HeapDestroy", "bridge_HeapDestroy"),
        ("TlsAlloc", "bridge_TlsAlloc"),
        ("TlsFree", "bridge_TlsFree"),
        ("TlsGetValue", "bridge_TlsGetValue"),
        ("TlsSetValue", "bridge_TlsSetValue"),
        ("GetLastError", "bridge_GetLastError"),
        ("SetLastError", "bridge_SetLastError"),
        ("InitializeCriticalSection", "bridge_InitializeCriticalSection"),
        ("InitializeCriticalSectionAndSpinCount", "bridge_InitializeCriticalSectionAndSpinCount"),
        ("DeleteCriticalSection", "bridge_DeleteCriticalSection"),
        ("EnterCriticalSection", "bridge_EnterCriticalSection"),
        ("LeaveCriticalSection", "bridge_LeaveCriticalSection"),
        ("TryEnterCriticalSection", "bridge_TryEnterCriticalSection"),
        ("CreateEventA", "bridge_CreateEventA"),
        ("SetEvent", "bridge_SetEvent"),
        ("ResetEvent", "bridge_ResetEvent"),
        ("WaitForSingleObject", "bridge_WaitForSingleObject"),
        ("Sleep", "bridge_Sleep"),
        ("InterlockedIncrement", "bridge_InterlockedIncrement"),
        ("InterlockedDecrement", "bridge_InterlockedDecrement"),
        ("InterlockedExchange", "bridge_InterlockedExchange"),
        ("CreateFileA", "bridge_CreateFileA"),
        ("ReadFile", "bridge_ReadFile"),
        ("WriteFile", "bridge_WriteFile"),
        ("CloseHandle", "bridge_CloseHandle"),
        ("GetCurrentThreadId", "bridge_GetCurrentThreadId"),
        ("GetCurrentProcessId", "bridge_GetCurrentProcessId"),
        ("GetTickCount", "bridge_GetTickCount"),
        ("QueryPerformanceCounter", "bridge_QueryPerformanceCounter"),
        ("GetSystemTimeAsFileTime", "bridge_GetSystemTimeAsFileTime"),
        ("GetStartupInfoA", "bridge_GetStartupInfoA"),
        ("GetCommandLineA", "bridge_GetCommandLineA"),
        ("GetModuleHandleW", "bridge_GetModuleHandleW"),
        ("GetModuleHandleA", "bridge_GetModuleHandleA"),
        ("GetModuleFileNameA", "bridge_GetModuleFileNameA"),
        ("GetProcAddress", "bridge_GetProcAddress"),
        ("GetEnvironmentStringsW", "bridge_GetEnvironmentStringsW"),
        ("FreeEnvironmentStringsW", "bridge_FreeEnvironmentStringsW"),
        ("GetEnvironmentStrings", "bridge_GetEnvironmentStrings"),
        ("FreeEnvironmentStringsA", "bridge_FreeEnvironmentStringsA"),
        ("GetFileType", "bridge_GetFileType"),
        ("SetHandleCount", "bridge_SetHandleCount"),
        ("GetStdHandle", "bridge_GetStdHandle"),
        ("WideCharToMultiByte", "bridge_WideCharToMultiByte"),
    ]

    reg_lines = []
    bound_count = 0
    for name, fn in bridges:
        if name in iat_by_name:
            addr = iat_by_name[name]
            reg_lines.append(f'    skyrecom_dispatcher_register_import(0x{addr:08X}u, {fn}); /* {name} */')
            bound_count += 1
        else:
            print(f"Warning: {name} not in catalog")

    c_content += "\n".join(reg_lines)
    c_content += f"\n    fprintf(stderr, \"[SKYRECOM:IAT] Registered {bound_count} Win32 API bridges into dispatcher.\\n\");\n"

    # Add IAT binder function
    c_content += r"""    return 0;
}

/* Bind all 266 PE IAT slots so MEM32(iat_slot) returns iat_slot */
void skyrecom_bind_iat(void) {
    if (g_mem_base == 0) return;
"""

    iat_bind_lines = []
    for dll, imps in cat["imports_by_dll"].items():
        for imp in imps:
            addr = int(imp["address"], 16)
            iat_bind_lines.append(f'    *(uint32_t*)(g_mem_base + 0x{addr:08X}u) = 0x{addr:08X}u;')

    c_content += "\n".join(iat_bind_lines)
    c_content += f'\n    fprintf(stderr, "[SKYRECOM:IAT] Successfully bound {len(iat_bind_lines)} IAT slots in guest memory.\\n");\n}}\n'

    with open(OUT_C, "w", encoding="utf-8") as f:
        f.write(c_content)

    print(f"Generated {OUT_C} with {bound_count} registered bridges and {len(iat_bind_lines)} bound IAT slots.")

if __name__ == "__main__":
    main()
