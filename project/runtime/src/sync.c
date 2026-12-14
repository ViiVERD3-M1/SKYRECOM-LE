#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "skyrecom/sync.h"
#include "skyrecom/tls.h"
#include "skyrecom/memory.h"
#include "skyrecom/dispatcher.h"
#include "skyrecom/are.h"
#include "skyrecom/cpu_context.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#include <errno.h>
#include <sched.h>
#include <dirent.h>
#include <ctype.h>
#include <sys/syscall.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#if defined(__linux__)
#include <linux/futex.h>
#endif
#endif

extern void (*recomp_yield_hook)(void);

/* ============================================================================
 * Portable Mutex + Condvar Abstraction (identical semantics on Android & Win32)
 * Used STRICTLY for shared OS tables and individual sync primitives.
 * ZERO global execution lock (s_cpu_lock removed in Mission GUARDIAN G05!).
 * ============================================================================ */
#if defined(_WIN32)
typedef CRITICAL_SECTION   os_mutex_t;
typedef CONDITION_VARIABLE os_cond_t;
static inline void os_mutex_init(os_mutex_t* m)   { InitializeCriticalSection(m); }
static inline void os_mutex_destroy(os_mutex_t* m){ DeleteCriticalSection(m); }
static inline void os_mutex_lock(os_mutex_t* m)   { EnterCriticalSection(m); }
static inline void os_mutex_unlock(os_mutex_t* m) { LeaveCriticalSection(m); }
static inline void os_cond_init(os_cond_t* c)     { InitializeConditionVariable(c); }
static inline void os_cond_destroy(os_cond_t* c)  { (void)c; }
static inline void os_cond_signal(os_cond_t* c)   { WakeConditionVariable(c); }
static inline void os_cond_broadcast(os_cond_t* c){ WakeAllConditionVariable(c); }
static inline void os_yield(void)                 { SwitchToThread(); }
static inline uint64_t os_now_ms(void)            { return (uint64_t)GetTickCount64(); }
static int os_cond_timedwait_ms(os_cond_t* c, os_mutex_t* m, DWORD ms) {
    if (SleepConditionVariableCS(c, m, ms)) return 0;
    return (GetLastError() == ERROR_TIMEOUT) ? 1 : -1;
}
#else
typedef pthread_mutex_t os_mutex_t;
typedef pthread_cond_t  os_cond_t;
static inline void os_mutex_init(os_mutex_t* m)   { pthread_mutex_init(m, NULL); }
static inline void os_mutex_destroy(os_mutex_t* m){ pthread_mutex_destroy(m); }
static inline void os_mutex_lock(os_mutex_t* m)   { pthread_mutex_lock(m); }
static inline void os_mutex_unlock(os_mutex_t* m) { pthread_mutex_unlock(m); }
static inline void os_cond_init(os_cond_t* c)     { pthread_cond_init(c, NULL); }
static inline void os_cond_destroy(os_cond_t* c)  { pthread_cond_destroy(c); }
static inline void os_cond_signal(os_cond_t* c)   { pthread_cond_signal(c); }
static inline void os_cond_broadcast(os_cond_t* c){ pthread_cond_broadcast(c); }
static inline void os_yield(void)                 { sched_yield(); }
static inline uint64_t os_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL);
}
static int os_cond_timedwait_ms(os_cond_t* c, os_mutex_t* m, DWORD ms) {
    if (ms == INFINITE) {
        return pthread_cond_wait(c, m) == 0 ? 0 : -1;
    }
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec  += ms / 1000u;
    ts.tv_nsec += (long)(ms % 1000u) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec += 1;
        ts.tv_nsec -= 1000000000L;
    }
    int rc = pthread_cond_timedwait(c, m, &ts);
    if (rc == 0) return 0;
    if (rc == ETIMEDOUT) return 1;
    return -1;
}
#endif

void skyrecom_cpu_yield(void) {
    os_yield();
}

/* ============================================================================
 * Unified Sync & Thread Object Table
 * ============================================================================ */
typedef enum {
    OBJ_TYPE_FREE = 0,
    OBJ_TYPE_EVENT,
    OBJ_TYPE_MUTEX,
    OBJ_TYPE_SEMAPHORE,
    OBJ_TYPE_THREAD
} sync_obj_type_t;

typedef struct {
    sync_obj_type_t type;
    uint32_t        generation;
    int             in_use;
    os_mutex_t      mutex;
    os_cond_t       cond;
    union {
        struct {
            BOOL manual_reset;
            BOOL state;
        } event;
        struct {
            uint32_t owner_tid; /* 32-bit guest TID (never truncated pthread_t) */
            int      count;
        } mtx;
        struct {
            LONG count;
            LONG max_count;
        } sem;
        struct {
            uint32_t               guest_tid;
            skyrecom_gva_t         start_va;
            recomp_func_t          start_fn;
            uint32_t               param;
            uint32_t               stack_size;
            uint32_t               exit_code;
            int                    suspended;
            int                    exited;
            int                    handle_closed;
            int                    thread_done;
            skyrecom_thread_role_t role_hint;
            int                    priority_hint;
            int                    os_tid;
#if defined(_WIN32)
            HANDLE                 os_thread;
#else
            pthread_t              os_thread;
#endif
        } thr;
    } u;
} sync_object_t;

#define MAX_SYNC_HANDLES 2048
static sync_object_t s_objs[MAX_SYNC_HANDLES];
static os_mutex_t    s_table_mutex;
static os_mutex_t    s_waitany_mutex;
static os_cond_t     s_waitany_cond;
static volatile int      s_waitany_waiters = 0;
static volatile uint32_t s_waitany_seq     = 0u;
#if defined(_WIN32)
static INIT_ONCE s_table_once = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK init_table_once_cb(PINIT_ONCE o, PVOID p, PVOID* c) {
    (void)o; (void)p; (void)c;
    os_mutex_init(&s_table_mutex);
    os_mutex_init(&s_waitany_mutex);
    os_cond_init(&s_waitany_cond);
    for (uint32_t i = 1; i < MAX_SYNC_HANDLES; ++i) {
        if (s_objs[i].generation == 0u) s_objs[i].generation = 1u;
    }
    return TRUE;
}
static inline void ensure_sync_locks(void) {
    InitOnceExecuteOnce(&s_table_once, init_table_once_cb, NULL, NULL);
}
#else
static pthread_once_t s_table_once = PTHREAD_ONCE_INIT;
static void init_table_once_cb(void) {
    os_mutex_init(&s_table_mutex);
    os_mutex_init(&s_waitany_mutex);
    os_cond_init(&s_waitany_cond);
    for (uint32_t i = 1; i < MAX_SYNC_HANDLES; ++i) {
        if (s_objs[i].generation == 0u) s_objs[i].generation = 1u;
    }
}
static inline void ensure_sync_locks(void) {
    pthread_once(&s_table_once, init_table_once_cb);
}
#endif

static volatile int s_sync_shutting_down = 0;
static volatile int s_active_worker_threads = 0;

/* WaitForMultipleObjects(bWaitAll=FALSE) event-driven wakeup (eliminates 1ms busy-polling!) */
static inline void notify_waitany(void) {
    if (__builtin_expect(__atomic_load_n(&s_waitany_waiters, __ATOMIC_ACQUIRE) > 0, 0)) {
        os_mutex_lock(&s_waitany_mutex);
        __atomic_fetch_add(&s_waitany_seq, 1u, __ATOMIC_RELEASE);
        os_cond_broadcast(&s_waitany_cond);
        os_mutex_unlock(&s_waitany_mutex);
    }
}

/* ============================================================================
 * Heterogeneous ARM64 Selective Thread Affinity (OPT-04-EXP Stage 01)
 *   - SkyrimMain (Prime): exclusively pinned to Prime core(s) (cpu7)
 *   - malvyr-cs/submit/queue (Render): Big non-Prime cores (cpu4..6)
 *   - malvyr-shader / audio / IO: LITTLE cores (cpu0..3)
 *   - Auxiliary heavy workers: cpu0..6 (strictly off Prime cpu7)
 * ============================================================================ */
#if !defined(_WIN32)
static int      s_topo_inited         = 0;
static uint32_t s_mask_all            = 0u;
static uint32_t s_mask_prime          = 0u; /* Prime core(s) with max cpuinfo_max_freq (cpu7) */
static uint32_t s_mask_main           = 0u; /* Dedicated Main core (Prime on 1+3+4 SoCs, auto-promotes to Prime+1Big if OS resets 1-core mask) */
static uint32_t s_mask_main_fallback  = 0u; /* 2-core Prime+1Big fallback (cpu6..7) when OEM/HyperOS resets 1-core Prime mask to 0-7 */
static uint32_t s_mask_big            = 0u; /* Performance + Prime cores (cpu4..7) */
static uint32_t s_mask_big_no_prime   = 0u; /* Big cores excluding Prime (cpu4..6) */
static uint32_t s_mask_little         = 0u; /* Efficiency cores (cpu0..3) */
static uint32_t s_mask_workers        = 0u; /* Big non-Prime workers (cpu4..6, narrows to cpu4..5 if Main promotes to cpu6..7) */
static uint32_t s_mask_workers_narrow = 0u; /* Non-overlapping Big worker cluster when Main uses 2-core fallback */
static int      s_main_mask_applied   = 0;
static int      s_main_prio_set       = 0;

