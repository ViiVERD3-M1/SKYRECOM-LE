#define SKYRECOM_CPU_STATE_IMPL
#include "skyrecom/cpu_context.h"
#include "skyrecom/dispatcher.h"
#include "skyrecom/memory.h"
#include <string.h>

/* Canonical Main-Thread (and Unicorn single-thread harness) CPU context */
SKYRECOM_CPU_CONTEXT g_main_cpu_ctx = {
    .seg_cs = 0x23u,
    .seg_ds = 0x2Bu,
    .seg_es = 0x2Bu,
    .seg_fs = 0x53u,
    .seg_gs = 0x2Bu,
    .seg_ss = 0x2Bu,
    .fpu_cw = 0x037Fu,
    .mxcsr  = 0x1F80u
};

/* Global multithreading mode flag: 0 = single-thread fast path, 1 = per-thread _Thread_local contexts */
volatile uint32_t g_skyrecom_mt_active = 0u;

/* Active guest thread CPU contexts counter */
static volatile uint32_t s_active_ctx_count = 1u;

/* Per-OS-thread context pointer (isolated across threads, zero global s_cpu_lock!)
 * OPT-01: On AArch64 Android API 28, _Thread_local compiles to __emutls_get_address()
 * (pthread_getspecific + heap array lookup on EVERY AOT function entry!).
 * Use TPIDR_EL0 as a 1-cycle unique thread key into a 128-slot lock-free L1 table (2 KiB). */
#if defined(__aarch64__) && !defined(_WIN32)
__attribute__((visibility("hidden"))) skyrecom_tp_slot_t g_skyrecom_tp_map[SKYRECOM_TP_MAP_SIZE];
static volatile int s_tp_lock = 0;

static inline uintptr_t read_tpidr_el0(void) {
    uintptr_t tp;
    __asm__("mrs %0, tpidr_el0" : "=r"(tp));
    return tp;
}

static inline uint32_t tp_hash(uintptr_t tp) {
    return (uint32_t)((tp >> 12) ^ (tp >> 20) ^ (tp >> 28)) & SKYRECOM_TP_MAP_MASK;
}

static inline void tp_map_lock(void) {
    while (__atomic_exchange_n(&s_tp_lock, 1, __ATOMIC_ACQUIRE) != 0) {
        __asm__ __volatile__("yield" ::: "memory");
    }
}
static inline void tp_map_unlock(void) {
    __atomic_store_n(&s_tp_lock, 0, __ATOMIC_RELEASE);
}

static void tp_map_set_current(SKYRECOM_CPU_CONTEXT* ctx) {
    uintptr_t tp = read_tpidr_el0();
    if (__builtin_expect(tp == 0u, 0)) return;
    uint32_t h = tp_hash(tp);
    tp_map_lock();
    if (ctx == NULL) {
        for (uint32_t i = 0; i < SKYRECOM_TP_MAP_SIZE; ++i) {
            uint32_t pos = (h + i) & SKYRECOM_TP_MAP_MASK;
            if (g_skyrecom_tp_map[pos].tp_key == tp) {
                __atomic_store_n(&g_skyrecom_tp_map[pos].tp_key, 0u, __ATOMIC_RELEASE);
                __atomic_store_n(&g_skyrecom_tp_map[pos].ctx, (SKYRECOM_CPU_CONTEXT*)NULL, __ATOMIC_RELEASE);
                break;
            }
        }
    } else {
        int free_pos = -1;
        for (uint32_t i = 0; i < SKYRECOM_TP_MAP_SIZE; ++i) {
            uint32_t pos = (h + i) & SKYRECOM_TP_MAP_MASK;
            if (g_skyrecom_tp_map[pos].tp_key == tp) {
                __atomic_store_n(&g_skyrecom_tp_map[pos].ctx, ctx, __ATOMIC_RELEASE);
                tp_map_unlock();
                return;
            }
            if (free_pos < 0 && g_skyrecom_tp_map[pos].tp_key == 0u) {
                free_pos = (int)pos;
            }
        }
        if (free_pos >= 0) {
            __atomic_store_n(&g_skyrecom_tp_map[free_pos].ctx, ctx, __ATOMIC_RELEASE);
            __atomic_store_n(&g_skyrecom_tp_map[free_pos].tp_key, tp, __ATOMIC_RELEASE);
        }
    }
    tp_map_unlock();
}

