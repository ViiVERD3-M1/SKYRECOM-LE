/*
 * SKYRECOM LE — Local Reproducible Override Patch for PCRecomp recomp_types.h
 * Missions M05-C04 / M05-C07 / GUARDIAN G05
 *
 * Keeps upstream tools/pcrecomp/runtime/recomp32/recomp_types.h 100% untouched
 * via #include_next, then enforces:
 *   1. Real Multicore Per-Thread SKYRECOM_CPU_CONTEXT + RECOMP_LOCAL_REGS:
 *      - Caches SKYRECOM_CPU_CONTEXT* const _cpu = skyrecom_cpu_ctx() ONCE per function entry.
 *      - Keeps all 8 GPRs (l_eax..l_ebp) in ARM64 hardware registers across function bodies.
 *      - Isolates lazy flags, fs_base, segments, x87 FPU + int64 shadow, MMX, SSE/XMM,
 *        mxcsr, cur_func, backedges, alias_entry, and trace rings strictly per thread.
 *      - Eliminates global s_cpu_lock serialization and g_fs_base data races.
 *   2. RECOMP_RETADDR (0xDEAD0000) checked BEFORE RECOMP_RESOLVE_SITE in RECOMP_ITAIL
 *      and RECOMP_RET_JUMP.
 *   3. Fail-fast unresolved targets via skyrecom_fatal_unresolved_target() without zeroing EAX.
 *   4. Generic ARM64 CPUID emulation writing directly into per-thread _cpu->r_eax..r_edx.
 */
#ifndef SKYRECOM_RECOMP_TYPES_OVERRIDE_H
#define SKYRECOM_RECOMP_TYPES_OVERRIDE_H

/* Guard against any runtime header (e.g. cpu_context.h) having been included earlier */
#undef g_eax
#undef g_ecx
#undef g_edx
#undef g_ebx
#undef g_esp
#undef g_ebp
#undef g_esi
#undef g_edi
#undef g_flag_k
#undef g_flag_a
#undef g_flag_b
#undef g_flag_cf
#undef g_fs_base
#undef g_gs_base
#undef g_cur_func
#undef g_backedges
#undef g_mxcsr
#undef g_fpu_cw
#undef g_fp_top

#include_next "recomp_types.h"
#include "skyrecom/cpu_context.h"
#include "skyrecom/dispatcher.h"

#ifdef __cplusplus
extern "C" {
#endif

extern void skyrecom_fatal_unresolved_target(uint32_t target_va, uint32_t caller_va,
                                             int call_kind, const char* reason);
extern recomp_func_t skyrecom_resolve_fast(uint32_t va);
#if defined(RECOMP_GENERATED_CODE) && !defined(SKYRECOM_TLS_H)
extern uint32_t skyrecom_tls_get_value32(uint32_t dwTlsIndex);
#endif
#if defined(RECOMP_GENERATED_CODE) && !defined(SKYRECOM_SYNC_H)
struct _WIN32_CRITICAL_SECTION;
extern void skyrecom_enter_critical_section(struct _WIN32_CRITICAL_SECTION* lpCriticalSection);
extern void skyrecom_leave_critical_section(struct _WIN32_CRITICAL_SECTION* lpCriticalSection);
extern BOOL skyrecom_try_enter_critical_section(struct _WIN32_CRITICAL_SECTION* lpCriticalSection);
#endif

#ifdef __cplusplus
}
#endif

/* OPT-04: Force-inline recomp_cond_cf so compile-time constant cc folds directly into 2 instructions
 * instead of emitting out-of-line bl recomp_cond_cf (~0.59% Main cycles eliminated). */
static __attribute__((always_inline)) inline int skyrecom_cond_cf_inline(
    uint32_t kind, uint32_t a, uint32_t b, int cc, uint32_t cf) {
    if ((cc == CC_B || cc == CC_AE || cc == CC_A || cc == CC_BE) &&
        (FK_KIND(kind) == FK_INC || FK_KIND(kind) == FK_DEC)) {
        int zf = recomp_cond(kind, a, b, CC_E);
        switch (cc) {
        case CC_B:  return cf != 0;
        case CC_AE: return cf == 0;
        case CC_A:  return cf == 0 && !zf;
        default:    return cf != 0 || zf;
        }
    }
    return recomp_cond(kind, a, b, cc);
}
#undef recomp_cond_cf
#define recomp_cond_cf(k, a, b, cc, cf) skyrecom_cond_cf_inline((k), (a), (b), (cc), (cf))

static inline xmm_t skyrecom_xmm_ld_base(uintptr_t base, uint32_t a) {
    xmm_t v;
    memcpy(&v, (const void*)(base + (uintptr_t)a), 16);
    return v;
}
static inline void skyrecom_xmm_st_base(uintptr_t base, uint32_t a, xmm_t v) {
    memcpy((void*)(base + (uintptr_t)a), &v, 16);
}

#define SKYRECOM_PATCH_CALL_ICALL 1
#define SKYRECOM_PATCH_CALL_ITAIL 2

/* ============================================================================
 * Per-Thread ARM64 / Non-MSVC CPUID Helper (defined before `#define eax l_eax`)
 * ============================================================================ */
static inline void skyrecom_cpuid_ctx(SKYRECOM_CPU_CONTEXT* ctx, uint32_t leaf, uint32_t subleaf) {
    (void)subleaf;
    if (leaf == 0u) {
        SKYRECOM_REG_EAX(ctx) = 1u;
        SKYRECOM_REG_EBX(ctx) = 0x756E6547u; /* "Genu" */
        SKYRECOM_REG_EDX(ctx) = 0x49656E69u; /* "ineI" */
        SKYRECOM_REG_ECX(ctx) = 0x6C65746Eu; /* "ntel" */
    } else if (leaf == 1u) {
        SKYRECOM_REG_EAX(ctx) = g_cpuid_signature ? g_cpuid_signature : 0x000006F6u;
        SKYRECOM_REG_EBX(ctx) = 0x00010800u;
        SKYRECOM_REG_ECX(ctx) = 0x00000001u & g_cpuid_ecx1;          /* SSE3 */
        SKYRECOM_REG_EDX(ctx) = 0x078BFBFDu & g_cpuid_edx1;          /* FPU..CMOV..MMX..FXSR..SSE..SSE2 */
    } else if (leaf == 0x80000000u) {
        SKYRECOM_REG_EAX(ctx) = 0x80000001u;
        SKYRECOM_REG_EBX(ctx) = 0u; SKYRECOM_REG_ECX(ctx) = 0u; SKYRECOM_REG_EDX(ctx) = 0u;
    } else if (leaf == 0x80000001u) {
        SKYRECOM_REG_EAX(ctx) = 0u; SKYRECOM_REG_EBX(ctx) = 0u; SKYRECOM_REG_ECX(ctx) = 0u;
        SKYRECOM_REG_EDX(ctx) = 0x20100000u & g_cpuid_edx_ext;
    } else {
        SKYRECOM_REG_EAX(ctx) = 0u; SKYRECOM_REG_EBX(ctx) = 0u; SKYRECOM_REG_ECX(ctx) = 0u; SKYRECOM_REG_EDX(ctx) = 0u;
    }
}

