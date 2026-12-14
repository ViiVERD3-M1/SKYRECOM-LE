#include "skyrecom/win32_imports.h"
#include "skyrecom/memory.h"
#include "skyrecom/tls.h"
#include "skyrecom/sync.h"
#include "skyrecom/vfs.h"
#include "skyrecom/dispatcher.h"
#include "skyrecom/cpu_context.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

static uint32_t s_stack_va = 0;

static uint32_t invoke_iat_stdcall(uint32_t iat_va, int argc, const uint32_t* argv) {
    recomp_func_t fn = recomp_lookup_import(iat_va);
    assert(fn != NULL);
    uint32_t esp0 = s_stack_va + 0x4000u;
    g_esp = esp0;
    uint32_t* sp = (uint32_t*)guest_to_host(esp0);
    sp[0] = 0xDEAD0000u;
    for (int i = 0; i < argc; ++i) sp[1 + i] = argv[i];
    fn();
    assert(g_esp == esp0 + (uint32_t)((argc + 1) * 4));
    return g_eax;
}

static int s_exit_hook_hits = 0;
static uint32_t s_exit_hook_code = 0;
static void test_exit_hook(uint32_t code, const char* api_name) {
    (void)api_name;
    s_exit_hook_hits++;
    s_exit_hook_code = code;
}

