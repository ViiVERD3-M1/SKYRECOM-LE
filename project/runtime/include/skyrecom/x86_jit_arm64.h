#ifndef SKYRECOM_X86_JIT_ARM64_H
#define SKYRECOM_X86_JIT_ARM64_H

#include <stdint.h>
#include "skyrecom/cpu_context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Sentinel returned when a guest EIP starts with an interpreter-only instruction
 * so the interpreter skips redundant JIT compile attempts for that EIP. */
#define SKYRECOM_JIT_INTERP_ONLY ((void*)(uintptr_t)1u)

/* Sentinel returned in w0 by s_exit_stub_w when a guest Access Violation (SIGSEGV)
 * inside JIT code is redirected cleanly back to vm_run_core for Win32 SEH dispatch. */
#define SKYRECOM_JIT_FAULT_SENTINEL 0xFA17C0DEu

typedef struct {
    int      available;       /* 1 if executable JIT arena is active, 0 if interpreter-only */
    int      alloc_mode;      /* 1=memfd-dual-WX, 2=anon-rwx, 3=sealed-wx-slabs, 0=none */
    uint64_t blocks_compiled;
    uint64_t insns_compiled;
    uint64_t jit_entries;
    uint64_t direct_chains;
    uint64_t bytes_used;
    uint64_t bytes_capacity;
} skyrecom_jit_stats_t;

/* Initialize executable ARM64 JIT arena and shared enter/exit/dispatch stubs.
 * Safe to call multiple times; returns 0 even if JIT falls back to interpreter. */
int  skyrecom_jit_init(void);
void skyrecom_jit_cleanup(void);

/* Epoch-based lock-free invalidation (called from skyrecom_x86_vm_invalidate_cache). */
void skyrecom_jit_invalidate(void);

/* Look up or compile an ARM64 native basic block starting at guest `eip`.
 * Returns:
 *   - non-NULL executable block pointer (and != SKYRECOM_JIT_INTERP_ONLY) on success
 *   - SKYRECOM_JIT_INTERP_ONLY if `eip` starts with an interpreter-only opcode
 *   - NULL if JIT is unavailable or arena is full (caller falls back to interpreter) */
void* skyrecom_jit_get_or_compile(uint32_t eip, uintptr_t mem_base);

/* Fast lock-free lookup without compiling (returns NULL if not compiled yet). */
void* skyrecom_jit_lookup_fast(uint32_t eip);

/* Execute compiled ARM64 basic block (and any directly chained / LUT-chained blocks)
 * until exit to an uncompiled EIP, RECOMP_VM_RETADDR, AOT/bridge call, or bailout.
 * Updates ctx GPRs, ctx XMM0..7, and *io_eflags. Returns next guest EIP. */
uint32_t skyrecom_jit_run_block(void* block_code,
                                SKYRECOM_CPU_CONTEXT* ctx,
                                uintptr_t mem_base,
                                uint32_t* io_eflags);

void skyrecom_jit_get_stats(skyrecom_jit_stats_t* out_stats);

/* Lock-free crash-handler helper: resolve an ARM64 PC inside the JIT arena to its guest block EIP.
 * Returns 1 if `pc` lies within the active JIT RX arena, 0 otherwise. */
int  skyrecom_jit_find_eip_for_pc(uintptr_t pc, uint32_t* out_block_eip, uint32_t* out_block_off_bytes);

/* Async-signal-safe JIT hardware SEH recovery helpers (Win32 __try/__except Access Violation):
 *   - skyrecom_jit_get_fault_exit_pc(pc): if `pc` is inside compiled JIT block code (>= rx_base+256),
 *     returns executable address of s_exit_stub_w; otherwise 0.
 *   - skyrecom_jit_record_fault / consume_fault: lock-free per-ctx fault EIP + guest VA handoff. */
uintptr_t skyrecom_jit_get_fault_exit_pc(uintptr_t pc);
void      skyrecom_jit_record_fault(const SKYRECOM_CPU_CONTEXT* ctx, uint32_t fault_eip, uint32_t fault_va);
int       skyrecom_jit_consume_fault(const SKYRECOM_CPU_CONTEXT* ctx, uint32_t* out_eip, uint32_t* out_va);

#ifdef __cplusplus
}
#endif

#endif /* SKYRECOM_X86_JIT_ARM64_H */
