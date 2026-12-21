#include "skyrecom/dispatcher.h"
#include "skyrecom/are.h"
#include "skyrecom/cpu_context.h"
#include "skyrecom/memory.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#endif

/* ============================================================================
 * Build-time generated static dispatch table (linked from dispatch_table_gen.o
 * in libTESV.so; weak fallback of size 0 for standalone host unit tests).
 * ============================================================================ */
#if defined(__ELF__)
__attribute__((weak)) extern const recomp_entry_t g_skyrecom_static_dispatch_table[];
__attribute__((weak)) extern const uint32_t       g_skyrecom_static_dispatch_count;
__attribute__((weak)) extern const uint32_t       g_skyrecom_bucket_base_va;
__attribute__((weak)) extern const uint32_t       g_skyrecom_bucket_shift;
__attribute__((weak)) extern const uint32_t       g_skyrecom_bucket_count;
__attribute__((weak)) extern const uint32_t       g_skyrecom_dispatch_buckets[];
#else
static const recomp_entry_t g_skyrecom_static_dispatch_table[1] = {{0, NULL}};
static const uint32_t       g_skyrecom_static_dispatch_count = 0u;
static const uint32_t       g_skyrecom_bucket_base_va = 0x00400000u;
static const uint32_t       g_skyrecom_bucket_shift   = 12u;
static const uint32_t       g_skyrecom_bucket_count   = 0u;
static const uint32_t       g_skyrecom_dispatch_buckets[1] = {0u};
#endif

/* Direct O(1) IAT range for TESV.exe: 0x0106B000 .. 0x0106B500 (320 4-byte slots) */
#define SKYRECOM_IAT_BASE   0x0106B000u
#define SKYRECOM_IAT_LIMIT  0x0106B500u
#define SKYRECOM_IAT_SLOTS  ((SKYRECOM_IAT_LIMIT - SKYRECOM_IAT_BASE) >> 2)

#define MAX_DYNAMIC_FUNCS   4096
#define MAX_MANUAL_OVERRIDES 256
#define MAX_EXTRA_IMPORTS    512
#define RECOMP_SENTINEL_RETADDR 0xDEAD0000u

/* Active static table pointers (initialized from generated table or override for tests) */
static const recomp_entry_t* s_static_table        = NULL;
static uint32_t              s_static_count        = 0;
static const uint32_t*       s_buckets             = NULL;
static uint32_t              s_bucket_base         = 0x00400000u;
static uint32_t              s_bucket_shift        = 12u;
static uint32_t              s_bucket_count        = 0;

/* Dynamic registration tables (sorted on insert under lock; lock-free fast skip when empty) */
static recomp_entry_t s_dyn_table[MAX_DYNAMIC_FUNCS];
static uint32_t       s_dyn_count = 0;

static recomp_entry_t s_override_table[MAX_MANUAL_OVERRIDES];
static uint32_t       s_override_count = 0;

/* Fast O(1) direct thunk tables (wrapped for AOT + raw C void(void) mirror for SKYRECOM-PE32-VM) */
static recomp_func_t  s_iat_direct[SKYRECOM_IAT_SLOTS];
static recomp_func_t  s_iat_raw[SKYRECOM_IAT_SLOTS];
static recomp_func_t  s_d3d9_direct[SKYRECOM_D3D9_THUNK_SLOTS];
static recomp_func_t  s_d3d9_raw[SKYRECOM_D3D9_THUNK_SLOTS];
static recomp_func_t  s_skse_direct[SKYRECOM_SKSE_THUNK_SLOTS];
static recomp_func_t  s_skse_raw[SKYRECOM_SKSE_THUNK_SLOTS];
static recomp_func_t  s_win32_direct[SKYRECOM_WIN32_THUNK_SLOTS];
static recomp_func_t  s_win32_raw[SKYRECOM_WIN32_THUNK_SLOTS];
static recomp_func_t  s_unbridged_direct[SKYRECOM_UNBRIDGED_THUNK_SLOTS];
static recomp_func_t  s_unbridged_raw[SKYRECOM_UNBRIDGED_THUNK_SLOTS];
static recomp_entry_t s_extra_imports[MAX_EXTRA_IMPORTS];
static recomp_entry_t s_extra_imports_raw[MAX_EXTRA_IMPORTS];
static uint32_t       s_extra_import_count = 0;
static uint32_t       s_extra_import_raw_count = 0;
static uint32_t       s_extra_import_min_va = 0xFFFFFFFFu;
static uint32_t       s_registered_import_count = 0;
static skyrecom_vm_resolver_t s_vm_resolver = NULL;

/* Diagnostics & fail-fast state (OPT-01: ZERO _Thread_local / ZERO __emutls_get_address!)
 * Lock-free 16,384-entry packed 64-bit direct-mapped cache: (idx << 32) | va.
 * Single aligned 64-bit load on ARM64 -> torn-read-free, 100% read-only once warm,
 * zero cross-core cache-line bouncing, and 100% Unicorn differential harness compatible! */
#define DISPATCH_CACHE_BITS  14u
#define DISPATCH_CACHE_SIZE  (1u << DISPATCH_CACHE_BITS) /* 16384 * 8 B = 128 KiB in L2 */
#define DISPATCH_STAT_SHARDS 32u

typedef struct __attribute__((aligned(64))) {
    uint64_t cache_hits;   /* Counts toward BOTH total_lookups and static_hits */
    uint64_t lookups;      /* Non-cache-hit lookups */
    uint64_t static_hits;  /* Non-cache-hit static hits */
    uint64_t dynamic_hits;
    uint64_t import_hits;
    uint64_t misses;
} dispatch_stat_shard_t;

static uint64_t              s_shared_cache[DISPATCH_CACHE_SIZE];
static dispatch_stat_shard_t s_stat_shards[DISPATCH_STAT_SHARDS];
static uint32_t              s_recent_idx        = 0u;
static uint32_t              s_recent_caller[8]  = {0};
static uint32_t              s_recent_target[8]  = {0};

static inline uint32_t dispatch_hash_va(uint32_t va) {
    return (va * 0x9E3779B1u) >> (32u - DISPATCH_CACHE_BITS);
}

static inline dispatch_stat_shard_t* dispatch_get_shard(const void* stack_probe) {
    uintptr_t sp = (uintptr_t)stack_probe;
    uint32_t idx = (uint32_t)((sp >> 18) ^ (sp >> 24)) & (DISPATCH_STAT_SHARDS - 1u);
    return &s_stat_shards[idx];
}

static inline void dispatch_clear_shared_cache(void) {
    memset(s_shared_cache, 0, sizeof(s_shared_cache));
}

static int      s_oom_captured      = 0;
static uint32_t s_fmt_seen[16]      = {0};
static uint32_t s_fmt_seen_cnt      = 0;
static char     s_diag_dir[512]     = ".";

static uint64_t dispatch_sum_lookups(void) {
    uint64_t sum = 0u;
    for (uint32_t i = 0; i < DISPATCH_STAT_SHARDS; ++i) {
        sum += __atomic_load_n(&s_stat_shards[i].cache_hits, __ATOMIC_RELAXED) +
               __atomic_load_n(&s_stat_shards[i].lookups, __ATOMIC_RELAXED);
    }
    return sum;
}

void skyrecom_dispatcher_set_diag_dir(const char* dir) {
    if (dir && dir[0]) {
        snprintf(s_diag_dir, sizeof(s_diag_dir), "%s", dir);
    }
}