static void detect_cpu_topology_once(void) {
    if (__atomic_load_n(&s_topo_inited, __ATOMIC_ACQUIRE)) return;
    long ncpu = sysconf(_SC_NPROCESSORS_CONF);
    if (ncpu < 1) ncpu = 1;
    if (ncpu > 32) ncpu = 32;

    uint32_t freqs[32] = {0};
    uint32_t min_f = 0xFFFFFFFFu, max_f = 0u;
    int valid_freqs = 0;
    for (int i = 0; i < (int)ncpu; ++i) {
        s_mask_all |= (1u << (unsigned)i);
        char p[96];
        snprintf(p, sizeof(p), "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", i);
        FILE* f = fopen(p, "r");
        if (f) {
            unsigned long v = 0;
            if (fscanf(f, "%lu", &v) == 1 && v > 0) {
                freqs[i] = (uint32_t)v;
                if (freqs[i] < min_f) min_f = freqs[i];
                if (freqs[i] > max_f) max_f = freqs[i];
                valid_freqs++;
            }
            fclose(f);
        }
    }

    if (valid_freqs >= 4 && max_f > min_f) {
        uint32_t thresh = min_f + (max_f - min_f) / 3u;
        int big_cnt = 0;
        for (int i = 0; i < (int)ncpu; ++i) {
            if (freqs[i] > thresh) {
                s_mask_big |= (1u << (unsigned)i);
                big_cnt++;
            } else {
                s_mask_little |= (1u << (unsigned)i);
            }
            if (freqs[i] == max_f) s_mask_prime |= (1u << (unsigned)i);
        }
        /* Universal SoC Topology Classification (G72/A73 -> G99/A76 -> D8300/A715 -> D8400/D9500 All-Big):
         * 1. 6+2 SoCs (Helio G99 / SD6xx-7xx: big_cnt <= 2):
         *    Allow Render & Workers across all cores so EAS balances cleanly without starving on 2 Big cores.
         * 2. 4+3+1 / 1+3+4 SoCs (Dimensity 8300 / SD8 Gen1-3 / Dimensity 9500 where big_cnt >= 3 and a
         *    distinct Prime core exists: big_no_prime != 0):
         *    - Main: s_mask_big (e.g. cpu4..7, naturally favors Prime cpu7 with thermal spill to cpu4..6)
         *    - Render (MalvyrCS) & Skyrim BSJobThread Workers: s_mask_big_no_prime (cpu4..6)
         *      * Eliminates 40k-50k/min nonvoluntary preemptions against Main on Prime cpu7.
         *      * Eliminates Workers migrating onto slow 2.2 GHz Little cores (cpu0..3) where they
         *        stall Main's frame barrier and burn 2x longer wall-time / heat!
         *    - Audio / IO / M9Async: s_mask_little (cpu0..3), completely isolated from game threads.
         * 3. Symmetric 4+4 Big+Little SoCs (big_cnt >= 3, all big cores same max_f -> big_no_prime == 0):
         *    Keep Render & Workers on s_mask_big so workers stay fast on Big cores without hitting Little. */
        if (big_cnt <= 2) {
            s_mask_main           = s_mask_big;
            s_mask_main_fallback  = s_mask_big;
            s_mask_big_no_prime   = s_mask_all;
            s_mask_workers        = s_mask_all;
            s_mask_workers_narrow = s_mask_all;
        } else {
            uint32_t non_prime_big = s_mask_big & ~s_mask_prime;
            int non_prime_big_cnt = 0;
            for (uint32_t m = non_prime_big; m; m &= (m - 1u)) non_prime_big_cnt++;
            s_mask_big_no_prime = (non_prime_big != 0u) ? non_prime_big : s_mask_big;
            s_mask_workers      = s_mask_big_no_prime;
            /* On Prime+Big+Little / Prime+Big SoCs (1+3+4, 1+2+3+2, 2+6: distinct Prime + >=2 non-Prime Big cores):
             * dedicate Prime exclusively to SkyrimMain (0 forced preemptions, private L2, independent DVFS domain)
             * while MalvyrCS + heavy SkyrimWorkers run 1:1 on the non-Prime Big cluster (cpu4..6).
             * If an OEM kernel/HyperOS/ADPF overrides a 1-core Prime mask back to 0-7, auto-promote Main to
             * 2-core Prime+1Big (cpu6..7) and narrow Workers to cpu4..5 so Main NEVER leaks onto Little cores.
             * On 6+2 (big_cnt<=2) and symmetric 4+4/All-Big (non_prime_big==0), keep full Big mask safely. */
            if (non_prime_big_cnt >= 2 && s_mask_prime != 0u) {
                uint32_t highest_np = 0u;
                for (int i = (int)ncpu - 1; i >= 0; --i) {
                    if (non_prime_big & (1u << (unsigned)i)) {
                        highest_np = (1u << (unsigned)i);
                        break;
                    }
                }
                s_mask_main           = s_mask_prime;
                s_mask_main_fallback  = (highest_np != 0u) ? (s_mask_prime | highest_np) : s_mask_big;
                s_mask_workers_narrow = (non_prime_big & ~highest_np);
                if (s_mask_workers_narrow == 0u) s_mask_workers_narrow = s_mask_big_no_prime;
            } else {
                s_mask_main           = s_mask_big;
                s_mask_main_fallback  = s_mask_big;
                s_mask_workers_narrow = s_mask_workers;
            }
        }
    } else if (ncpu == 8) {
        s_mask_little         = 0x0Fu;
        s_mask_big            = 0xF0u;
        s_mask_prime          = 0xF0u;
        s_mask_main           = 0xF0u;
        s_mask_main_fallback  = 0xF0u;
        s_mask_big_no_prime   = 0xF0u;
        s_mask_workers        = 0xFFu;
        s_mask_workers_narrow = 0xFFu;
    } else {
        s_mask_big            = s_mask_all;
        s_mask_little         = s_mask_all;
        s_mask_prime          = s_mask_all;
        s_mask_main           = s_mask_all;
        s_mask_main_fallback  = s_mask_all;
        s_mask_big_no_prime   = s_mask_all;
        s_mask_workers        = s_mask_all;
        s_mask_workers_narrow = s_mask_all;
    }
    if (s_mask_big == 0u) s_mask_big = s_mask_all;
    if (s_mask_little == 0u) s_mask_little = s_mask_all;
    if (s_mask_prime == 0u) s_mask_prime = s_mask_big;
    if (s_mask_main == 0u) s_mask_main = s_mask_big;
    if (s_mask_main_fallback == 0u) s_mask_main_fallback = s_mask_main;
    if (s_mask_big_no_prime == 0u) s_mask_big_no_prime = s_mask_big;
    if (s_mask_workers == 0u) s_mask_workers = s_mask_all;
    if (s_mask_workers_narrow == 0u) s_mask_workers_narrow = s_mask_workers;
    __atomic_store_n(&s_topo_inited, 1, __ATOMIC_RELEASE);
}

static int apply_cpu_mask_tid(int os_tid, uint32_t mask) {
    if (mask == 0u) return -1;
    cpu_set_t set;
    CPU_ZERO(&set);
    for (int i = 0; i < 32; ++i) {
        if (mask & (1u << (unsigned)i)) CPU_SET(i, &set);
    }
    return sched_setaffinity((pid_t)os_tid, sizeof(set), &set);
}

static uint32_t get_cpu_mask_tid(int os_tid) {
    cpu_set_t set;
    CPU_ZERO(&set);
    if (sched_getaffinity((pid_t)os_tid, sizeof(set), &set) != 0) return 0u;
    uint32_t m = 0u;
    for (int i = 0; i < 32; ++i) {
        if (CPU_ISSET(i, &set)) m |= (1u << (unsigned)i);
    }
    return m;
}

static int ascii_contains_ci(const char* hay, const char* needle) {
    if (!hay || !needle || !*needle) return 0;
    size_t nlen = strlen(needle);
    for (const char* p = hay; *p; ++p) {
        size_t j = 0;
        while (j < nlen && p[j] && tolower((unsigned char)p[j]) == tolower((unsigned char)needle[j])) {
            j++;
        }
        if (j == nlen) return 1;
    }
    return 0;
}

