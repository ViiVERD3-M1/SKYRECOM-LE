#ifndef SKYRECOM_DISPATCHER_H
#define SKYRECOM_DISPATCHER_H

#include "types.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef RECOMP_TYPES_H
typedef void (*recomp_func_t)(void);
#endif

typedef struct {
    uint32_t r_eax, r_ecx, r_edx, r_ebx, r_esp, r_ebp, r_esi, r_edi;
} skyrecom_gpr8_t;

#if defined(__aarch64__) && !defined(_WIN32)
#define SKYRECOM_SWIFTCALL_ABI 1
typedef __attribute__((swiftcall)) skyrecom_gpr8_t (*recomp_aot_func_t)(
    uint32_t, uint32_t, uint32_t, uint32_t,
    uint32_t, uint32_t, uint32_t, uint32_t);
#define SKYRECOM_AOT_DECL(name) \
    __attribute__((swiftcall)) skyrecom_gpr8_t name( \
        uint32_t l_eax, uint32_t l_ecx, uint32_t l_edx, uint32_t l_ebx, \
        uint32_t l_esp, uint32_t l_ebp, uint32_t l_esi, uint32_t l_edi)
#define SKYRECOM_AOT_CALL_ARGS l_eax, l_ecx, l_edx, l_ebx, l_esp, l_ebp, l_esi, l_edi
#define SKYRECOM_AOT_RET() do { \
    RECOMP_X87_FLUSH(); \
    return (skyrecom_gpr8_t){ l_eax, l_ecx, l_edx, l_ebx, l_esp, l_ebp, l_esi, l_edi }; \
} while (0)
#else
typedef recomp_func_t recomp_aot_func_t;
#define SKYRECOM_AOT_DECL(name) void name(void)
#define SKYRECOM_AOT_RET() do { RECOMP_REGS_OUT(); return; } while (0)
#endif

typedef struct {
    uint32_t va;
    recomp_func_t func;
} recomp_entry_t;

typedef struct {
    uint32_t static_func_count;
    uint32_t dynamic_func_count;
    uint32_t manual_override_count;
    uint32_t import_count;
    size_t   static_table_bytes;
    size_t   bucket_index_bytes;
    uint64_t total_lookups;
    uint64_t static_hits;
    uint64_t dynamic_hits;
    uint64_t import_hits;
    uint64_t misses;
} skyrecom_dispatcher_stats_t;

/* Core Dispatcher Functions required by recomp32 */
recomp_func_t recomp_lookup(uint32_t va);          /* binary search / cache in dispatch table */
recomp_func_t recomp_lookup_manual(uint32_t va);   /* manual overrides */
recomp_func_t recomp_lookup_import(uint32_t va);   /* import bridges */
recomp_func_t skyrecom_resolve_fast(uint32_t va);  /* OPT-02 unified single-call icall/itail resolver */

/* Direct import predicate (used by recomp_resolve in recomp_types.h) */
int skyrecom_is_import_va(uint32_t va);

/* Reserved O(1) synthetic thunk VA range for D3D9 COM vtables & dynamic graphics exports */
#define SKYRECOM_D3D9_THUNK_BASE  0x7E000000u
#define SKYRECOM_D3D9_THUNK_LIMIT 0x7E002000u
#define SKYRECOM_D3D9_THUNK_SLOTS ((SKYRECOM_D3D9_THUNK_LIMIT - SKYRECOM_D3D9_THUNK_BASE) >> 2)

/* Reserved O(1) synthetic thunk VA range for SKSE / runtime callbacks */
#define SKYRECOM_SKSE_THUNK_BASE       0x7E010000u
#define SKYRECOM_SKSE_THUNK_LIMIT      0x7E014000u
#define SKYRECOM_SKSE_THUNK_SLOTS      ((SKYRECOM_SKSE_THUNK_LIMIT - SKYRECOM_SKSE_THUNK_BASE) >> 2)

/* Reserved O(1) canonical Win32 / CRT bridge thunk VA range (shared across all PE32 DLLs & GetProcAddress) */
#define SKYRECOM_WIN32_THUNK_BASE      0x7E020000u
#define SKYRECOM_WIN32_THUNK_LIMIT     0x7E030000u
#define SKYRECOM_WIN32_THUNK_SLOTS     ((SKYRECOM_WIN32_THUNK_LIMIT - SKYRECOM_WIN32_THUNK_BASE) >> 2)

