#ifndef SKYRECOM_CPU_CONTEXT_H
#define SKYRECOM_CPU_CONTEXT_H

#include <stdint.h>
#include <stddef.h>
#include <math.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef SKYRECOM_ICALL_TRACE_SIZE
#define SKYRECOM_ICALL_TRACE_SIZE 128u
#endif
#ifndef SKYRECOM_RECOMP_ENTER_SIZE
#define SKYRECOM_RECOMP_ENTER_SIZE 1024u
#endif

#if defined(_MSC_VER)
#define SKYRECOM_CACHELINE_ALIGN __declspec(align(64))
#else
#define SKYRECOM_CACHELINE_ALIGN __attribute__((aligned(64)))
#endif

/* Binary-compatible 128-bit XMM register union (matches upstream recomp32 xmm_t) */
typedef union _SKYRECOM_XMM_REG {
    float    f32[4];
    double   f64[2];
    uint64_t u64[2];
    uint32_t u32[4];
    int32_t  i32[4];
    uint16_t u16[8];
    int16_t  i16[8];
    uint8_t  u8[16];
} SKYRECOM_XMM_REG;

/*
 * Canonical Per-Thread Guest x86 CPU Execution Context (Mission GUARDIAN G05).
 *
 * Cache Line 0 (offsets 0x00..0x3F):
 *   All 8 GPRs, lazy EFLAGS tuple, fs_base, gs_base, cur_func, backedges.
 *   Loaded/stored as contiguous 64-byte line with zero false sharing across cores.
 */
typedef struct SKYRECOM_CACHELINE_ALIGN _SKYRECOM_CPU_CONTEXT {
    /* 0x00..0x1F: 32-bit x86 General Purpose Registers (r_* names immune to `#define eax l_eax`).
     * Under SKYRECOM_PINNED_GPR7 (PIN9 AArch64), the 7 pinned GPRs live in hardware w20..w26;
     * renaming the memory backing fields to r_*_slot outside cpu_state.c guarantees at compile
     * time that zero runtime/SKSE/Bink code can ever read or write stale memory slots! */
#if defined(__aarch64__) && !defined(_WIN32) && defined(SKYRECOM_PINNED_GPR7) && !defined(SKYRECOM_CPU_STATE_IMPL)
    uint32_t r_eax_slot;
    uint32_t r_ecx_slot;
    uint32_t r_edx_slot;
    uint32_t r_ebx_slot;
    uint32_t r_esp_slot;
    uint32_t r_ebp;
    uint32_t r_esi_slot;
    uint32_t r_edi_slot;
#else
    uint32_t r_eax;
    uint32_t r_ecx;
    uint32_t r_edx;
    uint32_t r_ebx;
    uint32_t r_esp;
    uint32_t r_ebp;
    uint32_t r_esi;
    uint32_t r_edi;
#endif

    /* 0x20..0x2F: Lazy EFLAGS state */
    uint32_t flag_k;
    uint32_t flag_a;
    uint32_t flag_b;
    uint32_t flag_cf;

    /* 0x30..0x3F: Per-thread segment base & hot execution metadata */
    uint32_t fs_base;
    uint32_t gs_base;
    uint32_t cur_func;
    uint32_t backedges;

    /* 0x40..0x7F: Segment selectors, bases, FPU/SSE control, guest identity */
    uint16_t seg_cs;
    uint16_t seg_ds;
    uint16_t seg_es;
    uint16_t seg_fs;
    uint16_t seg_gs;
    uint16_t seg_ss;
    uint16_t fpu_cw;
    uint16_t fpu_sw;
    uint32_t es_base;
    uint32_t cs_base;
    uint32_t ds_base;
    uint32_t ss_base;
    int32_t  fp_top;
    uint32_t mxcsr;
    uint32_t guest_tid;
    uint32_t teb_va;
    uint32_t alias_entry;
    uint32_t last_error;
    uint32_t pinned_active; /* PIN9: non-zero while calling thread holds live guest GPRs in w20..w26/x27/x28 */
    uint32_t vm_target_va;  /* Target VA for zero-clobber tail-call entry into SKYRECOM-PE32-VM */

    /* x87 FPU stack + exact int64 shadow */
    double   st[8];
    int64_t  st_i64[8];

    /* MMX & SSE registers */
    uint64_t         mm[8];
    SKYRECOM_XMM_REG xmm[8];

    /* Per-thread diagnostic trace ring buffers (zero cross-thread data race) */
    uint32_t icall_trace[SKYRECOM_ICALL_TRACE_SIZE];
    uint32_t icall_from[SKYRECOM_ICALL_TRACE_SIZE];
    uint32_t icall_trace_idx;
    uint32_t icall_count;
    uint32_t enter_trace[SKYRECOM_RECOMP_ENTER_SIZE];
    uint32_t enter_idx;
} SKYRECOM_CPU_CONTEXT;