/* ============================================================================
 * 1. Per-Thread Multicore CPU Context & Local Hardware-Register Allocation
 * ============================================================================ */
#ifdef RECOMP_GENERATED_CODE

#undef eax
#undef ecx
#undef edx
#undef ebx
#undef esp
#undef esi
#undef edi
#undef ebp
#if defined(__aarch64__) && !defined(_WIN32) && defined(SKYRECOM_PINNED_GPR7)
/* Missao PIN9: 7 x86 GPRs stay in AAPCS64 hardware registers w20..w26 across ALL calls/returns!
 * Only ebp is marshaled through _cpu->r_ebp (eliminates 75-86% of [x27] memory traffic & stack spills). */
#define eax g_skyrecom_reg_eax
#define ecx g_skyrecom_reg_ecx
#define edx g_skyrecom_reg_edx
#define ebx g_skyrecom_reg_ebx
#define esp g_skyrecom_reg_esp
#define esi g_skyrecom_reg_esi
#define edi g_skyrecom_reg_edi
#define ebp l_ebp
#else
#define eax l_eax
#define ecx l_ecx
#define edx l_edx
#define ebx l_ebx
#define esp l_esp
#define esi l_esi
#define edi l_edi
#define ebp l_ebp
#endif

#if defined(__aarch64__) && !defined(_WIN32) && defined(SKYRECOM_PINNED_REGS)
#define SKYRECOM_AOT_MEM_BASE (g_skyrecom_reg_mem)
#elif defined(__aarch64__) && !defined(_WIN32)
extern ptrdiff_t g_skyrecom_mem_base_local __attribute__((visibility("hidden")));
#define SKYRECOM_AOT_MEM_BASE ((uintptr_t)g_skyrecom_mem_base_local)
#else
#define SKYRECOM_AOT_MEM_BASE ((uintptr_t)g_mem_base)
#endif

#undef RECOMP_REGS_LOCALS
#if defined(SKYRECOM_SWIFTCALL_ABI)
/* Wave 13: All 8 x86 GPRs (l_eax..l_edi) arrive in hardware w0..w7 via swiftcall parameters! */
#define RECOMP_REGS_LOCALS \
    SKYRECOM_CPU_CONTEXT* const _cpu = skyrecom_cpu_ctx(); \
    const uintptr_t _mem_base = SKYRECOM_AOT_MEM_BASE; (void)_mem_base; \
    double _xs[8]; int64_t _xsi[8]; int _xk = 0; \
    (void)_xs; (void)_xsi; (void)_xk;
#elif defined(__aarch64__) && !defined(_WIN32) && defined(SKYRECOM_PINNED_GPR7)
#define RECOMP_REGS_LOCALS \
    SKYRECOM_CPU_CONTEXT* const _cpu = skyrecom_cpu_ctx(); \
    const uintptr_t _mem_base = SKYRECOM_AOT_MEM_BASE; (void)_mem_base; \
    uint32_t l_ebp = _cpu->r_ebp; \
    double _xs[8]; int64_t _xsi[8]; int _xk = 0; \
    (void)_xs; (void)_xsi; (void)_xk;
#else
#define RECOMP_REGS_LOCALS \
    SKYRECOM_CPU_CONTEXT* const _cpu = skyrecom_cpu_ctx(); \
    const uintptr_t _mem_base = SKYRECOM_AOT_MEM_BASE; (void)_mem_base; \
    uint32_t l_eax = _cpu->r_eax, l_ecx = _cpu->r_ecx, l_edx = _cpu->r_edx, l_ebx = _cpu->r_ebx, \
             l_esp = _cpu->r_esp, l_esi = _cpu->r_esi, l_edi = _cpu->r_edi, l_ebp = _cpu->r_ebp; \
    double _xs[8]; int64_t _xsi[8]; int _xk = 0; \
    (void)_xs; (void)_xsi; (void)_xk;
#endif

/* OPT-02 / OPT-04: Cache guest memory base in a local ARM64 register (_mem_base, zero-GOT in libTESV.so) */
#undef ADDR
#define ADDR(va) ((uintptr_t)(uint32_t)(va) + _mem_base)
#define xmm_ld(a)    skyrecom_xmm_ld_base(_mem_base, (uint32_t)(a))
#define xmm_st(a, v) skyrecom_xmm_st_base(_mem_base, (uint32_t)(a), (v))

/* OPT-04: Lazy x87 flush — zero work & zero FP spills when _xk == 0 across calls/returns (UB-free) */
#undef RECOMP_X87_FLUSH
#define RECOMP_X87_FLUSH() ({ \
    if (__builtin_expect(_xk > 0, 0)) { \
        for (int _xj = 0; _xj < _xk; ++_xj) skyrecom_fp_push_i64_ctx(_cpu, _xs[_xj], _xsi[_xj]); \
        _xk = 0; \
    } \
})

#undef RECOMP_REGS_OUT_ONLY
#undef RECOMP_REGS_IN
#if defined(__aarch64__) && !defined(_WIN32) && defined(SKYRECOM_PINNED_GPR7)
#define RECOMP_REGS_OUT_ONLY() (_cpu->r_ebp = l_ebp)
#define RECOMP_REGS_IN()       (l_ebp = _cpu->r_ebp)
#else
#define RECOMP_REGS_OUT_ONLY() \
    (_cpu->r_eax = l_eax, _cpu->r_ecx = l_ecx, _cpu->r_edx = l_edx, _cpu->r_ebx = l_ebx, \
     _cpu->r_esp = l_esp, _cpu->r_esi = l_esi, _cpu->r_edi = l_edi, _cpu->r_ebp = l_ebp)
