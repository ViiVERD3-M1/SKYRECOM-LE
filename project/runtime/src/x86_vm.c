#include "x86_vm_internal.h"
#include "skyrecom/x86_jit_arm64.h"
#include "skyrecom/tls.h"
#include "skyrecom/text_patch_tracker.h"
#include <stdlib.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#include <time.h>
#endif

/* ============================================================================
 * Even-Parity Lookup Table for Low 8 Bits (PF = 1 if even number of 1 bits)
 * ============================================================================ */
const uint8_t g_x86_parity_lut[256] = {
    1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1, 0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0,
    0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0, 1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1,
    0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0, 1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1,
    1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1, 0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0,
    0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0, 1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1,
    1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1, 0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0,
    1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1, 0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0,
    0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0, 1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1
};

/* ============================================================================
 * Per-Thread Zero-Copy Zydis Pre-Decoded Instruction Cache + Direct Target Cache
 * Zero memcpy, zero dmb, zero cross-core atomic bouncing per instruction!
 * ============================================================================ */
#define X86_ICACHE_BITS 14u
#define X86_ICACHE_SIZE (1u << X86_ICACHE_BITS) /* 16,384 slots per active VM thread */
#define X86_ICACHE_MASK (X86_ICACHE_SIZE - 1u)

#define VM_DIRECT_NONE   0u
#define VM_DIRECT_LOCAL  1u  /* Direct JMP/CALL staying in VM */
#define VM_DIRECT_BRIDGE 2u  /* Direct raw C Win32/CRT/D3D9/SKSE bridge */
#define VM_DIRECT_AOT    3u  /* Direct unpatched ARM64 AOT function */

typedef struct {
    uint64_t                tag;           /* ((uint64_t)epoch << 32) | eip */
    uint32_t                direct_target; /* Resolved relative JMP/CALL target VA */
    uint8_t                 direct_kind;   /* VM_DIRECT_* */
    uint8_t                 _pad0;
    uint16_t                jit_hits;      /* Per-thread hotness counter for ARM64 JIT */
    recomp_func_t           direct_fn;     /* Cached raw bridge or AOT fn ptr */
    void*                   jit_fn;        /* Cached ARM64 JIT block ptr or INTERP_ONLY */
    ZydisDecodedInstruction insn;
    ZydisDecodedOperand     ops[4];
} x86_icache_slot_t;

static ZydisDecoder             s_decoder;
static int                      s_vm_initialized = 0;
static uint32_t                 s_cache_epoch    = 1u;
static skyrecom_fn_patched_pred_t s_patch_pred   = NULL;

/* Per-thread TLS key for zero-copy icache (allocated lazily only on VM-executing threads) */
#if defined(_WIN32)
static INIT_ONCE s_tls_icache_once = INIT_ONCE_STATIC_INIT;
static DWORD     s_tls_icache_idx  = TLS_OUT_OF_INDEXES;
static BOOL CALLBACK init_tls_icache_key(PINIT_ONCE o, PVOID p, PVOID* c) {
    (void)o; (void)p; (void)c;
    s_tls_icache_idx = TlsAlloc();
    return TRUE;
}
static inline x86_icache_slot_t* vm_get_tls_icache(void) {
    InitOnceExecuteOnce(&s_tls_icache_once, init_tls_icache_key, NULL, NULL);
    if (s_tls_icache_idx == TLS_OUT_OF_INDEXES) return NULL;
    x86_icache_slot_t* tbl = (x86_icache_slot_t*)TlsGetValue(s_tls_icache_idx);
    if (__builtin_expect(tbl == NULL, 0)) {
        tbl = (x86_icache_slot_t*)calloc(X86_ICACHE_SIZE, sizeof(x86_icache_slot_t));
        if (tbl) TlsSetValue(s_tls_icache_idx, tbl);
    }
    return tbl;
}
#else
static pthread_once_t s_tls_icache_once = PTHREAD_ONCE_INIT;
static pthread_key_t  s_tls_icache_key;
static int            s_tls_icache_ready = 0;
static void free_tls_icache(void* ptr) { free(ptr); }
static void init_tls_icache_key(void) {
    if (pthread_key_create(&s_tls_icache_key, free_tls_icache) == 0) {
        s_tls_icache_ready = 1;
    }
}
static inline x86_icache_slot_t* vm_get_tls_icache(void) {
    pthread_once(&s_tls_icache_once, init_tls_icache_key);
    if (__builtin_expect(!s_tls_icache_ready, 0)) return NULL;
    x86_icache_slot_t* tbl = (x86_icache_slot_t*)pthread_getspecific(s_tls_icache_key);
    if (__builtin_expect(tbl == NULL, 0)) {
        tbl = (x86_icache_slot_t*)calloc(X86_ICACHE_SIZE, sizeof(x86_icache_slot_t));
        if (tbl) pthread_setspecific(s_tls_icache_key, tbl);
    }
    return tbl;
}
#endif

/* Telemetry */
static uint64_t s_stat_insns        = 0u;
static uint64_t s_stat_cache_hits   = 0u;
static uint64_t s_stat_cache_misses = 0u;
static uint64_t s_stat_aot_calls    = 0u;
static uint64_t s_stat_bridge_calls = 0u;
static uint32_t s_stat_fault_eip    = 0u;
static uint32_t s_stat_fault_mnem   = 0u;

#if !defined(_WIN32) && defined(SKYRECOM_VM_PROF_ENABLED)
/* Zero-loop-overhead 1-in-65536 EIP page profiler (only active when explicitly enabled) */
#define VM_PROF_SLOTS 64u
typedef struct {
    uint32_t page_va;
    uint32_t samples;
} vm_prof_slot_t;
static vm_prof_slot_t s_prof_slots[VM_PROF_SLOTS];
static uint64_t       s_prof_last_ns   = 0u;
static uint64_t       s_prof_last_insns = 0u;
static uint64_t       s_prof_last_aot   = 0u;
static uint64_t       s_prof_last_br    = 0u;

static inline uint64_t vm_now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}
#endif

