#define CINTERFACE
#define COBJMACROS
#define NOMINMAX

#include "skyrecom/types.h"
#include <d3d9.h>
#include "skyrecom/memory.h"
#include "skyrecom/dispatcher.h"
#include "skyrecom/cpu_context.h"
#include "skyrecom/tls.h"
#include "skyrecom/win32_imports.h"
#include "skyrecom/window.h"
#include "skyrecom/graphics_interface.h"
#include "skyrecom/d3d9_guest_abi.h"
#include "skyrecom/d3dx9_math.h"
#include "skyrecom/launcher_config.h"
#include "skyrecom/skse_bridge.h"
#include "skyrecom/vfs.h"
#include "skyrecom/bink.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
#include <direct.h>
#endif

/* ============================================================================
 * Mock 64-bit LP64 / Win64 COM D3D9 Provider (verifying exact MALVYR 9 struct ABI)
 * ============================================================================ */

static void*    g_mock_registered_win = NULL;
static void*    g_mock_set_win_at_create = NULL;
static uint32_t g_mock_perf_opts = 0u;
static uint32_t g_mock_vb_data[64];
static uint32_t g_mock_tex_pixels[64 * 64];

typedef struct { IDirect3D9Vtbl* lpVtbl; volatile LONG ref; } MockD3D9;
typedef struct { IDirect3DDevice9Vtbl* lpVtbl; volatile LONG ref; MockD3D9* d3d; HWND dev_win; uint32_t w, h; } MockDev;
typedef struct { IDirect3DTexture9Vtbl* lpVtbl; volatile LONG ref; MockDev* dev; uint32_t w, h; D3DFORMAT fmt; } MockTex;
typedef struct { IDirect3DSurface9Vtbl* lpVtbl; volatile LONG ref; MockDev* dev; uint32_t w, h; D3DFORMAT fmt; } MockSurf;
typedef struct { IDirect3DVertexBuffer9Vtbl* lpVtbl; volatile LONG ref; MockDev* dev; uint32_t size; } MockVB;

static MockD3D9 g_mock_d3d9;
static MockDev  g_mock_dev;
static MockTex  g_mock_tex;
static MockSurf g_mock_backbuf;
static MockVB   g_mock_vb;

static int g_mock_clear_ok = 0;
static int g_mock_draw_ok  = 0;
static int g_mock_present_ok = 0;

/* Forward decls */
static IDirect3D9Vtbl g_mock_d3d9_vtbl;
static IDirect3DDevice9Vtbl g_mock_dev_vtbl;
static IDirect3DTexture9Vtbl g_mock_tex_vtbl;
static IDirect3DSurface9Vtbl g_mock_surf_vtbl;
static IDirect3DVertexBuffer9Vtbl g_mock_vb_vtbl;

static HRESULT STDMETHODCALLTYPE m_qi(void* T, REFIID iid, void** pp) { (void)iid; *pp = T; return S_OK; }
static ULONG STDMETHODCALLTYPE m_addref_d3d(IDirect3D9* T) { return (ULONG)++((MockD3D9*)T)->ref; }
static ULONG STDMETHODCALLTYPE m_rel_d3d(IDirect3D9* T) { return (ULONG)--((MockD3D9*)T)->ref; }
static ULONG STDMETHODCALLTYPE m_addref_dev(IDirect3DDevice9* T) { return (ULONG)++((MockDev*)T)->ref; }
static ULONG STDMETHODCALLTYPE m_rel_dev(IDirect3DDevice9* T) { return (ULONG)--((MockDev*)T)->ref; }
static ULONG STDMETHODCALLTYPE m_addref_tex(IDirect3DTexture9* T) { return (ULONG)++((MockTex*)T)->ref; }
static ULONG STDMETHODCALLTYPE m_rel_tex(IDirect3DTexture9* T) { return (ULONG)--((MockTex*)T)->ref; }
static ULONG STDMETHODCALLTYPE m_addref_surf(IDirect3DSurface9* T) { return (ULONG)++((MockSurf*)T)->ref; }
static ULONG STDMETHODCALLTYPE m_rel_surf(IDirect3DSurface9* T) { return (ULONG)--((MockSurf*)T)->ref; }
static ULONG STDMETHODCALLTYPE m_addref_vb(IDirect3DVertexBuffer9* T) { return (ULONG)++((MockVB*)T)->ref; }
static ULONG STDMETHODCALLTYPE m_rel_vb(IDirect3DVertexBuffer9* T) { return (ULONG)--((MockVB*)T)->ref; }

