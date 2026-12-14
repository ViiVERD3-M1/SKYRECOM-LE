#define _CRT_SECURE_NO_WARNINGS
#include "skyrecom/memory.h"
#include "skyrecom/pe_layout.h"
#include "skyrecom/tls.h"
#include "skyrecom/cpu_context.h"
#include "skyrecom/dispatcher.h"
#include "skyrecom/sync.h"
#include "skyrecom/vfs.h"
#include "skyrecom/window.h"
#include "skyrecom/bink.h"
#include "skyrecom/audio.h"
#include "skyrecom/win32_imports.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int s_wndproc_called = 0;
static uint32_t s_last_wnd_msg = 0;
static void mock_guest_wndproc(void) {
    uint32_t esp = g_esp;
    uint32_t* args = (uint32_t*)guest_to_host(esp + 4u);
    s_wndproc_called++;
    s_last_wnd_msg = args ? args[1] : 0u;
    g_eax = 0x12345678u;
    g_esp = esp + 20u; /* stdcall 4 args (16 bytes) + retaddr (4 bytes) */
}

static uint32_t s_thread_exit_seen = 0;
static void mock_guest_exit_thread_worker(void) {
    uint32_t esp = g_esp;
    g_esp = esp + 8u; /* stdcall(4 bytes) + ret */
    skyrecom_exit_thread(777u);
    s_thread_exit_seen = 1u; /* Unreachable after longjmp */
}

static uint32_t s_mock_bink_open_calls = 0;
static uint32_t mock_bink_open_fn(const char* name, uint32_t flags) {
    (void)name; (void)flags;
    s_mock_bink_open_calls++;
    return 0xB1000001u;
}
static uint32_t mock_bink_do_frame(uint32_t h) { (void)h; return 1u; }
static void     mock_bink_close(uint32_t h)    { (void)h; }

static void call_stdcall_va(uint32_t iat_va, const uint32_t* args, int nargs) {
    recomp_func_t fn = recomp_lookup_import(iat_va);
    assert(fn != NULL);
    uint32_t esp0 = g_esp;
    for (int i = nargs - 1; i >= 0; --i) {
        g_esp -= 4u;
        *(uint32_t*)guest_to_host(g_esp) = args[i];
    }
    g_esp -= 4u;
    *(uint32_t*)guest_to_host(g_esp) = 0xDEAD0001u;
    fn();
    assert(g_esp == esp0);
}

static void call_cdecl_va(uint32_t iat_va, const uint32_t* args, int nargs) {
    recomp_func_t fn = recomp_lookup_import(iat_va);
    assert(fn != NULL);
    uint32_t esp0 = g_esp;
    for (int i = nargs - 1; i >= 0; --i) {
        g_esp -= 4u;
        *(uint32_t*)guest_to_host(g_esp) = args[i];
    }
    g_esp -= 4u;
    *(uint32_t*)guest_to_host(g_esp) = 0xDEAD0001u;
    fn();
    g_esp += (uint32_t)(nargs * 4);
    assert(g_esp == esp0);
}

