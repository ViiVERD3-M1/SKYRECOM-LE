/*
 * SKYRECOM LE — Mission GUARDIAN G05.9 / G05.5 / G06.2 Real Multicore Test & Benchmark Suite
 *
 * Strictly uses authorized synthetic guest AOT routines (ZERO Skyrim / WinMain execution).
 * Proves:
 *   1. skyrecom_cpu_is_serialized() == 0 (zero global s_cpu_lock).
 *   2. Simultaneous overlapping parallel execution via an in-guest N-thread rendezvous barrier
 *      (N = 2, 4, 8) — mathematically impossible if guest execution were globally serialized!
 *   3. Full per-thread isolation under heavy parallel load: GPRs, lazy EFLAGS, fs_base/TEB,
 *      static PE TLS, dynamic TLS, guest stack, x87 FPU + int64 shadow, MMX, SSE/XMM, MXCSR.
 *   4. G06.2 regression: main thread's fs_base remains 100% invariant during concurrent worker
 *      CreateThread / DestroyTEB storms.
 *   5. G05.5 memory-ordering litmus tests: release-acquire message passing (200k),
 *      seq_cst store-buffering/Dekker (50k), and 8-thread Interlocked/XCHG/CMPXCHG/XADD (800k).
 *   6. G05.6 / G06.1 regression: unresolved CreateThread callback fails cleanly and records ARE capture.
 *   7. Real multicore scaling measurements (1, 2, 4, 8 threads) saved to JSON for Guardian.
 */

#include "skyrecom/sync.h"
#include "skyrecom/tls.h"
#include "skyrecom/memory.h"
#include "skyrecom/dispatcher.h"
#include "skyrecom/are.h"
#include "skyrecom/cpu_context.h"

#define RECOMP_GENERATED_CODE
#include "recomp_types.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <assert.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static double now_sec(void) {
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}
#else
#include <time.h>
static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}
#endif

/* ============================================================================
 * Shared Guest-Memory Work Area (located inside committed guest VA space)
 * ============================================================================ */
typedef struct {
    volatile uint32_t barrier_count;
    volatile uint32_t barrier_target;
    volatile uint32_t max_concurrent_in_guest;
    volatile uint32_t active_in_guest;
    volatile uint32_t isolation_errors;
    volatile uint32_t atomic_sum;
    volatile uint32_t atomic_cas_sum;
    volatile uint32_t atomic_xchg_tokens;
    /* Litmus 1: Message Passing (Release-Acquire) */
    volatile uint32_t mp_payload;
    volatile uint32_t mp_flag;
    volatile uint32_t mp_errors;
    /* Litmus 2: Store-Buffering / Dekker (SEQ_CST) */
    volatile uint32_t sb_x;
    volatile uint32_t sb_y;
    volatile uint32_t sb_r1;
    volatile uint32_t sb_r2;
    volatile uint32_t sb_turn_go;
    volatile uint32_t sb_done1;
    volatile uint32_t sb_done2;
    volatile uint32_t sb_violations;
    /* Scaling benchmark accumulator per worker */
    volatile uint32_t bench_iters;
    volatile uint32_t bench_results[16];
} multicore_shared_t;

static uint32_t s_shared_va = 0u;
static DWORD    s_dyn_tls_slot = TLS_OUT_OF_INDEXES;

/* Helper synthetic lifted AOT subroutine (called via RECOMP_CALL from guest worker!) */
static void synthetic_leaf_sub(void) {
    uint32_t _cf = 0;
    uint32_t _flag_k = FK_NONE, _flag_a = 0, _flag_b = 0;
    RECOMP_REGS_LOCALS
    RECOMP_ENTER(0x00710010u);

    /* Exercise GPRs, lazy flags, x87 FPU, and XMM per thread */
    uint32_t seed = eax;
    _flag_a = seed; _flag_b = 0x13579BDFu;
    eax = seed + 0x13579BDFu;
    _flag_k = FK_ADD;

    ebx = (ebx ^ eax) + 7u;
    ecx = ROL32(ecx ^ ebx, 5);
    edx = edx + ecx;

    /* Per-thread x87 FPU stack push/pop */
    fp_push((double)(seed & 0xFFFFu) + 0.5);
    double v = fp_pop();
    eax ^= (uint32_t)(int32_t)(v * 2.0);

    /* Per-thread SSE/XMM register lane */
    _xmm[0].u32[0] = eax;
    _xmm[0].u32[1] = ebx;
    _xmm[1].f32[0] = (float)(seed & 0xFFu) * 1.25f;

    RECOMP_FLAGS_OUT();
    esp += 4u; /* ret */
    RECOMP_REGS_OUT();
}

