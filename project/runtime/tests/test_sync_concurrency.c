#include "skyrecom/sync.h"
#include "skyrecom/tls.h"
#include "skyrecom/memory.h"
#include "skyrecom/dispatcher.h"
#include "skyrecom/cpu_context.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define THREAD_FUNC_RET DWORD WINAPI
#define THREAD_HANDLE HANDLE
static inline THREAD_HANDLE create_worker(LPTHREAD_START_ROUTINE func, void* arg) {
    return CreateThread(NULL, 0, func, arg, 0, NULL);
}
static inline void join_worker(THREAD_HANDLE h) {
    WaitForSingleObject(h, INFINITE);
    CloseHandle(h);
}
#else
#include <pthread.h>
#define THREAD_FUNC_RET void*
#define THREAD_HANDLE pthread_t
static inline THREAD_HANDLE create_worker(void* (*func)(void*), void* arg) {
    pthread_t t;
    pthread_create(&t, NULL, func, arg);
    return t;
}
static inline void join_worker(THREAD_HANDLE h) {
    pthread_join(h, NULL);
}
#endif

#define NUM_THREADS 8
#define ITERATIONS_PER_THREAD 10000

static WIN32_CRITICAL_SECTION s_test_cs;
static long s_protected_counter = 0;
static LONG volatile s_atomic_counter = 0;
static HANDLE s_test_mutex = INVALID_HANDLE_VALUE;
static long s_mutex_counter = 0;

static THREAD_FUNC_RET cs_and_mutex_worker(void* arg) {
    (void)arg;
    for (int i = 0; i < ITERATIONS_PER_THREAD; ++i) {
        /* 1. Critical section with recursion */
        skyrecom_enter_critical_section(&s_test_cs);
        skyrecom_enter_critical_section(&s_test_cs);
        s_protected_counter++;
        skyrecom_leave_critical_section(&s_test_cs);
        skyrecom_leave_critical_section(&s_test_cs);

        /* 2. Atomic interlocked test */
        skyrecom_interlocked_increment(&s_atomic_counter);
    }

    /* 3. Mutex contention test */
    for (int i = 0; i < 500; ++i) {
        DWORD w = skyrecom_wait_for_single_object(s_test_mutex, INFINITE);
        assert(w == WAIT_OBJECT_0);
        s_mutex_counter++;
        assert(skyrecom_release_mutex(s_test_mutex) == TRUE);
    }
    return 0;
}

/* Synthetic guest thread callback dispatched via AOT dispatcher (M05-C06) */
static DWORD s_shared_tls_slot = TLS_OUT_OF_INDEXES;
static LONG volatile s_guest_threads_completed = 0;
static uint32_t s_guest_observed_tls_blocks[4] = {0};

static void synthetic_guest_thread_fn(void) {
    /* Verify stdcall entry ABI: [esp+0] = 0xDEAD0000, [esp+4] = lpParameter (0..3) */
    uint32_t* sp = (uint32_t*)guest_to_host(g_esp);
    assert(sp != NULL);
    assert(sp[0] == 0xDEAD0000u);
    uint32_t idx = sp[1];
    assert(idx < 4u);

    /* Verify isolated TEB & static PE TLS block */
    WIN32_TEB32* teb = skyrecom_get_current_teb();
    assert(teb != NULL && teb->Self == g_fs_base);
    assert(teb->ThreadLocalStoragePointer != 0u);
    uint32_t* tls_vec = (uint32_t*)guest_to_host(teb->ThreadLocalStoragePointer);
    assert(tls_vec != NULL && tls_vec[0] != 0u);
    uint32_t tls_block_va = tls_vec[0];
    s_guest_observed_tls_blocks[idx] = tls_block_va;

    /* Verify PE template byte copied into each thread's own static TLS block */
    uint32_t* static_tls = (uint32_t*)guest_to_host(tls_block_va);
    assert(static_tls[0] == 0x534B5952u); /* "SKYR" template signature */
    static_tls[1] = 0xA0000000u | idx;    /* Per-thread private static TLS write */

    /* Write per-thread dynamic TLS & LastError */
    uint32_t dyn_magic = 0xBEEF0000u | idx;
    assert(skyrecom_tls_set_value32(s_shared_tls_slot, dyn_magic) == TRUE);
    skyrecom_set_last_error(700u + idx);

    /* Sleep/yield to force real interleaving across threads */
    skyrecom_sleep(10u);

    /* Re-verify complete per-thread isolation after context switch */
    WIN32_TEB32* teb_after = skyrecom_get_current_teb();
    assert(teb_after == teb && g_fs_base == teb->Self);
    assert(static_tls[1] == (0xA0000000u | idx));
    assert(skyrecom_tls_get_value32(s_shared_tls_slot) == dyn_magic);
    /* Note: TlsGetValue clears LastError to 0 per Win32 spec! */
    assert(skyrecom_get_last_error() == 0u);

    skyrecom_interlocked_increment(&s_guest_threads_completed);

    /* Return exit code = 0x100 + idx via EAX and clean stdcall stack (ret 4 -> esp += 8) */
    g_eax = 0x100u + idx;
    g_esp += 8u;
}

