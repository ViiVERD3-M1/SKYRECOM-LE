#include "skyrecom/text_patch_tracker.h"
#include "skyrecom/memory.h"
#include "skyrecom/dispatcher.h"
#include "skyrecom/pe_dll_loader.h"
#include "skyrecom/x86_vm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#endif

/* Exported 398-byte page bitmap + 398-byte writable bitmap + 99.3 KiB entry bitmap */
uint8_t g_skyrecom_text_page_bm[SKYRECOM_TEXT_BM_BYTES];
uint8_t g_skyrecom_text_writable_bm[SKYRECOM_TEXT_BM_BYTES];
uint8_t g_skyrecom_text_entry_bm[SKYRECOM_TEXT_ENTRY_BYTES];

/* Per-page lazy pristine snapshot, state, and 128-bit last-scanned content hash */
#define PAGE_STATE_CLEAN    0u
#define PAGE_STATE_WRITABLE 1u
#define PAGE_STATE_PATCHED  2u

static uint8_t* s_page_snapshots[SKYRECOM_TEXT_PAGES];
static uint8_t  s_page_state[SKYRECOM_TEXT_PAGES];
static uint64_t s_page_seen_h0[SKYRECOM_TEXT_PAGES];
static uint64_t s_page_seen_h1[SKYRECOM_TEXT_PAGES];
static uint32_t s_snap_count = 0u;
static uint32_t s_invalidation_count = 0u;

/* Exact per-function patched bitset (up to 131,072 functions = 16 KiB) */
#define MAX_TRACKED_FNS 131072u
static uint8_t  s_fn_patched_bits[MAX_TRACKED_FNS >> 3];
static uint32_t s_patched_fn_count = 0u;

/* Optional sorted VA array for standalone host unit tests (when static table is empty) */
static const uint32_t* s_test_fn_vas   = NULL;
static uint32_t        s_test_fn_count = 0u;

#if defined(_WIN32)
static INIT_ONCE s_tp_lock_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION s_tp_cs;
static BOOL CALLBACK init_tp_cs(PINIT_ONCE o, PVOID p, PVOID* c) {
    (void)o; (void)p; (void)c; InitializeCriticalSection(&s_tp_cs); return TRUE;
}
static inline void tp_lock(void) {
    InitOnceExecuteOnce(&s_tp_lock_once, init_tp_cs, NULL, NULL);
    EnterCriticalSection(&s_tp_cs);
}
static inline void tp_unlock(void) { LeaveCriticalSection(&s_tp_cs); }
#else
static pthread_mutex_t s_tp_mutex = PTHREAD_MUTEX_INITIALIZER;
static inline void tp_lock(void)   { pthread_mutex_lock(&s_tp_mutex); }
static inline void tp_unlock(void) { pthread_mutex_unlock(&s_tp_mutex); }
#endif

static inline void bm_set_entry(uint32_t entry_va) {
    if (entry_va >= SKYRECOM_TEXT_BASE_VA && entry_va < SKYRECOM_TEXT_END_VA) {
        uint32_t idx = (entry_va - SKYRECOM_TEXT_BASE_VA) >> SKYRECOM_TEXT_ENTRY_SHIFT;
        __atomic_fetch_or(&g_skyrecom_text_entry_bm[idx >> 3], (uint8_t)(1u << (idx & 7u)), __ATOMIC_RELEASE);
    }
}

static inline void bm_set_page(uint32_t pg) {
    if (pg < SKYRECOM_TEXT_PAGES) {
        __atomic_fetch_or(&g_skyrecom_text_page_bm[pg >> 3], (uint8_t)(1u << (pg & 7u)), __ATOMIC_RELEASE);
    }
}

static inline void bm_clear_page(uint32_t pg) {
    if (pg < SKYRECOM_TEXT_PAGES) {
        __atomic_fetch_and(&g_skyrecom_text_page_bm[pg >> 3], (uint8_t)~(1u << (pg & 7u)), __ATOMIC_RELEASE);
    }
}

static inline void bm_set_writable(uint32_t pg) {
    if (pg < SKYRECOM_TEXT_PAGES) {
        __atomic_fetch_or(&g_skyrecom_text_writable_bm[pg >> 3], (uint8_t)(1u << (pg & 7u)), __ATOMIC_RELEASE);
    }
}