/* Reserved O(1) diagnostic missing-import thunk VA range */
#define SKYRECOM_UNBRIDGED_THUNK_BASE  0x7E030000u
#define SKYRECOM_UNBRIDGED_THUNK_LIMIT 0x7E034000u
#define SKYRECOM_UNBRIDGED_THUNK_SLOTS ((SKYRECOM_UNBRIDGED_THUNK_LIMIT - SKYRECOM_UNBRIDGED_THUNK_BASE) >> 2)

/* Pluggable VM resolver callback invoked on miss for guest x86-32 PE32 DLL VAs */
typedef recomp_func_t (*skyrecom_vm_resolver_t)(uint32_t va);
void          skyrecom_dispatcher_set_vm_resolver(skyrecom_vm_resolver_t resolver);

/* Lookup raw C void(void) bridge pointer for an import/thunk VA (for direct VM->Win32 calls) */
recomp_func_t skyrecom_dispatcher_lookup_raw_bridge(uint32_t va);

/* Lookup AOT function directly from static/dynamic tables (no VM fallback) */
recomp_func_t skyrecom_dispatcher_lookup_aot_only(uint32_t va);

/* Inspect static dispatch table (for .text patch VA -> enclosing function resolution) */
void          skyrecom_dispatcher_get_static_table(const recomp_entry_t** out_table, uint32_t* out_count);

/* Initialization, shutdown, and registration */
int  skyrecom_dispatcher_init(void);
void skyrecom_dispatcher_cleanup(void);
void skyrecom_dispatcher_set_static_table(const recomp_entry_t* table, uint32_t count,
                                          const uint32_t* buckets, uint32_t bucket_base,
                                          uint32_t bucket_shift, uint32_t bucket_count);
int  skyrecom_dispatcher_register_function(uint32_t va, recomp_func_t func);
int  skyrecom_dispatcher_register_aot_function(uint32_t va, recomp_aot_func_t func);
int  skyrecom_dispatcher_register_override(uint32_t va, recomp_func_t func);
int  skyrecom_dispatcher_register_import(uint32_t iat_va, recomp_func_t func);
int  skyrecom_dispatcher_register_import_swift(uint32_t iat_va, recomp_aot_func_t swift_fn, recomp_func_t raw_c_fn);

#if defined(SKYRECOM_SWIFTCALL_ABI)
/* Shared swiftcall->C void(void) bridge adapter (universal ARMv8.0-A, zero RWX) */
__attribute__((swiftcall)) skyrecom_gpr8_t skyrecom_invoke_c_thunk_swift(
    uint32_t l_eax, uint32_t l_ecx, uint32_t l_edx, uint32_t l_ebx,
    uint32_t l_esp, uint32_t l_ebp, uint32_t l_esi, uint32_t l_edi,
    __attribute__((swift_context)) void* c_void_fn);
#endif

/* Telemetry & introspection */
void skyrecom_dispatcher_get_stats(skyrecom_dispatcher_stats_t* out_stats);
void skyrecom_dispatcher_get_recent_lookups(uint32_t* out_callers, uint32_t* out_targets, uint32_t count);
void skyrecom_dispatcher_set_diag_dir(const char* dir);

/* Centralized fail-fast policy hook (M05-C04 / M05-C09) */
typedef enum {
    SKYRECOM_CALL_ICALL    = 1,
    SKYRECOM_CALL_ITAIL    = 2,
    SKYRECOM_CALL_CALLBACK = 3,
    SKYRECOM_CALL_IMPORT   = 4
} skyrecom_call_kind_t;

typedef void (*skyrecom_fatal_handler_t)(uint32_t target_va, uint32_t caller_va, int call_kind, const char* reason);

void skyrecom_set_fatal_handler(skyrecom_fatal_handler_t handler);
void skyrecom_fatal_unresolved_target(uint32_t target_va, uint32_t caller_va, int call_kind, const char* reason);

/* Returns last recorded fatal target VA (0 if none) for diagnostics/tests */
uint32_t skyrecom_get_last_fatal_va(void);
void     skyrecom_reset_fatal_state(void);

/* Optional LLVM PGO profile dump hook (no-op / returns -1 on non-PGO production builds) */
int      skyrecom_pgo_is_active(void);
int      skyrecom_pgo_dump_file(const char* path);

#ifdef __cplusplus
}
#endif

#endif /* SKYRECOM_DISPATCHER_H */
