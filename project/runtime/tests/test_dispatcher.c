#include "skyrecom/dispatcher.h"
#include "skyrecom/are.h"
#include "skyrecom/memory.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <time.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
typedef HANDLE worker_t;
#define WORKER_RET DWORD WINAPI
static worker_t spawn_worker(LPTHREAD_START_ROUTINE fn, void* arg) { return CreateThread(NULL, 0, fn, arg, 0, NULL); }
static void join_worker(worker_t t) { WaitForSingleObject(t, INFINITE); CloseHandle(t); }
#else
#include <pthread.h>
typedef pthread_t worker_t;
#define WORKER_RET void*
static worker_t spawn_worker(void* (*fn)(void*), void* arg) { pthread_t t; pthread_create(&t, NULL, fn, arg); return t; }
static void join_worker(worker_t t) { pthread_join(t, NULL); }
#endif

static volatile int s_fn1_called = 0;
static volatile int s_fn2_called = 0;
static volatile int s_imp_called = 0;
static volatile int s_cb_called  = 0;
static volatile int s_alt_called = 0;
static volatile int s_fatal_caught = 0;
static volatile uint32_t s_fatal_va = 0;

static void dummy_fn1(void) { __atomic_fetch_add(&s_fn1_called, 1, __ATOMIC_SEQ_CST); }
static void dummy_fn2(void) { __atomic_fetch_add(&s_fn2_called, 1, __ATOMIC_SEQ_CST); }
static void dummy_imp(void) { __atomic_fetch_add(&s_imp_called, 1, __ATOMIC_SEQ_CST); }
static void dummy_cb(void)  { __atomic_fetch_add(&s_cb_called, 1, __ATOMIC_SEQ_CST); }
static void dummy_alt(void) { __atomic_fetch_add(&s_alt_called, 1, __ATOMIC_SEQ_CST); }

static void test_fatal_trap(uint32_t target_va, uint32_t caller_va, int call_kind, const char* reason) {
    (void)caller_va; (void)call_kind; (void)reason;
    s_fatal_caught++;
    s_fatal_va = target_va;
}

#define SYNTH_COUNT 70000
#define SYNTH_BASE  0x00401000u
#define SYNTH_STEP  0x80u
#define SYNTH_BUCKETS 2560u

static recomp_entry_t s_synth_table[SYNTH_COUNT];
static uint32_t       s_synth_buckets[SYNTH_BUCKETS + 1];

static WORKER_RET concurrent_lookup_worker(void* arg) {
    int tid = (int)(intptr_t)arg;
    for (int i = 0; i < 200000; ++i) {
        uint32_t idx = (uint32_t)((i * 31 + tid * 997) % SYNTH_COUNT);
        uint32_t va = SYNTH_BASE + idx * SYNTH_STEP;
        recomp_func_t fn = recomp_lookup(va);
        assert(fn == ((idx & 1) ? dummy_fn2 : dummy_fn1));
        /* Also test import lookup concurrently */
        recomp_func_t imp = recomp_lookup_import(0x0106B1CCu);
        assert(imp == dummy_imp);
        /* Missing & sentinel targets must cleanly return NULL */
        assert(recomp_lookup(va + 1) == NULL);
        assert(recomp_lookup(0xDEAD0000u) == NULL);
    }
    return 0;
}