static void capture_p1_diag_sample(uint32_t va) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uint32_t caller = ctx->cur_func;
    if (va == 0x00F53416u && dispatch_sum_lookups() > 6000000u) {
        if (s_fmt_seen_cnt < 16u) {
            const uint32_t* sp = (const uint32_t*)guest_to_host_checked(SKYRECOM_REG_ESP(ctx), 16u, 0);
            if (sp) {
                uint32_t cnt = sp[2];
                uint32_t fmt_va = sp[3];
                uint32_t key = caller ^ (fmt_va * 2654435761u);
                int seen = 0;
                for (uint32_t i = 0; i < s_fmt_seen_cnt; ++i) {
                    if (s_fmt_seen[i] == key) { seen = 1; break; }
                }
                if (!seen) {
                    s_fmt_seen[s_fmt_seen_cnt++] = key;
                    const char* fmt = (const char*)guest_to_host_checked(fmt_va, 1u, 0);
                    char safe_fmt[96] = {0};
                    if (fmt) {
                        size_t j = 0;
                        for (; j < 90 && fmt[j]; ++j) {
                            unsigned char ch = (unsigned char)fmt[j];
                            safe_fmt[j] = (ch >= 0x20 && ch <= 0x7E) ? (char)ch : '.';
                        }
                    }
                    fprintf(stderr, "[DIAG:SNPRINTF #%u] caller=0x%08X cnt=%u fmt=0x%08X '%s' lookups=%llu\n",
                            s_fmt_seen_cnt, caller, cnt, fmt_va, safe_fmt,
                            (unsigned long long)dispatch_sum_lookups());
                }
            }
        }
    } else if (va == 0x00A48C80u && __atomic_exchange_n(&s_oom_captured, 1, __ATOMIC_ACQ_REL) == 0) {
        uint32_t mm_va = 0x01B418B0u;
        const uint32_t* mm = (const uint32_t*)guest_to_host_checked(mm_va, 0x260u, 0);
        uint32_t req_sz = mm ? mm[0x234u >> 2] : 0u;
        uint32_t sba_va = mm ? mm[0x214u >> 2] : 0u;
        uint32_t heap0_va = mm ? mm[0x10u >> 2] : 0u;
        const uint32_t* h0 = heap0_va ? (const uint32_t*)guest_to_host_checked(heap0_va, 0x100u, 0) : NULL;
        const uint32_t* sba = sba_va ? (const uint32_t*)guest_to_host_checked(sba_va, 0x9000u, 0) : NULL;
        uint32_t s_free = 0, s_decomm = 0, s_busy = 0;
        if (sba) {
            for (uint32_t i = 0; i < 4096u; ++i) {
                uint32_t fl = sba[(8u + i * 8u) >> 2];
                if (fl == 0u) s_free++;
                else if (fl == 0x80u) s_decomm++;
                else s_busy++;
            }
        }
        const char* dir = s_diag_dir[0] ? s_diag_dir : ".";
        char jp[576], sp[576], hp[576], mp[576];
        snprintf(jp, sizeof(jp), "%s/oom_snapshot.json", dir);
        snprintf(sp, sizeof(sp), "%s/oom_sba.bin", dir);
        snprintf(hp, sizeof(hp), "%s/oom_heap0.bin", dir);
        snprintf(mp, sizeof(mp), "%s/oom_mm.bin", dir);
        if (sba) { FILE* f = fopen(sp, "wb"); if (f) { fwrite(sba, 1, 0x9000u, f); fclose(f); } }
        if (h0)  { FILE* f = fopen(hp,  "wb"); if (f) { fwrite(h0,  1, 0x100u,  f); fclose(f); } }
        if (mm)  { FILE* f = fopen(mp,  "wb"); if (f) { fwrite(mm,  1, 0x260u,  f); fclose(f); } }
        FILE* jf = fopen(jp, "wb");
        if (jf) {
            fprintf(jf,
                "{\n"
                "  \"target_va\": \"0x00A48C80\",\n"
                "  \"caller_va\": \"0x%08X\",\n"
                "  \"tid\": %u,\n"
                "  \"req_size\": %u,\n"
                "  \"eax\": \"0x%08X\", \"ebx\": \"0x%08X\", \"ecx\": \"0x%08X\", \"edx\": \"0x%08X\",\n"
                "  \"esi\": \"0x%08X\", \"edi\": \"0x%08X\", \"ebp\": \"0x%08X\", \"esp\": \"0x%08X\",\n"
                "  \"sba_va\": \"0x%08X\", \"sba_free\": %u, \"sba_decommit\": %u, \"sba_busy\": %u,\n"
                "  \"sba_pool_base\": \"0x%08X\", \"sba_commit_cur\": %u, \"sba_slot0\": \"0x%08X\",\n"
                "  \"heap0_va\": \"0x%08X\", \"heap0_max\": %u, \"heap0_commit\": %u, \"heap0_used\": %u, \"heap0_base\": \"0x%08X\",\n"
                "  \"mem_committed\": %zu, \"mem_reserved\": %zu,\n"
                "  \"sba_bin\": \"%s\", \"heap0_bin\": \"%s\", \"mm_bin\": \"%s\"\n"
                "}\n",
                caller, ctx->guest_tid, req_sz,
                SKYRECOM_REG_EAX(ctx), SKYRECOM_REG_EBX(ctx), SKYRECOM_REG_ECX(ctx), SKYRECOM_REG_EDX(ctx),
                SKYRECOM_REG_ESI(ctx), SKYRECOM_REG_EDI(ctx), ctx->r_ebp, SKYRECOM_REG_ESP(ctx),
                sba_va, s_free, s_decomm, s_busy,
                sba ? sba[0x8D08u >> 2] : 0u, sba ? sba[0x8D10u >> 2] : 0u, sba ? sba[8u >> 2] : 0u,
                heap0_va, h0 ? h0[0x20u >> 2] : 0u, h0 ? h0[0x28u >> 2] : 0u, h0 ? h0[0x30u >> 2] : 0u, h0 ? h0[0x3Cu >> 2] : 0u,
                skyrecom_memory_get_committed_bytes(), skyrecom_memory_get_reserved_bytes(),
                sp, hp, mp);
            fclose(jf);
        }
        fprintf(stderr,
                "[DIAG:OOM_SNAPSHOT] req=%u sba=0x%08X(free=%u dec=%u busy=%u) heap0=0x%08X(max=%u com=%u used=%u) mem=%zuM/%zuM -> %s\n",
                req_sz, sba_va, s_free, s_decomm, s_busy,
                heap0_va, h0 ? h0[0x20u >> 2] : 0u, h0 ? h0[0x28u >> 2] : 0u, h0 ? h0[0x30u >> 2] : 0u,
                skyrecom_memory_get_committed_bytes() >> 20, skyrecom_memory_get_reserved_bytes() >> 20, jp);
    }
}

static skyrecom_fatal_handler_t s_fatal_handler = NULL;
static volatile uint32_t        s_last_fatal_va = 0;
static volatile int             s_initialized   = 0;

/* Hook pointer declared weakly in PCRecomp recomp_types.h */
extern int (*recomp_is_import)(uint32_t va);
extern int (*recomp_eh_jump_hook)(uint32_t va);

#if defined(_WIN32)
static INIT_ONCE s_lock_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION s_disp_cs;
static BOOL CALLBACK init_disp_cs(PINIT_ONCE o, PVOID p, PVOID* c) {
    (void)o; (void)p; (void)c;
    InitializeCriticalSection(&s_disp_cs);
    return TRUE;
}
static inline void disp_lock(void) {
    InitOnceExecuteOnce(&s_lock_once, init_disp_cs, NULL, NULL);
    EnterCriticalSection(&s_disp_cs);
}
static inline void disp_unlock(void) {
    LeaveCriticalSection(&s_disp_cs);
}
#else
static pthread_mutex_t s_disp_mutex = PTHREAD_MUTEX_INITIALIZER;
static inline void disp_lock(void)   { pthread_mutex_lock(&s_disp_mutex); }
static inline void disp_unlock(void) { pthread_mutex_unlock(&s_disp_mutex); }
#endif

