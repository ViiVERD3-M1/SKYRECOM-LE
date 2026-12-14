#ifndef SKYRECOM_SYNC_H
#define SKYRECOM_SYNC_H

#include "types.h"
#include "memory.h"
#include "cpu_context.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef INFINITE
#define INFINITE 0xFFFFFFFFu
#endif

#ifndef WAIT_OBJECT_0
#define WAIT_OBJECT_0  0u
#endif
#ifndef WAIT_ABANDONED
#define WAIT_ABANDONED 0x00000080u
#endif
#ifndef WAIT_TIMEOUT
#define WAIT_TIMEOUT   0x00000102u
#endif
#ifndef WAIT_FAILED
#define WAIT_FAILED    0xFFFFFFFFu
#endif

#ifndef CREATE_SUSPENDED
#define CREATE_SUSPENDED 0x00000004u
#endif
#ifndef STILL_ACTIVE
#define STILL_ACTIVE     259u
#endif

/* Unified Disjoint Guest Handle Domain Tags (32-bit guest handle space) */
#define SKYRECOM_HANDLE_TAG_MASK    0xF0000000u
#define SKYRECOM_HANDLE_TAG_HEAP    0x10000000u
#define SKYRECOM_HANDLE_TAG_VFS     0x20000000u
#define SKYRECOM_HANDLE_TAG_SYNC    0x30000000u
#define SKYRECOM_HANDLE_TAG_THREAD  0x40000000u

/* ============================================================================
 * x86 TSO -> ARM64 Weak Memory Ordering Primitives (Mission GUARDIAN G05.5)
 *
 * Baseline target: ARMv8.0-A Android API 28 (no mandatory LSE extension).
 * - Normal thread-private accesses incur zero barriers.
 * - Acquire/release helpers enforce message-passing order without full dmb.
 * - SEQ_CST helpers (Interlocked / x86 LOCK / XCHG / CMPXCHG / XADD) enforce
 *   full x86 store-load visibility across ARM64 cores.
 * ============================================================================ */
#if defined(__GNUC__) || defined(__clang__)
#define SKYRECOM_MEMORY_BARRIER()       __atomic_thread_fence(__ATOMIC_SEQ_CST)
#define SKYRECOM_ACQUIRE_BARRIER()      __atomic_thread_fence(__ATOMIC_ACQUIRE)
#define SKYRECOM_RELEASE_BARRIER()      __atomic_thread_fence(__ATOMIC_RELEASE)
#define SKYRECOM_COMPILER_BARRIER()     __asm__ __volatile__("" ::: "memory")
#define SKYRECOM_LOAD_ACQUIRE32(ptr)    __atomic_load_n((const uint32_t*)(ptr), __ATOMIC_ACQUIRE)
#define SKYRECOM_STORE_RELEASE32(ptr,v) __atomic_store_n((uint32_t*)(ptr), (uint32_t)(v), __ATOMIC_RELEASE)
#define SKYRECOM_LOAD_SEQ_CST32(ptr)    __atomic_load_n((const uint32_t*)(ptr), __ATOMIC_SEQ_CST)
#define SKYRECOM_STORE_SEQ_CST32(ptr,v) __atomic_store_n((uint32_t*)(ptr), (uint32_t)(v), __ATOMIC_SEQ_CST)
#define SKYRECOM_ATOMIC_XCHG32(ptr, v)  __atomic_exchange_n((uint32_t*)(ptr), (uint32_t)(v), __ATOMIC_SEQ_CST)
#define SKYRECOM_ATOMIC_XADD32(ptr, d)  __atomic_fetch_add((uint32_t*)(ptr), (uint32_t)(d), __ATOMIC_SEQ_CST)
#define SKYRECOM_ATOMIC_CMPXCHG32(ptr, exp_ptr, des) \
    __atomic_compare_exchange_n((uint32_t*)(ptr), (uint32_t*)(exp_ptr), (uint32_t)(des), 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)
#else
#define SKYRECOM_MEMORY_BARRIER()       MemoryBarrier()
#define SKYRECOM_ACQUIRE_BARRIER()      MemoryBarrier()
#define SKYRECOM_RELEASE_BARRIER()      MemoryBarrier()
#define SKYRECOM_COMPILER_BARRIER()     _ReadWriteBarrier()
#endif

/* Heterogeneous ARM CPU scheduling role metadata (OPT-01 selective affinity) */
typedef enum {
    SKYRECOM_THREAD_ROLE_MAIN   = 0, /* Performance + Prime cores (cpu4..7 on Dimensity 8300-Ultra) */
    SKYRECOM_THREAD_ROLE_WORKER = 1, /* Unrestricted / EAS balanced (cpu0..7) */
    SKYRECOM_THREAD_ROLE_IO     = 2, /* Efficiency cores (cpu0..3) */
    SKYRECOM_THREAD_ROLE_AUDIO  = 3, /* Efficiency cores (cpu0..3) */
    SKYRECOM_THREAD_ROLE_RENDER = 4  /* Performance + Prime cores (malvyr-cs / malvyr-submit) */
} skyrecom_thread_role_t;

