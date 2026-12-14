#ifndef SKYRECOM_TEXT_PATCH_TRACKER_H
#define SKYRECOM_TEXT_PATCH_TRACKER_H

/*
 * SKYRECOM LE — Deterministic TESV.exe .text Patch Tracker & 398-Byte L1D AOT Gate
 *
 * Detects every x86-32 plugin code patch into TESV.exe .text (0x00401000..0x0106B000)
 * via VirtualProtect notifications, lazily snapshots only touched 4 KiB pages, diffs
 * modified bytes to locate exact enclosing functions in the sorted AOT dispatch table,
 * and marks:
 *   1. g_skyrecom_text_page_bm[398]: 1-bit-per-4KiB-page L1D-resident bitmap tested
 *      inline in RECOMP_ENTER (3 ARM64 instructions, ~0% overhead on 98%+ of calls).
 *   2. Exact per-function patched bitset so ONLY patched TESV.exe functions divert
 *      to SKYRECOM-PE32-VM while all other ~83,000 functions stay pure ARM64 AOT.
 */

#include "skyrecom/types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SKYRECOM_TEXT_BASE_VA   0x00401000u
#define SKYRECOM_TEXT_END_VA    0x0106B000u
#define SKYRECOM_TEXT_PAGES     ((SKYRECOM_TEXT_END_VA - SKYRECOM_TEXT_BASE_VA) >> 12) /* 3178 pages */
#define SKYRECOM_TEXT_BM_BYTES  ((SKYRECOM_TEXT_PAGES + 7u) >> 3)                      /* 398 bytes (page-level) */
/* Exact 16-byte-granularity entry bitmap (101,696 bytes = 99.3 KiB): enables ZERO-BL pure tail-call gate! */
#define SKYRECOM_TEXT_ENTRY_SHIFT 4u
#define SKYRECOM_TEXT_ENTRY_BITS  ((SKYRECOM_TEXT_END_VA - SKYRECOM_TEXT_BASE_VA) >> SKYRECOM_TEXT_ENTRY_SHIFT)
#define SKYRECOM_TEXT_ENTRY_BYTES ((SKYRECOM_TEXT_ENTRY_BITS + 7u) >> 3)

#if defined(__ELF__)
extern uint8_t g_skyrecom_text_page_bm[SKYRECOM_TEXT_BM_BYTES] __attribute__((visibility("hidden")));
extern uint8_t g_skyrecom_text_writable_bm[SKYRECOM_TEXT_BM_BYTES] __attribute__((visibility("hidden")));
extern uint8_t g_skyrecom_text_entry_bm[SKYRECOM_TEXT_ENTRY_BYTES] __attribute__((visibility("hidden")));
#else
extern uint8_t g_skyrecom_text_page_bm[SKYRECOM_TEXT_BM_BYTES];
extern uint8_t g_skyrecom_text_writable_bm[SKYRECOM_TEXT_BM_BYTES];
extern uint8_t g_skyrecom_text_entry_bm[SKYRECOM_TEXT_ENTRY_BYTES];
#endif

/* Lifecycle (automatically registers VirtualProtect hook + x86_vm patch predicate) */
int  skyrecom_text_patch_init(void);
void skyrecom_text_patch_cleanup(void);

/* Cold slow-path queried ONLY when g_skyrecom_text_page_bm bit is 1.
 * Scans any pending writable page, checks exact per-function bitset, returns 1 if patched. */
int  skyrecom_text_patch_is_fn_patched(uint32_t fn_va);
#if defined(__aarch64__) && !defined(_WIN32)
__attribute__((preserve_all, cold, noinline, visibility("hidden")))
int  skyrecom_text_patch_is_fn_patched_cold(uint32_t fn_va);
#endif

/* O(1) L1D check for AOT->VM entry: only rescans if target's 4 KiB page is currently writable (sloppy RWX). */
void skyrecom_text_patch_rescan_page(uint32_t va);
static inline void skyrecom_text_patch_ensure_fresh(uint32_t va) {
    if (__builtin_expect(va >= SKYRECOM_TEXT_BASE_VA && va < SKYRECOM_TEXT_END_VA, 1)) {
        uint32_t pg = (va - SKYRECOM_TEXT_BASE_VA) >> 12;
        if (__builtin_expect((__atomic_load_n(&g_skyrecom_text_writable_bm[pg >> 3], __ATOMIC_ACQUIRE) &
                              (uint8_t)(1u << (pg & 7u))) != 0u, 0)) {
            skyrecom_text_patch_rescan_page(va);
        }
    }
}

/* Explicit flush/rescan of all currently writable .text pages (called by FlushInstructionCache) */
void skyrecom_text_patch_rescan_all_dirty(void);

/* Test / manual registration of function range table when static dispatch table is absent */
void skyrecom_text_patch_set_test_functions(const uint32_t* sorted_fn_vas, uint32_t count);

/* Telemetry */
uint32_t skyrecom_text_patch_get_patched_fn_count(void);
uint32_t skyrecom_text_patch_get_snapshotted_page_count(void);
uint32_t skyrecom_text_patch_get_invalidation_count(void);

#ifdef __cplusplus
}
#endif

#endif /* SKYRECOM_TEXT_PATCH_TRACKER_H */