#define RECOMP_REGS_IN() \
    (l_eax = _cpu->r_eax, l_ecx = _cpu->r_ecx, l_edx = _cpu->r_edx, l_ebx = _cpu->r_ebx, \
     l_esp = _cpu->r_esp, l_esi = _cpu->r_esi, l_edi = _cpu->r_edi, l_ebp = _cpu->r_ebp)
#endif

#undef RECOMP_REGS_OUT
#define RECOMP_REGS_OUT() (RECOMP_REGS_OUT_ONLY(), RECOMP_X87_FLUSH())

#undef RECOMP_FLAGS_OUT
#undef RECOMP_FLAGS_IN
#define RECOMP_FLAGS_OUT() (_cpu->flag_k = _flag_k, _cpu->flag_a = _flag_a, _cpu->flag_b = _flag_b, _cpu->flag_cf = _cf)
#define RECOMP_FLAGS_IN()  (_flag_k = _cpu->flag_k, _flag_a = _cpu->flag_a, _flag_b = _cpu->flag_b, _cf = _cpu->flag_cf)

/* Thread-private segment bases & selectors (eliminates g_fs_base data race!) */
#undef FS_BASE
#undef GS_BASE
#undef ES_BASE
#undef CS_BASE
#undef DS_BASE
#undef SS_BASE
#define FS_BASE  (_cpu->fs_base)
#define GS_BASE  (_cpu->gs_base)
#define ES_BASE  (_cpu->es_base)
#define CS_BASE  (_cpu->cs_base)
#define DS_BASE  (_cpu->ds_base)
#define SS_BASE  (_cpu->ss_base)

#undef _seg_cs
#undef _seg_ds
#undef _seg_es
#undef _seg_fs
#undef _seg_gs
#undef _seg_ss
#define _seg_cs  (_cpu->seg_cs)
#define _seg_ds  (_cpu->seg_ds)
#define _seg_es  (_cpu->seg_es)
#define _seg_fs  (_cpu->seg_fs)
#define _seg_gs  (_cpu->seg_gs)
#define _seg_ss  (_cpu->seg_ss)

/* Thread-private x87 FPU, MMX, SSE/XMM, MXCSR */
#undef _st
#undef _fp_top
#undef _fpu_cw
#undef _mm
#undef _xmm
#define _st      (_cpu->st)
#define _fp_top  (_cpu->fp_top)
#define _fpu_cw  (_cpu->fpu_cw)
#define _mm      (_cpu->mm)
#define _xmm     ((xmm_t*)(_cpu->xmm))

#undef _ST
#undef _STI
#undef fp_push
#undef fp_pop
/* OPT-04: Register-promotable function-local x87 stack backed by O(1) per-thread _cpu ring (UB-free) */
#define _ST(i)  (*((_xk - 1 - (int)(i)) >= 0 \
                  ? &_xs[_xk - 1 - (int)(i)] \
                  : &_cpu->st[((uint32_t)_cpu->fp_top + (uint32_t)((int)(i) - _xk)) & 7u]))
#define _STI(i) (*((_xk - 1 - (int)(i)) >= 0 \
                  ? &_xsi[_xk - 1 - (int)(i)] \
                  : &_cpu->st_i64[((uint32_t)_cpu->fp_top + (uint32_t)((int)(i) - _xk)) & 7u]))
#define fp_push(val) do { \
    double _pv_ = (val); \
    if (__builtin_expect(_xk >= 8, 0)) RECOMP_X87_FLUSH(); \
    _xs[_xk] = _pv_; _xsi[_xk] = 0; _xk++; \
} while (0)
#define fp_pop() (_xk > 0 ? _xs[--_xk] : skyrecom_fp_pop_ctx(_cpu))

#define g_mxcsr       (_cpu->mxcsr)
#define g_cur_func    (_cpu->cur_func)
#define g_backedges   (_cpu->backedges)
#define g_alias_entry (_cpu->alias_entry)

#define sse_cvt_i32(v, chop) skyrecom_sse_cvt_i32_ctx((v), (chop), _cpu->mxcsr)

/* Thread-private diagnostic trace ring (zero cross-thread race) */
#undef RECOMP_ICALL_TRACE
#ifdef RECOMP_NO_ICALL_TRACE
#define RECOMP_ICALL_TRACE(va) ((void)0)
#else
#define RECOMP_ICALL_TRACE(va) do { \
    uint32_t _ti = _cpu->icall_trace_idx & (SKYRECOM_ICALL_TRACE_SIZE - 1u); \
    _cpu->icall_trace[_ti] = (uint32_t)(va); \
    _cpu->icall_from[_ti]  = _cpu->cur_func; \
    _cpu->icall_trace_idx++; \
    _cpu->icall_count++; \
} while (0)
#endif

#if defined(SKYRECOM_SWIFTCALL_ABI) && defined(SKYRECOM_TEXT_PATCH_GATE_ENABLED)
#include "skyrecom/text_patch_tracker.h"
#include "skyrecom/x86_vm.h"
#define SKYRECOM_TEXT_PATCH_GATE(va) do { \
    if (__builtin_expect((uint32_t)(va) >= SKYRECOM_TEXT_BASE_VA && \
                         (uint32_t)(va) < SKYRECOM_TEXT_END_VA, 1)) { \
        uint32_t _tp_idx = ((uint32_t)(va) - SKYRECOM_TEXT_BASE_VA) >> SKYRECOM_TEXT_ENTRY_SHIFT; \
        if (__builtin_expect((g_skyrecom_text_entry_bm[_tp_idx >> 3] & (1u << (_tp_idx & 7u))) != 0u, 0)) { \
            _cpu->vm_target_va = (uint32_t)(va); \
            __attribute__((musttail)) return skyrecom_x86_vm_tail_from_aot(SKYRECOM_AOT_CALL_ARGS); \
        } \
    } \
} while (0)
#else
#define SKYRECOM_TEXT_PATCH_GATE(va) ((void)0)
#endif

#undef RECOMP_ENTER
#ifdef RECOMP_TRACE
#define RECOMP_ENTER(va) do { \
    _cpu->cur_func = (uint32_t)(va); \
    _cpu->enter_trace[_cpu->enter_idx & (SKYRECOM_RECOMP_ENTER_SIZE - 1u)] = (uint32_t)(va); \
    _cpu->enter_idx++; \
    RECOMP_FLAGS_IN(); \
} while (0)
#elif defined(RECOMP_NO_ICALL_TRACE)
/* Onda 2 + SKSE Next-Gen: 3-instruction 398-byte L1D .text patch gate (0% overhead on unpatched pages!) */
#define RECOMP_ENTER(va) do { SKYRECOM_TEXT_PATCH_GATE(va); RECOMP_FLAGS_IN(); } while (0)
#define RECOMP_ENTER_NOFLAGS(va) do { SKYRECOM_TEXT_PATCH_GATE(va); } while (0)
#else
#define RECOMP_ENTER(va) (_cpu->cur_func = (uint32_t)(va), RECOMP_FLAGS_IN())
#define RECOMP_ENTER_NOFLAGS(va) (_cpu->cur_func = (uint32_t)(va))
#endif

