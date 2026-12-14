#define _CRT_SECURE_NO_WARNINGS
#include "skyrecom/memory.h"
#include "skyrecom/pe_layout.h"
#include "skyrecom/tls.h"
#include "skyrecom/cpu_context.h"
#include "skyrecom/dispatcher.h"
#include "skyrecom/sync.h"
#include "skyrecom/vfs.h"
#include "skyrecom/launcher_config.h"
#include "skyrecom/window.h"
#include "skyrecom/win32_imports.h"
#include "skyrecom/winmain_interceptor.h"
#include "skyrecom/are.h"
#include "skyrecom/graphics_interface.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

extern void sub_00F568A1(void);
extern const recomp_entry_t g_skyrecom_static_dispatch_table[];
extern const uint32_t       g_skyrecom_static_dispatch_count;
extern const uint32_t       g_skyrecom_bucket_base_va;
extern const uint32_t       g_skyrecom_bucket_shift;
extern const uint32_t       g_skyrecom_bucket_count;
extern const uint32_t       g_skyrecom_dispatch_buckets[];

static int         s_allow_winmain = 0;
static int         s_enable_d3d9   = 0;
static uint32_t    s_timeout_ms    = 15000u;
static const char* s_game_dir      = "D:\\SKYRECOM LE\\The Elder Scrolls V Skyrim - Legendary Edition";
static const char* s_pe_path       = "D:\\SKYRECOM LE\\The Elder Scrolls V Skyrim - Legendary Edition\\TESV.exe.unpacked.exe";
static const char* s_trap_log      = "D:\\SKYRECOM LE\\project\\audit\\are\\m06_lab_traps.jsonl";
static int         s_halt_reached  = 0;

static void dump_cpu_trace(const SKYRECOM_CPU_CONTEXT* ctx, const char* label) {
    if (!ctx) return;
    fprintf(stderr,
            "\n[%s] TID=%u cur_func=0x%08X EAX=0x%08X EBX=0x%08X ECX=0x%08X EDX=0x%08X ESI=0x%08X EDI=0x%08X EBP=0x%08X ESP=0x%08X FS=0x%08X\n",
            label, ctx->guest_tid, ctx->cur_func,
            ctx->r_eax, ctx->r_ebx, ctx->r_ecx, ctx->r_edx,
            ctx->r_esi, ctx->r_edi, ctx->r_ebp, ctx->r_esp, ctx->fs_base);

    fprintf(stderr, "  Recent enter_trace (newest last, up to 24):\n   ");
    uint32_t e_end = ctx->enter_idx;
    uint32_t e_cnt = (e_end < 24u) ? e_end : 24u;
    for (uint32_t i = e_cnt; i > 0; --i) {
        uint32_t idx = (e_end - i) & (SKYRECOM_RECOMP_ENTER_SIZE - 1u);
        fprintf(stderr, " 0x%08X", ctx->enter_trace[idx]);
    }
    fprintf(stderr, "\n  Recent icall_trace (target <- caller, up to 16):\n");
    uint32_t i_end = ctx->icall_trace_idx;
    uint32_t i_cnt = (i_end < 16u) ? i_end : 16u;
    for (uint32_t i = i_cnt; i > 0; --i) {
        uint32_t idx = (i_end - i) & (SKYRECOM_ICALL_TRACE_SIZE - 1u);
        fprintf(stderr, "    0x%08X <- 0x%08X\n", ctx->icall_trace[idx], ctx->icall_from[idx]);
    }
    fflush(stderr);
}

static void lab_winmain_halt_cb(const skyrecom_winmain_snapshot_t* snap) {
    s_halt_reached = 1;
    fprintf(stderr,
            "[M06-LAB] WinMain gate LOCKED_HALT triggered cleanly: mode=%d blocked=%d exec_ok=%d "
            "hInst=0x%08X hPrev=0x%08X lpCmd=0x%08X ('%s') nShow=%u ret=0x%08X\n",
            snap->gate_mode_at_entry, snap->blocked_by_gate, snap->execution_success,
            snap->h_instance, snap->h_prev_instance, snap->lp_cmd_line,
            snap->cmd_line_str, snap->n_cmd_show, snap->return_address);
    fflush(stderr);
}

