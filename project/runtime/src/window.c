#include "skyrecom/window.h"
#include "skyrecom/graphics_interface.h"
#include "skyrecom/dispatcher.h"
#include "skyrecom/cpu_context.h"
#include "skyrecom/tls.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#define MAX_WIN_CLASSES 64
#define MAX_WINDOWS     64

typedef struct {
    int      in_use;
    uint32_t style;
    uint32_t lpfnWndProc;
    int      cbClsExtra;
    int      cbWndExtra;
    uint32_t hInstance;
    uint32_t hIcon;
    uint32_t hCursor;
    uint32_t hbrBackground;
    char     class_name[128];
    uint16_t atom;
} guest_wndclass_t;

typedef struct {
    int      in_use;
    uint32_t guest_hwnd;
    uint32_t style;
    uint32_t ex_style;
    uint32_t lpfnWndProc;
    uint32_t orig_wndproc;
    uint32_t hInstance;
    uint32_t parent_hwnd;
    int      x, y, width, height;
    int      client_w, client_h;
    char     class_name[128];
    char     title[256];
    uint32_t user_data;
    int      class_idx;
#if defined(_WIN32)
    HWND     host_hwnd;
#endif
} guest_window_t;

typedef struct {
    uint32_t hwnd;
    uint32_t msg;
    uint32_t wp;
    uint32_t lp;
    uint32_t time;
    int32_t  pt_x;
    int32_t  pt_y;
} guest_queued_msg_t;

#define GUEST_MSG_Q_CAP 256u

static guest_wndclass_t s_classes[MAX_WIN_CLASSES];
static guest_window_t   s_windows[MAX_WINDOWS];
static uint32_t         s_active_hwnd = 0u;
static volatile uint32_t s_overlay_hwnd = 0u;
static int              s_cursor_count = 0;
static int              s_cursor_x = 640;
static int              s_cursor_y = 360;
static int              s_real_host_mode = 1; /* Real host window enabled on _WIN32 Desktop Lab */
static skyrecom_window_snapshot_t s_last_snap = {0};

static guest_queued_msg_t s_msg_q[GUEST_MSG_Q_CAP];
static uint32_t           s_msg_q_head = 0u;
static uint32_t           s_msg_q_tail = 0u;
static uint32_t           s_msg_q_seq  = 1u;
static volatile int       s_msg_q_lock = 0;

static inline void msg_q_acquire(void) {
    while (__atomic_exchange_n(&s_msg_q_lock, 1, __ATOMIC_ACQUIRE) != 0) {}
}
static inline void msg_q_release(void) {
    __atomic_store_n(&s_msg_q_lock, 0, __ATOMIC_RELEASE);
}

