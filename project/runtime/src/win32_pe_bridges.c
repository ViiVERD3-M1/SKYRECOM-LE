#include "skyrecom/win32_pe_bridges.h"
#include "skyrecom/win32_imports.h"
#include "skyrecom/pe_dll_loader.h"
#include "skyrecom/memory.h"
#include "skyrecom/tls.h"
#include "skyrecom/sync.h"
#include "skyrecom/vfs.h"
#include "skyrecom/cpu_context.h"
#include "skyrecom/dispatcher.h"
#include "skyrecom/text_patch_tracker.h"
#include "skyrecom/x86_vm.h"
#include "skyrecom/graphics_interface.h"
#include "skyrecom/window.h"
#include "skyrecom/input.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#include <sched.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#endif

#ifndef HEAP_ZERO_MEMORY
#define HEAP_ZERO_MEMORY 0x00000008u
#endif
#ifndef MEM_FREE
#define MEM_FREE         0x00010000u
#endif

/* ============================================================================
 * Calling Convention Helpers (Guest x86-32 __stdcall and __cdecl)
 * ============================================================================ */
static inline uint32_t pe_arg32(uint32_t idx) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uint32_t esp = SKYRECOM_REG_ESP(ctx);
    const uint32_t* sp = (const uint32_t*)guest_to_host_checked(esp + 4u + idx * 4u, 4u, 0);
    return sp ? *sp : 0u;
}

static inline uint64_t pe_arg64(uint32_t idx) {
    uint64_t lo = (uint64_t)pe_arg32(idx);
    uint64_t hi = (uint64_t)pe_arg32(idx + 1u);
    return lo | (hi << 32);
}

static inline double pe_arg_f64(uint32_t idx) {
    uint64_t bits = pe_arg64(idx);
    double v;
    memcpy(&v, &bits, 8);
    return v;
}

static inline void pe_stdcall_ret(uint32_t ret_eax, uint32_t arg_bytes) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    SKYRECOM_REG_EAX(ctx) = ret_eax;
    SKYRECOM_REG_ESP(ctx) += 4u + arg_bytes;
}

static inline void pe_stdcall_ret64(uint64_t ret_val, uint32_t arg_bytes) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    SKYRECOM_REG_EAX(ctx) = (uint32_t)(ret_val & 0xFFFFFFFFu);
    SKYRECOM_REG_EDX(ctx) = (uint32_t)(ret_val >> 32);
    SKYRECOM_REG_ESP(ctx) += 4u + arg_bytes;
}

static inline void pe_cdecl_ret(uint32_t ret_eax) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    SKYRECOM_REG_EAX(ctx) = ret_eax;
    SKYRECOM_REG_ESP(ctx) += 4u;
}

static inline void pe_cdecl_ret_f64(double val) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    ctx->fp_top = (ctx->fp_top - 1) & 7;
    ctx->st[ctx->fp_top] = val;
    SKYRECOM_REG_ESP(ctx) += 4u;
}

/* ============================================================================
 * UTF-16LE <-> UTF-8/ASCII Helpers
 * ============================================================================ */
static size_t w16_to_ascii(const uint16_t* ws, char* out, size_t max_len) {
    if (!out || max_len == 0u) return 0u;
    if (!ws) { out[0] = '\0'; return 0u; }
    size_t i = 0u;
    while (ws[i] != 0u && i + 1u < max_len) {
        out[i] = (ws[i] < 0x80u) ? (char)ws[i] : '?';
        i++;
    }
    out[i] = '\0';
    return i;
}

static size_t ascii_to_w16(const char* s, uint16_t* out, size_t max_wchars) {
    if (!out || max_wchars == 0u) return 0u;
    if (!s) { out[0] = 0u; return 0u; }
    size_t i = 0u;
    while (s[i] != '\0' && i + 1u < max_wchars) {
        out[i] = (uint16_t)(unsigned char)s[i];
        i++;
    }
    out[i] = 0u;
    return i;
}

static int ci_cmp(const char* a, const char* b) {
    if (!a || !b) return (a == b) ? 0 : (a ? 1 : -1);
    while (*a && *b) {
        int ca = tolower((unsigned char)*a++);
        int cb = tolower((unsigned char)*b++);
        if (ca != cb) return ca - cb;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static int ci_starts_with(const char* s, const char* prefix) {
    if (!s || !prefix) return 0;
    while (*prefix) {
        if (tolower((unsigned char)*s++) != tolower((unsigned char)*prefix++)) return 0;
    }
    return 1;
}

static const char* strip_dir_name(const char* p) {
    if (!p) return "";
    const char* last = p;
    for (const char* q = p; *q; ++q) {
        if (*q == '\\' || *q == '/') last = q + 1;
    }
    return last;
}

/* ============================================================================
 * Synchronization
 * ============================================================================ */
#if defined(_WIN32)
static INIT_ONCE s_br_lock_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION s_br_cs;
static BOOL CALLBACK init_br_cs(PINIT_ONCE o, PVOID p, PVOID* c) {
    (void)o; (void)p; (void)c;
    InitializeCriticalSection(&s_br_cs);
    return TRUE;
}
static inline void br_lock(void) {
    InitOnceExecuteOnce(&s_br_lock_once, init_br_cs, NULL, NULL);
    EnterCriticalSection(&s_br_cs);
}
static inline void br_unlock(void) { LeaveCriticalSection(&s_br_cs); }
#else
static pthread_mutex_t s_br_mutex = PTHREAD_MUTEX_INITIALIZER;
static inline void br_lock(void)   { pthread_mutex_lock(&s_br_mutex); }
static inline void br_unlock(void) { pthread_mutex_unlock(&s_br_mutex); }
#endif

/* ============================================================================
 * Extended Emulated System / CRT Module Table (0x76000000 .. 0x76FF0000)
 * ============================================================================ */
typedef struct {
    const char* name;
    uint32_t    hmod;
} emulated_mod_t;

static const emulated_mod_t s_emulated_mods[] = {
    { "kernel32.dll",      SKYRECOM_HMOD_KERNEL32 },
    { "kernelbase.dll",    SKYRECOM_HMOD_KERNEL32 },
    { "user32.dll",        SKYRECOM_HMOD_USER32 },
    { "winmm.dll",         SKYRECOM_HMOD_WINMM },
    { "advapi32.dll",      SKYRECOM_HMOD_ADVAPI32 },
    { "ntdll.dll",         SKYRECOM_HMOD_NTDLL },
    { "d3d9.dll",          SKYRECOM_HMOD_D3D9 },
    { "d3dx9_42.dll",      SKYRECOM_HMOD_D3DX9_42 },
    { "gdi32.dll",         0x76700000u },
    { "shell32.dll",       0x76710000u },
    { "ole32.dll",         0x76720000u },
    { "oleaut32.dll",      0x76730000u },
    { "shlwapi.dll",       0x76740000u },
    { "version.dll",       0x76750000u },
    { "ws2_32.dll",        0x76760000u },
    { "wsock32.dll",       0x76760000u },
    { "psapi.dll",         0x76770000u },
    { "dbghelp.dll",       0x76780000u },
    { "comdlg32.dll",      0x76790000u },
    { "comctl32.dll",      0x767A0000u },
    { "crypt32.dll",       0x767B0000u },
    { "bcrypt.dll",        0x767C0000u },
    { "rpcrt4.dll",        0x767D0000u },
    { "iphlpapi.dll",      0x767E0000u },
    { "imm32.dll",         0x767F0000u },
    { "dinput8.dll",       0x76800000u },
    { "xinput1_3.dll",     0x76810000u },
    { "xinput1_4.dll",     0x76810000u },
    { "xinput9_1_0.dll",   0x76810000u },
    { "x3daudio1_7.dll",   0x76820000u },
    { "d3dx9_43.dll",      0x76830000u },
    { "dsound.dll",        0x76840000u },
    { "uxtheme.dll",       0x76850000u },
    { "dwmapi.dll",        0x76860000u },
    { "secur32.dll",       0x76870000u },
    { "msimg32.dll",       0x76880000u },
    { "msvcrt.dll",        0x76900000u },
    { "msvcr70.dll",       0x76910000u },
    { "msvcr71.dll",       0x76910000u },
    { "msvcr80.dll",       0x76920000u },
    { "msvcr90.dll",       0x76930000u },
    { "msvcr100.dll",      0x76940000u },
    { "msvcr110.dll",      0x76950000u },
    { "msvcr120.dll",      0x76960000u },
    { "vcruntime140.dll",  0x76970000u },
    { "vcruntime140_1.dll",0x76970000u },
    { "ucrtbase.dll",      0x76980000u },
};

uint32_t skyrecom_win32_lookup_emulated_hmod(const char* dll_name) {
    if (!dll_name || !*dll_name) return 0u;
    const char* base = strip_dir_name(dll_name);
    if (ci_starts_with(base, "api-ms-win-crt-"))  return 0x76980000u;
    if (ci_starts_with(base, "api-ms-win-core-")) return SKYRECOM_HMOD_KERNEL32;

    char with_dll[128];
    int has_dot = (strchr(base, '.') != NULL);
    snprintf(with_dll, sizeof(with_dll), "%s%s", base, has_dot ? "" : ".dll");
    for (size_t i = 0; i < sizeof(s_emulated_mods) / sizeof(s_emulated_mods[0]); ++i) {
        if (ci_cmp(with_dll, s_emulated_mods[i].name) == 0) {
            return s_emulated_mods[i].hmod;
        }
    }
    return 0u;
}

int skyrecom_win32_is_emulated_dll(const char* dll_name) {
    return skyrecom_win32_lookup_emulated_hmod(dll_name) != 0u;
}

int skyrecom_win32_is_emulated_hmod(uint32_t hmod) {
    if (hmod == SKYRECOM_HMOD_TESV) return 1;
    for (size_t i = 0; i < sizeof(s_emulated_mods) / sizeof(s_emulated_mods[0]); ++i) {
        if (s_emulated_mods[i].hmod == hmod) return 1;
    }
    return 0;
}

const char* skyrecom_win32_emulated_hmod_name(uint32_t hmod) {
    if (hmod == SKYRECOM_HMOD_TESV) return "TESV.exe";
    for (size_t i = 0; i < sizeof(s_emulated_mods) / sizeof(s_emulated_mods[0]); ++i) {
        if (s_emulated_mods[i].hmod == hmod) return s_emulated_mods[i].name;
    }
    return NULL;
}

/* ============================================================================
 * Clipboard & GlobalAlloc Support (Used by SKSE Scaleform Get/SetClipboardData)
 * ============================================================================ */
static skyrecom_clipboard_get_cb_t s_clip_get_cb = NULL;
static skyrecom_clipboard_set_cb_t s_clip_set_cb = NULL;
static char     s_clip_mem[16384] = {0};
static int      s_clip_open = 0;
static uint32_t s_clip_guest_va = 0u;

void skyrecom_win32_set_clipboard_callbacks(skyrecom_clipboard_get_cb_t getter,
                                            skyrecom_clipboard_set_cb_t setter) {
    br_lock();
    s_clip_get_cb = getter;
    s_clip_set_cb = setter;
    br_unlock();
}

static void bridge_GlobalAlloc(void) {
    uint32_t flags = pe_arg32(0);
    uint32_t bytes = pe_arg32(1);
    if (bytes == 0u) bytes = 1u;
    uint32_t hflags = (flags & 0x0040u) ? HEAP_ZERO_MEMORY : 0u; /* GMEM_ZEROINIT */
    uint32_t ptr = skyrecom_heap_alloc(SKYRECOM_PROCESS_HEAP_HANDLE, hflags, bytes);
    pe_stdcall_ret(ptr, 8u);
}

static void bridge_GlobalReAlloc(void) {
    uint32_t hmem  = pe_arg32(0);
    uint32_t bytes = pe_arg32(1);
    uint32_t flags = pe_arg32(2);
    uint32_t hflags = (flags & 0x0040u) ? HEAP_ZERO_MEMORY : 0u;
    uint32_t ptr = skyrecom_heap_realloc(SKYRECOM_PROCESS_HEAP_HANDLE, hflags, hmem, bytes ? bytes : 1u);
    pe_stdcall_ret(ptr, 12u);
}

static void bridge_GlobalFree(void) {
    uint32_t hmem = pe_arg32(0);
    if (hmem != 0u && hmem != s_clip_guest_va) {
        skyrecom_heap_free(SKYRECOM_PROCESS_HEAP_HANDLE, 0u, hmem);
    }
    pe_stdcall_ret(0u, 4u); /* GlobalFree returns NULL on success */
}

static void bridge_GlobalLock(void) {
    pe_stdcall_ret(pe_arg32(0), 4u);
}

static void bridge_GlobalUnlock(void) {
    pe_stdcall_ret(1u, 4u);
}

static void bridge_GlobalSize(void) {
    uint32_t hmem = pe_arg32(0);
    uint32_t sz = hmem ? skyrecom_heap_size(SKYRECOM_PROCESS_HEAP_HANDLE, 0u, hmem) : 0u;
    pe_stdcall_ret((sz == (uint32_t)-1) ? 0u : sz, 4u);
}

static void bridge_OpenClipboard(void) {
    (void)pe_arg32(0);
    br_lock();
    s_clip_open = 1;
    br_unlock();
    pe_stdcall_ret(1u, 4u);
}

static void bridge_CloseClipboard(void) {
    br_lock();
    s_clip_open = 0;
    br_unlock();
    pe_stdcall_ret(1u, 0u);
}

static void bridge_EmptyClipboard(void) {
    br_lock();
    s_clip_mem[0] = '\0';
    if (s_clip_set_cb) s_clip_set_cb("");
    br_unlock();
    pe_stdcall_ret(1u, 0u);
}

static void bridge_IsClipboardFormatAvailable(void) {
    uint32_t fmt = pe_arg32(0);
    /* CF_TEXT=1, CF_UNICODETEXT=13 */
    pe_stdcall_ret((fmt == 1u || fmt == 13u) ? 1u : 0u, 4u);
}

static void bridge_GetClipboardData(void) {
    uint32_t fmt = pe_arg32(0);
    if (fmt != 1u && fmt != 13u) {
        pe_stdcall_ret(0u, 4u);
        return;
    }
    br_lock();
    if (s_clip_get_cb) {
        char tmp[sizeof(s_clip_mem)];
        if (s_clip_get_cb(tmp, sizeof(tmp)) == 0) {
            snprintf(s_clip_mem, sizeof(s_clip_mem), "%s", tmp);
        }
    }
    size_t len = strlen(s_clip_mem);
    if (s_clip_guest_va != 0u) {
        skyrecom_heap_free(SKYRECOM_PROCESS_HEAP_HANDLE, 0u, s_clip_guest_va);
        s_clip_guest_va = 0u;
    }
    uint32_t need = (fmt == 13u) ? (uint32_t)((len + 1u) * 2u) : (uint32_t)(len + 1u);
    s_clip_guest_va = skyrecom_heap_alloc(SKYRECOM_PROCESS_HEAP_HANDLE, HEAP_ZERO_MEMORY, need);
    if (s_clip_guest_va != 0u) {
        void* p = guest_to_host_checked(s_clip_guest_va, need, 1);
        if (p) {
            if (fmt == 13u) ascii_to_w16(s_clip_mem, (uint16_t*)p, len + 1u);
            else memcpy(p, s_clip_mem, len + 1u);
        }
    }
    uint32_t ret = s_clip_guest_va;
    br_unlock();
    pe_stdcall_ret(ret, 4u);
}

static void bridge_SetClipboardData(void) {
    uint32_t fmt  = pe_arg32(0);
    uint32_t hmem = pe_arg32(1);
    if (hmem == 0u || (fmt != 1u && fmt != 13u)) {
        pe_stdcall_ret(0u, 8u);
        return;
    }
    br_lock();
    if (fmt == 13u) {
        const uint16_t* ws = (const uint16_t*)guest_to_host_checked(hmem, 2u, 0);
        if (ws) w16_to_ascii(ws, s_clip_mem, sizeof(s_clip_mem));
    } else {
        const char* s = (const char*)guest_to_host_checked(hmem, 1u, 0);
        if (s) snprintf(s_clip_mem, sizeof(s_clip_mem), "%s", s);
    }
    if (s_clip_set_cb) s_clip_set_cb(s_clip_mem);
    br_unlock();
    pe_stdcall_ret(hmem, 8u);
}

/* ============================================================================
 * Shell / INI / Time / Memory / System / Synchronization Win32 Bridges
 * ============================================================================ */
static void bridge_SHGetFolderPathA(void) {
    /* HRESULT SHGetFolderPathA(HWND, int csidl, HANDLE, DWORD flags, LPSTR pszPath) */
    uint32_t csidl  = pe_arg32(1) & 0x00FFu;
    uint32_t out_va = pe_arg32(4);
    char* out = out_va ? (char*)guest_to_host_checked(out_va, 260u, 1) : NULL;
    if (!out) { pe_stdcall_ret(0x80070057u, 20u); return; }
    const char* path = "C:\\SKYRECOM\\Documents";
    if (csidl == 0x001Cu || csidl == 0x001Au) path = "C:\\SKYRECOM\\AppData\\Local";
    snprintf(out, 260u, "%s", path);
    pe_stdcall_ret(0u, 20u); /* S_OK */
}

static void bridge_SHGetFolderPathW(void) {
    uint32_t csidl  = pe_arg32(1) & 0x00FFu;
    uint32_t out_va = pe_arg32(4);
    uint16_t* out = out_va ? (uint16_t*)guest_to_host_checked(out_va, 520u, 1) : NULL;
    if (!out) { pe_stdcall_ret(0x80070057u, 20u); return; }
    const char* path = "C:\\SKYRECOM\\Documents";
    if (csidl == 0x001Cu || csidl == 0x001Au) path = "C:\\SKYRECOM\\AppData\\Local";
    ascii_to_w16(path, out, 260u);
    pe_stdcall_ret(0u, 20u);
}

static void bridge_GetPrivateProfileIntA(void) {
    const char* app  = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    const char* key  = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    int32_t     def  = (int32_t)pe_arg32(2);
    const char* file = (const char*)guest_to_host_checked(pe_arg32(3), 1u, 0);
    UINT res = skyrecom_get_private_profile_int_a(app, key, def, file);
    pe_stdcall_ret(res, 16u);
}

static void bridge_GetPrivateProfileStringA(void) {
    const char* app  = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    const char* key  = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    const char* def  = (const char*)guest_to_host_checked(pe_arg32(2), 1u, 0);
    uint32_t    outv = pe_arg32(3);
    uint32_t    nsz  = pe_arg32(4);
    const char* file = (const char*)guest_to_host_checked(pe_arg32(5), 1u, 0);
    char* out = (outv && nsz) ? (char*)guest_to_host_checked(outv, nsz, 1) : NULL;
    DWORD res = out ? skyrecom_get_private_profile_string_a(app, key, def, out, nsz, file) : 0u;
    pe_stdcall_ret(res, 24u);
}

static void bridge_WritePrivateProfileStringA(void) {
    const char* app  = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    const char* key  = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    const char* val  = (const char*)guest_to_host_checked(pe_arg32(2), 1u, 0);
    const char* file = (const char*)guest_to_host_checked(pe_arg32(3), 1u, 0);
    BOOL ok = skyrecom_write_private_profile_string_a(app, key, val, file);
    pe_stdcall_ret(ok ? 1u : 0u, 16u);
}

static void bridge_GetPrivateProfileIntW(void) {
    char app[128], key[128], file[512];
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0), app, sizeof(app));
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(1), 2u, 0), key, sizeof(key));
    int32_t def = (int32_t)pe_arg32(2);
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(3), 2u, 0), file, sizeof(file));
    UINT res = skyrecom_get_private_profile_int_a(app, key, def, file);
    pe_stdcall_ret(res, 16u);
}

static void bridge_GetPrivateProfileStringW(void) {
    uint32_t app_va = pe_arg32(0);
    uint32_t key_va = pe_arg32(1);
    uint32_t def_va = pe_arg32(2);
    uint32_t outv   = pe_arg32(3);
    uint32_t nsz    = pe_arg32(4);
    uint32_t file_va= pe_arg32(5);
    char app[128], key[128], def[256], file[512];
    const char* app_p = NULL;
    const char* key_p = NULL;
    if (app_va) { w16_to_ascii((const uint16_t*)guest_to_host_checked(app_va, 2u, 0), app, sizeof(app)); app_p = app; }
    if (key_va) { w16_to_ascii((const uint16_t*)guest_to_host_checked(key_va, 2u, 0), key, sizeof(key)); key_p = key; }
    w16_to_ascii((const uint16_t*)guest_to_host_checked(def_va, 2u, 0), def, sizeof(def));
    w16_to_ascii((const uint16_t*)guest_to_host_checked(file_va, 2u, 0), file, sizeof(file));

    uint16_t* out = (outv && nsz) ? (uint16_t*)guest_to_host_checked(outv, nsz * 2u, 1) : NULL;
    if (!out) { pe_stdcall_ret(0u, 24u); return; }

    if (!app_p || !key_p) {
        char stack_tmp[4096];
        char* tmp = (nsz <= sizeof(stack_tmp)) ? stack_tmp : (char*)malloc(nsz);
        if (!tmp) { pe_stdcall_ret(0u, 24u); return; }
        DWORD got = skyrecom_get_private_profile_string_a(app_p, key_p, def, tmp, nsz, file);
        DWORD copy_n = (got + 2u <= nsz) ? (got + 2u) : nsz;
        for (DWORD i = 0u; i < copy_n; ++i) out[i] = (uint16_t)(unsigned char)tmp[i];
        if (tmp != stack_tmp) free(tmp);
        pe_stdcall_ret(got, 24u);
        return;
    }

    char tmp[1024];
    DWORD got = skyrecom_get_private_profile_string_a(app_p, key_p, def, tmp, sizeof(tmp), file);
    got = (DWORD)ascii_to_w16(tmp, out, nsz);
    pe_stdcall_ret(got, 24u);
}

static void bridge_GetPrivateProfileSectionA(void) {
    /* DWORD GetPrivateProfileSectionA(LPCSTR lpAppName, LPSTR lpReturnedString, DWORD nSize, LPCSTR lpFileName) */
    const char* app  = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    uint32_t    outv = pe_arg32(1);
    uint32_t    nsz  = pe_arg32(2);
    const char* file = (const char*)guest_to_host_checked(pe_arg32(3), 1u, 0);
    char* out = (outv && nsz) ? (char*)guest_to_host_checked(outv, nsz, 1) : NULL;
    DWORD res = out ? skyrecom_get_private_profile_section_a(app, out, nsz, file) : 0u;
    pe_stdcall_ret(res, 16u);
}

static void bridge_GetPrivateProfileSectionW(void) {
    char app[128], file[512];
    uint32_t app_va  = pe_arg32(0);
    uint32_t outv    = pe_arg32(1);
    uint32_t nsz     = pe_arg32(2);
    uint32_t file_va = pe_arg32(3);
    const char* app_p = NULL;
    if (app_va) { w16_to_ascii((const uint16_t*)guest_to_host_checked(app_va, 2u, 0), app, sizeof(app)); app_p = app; }
    w16_to_ascii((const uint16_t*)guest_to_host_checked(file_va, 2u, 0), file, sizeof(file));
    uint16_t* out = (outv && nsz) ? (uint16_t*)guest_to_host_checked(outv, nsz * 2u, 1) : NULL;
    if (!out) { pe_stdcall_ret(0u, 16u); return; }
    char stack_tmp[4096];
    char* tmp = (nsz <= sizeof(stack_tmp)) ? stack_tmp : (char*)malloc(nsz);
    if (!tmp) { pe_stdcall_ret(0u, 16u); return; }
    DWORD got = skyrecom_get_private_profile_section_a(app_p, tmp, nsz, file);
    DWORD copy_n = (got + 2u <= nsz) ? (got + 2u) : nsz;
    for (DWORD i = 0u; i < copy_n; ++i) out[i] = (uint16_t)(unsigned char)tmp[i];
    if (tmp != stack_tmp) free(tmp);
    pe_stdcall_ret(got, 16u);
}

static void bridge_GetPrivateProfileSectionNamesA(void) {
    /* DWORD GetPrivateProfileSectionNamesA(LPSTR lpszReturnBuffer, DWORD nSize, LPCSTR lpFileName) */
    uint32_t    outv = pe_arg32(0);
    uint32_t    nsz  = pe_arg32(1);
    const char* file = (const char*)guest_to_host_checked(pe_arg32(2), 1u, 0);
    char* out = (outv && nsz) ? (char*)guest_to_host_checked(outv, nsz, 1) : NULL;
    DWORD res = out ? skyrecom_get_private_profile_section_names_a(out, nsz, file) : 0u;
    pe_stdcall_ret(res, 12u);
}

static void bridge_GetPrivateProfileSectionNamesW(void) {
    char file[512];
    uint32_t outv    = pe_arg32(0);
    uint32_t nsz     = pe_arg32(1);
    uint32_t file_va = pe_arg32(2);
    w16_to_ascii((const uint16_t*)guest_to_host_checked(file_va, 2u, 0), file, sizeof(file));
    uint16_t* out = (outv && nsz) ? (uint16_t*)guest_to_host_checked(outv, nsz * 2u, 1) : NULL;
    if (!out) { pe_stdcall_ret(0u, 12u); return; }
    char stack_tmp[4096];
    char* tmp = (nsz <= sizeof(stack_tmp)) ? stack_tmp : (char*)malloc(nsz);
    if (!tmp) { pe_stdcall_ret(0u, 12u); return; }
    DWORD got = skyrecom_get_private_profile_section_names_a(tmp, nsz, file);
    DWORD copy_n = (got + 2u <= nsz) ? (got + 2u) : nsz;
    for (DWORD i = 0u; i < copy_n; ++i) out[i] = (uint16_t)(unsigned char)tmp[i];
    if (tmp != stack_tmp) free(tmp);
    pe_stdcall_ret(got, 12u);
}

static void bridge_WritePrivateProfileStringW(void) {
    char app[128], key[128], val[512], file[512];
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0), app, sizeof(app));
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(1), 2u, 0), key, sizeof(key));
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(2), 2u, 0), val, sizeof(val));
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(3), 2u, 0), file, sizeof(file));
    BOOL ok = skyrecom_write_private_profile_string_a(app, key, val, file);
    pe_stdcall_ret(ok ? 1u : 0u, 16u);
}

static void bridge_FlushInstructionCache(void) {
    /* BOOL FlushInstructionCache(HANDLE hProcess, LPCVOID lpBaseAddress, SIZE_T dwSize) */
    skyrecom_text_patch_rescan_all_dirty();
    pe_stdcall_ret(1u, 12u);
}

