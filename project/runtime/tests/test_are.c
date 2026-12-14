#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include "skyrecom/are.h"
#include "skyrecom/dispatcher.h"
#include "skyrecom/memory.h"
#include "skyrecom/cpu_context.h"

static int s_fatal_seen = 0;
static uint32_t s_fatal_target = 0;

static void test_fatal_cb(uint32_t target_va, uint32_t caller_va, int call_kind, const char* reason) {
    (void)caller_va; (void)call_kind; (void)reason;
    s_fatal_seen++;
    s_fatal_target = target_va;
}

int main(void) {
    printf("=== TEST: SKYRECOM M05-C09 ARE (RUNTIME CAPTURE + CLASSIFICATION) ===\n");

    const char* trap_log = getenv("SKYRECOM_ARE_TRAP_LOG");
    if (!trap_log || !*trap_log) {
        trap_log = "project/audit/are/test_runtime_traps.jsonl";
    }
    remove(trap_log);
    assert(skyrecom_are_init(trap_log) == 0);
    skyrecom_dispatcher_init();
    skyrecom_set_fatal_handler(test_fatal_cb);

    /* 1. Corrupt pointers */
    uint8_t pad_bytes[32] = {0xCC, 0xCC, 0xCC, 0xCC};
    assert(skyrecom_are_classify(0xCCCCCCCCu, pad_bytes, 32) == ARE_CLASS_CORRUPT_POINTER);
    assert(skyrecom_are_classify(0x00000000u, pad_bytes, 32) == ARE_CLASS_CORRUPT_POINTER);
    assert(skyrecom_are_classify(0x00501000u, pad_bytes, 32) == ARE_CLASS_CORRUPT_POINTER);
    printf("1. [PASS] Corrupt pointers and INT3 padding classified as CORRUPT_POINTER.\n");

    /* 2. Win32 Import & Data Reference */
    assert(skyrecom_are_classify(0x0106B134u, pad_bytes, 32) == ARE_CLASS_WIN32_IMPORT);
    assert(skyrecom_are_classify(0x01100000u, pad_bytes, 32) == ARE_CLASS_DATA_REFERENCE);
    printf("2. [PASS] IAT (0x0106B134) -> WIN32_IMPORT; .rdata (0x01100000) -> DATA_REFERENCE.\n");

    /* 3. Missing Function prologues */
    uint8_t func_prologue[32] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x20};
    uint8_t hotpatch_prologue[32] = {0x8B, 0xFF, 0x55, 0x8B, 0xEC};
    assert(skyrecom_are_classify(0x00501000u, func_prologue, 32) == ARE_CLASS_MISSING_FUNCTION);
    assert(skyrecom_are_classify(0x00502000u, hotpatch_prologue, 32) == ARE_CLASS_MISSING_FUNCTION);
    printf("3. [PASS] Standard MSVC prologues classified as MISSING_FUNCTION.\n");

    /* 4. Thunk & Jump Table & Internal Block */
    uint8_t thunk_bytes[32] = {0xFF, 0x15, 0x34, 0xB1, 0x06, 0x01, 0xC2, 0x04, 0x00};
    uint8_t jmptbl_bytes[32] = {0xFF, 0x24, 0x85, 0x00, 0x10, 0x50, 0x00};
    uint8_t mid_block_bytes[32] = {0x8B, 0x45, 0x08, 0x85, 0xC0, 0x74, 0x10};
    assert(skyrecom_are_classify(0x00F5D63Eu, thunk_bytes, 32) == ARE_CLASS_THUNK);
    assert(skyrecom_are_classify(0x00503000u, jmptbl_bytes, 32) == ARE_CLASS_JUMP_TABLE);
    assert(skyrecom_are_classify(0x00504017u, mid_block_bytes, 32) == ARE_CLASS_INTERNAL_BLOCK);
    printf("4. [PASS] THUNK, JUMP_TABLE, and arbitrary INTERNAL_BLOCK distinguished cleanly.\n");

    /* 5. End-to-end Dispatcher -> Fail-Fast -> ARE Capture -> JSONL Trap Log */
    g_eax = 0x11112222u;
    g_ebx = 0x33334444u;
    g_esp = 0x001FF000u;

    /* Emit diverse realistic traps through dispatcher fail-fast */
    skyrecom_fatal_unresolved_target(0x00F5D63Eu, 0x00F5D9B9u, SKYRECOM_CALL_ICALL, "test_present");
    skyrecom_fatal_unresolved_target(0xCCCCCCCCu, 0x00F5D9B9u, SKYRECOM_CALL_ICALL, "test_corrupt");
    skyrecom_fatal_unresolved_target(0x0106B134u, 0x00F5D9B9u, SKYRECOM_CALL_IMPORT, "test_import");
    skyrecom_fatal_unresolved_target(0x01100000u, 0x00F5D9B9u, SKYRECOM_CALL_ICALL, "test_data");
    skyrecom_fatal_unresolved_target(0x00F568A6u, 0x00F568A1u, SKYRECOM_CALL_ITAIL, "test_internal");
    assert(s_fatal_seen == 5);
    assert(s_fatal_target == 0x00F568A6u);

    ARE_CAPTURED_STATE last;
    assert(skyrecom_are_get_last_capture(&last) == 0);
    assert(last.target_va == 0x00F568A6u);
    assert(last.eax == 0x11112222u);
    assert(last.ebx == 0x33334444u);

    skyrecom_set_fatal_handler(NULL);
    skyrecom_are_cleanup();

    /* Verify JSONL trap log was written with 5 lines */
    FILE* fp = fopen(trap_log, "r");
    assert(fp != NULL);
    int lines = 0;
    char buf[1024];
    while (fgets(buf, sizeof(buf), fp)) {
        if (strstr(buf, "\"event\":\"ARE_TRAP\"")) lines++;
    }
    fclose(fp);
    assert(lines == 5);
    printf("5. [PASS] Runtime dispatcher -> ARE capture emitted %d JSONL trap records to %s.\n",
           lines, trap_log);

    printf("=== M05-C09 ARE ALL TESTS PASSED! ===\n");
    return 0;
}
