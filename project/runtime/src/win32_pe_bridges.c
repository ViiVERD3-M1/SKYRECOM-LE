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
#include <ctype.h>
#include <math.h>
#include <time.h>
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
#include <sys/statvfs.h>
#include <sys/time.h>
#include <unistd.h>
#if defined(__linux__) || defined(__ANDROID__)
#include <sys/syscall.h>
#include <linux/futex.h>
#endif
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

static inline void pe_cdecl_ret64(uint64_t ret_val) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    SKYRECOM_REG_EAX(ctx) = (uint32_t)(ret_val & 0xFFFFFFFFu);
    SKYRECOM_REG_EDX(ctx) = (uint32_t)(ret_val >> 32);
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

static void bridge_SHGetKnownFolderPath(void) {
    /* HRESULT SHGetKnownFolderPath(REFKNOWNFOLDERID rfid, DWORD dwFlags, HANDLE hToken, PWSTR* ppszPath) */
    uint32_t rfid_va = pe_arg32(0);
    uint32_t out_va  = pe_arg32(3);
    uint32_t* pp_out = out_va ? (uint32_t*)guest_to_host_checked(out_va, 4u, 1) : NULL;
    if (!pp_out) { pe_stdcall_ret(0x80070057u, 16u); return; } /* E_INVALIDARG */
    *pp_out = 0u;
    const char* path = "C:\\SKYRECOM\\Documents";
    const uint8_t* guid = rfid_va ? (const uint8_t*)guest_to_host_checked(rfid_va, 16u, 0) : NULL;
    if (guid) {
        /* FOLDERID_LocalAppData {F1B32785-6FBA-4FCF-9D55-7B8E7F157091}
         * FOLDERID_RoamingAppData {3EB685DB-65F9-4CF6-A03A-E3EF65729F3D}
         * FOLDERID_ProgramData {62AB5D82-FDC1-4DC3-A9DD-070D1D495D97} */
        uint32_t d1 = 0u;
        memcpy(&d1, guid, 4u);
        if (d1 == 0xF1B32785u || d1 == 0x3EB685DBu || d1 == 0x62AB5D82u) {
            path = "C:\\SKYRECOM\\AppData\\Local";
        }
    }
    size_t len = strlen(path);
    uint32_t buf_va = skyrecom_heap_alloc(skyrecom_get_process_heap(), 0u, (uint32_t)((len + 1u) * 2u));
    if (!buf_va) { pe_stdcall_ret(0x8007000Eu, 16u); return; } /* E_OUTOFMEMORY */
    uint16_t* dst = (uint16_t*)guest_to_host_checked(buf_va, (uint32_t)((len + 1u) * 2u), 1);
    if (!dst) {
        skyrecom_heap_free(skyrecom_get_process_heap(), 0u, buf_va);
        pe_stdcall_ret(0x8007000Eu, 16u);
        return;
    }
    ascii_to_w16(path, dst, len + 1u);
    *pp_out = buf_va;
    pe_stdcall_ret(0u, 16u); /* S_OK */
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
    uint32_t max_region = (k_user_limit - page < 0x04000000u) ? (k_user_limit - page) : 0x04000000u;

    /* Lock-free O(1) exec-range boundary computation + 8-page-wide s_page_perm[] scan:
     * eliminates 16,384-iteration 4 KiB loops & pe_lock() contention in hot SKSE VirtualQuery callers! */
    int x = 0;
    uint32_t exec_bound = 0xFFFFFFFFu;
    if (page >= SKYRECOM_TEXT_BASE_VA && page < SKYRECOM_TEXT_END_VA) {
        x = 1;
        exec_bound = SKYRECOM_TEXT_END_VA;
    } else if (skyrecom_pe_dll_exec_span_fast(page, &exec_bound)) {
        x = 1;
    } else if (page < SKYRECOM_TEXT_BASE_VA && SKYRECOM_TEXT_BASE_VA < exec_bound) {
        exec_bound = SKYRECOM_TEXT_BASE_VA;
    }
    if (exec_bound > page) {
        uint32_t exec_span = (exec_bound - page) & ~0xFFFu;
        if (exec_span < 0x1000u) exec_span = 0x1000u;
        if (exec_span < max_region) max_region = exec_span;
    }

    int r = 0, w = 0;
    uint32_t region_size = skyrecom_memory_query_perm_span(page, max_region, &r, &w);
    if (region_size == 0u) region_size = 0x1000u;

    uint32_t prot = PAGE_NOACCESS;
    if (x)      prot = w ? PAGE_EXECUTE_READWRITE : PAGE_EXECUTE_READ;
    else if (w) prot = PAGE_READWRITE;
    else if (r) prot = PAGE_READONLY;

    uint32_t mod_base = skyrecom_pe_dll_find_image_base_fast(page);
    uint32_t alloc_base = mod_base ? mod_base : ((page >= 0x00400000u && page < 0x01D88000u) ? 0x00400000u : page);
    mbi[0] = page;                                        /* BaseAddress */
    mbi[1] = r ? alloc_base : 0u;                         /* AllocationBase (0 for MEM_FREE) */
    mbi[2] = r ? prot : 0u;                               /* AllocationProtect */
    mbi[3] = region_size;                                 /* RegionSize */
    mbi[4] = r ? MEM_COMMIT : MEM_FREE;                   /* State */
    mbi[5] = prot;                                        /* Protect */
    mbi[6] = !r ? 0u : ((mod_base || alloc_base == 0x00400000u) ? 0x01000000u : 0x00020000u); /* MEM_IMAGE / MEM_PRIVATE */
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
            ++spins;
            if (spins == 100000u) {
                fprintf(stderr, "[SKYRECOM:SRW:SPIN] AcquireSRWLockExclusive va=0x%08X val=0x%08X\n", va, expected);
                fflush(stderr);
            }
            expected = 0u;
            if (spins <= 32u) {
#if defined(__aarch64__)
                __asm__ __volatile__("yield" ::: "memory");
#endif
                continue;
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
            ++spins;
            if (spins == 100000u) {
                fprintf(stderr, "[SKYRECOM:SRW:SPIN] AcquireSRWLockShared va=0x%08X val=0x%08X\n", va, cur);
                fflush(stderr);
            }
            if (spins <= 32u) {
#if defined(__aarch64__)
                __asm__ __volatile__("yield" ::: "memory");
#endif
                continue;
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
static void crt_strtof(void) {
    uint32_t sv = pe_arg32(0), endv = pe_arg32(1);
    const char* s = (const char*)guest_to_host_checked(sv, 1u, 0);
    char* ep = NULL;
    float v = s ? strtof(s, &ep) : 0.0f;
    if (endv && s && ep) {
        uint32_t* out = (uint32_t*)guest_to_host_checked(endv, 4u, 1);
        if (out) *out = sv + (uint32_t)(ep - s);
    }
    pe_cdecl_ret_f64((double)v);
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
static uint32_t s_guest_iob_va = 0u;
static uint32_t s_guest_mb_cur_max_va = 0u;
static uint32_t s_guest_pctype_ptr_va = 0u;
static uint32_t s_guest_locale_va = 0u;
static uint32_t s_guest_fmode_va = 0u;
static uint32_t s_guest_commode_va = 0u;
static uint32_t s_guest_c_str_va = 0u;
static uint32_t s_guest_dot_va = 0u;
static uint32_t s_guest_empty_va = 0u;
static uint32_t s_guest_vcrt_exc_va = 0u;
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

/* ============================================================================
 * Wave 7 SKSE / MSVC / Toolhelp32 Snapshot Pool (handles 0x63000001..0x63000010)
 * ============================================================================ */
#define SKYRECOM_TOOLHELP_HANDLE_MASK 0xFF000000u
#define SKYRECOM_TOOLHELP_HANDLE_TAG  0x63000000u
#define SKYRECOM_MAX_TOOLHELP_SNAPS   16u

typedef struct {
    int      active;
    uint32_t handle;
    uint32_t flags;
    uint32_t pid;
    uint32_t mod_count;
    uint32_t mod_cursor;
    uint32_t mod_handles[SKYRECOM_MAX_GUEST_DLLS + 1u]; /* [0] = SKYRECOM_HMOD_TESV */
    uint32_t thd_cursor;
} skyrecom_toolhelp_snap_t;

static skyrecom_toolhelp_snap_t s_th32_snaps[SKYRECOM_MAX_TOOLHELP_SNAPS];

int skyrecom_win32_pe_close_handle(uint32_t raw_handle) {
    if ((raw_handle & SKYRECOM_TOOLHELP_HANDLE_MASK) == SKYRECOM_TOOLHELP_HANDLE_TAG) {
        uint32_t idx = (raw_handle & 0x00FFFFFFu);
        if (idx == 0u || idx > SKYRECOM_MAX_TOOLHELP_SNAPS) return 0;
        br_lock();
        skyrecom_toolhelp_snap_t* sn = &s_th32_snaps[idx - 1u];
        int ok = (sn->active && sn->handle == raw_handle) ? 1 : 0;
        if (ok) sn->active = 0;
        br_unlock();
        return ok;
    }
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

/* ============================================================================
 * SKSE Plugin Compatibility Wave 5 (Issue #7: MinGW/GCC 32-bit KERNEL32 + msvcrt)
 *   Fixes LegendaryRevival_SneakCover.dll and all MinGW-w64 SKSE plugins!
 * ============================================================================ */
#define SKYRECOM_MAX_VEH_SLOTS 16u
static uint32_t s_veh_handlers[SKYRECOM_MAX_VEH_SLOTS];

/* PVOID AddVectoredExceptionHandler(ULONG First, PVECTORED_EXCEPTION_HANDLER Handler) */
static void bridge_AddVectoredExceptionHandler(void) {
    uint32_t handler_va = pe_arg32(1);
    if (!handler_va) { pe_stdcall_ret(0u, 8u); return; }
    uint32_t handle = 0u;
    br_lock();
    for (uint32_t i = 0u; i < SKYRECOM_MAX_VEH_SLOTS; ++i) {
        if (s_veh_handlers[i] == 0u) {
            s_veh_handlers[i] = handler_va;
            handle = 0x7E050000u | (i + 1u);
            break;
        }
    }
    br_unlock();
    pe_stdcall_ret(handle, 8u);
}

/* ULONG RemoveVectoredExceptionHandler(PVOID Handle) */
static void bridge_RemoveVectoredExceptionHandler(void) {
    uint32_t handle = pe_arg32(0);
    uint32_t removed = 0u;
    if ((handle & 0xFFFF0000u) == 0x7E050000u) {
        uint32_t idx = (handle & 0xFFFFu);
        if (idx >= 1u && idx <= SKYRECOM_MAX_VEH_SLOTS) {
            br_lock();
            if (s_veh_handlers[idx - 1u] != 0u) {
                s_veh_handlers[idx - 1u] = 0u;
                removed = 1u;
            }
            br_unlock();
        }
    }
    pe_stdcall_ret(removed, 4u);
}

/* BOOL GetHandleInformation(HANDLE hObject, LPDWORD lpdwFlags) */
static void bridge_GetHandleInformation(void) {
    uint32_t h = pe_arg32(0);
    uint32_t flags_va = pe_arg32(1);
    if (h == 0u || h == 0xFFFFFFFFu) {
        skyrecom_set_last_error(6u /* ERROR_INVALID_HANDLE */);
        pe_stdcall_ret(0u, 8u);
        return;
    }
    if (flags_va) {
        uint32_t* out = (uint32_t*)guest_to_host_checked(flags_va, 4u, 1);
        if (out) *out = 0u;
    }
    skyrecom_set_last_error(0u);
    pe_stdcall_ret(1u, 8u);
}

/* BOOL IsDBCSLeadByteEx(UINT CodePage, BYTE TestChar) */
static void bridge_IsDBCSLeadByteEx(void) {
    (void)pe_arg32(0);
    (void)pe_arg32(1);
    pe_stdcall_ret(0u, 8u);
}

static uint32_t s_thread_err_mode = 0u;
static void bridge_GetThreadErrorMode(void) { pe_stdcall_ret(s_thread_err_mode, 0u); }
static void bridge_SetThreadErrorMode(void) {
    uint32_t nw = pe_arg32(0);
    uint32_t old_va = pe_arg32(1);
    uint32_t prev = s_thread_err_mode;
    s_thread_err_mode = nw;
    if (old_va) {
        uint32_t* out = (uint32_t*)guest_to_host_checked(old_va, 4u, 1);
        if (out) *out = prev;
    }
    pe_stdcall_ret(1u, 8u);
}

/* --- msvcrt.dll CRT strings / ctype / stdio / stdlib / math --- */
static void crt_strncat(void) {
    uint32_t dv = pe_arg32(0), sv = pe_arg32(1), n = pe_arg32(2);
    char* d = (char*)guest_to_host_checked(dv, 1u, 1);
    const char* s = (const char*)guest_to_host_checked(sv, 1u, 0);
    if (d && s && n > 0u) strncat(d, s, n);
    pe_cdecl_ret(dv);
}
static void crt_strcspn(void) {
    const char* a = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    const char* b = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    pe_cdecl_ret((a && b) ? (uint32_t)strcspn(a, b) : 0u);
}
static void crt_strspn(void) {
    const char* a = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    const char* b = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    pe_cdecl_ret((a && b) ? (uint32_t)strspn(a, b) : 0u);
}
static void crt_strpbrk(void) {
    uint32_t av = pe_arg32(0);
    const char* a = (const char*)guest_to_host_checked(av, 1u, 0);
    const char* b = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    const char* p = (a && b) ? strpbrk(a, b) : NULL;
    pe_cdecl_ret(p ? (av + (uint32_t)(p - a)) : 0u);
}
static void crt_wcscpy(void) {
    uint32_t dv = pe_arg32(0);
    uint16_t* d = (uint16_t*)guest_to_host_checked(dv, 2u, 1);
    const uint16_t* s = (const uint16_t*)guest_to_host_checked(pe_arg32(1), 2u, 0);
    if (d && s) {
        size_t i = 0;
        do { d[i] = s[i]; } while (s[i++] != 0u);
    }
    pe_cdecl_ret(dv);
}
static void crt_wcsncpy(void) {
    uint32_t dv = pe_arg32(0), n = pe_arg32(2);
    uint16_t* d = n ? (uint16_t*)guest_to_host_checked(dv, n * 2u, 1) : NULL;
    const uint16_t* s = (const uint16_t*)guest_to_host_checked(pe_arg32(1), 2u, 0);
    if (d && s) {
        size_t i = 0;
        while (i < n && s[i] != 0u) { d[i] = s[i]; i++; }
        while (i < n) { d[i++] = 0u; }
    }
    pe_cdecl_ret(dv);
}
static void crt_wcscat(void) {
    uint32_t dv = pe_arg32(0);
    uint16_t* d = (uint16_t*)guest_to_host_checked(dv, 2u, 1);
    const uint16_t* s = (const uint16_t*)guest_to_host_checked(pe_arg32(1), 2u, 0);
    if (d && s) {
        size_t i = 0; while (d[i] != 0u) i++;
        size_t j = 0; do { d[i + j] = s[j]; } while (s[j++] != 0u);
    }
    pe_cdecl_ret(dv);
}
static void crt_wcsncat(void) {
    uint32_t dv = pe_arg32(0), n = pe_arg32(2);
    uint16_t* d = (uint16_t*)guest_to_host_checked(dv, 2u, 1);
    const uint16_t* s = (const uint16_t*)guest_to_host_checked(pe_arg32(1), 2u, 0);
    if (d && s && n > 0u) {
        size_t i = 0; while (d[i] != 0u) i++;
        size_t j = 0; while (j < n && s[j] != 0u) { d[i + j] = s[j]; j++; }
        d[i + j] = 0u;
    }
    pe_cdecl_ret(dv);
}
static void crt_wcscmp(void) {
    const uint16_t* a = (const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0);
    const uint16_t* b = (const uint16_t*)guest_to_host_checked(pe_arg32(1), 2u, 0);
    int r = 0;
    if (a && b) {
        while (*a && *a == *b) { a++; b++; }
        r = (int)(*a) - (int)(*b);
    }
    pe_cdecl_ret((uint32_t)r);
}
static void crt_wcsncmp(void) {
    const uint16_t* a = (const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0);
    const uint16_t* b = (const uint16_t*)guest_to_host_checked(pe_arg32(1), 2u, 0);
    uint32_t n = pe_arg32(2);
    int r = 0;
    if (a && b) {
        for (uint32_t i = 0; i < n; ++i) {
            if (a[i] != b[i] || a[i] == 0u) { r = (int)a[i] - (int)b[i]; break; }
        }
    }
    pe_cdecl_ret((uint32_t)r);
}
static void crt_wcschr(void) {
    uint32_t av = pe_arg32(0);
    uint16_t c = (uint16_t)(pe_arg32(1) & 0xFFFFu);
    const uint16_t* a = (const uint16_t*)guest_to_host_checked(av, 2u, 0);
    uint32_t res = 0u;
    if (a) {
        for (size_t i = 0; ; ++i) {
            if (a[i] == c) { res = av + (uint32_t)(i * 2u); break; }
            if (a[i] == 0u) break;
        }
    }
    pe_cdecl_ret(res);
}
static void crt_wcsrchr(void) {
    uint32_t av = pe_arg32(0);
    uint16_t c = (uint16_t)(pe_arg32(1) & 0xFFFFu);
    const uint16_t* a = (const uint16_t*)guest_to_host_checked(av, 2u, 0);
    uint32_t res = 0u;
    if (a) {
        for (size_t i = 0; ; ++i) {
            if (a[i] == c) res = av + (uint32_t)(i * 2u);
            if (a[i] == 0u) break;
        }
    }
    pe_cdecl_ret(res);
}

static void crt_isalpha(void)  { pe_cdecl_ret(isalpha((int)(unsigned char)pe_arg32(0))  ? 1u : 0u); }
static void crt_isdigit(void)  { pe_cdecl_ret(isdigit((int)(unsigned char)pe_arg32(0))  ? 1u : 0u); }
static void crt_isalnum(void)  { pe_cdecl_ret(isalnum((int)(unsigned char)pe_arg32(0))  ? 1u : 0u); }
static void crt_isspace(void)  { pe_cdecl_ret(isspace((int)(unsigned char)pe_arg32(0))  ? 1u : 0u); }
static void crt_isupper(void)  { pe_cdecl_ret(isupper((int)(unsigned char)pe_arg32(0))  ? 1u : 0u); }
static void crt_islower(void)  { pe_cdecl_ret(islower((int)(unsigned char)pe_arg32(0))  ? 1u : 0u); }
static void crt_isxdigit(void) { pe_cdecl_ret(isxdigit((int)(unsigned char)pe_arg32(0)) ? 1u : 0u); }
static void crt_ispunct(void)  { pe_cdecl_ret(ispunct((int)(unsigned char)pe_arg32(0))  ? 1u : 0u); }
static void crt_isprint(void)  { pe_cdecl_ret(isprint((int)(unsigned char)pe_arg32(0))  ? 1u : 0u); }
static void crt_iscntrl(void)  { pe_cdecl_ret(iscntrl((int)(unsigned char)pe_arg32(0))  ? 1u : 0u); }
static void crt_isgraph(void)  { pe_cdecl_ret(isgraph((int)(unsigned char)pe_arg32(0))  ? 1u : 0u); }
static void crt_tolower(void)  { pe_cdecl_ret((uint32_t)tolower((int)(unsigned char)pe_arg32(0))); }
static void crt_toupper(void)  { pe_cdecl_ret((uint32_t)toupper((int)(unsigned char)pe_arg32(0))); }
static void crt_abs(void)      { int32_t v = (int32_t)pe_arg32(0); pe_cdecl_ret((uint32_t)(v < 0 ? -v : v)); }
static void crt_rand(void)     { pe_cdecl_ret((uint32_t)(rand() & 0x7FFF)); }
static void crt_srand(void)    { srand(pe_arg32(0)); pe_cdecl_ret(0u); }
static void crt_atof(void) {
    const char* s = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    pe_cdecl_ret_f64(s ? strtod(s, NULL) : 0.0);
}
static void crt_strtoll(void) {
    uint32_t sv = pe_arg32(0), epv = pe_arg32(1);
    int base = (int)pe_arg32(2);
    const char* s = (const char*)guest_to_host_checked(sv, 1u, 0);
    char* ep = NULL;
    long long r = s ? strtoll(s, &ep, base) : 0LL;
    if (epv) {
        uint32_t* out = (uint32_t*)guest_to_host_checked(epv, 4u, 1);
        if (out) *out = (s && ep) ? (sv + (uint32_t)(ep - s)) : sv;
    }
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    SKYRECOM_REG_EAX(ctx) = (uint32_t)((uint64_t)r & 0xFFFFFFFFu);
    SKYRECOM_REG_EDX(ctx) = (uint32_t)(((uint64_t)r >> 32) & 0xFFFFFFFFu);
    SKYRECOM_REG_ESP(ctx) += 4u;
}
static void crt_strtoull(void) {
    uint32_t sv = pe_arg32(0), epv = pe_arg32(1);
    int base = (int)pe_arg32(2);
    const char* s = (const char*)guest_to_host_checked(sv, 1u, 0);
    char* ep = NULL;
    unsigned long long r = s ? strtoull(s, &ep, base) : 0ULL;
    if (epv) {
        uint32_t* out = (uint32_t*)guest_to_host_checked(epv, 4u, 1);
        if (out) *out = (s && ep) ? (sv + (uint32_t)(ep - s)) : sv;
    }
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    SKYRECOM_REG_EAX(ctx) = (uint32_t)(r & 0xFFFFFFFFu);
    SKYRECOM_REG_EDX(ctx) = (uint32_t)((r >> 32) & 0xFFFFFFFFu);
    SKYRECOM_REG_ESP(ctx) += 4u;
}

/* Safe x86-32 guest va_list formatter for sprintf/snprintf/vsnprintf/fprintf/printf */
static int pe_format_guest(char* dst, size_t cap, const char* fmt, uint32_t va_va) {
    if (!fmt) { if (dst && cap) dst[0] = '\0'; return 0; }
    size_t pos = 0;
    uint32_t cur_va = va_va;
    const char* p = fmt;
    while (*p) {
        if (*p != '%') {
            if (dst && pos + 1 < cap) dst[pos] = *p;
            pos++; p++; continue;
        }
        const char* spec_start = p++;
        if (*p == '%') {
            if (dst && pos + 1 < cap) dst[pos] = '%';
            pos++; p++; continue;
        }
        /* Parse flags, width, precision, length */
        while (*p == '-' || *p == '+' || *p == ' ' || *p == '#' || *p == '0') p++;
        int dyn_w = 0, dyn_p = 0;
        int wval = 0, pval = 0;
        if (*p == '*') {
            dyn_w = 1;
            const uint32_t* ap = (const uint32_t*)guest_to_host_checked(cur_va, 4u, 0);
            wval = ap ? (int)*ap : 0; cur_va += 4u; p++;
        } else { while (*p >= '0' && *p <= '9') p++; }
        if (*p == '.') {
            p++;
            if (*p == '*') {
                dyn_p = 1;
                const uint32_t* ap = (const uint32_t*)guest_to_host_checked(cur_va, 4u, 0);
                pval = ap ? (int)*ap : 0; cur_va += 4u; p++;
            } else { while (*p >= '0' && *p <= '9') p++; }
        }
        int is_ll = 0;
        if (*p == 'I' && p[1] == '6' && p[2] == '4') { is_ll = 1; p += 3; }
        else if (*p == 'l' && p[1] == 'l') { is_ll = 1; p += 2; }
        else if (*p == 'l' || *p == 'h' || *p == 'z') { p++; if (*p == 'h') p++; }
        char conv = *p ? *p++ : '\0';
        char spec[32];
        size_t slen = (size_t)(p - spec_start);
        if (slen >= sizeof(spec)) slen = sizeof(spec) - 1;
        memcpy(spec, spec_start, slen); spec[slen] = '\0';
        /* Replace I64 with ll for host snprintf */
        char* i64 = strstr(spec, "I64");
        if (i64) { i64[0] = 'l'; i64[1] = 'l'; memmove(i64 + 2, i64 + 3, strlen(i64 + 3) + 1); }

        char tmp[256];
        int n = 0;
        if (conv == 's') {
            const uint32_t* ap = (const uint32_t*)guest_to_host_checked(cur_va, 4u, 0);
            uint32_t sva = ap ? *ap : 0u; cur_va += 4u;
            const char* str = sva ? (const char*)guest_to_host_checked(sva, 1u, 0) : "(null)";
            if (!str) str = "(null)";
            if (dyn_w && dyn_p) n = snprintf(tmp, sizeof(tmp), spec, wval, pval, str);
            else if (dyn_w)     n = snprintf(tmp, sizeof(tmp), spec, wval, str);
            else if (dyn_p)     n = snprintf(tmp, sizeof(tmp), spec, pval, str);
            else                n = snprintf(tmp, sizeof(tmp), spec, str);
        } else if (conv == 'f' || conv == 'F' || conv == 'e' || conv == 'E' || conv == 'g' || conv == 'G') {
            double dv = 0.0;
            const void* ap = guest_to_host_checked(cur_va, 8u, 0);
            if (ap) memcpy(&dv, ap, 8u);
            cur_va += 8u;
            if (dyn_w && dyn_p) n = snprintf(tmp, sizeof(tmp), spec, wval, pval, dv);
            else if (dyn_w)     n = snprintf(tmp, sizeof(tmp), spec, wval, dv);
            else if (dyn_p)     n = snprintf(tmp, sizeof(tmp), spec, pval, dv);
            else                n = snprintf(tmp, sizeof(tmp), spec, dv);
        } else if (is_ll && (conv == 'd' || conv == 'i' || conv == 'u' || conv == 'x' || conv == 'X' || conv == 'o')) {
            uint64_t qv = 0ULL;
            const void* ap = guest_to_host_checked(cur_va, 8u, 0);
            if (ap) memcpy(&qv, ap, 8u);
            cur_va += 8u;
            if (dyn_w && dyn_p) n = snprintf(tmp, sizeof(tmp), spec, wval, pval, qv);
            else if (dyn_w)     n = snprintf(tmp, sizeof(tmp), spec, wval, qv);
            else if (dyn_p)     n = snprintf(tmp, sizeof(tmp), spec, pval, qv);
            else                n = snprintf(tmp, sizeof(tmp), spec, qv);
        } else if (conv == 'p') {
            const uint32_t* ap = (const uint32_t*)guest_to_host_checked(cur_va, 4u, 0);
            uint32_t pv = ap ? *ap : 0u; cur_va += 4u;
            n = snprintf(tmp, sizeof(tmp), "0x%08X", pv);
        } else {
            const uint32_t* ap = (const uint32_t*)guest_to_host_checked(cur_va, 4u, 0);
            uint32_t iv = ap ? *ap : 0u; cur_va += 4u;
            if (dyn_w && dyn_p) n = snprintf(tmp, sizeof(tmp), spec, wval, pval, iv);
            else if (dyn_w)     n = snprintf(tmp, sizeof(tmp), spec, wval, iv);
            else if (dyn_p)     n = snprintf(tmp, sizeof(tmp), spec, pval, iv);
            else                n = snprintf(tmp, sizeof(tmp), spec, iv);
        }
        if (n > 0) {
            size_t cn = (size_t)n;
            if (cn >= sizeof(tmp)) cn = sizeof(tmp) - 1;
            for (size_t i = 0; i < cn; ++i) {
                if (dst && pos + 1 < cap) dst[pos] = tmp[i];
                pos++;
            }
        }
    }
    if (dst && cap > 0) dst[(pos < cap) ? pos : (cap - 1)] = '\0';
    return (int)pos;
}

static void crt_sprintf(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    char* dst = (char*)guest_to_host_checked(pe_arg32(0), 1u, 1);
    const char* fmt = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    int n = (dst && fmt) ? pe_format_guest(dst, 65536u, fmt, esp0 + 12u) : -1;
    pe_cdecl_ret((uint32_t)n);
}
static void crt_snprintf(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    uint32_t cap = pe_arg32(1);
    char* dst = cap ? (char*)guest_to_host_checked(pe_arg32(0), cap, 1) : NULL;
    const char* fmt = (const char*)guest_to_host_checked(pe_arg32(2), 1u, 0);
    int n = fmt ? pe_format_guest(dst, cap, fmt, esp0 + 16u) : -1;
    pe_cdecl_ret((uint32_t)n);
}
static void crt_vsprintf(void) {
    char* dst = (char*)guest_to_host_checked(pe_arg32(0), 1u, 1);
    const char* fmt = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    int n = (dst && fmt) ? pe_format_guest(dst, 65536u, fmt, pe_arg32(2)) : -1;
    pe_cdecl_ret((uint32_t)n);
}
static void crt_vsnprintf(void) {
    uint32_t cap = pe_arg32(1);
    char* dst = cap ? (char*)guest_to_host_checked(pe_arg32(0), cap, 1) : NULL;
    const char* fmt = (const char*)guest_to_host_checked(pe_arg32(2), 1u, 0);
    int n = fmt ? pe_format_guest(dst, cap, fmt, pe_arg32(3)) : -1;
    pe_cdecl_ret((uint32_t)n);
}

/* Guest FILE* table (slots 0..2 = stdin/stdout/stderr, 3..63 = fopen files) */
#define SKYRECOM_CRT_FILE_SLOTS 64u
#define SKYRECOM_CRT_FILE_STRIDE 32u
static FILE* s_crt_files[SKYRECOM_CRT_FILE_SLOTS];

static uint32_t crt_ensure_iob_base(void) {
    uint32_t va = __atomic_load_n(&s_guest_iob_va, __ATOMIC_ACQUIRE);
    if (va == 0u) {
        br_lock();
        va = s_guest_iob_va;
        if (va == 0u) {
            va = skyrecom_virtual_alloc(0u, 0x1000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
            memset(s_crt_files, 0, sizeof(s_crt_files));
            s_crt_files[0] = stdin;
            s_crt_files[1] = stdout;
            s_crt_files[2] = stderr;
            __atomic_store_n(&s_guest_iob_va, va, __ATOMIC_RELEASE);
        }
        br_unlock();
    }
    return va;
}
static FILE* crt_resolve_file(uint32_t fp_va) {
    uint32_t base = crt_ensure_iob_base();
    if (!base || fp_va < base) return stderr;
    uint32_t off = fp_va - base;
    uint32_t idx = off / SKYRECOM_CRT_FILE_STRIDE;
    if (idx < SKYRECOM_CRT_FILE_SLOTS && s_crt_files[idx]) return s_crt_files[idx];
    return stderr;
}
static void crt_iob_func(void) { pe_cdecl_ret(crt_ensure_iob_base()); }

/* Readable guest CRT data-symbol helpers (for PE32 data imports like __mb_cur_max, _iob, _pctype, _fmode, _commode) */
static uint32_t crt_ensure_mb_cur_max_va(void) {
    uint32_t va = __atomic_load_n(&s_guest_mb_cur_max_va, __ATOMIC_ACQUIRE);
    if (va == 0u) {
        br_lock();
        va = s_guest_mb_cur_max_va;
        if (va == 0u) {
            va = skyrecom_virtual_alloc(0u, 0x1000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
            if (va) {
                uint32_t* p = (uint32_t*)guest_to_host_checked(va, 16u, 1);
                if (p) { p[0] = 1u; p[1] = 0u; p[2] = 0u; }
            }
            __atomic_store_n(&s_guest_mb_cur_max_va, va, __ATOMIC_RELEASE);
        }
        br_unlock();
    }
    return va;
}

static uint32_t crt_ensure_pctype_ptr_va(void) {
    uint32_t va = __atomic_load_n(&s_guest_pctype_ptr_va, __ATOMIC_ACQUIRE);
    if (va == 0u) {
        br_lock();
        va = s_guest_pctype_ptr_va;
        if (va == 0u) {
            uint32_t page = skyrecom_virtual_alloc(0u, 0x1000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
            if (page) {
                uint32_t tbl_va = page + 16u;
                uint32_t* ptr_slot = (uint32_t*)guest_to_host_checked(page, 4u, 1);
                uint16_t* tbl = (uint16_t*)guest_to_host_checked(tbl_va, 512u, 1);
                if (ptr_slot && tbl) {
                    /* Standard Win32 msvcrt _UPPER=0x01 _LOWER=0x02 _DIGIT=0x04 _SPACE=0x08 _PUNCT=0x10 _CONTROL=0x20 _BLANK=0x40 _HEX=0x80 */
                    for (int c = 0; c < 256; ++c) {
                        uint16_t fl = 0u;
                        if (c >= 'A' && c <= 'Z') fl |= 0x01u;
                        if (c >= 'a' && c <= 'z') fl |= 0x02u;
                        if (c >= '0' && c <= '9') fl |= 0x04u;
                        if (c == ' ' || (c >= 0x09 && c <= 0x0D)) fl |= 0x08u;
                        if (c == ' ' || c == '\t') fl |= 0x40u;
                        if ((c >= 0x21 && c <= 0x2F) || (c >= 0x3A && c <= 0x40)
                            || (c >= 0x5B && c <= 0x60) || (c >= 0x7B && c <= 0x7E)) fl |= 0x10u;
                        if (c < 0x20 || c == 0x7F) fl |= 0x20u;
                        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f')) fl |= 0x80u;
                        tbl[c] = fl;
                    }
                    *ptr_slot = tbl_va;
                }
            }
            va = page;
            __atomic_store_n(&s_guest_pctype_ptr_va, va, __ATOMIC_RELEASE);
        }
        br_unlock();
    }
    return va;
}

static uint32_t crt_resolve_data_import_va(const char* proc_name) {
    if (!proc_name || !*proc_name) return 0u;
    if (strcmp(proc_name, "__mb_cur_max") == 0) return crt_ensure_mb_cur_max_va();
    if (strcmp(proc_name, "_iob") == 0) return crt_ensure_iob_base();
    if (strcmp(proc_name, "_pctype") == 0) return crt_ensure_pctype_ptr_va();
    if (strcmp(proc_name, "_fmode") == 0) {
        uint32_t base = crt_ensure_mb_cur_max_va();
        return base ? (base + 4u) : 0u;
    }
    if (strcmp(proc_name, "_commode") == 0) {
        uint32_t base = crt_ensure_mb_cur_max_va();
        return base ? (base + 8u) : 0u;
    }
    return 0u;
}

/* MinGW-w64 / msvcrt threads, setjmp/longjmp, _ultoa, _strdup, POSIX fd I/O */
static void crt_beginthreadex(void) {
    /* uintptr_t _beginthreadex(void* security, unsigned stack_size, unsigned (__stdcall *start)(void*),
     *                          void* arglist, unsigned initflag, unsigned* thrdaddr) — __cdecl */
    uint32_t stack_sz = pe_arg32(1);
    uint32_t start_va = pe_arg32(2);
    uint32_t arg_va   = pe_arg32(3);
    uint32_t flags    = pe_arg32(4);
    uint32_t tid_va   = pe_arg32(5);
    uint32_t* p_tid   = tid_va ? (uint32_t*)guest_to_host_checked(tid_va, 4u, 1) : NULL;
    skyrecom_ghandle_t h = skyrecom_create_thread(stack_sz, start_va, arg_va, flags, p_tid);
    pe_cdecl_ret((uint32_t)h);
}
static void crt_endthreadex(void) {
    skyrecom_exit_thread(pe_arg32(0));
    pe_cdecl_ret(0u);
}
static void crt_setjmp3(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    uint32_t jb_va = pe_arg32(0);
    uint32_t* jb = jb_va ? (uint32_t*)guest_to_host_checked(jb_va, 24u, 1) : NULL;
    const uint32_t* sp_ret = (const uint32_t*)guest_to_host_checked(esp0, 4u, 0);
    if (jb && sp_ret) {
        jb[0] = SKYRECOM_REG_EBP(ctx);
        jb[1] = SKYRECOM_REG_EBX(ctx);
        jb[2] = SKYRECOM_REG_EDI(ctx);
        jb[3] = SKYRECOM_REG_ESI(ctx);
        jb[4] = esp0 + 4u;
        jb[5] = *sp_ret;
    }
    pe_cdecl_ret(0u);
}
static void crt_longjmp(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uint32_t jb_va = pe_arg32(0);
    uint32_t val   = pe_arg32(1);
    const uint32_t* jb = jb_va ? (const uint32_t*)guest_to_host_checked(jb_va, 24u, 0) : NULL;
    if (jb && jb[5] >= SKYRECOM_MIN_VALID_VA) {
        SKYRECOM_REG_EBP(ctx) = jb[0];
        SKYRECOM_REG_EBX(ctx) = jb[1];
        SKYRECOM_REG_EDI(ctx) = jb[2];
        SKYRECOM_REG_ESI(ctx) = jb[3];
        SKYRECOM_REG_ESP(ctx) = jb[4];
        SKYRECOM_REG_EAX(ctx) = val ? val : 1u;
        skyrecom_vm_redirect_eip(jb[5]);
        return;
    }
    pe_cdecl_ret(val ? val : 1u);
}
static void crt_ultoa(void) {
    uint32_t val = pe_arg32(0), dst_va = pe_arg32(1);
    int radix = (int)pe_arg32(2);
    char* dst = dst_va ? (char*)guest_to_host_checked(dst_va, 1u, 1) : NULL;
    if (dst) {
        if (radix < 2 || radix > 36) radix = 10;
        char tmp[40];
        int n = 0;
        uint32_t v = val;
        do {
            uint32_t d = v % (uint32_t)radix;
            tmp[n++] = (char)(d < 10u ? ('0' + d) : ('a' + (d - 10u)));
            v /= (uint32_t)radix;
        } while (v != 0u && n < 38);
        for (int i = 0; i < n; ++i) dst[i] = tmp[n - 1 - i];
        dst[n] = '\0';
    }
    pe_cdecl_ret(dst_va);
}
static void crt_ltoa(void) {
    int32_t val = (int32_t)pe_arg32(0);
    uint32_t dst_va = pe_arg32(1);
    int radix = (int)pe_arg32(2);
    char* dst = dst_va ? (char*)guest_to_host_checked(dst_va, 1u, 1) : NULL;
    if (dst) {
        if (radix < 2 || radix > 36) radix = 10;
        char* out = dst;
        uint32_t v = (uint32_t)val;
        if (radix == 10 && val < 0) { *out++ = '-'; v = (uint32_t)(-(int64_t)val); }
        char tmp[40];
        int n = 0;
        do {
            uint32_t d = v % (uint32_t)radix;
            tmp[n++] = (char)(d < 10u ? ('0' + d) : ('a' + (d - 10u)));
            v /= (uint32_t)radix;
        } while (v != 0u && n < 38);
        for (int i = 0; i < n; ++i) out[i] = tmp[n - 1 - i];
        out[n] = '\0';
    }
    pe_cdecl_ret(dst_va);
}
static void crt_strdup(void) {
    const char* s = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    if (!s) { pe_cdecl_ret(0u); return; }
    size_t len = strlen(s) + 1u;
    uint32_t va = skyrecom_heap_alloc(SKYRECOM_PROCESS_HEAP_HANDLE, 0u, (uint32_t)len);
    if (va) {
        char* dst = (char*)guest_to_host_checked(va, (uint32_t)len, 1);
        if (dst) memcpy(dst, s, len);
    }
    pe_cdecl_ret(va);
}
static void crt_posix_read(void) {
    int fd = (int)pe_arg32(0);
    uint32_t cnt = pe_arg32(2);
    void* buf = cnt ? guest_to_host_checked(pe_arg32(1), cnt, 1) : NULL;
    if (!buf || fd < 0) { pe_cdecl_ret((uint32_t)-1); return; }
#if !defined(_WIN32)
    ssize_t r = read(fd, buf, (size_t)cnt);
    pe_cdecl_ret((uint32_t)(int32_t)r);
#else
    pe_cdecl_ret((uint32_t)-1);
#endif
}
static void crt_posix_write(void) {
    int fd = (int)pe_arg32(0);
    uint32_t cnt = pe_arg32(2);
    const void* buf = cnt ? guest_to_host_checked(pe_arg32(1), cnt, 0) : NULL;
    if (!buf || fd < 0) { pe_cdecl_ret((uint32_t)-1); return; }
#if !defined(_WIN32)
    ssize_t r = write(fd, buf, (size_t)cnt);
    pe_cdecl_ret((uint32_t)(int32_t)r);
#else
    pe_cdecl_ret((uint32_t)-1);
#endif
}
static void crt_posix_close(void) {
    int fd = (int)pe_arg32(0);
    if (fd <= 2) { pe_cdecl_ret(0u); return; }
#if !defined(_WIN32)
    pe_cdecl_ret((uint32_t)(int32_t)close(fd));
#else
    pe_cdecl_ret(0u);
#endif
}
static void crt_fopen(void) {
    const char* path = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    const char* mode = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    if (!path || !mode) { pe_cdecl_ret(0u); return; }
    char host_path[1024];
    const char* open_path = (skyrecom_vfs_resolve_path(path, host_path, sizeof(host_path)) == 0) ? host_path : path;
    FILE* f = fopen(open_path, mode);
    if (!f) { pe_cdecl_ret(0u); return; }
    uint32_t base = crt_ensure_iob_base();
    uint32_t ret_va = 0u;
    br_lock();
    for (uint32_t i = 3u; i < SKYRECOM_CRT_FILE_SLOTS; ++i) {
        if (!s_crt_files[i]) {
            s_crt_files[i] = f;
            ret_va = base + i * SKYRECOM_CRT_FILE_STRIDE;
            break;
        }
    }
    br_unlock();
    if (!ret_va) fclose(f);
    pe_cdecl_ret(ret_va);
}
static void crt_fclose(void) {
    uint32_t fp_va = pe_arg32(0);
    uint32_t base = crt_ensure_iob_base();
    int r = 0;
    if (base && fp_va >= base) {
        uint32_t idx = (fp_va - base) / SKYRECOM_CRT_FILE_STRIDE;
        if (idx >= 3u && idx < SKYRECOM_CRT_FILE_SLOTS) {
            br_lock();
            FILE* f = s_crt_files[idx];
            s_crt_files[idx] = NULL;
            br_unlock();
            if (f) r = fclose(f);
        }
    }
    pe_cdecl_ret((uint32_t)r);
}
static void crt_fread(void) {
    uint32_t sz = pe_arg32(1), cnt = pe_arg32(2);
    size_t total = (size_t)sz * (size_t)cnt;
    void* buf = total ? guest_to_host_checked(pe_arg32(0), (uint32_t)total, 1) : NULL;
    FILE* f = crt_resolve_file(pe_arg32(3));
    pe_cdecl_ret((buf && f && sz) ? (uint32_t)fread(buf, sz, cnt, f) : 0u);
}
static void crt_fwrite(void) {
    uint32_t sz = pe_arg32(1), cnt = pe_arg32(2);
    size_t total = (size_t)sz * (size_t)cnt;
    const void* buf = total ? guest_to_host_checked(pe_arg32(0), (uint32_t)total, 0) : NULL;
    FILE* f = crt_resolve_file(pe_arg32(3));
    pe_cdecl_ret((buf && f && sz) ? (uint32_t)fwrite(buf, sz, cnt, f) : 0u);
}
static void crt_fseek(void) {
    FILE* f = crt_resolve_file(pe_arg32(0));
    pe_cdecl_ret(f ? (uint32_t)fseek(f, (long)(int32_t)pe_arg32(1), (int)pe_arg32(2)) : (uint32_t)-1);
}
static void crt_ftell(void) {
    FILE* f = crt_resolve_file(pe_arg32(0));
    pe_cdecl_ret(f ? (uint32_t)ftell(f) : (uint32_t)-1);
}
static void crt_feof(void)     { FILE* f = crt_resolve_file(pe_arg32(0)); pe_cdecl_ret(f ? (uint32_t)feof(f) : 1u); }
static void crt_ferror(void)   { FILE* f = crt_resolve_file(pe_arg32(0)); pe_cdecl_ret(f ? (uint32_t)ferror(f) : 0u); }
static void crt_clearerr(void) { FILE* f = crt_resolve_file(pe_arg32(0)); if (f) clearerr(f); pe_cdecl_ret(0u); }
static void crt_fflush(void) {
    uint32_t fp_va = pe_arg32(0);
    if (!fp_va) { fflush(NULL); pe_cdecl_ret(0u); return; }
    FILE* f = crt_resolve_file(fp_va);
    pe_cdecl_ret(f ? (uint32_t)fflush(f) : 0u);
}
static void crt_fgets(void) {
    uint32_t dv = pe_arg32(0);
    int n = (int)pe_arg32(1);
    char* d = (n > 0) ? (char*)guest_to_host_checked(dv, (uint32_t)n, 1) : NULL;
    FILE* f = crt_resolve_file(pe_arg32(2));
    pe_cdecl_ret((d && f && fgets(d, n, f)) ? dv : 0u);
}
static void crt_fgetc(void) { FILE* f = crt_resolve_file(pe_arg32(0)); pe_cdecl_ret(f ? (uint32_t)fgetc(f) : (uint32_t)EOF); }
static void crt_ungetc(void){ FILE* f = crt_resolve_file(pe_arg32(1)); pe_cdecl_ret(f ? (uint32_t)ungetc((int)pe_arg32(0), f) : (uint32_t)EOF); }
static void crt_fputs(void) {
    const char* s = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    FILE* f = crt_resolve_file(pe_arg32(1));
    pe_cdecl_ret((s && f) ? (uint32_t)fputs(s, f) : (uint32_t)EOF);
}
static void crt_fputc(void) {
    FILE* f = crt_resolve_file(pe_arg32(1));
    pe_cdecl_ret(f ? (uint32_t)fputc((int)pe_arg32(0), f) : (uint32_t)EOF);
}
static void crt_puts(void) {
    const char* s = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    if (s) fprintf(stderr, "[SKSE:CRT] %s\n", s);
    pe_cdecl_ret(0u);
}
static void crt_putchar(void) { pe_cdecl_ret(pe_arg32(0)); }
static void crt_fprintf(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    FILE* f = crt_resolve_file(pe_arg32(0));
    const char* fmt = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    char buf[1024];
    int n = fmt ? pe_format_guest(buf, sizeof(buf), fmt, esp0 + 12u) : 0;
    if (f && n > 0) fwrite(buf, 1u, (size_t)(n < (int)sizeof(buf) ? n : (int)sizeof(buf) - 1), f);
    pe_cdecl_ret((uint32_t)n);
}
static void crt_vfprintf(void) {
    FILE* f = crt_resolve_file(pe_arg32(0));
    const char* fmt = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    char buf[1024];
    int n = fmt ? pe_format_guest(buf, sizeof(buf), fmt, pe_arg32(2)) : 0;
    if (f && n > 0) fwrite(buf, 1u, (size_t)(n < (int)sizeof(buf) ? n : (int)sizeof(buf) - 1), f);
    pe_cdecl_ret((uint32_t)n);
}
static void crt_printf(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uint32_t esp0 = SKYRECOM_REG_ESP(ctx);
    const char* fmt = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    char buf[1024];
    int n = fmt ? pe_format_guest(buf, sizeof(buf), fmt, esp0 + 8u) : 0;
    if (n > 0) fprintf(stderr, "[SKSE:CRT] %s", buf);
    pe_cdecl_ret((uint32_t)n);
}
static void crt_vprintf(void) {
    const char* fmt = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    char buf[1024];
    int n = fmt ? pe_format_guest(buf, sizeof(buf), fmt, pe_arg32(1)) : 0;
    if (n > 0) fprintf(stderr, "[SKSE:CRT] %s", buf);
    pe_cdecl_ret((uint32_t)n);
}

static void crt_ensure_locale_pool(void) {
    if (__atomic_load_n(&s_guest_locale_va, __ATOMIC_ACQUIRE) != 0u) return;
    br_lock();
    if (s_guest_locale_va == 0u) {
        uint32_t pg = skyrecom_virtual_alloc(0u, 0x1000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        char* p = (char*)guest_to_host(pg);
        if (p) {
            memset(p, 0, 0x1000u);
            s_guest_c_str_va   = pg + 0x00u; memcpy(p + 0x00u, "C", 2u);
            s_guest_dot_va     = pg + 0x08u; memcpy(p + 0x08u, ".", 2u);
            s_guest_empty_va   = pg + 0x10u; p[0x10u] = '\0';
            s_guest_fmode_va   = pg + 0x18u;
            s_guest_commode_va = pg + 0x1Cu;
            /* Minimal Win32 struct lconv (48 bytes) with decimal_point="." and rest "" */
            uint32_t lc_va = pg + 0x40u;
            uint32_t* lc = (uint32_t*)(p + 0x40u);
            lc[0] = s_guest_dot_va;
            for (int i = 1; i < 10; ++i) lc[i] = s_guest_empty_va;
            memset((uint8_t*)lc + 40, 127, 8u); /* CHAR_MAX for numeric fields */
            __atomic_store_n(&s_guest_locale_va, lc_va, __ATOMIC_RELEASE);
        }
    }
    br_unlock();
}
static void crt_setlocale(void)     { crt_ensure_locale_pool(); pe_cdecl_ret(s_guest_c_str_va); }
static void crt_localeconv(void)    { crt_ensure_locale_pool(); pe_cdecl_ret(s_guest_locale_va); }
static void crt_strerror(void)      { crt_ensure_locale_pool(); pe_cdecl_ret(s_guest_empty_va); }
static void crt_mb_cur_max(void)    { pe_cdecl_ret(1u); }
static void crt_p_fmode(void)       { crt_ensure_locale_pool(); pe_cdecl_ret(s_guest_fmode_va); }
static void crt_p_commode(void)     { crt_ensure_locale_pool(); pe_cdecl_ret(s_guest_commode_va); }
static void crt_signal(void)        { pe_cdecl_ret(0u); }
static void crt_abort(void) {
    fprintf(stderr, "[SKYRECOM:PE32] Guest plugin called msvcrt!abort()\n");
    pe_cdecl_ret(0u);
}
static void crt_time32(void) {
    uint32_t t = (uint32_t)time(NULL);
    uint32_t pv = pe_arg32(0);
    if (pv) { uint32_t* out = (uint32_t*)guest_to_host_checked(pv, 4u, 1); if (out) *out = t; }
    pe_cdecl_ret(t);
}
static void crt_time64(void) {
    uint64_t t = (uint64_t)time(NULL);
    uint32_t pv = pe_arg32(0);
    if (pv) { uint64_t* out = (uint64_t*)guest_to_host_checked(pv, 8u, 1); if (out) *out = t; }
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    SKYRECOM_REG_EAX(ctx) = (uint32_t)(t & 0xFFFFFFFFu);
    SKYRECOM_REG_EDX(ctx) = (uint32_t)((t >> 32) & 0xFFFFFFFFu);
    SKYRECOM_REG_ESP(ctx) += 4u;
}
static void crt_clock(void)   { pe_cdecl_ret((uint32_t)clock()); }
static void crt_ldexp(void)   { pe_cdecl_ret_f64(ldexp(pe_arg_f64(0), (int)pe_arg32(2))); }
static void crt_sinh(void)    { pe_cdecl_ret_f64(sinh(pe_arg_f64(0))); }
static void crt_cosh(void)    { pe_cdecl_ret_f64(cosh(pe_arg_f64(0))); }
static void crt_tanh(void)    { pe_cdecl_ret_f64(tanh(pe_arg_f64(0))); }
static void crt_hypot(void)   { pe_cdecl_ret_f64(hypot(pe_arg_f64(0), pe_arg_f64(2))); }
static void crt_finite(void)  { pe_cdecl_ret(isfinite(pe_arg_f64(0)) ? 1u : 0u); }
static void crt_isnan(void)   { pe_cdecl_ret(isnan(pe_arg_f64(0)) ? 1u : 0u); }
static void crt_sinf(void)    { float x = 0.f; uint32_t b = pe_arg32(0); memcpy(&x, &b, 4); pe_cdecl_ret_f64((double)sinf(x)); }
static void crt_cosf(void)    { float x = 0.f; uint32_t b = pe_arg32(0); memcpy(&x, &b, 4); pe_cdecl_ret_f64((double)cosf(x)); }
static void crt_tanf(void)    { float x = 0.f; uint32_t b = pe_arg32(0); memcpy(&x, &b, 4); pe_cdecl_ret_f64((double)tanf(x)); }
static void crt_sqrtf(void)   { float x = 0.f; uint32_t b = pe_arg32(0); memcpy(&x, &b, 4); pe_cdecl_ret_f64((double)sqrtf(x)); }
static void crt_fabsf(void)   { float x = 0.f; uint32_t b = pe_arg32(0); memcpy(&x, &b, 4); pe_cdecl_ret_f64((double)fabsf(x)); }
static void crt_floorf(void)  { float x = 0.f; uint32_t b = pe_arg32(0); memcpy(&x, &b, 4); pe_cdecl_ret_f64((double)floorf(x)); }
static void crt_ceilf(void)   { float x = 0.f; uint32_t b = pe_arg32(0); memcpy(&x, &b, 4); pe_cdecl_ret_f64((double)ceilf(x)); }
static void crt_powf(void) {
    float a = 0.f, b = 0.f; uint32_t ba = pe_arg32(0), bb = pe_arg32(1);
    memcpy(&a, &ba, 4); memcpy(&b, &bb, 4);
    pe_cdecl_ret_f64((double)powf(a, b));
}
static void crt_fmodf(void) {
    float a = 0.f, b = 0.f; uint32_t ba = pe_arg32(0), bb = pe_arg32(1);
    memcpy(&a, &ba, 4); memcpy(&b, &bb, 4);
    pe_cdecl_ret_f64((double)fmodf(a, b));
}
static void crt_atan2f(void) {
    float a = 0.f, b = 0.f; uint32_t ba = pe_arg32(0), bb = pe_arg32(1);
    memcpy(&a, &ba, 4); memcpy(&b, &bb, 4);
    pe_cdecl_ret_f64((double)atan2f(a, b));
}

/* ============================================================================
 * Wave 6 SKSE Plugin Expansion: Modern MSVC /MD (UCRT + VCRUNTIME140) & Win32
 * Enables Themis_OAR.dll, Rhea.dll, Coeus.dll, LockOn.dll, Themis_BDI/DAC.dll
 * ============================================================================ */

static void bridge_GetLocaleInfoEx(void) {
    /* int GetLocaleInfoEx(LPCWSTR lpLocaleName, LCTYPE LCType, LPWSTR lpLCData, int cchData) */
    uint32_t lctype  = pe_arg32(1);
    uint32_t dst_va  = pe_arg32(2);
    int      cch     = (int)pe_arg32(3);
    uint32_t base_lc = lctype & 0xFFFFu;
    if ((lctype & 0x20000000u) != 0u) { /* LOCALE_RETURN_NUMBER */
        uint32_t num = 0u;
        switch (base_lc) {
            case 0x0011u: num = 2u;    break; /* LOCALE_IDIGITS */
            case 0x0012u: num = 1u;    break; /* LOCALE_ILZERO */
            case 0x0019u: num = 2u;    break; /* LOCALE_ICURRDIGITS */
            case 0x001Au: num = 2u;    break; /* LOCALE_IINTLCURRDIGITS */
            case 0x1004u: num = 1252u; break; /* LOCALE_IDEFAULTANSICODEPAGE */
            case 0x000Bu: num = 437u;  break; /* LOCALE_IDEFAULTCODEPAGE */
            default:      num = 0u;    break;
        }
        if (cch == 0) { pe_stdcall_ret(2u, 16u); return; }
        if (cch < 2 || !dst_va) {
            skyrecom_set_last_error(122u); /* ERROR_INSUFFICIENT_BUFFER */
            pe_stdcall_ret(0u, 16u);
            return;
        }
        uint32_t* out32 = (uint32_t*)guest_to_host_checked(dst_va, 4u, 1);
        if (out32) *out32 = num;
        pe_stdcall_ret(2u, 16u);
        return;
    }
    const char* s = "";
    switch (base_lc) {
        case 0x000Eu: s = ".";     break; /* LOCALE_SDECIMAL */
        case 0x000Fu: s = ",";     break; /* LOCALE_STHOUSAND */
        case 0x0010u: s = "3;0";   break; /* LOCALE_SGROUPING */
        case 0x0014u: s = "$";     break; /* LOCALE_SCURRENCY */
        case 0x0016u: s = ".";     break; /* LOCALE_SMONDECIMALSEP */
        case 0x0017u: s = ",";     break; /* LOCALE_SMONTHOUSANDSEP */
        case 0x0018u: s = "3;0";   break; /* LOCALE_SMONGROUPING */
        case 0x0050u: s = "";      break; /* LOCALE_SPOSITIVESIGN */
        case 0x0051u: s = "-";     break; /* LOCALE_SNEGATIVESIGN */
        case 0x0059u: s = "en";    break; /* LOCALE_SISO639LANGNAME */
        case 0x005Au: s = "US";    break; /* LOCALE_SISO3166CTRYNAME */
        case 0x005Cu: s = "en-US"; break; /* LOCALE_SNAME */
        case 0x1004u: s = "1252";  break; /* LOCALE_IDEFAULTANSICODEPAGE */
        default:      s = "";      break;
    }
    int need = (int)strlen(s) + 1;
    if (cch == 0) { pe_stdcall_ret((uint32_t)need, 16u); return; }
    if (cch < need || !dst_va) {
        skyrecom_set_last_error(122u);
        pe_stdcall_ret(0u, 16u);
        return;
    }
    uint16_t* dst = (uint16_t*)guest_to_host_checked(dst_va, (uint32_t)need * 2u, 1);
    if (dst) ascii_to_w16(s, dst, (size_t)cch);
    pe_stdcall_ret((uint32_t)need, 16u);
}

static void bridge_CompareStringEx(void) {
    /* int CompareStringEx(lpLocaleName, dwCmpFlags, lpString1, cchCount1, lpString2, cchCount2,
     *                     lpVersionInformation, lpReserved, lParam) — 9 args = 36 bytes */
    uint32_t flags = pe_arg32(1);
    uint32_t s1_va = pe_arg32(2);
    int      n1    = (int)pe_arg32(3);
    uint32_t s2_va = pe_arg32(4);
    int      n2    = (int)pe_arg32(5);
    const uint16_t* s1 = s1_va ? (const uint16_t*)guest_to_host_checked(s1_va, 2u, 0) : NULL;
    const uint16_t* s2 = s2_va ? (const uint16_t*)guest_to_host_checked(s2_va, 2u, 0) : NULL;
    if (!s1 || !s2) {
        skyrecom_set_last_error(87u);
        pe_stdcall_ret(0u, 36u);
        return;
    }
    int len1 = 0, len2 = 0;
    if (n1 < 0) { while (s1[len1] != 0u && len1 < 65536) len1++; }
    else        { len1 = n1; }
    if (n2 < 0) { while (s2[len2] != 0u && len2 < 65536) len2++; }
    else        { len2 = n2; }
    int nocase = ((flags & 0x00000011u) != 0u); /* NORM_IGNORECASE | LINGUISTIC_IGNORECASE */
    int m = (len1 < len2) ? len1 : len2;
    for (int i = 0; i < m; ++i) {
        uint16_t c1 = s1[i], c2 = s2[i];
        if (nocase) {
            if (c1 >= 'A' && c1 <= 'Z') c1 = (uint16_t)(c1 + 32u);
            if (c2 >= 'A' && c2 <= 'Z') c2 = (uint16_t)(c2 + 32u);
        }
        if (c1 < c2) { pe_stdcall_ret(1u, 36u); return; } /* CSTR_LESS_THAN */
        if (c1 > c2) { pe_stdcall_ret(3u, 36u); return; } /* CSTR_GREATER_THAN */
    }
    if (len1 < len2)      pe_stdcall_ret(1u, 36u);
    else if (len1 > len2) pe_stdcall_ret(3u, 36u);
    else                  pe_stdcall_ret(2u, 36u); /* CSTR_EQUAL */
}

static void bridge_GetFileInformationByHandleEx(void) {
    /* BOOL GetFileInformationByHandleEx(HANDLE hFile, FILE_INFO_BY_HANDLE_CLASS cls,
     *                                   LPVOID lpFileInformation, DWORD dwBufferSize) */
    HANDLE   h   = (HANDLE)(uintptr_t)pe_arg32(0);
    uint32_t cls = pe_arg32(1);
    uint32_t va  = pe_arg32(2);
    uint32_t sz  = pe_arg32(3);
    if (!va || sz == 0u || h == INVALID_HANDLE_VALUE || h == (HANDLE)0) {
        skyrecom_set_last_error(6u); /* ERROR_INVALID_HANDLE */
        pe_stdcall_ret(0u, 16u);
        return;
    }
    uint8_t* dst = (uint8_t*)guest_to_host_checked(va, sz, 1);
    if (!dst) {
        skyrecom_set_last_error(87u);
        pe_stdcall_ret(0u, 16u);
        return;
    }
    int64_t fsize = 0;
    skyrecom_get_file_size_ex(h, &fsize);
    uint64_t ct = 0, at = 0, wt = 0;
    skyrecom_get_file_time(h, &ct, &at, &wt);

    if (cls == 0u) { /* FileBasicInfo (40 bytes) */
        if (sz < 40u) { skyrecom_set_last_error(122u); pe_stdcall_ret(0u, 16u); return; }
        memset(dst, 0, 40u);
        memcpy(dst + 0,  &ct, 8u);
        memcpy(dst + 8,  &at, 8u);
        memcpy(dst + 16, &wt, 8u);
        memcpy(dst + 24, &wt, 8u);
        *(uint32_t*)(dst + 32) = FILE_ATTRIBUTE_NORMAL;
        pe_stdcall_ret(1u, 16u);
        return;
    }
    if (cls == 1u) { /* FileStandardInfo (24 bytes) */
        if (sz < 24u) { skyrecom_set_last_error(122u); pe_stdcall_ret(0u, 16u); return; }
        memset(dst, 0, 24u);
        memcpy(dst + 0, &fsize, 8u);
        memcpy(dst + 8, &fsize, 8u);
        *(uint32_t*)(dst + 16) = 1u; /* NumberOfLinks */
        dst[20] = 0u;                /* DeletePending */
        dst[21] = 0u;                /* Directory */
        pe_stdcall_ret(1u, 16u);
        return;
    }
    if (cls == 9u) { /* FileAttributeTagInfo (8 bytes) */
        if (sz < 8u) { skyrecom_set_last_error(122u); pe_stdcall_ret(0u, 16u); return; }
        *(uint32_t*)(dst + 0) = FILE_ATTRIBUTE_NORMAL;
        *(uint32_t*)(dst + 4) = 0u; /* ReparseTag = 0 (not a symlink) */
        pe_stdcall_ret(1u, 16u);
        return;
    }
    if (cls == 18u) { /* FileIdInfo (24 bytes) */
        if (sz < 24u) { skyrecom_set_last_error(122u); pe_stdcall_ret(0u, 16u); return; }
        memset(dst, 0, 24u);
        uint64_t vol = 0x534B595245434F4DULL;
        uint64_t fid = (uint64_t)(uintptr_t)h;
        memcpy(dst + 0, &vol, 8u);
        memcpy(dst + 8, &fid, 8u);
        pe_stdcall_ret(1u, 16u);
        return;
    }
    skyrecom_set_last_error(50u); /* ERROR_NOT_SUPPORTED */
    pe_stdcall_ret(0u, 16u);
}

static void bridge_ShellExecuteW(void) {
    /* HINSTANCE ShellExecuteW(hwnd, lpOperation, lpFile, lpParameters, lpDirectory, nShowCmd) — 6 args = 24 B */
    char file_a[256];
    const uint16_t* fw = (const uint16_t*)guest_to_host_checked(pe_arg32(2), 2u, 0);
    w16_to_ascii(fw, file_a, sizeof(file_a));
    fprintf(stderr, "[SKYRECOM:PE32] ShellExecuteW('%s') suppressed on Android\n", file_a);
    pe_stdcall_ret(33u, 24u); /* >32 indicates success in Win32 ShellExecute */
}

/* VCRUNTIME140.dll bridges */
static uint32_t vcrt_ensure_exc_va(void) {
    uint32_t va = __atomic_load_n(&s_guest_vcrt_exc_va, __ATOMIC_ACQUIRE);
    if (va == 0u) {
        br_lock();
        va = s_guest_vcrt_exc_va;
        if (va == 0u) {
            va = skyrecom_virtual_alloc(0u, 0x1000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
            if (va) {
                void* p = guest_to_host_checked(va, 64u, 1);
                if (p) memset(p, 0, 64u);
            }
            __atomic_store_n(&s_guest_vcrt_exc_va, va, __ATOMIC_RELEASE);
        }
        br_unlock();
    }
    return va;
}

static void vcrt_current_exception(void) {
    pe_cdecl_ret(vcrt_ensure_exc_va());
}

static void vcrt_current_exception_context(void) {
    uint32_t base = vcrt_ensure_exc_va();
    pe_cdecl_ret(base ? (base + 4u) : 0u);
}

static void vcrt_CxxThrowException(void) {
    /* void __stdcall _CxxThrowException(void* pExceptionObject, _ThrowInfo* pThrowInfo) */
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uint32_t obj_va  = pe_arg32(0);
    uint32_t ti_va   = pe_arg32(1);
    uint32_t argv_va = (SKYRECOM_REG_ESP(ctx) - 1088u) & ~15u;
    uint32_t* av = (uint32_t*)guest_to_host_checked(argv_va, 12u, 1);
    if (av) {
        av[0] = 0x19930520u; /* EH_MAGIC_NUMBER1 */
        av[1] = obj_va;
        av[2] = ti_va;
    }
    int seh_rc = skyrecom_x86_vm_seh_raise(0xE06D7363u, 1u, 3u, argv_va);
    if (seh_rc != 0) return;
    fprintf(stderr, "[SKYRECOM:PE32] Unhandled _CxxThrowException(obj=0x%08X, ti=0x%08X)\n", obj_va, ti_va);
    pe_stdcall_ret(0u, 8u);
}

static void vcrt_std_exception_copy(void) {
    /* void __cdecl __std_exception_copy(const __std_exception_data* from, __std_exception_data* to) */
    const uint32_t* src = (const uint32_t*)guest_to_host_checked(pe_arg32(0), 8u, 0);
    uint32_t*       dst = (uint32_t*)guest_to_host_checked(pe_arg32(1), 8u, 1);
    if (src && dst) {
        uint32_t what_va = src[0];
        uint8_t  do_free = (uint8_t)(src[1] & 0xFFu);
        dst[0] = 0u;
        dst[1] = 0u;
        if (do_free && what_va) {
            const char* s = (const char*)guest_to_host_checked(what_va, 1u, 0);
            if (s) {
                size_t len = strlen(s) + 1u;
                uint32_t cp = skyrecom_heap_alloc(SKYRECOM_PROCESS_HEAP_HANDLE, 0u, (uint32_t)len);
                if (cp) {
                    char* cdst = (char*)guest_to_host_checked(cp, (uint32_t)len, 1);
                    if (cdst) memcpy(cdst, s, len);
                    dst[0] = cp;
                    dst[1] = 1u;
                }
            }
        } else {
            dst[0] = what_va;
            dst[1] = 0u;
        }
    }
    pe_cdecl_ret(0u);
}

static void vcrt_std_exception_destroy(void) {
    /* void __cdecl __std_exception_destroy(__std_exception_data* data) */
    uint32_t* data = (uint32_t*)guest_to_host_checked(pe_arg32(0), 8u, 1);
    if (data) {
        if ((data[1] & 0xFFu) && data[0]) {
            skyrecom_heap_free(SKYRECOM_PROCESS_HEAP_HANDLE, 0u, data[0]);
        }
        data[0] = 0u;
        data[1] = 0u;
    }
    pe_cdecl_ret(0u);
}

static void vcrt_std_type_info_destroy_list(void) {
    uint32_t* root = (uint32_t*)guest_to_host_checked(pe_arg32(0), 4u, 1);
    if (root) *root = 0u;
    pe_cdecl_ret(0u);
}

static void vcrt_CxxFrameHandler3(void) {
    pe_cdecl_ret(1u); /* ExceptionContinueSearch */
}

static void vcrt_except_handler4_common(void) {
    pe_cdecl_ret(1u); /* ExceptionContinueSearch */
}

static void vcrt_std_terminate(void) {
    fprintf(stderr, "[SKYRECOM:PE32] Guest plugin called terminate/__std_terminate()\n");
    pe_cdecl_ret(0u);
}

/* api-ms-win-crt-math-l1-1-0.dll: MSVC x86-32 SSE2 & x87 compiler intrinsics */
static void ucrt_libm_sse2_cos_precise(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    ctx->xmm[0].f64[0] = cos(ctx->xmm[0].f64[0]);
    SKYRECOM_REG_ESP(ctx) += 4u;
}
static void ucrt_libm_sse2_sin_precise(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    ctx->xmm[0].f64[0] = sin(ctx->xmm[0].f64[0]);
    SKYRECOM_REG_ESP(ctx) += 4u;
}
static void ucrt_libm_sse2_sqrt_precise(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    ctx->xmm[0].f64[0] = sqrt(ctx->xmm[0].f64[0]);
    SKYRECOM_REG_ESP(ctx) += 4u;
}
static void ucrt_libm_sse2_acos_precise(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    ctx->xmm[0].f64[0] = acos(ctx->xmm[0].f64[0]);
    SKYRECOM_REG_ESP(ctx) += 4u;
}
static void ucrt_libm_sse2_log_precise(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    ctx->xmm[0].f64[0] = log(ctx->xmm[0].f64[0]);
    SKYRECOM_REG_ESP(ctx) += 4u;
}
static void ucrt_libm_sse2_pow_precise(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    ctx->xmm[0].f64[0] = pow(ctx->xmm[0].f64[0], ctx->xmm[1].f64[0]);
    SKYRECOM_REG_ESP(ctx) += 4u;
}
static void ucrt_CIfmod(void) {
    /* MSVC x86-32 x87 intrinsic: ST(1)=x, ST(0)=y -> pop 1 -> ST(0)=fmod(x, y) */
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    double y = ctx->st[ctx->fp_top & 7];
    double x = ctx->st[(ctx->fp_top + 1) & 7];
    ctx->fp_top = (ctx->fp_top + 1) & 7;
    ctx->st[ctx->fp_top] = fmod(x, y);
    SKYRECOM_REG_ESP(ctx) += 4u;
}
static void ucrt_CIatan2(void) {
    /* MSVC x86-32 x87 intrinsic: ST(1)=y, ST(0)=x -> pop 1 -> ST(0)=atan2(y, x) */
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    double x = ctx->st[ctx->fp_top & 7];
    double y = ctx->st[(ctx->fp_top + 1) & 7];
    ctx->fp_top = (ctx->fp_top + 1) & 7;
    ctx->st[ctx->fp_top] = atan2(y, x);
    SKYRECOM_REG_ESP(ctx) += 4u;
}

/* api-ms-win-crt-stdio-l1-1-0.dll: UCRT common stdio + _wfopen */
static void ucrt_acrt_iob_func(void) {
    uint32_t ix = pe_arg32(0);
    if (ix >= 3u) ix = 2u;
    uint32_t base = crt_ensure_iob_base();
    pe_cdecl_ret(base ? (base + ix * SKYRECOM_CRT_FILE_STRIDE) : 0u);
}

static void ucrt_wfopen(void) {
    char path[1024], mode[32];
    const uint16_t* wp = (const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0);
    const uint16_t* wm = (const uint16_t*)guest_to_host_checked(pe_arg32(1), 2u, 0);
    if (!wp || !wm) { pe_cdecl_ret(0u); return; }
    w16_to_ascii(wp, path, sizeof(path));
    w16_to_ascii(wm, mode, sizeof(mode));
    char host_path[1024];
    const char* open_path = (skyrecom_vfs_resolve_path(path, host_path, sizeof(host_path)) == 0) ? host_path : path;
    FILE* f = fopen(open_path, mode);
    if (!f) { pe_cdecl_ret(0u); return; }
    uint32_t base = crt_ensure_iob_base();
    uint32_t ret_va = 0u;
    br_lock();
    for (uint32_t i = 3u; i < SKYRECOM_CRT_FILE_SLOTS; ++i) {
        if (!s_crt_files[i]) {
            s_crt_files[i] = f;
            ret_va = base + i * SKYRECOM_CRT_FILE_STRIDE;
            break;
        }
    }
    br_unlock();
    if (!ret_va) fclose(f);
    pe_cdecl_ret(ret_va);
}

static void ucrt_stdio_common_vsprintf(void) {
    /* int __stdio_common_vsprintf(u64 opts [0..1], char* buf [2], size_t cnt [3],
     *                             const char* fmt [4], _locale_t loc [5], va_list va [6]) */
    uint32_t dst_va = pe_arg32(2);
    uint32_t cap    = pe_arg32(3);
    const char* fmt = (const char*)guest_to_host_checked(pe_arg32(4), 1u, 0);
    uint32_t va_va  = pe_arg32(6);
    if (!fmt) { pe_cdecl_ret((uint32_t)-1); return; }
    char* dst = (dst_va && cap > 0u) ? (char*)guest_to_host_checked(dst_va, cap, 1) : NULL;
    int n = pe_format_guest(dst, dst ? cap : 0u, fmt, va_va);
    pe_cdecl_ret((uint32_t)n);
}

static void ucrt_stdio_common_vfprintf(void) {
    /* int __stdio_common_vfprintf(u64 opts [0..1], FILE* stream [2],
     *                             const char* fmt [3], _locale_t loc [4], va_list va [5]) */
    FILE* f = crt_resolve_file(pe_arg32(2));
    const char* fmt = (const char*)guest_to_host_checked(pe_arg32(3), 1u, 0);
    uint32_t va_va  = pe_arg32(5);
    char buf[1024];
    int n = fmt ? pe_format_guest(buf, sizeof(buf), fmt, va_va) : 0;
    if (f && n > 0) fwrite(buf, 1u, (size_t)(n < (int)sizeof(buf) ? n : (int)sizeof(buf) - 1), f);
    pe_cdecl_ret((uint32_t)n);
}

static int pe_sscanf_guest(const char* src, size_t max_len, const char* fmt, uint32_t va_va) {
    if (!src || !fmt) return -1;
    const char* s = src;
    const char* s_end = (max_len == (size_t)-1 || max_len > 0x1000000u) ? NULL : (src + max_len);
    const char* f = fmt;
    uint32_t cur_va = va_va;
    int assigned = 0;

    while (*f) {
        if (isspace((unsigned char)*f)) {
            while (isspace((unsigned char)*f)) f++;
            while ((!s_end || s < s_end) && isspace((unsigned char)*s)) s++;
            continue;
        }
        if (*f != '%') {
            if ((s_end && s >= s_end) || *s == '\0' || *s != *f) break;
            s++; f++;
            continue;
        }
        f++;
        if (*f == '%') {
            if ((s_end && s >= s_end) || *s != '%') break;
            s++; f++;
            continue;
        }
        int suppress = 0;
        if (*f == '*') { suppress = 1; f++; }
        int width = 0;
        while (*f >= '0' && *f <= '9') { width = width * 10 + (*f - '0'); f++; }
        int len_mod = 0; /* -2=hh, -1=h, 0=default, 1=l, 2=ll */
        if (*f == 'h') { f++; if (*f == 'h') { len_mod = -2; f++; } else len_mod = -1; }
        else if (*f == 'l') { f++; if (*f == 'l') { len_mod = 2; f++; } else len_mod = 1; }
        else if (*f == 'I' && f[1] == '6' && f[2] == '4') { len_mod = 2; f += 3; }
        else if (*f == 'z') { f++; }

        char conv = *f ? *f++ : '\0';
        if (conv == '\0') break;

        if (conv == 'n') {
            if (!suppress) {
                const uint32_t* ap = (const uint32_t*)guest_to_host_checked(cur_va, 4u, 0);
                uint32_t out_va = ap ? *ap : 0u; cur_va += 4u;
                int32_t* out = out_va ? (int32_t*)guest_to_host_checked(out_va, 4u, 1) : NULL;
                if (out) *out = (int32_t)(s - src);
            }
            continue;
        }

        if (conv != 'c' && conv != '[') {
            while ((!s_end || s < s_end) && isspace((unsigned char)*s)) s++;
        }
        if ((s_end && s >= s_end) || *s == '\0') {
            return (assigned == 0) ? -1 : assigned;
        }

        uint32_t out_va = 0u;
        if (!suppress) {
            const uint32_t* ap = (const uint32_t*)guest_to_host_checked(cur_va, 4u, 0);
            out_va = ap ? *ap : 0u;
            cur_va += 4u;
        }

        if (conv == 'd' || conv == 'i' || conv == 'u' || conv == 'x' || conv == 'X' || conv == 'o') {
            char tmp[128];
            int k = 0;
            int lim = (width > 0 && width < 127) ? width : 127;
            if (k < lim && (!s_end || s + k < s_end) && (s[k] == '+' || s[k] == '-')) { tmp[k] = s[k]; k++; }
            while (k < lim && (!s_end || s + k < s_end) && s[k] != '\0') {
                unsigned char c = (unsigned char)s[k];
                int ok = isdigit(c) || ((conv == 'x' || conv == 'X' || conv == 'i') && (isxdigit(c) || c == 'x' || c == 'X'));
                if (!ok) break;
                tmp[k++] = (char)c;
            }
            tmp[k] = '\0';
            if (k == 0) break;
            int base = (conv == 'x' || conv == 'X') ? 16 : (conv == 'o' ? 8 : (conv == 'i' ? 0 : 10));
            char* ep = NULL;
            if (conv == 'u' || conv == 'x' || conv == 'X' || conv == 'o') {
                unsigned long long v = strtoull(tmp, &ep, base);
                if (ep == tmp) break;
                s += (ep - tmp);
                if (!suppress && out_va) {
                    if (len_mod == 2)      { uint64_t* o = (uint64_t*)guest_to_host_checked(out_va, 8u, 1); if (o) *o = (uint64_t)v; }
                    else if (len_mod == -1){ uint16_t* o = (uint16_t*)guest_to_host_checked(out_va, 2u, 1); if (o) *o = (uint16_t)v; }
                    else if (len_mod == -2){ uint8_t*  o = (uint8_t*) guest_to_host_checked(out_va, 1u, 1); if (o) *o = (uint8_t)v; }
                    else                   { uint32_t* o = (uint32_t*)guest_to_host_checked(out_va, 4u, 1); if (o) *o = (uint32_t)v; }
                    assigned++;
                }
            } else {
                long long v = strtoll(tmp, &ep, base);
                if (ep == tmp) break;
                s += (ep - tmp);
                if (!suppress && out_va) {
                    if (len_mod == 2)      { int64_t* o = (int64_t*)guest_to_host_checked(out_va, 8u, 1); if (o) *o = (int64_t)v; }
                    else if (len_mod == -1){ int16_t* o = (int16_t*)guest_to_host_checked(out_va, 2u, 1); if (o) *o = (int16_t)v; }
                    else if (len_mod == -2){ int8_t*  o = (int8_t*) guest_to_host_checked(out_va, 1u, 1); if (o) *o = (int8_t)v; }
                    else                   { int32_t* o = (int32_t*)guest_to_host_checked(out_va, 4u, 1); if (o) *o = (int32_t)v; }
                    assigned++;
                }
            }
        } else if (conv == 'f' || conv == 'F' || conv == 'e' || conv == 'E' || conv == 'g' || conv == 'G') {
            char tmp[128];
            int k = 0;
            int lim = (width > 0 && width < 127) ? width : 127;
            while (k < lim && (!s_end || s + k < s_end) && s[k] != '\0' && !isspace((unsigned char)s[k])) {
                tmp[k] = s[k];
                k++;
            }
            tmp[k] = '\0';
            char* ep = NULL;
            double dv = strtod(tmp, &ep);
            if (ep == tmp) break;
            s += (ep - tmp);
            if (!suppress && out_va) {
                if (len_mod >= 1) { double* o = (double*)guest_to_host_checked(out_va, 8u, 1); if (o) *o = dv; }
                else              { float*  o = (float*) guest_to_host_checked(out_va, 4u, 1); if (o) *o = (float)dv; }
                assigned++;
            }
        } else if (conv == 's') {
            int lim = (width > 0) ? width : 4095;
            char* o = (!suppress && out_va) ? (char*)guest_to_host_checked(out_va, 1u, 1) : NULL;
            int k = 0;
            while (k < lim && (!s_end || s < s_end) && *s != '\0' && !isspace((unsigned char)*s)) {
                if (o) o[k] = *s;
                s++; k++;
            }
            if (k == 0) break;
            if (o) o[k] = '\0';
            if (!suppress) assigned++;
        } else if (conv == 'c') {
            int lim = (width > 0) ? width : 1;
            char* o = (!suppress && out_va) ? (char*)guest_to_host_checked(out_va, (uint32_t)lim, 1) : NULL;
            int k = 0;
            while (k < lim && (!s_end || s < s_end) && *s != '\0') {
                if (o) o[k] = *s;
                s++; k++;
            }
            if (k < lim) break;
            if (!suppress) assigned++;
        } else if (conv == '[') {
            int neg = 0;
            if (*f == '^') { neg = 1; f++; }
            uint8_t set[256];
            memset(set, 0, sizeof(set));
            if (*f == ']') { set[(unsigned char)']'] = 1; f++; }
            while (*f && *f != ']') {
                if (f[1] == '-' && f[2] && f[2] != ']') {
                    unsigned char a = (unsigned char)f[0], b = (unsigned char)f[2];
                    for (unsigned c = a; c <= b; ++c) set[c] = 1;
                    f += 3;
                } else {
                    set[(unsigned char)*f++] = 1;
                }
            }
            if (*f == ']') f++;
            int lim = (width > 0) ? width : 4095;
            char* o = (!suppress && out_va) ? (char*)guest_to_host_checked(out_va, 1u, 1) : NULL;
            int k = 0;
            while (k < lim && (!s_end || s < s_end) && *s != '\0') {
                int in = set[(unsigned char)*s] ? 1 : 0;
                if (neg ? in : !in) break;
                if (o) o[k] = *s;
                s++; k++;
            }
            if (k == 0) break;
            if (o) o[k] = '\0';
            if (!suppress) assigned++;
        } else {
            break;
        }
    }
    return assigned;
}

static void ucrt_stdio_common_vsscanf(void) {
    /* int __stdio_common_vsscanf(u64 opts [0..1], const char* buf [2], size_t cnt [3],
     *                            const char* fmt [4], _locale_t loc [5], va_list va [6]) */
    const char* buf = (const char*)guest_to_host_checked(pe_arg32(2), 1u, 0);
    uint32_t    cnt = pe_arg32(3);
    const char* fmt = (const char*)guest_to_host_checked(pe_arg32(4), 1u, 0);
    uint32_t    va  = pe_arg32(6);
    int n = pe_sscanf_guest(buf, (cnt == 0xFFFFFFFFu) ? (size_t)-1 : (size_t)cnt, fmt, va);
    pe_cdecl_ret((uint32_t)n);
}

/* api-ms-win-crt-runtime/string/utility/heap bridges */
static void ucrt_initialize_onexit_table(void) {
    uint32_t* tbl = (uint32_t*)guest_to_host_checked(pe_arg32(0), 12u, 1);
    if (tbl) { tbl[0] = 0u; tbl[1] = 0u; tbl[2] = 0u; }
    pe_cdecl_ret(0u);
}
static void ucrt_register_onexit_function(void) { pe_cdecl_ret(0u); }
static void ucrt_execute_onexit_table(void)     { pe_cdecl_ret(0u); }
static void ucrt_crt_atexit(void)               { pe_cdecl_ret(0u); }
static void ucrt_seh_filter_dll(void)           { pe_cdecl_ret(0u); } /* EXCEPTION_CONTINUE_SEARCH */
static void ucrt_callnewh(void)                 { pe_cdecl_ret(0u); }

static void ucrt_strcpy_s(void) {
    /* errno_t strcpy_s(char* dst, rsize_t dst_sz, const char* src) */
    uint32_t dst_va = pe_arg32(0);
    uint32_t dst_sz = pe_arg32(1);
    const char* src = (const char*)guest_to_host_checked(pe_arg32(2), 1u, 0);
    char* dst = (dst_va && dst_sz > 0u) ? (char*)guest_to_host_checked(dst_va, dst_sz, 1) : NULL;
    if (!dst || dst_sz == 0u) { pe_cdecl_ret(22u); return; } /* EINVAL */
    if (!src) { dst[0] = '\0'; pe_cdecl_ret(22u); return; }
    size_t len = strlen(src);
    if (len + 1u > (size_t)dst_sz) {
        dst[0] = '\0';
        pe_cdecl_ret(34u); /* ERANGE */
        return;
    }
    memcpy(dst, src, len + 1u);
    pe_cdecl_ret(0u);
}

static void qsort_swap_bytes(uint8_t* a, uint8_t* b, uint32_t sz) {
    if (a == b) return;
    uint8_t tmp[256];
    uint32_t off = 0u;
    while (off < sz) {
        uint32_t chunk = (sz - off > sizeof(tmp)) ? (uint32_t)sizeof(tmp) : (sz - off);
        memcpy(tmp, a + off, chunk);
        memcpy(a + off, b + off, chunk);
        memcpy(b + off, tmp, chunk);
        off += chunk;
    }
}

static int qsort_call_guest_cmp(uint32_t cmp_va, uint32_t va_a, uint32_t va_b) {
    uint32_t args[2] = { va_a, va_b };
    uint32_t out_eax = 0u;
    if (skyrecom_x86_vm_call_cdecl(cmp_va, 2u, args, &out_eax) != 0) return 0;
    return (int32_t)out_eax;
}

static void ucrt_qsort(void) {
    /* void __cdecl qsort(void* base, size_t num, size_t size, int (__cdecl *compar)(const void*, const void*)) */
    uint32_t base_va = pe_arg32(0);
    uint32_t num     = pe_arg32(1);
    uint32_t sz      = pe_arg32(2);
    uint32_t cmp_va  = pe_arg32(3);
    if (base_va == 0u || num <= 1u || sz == 0u || cmp_va < SKYRECOM_MIN_VALID_VA) {
        pe_cdecl_ret(0u);
        return;
    }
    uint64_t total = (uint64_t)num * (uint64_t)sz;
    if (total > 0x40000000ULL) { pe_cdecl_ret(0u); return; }
    uint8_t* base = (uint8_t*)guest_to_host_checked(base_va, (uint32_t)total, 1);
    if (!base) { pe_cdecl_ret(0u); return; }

    /* Iterative in-place heapsort: O(N log N) worst-case, O(1) stack, re-entrant safe */
    for (int64_t start = (int64_t)(num / 2u) - 1; start >= 0; --start) {
        uint32_t root = (uint32_t)start;
        while (root * 2u + 1u < num) {
            uint32_t child = root * 2u + 1u;
            uint32_t sw = root;
            if (qsort_call_guest_cmp(cmp_va, base_va + sw * sz, base_va + child * sz) < 0) sw = child;
            if (child + 1u < num && qsort_call_guest_cmp(cmp_va, base_va + sw * sz, base_va + (child + 1u) * sz) < 0) {
                sw = child + 1u;
            }
            if (sw == root) break;
            qsort_swap_bytes(base + root * sz, base + sw * sz, sz);
            root = sw;
        }
    }
    for (uint32_t end = num - 1u; end > 0u; --end) {
        qsort_swap_bytes(base, base + end * sz, sz);
        uint32_t root = 0u;
        while (root * 2u + 1u < end) {
            uint32_t child = root * 2u + 1u;
            uint32_t sw = root;
            if (qsort_call_guest_cmp(cmp_va, base_va + sw * sz, base_va + child * sz) < 0) sw = child;
            if (child + 1u < end && qsort_call_guest_cmp(cmp_va, base_va + sw * sz, base_va + (child + 1u) * sz) < 0) {
                sw = child + 1u;
            }
            if (sw == root) break;
            qsort_swap_bytes(base + root * sz, base + sw * sz, sz);
            root = sw;
        }
    }
    pe_cdecl_ret(0u);
}

/* ============================================================================
 * Wave 7 SKSE Plugin Expansion (Issue #9):
 *   - KERNEL32: FormatMessageW, GetThreadId, Toolhelp32, msvcp140.dll 11 Win32 APIs
 *   - VCRUNTIME140: __std_type_info_name, __uncaught_exceptions, __AdjustPointer
 *   - UCRT (api-ms-win-crt-*): 100% coverage for Issue #9 plugins & real msvcp140.dll
 *   - MSVCP140 fallback: lock-free inline-futex _Mtx, _Cnd, _Thrd, _Lockit, _X*
 * ============================================================================ */

/* --- Inline futex helpers (zero global locks, zero heap allocs, 100% ARM64 multicore-safe) --- */
static inline void pe_futex_wait32(uint32_t* addr, uint32_t expected, const struct timespec* rel_ts) {
#if defined(__linux__) || defined(__ANDROID__)
    syscall(SYS_futex, addr, FUTEX_WAIT_PRIVATE, expected, rel_ts, NULL, 0);
#else
    (void)addr; (void)expected; (void)rel_ts;
    skyrecom_cpu_yield();
#endif
}

static inline void pe_futex_wake32(uint32_t* addr, int count) {
#if defined(__linux__) || defined(__ANDROID__)
    syscall(SYS_futex, addr, FUTEX_WAKE_PRIVATE, count, NULL, NULL, 0);
#else
    (void)addr; (void)count;
#endif
}

static inline void pe_cpu_pause(void) {
#if defined(__aarch64__)
    __asm__ __volatile__("yield" ::: "memory");
#elif defined(__x86_64__) || defined(__i386__)
    __asm__ __volatile__("pause" ::: "memory");
#endif
}

/* --- KERNEL32: FormatMessageW, GetThreadId, Toolhelp32 --- */
static void bridge_FormatMessageW(void) {
    uint32_t flags  = pe_arg32(0);
    uint32_t msg_id = pe_arg32(2);
    uint32_t buf_va = pe_arg32(4);
    uint32_t nSize  = pe_arg32(5);
    char msg[128];
    snprintf(msg, sizeof(msg), "Win32 error 0x%08X", msg_id);
    uint32_t len = (uint32_t)strlen(msg);
    if (flags & 0x0100u /* FORMAT_MESSAGE_ALLOCATE_BUFFER */) {
        uint32_t alloc_va = skyrecom_heap_alloc(skyrecom_get_process_heap(), HEAP_ZERO_MEMORY, (len + 1u) * 2u);
        if (!alloc_va) { pe_stdcall_ret(0u, 28u); return; }
        uint16_t* dst = (uint16_t*)guest_to_host_checked(alloc_va, (len + 1u) * 2u, 1);
        if (dst) ascii_to_w16(msg, dst, len + 1u);
        uint32_t* pp = (uint32_t*)guest_to_host_checked(buf_va, 4u, 1);
        if (pp) *pp = alloc_va;
        pe_stdcall_ret(len, 28u);
        return;
    }
    if (!buf_va || nSize == 0u) { pe_stdcall_ret(0u, 28u); return; }
    uint16_t* dst = (uint16_t*)guest_to_host_checked(buf_va, nSize * 2u, 1);
    if (!dst) { pe_stdcall_ret(0u, 28u); return; }
    size_t wrote = ascii_to_w16(msg, dst, nSize);
    pe_stdcall_ret((uint32_t)wrote, 28u);
}

static void bridge_GetThreadId(void) {
    uint32_t h = pe_arg32(0);
    if (h == 0u || h == 0xFFFFFFFFu) {
        skyrecom_set_last_error(6u);
        pe_stdcall_ret(0u, 4u);
        return;
    }
    if (h == 0xFFFFFFFEu) {
        pe_stdcall_ret(skyrecom_get_current_tid(), 4u);
        return;
    }
    uint32_t tid = (h & 0x00FFFFFFu);
    pe_stdcall_ret(tid ? tid : skyrecom_get_current_tid(), 4u);
}

static void bridge_CreateToolhelp32Snapshot(void) {
    uint32_t flags = pe_arg32(0);
    uint32_t pid   = pe_arg32(1);
    uint32_t handle = 0xFFFFFFFFu;
    br_lock();
    for (uint32_t i = 0u; i < SKYRECOM_MAX_TOOLHELP_SNAPS; ++i) {
        if (!s_th32_snaps[i].active) {
            skyrecom_toolhelp_snap_t* sn = &s_th32_snaps[i];
            memset(sn, 0, sizeof(*sn));
            sn->active = 1;
            sn->handle = SKYRECOM_TOOLHELP_HANDLE_TAG | (i + 1u);
            sn->flags  = flags;
            sn->pid    = pid ? pid : 0x1000u;
            sn->mod_handles[0] = SKYRECOM_HMOD_TESV;
            uint32_t cnt = skyrecom_pe_dll_enum_handles(&sn->mod_handles[1], SKYRECOM_MAX_GUEST_DLLS);
            sn->mod_count  = 1u + cnt;
            sn->mod_cursor = 0u;
            sn->thd_cursor = 0u;
            handle = sn->handle;
            break;
        }
    }
    br_unlock();
    if (handle == 0xFFFFFFFFu) skyrecom_set_last_error(8u);
    pe_stdcall_ret(handle, 8u);
}

static int th32_fill_thread_entry(uint32_t snap_h, uint32_t te_va, int is_first) {
    if ((snap_h & SKYRECOM_TOOLHELP_HANDLE_MASK) != SKYRECOM_TOOLHELP_HANDLE_TAG) return 0;
    uint32_t idx = (snap_h & 0x00FFFFFFu);
    if (idx == 0u || idx > SKYRECOM_MAX_TOOLHELP_SNAPS) return 0;
    uint32_t* te = (uint32_t*)guest_to_host_checked(te_va, 28u, 1);
    if (!te || te[0] < 28u) return 0;
    int ok = 0;
    uint32_t pid = 0x1000u;
    br_lock();
    skyrecom_toolhelp_snap_t* sn = &s_th32_snaps[idx - 1u];
    if (sn->active && sn->handle == snap_h) {
        if (is_first) sn->thd_cursor = 0u;
        if (sn->thd_cursor == 0u) {
            sn->thd_cursor = 1u;
            pid = sn->pid;
            ok = 1;
        }
    }
    br_unlock();
    if (!ok) { skyrecom_set_last_error(18u /* ERROR_NO_MORE_FILES */); return 0; }
    te[1] = 0u; /* cntUsage */
    te[2] = skyrecom_get_current_tid(); /* th32ThreadID */
    te[3] = pid; /* th32OwnerProcessID */
    te[4] = 8u;  /* tpBasePri */
    te[5] = 0u;  /* tpDeltaPri */
    te[6] = 0u;  /* dwFlags */
    return 1;
}

static void bridge_Thread32First(void) { pe_stdcall_ret((uint32_t)th32_fill_thread_entry(pe_arg32(0), pe_arg32(1), 1), 8u); }
static void bridge_Thread32Next(void)  { pe_stdcall_ret((uint32_t)th32_fill_thread_entry(pe_arg32(0), pe_arg32(1), 0), 8u); }

static int th32_fill_module_entry(uint32_t snap_h, uint32_t me_va, int is_first, int is_wide) {
    if ((snap_h & SKYRECOM_TOOLHELP_HANDLE_MASK) != SKYRECOM_TOOLHELP_HANDLE_TAG) return 0;
    uint32_t idx = (snap_h & 0x00FFFFFFu);
    if (idx == 0u || idx > SKYRECOM_MAX_TOOLHELP_SNAPS) return 0;
    uint32_t min_sz = is_wide ? 1064u : 548u;
    uint8_t* me = (uint8_t*)guest_to_host_checked(me_va, min_sz, 1);
    if (!me) return 0;
    uint32_t cb = 0u;
    memcpy(&cb, me, 4u);
    if (cb < min_sz) return 0;
    uint32_t hmod = 0u, pid = 0x1000u;
    int ok = 0;
    br_lock();
    skyrecom_toolhelp_snap_t* sn = &s_th32_snaps[idx - 1u];
    if (sn->active && sn->handle == snap_h) {
        if (is_first) sn->mod_cursor = 0u;
        if (sn->mod_cursor < sn->mod_count) {
            hmod = sn->mod_handles[sn->mod_cursor++];
            pid = sn->pid;
            ok = 1;
        }
    }
    br_unlock();
    if (!ok) { skyrecom_set_last_error(18u); return 0; }

    uint32_t base = SKYRECOM_HMOD_TESV, size = 0x01988000u;
    const char* name = "TESV.exe";
    const char* path = "C:\\TESV.exe";
    if (hmod != SKYRECOM_HMOD_TESV) {
        const skyrecom_guest_dll_t* d = skyrecom_pe_dll_get_info(hmod);
        if (d) {
            base = d->base_va;
            size = d->image_size;
            name = d->basename;
            path = d->win_path;
        } else {
            base = hmod;
            size = 0x10000u;
        }
    }
    memset(me + 4u, 0, min_sz - 4u);
    uint32_t hdr[8] = { cb, 1u, pid, 1u, 1u, base, size, hmod };
    memcpy(me, hdr, sizeof(hdr));
    if (is_wide) {
        ascii_to_w16(name, (uint16_t*)(me + 32u), 256u);
        ascii_to_w16(path, (uint16_t*)(me + 32u + 512u), 260u);
    } else {
        snprintf((char*)(me + 32u), 256u, "%s", name);
        snprintf((char*)(me + 32u + 256u), 260u, "%s", path);
    }
    return 1;
}

static void bridge_Module32FirstW(void) { pe_stdcall_ret((uint32_t)th32_fill_module_entry(pe_arg32(0), pe_arg32(1), 1, 1), 8u); }
static void bridge_Module32NextW(void)  { pe_stdcall_ret((uint32_t)th32_fill_module_entry(pe_arg32(0), pe_arg32(1), 0, 1), 8u); }
static void bridge_Module32First(void)  { pe_stdcall_ret((uint32_t)th32_fill_module_entry(pe_arg32(0), pe_arg32(1), 1, 0), 8u); }
static void bridge_Module32Next(void)   { pe_stdcall_ret((uint32_t)th32_fill_module_entry(pe_arg32(0), pe_arg32(1), 0, 0), 8u); }

/* --- KERNEL32: 11 Win32 APIs imported by Microsoft msvcp140.dll (x86) --- */
static void bridge_GetSystemTimePreciseAsFileTime(void) {
    uint32_t ft_va = pe_arg32(0);
    uint32_t* ft = ft_va ? (uint32_t*)guest_to_host_checked(ft_va, 8u, 1) : NULL;
    if (ft) {
        uint64_t ticks = 116444736000000000ULL;
#if !defined(_WIN32)
        struct timespec ts;
        if (clock_gettime(CLOCK_REALTIME, &ts) == 0) {
            ticks += (uint64_t)ts.tv_sec * 10000000ULL + (uint64_t)(ts.tv_nsec / 100);
        }
#endif
        ft[0] = (uint32_t)(ticks & 0xFFFFFFFFu);
        ft[1] = (uint32_t)(ticks >> 32);
    }
    pe_stdcall_ret(0u, 4u);
}

static void bridge_GetDiskFreeSpaceExW(void) {
    char narrow[512], host[1024];
    const uint16_t* wp = pe_arg32(0) ? (const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0) : NULL;
    w16_to_ascii(wp, narrow, sizeof(narrow));
    const char* dir = (narrow[0] && skyrecom_vfs_resolve_path(narrow, host, sizeof(host)) == 0) ? host : ".";
    uint64_t avail = 16ULL << 30, total = 64ULL << 30, free_b = 16ULL << 30;
#if !defined(_WIN32)
    struct statvfs sv;
    if (statvfs(dir, &sv) == 0) {
        avail  = (uint64_t)sv.f_bavail * (uint64_t)sv.f_frsize;
        total  = (uint64_t)sv.f_blocks * (uint64_t)sv.f_frsize;
        free_b = (uint64_t)sv.f_bfree  * (uint64_t)sv.f_frsize;
    }
#else
    (void)dir;
#endif
    uint64_t* p1 = pe_arg32(1) ? (uint64_t*)guest_to_host_checked(pe_arg32(1), 8u, 1) : NULL;
    uint64_t* p2 = pe_arg32(2) ? (uint64_t*)guest_to_host_checked(pe_arg32(2), 8u, 1) : NULL;
    uint64_t* p3 = pe_arg32(3) ? (uint64_t*)guest_to_host_checked(pe_arg32(3), 8u, 1) : NULL;
    if (p1) *p1 = avail;
    if (p2) *p2 = total;
    if (p3) *p3 = free_b;
    pe_stdcall_ret(1u, 16u);
}

static void bridge_SetFileAttributesW(void) {
    char narrow[512], host[1024];
    const uint16_t* wp = pe_arg32(0) ? (const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0) : NULL;
    w16_to_ascii(wp, narrow, sizeof(narrow));
    if (!narrow[0]) { skyrecom_set_last_error(2u); pe_stdcall_ret(0u, 8u); return; }
    const char* p = (skyrecom_vfs_resolve_path(narrow, host, sizeof(host)) == 0) ? host : narrow;
#if !defined(_WIN32)
    struct stat st;
    if (stat(p, &st) != 0) { skyrecom_set_last_error(2u); pe_stdcall_ret(0u, 8u); return; }
#else
    (void)p;
#endif
    pe_stdcall_ret(1u, 8u);
}

static void bridge_CreateFile2(void) {
    /* HANDLE CreateFile2(LPCWSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode,
     *                    DWORD dwCreationDisposition, LPCREATEFILE2_EXTENDED_PARAMETERS pEx) */
    char narrow[512];
    const uint16_t* wp = pe_arg32(0) ? (const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0) : NULL;
    w16_to_ascii(wp, narrow, sizeof(narrow));
    uint32_t attrs = 0x80u; /* FILE_ATTRIBUTE_NORMAL */
    uint32_t ex_va = pe_arg32(4);
    if (ex_va) {
        const uint32_t* ex = (const uint32_t*)guest_to_host_checked(ex_va, 16u, 0);
        if (ex && ex[0] >= 12u) attrs = ex[1] | ex[2];
    }
    HANDLE h = skyrecom_create_file_a(narrow, pe_arg32(1), pe_arg32(2), NULL, pe_arg32(3), attrs, NULL);
    pe_stdcall_ret((uint32_t)(uintptr_t)h, 20u);
}

static void bridge_CopyFile2(void) {
    char src_n[512], dst_n[512], src_h[1024], dst_h[1024];
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0), src_n, sizeof(src_n));
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(1), 2u, 0), dst_n, sizeof(dst_n));
    const char* sp = (skyrecom_vfs_resolve_path(src_n, src_h, sizeof(src_h)) == 0) ? src_h : src_n;
    const char* dp = (skyrecom_vfs_resolve_path(dst_n, dst_h, sizeof(dst_h)) == 0) ? dst_h : dst_n;
    FILE* fi = fopen(sp, "rb");
    if (!fi) { pe_stdcall_ret(0x80070002u, 12u); return; }
    FILE* fo = fopen(dp, "wb");
    if (!fo) { fclose(fi); pe_stdcall_ret(0x80070005u, 12u); return; }
    uint8_t buf[16384];
    size_t n;
    while ((n = fread(buf, 1u, sizeof(buf), fi)) > 0u) fwrite(buf, 1u, n, fo);
    fclose(fi);
    fclose(fo);
    pe_stdcall_ret(0u, 12u); /* S_OK */
}

static void bridge_CreateHardLinkW(void) {
    char dst_n[512], src_n[512], dst_h[1024], src_h[1024];
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0), dst_n, sizeof(dst_n));
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(1), 2u, 0), src_n, sizeof(src_n));
#if !defined(_WIN32)
    const char* dp = (skyrecom_vfs_resolve_path(dst_n, dst_h, sizeof(dst_h)) == 0) ? dst_h : dst_n;
    const char* sp = (skyrecom_vfs_resolve_path(src_n, src_h, sizeof(src_h)) == 0) ? src_h : src_n;
    int r = link(sp, dp);
    if (r != 0) skyrecom_set_last_error(5u);
    pe_stdcall_ret(r == 0 ? 1u : 0u, 12u);
#else
    (void)dst_h; (void)src_h;
    pe_stdcall_ret(0u, 12u);
#endif
}

static void bridge_CreateSymbolicLinkW(void) {
    char dst_n[512], src_n[512], dst_h[1024], src_h[1024];
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0), dst_n, sizeof(dst_n));
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(1), 2u, 0), src_n, sizeof(src_n));
#if !defined(_WIN32)
    const char* dp = (skyrecom_vfs_resolve_path(dst_n, dst_h, sizeof(dst_h)) == 0) ? dst_h : dst_n;
    const char* sp = (skyrecom_vfs_resolve_path(src_n, src_h, sizeof(src_h)) == 0) ? src_h : src_n;
    int r = symlink(sp, dp);
    if (r != 0) skyrecom_set_last_error(5u);
    pe_stdcall_ret(r == 0 ? 1u : 0u, 12u);