#undef RECOMP_BACKEDGE
#ifdef RECOMP_NO_ICALL_TRACE
/* OPT-02: Under preemptive multicore OS threads recomp_yield_hook is always NULL; eliminate per-loop counter overhead */
#define RECOMP_BACKEDGE() ((void)0)
#else
#define RECOMP_BACKEDGE() do { \
    if (++_cpu->backedges >= RECOMP_YIELD_EVERY && recomp_yield_hook) { \
        _cpu->backedges = 0u; \
        RECOMP_REGS_OUT_ONLY(); recomp_yield_hook(); RECOMP_REGS_IN(); \
    } \
} while (0)
#endif

#undef RECOMP_CALL_P
#if defined(SKYRECOM_SWIFTCALL_ABI) && defined(RECOMP_NO_ICALL_TRACE)
/* Wave 13: Zero-[x27] 8-GPR hardware register direct call (w0..w7 in, x0..x3 out) */
#define RECOMP_CALL_P(func, PUSHM) do { \
    PUSHM(esp, RECOMP_RETADDR); \
    RECOMP_FLAGS_OUT(); \
    RECOMP_X87_FLUSH(); \
    skyrecom_gpr8_t _gr = func(SKYRECOM_AOT_CALL_ARGS); \
    l_eax = _gr.r_eax; l_ecx = _gr.r_ecx; l_edx = _gr.r_edx; l_ebx = _gr.r_ebx; \
    l_esp = _gr.r_esp; l_ebp = _gr.r_ebp; l_esi = _gr.r_esi; l_edi = _gr.r_edi; \
} while (0)
#define RECOMP_CALL_NOFLAGS(func) do { \
    PUSH32(esp, RECOMP_RETADDR); \
    RECOMP_X87_FLUSH(); \
    skyrecom_gpr8_t _gr = func(SKYRECOM_AOT_CALL_ARGS); \
    l_eax = _gr.r_eax; l_ecx = _gr.r_ecx; l_edx = _gr.r_edx; l_ebx = _gr.r_ebx; \
    l_esp = _gr.r_esp; l_ebp = _gr.r_ebp; l_esi = _gr.r_esi; l_edi = _gr.r_edi; \
} while (0)
#elif defined(RECOMP_NO_ICALL_TRACE)
/* Onda 2: Skip dead cur_func load/spill/restore across direct AOT calls */
#define RECOMP_CALL_P(func, PUSHM) do { \
    PUSHM(esp, RECOMP_RETADDR); \
    RECOMP_FLAGS_OUT(); \
    RECOMP_REGS_OUT(); \
    func(); \
    RECOMP_REGS_IN(); \
} while (0)
/* Fase C1: Provably dead-entry-flags direct call (skips 4 dead _cpu->flag_* stores) */
#define RECOMP_CALL_NOFLAGS(func) do { \
    PUSH32(esp, RECOMP_RETADDR); \
    RECOMP_REGS_OUT(); \
    func(); \
    RECOMP_REGS_IN(); \
} while (0)
#else
#define RECOMP_CALL_P(func, PUSHM) do { \
    uint32_t _caller = _cpu->cur_func; \
    PUSHM(esp, RECOMP_RETADDR); \
    RECOMP_FLAGS_OUT(); \
    RECOMP_REGS_OUT(); \
    func(); \
    RECOMP_REGS_IN(); \
    _cpu->cur_func = _caller; \
} while (0)
#define RECOMP_CALL_NOFLAGS(func) RECOMP_CALL(func)
#endif

#endif /* RECOMP_GENERATED_CODE */

/* ============================================================================
 * 2. OPT-04 Lock-Free 2-Slot 64-Bit Packed Polymorphic Inline Cache (PIC) on RECOMP_RESOLVE_SITE
 *    - Constant VAs: single static function pointer (2 cycles on hit).
 *    - Dynamic VAs: 2 aligned 64-bit atomic slots (_ic_s0, _ic_s1) packing
 *      ((int32_t)(fn - &skyrecom_resolve_fast) << 32) | va.
 *      Absorbs 2-class polymorphic virtual calls (NiNode/BSFadeNode/NiTriShape) lock-free,
 *      zero torn-reads, zero _Thread_local/__emutls, 100% Unicorn/ARE compatible.
 * ============================================================================ */
#undef RECOMP_RESOLVE_SITE
#if defined(RECOMP_GENERATED_CODE) && defined(RECOMP_NO_ICALL_TRACE)
#define RECOMP_RESOLVE_SITE(va) ({ \
    uint32_t _ic_va = (uint32_t)(va); \
    recomp_func_t _ic_fn; \
    if (__builtin_constant_p(va)) { \
        static recomp_func_t _ic_const_fn = (recomp_func_t)0; \
        _ic_fn = __atomic_load_n(&_ic_const_fn, __ATOMIC_RELAXED); \
        if (__builtin_expect(_ic_fn == (recomp_func_t)0, 0)) { \
            _ic_fn = skyrecom_resolve_fast(_ic_va); \
            if (__builtin_expect(_ic_fn != (recomp_func_t)0, 1)) { \
                __atomic_store_n(&_ic_const_fn, _ic_fn, __ATOMIC_RELAXED); \
            } \
        } \
    } else { \
        static uint64_t _ic_s0 = 0u, _ic_s1 = 0u; \
        uint64_t _ic_c0 = __atomic_load_n(&_ic_s0, __ATOMIC_RELAXED); \
        if (__builtin_expect((uint32_t)_ic_c0 == _ic_va && _ic_c0 != 0u, 1)) { \
            _ic_fn = (recomp_func_t)((intptr_t)&skyrecom_resolve_fast + (int64_t)(int32_t)(_ic_c0 >> 32)); \
        } else { \
            uint64_t _ic_c1 = __atomic_load_n(&_ic_s1, __ATOMIC_RELAXED); \
            if (__builtin_expect((uint32_t)_ic_c1 == _ic_va && _ic_c1 != 0u, 1)) { \
                _ic_fn = (recomp_func_t)((intptr_t)&skyrecom_resolve_fast + (int64_t)(int32_t)(_ic_c1 >> 32)); \
            } else { \
                _ic_fn = skyrecom_resolve_fast(_ic_va); \
                if (__builtin_expect(_ic_fn != (recomp_func_t)0, 1)) { \
                    intptr_t _ic_d = (intptr_t)_ic_fn - (intptr_t)&skyrecom_resolve_fast; \
                    if (__builtin_expect(_ic_d >= (intptr_t)(-2147483647 - 1) && _ic_d <= (intptr_t)2147483647, 1)) { \
                        uint64_t _ic_new = ((uint64_t)(uint32_t)(int32_t)_ic_d << 32) | (uint64_t)_ic_va; \
                        if (_ic_c0 != 0u) __atomic_store_n(&_ic_s1, _ic_c0, __ATOMIC_RELAXED); \
                        __atomic_store_n(&_ic_s0, _ic_new, __ATOMIC_RELAXED); \
                    } \
                } \
            } \
        } \
    } \
    _ic_fn; \
})
#else
#define RECOMP_RESOLVE_SITE(va) skyrecom_resolve_fast((uint32_t)(va))
#endif

