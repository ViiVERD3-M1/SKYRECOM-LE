#include "skyrecom/tls.h"
#include "skyrecom/memory.h"
#include <stdio.h>
#include <assert.h>

int main(void) {
    printf("=== TEST: SKYRECOM TLS & TEB SUBSYSTEM ===\n");
    skyrecom_memory_init();
    skyrecom_tls_system_init();

    /* Create Thread TEB */
    WIN32_TEB32* teb = skyrecom_create_thread_teb(1001, 0x00190000, 0x00180000);
    assert(teb != NULL);
    assert(teb->ThreadId == 1001);
    assert(teb->Self != 0);
    assert(skyrecom_get_current_teb() == teb);
    printf("1. TEB Created in Guest Memory: va=0x%08X (Self=0x%08X, Tid=%u)\n", teb->Self, teb->Self, teb->ThreadId);

    /* Test LastError */
    skyrecom_set_last_error(1234);
    assert(skyrecom_get_last_error() == 1234);
    assert(teb->LastErrorValue == 1234);
    printf("2. LastError Contract Verified: %u\n", skyrecom_get_last_error());

    /* Test Dynamic TlsAlloc */
    DWORD idx0 = skyrecom_tls_alloc();
    DWORD idx1 = skyrecom_tls_alloc();
    assert(idx0 != TLS_OUT_OF_INDEXES);
    assert(idx1 != TLS_OUT_OF_INDEXES);
    assert(idx0 != idx1);
    printf("3. Allocated TLS Slots: idx0=%u, idx1=%u\n", idx0, idx1);

    /* Test TlsSetValue / TlsGetValue */
    BOOL set_res = skyrecom_tls_set_value(idx0, (LPVOID)0xDEADBEEF);
    assert(set_res == TRUE);
    LPVOID val0 = skyrecom_tls_get_value(idx0);
    assert((uintptr_t)val0 == 0xDEADBEEF);
    printf("4. Verified TLS Value Storage: slot %u = 0x%08X\n", idx0, (unsigned int)(uintptr_t)val0);

    /* Test TlsFree */
    BOOL free_res = skyrecom_tls_free(idx0);
    assert(free_res == TRUE);
    LPVOID val_freed = skyrecom_tls_get_value(idx0);
    assert(val_freed == NULL);
    printf("5. Verified TlsFree and Slot Clearing\n");

    /* Test Reallocation of freed slot */
    DWORD idx_realloc = skyrecom_tls_alloc();
    assert(idx_realloc == idx0);
    printf("6. Verified Slot Recycling without ABA leak: reallocated slot %u\n", idx_realloc);

    /* 7. Regression: TlsFree/TlsAlloc on Thread A MUST zero the slot in Thread B's TEB! */
    WIN32_TEB32* teb2 = skyrecom_create_thread_teb(1002, 0x00290000, 0x00280000);
    assert(teb2 != NULL);
    skyrecom_set_current_teb(teb2);
    assert(skyrecom_tls_set_value32(idx_realloc, 0x3A12D848u) == TRUE);
    assert(skyrecom_tls_get_value32(idx_realloc) == 0x3A12D848u);
    /* Switch back to Thread A (Main) and free + realloc the same slot */
    skyrecom_set_current_teb(teb);
    assert(skyrecom_tls_free(idx_realloc) == TRUE);
    /* Thread B's slot MUST now be 0 (no dangling pointer on in-game save reload!) */
    skyrecom_set_current_teb(teb2);
    assert(skyrecom_tls_get_value32(idx_realloc) == 0u);
    skyrecom_set_current_teb(teb);
    DWORD idx_realloc2 = skyrecom_tls_alloc();
    assert(idx_realloc2 == idx_realloc);
    skyrecom_set_current_teb(teb2);
    assert(skyrecom_tls_get_value32(idx_realloc2) == 0u);
    skyrecom_destroy_thread_teb(teb2);
    skyrecom_set_current_teb(teb);
    printf("7. Verified cross-thread TlsFree/TlsAlloc clears stale slots in all live TEBs\n");

    skyrecom_destroy_thread_teb(teb);
    skyrecom_tls_system_cleanup();
    skyrecom_memory_cleanup();
    printf("=== TLS SUBSYSTEM TEST PASSED! ===\n");
    return 0;
}