static uint32_t vq_fill_mbi(uint32_t addr, uint32_t buf_va, uint32_t len) {
    /* Win32 32-bit LAA user-space upper limit: return 0 so VirtualQuery scan loops terminate cleanly
     * without 32-bit address wraparound! */
    const uint32_t k_user_limit = 0xFFFE0000u;
    if (buf_va == 0u || len < 28u || addr >= k_user_limit) {
        skyrecom_set_last_error(87u); /* ERROR_INVALID_PARAMETER */
        return 0u;
    }
    uint32_t* mbi = (uint32_t*)guest_to_host_checked(buf_va, 28u, 1);
    if (!mbi) {
        skyrecom_set_last_error(87u);
        return 0u;
    }
    uint32_t page = addr & ~0xFFFu;
    int r = skyrecom_memory_is_readable(page, 0x1000u);
    int w = skyrecom_memory_is_writable(page, 0x1000u);
    int x = ((page >= SKYRECOM_TEXT_BASE_VA && page < SKYRECOM_TEXT_END_VA) ||
             skyrecom_pe_dll_is_exec_va(page)) ? 1 : 0;

    /* Coalesce contiguous pages with identical (r, w, x) state up to 64 MiB so address-space scanners
     * (e.g. Havok / HDT / CrashFix) complete in microseconds instead of iterating 1M 4 KiB pages. */
    uint32_t region_size = 0x1000u;
    const uint32_t max_region = (k_user_limit - page < 0x04000000u) ? (k_user_limit - page) : 0x04000000u;
    if (!r && !w && !x) {
        /* Fast coarse stride (64 KiB) across large unmapped gaps, then refine to 4 KiB boundary */
        while (region_size < max_region) {
            uint32_t next_va = page + region_size;
            uint32_t step = ((next_va & 0xFFFFu) == 0u && (max_region - region_size) >= 0x10000u) ? 0x10000u : 0x1000u;
            int nr = skyrecom_memory_is_readable(next_va, 0x1000u);
            if (nr) break;
            if (step == 0x10000u) {
                /* Verify no 4 KiB page inside this 64 KiB chunk is mapped */
                int any_mapped = 0;
                for (uint32_t sub = 0x1000u; sub < 0x10000u; sub += 0x1000u) {
                    if (skyrecom_memory_is_readable(next_va + sub, 0x1000u)) {
                        region_size += sub;
                        any_mapped = 1;
                        break;
                    }
                }
                if (any_mapped) break;
            }
            region_size += step;
        }
    } else {
        while (region_size < max_region) {
            uint32_t next_va = page + region_size;
            int nr = skyrecom_memory_is_readable(next_va, 0x1000u);
            int nw = skyrecom_memory_is_writable(next_va, 0x1000u);
            int nx = ((next_va >= SKYRECOM_TEXT_BASE_VA && next_va < SKYRECOM_TEXT_END_VA) ||
                      skyrecom_pe_dll_is_exec_va(next_va)) ? 1 : 0;
            if (nr != r || nw != w || nx != x) break;
            region_size += 0x1000u;
        }
    }

    uint32_t prot = PAGE_NOACCESS;
    if (x)      prot = w ? PAGE_EXECUTE_READWRITE : PAGE_EXECUTE_READ;
    else if (w) prot = PAGE_READWRITE;
    else if (r) prot = PAGE_READONLY;

    const skyrecom_guest_dll_t* mod = skyrecom_pe_dll_find_by_va(page);
    uint32_t alloc_base = mod ? mod->base_va : ((page >= 0x00400000u && page < 0x01D88000u) ? 0x00400000u : page);
    mbi[0] = page;                                        /* BaseAddress */
    mbi[1] = r ? alloc_base : 0u;                         /* AllocationBase (0 for MEM_FREE) */
    mbi[2] = r ? prot : 0u;                               /* AllocationProtect */
    mbi[3] = region_size;                                 /* RegionSize */
    mbi[4] = r ? MEM_COMMIT : MEM_FREE;                   /* State */
    mbi[5] = prot;                                        /* Protect */
    mbi[6] = !r ? 0u : ((mod || alloc_base == 0x00400000u) ? 0x01000000u : 0x00020000u); /* MEM_IMAGE / MEM_PRIVATE */
    return 28u;
}

static void bridge_VirtualQuery(void) {
    /* SIZE_T VirtualQuery(LPCVOID lpAddress, PMEMORY_BASIC_INFORMATION lpBuffer, SIZE_T dwLength) */
    pe_stdcall_ret(vq_fill_mbi(pe_arg32(0), pe_arg32(1), pe_arg32(2)), 12u);
}

static void bridge_VirtualQueryEx(void) {
    /* SIZE_T VirtualQueryEx(HANDLE, LPCVOID, PMEMORY_BASIC_INFORMATION, SIZE_T) */
    pe_stdcall_ret(vq_fill_mbi(pe_arg32(1), pe_arg32(2), pe_arg32(3)), 16u);
}

static void bridge_GetTickCount64(void) {
    uint64_t ms = 0u;
#if defined(_WIN32)
    ms = GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    ms = (uint64_t)ts.tv_sec * 1000ull + (uint64_t)(ts.tv_nsec / 1000000ull);
#endif
    pe_stdcall_ret64(ms, 0u);
}

static void fill_systemtime(uint16_t* st, const struct tm* t, uint16_t ms) {
    st[0] = (uint16_t)(t->tm_year + 1900);
    st[1] = (uint16_t)(t->tm_mon + 1);
    st[2] = (uint16_t)t->tm_wday;
    st[3] = (uint16_t)t->tm_mday;
    st[4] = (uint16_t)t->tm_hour;
    st[5] = (uint16_t)t->tm_min;
    st[6] = (uint16_t)t->tm_sec;
    st[7] = ms;
}

static void bridge_GetLocalTime(void) {
    uint16_t* st = (uint16_t*)guest_to_host_checked(pe_arg32(0), 16u, 1);
    if (st) {
        time_t now = time(NULL);
        struct tm lt;
#if defined(_WIN32)
        localtime_s(&lt, &now);
#else
        localtime_r(&now, &lt);
#endif
        fill_systemtime(st, &lt, 0u);
    }
    pe_stdcall_ret(0u, 4u);
}

static void bridge_GetSystemTime(void) {
    uint16_t* st = (uint16_t*)guest_to_host_checked(pe_arg32(0), 16u, 1);
    if (st) {
        time_t now = time(NULL);
        struct tm gt;
#if defined(_WIN32)
        gmtime_s(&gt, &now);
#else
        gmtime_r(&now, &gt);
#endif
        fill_systemtime(st, &gt, 0u);
    }
    pe_stdcall_ret(0u, 4u);
}

/* FLS (Fiber Local Storage) mapped onto our per-thread TLS slots */
static void bridge_FlsAlloc(void) {
    (void)pe_arg32(0); /* Optional destructor callback */
    pe_stdcall_ret(skyrecom_tls_alloc(), 4u);
}
static void bridge_FlsFree(void) {
    pe_stdcall_ret(skyrecom_tls_free(pe_arg32(0)) ? 1u : 0u, 4u);
}
static void bridge_FlsGetValue(void) {
    pe_stdcall_ret(skyrecom_tls_get_value32(pe_arg32(0)), 4u);
}
static void bridge_FlsSetValue(void) {
    pe_stdcall_ret(skyrecom_tls_set_value32(pe_arg32(0), pe_arg32(1)) ? 1u : 0u, 8u);
}

/* SRWLock (32-bit guest word: 0 = unlocked, 0x80000000 = exclusive, low bits = shared readers) */
static void bridge_InitializeSRWLock(void) {
    uint32_t* p = (uint32_t*)guest_to_host_checked(pe_arg32(0), 4u, 1);
    if (p) __atomic_store_n(p, 0u, __ATOMIC_RELEASE);
    pe_stdcall_ret(0u, 4u);
}
static void bridge_AcquireSRWLockExclusive(void) {
    uint32_t va = pe_arg32(0);
    uint32_t* p = (uint32_t*)guest_to_host_checked(va, 4u, 1);
    if (p) {
        uint32_t expected = 0u, spins = 0u;
        while (!__atomic_compare_exchange_n(p, &expected, 0x80000000u, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
            if (++spins == 100000u) {
                fprintf(stderr, "[SKYRECOM:SRW:SPIN] AcquireSRWLockExclusive va=0x%08X val=0x%08X\n", va, expected);
                fflush(stderr);
            }
            expected = 0u;
#if defined(_WIN32)
            SwitchToThread();
#else
            sched_yield();
#endif
        }
    }
    pe_stdcall_ret(0u, 4u);
}
static void bridge_ReleaseSRWLockExclusive(void) {
    uint32_t* p = (uint32_t*)guest_to_host_checked(pe_arg32(0), 4u, 1);
    if (p) __atomic_store_n(p, 0u, __ATOMIC_RELEASE);
    pe_stdcall_ret(0u, 4u);
}
static void bridge_TryAcquireSRWLockExclusive(void) {
    uint32_t* p = (uint32_t*)guest_to_host_checked(pe_arg32(0), 4u, 1);
    uint32_t expected = 0u;
    int ok = p ? __atomic_compare_exchange_n(p, &expected, 0x80000000u, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED) : 0;
    pe_stdcall_ret(ok ? 1u : 0u, 4u);
}
static void bridge_AcquireSRWLockShared(void) {
    uint32_t va = pe_arg32(0);
    uint32_t* p = (uint32_t*)guest_to_host_checked(va, 4u, 1);
    if (p) {
        uint32_t spins = 0u;
        for (;;) {
            uint32_t cur = __atomic_load_n(p, __ATOMIC_RELAXED);
            if ((cur & 0x80000000u) == 0u &&
                __atomic_compare_exchange_n(p, &cur, cur + 1u, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
                break;
            }
            if (++spins == 100000u) {
                fprintf(stderr, "[SKYRECOM:SRW:SPIN] AcquireSRWLockShared va=0x%08X val=0x%08X\n", va, cur);
                fflush(stderr);
            }
#if defined(_WIN32)
            SwitchToThread();
#else
            sched_yield();
#endif
        }
    }
    pe_stdcall_ret(0u, 4u);
}
static void bridge_ReleaseSRWLockShared(void) {
    uint32_t* p = (uint32_t*)guest_to_host_checked(pe_arg32(0), 4u, 1);
    if (p) __atomic_fetch_sub(p, 1u, __ATOMIC_RELEASE);
    pe_stdcall_ret(0u, 4u);
}
static void bridge_TryAcquireSRWLockShared(void) {
    uint32_t* p = (uint32_t*)guest_to_host_checked(pe_arg32(0), 4u, 1);
    int ok = 0;
    if (p) {
        uint32_t cur = __atomic_load_n(p, __ATOMIC_RELAXED);
        if ((cur & 0x80000000u) == 0u) {
            ok = __atomic_compare_exchange_n(p, &cur, cur + 1u, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
        }
    }
    pe_stdcall_ret(ok ? 1u : 0u, 4u);
}
static void bridge_InitializeConditionVariable(void) {
    uint32_t* p = (uint32_t*)guest_to_host_checked(pe_arg32(0), 4u, 1);
    if (p) __atomic_store_n(p, 0u, __ATOMIC_RELEASE);
    pe_stdcall_ret(0u, 4u);
}
static void bridge_WakeConditionVariable(void) {
    uint32_t* p = (uint32_t*)guest_to_host_checked(pe_arg32(0), 4u, 1);
    if (p) __atomic_fetch_add(p, 1u, __ATOMIC_RELEASE);
    pe_stdcall_ret(0u, 4u);
}
static void bridge_WakeAllConditionVariable(void) {
    uint32_t* p = (uint32_t*)guest_to_host_checked(pe_arg32(0), 4u, 1);
    if (p) __atomic_fetch_add(p, 1u, __ATOMIC_RELEASE);
    pe_stdcall_ret(0u, 4u);
}
static uint64_t pe_monotonic_ms(void) {
#if defined(_WIN32)
    return (uint64_t)GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
#endif
}
static void bridge_SleepConditionVariableSRW(void) {
    /* BOOL SleepConditionVariableSRW(PCONDITION_VARIABLE cv, PSRWLOCK srw, DWORD dwMilliseconds, ULONG Flags) */
    uint32_t cv_va  = pe_arg32(0);
    uint32_t srw_va = pe_arg32(1);
    uint32_t ms     = pe_arg32(2);
    uint32_t flags  = pe_arg32(3);
    uint32_t* cv    = (uint32_t*)guest_to_host_checked(cv_va, 4u, 1);
    uint32_t* srw   = (uint32_t*)guest_to_host_checked(srw_va, 4u, 1);
    if (!cv || !srw) {
        skyrecom_set_last_error(87u /* ERROR_INVALID_PARAMETER */);
        pe_stdcall_ret(0u, 16u);
        return;
    }
    int shared = (flags & 1u) ? 1 : 0;
    uint32_t seq = __atomic_load_n(cv, __ATOMIC_ACQUIRE);

    /* Release SRWLock before sleeping */
    if (shared) {
        __atomic_fetch_sub(srw, 1u, __ATOMIC_RELEASE);
    } else {
        __atomic_store_n(srw, 0u, __ATOMIC_RELEASE);
    }

    int woke = 0;
    uint64_t start_ms = (ms != 0xFFFFFFFFu && ms != 0u) ? pe_monotonic_ms() : 0ULL;
    uint32_t spins = 0u;
    for (;;) {
        if (__atomic_load_n(cv, __ATOMIC_ACQUIRE) != seq) {
            woke = 1;
            break;
        }
        if (ms == 0u) break;
        if (ms != 0xFFFFFFFFu && (pe_monotonic_ms() - start_ms) >= (uint64_t)ms) break;
        if (++spins < 64u) {
#if defined(_WIN32)
            SwitchToThread();
#else
            sched_yield();
#endif
        } else {
#if defined(_WIN32)
            Sleep(1);
#else
            usleep(1000);
#endif
        }
    }

    /* Re-acquire SRWLock in original mode before returning */
    if (shared) {
        for (;;) {
            uint32_t cur = __atomic_load_n(srw, __ATOMIC_RELAXED);
            if ((cur & 0x80000000u) == 0u &&
                __atomic_compare_exchange_n(srw, &cur, cur + 1u, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
                break;
            }
#if defined(_WIN32)
            SwitchToThread();
#else
            sched_yield();
#endif
        }
    } else {
        uint32_t expected = 0u;
        while (!__atomic_compare_exchange_n(srw, &expected, 0x80000000u, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
            expected = 0u;
#if defined(_WIN32)
            SwitchToThread();
#else
            sched_yield();
#endif
        }
    }

    if (!woke) skyrecom_set_last_error(1460u /* ERROR_TIMEOUT */);
    pe_stdcall_ret(woke ? 1u : 0u, 16u);
}
static void bridge_InitOnceExecuteOnce(void) {
    /* BOOL InitOnceExecuteOnce(PINIT_ONCE, PINIT_ONCE_FN, PVOID Param, LPVOID* Context) */
    uint32_t once_va = pe_arg32(0);
    uint32_t fn_va   = pe_arg32(1);
    uint32_t param   = pe_arg32(2);
    uint32_t ctx_va  = pe_arg32(3);
    uint32_t* once = (uint32_t*)guest_to_host_checked(once_va, 4u, 1);
    if (!once) { pe_stdcall_ret(0u, 16u); return; }
    uint32_t expected = 0u;
    if (__atomic_compare_exchange_n(once, &expected, 2u, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        skyrecom_pe_exec_stdcall_t exec_fn = skyrecom_pe_dll_get_exec_callback();
        uint32_t ok = 1u;
        if (exec_fn && fn_va != 0u) {
            uint32_t args[3] = { once_va, param, ctx_va };
            exec_fn(fn_va, 3u, args, &ok);
        }
        __atomic_store_n(once, ok ? 1u : 0u, __ATOMIC_RELEASE);
        pe_stdcall_ret(ok ? 1u : 0u, 16u);
        return;
    }
    while (__atomic_load_n(once, __ATOMIC_ACQUIRE) == 2u) {
#if defined(_WIN32)
        SwitchToThread();
#else
        sched_yield();
#endif
    }
    pe_stdcall_ret(1u, 16u);
}
static void bridge_InitializeCriticalSectionEx(void) {
    uint32_t cs_va = pe_arg32(0);
    uint32_t spin  = pe_arg32(1);
    WIN32_CRITICAL_SECTION* cs = (WIN32_CRITICAL_SECTION*)guest_to_host_checked(
        cs_va, (uint32_t)sizeof(WIN32_CRITICAL_SECTION), 1);
    if (cs) skyrecom_init_critical_section_and_spin_count(cs, spin);
    pe_stdcall_ret(cs ? 1u : 0u, 12u);
}

/* ============================================================================
 * Module Loader & Wide-Char Win32 Bridges
 * ============================================================================ */
static void bridge_LoadLibraryW(void) {
    uint32_t w_va = pe_arg32(0);
    char narrow[512];
    w16_to_ascii((const uint16_t*)guest_to_host_checked(w_va, 2u, 0), narrow, sizeof(narrow));
    uint32_t hmod = skyrecom_win32_lookup_emulated_hmod(narrow);
    if (hmod == 0u) {
        if (skyrecom_pe_dll_load(narrow, SKYRECOM_PE_LOAD_DEFAULT, &hmod) != 0) {
            skyrecom_set_last_error(126u);
            hmod = 0u;
        }
    }
    pe_stdcall_ret(hmod, 4u);
}

static void bridge_LoadLibraryExA(void) {
    const char* name = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    uint32_t dwFlags = pe_arg32(2);
    uint32_t hmod = skyrecom_win32_lookup_emulated_hmod(name);
    if (hmod == 0u && name && *name) {
        uint32_t pf = (dwFlags & 0x00000003u) ? SKYRECOM_PE_LOAD_NO_DLLMAIN : SKYRECOM_PE_LOAD_DEFAULT;
        if (skyrecom_pe_dll_load(name, pf, &hmod) != 0) {
            skyrecom_set_last_error(126u);
            hmod = 0u;
        }
    }
    pe_stdcall_ret(hmod, 12u);
}

static void bridge_LoadLibraryExW(void) {
    char narrow[512];
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0), narrow, sizeof(narrow));
    uint32_t dwFlags = pe_arg32(2);
    uint32_t hmod = skyrecom_win32_lookup_emulated_hmod(narrow);
    if (hmod == 0u && narrow[0]) {
        uint32_t pf = (dwFlags & 0x00000003u) ? SKYRECOM_PE_LOAD_NO_DLLMAIN : SKYRECOM_PE_LOAD_DEFAULT;
        if (skyrecom_pe_dll_load(narrow, pf, &hmod) != 0) {
            skyrecom_set_last_error(126u);
            hmod = 0u;
        }
    }
    pe_stdcall_ret(hmod, 12u);
}

static void bridge_GetModuleHandleExA(void) {
    uint32_t flags   = pe_arg32(0);
    uint32_t name_va = pe_arg32(1);
    uint32_t out_va  = pe_arg32(2);
    uint32_t* out = (uint32_t*)guest_to_host_checked(out_va, 4u, 1);
    if (!out) { skyrecom_set_last_error(87u); pe_stdcall_ret(0u, 12u); return; }
    uint32_t hmod = 0u;
    if (flags & 0x00000004u) { /* GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS */
        const skyrecom_guest_dll_t* d = skyrecom_pe_dll_find_by_va(name_va);
        if (d) hmod = d->base_va;
        else if (name_va >= 0x00400000u && name_va < 0x01D88000u) hmod = SKYRECOM_HMOD_TESV;
    } else if (name_va == 0u) {
        hmod = SKYRECOM_HMOD_TESV;
    } else {
        const char* name = (const char*)guest_to_host_checked(name_va, 1u, 0);
        hmod = skyrecom_pe_dll_find_handle(name);
        if (hmod == 0u) hmod = skyrecom_win32_lookup_emulated_hmod(name);
    }
    *out = hmod;
    if (hmod == 0u) skyrecom_set_last_error(126u);
    pe_stdcall_ret(hmod ? 1u : 0u, 12u);
}

static void bridge_GetModuleHandleExW(void) {
    uint32_t flags   = pe_arg32(0);
    uint32_t name_va = pe_arg32(1);
    uint32_t out_va  = pe_arg32(2);
    uint32_t* out = (uint32_t*)guest_to_host_checked(out_va, 4u, 1);
    if (!out) { skyrecom_set_last_error(87u); pe_stdcall_ret(0u, 12u); return; }
    uint32_t hmod = 0u;
    if (flags & 0x00000004u) {
        const skyrecom_guest_dll_t* d = skyrecom_pe_dll_find_by_va(name_va);
        if (d) hmod = d->base_va;
        else if (name_va >= 0x00400000u && name_va < 0x01D88000u) hmod = SKYRECOM_HMOD_TESV;
    } else if (name_va == 0u) {
        hmod = SKYRECOM_HMOD_TESV;
    } else {
        char narrow[512];
        w16_to_ascii((const uint16_t*)guest_to_host_checked(name_va, 2u, 0), narrow, sizeof(narrow));
        hmod = skyrecom_pe_dll_find_handle(narrow);
        if (hmod == 0u) hmod = skyrecom_win32_lookup_emulated_hmod(narrow);
    }
    *out = hmod;
    if (hmod == 0u) skyrecom_set_last_error(126u);
    pe_stdcall_ret(hmod ? 1u : 0u, 12u);
}

static void bridge_GetModuleFileNameW(void) {
    uint32_t hmod   = pe_arg32(0);
    uint32_t buf_va = pe_arg32(1);
    uint32_t nSize  = pe_arg32(2);
    uint16_t* buf = (buf_va && nSize) ? (uint16_t*)guest_to_host_checked(buf_va, nSize * 2u, 1) : NULL;
    if (!buf) { pe_stdcall_ret(0u, 12u); return; }
    const char* path = "C:\\TESV.exe";
    if (hmod != 0u && hmod != SKYRECOM_HMOD_TESV) {
        const skyrecom_guest_dll_t* d = skyrecom_pe_dll_get_info(hmod);
        if (d) path = d->win_path;
        else {
            const char* emu = skyrecom_win32_emulated_hmod_name(hmod);
            if (!emu) { skyrecom_set_last_error(126u); pe_stdcall_ret(0u, 12u); return; }
            char tmp[256];
            snprintf(tmp, sizeof(tmp), "C:\\Windows\\System32\\%s", emu);
            pe_stdcall_ret((uint32_t)ascii_to_w16(tmp, buf, nSize), 12u);
            return;
        }
    }
    pe_stdcall_ret((uint32_t)ascii_to_w16(path, buf, nSize), 12u);
}

/* Wide-Char File/Dir Bridges routed cleanly through our existing VFS */
static void bridge_CreateFileW(void) {
    char path[512];
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0), path, sizeof(path));
    HANDLE h = skyrecom_create_file_a(path, pe_arg32(1), pe_arg32(2), NULL,
                                      pe_arg32(4), pe_arg32(5), (HANDLE)(uintptr_t)pe_arg32(6));
    pe_stdcall_ret((uint32_t)(uintptr_t)h, 28u);
}

static void write_find_data_w(uint32_t dst_va, const SKYRECOM_WIN32_FIND_DATAA* a) {
    /* WIN32_FIND_DATAW = 592 bytes: 44-byte header + WCHAR cFileName[260] + WCHAR cAlternate[14] */
    uint8_t* dst = (uint8_t*)guest_to_host_checked(dst_va, 592u, 1);
    if (!dst) return;
    memset(dst, 0, 592u);
    memcpy(dst, a, 44u);
    ascii_to_w16(a->cFileName, (uint16_t*)(dst + 44u), 260u);
    ascii_to_w16(a->cAlternateFileName, (uint16_t*)(dst + 44u + 520u), 14u);
}

static void bridge_FindFirstFileW(void) {
    char pat[512];
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0), pat, sizeof(pat));
    uint32_t out_va = pe_arg32(1);
    SKYRECOM_WIN32_FIND_DATAA fd;
    memset(&fd, 0, sizeof(fd));
    HANDLE h = skyrecom_find_first_file_a(pat, &fd);
    if (h != INVALID_HANDLE_VALUE && out_va != 0u) write_find_data_w(out_va, &fd);
    pe_stdcall_ret((uint32_t)(uintptr_t)h, 8u);
}

static void bridge_FindFirstFileExA(void) {
    /* HANDLE FindFirstFileExA(lpFileName, fInfoLevelId, lpFindFileData, fSearchOp, lpSearchFilter, dwAdditionalFlags) */
    const char* pat = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    uint32_t out_va = pe_arg32(2);
    SKYRECOM_WIN32_FIND_DATAA* out = out_va
        ? (SKYRECOM_WIN32_FIND_DATAA*)guest_to_host_checked(out_va, sizeof(SKYRECOM_WIN32_FIND_DATAA), 1)
        : NULL;
    if (!pat || !out) {
        skyrecom_set_last_error(87u); /* ERROR_INVALID_PARAMETER */
        pe_stdcall_ret((uint32_t)(uintptr_t)INVALID_HANDLE_VALUE, 24u);
        return;
    }
    HANDLE h = skyrecom_find_first_file_a(pat, out);
    pe_stdcall_ret((uint32_t)(uintptr_t)h, 24u);
}

static void bridge_FindFirstFileExW(void) {
    char pat[512];
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0), pat, sizeof(pat));
    uint32_t out_va = pe_arg32(2);
    SKYRECOM_WIN32_FIND_DATAA fd;
    memset(&fd, 0, sizeof(fd));
    HANDLE h = skyrecom_find_first_file_a(pat, &fd);
    if (h != INVALID_HANDLE_VALUE && out_va != 0u) write_find_data_w(out_va, &fd);
    pe_stdcall_ret((uint32_t)(uintptr_t)h, 24u);
}

/* ============================================================================
 * PSAPI / K32 Process Module Query Bridges (GetModuleInformation, EnumProcessModules, etc.)
 * Used by SKSE plugins (e.g. SkyrimOutfitSystem, GreenTea) during one-time init.
 * ============================================================================ */
