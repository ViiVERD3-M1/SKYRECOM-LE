#include "skyrecom/text_patch_tracker.h"
#include "skyrecom/x86_vm.h"
#include "skyrecom/pe_dll_loader.h"
#include "skyrecom/win32_pe_bridges.h"
#include "skyrecom/win32_imports.h"
#include "skyrecom/memory.h"
#include "skyrecom/tls.h"
#include "skyrecom/dispatcher.h"
#include "skyrecom/cpu_context.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static inline void w32(uint8_t* p, uint32_t v) { memcpy(p, &v, 4); }

static uint32_t g_helper_aot_calls = 0u;
/* Unpatched AOT helper at 0x00405000: __cdecl uint32_t helper(x) -> x + 100 */
static void aot_helper_00405000(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uint32_t esp = SKYRECOM_REG_ESP(ctx);
    const uint32_t* sp = (const uint32_t*)guest_to_host_checked(esp, 8u, 0);
    assert(sp != NULL && sp[0] == 0xDEAD0000u);
    g_helper_aot_calls++;
    SKYRECOM_REG_EAX(ctx) = sp[1] + 100u;
    SKYRECOM_REG_ESP(ctx) = esp + 4u;
}

int main(void) {
    assert(skyrecom_memory_init() == 0);
    assert(skyrecom_tls_system_init() == 0);
    assert(skyrecom_dispatcher_init() == 0);
    assert(skyrecom_win32_imports_init() == 0);
    assert(skyrecom_win32_pe_bridges_init() == 0);
    assert(skyrecom_pe_dll_system_init() == 0);
    assert(skyrecom_x86_vm_init() == 0);
    assert(skyrecom_text_patch_init() == 0);

    uint32_t stack_va = skyrecom_virtual_alloc(0u, 0x20000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    WIN32_TEB32* teb = skyrecom_create_thread_teb(1u, stack_va + 0x20000u, stack_va);
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    SKYRECOM_REG_ESP(ctx) = stack_va + 0x1F000u;

    /* Simulate TESV.exe .text pages at 0x00401000..0x00406000 (initially PAGE_EXECUTE_READ!) */
    uint32_t text_va = skyrecom_virtual_alloc(0x00401000u, 0x5000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    assert(text_va == 0x00401000u);
    uint8_t* text = (uint8_t*)guest_to_host(text_va);
    memset(text, 0x90, 0x5000u); /* NOP fill */

    /* Register 4 mock TESV.exe functions in sorted order:
     *   0x00401000: FnA (prologue will be Detours/WriteRelJump-hooked)
     *   0x00401200: FnB (unpatched sibling on SAME 4 KiB page as FnA!)
     *   0x00402F00: FnC (spans page 0x00402000 -> 0x00403000; mid-function CALL patched on page 0x00403000!)
     *   0x00405000: Helper (unpatched AOT function on untouched page) */
    static const uint32_t k_fns[4] = { 0x00401000u, 0x00401200u, 0x00402F00u, 0x00405000u };
    skyrecom_text_patch_set_test_functions(k_fns, 4u);
    assert(skyrecom_dispatcher_register_function(0x00405000u, aot_helper_00405000) == 0);

    /* Original FnA @ 0x00401000: mov eax, 10 (5 bytes); add eax, 5 (3 bytes); ret -> returns 15 */
    uint8_t* fnA = text + 0x0000u;
    fnA[0] = 0xB8; w32(fnA + 1, 10u);
    fnA[5] = 0x83; fnA[6] = 0xC0; fnA[7] = 5u;
    fnA[8] = 0xC3;

    /* Original FnC @ 0x00402F00 (spills across 0x00403000!):
     *   0x00402F00..0x0040300F: NOP sled across page boundary
     *   0x00403010: push 7 (2B); call 0x00405000 (5B); add esp, 4 (3B); ret (1B) -> returns 107 */
    uint8_t* fnC_mid = text + 0x2010u; /* VA = 0x00403010 */
    fnC_mid[0] = 0x6A; fnC_mid[1] = 7u;
    fnC_mid[2] = 0xE8; w32(fnC_mid + 3, 0x00405000u - (0x00403012u + 5u));
    fnC_mid[7] = 0x83; fnC_mid[8] = 0xC4; fnC_mid[9] = 4u;
    fnC_mid[10] = 0xC3;

    /* Lock .text to PAGE_EXECUTE_READ just like real TESV.exe */
    DWORD oldp = 0u;
    assert(skyrecom_virtual_protect(0x00401000u, 0x5000u, PAGE_EXECUTE_READ, &oldp));
    assert(skyrecom_text_patch_get_patched_fn_count() == 0u);
    assert(g_skyrecom_text_page_bm[0] == 0u);

    /* Allocate plugin DLL hook code + Detours trampoline at dynamic VA */
    uint32_t dll_va = skyrecom_virtual_alloc(0u, 0x2000u, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    uint8_t* dll = (uint8_t*)guest_to_host(dll_va);

    /* ------------------------------------------------------------------------
     * TEST 1: Detours / WriteRelJump Prologue Hook on FnA (0x00401000)
     *   Trampoline @ dll_va+0x000: [orig 5 bytes: mov eax, 10] + jmp 0x00401005
     *   Hook @ dll_va+0x100:       call trampoline (=15); add eax, 1000 (=1015); ret
     * ------------------------------------------------------------------------ */
    memcpy(dll + 0x000, fnA, 5u);
    dll[5] = 0xE9; w32(dll + 6, 0x00401005u - (dll_va + 5u + 5u));

    uint32_t hookA_va = dll_va + 0x100u;
    uint8_t* hA = dll + 0x100u;
    hA[0] = 0xE8; w32(hA + 1, dll_va - (hookA_va + 5u)); /* call trampoline */
    hA[5] = 0x05; w32(hA + 6, 1000u);                    /* add eax, 1000 */
    hA[10] = 0xC3;                                       /* ret */

    /* Apply WriteRelJump(0x00401000, hookA_va) via VirtualProtect RWX -> write -> RX */
    assert(skyrecom_virtual_protect(0x00401000u, 5u, PAGE_EXECUTE_READWRITE, &oldp));
    fnA[0] = 0xE9; w32(fnA + 1, hookA_va - (0x00401000u + 5u));
    assert(skyrecom_virtual_protect(0x00401000u, 5u, oldp, &oldp));

    /* Verify L1D page bitmap, exact 16-byte entry bitmap, & exact per-function detection */
    assert((g_skyrecom_text_page_bm[0] & 1u) != 0u);
    assert((g_skyrecom_text_entry_bm[0] & 1u) != 0u); /* FnA (0x00401000) bit == 1 */
    assert((g_skyrecom_text_entry_bm[(0x200u >> 4) >> 3] & (1u << ((0x200u >> 4) & 7u))) == 0u); /* FnB (0x00401200) SAME page bit == 0! */
    assert(skyrecom_text_patch_is_fn_patched(0x00401000u) == 1);
    assert(skyrecom_text_patch_is_fn_patched(0x00401200u) == 0); /* Unpatched sibling on SAME page! */
    assert(skyrecom_text_patch_is_fn_patched(0x00405000u) == 0); /* Untouched page! */

    uint32_t retA = 0u;
    assert(skyrecom_x86_vm_call_cdecl(0x00401000u, 0u, NULL, &retA) == 0);
    assert(retA == 1015u);
    printf("1. [PASS] Detours/WriteRelJump prologue hook + trampoline back to func+5 exact (ret=%u)!\n", retA);

    /* ------------------------------------------------------------------------
     * TEST 2: Cross-Page Mid-Function WriteRelCall on FnC (entry 0x00402F00, patch at 0x00403012!)
     *   AND plugin FORGETS to restore VirtualProtect RX (sloppy plugin test)!
     *   HookC @ dll_va+0x200: calls unpatched AOT helper 0x00405000([esp+4]) -> adds 500 -> ret
     * ------------------------------------------------------------------------ */
    uint32_t hookC_va = dll_va + 0x200u;
    uint8_t* hC = dll + 0x200u;
    /* push dword [esp+4]; call 0x00405000; add esp, 4; add eax, 500; ret */
    hC[0] = 0xFF; hC[1] = 0x74; hC[2] = 0x24; hC[3] = 0x04;
    hC[4] = 0xE8; w32(hC + 5, 0x00405000u - (hookC_va + 4u + 5u));
    hC[9] = 0x83; hC[10] = 0xC4; hC[11] = 4u;
    hC[12] = 0x05; w32(hC + 13, 500u);
    hC[17] = 0xC3;

    /* Make page 0x00403000 writable, write WriteRelCall at 0x00403012, do NOT restore RX! */
    assert(skyrecom_virtual_protect(0x00403012u, 5u, PAGE_EXECUTE_READWRITE, &oldp));
    fnC_mid[2] = 0xE8; w32(fnC_mid + 3, hookC_va - (0x00403012u + 5u));
    /* FlushInstructionCache triggers rescan (also tested lazily on entry!) */
    skyrecom_text_patch_rescan_all_dirty();

    /* Verify page of FnC's ENTRY (page 1 = 0x00402000) got marked even though patch was on page 2 (0x00403000)! */
    assert((g_skyrecom_text_page_bm[0] & (1u << 1)) != 0u);
    assert((g_skyrecom_text_writable_bm[0] & (1u << 2)) != 0u); /* Page 2 still writable (sloppy RWX) */
    assert((g_skyrecom_text_writable_bm[0] & (1u << 0)) == 0u); /* Page 0 restored to RX -> writable bit 0! */
    assert(skyrecom_text_patch_is_fn_patched(0x00402F00u) == 1);

    /* TEST 3: Repeated queries & rescans on sloppy-RWX page MUST NOT re-invalidate VM/JIT cache! */
    uint32_t inv_before = skyrecom_text_patch_get_invalidation_count();
    for (int i = 0; i < 100; ++i) {
        skyrecom_text_patch_ensure_fresh(0x00403012u);
        assert(skyrecom_text_patch_is_fn_patched(0x00403012u) == 1);
    }
    assert(skyrecom_text_patch_get_invalidation_count() == inv_before);
    printf("3. [PASS] 100x sloppy-RWX checks caused 0 redundant VM/JIT cache invalidations (inv=%u)!\n", inv_before);

    uint32_t retC = 0u;
    assert(skyrecom_x86_vm_call_cdecl(0x00402F00u, 0u, NULL, &retC) == 0);
    /* helper(7) = 107; hookC adds 500 = 607! */
    assert(retC == 607u && g_helper_aot_calls == 1u);
    printf("2. [PASS] Cross-page mid-function WriteRelCall + sloppy RWX + bounce back to unpatched AOT exact (ret=%u)!\n", retC);

    printf("Stats: patched_fns=%u snapshotted_pages=%u\n",
           skyrecom_text_patch_get_patched_fn_count(),
           skyrecom_text_patch_get_snapshotted_page_count());
    assert(skyrecom_text_patch_get_patched_fn_count() == 2u);
    assert(skyrecom_text_patch_get_snapshotted_page_count() == 2u);

    skyrecom_text_patch_cleanup();
    skyrecom_x86_vm_cleanup();
    skyrecom_pe_dll_system_cleanup();
    skyrecom_win32_pe_bridges_cleanup();
    skyrecom_destroy_thread_teb(teb);
    skyrecom_dispatcher_cleanup();
    skyrecom_tls_system_cleanup();
    skyrecom_memory_cleanup();
    printf("=== ALL .TEXT PATCH TRACKER & HOOK INTERCEPTION TESTS PASSED! ===\n");
    return 0;
}