static int default_eh_miss_fail_fast(uint32_t va) {
    /* RECOMP_RETADDR is a legitimate sentinel return address, never a missing target */
    if (va == RECOMP_SENTINEL_RETADDR) {
        return 0;
    }
    skyrecom_fatal_unresolved_target(va, g_cur_func, SKYRECOM_CALL_ICALL,
                                     "Unresolved indirect control-flow target in AOT runtime");
    return 1;
}

static void bind_compiled_static_table(void) {
#if defined(__ELF__)
    if (&g_skyrecom_static_dispatch_count != NULL &&
        &g_skyrecom_static_dispatch_table != NULL &&
        g_skyrecom_static_dispatch_count > 0u) {
        s_static_table = g_skyrecom_static_dispatch_table;
        s_static_count = g_skyrecom_static_dispatch_count;
        if (&g_skyrecom_dispatch_buckets != NULL &&
            &g_skyrecom_bucket_count != NULL &&
            g_skyrecom_bucket_count > 0u) {
            s_buckets      = g_skyrecom_dispatch_buckets;
            s_bucket_base  = g_skyrecom_bucket_base_va;
            s_bucket_shift = g_skyrecom_bucket_shift;
            s_bucket_count = g_skyrecom_bucket_count;
        }
    }
#endif
}

int skyrecom_dispatcher_init(void) {
    disp_lock();
    if (!s_initialized) {
        if (s_static_table == NULL) {
            bind_compiled_static_table();
        }
        /* Wire fast import predicate & fail-fast miss hook for compiled recomp32 objects */
        recomp_is_import = skyrecom_is_import_va;
        recomp_eh_jump_hook = default_eh_miss_fail_fast;
        s_initialized = 1;
    }
    disp_unlock();
    return 0;
}

void skyrecom_dispatcher_cleanup(void) {
    disp_lock();
    s_static_table = NULL;
    s_static_count = 0;
    s_buckets = NULL;
    s_bucket_count = 0;
    s_dyn_count = 0;
    s_override_count = 0;
    memset(s_iat_direct, 0, sizeof(s_iat_direct));
    memset(s_iat_raw, 0, sizeof(s_iat_raw));
    memset(s_d3d9_direct, 0, sizeof(s_d3d9_direct));
    memset(s_d3d9_raw, 0, sizeof(s_d3d9_raw));
    memset(s_skse_direct, 0, sizeof(s_skse_direct));
    memset(s_skse_raw, 0, sizeof(s_skse_raw));
    memset(s_win32_direct, 0, sizeof(s_win32_direct));
    memset(s_win32_raw, 0, sizeof(s_win32_raw));
    memset(s_unbridged_direct, 0, sizeof(s_unbridged_direct));
    memset(s_unbridged_raw, 0, sizeof(s_unbridged_raw));
    s_extra_import_count = 0;
    s_extra_import_raw_count = 0;
    s_extra_import_min_va = 0xFFFFFFFFu;
    s_registered_import_count = 0;
    s_vm_resolver = NULL;
    memset(s_stat_shards, 0, sizeof(s_stat_shards));
    dispatch_clear_shared_cache();
    s_recent_idx = 0u;
    memset(s_recent_caller, 0, sizeof(s_recent_caller));
    memset(s_recent_target, 0, sizeof(s_recent_target));
    s_last_fatal_va = 0;
    s_initialized = 0;
    disp_unlock();
}

void skyrecom_dispatcher_set_static_table(const recomp_entry_t* table, uint32_t count,
                                          const uint32_t* buckets, uint32_t bucket_base,
                                          uint32_t bucket_shift, uint32_t bucket_count) {
    disp_lock();
    dispatch_clear_shared_cache();
    s_static_table = table;
    s_static_count = count;
    s_buckets      = buckets;
    s_bucket_base  = bucket_base;
    s_bucket_shift = bucket_shift;
    s_bucket_count = bucket_count;
    disp_unlock();
}

static int sorted_insert(recomp_entry_t* arr, uint32_t* count, uint32_t max_count, uint32_t va, recomp_func_t func) {
    if (!func || va == 0u || va == RECOMP_SENTINEL_RETADDR) return -1;
    uint32_t lo = 0, hi = *count;
    while (lo < hi) {
        uint32_t mid = lo + ((hi - lo) >> 1);
        if (arr[mid].va == va) {
            arr[mid].func = func;
            return 0;
        }
        if (arr[mid].va < va) lo = mid + 1;
        else hi = mid;
    }
    if (*count >= max_count) return -1;
    if (lo < *count) {
        memmove(&arr[lo + 1], &arr[lo], (*count - lo) * sizeof(recomp_entry_t));
    }
    arr[lo].va = va;
    arr[lo].func = func;
    (*count)++;
    return 0;
}

static inline recomp_func_t sorted_bsearch(const recomp_entry_t* arr, uint32_t lo, uint32_t hi, uint32_t va) {
    while (lo < hi) {
        uint32_t mid = lo + ((hi - lo) >> 1);
        uint32_t mva = arr[mid].va;
        if (mva == va) return arr[mid].func;
        if (mva < va) lo = mid + 1;
        else hi = mid;
    }
    return NULL;
}

static inline int32_t sorted_bsearch_idx(const recomp_entry_t* arr, uint32_t lo, uint32_t hi, uint32_t va) {
    while (lo < hi) {
        uint32_t mid = lo + ((hi - lo) >> 1);
        uint32_t mva = arr[mid].va;
        if (mva == va) return (int32_t)mid;
        if (mva < va) lo = mid + 1;
        else hi = mid;
    }
    return -1;
}

#if defined(SKYRECOM_SWIFTCALL_ABI)
/* ============================================================================
 * Wave 13: Static AOT C-Bridge -> Swiftcall Trampoline Pool (Zero RWX / W^X Safe)
 * Wraps registered C void(void) Win32/D3D9/Audio/Input/SKSE bridges into uniform
 * recomp_aot_func_t (swiftcall w0..w7 -> x0..x3) so RECOMP_ICALL / RECOMP_ITAIL
 * execute 100% uniformly with zero branch checks and zero [x27] GPR traffic!
 * ============================================================================ */
#define SKYRECOM_MAX_C_THUNKS 2048u

static recomp_func_t s_c_thunk_targets[SKYRECOM_MAX_C_THUNKS];
static uint32_t      s_c_thunk_count = 0u;

__attribute__((noinline, swiftcall, visibility("default")))
skyrecom_gpr8_t skyrecom_invoke_c_thunk_swift(
    uint32_t l_eax, uint32_t l_ecx, uint32_t l_edx, uint32_t l_ebx,
    uint32_t l_esp, uint32_t l_ebp, uint32_t l_esi, uint32_t l_edi,
    __attribute__((swift_context)) void* c_void_fn)
{
    /* Wave 14: Always invoked from pinned AOT code where x27 == _cpu!
     * Eliminates mrs TPIDR_EL0 + hash + g_skyrecom_tp_map lookup on every Win32/D3D9/SKSE bridge call! */
    SKYRECOM_CPU_CONTEXT* ctx;
    __asm__("mov %0, x27" : "=r"(ctx));
    ctx->r_eax = l_eax; ctx->r_ecx = l_ecx; ctx->r_edx = l_edx; ctx->r_ebx = l_ebx;
    ctx->r_esp = l_esp; ctx->r_ebp = l_ebp; ctx->r_esi = l_esi; ctx->r_edi = l_edi;
    ((recomp_func_t)c_void_fn)();
    return (skyrecom_gpr8_t){
        ctx->r_eax, ctx->r_ecx, ctx->r_edx, ctx->r_ebx,
        ctx->r_esp, ctx->r_ebp, ctx->r_esi, ctx->r_edi
    };
}