static uint32_t read_u32_le(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void bridge_GetModuleInformation(void) {
    /* BOOL GetModuleInformation(HANDLE hProcess, HMODULE hModule, LPMODULEINFO lpmodinfo, DWORD cb) */
    uint32_t hmod   = pe_arg32(1);
    uint32_t mi_va  = pe_arg32(2);
    uint32_t cb     = pe_arg32(3);
    if (mi_va == 0u || cb < 12u) {
        skyrecom_set_last_error(87u); /* ERROR_INVALID_PARAMETER */
        pe_stdcall_ret(0u, 16u);
        return;
    }
    uint32_t* mi = (uint32_t*)guest_to_host_checked(mi_va, 12u, 1);
    if (!mi) {
        skyrecom_set_last_error(87u);
        pe_stdcall_ret(0u, 16u);
        return;
    }

    if (hmod == 0u || hmod == SKYRECOM_HMOD_TESV) {
        uint32_t base  = SKYRECOM_HMOD_TESV;
        uint32_t size  = 0x01988000u; /* TESV.exe LE 1.9.32.0 default SizeOfImage */
        uint32_t entry = 0x00F56723u; /* TESV.exe LE 1.9.32.0 default EntryPoint */
        const uint8_t* dos = (const uint8_t*)guest_to_host_checked(base, 64u, 0);
        if (dos && dos[0] == 'M' && dos[1] == 'Z') {
            uint32_t pe_off = read_u32_le(dos + 60u);
            if (pe_off >= 64u && pe_off < 0x1000u) {
                const uint8_t* pe = (const uint8_t*)guest_to_host_checked(base + pe_off, 24u + 64u, 0);
                if (pe && pe[0] == 'P' && pe[1] == 'E' && pe[2] == 0u && pe[3] == 0u) {
                    const uint8_t* opt = pe + 24u;
                    uint32_t ep_rva = read_u32_le(opt + 16u);
                    uint32_t sz_img = read_u32_le(opt + 56u);
                    if (sz_img != 0u) size = sz_img;
                    if (ep_rva != 0u) entry = base + ep_rva;
                }
            }
        }
        mi[0] = base;
        mi[1] = size;
        mi[2] = entry;
        pe_stdcall_ret(1u, 16u);
        return;
    }

    const skyrecom_guest_dll_t* d = skyrecom_pe_dll_get_info(hmod);
    if (d) {
        mi[0] = d->base_va;
        mi[1] = d->image_size;
        mi[2] = d->entry_point_va;
        pe_stdcall_ret(1u, 16u);
        return;
    }

    if (skyrecom_win32_emulated_hmod_name(hmod) != NULL) {
        mi[0] = hmod;
        mi[1] = 0x00010000u;
        mi[2] = hmod;
        pe_stdcall_ret(1u, 16u);
        return;
    }

    skyrecom_set_last_error(6u); /* ERROR_INVALID_HANDLE */
    pe_stdcall_ret(0u, 16u);
}

static uint32_t enum_process_modules_common(uint32_t mods_va, uint32_t cb, uint32_t needed_va) {
    uint32_t* needed = needed_va ? (uint32_t*)guest_to_host_checked(needed_va, 4u, 1) : NULL;
    if (!needed) {
        skyrecom_set_last_error(87u);
        return 0u;
    }
    uint32_t max_out = cb / 4u;
    uint32_t* out = (mods_va && max_out > 0u)
        ? (uint32_t*)guest_to_host_checked(mods_va, max_out * 4u, 1)
        : NULL;
    if (mods_va && max_out > 0u && !out) {
        skyrecom_set_last_error(87u);
        return 0u;
    }
    uint32_t total = skyrecom_pe_dll_enum_handles(out, out ? max_out : 0u);
    *needed = total * 4u;
    return 1u;
}

static void bridge_EnumProcessModules(void) {
    /* BOOL EnumProcessModules(HANDLE hProcess, HMODULE* lphModule, DWORD cb, LPDWORD lpcbNeeded) */
    uint32_t ok = enum_process_modules_common(pe_arg32(1), pe_arg32(2), pe_arg32(3));
    pe_stdcall_ret(ok, 16u);
}

static void bridge_EnumProcessModulesEx(void) {
    /* BOOL EnumProcessModulesEx(HANDLE hProcess, HMODULE* lphModule, DWORD cb, LPDWORD lpcbNeeded, DWORD dwFilterFlag) */
    uint32_t ok = enum_process_modules_common(pe_arg32(1), pe_arg32(2), pe_arg32(3));
    pe_stdcall_ret(ok, 20u);
}

static const char* psapi_resolve_module_name(uint32_t hmod, int base_only, char* scratch, size_t scratch_cap) {
    if (hmod == 0u || hmod == SKYRECOM_HMOD_TESV) {
        return base_only ? "TESV.exe" : "C:\\Skyrim\\TESV.exe";
    }
    const skyrecom_guest_dll_t* d = skyrecom_pe_dll_get_info(hmod);
    if (d) {
        return base_only ? d->basename : d->win_path;
    }
    const char* emu = skyrecom_win32_emulated_hmod_name(hmod);
    if (emu) {
        if (base_only) return emu;
        snprintf(scratch, scratch_cap, "C:\\Windows\\System32\\%s", emu);
        return scratch;
    }
    return NULL;
}

static void bridge_GetModuleBaseNameA(void) {
    uint32_t hmod = pe_arg32(1), buf_va = pe_arg32(2), nSize = pe_arg32(3);
    char* buf = (buf_va && nSize) ? (char*)guest_to_host_checked(buf_va, nSize, 1) : NULL;
    char scratch[256];
    const char* name = buf ? psapi_resolve_module_name(hmod, 1, scratch, sizeof(scratch)) : NULL;
    if (!buf || !name) { skyrecom_set_last_error(name ? 87u : 6u); pe_stdcall_ret(0u, 16u); return; }
    size_t len = strlen(name);
    if (len >= nSize) len = nSize - 1u;
    memcpy(buf, name, len);
    buf[len] = '\0';
    pe_stdcall_ret((uint32_t)len, 16u);
}

static void bridge_GetModuleBaseNameW(void) {
    uint32_t hmod = pe_arg32(1), buf_va = pe_arg32(2), nSize = pe_arg32(3);
    uint16_t* buf = (buf_va && nSize) ? (uint16_t*)guest_to_host_checked(buf_va, nSize * 2u, 1) : NULL;
    char scratch[256];
    const char* name = buf ? psapi_resolve_module_name(hmod, 1, scratch, sizeof(scratch)) : NULL;
    if (!buf || !name) { skyrecom_set_last_error(name ? 87u : 6u); pe_stdcall_ret(0u, 16u); return; }
    pe_stdcall_ret((uint32_t)ascii_to_w16(name, buf, nSize), 16u);
}

static void bridge_GetModuleFileNameExA(void) {
    uint32_t hmod = pe_arg32(1), buf_va = pe_arg32(2), nSize = pe_arg32(3);
    char* buf = (buf_va && nSize) ? (char*)guest_to_host_checked(buf_va, nSize, 1) : NULL;
    char scratch[256];
    const char* path = buf ? psapi_resolve_module_name(hmod, 0, scratch, sizeof(scratch)) : NULL;
    if (!buf || !path) { skyrecom_set_last_error(path ? 87u : 6u); pe_stdcall_ret(0u, 16u); return; }
    size_t len = strlen(path);
    if (len >= nSize) len = nSize - 1u;
    memcpy(buf, path, len);
    buf[len] = '\0';
    pe_stdcall_ret((uint32_t)len, 16u);
}

static void bridge_GetModuleFileNameExW(void) {
    uint32_t hmod = pe_arg32(1), buf_va = pe_arg32(2), nSize = pe_arg32(3);
    uint16_t* buf = (buf_va && nSize) ? (uint16_t*)guest_to_host_checked(buf_va, nSize * 2u, 1) : NULL;
    char scratch[256];
    const char* path = buf ? psapi_resolve_module_name(hmod, 0, scratch, sizeof(scratch)) : NULL;
    if (!buf || !path) { skyrecom_set_last_error(path ? 87u : 6u); pe_stdcall_ret(0u, 16u); return; }
    pe_stdcall_ret((uint32_t)ascii_to_w16(path, buf, nSize), 16u);
}

static void bridge_FindNextFileW(void) {
    HANDLE h = (HANDLE)(uintptr_t)pe_arg32(0);
    uint32_t out_va = pe_arg32(1);
    SKYRECOM_WIN32_FIND_DATAA fd;
    memset(&fd, 0, sizeof(fd));
    BOOL ok = skyrecom_find_next_file_a(h, &fd);
    if (ok && out_va != 0u) write_find_data_w(out_va, &fd);
    pe_stdcall_ret(ok ? 1u : 0u, 8u);
}

static void bridge_GetFileAttributesW(void) {
    char path[512];
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0), path, sizeof(path));
    pe_stdcall_ret(skyrecom_get_file_attributes_a(path), 4u);
}

static void bridge_GetFileAttributesExW(void) {
    char path[512];
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0), path, sizeof(path));
    SKYRECOM_FILE_ATTR_DATA* dst = (SKYRECOM_FILE_ATTR_DATA*)guest_to_host_checked(pe_arg32(2), 36u, 1);
    BOOL ok = dst ? skyrecom_get_file_attributes_ex_a(path, dst) : FALSE;
    pe_stdcall_ret(ok ? 1u : 0u, 12u);
}

static void bridge_CreateDirectoryW(void) {
    char path[512];
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0), path, sizeof(path));
    pe_stdcall_ret(skyrecom_create_directory_a(path) ? 1u : 0u, 8u);
}

static void bridge_DeleteFileW(void) {
    char path[512];
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0), path, sizeof(path));
    pe_stdcall_ret(skyrecom_delete_file_a(path) ? 1u : 0u, 4u);
}

static void bridge_MoveFileW(void) {
    char src[512], dst[512];
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0), src, sizeof(src));
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(1), 2u, 0), dst, sizeof(dst));
    pe_stdcall_ret(skyrecom_move_file_a(src, dst) ? 1u : 0u, 8u);
}

static void bridge_MoveFileExW(void) {
    char src[512], dst[512];
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0), src, sizeof(src));
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(1), 2u, 0), dst, sizeof(dst));
    pe_stdcall_ret(skyrecom_move_file_a(src, dst) ? 1u : 0u, 12u);
}

static void bridge_CopyFileW(void) {
    char src[512], dst[512];
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0), src, sizeof(src));
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(1), 2u, 0), dst, sizeof(dst));
    pe_stdcall_ret(skyrecom_copy_file_a(src, dst, pe_arg32(2) != 0u) ? 1u : 0u, 12u);
}

static void bridge_GetCurrentDirectoryW(void) {
    uint32_t nBuf = pe_arg32(0);
    uint16_t* buf = (nBuf && pe_arg32(1)) ? (uint16_t*)guest_to_host_checked(pe_arg32(1), nBuf * 2u, 1) : NULL;
    const char* cur = "C:\\";
    if (!buf || nBuf <= strlen(cur)) { pe_stdcall_ret((uint32_t)(strlen(cur) + 1u), 8u); return; }
    pe_stdcall_ret((uint32_t)ascii_to_w16(cur, buf, nBuf), 8u);
}

static void bridge_GetTempPathA(void) {
    uint32_t nBuf = pe_arg32(0);
    char* buf = (nBuf && pe_arg32(1)) ? (char*)guest_to_host_checked(pe_arg32(1), nBuf, 1) : NULL;
    const char* tmp = "C:\\Temp\\";
    if (!buf || nBuf <= strlen(tmp)) { pe_stdcall_ret((uint32_t)(strlen(tmp) + 1u), 8u); return; }
    memcpy(buf, tmp, strlen(tmp) + 1u);
    pe_stdcall_ret((uint32_t)strlen(tmp), 8u);
}

static void bridge_GetTempPathW(void) {
    uint32_t nBuf = pe_arg32(0);
    uint16_t* buf = (nBuf && pe_arg32(1)) ? (uint16_t*)guest_to_host_checked(pe_arg32(1), nBuf * 2u, 1) : NULL;
    const char* tmp = "C:\\Temp\\";
    if (!buf || nBuf <= strlen(tmp)) { pe_stdcall_ret((uint32_t)(strlen(tmp) + 1u), 8u); return; }
    pe_stdcall_ret((uint32_t)ascii_to_w16(tmp, buf, nBuf), 8u);
}

static void bridge_OutputDebugStringW(void) {
    char msg[512];
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0), msg, sizeof(msg));
    if (msg[0]) fprintf(stderr, "[GUEST:ODS] %s\n", msg);
    pe_stdcall_ret(0u, 4u);
}

static void bridge_GetEnvironmentVariableW(void) {
    skyrecom_set_last_error(203u); /* ERROR_ENVVAR_NOT_FOUND */
    pe_stdcall_ret(0u, 12u);
}

static void bridge_GetVersion(void) {
    /* Windows 7 SP1 (6.1 build 7601) */
    pe_stdcall_ret(0x1DB10106u, 0u);
}

static void bridge_GetVersionExA(void) {
    uint32_t* p = (uint32_t*)guest_to_host_checked(pe_arg32(0), 148u, 1);
    if (!p) { pe_stdcall_ret(0u, 4u); return; }
    p[1] = 6u; p[2] = 1u; p[3] = 7601u; p[4] = 2u; /* VER_PLATFORM_WIN32_NT */
    pe_stdcall_ret(1u, 4u);
}

static void bridge_GetVersionExW(void) {
    uint32_t* p = (uint32_t*)guest_to_host_checked(pe_arg32(0), 276u, 1);
    if (!p) { pe_stdcall_ret(0u, 4u); return; }
    p[1] = 6u; p[2] = 1u; p[3] = 7601u; p[4] = 2u;
    pe_stdcall_ret(1u, 4u);
}

static void bridge_GetNativeSystemInfo(void) {
    uint32_t* si = (uint32_t*)guest_to_host_checked(pe_arg32(0), 36u, 1);
    if (si) {
        memset(si, 0, 36u);
        si[1] = 4096u;       /* dwPageSize */
        si[2] = 0x00010000u; /* lpMinimumApplicationAddress */
        si[3] = 0x7FFEFFFFu; /* lpMaximumApplicationAddress */
        si[4] = 0x0Fu;       /* dwActiveProcessorMask */
        si[5] = 4u;          /* dwNumberOfProcessors */
        si[6] = 586u;        /* dwProcessorType */
        si[7] = 65536u;      /* dwAllocationGranularity */
    }
    pe_stdcall_ret(0u, 4u);
}

static void bridge_GetProcessAffinityMask(void) {
    uint32_t* pa = (uint32_t*)guest_to_host_checked(pe_arg32(1), 4u, 1);
    uint32_t* sa = (uint32_t*)guest_to_host_checked(pe_arg32(2), 4u, 1);
    if (pa) *pa = 0xFFu;
    if (sa) *sa = 0xFFu;
    pe_stdcall_ret(1u, 12u);
}

static void bridge_SetThreadAffinityMask(void) { pe_stdcall_ret(pe_arg32(1) ? pe_arg32(1) : 1u, 8u); }
static void bridge_GetCurrentProcessorNumber(void) { pe_stdcall_ret(0u, 0u); }
static void bridge_IsDebuggerPresent(void) { pe_stdcall_ret(0u, 0u); }
static void bridge_CheckRemoteDebuggerPresent(void) {
    uint32_t* pb = (uint32_t*)guest_to_host_checked(pe_arg32(1), 4u, 1);
    if (pb) *pb = 0u;
    pe_stdcall_ret(1u, 8u);
}

/* Version.dll (SKSE uses GetFileVersionInfo to verify TESV.exe == 1.9.32.0!) */
static void bridge_GetFileVersionInfoSizeA(void) {
    uint32_t* lpdw = (uint32_t*)guest_to_host_checked(pe_arg32(1), 4u, 1);
    if (lpdw) *lpdw = 0u;
    pe_stdcall_ret(64u, 8u);
}
static void bridge_GetFileVersionInfoSizeW(void) {
    uint32_t* lpdw = (uint32_t*)guest_to_host_checked(pe_arg32(1), 4u, 1);
    if (lpdw) *lpdw = 0u;
    pe_stdcall_ret(64u, 8u);
}
static void fill_tesv_fixed_file_info(uint32_t* ffi) {
    /* VS_FIXEDFILEINFO (52 bytes) for TESV.exe 1.9.32.0 */
    memset(ffi, 0, 52u);
    ffi[0] = 0xFEEF04BDu; /* dwSignature */
    ffi[1] = 0x00010000u; /* dwStrucVersion */
    ffi[2] = 0x00010009u; /* dwFileVersionMS = 1.9 */
    ffi[3] = 0x00200000u; /* dwFileVersionLS = 32.0 */
    ffi[4] = 0x00010009u; /* dwProductVersionMS = 1.9 */
    ffi[5] = 0x00200000u; /* dwProductVersionLS = 32.0 */
    ffi[6] = 0x3Fu;       /* dwFileFlagsMask */
    ffi[8] = 0x00040004u; /* VOS_NT_WINDOWS32 */
    ffi[9] = 0x00000001u; /* VFT_APP */
}
static void bridge_GetFileVersionInfoA(void) {
    uint32_t len = pe_arg32(2);
    uint32_t* buf = (len >= 52u) ? (uint32_t*)guest_to_host_checked(pe_arg32(3), 52u, 1) : NULL;
    if (buf) fill_tesv_fixed_file_info(buf);
    pe_stdcall_ret(buf ? 1u : 0u, 16u);
}
static void bridge_GetFileVersionInfoW(void) { bridge_GetFileVersionInfoA(); }
static void bridge_VerQueryValueA(void) {
    uint32_t block_va = pe_arg32(0);
    uint32_t out_ptr_va = pe_arg32(2);
    uint32_t out_len_va = pe_arg32(3);
    uint32_t* op = (uint32_t*)guest_to_host_checked(out_ptr_va, 4u, 1);
    uint32_t* ol = (uint32_t*)guest_to_host_checked(out_len_va, 4u, 1);
    if (op) *op = block_va;
    if (ol) *ol = 52u;
    pe_stdcall_ret(op ? 1u : 0u, 16u);
}
static void bridge_VerQueryValueW(void) { bridge_VerQueryValueA(); }

/* Win32 kernel32 lstr* helpers */
static void bridge_lstrlenA(void) {
    const char* s = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    pe_stdcall_ret(s ? (uint32_t)strlen(s) : 0u, 4u);
}
static void bridge_lstrlenW(void) {
    const uint16_t* s = (const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0);
    uint32_t n = 0u;
    if (s) while (s[n]) n++;
    pe_stdcall_ret(n, 4u);
}
static void bridge_lstrcpyA(void) {
    uint32_t dst_va = pe_arg32(0);
    char* d = (char*)guest_to_host_checked(dst_va, 1u, 1);
    const char* s = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    if (d && s) strcpy(d, s);
    pe_stdcall_ret(dst_va, 8u);
}
static void bridge_lstrcpynA(void) {
    uint32_t dst_va = pe_arg32(0);
    uint32_t maxc = pe_arg32(2);
    char* d = (maxc && dst_va) ? (char*)guest_to_host_checked(dst_va, maxc, 1) : NULL;
    const char* s = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    if (d && s && maxc > 0u) { strncpy(d, s, maxc - 1u); d[maxc - 1u] = '\0'; }
    pe_stdcall_ret(dst_va, 12u);
}
static void bridge_lstrcatA(void) {
    uint32_t dst_va = pe_arg32(0);
    char* d = (char*)guest_to_host_checked(dst_va, 1u, 1);
    const char* s = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    if (d && s) strcat(d, s);
    pe_stdcall_ret(dst_va, 8u);
}
static void bridge_lstrcmpA(void) {
    const char* a = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    const char* b = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    pe_stdcall_ret((uint32_t)(a && b ? strcmp(a, b) : 0), 8u);
}
static void bridge_lstrcmpiA(void) {
    const char* a = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    const char* b = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    pe_stdcall_ret((uint32_t)ci_cmp(a, b), 8u);
}

/* ============================================================================
 * Core __cdecl MSVC / UCRT Bridges (for dynamic /MD SKSE plugins)
 * ============================================================================ */