static inline SKYRECOM_CPU_CONTEXT* tp_map_get_current(void) {
    uintptr_t tp = read_tpidr_el0();
    if (__builtin_expect(tp == 0u, 0)) return NULL;
    uint32_t h = tp_hash(tp);
    if (__builtin_expect(__atomic_load_n(&g_skyrecom_tp_map[h].tp_key, __ATOMIC_RELAXED) == tp, 1)) {
        return __atomic_load_n(&g_skyrecom_tp_map[h].ctx, __ATOMIC_RELAXED);
    }
    for (uint32_t i = 1; i < SKYRECOM_TP_MAP_SIZE; ++i) {
        uint32_t pos = (h + i) & SKYRECOM_TP_MAP_MASK;
        if (__atomic_load_n(&g_skyrecom_tp_map[pos].tp_key, __ATOMIC_RELAXED) == tp) {
            return __atomic_load_n(&g_skyrecom_tp_map[pos].ctx, __ATOMIC_RELAXED);
        }
    }
    return NULL;
}
#else
static _Thread_local SKYRECOM_CPU_CONTEXT* t_cpu_ctx = NULL;
#endif

/* Introspection metadata exported in .rodata/.symtab for Guardian & Astra regressions */
const uint32_t g_skyrecom_icall_trace_bytes = (uint32_t)sizeof(((SKYRECOM_CPU_CONTEXT*)0)->icall_trace);
const uint32_t g_skyrecom_enter_trace_bytes = (uint32_t)sizeof(((SKYRECOM_CPU_CONTEXT*)0)->enter_trace);

/* Process-wide read-mostly PCRecomp runtime hooks & CPUID masks (selectany/weak) */
#if defined(_MSC_VER)
#define SKYRECOM_SELECTANY __declspec(selectany)
#else
#define SKYRECOM_SELECTANY __attribute__((weak))
#endif
SKYRECOM_SELECTANY int  (*recomp_is_import)(uint32_t va) = NULL;
SKYRECOM_SELECTANY int  (*recomp_eh_jump_hook)(uint32_t va) = NULL;
SKYRECOM_SELECTANY void (*recomp_trap_hook)(uint32_t code, uint32_t va) = NULL;
SKYRECOM_SELECTANY void (*recomp_yield_hook)(void) = NULL;
SKYRECOM_SELECTANY uint32_t g_cpuid_edx1      = 0xFFFFFFFFu;
SKYRECOM_SELECTANY uint32_t g_cpuid_ecx1      = 0xFFFFFFFFu;
SKYRECOM_SELECTANY uint32_t g_cpuid_edx_ext   = 0xFFFFFFFFu;
SKYRECOM_SELECTANY uint32_t g_cpuid_signature = 0u;

void skyrecom_cpu_ctx_init(SKYRECOM_CPU_CONTEXT* ctx, uint32_t guest_tid, uint32_t teb_va, uint32_t init_esp) {
    if (!ctx) return;
    memset(ctx, 0, sizeof(SKYRECOM_CPU_CONTEXT));
    ctx->seg_cs    = 0x23u;
    ctx->seg_ds    = 0x2Bu;
    ctx->seg_es    = 0x2Bu;
    ctx->seg_fs    = 0x53u;
    ctx->seg_gs    = 0x2Bu;
    ctx->seg_ss    = 0x2Bu;
    ctx->fpu_cw    = 0x037Fu;
    ctx->mxcsr     = 0x1F80u;
    ctx->guest_tid = guest_tid;
    ctx->teb_va    = teb_va;
    ctx->fs_base   = teb_va;
    ctx->r_esp     = init_esp;
}

void skyrecom_cpu_ctx_bind_current(SKYRECOM_CPU_CONTEXT* ctx) {
#if defined(__aarch64__) && !defined(_WIN32)
    SKYRECOM_CPU_CONTEXT* prev = tp_map_get_current();
    tp_map_set_current(ctx);
#else
    SKYRECOM_CPU_CONTEXT* prev = t_cpu_ctx;
    t_cpu_ctx = ctx;
#endif
    if (prev == NULL && ctx != NULL && ctx != &g_main_cpu_ctx) {
        __atomic_fetch_add(&s_active_ctx_count, 1u, __ATOMIC_RELAXED);
    } else if (prev != NULL && prev != &g_main_cpu_ctx && ctx == NULL) {
        __atomic_fetch_sub(&s_active_ctx_count, 1u, __ATOMIC_RELAXED);
    }
}