#define DEFINE_C_THUNK_1(n) \
    static __attribute__((swiftcall)) skyrecom_gpr8_t c_thunk_tramp_##n( \
        uint32_t a, uint32_t c, uint32_t d, uint32_t b, \
        uint32_t sp, uint32_t bp, uint32_t si, uint32_t di) { \
        return skyrecom_invoke_c_thunk_swift(a, c, d, b, sp, bp, si, di, (void*)s_c_thunk_targets[n]); \
    }
#define DEFINE_C_THUNK_4(b) \
    DEFINE_C_THUNK_1(b##0) DEFINE_C_THUNK_1(b##1) DEFINE_C_THUNK_1(b##2) DEFINE_C_THUNK_1(b##3)
#define DEFINE_C_THUNK_16(b) \
    DEFINE_C_THUNK_4(b##0) DEFINE_C_THUNK_4(b##1) DEFINE_C_THUNK_4(b##2) DEFINE_C_THUNK_4(b##3)
#define DEFINE_C_THUNK_64(b) \
    DEFINE_C_THUNK_16(b##0) DEFINE_C_THUNK_16(b##1) DEFINE_C_THUNK_16(b##2) DEFINE_C_THUNK_16(b##3)
#define DEFINE_C_THUNK_256(b) \
    DEFINE_C_THUNK_64(b##0) DEFINE_C_THUNK_64(b##1) DEFINE_C_THUNK_64(b##2) DEFINE_C_THUNK_64(b##3)

/* Use decimal base indices 0..1023 via hex-like token pasting? No: 0x000..0x3FF works as BOTH identifier suffix & array index! */
#undef DEFINE_C_THUNK_1
#define DEFINE_C_THUNK_1(hex) \
    static __attribute__((swiftcall)) skyrecom_gpr8_t c_thunk_tramp_##hex( \
        uint32_t a, uint32_t c, uint32_t d, uint32_t b, \
        uint32_t sp, uint32_t bp, uint32_t si, uint32_t di) { \
        return skyrecom_invoke_c_thunk_swift(a, c, d, b, sp, bp, si, di, (void*)s_c_thunk_targets[0x##hex]); \
    }
#define DEFINE_C_THUNK_16H(p) \
    DEFINE_C_THUNK_1(p##0) DEFINE_C_THUNK_1(p##1) DEFINE_C_THUNK_1(p##2) DEFINE_C_THUNK_1(p##3) \
    DEFINE_C_THUNK_1(p##4) DEFINE_C_THUNK_1(p##5) DEFINE_C_THUNK_1(p##6) DEFINE_C_THUNK_1(p##7) \
    DEFINE_C_THUNK_1(p##8) DEFINE_C_THUNK_1(p##9) DEFINE_C_THUNK_1(p##A) DEFINE_C_THUNK_1(p##B) \
    DEFINE_C_THUNK_1(p##C) DEFINE_C_THUNK_1(p##D) DEFINE_C_THUNK_1(p##E) DEFINE_C_THUNK_1(p##F)
#define DEFINE_C_THUNK_256H(p) \
    DEFINE_C_THUNK_16H(p##0) DEFINE_C_THUNK_16H(p##1) DEFINE_C_THUNK_16H(p##2) DEFINE_C_THUNK_16H(p##3) \
    DEFINE_C_THUNK_16H(p##4) DEFINE_C_THUNK_16H(p##5) DEFINE_C_THUNK_16H(p##6) DEFINE_C_THUNK_16H(p##7) \
    DEFINE_C_THUNK_16H(p##8) DEFINE_C_THUNK_16H(p##9) DEFINE_C_THUNK_16H(p##A) DEFINE_C_THUNK_16H(p##B) \
    DEFINE_C_THUNK_16H(p##C) DEFINE_C_THUNK_16H(p##D) DEFINE_C_THUNK_16H(p##E) DEFINE_C_THUNK_16H(p##F)

DEFINE_C_THUNK_256H(0)
DEFINE_C_THUNK_256H(1)
DEFINE_C_THUNK_256H(2)
DEFINE_C_THUNK_256H(3)
DEFINE_C_THUNK_256H(4)
DEFINE_C_THUNK_256H(5)
DEFINE_C_THUNK_256H(6)
DEFINE_C_THUNK_256H(7)

#define REF_C_THUNK_1(hex) c_thunk_tramp_##hex,
#define REF_C_THUNK_16H(p) \
    REF_C_THUNK_1(p##0) REF_C_THUNK_1(p##1) REF_C_THUNK_1(p##2) REF_C_THUNK_1(p##3) \
    REF_C_THUNK_1(p##4) REF_C_THUNK_1(p##5) REF_C_THUNK_1(p##6) REF_C_THUNK_1(p##7) \
    REF_C_THUNK_1(p##8) REF_C_THUNK_1(p##9) REF_C_THUNK_1(p##A) REF_C_THUNK_1(p##B) \
    REF_C_THUNK_1(p##C) REF_C_THUNK_1(p##D) REF_C_THUNK_1(p##E) REF_C_THUNK_1(p##F)
#define REF_C_THUNK_256H(p) \
    REF_C_THUNK_16H(p##0) REF_C_THUNK_16H(p##1) REF_C_THUNK_16H(p##2) REF_C_THUNK_16H(p##3) \
    REF_C_THUNK_16H(p##4) REF_C_THUNK_16H(p##5) REF_C_THUNK_16H(p##6) REF_C_THUNK_16H(p##7) \
    REF_C_THUNK_16H(p##8) REF_C_THUNK_16H(p##9) REF_C_THUNK_16H(p##A) REF_C_THUNK_16H(p##B) \
    REF_C_THUNK_16H(p##C) REF_C_THUNK_16H(p##D) REF_C_THUNK_16H(p##E) REF_C_THUNK_16H(p##F)

static const recomp_aot_func_t k_c_thunk_tramps[SKYRECOM_MAX_C_THUNKS] = {
    REF_C_THUNK_256H(0)
    REF_C_THUNK_256H(1)
    REF_C_THUNK_256H(2)
    REF_C_THUNK_256H(3)
    REF_C_THUNK_256H(4)
    REF_C_THUNK_256H(5)
    REF_C_THUNK_256H(6)
    REF_C_THUNK_256H(7)
};

/* Must be called under disp_lock() */
static recomp_func_t wrap_c_thunk_locked(recomp_func_t c_fn) {
    if (!c_fn) return NULL;
    for (uint32_t i = 0u; i < s_c_thunk_count; ++i) {
        if ((uintptr_t)k_c_thunk_tramps[i] == (uintptr_t)c_fn) return c_fn;
        if (s_c_thunk_targets[i] == c_fn) return (recomp_func_t)k_c_thunk_tramps[i];
    }
    if (s_c_thunk_count >= SKYRECOM_MAX_C_THUNKS) {
        fprintf(stderr, "[SKYRECOM:DISPATCHER] FATAL: C-thunk trampoline pool exhausted (%u)!\n", s_c_thunk_count);
        fflush(stderr);
        abort();
    }
    uint32_t idx = s_c_thunk_count++;
    s_c_thunk_targets[idx] = c_fn;
    return (recomp_func_t)k_c_thunk_tramps[idx];
}
#else
static inline recomp_func_t wrap_c_thunk_locked(recomp_func_t c_fn) { return c_fn; }
#endif

int skyrecom_dispatcher_register_function(uint32_t va, recomp_func_t func) {
    disp_lock();
    recomp_func_t wrapped = wrap_c_thunk_locked(func);
    int rc = sorted_insert(s_dyn_table, &s_dyn_count, MAX_DYNAMIC_FUNCS, va, wrapped);
    disp_unlock();
    return rc;
}

int skyrecom_dispatcher_register_aot_function(uint32_t va, recomp_aot_func_t func) {
    disp_lock();
    int rc = sorted_insert(s_dyn_table, &s_dyn_count, MAX_DYNAMIC_FUNCS, va, (recomp_func_t)func);
    disp_unlock();
    return rc;
}

int skyrecom_dispatcher_register_override(uint32_t va, recomp_func_t func) {
    disp_lock();
    recomp_func_t wrapped = wrap_c_thunk_locked(func);
    int rc = sorted_insert(s_override_table, &s_override_count, MAX_MANUAL_OVERRIDES, va, wrapped);
    disp_unlock();
    return rc;
}

int skyrecom_dispatcher_register_import(uint32_t iat_va, recomp_func_t func) {
    if (!func) return -1;
    recomp_func_t raw_func = func;
    disp_lock();
    func = wrap_c_thunk_locked(raw_func);
    if (iat_va >= SKYRECOM_IAT_BASE && iat_va < SKYRECOM_IAT_LIMIT && ((iat_va & 3u) == 0u)) {
        uint32_t slot = (iat_va - SKYRECOM_IAT_BASE) >> 2;
        if (s_iat_direct[slot] == NULL) s_registered_import_count++;
        s_iat_direct[slot] = func;
        s_iat_raw[slot]    = raw_func;
        disp_unlock();
        return 0;
    }
    if (iat_va >= SKYRECOM_D3D9_THUNK_BASE && iat_va < SKYRECOM_D3D9_THUNK_LIMIT && ((iat_va & 3u) == 0u)) {
        uint32_t slot = (iat_va - SKYRECOM_D3D9_THUNK_BASE) >> 2;
        if (s_d3d9_direct[slot] == NULL) s_registered_import_count++;
        s_d3d9_direct[slot] = func;
        s_d3d9_raw[slot]    = raw_func;
        disp_unlock();
        return 0;
    }
    if (iat_va >= SKYRECOM_SKSE_THUNK_BASE && iat_va < SKYRECOM_SKSE_THUNK_LIMIT && ((iat_va & 3u) == 0u)) {
        uint32_t slot = (iat_va - SKYRECOM_SKSE_THUNK_BASE) >> 2;
        if (s_skse_direct[slot] == NULL) s_registered_import_count++;
        s_skse_direct[slot] = func;
        s_skse_raw[slot]    = raw_func;
        disp_unlock();
        return 0;
    }
    if (iat_va >= SKYRECOM_WIN32_THUNK_BASE && iat_va < SKYRECOM_WIN32_THUNK_LIMIT && ((iat_va & 3u) == 0u)) {
        uint32_t slot = (iat_va - SKYRECOM_WIN32_THUNK_BASE) >> 2;
        if (s_win32_direct[slot] == NULL) s_registered_import_count++;
        s_win32_direct[slot] = func;
        s_win32_raw[slot]    = raw_func;
        disp_unlock();
        return 0;
    }
    if (iat_va >= SKYRECOM_UNBRIDGED_THUNK_BASE && iat_va < SKYRECOM_UNBRIDGED_THUNK_LIMIT && ((iat_va & 3u) == 0u)) {
        uint32_t slot = (iat_va - SKYRECOM_UNBRIDGED_THUNK_BASE) >> 2;
        if (s_unbridged_direct[slot] == NULL) s_registered_import_count++;
        s_unbridged_direct[slot] = func;
        s_unbridged_raw[slot]    = raw_func;
        disp_unlock();
        return 0;
    }
    uint32_t prev = s_extra_import_count;
    int rc = sorted_insert(s_extra_imports, &s_extra_import_count, MAX_EXTRA_IMPORTS, iat_va, func);
    if (rc == 0) {
        sorted_insert(s_extra_imports_raw, &s_extra_import_raw_count, MAX_EXTRA_IMPORTS, iat_va, raw_func);
        if (iat_va < s_extra_import_min_va) {
            s_extra_import_min_va = iat_va;
        }
        if (s_extra_import_count > prev) {
            s_registered_import_count++;
        }
    }
    disp_unlock();
    return rc;
}

int skyrecom_dispatcher_register_import_swift(uint32_t iat_va, recomp_aot_func_t swift_fn, recomp_func_t raw_c_fn) {
#if defined(SKYRECOM_SWIFTCALL_ABI)
    if (!swift_fn || !raw_c_fn) return -1;
    recomp_func_t direct_fn = (recomp_func_t)swift_fn;
    disp_lock();
    if (iat_va >= SKYRECOM_IAT_BASE && iat_va < SKYRECOM_IAT_LIMIT && ((iat_va & 3u) == 0u)) {
        uint32_t slot = (iat_va - SKYRECOM_IAT_BASE) >> 2;
        if (s_iat_direct[slot] == NULL) s_registered_import_count++;
        s_iat_direct[slot] = direct_fn;
        s_iat_raw[slot]    = raw_c_fn;
        disp_unlock();
        return 0;
    }
    if (iat_va >= SKYRECOM_D3D9_THUNK_BASE && iat_va < SKYRECOM_D3D9_THUNK_LIMIT && ((iat_va & 3u) == 0u)) {
        uint32_t slot = (iat_va - SKYRECOM_D3D9_THUNK_BASE) >> 2;
        if (s_d3d9_direct[slot] == NULL) s_registered_import_count++;
        s_d3d9_direct[slot] = direct_fn;
        s_d3d9_raw[slot]    = raw_c_fn;
        disp_unlock();
        return 0;
    }
    if (iat_va >= SKYRECOM_SKSE_THUNK_BASE && iat_va < SKYRECOM_SKSE_THUNK_LIMIT && ((iat_va & 3u) == 0u)) {
        uint32_t slot = (iat_va - SKYRECOM_SKSE_THUNK_BASE) >> 2;
        if (s_skse_direct[slot] == NULL) s_registered_import_count++;
        s_skse_direct[slot] = direct_fn;
        s_skse_raw[slot]    = raw_c_fn;
        disp_unlock();
        return 0;
    }
    if (iat_va >= SKYRECOM_WIN32_THUNK_BASE && iat_va < SKYRECOM_WIN32_THUNK_LIMIT && ((iat_va & 3u) == 0u)) {
        uint32_t slot = (iat_va - SKYRECOM_WIN32_THUNK_BASE) >> 2;
        if (s_win32_direct[slot] == NULL) s_registered_import_count++;
        s_win32_direct[slot] = direct_fn;
        s_win32_raw[slot]    = raw_c_fn;
        disp_unlock();
        return 0;
    }
    uint32_t prev = s_extra_import_count;
    int rc = sorted_insert(s_extra_imports, &s_extra_import_count, MAX_EXTRA_IMPORTS, iat_va, direct_fn);
    if (rc == 0) {
        sorted_insert(s_extra_imports_raw, &s_extra_import_raw_count, MAX_EXTRA_IMPORTS, iat_va, raw_c_fn);
        if (iat_va < s_extra_import_min_va) s_extra_import_min_va = iat_va;
        if (s_extra_import_count > prev) s_registered_import_count++;
    }
    disp_unlock();
    return rc;
#else
    (void)swift_fn;
    return skyrecom_dispatcher_register_import(iat_va, raw_c_fn);
#endif
}

void skyrecom_dispatcher_set_vm_resolver(skyrecom_vm_resolver_t resolver) {
    __atomic_store_n(&s_vm_resolver, resolver, __ATOMIC_RELEASE);
}

recomp_func_t skyrecom_dispatcher_lookup_raw_bridge(uint32_t va) {
    if (va == 0u || va == RECOMP_SENTINEL_RETADDR) return NULL;
    if ((va & 3u) == 0u) {
        if (va >= SKYRECOM_IAT_BASE && va < SKYRECOM_IAT_LIMIT) {
            return s_iat_raw[(va - SKYRECOM_IAT_BASE) >> 2];
        }
        if (va >= SKYRECOM_D3D9_THUNK_BASE && va < SKYRECOM_D3D9_THUNK_LIMIT) {
            return s_d3d9_raw[(va - SKYRECOM_D3D9_THUNK_BASE) >> 2];
        }
        if (va >= SKYRECOM_SKSE_THUNK_BASE && va < SKYRECOM_SKSE_THUNK_LIMIT) {
            return s_skse_raw[(va - SKYRECOM_SKSE_THUNK_BASE) >> 2];
        }
        if (va >= SKYRECOM_WIN32_THUNK_BASE && va < SKYRECOM_WIN32_THUNK_LIMIT) {
            return s_win32_raw[(va - SKYRECOM_WIN32_THUNK_BASE) >> 2];
        }
        if (va >= SKYRECOM_UNBRIDGED_THUNK_BASE && va < SKYRECOM_UNBRIDGED_THUNK_LIMIT) {
            return s_unbridged_raw[(va - SKYRECOM_UNBRIDGED_THUNK_BASE) >> 2];
        }
    }
    if (__builtin_expect(s_extra_import_raw_count > 0u, 0)) {
        disp_lock();
        recomp_func_t fn = sorted_bsearch(s_extra_imports_raw, 0, s_extra_import_raw_count, va);
        disp_unlock();
        return fn;
    }
    return NULL;
}

recomp_func_t skyrecom_dispatcher_lookup_aot_only(uint32_t va) {
    return recomp_lookup(va);
}

void skyrecom_dispatcher_get_static_table(const recomp_entry_t** out_table, uint32_t* out_count) {
    if (!s_initialized && s_static_table == NULL) {
        skyrecom_dispatcher_init();
    }
    if (out_table) *out_table = s_static_table;
    if (out_count) *out_count = s_static_count;
}

int skyrecom_is_import_va(uint32_t va) {
    /* Fast path: >99% of calls are guest .text VAs below the PE IAT base */
    if (__builtin_expect(va < SKYRECOM_IAT_BASE && s_extra_import_count == 0u, 1)) {
        return 0;
    }
    if (va >= SKYRECOM_IAT_BASE && va < SKYRECOM_IAT_LIMIT && ((va & 3u) == 0u)) {
        return 1;
    }
    if (va >= SKYRECOM_D3D9_THUNK_BASE && va < SKYRECOM_D3D9_THUNK_LIMIT && ((va & 3u) == 0u)) {
        uint32_t slot = (va - SKYRECOM_D3D9_THUNK_BASE) >> 2;
        if (s_d3d9_direct[slot] != NULL) {
            return 1;
        }
    }
    if (va >= SKYRECOM_SKSE_THUNK_BASE && va < SKYRECOM_SKSE_THUNK_LIMIT && ((va & 3u) == 0u)) {
        uint32_t slot = (va - SKYRECOM_SKSE_THUNK_BASE) >> 2;
        if (s_skse_direct[slot] != NULL) {
            return 1;
        }
    }
    if (va >= SKYRECOM_WIN32_THUNK_BASE && va < SKYRECOM_WIN32_THUNK_LIMIT && ((va & 3u) == 0u)) {
        uint32_t slot = (va - SKYRECOM_WIN32_THUNK_BASE) >> 2;
        if (s_win32_direct[slot] != NULL) {
            return 1;
        }
    }
    if (va >= SKYRECOM_UNBRIDGED_THUNK_BASE && va < SKYRECOM_UNBRIDGED_THUNK_LIMIT && ((va & 3u) == 0u)) {
        uint32_t slot = (va - SKYRECOM_UNBRIDGED_THUNK_BASE) >> 2;
        if (s_unbridged_direct[slot] != NULL) {
            return 1;
        }
    }
    if (__builtin_expect(s_extra_import_count > 0u, 0)) {
        if (sorted_bsearch(s_extra_imports, 0, s_extra_import_count, va) != NULL) {
            return 1;
        }
    }
    return 0;
}

recomp_func_t recomp_lookup_manual(uint32_t va) {
    if (__builtin_expect(s_override_count == 0u, 1)) return NULL;
    if (va == 0u || va == RECOMP_SENTINEL_RETADDR) return NULL;
    disp_lock();
    recomp_func_t fn = sorted_bsearch(s_override_table, 0, s_override_count, va);
    disp_unlock();
    return fn;
}

recomp_func_t recomp_lookup(uint32_t va) {
    /* Sentinel return address and NULL are never valid guest functions */
    if (__builtin_expect(va == 0u || va == RECOMP_SENTINEL_RETADDR, 0)) {
        return NULL;
    }

    /* Fast path: lock-free 16,384-entry packed 64-bit shared direct-mapped cache.
       Single 64-bit aligned load: zero _Thread_local, zero __emutls_get_address, zero locks! */
    const recomp_entry_t* tbl = s_static_table;
    uint32_t cnt = s_static_count;
    uint32_t h = dispatch_hash_va(va);
    if (__builtin_expect(tbl != NULL && cnt > 0u, 1)) {
        uint64_t entry = __atomic_load_n(&s_shared_cache[h], __ATOMIC_RELAXED);
        if (__builtin_expect((uint32_t)entry == va, 1)) {
            uint32_t idx = (uint32_t)(entry >> 32);
            if (__builtin_expect(idx < cnt, 1)) {
                recomp_func_t fn = tbl[idx].func;
                __atomic_fetch_add(&dispatch_get_shard(&va)->cache_hits, 1u, __ATOMIC_RELAXED);
                return fn;
            }
        }
    }

    /* Lazy bind static generated table if caller bypassed skyrecom_dispatcher_init() */
    if (__builtin_expect(tbl == NULL && !s_initialized, 0)) {
        skyrecom_dispatcher_init();
        tbl = s_static_table;
        cnt = s_static_count;
    }

    dispatch_stat_shard_t* sh = dispatch_get_shard(&va);
    __atomic_fetch_add(&sh->lookups, 1u, __ATOMIC_RELAXED);
    uint32_t ri = __atomic_fetch_add(&s_recent_idx, 1u, __ATOMIC_RELAXED) & 7u;
    __atomic_store_n(&s_recent_caller[ri], skyrecom_cpu_ctx()->cur_func, __ATOMIC_RELAXED);
    __atomic_store_n(&s_recent_target[ri], va, __ATOMIC_RELAXED);
    if (__builtin_expect(va == 0x00F53416u || va == 0x00A48C80u, 0)) {
        capture_p1_diag_sample(va);
    }

    /* 1. Lock-free 4 KiB bucket-indexed binary search over immutable static table */
    if (__builtin_expect(tbl != NULL && cnt > 0u, 1)) {
        uint32_t lo = 0u, hi = cnt;
        if (s_buckets != NULL && s_bucket_count > 0u && va >= s_bucket_base) {
            uint32_t b = (va - s_bucket_base) >> s_bucket_shift;
            if (b < s_bucket_count) {
                lo = s_buckets[b];
                hi = s_buckets[b + 1];
            } else {
                lo = s_buckets[s_bucket_count];
            }
        }
        int32_t idx = sorted_bsearch_idx(tbl, lo, hi, va);
        if (__builtin_expect(idx >= 0, 1)) {
            uint64_t packed = ((uint64_t)(uint32_t)idx << 32) | (uint64_t)va;
            __atomic_store_n(&s_shared_cache[h], packed, __ATOMIC_RELAXED);
            __atomic_fetch_add(&sh->static_hits, 1u, __ATOMIC_RELAXED);
            return tbl[idx].func;
        }
    }

    /* 2. Dynamic registration table (callbacks, alternate entries, test functions) */
    if (__builtin_expect(__atomic_load_n(&s_dyn_count, __ATOMIC_ACQUIRE) > 0u, 0)) {
        disp_lock();
        recomp_func_t fn = sorted_bsearch(s_dyn_table, 0, s_dyn_count, va);
        disp_unlock();
        if (fn != NULL) {
            __atomic_fetch_add(&sh->dynamic_hits, 1u, __ATOMIC_RELAXED);
            return fn;
        }
    }

    __atomic_fetch_add(&sh->misses, 1u, __ATOMIC_RELAXED);
    return NULL;
}

recomp_func_t recomp_lookup_import(uint32_t va) {
    if (__builtin_expect(va == 0u || va == RECOMP_SENTINEL_RETADDR, 0)) {
        return NULL;
    }

    if (va >= SKYRECOM_IAT_BASE && va < SKYRECOM_IAT_LIMIT && ((va & 3u) == 0u)) {
        uint32_t slot = (va - SKYRECOM_IAT_BASE) >> 2;
        recomp_func_t fn = s_iat_direct[slot];
        if (__builtin_expect(fn != NULL, 1)) {
            __atomic_fetch_add(&dispatch_get_shard(&va)->import_hits, 1u, __ATOMIC_RELAXED);
            return fn;
        }
        return NULL;
    }

    if (va >= SKYRECOM_D3D9_THUNK_BASE && va < SKYRECOM_D3D9_THUNK_LIMIT && ((va & 3u) == 0u)) {
        uint32_t slot = (va - SKYRECOM_D3D9_THUNK_BASE) >> 2;
        recomp_func_t fn = s_d3d9_direct[slot];
        if (__builtin_expect(fn != NULL, 1)) {
            __atomic_fetch_add(&dispatch_get_shard(&va)->import_hits, 1u, __ATOMIC_RELAXED);
            return fn;
        }
        return NULL;
    }
    if (va >= SKYRECOM_SKSE_THUNK_BASE && va < SKYRECOM_SKSE_THUNK_LIMIT && ((va & 3u) == 0u)) {
        uint32_t slot = (va - SKYRECOM_SKSE_THUNK_BASE) >> 2;
        recomp_func_t fn = s_skse_direct[slot];
        if (__builtin_expect(fn != NULL, 1)) {
            __atomic_fetch_add(&dispatch_get_shard(&va)->import_hits, 1u, __ATOMIC_RELAXED);
            return fn;
        }
        return NULL;
    }
    if (va >= SKYRECOM_WIN32_THUNK_BASE && va < SKYRECOM_WIN32_THUNK_LIMIT && ((va & 3u) == 0u)) {
        uint32_t slot = (va - SKYRECOM_WIN32_THUNK_BASE) >> 2;
        recomp_func_t fn = s_win32_direct[slot];
        if (__builtin_expect(fn != NULL, 1)) {
            __atomic_fetch_add(&dispatch_get_shard(&va)->import_hits, 1u, __ATOMIC_RELAXED);
            return fn;
        }
        return NULL;
    }
    if (va >= SKYRECOM_UNBRIDGED_THUNK_BASE && va < SKYRECOM_UNBRIDGED_THUNK_LIMIT && ((va & 3u) == 0u)) {
        uint32_t slot = (va - SKYRECOM_UNBRIDGED_THUNK_BASE) >> 2;
        recomp_func_t fn = s_unbridged_direct[slot];
        if (__builtin_expect(fn != NULL, 1)) {
            __atomic_fetch_add(&dispatch_get_shard(&va)->import_hits, 1u, __ATOMIC_RELAXED);
            return fn;
        }
        return NULL;
    }

    if (__builtin_expect(s_extra_import_count > 0u, 0)) {
        disp_lock();
        recomp_func_t fn = sorted_bsearch(s_extra_imports, 0, s_extra_import_count, va);
        disp_unlock();
        if (fn != NULL) {
            __atomic_fetch_add(&dispatch_get_shard(&va)->import_hits, 1u, __ATOMIC_RELAXED);
            return fn;
        }
    }
    return NULL;
}

/* OPT-02: Unified single-call resolver replacing 3-4 sequential calls per RECOMP_ICALL/ITAIL.
 * Zero _Thread_local, zero __emutls_get_address, zero LL/SC atomic stall on cache hit,
 * 100% compatible with Unicorn differential harness & dynamic overrides/imports. */
recomp_func_t skyrecom_resolve_fast(uint32_t va) {
    if (__builtin_expect(va == 0u || va == RECOMP_SENTINEL_RETADDR, 0)) {
        return NULL;
    }

    /* 1. Fastest path (>98% of Skyrim icalls): guest .text virtual calls with no overrides */
    if (__builtin_expect(va < SKYRECOM_IAT_BASE && s_override_count == 0u && va < s_extra_import_min_va, 1)) {
        const recomp_entry_t* tbl = s_static_table;
        uint32_t cnt = s_static_count;
        uint32_t h = dispatch_hash_va(va);
        if (__builtin_expect(tbl != NULL && cnt > 0u, 1)) {
            uint64_t entry = __atomic_load_n(&s_shared_cache[h], __ATOMIC_RELAXED);
            if (__builtin_expect((uint32_t)entry == va, 1)) {
                uint32_t idx = (uint32_t)(entry >> 32);
                if (__builtin_expect(idx < cnt, 1)) {
                    return tbl[idx].func;
                }
            }
        }
        recomp_func_t fn = recomp_lookup(va);
        if (__builtin_expect(fn != NULL, 1)) return fn;
        skyrecom_vm_resolver_t vmr = __atomic_load_n(&s_vm_resolver, __ATOMIC_ACQUIRE);
        return vmr ? vmr(va) : NULL;
    }

    /* 2. O(1) PE IAT & D3D9 COM thunk direct paths (fall through on NULL for dynamic COM/XAudio2 thunks!) */
    if (va >= SKYRECOM_IAT_BASE && va < SKYRECOM_IAT_LIMIT && ((va & 3u) == 0u)) {
        uint32_t slot = (va - SKYRECOM_IAT_BASE) >> 2;
        recomp_func_t fn = s_iat_direct[slot];
        if (__builtin_expect(fn != NULL, 1)) {
            return fn;
        }
    }
    if (va >= SKYRECOM_D3D9_THUNK_BASE && va < SKYRECOM_D3D9_THUNK_LIMIT && ((va & 3u) == 0u)) {
        uint32_t slot = (va - SKYRECOM_D3D9_THUNK_BASE) >> 2;
        recomp_func_t fn = s_d3d9_direct[slot];
        if (__builtin_expect(fn != NULL, 1)) {
            dispatch_get_shard(&va)->import_hits++;
            return fn;
        }
    }
    if (va >= SKYRECOM_SKSE_THUNK_BASE && va < SKYRECOM_SKSE_THUNK_LIMIT && ((va & 3u) == 0u)) {
        uint32_t slot = (va - SKYRECOM_SKSE_THUNK_BASE) >> 2;
        recomp_func_t fn = s_skse_direct[slot];
        if (__builtin_expect(fn != NULL, 1)) {
            dispatch_get_shard(&va)->import_hits++;
            return fn;
        }
    }
    if (va >= SKYRECOM_WIN32_THUNK_BASE && va < SKYRECOM_WIN32_THUNK_LIMIT && ((va & 3u) == 0u)) {
        uint32_t slot = (va - SKYRECOM_WIN32_THUNK_BASE) >> 2;
        recomp_func_t fn = s_win32_direct[slot];
        if (__builtin_expect(fn != NULL, 1)) {
            dispatch_get_shard(&va)->import_hits++;
            return fn;
        }
    }
    if (va >= SKYRECOM_UNBRIDGED_THUNK_BASE && va < SKYRECOM_UNBRIDGED_THUNK_LIMIT && ((va & 3u) == 0u)) {
        uint32_t slot = (va - SKYRECOM_UNBRIDGED_THUNK_BASE) >> 2;
        recomp_func_t fn = s_unbridged_direct[slot];
        if (__builtin_expect(fn != NULL, 1)) {
            dispatch_get_shard(&va)->import_hits++;
            return fn;
        }
    }

    /* 3. General fallback: extra imports -> manual overrides -> static/dynamic table -> optional x86-32 VM */
    if (__builtin_expect(s_extra_import_count > 0u, 0)) {
        recomp_func_t imp = recomp_lookup_import(va);
        if (imp) return imp;
    }
    if (__builtin_expect(s_override_count > 0u, 0)) {
        recomp_func_t ovr = recomp_lookup_manual(va);
        if (ovr) return ovr;
    }
    recomp_func_t fn = recomp_lookup(va);
    if (fn) return fn;
    skyrecom_vm_resolver_t vmr = __atomic_load_n(&s_vm_resolver, __ATOMIC_ACQUIRE);
    if (__builtin_expect(vmr != NULL, 0)) {
        return vmr(va);
    }
    return NULL;
}

void skyrecom_dispatcher_get_stats(skyrecom_dispatcher_stats_t* out_stats) {
    if (!out_stats) return;
    memset(out_stats, 0, sizeof(*out_stats));
    out_stats->static_func_count     = s_static_count;
    out_stats->dynamic_func_count    = s_dyn_count;
    out_stats->manual_override_count = s_override_count;
    out_stats->import_count          = s_registered_import_count;
    out_stats->static_table_bytes    = (size_t)s_static_count * sizeof(recomp_entry_t);
    out_stats->bucket_index_bytes    = s_bucket_count ? ((size_t)(s_bucket_count + 1) * sizeof(uint32_t)) : 0;

    uint64_t lookups = 0u, sh = 0u, dh = 0u, ih = 0u, ms = 0u;
    for (uint32_t i = 0; i < DISPATCH_STAT_SHARDS; ++i) {
        uint64_t ch = __atomic_load_n(&s_stat_shards[i].cache_hits, __ATOMIC_RELAXED);
        lookups += ch + __atomic_load_n(&s_stat_shards[i].lookups, __ATOMIC_RELAXED);
        sh      += ch + __atomic_load_n(&s_stat_shards[i].static_hits, __ATOMIC_RELAXED);
        dh      += __atomic_load_n(&s_stat_shards[i].dynamic_hits, __ATOMIC_RELAXED);
        ih      += __atomic_load_n(&s_stat_shards[i].import_hits, __ATOMIC_RELAXED);
        ms      += __atomic_load_n(&s_stat_shards[i].misses, __ATOMIC_RELAXED);
    }
    out_stats->total_lookups = lookups;
    out_stats->static_hits   = sh;
    out_stats->dynamic_hits  = dh;
    out_stats->import_hits   = ih;
    out_stats->misses        = ms;
}

void skyrecom_dispatcher_get_recent_lookups(uint32_t* out_callers, uint32_t* out_targets, uint32_t count) {
    uint32_t cur = __atomic_load_n(&s_recent_idx, __ATOMIC_RELAXED);
    if (count > 8u) count = 8u;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t slot = (cur - 1u - i) & 7u;
        if (out_callers) out_callers[i] = __atomic_load_n(&s_recent_caller[slot], __ATOMIC_RELAXED);
        if (out_targets) out_targets[i] = __atomic_load_n(&s_recent_target[slot], __ATOMIC_RELAXED);
    }
}

void skyrecom_set_fatal_handler(skyrecom_fatal_handler_t handler) {
    s_fatal_handler = handler;
}

uint32_t skyrecom_get_last_fatal_va(void) {
    return s_last_fatal_va;
}

void skyrecom_reset_fatal_state(void) {
    s_last_fatal_va = 0;
}

static volatile int s_fatal_do_abort = 1;

static __attribute__((noinline)) void skyrecom_invoke_abort(void) {
    if (s_fatal_do_abort) {
        abort();
    }
}

void skyrecom_fatal_unresolved_target(uint32_t target_va, uint32_t caller_va, int call_kind, const char* reason) {
    s_last_fatal_va = target_va;

    /* Capture full ARE diagnostic snapshot before halting */
    ARE_CAPTURED_STATE snap;
    skyrecom_are_capture(target_va, caller_va, call_kind, &snap);

    fprintf(stderr,
            "\n[SKYRECOM:FATAL] Unresolved target VA=0x%08X from caller=0x%08X kind=%d class=%s (%s)\n"
            "  EAX=0x%08X EBX=0x%08X ECX=0x%08X EDX=0x%08X\n"
            "  ESI=0x%08X EDI=0x%08X EBP=0x%08X ESP=0x%08X TID=%u\n",
            target_va, snap.caller_va, call_kind,
            skyrecom_are_class_to_string(snap.classification),
            reason ? reason : "unresolved",
            snap.eax, snap.ebx, snap.ecx, snap.edx,
            snap.esi, snap.edi, snap.ebp, snap.esp, snap.thread_id);
    fflush(stderr);

    if (s_fatal_handler) {
        s_fatal_handler(target_va, snap.caller_va, call_kind, reason);
        return;
    }

    /* Production fail-fast: never simulate success or return EAX=0 */
    skyrecom_invoke_abort();
    for (;;) {
        __asm__ __volatile__("" ::: "memory");
    }
}

#if !defined(_WIN32)
__attribute__((weak)) extern void __llvm_profile_set_filename(const char* name);
__attribute__((weak)) extern int  __llvm_profile_write_file(void);

__attribute__((visibility("default")))
int skyrecom_pgo_is_active(void) {
    return (__llvm_profile_set_filename != NULL && __llvm_profile_write_file != NULL) ? 1 : 0;
}

__attribute__((visibility("default")))
int skyrecom_pgo_dump_file(const char* path) {
    if (!__llvm_profile_set_filename || !__llvm_profile_write_file || !path || !path[0]) {
        return -1;
    }
    char tmp[768];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    __llvm_profile_set_filename(tmp);
    int rc = __llvm_profile_write_file();
    if (rc == 0) {
        rename(tmp, path);
    }
    return rc;
}
#else
int skyrecom_pgo_is_active(void) { return 0; }
int skyrecom_pgo_dump_file(const char* path) { (void)path; return -1; }
#endif
