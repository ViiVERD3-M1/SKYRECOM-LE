#include "skyrecom/memory.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#include <errno.h>
#include <pthread.h>
#endif

ptrdiff_t g_mem_base = 0;
#if defined(__aarch64__) && !defined(_WIN32)
__attribute__((visibility("hidden"))) ptrdiff_t g_skyrecom_mem_base_local = 0;
#endif

/* OPT-04: Lock-free O(1) 4 KiB page permission table (1 MiB BSS: bit0=READ, bit1=WRITE).
 * Updated under mem_lock() on VirtualAlloc/VirtualFree/VirtualProtect; read lock-free in
 * skyrecom_memory_is_readable/writable, eliminating ~1.93% Main pthread_mutex_lock contention. */
#define MEM_PAGE_COUNT (1048576u)
#define MEM_PERM_READ  (1u)
#define MEM_PERM_WRITE (2u)
static uint8_t s_page_perm[MEM_PAGE_COUNT];

static inline uint8_t prot_to_perm_bits(int committed, DWORD prot) {
    if (!committed) return 0u;
    DWORD base = prot & 0xFFu;
    if (base == PAGE_NOACCESS || (prot & PAGE_GUARD)) return 0u;
    uint8_t bits = MEM_PERM_READ;
    if (base == PAGE_READWRITE || base == PAGE_WRITECOPY ||
        base == PAGE_EXECUTE_READWRITE || base == 0x80u /* PAGE_EXECUTE_WRITECOPY */) {
        bits |= MEM_PERM_WRITE;
    }
    return bits;
}

static inline void mem_update_page_perm_locked(uint64_t start_va, uint64_t size, int committed, DWORD prot) {
    if (size == 0u || start_va >= 0x100000000ULL) return;
    uint64_t end_va = start_va + size;
    if (end_va > 0x100000000ULL) end_va = 0x100000000ULL;
    uint32_t p0 = (uint32_t)(start_va >> 12);
    uint32_t p1 = (uint32_t)((end_va + 4095ULL) >> 12);
    if (p1 > MEM_PAGE_COUNT) p1 = MEM_PAGE_COUNT;
    uint8_t bits = prot_to_perm_bits(committed, prot);
    for (uint32_t p = p0; p < p1; ++p) {
        __atomic_store_n(&s_page_perm[p], bits, __ATOMIC_RELEASE);
    }
}

#define GUEST_PAGE_SIZE     SKYRECOM_GUEST_PAGE_SIZE
#define GUEST_SPACE_SIZE    0x100000000ULL /* 4 GiB */
#define DYN_VA_START        0x20000000u
#define DYN_VA_END          0xDE000000u /* Stay safely below 0xDEAD0000 sentinel & 0xF0000000 handle tags */

#define MAX_MEM_REGIONS     65536
#define MAX_HEAPS           256
#define HEAP_HASH_BUCKETS   131072u /* Power of 2; backward-shift delete (zero tombstones) */
#define HEAP_HASH_MASK      (HEAP_HASH_BUCKETS - 1u)

/* Segregated slab sub-allocator for HeapAlloc <= 16 KiB:
 * Packs 16..8192 small blocks into each 256 KiB VirtualAlloc slab instead of consuming
 * one 64 KiB guest VA slot + one 4 KiB OS page + one s_regions[] slot per small HeapAlloc. */
#define HEAP_SLAB_SIZE      0x00040000u /* 256 KiB (exact 4 x 64 KiB granules) */
#define HEAP_SLAB_GRAN_CNT  (HEAP_SLAB_SIZE >> 16)
#define HEAP_SLAB_CLASSES   10u         /* 32, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384 B */
#define HEAP_SLAB_MAX_BYTES 16384u
#define HEAP_SLAB_MAX_SLABS 4096u       /* Up to 1 GiB packed small heap = tens of millions of blocks */
#define HEAP_SLAB_SLOT_FREE 0xFFFFFFFFu

typedef struct {
    uint32_t base_va;
    uint32_t alloc_base_va; /* Original VirtualAlloc base for MEM_RELEASE across split sub-regions */
    uint32_t size;
    DWORD    protect;
    uint8_t  reserved;
    uint8_t  committed;
    uint8_t  active;
} mem_region_t;

typedef struct {
    skyrecom_ghandle_t handle;
    DWORD              options;
    uint32_t           max_size;
    uint64_t           allocated_bytes;
    uint32_t           live_blocks;
    int32_t            class_head[HEAP_SLAB_CLASSES]; /* Doubly-linked list of non-full slabs per class */
    uint8_t            active;
} guest_heap_t;

typedef struct {
    skyrecom_gva_t     base_va;
    skyrecom_ghandle_t heap_handle;
    uint32_t           slot_size;
    uint16_t           slot_count;
    uint16_t           live_count;
    uint16_t           free_top;
    uint8_t            class_idx;
    uint8_t            in_partial_list;
    uint8_t            active;
    int32_t            prev_idx;
    int32_t            next_idx;
    uint16_t*          free_stack; /* Host-side LIFO stack of free slot indices */
    uint32_t*          req_size;   /* Host-side requested byte count per slot (HEAP_SLAB_SLOT_FREE = free) */
} heap_slab_t;

typedef struct {
    skyrecom_gva_t     va;
    uint32_t           req_size;
    uint32_t           mapped_size;
    skyrecom_ghandle_t heap_handle;
    uint8_t            state; /* 0 = empty, 1 = occupied */
} heap_block_slot_t;

static mem_region_t      s_regions[MAX_MEM_REGIONS];
static size_t            s_region_hiwater = 0;
static size_t            s_committed_bytes = 0;
static size_t            s_reserved_bytes  = 0;
static uint32_t          s_dyn_cursor      = DYN_VA_START;

static guest_heap_t      s_heaps[MAX_HEAPS];
static uint32_t          s_next_heap_id    = 2u; /* 1 is reserved for Process Heap */
static heap_block_slot_t s_heap_blocks[HEAP_HASH_BUCKETS];
static uint32_t          s_heap_block_count = 0;
static heap_slab_t       s_slabs[HEAP_SLAB_MAX_SLABS];
static uint32_t          s_slab_hiwater    = 0;
static uint32_t          s_slab_active_cnt = 0;
static uint16_t          s_slab_dir[65536]; /* va >> 16 -> slab index + 1 (0 = not a slab) */

/* Medium-block (>16 KiB .. 512 KiB) reuse cache: eliminates repeated mprotect + madvise
 * 8-core TLB shootdowns on temporary buffers (std::vector, Havok XML/reflection, SKSE DLLs). */
#define HEAP_MED_CACHE_SLOTS     32
#define HEAP_MED_BLOCK_MAX_SIZE  (512u * 1024u)
#define HEAP_MED_CACHE_MAX_BYTES (4u * 1024u * 1024u)
typedef struct {
    uint32_t va;
    uint32_t mapped_size;
} heap_med_cache_ent_t;
static heap_med_cache_ent_t s_med_cache[HEAP_MED_CACHE_SLOTS];
static int                  s_med_cache_count = 0;
static size_t               s_med_cache_bytes = 0u;

#if defined(_WIN32)
static INIT_ONCE s_mem_lock_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION s_mem_cs;
static BOOL CALLBACK init_mem_cs(PINIT_ONCE o, PVOID p, PVOID* c) {
    (void)o; (void)p; (void)c;
    InitializeCriticalSection(&s_mem_cs);
    return TRUE;
}
static inline void mem_lock(void) {
    InitOnceExecuteOnce(&s_mem_lock_once, init_mem_cs, NULL, NULL);
    EnterCriticalSection(&s_mem_cs);
}
static inline void mem_unlock(void) { LeaveCriticalSection(&s_mem_cs); }
#else
static pthread_mutex_t s_mem_mutex = PTHREAD_MUTEX_INITIALIZER;
static inline void mem_lock(void)   { pthread_mutex_lock(&s_mem_mutex); }
static inline void mem_unlock(void) { pthread_mutex_unlock(&s_mem_mutex); }
#endif

static int is_valid_win_protect(DWORD flProtect) {
    DWORD base = flProtect & 0xFFu;
    switch (base) {
        case PAGE_NOACCESS:
        case PAGE_READONLY:
        case PAGE_READWRITE:
        case PAGE_WRITECOPY:
        case PAGE_EXECUTE:
        case PAGE_EXECUTE_READ:
        case PAGE_EXECUTE_READWRITE:
            return 1;
        default:
            return 0;
    }
}

static int protect_allows_read(DWORD flProtect) {
    DWORD base = flProtect & 0xFFu;
    if (flProtect & PAGE_GUARD) return 0;
    return base == PAGE_READONLY || base == PAGE_READWRITE || base == PAGE_WRITECOPY ||
           base == PAGE_EXECUTE_READ || base == PAGE_EXECUTE_READWRITE;
}