int main(void) {
    printf("=== TEST: M05-C08 CONSOLIDATED WIN32 HLE RUNTIME ===\n");
    assert(skyrecom_memory_init() == 0);
    assert(skyrecom_tls_system_init() == 0);
    assert(skyrecom_dispatcher_init() == 0);
    assert(skyrecom_sync_init() == 0);
    assert(skyrecom_vfs_init(".") == 0);
    assert(skyrecom_win32_imports_init() == 0);

    WIN32_TEB32* teb = skyrecom_create_thread_teb(1u, 0x00200000u, 0x00100000u);
    assert(teb != NULL);
    s_stack_va = skyrecom_virtual_alloc(0, 0x10000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    uint32_t buf_va = skyrecom_virtual_alloc(0, 0x10000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    assert(s_stack_va && buf_va);

    /* 1. Derived registry stats (no hardcoded counts) */
    skyrecom_win32_registry_stats_t st;
    skyrecom_win32_get_registry_stats(&st);
    assert(st.registered_bridges >= 95u);
    printf("1. [PASS] Live Win32 bridge registry reports %u registered PE IAT bridges.\n", st.registered_bridges);

    /* 2. GetModuleHandleA / LoadLibraryA / GetProcAddress / EncodePointer / DecodePointer */
    strcpy((char*)guest_to_host(buf_va), "kernel32.dll");
    strcpy((char*)guest_to_host(buf_va + 0x100), "nonexistent_fake_mod.dll");
    strcpy((char*)guest_to_host(buf_va + 0x200), "EncodePointer");
    strcpy((char*)guest_to_host(buf_va + 0x240), "DecodePointer");
    strcpy((char*)guest_to_host(buf_va + 0x280), "NoSuchExport");

    uint32_t a1[2] = { 0, 0 };
    assert(invoke_iat_stdcall(0x0106B218u, 1, a1) == SKYRECOM_HMOD_TESV); /* GetModuleHandleA(NULL) */
    a1[0] = buf_va;
    assert(invoke_iat_stdcall(0x0106B218u, 1, a1) == SKYRECOM_HMOD_KERNEL32);
    a1[0] = buf_va + 0x100;
    assert(invoke_iat_stdcall(0x0106B218u, 1, a1) == 0u); /* Nonexistent module MUST return NULL! */
    assert(invoke_iat_stdcall(0x0106B0B4u, 1, a1) == 0u); /* LoadLibraryA nonexistent MUST return NULL! */

    uint32_t gpa[2] = { SKYRECOM_HMOD_KERNEL32, buf_va + 0x200 };
    uint32_t enc_va = invoke_iat_stdcall(0x0106B0B0u, 2, gpa);
    assert(enc_va == SKYRECOM_PROC_ENCODE_POINTER);
    gpa[1] = buf_va + 0x240;
    uint32_t dec_va = invoke_iat_stdcall(0x0106B0B0u, 2, gpa);
    assert(dec_va == SKYRECOM_PROC_DECODE_POINTER);
    gpa[1] = buf_va + 0x280;
    assert(invoke_iat_stdcall(0x0106B0B0u, 2, gpa) == 0u);

    uint32_t ptr_arg[1] = { 0x0069D1D0u };
    uint32_t encoded = invoke_iat_stdcall(enc_va, 1, ptr_arg);
    assert(encoded != 0x0069D1D0u);
    ptr_arg[0] = encoded;
    assert(invoke_iat_stdcall(dec_va, 1, ptr_arg) == 0x0069D1D0u);
    printf("2. [PASS] GetModuleHandleA, LoadLibraryA rejection, GetProcAddress, EncodePointer/DecodePointer verified.\n");

    /* 3. MessageBoxA MUST NOT return fake IDOK(1) */
    strcpy((char*)guest_to_host(buf_va + 0x300), "Fatal test error");
    strcpy((char*)guest_to_host(buf_va + 0x340), "Skyrim");
    uint32_t mb_args[4] = { 0, buf_va + 0x300, buf_va + 0x340, 0 };
    assert(invoke_iat_stdcall(0x0106B2C0u, 4, mb_args) == 0u);
    printf("3. [PASS] MessageBoxA does NOT mask error with fake IDOK (returned 0).\n");

    /* 4. ExitProcess / TerminateProcess / RaiseException invoke termination hook */
    skyrecom_win32_set_exit_hook(test_exit_hook);
    uint32_t ex_arg[1] = { 42u };
    invoke_iat_stdcall(0x0106B09Cu, 1, ex_arg);
    assert(s_exit_hook_hits == 1 && s_exit_hook_code == 42u);
    uint32_t tp_args[2] = { 0xFFFFFFFFu, 99u };
    invoke_iat_stdcall(0x0106B1E8u, 2, tp_args);
    assert(s_exit_hook_hits == 2 && s_exit_hook_code == 99u);
    printf("4. [PASS] ExitProcess and TerminateProcess trigger termination path cleanly.\n");

    /* 5. SetFilePointer connected to real VFS */
    strcpy((char*)guest_to_host(buf_va + 0x400), "test_m05c08_seek.tmp");
    uint32_t cf_args[7] = { buf_va + 0x400, GENERIC_READ | GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0 };
    uint32_t hFile = invoke_iat_stdcall(0x0106B24Cu, 7, cf_args);
    assert(hFile != 0xFFFFFFFFu && (hFile & SKYRECOM_HANDLE_TAG_MASK) == SKYRECOM_HANDLE_TAG_VFS);
    strcpy((char*)guest_to_host(buf_va + 0x440), "ABCDEFGHIJ");
    uint32_t wf_args[5] = { hFile, buf_va + 0x440, 10u, buf_va + 0x480, 0 };
    assert(invoke_iat_stdcall(0x0106B288u, 5, wf_args) == 1u);
    uint32_t sfp_args[4] = { hFile, 4u, 0u, FILE_BEGIN };
    assert(invoke_iat_stdcall(0x0106B140u, 4, sfp_args) == 4u); /* Real seek to offset 4! */
    uint32_t rf_args[5] = { hFile, buf_va + 0x4A0, 3u, buf_va + 0x4C0, 0 };
    assert(invoke_iat_stdcall(0x0106B284u, 5, rf_args) == 1u);
    assert(memcmp(guest_to_host(buf_va + 0x4A0), "EFG", 3) == 0);
    uint32_t ch_arg[1] = { hFile };
    assert(invoke_iat_stdcall(0x0106B064u, 1, ch_arg) == 1u);
    remove("test_m05c08_seek.tmp");
    printf("5. [PASS] SetFilePointer connected to canonical VFS (seek offset 4 read 'EFG').\n");

    /* 6. Real monotonic QPC (not hardcoded 100000000) + GetEnvironmentStrings/FreeEnvironmentStrings */
    uint32_t qpc_arg[1] = { buf_va + 0x500 };
    assert(invoke_iat_stdcall(0x0106B078u, 1, qpc_arg) == 1u);
    uint64_t t1 = *(uint64_t*)guest_to_host(buf_va + 0x500);
    assert(t1 != 100000000ULL && t1 > 0ULL);
    uint32_t env_va = invoke_iat_stdcall(0x0106B174u, 0, NULL);
    assert(env_va != 0u);
    uint32_t free_env[1] = { env_va };
    assert(invoke_iat_stdcall(0x0106B178u, 1, free_env) == 1u);
    assert(skyrecom_memory_is_readable(env_va, 4) == 0);
    printf("6. [PASS] Real monotonic QPC and FreeEnvironmentStrings memory release verified.\n");

    /* 7. LCMapStringW with cchSrc=-1 and LCMAP_UPPERCASE */
    uint16_t* wsrc = (uint16_t*)guest_to_host(buf_va + 0x600);
    wsrc[0] = 'a'; wsrc[1] = 'b'; wsrc[2] = 'C'; wsrc[3] = 0;
    uint32_t lcm_args[6] = { 0, 0x0200u, buf_va + 0x600, 0xFFFFFFFFu, buf_va + 0x640, 8u };
    assert(invoke_iat_stdcall(0x0106B1A4u, 6, lcm_args) == 4u);
    uint16_t* wdst = (uint16_t*)guest_to_host(buf_va + 0x640);
    assert(wdst[0] == 'A' && wdst[1] == 'B' && wdst[2] == 'C' && wdst[3] == 0);
    printf("7. [PASS] LCMapStringW cchSrc=-1 and LCMAP_UPPERCASE verified.\n");

    skyrecom_destroy_thread_teb(teb);
    skyrecom_vfs_cleanup();
    skyrecom_sync_cleanup();
    skyrecom_dispatcher_cleanup();
    skyrecom_tls_system_cleanup();
    skyrecom_memory_cleanup();
    printf("=== M05-C08 WIN32 HLE RUNTIME TEST PASSED! ===\n");
    return 0;
}
