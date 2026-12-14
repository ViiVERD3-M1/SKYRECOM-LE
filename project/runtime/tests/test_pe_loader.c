#include "skyrecom/pe_layout.h"
#include "skyrecom/memory.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

int main(int argc, char** argv) {
    const char* pe_path = "The Elder Scrolls V Skyrim - Legendary Edition/TESV.exe.unpacked.exe";
    if (argc > 1) {
        pe_path = argv[1];
    }

    printf("=== TEST PE LOADER & G06.4 PER-SECTION PROTECTIONS ===\n");
    printf("Loading PE image from '%s'...\n", pe_path);

    int res = skyrecom_pe_load_image(pe_path);
    assert(res == 0);
    assert(g_mem_base != 0);

    /* 1. Verify DOS & PE Headers */
    const char* mz = (const char*)(g_mem_base + 0x00400000);
    assert(mz[0] == 'M' && mz[1] == 'Z');
    uint32_t e_lfanew = *(const uint32_t*)(g_mem_base + 0x0040003C);
    assert(e_lfanew > 0 && e_lfanew < 0x1000);
    const char* pe_sig = (const char*)(g_mem_base + 0x00400000 + e_lfanew);
    assert(memcmp(pe_sig, "PE\0\0", 4) == 0);
    printf("[PASS] DOS 'MZ' & PE signature verified (offset 0x%08X).\n", e_lfanew);

    /* 2. Verify TLS Index and EntryPoint */
    uint32_t tls_idx = *(const uint32_t*)(g_mem_base + SKYRECOM_TLS_INDEX_VA);
    assert(tls_idx == 0);
    const uint8_t* ep = (const uint8_t*)(g_mem_base + SKYRECOM_PE_ENTRYPOINT_VA);
    assert(ep[0] == 0xE8);
    printf("[PASS] TLS Index=0 and EntryPoint opcode 0xE8 verified.\n");

    /* 3. G06.4 STRICT REGRESSION: Per-section sub-region memory protections!
       Previously a single 26MB PE region failed to split on VirtualProtect. */
    assert(skyrecom_memory_query_protect(0x00400000u) == PAGE_READONLY);      /* PE headers */
    assert(skyrecom_memory_query_protect(0x00401000u) == PAGE_EXECUTE_READ);  /* .text */
    assert(skyrecom_memory_query_protect(0x0106B000u) == PAGE_READONLY);      /* .rdata / IAT */
    assert(skyrecom_memory_query_protect(0x0123B000u) == PAGE_READWRITE);     /* .data */
    assert(skyrecom_memory_query_protect(0x01BC2000u) == PAGE_READWRITE);     /* .tls */
    assert(skyrecom_memory_query_protect(0x01BC5000u) == PAGE_READONLY);      /* .rsrc */
    assert(skyrecom_memory_query_protect(0x01C7D000u) == PAGE_READONLY);      /* .reloc */

    assert(skyrecom_memory_is_readable(0x00401000u, 16u) == 1);
    assert(skyrecom_memory_is_writable(0x00401000u, 16u) == 0); /* .text NOT writable */
    assert(skyrecom_memory_is_readable(0x0106B000u, 16u) == 1);
    assert(skyrecom_memory_is_writable(0x0106B000u, 16u) == 0); /* .rdata NOT writable */
    assert(skyrecom_memory_is_writable(0x0123B000u, 16u) == 1); /* .data writable */
    assert(skyrecom_memory_is_writable(0x01BC2000u, 16u) == 1); /* .tls writable */
    assert(skyrecom_memory_is_writable(0x01C7D000u, 16u) == 0); /* .reloc NOT writable */

    /* Verify VirtualProtect on a sub-range inside .data returns PAGE_READWRITE and does NOT clobber .tls or .text! */
    DWORD old_p = 0;
    assert(skyrecom_virtual_protect(0x0123B000u, 0x1000u, PAGE_READONLY, &old_p) == TRUE);
    assert(old_p == PAGE_READWRITE);
    assert(skyrecom_memory_query_protect(0x0123B000u) == PAGE_READONLY);
    assert(skyrecom_memory_query_protect(0x0123C000u) == PAGE_READWRITE); /* Adjacent page in .data preserved! */
    assert(skyrecom_memory_query_protect(0x01BC2000u) == PAGE_READWRITE); /* .tls preserved! */
    assert(skyrecom_memory_query_protect(0x00401000u) == PAGE_EXECUTE_READ); /* .text preserved! */
    assert(skyrecom_virtual_protect(0x0123B000u, 0x1000u, PAGE_READWRITE, &old_p) == TRUE);
    assert(old_p == PAGE_READONLY);
    printf("[PASS] G06.4 per-section PE protections (.text=RX, .rdata=R, .data=RW, .tls=RW, .rsrc=R, .reloc=R) & sub-range VirtualProtect verified!\n");

    /* 4. MEM_RELEASE of PE base cleanly frees all split sub-regions */
    assert(skyrecom_virtual_free(SKYRECOM_PE_IMAGE_BASE, 0, MEM_RELEASE) == TRUE);
    assert(skyrecom_memory_query_protect(0x00401000u) == PAGE_NOACCESS);
    assert(skyrecom_memory_query_protect(0x0123B000u) == PAGE_NOACCESS);
    assert(skyrecom_memory_query_protect(0x01BC2000u) == PAGE_NOACCESS);
    printf("[PASS] MEM_RELEASE cleanly freed all split PE sub-regions.\n");

    skyrecom_memory_cleanup();
    printf("=== PE LOADER & G06.4 ALL TESTS PASSED! ===\n");
    return 0;
}
