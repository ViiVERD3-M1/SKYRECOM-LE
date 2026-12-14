#include "skyrecom/pe_dll_loader.h"
#include "skyrecom/win32_pe_bridges.h"
#include "skyrecom/win32_imports.h"
#include "skyrecom/memory.h"
#include "skyrecom/tls.h"
#include "skyrecom/dispatcher.h"
#include "skyrecom/cpu_context.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t g_last_exec_va = 0u;
static uint32_t g_last_exec_reason = 0xFFFFFFFFu;
static uint32_t g_exec_calls = 0u;

static int mock_exec_stdcall(uint32_t fn_va, uint32_t argc, const uint32_t* args, uint32_t* out_eax) {
    g_exec_calls++;
    g_last_exec_va = fn_va;
    if (argc >= 2u && args) g_last_exec_reason = args[1];
    if (out_eax) *out_eax = 1u;
    return 0;
}

static inline void w16(uint8_t* p, uint16_t v) { memcpy(p, &v, 2); }
static inline void w32(uint8_t* p, uint32_t v) { memcpy(p, &v, 4); }
static inline uint32_t r32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }

/* Build a valid minimal PE32 DLL image in memory:
 *   0x0000..0x03FF: Headers
 *   0x1000..0x1FFF: .text  (RX, entry at +0x1000, exported AddOne at +0x1020)
 *   0x2000..0x2FFF: .rdata (R, Exports + Imports)
 *   0x3000..0x3FFF: .data  (RW, 1 relocated pointer at +0x3000, TLS index at +0x3010, TLS raw at +0x3020..+0x3030)
 *   0x4000..0x4FFF: .reloc (R, relocates 0x3000, TLS raw_start/end/index)
 */
