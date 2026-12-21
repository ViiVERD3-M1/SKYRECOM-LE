#ifndef SKYRECOM_WINDOW_H
#define SKYRECOM_WINDOW_H

#include "types.h"
#include "memory.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SKYRECOM_HANDLE_TAG_WINDOW 0x50000000u

/* Configure whether Desktop Lab creates a real native host Win32 window (1 = real host HWND on _WIN32, 0 = headless) */
void skyrecom_window_set_real_host_mode(int enabled);
int  skyrecom_window_get_real_host_mode(void);

typedef struct {
    int      created;
    int      real_host_window;
    uint32_t guest_hwnd;
    uint64_t host_hwnd_raw;
    uint32_t width;
    uint32_t height;
    uint32_t style;
    uint32_t ex_style;
    uint32_t guest_wndproc;
    char     class_name[128];
    char     title[256];
} skyrecom_window_snapshot_t;

void skyrecom_window_get_snapshot(skyrecom_window_snapshot_t* out_snap);
void skyrecom_window_cleanup(void);

/* Core Guest User32 / GDI32 Contracts */
uint32_t skyrecom_win_register_class_a(uint32_t wndclass_va);
uint32_t skyrecom_win_create_window_ex_a(uint32_t ex_style, const char* class_name, const char* window_name,
                                          uint32_t style, int x, int y, int w, int h,
                                          uint32_t parent_hwnd, uint32_t menu, uint32_t hinst, uint32_t lpParam);
uint32_t skyrecom_win_find_window_a(const char* class_name, const char* window_name);
BOOL     skyrecom_win_adjust_window_rect(uint32_t rect_va, uint32_t style, BOOL bMenu);
int      skyrecom_win_get_system_metrics(int nIndex);
uint32_t skyrecom_win_load_icon_a(uint32_t hInst, uint32_t icon_name_or_id);
uint32_t skyrecom_win_get_stock_object(int fnObject);
uint32_t skyrecom_win_def_window_proc_a(uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp);
BOOL     skyrecom_win_peek_message_a(uint32_t msg_va, uint32_t hwnd, uint32_t fmin, uint32_t fmax, uint32_t remove_msg);
BOOL     skyrecom_win_translate_message(uint32_t msg_va);
uint32_t skyrecom_win_dispatch_message_a(uint32_t msg_va);
uint32_t skyrecom_win_get_active_window(void);
uint32_t skyrecom_win_get_foreground_window(void);
BOOL     skyrecom_win_set_foreground_window(uint32_t hwnd);
uint32_t skyrecom_win_get_window_long_a(uint32_t hwnd, int nIndex);
uint32_t skyrecom_win_set_window_long_a(uint32_t hwnd, int nIndex, uint32_t new_val);
uint32_t skyrecom_win_call_window_proc_a(uint32_t prev_proc, uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp);
uint32_t skyrecom_win_get_ancestor(uint32_t hwnd, uint32_t flags);
uint32_t skyrecom_win_get_class_long_a(uint32_t hwnd, int nIndex);
BOOL     skyrecom_win_set_window_pos(uint32_t hwnd, uint32_t after, int x, int y, int cx, int cy, uint32_t flags);
BOOL     skyrecom_win_get_client_rect(uint32_t hwnd, uint32_t rect_va);
BOOL     skyrecom_win_get_window_info(uint32_t hwnd, uint32_t pwi_va);
BOOL     skyrecom_win_set_window_text_a(uint32_t hwnd, const char* text);
int      skyrecom_win_get_window_text_a(uint32_t hwnd, char* buf, int max_count);
int      skyrecom_win_get_class_name_a(uint32_t hwnd, char* buf, int max_count);
int      skyrecom_win_show_cursor(BOOL bShow);
int      skyrecom_win_get_cursor_count(void);
BOOL     skyrecom_win_get_cursor_pos(uint32_t pt_va);
void     skyrecom_win_set_cursor_pos(int x, int y);

/* Universal Win32 / Dear ImGui overlay touch & message queue helpers */
uint32_t skyrecom_win_get_overlay_hwnd(void);
void     skyrecom_win_post_guest_msg(uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp);
int      skyrecom_win_is_overlay_ui_active(void);

#ifdef __cplusplus
}
#endif

#endif /* SKYRECOM_WINDOW_H */