static void dump_d3d9_diag(void) {
    if (!s_enable_d3d9) return;
    skyrecom_graphics_diag_t gd;
    skyrecom_graphics_get_diag(&gd);
    fprintf(stderr,
            "  [D3D9_SNAP] ready=%d adapter='%s' vendor=0x%04X dev_id=0x%08X hr=0x%08X d3d9=%llu dev=%llu clear=%llu draw=%llu present=%llu err='%s'\n",
            skyrecom_graphics_is_ready(), gd.adapter_description, gd.vendor_id, gd.device_id,
            (unsigned)gd.last_hresult, (unsigned long long)gd.created_d3d9_count,
            (unsigned long long)gd.created_device_count, (unsigned long long)gd.clear_calls,
            (unsigned long long)gd.draw_calls, (unsigned long long)gd.present_calls,
            gd.last_error_detail);
}

static void lab_fatal_handler(uint32_t target_va, uint32_t caller_va, int call_kind, const char* reason) {
    const SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    ARE_CAPTURED_STATE st;
    skyrecom_are_get_last_capture(&st);
    fprintf(stderr,
            "\n[M06-LAB:FATAL] target=0x%08X caller=0x%08X kind=%d class=%s reason=%s\n",
            target_va, caller_va, call_kind, skyrecom_are_class_to_string(st.classification),
            reason ? reason : "");
    dump_cpu_trace(ctx, "FATAL_CTX");
    dump_d3d9_diag();
    skyrecom_window_snapshot_t ws;
    skyrecom_window_get_snapshot(&ws);
    if (ws.created) {
        fprintf(stderr, "  [WIN_SNAP] hwnd=0x%08X real_host=%d title='%s' %ux%u wndproc=0x%08X\n",
                ws.guest_hwnd, ws.real_host_window, ws.title, ws.width, ws.height, ws.guest_wndproc);
    }
    fflush(stderr);
    ExitProcess(10);
}

static void lab_exit_hook(uint32_t exit_code, const char* api_name) {
    fprintf(stderr, "\n[M06-LAB:GUEST_EXIT] api=%s exit_code=%u (0x%08X)\n",
            api_name ? api_name : "unknown", exit_code, exit_code);
    dump_cpu_trace(skyrecom_cpu_ctx(), "EXIT_CTX");
    dump_d3d9_diag();
    skyrecom_window_snapshot_t ws;
    skyrecom_window_get_snapshot(&ws);
    if (ws.created) {
        fprintf(stderr, "  [WIN_SNAP] hwnd=0x%08X real_host=%d title='%s' %ux%u wndproc=0x%08X\n",
                ws.guest_hwnd, ws.real_host_window, ws.title, ws.width, ws.height, ws.guest_wndproc);
    }
    skyrecom_graphics_shutdown();
    skyrecom_window_cleanup();
    fflush(stderr);
    ExitProcess(exit_code == 0 ? 0 : 20);
}

#if defined(_WIN32)
static DWORD WINAPI watchdog_thread_proc(LPVOID arg) {
    (void)arg;
    Sleep(s_timeout_ms);
    fprintf(stderr, "\n[M06-LAB:TIMEOUT] Watchdog expired after %u ms!\n", s_timeout_ms);
    dump_cpu_trace(&g_main_cpu_ctx, "MAIN_AT_TIMEOUT");
    dump_d3d9_diag();
    fflush(stderr);
    ExitProcess(124);
    return 0;
}