static inline void bm_clear_writable(uint32_t pg) {
    if (pg < SKYRECOM_TEXT_PAGES) {
        __atomic_fetch_and(&g_skyrecom_text_writable_bm[pg >> 3], (uint8_t)~(1u << (pg & 7u)), __ATOMIC_RELEASE);
    }
}

static inline void hash_page_4k(const uint8_t* page, uint64_t* out_h0, uint64_t* out_h1) {
    uint64_t h0 = 0xCBF29CE484222325ull;
    uint64_t h1 = 0x9E3779B97F4A7C15ull;
    for (uint32_t i = 0u; i < 4096u; i += 16u) {
        uint64_t v0, v1;
        memcpy(&v0, page + i,      8u);
        memcpy(&v1, page + i + 8u, 8u);
        h0 = (h0 ^ v0) * 0x100000001B3ull;
        h1 = (h1 ^ v1) * 0xBF58476D1CE4E5B9ull;
        h0 ^= (h1 >> 27);
        h1 ^= (h0 >> 31);
    }
    *out_h0 = h0;
    *out_h1 = h1;
}

#ifndef PAGE_EXECUTE_WRITECOPY
#define PAGE_EXECUTE_WRITECOPY 0x80u
#endif

static inline int protect_is_writable(DWORD p) {
    DWORD base = p & 0xFFu;
    return base == PAGE_READWRITE || base == PAGE_WRITECOPY ||
           base == PAGE_EXECUTE_READWRITE || base == PAGE_EXECUTE_WRITECOPY;
}

/* Binary-search sorted AOT function table for the largest entry VA <= target_va.
 * Returns index in [0..count-1] and writes *out_entry_va, or -1 if none. */
static int32_t find_enclosing_fn(uint32_t target_va, uint32_t* out_entry_va) {
    const recomp_entry_t* tbl = NULL;
    uint32_t cnt = 0u;
    skyrecom_dispatcher_get_static_table(&tbl, &cnt);

    if (tbl != NULL && cnt > 0u) {
        uint32_t lo = 0u, hi = cnt;
        while (lo < hi) {
            uint32_t mid = lo + ((hi - lo) >> 1);
            if (tbl[mid].va <= target_va) lo = mid + 1u;
            else hi = mid;
        }
        if (lo == 0u) return -1;
        uint32_t idx = lo - 1u;
        if (out_entry_va) *out_entry_va = tbl[idx].va;
        return (int32_t)idx;
    }

    if (s_test_fn_vas != NULL && s_test_fn_count > 0u) {
        uint32_t lo = 0u, hi = s_test_fn_count;
        while (lo < hi) {
            uint32_t mid = lo + ((hi - lo) >> 1);
            if (s_test_fn_vas[mid] <= target_va) lo = mid + 1u;
            else hi = mid;
        }
        if (lo == 0u) return -1;
        uint32_t idx = lo - 1u;
        if (out_entry_va) *out_entry_va = s_test_fn_vas[idx];
        return (int32_t)idx;
    }

    return -1;
}

static int32_t find_exact_fn_idx(uint32_t fn_va) {
    uint32_t entry_va = 0u;
    int32_t idx = find_enclosing_fn(fn_va, &entry_va);
    if (idx >= 0 && entry_va == fn_va) return idx;
    return -1;
}

static void mark_fn_patched_locked(uint32_t fn_idx, uint32_t entry_va, uint32_t patch_va) {
    if (fn_idx >= MAX_TRACKED_FNS) return;
    uint8_t mask = (uint8_t)(1u << (fn_idx & 7u));
    if ((s_fn_patched_bits[fn_idx >> 3] & mask) == 0u) {
        __atomic_fetch_or(&s_fn_patched_bits[fn_idx >> 3], mask, __ATOMIC_RELEASE);
        s_patched_fn_count++;
        /* Mark both the page bitmap and the exact 16-byte entry bitmap for zero-spill RECOMP_ENTER! */
        if (entry_va >= SKYRECOM_TEXT_BASE_VA && entry_va < SKYRECOM_TEXT_END_VA) {
            uint32_t entry_pg = (entry_va - SKYRECOM_TEXT_BASE_VA) >> 12;
            bm_set_page(entry_pg);
            bm_set_entry(entry_va);
        }
        fprintf(stderr, "[SKYRECOM:TEXTPATCH] Patched TESV.exe fn 0x%08X (mod at 0x%08X, total_patched=%u)\n",
                entry_va, patch_va, s_patched_fn_count);
    }
}