/* Synthetic Guest Worker 1: Simultaneous Rendezvous Barrier + Full Isolation Stress */
static void guest_parallel_isolation_worker(void) {
    uint32_t _cf = 0;
    uint32_t _flag_k = FK_NONE, _flag_a = 0, _flag_b = 0;
    RECOMP_REGS_LOCALS
    RECOMP_ENTER(0x00710100u);

    /* Read __stdcall lpParameter from [esp + 4] */
    uint32_t wid = MEM32(esp + 4u);
    multicore_shared_t* sh = (multicore_shared_t*)guest_to_host(s_shared_va);

    /* Track peak simultaneous workers inside guest AOT code */
    uint32_t cur = __atomic_add_fetch(&sh->active_in_guest, 1u, __ATOMIC_SEQ_CST);
    uint32_t prev_max = __atomic_load_n(&sh->max_concurrent_in_guest, __ATOMIC_RELAXED);
    while (cur > prev_max &&
           !__atomic_compare_exchange_n(&sh->max_concurrent_in_guest, &prev_max, cur, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}

    /* STRICT PARALLELISM PROOF: Rendezvous barrier INSIDE guest code!
       Would immediately DEADLOCK if any global execution lock existed! */
    __atomic_add_fetch(&sh->barrier_count, 1u, __ATOMIC_SEQ_CST);
    uint32_t target = __atomic_load_n(&sh->barrier_target, __ATOMIC_ACQUIRE);
    while (__atomic_load_n(&sh->barrier_count, __ATOMIC_ACQUIRE) < target) {
        skyrecom_cpu_yield();
    }

    /* Record thread's unique fs_base, TEB, static PE TLS block, and dynamic TLS slot */
    uint32_t my_fs = FS_BASE;
    uint32_t my_teb_self = MEM32(my_fs + 0x18u);
    uint32_t my_tls_vec  = MEM32(my_fs + 0x2Cu);
    uint32_t my_tls_blk  = MEM32(my_tls_vec);
    uint32_t my_magic    = 0xA5000000u | (wid * 0x1111u);
    uint32_t my_esp_orig = esp;

    if (my_fs == 0u || my_teb_self != my_fs || my_tls_blk == 0u) {
        __atomic_fetch_add(&sh->isolation_errors, 1u, __ATOMIC_SEQ_CST);
    }

    /* Write unique sentinel into THIS thread's static PE TLS block + dynamic TLS slot */
    MEM32(my_tls_blk + 0x40u) = my_magic;
    skyrecom_tls_set_value32(s_dyn_tls_slot, my_magic ^ 0x55AA55AAu);

    /* Push unique marker onto THIS thread's guest stack */
    PUSH32(esp, my_magic);
    PUSH32(esp, wid);

    /* Unique per-thread XMM & FPU & GPR state across 40,000 overlapping iterations */
    _xmm[3].u32[0] = my_magic;
    _xmm[3].u32[3] = ~my_magic;
    _fpu_cw = (uint16_t)(0x037Fu);
    fp_push((double)(wid + 1u) * 3.1415926535);
    _STI(0) = (int64_t)(0x1000000000000LL + (int64_t)wid);

    esi = my_magic;
    edi = ~my_magic;
    ebp = my_esp_orig;

    for (uint32_t i = 0; i < 40000u; ++i) {
        eax = (wid << 20) ^ i;
        ebx = i * 3u + wid;
        ecx = i ^ 0x55555555u;
        edx = wid + 1u;

        /* Exercise lazy flags */
        _flag_a = eax; _flag_b = ebx;
        _flag_k = FK_CMP;
        int cmp_lt = CMP_B(_flag_a, _flag_b);

        RECOMP_CALL(synthetic_leaf_sub);

        /* Verify ZERO cross-thread clobbering of callee-saved regs, fs_base, stack, FPU, XMM, TLS */
        if (esi != my_magic || edi != ~my_magic || ebp != my_esp_orig ||
            FS_BASE != my_fs ||
            MEM32(my_tls_blk + 0x40u) != my_magic ||
            _xmm[3].u32[0] != my_magic || _xmm[3].u32[3] != ~my_magic ||
            _STI(0) != (int64_t)(0x1000000000000LL + (int64_t)wid) ||
            MEM32(esp) != wid || MEM32(esp + 4u) != my_magic ||
            (cmp_lt != 0 && cmp_lt != 1)) {
            __atomic_fetch_add(&sh->isolation_errors, 1u, __ATOMIC_SEQ_CST);
            break;
        }
    }

    (void)fp_pop();
    uint32_t popped_wid   = POP32_VAL(esp);
    uint32_t popped_magic = POP32_VAL(esp);
    if (popped_wid != wid || popped_magic != my_magic || esp != my_esp_orig) {
        __atomic_fetch_add(&sh->isolation_errors, 1u, __ATOMIC_SEQ_CST);
    }
    if (skyrecom_tls_get_value32(s_dyn_tls_slot) != (my_magic ^ 0x55AA55AAu)) {
        __atomic_fetch_add(&sh->isolation_errors, 1u, __ATOMIC_SEQ_CST);
    }

    /* Atomic stress: 100,000 Interlocked/CAS/XCHG ops per worker */
    for (uint32_t i = 0; i < 100000u; ++i) {
        skyrecom_interlocked_increment((LONG volatile*)&sh->atomic_sum);
        uint32_t oldv = __atomic_load_n(&sh->atomic_cas_sum, __ATOMIC_RELAXED);
        while (!SKYRECOM_ATOMIC_CMPXCHG32(&sh->atomic_cas_sum, &oldv, oldv + 1u)) {}
    }
    (void)SKYRECOM_ATOMIC_XCHG32(&sh->atomic_xchg_tokens, wid + 1u);

    __atomic_sub_fetch(&sh->active_in_guest, 1u, __ATOMIC_SEQ_CST);

    eax = 0x70000000u + wid;
    esp += 8u; /* __stdcall ret 4 */
    RECOMP_FLAGS_OUT();
    RECOMP_REGS_OUT();
}

/* Synthetic Guest Worker 2: Pure CPU-bound scaling benchmark workload (1/2/4/8 threads) */
static void guest_scaling_bench_worker(void) {
    uint32_t _cf = 0;
    uint32_t _flag_k = FK_NONE, _flag_a = 0, _flag_b = 0;
    RECOMP_REGS_LOCALS
    RECOMP_ENTER(0x00710200u);

    uint32_t wid = MEM32(esp + 4u);
    multicore_shared_t* sh = (multicore_shared_t*)guest_to_host(s_shared_va);
    uint32_t iters = sh->bench_iters;

    /* Wait for all bench workers to start simultaneously */
    __atomic_add_fetch(&sh->barrier_count, 1u, __ATOMIC_SEQ_CST);
    uint32_t target = __atomic_load_n(&sh->barrier_target, __ATOMIC_ACQUIRE);
    while (__atomic_load_n(&sh->barrier_count, __ATOMIC_ACQUIRE) < target) {
        skyrecom_cpu_yield();
    }

    uint32_t acc = 0x12345678u ^ (wid * 0x9E3779B9u);
    uint32_t s2  = 0xCAFEBABEu + wid;
    for (uint32_t i = 0; i < iters; ++i) {
        eax = acc;
        ebx = s2;
        ecx = i;
        edx = acc ^ s2;
        RECOMP_CALL(synthetic_leaf_sub);
        acc = eax ^ (edx + 0x9E3779B9u);
        s2  = ebx + ecx + 1u;
    }

    sh->bench_results[wid & 15u] = acc;
    eax = acc;
    esp += 8u; /* ret 4 */
    RECOMP_FLAGS_OUT();
    RECOMP_REGS_OUT();
}

/* Litmus 1 Consumer: Release-Acquire Message Passing */
static void guest_litmus_mp_consumer(void) {
    uint32_t _cf = 0;
    uint32_t _flag_k = FK_NONE, _flag_a = 0, _flag_b = 0;
    RECOMP_REGS_LOCALS
    RECOMP_ENTER(0x00710300u);
    multicore_shared_t* sh = (multicore_shared_t*)guest_to_host(s_shared_va);

    for (uint32_t i = 1; i <= 200000u; ++i) {
        while (SKYRECOM_LOAD_ACQUIRE32(&sh->mp_flag) < i) {}
        uint32_t p = sh->mp_payload;
        if (p < i) {
            __atomic_fetch_add(&sh->mp_errors, 1u, __ATOMIC_SEQ_CST);
        }
    }
    eax = 0u;
    esp += 8u;
    RECOMP_FLAGS_OUT();
    RECOMP_REGS_OUT();
}

/* Litmus 2 Store-Buffering / Dekker worker A & B */
static void guest_litmus_sb_worker(void) {
    uint32_t _cf = 0;
    uint32_t _flag_k = FK_NONE, _flag_a = 0, _flag_b = 0;
    RECOMP_REGS_LOCALS
    RECOMP_ENTER(0x00710400u);
    uint32_t role = MEM32(esp + 4u);
    multicore_shared_t* sh = (multicore_shared_t*)guest_to_host(s_shared_va);

    for (uint32_t round = 1; round <= 50000u; ++round) {
        while (SKYRECOM_LOAD_ACQUIRE32(&sh->sb_turn_go) < round) {}
        if (role == 0u) {
            SKYRECOM_STORE_SEQ_CST32(&sh->sb_x, 1u);
            sh->sb_r1 = SKYRECOM_LOAD_SEQ_CST32(&sh->sb_y);
            SKYRECOM_STORE_RELEASE32(&sh->sb_done1, round);
        } else {
            SKYRECOM_STORE_SEQ_CST32(&sh->sb_y, 1u);
            sh->sb_r2 = SKYRECOM_LOAD_SEQ_CST32(&sh->sb_x);
            SKYRECOM_STORE_RELEASE32(&sh->sb_done2, round);
        }
    }
    eax = 0u;
    esp += 8u;
    RECOMP_FLAGS_OUT();
    RECOMP_REGS_OUT();
}

/* Short-lived worker for G06.2 g_fs_base storm */
static void guest_short_teb_worker(void) {
    uint32_t _cf = 0;
    uint32_t _flag_k = FK_NONE, _flag_a = 0, _flag_b = 0;
    RECOMP_REGS_LOCALS
    RECOMP_ENTER(0x00710500u);
    uint32_t my_fs = FS_BASE;
    assert(my_fs != 0u && MEM32(my_fs + 0x18u) == my_fs);
    eax = my_fs;
    esp += 8u;
    RECOMP_FLAGS_OUT();
    RECOMP_REGS_OUT();
}

int main(void) {
    printf("=== TEST: MISSION GUARDIAN G05 REAL MULTICORE PARALLELISM & SCALING ===\n");

    assert(skyrecom_memory_init() == 0);
    assert(skyrecom_tls_system_init() == 0);
    assert(skyrecom_sync_init() == 0);
    assert(skyrecom_dispatcher_init() == 0);
    assert(skyrecom_are_init(NULL) == 0);

    /* 1. Verify ZERO global serialization */
    assert(skyrecom_cpu_is_serialized() == 0);
    printf("1. [PASS] skyrecom_cpu_is_serialized() == 0 (per-thread SKYRECOM_CPU_CONTEXT = %zu bytes, align 64).\n",
           sizeof(SKYRECOM_CPU_CONTEXT));

    /* Allocate main thread TEB & shared guest memory */
    WIN32_TEB32* main_teb = skyrecom_create_thread_teb(1u, 0x20100000u, 0x20000000u);
    assert(main_teb != NULL);
    uint32_t main_teb_va = main_teb->Self;
    assert(skyrecom_cpu_ctx()->fs_base == main_teb_va);

    s_shared_va = skyrecom_virtual_alloc(0, 0x10000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    assert(s_shared_va != 0u);
    multicore_shared_t* sh = (multicore_shared_t*)guest_to_host(s_shared_va);
    memset(sh, 0, sizeof(*sh));

    s_dyn_tls_slot = skyrecom_tls_alloc();
    assert(s_dyn_tls_slot != TLS_OUT_OF_INDEXES);

    /* Register synthetic guest callbacks in native dispatcher */
    assert(skyrecom_dispatcher_register_function(0x00710100u, guest_parallel_isolation_worker) == 0);
    assert(skyrecom_dispatcher_register_function(0x00710200u, guest_scaling_bench_worker) == 0);
    assert(skyrecom_dispatcher_register_function(0x00710300u, guest_litmus_mp_consumer) == 0);
    assert(skyrecom_dispatcher_register_function(0x00710400u, guest_litmus_sb_worker) == 0);
    assert(skyrecom_dispatcher_register_function(0x00710500u, guest_short_teb_worker) == 0);

    /* 2 & 3. 8-Thread Simultaneous Rendezvous + Full State Isolation + Atomics */
    const uint32_t N_ISO = 8u;
    sh->barrier_count = 0u;
    sh->barrier_target = N_ISO;
    sh->max_concurrent_in_guest = 0u;
    sh->active_in_guest = 0u;
    sh->isolation_errors = 0u;
    sh->atomic_sum = 0u;
    sh->atomic_cas_sum = 0u;

    HANDLE handles[8];
    uint32_t tids[8];
    for (uint32_t i = 0; i < N_ISO; ++i) {
        DWORD flags = (i == 0u) ? CREATE_SUSPENDED : 0u;
        skyrecom_ghandle_t h = skyrecom_create_thread(0, 0x00710100u, i, flags, &tids[i]);
        assert(h != 0u);
        handles[i] = (HANDLE)(uintptr_t)h;
    }
    /* Verify suspended thread resumed cleanly */
    assert(skyrecom_resume_thread((skyrecom_ghandle_t)(uintptr_t)handles[0]) == 1u);

    /* While all 8 workers run, verify main thread's fs_base NEVER changes! (G06.2) */
    for (int k = 0; k < 500; ++k) {
        assert(skyrecom_cpu_ctx()->fs_base == main_teb_va);
    }

    assert(skyrecom_wait_for_multiple_objects(N_ISO, handles, TRUE, 30000u) == WAIT_OBJECT_0);
    for (uint32_t i = 0; i < N_ISO; ++i) {
        DWORD ec = 0;
        assert(skyrecom_get_exit_code_thread((skyrecom_ghandle_t)(uintptr_t)handles[i], &ec) == TRUE);
        assert(ec == 0x70000000u + i);
        assert(skyrecom_sync_close_handle(handles[i]) == TRUE);
    }
    assert(sh->max_concurrent_in_guest == N_ISO);
    assert(sh->isolation_errors == 0u);
    assert(sh->atomic_sum == N_ISO * 100000u);
    assert(sh->atomic_cas_sum == N_ISO * 100000u);
    assert(skyrecom_cpu_ctx()->fs_base == main_teb_va);
    printf("2. [PASS] 8/8 simultaneous guest threads met in-guest barrier (peak concurrent=%u, 0 isolation errors, 800,000 atomic ops exact).\n",
           sh->max_concurrent_in_guest);

    /* 4. G06.2 Regression: Concurrent CreateThread / DestroyTEB storm while main checks fs_base */
    for (int wave = 0; wave < 8; ++wave) {
        HANDLE w_h[4];
        for (int j = 0; j < 4; ++j) {
            uint32_t tid = 0;
            skyrecom_ghandle_t h = skyrecom_create_thread(0, 0x00710500u, (uint32_t)j, 0, &tid);
            assert(h != 0u);
            w_h[j] = (HANDLE)(uintptr_t)h;
            assert(skyrecom_cpu_ctx()->fs_base == main_teb_va);
        }
        assert(skyrecom_wait_for_multiple_objects(4, w_h, TRUE, 10000u) == WAIT_OBJECT_0);
        assert(skyrecom_cpu_ctx()->fs_base == main_teb_va);
        for (int j = 0; j < 4; ++j) assert(skyrecom_sync_close_handle(w_h[j]) == TRUE);
    }
    printf("3. [PASS] G06.2 g_fs_base race regression: 32 rapid thread create/destroy cycles left main fs_base=0x%08X untouched.\n",
           main_teb_va);

    /* 5. G05.5 Memory Ordering Litmus Tests (Message Passing + Store-Buffering Dekker) */
    sh->mp_payload = 0u; sh->mp_flag = 0u; sh->mp_errors = 0u;
    uint32_t mp_tid = 0;
    HANDLE h_mp = (HANDLE)(uintptr_t)skyrecom_create_thread(0, 0x00710300u, 0u, 0, &mp_tid);
    assert(h_mp != NULL);
    for (uint32_t i = 1; i <= 200000u; ++i) {
        sh->mp_payload = i;
        SKYRECOM_STORE_RELEASE32(&sh->mp_flag, i);
    }
    assert(skyrecom_wait_for_single_object(h_mp, 15000u) == WAIT_OBJECT_0);
    assert(skyrecom_sync_close_handle(h_mp) == TRUE);
    assert(sh->mp_errors == 0u);

    sh->sb_turn_go = 0u; sh->sb_done1 = 0u; sh->sb_done2 = 0u; sh->sb_violations = 0u;
    uint32_t sb_t1 = 0, sb_t2 = 0;
    HANDLE h_sb1 = (HANDLE)(uintptr_t)skyrecom_create_thread(0, 0x00710400u, 0u, 0, &sb_t1);
    HANDLE h_sb2 = (HANDLE)(uintptr_t)skyrecom_create_thread(0, 0x00710400u, 1u, 0, &sb_t2);
    assert(h_sb1 && h_sb2);
    for (uint32_t r = 1; r <= 50000u; ++r) {
        sh->sb_x = 0u; sh->sb_y = 0u; sh->sb_r1 = 0u; sh->sb_r2 = 0u;
        SKYRECOM_STORE_RELEASE32(&sh->sb_turn_go, r);
        while (SKYRECOM_LOAD_ACQUIRE32(&sh->sb_done1) < r || SKYRECOM_LOAD_ACQUIRE32(&sh->sb_done2) < r) {}
        if (sh->sb_r1 == 0u && sh->sb_r2 == 0u) {
            sh->sb_violations++;
        }
    }
    assert(skyrecom_wait_for_single_object(h_sb1, 15000u) == WAIT_OBJECT_0);
    assert(skyrecom_wait_for_single_object(h_sb2, 15000u) == WAIT_OBJECT_0);
    assert(skyrecom_sync_close_handle(h_sb1) == TRUE);
    assert(skyrecom_sync_close_handle(h_sb2) == TRUE);
    assert(sh->sb_violations == 0u);
    printf("4. [PASS] G05.5 memory ordering litmus passed (200k Release-Acquire MP: 0 errors; 50k SEQ_CST Store-Buffering: 0 violations).\n");

    /* 6. G05.6 / G06.1 Regression: Unresolved CreateThread callback -> ARE Capture */
    uint32_t bad_tid = 0;
    skyrecom_ghandle_t bad_h = skyrecom_create_thread(0, 0x00DEADB0u, 0u, 0, &bad_tid);
    assert(bad_h == 0u);
    assert(skyrecom_get_last_error() == 87u);
    ARE_CAPTURED_STATE are_snap;
    assert(skyrecom_are_get_last_capture(&are_snap) == 0);
    assert(are_snap.target_va == 0x00DEADB0u);
    assert(are_snap.transfer_type == ARE_TRANSFER_CALLBACK);
    printf("5. [PASS] Unresolved CreateThread callback (0x00DEADB0) rejected cleanly and captured by ARE.\n");

    /* 7. Real Multicore Scaling Benchmark (1, 2, 4, 8 threads; fixed total work = 8,000,000 calls) */
    const uint32_t TOTAL_CALLS = 8000000u;
    const uint32_t thread_counts[4] = {1u, 2u, 4u, 8u};
    double times[4] = {0};
    double throughputs[4] = {0};
    double speedups[4] = {0};

    for (int t = 0; t < 4; ++t) {
        uint32_t nt = thread_counts[t];
        sh->barrier_count  = 0u;
        sh->barrier_target = nt;
        sh->bench_iters    = TOTAL_CALLS / nt;

        HANDLE bh[8];
        uint32_t btid[8];
        double t0 = now_sec();
        for (uint32_t i = 0; i < nt; ++i) {
            skyrecom_ghandle_t h = skyrecom_create_thread(0, 0x00710200u, i, 0, &btid[i]);
            assert(h != 0u);
            bh[i] = (HANDLE)(uintptr_t)h;
        }
        assert(skyrecom_wait_for_multiple_objects(nt, bh, TRUE, 60000u) == WAIT_OBJECT_0);
        double dt = now_sec() - t0;
        for (uint32_t i = 0; i < nt; ++i) assert(skyrecom_sync_close_handle(bh[i]) == TRUE);

        times[t] = dt;
        throughputs[t] = (double)TOTAL_CALLS / (dt > 1e-6 ? dt : 1e-6);
        speedups[t] = times[0] / (dt > 1e-6 ? dt : 1e-6);
        printf("   [BENCH] %u thread(s): %.4fs | %.2f M guest calls/s | speedup %.2fx\n",
               nt, dt, throughputs[t] / 1e6, speedups[t]);
    }
    /* Real multicore speedup check on multi-core host: 2+ threads MUST be faster than 1 thread */
    assert(speedups[1] > 1.25 || speedups[2] > 1.50);
    printf("6. [PASS] Real multicore host scaling demonstrated (4T speedup = %.2fx, 8T speedup = %.2fx).\n",
           speedups[2], speedups[3]);

    /* Write structured benchmark JSON for Guardian Multicore Gate */
    FILE* jf = fopen("project/audit/runtime/multicore_benchmark.json", "w");
    if (jf) {
        fprintf(jf,
                "{\n"
                "  \"classification\": \"PARALLEL_EXECUTION_VALIDATED_HOST\",\n"
                "  \"note\": \"Host multicore parallelism validated; physical Android ARM64 scaling remains NOT_TESTED until device testing is authorized.\",\n"
                "  \"serialized\": false,\n"
                "  \"cpu_context_bytes\": %zu,\n"
                "  \"peak_simultaneous_guest_threads\": %u,\n"
                "  \"isolation_errors\": %u,\n"
                "  \"mp_litmus_errors\": %u,\n"
                "  \"sb_dekker_violations\": %u,\n"
                "  \"total_guest_calls\": %u,\n"
                "  \"scaling\": [\n"
                "    {\"threads\": 1, \"wall_sec\": %.6f, \"calls_per_sec\": %.1f, \"speedup\": %.3f},\n"
                "    {\"threads\": 2, \"wall_sec\": %.6f, \"calls_per_sec\": %.1f, \"speedup\": %.3f},\n"
                "    {\"threads\": 4, \"wall_sec\": %.6f, \"calls_per_sec\": %.1f, \"speedup\": %.3f},\n"
                "    {\"threads\": 8, \"wall_sec\": %.6f, \"calls_per_sec\": %.1f, \"speedup\": %.3f}\n"
                "  ]\n"
                "}\n",
                sizeof(SKYRECOM_CPU_CONTEXT), sh->max_concurrent_in_guest,
                sh->isolation_errors, sh->mp_errors, sh->sb_violations, TOTAL_CALLS,
                times[0], throughputs[0], speedups[0],
                times[1], throughputs[1], speedups[1],
                times[2], throughputs[2], speedups[2],
                times[3], throughputs[3], speedups[3]);
        fclose(jf);
    }

    skyrecom_destroy_thread_teb(main_teb);
    skyrecom_dispatcher_cleanup();
    skyrecom_sync_cleanup();
    skyrecom_tls_system_cleanup();
    skyrecom_memory_cleanup();
    printf("=== MISSION GUARDIAN G05 REAL MULTICORE TEST PASSED! ===\n");
    return 0;
}