int skyrecom_affinity_apply_tid(int os_tid, skyrecom_thread_role_t role) {
    detect_cpu_topology_once();
    uint32_t mask = __atomic_load_n(&s_mask_workers, __ATOMIC_ACQUIRE);
    switch (role) {
        case SKYRECOM_THREAD_ROLE_MAIN: {
            if (__atomic_exchange_n(&s_main_prio_set, 1, __ATOMIC_RELAXED) == 0) {
                /* Outrank MalvyrCS (-2) and Workers (0) on CFS/EAS without extra heat or RAM */
                (void)setpriority(PRIO_PROCESS, (id_t)(os_tid > 0 ? os_tid : 0), -4);
            }
            mask = __atomic_load_n(&s_mask_main, __ATOMIC_ACQUIRE);
            int is_single_prime = (mask != 0u && (mask & (mask - 1u)) == 0u && s_mask_main_fallback != mask);
            if (is_single_prime) {
                if (__atomic_load_n(&s_main_mask_applied, __ATOMIC_ACQUIRE)) {
                    uint32_t cur = get_cpu_mask_tid(os_tid);
                    if (cur != 0u && cur != mask) {
                        __atomic_store_n(&s_mask_main, s_mask_main_fallback, __ATOMIC_RELEASE);
                        __atomic_store_n(&s_mask_workers, s_mask_workers_narrow, __ATOMIC_RELEASE);
                        fprintf(stderr, "[SKYRECOM:AFFINITY] OS overrode 1-core prime mask 0x%X -> 0x%X; promoting Main=0x%X Workers=0x%X\n",
                                mask, cur, s_mask_main_fallback, s_mask_workers_narrow);
                        return apply_cpu_mask_tid(os_tid, s_mask_main_fallback);
                    }
                    return 0; /* Already cleanly pinned to single Prime core */
                }
                int rc = apply_cpu_mask_tid(os_tid, mask);
                __atomic_store_n(&s_main_mask_applied, 1, __ATOMIC_RELEASE);
                uint32_t after = get_cpu_mask_tid(os_tid);
                if (rc != 0 || (after != 0u && after != mask)) {
                    __atomic_store_n(&s_mask_main, s_mask_main_fallback, __ATOMIC_RELEASE);
                    __atomic_store_n(&s_mask_workers, s_mask_workers_narrow, __ATOMIC_RELEASE);
                    fprintf(stderr, "[SKYRECOM:AFFINITY] 1-core prime mask 0x%X rejected (rc=%d got=0x%X); promoting Main=0x%X Workers=0x%X\n",
                            mask, rc, after, s_mask_main_fallback, s_mask_workers_narrow);
                    rc = apply_cpu_mask_tid(os_tid, s_mask_main_fallback);
                }
                return rc;
            }
            int rc = apply_cpu_mask_tid(os_tid, mask);
            if (rc != 0 && mask != s_mask_big) {
                __atomic_store_n(&s_mask_main, s_mask_big, __ATOMIC_RELEASE);
                rc = apply_cpu_mask_tid(os_tid, s_mask_big);
            }
            return rc;
        }
        case SKYRECOM_THREAD_ROLE_RENDER:
            mask = s_mask_big_no_prime;
            break;
        case SKYRECOM_THREAD_ROLE_AUDIO:
        case SKYRECOM_THREAD_ROLE_IO:
            (void)setpriority(PRIO_PROCESS, (id_t)(os_tid > 0 ? os_tid : 0), 4);
            mask = s_mask_little;
            break;
        case SKYRECOM_THREAD_ROLE_WORKER:
        default:
            mask = __atomic_load_n(&s_mask_workers, __ATOMIC_ACQUIRE);
            break;
    }
    return apply_cpu_mask_tid(os_tid, mask);
}

int skyrecom_affinity_apply_current(skyrecom_thread_role_t role) {
    return skyrecom_affinity_apply_tid(0, role);
}

void skyrecom_affinity_rebalance_process_threads(int main_guest_os_tid) {
    detect_cpu_topology_once();
    if (main_guest_os_tid > 0) {
        skyrecom_affinity_apply_tid(main_guest_os_tid, SKYRECOM_THREAD_ROLE_MAIN);
    }
    uint32_t workers_mask = __atomic_load_n(&s_mask_workers, __ATOMIC_ACQUIRE);
    DIR* d = opendir("/proc/self/task");
    if (!d) return;
    struct dirent* ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] < '0' || ent->d_name[0] > '9') continue;
        int tid = atoi(ent->d_name);
        if (tid <= 0 || tid == main_guest_os_tid) continue;
        char cpath[96];
        snprintf(cpath, sizeof(cpath), "/proc/self/task/%d/comm", tid);
        FILE* f = fopen(cpath, "r");
        if (!f) continue;
        char comm[64] = {0};
        if (fgets(comm, sizeof(comm), f)) {
            size_t len = strlen(comm);
            while (len > 0 && (comm[len - 1] == '\n' || comm[len - 1] == '\r')) comm[--len] = '\0';
            if (main_guest_os_tid <= 0 && (strcmp(comm, "SkyrimMain") == 0 || strcmp(comm, "Main") == 0)) {
                skyrecom_affinity_apply_tid(tid, SKYRECOM_THREAD_ROLE_MAIN);
            } else if (strcmp(comm, "MalvyrCS") == 0) {
                apply_cpu_mask_tid(tid, s_mask_big_no_prime);
            } else if (strncmp(comm, "SkyrimWorker", 12) == 0 ||
                       ascii_contains_ci(comm, "jobthread") ||
                       ascii_contains_ci(comm, "havok")) {
                apply_cpu_mask_tid(tid, workers_mask);
            } else if (strncmp(comm, "SDLAudio", 8) == 0 || strcmp(comm, "AudioTrack") == 0 ||
                       strcmp(comm, "M9Async") == 0 ||
                       strcmp(comm, "SDLThread") == 0 || strcmp(comm, "SkyrimStderr") == 0 ||
                       ascii_contains_ci(comm, "audio") || ascii_contains_ci(comm, "sound") ||
                       ascii_contains_ci(comm, "bsa") || ascii_contains_ci(comm, "save") ||
                       ascii_contains_ci(comm, "background") ||
                       strncmp(comm, "Binder", 6) == 0 || strncmp(comm, "HeapTask", 8) == 0 ||
                       strncmp(comm, "Finalizer", 9) == 0 || strncmp(comm, "Jit ", 4) == 0 ||
                       strncmp(comm, "Profile", 7) == 0) {
                apply_cpu_mask_tid(tid, s_mask_little);
            } else {
                /* Keep miscellaneous OS/driver threads off Prime core (cpu7) without crowding Big cluster */
                uint32_t non_prime_all = s_mask_all & ~s_mask_prime;
                apply_cpu_mask_tid(tid, non_prime_all ? non_prime_all : s_mask_all);
            }
        }
        fclose(f);
    }
    closedir(d);
}
#else
int skyrecom_affinity_apply_tid(int os_tid, skyrecom_thread_role_t role) {
    (void)os_tid; (void)role; return 0;
}
int skyrecom_affinity_apply_current(skyrecom_thread_role_t role) {
    (void)role; return 0;
}
void skyrecom_affinity_rebalance_process_threads(int main_guest_os_tid) {
    (void)main_guest_os_tid;
}
#endif

void skyrecom_sync_on_thread_named(uint32_t guest_tid, const char* name) {
    if (!name || !*name) return;
#if !defined(_WIN32)
    uint32_t cur_tid = skyrecom_cpu_ctx()->guest_tid;
    if (cur_tid == 0u) cur_tid = skyrecom_get_current_tid();
    int is_audio_or_io = ascii_contains_ci(name, "audio") || ascii_contains_ci(name, "sound") ||
                         ascii_contains_ci(name, "bsa") || ascii_contains_ci(name, "file") ||
                         ascii_contains_ci(name, "save") || ascii_contains_ci(name, "background");
    if (guest_tid == 0xFFFFFFFFu || guest_tid == cur_tid) {
        char short_name[16];
        snprintf(short_name, sizeof(short_name), "%.15s", name);
        prctl(PR_SET_NAME, short_name, 0, 0, 0);
        if (is_audio_or_io) {
            skyrecom_affinity_apply_current(SKYRECOM_THREAD_ROLE_AUDIO);
        }
        return;
    }
    ensure_sync_locks();
    os_mutex_lock(&s_table_mutex);
    int target_os_tid = 0;
    for (uint32_t i = 1; i < MAX_SYNC_HANDLES; ++i) {
        if (s_objs[i].in_use && s_objs[i].type == OBJ_TYPE_THREAD && s_objs[i].u.thr.guest_tid == guest_tid) {
            if (is_audio_or_io) {
                s_objs[i].u.thr.role_hint = SKYRECOM_THREAD_ROLE_AUDIO;
                target_os_tid = s_objs[i].u.thr.os_tid;
            }
            break;
        }
    }
    os_mutex_unlock(&s_table_mutex);
    if (target_os_tid > 0 && is_audio_or_io) {
        skyrecom_affinity_apply_tid(target_os_tid, SKYRECOM_THREAD_ROLE_AUDIO);
    }
#else
    (void)guest_tid;
#endif
}

