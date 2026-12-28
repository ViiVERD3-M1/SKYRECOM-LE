#include "skyrecom/pe_dll_loader.h"
#include "skyrecom/win32_pe_bridges.h"
#include "skyrecom/memory.h"
#include "skyrecom/tls.h"
#include "skyrecom/vfs.h"
#include "skyrecom/dispatcher.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dirent.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

/* ============================================================================
 * Minimal Portable PE32 Constants (zero host-header layout assumptions)
 * ============================================================================ */
#define PE_MACHINE_I386          0x014Cu
#define PE_MACHINE_AMD64         0x8664u
#define PE_OPT_MAGIC_PE32        0x010Bu
#define PE_OPT_MAGIC_PE32PLUS    0x020Bu

#define PE_DIR_EXPORT            0u
#define PE_DIR_IMPORT            1u
#define PE_DIR_BASERELOC         5u
#define PE_DIR_TLS               9u

#define PE_REL_BASED_ABSOLUTE    0u
#define PE_REL_BASED_HIGH        1u
#define PE_REL_BASED_LOW         2u
#define PE_REL_BASED_HIGHLOW     3u

#define PE_SCN_MEM_EXECUTE       0x20000000u
#define PE_SCN_MEM_READ          0x40000000u
#define PE_SCN_MEM_WRITE         0x80000000u

#define DLL_PROCESS_DETACH_VAL   0u
#define DLL_PROCESS_ATTACH_VAL   1u

/* ============================================================================
 * Synchronization
 * ============================================================================ */
#if defined(_WIN32)
static INIT_ONCE s_pe_lock_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION s_pe_cs;
static BOOL CALLBACK init_pe_cs(PINIT_ONCE o, PVOID p, PVOID* c) {
    (void)o; (void)p; (void)c;
    InitializeCriticalSection(&s_pe_cs);
    return TRUE;
}
static inline void pe_lock(void) {
    InitOnceExecuteOnce(&s_pe_lock_once, init_pe_cs, NULL, NULL);
    EnterCriticalSection(&s_pe_cs);
}
static inline void pe_unlock(void) { LeaveCriticalSection(&s_pe_cs); }
#else
static pthread_mutex_t s_pe_mutex = PTHREAD_MUTEX_INITIALIZER;
static inline void pe_lock(void)   { pthread_mutex_lock(&s_pe_mutex); }
static inline void pe_unlock(void) { pthread_mutex_unlock(&s_pe_mutex); }
#endif

/* ============================================================================
 * Module Registry & Lock-Free Exec-Range Mirror
 * ============================================================================ */
static skyrecom_guest_dll_t s_dlls[SKYRECOM_MAX_GUEST_DLLS];
static uint32_t             s_dll_hiwater = 0u;

/* Lock-free flat arrays of executable & image VA ranges for O(1) JIT and VirtualQuery checks */
#define MAX_FLAT_EXEC_RANGES (SKYRECOM_MAX_GUEST_DLLS * SKYRECOM_MAX_DLL_EXEC_SECS)
static skyrecom_va_range_t s_exec_ranges[MAX_FLAT_EXEC_RANGES];
static uint32_t            s_exec_range_count = 0u;
static skyrecom_va_range_t s_img_ranges[SKYRECOM_MAX_GUEST_DLLS];
static uint32_t            s_img_range_count = 0u;

static skyrecom_pe_exec_stdcall_t s_exec_cb = NULL;

/* Compatibility blocklist: Windows-only driver/window/allocator hacks incompatible with Android/MALVYR9 */
typedef struct {
    const char* name;
    const char* reason;
} blocked_dll_entry_t;

static const blocked_dll_entry_t s_blocked_dlls[] = {
    { "d3d9.dll",            "Windows D3D9 wrapper (ENB/ReShade/SweetFX) incompatible with native MALVYR 9" },
    { "dxgi.dll",            "Windows DXGI wrapper incompatible with native MALVYR 9" },
    { "enbseries.dll",       "ENBSeries shader injector is Windows-D3D9-only" },
    { "enblocal.dll",        "ENBSeries helper is Windows-D3D9-only" },
    { "d3d9_smaa.dll",       "External D3D9 SMAA injector (use native MALVYR 9 SMAA instead)" },
    { "onetweak.dll",        "Windows borderless window/cursor hack not applicable on Android" },
    { "safetyload.dll",      "Obsolete Win32 deadlock workaround unnecessary on SKYRECOM native runtime" },
    { "ssme.dll",            "Legacy Win32 memory patch unnecessary on SKYRECOM native allocator" },
    { "hialgoboost.dll",     "Windows D3D9 proxy incompatible with native MALVYR 9" },
    { "skyrimreloaded.dll",  "SKGE/Skyrim Reloaded D3D9 hook incompatible with native MALVYR 9" },
    { "reshade32.dll",       "ReShade D3D9 injector incompatible with native MALVYR 9" },
    { "sweetfx_d3d9.dll",    "SweetFX D3D9 injector incompatible with native MALVYR 9" },
};