/* ============================================================================
 * 3. Fail-Fast RECOMP_ICALL_P, RECOMP_ITAIL, RECOMP_RET_JUMP
 * ============================================================================ */
#undef RECOMP_ICALL_P
#if defined(SKYRECOM_SWIFTCALL_ABI) && defined(RECOMP_NO_ICALL_TRACE)
/* Wave 13: Uniform swiftcall indirect call (0 branch checks, 0 [x27] GPR traffic!) */
#define RECOMP_ICALL_P(target_va, PUSHM) do { \
    uint32_t _va = (uint32_t)(target_va); \
    recomp_func_t _fn = RECOMP_RESOLVE_SITE(_va); \
    if (__builtin_expect(_fn != (recomp_func_t)0, 1)) { \
        PUSHM(esp, RECOMP_RETADDR); \
        RECOMP_FLAGS_OUT(); \
        RECOMP_X87_FLUSH(); \
        skyrecom_gpr8_t _gr = ((recomp_aot_func_t)_fn)(SKYRECOM_AOT_CALL_ARGS); \
        l_eax = _gr.r_eax; l_ecx = _gr.r_ecx; l_edx = _gr.r_edx; l_ebx = _gr.r_ebx; \
        l_esp = _gr.r_esp; l_ebp = _gr.r_ebp; l_esi = _gr.r_esi; l_edi = _gr.r_edi; \
    } else if (!RECOMP_EH_MISS(_va)) { \
        RECOMP_FLAGS_OUT(); \
        RECOMP_REGS_OUT(); \
        skyrecom_fatal_unresolved_target(_va, g_cur_func, SKYRECOM_PATCH_CALL_ICALL, \
                                         "RECOMP_ICALL: unresolved guest target"); \
    } \
} while (0)
/* Wave 14: Provably-dead-flags indirect call (zero [x27 + 0x20] flag stores!) */
#define RECOMP_ICALL_NOFLAGS(target_va) do { \
    uint32_t _va = (uint32_t)(target_va); \
    recomp_func_t _fn = RECOMP_RESOLVE_SITE(_va); \
    if (__builtin_expect(_fn != (recomp_func_t)0, 1)) { \
        PUSH32(esp, RECOMP_RETADDR); \
        RECOMP_X87_FLUSH(); \
        skyrecom_gpr8_t _gr = ((recomp_aot_func_t)_fn)(SKYRECOM_AOT_CALL_ARGS); \
        l_eax = _gr.r_eax; l_ecx = _gr.r_ecx; l_edx = _gr.r_edx; l_ebx = _gr.r_ebx; \
        l_esp = _gr.r_esp; l_ebp = _gr.r_ebp; l_esi = _gr.r_esi; l_edi = _gr.r_edi; \
    } else if (!RECOMP_EH_MISS(_va)) { \
        RECOMP_FLAGS_OUT(); \
        RECOMP_REGS_OUT(); \
        skyrecom_fatal_unresolved_target(_va, g_cur_func, SKYRECOM_PATCH_CALL_ICALL, \
                                         "RECOMP_ICALL: unresolved guest target"); \
    } \
} while (0)
#elif defined(RECOMP_NO_ICALL_TRACE)
#define RECOMP_ICALL_P(target_va, PUSHM) do { \
    uint32_t _va = (uint32_t)(target_va); \
    recomp_func_t _fn = RECOMP_RESOLVE_SITE(_va); \
    if (__builtin_expect(_fn != (recomp_func_t)0, 1)) { \
        PUSHM(esp, RECOMP_RETADDR); \
        RECOMP_FLAGS_OUT(); \
        RECOMP_REGS_OUT(); \
        _fn(); \
        RECOMP_REGS_IN(); \
    } else if (!RECOMP_EH_MISS(_va)) { \
        RECOMP_FLAGS_OUT(); \
        RECOMP_REGS_OUT(); \
        skyrecom_fatal_unresolved_target(_va, g_cur_func, SKYRECOM_PATCH_CALL_ICALL, \
                                         "RECOMP_ICALL: unresolved guest target"); \
    } \
} while (0)
#else
#define RECOMP_ICALL_P(target_va, PUSHM) do { \
    uint32_t _va = (uint32_t)(target_va); \
    RECOMP_ICALL_TRACE(_va); \
    recomp_func_t _fn = RECOMP_RESOLVE_SITE(_va); \
    if (_fn) { \
        uint32_t _caller = g_cur_func; \
        PUSHM(esp, RECOMP_RETADDR); \
        RECOMP_FLAGS_OUT(); \
        RECOMP_REGS_OUT(); \
        _fn(); \
        RECOMP_REGS_IN(); \
        g_cur_func = _caller; \
    } else if (!RECOMP_EH_MISS(_va)) { \
        RECOMP_FLAGS_OUT(); \
        RECOMP_REGS_OUT(); \
        skyrecom_fatal_unresolved_target(_va, g_cur_func, SKYRECOM_PATCH_CALL_ICALL, \
                                         "RECOMP_ICALL: unresolved guest target"); \
    } \
} while (0)
#endif