#if defined(__aarch64__) && !defined(_WIN32) && defined(SKYRECOM_PINNED_GPR7) && !defined(SKYRECOM_CPU_STATE_IMPL)
_Static_assert(offsetof(SKYRECOM_CPU_CONTEXT, r_eax_slot) == 0x00u, "r_eax_slot offset must be 0x00");
_Static_assert(offsetof(SKYRECOM_CPU_CONTEXT, r_edi_slot) == 0x1Cu, "r_edi_slot offset must be 0x1C");
#else
_Static_assert(offsetof(SKYRECOM_CPU_CONTEXT, r_eax) == 0x00u, "r_eax offset must be 0x00");
_Static_assert(offsetof(SKYRECOM_CPU_CONTEXT, r_edi) == 0x1Cu, "r_edi offset must be 0x1C");
#endif
_Static_assert(offsetof(SKYRECOM_CPU_CONTEXT, flag_k) == 0x20u, "flag_k offset must be 0x20");
_Static_assert(offsetof(SKYRECOM_CPU_CONTEXT, fs_base) == 0x30u, "fs_base offset must be 0x30");
_Static_assert(offsetof(SKYRECOM_CPU_CONTEXT, cur_func) == 0x38u, "cur_func offset must be 0x38");
_Static_assert(sizeof(((SKYRECOM_CPU_CONTEXT*)0)->icall_trace) == 512u, "icall_trace must be 512 bytes (128 entries)");
_Static_assert(sizeof(((SKYRECOM_CPU_CONTEXT*)0)->enter_trace) == 4096u, "enter_trace must be 4096 bytes (1024 entries)");

/* Main thread (and single-thread Unicorn harness) canonical CPU context */
extern SKYRECOM_CPU_CONTEXT g_main_cpu_ctx;

/* 0 while strictly single-threaded (fast path -> &g_main_cpu_ctx);
   atomically set to 1 before spawning the first guest worker thread. */
extern volatile uint32_t g_skyrecom_mt_active;

/* Slow path: returns calling thread's SKYRECOM_CPU_CONTEXT* (lazily binds &g_main_cpu_ctx on main thread) */
SKYRECOM_CPU_CONTEXT* skyrecom_get_cpu_ctx_slow(void);

#if defined(__aarch64__) && !defined(_WIN32)
/* Fase C2 (ARM-1) + Missao PIN9: Invokes a guest AOT recomp_func_t with w20..w26 (ebx,esi,edi,eax,ecx,edx,esp),
 * x27=ctx, and x28=g_mem_base pinned (all AAPCS64 callee-saved, universal ARMv8.0-A).
 * Re-entrant safe: if already inside PIN9 AOT (ctx->pinned_active != 0), calls fn() directly. */