static int protect_allows_write(DWORD flProtect) {
    DWORD base = flProtect & 0xFFu;
    if (flProtect & PAGE_GUARD) return 0;
    return base == PAGE_READWRITE || base == PAGE_WRITECOPY || base == PAGE_EXECUTE_READWRITE;
}

static int win_protect_to_native(DWORD flProtect) {
#if defined(_WIN32)
    return (int)flProtect;
#else
    DWORD base = flProtect & 0xFFu;
    if (flProtect & PAGE_GUARD) return PROT_NONE;
    switch (base) {
        case PAGE_NOACCESS:          return PROT_NONE;
        case PAGE_READONLY:
        case PAGE_WRITECOPY:         return PROT_READ;
        case PAGE_READWRITE:         return PROT_READ | PROT_WRITE;
        case PAGE_EXECUTE:           return PROT_EXEC;
        case PAGE_EXECUTE_READ:      return PROT_READ | PROT_EXEC;
        case PAGE_EXECUTE_READWRITE: return PROT_READ | PROT_WRITE | PROT_EXEC;
        default:                     return PROT_NONE;
    }
#endif
}

static void cleanup_all_slabs_host_locked(void) {
    for (uint32_t i = 0; i < s_slab_hiwater; ++i) {
        if (s_slabs[i].active) {
            free(s_slabs[i].free_stack);
            free(s_slabs[i].req_size);
        }
    }
    memset(s_slabs, 0, sizeof(s_slabs));
    memset(s_slab_dir, 0, sizeof(s_slab_dir));
    s_slab_hiwater = 0;
    s_slab_active_cnt = 0;
}

static void init_heap_class_heads(guest_heap_t* heap) {
    for (uint32_t c = 0; c < HEAP_SLAB_CLASSES; ++c) {
        heap->class_head[c] = -1;
    }
}

static void init_process_heap_locked(void) {
    cleanup_all_slabs_host_locked();
    memset(s_heaps, 0, sizeof(s_heaps));
    memset(s_heap_blocks, 0, sizeof(s_heap_blocks));
    s_heap_block_count = 0;
    s_med_cache_count = 0;
    s_med_cache_bytes = 0u;
    s_next_heap_id = 2u;

    s_heaps[0].handle = SKYRECOM_PROCESS_HEAP_HANDLE;
    s_heaps[0].options = 0;
    s_heaps[0].max_size = 0; /* Growable */
    s_heaps[0].allocated_bytes = 0;
    s_heaps[0].live_blocks = 0;
    init_heap_class_heads(&s_heaps[0]);
    s_heaps[0].active = 1;
}

