#ifndef SKYRECOM_X86_VM_H
#define SKYRECOM_X86_VM_H

/*
 * SKYRECOM LE — SKYRECOM-PE32-VM (Embedded x86-32 Execution Engine)
 *
 * Executes arbitrary 32-bit Windows x86 machine code (official skse_1_9_32.dll,
 * Data/SKSE/Plugins/ DLLs, heap trampolines, and patched TESV.exe functions)
 * directly on SKYRECOM_CPU_CONTEXT and g_mem_base (4 GiB flat guest RAM):
 *   - Powered by Zydis v4.1.0 (MIT) decoder + lock-free pre-decoded instruction cache
 *   - Full x86-32 GPR, EFLAGS, REP strings, LOCK atomics (SEQ_CST), x87 FPU, MMX, SSE/SSE2/SSE3/SSSE3/SSE4.1
 *   - Seamless bidirectional AOT <-> VM interop (zero memory copy, zero global CPU lock)
 *   - Guest FS:[0] SEH / _CxxThrowException unwinding
 */

#include "skyrecom/types.h"
#include "skyrecom/dispatcher.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Optional predicate provided by Phase 3 .text patch tracker: returns 1 if TESV.exe VA is patched */
typedef int (*skyrecom_fn_patched_pred_t)(uint32_t va);

/* Initialize / shutdown VM and wire into pe_dll_loader + dispatcher */
int  skyrecom_x86_vm_init(void);
void skyrecom_x86_vm_cleanup(void);

/* Invalidate pre-decoded instruction cache (called after VirtualProtect/code writes) */
void skyrecom_x86_vm_invalidate_cache(void);

/* Attach optional .text patch predicate so VM knows which TESV.exe VAs stay in VM vs jump to AOT */
void skyrecom_x86_vm_set_patch_predicate(skyrecom_fn_patched_pred_t pred);

/* Core execution loop: runs x86-32 code starting at entry_eip on current thread's SKYRECOM_CPU_CONTEXT
 * until RET pops RECOMP_RETADDR (0xDEAD0000) or an error occurs.
 * Returns 0 on normal return, non-zero on fault/unsupported instruction. */
int  skyrecom_x86_vm_run(uint32_t entry_eip);

/* Clean re-entrant __stdcall invocation into x86-32 guest code (matches skyrecom_pe_exec_stdcall_t).
 * Saves/restores caller GPRs, lazy flags, FPU/XMM, pushes args + RECOMP_RETADDR, runs VM, returns EAX. */
int  skyrecom_x86_vm_call_stdcall(uint32_t fn_va, uint32_t argc,
                                  const uint32_t* args, uint32_t* out_eax);

/* Clean re-entrant __cdecl invocation into x86-32 guest code */
int  skyrecom_x86_vm_call_cdecl(uint32_t fn_va, uint32_t argc,
                                const uint32_t* args, uint32_t* out_eax);

/* Clean re-entrant __thiscall invocation into x86-32 guest code (sets ECX = this_va) */
int  skyrecom_x86_vm_call_thiscall(uint32_t fn_va, uint32_t this_va, uint32_t argc,
                                   const uint32_t* args, uint32_t* out_eax);

/* Win32 x86-32 SEH dispatch & unwinding (FS:[0] chain -> MSVC __CxxFrameHandler3 / __except).
 * skyrecom_x86_vm_seh_raise returns:
 *   0 = unhandled (no SEH handler caught it; caller should fall through to fatal exit)
 *   1 = caught & unwound to outer RECOMP_VM_RETADDR (do NOT overwrite live regs / stdcall_return)
 *   2 = ExceptionContinueExecution (CONTEXT restored; caller should return without stdcall_return) */
int  skyrecom_x86_vm_seh_raise(uint32_t code, uint32_t flags, uint32_t argc, uint32_t argv_va);
void skyrecom_x86_vm_seh_unwind(uint32_t target_frame, uint32_t target_ip,
                                uint32_t exrec_va, uint32_t ret_val, uint32_t caller_ret);
void skyrecom_vm_redirect_eip(uint32_t target_ip);

/* Dispatcher fallback resolver (registered with skyrecom_dispatcher_set_vm_resolver) */
recomp_func_t skyrecom_x86_vm_resolve_va(uint32_t va);

/* Direct swiftcall tail-entry for patched AOT functions (reads target VA from _cpu->vm_target_va -> zero x20 clobber!) */
#if defined(SKYRECOM_SWIFTCALL_ABI)
__attribute__((swiftcall)) skyrecom_gpr8_t skyrecom_x86_vm_enter_from_aot(
    uint32_t l_eax, uint32_t l_ecx, uint32_t l_edx, uint32_t l_ebx,
    uint32_t l_esp, uint32_t l_ebp, uint32_t l_esi, uint32_t l_edi,
    __attribute__((swift_context)) void* target_va_as_ptr);
__attribute__((swiftcall, cold, noinline, visibility("hidden"))) skyrecom_gpr8_t skyrecom_x86_vm_tail_from_aot(
    uint32_t l_eax, uint32_t l_ecx, uint32_t l_edx, uint32_t l_ebx,
    uint32_t l_esp, uint32_t l_ebp, uint32_t l_esi, uint32_t l_edi);
#endif

/* Telemetry counters */
typedef struct {
    uint64_t insns_executed;
    uint64_t cache_hits;
    uint64_t cache_misses;
    uint64_t aot_calls;
    uint64_t bridge_calls;
    uint32_t last_fault_eip;
    uint32_t last_fault_mnemonic;
} skyrecom_x86_vm_stats_t;

void skyrecom_x86_vm_get_stats(skyrecom_x86_vm_stats_t* out_stats);
void skyrecom_x86_vm_reset_stats(void);

#ifdef __cplusplus
}
#endif

#endif /* SKYRECOM_X86_VM_H */