static void crt_malloc(void) {
    uint32_t sz = pe_arg32(0);
    pe_cdecl_ret(skyrecom_heap_alloc(SKYRECOM_PROCESS_HEAP_HANDLE, 0u, sz ? sz : 1u));
}
static void crt_calloc(void) {
    uint32_t total = pe_arg32(0) * pe_arg32(1);
    pe_cdecl_ret(skyrecom_heap_alloc(SKYRECOM_PROCESS_HEAP_HANDLE, HEAP_ZERO_MEMORY, total ? total : 1u));
}
static void crt_realloc(void) {
    uint32_t p = pe_arg32(0), sz = pe_arg32(1);
    if (p == 0u) { pe_cdecl_ret(skyrecom_heap_alloc(SKYRECOM_PROCESS_HEAP_HANDLE, 0u, sz ? sz : 1u)); return; }
    if (sz == 0u) { skyrecom_heap_free(SKYRECOM_PROCESS_HEAP_HANDLE, 0u, p); pe_cdecl_ret(0u); return; }
    pe_cdecl_ret(skyrecom_heap_realloc(SKYRECOM_PROCESS_HEAP_HANDLE, 0u, p, sz));
}
static void crt_free(void) {
    uint32_t p = pe_arg32(0);
    if (p != 0u) skyrecom_heap_free(SKYRECOM_PROCESS_HEAP_HANDLE, 0u, p);
    pe_cdecl_ret(0u);
}
static void crt_msize(void) {
    uint32_t p = pe_arg32(0);
    pe_cdecl_ret(p ? skyrecom_heap_size(SKYRECOM_PROCESS_HEAP_HANDLE, 0u, p) : 0u);
}
static void crt_memcpy(void) {
    uint32_t dv = pe_arg32(0), sv = pe_arg32(1), n = pe_arg32(2);
    if (n > 0u) {
        void* d = guest_to_host_checked(dv, n, 1);
        const void* s = guest_to_host_checked(sv, n, 0);
        if (d && s) memcpy(d, s, n);
    }
    pe_cdecl_ret(dv);
}
static void crt_memmove(void) {
    uint32_t dv = pe_arg32(0), sv = pe_arg32(1), n = pe_arg32(2);
    if (n > 0u) {
        void* d = guest_to_host_checked(dv, n, 1);
        const void* s = guest_to_host_checked(sv, n, 0);
        if (d && s) memmove(d, s, n);
    }
    pe_cdecl_ret(dv);
}
static void crt_memset(void) {
    uint32_t dv = pe_arg32(0), c = pe_arg32(1), n = pe_arg32(2);
    if (n > 0u) {
        void* d = guest_to_host_checked(dv, n, 1);
        if (d) memset(d, (int)(c & 0xFFu), n);
    }
    pe_cdecl_ret(dv);
}
static void crt_memcmp(void) {
    uint32_t av = pe_arg32(0), bv = pe_arg32(1), n = pe_arg32(2);
    int r = 0;
    if (n > 0u) {
        const void* a = guest_to_host_checked(av, n, 0);
        const void* b = guest_to_host_checked(bv, n, 0);
        if (a && b) r = memcmp(a, b, n);
    }
    pe_cdecl_ret((uint32_t)r);
}
static void crt_memchr(void) {
    uint32_t sv = pe_arg32(0), c = pe_arg32(1), n = pe_arg32(2);
    const uint8_t* s = n ? (const uint8_t*)guest_to_host_checked(sv, n, 0) : NULL;
    if (s) {
        const uint8_t* p = (const uint8_t*)memchr(s, (int)(c & 0xFFu), n);
        if (p) { pe_cdecl_ret(sv + (uint32_t)(p - s)); return; }
    }
    pe_cdecl_ret(0u);
}
static void crt_strlen(void) {
    const char* s = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    pe_cdecl_ret(s ? (uint32_t)strlen(s) : 0u);
}
static void crt_strnlen(void) {
    const char* s = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    uint32_t m = pe_arg32(1);
    uint32_t n = 0u;
    if (s) while (n < m && s[n]) n++;
    pe_cdecl_ret(n);
}
static void crt_strcpy(void) {
    uint32_t dv = pe_arg32(0);
    char* d = (char*)guest_to_host_checked(dv, 1u, 1);
    const char* s = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    if (d && s) strcpy(d, s);
    pe_cdecl_ret(dv);
}
static void crt_strncpy(void) {
    uint32_t dv = pe_arg32(0), n = pe_arg32(2);
    char* d = n ? (char*)guest_to_host_checked(dv, n, 1) : NULL;
    const char* s = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    if (d && s) strncpy(d, s, n);
    pe_cdecl_ret(dv);
}
static void crt_strcat(void) {
    uint32_t dv = pe_arg32(0);
    char* d = (char*)guest_to_host_checked(dv, 1u, 1);
    const char* s = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    if (d && s) strcat(d, s);
    pe_cdecl_ret(dv);
}
static void crt_strcmp(void) {
    const char* a = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    const char* b = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    pe_cdecl_ret((uint32_t)(a && b ? strcmp(a, b) : 0));
}
static void crt_strncmp(void) {
    const char* a = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    const char* b = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    pe_cdecl_ret((uint32_t)(a && b ? strncmp(a, b, pe_arg32(2)) : 0));
}
static void crt_stricmp(void) {
    const char* a = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    const char* b = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    pe_cdecl_ret((uint32_t)ci_cmp(a, b));
}
static void crt_strnicmp(void) {
    const char* a = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    const char* b = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    uint32_t n = pe_arg32(2);
    int r = 0;
    if (a && b) {
        for (uint32_t i = 0u; i < n; ++i) {
            int ca = tolower((unsigned char)a[i]);
            int cb = tolower((unsigned char)b[i]);
            if (ca != cb || ca == 0) { r = ca - cb; break; }
        }
    }
    pe_cdecl_ret((uint32_t)r);
}
static void crt_strchr(void) {
    uint32_t sv = pe_arg32(0);
    const char* s = (const char*)guest_to_host_checked(sv, 1u, 0);
    const char* p = s ? strchr(s, (int)(pe_arg32(1) & 0xFFu)) : NULL;
    pe_cdecl_ret(p ? (sv + (uint32_t)(p - s)) : 0u);
}
static void crt_strrchr(void) {
    uint32_t sv = pe_arg32(0);
    const char* s = (const char*)guest_to_host_checked(sv, 1u, 0);
    const char* p = s ? strrchr(s, (int)(pe_arg32(1) & 0xFFu)) : NULL;
    pe_cdecl_ret(p ? (sv + (uint32_t)(p - s)) : 0u);
}
static void crt_strstr(void) {
    uint32_t sv = pe_arg32(0);
    const char* s = (const char*)guest_to_host_checked(sv, 1u, 0);
    const char* sub = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    const char* p = (s && sub) ? strstr(s, sub) : NULL;
    pe_cdecl_ret(p ? (sv + (uint32_t)(p - s)) : 0u);
}
static void crt_wcslen(void) {
    const uint16_t* s = (const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0);
    uint32_t n = 0u;
    if (s) while (s[n]) n++;
    pe_cdecl_ret(n);
}
static void crt_atoi(void) {
    const char* s = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    pe_cdecl_ret(s ? (uint32_t)atoi(s) : 0u);
}
static void crt_strtol(void) {
    uint32_t sv = pe_arg32(0), endv = pe_arg32(1);
    int base = (int)pe_arg32(2);
    const char* s = (const char*)guest_to_host_checked(sv, 1u, 0);
    char* ep = NULL;
    long v = s ? strtol(s, &ep, base) : 0L;
    if (endv && s && ep) {
        uint32_t* out = (uint32_t*)guest_to_host_checked(endv, 4u, 1);
        if (out) *out = sv + (uint32_t)(ep - s);
    }
    pe_cdecl_ret((uint32_t)v);
}
static void crt_strtoul(void) {
    uint32_t sv = pe_arg32(0), endv = pe_arg32(1);
    int base = (int)pe_arg32(2);
    const char* s = (const char*)guest_to_host_checked(sv, 1u, 0);
    char* ep = NULL;
    unsigned long v = s ? strtoul(s, &ep, base) : 0UL;
    if (endv && s && ep) {
        uint32_t* out = (uint32_t*)guest_to_host_checked(endv, 4u, 1);
        if (out) *out = sv + (uint32_t)(ep - s);
    }
    pe_cdecl_ret((uint32_t)v);
}
static void crt_strtod(void) {
    uint32_t sv = pe_arg32(0), endv = pe_arg32(1);
    const char* s = (const char*)guest_to_host_checked(sv, 1u, 0);
    char* ep = NULL;
    double v = s ? strtod(s, &ep) : 0.0;
    if (endv && s && ep) {
        uint32_t* out = (uint32_t*)guest_to_host_checked(endv, 4u, 1);
        if (out) *out = sv + (uint32_t)(ep - s);
    }
    pe_cdecl_ret_f64(v);
}
static void crt_initterm(void) {
    uint32_t start = pe_arg32(0), end = pe_arg32(1);
    skyrecom_pe_exec_stdcall_t exec_fn = skyrecom_pe_dll_get_exec_callback();
    if (exec_fn && start < end) {
        for (uint32_t p = start; p < end; p += 4u) {
            const uint32_t* slot = (const uint32_t*)guest_to_host_checked(p, 4u, 0);
            if (slot && *slot != 0u) {
                uint32_t dummy = 0u;
                exec_fn(*slot, 0u, NULL, &dummy);
            }
        }
    }
    pe_cdecl_ret(0u);
}
static void crt_initterm_e(void) {
    uint32_t start = pe_arg32(0), end = pe_arg32(1);
    skyrecom_pe_exec_stdcall_t exec_fn = skyrecom_pe_dll_get_exec_callback();
    uint32_t rc = 0u;
    if (exec_fn && start < end) {
        for (uint32_t p = start; p < end; p += 4u) {
            const uint32_t* slot = (const uint32_t*)guest_to_host_checked(p, 4u, 0);
            if (slot && *slot != 0u) {
                exec_fn(*slot, 0u, NULL, &rc);
                if (rc != 0u) break;
            }
        }
    }
    pe_cdecl_ret(rc);
}
static void crt_noop_zero(void) { pe_cdecl_ret(0u); }
static void crt_onexit(void) { pe_cdecl_ret(pe_arg32(0)); }
static void crt_sin(void)   { pe_cdecl_ret_f64(sin(pe_arg_f64(0))); }
static void crt_cos(void)   { pe_cdecl_ret_f64(cos(pe_arg_f64(0))); }
static void crt_tan(void)   { pe_cdecl_ret_f64(tan(pe_arg_f64(0))); }
static void crt_asin(void)  { pe_cdecl_ret_f64(asin(pe_arg_f64(0))); }
static void crt_acos(void)  { pe_cdecl_ret_f64(acos(pe_arg_f64(0))); }
static void crt_atan(void)  { pe_cdecl_ret_f64(atan(pe_arg_f64(0))); }
static void crt_atan2(void) { pe_cdecl_ret_f64(atan2(pe_arg_f64(0), pe_arg_f64(2))); }
static void crt_sqrt(void)  { pe_cdecl_ret_f64(sqrt(pe_arg_f64(0))); }
static void crt_pow(void)   { pe_cdecl_ret_f64(pow(pe_arg_f64(0), pe_arg_f64(2))); }
static void crt_exp(void)   { pe_cdecl_ret_f64(exp(pe_arg_f64(0))); }
static void crt_log(void)   { pe_cdecl_ret_f64(log(pe_arg_f64(0))); }
static void crt_log10(void) { pe_cdecl_ret_f64(log10(pe_arg_f64(0))); }
static void crt_floor(void) { pe_cdecl_ret_f64(floor(pe_arg_f64(0))); }
static void crt_ceil(void)  { pe_cdecl_ret_f64(ceil(pe_arg_f64(0))); }
static void crt_fabs(void)  { pe_cdecl_ret_f64(fabs(pe_arg_f64(0))); }
static void crt_fmod(void)  { pe_cdecl_ret_f64(fmod(pe_arg_f64(0), pe_arg_f64(2))); }
static void crt_ftol2(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    int64_t v = (int64_t)ctx->st[ctx->fp_top & 7];
    ctx->fp_top = (ctx->fp_top + 1) & 7;
    SKYRECOM_REG_EAX(ctx) = (uint32_t)(uint64_t)v;
    SKYRECOM_REG_EDX(ctx) = (uint32_t)((uint64_t)v >> 32);
    SKYRECOM_REG_ESP(ctx) += 4u;
}
static uint32_t s_guest_errno_va = 0u;
static void crt_errno(void) {
    uint32_t va = __atomic_load_n(&s_guest_errno_va, __ATOMIC_ACQUIRE);
    if (va == 0u) {
        br_lock();
        va = s_guest_errno_va;
        if (va == 0u) {
            va = skyrecom_virtual_alloc(0u, 0x1000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
            __atomic_store_n(&s_guest_errno_va, va, __ATOMIC_RELEASE);
        }
        br_unlock();
    }
    pe_cdecl_ret(va);
}

/* ============================================================================
 * Extended KERNEL32 / SHLWAPI / ADVAPI32 / COMDLG32 / USER32 / D3DX9 / WSOCK32
 * Bridges Required by Official SKSE 1.7.3 & Real Plugins (NiOverride/CharGen/HDT)
 * ============================================================================ */
static uint32_t s_guest_cmdline_w_va = 0u;
static uint32_t s_rng_state = 0x9E3779B9u;

static void bridge_EncodePointer(void) {
    pe_stdcall_ret(skyrecom_encode_pointer(pe_arg32(0)), 4u);
}
static void bridge_DecodePointer(void) {
    pe_stdcall_ret(skyrecom_decode_pointer(pe_arg32(0)), 4u);
}
static void bridge_GetStartupInfoW(void) {
    uint32_t lp = pe_arg32(0);
    uint8_t* p = lp ? (uint8_t*)guest_to_host_checked(lp, 68u, 1) : NULL;
    if (p) {
        memset(p, 0, 68u);
        *(uint32_t*)p = 68u;
    }
    pe_stdcall_ret(0u, 4u);
}
static void bridge_GetCommandLineW(void) {
    uint32_t va = __atomic_load_n(&s_guest_cmdline_w_va, __ATOMIC_ACQUIRE);
    if (va == 0u) {
        br_lock();
        va = s_guest_cmdline_w_va;
        if (va == 0u) {
            va = skyrecom_virtual_alloc(0u, 0x1000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
            uint16_t* dst = va ? (uint16_t*)guest_to_host_checked(va, 64u, 1) : NULL;
            if (dst) ascii_to_w16("\"C:\\TESV.exe\"", dst, 32u);
            __atomic_store_n(&s_guest_cmdline_w_va, va, __ATOMIC_RELEASE);
        }
        br_unlock();
    }
    pe_stdcall_ret(va, 0u);
}
static void bridge_CreateEventW(void) {
    BOOL bManual = (pe_arg32(1) != 0u) ? TRUE : FALSE;
    BOOL bInit   = (pe_arg32(2) != 0u) ? TRUE : FALSE;
    uint32_t name_va = pe_arg32(3);
    char name_buf[256];
    const char* name = NULL;
    if (name_va != 0u) {
        w16_to_ascii((const uint16_t*)guest_to_host_checked(name_va, 2u, 0), name_buf, sizeof(name_buf));
        if (name_buf[0]) name = name_buf;
    }
    HANDLE h = skyrecom_create_event(bManual, bInit, name);
    pe_stdcall_ret((uint32_t)(uintptr_t)h, 16u);
}
static void bridge_CreateSemaphoreW(void) {
    LONG lInit = (LONG)pe_arg32(1);
    LONG lMax  = (LONG)pe_arg32(2);
    uint32_t name_va = pe_arg32(3);
    char name_buf[256];
    const char* name = NULL;
    if (name_va != 0u) {
        w16_to_ascii((const uint16_t*)guest_to_host_checked(name_va, 2u, 0), name_buf, sizeof(name_buf));
        if (name_buf[0]) name = name_buf;
    }
    HANDLE h = skyrecom_create_semaphore(lInit, lMax, name);
    pe_stdcall_ret((uint32_t)(uintptr_t)h, 16u);
}
static void bridge_WaitForSingleObjectEx(void) {
    HANDLE h = (HANDLE)(uintptr_t)pe_arg32(0);
    DWORD ms = (DWORD)pe_arg32(1);
    pe_stdcall_ret((uint32_t)skyrecom_wait_for_single_object(h, ms), 12u);
}
static void bridge_SignalObjectAndWait(void) {
    HANDLE hSig  = (HANDLE)(uintptr_t)pe_arg32(0);
    HANDLE hWait = (HANDLE)(uintptr_t)pe_arg32(1);
    DWORD ms     = (DWORD)pe_arg32(2);
    if (!skyrecom_set_event(hSig)) {
        if (!skyrecom_release_semaphore(hSig, 1, NULL)) {
            skyrecom_release_mutex(hSig);
        }
    }
    pe_stdcall_ret((uint32_t)skyrecom_wait_for_single_object(hWait, ms), 16u);
}
static void bridge_SwitchToThread(void) {
    skyrecom_cpu_yield();
    pe_stdcall_ret(1u, 0u);
}
static void bridge_AreFileApisANSI(void) { pe_stdcall_ret(1u, 0u); }
static void bridge_DuplicateHandle(void) {
    uint32_t hSrc = pe_arg32(1);
    uint32_t* lpDst = (uint32_t*)guest_to_host_checked(pe_arg32(3), 4u, 1);
    if (lpDst) *lpDst = hSrc;
    pe_stdcall_ret(lpDst ? 1u : 0u, 28u);
}
static void bridge_GetLogicalProcessorInformation(void) {
    uint32_t buf_va = pe_arg32(0);
    uint32_t* pLen  = (uint32_t*)guest_to_host_checked(pe_arg32(1), 4u, 1);
    if (!pLen) { skyrecom_set_last_error(87u); pe_stdcall_ret(0u, 8u); return; }
    if (buf_va == 0u || *pLen < 24u) {
        *pLen = 24u;
        skyrecom_set_last_error(122u); /* ERROR_INSUFFICIENT_BUFFER */
        pe_stdcall_ret(0u, 8u);
        return;
    }
    uint32_t* info = (uint32_t*)guest_to_host_checked(buf_va, 24u, 1);
    if (info) {
        memset(info, 0, 24u);
        info[0] = 0x0Fu; /* ProcessorMask = 4 cores */
        info[1] = 0u;    /* RelationProcessorCore */
    }
    *pLen = 24u;
    pe_stdcall_ret(1u, 8u);
}
static void bridge_GetNumaHighestNodeNumber(void) {
    uint32_t* pHigh = (uint32_t*)guest_to_host_checked(pe_arg32(0), 4u, 1);
    if (pHigh) *pHigh = 0u;
    pe_stdcall_ret(pHigh ? 1u : 0u, 4u);
}
/* Win7+ Processor Group & ConcRT (MSVC PPL / JContainers) APIs */
static void bridge_GetThreadGroupAffinity(void) {
    uint32_t ga_va = pe_arg32(1);
    uint8_t* ga = ga_va ? (uint8_t*)guest_to_host_checked(ga_va, 12u, 1) : NULL;
    if (!ga) { skyrecom_set_last_error(87u); pe_stdcall_ret(0u, 8u); return; }
    memset(ga, 0, 12u);
    *(uint32_t*)(ga + 0) = 0x0Fu; /* KAFFINITY Mask (4 logical cores matching GetSystemInfo) */
    *(uint16_t*)(ga + 4) = 0u;    /* WORD Group */
    pe_stdcall_ret(1u, 8u);
}
static void bridge_SetThreadGroupAffinity(void) {
    uint32_t new_va  = pe_arg32(1);
    uint32_t prev_va = pe_arg32(2);
    if (!new_va) { skyrecom_set_last_error(87u); pe_stdcall_ret(0u, 12u); return; }
    if (prev_va) {
        uint8_t* prev = (uint8_t*)guest_to_host_checked(prev_va, 12u, 1);
        if (prev) {
            memset(prev, 0, 12u);
            *(uint32_t*)(prev + 0) = 0x0Fu;
            *(uint16_t*)(prev + 4) = 0u;
        }
    }
    pe_stdcall_ret(1u, 12u);
}
static void bridge_GetCurrentProcessorNumberEx(void) {
    uint32_t pn_va = pe_arg32(0);
    uint8_t* pn = pn_va ? (uint8_t*)guest_to_host_checked(pn_va, 4u, 1) : NULL;
    if (pn) {
        *(uint16_t*)(pn + 0) = 0u; /* Group */
        pn[2] = 0u;                /* Number */
        pn[3] = 0u;                /* Reserved */
    }
    pe_stdcall_ret(0u, 4u);
}
static uint32_t write_lpi_ex_core(uint8_t* dst, uint32_t mask) {
    memset(dst, 0, 44u);
    *(uint32_t*)(dst + 0)  = 0u;   /* RelationProcessorCore */
    *(uint32_t*)(dst + 4)  = 44u;  /* Size */
    *(uint16_t*)(dst + 30) = 1u;   /* GroupCount */
    *(uint32_t*)(dst + 32) = mask; /* GROUP_AFFINITY.Mask */
    *(uint16_t*)(dst + 36) = 0u;   /* GROUP_AFFINITY.Group */
    return 44u;
}
static uint32_t write_lpi_ex_numa(uint8_t* dst) {
    memset(dst, 0, 44u);
    *(uint32_t*)(dst + 0)  = 1u;    /* RelationNumaNode */
    *(uint32_t*)(dst + 4)  = 44u;   /* Size */
    *(uint32_t*)(dst + 8)  = 0u;    /* NodeNumber */
    *(uint32_t*)(dst + 32) = 0x0Fu; /* GROUP_AFFINITY.Mask */
    *(uint16_t*)(dst + 36) = 0u;    /* GROUP_AFFINITY.Group */
    return 44u;
}
static uint32_t write_lpi_ex_cache(uint8_t* dst) {
    memset(dst, 0, 52u);
    *(uint32_t*)(dst + 0)  = 2u;     /* RelationCache */
    *(uint32_t*)(dst + 4)  = 52u;    /* Size */
    dst[8] = 1u;                     /* Level L1 */
    dst[9] = 8u;                     /* Associativity */
    *(uint16_t*)(dst + 10) = 64u;    /* LineSize */
    *(uint32_t*)(dst + 12) = 32768u; /* CacheSize */
    *(uint32_t*)(dst + 16) = 0u;     /* CacheUnified */
    *(uint32_t*)(dst + 40) = 0x0Fu;  /* GROUP_AFFINITY.Mask */
    *(uint16_t*)(dst + 44) = 0u;     /* GROUP_AFFINITY.Group */
    return 52u;
}
static uint32_t write_lpi_ex_pkg(uint8_t* dst) {
    memset(dst, 0, 44u);
    *(uint32_t*)(dst + 0)  = 3u;    /* RelationProcessorPackage */
    *(uint32_t*)(dst + 4)  = 44u;   /* Size */
    *(uint16_t*)(dst + 30) = 1u;    /* GroupCount */
    *(uint32_t*)(dst + 32) = 0x0Fu; /* GROUP_AFFINITY.Mask */
    *(uint16_t*)(dst + 36) = 0u;    /* GROUP_AFFINITY.Group */
    return 44u;
}
static uint32_t write_lpi_ex_group(uint8_t* dst) {
    memset(dst, 0, 76u);
    *(uint32_t*)(dst + 0)  = 4u;    /* RelationGroup */
    *(uint32_t*)(dst + 4)  = 76u;   /* Size (32 + sizeof(PROCESSOR_GROUP_INFO)=44 on x86-32) */
    *(uint16_t*)(dst + 8)  = 1u;    /* MaximumGroupCount */
    *(uint16_t*)(dst + 10) = 1u;    /* ActiveGroupCount */
    dst[32] = 4u;                   /* GroupInfo[0].MaximumProcessorCount */
    dst[33] = 4u;                   /* GroupInfo[0].ActiveProcessorCount */
    *(uint32_t*)(dst + 72) = 0x0Fu; /* GroupInfo[0].ActiveProcessorMask */
    return 76u;
}
static void bridge_GetLogicalProcessorInformationEx(void) {
    uint32_t rel    = pe_arg32(0);
    uint32_t buf_va = pe_arg32(1);
    uint32_t* pLen  = (uint32_t*)guest_to_host_checked(pe_arg32(2), 4u, 1);
    if (!pLen) { skyrecom_set_last_error(87u); pe_stdcall_ret(0u, 12u); return; }
    uint32_t need = 0u;
    switch (rel) {
        case 0u:      need = 4u * 44u; break;                    /* RelationProcessorCore */
        case 1u:      need = 44u; break;                         /* RelationNumaNode */
        case 2u:      need = 52u; break;                         /* RelationCache */
        case 3u:      need = 44u; break;                         /* RelationProcessorPackage */
        case 4u:      need = 76u; break;                         /* RelationGroup */
        case 0xFFFFu: need = 4u * 44u + 44u + 44u + 76u; break;  /* RelationAll */
        default:
            *pLen = 0u;
            skyrecom_set_last_error(87u);
            pe_stdcall_ret(0u, 12u);
            return;
    }
    if (buf_va == 0u || *pLen < need) {
        *pLen = need;
        skyrecom_set_last_error(122u); /* ERROR_INSUFFICIENT_BUFFER */
        pe_stdcall_ret(0u, 12u);
        return;
    }
    uint8_t* dst = (uint8_t*)guest_to_host_checked(buf_va, need, 1);
    if (!dst) { skyrecom_set_last_error(87u); pe_stdcall_ret(0u, 12u); return; }
    uint32_t off = 0u;
    if (rel == 0u || rel == 0xFFFFu) {
        for (uint32_t c = 0u; c < 4u; ++c) off += write_lpi_ex_core(dst + off, 1u << c);
    }
    if (rel == 1u || rel == 0xFFFFu) off += write_lpi_ex_numa(dst + off);
    if (rel == 2u)                   off += write_lpi_ex_cache(dst + off);
    if (rel == 3u || rel == 0xFFFFu) off += write_lpi_ex_pkg(dst + off);
    if (rel == 4u || rel == 0xFFFFu) off += write_lpi_ex_group(dst + off);
    *pLen = off;
    pe_stdcall_ret(1u, 12u);
}
static void bridge_GetActiveProcessorGroupCount(void)  { pe_stdcall_ret(1u, 0u); }
static void bridge_GetMaximumProcessorGroupCount(void) { pe_stdcall_ret(1u, 0u); }
static void bridge_GetActiveProcessorCount(void)       { pe_stdcall_ret(4u, 4u); }
static void bridge_GetMaximumProcessorCount(void)      { pe_stdcall_ret(4u, 4u); }
static void bridge_FlushProcessWriteBuffers(void) {
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    pe_stdcall_ret(0u, 0u);
}
static void bridge_SetThreadStackGuarantee(void) {
    uint32_t* pSize = (uint32_t*)guest_to_host_checked(pe_arg32(0), 4u, 1);
    if (!pSize) { skyrecom_set_last_error(87u); pe_stdcall_ret(0u, 4u); return; }
    if (*pSize == 0u) *pSize = 0x4000u;
    pe_stdcall_ret(1u, 4u);
}
static void bridge_CreateEventExW(void) {
    uint32_t name_va = pe_arg32(1);
    uint32_t flags   = pe_arg32(2);
    BOOL bManual = (flags & 1u) ? TRUE : FALSE; /* CREATE_EVENT_MANUAL_RESET */
    BOOL bInit   = (flags & 2u) ? TRUE : FALSE; /* CREATE_EVENT_INITIAL_SET */
    char name_buf[256];
    const char* name = NULL;
    if (name_va != 0u) {
        w16_to_ascii((const uint16_t*)guest_to_host_checked(name_va, 2u, 0), name_buf, sizeof(name_buf));
        if (name_buf[0]) name = name_buf;
    }
    HANDLE h = skyrecom_create_event(bManual, bInit, name);
    pe_stdcall_ret((uint32_t)(uintptr_t)h, 16u);
}
static void bridge_CreateSemaphoreExW(void) {
    LONG lInit = (LONG)pe_arg32(1);
    LONG lMax  = (LONG)pe_arg32(2);
    uint32_t name_va = pe_arg32(3);
    char name_buf[256];
    const char* name = NULL;
    if (name_va != 0u) {
        w16_to_ascii((const uint16_t*)guest_to_host_checked(name_va, 2u, 0), name_buf, sizeof(name_buf));
        if (name_buf[0]) name = name_buf;
    }
    HANDLE h = skyrecom_create_semaphore(lInit, lMax, name);
    pe_stdcall_ret((uint32_t)(uintptr_t)h, 24u);
}
/* ADVAPI32 ETW tracing bridges (required by VS2013 ConcRT Etw init in JContainers.dll) */
static void bridge_RegisterTraceGuidsW(void) {
    uint32_t hreg_va = pe_arg32(7);
    uint64_t* ph = hreg_va ? (uint64_t*)guest_to_host_checked(hreg_va, 8u, 1) : NULL;
    if (ph) *ph = 0x000000007700E701ull;
    pe_stdcall_ret(0u /* ERROR_SUCCESS */, 32u);
}
static void bridge_UnregisterTraceGuids(void) {
    pe_stdcall_ret(0u /* ERROR_SUCCESS */, 8u); /* TRACEHANDLE is 64-bit (8 bytes) */
}
static void bridge_TraceEvent(void) {
    pe_stdcall_ret(0u /* ERROR_SUCCESS */, 12u); /* TRACEHANDLE (8) + PEVENT_TRACE_HEADER (4) */
}
static void bridge_GetTraceLoggerHandle(void) {
    SKYRECOM_REG_EDX(skyrecom_cpu_ctx()) = 0u;
    pe_stdcall_ret(0u, 4u); /* returns 64-bit TRACEHANDLE in EDX:EAX */
}
static void bridge_GetTraceEnableLevel(void) {
    pe_stdcall_ret(0u, 8u); /* TRACEHANDLE (8 bytes) -> UCHAR 0 */
}
static void bridge_GetTraceEnableFlags(void) {
    pe_stdcall_ret(0u, 8u); /* TRACEHANDLE (8 bytes) -> ULONG 0 */
}
/* Win7+ Threadpool Timer/Wait bridges (required by MSVC ConcRT scheduler on OS >= Win7) */
static uint32_t s_tp_handle_seq = 1u;
static void bridge_CreateThreadpoolTimer(void) {
    uint32_t id = __atomic_fetch_add(&s_tp_handle_seq, 1u, __ATOMIC_RELAXED) & 0xFFFFu;
    if (id == 0u) id = 1u;
    pe_stdcall_ret(0x77002000u | id, 12u);
}
static void bridge_SetThreadpoolTimer(void)              { pe_stdcall_ret(0u, 16u); }
static void bridge_WaitForThreadpoolTimerCallbacks(void) { pe_stdcall_ret(0u, 8u); }
static void bridge_CloseThreadpoolTimer(void)            { pe_stdcall_ret(0u, 4u); }
static void bridge_CreateThreadpoolWait(void) {
    uint32_t id = __atomic_fetch_add(&s_tp_handle_seq, 1u, __ATOMIC_RELAXED) & 0xFFFFu;
    if (id == 0u) id = 1u;
    pe_stdcall_ret(0x77003000u | id, 12u);
}
static void bridge_SetThreadpoolWait(void)               { pe_stdcall_ret(0u, 12u); }
static void bridge_WaitForThreadpoolWaitCallbacks(void)  { pe_stdcall_ret(0u, 8u); }
static void bridge_CloseThreadpoolWait(void)             { pe_stdcall_ret(0u, 4u); }
static void bridge_FreeLibraryWhenCallbackReturns(void)  { pe_stdcall_ret(0u, 8u); }
static void bridge_GetThreadTimes(void) {
    for (uint32_t i = 1u; i <= 4u; ++i) {
        uint32_t va = pe_arg32(i);
        void* p = va ? guest_to_host_checked(va, 8u, 1) : NULL;
        if (p) memset(p, 0, 8u);
    }
    pe_stdcall_ret(1u, 20u);
}
static void bridge_FreeLibraryAndExitThread(void) {
    uint32_t hMod = pe_arg32(0);
    if (hMod) skyrecom_pe_dll_free(hMod);
    pe_stdcall_ret(0u, 8u);
}
static void bridge_ReadConsoleW(void) {
    uint32_t* pRead = (uint32_t*)guest_to_host_checked(pe_arg32(3), 4u, 1);
    if (pRead) *pRead = 0u;
    pe_stdcall_ret(0u, 20u);
}
static void bridge_EnumSystemLocalesW(void) { pe_stdcall_ret(1u, 8u); }
static void bridge_GetDateFormatW(void) {
    uint32_t dst_va = pe_arg32(4);
    uint32_t cch    = pe_arg32(5);
    const char* s = "2026-01-01";
    uint32_t need = (uint32_t)strlen(s) + 1u;
    if (cch == 0u || dst_va == 0u) { pe_stdcall_ret(need, 24u); return; }
    uint16_t* dst = (uint16_t*)guest_to_host_checked(dst_va, cch * 2u, 1);
    if (!dst || cch < need) { skyrecom_set_last_error(122u); pe_stdcall_ret(0u, 24u); return; }
    ascii_to_w16(s, dst, cch);
    pe_stdcall_ret(need, 24u);
}
static void bridge_GetTimeFormatW(void) {
    uint32_t dst_va = pe_arg32(4);
    uint32_t cch    = pe_arg32(5);
    const char* s = "12:00:00";
    uint32_t need = (uint32_t)strlen(s) + 1u;
    if (cch == 0u || dst_va == 0u) { pe_stdcall_ret(need, 24u); return; }
    uint16_t* dst = (uint16_t*)guest_to_host_checked(dst_va, cch * 2u, 1);
    if (!dst || cch < need) { skyrecom_set_last_error(122u); pe_stdcall_ret(0u, 24u); return; }
    ascii_to_w16(s, dst, cch);
    pe_stdcall_ret(need, 24u);
}

/* Win32 32-bit SLIST_HEADER (8 bytes: uint32_t NextVa; uint16_t Depth; uint16_t Sequence) */
static void bridge_InitializeSListHead(void) {
    uint8_t* hdr = (uint8_t*)guest_to_host_checked(pe_arg32(0), 8u, 1);
    if (hdr) memset(hdr, 0, 8u);
    pe_stdcall_ret(0u, 4u);
}
static void bridge_InterlockedPushEntrySList(void) {
    uint32_t hdr_va = pe_arg32(0), ent_va = pe_arg32(1);
    uint32_t prev = 0u;
    br_lock();
    uint32_t* hdr = (uint32_t*)guest_to_host_checked(hdr_va, 8u, 1);
    uint32_t* ent = (uint32_t*)guest_to_host_checked(ent_va, 4u, 1);
    if (hdr && ent) {
        prev   = hdr[0];
        ent[0] = prev;
        hdr[0] = ent_va;
        uint16_t* meta = (uint16_t*)(hdr + 1);
        meta[0]++; /* Depth */
        meta[1]++; /* Sequence */
    }
    br_unlock();
    pe_stdcall_ret(prev, 8u);
}
static void bridge_InterlockedPopEntrySList(void) {
    uint32_t hdr_va = pe_arg32(0);
    uint32_t item = 0u;
    br_lock();
    uint32_t* hdr = (uint32_t*)guest_to_host_checked(hdr_va, 8u, 1);
    if (hdr && hdr[0] != 0u) {
        item = hdr[0];
        uint32_t* ent = (uint32_t*)guest_to_host_checked(item, 4u, 0);
        hdr[0] = ent ? ent[0] : 0u;
        uint16_t* meta = (uint16_t*)(hdr + 1);
        if (meta[0] > 0u) meta[0]--;
        meta[1]++;
    }
    br_unlock();
    pe_stdcall_ret(item, 4u);
}
static void bridge_InterlockedFlushSList(void) {
    uint32_t hdr_va = pe_arg32(0);
    uint32_t first = 0u;
    br_lock();
    uint32_t* hdr = (uint32_t*)guest_to_host_checked(hdr_va, 8u, 1);
    if (hdr) {
        first  = hdr[0];
        hdr[0] = 0u;
        uint16_t* meta = (uint16_t*)(hdr + 1);
        meta[0] = 0u;
        meta[1]++;
    }
    br_unlock();
    pe_stdcall_ret(first, 4u);
}
static void bridge_QueryDepthSList(void) {
    uint16_t depth = 0u;
    br_lock();
    const uint32_t* hdr = (const uint32_t*)guest_to_host_checked(pe_arg32(0), 8u, 0);
    if (hdr) depth = ((const uint16_t*)(hdr + 1))[0];
    br_unlock();
    pe_stdcall_ret((uint32_t)depth, 4u);
}

/* TimerQueue / RegisterWait / ThreadContext / RtlUnwind */
static void bridge_CreateTimerQueue(void) { pe_stdcall_ret(0x77001001u, 0u); }
static void bridge_CreateTimerQueueTimer(void) {
    uint32_t* ph = (uint32_t*)guest_to_host_checked(pe_arg32(0), 4u, 1);
    if (ph) *ph = 0x77001002u;
    pe_stdcall_ret(1u, 28u);
}
static void bridge_ChangeTimerQueueTimer(void) { pe_stdcall_ret(1u, 16u); }
static void bridge_DeleteTimerQueueTimer(void) { pe_stdcall_ret(1u, 12u); }
static void bridge_RegisterWaitForSingleObject(void) {
    uint32_t* ph = (uint32_t*)guest_to_host_checked(pe_arg32(0), 4u, 1);
    if (ph) *ph = 0x77001003u;
    pe_stdcall_ret(1u, 24u);
}
static void bridge_UnregisterWait(void)   { pe_stdcall_ret(1u, 4u); }
static void bridge_UnregisterWaitEx(void) { pe_stdcall_ret(1u, 8u); }
static void bridge_GetThreadContext(void) { skyrecom_set_last_error(5u); pe_stdcall_ret(0u, 8u); }
static void bridge_SetThreadContext(void) { skyrecom_set_last_error(5u); pe_stdcall_ret(0u, 8u); }
static void bridge_RtlUnwind(void) {
    uint32_t target_frame = pe_arg32(0);
    uint32_t target_ip    = pe_arg32(1);
    uint32_t exrec_va     = pe_arg32(2);
    uint32_t ret_val      = pe_arg32(3);
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    const uint32_t* p_ret = (const uint32_t*)guest_to_host_checked(SKYRECOM_REG_ESP(ctx), 4u, 0);
    uint32_t caller_ret = p_ret ? *p_ret : 0u;
    skyrecom_x86_vm_seh_unwind(target_frame, target_ip, exrec_va, ret_val, caller_ret);
    pe_stdcall_ret(ret_val, 16u);
}

/* SHLWAPI.dll path helpers */
static void bridge_PathCombineA(void) {
    uint32_t dst_va = pe_arg32(0);
    char* dst = (char*)guest_to_host_checked(dst_va, 260u, 1);
    const char* dir  = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    const char* file = (const char*)guest_to_host_checked(pe_arg32(2), 1u, 0);
    if (!dst) { pe_stdcall_ret(0u, 12u); return; }
    if (!dir && !file) { dst[0] = '\0'; pe_stdcall_ret(0u, 12u); return; }
    if (!dir || !*dir) {
        snprintf(dst, 260u, "%s", file ? file : "");
    } else if (!file || !*file) {
        snprintf(dst, 260u, "%s", dir);
    } else if ((file[0] && file[1] == ':') || file[0] == '\\' || file[0] == '/') {
        snprintf(dst, 260u, "%s", file);
    } else {
        size_t dl = strlen(dir);
        int has_sep = (dl > 0u && (dir[dl - 1u] == '\\' || dir[dl - 1u] == '/'));
        snprintf(dst, 260u, "%s%s%s", dir, has_sep ? "" : "\\", file);
    }
    pe_stdcall_ret(dst_va, 12u);
}
static void bridge_PathAppendA(void) {
    uint32_t dst_va = pe_arg32(0);
    char* dst = (char*)guest_to_host_checked(dst_va, 260u, 1);
    const char* more = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    if (!dst || !more) { pe_stdcall_ret(0u, 8u); return; }
    char tmp[260];
    snprintf(tmp, sizeof(tmp), "%s", dst);
    while (*more == '\\' || *more == '/') more++;
    size_t tl = strlen(tmp);
    int has_sep = (tl > 0u && (tmp[tl - 1u] == '\\' || tmp[tl - 1u] == '/'));
    snprintf(dst, 260u, "%s%s%s", tmp, (tl > 0u && !has_sep) ? "\\" : "", more);
    pe_stdcall_ret(1u, 8u);
}
static void bridge_PathRemoveFileSpecA(void) {
    char* p = (char*)guest_to_host_checked(pe_arg32(0), 1u, 1);
    if (!p) { pe_stdcall_ret(0u, 4u); return; }
    char* last = NULL;
    for (char* q = p; *q; ++q) {
        if (*q == '\\' || *q == '/') last = q;
    }
    if (!last) {
        if (p[0]) { p[0] = '\0'; pe_stdcall_ret(1u, 4u); }
        else      { pe_stdcall_ret(0u, 4u); }
        return;
    }
    if (last == p + 2 && p[1] == ':') last[1] = '\0';
    else *last = '\0';
    pe_stdcall_ret(1u, 4u);
}

/* ADVAPI32.dll!SystemFunction036 (RtlGenRandom) */
static void bridge_SystemFunction036(void) {
    uint32_t buf_va = pe_arg32(0);
    uint32_t len    = pe_arg32(1);
    uint8_t* dst = (len && buf_va) ? (uint8_t*)guest_to_host_checked(buf_va, len, 1) : NULL;
    if (!dst) { pe_stdcall_ret(0u, 8u); return; }
    uint32_t x = __atomic_fetch_add(&s_rng_state, 0x9E3779B9u, __ATOMIC_RELAXED) ^ (uint32_t)time(NULL);
    for (uint32_t i = 0u; i < len; ++i) {
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        dst[i] = (uint8_t)(x & 0xFFu);
    }
    pe_stdcall_ret(1u, 8u);
}

/* COMDLG32.dll & USER32.dll stubs */
static void bridge_GetOpenFileNameA(void)   { pe_stdcall_ret(0u, 4u); }
static void bridge_GetSaveFileNameA(void)   { pe_stdcall_ret(0u, 4u); }
static void bridge_SetWindowsHookExW(void)  { pe_stdcall_ret(0u, 16u); }

/* ============================================================================
 * SKSE Plugin Compatibility Expansion (FISS, MinimalHUD, CobbBugFixes,
 * LoadGameFix, havok_fix — lock-free, zero-allocation real Win32 semantics)
 * ============================================================================ */

/* KERNEL32.dll!HeapValidate(HANDLE hHeap, DWORD dwFlags, LPCVOID lpMem) */
static void bridge_HeapValidate(void) {
    uint32_t hHeap = pe_arg32(0);
    uint32_t lpMem = pe_arg32(2);
    if (hHeap == 0u) { pe_stdcall_ret(0u, 12u); return; }
    if (lpMem != 0u && !skyrecom_memory_is_readable(lpMem, 1u)) {
        pe_stdcall_ret(0u, 12u);
        return;
    }
    pe_stdcall_ret(1u, 12u);
}

/* KERNEL32.dll!HeapQueryInformation(hHeap, infoClass, buf, bufLen, outLen) */
static void bridge_HeapQueryInformation(void) {
    uint32_t hHeap     = pe_arg32(0);
    uint32_t infoClass = pe_arg32(1);
    uint32_t buf_va    = pe_arg32(2);
    uint32_t buf_len   = pe_arg32(3);
    uint32_t retlen_va = pe_arg32(4);
    if (hHeap == 0u) { pe_stdcall_ret(0u, 20u); return; }
    if (retlen_va) {
        uint32_t* rl = (uint32_t*)guest_to_host_checked(retlen_va, 4u, 1);
        if (rl) *rl = 4u;
    }
    if (infoClass == 0u /* HeapCompatibilityInformation */) {
        if (buf_va && buf_len >= 4u) {
            uint32_t* out = (uint32_t*)guest_to_host_checked(buf_va, 4u, 1);
            if (!out) { pe_stdcall_ret(0u, 20u); return; }
            *out = 2u; /* Low-Fragmentation Heap */
            pe_stdcall_ret(1u, 20u);
            return;
        }
        pe_stdcall_ret(0u, 20u);
        return;
    }
    if (buf_va && buf_len >= 4u) {
        uint32_t* out = (uint32_t*)guest_to_host_checked(buf_va, 4u, 1);
        if (out) *out = 0u;
    }
    pe_stdcall_ret(1u, 20u);
}

/* KERNEL32.dll!SetConsoleCtrlHandler(PHANDLER_ROUTINE, BOOL) */
static void bridge_SetConsoleCtrlHandler(void) {
    pe_stdcall_ret(1u, 8u);
}

/* KERNEL32.dll!FatalAppExitA / FatalAppExitW (void __stdcall, 2 args) */
static void bridge_FatalAppExitA(void) {
    const char* msg = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    fprintf(stderr, "[SKYRECOM:KERNEL32] FatalAppExitA: %s\n", msg ? msg : "(null)");
    fflush(stderr);
    pe_stdcall_ret(0u, 8u);
}
static void bridge_FatalAppExitW(void) {
    char msg[256];
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(1), 2u, 0), msg, sizeof(msg));
    fprintf(stderr, "[SKYRECOM:KERNEL32] FatalAppExitW: %s\n", msg[0] ? msg : "(null)");
    fflush(stderr);
    pe_stdcall_ret(0u, 8u);
}