#else
    (void)dst_h; (void)src_h;
    pe_stdcall_ret(0u, 12u);
#endif
}

static void bridge_SetFileInformationByHandle(void) {
    /* BOOL SetFileInformationByHandle(HANDLE, FILE_INFO_BY_HANDLE_CLASS, LPVOID, DWORD) */
    uint32_t h = pe_arg32(0);
    if (h == 0u || h == 0xFFFFFFFFu) {
        skyrecom_set_last_error(6u);
        pe_stdcall_ret(0u, 16u);
        return;
    }
    pe_stdcall_ret(1u, 16u);
}

typedef struct {
    int      active;
    uint32_t handle;
    uint32_t cb_va;
    uint32_t ctx_va;
} pe_tp_work_t;
#define SKYRECOM_MAX_TP_WORKS 32u
static pe_tp_work_t s_tp_works[SKYRECOM_MAX_TP_WORKS];

static void bridge_CreateThreadpoolWork(void) {
    uint32_t cb_va  = pe_arg32(0);
    uint32_t ctx_va = pe_arg32(1);
    uint32_t h = 0u;
    br_lock();
    for (uint32_t i = 0u; i < SKYRECOM_MAX_TP_WORKS; ++i) {
        if (!s_tp_works[i].active) {
            s_tp_works[i].active = 1;
            s_tp_works[i].handle = 0x77004000u | (i + 1u);
            s_tp_works[i].cb_va  = cb_va;
            s_tp_works[i].ctx_va = ctx_va;
            h = s_tp_works[i].handle;
            break;
        }
    }
    br_unlock();
    pe_stdcall_ret(h, 12u);
}