void skyrecom_aot_invoke_pinned(void (*fn)(void));
/* Re-entrant host->guest stdcall/thiscall trampoline (safe when pinned_active == 0 on external threads
 * like FAudio AudioTrack or Android JNI boot, AND when pinned_active != 0 inside AOT):
 * allocates a clean aligned guest stack frame [esp+0]=retaddr, [esp+4..]=args[0..argc-1], sets ECX=this_va,
 * runs fn, captures EAX into *out_eax (if non-NULL), and preserves all caller guest & host x20..x28 regs. */
void skyrecom_aot_invoke_stdcall_safe(void (*fn)(void), uint32_t fn_va, uint32_t this_va,
                                      uint32_t ret_addr, uint32_t argc, const uint32_t* args,
                                      uint32_t* out_eax);
#else
static inline void skyrecom_aot_invoke_pinned(void (*fn)(void)) {
    if (fn) fn();
}
#endif

#if defined(__aarch64__) && !defined(_WIN32)
/* OPT-02 + Wave 2: Inline TPIDR_EL0 L1 thread-context lookup table (256 slots = 4 KiB, PC-relative hidden,
 * full-width hash across bits [12..35] so 1-2 MiB Bionic pthread stacks NEVER collide!). */
#define SKYRECOM_TP_MAP_SIZE 256u
#define SKYRECOM_TP_MAP_MASK (SKYRECOM_TP_MAP_SIZE - 1u)

typedef struct {
    uintptr_t             tp_key;
    SKYRECOM_CPU_CONTEXT* ctx;
} skyrecom_tp_slot_t;

extern skyrecom_tp_slot_t g_skyrecom_tp_map[SKYRECOM_TP_MAP_SIZE] __attribute__((visibility("hidden")));

static inline SKYRECOM_CPU_CONTEXT* skyrecom_cpu_ctx_lookup(void) {
    uintptr_t _tp;
    __asm__("mrs %0, tpidr_el0" : "=r"(_tp));
    if (__builtin_expect(_tp != 0u, 1)) {
        uint32_t _h = (uint32_t)((_tp >> 12) ^ (_tp >> 20) ^ (_tp >> 28)) & SKYRECOM_TP_MAP_MASK;
        const skyrecom_tp_slot_t* _s = &g_skyrecom_tp_map[_h];
        if (__builtin_expect(__atomic_load_n(&_s->tp_key, __ATOMIC_RELAXED) == _tp, 1)) {
            return __atomic_load_n(&_s->ctx, __ATOMIC_RELAXED);
        }
    }
    return skyrecom_get_cpu_ctx_slow();
}
#endif

#if defined(__aarch64__) && !defined(_WIN32) && defined(SKYRECOM_PINNED_REGS)
/* Fase C2 (ARM-1) + Missao PIN9: Zero-instruction pinned ARM64 hardware registers (universal ARMv8.0-A).
 * x27 = current thread's SKYRECOM_CPU_CONTEXT*, x28 = (uintptr_t)g_mem_base.
 * Loaded once at thread/boundary entry by skyrecom_aot_invoke_pinned(). */
register SKYRECOM_CPU_CONTEXT* g_skyrecom_reg_cpu __asm__("x27");
register uintptr_t             g_skyrecom_reg_mem __asm__("x28");
#endif

#if defined(__aarch64__) && !defined(_WIN32) && defined(SKYRECOM_PINNED_GPR7) && !defined(SKYRECOM_CPU_STATE_IMPL)
#define SKYRECOM_CTX_SLOT_EAX(ctx) ((ctx)->r_eax_slot)
#define SKYRECOM_CTX_SLOT_ESP(ctx) ((ctx)->r_esp_slot)
#else
#define SKYRECOM_CTX_SLOT_EAX(ctx) ((ctx)->r_eax)
#define SKYRECOM_CTX_SLOT_ESP(ctx) ((ctx)->r_esp)
#endif