static UINT STDMETHODCALLTYPE m_d3d_GetAdapterCount(IDirect3D9* T) { (void)T; return 1u; }
static HRESULT STDMETHODCALLTYPE m_d3d_GetAdapterIdentifier(IDirect3D9* T, UINT ad, DWORD fl, D3DADAPTER_IDENTIFIER9* pid) {
    (void)T; (void)ad; (void)fl;
    memset(pid, 0, sizeof(*pid));
    strcpy(pid->Driver, "libmalvyr9_d3d9.so");
    strcpy(pid->Description, "Mali-G615 MC6 (MALVYR 9 Native)");
    strcpy(pid->DeviceName, "\\\\.\\DISPLAY1");
    pid->DriverVersion.LowPart  = 0x00010002u;
    pid->DriverVersion.HighPart = 0x00030004;
    pid->VendorId = 0x13B5u;
    pid->DeviceId = 0xB8000001u;
    pid->WHQLLevel = 0x12345678u;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE m_d3d_GetDeviceCaps(IDirect3D9* T, UINT ad, D3DDEVTYPE dt, D3DCAPS9* c) {
    (void)T; (void)ad; (void)dt;
    memset(c, 0, sizeof(*c));
    c->DeviceType = D3DDEVTYPE_HAL;
    c->MaxTextureWidth = 8192u;
    c->MaxTextureHeight = 8192u;
    c->VertexShaderVersion = 0xFFFE0300u;
    c->PixelShaderVersion  = 0xFFFF0300u;
    return S_OK;
}
static HMONITOR STDMETHODCALLTYPE m_d3d_GetAdapterMonitor(IDirect3D9* T, UINT ad) {
    (void)T; (void)ad;
    return (HMONITOR)(uintptr_t)0xCAFE0001u;
}
static HRESULT STDMETHODCALLTYPE m_d3d_CreateDevice(IDirect3D9* T, UINT ad, D3DDEVTYPE dt, HWND hFocus, DWORD flags, D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** out) {
    (void)ad; (void)dt; (void)flags;
    g_mock_set_win_at_create = g_mock_registered_win;
    assert(pp != NULL);
    assert(pp->hDeviceWindow != NULL);
    assert((void*)pp->hDeviceWindow == g_mock_registered_win);
    assert((void*)hFocus == g_mock_registered_win);
    assert(pp->BackBufferWidth == 1280u && pp->BackBufferHeight == 720u);
    assert(pp->PresentationInterval == 1u);
    g_mock_dev.lpVtbl = &g_mock_dev_vtbl;
    g_mock_dev.ref    = 1;
    g_mock_dev.d3d    = (MockD3D9*)T;
    g_mock_dev.dev_win = pp->hDeviceWindow;
    g_mock_dev.w      = pp->BackBufferWidth;
    g_mock_dev.h      = pp->BackBufferHeight;
    g_mock_backbuf.lpVtbl = &g_mock_surf_vtbl;
    g_mock_backbuf.ref = 1;
    g_mock_backbuf.dev = &g_mock_dev;
    g_mock_backbuf.w = pp->BackBufferWidth;
    g_mock_backbuf.h = pp->BackBufferHeight;
    g_mock_backbuf.fmt = D3DFMT_A8R8G8B8;
    *out = (IDirect3DDevice9*)&g_mock_dev;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE m_dev_GetBackBuffer(IDirect3DDevice9* T, UINT sc, UINT idx, D3DBACKBUFFER_TYPE bt, IDirect3DSurface9** out) {
    (void)T; (void)sc; (void)idx; (void)bt;
    g_mock_backbuf.ref++;
    *out = (IDirect3DSurface9*)&g_mock_backbuf;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE m_dev_CreateTexture(IDirect3DDevice9* T, UINT w, UINT h, UINT lvl, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, IDirect3DTexture9** out, HANDLE* sh) {
    (void)lvl; (void)usage; (void)pool; (void)sh;
    g_mock_tex.lpVtbl = &g_mock_tex_vtbl;
    g_mock_tex.ref = 1;
    g_mock_tex.dev = (MockDev*)T;
    g_mock_tex.w   = w;
    g_mock_tex.h   = h;
    g_mock_tex.fmt = fmt;
    *out = (IDirect3DTexture9*)&g_mock_tex;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE m_dev_CreateVertexBuffer(IDirect3DDevice9* T, UINT len, DWORD usage, DWORD fvf, D3DPOOL pool, IDirect3DVertexBuffer9** out, HANDLE* sh) {
    (void)usage; (void)fvf; (void)pool; (void)sh;
    g_mock_vb.lpVtbl = &g_mock_vb_vtbl;
    g_mock_vb.ref = 1;
    g_mock_vb.dev = (MockDev*)T;
    g_mock_vb.size = len;
    *out = (IDirect3DVertexBuffer9*)&g_mock_vb;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE m_dev_BeginScene(IDirect3DDevice9* T) { (void)T; return S_OK; }
static HRESULT STDMETHODCALLTYPE m_dev_EndScene(IDirect3DDevice9* T) { (void)T; return S_OK; }
static HRESULT STDMETHODCALLTYPE m_dev_Clear(IDirect3DDevice9* T, DWORD cnt, const D3DRECT* r, DWORD fl, D3DCOLOR col, float z, DWORD st) {
    (void)T; (void)cnt; (void)r; (void)fl; (void)col; (void)st;
    if (fabsf(z - 1.0f) < 1e-5f) g_mock_clear_ok++;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE m_dev_SetTexture(IDirect3DDevice9* T, DWORD st, IDirect3DBaseTexture9* tex) {
    (void)T; (void)st;
    assert(tex == NULL || tex == (IDirect3DBaseTexture9*)&g_mock_tex);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE m_dev_DrawPrimitiveUP(IDirect3DDevice9* T, D3DPRIMITIVETYPE pt, UINT pc, const void* data, UINT stride) {
    (void)T; (void)pt;
    assert(pc == 1u && data != NULL && stride == 16u);
    g_mock_draw_ok++;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE m_dev_Present(IDirect3DDevice9* T, const RECT* s, const RECT* d, HWND ovr, const RGNDATA* rgn) {
    (void)T; (void)s; (void)d; (void)ovr; (void)rgn;
    g_mock_present_ok++;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE m_tex_GetLevelDesc(IDirect3DTexture9* T, UINT lvl, D3DSURFACE_DESC* d) {
    (void)lvl;
    MockTex* mt = (MockTex*)T;
    memset(d, 0, sizeof(*d));
    d->Format = mt->fmt;
    d->Width  = mt->w;
    d->Height = mt->h;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE m_tex_LockRect(IDirect3DTexture9* T, UINT lvl, D3DLOCKED_RECT* lr, const RECT* rect, DWORD fl) {
    (void)T; (void)lvl; (void)rect; (void)fl;
    lr->Pitch = 256;
    lr->pBits = g_mock_tex_pixels;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE m_tex_UnlockRect(IDirect3DTexture9* T, UINT lvl) {
    (void)T; (void)lvl; return S_OK;
}

static HRESULT STDMETHODCALLTYPE m_vb_GetDesc(IDirect3DVertexBuffer9* T, D3DVERTEXBUFFER_DESC* d) {
    MockVB* mv = (MockVB*)T;
    memset(d, 0, sizeof(*d));
    d->Size = mv->size;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE m_vb_Lock(IDirect3DVertexBuffer9* T, UINT off, UINT sz, void** ppb, DWORD fl) {
    (void)T; (void)sz; (void)fl;
    *ppb = (uint8_t*)g_mock_vb_data + off;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE m_vb_Unlock(IDirect3DVertexBuffer9* T) { (void)T; return S_OK; }

static int32_t mock_SetNativeWindow(void* win) { g_mock_registered_win = win; return 0; }
static void mock_D3DPERF_SetOptions(uint32_t opts) { g_mock_perf_opts = opts; }
static void* mock_Direct3DCreate9(uint32_t ver) {
    assert(ver == 32u);
    g_mock_d3d9.lpVtbl = &g_mock_d3d9_vtbl;
    g_mock_d3d9.ref = 1;
    return &g_mock_d3d9;
}

static void init_mock_vtbls(void) {
    memset(&g_mock_d3d9_vtbl, 0, sizeof(g_mock_d3d9_vtbl));
    g_mock_d3d9_vtbl.QueryInterface       = (void*)m_qi;
    g_mock_d3d9_vtbl.AddRef               = m_addref_d3d;
    g_mock_d3d9_vtbl.Release              = m_rel_d3d;
    g_mock_d3d9_vtbl.GetAdapterCount      = m_d3d_GetAdapterCount;
    g_mock_d3d9_vtbl.GetAdapterIdentifier = m_d3d_GetAdapterIdentifier;
    g_mock_d3d9_vtbl.GetDeviceCaps        = m_d3d_GetDeviceCaps;
    g_mock_d3d9_vtbl.GetAdapterMonitor    = m_d3d_GetAdapterMonitor;
    g_mock_d3d9_vtbl.CreateDevice         = m_d3d_CreateDevice;

    memset(&g_mock_dev_vtbl, 0, sizeof(g_mock_dev_vtbl));
    g_mock_dev_vtbl.QueryInterface     = (void*)m_qi;
    g_mock_dev_vtbl.AddRef             = m_addref_dev;
    g_mock_dev_vtbl.Release            = m_rel_dev;
    g_mock_dev_vtbl.Present            = m_dev_Present;
    g_mock_dev_vtbl.GetBackBuffer      = m_dev_GetBackBuffer;
    g_mock_dev_vtbl.CreateTexture      = m_dev_CreateTexture;
    g_mock_dev_vtbl.CreateVertexBuffer = m_dev_CreateVertexBuffer;
    g_mock_dev_vtbl.BeginScene         = m_dev_BeginScene;
    g_mock_dev_vtbl.EndScene           = m_dev_EndScene;
    g_mock_dev_vtbl.Clear              = m_dev_Clear;
    g_mock_dev_vtbl.SetTexture         = m_dev_SetTexture;
    g_mock_dev_vtbl.DrawPrimitiveUP    = m_dev_DrawPrimitiveUP;

    memset(&g_mock_tex_vtbl, 0, sizeof(g_mock_tex_vtbl));
    g_mock_tex_vtbl.QueryInterface = (void*)m_qi;
    g_mock_tex_vtbl.AddRef         = m_addref_tex;
    g_mock_tex_vtbl.Release        = m_rel_tex;
    g_mock_tex_vtbl.GetLevelDesc   = m_tex_GetLevelDesc;
    g_mock_tex_vtbl.LockRect       = m_tex_LockRect;
    g_mock_tex_vtbl.UnlockRect     = m_tex_UnlockRect;

    memset(&g_mock_surf_vtbl, 0, sizeof(g_mock_surf_vtbl));
    g_mock_surf_vtbl.QueryInterface = (void*)m_qi;
    g_mock_surf_vtbl.AddRef         = m_addref_surf;
    g_mock_surf_vtbl.Release        = m_rel_surf;

    memset(&g_mock_vb_vtbl, 0, sizeof(g_mock_vb_vtbl));
    g_mock_vb_vtbl.QueryInterface = (void*)m_qi;
    g_mock_vb_vtbl.AddRef         = m_addref_vb;
    g_mock_vb_vtbl.Release        = m_rel_vb;
    g_mock_vb_vtbl.Lock           = m_vb_Lock;
    g_mock_vb_vtbl.Unlock         = m_vb_Unlock;
    g_mock_vb_vtbl.GetDesc        = m_vb_GetDesc;
}

/* ============================================================================
 * Guest x86 __stdcall Invocation Helper
 * ============================================================================ */

static uint32_t call_guest_va(uint32_t target_va, const uint32_t* args, int nargs) {
    recomp_func_t fn = skyrecom_is_import_va(target_va)
        ? recomp_lookup_import(target_va)
        : recomp_lookup(target_va);
    assert(fn != NULL);
    uint32_t frame = g_esp - (uint32_t)((nargs + 1) * 4);
    uint32_t* sp = (uint32_t*)guest_to_host(frame);
    assert(sp != NULL);
    sp[0] = 0xDEAD0000u;
    for (int i = 0; i < nargs; ++i) sp[i + 1] = args[i];
    uint32_t old_esp = g_esp;
    g_esp = frame;
    fn();
    assert(g_esp == old_esp); /* Strict __stdcall stack cleanup check */
    return g_eax;
}

static uint32_t call_com_method(uint32_t guest_obj_va, uint32_t vtbl_idx, const uint32_t* extra_args, int n_extra) {
    const SKYRECOM_D3D9_GUEST_OBJ32* go = (const SKYRECOM_D3D9_GUEST_OBJ32*)guest_to_host(guest_obj_va);
    assert(go != NULL && go->magic == SKYRECOM_D3D9_GUEST_MAGIC);
    const uint32_t* vtbl = (const uint32_t*)guest_to_host(go->vtbl_va);
    assert(vtbl != NULL);
    uint32_t args[16];
    assert(n_extra < 15);
    args[0] = guest_obj_va;
    for (int i = 0; i < n_extra; ++i) args[i + 1] = extra_args[i];
    return call_guest_va(vtbl[vtbl_idx], args, n_extra + 1);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    printf("=== M08 D3D9 COM ABI Bridge & D3DX9 Math Test ===\n");
    init_mock_vtbls();

    assert(skyrecom_memory_init() == 0);
    assert(skyrecom_tls_system_init() == 0);
    skyrecom_tls_configure_pe_template(0u, 0u, 0u, 0u);
    assert(skyrecom_dispatcher_init() == 0);
    assert(skyrecom_win32_imports_init() == 0);
    assert(skyrecom_virtual_alloc(0x01060000u, 0x10000u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE) != 0u);
    skyrecom_bind_iat();

    uint32_t stack_va = skyrecom_virtual_alloc(0u, 128u * 1024u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    assert(stack_va != 0u);
    uint32_t stack_top = stack_va + 128u * 1024u;
    WIN32_TEB32* teb_ptr = skyrecom_create_thread_teb(1001u, stack_top, stack_va);
    assert(teb_ptr != NULL);
    skyrecom_set_current_teb(teb_ptr);
    uint32_t teb = skyrecom_get_current_teb_guest_va();
    skyrecom_cpu_ctx_init(skyrecom_cpu_ctx(), 1001u, teb, stack_top - 0x1000u);
    skyrecom_window_set_real_host_mode(0);

    uint32_t scratch_va = skyrecom_virtual_alloc(0u, 64u * 1024u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    assert(scratch_va != 0u);

    /* 1. Uninitialized graphics MUST fail LoadLibraryA("D3D9.DLL") honestly */
    assert(skyrecom_graphics_is_ready() == 0);
    char* sbuf = (char*)guest_to_host(scratch_va);
    strcpy(sbuf, "D3D9.DLL");
    uint32_t ll_args[1] = { scratch_va };
    assert(call_guest_va(0x0106B0B4u, ll_args, 1) == 0u);
    printf("  [PASS] Honest LoadLibraryA(\"D3D9.DLL\") == NULL when uninitialized\n");

    /* 2. Bind mock native LP64/Win64 provider and initialize MALVYR 9 bridge */
    void* fake_native_window = (void*)(uintptr_t)0xFEEDFACE12345678ULL;
    assert(skyrecom_graphics_bind_provider(mock_Direct3DCreate9, mock_SetNativeWindow, mock_D3DPERF_SetOptions) == 0);
    assert(skyrecom_graphics_init(GRAPHICS_BACKEND_DEFAULT) == 0);
    assert(skyrecom_graphics_is_ready() == 1);
    assert(skyrecom_graphics_set_native_window(fake_native_window) == 0);

    /* LoadLibraryA("D3D9.DLL") + GetProcAddress("Direct3DCreate9") */
    uint32_t h_d3d9 = call_guest_va(0x0106B0B4u, ll_args, 1);
    assert(h_d3d9 == SKYRECOM_HMOD_D3D9);
    strcpy(sbuf + 64, "Direct3DCreate9");
    uint32_t gpa_args[2] = { h_d3d9, scratch_va + 64u };
    uint32_t pfn_create9 = call_guest_va(0x0106B0B0u, gpa_args, 2);
    assert(pfn_create9 == SKYRECOM_PROC_DIRECT3DCREATE9);
    assert(skyrecom_is_import_va(SKYRECOM_PROC_DIRECT3DCREATE9) == 1);

    /* D3DPERF_SetOptions IAT bridge */
    uint32_t perf_args[1] = { 1u };
    call_guest_va(0x0106B3DCu, perf_args, 1);
    assert(g_mock_perf_opts == 1u);

    /* Direct3DCreate9(32) */
    uint32_t c9_args[1] = { 32u };
    uint32_t g_d3d9 = call_guest_va(pfn_create9, c9_args, 1);
    assert(g_d3d9 != 0u);

    /* GetAdapterCount + GetAdapterIdentifier (1100B vs 1104B) + GetDeviceCaps */
    assert(call_com_method(g_d3d9, 4u, NULL, 0) == 1u);
    uint32_t id_va = scratch_va + 256u;
    uint32_t gid_args[3] = { 0u, 0u, id_va };
    assert(call_com_method(g_d3d9, 5u, gid_args, 3) == 0u);
    const SKYRECOM_D3D9_ADAPTER_IDENTIFIER9_32* gid = (const SKYRECOM_D3D9_ADAPTER_IDENTIFIER9_32*)guest_to_host(id_va);
    assert(gid->VendorId == 0x13B5u && gid->DeviceId == 0xB8000001u && gid->WHQLLevel == 0x12345678u);
    assert(strcmp(gid->Description, "Mali-G615 MC6 (MALVYR 9 Native)") == 0);

    uint32_t caps_va = scratch_va + 2048u;
    uint32_t caps_args[3] = { 0u, D3DDEVTYPE_HAL, caps_va };
    assert(call_com_method(g_d3d9, 14u, caps_args, 3) == 0u);
    const D3DCAPS9* caps = (const D3DCAPS9*)guest_to_host(caps_va);
    assert(caps->MaxTextureWidth == 8192u && caps->PixelShaderVersion == 0xFFFF0300u);

    /* RegisterClassA + CreateWindowExA + auto HWND->native mapping + CreateDevice */
    uint32_t wc_va = scratch_va + 4096u;
    strcpy(sbuf + 128, "Skyrim");
    uint32_t* wc = (uint32_t*)guest_to_host(wc_va);
    memset(wc, 0, 40);
    wc[9] = scratch_va + 128u;
    assert(skyrecom_win_register_class_a(wc_va) != 0u);
    uint32_t guest_hwnd = skyrecom_win_create_window_ex_a(0u, "Skyrim", "Skyrim", 0x10CF0000u, 0, 0, 1280, 720, 0u, 0u, 0u, 0u);
    assert(guest_hwnd != 0u);

    uint32_t pp_va = scratch_va + 4608u;
    SKYRECOM_D3D9_PRESENT_PARAMETERS32* gpp = (SKYRECOM_D3D9_PRESENT_PARAMETERS32*)guest_to_host(pp_va);
    memset(gpp, 0, sizeof(*gpp));
    gpp->BackBufferWidth = 1280u;
    gpp->BackBufferHeight = 720u;
    gpp->BackBufferFormat = D3DFMT_A8R8G8B8;
    gpp->BackBufferCount = 1u;
    gpp->SwapEffect = D3DSWAPEFFECT_DISCARD;
    gpp->hDeviceWindow = guest_hwnd;
    gpp->Windowed = 1;
    gpp->PresentationInterval = 1u;

    uint32_t dev_out_va = scratch_va + 4800u;
    uint32_t cd_args[6] = { 0u, D3DDEVTYPE_HAL, guest_hwnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, pp_va, dev_out_va };
    assert(call_com_method(g_d3d9, 16u, cd_args, 6) == 0u);
    uint32_t g_dev = *(uint32_t*)guest_to_host(dev_out_va);
    assert(g_dev != 0u);
    assert(g_mock_set_win_at_create == fake_native_window);
    assert(gpp->hDeviceWindow == guest_hwnd); /* 32-bit guest HWND preserved, no 64-bit leak */

    /* CreateTexture + LockRect + shadow buffer write -> native sync -> UnlockRect */
    uint32_t tex_out_va = scratch_va + 4804u;
    uint32_t ct_args[8] = { 64u, 64u, 1u, 0u, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, tex_out_va, 0u };
    assert(call_com_method(g_dev, 23u, ct_args, 8) == 0u);
    uint32_t g_tex = *(uint32_t*)guest_to_host(tex_out_va);
    assert(g_tex != 0u);

    uint32_t lr_va = scratch_va + 4820u;
    uint32_t lr_args[4] = { 0u, lr_va, 0u, 0u };
    assert(call_com_method(g_tex, 19u, lr_args, 4) == 0u);
    SKYRECOM_D3D9_LOCKED_RECT32* glr = (SKYRECOM_D3D9_LOCKED_RECT32*)guest_to_host(lr_va);
    assert(glr->Pitch == 256 && glr->pBits != 0u);
    uint32_t* guest_px = (uint32_t*)guest_to_host(glr->pBits);
    guest_px[0] = 0xA55AA55Au;
    guest_px[127] = 0x1234ABCDu;
    uint32_t ulr_args[1] = { 0u };
    assert(call_com_method(g_tex, 20u, ulr_args, 1) == 0u);
    assert(g_mock_tex_pixels[0] == 0xA55AA55Au && g_mock_tex_pixels[127] == 0x1234ABCDu);

    /* CreateVertexBuffer + Lock + Unlock */
    uint32_t vb_out_va = scratch_va + 4840u;
    uint32_t cvb_args[6] = { 256u, 0u, D3DFVF_XYZ, D3DPOOL_MANAGED, vb_out_va, 0u };
    assert(call_com_method(g_dev, 26u, cvb_args, 6) == 0u);
    uint32_t g_vb = *(uint32_t*)guest_to_host(vb_out_va);
    assert(g_vb != 0u);
    uint32_t ppb_va = scratch_va + 4844u;
    uint32_t vbl_args[4] = { 16u, 64u, ppb_va, 0u };
    assert(call_com_method(g_vb, 11u, vbl_args, 4) == 0u);
    uint32_t vbp_va = *(uint32_t*)guest_to_host(ppb_va);
    assert(vbp_va != 0u);
    *(uint32_t*)guest_to_host(vbp_va) = 0xDEADBEEFu;
    assert(call_com_method(g_vb, 12u, NULL, 0) == 0u);
    assert(g_mock_vb_data[4] == 0xDEADBEEFu);

    /* Clear (with float z=1.0f), BeginScene, SetTexture, DrawPrimitiveUP, EndScene, Present */
    float zf = 1.0f;
    uint32_t zbits = 0u;
    memcpy(&zbits, &zf, 4);
    uint32_t clr_args[6] = { 0u, 0u, D3DCLEAR_TARGET, 0xFF112233u, zbits, 0u };
    assert(call_com_method(g_dev, 43u, clr_args, 6) == 0u);
    assert(call_com_method(g_dev, 41u, NULL, 0) == 0u);
    uint32_t st_args[2] = { 0u, g_tex };
    assert(call_com_method(g_dev, 65u, st_args, 2) == 0u);
    uint32_t dp_args[4] = { D3DPT_TRIANGLELIST, 1u, scratch_va + 6000u, 16u };
    assert(call_com_method(g_dev, 83u, dp_args, 4) == 0u);
    assert(call_com_method(g_dev, 42u, NULL, 0) == 0u);
    uint32_t prs_args[4] = { 0u, 0u, 0u, 0u };
    assert(call_com_method(g_dev, 17u, prs_args, 4) == 0u);
    assert(g_mock_clear_ok == 1 && g_mock_draw_ok == 1 && g_mock_present_ok == 1);

    /* COM pointer identity + refcount cleanup */
    uint32_t s1_va = scratch_va + 4900u, s2_va = scratch_va + 4904u;
    uint32_t bb1[4] = { 0u, 0u, 0u, s1_va }, bb2[4] = { 0u, 0u, 0u, s2_va };
    assert(call_com_method(g_dev, 18u, bb1, 4) == 0u);
    assert(call_com_method(g_dev, 18u, bb2, 4) == 0u);
    uint32_t g_s1 = *(uint32_t*)guest_to_host(s1_va);
    uint32_t g_s2 = *(uint32_t*)guest_to_host(s2_va);
    assert(g_s1 != 0u && g_s1 == g_s2);
    call_com_method(g_s2, 2u, NULL, 0);
    call_com_method(g_s1, 2u, NULL, 0);
    call_com_method(g_vb, 2u, NULL, 0);
    call_com_method(g_tex, 2u, NULL, 0);
    call_com_method(g_dev, 2u, NULL, 0);
    call_com_method(g_d3d9, 2u, NULL, 0);

    skyrecom_graphics_diag_t diag;
    skyrecom_graphics_get_diag(&diag);
    assert(diag.active_wrappers == 0u);
    assert(diag.clear_calls == 1u && diag.draw_calls == 1u && diag.present_calls == 1u);
    printf("  [PASS] D3D9 COM ABI vtable thunks, 32<->64 marshaling, shadow locks & lifecycle (0 leaks)\n");

    /* 3. D3DX9_42 pure-math IAT bridges */
    uint32_t m1_va = scratch_va + 8192u;
    uint32_t m2_va = scratch_va + 8256u;
    uint32_t mo_va = scratch_va + 8320u;
    uint32_t dt_va = scratch_va + 8384u;
    SKYRECOM_D3DXMATRIX* m1 = (SKYRECOM_D3DXMATRIX*)guest_to_host(m1_va);
    SKYRECOM_D3DXMATRIX* m2 = (SKYRECOM_D3DXMATRIX*)guest_to_host(m2_va);
    SKYRECOM_D3DXMATRIX* mo = (SKYRECOM_D3DXMATRIX*)guest_to_host(mo_va);
    memset(m1, 0, sizeof(*m1));
    m1->m[0][0] = 2.0f; m1->m[1][1] = 4.0f; m1->m[2][2] = 0.5f; m1->m[3][3] = 1.0f;
    m1->m[3][0] = 10.0f;
    *m2 = *m1;

    uint32_t inv_args[3] = { mo_va, dt_va, m1_va };
    assert(call_guest_va(0x0106B414u, inv_args, 3) == mo_va);
    assert(fabsf(*(float*)guest_to_host(dt_va) - 4.0f) < 1e-5f);
    uint32_t mul_args[3] = { mo_va, m1_va, mo_va }; /* Aliasing out == m2 */
    assert(call_guest_va(0x0106B424u, mul_args, 3) == mo_va);
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            assert(fabsf(mo->m[r][c] - (r == c ? 1.0f : 0.0f)) < 1e-5f);

    uint32_t v_va = scratch_va + 8400u;
    SKYRECOM_D3DXVECTOR3* v = (SKYRECOM_D3DXVECTOR3*)guest_to_host(v_va);
    v->x = 3.0f; v->y = 4.0f; v->z = 0.0f;
    uint32_t norm_args[2] = { v_va, v_va };
    assert(call_guest_va(0x0106B408u, norm_args, 2) == v_va);
    assert(fabsf(v->x - 0.6f) < 1e-5f && fabsf(v->y - 0.8f) < 1e-5f);

    SKYRECOM_D3DXPLANE* pl = (SKYRECOM_D3DXPLANE*)guest_to_host(dt_va + 64u);
    pl->a = 0.0f; pl->b = 3.0f; pl->c = 4.0f; pl->d = 10.0f;
    uint32_t pn_args[2] = { dt_va + 64u, dt_va + 64u };
    assert(call_guest_va(0x0106B41Cu, pn_args, 2) == dt_va + 64u);
    assert(fabsf(pl->b - 0.6f) < 1e-5f && fabsf(pl->c - 0.8f) < 1e-5f && fabsf(pl->d - 2.0f) < 1e-5f);
    printf("  [PASS] D3DX9_42 math IAT bridges (inverse/multiply/aliasing/normalize/plane)\n");

    /* 4. Canonical SKYRECOM/ Workspace, VFS Redirection, Profiles, FPS/VSync & DLC Load Order */
    const char* sandbox_root = "D:\\SKYRECOM LE\\project\\lab_userdata\\test_launcher_tmp";
    {
        char rm_p[512];
        snprintf(rm_p, sizeof(rm_p), "%s\\SKYRECOM\\Recomp\\Config\\launcher.cfg", sandbox_root);
        remove(rm_p);
        snprintf(rm_p, sizeof(rm_p), "%s\\SKYRECOM\\Documents\\Skyrim\\Skyrim.ini", sandbox_root);
        remove(rm_p);
        snprintf(rm_p, sizeof(rm_p), "%s\\SKYRECOM\\Documents\\Skyrim\\SkyrimPrefs.ini", sandbox_root);
        remove(rm_p);
        snprintf(rm_p, sizeof(rm_p), "%s\\SKYRECOM\\AppData\\Local\\Skyrim\\plugins.txt", sandbox_root);
        remove(rm_p);
        snprintf(rm_p, sizeof(rm_p), "%s\\SKYRECOM\\Documents\\Skyrim\\Saves\\autosave_keep.ess", sandbox_root);
        remove(rm_p);
    }
    const char* req_bsas[] = {
        "Update.bsa",
        "Skyrim - Misc.bsa", "Skyrim - Shaders.bsa", "Skyrim - Textures.bsa",
        "Skyrim - Interface.bsa", "Skyrim - Animations.bsa", "Skyrim - Meshes.bsa",
        "Skyrim - Sounds.bsa", "Skyrim - Voices.bsa", "Skyrim - VoicesExtra.bsa"
    };
    (void)_mkdir("D:\\SKYRECOM LE\\project\\lab_userdata");
    (void)_mkdir(sandbox_root);
    {
        char dp[512];
        snprintf(dp, sizeof(dp), "%s\\Data", sandbox_root);
        (void)_mkdir(dp);
        snprintf(dp, sizeof(dp), "%s\\TESV.exe.unpacked.exe", sandbox_root);
        FILE* f = fopen(dp, "wb"); assert(f != NULL);
        /* Minimal valid PE32 header + .rsrc section containing VS_FIXEDFILEINFO 1.9.32.0 */
        uint8_t fake_pe[512];
        memset(fake_pe, 0, sizeof(fake_pe));
        fake_pe[0] = 'M'; fake_pe[1] = 'Z';
        fake_pe[60] = 0x40; /* e_lfanew = 0x40 */
        memcpy(fake_pe + 0x40, "PE\0\0", 4);
        fake_pe[0x40 + 6] = 1;    /* NumberOfSections = 1 */
        fake_pe[0x40 + 20] = 0x60;/* SizeOfOptionalHeader = 96 */
        /* Section header at 0x40 + 24 + 96 = 0xB8 */
        memcpy(fake_pe + 0xB8, ".rsrc\0\0\0", 8);
        fake_pe[0xB8 + 16] = 64;   /* SizeOfRawData = 64 */
        fake_pe[0xB8 + 20] = 0x00; fake_pe[0xB8 + 21] = 0x01; /* PointerToRawData = 0x100 */
        /* VS_FIXEDFILEINFO at 0x100: sig=0xFEEF04BD, FileVersionMS=0x00010009 (1.9), FileVersionLS=0x00200000 (32.0) */
        uint32_t vs_sig = 0xFEEF04BDu, vs_ms = 0x00010009u, vs_ls = 0x00200000u;
        memcpy(fake_pe + 0x100, &vs_sig, 4);
        memcpy(fake_pe + 0x108, &vs_ms, 4);
        memcpy(fake_pe + 0x10C, &vs_ls, 4);
        fwrite(fake_pe, 1, sizeof(fake_pe), f); fclose(f);
        snprintf(dp, sizeof(dp), "%s/Skyrim_default.ini", sandbox_root);
        f = fopen(dp, "wb"); assert(f);
        fputs("[Archive]\nsResourceArchiveList=Skyrim - Interface.bsa\nsResourceArchiveList2=Skyrim - Voices.bsa\n", f);
        fclose(f);
        snprintf(dp, sizeof(dp), "%s\\Skyrim", sandbox_root);
        (void)_mkdir(dp);
        snprintf(dp, sizeof(dp), "%s\\Skyrim\\SkyrimPrefs.ini", sandbox_root);
        f = fopen(dp, "wb"); assert(f);
        fputs("[Display]\niSize W=1280\niSize H=720\n", f);
        fclose(f);
        const char* esms[] = { "Skyrim.esm", "Update.esm", "Dawnguard.esm", "Dragonborn.esm" };
        for (int i = 0; i < 4; ++i) {
            snprintf(dp, sizeof(dp), "%s\\Data\\%s", sandbox_root, esms[i]);
            f = fopen(dp, "wb"); assert(f != NULL); fwrite("TES4", 1, 4, f); fclose(f);
        }
        /* Minimal valid Skyrim LE BSA v104 header (36 bytes) */
        uint32_t bsa_hdr[9] = { 0x00415342u, 104u, 36u, 0u, 1u, 1u, 0u, 0u, 0u };
        const char* opt_bsas[] = { "Dawnguard.bsa", "Dragonborn.bsa" };
        for (int i = 0; i < 2; ++i) {
            snprintf(dp, sizeof(dp), "%s\\Data\\%s", sandbox_root, opt_bsas[i]);
            f = fopen(dp, "wb"); assert(f != NULL); fwrite(bsa_hdr, 1, sizeof(bsa_hdr), f); fclose(f);
        }
        for (size_t i = 0; i < sizeof(req_bsas) / sizeof(req_bsas[0]); ++i) {
            snprintf(dp, sizeof(dp), "%s\\Data\\%s", sandbox_root, req_bsas[i]);
            f = fopen(dp, "wb"); assert(f != NULL); fwrite(bsa_hdr, 1, sizeof(bsa_hdr), f); fclose(f);
        }
    }

    skyrecom_game_validation_t gval;
    assert(skyrecom_launcher_validate_game_root("D:\\SKYRECOM LE\\nonexistent_skyrim_dir_999", &gval) != 0);
    assert(gval.valid == 0 && gval.error_summary[0] != '\0');
    assert(skyrecom_launcher_validate_game_root(sandbox_root, &gval) == 0);
    assert(gval.valid == 1 && gval.dlc_present[SKYRECOM_ESM_SKYRIM] == 1);
    assert(gval.dlc_present[SKYRECOM_ESM_UPDATE] == 1 && gval.dlc_present[SKYRECOM_ESM_DAWNGUARD] == 1);
    assert(gval.dlc_present[SKYRECOM_ESM_HEARTHFIRES] == 0 && gval.dlc_present[SKYRECOM_ESM_DRAGONBORN] == 1);

    char lerr[256] = {0};
    assert(skyrecom_launcher_ensure_workspace(sandbox_root, lerr, sizeof(lerr)) == 0);

    /* Create mock save file and verify workspace/config saves preserve it untouched */
    {
        char sv[512];
        snprintf(sv, sizeof(sv), "%s\\SKYRECOM\\Documents\\Skyrim\\Saves\\autosave_keep.ess", sandbox_root);
        FILE* fs = fopen(sv, "wb"); assert(fs != NULL); fwrite("SAVEKEEP123", 1, 11, fs); fclose(fs);
    }
    assert(skyrecom_launcher_ensure_workspace(sandbox_root, lerr, sizeof(lerr)) == 0);

    char legacy_ini[640], archive_value[128];
    snprintf(legacy_ini, sizeof(legacy_ini), "%s/SKYRECOM/Documents/Skyrim/Skyrim.ini", sandbox_root);
    FILE* legacy = fopen(legacy_ini, "wb"); assert(legacy);
    fputs("[HAVOK]\nfMaxTimeComplex=0.025\n[Archive]\nsResourceArchiveList2=Custom.bsa\n", legacy);
    fclose(legacy);
    for (int run = 0; run < 2; ++run) {
        assert(skyrecom_launcher_ensure_workspace(sandbox_root, lerr, sizeof(lerr)) == 0);
        skyrecom_profile_read_native("Archive", "sResourceArchiveList", "", archive_value, sizeof(archive_value), legacy_ini);
        assert(strcmp(archive_value, "Skyrim - Interface.bsa") == 0);
        skyrecom_profile_read_native("Archive", "sResourceArchiveList2", "", archive_value, sizeof(archive_value), legacy_ini);
        assert(strcmp(archive_value, "Custom.bsa") == 0);
    }
    skyrecom_launcher_config_t lcfg;
    assert(skyrecom_launcher_load_config(sandbox_root, 2712u, 1220u, &lcfg) == 0);
    assert(lcfg.fps_limit == 60); /* Default 60 FPS */
    skyrecom_launcher_apply_preset_values(&lcfg, SKYRECOM_QUALITY_ULTRA);
    lcfg.aspect_mode  = SKYRECOM_ASPECT_16_9;
    lcfg.res_preset   = SKYRECOM_RES_1920x1080;
    lcfg.fxaa_enabled = 1;
    lcfg.fps_limit    = 30;
    lcfg.vsync        = SKYRECOM_VSYNC_OFF;
    lcfg.aniso_level  = 8;
    lcfg.fade_grass   = 6;
    lcfg.dlc_enabled[SKYRECOM_ESM_DRAGONBORN] = 0; /* Disable Dragonborn only */
    skyrecom_bink_reset(); /* Missing Bink DLL -> sIntroSequence cleared cleanly */
    assert(skyrecom_launcher_save_and_apply(&lcfg, lerr, sizeof(lerr)) == 0);

    HANDLE virtual_exe = skyrecom_create_file_a("C:\\tesv.EXE", GENERIC_READ, FILE_SHARE_READ,
                                                NULL, OPEN_EXISTING, 0, 0);
    assert(virtual_exe != INVALID_HANDLE_VALUE);
    char signature[2]; DWORD nread;
    assert(skyrecom_read_file(virtual_exe, signature, 2, &nread, NULL));
    assert(nread == 2 && memcmp(signature, "MZ", 2) == 0);
    assert(skyrecom_close_handle(virtual_exe));
    SKYRECOM_FILE_ATTR_DATA exe_info;
    assert(skyrecom_get_file_attributes_ex_a("C:\\TESV.exe", &exe_info));
    assert(exe_info.nFileSizeLow == 512);

    /* Verify D3DXCompileShader (Scaleform VS/PS + ID3DXBuffer COM + honest failure), MapVirtualKeyA, GetTimeZoneInformation, X3DAudio */
    {
        const char* sf_ps =
            "float4x4 cxmul : register(c0);\n"
            "float4 cxadd : register(c4);\n"
            "sampler tex0 : register(s0);\n"
            "void main(float2 vtc0 : TEXCOORD0, out float4 ocolor : COLOR) {\n"
            "  float4 c = tex2D(tex0, vtc0);\n"
            "  ocolor = mul(c, cxmul) + cxadd * (c.a + cxadd.a);\n"
            "  ocolor = lerp(1, ocolor, ocolor.a);\n"
            "  ocolor.rgb = ocolor * ocolor.a;\n"
            "}\n";
        const char* sf_vs =
            "float4x4 mvp : register(c0);\n"
            "float4 texgen[2] : register(c4);\n"
            "void main(float4 pos : POSITION, float4 color : COLOR, out float4 opos : POSITION, out float4 ocolor : COLOR, out float2 otc0 : TEXCOORD0) {\n"
            "  opos = mul(pos, mvp);\n"
            "  otc0.x = dot(pos, texgen[0]);\n"
            "  otc0.y = dot(pos, texgen[1]);\n"
            "  ocolor = color.bgra;\n"
            "}\n";
        uint32_t s_va = scratch_va + 10000u;
        uint32_t fn_va = scratch_va + 11000u;
        uint32_t pf_va = scratch_va + 11040u;
        uint32_t psh_va = scratch_va + 11080u;
        uint32_t perr_va = scratch_va + 11084u;
        strcpy((char*)guest_to_host(s_va), sf_ps);
        strcpy((char*)guest_to_host(fn_va), "main");
        strcpy((char*)guest_to_host(pf_va), "ps_2_0");
        uint32_t cargs[10] = { s_va, (uint32_t)strlen(sf_ps), 0u, 0u, fn_va, pf_va, 0u, psh_va, perr_va, 0u };
        assert(call_guest_va(0x0106B3F4u, cargs, 10) == 0u);
        uint32_t buf_obj = *(uint32_t*)guest_to_host(psh_va);
        assert(buf_obj != 0u);
        uint32_t vtbl = *(uint32_t*)guest_to_host(buf_obj);
        uint32_t* vt = (uint32_t*)guest_to_host(vtbl);
        uint32_t bptr = call_guest_va(vt[3], &buf_obj, 1); /* GetBufferPointer */
        uint32_t bsz  = call_guest_va(vt[4], &buf_obj, 1); /* GetBufferSize */
        assert(bptr != 0u && bsz >= 24u && (bsz % 4u) == 0u);
        const uint32_t* bc = (const uint32_t*)guest_to_host(bptr);
        assert(bc[0] == 0xFFFF0200u && bc[(bsz / 4u) - 1u] == 0x0000FFFFu);
        assert(call_guest_va(vt[2], &buf_obj, 1) == 0u); /* Release */

        strcpy((char*)guest_to_host(s_va), sf_vs);
        strcpy((char*)guest_to_host(pf_va), "vs_2_0");
        cargs[1] = (uint32_t)strlen(sf_vs);
        assert(call_guest_va(0x0106B3F4u, cargs, 10) == 0u);
        buf_obj = *(uint32_t*)guest_to_host(psh_va);
        assert(buf_obj != 0u);
        vtbl = *(uint32_t*)guest_to_host(buf_obj);
        vt = (uint32_t*)guest_to_host(vtbl);
        bptr = call_guest_va(vt[3], &buf_obj, 1);
        bsz  = call_guest_va(vt[4], &buf_obj, 1);
        assert(bptr != 0u && bsz >= 24u);
        bc = (const uint32_t*)guest_to_host(bptr);
        assert(bc[0] == 0xFFFE0200u && bc[(bsz / 4u) - 1u] == 0x0000FFFFu);
        assert(call_guest_va(vt[2], &buf_obj, 1) == 0u);

        /* Invalid HLSL must fail honestly and produce ppErrorMsgs buffer */
        strcpy((char*)guest_to_host(s_va), "not valid hlsl $$$");
        cargs[1] = 18u;
        assert(call_guest_va(0x0106B3F4u, cargs, 10) != 0u);
        uint32_t err_obj = *(uint32_t*)guest_to_host(perr_va);
        assert(err_obj != 0u);
        vt = (uint32_t*)guest_to_host(*(uint32_t*)guest_to_host(err_obj));
        assert(call_guest_va(vt[2], &err_obj, 1) == 0u);

        /* MapVirtualKeyA (SC 0x11='W' -> 'W') and GetTimeZoneInformation */
        uint32_t mvk_args[2] = { 0x11u, 1u };
        assert(call_guest_va(0x0106B31Cu, mvk_args, 2) == 'W');
        uint32_t tz_va = scratch_va + 11200u;
        assert(call_guest_va(0x0106B0BCu, &tz_va, 1) != 0xFFFFFFFFu);
    }

    /* Reload and verify persistence */
    skyrecom_launcher_config_t reloaded;
    assert(skyrecom_launcher_load_config(sandbox_root, 2712u, 1220u, &reloaded) == 0);
    assert(reloaded.quality == SKYRECOM_QUALITY_ULTRA && reloaded.res_preset == SKYRECOM_RES_1920x1080);
    assert(reloaded.aniso_level == 8 && reloaded.fade_grass == 6 && reloaded.fade_light == 35);
    assert(reloaded.radial_blur == 2 && reloaded.shadow_detail == 3 && reloaded.object_detail_fade == 0);
    assert(reloaded.fps_limit == 30 && reloaded.vsync == SKYRECOM_VSYNC_OFF);
    assert(reloaded.dlc_enabled[SKYRECOM_ESM_DAWNGUARD] == 1 && reloaded.dlc_enabled[SKYRECOM_ESM_DRAGONBORN] == 0);
    assert(reloaded.ultrawide_fix == 1);

    /* EXP15 Adaptive Ultrawide Fix unit verification (works with & without SKSE) */
    skyrecom_ui_set_ultrawide_fix(1);
    assert(skyrecom_ui_adapt_scale_mode(3u, 1280u, 720u)  == 3u); /* 16:9 untouched */
    assert(skyrecom_ui_adapt_scale_mode(3u, 1024u, 768u)  == 3u); /* 4:3 untouched */
    assert(skyrecom_ui_adapt_scale_mode(3u, 1920u, 1200u) == 3u); /* 16:10 untouched */
    assert(skyrecom_ui_adapt_scale_mode(3u, 1680u, 720u)  == 1u); /* 21:9 -> SM_ShowAll */
    assert(skyrecom_ui_adapt_scale_mode(3u, 2560u, 1080u) == 1u); /* 21:9 1080p -> SM_ShowAll */
    assert(skyrecom_ui_adapt_scale_mode(3u, 2712u, 1220u) == 1u); /* Native POCO X6 Pro 20:9 -> SM_ShowAll */
    assert(skyrecom_ui_adapt_scale_mode(3u, 3840u, 1080u) == 1u); /* 32:9 -> SM_ShowAll */
    assert(skyrecom_ui_adapt_scale_mode(2u, 2712u, 1220u) == 2u); /* FaderMenu SM_ExactFit preserved */
    assert(skyrecom_ui_adapt_scale_mode(1u, 2712u, 1220u) == 1u); /* HUDMenu SM_ShowAll preserved */
    assert(skyrecom_ui_adapt_scale_mode(0u, 2712u, 1220u) == 0u); /* Console SM_NoScale preserved */
    skyrecom_ui_set_ultrawide_fix(0);
    assert(skyrecom_ui_adapt_scale_mode(3u, 2712u, 1220u) == 3u); /* Disabled -> untouched */
    skyrecom_ui_set_ultrawide_fix(1);

    /* Verify SHGetFolderPathA + VFS resolve to <GAME_ROOT>/SKYRECOM/... */
    uint32_t sh_buf_va = scratch_va + 9000u;
    uint32_t sh_docs[5] = { 0u, 0x0005u, 0u, 0u, sh_buf_va };
    assert(call_guest_va(0x0106B2A4u, sh_docs, 5) == 0u);
    assert(strcmp((const char*)guest_to_host(sh_buf_va), "C:\\SKYRECOM\\Documents") == 0);
    uint32_t sh_app[5] = { 0u, 0x001Cu, 0u, 0u, sh_buf_va + 300u };
    assert(call_guest_va(0x0106B2A4u, sh_app, 5) == 0u);
    assert(strcmp((const char*)guest_to_host(sh_buf_va + 300u), "C:\\SKYRECOM\\AppData\\Local") == 0);

    char resolved_ini[512] = {0}, val_buf[128] = {0};
    assert(skyrecom_vfs_resolve_path("C:\\SKYRECOM\\Documents\\My Games\\Skyrim\\SkyrimPrefs.ini",
                                     resolved_ini, sizeof(resolved_ini)) == 0);
    assert(strstr(resolved_ini, "SKYRECOM/Documents/Skyrim/SkyrimPrefs.ini") != NULL);
    skyrecom_get_private_profile_string_a("Display", "iSize W", "", val_buf, sizeof(val_buf),
                                          "C:\\SKYRECOM\\Documents\\My Games\\Skyrim\\SkyrimPrefs.ini");
    assert(strcmp(val_buf, "1920") == 0);
    skyrecom_get_private_profile_string_a("Display", "iMultiSample", "", val_buf, sizeof(val_buf),
                                          "C:\\SKYRECOM\\Documents\\My Games\\Skyrim\\SkyrimPrefs.ini");
    assert(strcmp(val_buf, "0") == 0); /* MSAA strictly disabled */
    skyrecom_get_private_profile_string_a("Display", "bFXAAEnabled", "", val_buf, sizeof(val_buf),
                                          "C:\\SKYRECOM\\Documents\\My Games\\Skyrim\\SkyrimPrefs.ini");
    assert(strcmp(val_buf, "1") == 0);
    skyrecom_get_private_profile_string_a("Display", "iPresentInterval", "", val_buf, sizeof(val_buf),
                                          "C:\\SKYRECOM\\Documents\\My Games\\Skyrim\\Skyrim.ini");
    assert(strcmp(val_buf, "0") == 0);
    skyrecom_get_private_profile_string_a("HAVOK", "fMaxTime", "", val_buf, sizeof(val_buf),
                                          "C:\\SKYRECOM\\Documents\\My Games\\Skyrim\\Skyrim.ini");
    assert(strcmp(val_buf, "0.033333") == 0);

    /* Verify plugins.txt canonical order and saved file untouched */
    {
        char sv[512], keep[32] = {0};
        snprintf(sv, sizeof(sv), "%s\\SKYRECOM\\Documents\\Skyrim\\Saves\\autosave_keep.ess", sandbox_root);
        FILE* fs = fopen(sv, "rb"); assert(fs != NULL); fread(keep, 1, 11, fs); fclose(fs);
        assert(strcmp(keep, "SAVEKEEP123") == 0);

        char plp[512] = {0};
        assert(skyrecom_vfs_resolve_path(".\\Plugins.txt", plp, sizeof(plp)) == 0);
        FILE* fp = fopen(plp, "rb"); assert(fp != NULL);
        char plbuf[256] = {0}; fread(plbuf, 1, sizeof(plbuf) - 1, fp); fclose(fp);
        assert(strstr(plbuf, "Skyrim.esm") != NULL);
        assert(strstr(plbuf, "Update.esm") != NULL);
        assert(strstr(plbuf, "Dawnguard.esm") != NULL);
        assert(strstr(plbuf, "Dragonborn.esm") == NULL);
    }
    {
        char init_conf[640];
        snprintf(init_conf, sizeof(init_conf), "%s/SKYRECOM/Recomp/malvyr9.conf", sandbox_root);
        remove(init_conf);
    }
    for (int fps = 30; fps <= 60; fps += 30) {
        for (int vsync = 0; vsync <= 1; ++vsync) {
            lcfg.fps_limit = fps; lcfg.vsync = vsync;
            assert(skyrecom_launcher_save_and_apply(&lcfg, lerr, sizeof(lerr)) == 0);
            skyrecom_profile_read_native("HAVOK", "fMaxTime", "", val_buf, sizeof(val_buf), legacy_ini);
            assert(strcmp(val_buf, fps == 30 ? "0.033333" : "0.016667") == 0);
            skyrecom_profile_read_native("HAVOK", "fMaxTimeComplex", "", val_buf, sizeof(val_buf), legacy_ini);
            assert(strcmp(val_buf, "0.025") == 0);
            char cfg_path[640], contents[2048] = {0}, expected[64];
            snprintf(cfg_path, sizeof(cfg_path), "%s/SKYRECOM/Recomp/malvyr9.conf", sandbox_root);
            FILE* f = fopen(cfg_path, "rb"); assert(f); fread(contents, 1, sizeof(contents)-1, f); fclose(f);
            assert(skyrecom_graphics_get_fps_limit() == (uint32_t)fps);
            snprintf(expected, sizeof(expected), "malvyr.presentInterval = %d\n", vsync);
            assert(strstr(contents, expected) != NULL);
            assert(strstr(contents, "malvyr.enableStateCache = True\n") != NULL);
            assert(strstr(contents, "malvyr.shaderCompilationMethod = m9async\n") != NULL);
            assert(strstr(contents, "malvyr.numShaderCompilerThreads = 4\n") != NULL);
        }
    }
    /* Verify sync shader mode writes malvyr.shaderCompilationMethod = none */
    lcfg.malvyr_async = 0;
    assert(skyrecom_launcher_save_and_apply(&lcfg, lerr, sizeof(lerr)) == 0);
    {
        char cfg_path[640], contents[2048] = {0};
        snprintf(cfg_path, sizeof(cfg_path), "%s/SKYRECOM/Recomp/malvyr9.conf", sandbox_root);
        FILE* f = fopen(cfg_path, "rb"); assert(f); fread(contents, 1, sizeof(contents)-1, f); fclose(f);
        assert(strstr(contents, "malvyr.shaderCompilationMethod = none\n") != NULL);
        remove(cfg_path);
    }
    lcfg.malvyr_async = 1;

    /* Custom resolution + AF 16x + aspect 21:9 / 4:3 / Native + stretch_to_screen round-trip */
    reloaded.res_preset = SKYRECOM_RES_CUSTOM;
    reloaded.custom_w = 1440u;
    reloaded.custom_h = 810u;
    reloaded.aniso_level = 16;
    reloaded.aspect_mode = SKYRECOM_ASPECT_21_9;
    reloaded.stretch_to_screen = 1;
    assert(skyrecom_launcher_save_and_apply(&reloaded, lerr, sizeof(lerr)) == 0);
    skyrecom_launcher_config_t reloaded2;
    assert(skyrecom_launcher_load_config(sandbox_root, 2712u, 1220u, &reloaded2) == 0);
    uint32_t cw = 0, ch = 0;
    skyrecom_launcher_resolve_dimensions(&reloaded2, &cw, &ch);
    assert(reloaded2.res_preset == SKYRECOM_RES_CUSTOM && cw == 1440u && ch == 810u && reloaded2.aniso_level == 16);
    assert(reloaded2.aspect_mode == SKYRECOM_ASPECT_21_9 && reloaded2.stretch_to_screen == 1);

    /* Verify aspect dimension matrix (16:9, Native 2712x1220, 21:9, 4:3) at 720p & Native preset */
    reloaded2.res_preset = SKYRECOM_RES_1280x720;
    reloaded2.aspect_mode = SKYRECOM_ASPECT_NATIVE;
    skyrecom_launcher_resolve_dimensions(&reloaded2, &cw, &ch);
    assert(cw == 1600u && ch == 720u);
    reloaded2.aspect_mode = SKYRECOM_ASPECT_21_9;
    skyrecom_launcher_resolve_dimensions(&reloaded2, &cw, &ch);
    assert(cw == 1680u && ch == 720u);
    reloaded2.aspect_mode = SKYRECOM_ASPECT_4_3;
    skyrecom_launcher_resolve_dimensions(&reloaded2, &cw, &ch);
    assert(cw == 960u && ch == 720u);
    reloaded2.res_preset = SKYRECOM_RES_NATIVE;
    reloaded2.aspect_mode = SKYRECOM_ASPECT_4_3;
    skyrecom_launcher_resolve_dimensions(&reloaded2, &cw, &ch);
    assert(cw == 1626u && ch == 1220u);
    reloaded2.aspect_mode = SKYRECOM_ASPECT_21_9;
    skyrecom_launcher_resolve_dimensions(&reloaded2, &cw, &ch);
    assert(cw == 2712u && ch == 1162u);

    /* One-shot in-memory Skyrim.ini sStartingConsoleCommand injection (disk file untouched) */
    skyrecom_vfs_set_oneshot_load_save("Save1_Bridge");
    skyrecom_get_private_profile_string_a("General", "sStartingConsoleCommand", "", val_buf, sizeof(val_buf),
                                          "C:\\SKYRECOM\\Documents\\My Games\\Skyrim\\Skyrim.ini");
    assert(strcmp(val_buf, "load \"Save1_Bridge\"") == 0);
    /* Second read must NOT inject (one-shot consumed) */
    skyrecom_get_private_profile_string_a("General", "sStartingConsoleCommand", "", val_buf, sizeof(val_buf),
                                          "C:\\SKYRECOM\\Documents\\My Games\\Skyrim\\Skyrim.ini");
    assert(strcmp(val_buf, "") == 0);

    /* Verify Shadows Off (shadow_detail=4) & uGridsToLoad (3/16 vs 5/36) Creation Engine contracts */
    reloaded2.shadow_detail = 4;
    reloaded2.ugrids_to_load = 3;
    assert(skyrecom_launcher_save_and_apply(&reloaded2, lerr, sizeof(lerr)) == 0);
    {
        char prefs_ini[640];
        snprintf(prefs_ini, sizeof(prefs_ini), "%s/SKYRECOM/Documents/Skyrim/SkyrimPrefs.ini", sandbox_root);
        skyrecom_profile_read_native("Display", "bDeferredShadows", "", val_buf, sizeof(val_buf), prefs_ini);
        assert(strcmp(val_buf, "0") == 0);
        skyrecom_profile_read_native("Display", "fShadowDistance", "", val_buf, sizeof(val_buf), prefs_ini);
        assert(strcmp(val_buf, "0.0000") == 0);
        skyrecom_profile_read_native("Display", "fInteriorShadowDistance", "", val_buf, sizeof(val_buf), prefs_ini);
        assert(strcmp(val_buf, "0.0000") == 0);
        skyrecom_profile_read_native("Display", "iShadowMapResolution", "", val_buf, sizeof(val_buf), prefs_ini);
        assert(strcmp(val_buf, "128") == 0);
        skyrecom_profile_read_native("General", "uGridsToLoad", "", val_buf, sizeof(val_buf), legacy_ini);
        assert(strcmp(val_buf, "3") == 0);
        skyrecom_profile_read_native("General", "uExterior Cell Buffer", "", val_buf, sizeof(val_buf), legacy_ini);
        assert(strcmp(val_buf, "16") == 0);
        skyrecom_launcher_config_t reloaded3;
        assert(skyrecom_launcher_load_config(sandbox_root, 2712u, 1220u, &reloaded3) == 0);
        assert(reloaded3.shadow_detail == 4 && reloaded3.ugrids_to_load == 3);
        /* Restore Shadows Medium + invalid uGrids (4) must sanitize safely to 5 / buffer=36 */
        reloaded3.shadow_detail = 1;
        reloaded3.ugrids_to_load = 4;
        assert(skyrecom_launcher_save_and_apply(&reloaded3, lerr, sizeof(lerr)) == 0);
        skyrecom_profile_read_native("Display", "bDeferredShadows", "", val_buf, sizeof(val_buf), prefs_ini);
        assert(strcmp(val_buf, "1") == 0);
        skyrecom_profile_read_native("Display", "fInteriorShadowDistance", "", val_buf, sizeof(val_buf), prefs_ini);
        assert(strcmp(val_buf, "3000.0000") == 0);
        skyrecom_profile_read_native("Display", "iShadowMapResolution", "", val_buf, sizeof(val_buf), prefs_ini);
        assert(strcmp(val_buf, "1024") == 0);
        skyrecom_profile_read_native("General", "uGridsToLoad", "", val_buf, sizeof(val_buf), legacy_ini);
        assert(strcmp(val_buf, "5") == 0);
        skyrecom_profile_read_native("General", "uExterior Cell Buffer", "", val_buf, sizeof(val_buf), legacy_ini);
        assert(strcmp(val_buf, "36") == 0);

        /* Verify 45 FPS support + Havok fMaxTime sync (0.022222) and invalid sanitization (-> 60 / 0.016667) */
        reloaded3.fps_limit = 45;
        assert(skyrecom_launcher_save_and_apply(&reloaded3, lerr, sizeof(lerr)) == 0);
        skyrecom_profile_read_native("HAVOK", "fMaxTime", "", val_buf, sizeof(val_buf), legacy_ini);
        assert(strcmp(val_buf, "0.022222") == 0);
        skyrecom_launcher_config_t reloaded45;
        assert(skyrecom_launcher_load_config(sandbox_root, 2712u, 1220u, &reloaded45) == 0);
        assert(reloaded45.fps_limit == 45);
        reloaded45.fps_limit = 99;
        assert(skyrecom_launcher_save_and_apply(&reloaded45, lerr, sizeof(lerr)) == 0);
        skyrecom_profile_read_native("HAVOK", "fMaxTime", "", val_buf, sizeof(val_buf), legacy_ini);
        assert(strcmp(val_buf, "0.016667") == 0);
        assert(reloaded45.fps_limit == 60);
    }

    assert(skyrecom_launcher_write_live_monitor(sandbox_root, "TEST_PASS", "") == 0);
    printf("  [PASS] Canonical SKYRECOM/ workspace, VFS redirection, INI/MALVYR9/DLC persistence & Live Monitor\n");

    /* Adaptive Ultrawide Fix: Scaleform scaleMode + World & Menu3D Hor+ FOV tests */
    skyrecom_ui_set_ultrawide_fix(1);
    assert(skyrecom_ui_adapt_scale_mode(3u, 1280u, 720u) == 3u);
    assert(skyrecom_ui_adapt_scale_mode(3u, 960u, 720u) == 3u);
    assert(skyrecom_ui_adapt_scale_mode(3u, 1200u, 540u) == 1u);
    assert(skyrecom_ui_adapt_scale_mode(3u, 2712u, 1220u) == 1u);
    assert(skyrecom_ui_adapt_scale_mode(3u, 2560u, 1080u) == 1u);
    assert(skyrecom_ui_adapt_scale_mode(2u, 2712u, 1220u) == 2u); /* FaderMenu preserved */
    assert(fabsf(skyrecom_ui_adapt_fov_deg(65.0f, 1280u, 720u) - 65.0f) < 0.01f);
    assert(fabsf(skyrecom_ui_adapt_fov_deg(65.0f, 960u, 720u) - 65.0f) < 0.01f);
    assert(fabsf(skyrecom_ui_adapt_fov_deg(65.0f, 1200u, 540u) - 77.06f) < 0.05f);
    assert(fabsf(skyrecom_ui_adapt_fov_deg(65.0f, 2712u, 1220u) - 77.08f) < 0.05f);
    assert(fabsf(skyrecom_ui_adapt_fov_deg(65.0f, 2560u, 1080u) - 80.69f) < 0.05f);
    assert(fabsf(skyrecom_ui_adapt_fov_deg(45.0f, 2712u, 1220u) - 54.76f) < 0.05f);
    /* Menu3D / UI3DSceneManager (sub_00895B90: Main Menu Logo, Loading Screen, Inventory 3D) */
    assert(fabsf(skyrecom_ui_adapt_menu3d_fov_deg(75.0f, 1280u, 720u) - 75.0f) < 0.01f);
    assert(fabsf(skyrecom_ui_adapt_menu3d_fov_deg(75.0f, 960u, 720u) - 75.0f) < 0.01f);
    assert(fabsf(skyrecom_ui_adapt_menu3d_fov_deg(75.0f, 1200u, 540u) - 93.07f) < 0.05f);
    assert(fabsf(skyrecom_ui_adapt_menu3d_fov_deg(65.0f, 1200u, 540u) - 80.82f) < 0.05f);
    assert(fabsf(skyrecom_ui_adapt_menu3d_fov_deg(75.0f, 2712u, 1220u) - 93.10f) < 0.05f);
    assert(fabsf(skyrecom_ui_adapt_menu3d_fov_deg(75.0f, 2560u, 1080u) - 99.04f) < 0.05f);
    skyrecom_ui_set_ultrawide_fix(0);
    assert(skyrecom_ui_adapt_scale_mode(3u, 2712u, 1220u) == 3u);
    assert(fabsf(skyrecom_ui_adapt_fov_deg(65.0f, 2712u, 1220u) - 65.0f) < 0.01f);
    assert(fabsf(skyrecom_ui_adapt_menu3d_fov_deg(75.0f, 2712u, 1220u) - 75.0f) < 0.01f);
    skyrecom_ui_set_ultrawide_fix(1);
    printf("  [PASS] Adaptive Ultrawide UI scaleMode, World & Menu3D Hor+ FOV adaptation\n");

    skyrecom_vfs_cleanup();
    skyrecom_graphics_shutdown();

    /* Verify MALVYR 9 backend branch (GRAPHICS_BACKEND_MALVYR_9 = 1) */
    assert(strcmp(skyrecom_graphics_backend_name(GRAPHICS_BACKEND_DEFAULT), "MALVYR-9") == 0);
    assert(strcmp(skyrecom_graphics_backend_name(GRAPHICS_BACKEND_MALVYR_9), "MALVYR-9") == 0);
    assert(skyrecom_graphics_bind_provider(mock_Direct3DCreate9, mock_SetNativeWindow, mock_D3DPERF_SetOptions) == 0);
    assert(skyrecom_graphics_init(GRAPHICS_BACKEND_MALVYR_9) == 0);
    assert(skyrecom_graphics_get_backend() == GRAPHICS_BACKEND_MALVYR_9);
    assert(skyrecom_graphics_is_ready() == 1);
    void* fake_m9_win = (void*)(uintptr_t)0xCAFEBABE11223344ULL;
    assert(skyrecom_graphics_set_native_window(fake_m9_win) == 0);
    assert(skyrecom_graphics_set_sdl_window((void*)(uintptr_t)0xDEAD0001ULL) == 0);
    assert(skyrecom_graphics_get_native_window() == fake_m9_win);
    skyrecom_graphics_shutdown();
    printf("  [PASS] GRAPHICS_BACKEND_MALVYR_9 A/B init, ANativeWindow preservation & shutdown\n");

    skyrecom_window_cleanup();
    printf("=== M08 D3D9 BRIDGE HOST SUITE: ALL PASS ===\n");
    return 0;
}