int skyrecom_sync_is_shutting_down(void) {
    return __atomic_load_n(&s_sync_shutting_down, __ATOMIC_ACQUIRE) ? 1 : 0;
}

int skyrecom_sync_active_workers(void) {
    return __atomic_load_n(&s_active_worker_threads, __ATOMIC_ACQUIRE);
}

void skyrecom_sync_request_shutdown(DWORD wait_ms) {
    __atomic_store_n(&s_sync_shutting_down, 1, __ATOMIC_SEQ_CST);
    ensure_sync_locks();
    os_mutex_lock(&s_table_mutex);
    for (uint32_t i = 1; i < MAX_SYNC_HANDLES; ++i) {
        if (s_objs[i].in_use) {
            if (s_objs[i].type == OBJ_TYPE_THREAD) {
                s_objs[i].u.thr.suspended = 0;
            }
            os_cond_broadcast(&s_objs[i].cond);
        }
    }
    os_mutex_unlock(&s_table_mutex);
    notify_waitany();
    uint64_t deadline = os_now_ms() + (uint64_t)wait_ms;
    while (__atomic_load_n(&s_active_worker_threads, __ATOMIC_ACQUIRE) > 0 && os_now_ms() < deadline) {
#if defined(_WIN32)
        Sleep(2);
#else
        usleep(2000);
#endif
    }
}

static uint8_t s_obj_locks_inited[MAX_SYNC_HANDLES];

static void reset_obj_payload_keep_locks(sync_object_t* obj, uint32_t idx, uint32_t gen) {
    if (!s_obj_locks_inited[idx]) {
        memset(obj, 0, sizeof(*obj));
        os_mutex_init(&obj->mutex);
        os_cond_init(&obj->cond);
        s_obj_locks_inited[idx] = 1u;
    } else {
        /* Never destroy/memset live pthread_mutex_t/pthread_cond_t on Android Bionic FORTIFY:
         * prevents 'pthread_mutex_lock called on a destroyed mutex' if a closing handle races. */
        os_mutex_lock(&obj->mutex);
        obj->in_use = 0;
        obj->type = OBJ_TYPE_FREE;
        memset(&obj->u, 0, sizeof(obj->u));
        os_cond_broadcast(&obj->cond);
        os_mutex_unlock(&obj->mutex);
    }
    obj->generation = gen;
}

int skyrecom_sync_init(void) {
    __atomic_store_n(&s_sync_shutting_down, 0, __ATOMIC_SEQ_CST);
    __atomic_store_n(&s_active_worker_threads, 0, __ATOMIC_SEQ_CST);
    ensure_sync_locks();
    os_mutex_lock(&s_table_mutex);
    for (uint32_t i = 1; i < MAX_SYNC_HANDLES; ++i) {
        reset_obj_payload_keep_locks(&s_objs[i], i, 1u);
    }
    os_mutex_unlock(&s_table_mutex);
    /* No cooperative lock handover needed under real multicore preemptive OS threads */
    recomp_yield_hook = NULL;
    return 0;
}

void skyrecom_sync_cleanup(void) {
    skyrecom_sync_request_shutdown(500u);
    if (__atomic_load_n(&s_active_worker_threads, __ATOMIC_ACQUIRE) > 0) {
        fprintf(stderr, "[SKYRECOM:SYNC] Warning: %d worker(s) still unwinding; skipping destructive mutex wipe\n",
                __atomic_load_n(&s_active_worker_threads, __ATOMIC_RELAXED));
        return;
    }
    ensure_sync_locks();
    os_mutex_lock(&s_table_mutex);
    for (uint32_t i = 1; i < MAX_SYNC_HANDLES; ++i) {
        if (s_objs[i].in_use) {
            uint32_t next_gen = (s_objs[i].generation + 1u) & 0xFFFu;
            if (next_gen == 0u) next_gen = 1u;
            reset_obj_payload_keep_locks(&s_objs[i], i, next_gen);
        }
    }
    os_mutex_unlock(&s_table_mutex);
}

static uint32_t make_tagged_handle(sync_obj_type_t type, uint32_t idx, uint32_t gen) {
    uint32_t tag = (type == OBJ_TYPE_THREAD) ? SKYRECOM_HANDLE_TAG_THREAD : SKYRECOM_HANDLE_TAG_SYNC;
    return tag | ((gen & 0xFFFu) << 12) | (idx & 0xFFFu);
}

static sync_object_t* alloc_obj_slot(sync_obj_type_t type, uint32_t* out_handle) {
    ensure_sync_locks();
    os_mutex_lock(&s_table_mutex);
    for (uint32_t i = 1; i < MAX_SYNC_HANDLES; ++i) {
        if (!s_objs[i].in_use) {
            uint32_t gen = s_objs[i].generation;
            if (gen == 0u || gen > 0xFFFu) gen = 1u;
            reset_obj_payload_keep_locks(&s_objs[i], i, gen);
            s_objs[i].type = type;
            s_objs[i].in_use = 1;
            *out_handle = make_tagged_handle(type, i, gen);
            os_mutex_unlock(&s_table_mutex);
            return &s_objs[i];
        }
    }
    os_mutex_unlock(&s_table_mutex);
    *out_handle = 0u;
    return NULL;
}

static sync_object_t* resolve_obj(HANDLE h, sync_obj_type_t expected) {
    uint32_t raw = (uint32_t)(uintptr_t)h;
    uint32_t tag = raw & SKYRECOM_HANDLE_TAG_MASK;
    if (tag != SKYRECOM_HANDLE_TAG_SYNC && tag != SKYRECOM_HANDLE_TAG_THREAD) return NULL;
    uint32_t idx = raw & 0xFFFu;
    uint32_t gen = (raw >> 12) & 0xFFFu;
    if (idx == 0u || idx >= MAX_SYNC_HANDLES) return NULL;
    sync_object_t* obj = &s_objs[idx];
    if (!obj->in_use || obj->generation != gen) return NULL;
    if (expected != OBJ_TYPE_FREE && obj->type != expected) return NULL;
    return obj;
}

static void release_obj_slot_locked(sync_object_t* obj) {
    uint32_t next_gen = (obj->generation + 1u) & 0xFFFu;
    if (next_gen == 0u) next_gen = 1u;
    os_mutex_lock(&obj->mutex);
    obj->in_use = 0;
    obj->type = OBJ_TYPE_FREE;
    obj->generation = next_gen;
    os_cond_broadcast(&obj->cond);
    os_mutex_unlock(&obj->mutex);
}

/* ============================================================================
 * CRITICAL_SECTION (Exact 24-Byte x86 Win32 Guest Layout, Uses 32-bit Guest TID)
 * ============================================================================ */
_Static_assert(sizeof(WIN32_CRITICAL_SECTION) == 24, "WIN32_CRITICAL_SECTION must be exactly 24 bytes");

void skyrecom_init_critical_section(WIN32_CRITICAL_SECTION* lpCriticalSection) {
    skyrecom_init_critical_section_and_spin_count(lpCriticalSection, 0);
}

void skyrecom_init_critical_section_and_spin_count(WIN32_CRITICAL_SECTION* lpCriticalSection, DWORD dwSpinCount) {
    if (!lpCriticalSection) return;
    lpCriticalSection->DebugInfo      = 0u;
    lpCriticalSection->LockCount      = -1;
    lpCriticalSection->RecursionCount = 0;
    lpCriticalSection->OwningThread   = 0u;
    lpCriticalSection->LockSemaphore  = 0u;
    lpCriticalSection->SpinCount      = dwSpinCount;
}

void skyrecom_delete_critical_section(WIN32_CRITICAL_SECTION* lpCriticalSection) {
    if (!lpCriticalSection) return;
    lpCriticalSection->LockCount      = -1;
    lpCriticalSection->RecursionCount = 0;
    lpCriticalSection->OwningThread   = 0u;
}

static inline uint32_t sync_fast_tid(void) {
    uint32_t tid = skyrecom_cpu_ctx()->guest_tid;
    return __builtin_expect(tid != 0u, 1) ? tid : skyrecom_get_current_tid();
}