/* Diff a snapshotted 4 KiB page against live guest RAM and mark every modified function.
 * Uses a 128-bit content hash of the last-scanned state so sloppy-RWX pages that have NOT
 * changed since the previous scan return 0 immediately (preventing repeated ARM64 JIT flushes!).
 * Returns 1 if the page contents changed since the last scan (requiring VM/JIT cache invalidation),
 * or 0 if unchanged. */
static uint32_t scan_page_locked(uint32_t pg) {
    if (pg >= SKYRECOM_TEXT_PAGES || !s_page_snapshots[pg]) return 0u;
    uint32_t page_va = SKYRECOM_TEXT_BASE_VA + (pg << 12);
    const uint8_t* live = (const uint8_t*)guest_to_host_checked(page_va, 0x1000u, 0);
    if (!live) return 0u;

    uint64_t cur_h0 = 0u, cur_h1 = 0u;
    hash_page_4k(live, &cur_h0, &cur_h1);
    if (cur_h0 == s_page_seen_h0[pg] && cur_h1 == s_page_seen_h1[pg]) {
        return 0u;
    }
    s_page_seen_h0[pg] = cur_h0;
    s_page_seen_h1[pg] = cur_h1;

    const uint8_t* orig = s_page_snapshots[pg];
    if (memcmp(live, orig, 0x1000u) == 0) {
        return 1u; /* Reverted to pristine bytes -> still invalidate VM/JIT once */
    }

    int32_t last_idx = -2;
    for (uint32_t off = 0u; off < 0x1000u; ++off) {
        if (live[off] != orig[off]) {
            uint32_t pva = page_va + off;
            uint32_t entry_va = 0u;
            int32_t idx = find_enclosing_fn(pva, &entry_va);
            if (idx >= 0 && idx != last_idx) {
                mark_fn_patched_locked((uint32_t)idx, entry_va, pva);
                last_idx = idx;
            }
        }
    }
    return 1u;
}

static inline void invalidate_vm_cache_counted(void) {
    __atomic_fetch_add(&s_invalidation_count, 1u, __ATOMIC_RELAXED);
    skyrecom_x86_vm_invalidate_cache();
}