static int ascii_strcasecmp_w(const char* a, const char* b) {
    if (!a || !b) return (a == b) ? 0 : 1;
    while (*a && *b) {
        int ca = tolower((unsigned char)*a++);
        int cb = tolower((unsigned char)*b++);
        if (ca != cb) return ca - cb;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static guest_window_t* lookup_window(uint32_t hwnd) {
    if ((hwnd & 0xF0000000u) != SKYRECOM_HANDLE_TAG_WINDOW) return NULL;
    uint32_t idx = (hwnd & 0x0FFFFFFFu) - 1u;
    if (idx >= MAX_WINDOWS || !s_windows[idx].in_use) return NULL;
    return &s_windows[idx];
}

void skyrecom_window_set_real_host_mode(int enabled) {
    s_real_host_mode = enabled ? 1 : 0;
}

int skyrecom_window_get_real_host_mode(void) {
#if defined(_WIN32)
    return s_real_host_mode;
#else
    return 0;
#endif
}

void skyrecom_window_get_snapshot(skyrecom_window_snapshot_t* out_snap) {
    if (out_snap) *out_snap = s_last_snap;
}

void skyrecom_window_cleanup(void) {
#if defined(_WIN32)
    for (int i = 0; i < MAX_WINDOWS; ++i) {
        if (s_windows[i].in_use && s_windows[i].host_hwnd) {
            DestroyWindow(s_windows[i].host_hwnd);
            s_windows[i].host_hwnd = NULL;
        }
    }
#endif
    memset(s_classes, 0, sizeof(s_classes));
    memset(s_windows, 0, sizeof(s_windows));
    memset(&s_last_snap, 0, sizeof(s_last_snap));
    s_active_hwnd = 0u;
    __atomic_store_n(&s_overlay_hwnd, 0u, __ATOMIC_RELEASE);
    msg_q_acquire();
    s_msg_q_head = 0u;
    s_msg_q_tail = 0u;
    msg_q_release();
}

static uint32_t invoke_guest_wndproc(uint32_t wndproc_va, uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp) {
    if (wndproc_va == 0u) return 0u;
    recomp_func_t fn = recomp_lookup_manual(wndproc_va);
    if (!fn) fn = recomp_lookup(wndproc_va);
    if (!fn) fn = skyrecom_resolve_fast(wndproc_va);
    if (!fn) return 0u;

    SKYRECOM_CPU_CONTEXT* cpu = skyrecom_cpu_ctx();
    /* Save caller GPRs/flags/cur_func across re-entrant host->guest WndProc callback */
    uint32_t saved_eax = SKYRECOM_REG_EAX(cpu), saved_ecx = SKYRECOM_REG_ECX(cpu), saved_edx = SKYRECOM_REG_EDX(cpu), saved_ebx = SKYRECOM_REG_EBX(cpu);
    uint32_t saved_esp = SKYRECOM_REG_ESP(cpu), saved_ebp = cpu->r_ebp, saved_esi = SKYRECOM_REG_ESI(cpu), saved_edi = SKYRECOM_REG_EDI(cpu);
    uint32_t saved_fk  = cpu->flag_k, saved_fa = cpu->flag_a, saved_fb = cpu->flag_b, saved_fcf = cpu->flag_cf;
    uint32_t saved_cur = cpu->cur_func;

    /* Allocate 24 bytes on guest stack for __stdcall (ret, hwnd, msg, wParam, lParam) */
    uint32_t call_esp = (saved_esp - 0x40u) & ~0xFu;
    uint32_t* sp = (uint32_t*)guest_to_host(call_esp);
    if (!sp) return 0u;
    sp[0] = 0xDEAD0000u;
    sp[1] = hwnd;
    sp[2] = msg;
    sp[3] = wp;
    sp[4] = lp;

    SKYRECOM_REG_ESP(cpu)    = call_esp;
    cpu->cur_func = wndproc_va;
    skyrecom_aot_invoke_pinned(fn);
    uint32_t ret = SKYRECOM_REG_EAX(cpu);

    SKYRECOM_REG_EAX(cpu) = saved_eax; SKYRECOM_REG_ECX(cpu) = saved_ecx; SKYRECOM_REG_EDX(cpu) = saved_edx; SKYRECOM_REG_EBX(cpu) = saved_ebx;
    SKYRECOM_REG_ESP(cpu) = saved_esp; cpu->r_ebp = saved_ebp; SKYRECOM_REG_ESI(cpu) = saved_esi; SKYRECOM_REG_EDI(cpu) = saved_edi;
    cpu->flag_k = saved_fk; cpu->flag_a = saved_fa; cpu->flag_b = saved_fb; cpu->flag_cf = saved_fcf;
    cpu->cur_func = saved_cur;
    return ret;
}

#if defined(_WIN32)
static LRESULT CALLBACK host_wndproc_trampoline(HWND hHostWnd, UINT msg, WPARAM wp, LPARAM lp) {
    uint32_t guest_hwnd = (uint32_t)(uintptr_t)GetWindowLongPtrA(hHostWnd, GWLP_USERDATA);
    guest_window_t* gw = lookup_window(guest_hwnd);
    if (gw && gw->lpfnWndProc != 0u) {
        /* Forward key lifecycle/sizing/activation messages safely into guest WndProc */
        if (msg == WM_CREATE || msg == WM_DESTROY || msg == WM_CLOSE ||
            msg == WM_ACTIVATE || msg == WM_ACTIVATEAPP || msg == WM_SETFOCUS || msg == WM_KILLFOCUS ||
            msg == WM_SIZE || msg == WM_MOVE || msg == WM_PAINT || msg == WM_ERASEBKGND) {
            return (LRESULT)(int32_t)invoke_guest_wndproc(gw->lpfnWndProc, guest_hwnd, (uint32_t)msg,
                                                           (uint32_t)wp, (uint32_t)lp);
        }
    }
    return DefWindowProcA(hHostWnd, msg, wp, lp);
}
#endif

uint32_t skyrecom_win_register_class_a(uint32_t wndclass_va) {
    const uint32_t* wc = (const uint32_t*)guest_to_host_checked(wndclass_va, 40u, 0);
    if (!wc) {
        skyrecom_set_last_error(87u);
        return 0u;
    }
    uint32_t class_name_va = wc[9];
    const char* cname = class_name_va ? (const char*)guest_to_host(class_name_va) : NULL;
    if (!cname || !*cname) {
        skyrecom_set_last_error(87u);
        return 0u;
    }

    int slot = -1;
    for (int i = 0; i < MAX_WIN_CLASSES; ++i) {
        if (s_classes[i].in_use && ascii_strcasecmp_w(s_classes[i].class_name, cname) == 0) {
            return (uint32_t)s_classes[i].atom;
        }
        if (!s_classes[i].in_use && slot < 0) slot = i;
    }
    if (slot < 0) return 0u;

    guest_wndclass_t* c = &s_classes[slot];
    memset(c, 0, sizeof(*c));
    c->in_use        = 1;
    c->style         = wc[0];
    c->lpfnWndProc   = wc[1];
    c->cbClsExtra    = (int)wc[2];
    c->cbWndExtra    = (int)wc[3];
    c->hInstance     = wc[4];
    c->hIcon         = wc[5];
    c->hCursor       = wc[6];
    c->hbrBackground = wc[7];
    strncpy(c->class_name, cname, sizeof(c->class_name) - 1);
    c->atom          = (uint16_t)(0xC001u + slot);

#if defined(_WIN32)
    if (s_real_host_mode) {
        WNDCLASSA host_wc;
        memset(&host_wc, 0, sizeof(host_wc));
        host_wc.style         = c->style;
        host_wc.lpfnWndProc   = host_wndproc_trampoline;
        host_wc.hInstance     = GetModuleHandleA(NULL);
        host_wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
        host_wc.lpszClassName = c->class_name;
        RegisterClassA(&host_wc);
    }
#endif

    fprintf(stderr, "[SKYRECOM:USER32] RegisterClassA('%s', wndproc=0x%08X) -> atom=0x%04X\n",
            c->class_name, c->lpfnWndProc, c->atom);
    return (uint32_t)c->atom;
}

uint32_t skyrecom_win_create_window_ex_a(uint32_t ex_style, const char* class_name, const char* window_name,
                                          uint32_t style, int x, int y, int w, int h,
                                          uint32_t parent_hwnd, uint32_t menu, uint32_t hinst, uint32_t lpParam) {
    (void)menu; (void)lpParam;
    if (!class_name) { skyrecom_set_last_error(87u); return 0u; }

    int cls_idx = -1;
    for (int i = 0; i < MAX_WIN_CLASSES; ++i) {
        if (s_classes[i].in_use && ascii_strcasecmp_w(s_classes[i].class_name, class_name) == 0) {
            cls_idx = i;
            break;
        }
    }
    if (cls_idx < 0) {
        skyrecom_set_last_error(1407u /* ERROR_CLASS_DOES_NOT_EXIST */);
        return 0u;
    }

    int slot = -1;
    for (int i = 0; i < MAX_WINDOWS; ++i) {
        if (!s_windows[i].in_use) { slot = i; break; }
    }
    if (slot < 0) return 0u;

    guest_window_t* gw = &s_windows[slot];
    memset(gw, 0, sizeof(*gw));
    gw->in_use      = 1;
    gw->guest_hwnd  = SKYRECOM_HANDLE_TAG_WINDOW | (uint32_t)(slot + 1);
    gw->style       = style;
    gw->ex_style    = ex_style;
    gw->lpfnWndProc = s_classes[cls_idx].lpfnWndProc;
    gw->orig_wndproc = gw->lpfnWndProc;
    gw->hInstance   = hinst;
    gw->parent_hwnd = parent_hwnd;
    gw->x           = x;
    gw->y           = y;
    gw->width       = (w > 0) ? w : 800;
    gw->height      = (h > 0) ? h : 600;
    gw->client_w    = gw->width;
    gw->client_h    = gw->height;
    gw->class_idx   = cls_idx;
    strncpy(gw->class_name, class_name, sizeof(gw->class_name) - 1);
    if (window_name) strncpy(gw->title, window_name, sizeof(gw->title) - 1);

    int real_host = 0;
    uint64_t host_raw = 0;

#if defined(_WIN32)
    if (s_real_host_mode) {
        /* Keep Desktop Lab window non-blocking/bordered cleanly */
        DWORD lab_style = (style & ~(WS_VISIBLE)) | WS_OVERLAPPEDWINDOW;
        HWND hHost = CreateWindowExA(
            ex_style, gw->class_name, gw->title[0] ? gw->title : "Skyrim (SKYRECOM Lab)",
            lab_style, CW_USEDEFAULT, CW_USEDEFAULT, gw->width, gw->height,
            NULL, NULL, GetModuleHandleA(NULL), NULL);
        if (hHost) {
            SetWindowLongPtrA(hHost, GWLP_USERDATA, (LONG_PTR)gw->guest_hwnd);
            RECT cr;
            if (GetClientRect(hHost, &cr)) {
                gw->client_w = cr.right - cr.left;
                gw->client_h = cr.bottom - cr.top;
            }
            gw->host_hwnd = hHost;
            real_host = 1;
            host_raw  = (uint64_t)(uintptr_t)hHost;
        }
    }
#endif

    /* Win32 activation contract: WS_CHILD (0x40000000), WS_DISABLED (0x08000000),
     * and WS_EX_NOACTIVATE (0x08000000) windows never become the active/foreground window.
     * In particular, Skyrim creates its main top-level window in WinMain (0x0069D87E) and
     * later creates a WS_CHILD|WS_VISIBLE viewport child window (0x00C6DCF1); allowing the
     * child window to steal s_active_hwnd breaks WinMain's GetActiveWindow()==Main->hwnd check. */
    {
        int is_child      = ((style & 0x40000000u) != 0u);
        int is_visible    = ((style & 0x10000000u) != 0u);
        int is_disabled   = ((style & 0x08000000u) != 0u);
        int no_activate   = ((ex_style & 0x08000000u) != 0u);
        if (!is_child && !is_disabled && !no_activate && (is_visible || s_active_hwnd == 0u)) {
            s_active_hwnd = gw->guest_hwnd;
        }
    }
    if (host_raw != 0u) {
        skyrecom_graphics_register_hwnd_mapping(gw->guest_hwnd, (void*)(uintptr_t)host_raw);
    } else if (skyrecom_graphics_get_native_window() != NULL) {
        skyrecom_graphics_register_hwnd_mapping(gw->guest_hwnd, skyrecom_graphics_get_native_window());
    }

    /* Dispatch WM_CREATE to guest WndProc if registered and not yet sent */
    if (!real_host && gw->lpfnWndProc != 0u) {
        invoke_guest_wndproc(gw->lpfnWndProc, gw->guest_hwnd, 0x0001u /* WM_CREATE */, 0u, 0u);
    }

    s_last_snap.created          = 1;
    s_last_snap.real_host_window = real_host;
    s_last_snap.guest_hwnd       = gw->guest_hwnd;
    s_last_snap.host_hwnd_raw    = host_raw;
    s_last_snap.width            = (uint32_t)gw->width;
    s_last_snap.height           = (uint32_t)gw->height;
    s_last_snap.style            = gw->style;
    s_last_snap.ex_style         = gw->ex_style;
    s_last_snap.guest_wndproc    = gw->lpfnWndProc;
    strncpy(s_last_snap.class_name, gw->class_name, sizeof(s_last_snap.class_name) - 1);
    strncpy(s_last_snap.title, gw->title, sizeof(s_last_snap.title) - 1);

    fprintf(stderr, "[SKYRECOM:USER32] CreateWindowExA(class='%s', title='%s', %dx%d) -> guest_hwnd=0x%08X (real_host=%d, host_hwnd=0x%llX)\n",
            gw->class_name, gw->title, gw->width, gw->height, gw->guest_hwnd, real_host, (unsigned long long)host_raw);
    return gw->guest_hwnd;
}

uint32_t skyrecom_win_find_window_a(const char* class_name, const char* window_name) {
    for (int i = 0; i < MAX_WINDOWS; ++i) {
        if (!s_windows[i].in_use) continue;
        int ok_c = (!class_name || ascii_strcasecmp_w(s_windows[i].class_name, class_name) == 0);
        int ok_w = (!window_name || ascii_strcasecmp_w(s_windows[i].title, window_name) == 0);
        if (ok_c && ok_w) return s_windows[i].guest_hwnd;
    }
    return 0u;
}

BOOL skyrecom_win_adjust_window_rect(uint32_t rect_va, uint32_t style, BOOL bMenu) {
    int32_t* r = (int32_t*)guest_to_host_checked(rect_va, 16u, 1);
    if (!r) return FALSE;
#if defined(_WIN32)
    RECT wr = { r[0], r[1], r[2], r[3] };
    BOOL res = AdjustWindowRect(&wr, style, bMenu);
    r[0] = wr.left; r[1] = wr.top; r[2] = wr.right; r[3] = wr.bottom;
    return res;
#else
    (void)bMenu;
    if (style & 0x00C00000u /* WS_CAPTION */) {
        r[0] -= 8; r[1] -= 31; r[2] += 8; r[3] += 8;
    }
    return TRUE;
#endif
}

int skyrecom_win_get_system_metrics(int nIndex) {
    if (nIndex == 0x1000 /* SM_REMOTESESSION */) return 0;
#if defined(_WIN32)
    return GetSystemMetrics(nIndex);
#else
    switch (nIndex) {
        case 0:  return (s_last_snap.width  >= 320u) ? (int)s_last_snap.width  : 1280; /* SM_CXSCREEN */
        case 1:  return (s_last_snap.height >= 240u) ? (int)s_last_snap.height : 720;  /* SM_CYSCREEN */
        case 4:  return 23;   /* SM_CYCAPTION */
        case 32: return 8;    /* SM_CXFRAME */
        case 33: return 8;    /* SM_CYFRAME */
        default: return 0;
    }
#endif
}

uint32_t skyrecom_win_load_icon_a(uint32_t hInst, uint32_t icon_name_or_id) {
    (void)hInst;
    return 0x51000000u | (icon_name_or_id & 0xFFFFu);
}

uint32_t skyrecom_win_get_stock_object(int fnObject) {
    return 0x52000000u | (uint32_t)(fnObject & 0xFF);
}

uint32_t skyrecom_win_def_window_proc_a(uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp) {
#if defined(_WIN32)
    guest_window_t* gw = lookup_window(hwnd);
    if (gw && gw->host_hwnd) {
        return (uint32_t)DefWindowProcA(gw->host_hwnd, msg, (WPARAM)wp, (LPARAM)lp);
    }
#else
    (void)hwnd; (void)wp; (void)lp;
#endif
    if (msg == 0x0001u /* WM_CREATE */) return 0u;
    return 0u;
}

void skyrecom_win_post_guest_msg(uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp) {
    uint32_t target = hwnd;
    if (target == 0u) {
        target = __atomic_load_n(&s_overlay_hwnd, __ATOMIC_ACQUIRE);
        if (target == 0u) target = s_active_hwnd;
    }
    if (target == 0u) return;
    int32_t cx = __atomic_load_n(&s_cursor_x, __ATOMIC_ACQUIRE);
    int32_t cy = __atomic_load_n(&s_cursor_y, __ATOMIC_ACQUIRE);
    msg_q_acquire();
    uint32_t next_tail = (s_msg_q_tail + 1u) % GUEST_MSG_Q_CAP;
    if (next_tail == s_msg_q_head) {
        /* Drop oldest message on overflow so fresh input never stalls */
        s_msg_q_head = (s_msg_q_head + 1u) % GUEST_MSG_Q_CAP;
    }
    guest_queued_msg_t* qm = &s_msg_q[s_msg_q_tail];
    qm->hwnd = target;
    qm->msg  = msg;
    qm->wp   = wp;
    qm->lp   = lp;
    qm->time = (s_msg_q_seq++) * 16u;
    qm->pt_x = cx;
    qm->pt_y = cy;
    s_msg_q_tail = next_tail;
    msg_q_release();
}

BOOL skyrecom_win_peek_message_a(uint32_t msg_va, uint32_t hwnd, uint32_t fmin, uint32_t fmax, uint32_t remove_msg) {
    /* 1. Drain our thread-safe guest Win32 message queue (Android touch/keyboard -> WndProc overlays) */
    {
        guest_queued_msg_t found;
        int got = 0;
        msg_q_acquire();
        uint32_t count = (s_msg_q_tail + GUEST_MSG_Q_CAP - s_msg_q_head) % GUEST_MSG_Q_CAP;
        for (uint32_t i = 0u; i < count; ++i) {
            uint32_t idx = (s_msg_q_head + i) % GUEST_MSG_Q_CAP;
            const guest_queued_msg_t* c = &s_msg_q[idx];
            if (hwnd != 0u && c->hwnd != hwnd) continue;
            if ((fmin != 0u || fmax != 0u) && (c->msg < fmin || c->msg > fmax)) continue;
            found = *c;
            got = 1;
            if ((remove_msg & 1u /* PM_REMOVE */) != 0u) {
                /* Shift preceding elements forward by 1 to preserve FIFO order */
                for (uint32_t j = i; j > 0u; --j) {
                    uint32_t dst_i = (s_msg_q_head + j) % GUEST_MSG_Q_CAP;
                    uint32_t src_i = (s_msg_q_head + j - 1u) % GUEST_MSG_Q_CAP;
                    s_msg_q[dst_i] = s_msg_q[src_i];
                }
                s_msg_q_head = (s_msg_q_head + 1u) % GUEST_MSG_Q_CAP;
            }
            break;
        }
        msg_q_release();
        if (got) {
            uint32_t* gm = (uint32_t*)guest_to_host_checked(msg_va, 28u, 1);
            if (gm) {
                gm[0] = found.hwnd;
                gm[1] = found.msg;
                gm[2] = found.wp;
                gm[3] = found.lp;
                gm[4] = found.time;
                gm[5] = (uint32_t)found.pt_x;
                gm[6] = (uint32_t)found.pt_y;
            }
            return TRUE;
        }
    }
#if defined(_WIN32)
    MSG m;
    guest_window_t* gw = hwnd ? lookup_window(hwnd) : NULL;
    HWND target = gw ? gw->host_hwnd : NULL;
    if (PeekMessageA(&m, target, fmin, fmax, remove_msg)) {
        uint32_t* gm = (uint32_t*)guest_to_host_checked(msg_va, 28u, 1);
        if (gm) {
            uint32_t g_hwnd = s_active_hwnd;
            if (m.hwnd) {
                uint32_t u = (uint32_t)(uintptr_t)GetWindowLongPtrA(m.hwnd, GWLP_USERDATA);
                if (lookup_window(u)) g_hwnd = u;
            }
            gm[0] = g_hwnd;
            gm[1] = (uint32_t)m.message;
            gm[2] = (uint32_t)m.wParam;
            gm[3] = (uint32_t)m.lParam;
            gm[4] = (uint32_t)m.time;
            gm[5] = (uint32_t)m.pt.x;
            gm[6] = (uint32_t)m.pt.y;
        }
        return TRUE;
    }
#else
    (void)msg_va; (void)hwnd; (void)fmin; (void)fmax; (void)remove_msg;
#endif
    return FALSE;
}

BOOL skyrecom_win_translate_message(uint32_t msg_va) {
    (void)msg_va;
    return FALSE;
}

uint32_t skyrecom_win_dispatch_message_a(uint32_t msg_va) {
    const uint32_t* gm = (const uint32_t*)guest_to_host_checked(msg_va, 28u, 0);
    if (!gm) return 0u;
    guest_window_t* gw = lookup_window(gm[0]);
    if (gw && gw->lpfnWndProc != 0u) {
        return invoke_guest_wndproc(gw->lpfnWndProc, gm[0], gm[1], gm[2], gm[3]);
    }
    return 0u;
}

uint32_t skyrecom_win_get_active_window(void) { return s_active_hwnd; }
uint32_t skyrecom_win_get_foreground_window(void) { return s_active_hwnd; }

BOOL skyrecom_win_set_foreground_window(uint32_t hwnd) {
    guest_window_t* gw = lookup_window(hwnd);
    if (!gw) return FALSE;
    /* Win32 SetForegroundWindow activates the owning top-level window if given a WS_CHILD */
    int guard = 0;
    while ((gw->style & 0x40000000u) != 0u && gw->parent_hwnd != 0u && guard++ < MAX_WINDOWS) {
        guest_window_t* parent = lookup_window(gw->parent_hwnd);
        if (!parent) break;
        gw = parent;
    }
    s_active_hwnd = gw->guest_hwnd;
#if defined(_WIN32)
    if (gw->host_hwnd) SetForegroundWindow(gw->host_hwnd);
#endif
    return TRUE;
}

uint32_t skyrecom_win_get_window_long_a(uint32_t hwnd, int nIndex) {
    guest_window_t* gw = lookup_window(hwnd);
    if (!gw) return 0u;
    switch (nIndex) {
        case -4:  return gw->lpfnWndProc;   /* GWL_WNDPROC */
        case -6:  return gw->hInstance;     /* GWL_HINSTANCE */
        case -16: return gw->style;         /* GWL_STYLE */
        case -20: return gw->ex_style;      /* GWL_EXSTYLE */
        case -21: return gw->user_data;     /* GWL_USERDATA */
        default:  return 0u;
    }
}

uint32_t skyrecom_win_set_window_long_a(uint32_t hwnd, int nIndex, uint32_t new_val) {
    guest_window_t* gw = lookup_window(hwnd);
    if (!gw) return 0u;
    uint32_t prev = 0u;
    switch (nIndex) {
        case -4:
            prev = gw->lpfnWndProc;
            gw->lpfnWndProc = new_val;
            s_last_snap.guest_wndproc = new_val;
            if (new_val != 0u && new_val != gw->orig_wndproc) {
                __atomic_store_n(&s_overlay_hwnd, hwnd, __ATOMIC_RELEASE);
            } else if (__atomic_load_n(&s_overlay_hwnd, __ATOMIC_ACQUIRE) == hwnd) {
                uint32_t other = 0u;
                for (int i = 0; i < MAX_WINDOWS; ++i) {
                    if (s_windows[i].in_use && s_windows[i].lpfnWndProc != 0u &&
                        s_windows[i].lpfnWndProc != s_windows[i].orig_wndproc) {
                        other = s_windows[i].guest_hwnd;
                        break;
                    }
                }
                __atomic_store_n(&s_overlay_hwnd, other, __ATOMIC_RELEASE);
            }
            break;
        case -6:  prev = gw->hInstance;   gw->hInstance   = new_val; break;
        case -16: prev = gw->style;       gw->style       = new_val; s_last_snap.style = new_val; break;
        case -20: prev = gw->ex_style;    gw->ex_style    = new_val; s_last_snap.ex_style = new_val; break;
        case -21: prev = gw->user_data;   gw->user_data   = new_val; break;
        default:  return 0u;
    }
    return prev;
}

uint32_t skyrecom_win_call_window_proc_a(uint32_t prev_proc, uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp) {
    if (prev_proc == 0u) {
        return skyrecom_win_def_window_proc_a(hwnd, msg, wp, lp);
    }
    return invoke_guest_wndproc(prev_proc, hwnd, msg, wp, lp);
}

uint32_t skyrecom_win_get_ancestor(uint32_t hwnd, uint32_t flags) {
    guest_window_t* gw = lookup_window(hwnd);
    if (!gw) return 0u;
    if (flags == 1u /* GA_PARENT */) return gw->parent_hwnd;
    /* GA_ROOT (2) / GA_ROOTOWNER (3): walk up parent chain */
    int guard = 0;
    while (gw->parent_hwnd != 0u && guard++ < MAX_WINDOWS) {
        guest_window_t* p = lookup_window(gw->parent_hwnd);
        if (!p) break;
        gw = p;
    }
    return gw->guest_hwnd;
}

uint32_t skyrecom_win_get_class_long_a(uint32_t hwnd, int nIndex) {
    guest_window_t* gw = lookup_window(hwnd);
    if (!gw || gw->class_idx < 0) return 0u;
    guest_wndclass_t* c = &s_classes[gw->class_idx];
    switch (nIndex) {
        case -26: return c->style;         /* GCL_STYLE */
        case -24: return c->lpfnWndProc;   /* GCL_WNDPROC */
        case -14: return c->hIcon;         /* GCL_HICON */
        case -12: return c->hCursor;       /* GCL_HCURSOR */
        case -10: return c->hbrBackground; /* GCL_HBRBACKGROUND */
        default:  return 0u;
    }
}

BOOL skyrecom_win_set_window_pos(uint32_t hwnd, uint32_t after, int x, int y, int cx, int cy, uint32_t flags) {
    (void)after;
    guest_window_t* gw = lookup_window(hwnd);
    if (!gw) return FALSE;
    if (!(flags & 0x0002u /* SWP_NOMOVE */)) { gw->x = x; gw->y = y; }
    if (!(flags & 0x0001u /* SWP_NOSIZE */) && cx > 0 && cy > 0) {
        gw->width = cx; gw->height = cy;
        gw->client_w = cx; gw->client_h = cy;
    }
#if defined(_WIN32)
    if (gw->host_hwnd) {
        SetWindowPos(gw->host_hwnd, NULL, x, y, cx, cy, (flags & 0x0007u) | SWP_NOZORDER);
        RECT cr;
        if (GetClientRect(gw->host_hwnd, &cr)) {
            gw->client_w = cr.right - cr.left;
            gw->client_h = cr.bottom - cr.top;
        }
    }
#endif
    return TRUE;
}

BOOL skyrecom_win_get_client_rect(uint32_t hwnd, uint32_t rect_va) {
    guest_window_t* gw = lookup_window(hwnd);
    int32_t* r = (int32_t*)guest_to_host_checked(rect_va, 16u, 1);
    if (!gw || !r) return FALSE;
    r[0] = 0; r[1] = 0; r[2] = gw->client_w; r[3] = gw->client_h;
    return TRUE;
}

BOOL skyrecom_win_get_window_info(uint32_t hwnd, uint32_t pwi_va) {
    guest_window_t* gw = lookup_window(hwnd);
    uint32_t* p = (uint32_t*)guest_to_host_checked(pwi_va, 60u, 1);
    if (!gw || !p) return FALSE;
    memset(p, 0, 60);
    p[0] = 60u;
    p[1] = (uint32_t)gw->x; p[2] = (uint32_t)gw->y;
    p[3] = (uint32_t)(gw->x + gw->width); p[4] = (uint32_t)(gw->y + gw->height);
    p[5] = (uint32_t)gw->x; p[6] = (uint32_t)gw->y;
    p[7] = (uint32_t)(gw->x + gw->client_w); p[8] = (uint32_t)(gw->y + gw->client_h);
    p[9] = gw->style;
    p[10] = gw->ex_style;
    p[11] = (hwnd == s_active_hwnd) ? 1u : 0u;
    return TRUE;
}

BOOL skyrecom_win_set_window_text_a(uint32_t hwnd, const char* text) {
    guest_window_t* gw = lookup_window(hwnd);
    if (!gw || !text) return FALSE;
    strncpy(gw->title, text, sizeof(gw->title) - 1);
    gw->title[sizeof(gw->title) - 1] = '\0';
#if defined(_WIN32)
    if (gw->host_hwnd) SetWindowTextA(gw->host_hwnd, gw->title);
#endif
    return TRUE;
}

int skyrecom_win_get_window_text_a(uint32_t hwnd, char* buf, int max_count) {
    guest_window_t* gw = lookup_window(hwnd);
    if (!gw || !buf || max_count <= 0) return 0;
    strncpy(buf, gw->title, (size_t)max_count - 1u);
    buf[max_count - 1] = '\0';
    return (int)strlen(buf);
}

int skyrecom_win_get_class_name_a(uint32_t hwnd, char* buf, int max_count) {
    guest_window_t* gw = lookup_window(hwnd);
    if (!gw || !buf || max_count <= 0) return 0;
    strncpy(buf, gw->class_name, (size_t)max_count - 1u);
    buf[max_count - 1] = '\0';
    return (int)strlen(buf);
}

int skyrecom_win_show_cursor(BOOL bShow) {
    return bShow ? (++s_cursor_count) : (--s_cursor_count);
}

int skyrecom_win_get_cursor_count(void) {
    return __atomic_load_n(&s_cursor_count, __ATOMIC_ACQUIRE);
}

uint32_t skyrecom_win_get_overlay_hwnd(void) {
    return __atomic_load_n(&s_overlay_hwnd, __ATOMIC_ACQUIRE);
}

int skyrecom_win_is_overlay_ui_active(void) {
    if (__atomic_load_n(&s_overlay_hwnd, __ATOMIC_ACQUIRE) == 0u) return 0;
    /* Active if a plugin subclassed WndProc AND is actively rendering an FFP overlay (or showing Win32 cursor).
     * Handles both dynamic-hook overlays (KHA-OS) and permanent-hook ImGui plugins cleanly! */
    if (skyrecom_graphics_is_ffp_overlay_recent()) return 1;
    return (__atomic_load_n(&s_cursor_count, __ATOMIC_ACQUIRE) >= 0) ? 1 : 0;
}

void skyrecom_win_set_cursor_pos(int x, int y) {
    int max_w = 1280, max_h = 720;
    uint32_t bw = 0u, bh = 0u;
    skyrecom_graphics_get_backbuffer_info(&bw, &bh, NULL);
    if (bw > 0u && bh > 0u) {
        max_w = (int)bw;
        max_h = (int)bh;
    } else {
        uint32_t ov = __atomic_load_n(&s_overlay_hwnd, __ATOMIC_ACQUIRE);
        guest_window_t* gw = lookup_window(ov ? ov : s_active_hwnd);
        if (gw && gw->client_w > 0 && gw->client_h > 0) {
            max_w = gw->client_w;
            max_h = gw->client_h;
        }
    }
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x > max_w) x = max_w;
    if (y > max_h) y = max_h;
    __atomic_store_n(&s_cursor_x, x, __ATOMIC_RELEASE);
    __atomic_store_n(&s_cursor_y, y, __ATOMIC_RELEASE);
}

BOOL skyrecom_win_get_cursor_pos(uint32_t pt_va) {
    int32_t* pt = (int32_t*)guest_to_host_checked(pt_va, 8u, 1);
    if (!pt) return FALSE;
    pt[0] = __atomic_load_n(&s_cursor_x, __ATOMIC_ACQUIRE);
    pt[1] = __atomic_load_n(&s_cursor_y, __ATOMIC_ACQUIRE);
    return TRUE;
}
