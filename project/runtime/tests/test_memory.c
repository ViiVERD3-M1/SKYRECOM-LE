#include "skyrecom/memory.h"
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <string.h>

int main(void) {
    printf("=== TEST: M05-C05 CONSOLIDATED MEMORY & MULTI-HEAP SUBSYSTEM ===\n");

    assert(skyrecom_memory_init() == 0);
    assert(g_mem_base != 0);

    /* 1. NULL page (0x00000000..0x0000FFFF) must NEVER be allocatable or translatable */
    assert(guest_to_host(0x00000000u) == NULL);
    assert(guest_to_host(0x00001000u) == NULL);
    assert(guest_to_host(0x0000FFFFu) == NULL);
    assert(skyrecom_virtual_alloc(0x00000000u, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE) != 0); /* lpAddress==0 picks dynamic VA >= 0x20000000 */
    assert(skyrecom_virtual_alloc(0x00001000u, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE) == 0); /* Explicit VA in NULL guard MUST fail */
    assert(skyrecom_memory_is_readable(0x00000000u, 4) == 0);
    printf("1. [PASS] NULL page guard enforced (0x00000000..0x0000FFFF protected).\n");

    /* 2. Address translation checked helpers */
    skyrecom_gva_t res_va = skyrecom_virtual_alloc(0x00800000u, 65536u, MEM_RESERVE, PAGE_READWRITE);
    assert(res_va == 0x00800000u);
    assert(skyrecom_memory_is_readable(res_va, 4) == 0); /* Reserved only, NOT committed yet! */
    assert(skyrecom_virtual_alloc(res_va, 65536u, MEM_COMMIT, PAGE_READWRITE) == res_va);
    assert(skyrecom_memory_is_readable(res_va, 65536u) == 1);
    assert(skyrecom_memory_is_writable(res_va, 65536u) == 1);

    char* p = (char*)guest_to_host_checked(res_va, 64, 1);
    assert(p != NULL);
    strcpy(p, "SKYRECOM_M05C05_OK");
    skyrecom_gva_t roundtrip = 0;
    assert(host_to_guest_checked(p, &roundtrip) == 1 && roundtrip == res_va);
    printf("2. [PASS] Reserve->Commit separation and checked guest/host translation verified.\n");

    /* 3. Real VirtualProtect old-protect tracking */
    DWORD old_prot = 0;
    assert(skyrecom_virtual_protect(res_va, 65536u, PAGE_READONLY, &old_prot) == TRUE);
    assert(old_prot == PAGE_READWRITE);
    assert(skyrecom_memory_is_readable(res_va, 65536u) == 1);
    assert(skyrecom_memory_is_writable(res_va, 65536u) == 0);
    DWORD old_prot2 = 0;
    assert(skyrecom_virtual_protect(res_va, 65536u, PAGE_READWRITE, &old_prot2) == TRUE);
    assert(old_prot2 == PAGE_READONLY);
    printf("3. [PASS] VirtualProtect returns real previous protection (RW -> RO -> RW).\n");

    /* 4. Overflow, zero-size, overlap, and invalid release rejection */
    assert(skyrecom_virtual_alloc(0xFFFFF000u, 0x10000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE) == 0u);
    assert(skyrecom_virtual_alloc(0u, 0u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE) == 0u);
    assert(skyrecom_virtual_alloc(res_va, 4096u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE) == 0u); /* overlap */
    assert(skyrecom_virtual_free(res_va, 4096u, MEM_RELEASE) == FALSE); /* Win32 requires dwSize==0 for MEM_RELEASE */
    assert(skyrecom_virtual_free(res_va, 0u, MEM_RELEASE) == TRUE);
    assert(skyrecom_memory_is_readable(res_va, 4) == 0);
    printf("4. [PASS] Overflow, overlap, zero-size, and Win32 MEM_RELEASE contract verified.\n");

    /* 5. Consolidated Multi-Heap Contract */
    skyrecom_ghandle_t hProc = skyrecom_get_process_heap();
    skyrecom_ghandle_t hPriv = skyrecom_heap_create(0, 4096u, 32768u); /* 32 KB max cap */
    assert(hPriv != 0u && hPriv != hProc);

    /* Process heap cannot be destroyed */
    assert(skyrecom_heap_destroy(hProc) == FALSE);

    /* Allocate in private heap with zero memory */
    skyrecom_gva_t b1 = skyrecom_heap_alloc(hPriv, SKYRECOM_HEAP_ZERO_MEMORY, 4096u);
    assert(b1 != 0u);
    assert(skyrecom_heap_size(hPriv, 0, b1) == 4096u);
    assert(skyrecom_heap_size(hProc, 0, b1) == (uint32_t)-1); /* Wrong heap MUST fail */

    uint8_t* bp1 = (uint8_t*)guest_to_host(b1);
    for (int i = 0; i < 4096; ++i) { assert(bp1[i] == 0); bp1[i] = (uint8_t)(i & 0xFF); }

    /* Exceeding private heap max_size on realloc MUST fail AND preserve original block! */
    assert(skyrecom_heap_realloc(hPriv, 0, b1, 65536u) == 0u);
    assert(skyrecom_heap_size(hPriv, 0, b1) == 4096u);
    for (int i = 0; i < 4096; ++i) assert(bp1[i] == (uint8_t)(i & 0xFF));

    /* HEAP_REALLOC_IN_PLACE_ONLY exceeding mapped page MUST fail and preserve original */
    assert(skyrecom_heap_realloc(hPriv, SKYRECOM_HEAP_REALLOC_IN_PLACE_ONLY, b1, 8192u) == 0u);

    /* Valid realloc 4096 -> 8192 with HEAP_ZERO_MEMORY */
    skyrecom_gva_t b2 = skyrecom_heap_realloc(hPriv, SKYRECOM_HEAP_ZERO_MEMORY, b1, 8192u);
    assert(b2 != 0u);
    assert(skyrecom_heap_size(hPriv, 0, b2) == 8192u);
    uint8_t* bp2 = (uint8_t*)guest_to_host(b2);
    for (int i = 0; i < 4096; ++i) assert(bp2[i] == (uint8_t)(i & 0xFF));
    for (int i = 4096; i < 8192; ++i) assert(bp2[i] == 0);

    /* NULL lpMem to HeapReAlloc MUST fail; invalid HeapFree MUST return FALSE; double-free MUST return FALSE */
    assert(skyrecom_heap_realloc(hPriv, 0, 0u, 64u) == 0u);
    assert(skyrecom_heap_free(hProc, 0, b2) == FALSE); /* Wrong heap */
    assert(skyrecom_heap_free(hPriv, 0, b2) == TRUE);
    assert(skyrecom_heap_free(hPriv, 0, b2) == FALSE); /* Double free */
    assert(skyrecom_heap_free(hPriv, 0, 0u) == TRUE);  /* NULL free succeeds in Win32 */

    /* HeapDestroy isolates and invalidates private heap without hurting Process Heap */
    skyrecom_gva_t pblk = skyrecom_heap_alloc(hProc, 0, 128u);
    assert(pblk != 0u);
    assert(skyrecom_heap_alloc(hPriv, 0, 256u) != 0u);
    assert(skyrecom_heap_destroy(hPriv) == TRUE);
    assert(skyrecom_heap_alloc(hPriv, 0, 64u) == 0u); /* Destroyed heap rejects alloc */
    assert(skyrecom_heap_size(hProc, 0, pblk) == 128u); /* Process heap unaffected */
    assert(skyrecom_heap_free(hProc, 0, pblk) == TRUE);
    printf("5. [PASS] Multi-heap isolation, realloc failure preservation, double-free & HeapDestroy verified.\n");

    /* 6. Segregated Slab Sub-Allocator Stress Test (RaceMenu + large hair/asset pack workload):
     *    Allocate 80,000 mixed small/medium blocks simultaneously (would have crashed at 32,768
     *    and exhausted 3.0 GiB VA before!), verify VA stays compact (< 64 MiB), realloc small->medium->large,
     *    reject misaligned/double frees, and verify full memory reclamation. */
    {
        const int N = 80000;
        skyrecom_gva_t* ptrs = (skyrecom_gva_t*)malloc((size_t)N * sizeof(skyrecom_gva_t));
        uint32_t* sizes = (uint32_t*)malloc((size_t)N * sizeof(uint32_t));
        assert(ptrs != NULL && sizes != NULL);

        static const uint32_t kSizes[8] = { 0u, 16u, 32u, 48u, 96u, 200u, 500u, 1500u };
        size_t resv_before = skyrecom_memory_get_reserved_bytes();
        for (int i = 0; i < N; ++i) {
            uint32_t sz = kSizes[i & 7];
            sizes[i] = sz;
            ptrs[i] = skyrecom_heap_alloc(hProc, SKYRECOM_HEAP_ZERO_MEMORY, sz);
            assert(ptrs[i] != 0u);
            if (sz > 0u) {
                uint8_t* p8 = (uint8_t*)guest_to_host(ptrs[i]);
                assert(p8[0] == 0u && p8[sz - 1u] == 0u);
                p8[0] = (uint8_t)(i & 0xFF);
                p8[sz - 1u] = (uint8_t)((i >> 8) & 0xFF);
            }
        }
        size_t resv_peak = skyrecom_memory_get_reserved_bytes() - resv_before;
        /* 80,000 blocks of avg ~300 B should take < 64 MiB VA (used to require > 5.0 GiB VA & crash!) */
        assert(resv_peak < 64u * 1024u * 1024u);

        /* Verify misaligned pointer free/size rejected */
        assert(skyrecom_heap_size(hProc, 0, ptrs[2] + 4u) == (uint32_t)-1);
        assert(skyrecom_heap_free(hProc, 0, ptrs[2] + 4u) == FALSE);

        /* Verify data integrity & HeapSize across all 80,000 live blocks, then free all */
        for (int i = 0; i < N; ++i) {
            uint32_t sz = sizes[i];
            assert(skyrecom_heap_size(hProc, 0, ptrs[i]) == sz);
            if (sz > 0u) {
                uint8_t* p8 = (uint8_t*)guest_to_host(ptrs[i]);
                assert(p8[0] == (uint8_t)(i & 0xFF));
                assert(p8[sz - 1u] == (uint8_t)((i >> 8) & 0xFF));
            }
            assert(skyrecom_heap_free(hProc, 0, ptrs[i]) == TRUE);
            assert(skyrecom_heap_free(hProc, 0, ptrs[i]) == FALSE); /* Double-free rejected */
        }

        /* Realloc cross-class: slab 24 B -> slab 512 B -> large 64 KiB -> shrink 128 B */
        skyrecom_gva_t r = skyrecom_heap_alloc(hProc, SKYRECOM_HEAP_ZERO_MEMORY, 24u);
        assert(r != 0u);
        memcpy(guest_to_host(r), "SKYRECOM_SLAB_OK_1234567", 24u);
        r = skyrecom_heap_realloc(hProc, SKYRECOM_HEAP_ZERO_MEMORY, r, 512u);
        assert(r != 0u && skyrecom_heap_size(hProc, 0, r) == 512u);
        assert(memcmp(guest_to_host(r), "SKYRECOM_SLAB_OK_1234567", 24u) == 0);
        assert(((uint8_t*)guest_to_host(r))[511] == 0u);
        r = skyrecom_heap_realloc(hProc, SKYRECOM_HEAP_ZERO_MEMORY, r, 65536u);
        assert(r != 0u && skyrecom_heap_size(hProc, 0, r) == 65536u);
        assert(memcmp(guest_to_host(r), "SKYRECOM_SLAB_OK_1234567", 24u) == 0);
        assert(((uint8_t*)guest_to_host(r))[65535] == 0u);
        r = skyrecom_heap_realloc(hProc, 0u, r, 128u);
        assert(r != 0u && skyrecom_heap_size(hProc, 0, r) == 128u);
        assert(memcmp(guest_to_host(r), "SKYRECOM_SLAB_OK_1234567", 24u) == 0);
        assert(skyrecom_heap_free(hProc, 0, r) == TRUE);

        size_t resv_after = skyrecom_memory_get_reserved_bytes() - resv_before;
        /* At most 1 hot slab per class (<= 3 MiB) retained after freeing all 80,000 blocks */
        assert(resv_after <= 4u * 1024u * 1024u);
        free(ptrs);
        free(sizes);
        printf("6. [PASS] 80,000-block slab stress test: peak VA=%zu MiB, retained=%zu KiB, zero exhaustion!\n",
               resv_peak >> 20, resv_after >> 10);
    }

    skyrecom_memory_cleanup();
    printf("=== M05-C05 MEMORY & MULTI-HEAP TEST PASSED! ===\n");
    return 0;
}
