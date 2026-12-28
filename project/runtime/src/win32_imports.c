#include "skyrecom/win32_imports.h"
#include "skyrecom/win32_pe_bridges.h"
#include "skyrecom/pe_dll_loader.h"
#include "skyrecom/x86_vm.h"
#include "skyrecom/memory.h"
#include "skyrecom/tls.h"
#include "skyrecom/sync.h"
#include "skyrecom/vfs.h"
#include "skyrecom/window.h"
#include "skyrecom/bink.h"
#include "skyrecom/input.h"
#include "skyrecom/audio.h"
#include "skyrecom/graphics_interface.h"
#include "skyrecom/d3d9_guest_abi.h"
#include "skyrecom/d3dx9_math.h"
#include "skyrecom/dispatcher.h"
#include "skyrecom/cpu_context.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include <time.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <unistd.h>
#include <sys/time.h>
#endif
#define WIN32_DIAG_LOG(...) fprintf(stderr, __VA_ARGS__)

/* Guest CPU registers accessed per-thread via skyrecom_cpu_ctx() (cpu_context.h) */

/* Runtime-configurable process environment (zero hardcoded dev paths in production) */
static char s_exe_path[512]    = "C:\\Skyrim\\TESV.exe";
static char s_current_dir[512] = "C:\\Skyrim";
static char s_cmd_line[512]    = "\"TESV.exe\"";

static uint32_t s_cmdline_va = 0;
static uint32_t s_env_a_va   = 0;
static uint32_t s_env_w_va   = 0;

/* Pointer encoding cookie (reversible XOR) */
static uint32_t s_pointer_cookie = 0x5A3C9E17u;

/* Optional exit/termination hook for isolated tests (NULL -> production abort/exit) */
static skyrecom_process_exit_hook_t s_exit_hook = NULL;

/* Explicit test-fixture deterministic clock override (OFF in production!) */
static int      s_test_clock_enabled = 0;
static uint64_t s_test_qpc_val       = 0;
static uint64_t s_test_filetime_val  = 0;

/* Dynamic registration counters (derived at runtime, NEVER hardcoded!) */
static uint32_t s_registered_bridge_count = 0;
static uint32_t s_bound_iat_slot_count    = 0;

/* Standard console pseudo-handles */
#define SKYRECOM_STD_INPUT_HANDLE  0xFFFFFFF6u /* (DWORD)-10 */
#define SKYRECOM_STD_OUTPUT_HANDLE 0xFFFFFFF5u /* (DWORD)-11 */
#define SKYRECOM_STD_ERROR_HANDLE  0xFFFFFFF4u /* (DWORD)-12 */

#define WIN32_ERR_INVALID_HANDLE       6u
#define WIN32_ERR_INVALID_PARAMETER    87u
#define WIN32_ERR_INSUFFICIENT_BUFFER  122u
#define WIN32_ERR_MOD_NOT_FOUND        126u
#define WIN32_ERR_PROC_NOT_FOUND       127u
#define WIN32_ERR_NOT_SUPPORTED        50u

