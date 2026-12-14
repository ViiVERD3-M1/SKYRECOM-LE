#include "skyrecom/memory.h"
#include "skyrecom/tls.h"
#include "skyrecom/sync.h"
#include "skyrecom/dispatcher.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define N_ITER_LARGE 10000000
#define N_ITER_MED   5000000
#define N_ITER_DISP  2000000

static void dummy_target(void) { }

int main(void) {
    printf("=== SKYRECOM PREVENTIVE PERFORMANCE MICROBENCHMARK ===\n");
    skyrecom_memory_init();
    skyrecom_tls_system_init();
    skyrecom_sync_init();
    skyrecom_dispatcher_init();

    WIN32_TEB32* teb = skyrecom_create_thread_teb(100, 0x00190000, 0x00180000);
    DWORD test_tls_slot = skyrecom_tls_alloc();

    /* 1. Address Translation Benchmark */
    clock_t t0 = clock();
    volatile uintptr_t sum_ptr = 0;
    for (int i = 0; i < N_ITER_LARGE; ++i) {
        void* p = guest_to_host(0x00401000 + (i & 0xFFF));
        sum_ptr += (uintptr_t)p;
    }
    clock_t t1 = clock();
    double dt_addr = (double)(t1 - t0) / CLOCKS_PER_SEC;
    double ns_addr = (dt_addr * 1e9) / N_ITER_LARGE;
    printf("1. Address Translation (guest_to_host): %.2f ns/op (%.2f M ops/sec)\n",
           ns_addr, (N_ITER_LARGE / dt_addr) / 1e6);

    /* 2. TLS Read/Write Benchmark */
    t0 = clock();
    for (int i = 0; i < N_ITER_MED; ++i) {
        skyrecom_tls_set_value(test_tls_slot, (LPVOID)(uintptr_t)i);
        LPVOID v = skyrecom_tls_get_value(test_tls_slot);
        (void)v;
    }
    t1 = clock();
    double dt_tls = (double)(t1 - t0) / CLOCKS_PER_SEC;
    double ns_tls = (dt_tls * 1e9) / (N_ITER_MED * 2);
    printf("2. Win32 Dynamic TLS (Get/Set): %.2f ns/op (%.2f M ops/sec)\n",
           ns_tls, ((N_ITER_MED * 2) / dt_tls) / 1e6);

    /* 3. Atomic Interlocked Benchmark */
    volatile LONG atomic_val = 0;
    t0 = clock();
    for (int i = 0; i < N_ITER_LARGE; ++i) {
        skyrecom_interlocked_increment(&atomic_val);
    }
    t1 = clock();
    double dt_atomic = (double)(t1 - t0) / CLOCKS_PER_SEC;
    double ns_atomic = (dt_atomic * 1e9) / N_ITER_LARGE;
    printf("3. Atomic Interlocked Increment: %.2f ns/op (%.2f M ops/sec)\n",
           ns_atomic, (N_ITER_LARGE / dt_atomic) / 1e6);

    /* 4. Critical Section Lock/Unlock (Uncontended) */
    WIN32_CRITICAL_SECTION cs;
    skyrecom_init_critical_section(&cs);
    t0 = clock();
    for (int i = 0; i < N_ITER_MED; ++i) {
        skyrecom_enter_critical_section(&cs);
        skyrecom_leave_critical_section(&cs);
    }
    t1 = clock();
    double dt_cs = (double)(t1 - t0) / CLOCKS_PER_SEC;
    double ns_cs = (dt_cs * 1e9) / (N_ITER_MED * 2);
    printf("4. Critical Section Enter/Leave: %.2f ns/op (%.2f M ops/sec)\n",
           ns_cs, ((N_ITER_MED * 2) / dt_cs) / 1e6);

    /* 5. Dispatcher Binary Search Lookup over 69,082 Functions */
    for (uint32_t i = 1; i <= 69082; ++i) {
        skyrecom_dispatcher_register_function(0x00401000 + i * 16, dummy_target);
    }
    t0 = clock();
    for (int i = 0; i < N_ITER_DISP; ++i) {
        uint32_t va = 0x00401000 + ((i % 69082) + 1) * 16;
        recomp_func_t fn = recomp_lookup(va);
        (void)fn;
    }
    t1 = clock();
    double dt_disp = (double)(t1 - t0) / CLOCKS_PER_SEC;
    double ns_disp = (dt_disp * 1e9) / N_ITER_DISP;
    printf("5. Dispatcher O(log N) Lookup (69,082 table): %.2f ns/op (%.2f M lookups/sec)\n",
           ns_disp, (N_ITER_DISP / dt_disp) / 1e6);

    skyrecom_delete_critical_section(&cs);
    skyrecom_destroy_thread_teb(teb);
    skyrecom_sync_cleanup();
    skyrecom_tls_system_cleanup();
    skyrecom_memory_cleanup();
    printf("=== MICROBENCHMARK COMPLETE ===\n");
    return 0;
}