static void bridge_SubmitThreadpoolWork(void) {
    uint32_t h = pe_arg32(0);
    uint32_t cb_va = 0u, ctx_va = 0u;
    if ((h & 0xFFFF0000u) == 0x77004000u) {
        uint32_t idx = (h & 0xFFFFu);
        if (idx >= 1u && idx <= SKYRECOM_MAX_TP_WORKS) {
            br_lock();
            if (s_tp_works[idx - 1u].active && s_tp_works[idx - 1u].handle == h) {
                cb_va  = s_tp_works[idx - 1u].cb_va;
                ctx_va = s_tp_works[idx - 1u].ctx_va;
            }
            br_unlock();
        }
    }
    if (cb_va != 0u) {
        uint32_t args[3] = { 0u, ctx_va, h };
        uint32_t dummy = 0u;
        skyrecom_x86_vm_call_stdcall(cb_va, 3u, args, &dummy);
    }
    pe_stdcall_ret(0u, 4u);
}

static void bridge_CloseThreadpoolWork(void) {
    uint32_t h = pe_arg32(0);
    if ((h & 0xFFFF0000u) == 0x77004000u) {
        uint32_t idx = (h & 0xFFFFu);
        if (idx >= 1u && idx <= SKYRECOM_MAX_TP_WORKS) {
            br_lock();
            if (s_tp_works[idx - 1u].active && s_tp_works[idx - 1u].handle == h) {
                s_tp_works[idx - 1u].active = 0;
            }
            br_unlock();
        }
    }
    pe_stdcall_ret(0u, 4u);
}

