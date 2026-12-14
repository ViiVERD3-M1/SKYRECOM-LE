#include "skyrecom/dispatcher.h"
#include "skyrecom/are.h"
#include "skyrecom/memory.h"
#include "skyrecom/tls.h"

/* Include our local override header BEFORE upstream recomp32 via -I order */
#define RECOMP_GENERATED_CODE
#include "recomp_types.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

static int s_fatal_hits = 0;
static uint32_t s_fatal_target = 0;
static uint32_t s_fatal_caller = 0;
static int s_fatal_kind = 0;
static int s_valid_called = 0;

static void fatal_recorder(uint32_t target_va, uint32_t caller_va, int call_kind, const char* reason) {
    (void)reason;
    s_fatal_hits++;
    s_fatal_target = target_va;
    s_fatal_caller = caller_va;
    s_fatal_kind   = call_kind;
}

static void valid_callee(void) {
    RECOMP_REGS_LOCALS
    s_valid_called++;
    eax = 0xCAFEBABEu;
    esp += 4u; /* pop dummy RECOMP_RETADDR */
    RECOMP_REGS_OUT();
}

static void test_itail_retaddr_sentinel(void) {
    int _fpu_cmp = 0; (void)_fpu_cmp;
    uint32_t _cf = 1;
    int _df = 1; (void)_df;
    uint32_t _flag_k = FK_CMP;
    uint32_t _flag_a = 10, _flag_b = 10;
    RECOMP_REGS_LOCALS
    RECOMP_ENTER(0x00401000u);
    /* Must NOT trigger lookup or fail-fast on RECOMP_RETADDR! */
    RECOMP_ITAIL(RECOMP_RETADDR);
}

static void test_icall_unresolved_failfast(void) {
    int _fpu_cmp = 0; (void)_fpu_cmp;
    uint32_t _cf = 0;
    int _df = 1; (void)_df;
    uint32_t _flag_k = FK_TEST;
    uint32_t _flag_a = 0x1234, _flag_b = 0x1234;
    RECOMP_REGS_LOCALS
    RECOMP_ENTER(0x00402000u);
    eax = 0x11223344u;
    RECOMP_ICALL(0x00555555u);
    RECOMP_REGS_OUT();
}

static void test_itail_unresolved_failfast(void) {
    int _fpu_cmp = 0; (void)_fpu_cmp;
    uint32_t _cf = 0;
    int _df = 1; (void)_df;
    uint32_t _flag_k = FK_NONE;
    uint32_t _flag_a = 0, _flag_b = 0;
    RECOMP_REGS_LOCALS
    RECOMP_ENTER(0x00403000u);
    RECOMP_ITAIL(0x00666666u);
}

static void test_icall_valid_target(void) {
    int _fpu_cmp = 0; (void)_fpu_cmp;
    uint32_t _cf = 0;
    int _df = 1; (void)_df;
    uint32_t _flag_k = FK_NONE;
    uint32_t _flag_a = 0, _flag_b = 0;
    RECOMP_REGS_LOCALS
    RECOMP_ENTER(0x00404000u);
    RECOMP_ICALL(0x00409000u);
    RECOMP_REGS_OUT();
}

int main(void) {
    printf("=== TEST: M05-C04 / G05 FAIL-FAST & CONTROL-FLOW INTEGRITY ===\n");
    assert(skyrecom_memory_init() == 0);
    assert(skyrecom_tls_system_init() == 0);
    assert(skyrecom_dispatcher_init() == 0);

    recomp_eh_jump_hook = NULL;
    skyrecom_set_fatal_handler(fatal_recorder);

    uint32_t stack_va = skyrecom_virtual_alloc(0, 0x10000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    assert(stack_va != 0);
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    ctx->r_esp = stack_va + 0x8000;

    /* 1. RECOMP_ITAIL(RECOMP_RETADDR) must succeed with ZERO fatal triggers and ZERO lookup misses */
    skyrecom_dispatcher_stats_t st0, st1;
    skyrecom_dispatcher_get_stats(&st0);
    test_itail_retaddr_sentinel();
    skyrecom_dispatcher_get_stats(&st1);
    assert(s_fatal_hits == 0);
    assert(st1.misses == st0.misses);
    printf("1. [PASS] RECOMP_ITAIL(RECOMP_RETADDR) handled BEFORE resolution (0 misses, 0 fatals).\n");

    /* 2. RECOMP_ICALL to unresolved VA must trigger fail-fast and NEVER zero EAX */
    test_icall_unresolved_failfast();
    assert(s_fatal_hits == 1);
    assert(s_fatal_target == 0x00555555u);
    assert(s_fatal_caller == 0x00402000u);
    assert(s_fatal_kind == SKYRECOM_CALL_ICALL);
    assert(ctx->r_eax == 0x11223344u);
    printf("2. [PASS] RECOMP_ICALL unresolved target triggered fail-fast without zeroing EAX.\n");

    /* 3. RECOMP_ITAIL to unresolved VA must trigger fail-fast */
    test_itail_unresolved_failfast();
    assert(s_fatal_hits == 2);
    assert(s_fatal_target == 0x00666666u);
    assert(s_fatal_caller == 0x00403000u);
    assert(s_fatal_kind == SKYRECOM_CALL_ITAIL);
    printf("3. [PASS] RECOMP_ITAIL unresolved target triggered fail-fast.\n");

    /* 4. Valid RECOMP_ICALL must resolve, push RECOMP_RETADDR, execute, and restore caller VA */
    assert(skyrecom_dispatcher_register_function(0x00409000u, valid_callee) == 0);
    uint32_t esp_before = ctx->r_esp;
    test_icall_valid_target();
    assert(s_valid_called == 1);
    assert(ctx->r_eax == 0xCAFEBABEu);
    assert(ctx->r_esp == esp_before);
    assert(ctx->cur_func == 0x00404000u);
    printf("4. [PASS] Valid RECOMP_ICALL resolved, returned 0xCAFEBABE, restored ESP and cur_func.\n");

    skyrecom_dispatcher_cleanup();
    skyrecom_tls_system_cleanup();
    skyrecom_memory_cleanup();
    printf("=== M05-C04 / G05 FAIL-FAST TEST PASSED! ===\n");
    return 0;
}
