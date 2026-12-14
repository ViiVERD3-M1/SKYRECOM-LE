#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include "skyrecom/winmain_interceptor.h"
#include "skyrecom/memory.h"
#include "skyrecom/cpu_context.h"

static int s_halt_cb_called = 0;
static void test_halt_cb(const skyrecom_winmain_snapshot_t* snap) {
    s_halt_cb_called++;
    assert(snap != NULL);
    assert(snap->blocked_by_gate == 1);
    assert(snap->execution_success == 0);
}

int main(void) {
    printf("=== TEST: G06.5 CONTROLLED WINMAIN GATE CONTRACT ===\n");
    assert(skyrecom_memory_init() == 0);

    /* 1. Default gate mode MUST be LOCKED_HALT (unequivocal boundary halt) */
    assert(skyrecom_winmain_get_gate_mode() == SKYRECOM_WINMAIN_GATE_LOCKED_HALT);
    printf("1. [PASS] Default WinMain gate is SKYRECOM_WINMAIN_GATE_LOCKED_HALT.\n");

    /* 2. Prepare synthetic guest stdcall frame (WITHOUT calling sub_0069D1D0!) */
    uint32_t stack_va = skyrecom_virtual_alloc(0, 0x10000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    uint32_t cmd_va   = skyrecom_virtual_alloc(0, 0x1000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    assert(stack_va != 0 && cmd_va != 0);
    strcpy((char*)guest_to_host(cmd_va), "-guardian-gate-test");

    g_esp = stack_va + 0x8000u;
    uint32_t* sp = (uint32_t*)guest_to_host(g_esp);
    sp[0] = 0x00F56789u; /* return address */
    sp[1] = 0x00400000u; /* hInstance */
    sp[2] = 0x00000000u; /* hPrevInstance */
    sp[3] = cmd_va;      /* lpCmdLine */
    sp[4] = 10u;         /* nCmdShow */

    /* 2a. Armed LONGJMP in default LOCKED_HALT mode halts unequivocally */
    skyrecom_winmain_arm_halt_jmp(1);
    int jumped = 0;
    if (setjmp(g_winmain_halt_jmp) == 0) {
        (void)skyrecom_winmain_gate_entry();
        assert(0 && "Should have halted via longjmp");
    } else {
        jumped = 1;
    }
    assert(jumped == 1);
    assert(g_winmain_reached == 1);
    assert(g_winmain_snapshot.body_allowed == 0);
    assert(g_winmain_snapshot.blocked_by_gate == 1);
    assert(g_winmain_snapshot.execution_success == 0); /* NEVER claims success when blocked! */
    assert(g_winmain_snapshot.h_instance == 0x00400000u);
    assert(g_winmain_snapshot.n_cmd_show == 10u);
    assert(strcmp(g_winmain_snapshot.cmd_line_str, "-guardian-gate-test") == 0);
    printf("2. [PASS] Default LOCKED_HALT halted unequivocally (blocked=1, execution_success=0).\n");

    /* 2b. Halt callback path in default LOCKED_HALT mode */
    skyrecom_winmain_set_halt_callback(test_halt_cb);
    int allow = skyrecom_winmain_gate_entry();
    assert(allow == 0 && s_halt_cb_called == 1);
    skyrecom_winmain_set_halt_callback(NULL);
    printf("3. [PASS] Halt callback invoked cleanly when armed.\n");

    /* 3. Controlled LOCKED_RETURN mode marks blocked_by_gate=1, execution_success=0 */
    skyrecom_winmain_set_gate_mode(SKYRECOM_WINMAIN_GATE_LOCKED_RETURN);
    allow = skyrecom_winmain_gate_entry();
    assert(allow == 0);
    assert(g_winmain_snapshot.blocked_by_gate == 1);
    assert(g_winmain_snapshot.execution_success == 0);
    printf("4. [PASS] Controlled LOCKED_RETURN returns 0 (stdcall cleanup esp+=20, eax=0) with execution_success=0.\n");

    /* 4. Explicit ALLOW_EXEC predicate test ONLY (NEVER calls sub_0069D1D0!) */
    skyrecom_winmain_set_gate_mode(SKYRECOM_WINMAIN_GATE_ALLOW_EXEC);
    allow = skyrecom_winmain_gate_entry();
    assert(allow == 1 && g_winmain_snapshot.body_allowed == 1 && g_winmain_snapshot.blocked_by_gate == 0);
    skyrecom_winmain_set_gate_mode(SKYRECOM_WINMAIN_GATE_LOCKED_HALT);
    printf("5. [PASS] Explicit ALLOW_EXEC predicate verified; restored LOCKED_HALT default.\n");

    skyrecom_memory_cleanup();
    printf("=== G06.5 WINMAIN GATE CONTRACT TEST PASSED! ===\n");
    return 0;
}