static int ci_strcmp(const char* a, const char* b) {
    if (!a || !b) return (a == b) ? 0 : (a ? 1 : -1);
    while (*a && *b) {
        int ca = tolower((unsigned char)*a++);
        int cb = tolower((unsigned char)*b++);
        if (ca != cb) return ca - cb;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static const char* path_basename(const char* p) {
    if (!p) return "";
    const char* last = p;
    for (const char* q = p; *q; ++q) {
        if (*q == '\\' || *q == '/') last = q + 1;
    }
    return last;
}

static inline uint16_t rd16(const uint8_t* p) {
    uint16_t v; memcpy(&v, p, 2); return v;
}
static inline uint32_t rd32(const uint8_t* p) {
    uint32_t v; memcpy(&v, p, 4); return v;
}
static inline void wr16(uint8_t* p, uint16_t v) { memcpy(p, &v, 2); }
static inline void wr32(uint8_t* p, uint32_t v) { memcpy(p, &v, 4); }

const char* skyrecom_pe_dll_check_blocklist(const char* dll_name) {
    if (!dll_name || !*dll_name) return NULL;
    const char* base = path_basename(dll_name);
    for (size_t i = 0; i < sizeof(s_blocked_dlls) / sizeof(s_blocked_dlls[0]); ++i) {
        if (ci_strcmp(base, s_blocked_dlls[i].name) == 0) {
            return s_blocked_dlls[i].reason;
        }
    }
    return NULL;
}

int skyrecom_pe_dll_system_init(void) {
    pe_lock();
    memset(s_dlls, 0, sizeof(s_dlls));
    s_dll_hiwater = 0u;
    memset(s_exec_ranges, 0, sizeof(s_exec_ranges));
    __atomic_store_n(&s_exec_range_count, 0u, __ATOMIC_RELEASE);
    memset(s_img_ranges, 0, sizeof(s_img_ranges));
    __atomic_store_n(&s_img_range_count, 0u, __ATOMIC_RELEASE);
    pe_unlock();
    return 0;
}

void skyrecom_pe_dll_system_cleanup(void) {
    pe_lock();
    for (uint32_t i = 0u; i < s_dll_hiwater; ++i) {
        if (s_dlls[i].active && s_dlls[i].base_va != 0u) {
            skyrecom_virtual_free(s_dlls[i].base_va, 0u, MEM_RELEASE);
        }
    }
    memset(s_dlls, 0, sizeof(s_dlls));
    s_dll_hiwater = 0u;
    __atomic_store_n(&s_exec_range_count, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&s_img_range_count, 0u, __ATOMIC_RELEASE);
    s_exec_cb = NULL;
    pe_unlock();
}

void skyrecom_pe_dll_set_exec_callback(skyrecom_pe_exec_stdcall_t cb) {
    __atomic_store_n(&s_exec_cb, cb, __ATOMIC_RELEASE);
}

skyrecom_pe_exec_stdcall_t skyrecom_pe_dll_get_exec_callback(void) {
    return __atomic_load_n(&s_exec_cb, __ATOMIC_ACQUIRE);
}

static void rebuild_exec_ranges_locked(void) {
    uint32_t cnt = 0u;
    uint32_t icnt = 0u;
    for (uint32_t i = 0u; i < s_dll_hiwater; ++i) {
        if (!s_dlls[i].active) continue;
        if (icnt < SKYRECOM_MAX_GUEST_DLLS && s_dlls[i].base_va != 0u && s_dlls[i].image_size != 0u) {
            s_img_ranges[icnt].start_va = s_dlls[i].base_va;
            s_img_ranges[icnt].end_va   = s_dlls[i].base_va + s_dlls[i].image_size;
            icnt++;
        }
        for (uint32_t r = 0u; r < s_dlls[i].exec_range_count && cnt < MAX_FLAT_EXEC_RANGES; ++r) {
            s_exec_ranges[cnt++] = s_dlls[i].exec_ranges[r];
        }
    }
    __atomic_store_n(&s_exec_range_count, cnt, __ATOMIC_RELEASE);
    __atomic_store_n(&s_img_range_count, icnt, __ATOMIC_RELEASE);
}

int skyrecom_pe_dll_is_exec_va(uint32_t va) {
    uint32_t cnt = __atomic_load_n(&s_exec_range_count, __ATOMIC_ACQUIRE);
    for (uint32_t i = 0u; i < cnt; ++i) {
        if (va >= s_exec_ranges[i].start_va && va < s_exec_ranges[i].end_va) {
            return 1;
        }
    }
    return 0;
}

int skyrecom_pe_dll_exec_span_fast(uint32_t va, uint32_t* out_next_boundary) {
    uint32_t cnt = __atomic_load_n(&s_exec_range_count, __ATOMIC_ACQUIRE);
    uint32_t next_start = 0xFFFFFFFFu;
    for (uint32_t i = 0u; i < cnt; ++i) {
        uint32_t s = s_exec_ranges[i].start_va;
        uint32_t e = s_exec_ranges[i].end_va;
        if (va >= s && va < e) {
            if (out_next_boundary) *out_next_boundary = e;
            return 1;
        }
        if (s > va && s < next_start) {
            next_start = s;
        }
    }
    if (out_next_boundary) *out_next_boundary = next_start;
    return 0;
}

uint32_t skyrecom_pe_dll_find_image_base_fast(uint32_t va) {
    uint32_t cnt = __atomic_load_n(&s_img_range_count, __ATOMIC_ACQUIRE);
    for (uint32_t i = 0u; i < cnt; ++i) {
        if (va >= s_img_ranges[i].start_va && va < s_img_ranges[i].end_va) {
            return s_img_ranges[i].start_va;
        }
    }
    return 0u;
}

static skyrecom_guest_dll_t* find_dll_by_base_locked(uint32_t base_va) {
    for (uint32_t i = 0u; i < s_dll_hiwater; ++i) {
        if (s_dlls[i].active && s_dlls[i].base_va == base_va) return &s_dlls[i];
    }
    return NULL;
}

static skyrecom_guest_dll_t* find_dll_by_name_locked(const char* name_or_path) {
    if (!name_or_path || !*name_or_path) return NULL;
    const char* base = path_basename(name_or_path);
    char with_dll[140];
    snprintf(with_dll, sizeof(with_dll), "%s.dll", base);
    for (uint32_t i = 0u; i < s_dll_hiwater; ++i) {
        if (!s_dlls[i].active) continue;
        if (ci_strcmp(s_dlls[i].basename, base) == 0 ||
            ci_strcmp(s_dlls[i].basename, with_dll) == 0 ||
            ci_strcmp(s_dlls[i].win_path, name_or_path) == 0) {
            return &s_dlls[i];
        }
    }
    return NULL;
}

uint32_t skyrecom_pe_dll_find_handle(const char* name_or_path) {
    pe_lock();
    skyrecom_guest_dll_t* d = find_dll_by_name_locked(name_or_path);
    uint32_t res = d ? d->base_va : 0u;
    pe_unlock();
    return res;
}

const skyrecom_guest_dll_t* skyrecom_pe_dll_get_info(uint32_t base_va) {
    pe_lock();
    const skyrecom_guest_dll_t* d = find_dll_by_base_locked(base_va);
    pe_unlock();
    return d;
}

const skyrecom_guest_dll_t* skyrecom_pe_dll_find_by_va(uint32_t va) {
    pe_lock();
    const skyrecom_guest_dll_t* found = NULL;
    for (uint32_t i = 0u; i < s_dll_hiwater; ++i) {
        if (s_dlls[i].active && va >= s_dlls[i].base_va &&
            va < s_dlls[i].base_va + s_dlls[i].image_size) {
            found = &s_dlls[i];
            break;
        }
    }
    pe_unlock();
    return found;
}

int skyrecom_pe_dll_is_loaded_handle(uint32_t hmod) {
    if (hmod == 0u) return 0;
    pe_lock();
    int ok = (find_dll_by_base_locked(hmod) != NULL);
    pe_unlock();
    return ok;
}

uint32_t skyrecom_pe_dll_get_count(void) {
    pe_lock();
    uint32_t c = 0u;
    for (uint32_t i = 0u; i < s_dll_hiwater; ++i) {
        if (s_dlls[i].active) c++;
    }
    pe_unlock();
    return c;
}

uint32_t skyrecom_pe_dll_enum_handles(uint32_t* out_handles, uint32_t max_count) {
    pe_lock();
    uint32_t total = 0u;
    /* Main executable module (TESV.exe) is always module #0 in Win32 EnumProcessModules */
    if (out_handles && total < max_count) {
        out_handles[total] = 0x00400000u;
    }
    total++;
    for (uint32_t i = 0u; i < s_dll_hiwater; ++i) {
        if (s_dlls[i].active) {
            if (out_handles && total < max_count) {
                out_handles[total] = s_dlls[i].base_va;
            }
            total++;
        }
    }
    pe_unlock();
    return total;
}

/* ============================================================================
 * Host Filesystem Path Resolution (Case-Insensitive on Android/POSIX)
 * ============================================================================ */
static int file_exists_native(const char* path) {
    if (!path || !*path) return 0;
#if defined(_WIN32)
    DWORD attr = GetFileAttributesA(path);
    return (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) ? 1 : 0;
#else
    struct stat st;
    return (stat(path, &st) == 0 && S_ISREG(st.st_mode)) ? 1 : 0;
#endif
}

static int find_in_dir_ci(const char* dir, const char* filename, char* out_path, size_t max_len) {
    if (!dir || !*dir || !filename || !*filename) return 0;
    char direct[512];
#if defined(_WIN32)
    snprintf(direct, sizeof(direct), "%s\\%s", dir, filename);
    if (file_exists_native(direct)) {
        snprintf(out_path, max_len, "%s", direct);
        return 1;
    }
    return 0;
#else
    snprintf(direct, sizeof(direct), "%s/%s", dir, filename);
    if (file_exists_native(direct)) {
        snprintf(out_path, max_len, "%s", direct);
        return 1;
    }
    DIR* d = opendir(dir);
    if (!d) return 0;
    struct dirent* ent;
    int found = 0;
    while ((ent = readdir(d)) != NULL) {
        if (ci_strcmp(ent->d_name, filename) == 0) {
            snprintf(out_path, max_len, "%s/%s", dir, ent->d_name);
            if (file_exists_native(out_path)) {
                found = 1;
                break;
            }
        }
    }
    closedir(d);
    return found;
#endif
}

static int resolve_dll_host_path(const char* path_or_name, const char* parent_host_dir,
                                 char* out_host, size_t max_len) {
    if (!path_or_name || !*path_or_name) return 0;

    /* 1. Direct native path */
    if (file_exists_native(path_or_name)) {
        snprintf(out_host, max_len, "%s", path_or_name);
        return 1;
    }

    /* 2. VFS path resolution (handles Windows paths like Data\SKSE\Plugins\foo.dll) */
    char vfs_buf[512];
    if (skyrecom_vfs_resolve_path(path_or_name, vfs_buf, sizeof(vfs_buf)) == 0 &&
        file_exists_native(vfs_buf)) {
        snprintf(out_host, max_len, "%s", vfs_buf);
        return 1;
    }

    const char* base = path_basename(path_or_name);
    char with_ext[160];
    int has_dot = (strchr(base, '.') != NULL);
    snprintf(with_ext, sizeof(with_ext), "%s%s", base, has_dot ? "" : ".dll");

    /* 3. Parent DLL directory (for transitive sibling dependencies) */
    if (parent_host_dir && *parent_host_dir) {
        if (find_in_dir_ci(parent_host_dir, with_ext, out_host, max_len)) return 1;
    }

    /* 4. Game root & Data/SKSE/Plugins */
    const char* groot = skyrecom_vfs_get_game_root();
    if (groot && *groot) {
        if (find_in_dir_ci(groot, with_ext, out_host, max_len)) return 1;
        char plug_dir[512];
#if defined(_WIN32)
        snprintf(plug_dir, sizeof(plug_dir), "%s\\Data\\SKSE\\Plugins", groot);
#else
        snprintf(plug_dir, sizeof(plug_dir), "%s/Data/SKSE/Plugins", groot);
#endif
        if (find_in_dir_ci(plug_dir, with_ext, out_host, max_len)) return 1;
    }

    /* 5. Bundled open-source Win32 runtime DLLs (e.g. Apache-2.0/LLVM Microsoft STL msvcp140*.dll),
     *    loaded strictly on demand only if a plugin imports them and user didn't override in game dir. */
    const char* bundled_dir = getenv("SKYRECOM_BUNDLED_WIN32_DIR");
    if (bundled_dir && *bundled_dir) {
        if (find_in_dir_ci(bundled_dir, with_ext, out_host, max_len)) return 1;
    }
    return 0;
}

static void extract_parent_dir(const char* host_path, char* out_dir, size_t max_len) {
    if (!host_path || !*host_path) { out_dir[0] = '\0'; return; }
    const char* last = NULL;
    for (const char* p = host_path; *p; ++p) {
        if (*p == '/' || *p == '\\') last = p;
    }
    if (!last || last == host_path) {
        out_dir[0] = '\0';
        return;
    }
    size_t n = (size_t)(last - host_path);
    if (n >= max_len) n = max_len - 1u;
    memcpy(out_dir, host_path, n);
    out_dir[n] = '\0';
}

/* ============================================================================
 * Export Directory Resolution + Forwarder Chain Resolution
 * ============================================================================ */
static uint32_t get_proc_address_internal(uint32_t base_va, const char* proc_name,
                                          uint16_t ordinal, int depth) {
    if (base_va == 0u || depth > 8) return 0u;
    if (g_mem_base == 0) return 0u;

    const uint8_t* base = (const uint8_t*)guest_to_host_checked(base_va, 0x1000u, 0);
    if (!base || base[0] != 'M' || base[1] != 'Z') return 0u;

    uint32_t e_lfanew = rd32(base + 0x3Cu);
    if (e_lfanew > 0x0F00u || memcmp(base + e_lfanew, "PE\0\0", 4) != 0) return 0u;

    uint16_t opt_magic = rd16(base + e_lfanew + 24u);
    if (opt_magic != PE_OPT_MAGIC_PE32) return 0u;

    uint32_t num_dirs = rd32(base + e_lfanew + 24u + 92u);
    if (num_dirs <= PE_DIR_EXPORT) return 0u;

    uint32_t exp_rva  = rd32(base + e_lfanew + 24u + 96u + PE_DIR_EXPORT * 8u);
    uint32_t exp_size = rd32(base + e_lfanew + 24u + 96u + PE_DIR_EXPORT * 8u + 4u);
    if (exp_rva == 0u || exp_size < 40u) return 0u;

    const uint8_t* exp_dir = (const uint8_t*)guest_to_host_checked(base_va + exp_rva, 40u, 0);
    if (!exp_dir) return 0u;

    uint32_t ord_base      = rd32(exp_dir + 16u);
    uint32_t num_functions = rd32(exp_dir + 20u);
    uint32_t num_names     = rd32(exp_dir + 24u);
    uint32_t funcs_rva     = rd32(exp_dir + 28u);
    uint32_t names_rva     = rd32(exp_dir + 32u);
    uint32_t ords_rva      = rd32(exp_dir + 36u);

    uint32_t func_index = 0xFFFFFFFFu;
    if (proc_name != NULL) {
        if (num_names == 0u || names_rva == 0u || ords_rva == 0u) return 0u;
        const uint8_t* names_tbl = (const uint8_t*)guest_to_host_checked(base_va + names_rva, num_names * 4u, 0);
        const uint8_t* ords_tbl  = (const uint8_t*)guest_to_host_checked(base_va + ords_rva,  num_names * 2u, 0);
        if (!names_tbl || !ords_tbl) return 0u;

        /* Linear scan handles unsorted custom export tables as well as standard sorted ones */
        for (uint32_t i = 0u; i < num_names; ++i) {
            uint32_t n_rva = rd32(names_tbl + i * 4u);
            const char* exp_name = (const char*)guest_to_host_checked(base_va + n_rva, 1u, 0);
            if (exp_name && strcmp(exp_name, proc_name) == 0) {
                func_index = (uint32_t)rd16(ords_tbl + i * 2u);
                break;
            }
        }
    } else {
        if ((uint32_t)ordinal < ord_base) return 0u;
        func_index = (uint32_t)ordinal - ord_base;
    }

    if (func_index >= num_functions || funcs_rva == 0u) return 0u;
    const uint8_t* fn_slot = (const uint8_t*)guest_to_host_checked(base_va + funcs_rva + func_index * 4u, 4u, 0);
    if (!fn_slot) return 0u;
    uint32_t fn_rva = rd32(fn_slot);
    if (fn_rva == 0u) return 0u;

    /* Check for PE Export Forwarder (RVA lies within export directory bounds) */
    if (fn_rva >= exp_rva && fn_rva < exp_rva + exp_size) {
        const char* fwd = (const char*)guest_to_host_checked(base_va + fn_rva, 1u, 0);
        if (!fwd) return 0u;
        const char* dot = strchr(fwd, '.');
        if (!dot || dot == fwd) return 0u;

        char fwd_dll[128];
        size_t dlen = (size_t)(dot - fwd);
        if (dlen + 5u >= sizeof(fwd_dll)) return 0u;
        memcpy(fwd_dll, fwd, dlen);
        memcpy(fwd_dll + dlen, ".dll", 5u);

        const char* fwd_sym = dot + 1;
        const char* fwd_name = fwd_sym;
        uint16_t fwd_ord = 0u;
        if (fwd_sym[0] == '#') {
            fwd_name = NULL;
            fwd_ord = (uint16_t)strtoul(fwd_sym + 1, NULL, 10);
        }

        if (skyrecom_win32_is_emulated_dll(fwd_dll)) {
            return skyrecom_win32_resolve_import_va(fwd_dll, fwd_name, fwd_ord, 1);
        }
        uint32_t target_hmod = skyrecom_pe_dll_find_handle(fwd_dll);
        if (target_hmod == 0u) {
            if (skyrecom_pe_dll_load(fwd_dll, SKYRECOM_PE_LOAD_DEFAULT, &target_hmod) != 0) {
                return 0u;
            }
        }
        return get_proc_address_internal(target_hmod, fwd_name, fwd_ord, depth + 1);
    }

    return base_va + fn_rva;
}

uint32_t skyrecom_pe_dll_get_proc_address(uint32_t base_va, const char* proc_name, uint16_t ordinal) {
    return get_proc_address_internal(base_va, proc_name, ordinal, 0);
}

/* ============================================================================
 * Core PE32 Loader Implementation
 * ============================================================================ */
static uint32_t section_chars_to_protect(uint32_t ch) {
    int x = (ch & PE_SCN_MEM_EXECUTE) != 0u;
    int r = (ch & PE_SCN_MEM_READ)    != 0u;
    int w = (ch & PE_SCN_MEM_WRITE)   != 0u;
    if (x) {
        if (w) return PAGE_EXECUTE_READWRITE;
        if (r) return PAGE_EXECUTE_READ;
        return PAGE_EXECUTE;
    }
    if (w) return PAGE_READWRITE;
    if (r) return PAGE_READONLY;
    return PAGE_NOACCESS;
}

static int apply_base_relocations(uint32_t base_va, uint32_t image_size,
                                  uint32_t reloc_rva, uint32_t reloc_size,
                                  int32_t delta) {
    if (delta == 0 || reloc_rva == 0u || reloc_size == 0u) return 0;
    if (reloc_rva >= image_size || reloc_rva + reloc_size > image_size) return -1;

    uint32_t off = 0u;
    while (off + 8u <= reloc_size) {
        const uint8_t* blk = (const uint8_t*)guest_to_host_checked(base_va + reloc_rva + off, 8u, 0);
        if (!blk) return -1;
        uint32_t page_rva   = rd32(blk + 0u);
        uint32_t block_size = rd32(blk + 4u);
        if (block_size < 8u || off + block_size > reloc_size) break;

        uint32_t entry_count = (block_size - 8u) / 2u;
        const uint8_t* entries = (const uint8_t*)guest_to_host_checked(base_va + reloc_rva + off + 8u,
                                                                       entry_count * 2u, 0);
        if (!entries) return -1;

        for (uint32_t i = 0u; i < entry_count; ++i) {
            uint16_t e = rd16(entries + i * 2u);
            uint32_t type = (uint32_t)(e >> 12);
            uint32_t roff = (uint32_t)(e & 0x0FFFu);
            uint32_t target_rva = page_rva + roff;
            if (type == PE_REL_BASED_ABSOLUTE) continue;

            if (type == PE_REL_BASED_HIGHLOW) {
                if (target_rva + 4u > image_size) return -1;
                uint8_t* p = (uint8_t*)guest_to_host_checked(base_va + target_rva, 4u, 1);
                if (!p) return -1;
                wr32(p, (uint32_t)((int32_t)rd32(p) + delta));
            } else if (type == PE_REL_BASED_HIGH) {
                if (target_rva + 2u > image_size) return -1;
                uint8_t* p = (uint8_t*)guest_to_host_checked(base_va + target_rva, 2u, 1);
                if (!p) return -1;
                wr16(p, (uint16_t)(rd16(p) + (uint16_t)((uint32_t)delta >> 16)));
            } else if (type == PE_REL_BASED_LOW) {
                if (target_rva + 2u > image_size) return -1;
                uint8_t* p = (uint8_t*)guest_to_host_checked(base_va + target_rva, 2u, 1);
                if (!p) return -1;
                wr16(p, (uint16_t)(rd16(p) + (uint16_t)((uint32_t)delta & 0xFFFFu)));
            }
        }
        off += block_size;
    }
    return 0;
}

static int bind_pe_imports(uint32_t base_va, uint32_t image_size,
                           uint32_t imp_rva, uint32_t imp_size,
                           const char* parent_host_dir, const char* self_name,
                           uint32_t* out_bound, uint32_t* out_missing) {
    if (out_bound) *out_bound = 0u;
    if (out_missing) *out_missing = 0u;
    if (imp_rva == 0u || imp_size == 0u) return 0;
    if (imp_rva >= image_size) return -1;

    uint32_t bound = 0u, missing = 0u;
    for (uint32_t desc_rva = imp_rva; desc_rva + 20u <= image_size; desc_rva += 20u) {
        const uint8_t* desc = (const uint8_t*)guest_to_host_checked(base_va + desc_rva, 20u, 0);
        if (!desc) break;
        uint32_t orig_first = rd32(desc + 0u);
        uint32_t name_rva   = rd32(desc + 12u);
        uint32_t first_thk  = rd32(desc + 16u);
        if (orig_first == 0u && name_rva == 0u && first_thk == 0u) break;

        const char* dep_name = (const char*)guest_to_host_checked(base_va + name_rva, 1u, 0);
        if (!dep_name || !*dep_name) continue;

        int is_emulated = skyrecom_win32_is_emulated_dll(dep_name);
        uint32_t dep_hmod = 0u;
        uint32_t dep_missing = 0u;
        if (!is_emulated) {
            /* Check if dependency is already loaded, or load from sibling / game dirs */
            dep_hmod = skyrecom_pe_dll_find_handle(dep_name);
            if (dep_hmod == 0u) {
                char dep_host[512];
                if (resolve_dll_host_path(dep_name, parent_host_dir, dep_host, sizeof(dep_host))) {
                    if (skyrecom_pe_dll_load(dep_host, SKYRECOM_PE_LOAD_DEFAULT, &dep_hmod) != 0) {
                        dep_hmod = 0u;
                    }
                }
            }
        }

        uint32_t lookup_rva = orig_first ? orig_first : first_thk;
        for (uint32_t idx = 0u; ; ++idx) {
            uint32_t lkp_rva = lookup_rva + idx * 4u;
            uint32_t iat_rva = first_thk + idx * 4u;
            if (lkp_rva + 4u > image_size || iat_rva + 4u > image_size) break;

            const uint8_t* lkp = (const uint8_t*)guest_to_host_checked(base_va + lkp_rva, 4u, 0);
            if (!lkp) break;
            uint32_t thunk_val = rd32(lkp);
            if (thunk_val == 0u) break;

            const char* fn_name = NULL;
            uint16_t ordinal = 0u;
            if (thunk_val & 0x80000000u) {
                ordinal = (uint16_t)(thunk_val & 0xFFFFu);
            } else {
                if (thunk_val + 2u >= image_size) continue;
                fn_name = (const char*)guest_to_host_checked(base_va + thunk_val + 2u, 1u, 0);
            }

            uint32_t resolved_va = 0u;
            if (is_emulated) {
                resolved_va = skyrecom_win32_resolve_import_va(dep_name, fn_name, ordinal, 1);
                if (resolved_va >= SKYRECOM_UNBRIDGED_THUNK_BASE &&
                    resolved_va < SKYRECOM_UNBRIDGED_THUNK_LIMIT) {
                    missing++;
                    dep_missing++;
                } else if (resolved_va != 0u) {
                    bound++;
                }
            } else if (dep_hmod != 0u) {
                resolved_va = skyrecom_pe_dll_get_proc_address(dep_hmod, fn_name, ordinal);
                if (resolved_va != 0u) {
                    bound++;
                } else {
                    resolved_va = skyrecom_win32_resolve_import_va(dep_name, fn_name, ordinal, 1);
                    if (resolved_va >= SKYRECOM_UNBRIDGED_THUNK_BASE &&
                        resolved_va < SKYRECOM_UNBRIDGED_THUNK_LIMIT) {
                        missing++;
                        dep_missing++;
                    } else if (resolved_va != 0u) {
                        bound++;
                    }
                }
            } else {
                /* External DLL not present on disk: try native fallback bridges (e.g. MSVCP140) */
                resolved_va = skyrecom_win32_resolve_import_va(dep_name, fn_name, ordinal, 1);
                if (resolved_va >= SKYRECOM_UNBRIDGED_THUNK_BASE &&
                    resolved_va < SKYRECOM_UNBRIDGED_THUNK_LIMIT) {
                    missing++;
                    dep_missing++;
                } else if (resolved_va != 0u) {
                    bound++;
                }
            }

            uint8_t* iat_slot = (uint8_t*)guest_to_host_checked(base_va + iat_rva, 4u, 1);
            if (iat_slot) wr32(iat_slot, resolved_va);
        }

        if (!is_emulated && dep_hmod == 0u && dep_missing > 0u) {
            fprintf(stderr, "[SKYRECOM:PE32] WARNING: '%s' imports %u unresolved symbol(s) from missing external DLL '%s'\n",
                    self_name ? self_name : "?", dep_missing, dep_name);
        }
    }

    if (out_bound) *out_bound = bound;
    if (out_missing) *out_missing = missing;
    return 0;
}

int skyrecom_pe_dll_load_from_memory(const void* pe_bytes, size_t pe_size,
                                     const char* win_path, const char* host_path,
                                     uint32_t flags, uint32_t* out_base_va) {
    if (out_base_va) *out_base_va = 0u;
    if (!pe_bytes || pe_size < 0x100u) return -1;

    const char* base_name = path_basename(win_path && *win_path ? win_path : (host_path ? host_path : "unknown.dll"));

    if (!(flags & SKYRECOM_PE_LOAD_ALLOW_BLOCKED)) {
        const char* block_reason = skyrecom_pe_dll_check_blocklist(base_name);
        if (block_reason != NULL) {
            fprintf(stderr, "[SKYRECOM:PE32] BLOCKED '%s': %s\n", base_name, block_reason);
            return -2;
        }
    }

    if (g_mem_base == 0) {
        if (skyrecom_memory_init() != 0) return -1;
    }

    /* Check if already loaded */
    pe_lock();
    skyrecom_guest_dll_t* existing = find_dll_by_name_locked(base_name);
    if (existing) {
        existing->ref_count++;
        uint32_t bva = existing->base_va;
        pe_unlock();
        if (out_base_va) *out_base_va = bva;
        return 0;
    }
    pe_unlock();

    const uint8_t* raw = (const uint8_t*)pe_bytes;
    if (raw[0] != 'M' || raw[1] != 'Z') {
        fprintf(stderr, "[SKYRECOM:PE32] '%s': invalid DOS magic\n", base_name);
        return -1;
    }
    uint32_t e_lfanew = rd32(raw + 0x3Cu);
    if ((size_t)e_lfanew + 24u + 224u > pe_size || memcmp(raw + e_lfanew, "PE\0\0", 4) != 0) {
        fprintf(stderr, "[SKYRECOM:PE32] '%s': invalid PE signature\n", base_name);
        return -1;
    }

    uint16_t machine   = rd16(raw + e_lfanew + 4u);
    uint16_t num_secs  = rd16(raw + e_lfanew + 6u);
    uint16_t opt_size  = rd16(raw + e_lfanew + 20u);
    if (machine == PE_MACHINE_AMD64) {
        fprintf(stderr, "[SKYRECOM:PE32] REJECTED '%s': 64-bit x86-64 (SSE/AE) DLL — Skyrim LE requires 32-bit x86 DLL\n",
                base_name);
        return -3;
    }
    if (machine != PE_MACHINE_I386 || opt_size < 96u) {
        fprintf(stderr, "[SKYRECOM:PE32] '%s': unsupported PE machine 0x%04X\n", base_name, machine);
        return -1;
    }

    const uint8_t* opt = raw + e_lfanew + 24u;
    uint16_t opt_magic = rd16(opt + 0u);
    if (opt_magic != PE_OPT_MAGIC_PE32) {
        fprintf(stderr, "[SKYRECOM:PE32] '%s': non-PE32 optional magic 0x%04X\n", base_name, opt_magic);
        return -1;
    }

    uint32_t entry_rva      = rd32(opt + 16u);
    uint32_t preferred_base = rd32(opt + 28u);
    uint32_t image_size     = rd32(opt + 56u);
    uint32_t headers_size   = rd32(opt + 60u);
    uint32_t num_dirs       = rd32(opt + 92u);
    if (image_size == 0u || image_size > 0x20000000u || headers_size > pe_size || headers_size > image_size) {
        fprintf(stderr, "[SKYRECOM:PE32] '%s': invalid image/header sizes (img=0x%X hdr=0x%X)\n",
                base_name, image_size, headers_size);
        return -1;
    }

    size_t sec_table_off = (size_t)e_lfanew + 24u + (size_t)opt_size;
    if (sec_table_off + (size_t)num_secs * 40u > pe_size) {
        fprintf(stderr, "[SKYRECOM:PE32] '%s': truncated section table\n", base_name);
        return -1;
    }

    /* 1. Allocate guest virtual memory (try preferred base only if safe >= 0x10000000) */
    uint32_t base_va = 0u;
    if (preferred_base >= 0x10000000u &&
        (preferred_base + image_size <= 0x76000000u || preferred_base >= 0x7F000000u) &&
        preferred_base + image_size < 0xDE000000u) {
        base_va = skyrecom_virtual_alloc(preferred_base, image_size,
                                         MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    }
    if (base_va == 0u) {
        base_va = skyrecom_virtual_alloc(0u, image_size,
                                         MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    }
    if (base_va == 0u) {
        fprintf(stderr, "[SKYRECOM:PE32] '%s': VirtualAlloc(0x%X) failed\n", base_name, image_size);
        return -1;
    }

    uint8_t* dst_base = (uint8_t*)guest_to_host_checked(base_va, image_size, 1);
    if (!dst_base) {
        skyrecom_virtual_free(base_va, 0u, MEM_RELEASE);
        return -1;
    }
    memset(dst_base, 0, image_size);

    /* 2. Copy headers & sections */
    memcpy(dst_base, raw, headers_size);

    skyrecom_va_range_t exec_ranges[SKYRECOM_MAX_DLL_EXEC_SECS];
    uint32_t exec_count = 0u;

    for (uint16_t i = 0u; i < num_secs; ++i) {
        const uint8_t* sh = raw + sec_table_off + (size_t)i * 40u;
        uint32_t vsize = rd32(sh + 8u);
        uint32_t vaddr = rd32(sh + 12u);
        uint32_t rsize = rd32(sh + 16u);
        uint32_t rptr  = rd32(sh + 20u);
        uint32_t chars = rd32(sh + 36u);

        if (vaddr >= image_size) continue;
        uint32_t copy_len = rsize;
        if (copy_len > vsize && vsize > 0u) copy_len = vsize;
        if (vaddr + copy_len > image_size) copy_len = image_size - vaddr;
        if (copy_len > 0u && (size_t)rptr + (size_t)copy_len <= pe_size) {
            memcpy(dst_base + vaddr, raw + rptr, copy_len);
        }

        if ((chars & PE_SCN_MEM_EXECUTE) != 0u && exec_count < SKYRECOM_MAX_DLL_EXEC_SECS) {
            uint32_t span = (vsize > rsize) ? vsize : rsize;
            if (span == 0u) span = 0x1000u;
            if (vaddr + span > image_size) span = image_size - vaddr;
            exec_ranges[exec_count].start_va = base_va + vaddr;
            exec_ranges[exec_count].end_va   = base_va + vaddr + span;
            exec_count++;
        }
    }

    /* 3. Apply Base Relocations if relocated */
    int32_t delta = (int32_t)(base_va - preferred_base);
    if (delta != 0 && num_dirs > PE_DIR_BASERELOC) {
        uint32_t rel_rva  = rd32(opt + 96u + PE_DIR_BASERELOC * 8u);
        uint32_t rel_size = rd32(opt + 96u + PE_DIR_BASERELOC * 8u + 4u);
        if (apply_base_relocations(base_va, image_size, rel_rva, rel_size, delta) != 0) {
            fprintf(stderr, "[SKYRECOM:PE32] '%s': base relocation failed (delta=0x%08X)\n",
                    base_name, (uint32_t)delta);
            skyrecom_virtual_free(base_va, 0u, MEM_RELEASE);
            return -1;
        }
    }

    /* 4. Register Static PE .tls directory (after relocations!) */
    int tls_slot = -1;
    uint32_t tls_callbacks_va = 0u;
    if (num_dirs > PE_DIR_TLS) {
        uint32_t tls_rva  = rd32(opt + 96u + PE_DIR_TLS * 8u);
        uint32_t tls_size = rd32(opt + 96u + PE_DIR_TLS * 8u + 4u);
        if (tls_rva != 0u && tls_size >= 24u && tls_rva + 24u <= image_size) {
            const uint8_t* td = dst_base + tls_rva;
            uint32_t raw_start = rd32(td + 0u);
            uint32_t raw_end   = rd32(td + 4u);
            uint32_t idx_va    = rd32(td + 8u);
            uint32_t cb_va     = rd32(td + 12u);
            uint32_t zero_fill = rd32(td + 16u);
            uint32_t raw_sz    = (raw_end > raw_start) ? (raw_end - raw_start) : 0u;
            tls_slot = skyrecom_tls_register_module_template(raw_start, raw_sz, zero_fill, idx_va);
            tls_callbacks_va = cb_va;
        }
    }

    /* 5. Register module in registry BEFORE binding imports (breaks circular DLL dependencies!) */
    pe_lock();
    int slot_idx = -1;
    for (uint32_t i = 0u; i < s_dll_hiwater; ++i) {
        if (!s_dlls[i].active) { slot_idx = (int)i; break; }
    }
    if (slot_idx < 0 && s_dll_hiwater < SKYRECOM_MAX_GUEST_DLLS) {
        slot_idx = (int)(s_dll_hiwater++);
    }
    if (slot_idx < 0) {
        pe_unlock();
        skyrecom_virtual_free(base_va, 0u, MEM_RELEASE);
        return -1;
    }

    skyrecom_guest_dll_t* mod = &s_dlls[slot_idx];
    memset(mod, 0, sizeof(*mod));
    mod->active           = 1;
    mod->base_va          = base_va;
    mod->image_size       = image_size;
    mod->entry_point_va   = entry_rva ? (base_va + entry_rva) : 0u;
    mod->tls_callbacks_va = tls_callbacks_va;
    mod->tls_slot_idx     = tls_slot;
    mod->dllmain_called   = 0;
    mod->ref_count        = 1u;
    mod->exec_range_count = exec_count;
    for (uint32_t r = 0u; r < exec_count; ++r) mod->exec_ranges[r] = exec_ranges[r];
    snprintf(mod->basename, sizeof(mod->basename), "%s", base_name);
    if (win_path && *win_path) {
        snprintf(mod->win_path, sizeof(mod->win_path), "%s", win_path);
    } else {
        snprintf(mod->win_path, sizeof(mod->win_path), "C:\\%s", base_name);
    }
    if (host_path && *host_path) {
        snprintf(mod->host_path, sizeof(mod->host_path), "%s", host_path);
    }
    rebuild_exec_ranges_locked();
    pe_unlock();

    /* 6. Bind Imports (Win32/CRT canonical thunks + recursive PE32 deps) */
    uint32_t bound_cnt = 0u, missing_cnt = 0u;
    if (num_dirs > PE_DIR_IMPORT) {
        uint32_t imp_rva  = rd32(opt + 96u + PE_DIR_IMPORT * 8u);
        uint32_t imp_size = rd32(opt + 96u + PE_DIR_IMPORT * 8u + 4u);
        char parent_dir[512];
        extract_parent_dir(host_path, parent_dir, sizeof(parent_dir));
        bind_pe_imports(base_va, image_size, imp_rva, imp_size,
                        parent_dir, base_name, &bound_cnt, &missing_cnt);
    }

    /* 7. Apply per-section VirtualProtect (keep headers READONLY) */
    DWORD old_prot = 0u;
    skyrecom_virtual_protect(base_va, headers_size, PAGE_READONLY, &old_prot);
    for (uint16_t i = 0u; i < num_secs; ++i) {
        const uint8_t* sh = raw + sec_table_off + (size_t)i * 40u;
        uint32_t vsize = rd32(sh + 8u);
        uint32_t vaddr = rd32(sh + 12u);
        uint32_t rsize = rd32(sh + 16u);
        uint32_t chars = rd32(sh + 36u);
        uint32_t span  = (vsize > rsize) ? vsize : rsize;
        if (vaddr >= image_size || span == 0u) continue;
        if (vaddr + span > image_size) span = image_size - vaddr;
        uint32_t prot = section_chars_to_protect(chars);
        skyrecom_virtual_protect(base_va + vaddr, span, prot, &old_prot);
    }

    fprintf(stderr,
            "[SKYRECOM:PE32] Loaded '%s' at 0x%08X (size=0x%X, pref=0x%08X, entry=0x%08X, "
            "exec_secs=%u, tls=%d, imports=%u, unbridged=%u)\n",
            base_name, base_va, image_size, preferred_base, mod->entry_point_va,
            exec_count, tls_slot, bound_cnt, missing_cnt);

    /* 8. Run TLS callbacks & DllMain(DLL_PROCESS_ATTACH) if execution callback is wired */
    skyrecom_pe_exec_stdcall_t exec_fn = skyrecom_pe_dll_get_exec_callback();
    if (!(flags & SKYRECOM_PE_LOAD_NO_DLLMAIN) && exec_fn != NULL) {
        uint32_t args[3] = { base_va, DLL_PROCESS_ATTACH_VAL, 0u };
        if (tls_callbacks_va != 0u) {
            for (uint32_t cidx = 0u; cidx < 32u; ++cidx) {
                const uint8_t* slot = (const uint8_t*)guest_to_host_checked(tls_callbacks_va + cidx * 4u, 4u, 0);
                if (!slot) break;
                uint32_t cb_va = rd32(slot);
                if (cb_va == 0u) break;
                uint32_t dummy_eax = 0u;
                exec_fn(cb_va, 3u, args, &dummy_eax);
            }
        }
        if (mod->entry_point_va != 0u) {
            uint32_t dllmain_ret = 1u;
            int rc = exec_fn(mod->entry_point_va, 3u, args, &dllmain_ret);
            if (rc != 0 || dllmain_ret == 0u) {
                fprintf(stderr, "[SKYRECOM:PE32] WARNING: '%s' DllMain returned rc=%d eax=%u\n",
                        base_name, rc, dllmain_ret);
                /* Isolate failed plugin DLLs so LoadLibrary returns NULL and SKSE continues safely */
                if (ci_strcmp(base_name, "skse_1_9_32.dll") != 0) {
                    fprintf(stderr, "[SKYRECOM:PE32:ISOLATE] Unloading failed plugin '%s' (rc=%d, eax=%u)\n",
                            base_name, rc, dllmain_ret);
                    mod->dllmain_called = 0;
                    skyrecom_pe_dll_free(base_va);
                    return -4;
                }
            } else {
                mod->dllmain_called = 1;
                fprintf(stderr, "[SKYRECOM:PE32] '%s' DllMain(PROCESS_ATTACH) OK (eax=%u)\n",
                        base_name, dllmain_ret);
            }
        }
    }

    if (out_base_va) *out_base_va = base_va;
    return 0;
}

int skyrecom_pe_dll_load(const char* path_or_name, uint32_t flags, uint32_t* out_base_va) {
    if (out_base_va) *out_base_va = 0u;
    if (!path_or_name || !*path_or_name) return -1;

    const char* base_name = path_basename(path_or_name);
    if (!(flags & SKYRECOM_PE_LOAD_ALLOW_BLOCKED)) {
        const char* block_reason = skyrecom_pe_dll_check_blocklist(base_name);
        if (block_reason != NULL) {
            fprintf(stderr, "[SKYRECOM:PE32] BLOCKED '%s': %s\n", base_name, block_reason);
            return -2;
        }
    }

    /* Fast path: already loaded */
    pe_lock();
    skyrecom_guest_dll_t* existing = find_dll_by_name_locked(path_or_name);
    if (existing) {
        existing->ref_count++;
        uint32_t bva = existing->base_va;
        pe_unlock();
        if (out_base_va) *out_base_va = bva;
        return 0;
    }
    pe_unlock();

    char host_path[512];
    if (!resolve_dll_host_path(path_or_name, NULL, host_path, sizeof(host_path))) {
        return -1;
    }

    FILE* fp = fopen(host_path, "rb");
    if (!fp) return -1;
    fseek(fp, 0, SEEK_END);
    long fsz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (fsz <= 0 || fsz > 128L * 1024L * 1024L) {
        fclose(fp);
        return -1;
    }
    void* buf = malloc((size_t)fsz);
    if (!buf) {
        fclose(fp);
        return -1;
    }
    size_t got = fread(buf, 1, (size_t)fsz, fp);
    fclose(fp);
    if (got != (size_t)fsz) {
        free(buf);
        return -1;
    }

    /* Build clean Windows path for GetModuleFileNameA/W (matching skyrecom_win32_set_paths "C:\\") */
    char win_path[512];
    if (strchr(path_or_name, ':') != NULL) {
        snprintf(win_path, sizeof(win_path), "%s", path_or_name);
    } else {
        /* Check case-insensitively if host_path is inside Data/SKSE/Plugins/ */
        int in_plugins = 0;
        for (const char* p = host_path; *p; ++p) {
            if ((p[0] == '/' || p[0] == '\\') &&
                tolower((unsigned char)p[1]) == 'p' &&
                tolower((unsigned char)p[2]) == 'l' &&
                tolower((unsigned char)p[3]) == 'u' &&
                tolower((unsigned char)p[4]) == 'g' &&
                tolower((unsigned char)p[5]) == 'i' &&
                tolower((unsigned char)p[6]) == 'n' &&
                tolower((unsigned char)p[7]) == 's' &&
                (p[8] == '/' || p[8] == '\\')) {
                in_plugins = 1;
                break;
            }
        }
        if (in_plugins) {
            snprintf(win_path, sizeof(win_path), "C:\\Data\\SKSE\\Plugins\\%s", path_basename(host_path));
        } else {
            snprintf(win_path, sizeof(win_path), "C:\\%s", path_basename(host_path));
        }
    }

    int rc = skyrecom_pe_dll_load_from_memory(buf, (size_t)fsz, win_path, host_path, flags, out_base_va);
    free(buf);
    return rc;
}

int skyrecom_pe_dll_free(uint32_t base_va) {
    if (base_va == 0u) return -1;
    uint32_t entry_va = 0u;
    int run_detach = 0;

    pe_lock();
    skyrecom_guest_dll_t* mod = find_dll_by_base_locked(base_va);
    if (!mod) {
        pe_unlock();
        return -1;
    }
    if (mod->ref_count > 1u) {
        mod->ref_count--;
        pe_unlock();
        return 0;
    }
    entry_va   = mod->entry_point_va;
    run_detach = mod->dllmain_called && (entry_va != 0u);
    pe_unlock();

    if (run_detach) {
        skyrecom_pe_exec_stdcall_t exec_fn = skyrecom_pe_dll_get_exec_callback();
        if (exec_fn != NULL) {
            uint32_t args[3] = { base_va, DLL_PROCESS_DETACH_VAL, 0u };
            uint32_t dummy = 0u;
            exec_fn(entry_va, 3u, args, &dummy);
        }
    }

    pe_lock();
    mod = find_dll_by_base_locked(base_va);
    if (mod) {
        mod->active = 0;
        rebuild_exec_ranges_locked();
    }
    pe_unlock();
    skyrecom_virtual_free(base_va, 0u, MEM_RELEASE);
    return 0;
}

static void preload_skse_plugins_before_skse(const char* game_root) {
#if !defined(_WIN32)
    char plug_dir[512];
    snprintf(plug_dir, sizeof(plug_dir), "%s/Data/SKSE/Plugins", game_root);
    DIR* d = opendir(plug_dir);
    if (!d) return;
    struct dirent* ent;
    while ((ent = readdir(d)) != NULL) {
        const char* name = ent->d_name;
        size_t len = strlen(name);
        if (len <= 12u) continue;
        if (ci_strcmp(name + len - 12u, "_preload.txt") != 0) continue;
        char dll_name[260];
        size_t stem = len - 12u;
        if (stem + 5u >= sizeof(dll_name)) continue;
        memcpy(dll_name, name, stem);
        memcpy(dll_name + stem, ".dll", 5u);
        char dll_host[512];
        if (find_in_dir_ci(plug_dir, dll_name, dll_host, sizeof(dll_host))) {
            uint32_t pre_base = 0u;
            fprintf(stderr, "[SKYRECOM:PE32] SKSE Plugin Preloader: preloading '%s' before skse_1_9_32.dll...\n", dll_host);
            int prc = skyrecom_pe_dll_load(dll_host, SKYRECOM_PE_LOAD_DEFAULT, &pre_base);
            fprintf(stderr, "[SKYRECOM:PE32] SKSE Plugin Preloader: '%s' rc=%d base=0x%08X\n", dll_name, prc, pre_base);
        }
    }
    closedir(d);
#else
    (void)game_root;
#endif
}

int skyrecom_pe_boot_skse_dll(const char* game_root) {
    if (!game_root || !*game_root) return -1;

    char skse_host[512];
    if (!find_in_dir_ci(game_root, "skse_1_9_32.dll", skse_host, sizeof(skse_host))) {
        fprintf(stderr, "[SKYRECOM:PE32] Official skse_1_9_32.dll not found in '%s' (SKSE disabled)\n", game_root);
        return 1; /* Not present — clean vanilla boot */
    }

    /* Native SKSE Plugin Preloader (d3dx9_42.dll parity): preload any *_preload.txt DLL before skse_1_9_32.dll! */
    preload_skse_plugins_before_skse(game_root);

    fprintf(stderr, "[SKYRECOM:PE32] Found user-provided official SKSE DLL: %s\n", skse_host);
    uint32_t skse_base = 0u;
    int rc = skyrecom_pe_dll_load(skse_host, SKYRECOM_PE_LOAD_DEFAULT, &skse_base);
    if (rc != 0 || skse_base == 0u) {
        fprintf(stderr, "[SKYRECOM:PE32] ERROR: Failed to load skse_1_9_32.dll (rc=%d)\n", rc);
        return -1;
    }

    uint32_t start_va = skyrecom_pe_dll_get_proc_address(skse_base, "StartSKSE", 0u);
    if (start_va == 0u) {
        start_va = skyrecom_pe_dll_get_proc_address(skse_base, NULL, 1u);
    }
    if (start_va == 0u) {
        /* Official Silverlock skse_1_9_32.dll (1.7.3) has zero exports:
         * DllMain(DLL_PROCESS_ATTACH) already hooked TESV.exe's GetStartupInfoA IAT slot
         * and will complete SKSE initialization & plugin loading when TESV.exe enters CRT startup. */
        fprintf(stderr,
                "[SKYRECOM:PE32] Official skse_1_9_32.dll loaded at 0x%08X (DllMain attach complete; "
                "deferred IAT hook armed for TESV.exe startup)\n",
                skse_base);
        return 0;
    }

    skyrecom_pe_exec_stdcall_t exec_fn = skyrecom_pe_dll_get_exec_callback();
    if (!exec_fn) {
        fprintf(stderr, "[SKYRECOM:PE32] WARNING: x86-32 VM executor not attached yet; StartSKSE (0x%08X) deferred\n",
                start_va);
        return 0;
    }

    fprintf(stderr, "[SKYRECOM:PE32] Invoking official skse_1_9_32.dll!StartSKSE() at 0x%08X...\n", start_va);
    uint32_t ret_eax = 0u;
    rc = exec_fn(start_va, 0u, NULL, &ret_eax);
    fprintf(stderr, "[SKYRECOM:PE32] StartSKSE() completed (rc=%d, eax=0x%08X)\n", rc, ret_eax);
    return rc;
}