/* KERNEL32.dll!SetProcessAffinityMask(HANDLE hProcess, DWORD_PTR dwMask) */
static void bridge_SetProcessAffinityMask(void) {
    /* Accept cleanly without disturbing our tuned ARM64 big.LITTLE core pinning */
    pe_stdcall_ret(1u, 8u);
}

/* KERNEL32.dll!IsBadReadPtr / IsBadWritePtr / IsBadCodePtr / IsBadStringPtrA/W */
static void bridge_IsBadReadPtr(void) {
    uint32_t lp  = pe_arg32(0);
    uint32_t ucb = pe_arg32(1);
    if (ucb == 0u) { pe_stdcall_ret(0u, 8u); return; }
    uint32_t bad = (lp == 0u || !skyrecom_memory_is_readable(lp, ucb)) ? 1u : 0u;
    pe_stdcall_ret(bad, 8u);
}
static void bridge_IsBadWritePtr(void) {
    uint32_t lp  = pe_arg32(0);
    uint32_t ucb = pe_arg32(1);
    if (ucb == 0u) { pe_stdcall_ret(0u, 8u); return; }
    uint32_t bad = (lp == 0u || !skyrecom_memory_is_writable(lp, ucb)) ? 1u : 0u;
    pe_stdcall_ret(bad, 8u);
}
static void bridge_IsBadCodePtr(void) {
    uint32_t lp = pe_arg32(0);
    uint32_t bad = (lp == 0u || !skyrecom_memory_is_readable(lp, 1u)) ? 1u : 0u;
    pe_stdcall_ret(bad, 4u);
}
static void bridge_IsBadStringPtrA(void) {
    uint32_t lp  = pe_arg32(0);
    uint32_t max = pe_arg32(1);
    if (max == 0u) { pe_stdcall_ret(0u, 8u); return; }
    if (lp == 0u)  { pe_stdcall_ret(1u, 8u); return; }
    uint32_t lim = (max > 65536u) ? 65536u : max;
    for (uint32_t i = 0u; i < lim; ) {
        uint32_t va = lp + i;
        uint32_t page_rem = 4096u - (va & 4095u);
        uint32_t chunk = (lim - i < page_rem) ? (lim - i) : page_rem;
        const char* p = (const char*)guest_to_host_checked(va, chunk, 0);
        if (!p) { pe_stdcall_ret(1u, 8u); return; }
        if (memchr(p, 0, chunk) != NULL) { pe_stdcall_ret(0u, 8u); return; }
        i += chunk;
    }
    pe_stdcall_ret(0u, 8u);
}
static void bridge_IsBadStringPtrW(void) {
    uint32_t lp  = pe_arg32(0);
    uint32_t max = pe_arg32(1);
    if (max == 0u) { pe_stdcall_ret(0u, 8u); return; }
    if (lp == 0u)  { pe_stdcall_ret(1u, 8u); return; }
    uint32_t lim = (max > 32768u) ? 32768u : max;
    for (uint32_t i = 0u; i < lim; ++i) {
        const uint16_t* p = (const uint16_t*)guest_to_host_checked(lp + i * 2u, 2u, 0);
        if (!p) { pe_stdcall_ret(1u, 8u); return; }
        if (*p == 0u) { pe_stdcall_ret(0u, 8u); return; }
    }
    pe_stdcall_ret(0u, 8u);
}

/* KERNEL32.dll!MoveFileExA & ReplaceFileA / ReplaceFileW */
static void bridge_MoveFileExA(void) {
    const char* src = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    const char* dst = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    if (!src || !dst) { pe_stdcall_ret(0u, 12u); return; }
    pe_stdcall_ret(skyrecom_move_file_a(src, dst) ? 1u : 0u, 12u);
}
static void bridge_ReplaceFileA(void) {
    const char* replaced    = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    const char* replacement = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    const char* backup      = pe_arg32(2) ? (const char*)guest_to_host_checked(pe_arg32(2), 1u, 0) : NULL;
    if (!replaced || !replacement) { pe_stdcall_ret(0u, 24u); return; }
    if (backup && backup[0]) {
        skyrecom_copy_file_a(replaced, backup, 0);
    }
    pe_stdcall_ret(skyrecom_move_file_a(replacement, replaced) ? 1u : 0u, 24u);
}
static void bridge_ReplaceFileW(void) {
    char replaced[512], replacement[512], backup[512];
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0), replaced, sizeof(replaced));
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(1), 2u, 0), replacement, sizeof(replacement));
    backup[0] = '\0';
    if (pe_arg32(2)) {
        w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(2), 2u, 0), backup, sizeof(backup));
    }
    if (!replaced[0] || !replacement[0]) { pe_stdcall_ret(0u, 24u); return; }
    if (backup[0]) {
        skyrecom_copy_file_a(replaced, backup, 0);
    }
    pe_stdcall_ret(skyrecom_move_file_a(replacement, replaced) ? 1u : 0u, 24u);
}

/* KERNEL32.dll!OpenProcess / WriteProcessMemory / ReadProcessMemory (self-process patching) */
static void bridge_OpenProcess(void) {
    uint32_t pid = pe_arg32(2);
    /* Current Skyrim guest PID is 0x1337 (matches win32_imports.c GetCurrentProcessId) */
    uint32_t h = (pid == 0x1337u) ? 0xFFFFFFFFu : 0u;
    pe_stdcall_ret(h, 12u);
}
static void bridge_WriteProcessMemory(void) {
    uint32_t hProc    = pe_arg32(0);
    uint32_t base_va  = pe_arg32(1);
    uint32_t src_va   = pe_arg32(2);
    uint32_t n_size   = pe_arg32(3);
    uint32_t out_va   = pe_arg32(4);
    uint32_t* out_cnt = out_va ? (uint32_t*)guest_to_host_checked(out_va, 4u, 1) : NULL;
    if (out_cnt) *out_cnt = 0u;
    if (hProc != 0xFFFFFFFFu || !base_va || !src_va) { pe_stdcall_ret(0u, 20u); return; }
    if (n_size == 0u) { pe_stdcall_ret(1u, 20u); return; }
    const void* src = guest_to_host_checked(src_va, n_size, 0);
    if (!src) { pe_stdcall_ret(0u, 20u); return; }
    DWORD old_prot = 0u;
    int changed_prot = 0;
    void* dst = guest_to_host_checked(base_va, n_size, 1);
    if (!dst) {
        if (skyrecom_virtual_protect(base_va, n_size, 0x40u /* PAGE_EXECUTE_READWRITE */, &old_prot)) {
            changed_prot = 1;
            dst = guest_to_host_checked(base_va, n_size, 1);
        }
    }
    if (!dst) { pe_stdcall_ret(0u, 20u); return; }
    memcpy(dst, src, n_size);
    if (changed_prot) {
        DWORD dummy = 0u;
        skyrecom_virtual_protect(base_va, n_size, old_prot ? old_prot : 0x20u, &dummy);
    }
    if (base_va >= 0x00401000u && base_va < 0x01200000u) {
        skyrecom_text_patch_rescan_all_dirty();
    }
    if (out_cnt) *out_cnt = n_size;
    pe_stdcall_ret(1u, 20u);
}
static void bridge_ReadProcessMemory(void) {
    uint32_t hProc    = pe_arg32(0);
    uint32_t base_va  = pe_arg32(1);
    uint32_t dst_va   = pe_arg32(2);
    uint32_t n_size   = pe_arg32(3);
    uint32_t out_va   = pe_arg32(4);
    uint32_t* out_cnt = out_va ? (uint32_t*)guest_to_host_checked(out_va, 4u, 1) : NULL;
    if (out_cnt) *out_cnt = 0u;
    if (hProc != 0xFFFFFFFFu || !base_va || !dst_va) { pe_stdcall_ret(0u, 20u); return; }
    if (n_size == 0u) { pe_stdcall_ret(1u, 20u); return; }
    const void* src = guest_to_host_checked(base_va, n_size, 0);
    void* dst       = guest_to_host_checked(dst_va, n_size, 1);
    if (!src || !dst) { pe_stdcall_ret(0u, 20u); return; }
    memcpy(dst, src, n_size);
    if (out_cnt) *out_cnt = n_size;
    pe_stdcall_ret(1u, 20u);
}

/* USER32.dll!MapVirtualKeyExA / MapVirtualKeyExW / MapVirtualKeyW / ToAsciiEx / ToAscii */
static uint32_t pe_vsc_to_vk_us(uint32_t sc) {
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
    if (sc == 0xC8u) return 0x26u;
    if (sc == 0xD0u) return 0x28u;
    if (sc == 0xCBu) return 0x25u;
    if (sc == 0xCDu) return 0x27u;
    if (sc == 0xD3u) return 0x2Eu;
    if (sc == 0xC7u) return 0x24u;
    if (sc == 0xCFu) return 0x23u;
    if (sc == 0x9Cu) return 0x0Du;
    uint32_t base = sc & 0x7Fu;
    return (base < 128u) ? (uint32_t)k_vsc_to_vk[base] : 0u;
}
static uint32_t pe_map_virtual_key_impl(uint32_t code, uint32_t type) {
    if (type == 0u /* MAPVK_VK_TO_VSC */ || type == 4u) {
        for (uint32_t sc = 1u; sc < 0x59u; ++sc) {
            if (pe_vsc_to_vk_us(sc) == code) return sc;
        }
        return 0u;
    }
    if (type == 1u /* MAPVK_VSC_TO_VK */ || type == 3u /* MAPVK_VSC_TO_VK_EX */) {
        return pe_vsc_to_vk_us(code);
    }
    if (type == 2u /* MAPVK_VK_TO_CHAR */) {
        if ((code >= 'A' && code <= 'Z') || (code >= '0' && code <= '9') || code == ' ') return code;
        switch (code) {
            case 0x0Du: return '\r';
            case 0x08u: return '\b';
            case 0x09u: return '\t';
            case 0xBDu: return '-';
            case 0xBBu: return '=';
            case 0xBCu: return ',';
            case 0xBEu: return '.';
            case 0xBFu: return '/';
            case 0xBAu: return ';';
            case 0xDEu: return '\'';
            case 0xDBu: return '[';
            case 0xDDu: return ']';
            case 0xDCu: return '\\';
            case 0xC0u: return '`';
            default:    return 0u;
        }
    }
    return 0u;
}
static void bridge_MapVirtualKeyW(void) {
    pe_stdcall_ret(pe_map_virtual_key_impl(pe_arg32(0), pe_arg32(1)), 8u);
}
static void bridge_MapVirtualKeyExA(void) {
    pe_stdcall_ret(pe_map_virtual_key_impl(pe_arg32(0), pe_arg32(1)), 12u);
}
static void bridge_MapVirtualKeyExW(void) {
    pe_stdcall_ret(pe_map_virtual_key_impl(pe_arg32(0), pe_arg32(1)), 12u);
}
static uint32_t pe_to_ascii_impl(uint32_t vk, uint32_t sc, uint32_t kstate_va, uint32_t lpchar_va) {
    uint16_t* out_ch = lpchar_va ? (uint16_t*)guest_to_host_checked(lpchar_va, 2u, 1) : NULL;
    if (!out_ch) return 0u;
    const uint8_t* ks = kstate_va ? (const uint8_t*)guest_to_host_checked(kstate_va, 256u, 0) : NULL;
    if (vk == 0u && sc != 0u) vk = pe_vsc_to_vk_us(sc);
    int shift = (ks && ((ks[0x10] & 0x80u) || (ks[0xA0] & 0x80u) || (ks[0xA1] & 0x80u))) ? 1 : 0;
    int caps  = (ks && (ks[0x14] & 0x01u)) ? 1 : 0;
    unsigned char ch = 0u;
    if (vk >= 'A' && vk <= 'Z') {
        ch = (unsigned char)((shift ^ caps) ? vk : (vk + ('a' - 'A')));
    } else if (vk >= '0' && vk <= '9') {
        static const char k_sh[10] = { ')', '!', '@', '#', '$', '%', '^', '&', '*', '(' };
        ch = (unsigned char)(shift ? k_sh[vk - '0'] : (char)vk);
    } else {
        switch (vk) {
            case ' ':   ch = ' '; break;
            case 0x0Du: ch = '\r'; break;
            case 0x08u: ch = '\b'; break;
            case 0x09u: ch = '\t'; break;
            case 0xBDu: ch = (unsigned char)(shift ? '_' : '-'); break;
            case 0xBBu: ch = (unsigned char)(shift ? '+' : '='); break;
            case 0xDBu: ch = (unsigned char)(shift ? '{' : '['); break;
            case 0xDDu: ch = (unsigned char)(shift ? '}' : ']'); break;
            case 0xDCu: ch = (unsigned char)(shift ? '|' : '\\'); break;
            case 0xBAu: ch = (unsigned char)(shift ? ':' : ';'); break;
            case 0xDEu: ch = (unsigned char)(shift ? '"' : '\''); break;
            case 0xBCu: ch = (unsigned char)(shift ? '<' : ','); break;
            case 0xBEu: ch = (unsigned char)(shift ? '>' : '.'); break;
            case 0xBFu: ch = (unsigned char)(shift ? '?' : '/'); break;
            case 0xC0u: ch = (unsigned char)(shift ? '~' : '`'); break;
            default: break;
        }
    }
    if (ch) {
        *out_ch = (uint16_t)ch;
        return 1u;
    }
    return 0u;
}
static void bridge_ToAscii(void) {
    pe_stdcall_ret(pe_to_ascii_impl(pe_arg32(0), pe_arg32(1), pe_arg32(2), pe_arg32(3)), 20u);
}
static void bridge_ToAsciiEx(void) {
    pe_stdcall_ret(pe_to_ascii_impl(pe_arg32(0), pe_arg32(1), pe_arg32(2), pe_arg32(3)), 24u);
}

/* SKSE Plugin Compatibility Expansion Wave 2 (QuickLootIELE, TrueHUD LE) */
static void bridge_GetFileSize(void) {
    /* DWORD GetFileSize(HANDLE hFile, LPDWORD lpFileSizeHigh) */
    HANDLE h = (HANDLE)(uintptr_t)pe_arg32(0);
    uint32_t hi_va = pe_arg32(1);
    int64_t sz = 0;
    if (!skyrecom_get_file_size_ex(h, &sz) || sz < 0) {
        skyrecom_set_last_error(6u /* ERROR_INVALID_HANDLE */);
        pe_stdcall_ret(0xFFFFFFFFu /* INVALID_FILE_SIZE */, 8u);
        return;
    }
    if (hi_va) {
        uint32_t* hi = (uint32_t*)guest_to_host_checked(hi_va, 4u, 1);
        if (hi) *hi = (uint32_t)((uint64_t)sz >> 32);
    }
    skyrecom_set_last_error(0u);
    pe_stdcall_ret((uint32_t)((uint64_t)sz & 0xFFFFFFFFu), 8u);
}

static void bridge_IsDBCSLeadByte(void) {
    /* BOOL IsDBCSLeadByte(BYTE TestChar) — CP1252/UTF-8 single-byte locale */
    pe_stdcall_ret(0u, 4u);
}

static void bridge_RtlCaptureStackBackTrace(void) {
    /* USHORT RtlCaptureStackBackTrace(DWORD FramesToSkip, DWORD FramesToCapture, PVOID* BackTrace, PDWORD BackTraceHash) */
    uint32_t hash_va = pe_arg32(3);
    if (hash_va) {
        uint32_t* hp = (uint32_t*)guest_to_host_checked(hash_va, 4u, 1);
        if (hp) *hp = 0u;
    }
    pe_stdcall_ret(0u, 16u);
}

static void bridge_LCMapStringEx(void) {
    /* int LCMapStringEx(LPCWSTR lpLocaleName, DWORD dwMapFlags, LPCWSTR lpSrcStr, int cchSrc,
     *                   LPWSTR lpDestStr, int cchDest, LPNLSVERSIONINFO lpVer, LPVOID lpReserved, LPARAM sortHandle) */
    uint32_t dwFlags = pe_arg32(1);
    uint32_t lpSrcVa = pe_arg32(2);
    int cchSrc       = (int)pe_arg32(3);
    uint32_t lpDstVa = pe_arg32(4);
    int cchDest      = (int)pe_arg32(5);
    if (!lpSrcVa) {
        skyrecom_set_last_error(87u);
        pe_stdcall_ret(0u, 36u);
        return;
    }
    const uint16_t* src = (const uint16_t*)guest_to_host_checked(lpSrcVa, 2u, 0);
    if (!src) {
        skyrecom_set_last_error(87u);
        pe_stdcall_ret(0u, 36u);
        return;
    }
    int len = cchSrc;
    if (len < 0) {
        len = 0;
        while (len < 65535 && src[len] != 0u) len++;
        len++; /* include NUL terminator */
    }
    if (dwFlags & 0x0400u /* LCMAP_SORTKEY */) {
        /* Sort key output is byte-oriented (cchDest in bytes) */
        int need = len + 1;
        if (cchDest == 0) { pe_stdcall_ret((uint32_t)need, 36u); return; }
        if (!lpDstVa || cchDest < need) {
            skyrecom_set_last_error(122u /* ERROR_INSUFFICIENT_BUFFER */);
            pe_stdcall_ret(0u, 36u);
            return;
        }
        uint8_t* dst = (uint8_t*)guest_to_host_checked(lpDstVa, (uint32_t)need, 1);
        if (!dst) { pe_stdcall_ret(0u, 36u); return; }
        for (int i = 0; i < len; ++i) {
            uint16_t c = src[i];
            if ((dwFlags & 0x0001u /* NORM_IGNORECASE */) && c >= 'A' && c <= 'Z') c = (uint16_t)(c + 32);
            dst[i] = (uint8_t)(c & 0xFFu);
        }
        dst[len] = 0u;
        pe_stdcall_ret((uint32_t)need, 36u);
        return;
    }
    if (cchDest == 0) {
        pe_stdcall_ret((uint32_t)len, 36u);
        return;
    }
    if (!lpDstVa || cchDest < len) {
        skyrecom_set_last_error(122u /* ERROR_INSUFFICIENT_BUFFER */);
        pe_stdcall_ret(0u, 36u);
        return;
    }
    uint16_t* dst = (uint16_t*)guest_to_host_checked(lpDstVa, (uint32_t)len * 2u, 1);
    if (!dst) {
        pe_stdcall_ret(0u, 36u);
        return;
    }
    for (int i = 0; i < len; ++i) {
        uint16_t c = src[i];
        if (dwFlags & 0x0100u /* LCMAP_LOWERCASE */) {
            if ((c >= 'A' && c <= 'Z') || (c >= 0x00C0u && c <= 0x00DEu && c != 0x00D7u)) c = (uint16_t)(c + 32);
        } else if (dwFlags & 0x0200u /* LCMAP_UPPERCASE */) {
            if ((c >= 'a' && c <= 'z') || (c >= 0x00E0u && c <= 0x00FEu && c != 0x00F7u)) c = (uint16_t)(c - 32);
        }
        dst[i] = c;
    }
    pe_stdcall_ret((uint32_t)len, 36u);
}

static void bridge_GetKeyNameTextW(void) {
    /* int GetKeyNameTextW(LONG lParam, LPWSTR lpString, int cchSize) */
    uint32_t lparam = pe_arg32(0);
    uint32_t str_va = pe_arg32(1);
    int cch = (int)pe_arg32(2);
    if (!str_va || cch <= 0) { pe_stdcall_ret(0u, 12u); return; }
    uint16_t* dst = (uint16_t*)guest_to_host_checked(str_va, (uint32_t)cch * 2u, 1);
    if (!dst) { pe_stdcall_ret(0u, 12u); return; }
    uint32_t sc = (lparam >> 16) & 0xFFu;
    uint32_t vk = pe_vsc_to_vk_us(sc);
    char name[32];
    name[0] = '\0';
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
        name[0] = (char)vk;
        name[1] = '\0';
    } else if (vk >= 0x70u && vk <= 0x7Bu) {
        snprintf(name, sizeof(name), "F%u", (unsigned)(vk - 0x6Fu));
    } else {
        switch (vk) {
            case 0x1Bu: snprintf(name, sizeof(name), "Esc"); break;
            case 0x08u: snprintf(name, sizeof(name), "Backspace"); break;
            case 0x09u: snprintf(name, sizeof(name), "Tab"); break;
            case 0x0Du: snprintf(name, sizeof(name), "Enter"); break;
            case 0x10u: snprintf(name, sizeof(name), "Shift"); break;
            case 0x11u: snprintf(name, sizeof(name), "Ctrl"); break;
            case 0x12u: snprintf(name, sizeof(name), "Alt"); break;
            case 0x14u: snprintf(name, sizeof(name), "Caps Lock"); break;
            case 0x20u: snprintf(name, sizeof(name), "Space"); break;
            case 0x21u: snprintf(name, sizeof(name), "Page Up"); break;
            case 0x22u: snprintf(name, sizeof(name), "Page Down"); break;
            case 0x23u: snprintf(name, sizeof(name), "End"); break;
            case 0x24u: snprintf(name, sizeof(name), "Home"); break;
            case 0x25u: snprintf(name, sizeof(name), "Left"); break;
            case 0x26u: snprintf(name, sizeof(name), "Up"); break;
            case 0x27u: snprintf(name, sizeof(name), "Right"); break;
            case 0x28u: snprintf(name, sizeof(name), "Down"); break;
            case 0x2Du: snprintf(name, sizeof(name), "Insert"); break;
            case 0x2Eu: snprintf(name, sizeof(name), "Delete"); break;
            default:    snprintf(name, sizeof(name), "Key%02X", (unsigned)sc); break;
        }
    }
    int n = 0;
    while (name[n] && n + 1 < cch) {
        dst[n] = (uint16_t)(unsigned char)name[n];
        n++;
    }
    dst[n] = 0u;
    pe_stdcall_ret((uint32_t)n, 12u);
}

static void bridge_DefWindowProcW(void) {
    /* LRESULT DefWindowProcW(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam) */
    uint32_t msg = pe_arg32(1);
    uint32_t ret = 0u;
    if (msg == 0x0084u /* WM_NCHITTEST */) ret = 1u /* HTCLIENT */;
    else if (msg == 0x0020u /* WM_SETCURSOR */) ret = 1u;
    pe_stdcall_ret(ret, 16u);
}

static void bridge_GetMessageExtraInfo(void) {
    pe_stdcall_ret(0u, 0u);
}

static void bridge_LoadCursorA(void) {
    /* HCURSOR LoadCursorA(HINSTANCE hInstance, LPCSTR lpCursorName) */
    pe_stdcall_ret(0x50010001u, 8u);
}

static uint32_t s_pe_capture_hwnd = 0u;
static void bridge_GetCapture(void) {
    pe_stdcall_ret(__atomic_load_n(&s_pe_capture_hwnd, __ATOMIC_ACQUIRE), 0u);
}
static void bridge_SetCapture(void) {
    uint32_t hwnd = pe_arg32(0);
    uint32_t prev = __atomic_exchange_n(&s_pe_capture_hwnd, hwnd, __ATOMIC_ACQ_REL);
    pe_stdcall_ret(prev, 4u);
}
static void bridge_ReleaseCapture(void) {
    __atomic_store_n(&s_pe_capture_hwnd, 0u, __ATOMIC_RELEASE);
    pe_stdcall_ret(1u, 0u);
}
static void bridge_TrackMouseEvent(void) {
    /* BOOL TrackMouseEvent(LPTRACKMOUSEEVENT lpEventTrack) */
    uint32_t va = pe_arg32(0);
    const uint32_t* p = va ? (const uint32_t*)guest_to_host_checked(va, 16u, 0) : NULL;
    pe_stdcall_ret((p && *p >= 16u) ? 1u : 0u, 4u);
}
static void bridge_IsWindowUnicode(void) {
    /* BOOL IsWindowUnicode(HWND hWnd) — Skyrim registers an ANSI window */
    pe_stdcall_ret(0u, 4u);
}
static void bridge_SetCursorPos(void) {
    /* BOOL SetCursorPos(int X, int Y) */
    pe_stdcall_ret(1u, 8u);
}