/* Called by skyrecom_virtual_protect() BEFORE (phase=0) and AFTER (phase=1) mprotect */
static void on_virtual_protect(uint32_t start_va, uint32_t size, DWORD old_prot, DWORD new_prot, int phase) {
    uint64_t r_start = start_va;
    uint64_t r_end   = r_start + (uint64_t)size;
    if (r_end <= SKYRECOM_TEXT_BASE_VA || r_start >= SKYRECOM_TEXT_END_VA) {
        /* Still invalidate VM decoded cache if any loaded DLL exec page became writable */
        if (phase == 1 && skyrecom_pe_dll_is_exec_va(start_va)) {
            skyrecom_x86_vm_invalidate_cache();
        }
        return;
    }

    uint32_t c_start = (r_start < SKYRECOM_TEXT_BASE_VA) ? SKYRECOM_TEXT_BASE_VA : (uint32_t)r_start;
    uint32_t c_end   = (r_end   > SKYRECOM_TEXT_END_VA)  ? SKYRECOM_TEXT_END_VA  : (uint32_t)r_end;
    uint32_t pg_s    = (c_start - SKYRECOM_TEXT_BASE_VA) >> 12;
    uint32_t pg_e    = ((c_end - 1u) - SKYRECOM_TEXT_BASE_VA) >> 12;

    int becoming_writable = protect_is_writable(new_prot);
    int was_writable      = protect_is_writable(old_prot);

    if (phase == 0 && becoming_writable) {
        /* Lazily snapshot untouched pages BEFORE the plugin writes bytes into them! */
        tp_lock();
        for (uint32_t pg = pg_s; pg <= pg_e && pg < SKYRECOM_TEXT_PAGES; ++pg) {
            if (!s_page_snapshots[pg]) {
                uint32_t pva = SKYRECOM_TEXT_BASE_VA + (pg << 12);
                const void* live = guest_to_host_checked(pva, 0x1000u, 0);
                if (live) {
                    uint8_t* copy = (uint8_t*)malloc(0x1000u);
                    if (copy) {
                        memcpy(copy, live, 0x1000u);
                        s_page_snapshots[pg] = copy;
                        hash_page_4k(copy, &s_page_seen_h0[pg], &s_page_seen_h1[pg]);
                        s_snap_count++;
                    }
                }
            }
            s_page_state[pg] = PAGE_STATE_WRITABLE;
            bm_set_page(pg);
            bm_set_writable(pg);
            /* Mark all 32 entry-bitmap bytes covering this 4 KiB page while writable (handles sloppy RWX plugins) */
            if (pg * 32u + 32u <= SKYRECOM_TEXT_ENTRY_BYTES) {
                memset(&g_skyrecom_text_entry_bm[pg * 32u], 0xFF, 32u);
                __atomic_thread_fence(__ATOMIC_RELEASE);
            }
        }
        tp_unlock();
    } else if (phase == 1 && !becoming_writable && was_writable) {
        /* Protection restored (e.g. RWX -> RX): diff modified pages immediately! */
        int any_mod = 0;
        tp_lock();
        for (uint32_t pg = pg_s; pg <= pg_e && pg < SKYRECOM_TEXT_PAGES; ++pg) {
            uint32_t changed = scan_page_locked(pg);
            /* Rebuild exact 32-byte slice of g_skyrecom_text_entry_bm for this 4 KiB page so
             * unpatched sibling functions on the SAME page pay 0% VM overhead! */
            if (pg * 32u + 32u <= SKYRECOM_TEXT_ENTRY_BYTES) {
                memset(&g_skyrecom_text_entry_bm[pg * 32u], 0, 32u);
            }
            uint32_t pva = SKYRECOM_TEXT_BASE_VA + (pg << 12);
            uint32_t entry_va = 0u;
            int has_patched_entry = 0;
            int32_t idx = find_enclosing_fn(pva, &entry_va);
            const recomp_entry_t* tbl = NULL;
            uint32_t cnt = 0u;
            skyrecom_dispatcher_get_static_table(&tbl, &cnt);
            if (idx < 0) idx = 0;
            if (tbl && cnt > 0u) {
                for (uint32_t k = (uint32_t)idx; k < cnt && tbl[k].va < pva + 0x1000u; ++k) {
                    if (tbl[k].va >= pva && (s_fn_patched_bits[k >> 3] & (1u << (k & 7u)))) {
                        bm_set_entry(tbl[k].va);
                        has_patched_entry = 1;
                    }
                }
            } else if (s_test_fn_vas && s_test_fn_count > 0u) {
                for (uint32_t k = (uint32_t)idx; k < s_test_fn_count && s_test_fn_vas[k] < pva + 0x1000u; ++k) {
                    if (s_test_fn_vas[k] >= pva && (s_fn_patched_bits[k >> 3] & (1u << (k & 7u)))) {
                        bm_set_entry(s_test_fn_vas[k]);
                        has_patched_entry = 1;
                    }
                }
            }
            bm_clear_writable(pg);
            if (changed > 0u || has_patched_entry) {
                s_page_state[pg] = PAGE_STATE_PATCHED;
                bm_set_page(pg);
                if (changed > 0u) any_mod = 1;
            } else if (s_page_state[pg] == PAGE_STATE_WRITABLE) {
                s_page_state[pg] = PAGE_STATE_CLEAN;
                bm_clear_page(pg);
            }
        }
        tp_unlock();
        if (any_mod) invalidate_vm_cache_counted();
    }
}

void skyrecom_text_patch_rescan_page(uint32_t va) {
    if (va < SKYRECOM_TEXT_BASE_VA || va >= SKYRECOM_TEXT_END_VA) return;
    uint32_t pg = (va - SKYRECOM_TEXT_BASE_VA) >> 12;
    if (__builtin_expect(__atomic_load_n(&s_page_state[pg], __ATOMIC_ACQUIRE) != PAGE_STATE_WRITABLE, 1)) {
        return;
    }
    int changed = 0;
    tp_lock();
    if (s_page_state[pg] == PAGE_STATE_WRITABLE) {
        if (scan_page_locked(pg) > 0u) changed = 1;
    }
    tp_unlock();
    if (changed) invalidate_vm_cache_counted();
}

int skyrecom_text_patch_is_fn_patched(uint32_t fn_va) {
    if (fn_va < SKYRECOM_TEXT_BASE_VA || fn_va >= SKYRECOM_TEXT_END_VA) return 0;

    /* If this page is still left writable (plugin forgot to restore RX), scan lazily! */
    skyrecom_text_patch_ensure_fresh(fn_va);

    int32_t idx = find_exact_fn_idx(fn_va);
    if (idx < 0 || (uint32_t)idx >= MAX_TRACKED_FNS) {
        /* Fallback: non-entry VA inside a patched function (e.g. mid-function jump target from VM!) */
        uint32_t entry_va = 0u;
        idx = find_enclosing_fn(fn_va, &entry_va);
        if (idx < 0 || (uint32_t)idx >= MAX_TRACKED_FNS) return 0;
    }
    return (__atomic_load_n(&s_fn_patched_bits[(uint32_t)idx >> 3], __ATOMIC_ACQUIRE) &
            (1u << ((uint32_t)idx & 7u))) != 0u;
}