/* --- VCRUNTIME140.dll: __std_type_info_name, __uncaught_exceptions, __AdjustPointer --- */
static void vcrt_std_type_info_name(void) {
    /* const char* __cdecl __std_type_info_name(__std_type_info_data* data, __type_info_node* root) */
    uint32_t data_va = pe_arg32(0);
    if (!data_va) { pe_cdecl_ret(0u); return; }
    const uint32_t* d = (const uint32_t*)guest_to_host_checked(data_va, 8u, 0);
    if (!d) { pe_cdecl_ret(0u); return; }
    if (d[0] != 0u) { pe_cdecl_ret(d[0]); return; }
    pe_cdecl_ret(data_va + 4u); /* _DecoratedName inline at offset +4 */
}

static void vcrt_uncaught_exceptions(void) { pe_cdecl_ret(0u); }

static void vcrt_AdjustPointer(void) {
    /* void* __cdecl __AdjustPointer(void* pThis, const PMD* pmd) */
    uint32_t pthis  = pe_arg32(0);
    uint32_t pmd_va = pe_arg32(1);
    const int32_t* pmd = pmd_va ? (const int32_t*)guest_to_host_checked(pmd_va, 12u, 0) : NULL;
    if (!pthis || !pmd) { pe_cdecl_ret(pthis); return; }
    uint32_t res = (uint32_t)((int32_t)pthis + pmd[0]); /* mdisp */
    if (pmd[1] >= 0) { /* pdisp >= 0: virtual base */
        const uint32_t* vbptr_loc = (const uint32_t*)guest_to_host_checked((uint32_t)((int32_t)pthis + pmd[1]), 4u, 0);
        if (vbptr_loc && *vbptr_loc) {
            const int32_t* vdisp_loc = (const int32_t*)guest_to_host_checked((uint32_t)((int32_t)(*vbptr_loc) + pmd[2]), 4u, 0);
            if (vdisp_loc) res = (uint32_t)((int32_t)res + pmd[1] + *vdisp_loc);
        }
    }
    pe_cdecl_ret(res);
}