static int ascii_strcasecmp(const char* a, const char* b) {
    if (!a || !b) return (a == b) ? 0 : (a ? 1 : -1);
    while (*a && *b) {
        int ca = tolower((unsigned char)*a++);
        int cb = tolower((unsigned char)*b++);
        if (ca != cb) return ca - cb;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static const char* basename_any_sep(const char* p) {
    if (!p) return "";
    const char* last = p;
    for (const char* q = p; *q; ++q) {
        if (*q == '\\' || *q == '/') last = q + 1;
    }
    return last;
}

static uint32_t lookup_emulated_module_a(const char* name) {
    if (!name || !*name) return SKYRECOM_HMOD_TESV;
    const char* base = basename_any_sep(name);
    if (ascii_strcasecmp(base, "TESV.exe") == 0 || ascii_strcasecmp(base, "TESV") == 0)
        return SKYRECOM_HMOD_TESV;
    if (ascii_strcasecmp(base, "kernel32.dll") == 0 || ascii_strcasecmp(base, "kernel32") == 0)
        return SKYRECOM_HMOD_KERNEL32;
    if (ascii_strcasecmp(base, "user32.dll") == 0 || ascii_strcasecmp(base, "user32") == 0)
        return SKYRECOM_HMOD_USER32;
    if (ascii_strcasecmp(base, "winmm.dll") == 0 || ascii_strcasecmp(base, "winmm") == 0)
        return SKYRECOM_HMOD_WINMM;
    if (ascii_strcasecmp(base, "advapi32.dll") == 0 || ascii_strcasecmp(base, "advapi32") == 0)
        return SKYRECOM_HMOD_ADVAPI32;
    if (ascii_strcasecmp(base, "ntdll.dll") == 0 || ascii_strcasecmp(base, "ntdll") == 0)
        return SKYRECOM_HMOD_NTDLL;
    if (ascii_strcasecmp(base, "d3d9.dll") == 0 || ascii_strcasecmp(base, "d3d9") == 0)
        return skyrecom_graphics_is_ready() ? SKYRECOM_HMOD_D3D9 : 0u;
    if (ascii_strcasecmp(base, "d3dx9_42.dll") == 0 || ascii_strcasecmp(base, "d3dx9_42") == 0)
        return SKYRECOM_HMOD_D3DX9_42;
    return 0u;
}

static int is_valid_emulated_hmod(uint32_t h) {
    return h == SKYRECOM_HMOD_TESV || h == SKYRECOM_HMOD_KERNEL32 ||
           h == SKYRECOM_HMOD_USER32 || h == SKYRECOM_HMOD_WINMM ||
           h == SKYRECOM_HMOD_ADVAPI32 || h == SKYRECOM_HMOD_NTDLL ||
           (h == SKYRECOM_HMOD_D3D9 && skyrecom_graphics_is_ready()) ||
           h == SKYRECOM_HMOD_D3DX9_42;
}

void skyrecom_win32_set_paths(const char* exe_path, const char* current_dir, const char* cmd_line) {
    if (exe_path && *exe_path) {
        strncpy(s_exe_path, exe_path, sizeof(s_exe_path) - 1);
        s_exe_path[sizeof(s_exe_path) - 1] = '\0';
    }
    if (current_dir && *current_dir) {
        strncpy(s_current_dir, current_dir, sizeof(s_current_dir) - 1);
        s_current_dir[sizeof(s_current_dir) - 1] = '\0';
    }
    if (cmd_line && *cmd_line) {
        strncpy(s_cmd_line, cmd_line, sizeof(s_cmd_line) - 1);
        s_cmd_line[sizeof(s_cmd_line) - 1] = '\0';
        s_cmdline_va = 0; /* Refresh lazily */
    }
}

void skyrecom_win32_set_exit_hook(skyrecom_process_exit_hook_t hook) {
    s_exit_hook = hook;
}

void skyrecom_win32_request_clean_exit(uint32_t exit_code, const char* api_name) {
    fprintf(stderr, "[SKYRECOM:WIN32] CleanExit(code=%u, api=%s)\n",
            exit_code, api_name ? api_name : "CleanExit");
    fflush(stderr);
    if (s_exit_hook) {
        s_exit_hook(exit_code, api_name ? api_name : "CleanExit");
    }
}

void skyrecom_win32_set_test_clock(int enabled, uint64_t qpc_val, uint64_t filetime_val) {
    s_test_clock_enabled = enabled ? 1 : 0;
    s_test_qpc_val       = qpc_val;
    s_test_filetime_val  = filetime_val;
}

uint32_t skyrecom_encode_pointer(uint32_t ptr) {
    return ptr ^ s_pointer_cookie;
}

uint32_t skyrecom_decode_pointer(uint32_t ptr) {
    return ptr ^ s_pointer_cookie;
}

/* Helper to read 32-bit argument from guest stack */
static inline uint32_t get_arg32(int index) {
    uint32_t arg_va = g_esp + 4u + (uint32_t)(index * 4);
    uint32_t* ptr = (uint32_t*)guest_to_host(arg_va);
    return ptr ? *ptr : 0u;
}

/* Helper to return from __stdcall function with arg_bytes to pop */
static inline void stdcall_return(uint32_t ret_val, int arg_bytes) {
    g_eax = ret_val;
    g_esp += (uint32_t)(arg_bytes + 4);
}

/* === KERNEL32 MEMORY & MULTI-HEAP BRIDGES (delegated to memory.c) === */
static void bridge_VirtualAlloc(void) {
    uint32_t lpAddr = get_arg32(0);
    uint32_t dwSize = get_arg32(1);
    DWORD flAlloc   = get_arg32(2);
    DWORD flProt    = get_arg32(3);
    uint32_t res = skyrecom_virtual_alloc(lpAddr, dwSize, flAlloc, flProt);
    if (res == 0u) {
        static uint32_t s_valloc_fail_logs = 0u;
        if (s_valloc_fail_logs < 8u) {
            s_valloc_fail_logs++;
            WIN32_DIAG_LOG("[SKYRECOM:WIN32] VirtualAlloc FAIL(#%u caller=0x%08X addr=0x%08X size=0x%X type=0x%X prot=0x%X commit=%zuM resv=%zuM)\n",
                           s_valloc_fail_logs, g_cur_func, lpAddr, dwSize, flAlloc, flProt,
                           skyrecom_memory_get_committed_bytes() >> 20, skyrecom_memory_get_reserved_bytes() >> 20);
        }
        skyrecom_set_last_error(8u);
    }
    stdcall_return(res, 16);
}

static void bridge_VirtualFree(void) {
    uint32_t lpAddr = get_arg32(0);
    uint32_t dwSize = get_arg32(1);
    DWORD dwFree    = get_arg32(2);
    BOOL res = skyrecom_virtual_free(lpAddr, dwSize, dwFree);
    if (!res) skyrecom_set_last_error(WIN32_ERR_INVALID_PARAMETER);
    stdcall_return(res ? 1u : 0u, 12);
}

static void bridge_VirtualProtect(void) {
    uint32_t lpAddr  = get_arg32(0);
    uint32_t dwSize  = get_arg32(1);
    DWORD flNew      = get_arg32(2);
    uint32_t lpOldVa = get_arg32(3);
    DWORD* lpOld     = lpOldVa ? (DWORD*)guest_to_host(lpOldVa) : NULL;
    if (!lpOld) {
        skyrecom_set_last_error(WIN32_ERR_INVALID_PARAMETER);
        stdcall_return(0u, 16);
        return;
    }
    BOOL res = skyrecom_virtual_protect(lpAddr, dwSize, flNew, lpOld);
    if (res && lpAddr >= 0x20000000u && (flNew & 0xF0u) != 0u) {
        /* Dynamic executable code pages (e.g. LuaJIT/DynASM in JContainers.dll) */
        skyrecom_x86_vm_invalidate_cache();
    }
    if (!res) skyrecom_set_last_error(WIN32_ERR_INVALID_PARAMETER);
    stdcall_return(res ? 1u : 0u, 16);
}

static void bridge_GetProcessHeap(void) {
    stdcall_return(skyrecom_get_process_heap(), 0);
}

static void bridge_HeapCreate(void) {
    DWORD flOptions = get_arg32(0);
    uint32_t dwInit = get_arg32(1);
    uint32_t dwMax  = get_arg32(2);
    skyrecom_ghandle_t h = skyrecom_heap_create(flOptions, dwInit, dwMax);
    if (h == 0u) skyrecom_set_last_error(WIN32_ERR_INVALID_PARAMETER);
    stdcall_return(h, 12);
}

static void bridge_HeapDestroy(void) {
    uint32_t hHeap = get_arg32(0);
    BOOL res = skyrecom_heap_destroy(hHeap);
    if (!res) skyrecom_set_last_error(WIN32_ERR_INVALID_HANDLE);
    stdcall_return(res ? 1u : 0u, 4);
}

static void bridge_HeapAlloc(void) {
    uint32_t hHeap   = get_arg32(0);
    uint32_t dwFlags = get_arg32(1);
    uint32_t dwBytes = get_arg32(2);
    uint32_t res = skyrecom_heap_alloc(hHeap, dwFlags, dwBytes);
    if (res == 0u) skyrecom_set_last_error(8u);
    stdcall_return(res, 12);
}

static void bridge_HeapReAlloc(void) {
    uint32_t hHeap   = get_arg32(0);
    uint32_t dwFlags = get_arg32(1);
    uint32_t lpMem   = get_arg32(2);
    uint32_t dwBytes = get_arg32(3);
    uint32_t res = skyrecom_heap_realloc(hHeap, dwFlags, lpMem, dwBytes);
    if (res == 0u) skyrecom_set_last_error(8u);
    stdcall_return(res, 16);
}

static void bridge_HeapSize(void) {
    uint32_t hHeap   = get_arg32(0);
    uint32_t dwFlags = get_arg32(1);
    uint32_t lpMem   = get_arg32(2);
    uint32_t sz = skyrecom_heap_size(hHeap, dwFlags, lpMem);
    stdcall_return(sz, 12);
}

static void bridge_HeapFree(void) {
    uint32_t hHeap   = get_arg32(0);
    uint32_t dwFlags = get_arg32(1);
    uint32_t lpMem   = get_arg32(2);
    BOOL res = skyrecom_heap_free(hHeap, dwFlags, lpMem);
    if (!res) skyrecom_set_last_error(WIN32_ERR_INVALID_PARAMETER);
    stdcall_return(res ? 1u : 0u, 12);
}

/* === KERNEL32 TLS & LAST-ERROR BRIDGES === */
static void bridge_TlsAlloc(void) {
    stdcall_return(skyrecom_tls_alloc(), 0);
}

static void bridge_TlsFree(void) {
    stdcall_return(skyrecom_tls_free(get_arg32(0)) ? 1u : 0u, 4);
}

#if defined(__aarch64__) && !defined(_WIN32)
extern ptrdiff_t g_skyrecom_mem_base_local __attribute__((visibility("hidden")));
#define WIN32_FAST_MEM_BASE ((uintptr_t)g_skyrecom_mem_base_local)
#else
#define WIN32_FAST_MEM_BASE ((uintptr_t)g_mem_base)
#endif

static void bridge_TlsGetValue(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uintptr_t base = WIN32_FAST_MEM_BASE;
    uint32_t sp_va = SKYRECOM_REG_ESP(ctx) + 4u;
    uint32_t idx = (sp_va >= SKYRECOM_MIN_VALID_VA) ? *(const uint32_t*)(base + (uintptr_t)sp_va) : 0u;
    if (__builtin_expect(ctx->teb_va >= SKYRECOM_MIN_VALID_VA && idx < WIN32_TLS_MINIMUM_AVAILABLE, 1)) {
        WIN32_TEB32* teb = (WIN32_TEB32*)(base + (uintptr_t)ctx->teb_va);
        teb->LastErrorValue = 0u;
        SKYRECOM_REG_EAX(ctx) = teb->TlsSlots[idx];
        SKYRECOM_REG_ESP(ctx) += 8u;
        return;
    }
    SKYRECOM_REG_EAX(ctx) = skyrecom_tls_get_value32(idx);
    SKYRECOM_REG_ESP(ctx) += 8u;
}

static void bridge_TlsSetValue(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uintptr_t base = (uintptr_t)g_mem_base;
    uint32_t sp_va = SKYRECOM_REG_ESP(ctx) + 4u;
    const uint32_t* sp = (sp_va >= SKYRECOM_MIN_VALID_VA) ? (const uint32_t*)(base + (uintptr_t)sp_va) : NULL;
    DWORD idx = sp ? sp[0] : 0u;
    uint32_t val = sp ? sp[1] : 0u;
    if (__builtin_expect(ctx->teb_va >= SKYRECOM_MIN_VALID_VA && idx < WIN32_TLS_MINIMUM_AVAILABLE, 1)) {
        WIN32_TEB32* teb = (WIN32_TEB32*)(base + (uintptr_t)ctx->teb_va);
        teb->TlsSlots[idx] = val;
        SKYRECOM_REG_EAX(ctx) = 1u;
        SKYRECOM_REG_ESP(ctx) += 12u;
        return;
    }
    SKYRECOM_REG_EAX(ctx) = skyrecom_tls_set_value32(idx, val) ? 1u : 0u;
    SKYRECOM_REG_ESP(ctx) += 12u;
}

static void bridge_GetLastError(void) {
    stdcall_return(skyrecom_get_last_error(), 0);
}

static void bridge_SetLastError(void) {
    skyrecom_set_last_error(get_arg32(0));
    stdcall_return(0u, 4);
}

/* === KERNEL32 SYNC, THREAD & ATOMIC BRIDGES === */
static void bridge_InitializeCriticalSection(void) {
    WIN32_CRITICAL_SECTION* cs = (WIN32_CRITICAL_SECTION*)guest_to_host(get_arg32(0));
    skyrecom_init_critical_section(cs);
    stdcall_return(0u, 4);
}

static void bridge_InitializeCriticalSectionAndSpinCount(void) {
    WIN32_CRITICAL_SECTION* cs = (WIN32_CRITICAL_SECTION*)guest_to_host(get_arg32(0));
    DWORD dwSpin = get_arg32(1);
    if (!cs) { skyrecom_set_last_error(WIN32_ERR_INVALID_PARAMETER); stdcall_return(0u, 8); return; }
    skyrecom_init_critical_section_and_spin_count(cs, dwSpin);
    stdcall_return(1u, 8);
}

static void bridge_DeleteCriticalSection(void) {
    WIN32_CRITICAL_SECTION* cs = (WIN32_CRITICAL_SECTION*)guest_to_host(get_arg32(0));
    skyrecom_delete_critical_section(cs);
    stdcall_return(0u, 4);
}

static void bridge_EnterCriticalSection(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    const uint32_t* sp = (const uint32_t*)guest_to_host(SKYRECOM_REG_ESP(ctx) + 4u);
    WIN32_CRITICAL_SECTION* cs = sp ? (WIN32_CRITICAL_SECTION*)guest_to_host(sp[0]) : NULL;
    skyrecom_enter_critical_section(cs);
    SKYRECOM_REG_EAX(ctx) = 0u;
    SKYRECOM_REG_ESP(ctx) += 8u;
}

static void bridge_LeaveCriticalSection(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    const uint32_t* sp = (const uint32_t*)guest_to_host(SKYRECOM_REG_ESP(ctx) + 4u);
    WIN32_CRITICAL_SECTION* cs = sp ? (WIN32_CRITICAL_SECTION*)guest_to_host(sp[0]) : NULL;
    skyrecom_leave_critical_section(cs);
    SKYRECOM_REG_EAX(ctx) = 0u;
    SKYRECOM_REG_ESP(ctx) += 8u;
}

static void bridge_TryEnterCriticalSection(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    const uint32_t* sp = (const uint32_t*)guest_to_host(SKYRECOM_REG_ESP(ctx) + 4u);
    WIN32_CRITICAL_SECTION* cs = sp ? (WIN32_CRITICAL_SECTION*)guest_to_host(sp[0]) : NULL;
    SKYRECOM_REG_EAX(ctx) = skyrecom_try_enter_critical_section(cs) ? 1u : 0u;
    SKYRECOM_REG_ESP(ctx) += 8u;
}

static void bridge_CreateEventA(void) {
    BOOL bManual = (BOOL)get_arg32(1);
    BOOL bInit   = (BOOL)get_arg32(2);
    uint32_t name_va = get_arg32(3);
    const char* name = name_va ? (const char*)guest_to_host(name_va) : NULL;
    HANDLE h = skyrecom_create_event(bManual, bInit, name);
    stdcall_return((h == INVALID_HANDLE_VALUE) ? 0u : (uint32_t)(uintptr_t)h, 16);
}

static void bridge_SetEvent(void) {
    HANDLE h = (HANDLE)(uintptr_t)get_arg32(0);
    stdcall_return(skyrecom_set_event(h) ? 1u : 0u, 4);
}

static void bridge_ResetEvent(void) {
    HANDLE h = (HANDLE)(uintptr_t)get_arg32(0);
    stdcall_return(skyrecom_reset_event(h) ? 1u : 0u, 4);
}

static void bridge_CreateSemaphoreA(void) {
    LONG lInitial = (LONG)get_arg32(1);
    LONG lMax     = (LONG)get_arg32(2);
    uint32_t name_va = get_arg32(3);
    const char* name = name_va ? (const char*)guest_to_host(name_va) : NULL;
    HANDLE h = skyrecom_create_semaphore(lInitial, lMax, name);
    stdcall_return((h == INVALID_HANDLE_VALUE) ? 0u : (uint32_t)(uintptr_t)h, 16);
}

static void bridge_ReleaseSemaphore(void) {
    HANDLE h = (HANDLE)(uintptr_t)get_arg32(0);
    LONG lRelease = (LONG)get_arg32(1);
    uint32_t prev_va = get_arg32(2);
    LONG* pPrev = prev_va ? (LONG*)guest_to_host(prev_va) : NULL;
    stdcall_return(skyrecom_release_semaphore(h, lRelease, pPrev) ? 1u : 0u, 12);
}

static void bridge_CreateMutexA(void) {
    BOOL bInit = (BOOL)get_arg32(1);
    uint32_t name_va = get_arg32(2);
    const char* name = name_va ? (const char*)guest_to_host(name_va) : NULL;
    HANDLE h = skyrecom_create_mutex(bInit, name);
    stdcall_return((h == INVALID_HANDLE_VALUE) ? 0u : (uint32_t)(uintptr_t)h, 12);
}

static void bridge_ReleaseMutex(void) {
    HANDLE h = (HANDLE)(uintptr_t)get_arg32(0);
    stdcall_return(skyrecom_release_mutex(h) ? 1u : 0u, 4);
}

static void bridge_WaitForMultipleObjects(void) {
    DWORD nCount = get_arg32(0);
    uint32_t handles_va = get_arg32(1);
    BOOL bWaitAll = (BOOL)get_arg32(2);
    DWORD ms = get_arg32(3);
    if (nCount == 0u || nCount > 64u || !handles_va) {
        stdcall_return(WAIT_FAILED, 16);
        return;
    }
    const uint32_t* g_handles = (const uint32_t*)guest_to_host(handles_va);
    if (!g_handles) { stdcall_return(WAIT_FAILED, 16); return; }
    HANDLE h_arr[64];
    for (DWORD i = 0; i < nCount; ++i) h_arr[i] = (HANDLE)(uintptr_t)g_handles[i];
    stdcall_return(skyrecom_wait_for_multiple_objects(nCount, h_arr, bWaitAll, ms), 16);
}

static void bridge_GetFileAttributesA(void) {
    uint32_t name_va = get_arg32(0);
    const char* name = name_va ? (const char*)guest_to_host(name_va) : NULL;
    stdcall_return(skyrecom_get_file_attributes_a(name), 4);
}

static void bridge_WaitForSingleObject(void) {
    HANDLE h = (HANDLE)(uintptr_t)get_arg32(0);
    DWORD ms = get_arg32(1);
    stdcall_return(skyrecom_wait_for_single_object(h, ms), 8);
}

static void bridge_Sleep(void) {
    skyrecom_sleep(get_arg32(0));
    stdcall_return(0u, 4);
}

static void bridge_InterlockedIncrement(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uintptr_t base = WIN32_FAST_MEM_BASE;
    uint32_t sp_va = SKYRECOM_REG_ESP(ctx) + 4u;
    uint32_t addr_va = (sp_va >= SKYRECOM_MIN_VALID_VA) ? *(const uint32_t*)(base + (uintptr_t)sp_va) : 0u;
    SKYRECOM_REG_EAX(ctx) = (addr_va >= SKYRECOM_MIN_VALID_VA)
        ? (uint32_t)__atomic_add_fetch((int32_t*)(base + (uintptr_t)addr_va), 1, __ATOMIC_SEQ_CST) : 0u;
    SKYRECOM_REG_ESP(ctx) += 8u;
}

static void bridge_InterlockedDecrement(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uintptr_t base = WIN32_FAST_MEM_BASE;
    uint32_t sp_va = SKYRECOM_REG_ESP(ctx) + 4u;
    uint32_t addr_va = (sp_va >= SKYRECOM_MIN_VALID_VA) ? *(const uint32_t*)(base + (uintptr_t)sp_va) : 0u;
    SKYRECOM_REG_EAX(ctx) = (addr_va >= SKYRECOM_MIN_VALID_VA)
        ? (uint32_t)__atomic_sub_fetch((int32_t*)(base + (uintptr_t)addr_va), 1, __ATOMIC_SEQ_CST) : 0u;
    SKYRECOM_REG_ESP(ctx) += 8u;
}

static void bridge_InterlockedExchange(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uintptr_t base = WIN32_FAST_MEM_BASE;
    const uint32_t* sp = (const uint32_t*)(base + (uintptr_t)(SKYRECOM_REG_ESP(ctx) + 4u));
    uint32_t addr_va = sp[0];
    int32_t val = (int32_t)sp[1];
    SKYRECOM_REG_EAX(ctx) = (addr_va >= SKYRECOM_MIN_VALID_VA)
        ? (uint32_t)__atomic_exchange_n((int32_t*)(base + (uintptr_t)addr_va), val, __ATOMIC_SEQ_CST) : 0u;
    SKYRECOM_REG_ESP(ctx) += 12u;
}

static void bridge_InterlockedCompareExchange(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uintptr_t base = WIN32_FAST_MEM_BASE;
    const uint32_t* sp = (const uint32_t*)(base + (uintptr_t)(SKYRECOM_REG_ESP(ctx) + 4u));
    uint32_t addr_va = sp[0];
    int32_t exch = (int32_t)sp[1];
    int32_t comp = (int32_t)sp[2];
    if (addr_va >= SKYRECOM_MIN_VALID_VA) {
        __atomic_compare_exchange_n((int32_t*)(base + (uintptr_t)addr_va), &comp, exch, 0,
                                    __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
        SKYRECOM_REG_EAX(ctx) = (uint32_t)comp;
    } else {
        SKYRECOM_REG_EAX(ctx) = 0u;
    }
    SKYRECOM_REG_ESP(ctx) += 16u;
}

static void bridge_InterlockedExchangeAdd(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uintptr_t base = WIN32_FAST_MEM_BASE;
    const uint32_t* sp = (const uint32_t*)(base + (uintptr_t)(SKYRECOM_REG_ESP(ctx) + 4u));
    uint32_t addr_va = sp[0];
    int32_t val = (int32_t)sp[1];
    SKYRECOM_REG_EAX(ctx) = (addr_va >= SKYRECOM_MIN_VALID_VA)
        ? (uint32_t)__atomic_fetch_add((int32_t*)(base + (uintptr_t)addr_va), val, __ATOMIC_SEQ_CST) : 0u;
    SKYRECOM_REG_ESP(ctx) += 12u;
}

#if defined(SKYRECOM_SWIFTCALL_ABI) && defined(__aarch64__)
/* ============================================================================
 * Wave 16: Zero-Spill Direct-Swiftcall Win32 Hot Bridges (ARM64 pinned x27/x28)
 * Eliminates c_thunk_tramp + skyrecom_invoke_c_thunk_swift (8-reg spill/reload)
 * + skyrecom_cpu_ctx() TLS lookup across >250M calls/session (Interlocked*, Tls*, CS, TID).
 * Raw C bridges remain bound in s_iat_raw[] for PE32-VM SKSE DLL compatibility.
 * ============================================================================ */
static __attribute__((swiftcall)) skyrecom_gpr8_t swift_TlsGetValue(
    uint32_t l_eax, uint32_t l_ecx, uint32_t l_edx, uint32_t l_ebx,
    uint32_t l_esp, uint32_t l_ebp, uint32_t l_esi, uint32_t l_edi)
{
    (void)l_eax;
    SKYRECOM_CPU_CONTEXT* ctx;
    uintptr_t base;
    __asm__("mov %0, x27" : "=r"(ctx));
    __asm__("mov %0, x28" : "=r"(base));
    uint32_t sp_va = l_esp + 4u;
    uint32_t idx = (sp_va >= SKYRECOM_MIN_VALID_VA) ? *(const uint32_t*)(base + (uintptr_t)sp_va) : 0u;
    uint32_t res;
    if (__builtin_expect(ctx->teb_va >= SKYRECOM_MIN_VALID_VA && idx < WIN32_TLS_MINIMUM_AVAILABLE, 1)) {
        WIN32_TEB32* teb = (WIN32_TEB32*)(base + (uintptr_t)ctx->teb_va);
        teb->LastErrorValue = 0u;
        res = teb->TlsSlots[idx];
    } else {
        res = skyrecom_tls_get_value32(idx);
    }
    return (skyrecom_gpr8_t){ res, l_ecx, l_edx, l_ebx, l_esp + 8u, l_ebp, l_esi, l_edi };
}

static __attribute__((swiftcall)) skyrecom_gpr8_t swift_TlsSetValue(
    uint32_t l_eax, uint32_t l_ecx, uint32_t l_edx, uint32_t l_ebx,
    uint32_t l_esp, uint32_t l_ebp, uint32_t l_esi, uint32_t l_edi)
{
    (void)l_eax;
    SKYRECOM_CPU_CONTEXT* ctx;
    uintptr_t base;
    __asm__("mov %0, x27" : "=r"(ctx));
    __asm__("mov %0, x28" : "=r"(base));
    uint32_t sp_va = l_esp + 4u;
    const uint32_t* sp = (sp_va >= SKYRECOM_MIN_VALID_VA) ? (const uint32_t*)(base + (uintptr_t)sp_va) : NULL;
    DWORD idx = sp ? sp[0] : 0u;
    uint32_t val = sp ? sp[1] : 0u;
    uint32_t res;
    if (__builtin_expect(ctx->teb_va >= SKYRECOM_MIN_VALID_VA && idx < WIN32_TLS_MINIMUM_AVAILABLE, 1)) {
        WIN32_TEB32* teb = (WIN32_TEB32*)(base + (uintptr_t)ctx->teb_va);
        teb->TlsSlots[idx] = val;
        res = 1u;
    } else {
        res = skyrecom_tls_set_value32(idx, val) ? 1u : 0u;
    }
    return (skyrecom_gpr8_t){ res, l_ecx, l_edx, l_ebx, l_esp + 12u, l_ebp, l_esi, l_edi };
}

static __attribute__((swiftcall)) skyrecom_gpr8_t swift_GetCurrentThreadId(
    uint32_t l_eax, uint32_t l_ecx, uint32_t l_edx, uint32_t l_ebx,
    uint32_t l_esp, uint32_t l_ebp, uint32_t l_esi, uint32_t l_edi)
{
    (void)l_eax;
    SKYRECOM_CPU_CONTEXT* ctx;
    uintptr_t base;
    __asm__("mov %0, x27" : "=r"(ctx));
    __asm__("mov %0, x28" : "=r"(base));
    uint32_t tid = __builtin_expect(ctx->teb_va >= SKYRECOM_MIN_VALID_VA, 1)
        ? ((const WIN32_TEB32*)(base + (uintptr_t)ctx->teb_va))->ThreadId
        : skyrecom_get_current_tid();
    return (skyrecom_gpr8_t){ tid, l_ecx, l_edx, l_ebx, l_esp + 4u, l_ebp, l_esi, l_edi };
}

static __attribute__((swiftcall)) skyrecom_gpr8_t swift_InterlockedIncrement(
    uint32_t l_eax, uint32_t l_ecx, uint32_t l_edx, uint32_t l_ebx,
    uint32_t l_esp, uint32_t l_ebp, uint32_t l_esi, uint32_t l_edi)
{
    (void)l_eax;
    uintptr_t base;
    __asm__("mov %0, x28" : "=r"(base));
    uint32_t sp_va = l_esp + 4u;
    uint32_t addr_va = (sp_va >= SKYRECOM_MIN_VALID_VA) ? *(const uint32_t*)(base + (uintptr_t)sp_va) : 0u;
    uint32_t res = (addr_va >= SKYRECOM_MIN_VALID_VA)
        ? (uint32_t)__atomic_add_fetch((int32_t*)(base + (uintptr_t)addr_va), 1, __ATOMIC_SEQ_CST) : 0u;
    return (skyrecom_gpr8_t){ res, l_ecx, l_edx, l_ebx, l_esp + 8u, l_ebp, l_esi, l_edi };
}

static __attribute__((swiftcall)) skyrecom_gpr8_t swift_InterlockedDecrement(
    uint32_t l_eax, uint32_t l_ecx, uint32_t l_edx, uint32_t l_ebx,
    uint32_t l_esp, uint32_t l_ebp, uint32_t l_esi, uint32_t l_edi)
{
    (void)l_eax;
    uintptr_t base;
    __asm__("mov %0, x28" : "=r"(base));
    uint32_t sp_va = l_esp + 4u;
    uint32_t addr_va = (sp_va >= SKYRECOM_MIN_VALID_VA) ? *(const uint32_t*)(base + (uintptr_t)sp_va) : 0u;
    uint32_t res = (addr_va >= SKYRECOM_MIN_VALID_VA)
        ? (uint32_t)__atomic_sub_fetch((int32_t*)(base + (uintptr_t)addr_va), 1, __ATOMIC_SEQ_CST) : 0u;
    return (skyrecom_gpr8_t){ res, l_ecx, l_edx, l_ebx, l_esp + 8u, l_ebp, l_esi, l_edi };
}

static __attribute__((swiftcall)) skyrecom_gpr8_t swift_InterlockedExchange(
    uint32_t l_eax, uint32_t l_ecx, uint32_t l_edx, uint32_t l_ebx,
    uint32_t l_esp, uint32_t l_ebp, uint32_t l_esi, uint32_t l_edi)
{
    (void)l_eax;
    uintptr_t base;
    __asm__("mov %0, x28" : "=r"(base));
    const uint32_t* sp = (const uint32_t*)(base + (uintptr_t)(l_esp + 4u));
    uint32_t addr_va = sp[0];
    int32_t val = (int32_t)sp[1];
    uint32_t res = (addr_va >= SKYRECOM_MIN_VALID_VA)
        ? (uint32_t)__atomic_exchange_n((int32_t*)(base + (uintptr_t)addr_va), val, __ATOMIC_SEQ_CST) : 0u;
    return (skyrecom_gpr8_t){ res, l_ecx, l_edx, l_ebx, l_esp + 12u, l_ebp, l_esi, l_edi };
}

static __attribute__((swiftcall)) skyrecom_gpr8_t swift_InterlockedCompareExchange(
    uint32_t l_eax, uint32_t l_ecx, uint32_t l_edx, uint32_t l_ebx,
    uint32_t l_esp, uint32_t l_ebp, uint32_t l_esi, uint32_t l_edi)
{
    (void)l_eax;
    uintptr_t base;
    __asm__("mov %0, x28" : "=r"(base));
    const uint32_t* sp = (const uint32_t*)(base + (uintptr_t)(l_esp + 4u));
    uint32_t addr_va = sp[0];
    int32_t exch = (int32_t)sp[1];
    int32_t comp = (int32_t)sp[2];
    uint32_t res = 0u;
    if (__builtin_expect(addr_va >= SKYRECOM_MIN_VALID_VA, 1)) {
        __atomic_compare_exchange_n((int32_t*)(base + (uintptr_t)addr_va), &comp, exch, 0,
                                    __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
        res = (uint32_t)comp;
    }
    return (skyrecom_gpr8_t){ res, l_ecx, l_edx, l_ebx, l_esp + 16u, l_ebp, l_esi, l_edi };
}

static __attribute__((swiftcall)) skyrecom_gpr8_t swift_InterlockedExchangeAdd(
    uint32_t l_eax, uint32_t l_ecx, uint32_t l_edx, uint32_t l_ebx,
    uint32_t l_esp, uint32_t l_ebp, uint32_t l_esi, uint32_t l_edi)
{
    (void)l_eax;
    uintptr_t base;
    __asm__("mov %0, x28" : "=r"(base));
    const uint32_t* sp = (const uint32_t*)(base + (uintptr_t)(l_esp + 4u));
    uint32_t addr_va = sp[0];
    int32_t val = (int32_t)sp[1];
    uint32_t res = (addr_va >= SKYRECOM_MIN_VALID_VA)
        ? (uint32_t)__atomic_fetch_add((int32_t*)(base + (uintptr_t)addr_va), val, __ATOMIC_SEQ_CST) : 0u;
    return (skyrecom_gpr8_t){ res, l_ecx, l_edx, l_ebx, l_esp + 12u, l_ebp, l_esi, l_edi };
}

static __attribute__((swiftcall)) skyrecom_gpr8_t swift_EnterCriticalSection(
    uint32_t l_eax, uint32_t l_ecx, uint32_t l_edx, uint32_t l_ebx,
    uint32_t l_esp, uint32_t l_ebp, uint32_t l_esi, uint32_t l_edi)
{
    (void)l_eax;
    uintptr_t base;
    __asm__("mov %0, x28" : "=r"(base));
    uint32_t sp_va = l_esp + 4u;
    uint32_t cs_va = (sp_va >= SKYRECOM_MIN_VALID_VA) ? *(const uint32_t*)(base + (uintptr_t)sp_va) : 0u;
    if (__builtin_expect(cs_va >= SKYRECOM_MIN_VALID_VA, 1)) {
        skyrecom_enter_critical_section((WIN32_CRITICAL_SECTION*)(base + (uintptr_t)cs_va));
    }
    return (skyrecom_gpr8_t){ 0u, l_ecx, l_edx, l_ebx, l_esp + 8u, l_ebp, l_esi, l_edi };
}

static __attribute__((swiftcall)) skyrecom_gpr8_t swift_LeaveCriticalSection(
    uint32_t l_eax, uint32_t l_ecx, uint32_t l_edx, uint32_t l_ebx,
    uint32_t l_esp, uint32_t l_ebp, uint32_t l_esi, uint32_t l_edi)
{
    (void)l_eax;
    uintptr_t base;
    __asm__("mov %0, x28" : "=r"(base));
    uint32_t sp_va = l_esp + 4u;
    uint32_t cs_va = (sp_va >= SKYRECOM_MIN_VALID_VA) ? *(const uint32_t*)(base + (uintptr_t)sp_va) : 0u;
    if (__builtin_expect(cs_va >= SKYRECOM_MIN_VALID_VA, 1)) {
        skyrecom_leave_critical_section((WIN32_CRITICAL_SECTION*)(base + (uintptr_t)cs_va));
    }
    return (skyrecom_gpr8_t){ 0u, l_ecx, l_edx, l_ebx, l_esp + 8u, l_ebp, l_esi, l_edi };
}
#endif

/* REAL guest CreateThread (NO fake handles!) */
static void bridge_CreateThread(void) {
    /* HANDLE CreateThread(lpSA, dwStackSize, lpStartAddress, lpParameter, dwCreationFlags, lpThreadId) */
    uint32_t dwStackSize = get_arg32(1);
    uint32_t lpStartVa   = get_arg32(2);
    uint32_t lpParam     = get_arg32(3);
    DWORD    dwFlags     = get_arg32(4);
    uint32_t tid_va      = get_arg32(5);
    uint32_t* pTid       = tid_va ? (uint32_t*)guest_to_host(tid_va) : NULL;
    skyrecom_ghandle_t h = skyrecom_create_thread(dwStackSize, lpStartVa, lpParam, dwFlags, pTid);
    stdcall_return(h, 24);
}

static void bridge_ResumeThread(void) {
    stdcall_return(skyrecom_resume_thread(get_arg32(0)), 4);
}

static void bridge_GetExitCodeThread(void) {
    uint32_t h = get_arg32(0);
    uint32_t code_va = get_arg32(1);
    DWORD* pCode = code_va ? (DWORD*)guest_to_host(code_va) : NULL;
    stdcall_return(skyrecom_get_exit_code_thread(h, pCode) ? 1u : 0u, 8);
}

static void bridge_ExitThread(void) {
    uint32_t code = get_arg32(0);
    skyrecom_exit_thread(code);
    stdcall_return(0u, 4);
}

static void bridge_SetThreadPriority(void) {
    stdcall_return(skyrecom_set_thread_priority(get_arg32(0), (int)get_arg32(1)) ? 1u : 0u, 8);
}

static void bridge_SetThreadAffinityMask(void) {
    stdcall_return(skyrecom_set_thread_affinity_mask(get_arg32(0), get_arg32(1)), 8);
}

static void bridge_SetThreadIdealProcessor(void) {
    stdcall_return(skyrecom_set_thread_ideal_processor(get_arg32(0), get_arg32(1)), 8);
}

/* === KERNEL32 VFS & UNIFIED HANDLE BRIDGES === */
static void bridge_CreateFileA(void) {
    uint32_t name_va = get_arg32(0);
    const char* name = name_va ? (const char*)guest_to_host(name_va) : NULL;
    DWORD dwAccess = get_arg32(1);
    DWORD dwShare  = get_arg32(2);
    DWORD dwCreate = get_arg32(4);
    DWORD dwFlags  = get_arg32(5);
    HANDLE h = skyrecom_create_file_a(name, dwAccess, dwShare, NULL, dwCreate, dwFlags, 0);
    stdcall_return((uint32_t)(uintptr_t)h, 28);
}

typedef struct {
    uint32_t Internal;
    uint32_t InternalHigh;
    uint32_t Offset;
    uint32_t OffsetHigh;
    uint32_t hEvent;
} win32_overlapped32_t;

static void bridge_ReadFile(void) {
    HANDLE h = (HANDLE)(uintptr_t)get_arg32(0);
    uint32_t buf_va = get_arg32(1);
    DWORD to_read = get_arg32(2);
    uint32_t read_va = get_arg32(3);
    uint32_t ov_va = get_arg32(4);
    void* buf = buf_va ? guest_to_host(buf_va) : NULL;
    DWORD* p_read = read_va ? (DWORD*)guest_to_host(read_va) : NULL;
    if (ov_va != 0u) {
        win32_overlapped32_t* ov = (win32_overlapped32_t*)guest_to_host_checked(ov_va, sizeof(*ov), 1);
        if (ov) {
            uint64_t off = ((uint64_t)ov->OffsetHigh << 32) | (uint64_t)ov->Offset;
            DWORD got = 0u;
            BOOL ok = skyrecom_read_file_at(h, off, buf, to_read, &got);
            if (p_read) *p_read = got;
            ov->Internal = ok ? 0u : 0xC0000011u;
            ov->InternalHigh = got;
            stdcall_return(ok ? 1u : 0u, 20);
            return;
        }
    }
    stdcall_return(skyrecom_read_file(h, buf, to_read, p_read, NULL) ? 1u : 0u, 20);
}

static void bridge_WriteFile(void) {
    uint32_t raw_h = get_arg32(0);
    const void* buf = guest_to_host(get_arg32(1));
    DWORD to_write = get_arg32(2);
    uint32_t write_va = get_arg32(3);
    DWORD* p_write = write_va ? (DWORD*)guest_to_host(write_va) : NULL;
    if (raw_h == SKYRECOM_STD_OUTPUT_HANDLE || raw_h == SKYRECOM_STD_ERROR_HANDLE) {
        FILE* out = (raw_h == SKYRECOM_STD_ERROR_HANDLE) ? stderr : stdout;
        size_t w = (buf && to_write) ? fwrite(buf, 1, to_write, out) : 0;
        if (p_write) *p_write = (DWORD)w;
        stdcall_return(1u, 20);
        return;
    }
    HANDLE h = (HANDLE)(uintptr_t)raw_h;
    stdcall_return(skyrecom_write_file(h, buf, to_write, p_write, NULL) ? 1u : 0u, 20);
}

/* CONNECTED to canonical VFS skyrecom_set_file_pointer (NO dummy return 0!) */
static void bridge_SetFilePointer(void) {
    HANDLE h = (HANDLE)(uintptr_t)get_arg32(0);
    LONG dist_lo = (LONG)get_arg32(1);
    uint32_t hi_va = get_arg32(2);
    LONG* p_hi = hi_va ? (LONG*)guest_to_host(hi_va) : NULL;
    DWORD method = get_arg32(3);
    DWORD pos = skyrecom_set_file_pointer(h, dist_lo, p_hi, method);
    if (pos == INVALID_FILE_SIZE) skyrecom_set_last_error(WIN32_ERR_INVALID_HANDLE);
    stdcall_return(pos, 16);
}

/* Unified CloseHandle dispatching cleanly across VFS, Sync, and Thread domains */
static void bridge_CloseHandle(void) {
    uint32_t raw = get_arg32(0);
    uint32_t tag = raw & SKYRECOM_HANDLE_TAG_MASK;
    BOOL res = FALSE;
    if (tag == SKYRECOM_HANDLE_TAG_VFS) {
        res = skyrecom_close_handle((HANDLE)(uintptr_t)raw);
    } else if (tag == SKYRECOM_HANDLE_TAG_SYNC || tag == SKYRECOM_HANDLE_TAG_THREAD) {
        res = skyrecom_sync_close_handle((HANDLE)(uintptr_t)raw);
    } else if (skyrecom_win32_pe_close_handle(raw)) {
        res = TRUE;
    }
    if (!res) skyrecom_set_last_error(WIN32_ERR_INVALID_HANDLE);
    stdcall_return(res ? 1u : 0u, 4);
}

/* === CONSOLE, TERMINATION & ERROR DIALOG BRIDGES (NO MASKING!) === */
static void bridge_WriteConsoleW(void) {
    uint32_t buf_va = get_arg32(1);
    DWORD nchars = get_arg32(2);
    uint32_t written_va = get_arg32(3);
    const uint16_t* wbuf = buf_va ? (const uint16_t*)guest_to_host(buf_va) : NULL;
    if (wbuf && nchars > 0) {
        for (DWORD i = 0; i < nchars; ++i) fputc((int)(wbuf[i] & 0x7Fu), stderr);
        fflush(stderr);
    }
    uint32_t* pWritten = written_va ? (uint32_t*)guest_to_host(written_va) : NULL;
    if (pWritten) *pWritten = nchars;
    stdcall_return(1u, 20);
}

static void bridge_WriteConsoleA(void) {
    uint32_t buf_va = get_arg32(1);
    DWORD nchars = get_arg32(2);
    uint32_t written_va = get_arg32(3);
    const char* buf = buf_va ? (const char*)guest_to_host(buf_va) : NULL;
    if (buf && nchars > 0) {
        fwrite(buf, 1, nchars, stderr);
        fflush(stderr);
    }
    uint32_t* pWritten = written_va ? (uint32_t*)guest_to_host(written_va) : NULL;
    if (pWritten) *pWritten = nchars;
    stdcall_return(1u, 20);
}

static void bridge_GetConsoleOutputCP(void) { stdcall_return(437u, 0); }
static void bridge_GetConsoleCP(void)       { stdcall_return(437u, 0); }

static void bridge_GetConsoleMode(void) {
    uint32_t raw_h = get_arg32(0);
    uint32_t mode_va = get_arg32(1);
    uint32_t* pMode = mode_va ? (uint32_t*)guest_to_host(mode_va) : NULL;
    if (!pMode || (raw_h != SKYRECOM_STD_INPUT_HANDLE && raw_h != SKYRECOM_STD_OUTPUT_HANDLE && raw_h != SKYRECOM_STD_ERROR_HANDLE)) {
        skyrecom_set_last_error(WIN32_ERR_INVALID_HANDLE);
        stdcall_return(0u, 8);
        return;
    }
    *pMode = 3u;
    stdcall_return(1u, 8);
}

/* NEVER return IDOK silently to hide an error dialog! */
static void bridge_MessageBoxA(void) {
    uint32_t text_va = get_arg32(1);
    uint32_t cap_va  = get_arg32(2);
    uint32_t uType   = get_arg32(3);
    const char* text = text_va ? (const char*)guest_to_host(text_va) : "(null)";
    const char* cap  = cap_va  ? (const char*)guest_to_host(cap_va)  : "(null)";
    fprintf(stderr, "[SKYRECOM:WIN32:MessageBoxA] BLOCKED HEADLESS DIALOG (uType=0x%X) [%s]: %s\n",
            uType, cap, text);
    fflush(stderr);
    skyrecom_set_last_error(WIN32_ERR_NOT_SUPPORTED);
    /* Return 0 (failure per Win32 MessageBox contract when dialog cannot be created) — NEVER fake IDOK(1)! */
    stdcall_return(0u, 16);
}

static void bridge_ExitProcess(void) {
    uint32_t code = get_arg32(0);
    fprintf(stderr, "[SKYRECOM:WIN32] ExitProcess(code=%u) from VA 0x%08X\n", code, g_cur_func);
    fflush(stderr);
    if (s_exit_hook) {
        s_exit_hook(code, "ExitProcess");
        stdcall_return(0u, 4);
        return;
    }
    exit((int)code);
}

static void bridge_TerminateProcess(void) {
    uint32_t hProc = get_arg32(0);
    uint32_t code  = get_arg32(1);
    fprintf(stderr, "[SKYRECOM:WIN32] TerminateProcess(h=0x%08X, code=%u) from VA 0x%08X\n",
            hProc, code, g_cur_func);
    fflush(stderr);
    if (hProc != 0xFFFFFFFFu) {
        skyrecom_set_last_error(WIN32_ERR_INVALID_HANDLE);
        stdcall_return(0u, 8);
        return;
    }
    if (s_exit_hook) {
        s_exit_hook(code, "TerminateProcess");
        stdcall_return(1u, 8);
        return;
    }
    exit((int)code);
}

static void bridge_RaiseException(void) {
    uint32_t code    = get_arg32(0);
    uint32_t flags   = get_arg32(1);
    uint32_t argc    = get_arg32(2);
    uint32_t argv_va = get_arg32(3);
    /* MSVC MS_VC_EXCEPTION (0x406D1388): __try { RaiseException(...) } __except(1) {} SetThreadName */
    if (code == 0x406D1388u && (flags & 1u) == 0u) {
        const uint32_t* info = (argc >= 3u && argv_va) ? (const uint32_t*)guest_to_host_checked(argv_va, 12u, 0) : NULL;
        const char* tname = (info && info[0] == 0x1000u && info[1]) ? (const char*)guest_to_host_checked(info[1], 1u, 0) : NULL;
        uint32_t target_tid = (info && info[0] == 0x1000u) ? info[2] : 0u;
        fprintf(stderr, "[SKYRECOM:THREADNAME] SetThreadName(tid=0x%X, name='%s') from VA 0x%08X\n",
                target_tid, tname ? tname : "?", g_cur_func);
        if (tname && *tname) {
            skyrecom_sync_on_thread_named(target_tid, tname);
        }
        stdcall_return(0u, 16);
        return;
    }
    /* Dispatch through Win32 x86-32 SEH chain (FS:[0] -> MSVC __CxxFrameHandler3 / __except) */
    int seh_rc = skyrecom_x86_vm_seh_raise(code, flags, argc, argv_va);
    if (seh_rc != 0) {
        /* seh_rc == 1: caught & unwound to outer VM return (live regs hold real return value).
         * seh_rc == 2: ExceptionContinueExecution (CONTEXT restored with popped ESP). */
        return;
    }
    const uint32_t* p_ret = (const uint32_t*)guest_to_host_checked(g_esp, 4u, 0);
    uint32_t caller_ret = p_ret ? *p_ret : 0u;
    if (code == 0xE06D7363u && argc >= 3u && argv_va >= SKYRECOM_MIN_VALID_VA) {
        const uint32_t* av = (const uint32_t*)guest_to_host_checked(argv_va, 12u, 0);
        const char* rtti_name = "?";
        const char* what_str  = "";
        if (av) {
            uint32_t obj_va = av[1];
            uint32_t ti_va  = av[2];
            if (obj_va >= SKYRECOM_MIN_VALID_VA) {
                const uint32_t* obj = (const uint32_t*)guest_to_host_checked(obj_va, 16u, 0);
                if (obj && obj[1] >= SKYRECOM_MIN_VALID_VA) {
                    const char* ws = (const char*)guest_to_host_checked(obj[1], 1u, 0);
                    if (ws && ws[0] >= 0x20 && ws[0] < 0x7F) what_str = ws;
                }
            }
            if (ti_va >= SKYRECOM_MIN_VALID_VA) {
                const uint32_t* ti = (const uint32_t*)guest_to_host_checked(ti_va, 16u, 0);
                if (ti && ti[3] >= SKYRECOM_MIN_VALID_VA) {
                    const uint32_t* cta = (const uint32_t*)guest_to_host_checked(ti[3], 8u, 0);
                    if (cta && cta[0] >= 1u && cta[1] >= SKYRECOM_MIN_VALID_VA) {
                        const uint32_t* ct = (const uint32_t*)guest_to_host_checked(cta[1], 8u, 0);
                        if (ct && ct[1] >= SKYRECOM_MIN_VALID_VA) {
                            const char* td = (const char*)guest_to_host_checked(ct[1] + 8u, 1u, 0);
                            if (td && td[0] >= 0x20 && td[0] < 0x7F) rtti_name = td;
                        }
                    }
                }
            }
        }
        fprintf(stderr, "[SKYRECOM:FATAL] RaiseException(code=0x%08X, flags=0x%X, argc=%u) from VA 0x%08X caller=0x%08X rtti='%s' what='%.120s' (unhandled)\n",
                code, flags, argc, g_cur_func, caller_ret, rtti_name, what_str);
    } else {
        fprintf(stderr, "[SKYRECOM:FATAL] RaiseException(code=0x%08X, flags=0x%X, argc=%u) from VA 0x%08X caller=0x%08X (unhandled)\n",
                code, flags, argc, g_cur_func, caller_ret);
    }
    fflush(stderr);
    if (s_exit_hook) {
        s_exit_hook(code, "RaiseException");
        stdcall_return(0u, 16);
        return;
    }
    abort();
}

/* === MODULE, LOADER, POINTER ENCODING & PROCESS BRIDGES === */
static void bridge_EncodePointer(void) {
    stdcall_return(skyrecom_encode_pointer(get_arg32(0)), 4);
}

static void bridge_DecodePointer(void) {
    stdcall_return(skyrecom_decode_pointer(get_arg32(0)), 4);
}

static void bridge_GetModuleHandleA(void) {
    uint32_t name_va = get_arg32(0);
    if (name_va == 0u) {
        stdcall_return(SKYRECOM_HMOD_TESV, 4);
        return;
    }
    const char* name = (const char*)guest_to_host(name_va);
    uint32_t hmod = skyrecom_pe_dll_find_handle(name);
    if (hmod == 0u) hmod = lookup_emulated_module_a(name);
    if (hmod == 0u) hmod = skyrecom_win32_lookup_emulated_hmod(name);
    if (hmod == 0u) skyrecom_set_last_error(WIN32_ERR_MOD_NOT_FOUND);
    stdcall_return(hmod, 4);
}

static void bridge_GetModuleHandleW(void) {
    uint32_t name_va = get_arg32(0);
    if (name_va == 0u) {
        stdcall_return(SKYRECOM_HMOD_TESV, 4);
        return;
    }
    const uint16_t* wname = (const uint16_t*)guest_to_host(name_va);
    if (!wname) { skyrecom_set_last_error(WIN32_ERR_MOD_NOT_FOUND); stdcall_return(0u, 4); return; }
    char narrow[256];
    size_t i = 0;
    while (wname[i] != 0 && i < sizeof(narrow) - 1) {
        narrow[i] = (char)(wname[i] & 0xFFu);
        i++;
    }
    narrow[i] = '\0';
    uint32_t hmod = skyrecom_pe_dll_find_handle(narrow);
    if (hmod == 0u) hmod = lookup_emulated_module_a(narrow);
    if (hmod == 0u) hmod = skyrecom_win32_lookup_emulated_hmod(narrow);
    if (hmod == 0u) skyrecom_set_last_error(WIN32_ERR_MOD_NOT_FOUND);
    stdcall_return(hmod, 4);
}

static void bridge_LoadLibraryA(void) {
    uint32_t name_va = get_arg32(0);
    const char* name = name_va ? (const char*)guest_to_host(name_va) : NULL;
    if (!name || !*name) {
        skyrecom_set_last_error(WIN32_ERR_MOD_NOT_FOUND);
        stdcall_return(0u, 4);
        return;
    }
    uint32_t hmod = lookup_emulated_module_a(name);
    if (hmod == 0u) {
        /* Try real PE32 DLL on disk FIRST before generic pseudo-modules (so plugins/mod DLLs load for real!) */
        if (skyrecom_pe_dll_load(name, SKYRECOM_PE_LOAD_DEFAULT, &hmod) != 0) {
            hmod = 0u;
        }
    }
    if (hmod == 0u) {
        /* Allow non-imm32 Windows system/CRT DLLs via emulated HMOD (keep imm32 NULL to avoid IME traps) */
        int is_imm32 = (ascii_strcasecmp(name, "imm32.dll") == 0 || ascii_strcasecmp(name, "imm32") == 0);
        if (!is_imm32) {
            hmod = skyrecom_win32_lookup_emulated_hmod(name);
        }
    }
    if (hmod == 0u) {
        static uint32_t s_imm32_logged = 0u;
        int is_imm32 = (ascii_strcasecmp(name, "imm32.dll") == 0 || ascii_strcasecmp(name, "imm32") == 0);
        if (!is_imm32 || __atomic_fetch_add(&s_imm32_logged, 1u, __ATOMIC_RELAXED) < 1u) {
            fprintf(stderr, "[SKYRECOM:LoadLibraryA] Module not available (returning NULL): %s\n", name);
        }
        skyrecom_set_last_error(WIN32_ERR_MOD_NOT_FOUND);
    }
    stdcall_return(hmod, 4);
}

static void bridge_FreeLibrary(void) {
    uint32_t hmod = get_arg32(0);
    if (skyrecom_pe_dll_is_loaded_handle(hmod)) {
        skyrecom_pe_dll_free(hmod);
        stdcall_return(1u, 4);
        return;
    }
    if (!is_valid_emulated_hmod(hmod) && !skyrecom_win32_is_emulated_hmod(hmod)) {
        skyrecom_set_last_error(WIN32_ERR_INVALID_HANDLE);
        stdcall_return(0u, 4);
        return;
    }
    stdcall_return(1u, 4);
}

static void bridge_D3DPERF_SetOptions(void) {
    skyrecom_d3d9_bridge_D3DPERF_SetOptions_stdcall();
}

static void bridge_GetProcAddress(void) {
    uint32_t hmod = get_arg32(0);
    uint32_t proc_va = get_arg32(1);
    if (hmod == 0u || proc_va == 0u) {
        skyrecom_set_last_error(WIN32_ERR_PROC_NOT_FOUND);
        stdcall_return(0u, 8);
        return;
    }
    /* 1. Loaded PE32 guest DLL (supports both name and ordinal < 0x10000!) */
    if (skyrecom_pe_dll_is_loaded_handle(hmod)) {
        uint32_t resolved = 0u;
        if (proc_va < 0x10000u) {
            resolved = skyrecom_pe_dll_get_proc_address(hmod, NULL, (uint16_t)proc_va);
        } else {
            const char* proc = (const char*)guest_to_host(proc_va);
            if (proc) {
                resolved = skyrecom_pe_dll_get_proc_address(hmod, proc, 0u);
                if (resolved != 0u &&
                    (strcmp(proc, "SKSEPlugin_Query") == 0 || strcmp(proc, "SKSEPlugin_Load") == 0)) {
                    resolved = skyrecom_win32_wrap_skse_plugin_entry(hmod, proc, resolved);
                }
            }
        }
        if (resolved == 0u) skyrecom_set_last_error(WIN32_ERR_PROC_NOT_FOUND);
        stdcall_return(resolved, 8);
        return;
    }

    if (!is_valid_emulated_hmod(hmod) && !skyrecom_win32_is_emulated_hmod(hmod)) {
        skyrecom_set_last_error(WIN32_ERR_PROC_NOT_FOUND);
        stdcall_return(0u, 8);
        return;
    }
    /* Reject ordinal imports < 0x10000 on emulated pseudo-modules cleanly */
    if (proc_va < 0x10000u) {
        skyrecom_set_last_error(WIN32_ERR_PROC_NOT_FOUND);
        stdcall_return(0u, 8);
        return;
    }
    const char* proc = (const char*)guest_to_host(proc_va);
    if (!proc) {
        skyrecom_set_last_error(WIN32_ERR_PROC_NOT_FOUND);
        stdcall_return(0u, 8);
        return;
    }
    uint32_t resolved = 0u;
    if (hmod == SKYRECOM_HMOD_KERNEL32) {
        if (strcmp(proc, "EncodePointer") == 0) resolved = SKYRECOM_PROC_ENCODE_POINTER;
        else if (strcmp(proc, "DecodePointer") == 0) resolved = SKYRECOM_PROC_DECODE_POINTER;
        else if (strcmp(proc, "VirtualProtect") == 0) resolved = 0x0106B4C8u;
        else if (strcmp(proc, "HeapDestroy") == 0) resolved = 0x0106B4CCu;
        else if (strcmp(proc, "TryEnterCriticalSection") == 0) resolved = 0x0106B4D0u;
        else if (strcmp(proc, "InitializeCriticalSectionAndSpinCount") == 0) resolved = 0x0106B204u;
        else if (strcmp(proc, "IsProcessorFeaturePresent") == 0) resolved = 0x0106B1B0u;
    } else if (hmod == SKYRECOM_HMOD_D3D9 && skyrecom_graphics_is_ready()) {
        if (strcmp(proc, "Direct3DCreate9") == 0) {
            if (skyrecom_graphics_bridge_init_thunks() == 0) {
                resolved = SKYRECOM_PROC_DIRECT3DCREATE9;
            }
        } else if (strcmp(proc, "D3DPERF_SetOptions") == 0) {
            if (skyrecom_graphics_bridge_init_thunks() == 0) {
                resolved = SKYRECOM_PROC_D3DPERF_SETOPTIONS;
            }
        }
    }
    /* General canonical bridge fallback for any Win32/CRT API (FlsAlloc, SRWLock, etc.) */
    if (resolved == 0u && hmod != SKYRECOM_HMOD_TESV) {
        const char* emu_name = skyrecom_win32_emulated_hmod_name(hmod);
        if (emu_name) {
            resolved = skyrecom_win32_resolve_import_va(emu_name, proc, 0u, 0);
        }
    }
    if (resolved == 0u) {
        skyrecom_set_last_error(WIN32_ERR_PROC_NOT_FOUND);
    }
    stdcall_return(resolved, 8);
}

static void bridge_GetModuleFileNameA(void) {
    uint32_t hmod = get_arg32(0);
    uint32_t buf_va = get_arg32(1);
    uint32_t nSize  = get_arg32(2);
    const char* src_path = NULL;
    char emu_path[256];
    if (hmod == 0u || hmod == SKYRECOM_HMOD_TESV) {
        src_path = s_exe_path;
    } else {
        const skyrecom_guest_dll_t* d = skyrecom_pe_dll_get_info(hmod);
        if (d) {
            src_path = d->win_path;
        } else {
            const char* emu = skyrecom_win32_emulated_hmod_name(hmod);
            if (emu) {
                snprintf(emu_path, sizeof(emu_path), "C:\\Windows\\System32\\%s", emu);
                src_path = emu_path;
            }
        }
    }
    if (!src_path) {
        skyrecom_set_last_error(WIN32_ERR_MOD_NOT_FOUND);
        stdcall_return(0u, 12);
        return;
    }
    char* buf = buf_va ? (char*)guest_to_host(buf_va) : NULL;
    uint32_t len = (uint32_t)strlen(src_path);
    if (!buf || nSize == 0u) {
        skyrecom_set_last_error(WIN32_ERR_INSUFFICIENT_BUFFER);
        stdcall_return(0u, 12);
        return;
    }
    if (nSize <= len) {
        memcpy(buf, src_path, nSize - 1u);
        buf[nSize - 1u] = '\0';
        skyrecom_set_last_error(WIN32_ERR_INSUFFICIENT_BUFFER);
        stdcall_return(nSize, 12);
        return;
    }
    memcpy(buf, src_path, len + 1u);
    stdcall_return(len, 12);
}

static void bridge_GetCurrentDirectoryA(void) {
    uint32_t nBuf = get_arg32(0);
    uint32_t lpBufVa = get_arg32(1);
    uint32_t len = (uint32_t)strlen(s_current_dir);
    if (nBuf <= len || !lpBufVa) {
        stdcall_return(len + 1u, 8); /* Win32 returns required buffer size including NUL */
        return;
    }
    char* buf = (char*)guest_to_host(lpBufVa);
    if (buf) memcpy(buf, s_current_dir, len + 1u);
    stdcall_return(len, 8);
}

/* === REAL MONOTONIC / WALL-CLOCK TIMING APIS (OPT-03: direct ARM64 cntvct_el0/cntfrq_el0) === */
#if defined(__aarch64__) && !defined(_WIN32)
static uint64_t s_arm64_cntfrq = 0u;
static inline uint64_t read_arm64_cntfrq(void) {
    uint64_t f = __atomic_load_n(&s_arm64_cntfrq, __ATOMIC_RELAXED);
    if (__builtin_expect(f == 0u, 0)) {
        __asm__ __volatile__("mrs %0, cntfrq_el0" : "=r"(f));
        if (f != 0u) __atomic_store_n(&s_arm64_cntfrq, f, __ATOMIC_RELAXED);
    }
    return f;
}
static inline uint64_t read_arm64_cntvct(void) {
    uint64_t v;
    __asm__ __volatile__("mrs %0, cntvct_el0" : "=r"(v));
    return v;
}
#endif

static int      s_use_monotonic_clock = 0;

void skyrecom_win32_set_use_monotonic_clock(int enabled) {
    __atomic_store_n(&s_use_monotonic_clock, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

int skyrecom_win32_get_use_monotonic_clock(void) {
    return __atomic_load_n(&s_use_monotonic_clock, __ATOMIC_ACQUIRE);
}

static uint64_t read_host_qpc(void) {
    if (__builtin_expect(s_test_clock_enabled, 0)) return s_test_qpc_val;
#if defined(_WIN32)
    LARGE_INTEGER li;
    QueryPerformanceCounter(&li);
    return (uint64_t)li.QuadPart;
#elif defined(__aarch64__)
    if (__builtin_expect(__atomic_load_n(&s_use_monotonic_clock, __ATOMIC_RELAXED) == 0 && read_arm64_cntfrq() != 0u, 1)) {
        return read_arm64_cntvct();
    }
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 10000000ULL + (uint64_t)(ts.tv_nsec / 100);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 10000000ULL + (uint64_t)(ts.tv_nsec / 100);
#endif
}

static uint64_t read_host_qpf(void) {
#if defined(_WIN32)
    LARGE_INTEGER li;
    QueryPerformanceFrequency(&li);
    return (uint64_t)li.QuadPart;
#elif defined(__aarch64__)
    if (__builtin_expect(__atomic_load_n(&s_use_monotonic_clock, __ATOMIC_RELAXED) != 0, 0)) {
        return 10000000ULL;
    }
    uint64_t f = read_arm64_cntfrq();
    return f ? f : 10000000ULL;
#else
    return 10000000ULL; /* 10 MHz matching 100ns QPC units */
#endif
}

static uint64_t read_host_filetime(void) {
    if (__builtin_expect(s_test_clock_enabled, 0)) return s_test_filetime_val;
#if defined(_WIN32)
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return ((uint64_t)ft.dwHighDateTime << 32) | (uint64_t)ft.dwLowDateTime;
#else
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    /* Unix epoch (1970) -> Windows FILETIME epoch (1601): +11644473600 seconds */
    uint64_t secs = (uint64_t)ts.tv_sec + 11644473600ULL;
    return secs * 10000000ULL + (uint64_t)(ts.tv_nsec / 100);
#endif
}

static DWORD read_host_tick_ms(void) {
    if (__builtin_expect(s_test_clock_enabled, 0)) return (DWORD)(s_test_qpc_val / 10000ULL);
#if defined(_WIN32)
    return (DWORD)GetTickCount64();
#elif defined(__aarch64__)
    if (__builtin_expect(__atomic_load_n(&s_use_monotonic_clock, __ATOMIC_RELAXED) == 0, 1)) {
        uint64_t f = read_arm64_cntfrq();
        if (__builtin_expect(f != 0u, 1)) {
            return (DWORD)((__uint128_t)read_arm64_cntvct() * 1000u / f);
        }
    }
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (DWORD)((uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL));
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (DWORD)((uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL));
#endif
}

static void bridge_GetTickCount(void) { stdcall_return(read_host_tick_ms(), 0); }
static void bridge_timeGetTime(void)  { stdcall_return(read_host_tick_ms(), 0); }

static void bridge_QueryPerformanceCounter(void) {
    uint32_t ptr_va = get_arg32(0);
    uint64_t* ptr = ptr_va ? (uint64_t*)guest_to_host(ptr_va) : NULL;
    if (!ptr) { skyrecom_set_last_error(WIN32_ERR_INVALID_PARAMETER); stdcall_return(0u, 4); return; }
    *ptr = read_host_qpc();
    stdcall_return(1u, 4);
}

static void bridge_QueryPerformanceFrequency(void) {
    uint32_t ptr_va = get_arg32(0);
    uint64_t* ptr = ptr_va ? (uint64_t*)guest_to_host(ptr_va) : NULL;
    if (!ptr) { skyrecom_set_last_error(WIN32_ERR_INVALID_PARAMETER); stdcall_return(0u, 4); return; }
    *ptr = read_host_qpf();
    stdcall_return(1u, 4);
}

static void bridge_GetSystemTimeAsFileTime(void) {
    uint32_t ptr_va = get_arg32(0);
    uint32_t* ptr = ptr_va ? (uint32_t*)guest_to_host(ptr_va) : NULL;
    if (ptr) {
        uint64_t ft = read_host_filetime();
        ptr[0] = (uint32_t)(ft & 0xFFFFFFFFu);
        ptr[1] = (uint32_t)(ft >> 32);
    }
    stdcall_return(0u, 4);
}

static void bridge_GetLocalTime(void) {
    uint32_t lpVa = get_arg32(0);
    uint16_t* p = lpVa ? (uint16_t*)guest_to_host(lpVa) : NULL;
    if (p) {
#if defined(_WIN32)
        SYSTEMTIME st;
        GetLocalTime(&st);
        p[0] = st.wYear; p[1] = st.wMonth; p[2] = st.wDayOfWeek; p[3] = st.wDay;
        p[4] = st.wHour; p[5] = st.wMinute; p[6] = st.wSecond; p[7] = st.wMilliseconds;
#else
        struct timeval tv;
        gettimeofday(&tv, NULL);
        struct tm tm_now;
        localtime_r(&tv.tv_sec, &tm_now);
        p[0] = (uint16_t)(tm_now.tm_year + 1900);
        p[1] = (uint16_t)(tm_now.tm_mon + 1);
        p[2] = (uint16_t)tm_now.tm_wday;
        p[3] = (uint16_t)tm_now.tm_mday;
        p[4] = (uint16_t)tm_now.tm_hour;
        p[5] = (uint16_t)tm_now.tm_min;
        p[6] = (uint16_t)tm_now.tm_sec;
        p[7] = (uint16_t)(tv.tv_usec / 1000);
#endif
    }
    stdcall_return(0u, 4);
}

/* === ENVIRONMENT, PROCESS & STARTUP BRIDGES === */
static void bridge_GetCurrentThreadId(void)  { stdcall_return(skyrecom_get_current_tid(), 0); }
static void bridge_GetCurrentProcessId(void) { stdcall_return(0x1337u, 0); }
static void bridge_GetCurrentThread(void)    { stdcall_return(0xFFFFFFFEu, 0); }
static void bridge_GetCurrentProcess(void)   { stdcall_return(0xFFFFFFFFu, 0); }

static void bridge_GetStartupInfoA(void) {
    uint32_t ptr_va = get_arg32(0);
    uint8_t* ptr = ptr_va ? (uint8_t*)guest_to_host(ptr_va) : NULL;
    if (ptr) {
        memset(ptr, 0, 68);
        *(uint32_t*)ptr = 68u;
    }
    stdcall_return(0u, 4);
}

static void bridge_GetCommandLineA(void) {
    if (s_cmdline_va == 0u) {
        s_cmdline_va = skyrecom_virtual_alloc(0, 512, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        char* str = s_cmdline_va ? (char*)guest_to_host(s_cmdline_va) : NULL;
        if (str) {
            strncpy(str, s_cmd_line, 511);
            str[511] = '\0';
        }
    }
    stdcall_return(s_cmdline_va, 0);
}

static void bridge_GetEnvironmentStringsW(void) {
    uint32_t va = skyrecom_virtual_alloc(0, 0x1000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    uint16_t* wstr = va ? (uint16_t*)guest_to_host(va) : NULL;
    if (wstr) {
        const char* entry = "SKYRECOM=1";
        size_t i = 0;
        for (; entry[i]; ++i) wstr[i] = (uint16_t)(uint8_t)entry[i];
        wstr[i++] = 0;
        wstr[i]   = 0; /* Double NUL terminator */
    }
    s_env_w_va = va;
    stdcall_return(va, 0);
}

static void bridge_FreeEnvironmentStringsW(void) {
    uint32_t va = get_arg32(0);
    BOOL ok = (va != 0u) ? skyrecom_virtual_free(va, 0, MEM_RELEASE) : FALSE;
    if (va == s_env_w_va) s_env_w_va = 0u;
    stdcall_return(ok ? 1u : 0u, 4);
}

static void bridge_GetEnvironmentStrings(void) {
    uint32_t va = skyrecom_virtual_alloc(0, 0x1000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    char* str = va ? (char*)guest_to_host(va) : NULL;
    if (str) {
        memcpy(str, "SKYRECOM=1\0\0", 12);
    }
    s_env_a_va = va;
    stdcall_return(va, 0);
}

static void bridge_FreeEnvironmentStringsA(void) {
    uint32_t va = get_arg32(0);
    BOOL ok = (va != 0u) ? skyrecom_virtual_free(va, 0, MEM_RELEASE) : FALSE;
    if (va == s_env_a_va) s_env_a_va = 0u;
    stdcall_return(ok ? 1u : 0u, 4);
}

static void bridge_GetFileType(void) {
    uint32_t raw_h = get_arg32(0);
    if (raw_h == SKYRECOM_STD_INPUT_HANDLE || raw_h == SKYRECOM_STD_OUTPUT_HANDLE || raw_h == SKYRECOM_STD_ERROR_HANDLE) {
        stdcall_return(2u /* FILE_TYPE_CHAR */, 4);
    } else if ((raw_h & SKYRECOM_HANDLE_TAG_MASK) == SKYRECOM_HANDLE_TAG_VFS) {
        stdcall_return(1u /* FILE_TYPE_DISK */, 4);
    } else {
        skyrecom_set_last_error(WIN32_ERR_INVALID_HANDLE);
        stdcall_return(0u /* FILE_TYPE_UNKNOWN */, 4);
    }
}

static void bridge_SetHandleCount(void) { stdcall_return(get_arg32(0), 4); }

static void bridge_GetStdHandle(void) {
    uint32_t which = get_arg32(0);
    if (which == SKYRECOM_STD_INPUT_HANDLE || which == SKYRECOM_STD_OUTPUT_HANDLE || which == SKYRECOM_STD_ERROR_HANDLE) {
        stdcall_return(which, 4);
    } else {
        stdcall_return(0xFFFFFFFFu /* INVALID_HANDLE_VALUE */, 4);
    }
}

/* === ANSI / UNICODE CONVERSIONS (Full CP_UTF8 + Windows-1252 + Strict Win32 Contract!) === */
static const uint16_t k_cp1252_80_9f[32] = {
    0x20ACu, 0x0081u, 0x201Au, 0x0192u, 0x201Eu, 0x2026u, 0x2020u, 0x2021u,
    0x02C6u, 0x2030u, 0x0160u, 0x2039u, 0x0152u, 0x008Du, 0x017Du, 0x008Fu,
    0x0090u, 0x2018u, 0x2019u, 0x201Cu, 0x201Du, 0x2022u, 0x2013u, 0x2014u,
    0x02DCu, 0x2122u, 0x0161u, 0x203Au, 0x0153u, 0x009Du, 0x017Eu, 0x0178u
};

static inline uint16_t cp1252_byte_to_utf16(uint8_t b) {
    if (b >= 0x80u && b <= 0x9Fu) return k_cp1252_80_9f[b - 0x80u];
    return (uint16_t)b;
}

static inline uint8_t utf16_to_cp1252_byte(uint16_t c, uint8_t def_ch, int* used_def) {
    if (c < 0x80u || (c >= 0xA0u && c <= 0xFFu)) return (uint8_t)c;
    for (int j = 0; j < 32; ++j) {
        if (k_cp1252_80_9f[j] == c) return (uint8_t)(0x80u + j);
    }
    if (used_def) *used_def = 1;
    return def_ch;
}

static int utf16_to_utf8_pass(const uint16_t* wc, int wc_len, uint8_t* out, int out_cap) {
    int n = 0;
    for (int i = 0; i < wc_len; ++i) {
        uint32_t cp = wc[i];
        if (cp >= 0xD800u && cp <= 0xDBFFu && (i + 1) < wc_len) {
            uint32_t lo = wc[i + 1];
            if (lo >= 0xDC00u && lo <= 0xDFFFu) {
                cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
                ++i;
            }
        }
        if (cp < 0x80u) {
            if (out && n < out_cap) out[n] = (uint8_t)cp;
            n += 1;
        } else if (cp < 0x800u) {
            if (out && (n + 1) < out_cap) {
                out[n]     = (uint8_t)(0xC0u | (cp >> 6));
                out[n + 1] = (uint8_t)(0x80u | (cp & 0x3Fu));
            }
            n += 2;
        } else if (cp < 0x10000u) {
            if (out && (n + 2) < out_cap) {
                out[n]     = (uint8_t)(0xE0u | (cp >> 12));
                out[n + 1] = (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu));
                out[n + 2] = (uint8_t)(0x80u | (cp & 0x3Fu));
            }
            n += 3;
        } else {
            if (out && (n + 3) < out_cap) {
                out[n]     = (uint8_t)(0xF0u | (cp >> 18));
                out[n + 1] = (uint8_t)(0x80u | ((cp >> 12) & 0x3Fu));
                out[n + 2] = (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu));
                out[n + 3] = (uint8_t)(0x80u | (cp & 0x3Fu));
            }
            n += 4;
        }
    }
    return n;
}

static int utf8_to_utf16_pass(const uint8_t* mb, int mb_len, uint16_t* out, int out_cap) {
    int n = 0;
    for (int i = 0; i < mb_len; ) {
        uint8_t b0 = mb[i];
        uint32_t cp = 0xFFFDu;
        if (b0 < 0x80u) {
            cp = b0;
            i += 1;
        } else if ((b0 & 0xE0u) == 0xC0u && (i + 1) < mb_len && (mb[i + 1] & 0xC0u) == 0x80u) {
            uint32_t v = ((uint32_t)(b0 & 0x1Fu) << 6) | (uint32_t)(mb[i + 1] & 0x3Fu);
            if (v >= 0x80u) { cp = v; i += 2; } else { i += 1; }
        } else if ((b0 & 0xF0u) == 0xE0u && (i + 2) < mb_len &&
                   (mb[i + 1] & 0xC0u) == 0x80u && (mb[i + 2] & 0xC0u) == 0x80u) {
            uint32_t v = ((uint32_t)(b0 & 0x0Fu) << 12) |
                         ((uint32_t)(mb[i + 1] & 0x3Fu) << 6) |
                         (uint32_t)(mb[i + 2] & 0x3Fu);
            if (v >= 0x800u && !(v >= 0xD800u && v <= 0xDFFFu)) { cp = v; i += 3; } else { i += 1; }
        } else if ((b0 & 0xF8u) == 0xF0u && (i + 3) < mb_len &&
                   (mb[i + 1] & 0xC0u) == 0x80u && (mb[i + 2] & 0xC0u) == 0x80u && (mb[i + 3] & 0xC0u) == 0x80u) {
            uint32_t v = ((uint32_t)(b0 & 0x07u) << 18) |
                         ((uint32_t)(mb[i + 1] & 0x3Fu) << 12) |
                         ((uint32_t)(mb[i + 2] & 0x3Fu) << 6) |
                         (uint32_t)(mb[i + 3] & 0x3Fu);
            if (v >= 0x10000u && v <= 0x10FFFFu) { cp = v; i += 4; } else { i += 1; }
        } else {
            i += 1;
        }

        if (cp <= 0xFFFFu) {
            if (out && n < out_cap) out[n] = (uint16_t)cp;
            n += 1;
        } else {
            uint32_t u = cp - 0x10000u;
            if (out && (n + 1) < out_cap) {
                out[n]     = (uint16_t)(0xD800u | (u >> 10));
                out[n + 1] = (uint16_t)(0xDC00u | (u & 0x3FFu));
            }
            n += 2;
        }
    }
    return n;
}

static void bridge_WideCharToMultiByte(void) {
    uint32_t codePage   = get_arg32(0);
    uint32_t lpWcVa     = get_arg32(2);
    int cchWc           = (int)get_arg32(3);
    uint32_t lpMbVa     = get_arg32(4);
    int cbMb            = (int)get_arg32(5);
    uint32_t lpDefVa    = get_arg32(6);
    uint32_t lpUsedVa   = get_arg32(7);

    if (lpWcVa == 0u || cchWc == 0 || cbMb < 0) {
        skyrecom_set_last_error(WIN32_ERR_INVALID_PARAMETER);
        stdcall_return(0u, 32);
        return;
    }
    const uint16_t* wc = (const uint16_t*)guest_to_host(lpWcVa);
    if (!wc) { skyrecom_set_last_error(WIN32_ERR_INVALID_PARAMETER); stdcall_return(0u, 32); return; }

    int wc_len = 0;
    if (cchWc == -1) {
        while (wc[wc_len] != 0) wc_len++;
        wc_len++;
    } else {
        wc_len = cchWc;
    }

    if (codePage == 65001u /* CP_UTF8 */) {
        int needed = utf16_to_utf8_pass(wc, wc_len, NULL, 0);
        if (cbMb == 0) {
            stdcall_return((uint32_t)needed, 32);
            return;
        }
        if (lpMbVa == 0u) {
            skyrecom_set_last_error(WIN32_ERR_INVALID_PARAMETER);
            stdcall_return(0u, 32);
            return;
        }
        if (cbMb < needed) {
            skyrecom_set_last_error(WIN32_ERR_INSUFFICIENT_BUFFER);
            stdcall_return(0u, 32);
            return;
        }
        uint8_t* mb = (uint8_t*)guest_to_host(lpMbVa);
        if (!mb) { skyrecom_set_last_error(WIN32_ERR_INVALID_PARAMETER); stdcall_return(0u, 32); return; }
        int written = utf16_to_utf8_pass(wc, wc_len, mb, cbMb);
        stdcall_return((uint32_t)written, 32);
        return;
    }

    if (cbMb == 0) {
        stdcall_return((uint32_t)wc_len, 32);
        return;
    }
    if (lpMbVa == 0u) {
        skyrecom_set_last_error(WIN32_ERR_INVALID_PARAMETER);
        stdcall_return(0u, 32);
        return;
    }
    if (cbMb < wc_len) {
        skyrecom_set_last_error(WIN32_ERR_INSUFFICIENT_BUFFER);
        stdcall_return(0u, 32);
        return;
    }

    uint8_t* mb = (uint8_t*)guest_to_host(lpMbVa);
    if (!mb) { skyrecom_set_last_error(WIN32_ERR_INVALID_PARAMETER); stdcall_return(0u, 32); return; }
    uint8_t def_ch = '?';
    if (lpDefVa) {
        const uint8_t* pdef = (const uint8_t*)guest_to_host(lpDefVa);
        if (pdef) def_ch = *pdef;
    }
    int used_def = 0;
    for (int i = 0; i < wc_len; ++i) {
        mb[i] = utf16_to_cp1252_byte(wc[i], def_ch, &used_def);
    }
    if (lpUsedVa) {
        int32_t* pused = (int32_t*)guest_to_host(lpUsedVa);
        if (pused) *pused = used_def ? 1 : 0;
    }
    stdcall_return((uint32_t)wc_len, 32);
}

static void bridge_MultiByteToWideChar(void) {
    uint32_t codePage = get_arg32(0);
    uint32_t lpMbVa   = get_arg32(2);
    int cbMb          = (int)get_arg32(3);
    uint32_t lpWcVa   = get_arg32(4);
    int cchWc         = (int)get_arg32(5);

    if (lpMbVa == 0u || cbMb == 0 || cchWc < 0) {
        skyrecom_set_last_error(WIN32_ERR_INVALID_PARAMETER);
        stdcall_return(0u, 24);
        return;
    }
    const uint8_t* mb = (const uint8_t*)guest_to_host(lpMbVa);
    if (!mb) { skyrecom_set_last_error(WIN32_ERR_INVALID_PARAMETER); stdcall_return(0u, 24); return; }

    int mb_len = (cbMb == -1) ? ((int)strlen((const char*)mb) + 1) : cbMb;

    if (codePage == 65001u /* CP_UTF8 */) {
        int needed = utf8_to_utf16_pass(mb, mb_len, NULL, 0);
        if (cchWc == 0) {
            stdcall_return((uint32_t)needed, 24);
            return;
        }
        if (lpWcVa == 0u) {
            skyrecom_set_last_error(WIN32_ERR_INVALID_PARAMETER);
            stdcall_return(0u, 24);
            return;
        }
        if (cchWc < needed) {
            skyrecom_set_last_error(WIN32_ERR_INSUFFICIENT_BUFFER);
            stdcall_return(0u, 24);
            return;
        }
        uint16_t* wc = (uint16_t*)guest_to_host(lpWcVa);
        if (!wc) { skyrecom_set_last_error(WIN32_ERR_INVALID_PARAMETER); stdcall_return(0u, 24); return; }
        int written = utf8_to_utf16_pass(mb, mb_len, wc, cchWc);
        stdcall_return((uint32_t)written, 24);
        return;
    }

    if (cchWc == 0) {
        stdcall_return((uint32_t)mb_len, 24);
        return;
    }
    if (lpWcVa == 0u) {
        skyrecom_set_last_error(WIN32_ERR_INVALID_PARAMETER);
        stdcall_return(0u, 24);
        return;
    }
    if (cchWc < mb_len) {
        skyrecom_set_last_error(WIN32_ERR_INSUFFICIENT_BUFFER);
        stdcall_return(0u, 24);
        return;
    }

    uint16_t* wc = (uint16_t*)guest_to_host(lpWcVa);
    if (!wc) { skyrecom_set_last_error(WIN32_ERR_INVALID_PARAMETER); stdcall_return(0u, 24); return; }
    for (int i = 0; i < mb_len; ++i) {
        wc[i] = cp1252_byte_to_utf16(mb[i]);
    }
    stdcall_return((uint32_t)mb_len, 24);
}

/* === LOCALE, CODEPAGE & SYSTEM INFO BRIDGES === */
static void bridge_GetACP(void)              { stdcall_return(1252u, 0); }
static void bridge_GetOEMCP(void)            { stdcall_return(437u, 0); }
static void bridge_IsValidCodePage(void)     {
    uint32_t cp = get_arg32(0);
    stdcall_return((cp == 1252u || cp == 437u || cp == 65001u || cp == 0u) ? 1u : 0u, 4);
}
static void bridge_GetUserDefaultLCID(void)  { stdcall_return(0x0409u, 0); }
static void bridge_IsValidLocale(void)       { stdcall_return(1u, 8); }
static void bridge_IsDebuggerPresent(void)   { stdcall_return(0u, 0); }
static void bridge_IsProcessorFeaturePresent(void) {
    uint32_t feat = get_arg32(0);
    /* Report FPU/MMX/SSE/SSE2 present (features 0, 3, 6, 10) */
    uint32_t ok = (feat == 0u || feat == 3u || feat == 6u || feat == 10u) ? 1u : 0u;
    stdcall_return(ok, 4);
}

static void bridge_GetCPInfo(void) {
    uint32_t lpCPInfoVa = get_arg32(1);
    uint8_t* p = lpCPInfoVa ? (uint8_t*)guest_to_host(lpCPInfoVa) : NULL;
    if (!p) { skyrecom_set_last_error(WIN32_ERR_INVALID_PARAMETER); stdcall_return(0u, 8); return; }
    memset(p, 0, 20); /* sizeof(CPINFO) = 20 bytes on x86 */
    *(uint32_t*)p = 1u;
    p[4] = '?';
    stdcall_return(1u, 8);
}

static void bridge_GetLocaleInfoA(void) {
    uint32_t lctype   = get_arg32(1);
    uint32_t lpDataVa = get_arg32(2);
    int cchData       = (int)get_arg32(3);
    const char* val = ((lctype & 0xFFFFu) == 0x000Bu) ? "437" : "1252";
    int len = (int)strlen(val) + 1;
    if (cchData == 0) { stdcall_return((uint32_t)len, 16); return; }
    if (!lpDataVa || cchData < len) {
        skyrecom_set_last_error(WIN32_ERR_INSUFFICIENT_BUFFER);
        stdcall_return(0u, 16);
        return;
    }
    char* dst = (char*)guest_to_host(lpDataVa);
    if (dst) memcpy(dst, val, (size_t)len);
    stdcall_return((uint32_t)len, 16);
}

static void bridge_GetLocaleInfoW(void) {
    uint32_t lpDataVa = get_arg32(2);
    int cchData       = (int)get_arg32(3);
    const uint16_t val[5] = { '1', '2', '5', '2', 0 };
    if (cchData == 0) { stdcall_return(5u, 16); return; }
    if (!lpDataVa || cchData < 5) {
        skyrecom_set_last_error(WIN32_ERR_INSUFFICIENT_BUFFER);
        stdcall_return(0u, 16);
        return;
    }
    uint16_t* dst = (uint16_t*)guest_to_host(lpDataVa);
    if (dst) memcpy(dst, val, sizeof(val));
    stdcall_return(5u, 16);
}

static uint16_t classify_ctype1(uint16_t c) {
    if (c >= 'A' && c <= 'Z') return 0x0001u | 0x0100u;
    if (c >= 'a' && c <= 'z') return 0x0002u | 0x0100u;
    if (c >= '0' && c <= '9') return 0x0004u;
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f') return 0x0008u | 0x0040u;
    if (c < 0x20u || c == 0x7Fu) return 0x0020u;
    return 0x0010u;
}

static void bridge_GetStringTypeW(void) {
    uint32_t lpSrcVa = get_arg32(1);
    int cchSrc       = (int)get_arg32(2);
    uint32_t lpDstVa = get_arg32(3);
    const uint16_t* src = lpSrcVa ? (const uint16_t*)guest_to_host(lpSrcVa) : NULL;
    uint16_t* dst = lpDstVa ? (uint16_t*)guest_to_host(lpDstVa) : NULL;
    if (!src || !dst) { stdcall_return(0u, 16); return; }
    int n = cchSrc;
    if (n == -1) { n = 0; while (src[n] != 0) n++; n++; }
    for (int i = 0; i < n; ++i) dst[i] = classify_ctype1(src[i]);
    stdcall_return(1u, 16);
}

static void bridge_GetStringTypeA(void) {
    uint32_t lpSrcVa = get_arg32(2);
    int cchSrc       = (int)get_arg32(3);
    uint32_t lpDstVa = get_arg32(4);
    const uint8_t* src = lpSrcVa ? (const uint8_t*)guest_to_host(lpSrcVa) : NULL;
    uint16_t* dst = lpDstVa ? (uint16_t*)guest_to_host(lpDstVa) : NULL;
    if (!src || !dst) { stdcall_return(0u, 20); return; }
    int n = (cchSrc == -1) ? ((int)strlen((const char*)src) + 1) : cchSrc;
    for (int i = 0; i < n; ++i) dst[i] = classify_ctype1(src[i]);
    stdcall_return(1u, 20);
}

static void bridge_LCMapStringW(void) {
    DWORD dwFlags    = get_arg32(1);
    uint32_t lpSrcVa = get_arg32(2);
    int cchSrc       = (int)get_arg32(3);
    uint32_t lpDstVa = get_arg32(4);
    int cchDest      = (int)get_arg32(5);
    if (!lpSrcVa) { stdcall_return(0u, 24); return; }
    const uint16_t* src = (const uint16_t*)guest_to_host(lpSrcVa);
    if (!src) { stdcall_return(0u, 24); return; }
    int len = cchSrc;
    if (len == -1) { len = 0; while (src[len] != 0) len++; len++; }
    if (cchDest == 0) { stdcall_return((uint32_t)len, 24); return; }
    if (!lpDstVa || cchDest < len) {
        skyrecom_set_last_error(WIN32_ERR_INSUFFICIENT_BUFFER);
        stdcall_return(0u, 24);
        return;
    }
    uint16_t* dst = (uint16_t*)guest_to_host(lpDstVa);
    for (int i = 0; i < len; ++i) {
        uint16_t c = src[i];
        if (dwFlags & 0x0100u) {
            if ((c >= 'A' && c <= 'Z') || (c >= 0x00C0u && c <= 0x00DEu && c != 0x00D7u)) c = (uint16_t)(c + 32);
        } else if (dwFlags & 0x0200u) {
            if ((c >= 'a' && c <= 'z') || (c >= 0x00E0u && c <= 0x00FEu && c != 0x00F7u)) c = (uint16_t)(c - 32);
        }
        dst[i] = c;
    }
    stdcall_return((uint32_t)len, 24);
}

static void bridge_LCMapStringA(void) {
    DWORD dwFlags    = get_arg32(1);
    uint32_t lpSrcVa = get_arg32(2);
    int cchSrc       = (int)get_arg32(3);
    uint32_t lpDstVa = get_arg32(4);
    int cchDest      = (int)get_arg32(5);
    if (!lpSrcVa) { stdcall_return(0u, 24); return; }
    const uint8_t* src = (const uint8_t*)guest_to_host(lpSrcVa);
    if (!src) { stdcall_return(0u, 24); return; }
    int len = (cchSrc == -1) ? ((int)strlen((const char*)src) + 1) : cchSrc;
    if (cchDest == 0) { stdcall_return((uint32_t)len, 24); return; }
    if (!lpDstVa || cchDest < len) {
        skyrecom_set_last_error(WIN32_ERR_INSUFFICIENT_BUFFER);
        stdcall_return(0u, 24);
        return;
    }
    uint8_t* dst = (uint8_t*)guest_to_host(lpDstVa);
    for (int i = 0; i < len; ++i) {
        uint8_t c = src[i];
        if (dwFlags & 0x0100u) {
            if ((c >= 'A' && c <= 'Z') || (c >= 0xC0u && c <= 0xDEu && c != 0xD7u)) c = (uint8_t)(c + 32);
        } else if (dwFlags & 0x0200u) {
            if ((c >= 'a' && c <= 'z') || (c >= 0xE0u && c <= 0xFEu && c != 0xF7u)) c = (uint8_t)(c - 32);
        }
        dst[i] = c;
    }
    stdcall_return((uint32_t)len, 24);
}

static void bridge_GetVersionExA(void) {
    uint32_t lpVerVa = get_arg32(0);
    uint8_t* p = lpVerVa ? (uint8_t*)guest_to_host(lpVerVa) : NULL;
    if (!p) { stdcall_return(0u, 4); return; }
    *(uint32_t*)(p + 4)  = 6u;
    *(uint32_t*)(p + 8)  = 1u;
    *(uint32_t*)(p + 12) = 7601u;
    *(uint32_t*)(p + 16) = 2u;
    memset(p + 20, 0, 128);
    stdcall_return(1u, 4);
}

static uint32_t s_unhandled_exc_filter = 0u;

static void bridge_SetUnhandledExceptionFilter(void) {
    uint32_t prev = s_unhandled_exc_filter;
    s_unhandled_exc_filter = get_arg32(0);
    stdcall_return(prev, 4);
}

static void bridge_UnhandledExceptionFilter(void) {
    stdcall_return(0u /* EXCEPTION_CONTINUE_SEARCH */, 4);
}

static void bridge_GetSystemInfo(void) {
    uint32_t lpVa = get_arg32(0);
    uint8_t* p = lpVa ? (uint8_t*)guest_to_host(lpVa) : NULL;
    if (p) {
        memset(p, 0, 36);
        *(uint16_t*)(p + 0)  = 0u; /* PROCESSOR_ARCHITECTURE_INTEL */
        *(uint32_t*)(p + 4)  = 4096u;
        *(uint32_t*)(p + 8)  = 0x00010000u;
        *(uint32_t*)(p + 12) = 0x7FFEFFFFu;
        *(uint32_t*)(p + 16) = 0x0000000Fu;
        *(uint32_t*)(p + 20) = 4u;
        *(uint32_t*)(p + 24) = 586u;
        *(uint32_t*)(p + 28) = 65536u;
        *(uint16_t*)(p + 32) = 6u;
        *(uint16_t*)(p + 34) = 0x0F02u;
    }
    stdcall_return(0u, 4);
}

static void bridge_GlobalMemoryStatusEx(void) {
    uint32_t lpVa = get_arg32(0);
    uint8_t* p = lpVa ? (uint8_t*)guest_to_host(lpVa) : NULL;
    if (!p) { stdcall_return(0u, 4); return; }
    memset(p, 0, 64);
    *(uint32_t*)(p + 0)  = 64u;
    *(uint32_t*)(p + 4)  = 25u;
    *(uint64_t*)(p + 8)  = 4ULL * 1024 * 1024 * 1024;
    *(uint64_t*)(p + 16) = 3ULL * 1024 * 1024 * 1024;
    *(uint64_t*)(p + 24) = 8ULL * 1024 * 1024 * 1024;
    *(uint64_t*)(p + 32) = 6ULL * 1024 * 1024 * 1024;
    *(uint64_t*)(p + 40) = 0x7FFE0000ULL;
    *(uint64_t*)(p + 48) = 0x60000000ULL;
    *(uint64_t*)(p + 56) = 0ULL;
    stdcall_return(1u, 4);
}

static void bridge_OutputDebugStringA(void) {
    uint32_t str_va = get_arg32(0);
    const char* s = str_va ? (const char*)guest_to_host(str_va) : NULL;
    if (s) fprintf(stderr, "[GUEST:ODS] %s", s);
    stdcall_return(0u, 4);
}

static void bridge_GetDriveTypeA(void) { stdcall_return(3u /* DRIVE_FIXED */, 4); }

/* === M06: EXTENDED VFS, FILETIME, INI, ADVAPI32, SHELL32, OLE32, USER32/GDI32 === */
static void bridge_GetFileSizeEx(void) {
    HANDLE h = (HANDLE)(uintptr_t)get_arg32(0);
    uint32_t out_va = get_arg32(1);
    int64_t* out = out_va ? (int64_t*)guest_to_host(out_va) : NULL;
    stdcall_return((out && skyrecom_get_file_size_ex(h, out)) ? 1u : 0u, 8);
}

static void bridge_GetFileTime(void) {
    HANDLE h = (HANDLE)(uintptr_t)get_arg32(0);
    uint32_t c_va = get_arg32(1), a_va = get_arg32(2), w_va = get_arg32(3);
    uint64_t c = 0, a = 0, w = 0;
    if (!skyrecom_get_file_time(h, &c, &a, &w)) { stdcall_return(0u, 16); return; }
    if (c_va) { uint32_t* p = (uint32_t*)guest_to_host(c_va); if (p) { p[0] = (uint32_t)c; p[1] = (uint32_t)(c >> 32); } }
    if (a_va) { uint32_t* p = (uint32_t*)guest_to_host(a_va); if (p) { p[0] = (uint32_t)a; p[1] = (uint32_t)(a >> 32); } }
    if (w_va) { uint32_t* p = (uint32_t*)guest_to_host(w_va); if (p) { p[0] = (uint32_t)w; p[1] = (uint32_t)(w >> 32); } }
    stdcall_return(1u, 16);
}

static void bridge_CompareFileTime(void) {
    const uint32_t* f1 = (const uint32_t*)guest_to_host(get_arg32(0));
    const uint32_t* f2 = (const uint32_t*)guest_to_host(get_arg32(1));
    if (!f1 || !f2) { stdcall_return(0u, 8); return; }
    uint64_t v1 = ((uint64_t)f1[1] << 32) | f1[0];
    uint64_t v2 = ((uint64_t)f2[1] << 32) | f2[0];
    uint32_t r = (v1 < v2) ? 0xFFFFFFFFu : ((v1 > v2) ? 1u : 0u);
    stdcall_return(r, 8);
}

static void bridge_FileTimeToLocalFileTime(void) {
    const uint32_t* src = (const uint32_t*)guest_to_host(get_arg32(0));
    uint32_t* dst = (uint32_t*)guest_to_host(get_arg32(1));
    if (!src || !dst) { stdcall_return(0u, 8); return; }
    dst[0] = src[0]; dst[1] = src[1];
    stdcall_return(1u, 8);
}

static void bridge_LocalFileTimeToFileTime(void) {
    const uint32_t* src = (const uint32_t*)guest_to_host(get_arg32(0));
    uint32_t* dst = (uint32_t*)guest_to_host(get_arg32(1));
    if (!src || !dst) { stdcall_return(0u, 8); return; }
    dst[0] = src[0]; dst[1] = src[1];
    stdcall_return(1u, 8);
}

static void bridge_FileTimeToSystemTime(void) {
    const uint32_t* ft = (const uint32_t*)guest_to_host(get_arg32(0));
    uint16_t* st = (uint16_t*)guest_to_host(get_arg32(1));
    if (!ft || !st) { stdcall_return(0u, 8); return; }
    uint64_t v = ((uint64_t)ft[1] << 32) | ft[0];
    uint64_t sec100 = v / 10000000ULL;
    time_t unix_t = (sec100 >= 11644473600ULL) ? (time_t)(sec100 - 11644473600ULL) : 0;
#if defined(_WIN32)
    struct tm* ptm = gmtime(&unix_t);
    struct tm tm_val;
    if (ptm) tm_val = *ptm; else memset(&tm_val, 0, sizeof(tm_val));
#else
    struct tm tm_val;
    gmtime_r(&unix_t, &tm_val);
#endif
    st[0] = (uint16_t)(tm_val.tm_year + 1900);
    st[1] = (uint16_t)(tm_val.tm_mon + 1);
    st[2] = (uint16_t)tm_val.tm_wday;
    st[3] = (uint16_t)tm_val.tm_mday;
    st[4] = (uint16_t)tm_val.tm_hour;
    st[5] = (uint16_t)tm_val.tm_min;
    st[6] = (uint16_t)tm_val.tm_sec;
    st[7] = (uint16_t)((v % 10000000ULL) / 10000ULL);
    stdcall_return(1u, 8);
}

static void bridge_SystemTimeToFileTime(void) {
    const uint16_t* st = (const uint16_t*)guest_to_host(get_arg32(0));
    uint32_t* ft = (uint32_t*)guest_to_host(get_arg32(1));
    if (!st || !ft) { stdcall_return(0u, 8); return; }
    struct tm tm_val;
    memset(&tm_val, 0, sizeof(tm_val));
    tm_val.tm_year = (int)st[0] - 1900;
    tm_val.tm_mon  = (int)st[1] - 1;
    tm_val.tm_mday = (int)st[3];
    tm_val.tm_hour = (int)st[4];
    tm_val.tm_min  = (int)st[5];
    tm_val.tm_sec  = (int)st[6];
    time_t t = mktime(&tm_val);
    uint64_t v = ((t > 0 ? (uint64_t)t : 0ULL) + 11644473600ULL) * 10000000ULL + (uint64_t)st[7] * 10000ULL;
    ft[0] = (uint32_t)v;
    ft[1] = (uint32_t)(v >> 32);
    stdcall_return(1u, 8);
}

static void bridge_GetFileAttributesExA(void) {
    const char* path = (const char*)guest_to_host(get_arg32(0));
    uint32_t info_level = get_arg32(1);
    uint32_t out_va = get_arg32(2);
    SKYRECOM_FILE_ATTR_DATA* out = (SKYRECOM_FILE_ATTR_DATA*)guest_to_host_checked(out_va, sizeof(SKYRECOM_FILE_ATTR_DATA), 1);
    if (!path || info_level != 0u || !out) { stdcall_return(0u, 12); return; }
    stdcall_return(skyrecom_get_file_attributes_ex_a(path, out) ? 1u : 0u, 12);
}

static void bridge_GetFullPathNameA(void) {
    const char* name = (const char*)guest_to_host(get_arg32(0));
    uint32_t nBuf = get_arg32(1);
    uint32_t buf_va = get_arg32(2);
    uint32_t file_part_va = get_arg32(3);
    if (!name) { stdcall_return(0u, 16); return; }
    char full[512];
    if (isalpha((unsigned char)name[0]) && name[1] == ':') {
        strncpy(full, name, sizeof(full) - 1);
        full[sizeof(full) - 1] = '\0';
    } else {
        const char* p = name;
        while (p[0] == '.' && (p[1] == '\\' || p[1] == '/')) p += 2;
        snprintf(full, sizeof(full), "%s\\%s", s_current_dir, p);
    }
    for (char* q = full; *q; ++q) if (*q == '/') *q = '\\';
    uint32_t len = (uint32_t)strlen(full);
    if (nBuf <= len || !buf_va) {
        stdcall_return(len + 1u, 16);
        return;
    }
    char* dst = (char*)guest_to_host(buf_va);
    memcpy(dst, full, len + 1u);
    if (file_part_va) {
        const char* slash = strrchr(dst, '\\');
        uint32_t* fp = (uint32_t*)guest_to_host(file_part_va);
        if (fp) *fp = slash ? (buf_va + (uint32_t)((slash + 1) - dst)) : buf_va;
    }
    stdcall_return(len, 16);
}

static void bridge_CreateDirectoryA(void) {
    const char* p = (const char*)guest_to_host(get_arg32(0));
    stdcall_return((p && skyrecom_create_directory_a(p)) ? 1u : 0u, 8);
}

static void bridge_DeleteFileA(void) {
    const char* p = (const char*)guest_to_host(get_arg32(0));
    stdcall_return((p && skyrecom_delete_file_a(p)) ? 1u : 0u, 4);
}

static void bridge_CopyFileA(void) {
    const char* s = (const char*)guest_to_host(get_arg32(0));
    const char* d = (const char*)guest_to_host(get_arg32(1));
    BOOL fail = get_arg32(2) ? TRUE : FALSE;
    stdcall_return((s && d && skyrecom_copy_file_a(s, d, fail)) ? 1u : 0u, 12);
}

static void bridge_MoveFileA(void) {
    const char* s = (const char*)guest_to_host(get_arg32(0));
    const char* d = (const char*)guest_to_host(get_arg32(1));
    stdcall_return((s && d && skyrecom_move_file_a(s, d)) ? 1u : 0u, 8);
}

static void bridge_FlushFileBuffers(void) {
    stdcall_return(skyrecom_flush_file_buffers((HANDLE)(uintptr_t)get_arg32(0)) ? 1u : 0u, 4);
}

static void bridge_SetEndOfFile(void) {
    stdcall_return(skyrecom_set_end_of_file((HANDLE)(uintptr_t)get_arg32(0)) ? 1u : 0u, 4);
}

static void bridge_SetFilePointerEx(void) {
    HANDLE h = (HANDLE)(uintptr_t)get_arg32(0);
    uint32_t lo = get_arg32(1);
    int32_t  hi = (int32_t)get_arg32(2);
    uint32_t new_pos_va = get_arg32(3);
    DWORD method = get_arg32(4);
    LONG hi_tmp = hi;
    DWORD res_lo = skyrecom_set_file_pointer(h, (LONG)lo, &hi_tmp, method);
    if (res_lo == INVALID_FILE_SIZE) { stdcall_return(0u, 20); return; }
    if (new_pos_va) {
        uint32_t* p = (uint32_t*)guest_to_host(new_pos_va);
        if (p) { p[0] = res_lo; p[1] = (uint32_t)hi_tmp; }
    }
    stdcall_return(1u, 20);
}

static void bridge_FindFirstFileA(void) {
    const char* pat = (const char*)guest_to_host(get_arg32(0));
    SKYRECOM_WIN32_FIND_DATAA* out = (SKYRECOM_WIN32_FIND_DATAA*)guest_to_host_checked(get_arg32(1), sizeof(SKYRECOM_WIN32_FIND_DATAA), 1);
    if (!pat || !out) { stdcall_return(0xFFFFFFFFu, 8); return; }
    HANDLE hf = skyrecom_find_first_file_a(pat, out);
    stdcall_return((uint32_t)(uintptr_t)hf, 8);
}

static void bridge_FindNextFileA(void) {
    HANDLE hf = (HANDLE)(uintptr_t)get_arg32(0);
    SKYRECOM_WIN32_FIND_DATAA* out = (SKYRECOM_WIN32_FIND_DATAA*)guest_to_host_checked(get_arg32(1), sizeof(SKYRECOM_WIN32_FIND_DATAA), 1);
    stdcall_return((out && skyrecom_find_next_file_a(hf, out)) ? 1u : 0u, 8);
}

static void bridge_FindClose(void) {
    stdcall_return(skyrecom_find_close((HANDLE)(uintptr_t)get_arg32(0)) ? 1u : 0u, 4);
}

static void bridge_GetDiskFreeSpaceExA(void) {
    uint64_t* a1 = (uint64_t*)guest_to_host(get_arg32(1));
    uint64_t* a2 = (uint64_t*)guest_to_host(get_arg32(2));
    uint64_t* a3 = (uint64_t*)guest_to_host(get_arg32(3));
    if (a1) *a1 = 32ULL * 1024 * 1024 * 1024;
    if (a2) *a2 = 64ULL * 1024 * 1024 * 1024;
    if (a3) *a3 = 32ULL * 1024 * 1024 * 1024;
    stdcall_return(1u, 16);
}

static void bridge_GetPrivateProfileIntA(void) {
    const char* app  = (const char*)guest_to_host(get_arg32(0));
    const char* key  = (const char*)guest_to_host(get_arg32(1));
    INT         def  = (INT)get_arg32(2);
    const char* file = (const char*)guest_to_host(get_arg32(3));
    stdcall_return(skyrecom_get_private_profile_int_a(app, key, def, file), 16);
}

static void bridge_GetPrivateProfileStringA(void) {
    const char* app  = (const char*)guest_to_host(get_arg32(0));
    const char* key  = (const char*)guest_to_host(get_arg32(1));
    const char* def  = (const char*)guest_to_host(get_arg32(2));
    char*       buf  = (char*)guest_to_host(get_arg32(3));
    DWORD       sz   = get_arg32(4);
    const char* file = (const char*)guest_to_host(get_arg32(5));
    stdcall_return(skyrecom_get_private_profile_string_a(app, key, def, buf, sz, file), 24);
}

static void bridge_WritePrivateProfileStringA(void) {
    const char* app  = (const char*)guest_to_host(get_arg32(0));
    const char* key  = (const char*)guest_to_host(get_arg32(1));
    const char* str  = (const char*)guest_to_host(get_arg32(2));
    const char* file = (const char*)guest_to_host(get_arg32(3));
    stdcall_return(skyrecom_write_private_profile_string_a(app, key, str, file) ? 1u : 0u, 16);
}

static void bridge_LocalFree(void) {
    uint32_t va = get_arg32(0);
    if (va != 0u) skyrecom_heap_free(skyrecom_get_process_heap(), 0u, va);
    stdcall_return(0u, 4);
}

static void bridge_lstrcpyA(void) {
    uint32_t dst_va = get_arg32(0);
    char* dst = (char*)guest_to_host(dst_va);
    const char* src = (const char*)guest_to_host(get_arg32(1));
    if (dst && src) strcpy(dst, src);
    stdcall_return(dst ? dst_va : 0u, 8);
}

static void bridge_lstrcatA(void) {
    uint32_t dst_va = get_arg32(0);
    char* dst = (char*)guest_to_host(dst_va);
    const char* src = (const char*)guest_to_host(get_arg32(1));
    if (dst && src) strcat(dst, src);
    stdcall_return(dst ? dst_va : 0u, 8);
}

static void bridge_FormatMessageA(void) {
    DWORD flags   = get_arg32(0);
    DWORD msg_id  = get_arg32(2);
    uint32_t buf_va = get_arg32(4);
    DWORD nSize   = get_arg32(5);
    char msg[128];
    snprintf(msg, sizeof(msg), "Win32 error 0x%08X", msg_id);
    DWORD len = (DWORD)strlen(msg);
    if (flags & 0x0100u /* FORMAT_MESSAGE_ALLOCATE_BUFFER */) {
        uint32_t alloc_va = skyrecom_heap_alloc(skyrecom_get_process_heap(), 0x08u, len + 1u);
        if (!alloc_va) { stdcall_return(0u, 28); return; }
        memcpy(guest_to_host(alloc_va), msg, len + 1u);
        uint32_t* pp = (uint32_t*)guest_to_host(buf_va);
        if (pp) *pp = alloc_va;
        stdcall_return(len, 28);
        return;
    }
    char* dst = (char*)guest_to_host(buf_va);
    if (!dst || nSize == 0u) { stdcall_return(0u, 28); return; }
    strncpy(dst, msg, nSize - 1u);
    dst[nSize - 1u] = '\0';
    stdcall_return((DWORD)strlen(dst), 28);
}

static void bridge_VirtualQuery(void) {
    uint32_t va = get_arg32(0);
    uint32_t buf_va = get_arg32(1);
    uint32_t len = get_arg32(2);
    uint32_t* mbi = (uint32_t*)guest_to_host_checked(buf_va, 28u, 1);
    if (!mbi || len < 28u) { stdcall_return(0u, 12); return; }
    DWORD prot = skyrecom_memory_query_protect(va);
    memset(mbi, 0, 28);
    mbi[0] = va & ~0xFFFu;
    mbi[1] = mbi[0];
    mbi[2] = (prot != PAGE_NOACCESS) ? prot : 0u;
    mbi[3] = 0x1000u;
    mbi[4] = (prot != PAGE_NOACCESS) ? MEM_COMMIT : 0x10000u /* MEM_FREE */;
    mbi[5] = prot;
    mbi[6] = 0x00020000u; /* MEM_PRIVATE */
    stdcall_return(28u, 12);
}

static void bridge_IsBadWritePtr(void) {
    uint32_t va = get_arg32(0);
    uint32_t sz = get_arg32(1);
    if (sz == 0u) { stdcall_return(0u, 8); return; }
    stdcall_return(skyrecom_memory_is_writable(va, sz) ? 0u : 1u, 8);
}

static void bridge_GetUserNameA(void) {
    char* buf = (char*)guest_to_host(get_arg32(0));
    uint32_t* pcb = (uint32_t*)guest_to_host(get_arg32(1));
    const char* name = "SkyrimPlayer";
    uint32_t need = (uint32_t)strlen(name) + 1u;
    if (!pcb) { stdcall_return(0u, 8); return; }
    if (!buf || *pcb < need) {
        *pcb = need;
        skyrecom_set_last_error(WIN32_ERR_INSUFFICIENT_BUFFER);
        stdcall_return(0u, 8);
        return;
    }
    memcpy(buf, name, need);
    *pcb = need;
    stdcall_return(1u, 8);
}

static void bridge_GetComputerNameA(void) {
    char* buf = (char*)guest_to_host(get_arg32(0));
    uint32_t* psz = (uint32_t*)guest_to_host(get_arg32(1));
    const char* name = "SKYRECOM-LAB";
    uint32_t len = (uint32_t)strlen(name);
    if (!psz) { stdcall_return(0u, 8); return; }
    if (!buf || *psz <= len) {
        *psz = len + 1u;
        skyrecom_set_last_error(WIN32_ERR_INSUFFICIENT_BUFFER);
        stdcall_return(0u, 8);
        return;
    }
    memcpy(buf, name, len + 1u);
    *psz = len;
    stdcall_return(1u, 8);
}

static void bridge_SHGetFolderPathA(void) {
    /* HRESULT SHGetFolderPathA(hwnd, csidl, hToken, dwFlags, pszPath) */
    uint32_t csidl  = get_arg32(1);
    char*    psz    = (char*)guest_to_host(get_arg32(4));
    if (!psz) { stdcall_return(0x80070057u /* E_INVALIDARG */, 20); return; }
    uint32_t base = csidl & 0xFFu;
    if (base == 0x0005u /* CSIDL_PERSONAL */) {
        snprintf(psz, 260, "C:\\SKYRECOM\\Documents");
    } else if (base == 0x001Cu /* CSIDL_LOCAL_APPDATA */) {
        snprintf(psz, 260, "C:\\SKYRECOM\\AppData\\Local");
    } else {
        snprintf(psz, 260, "C:\\SKYRECOM\\AppData\\Roaming");
    }
    skyrecom_create_directory_a(psz);
    stdcall_return(0u /* S_OK */, 20);
}

/* Honest minimal Registry bridge for Skyrim Installed Path / missing keys */
#define SKYRECOM_HKEY_SKYRIM 0x60000001u
static void bridge_RegOpenKeyExA(void) {
    const char* subkey = (const char*)guest_to_host(get_arg32(1));
    uint32_t* phkResult = (uint32_t*)guest_to_host(get_arg32(4));
    if (subkey && phkResult &&
        (ascii_strcasecmp(subkey, "Software\\Bethesda Softworks\\Skyrim") == 0 ||
         ascii_strcasecmp(subkey, "SOFTWARE\\Wow6432Node\\Bethesda Softworks\\Skyrim") == 0)) {
        *phkResult = SKYRECOM_HKEY_SKYRIM;
        stdcall_return(0u /* ERROR_SUCCESS */, 20);
        return;
    }
    if (phkResult) *phkResult = 0u;
    stdcall_return(2u /* ERROR_FILE_NOT_FOUND */, 20);
}

static void bridge_RegCreateKeyExA(void) {
    uint32_t* phkResult = (uint32_t*)guest_to_host(get_arg32(7));
    if (phkResult) *phkResult = 0u;
    stdcall_return(5u /* ERROR_ACCESS_DENIED */, 36);
}

static void bridge_RegQueryValueExA(void) {
    uint32_t hKey = get_arg32(0);
    const char* val_name = (const char*)guest_to_host(get_arg32(1));
    uint32_t* lpType = (uint32_t*)guest_to_host(get_arg32(3));
    uint8_t*  lpData = (uint8_t*)guest_to_host(get_arg32(4));
    uint32_t* lpcbData = (uint32_t*)guest_to_host(get_arg32(5));
    if (hKey == SKYRECOM_HKEY_SKYRIM && val_name && ascii_strcasecmp(val_name, "Installed Path") == 0) {
        const char* p = s_current_dir;
        uint32_t need = (uint32_t)strlen(p) + 1u;
        if (lpType) *lpType = 1u /* REG_SZ */;
        if (!lpcbData) { stdcall_return(87u, 24); return; }
        if (lpData && *lpcbData < need) { *lpcbData = need; stdcall_return(234u /* ERROR_MORE_DATA */, 24); return; }
        if (lpData) memcpy(lpData, p, need);
        *lpcbData = need;
        stdcall_return(0u, 24);
        return;
    }
    stdcall_return(2u /* ERROR_FILE_NOT_FOUND */, 24);
}

static void bridge_RegSetValueExA(void) { stdcall_return(5u /* ERROR_ACCESS_DENIED */, 24); }
static void bridge_RegCloseKey(void)    { stdcall_return(0u, 4); }

/* OLE32 bridges */
static void bridge_CoInitialize(void)   { stdcall_return(0u /* S_OK */, 4); }
static void bridge_CoInitializeEx(void) { stdcall_return(0u /* S_OK */, 8); }
static void bridge_CoUninitialize(void) { stdcall_return(0u, 0); }
static void bridge_CoTaskMemAlloc(void) {
    uint32_t sz = get_arg32(0);
    stdcall_return(skyrecom_heap_alloc(skyrecom_get_process_heap(), 0u, sz ? sz : 1u), 4);
}
static void bridge_CoTaskMemFree(void) {
    uint32_t va = get_arg32(0);
    if (va) skyrecom_heap_free(skyrecom_get_process_heap(), 0u, va);
    stdcall_return(0u, 4);
}
static void bridge_CoCreateInstance(void) {
    const uint8_t* clsid = (const uint8_t*)guest_to_host_checked(get_arg32(0), 16u, 0);
    const uint8_t* iid   = (const uint8_t*)guest_to_host_checked(get_arg32(3), 16u, 0);
    uint32_t* ppv        = (uint32_t*)guest_to_host_checked(get_arg32(4), 4u, 1);
    if (ppv) *ppv = 0u;
    if (clsid && ppv) {
        uint32_t out_va = 0u, out_hr = 0x80040154u;
        if (skyrecom_audio_co_create_instance(clsid, iid, &out_va, &out_hr)) {
            *ppv = out_va;
            stdcall_return(out_hr, 20);
            return;
        }
    }
    if (clsid && iid) {
        uint32_t c0 = 0, c1 = 0, i0 = 0, i1 = 0;
        memcpy(&c0, clsid, 4u); memcpy(&c1, clsid + 4u, 4u);
        memcpy(&i0, iid, 4u);   memcpy(&i1, iid + 4u, 4u);
        fprintf(stderr, "[SKYRECOM:OLE32] CoCreateInstance CLSID={%08X-%04X-%04X} IID={%08X-%04X-%04X} -> REGDB_E_CLASSNOTREG\n",
                c0, c1 & 0xFFFFu, c1 >> 16, i0, i1 & 0xFFFFu, i1 >> 16);
    }
    stdcall_return(0x80040154u /* REGDB_E_CLASSNOTREG */, 20);
}

/* USER32 / GDI32 Windowing bridges */
static void bridge_GetStockObject(void)   { stdcall_return(skyrecom_win_get_stock_object((int)get_arg32(0)), 4); }
static void bridge_GetSystemMetrics(void) { stdcall_return((uint32_t)skyrecom_win_get_system_metrics((int)get_arg32(0)), 4); }
static void bridge_LoadIconA(void)        { stdcall_return(skyrecom_win_load_icon_a(get_arg32(0), get_arg32(1)), 8); }
static void bridge_RegisterClassA(void)   { stdcall_return(skyrecom_win_register_class_a(get_arg32(0)), 4); }
static void bridge_AdjustWindowRect(void) { stdcall_return(skyrecom_win_adjust_window_rect(get_arg32(0), get_arg32(1), (BOOL)get_arg32(2)) ? 1u : 0u, 12); }
static void bridge_FindWindowA(void) {
    const char* cls = get_arg32(0) ? (const char*)guest_to_host(get_arg32(0)) : NULL;
    const char* ttl = get_arg32(1) ? (const char*)guest_to_host(get_arg32(1)) : NULL;
    stdcall_return(skyrecom_win_find_window_a(cls, ttl), 8);
}
static void bridge_CreateWindowExA(void) {
    uint32_t ex = get_arg32(0);
    const char* cls = get_arg32(1) ? (const char*)guest_to_host(get_arg32(1)) : NULL;
    const char* ttl = get_arg32(2) ? (const char*)guest_to_host(get_arg32(2)) : NULL;
    uint32_t h = skyrecom_win_create_window_ex_a(
        ex, cls, ttl, get_arg32(3),
        (int)get_arg32(4), (int)get_arg32(5), (int)get_arg32(6), (int)get_arg32(7),
        get_arg32(8), get_arg32(9), get_arg32(10), get_arg32(11));
    stdcall_return(h, 48);
}
static void bridge_DefWindowProcA(void) {
    stdcall_return(skyrecom_win_def_window_proc_a(get_arg32(0), get_arg32(1), get_arg32(2), get_arg32(3)), 16);
}
static void bridge_PeekMessageA(void) {
    stdcall_return(skyrecom_win_peek_message_a(get_arg32(0), get_arg32(1), get_arg32(2), get_arg32(3), get_arg32(4)) ? 1u : 0u, 20);
}
static void bridge_TranslateMessage(void) {
    stdcall_return(skyrecom_win_translate_message(get_arg32(0)) ? 1u : 0u, 4);
}
static void bridge_DispatchMessageA(void) {
    stdcall_return(skyrecom_win_dispatch_message_a(get_arg32(0)), 4);
}
static void bridge_GetActiveWindow(void)     { stdcall_return(skyrecom_win_get_active_window(), 0); }
static void bridge_GetForegroundWindow(void) { stdcall_return(skyrecom_win_get_foreground_window(), 0); }
static void bridge_SetForegroundWindow(void) { stdcall_return(skyrecom_win_set_foreground_window(get_arg32(0)) ? 1u : 0u, 4); }
static void bridge_GetWindowLongA(void)      { stdcall_return(skyrecom_win_get_window_long_a(get_arg32(0), (int)get_arg32(1)), 8); }
static void bridge_GetClassLongA(void)       { stdcall_return(skyrecom_win_get_class_long_a(get_arg32(0), (int)get_arg32(1)), 8); }
static void bridge_SetWindowPos(void) {
    stdcall_return(skyrecom_win_set_window_pos(get_arg32(0), get_arg32(1), (int)get_arg32(2), (int)get_arg32(3),
                                              (int)get_arg32(4), (int)get_arg32(5), get_arg32(6)) ? 1u : 0u, 28);
}
static void bridge_GetClientRect(void) { stdcall_return(skyrecom_win_get_client_rect(get_arg32(0), get_arg32(1)) ? 1u : 0u, 8); }
static void bridge_GetWindowInfo(void) { stdcall_return(skyrecom_win_get_window_info(get_arg32(0), get_arg32(1)) ? 1u : 0u, 8); }
static void bridge_SetWindowTextA(void) {
    const char* txt = get_arg32(1) ? (const char*)guest_to_host(get_arg32(1)) : NULL;
    stdcall_return(skyrecom_win_set_window_text_a(get_arg32(0), txt) ? 1u : 0u, 8);
}
static void bridge_GetWindowTextA(void) {
    char* buf = (char*)guest_to_host(get_arg32(1));
    stdcall_return((uint32_t)skyrecom_win_get_window_text_a(get_arg32(0), buf, (int)get_arg32(2)), 12);
}
static void bridge_GetClassNameA(void) {
    char* buf = (char*)guest_to_host(get_arg32(1));
    stdcall_return((uint32_t)skyrecom_win_get_class_name_a(get_arg32(0), buf, (int)get_arg32(2)), 12);
}
static void bridge_ShowCursor(void)   { stdcall_return((uint32_t)skyrecom_win_show_cursor((BOOL)get_arg32(0)), 4); }
static void bridge_GetCursorPos(void) { stdcall_return(skyrecom_win_get_cursor_pos(get_arg32(0)) ? 1u : 0u, 4); }

/* SteamAPI minimal offline stubs (__cdecl: caller cleans stack; 0 = Steam client unavailable) */
static void bridge_SteamAPI_Init(void)               { stdcall_return(0u, 0); }
static void bridge_SteamAPI_RunCallbacks(void)       { stdcall_return(0u, 0); }
static void bridge_SteamAPI_RegisterCallback(void)   { stdcall_return(0u, 0); }
static void bridge_SteamUserStats(void)              { stdcall_return(0u, 0); }
static void bridge_SteamAPI_UnregisterCallback(void) { stdcall_return(0u, 0); }

/* DirectInput8 & XInput 1.3 (Unified SDL3 Physical + Virtual Xbox Controller + Independent COM Keyboard/Mouse) */
static void bridge_DirectInput8Create(void) {
    uint32_t hinst      = get_arg32(0);
    uint32_t dw_version = get_arg32(1);
    uint32_t riid_va    = get_arg32(2);
    uint32_t ppv_out_va = get_arg32(3);
    uint32_t punk_outer = get_arg32(4);
    uint32_t hr = skyrecom_input_dinput8_create(hinst, dw_version, riid_va, ppv_out_va, punk_outer);
    uint32_t* ppv = (uint32_t*)guest_to_host_checked(ppv_out_va, 4u, 0);
    fprintf(stderr, "[SKYRECOM:DINPUT8] DirectInput8Create(ver=0x%X) -> 0x%08X (IDirectInput8A=0x%08X)\n",
            dw_version, hr, ppv ? *ppv : 0u);
    stdcall_return(hr, 20);
}
static void bridge_XInputGetCapabilities(void) {
    uint32_t user_idx = get_arg32(0);
    uint32_t flags    = get_arg32(1);
    SKYRECOM_XINPUT_CAPABILITIES* caps = (SKYRECOM_XINPUT_CAPABILITIES*)guest_to_host_checked(get_arg32(2), sizeof(SKYRECOM_XINPUT_CAPABILITIES), 1);
    stdcall_return(skyrecom_input_xinput_get_capabilities(user_idx, flags, caps), 12);
}
static void bridge_XInputGetState(void) {
    uint32_t user_idx = get_arg32(0);
    SKYRECOM_XINPUT_STATE* st = (SKYRECOM_XINPUT_STATE*)guest_to_host_checked(get_arg32(1), sizeof(SKYRECOM_XINPUT_STATE), 1);
    stdcall_return(skyrecom_input_xinput_get_state(user_idx, st), 8);
}
static void bridge_XInputSetState(void) {
    uint32_t user_idx = get_arg32(0);
    const SKYRECOM_XINPUT_VIBRATION* vib = (const SKYRECOM_XINPUT_VIBRATION*)guest_to_host_checked(get_arg32(1), sizeof(SKYRECOM_XINPUT_VIBRATION), 0);
    stdcall_return(skyrecom_input_xinput_set_state(user_idx, vib), 8);
}

/* Bink conditional AOT (binkw32.dll -> libskyrecom_bink_aot.so) + graceful auto-skip manager */
static void bridge_BinkOpen(void) {
    if (skyrecom_bink_is_aot_active()) {
        uint32_t name_va = get_arg32(0);
        uint32_t flags   = get_arg32(1);
        /* If not BINKFILEHANDLE (0x00800000), verify target .bik exists in VFS first */
        if (!(flags & 0x00800000u)) {
            const char* name = name_va ? (const char*)guest_to_host(name_va) : NULL;
            if (skyrecom_bink_check_availability(name) != SKYRECOM_BINK_AOT_READY) {
                fprintf(stderr, "[BINK] BinkOpen('%s') arquivo ausente — pulando video\n", name ? name : "");
                stdcall_return(0u, 8);
                return;
            }
            fprintf(stderr, "[BINK] BinkOpen('%s', flags=0x%08X) -> AOT binkw32.dll\n", name ? name : "", flags);
        }
        recomp_func_t fn = recomp_lookup(SKYRECOM_BINK_VA_OPEN);
        if (fn) { skyrecom_aot_invoke_pinned(fn); return; }
    }
    stdcall_return(skyrecom_bink_open(get_arg32(0), get_arg32(1)), 8);
}
static void bridge_BinkOpenDirectSound(void) {
    if (skyrecom_bink_is_aot_active()) {
        /* Route DirectSound audio factory to AOT WaveOut -> dedicated FAudio SourceVoice */
        recomp_func_t fn = recomp_lookup(SKYRECOM_BINK_VA_OPEN_WAVEOUT);
        if (fn) { skyrecom_aot_invoke_pinned(fn); return; }
    }
    stdcall_return(skyrecom_bink_open_directsound(get_arg32(0)), 4);
}
static void bridge_BinkNextFrame(void) {
    if (skyrecom_bink_is_aot_active()) {
        recomp_func_t fn = recomp_lookup(SKYRECOM_BINK_VA_NEXT_FRAME);
        if (fn) { skyrecom_aot_invoke_pinned(fn); return; }
    }
    skyrecom_bink_next_frame(get_arg32(0));
    stdcall_return(0u, 4);
}
static void bridge_BinkWait(void) {
    if (skyrecom_bink_is_aot_active()) {
        recomp_func_t fn = recomp_lookup(SKYRECOM_BINK_VA_WAIT);
        if (fn) { skyrecom_aot_invoke_pinned(fn); return; }
    }
    stdcall_return(skyrecom_bink_wait(get_arg32(0)), 4);
}
static void bridge_BinkPause(void) {
    if (skyrecom_bink_is_aot_active()) {
        recomp_func_t fn = recomp_lookup(SKYRECOM_BINK_VA_PAUSE);
        if (fn) { skyrecom_aot_invoke_pinned(fn); return; }
    }
    stdcall_return(skyrecom_bink_pause(get_arg32(0), get_arg32(1)), 8);
}
static void bridge_BinkSetSoundSystem(void) {
    if (skyrecom_bink_is_aot_active()) {
        uint32_t open_fn = get_arg32(0);
        if (open_fn == 0x0106B3B8u || open_fn == SKYRECOM_BINK_VA_OPEN_DIRECTSOUND) {
            /* Redirect Skyrim's DirectSound request to AOT BinkOpenWaveOut (WAVE_MAPPER -> FAudio) */
            uint32_t* st = (uint32_t*)guest_to_host_checked(g_esp + 4u, 8u, 1);
            if (st) {
                st[0] = SKYRECOM_BINK_VA_OPEN_WAVEOUT;
                st[1] = 0xFFFFFFFFu; /* WAVE_MAPPER */
            }
            fprintf(stderr, "[BINK] BinkSetSoundSystem(DirectSound) -> redirected to AOT BinkOpenWaveOut (FAudio)\n");
        }
        recomp_func_t fn = recomp_lookup(SKYRECOM_BINK_VA_SET_SOUND_SYSTEM);
        if (fn) { skyrecom_aot_invoke_pinned(fn); return; }
    }
    stdcall_return(skyrecom_bink_set_sound_system(get_arg32(0), get_arg32(1)), 8);
}
static void bridge_BinkDoFrame(void) {
    if (skyrecom_bink_is_aot_active()) {
        recomp_func_t fn = recomp_lookup(SKYRECOM_BINK_VA_DO_FRAME);
        if (fn) { skyrecom_aot_invoke_pinned(fn); return; }
    }
    stdcall_return(skyrecom_bink_do_frame(get_arg32(0)), 4);
}
static void bridge_BinkCopyToBufferRect(void) {
    if (skyrecom_bink_is_aot_active()) {
        recomp_func_t fn = recomp_lookup(SKYRECOM_BINK_VA_COPY_TO_BUFFER_RECT);
        if (fn) { skyrecom_aot_invoke_pinned(fn); return; }
    }
    uint32_t r = skyrecom_bink_copy_to_buffer_rect(
        get_arg32(0), get_arg32(1), (int32_t)get_arg32(2),
        get_arg32(3), get_arg32(4), get_arg32(5),
        get_arg32(6), get_arg32(7), get_arg32(8), get_arg32(9), get_arg32(10));
    stdcall_return(r, 44);
}
static void bridge_BinkClose(void) {
    if (skyrecom_bink_is_aot_active()) {
        recomp_func_t fn = recomp_lookup(SKYRECOM_BINK_VA_CLOSE);
        if (fn) { skyrecom_aot_invoke_pinned(fn); return; }
    }
    skyrecom_bink_close(get_arg32(0));
    stdcall_return(0u, 4);
}

/* ============================================================================
 * Auxiliary DLL Bridges (for AOT-recompiled guest DLLs such as binkw32.dll)
 * ============================================================================ */

static uint32_t s_error_mode = 0u;

static void bridge_DisableThreadLibraryCalls(void) { stdcall_return(1u, 4); }
static void bridge_SetErrorMode(void) {
    uint32_t prev = s_error_mode;
    s_error_mode = get_arg32(0);
    stdcall_return(prev, 4);
}
static void bridge_LocalAlloc(void) {
    uint32_t flags = get_arg32(0);
    uint32_t bytes = get_arg32(1);
    DWORD hflags = (flags & 0x0040u /* LPTR/LMEM_ZEROINIT */) ? 0x00000008u : 0u;
    uint32_t va = skyrecom_heap_alloc(skyrecom_get_process_heap(), hflags, bytes ? bytes : 1u);
    stdcall_return(va, 8);
}
static void bridge_GetThreadPriority(void) { stdcall_return(0u /* THREAD_PRIORITY_NORMAL */, 4); }
static void bridge_GetEnvironmentVariableA(void) {
    skyrecom_set_last_error(203u /* ERROR_ENVVAR_NOT_FOUND */);
    stdcall_return(0u, 12);
}
static void bridge_GetSystemDirectoryA(void) {
    uint32_t buf_va = get_arg32(0), sz = get_arg32(1);
    const char* s = "C:\\Windows\\System32";
    uint32_t len = (uint32_t)strlen(s);
    if (buf_va && sz > len) {
        char* dst = (char*)guest_to_host_checked(buf_va, len + 1u, 1);
        if (dst) memcpy(dst, s, len + 1u);
    }
    stdcall_return((sz > len) ? len : (len + 1u), 8);
}
static void bridge_GetWindowsDirectoryA(void) {
    uint32_t buf_va = get_arg32(0), sz = get_arg32(1);
    const char* s = "C:\\Windows";
    uint32_t len = (uint32_t)strlen(s);
    if (buf_va && sz > len) {
        char* dst = (char*)guest_to_host_checked(buf_va, len + 1u, 1);
        if (dst) memcpy(dst, s, len + 1u);
    }
    stdcall_return((sz > len) ? len : (len + 1u), 8);
}
static void bridge_timeBeginPeriod(void) { stdcall_return(0u /* TIMERR_NOERROR */, 4); }
static void bridge_timeEndPeriod(void)   { stdcall_return(0u /* TIMERR_NOERROR */, 4); }

/* WINMM waveOut -> isolated FAudio SourceVoice bridges */
static void bridge_waveOutOpen(void) {
    uint32_t r = skyrecom_waveout_open(get_arg32(0), get_arg32(1), get_arg32(2),
                                       get_arg32(3), get_arg32(4), get_arg32(5));
    stdcall_return(r, 24);
}
static void bridge_waveOutPrepareHeader(void) {
    stdcall_return(skyrecom_waveout_prepare_header(get_arg32(0), get_arg32(1), get_arg32(2)), 12);
}
static void bridge_waveOutWrite(void) {
    stdcall_return(skyrecom_waveout_write(get_arg32(0), get_arg32(1), get_arg32(2)), 12);
}
static void bridge_waveOutUnprepareHeader(void) {
    stdcall_return(skyrecom_waveout_unprepare_header(get_arg32(0), get_arg32(1), get_arg32(2)), 12);
}
static void bridge_waveOutPause(void)   { stdcall_return(skyrecom_waveout_pause(get_arg32(0)), 4); }
static void bridge_waveOutRestart(void) { stdcall_return(skyrecom_waveout_restart(get_arg32(0)), 4); }
static void bridge_waveOutReset(void)   { stdcall_return(skyrecom_waveout_reset(get_arg32(0)), 4); }
static void bridge_waveOutClose(void)   { stdcall_return(skyrecom_waveout_close(get_arg32(0)), 4); }
static void bridge_waveOutSetVolume(void) {
    stdcall_return(skyrecom_waveout_set_volume(get_arg32(0), get_arg32(1)), 8);
}

/* Minimal USER32/GDI32 auxiliary bridges for Bink DLL imports (non-D3D9 legacy BinkBuffer APIs) */
static void bridge_GetTopWindow(void) {
    skyrecom_window_snapshot_t ws;
    skyrecom_window_get_snapshot(&ws);
    stdcall_return(ws.guest_hwnd, 4);
}
static void bridge_GetWindow(void)               { stdcall_return(0u, 8); }
static void bridge_GetWindowThreadProcessId(void){
    uint32_t pid_va = get_arg32(1);
    if (pid_va) { uint32_t* p = (uint32_t*)guest_to_host_checked(pid_va, 4u, 1); if (p) *p = 1000u; }
    stdcall_return(1001u, 8);
}
static void bridge_GetWindowRect(void) {
    uint32_t r_va = get_arg32(1);
    if (r_va) {
        int32_t* rc = (int32_t*)guest_to_host_checked(r_va, 16u, 1);
        skyrecom_window_snapshot_t ws;
        skyrecom_window_get_snapshot(&ws);
        if (rc) { rc[0] = 0; rc[1] = 0; rc[2] = (int32_t)(ws.width ? ws.width : 1280u); rc[3] = (int32_t)(ws.height ? ws.height : 720u); }
    }
    stdcall_return(1u, 8);
}
static void bridge_IsIconic(void)                { stdcall_return(0u, 4); }
static void bridge_IsWindowVisible(void)         { stdcall_return(1u, 4); }
static void bridge_ScreenToClient(void)          { stdcall_return(1u, 8); }
static void bridge_ClientToScreen(void)          { stdcall_return(1u, 8); }
static void bridge_GetDC(void)                   { stdcall_return(0x60000001u, 4); }
static void bridge_ReleaseDC(void)               { stdcall_return(1u, 8); }
static void bridge_SetCursor(void)               { stdcall_return(0u, 4); }
static void bridge_UnregisterClassA(void)        { stdcall_return(1u, 8); }
static void bridge_DestroyWindow(void)           { stdcall_return(1u, 4); }
static void bridge_BeginPaint(void)              { stdcall_return(0x60000001u, 8); }
static void bridge_EndPaint(void)                { stdcall_return(1u, 8); }
static void bridge_ChangeDisplaySettingsA(void)  { stdcall_return(0u, 8); }
static void bridge_CreateCompatibleDC(void)      { stdcall_return(0u, 4); }
static void bridge_CreateCompatibleBitmap(void)  { stdcall_return(0u, 12); }
static void bridge_CreateDIBSection(void)        { stdcall_return(0u, 24); }
static void bridge_SelectObject(void)            { stdcall_return(0u, 8); }
static void bridge_DeleteObject(void)            { stdcall_return(1u, 4); }
static void bridge_GetDeviceCaps(void)           { stdcall_return(32u, 8); }
static void bridge_StretchBlt(void)              { stdcall_return(0u, 44); }
static void bridge_GetDIBits(void)               { stdcall_return(0u, 28); }
static void bridge_SetStretchBltMode(void)       { stdcall_return(0u, 8); }
static void bridge_GetPixel(void)                { stdcall_return(0u, 12); }
static void bridge_SetPixel(void)                { stdcall_return(0u, 16); }

/* ============================================================================
 * Auxiliary Win32 (TimeZone/Locale/File/Input/GDI) & X3DAudio1_7 Bridges
 * ============================================================================ */

static void bridge_GetTimeZoneInformation(void) {
    uint32_t out_va = get_arg32(0);
    /* TIME_ZONE_INFORMATION is 172 bytes on x86 */
    uint8_t* tzi = (uint8_t*)guest_to_host_checked(out_va, 172u, 1);
    if (!tzi) {
        skyrecom_set_last_error(WIN32_ERR_INVALID_PARAMETER);
        stdcall_return(0xFFFFFFFFu /* TIME_ZONE_ID_INVALID */, 4);
        return;
    }
    memset(tzi, 0, 172u);
    time_t now = time(NULL);
    struct tm lt_buf, gm_buf;
#if defined(_WIN32)
    localtime_s(&lt_buf, &now);
    gmtime_s(&gm_buf, &now);
#else
    localtime_r(&now, &lt_buf);
    gmtime_r(&now, &gm_buf);
#endif
    int diff_min = ((gm_buf.tm_hour - lt_buf.tm_hour) * 60) + (gm_buf.tm_min - lt_buf.tm_min);
    if (gm_buf.tm_yday != lt_buf.tm_yday) {
        if ((gm_buf.tm_year > lt_buf.tm_year) || (gm_buf.tm_year == lt_buf.tm_year && gm_buf.tm_yday > lt_buf.tm_yday))
            diff_min += 1440;
        else
            diff_min -= 1440;
    }
    int32_t bias = (int32_t)diff_min;
    memcpy(tzi, &bias, 4u);
    /* StandardName (UTF-16 "UTC" at +4) */
    uint16_t* sname = (uint16_t*)(tzi + 4u);
    sname[0] = 'U'; sname[1] = 'T'; sname[2] = 'C'; sname[3] = 0;
    uint16_t* dname = (uint16_t*)(tzi + 88u);
    dname[0] = 'U'; dname[1] = 'T'; dname[2] = 'C'; dname[3] = 0;
    stdcall_return(0u /* TIME_ZONE_ID_UNKNOWN (no DST transitions) */, 4);
}

static void bridge_SystemTimeToTzSpecificLocalTime(void) {
    const uint16_t* utc = (const uint16_t*)guest_to_host_checked(get_arg32(1), 16u, 0);
    uint16_t* loc       = (uint16_t*)guest_to_host_checked(get_arg32(2), 16u, 1);
    if (!utc || !loc) { stdcall_return(0u, 12); return; }
    memcpy(loc, utc, 16u);
    stdcall_return(1u, 12);
}

static void bridge_GetDateFormatA(void) {
    const uint16_t* st = (const uint16_t*)guest_to_host_checked(get_arg32(2), 16u, 0);
    char* out          = (char*)guest_to_host(get_arg32(4));
    int cch            = (int)get_arg32(5);
    char tmp[64];
    if (st) {
        snprintf(tmp, sizeof(tmp), "%02u/%02u/%04u", (unsigned)st[1], (unsigned)st[3], (unsigned)st[0]);
    } else {
        time_t now = time(NULL);
        struct tm tm_now;
#if defined(_WIN32)
        localtime_s(&tm_now, &now);
#else
        localtime_r(&now, &tm_now);
#endif
        snprintf(tmp, sizeof(tmp), "%02d/%02d/%04d", tm_now.tm_mon + 1, tm_now.tm_mday, tm_now.tm_year + 1900);
    }
    int need = (int)strlen(tmp) + 1;
    if (cch == 0) { stdcall_return((uint32_t)need, 24); return; }
    if (!out || cch < need) { skyrecom_set_last_error(WIN32_ERR_INSUFFICIENT_BUFFER); stdcall_return(0u, 24); return; }
    memcpy(out, tmp, (size_t)need);
    stdcall_return((uint32_t)need, 24);
}

static void bridge_GetTimeFormatA(void) {
    const uint16_t* st = (const uint16_t*)guest_to_host_checked(get_arg32(2), 16u, 0);
    char* out          = (char*)guest_to_host(get_arg32(4));
    int cch            = (int)get_arg32(5);
    char tmp[64];
    if (st) {
        snprintf(tmp, sizeof(tmp), "%02u:%02u:%02u", (unsigned)st[4], (unsigned)st[5], (unsigned)st[6]);
    } else {
        time_t now = time(NULL);
        struct tm tm_now;
#if defined(_WIN32)
        localtime_s(&tm_now, &now);
#else
        localtime_r(&now, &tm_now);
#endif
        snprintf(tmp, sizeof(tmp), "%02d:%02d:%02d", tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec);
    }
    int need = (int)strlen(tmp) + 1;
    if (cch == 0) { stdcall_return((uint32_t)need, 24); return; }
    if (!out || cch < need) { skyrecom_set_last_error(WIN32_ERR_INSUFFICIENT_BUFFER); stdcall_return(0u, 24); return; }
    memcpy(out, tmp, (size_t)need);
    stdcall_return((uint32_t)need, 24);
}

static void bridge_GetFileInformationByHandle(void) {
    HANDLE h = (HANDLE)(uintptr_t)get_arg32(0);
    /* BY_HANDLE_FILE_INFORMATION = 52 bytes */
    uint32_t* info = (uint32_t*)guest_to_host_checked(get_arg32(1), 52u, 1);
    if (!info) { stdcall_return(0u, 8); return; }
    DWORD hi = 0u;
    DWORD lo = skyrecom_get_file_size(h, &hi);
    if (lo == INVALID_FILE_SIZE) { stdcall_return(0u, 8); return; }
    memset(info, 0, 52u);
    info[0] = FILE_ATTRIBUTE_ARCHIVE;
    info[8] = hi;
    info[9] = lo;
    info[10] = 1u; /* nNumberOfLinks */
    info[12] = (uint32_t)(uintptr_t)h;
    stdcall_return(1u, 8);
}

static void bridge_CompareStringA(void) {
    uint32_t flags = get_arg32(1);
    const char* s1 = (const char*)guest_to_host(get_arg32(2));
    int n1         = (int)get_arg32(3);
    const char* s2 = (const char*)guest_to_host(get_arg32(4));
    int n2         = (int)get_arg32(5);
    if (!s1 || !s2) { stdcall_return(0u, 24); return; }
    size_t l1 = (n1 < 0) ? strlen(s1) : (size_t)n1;
    size_t l2 = (n2 < 0) ? strlen(s2) : (size_t)n2;
    int ci = (flags & 1u /* NORM_IGNORECASE */) != 0u;
    size_t m = l1 < l2 ? l1 : l2;
    int cmp = 0;
    for (size_t i = 0; i < m; ++i) {
        int a = ci ? tolower((unsigned char)s1[i]) : (unsigned char)s1[i];
        int b = ci ? tolower((unsigned char)s2[i]) : (unsigned char)s2[i];
        if (a != b) { cmp = (a < b) ? -1 : 1; break; }
    }
    if (cmp == 0 && l1 != l2) cmp = (l1 < l2) ? -1 : 1;
    stdcall_return((uint32_t)(cmp < 0 ? 1u : (cmp > 0 ? 3u : 2u)), 24);
}

static void bridge_CompareStringW(void) {
    uint32_t flags     = get_arg32(1);
    const uint16_t* s1 = (const uint16_t*)guest_to_host(get_arg32(2));
    int n1             = (int)get_arg32(3);
    const uint16_t* s2 = (const uint16_t*)guest_to_host(get_arg32(4));
    int n2             = (int)get_arg32(5);
    if (!s1 || !s2) { stdcall_return(0u, 24); return; }
    size_t l1 = 0u, l2 = 0u;
    if (n1 < 0) { while (s1[l1]) l1++; } else l1 = (size_t)n1;
    if (n2 < 0) { while (s2[l2]) l2++; } else l2 = (size_t)n2;
    int ci = (flags & 1u) != 0u;
    size_t m = l1 < l2 ? l1 : l2;
    int cmp = 0;
    for (size_t i = 0; i < m; ++i) {
        uint16_t a = s1[i], b = s2[i];
        if (ci && a < 128u) a = (uint16_t)tolower((int)a);
        if (ci && b < 128u) b = (uint16_t)tolower((int)b);
        if (a != b) { cmp = (a < b) ? -1 : 1; break; }
    }
    if (cmp == 0 && l1 != l2) cmp = (l1 < l2) ? -1 : 1;
    stdcall_return((uint32_t)(cmp < 0 ? 1u : (cmp > 0 ? 3u : 2u)), 24);
}

/* Per-thread Win32 User-Mode I/O Completion APC queue for ReadFileEx/WriteFileEx + alertable SleepEx */
typedef struct {
    uint32_t completion_va;
    uint32_t err_code;
    uint32_t bytes_xfer;
    uint32_t overlapped_va;
} win32_io_apc_t;

#define WIN32_IO_APC_CAP 64u
static _Thread_local win32_io_apc_t t_io_apc_q[WIN32_IO_APC_CAP];
static _Thread_local uint32_t       t_io_apc_head = 0u;
static _Thread_local uint32_t       t_io_apc_tail = 0u;

static void win32_queue_io_apc(uint32_t completion_va, uint32_t err_code,
                               uint32_t bytes_xfer, uint32_t overlapped_va) {
    if (!completion_va) return;
    uint32_t next_tail = (t_io_apc_tail + 1u) % WIN32_IO_APC_CAP;
    if (next_tail == t_io_apc_head) {
        /* Drop oldest only if completely saturated (should never happen with 64 slots) */
        t_io_apc_head = (t_io_apc_head + 1u) % WIN32_IO_APC_CAP;
    }
    t_io_apc_q[t_io_apc_tail].completion_va = completion_va;
    t_io_apc_q[t_io_apc_tail].err_code      = err_code;
    t_io_apc_q[t_io_apc_tail].bytes_xfer    = bytes_xfer;
    t_io_apc_q[t_io_apc_tail].overlapped_va = overlapped_va;
    t_io_apc_tail = next_tail;
}

static int win32_drain_io_apcs(void) {
    int ran = 0;
    while (t_io_apc_head != t_io_apc_tail) {
        win32_io_apc_t apc = t_io_apc_q[t_io_apc_head];
        t_io_apc_head = (t_io_apc_head + 1u) % WIN32_IO_APC_CAP;
        recomp_func_t fn = recomp_lookup(apc.completion_va);
        if (!fn) continue;

        SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
        uint32_t s_eax = SKYRECOM_REG_EAX(ctx), s_ecx = SKYRECOM_REG_ECX(ctx), s_edx = SKYRECOM_REG_EDX(ctx);
        uint32_t s_ebx = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx);
        uint32_t s_ebp = ctx->r_ebp, s_esp = SKYRECOM_REG_ESP(ctx);
        uint32_t s_fn  = ctx->cur_func;

        uint32_t call_esp = (s_esp - 64u) & ~0xFu;
        uint32_t* sp = (uint32_t*)guest_to_host_checked(call_esp, 16u, 1);
        if (sp) {
            sp[0] = 0xDEAD00A3u;
            sp[1] = apc.err_code;
            sp[2] = apc.bytes_xfer;
            sp[3] = apc.overlapped_va;
            SKYRECOM_REG_ESP(ctx)    = call_esp;
            ctx->cur_func = apc.completion_va;
            skyrecom_aot_invoke_pinned(fn);
            ran = 1;
        }

        SKYRECOM_REG_EAX(ctx) = s_eax; SKYRECOM_REG_ECX(ctx) = s_ecx; SKYRECOM_REG_EDX(ctx) = s_edx;
        SKYRECOM_REG_EBX(ctx) = s_ebx; SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi;
        ctx->r_ebp = s_ebp; SKYRECOM_REG_ESP(ctx) = s_esp;
        ctx->cur_func = s_fn;
    }
    return ran;
}

static void bridge_ReadFileEx(void) {
    HANDLE   h      = (HANDLE)(uintptr_t)get_arg32(0);
    uint32_t buf_va = get_arg32(1);
    DWORD    nbytes = get_arg32(2);
    uint32_t ov_va  = get_arg32(3);
    uint32_t cb_va  = get_arg32(4);

    win32_overlapped32_t* ov = (win32_overlapped32_t*)guest_to_host_checked(ov_va, sizeof(*ov), 1);
    void* buf = nbytes ? guest_to_host_checked(buf_va, nbytes, 1) : NULL;
    if (!ov || (nbytes && !buf)) {
        skyrecom_set_last_error(87u /* ERROR_INVALID_PARAMETER */);
        stdcall_return(0u, 20);
        return;
    }

    uint64_t off = ((uint64_t)ov->OffsetHigh << 32) | (uint64_t)ov->Offset;
    DWORD got = 0u;
    BOOL ok = skyrecom_read_file_at(h, off, buf, nbytes, &got);
    if (!ok) {
        stdcall_return(0u, 20);
        return;
    }

    uint32_t err = (nbytes > 0u && got == 0u) ? 38u /* ERROR_HANDLE_EOF */ : 0u;
    ov->Internal     = err ? 0xC0000011u : 0u;
    ov->InternalHigh = got;
    if (cb_va) {
        win32_queue_io_apc(cb_va, err, got, ov_va);
    }
    static volatile uint32_t s_rfe_logs = 0u;
    uint32_t cnt = __atomic_add_fetch(&s_rfe_logs, 1u, __ATOMIC_RELAXED);
    if (cnt <= 8u || (cnt % 200u) == 0u) {
        fprintf(stderr, "[SKYRECOM:IO] ReadFileEx #%u (h=0x%X off=%llu req=%u got=%u cb=0x%08X) -> TRUE\n",
                cnt, (uint32_t)(uintptr_t)h, (unsigned long long)off, nbytes, got, cb_va);
    }
    stdcall_return(1u, 20);
}

static void bridge_WriteFileEx(void) {
    HANDLE   h      = (HANDLE)(uintptr_t)get_arg32(0);
    uint32_t buf_va = get_arg32(1);
    DWORD    nbytes = get_arg32(2);
    uint32_t ov_va  = get_arg32(3);
    uint32_t cb_va  = get_arg32(4);

    win32_overlapped32_t* ov = (win32_overlapped32_t*)guest_to_host_checked(ov_va, sizeof(*ov), 1);
    const void* buf = nbytes ? guest_to_host_checked(buf_va, nbytes, 0) : NULL;
    if (!ov || (nbytes && !buf)) {
        skyrecom_set_last_error(87u);
        stdcall_return(0u, 20);
        return;
    }

    uint64_t off = ((uint64_t)ov->OffsetHigh << 32) | (uint64_t)ov->Offset;
    DWORD put = 0u;
    BOOL ok = skyrecom_write_file_at(h, off, buf, nbytes, &put);
    if (!ok) {
        stdcall_return(0u, 20);
        return;
    }

    ov->Internal     = 0u;
    ov->InternalHigh = put;
    if (cb_va) {
        win32_queue_io_apc(cb_va, 0u, put, ov_va);
    }
    stdcall_return(1u, 20);
}

static void bridge_SleepEx(void) {
    DWORD ms = get_arg32(0);
    BOOL alertable = (BOOL)get_arg32(1);
    if (alertable && t_io_apc_head != t_io_apc_tail) {
        win32_drain_io_apcs();
        stdcall_return(0x000000C0u /* WAIT_IO_COMPLETION */, 8);
        return;
    }
    skyrecom_sleep(ms);
    if (alertable && t_io_apc_head != t_io_apc_tail) {
        win32_drain_io_apcs();
        stdcall_return(0x000000C0u /* WAIT_IO_COMPLETION */, 8);
        return;
    }
    stdcall_return(0u, 8);
}
static void bridge_SetFileTime(void) { stdcall_return(1u, 16); }
static void bridge_SetEnvironmentVariableA(void) {
    const char* k = (const char*)guest_to_host(get_arg32(0));
    const char* v = (const char*)guest_to_host(get_arg32(1));
    if (!k || !*k) { stdcall_return(0u, 8); return; }
#if defined(_WIN32)
    stdcall_return(_putenv_s(k, v ? v : "") == 0 ? 1u : 0u, 8);
#else
    int rc = v ? setenv(k, v, 1) : unsetenv(k);
    stdcall_return(rc == 0 ? 1u : 0u, 8);
#endif
}
static void bridge_OpenEventA(void) { skyrecom_set_last_error(2u /* ERROR_FILE_NOT_FOUND */); stdcall_return(0u, 12); }
static void bridge_OpenMutexA(void) { skyrecom_set_last_error(2u /* ERROR_FILE_NOT_FOUND */); stdcall_return(0u, 12); }
static void bridge_SetStdHandle(void) { stdcall_return(1u, 8); }
static void bridge_EnumSystemLocalesA(void) { stdcall_return(1u, 8); }
static void bridge_SuspendThread(void) { skyrecom_set_last_error(WIN32_ERR_NOT_SUPPORTED); stdcall_return(0xFFFFFFFFu, 4); }
static void bridge_PeekNamedPipe(void) { skyrecom_set_last_error(109u /* ERROR_BROKEN_PIPE */); stdcall_return(0u, 24); }

/* US QWERTY DirectInput/AT ScanCode -> Win32 VK mapping table */
static uint32_t vsc_to_vk_us(uint32_t sc) {
    static const uint8_t k_vsc_to_vk[128] = {
        /* 0x00 */ 0x00, 0x1B, '1',  '2',  '3',  '4',  '5',  '6',
        /* 0x08 */ '7',  '8',  '9',  '0',  0xBD, 0xBB, 0x08, 0x09,
        /* 0x10 */ 'Q',  'W',  'E',  'R',  'T',  'Y',  'U',  'I',
        /* 0x18 */ 'O',  'P',  0xDB, 0xDD, 0x0D, 0x11, 'A',  'S',
        /* 0x20 */ 'D',  'F',  'G',  'H',  'J',  'K',  'L',  0xBA,
        /* 0x28 */ 0xDE, 0xC0, 0x10, 0xDC, 'Z',  'X',  'C',  'V',
        /* 0x30 */ 'B',  'N',  'M',  0xBC, 0xBE, 0xBF, 0x10, 0x6A,
        /* 0x38 */ 0x12, 0x20, 0x14, 0x70, 0x71, 0x72, 0x73, 0x74,
        /* 0x40 */ 0x75, 0x76, 0x77, 0x78, 0x79, 0x90, 0x91, 0x24,
        /* 0x48 */ 0x26, 0x21, 0x6D, 0x25, 0x0C, 0x27, 0x6B, 0x23,
        /* 0x50 */ 0x28, 0x22, 0x2D, 0x2E, 0x00, 0x00, 0xE2, 0x7A,
        /* 0x58 */ 0x7B
    };
    uint32_t base = sc & 0x7Fu;
    if (sc == 0x7Eu) return 0xE7u; /* VK_PACKET: synthetic Unicode text injection */
    if (sc == 0xC8u) return 0x26u; /* UP */
    if (sc == 0xD0u) return 0x28u; /* DOWN */
    if (sc == 0xCBu) return 0x25u; /* LEFT */
    if (sc == 0xCDu) return 0x27u; /* RIGHT */
    if (sc == 0xD3u) return 0x2Eu; /* DELETE */
    if (sc == 0xC7u) return 0x24u; /* HOME */
    if (sc == 0xCFu) return 0x23u; /* END */
    if (sc == 0x9Cu) return 0x0Du; /* NUMPAD ENTER */
    if (sc == 0x9Du) return 0xA3u; /* RCTRL */
    if (sc == 0xB8u) return 0xA5u; /* RALT */
    return (base < 128u) ? (uint32_t)k_vsc_to_vk[base] : 0u;
}

static uint32_t vk_to_vsc_us(uint32_t vk) {
    for (uint32_t sc = 1u; sc < 0x59u; ++sc) {
        if (vsc_to_vk_us(sc) == vk) return sc;
    }
    return 0u;
}

static void bridge_MapVirtualKeyA(void) {
    uint32_t code = get_arg32(0);
    uint32_t type = get_arg32(1);
    uint32_t ret = 0u;
    if (type == 0u /* MAPVK_VK_TO_VSC */ || type == 4u) {
        ret = vk_to_vsc_us(code);
    } else if (type == 1u /* MAPVK_VSC_TO_VK */ || type == 3u /* MAPVK_VSC_TO_VK_EX */) {
        ret = vsc_to_vk_us(code);
    } else if (type == 2u /* MAPVK_VK_TO_CHAR */) {
        if ((code >= 'A' && code <= 'Z') || (code >= '0' && code <= '9') || code == ' ') ret = code;
        else if (code == 0x0Du) ret = '\r';
        else if (code == 0x08u) ret = '\b';
        else if (code == 0x09u) ret = '\t';
        else if (code == 0xBDu) ret = '-';
        else if (code == 0xBBu) ret = '=';
        else if (code == 0xBCu) ret = ',';
        else if (code == 0xBEu) ret = '.';
        else if (code == 0xBFu) ret = '/';
        else if (code == 0xBAu) ret = ';';
        else if (code == 0xDEu) ret = '\'';
        else if (code == 0xDBu) ret = '[';
        else if (code == 0xDDu) ret = ']';
        else if (code == 0xDCu) ret = '\\';
        else if (code == 0xC0u) ret = '`';
    }
    stdcall_return(ret, 8);
}

static void bridge_GetKeyboardLayout(void) { stdcall_return(0x04090409u, 4); }
static void bridge_ToUnicode(void) {
    uint32_t vk   = get_arg32(0);
    uint32_t sc   = get_arg32(1);
    const uint8_t* kstate = (const uint8_t*)guest_to_host_checked(get_arg32(2), 256u, 0);
    uint16_t* buf = (uint16_t*)guest_to_host_checked(get_arg32(3), 4u, 1);
    int cch       = (int)get_arg32(4);
    if (!buf || cch <= 0) { stdcall_return(0u, 24); return; }
    uint16_t ch = 0u;
    if (vk == 0xE7u || sc == 0x7Eu) {
        ch = skyrecom_input_pop_unicode_char();
    } else {
        int shift = (kstate && ((kstate[0x10] & 0x80u) || (kstate[0xA0] & 0x80u) || (kstate[0xA1] & 0x80u))) ? 1 : 0;
        if (vk >= 'A' && vk <= 'Z') {
            ch = (uint16_t)(shift ? vk : (vk + ('a' - 'A')));
        } else if (vk >= '0' && vk <= '9') {
            static const char k_sh_dig[10] = { ')', '!', '@', '#', '$', '%', '^', '&', '*', '(' };
            ch = (uint16_t)(shift ? k_sh_dig[vk - '0'] : (char)vk);
        } else {
            switch (vk) {
                case ' ':  ch = ' '; break;
                case 0xBDu: ch = shift ? '_' : '-'; break;
                case 0xBBu: ch = shift ? '+' : '='; break;
                case 0xDBu: ch = shift ? '{' : '['; break;
                case 0xDDu: ch = shift ? '}' : ']'; break;
                case 0xDCu: ch = shift ? '|' : '\\'; break;
                case 0xBAu: ch = shift ? ':' : ';'; break;
                case 0xDEu: ch = shift ? '"' : '\''; break;
                case 0xBCu: ch = shift ? '<' : ','; break;
                case 0xBEu: ch = shift ? '>' : '.'; break;
                case 0xBFu: ch = shift ? '?' : '/'; break;
                case 0xC0u: ch = shift ? '~' : '`'; break;
                default: break;
            }
        }
    }
    if (ch) { buf[0] = ch; if (cch > 1) buf[1] = 0u; stdcall_return(1u, 24); return; }
    stdcall_return(0u, 24);
}
static void bridge_GetAsyncKeyState(void) { stdcall_return((uint32_t)skyrecom_input_get_vk_state((int)get_arg32(0)), 4); }
static void bridge_GetKeyState(void)      { stdcall_return((uint32_t)skyrecom_input_get_vk_state((int)get_arg32(0)), 4); }
static void bridge_SetWindowsHookExA(void) { skyrecom_set_last_error(WIN32_ERR_NOT_SUPPORTED); stdcall_return(0u, 16); }
static void bridge_CallNextHookEx(void)   { stdcall_return(0u, 16); }
static void bridge_UnhookWindowsHookEx(void) { stdcall_return(0u, 4); }
static void bridge_GetDlgItem(void)       { stdcall_return(0u, 8); }
static void bridge_EnumChildWindows(void) { stdcall_return(1u, 12); }
static void bridge_CreateDCA(void)        { stdcall_return(0x5000DC01u, 16); }
static void bridge_DeleteDC(void)         { stdcall_return(1u, 4); }
static void bridge_ExtEscape(void)        { stdcall_return(0u, 24); }

/* X3DAudio1_7.dll (__cdecl!): Delegated to F3DAudio (in audio.c / libFAudio.so) */
static inline void cdecl_return(uint32_t ret_val) { stdcall_return(ret_val, 0); }

static void bridge_X3DAudioInitialize(void) {
    uint32_t mask = get_arg32(0);
    uint32_t sos_bits = get_arg32(1);
    float sos = 343.5f;
    memcpy(&sos, &sos_bits, 4u);
    skyrecom_x3daudio_initialize(mask, sos, get_arg32(2));
    cdecl_return(0u);
}

static void bridge_X3DAudioCalculate(void) {
    skyrecom_x3daudio_calculate(get_arg32(0), get_arg32(1), get_arg32(2), get_arg32(3), get_arg32(4));
    cdecl_return(0u);
}

/* ============================================================================
 * Centralized Declarative Win32 Bridge Table (Counts Derived Automatically!)
 * ============================================================================ */
typedef struct {
    uint32_t      iat_va;
    const char*   api_name;
    recomp_func_t bridge;
} win32_bridge_spec_t;

static const win32_bridge_spec_t s_win32_bridges[] = {
    /* Memory & Multi-Heap */
    { 0x0106B268u, "VirtualAlloc",        bridge_VirtualAlloc },
    { 0x0106B258u, "VirtualFree",         bridge_VirtualFree },
    { 0x0106B1D4u, "GetProcessHeap",      bridge_GetProcessHeap },
    { 0x0106B188u, "HeapCreate",          bridge_HeapCreate },
    { 0x0106B1E0u, "IsDebuggerPresent",   bridge_IsDebuggerPresent },
    { 0x0106B1CCu, "HeapAlloc",           bridge_HeapAlloc },
    { 0x0106B184u, "HeapReAlloc",         bridge_HeapReAlloc },
    { 0x0106B1C8u, "HeapSize",            bridge_HeapSize },
    { 0x0106B1DCu, "HeapFree",            bridge_HeapFree },
    /* TLS & LastError */
    { 0x0106B134u, "TlsAlloc",            bridge_TlsAlloc },
    { 0x0106B12Cu, "TlsFree",             bridge_TlsFree },
    { 0x0106B130u, "TlsGetValue",         bridge_TlsGetValue },
    { 0x0106B110u, "TlsSetValue",         bridge_TlsSetValue },
    { 0x0106B058u, "GetLastError",        bridge_GetLastError },
    { 0x0106B198u, "SetLastError",        bridge_SetLastError },
    /* Sync, Threads & Atomics */
    { 0x0106B068u, "InitializeCriticalSection",             bridge_InitializeCriticalSection },
    { 0x0106B204u, "InitializeCriticalSectionAndSpinCount", bridge_InitializeCriticalSectionAndSpinCount },
    { 0x0106B06Cu, "DeleteCriticalSection",                 bridge_DeleteCriticalSection },
    { 0x0106B070u, "EnterCriticalSection",                  bridge_EnterCriticalSection },
    { 0x0106B074u, "LeaveCriticalSection",                  bridge_LeaveCriticalSection },
    { 0x0106B0D0u, "CreateEventA",        bridge_CreateEventA },
    { 0x0106B15Cu, "SetEvent",            bridge_SetEvent },
    { 0x0106B0C4u, "ResetEvent",          bridge_ResetEvent },
    { 0x0106B0C0u, "CreateMutexA",        bridge_CreateMutexA },
    { 0x0106B0D4u, "ReleaseMutex",        bridge_ReleaseMutex },
    { 0x0106B060u, "CreateSemaphoreA",    bridge_CreateSemaphoreA },
    { 0x0106B160u, "ReleaseSemaphore",    bridge_ReleaseSemaphore },
    { 0x0106B158u, "WaitForSingleObject", bridge_WaitForSingleObject },
    { 0x0106B230u, "WaitForMultipleObjects", bridge_WaitForMultipleObjects },
    { 0x0106B148u, "Sleep",               bridge_Sleep },
    { 0x0106B150u, "InterlockedIncrement",       bridge_InterlockedIncrement },
    { 0x0106B154u, "InterlockedDecrement",       bridge_InterlockedDecrement },
    { 0x0106B0A8u, "InterlockedExchange",        bridge_InterlockedExchange },
    { 0x0106B14Cu, "InterlockedCompareExchange", bridge_InterlockedCompareExchange },
    { 0x0106B0ACu, "InterlockedExchangeAdd",     bridge_InterlockedExchangeAdd },
    { 0x0106B27Cu, "CreateThread",        bridge_CreateThread },
    { 0x0106B0D8u, "ResumeThread",        bridge_ResumeThread },
    { 0x0106B1F8u, "GetExitCodeThread",   bridge_GetExitCodeThread },
    { 0x0106B278u, "ExitThread",          bridge_ExitThread },
    { 0x0106B0E0u, "SetThreadPriority",   bridge_SetThreadPriority },
    { 0x0106B0E4u, "SetThreadAffinityMask", bridge_SetThreadAffinityMask },
    { 0x0106B1F4u, "SetThreadIdealProcessor", bridge_SetThreadIdealProcessor },
    /* VFS, FileTime, Enumeration, INI & Handles */
    { 0x0106B24Cu, "CreateFileA",         bridge_CreateFileA },
    { 0x0106B284u, "ReadFile",            bridge_ReadFile },
    { 0x0106B288u, "WriteFile",           bridge_WriteFile },
    { 0x0106B140u, "SetFilePointer",      bridge_SetFilePointer },
    { 0x0106B28Cu, "SetFilePointerEx",    bridge_SetFilePointerEx },
    { 0x0106B294u, "GetFileSizeEx",       bridge_GetFileSizeEx },
    { 0x0106B298u, "GetFileTime",         bridge_GetFileTime },
    { 0x0106B038u, "CompareFileTime",     bridge_CompareFileTime },
    { 0x0106B04Cu, "FileTimeToLocalFileTime", bridge_FileTimeToLocalFileTime },
    { 0x0106B088u, "LocalFileTimeToFileTime", bridge_LocalFileTimeToFileTime },
    { 0x0106B048u, "FileTimeToSystemTime",bridge_FileTimeToSystemTime },
    { 0x0106B08Cu, "SystemTimeToFileTime",bridge_SystemTimeToFileTime },
    { 0x0106B220u, "GetFileAttributesA",  bridge_GetFileAttributesA },
    { 0x0106B26Cu, "GetFileAttributesExA",bridge_GetFileAttributesExA },
    { 0x0106B200u, "GetFullPathNameA",    bridge_GetFullPathNameA },
    { 0x0106B05Cu, "CreateDirectoryA",    bridge_CreateDirectoryA },
    { 0x0106B094u, "DeleteFileA",         bridge_DeleteFileA },
    { 0x0106B0A0u, "CopyFileA",           bridge_CopyFileA },
    { 0x0106B250u, "MoveFileA",           bridge_MoveFileA },
    { 0x0106B254u, "FlushFileBuffers",    bridge_FlushFileBuffers },
    { 0x0106B290u, "SetEndOfFile",        bridge_SetEndOfFile },
    { 0x0106B03Cu, "FindFirstFileA",      bridge_FindFirstFileA },
    { 0x0106B0C8u, "FindNextFileA",       bridge_FindNextFileA },
    { 0x0106B128u, "FindClose",           bridge_FindClose },
    { 0x0106B270u, "GetDiskFreeSpaceExA", bridge_GetDiskFreeSpaceExA },
    { 0x0106B224u, "GetPrivateProfileIntA",    bridge_GetPrivateProfileIntA },
    { 0x0106B22Cu, "GetPrivateProfileStringA", bridge_GetPrivateProfileStringA },
    { 0x0106B228u, "WritePrivateProfileStringA", bridge_WritePrivateProfileStringA },
    { 0x0106B050u, "LocalFree",           bridge_LocalFree },
    { 0x0106B040u, "lstrcpyA",            bridge_lstrcpyA },
    { 0x0106B044u, "lstrcatA",            bridge_lstrcatA },
    { 0x0106B054u, "FormatMessageA",      bridge_FormatMessageA },
    { 0x0106B11Cu, "VirtualQuery",        bridge_VirtualQuery },
    { 0x0106B1B4u, "IsBadWritePtr",       bridge_IsBadWritePtr },
    { 0x0106B210u, "GetComputerNameA",    bridge_GetComputerNameA },
    { 0x0106B014u, "GetUserNameA",        bridge_GetUserNameA },
    { 0x0106B2A4u, "SHGetFolderPathA",    bridge_SHGetFolderPathA },
    { 0x0106B000u, "RegCloseKey",         bridge_RegCloseKey },
    { 0x0106B004u, "RegSetValueExA",      bridge_RegSetValueExA },
    { 0x0106B008u, "RegQueryValueExA",    bridge_RegQueryValueExA },
    { 0x0106B00Cu, "RegOpenKeyExA",       bridge_RegOpenKeyExA },
    { 0x0106B010u, "RegCreateKeyExA",     bridge_RegCreateKeyExA },
    { 0x0106B444u, "CoInitialize",        bridge_CoInitialize },
    { 0x0106B438u, "CoInitializeEx",      bridge_CoInitializeEx },
    { 0x0106B440u, "CoUninitialize",      bridge_CoUninitialize },
    { 0x0106B430u, "CoTaskMemAlloc",      bridge_CoTaskMemAlloc },
    { 0x0106B434u, "CoTaskMemFree",       bridge_CoTaskMemFree },
    { 0x0106B43Cu, "CoCreateInstance",    bridge_CoCreateInstance },
    { 0x0106B02Cu, "GetStockObject",      bridge_GetStockObject },
    { 0x0106B2ECu, "GetSystemMetrics",    bridge_GetSystemMetrics },
    { 0x0106B2D0u, "LoadIconA",           bridge_LoadIconA },
    { 0x0106B2CCu, "RegisterClassA",      bridge_RegisterClassA },
    { 0x0106B2C8u, "AdjustWindowRect",    bridge_AdjustWindowRect },
    { 0x0106B2F0u, "FindWindowA",         bridge_FindWindowA },
    { 0x0106B2C4u, "CreateWindowExA",     bridge_CreateWindowExA },
    { 0x0106B2B8u, "DefWindowProcA",      bridge_DefWindowProcA },
    { 0x0106B2B0u, "PeekMessageA",        bridge_PeekMessageA },
    { 0x0106B2ACu, "TranslateMessage",    bridge_TranslateMessage },
    { 0x0106B2B4u, "DispatchMessageA",    bridge_DispatchMessageA },
    { 0x0106B2DCu, "GetActiveWindow",     bridge_GetActiveWindow },
    { 0x0106B2E0u, "GetForegroundWindow", bridge_GetForegroundWindow },
    { 0x0106B2D4u, "SetForegroundWindow", bridge_SetForegroundWindow },
    { 0x0106B2F4u, "GetWindowLongA",      bridge_GetWindowLongA },
    { 0x0106B2E4u, "GetClassLongA",       bridge_GetClassLongA },
    { 0x0106B2F8u, "SetWindowPos",        bridge_SetWindowPos },
    { 0x0106B318u, "GetClientRect",       bridge_GetClientRect },
    { 0x0106B32Cu, "GetWindowInfo",       bridge_GetWindowInfo },
    { 0x0106B2D8u, "SetWindowTextA",      bridge_SetWindowTextA },
    { 0x0106B310u, "GetWindowTextA",      bridge_GetWindowTextA },
    { 0x0106B30Cu, "GetClassNameA",       bridge_GetClassNameA },
    { 0x0106B330u, "ShowCursor",          bridge_ShowCursor },
    { 0x0106B328u, "GetCursorPos",        bridge_GetCursorPos },
    /* SteamAPI (honest offline/unavailable client behavior) */
    { 0x0106B44Cu, "SteamAPI_Init",               bridge_SteamAPI_Init },
    { 0x0106B450u, "SteamAPI_RunCallbacks",       bridge_SteamAPI_RunCallbacks },
    { 0x0106B454u, "SteamAPI_RegisterCallback",   bridge_SteamAPI_RegisterCallback },
    { 0x0106B458u, "SteamUserStats",              bridge_SteamUserStats },
    { 0x0106B45Cu, "SteamAPI_UnregisterCallback", bridge_SteamAPI_UnregisterCallback },
    /* DirectInput8 / XInput / X3DAudio */
    { 0x0106B01Cu, "DirectInput8Create",          bridge_DirectInput8Create },
    { 0x0106B3A4u, "Ordinal_4",                   bridge_XInputGetCapabilities },
    { 0x0106B3A8u, "Ordinal_2",                   bridge_XInputGetState },
    { 0x0106B3ACu, "Ordinal_3",                   bridge_XInputSetState },
    { 0x0106B398u, "X3DAudioCalculate",           bridge_X3DAudioCalculate },
    { 0x0106B39Cu, "X3DAudioInitialize",          bridge_X3DAudioInitialize },
    /* Auxiliary TimeZone / Locale / File / Input / GDI32 Bridges */
    { 0x0106B0BCu, "GetTimeZoneInformation",          bridge_GetTimeZoneInformation },
    { 0x0106B280u, "SystemTimeToTzSpecificLocalTime", bridge_SystemTimeToTzSpecificLocalTime },
    { 0x0106B1B8u, "GetDateFormatA",                  bridge_GetDateFormatA },
    { 0x0106B1BCu, "GetTimeFormatA",                  bridge_GetTimeFormatA },
    { 0x0106B124u, "GetFileInformationByHandle",      bridge_GetFileInformationByHandle },
    { 0x0106B244u, "CompareStringA",                  bridge_CompareStringA },
    { 0x0106B164u, "CompareStringW",                  bridge_CompareStringW },
    { 0x0106B234u, "SleepEx",                         bridge_SleepEx },
    { 0x0106B23Cu, "WriteFileEx",                     bridge_WriteFileEx },
    { 0x0106B248u, "ReadFileEx",                      bridge_ReadFileEx },
    { 0x0106B238u, "SetFileTime",                     bridge_SetFileTime },
    { 0x0106B240u, "SetEnvironmentVariableA",         bridge_SetEnvironmentVariableA },
    { 0x0106B260u, "OpenEventA",                      bridge_OpenEventA },
    { 0x0106B264u, "OpenMutexA",                      bridge_OpenMutexA },
    { 0x0106B0FCu, "SetStdHandle",                    bridge_SetStdHandle },
    { 0x0106B108u, "EnumSystemLocalesA",              bridge_EnumSystemLocalesA },
    { 0x0106B0DCu, "SuspendThread",                   bridge_SuspendThread },
    { 0x0106B120u, "PeekNamedPipe",                   bridge_PeekNamedPipe },
    { 0x0106B31Cu, "MapVirtualKeyA",                  bridge_MapVirtualKeyA },
    { 0x0106B2E8u, "GetKeyboardLayout",               bridge_GetKeyboardLayout },
    { 0x0106B320u, "ToUnicode",                       bridge_ToUnicode },
    { 0x0106B2BCu, "GetAsyncKeyState",                bridge_GetAsyncKeyState },
    { 0x0106B324u, "GetKeyState",                     bridge_GetKeyState },
    { 0x0106B2FCu, "SetWindowsHookExA",               bridge_SetWindowsHookExA },
    { 0x0106B300u, "CallNextHookEx",                  bridge_CallNextHookEx },
    { 0x0106B314u, "UnhookWindowsHookEx",             bridge_UnhookWindowsHookEx },
    { 0x0106B304u, "GetDlgItem",                      bridge_GetDlgItem },
    { 0x0106B308u, "EnumChildWindows",                bridge_EnumChildWindows },
    { 0x0106B030u, "CreateDCA",                       bridge_CreateDCA },
    { 0x0106B024u, "DeleteDC",                        bridge_DeleteDC },
    { 0x0106B028u, "ExtEscape",                       bridge_ExtEscape },
    /* Bink optional AOT + graceful auto-skip manager */
    { 0x0106B3B4u, "_BinkOpen@8",                 bridge_BinkOpen },
    { 0x0106B3B8u, "_BinkOpenDirectSound@4",      bridge_BinkOpenDirectSound },
    { 0x0106B3BCu, "_BinkNextFrame@4",            bridge_BinkNextFrame },
    { 0x0106B3C0u, "_BinkWait@4",                 bridge_BinkWait },
    { 0x0106B3C4u, "_BinkPause@8",                bridge_BinkPause },
    { 0x0106B3C8u, "_BinkSetSoundSystem@8",       bridge_BinkSetSoundSystem },
    { 0x0106B3CCu, "_BinkDoFrame@4",              bridge_BinkDoFrame },
    { 0x0106B3D0u, "_BinkCopyToBufferRect@44",    bridge_BinkCopyToBufferRect },
    { 0x0106B3D4u, "_BinkClose@4",                bridge_BinkClose },
    /* Direct3D 9 & D3DX9_42 Native/Math Bridges */
    { 0x0106B3DCu, "D3DPERF_SetOptions",                  bridge_D3DPERF_SetOptions },
    { 0x0106B3E4u, "D3DXGetImageInfoFromFileInMemory",    skyrecom_d3dx9_bridge_GetImageInfoFromFileInMemory_stdcall },
    { 0x0106B3E8u, "D3DXCreateTextureFromFileInMemory",   skyrecom_d3dx9_bridge_CreateTextureFromFileInMemory_stdcall },
    { 0x0106B3ECu, "D3DXCreateCubeTextureFromFileInMemory", skyrecom_d3dx9_bridge_CreateCubeTextureFromFileInMemory_stdcall },
    { 0x0106B3F0u, "D3DXCreateVolumeTextureFromFileInMemory", skyrecom_d3dx9_bridge_CreateVolumeTextureFromFileInMemory_stdcall },
    { 0x0106B3F4u, "D3DXCompileShader",                   skyrecom_d3dx9_bridge_CompileShader_stdcall },
    { 0x0106B3F8u, "D3DXGetImageInfoFromFileA",           skyrecom_d3dx9_bridge_GetImageInfoFromFileA_stdcall },
    { 0x0106B3FCu, "D3DXCreateTextureFromFileExA",        skyrecom_d3dx9_bridge_CreateTextureFromFileExA_stdcall },
    { 0x0106B400u, "D3DXVec3TransformCoord",              bridge_D3DXVec3TransformCoord },
    { 0x0106B404u, "D3DXVec3TransformNormal",             bridge_D3DXVec3TransformNormal },
    { 0x0106B408u, "D3DXVec3Normalize",                   bridge_D3DXVec3Normalize },
    { 0x0106B40Cu, "D3DXMatrixMultiplyTranspose",         bridge_D3DXMatrixMultiplyTranspose },
    { 0x0106B410u, "D3DXLoadSurfaceFromSurface",          skyrecom_d3dx9_bridge_LoadSurfaceFromSurface_stdcall },
    { 0x0106B414u, "D3DXMatrixInverse",                   bridge_D3DXMatrixInverse },
    { 0x0106B418u, "D3DXMatrixTranspose",                 bridge_D3DXMatrixTranspose },
    { 0x0106B41Cu, "D3DXPlaneNormalize",                  bridge_D3DXPlaneNormalize },
    { 0x0106B420u, "D3DXPlaneTransform",                  bridge_D3DXPlaneTransform },
    { 0x0106B424u, "D3DXMatrixMultiply",                  bridge_D3DXMatrixMultiply },
    { 0x0106B428u, "D3DXLoadSurfaceFromMemory",           skyrecom_d3dx9_bridge_LoadSurfaceFromMemory_stdcall },
    { 0x0106B064u, "CloseHandle",         bridge_CloseHandle },
    /* Process, Modules & Dynamic Lookup */
    { 0x0106B20Cu, "GetCurrentThreadId",  bridge_GetCurrentThreadId },
    { 0x0106B168u, "GetCurrentProcessId", bridge_GetCurrentProcessId },
    { 0x0106B0E8u, "GetCurrentThread",    bridge_GetCurrentThread },
    { 0x0106B1FCu, "GetCurrentProcess",   bridge_GetCurrentProcess },
    { 0x0106B1D0u, "GetStartupInfoA",     bridge_GetStartupInfoA },
    { 0x0106B214u, "GetCommandLineA",     bridge_GetCommandLineA },
    { 0x0106B1C4u, "GetModuleHandleW",    bridge_GetModuleHandleW },
    { 0x0106B218u, "GetModuleHandleA",    bridge_GetModuleHandleA },
    { 0x0106B25Cu, "GetModuleFileNameA",  bridge_GetModuleFileNameA },
    { 0x0106B0B0u, "GetProcAddress",      bridge_GetProcAddress },
    { 0x0106B0B4u, "LoadLibraryA",        bridge_LoadLibraryA },
    { 0x0106B0B8u, "FreeLibrary",         bridge_FreeLibrary },
    { 0x0106B080u, "GetCurrentDirectoryA",bridge_GetCurrentDirectoryA },
    { 0x0106B098u, "GetDriveTypeA",       bridge_GetDriveTypeA },
    { 0x0106B16Cu, "GetEnvironmentStringsW",  bridge_GetEnvironmentStringsW },
    { 0x0106B170u, "FreeEnvironmentStringsW", bridge_FreeEnvironmentStringsW },
    { 0x0106B174u, "GetEnvironmentStrings",   bridge_GetEnvironmentStrings },
    { 0x0106B178u, "FreeEnvironmentStringsA", bridge_FreeEnvironmentStringsA },
    { 0x0106B17Cu, "GetFileType",         bridge_GetFileType },
    { 0x0106B180u, "SetHandleCount",      bridge_SetHandleCount },
    { 0x0106B19Cu, "GetStdHandle",        bridge_GetStdHandle },
    /* Timing (Real host clock; no hardcoded constants in production) */
    { 0x0106B144u, "GetTickCount",             bridge_GetTickCount },
    { 0x0106B338u, "timeGetTime",              bridge_timeGetTime },
    { 0x0106B078u, "QueryPerformanceCounter",  bridge_QueryPerformanceCounter },
    { 0x0106B07Cu, "QueryPerformanceFrequency",bridge_QueryPerformanceFrequency },
    { 0x0106B1D8u, "GetSystemTimeAsFileTime",  bridge_GetSystemTimeAsFileTime },
    { 0x0106B090u, "GetLocalTime",             bridge_GetLocalTime },
    /* Strings, Locale & System Info */
    { 0x0106B1F0u, "WideCharToMultiByte", bridge_WideCharToMultiByte },
    { 0x0106B1ECu, "MultiByteToWideChar", bridge_MultiByteToWideChar },
    { 0x0106B190u, "GetOEMCP",            bridge_GetOEMCP },
    { 0x0106B194u, "GetACP",              bridge_GetACP },
    { 0x0106B18Cu, "IsValidCodePage",     bridge_IsValidCodePage },
    { 0x0106B1A0u, "GetCPInfo",           bridge_GetCPInfo },
    { 0x0106B118u, "GetLocaleInfoA",      bridge_GetLocaleInfoA },
    { 0x0106B100u, "GetLocaleInfoW",      bridge_GetLocaleInfoW },
    { 0x0106B208u, "GetStringTypeW",      bridge_GetStringTypeW },
    { 0x0106B114u, "GetStringTypeA",      bridge_GetStringTypeA },
    { 0x0106B1A4u, "LCMapStringW",        bridge_LCMapStringW },
    { 0x0106B1A8u, "LCMapStringA",        bridge_LCMapStringA },
    { 0x0106B1ACu, "GetVersionExA",       bridge_GetVersionExA },
    { 0x0106B1B0u, "IsProcessorFeaturePresent", bridge_IsProcessorFeaturePresent },
    { 0x0106B10Cu, "GetUserDefaultLCID",  bridge_GetUserDefaultLCID },
    { 0x0106B104u, "IsValidLocale",       bridge_IsValidLocale },
    { 0x0106B0A4u, "SetUnhandledExceptionFilter", bridge_SetUnhandledExceptionFilter },
    { 0x0106B1E4u, "UnhandledExceptionFilter",    bridge_UnhandledExceptionFilter },
    { 0x0106B0CCu, "GetSystemInfo",       bridge_GetSystemInfo },
    { 0x0106B274u, "GlobalMemoryStatusEx",bridge_GlobalMemoryStatusEx },
    { 0x0106B0ECu, "OutputDebugStringA",  bridge_OutputDebugStringA },
    /* Console & Safe Process Termination / Non-Masking Dialog */
    { 0x0106B0F0u, "WriteConsoleW",       bridge_WriteConsoleW },
    { 0x0106B0F4u, "GetConsoleOutputCP",  bridge_GetConsoleOutputCP },
    { 0x0106B0F8u, "WriteConsoleA",       bridge_WriteConsoleA },
    { 0x0106B138u, "GetConsoleMode",      bridge_GetConsoleMode },
    { 0x0106B13Cu, "GetConsoleCP",        bridge_GetConsoleCP },
    { 0x0106B09Cu, "ExitProcess",         bridge_ExitProcess },
    { 0x0106B1E8u, "TerminateProcess",    bridge_TerminateProcess },
    { 0x0106B21Cu, "RaiseException",      bridge_RaiseException },
    { 0x0106B2C0u, "MessageBoxA",         bridge_MessageBoxA },
};

/* Dynamic GetProcAddress service trampolines (outside 266 PE IAT slots, inside 0x0106B4C0..0x0106B4FF) */
static const win32_bridge_spec_t s_dynamic_proc_bridges[] = {
    { SKYRECOM_PROC_ENCODE_POINTER, "EncodePointer",           bridge_EncodePointer },
    { SKYRECOM_PROC_DECODE_POINTER, "DecodePointer",           bridge_DecodePointer },
    { 0x0106B4C8u,                  "VirtualProtect",          bridge_VirtualProtect },
    { 0x0106B4CCu,                  "HeapDestroy",             bridge_HeapDestroy },
    { 0x0106B4D0u,                  "TryEnterCriticalSection", bridge_TryEnterCriticalSection },
};

int skyrecom_win32_imports_init(void) {
    skyrecom_dispatcher_init();
    uint32_t pe_count  = (uint32_t)(sizeof(s_win32_bridges) / sizeof(s_win32_bridges[0]));
    uint32_t dyn_count = (uint32_t)(sizeof(s_dynamic_proc_bridges) / sizeof(s_dynamic_proc_bridges[0]));
    uint32_t ok = 0;
    for (uint32_t i = 0; i < pe_count; ++i) {
        if (skyrecom_dispatcher_register_import(s_win32_bridges[i].iat_va, s_win32_bridges[i].bridge) == 0) {
            ok++;
        }
    }
#if defined(SKYRECOM_SWIFTCALL_ABI) && defined(__aarch64__)
    /* Wave 16: Upgrade top 10 hot Win32 IAT slots to zero-spill direct-swiftcall (keeping raw C bridges for VM) */
    skyrecom_dispatcher_register_import_swift(0x0106B130u, swift_TlsGetValue,                bridge_TlsGetValue);
    skyrecom_dispatcher_register_import_swift(0x0106B110u, swift_TlsSetValue,                bridge_TlsSetValue);
    skyrecom_dispatcher_register_import_swift(0x0106B20Cu, swift_GetCurrentThreadId,         bridge_GetCurrentThreadId);
    skyrecom_dispatcher_register_import_swift(0x0106B150u, swift_InterlockedIncrement,       bridge_InterlockedIncrement);
    skyrecom_dispatcher_register_import_swift(0x0106B154u, swift_InterlockedDecrement,       bridge_InterlockedDecrement);
    skyrecom_dispatcher_register_import_swift(0x0106B0A8u, swift_InterlockedExchange,        bridge_InterlockedExchange);
    skyrecom_dispatcher_register_import_swift(0x0106B14Cu, swift_InterlockedCompareExchange, bridge_InterlockedCompareExchange);
    skyrecom_dispatcher_register_import_swift(0x0106B0ACu, swift_InterlockedExchangeAdd,     bridge_InterlockedExchangeAdd);
    skyrecom_dispatcher_register_import_swift(0x0106B070u, swift_EnterCriticalSection,       bridge_EnterCriticalSection);
    skyrecom_dispatcher_register_import_swift(0x0106B074u, swift_LeaveCriticalSection,       bridge_LeaveCriticalSection);
#endif
    for (uint32_t i = 0; i < dyn_count; ++i) {
        skyrecom_dispatcher_register_import(s_dynamic_proc_bridges[i].iat_va, s_dynamic_proc_bridges[i].bridge);
    }
    s_registered_bridge_count = ok;
    fprintf(stderr, "[SKYRECOM:IAT] Registered %u PE IAT bridges + %u dynamic GetProcAddress services (derived from live tables).\n",
            ok, dyn_count);
    return 0;
}

void skyrecom_win32_get_registry_stats(skyrecom_win32_registry_stats_t* out_stats) {
    if (!out_stats) return;
    out_stats->registered_bridges = s_registered_bridge_count;
    out_stats->iat_slots_bound    = s_bound_iat_slot_count;
}

/* Official 266 PE IAT Slot VAs extracted from TESV.exe */
static const uint32_t s_all_266_iat_slots[] = {
    0x0106B038u, 0x0106B03Cu, 0x0106B040u, 0x0106B044u, 0x0106B048u, 0x0106B04Cu, 0x0106B050u, 0x0106B054u,
    0x0106B058u, 0x0106B05Cu, 0x0106B060u, 0x0106B064u, 0x0106B068u, 0x0106B06Cu, 0x0106B070u, 0x0106B074u,
    0x0106B078u, 0x0106B07Cu, 0x0106B080u, 0x0106B084u, 0x0106B088u, 0x0106B08Cu, 0x0106B090u, 0x0106B094u,
    0x0106B098u, 0x0106B09Cu, 0x0106B0A0u, 0x0106B0A4u, 0x0106B0A8u, 0x0106B0ACu, 0x0106B0B0u, 0x0106B0B4u,
    0x0106B0B8u, 0x0106B0BCu, 0x0106B0C0u, 0x0106B0C4u, 0x0106B0C8u, 0x0106B0CCu, 0x0106B0D0u, 0x0106B0D4u,
    0x0106B0D8u, 0x0106B0DCu, 0x0106B0E0u, 0x0106B0E4u, 0x0106B0E8u, 0x0106B0ECu, 0x0106B0F0u, 0x0106B0F4u,
    0x0106B0F8u, 0x0106B0FCu, 0x0106B100u, 0x0106B104u, 0x0106B108u, 0x0106B10Cu, 0x0106B110u, 0x0106B114u,
    0x0106B118u, 0x0106B11Cu, 0x0106B120u, 0x0106B124u, 0x0106B128u, 0x0106B12Cu, 0x0106B130u, 0x0106B134u,
    0x0106B138u, 0x0106B13Cu, 0x0106B140u, 0x0106B144u, 0x0106B148u, 0x0106B14Cu, 0x0106B150u, 0x0106B154u,
    0x0106B158u, 0x0106B15Cu, 0x0106B160u, 0x0106B164u, 0x0106B168u, 0x0106B16Cu, 0x0106B170u, 0x0106B174u,
    0x0106B178u, 0x0106B17Cu, 0x0106B180u, 0x0106B184u, 0x0106B188u, 0x0106B18Cu, 0x0106B190u, 0x0106B194u,
    0x0106B198u, 0x0106B19Cu, 0x0106B1A0u, 0x0106B1A4u, 0x0106B1A8u, 0x0106B1ACu, 0x0106B1B0u, 0x0106B1B4u,
    0x0106B1B8u, 0x0106B1BCu, 0x0106B1C0u, 0x0106B1C4u, 0x0106B1C8u, 0x0106B1CCu, 0x0106B1D0u, 0x0106B1D4u,
    0x0106B1D8u, 0x0106B1DCu, 0x0106B1E0u, 0x0106B1E4u, 0x0106B1E8u, 0x0106B1ECu, 0x0106B1F0u, 0x0106B1F4u,
    0x0106B1F8u, 0x0106B1FCu, 0x0106B200u, 0x0106B204u, 0x0106B208u, 0x0106B20Cu, 0x0106B210u, 0x0106B214u,
    0x0106B218u, 0x0106B21Cu, 0x0106B220u, 0x0106B224u, 0x0106B228u, 0x0106B22Cu, 0x0106B230u, 0x0106B234u,
    0x0106B238u, 0x0106B23Cu, 0x0106B240u, 0x0106B244u, 0x0106B248u, 0x0106B24Cu, 0x0106B250u, 0x0106B254u,
    0x0106B258u, 0x0106B25Cu, 0x0106B260u, 0x0106B264u, 0x0106B268u, 0x0106B26Cu, 0x0106B270u, 0x0106B274u,
    0x0106B278u, 0x0106B27Cu, 0x0106B280u, 0x0106B284u, 0x0106B288u, 0x0106B28Cu, 0x0106B290u, 0x0106B294u,
    0x0106B298u, 0x0106B2ACu, 0x0106B2B0u, 0x0106B2B4u, 0x0106B2B8u, 0x0106B2BCu, 0x0106B2C0u, 0x0106B2C4u,
    0x0106B2C8u, 0x0106B2CCu, 0x0106B2D0u, 0x0106B2D4u, 0x0106B2D8u, 0x0106B2DCu, 0x0106B2E0u, 0x0106B2E4u,
    0x0106B2E8u, 0x0106B2ECu, 0x0106B2F0u, 0x0106B2F4u, 0x0106B2F8u, 0x0106B2FCu, 0x0106B300u, 0x0106B304u,
    0x0106B308u, 0x0106B30Cu, 0x0106B310u, 0x0106B314u, 0x0106B318u, 0x0106B31Cu, 0x0106B320u, 0x0106B324u,
    0x0106B328u, 0x0106B32Cu, 0x0106B330u, 0x0106B024u, 0x0106B028u, 0x0106B02Cu, 0x0106B030u, 0x0106B000u,
    0x0106B004u, 0x0106B008u, 0x0106B00Cu, 0x0106B010u, 0x0106B014u, 0x0106B2A0u, 0x0106B2A4u, 0x0106B430u,
    0x0106B434u, 0x0106B438u, 0x0106B43Cu, 0x0106B440u, 0x0106B444u, 0x0106B44Cu, 0x0106B450u, 0x0106B454u,
    0x0106B458u, 0x0106B45Cu, 0x0106B398u, 0x0106B39Cu, 0x0106B3E4u, 0x0106B3E8u, 0x0106B3ECu, 0x0106B3F0u,
    0x0106B3F4u, 0x0106B3F8u, 0x0106B3FCu, 0x0106B400u, 0x0106B404u, 0x0106B408u, 0x0106B40Cu, 0x0106B410u,
    0x0106B414u, 0x0106B418u, 0x0106B41Cu, 0x0106B420u, 0x0106B424u, 0x0106B428u, 0x0106B340u, 0x0106B344u,
    0x0106B348u, 0x0106B34Cu, 0x0106B350u, 0x0106B354u, 0x0106B358u, 0x0106B35Cu, 0x0106B360u, 0x0106B364u,
    0x0106B368u, 0x0106B36Cu, 0x0106B370u, 0x0106B374u, 0x0106B378u, 0x0106B37Cu, 0x0106B380u, 0x0106B384u,
    0x0106B388u, 0x0106B38Cu, 0x0106B390u, 0x0106B01Cu, 0x0106B338u, 0x0106B3B4u, 0x0106B3B8u, 0x0106B3BCu,
    0x0106B3C0u, 0x0106B3C4u, 0x0106B3C8u, 0x0106B3CCu, 0x0106B3D0u, 0x0106B3D4u, 0x0106B3DCu, 0x0106B3A4u,
    0x0106B3A8u, 0x0106B3ACu
};

void skyrecom_bind_iat(void) {
    if (g_mem_base == 0) return;
    DWORD old_prot = PAGE_READONLY;
    (void)skyrecom_virtual_protect(0x0106B000u, 0x1000u, PAGE_READWRITE, &old_prot);
    uint32_t n = (uint32_t)(sizeof(s_all_266_iat_slots) / sizeof(s_all_266_iat_slots[0]));
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t slot_va = s_all_266_iat_slots[i];
        uint32_t* p = (uint32_t*)guest_to_host(slot_va);
        if (p) *p = slot_va;
    }
    (void)skyrecom_virtual_protect(0x0106B000u, 0x1000u, old_prot, &old_prot);
    s_bound_iat_slot_count = n;
    fprintf(stderr, "[SKYRECOM:IAT] Bound %u PE IAT slots in guest memory.\n", n);
}

/* Auxiliary name->bridge lookup table for runtime-loaded guest DLLs (e.g. binkw32.dll) */
typedef struct {
    const char*   name;
    recomp_func_t bridge;
} aux_dll_bridge_t;

static const aux_dll_bridge_t s_aux_dll_bridges[] = {
    { "DisableThreadLibraryCalls", bridge_DisableThreadLibraryCalls },
    { "SetErrorMode",              bridge_SetErrorMode },
    { "LocalAlloc",                bridge_LocalAlloc },
    { "GetThreadPriority",         bridge_GetThreadPriority },
    { "GetEnvironmentVariableA",   bridge_GetEnvironmentVariableA },
    { "GetSystemDirectoryA",       bridge_GetSystemDirectoryA },
    { "GetWindowsDirectoryA",      bridge_GetWindowsDirectoryA },
    { "timeBeginPeriod",           bridge_timeBeginPeriod },
    { "timeEndPeriod",             bridge_timeEndPeriod },
    { "waveOutOpen",               bridge_waveOutOpen },
    { "waveOutPrepareHeader",      bridge_waveOutPrepareHeader },
    { "waveOutWrite",              bridge_waveOutWrite },
    { "waveOutUnprepareHeader",    bridge_waveOutUnprepareHeader },
    { "waveOutPause",              bridge_waveOutPause },
    { "waveOutRestart",            bridge_waveOutRestart },
    { "waveOutReset",              bridge_waveOutReset },
    { "waveOutClose",              bridge_waveOutClose },
    { "waveOutSetVolume",          bridge_waveOutSetVolume },
    { "GetTopWindow",              bridge_GetTopWindow },
    { "GetWindow",                 bridge_GetWindow },
    { "GetWindowThreadProcessId",  bridge_GetWindowThreadProcessId },
    { "GetWindowRect",             bridge_GetWindowRect },
    { "IsIconic",                  bridge_IsIconic },
    { "IsWindowVisible",           bridge_IsWindowVisible },
    { "ScreenToClient",            bridge_ScreenToClient },
    { "ClientToScreen",            bridge_ClientToScreen },
    { "GetDC",                     bridge_GetDC },
    { "ReleaseDC",                 bridge_ReleaseDC },
    { "SetCursor",                 bridge_SetCursor },
    { "UnregisterClassA",          bridge_UnregisterClassA },
    { "DestroyWindow",             bridge_DestroyWindow },
    { "BeginPaint",                bridge_BeginPaint },
    { "EndPaint",                  bridge_EndPaint },
    { "ChangeDisplaySettingsA",    bridge_ChangeDisplaySettingsA },
    { "CreateCompatibleDC",        bridge_CreateCompatibleDC },
    { "CreateCompatibleBitmap",    bridge_CreateCompatibleBitmap },
    { "CreateDIBSection",          bridge_CreateDIBSection },
    { "SelectObject",              bridge_SelectObject },
    { "DeleteObject",              bridge_DeleteObject },
    { "GetDeviceCaps",             bridge_GetDeviceCaps },
    { "StretchBlt",                bridge_StretchBlt },
    { "GetDIBits",                 bridge_GetDIBits },
    { "SetStretchBltMode",         bridge_SetStretchBltMode },
    { "GetPixel",                  bridge_GetPixel },
    { "SetPixel",                  bridge_SetPixel },
};

static recomp_func_t find_bridge_by_name(const char* name) {
    if (!name || !*name) return NULL;
    uint32_t pe_count = (uint32_t)(sizeof(s_win32_bridges) / sizeof(s_win32_bridges[0]));
    for (uint32_t i = 0; i < pe_count; ++i) {
        if (strcmp(s_win32_bridges[i].api_name, name) == 0) return s_win32_bridges[i].bridge;
    }
    uint32_t dyn_count = (uint32_t)(sizeof(s_dynamic_proc_bridges) / sizeof(s_dynamic_proc_bridges[0]));
    for (uint32_t i = 0; i < dyn_count; ++i) {
        if (strcmp(s_dynamic_proc_bridges[i].api_name, name) == 0) return s_dynamic_proc_bridges[i].bridge;
    }
    uint32_t aux_count = (uint32_t)(sizeof(s_aux_dll_bridges) / sizeof(s_aux_dll_bridges[0]));
    for (uint32_t i = 0; i < aux_count; ++i) {
        if (strcmp(s_aux_dll_bridges[i].name, name) == 0) return s_aux_dll_bridges[i].bridge;
    }
    return NULL;
}

recomp_func_t skyrecom_win32_find_core_bridge(const char* name) {
    return find_bridge_by_name(name);
}

int skyrecom_bind_dll_iat(uint32_t module_base_va) {
    if (g_mem_base == 0 || module_base_va == 0u) return -1;
    const uint8_t* base = (const uint8_t*)guest_to_host_checked(module_base_va, 0x1000u, 0);
    if (!base || base[0] != 'M' || base[1] != 'Z') return -1;
    uint32_t e_lfanew = *(const uint32_t*)(base + 0x3Cu);
    if (e_lfanew + 0x90u > 0x1000u || memcmp(base + e_lfanew, "PE\0\0", 4) != 0) return -1;

    /* DataDirectory[1] = IMAGE_DIRECTORY_ENTRY_IMPORT at OptionalHeader + 0x68 (= e_lfanew + 24 + 104) */
    uint32_t imp_rva  = *(const uint32_t*)(base + e_lfanew + 24u + 104u);
    uint32_t imp_size = *(const uint32_t*)(base + e_lfanew + 24u + 108u);
    if (imp_rva == 0u || imp_size == 0u) return 0;

    int bound = 0, missing = 0;
    for (uint32_t desc_rva = imp_rva; ; desc_rva += 20u) {
        const uint32_t* desc = (const uint32_t*)guest_to_host_checked(module_base_va + desc_rva, 20u, 0);
        if (!desc) break;
        uint32_t orig_first = desc[0];
        uint32_t name_rva   = desc[3];
        uint32_t first_thk  = desc[4];
        if (orig_first == 0u && name_rva == 0u && first_thk == 0u) break;

        uint32_t lookup_rva = orig_first ? orig_first : first_thk;
        for (uint32_t idx = 0u; ; ++idx) {
            const uint32_t* lkp = (const uint32_t*)guest_to_host_checked(module_base_va + lookup_rva + idx * 4u, 4u, 0);
            if (!lkp || *lkp == 0u) break;
            uint32_t thunk_val = *lkp;
            if (thunk_val & 0x80000000u) continue; /* Ordinal import */
            const char* fn_name = (const char*)guest_to_host_checked(module_base_va + thunk_val + 2u, 1u, 0);
            uint32_t iat_slot_va = module_base_va + first_thk + idx * 4u;
            uint32_t* slot_ptr = (uint32_t*)guest_to_host_checked(iat_slot_va, 4u, 1);
            recomp_func_t br = find_bridge_by_name(fn_name);
            if (slot_ptr) *slot_ptr = iat_slot_va;
            if (br) {
                skyrecom_dispatcher_register_import(iat_slot_va, br);
                bound++;
            } else {
                missing++;
                fprintf(stderr, "[SKYRECOM:IAT] DLL 0x%08X unbridged import '%s' at 0x%08X\n",
                        module_base_va, fn_name ? fn_name : "?", iat_slot_va);
            }
        }
    }
    fprintf(stderr, "[SKYRECOM:IAT] Bound %d DLL IAT imports for module 0x%08X (unbridged=%d)\n",
            bound, module_base_va, missing);
    return bound;
}