SKYRECOM_CPU_CONTEXT* skyrecom_cpu_ctx_get_bound(void) {
#if defined(__aarch64__) && !defined(_WIN32)
    return tp_map_get_current();
#else
    return t_cpu_ctx;
#endif
}

SKYRECOM_CPU_CONTEXT* skyrecom_get_cpu_ctx_slow(void) {
#if defined(__aarch64__) && !defined(_WIN32)
    SKYRECOM_CPU_CONTEXT* ctx = tp_map_get_current();
    if (__builtin_expect(ctx != NULL, 1)) {
        return ctx;
    }
    /* Main/unregistered thread lazily binds to g_main_cpu_ctx */
    tp_map_set_current(&g_main_cpu_ctx);
    return &g_main_cpu_ctx;
#else
    SKYRECOM_CPU_CONTEXT* ctx = t_cpu_ctx;
    if (__builtin_expect(ctx != NULL, 1)) {
        return ctx;
    }
    /* Main/unregistered thread lazily binds to g_main_cpu_ctx */
    t_cpu_ctx = &g_main_cpu_ctx;
    return &g_main_cpu_ctx;
#endif
}

void skyrecom_cpu_enable_multithreading(void) {
#if defined(__aarch64__) && !defined(_WIN32)
    if (tp_map_get_current() == NULL) {
        tp_map_set_current(&g_main_cpu_ctx);
    }
#else
    if (t_cpu_ctx == NULL) {
        t_cpu_ctx = &g_main_cpu_ctx;
    }
#endif
    __atomic_store_n(&g_skyrecom_mt_active, 1u, __ATOMIC_RELEASE);
}

int skyrecom_cpu_is_serialized(void) {
    return 0; /* True per-thread SKYRECOM_CPU_CONTEXT: zero global s_cpu_lock! */
}

uint32_t skyrecom_cpu_active_contexts(void) {
    return __atomic_load_n(&s_active_ctx_count, __ATOMIC_RELAXED);
}

#if defined(__aarch64__) && !defined(_WIN32)
extern ptrdiff_t g_skyrecom_mem_base_local __attribute__((visibility("hidden")));

#if defined(SKYRECOM_SWIFTCALL_ABI)
/* Wave 13: Swiftcall 8-GPR hardware register boundary adapter (pure C, zero LLVM 21 bug).
 * Compiled with -ffixed-x27 -ffixed-x28 so x27=ctx and x28=g_mem_base remain untouched. */
static __attribute__((noinline)) void skyrecom_aot_call_swift_inner(
    recomp_aot_func_t fn, SKYRECOM_CPU_CONTEXT* ctx)
{
    skyrecom_gpr8_t out = fn(
        ctx->r_eax, ctx->r_ecx, ctx->r_edx, ctx->r_ebx,
        ctx->r_esp, ctx->r_ebp, ctx->r_esi, ctx->r_edi);
    ctx->r_eax = out.r_eax; ctx->r_ecx = out.r_ecx;
    ctx->r_edx = out.r_edx; ctx->r_ebx = out.r_ebx;
    ctx->r_esp = out.r_esp; ctx->r_ebp = out.r_ebp;
    ctx->r_esi = out.r_esi; ctx->r_edi = out.r_edi;
}
#endif

/* Fase C2 (ARM-1) + Wave 13: AAPCS64-compliant trampoline compiled with -ffixed-x27 -ffixed-x28.
 * Always saves/restores caller's x27/x28 so nested re-entrancy through external DSOs
 * (libskyrecom_skse.so / libFAudio.so / libmalvyr9_d3d9.so) is 100% safe! */