#undef RECOMP_ITAIL
#if defined(SKYRECOM_SWIFTCALL_ABI)
/* Wave 13: True hardware tail-jump (br x16) across all uniform swiftcall targets */
#define RECOMP_ITAIL(target_va) do { \
    uint32_t _va = (uint32_t)(target_va); \
    if (_va == RECOMP_RETADDR) { \
        RECOMP_FLAGS_OUT(); \
        SKYRECOM_AOT_RET(); \
    } else { \
        RECOMP_ICALL_TRACE(_va); \
        recomp_func_t _fn = RECOMP_RESOLVE_SITE(_va); \
        if (__builtin_expect(_fn != (recomp_func_t)0, 1)) { \
            RECOMP_FLAGS_OUT(); \
            RECOMP_X87_FLUSH(); \
            return ((recomp_aot_func_t)_fn)(SKYRECOM_AOT_CALL_ARGS); \
        } else if (!RECOMP_EH_MISS(_va)) { \
            RECOMP_FLAGS_OUT(); \
            RECOMP_REGS_OUT(); \
            skyrecom_fatal_unresolved_target(_va, g_cur_func, SKYRECOM_PATCH_CALL_ITAIL, \
                                             "RECOMP_ITAIL: unresolved guest tail target"); \
        } \
        SKYRECOM_AOT_RET(); \
    } \
} while (0)
/* Wave 14: Flag-free hardware tail-jump (br x16) for proven return-flags-dead functions */
#define RECOMP_ITAIL_NOFLAGS(target_va) do { \
    uint32_t _va = (uint32_t)(target_va); \
    if (_va == RECOMP_RETADDR) { \
        SKYRECOM_AOT_RET(); \
    } else { \
        RECOMP_ICALL_TRACE(_va); \
        recomp_func_t _fn = RECOMP_RESOLVE_SITE(_va); \
        if (__builtin_expect(_fn != (recomp_func_t)0, 1)) { \
            RECOMP_X87_FLUSH(); \
            return ((recomp_aot_func_t)_fn)(SKYRECOM_AOT_CALL_ARGS); \
        } else if (!RECOMP_EH_MISS(_va)) { \
            RECOMP_FLAGS_OUT(); \
            RECOMP_REGS_OUT(); \
            skyrecom_fatal_unresolved_target(_va, g_cur_func, SKYRECOM_PATCH_CALL_ITAIL, \
                                             "RECOMP_ITAIL: unresolved guest tail target"); \
        } \
        SKYRECOM_AOT_RET(); \
    } \
} while (0)
#else
#define RECOMP_ITAIL(target_va) do { \
    uint32_t _va = (uint32_t)(target_va); \
    if (_va == RECOMP_RETADDR) { \
        RECOMP_FLAGS_OUT(); \
        RECOMP_REGS_OUT(); \
    } else { \
        RECOMP_ICALL_TRACE(_va); \
        recomp_func_t _fn = RECOMP_RESOLVE_SITE(_va); \
        if (_fn) { \
            RECOMP_FLAGS_OUT(); \
            RECOMP_REGS_OUT(); \
            RECOMP_TAIL_CALL(_fn); \
        } else if (!RECOMP_EH_MISS(_va)) { \
            RECOMP_FLAGS_OUT(); \
            RECOMP_REGS_OUT(); \
            skyrecom_fatal_unresolved_target(_va, g_cur_func, SKYRECOM_PATCH_CALL_ITAIL, \
                                             "RECOMP_ITAIL: unresolved guest tail target"); \
        } \
    } \
} while (0)
#endif

#undef RECOMP_RET_JUMP
#define RECOMP_RET_JUMP(target_va) RECOMP_ITAIL(target_va)

/* ============================================================================
 * 4. Per-Thread CPUID Macro
 * ============================================================================ */
#undef CPUID
#ifdef RECOMP_GENERATED_CODE
#define CPUID(a, b, c, d) do { \
    uint32_t _leaf = (uint32_t)(a), _sub = (uint32_t)(c); \
    RECOMP_REGS_OUT(); \
    skyrecom_cpuid_ctx(_cpu, _leaf, _sub); \
    RECOMP_REGS_IN(); \
} while (0)
#else
#define CPUID(a, b, c, d) do { \
    uint32_t _leaf = (uint32_t)(a), _sub = (uint32_t)(c); \
    RECOMP_REGS_OUT(); \
    skyrecom_cpuid_ctx(skyrecom_cpu_ctx(), _leaf, _sub); \
    RECOMP_REGS_IN(); \
} while (0)
#endif

/* ============================================================================
 * 5. Fase B: Safe NEON movmskps/movmskpd (immune to LLVM 21 SLPVectorizer
 *    <2 x i32> lshr 31 -> poison bug) + Inline Hot Kernel32 Atomics/TLS
 * ============================================================================ */
#if defined(__aarch64__)
#include <arm_neon.h>
static __attribute__((always_inline)) inline uint32_t recomp_movmskps_u32x4(const uint32_t u[4]) {
    static const uint32_t kSignBits[4] = { 1u, 2u, 4u, 8u };
    int32x4_t v = vld1q_s32((const int32_t*)u);
    uint32x4_t neg = vcltq_s32(v, vdupq_n_s32(0));
    return vaddvq_u32(vandq_u32(neg, vld1q_u32(kSignBits)));
}

/* Wave 11: Direct 128-bit ARM64 NEON packed SSE helpers (100% IEEE-754 & x86 NaN/bit exact) */
typedef float    recomp_v4f_t __attribute__((vector_size(16)));
typedef uint32_t recomp_v4u_t __attribute__((vector_size(16)));