/* ============================================================================
 * SKSE Plugin Compatibility Wave 3 (PapyrusUtil / StorageUtil, Fuz Ro D'oh,
 * JContainers, AddItemMenu, moreHUD — 30 Win32 bridges, O(1) lookup, 0 overhead)
 * ============================================================================ */

/* KERNEL32!WritePrivateProfileSectionA(LPCSTR lpAppName, LPCSTR lpString, LPCSTR lpFileName) */
static void bridge_WritePrivateProfileSectionA(void) {
    const char* app  = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    uint32_t    strv = pe_arg32(1);
    const char* file = (const char*)guest_to_host_checked(pe_arg32(2), 1u, 0);
    if (!app || !file) {
        skyrecom_set_last_error(87u);
        pe_stdcall_ret(0u, 12u);
        return;
    }
    if (!strv) {
        BOOL ok = skyrecom_write_private_profile_string_a(app, NULL, NULL, file);
        pe_stdcall_ret(ok ? 1u : 0u, 12u);
        return;
    }
    const char* p = (const char*)guest_to_host_checked(strv, 1u, 0);
    if (!p) { pe_stdcall_ret(0u, 12u); return; }
    int ok_all = 1;
    uint32_t safety = 0u;
    while (*p != '\0' && safety < 4096u) {
        const char* eq = strchr(p, '=');
        if (eq && eq > p) {
            char key[256];
            size_t klen = (size_t)(eq - p);
            if (klen >= sizeof(key)) klen = sizeof(key) - 1u;
            memcpy(key, p, klen);
            key[klen] = '\0';
            if (!skyrecom_write_private_profile_string_a(app, key, eq + 1, file)) {
                ok_all = 0;
            }
        }
        p += strlen(p) + 1u;
        safety++;
    }
    pe_stdcall_ret(ok_all ? 1u : 0u, 12u);
}

/* KERNEL32!DeviceIoControl(hDev, code, inBuf, inSz, outBuf, outSz, bytesRet, ovl)
 * Boost.Filesystem (StorageUtil/JContainers) queries FSCTL_GET_REPARSE_POINT;
 * returning FALSE + ERROR_INVALID_FUNCTION cleanly indicates regular non-reparse files. */
static void bridge_DeviceIoControl(void) {
    uint32_t ret_va = pe_arg32(6);
    if (ret_va) {
        uint32_t* p = (uint32_t*)guest_to_host_checked(ret_va, 4u, 1);
        if (p) *p = 0u;
    }
    skyrecom_set_last_error(1u /* ERROR_INVALID_FUNCTION */);
    pe_stdcall_ret(0u, 32u);
}

/* KERNEL32!GetFullPathNameW(LPCWSTR lpFileName, DWORD nBufLen, LPWSTR lpBuf, LPWSTR* lpFilePart) */
static void bridge_GetFullPathNameW(void) {
    uint32_t fn_va   = pe_arg32(0);
    uint32_t nbuf    = pe_arg32(1);
    uint32_t buf_va  = pe_arg32(2);
    uint32_t part_va = pe_arg32(3);
    char in_a[512];
    w16_to_ascii((const uint16_t*)guest_to_host_checked(fn_va, 2u, 0), in_a, sizeof(in_a));
    if (!in_a[0]) {
        skyrecom_set_last_error(123u /* ERROR_INVALID_NAME */);
        pe_stdcall_ret(0u, 16u);
        return;
    }
    char norm[768];
    if ((in_a[0] && in_a[1] == ':') || (in_a[0] == '\\' && in_a[1] == '\\')) {
        snprintf(norm, sizeof(norm), "%s", in_a);
    } else if (in_a[0] == '\\' || in_a[0] == '/') {
        snprintf(norm, sizeof(norm), "C:%s", in_a);
    } else {
        snprintf(norm, sizeof(norm), "C:\\%s", in_a);
    }
    for (char* q = norm; *q; ++q) {
        if (*q == '/') *q = '\\';
    }
    size_t len = strlen(norm);
    if (nbuf == 0u || !buf_va || nbuf <= len) {
        pe_stdcall_ret((uint32_t)(len + 1u), 16u);
        return;
    }
    uint16_t* out = (uint16_t*)guest_to_host_checked(buf_va, nbuf * 2u, 1);
    if (!out) { pe_stdcall_ret(0u, 16u); return; }
    size_t written = ascii_to_w16(norm, out, nbuf);
    if (part_va) {
        uint32_t* ppart = (uint32_t*)guest_to_host_checked(part_va, 4u, 1);
        if (ppart) {
            const char* slash = strrchr(norm, '\\');
            if (slash && slash[1] != '\0') {
                size_t off = (size_t)((slash + 1) - norm);
                *ppart = buf_va + (uint32_t)(off * 2u);
            } else {
                *ppart = 0u;
            }
        }
    }
    pe_stdcall_ret((uint32_t)written, 16u);
}

/* KERNEL32!RemoveDirectoryW(LPCWSTR lpPathName) */
static void bridge_RemoveDirectoryW(void) {
    char path[512], native[1024];
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0), path, sizeof(path));
    if (!path[0] || skyrecom_vfs_resolve_path(path, native, sizeof(native)) != 0) {
        skyrecom_set_last_error(2u);
        pe_stdcall_ret(0u, 4u);
        return;
    }
#if defined(_WIN32)
    BOOL ok = RemoveDirectoryA(native);
    pe_stdcall_ret(ok ? 1u : 0u, 4u);
#else
    if (rmdir(native) == 0) {
        pe_stdcall_ret(1u, 4u);
    } else {
        skyrecom_set_last_error((errno == ENOENT) ? 2u : ((errno == ENOTEMPTY) ? 145u : 5u));
        pe_stdcall_ret(0u, 4u);
    }
#endif
}

/* KERNEL32!GetDriveTypeW(LPCWSTR lpRootPathName) -> DRIVE_FIXED (3) */
static void bridge_GetDriveTypeW(void) {
    pe_stdcall_ret(3u, 4u);
}

/* KERNEL32!GetTempFileNameA(lpPathName, lpPrefixString, uUnique, lpTempFileName) */
static uint32_t s_tmpfile_seq = 1u;
static void bridge_GetTempFileNameA(void) {
    const char* dir  = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    const char* pfx  = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    uint32_t    uniq = pe_arg32(2) & 0xFFFFu;
    uint32_t    outv = pe_arg32(3);
    char* out = outv ? (char*)guest_to_host_checked(outv, 260u, 1) : NULL;
    if (!dir || !out) {
        skyrecom_set_last_error(87u);
        pe_stdcall_ret(0u, 16u);
        return;
    }
    char p3[4] = { 't', 'm', 'p', '\0' };
    if (pfx && pfx[0]) {
        size_t i = 0u;
        for (; i < 3u && pfx[i]; ++i) p3[i] = pfx[i];
        p3[i] = '\0';
    }
    uint32_t id = uniq ? uniq : (__atomic_fetch_add(&s_tmpfile_seq, 1u, __ATOMIC_RELAXED) & 0xFFFFu);
    if (id == 0u) id = 1u;
    size_t dlen = strlen(dir);
    int has_sep = (dlen > 0u && (dir[dlen - 1u] == '\\' || dir[dlen - 1u] == '/'));
    snprintf(out, 260u, "%s%s%s%04X.TMP", dir, has_sep ? "" : "\\", p3, (unsigned)id);
    if (uniq == 0u) {
        skyrecom_create_directory_a(dir);
        HANDLE h = skyrecom_create_file_a(out, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                          NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h != INVALID_HANDLE_VALUE) skyrecom_close_handle(h);
    }
    pe_stdcall_ret(id, 16u);
}

/* KERNEL32!WaitForMultipleObjectsEx(nCount, lpHandles, bWaitAll, dwMs, bAlertable) */
static void bridge_WaitForMultipleObjectsEx(void) {
    uint32_t count = pe_arg32(0);
    uint32_t arr_va = pe_arg32(1);
    BOOL wait_all = pe_arg32(2) != 0u;
    DWORD ms = pe_arg32(3);
    if (count == 0u || count > 64u || !arr_va) {
        skyrecom_set_last_error(87u);
        pe_stdcall_ret(0xFFFFFFFFu, 20u);
        return;
    }
    const uint32_t* raw = (const uint32_t*)guest_to_host_checked(arr_va, count * 4u, 0);
    if (!raw) {
        skyrecom_set_last_error(87u);
        pe_stdcall_ret(0xFFFFFFFFu, 20u);
        return;
    }
    HANDLE hs[64];
    for (uint32_t i = 0u; i < count; ++i) hs[i] = (HANDLE)(uintptr_t)raw[i];
    DWORD res = skyrecom_wait_for_multiple_objects(count, hs, wait_all, ms);
    pe_stdcall_ret(res, 20u);
}

/* KERNEL32!VerSetConditionMask(ULONGLONG ConditionMask, DWORD TypeMask, BYTE Condition) */
static void bridge_VerSetConditionMask(void) {
    uint64_t mask = (uint64_t)pe_arg32(0) | ((uint64_t)pe_arg32(1) << 32);
    uint32_t type = pe_arg32(2);
    uint64_t cond = (uint64_t)(pe_arg32(3) & 0x7u);
    if (type != 0u) {
        uint32_t bit = 0u;
        for (uint32_t t = type; (t & 1u) == 0u && bit < 21u; t >>= 1) bit++;
        if (bit < 21u) {
            mask &= ~(7ull << (bit * 3u));
            mask |= (cond << (bit * 3u));
        }
    }
    pe_stdcall_ret64(mask, 16u);
}

/* KERNEL32!VerifyVersionInfoA(LPOSVERSIONINFOEXA, DWORD dwTypeMask, DWORDLONG dwlCondMask) */
static int ver_cmp_op(uint32_t cur, uint32_t req, uint32_t cond) {
    switch (cond) {
        case 1u: return cur == req; /* VER_EQUAL */
        case 2u: return cur >  req; /* VER_GREATER */
        case 3u: return cur >= req; /* VER_GREATER_EQUAL */
        case 4u: return cur <  req; /* VER_LESS */
        case 5u: return cur <= req; /* VER_LESS_EQUAL */
        default: return cur >= req;
    }
}
static void bridge_VerifyVersionInfoA(void) {
    uint32_t vi_va = pe_arg32(0);
    uint32_t tmask = pe_arg32(1);
    uint64_t cmask = (uint64_t)pe_arg32(2) | ((uint64_t)pe_arg32(3) << 32);
    const uint32_t* vi = vi_va ? (const uint32_t*)guest_to_host_checked(vi_va, 156u, 0) : NULL;
    if (!vi) {
        skyrecom_set_last_error(87u);
        pe_stdcall_ret(0u, 16u);
        return;
    }
    /* Match emulated Windows 7 SP1 (6.1.7601, SP 1.0) from bridge_GetVersionExA */
    int ok = 1;
    if (tmask & 0x02u /* VER_MAJORVERSION */) {
        ok &= ver_cmp_op(6u, vi[1], (uint32_t)((cmask >> 3) & 7u));
    }
    if (tmask & 0x01u /* VER_MINORVERSION */) {
        ok &= ver_cmp_op(1u, vi[2], (uint32_t)((cmask >> 0) & 7u));
    }
    if (tmask & 0x04u /* VER_BUILDNUMBER */) {
        ok &= ver_cmp_op(7601u, vi[3], (uint32_t)((cmask >> 6) & 7u));
    }
    if (!ok) skyrecom_set_last_error(1150u /* ERROR_OLD_WIN_VERSION */);
    pe_stdcall_ret(ok ? 1u : 0u, 16u);
}

static volatile uint32_t s_pe_error_mode = 0u;
static void bridge_SetErrorMode(void) {
    uint32_t prev = __atomic_exchange_n(&s_pe_error_mode, pe_arg32(0), __ATOMIC_ACQ_REL);
    pe_stdcall_ret(prev, 4u);
}
static void bridge_GetThreadPriority(void) {
    pe_stdcall_ret(0u /* THREAD_PRIORITY_NORMAL */, 4u);
}
static void bridge_OpenThread(void) {
    uint32_t tid = pe_arg32(2);
    if (tid == 0u) { skyrecom_set_last_error(87u); pe_stdcall_ret(0u, 12u); return; }
    pe_stdcall_ret(0x50020000u | (tid & 0xFFFFu), 12u);
}
static void bridge_TerminateThread(void) {
    skyrecom_set_last_error(5u /* ERROR_ACCESS_DENIED */);
    pe_stdcall_ret(0u, 8u);
}
static void bridge_QueueUserAPC(void) {
    skyrecom_set_last_error(50u /* ERROR_NOT_SUPPORTED */);
    pe_stdcall_ret(0u, 12u);
}
static void bridge_DebugBreak(void) {
    fprintf(stderr, "[SKYRECOM:PE32] Guest DebugBreak() invoked (ignored cleanly)\n");
    pe_stdcall_ret(0u, 0u);
}

/* Real lightweight IOCP queue (prevents CPU spin in Boost.Asio used by JContainers.dll) */
typedef struct {
    uint32_t bytes;
    uint32_t key;
    uint32_t ovl;
} pe_iocp_item_t;

#define PE_IOCP_CAP 64u
static pe_iocp_item_t s_iocp_ring[PE_IOCP_CAP];
static uint32_t       s_iocp_head = 0u;
static uint32_t       s_iocp_tail = 0u;
static uint32_t       s_iocp_cnt  = 0u;
#if !defined(_WIN32)
static pthread_mutex_t s_iocp_mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  s_iocp_cv  = PTHREAD_COND_INITIALIZER;
#endif

static void bridge_CreateIoCompletionPort(void) {
    /* HANDLE CreateIoCompletionPort(FileHandle, ExistingPort, CompletionKey, NumberOfThreads) */
    uint32_t existing = pe_arg32(1);
    pe_stdcall_ret(existing ? existing : 0x50040001u, 16u);
}

static void bridge_PostQueuedCompletionStatus(void) {
    /* BOOL PostQueuedCompletionStatus(HANDLE, DWORD bytes, ULONG_PTR key, LPOVERLAPPED ovl) */
    pe_iocp_item_t it;
    it.bytes = pe_arg32(1);
    it.key   = pe_arg32(2);
    it.ovl   = pe_arg32(3);
    int ok = 0;
#if !defined(_WIN32)
    pthread_mutex_lock(&s_iocp_mtx);
    if (s_iocp_cnt < PE_IOCP_CAP) {
        s_iocp_ring[s_iocp_tail] = it;
        s_iocp_tail = (s_iocp_tail + 1u) % PE_IOCP_CAP;
        s_iocp_cnt++;
        ok = 1;
        pthread_cond_signal(&s_iocp_cv);
    }
    pthread_mutex_unlock(&s_iocp_mtx);
#else
    br_lock();
    if (s_iocp_cnt < PE_IOCP_CAP) {
        s_iocp_ring[s_iocp_tail] = it;
        s_iocp_tail = (s_iocp_tail + 1u) % PE_IOCP_CAP;
        s_iocp_cnt++;
        ok = 1;
    }
    br_unlock();
#endif
    pe_stdcall_ret(ok ? 1u : 0u, 16u);
}

static void bridge_GetQueuedCompletionStatus(void) {
    /* BOOL GetQueuedCompletionStatus(HANDLE, LPDWORD bytes, PULONG_PTR key, LPOVERLAPPED* ovl, DWORD ms) */
    uint32_t bytes_va = pe_arg32(1);
    uint32_t key_va   = pe_arg32(2);
    uint32_t ovl_va   = pe_arg32(3);
    DWORD    ms       = pe_arg32(4);
    pe_iocp_item_t it = { 0u, 0u, 0u };
    int got = 0;
#if !defined(_WIN32)
    pthread_mutex_lock(&s_iocp_mtx);
    if (s_iocp_cnt == 0u && ms > 0u) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        uint32_t wait_ms = (ms == 0xFFFFFFFFu) ? 500u : ms;
        uint64_t nsec = (uint64_t)ts.tv_nsec + (uint64_t)(wait_ms % 1000u) * 1000000ull;
        ts.tv_sec += (time_t)(wait_ms / 1000u) + (time_t)(nsec / 1000000000ull);
        ts.tv_nsec = (long)(nsec % 1000000000ull);
        pthread_cond_timedwait(&s_iocp_cv, &s_iocp_mtx, &ts);
    }
    if (s_iocp_cnt > 0u) {
        it = s_iocp_ring[s_iocp_head];
        s_iocp_head = (s_iocp_head + 1u) % PE_IOCP_CAP;
        s_iocp_cnt--;
        got = 1;
    }
    pthread_mutex_unlock(&s_iocp_mtx);
#else
    br_lock();
    if (s_iocp_cnt > 0u) {
        it = s_iocp_ring[s_iocp_head];
        s_iocp_head = (s_iocp_head + 1u) % PE_IOCP_CAP;
        s_iocp_cnt--;
        got = 1;
    }
    br_unlock();
    if (!got && ms > 0u) Sleep((ms > 50u) ? 50u : ms);
#endif
    if (got) {
        uint32_t* pb = bytes_va ? (uint32_t*)guest_to_host_checked(bytes_va, 4u, 1) : NULL;
        uint32_t* pk = key_va   ? (uint32_t*)guest_to_host_checked(key_va,   4u, 1) : NULL;
        uint32_t* po = ovl_va   ? (uint32_t*)guest_to_host_checked(ovl_va,   4u, 1) : NULL;
        if (pb) *pb = it.bytes;
        if (pk) *pk = it.key;
        if (po) *po = it.ovl;
        pe_stdcall_ret(1u, 20u);
    } else {
        uint32_t* po = ovl_va ? (uint32_t*)guest_to_host_checked(ovl_va, 4u, 1) : NULL;
        if (po) *po = 0u;
        skyrecom_set_last_error(258u /* WAIT_TIMEOUT */);
        pe_stdcall_ret(0u, 20u);
    }
}

static void bridge_CreateWaitableTimerA(void) {
    /* HANDLE CreateWaitableTimerA(LPSECURITY_ATTRIBUTES, BOOL bManualReset, LPCSTR lpTimerName) */
    BOOL manual = pe_arg32(1) != 0u;
    const char* name = pe_arg32(2) ? (const char*)guest_to_host_checked(pe_arg32(2), 1u, 0) : NULL;
    HANDLE h = skyrecom_create_event(manual, FALSE, name);
    pe_stdcall_ret((uint32_t)(uintptr_t)h, 12u);
}

static void bridge_SetWaitableTimer(void) {
    /* BOOL SetWaitableTimer(hTimer, pDueTime, lPeriod, pfnAPC, lpArg, fResume) */
    HANDLE h = (HANDLE)(uintptr_t)pe_arg32(0);
    uint32_t due_va = pe_arg32(1);
    if (!h) { pe_stdcall_ret(0u, 24u); return; }
    if (due_va) {
        const int64_t* pdue = (const int64_t*)guest_to_host_checked(due_va, 8u, 0);
        if (pdue && *pdue == 0) skyrecom_set_event(h);
    }
    pe_stdcall_ret(1u, 24u);
}

static void bridge_CreatePipe(void) {
    skyrecom_set_last_error(50u /* ERROR_NOT_SUPPORTED */);
    pe_stdcall_ret(0u, 16u);
}
static void bridge_CreateProcessA(void) {
    skyrecom_set_last_error(2u /* ERROR_FILE_NOT_FOUND */);
    pe_stdcall_ret(0u, 40u);
}
static void bridge_GetExitCodeProcess(void) {
    uint32_t out_va = pe_arg32(1);
    uint32_t* p = out_va ? (uint32_t*)guest_to_host_checked(out_va, 4u, 1) : NULL;
    if (p) *p = 0u;
    pe_stdcall_ret(p ? 1u : 0u, 8u);
}
static void bridge_GetConsoleScreenBufferInfo(void) {
    skyrecom_set_last_error(6u /* ERROR_INVALID_HANDLE */);
    pe_stdcall_ret(0u, 8u);
}
static void bridge_SetConsoleTextAttribute(void) {
    skyrecom_set_last_error(6u);
    pe_stdcall_ret(0u, 8u);
}

/* ADVAPI32!CryptAcquireContextA / CryptGenRandom / CryptReleaseContext */
static void bridge_CryptAcquireContextA(void) {
    uint32_t ph_va = pe_arg32(0);
    uint32_t* ph = ph_va ? (uint32_t*)guest_to_host_checked(ph_va, 4u, 1) : NULL;
    if (ph) *ph = 0x50050001u;
    pe_stdcall_ret(ph ? 1u : 0u, 20u);
}
static void bridge_CryptGenRandom(void) {
    uint32_t len = pe_arg32(1);
    uint32_t buf_va = pe_arg32(2);
    uint8_t* dst = (len && buf_va) ? (uint8_t*)guest_to_host_checked(buf_va, len, 1) : NULL;
    if (!dst) { pe_stdcall_ret(len == 0u ? 1u : 0u, 12u); return; }
#if !defined(_WIN32)
    FILE* ur = fopen("/dev/urandom", "rb");
    if (ur) {
        size_t got = fread(dst, 1u, len, ur);
        fclose(ur);
        if (got == (size_t)len) { pe_stdcall_ret(1u, 12u); return; }
    }
#endif
    uint32_t x = __atomic_fetch_add(&s_rng_state, 0x9E3779B9u, __ATOMIC_RELAXED) ^ (uint32_t)time(NULL);
    for (uint32_t i = 0u; i < len; ++i) {
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        dst[i] = (uint8_t)(x & 0xFFu);
    }
    pe_stdcall_ret(1u, 12u);
}
static void bridge_CryptReleaseContext(void) {
    pe_stdcall_ret(1u, 8u);
}

/* d3dx9_42.dll Pure Math + Safe Texture/Effect Stubs (for CharGen / RaceMenu) */
static inline float pe_arg_f32(uint32_t idx) {
    uint32_t bits = pe_arg32(idx);
    float f; memcpy(&f, &bits, 4); return f;
}
static void bridge_D3DXQuaternionMultiply(void) {
    uint32_t out_va = pe_arg32(0);
    float* o        = (float*)guest_to_host_checked(out_va, 16u, 1);
    const float* q1 = (const float*)guest_to_host_checked(pe_arg32(1), 16u, 0);
    const float* q2 = (const float*)guest_to_host_checked(pe_arg32(2), 16u, 0);
    if (o && q1 && q2) {
        /* D3DXQuaternionMultiply computes Q2 * Q1 (Q1 followed by Q2) */
        float x1 = q1[0], y1 = q1[1], z1 = q1[2], w1 = q1[3];
        float x2 = q2[0], y2 = q2[1], z2 = q2[2], w2 = q2[3];
        o[0] = w2 * x1 + x2 * w1 + y2 * z1 - z2 * y1;
        o[1] = w2 * y1 - x2 * z1 + y2 * w1 + z2 * x1;
        o[2] = w2 * z1 + x2 * y1 - y2 * x1 + z2 * w1;
        o[3] = w2 * w1 - x2 * x1 - y2 * y1 - z2 * z1;
    }
    pe_stdcall_ret(out_va, 12u);
}
static void bridge_D3DXMatrixRotationQuaternion(void) {
    uint32_t out_va = pe_arg32(0);
    float* m       = (float*)guest_to_host_checked(out_va, 64u, 1);
    const float* q = (const float*)guest_to_host_checked(pe_arg32(1), 16u, 0);
    if (m && q) {
        float x = q[0], y = q[1], z = q[2], w = q[3];
        m[0]  = 1.0f - 2.0f * (y * y + z * z); m[1]  = 2.0f * (x * y + z * w);        m[2]  = 2.0f * (x * z - y * w);        m[3]  = 0.0f;
        m[4]  = 2.0f * (x * y - z * w);        m[5]  = 1.0f - 2.0f * (x * x + z * z); m[6]  = 2.0f * (y * z + x * w);        m[7]  = 0.0f;
        m[8]  = 2.0f * (x * z + y * w);        m[9]  = 2.0f * (y * z - x * w);        m[10] = 1.0f - 2.0f * (x * x + y * y); m[11] = 0.0f;
        m[12] = 0.0f;                          m[13] = 0.0f;                          m[14] = 0.0f;                          m[15] = 1.0f;
    }
    pe_stdcall_ret(out_va, 8u);
}
static void bridge_D3DXQuaternionRotationMatrix(void) {
    uint32_t out_va = pe_arg32(0);
    float* q       = (float*)guest_to_host_checked(out_va, 16u, 1);
    const float* m = (const float*)guest_to_host_checked(pe_arg32(1), 64u, 0);
    if (q && m) {
        float tr = m[0] + m[5] + m[10];
        if (tr > 0.0f) {
            float s = sqrtf(tr + 1.0f);
            q[3] = s * 0.5f;
            s = 0.5f / s;
            q[0] = (m[6] - m[9]) * s;
            q[1] = (m[8] - m[2]) * s;
            q[2] = (m[1] - m[4]) * s;
        } else if (m[0] >= m[5] && m[0] >= m[10]) {
            float s = sqrtf(1.0f + m[0] - m[5] - m[10]);
            q[0] = s * 0.5f; s = 0.5f / s;
            q[1] = (m[1] + m[4]) * s; q[2] = (m[2] + m[8]) * s; q[3] = (m[6] - m[9]) * s;
        } else if (m[5] >= m[10]) {
            float s = sqrtf(1.0f + m[5] - m[0] - m[10]);
            q[1] = s * 0.5f; s = 0.5f / s;
            q[0] = (m[1] + m[4]) * s; q[2] = (m[6] + m[9]) * s; q[3] = (m[8] - m[2]) * s;
        } else {
            float s = sqrtf(1.0f + m[10] - m[0] - m[5]);
            q[2] = s * 0.5f; s = 0.5f / s;
            q[0] = (m[2] + m[8]) * s; q[1] = (m[6] + m[9]) * s; q[3] = (m[1] - m[4]) * s;
        }
    }
    pe_stdcall_ret(out_va, 8u);
}
static void bridge_D3DXMatrixPerspectiveFovLH(void) {
    uint32_t out_va = pe_arg32(0);
    float* m = (float*)guest_to_host_checked(out_va, 64u, 1);
    float fovy = pe_arg_f32(1), aspect = pe_arg_f32(2), zn = pe_arg_f32(3), zf = pe_arg_f32(4);
    if (m) {
        memset(m, 0, 64u);
        float yScale = 1.0f / tanf(fovy * 0.5f);
        float xScale = yScale / aspect;
        m[0]  = xScale;
        m[5]  = yScale;
        m[10] = zf / (zf - zn);
        m[11] = 1.0f;
        m[14] = -zn * zf / (zf - zn);
    }
    pe_stdcall_ret(out_va, 20u);
}
static void bridge_D3DXMatrixRotationYawPitchRoll(void) {
    uint32_t out_va = pe_arg32(0);
    float* m = (float*)guest_to_host_checked(out_va, 64u, 1);
    float yaw = pe_arg_f32(1), pitch = pe_arg_f32(2), roll = pe_arg_f32(3);
    if (m) {
        float sy = sinf(yaw), cy = cosf(yaw);
        float sp = sinf(pitch), cp = cosf(pitch);
        float sr = sinf(roll), cr = cosf(roll);
        m[0]  = cr * cy + sr * sp * sy;  m[1]  = sr * cp;  m[2]  = -cr * sy + sr * sp * cy; m[3]  = 0.0f;
        m[4]  = -sr * cy + cr * sp * sy; m[5]  = cr * cp;  m[6]  = sr * sy + cr * sp * cy;  m[7]  = 0.0f;
        m[8]  = cp * sy;                 m[9]  = -sp;      m[10] = cp * cy;                 m[11] = 0.0f;
        m[12] = 0.0f;                    m[13] = 0.0f;     m[14] = 0.0f;                    m[15] = 1.0f;
    }
    pe_stdcall_ret(out_va, 16u);
}
static void bridge_D3DXMatrixLookAtLH(void) {
    uint32_t out_va = pe_arg32(0);
    float* m = (float*)guest_to_host_checked(out_va, 64u, 1);
    const float* eye = (const float*)guest_to_host_checked(pe_arg32(1), 12u, 0);
    const float* at  = (const float*)guest_to_host_checked(pe_arg32(2), 12u, 0);
    const float* up  = (const float*)guest_to_host_checked(pe_arg32(3), 12u, 0);
    if (m && eye && at && up) {
        float zx = at[0] - eye[0], zy = at[1] - eye[1], zz = at[2] - eye[2];
        float zl = sqrtf(zx * zx + zy * zy + zz * zz);
        if (zl > 1e-6f) { zx /= zl; zy /= zl; zz /= zl; }
        float xx = up[1] * zz - up[2] * zy;
        float xy = up[2] * zx - up[0] * zz;
        float xz = up[0] * zy - up[1] * zx;
        float xl = sqrtf(xx * xx + xy * xy + xz * xz);
        if (xl > 1e-6f) { xx /= xl; xy /= xl; xz /= xl; }
        float yx = zy * xz - zz * xy;
        float yy = zz * xx - zx * xz;
        float yz = zx * xy - zy * xx;
        m[0]  = xx; m[1]  = yx; m[2]  = zx; m[3]  = 0.0f;
        m[4]  = xy; m[5]  = yy; m[6]  = zy; m[7]  = 0.0f;
        m[8]  = xz; m[9]  = yz; m[10] = zz; m[11] = 0.0f;
        m[12] = -(xx * eye[0] + xy * eye[1] + xz * eye[2]);
        m[13] = -(yx * eye[0] + yy * eye[1] + yz * eye[2]);
        m[14] = -(zx * eye[0] + zy * eye[1] + zz * eye[2]);
        m[15] = 1.0f;
    }
    pe_stdcall_ret(out_va, 16u);
}
static void bridge_D3DXMatrixScaling(void) {
    uint32_t out_va = pe_arg32(0);
    float* m = (float*)guest_to_host_checked(out_va, 64u, 1);
    if (m) {
        memset(m, 0, 64u);
        m[0] = pe_arg_f32(1); m[5] = pe_arg_f32(2); m[10] = pe_arg_f32(3); m[15] = 1.0f;
    }
    pe_stdcall_ret(out_va, 16u);
}
static void bridge_D3DXCreateTexture(void)       { skyrecom_d3dx9_bridge_CreateTexture_stdcall(); }
static void bridge_D3DXCreateEffect(void)        { skyrecom_d3dx9_bridge_CreateEffect_stdcall(); }
static void bridge_D3DXSaveTextureToFileA(void)  { pe_stdcall_ret(0x80004005u, 16u); }