static LONG WINAPI lab_unhandled_exception(EXCEPTION_POINTERS* ep) {
    uint32_t code = (uint32_t)ep->ExceptionRecord->ExceptionCode;
    uintptr_t rip = (uintptr_t)ep->ExceptionRecord->ExceptionAddress;
    uintptr_t fault = (ep->ExceptionRecord->NumberParameters >= 2) ? (uintptr_t)ep->ExceptionRecord->ExceptionInformation[1] : 0u;
    uintptr_t base = (uintptr_t)g_mem_base;
    int64_t rel_fault = (fault >= base && fault < base + 0x100000000ULL) ? (int64_t)(fault - base) : -1;
    fprintf(stderr,
            "\n[M06-LAB:CRASH] exception=0x%08X rip=0x%p fault_host=0x%p guest_va=%s0x%08llX\n",
            code, (void*)rip, (void*)fault,
            (rel_fault >= 0) ? "" : "(non-guest) ",
            (unsigned long long)((rel_fault >= 0) ? (uint64_t)rel_fault : (uint64_t)fault));
    dump_cpu_trace(skyrecom_cpu_ctx(), "CRASH_CTX");
    dump_d3d9_diag();
    const SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
    if (ctx && rel_fault >= 0) {
        fprintf(stderr, "  Stack dump around ESP=0x%08X:\n", ctx->r_esp);
        for (uint32_t off = 0; off < 0x100u; off += 4u) {
            uint32_t* p = (uint32_t*)guest_to_host_checked(ctx->r_esp + off, 4u, 0);
            if (!p) continue;
            uint32_t v = *p;
            const char* s = (const char*)guest_to_host_checked(v, 32u, 0);
            char asc[48] = {0};
            if (s) {
                int ok = 1;
                size_t k = 0;
                for (; k < 40 && s[k]; ++k) {
                    unsigned char c = (unsigned char)s[k];
                    if (c < 0x20 || c > 0x7E) { ok = 0; break; }
                    asc[k] = (char)c;
                }
                if (!ok || k < 3 || s[k] != '\0') asc[0] = '\0';
            }
            fprintf(stderr, "    [ESP+0x%02X] = 0x%08X%s%s\n", off, v, asc[0] ? " -> \"" : "", asc[0] ? asc : "");
        }
    }
    fflush(stderr);
    return EXCEPTION_EXECUTE_HANDLER;
}
#endif

int main(int argc, char** argv) {
    int launcher_workspace = 0;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--allow-winmain") == 0) {
            s_allow_winmain = 1;
        } else if (strcmp(argv[i], "--enable-d3d9") == 0) {
            s_enable_d3d9 = 1;
        } else if (strcmp(argv[i], "--timeout-ms") == 0 && i + 1 < argc) {
            s_timeout_ms = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--launcher-workspace") == 0) {
            launcher_workspace = 1;
        } else if (strcmp(argv[i], "--game-dir") == 0 && i + 1 < argc) {
            s_game_dir = argv[++i];
        } else if (strcmp(argv[i], "--pe-path") == 0 && i + 1 < argc) {
            s_pe_path = argv[++i];
        } else if (strcmp(argv[i], "--trap-log") == 0 && i + 1 < argc) {
            s_trap_log = argv[++i];
        }
    }

    fprintf(stderr, "=== SKYRECOM LE M06 DESKTOP LAB (allow_winmain=%d, timeout_ms=%u) ===\n",
            s_allow_winmain, s_timeout_ms);

    if (skyrecom_memory_init() != 0) return 1;
    if (skyrecom_tls_system_init() != 0) return 1;
    if (skyrecom_dispatcher_init() != 0) return 1;
    skyrecom_dispatcher_set_static_table(
        g_skyrecom_static_dispatch_table,
        g_skyrecom_static_dispatch_count,
        g_skyrecom_dispatch_buckets,
        g_skyrecom_bucket_base_va,
        g_skyrecom_bucket_shift,
        g_skyrecom_bucket_count);
    if (skyrecom_sync_init() != 0) return 1;
    if (skyrecom_vfs_init(s_game_dir) != 0) return 1;
    if (skyrecom_win32_imports_init() != 0) return 1;
    skyrecom_are_init(s_trap_log);
    if (launcher_workspace) {
        char err[256] = {0};
        if (skyrecom_launcher_ensure_workspace(s_game_dir, err, sizeof(err)) != 0 ||
            skyrecom_launcher_bind_runtime_paths(s_game_dir) != 0) {
            fprintf(stderr, "[M06-LAB] Launcher workspace failed: %s\n", err);
            return 1;
        }
    } else {
        skyrecom_vfs_set_user_root("D:\\SKYRECOM LE\\project\\lab_userdata");
    }
    skyrecom_set_fatal_handler(lab_fatal_handler);
    skyrecom_win32_set_exit_hook(lab_exit_hook);

    skyrecom_win32_set_paths("C:\\TESV.exe", "C:\\", "\"TESV.exe\"");

