#ifndef SKYRECOM_MEMORY_H
#define SKYRECOM_MEMORY_H

#include "types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Explicit Address Domain Separation (never implicitly truncate 64-bit host pointers) */
typedef uint32_t skyrecom_gva_t;     /* 32-bit Guest Virtual Address */
typedef uint32_t skyrecom_rva_t;     /* 32-bit PE Relative Virtual Address */
typedef uint32_t skyrecom_ghandle_t; /* 32-bit Guest Win32 Handle */

#define SKYRECOM_GUEST_PAGE_SIZE   0x00001000u
#define SKYRECOM_GUEST_ALLOC_GRAN  0x00010000u
#define SKYRECOM_MIN_VALID_VA      0x00010000u /* NULL page 0x00000000..0x0000FFFF is ALWAYS unmapped */
#define SKYRECOM_MAX_USER_VA       0xFFFF0000u

#define SKYRECOM_HEAP_NO_SERIALIZE          0x00000001u
#define SKYRECOM_HEAP_GENERATE_EXCEPTIONS   0x00000004u
#define SKYRECOM_HEAP_ZERO_MEMORY           0x00000008u
#define SKYRECOM_HEAP_REALLOC_IN_PLACE_ONLY 0x00000010u

#define SKYRECOM_PROCESS_HEAP_HANDLE 0x10000001u

/* Global 4GB guest virtual address base pointer (ptrdiff_t matches recomp_types.h) */
extern ptrdiff_t g_mem_base;
#if defined(__aarch64__) && !defined(_WIN32)
/* Wave 2: Hidden PC-relative mirror inside libTESV.so for zero-GOT AOT prologues */
extern ptrdiff_t g_skyrecom_mem_base_local __attribute__((visibility("hidden")));
#endif

/* Initialization and shutdown of the 4GB guest virtual address space + heap subsystem */
int  skyrecom_memory_init(void);
void skyrecom_memory_cleanup(void);

/* Region validation queries */
int   skyrecom_memory_is_readable(skyrecom_gva_t va, uint32_t size);
int   skyrecom_memory_is_writable(skyrecom_gva_t va, uint32_t size);
DWORD skyrecom_memory_query_protect(skyrecom_gva_t va);

/* Explicit Address Translation Helpers */
static inline void* guest_to_host(skyrecom_gva_t va) {
    if (g_mem_base == 0 || va < SKYRECOM_MIN_VALID_VA) return NULL;
    return (void*)((uintptr_t)g_mem_base + (uintptr_t)va);
}

static inline void* guest_to_host_checked(skyrecom_gva_t va, uint32_t size, int require_write) {
    if (g_mem_base == 0 || va < SKYRECOM_MIN_VALID_VA || size == 0u) return NULL;
    if ((uint64_t)va + (uint64_t)size > 0x100000000ULL) return NULL;
    if (require_write ? !skyrecom_memory_is_writable(va, size) : !skyrecom_memory_is_readable(va, size)) {
        return NULL;
    }
    return (void*)((uintptr_t)g_mem_base + (uintptr_t)va);
}

static inline int host_to_guest_checked(const void* ptr, skyrecom_gva_t* out_va) {
    if (g_mem_base == 0 || ptr == NULL || out_va == NULL) return 0;
    uintptr_t base = (uintptr_t)g_mem_base;
    uintptr_t p = (uintptr_t)ptr;
    if (p < base + SKYRECOM_MIN_VALID_VA || p >= base + 0x100000000ULL) return 0;
    *out_va = (skyrecom_gva_t)(p - base);
    return 1;
}

static inline skyrecom_gva_t host_to_guest(const void* ptr) {
    skyrecom_gva_t va = 0;
    return host_to_guest_checked(ptr, &va) ? va : 0u;
}

/* Win32 Virtual Memory Management Contract */
skyrecom_gva_t skyrecom_virtual_alloc(skyrecom_gva_t lpAddress, uint32_t dwSize,
                                      DWORD flAllocationType, DWORD flProtect);
BOOL           skyrecom_virtual_free(skyrecom_gva_t lpAddress, uint32_t dwSize, DWORD dwFreeType);
BOOL           skyrecom_virtual_protect(skyrecom_gva_t lpAddress, uint32_t dwSize,
                                        DWORD flNewProtect, DWORD* lpflOldProtect);

/* Optional VirtualProtect notification hook (phase=0 before mprotect, phase=1 after) */
typedef void (*skyrecom_vprotect_hook_t)(uint32_t start_va, uint32_t size,
                                         DWORD old_prot, DWORD new_prot, int phase);
void           skyrecom_memory_set_vprotect_hook(skyrecom_vprotect_hook_t hook);

/* Consolidated Win32 Multi-Heap Contract (single canonical owner) */
skyrecom_ghandle_t skyrecom_get_process_heap(void);
skyrecom_ghandle_t skyrecom_heap_create(DWORD flOptions, uint32_t dwInitialSize, uint32_t dwMaximumSize);
BOOL               skyrecom_heap_destroy(skyrecom_ghandle_t hHeap);
skyrecom_gva_t     skyrecom_heap_alloc(skyrecom_ghandle_t hHeap, DWORD dwFlags, uint32_t dwBytes);
skyrecom_gva_t     skyrecom_heap_realloc(skyrecom_ghandle_t hHeap, DWORD dwFlags,
                                         skyrecom_gva_t lpMem, uint32_t dwBytes);
uint32_t           skyrecom_heap_size(skyrecom_ghandle_t hHeap, DWORD dwFlags, skyrecom_gva_t lpMem);
BOOL               skyrecom_heap_free(skyrecom_ghandle_t hHeap, DWORD dwFlags, skyrecom_gva_t lpMem);

/* Telemetry & Crash-Handler-Safe Diagnostics */
size_t skyrecom_memory_get_committed_bytes(void);
size_t skyrecom_memory_get_reserved_bytes(void);
int    skyrecom_memory_describe_va_lockfree(skyrecom_gva_t va, uint32_t* out_base,
                                            uint32_t* out_size, uint32_t* out_prot,
                                            int* out_committed);
/* Lock-free O(1) 8-page-wide scan of s_page_perm[] for fast VirtualQuery() */
uint32_t skyrecom_memory_query_perm_span(skyrecom_gva_t page_va, uint32_t max_bytes,
                                         int* out_r, int* out_w);

#ifdef __cplusplus
}
#endif

#endif /* SKYRECOM_MEMORY_H */
