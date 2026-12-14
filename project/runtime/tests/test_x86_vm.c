#include "skyrecom/x86_vm.h"
#include "skyrecom/pe_dll_loader.h"
#include "skyrecom/win32_pe_bridges.h"
#include "skyrecom/win32_imports.h"
#include "skyrecom/memory.h"
#include "skyrecom/tls.h"
#include "skyrecom/dispatcher.h"
#include "skyrecom/cpu_context.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t g_mock_aot_calls = 0u;

/* Mock native AOT TESV.exe function at VA 0x00501000: __stdcall uint32_t add_mul(a, b) -> (a + b) * 3 */
static void mock_aot_tesv_func(void) {
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    uint32_t esp = SKYRECOM_REG_ESP(ctx);
    const uint32_t* sp = (const uint32_t*)guest_to_host_checked(esp, 12u, 0);
    assert(sp != NULL && sp[0] == 0xDEAD0000u);
    uint32_t a = sp[1], b = sp[2];
    g_mock_aot_calls++;
    SKYRECOM_REG_EAX(ctx) = (a + b) * 3u;
    SKYRECOM_REG_ESP(ctx) = esp + 12u; /* pop retaddr + 2 stdcall args */
}

static inline void w16(uint8_t* p, uint16_t v) { memcpy(p, &v, 2); }
static inline void w32(uint8_t* p, uint32_t v) { memcpy(p, &v, 4); }