#if defined(_WIN32)
    if (s_enable_d3d9) {
        HMODULE hm_d3d9 = LoadLibraryA("d3d9.dll");
        if (!hm_d3d9) {
            fprintf(stderr, "[M06-LAB] Failed to load host d3d9.dll!\n");
            return 1;
        }
        pfn_Direct3DCreate9 p_c9 = (pfn_Direct3DCreate9)GetProcAddress(hm_d3d9, "Direct3DCreate9");
        pfn_D3DPERF_SetOptions p_perf = (pfn_D3DPERF_SetOptions)GetProcAddress(hm_d3d9, "D3DPERF_SetOptions");
        if (skyrecom_graphics_bind_provider(p_c9, NULL, p_perf) != 0 ||
            skyrecom_graphics_init(GRAPHICS_BACKEND_MALVYR_9) != 0) {
            fprintf(stderr, "[M06-LAB] skyrecom_graphics_init failed!\n");
            return 1;
        }
        fprintf(stderr, "[M06-LAB] Host D3D9 COM ABI bridge enabled (ready=%d).\n", skyrecom_graphics_is_ready());
    }
#endif

    if (skyrecom_pe_load_image(s_pe_path) != 0) {
        fprintf(stderr, "[M06-LAB] Failed to load PE image '%s'\n", s_pe_path);
        return 1;
    }

    /* Official guest main stack 0x00100000..0x00200000 */
    uint32_t stack_va = skyrecom_virtual_alloc(0x00100000u, 0x00100000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (stack_va != 0x00100000u) {
        fprintf(stderr, "[M06-LAB] Failed to allocate guest main stack\n");
        return 1;
    }
    WIN32_TEB32* teb = skyrecom_create_thread_teb(1u, 0x00200000u, 0x00100000u);
    if (!teb) {
        fprintf(stderr, "[M06-LAB] Failed to create main TEB\n");
        return 1;
    }

    uint32_t init_esp = 0x001FFFF0u;
    *(uint32_t*)guest_to_host(init_esp) = 0xDEAD0000u;
    skyrecom_cpu_ctx_init(&g_main_cpu_ctx, 1u, teb->Self, init_esp);
    g_main_cpu_ctx.cur_func = SKYRECOM_PE_ENTRYPOINT_VA;

    skyrecom_dispatcher_stats_t dstats;
    skyrecom_dispatcher_get_stats(&dstats);
    fprintf(stderr, "[M06-LAB] Dispatcher ready: static=%u imports=%u\n",
            dstats.static_func_count, dstats.import_count);

    if (s_allow_winmain) {
        fprintf(stderr, "[M06-LAB] EXPLICIT AUTHORIZED UNLOCK: SKYRECOM_WINMAIN_GATE_ALLOW_EXEC\n");
        skyrecom_winmain_set_gate_mode(SKYRECOM_WINMAIN_GATE_ALLOW_EXEC);
    } else {
        fprintf(stderr, "[M06-LAB] Default WinMain gate: SKYRECOM_WINMAIN_GATE_LOCKED_HALT\n");
        skyrecom_winmain_set_gate_mode(SKYRECOM_WINMAIN_GATE_LOCKED_HALT);
        skyrecom_winmain_arm_halt_jmp(1);
        skyrecom_winmain_set_halt_callback(lab_winmain_halt_cb);
    }

#if defined(_WIN32)
    SetUnhandledExceptionFilter(lab_unhandled_exception);
    if (s_timeout_ms > 0u) {
        CreateThread(NULL, 0, watchdog_thread_proc, NULL, 0, NULL);
    }
#endif

    if (!s_allow_winmain && setjmp(g_winmain_halt_jmp) != 0) {
        lab_winmain_halt_cb(&g_winmain_snapshot);
        fprintf(stderr, "[M06-LAB] Bootstrap revalidated cleanly up to WinMain boundary!\n");
        skyrecom_winmain_set_gate_mode(SKYRECOM_WINMAIN_GATE_LOCKED_HALT);
        return 0;
    }

    fprintf(stderr, "[M06-LAB] Entering PE EntryPoint sub_00F568A1...\n");
    fflush(stderr);
    sub_00F568A1();

    fprintf(stderr, "[M06-LAB] sub_00F568A1 returned! EAX=0x%08X winmain_reached=%d\n",
            g_main_cpu_ctx.r_eax, g_winmain_reached);
    skyrecom_winmain_set_gate_mode(SKYRECOM_WINMAIN_GATE_LOCKED_HALT);
    skyrecom_window_cleanup();
    return 0;
}
