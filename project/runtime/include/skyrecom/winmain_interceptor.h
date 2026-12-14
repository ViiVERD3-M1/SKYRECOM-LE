#ifndef SKYRECOM_WINMAIN_INTERCEPTOR_H
#define SKYRECOM_WINMAIN_INTERCEPTOR_H

#include <stdint.h>
#include <setjmp.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SKYRECOM_WINMAIN_GATE_LOCKED_HALT    = 0, /* Default: unequivocal boundary halt (longjmp if armed, halt callback, or abort) */
    SKYRECOM_WINMAIN_GATE_LOCKED_RETURN  = 1, /* Controlled ABI-preserving return ONLY for isolated boundary tests (esp+=20, eax=0, blocked=1) */
    SKYRECOM_WINMAIN_GATE_ALLOW_EXEC     = 2  /* Explicit future Mission 06 unlock: allow execution of WinMain body */
} skyrecom_winmain_gate_mode_t;

typedef struct {
    uint32_t eax;
    uint32_t ebx;
    uint32_t ecx;
    uint32_t edx;
    uint32_t esi;
    uint32_t edi;
    uint32_t ebp;
    uint32_t esp;
    uint32_t return_address;
    uint32_t h_instance;
    uint32_t h_prev_instance;
    uint32_t lp_cmd_line;
    uint32_t n_cmd_show;
    char cmd_line_str[256];
    int gate_mode_at_entry;
    int body_allowed;
    int blocked_by_gate;
    int execution_success; /* 1 ONLY if body execution was explicitly allowed; 0 when blocked */
} skyrecom_winmain_snapshot_t;

typedef void (*skyrecom_winmain_halt_cb_t)(const skyrecom_winmain_snapshot_t* snap);
/* Optional pre-WinMain hook (invoked AFTER TESV.exe CRT _cinit() completes, BEFORE WinMain body).
 * Returns 0 to continue normal AOT WinMain, or non-zero if callback already executed WinMain (e.g. via VM). */
typedef int  (*skyrecom_winmain_pre_exec_cb_t)(void);

extern skyrecom_winmain_snapshot_t g_winmain_snapshot;
extern jmp_buf g_winmain_halt_jmp;
extern int g_winmain_reached;

/* Controlled gate configuration (defaults to SKYRECOM_WINMAIN_GATE_LOCKED_HALT) */
void skyrecom_winmain_set_gate_mode(skyrecom_winmain_gate_mode_t mode);
skyrecom_winmain_gate_mode_t skyrecom_winmain_get_gate_mode(void);
void skyrecom_winmain_arm_halt_jmp(int armed);
void skyrecom_winmain_set_halt_callback(skyrecom_winmain_halt_cb_t cb);
void skyrecom_winmain_set_pre_exec_callback(skyrecom_winmain_pre_exec_cb_t cb);

/* Entry gate called at the start of sub_0069D1D0 (WinMain).
 * - Returns 1 ONLY if SKYRECOM_WINMAIN_GATE_ALLOW_EXEC was explicitly enabled.
 * - In SKYRECOM_WINMAIN_GATE_LOCKED_HALT (default): captures snapshot, invokes longjmp if armed,
 *   else invokes halt callback if installed, else aborts unequivocally.
 * - In SKYRECOM_WINMAIN_GATE_LOCKED_RETURN: captures snapshot with blocked_by_gate=1,
 *   execution_success=0, and returns 0 so caller cleans __stdcall frame (esp += 20, eax = 0).
 */
int skyrecom_winmain_gate_entry(void);

/* Legacy entry point retained for ABI compatibility */
void skyrecom_winmain_intercept(void);

#ifdef __cplusplus
}
#endif

#endif /* SKYRECOM_WINMAIN_INTERCEPTOR_H */