#if defined(__aarch64__) && !defined(_WIN32)
__attribute__((preserve_all, cold, noinline, visibility("hidden")))
int skyrecom_text_patch_is_fn_patched_cold(uint32_t fn_va) {
    return skyrecom_text_patch_is_fn_patched(fn_va);
}
#endif

void skyrecom_text_patch_rescan_all_dirty(void) {
    int any_mod = 0;
    tp_lock();
    for (uint32_t pg = 0u; pg < SKYRECOM_TEXT_PAGES; ++pg) {
        if (s_page_state[pg] == PAGE_STATE_WRITABLE) {
            if (scan_page_locked(pg) > 0u) any_mod = 1;
        }
    }
    tp_unlock();
    if (any_mod) invalidate_vm_cache_counted();
}

void skyrecom_text_patch_set_test_functions(const uint32_t* sorted_fn_vas, uint32_t count) {
    tp_lock();
    s_test_fn_vas   = sorted_fn_vas;
    s_test_fn_count = count;
    tp_unlock();
}

int skyrecom_text_patch_init(void) {
    tp_lock();
    memset(g_skyrecom_text_page_bm, 0, sizeof(g_skyrecom_text_page_bm));
    memset(g_skyrecom_text_writable_bm, 0, sizeof(g_skyrecom_text_writable_bm));
    memset(g_skyrecom_text_entry_bm, 0, sizeof(g_skyrecom_text_entry_bm));
    memset(s_page_snapshots, 0, sizeof(s_page_snapshots));
    memset(s_page_state, 0, sizeof(s_page_state));
    memset(s_page_seen_h0, 0, sizeof(s_page_seen_h0));
    memset(s_page_seen_h1, 0, sizeof(s_page_seen_h1));
    memset(s_fn_patched_bits, 0, sizeof(s_fn_patched_bits));
    s_snap_count         = 0u;
    s_invalidation_count = 0u;
    s_patched_fn_count   = 0u;
    s_test_fn_vas        = NULL;
    s_test_fn_count      = 0u;
    tp_unlock();

    skyrecom_memory_set_vprotect_hook(on_virtual_protect);
    skyrecom_x86_vm_set_patch_predicate(skyrecom_text_patch_is_fn_patched);
    return 0;
}

void skyrecom_text_patch_cleanup(void) {
    skyrecom_memory_set_vprotect_hook(NULL);
    skyrecom_x86_vm_set_patch_predicate(NULL);
    tp_lock();
    for (uint32_t pg = 0u; pg < SKYRECOM_TEXT_PAGES; ++pg) {
        if (s_page_snapshots[pg]) {
            free(s_page_snapshots[pg]);
            s_page_snapshots[pg] = NULL;
        }
    }
    memset(g_skyrecom_text_page_bm, 0, sizeof(g_skyrecom_text_page_bm));
    memset(g_skyrecom_text_writable_bm, 0, sizeof(g_skyrecom_text_writable_bm));
    memset(g_skyrecom_text_entry_bm, 0, sizeof(g_skyrecom_text_entry_bm));
    memset(s_page_state, 0, sizeof(s_page_state));
    memset(s_page_seen_h0, 0, sizeof(s_page_seen_h0));
    memset(s_page_seen_h1, 0, sizeof(s_page_seen_h1));
    memset(s_fn_patched_bits, 0, sizeof(s_fn_patched_bits));
    s_snap_count         = 0u;
    s_invalidation_count = 0u;
    s_patched_fn_count   = 0u;
    s_test_fn_vas        = NULL;
    s_test_fn_count      = 0u;
    tp_unlock();
}

uint32_t skyrecom_text_patch_get_patched_fn_count(void) { return s_patched_fn_count; }
uint32_t skyrecom_text_patch_get_snapshotted_page_count(void) { return s_snap_count; }
uint32_t skyrecom_text_patch_get_invalidation_count(void) {
    return __atomic_load_n(&s_invalidation_count, __ATOMIC_RELAXED);
}