int skyrecom_memory_init(void) {
    mem_lock();
    if (g_mem_base != 0) {
        mem_unlock();
        return 0;
    }

#if defined(_WIN32)
    void* base = VirtualAlloc(NULL, (SIZE_T)GUEST_SPACE_SIZE, MEM_RESERVE, PAGE_NOACCESS);
    if (!base) {
        fprintf(stderr, "[SKYRECOM:MEM] VirtualAlloc failed to reserve 4GB guest space: 0x%08X\n",
                (unsigned int)GetLastError());
        mem_unlock();
        return -1;
    }
#else
    void* base = mmap(NULL, (size_t)GUEST_SPACE_SIZE, PROT_NONE,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (base == MAP_FAILED) {
        fprintf(stderr, "[SKYRECOM:MEM] mmap failed to reserve 4GB guest space: %s\n", strerror(errno));
        mem_unlock();
        return -1;
    }
#endif

    g_mem_base = (ptrdiff_t)(uintptr_t)base;
#if defined(__aarch64__) && !defined(_WIN32)
    g_skyrecom_mem_base_local = g_mem_base;
#endif
    memset(s_page_perm, 0, sizeof(s_page_perm));
    memset(s_regions, 0, sizeof(s_regions));
    s_region_hiwater = 0;
    s_committed_bytes = 0;
    s_reserved_bytes = 0;
    s_dyn_cursor = DYN_VA_START;
    init_process_heap_locked();

    mem_unlock();
    fprintf(stderr, "[SKYRECOM:MEM] 4GB Guest Address Space reserved at host base %p (NULL page guarded)\n",
            (void*)(uintptr_t)g_mem_base);
    return 0;
}

void skyrecom_memory_cleanup(void) {
    mem_lock();
    ptrdiff_t old_base = g_mem_base;
    /* Publish NULL base and clear page permission table BEFORE unmapping so concurrent UI
     * polling threads (e.g. skyrecom_input_is_cursor_menu_open) never dereference unmapped RAM. */
    __atomic_store_n(&g_mem_base, (ptrdiff_t)0, __ATOMIC_SEQ_CST);
#if defined(__aarch64__) && !defined(_WIN32)
    __atomic_store_n(&g_skyrecom_mem_base_local, (ptrdiff_t)0, __ATOMIC_SEQ_CST);
#endif
    memset(s_page_perm, 0, sizeof(s_page_perm));
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (old_base != 0) {
#if !defined(_WIN32)
        /* Brief grace window (2 ms, shutdown-only) for any in-flight UI JNI query to finish */
        usleep(2000);
        munmap((void*)(uintptr_t)old_base, (size_t)GUEST_SPACE_SIZE);
#else
        VirtualFree((void*)(uintptr_t)old_base, 0, MEM_RELEASE);
#endif
    }
    memset(s_regions, 0, sizeof(s_regions));
    s_region_hiwater = 0;
    s_committed_bytes = 0;
    s_reserved_bytes = 0;
    s_dyn_cursor = DYN_VA_START;
    memset(s_heaps, 0, sizeof(s_heaps));
    memset(s_heap_blocks, 0, sizeof(s_heap_blocks));
    s_heap_block_count = 0;
    cleanup_all_slabs_host_locked();
    mem_unlock();
}

#define SKYRECOM_RESERVED_SYS_START 0x76000000u
#define SKYRECOM_RESERVED_SYS_END   0x7F000000u

static int range_overlaps_locked(uint64_t va, uint64_t size) {
    uint64_t end = va + size;
    if (va < (uint64_t)SKYRECOM_RESERVED_SYS_END && end > (uint64_t)SKYRECOM_RESERVED_SYS_START) {
        return 1;
    }
    for (size_t i = 0; i < s_region_hiwater; ++i) {
        if (!s_regions[i].active) continue;
        uint64_t r_start = s_regions[i].base_va;
        uint64_t r_end   = r_start + s_regions[i].size;
        if (va < r_end && end > r_start) {
            return 1;
        }
    }
    return 0;
}

static mem_region_t* find_region_containing_locked(uint32_t va, uint32_t size) {
    uint64_t q_start = va;
    uint64_t q_end   = q_start + (uint64_t)size;
    for (size_t i = 0; i < s_region_hiwater; ++i) {
        if (!s_regions[i].active) continue;
        uint64_t r_start = s_regions[i].base_va;
        uint64_t r_end   = r_start + s_regions[i].size;
        if (q_start >= r_start && q_end <= r_end) {
            return &s_regions[i];
        }
    }
    return NULL;
}

static mem_region_t* find_region_exact_locked(uint32_t base_va) {
    for (size_t i = 0; i < s_region_hiwater; ++i) {
        if (s_regions[i].active && s_regions[i].base_va == base_va) {
            return &s_regions[i];
        }
    }
    return NULL;
}

static mem_region_t* alloc_region_slot_locked(void) {
    for (size_t i = 0; i < s_region_hiwater; ++i) {
        if (!s_regions[i].active) return &s_regions[i];
    }
    if (s_region_hiwater < MAX_MEM_REGIONS) {
        return &s_regions[s_region_hiwater++];
    }
    return NULL;
}

static uint32_t find_free_va_locked(uint32_t aligned_size) {
    uint32_t gran = SKYRECOM_GUEST_ALLOC_GRAN; /* Win32 VirtualAlloc(NULL) returns 64 KiB aligned VAs */
    uint32_t gran_size = (aligned_size + (gran - 1u)) & ~(gran - 1u);
    if (gran_size < aligned_size) return 0u;
    uint32_t cur = (s_dyn_cursor + (gran - 1u)) & ~(gran - 1u);
    /* Fast path: try cursor */
    if ((uint64_t)cur + gran_size <= (uint64_t)DYN_VA_END &&
        !range_overlaps_locked(cur, aligned_size)) {
        s_dyn_cursor = cur + gran_size;
        return cur;
    }
    /* Reclamation scan from DYN_VA_START in 64 KiB steps */
    uint64_t probe = DYN_VA_START;
    while (probe + aligned_size <= (uint64_t)DYN_VA_END) {
        if (probe < (uint64_t)SKYRECOM_RESERVED_SYS_END &&
            probe + aligned_size > (uint64_t)SKYRECOM_RESERVED_SYS_START) {
            probe = (uint64_t)SKYRECOM_RESERVED_SYS_END;
            continue;
        }
        int collided = 0;
        uint64_t jump_to = probe + gran_size;
        for (size_t i = 0; i < s_region_hiwater; ++i) {
            if (!s_regions[i].active) continue;
            uint64_t rs = s_regions[i].base_va;
            uint64_t re = rs + s_regions[i].size;
            if (probe < re && probe + aligned_size > rs) {
                collided = 1;
                if (re > jump_to) jump_to = re;
            }
        }
        if (!collided) {
            uint32_t va = (uint32_t)probe;
            s_dyn_cursor = (uint32_t)(probe + gran_size);
            return va;
        }
        probe = (jump_to + (gran - 1u)) & ~(uint64_t)(gran - 1u);
    }
    return 0u;
}

static skyrecom_gva_t virtual_alloc_locked(skyrecom_gva_t lpAddress, uint32_t dwSize,
                                           DWORD flAllocationType, DWORD flProtect) {
    if (g_mem_base == 0) return 0u;
    if (dwSize == 0u || dwSize > 0x70000000u) return 0u;
    if (!is_valid_win_protect(flProtect)) return 0u;
    if ((flAllocationType & (MEM_RESERVE | MEM_COMMIT)) == 0u) return 0u;

    uint64_t raw_va = lpAddress;
    uint64_t start_va = 0;
    uint64_t end_va = 0;

    if (lpAddress != 0u) {
        /* Reject NULL page (< 0x10000) */
        if (lpAddress < SKYRECOM_MIN_VALID_VA) return 0u;
        start_va = raw_va & ~(uint64_t)(GUEST_PAGE_SIZE - 1u);
        end_va   = (raw_va + (uint64_t)dwSize + (GUEST_PAGE_SIZE - 1u)) & ~(uint64_t)(GUEST_PAGE_SIZE - 1u);
        if (end_va <= start_va || end_va > (uint64_t)SKYRECOM_MAX_USER_VA) return 0u;
    } else {
        uint64_t aligned = ((uint64_t)dwSize + (GUEST_PAGE_SIZE - 1u)) & ~(uint64_t)(GUEST_PAGE_SIZE - 1u);
        if (aligned == 0 || aligned > 0x70000000ULL) return 0u;
        uint32_t found = find_free_va_locked((uint32_t)aligned);
        if (found == 0u) {
            static uint32_t s_oom_va_logs = 0u;
            if (__atomic_fetch_add(&s_oom_va_logs, 1u, __ATOMIC_RELAXED) < 16u) {
                fprintf(stderr, "[SKYRECOM:MEM:OOM] No free guest VA (size=0x%X commit=%zuM resv=%zuM hiwater=%zu/%d slabs=%u dyn=0x%08X)\n",
                        dwSize, s_committed_bytes >> 20, s_reserved_bytes >> 20,
                        s_region_hiwater, MAX_MEM_REGIONS, s_slab_active_cnt, s_dyn_cursor);
            }
            return 0u;
        }
        start_va = found;
        end_va   = start_va + aligned;
    }

    uint32_t aligned_size = (uint32_t)(end_va - start_va);
    uint32_t target_va    = (uint32_t)start_va;
    void*    host_ptr     = (void*)((uintptr_t)g_mem_base + (uintptr_t)target_va);

    /* Case A: MEM_COMMIT ONLY on an existing reserved region */
    if ((flAllocationType & MEM_COMMIT) && !(flAllocationType & MEM_RESERVE) && lpAddress != 0u) {
        mem_region_t* existing = find_region_containing_locked(target_va, aligned_size);
        if (existing != NULL) {
#if defined(_WIN32)
            if (!VirtualAlloc(host_ptr, aligned_size, MEM_COMMIT, flProtect)) return 0u;
#else
            if (mprotect(host_ptr, aligned_size, win_protect_to_native(flProtect)) != 0) return 0u;
#endif
            if (!existing->committed) {
                s_committed_bytes += aligned_size;
                existing->committed = 1;
            }
            existing->protect = flProtect;
            mem_update_page_perm_locked(target_va, aligned_size, 1, flProtect);
            return target_va;
        }
    }

    /* Case B: New allocation (MEM_RESERVE or MEM_RESERVE|MEM_COMMIT or implicit commit at fixed VA) */
    if (range_overlaps_locked(start_va, aligned_size)) {
        return 0u;
    }

    mem_region_t* slot = alloc_region_slot_locked();
    if (!slot) {
        static uint32_t s_oom_reg_logs = 0u;
        if (__atomic_fetch_add(&s_oom_reg_logs, 1u, __ATOMIC_RELAXED) < 16u) {
            fprintf(stderr, "[SKYRECOM:MEM:OOM] s_regions full (%zu/%d, size=0x%X commit=%zuM slabs=%u)\n",
                    s_region_hiwater, MAX_MEM_REGIONS, dwSize, s_committed_bytes >> 20, s_slab_active_cnt);
        }
        return 0u;
    }

    int do_commit = (flAllocationType & MEM_COMMIT) ? 1 : 0;
    if (do_commit) {
#if defined(_WIN32)
        if (!VirtualAlloc(host_ptr, aligned_size, MEM_COMMIT, flProtect)) return 0u;
#else
        if (mprotect(host_ptr, aligned_size, win_protect_to_native(flProtect)) != 0) return 0u;
#endif
    } else {
        /* Reserve only: keep pages inaccessible until MEM_COMMIT */
#if !defined(_WIN32)
        mprotect(host_ptr, aligned_size, PROT_NONE);
#endif
    }

    slot->base_va       = target_va;
    slot->alloc_base_va = target_va;
    slot->size          = aligned_size;
    slot->protect       = do_commit ? flProtect : PAGE_NOACCESS;
    slot->reserved      = 1;
    slot->committed     = (uint8_t)do_commit;
    slot->active        = 1;

    s_reserved_bytes += aligned_size;
    if (do_commit) s_committed_bytes += aligned_size;
    mem_update_page_perm_locked(target_va, aligned_size, do_commit, flProtect);
    return target_va;
}

skyrecom_gva_t skyrecom_virtual_alloc(skyrecom_gva_t lpAddress, uint32_t dwSize,
                                      DWORD flAllocationType, DWORD flProtect) {
    if (g_mem_base == 0) {
        if (skyrecom_memory_init() != 0) return 0u;
    }
    mem_lock();
    skyrecom_gva_t va = virtual_alloc_locked(lpAddress, dwSize, flAllocationType, flProtect);
    mem_unlock();
    return va;
}

static BOOL virtual_free_locked(skyrecom_gva_t lpAddress, uint32_t dwSize, DWORD dwFreeType) {
    if (g_mem_base == 0 || lpAddress < SKYRECOM_MIN_VALID_VA) return FALSE;

    if (dwFreeType == MEM_RELEASE) {
        /* Win32 contract: MEM_RELEASE requires dwSize == 0 and lpAddress == original allocation base */
        if (dwSize != 0u) return FALSE;
        uint64_t min_start = 0x100000000ULL;
        uint64_t max_end   = 0ULL;
        int found_any = 0;
        for (size_t i = 0; i < s_region_hiwater; ++i) {
            if (!s_regions[i].active) continue;
            if (s_regions[i].alloc_base_va == lpAddress) {
                found_any = 1;
                uint64_t rs = s_regions[i].base_va;
                uint64_t re = rs + s_regions[i].size;
                if (rs < min_start) min_start = rs;
                if (re > max_end)   max_end   = re;
            }
        }
        if (!found_any || min_start != lpAddress || max_end <= min_start) return FALSE;

        for (size_t i = 0; i < s_region_hiwater; ++i) {
            if (!s_regions[i].active || s_regions[i].alloc_base_va != lpAddress) continue;
            mem_region_t* reg = &s_regions[i];
            void* host_ptr = (void*)((uintptr_t)g_mem_base + (uintptr_t)reg->base_va);
#if defined(_WIN32)
            if (reg->committed) {
                VirtualFree(host_ptr, reg->size, MEM_DECOMMIT);
            }
#else
            madvise(host_ptr, reg->size, MADV_DONTNEED);
            mprotect(host_ptr, reg->size, PROT_NONE);
#endif
            if (s_reserved_bytes >= reg->size) s_reserved_bytes -= reg->size;
            if (reg->committed && s_committed_bytes >= reg->size) s_committed_bytes -= reg->size;
            mem_update_page_perm_locked(reg->base_va, reg->size, 0, PAGE_NOACCESS);
            reg->active = 0;
            reg->committed = 0;
            reg->reserved = 0;
        }
        while (s_region_hiwater > 0 && !s_regions[s_region_hiwater - 1].active) {
            s_region_hiwater--;
        }
        return TRUE;
    }

    if (dwFreeType == MEM_DECOMMIT) {
        if (dwSize == 0u) {
            mem_region_t* reg = find_region_exact_locked(lpAddress);
            if (!reg) return FALSE;
            dwSize = reg->size;
        }
        uint64_t start_va = (uint64_t)lpAddress & ~(uint64_t)(GUEST_PAGE_SIZE - 1u);
        uint64_t end_va   = ((uint64_t)lpAddress + (uint64_t)dwSize + (GUEST_PAGE_SIZE - 1u)) & ~(uint64_t)(GUEST_PAGE_SIZE - 1u);
        if (end_va <= start_va || end_va > 0x100000000ULL) return FALSE;
        uint32_t aligned_size = (uint32_t)(end_va - start_va);
        mem_region_t* reg = find_region_containing_locked((uint32_t)start_va, aligned_size);
        if (!reg) return FALSE;

        void* host_ptr = (void*)((uintptr_t)g_mem_base + (uintptr_t)start_va);
#if defined(_WIN32)
        if (!VirtualFree(host_ptr, aligned_size, MEM_DECOMMIT)) return FALSE;
#else
        madvise(host_ptr, aligned_size, MADV_DONTNEED);
        mprotect(host_ptr, aligned_size, PROT_NONE);
#endif
        if (reg->committed) {
            if (s_committed_bytes >= aligned_size) s_committed_bytes -= aligned_size;
            if (start_va == reg->base_va && aligned_size == reg->size) {
                reg->committed = 0;
                reg->protect = PAGE_NOACCESS;
            }
        }
        mem_update_page_perm_locked(start_va, aligned_size, 0, PAGE_NOACCESS);
        return TRUE;
    }

    return FALSE;
}

BOOL skyrecom_virtual_free(skyrecom_gva_t lpAddress, uint32_t dwSize, DWORD dwFreeType) {
    mem_lock();
    BOOL ok = virtual_free_locked(lpAddress, dwSize, dwFreeType);
    mem_unlock();
    return ok;
}

/* Verify [q_start, q_end) is contiguously covered by committed regions satisfying req_mode:
   0 = committed only, 1 = readable, 2 = writable. Returns first region's protect in *out_first_prot. */
static int check_range_coverage_locked(uint64_t q_start, uint64_t q_end, int req_mode, DWORD* out_first_prot) {
    uint64_t cursor = q_start;
    int first = 1;
    while (cursor < q_end) {
        mem_region_t* hit = NULL;
        for (size_t i = 0; i < s_region_hiwater; ++i) {
            if (!s_regions[i].active) continue;
            uint64_t rs = s_regions[i].base_va;
            uint64_t re = rs + s_regions[i].size;
            if (cursor >= rs && cursor < re) {
                hit = &s_regions[i];
                break;
            }
        }
        if (!hit || !hit->committed) return 0;
        if (req_mode == 1 && !protect_allows_read(hit->protect))  return 0;
        if (req_mode == 2 && !protect_allows_write(hit->protect)) return 0;
        if (first && out_first_prot) *out_first_prot = hit->protect;
        first = 0;
        uint64_t next_c = (uint64_t)hit->base_va + (uint64_t)hit->size;
        if (next_c <= cursor) return 0;
        cursor = next_c;
    }
    return 1;
}

static skyrecom_vprotect_hook_t s_vprotect_hook = NULL;

void skyrecom_memory_set_vprotect_hook(skyrecom_vprotect_hook_t hook) {
    __atomic_store_n(&s_vprotect_hook, hook, __ATOMIC_RELEASE);
}

BOOL skyrecom_virtual_protect(skyrecom_gva_t lpAddress, uint32_t dwSize,
                              DWORD flNewProtect, DWORD* lpflOldProtect) {
    if (g_mem_base == 0 || lpAddress < SKYRECOM_MIN_VALID_VA || dwSize == 0u) return FALSE;
    if (!is_valid_win_protect(flNewProtect)) return FALSE;

    uint64_t start_va = (uint64_t)lpAddress & ~(uint64_t)(GUEST_PAGE_SIZE - 1u);
    uint64_t end_va   = ((uint64_t)lpAddress + (uint64_t)dwSize + (GUEST_PAGE_SIZE - 1u)) & ~(uint64_t)(GUEST_PAGE_SIZE - 1u);
    if (end_va <= start_va || end_va > (uint64_t)SKYRECOM_MAX_USER_VA) return FALSE;
    uint32_t aligned_size = (uint32_t)(end_va - start_va);

    mem_lock();
    DWORD prev_prot = PAGE_NOACCESS;
    if (!check_range_coverage_locked(start_va, end_va, 0, &prev_prot)) {
        mem_unlock();
        return FALSE;
    }

    skyrecom_vprotect_hook_t vp_hook = __atomic_load_n(&s_vprotect_hook, __ATOMIC_ACQUIRE);
    if (__builtin_expect(vp_hook != NULL, 0)) {
        mem_unlock();
        vp_hook((uint32_t)start_va, aligned_size, prev_prot, flNewProtect, 0);
        mem_lock();
    }

    void* host_ptr = (void*)((uintptr_t)g_mem_base + (uintptr_t)start_va);
    BOOL ok = FALSE;
#if defined(_WIN32)
    DWORD native_old = 0;
    ok = VirtualProtect(host_ptr, aligned_size, flNewProtect, &native_old);
#else
    ok = (mprotect(host_ptr, aligned_size, win_protect_to_native(flNewProtect)) == 0) ? TRUE : FALSE;
#endif
    if (ok) {
        if (lpflOldProtect) *lpflOldProtect = prev_prot;

        /* Split any active regions overlapping [start_va, end_va) at page boundaries
           so sub-region permissions (e.g. PE sections .text/.rdata/.data/.tls/.reloc)
           are tracked with exact per-subrange fidelity without overwriting siblings! */
        size_t orig_hiwater = s_region_hiwater;
        for (size_t i = 0; i < orig_hiwater; ++i) {
            if (!s_regions[i].active) continue;
            uint64_t rs = s_regions[i].base_va;
            uint64_t re = rs + s_regions[i].size;
            if (re <= start_va || rs >= end_va) continue;

            uint32_t alloc_base = s_regions[i].alloc_base_va;
            DWORD    old_p      = s_regions[i].protect;
            uint8_t  resv       = s_regions[i].reserved;
            uint8_t  comm       = s_regions[i].committed;

            uint64_t mid_s = (rs > start_va) ? rs : start_va;
            uint64_t mid_e = (re < end_va)   ? re : end_va;

            /* Update this slot to hold the overlapping middle sub-region with new protect */
            s_regions[i].base_va       = (uint32_t)mid_s;
            s_regions[i].alloc_base_va = alloc_base;
            s_regions[i].size          = (uint32_t)(mid_e - mid_s);
            s_regions[i].protect       = flNewProtect;

            /* Preserve untouched left prefix [rs, mid_s) with old_p */
            if (rs < mid_s) {
                mem_region_t* left = alloc_region_slot_locked();
                if (left) {
                    left->base_va       = (uint32_t)rs;
                    left->alloc_base_va = alloc_base;
                    left->size          = (uint32_t)(mid_s - rs);
                    left->protect       = old_p;
                    left->reserved      = resv;
                    left->committed     = comm;
                    left->active        = 1;
                }
            }

            /* Preserve untouched right suffix [mid_e, re) with old_p */
            if (mid_e < re) {
                mem_region_t* right = alloc_region_slot_locked();
                if (right) {
                    right->base_va       = (uint32_t)mid_e;
                    right->alloc_base_va = alloc_base;
                    right->size          = (uint32_t)(re - mid_e);
                    right->protect       = old_p;
                    right->reserved      = resv;
                    right->committed     = comm;
                    right->active        = 1;
                }
            }
        }
        mem_update_page_perm_locked(start_va, aligned_size, 1, flNewProtect);
    }
    mem_unlock();
    if (ok && __builtin_expect(vp_hook != NULL, 0)) {
        vp_hook((uint32_t)start_va, aligned_size, prev_prot, flNewProtect, 1);
    }
    return ok;
}

int skyrecom_memory_is_readable(skyrecom_gva_t va, uint32_t size) {
    if (__builtin_expect(g_mem_base == 0 || va < SKYRECOM_MIN_VALID_VA || size == 0u, 0)) return 0;
    uint64_t q_end = (uint64_t)va + (uint64_t)size;
    if (__builtin_expect(q_end > 0x100000000ULL, 0)) return 0;
    uint32_t p0 = va >> 12;
    uint32_t p1 = (uint32_t)((q_end - 1ULL) >> 12);
    if (__builtin_expect(p0 == p1, 1)) {
        return (__atomic_load_n(&s_page_perm[p0], __ATOMIC_ACQUIRE) & MEM_PERM_READ) ? 1 : 0;
    }
    for (uint32_t p = p0; p <= p1; ++p) {
        if ((__atomic_load_n(&s_page_perm[p], __ATOMIC_ACQUIRE) & MEM_PERM_READ) == 0u) return 0;
    }
    return 1;
}

int skyrecom_memory_is_writable(skyrecom_gva_t va, uint32_t size) {
    if (__builtin_expect(g_mem_base == 0 || va < SKYRECOM_MIN_VALID_VA || size == 0u, 0)) return 0;
    uint64_t q_end = (uint64_t)va + (uint64_t)size;
    if (__builtin_expect(q_end > 0x100000000ULL, 0)) return 0;
    uint32_t p0 = va >> 12;
    uint32_t p1 = (uint32_t)((q_end - 1ULL) >> 12);
    if (__builtin_expect(p0 == p1, 1)) {
        return (__atomic_load_n(&s_page_perm[p0], __ATOMIC_ACQUIRE) & MEM_PERM_WRITE) ? 1 : 0;
    }
    for (uint32_t p = p0; p <= p1; ++p) {
        if ((__atomic_load_n(&s_page_perm[p], __ATOMIC_ACQUIRE) & MEM_PERM_WRITE) == 0u) return 0;
    }
    return 1;
}

uint32_t skyrecom_memory_query_perm_span(skyrecom_gva_t page_va, uint32_t max_bytes,
                                         int* out_r, int* out_w) {
    if (out_r) *out_r = 0;
    if (out_w) *out_w = 0;
    if (__builtin_expect(g_mem_base == 0 || max_bytes < 0x1000u, 0)) return 0u;
    uint32_t p0 = page_va >> 12;
    if (__builtin_expect(p0 >= MEM_PAGE_COUNT, 0)) return 0u;
    uint32_t max_pages = max_bytes >> 12;
    uint32_t p_end = (max_pages > MEM_PAGE_COUNT - p0) ? MEM_PAGE_COUNT : (p0 + max_pages);

    uint8_t base_bits = (page_va < SKYRECOM_MIN_VALID_VA)
                        ? 0u
                        : __atomic_load_n(&s_page_perm[p0], __ATOMIC_ACQUIRE);
    if (out_r) *out_r = (base_bits & MEM_PERM_READ) ? 1 : 0;
    if (out_w) *out_w = (base_bits & MEM_PERM_WRITE) ? 1 : 0;

    if (page_va < SKYRECOM_MIN_VALID_VA) {
        uint32_t min_p = SKYRECOM_MIN_VALID_VA >> 12;
        uint32_t stop_p = (min_p < p_end) ? min_p : p_end;
        return (stop_p - p0) << 12;
    }

    uint32_t p = p0 + 1u;
    /* Align to 8-byte boundary for 64-bit word scanning (8 pages / 32 KiB per iteration) */
    while (p < p_end && (p & 7u) != 0u) {
        if (s_page_perm[p] != base_bits) return (p - p0) << 12;
        ++p;
    }
    if (p + 8u <= p_end) {
        uint64_t want8 = (uint64_t)base_bits * 0x0101010101010101ULL;
        while (p + 8u <= p_end) {
            uint64_t w8;
            memcpy(&w8, &s_page_perm[p], 8);
            if (w8 != want8) break;
            p += 8u;
        }
    }
    while (p < p_end && s_page_perm[p] == base_bits) {
        ++p;
    }
    return (p - p0) << 12;
}

DWORD skyrecom_memory_query_protect(skyrecom_gva_t va) {
    if (g_mem_base == 0 || va < SKYRECOM_MIN_VALID_VA) return PAGE_NOACCESS;
    mem_lock();
    mem_region_t* reg = find_region_containing_locked(va, 1u);
    DWORD prot = (reg && reg->committed) ? reg->protect : PAGE_NOACCESS;
    mem_unlock();
    return prot;
}

size_t skyrecom_memory_get_committed_bytes(void) {
    mem_lock();
    size_t v = s_committed_bytes;
    mem_unlock();
    return v;
}

size_t skyrecom_memory_get_reserved_bytes(void) {
    mem_lock();
    size_t v = s_reserved_bytes;
    mem_unlock();
    return v;
}

/* ============================================================================
 * Consolidated Win32 Multi-Heap Subsystem
 *   - Small/medium blocks (<= 16 KiB): O(1) segregated 256 KiB slab sub-allocator
 *     indexed via direct 64 KiB directory (s_slab_dir[va >> 16]).
 *   - Large blocks (> 16 KiB): direct VirtualAlloc + O(1) backward-shift hash table.
 * ============================================================================ */

static inline uint32_t hash_va(uint32_t va) {
    va ^= va >> 16;
    va *= 0x7FEB352Du;
    va ^= va >> 15;
    va *= 0x846CA68Bu;
    va ^= va >> 16;
    return va & HEAP_HASH_MASK;
}

static inline int heap_size_to_class(uint32_t eff_bytes) {
    if (eff_bytes <= 32u) return 0;
    if (eff_bytes > HEAP_SLAB_MAX_BYTES) return -1;
    uint32_t v = eff_bytes - 1u;
    int bits = 32 - __builtin_clz(v);
    return bits - 5;
}

static guest_heap_t* find_heap_locked(skyrecom_ghandle_t hHeap) {
    /* Ensure process heap exists even if caller bypassed skyrecom_memory_init (e.g. Unicorn test) */
    if (__builtin_expect(!s_heaps[0].active, 0)) {
        init_process_heap_locked();
    }
    if (__builtin_expect(hHeap == SKYRECOM_PROCESS_HEAP_HANDLE, 1)) {
        return &s_heaps[0];
    }
    /* O(1) direct index for standard non-recycled handles (0x10000000 | (idx + 1)) */
    uint32_t idx = (hHeap & 0x0FFFFFFFu) - 1u;
    if (__builtin_expect(idx < (uint32_t)MAX_HEAPS && s_heaps[idx].active && s_heaps[idx].handle == hHeap, 1)) {
        return &s_heaps[idx];
    }
    for (int i = 1; i < MAX_HEAPS; ++i) {
        if (s_heaps[i].active && s_heaps[i].handle == hHeap) {
            return &s_heaps[i];
        }
    }
    return NULL;
}

static heap_block_slot_t* heap_block_find_locked(skyrecom_gva_t va, uint32_t* out_pos) {
    if (va < SKYRECOM_MIN_VALID_VA) return NULL;
    uint32_t idx = hash_va(va);
    for (uint32_t probe = 0; probe < HEAP_HASH_BUCKETS; ++probe) {
        uint32_t pos = (idx + probe) & HEAP_HASH_MASK;
        heap_block_slot_t* s = &s_heap_blocks[pos];
        if (s->state == 0) return NULL;
        if (s->va == va) {
            if (out_pos) *out_pos = pos;
            return s;
        }
    }
    return NULL;
}

static int heap_block_insert_locked(skyrecom_gva_t va, uint32_t req_size,
                                    uint32_t mapped_size, skyrecom_ghandle_t heap_handle) {
    if (s_heap_block_count >= (HEAP_HASH_BUCKETS - 1024u)) return -1;
    uint32_t idx = hash_va(va);
    for (uint32_t probe = 0; probe < HEAP_HASH_BUCKETS; ++probe) {
        heap_block_slot_t* s = &s_heap_blocks[(idx + probe) & HEAP_HASH_MASK];
        if (s->state == 0) {
            s->va = va;
            s->req_size = req_size;
            s->mapped_size = mapped_size;
            s->heap_handle = heap_handle;
            s->state = 1;
            s_heap_block_count++;
            return 0;
        }
        if (s->va == va) {
            s->req_size = req_size;
            s->mapped_size = mapped_size;
            s->heap_handle = heap_handle;
            return 0;
        }
    }
    return -1;
}

static void heap_block_remove_pos_locked(uint32_t pos) {
    uint32_t cur = pos;
    uint32_t next = (cur + 1u) & HEAP_HASH_MASK;
    while (s_heap_blocks[next].state == 1) {
        uint32_t home = hash_va(s_heap_blocks[next].va);
        if (((cur - home) & HEAP_HASH_MASK) < ((next - home) & HEAP_HASH_MASK)) {
            s_heap_blocks[cur] = s_heap_blocks[next];
            cur = next;
        }
        next = (next + 1u) & HEAP_HASH_MASK;
    }
    s_heap_blocks[cur].state = 0;
    s_heap_blocks[cur].va = 0u;
    if (s_heap_block_count > 0u) s_heap_block_count--;
}

/* --- Slab List Helpers --- */

static void slab_list_push_locked(guest_heap_t* heap, int32_t slab_idx) {
    heap_slab_t* slab = &s_slabs[slab_idx];
    if (slab->in_partial_list) return;
    int32_t head = heap->class_head[slab->class_idx];
    slab->prev_idx = -1;
    slab->next_idx = head;
    if (head >= 0) {
        s_slabs[head].prev_idx = slab_idx;
    }
    heap->class_head[slab->class_idx] = slab_idx;
    slab->in_partial_list = 1;
}

static void slab_list_remove_locked(guest_heap_t* heap, int32_t slab_idx) {
    heap_slab_t* slab = &s_slabs[slab_idx];
    if (!slab->in_partial_list) return;
    if (slab->prev_idx >= 0) {
        s_slabs[slab->prev_idx].next_idx = slab->next_idx;
    } else {
        heap->class_head[slab->class_idx] = slab->next_idx;
    }
    if (slab->next_idx >= 0) {
        s_slabs[slab->next_idx].prev_idx = slab->prev_idx;
    }
    slab->prev_idx = -1;
    slab->next_idx = -1;
    slab->in_partial_list = 0;
}

static void slab_destroy_locked(guest_heap_t* heap, int32_t slab_idx) {
    heap_slab_t* slab = &s_slabs[slab_idx];
    if (!slab->active) return;
    if (heap) {
        slab_list_remove_locked(heap, slab_idx);
    }
    uint32_t dir0 = slab->base_va >> 16;
    for (uint32_t k = 0; k < HEAP_SLAB_GRAN_CNT; ++k) {
        if (dir0 + k < 65536u && s_slab_dir[dir0 + k] == (uint16_t)(slab_idx + 1)) {
            s_slab_dir[dir0 + k] = 0u;
        }
    }
    virtual_free_locked(slab->base_va, 0u, MEM_RELEASE);
    free(slab->free_stack);
    free(slab->req_size);
    slab->free_stack = NULL;
    slab->req_size = NULL;
    slab->active = 0;
    if (s_slab_active_cnt > 0u) s_slab_active_cnt--;
    while (s_slab_hiwater > 0u && !s_slabs[s_slab_hiwater - 1u].active) {
        s_slab_hiwater--;
    }
}

static int32_t slab_create_locked(guest_heap_t* heap, int cls) {
    int32_t slab_idx = -1;
    for (uint32_t i = 0; i < s_slab_hiwater; ++i) {
        if (!s_slabs[i].active) {
            slab_idx = (int32_t)i;
            break;
        }
    }
    if (slab_idx < 0) {
        if (s_slab_hiwater >= HEAP_SLAB_MAX_SLABS) return -1;
        slab_idx = (int32_t)(s_slab_hiwater++);
    }

    uint32_t slot_size = 32u << (uint32_t)cls;
    uint16_t slot_count = (uint16_t)(HEAP_SLAB_SIZE / slot_size);

    uint16_t* fstack = (uint16_t*)malloc((size_t)slot_count * sizeof(uint16_t));
    uint32_t* rsizes = (uint32_t*)malloc((size_t)slot_count * sizeof(uint32_t));
    if (!fstack || !rsizes) {
        free(fstack);
        free(rsizes);
        return -1;
    }

    skyrecom_gva_t base_va = virtual_alloc_locked(0u, HEAP_SLAB_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (base_va == 0u) {
        free(fstack);
        free(rsizes);
        return -1;
    }

    for (uint16_t i = 0; i < slot_count; ++i) {
        fstack[i] = (uint16_t)(slot_count - 1u - i);
        rsizes[i] = HEAP_SLAB_SLOT_FREE;
    }

    heap_slab_t* slab = &s_slabs[slab_idx];
    slab->base_va         = base_va;
    slab->heap_handle     = heap->handle;
    slab->slot_size       = slot_size;
    slab->slot_count      = slot_count;
    slab->live_count      = 0u;
    slab->free_top        = slot_count;
    slab->class_idx       = (uint8_t)cls;
    slab->in_partial_list = 0;
    slab->prev_idx        = -1;
    slab->next_idx        = -1;
    slab->free_stack      = fstack;
    slab->req_size        = rsizes;
    slab->active          = 1;
    s_slab_active_cnt++;

    uint32_t dir0 = base_va >> 16;
    for (uint32_t k = 0; k < HEAP_SLAB_GRAN_CNT; ++k) {
        s_slab_dir[dir0 + k] = (uint16_t)(slab_idx + 1);
    }

    slab_list_push_locked(heap, slab_idx);
    return slab_idx;
}

static skyrecom_gva_t heap_alloc_backing_locked(guest_heap_t* heap, DWORD dwFlags,
                                                uint32_t dwBytes, uint32_t alloc_bytes) {
    int cls = heap_size_to_class(alloc_bytes);
    if (cls >= 0) {
        int32_t slab_idx = heap->class_head[cls];
        if (slab_idx < 0) {
            slab_idx = slab_create_locked(heap, cls);
            if (slab_idx < 0) return 0u;
        }
        heap_slab_t* slab = &s_slabs[slab_idx];
        uint16_t slot = slab->free_stack[--slab->free_top];
        slab->req_size[slot] = dwBytes;
        slab->live_count++;
        if (slab->free_top == 0u) {
            slab_list_remove_locked(heap, slab_idx);
        }
        skyrecom_gva_t va = slab->base_va + (uint32_t)slot * slab->slot_size;
        if (dwFlags & SKYRECOM_HEAP_ZERO_MEMORY) {
            memset((void*)((uintptr_t)g_mem_base + (uintptr_t)va), 0, (size_t)slab->slot_size);
        }
        return va;
    }

    /* Large block (> 16 KiB): try medium-block reuse cache first (zero mprotect/page-faults!),
     * otherwise direct VirtualAlloc + backward-shift hash table */
    uint64_t mapped_64 = ((uint64_t)alloc_bytes + (GUEST_PAGE_SIZE - 1u)) & ~(uint64_t)(GUEST_PAGE_SIZE - 1u);
    if (mapped_64 > 0x70000000ULL) return 0u;

    skyrecom_gva_t va = 0u;
    if (mapped_64 <= HEAP_MED_BLOCK_MAX_SIZE && s_med_cache_count > 0) {
        uint32_t want = (uint32_t)mapped_64;
        for (int i = s_med_cache_count - 1; i >= 0; --i) {
            if (s_med_cache[i].mapped_size == want) {
                va = s_med_cache[i].va;
                s_med_cache[i] = s_med_cache[--s_med_cache_count];
                if (s_med_cache_bytes >= want) s_med_cache_bytes -= want;
                else s_med_cache_bytes = 0u;
                break;
            }
        }
    }
    if (va == 0u) {
        va = virtual_alloc_locked(0u, (uint32_t)mapped_64, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (va == 0u) return 0u;
    }

    if (heap_block_insert_locked(va, dwBytes, (uint32_t)mapped_64, heap->handle) != 0) {
        virtual_free_locked(va, 0u, MEM_RELEASE);
        return 0u;
    }

    if (dwFlags & SKYRECOM_HEAP_ZERO_MEMORY) {
        memset((void*)((uintptr_t)g_mem_base + (uintptr_t)va), 0, (size_t)mapped_64);
    }
    return va;
}

static int slab_lookup_locked(skyrecom_ghandle_t hHeap, skyrecom_gva_t lpMem,
                              int32_t* out_slab_idx, uint16_t* out_slot) {
    uint16_t sid = s_slab_dir[lpMem >> 16];
    if (sid == 0u) return 0;
    int32_t idx = (int32_t)(sid - 1u);
    if (idx < 0 || (uint32_t)idx >= HEAP_SLAB_MAX_SLABS) return -1;
    heap_slab_t* slab = &s_slabs[idx];
    if (!slab->active || slab->heap_handle != hHeap) return -1;
    if (lpMem < slab->base_va) return -1;
    uint32_t off = lpMem - slab->base_va;
    if (off >= HEAP_SLAB_SIZE || (off & (slab->slot_size - 1u)) != 0u) return -1;
    uint16_t slot = (uint16_t)(off / slab->slot_size);
    if (slab->req_size[slot] == HEAP_SLAB_SLOT_FREE) return -1;
    *out_slab_idx = idx;
    *out_slot = slot;
    return 1;
}

static void slab_release_slot_locked(guest_heap_t* heap, int32_t slab_idx, uint16_t slot) {
    heap_slab_t* slab = &s_slabs[slab_idx];
    int was_full = (slab->free_top == 0u);
    slab->req_size[slot] = HEAP_SLAB_SLOT_FREE;
    slab->free_stack[slab->free_top++] = slot;
    slab->live_count--;
    if (slab->live_count == 0u) {
        /* Keep at most 1 hot empty slab per size class on active heaps (process + DLL CRT heaps,
         * guarded under 512 MiB committed RAM) to eliminate 256 KiB mprotect TLB-shootdown ping-pong! */
        int keep_hot = (heap->handle == SKYRECOM_PROCESS_HEAP_HANDLE ||
                        s_committed_bytes < (512u * 1024u * 1024u)) &&
                       (was_full ? (heap->class_head[slab->class_idx] < 0)
                                 : (slab->prev_idx < 0 && slab->next_idx < 0));
        if (keep_hot) {
            if (was_full) slab_list_push_locked(heap, slab_idx);
        } else {
            slab_destroy_locked(heap, slab_idx);
        }
    } else if (was_full) {
        slab_list_push_locked(heap, slab_idx);
    }
}

skyrecom_ghandle_t skyrecom_get_process_heap(void) {
    mem_lock();
    if (!s_heaps[0].active) init_process_heap_locked();
    mem_unlock();
    return SKYRECOM_PROCESS_HEAP_HANDLE;
}

skyrecom_ghandle_t skyrecom_heap_create(DWORD flOptions, uint32_t dwInitialSize, uint32_t dwMaximumSize) {
    if (dwMaximumSize != 0u && dwInitialSize > dwMaximumSize) return 0u;
    if (dwMaximumSize > 0x70000000u || dwInitialSize > 0x70000000u) return 0u;

    mem_lock();
    if (!s_heaps[0].active) init_process_heap_locked();
    for (int i = 1; i < MAX_HEAPS; ++i) {
        if (!s_heaps[i].active) {
            skyrecom_ghandle_t h = 0x10000000u | (s_next_heap_id++);
            s_heaps[i].handle = h;
            s_heaps[i].options = flOptions;
            s_heaps[i].max_size = dwMaximumSize;
            s_heaps[i].allocated_bytes = 0;
            s_heaps[i].live_blocks = 0;
            init_heap_class_heads(&s_heaps[i]);
            s_heaps[i].active = 1;
            mem_unlock();
            return h;
        }
    }
    mem_unlock();
    return 0u;
}

BOOL skyrecom_heap_destroy(skyrecom_ghandle_t hHeap) {
    /* Win32 contract: cannot destroy the default process heap */
    if (hHeap == 0u || hHeap == SKYRECOM_PROCESS_HEAP_HANDLE) return FALSE;

    mem_lock();
    guest_heap_t* heap = find_heap_locked(hHeap);
    if (!heap) {
        mem_unlock();
        return FALSE;
    }

    /* Release all slabs owned by this heap */
    uint32_t hi = s_slab_hiwater;
    for (uint32_t i = 0; i < hi; ++i) {
        if (s_slabs[i].active && s_slabs[i].heap_handle == hHeap) {
            slab_destroy_locked(heap, (int32_t)i);
        }
    }

    /* Release all large blocks owned by this heap (backward-shift safe scan) */
    uint32_t i = 0;
    while (i < HEAP_HASH_BUCKETS) {
        if (s_heap_blocks[i].state == 1 && s_heap_blocks[i].heap_handle == hHeap) {
            skyrecom_gva_t va = s_heap_blocks[i].va;
            heap_block_remove_pos_locked(i);
            virtual_free_locked(va, 0, MEM_RELEASE);
            /* Do NOT increment i: backward-shift may have moved another entry into slot i */
        } else {
            ++i;
        }
    }

    init_heap_class_heads(heap);
    heap->active = 0;
    heap->live_blocks = 0;
    heap->allocated_bytes = 0;
    mem_unlock();
    return TRUE;
}

skyrecom_gva_t skyrecom_heap_alloc(skyrecom_ghandle_t hHeap, DWORD dwFlags, uint32_t dwBytes) {
    /* Low-RAM OOM guard (Exynos 9610 / 4 GB Helio G99): reject anomalous >512 MiB single heap
     * allocations cleanly before they exhaust Android physical RAM / trigger OOM kill. */
    if (__builtin_expect(dwBytes > 0x20000000u, 0)) {
        static uint32_t s_anom_logs = 0u;
        if (__atomic_fetch_add(&s_anom_logs, 1u, __ATOMIC_RELAXED) < 8u) {
            fprintf(stderr, "[SKYRECOM:MEM:GUARD] Rejected anomalous HeapAlloc(req=%u B)\n", dwBytes);
        }
        return 0u;
    }
    if (g_mem_base == 0) {
        if (skyrecom_memory_init() != 0) return 0u;
    }

    mem_lock();
    guest_heap_t* heap = find_heap_locked(hHeap);
    if (!heap) {
        mem_unlock();
        return 0u;
    }

    uint32_t alloc_bytes = (dwBytes == 0u) ? 16u : dwBytes;
    if (heap->max_size != 0u && (heap->allocated_bytes + (uint64_t)alloc_bytes > (uint64_t)heap->max_size)) {
        mem_unlock();
        return 0u;
    }

    skyrecom_gva_t va = heap_alloc_backing_locked(heap, dwFlags, dwBytes, alloc_bytes);
    if (va == 0u) {
        static uint32_t s_heap_oom_logs = 0u;
        if (__atomic_fetch_add(&s_heap_oom_logs, 1u, __ATOMIC_RELAXED) < 16u) {
            fprintf(stderr, "[SKYRECOM:MEM:OOM] HeapAlloc failed (req=%u B heap=0x%08X live=%u slabs=%u large=%u commit=%zuM)\n",
                    dwBytes, hHeap, heap->live_blocks, s_slab_active_cnt, s_heap_block_count, s_committed_bytes >> 20);
        }
        mem_unlock();
        return 0u;
    }

    heap->allocated_bytes += alloc_bytes;
    heap->live_blocks++;
    mem_unlock();
    return va;
}

skyrecom_gva_t skyrecom_heap_realloc(skyrecom_ghandle_t hHeap, DWORD dwFlags,
                                     skyrecom_gva_t lpMem, uint32_t dwBytes) {
    /* Win32 contract: lpMem == NULL is invalid; excessive size fails without touching lpMem */
    if (lpMem < SKYRECOM_MIN_VALID_VA || dwBytes > 0x70000000u) return 0u;

    mem_lock();
    guest_heap_t* heap = find_heap_locked(hHeap);
    if (!heap) {
        mem_unlock();
        return 0u;
    }

    uint32_t new_eff = (dwBytes == 0u) ? 16u : dwBytes;

    /* Fast path: check slab directory first */
    int32_t slab_idx = -1;
    uint16_t slot = 0u;
    int sr = slab_lookup_locked(hHeap, lpMem, &slab_idx, &slot);
    if (sr < 0) {
        mem_unlock();
        return 0u;
    }
    if (sr > 0) {
        heap_slab_t* slab = &s_slabs[slab_idx];
        uint32_t old_req = slab->req_size[slot];
        uint32_t old_eff = (old_req == 0u) ? 16u : old_req;

        if (heap->max_size != 0u) {
            uint64_t projected = (heap->allocated_bytes >= old_eff)
                                 ? (heap->allocated_bytes - old_eff + new_eff)
                                 : new_eff;
            if (projected > (uint64_t)heap->max_size) {
                mem_unlock();
                return 0u; /* Original allocation untouched! */
            }
        }

        if (new_eff <= slab->slot_size) {
            if (dwBytes > old_req && (dwFlags & SKYRECOM_HEAP_ZERO_MEMORY)) {
                uint8_t* p = (uint8_t*)((uintptr_t)g_mem_base + (uintptr_t)lpMem);
                memset(p + old_req, 0, dwBytes - old_req);
            }
            slab->req_size[slot] = dwBytes;
            if (heap->allocated_bytes >= old_eff) heap->allocated_bytes -= old_eff;
            heap->allocated_bytes += new_eff;
            mem_unlock();
            return lpMem;
        }

        if (dwFlags & SKYRECOM_HEAP_REALLOC_IN_PLACE_ONLY) {
            mem_unlock();
            return 0u; /* Original allocation untouched! */
        }

        skyrecom_gva_t new_va = heap_alloc_backing_locked(heap, 0u, dwBytes, new_eff);
        if (new_va == 0u) {
            mem_unlock();
            return 0u;
        }

        uint8_t* src = (uint8_t*)((uintptr_t)g_mem_base + (uintptr_t)lpMem);
        uint8_t* dst = (uint8_t*)((uintptr_t)g_mem_base + (uintptr_t)new_va);
        uint32_t copy_bytes = (old_req < dwBytes) ? old_req : dwBytes;
        if (copy_bytes > 0u) memcpy(dst, src, copy_bytes);
        if (dwBytes > old_req && (dwFlags & SKYRECOM_HEAP_ZERO_MEMORY)) {
            memset(dst + old_req, 0, dwBytes - old_req);
        }

        slab_release_slot_locked(heap, slab_idx, slot);
        if (heap->allocated_bytes >= old_eff) heap->allocated_bytes -= old_eff;
        heap->allocated_bytes += new_eff;
        mem_unlock();
        return new_va;
    }

    /* Large block path (> 16 KiB) */
    uint32_t old_pos = 0u;
    heap_block_slot_t* ent = heap_block_find_locked(lpMem, &old_pos);
    if (!ent || ent->heap_handle != hHeap) {
        mem_unlock();
        return 0u;
    }

    uint32_t old_req    = ent->req_size;
    uint32_t old_mapped = ent->mapped_size;
    uint32_t old_eff    = (old_req == 0u) ? 16u : old_req;

    /* Check heap max_size BEFORE modifying anything */
    if (heap->max_size != 0u) {
        uint64_t projected = (heap->allocated_bytes >= old_eff)
                             ? (heap->allocated_bytes - old_eff + new_eff)
                             : new_eff;
        if (projected > (uint64_t)heap->max_size) {
            mem_unlock();
            return 0u; /* Original allocation untouched! */
        }
    }

    /* Fast path: fits inside already-mapped pages (in-place shrink or small grow) */
    if (new_eff <= old_mapped) {
        if (dwBytes > old_req && (dwFlags & SKYRECOM_HEAP_ZERO_MEMORY)) {
            uint8_t* p = (uint8_t*)((uintptr_t)g_mem_base + (uintptr_t)lpMem);
            memset(p + old_req, 0, dwBytes - old_req);
        }
        ent->req_size = dwBytes;
        if (heap->allocated_bytes >= old_eff) heap->allocated_bytes -= old_eff;
        heap->allocated_bytes += new_eff;
        mem_unlock();
        return lpMem;
    }

    /* Cannot grow in place if HEAP_REALLOC_IN_PLACE_ONLY was requested */
    if (dwFlags & SKYRECOM_HEAP_REALLOC_IN_PLACE_ONLY) {
        mem_unlock();
        return 0u; /* Original allocation untouched! */
    }

    skyrecom_gva_t new_va = heap_alloc_backing_locked(heap, 0u, dwBytes, new_eff);
    if (new_va == 0u) {
        /* Allocation failed: original block MUST remain intact! */
        mem_unlock();
        return 0u;
    }

    uint8_t* src = (uint8_t*)((uintptr_t)g_mem_base + (uintptr_t)lpMem);
    uint8_t* dst = (uint8_t*)((uintptr_t)g_mem_base + (uintptr_t)new_va);
    uint32_t copy_bytes = (old_req < dwBytes) ? old_req : dwBytes;
    if (copy_bytes > 0u) {
        memcpy(dst, src, copy_bytes);
    }
    if (dwBytes > old_req && (dwFlags & SKYRECOM_HEAP_ZERO_MEMORY)) {
        memset(dst + old_req, 0, dwBytes - old_req);
    }

    /* Re-locate old slot (insert did not move it, but re-lookup is O(1) and safe) */
    if (heap_block_find_locked(lpMem, &old_pos) != NULL) {
        heap_block_remove_pos_locked(old_pos);
    }
    virtual_free_locked(lpMem, 0u, MEM_RELEASE);

    if (heap->allocated_bytes >= old_eff) heap->allocated_bytes -= old_eff;
    heap->allocated_bytes += new_eff;
    mem_unlock();
    return new_va;
}

uint32_t skyrecom_heap_size(skyrecom_ghandle_t hHeap, DWORD dwFlags, skyrecom_gva_t lpMem) {
    (void)dwFlags;
    if (lpMem < SKYRECOM_MIN_VALID_VA) return (uint32_t)-1;
    mem_lock();
    guest_heap_t* heap = find_heap_locked(hHeap);
    if (!heap) {
        mem_unlock();
        return (uint32_t)-1;
    }
    int32_t slab_idx = -1;
    uint16_t slot = 0u;
    int sr = slab_lookup_locked(hHeap, lpMem, &slab_idx, &slot);
    if (sr != 0) {
        uint32_t sz = (sr > 0) ? s_slabs[slab_idx].req_size[slot] : (uint32_t)-1;
        mem_unlock();
        return sz;
    }
    heap_block_slot_t* ent = heap_block_find_locked(lpMem, NULL);
    uint32_t sz = (ent && ent->heap_handle == hHeap) ? ent->req_size : (uint32_t)-1;
    mem_unlock();
    return sz;
}

BOOL skyrecom_heap_free(skyrecom_ghandle_t hHeap, DWORD dwFlags, skyrecom_gva_t lpMem) {
    (void)dwFlags;
    /* Win32 contract: HeapFree(hHeap, 0, NULL) succeeds and returns TRUE */
    if (lpMem == 0u) return TRUE;
    if (lpMem < SKYRECOM_MIN_VALID_VA) return FALSE;

    mem_lock();
    guest_heap_t* heap = find_heap_locked(hHeap);
    if (!heap) {
        mem_unlock();
        return FALSE;
    }

    int32_t slab_idx = -1;
    uint16_t slot = 0u;
    int sr = slab_lookup_locked(hHeap, lpMem, &slab_idx, &slot);
    if (sr < 0) {
        mem_unlock();
        return FALSE; /* Invalid, wrong heap, misaligned, or double-free */
    }
    if (sr > 0) {
        uint32_t req = s_slabs[slab_idx].req_size[slot];
        uint32_t eff = (req == 0u) ? 16u : req;
        slab_release_slot_locked(heap, slab_idx, slot);
        if (heap->allocated_bytes >= eff) heap->allocated_bytes -= eff;
        if (heap->live_blocks > 0u) heap->live_blocks--;
        mem_unlock();
        return TRUE;
    }

    uint32_t pos = 0u;
    heap_block_slot_t* ent = heap_block_find_locked(lpMem, &pos);
    if (!ent || ent->heap_handle != hHeap) {
        mem_unlock();
        return FALSE; /* Invalid or double-free or wrong heap -> FALSE */
    }

    uint32_t eff = (ent->req_size == 0u) ? 16u : ent->req_size;
    uint32_t mapped = ent->mapped_size;
    heap_block_remove_pos_locked(pos);
    if (heap->allocated_bytes >= eff) heap->allocated_bytes -= eff;
    if (heap->live_blocks > 0u) heap->live_blocks--;
    if (mapped <= HEAP_MED_BLOCK_MAX_SIZE &&
        s_med_cache_count < HEAP_MED_CACHE_SLOTS &&
        s_med_cache_bytes + mapped <= HEAP_MED_CACHE_MAX_BYTES &&
        s_committed_bytes < (512u * 1024u * 1024u)) {
        s_med_cache[s_med_cache_count].va = lpMem;
        s_med_cache[s_med_cache_count].mapped_size = mapped;
        s_med_cache_count++;
        s_med_cache_bytes += mapped;
    } else {
        virtual_free_locked(lpMem, 0u, MEM_RELEASE);
    }
    mem_unlock();
    return TRUE;
}

int skyrecom_memory_describe_va_lockfree(skyrecom_gva_t va, uint32_t* out_base,
                                         uint32_t* out_size, uint32_t* out_prot,
                                         int* out_committed) {
    size_t hi = __atomic_load_n(&s_region_hiwater, __ATOMIC_ACQUIRE);
    if (hi > MAX_MEM_REGIONS) hi = MAX_MEM_REGIONS;
    for (size_t i = 0; i < hi; ++i) {
        if (!s_regions[i].active) continue;
        uint32_t b = s_regions[i].base_va;
        uint32_t s = s_regions[i].size;
        if (va >= b && (uint64_t)va < (uint64_t)b + (uint64_t)s) {
            if (out_base)      *out_base      = b;
            if (out_size)      *out_size      = s;
            if (out_prot)      *out_prot      = (uint32_t)s_regions[i].protect;
            if (out_committed) *out_committed = (int)s_regions[i].committed;
            return 1;
        }
    }
    return 0;
}