#if defined(__aarch64__) && !defined(_WIN32) && defined(SKYRECOM_PINNED_GPR7)
/* Missao PIN9: 7 hot x86 GPRs globally pinned in AAPCS64 callee-saved registers w20..w26.
 * ebp stays in _cpu->r_ebp. All 9 registers (x20..x28) are callee-saved in AAPCS64, so
 * libc, libSDL3, libmalvyr9_d3d9, libFAudio, and Vulkan preserve them automatically! */
register uint32_t g_skyrecom_reg_ebx __asm__("w20");
register uint32_t g_skyrecom_reg_esi __asm__("w21");
register uint32_t g_skyrecom_reg_edi __asm__("w22");
register uint32_t g_skyrecom_reg_eax __asm__("w23");
register uint32_t g_skyrecom_reg_ecx __asm__("w24");
register uint32_t g_skyrecom_reg_edx __asm__("w25");
register uint32_t g_skyrecom_reg_esp __asm__("w26");

#define SKYRECOM_REG_EAX(ctx) (g_skyrecom_reg_eax)
#define SKYRECOM_REG_ECX(ctx) (g_skyrecom_reg_ecx)
#define SKYRECOM_REG_EDX(ctx) (g_skyrecom_reg_edx)
#define SKYRECOM_REG_EBX(ctx) (g_skyrecom_reg_ebx)
#define SKYRECOM_REG_ESP(ctx) (g_skyrecom_reg_esp)
#define SKYRECOM_REG_ESI(ctx) (g_skyrecom_reg_esi)
#define SKYRECOM_REG_EDI(ctx) (g_skyrecom_reg_edi)
#define SKYRECOM_REG_EBP(ctx) ((ctx)->r_ebp)
#else
#define SKYRECOM_REG_EAX(ctx) ((ctx)->r_eax)
#define SKYRECOM_REG_ECX(ctx) ((ctx)->r_ecx)
#define SKYRECOM_REG_EDX(ctx) ((ctx)->r_edx)
#define SKYRECOM_REG_EBX(ctx) ((ctx)->r_ebx)
#define SKYRECOM_REG_ESP(ctx) ((ctx)->r_esp)
#define SKYRECOM_REG_ESI(ctx) ((ctx)->r_esi)
#define SKYRECOM_REG_EDI(ctx) ((ctx)->r_edi)
#define SKYRECOM_REG_EBP(ctx) ((ctx)->r_ebp)
#endif

/* Fast-path accessor: cached ONCE per function entry in RECOMP_REGS_LOCALS.
 * Under SKYRECOM_PINNED_REGS (all AOT chunks + neon_overrides): 0 instructions (direct x27!).
 * Otherwise on AArch64: inline mrs tpidr_el0 + PC-relative 256-slot direct lookup. */
static inline SKYRECOM_CPU_CONTEXT* skyrecom_cpu_ctx(void) {
#if defined(__aarch64__) && !defined(_WIN32) && defined(SKYRECOM_PINNED_REGS)
    return g_skyrecom_reg_cpu;
#elif defined(__aarch64__) && !defined(_WIN32)
    return skyrecom_cpu_ctx_lookup();
#elif defined(__GNUC__) || defined(__clang__)
    if (__builtin_expect(__atomic_load_n(&g_skyrecom_mt_active, __ATOMIC_RELAXED) == 0u, 1)) {
        return &g_main_cpu_ctx;
    }
    return skyrecom_get_cpu_ctx_slow();
#else
    if (g_skyrecom_mt_active == 0u) {
        return &g_main_cpu_ctx;
    }
    return skyrecom_get_cpu_ctx_slow();
#endif
}

void skyrecom_cpu_ctx_init(SKYRECOM_CPU_CONTEXT* ctx, uint32_t guest_tid, uint32_t teb_va, uint32_t init_esp);
void skyrecom_cpu_ctx_bind_current(SKYRECOM_CPU_CONTEXT* ctx);
SKYRECOM_CPU_CONTEXT* skyrecom_cpu_ctx_get_bound(void);
void skyrecom_cpu_enable_multithreading(void);