static __attribute__((noinline)) void vm_prof_sample_and_maybe_report(
    uint32_t eip, uint64_t* local_insns, uint64_t* local_hits, uint64_t* local_misses,
    uint64_t* local_aot, uint64_t* local_br)
{
    if (*local_insns)  { __atomic_fetch_add(&s_stat_insns,        *local_insns,  __ATOMIC_RELAXED); *local_insns  = 0u; }
    if (*local_hits)   { __atomic_fetch_add(&s_stat_cache_hits,   *local_hits,   __ATOMIC_RELAXED); *local_hits   = 0u; }
    if (*local_misses) { __atomic_fetch_add(&s_stat_cache_misses, *local_misses, __ATOMIC_RELAXED); *local_misses = 0u; }
    if (*local_aot)    { __atomic_fetch_add(&s_stat_aot_calls,    *local_aot,    __ATOMIC_RELAXED); *local_aot    = 0u; }
    if (*local_br)     { __atomic_fetch_add(&s_stat_bridge_calls, *local_br,     __ATOMIC_RELAXED); *local_br     = 0u; }

#if !defined(_WIN32) && defined(SKYRECOM_VM_PROF_ENABLED)
    uint32_t page = eip & ~0xFFFu;
    uint32_t h = ((page >> 12) * 0x9E3779B1u) >> 26; /* 0..63 */
    for (uint32_t probe = 0u; probe < 8u; ++probe) {
        uint32_t i = (h + probe) & (VM_PROF_SLOTS - 1u);
        uint32_t cur = __atomic_load_n(&s_prof_slots[i].page_va, __ATOMIC_RELAXED);
        if (cur == page) {
            __atomic_fetch_add(&s_prof_slots[i].samples, 1u, __ATOMIC_RELAXED);
            break;
        }
        if (cur == 0u) {
            uint32_t expected = 0u;
            if (__atomic_compare_exchange_n(&s_prof_slots[i].page_va, &expected, page, 0,
                                            __ATOMIC_RELAXED, __ATOMIC_RELAXED) || expected == page) {
                __atomic_fetch_add(&s_prof_slots[i].samples, 1u, __ATOMIC_RELAXED);
                break;
            }
        }
    }

    uint64_t now = vm_now_ns();
    uint64_t prev = __atomic_load_n(&s_prof_last_ns, __ATOMIC_RELAXED);
    if (prev == 0u) {
        __atomic_compare_exchange_n(&s_prof_last_ns, &prev, now, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
        return;
    }
    if (now - prev >= 5000000000ull) {
        if (__atomic_compare_exchange_n(&s_prof_last_ns, &prev, now, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
            uint64_t tot_i = __atomic_load_n(&s_stat_insns, __ATOMIC_RELAXED);
            uint64_t tot_h = __atomic_load_n(&s_stat_cache_hits, __ATOMIC_RELAXED);
            uint64_t tot_m = __atomic_load_n(&s_stat_cache_misses, __ATOMIC_RELAXED);
            uint64_t tot_a = __atomic_load_n(&s_stat_aot_calls, __ATOMIC_RELAXED);
            uint64_t tot_b = __atomic_load_n(&s_stat_bridge_calls, __ATOMIC_RELAXED);
            uint64_t di = tot_i - s_prof_last_insns;
            uint64_t da = tot_a - s_prof_last_aot;
            uint64_t db = tot_b - s_prof_last_br;
            s_prof_last_insns = tot_i;
            s_prof_last_aot   = tot_a;
            s_prof_last_br    = tot_b;

            double dt = (double)(now - prev) * 1e-9;
            double mips = (dt > 0.0) ? ((double)di / dt) * 1e-6 : 0.0;
            double hit_pct = (tot_h + tot_m > 0u) ? (100.0 * (double)tot_h / (double)(tot_h + tot_m)) : 100.0;

            vm_prof_slot_t snap[VM_PROF_SLOTS];
            uint64_t total_samp = 0u;
            for (uint32_t i = 0u; i < VM_PROF_SLOTS; ++i) {
                snap[i].page_va = __atomic_load_n(&s_prof_slots[i].page_va, __ATOMIC_RELAXED);
                snap[i].samples = __atomic_exchange_n(&s_prof_slots[i].samples, 0u, __ATOMIC_RELAXED);
                if (snap[i].samples == 0u) {
                    __atomic_store_n(&s_prof_slots[i].page_va, 0u, __ATOMIC_RELAXED);
                }
                total_samp += snap[i].samples;
            }
            /* Selection-pick top 6 hot pages */
            char topbuf[256];
            int pos = 0;
            for (int k = 0; k < 6 && pos < 220; ++k) {
                int best = -1;
                uint32_t best_s = 0u;
                for (uint32_t i = 0u; i < VM_PROF_SLOTS; ++i) {
                    if (snap[i].samples > best_s) {
                        best_s = snap[i].samples;
                        best = (int)i;
                    }
                }
                if (best < 0 || best_s == 0u) break;
                double pct = total_samp ? (100.0 * (double)best_s / (double)total_samp) : 0.0;
                pos += snprintf(topbuf + pos, sizeof(topbuf) - (size_t)pos,
                                "%s0x%08X(%.0f%%)", k ? " " : "", snap[best].page_va, pct);
                snap[best].samples = 0u;
            }
            if (pos == 0) snprintf(topbuf, sizeof(topbuf), "none");
            skyrecom_jit_stats_t js;
            skyrecom_jit_get_stats(&js);
            fprintf(stderr,
                    "[SKYRECOM:VM:PROF] dt=%.1fs interp=%.2fM (%.2fM/s) hit=%.2f%% aot=%llu br=%llu "
                    "jit[m=%d blk=%llu ent=%llu ch=%llu kb=%llu] | top: %s\n",
                    dt, (double)di * 1e-6, mips, hit_pct,
                    (unsigned long long)da, (unsigned long long)db,
                    js.alloc_mode, (unsigned long long)js.blocks_compiled,
                    (unsigned long long)js.jit_entries, (unsigned long long)js.direct_chains,
                    (unsigned long long)(js.bytes_used >> 10), topbuf);
            fflush(stderr);
        }
    }
#else
    (void)eip;
#endif
}

static inline uint32_t icache_hash(uint32_t eip) {
    return ((eip * 0x9E3779B1u) >> (32u - X86_ICACHE_BITS)) & X86_ICACHE_MASK;
}

static __attribute__((noinline)) int vm_decode_fill_slot(
    x86_vm_state_t* s, x86_icache_slot_t* slot, uint32_t eip, uint32_t epoch)
{
    if (__builtin_expect(eip < SKYRECOM_MIN_VALID_VA || eip >= 0xDE000000u, 0)) {
        return -1;
    }
    const uint8_t* code = (const uint8_t*)vm_ptr(s, eip);
    if (!code) return -1;

    ZydisDecodedInstruction tmp_insn;
    ZydisDecodedOperand     tmp_ops[ZYDIS_MAX_OPERAND_COUNT];
    ZyanStatus st = ZydisDecoderDecodeFull(&s_decoder, code, 15u, &tmp_insn, tmp_ops);
    if (!ZYAN_SUCCESS(st)) {
        return -1;
    }

    slot->insn = tmp_insn;
    uint32_t ncopy = (tmp_insn.operand_count < 4u) ? tmp_insn.operand_count : 4u;
    memset(slot->ops, 0, sizeof(slot->ops));
    if (ncopy > 0u) memcpy(slot->ops, tmp_ops, sizeof(ZydisDecodedOperand) * ncopy);
    slot->direct_kind   = VM_DIRECT_NONE;
    slot->direct_target = 0u;
    slot->direct_fn     = NULL;
    slot->jit_hits      = 0u;
    slot->jit_fn        = skyrecom_jit_lookup_fast(eip);
    slot->tag           = ((uint64_t)epoch << 32) | (uint64_t)eip;
    return 0;
}

/* ============================================================================
 * Exact Integer ALU & Flag Helpers
 * ============================================================================ */
static uint32_t alu_add(x86_vm_state_t* s, uint32_t a, uint32_t b, uint32_t cin, uint32_t bits) {
    uint32_t m = vm_val_mask(bits);
    uint32_t sm = vm_sign_mask(bits);
    uint64_t ua = a & m, ub = b & m;
    uint64_t res = ua + ub + (uint64_t)(cin & 1u);
    uint32_t r = (uint32_t)(res & m);
    uint32_t f = s->eflags & ~(X86_CF | X86_PF | X86_AF | X86_ZF | X86_SF | X86_OF);
    if (res > m) f |= X86_CF;
    if (r == 0u) f |= X86_ZF;
    if (r & sm)  f |= X86_SF;
    if (g_x86_parity_lut[r & 0xFFu]) f |= X86_PF;
    if (((ua ^ ub ^ r) & 0x10u) != 0u) f |= X86_AF;
    if (((~(ua ^ ub) & (ua ^ r)) & sm) != 0u) f |= X86_OF;
    s->eflags = f;
    return r;
}

static uint32_t alu_sub(x86_vm_state_t* s, uint32_t a, uint32_t b, uint32_t bin, uint32_t bits) {
    uint32_t m = vm_val_mask(bits);
    uint32_t sm = vm_sign_mask(bits);
    uint64_t ua = a & m, ub = b & m;
    uint64_t res = ua - ub - (uint64_t)(bin & 1u);
    uint32_t r = (uint32_t)(res & m);
    uint32_t f = s->eflags & ~(X86_CF | X86_PF | X86_AF | X86_ZF | X86_SF | X86_OF);
    if (ua < ub + (uint64_t)(bin & 1u)) f |= X86_CF;
    if (r == 0u) f |= X86_ZF;
    if (r & sm)  f |= X86_SF;
    if (g_x86_parity_lut[r & 0xFFu]) f |= X86_PF;
    if (((ua ^ ub ^ r) & 0x10u) != 0u) f |= X86_AF;
    if ((((ua ^ ub) & (ua ^ r)) & sm) != 0u) f |= X86_OF;
    s->eflags = f;
    return r;
}

static uint32_t alu_logic(x86_vm_state_t* s, uint32_t r, uint32_t bits) {
    uint32_t m = vm_val_mask(bits);
    r &= m;
    s->eflags &= ~(X86_CF | X86_OF | X86_AF);
    vm_set_zsp(s, r, bits);
    return r;
}

/* Per-thread Win32 x86-32 SEH state (zero ABI change to SKYRECOM_CPU_CONTEXT, zero locks) */
#define RECOMP_SEH_RET_BASE 0xF00D0000u
#define RECOMP_SEH_RET_MASK 0xFFFFF000u
static _Thread_local uint32_t t_seh_unwound      = 0u;
static _Thread_local uint32_t t_seh_redirect_eip = 0u;
static _Thread_local uint32_t t_seh_hit_stop_ret = 0u;
static _Thread_local uint32_t t_seh_depth        = 0u;
static uint32_t               s_seh_log_count    = 0u;

static inline int vm_is_seh_stop_ret(uint32_t va) {
    return (va & RECOMP_SEH_RET_MASK) == RECOMP_SEH_RET_BASE;
}

static inline int vm_match_stop_ret(uint32_t va, uint32_t stop_ret, int* out_hit_vm_ret) {
    if (__builtin_expect(va == RECOMP_VM_RETADDR, 0)) {
        if (out_hit_vm_ret) *out_hit_vm_ret = 1;
        return 1;
    }
    if (__builtin_expect(stop_ret != 0u && va == stop_ret, 0)) {
        if (out_hit_vm_ret) *out_hit_vm_ret = 0;
        return 1;
    }
    if (__builtin_expect(vm_is_seh_stop_ret(va), 0)) {
        /* Outer SEH stop sentinel reached inside a nested vm_run_core: unwind to that frame */
        t_seh_hit_stop_ret = va;
        t_seh_unwound = 1u;
        if (out_hit_vm_ret) *out_hit_vm_ret = 0;
        return 1;
    }
    return 0;
}

/* ============================================================================
 * Bidirectional Transfer Helper (VM -> Win32 Bridge / AOT / Nested VM)
 * ============================================================================ */
static int vm_transfer_target(x86_vm_state_t* s, uint32_t target, uint32_t next_eip, int is_call,
                              uint32_t stop_ret,
                              uint8_t* out_kind, recomp_func_t* out_fn,
                              uint64_t* local_aot, uint64_t* local_br) {
    if (out_kind) *out_kind = VM_DIRECT_NONE;
    if (out_fn)   *out_fn   = NULL;

    if (target == RECOMP_VM_RETADDR || (stop_ret != 0u && target == stop_ret) || vm_is_seh_stop_ret(target)) {
        if (vm_is_seh_stop_ret(target) && target != stop_ret) {
            t_seh_hit_stop_ret = target;
            t_seh_unwound = 1u;
        }
        s->eip = target;
        return 1; /* Clean return to caller */
    }
    if (__builtin_expect(target < SKYRECOM_MIN_VALID_VA, 0)) {
        fprintf(stderr,
                "[SKYRECOM:VM:FAULT] %s to NULL/invalid VA=0x%08X from EIP=0x%08X "
                "(eax=%08X ecx=%08X edx=%08X esp=%08X)\n",
                is_call ? "CALL" : "JMP", target, s->eip,
                SKYRECOM_REG_EAX(s->ctx), SKYRECOM_REG_ECX(s->ctx),
                SKYRECOM_REG_EDX(s->ctx), SKYRECOM_REG_ESP(s->ctx));
        fflush(stderr);
        s_stat_fault_eip  = s->eip;
        s_stat_fault_mnem = 0xFFFF0002u;
        return -1;
    }

    /* 1. Diagnostic unbridged import thunk? */
    if (__builtin_expect(target >= SKYRECOM_UNBRIDGED_THUNK_BASE &&
                         target < SKYRECOM_UNBRIDGED_THUNK_LIMIT, 0)) {
        const char* lbl = skyrecom_win32_get_unbridged_label(target);
        fprintf(stderr, "[SKYRECOM:VM:FATAL] Unbridged import '%s' called from EIP=0x%08X (VA=0x%08X)\n",
                lbl ? lbl : "?", s->eip, target);
        fflush(stderr);
        s_stat_fault_eip = s->eip;
        s_stat_fault_mnem = 0xFFFF0001u;
        return -1;
    }

    /* 2. Direct raw C Win32 / CRT / D3D9 / SKSE bridge? */
    recomp_func_t raw_br = skyrecom_dispatcher_lookup_raw_bridge(target);
    if (raw_br != NULL) {
        if (out_kind) *out_kind = VM_DIRECT_BRIDGE;
        if (out_fn)   *out_fn   = raw_br;
        if (local_br) (*local_br)++;
        uint32_t saved_cur = s->ctx->cur_func;
        s->ctx->cur_func = target;
        if (is_call) {
            vm_push32(s, next_eip);
            raw_br();
            s->ctx->cur_func = saved_cur;
            if (__builtin_expect((t_seh_unwound | t_seh_redirect_eip) != 0u, 0)) {
                if (t_seh_unwound != 0u) {
                    s->eip = RECOMP_VM_RETADDR;
                    return 1;
                }
                uint32_t redir = t_seh_redirect_eip;
                t_seh_redirect_eip = 0u;
                s->eip = redir;
                return (redir == RECOMP_VM_RETADDR || (stop_ret != 0u && redir == stop_ret)) ? 1 : 0;
            }
            s->eip = next_eip;
        } else {
            /* Tail JMP into Win32/CRT import (e.g. MSVC jmp [__imp__free] or jmp [RtlUnwind]):
             * Bridge pops the caller's return address at [ESP] (+ stdcall args). */
            uint32_t ret_va = vm_rd32(s, SKYRECOM_REG_ESP(s->ctx));
            raw_br();
            s->ctx->cur_func = saved_cur;
            if (__builtin_expect((t_seh_unwound | t_seh_redirect_eip) != 0u, 0)) {
                if (t_seh_unwound != 0u) {
                    s->eip = RECOMP_VM_RETADDR;
                    return 1;
                }
                uint32_t redir = t_seh_redirect_eip;
                t_seh_redirect_eip = 0u;
                s->eip = redir;
                return (redir == RECOMP_VM_RETADDR || (stop_ret != 0u && redir == stop_ret)) ? 1 : 0;
            }
            if (ret_va == RECOMP_VM_RETADDR || (stop_ret != 0u && ret_va == stop_ret) || vm_is_seh_stop_ret(ret_va)) {
                if (vm_is_seh_stop_ret(ret_va) && ret_va != stop_ret) {
                    t_seh_hit_stop_ret = ret_va;
                    t_seh_unwound = 1u;
                }
                s->eip = ret_va;
                return 1;
            }
            s->eip = ret_va;
        }
        return 0;
    }

    /* 3. Unpatched native ARM64 AOT function (libTESV.so / libskyrecom_bink_aot.so)?
     * CRITICAL INVARIANT: Only dispatch to AOT on CALL (is_call != 0), where [ESP] is
     * pushed as RECOMP_VM_RETADDR by us. NEVER dispatch a JMP (is_call == 0) into AOT:
     * PCRecomp registers mid-function basic-block continuations (e.g. sub_006EBCEE inside
     * sub_006EBC10) in dispatch_table_gen.c where [ESP] holds a saved callee register or
     * local slot — NOT a return address — so overwriting [ESP] with RECOMP_VM_RETADDR
     * corrupts saved registers and hijacks the return EIP! */
    if (is_call && !skyrecom_pe_dll_is_exec_va(target)) {
        skyrecom_fn_patched_pred_t pred = __atomic_load_n(&s_patch_pred, __ATOMIC_ACQUIRE);
        int is_patched = 0;
        if (pred != NULL) {
            /* O(1) entry-bitmap fast path for TESV.exe .text avoids binary search over 83k entries! */
            if (__builtin_expect(pred == skyrecom_text_patch_is_fn_patched &&
                                 target >= SKYRECOM_TEXT_BASE_VA && target < SKYRECOM_TEXT_END_VA, 1)) {
                uint32_t eidx = (target - SKYRECOM_TEXT_BASE_VA) >> SKYRECOM_TEXT_ENTRY_SHIFT;
                if (__builtin_expect((g_skyrecom_text_entry_bm[eidx >> 3] & (1u << (eidx & 7u))) != 0u, 0)) {
                    is_patched = pred(target);
                }
            } else {
                is_patched = pred(target);
            }
        }
        if (!is_patched) {
            recomp_func_t aot_fn = skyrecom_dispatcher_lookup_aot_only(target);
            if (aot_fn != NULL) {
                if (out_kind) *out_kind = VM_DIRECT_AOT;
                if (out_fn)   *out_fn   = aot_fn;
                if (local_aot) (*local_aot)++;
                uint32_t saved_cur = s->ctx->cur_func;
                s->ctx->cur_func = target;
                s->ctx->flag_cf  = (s->eflags & X86_CF) ? 1u : 0u;
                if (is_call) {
                    vm_push32(s, RECOMP_VM_RETADDR);
                    skyrecom_aot_invoke_pinned(aot_fn);
                    s->ctx->cur_func = saved_cur;
                    s->eip = next_eip;
                } else {
                    uint32_t sp = SKYRECOM_REG_ESP(s->ctx);
                    uint32_t orig_ret = vm_rd32(s, sp);
                    vm_wr32(s, sp, RECOMP_VM_RETADDR);
                    skyrecom_aot_invoke_pinned(aot_fn);
                    s->ctx->cur_func = saved_cur;
                    if (orig_ret == RECOMP_VM_RETADDR || (stop_ret != 0u && orig_ret == stop_ret)) {
                        s->eip = orig_ret;
                        return 1;
                    }
                    s->eip = orig_ret;
                }
                return 0;
            }
        }
    }

    /* 4. Stay inside SKYRECOM-PE32-VM (loaded PE32 DLL, patched TESV.exe function, or heap trampoline) */
    if (out_kind) *out_kind = VM_DIRECT_LOCAL;
    if (is_call) {
        vm_push32(s, next_eip);
    }
    s->eip = target;
    return 0;
}

static int vm_seh_raise_internal(uint32_t code, uint32_t flags, uint32_t argc,
                                 uint32_t argv_va, uint32_t hw_fault_eip);

#if defined(__aarch64__) && !defined(_WIN32)
__attribute__((cold, noinline))
static int vm_handle_jit_fault(SKYRECOM_CPU_CONTEXT* ctx, x86_vm_state_t* st) {
    uint32_t fault_eip = st->eip;
    uint32_t fault_va  = 0u;
    skyrecom_jit_consume_fault(ctx, &fault_eip, &fault_va);
    ctx->flag_cf = (st->eflags & X86_CF) ? 1u : 0u;

    uint32_t argv_va = (SKYRECOM_REG_ESP(ctx) - 1088u) & ~15u;
    uint32_t* av = (uint32_t*)guest_to_host_checked(argv_va, 8u, 1);
    if (av) {
        av[0] = 0u;       /* 0 = read/access violation */
        av[1] = fault_va; /* inaccessible guest virtual address */
    }
    int seh_rc = vm_seh_raise_internal(0xC0000005u /* STATUS_ACCESS_VIOLATION */,
                                       0u, 2u, argv_va, fault_eip ? fault_eip : st->eip);
    if (seh_rc == 1) {
        return 1;
    }
    if (seh_rc == 2) {
        st->eflags = X86_RES | (ctx->flag_cf ? X86_CF : 0u);
        if (t_seh_redirect_eip != 0u) {
            st->eip = t_seh_redirect_eip;
            t_seh_redirect_eip = 0u;
        } else {
            st->eip = fault_eip;
        }
        return 2;
    }
    /* Unhandled real fault: log and re-trigger outside JIT so crash handler emits full report */
    fprintf(stderr, "[SKYRECOM:SEH] Unhandled JIT Access Violation at eip=0x%08X fault_va=0x%08X esp=0x%08X\n",
            fault_eip, fault_va, SKYRECOM_REG_ESP(ctx));
    fflush(stderr);
    volatile uint8_t sink = *(volatile uint8_t*)(st->mem_base + (uintptr_t)fault_va);
    (void)sink;
    return 0;
}
#endif

/* ============================================================================
 * Core Execution Loop
 * ============================================================================ */
static int vm_run_core(uint32_t entry_eip, uint32_t stop_ret, int* out_hit_vm_ret) {
    if (out_hit_vm_ret) *out_hit_vm_ret = 0;
    if (!s_vm_initialized) {
        if (skyrecom_x86_vm_init() != 0) return -1;
    }

    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    x86_vm_state_t st;
    st.ctx      = ctx;
    st.eip      = entry_eip;
    st.eflags   = X86_RES | (ctx->flag_cf ? X86_CF : 0u);
    st._pad     = 0u;
    st.mem_base = (uintptr_t)g_mem_base;

#if defined(__aarch64__) && !defined(_WIN32)
    /* Ultra-fast JIT entry: bypasses pthread_once/getspecific and the 9 MiB TLS icache
     * for already-compiled hot SKSE/hook functions that return directly via RECOMP_VM_RETADDR. */
    int skip_jit_once = 0;
    {
        void* fast_jfn = skyrecom_jit_lookup_fast(entry_eip);
        if (__builtin_expect(fast_jfn != NULL, 1)) {
            uint32_t next_va = skyrecom_jit_run_block(fast_jfn, ctx, st.mem_base, &st.eflags);
            if (__builtin_expect(next_va == SKYRECOM_JIT_FAULT_SENTINEL, 0)) {
                int frc = vm_handle_jit_fault(ctx, &st);
                if (frc == 1) {
                    if (t_seh_unwound != 0u) {
                        if (t_seh_hit_stop_ret != 0u) {
                            if (stop_ret != 0u && t_seh_hit_stop_ret == stop_ret) {
                                t_seh_hit_stop_ret = 0u;
                                t_seh_unwound = 0u;
                                if (out_hit_vm_ret) *out_hit_vm_ret = 0;
                            } else {
                                if (out_hit_vm_ret) *out_hit_vm_ret = 0;
                                if (stop_ret == 0u) {
                                    t_seh_hit_stop_ret = 0u;
                                    t_seh_unwound = 0u;
                                }
                            }
                        } else {
                            if (out_hit_vm_ret) *out_hit_vm_ret = 1;
                            if (stop_ret == 0u) t_seh_unwound = 0u;
                        }
                    }
                    ctx->flag_cf = (st.eflags & X86_CF) ? 1u : 0u;
                    return 0;
                }
            } else if (__builtin_expect(vm_match_stop_ret(next_va, stop_ret, out_hit_vm_ret), 1)) {
                ctx->flag_cf = (st.eflags & X86_CF) ? 1u : 0u;
                return 0;
            } else if (__builtin_expect(next_va != entry_eip, 1)) {
                st.eip = next_va;
            } else {
                skip_jit_once = 1;
            }
        }
    }
#endif

    x86_icache_slot_t* tls_icache = vm_get_tls_icache();
    x86_icache_slot_t  fallback_slot;
    uint32_t epoch        = __atomic_load_n(&s_cache_epoch, __ATOMIC_ACQUIRE);
    uint64_t local_insns  = 0u;
    uint64_t local_hits   = 0u;
    uint64_t local_misses = 0u;
    uint64_t local_aot    = 0u;
    uint64_t local_br     = 0u;
    uint32_t trace_eip[8] = { 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u };
    uint32_t trace_pos    = 0u;
    uint32_t last_jit_eip = 0u;
    int      came_from_jit = 0;

    for (;;) {
        const uint32_t cur_eip = st.eip;
        if (__builtin_expect(vm_match_stop_ret(cur_eip, stop_ret, out_hit_vm_ret), 0)) {
            break;
        }

        const uint64_t want_tag = ((uint64_t)epoch << 32) | (uint64_t)cur_eip;
        x86_icache_slot_t* slot = __builtin_expect(tls_icache != NULL, 1)
                                  ? &tls_icache[icache_hash(cur_eip)]
                                  : &fallback_slot;

        if (__builtin_expect(slot->tag != want_tag, 0)) {
            /* Cold-path guard: trap jumps into pure PAGE_READWRITE data (e.g. TLS/heap, non-DLL) BEFORE walking zeros! */
            if (__builtin_expect(cur_eip >= 0x20000000u && !skyrecom_pe_dll_is_exec_va(cur_eip), 0)) {
                uint32_t rb = 0u, rs = 0u, rp = 0u; int rc_hit = 0;
                int rok = skyrecom_memory_describe_va_lockfree(cur_eip, &rb, &rs, &rp, &rc_hit);
                if (rok && (rp & 0xFFu) == PAGE_READWRITE) {
                    uint32_t esp_v = SKYRECOM_REG_ESP(ctx);
                    fprintf(stderr,
                            "[SKYRECOM:VM:NONEXEC] Jumped to RW-only data EIP=0x%08X entry=0x%08X cur_func=0x%08X from_jit=%d last_jit=0x%08X tid=%u\n"
                            "  Trace[-8..-1]: %08X %08X %08X %08X %08X %08X %08X %08X\n"
                            "  Regs: EAX=%08X ECX=%08X EDX=%08X EBX=%08X ESP=%08X EBP=%08X ESI=%08X EDI=%08X\n"
                            "  Region(EIP): base=0x%08X size=0x%08X prot=0x%X commit=%d\n",
                            cur_eip, entry_eip, ctx->cur_func, came_from_jit, last_jit_eip, ctx->guest_tid,
                            trace_eip[(trace_pos - 8u) & 7u], trace_eip[(trace_pos - 7u) & 7u],
                            trace_eip[(trace_pos - 6u) & 7u], trace_eip[(trace_pos - 5u) & 7u],
                            trace_eip[(trace_pos - 4u) & 7u], trace_eip[(trace_pos - 3u) & 7u],
                            trace_eip[(trace_pos - 2u) & 7u], trace_eip[(trace_pos - 1u) & 7u],
                            SKYRECOM_REG_EAX(ctx), SKYRECOM_REG_ECX(ctx), SKYRECOM_REG_EDX(ctx), SKYRECOM_REG_EBX(ctx),
                            esp_v, SKYRECOM_REG_EBP(ctx), SKYRECOM_REG_ESI(ctx), SKYRECOM_REG_EDI(ctx),
                            rb, rs, rp, rc_hit);
                    if (esp_v >= 0x20000u && skyrecom_memory_is_readable(esp_v - 16u, 48u)) {
                        const uint32_t* sp32 = (const uint32_t*)vm_ptr(&st, esp_v - 16u);
                        fprintf(stderr, "  Stack[ESP-16..+28]: %08X %08X %08X %08X | %08X %08X %08X %08X %08X %08X %08X %08X\n",
                                sp32[0], sp32[1], sp32[2], sp32[3],
                                sp32[4], sp32[5], sp32[6], sp32[7],
                                sp32[8], sp32[9], sp32[10], sp32[11]);
                    }
                    fflush(stderr);
                    return -1;
                }
            }
            if (__builtin_expect(vm_decode_fill_slot(&st, slot, cur_eip, epoch) != 0, 0)) {
                s_stat_fault_eip  = cur_eip;
                s_stat_fault_mnem = 0xFFFFFFFFu;
                uint32_t rb = 0u, rs = 0u, rp = 0u; int rc_hit = 0;
                int rok = skyrecom_memory_describe_va_lockfree(cur_eip, &rb, &rs, &rp, &rc_hit);
                fprintf(stderr,
                        "[SKYRECOM:VM:FAULT] Decode failed at EIP=0x%08X entry=0x%08X cur_func=0x%08X from_jit=%d last_jit=0x%08X\n"
                        "  Trace[-8..-1]: %08X %08X %08X %08X %08X %08X %08X %08X\n"
                        "  Regs: EAX=%08X ECX=%08X EDX=%08X EBX=%08X ESP=%08X EBP=%08X ESI=%08X EDI=%08X\n"
                        "  Region(EIP): hit=%d base=0x%08X size=0x%08X prot=0x%X commit=%d\n",
                        cur_eip, entry_eip, ctx->cur_func, came_from_jit, last_jit_eip,
                        trace_eip[(trace_pos - 8u) & 7u], trace_eip[(trace_pos - 7u) & 7u],
                        trace_eip[(trace_pos - 6u) & 7u], trace_eip[(trace_pos - 5u) & 7u],
                        trace_eip[(trace_pos - 4u) & 7u], trace_eip[(trace_pos - 3u) & 7u],
                        trace_eip[(trace_pos - 2u) & 7u], trace_eip[(trace_pos - 1u) & 7u],
                        SKYRECOM_REG_EAX(ctx), SKYRECOM_REG_ECX(ctx), SKYRECOM_REG_EDX(ctx), SKYRECOM_REG_EBX(ctx),
                        SKYRECOM_REG_ESP(ctx), SKYRECOM_REG_EBP(ctx), SKYRECOM_REG_ESI(ctx), SKYRECOM_REG_EDI(ctx),
                        rok, rb, rs, rp, rc_hit);
                if (skyrecom_memory_is_readable(cur_eip, 16u)) {
                    const uint8_t* b = (const uint8_t*)vm_ptr(&st, cur_eip);
                    fprintf(stderr, "  Bytes@EIP: %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X\n",
                            b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
                            b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
                }
                fflush(stderr);
                vm_prof_sample_and_maybe_report(cur_eip, &local_insns, &local_hits, &local_misses, &local_aot, &local_br);
                return -1;
            }
            local_misses++;
        } else {
            local_hits++;
        }
        trace_eip[trace_pos++ & 7u] = cur_eip;
        came_from_jit = 0;

#if defined(__aarch64__) && !defined(_WIN32)
        if (__builtin_expect(!skip_jit_once, 1)) {
            void* jfn = slot->jit_fn;
            if (__builtin_expect(jfn == NULL, 0)) {
                uint16_t hits = ++slot->jit_hits;
                if (hits == 4u) {
                    /* Fast zero-lock adopt if another thread already compiled this block */
                    jfn = skyrecom_jit_lookup_fast(cur_eip);
                    if (jfn) slot->jit_fn = jfn;
                } else if (hits >= 16u) {
                    jfn = skyrecom_jit_get_or_compile(cur_eip, st.mem_base);
                    slot->jit_fn = jfn ? jfn : SKYRECOM_JIT_INTERP_ONLY;
                }
            }
            if (__builtin_expect(jfn != NULL && jfn != SKYRECOM_JIT_INTERP_ONLY, 1)) {
                uint32_t next_va = skyrecom_jit_run_block(jfn, ctx, st.mem_base, &st.eflags);
                epoch = __atomic_load_n(&s_cache_epoch, __ATOMIC_ACQUIRE);
                if (__builtin_expect(next_va == SKYRECOM_JIT_FAULT_SENTINEL, 0)) {
                    int frc = vm_handle_jit_fault(ctx, &st);
                    if (frc == 1) goto done_ok;
                    if (frc == 2) continue;
                }
                if (__builtin_expect(next_va != cur_eip, 1)) {
                    last_jit_eip = cur_eip;
                    came_from_jit = 1;
                    st.eip = next_va;
                    continue;
                }
                /* next_va == cur_eip: JIT bailed out on an indirect CALL/JMP to AOT/Win32 bridge;
                 * fall through to execute that single instruction in the interpreter! */
            }
        } else {
            skip_jit_once = 0;
        }
#endif

        const ZydisDecodedInstruction* insn = &slot->insn;
        const ZydisDecodedOperand*     ops  = slot->ops;

        local_insns++;
#ifdef SKYRECOM_VM_PROF_ENABLED
        if (__builtin_expect((local_insns & 0xFFFFu) == 0u, 0)) {
            vm_prof_sample_and_maybe_report(cur_eip, &local_insns, &local_hits, &local_misses, &local_aot, &local_br);
        }
#endif

        const uint32_t next_eip = cur_eip + (uint32_t)insn->length;
        const ZydisMnemonic m   = insn->mnemonic;
        const int has_lock      = (insn->attributes & ZYDIS_ATTRIB_HAS_LOCK) != 0u;

        switch (m) {
            /* ==================== NOP / Hints / Flags ==================== */
            case ZYDIS_MNEMONIC_PAUSE:
                __atomic_thread_fence(__ATOMIC_SEQ_CST);
#if defined(__aarch64__)
                __asm__ __volatile__("yield" ::: "memory");
#endif
                st.eip = next_eip;
                break;
            case ZYDIS_MNEMONIC_NOP:
            case ZYDIS_MNEMONIC_PREFETCHT0:
            case ZYDIS_MNEMONIC_PREFETCHT1:
            case ZYDIS_MNEMONIC_PREFETCHT2:
            case ZYDIS_MNEMONIC_PREFETCHNTA:
            case ZYDIS_MNEMONIC_PREFETCHW:
            case ZYDIS_MNEMONIC_CLFLUSH:
                st.eip = next_eip;
                break;

            case ZYDIS_MNEMONIC_MFENCE:
            case ZYDIS_MNEMONIC_LFENCE:
            case ZYDIS_MNEMONIC_SFENCE:
                __atomic_thread_fence(__ATOMIC_SEQ_CST);
                st.eip = next_eip;
                break;

            case ZYDIS_MNEMONIC_CLC: st.eflags &= ~X86_CF; st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_STC: st.eflags |=  X86_CF; st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_CMC: st.eflags ^=  X86_CF; st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_CLD: st.eflags &= ~X86_DF; st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_STD: st.eflags |=  X86_DF; st.eip = next_eip; break;

            case ZYDIS_MNEMONIC_LAHF:
                vm_write_reg(&st, ZYDIS_REGISTER_AH, (st.eflags & 0xD5u) | 0x02u);
                st.eip = next_eip;
                break;
            case ZYDIS_MNEMONIC_SAHF: {
                uint32_t ah = vm_read_reg(&st, ZYDIS_REGISTER_AH);
                st.eflags = (st.eflags & ~0xD5u) | (ah & 0xD5u) | X86_RES;
                st.eip = next_eip;
                break;
            }

            /* ==================== Data Movement ==================== */
            case ZYDIS_MNEMONIC_MOV:
            case ZYDIS_MNEMONIC_MOVNTI: {
                uint32_t bits = ops[0].size;
                uint32_t v = vm_read_op(&st, &ops[1], bits);
                vm_write_op(&st, &ops[0], v, bits);
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_MOVZX: {
                uint32_t v = vm_read_op(&st, &ops[1], ops[1].size);
                vm_write_op(&st, &ops[0], v, ops[0].size);
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_MOVSX: {
                uint32_t v = (uint32_t)vm_sext32(vm_read_op(&st, &ops[1], ops[1].size), ops[1].size);
                vm_write_op(&st, &ops[0], v, ops[0].size);
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_LEA: {
                uint32_t ea = vm_calc_ea(&st, &ops[1], 0);
                vm_write_op(&st, &ops[0], ea, ops[0].size);
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_XLAT: {
                uint32_t ea = SKYRECOM_REG_EBX(ctx) + (SKYRECOM_REG_EAX(ctx) & 0xFFu);
                vm_write_reg(&st, ZYDIS_REGISTER_AL, vm_rd8(&st, ea));
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_XCHG: {
                uint32_t bits = ops[0].size;
                if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY || ops[1].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                    const ZydisDecodedOperand* mop = (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY) ? &ops[0] : &ops[1];
                    const ZydisDecodedOperand* rop = (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY) ? &ops[1] : &ops[0];
                    uint32_t ea = vm_calc_ea(&st, mop, 1);
                    void* p = vm_ptr(&st, ea);
                    uint32_t rv = vm_read_reg(&st, rop->reg.value);
                    uint32_t oldv = 0u;
                    if (p) {
                        if (bits == 8u)       oldv = __atomic_exchange_n((uint8_t*)p,  (uint8_t)rv,  __ATOMIC_SEQ_CST);
                        else if (bits == 16u) oldv = __atomic_exchange_n((uint16_t*)p, (uint16_t)rv, __ATOMIC_SEQ_CST);
                        else                  oldv = __atomic_exchange_n((uint32_t*)p, rv,           __ATOMIC_SEQ_CST);
                    }
                    vm_write_reg(&st, rop->reg.value, oldv);
                } else {
                    uint32_t a = vm_read_reg(&st, ops[0].reg.value);
                    uint32_t b = vm_read_reg(&st, ops[1].reg.value);
                    vm_write_reg(&st, ops[0].reg.value, b);
                    vm_write_reg(&st, ops[1].reg.value, a);
                }
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_BSWAP: {
                uint32_t v = vm_read_reg(&st, ops[0].reg.value);
                v = ((v & 0x000000FFu) << 24) | ((v & 0x0000FF00u) << 8) |
                    ((v & 0x00FF0000u) >> 8)  | ((v & 0xFF000000u) >> 24);
                vm_write_reg(&st, ops[0].reg.value, v);
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_CBW:
                vm_write_reg(&st, ZYDIS_REGISTER_AX, (uint32_t)(int16_t)(int8_t)(SKYRECOM_REG_EAX(ctx) & 0xFFu));
                st.eip = next_eip;
                break;
            case ZYDIS_MNEMONIC_CWDE:
                SKYRECOM_REG_EAX(ctx) = (uint32_t)(int32_t)(int16_t)(SKYRECOM_REG_EAX(ctx) & 0xFFFFu);
                st.eip = next_eip;
                break;
            case ZYDIS_MNEMONIC_CWD:
                vm_write_reg(&st, ZYDIS_REGISTER_DX, (SKYRECOM_REG_EAX(ctx) & 0x8000u) ? 0xFFFFu : 0u);
                st.eip = next_eip;
                break;
            case ZYDIS_MNEMONIC_CDQ:
                SKYRECOM_REG_EDX(ctx) = (SKYRECOM_REG_EAX(ctx) & 0x80000000u) ? 0xFFFFFFFFu : 0u;
                st.eip = next_eip;
                break;

            /* ==================== Stack ==================== */
            case ZYDIS_MNEMONIC_PUSH: {
                if (ops[0].size == 16u && ops[0].type != ZYDIS_OPERAND_TYPE_IMMEDIATE) {
                    uint16_t v = (uint16_t)vm_read_op(&st, &ops[0], 16u);
                    SKYRECOM_REG_ESP(ctx) -= 2u;
                    vm_wr16(&st, SKYRECOM_REG_ESP(ctx), v);
                } else {
                    uint32_t v = (ops[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE)
                                 ? (uint32_t)(int32_t)ops[0].imm.value.s
                                 : vm_read_op(&st, &ops[0], 32u);
                    vm_push32(&st, v);
                }
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_POP: {
                if (ops[0].size == 16u) {
                    uint16_t v = vm_rd16(&st, SKYRECOM_REG_ESP(ctx));
                    SKYRECOM_REG_ESP(ctx) += 2u;
                    vm_write_op(&st, &ops[0], v, 16u);
                } else {
                    uint32_t v = vm_pop32(&st);
                    vm_write_op(&st, &ops[0], v, 32u);
                }
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_PUSHAD: {
                uint32_t orig_esp = SKYRECOM_REG_ESP(ctx);
                vm_push32(&st, SKYRECOM_REG_EAX(ctx));
                vm_push32(&st, SKYRECOM_REG_ECX(ctx));
                vm_push32(&st, SKYRECOM_REG_EDX(ctx));
                vm_push32(&st, SKYRECOM_REG_EBX(ctx));
                vm_push32(&st, orig_esp);
                vm_push32(&st, SKYRECOM_REG_EBP(ctx));
                vm_push32(&st, SKYRECOM_REG_ESI(ctx));
                vm_push32(&st, SKYRECOM_REG_EDI(ctx));
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_POPAD: {
                SKYRECOM_REG_EDI(ctx) = vm_pop32(&st);
                SKYRECOM_REG_ESI(ctx) = vm_pop32(&st);
                SKYRECOM_REG_EBP(ctx) = vm_pop32(&st);
                (void)vm_pop32(&st); /* Skip ESP */
                SKYRECOM_REG_EBX(ctx) = vm_pop32(&st);
                SKYRECOM_REG_EDX(ctx) = vm_pop32(&st);
                SKYRECOM_REG_ECX(ctx) = vm_pop32(&st);
                SKYRECOM_REG_EAX(ctx) = vm_pop32(&st);
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_PUSHFD:
                vm_push32(&st, st.eflags | X86_RES);
                st.eip = next_eip;
                break;
            case ZYDIS_MNEMONIC_POPFD:
                st.eflags = (vm_pop32(&st) & 0x00000FD5u) | X86_RES;
                st.eip = next_eip;
                break;
            case ZYDIS_MNEMONIC_LEAVE:
                SKYRECOM_REG_ESP(ctx) = SKYRECOM_REG_EBP(ctx);
                SKYRECOM_REG_EBP(ctx) = vm_pop32(&st);
                st.eip = next_eip;
                break;

            /* ==================== Integer ALU + LOCK Atomics ==================== */
            case ZYDIS_MNEMONIC_ADD:
            case ZYDIS_MNEMONIC_ADC: {
                uint32_t bits = ops[0].size;
                uint32_t cin = (m == ZYDIS_MNEMONIC_ADC && (st.eflags & X86_CF)) ? 1u : 0u;
                uint32_t rhs = (ops[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE)
                               ? (uint32_t)(int32_t)ops[1].imm.value.s : vm_read_op(&st, &ops[1], bits);
                if (has_lock && ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY && m == ZYDIS_MNEMONIC_ADD) {
                    void* p = vm_ptr(&st, vm_calc_ea(&st, &ops[0], 1));
                    uint32_t oldv = 0u;
                    if (p) {
                        if (bits == 8u)       oldv = __atomic_fetch_add((uint8_t*)p,  (uint8_t)rhs,  __ATOMIC_SEQ_CST);
                        else if (bits == 16u) oldv = __atomic_fetch_add((uint16_t*)p, (uint16_t)rhs, __ATOMIC_SEQ_CST);
                        else                  oldv = __atomic_fetch_add((uint32_t*)p, rhs,           __ATOMIC_SEQ_CST);
                    }
                    (void)alu_add(&st, oldv, rhs, 0u, bits);
                } else {
                    uint32_t lhs = vm_read_op(&st, &ops[0], bits);
                    uint32_t res = alu_add(&st, lhs, rhs, cin, bits);
                    vm_write_op(&st, &ops[0], res, bits);
                }
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_SUB:
            case ZYDIS_MNEMONIC_SBB:
            case ZYDIS_MNEMONIC_CMP: {
                uint32_t bits = ops[0].size;
                uint32_t bin = (m == ZYDIS_MNEMONIC_SBB && (st.eflags & X86_CF)) ? 1u : 0u;
                uint32_t rhs = (ops[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE)
                               ? (uint32_t)(int32_t)ops[1].imm.value.s : vm_read_op(&st, &ops[1], bits);
                if (has_lock && ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY && m == ZYDIS_MNEMONIC_SUB) {
                    void* p = vm_ptr(&st, vm_calc_ea(&st, &ops[0], 1));
                    uint32_t oldv = 0u;
                    if (p) {
                        if (bits == 8u)       oldv = __atomic_fetch_sub((uint8_t*)p,  (uint8_t)rhs,  __ATOMIC_SEQ_CST);
                        else if (bits == 16u) oldv = __atomic_fetch_sub((uint16_t*)p, (uint16_t)rhs, __ATOMIC_SEQ_CST);
                        else                  oldv = __atomic_fetch_sub((uint32_t*)p, rhs,           __ATOMIC_SEQ_CST);
                    }
                    (void)alu_sub(&st, oldv, rhs, 0u, bits);
                } else {
                    uint32_t lhs = vm_read_op(&st, &ops[0], bits);
                    uint32_t res = alu_sub(&st, lhs, rhs, bin, bits);
                    if (m != ZYDIS_MNEMONIC_CMP) vm_write_op(&st, &ops[0], res, bits);
                }
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_INC:
            case ZYDIS_MNEMONIC_DEC: {
                uint32_t bits = ops[0].size;
                uint32_t saved_cf = st.eflags & X86_CF;
                if (has_lock && ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                    void* p = vm_ptr(&st, vm_calc_ea(&st, &ops[0], 1));
                    uint32_t oldv = 0u;
                    if (p) {
                        if (m == ZYDIS_MNEMONIC_INC) {
                            if (bits == 8u)       oldv = __atomic_fetch_add((uint8_t*)p,  1u, __ATOMIC_SEQ_CST);
                            else if (bits == 16u) oldv = __atomic_fetch_add((uint16_t*)p, 1u, __ATOMIC_SEQ_CST);
                            else                  oldv = __atomic_fetch_add((uint32_t*)p, 1u, __ATOMIC_SEQ_CST);
                        } else {
                            if (bits == 8u)       oldv = __atomic_fetch_sub((uint8_t*)p,  1u, __ATOMIC_SEQ_CST);
                            else if (bits == 16u) oldv = __atomic_fetch_sub((uint16_t*)p, 1u, __ATOMIC_SEQ_CST);
                            else                  oldv = __atomic_fetch_sub((uint32_t*)p, 1u, __ATOMIC_SEQ_CST);
                        }
                    }
                    if (m == ZYDIS_MNEMONIC_INC) (void)alu_add(&st, oldv, 1u, 0u, bits);
                    else                         (void)alu_sub(&st, oldv, 1u, 0u, bits);
                } else {
                    uint32_t lhs = vm_read_op(&st, &ops[0], bits);
                    uint32_t res = (m == ZYDIS_MNEMONIC_INC) ? alu_add(&st, lhs, 1u, 0u, bits)
                                                             : alu_sub(&st, lhs, 1u, 0u, bits);
                    vm_write_op(&st, &ops[0], res, bits);
                }
                st.eflags = (st.eflags & ~X86_CF) | saved_cf; /* INC/DEC preserve CF */
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_NEG: {
                uint32_t bits = ops[0].size;
                uint32_t v = vm_read_op(&st, &ops[0], bits);
                uint32_t res = alu_sub(&st, 0u, v, 0u, bits);
                if (v == 0u) st.eflags &= ~X86_CF; else st.eflags |= X86_CF;
                vm_write_op(&st, &ops[0], res, bits);
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_NOT: {
                uint32_t bits = ops[0].size;
                vm_write_op(&st, &ops[0], ~vm_read_op(&st, &ops[0], bits), bits);
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_AND:
            case ZYDIS_MNEMONIC_OR:
            case ZYDIS_MNEMONIC_XOR:
            case ZYDIS_MNEMONIC_TEST: {
                uint32_t bits = ops[0].size;
                uint32_t rhs = (ops[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE)
                               ? (uint32_t)(int32_t)ops[1].imm.value.s : vm_read_op(&st, &ops[1], bits);
                if (has_lock && ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY && m != ZYDIS_MNEMONIC_TEST) {
                    void* p = vm_ptr(&st, vm_calc_ea(&st, &ops[0], 1));
                    uint32_t res = 0u;
                    if (p) {
                        if (m == ZYDIS_MNEMONIC_AND) {
                            if (bits == 8u)       res = __atomic_and_fetch((uint8_t*)p,  (uint8_t)rhs,  __ATOMIC_SEQ_CST);
                            else if (bits == 16u) res = __atomic_and_fetch((uint16_t*)p, (uint16_t)rhs, __ATOMIC_SEQ_CST);
                            else                  res = __atomic_and_fetch((uint32_t*)p, rhs,           __ATOMIC_SEQ_CST);
                        } else if (m == ZYDIS_MNEMONIC_OR) {
                            if (bits == 8u)       res = __atomic_or_fetch((uint8_t*)p,  (uint8_t)rhs,  __ATOMIC_SEQ_CST);
                            else if (bits == 16u) res = __atomic_or_fetch((uint16_t*)p, (uint16_t)rhs, __ATOMIC_SEQ_CST);
                            else                  res = __atomic_or_fetch((uint32_t*)p, rhs,           __ATOMIC_SEQ_CST);
                        } else {
                            if (bits == 8u)       res = __atomic_xor_fetch((uint8_t*)p,  (uint8_t)rhs,  __ATOMIC_SEQ_CST);
                            else if (bits == 16u) res = __atomic_xor_fetch((uint16_t*)p, (uint16_t)rhs, __ATOMIC_SEQ_CST);
                            else                  res = __atomic_xor_fetch((uint32_t*)p, rhs,           __ATOMIC_SEQ_CST);
                        }
                    }
                    (void)alu_logic(&st, res, bits);
                } else {
                    uint32_t lhs = vm_read_op(&st, &ops[0], bits);
                    uint32_t res = (m == ZYDIS_MNEMONIC_OR)  ? (lhs | rhs) :
                                   (m == ZYDIS_MNEMONIC_XOR) ? (lhs ^ rhs) : (lhs & rhs);
                    res = alu_logic(&st, res, bits);
                    if (m != ZYDIS_MNEMONIC_TEST) vm_write_op(&st, &ops[0], res, bits);
                }
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_XADD: {
                uint32_t bits = ops[0].size;
                uint32_t rv = vm_read_reg(&st, ops[1].reg.value);
                uint32_t oldv = 0u;
                if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                    void* p = vm_ptr(&st, vm_calc_ea(&st, &ops[0], 1));
                    if (p) {
                        if (bits == 8u)       oldv = __atomic_fetch_add((uint8_t*)p,  (uint8_t)rv,  __ATOMIC_SEQ_CST);
                        else if (bits == 16u) oldv = __atomic_fetch_add((uint16_t*)p, (uint16_t)rv, __ATOMIC_SEQ_CST);
                        else                  oldv = __atomic_fetch_add((uint32_t*)p, rv,           __ATOMIC_SEQ_CST);
                    }
                    (void)alu_add(&st, oldv, rv, 0u, bits);
                } else {
                    oldv = vm_read_op(&st, &ops[0], bits);
                    uint32_t sum = alu_add(&st, oldv, rv, 0u, bits);
                    vm_write_op(&st, &ops[0], sum, bits);
                }
                vm_write_reg(&st, ops[1].reg.value, oldv);
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_CMPXCHG: {
                uint32_t bits = ops[0].size;
                uint32_t acc = SKYRECOM_REG_EAX(ctx) & vm_val_mask(bits);
                uint32_t src = vm_read_reg(&st, ops[1].reg.value) & vm_val_mask(bits);
                if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                    void* p = vm_ptr(&st, vm_calc_ea(&st, &ops[0], 1));
                    int ok = 0;
                    uint32_t expected = acc;
                    if (p) {
                        if (bits == 8u) {
                            uint8_t e = (uint8_t)acc;
                            ok = __atomic_compare_exchange_n((uint8_t*)p, &e, (uint8_t)src, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
                            expected = e;
                        } else if (bits == 16u) {
                            uint16_t e = (uint16_t)acc;
                            ok = __atomic_compare_exchange_n((uint16_t*)p, &e, (uint16_t)src, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
                            expected = e;
                        } else {
                            uint32_t e = acc;
                            ok = __atomic_compare_exchange_n((uint32_t*)p, &e, src, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
                            expected = e;
                        }
                    }
                    (void)alu_sub(&st, acc, expected, 0u, bits);
                    if (!ok) {
                        if (bits == 8u)       vm_write_reg(&st, ZYDIS_REGISTER_AL, expected);
                        else if (bits == 16u) vm_write_reg(&st, ZYDIS_REGISTER_AX, expected);
                        else                  SKYRECOM_REG_EAX(ctx) = expected;
                    }
                } else {
                    uint32_t dst = vm_read_op(&st, &ops[0], bits);
                    (void)alu_sub(&st, acc, dst, 0u, bits);
                    if (acc == dst) vm_write_op(&st, &ops[0], src, bits);
                    else {
                        if (bits == 8u)       vm_write_reg(&st, ZYDIS_REGISTER_AL, dst);
                        else if (bits == 16u) vm_write_reg(&st, ZYDIS_REGISTER_AX, dst);
                        else                  SKYRECOM_REG_EAX(ctx) = dst;
                    }
                }
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_CMPXCHG8B: {
                uint64_t expected = ((uint64_t)SKYRECOM_REG_EDX(ctx) << 32) | SKYRECOM_REG_EAX(ctx);
                uint64_t desired  = ((uint64_t)SKYRECOM_REG_ECX(ctx) << 32) | SKYRECOM_REG_EBX(ctx);
                uint64_t* p = (uint64_t*)vm_ptr(&st, vm_calc_ea(&st, &ops[0], 1));
                int ok = p ? __atomic_compare_exchange_n(p, &expected, desired, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST) : 0;
                if (ok) {
                    st.eflags |= X86_ZF;
                } else {
                    st.eflags &= ~X86_ZF;
                    SKYRECOM_REG_EAX(ctx) = (uint32_t)(expected & 0xFFFFFFFFu);
                    SKYRECOM_REG_EDX(ctx) = (uint32_t)(expected >> 32);
                }
                st.eip = next_eip;
                break;
            }

            /* ==================== Multiply & Divide ==================== */
            case ZYDIS_MNEMONIC_MUL: {
                uint32_t bits = ops[0].size;
                uint32_t rhs = vm_read_op(&st, &ops[0], bits);
                int hi_nz = 0;
                if (bits == 8u) {
                    uint16_t res = (uint16_t)((SKYRECOM_REG_EAX(ctx) & 0xFFu) * rhs);
                    vm_write_reg(&st, ZYDIS_REGISTER_AX, res);
                    hi_nz = (res >> 8) != 0u;
                } else if (bits == 16u) {
                    uint32_t res = (SKYRECOM_REG_EAX(ctx) & 0xFFFFu) * rhs;
                    vm_write_reg(&st, ZYDIS_REGISTER_AX, res & 0xFFFFu);
                    vm_write_reg(&st, ZYDIS_REGISTER_DX, res >> 16);
                    hi_nz = (res >> 16) != 0u;
                } else {
                    uint64_t res = (uint64_t)SKYRECOM_REG_EAX(ctx) * (uint64_t)rhs;
                    SKYRECOM_REG_EAX(ctx) = (uint32_t)(res & 0xFFFFFFFFu);
                    SKYRECOM_REG_EDX(ctx) = (uint32_t)(res >> 32);
                    hi_nz = (res >> 32) != 0u;
                }
                if (hi_nz) st.eflags |= (X86_CF | X86_OF); else st.eflags &= ~(X86_CF | X86_OF);
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_IMUL: {
                uint32_t bits = ops[0].size;
                int ov = 0;
                if (insn->operand_count_visible == 1u) {
                    int64_t rhs = (int64_t)vm_sext32(vm_read_op(&st, &ops[0], bits), bits);
                    if (bits == 8u) {
                        int16_t res = (int16_t)((int8_t)(SKYRECOM_REG_EAX(ctx) & 0xFFu) * (int8_t)rhs);
                        vm_write_reg(&st, ZYDIS_REGISTER_AX, (uint16_t)res);
                        ov = (res != (int16_t)(int8_t)res);
                    } else if (bits == 16u) {
                        int32_t res = (int32_t)(int16_t)(SKYRECOM_REG_EAX(ctx) & 0xFFFFu) * (int32_t)rhs;
                        vm_write_reg(&st, ZYDIS_REGISTER_AX, (uint16_t)res);
                        vm_write_reg(&st, ZYDIS_REGISTER_DX, (uint16_t)((uint32_t)res >> 16));
                        ov = (res != (int32_t)(int16_t)res);
                    } else {
                        int64_t res = (int64_t)(int32_t)SKYRECOM_REG_EAX(ctx) * rhs;
                        SKYRECOM_REG_EAX(ctx) = (uint32_t)(uint64_t)res;
                        SKYRECOM_REG_EDX(ctx) = (uint32_t)((uint64_t)res >> 32);
                        ov = (res != (int64_t)(int32_t)res);
                    }
                } else {
                    int64_t a, b;
                    if (insn->operand_count_visible == 2u) {
                        a = (int64_t)vm_sext32(vm_read_op(&st, &ops[0], bits), bits);
                        b = (ops[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE)
                            ? (int64_t)(int32_t)ops[1].imm.value.s
                            : (int64_t)vm_sext32(vm_read_op(&st, &ops[1], bits), bits);
                    } else {
                        a = (int64_t)vm_sext32(vm_read_op(&st, &ops[1], bits), bits);
                        b = (int64_t)(int32_t)ops[2].imm.value.s;
                    }
                    int64_t res = a * b;
                    vm_write_op(&st, &ops[0], (uint32_t)(uint64_t)res, bits);
                    ov = (bits == 16u) ? (res != (int64_t)(int16_t)res) : (res != (int64_t)(int32_t)res);
                }
                if (ov) st.eflags |= (X86_CF | X86_OF); else st.eflags &= ~(X86_CF | X86_OF);
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_DIV: {
                uint32_t bits = ops[0].size;
                uint32_t d = vm_read_op(&st, &ops[0], bits);
                if (d == 0u) { s_stat_fault_eip = st.eip; return -2; }
                if (bits == 8u) {
                    uint16_t num = (uint16_t)(SKYRECOM_REG_EAX(ctx) & 0xFFFFu);
                    vm_write_reg(&st, ZYDIS_REGISTER_AL, num / d);
                    vm_write_reg(&st, ZYDIS_REGISTER_AH, num % d);
                } else if (bits == 16u) {
                    uint32_t num = ((SKYRECOM_REG_EDX(ctx) & 0xFFFFu) << 16) | (SKYRECOM_REG_EAX(ctx) & 0xFFFFu);
                    vm_write_reg(&st, ZYDIS_REGISTER_AX, num / d);
                    vm_write_reg(&st, ZYDIS_REGISTER_DX, num % d);
                } else {
                    uint64_t num = ((uint64_t)SKYRECOM_REG_EDX(ctx) << 32) | SKYRECOM_REG_EAX(ctx);
                    SKYRECOM_REG_EAX(ctx) = (uint32_t)(num / d);
                    SKYRECOM_REG_EDX(ctx) = (uint32_t)(num % d);
                }
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_IDIV: {
                uint32_t bits = ops[0].size;
                int64_t d = (int64_t)vm_sext32(vm_read_op(&st, &ops[0], bits), bits);
                if (d == 0) { s_stat_fault_eip = st.eip; return -2; }
                if (bits == 8u) {
                    int16_t num = (int16_t)(SKYRECOM_REG_EAX(ctx) & 0xFFFFu);
                    vm_write_reg(&st, ZYDIS_REGISTER_AL, (uint32_t)(int8_t)(num / d));
                    vm_write_reg(&st, ZYDIS_REGISTER_AH, (uint32_t)(int8_t)(num % d));
                } else if (bits == 16u) {
                    int32_t num = (int32_t)(((SKYRECOM_REG_EDX(ctx) & 0xFFFFu) << 16) | (SKYRECOM_REG_EAX(ctx) & 0xFFFFu));
                    vm_write_reg(&st, ZYDIS_REGISTER_AX, (uint32_t)(int16_t)(num / d));
                    vm_write_reg(&st, ZYDIS_REGISTER_DX, (uint32_t)(int16_t)(num % d));
                } else {
                    int64_t num = (int64_t)(((uint64_t)SKYRECOM_REG_EDX(ctx) << 32) | SKYRECOM_REG_EAX(ctx));
                    SKYRECOM_REG_EAX(ctx) = (uint32_t)(int32_t)(num / d);
                    SKYRECOM_REG_EDX(ctx) = (uint32_t)(int32_t)(num % d);
                }
                st.eip = next_eip;
                break;
            }

            /* ==================== Shifts, Rotates & Bit Ops ==================== */
            case ZYDIS_MNEMONIC_SHL:
            case ZYDIS_MNEMONIC_SHR:
            case ZYDIS_MNEMONIC_SAR:
            case ZYDIS_MNEMONIC_ROL:
            case ZYDIS_MNEMONIC_ROR:
            case ZYDIS_MNEMONIC_RCL:
            case ZYDIS_MNEMONIC_RCR: {
                uint32_t bits = ops[0].size;
                uint32_t cnt = vm_read_op(&st, &ops[1], 8u) & 31u;
                if (cnt != 0u) {
                    uint32_t mask = vm_val_mask(bits);
                    uint32_t sm = vm_sign_mask(bits);
                    uint32_t v = vm_read_op(&st, &ops[0], bits);
                    uint32_t r = v;
                    uint32_t cf = (st.eflags & X86_CF) ? 1u : 0u;
                    if (m == ZYDIS_MNEMONIC_SHL) {
                        cf = (cnt <= bits) ? ((v >> (bits - cnt)) & 1u) : 0u;
                        r = (cnt < bits) ? ((v << cnt) & mask) : 0u;
                        st.eflags = (st.eflags & ~(X86_CF | X86_OF)) | (cf ? X86_CF : 0u);
                        if (cnt == 1u && (((r & sm) != 0u) ^ (cf != 0u))) st.eflags |= X86_OF;
                        vm_set_zsp(&st, r, bits);
                    } else if (m == ZYDIS_MNEMONIC_SHR) {
                        cf = (cnt <= bits) ? ((v >> (cnt - 1u)) & 1u) : 0u;
                        r = (cnt < bits) ? (v >> cnt) : 0u;
                        st.eflags = (st.eflags & ~(X86_CF | X86_OF)) | (cf ? X86_CF : 0u);
                        if (cnt == 1u && (v & sm)) st.eflags |= X86_OF;
                        vm_set_zsp(&st, r, bits);
                    } else if (m == ZYDIS_MNEMONIC_SAR) {
                        int32_t sv = vm_sext32(v, bits);
                        cf = (cnt < bits) ? (((uint32_t)sv >> (cnt - 1u)) & 1u) : ((sv < 0) ? 1u : 0u);
                        r = (cnt < bits) ? ((uint32_t)(sv >> cnt) & mask) : ((sv < 0) ? mask : 0u);
                        st.eflags = (st.eflags & ~(X86_CF | X86_OF)) | (cf ? X86_CF : 0u);
                        vm_set_zsp(&st, r, bits);
                    } else if (m == ZYDIS_MNEMONIC_ROL) {
                        uint32_t rc = cnt % bits;
                        r = rc ? (((v << rc) | (v >> (bits - rc))) & mask) : v;
                        cf = r & 1u;
                        st.eflags = (st.eflags & ~(X86_CF | X86_OF)) | (cf ? X86_CF : 0u);
                        if (cnt == 1u && (((r & sm) != 0u) ^ (cf != 0u))) st.eflags |= X86_OF;
                    } else if (m == ZYDIS_MNEMONIC_ROR) {
                        uint32_t rc = cnt % bits;
                        r = rc ? (((v >> rc) | (v << (bits - rc))) & mask) : v;
                        cf = (r & sm) ? 1u : 0u;
                        st.eflags = (st.eflags & ~(X86_CF | X86_OF)) | (cf ? X86_CF : 0u);
                        if (cnt == 1u && ((((r & sm) != 0u) ^ ((r & (sm >> 1)) != 0u)))) st.eflags |= X86_OF;
                    } else if (m == ZYDIS_MNEMONIC_RCL) {
                        uint32_t rc = cnt % (bits + 1u);
                        for (uint32_t i = 0u; i < rc; ++i) {
                            uint32_t ncf = (r & sm) ? 1u : 0u;
                            r = ((r << 1) | cf) & mask;
                            cf = ncf;
                        }
                        st.eflags = (st.eflags & ~(X86_CF | X86_OF)) | (cf ? X86_CF : 0u);
                        if (cnt == 1u && (((r & sm) != 0u) ^ (cf != 0u))) st.eflags |= X86_OF;
                    } else { /* RCR */
                        uint32_t rc = cnt % (bits + 1u);
                        for (uint32_t i = 0u; i < rc; ++i) {
                            uint32_t ncf = r & 1u;
                            r = (r >> 1) | (cf ? sm : 0u);
                            cf = ncf;
                        }
                        st.eflags = (st.eflags & ~(X86_CF | X86_OF)) | (cf ? X86_CF : 0u);
                    }
                    vm_write_op(&st, &ops[0], r, bits);
                }
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_SHLD:
            case ZYDIS_MNEMONIC_SHRD: {
                uint32_t bits = ops[0].size;
                uint32_t cnt = vm_read_op(&st, &ops[2], 8u) & 31u;
                if (cnt != 0u && cnt < bits) {
                    uint32_t dst = vm_read_op(&st, &ops[0], bits);
                    uint32_t src = vm_read_op(&st, &ops[1], bits);
                    uint32_t r, cf;
                    if (m == ZYDIS_MNEMONIC_SHLD) {
                        cf = (dst >> (bits - cnt)) & 1u;
                        r = ((dst << cnt) | (src >> (bits - cnt))) & vm_val_mask(bits);
                    } else {
                        cf = (dst >> (cnt - 1u)) & 1u;
                        r = ((dst >> cnt) | (src << (bits - cnt))) & vm_val_mask(bits);
                    }
                    st.eflags = (st.eflags & ~X86_CF) | (cf ? X86_CF : 0u);
                    vm_set_zsp(&st, r, bits);
                    vm_write_op(&st, &ops[0], r, bits);
                }
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_BT:
            case ZYDIS_MNEMONIC_BTS:
            case ZYDIS_MNEMONIC_BTR:
            case ZYDIS_MNEMONIC_BTC: {
                uint32_t bits = ops[0].size;
                int32_t bit = (ops[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE)
                              ? (int32_t)(ops[1].imm.value.u & (bits - 1u))
                              : vm_sext32(vm_read_op(&st, &ops[1], bits), bits);
                uint32_t bidx = (uint32_t)(bit & (int32_t)(bits - 1u));
                uint32_t mask = 1u << bidx;
                if (ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                    int32_t word_off = (ops[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) ? 0 : (bit >> (bits == 16u ? 4 : 5));
                    uint32_t ea = vm_calc_ea(&st, &ops[0], 1) + (uint32_t)(word_off * (int32_t)(bits / 8u));
                    void* p = vm_ptr(&st, ea);
                    uint32_t oldv = 0u;
                    if (p) {
                        if (m == ZYDIS_MNEMONIC_BT)       oldv = (bits == 16u) ? vm_rd16(&st, ea) : vm_rd32(&st, ea);
                        else if (m == ZYDIS_MNEMONIC_BTS) oldv = (bits == 16u) ? __atomic_fetch_or((uint16_t*)p, (uint16_t)mask, __ATOMIC_SEQ_CST) : __atomic_fetch_or((uint32_t*)p, mask, __ATOMIC_SEQ_CST);
                        else if (m == ZYDIS_MNEMONIC_BTR) oldv = (bits == 16u) ? __atomic_fetch_and((uint16_t*)p, (uint16_t)~mask, __ATOMIC_SEQ_CST) : __atomic_fetch_and((uint32_t*)p, ~mask, __ATOMIC_SEQ_CST);
                        else                              oldv = (bits == 16u) ? __atomic_fetch_xor((uint16_t*)p, (uint16_t)mask, __ATOMIC_SEQ_CST) : __atomic_fetch_xor((uint32_t*)p, mask, __ATOMIC_SEQ_CST);
                    }
                    st.eflags = (st.eflags & ~X86_CF) | ((oldv & mask) ? X86_CF : 0u);
                } else {
                    uint32_t v = vm_read_op(&st, &ops[0], bits);
                    st.eflags = (st.eflags & ~X86_CF) | ((v & mask) ? X86_CF : 0u);
                    if (m == ZYDIS_MNEMONIC_BTS)      vm_write_op(&st, &ops[0], v | mask, bits);
                    else if (m == ZYDIS_MNEMONIC_BTR) vm_write_op(&st, &ops[0], v & ~mask, bits);
                    else if (m == ZYDIS_MNEMONIC_BTC) vm_write_op(&st, &ops[0], v ^ mask, bits);
                }
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_BSF:
            case ZYDIS_MNEMONIC_TZCNT: {
                uint32_t bits = ops[0].size;
                uint32_t v = vm_read_op(&st, &ops[1], bits);
                if (v == 0u) {
                    st.eflags |= X86_ZF;
                    if (m == ZYDIS_MNEMONIC_TZCNT) { st.eflags |= X86_CF; vm_write_op(&st, &ops[0], bits, bits); }
                } else {
                    st.eflags &= ~(X86_ZF | X86_CF);
                    vm_write_op(&st, &ops[0], (uint32_t)__builtin_ctz(v), bits);
                }
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_BSR:
            case ZYDIS_MNEMONIC_LZCNT: {
                uint32_t bits = ops[0].size;
                uint32_t v = vm_read_op(&st, &ops[1], bits);
                if (v == 0u) {
                    st.eflags |= X86_ZF;
                    if (m == ZYDIS_MNEMONIC_LZCNT) { st.eflags |= X86_CF; vm_write_op(&st, &ops[0], bits, bits); }
                } else {
                    st.eflags &= ~(X86_ZF | X86_CF);
                    uint32_t lz = (uint32_t)__builtin_clz(v);
                    vm_write_op(&st, &ops[0], (m == ZYDIS_MNEMONIC_BSR) ? (31u - lz) : (lz - (32u - bits)), bits);
                }
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_POPCNT: {
                uint32_t bits = ops[0].size;
                uint32_t v = vm_read_op(&st, &ops[1], bits);
                uint32_t cnt = (uint32_t)__builtin_popcount(v);
                st.eflags &= ~(X86_CF | X86_OF | X86_SF | X86_AF | X86_PF | X86_ZF);
                if (cnt == 0u) st.eflags |= X86_ZF;
                vm_write_op(&st, &ops[0], cnt, bits);
                st.eip = next_eip;
                break;
            }

            /* ==================== Conditional Moves & SETcc ==================== */
            case ZYDIS_MNEMONIC_CMOVO:   if (vm_check_cc(st.eflags, 0x0)) vm_write_op(&st, &ops[0], vm_read_op(&st, &ops[1], ops[0].size), ops[0].size); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_CMOVNO:  if (vm_check_cc(st.eflags, 0x1)) vm_write_op(&st, &ops[0], vm_read_op(&st, &ops[1], ops[0].size), ops[0].size); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_CMOVB:   if (vm_check_cc(st.eflags, 0x2)) vm_write_op(&st, &ops[0], vm_read_op(&st, &ops[1], ops[0].size), ops[0].size); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_CMOVNB:  if (vm_check_cc(st.eflags, 0x3)) vm_write_op(&st, &ops[0], vm_read_op(&st, &ops[1], ops[0].size), ops[0].size); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_CMOVZ:   if (vm_check_cc(st.eflags, 0x4)) vm_write_op(&st, &ops[0], vm_read_op(&st, &ops[1], ops[0].size), ops[0].size); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_CMOVNZ:  if (vm_check_cc(st.eflags, 0x5)) vm_write_op(&st, &ops[0], vm_read_op(&st, &ops[1], ops[0].size), ops[0].size); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_CMOVBE:  if (vm_check_cc(st.eflags, 0x6)) vm_write_op(&st, &ops[0], vm_read_op(&st, &ops[1], ops[0].size), ops[0].size); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_CMOVNBE: if (vm_check_cc(st.eflags, 0x7)) vm_write_op(&st, &ops[0], vm_read_op(&st, &ops[1], ops[0].size), ops[0].size); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_CMOVS:   if (vm_check_cc(st.eflags, 0x8)) vm_write_op(&st, &ops[0], vm_read_op(&st, &ops[1], ops[0].size), ops[0].size); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_CMOVNS:  if (vm_check_cc(st.eflags, 0x9)) vm_write_op(&st, &ops[0], vm_read_op(&st, &ops[1], ops[0].size), ops[0].size); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_CMOVP:   if (vm_check_cc(st.eflags, 0xA)) vm_write_op(&st, &ops[0], vm_read_op(&st, &ops[1], ops[0].size), ops[0].size); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_CMOVNP:  if (vm_check_cc(st.eflags, 0xB)) vm_write_op(&st, &ops[0], vm_read_op(&st, &ops[1], ops[0].size), ops[0].size); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_CMOVL:   if (vm_check_cc(st.eflags, 0xC)) vm_write_op(&st, &ops[0], vm_read_op(&st, &ops[1], ops[0].size), ops[0].size); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_CMOVNL:  if (vm_check_cc(st.eflags, 0xD)) vm_write_op(&st, &ops[0], vm_read_op(&st, &ops[1], ops[0].size), ops[0].size); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_CMOVLE:  if (vm_check_cc(st.eflags, 0xE)) vm_write_op(&st, &ops[0], vm_read_op(&st, &ops[1], ops[0].size), ops[0].size); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_CMOVNLE: if (vm_check_cc(st.eflags, 0xF)) vm_write_op(&st, &ops[0], vm_read_op(&st, &ops[1], ops[0].size), ops[0].size); st.eip = next_eip; break;

            case ZYDIS_MNEMONIC_SETO:   vm_write_op(&st, &ops[0], vm_check_cc(st.eflags, 0x0) ? 1u : 0u, 8u); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_SETNO:  vm_write_op(&st, &ops[0], vm_check_cc(st.eflags, 0x1) ? 1u : 0u, 8u); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_SETB:   vm_write_op(&st, &ops[0], vm_check_cc(st.eflags, 0x2) ? 1u : 0u, 8u); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_SETNB:  vm_write_op(&st, &ops[0], vm_check_cc(st.eflags, 0x3) ? 1u : 0u, 8u); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_SETZ:   vm_write_op(&st, &ops[0], vm_check_cc(st.eflags, 0x4) ? 1u : 0u, 8u); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_SETNZ:  vm_write_op(&st, &ops[0], vm_check_cc(st.eflags, 0x5) ? 1u : 0u, 8u); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_SETBE:  vm_write_op(&st, &ops[0], vm_check_cc(st.eflags, 0x6) ? 1u : 0u, 8u); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_SETNBE: vm_write_op(&st, &ops[0], vm_check_cc(st.eflags, 0x7) ? 1u : 0u, 8u); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_SETS:   vm_write_op(&st, &ops[0], vm_check_cc(st.eflags, 0x8) ? 1u : 0u, 8u); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_SETNS:  vm_write_op(&st, &ops[0], vm_check_cc(st.eflags, 0x9) ? 1u : 0u, 8u); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_SETP:   vm_write_op(&st, &ops[0], vm_check_cc(st.eflags, 0xA) ? 1u : 0u, 8u); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_SETNP:  vm_write_op(&st, &ops[0], vm_check_cc(st.eflags, 0xB) ? 1u : 0u, 8u); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_SETL:   vm_write_op(&st, &ops[0], vm_check_cc(st.eflags, 0xC) ? 1u : 0u, 8u); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_SETNL:  vm_write_op(&st, &ops[0], vm_check_cc(st.eflags, 0xD) ? 1u : 0u, 8u); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_SETLE:  vm_write_op(&st, &ops[0], vm_check_cc(st.eflags, 0xE) ? 1u : 0u, 8u); st.eip = next_eip; break;
            case ZYDIS_MNEMONIC_SETNLE: vm_write_op(&st, &ops[0], vm_check_cc(st.eflags, 0xF) ? 1u : 0u, 8u); st.eip = next_eip; break;

            /* ==================== String Instructions (with REP/REPE/REPNE) ==================== */
            case ZYDIS_MNEMONIC_MOVSB:
            case ZYDIS_MNEMONIC_MOVSW:
            case ZYDIS_MNEMONIC_MOVSD: {
                /* Distinguish SSE MOVSD (2 explicit operands, XMM) from string MOVSD (memory ESI/EDI)! */
                if (m == ZYDIS_MNEMONIC_MOVSD && insn->operand_count_visible >= 2u &&
                    (ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER || ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER)) {
                    x86_vm_exec_fpu_sse(&st, insn, ops);
                    st.eip = next_eip;
                    break;
                }
                uint32_t sz = (m == ZYDIS_MNEMONIC_MOVSB) ? 1u : ((m == ZYDIS_MNEMONIC_MOVSW) ? 2u : 4u);
                int32_t step = (st.eflags & X86_DF) ? -(int32_t)sz : (int32_t)sz;
                int has_rep = (insn->attributes & (ZYDIS_ATTRIB_HAS_REP | ZYDIS_ATTRIB_HAS_REPE | ZYDIS_ATTRIB_HAS_REPNE)) != 0u;
                uint32_t cnt = has_rep ? SKYRECOM_REG_ECX(ctx) : 1u;
                if (cnt > 0u) __atomic_thread_fence(__ATOMIC_RELEASE);
                while (cnt > 0u) {
                    uint32_t esi = SKYRECOM_REG_ESI(ctx), edi = SKYRECOM_REG_EDI(ctx);
                    if (sz == 1u)      vm_wr8(&st,  edi, vm_rd8(&st,  esi));
                    else if (sz == 2u) vm_wr16(&st, edi, vm_rd16(&st, esi));
                    else               vm_wr32(&st, edi, vm_rd32(&st, esi));
                    SKYRECOM_REG_ESI(ctx) = (uint32_t)((int32_t)esi + step);
                    SKYRECOM_REG_EDI(ctx) = (uint32_t)((int32_t)edi + step);
                    cnt--;
                    if (has_rep) {
                        SKYRECOM_REG_ECX(ctx) = cnt;
                    }
                }
                __atomic_thread_fence(__ATOMIC_ACQ_REL);
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_STOSB:
            case ZYDIS_MNEMONIC_STOSW:
            case ZYDIS_MNEMONIC_STOSD: {
                uint32_t sz = (m == ZYDIS_MNEMONIC_STOSB) ? 1u : ((m == ZYDIS_MNEMONIC_STOSW) ? 2u : 4u);
                int32_t step = (st.eflags & X86_DF) ? -(int32_t)sz : (int32_t)sz;
                int has_rep = (insn->attributes & (ZYDIS_ATTRIB_HAS_REP | ZYDIS_ATTRIB_HAS_REPE | ZYDIS_ATTRIB_HAS_REPNE)) != 0u;
                uint32_t cnt = has_rep ? SKYRECOM_REG_ECX(ctx) : 1u;
                uint32_t val = SKYRECOM_REG_EAX(ctx);
                if (cnt > 0u) __atomic_thread_fence(__ATOMIC_RELEASE);
                while (cnt > 0u) {
                    uint32_t edi = SKYRECOM_REG_EDI(ctx);
                    if (sz == 1u)      vm_wr8(&st,  edi, (uint8_t)val);
                    else if (sz == 2u) vm_wr16(&st, edi, (uint16_t)val);
                    else               vm_wr32(&st, edi, val);
                    SKYRECOM_REG_EDI(ctx) = (uint32_t)((int32_t)edi + step);
                    cnt--;
                    if (has_rep) SKYRECOM_REG_ECX(ctx) = cnt;
                }
                __atomic_thread_fence(__ATOMIC_RELEASE);
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_LODSB:
            case ZYDIS_MNEMONIC_LODSW:
            case ZYDIS_MNEMONIC_LODSD: {
                uint32_t sz = (m == ZYDIS_MNEMONIC_LODSB) ? 1u : ((m == ZYDIS_MNEMONIC_LODSW) ? 2u : 4u);
                int32_t step = (st.eflags & X86_DF) ? -(int32_t)sz : (int32_t)sz;
                int has_rep = (insn->attributes & (ZYDIS_ATTRIB_HAS_REP | ZYDIS_ATTRIB_HAS_REPE | ZYDIS_ATTRIB_HAS_REPNE)) != 0u;
                uint32_t cnt = has_rep ? SKYRECOM_REG_ECX(ctx) : 1u;
                while (cnt > 0u) {
                    uint32_t esi = SKYRECOM_REG_ESI(ctx);
                    if (sz == 1u)      vm_write_reg(&st, ZYDIS_REGISTER_AL,  vm_rd8(&st,  esi));
                    else if (sz == 2u) vm_write_reg(&st, ZYDIS_REGISTER_AX,  vm_rd16(&st, esi));
                    else               SKYRECOM_REG_EAX(ctx) = vm_rd32(&st, esi);
                    SKYRECOM_REG_ESI(ctx) = (uint32_t)((int32_t)esi + step);
                    cnt--;
                    if (has_rep) SKYRECOM_REG_ECX(ctx) = cnt;
                }
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_CMPSB:
            case ZYDIS_MNEMONIC_CMPSW:
            case ZYDIS_MNEMONIC_CMPSD: {
                if (m == ZYDIS_MNEMONIC_CMPSD && insn->operand_count_visible >= 2u &&
                    ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                    x86_vm_exec_fpu_sse(&st, insn, ops);
                    st.eip = next_eip;
                    break;
                }
                uint32_t sz = (m == ZYDIS_MNEMONIC_CMPSB) ? 1u : ((m == ZYDIS_MNEMONIC_CMPSW) ? 2u : 4u);
                int32_t step = (st.eflags & X86_DF) ? -(int32_t)sz : (int32_t)sz;
                int repz  = (insn->attributes & ZYDIS_ATTRIB_HAS_REPE) != 0u;
                int repnz = (insn->attributes & ZYDIS_ATTRIB_HAS_REPNE) != 0u;
                uint32_t cnt = (repz || repnz) ? SKYRECOM_REG_ECX(ctx) : 1u;
                while (cnt > 0u) {
                    uint32_t esi = SKYRECOM_REG_ESI(ctx), edi = SKYRECOM_REG_EDI(ctx);
                    uint32_t a = (sz == 1u) ? vm_rd8(&st, esi) : ((sz == 2u) ? vm_rd16(&st, esi) : vm_rd32(&st, esi));
                    uint32_t b = (sz == 1u) ? vm_rd8(&st, edi) : ((sz == 2u) ? vm_rd16(&st, edi) : vm_rd32(&st, edi));
                    (void)alu_sub(&st, a, b, 0u, sz * 8u);
                    SKYRECOM_REG_ESI(ctx) = (uint32_t)((int32_t)esi + step);
                    SKYRECOM_REG_EDI(ctx) = (uint32_t)((int32_t)edi + step);
                    cnt--;
                    if (repz || repnz) SKYRECOM_REG_ECX(ctx) = cnt;
                    if (repz  && !(st.eflags & X86_ZF)) break;
                    if (repnz &&  (st.eflags & X86_ZF)) break;
                }
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_SCASB:
            case ZYDIS_MNEMONIC_SCASW:
            case ZYDIS_MNEMONIC_SCASD: {
                uint32_t sz = (m == ZYDIS_MNEMONIC_SCASB) ? 1u : ((m == ZYDIS_MNEMONIC_SCASW) ? 2u : 4u);
                int32_t step = (st.eflags & X86_DF) ? -(int32_t)sz : (int32_t)sz;
                int repz  = (insn->attributes & ZYDIS_ATTRIB_HAS_REPE) != 0u;
                int repnz = (insn->attributes & ZYDIS_ATTRIB_HAS_REPNE) != 0u;
                uint32_t cnt = (repz || repnz) ? SKYRECOM_REG_ECX(ctx) : 1u;
                uint32_t acc = SKYRECOM_REG_EAX(ctx) & vm_val_mask(sz * 8u);
                while (cnt > 0u) {
                    uint32_t edi = SKYRECOM_REG_EDI(ctx);
                    uint32_t b = (sz == 1u) ? vm_rd8(&st, edi) : ((sz == 2u) ? vm_rd16(&st, edi) : vm_rd32(&st, edi));
                    (void)alu_sub(&st, acc, b, 0u, sz * 8u);
                    SKYRECOM_REG_EDI(ctx) = (uint32_t)((int32_t)edi + step);
                    cnt--;
                    if (repz || repnz) SKYRECOM_REG_ECX(ctx) = cnt;
                    if (repz  && !(st.eflags & X86_ZF)) break;
                    if (repnz &&  (st.eflags & X86_ZF)) break;
                }
                st.eip = next_eip;
                break;
            }

            /* ==================== Control Flow ==================== */
            case ZYDIS_MNEMONIC_JO:   st.eip = vm_check_cc(st.eflags, 0x0) ? (uint32_t)(next_eip + (int32_t)ops[0].imm.value.s) : next_eip; break;
            case ZYDIS_MNEMONIC_JNO:  st.eip = vm_check_cc(st.eflags, 0x1) ? (uint32_t)(next_eip + (int32_t)ops[0].imm.value.s) : next_eip; break;
            case ZYDIS_MNEMONIC_JB:   st.eip = vm_check_cc(st.eflags, 0x2) ? (uint32_t)(next_eip + (int32_t)ops[0].imm.value.s) : next_eip; break;
            case ZYDIS_MNEMONIC_JNB:  st.eip = vm_check_cc(st.eflags, 0x3) ? (uint32_t)(next_eip + (int32_t)ops[0].imm.value.s) : next_eip; break;
            case ZYDIS_MNEMONIC_JZ:   st.eip = vm_check_cc(st.eflags, 0x4) ? (uint32_t)(next_eip + (int32_t)ops[0].imm.value.s) : next_eip; break;
            case ZYDIS_MNEMONIC_JNZ:  st.eip = vm_check_cc(st.eflags, 0x5) ? (uint32_t)(next_eip + (int32_t)ops[0].imm.value.s) : next_eip; break;
            case ZYDIS_MNEMONIC_JBE:  st.eip = vm_check_cc(st.eflags, 0x6) ? (uint32_t)(next_eip + (int32_t)ops[0].imm.value.s) : next_eip; break;
            case ZYDIS_MNEMONIC_JNBE: st.eip = vm_check_cc(st.eflags, 0x7) ? (uint32_t)(next_eip + (int32_t)ops[0].imm.value.s) : next_eip; break;
            case ZYDIS_MNEMONIC_JS:   st.eip = vm_check_cc(st.eflags, 0x8) ? (uint32_t)(next_eip + (int32_t)ops[0].imm.value.s) : next_eip; break;
            case ZYDIS_MNEMONIC_JNS:  st.eip = vm_check_cc(st.eflags, 0x9) ? (uint32_t)(next_eip + (int32_t)ops[0].imm.value.s) : next_eip; break;
            case ZYDIS_MNEMONIC_JP:   st.eip = vm_check_cc(st.eflags, 0xA) ? (uint32_t)(next_eip + (int32_t)ops[0].imm.value.s) : next_eip; break;
            case ZYDIS_MNEMONIC_JNP:  st.eip = vm_check_cc(st.eflags, 0xB) ? (uint32_t)(next_eip + (int32_t)ops[0].imm.value.s) : next_eip; break;
            case ZYDIS_MNEMONIC_JL:   st.eip = vm_check_cc(st.eflags, 0xC) ? (uint32_t)(next_eip + (int32_t)ops[0].imm.value.s) : next_eip; break;
            case ZYDIS_MNEMONIC_JNL:  st.eip = vm_check_cc(st.eflags, 0xD) ? (uint32_t)(next_eip + (int32_t)ops[0].imm.value.s) : next_eip; break;
            case ZYDIS_MNEMONIC_JLE:  st.eip = vm_check_cc(st.eflags, 0xE) ? (uint32_t)(next_eip + (int32_t)ops[0].imm.value.s) : next_eip; break;
            case ZYDIS_MNEMONIC_JNLE: st.eip = vm_check_cc(st.eflags, 0xF) ? (uint32_t)(next_eip + (int32_t)ops[0].imm.value.s) : next_eip; break;
            case ZYDIS_MNEMONIC_JECXZ:
                st.eip = (SKYRECOM_REG_ECX(ctx) == 0u) ? (uint32_t)(next_eip + (int32_t)ops[0].imm.value.s) : next_eip;
                break;
            case ZYDIS_MNEMONIC_LOOP:
                SKYRECOM_REG_ECX(ctx) -= 1u;
                st.eip = (SKYRECOM_REG_ECX(ctx) != 0u) ? (uint32_t)(next_eip + (int32_t)ops[0].imm.value.s) : next_eip;
                break;
            case ZYDIS_MNEMONIC_LOOPE:
                SKYRECOM_REG_ECX(ctx) -= 1u;
                st.eip = (SKYRECOM_REG_ECX(ctx) != 0u && (st.eflags & X86_ZF)) ? (uint32_t)(next_eip + (int32_t)ops[0].imm.value.s) : next_eip;
                break;
            case ZYDIS_MNEMONIC_LOOPNE:
                SKYRECOM_REG_ECX(ctx) -= 1u;
                st.eip = (SKYRECOM_REG_ECX(ctx) != 0u && !(st.eflags & X86_ZF)) ? (uint32_t)(next_eip + (int32_t)ops[0].imm.value.s) : next_eip;
                break;

            case ZYDIS_MNEMONIC_JMP: {
                if (__builtin_expect(ops[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE, 1)) {
                    uint8_t dk = slot->direct_kind;
                    if (__builtin_expect(dk == VM_DIRECT_LOCAL, 1)) {
                        st.eip = slot->direct_target;
                        break;
                    }
                    if (dk == VM_DIRECT_AOT) {
                        recomp_func_t aot_fn = slot->direct_fn;
                        uint32_t target = slot->direct_target;
                        local_aot++;
                        uint32_t saved_cur = ctx->cur_func;
                        ctx->cur_func = target;
                        ctx->flag_cf  = (st.eflags & X86_CF) ? 1u : 0u;
                        uint32_t sp = SKYRECOM_REG_ESP(ctx);
                        uint32_t orig_ret = vm_rd32(&st, sp);
                        vm_wr32(&st, sp, RECOMP_VM_RETADDR);
                        skyrecom_aot_invoke_pinned(aot_fn);
                        ctx->cur_func = saved_cur;
                        epoch = __atomic_load_n(&s_cache_epoch, __ATOMIC_ACQUIRE);
                        if (orig_ret == RECOMP_VM_RETADDR || (stop_ret != 0u && orig_ret == stop_ret)) {
                            if (out_hit_vm_ret) *out_hit_vm_ret = (orig_ret == RECOMP_VM_RETADDR) ? 1 : 0;
                            goto done_ok;
                        }
                        st.eip = orig_ret;
                        break;
                    }
                    if (dk == VM_DIRECT_BRIDGE) {
                        recomp_func_t raw_br = slot->direct_fn;
                        uint32_t target = slot->direct_target;
                        local_br++;
                        uint32_t saved_cur = ctx->cur_func;
                        ctx->cur_func = target;
                        uint32_t ret_va = vm_rd32(&st, SKYRECOM_REG_ESP(ctx));
                        raw_br();
                        ctx->cur_func = saved_cur;
                        epoch = __atomic_load_n(&s_cache_epoch, __ATOMIC_ACQUIRE);
                        if (__builtin_expect((t_seh_unwound | t_seh_redirect_eip) != 0u, 0)) {
                            if (t_seh_unwound != 0u) goto done_ok;
                            uint32_t redir = t_seh_redirect_eip;
                            t_seh_redirect_eip = 0u;
                            st.eip = redir;
                            if (redir == RECOMP_VM_RETADDR || (stop_ret != 0u && redir == stop_ret)) {
                                if (out_hit_vm_ret) *out_hit_vm_ret = (redir == RECOMP_VM_RETADDR) ? 1 : 0;
                                goto done_ok;
                            }
                            break;
                        }
                        if (ret_va == RECOMP_VM_RETADDR || (stop_ret != 0u && ret_va == stop_ret)) {
                            if (out_hit_vm_ret) *out_hit_vm_ret = (ret_va == RECOMP_VM_RETADDR) ? 1 : 0;
                            goto done_ok;
                        }
                        st.eip = ret_va;
                        break;
                    }
                    uint32_t target = (uint32_t)(next_eip + (int32_t)ops[0].imm.value.s);
                    uint8_t out_kind = VM_DIRECT_NONE;
                    recomp_func_t out_fn = NULL;
                    int tr = vm_transfer_target(&st, target, next_eip, 0, stop_ret, &out_kind, &out_fn, &local_aot, &local_br);
                    uint32_t new_epoch = __atomic_load_n(&s_cache_epoch, __ATOMIC_ACQUIRE);
                    if (tr == 0 && new_epoch == epoch && out_kind != VM_DIRECT_NONE && slot->tag == want_tag) {
                        slot->direct_target = target;
                        slot->direct_fn     = out_fn;
                        slot->direct_kind   = out_kind;
                    }
                    epoch = new_epoch;
                    if (tr > 0) {
                        if (out_hit_vm_ret) *out_hit_vm_ret = (st.eip == RECOMP_VM_RETADDR) ? 1 : 0;
                        goto done_ok;
                    }
                    if (tr < 0) {
                        vm_prof_sample_and_maybe_report(cur_eip, &local_insns, &local_hits, &local_misses, &local_aot, &local_br);
                        return tr;
                    }
                    break;
                }
                uint32_t target = vm_read_op(&st, &ops[0], 32u);
                /* Fast IAT JMP [disp32] target cache (verified against live target VA every call!) */
                if (__builtin_expect(slot->direct_target == target && slot->direct_kind != VM_DIRECT_NONE, 1)) {
                    uint8_t dk = slot->direct_kind;
                    if (dk == VM_DIRECT_BRIDGE) {
                        recomp_func_t raw_br = slot->direct_fn;
                        local_br++;
                        uint32_t saved_cur = ctx->cur_func;
                        ctx->cur_func = target;
                        uint32_t ret_va = vm_rd32(&st, SKYRECOM_REG_ESP(ctx));
                        raw_br();
                        ctx->cur_func = saved_cur;
                        epoch = __atomic_load_n(&s_cache_epoch, __ATOMIC_ACQUIRE);
                        if (__builtin_expect((t_seh_unwound | t_seh_redirect_eip) != 0u, 0)) {
                            if (t_seh_unwound != 0u) goto done_ok;
                            uint32_t redir = t_seh_redirect_eip;
                            t_seh_redirect_eip = 0u;
                            st.eip = redir;
                            if (redir == RECOMP_VM_RETADDR || (stop_ret != 0u && redir == stop_ret)) {
                                if (out_hit_vm_ret) *out_hit_vm_ret = (redir == RECOMP_VM_RETADDR) ? 1 : 0;
                                goto done_ok;
                            }
                            break;
                        }
                        if (ret_va == RECOMP_VM_RETADDR || (stop_ret != 0u && ret_va == stop_ret)) {
                            if (out_hit_vm_ret) *out_hit_vm_ret = (ret_va == RECOMP_VM_RETADDR) ? 1 : 0;
                            goto done_ok;
                        }
                        st.eip = ret_va;
                        break;
                    }
                    if (dk == VM_DIRECT_AOT) {
                        recomp_func_t aot_fn = slot->direct_fn;
                        local_aot++;
                        uint32_t saved_cur = ctx->cur_func;
                        ctx->cur_func = target;
                        ctx->flag_cf  = (st.eflags & X86_CF) ? 1u : 0u;
                        uint32_t sp = SKYRECOM_REG_ESP(ctx);
                        uint32_t orig_ret = vm_rd32(&st, sp);
                        vm_wr32(&st, sp, RECOMP_VM_RETADDR);
                        skyrecom_aot_invoke_pinned(aot_fn);
                        ctx->cur_func = saved_cur;
                        epoch = __atomic_load_n(&s_cache_epoch, __ATOMIC_ACQUIRE);
                        if (orig_ret == RECOMP_VM_RETADDR || (stop_ret != 0u && orig_ret == stop_ret)) {
                            if (out_hit_vm_ret) *out_hit_vm_ret = (orig_ret == RECOMP_VM_RETADDR) ? 1 : 0;
                            goto done_ok;
                        }
                        st.eip = orig_ret;
                        break;
                    }
                }
                uint8_t out_kind = VM_DIRECT_NONE;
                recomp_func_t out_fn = NULL;
                int tr = vm_transfer_target(&st, target, next_eip, 0, stop_ret, &out_kind, &out_fn, &local_aot, &local_br);
                uint32_t new_epoch = __atomic_load_n(&s_cache_epoch, __ATOMIC_ACQUIRE);
                if (tr == 0 && new_epoch == epoch && (out_kind == VM_DIRECT_BRIDGE || out_kind == VM_DIRECT_AOT) && slot->tag == want_tag) {
                    slot->direct_target = target;
                    slot->direct_fn     = out_fn;
                    slot->direct_kind   = out_kind;
                }
                epoch = new_epoch;
                if (tr > 0) {
                    if (out_hit_vm_ret) *out_hit_vm_ret = (st.eip == RECOMP_VM_RETADDR) ? 1 : 0;
                    goto done_ok;
                }
                if (tr < 0) {
                    vm_prof_sample_and_maybe_report(cur_eip, &local_insns, &local_hits, &local_misses, &local_aot, &local_br);
                    return tr;
                }
                break;
            }
            case ZYDIS_MNEMONIC_CALL: {
                if (__builtin_expect(ops[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE, 1)) {
                    uint8_t dk = slot->direct_kind;
                    if (__builtin_expect(dk == VM_DIRECT_LOCAL, 1)) {
                        vm_push32(&st, next_eip);
                        st.eip = slot->direct_target;
                        break;
                    }
                    if (dk == VM_DIRECT_AOT) {
                        recomp_func_t aot_fn = slot->direct_fn;
                        uint32_t target = slot->direct_target;
                        local_aot++;
                        uint32_t saved_cur = ctx->cur_func;
                        ctx->cur_func = target;
                        ctx->flag_cf  = (st.eflags & X86_CF) ? 1u : 0u;
                        vm_push32(&st, RECOMP_VM_RETADDR);
                        skyrecom_aot_invoke_pinned(aot_fn);
                        ctx->cur_func = saved_cur;
                        epoch = __atomic_load_n(&s_cache_epoch, __ATOMIC_ACQUIRE);
                        st.eip = next_eip;
                        break;
                    }
                    if (dk == VM_DIRECT_BRIDGE) {
                        recomp_func_t raw_br = slot->direct_fn;
                        uint32_t target = slot->direct_target;
                        local_br++;
                        uint32_t saved_cur = ctx->cur_func;
                        ctx->cur_func = target;
                        vm_push32(&st, next_eip);
                        raw_br();
                        ctx->cur_func = saved_cur;
                        epoch = __atomic_load_n(&s_cache_epoch, __ATOMIC_ACQUIRE);
                        if (__builtin_expect((t_seh_unwound | t_seh_redirect_eip) != 0u, 0)) {
                            if (t_seh_unwound != 0u) goto done_ok;
                            uint32_t redir = t_seh_redirect_eip;
                            t_seh_redirect_eip = 0u;
                            st.eip = redir;
                            if (redir == RECOMP_VM_RETADDR || (stop_ret != 0u && redir == stop_ret)) {
                                if (out_hit_vm_ret) *out_hit_vm_ret = (redir == RECOMP_VM_RETADDR) ? 1 : 0;
                                goto done_ok;
                            }
                            break;
                        }
                        st.eip = next_eip;
                        break;
                    }
                    uint32_t target = (uint32_t)(next_eip + (int32_t)ops[0].imm.value.s);
                    uint8_t out_kind = VM_DIRECT_NONE;
                    recomp_func_t out_fn = NULL;
                    int tr = vm_transfer_target(&st, target, next_eip, 1, stop_ret, &out_kind, &out_fn, &local_aot, &local_br);
                    uint32_t new_epoch = __atomic_load_n(&s_cache_epoch, __ATOMIC_ACQUIRE);
                    if (tr == 0 && new_epoch == epoch && out_kind != VM_DIRECT_NONE && slot->tag == want_tag) {
                        slot->direct_target = target;
                        slot->direct_fn     = out_fn;
                        slot->direct_kind   = out_kind;
                    }
                    epoch = new_epoch;
                    if (tr > 0) {
                        if (out_hit_vm_ret) *out_hit_vm_ret = (st.eip == RECOMP_VM_RETADDR) ? 1 : 0;
                        goto done_ok;
                    }
                    if (tr < 0) {
                        vm_prof_sample_and_maybe_report(cur_eip, &local_insns, &local_hits, &local_misses, &local_aot, &local_br);
                        return tr;
                    }
                    break;
                }
                uint32_t target = vm_read_op(&st, &ops[0], 32u);
                /* Fast indirect CALL [IAT] / monomorphic vtable target cache (verified against live target VA!) */
                if (__builtin_expect(slot->direct_target == target && slot->direct_kind != VM_DIRECT_NONE, 1)) {
                    uint8_t dk = slot->direct_kind;
                    if (dk == VM_DIRECT_BRIDGE) {
                        recomp_func_t raw_br = slot->direct_fn;
                        local_br++;
                        uint32_t saved_cur = ctx->cur_func;
                        ctx->cur_func = target;
                        vm_push32(&st, next_eip);
                        raw_br();
                        ctx->cur_func = saved_cur;
                        epoch = __atomic_load_n(&s_cache_epoch, __ATOMIC_ACQUIRE);
                        if (__builtin_expect((t_seh_unwound | t_seh_redirect_eip) != 0u, 0)) {
                            if (t_seh_unwound != 0u) goto done_ok;
                            uint32_t redir = t_seh_redirect_eip;
                            t_seh_redirect_eip = 0u;
                            st.eip = redir;
                            if (redir == RECOMP_VM_RETADDR || (stop_ret != 0u && redir == stop_ret)) {
                                if (out_hit_vm_ret) *out_hit_vm_ret = (redir == RECOMP_VM_RETADDR) ? 1 : 0;
                                goto done_ok;
                            }
                            break;
                        }
                        st.eip = next_eip;
                        break;
                    }
                    if (dk == VM_DIRECT_AOT) {
                        recomp_func_t aot_fn = slot->direct_fn;
                        local_aot++;
                        uint32_t saved_cur = ctx->cur_func;
                        ctx->cur_func = target;
                        ctx->flag_cf  = (st.eflags & X86_CF) ? 1u : 0u;
                        vm_push32(&st, RECOMP_VM_RETADDR);
                        skyrecom_aot_invoke_pinned(aot_fn);
                        ctx->cur_func = saved_cur;
                        epoch = __atomic_load_n(&s_cache_epoch, __ATOMIC_ACQUIRE);
                        st.eip = next_eip;
                        break;
                    }
                }
                uint8_t out_kind = VM_DIRECT_NONE;
                recomp_func_t out_fn = NULL;
                int tr = vm_transfer_target(&st, target, next_eip, 1, stop_ret, &out_kind, &out_fn, &local_aot, &local_br);
                uint32_t new_epoch = __atomic_load_n(&s_cache_epoch, __ATOMIC_ACQUIRE);
                if (tr == 0 && new_epoch == epoch && (out_kind == VM_DIRECT_BRIDGE || out_kind == VM_DIRECT_AOT) && slot->tag == want_tag) {
                    slot->direct_target = target;
                    slot->direct_fn     = out_fn;
                    slot->direct_kind   = out_kind;
                }
                epoch = new_epoch;
                if (tr > 0) {
                    if (out_hit_vm_ret) *out_hit_vm_ret = (st.eip == RECOMP_VM_RETADDR) ? 1 : 0;
                    goto done_ok;
                }
                if (tr < 0) {
                    vm_prof_sample_and_maybe_report(cur_eip, &local_insns, &local_hits, &local_misses, &local_aot, &local_br);
                    return tr;
                }
                break;
            }
            case ZYDIS_MNEMONIC_RET: {
                uint32_t ret_va = vm_pop32(&st);
                if (insn->operand_count_visible >= 1u && ops[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
                    SKYRECOM_REG_ESP(ctx) += (uint32_t)ops[0].imm.value.u;
                }
                if (vm_match_stop_ret(ret_va, stop_ret, out_hit_vm_ret)) {
                    goto done_ok;
                }
                if (__builtin_expect(ret_va < SKYRECOM_MIN_VALID_VA, 0)) {
                    fprintf(stderr,
                            "[SKYRECOM:VM:FAULT] RET to invalid VA=0x%08X from EIP=0x%08X (esp=%08X ebp=%08X tid=%u)\n",
                            ret_va, cur_eip, SKYRECOM_REG_ESP(ctx), SKYRECOM_REG_EBP(ctx), ctx->guest_tid);
                    fflush(stderr);
                    s_stat_fault_eip  = cur_eip;
                    s_stat_fault_mnem = 0xFFFF0003u;
                    vm_prof_sample_and_maybe_report(cur_eip, &local_insns, &local_hits, &local_misses, &local_aot, &local_br);
                    return -1;
                }
                if (__builtin_expect(skyrecom_dispatcher_lookup_raw_bridge(ret_va) != NULL, 0)) {
                    int tr = vm_transfer_target(&st, ret_va, 0u, 0, stop_ret, NULL, NULL, &local_aot, &local_br);
                    epoch = __atomic_load_n(&s_cache_epoch, __ATOMIC_ACQUIRE);
                    if (tr > 0) {
                        if (out_hit_vm_ret) *out_hit_vm_ret = (st.eip == RECOMP_VM_RETADDR) ? 1 : 0;
                        goto done_ok;
                    }
                    if (tr < 0) {
                        vm_prof_sample_and_maybe_report(cur_eip, &local_insns, &local_hits, &local_misses, &local_aot, &local_br);
                        return tr;
                    }
                    break;
                }
                st.eip = ret_va;
                break;
            }

            /* ==================== System / CPUID / RDTSC ==================== */
            case ZYDIS_MNEMONIC_RDTSC: {
                uint64_t t = 0u;
#if defined(_WIN32)
                LARGE_INTEGER li; QueryPerformanceCounter(&li); t = (uint64_t)li.QuadPart * 100ull;
#elif defined(__aarch64__)
                /* Match native ARM64 JIT RDTSC (mrs cntvct_el0) so interpreter <-> JIT
                 * transitions remain strictly monotonic on the same clock domain. */
                __asm__ __volatile__("mrs %0, cntvct_el0" : "=r"(t));
#else
                struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
                t = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#endif
                SKYRECOM_REG_EAX(ctx) = (uint32_t)(t & 0xFFFFFFFFu);
                SKYRECOM_REG_EDX(ctx) = (uint32_t)(t >> 32);
                st.eip = next_eip;
                break;
            }
            case ZYDIS_MNEMONIC_CPUID: {
                uint32_t leaf = SKYRECOM_REG_EAX(ctx);
                if (leaf == 0u) {
                    SKYRECOM_REG_EAX(ctx) = 1u;
                    SKYRECOM_REG_EBX(ctx) = 0x756E6547u; /* "Genu" */
                    SKYRECOM_REG_EDX(ctx) = 0x49656E69u; /* "ineI" */
                    SKYRECOM_REG_ECX(ctx) = 0x6C65746Eu; /* "ntel" */
                } else if (leaf == 1u) {
                    SKYRECOM_REG_EAX(ctx) = 0x000206A7u;
                    SKYRECOM_REG_EBX(ctx) = 0x00040800u;
                    /* SSE3 | SSSE3 | SSE4.1 | POPCNT | CMPXCHG16B */
                    SKYRECOM_REG_ECX(ctx) = (1u << 0) | (1u << 9) | (1u << 19) | (1u << 23);
                    /* FPU | TSC | CMOV | MMX | FXSR | SSE | SSE2 */
                    SKYRECOM_REG_EDX(ctx) = (1u << 0) | (1u << 4) | (1u << 8) | (1u << 15) |
                                            (1u << 23) | (1u << 24) | (1u << 25) | (1u << 26);
                } else {
                    SKYRECOM_REG_EAX(ctx) = 0u; SKYRECOM_REG_EBX(ctx) = 0u;
                    SKYRECOM_REG_ECX(ctx) = 0u; SKYRECOM_REG_EDX(ctx) = 0u;
                }
                st.eip = next_eip;
                break;
            }

            /* ==================== FPU / MMX / SSE Fallback ==================== */
            default: {
                int handled = x86_vm_exec_fpu_sse(&st, insn, ops);
                if (handled > 0) {
                    st.eip = next_eip;
                    break;
                }
                s_stat_fault_eip  = cur_eip;
                s_stat_fault_mnem = (uint32_t)m;
                fprintf(stderr, "[SKYRECOM:VM:FAULT] Unsupported x86-32 mnemonic=%u at EIP=0x%08X (len=%u)\n",
                        (unsigned)m, cur_eip, (unsigned)insn->length);
                fflush(stderr);
                vm_prof_sample_and_maybe_report(cur_eip, &local_insns, &local_hits, &local_misses, &local_aot, &local_br);
                return -3;
            }
        }
    }

done_ok:
    if (__builtin_expect(t_seh_unwound != 0u, 0)) {
        if (t_seh_hit_stop_ret != 0u) {
            if (stop_ret != 0u && t_seh_hit_stop_ret == stop_ret) {
                t_seh_hit_stop_ret = 0u;
                t_seh_unwound = 0u;
                if (out_hit_vm_ret) *out_hit_vm_ret = 0;
            } else {
                if (out_hit_vm_ret) *out_hit_vm_ret = 0;
                if (stop_ret == 0u) {
                    t_seh_hit_stop_ret = 0u;
                    t_seh_unwound = 0u;
                }
            }
        } else {
            if (out_hit_vm_ret) *out_hit_vm_ret = 1;
            if (stop_ret == 0u) t_seh_unwound = 0u;
        }
    }
    ctx->flag_cf = (st.eflags & X86_CF) ? 1u : 0u;
#if defined(_WIN32) || defined(SKYRECOM_VM_PROF_ENABLED)
    if (local_insns)  __atomic_fetch_add(&s_stat_insns,        local_insns,  __ATOMIC_RELAXED);
    if (local_hits)   __atomic_fetch_add(&s_stat_cache_hits,   local_hits,   __ATOMIC_RELAXED);
    if (local_misses) __atomic_fetch_add(&s_stat_cache_misses, local_misses, __ATOMIC_RELAXED);
    if (local_aot)    __atomic_fetch_add(&s_stat_aot_calls,    local_aot,    __ATOMIC_RELAXED);
    if (local_br)     __atomic_fetch_add(&s_stat_bridge_calls, local_br,     __ATOMIC_RELAXED);
#endif
    return 0;
}

int skyrecom_x86_vm_run(uint32_t entry_eip) {
    return vm_run_core(entry_eip, 0u, NULL);
}

/* ============================================================================
 * Win32 x86-32 SEH Dispatch & Unwinding (FS:[0] -> MSVC __CxxFrameHandler3)
 * ============================================================================ */
__attribute__((cold, noinline))
static void seh_fill_guest_context(uint32_t* gctx, const SKYRECOM_CPU_CONTEXT* ctx,
                                   uint32_t eip, uint32_t esp, uint32_t eflags) {
    memset(gctx, 0, 0x2CCu);
    gctx[0x00u / 4u] = 0x0001003Fu; /* CONTEXT_i386 | CONTEXT_FULL | CONTEXT_FLOATING_POINT */
    gctx[0x1Cu / 4u] = 0x027Fu;     /* FloatSave.ControlWord */
    gctx[0x8Cu / 4u] = 0x2Bu;       /* SegGs */
    gctx[0x90u / 4u] = 0x53u;       /* SegFs */
    gctx[0x94u / 4u] = 0x2Bu;       /* SegEs */
    gctx[0x98u / 4u] = 0x2Bu;       /* SegDs */
    gctx[0x9Cu / 4u] = SKYRECOM_REG_EDI(ctx);
    gctx[0xA0u / 4u] = SKYRECOM_REG_ESI(ctx);
    gctx[0xA4u / 4u] = SKYRECOM_REG_EBX(ctx);
    gctx[0xA8u / 4u] = SKYRECOM_REG_EDX(ctx);
    gctx[0xACu / 4u] = SKYRECOM_REG_ECX(ctx);
    gctx[0xB0u / 4u] = SKYRECOM_REG_EAX(ctx);
    gctx[0xB4u / 4u] = SKYRECOM_REG_EBP(ctx);
    gctx[0xB8u / 4u] = eip;
    gctx[0xBCu / 4u] = 0x23u;       /* SegCs */
    gctx[0xC0u / 4u] = eflags;
    gctx[0xC4u / 4u] = esp;
    gctx[0xC8u / 4u] = 0x2Bu;       /* SegSs */
}

__attribute__((cold, noinline))
static int vm_seh_raise_internal(uint32_t code, uint32_t flags, uint32_t argc,
                                 uint32_t argv_va, uint32_t hw_fault_eip) {
    if (g_mem_base == 0) return 0;
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uint32_t teb_va = ctx->fs_base ? ctx->fs_base : ctx->teb_va;
    if (teb_va < SKYRECOM_MIN_VALID_VA) return 0;

    const uint32_t* teb_head = (const uint32_t*)guest_to_host_checked(teb_va, 4u, 0);
    if (!teb_head) return 0;
    uint32_t reg_va = *teb_head;
    if (reg_va == 0u || reg_va == 0xFFFFFFFFu) return 0;

    /* Save full throw-site guest state */
    uint32_t s_eax = SKYRECOM_REG_EAX(ctx), s_ecx = SKYRECOM_REG_ECX(ctx);
    uint32_t s_edx = SKYRECOM_REG_EDX(ctx), s_ebx = SKYRECOM_REG_EBX(ctx);
    uint32_t s_esp = SKYRECOM_REG_ESP(ctx), s_ebp = SKYRECOM_REG_EBP(ctx);
    uint32_t s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx);
    uint32_t s_fk = ctx->flag_k, s_fa = ctx->flag_a, s_fb = ctx->flag_b, s_fcf = ctx->flag_cf;
    uint32_t s_cur = ctx->cur_func;
    int32_t  s_ftop = ctx->fp_top;
    double   s_st[8]; memcpy(s_st, ctx->st, sizeof(s_st));
    uint64_t s_mm[8]; memcpy(s_mm, ctx->mm, sizeof(s_mm));
    SKYRECOM_XMM_REG s_xmm[8]; memcpy(s_xmm, ctx->xmm, sizeof(s_xmm));

    const uint32_t* p_ret = (const uint32_t*)guest_to_host_checked(s_esp, 4u, 0);
    uint32_t caller_ret = hw_fault_eip ? hw_fault_eip : (p_ret ? *p_ret : 0u);
    uint32_t ctx_esp    = hw_fault_eip ? s_esp : (s_esp + 20u);

    /* Allocate 1024-byte aligned guest frame below current ESP for EXCEPTION_RECORD + CONTEXT + DispCtx */
    uint32_t frame_va = (s_esp - 1024u) & ~15u;
    uint8_t* frame_host = (uint8_t*)guest_to_host_checked(frame_va, 1024u, 1);
    if (!frame_host) return 0;
    memset(frame_host, 0, 1024u);

    uint32_t exrec_va = frame_va + 0x000u;
    uint32_t ctx_va   = frame_va + 0x060u;
    uint32_t disp_va  = frame_va + 0x340u;

    uint32_t* exrec = (uint32_t*)(frame_host + 0x000u);
    uint32_t nparams = (argc > 15u) ? 15u : argc;
    exrec[0] = code;
    exrec[1] = flags & 1u; /* EH_NONCONTINUABLE */
    exrec[2] = 0u;         /* ExceptionRecord */
    exrec[3] = caller_ret; /* ExceptionAddress */
    exrec[4] = nparams;
    if (nparams > 0u && argv_va >= SKYRECOM_MIN_VALID_VA) {
        const uint32_t* src_args = (const uint32_t*)guest_to_host_checked(argv_va, nparams * 4u, 0);
        if (src_args) {
            for (uint32_t i = 0u; i < nparams; ++i) exrec[5u + i] = src_args[i];
        }
    }

    uint32_t* gctx = (uint32_t*)(frame_host + 0x060u);
    seh_fill_guest_context(gctx, ctx, caller_ret, ctx_esp, 0x00000202u | (s_fcf ? 1u : 0u));

    uint32_t depth = ++t_seh_depth;
    uint32_t stop_ret = 0xF00D0000u + ((depth & 0x3FFu) << 2);
    int handled = 0;

    for (uint32_t guard = 0u; guard < 64u && reg_va != 0u && reg_va != 0xFFFFFFFFu; ++guard) {
        const uint32_t* reg = (const uint32_t*)guest_to_host_checked(reg_va, 8u, 0);
        if (!reg) break;
        uint32_t next_va    = reg[0];
        uint32_t handler_va = reg[1];
        if (handler_va < SKYRECOM_MIN_VALID_VA) {
            reg_va = next_va;
            continue;
        }

        /* Build __cdecl call frame below frame_va: [esp]=stop_ret, [esp+4..16]=4 SEH args */
        uint32_t call_esp = (frame_va - 64u) & ~15u;
        uint32_t* call_stk = (uint32_t*)guest_to_host_checked(call_esp, 24u, 1);
        if (!call_stk) break;
        call_stk[0] = stop_ret;
        call_stk[1] = exrec_va;
        call_stk[2] = reg_va;
        call_stk[3] = ctx_va;
        call_stk[4] = disp_va;

        SKYRECOM_REG_ESP(ctx) = call_esp;
        ctx->cur_func = handler_va;

        int hit_vm_ret = 0;
        int rc = vm_run_core(handler_va, stop_ret, &hit_vm_ret);
        if (rc == 0 && t_seh_hit_stop_ret != 0u) {
            if (t_seh_hit_stop_ret == stop_ret) {
                t_seh_hit_stop_ret = 0u;
                t_seh_unwound = 0u;
                hit_vm_ret = 0;
            } else {
                t_seh_unwound = 1u;
                handled = 1;
                break;
            }
        }
        if (rc == 0 && hit_vm_ret) {
            /* Handler (e.g. MSVC __CxxFrameHandler3) caught exception, ran RtlUnwind + catch() +
             * continuation, and returned all the way to the outer RECOMP_VM_RETADDR! */
            uint32_t lc = __atomic_fetch_add(&s_seh_log_count, 1u, __ATOMIC_RELAXED);
            if (lc < 16u) {
                fprintf(stderr, "[SKYRECOM:SEH] Caught exception code=0x%08X via handler=0x%08X (frame=0x%08X)\n",
                        code, handler_va, reg_va);
                fflush(stderr);
            }
            t_seh_unwound = 1u;
            handled = 1;
            break;
        }

        uint32_t disp = SKYRECOM_REG_EAX(ctx);
        if (rc == 0 && disp == 0u /* ExceptionContinueExecution */) {
            const uint32_t* out_ctx = (const uint32_t*)guest_to_host_checked(ctx_va, 0xCCu, 0);
            if (out_ctx) {
                SKYRECOM_REG_EDI(ctx) = out_ctx[0x9Cu / 4u];
                SKYRECOM_REG_ESI(ctx) = out_ctx[0xA0u / 4u];
                SKYRECOM_REG_EBX(ctx) = out_ctx[0xA4u / 4u];
                SKYRECOM_REG_EDX(ctx) = out_ctx[0xA8u / 4u];
                SKYRECOM_REG_ECX(ctx) = out_ctx[0xACu / 4u];
                SKYRECOM_REG_EAX(ctx) = out_ctx[0xB0u / 4u];
                SKYRECOM_REG_EBP(ctx) = out_ctx[0xB4u / 4u];
                SKYRECOM_REG_ESP(ctx) = out_ctx[0xC4u / 4u];
                ctx->flag_cf = (out_ctx[0xC0u / 4u] & 1u) ? 1u : 0u;
                uint32_t new_eip = out_ctx[0xB8u / 4u];
                if (new_eip >= SKYRECOM_MIN_VALID_VA && new_eip != caller_ret) {
                    t_seh_redirect_eip = new_eip;
                }
            }
            ctx->cur_func = s_cur;
            handled = 2;
            break;
        }

        /* ExceptionContinueSearch (1) -> restore throw-site regs & try next SEH frame */
        SKYRECOM_REG_EAX(ctx) = s_eax; SKYRECOM_REG_ECX(ctx) = s_ecx;
        SKYRECOM_REG_EDX(ctx) = s_edx; SKYRECOM_REG_EBX(ctx) = s_ebx;
        SKYRECOM_REG_ESP(ctx) = s_esp; SKYRECOM_REG_EBP(ctx) = s_ebp;
        SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi;
        ctx->flag_k = s_fk; ctx->flag_a = s_fa; ctx->flag_b = s_fb; ctx->flag_cf = s_fcf;
        ctx->cur_func = s_cur;
        ctx->fp_top = s_ftop;
        memcpy(ctx->st, s_st, sizeof(s_st));
        memcpy(ctx->mm, s_mm, sizeof(s_mm));
        memcpy(ctx->xmm, s_xmm, sizeof(s_xmm));
        reg_va = next_va;
    }

    --t_seh_depth;
    return handled;
}

__attribute__((cold, noinline))
int skyrecom_x86_vm_seh_raise(uint32_t code, uint32_t flags, uint32_t argc, uint32_t argv_va) {
    return vm_seh_raise_internal(code, flags, argc, argv_va, 0u);
}

__attribute__((cold, noinline))
void skyrecom_x86_vm_seh_unwind(uint32_t target_frame, uint32_t target_ip,
                                uint32_t exrec_va, uint32_t ret_val, uint32_t caller_ret) {
    (void)ret_val;
    if (g_mem_base == 0) return;
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uint32_t teb_va = ctx->fs_base ? ctx->fs_base : ctx->teb_va;
    if (teb_va < SKYRECOM_MIN_VALID_VA) return;
    uint32_t* teb_head = (uint32_t*)guest_to_host_checked(teb_va, 4u, 1);
    if (!teb_head) return;

    uint32_t s_esp = SKYRECOM_REG_ESP(ctx);
    uint32_t s_ebx = SKYRECOM_REG_EBX(ctx), s_esi = SKYRECOM_REG_ESI(ctx);
    uint32_t s_edi = SKYRECOM_REG_EDI(ctx), s_ebp = SKYRECOM_REG_EBP(ctx);

    /* Allocate temporary guest buffer below current ESP for CONTEXT + DispCtx (+ fallback EXREC) */
    uint32_t frame_va = (s_esp - 1024u) & ~15u;
    uint8_t* frame_host = (uint8_t*)guest_to_host_checked(frame_va, 1024u, 1);
    if (!frame_host) return;
    memset(frame_host, 0, 1024u);

    uint32_t unwind_flags = 0x2u | (target_frame == 0u ? 0x4u : 0u); /* EH_UNWINDING [| EH_EXIT_UNWIND] */
    if (exrec_va < SKYRECOM_MIN_VALID_VA) {
        exrec_va = frame_va + 0x000u;
        uint32_t* ex = (uint32_t*)(frame_host + 0x000u);
        ex[0] = 0xC0000027u; /* STATUS_UNWIND */
        ex[1] = unwind_flags;
        ex[2] = 0u;
        ex[3] = caller_ret;
        ex[4] = 0u;
    } else {
        uint32_t* ex = (uint32_t*)guest_to_host_checked(exrec_va, 20u, 1);
        if (ex) ex[1] |= unwind_flags;
    }

    uint32_t ctx_va  = frame_va + 0x060u;
    uint32_t disp_va = frame_va + 0x340u;
    seh_fill_guest_context((uint32_t*)(frame_host + 0x060u), ctx, caller_ret, s_esp + 20u, 0x00000202u);

    /* Lower guest ESP below frame_va while invoking unwind handlers so nested calls never clobber it */
    SKYRECOM_REG_ESP(ctx) = frame_va - 16u;

    for (uint32_t guard = 0u; guard < 64u; ++guard) {
        uint32_t cur_reg = *teb_head;
        if (cur_reg == 0u || cur_reg == 0xFFFFFFFFu || cur_reg == target_frame) break;
        const uint32_t* reg = (const uint32_t*)guest_to_host_checked(cur_reg, 8u, 0);
        if (!reg) break;
        uint32_t next_reg   = reg[0];
        uint32_t handler_va = reg[1];
        /* Unlink BEFORE invoking handler (exact Windows RtlUnwind semantics) */
        *teb_head = next_reg;
        if (handler_va >= SKYRECOM_MIN_VALID_VA) {
            uint32_t h_args[4] = { exrec_va, cur_reg, ctx_va, disp_va };
            uint32_t disp = 1u;
            skyrecom_x86_vm_call_cdecl(handler_va, 4u, h_args, &disp);
        }
    }

    /* Restore callee-saved registers & original ESP (caller bridge finishes stdcall return) */
    SKYRECOM_REG_ESP(ctx) = s_esp;
    SKYRECOM_REG_EBX(ctx) = s_ebx;
    SKYRECOM_REG_ESI(ctx) = s_esi;
    SKYRECOM_REG_EDI(ctx) = s_edi;
    SKYRECOM_REG_EBP(ctx) = s_ebp;

    if (target_ip >= SKYRECOM_MIN_VALID_VA && target_ip != caller_ret) {
        t_seh_redirect_eip = target_ip;
    }
}

void skyrecom_vm_redirect_eip(uint32_t target_ip) {
    if (target_ip >= SKYRECOM_MIN_VALID_VA) {
        t_seh_redirect_eip = target_ip;
    }
}

/* ============================================================================
 * Clean Re-Entrant Host/C++ -> x86-32 Guest Call Helpers
 * ============================================================================ */
static int vm_call_internal(uint32_t fn_va, int is_thiscall, uint32_t this_va,
                            int is_cdecl, uint32_t argc, const uint32_t* args,
                            uint32_t* out_eax) {
    if (fn_va == 0u) return -1;
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();

    /* Save full caller guest state for safe nested re-entrancy */
    uint32_t s_eax = SKYRECOM_REG_EAX(ctx), s_ecx = SKYRECOM_REG_ECX(ctx);
    uint32_t s_edx = SKYRECOM_REG_EDX(ctx), s_ebx = SKYRECOM_REG_EBX(ctx);
    uint32_t s_esp = SKYRECOM_REG_ESP(ctx), s_ebp = SKYRECOM_REG_EBP(ctx);
    uint32_t s_esi = SKYRECOM_REG_ESI(ctx), s_edi = SKYRECOM_REG_EDI(ctx);
    uint32_t s_fk = ctx->flag_k, s_fa = ctx->flag_a, s_fb = ctx->flag_b, s_fcf = ctx->flag_cf;
    uint32_t s_cur = ctx->cur_func;
    int32_t  s_ftop = ctx->fp_top;
    double   s_st[8]; memcpy(s_st, ctx->st, sizeof(s_st));
    uint64_t s_mm[8]; memcpy(s_mm, ctx->mm, sizeof(s_mm));
    SKYRECOM_XMM_REG s_xmm[8]; memcpy(s_xmm, ctx->xmm, sizeof(s_xmm));
    uint32_t* fs0_ptr = (ctx->fs_base != 0u) ? (uint32_t*)guest_to_host_checked(ctx->fs_base, 4u, 1) : NULL;
    uint32_t  s_fs0   = fs0_ptr ? *fs0_ptr : 0xFFFFFFFFu;
    uint32_t  s_seh_unwound = t_seh_unwound;
    uint32_t  s_seh_redir   = t_seh_redirect_eip;

    /* Allocate 16-byte aligned nested guest stack frame below current ESP */
    uint32_t frame_bytes = (argc + 2u) * 4u;
    uint32_t call_esp = (s_esp - 64u - frame_bytes) & ~15u;
    uint32_t* frame = (uint32_t*)guest_to_host_checked(call_esp, frame_bytes, 1);
    if (!frame) return -1;
    frame[0] = RECOMP_VM_RETADDR;
    for (uint32_t i = 0u; i < argc; ++i) frame[1u + i] = args ? args[i] : 0u;

    SKYRECOM_REG_ESP(ctx) = call_esp;
    if (is_thiscall) SKYRECOM_REG_ECX(ctx) = this_va;
    ctx->cur_func = fn_va;
    t_seh_unwound = 0u;
    t_seh_redirect_eip = 0u;
    /* Isolate nested guest SEH chain so an unhandled exception inside a nested call
     * (e.g. isolated SKSEPlugin_Query/Load) can NEVER unwind across this host C frame
     * into an outer guest SEH handler (e.g. skse_1_9_32.dll SafeCallLoadPlugin). */
    if (fs0_ptr) *fs0_ptr = 0xFFFFFFFFu;

    int rc = skyrecom_x86_vm_run(fn_va);
    if (out_eax) *out_eax = SKYRECOM_REG_EAX(ctx);
    (void)is_cdecl;

    /* Always restore outer caller's FS:[0] SEH chain */
    if (fs0_ptr) *fs0_ptr = s_fs0;
    t_seh_unwound      = s_seh_unwound;
    t_seh_redirect_eip = s_seh_redir;

    /* Restore full caller guest state */
    SKYRECOM_REG_EAX(ctx) = s_eax; SKYRECOM_REG_ECX(ctx) = s_ecx;
    SKYRECOM_REG_EDX(ctx) = s_edx; SKYRECOM_REG_EBX(ctx) = s_ebx;
    SKYRECOM_REG_ESP(ctx) = s_esp; SKYRECOM_REG_EBP(ctx) = s_ebp;
    SKYRECOM_REG_ESI(ctx) = s_esi; SKYRECOM_REG_EDI(ctx) = s_edi;
    ctx->flag_k = s_fk; ctx->flag_a = s_fa; ctx->flag_b = s_fb; ctx->flag_cf = s_fcf;
    ctx->cur_func = s_cur;
    ctx->fp_top = s_ftop;
    memcpy(ctx->st, s_st, sizeof(s_st));
    memcpy(ctx->mm, s_mm, sizeof(s_mm));
    memcpy(ctx->xmm, s_xmm, sizeof(s_xmm));
    return rc;
}

int skyrecom_x86_vm_call_stdcall(uint32_t fn_va, uint32_t argc,
                                 const uint32_t* args, uint32_t* out_eax) {
    return vm_call_internal(fn_va, 0, 0u, 0, argc, args, out_eax);
}

int skyrecom_x86_vm_call_cdecl(uint32_t fn_va, uint32_t argc,
                               const uint32_t* args, uint32_t* out_eax) {
    return vm_call_internal(fn_va, 0, 0u, 1, argc, args, out_eax);
}

int skyrecom_x86_vm_call_thiscall(uint32_t fn_va, uint32_t this_va, uint32_t argc,
                                  const uint32_t* args, uint32_t* out_eax) {
    return vm_call_internal(fn_va, 1, this_va, 0, argc, args, out_eax);
}

/* ============================================================================
 * W^X-Safe AOT -> VM Entry Trampoline Pool (Zero RWX / Works on Existing libTESV.so!)
 * ============================================================================ */
#define SKYRECOM_MAX_VM_ENTRIES 1024u
static uint32_t s_vm_entry_vas[SKYRECOM_MAX_VM_ENTRIES];
static uint32_t s_vm_entry_count = 0u;

#if defined(_WIN32)
static INIT_ONCE s_vm_tramp_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION s_vm_tramp_cs;
static BOOL CALLBACK init_vm_tramp_cs(PINIT_ONCE o, PVOID p, PVOID* c) {
    (void)o; (void)p; (void)c; InitializeCriticalSection(&s_vm_tramp_cs); return TRUE;
}
static inline void vm_tramp_lock(void) {
    InitOnceExecuteOnce(&s_vm_tramp_once, init_vm_tramp_cs, NULL, NULL);
    EnterCriticalSection(&s_vm_tramp_cs);
}
static inline void vm_tramp_unlock(void) { LeaveCriticalSection(&s_vm_tramp_cs); }
#else
static pthread_mutex_t s_vm_tramp_mutex = PTHREAD_MUTEX_INITIALIZER;
static inline void vm_tramp_lock(void)   { pthread_mutex_lock(&s_vm_tramp_mutex); }
static inline void vm_tramp_unlock(void) { pthread_mutex_unlock(&s_vm_tramp_mutex); }
#endif

#if defined(SKYRECOM_SWIFTCALL_ABI)
__attribute__((noinline, swiftcall, visibility("default")))
skyrecom_gpr8_t skyrecom_x86_vm_enter_from_aot(
    uint32_t l_eax, uint32_t l_ecx, uint32_t l_edx, uint32_t l_ebx,
    uint32_t l_esp, uint32_t l_ebp, uint32_t l_esi, uint32_t l_edi,
    __attribute__((swift_context)) void* target_va_as_ptr)
{
    SKYRECOM_CPU_CONTEXT* ctx;
    __asm__("mov %0, x27" : "=r"(ctx));
    ctx->r_eax = l_eax; ctx->r_ecx = l_ecx; ctx->r_edx = l_edx; ctx->r_ebx = l_ebx;
    ctx->r_esp = l_esp; ctx->r_ebp = l_ebp; ctx->r_esi = l_esi; ctx->r_edi = l_edi;
    uint32_t va = (uint32_t)(uintptr_t)target_va_as_ptr;
    skyrecom_x86_vm_run(va);
    return (skyrecom_gpr8_t){
        ctx->r_eax, ctx->r_ecx, ctx->r_edx, ctx->r_ebx,
        ctx->r_esp, ctx->r_ebp, ctx->r_esi, ctx->r_edi
    };
}

__attribute__((noinline, cold, swiftcall, visibility("hidden")))
skyrecom_gpr8_t skyrecom_x86_vm_tail_from_aot(
    uint32_t l_eax, uint32_t l_ecx, uint32_t l_edx, uint32_t l_ebx,
    uint32_t l_esp, uint32_t l_ebp, uint32_t l_esi, uint32_t l_edi)
{
    SKYRECOM_CPU_CONTEXT* ctx;
    __asm__("mov %0, x27" : "=r"(ctx));
    ctx->r_eax = l_eax; ctx->r_ecx = l_ecx; ctx->r_edx = l_edx; ctx->r_ebx = l_ebx;
    ctx->r_esp = l_esp; ctx->r_ebp = l_ebp; ctx->r_esi = l_esi; ctx->r_edi = l_edi;
    uint32_t target_va = ctx->vm_target_va;
    /* O(1) L1D writable-page check: only rescans if plugin left this 4 KiB page RWX (zero binary search!) */
    skyrecom_text_patch_ensure_fresh(target_va);
    skyrecom_x86_vm_run(target_va);
    return (skyrecom_gpr8_t){
        ctx->r_eax, ctx->r_ecx, ctx->r_edx, ctx->r_ebx,
        ctx->r_esp, ctx->r_ebp, ctx->r_esi, ctx->r_edi
    };
}

#define DEFINE_VM_TRAMP_1(hex) \
    static __attribute__((swiftcall)) skyrecom_gpr8_t vm_entry_tramp_##hex( \
        uint32_t a, uint32_t c, uint32_t d, uint32_t b, \
        uint32_t sp, uint32_t bp, uint32_t si, uint32_t di) { \
        return skyrecom_x86_vm_enter_from_aot(a, c, d, b, sp, bp, si, di, (void*)(uintptr_t)s_vm_entry_vas[0x##hex]); \
    }
#else
#define DEFINE_VM_TRAMP_1(hex) \
    static void vm_entry_tramp_##hex(void) { \
        skyrecom_x86_vm_run(s_vm_entry_vas[0x##hex]); \
    }
#endif

#define DEFINE_VM_TRAMP_16H(p) \
    DEFINE_VM_TRAMP_1(p##0) DEFINE_VM_TRAMP_1(p##1) DEFINE_VM_TRAMP_1(p##2) DEFINE_VM_TRAMP_1(p##3) \
    DEFINE_VM_TRAMP_1(p##4) DEFINE_VM_TRAMP_1(p##5) DEFINE_VM_TRAMP_1(p##6) DEFINE_VM_TRAMP_1(p##7) \
    DEFINE_VM_TRAMP_1(p##8) DEFINE_VM_TRAMP_1(p##9) DEFINE_VM_TRAMP_1(p##A) DEFINE_VM_TRAMP_1(p##B) \
    DEFINE_VM_TRAMP_1(p##C) DEFINE_VM_TRAMP_1(p##D) DEFINE_VM_TRAMP_1(p##E) DEFINE_VM_TRAMP_1(p##F)
#define DEFINE_VM_TRAMP_256H(p) \
    DEFINE_VM_TRAMP_16H(p##0) DEFINE_VM_TRAMP_16H(p##1) DEFINE_VM_TRAMP_16H(p##2) DEFINE_VM_TRAMP_16H(p##3) \
    DEFINE_VM_TRAMP_16H(p##4) DEFINE_VM_TRAMP_16H(p##5) DEFINE_VM_TRAMP_16H(p##6) DEFINE_VM_TRAMP_16H(p##7) \
    DEFINE_VM_TRAMP_16H(p##8) DEFINE_VM_TRAMP_16H(p##9) DEFINE_VM_TRAMP_16H(p##A) DEFINE_VM_TRAMP_16H(p##B) \
    DEFINE_VM_TRAMP_16H(p##C) DEFINE_VM_TRAMP_16H(p##D) DEFINE_VM_TRAMP_16H(p##E) DEFINE_VM_TRAMP_16H(p##F)

DEFINE_VM_TRAMP_256H(0)
DEFINE_VM_TRAMP_256H(1)
DEFINE_VM_TRAMP_256H(2)
DEFINE_VM_TRAMP_256H(3)

#define REF_VM_TRAMP_1(hex) (recomp_func_t)vm_entry_tramp_##hex,
#define REF_VM_TRAMP_16H(p) \
    REF_VM_TRAMP_1(p##0) REF_VM_TRAMP_1(p##1) REF_VM_TRAMP_1(p##2) REF_VM_TRAMP_1(p##3) \
    REF_VM_TRAMP_1(p##4) REF_VM_TRAMP_1(p##5) REF_VM_TRAMP_1(p##6) REF_VM_TRAMP_1(p##7) \
    REF_VM_TRAMP_1(p##8) REF_VM_TRAMP_1(p##9) REF_VM_TRAMP_1(p##A) REF_VM_TRAMP_1(p##B) \
    REF_VM_TRAMP_1(p##C) REF_VM_TRAMP_1(p##D) REF_VM_TRAMP_1(p##E) REF_VM_TRAMP_1(p##F)
#define REF_VM_TRAMP_256H(p) \
    REF_VM_TRAMP_16H(p##0) REF_VM_TRAMP_16H(p##1) REF_VM_TRAMP_16H(p##2) REF_VM_TRAMP_16H(p##3) \
    REF_VM_TRAMP_16H(p##4) REF_VM_TRAMP_16H(p##5) REF_VM_TRAMP_16H(p##6) REF_VM_TRAMP_16H(p##7) \
    REF_VM_TRAMP_16H(p##8) REF_VM_TRAMP_16H(p##9) REF_VM_TRAMP_16H(p##A) REF_VM_TRAMP_16H(p##B) \
    REF_VM_TRAMP_16H(p##C) REF_VM_TRAMP_16H(p##D) REF_VM_TRAMP_16H(p##E) REF_VM_TRAMP_16H(p##F)

static const recomp_func_t k_vm_entry_tramps[SKYRECOM_MAX_VM_ENTRIES] = {
    REF_VM_TRAMP_256H(0)
    REF_VM_TRAMP_256H(1)
    REF_VM_TRAMP_256H(2)
    REF_VM_TRAMP_256H(3)
};

recomp_func_t skyrecom_x86_vm_resolve_va(uint32_t va) {
    if (va < SKYRECOM_MIN_VALID_VA || va == RECOMP_VM_RETADDR) return NULL;
    /* Accept VAs inside loaded PE32 DLL executable sections, OR any executable dynamic/trampoline page */
    int accept = skyrecom_pe_dll_is_exec_va(va);
    if (!accept) {
        skyrecom_fn_patched_pred_t pred = __atomic_load_n(&s_patch_pred, __ATOMIC_ACQUIRE);
        if (pred && pred(va)) accept = 1;
    }
    if (!accept && va >= 0x20000000u && va < 0xDE000000u && skyrecom_memory_is_readable(va, 1u)) {
        /* Dynamic heap trampoline (e.g. SKSE BranchTrampoline / MinHook / Detours) */
        accept = 1;
    }
    if (!accept && va >= SKYRECOM_TEXT_BASE_VA && va < SKYRECOM_TEXT_END_VA &&
        skyrecom_pe_dll_get_count() > 0u && skyrecom_memory_is_readable(va, 1u)) {
        /* Unrecompiled TESV.exe .text helper or mid-function hook return site invoked when SKSE/plugins active */
        accept = 1;
    }
    if (!accept) return NULL;

    vm_tramp_lock();
    for (uint32_t i = 0u; i < s_vm_entry_count; ++i) {
        if (s_vm_entry_vas[i] == va) {
            vm_tramp_unlock();
            return k_vm_entry_tramps[i];
        }
    }
    if (s_vm_entry_count >= SKYRECOM_MAX_VM_ENTRIES) {
        vm_tramp_unlock();
        fprintf(stderr, "[SKYRECOM:VM] WARNING: VM entry trampoline pool full (%u)\n", SKYRECOM_MAX_VM_ENTRIES);
        return NULL;
    }
    uint32_t idx = s_vm_entry_count++;
    s_vm_entry_vas[idx] = va;
    vm_tramp_unlock();
    return k_vm_entry_tramps[idx];
}

/* ============================================================================
 * Lifecycle & Stats
 * ============================================================================ */
int skyrecom_x86_vm_init(void) {
    if (s_vm_initialized) return 0;
    ZydisDecoderInit(&s_decoder, ZYDIS_MACHINE_MODE_LEGACY_32, ZYDIS_STACK_WIDTH_32);
    skyrecom_jit_init();
    skyrecom_x86_vm_invalidate_cache();
    s_vm_entry_count = 0u;
    memset(s_vm_entry_vas, 0, sizeof(s_vm_entry_vas));
    s_vm_initialized = 1;

    /* Wire VM automatically into PE32 DLL loader & AOT dispatcher */
    skyrecom_pe_dll_set_exec_callback(skyrecom_x86_vm_call_stdcall);
    skyrecom_dispatcher_set_vm_resolver(skyrecom_x86_vm_resolve_va);
    return 0;
}

void skyrecom_x86_vm_cleanup(void) {
    skyrecom_dispatcher_set_vm_resolver(NULL);
    skyrecom_pe_dll_set_exec_callback(NULL);
    skyrecom_jit_cleanup();
    skyrecom_x86_vm_invalidate_cache();
    s_vm_entry_count = 0u;
    s_patch_pred = NULL;
    s_vm_initialized = 0;
}

void skyrecom_x86_vm_invalidate_cache(void) {
    skyrecom_jit_invalidate();
    uint32_t next = __atomic_add_fetch(&s_cache_epoch, 1u, __ATOMIC_ACQ_REL);
    if (next == 0u) {
        __atomic_add_fetch(&s_cache_epoch, 1u, __ATOMIC_ACQ_REL);
    }
}

void skyrecom_x86_vm_set_patch_predicate(skyrecom_fn_patched_pred_t pred) {
    __atomic_store_n(&s_patch_pred, pred, __ATOMIC_RELEASE);
}

void skyrecom_x86_vm_get_stats(skyrecom_x86_vm_stats_t* out_stats) {
    if (!out_stats) return;
    out_stats->insns_executed      = __atomic_load_n(&s_stat_insns, __ATOMIC_RELAXED);
    out_stats->cache_hits          = __atomic_load_n(&s_stat_cache_hits, __ATOMIC_RELAXED);
    out_stats->cache_misses        = __atomic_load_n(&s_stat_cache_misses, __ATOMIC_RELAXED);
    out_stats->aot_calls           = __atomic_load_n(&s_stat_aot_calls, __ATOMIC_RELAXED);
    out_stats->bridge_calls        = __atomic_load_n(&s_stat_bridge_calls, __ATOMIC_RELAXED);
    out_stats->last_fault_eip      = s_stat_fault_eip;
    out_stats->last_fault_mnemonic = s_stat_fault_mnem;
}

void skyrecom_x86_vm_reset_stats(void) {
    __atomic_store_n(&s_stat_insns, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&s_stat_cache_hits, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&s_stat_cache_misses, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&s_stat_aot_calls, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&s_stat_bridge_calls, 0u, __ATOMIC_RELAXED);
    s_stat_fault_eip  = 0u;
    s_stat_fault_mnem = 0u;
}