static __attribute__((always_inline)) inline recomp_v4f_t recomp_x2f(xmm_t v) {
    recomp_v4f_t r; memcpy(&r, &v, 16); return r;
}
static __attribute__((always_inline)) inline xmm_t recomp_f2x(recomp_v4f_t v) {
    xmm_t r; memcpy(&r, &v, 16); return r;
}
static __attribute__((always_inline)) inline recomp_v4u_t recomp_x2u(xmm_t v) {
    recomp_v4u_t r; memcpy(&r, &v, 16); return r;
}
static __attribute__((always_inline)) inline xmm_t recomp_u2x(recomp_v4u_t v) {
    xmm_t r; memcpy(&r, &v, 16); return r;
}
static __attribute__((always_inline)) inline xmm_t recomp_v4f_add(xmm_t a, xmm_t b) { return recomp_f2x(recomp_x2f(a) + recomp_x2f(b)); }
static __attribute__((always_inline)) inline xmm_t recomp_v4f_sub(xmm_t a, xmm_t b) { return recomp_f2x(recomp_x2f(a) - recomp_x2f(b)); }
static __attribute__((always_inline)) inline xmm_t recomp_v4f_mul(xmm_t a, xmm_t b) { return recomp_f2x(recomp_x2f(a) * recomp_x2f(b)); }
static __attribute__((always_inline)) inline xmm_t recomp_v4f_div(xmm_t a, xmm_t b) { return recomp_f2x(recomp_x2f(a) / recomp_x2f(b)); }
static __attribute__((always_inline)) inline xmm_t recomp_v4f_min(xmm_t a, xmm_t b) {
    /* x86 SSE minps(a, b): (a < b) ? a : b (if either is NaN or +/-0, returns b) */
    float32x4_t va = (float32x4_t)recomp_x2f(a), vb = (float32x4_t)recomp_x2f(b);
    return recomp_f2x((recomp_v4f_t)vbslq_f32(vcltq_f32(va, vb), va, vb));
}
static __attribute__((always_inline)) inline xmm_t recomp_v4f_max(xmm_t a, xmm_t b) {
    /* x86 SSE maxps(a, b): (a > b) ? a : b (if either is NaN or +/-0, returns b) */
    float32x4_t va = (float32x4_t)recomp_x2f(a), vb = (float32x4_t)recomp_x2f(b);
    return recomp_f2x((recomp_v4f_t)vbslq_f32(vcgtq_f32(va, vb), va, vb));
}
static __attribute__((always_inline)) inline xmm_t recomp_v4u_zero(void) { return recomp_u2x((recomp_v4u_t){0u, 0u, 0u, 0u}); }
static __attribute__((always_inline)) inline xmm_t recomp_v4u_xor(xmm_t a, xmm_t b)  { return recomp_u2x(recomp_x2u(a) ^ recomp_x2u(b)); }
static __attribute__((always_inline)) inline xmm_t recomp_v4u_and(xmm_t a, xmm_t b)  { return recomp_u2x(recomp_x2u(a) & recomp_x2u(b)); }
static __attribute__((always_inline)) inline xmm_t recomp_v4u_or(xmm_t a, xmm_t b)   { return recomp_u2x(recomp_x2u(a) | recomp_x2u(b)); }
static __attribute__((always_inline)) inline xmm_t recomp_v4u_andn(xmm_t a, xmm_t b) { return recomp_u2x((~recomp_x2u(a)) & recomp_x2u(b)); }
static __attribute__((always_inline)) inline xmm_t recomp_v4u_zip1(xmm_t a, xmm_t b) {
    return recomp_u2x((recomp_v4u_t)vzip1q_u32((uint32x4_t)recomp_x2u(a), (uint32x4_t)recomp_x2u(b)));
}
static __attribute__((always_inline)) inline xmm_t recomp_v4u_zip2(xmm_t a, xmm_t b) {
    return recomp_u2x((recomp_v4u_t)vzip2q_u32((uint32x4_t)recomp_x2u(a), (uint32x4_t)recomp_x2u(b)));
}
#define recomp_v4u_splat(a, k) recomp_u2x((recomp_v4u_t)vdupq_laneq_u32((uint32x4_t)recomp_x2u(a), (k)))
#define recomp_v4u_shuf(a, b, i0, i1, i2, i3) recomp_u2x(__builtin_shufflevector(recomp_x2u(a), recomp_x2u(b), i0, i1, i2, i3))
#else
static __attribute__((always_inline)) inline uint32_t recomp_movmskps_u32x4(const uint32_t u[4]) {
    return ((u[0] >> 31) & 1u) | (((u[1] >> 31) & 1u) << 1)
         | (((u[2] >> 31) & 1u) << 2) | (((u[3] >> 31) & 1u) << 3);
}
static __attribute__((always_inline)) inline xmm_t recomp_v4f_add(xmm_t a, xmm_t b) { xmm_t r; for (int i=0;i<4;++i) r.f32[i]=a.f32[i]+b.f32[i]; return r; }
static __attribute__((always_inline)) inline xmm_t recomp_v4f_sub(xmm_t a, xmm_t b) { xmm_t r; for (int i=0;i<4;++i) r.f32[i]=a.f32[i]-b.f32[i]; return r; }
static __attribute__((always_inline)) inline xmm_t recomp_v4f_mul(xmm_t a, xmm_t b) { xmm_t r; for (int i=0;i<4;++i) r.f32[i]=a.f32[i]*b.f32[i]; return r; }
static __attribute__((always_inline)) inline xmm_t recomp_v4f_div(xmm_t a, xmm_t b) { xmm_t r; for (int i=0;i<4;++i) r.f32[i]=a.f32[i]/b.f32[i]; return r; }
static __attribute__((always_inline)) inline xmm_t recomp_v4f_min(xmm_t a, xmm_t b) { xmm_t r; for (int i=0;i<4;++i) r.f32[i]=(a.f32[i]<b.f32[i])?a.f32[i]:b.f32[i]; return r; }
static __attribute__((always_inline)) inline xmm_t recomp_v4f_max(xmm_t a, xmm_t b) { xmm_t r; for (int i=0;i<4;++i) r.f32[i]=(a.f32[i]>b.f32[i])?a.f32[i]:b.f32[i]; return r; }
static __attribute__((always_inline)) inline xmm_t recomp_v4u_zero(void) { xmm_t r; r.u64[0]=0ull; r.u64[1]=0ull; return r; }
static __attribute__((always_inline)) inline xmm_t recomp_v4u_xor(xmm_t a, xmm_t b)  { xmm_t r; for (int i=0;i<4;++i) r.u32[i]=a.u32[i]^b.u32[i]; return r; }
static __attribute__((always_inline)) inline xmm_t recomp_v4u_and(xmm_t a, xmm_t b)  { xmm_t r; for (int i=0;i<4;++i) r.u32[i]=a.u32[i]&b.u32[i]; return r; }
static __attribute__((always_inline)) inline xmm_t recomp_v4u_or(xmm_t a, xmm_t b)   { xmm_t r; for (int i=0;i<4;++i) r.u32[i]=a.u32[i]|b.u32[i]; return r; }
static __attribute__((always_inline)) inline xmm_t recomp_v4u_andn(xmm_t a, xmm_t b) { xmm_t r; for (int i=0;i<4;++i) r.u32[i]=(~a.u32[i])&b.u32[i]; return r; }
static __attribute__((always_inline)) inline xmm_t recomp_v4u_zip1(xmm_t a, xmm_t b) { xmm_t r; r.u32[0]=a.u32[0]; r.u32[1]=b.u32[0]; r.u32[2]=a.u32[1]; r.u32[3]=b.u32[1]; return r; }
static __attribute__((always_inline)) inline xmm_t recomp_v4u_zip2(xmm_t a, xmm_t b) { xmm_t r; r.u32[0]=a.u32[2]; r.u32[1]=b.u32[2]; r.u32[2]=a.u32[3]; r.u32[3]=b.u32[3]; return r; }
static __attribute__((always_inline)) inline xmm_t recomp_v4u_splat_fn(xmm_t a, int k) { xmm_t r; uint32_t v=a.u32[k]; r.u32[0]=v; r.u32[1]=v; r.u32[2]=v; r.u32[3]=v; return r; }
static __attribute__((always_inline)) inline xmm_t recomp_v4u_shuf_fn(xmm_t a, xmm_t b, int i0, int i1, int i2, int i3) {
    xmm_t r; int idx[4]={i0,i1,i2,i3};
    for (int k=0;k<4;++k) r.u32[k]=(idx[k]<4)?a.u32[idx[k]]:b.u32[idx[k]-4];
    return r;
}
#define recomp_v4u_splat(a, k) recomp_v4u_splat_fn((a), (k))
#define recomp_v4u_shuf(a, b, i0, i1, i2, i3) recomp_v4u_shuf_fn((a), (b), (i0), (i1), (i2), (i3))
#endif