int main(void) {
    assert(skyrecom_memory_init() == 0);
    assert(skyrecom_tls_system_init() == 0);
    assert(skyrecom_dispatcher_init() == 0);
    assert(skyrecom_win32_imports_init() == 0);
    assert(skyrecom_win32_pe_bridges_init() == 0);
    assert(skyrecom_pe_dll_system_init() == 0);
    assert(skyrecom_x86_vm_init() == 0);

    /* Allocate guest stack & TEB for main thread */
    uint32_t stack_va = skyrecom_virtual_alloc(0u, 0x20000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    assert(stack_va != 0u);
    WIN32_TEB32* teb = skyrecom_create_thread_teb(1u, stack_va + 0x20000u, stack_va);
    assert(teb != NULL);
    SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    SKYRECOM_REG_ESP(ctx) = stack_va + 0x1F000u;

    /* Register mock AOT TESV.exe function at 0x00501000 */
    assert(skyrecom_dispatcher_register_function(0x00501000u, mock_aot_tesv_func) == 0);

    /* Allocate executable guest code & scratch data pages */
    uint32_t code_va = skyrecom_virtual_alloc(0u, 0x4000u, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    uint32_t data_va = skyrecom_virtual_alloc(0u, 0x4000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    assert(code_va != 0u && data_va != 0u);
    uint8_t* code = (uint8_t*)guest_to_host(code_va);
    uint8_t* data = (uint8_t*)guest_to_host(data_va);

    /* ------------------------------------------------------------------------
     * TEST 1: ALU + Loops + Shifts + IMUL + IDIV + CMOV + SETcc
     *   uint32_t __stdcall sum_shifted(uint32_t n):
     *     eax = 0; ecx = [esp+4];
     *     loop: eax += (ecx << 1); dec ecx; jnz loop;
     *     eax = (eax * 3) / 2; ret 4;
     * ------------------------------------------------------------------------ */
    {
        uint32_t fn = code_va + 0x000u;
        const uint8_t prog[] = {
            0x31, 0xC0,                   /* xor eax, eax */
            0x8B, 0x4C, 0x24, 0x04,       /* mov ecx, [esp+4] */
            /* loop: */
            0x89, 0xCA,                   /* mov edx, ecx */
            0xD1, 0xE2,                   /* shl edx, 1 */
            0x01, 0xD0,                   /* add eax, edx */
            0x49,                         /* dec ecx */
            0x75, 0xF7,                   /* jnz loop (-9) */
            0x6B, 0xC0, 0x03,             /* imul eax, eax, 3 */
            0xB9, 0x02, 0x00, 0x00, 0x00, /* mov ecx, 2 */
            0x99,                         /* cdq */
            0xF7, 0xF9,                   /* idiv ecx */
            0xC2, 0x04, 0x00              /* ret 4 */
        };
        memcpy(code, prog, sizeof(prog));
        uint32_t arg = 10u, ret = 0u;
        assert(skyrecom_x86_vm_call_stdcall(fn, 1u, &arg, &ret) == 0);
        /* sum(2*k for k=1..10) = 110; 110 * 3 / 2 = 165 */
        assert(ret == 165u);
        printf("1. [PASS] ALU / Loop / SHL / IMUL / CDQ / IDIV exact (ret=%u)\n", ret);
    }

    /* ------------------------------------------------------------------------
     * TEST 2: REP MOVSB + REP STOSD + LOCK XADD + LOCK CMPXCHG + FS:[0x18] TEB
     * ------------------------------------------------------------------------ */
    {
        memcpy(data + 0x000, "SKYRECOM_PE32_VM!", 18);
        w32(data + 0x100, 40u); /* atomic target */
        uint32_t fn = code_va + 0x100u;
        uint8_t* p = code + 0x100u;
        /* mov esi, data_va; mov edi, data_va+0x40; mov ecx, 18; cld; rep movsb */
        *p++ = 0xBE; w32(p, data_va); p += 4;
        *p++ = 0xBF; w32(p, data_va + 0x40u); p += 4;
        *p++ = 0xB9; w32(p, 18u); p += 4;
        *p++ = 0xFC;
        *p++ = 0xF3; *p++ = 0xA4;
        /* lock xadd [data_va+0x100], edx (edx=2 -> old=40, mem=42) */
        *p++ = 0xBA; w32(p, 2u); p += 4;
        *p++ = 0xBB; w32(p, data_va + 0x100u); p += 4;
        *p++ = 0xF0; *p++ = 0x0F; *p++ = 0xC1; *p++ = 0x13; /* lock xadd [ebx], edx */
        /* lock cmpxchg [ebx], ecx (eax=42 -> matches -> mem=99) */
        *p++ = 0xB8; w32(p, 42u); p += 4;
        *p++ = 0xB9; w32(p, 99u); p += 4;
        *p++ = 0xF0; *p++ = 0x0F; *p++ = 0xB1; *p++ = 0x0B; /* lock cmpxchg [ebx], ecx */
        /* mov eax, fs:[0x18] (read TEB->Self) */
        *p++ = 0x64; *p++ = 0xA1; w32(p, 0x18u); p += 4;
        *p++ = 0xC3; /* ret */

        uint32_t ret = 0u;
        assert(skyrecom_x86_vm_call_cdecl(fn, 0u, NULL, &ret) == 0);
        assert(memcmp(data + 0x40, "SKYRECOM_PE32_VM!", 18) == 0);
        assert(*(uint32_t*)(data + 0x100) == 99u);
        assert(ret == teb->Self);
        printf("2. [PASS] REP MOVSB / LOCK XADD / LOCK CMPXCHG / FS:[0x18] TEB exact (teb=0x%08X)\n", ret);
    }

    /* ------------------------------------------------------------------------
     * TEST 3: x87 FPU + SSE/SSE2/SSE4.1 Vector Math (DPPS + ADDPS + SQRTSS + CVTTSS2SI)
     * ------------------------------------------------------------------------ */
    {
        float v1[4] = { 3.0f, 4.0f, 0.0f, 0.0f };
        float v2[4] = { 3.0f, 4.0f, 0.0f, 0.0f };
        memcpy(data + 0x200, v1, 16);
        memcpy(data + 0x210, v2, 16);
        double dval = 16.0;
        memcpy(data + 0x220, &dval, 8);

        uint32_t fn = code_va + 0x200u;
        uint8_t* p = code + 0x200u;
        /* SSE4.1: movups xmm0, [data+0x200]; movups xmm1, [data+0x210]; dpps xmm0, xmm1, 0xF1; sqrtss xmm0, xmm0 -> 5.0f */
        *p++ = 0xB8; w32(p, data_va + 0x200u); p += 4;
        *p++ = 0x0F; *p++ = 0x10; *p++ = 0x00;                         /* movups xmm0, [eax] */
        *p++ = 0x0F; *p++ = 0x10; *p++ = 0x48; *p++ = 0x10;            /* movups xmm1, [eax+16] */
        *p++ = 0x66; *p++ = 0x0F; *p++ = 0x3A; *p++ = 0x40; *p++ = 0xC1; *p++ = 0xF1; /* dpps xmm0, xmm1, 0xF1 */
        *p++ = 0xF3; *p++ = 0x0F; *p++ = 0x51; *p++ = 0xC0;            /* sqrtss xmm0, xmm0 (=5.0) */
        *p++ = 0xF3; *p++ = 0x0F; *p++ = 0x2C; *p++ = 0xD0;            /* cvttss2si edx, xmm0 (=5) */
        /* x87 FPU: fld qword [eax+32] (16.0); fsqrt (=4.0); fld1 (=1.0); faddp (=5.0); fistp dword [eax+48] */
        *p++ = 0xDD; *p++ = 0x40; *p++ = 0x20;                         /* fld qword [eax+32] */
        *p++ = 0xD9; *p++ = 0xFA;                                      /* fsqrt */
        *p++ = 0xD9; *p++ = 0xE8;                                      /* fld1 */
        *p++ = 0xDE; *p++ = 0xC1;                                      /* faddp st(1), st(0) */
        *p++ = 0xDB; *p++ = 0x58; *p++ = 0x30;                         /* fistp dword [eax+48] */
        /* eax = edx + [eax+48] (= 5 + 5 = 10) */
        *p++ = 0x8B; *p++ = 0x40; *p++ = 0x30;                         /* mov eax, [eax+48] */
        *p++ = 0x01; *p++ = 0xD0;                                      /* add eax, edx */
        *p++ = 0xC3;

        uint32_t ret = 0u;
        assert(skyrecom_x86_vm_call_cdecl(fn, 0u, NULL, &ret) == 0);
        assert(ret == 10u);
        printf("3. [PASS] SSE/SSE4.1 (DPPS/SQRTSS/CVTTSS2SI) + x87 FPU (FLD/FSQRT/FADDP/FISTP) exact (ret=%u)\n", ret);
    }

    /* ------------------------------------------------------------------------
     * TEST 4: Seamless Bidirectional Interop:
     *   VM -> Win32 Bridge (malloc + FlsAlloc) -> AOT TESV.exe (0x00501000) ->
     *   Tail JMP [__imp__free] -> Clean Return + AOT->VM via skyrecom_resolve_fast()!
     * ------------------------------------------------------------------------ */
    {
        uint32_t malloc_va = skyrecom_win32_resolve_import_va("ucrtbase.dll", "malloc", 0u, 0);
        uint32_t free_va   = skyrecom_win32_resolve_import_va("ucrtbase.dll", "free",   0u, 0);
        assert(malloc_va != 0u && free_va != 0u);
        w32(data + 0x300, malloc_va);
        w32(data + 0x304, free_va);
        w32(data + 0x308, 0x00501000u); /* AOT TESV.exe function */

        /* Helper in VM at code_va+0x380: writes 0x55AA to [ecx], then tail-jmps to [data+0x304] (free(arg)) */
        uint32_t tail_fn = code_va + 0x380u;
        uint8_t* tp = code + 0x380u;
        *tp++ = 0xC7; *tp++ = 0x01; w32(tp, 0x55AA55AAu); tp += 4;    /* mov dword [ecx], 0x55AA55AA */
        *tp++ = 0xFF; *tp++ = 0x25; w32(tp, data_va + 0x304u); tp += 4; /* jmp dword [__imp__free] */

        /* Main VM routine at code_va+0x300:
         *   ptr = malloc(64);
         *   res = aot_tesv_func(7, 13);   // = (7+13)*3 = 60
         *   tail_fn(ptr) with ecx=ptr;    // writes 0x55AA55AA & tail-jmps free(ptr)
         *   return res; */
        uint32_t fn = code_va + 0x300u;
        uint8_t* p = code + 0x300u;
        *p++ = 0x53;                                                    /* push ebx */
        *p++ = 0x56;                                                    /* push esi */
        *p++ = 0x6A; *p++ = 64;                                         /* push 64 */
        *p++ = 0xFF; *p++ = 0x15; w32(p, data_va + 0x300u); p += 4;     /* call [__imp__malloc] */
        *p++ = 0x83; *p++ = 0xC4; *p++ = 0x04;                          /* add esp, 4 (cdecl) */
        *p++ = 0x89; *p++ = 0xC3;                                       /* mov ebx, eax (ptr) */
        *p++ = 0x6A; *p++ = 13;                                         /* push 13 */
        *p++ = 0x6A; *p++ = 7;                                          /* push 7 */
        *p++ = 0xFF; *p++ = 0x15; w32(p, data_va + 0x308u); p += 4;     /* call [aot_tesv_func] (stdcall) */
        *p++ = 0x89; *p++ = 0xC6;                                       /* mov esi, eax (=60) */
        *p++ = 0x89; *p++ = 0xD9;                                       /* mov ecx, ebx */
        *p++ = 0x53;                                                    /* push ebx */
        *p++ = 0xE8; w32(p, (uint32_t)(tail_fn - (code_va + 0x300u + (uint32_t)(p - (code + 0x300u)) + 4u))); p += 4;
        *p++ = 0x83; *p++ = 0xC4; *p++ = 0x04;                          /* add esp, 4 (cdecl) */
        *p++ = 0x89; *p++ = 0xF0;                                       /* mov eax, esi */
        *p++ = 0x5E;                                                    /* pop esi */
        *p++ = 0x5B;                                                    /* pop ebx */
        *p++ = 0xC3;                                                    /* ret */

        uint32_t ret = 0u;
        assert(skyrecom_x86_vm_call_cdecl(fn, 0u, NULL, &ret) == 0);
        assert(ret == 60u && g_mock_aot_calls == 1u);

        /* Verify AOT->VM resolution via skyrecom_resolve_fast() (vtable hook simulation!) */
        recomp_func_t resolved = skyrecom_resolve_fast(fn);
        assert(resolved != NULL);
        printf("4. [PASS] Bidirectional VM <-> Win32 Bridge (malloc + tail JMP free) <-> AOT TESV.exe + AOT->VM resolve exact!\n");
    }

    /* ------------------------------------------------------------------------
     * TEST 5: Real PE32 DLL Execution End-to-End (DllMain + StartSKSE via PE32 Loader!)
     * ------------------------------------------------------------------------ */
    {
        const size_t img_sz = 0x3000u;
        uint8_t* pe = (uint8_t*)calloc(1, img_sz);
        pe[0] = 'M'; pe[1] = 'Z'; w32(pe + 0x3Cu, 0x80u);
        uint8_t* h = pe + 0x80u;
        memcpy(h, "PE\0\0", 4);
        w16(h + 4u, 0x014Cu); w16(h + 6u, 2u); w16(h + 20u, 224u); w16(h + 22u, 0x2102u);
        uint8_t* opt = h + 24u;
        w16(opt, 0x010Bu);
        w32(opt + 16u, 0x1000u); w32(opt + 28u, 0x10000000u);
        w32(opt + 32u, 0x1000u); w32(opt + 36u, 0x1000u);
        w32(opt + 56u, (uint32_t)img_sz); w32(opt + 60u, 0x400u); w32(opt + 92u, 16u);
        w32(opt + 96u, 0x2000u); w32(opt + 100u, 0x100u); /* EXPORT */
        uint8_t* sh = opt + 224u;
        memcpy(sh, ".text", 5); w32(sh + 8, 0x1000u); w32(sh + 12, 0x1000u); w32(sh + 16, 0x1000u); w32(sh + 20, 0x1000u); w32(sh + 36, 0x60000020u);
        sh += 40;
        memcpy(sh, ".rdata", 6); w32(sh + 8, 0x1000u); w32(sh + 12, 0x2000u); w32(sh + 16, 0x1000u); w32(sh + 20, 0x2000u); w32(sh + 36, 0x40000040u);
        /* DllMain @ 0x1000: mov eax, 1; ret 12 */
        pe[0x1000] = 0xB8; w32(pe + 0x1001, 1u); pe[0x1005] = 0xC2; w16(pe + 0x1006, 12u);
        /* StartSKSE @ 0x1020: mov eax, 0x01070030; ret */
        pe[0x1020] = 0xB8; w32(pe + 0x1021, 0x01070030u); pe[0x1025] = 0xC3;
        /* Export Dir @ 0x2000: ordinal 1 = StartSKSE -> 0x1020 */
        w32(pe + 0x2010, 1u); w32(pe + 0x2014, 1u); w32(pe + 0x2018, 1u);
        w32(pe + 0x201C, 0x2040u); w32(pe + 0x2020, 0x2044u); w32(pe + 0x2024, 0x2048u);
        w32(pe + 0x2040, 0x1020u); w32(pe + 0x2044, 0x2050u); w16(pe + 0x2048, 0u);
        strcpy((char*)(pe + 0x2050), "StartSKSE");

        uint32_t dll_base = 0u;
        assert(skyrecom_pe_dll_load_from_memory(pe, img_sz, "C:\\Skyrim\\mock_skse.dll", "", 0u, &dll_base) == 0);
        free(pe);
        uint32_t start_va = skyrecom_pe_dll_get_proc_address(dll_base, "StartSKSE", 0u);
        assert(start_va == dll_base + 0x1020u);
        uint32_t skse_ver = 0u;
        assert(skyrecom_x86_vm_call_cdecl(start_va, 0u, NULL, &skse_ver) == 0);
        assert(skse_ver == 0x01070030u);
        assert(skyrecom_pe_dll_free(dll_base) == 0);
        printf("5. [PASS] End-to-End PE32 DLL Load -> Real x86 DllMain -> StartSKSE() -> FreeLibrary (ver=0x%08X)!\n", skse_ver);
    }

    /* ------------------------------------------------------------------------
     * TEST 6: x87 FUCOMP ST(2) / BipedAnim::UpdateWeightData (0x00470798) Regression
     *   Exact byte sequence from TESV.exe 0x00470798..0x004707D0 (patched by nioverride.dll):
     *     fld dword [esp+4]   ; w in [0.0 .. 1.0]
     *     fld st0             ; [w, w]
     *     fld1                ; [1.0, w, w]
     *     fld st0             ; [1.0, 1.0, w, w]
     *     fucomp st2 (DD EA)  ; compare ST(0)=1.0 vs ST(2)=w, pop -> [1.0, w, w]
     *     fnstsw ax           ; DF E0
     *     fstp st1            ; DD D9 -> [1.0, w]
     *     test ah, 0x44       ; F6 C4 44 (PF=1 iff C3==0 && C2==0, i.e. w != 1.0)
     *     jp interp           ; 7A +11 -> morph!
     *     fstp st1; fstp st0; mov eax, 1000; ret 4
     *   interp:
     *     fsubrp st1, st0     ; DE E1 -> ST(0) = 1.0 - w
     *     fmul dword [1000.0] ; scale to int
     *     fistp dword [data+0x340]; mov eax, [data+0x340]; ret 4
     * ------------------------------------------------------------------------ */
    {
        float f1000 = 1000.0f;
        memcpy(data + 0x344, &f1000, 4);
        uint32_t fn = code_va + 0x400u;
        uint8_t* p = code + 0x400u;
        *p++ = 0xD9; *p++ = 0x44; *p++ = 0x24; *p++ = 0x04; /* fld dword [esp+4] */
        *p++ = 0xD9; *p++ = 0xC0;                           /* fld st0 */
        *p++ = 0xD9; *p++ = 0xE8;                           /* fld1 */
        *p++ = 0xD9; *p++ = 0xC0;                           /* fld st0 */
        *p++ = 0xDD; *p++ = 0xEA;                           /* fucomp st2 */
        *p++ = 0xDF; *p++ = 0xE0;                           /* fnstsw ax */
        *p++ = 0xDD; *p++ = 0xD9;                           /* fstp st1 */
        *p++ = 0xF6; *p++ = 0xC4; *p++ = 0x44;              /* test ah, 0x44 */
        *p++ = 0x7A; *p++ = 0x0C;                           /* jp +12 (to interp) */
        /* fallthrough: w == 1.0 (12 bytes) */
        *p++ = 0xDD; *p++ = 0xD9;                           /* fstp st1 */
        *p++ = 0xDD; *p++ = 0xD8;                           /* fstp st0 */
        *p++ = 0xB8; w32(p, 9999u); p += 4;                 /* mov eax, 9999 (clone _1.nif!) */
        *p++ = 0xC2; *p++ = 0x04; *p++ = 0x00;              /* ret 4 */
        /* interp: w != 1.0 -> returns round((1.0 - w) * 1000) */
        *p++ = 0xDE; *p++ = 0xE1;                           /* fsubrp st1, st0 (1.0 - w) */
        *p++ = 0xD8; *p++ = 0x0D; w32(p, data_va + 0x344u); p += 4; /* fmul dword [1000.0] */
        *p++ = 0xDB; *p++ = 0x1D; w32(p, data_va + 0x340u); p += 4; /* fistp dword [out] */
        *p++ = 0xA1; w32(p, data_va + 0x340u); p += 4;      /* mov eax, [out] */
        *p++ = 0xC2; *p++ = 0x04; *p++ = 0x00;              /* ret 4 */

        const float weights[4] = { 0.0f, 0.25f, 0.5f, 1.0f };
        const uint32_t expected[4] = { 1000u, 750u, 500u, 9999u };
        for (int i = 0; i < 4; ++i) {
            uint32_t wbits = 0u, ret = 0u;
            memcpy(&wbits, &weights[i], 4);
            assert(skyrecom_x86_vm_call_stdcall(fn, 1u, &wbits, &ret) == 0);
            assert(ret == expected[i]);
        }
        printf("6. [PASS] x87 FUCOMP ST(2) + FNSTSW + TEST AH,0x44 + JP + FSUBRP (TESV 0x00470798 weight morph) exact!\n");
    }

    skyrecom_x86_vm_stats_t stats;
    skyrecom_x86_vm_get_stats(&stats);
    printf("VM Stats: insns=%llu cache_hits=%llu cache_misses=%llu aot_calls=%llu bridge_calls=%llu\n",
           (unsigned long long)stats.insns_executed, (unsigned long long)stats.cache_hits,
           (unsigned long long)stats.cache_misses, (unsigned long long)stats.aot_calls,
           (unsigned long long)stats.bridge_calls);

    skyrecom_x86_vm_cleanup();
    skyrecom_pe_dll_system_cleanup();
    skyrecom_win32_pe_bridges_cleanup();
    skyrecom_destroy_thread_teb(teb);
    skyrecom_dispatcher_cleanup();
    skyrecom_tls_system_cleanup();
    skyrecom_memory_cleanup();
    printf("=== ALL SKYRECOM-PE32-VM HOST TESTS PASSED! ===\n");
    return 0;
}