/* dbghelp.dll safe stubs (used by Havok StackTracer in hdtPhysicsExtensions.dll & CrashFixes) */
static void bridge_SymInitialize(void)             { pe_stdcall_ret(1u, 12u); }
static void bridge_SymCleanup(void)                { pe_stdcall_ret(1u, 4u); }
static void bridge_SymGetOptions(void)             { pe_stdcall_ret(0u, 0u); }
static void bridge_SymSetOptions(void)             { pe_stdcall_ret(pe_arg32(0), 4u); }
static void bridge_SymRefreshModuleList(void)      { pe_stdcall_ret(1u, 4u); }
static void bridge_SymGetSymFromAddr(void)         { pe_stdcall_ret(0u, 16u); }
static void bridge_SymGetSymFromAddr64(void)       { pe_stdcall_ret(0u, 20u); }
static void bridge_SymFromAddr(void)               { pe_stdcall_ret(0u, 20u); }
static void bridge_SymGetLineFromAddr(void)        { pe_stdcall_ret(0u, 16u); }
static void bridge_SymGetLineFromAddr64(void)      { pe_stdcall_ret(0u, 20u); }
static void bridge_StackWalk(void)                 { pe_stdcall_ret(0u, 36u); }
static void bridge_StackWalk64(void)               { pe_stdcall_ret(0u, 36u); }
static void bridge_SymFunctionTableAccess(void)    { pe_stdcall_ret(0u, 8u); }
static void bridge_SymFunctionTableAccess64(void)  { pe_stdcall_ret(0u, 12u); }
static void bridge_SymGetModuleBase(void)          { pe_stdcall_ret(0u, 8u); }
static void bridge_SymGetModuleBase64(void)        { pe_stdcall_ret64(0ull, 12u); }
static void bridge_MiniDumpWriteDump(void)         { pe_stdcall_ret(0u, 28u); }
static void bridge_UnDecorateSymbolName(void)      { pe_stdcall_ret(0u, 16u); }

/* ============================================================================
 * SKSE Plugin Compatibility Wave 4 (KHA-OS v5 / Dear ImGui DX9 / WndProc /
 * Win32 File Mapping / IMM32 — 18 Win32 bridges, O(1) lookup, 0 overhead)
 * ============================================================================ */

/* USER32!PtInRect(const RECT* lprc, POINT pt) — POINT is passed by value (8 bytes) on x86-32 */
static void bridge_PtInRect(void) {
    uint32_t rect_va = pe_arg32(0);
    int32_t  px      = (int32_t)pe_arg32(1);
    int32_t  py      = (int32_t)pe_arg32(2);
    if (!rect_va) { pe_stdcall_ret(0u, 12u); return; }
    const int32_t* r = (const int32_t*)guest_to_host_checked(rect_va, 16u, 0);
    if (!r) { pe_stdcall_ret(0u, 12u); return; }
    uint32_t inside = (px >= r[0] && px < r[2] && py >= r[1] && py < r[3]) ? 1u : 0u;
    pe_stdcall_ret(inside, 12u);
}

/* USER32!GetAncestor(HWND hwnd, UINT gaFlags) */
static void bridge_GetAncestor(void) {
    uint32_t hwnd  = pe_arg32(0);
    uint32_t flags = pe_arg32(1);
    pe_stdcall_ret(skyrecom_win_get_ancestor(hwnd, flags), 8u);
}

/* USER32!GetKeyboardState(PBYTE lpKeyState) */
static void bridge_GetKeyboardState(void) {
    uint32_t buf_va = pe_arg32(0);
    if (!buf_va) { skyrecom_set_last_error(87u); pe_stdcall_ret(0u, 4u); return; }
    uint8_t* dst = (uint8_t*)guest_to_host_checked(buf_va, 256u, 1);
    if (!dst) { skyrecom_set_last_error(87u); pe_stdcall_ret(0u, 4u); return; }
    skyrecom_input_get_keyboard_state(dst);
    pe_stdcall_ret(1u, 4u);
}

/* USER32!SetWindowLongA / SetWindowLongW(HWND hWnd, int nIndex, LONG dwNewLong) */
static void bridge_SetWindowLongA(void) {
    uint32_t hwnd    = pe_arg32(0);
    int      nIndex  = (int)(int32_t)pe_arg32(1);
    uint32_t new_val = pe_arg32(2);
    pe_stdcall_ret(skyrecom_win_set_window_long_a(hwnd, nIndex, new_val), 12u);
}

/* USER32!CallWindowProcA / CallWindowProcW(WNDPROC prev, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) */
static void bridge_CallWindowProcA(void) {
    uint32_t prev = pe_arg32(0);
    uint32_t hwnd = pe_arg32(1);
    uint32_t msg  = pe_arg32(2);
    uint32_t wp   = pe_arg32(3);
    uint32_t lp   = pe_arg32(4);
    uint32_t ret  = skyrecom_win_call_window_proc_a(prev, hwnd, msg, wp, lp);
    pe_stdcall_ret(ret, 20u);
}

/* USER32!ToUnicodeEx(UINT vk, UINT sc, const BYTE* kstate, LPWSTR pwszBuff, int cchBuff, UINT flags, HKL dwhkl) */
static void bridge_ToUnicodeEx(void) {
    uint32_t vk       = pe_arg32(0);
    uint32_t sc       = pe_arg32(1);
    uint32_t ks_va    = pe_arg32(2);
    uint32_t buf_va   = pe_arg32(3);
    int      cch_buff = (int)(int32_t)pe_arg32(4);
    if (!buf_va || cch_buff <= 0) { pe_stdcall_ret(0u, 28u); return; }
    uint16_t* out_w = (uint16_t*)guest_to_host_checked(buf_va, (uint32_t)cch_buff * 2u, 1);
    if (!out_w) { pe_stdcall_ret(0u, 28u); return; }
    if (vk == 0xE7u /* VK_PACKET */) {
        uint16_t cp = skyrecom_input_pop_unicode_char();
        if (cp != 0u) {
            out_w[0] = cp;
            if (cch_buff > 1) out_w[1] = 0u;
            pe_stdcall_ret(1u, 28u);
            return;
        }
    }
    uint32_t n = pe_to_ascii_impl(vk, sc, ks_va, buf_va);
    if (n > 0u && cch_buff > 1) out_w[1] = 0u;
    pe_stdcall_ret(n, 28u);
}

/* KERNEL32 Win32 File Mapping (CreateFileMappingA/W, OpenFileMappingA/W, MapViewOfFile, UnmapViewOfFile) */
#define SKYRECOM_FILEMAP_HANDLE_TAG  0x62000000u
#define SKYRECOM_FILEMAP_HANDLE_MASK 0xFF000000u
#define SKYRECOM_MAX_FILE_MAPPINGS   64u

typedef struct {
    int      active;
    uint32_t handle;
    uint32_t file_handle;
    uint32_t size;
    uint32_t protect;
    uint32_t view_va;
    uint32_t view_refs;
    uint32_t handle_refs;
    char     name[128];
} skyrecom_file_map_t;

static skyrecom_file_map_t s_file_maps[SKYRECOM_MAX_FILE_MAPPINGS];

static void filemap_maybe_free_locked(skyrecom_file_map_t* m) {
    if (!m->active) return;
    if (m->handle_refs == 0u && m->view_refs == 0u) {
        if (m->view_va != 0u) {
            skyrecom_virtual_free(m->view_va, 0u, MEM_RELEASE);
            m->view_va = 0u;
        }
        m->active = 0;
        m->name[0] = '\0';
    }
}

int skyrecom_win32_pe_close_handle(uint32_t raw_handle) {
    if ((raw_handle & SKYRECOM_FILEMAP_HANDLE_MASK) != SKYRECOM_FILEMAP_HANDLE_TAG) {
        return 0;
    }
    uint32_t idx = (raw_handle & 0x00FFFFFFu);
    if (idx == 0u || idx > SKYRECOM_MAX_FILE_MAPPINGS) return 0;
    br_lock();
    skyrecom_file_map_t* m = &s_file_maps[idx - 1u];
    int ok = 0;
    if (m->active && m->handle == raw_handle && m->handle_refs > 0u) {
        m->handle_refs--;
        filemap_maybe_free_locked(m);
        ok = 1;
    }
    br_unlock();
    return ok;
}

static uint32_t pe_create_file_mapping_impl(uint32_t hFile, uint32_t flProtect,
                                            uint32_t dwMaxHigh, uint32_t dwMaxLow,
                                            const char* name_utf8) {
    uint64_t req_size = ((uint64_t)dwMaxHigh << 32) | (uint64_t)dwMaxLow;
    if (req_size == 0ULL && hFile != 0xFFFFFFFFu && hFile != 0u) {
        int64_t fsz = 0;
        if (skyrecom_get_file_size_ex((HANDLE)(uintptr_t)hFile, &fsz) && fsz > 0) {
            req_size = (uint64_t)fsz;
        }
    }
    if (req_size == 0ULL || req_size > 0x10000000ULL /* 256 MiB safety cap */) {
        skyrecom_set_last_error(87u /* ERROR_INVALID_PARAMETER */);
        return 0u;
    }

    br_lock();
    /* Check if named mapping already exists */
    if (name_utf8 && name_utf8[0] != '\0') {
        for (uint32_t i = 0u; i < SKYRECOM_MAX_FILE_MAPPINGS; ++i) {
            if (s_file_maps[i].active && s_file_maps[i].name[0] != '\0' &&
                strcmp(s_file_maps[i].name, name_utf8) == 0) {
                s_file_maps[i].handle_refs++;
                uint32_t h = s_file_maps[i].handle;
                br_unlock();
                skyrecom_set_last_error(183u /* ERROR_ALREADY_EXISTS */);
                return h;
            }
        }
    }
    int slot = -1;
    for (uint32_t i = 0u; i < SKYRECOM_MAX_FILE_MAPPINGS; ++i) {
        if (!s_file_maps[i].active) { slot = (int)i; break; }
    }
    if (slot < 0) {
        br_unlock();
        skyrecom_set_last_error(8u /* ERROR_NOT_ENOUGH_MEMORY */);
        return 0u;
    }
    skyrecom_file_map_t* m = &s_file_maps[slot];
    memset(m, 0, sizeof(*m));
    m->active      = 1;
    m->handle      = SKYRECOM_FILEMAP_HANDLE_TAG | (uint32_t)(slot + 1);
    m->file_handle = hFile;
    m->size        = (uint32_t)req_size;
    m->protect     = flProtect;
    m->handle_refs = 1u;
    if (name_utf8 && name_utf8[0] != '\0') {
        snprintf(m->name, sizeof(m->name), "%s", name_utf8);
    }
    uint32_t h = m->handle;
    br_unlock();
    skyrecom_set_last_error(0u);
    return h;
}

static void bridge_CreateFileMappingA(void) {
    uint32_t hFile    = pe_arg32(0);
    uint32_t prot     = pe_arg32(2);
    uint32_t max_hi   = pe_arg32(3);
    uint32_t max_lo   = pe_arg32(4);
    uint32_t name_va  = pe_arg32(5);
    const char* name  = name_va ? (const char*)guest_to_host_checked(name_va, 1u, 0) : NULL;
    pe_stdcall_ret(pe_create_file_mapping_impl(hFile, prot, max_hi, max_lo, name), 24u);
}

static void bridge_CreateFileMappingW(void) {
    uint32_t hFile    = pe_arg32(0);
    uint32_t prot     = pe_arg32(2);
    uint32_t max_hi   = pe_arg32(3);
    uint32_t max_lo   = pe_arg32(4);
    uint32_t name_va  = pe_arg32(5);
    char name_buf[128];
    name_buf[0] = '\0';
    if (name_va) {
        w16_to_ascii((const uint16_t*)guest_to_host_checked(name_va, 2u, 0), name_buf, sizeof(name_buf));
    }
    pe_stdcall_ret(pe_create_file_mapping_impl(hFile, prot, max_hi, max_lo, name_buf[0] ? name_buf : NULL), 24u);
}

static uint32_t pe_open_file_mapping_impl(const char* name_utf8) {
    if (!name_utf8 || !name_utf8[0]) {
        skyrecom_set_last_error(2u /* ERROR_FILE_NOT_FOUND */);
        return 0u;
    }
    br_lock();
    for (uint32_t i = 0u; i < SKYRECOM_MAX_FILE_MAPPINGS; ++i) {
        if (s_file_maps[i].active && s_file_maps[i].name[0] != '\0' &&
            strcmp(s_file_maps[i].name, name_utf8) == 0) {
            s_file_maps[i].handle_refs++;
            uint32_t h = s_file_maps[i].handle;
            br_unlock();
            skyrecom_set_last_error(0u);
            return h;
        }
    }
    br_unlock();
    skyrecom_set_last_error(2u /* ERROR_FILE_NOT_FOUND */);
    return 0u;
}

static void bridge_OpenFileMappingA(void) {
    uint32_t name_va = pe_arg32(2);
    const char* name = name_va ? (const char*)guest_to_host_checked(name_va, 1u, 0) : NULL;
    pe_stdcall_ret(pe_open_file_mapping_impl(name), 12u);
}

static void bridge_OpenFileMappingW(void) {
    uint32_t name_va = pe_arg32(2);
    char name_buf[128];
    name_buf[0] = '\0';
    if (name_va) {
        w16_to_ascii((const uint16_t*)guest_to_host_checked(name_va, 2u, 0), name_buf, sizeof(name_buf));
    }
    pe_stdcall_ret(pe_open_file_mapping_impl(name_buf), 12u);
}