/* Architecture introspection (used by Guardian Multicore Gate) */
int  skyrecom_cpu_is_serialized(void); /* Returns 0: real parallel per-thread CPU contexts, no global s_cpu_lock */
uint32_t skyrecom_cpu_active_contexts(void);

/* Per-thread x87 & SSE helpers (OPT-03: O(1) ring-buffer fp_top & 7, zero 16-element array shifts!) */
static inline void skyrecom_fp_push_i64_ctx(SKYRECOM_CPU_CONTEXT* ctx, double val, int64_t shadow) {
    uint32_t t = ((uint32_t)ctx->fp_top - 1u) & 7u;
    ctx->fp_top    = (int32_t)t;
    ctx->st[t]     = val;
    ctx->st_i64[t] = shadow;
}

static inline void skyrecom_fp_push_ctx(SKYRECOM_CPU_CONTEXT* ctx, double val) {
    skyrecom_fp_push_i64_ctx(ctx, val, 0);
}

static inline double skyrecom_fp_pop_ctx(SKYRECOM_CPU_CONTEXT* ctx) {
    uint32_t t = (uint32_t)ctx->fp_top & 7u;
    double val = ctx->st[t];
    ctx->fp_top = (int32_t)((t + 1u) & 7u);
    return val;
}

static inline int32_t skyrecom_sse_cvt_i32_ctx(double v, int chop, uint32_t mxcsr) {
    if (!chop) {
        switch ((mxcsr >> 13) & 3u) {
            case 0u: v = nearbyint(v); break;
            case 1u: v = floor(v);     break;
            case 2u: v = ceil(v);      break;
            default: v = trunc(v);     break;
        }
    }
    if (!(v > -2147483649.0 && v < 2147483648.0)) return (int32_t)0x80000000u;
    return (int32_t)v;
}

/* Runtime-side convenience aliases: bind g_* directly to the calling thread's SKYRECOM_CPU_CONTEXT
   when compiling Win32 HLE runtime modules (NOT generated code and NOT cpu_state.c). */
#if !defined(RECOMP_GENERATED_CODE) && !defined(SKYRECOM_CPU_STATE_IMPL)
#define g_eax        SKYRECOM_REG_EAX(skyrecom_cpu_ctx())
#define g_ecx        SKYRECOM_REG_ECX(skyrecom_cpu_ctx())
#define g_edx        SKYRECOM_REG_EDX(skyrecom_cpu_ctx())
#define g_ebx        SKYRECOM_REG_EBX(skyrecom_cpu_ctx())
#define g_esp        SKYRECOM_REG_ESP(skyrecom_cpu_ctx())
#define g_ebp        SKYRECOM_REG_EBP(skyrecom_cpu_ctx())
#define g_esi        SKYRECOM_REG_ESI(skyrecom_cpu_ctx())
#define g_edi        SKYRECOM_REG_EDI(skyrecom_cpu_ctx())
#define g_flag_k     (skyrecom_cpu_ctx()->flag_k)
#define g_flag_a     (skyrecom_cpu_ctx()->flag_a)
#define g_flag_b     (skyrecom_cpu_ctx()->flag_b)
#define g_flag_cf    (skyrecom_cpu_ctx()->flag_cf)
#define g_fs_base    (skyrecom_cpu_ctx()->fs_base)
#define g_gs_base    (skyrecom_cpu_ctx()->gs_base)
#define g_cur_func   (skyrecom_cpu_ctx()->cur_func)
#define g_backedges  (skyrecom_cpu_ctx()->backedges)
#define g_mxcsr      (skyrecom_cpu_ctx()->mxcsr)
#define g_fpu_cw     (skyrecom_cpu_ctx()->fpu_cw)
#define g_fp_top     (skyrecom_cpu_ctx()->fp_top)
#endif

#ifdef __cplusplus
}
#endif

#endif /* SKYRECOM_CPU_CONTEXT_H */