/* --- UCRT Math (api-ms-win-crt-math-l1-1-0.dll) --- */
static void ucrt_libm_sse2_exp_precise(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    ctx->xmm[0].f64[0] = exp(ctx->xmm[0].f64[0]);
    SKYRECOM_REG_ESP(ctx) += 4u;
}
static inline int16_t ucrt_fpclass_to_msvc(int cls) {
    switch (cls) {
        case FP_INFINITE:  return 1;  /* _FP_INFINITE */
        case FP_NAN:       return 2;  /* _FP_NAN */
        case FP_NORMAL:    return -1; /* _FP_NORMAL */
        case FP_SUBNORMAL: return -2; /* _FP_SUBNORMAL */
        default:           return 0;  /* _FP_ZERO */
    }
}
static void ucrt_dclass(void)    { pe_cdecl_ret((uint32_t)(int32_t)ucrt_fpclass_to_msvc(fpclassify(pe_arg_f64(0)))); }
static void ucrt_fdclass(void)   { pe_cdecl_ret((uint32_t)(int32_t)ucrt_fpclass_to_msvc(fpclassify(pe_arg_f32(0)))); }
static void ucrt_dsign(void)     { pe_cdecl_ret(signbit(pe_arg_f64(0)) ? 1u : 0u); }
static void ucrt_fdsign(void)    { pe_cdecl_ret(signbit(pe_arg_f32(0)) ? 1u : 0u); }
static void ucrt_roundf(void)    { pe_cdecl_ret_f64((double)roundf(pe_arg_f32(0))); }
static void ucrt_copysign(void)  { pe_cdecl_ret_f64(copysign(pe_arg_f64(0), pe_arg_f64(2))); }
static void ucrt_copysignf(void) { pe_cdecl_ret_f64((double)copysignf(pe_arg_f32(0), pe_arg_f32(1))); }
static void ucrt_lgamma(void)    { pe_cdecl_ret_f64(lgamma(pe_arg_f64(0))); }
static void ucrt_lgammaf(void)   { pe_cdecl_ret_f64((double)lgammaf(pe_arg_f32(0))); }
static void ucrt_frexp(void) {
    int exp_v = 0;
    double r = frexp(pe_arg_f64(0), &exp_v);
    int32_t* pexp = pe_arg32(2) ? (int32_t*)guest_to_host_checked(pe_arg32(2), 4u, 1) : NULL;
    if (pexp) *pexp = (int32_t)exp_v;
    pe_cdecl_ret_f64(r);
}

/* --- UCRT Stdio & Filesystem (api-ms-win-crt-stdio / filesystem / environment) --- */
static uint32_t crt_open_guest_file(const char* path, const char* mode) {
    if (!path || !mode) return 0u;
    char host_path[1024];
    const char* open_path = (skyrecom_vfs_resolve_path(path, host_path, sizeof(host_path)) == 0) ? host_path : path;
    FILE* f = fopen(open_path, mode);
    if (!f) return 0u;
    uint32_t base = crt_ensure_iob_base();
    uint32_t ret_va = 0u;
    br_lock();
    for (uint32_t i = 3u; i < SKYRECOM_CRT_FILE_SLOTS; ++i) {
        if (!s_crt_files[i]) {
            s_crt_files[i] = f;
            ret_va = base + i * SKYRECOM_CRT_FILE_STRIDE;
            break;
        }
    }
    br_unlock();
    if (!ret_va) {
        fclose(f);
    } else {
        void* slot_mem = guest_to_host_checked(ret_va, SKYRECOM_CRT_FILE_STRIDE, 1);
        if (slot_mem) memset(slot_mem, 0, SKYRECOM_CRT_FILE_STRIDE);
    }
    return ret_va;
}