/* KERNEL32!MapViewOfFile(HANDLE hMap, DWORD access, DWORD offHi, DWORD offLo, SIZE_T nBytes) */
static void bridge_MapViewOfFile(void) {
    uint32_t hMap   = pe_arg32(0);
    uint32_t off_hi = pe_arg32(2);
    uint32_t off_lo = pe_arg32(3);
    uint32_t nbytes = pe_arg32(4);
    if ((hMap & SKYRECOM_FILEMAP_HANDLE_MASK) != SKYRECOM_FILEMAP_HANDLE_TAG) {
        skyrecom_set_last_error(6u /* ERROR_INVALID_HANDLE */);
        pe_stdcall_ret(0u, 20u);
        return;
    }
    uint32_t idx = hMap & 0x00FFFFFFu;
    if (idx == 0u || idx > SKYRECOM_MAX_FILE_MAPPINGS || off_hi != 0u) {
        skyrecom_set_last_error(87u);
        pe_stdcall_ret(0u, 20u);
        return;
    }
    br_lock();
    skyrecom_file_map_t* m = &s_file_maps[idx - 1u];
    if (!m->active || m->handle != hMap || off_lo >= m->size) {
        br_unlock();
        skyrecom_set_last_error(6u);
        pe_stdcall_ret(0u, 20u);
        return;
    }
    if (m->view_va == 0u) {
        uint32_t alloc_sz = (m->size + 0xFFFu) & ~0xFFFu;
        uint32_t va = skyrecom_virtual_alloc(0u, alloc_sz, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (va == 0u) {
            br_unlock();
            skyrecom_set_last_error(8u);
            pe_stdcall_ret(0u, 20u);
            return;
        }
        m->view_va = va;
        if (m->file_handle != 0xFFFFFFFFu && m->file_handle != 0u) {
            void* dst = guest_to_host(va);
            if (dst) {
                LONG cur_hi = 0;
                DWORD cur_lo = skyrecom_set_file_pointer((HANDLE)(uintptr_t)m->file_handle, 0, &cur_hi, 1 /* FILE_CURRENT */);
                LONG zero_hi = 0;
                skyrecom_set_file_pointer((HANDLE)(uintptr_t)m->file_handle, 0, &zero_hi, 0 /* FILE_BEGIN */);
                DWORD rd = 0u;
                skyrecom_read_file((HANDLE)(uintptr_t)m->file_handle, dst, m->size, &rd, NULL);
                skyrecom_set_file_pointer((HANDLE)(uintptr_t)m->file_handle, (LONG)cur_lo, &cur_hi, 0 /* FILE_BEGIN */);
            }
        }
    }
    (void)nbytes;
    m->view_refs++;
    uint32_t ret_va = m->view_va + off_lo;
    br_unlock();
    skyrecom_set_last_error(0u);
    pe_stdcall_ret(ret_va, 20u);
}

/* KERNEL32!UnmapViewOfFile(LPCVOID lpBaseAddress) */
static void bridge_UnmapViewOfFile(void) {
    uint32_t base_va = pe_arg32(0);
    if (!base_va) { pe_stdcall_ret(0u, 4u); return; }
    br_lock();
    int found = 0;
    for (uint32_t i = 0u; i < SKYRECOM_MAX_FILE_MAPPINGS; ++i) {
        skyrecom_file_map_t* m = &s_file_maps[i];
        if (m->active && m->view_va != 0u &&
            base_va >= m->view_va && base_va < m->view_va + m->size) {
            if (m->view_refs > 0u) m->view_refs--;
            filemap_maybe_free_locked(m);
            found = 1;
            break;
        }
    }
    br_unlock();
    pe_stdcall_ret(found ? 1u : 0u, 4u);
}

/* IMM32.dll (IME disabled cleanly on Android touch/gamepad runtime) */
static void bridge_ImmGetContext(void)           { pe_stdcall_ret(0u, 4u); }
static void bridge_ImmSetCandidateWindow(void)   { pe_stdcall_ret(0u, 8u); }
static void bridge_ImmSetCompositionWindow(void) { pe_stdcall_ret(0u, 8u); }
static void bridge_ImmReleaseContext(void)       { pe_stdcall_ret(1u, 8u); }

/* Offline WinSock 1.1 / WSOCK32.dll stubs (Havok Visual Debugger in HDT) */
static void wsock_ret_err_4(void)  { pe_stdcall_ret(0xFFFFFFFFu, 4u); }
static void wsock_ret_err_8(void)  { pe_stdcall_ret(0xFFFFFFFFu, 8u); }
static void wsock_ret_err_12(void) { pe_stdcall_ret(0xFFFFFFFFu, 12u); }
static void wsock_ret_err_16(void) { pe_stdcall_ret(0xFFFFFFFFu, 16u); }
static void wsock_ret_err_20(void) { pe_stdcall_ret(0xFFFFFFFFu, 20u); }
static void wsock_ret_zero_0(void) { pe_stdcall_ret(0u, 0u); }
static void wsock_ret_zero_4(void) { pe_stdcall_ret(0u, 4u); }
static void wsock_ret_zero_8(void) { pe_stdcall_ret(0u, 8u); }
static void wsock_htons(void) {
    uint32_t v = pe_arg32(0) & 0xFFFFu;
    pe_stdcall_ret(((v & 0xFFu) << 8) | ((v >> 8) & 0xFFu), 4u);
}
static void wsock_WSAStartup(void) {
    /* int WSAStartup(WORD wVersionRequested, LPWSADATA lpWSAData)
     * Succeed cleanly with populated WSADATA so boost::asio::detail::winsock_init
     * (used by JContainers.dll for IOCP/timers) initializes without throwing
     * boost::system::system_error("winsock"), while actual socket/connect remain offline. */
    uint16_t req_ver = (uint16_t)(pe_arg32(0) & 0xFFFFu);
    uint32_t wsa_va  = pe_arg32(1);
    if (wsa_va) {
        uint8_t* wd = (uint8_t*)guest_to_host_checked(wsa_va, 400u, 1);
        if (wd) {
            memset(wd, 0, 400u);
            *(uint16_t*)(wd + 0) = req_ver ? req_ver : 0x0202u; /* wVersion */
            *(uint16_t*)(wd + 2) = 0x0202u;                     /* wHighVersion */
            snprintf((char*)(wd + 4),   257u, "WinSock 2.0");   /* szDescription */
            snprintf((char*)(wd + 261), 129u, "Running");       /* szSystemStatus */
            *(uint16_t*)(wd + 390) = 32767u;                    /* iMaxSockets */
            *(uint16_t*)(wd + 392) = 65467u;                    /* iMaxUdpDg */
        }
    }
    pe_stdcall_ret(0u, 8u);
}
static void wsock_WSAGetLastError(void) { pe_stdcall_ret(10050u, 0u); }

static recomp_func_t find_wsock_ordinal_bridge(uint16_t ord) {
    switch (ord) {
        case 1:   return wsock_ret_err_12;  /* accept */
        case 2:   return wsock_ret_err_12;  /* bind */
        case 3:   return wsock_ret_err_4;   /* closesocket */
        case 4:   return wsock_ret_err_12;  /* connect */
        case 9:   return wsock_htons;       /* htons */
        case 10:  return wsock_ret_err_4;   /* inet_addr (INADDR_NONE) */
        case 11:  return wsock_ret_zero_4;  /* inet_ntoa */
        case 12:  return wsock_ret_err_12;  /* ioctlsocket */
        case 13:  return wsock_ret_err_8;   /* listen */
        case 15:  return wsock_htons;       /* ntohs */
        case 16:  return wsock_ret_err_16;  /* recv */
        case 18:  return wsock_ret_err_20;  /* select */
        case 19:  return wsock_ret_err_16;  /* send */
        case 21:  return wsock_ret_err_20;  /* setsockopt */
        case 23:  return wsock_ret_err_12;  /* socket */
        case 52:  return wsock_ret_zero_4;  /* gethostbyname */
        case 57:  return wsock_ret_err_8;   /* gethostname */
        case 101: return wsock_ret_err_16;  /* WSAAsyncSelect */
        case 111: return wsock_WSAGetLastError;
        case 115: return wsock_WSAStartup;
        case 116: return wsock_ret_zero_0;  /* WSACleanup */
        case 151: return wsock_ret_zero_8;  /* __WSAFDIsSet */
        default:  return NULL;
    }
}

/* ============================================================================
 * Extended Bridge Table (Checked Alongside Core win32_imports.c Bridges)
 * ============================================================================ */
typedef struct {
    const char*   name;
    recomp_func_t fn;
} pe_bridge_entry_t;

static const pe_bridge_entry_t s_pe_ext_bridges[] = {
    /* Clipboard + Global memory */
    { "GlobalAlloc",                   bridge_GlobalAlloc },
    { "GlobalReAlloc",                 bridge_GlobalReAlloc },
    { "GlobalFree",                    bridge_GlobalFree },
    { "GlobalLock",                    bridge_GlobalLock },
    { "GlobalUnlock",                  bridge_GlobalUnlock },
    { "GlobalSize",                    bridge_GlobalSize },
    { "OpenClipboard",                 bridge_OpenClipboard },
    { "CloseClipboard",                bridge_CloseClipboard },
    { "EmptyClipboard",                bridge_EmptyClipboard },
    { "IsClipboardFormatAvailable",    bridge_IsClipboardFormatAvailable },
    { "GetClipboardData",              bridge_GetClipboardData },
    { "SetClipboardData",              bridge_SetClipboardData },
    /* Shell / INI / Memory / Time */
    { "SHGetFolderPathA",              bridge_SHGetFolderPathA },
    { "SHGetFolderPathW",              bridge_SHGetFolderPathW },
    { "GetPrivateProfileIntA",         bridge_GetPrivateProfileIntA },
    { "GetPrivateProfileStringA",      bridge_GetPrivateProfileStringA },
    { "GetPrivateProfileSectionA",     bridge_GetPrivateProfileSectionA },
    { "GetPrivateProfileSectionNamesA",bridge_GetPrivateProfileSectionNamesA },
    { "WritePrivateProfileStringA",    bridge_WritePrivateProfileStringA },
    { "GetPrivateProfileIntW",         bridge_GetPrivateProfileIntW },
    { "GetPrivateProfileStringW",      bridge_GetPrivateProfileStringW },
    { "GetPrivateProfileSectionW",     bridge_GetPrivateProfileSectionW },
    { "GetPrivateProfileSectionNamesW",bridge_GetPrivateProfileSectionNamesW },
    { "WritePrivateProfileStringW",    bridge_WritePrivateProfileStringW },
    { "FlushInstructionCache",         bridge_FlushInstructionCache },
    { "VirtualQuery",                  bridge_VirtualQuery },
    { "VirtualQueryEx",                bridge_VirtualQueryEx },
    { "GetTickCount64",                bridge_GetTickCount64 },
    { "GetLocalTime",                  bridge_GetLocalTime },
    { "GetSystemTime",                 bridge_GetSystemTime },
    /* FLS / SRWLock / CondVar / InitOnce / CSEx */
    { "FlsAlloc",                      bridge_FlsAlloc },
    { "FlsFree",                       bridge_FlsFree },
    { "FlsGetValue",                   bridge_FlsGetValue },
    { "FlsSetValue",                   bridge_FlsSetValue },
    { "InitializeSRWLock",             bridge_InitializeSRWLock },
    { "AcquireSRWLockExclusive",       bridge_AcquireSRWLockExclusive },
    { "ReleaseSRWLockExclusive",       bridge_ReleaseSRWLockExclusive },
    { "TryAcquireSRWLockExclusive",    bridge_TryAcquireSRWLockExclusive },
    { "AcquireSRWLockShared",          bridge_AcquireSRWLockShared },
    { "ReleaseSRWLockShared",          bridge_ReleaseSRWLockShared },
    { "TryAcquireSRWLockShared",       bridge_TryAcquireSRWLockShared },
    { "InitializeConditionVariable",   bridge_InitializeConditionVariable },
    { "WakeConditionVariable",         bridge_WakeConditionVariable },
    { "WakeAllConditionVariable",      bridge_WakeAllConditionVariable },
    { "SleepConditionVariableSRW",     bridge_SleepConditionVariableSRW },
    { "InitOnceExecuteOnce",           bridge_InitOnceExecuteOnce },
    { "InitializeCriticalSectionEx",   bridge_InitializeCriticalSectionEx },
    /* Module & Wide-char File/Dir APIs */
    { "LoadLibraryW",                  bridge_LoadLibraryW },
    { "LoadLibraryExA",                bridge_LoadLibraryExA },
    { "LoadLibraryExW",                bridge_LoadLibraryExW },
    { "GetModuleHandleExA",            bridge_GetModuleHandleExA },
    { "GetModuleHandleExW",            bridge_GetModuleHandleExW },
    { "GetModuleFileNameW",            bridge_GetModuleFileNameW },
    { "CreateFileW",                   bridge_CreateFileW },
    { "FindFirstFileExA",              bridge_FindFirstFileExA },
    { "FindFirstFileW",                bridge_FindFirstFileW },
    { "FindFirstFileExW",              bridge_FindFirstFileExW },
    { "FindNextFileW",                 bridge_FindNextFileW },
    /* PSAPI / K32 Process Module Inspection */
    { "GetModuleInformation",          bridge_GetModuleInformation },
    { "K32GetModuleInformation",       bridge_GetModuleInformation },
    { "EnumProcessModules",            bridge_EnumProcessModules },
    { "K32EnumProcessModules",         bridge_EnumProcessModules },
    { "EnumProcessModulesEx",          bridge_EnumProcessModulesEx },
    { "K32EnumProcessModulesEx",       bridge_EnumProcessModulesEx },
    { "GetModuleBaseNameA",            bridge_GetModuleBaseNameA },
    { "K32GetModuleBaseNameA",         bridge_GetModuleBaseNameA },
    { "GetModuleBaseNameW",            bridge_GetModuleBaseNameW },
    { "K32GetModuleBaseNameW",         bridge_GetModuleBaseNameW },
    { "GetModuleFileNameExA",          bridge_GetModuleFileNameExA },
    { "K32GetModuleFileNameExA",       bridge_GetModuleFileNameExA },
    { "GetModuleFileNameExW",          bridge_GetModuleFileNameExW },
    { "K32GetModuleFileNameExW",       bridge_GetModuleFileNameExW },
    { "GetFileAttributesW",            bridge_GetFileAttributesW },
    { "GetFileAttributesExW",          bridge_GetFileAttributesExW },
    { "CreateDirectoryW",              bridge_CreateDirectoryW },
    { "DeleteFileW",                   bridge_DeleteFileW },
    { "MoveFileW",                     bridge_MoveFileW },
    { "MoveFileExW",                   bridge_MoveFileExW },
    { "CopyFileW",                     bridge_CopyFileW },
    { "GetCurrentDirectoryW",          bridge_GetCurrentDirectoryW },
    { "GetTempPathA",                  bridge_GetTempPathA },
    { "GetTempPathW",                  bridge_GetTempPathW },
    { "OutputDebugStringW",            bridge_OutputDebugStringW },
    { "GetEnvironmentVariableW",       bridge_GetEnvironmentVariableW },
    /* Version & System */
    { "GetVersion",                    bridge_GetVersion },
    { "GetVersionExA",                 bridge_GetVersionExA },
    { "GetVersionExW",                 bridge_GetVersionExW },
    { "GetNativeSystemInfo",           bridge_GetNativeSystemInfo },
    { "GetProcessAffinityMask",        bridge_GetProcessAffinityMask },
    { "SetThreadAffinityMask",         bridge_SetThreadAffinityMask },
    { "GetCurrentProcessorNumber",     bridge_GetCurrentProcessorNumber },
    { "IsDebuggerPresent",             bridge_IsDebuggerPresent },
    { "CheckRemoteDebuggerPresent",    bridge_CheckRemoteDebuggerPresent },
    { "GetFileVersionInfoSizeA",       bridge_GetFileVersionInfoSizeA },
    { "GetFileVersionInfoSizeW",       bridge_GetFileVersionInfoSizeW },
    { "GetFileVersionInfoA",           bridge_GetFileVersionInfoA },
    { "GetFileVersionInfoW",           bridge_GetFileVersionInfoW },
    { "VerQueryValueA",                bridge_VerQueryValueA },
    { "VerQueryValueW",                bridge_VerQueryValueW },
    /* lstr* */
    { "lstrlenA",                      bridge_lstrlenA },
    { "lstrlenW",                      bridge_lstrlenW },
    { "lstrcpyA",                      bridge_lstrcpyA },
    { "lstrcpynA",                     bridge_lstrcpynA },
    { "lstrcatA",                      bridge_lstrcatA },
    { "lstrcmpA",                      bridge_lstrcmpA },
    { "lstrcmpiA",                     bridge_lstrcmpiA },
    /* Extended KERNEL32 / SHLWAPI / ADVAPI32 / COMDLG32 / USER32 / D3DX9 */
    { "EncodePointer",                 bridge_EncodePointer },
    { "DecodePointer",                 bridge_DecodePointer },
    { "GetStartupInfoW",               bridge_GetStartupInfoW },
    { "GetCommandLineW",               bridge_GetCommandLineW },
    { "CreateEventW",                  bridge_CreateEventW },
    { "CreateSemaphoreW",              bridge_CreateSemaphoreW },
    { "WaitForSingleObjectEx",         bridge_WaitForSingleObjectEx },
    { "SignalObjectAndWait",           bridge_SignalObjectAndWait },
    { "SwitchToThread",                bridge_SwitchToThread },
    { "AreFileApisANSI",               bridge_AreFileApisANSI },
    { "DuplicateHandle",               bridge_DuplicateHandle },
    { "GetLogicalProcessorInformation",bridge_GetLogicalProcessorInformation },
    { "GetLogicalProcessorInformationEx", bridge_GetLogicalProcessorInformationEx },
    { "GetNumaHighestNodeNumber",      bridge_GetNumaHighestNodeNumber },
    { "GetThreadGroupAffinity",        bridge_GetThreadGroupAffinity },
    { "SetThreadGroupAffinity",        bridge_SetThreadGroupAffinity },
    { "GetCurrentProcessorNumberEx",   bridge_GetCurrentProcessorNumberEx },
    { "GetActiveProcessorGroupCount",  bridge_GetActiveProcessorGroupCount },
    { "GetMaximumProcessorGroupCount", bridge_GetMaximumProcessorGroupCount },
    { "GetActiveProcessorCount",       bridge_GetActiveProcessorCount },
    { "GetMaximumProcessorCount",      bridge_GetMaximumProcessorCount },
    { "FlushProcessWriteBuffers",      bridge_FlushProcessWriteBuffers },
    { "SetThreadStackGuarantee",       bridge_SetThreadStackGuarantee },
    { "CreateEventExW",                bridge_CreateEventExW },
    { "CreateSemaphoreExW",            bridge_CreateSemaphoreExW },
    { "RegisterTraceGuidsW",           bridge_RegisterTraceGuidsW },
    { "UnregisterTraceGuids",          bridge_UnregisterTraceGuids },
    { "TraceEvent",                    bridge_TraceEvent },
    { "GetTraceLoggerHandle",          bridge_GetTraceLoggerHandle },
    { "GetTraceEnableLevel",           bridge_GetTraceEnableLevel },
    { "GetTraceEnableFlags",           bridge_GetTraceEnableFlags },
    { "CreateThreadpoolTimer",         bridge_CreateThreadpoolTimer },
    { "SetThreadpoolTimer",            bridge_SetThreadpoolTimer },
    { "WaitForThreadpoolTimerCallbacks", bridge_WaitForThreadpoolTimerCallbacks },
    { "CloseThreadpoolTimer",          bridge_CloseThreadpoolTimer },
    { "CreateThreadpoolWait",          bridge_CreateThreadpoolWait },
    { "SetThreadpoolWait",             bridge_SetThreadpoolWait },
    { "WaitForThreadpoolWaitCallbacks", bridge_WaitForThreadpoolWaitCallbacks },
    { "CloseThreadpoolWait",           bridge_CloseThreadpoolWait },
    { "FreeLibraryWhenCallbackReturns", bridge_FreeLibraryWhenCallbackReturns },
    { "GetThreadTimes",                bridge_GetThreadTimes },
    { "FreeLibraryAndExitThread",      bridge_FreeLibraryAndExitThread },
    { "ReadConsoleW",                  bridge_ReadConsoleW },
    { "EnumSystemLocalesW",            bridge_EnumSystemLocalesW },
    { "GetDateFormatW",                bridge_GetDateFormatW },
    { "GetTimeFormatW",                bridge_GetTimeFormatW },
    { "InitializeSListHead",           bridge_InitializeSListHead },
    { "InterlockedPushEntrySList",     bridge_InterlockedPushEntrySList },
    { "InterlockedPopEntrySList",      bridge_InterlockedPopEntrySList },
    { "InterlockedFlushSList",         bridge_InterlockedFlushSList },
    { "QueryDepthSList",               bridge_QueryDepthSList },
    { "CreateTimerQueue",              bridge_CreateTimerQueue },
    { "CreateTimerQueueTimer",         bridge_CreateTimerQueueTimer },
    { "ChangeTimerQueueTimer",         bridge_ChangeTimerQueueTimer },
    { "DeleteTimerQueueTimer",         bridge_DeleteTimerQueueTimer },
    { "RegisterWaitForSingleObject",   bridge_RegisterWaitForSingleObject },
    { "UnregisterWait",                bridge_UnregisterWait },
    { "UnregisterWaitEx",              bridge_UnregisterWaitEx },
    { "GetThreadContext",              bridge_GetThreadContext },
    { "SetThreadContext",              bridge_SetThreadContext },
    { "RtlUnwind",                     bridge_RtlUnwind },
    { "PathCombineA",                  bridge_PathCombineA },
    { "PathAppendA",                   bridge_PathAppendA },
    { "PathRemoveFileSpecA",           bridge_PathRemoveFileSpecA },
    { "SystemFunction036",             bridge_SystemFunction036 },
    { "GetOpenFileNameA",              bridge_GetOpenFileNameA },
    { "GetSaveFileNameA",              bridge_GetSaveFileNameA },
    { "SetWindowsHookExW",             bridge_SetWindowsHookExW },
    /* SKSE Plugin Compatibility Expansion (FISS, MinimalHUD, CobbBugFixes, LoadGameFix, havok_fix) */
    { "HeapValidate",                  bridge_HeapValidate },
    { "HeapQueryInformation",          bridge_HeapQueryInformation },
    { "SetConsoleCtrlHandler",         bridge_SetConsoleCtrlHandler },
    { "FatalAppExitA",                 bridge_FatalAppExitA },
    { "FatalAppExitW",                 bridge_FatalAppExitW },
    { "SetProcessAffinityMask",        bridge_SetProcessAffinityMask },
    { "IsBadReadPtr",                  bridge_IsBadReadPtr },
    { "IsBadWritePtr",                 bridge_IsBadWritePtr },
    { "IsBadCodePtr",                  bridge_IsBadCodePtr },
    { "IsBadStringPtrA",               bridge_IsBadStringPtrA },
    { "IsBadStringPtrW",               bridge_IsBadStringPtrW },
    { "MoveFileExA",                   bridge_MoveFileExA },
    { "ReplaceFileA",                  bridge_ReplaceFileA },
    { "ReplaceFileW",                  bridge_ReplaceFileW },
    { "OpenProcess",                   bridge_OpenProcess },
    { "WriteProcessMemory",            bridge_WriteProcessMemory },
    { "ReadProcessMemory",             bridge_ReadProcessMemory },
    { "MapVirtualKeyW",                bridge_MapVirtualKeyW },
    { "MapVirtualKeyExA",              bridge_MapVirtualKeyExA },
    { "MapVirtualKeyExW",              bridge_MapVirtualKeyExW },
    { "ToAscii",                       bridge_ToAscii },
    { "ToAsciiEx",                     bridge_ToAsciiEx },
    /* SKSE Plugin Compatibility Wave 2 (QuickLootIELE, TrueHUD LE) */
    { "GetFileSize",                   bridge_GetFileSize },
    { "IsDBCSLeadByte",                bridge_IsDBCSLeadByte },
    { "RtlCaptureStackBackTrace",      bridge_RtlCaptureStackBackTrace },
    { "LCMapStringEx",                 bridge_LCMapStringEx },
    { "GetKeyNameTextW",               bridge_GetKeyNameTextW },
    { "DefWindowProcW",                bridge_DefWindowProcW },
    { "GetMessageExtraInfo",           bridge_GetMessageExtraInfo },
    { "LoadCursorA",                   bridge_LoadCursorA },
    { "GetCapture",                    bridge_GetCapture },
    { "SetCapture",                    bridge_SetCapture },
    { "ReleaseCapture",                bridge_ReleaseCapture },
    { "TrackMouseEvent",               bridge_TrackMouseEvent },
    { "IsWindowUnicode",               bridge_IsWindowUnicode },
    { "SetCursorPos",                  bridge_SetCursorPos },
    /* SKSE Plugin Compatibility Wave 3 (PapyrusUtil/StorageUtil, Fuz Ro D'oh, JContainers, AddItemMenu, moreHUD) */
    { "WritePrivateProfileSectionA",   bridge_WritePrivateProfileSectionA },
    { "DeviceIoControl",               bridge_DeviceIoControl },
    { "GetFullPathNameW",              bridge_GetFullPathNameW },
    { "RemoveDirectoryW",              bridge_RemoveDirectoryW },
    { "GetDriveTypeW",                 bridge_GetDriveTypeW },
    { "GetTempFileNameA",              bridge_GetTempFileNameA },
    { "WaitForMultipleObjectsEx",      bridge_WaitForMultipleObjectsEx },
    { "VerSetConditionMask",           bridge_VerSetConditionMask },
    { "VerifyVersionInfoA",            bridge_VerifyVersionInfoA },
    { "SetErrorMode",                  bridge_SetErrorMode },
    { "GetThreadPriority",             bridge_GetThreadPriority },
    { "OpenThread",                    bridge_OpenThread },
    { "TerminateThread",               bridge_TerminateThread },
    { "QueueUserAPC",                  bridge_QueueUserAPC },
    { "DebugBreak",                    bridge_DebugBreak },
    { "CreateIoCompletionPort",        bridge_CreateIoCompletionPort },
    { "PostQueuedCompletionStatus",    bridge_PostQueuedCompletionStatus },
    { "GetQueuedCompletionStatus",     bridge_GetQueuedCompletionStatus },
    { "CreateWaitableTimerA",          bridge_CreateWaitableTimerA },
    { "SetWaitableTimer",              bridge_SetWaitableTimer },
    { "CreatePipe",                    bridge_CreatePipe },
    { "CreateProcessA",                bridge_CreateProcessA },
    { "GetExitCodeProcess",            bridge_GetExitCodeProcess },
    { "GetConsoleScreenBufferInfo",    bridge_GetConsoleScreenBufferInfo },
    { "SetConsoleTextAttribute",       bridge_SetConsoleTextAttribute },
    { "CryptAcquireContextA",          bridge_CryptAcquireContextA },
    { "CryptGenRandom",                bridge_CryptGenRandom },
    { "CryptReleaseContext",           bridge_CryptReleaseContext },
    { "WSAStartup",                    wsock_WSAStartup },
    { "WSACleanup",                    wsock_ret_zero_0 },
    { "D3DXQuaternionMultiply",        bridge_D3DXQuaternionMultiply },
    { "D3DXMatrixRotationQuaternion",  bridge_D3DXMatrixRotationQuaternion },
    { "D3DXQuaternionRotationMatrix",  bridge_D3DXQuaternionRotationMatrix },
    { "D3DXMatrixPerspectiveFovLH",    bridge_D3DXMatrixPerspectiveFovLH },
    { "D3DXMatrixRotationYawPitchRoll",bridge_D3DXMatrixRotationYawPitchRoll },
    { "D3DXMatrixLookAtLH",            bridge_D3DXMatrixLookAtLH },
    { "D3DXMatrixScaling",             bridge_D3DXMatrixScaling },
    { "D3DXCreateTexture",             bridge_D3DXCreateTexture },
    { "D3DXCreateEffect",              bridge_D3DXCreateEffect },
    { "D3DXSaveTextureToFileA",        bridge_D3DXSaveTextureToFileA },
    /* dbghelp.dll */
    { "SymInitialize",                 bridge_SymInitialize },
    { "SymCleanup",                    bridge_SymCleanup },
    { "SymGetOptions",                 bridge_SymGetOptions },
    { "SymSetOptions",                 bridge_SymSetOptions },
    { "SymRefreshModuleList",          bridge_SymRefreshModuleList },
    { "SymGetSymFromAddr",             bridge_SymGetSymFromAddr },
    { "SymGetSymFromAddr64",           bridge_SymGetSymFromAddr64 },
    { "SymFromAddr",                   bridge_SymFromAddr },
    { "SymGetLineFromAddr",            bridge_SymGetLineFromAddr },
    { "SymGetLineFromAddr64",          bridge_SymGetLineFromAddr64 },
    { "StackWalk",                     bridge_StackWalk },
    { "StackWalk64",                   bridge_StackWalk64 },
    { "SymFunctionTableAccess",        bridge_SymFunctionTableAccess },
    { "SymFunctionTableAccess64",      bridge_SymFunctionTableAccess64 },
    { "SymGetModuleBase",              bridge_SymGetModuleBase },
    { "SymGetModuleBase64",            bridge_SymGetModuleBase64 },
    { "MiniDumpWriteDump",             bridge_MiniDumpWriteDump },
    { "UnDecorateSymbolName",          bridge_UnDecorateSymbolName },
    /* SKSE Plugin Compatibility Wave 4 (KHA-OS v5 / Dear ImGui DX9 / WndProc / FileMapping / IMM32) */
    { "PtInRect",                      bridge_PtInRect },
    { "GetAncestor",                   bridge_GetAncestor },
    { "GetKeyboardState",              bridge_GetKeyboardState },
    { "SetWindowLongA",                bridge_SetWindowLongA },
    { "SetWindowLongW",                bridge_SetWindowLongA },
    { "CallWindowProcA",               bridge_CallWindowProcA },
    { "CallWindowProcW",               bridge_CallWindowProcA },
    { "ToUnicodeEx",                   bridge_ToUnicodeEx },
    { "CreateFileMappingA",            bridge_CreateFileMappingA },
    { "CreateFileMappingW",            bridge_CreateFileMappingW },
    { "OpenFileMappingA",              bridge_OpenFileMappingA },
    { "OpenFileMappingW",              bridge_OpenFileMappingW },
    { "MapViewOfFile",                 bridge_MapViewOfFile },
    { "UnmapViewOfFile",               bridge_UnmapViewOfFile },
    { "ImmGetContext",                 bridge_ImmGetContext },
    { "ImmSetCandidateWindow",         bridge_ImmSetCandidateWindow },
    { "ImmSetCompositionWindow",       bridge_ImmSetCompositionWindow },
    { "ImmReleaseContext",             bridge_ImmReleaseContext },
    /* Core __cdecl CRT / UCRT */
    { "malloc",                        crt_malloc },
    { "calloc",                        crt_calloc },
    { "realloc",                       crt_realloc },
    { "free",                          crt_free },
    { "_msize",                        crt_msize },
    { "??2@YAPAXI@Z",                  crt_malloc },
    { "??_U@YAPAXI@Z",                 crt_malloc },
    { "??3@YAXPAX@Z",                  crt_free },
    { "??_V@YAXPAX@Z",                 crt_free },
    { "memcpy",                        crt_memcpy },
    { "memmove",                       crt_memmove },
    { "memset",                        crt_memset },
    { "memcmp",                        crt_memcmp },
    { "memchr",                        crt_memchr },
    { "strlen",                        crt_strlen },
    { "strnlen",                       crt_strnlen },
    { "strcpy",                        crt_strcpy },
    { "strncpy",                       crt_strncpy },
    { "strcat",                        crt_strcat },
    { "strcmp",                        crt_strcmp },
    { "strncmp",                       crt_strncmp },
    { "_stricmp",                      crt_stricmp },
    { "_strnicmp",                     crt_strnicmp },
    { "strchr",                        crt_strchr },
    { "strrchr",                       crt_strrchr },
    { "strstr",                        crt_strstr },
    { "wcslen",                        crt_wcslen },
    { "atoi",                          crt_atoi },
    { "atol",                          crt_atoi },
    { "strtol",                        crt_strtol },
    { "strtoul",                       crt_strtoul },
    { "strtod",                        crt_strtod },
    { "_initterm",                     crt_initterm },
    { "_initterm_e",                   crt_initterm_e },
    { "_purecall",                     crt_noop_zero },
    { "atexit",                        crt_noop_zero },
    { "_onexit",                       crt_onexit },
    { "__dllonexit",                   crt_onexit },
    { "_lock",                         crt_noop_zero },
    { "_unlock",                       crt_noop_zero },
    { "_errno",                        crt_errno },
    { "sin",                           crt_sin },
    { "cos",                           crt_cos },
    { "tan",                           crt_tan },
    { "asin",                          crt_asin },
    { "acos",                          crt_acos },
    { "atan",                          crt_atan },
    { "atan2",                         crt_atan2 },
    { "sqrt",                          crt_sqrt },
    { "pow",                           crt_pow },
    { "exp",                           crt_exp },
    { "log",                           crt_log },
    { "log10",                         crt_log10 },
    { "floor",                         crt_floor },
    { "ceil",                          crt_ceil },
    { "fabs",                          crt_fabs },
    { "fmod",                          crt_fmod },
    { "_ftol2",                        crt_ftol2 },
    { "_ftol2_sse",                    crt_ftol2 },
};

/* O(1) open-addressed FNV-1a lookup index for s_pe_ext_bridges (built once lazily, 0 runtime lock) */
#define PE_EXT_HASH_CAP 1024u
static int16_t s_pe_ext_hash[PE_EXT_HASH_CAP];
static int     s_pe_ext_hash_ready = 0;

static inline uint32_t pe_ext_fnv1a(const char* s) {
    uint32_t h = 2166136261u;
    while (*s) {
        h ^= (uint8_t)*s++;
        h *= 16777619u;
    }
    return h;
}

static void pe_ext_hash_ensure_init(void) {
    if (__builtin_expect(__atomic_load_n(&s_pe_ext_hash_ready, __ATOMIC_ACQUIRE) != 0, 1)) {
        return;
    }
    br_lock();
    if (!s_pe_ext_hash_ready) {
        for (uint32_t i = 0u; i < PE_EXT_HASH_CAP; ++i) s_pe_ext_hash[i] = -1;
        size_t n = sizeof(s_pe_ext_bridges) / sizeof(s_pe_ext_bridges[0]);
        for (size_t i = 0; i < n; ++i) {
            uint32_t slot = pe_ext_fnv1a(s_pe_ext_bridges[i].name) & (PE_EXT_HASH_CAP - 1u);
            while (s_pe_ext_hash[slot] >= 0) {
                slot = (slot + 1u) & (PE_EXT_HASH_CAP - 1u);
            }
            s_pe_ext_hash[slot] = (int16_t)i;
        }
        __atomic_store_n(&s_pe_ext_hash_ready, 1, __ATOMIC_RELEASE);
    }
    br_unlock();
}

static recomp_func_t find_pe_ext_bridge(const char* name) {
    if (!name || !*name) return NULL;
    pe_ext_hash_ensure_init();
    uint32_t slot = pe_ext_fnv1a(name) & (PE_EXT_HASH_CAP - 1u);
    for (uint32_t probe = 0u; probe < PE_EXT_HASH_CAP; ++probe) {
        int16_t idx = s_pe_ext_hash[slot];
        if (idx < 0) return NULL;
        if (strcmp(s_pe_ext_bridges[idx].name, name) == 0) {
            return s_pe_ext_bridges[idx].fn;
        }
        slot = (slot + 1u) & (PE_EXT_HASH_CAP - 1u);
    }
    return NULL;
}

/* ============================================================================
 * Canonical Win32/CRT Thunk Table (0x7E020000..0x7E030000)
 * + Diagnostic Unbridged Thunk Table (0x7E030000..0x7E034000)
 * ============================================================================ */
typedef struct {
    recomp_func_t fn;
    uint32_t      thunk_va;
} canonical_thunk_t;

static canonical_thunk_t s_canon_thunks[SKYRECOM_WIN32_THUNK_SLOTS];
static uint32_t          s_canon_count = 0u;

static char     s_unbridged_labels[SKYRECOM_UNBRIDGED_THUNK_SLOTS][96];
static uint32_t s_unbridged_count = 0u;

static void bridge_unbridged_missing_import(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    const char* lbl = skyrecom_win32_get_unbridged_label(ctx->cur_func);
    fprintf(stderr,
            "[SKYRECOM:PE32:FATAL] Unbridged Win32/CRT import '%s' invoked (va=0x%08X esp=0x%08X)\n",
            lbl ? lbl : "?", ctx->cur_func, SKYRECOM_REG_ESP(ctx));
    fflush(stderr);
    skyrecom_fatal_unresolved_target(ctx->cur_func, ctx->cur_func,
                                     SKYRECOM_CALL_IMPORT, lbl ? lbl : "Unbridged PE32 DLL import invoked");
}

int skyrecom_win32_pe_bridges_init(void) {
    br_lock();
    memset(s_canon_thunks, 0, sizeof(s_canon_thunks));
    s_canon_count = 0u;
    memset(s_unbridged_labels, 0, sizeof(s_unbridged_labels));
    s_unbridged_count = 0u;
    s_guest_errno_va = 0u;
    s_guest_cmdline_w_va = 0u;
    s_clip_guest_va = 0u;
    br_unlock();
    return 0;
}

void skyrecom_win32_pe_bridges_cleanup(void) {
    skyrecom_win32_pe_bridges_init();
}

uint32_t skyrecom_win32_resolve_import_va(const char* dll_name, const char* proc_name,
                                          uint16_t ordinal, int alloc_unbridged) {
    recomp_func_t br = NULL;
    if (proc_name && *proc_name) {
        /* 1. Check extended PE/CRT bridges first (allows wide/CRT overrides) */
        br = find_pe_ext_bridge(proc_name);
        /* 2. Fall back to core ~220 bridges in win32_imports.c */
        if (!br) {
            br = skyrecom_win32_find_core_bridge(proc_name);
        }
    } else if (ordinal != 0u && dll_name) {
        const char* db = strip_dir_name(dll_name);
        if (ci_cmp(db, "wsock32.dll") == 0 || ci_cmp(db, "ws2_32.dll") == 0) {
            br = find_wsock_ordinal_bridge(ordinal);
        }
    }

    if (br != NULL) {
        br_lock();
        for (uint32_t i = 0u; i < s_canon_count; ++i) {
            if (s_canon_thunks[i].fn == br) {
                uint32_t va = s_canon_thunks[i].thunk_va;
                br_unlock();
                return va;
            }
        }
        if (s_canon_count >= SKYRECOM_WIN32_THUNK_SLOTS) {
            br_unlock();
            return 0u;
        }
        uint32_t slot = s_canon_count++;
        uint32_t va   = SKYRECOM_WIN32_THUNK_BASE + slot * 4u;
        s_canon_thunks[slot].fn       = br;
        s_canon_thunks[slot].thunk_va = va;
        br_unlock();
        skyrecom_dispatcher_register_import(va, br);
        return va;
    }

    if (!alloc_unbridged) return 0u;

    char label[96];
    const char* dbase = dll_name ? strip_dir_name(dll_name) : "?";
    if (proc_name && *proc_name) {
        snprintf(label, sizeof(label), "%s!%s", dbase, proc_name);
    } else {
        snprintf(label, sizeof(label), "%s!#%u", dbase, (unsigned)ordinal);
    }

    br_lock();
    for (uint32_t i = 0u; i < s_unbridged_count; ++i) {
        if (strcmp(s_unbridged_labels[i], label) == 0) {
            uint32_t va = SKYRECOM_UNBRIDGED_THUNK_BASE + i * 4u;
            br_unlock();
            return va;
        }
    }
    if (s_unbridged_count >= SKYRECOM_UNBRIDGED_THUNK_SLOTS) {
        br_unlock();
        return 0u;
    }
    uint32_t slot = s_unbridged_count++;
    uint32_t va   = SKYRECOM_UNBRIDGED_THUNK_BASE + slot * 4u;
    snprintf(s_unbridged_labels[slot], sizeof(s_unbridged_labels[slot]), "%s", label);
    br_unlock();

    skyrecom_dispatcher_register_import(va, bridge_unbridged_missing_import);
    fprintf(stderr, "[SKYRECOM:PE32] MISSING IMPORT: %s -> diagnostic thunk 0x%08X\n", label, va);
    return va;
}

const char* skyrecom_win32_get_unbridged_label(uint32_t thunk_va) {
    if (thunk_va < SKYRECOM_UNBRIDGED_THUNK_BASE || thunk_va >= SKYRECOM_UNBRIDGED_THUNK_LIMIT) {
        return NULL;
    }
    uint32_t slot = (thunk_va - SKYRECOM_UNBRIDGED_THUNK_BASE) >> 2;
    if (slot >= s_unbridged_count) return NULL;
    return s_unbridged_labels[slot];
}

uint32_t skyrecom_win32_get_canonical_thunk_count(void) { return s_canon_count; }
uint32_t skyrecom_win32_get_unbridged_thunk_count(void) { return s_unbridged_count; }