__attribute__((noinline, visibility("default")))
void skyrecom_aot_invoke_pinned(void (*fn)(void)) {
    if (__builtin_expect(!fn, 0)) return;
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx_lookup();
    uintptr_t base = (uintptr_t)g_skyrecom_mem_base_local;
    uint32_t prev_pinned = ctx->pinned_active;
    ctx->pinned_active = 1u;
#if defined(SKYRECOM_SWIFTCALL_ABI)
    register void (*r_inner)(recomp_aot_func_t, SKYRECOM_CPU_CONTEXT*) __asm__("x9") = skyrecom_aot_call_swift_inner;
    register recomp_aot_func_t r_fn __asm__("x0") = (recomp_aot_func_t)fn;
    register SKYRECOM_CPU_CONTEXT* r_ctx __asm__("x1") = ctx;
    register uintptr_t r_base __asm__("x11") = base;
    __asm__ __volatile__(
        "stp x27, x28, [sp, #-16]!\n\t"
        "mov x27, %2\n\t"
        "mov x28, %3\n\t"
        "blr %0\n\t"
        "ldp x27, x28, [sp], #16\n\t"
        : "+r"(r_inner), "+r"(r_fn), "+r"(r_ctx), "+r"(r_base)
        :
        : "x2", "x3", "x4", "x5", "x6", "x7",
          "x8", "x10", "x12", "x13", "x14", "x15", "x16", "x17", "x18", "x30",
          "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7",
          "v16", "v17", "v18", "v19", "v20", "v21", "v22", "v23",
          "v24", "v25", "v26", "v27", "v28", "v29", "v30", "v31",
          "cc", "memory"
    );
#else
    register void (*r_fn)(void) __asm__("x9") = fn;
    register SKYRECOM_CPU_CONTEXT* r_ctx __asm__("x10") = ctx;
    register uintptr_t r_base __asm__("x11") = base;
    __asm__ __volatile__(
        "stp x27, x28, [sp, #-16]!\n\t"
        "mov x27, %1\n\t"
        "mov x28, %2\n\t"
        "blr %0\n\t"
        "ldp x27, x28, [sp], #16\n\t"
        : "+r"(r_fn), "+r"(r_ctx), "+r"(r_base)
        :
        : "x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7",
          "x8", "x12", "x13", "x14", "x15", "x16", "x17", "x18", "x30",
          "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7",
          "v16", "v17", "v18", "v19", "v20", "v21", "v22", "v23",
          "v24", "v25", "v26", "v27", "v28", "v29", "v30", "v31",
          "cc", "memory"
    );
#endif
    ctx->pinned_active = prev_pinned;
}

/* Re-entrant host->guest stdcall/thiscall trampoline safe both from external threads
 * (FAudio AudioTrack, JNI boot Bink DllMain) and nested AOT callbacks. */
__attribute__((noinline, visibility("default")))
void skyrecom_aot_invoke_stdcall_safe(void (*fn)(void), uint32_t fn_va, uint32_t this_va,
                                      uint32_t ret_addr, uint32_t argc, const uint32_t* args,
                                      uint32_t* out_eax) {
    if (out_eax) *out_eax = 0u;
    if (__builtin_expect(!fn, 0)) return;
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx_lookup();
    if (!ctx || ctx->r_esp < 0x10000u) return;

    uint32_t frame_bytes = (1u + argc) * 4u;
    uint32_t call_esp = (ctx->r_esp - 64u - frame_bytes) & ~0xFu;
    uint32_t* sp = (uint32_t*)guest_to_host_checked(call_esp, frame_bytes, 1);
    if (!sp) return;
    sp[0] = ret_addr;
    for (uint32_t i = 0; i < argc; ++i) sp[1u + i] = args[i];

    uint32_t saved_eax = ctx->r_eax, saved_ecx = ctx->r_ecx, saved_edx = ctx->r_edx;
    uint32_t saved_ebx = ctx->r_ebx, saved_esi = ctx->r_esi, saved_edi = ctx->r_edi;
    uint32_t saved_ebp = ctx->r_ebp, saved_esp = ctx->r_esp, saved_fn  = ctx->cur_func;
    ctx->r_esp    = call_esp;
    ctx->r_ecx    = this_va;
    ctx->cur_func = fn_va;
    skyrecom_aot_invoke_pinned(fn);
    uint32_t ret_eax = ctx->r_eax;
    ctx->r_eax = saved_eax; ctx->r_ecx = saved_ecx; ctx->r_edx = saved_edx;
    ctx->r_ebx = saved_ebx; ctx->r_esi = saved_esi; ctx->r_edi = saved_edi;
    ctx->r_ebp = saved_ebp; ctx->r_esp = saved_esp; ctx->cur_func = saved_fn;
    if (out_eax) *out_eax = ret_eax;
}
#endif