static void ucrt_fopen_s(void) {
    /* errno_t fopen_s(FILE** pFile, const char* filename, const char* mode) */
    uint32_t* pfile = pe_arg32(0) ? (uint32_t*)guest_to_host_checked(pe_arg32(0), 4u, 1) : NULL;
    const char* path = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    const char* mode = (const char*)guest_to_host_checked(pe_arg32(2), 1u, 0);
    if (!pfile) { pe_cdecl_ret(22u); return; }
    *pfile = 0u;
    if (!path || !mode) { pe_cdecl_ret(22u); return; }
    uint32_t fv = crt_open_guest_file(path, mode);
    *pfile = fv;
    pe_cdecl_ret(fv ? 0u : (uint32_t)(errno ? errno : 2));
}

static void ucrt_fsopen(void) {
    const char* path = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    const char* mode = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    pe_cdecl_ret(crt_open_guest_file(path, mode));
}

static void ucrt_wfsopen(void) {
    char path[1024], mode[32];
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0), path, sizeof(path));
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(1), 2u, 0), mode, sizeof(mode));
    pe_cdecl_ret(crt_open_guest_file(path, mode));
}

static void ucrt_stdio_common_vsnprintf_s(void) {
    /* int __stdio_common_vsnprintf_s(u64 opts [0..1], char* buf [2], size_t bufsz [3],
     *                                size_t maxcount [4], const char* fmt [5], _locale_t loc [6], va_list va [7]) */
    uint32_t dst_va   = pe_arg32(2);
    uint32_t bufsz    = pe_arg32(3);
    uint32_t maxcount = pe_arg32(4);
    const char* fmt   = (const char*)guest_to_host_checked(pe_arg32(5), 1u, 0);
    uint32_t va_va    = pe_arg32(7);
    if (!fmt) { pe_cdecl_ret((uint32_t)-1); return; }
    uint32_t cap = bufsz;
    if (maxcount != 0xFFFFFFFFu && maxcount + 1u < cap) cap = maxcount + 1u;
    char* dst = (dst_va && cap > 0u) ? (char*)guest_to_host_checked(dst_va, cap, 1) : NULL;
    int n = pe_format_guest(dst, dst ? cap : 0u, fmt, va_va);
    pe_cdecl_ret((uint32_t)n);
}

static void ucrt_fseeki64(void) {
    FILE* f = crt_resolve_file(pe_arg32(0));
    int64_t off = (int64_t)pe_arg64(1);
    int origin  = (int)pe_arg32(3);
#if !defined(_WIN32)
    pe_cdecl_ret(f ? (uint32_t)fseeko(f, (off_t)off, origin) : (uint32_t)-1);
#else
    pe_cdecl_ret(f ? (uint32_t)fseek(f, (long)off, origin) : (uint32_t)-1);
#endif
}

static void ucrt_fgetpos(void) {
    FILE* f = crt_resolve_file(pe_arg32(0));
    int64_t* pos = pe_arg32(1) ? (int64_t*)guest_to_host_checked(pe_arg32(1), 8u, 1) : NULL;
    if (!f || !pos) { pe_cdecl_ret((uint32_t)-1); return; }
#if !defined(_WIN32)
    off_t p = ftello(f);
#else
    long p = ftell(f);
#endif
    if (p < 0) { pe_cdecl_ret((uint32_t)-1); return; }
    *pos = (int64_t)p;
    pe_cdecl_ret(0u);
}

static void ucrt_fsetpos(void) {
    FILE* f = crt_resolve_file(pe_arg32(0));
    const int64_t* pos = pe_arg32(1) ? (const int64_t*)guest_to_host_checked(pe_arg32(1), 8u, 0) : NULL;
    if (!f || !pos) { pe_cdecl_ret((uint32_t)-1); return; }
#if !defined(_WIN32)
    pe_cdecl_ret((uint32_t)fseeko(f, (off_t)(*pos), SEEK_SET));
#else
    pe_cdecl_ret((uint32_t)fseek(f, (long)(*pos), SEEK_SET));
#endif
}

static void ucrt_get_stream_buffer_pointers(void) {
    /* errno_t _get_stream_buffer_pointers(FILE* f, char*** base, char*** ptr, int** cnt)
     * Return valid non-NULL pointers into the guest FILE struct's 32-byte slot:
     *   [fp_va + 0] = char* _ptr  (initially NULL)
     *   [fp_va + 4] = int   _cnt  (initially 0)
     *   [fp_va + 8] = char* _base (initially NULL)
     * Required by MSVC STL basic_filebuf::_Init() -> basic_streambuf::gptr()/sgetc()/sbumpc(). */
    uint32_t fp_va = pe_arg32(0);
    uint32_t base_va = crt_ensure_iob_base();
    uint32_t* pbase = pe_arg32(1) ? (uint32_t*)guest_to_host_checked(pe_arg32(1), 4u, 1) : NULL;
    uint32_t* pptr  = pe_arg32(2) ? (uint32_t*)guest_to_host_checked(pe_arg32(2), 4u, 1) : NULL;
    uint32_t* pcnt  = pe_arg32(3) ? (uint32_t*)guest_to_host_checked(pe_arg32(3), 4u, 1) : NULL;
    if (!fp_va || !base_va || fp_va < base_va ||
        fp_va >= base_va + SKYRECOM_CRT_FILE_SLOTS * SKYRECOM_CRT_FILE_STRIDE) {
        if (pbase) *pbase = 0u;
        if (pptr)  *pptr  = 0u;
        if (pcnt)  *pcnt  = 0u;
        pe_cdecl_ret(22u); /* EINVAL */
        return;
    }
    uint32_t* slot = (uint32_t*)guest_to_host_checked(fp_va, 12u, 1);
    if (slot) { slot[0] = 0u; slot[1] = 0u; slot[2] = 0u; }
    if (pptr)  *pptr  = fp_va + 0u;
    if (pcnt)  *pcnt  = fp_va + 4u;
    if (pbase) *pbase = fp_va + 8u;
    pe_cdecl_ret(0u);
}

static void ucrt_fgetwc(void) {
    FILE* f = crt_resolve_file(pe_arg32(0));
    if (!f) { pe_cdecl_ret(0xFFFFu); return; }
    int c = fgetc(f);
    pe_cdecl_ret((c == EOF) ? 0xFFFFu : (uint32_t)(c & 0xFF));
}
static void ucrt_fputwc(void) {
    uint16_t wc = (uint16_t)pe_arg32(0);
    FILE* f = crt_resolve_file(pe_arg32(1));
    if (!f) { pe_cdecl_ret(0xFFFFu); return; }
    int r = fputc((int)(wc & 0xFFu), f);
    pe_cdecl_ret((r == EOF) ? 0xFFFFu : (uint32_t)wc);
}
static void ucrt_ungetwc(void) {
    uint16_t wc = (uint16_t)pe_arg32(0);
    FILE* f = crt_resolve_file(pe_arg32(1));
    if (!f || wc == 0xFFFFu) { pe_cdecl_ret(0xFFFFu); return; }
    int r = ungetc((int)(wc & 0xFFu), f);
    pe_cdecl_ret((r == EOF) ? 0xFFFFu : (uint32_t)wc);
}

static void ucrt_lock_file(void) {
#if !defined(_WIN32)
    FILE* f = crt_resolve_file(pe_arg32(0));
    if (f) flockfile(f);
#endif
    pe_cdecl_ret(0u);
}
static void ucrt_unlock_file(void) {
#if !defined(_WIN32)
    FILE* f = crt_resolve_file(pe_arg32(0));
    if (f) funlockfile(f);
#endif
    pe_cdecl_ret(0u);
}

static void ucrt_stat64i32(void) {
    /* int _stat64i32(const char* path, struct _stat64i32* st) — 48-byte MSVC layout */
    const char* path = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    uint8_t* dst = pe_arg32(1) ? (uint8_t*)guest_to_host_checked(pe_arg32(1), 48u, 1) : NULL;
    if (!path || !dst) { pe_cdecl_ret((uint32_t)-1); return; }
    char host[1024];
    const char* rp = (skyrecom_vfs_resolve_path(path, host, sizeof(host)) == 0) ? host : path;
    struct stat st;
    if (stat(rp, &st) != 0) { pe_cdecl_ret((uint32_t)-1); return; }
    memset(dst, 0, 48u);
    uint16_t mode = 0x01B6u; /* read/write */
    if (S_ISDIR(st.st_mode)) mode |= 0x4000u; else mode |= 0x8000u;
    uint16_t nlink = (uint16_t)(st.st_nlink ? st.st_nlink : 1);
    int32_t sz = (int32_t)st.st_size;
    int64_t at = (int64_t)st.st_atime, mt = (int64_t)st.st_mtime, ct = (int64_t)st.st_ctime;
    memcpy(dst + 6u,  &mode,  2u);
    memcpy(dst + 8u,  &nlink, 2u);
    memcpy(dst + 20u, &sz,    4u);
    memcpy(dst + 24u, &at,    8u);
    memcpy(dst + 32u, &mt,    8u);
    memcpy(dst + 40u, &ct,    8u);
    pe_cdecl_ret(0u);
}

static void ucrt_mkdir(void) {
    const char* path = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    if (!path) { pe_cdecl_ret((uint32_t)-1); return; }
    char host[1024];
    const char* rp = (skyrecom_vfs_resolve_path(path, host, sizeof(host)) == 0) ? host : path;
#if !defined(_WIN32)
    pe_cdecl_ret((uint32_t)mkdir(rp, 0775));
#else
    (void)rp;
    pe_cdecl_ret(0u);
#endif
}

static void ucrt_wremove(void) {
    char p[512], h[1024];
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0), p, sizeof(p));
    const char* rp = (skyrecom_vfs_resolve_path(p, h, sizeof(h)) == 0) ? h : p;
    pe_cdecl_ret((uint32_t)remove(rp));
}
static void ucrt_wrmdir(void) {
    char p[512], h[1024];
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0), p, sizeof(p));
    const char* rp = (skyrecom_vfs_resolve_path(p, h, sizeof(h)) == 0) ? h : p;
#if !defined(_WIN32)
    pe_cdecl_ret((uint32_t)rmdir(rp));
#else
    (void)rp;
    pe_cdecl_ret((uint32_t)-1);
#endif
}
static void ucrt_wchdir(void) { pe_cdecl_ret(0u); }
static void ucrt_wrename(void) {
    char p1[512], p2[512], h1[1024], h2[1024];
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0), p1, sizeof(p1));
    w16_to_ascii((const uint16_t*)guest_to_host_checked(pe_arg32(1), 2u, 0), p2, sizeof(p2));
    const char* r1 = (skyrecom_vfs_resolve_path(p1, h1, sizeof(h1)) == 0) ? h1 : p1;
    const char* r2 = (skyrecom_vfs_resolve_path(p2, h2, sizeof(h2)) == 0) ? h2 : p2;
    pe_cdecl_ret((uint32_t)rename(r1, r2));
}
static void ucrt_wgetcwd(void) {
    uint32_t buf_va = pe_arg32(0);
    int maxlen = (int)pe_arg32(1);
    const char* cwd = "C:\\";
    if (!buf_va) {
        uint32_t cap = (maxlen > 4) ? (uint32_t)maxlen : 260u;
        buf_va = skyrecom_heap_alloc(SKYRECOM_PROCESS_HEAP_HANDLE, HEAP_ZERO_MEMORY, cap * 2u);
        if (!buf_va) { pe_cdecl_ret(0u); return; }
        maxlen = (int)cap;
    }
    if (maxlen < 4) { pe_cdecl_ret(0u); return; }
    uint16_t* dst = (uint16_t*)guest_to_host_checked(buf_va, (uint32_t)maxlen * 2u, 1);
    if (!dst) { pe_cdecl_ret(0u); return; }
    ascii_to_w16(cwd, dst, (size_t)maxlen);
    pe_cdecl_ret(buf_va);
}

/* --- UCRT Convert / String / Multibyte / Runtime / Utility --- */
static void ucrt_wcstod(void) {
    uint32_t s_va = pe_arg32(0);
    uint32_t end_va = pe_arg32(1);
    char narrow[256];
    const uint16_t* ws = (const uint16_t*)guest_to_host_checked(s_va, 2u, 0);
    w16_to_ascii(ws, narrow, sizeof(narrow));
    char* endp = NULL;
    double v = strtod(narrow, &endp);
    if (end_va) {
        uint32_t* pe = (uint32_t*)guest_to_host_checked(end_va, 4u, 1);
        if (pe) *pe = s_va + (uint32_t)((endp ? (size_t)(endp - narrow) : 0u) * 2u);
    }
    pe_cdecl_ret_f64(v);
}
static void ucrt_wcstof(void) {
    uint32_t s_va = pe_arg32(0);
    uint32_t end_va = pe_arg32(1);
    char narrow[256];
    const uint16_t* ws = (const uint16_t*)guest_to_host_checked(s_va, 2u, 0);
    w16_to_ascii(ws, narrow, sizeof(narrow));
    char* endp = NULL;
    float v = strtof(narrow, &endp);
    if (end_va) {
        uint32_t* pe = (uint32_t*)guest_to_host_checked(end_va, 4u, 1);
        if (pe) *pe = s_va + (uint32_t)((endp ? (size_t)(endp - narrow) : 0u) * 2u);
    }
    pe_cdecl_ret_f64((double)v);
}
static void ucrt_mbsicmp(void) {
    const char* a = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    const char* b = (const char*)guest_to_host_checked(pe_arg32(1), 1u, 0);
    pe_cdecl_ret((uint32_t)ci_cmp(a, b));
}
static void ucrt_wcsnlen(void) {
    const uint16_t* ws = (const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0);
    uint32_t maxn = pe_arg32(1);
    uint32_t n = 0u;
    if (ws) { while (n < maxn && ws[n] != 0u) n++; }
    pe_cdecl_ret(n);
}
static void ucrt_strncnt(void) {
    const char* s = (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0);
    uint32_t maxn = pe_arg32(1);
    uint32_t n = 0u;
    if (s) { while (n < maxn && s[n] != '\0') n++; }
    pe_cdecl_ret(n);
}
static void ucrt_wcsdup(void) {
    const uint16_t* ws = (const uint16_t*)guest_to_host_checked(pe_arg32(0), 2u, 0);
    if (!ws) { pe_cdecl_ret(0u); return; }
    size_t len = 0u;
    while (ws[len] != 0u && len < 65535u) len++;
    uint32_t dst_va = skyrecom_heap_alloc(SKYRECOM_PROCESS_HEAP_HANDLE, 0u, (uint32_t)((len + 1u) * 2u));
    if (dst_va) {
        uint16_t* dst = (uint16_t*)guest_to_host_checked(dst_va, (uint32_t)((len + 1u) * 2u), 1);
        if (dst) { memcpy(dst, ws, len * 2u); dst[len] = 0u; }
    }
    pe_cdecl_ret(dst_va);
}
static void ucrt_wcscpy_s(void) {
    uint32_t dst_va = pe_arg32(0), dst_sz = pe_arg32(1);
    const uint16_t* src = (const uint16_t*)guest_to_host_checked(pe_arg32(2), 2u, 0);
    uint16_t* dst = (dst_va && dst_sz > 0u) ? (uint16_t*)guest_to_host_checked(dst_va, dst_sz * 2u, 1) : NULL;
    if (!dst || dst_sz == 0u) { pe_cdecl_ret(22u); return; }
    if (!src) { dst[0] = 0u; pe_cdecl_ret(22u); return; }
    size_t len = 0u;
    while (src[len] != 0u && len < dst_sz) len++;
    if (len >= dst_sz) { dst[0] = 0u; pe_cdecl_ret(34u); return; }
    memcpy(dst, src, (len + 1u) * 2u);
    pe_cdecl_ret(0u);
}
static uint32_t s_guest_new_handler_va = 0u;
static void ucrt_set_new_handler(void) {
    uint32_t prev = __atomic_exchange_n(&s_guest_new_handler_va, pe_arg32(0), __ATOMIC_ACQ_REL);
    pe_cdecl_ret(prev);
}
static void ucrt_invoke_watson(void) {
    fprintf(stderr, "[SKYRECOM:PE32] Guest plugin called _invoke_watson()\n");
    pe_cdecl_ret(0u);
}
static void ucrt_rand_s(void) {
    uint32_t* out = pe_arg32(0) ? (uint32_t*)guest_to_host_checked(pe_arg32(0), 4u, 1) : NULL;
    if (!out) { pe_cdecl_ret(22u); return; }
#if defined(__ANDROID__)
    *out = arc4random();
#else
    *out = ((uint32_t)rand() << 16) ^ (uint32_t)rand();
#endif
    pe_cdecl_ret(0u);
}

/* --- UCRT wide ctype / btowc / _aligned_malloc (used by open-source Microsoft STL msvcp140*.dll) --- */
static void ucrt_btowc(void) {
    int c = (int)pe_arg32(0);
    pe_cdecl_ret((c == EOF || c < 0 || c > 255) ? 0xFFFFu : (uint32_t)(c & 0xFF));
}
static void ucrt_iswalnum(void)  { uint16_t w = (uint16_t)pe_arg32(0); pe_cdecl_ret((w < 128u && isalnum(w)) ? 1u : 0u); }
static void ucrt_iswxdigit(void) { uint16_t w = (uint16_t)pe_arg32(0); pe_cdecl_ret((w < 128u && isxdigit(w)) ? 1u : 0u); }
static void ucrt_iswspace(void)  { uint16_t w = (uint16_t)pe_arg32(0); pe_cdecl_ret((w < 128u && isspace(w)) ? 1u : 0u); }
static void ucrt_iswdigit(void)  { uint16_t w = (uint16_t)pe_arg32(0); pe_cdecl_ret((w < 128u && isdigit(w)) ? 1u : 0u); }
static void ucrt_aligned_malloc(void) {
    uint32_t sz = pe_arg32(0);
    uint32_t al = pe_arg32(1);
    if (al < 8u || (al & (al - 1u)) != 0u) al = 16u;
    uint32_t total = (sz ? sz : 1u) + al + 4u;
    uint32_t raw = skyrecom_heap_alloc(SKYRECOM_PROCESS_HEAP_HANDLE, 0u, total);
    if (!raw) { pe_cdecl_ret(0u); return; }
    uint32_t aligned = (raw + 4u + al - 1u) & ~(al - 1u);
    uint32_t* back = (uint32_t*)guest_to_host_checked(aligned - 4u, 4u, 1);
    if (back) *back = raw;
    pe_cdecl_ret(aligned);
}
static void ucrt_aligned_free(void) {
    uint32_t aligned = pe_arg32(0);
    if (aligned) {
        const uint32_t* back = (const uint32_t*)guest_to_host_checked(aligned - 4u, 4u, 0);
        uint32_t raw = back ? *back : aligned;
        skyrecom_heap_free(SKYRECOM_PROCESS_HEAP_HANDLE, 0u, raw);
    }
    pe_cdecl_ret(0u);
}

