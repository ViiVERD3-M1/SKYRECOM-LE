#ifndef SKYRECOM_PE_DLL_LOADER_H
#define SKYRECOM_PE_DLL_LOADER_H

/*
 * SKYRECOM LE — Universal Win32 PE32 (x86-32) Dynamic DLL Loader & Module Registry
 *
 * Maps arbitrary 32-bit Windows DLLs (official skse_1_9_32.dll, Data/SKSE/Plugins/ DLLs,
 * and transitive DLL dependencies) directly into SKYRECOM's 4 GiB flat guest address space:
 *   - Base relocations (IMAGE_DIRECTORY_ENTRY_BASERELOC: HIGHLOW / HIGH / LOW)
 *   - Export directory lookup by name and ordinal + Export Forwarder chains
 *   - Import binding by name and ordinal (canonical Win32/CRT thunks + recursive DLL deps)
 *   - Static PE .tls registration (multi-module TLS slots 1..63 + TLS callbacks)
 *   - Per-section VirtualProtect enforcement + compatibility blocklist
 *   - DllMain(DLL_PROCESS_ATTACH / DLL_PROCESS_DETACH) via pluggable x86-32 VM executor
 */

#include "skyrecom/types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SKYRECOM_MAX_GUEST_DLLS     256u
#define SKYRECOM_MAX_DLL_EXEC_SECS  8u

/* Load flags */
#define SKYRECOM_PE_LOAD_DEFAULT        0x00000000u
#define SKYRECOM_PE_LOAD_NO_DLLMAIN     0x00000001u /* DONT_RESOLVE_DLL_REFERENCES / AS_DATAFILE */
#define SKYRECOM_PE_LOAD_ALLOW_BLOCKED  0x00000002u /* Test override only */

typedef struct {
    uint32_t start_va;
    uint32_t end_va;
} skyrecom_va_range_t;

typedef struct {
    int                 active;
    uint32_t            base_va;
    uint32_t            image_size;
    uint32_t            entry_point_va;
    uint32_t            tls_callbacks_va;
    int                 tls_slot_idx;
    int                 dllmain_called;
    uint32_t            ref_count;
    uint32_t            exec_range_count;
    skyrecom_va_range_t exec_ranges[SKYRECOM_MAX_DLL_EXEC_SECS];
    char                basename[128];
    char                win_path[512];
    char                host_path[512];
} skyrecom_guest_dll_t;

/* Callback invoked to run guest x86-32 __stdcall entry points (DllMain, TLS callbacks, StartSKSE).
 * Returns 0 on normal completion (*out_eax = EAX return value), non-zero on execution error. */
typedef int (*skyrecom_pe_exec_stdcall_t)(uint32_t fn_va, uint32_t argc,
                                          const uint32_t* args, uint32_t* out_eax);

/* Lifecycle */
int  skyrecom_pe_dll_system_init(void);
void skyrecom_pe_dll_system_cleanup(void);

/* Configure x86-32 execution backend (wired to SKYRECOM-PE32-VM in Phase 2) */
void skyrecom_pe_dll_set_exec_callback(skyrecom_pe_exec_stdcall_t cb);
skyrecom_pe_exec_stdcall_t skyrecom_pe_dll_get_exec_callback(void);

/* Compatibility blocklist check (returns reason string if blocked, NULL if allowed) */
const char* skyrecom_pe_dll_check_blocklist(const char* dll_name);

/* Load a PE32 DLL from filesystem (VFS/relative/game_root/Plugins search) or memory buffer */
int  skyrecom_pe_dll_load(const char* path_or_name, uint32_t flags, uint32_t* out_base_va);
int  skyrecom_pe_dll_load_from_memory(const void* pe_bytes, size_t pe_size,
                                      const char* win_path, const char* host_path,
                                      uint32_t flags, uint32_t* out_base_va);

/* Decrement refcount (and run DLL_PROCESS_DETACH if count hits 0) */
int  skyrecom_pe_dll_free(uint32_t base_va);

/* Export resolution (pass name != NULL for lookup by name, or name == NULL + ordinal for ordinal) */
uint32_t skyrecom_pe_dll_get_proc_address(uint32_t base_va, const char* proc_name, uint16_t ordinal);

/* Module lookup & metadata queries */
uint32_t skyrecom_pe_dll_find_handle(const char* name_or_path);
const skyrecom_guest_dll_t* skyrecom_pe_dll_get_info(uint32_t base_va);
const skyrecom_guest_dll_t* skyrecom_pe_dll_find_by_va(uint32_t va);
int      skyrecom_pe_dll_is_loaded_handle(uint32_t hmod);
int      skyrecom_pe_dll_is_exec_va(uint32_t va);
int      skyrecom_pe_dll_exec_span_fast(uint32_t va, uint32_t* out_next_boundary);
uint32_t skyrecom_pe_dll_find_image_base_fast(uint32_t va);
uint32_t skyrecom_pe_dll_get_count(void);
uint32_t skyrecom_pe_dll_enum_handles(uint32_t* out_handles, uint32_t max_count);

/* Boot helper: if official skse_1_9_32.dll exists in game_root, load it and call StartSKSE (ordinal 1) */
int  skyrecom_pe_boot_skse_dll(const char* game_root);

#ifdef __cplusplus
}
#endif

#endif /* SKYRECOM_PE_DLL_LOADER_H */