int main(void) {
    printf("=== TEST: M05-C06 REAL THREADS, TLS ISOLATION & CONCURRENCY ===\n");
    assert(skyrecom_memory_init() == 0);
    assert(skyrecom_tls_system_init() == 0);
    assert(skyrecom_dispatcher_init() == 0);
    assert(skyrecom_sync_init() == 0);

    /* 1. CRITICAL_SECTION + Mutex + Interlocked contention across 8 real threads */
    skyrecom_init_critical_section_and_spin_count(&s_test_cs, 100);
    s_test_mutex = skyrecom_create_mutex(FALSE, NULL);
    assert(s_test_mutex != INVALID_HANDLE_VALUE);

    THREAD_HANDLE workers[NUM_THREADS];
    for (int i = 0; i < NUM_THREADS; ++i) workers[i] = create_worker(cs_and_mutex_worker, NULL);
    for (int i = 0; i < NUM_THREADS; ++i) join_worker(workers[i]);

    long exp_cs = (long)NUM_THREADS * ITERATIONS_PER_THREAD;
    long exp_mx = (long)NUM_THREADS * 500;
    assert(s_protected_counter == exp_cs);
    assert(s_atomic_counter == exp_cs);
    assert(s_mutex_counter == exp_mx);
    assert(skyrecom_sync_close_handle(s_test_mutex) == TRUE);
    skyrecom_delete_critical_section(&s_test_cs);
    printf("1. [PASS] 8-thread recursive CS (%ld), Interlocked (%ld), and Mutex (%ld) contention verified.\n",
           s_protected_counter, (long)s_atomic_counter, s_mutex_counter);

    /* 2. Semaphore count enforcement & timeout */
    HANDLE hSem = skyrecom_create_semaphore(2, 2, NULL);
    assert(hSem != INVALID_HANDLE_VALUE);
    assert(skyrecom_wait_for_single_object(hSem, 0) == WAIT_OBJECT_0);
    assert(skyrecom_wait_for_single_object(hSem, 0) == WAIT_OBJECT_0);
    assert(skyrecom_wait_for_single_object(hSem, 15) == WAIT_TIMEOUT);
    LONG prev_cnt = -1;
    assert(skyrecom_release_semaphore(hSem, 1, &prev_cnt) == TRUE && prev_cnt == 0);
    assert(skyrecom_wait_for_single_object(hSem, 0) == WAIT_OBJECT_0);
    assert(skyrecom_release_semaphore(hSem, 3, NULL) == FALSE); /* Exceeds max_count=2 */
    assert(skyrecom_sync_close_handle(hSem) == TRUE);
    printf("2. [PASS] Semaphore count acquisition, timeout, release, and max_count bounds verified.\n");

    /* 3. Event auto-reset + manual-reset + timeout */
    HANDLE hEv = skyrecom_create_event(FALSE, FALSE, NULL);
    assert(hEv != INVALID_HANDLE_VALUE);
    assert(skyrecom_wait_for_single_object(hEv, 10) == WAIT_TIMEOUT);
    assert(skyrecom_set_event(hEv) == TRUE);
    assert(skyrecom_wait_for_single_object(hEv, 50) == WAIT_OBJECT_0);
    assert(skyrecom_wait_for_single_object(hEv, 10) == WAIT_TIMEOUT); /* Auto-reset cleared */
    assert(skyrecom_sync_close_handle(hEv) == TRUE);
    printf("3. [PASS] Auto-reset Event signal/timeout verified.\n");

    /* 4. Real CreateThread with synthetic guest callback, static PE TLS template, & dynamic TLS */
    /* Populate synthetic PE static TLS template in guest memory */
    uint32_t tmpl_va = skyrecom_virtual_alloc(0, 0x1000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    assert(tmpl_va != 0u);
    uint32_t* tmpl_host = (uint32_t*)guest_to_host(tmpl_va);
    tmpl_host[0] = 0x534B5952u; /* "SKYR" */
    skyrecom_tls_configure_pe_template(tmpl_va, 0x100u, 0x100u, 0u);

    WIN32_TEB32* main_teb = skyrecom_create_thread_teb(1u, 0x00200000u, 0x00100000u);
    assert(main_teb != NULL);
    s_shared_tls_slot = skyrecom_tls_alloc();
    assert(s_shared_tls_slot != TLS_OUT_OF_INDEXES);

    /* Register synthetic guest callback at VA 0x00550000 */
    assert(skyrecom_dispatcher_register_function(0x00550000u, synthetic_guest_thread_fn) == 0);

    skyrecom_ghandle_t guest_threads[4];
    uint32_t guest_tids[4] = {0};
    for (uint32_t i = 0; i < 4u; ++i) {
        DWORD flags = (i == 3u) ? CREATE_SUSPENDED : 0u;
        guest_threads[i] = skyrecom_create_thread(65536u, 0x00550000u, i, flags, &guest_tids[i]);
        assert(guest_threads[i] != 0u);
        assert(guest_tids[i] > 1u);
    }

    /* Thread 3 was created suspended: must still be active and wait times out */
    assert(skyrecom_wait_for_single_object((HANDLE)(uintptr_t)guest_threads[3], 15) == WAIT_TIMEOUT);
    assert(skyrecom_resume_thread(guest_threads[3]) == 1u);

    /* Wait for all 4 real guest threads and check exit codes + TLS isolation */
    for (uint32_t i = 0; i < 4u; ++i) {
        DWORD w = skyrecom_wait_for_single_object((HANDLE)(uintptr_t)guest_threads[i], 5000u);
        assert(w == WAIT_OBJECT_0);
        DWORD code = 0;
        assert(skyrecom_get_exit_code_thread(guest_threads[i], &code) == TRUE);
        assert(code == (0x100u + i));
        assert(skyrecom_sync_close_handle((HANDLE)(uintptr_t)guest_threads[i]) == TRUE);
    }
    assert(s_guest_threads_completed == 4);

    /* Verify all 4 threads had distinct guest TIDs (zero truncation collisions) */
    for (int i = 0; i < 4; ++i)
        for (int j = i + 1; j < 4; ++j)
            assert(guest_tids[i] != guest_tids[j]);

    printf("4. [PASS] 4 real guest threads (incl. CREATE_SUSPENDED/ResumeThread) executed via dispatcher with isolated static+dynamic TLS & exit codes!\n");

    /* Invalid start VA must fail cleanly (return 0, NEVER fake handle!) */
    assert(skyrecom_create_thread(0, 0x00999999u, 0, 0, NULL) == 0u);
    printf("5. [PASS] CreateThread with unresolved start VA rejected cleanly (returned 0).\n");

    skyrecom_destroy_thread_teb(main_teb);
    skyrecom_sync_cleanup();
    skyrecom_dispatcher_cleanup();
    skyrecom_tls_system_cleanup();
    skyrecom_memory_cleanup();
    printf("=== M05-C06 THREADS, TLS & CONCURRENCY TEST PASSED! ===\n");
    return 0;
}