static inline void cpu_spin_pause(void) {
#if defined(__aarch64__)
    __asm__ __volatile__("yield" ::: "memory");
#elif defined(__x86_64__) || defined(_M_X64) || defined(__i386__)
    __asm__ __volatile__("pause" ::: "memory");
#endif
}

#if defined(__linux__)
static inline void cs_futex_wait(uint32_t* addr, uint32_t expected) {
    /* 20ms safety ceiling ensures clean shutdown wakeup while yielding 0% CPU & 0 IRQs on normal contention */
    struct timespec ts = { 0, 20000000L };
    syscall(SYS_futex, addr, FUTEX_WAIT_PRIVATE, expected, &ts, NULL, 0);
}
static inline void cs_futex_wake_one(uint32_t* addr) {
    syscall(SYS_futex, addr, FUTEX_WAKE_PRIVATE, 1, NULL, NULL, 0);
}
#endif

void skyrecom_enter_critical_section(WIN32_CRITICAL_SECTION* lpCriticalSection) {
    if (__builtin_expect(!lpCriticalSection, 0)) return;
    uint32_t tid = sync_fast_tid();
    uint32_t cur = __atomic_load_n(&lpCriticalSection->OwningThread, __ATOMIC_RELAXED);
    if (__builtin_expect(cur == tid, 0)) {
        lpCriticalSection->RecursionCount++;
        __atomic_store_n(&lpCriticalSection->LockCount, lpCriticalSection->LockCount + 1, __ATOMIC_RELAXED);
        return;
    }

    uint32_t expected = 0u;
    if (__builtin_expect(!__atomic_compare_exchange_n(&lpCriticalSection->OwningThread, &expected, tid,
                                                      0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED), 0)) {
        uint32_t spins = 0u;
        uint32_t max_spins = lpCriticalSection->SpinCount ? lpCriticalSection->SpinCount : 64u;
        if (max_spins > 128u) max_spins = 128u;
        for (;;) {
            uint32_t owner = __atomic_load_n(&lpCriticalSection->OwningThread, __ATOMIC_RELAXED);
            if (owner == 0u) {
                expected = 0u;
                if (__atomic_compare_exchange_n(&lpCriticalSection->OwningThread, &expected, tid,
                                                0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
                    break;
                }
                continue;
            }
            if (++spins <= max_spins) {
                cpu_spin_pause();
            } else {
#if defined(__linux__)
                /* Onda 5 Thermal Fix: Real Linux futex sleep instead of infinite sched_yield() loop!
                 * Eliminates 110%sys kernel spin-burn while keeping exact 24B Win32 layout & OwningThread TID.
                 * Dekker SEQ_CST pair with LeaveCriticalSection guarantees zero lost wakeups. */
                __atomic_fetch_add(&lpCriticalSection->LockSemaphore, 1u, __ATOMIC_SEQ_CST);
                owner = __atomic_load_n(&lpCriticalSection->OwningThread, __ATOMIC_SEQ_CST);
                if (owner != 0u) {
                    cs_futex_wait(&lpCriticalSection->OwningThread, owner);
                }
                __atomic_fetch_sub(&lpCriticalSection->LockSemaphore, 1u, __ATOMIC_RELAXED);
                spins = 0u;
#else
                os_yield();
#endif
            }
        }
    }

    lpCriticalSection->RecursionCount = 1;
    __atomic_store_n(&lpCriticalSection->LockCount, lpCriticalSection->LockCount + 1, __ATOMIC_RELAXED);
}

void skyrecom_leave_critical_section(WIN32_CRITICAL_SECTION* lpCriticalSection) {
    if (__builtin_expect(!lpCriticalSection, 0)) return;
    uint32_t tid = sync_fast_tid();
    if (__builtin_expect(__atomic_load_n(&lpCriticalSection->OwningThread, __ATOMIC_RELAXED) != tid, 0)) return;

    __atomic_store_n(&lpCriticalSection->LockCount, lpCriticalSection->LockCount - 1, __ATOMIC_RELAXED);
    if (--lpCriticalSection->RecursionCount == 0) {
#if defined(__linux__)
        __atomic_store_n(&lpCriticalSection->OwningThread, 0u, __ATOMIC_SEQ_CST);
        if (__builtin_expect(__atomic_load_n(&lpCriticalSection->LockSemaphore, __ATOMIC_SEQ_CST) != 0u, 0)) {
            cs_futex_wake_one(&lpCriticalSection->OwningThread);
        }
#else
        __atomic_store_n(&lpCriticalSection->OwningThread, 0u, __ATOMIC_RELEASE);
#endif
    }
}

BOOL skyrecom_try_enter_critical_section(WIN32_CRITICAL_SECTION* lpCriticalSection) {
    if (__builtin_expect(!lpCriticalSection, 0)) return FALSE;
    uint32_t tid = sync_fast_tid();
    uint32_t cur = __atomic_load_n(&lpCriticalSection->OwningThread, __ATOMIC_RELAXED);
    if (__builtin_expect(cur == tid, 0)) {
        lpCriticalSection->RecursionCount++;
        __atomic_store_n(&lpCriticalSection->LockCount, lpCriticalSection->LockCount + 1, __ATOMIC_RELAXED);
        return TRUE;
    }

    uint32_t expected = 0u;
    if (__atomic_compare_exchange_n(&lpCriticalSection->OwningThread, &expected, tid,
                                    0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
        lpCriticalSection->RecursionCount = 1;
        __atomic_store_n(&lpCriticalSection->LockCount, lpCriticalSection->LockCount + 1, __ATOMIC_RELAXED);
        return TRUE;
    }
    return FALSE;
}

/* ============================================================================
 * Real Multicore Guest Threads (ZERO global s_cpu_lock! Isolated CPU Context!)
 * ============================================================================ */
static _Thread_local jmp_buf  t_exit_thread_jmp;
static _Thread_local int      t_exit_thread_armed = 0;
static _Thread_local uint32_t t_exit_thread_code  = 0u;

static void execute_guest_thread_body(sync_object_t* obj) {
#if !defined(_WIN32)
    obj->u.thr.os_tid = (int)syscall(SYS_gettid);
    prctl(PR_SET_NAME, "SkyrimWorker", 0, 0, 0);
    /* Do NOT banish THREAD_PRIORITY_BELOW_NORMAL workers to A510 (Skyrim uses -1 for its main parallel Job workers!) */
    skyrecom_affinity_apply_current(obj->u.thr.role_hint);
#endif
    /* Wait if created with CREATE_SUSPENDED */
    os_mutex_lock(&obj->mutex);
    while (obj->u.thr.suspended) {
        os_cond_timedwait_ms(&obj->cond, &obj->mutex, INFINITE);
    }
    os_mutex_unlock(&obj->mutex);

    /* Allocate 64-byte-aligned thread-private SKYRECOM_CPU_CONTEXT and bind BEFORE TEB init!
       This guarantees zero race on fs_base or any CPU register with main/sibling threads (G05 + G06.2). */
    SKYRECOM_CPU_CONTEXT worker_ctx;
    skyrecom_cpu_ctx_init(&worker_ctx, obj->u.thr.guest_tid, 0u, 0u);
    skyrecom_cpu_ctx_bind_current(&worker_ctx);

    /* Allocate dedicated guest stack (Win32 default 1 MiB for Havok/plugin workers) */
    uint32_t stk_sz = obj->u.thr.stack_size;
    if (stk_sz < 1048576u) stk_sz = 1048576u;
    stk_sz = (stk_sz + 0xFFFu) & ~0xFFFu;
    uint32_t stk_limit = skyrecom_virtual_alloc(0, stk_sz, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    uint32_t stk_base  = stk_limit ? (stk_limit + stk_sz) : 0u;

    /* Create isolated guest TEB + static PE TLS + dynamic TLS for THIS thread only */
    WIN32_TEB32* teb = skyrecom_create_thread_teb(obj->u.thr.guest_tid, stk_base, stk_limit);
    uint32_t exit_code = 0xFFFFFFFFu;

    if (stk_limit != 0u && teb != NULL && obj->u.thr.start_fn != NULL) {
        /* Prepare Win32 __stdcall LPTHREAD_START_ROUTINE stack frame:
           [esp + 0] = RECOMP_RETADDR (0xDEAD0000)
           [esp + 4] = lpParameter */
        uint32_t init_esp = (stk_base - 0x40u) & ~0xFu;
        uint32_t* sp_host = (uint32_t*)guest_to_host(init_esp);
        sp_host[0] = 0xDEAD0000u;
        sp_host[1] = obj->u.thr.param;

        SKYRECOM_CTX_SLOT_ESP(&worker_ctx) = init_esp;
        worker_ctx.r_ebp    = init_esp + 0x20u;
        worker_ctx.fs_base  = teb->Self;
        worker_ctx.teb_va   = teb->Self;
        worker_ctx.cur_func = obj->u.thr.start_va;
        worker_ctx.fpu_cw   = 0x037Fu;
        worker_ctx.mxcsr    = 0x1F80u;

        /* Execute guest callback truly in parallel on its own OS core — ZERO global lock! */
        t_exit_thread_armed = 1;
        t_exit_thread_code  = 0u;
        if (setjmp(t_exit_thread_jmp) == 0) {
            skyrecom_aot_invoke_pinned(obj->u.thr.start_fn);
            exit_code = SKYRECOM_CTX_SLOT_EAX(&worker_ctx);
        } else {
            exit_code = t_exit_thread_code;
        }
        t_exit_thread_armed = 0;
    }

    if (teb) skyrecom_destroy_thread_teb(teb);
    if (stk_limit) skyrecom_virtual_free(stk_limit, 0, MEM_RELEASE);
    skyrecom_cpu_ctx_bind_current(NULL);

    /* Publish exit code and wake any waiters (WaitForSingleObject / WaitForMultipleObjects) */
    os_mutex_lock(&obj->mutex);
    obj->u.thr.exit_code   = exit_code;
    obj->u.thr.exited      = 1;
    obj->u.thr.thread_done = 1;
    int should_free = obj->u.thr.handle_closed;
    os_cond_broadcast(&obj->cond);
    os_mutex_unlock(&obj->mutex);
    notify_waitany();

    if (should_free) {
        os_mutex_lock(&s_table_mutex);
        release_obj_slot_locked(obj);
        os_mutex_unlock(&s_table_mutex);
    }
    __atomic_sub_fetch(&s_active_worker_threads, 1, __ATOMIC_SEQ_CST);
}

#if defined(_WIN32)
static DWORD WINAPI guest_thread_trampoline(LPVOID arg) {
    execute_guest_thread_body((sync_object_t*)arg);
    return 0;
}
#else
static void* guest_thread_trampoline(void* arg) {
    execute_guest_thread_body((sync_object_t*)arg);
    return NULL;
}
#endif

skyrecom_ghandle_t skyrecom_create_thread(uint32_t dwStackSize, skyrecom_gva_t lpStartAddress,
                                          uint32_t lpParameter, DWORD dwCreationFlags,
                                          uint32_t* lpThreadId) {
    if (lpStartAddress == 0u) {
        skyrecom_set_last_error(87u);
        return 0u;
    }

    /* Resolve guest start routine via native AOT dispatcher (including PE32-VM DLL threads!) */
    recomp_func_t start_fn = recomp_lookup_manual(lpStartAddress);
    if (!start_fn) start_fn = skyrecom_resolve_fast(lpStartAddress);
    if (!start_fn) {
        /* G05.6 / G06.1: Connect unresolved callback failure to centralized ARE diagnostic capture! */
        ARE_CAPTURED_STATE are_snap;
        skyrecom_are_capture(lpStartAddress, g_cur_func, ARE_TRANSFER_CALLBACK, &are_snap);
        fprintf(stderr, "[SKYRECOM:THREAD] CreateThread failed: unresolved callback VA=0x%08X (ARE class=%s)\n",
                lpStartAddress, skyrecom_are_class_to_string(are_snap.classification));
        skyrecom_set_last_error(87u); /* ERROR_INVALID_PARAMETER */
        return 0u;
    }

    uint32_t handle_val = 0u;
    sync_object_t* obj = alloc_obj_slot(OBJ_TYPE_THREAD, &handle_val);
    if (!obj) {
        skyrecom_set_last_error(8u); /* ERROR_NOT_ENOUGH_MEMORY */
        return 0u;
    }

    /* Activate per-thread _Thread_local CPU contexts BEFORE spawning the OS thread */
    skyrecom_cpu_enable_multithreading();

    uint32_t tid = skyrecom_alloc_guest_tid();
    obj->u.thr.guest_tid     = tid;
    obj->u.thr.start_va      = lpStartAddress;
    obj->u.thr.start_fn      = start_fn;
    obj->u.thr.param         = lpParameter;
    obj->u.thr.stack_size    = dwStackSize;
    obj->u.thr.exit_code     = STILL_ACTIVE;
    obj->u.thr.suspended     = (dwCreationFlags & CREATE_SUSPENDED) ? 1 : 0;
    obj->u.thr.exited        = 0;
    obj->u.thr.handle_closed = 0;
    obj->u.thr.thread_done   = 0;
    obj->u.thr.role_hint     = SKYRECOM_THREAD_ROLE_WORKER;
    obj->u.thr.priority_hint = 0;

    if (lpThreadId) *lpThreadId = tid;

    __atomic_add_fetch(&s_active_worker_threads, 1, __ATOMIC_SEQ_CST);
#if defined(_WIN32)
    HANDLE hNative = CreateThread(NULL, 0, guest_thread_trampoline, obj, 0, NULL);
    if (!hNative) {
        __atomic_sub_fetch(&s_active_worker_threads, 1, __ATOMIC_SEQ_CST);
        os_mutex_lock(&s_table_mutex);
        release_obj_slot_locked(obj);
        os_mutex_unlock(&s_table_mutex);
        return 0u;
    }
    obj->u.thr.os_thread = hNative;
#else
    pthread_t pt;
    if (pthread_create(&pt, NULL, guest_thread_trampoline, obj) != 0) {
        __atomic_sub_fetch(&s_active_worker_threads, 1, __ATOMIC_SEQ_CST);
        os_mutex_lock(&s_table_mutex);
        release_obj_slot_locked(obj);
        os_mutex_unlock(&s_table_mutex);
        return 0u;
    }
    pthread_detach(pt);
    obj->u.thr.os_thread = pt;
#endif

    return handle_val;
}

DWORD skyrecom_resume_thread(skyrecom_ghandle_t hThread) {
    sync_object_t* obj = resolve_obj((HANDLE)(uintptr_t)hThread, OBJ_TYPE_THREAD);
    if (!obj) return (DWORD)-1;
    os_mutex_lock(&obj->mutex);
    DWORD prev = (DWORD)obj->u.thr.suspended;
    if (obj->u.thr.suspended > 0) {
        obj->u.thr.suspended--;
        if (obj->u.thr.suspended == 0) {
            os_cond_broadcast(&obj->cond);
        }
    }
    os_mutex_unlock(&obj->mutex);
    return prev;
}

BOOL skyrecom_get_exit_code_thread(skyrecom_ghandle_t hThread, DWORD* lpExitCode) {
    sync_object_t* obj = resolve_obj((HANDLE)(uintptr_t)hThread, OBJ_TYPE_THREAD);
    if (!obj || !lpExitCode) return FALSE;
    os_mutex_lock(&obj->mutex);
    *lpExitCode = obj->u.thr.exited ? obj->u.thr.exit_code : STILL_ACTIVE;
    os_mutex_unlock(&obj->mutex);
    return TRUE;
}

/* ============================================================================
 * Event, Mutex, Semaphore APIs
 * ============================================================================ */
HANDLE skyrecom_create_event(BOOL bManualReset, BOOL bInitialState, const char* lpName) {
    (void)lpName;
    uint32_t h = 0u;
    sync_object_t* obj = alloc_obj_slot(OBJ_TYPE_EVENT, &h);
    if (!obj) return INVALID_HANDLE_VALUE;
    obj->u.event.manual_reset = bManualReset ? TRUE : FALSE;
    obj->u.event.state        = bInitialState ? TRUE : FALSE;
    return (HANDLE)(uintptr_t)h;
}

BOOL skyrecom_set_event(HANDLE hEvent) {
    sync_object_t* obj = resolve_obj(hEvent, OBJ_TYPE_EVENT);
    if (!obj) return FALSE;
    os_mutex_lock(&obj->mutex);
    obj->u.event.state = TRUE;
    if (obj->u.event.manual_reset) os_cond_broadcast(&obj->cond);
    else os_cond_signal(&obj->cond);
    os_mutex_unlock(&obj->mutex);
    notify_waitany();
    return TRUE;
}

BOOL skyrecom_reset_event(HANDLE hEvent) {
    sync_object_t* obj = resolve_obj(hEvent, OBJ_TYPE_EVENT);
    if (!obj) return FALSE;
    os_mutex_lock(&obj->mutex);
    obj->u.event.state = FALSE;
    os_mutex_unlock(&obj->mutex);
    return TRUE;
}

BOOL skyrecom_pulse_event(HANDLE hEvent) {
    sync_object_t* obj = resolve_obj(hEvent, OBJ_TYPE_EVENT);
    if (!obj) return FALSE;
    os_mutex_lock(&obj->mutex);
    obj->u.event.state = TRUE;
    if (obj->u.event.manual_reset) os_cond_broadcast(&obj->cond);
    else os_cond_signal(&obj->cond);
    obj->u.event.state = FALSE;
    os_mutex_unlock(&obj->mutex);
    notify_waitany();
    return TRUE;
}

HANDLE skyrecom_create_mutex(BOOL bInitialOwner, const char* lpName) {
    (void)lpName;
    uint32_t h = 0u;
    sync_object_t* obj = alloc_obj_slot(OBJ_TYPE_MUTEX, &h);
    if (!obj) return INVALID_HANDLE_VALUE;
    if (bInitialOwner) {
        obj->u.mtx.owner_tid = skyrecom_get_current_tid();
        obj->u.mtx.count     = 1;
    } else {
        obj->u.mtx.owner_tid = 0u;
        obj->u.mtx.count     = 0;
    }
    return (HANDLE)(uintptr_t)h;
}

BOOL skyrecom_release_mutex(HANDLE hMutex) {
    sync_object_t* obj = resolve_obj(hMutex, OBJ_TYPE_MUTEX);
    if (!obj) return FALSE;
    uint32_t tid = skyrecom_get_current_tid();
    os_mutex_lock(&obj->mutex);
    if (obj->u.mtx.owner_tid != tid || obj->u.mtx.count <= 0) {
        os_mutex_unlock(&obj->mutex);
        return FALSE;
    }
    obj->u.mtx.count--;
    int released = 0;
    if (obj->u.mtx.count == 0) {
        obj->u.mtx.owner_tid = 0u;
        os_cond_signal(&obj->cond);
        released = 1;
    }
    os_mutex_unlock(&obj->mutex);
    if (released) notify_waitany();
    return TRUE;
}

HANDLE skyrecom_create_semaphore(LONG lInitialCount, LONG lMaximumCount, const char* lpName) {
    (void)lpName;
    if (lMaximumCount <= 0 || lInitialCount < 0 || lInitialCount > lMaximumCount) {
        return INVALID_HANDLE_VALUE;
    }
    uint32_t h = 0u;
    sync_object_t* obj = alloc_obj_slot(OBJ_TYPE_SEMAPHORE, &h);
    if (!obj) return INVALID_HANDLE_VALUE;
    obj->u.sem.count     = lInitialCount;
    obj->u.sem.max_count = lMaximumCount;
    return (HANDLE)(uintptr_t)h;
}

BOOL skyrecom_release_semaphore(HANDLE hSemaphore, LONG lReleaseCount, LONG* lpPreviousCount) {
    sync_object_t* obj = resolve_obj(hSemaphore, OBJ_TYPE_SEMAPHORE);
    if (!obj || lReleaseCount <= 0) return FALSE;
    os_mutex_lock(&obj->mutex);
    if (lpPreviousCount) *lpPreviousCount = obj->u.sem.count;
    if ((int64_t)obj->u.sem.count + (int64_t)lReleaseCount > (int64_t)obj->u.sem.max_count) {
        os_mutex_unlock(&obj->mutex);
        return FALSE;
    }
    obj->u.sem.count += lReleaseCount;
    os_cond_broadcast(&obj->cond);
    os_mutex_unlock(&obj->mutex);
    notify_waitany();
    return TRUE;
}

BOOL skyrecom_sync_close_handle(HANDLE hObject) {
    sync_object_t* obj = resolve_obj(hObject, OBJ_TYPE_FREE);
    if (!obj) return FALSE;

    if (obj->type == OBJ_TYPE_THREAD) {
        os_mutex_lock(&obj->mutex);
        obj->u.thr.handle_closed = 1;
        int done = obj->u.thr.thread_done;
#if defined(_WIN32)
        HANDLE hNative = obj->u.thr.os_thread;
        obj->u.thr.os_thread = NULL;
#endif
        os_mutex_unlock(&obj->mutex);
#if defined(_WIN32)
        if (hNative) CloseHandle(hNative);
#endif
        if (done) {
            os_mutex_lock(&s_table_mutex);
            release_obj_slot_locked(obj);
            os_mutex_unlock(&s_table_mutex);
        }
        return TRUE;
    }

    os_mutex_lock(&s_table_mutex);
    release_obj_slot_locked(obj);
    os_mutex_unlock(&s_table_mutex);
    return TRUE;
}

/* ============================================================================
 * Real WaitForSingleObject / WaitForMultipleObjects (Event, Mutex, Sem, Thread)
 * No global execution lock held — sibling threads execute in full parallelism.
 * ============================================================================ */
DWORD skyrecom_wait_for_single_object(HANDLE hHandle, DWORD dwMilliseconds) {
    sync_object_t* obj = resolve_obj(hHandle, OBJ_TYPE_FREE);
    if (!obj) return WAIT_FAILED;

    uint64_t deadline = (dwMilliseconds == INFINITE) ? 0ULL : (os_now_ms() + (uint64_t)dwMilliseconds);
    uint32_t tid = skyrecom_get_current_tid();
    DWORD result = WAIT_OBJECT_0;

    os_mutex_lock(&obj->mutex);

    if (obj->type == OBJ_TYPE_EVENT) {
        while (!obj->u.event.state) {
            if (skyrecom_sync_is_shutting_down() && t_exit_thread_armed) {
                os_mutex_unlock(&obj->mutex);
                skyrecom_exit_thread(0u);
            }
            if (dwMilliseconds == 0u) { result = WAIT_TIMEOUT; break; }
            DWORD rem = INFINITE;
            if (dwMilliseconds != INFINITE) {
                uint64_t now = os_now_ms();
                if (now >= deadline) { result = WAIT_TIMEOUT; break; }
                rem = (DWORD)(deadline - now);
            }
            if (os_cond_timedwait_ms(&obj->cond, &obj->mutex, rem) == 1) {
                result = WAIT_TIMEOUT;
                break;
            }
        }
        if (result == WAIT_OBJECT_0 && !obj->u.event.manual_reset) {
            obj->u.event.state = FALSE;
        }
    } else if (obj->type == OBJ_TYPE_MUTEX) {
        while (obj->u.mtx.owner_tid != 0u && obj->u.mtx.owner_tid != tid) {
            if (skyrecom_sync_is_shutting_down() && t_exit_thread_armed) {
                os_mutex_unlock(&obj->mutex);
                skyrecom_exit_thread(0u);
            }
            if (dwMilliseconds == 0u) { result = WAIT_TIMEOUT; break; }
            DWORD rem = INFINITE;
            if (dwMilliseconds != INFINITE) {
                uint64_t now = os_now_ms();
                if (now >= deadline) { result = WAIT_TIMEOUT; break; }
                rem = (DWORD)(deadline - now);
            }
            if (os_cond_timedwait_ms(&obj->cond, &obj->mutex, rem) == 1) {
                result = WAIT_TIMEOUT;
                break;
            }
        }
        if (result == WAIT_OBJECT_0) {
            obj->u.mtx.owner_tid = tid;
            obj->u.mtx.count++;
        }
    } else if (obj->type == OBJ_TYPE_SEMAPHORE) {
        while (obj->u.sem.count <= 0) {
            if (skyrecom_sync_is_shutting_down() && t_exit_thread_armed) {
                os_mutex_unlock(&obj->mutex);
                skyrecom_exit_thread(0u);
            }
            if (dwMilliseconds == 0u) { result = WAIT_TIMEOUT; break; }
            DWORD rem = INFINITE;
            if (dwMilliseconds != INFINITE) {
                uint64_t now = os_now_ms();
                if (now >= deadline) { result = WAIT_TIMEOUT; break; }
                rem = (DWORD)(deadline - now);
            }
            if (os_cond_timedwait_ms(&obj->cond, &obj->mutex, rem) == 1) {
                result = WAIT_TIMEOUT;
                break;
            }
        }
        if (result == WAIT_OBJECT_0) {
            obj->u.sem.count--;
        }
    } else if (obj->type == OBJ_TYPE_THREAD) {
        while (!obj->u.thr.exited) {
            if (skyrecom_sync_is_shutting_down() && t_exit_thread_armed) {
                os_mutex_unlock(&obj->mutex);
                skyrecom_exit_thread(0u);
            }
            if (dwMilliseconds == 0u) { result = WAIT_TIMEOUT; break; }
            DWORD rem = INFINITE;
            if (dwMilliseconds != INFINITE) {
                uint64_t now = os_now_ms();
                if (now >= deadline) { result = WAIT_TIMEOUT; break; }
                rem = (DWORD)(deadline - now);
            }
            if (os_cond_timedwait_ms(&obj->cond, &obj->mutex, rem) == 1) {
                result = WAIT_TIMEOUT;
                break;
            }
        }
    } else {
        result = WAIT_FAILED;
    }

    os_mutex_unlock(&obj->mutex);
    return result;
}

DWORD skyrecom_wait_for_multiple_objects(DWORD nCount, const HANDLE* lpHandles, BOOL bWaitAll, DWORD dwMilliseconds) {
    if (nCount == 0u || !lpHandles || nCount > 64u) return WAIT_FAILED;
    for (DWORD i = 0; i < nCount; ++i) {
        if (!resolve_obj(lpHandles[i], OBJ_TYPE_FREE)) return WAIT_FAILED;
    }

    uint64_t deadline = (dwMilliseconds == INFINITE) ? 0ULL : (os_now_ms() + (uint64_t)dwMilliseconds);

    if (bWaitAll) {
        for (DWORD i = 0; i < nCount; ++i) {
            DWORD rem = INFINITE;
            if (dwMilliseconds != INFINITE) {
                uint64_t now = os_now_ms();
                if (now >= deadline) return WAIT_TIMEOUT;
                rem = (DWORD)(deadline - now);
            }
            DWORD res = skyrecom_wait_for_single_object(lpHandles[i], rem);
            if (res != WAIT_OBJECT_0) return res;
        }
        return WAIT_OBJECT_0;
    }

    if (nCount == 1u) {
        return skyrecom_wait_for_single_object(lpHandles[0], dwMilliseconds);
    }

    ensure_sync_locks();
    __atomic_fetch_add(&s_waitany_waiters, 1, __ATOMIC_SEQ_CST);
    DWORD ret = WAIT_TIMEOUT;
    for (;;) {
        uint32_t seq_before = __atomic_load_n(&s_waitany_seq, __ATOMIC_ACQUIRE);
        for (DWORD i = 0; i < nCount; ++i) {
            DWORD res = skyrecom_wait_for_single_object(lpHandles[i], 0u);
            if (res == WAIT_OBJECT_0) { ret = WAIT_OBJECT_0 + i; goto waitany_done; }
            if (res == WAIT_FAILED)   { ret = WAIT_FAILED;       goto waitany_done; }
        }
        if (skyrecom_sync_is_shutting_down() && t_exit_thread_armed) {
            __atomic_fetch_sub(&s_waitany_waiters, 1, __ATOMIC_SEQ_CST);
            skyrecom_exit_thread(0u);
        }
        if (dwMilliseconds == 0u) { ret = WAIT_TIMEOUT; break; }
        DWORD rem = INFINITE;
        if (dwMilliseconds != INFINITE) {
            uint64_t now = os_now_ms();
            if (now >= deadline) { ret = WAIT_TIMEOUT; break; }
            rem = (DWORD)(deadline - now);
        }
        os_mutex_lock(&s_waitany_mutex);
        if (__atomic_load_n(&s_waitany_seq, __ATOMIC_ACQUIRE) == seq_before) {
            os_cond_timedwait_ms(&s_waitany_cond, &s_waitany_mutex, rem);
        }
        os_mutex_unlock(&s_waitany_mutex);
    }
waitany_done:
    __atomic_fetch_sub(&s_waitany_waiters, 1, __ATOMIC_SEQ_CST);
    return ret;
}

void skyrecom_sleep(DWORD dwMilliseconds) {
    if (skyrecom_sync_is_shutting_down() && t_exit_thread_armed) {
        skyrecom_exit_thread(0u);
    }
#if defined(_WIN32)
    Sleep(dwMilliseconds);
#else
    /* Onda 5 Thermal Fix: vDSO timestamp-gated progressive Sleep(0) backoff.
     * - If >2ms elapsed since the previous Sleep(0), the thread was doing real work -> reset streak
     *   and do a zero-latency sched_yield() (no FPS loss on active render/job threads).
     * - If Sleep(0) is called repeatedly inside a tight polling loop (<2ms apart), step down from
     *   200us -> 500us -> 1000us (up to 20x fewer hrtimer IRQs vs fixed 50us, allowing deep C-states). */
    static __thread uint32_t t_zero_sleep_streak = 0u;
    static __thread uint64_t t_last_zero_sleep_ns = 0ULL;
    if (dwMilliseconds == 0u) {
        struct timespec now_ts;
        clock_gettime(CLOCK_MONOTONIC, &now_ts);
        uint64_t now_ns = (uint64_t)now_ts.tv_sec * 1000000000ULL + (uint64_t)now_ts.tv_nsec;
        if (t_last_zero_sleep_ns == 0ULL || (now_ns - t_last_zero_sleep_ns) > 2000000ULL) {
            t_zero_sleep_streak = 0u;
        }
        uint32_t streak = ++t_zero_sleep_streak;
        if (streak == 1u) {
            sched_yield();
        } else {
            long ns = (streak <= 3u) ? 200000L : ((streak <= 7u) ? 500000L : 1000000L);
            struct timespec ts = { 0, ns };
            nanosleep(&ts, NULL);
        }
        clock_gettime(CLOCK_MONOTONIC, &now_ts);
        t_last_zero_sleep_ns = (uint64_t)now_ts.tv_sec * 1000000000ULL + (uint64_t)now_ts.tv_nsec;
    } else {
        t_zero_sleep_streak = 0u;
        t_last_zero_sleep_ns = 0ULL;
        struct timespec ts;
        ts.tv_sec  = (time_t)(dwMilliseconds / 1000u);
        ts.tv_nsec = (long)((dwMilliseconds % 1000u) * 1000000u);
        nanosleep(&ts, NULL);
    }
#endif
    if (skyrecom_sync_is_shutting_down() && t_exit_thread_armed) {
        skyrecom_exit_thread(0u);
    }
}

/* ============================================================================
 * Interlocked Atomic APIs (Always Truly Atomic on ARM64 & Host: __ATOMIC_SEQ_CST)
 * ============================================================================ */
LONG skyrecom_interlocked_increment(LONG volatile* Addend) {
    return __atomic_add_fetch(Addend, 1, __ATOMIC_SEQ_CST);
}

LONG skyrecom_interlocked_decrement(LONG volatile* Addend) {
    return __atomic_sub_fetch(Addend, 1, __ATOMIC_SEQ_CST);
}

LONG skyrecom_interlocked_exchange(LONG volatile* Target, LONG Value) {
    return __atomic_exchange_n(Target, Value, __ATOMIC_SEQ_CST);
}

LONG skyrecom_interlocked_compare_exchange(LONG volatile* Destination, LONG Exchange, LONG Comparand) {
    LONG expected = Comparand;
    __atomic_compare_exchange_n(Destination, &expected, Exchange, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return expected;
}

LONG skyrecom_interlocked_exchange_add(LONG volatile* Addend, LONG Value) {
    return __atomic_fetch_add(Addend, Value, __ATOMIC_SEQ_CST);
}

void skyrecom_exit_thread(uint32_t exit_code) {
    if (t_exit_thread_armed) {
        t_exit_thread_code = exit_code;
        longjmp(t_exit_thread_jmp, 1);
    }
    exit((int)exit_code);
}

BOOL skyrecom_set_thread_priority(skyrecom_ghandle_t hThread, int nPriority) {
    if (hThread == 0xFFFFFFFEu) {
        return TRUE; /* Accept hint without forcing Skyrim's BELOW_NORMAL job workers onto efficiency cores */
    }
    sync_object_t* obj = resolve_obj((HANDLE)(uintptr_t)hThread, OBJ_TYPE_THREAD);
    if (!obj) {
        skyrecom_set_last_error(6u /* ERROR_INVALID_HANDLE */);
        return FALSE;
    }
    os_mutex_lock(&obj->mutex);
    obj->u.thr.priority_hint = nPriority;
    os_mutex_unlock(&obj->mutex);
    return TRUE;
}

uint32_t skyrecom_set_thread_affinity_mask(skyrecom_ghandle_t hThread, uint32_t dwThreadAffinityMask) {
    if (dwThreadAffinityMask == 0u) {
        skyrecom_set_last_error(87u /* ERROR_INVALID_PARAMETER */);
        return 0u;
    }
    if (hThread != 0xFFFFFFFEu) {
        sync_object_t* obj = resolve_obj((HANDLE)(uintptr_t)hThread, OBJ_TYPE_THREAD);
        if (!obj) {
            skyrecom_set_last_error(6u);
            return 0u;
        }
    }
    /* Preserve flexible OS scheduling across heterogeneous ARM cores (M06-F) */
    return 0x0000000Fu;
}

uint32_t skyrecom_set_thread_ideal_processor(skyrecom_ghandle_t hThread, uint32_t dwIdealProcessor) {
    if (hThread != 0xFFFFFFFEu) {
        sync_object_t* obj = resolve_obj((HANDLE)(uintptr_t)hThread, OBJ_TYPE_THREAD);
        if (!obj) {
            skyrecom_set_last_error(6u);
            return 0xFFFFFFFFu;
        }
    }
    (void)dwIdealProcessor;
    return 0u;
}