int main(void) {
    printf("=== TEST: SKYRECOM NATIVE AOT DISPATCHER (M05-C03 / M05-C04) ===\n");
    skyrecom_dispatcher_cleanup();

    /* Build realistic 70,000-entry pre-sorted static table + 4 KiB bucket index */
    for (uint32_t i = 0; i < SYNTH_COUNT; ++i) {
        s_synth_table[i].va   = SYNTH_BASE + i * SYNTH_STEP;
        s_synth_table[i].func = (i & 1) ? dummy_fn2 : dummy_fn1;
    }
    uint32_t cur = 0;
    for (uint32_t b = 0; b < SYNTH_BUCKETS; ++b) {
        uint32_t b_start = 0x00400000u + (b << 12);
        while (cur < SYNTH_COUNT && s_synth_table[cur].va < b_start) cur++;
        s_synth_buckets[b] = cur;
    }
    uint32_t b_end = 0x00400000u + (SYNTH_BUCKETS << 12);
    while (cur < SYNTH_COUNT && s_synth_table[cur].va < b_end) cur++;
    s_synth_buckets[SYNTH_BUCKETS] = cur;

    clock_t t_init0 = clock();
    skyrecom_dispatcher_set_static_table(s_synth_table, SYNTH_COUNT, s_synth_buckets, 0x00400000u, 12u, SYNTH_BUCKETS);
    skyrecom_dispatcher_init();
    clock_t t_init1 = clock();
    printf("1. Static table bound (%u entries) in %.3f ms\n", SYNTH_COUNT,
           (double)(t_init1 - t_init0) * 1000.0 / CLOCKS_PER_SEC);

    /* 2. Valid static target */
    recomp_func_t f0 = recomp_lookup(SYNTH_BASE);
    assert(f0 == dummy_fn1);
    f0();
    assert(s_fn1_called == 1);

    recomp_func_t f_last = recomp_lookup(SYNTH_BASE + (SYNTH_COUNT - 1) * SYNTH_STEP);
    assert(f_last == dummy_fn2);
    f_last();
    assert(s_fn2_called == 1);
    printf("2. Valid static targets resolved (first & last of 70,000).\n");

    /* 3. Missing & invalid targets */
    assert(recomp_lookup(0u) == NULL);
    assert(recomp_lookup(0xDEAD0000u) == NULL);
    assert(recomp_lookup(0x00401001u) == NULL);
    assert(recomp_lookup(0xFFFFFFFFu) == NULL);
    printf("3. Missing, NULL, invalid, and RECOMP_RETADDR sentinel return NULL cleanly.\n");

    /* 4. Win32 IAT import (O(1) direct table) & non-IAT import */
    assert(skyrecom_dispatcher_register_import(0x0106B1CCu, dummy_imp) == 0);
    assert(skyrecom_is_import_va(0x0106B1CCu) == 1);
    recomp_func_t imp = recomp_lookup_import(0x0106B1CCu);
    assert(imp == dummy_imp);
    imp();
    assert(s_imp_called == 1);
    assert(recomp_lookup_import(0x0106B038u) == NULL); /* Unregistered IAT slot */
    printf("4. Win32 IAT O(1) direct lookup verified.\n");

    /* 5. Callback and alternate entry registration */
    assert(skyrecom_dispatcher_register_function(0x00F99004u, dummy_cb) == 0);
    assert(skyrecom_dispatcher_register_function(0x00401004u, dummy_alt) == 0);
    recomp_lookup(0x00F99004u)();
    recomp_lookup(0x00401004u)();
    assert(s_cb_called == 1 && s_alt_called == 1);
    printf("5. Callback and alternate entry dynamic registration verified.\n");

    /* 6. Concurrent multithreaded lookup stress (8 threads x 200k = 1.6M lookups) */
    worker_t threads[8];
    clock_t t0 = clock();
    for (int i = 0; i < 8; ++i) threads[i] = spawn_worker(concurrent_lookup_worker, (void*)(intptr_t)i);
    for (int i = 0; i < 8; ++i) join_worker(threads[i]);
    clock_t t1 = clock();
    double dt = (double)(t1 - t0) / CLOCKS_PER_SEC;
    printf("6. Concurrent 8-thread stress (1,600,000 lookups + imports + misses) in %.3fs (PASS)\n", dt);

    /* 7. Single-thread microbenchmark (2,000,000 lookups) */
    clock_t b0 = clock();
    for (int i = 0; i < 2000000; ++i) {
        uint32_t va = SYNTH_BASE + (uint32_t)(i % SYNTH_COUNT) * SYNTH_STEP;
        recomp_func_t fn = recomp_lookup(va);
        assert(fn != NULL);
    }
    clock_t b1 = clock();
    double bdt = (double)(b1 - b0) / CLOCKS_PER_SEC;
    double ns = (bdt * 1e9) / 2000000.0;
    printf("7. Single-thread latency: %.2f ns/lookup (%.2f M lookups/s)\n", ns, 2.0 / (bdt > 0 ? bdt : 0.0001));

    /* 8. Fail-fast policy test (non-sentinel miss triggers ARE capture + fatal handler) */
    skyrecom_set_fatal_handler(test_fatal_trap);
    skyrecom_reset_fatal_state();
    skyrecom_fatal_unresolved_target(0x00555555u, 0x00401000u, SKYRECOM_CALL_ICALL, "test missing target");
    assert(s_fatal_caught == 1 && s_fatal_va == 0x00555555u && skyrecom_get_last_fatal_va() == 0x00555555u);
    printf("8. Centralized fail-fast + ARE capture verified.\n");

    skyrecom_dispatcher_stats_t st;
    skyrecom_dispatcher_get_stats(&st);
    printf("9. Stats: static=%u (%zu bytes), buckets=%zu bytes, dyn=%u, imports=%u, total_lookups=%llu, static_hits=%llu\n",
           st.static_func_count, st.static_table_bytes, st.bucket_index_bytes,
           st.dynamic_func_count, st.import_count,
           (unsigned long long)st.total_lookups, (unsigned long long)st.static_hits);

    skyrecom_dispatcher_cleanup();
    printf("=== NATIVE AOT DISPATCHER TEST PASSED! ===\n");
    return 0;
}