static uint8_t* build_synthetic_pe32_dll(uint32_t pref_base, uint16_t machine,
                                         const char* imp_dll, const char* imp_fn1, const char* imp_fn2,
                                         size_t* out_size) {
    const size_t img_sz = 0x5000u;
    uint8_t* buf = (uint8_t*)calloc(1, img_sz);
    assert(buf != NULL);

    /* DOS header */
    buf[0] = 'M'; buf[1] = 'Z';
    w32(buf + 0x3Cu, 0x80u);

    /* PE header at 0x80 */
    uint8_t* pe = buf + 0x80u;
    memcpy(pe, "PE\0\0", 4);
    w16(pe + 4u, machine);
    w16(pe + 6u, 4u);     /* 4 sections */
    w16(pe + 20u, 224u);  /* OptionalHeader size */
    w16(pe + 22u, 0x2102u); /* EXECUTABLE_IMAGE | 32BIT | DLL */

    /* OptionalHeader32 at pe + 24 */
    uint8_t* opt = pe + 24u;
    w16(opt + 0u, (machine == 0x8664u) ? 0x020Bu : 0x010Bu);
    w32(opt + 16u, 0x1000u);    /* AddressOfEntryPoint */
    w32(opt + 28u, pref_base);  /* ImageBase */
    w32(opt + 32u, 0x1000u);    /* SectionAlignment */
    w32(opt + 36u, 0x1000u);    /* FileAlignment */
    w32(opt + 56u, (uint32_t)img_sz); /* SizeOfImage */
    w32(opt + 60u, 0x400u);     /* SizeOfHeaders */
    w32(opt + 92u, 16u);        /* NumberOfRvaAndSizes */

    /* Data Directories */
    uint8_t* dd = opt + 96u;
    w32(dd + 0u * 8u, 0x2000u); w32(dd + 0u * 8u + 4u, 0x200u); /* EXPORT */
    w32(dd + 1u * 8u, 0x2400u); w32(dd + 1u * 8u + 4u, 0x200u); /* IMPORT */
    w32(dd + 5u * 8u, 0x4000u); w32(dd + 5u * 8u + 4u, 16u);    /* BASERELOC */
    w32(dd + 9u * 8u, 0x2800u); w32(dd + 9u * 8u + 4u, 24u);    /* TLS */

    /* 4 Section Headers at opt + 224 */
    uint8_t* sh = opt + 224u;
    const char* names[4] = { ".text", ".rdata", ".data", ".reloc" };
    uint32_t chars[4] = { 0x60000020u, 0x40000040u, 0xC0000040u, 0x42000040u };
    for (int i = 0; i < 4; ++i) {
        uint8_t* s = sh + i * 40;
        memcpy(s, names[i], strlen(names[i]));
        w32(s + 8u,  0x1000u);
        w32(s + 12u, (uint32_t)((i + 1) * 0x1000));
        w32(s + 16u, 0x1000u);
        w32(s + 20u, (uint32_t)((i + 1) * 0x1000));
        w32(s + 36u, chars[i]);
    }

    /* .text: simple RET 12 at 0x1000 (DllMain), NOP + RET at 0x1020 (StartSKSE) */
    buf[0x1000] = 0xC2; buf[0x1001] = 0x0C; buf[0x1002] = 0x00;
    buf[0x1020] = 0x90; buf[0x1021] = 0xC3;

    /* .rdata @ 0x2000: Export Directory (2 exports: #1 StartSKSE -> 0x1020, #2 ForwardFls -> "KERNEL32.FlsAlloc") */
    uint8_t* exp = buf + 0x2000u;
    w32(exp + 16u, 1u);       /* Base = 1 */
    w32(exp + 20u, 2u);       /* NumberOfFunctions = 2 */
    w32(exp + 24u, 2u);       /* NumberOfNames = 2 */
    w32(exp + 28u, 0x2040u);  /* AddressOfFunctions */
    w32(exp + 32u, 0x2050u);  /* AddressOfNames */
    w32(exp + 36u, 0x2060u);  /* AddressOfNameOrdinals */
    w32(buf + 0x2040u, 0x1020u); /* func[0] -> 0x1020 */
    w32(buf + 0x2044u, 0x20A0u); /* func[1] -> forwarder inside [0x2000..0x2200) */
    w32(buf + 0x2050u, 0x2070u); /* name[0] = "StartSKSE" */
    w32(buf + 0x2054u, 0x2080u); /* name[1] = "ForwardFls" */
    w16(buf + 0x2060u, 0u);
    w16(buf + 0x2062u, 1u);
    strcpy((char*)(buf + 0x2070u), "StartSKSE");
    strcpy((char*)(buf + 0x2080u), "ForwardFls");
    strcpy((char*)(buf + 0x20A0u), "KERNEL32.FlsAlloc");

    /* .rdata @ 0x2400: Import Directory (1 DLL, 2 functions) */
    if (imp_dll && imp_fn1) {
        w32(buf + 0x2400u + 0u,  0x2440u); /* OriginalFirstThunk */
        w32(buf + 0x2400u + 12u, 0x2480u); /* Name */
        w32(buf + 0x2400u + 16u, 0x2460u); /* FirstThunk (IAT) */
        strcpy((char*)(buf + 0x2480u), imp_dll);
        w32(buf + 0x2440u, 0x24C0u);
        w32(buf + 0x2460u, 0x24C0u);
        strcpy((char*)(buf + 0x24C2u), imp_fn1);
        if (imp_fn2) {
            w32(buf + 0x2444u, 0x2500u);
            w32(buf + 0x2464u, 0x2500u);
            strcpy((char*)(buf + 0x2502u), imp_fn2);
        }
    }

    /* .rdata @ 0x2800: IMAGE_TLS_DIRECTORY32 (pointers relocated by .reloc!) */
    w32(buf + 0x2800u, pref_base + 0x3020u); /* StartAddressOfRawData */
    w32(buf + 0x2804u, pref_base + 0x3030u); /* EndAddressOfRawData (16 bytes) */
    w32(buf + 0x2808u, pref_base + 0x3010u); /* AddressOfIndex */
    w32(buf + 0x280Cu, 0u);                  /* AddressOfCallBacks */
    w32(buf + 0x2810u, 0x40u);               /* SizeOfZeroFill */

    /* .data @ 0x3000: relocated pointer + TLS raw template bytes */
    w32(buf + 0x3000u, pref_base + 0x1020u);
    w32(buf + 0x3020u, 0xCAFEBABEu);
    w32(buf + 0x3024u, 0x12345678u);

    /* .reloc @ 0x4000: two blocks (page 0x2000 for TLS dir, page 0x3000 for data ptr) */
    /* Block 1: page 0x2000, size 16 bytes (8 hdr + 4 entries = 8 bytes) */
    w32(buf + 0x4000u, 0x2000u);
    w32(buf + 0x4004u, 16u);
    w16(buf + 0x4008u, (3u << 12) | 0x800u);
    w16(buf + 0x400Au, (3u << 12) | 0x804u);
    w16(buf + 0x400Cu, (3u << 12) | 0x808u);
    w16(buf + 0x400Eu, 0u); /* padding */
    /* Block 2: page 0x3000, size 12 bytes */
    w32(buf + 0x4010u, 0x3000u);
    w32(buf + 0x4014u, 12u);
    w16(buf + 0x4018u, (3u << 12) | 0x000u);
    w16(buf + 0x401Au, 0u);
    /* Update BASERELOC total size = 28 bytes */
    w32(dd + 5u * 8u + 4u, 28u);

    *out_size = img_sz;
    return buf;
}

