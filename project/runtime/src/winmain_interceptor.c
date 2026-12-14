#include "skyrecom/winmain_interceptor.h"
#include "skyrecom/memory.h"
#include "skyrecom/cpu_context.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

skyrecom_winmain_snapshot_t g_winmain_snapshot = {0};
jmp_buf g_winmain_halt_jmp;
int g_winmain_reached = 0;

/* Safe default (G06.5): unequivocal boundary halt unless explicitly configured */
static skyrecom_winmain_gate_mode_t s_gate_mode = SKYRECOM_WINMAIN_GATE_LOCKED_HALT;
static int s_halt_jmp_armed = 0;
static skyrecom_winmain_halt_cb_t s_halt_cb = NULL;
static skyrecom_winmain_pre_exec_cb_t s_pre_exec_cb = NULL;

void skyrecom_winmain_set_gate_mode(skyrecom_winmain_gate_mode_t mode) {
    s_gate_mode = mode;
}

skyrecom_winmain_gate_mode_t skyrecom_winmain_get_gate_mode(void) {
    return s_gate_mode;
}

void skyrecom_winmain_arm_halt_jmp(int armed) {
    s_halt_jmp_armed = armed ? 1 : 0;
}

void skyrecom_winmain_set_halt_callback(skyrecom_winmain_halt_cb_t cb) {
    s_halt_cb = cb;
}

void skyrecom_winmain_set_pre_exec_callback(skyrecom_winmain_pre_exec_cb_t cb) {
    s_pre_exec_cb = cb;
}

static void capture_winmain_snapshot(void) {
    const SKYRECOM_CPU_CONTEXT* cpu = skyrecom_cpu_ctx();
    memset(&g_winmain_snapshot, 0, sizeof(g_winmain_snapshot));
    g_winmain_snapshot.eax = SKYRECOM_REG_EAX(cpu);
    g_winmain_snapshot.ebx = SKYRECOM_REG_EBX(cpu);
    g_winmain_snapshot.ecx = SKYRECOM_REG_ECX(cpu);
    g_winmain_snapshot.edx = SKYRECOM_REG_EDX(cpu);
    g_winmain_snapshot.esi = SKYRECOM_REG_ESI(cpu);
    g_winmain_snapshot.edi = SKYRECOM_REG_EDI(cpu);
    g_winmain_snapshot.ebp = cpu->r_ebp;
    g_winmain_snapshot.esp = SKYRECOM_REG_ESP(cpu);
    g_winmain_snapshot.gate_mode_at_entry = (int)s_gate_mode;
    g_winmain_snapshot.body_allowed       = (s_gate_mode == SKYRECOM_WINMAIN_GATE_ALLOW_EXEC) ? 1 : 0;
    g_winmain_snapshot.blocked_by_gate    = !g_winmain_snapshot.body_allowed;
    /* NEVER claim execution_success=1 when WinMain body was blocked! */
    g_winmain_snapshot.execution_success  = g_winmain_snapshot.body_allowed;

    /* Safely inspect stdcall frame [esp+0..+16] only if readable in guest memory */
    if (skyrecom_memory_is_readable(SKYRECOM_REG_ESP(cpu), 20u)) {
        const uint32_t* stack_ptr = (const uint32_t*)guest_to_host(SKYRECOM_REG_ESP(cpu));
        if (stack_ptr) {
            g_winmain_snapshot.return_address  = stack_ptr[0];
            g_winmain_snapshot.h_instance      = stack_ptr[1];
            g_winmain_snapshot.h_prev_instance = stack_ptr[2];
            g_winmain_snapshot.lp_cmd_line     = stack_ptr[3];
            g_winmain_snapshot.n_cmd_show      = stack_ptr[4];

            if (g_winmain_snapshot.lp_cmd_line >= SKYRECOM_MIN_VALID_VA &&
                skyrecom_memory_is_readable(g_winmain_snapshot.lp_cmd_line, 1u)) {
                const char* cmd = (const char*)guest_to_host(g_winmain_snapshot.lp_cmd_line);
                if (cmd) {
                    size_t i = 0;
                    for (; i + 1 < sizeof(g_winmain_snapshot.cmd_line_str); ++i) {
                        if (!skyrecom_memory_is_readable(g_winmain_snapshot.lp_cmd_line + (uint32_t)i, 1u)) break;
                        char ch = cmd[i];
                        g_winmain_snapshot.cmd_line_str[i] = ch;
                        if (ch == '\0') break;
                    }
                    g_winmain_snapshot.cmd_line_str[sizeof(g_winmain_snapshot.cmd_line_str) - 1] = '\0';
                }
            }
        }
    }
}

int skyrecom_winmain_gate_entry(void) {
    g_winmain_reached = 1;
    capture_winmain_snapshot();

    if (s_gate_mode == SKYRECOM_WINMAIN_GATE_ALLOW_EXEC) {
        if (s_pre_exec_cb != NULL) {
            skyrecom_winmain_pre_exec_cb_t cb = s_pre_exec_cb;
            s_pre_exec_cb = NULL; /* One-shot */
            if (cb() != 0) {
                return 0; /* Callback already executed WinMain body (e.g. patched WinMain in VM) */
            }
        }
        return 1;
    }

    fprintf(stderr,
            "[SKYRECOM WINMAIN GATE] Entry to sub_0069D1D0 BLOCKED (mode=%d, body LOCKED). "
            "hInst=0x%08X hPrev=0x%08X lpCmd=0x%08X nShow=%u ret=0x%08X\n",
            (int)s_gate_mode,
            g_winmain_snapshot.h_instance,
            g_winmain_snapshot.h_prev_instance,
            g_winmain_snapshot.lp_cmd_line,
            g_winmain_snapshot.n_cmd_show,
            g_winmain_snapshot.return_address);
    fflush(stderr);

    if (s_gate_mode == SKYRECOM_WINMAIN_GATE_LOCKED_HALT) {
        if (s_halt_jmp_armed) {
            s_halt_jmp_armed = 0;
            longjmp(g_winmain_halt_jmp, 1);
        }
        if (s_halt_cb) {
            s_halt_cb(&g_winmain_snapshot);
            return 0;
        }
        /* Unequivocal production/unarmed boundary halt */
        abort();
    }

    /* SKYRECOM_WINMAIN_GATE_LOCKED_RETURN: caller will execute proper Win32 __stdcall cleanup (esp+=20, eax=0) */
    return 0;
}

void skyrecom_winmain_intercept(void) {
    (void)skyrecom_winmain_gate_entry();
}