int main(void) {
    printf("=== TEST: M06 ENGINE SUBSYSTEMS (PE/MEM64K/SYNC/VFS/WINDOW/BINK/WIN32) ===\n");

    assert(skyrecom_memory_init() == 0);
    assert(skyrecom_tls_system_init() == 0);
    assert(skyrecom_dispatcher_init() == 0);
    assert(skyrecom_sync_init() == 0);
    assert(skyrecom_vfs_init("D:\\SKYRECOM LE\\The Elder Scrolls V Skyrim - Legendary Edition") == 0);
    skyrecom_vfs_set_user_root("D:\\SKYRECOM LE\\project\\lab_userdata\\test_tmp");
    assert(skyrecom_win32_imports_init() == 0);

    uint32_t stack_va = skyrecom_virtual_alloc(0x00100000u, 0x00100000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    assert(stack_va == 0x00100000u);
    WIN32_TEB32* teb = skyrecom_create_thread_teb(1u, 0x00200000u, 0x00100000u);
    assert(teb != NULL);
    skyrecom_cpu_ctx_init(&g_main_cpu_ctx, 1u, teb->Self, 0x001F0000u);

    /* 1. Memory 64 KiB VirtualAlloc granularity invariant */
    uint32_t va1 = skyrecom_virtual_alloc(0, 0x3000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    uint32_t va2 = skyrecom_virtual_alloc(0, 0x01000000u, MEM_RESERVE, PAGE_NOACCESS);
    assert(va1 != 0 && (va1 & 0xFFFFu) == 0u);
    assert(va2 != 0 && (va2 & 0xFFFFu) == 0u);
    assert(skyrecom_virtual_free(va1, 0, MEM_RELEASE));
    assert(skyrecom_virtual_free(va2, 0, MEM_RELEASE));
    printf("1. [PASS] VirtualAlloc(NULL) enforces Win32 64 KiB granularity (va1=0x%08X, va2=0x%08X).\n", va1, va2);

    /* 2. PE Loader exact section file-offset mapping (.rdata / .data vs TESV.exe bytes) */
    const char* pe_path = "D:\\SKYRECOM LE\\The Elder Scrolls V Skyrim - Legendary Edition\\TESV.exe.unpacked.exe";
    assert(skyrecom_pe_load_image(pe_path) == 0);
    FILE* fpe = fopen(pe_path, "rb");
    assert(fpe != NULL);
    uint8_t file_rdata[64];
    fseek(fpe, 0xC69D00L, SEEK_SET); /* .rdata + 0x500 (immediately after 266 bound IAT slots) */
    assert(fread(file_rdata, 1, sizeof(file_rdata), fpe) == sizeof(file_rdata));
    fclose(fpe);
    const uint8_t* mem_rdata = (const uint8_t*)guest_to_host(0x0106B500u);
    assert(mem_rdata != NULL && memcmp(file_rdata, mem_rdata, sizeof(file_rdata)) == 0);
    printf("2. [PASS] PE Loader .rdata (0x0106B500) matches TESV.exe raw offset 0xC69D00 byte-for-byte.\n");

    /* 3. Sync ExitThread & priority/affinity hints */
    assert(skyrecom_dispatcher_register_function(0x00A10001u, mock_guest_exit_thread_worker) == 0);
    uint32_t tid = 0;
    skyrecom_ghandle_t hThr = skyrecom_create_thread(0, 0x00A10001u, 0x1234u, 0, &tid);
    assert(hThr != 0);
    assert(skyrecom_set_thread_priority(hThr, 1) == TRUE);
    assert(skyrecom_set_thread_affinity_mask(hThr, 0x0Fu) != 0u);
    assert(skyrecom_set_thread_ideal_processor(hThr, 2u) == 0u);
    assert(skyrecom_wait_for_single_object((HANDLE)(uintptr_t)hThr, 5000u) == WAIT_OBJECT_0);
    DWORD exit_code = 0;
    assert(skyrecom_get_exit_code_thread(hThr, &exit_code) == TRUE && exit_code == 777u);
    assert(s_thread_exit_seen == 0u);
    assert(skyrecom_sync_close_handle((HANDLE)(uintptr_t)hThr) == TRUE);
    printf("3. [PASS] Sync ExitThread unwinding (exit_code=%u) and scheduling hint contracts verified.\n", (unsigned)exit_code);

    /* 4. VFS FindFirstFileA / GetFileSizeEx / INI Read/Write / user_root */
    SKYRECOM_WIN32_FIND_DATAA fd;
    HANDLE hFind = skyrecom_find_first_file_a("Data\\*.bsa", &fd);
    assert(hFind != INVALID_HANDLE_VALUE);
    int bsa_count = 1;
    while (skyrecom_find_next_file_a(hFind, &fd)) bsa_count++;
    assert(skyrecom_find_close(hFind) == TRUE);
    assert(bsa_count >= 9);

    HANDLE hBsa = skyrecom_create_file_a("Data\\Skyrim - Textures.bsa", GENERIC_READ, 1u, NULL, 3u, 0x80u, NULL);
    assert(hBsa != INVALID_HANDLE_VALUE);
    int64_t bsa_sz = 0;
    assert(skyrecom_get_file_size_ex(hBsa, &bsa_sz) == TRUE && bsa_sz > 1000000000LL);
    assert(skyrecom_close_handle(hBsa) == TRUE);

    char ini_val[128] = {0};
    assert(skyrecom_write_private_profile_string_a("General", "sIntroSequence", "BGS_Logo.bik", "C:\\SkyrimUserData\\m06_test.ini") == TRUE);
    skyrecom_get_private_profile_string_a("General", "sIntroSequence", "", ini_val, sizeof(ini_val), "C:\\SkyrimUserData\\m06_test.ini");
    assert(strcmp(ini_val, "BGS_Logo.bik") == 0);
    printf("4. [PASS] VFS enumerated %d BSAs, queried 64-bit size (%lld B), and read/wrote managed user INI.\n",
           bsa_count, (long long)bsa_sz);

    /* 5. Bink optional AOT & automatic skip manager (all 3 cases) */
    skyrecom_bink_reset();
    assert(skyrecom_bink_check_availability("Data\\Video\\BGS_Logo.bik") == SKYRECOM_BINK_SKIPPED_NO_DLL);
    char prev_seq[128] = {0};
    assert(skyrecom_bink_sync_intro_ini("C:\\SkyrimUserData\\m06_test.ini", prev_seq, sizeof(prev_seq)) == 1);
    assert(strcmp(prev_seq, "BGS_Logo.bik") == 0);
    skyrecom_get_private_profile_string_a("General", "sIntroSequence", "ERR", ini_val, sizeof(ini_val), "C:\\SkyrimUserData\\m06_test.ini");
    assert(strcmp(ini_val, "") == 0);

    skyrecom_bink_aot_provider_t prov = {0};
    prov.open_fn = mock_bink_open_fn;
    prov.do_frame_fn = mock_bink_do_frame;
    prov.close_fn = mock_bink_close;
    skyrecom_bink_set_dll_available(1);
    skyrecom_bink_register_aot_provider(&prov);
    assert(skyrecom_bink_check_availability("Data\\Video\\MISSING_VIDEO_999.bik") == SKYRECOM_BINK_SKIPPED_MISSING_FILE);
    assert(skyrecom_bink_check_availability("Data\\Video\\BGS_Logo.bik") == SKYRECOM_BINK_AOT_READY);
    uint32_t str_va = skyrecom_virtual_alloc(0, 0x1000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    strcpy((char*)guest_to_host(str_va), "Data\\Video\\BGS_Logo.bik");
    uint32_t hbink = skyrecom_bink_open(str_va, 0u);
    assert(hbink == 0xB1000001u && s_mock_bink_open_calls == 1u);
    skyrecom_bink_close(hbink);
    /* BINK-AOT conditional modes: user-skip toggle, absent DLL, and present runtime PE+IAT+waveOut */
    skyrecom_bink_set_user_skip(1);
    assert(skyrecom_bink_check_availability("Data\\Video\\BGS_Logo.bik") == SKYRECOM_BINK_SKIPPED_USER_TOGGLE);
    assert(skyrecom_bink_load_runtime_dll("NONEXISTENT_ROOT_999", 0) == 0);
    assert(skyrecom_bink_check_availability("Data\\Video\\BGS_Logo.bik") == SKYRECOM_BINK_SKIPPED_NO_DLL);
    assert(skyrecom_bink_load_runtime_dll("The Elder Scrolls V Skyrim - Legendary Edition", 0) == 1);
    assert(*(const uint16_t*)guest_to_host(SKYRECOM_BINK_IMAGE_BASE) == 0x5A4Du); /* 'MZ' mapped */
    /* Verify waveOut FAudio bridge lifecycle (open -> prepare -> write -> unprepare -> reset -> close) */
    uint32_t wo_va = skyrecom_virtual_alloc(0, 0x1000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    uint16_t* wfx = (uint16_t*)guest_to_host(wo_va + 0x10u);
    wfx[0] = 1u; wfx[1] = 2u; *(uint32_t*)(wfx + 2) = 44100u; *(uint32_t*)(wfx + 4) = 176400u; wfx[6] = 4u; wfx[7] = 16u;
    assert(skyrecom_waveout_open(wo_va, 0xFFFFFFFFu, wo_va + 0x10u, 0u, 0u, 0u) == 0u);
    uint32_t hwo = *(uint32_t*)guest_to_host(wo_va);
    assert(hwo != 0u);
    uint32_t* wh = (uint32_t*)guest_to_host(wo_va + 0x40u);
    wh[0] = wo_va + 0x100u; wh[1] = 64u; wh[4] = 0u;
    assert(skyrecom_waveout_prepare_header(hwo, wo_va + 0x40u, 32u) == 0u);
    assert(skyrecom_waveout_write(hwo, wo_va + 0x40u, 32u) == 0u);
    assert((wh[4] & 1u) != 0u); /* WHDR_DONE */
    assert(skyrecom_waveout_unprepare_header(hwo, wo_va + 0x40u, 32u) == 0u);
    assert(skyrecom_waveout_reset(hwo) == 0u);
    assert(skyrecom_waveout_close(hwo) == 0u);
    skyrecom_bink_unload_runtime_dll();
    skyrecom_bink_reset();
    printf("5. [PASS] Bink auto-manager verified (missing DLL skip + INI sync, user toggle, runtime binkw32 PE+IAT load & waveOut bridge).\n");

    /* 6. Windowing (headless mode in unit test + guest WndProc trampoline) */
    skyrecom_window_set_real_host_mode(0);
    assert(skyrecom_dispatcher_register_function(0x00A10002u, mock_guest_wndproc) == 0);
    uint32_t wc_va = str_va + 256u;
    uint32_t cls_name_va = str_va + 384u;
    uint32_t ttl_va = str_va + 448u;
    strcpy((char*)guest_to_host(cls_name_va), "SkyrimTestClass");
    strcpy((char*)guest_to_host(ttl_va), "Skyrim Test");
    uint32_t* wc = (uint32_t*)guest_to_host(wc_va);
    memset(wc, 0, 40);
    wc[1] = 0x00A10002u; /* lpfnWndProc */
    wc[9] = cls_name_va; /* lpszClassName */
    assert(skyrecom_win_register_class_a(wc_va) != 0u);
    uint32_t hwnd = skyrecom_win_create_window_ex_a(0u, "SkyrimTestClass", "Skyrim Test", 0x10000000u /* WS_VISIBLE */, 0, 0, 800, 600, 0u, 0u, 0u, 0u);
    assert(hwnd != 0u);
    assert(skyrecom_win_get_active_window() == hwnd);
    assert(skyrecom_win_get_foreground_window() == hwnd);
    /* Regression: Skyrim's WS_CHILD|WS_VISIBLE viewport (0x00C6DCF1) MUST NOT steal active/foreground HWND */
    uint32_t hwnd_child = skyrecom_win_create_window_ex_a(0u, "SkyrimTestClass", NULL, 0x50000000u /* WS_CHILD|WS_VISIBLE */, 0, 0, 1280, 720, hwnd, 0u, 0u, 0u);
    assert(hwnd_child != 0u && hwnd_child != hwnd);
    assert(skyrecom_win_get_active_window() == hwnd);
    assert(skyrecom_win_get_foreground_window() == hwnd);
    /* Hidden or WS_EX_NOACTIVATE top-level windows must also not steal active HWND */
    uint32_t hwnd_hidden = skyrecom_win_create_window_ex_a(0u, "SkyrimTestClass", "Hidden", 0u, 0, 0, 64, 64, 0u, 0u, 0u, 0u);
    assert(hwnd_hidden != 0u && skyrecom_win_get_active_window() == hwnd);
    /* SetForegroundWindow on child resolves to top-level owner */
    assert(skyrecom_win_set_foreground_window(hwnd_child) == TRUE);
    assert(skyrecom_win_get_active_window() == hwnd);
    uint32_t msg_va = str_va + 512u;
    uint32_t* msg = (uint32_t*)guest_to_host(msg_va);
    msg[0] = hwnd; msg[1] = 0x0010u /* WM_CLOSE */; msg[2] = 0u; msg[3] = 0u;
    uint32_t wres = skyrecom_win_dispatch_message_a(msg_va);
    assert(wres == 0x12345678u && s_wndproc_called == 4 && s_last_wnd_msg == 0x0010u);
    skyrecom_window_cleanup();
    printf("6. [PASS] Windowing RegisterClassA/CreateWindowExA (WS_CHILD active-HWND contract)/DispatchMessageA verified.\n");

    /* 7. Win32 M06 IAT contracts: SetThreadName RaiseException(0x406D1388), D3D9 NULL, Steam, DInput8 */
    uint32_t tinfo_va = str_va + 640u;
    uint32_t tname_va = str_va + 704u;
    strcpy((char*)guest_to_host(tname_va), "TestWorker");
    uint32_t* tinfo = (uint32_t*)guest_to_host(tinfo_va);
    tinfo[0] = 0x1000u; tinfo[1] = tname_va; tinfo[2] = 1u; tinfo[3] = 0u;
    uint32_t re_args[4] = { 0x406D1388u, 0u, 4u, tinfo_va };
    call_stdcall_va(0x0106B21Cu /* RaiseException */, re_args, 4);

    uint32_t empty_args[1] = {0};
    call_cdecl_va(0x0106B44Cu /* SteamAPI_Init */, empty_args, 0);
    assert(g_eax == 0u);

    uint32_t out_va = str_va + 768u;
    *(uint32_t*)guest_to_host(out_va) = 0u;
    uint32_t di_args[5] = { 0x00400000u, 0x800u, 0x0119CEB4u, out_va, 0u };
    call_stdcall_va(0x0106B01Cu /* DirectInput8Create */, di_args, 5);
    uint32_t g_di8 = *(uint32_t*)guest_to_host(out_va);
    assert(g_eax == 0u && g_di8 != 0u);
    /* Release IDirectInput8A via guest COM vtable slot 2 */
    uint32_t di8_vtbl = *(uint32_t*)guest_to_host(g_di8);
    uint32_t di8_rel  = *(uint32_t*)guest_to_host(di8_vtbl + 8u);
    uint32_t rel_args[1] = { g_di8 };
    call_stdcall_va(di8_rel, rel_args, 1);
    assert(g_eax == 0u);

    strcpy((char*)guest_to_host(str_va), "D3D9.DLL");
    uint32_t ll_args[1] = { str_va };
    call_stdcall_va(0x0106B0B4u /* LoadLibraryA */, ll_args, 1);
    assert(g_eax == 0u);
    printf("7. [PASS] RaiseException(0x406D1388), SteamAPI_Init, DirectInput8Create, LoadLibraryA('D3D9.DLL') contracts verified.\n");

    skyrecom_delete_file_a("C:\\SkyrimUserData\\m06_test.ini");
    skyrecom_virtual_free(str_va, 0, MEM_RELEASE);
    skyrecom_virtual_free(stack_va, 0, MEM_RELEASE);
    skyrecom_vfs_cleanup();
    skyrecom_sync_cleanup();
    skyrecom_dispatcher_cleanup();
    skyrecom_tls_system_cleanup();
    skyrecom_memory_cleanup();
    printf("=== M06 ENGINE SUBSYSTEMS TEST PASSED! ===\n");
    return 0;
}