static __attribute__((always_inline)) inline uint32_t recomp_movmskpd_u64x2(const uint64_t u[2]) {
    return (uint32_t)((u[0] >> 63) & 1ull) | (uint32_t)(((u[1] >> 63) & 1ull) << 1);
}

#ifdef RECOMP_GENERATED_CODE
/* Wave 14: Relaxed AddRef (exact ARM64 / C++ std::shared_ptr contract) + AcqRel DecRef!
 * Eliminates cross-core dmb/SEQ_CST stalls in __aarch64_ldadd4_acq_rel (#1 libTESV symbol = 2.49%). */
#define RECOMP_INLINE_INTERLOCKED_INC() do { \
    uint32_t _ia = MEM32(esp); \
    eax = (__builtin_expect(_ia >= 0x10000u, 1)) \
        ? (uint32_t)__atomic_add_fetch((int32_t*)ADDR(_ia), 1, __ATOMIC_RELAXED) : 0u; \
    esp += 4u; \
} while (0)

#define RECOMP_INLINE_INTERLOCKED_DEC() do { \
    uint32_t _ia = MEM32(esp); \
    eax = (__builtin_expect(_ia >= 0x10000u, 1)) \
        ? (uint32_t)__atomic_sub_fetch((int32_t*)ADDR(_ia), 1, __ATOMIC_ACQ_REL) : 0u; \
    esp += 4u; \
} while (0)

#define RECOMP_INLINE_INTERLOCKED_XCHG() do { \
    uint32_t _ia = MEM32(esp); \
    int32_t _iv = (int32_t)MEM32(esp + 4u); \
    eax = (__builtin_expect(_ia >= 0x10000u, 1)) \
        ? (uint32_t)__atomic_exchange_n((int32_t*)ADDR(_ia), _iv, __ATOMIC_ACQ_REL) : 0u; \
    esp += 8u; \
} while (0)

#define RECOMP_INLINE_INTERLOCKED_XADD() do { \
    uint32_t _ia = MEM32(esp); \
    int32_t _iv = (int32_t)MEM32(esp + 4u); \
    eax = (__builtin_expect(_ia >= 0x10000u, 1)) \
        ? (uint32_t)__atomic_fetch_add((int32_t*)ADDR(_ia), _iv, __ATOMIC_ACQ_REL) : 0u; \
    esp += 8u; \
} while (0)

#define RECOMP_INLINE_INTERLOCKED_CMPXCHG() do { \
    uint32_t _ia = MEM32(esp); \
    int32_t _iex = (int32_t)MEM32(esp + 4u); \
    int32_t _icm = (int32_t)MEM32(esp + 8u); \
    if (__builtin_expect(_ia >= 0x10000u, 1)) { \
        __atomic_compare_exchange_n((int32_t*)ADDR(_ia), &_icm, _iex, 0, \
                                    __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); \
        eax = (uint32_t)_icm; \
    } else { \
        eax = 0u; \
    } \
    esp += 12u; \
} while (0)

#define RECOMP_INLINE_TLS_GET_VALUE() do { \
    uint32_t _tidx = MEM32(esp); \
    uint32_t _tva = _cpu->teb_va; \
    if (__builtin_expect(_tva >= 0x10000u && _tidx < 64u, 1)) { \
        MEM32(_tva + 0x34u) = 0u; \
        eax = MEM32(_tva + 0xE10u + _tidx * 4u); \
    } else { \
        eax = skyrecom_tls_get_value32(_tidx); \
    } \
    esp += 4u; \
} while (0)

#define RECOMP_INLINE_GET_CURRENT_TID() do { \
    eax = _cpu->guest_tid; \
} while (0)

#define RECOMP_INLINE_ENTER_CS() do { \
    uint32_t _cs = MEM32(esp); \
    if (__builtin_expect(_cs >= 0x10000u, 1)) { \
        skyrecom_enter_critical_section((struct _WIN32_CRITICAL_SECTION*)ADDR(_cs)); \
    } \
    eax = 0u; \
    esp += 4u; \
} while (0)

#define RECOMP_INLINE_LEAVE_CS() do { \
    uint32_t _cs = MEM32(esp); \
    if (__builtin_expect(_cs >= 0x10000u, 1)) { \
        skyrecom_leave_critical_section((struct _WIN32_CRITICAL_SECTION*)ADDR(_cs)); \
    } \
    eax = 0u; \
    esp += 4u; \
} while (0)

#define RECOMP_INLINE_TRY_ENTER_CS() do { \
    uint32_t _cs = MEM32(esp); \
    eax = (__builtin_expect(_cs >= 0x10000u, 1) && \
           skyrecom_try_enter_critical_section((struct _WIN32_CRITICAL_SECTION*)ADDR(_cs))) ? 1u : 0u; \
    esp += 4u; \
} while (0)
#endif /* RECOMP_GENERATED_CODE */

#endif /* SKYRECOM_RECOMP_TYPES_OVERRIDE_H */