/* --- UCRT Locale & Time (api-ms-win-crt-locale / time) --- */
static uint32_t s_guest_lc_block_va = 0u;
static uint32_t ucrt_ensure_lc_block(void) {
    uint32_t va = __atomic_load_n(&s_guest_lc_block_va, __ATOMIC_ACQUIRE);
    if (va != 0u) return va;
    br_lock();
    va = s_guest_lc_block_va;
    if (va == 0u) {
        uint32_t page = skyrecom_virtual_alloc(0u, 0x1000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (page) {
            uint8_t* p = (uint8_t*)guest_to_host_checked(page, 0x1000u, 1);
            if (p) {
                memset(p, 0, 0x1000u);
                /* +0x000: 6 wchar_t* pointers (locale names = NULL for C locale)
                 * +0x040: wchar_t "C"
                 * +0x060: char _Getdays
                 * +0x120: wchar_t _W_Getdays
                 * +0x2A0: char _Getmonths
                 * +0x3E0: wchar_t _W_Getmonths
                 * +0x680: char "" (_Gettnames) / wchar_t L"" (_W_Gettnames) */
                const char* days = ":Sun:Sunday:Mon:Monday:Tue:Tuesday:Wed:Wednesday:Thu:Thursday:Fri:Friday:Sat:Saturday";
                const char* mons = ":Jan:January:Feb:February:Mar:March:Apr:April:May:May:Jun:June:Jul:July:Aug:August:Sep:September:Oct:October:Nov:November:Dec:December";
                ascii_to_w16("C",  (uint16_t*)(p + 0x040u), 8u);
                snprintf((char*)(p + 0x060u), 190u, "%s", days);
                ascii_to_w16(days, (uint16_t*)(p + 0x120u), 190u);
                snprintf((char*)(p + 0x2A0u), 300u, "%s", mons);
                ascii_to_w16(mons, (uint16_t*)(p + 0x3E0u), 300u);
            }
        }
        va = page;
        __atomic_store_n(&s_guest_lc_block_va, va, __ATOMIC_RELEASE);
    }
    br_unlock();
    return va;
}
static void ucrt_lc_codepage_func(void)    { pe_cdecl_ret(0u); }
static void ucrt_lc_collate_cp_func(void)  { pe_cdecl_ret(0u); }
static void ucrt_lc_locale_name_func(void) { pe_cdecl_ret(ucrt_ensure_lc_block()); }
static void ucrt_wsetlocale(void) {
    uint32_t b = ucrt_ensure_lc_block();
    pe_cdecl_ret(b ? (b + 0x040u) : 0u);
}
static void ucrt_pctype_func(void) {
    uint32_t ptr_va = crt_ensure_pctype_ptr_va();
    const uint32_t* slot = ptr_va ? (const uint32_t*)guest_to_host_checked(ptr_va, 4u, 0) : NULL;
    pe_cdecl_ret(slot ? *slot : 0u);
}
static void ucrt_Getdays(void)    { uint32_t b = ucrt_ensure_lc_block(); pe_cdecl_ret(b ? (b + 0x060u) : 0u); }
static void ucrt_W_Getdays(void)  { uint32_t b = ucrt_ensure_lc_block(); pe_cdecl_ret(b ? (b + 0x120u) : 0u); }
static void ucrt_Getmonths(void)  { uint32_t b = ucrt_ensure_lc_block(); pe_cdecl_ret(b ? (b + 0x2A0u) : 0u); }
static void ucrt_W_Getmonths(void){ uint32_t b = ucrt_ensure_lc_block(); pe_cdecl_ret(b ? (b + 0x3E0u) : 0u); }
static void ucrt_Gettnames(void) {
    uint32_t p = skyrecom_heap_alloc(SKYRECOM_PROCESS_HEAP_HANDLE, HEAP_ZERO_MEMORY, 16u);
    pe_cdecl_ret(p);
}

static void guest_tm_to_host(const int32_t* g, struct tm* h) {
    memset(h, 0, sizeof(*h));
    h->tm_sec   = g[0]; h->tm_min   = g[1]; h->tm_hour  = g[2];
    h->tm_mday  = g[3]; h->tm_mon   = g[4]; h->tm_year  = g[5];
    h->tm_wday  = g[6]; h->tm_yday  = g[7]; h->tm_isdst = g[8];
}
static void host_tm_to_guest(const struct tm* h, int32_t* g) {
    g[0] = h->tm_sec;  g[1] = h->tm_min;  g[2] = h->tm_hour;
    g[3] = h->tm_mday; g[4] = h->tm_mon;  g[5] = h->tm_year;
    g[6] = h->tm_wday; g[7] = h->tm_yday; g[8] = h->tm_isdst;
}
static void ucrt_mktime64(void) {
    int32_t* g = pe_arg32(0) ? (int32_t*)guest_to_host_checked(pe_arg32(0), 36u, 1) : NULL;
    if (!g) { pe_cdecl_ret64((uint64_t)-1LL); return; }
    struct tm t; guest_tm_to_host(g, &t);
    time_t r = mktime(&t);
    host_tm_to_guest(&t, g);
    pe_cdecl_ret64((uint64_t)(int64_t)r);
}
static void ucrt_mkgmtime64(void) {
    int32_t* g = pe_arg32(0) ? (int32_t*)guest_to_host_checked(pe_arg32(0), 36u, 1) : NULL;
    if (!g) { pe_cdecl_ret64((uint64_t)-1LL); return; }
    struct tm t; guest_tm_to_host(g, &t);
#if !defined(_WIN32)
    time_t r = timegm(&t);
#else
    time_t r = mktime(&t);
#endif
    host_tm_to_guest(&t, g);
    pe_cdecl_ret64((uint64_t)(int64_t)r);
}
static void ucrt_gmtime64_s(void) {
    int32_t* g = pe_arg32(0) ? (int32_t*)guest_to_host_checked(pe_arg32(0), 36u, 1) : NULL;
    const int64_t* pt = pe_arg32(1) ? (const int64_t*)guest_to_host_checked(pe_arg32(1), 8u, 0) : NULL;
    if (!g || !pt || *pt < 0) { pe_cdecl_ret(22u); return; }
    time_t tv = (time_t)(*pt);
    struct tm res;
#if !defined(_WIN32)
    if (!gmtime_r(&tv, &res)) { pe_cdecl_ret(22u); return; }
#else
    struct tm* tmp = gmtime(&tv);
    if (!tmp) { pe_cdecl_ret(22u); return; }
    res = *tmp;
#endif
    host_tm_to_guest(&res, g);
    pe_cdecl_ret(0u);
}
static void ucrt_localtime64_s(void) {
    int32_t* g = pe_arg32(0) ? (int32_t*)guest_to_host_checked(pe_arg32(0), 36u, 1) : NULL;
    const int64_t* pt = pe_arg32(1) ? (const int64_t*)guest_to_host_checked(pe_arg32(1), 8u, 0) : NULL;
    if (!g || !pt || *pt < 0) { pe_cdecl_ret(22u); return; }
    time_t tv = (time_t)(*pt);
    struct tm res;
#if !defined(_WIN32)
    if (!localtime_r(&tv, &res)) { pe_cdecl_ret(22u); return; }
#else
    struct tm* tmp = localtime(&tv);
    if (!tmp) { pe_cdecl_ret(22u); return; }
    res = *tmp;
#endif
    host_tm_to_guest(&res, g);
    pe_cdecl_ret(0u);
}
static void ucrt_strftime(void) {
    uint32_t dst_va = pe_arg32(0), maxn = pe_arg32(1);
    const char* fmt = (const char*)guest_to_host_checked(pe_arg32(2), 1u, 0);
    const int32_t* g = pe_arg32(3) ? (const int32_t*)guest_to_host_checked(pe_arg32(3), 36u, 0) : NULL;
    char* dst = (dst_va && maxn > 0u) ? (char*)guest_to_host_checked(dst_va, maxn, 1) : NULL;
    if (!dst || !fmt || !g) { pe_cdecl_ret(0u); return; }
    struct tm t; guest_tm_to_host(g, &t);
    pe_cdecl_ret((uint32_t)strftime(dst, maxn, fmt, &t));
}
static void ucrt_Wcsftime(void) {
    uint32_t dst_va = pe_arg32(0), maxn = pe_arg32(1);
    const uint16_t* wfmt = (const uint16_t*)guest_to_host_checked(pe_arg32(2), 2u, 0);
    const int32_t* g = pe_arg32(3) ? (const int32_t*)guest_to_host_checked(pe_arg32(3), 36u, 0) : NULL;
    uint16_t* dst = (dst_va && maxn > 0u) ? (uint16_t*)guest_to_host_checked(dst_va, maxn * 2u, 1) : NULL;
    if (!dst || !wfmt || !g) { pe_cdecl_ret(0u); return; }
    char fmt[128], tmp[512];
    w16_to_ascii(wfmt, fmt, sizeof(fmt));
    struct tm t; guest_tm_to_host(g, &t);
    size_t n = strftime(tmp, sizeof(tmp), fmt, &t);
    if (n == 0u || n >= maxn) { dst[0] = 0u; pe_cdecl_ret(0u); return; }
    ascii_to_w16(tmp, dst, maxn);
    pe_cdecl_ret((uint32_t)n);
}

/* ============================================================================
 * MSVCP140.dll Native Fallback Bridges (used when user has NOT dropped real msvcp140.dll)
 * Lock-free inline ARM64 futex layout inside guest _Mtx_internal_imp_t (48 B)
 * and _Cnd_internal_imp_t (40 B) — 100% zero-init safe for constexpr std::mutex!
 *   mtx[0] = futex state (0=unlocked, 1=locked, 2=contended)
 *   mtx[1] = owner_tid
 *   mtx[2] = recursion count
 *   mtx[3] = type flags (_Mtx_recursive = 0x100)
 * ============================================================================ */
static int msvcp_mtx_lock_impl(uint32_t mtx_va, int trylock_only) {
    if (!mtx_va) return 2; /* _Thrd_error */
    uint32_t* m = (uint32_t*)guest_to_host_checked(mtx_va, 16u, 1);
    if (!m) return 2;
    uint32_t tid = skyrecom_get_current_tid();

    /* Fast uncontended lock: single CAS 0 -> 1 (~3 ns, zero global lock) */
    uint32_t expected = 0u;
    if (__builtin_expect(__atomic_compare_exchange_n(&m[0], &expected, 1u, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED), 1)) {
        m[1] = tid;
        m[2] = 1u;
        return 0; /* _Thrd_success */
    }
    /* Recursive re-entry check */
    if (__atomic_load_n(&m[1], __ATOMIC_RELAXED) == tid && (m[3] & 0x100u)) {
        m[2]++;
        return 0;
    }
    if (trylock_only) return 4; /* _Thrd_busy */

    /* Short ARM64 yield spin before kernel futex wait */
    for (int spin = 0; spin < 64; ++spin) {
        if (__atomic_load_n(&m[0], __ATOMIC_RELAXED) == 0u) {
            expected = 0u;
            if (__atomic_compare_exchange_n(&m[0], &expected, 1u, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
                m[1] = tid;
                m[2] = 1u;
                return 0;
            }
        }
        pe_cpu_pause();
    }
    for (;;) {
        uint32_t cur = __atomic_exchange_n(&m[0], 2u, __ATOMIC_ACQUIRE);
        if (cur == 0u) {
            m[1] = tid;
            m[2] = 1u;
            return 0;
        }
        pe_futex_wait32(&m[0], 2u, NULL);
    }
}

static int msvcp_mtx_unlock_impl(uint32_t mtx_va) {
    if (!mtx_va) return 2;
    uint32_t* m = (uint32_t*)guest_to_host_checked(mtx_va, 16u, 1);
    if (!m) return 2;
    if (m[2] > 1u) {
        m[2]--;
        return 0;
    }
    m[2] = 0u;
    m[1] = 0u;
    uint32_t prev = __atomic_exchange_n(&m[0], 0u, __ATOMIC_RELEASE);
    if (__builtin_expect(prev == 2u, 0)) {
        pe_futex_wake32(&m[0], 1);
    }
    return 0;
}

static void msvcp_Mtx_init(void) {
    uint32_t* pp = pe_arg32(0) ? (uint32_t*)guest_to_host_checked(pe_arg32(0), 4u, 1) : NULL;
    uint32_t type = pe_arg32(1);
    if (!pp) { pe_cdecl_ret(2u); return; }
    uint32_t va = skyrecom_heap_alloc(SKYRECOM_PROCESS_HEAP_HANDLE, HEAP_ZERO_MEMORY, 48u);
    if (!va) { pe_cdecl_ret(3u); return; }
    uint32_t* m = (uint32_t*)guest_to_host_checked(va, 16u, 1);
    if (m) m[3] = type;
    *pp = va;
    pe_cdecl_ret(0u);
}
static void msvcp_Mtx_init_in_situ(void) {
    uint32_t* m = pe_arg32(0) ? (uint32_t*)guest_to_host_checked(pe_arg32(0), 16u, 1) : NULL;
    if (m) { m[0] = 0u; m[1] = 0u; m[2] = 0u; m[3] = pe_arg32(1); }
    pe_cdecl_ret(0u);
}
static void msvcp_Mtx_destroy(void) {
    uint32_t va = pe_arg32(0);
    if (va) skyrecom_heap_free(SKYRECOM_PROCESS_HEAP_HANDLE, 0u, va);
    pe_cdecl_ret(0u);
}
static void msvcp_Mtx_destroy_in_situ(void) { pe_cdecl_ret(0u); }
static void msvcp_Mtx_lock(void)    { pe_cdecl_ret((uint32_t)msvcp_mtx_lock_impl(pe_arg32(0), 0)); }
static void msvcp_Mtx_trylock(void) { pe_cdecl_ret((uint32_t)msvcp_mtx_lock_impl(pe_arg32(0), 1)); }
static void msvcp_Mtx_unlock(void)  { pe_cdecl_ret((uint32_t)msvcp_mtx_unlock_impl(pe_arg32(0))); }
static void msvcp_Mtx_current_owns(void) {
    uint32_t* m = pe_arg32(0) ? (uint32_t*)guest_to_host_checked(pe_arg32(0), 16u, 0) : NULL;
    int owns = (m && __atomic_load_n(&m[0], __ATOMIC_ACQUIRE) != 0u && m[1] == skyrecom_get_current_tid()) ? 1 : 0;
    pe_cdecl_ret((uint32_t)owns);
}
static void msvcp_Mtx_getconcrtcs(void) { pe_cdecl_ret(pe_arg32(0)); }

static void msvcp_Cnd_init(void) {
    uint32_t* pp = pe_arg32(0) ? (uint32_t*)guest_to_host_checked(pe_arg32(0), 4u, 1) : NULL;
    if (!pp) { pe_cdecl_ret(2u); return; }
    uint32_t va = skyrecom_heap_alloc(SKYRECOM_PROCESS_HEAP_HANDLE, HEAP_ZERO_MEMORY, 40u);
    *pp = va;
    pe_cdecl_ret(va ? 0u : 3u);
}
static void msvcp_Cnd_init_in_situ(void) {
    uint32_t* c = pe_arg32(0) ? (uint32_t*)guest_to_host_checked(pe_arg32(0), 4u, 1) : NULL;
    if (c) *c = 0u;
    pe_cdecl_ret(0u);
}
static void msvcp_Cnd_destroy(void) {
    uint32_t va = pe_arg32(0);
    if (va) skyrecom_heap_free(SKYRECOM_PROCESS_HEAP_HANDLE, 0u, va);
    pe_cdecl_ret(0u);
}
static void msvcp_Cnd_destroy_in_situ(void) { pe_cdecl_ret(0u); }
static void msvcp_Cnd_signal(void) {
    uint32_t* c = pe_arg32(0) ? (uint32_t*)guest_to_host_checked(pe_arg32(0), 4u, 1) : NULL;
    if (c) { __atomic_fetch_add(c, 1u, __ATOMIC_RELEASE); pe_futex_wake32(c, 1); }
    pe_cdecl_ret(0u);
}
static void msvcp_Cnd_broadcast(void) {
    uint32_t* c = pe_arg32(0) ? (uint32_t*)guest_to_host_checked(pe_arg32(0), 4u, 1) : NULL;
    if (c) { __atomic_fetch_add(c, 1u, __ATOMIC_RELEASE); pe_futex_wake32(c, 0x7FFFFFFF); }
    pe_cdecl_ret(0u);
}
static void msvcp_Cnd_wait(void) {
    uint32_t* c = pe_arg32(0) ? (uint32_t*)guest_to_host_checked(pe_arg32(0), 4u, 1) : NULL;
    uint32_t mtx_va = pe_arg32(1);
    if (!c || !mtx_va) { pe_cdecl_ret(2u); return; }
    uint32_t seq = __atomic_load_n(c, __ATOMIC_ACQUIRE);
    msvcp_mtx_unlock_impl(mtx_va);
    pe_futex_wait32(c, seq, NULL);
    msvcp_mtx_lock_impl(mtx_va, 0);
    pe_cdecl_ret(0u);
}
static void msvcp_Cnd_timedwait(void) {
    uint32_t* c = pe_arg32(0) ? (uint32_t*)guest_to_host_checked(pe_arg32(0), 4u, 1) : NULL;
    uint32_t mtx_va = pe_arg32(1);
    const uint8_t* xt = pe_arg32(2) ? (const uint8_t*)guest_to_host_checked(pe_arg32(2), 12u, 0) : NULL;
    if (!c || !mtx_va) { pe_cdecl_ret(2u); return; }
    struct timespec rel = { 0, 10000000L };
#if !defined(_WIN32)
    if (xt) {
        int64_t sec = 0; int32_t nsec = 0;
        memcpy(&sec, xt, 8u); memcpy(&nsec, xt + 8u, 4u);
        struct timespec now;
        clock_gettime(CLOCK_REALTIME, &now);
        int64_t ds = sec - (int64_t)now.tv_sec;
        int64_t dn = (int64_t)nsec - (int64_t)now.tv_nsec;
        if (dn < 0) { ds -= 1; dn += 1000000000LL; }
        if (ds < 0) { rel.tv_sec = 0; rel.tv_nsec = 0; }
        else { rel.tv_sec = (time_t)ds; rel.tv_nsec = (long)dn; }
    }
#else
    (void)xt;
#endif
    uint32_t seq = __atomic_load_n(c, __ATOMIC_ACQUIRE);
    msvcp_mtx_unlock_impl(mtx_va);
    if (rel.tv_sec > 0 || rel.tv_nsec > 0) pe_futex_wait32(c, seq, &rel);
    msvcp_mtx_lock_impl(mtx_va, 0);
    uint32_t seq2 = __atomic_load_n(c, __ATOMIC_ACQUIRE);
    pe_cdecl_ret((seq2 != seq) ? 0u : 1u /* _Thrd_timedout */);
}
static void msvcp_Cnd_at_thread_exit_noop(void) { pe_cdecl_ret(0u); }

static void msvcp_Thrd_id(void)    { pe_cdecl_ret(skyrecom_get_current_tid()); }
static void msvcp_Thrd_yield(void) { skyrecom_cpu_yield(); pe_cdecl_ret(0u); }
static void msvcp_Thrd_hardware_concurrency(void) {
    uint32_t n = 4u;
#if !defined(_WIN32)
    long sc = sysconf(_SC_NPROCESSORS_ONLN);
    if (sc >= 1 && sc <= 32) n = (uint32_t)sc;
#endif
    pe_cdecl_ret(n);
}
static void msvcp_Thrd_detach(void) {
    /* int _Thrd_detach(_Thrd_t thr) — thr = { HANDLE _Hnd [0], unsigned _Id [1] } */
    uint32_t h = pe_arg32(0);
    if (h && h != 0xFFFFFFFFu) skyrecom_sync_close_handle((HANDLE)(uintptr_t)h);
    pe_cdecl_ret(0u);
}
static void msvcp_Thrd_join(void) {
    /* int _Thrd_join(_Thrd_t thr [0..1], int* code [2]) */
    uint32_t h = pe_arg32(0);
    uint32_t* pcode = pe_arg32(2) ? (uint32_t*)guest_to_host_checked(pe_arg32(2), 4u, 1) : NULL;
    if (h && h != 0xFFFFFFFFu) {
        skyrecom_wait_for_single_object((HANDLE)(uintptr_t)h, 0xFFFFFFFFu);
        DWORD ec = 0u;
        skyrecom_get_exit_code_thread(h, &ec);
        if (pcode) *pcode = ec;
        skyrecom_sync_close_handle((HANDLE)(uintptr_t)h);
    } else if (pcode) {
        *pcode = 0u;
    }
    pe_cdecl_ret(0u);
}
static void msvcp_Thrd_sleep(void) {
    const uint8_t* xt = pe_arg32(0) ? (const uint8_t*)guest_to_host_checked(pe_arg32(0), 12u, 0) : NULL;
#if !defined(_WIN32)
    if (xt) {
        int64_t sec = 0; int32_t nsec = 0;
        memcpy(&sec, xt, 8u); memcpy(&nsec, xt + 8u, 4u);
        struct timespec now;
        clock_gettime(CLOCK_REALTIME, &now);
        int64_t ms = (sec - (int64_t)now.tv_sec) * 1000LL + ((int64_t)nsec - (int64_t)now.tv_nsec) / 1000000LL;
        if (ms > 0) skyrecom_sleep((DWORD)(ms > 60000LL ? 60000LL : ms));
    }
#else
    (void)xt;
#endif
    pe_cdecl_ret(0u);
}
static void msvcp_Query_perf_counter(void) {
    uint64_t ticks = 0u;
#if !defined(_WIN32)
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        ticks = (uint64_t)ts.tv_sec * 10000000ULL + (uint64_t)(ts.tv_nsec / 100);
    }
#endif
    pe_cdecl_ret64(ticks);
}
static void msvcp_Query_perf_frequency(void) { pe_cdecl_ret64(10000000ULL); }

static uint32_t s_lockit_futex[4] = { 0u, 0u, 0u, 0u };
static void msvcp_Lockit_ctor(void) {
    /* __thiscall std::_Lockit::_Lockit(int kind): ECX=this, stack[0]=kind */
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uint32_t this_va = SKYRECOM_REG_ECX(ctx);
    int32_t kind = (int32_t)pe_arg32(0);
    int32_t* slot = this_va ? (int32_t*)guest_to_host_checked(this_va, 4u, 1) : NULL;
    if (slot) *slot = kind;
    uint32_t* lk = &s_lockit_futex[(uint32_t)kind & 3u];
    for (;;) {
        uint32_t expected = 0u;
        if (__atomic_compare_exchange_n(lk, &expected, 1u, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) break;
        pe_cpu_pause();
        if (__atomic_exchange_n(lk, 2u, __ATOMIC_ACQUIRE) == 0u) break;
        pe_futex_wait32(lk, 2u, NULL);
    }
    SKYRECOM_REG_EAX(ctx) = this_va;
    SKYRECOM_REG_ESP(ctx) += 8u; /* __thiscall callee cleans 4-byte arg */
}
static void msvcp_Lockit_dtor(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uint32_t this_va = SKYRECOM_REG_ECX(ctx);
    const int32_t* slot = this_va ? (const int32_t*)guest_to_host_checked(this_va, 4u, 0) : NULL;
    uint32_t idx = slot ? ((uint32_t)(*slot) & 3u) : 0u;
    uint32_t* lk = &s_lockit_futex[idx];
    if (__atomic_exchange_n(lk, 0u, __ATOMIC_RELEASE) == 2u) pe_futex_wake32(lk, 1);
    SKYRECOM_REG_ESP(ctx) += 4u;
}

static void msvcp_Throw_error_msg(void) {
    const char* msg = pe_arg32(0) ? (const char*)guest_to_host_checked(pe_arg32(0), 1u, 0) : NULL;
    fprintf(stderr, "[SKYRECOM:MSVCP140] std exception thrown: %s\n", msg ? msg : "(none)");
    skyrecom_x86_vm_seh_raise(0xE06D7363u, 1u, 0u, 0u);
    pe_cdecl_ret(0u);
}
static void msvcp_Throw_error_code(void) {
    fprintf(stderr, "[SKYRECOM:MSVCP140] std C++/C error thrown (code=%d)\n", (int)pe_arg32(0));
    skyrecom_x86_vm_seh_raise(0xE06D7363u, 1u, 0u, 0u);
    pe_cdecl_ret(0u);
}
static void msvcp_Syserror_map(void) {
    /* const char* std::_Syserror_map(int err) */
    uint32_t b = ucrt_ensure_lc_block();
    pe_cdecl_ret(b ? (b + 0x680u) : 0u);
}
static void msvcp_Winerror_map(void) {
    /* int std::_Winerror_map(int err) */
    pe_cdecl_ret(pe_arg32(0));
}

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
    { "SHGetKnownFolderPath",          bridge_SHGetKnownFolderPath },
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
    /* SKSE Plugin Compatibility Wave 5 (Issue #7: MinGW/GCC KERNEL32 + msvcrt.dll) */
    { "AddVectoredExceptionHandler",   bridge_AddVectoredExceptionHandler },
    { "RemoveVectoredExceptionHandler",bridge_RemoveVectoredExceptionHandler },
    { "GetHandleInformation",          bridge_GetHandleInformation },
    { "IsDBCSLeadByteEx",              bridge_IsDBCSLeadByteEx },
    { "GetThreadErrorMode",            bridge_GetThreadErrorMode },
    { "SetThreadErrorMode",            bridge_SetThreadErrorMode },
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
    /* Wave 5 MinGW-w64 / GCC msvcrt.dll CRT expansion (Issue #7) */
    { "strncat",                       crt_strncat },
    { "strcspn",                       crt_strcspn },
    { "strspn",                        crt_strspn },
    { "strpbrk",                       crt_strpbrk },
    { "wcscpy",                        crt_wcscpy },
    { "wcsncpy",                       crt_wcsncpy },
    { "wcscat",                        crt_wcscat },
    { "wcsncat",                       crt_wcsncat },
    { "wcscmp",                        crt_wcscmp },
    { "wcsncmp",                       crt_wcsncmp },
    { "wcschr",                        crt_wcschr },
    { "wcsrchr",                       crt_wcsrchr },
    { "isalpha",                       crt_isalpha },
    { "isdigit",                       crt_isdigit },
    { "isalnum",                       crt_isalnum },
    { "isspace",                       crt_isspace },
    { "isupper",                       crt_isupper },
    { "islower",                       crt_islower },
    { "isxdigit",                      crt_isxdigit },
    { "ispunct",                       crt_ispunct },
    { "isprint",                       crt_isprint },
    { "iscntrl",                       crt_iscntrl },
    { "isgraph",                       crt_isgraph },
    { "tolower",                       crt_tolower },
    { "toupper",                       crt_toupper },
    { "abs",                           crt_abs },
    { "labs",                          crt_abs },
    { "rand",                          crt_rand },
    { "srand",                         crt_srand },
    { "atof",                          crt_atof },
    { "strtof",                        crt_strtof },
    { "strtoll",                       crt_strtoll },
    { "_strtoi64",                     crt_strtoll },
    { "strtoull",                      crt_strtoull },
    { "_strtoui64",                    crt_strtoull },
    { "sprintf",                       crt_sprintf },
    { "_snprintf",                     crt_snprintf },
    { "snprintf",                      crt_snprintf },
    { "vsprintf",                      crt_vsprintf },
    { "vsnprintf",                     crt_vsnprintf },
    { "_vsnprintf",                    crt_vsnprintf },
    { "__iob_func",                    crt_iob_func },
    { "fopen",                         crt_fopen },
    { "fclose",                        crt_fclose },
    { "fread",                         crt_fread },
    { "fwrite",                        crt_fwrite },
    { "fseek",                         crt_fseek },
    { "ftell",                         crt_ftell },
    { "feof",                          crt_feof },
    { "ferror",                        crt_ferror },
    { "clearerr",                      crt_clearerr },
    { "fflush",                        crt_fflush },
    { "setvbuf",                       crt_noop_zero },
    { "fgets",                         crt_fgets },
    { "fgetc",                         crt_fgetc },
    { "getc",                          crt_fgetc },
    { "ungetc",                        crt_ungetc },
    { "fputs",                         crt_fputs },
    { "fputc",                         crt_fputc },
    { "putc",                          crt_fputc },
    { "puts",                          crt_puts },
    { "putchar",                       crt_putchar },
    { "fprintf",                       crt_fprintf },
    { "vfprintf",                      crt_vfprintf },
    { "printf",                        crt_printf },
    { "vprintf",                       crt_vprintf },
    { "setlocale",                     crt_setlocale },
    { "localeconv",                    crt_localeconv },
    { "strerror",                      crt_strerror },
    { "___mb_cur_max_func",            crt_mb_cur_max },
    { "__p__fmode",                    crt_p_fmode },
    { "__p__commode",                  crt_p_commode },
    { "signal",                        crt_signal },
    { "raise",                         crt_noop_zero },
    { "abort",                         crt_abort },
    { "_amsg_exit",                    crt_abort },
    { "_exit",                         crt_noop_zero },
    { "exit",                          crt_noop_zero },
    { "_cexit",                        crt_noop_zero },
    { "_c_exit",                       crt_noop_zero },
    { "_fpreset",                      crt_noop_zero },
    { "__set_app_type",                crt_noop_zero },
    { "__setusermatherr",              crt_noop_zero },
    { "_beginthreadex",                crt_beginthreadex },
    { "_endthreadex",                  crt_endthreadex },
    { "_setjmp3",                      crt_setjmp3 },
    { "_setjmp",                       crt_setjmp3 },
    { "longjmp",                       crt_longjmp },
    { "_ultoa",                        crt_ultoa },
    { "_ltoa",                         crt_ltoa },
    { "_itoa",                         crt_ltoa },
    { "_strdup",                       crt_strdup },
    { "strdup",                        crt_strdup },
    { "_read",                         crt_posix_read },
    { "_write",                        crt_posix_write },
    { "_close",                        crt_posix_close },
    { "_set_invalid_parameter_handler",crt_noop_zero },
    { "time",                          crt_time32 },
    { "_time32",                       crt_time32 },
    { "_time64",                       crt_time64 },
    { "clock",                         crt_clock },
    { "ldexp",                         crt_ldexp },
    { "sinh",                          crt_sinh },
    { "cosh",                          crt_cosh },
    { "tanh",                          crt_tanh },
    { "hypot",                         crt_hypot },
    { "_hypot",                        crt_hypot },
    { "_finite",                       crt_finite },
    { "_isnan",                        crt_isnan },
    { "sinf",                          crt_sinf },
    { "cosf",                          crt_cosf },
    { "tanf",                          crt_tanf },
    { "sqrtf",                         crt_sqrtf },
    { "fabsf",                         crt_fabsf },
    { "floorf",                        crt_floorf },
    { "ceilf",                         crt_ceilf },
    { "fmodf",                         crt_fmodf },
    { "powf",                          crt_powf },
    { "atan2f",                        crt_atan2f },
    /* Wave 6 SKSE Plugin Expansion: Modern MSVC /MD (UCRT + VCRUNTIME140) & Win32 */
    { "GetLocaleInfoEx",               bridge_GetLocaleInfoEx },
    { "CompareStringEx",               bridge_CompareStringEx },
    { "GetFileInformationByHandleEx",  bridge_GetFileInformationByHandleEx },
    { "LoadCursorW",                   bridge_LoadCursorA },
    { "ShellExecuteW",                 bridge_ShellExecuteW },
    { "_CxxThrowException",            vcrt_CxxThrowException },
    { "__std_exception_copy",          vcrt_std_exception_copy },
    { "__std_exception_destroy",       vcrt_std_exception_destroy },
    { "__std_type_info_destroy_list",  vcrt_std_type_info_destroy_list },
    { "__CxxFrameHandler3",            vcrt_CxxFrameHandler3 },
    { "_except_handler4_common",       vcrt_except_handler4_common },
    { "__std_terminate",               vcrt_std_terminate },
    { "__current_exception",           vcrt_current_exception },
    { "__current_exception_context",   vcrt_current_exception_context },
    { "_libm_sse2_cos_precise",        ucrt_libm_sse2_cos_precise },
    { "_libm_sse2_sin_precise",        ucrt_libm_sse2_sin_precise },
    { "_libm_sse2_sqrt_precise",       ucrt_libm_sse2_sqrt_precise },
    { "_libm_sse2_acos_precise",       ucrt_libm_sse2_acos_precise },
    { "_libm_sse2_log_precise",        ucrt_libm_sse2_log_precise },
    { "_libm_sse2_pow_precise",        ucrt_libm_sse2_pow_precise },
    { "_CIfmod",                       ucrt_CIfmod },
    { "_CIatan2",                      ucrt_CIatan2 },
    { "__acrt_iob_func",               ucrt_acrt_iob_func },
    { "_wfopen",                       ucrt_wfopen },
    { "__stdio_common_vsprintf",       ucrt_stdio_common_vsprintf },
    { "__stdio_common_vsprintf_s",     ucrt_stdio_common_vsprintf },
    { "__stdio_common_vfprintf",       ucrt_stdio_common_vfprintf },
    { "__stdio_common_vsscanf",        ucrt_stdio_common_vsscanf },
    { "_initialize_onexit_table",      ucrt_initialize_onexit_table },
    { "_register_onexit_function",     ucrt_register_onexit_function },
    { "_execute_onexit_table",         ucrt_execute_onexit_table },
    { "_crt_atexit",                   ucrt_crt_atexit },
    { "_seh_filter_dll",               ucrt_seh_filter_dll },
    { "_configure_narrow_argv",        crt_noop_zero },
    { "_initialize_narrow_environment",crt_noop_zero },
    { "terminate",                     vcrt_std_terminate },
    { "strcpy_s",                      ucrt_strcpy_s },
    { "qsort",                         ucrt_qsort },
    { "_callnewh",                     ucrt_callnewh },
    /* Wave 7 SKSE / MSVC /MD + Toolhelp32 + msvcp140.dll full runtime bridges (Issue #9) */
    { "FormatMessageW",                bridge_FormatMessageW },
    { "GetThreadId",                   bridge_GetThreadId },
    { "CreateToolhelp32Snapshot",      bridge_CreateToolhelp32Snapshot },
    { "Thread32First",                 bridge_Thread32First },
    { "Thread32Next",                  bridge_Thread32Next },
    { "Module32FirstW",                bridge_Module32FirstW },
    { "Module32NextW",                 bridge_Module32NextW },
    { "Module32First",                 bridge_Module32First },
    { "Module32Next",                  bridge_Module32Next },
    { "GetSystemTimePreciseAsFileTime",bridge_GetSystemTimePreciseAsFileTime },
    { "GetDiskFreeSpaceExW",           bridge_GetDiskFreeSpaceExW },
    { "SetFileAttributesW",            bridge_SetFileAttributesW },
    { "CreateFile2",                   bridge_CreateFile2 },
    { "CopyFile2",                     bridge_CopyFile2 },
    { "CreateHardLinkW",               bridge_CreateHardLinkW },
    { "CreateSymbolicLinkW",           bridge_CreateSymbolicLinkW },
    { "SetFileInformationByHandle",    bridge_SetFileInformationByHandle },
    { "CreateThreadpoolWork",          bridge_CreateThreadpoolWork },
    { "SubmitThreadpoolWork",          bridge_SubmitThreadpoolWork },
    { "CloseThreadpoolWork",           bridge_CloseThreadpoolWork },
    { "__std_type_info_name",          vcrt_std_type_info_name },
    { "__uncaught_exceptions",         vcrt_uncaught_exceptions },
    { "__uncaught_exception",          vcrt_uncaught_exceptions },
    { "__AdjustPointer",               vcrt_AdjustPointer },
    { "_libm_sse2_exp_precise",        ucrt_libm_sse2_exp_precise },
    { "_dclass",                       ucrt_dclass },
    { "_ldclass",                      ucrt_dclass },
    { "_fdclass",                      ucrt_fdclass },
    { "_dsign",                        ucrt_dsign },
    { "_ldsign",                       ucrt_dsign },
    { "_fdsign",                       ucrt_fdsign },
    { "roundf",                        ucrt_roundf },
    { "copysign",                      ucrt_copysign },
    { "copysignf",                     ucrt_copysignf },
    { "frexp",                         ucrt_frexp },
    { "lgamma",                        ucrt_lgamma },
    { "lgammal",                       ucrt_lgamma },
    { "lgammaf",                       ucrt_lgammaf },
    { "fopen_s",                       ucrt_fopen_s },
    { "_fsopen",                       ucrt_fsopen },
    { "_wfsopen",                      ucrt_wfsopen },
    { "__stdio_common_vsnprintf_s",    ucrt_stdio_common_vsnprintf_s },
    { "_fseeki64",                     ucrt_fseeki64 },
    { "fgetpos",                       ucrt_fgetpos },
    { "fsetpos",                       ucrt_fsetpos },
    { "_get_stream_buffer_pointers",   ucrt_get_stream_buffer_pointers },
    { "_fwrite_nolock",                crt_fwrite },
    { "fgetwc",                        ucrt_fgetwc },
    { "fputwc",                        ucrt_fputwc },
    { "ungetwc",                       ucrt_ungetwc },
    { "_lock_file",                    ucrt_lock_file },
    { "_unlock_file",                  ucrt_unlock_file },
    { "_stat64i32",                    ucrt_stat64i32 },
    { "_mkdir",                        ucrt_mkdir },
    { "_wremove",                      ucrt_wremove },
    { "_wrmdir",                       ucrt_wrmdir },
    { "_wchdir",                       ucrt_wchdir },
    { "_wrename",                      ucrt_wrename },
    { "_wgetcwd",                      ucrt_wgetcwd },
    { "wcstod",                        ucrt_wcstod },
    { "wcstof",                        ucrt_wcstof },
    { "_mbsicmp",                      ucrt_mbsicmp },
    { "wcsnlen",                       ucrt_wcsnlen },
    { "__strncnt",                     ucrt_strncnt },
    { "_wcsdup",                       ucrt_wcsdup },
    { "wcscpy_s",                      ucrt_wcscpy_s },
    { "_set_new_handler",              ucrt_set_new_handler },
    { "_invoke_watson",                ucrt_invoke_watson },
    { "rand_s",                        ucrt_rand_s },
    { "btowc",                         ucrt_btowc },
    { "iswalnum",                      ucrt_iswalnum },
    { "iswxdigit",                     ucrt_iswxdigit },
    { "iswspace",                      ucrt_iswspace },
    { "iswdigit",                      ucrt_iswdigit },
    { "_aligned_malloc",               ucrt_aligned_malloc },
    { "_aligned_free",                 ucrt_aligned_free },
    { "___lc_codepage_func",           ucrt_lc_codepage_func },
    { "___lc_collate_cp_func",         ucrt_lc_collate_cp_func },
    { "___lc_locale_name_func",        ucrt_lc_locale_name_func },
    { "__pctype_func",                 ucrt_pctype_func },
    { "_wsetlocale",                   ucrt_wsetlocale },
    { "_lock_locales",                 crt_noop_zero },
    { "_unlock_locales",               crt_noop_zero },
    { "_mktime64",                     ucrt_mktime64 },
    { "_mkgmtime64",                   ucrt_mkgmtime64 },
    { "_gmtime64_s",                   ucrt_gmtime64_s },
    { "_localtime64_s",                ucrt_localtime64_s },
    { "strftime",                      ucrt_strftime },
    { "_Strftime",                     ucrt_strftime },
    { "_Wcsftime",                     ucrt_Wcsftime },
    { "_Getdays",                      ucrt_Getdays },
    { "_W_Getdays",                    ucrt_W_Getdays },
    { "_Getmonths",                    ucrt_Getmonths },
    { "_W_Getmonths",                  ucrt_W_Getmonths },
    { "_Gettnames",                    ucrt_Gettnames },
    { "_W_Gettnames",                  ucrt_Gettnames },
    /* MSVCP140.dll lock-free native fallback bridges (overridden automatically if user supplies msvcp140.dll) */
    { "_Mtx_init",                     msvcp_Mtx_init },
    { "_Mtx_init_in_situ",             msvcp_Mtx_init_in_situ },
    { "_Mtx_destroy",                  msvcp_Mtx_destroy },
    { "_Mtx_destroy_in_situ",          msvcp_Mtx_destroy_in_situ },
    { "_Mtx_lock",                     msvcp_Mtx_lock },
    { "_Mtx_trylock",                  msvcp_Mtx_trylock },
    { "_Mtx_timedlock",                msvcp_Mtx_lock },
    { "_Mtx_unlock",                   msvcp_Mtx_unlock },
    { "_Mtx_current_owns",             msvcp_Mtx_current_owns },
    { "_Mtx_getconcrtcs",              msvcp_Mtx_getconcrtcs },
    { "_Cnd_init",                     msvcp_Cnd_init },
    { "_Cnd_init_in_situ",             msvcp_Cnd_init_in_situ },
    { "_Cnd_destroy",                  msvcp_Cnd_destroy },
    { "_Cnd_destroy_in_situ",          msvcp_Cnd_destroy_in_situ },
    { "_Cnd_wait",                     msvcp_Cnd_wait },
    { "_Cnd_timedwait",                msvcp_Cnd_timedwait },
    { "_Cnd_signal",                   msvcp_Cnd_signal },
    { "_Cnd_broadcast",                msvcp_Cnd_broadcast },
    { "_Cnd_register_at_thread_exit",  msvcp_Cnd_at_thread_exit_noop },
    { "_Cnd_unregister_at_thread_exit",msvcp_Cnd_at_thread_exit_noop },
    { "_Cnd_do_broadcast_at_thread_exit", msvcp_Cnd_at_thread_exit_noop },
    { "_Thrd_id",                      msvcp_Thrd_id },
    { "_Thrd_yield",                   msvcp_Thrd_yield },
    { "_Thrd_hardware_concurrency",    msvcp_Thrd_hardware_concurrency },
    { "_Thrd_detach",                  msvcp_Thrd_detach },
    { "_Thrd_join",                    msvcp_Thrd_join },
    { "_Thrd_sleep",                   msvcp_Thrd_sleep },
    { "_Query_perf_counter",           msvcp_Query_perf_counter },
    { "_Query_perf_frequency",         msvcp_Query_perf_frequency },
    { "??0_Lockit@std@@QAE@H@Z",       msvcp_Lockit_ctor },
    { "??1_Lockit@std@@QAE@XZ",        msvcp_Lockit_dtor },
    { "?_Throw_Cpp_error@std@@YAXH@Z", msvcp_Throw_error_code },
    { "?_Throw_C_error@std@@YAXH@Z",   msvcp_Throw_error_code },
    { "?_Xlength_error@std@@YAXPBD@Z", msvcp_Throw_error_msg },
    { "?_Xout_of_range@std@@YAXPBD@Z", msvcp_Throw_error_msg },
    { "?_Xoverflow_error@std@@YAXPBD@Z", msvcp_Throw_error_msg },
    { "?_Xinvalid_argument@std@@YAXPBD@Z", msvcp_Throw_error_msg },
    { "?_Xruntime_error@std@@YAXPBD@Z", msvcp_Throw_error_msg },
    { "?_Xbad_function_call@std@@YAXXZ", msvcp_Throw_error_code },
    { "?_Xbad_alloc@std@@YAXXZ",       msvcp_Throw_error_code },
    { "?_Syserror_map@std@@YAPBDH@Z",  msvcp_Syserror_map },
    { "?_Winerror_map@std@@YAHH@Z",    msvcp_Winerror_map },
};

/* O(1) open-addressed FNV-1a lookup index for s_pe_ext_bridges (built once lazily, 0 runtime lock) */
#define PE_EXT_HASH_CAP 2048u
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

/* Startup-only SKSEPlugin_Query / SKSEPlugin_Load fault isolation pool (0 gameplay overhead) */
#define SKYRECOM_MAX_SKSE_GUARD_SLOTS 128u
typedef struct {
    uint32_t thunk_va;
    uint32_t target_va;
    uint32_t hmod;
    int      is_load;
    char     mod_name[64];
} skse_plugin_guard_slot_t;

static skse_plugin_guard_slot_t s_skse_guards[SKYRECOM_MAX_SKSE_GUARD_SLOTS];
static uint32_t                 s_skse_guard_count = 0u;

static void bridge_skse_plugin_guard(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uint32_t my_va = ctx->cur_func;
    skse_plugin_guard_slot_t slot_copy;
    int found = 0;
    br_lock();
    for (uint32_t i = 0u; i < s_skse_guard_count; ++i) {
        if (s_skse_guards[i].thunk_va == my_va) {
            slot_copy = s_skse_guards[i];
            found = 1;
            break;
        }
    }
    br_unlock();
    if (!found || slot_copy.target_va == 0u) {
        pe_cdecl_ret(0u);
        return;
    }
    uint32_t argc = slot_copy.is_load ? 1u : 2u;
    uint32_t args[2] = { pe_arg32(0), slot_copy.is_load ? 0u : pe_arg32(1) };
    uint32_t ret_eax = 0u;
    int rc = skyrecom_x86_vm_call_cdecl(slot_copy.target_va, argc, args, &ret_eax);
    if (rc != 0) {
        fprintf(stderr,
                "[SKYRECOM:SKSE:ISOLATE] Plugin '%s' aborted in %s (rc=%d) — skipping failing plugin so SKSE and other mods continue safely\n",
                slot_copy.mod_name[0] ? slot_copy.mod_name : "?",
                slot_copy.is_load ? "SKSEPlugin_Load" : "SKSEPlugin_Query",
                rc);
        fflush(stderr);
        pe_cdecl_ret(0u); /* Honest false return: SKSE rejects ONLY this plugin */
        return;
    }
    pe_cdecl_ret(ret_eax);
}

uint32_t skyrecom_win32_wrap_skse_plugin_entry(uint32_t hmod, const char* proc_name, uint32_t target_va) {
    if (!target_va || !proc_name) return target_va;
    int is_load = (strcmp(proc_name, "SKSEPlugin_Load") == 0) ? 1 : 0;
    const skyrecom_guest_dll_t* d = skyrecom_pe_dll_get_info(hmod);
    const char* mname = (d && d->basename[0]) ? d->basename : "unknown.dll";

    br_lock();
    for (uint32_t i = 0u; i < s_skse_guard_count; ++i) {
        if (s_skse_guards[i].target_va == target_va && s_skse_guards[i].is_load == is_load) {
            uint32_t va = s_skse_guards[i].thunk_va;
            br_unlock();
            return va;
        }
    }
    if (s_skse_guard_count >= SKYRECOM_MAX_SKSE_GUARD_SLOTS || s_canon_count >= SKYRECOM_WIN32_THUNK_SLOTS) {
        br_unlock();
        return target_va;
    }
    uint32_t cslot = s_canon_count++;
    uint32_t va    = SKYRECOM_WIN32_THUNK_BASE + cslot * 4u;
    /* Leave s_canon_thunks[cslot].fn = NULL so normal bridge deduplication never aliases a guard slot */
    s_canon_thunks[cslot].fn       = NULL;
    s_canon_thunks[cslot].thunk_va = va;

    skse_plugin_guard_slot_t* g = &s_skse_guards[s_skse_guard_count++];
    g->thunk_va  = va;
    g->target_va = target_va;
    g->hmod      = hmod;
    g->is_load   = is_load;
    snprintf(g->mod_name, sizeof(g->mod_name), "%s", mname);
    br_unlock();

    skyrecom_dispatcher_register_import(va, bridge_skse_plugin_guard);
    return va;
}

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
    s_guest_iob_va = 0u;
    s_guest_mb_cur_max_va = 0u;
    s_guest_pctype_ptr_va = 0u;
    s_guest_locale_va = 0u;
    s_guest_fmode_va = 0u;
    s_guest_commode_va = 0u;
    s_guest_c_str_va = 0u;
    s_guest_dot_va = 0u;
    s_guest_empty_va = 0u;
    s_guest_vcrt_exc_va = 0u;
    memset(s_veh_handlers, 0, sizeof(s_veh_handlers));
    memset(s_crt_files, 0, sizeof(s_crt_files));
    s_guest_cmdline_w_va = 0u;
    s_clip_guest_va = 0u;
    s_guest_lc_block_va = 0u;
    s_guest_new_handler_va = 0u;
    memset(s_th32_snaps, 0, sizeof(s_th32_snaps));
    memset(s_tp_works, 0, sizeof(s_tp_works));
    memset(s_skse_guards, 0, sizeof(s_skse_guards));
    s_skse_guard_count = 0u;
    br_unlock();
    return 0;
}

void skyrecom_win32_pe_bridges_cleanup(void) {
    skyrecom_win32_pe_bridges_init();
}

uint32_t skyrecom_win32_resolve_import_va(const char* dll_name, const char* proc_name,
                                          uint16_t ordinal, int alloc_unbridged) {
    /* 0. Check imported CRT data symbols FIRST (must point to readable guest RAM, NOT function thunks!) */
    if (proc_name && *proc_name) {
        uint32_t data_va = crt_resolve_data_import_va(proc_name);
        if (data_va != 0u) return data_va;
    }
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