int main(void) {
    assert(skyrecom_memory_init() == 0);
    assert(skyrecom_tls_system_init() == 0);
    assert(skyrecom_dispatcher_init() == 0);
    assert(skyrecom_win32_imports_init() == 0);
    assert(skyrecom_win32_pe_bridges_init() == 0);
    assert(skyrecom_pe_dll_system_init() == 0);

    WIN32_TEB32* main_teb = skyrecom_create_thread_teb(1u, 0x20100000u, 0x20000000u);
    assert(main_teb != NULL);

    skyrecom_pe_dll_set_exec_callback(mock_exec_stdcall);

    /* 1. Verify blocklist rejects Windows D3D9/ENB/OneTweak DLLs */
    assert(skyrecom_pe_dll_check_blocklist("d3d9.dll") != NULL);
    assert(skyrecom_pe_dll_check_blocklist("C:\\Skyrim\\OneTweak.dll") != NULL);
    assert(skyrecom_pe_dll_check_blocklist("skse_1_9_32.dll") == NULL);

    /* 2. Verify 64-bit SSE/AE DLL is cleanly rejected (rc == -3) */
    size_t sz64 = 0;
    uint8_t* pe64 = build_synthetic_pe32_dll(0x10000000u, 0x8664u, NULL, NULL, NULL, &sz64);
    uint32_t base64 = 0;
    assert(skyrecom_pe_dll_load_from_memory(pe64, sz64, "C:\\Skyrim\\sse_plugin.dll", "", 0u, &base64) == -3);
    assert(base64 == 0u);
    free(pe64);

    /* 3. Load relocated PE32 DLL (preferred base 0x00400000 forces relocation into dynamic arena!) */
    size_t szA = 0;
    uint8_t* peA = build_synthetic_pe32_dll(0x00400000u, 0x014Cu, "kernel32.dll",
                                            "FlsAlloc", "TotallyNonExistentWin32Api", &szA);
    uint32_t baseA = 0;
    assert(skyrecom_pe_dll_load_from_memory(peA, szA, "C:\\Skyrim\\skse_1_9_32.dll", "", 0u, &baseA) == 0);
    assert(baseA >= 0x20000000u && baseA < 0xDE000000u);
    assert(baseA < 0x76000000u || baseA >= 0x7F000000u); /* Guarded system/thunk hole */
    free(peA);

    /* Verify DllMain was called with DLL_PROCESS_ATTACH */
    assert(g_exec_calls == 1u);
    assert(g_last_exec_va == baseA + 0x1000u);
    assert(g_last_exec_reason == 1u);

    /* Verify exec range fast check */
    assert(skyrecom_pe_dll_is_exec_va(baseA + 0x1020u) == 1);
    assert(skyrecom_pe_dll_is_exec_va(baseA + 0x3000u) == 0);

    /* Verify HIGHLOW relocation at +0x3000 now points to relocated baseA + 0x1020 */
    const uint8_t* data_ptr = (const uint8_t*)guest_to_host_checked(baseA + 0x3000u, 4u, 0);
    assert(data_ptr != NULL && r32(data_ptr) == baseA + 0x1020u);

    /* Verify Exports: by name, by ordinal #1, and Forwarder ("KERNEL32.FlsAlloc") */
    assert(skyrecom_pe_dll_get_proc_address(baseA, "StartSKSE", 0u) == baseA + 0x1020u);
    assert(skyrecom_pe_dll_get_proc_address(baseA, NULL, 1u) == baseA + 0x1020u);
    uint32_t fwd_fls = skyrecom_pe_dll_get_proc_address(baseA, "ForwardFls", 0u);
    assert(fwd_fls >= SKYRECOM_WIN32_THUNK_BASE && fwd_fls < SKYRECOM_WIN32_THUNK_LIMIT);

    /* Verify IAT slots: slot 0 == canonical FlsAlloc VA (identical to forwarder!), slot 1 == unbridged diagnostic */
    const uint8_t* iat0 = (const uint8_t*)guest_to_host_checked(baseA + 0x2460u, 8u, 0);
    assert(iat0 != NULL);
    assert(r32(iat0) == fwd_fls);
    assert(skyrecom_dispatcher_lookup_raw_bridge(fwd_fls) != NULL);
    uint32_t unb_va = r32(iat0 + 4u);
    assert(unb_va >= SKYRECOM_UNBRIDGED_THUNK_BASE && unb_va < SKYRECOM_UNBRIDGED_THUNK_LIMIT);
    const char* unb_lbl = skyrecom_win32_get_unbridged_label(unb_va);
    assert(unb_lbl != NULL && strstr(unb_lbl, "TotallyNonExistentWin32Api") != NULL);

    /* Verify Multi-Module Static PE .tls populated on existing live TEB + new worker TEB */
    const uint8_t* tls_idx_p = (const uint8_t*)guest_to_host_checked(baseA + 0x3010u, 4u, 0);
    uint32_t tls_idx = r32(tls_idx_p);
    assert(tls_idx >= 1u && tls_idx < SKYRECOM_MAX_PE_TLS_MODULES);
    uint32_t* main_vec = (uint32_t*)guest_to_host(main_teb->ThreadLocalStoragePointer);
    assert(main_vec[tls_idx] != 0u);
    assert(r32((const uint8_t*)guest_to_host(main_vec[tls_idx])) == 0xCAFEBABEu);

    WIN32_TEB32* worker_teb = skyrecom_create_thread_teb(2u, 0x20300000u, 0x20200000u);
    assert(worker_teb != NULL);
    uint32_t* work_vec = (uint32_t*)guest_to_host(worker_teb->ThreadLocalStoragePointer);
    assert(work_vec[tls_idx] != 0u && work_vec[tls_idx] != main_vec[tls_idx]);
    assert(r32((const uint8_t*)guest_to_host(work_vec[tls_idx])) == 0xCAFEBABEu);

    /* 4. Transitive PE32 dependency: DLL B imports StartSKSE from already-loaded skse_1_9_32.dll */
    size_t szB = 0;
    uint8_t* peB = build_synthetic_pe32_dll(0x00400000u, 0x014Cu, "skse_1_9_32.dll",
                                            "StartSKSE", "ForwardFls", &szB);
    uint32_t baseB = 0;
    assert(skyrecom_pe_dll_load_from_memory(peB, szB, "C:\\Skyrim\\Data\\SKSE\\Plugins\\my_plugin.dll", "", 0u, &baseB) == 0);
    assert(baseB != 0u && baseB != baseA);
    free(peB);

    const uint8_t* iatB = (const uint8_t*)guest_to_host_checked(baseB + 0x2460u, 8u, 0);
    assert(r32(iatB) == baseA + 0x1020u);
    assert(r32(iatB + 4u) == fwd_fls);

    /* 4b. Verify newly bridged KERNEL32 & PSAPI APIs (SkyrimOutfitSystem / GreenTea / ArmorAppearance) */
    {
        const char* must_resolve[][2] = {
            { "KERNEL32.dll", "FindFirstFileExA" },
            { "KERNEL32.dll", "GetPrivateProfileSectionA" },
            { "KERNEL32.dll", "GetPrivateProfileSectionNamesA" },
            { "KERNEL32.dll", "GetPrivateProfileSectionW" },
            { "KERNEL32.dll", "GetPrivateProfileSectionNamesW" },
            { "PSAPI.DLL",    "GetModuleInformation" },
            { "KERNEL32.dll", "K32GetModuleInformation" },
            { "PSAPI.DLL",    "EnumProcessModules" },
            { "KERNEL32.dll", "K32EnumProcessModules" },
            { "PSAPI.DLL",    "EnumProcessModulesEx" },
            { "PSAPI.DLL",    "GetModuleBaseNameA" },
            { "PSAPI.DLL",    "GetModuleFileNameExA" },
        };
        for (size_t i = 0; i < sizeof(must_resolve) / sizeof(must_resolve[0]); ++i) {
            uint32_t va = skyrecom_win32_resolve_import_va(must_resolve[i][0], must_resolve[i][1], 0u, 0);
            assert(va >= SKYRECOM_WIN32_THUNK_BASE && va < SKYRECOM_WIN32_THUNK_LIMIT);
            assert(skyrecom_dispatcher_lookup_raw_bridge(va) != NULL);
        }

        /* Invoke EnumProcessModules + GetModuleInformation + GetModuleBaseNameA live on guest stack */
        uint32_t scratch = skyrecom_virtual_alloc(0u, 0x2000u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        assert(scratch != 0u);
        uint32_t stack_va = scratch + 0x1000u;
        uint32_t mods_va  = scratch + 0x100u;
        uint32_t need_va  = scratch + 0x200u;
        uint32_t mi_va    = scratch + 0x240u;
        uint32_t name_va  = scratch + 0x300u;

        SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
        /* Call EnumProcessModules(-1, mods_va, 64, need_va) */
        uint32_t enum_va = skyrecom_win32_resolve_import_va("PSAPI.DLL", "EnumProcessModules", 0u, 0);
        recomp_func_t enum_fn = skyrecom_dispatcher_lookup_raw_bridge(enum_va);
        uint32_t* sp = (uint32_t*)guest_to_host_checked(stack_va, 24u, 1);
        sp[0] = 0xDEADBEEFu; sp[1] = 0xFFFFFFFFu; sp[2] = mods_va; sp[3] = 64u; sp[4] = need_va;
        SKYRECOM_REG_ESP(ctx) = stack_va;
        enum_fn();
        assert(SKYRECOM_REG_EAX(ctx) == 1u);
        assert(SKYRECOM_REG_ESP(ctx) == stack_va + 20u);
        uint32_t needed_bytes = *(const uint32_t*)guest_to_host_checked(need_va, 4u, 0);
        assert(needed_bytes == 12u); /* TESV.exe + baseA + baseB */
        const uint32_t* mods = (const uint32_t*)guest_to_host_checked(mods_va, 12u, 0);
        assert(mods[0] == 0x00400000u && mods[1] == baseA && mods[2] == baseB);

        /* Call GetModuleInformation(-1, baseA, mi_va, 12) */
        uint32_t gmi_va = skyrecom_win32_resolve_import_va("PSAPI.DLL", "GetModuleInformation", 0u, 0);
        recomp_func_t gmi_fn = skyrecom_dispatcher_lookup_raw_bridge(gmi_va);
        sp[0] = 0xDEADBEEFu; sp[1] = 0xFFFFFFFFu; sp[2] = baseA; sp[3] = mi_va; sp[4] = 12u;
        SKYRECOM_REG_ESP(ctx) = stack_va;
        gmi_fn();
        assert(SKYRECOM_REG_EAX(ctx) == 1u);
        assert(SKYRECOM_REG_ESP(ctx) == stack_va + 20u);
        const uint32_t* mi = (const uint32_t*)guest_to_host_checked(mi_va, 12u, 0);
        assert(mi[0] == baseA && mi[1] == 0x5000u && mi[2] == baseA + 0x1000u);

        /* Call GetModuleInformation(-1, 0, mi_va, 12) -> TESV.exe */
        sp[0] = 0xDEADBEEFu; sp[1] = 0xFFFFFFFFu; sp[2] = 0u; sp[3] = mi_va; sp[4] = 12u;
        SKYRECOM_REG_ESP(ctx) = stack_va;
        gmi_fn();
        assert(SKYRECOM_REG_EAX(ctx) == 1u);
        assert(mi[0] == 0x00400000u && mi[1] >= 0x01000000u && mi[2] != 0u);

        /* Call GetModuleBaseNameA(-1, baseA, name_va, 128) */
        uint32_t gbn_va = skyrecom_win32_resolve_import_va("PSAPI.DLL", "GetModuleBaseNameA", 0u, 0);
        recomp_func_t gbn_fn = skyrecom_dispatcher_lookup_raw_bridge(gbn_va);
        sp[0] = 0xDEADBEEFu; sp[1] = 0xFFFFFFFFu; sp[2] = baseA; sp[3] = name_va; sp[4] = 128u;
        SKYRECOM_REG_ESP(ctx) = stack_va;
        gbn_fn();
        assert(SKYRECOM_REG_EAX(ctx) == strlen("skse_1_9_32.dll"));
        assert(strcmp((const char*)guest_to_host_checked(name_va, 16u, 0), "skse_1_9_32.dll") == 0);

        skyrecom_virtual_free(scratch, 0u, MEM_RELEASE);
    }

    /* 5. Clean FreeLibrary triggers DLL_PROCESS_DETACH */
    assert(skyrecom_pe_dll_free(baseB) == 0);
    assert(g_last_exec_va == baseB + 0x1000u && g_last_exec_reason == 0u);
    assert(skyrecom_pe_dll_is_loaded_handle(baseB) == 0);

    skyrecom_destroy_thread_teb(worker_teb);
    skyrecom_destroy_thread_teb(main_teb);
    skyrecom_pe_dll_system_cleanup();
    skyrecom_win32_pe_bridges_cleanup();
    skyrecom_dispatcher_cleanup();
    skyrecom_tls_system_cleanup();
    skyrecom_memory_cleanup();

    printf("ALL PE32 DLL LOADER & MULTI-TLS & BRIDGE TESTS PASSED! (canon=%u, unbridged=%u)\n",
           skyrecom_win32_get_canonical_thunk_count(), skyrecom_win32_get_unbridged_thunk_count());
    return 0;
}