/* Selective CPU affinity & thread naming helpers (no-op on Win32 host) */
int  skyrecom_affinity_apply_current(skyrecom_thread_role_t role);
int  skyrecom_affinity_apply_tid(int os_tid, skyrecom_thread_role_t role);
void skyrecom_affinity_rebalance_process_threads(int main_guest_os_tid);
void skyrecom_sync_on_thread_named(uint32_t guest_tid, const char* name);

/* CRITICAL_SECTION structure: EXACT 24-BYTE x86 WIN32 GUEST LAYOUT */
typedef struct _WIN32_CRITICAL_SECTION {
    uint32_t DebugInfo;
    int32_t  LockCount;
    int32_t  RecursionCount;
    uint32_t OwningThread;
    uint32_t LockSemaphore;
    uint32_t SpinCount;
} WIN32_CRITICAL_SECTION;

/* Initialization and Destruction of Sync & Thread Subsystem */
int  skyrecom_sync_init(void);
void skyrecom_sync_request_shutdown(DWORD wait_ms);
int  skyrecom_sync_is_shutting_down(void);
int  skyrecom_sync_active_workers(void);
void skyrecom_sync_cleanup(void);

/* Cooperative yield helper (yields OS scheduler without any global CPU lock!) */
void skyrecom_cpu_yield(void);

/* Real Guest Thread Management (CreateThread / Resume / ExitCode / Close) */
skyrecom_ghandle_t skyrecom_create_thread(uint32_t dwStackSize, skyrecom_gva_t lpStartAddress,
                                          uint32_t lpParameter, DWORD dwCreationFlags,
                                          uint32_t* lpThreadId);
DWORD              skyrecom_resume_thread(skyrecom_ghandle_t hThread);
BOOL               skyrecom_get_exit_code_thread(skyrecom_ghandle_t hThread, DWORD* lpExitCode);
void               skyrecom_exit_thread(uint32_t exit_code);
BOOL               skyrecom_set_thread_priority(skyrecom_ghandle_t hThread, int nPriority);
uint32_t           skyrecom_set_thread_affinity_mask(skyrecom_ghandle_t hThread, uint32_t dwThreadAffinityMask);
uint32_t           skyrecom_set_thread_ideal_processor(skyrecom_ghandle_t hThread, uint32_t dwIdealProcessor);

/* Close any Sync or Thread handle (0x3xxxxxxx or 0x4xxxxxxx) */
BOOL skyrecom_sync_close_handle(HANDLE hObject);

/* Critical Section APIs */
void skyrecom_init_critical_section(WIN32_CRITICAL_SECTION* lpCriticalSection);
void skyrecom_init_critical_section_and_spin_count(WIN32_CRITICAL_SECTION* lpCriticalSection, DWORD dwSpinCount);
void skyrecom_delete_critical_section(WIN32_CRITICAL_SECTION* lpCriticalSection);
void skyrecom_enter_critical_section(WIN32_CRITICAL_SECTION* lpCriticalSection);
void skyrecom_leave_critical_section(WIN32_CRITICAL_SECTION* lpCriticalSection);
BOOL skyrecom_try_enter_critical_section(WIN32_CRITICAL_SECTION* lpCriticalSection);

/* Event APIs */
HANDLE skyrecom_create_event(BOOL bManualReset, BOOL bInitialState, const char* lpName);
BOOL   skyrecom_set_event(HANDLE hEvent);
BOOL   skyrecom_reset_event(HANDLE hEvent);
BOOL   skyrecom_pulse_event(HANDLE hEvent);

/* Mutex APIs */
HANDLE skyrecom_create_mutex(BOOL bInitialOwner, const char* lpName);
BOOL   skyrecom_release_mutex(HANDLE hMutex);

/* Semaphore APIs */
HANDLE skyrecom_create_semaphore(LONG lInitialCount, LONG lMaximumCount, const char* lpName);
BOOL   skyrecom_release_semaphore(HANDLE hSemaphore, LONG lReleaseCount, LONG* lpPreviousCount);

/* Wait APIs (support Event, Mutex, Semaphore, and Thread handles) */
DWORD skyrecom_wait_for_single_object(HANDLE hHandle, DWORD dwMilliseconds);
DWORD skyrecom_wait_for_multiple_objects(DWORD nCount, const HANDLE* lpHandles, BOOL bWaitAll, DWORD dwMilliseconds);

/* Sleep API */
void skyrecom_sleep(DWORD dwMilliseconds);

/* Interlocked Atomic APIs */
LONG skyrecom_interlocked_increment(LONG volatile* Addend);
LONG skyrecom_interlocked_decrement(LONG volatile* Addend);
LONG skyrecom_interlocked_exchange(LONG volatile* Target, LONG Value);
LONG skyrecom_interlocked_compare_exchange(LONG volatile* Destination, LONG Exchange, LONG Comparand);
LONG skyrecom_interlocked_exchange_add(LONG volatile* Addend, LONG Value);

#ifdef __cplusplus
}
#endif

#endif /* SKYRECOM_SYNC_H */
