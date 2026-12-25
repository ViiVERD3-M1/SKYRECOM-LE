#include <jni.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>
#include <android/log.h>

#include "skyrecom/memory.h"
#include "skyrecom/tls.h"
#include "skyrecom/cpu_context.h"
/* OPT-02: g_skyrecom_tp_map is visibility("hidden") inside libTESV.so for zero-GOT AOT prologues;
 * cross-DSO host calls (cold boot/JNI setup only) route through exported skyrecom_get_cpu_ctx_slow(). */
#define skyrecom_cpu_ctx() skyrecom_get_cpu_ctx_slow()
#include "skyrecom/dispatcher.h"
#include "skyrecom/sync.h"
#include "skyrecom/vfs.h"
#include "skyrecom/window.h"
#include "skyrecom/bink.h"
#include "skyrecom/input.h"
#include "skyrecom/audio.h"
#include "skyrecom/win32_imports.h"
#include "skyrecom/pe_layout.h"
#include "skyrecom/winmain_interceptor.h"
#include "skyrecom/are.h"
#include "skyrecom/graphics_interface.h"
#include "skyrecom/d3d9_guest_abi.h"
#include "skyrecom/launcher_config.h"
#include "skyrecom/skse_bridge.h"
#include "skyrecom/pe_dll_loader.h"
#include "skyrecom/win32_pe_bridges.h"
#include "skyrecom/x86_vm.h"
#include "skyrecom/x86_jit_arm64.h"
#include "skyrecom/text_patch_tracker.h"

#include <pthread.h>
#include <malloc.h>
#include <setjmp.h>
#include <signal.h>
#include <ucontext.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <dlfcn.h>
#include <sys/auxv.h>
#include <sys/system_properties.h>
#include <sys/syscall.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <SDL3/SDL.h>
#include <adrenotools/driver.h>

typedef void (*pfn_m9_set_vulkan_lib_t)(void* handle);
typedef void* (*pfn_m9_get_vulkan_lib_t)(void);
static void*                        s_adrenotools_vk_handle = NULL;
static graphics_backend_type_t      s_active_graphics_backend = GRAPHICS_BACKEND_MALVYR_9;
static int                          s_malvyr_trace_unsupported = 0;
static void*                        s_held_android_native_window = NULL;
static ANativeWindow*               s_acquired_android_window = NULL;
static pthread_mutex_t              s_window_lifecycle_mtx = PTHREAD_MUTEX_INITIALIZER;
static volatile int                 s_app_surface_paused = 0;
static volatile int                 s_surface_lifecycle_bound = 0;

static char s_pgo_dump_path[640] = {0};
static int  s_pgo_dump_count     = 0;

static void maybe_dump_pgo_profile(const char* reason) {
    typedef int (*pfn_pgo_active_t)(void);
    typedef int (*pfn_pgo_dump_t)(const char*);
    static int s_resolved = 0;
    static pfn_pgo_active_t s_pfn_active = NULL;
    static pfn_pgo_dump_t   s_pfn_dump   = NULL;
    if (!s_resolved) {
        s_pfn_active = (pfn_pgo_active_t)dlsym(RTLD_DEFAULT, "skyrecom_pgo_is_active");
        s_pfn_dump   = (pfn_pgo_dump_t)dlsym(RTLD_DEFAULT, "skyrecom_pgo_dump_file");
        s_resolved   = 1;
    }
    if (!s_pfn_active || !s_pfn_dump || !s_pfn_active() || !s_pgo_dump_path[0]) return;
    int rc = s_pfn_dump(s_pgo_dump_path);
    struct stat st;
    unsigned long long sz = (stat(s_pgo_dump_path, &st) == 0) ? (unsigned long long)st.st_size : 0ULL;
    s_pgo_dump_count++;
    __android_log_print(ANDROID_LOG_INFO, "SKYRECOM_M08",
                        "SKYRECOM_PGO: dump #%d (%s) -> '%s' rc=%d size=%llu bytes",
                        s_pgo_dump_count, reason ? reason : "periodic", s_pgo_dump_path, rc, sz);
}

static void host_detach_android_window_sync(void) {
    maybe_dump_pgo_profile("pause");
    pthread_mutex_lock(&s_window_lifecycle_mtx);
    __atomic_store_n(&s_app_surface_paused, 1, __ATOMIC_RELEASE);
    skyrecom_input_release_all_on_focus_lost();
    /* Synchronously drains MalvyrCS & destroys VkSwapchainKHR/VkSurfaceKHR BEFORE releasing ANativeWindow* */
    skyrecom_graphics_set_native_window(NULL);
    if (s_acquired_android_window) {
        ANativeWindow_release(s_acquired_android_window);
        s_acquired_android_window = NULL;
    }
    s_held_android_native_window = NULL;
    pthread_mutex_unlock(&s_window_lifecycle_mtx);
}
static struct sigaction             s_prev_sigsegv_act;
static struct sigaction             s_prev_sigabrt_act;
static struct sigaction             s_prev_sigbus_act;
static struct sigaction             s_prev_sigill_act;
static struct sigaction             s_prev_sigfpe_act;
static char                         s_session_log_path[640] = {0};
static int                          s_active_mod_plugin_count = 0;
static uint32_t                     s_app_max_tex_dim = 1024u;
static void host_ram_saver_trim(int urgency);

static const char* classify_fault_source(const char* dso_path, const char* sym, uintptr_t fault_addr, uint32_t* out_guest_va) {
    uintptr_t gbase_any = (uintptr_t)g_mem_base;
    uint32_t resolved_gva = 0u;
    if (gbase_any != 0u && fault_addr >= gbase_any && fault_addr < (gbase_any + (uintptr_t)0x100000000ULL)) {
        resolved_gva = (uint32_t)(fault_addr - gbase_any);
    }
    if (out_guest_va) *out_guest_va = resolved_gva;
    const char* base = dso_path ? strrchr(dso_path, '/') : NULL;
    const char* name = base ? (base + 1) : (dso_path ? dso_path : "");

    if (strstr(name, "vulkan") || strstr(name, "malvyr") || strstr(name, "mali") ||
        strstr(name, "adreno") || strstr(name, "freedreno") || strstr(name, "panfrost") ||
        strstr(name, "panvk")  || strstr(name, "turnip") || strstr(name, "GLES") ||
        strstr(name, "EGL")    || strstr(name, "gsl") || strstr(name, "hook_impl")) {
        return "PORT_GPU_DRIVER_BUG (Vulkan/MALVYR9/GPU Driver)";
    }
    if (strstr(name, "FAudio") || strstr(name, "avcodec") || strstr(name, "avutil") ||
        strstr(name, "bink")   || strstr(name, "SDL3")) {
        return "PORT_AUDIO_VIDEO_BUG (Audio/Video/SDL3)";
    }
    if (strstr(name, "skyrecom_m08_host") || strstr(name, "skyrecom_skse") ||
        strstr(name, "skyrecom_archive")) {
        return "PORT_RUNTIME_HLE_BUG (Host/SKSE/Archive Bridge)";
    }
    if (strstr(name, "libTESV.so")) {
        if (sym && (strncmp(sym, "skyrecom_", 9) == 0 || strncmp(sym, "bridge_", 7) == 0 ||
                    strncmp(sym, "recomp_", 7) == 0)) {
            return "PORT_RUNTIME_HLE_BUG (Win32 HLE / Runtime)";
        }
        uintptr_t gbase = (uintptr_t)g_mem_base;
        if (gbase != 0u && fault_addr >= gbase && fault_addr < (gbase + (uintptr_t)0x100000000ULL)) {
            uint32_t gva = (uint32_t)(fault_addr - gbase);
            if (out_guest_va) *out_guest_va = gva;
            if (gva < 0x00010000u) {
                return (s_active_mod_plugin_count > 0)
                    ? "GAME_OR_MOD_BUG (Guest NULL/Low-Page Dereference with Active Mods)"
                    : "GAME_OR_PORT_BUG (Guest NULL/Low-Page Dereference in AOT Code)";
            }
            return (s_active_mod_plugin_count > 0)
                ? "GAME_OR_MOD_BUG (Invalid Guest Memory Access with Active Mods)"
                : "PORT_OR_GAME_BUG (Invalid Guest Memory Access in AOT Code)";
        }
        return "PORT_AOT_OR_MEM_BUG (Host Address Fault inside libTESV.so)";
    }
    return "SYSTEM_OR_PORT_BUG (External/Bionic Library Fault)";
}

static void skyrecom_session_crash_handler(int sig, siginfo_t* info, void* uctx_raw) {
    ucontext_t* uc = (ucontext_t*)uctx_raw;
#if defined(__aarch64__)
    /* Async-signal-safe Win32 SEH hardware Access Violation recovery for PE32-JIT:
     * When guest x86 code inside __try/__except (e.g. Themis_OAR Mem::SafeRead) faults on an
     * invalid guest address, redirect PC to s_exit_stub_w returning SKYRECOM_JIT_FAULT_SENTINEL
     * so vm_run_core dispatches STATUS_ACCESS_VIOLATION (0xC0000005) cleanly on the normal stack. */
    if (sig == SIGSEGV && uc != NULL) {
        uintptr_t gbase = (uintptr_t)g_mem_base;
        uintptr_t faddr = info ? (uintptr_t)info->si_addr : 0u;
        uintptr_t exit_pc = skyrecom_jit_get_fault_exit_pc((uintptr_t)uc->uc_mcontext.pc);
        if (exit_pc != 0u && gbase != 0u && faddr >= gbase && faddr < (gbase + (uintptr_t)0x100000000ULL)) {
            SKYRECOM_CPU_CONTEXT* fctx = (SKYRECOM_CPU_CONTEXT*)(uintptr_t)uc->uc_mcontext.regs[27];
            uint32_t teb_va = fctx ? (fctx->fs_base ? fctx->fs_base : fctx->teb_va) : 0u;
            if (teb_va >= SKYRECOM_MIN_VALID_VA && skyrecom_memory_is_readable(teb_va, 4u)) {
                uint32_t seh_head = *(const uint32_t*)(gbase + (uintptr_t)teb_va);
                if (seh_head >= SKYRECOM_MIN_VALID_VA && seh_head != 0xFFFFFFFFu) {
                    uint32_t blk_eip = 0u, blk_off = 0u;
                    skyrecom_jit_find_eip_for_pc((uintptr_t)uc->uc_mcontext.pc, &blk_eip, &blk_off);
                    skyrecom_jit_record_fault(fctx, blk_eip, (uint32_t)(faddr - gbase));
                    uc->uc_mcontext.regs[0] = (uint64_t)SKYRECOM_JIT_FAULT_SENTINEL;
                    uc->uc_mcontext.pc      = (uint64_t)exit_pc;
                    return;
                }
            }
        }
    }
#endif
    uintptr_t pc = 0, lr = 0, sp = 0;
#if defined(__aarch64__)
    if (uc) {
        pc = (uintptr_t)uc->uc_mcontext.pc;
        lr = (uintptr_t)uc->uc_mcontext.regs[30];
        sp = (uintptr_t)uc->uc_mcontext.sp;
    }
#endif
    uintptr_t fault_addr = info ? (uintptr_t)info->si_addr : 0;
    Dl_info dli_pc, dli_lr;
    memset(&dli_pc, 0, sizeof(dli_pc));
    memset(&dli_lr, 0, sizeof(dli_lr));
    dladdr((void*)pc, &dli_pc);
    dladdr((void*)lr, &dli_lr);
    uintptr_t pc_off = dli_pc.dli_fbase ? (pc - (uintptr_t)dli_pc.dli_fbase) : 0;
    uintptr_t lr_off = dli_lr.dli_fbase ? (lr - (uintptr_t)dli_lr.dli_fbase) : 0;

    uint32_t guest_fault_va = 0u;
    uintptr_t gbase = (uintptr_t)g_mem_base;
    if (gbase != 0u && fault_addr >= gbase && fault_addr < (gbase + (uintptr_t)0x100000000ULL)) {
        guest_fault_va = (uint32_t)(fault_addr - gbase);
    }
    uint32_t jit_blk_eip = 0u, jit_blk_off = 0u;
    int in_jit = skyrecom_jit_find_eip_for_pc(pc, &jit_blk_eip, &jit_blk_off);
    const char* likely_cause = in_jit
        ? "PE32_MOD_OR_VM_FAULT (Guest Memory Access Inside SKYRECOM-PE32-JIT)"
        : classify_fault_source(dli_pc.dli_fname, dli_pc.dli_sname, fault_addr, &guest_fault_va);
    SKYRECOM_CPU_CONTEXT* gctx = skyrecom_get_cpu_ctx_slow();

    uint32_t r_eax = gctx ? gctx->r_eax : 0u, r_ecx = gctx ? gctx->r_ecx : 0u;
    uint32_t r_edx = gctx ? gctx->r_edx : 0u, r_ebx = gctx ? gctx->r_ebx : 0u;
    uint32_t r_esp = gctx ? gctx->r_esp : 0u, r_ebp = gctx ? gctx->r_ebp : 0u;
    uint32_t r_esi = gctx ? gctx->r_esi : 0u, r_edi = gctx ? gctx->r_edi : 0u;
    uint32_t r_efl = 0u, r_pf = 0u, r_x9 = 0u, r_x10 = 0u, r_x11 = 0u;
#if defined(__aarch64__)
    if (in_jit && uc) {
        r_eax = (uint32_t)uc->uc_mcontext.regs[19];
        r_ecx = (uint32_t)uc->uc_mcontext.regs[20];
        r_edx = (uint32_t)uc->uc_mcontext.regs[21];
        r_ebx = (uint32_t)uc->uc_mcontext.regs[22];
        r_esp = (uint32_t)uc->uc_mcontext.regs[23];
        r_ebp = (uint32_t)uc->uc_mcontext.regs[24];
        r_esi = (uint32_t)uc->uc_mcontext.regs[25];
        r_edi = (uint32_t)uc->uc_mcontext.regs[26];
        r_efl = (uint32_t)uc->uc_mcontext.regs[14];
        r_pf  = (uint32_t)uc->uc_mcontext.regs[13];
        r_x9  = (uint32_t)uc->uc_mcontext.regs[9];
        r_x10 = (uint32_t)uc->uc_mcontext.regs[10];
        r_x11 = (uint32_t)uc->uc_mcontext.regs[11];
    }
#endif

    __android_log_print(ANDROID_LOG_ERROR, "SKYRECOM_HOST",
         "SKYRECOM_CRASH sig=%d cause=[%s] fault=%p(gva=0x%08X) pc=%p(%s+0x%lx %s) jit_eip=0x%08X(+0x%X) lr=%p(%s+0x%lx %s) guest_fn=0x%08X",
         sig, likely_cause, (void*)fault_addr, guest_fault_va,
         (void*)pc, dli_pc.dli_fname ? dli_pc.dli_fname : "?", (unsigned long)pc_off,
         dli_pc.dli_sname ? dli_pc.dli_sname : "?",
         jit_blk_eip, jit_blk_off,
         (void*)lr, dli_lr.dli_fname ? dli_lr.dli_fname : "?", (unsigned long)lr_off,
         dli_lr.dli_sname ? dli_lr.dli_sname : "?",
         gctx ? gctx->cur_func : 0u);

    if (s_session_log_path[0]) {
        fflush(stderr);
        int fd = open(s_session_log_path, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd >= 0) {
            uint32_t fb = 0u, fs = 0u, fp = 0u, ab = 0u, as = 0u, ap = 0u;
            int fc = 0, ac = 0;
            int f_ok = guest_fault_va ? skyrecom_memory_describe_va_lockfree(guest_fault_va, &fb, &fs, &fp, &fc) : 0;
            int a_ok = (r_eax >= SKYRECOM_MIN_VALID_VA) ? skyrecom_memory_describe_va_lockfree(r_eax, &ab, &as, &ap, &ac) : 0;
            dprintf(fd,
                "\n=== CRASH REPORT ===\n"
                "Signal           : %d (si_code=%d)\n"
                "Likely Cause     : %s\n"
                "Fault Address    : %p (guest_va=0x%08X)\n"
                "ARM64 PC         : %p (%s + 0x%lx | sym=%s)\n"
                "ARM64 LR         : %p (%s + 0x%lx | sym=%s)\n"
                "ARM64 SP         : %p\n"
                "Guest Context    : cur_func=0x%08X jit=%d jit_blk_eip=0x%08X(+0x%X) active_mods=%d\n"
                "Guest Regs       : EAX=0x%08X ECX=0x%08X EDX=0x%08X EBX=0x%08X ESP=0x%08X EBP=0x%08X ESI=0x%08X EDI=0x%08X\n"
                "JIT Scratch      : EFLAGS=0x%08X PF_RES=0x%08X X9=0x%08X X10=0x%08X X11=0x%08X\n"
                "MemRegion(fault) : hit=%d base=0x%08X size=0x%08X prot=0x%X commit=%d\n"
                "MemRegion(EAX)   : hit=%d base=0x%08X size=0x%08X prot=0x%X commit=%d\n",
                sig, info ? info->si_code : 0,
                likely_cause,
                (void*)fault_addr, guest_fault_va,
                (void*)pc, dli_pc.dli_fname ? dli_pc.dli_fname : "?", (unsigned long)pc_off,
                dli_pc.dli_sname ? dli_pc.dli_sname : "?",
                (void*)lr, dli_lr.dli_fname ? dli_lr.dli_fname : "?", (unsigned long)lr_off,
                dli_lr.dli_sname ? dli_lr.dli_sname : "?",
                (void*)sp,
                gctx ? gctx->cur_func : 0u, in_jit, jit_blk_eip, jit_blk_off, s_active_mod_plugin_count,
                r_eax, r_ecx, r_edx, r_ebx, r_esp, r_ebp, r_esi, r_edi,
                r_efl, r_pf, r_x9, r_x10, r_x11,
                f_ok, fb, fs, fp, fc,
                a_ok, ab, as, ap, ac);
            if (r_eax >= SKYRECOM_MIN_VALID_VA && skyrecom_memory_is_readable(r_eax, 32u)) {
                const uint32_t* p = (const uint32_t*)(gbase + (uintptr_t)r_eax);
                dprintf(fd, "Mem[EAX+0..31]   : %08X %08X %08X %08X %08X %08X %08X %08X\n",
                        p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7]);
            }
            if (r_esp >= SKYRECOM_MIN_VALID_VA && skyrecom_memory_is_readable(r_esp, 64u)) {
                const uint32_t* sp32 = (const uint32_t*)(gbase + (uintptr_t)r_esp);
                dprintf(fd, "Stack[ESP+0..31] : %08X %08X %08X %08X %08X %08X %08X %08X\n",
                        sp32[0], sp32[1], sp32[2], sp32[3], sp32[4], sp32[5], sp32[6], sp32[7]);
                dprintf(fd, "Stack[ESP+32..63]: %08X %08X %08X %08X %08X %08X %08X %08X\n",
                        sp32[8], sp32[9], sp32[10], sp32[11], sp32[12], sp32[13], sp32[14], sp32[15]);
            }
            if (r_ebp >= SKYRECOM_MIN_VALID_VA && skyrecom_memory_is_readable(r_ebp, 32u)) {
                const uint32_t* bp32 = (const uint32_t*)(gbase + (uintptr_t)r_ebp);
                dprintf(fd, "Frame[EBP+0..31] : %08X %08X %08X %08X %08X %08X %08X %08X\n",
                        bp32[0], bp32[1], bp32[2], bp32[3], bp32[4], bp32[5], bp32[6], bp32[7]);
            }
            {
                char tname[32] = {0};
                prctl(PR_GET_NAME, tname, 0, 0, 0);
                dprintf(fd, "Thread           : name='%s' guest_tid=%u\n", tname, gctx ? gctx->guest_tid : 0u);
            }
            if (jit_blk_eip >= SKYRECOM_MIN_VALID_VA && skyrecom_memory_is_readable(jit_blk_eip, 32u)) {
                const uint8_t* cb = (const uint8_t*)(gbase + (uintptr_t)jit_blk_eip);
                dprintf(fd, "Code[blk_eip]    : %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X "
                            "%02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X\n",
                        cb[0],cb[1],cb[2],cb[3],cb[4],cb[5],cb[6],cb[7],
                        cb[8],cb[9],cb[10],cb[11],cb[12],cb[13],cb[14],cb[15],
                        cb[16],cb[17],cb[18],cb[19],cb[20],cb[21],cb[22],cb[23],
                        cb[24],cb[25],cb[26],cb[27],cb[28],cb[29],cb[30],cb[31]);
            }
            close(fd);
        }
    }
    struct sigaction* prev = &s_prev_sigsegv_act;
    if (sig == SIGABRT) prev = &s_prev_sigabrt_act;
    else if (sig == SIGBUS) prev = &s_prev_sigbus_act;
    else if (sig == SIGILL) prev = &s_prev_sigill_act;
    else if (sig == SIGFPE) prev = &s_prev_sigfpe_act;
    sigaction(sig, prev, NULL);
    raise(sig);
}

static int s_crash_handlers_installed = 0;

static void install_session_crash_handlers(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = skyrecom_session_crash_handler;
    /* Keep SIGSEGV persistent (no SA_RESETHAND) so repeated Win32 __try/__except probes in PE32-JIT
     * can recover cleanly; fatal unrecovered faults still restore s_prev_sigsegv_act before raise(). */
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigaction(SIGSEGV, &sa, &s_prev_sigsegv_act);
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESETHAND;
    sigaction(SIGABRT, &sa, &s_prev_sigabrt_act);
    sigaction(SIGBUS,  &sa, &s_prev_sigbus_act);
    sigaction(SIGILL,  &sa, &s_prev_sigill_act);
    sigaction(SIGFPE,  &sa, &s_prev_sigfpe_act);
    s_crash_handlers_installed = 1;
}

static void restore_session_crash_handlers(void) {
    if (!s_crash_handlers_installed) return;
    s_crash_handlers_installed = 0;
    sigaction(SIGSEGV, &s_prev_sigsegv_act, NULL);
    sigaction(SIGABRT, &s_prev_sigabrt_act, NULL);
    sigaction(SIGBUS,  &s_prev_sigbus_act, NULL);
    sigaction(SIGILL,  &s_prev_sigill_act, NULL);
    sigaction(SIGFPE,  &s_prev_sigfpe_act, NULL);
}

/* On-demand zero-idle-overhead ARM64 PC sampling profiler for Main thread.
 * Triggered ONLY when <root>/SKYRECOM/Recomp/Logs/profile_main.flag exists. */
#define SKYRECOM_PROF_MAX_SAMPLES 400
static volatile int       s_prof_armed = 0;
static volatile int       s_prof_count = 0;
static uintptr_t          s_prof_pcs[SKYRECOM_PROF_MAX_SAMPLES];
static uintptr_t          s_prof_lrs[SKYRECOM_PROF_MAX_SAMPLES];

static void skyrecom_prof_sig_handler(int sig, siginfo_t* info, void* uctx_raw) {
    (void)sig; (void)info;
    if (!__atomic_load_n(&s_prof_armed, __ATOMIC_ACQUIRE)) return;
    int idx = __atomic_fetch_add(&s_prof_count, 1, __ATOMIC_RELAXED);
    if (idx < 0 || idx >= SKYRECOM_PROF_MAX_SAMPLES) return;
    ucontext_t* uc = (ucontext_t*)uctx_raw;
#if defined(__aarch64__)
    s_prof_pcs[idx] = uc ? (uintptr_t)uc->uc_mcontext.pc : 0u;
    s_prof_lrs[idx] = uc ? (uintptr_t)uc->uc_mcontext.regs[30] : 0u;
#else
    (void)uc;
    s_prof_pcs[idx] = 0u;
    s_prof_lrs[idx] = 0u;
#endif
}

static void maybe_run_ondemand_main_profile(const char* root, int main_tid) {
    if (!root || !*root || main_tid <= 0) return;
    char flag_path[640], out_path[640];
    snprintf(flag_path, sizeof(flag_path), "%s/SKYRECOM/Recomp/Logs/profile_main.flag", root);
    if (access(flag_path, F_OK) != 0) return;
    unlink(flag_path);

    static int s_prof_sig_installed = 0;
    if (!s_prof_sig_installed) {
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_sigaction = skyrecom_prof_sig_handler;
        sa.sa_flags = SA_SIGINFO | SA_RESTART;
        sigaction(SIGPROF, &sa, NULL);
        s_prof_sig_installed = 1;
    }

    skyrecom_graphics_diag_t g0, g1;
    skyrecom_dispatcher_stats_t d0, d1;
    uint64_t vr0 = 0, vb0 = 0, vr1 = 0, vb1 = 0;
    skyrecom_graphics_get_diag(&g0);
    skyrecom_dispatcher_get_stats(&d0);
    skyrecom_vfs_get_io_stats(&vr0, &vb0);
    uint64_t ic0 = __atomic_load_n(&g_main_cpu_ctx.icall_count, __ATOMIC_RELAXED);
    uint64_t t0_ms = SDL_GetTicks();

    __atomic_store_n(&s_prof_count, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&s_prof_armed, 1, __ATOMIC_RELEASE);
    pid_t pid = getpid();
    for (int i = 0; i < SKYRECOM_PROF_MAX_SAMPLES; ++i) {
        syscall(SYS_tgkill, pid, main_tid, SIGPROF);
        struct timespec ts = { 0, 5000000L }; /* 5ms -> 2.0s window */
        nanosleep(&ts, NULL);
    }
    __atomic_store_n(&s_prof_armed, 0, __ATOMIC_RELEASE);

    uint64_t t1_ms = SDL_GetTicks();
    skyrecom_graphics_get_diag(&g1);
    skyrecom_dispatcher_get_stats(&d1);
    skyrecom_vfs_get_io_stats(&vr1, &vb1);
    uint64_t ic1 = __atomic_load_n(&g_main_cpu_ctx.icall_count, __ATOMIC_RELAXED);

    int total = __atomic_load_n(&s_prof_count, __ATOMIC_ACQUIRE);
    if (total > SKYRECOM_PROF_MAX_SAMPLES) total = SKYRECOM_PROF_MAX_SAMPLES;
    if (total < 0) total = 0;

    typedef struct { uintptr_t pc; uintptr_t lr; int cnt; } prof_bin_t;
    prof_bin_t bins[SKYRECOM_PROF_MAX_SAMPLES];
    int nbins = 0;
    for (int i = 0; i < total; ++i) {
        uintptr_t p = s_prof_pcs[i] & ~(uintptr_t)0x3Fu; /* 64-byte instruction bucket */
        int found = -1;
        for (int b = 0; b < nbins; ++b) {
            if (bins[b].pc == p) { bins[b].cnt++; found = b; break; }
        }
        if (found < 0 && nbins < SKYRECOM_PROF_MAX_SAMPLES) {
            bins[nbins].pc = p;
            bins[nbins].lr = s_prof_lrs[i];
            bins[nbins].cnt = 1;
            nbins++;
        }
    }
    for (int i = 0; i < nbins; ++i) {
        for (int j = i + 1; j < nbins; ++j) {
            if (bins[j].cnt > bins[i].cnt) {
                prof_bin_t tmp = bins[i]; bins[i] = bins[j]; bins[j] = tmp;
            }
        }
    }

    uint64_t dt_ms = (t1_ms > t0_ms) ? (t1_ms - t0_ms) : 1u;
    uint64_t d_pres = g1.present_calls - g0.present_calls;
    uint64_t d_draw = g1.draw_calls - g0.draw_calls;
    uint64_t d_clr  = g1.clear_calls - g0.clear_calls;
    uint64_t d_lkp  = d1.total_lookups - d0.total_lookups;
    uint64_t d_ic   = ic1 - ic0;
    uint64_t d_vr   = vr1 - vr0;
    uint64_t d_vb   = vb1 - vb0;
    double fps = (double)d_pres * 1000.0 / (double)dt_ms;

    snprintf(out_path, sizeof(out_path), "%s/SKYRECOM/Recomp/Logs/main_profile.txt", root);
    FILE* fp = fopen(out_path, "w");
    if (fp) {
        fprintf(fp, "=== SKYRECOM MAIN THREAD PC PROFILE (dt=%llums samples=%d tid=%d) ===\n",
                (unsigned long long)dt_ms, total, main_tid);
        fprintf(fp, "FPS=%.2f | presents=%llu | draws=%llu (%.1f/f) | clears=%llu | lookups=%llu (%.1f/f) | icalls=%llu (%.1f/f) | vfs_reads=%llu (%llu KB)\n\n",
                fps, (unsigned long long)d_pres, (unsigned long long)d_draw,
                d_pres ? (double)d_draw / (double)d_pres : 0.0,
                (unsigned long long)d_clr, (unsigned long long)d_lkp,
                d_pres ? (double)d_lkp / (double)d_pres : 0.0,
                (unsigned long long)d_ic,
                d_pres ? (double)d_ic / (double)d_pres : 0.0,
                (unsigned long long)d_vr, (unsigned long long)(d_vb / 1024u));
        int limit = (nbins < 35) ? nbins : 35;
        for (int i = 0; i < limit; ++i) {
            Dl_info di, li;
            memset(&di, 0, sizeof(di));
            memset(&li, 0, sizeof(li));
            int ok_pc = dladdr((void*)bins[i].pc, &di);
            int ok_lr = dladdr((void*)bins[i].lr, &li);
            const char* p_lib = (ok_pc && di.dli_fname) ? strrchr(di.dli_fname, '/') : NULL;
            p_lib = p_lib ? (p_lib + 1) : ((ok_pc && di.dli_fname) ? di.dli_fname : "?");
            uintptr_t p_off = (ok_pc && di.dli_fbase) ? (bins[i].pc - (uintptr_t)di.dli_fbase) : bins[i].pc;
            const char* p_sym = (ok_pc && di.dli_sname) ? di.dli_sname : "";
            const char* l_lib = (ok_lr && li.dli_fname) ? strrchr(li.dli_fname, '/') : NULL;
            l_lib = l_lib ? (l_lib + 1) : ((ok_lr && li.dli_fname) ? li.dli_fname : "?");
            uintptr_t l_off = (ok_lr && li.dli_fbase) ? (bins[i].lr - (uintptr_t)li.dli_fbase) : bins[i].lr;
            double pct = total ? (100.0 * (double)bins[i].cnt / (double)total) : 0.0;
            fprintf(fp, "#%02d %5.1f%% (%3d) %s+0x%llx %s | lr=%s+0x%llx\n",
                    i + 1, pct, bins[i].cnt, p_lib, (unsigned long long)p_off, p_sym,
                    l_lib, (unsigned long long)l_off);
        }
        fclose(fp);
    }
    fprintf(stderr, "[SKYRECOM:PROFILE] Wrote %s (samples=%d fps=%.1f draws/f=%.0f lookups/f=%.0f)\n",
            out_path, total, fps,
            d_pres ? (double)d_draw / (double)d_pres : 0.0,
            d_pres ? (double)d_lkp / (double)d_pres : 0.0);
}

static void read_sysprop(const char* key, char* out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    char tmp[PROP_VALUE_MAX] = {0};
    if (__system_property_get(key, tmp) > 0) {
        snprintf(out, cap, "%s", tmp);
    }
}

static void cleanup_legacy_log_files(const char* log_dir) {
    static const char* k_old[] = {
        "runtime_stderr.log",
        "skyrecom_live_monitor.log",
        "skyrecom_monitor_snapshot.json",
        "are_traps.jsonl",
        "custom_driver_crash.txt",
        "app_process64_d3d9.log",
        "TESV_d3d9.log"
    };
    char p[704];
    for (size_t i = 0; i < sizeof(k_old) / sizeof(k_old[0]); ++i) {
        snprintf(p, sizeof(p), "%s/%s", log_dir, k_old[i]);
        (void)unlink(p);
    }
}

static void write_session_diagnostic_header(const char* root, const skyrecom_launcher_config_t* lcfg,
                                            int allow_winmain, const char* load_save, int skse_rc) {
    char and_rel[64], and_sdk[32], soc_mfg[64], soc_mod[64], hw[64], plat[64];
    read_sysprop("ro.build.version.release", and_rel, sizeof(and_rel));
    read_sysprop("ro.build.version.sdk",     and_sdk, sizeof(and_sdk));
    read_sysprop("ro.soc.manufacturer",      soc_mfg, sizeof(soc_mfg));
    read_sysprop("ro.soc.model",             soc_mod, sizeof(soc_mod));
    read_sysprop("ro.hardware",              hw,      sizeof(hw));
    read_sysprop("ro.board.platform",        plat,    sizeof(plat));

    long ncpus = sysconf(_SC_NPROCESSORS_ONLN);
    long pagesz = sysconf(_SC_PAGESIZE);

    /* Group CPU cores by max frequency (MHz) to identify Big/Mid/Little clusters */
    char cluster_str[256] = {0};
    {
        unsigned long freqs[32] = {0};
        int counts[32] = {0};
        int ngroups = 0;
        int lim = (ncpus > 0 && ncpus <= 32) ? (int)ncpus : 8;
        for (int c = 0; c < lim; ++c) {
            char fpath[128];
            snprintf(fpath, sizeof(fpath), "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", c);
            FILE* fp = fopen(fpath, "rb");
            unsigned long khz = 0;
            if (fp) {
                if (fscanf(fp, "%lu", &khz) != 1) khz = 0;
                fclose(fp);
            }
            unsigned long mhz = khz / 1000ul;
            int found = 0;
            for (int g = 0; g < ngroups; ++g) {
                if (freqs[g] == mhz) { counts[g]++; found = 1; break; }
            }
            if (!found && ngroups < 32) {
                freqs[ngroups] = mhz;
                counts[ngroups] = 1;
                ngroups++;
            }
        }
        size_t off = 0;
        for (int g = 0; g < ngroups && off + 24 < sizeof(cluster_str); ++g) {
            off += (size_t)snprintf(cluster_str + off, sizeof(cluster_str) - off, "%s%dx%luMHz",
                                    (g > 0) ? " + " : "", counts[g], freqs[g]);
        }
        if (cluster_str[0] == '\0') snprintf(cluster_str, sizeof(cluster_str), "unknown");
    }

    /* Total & available RAM from /proc/meminfo */
    unsigned long ram_tot_mb = 0, ram_avail_mb = 0;
    {
        FILE* mf = fopen("/proc/meminfo", "rb");
        if (mf) {
            char line[128];
            while (fgets(line, sizeof(line), mf)) {
                unsigned long kb = 0;
                if (sscanf(line, "MemTotal: %lu kB", &kb) == 1) ram_tot_mb = kb / 1024ul;
                else if (sscanf(line, "MemAvailable: %lu kB", &kb) == 1) ram_avail_mb = kb / 1024ul;
            }
            fclose(mf);
        }
    }

    /* ARM64 CPU ISA features (AT_HWCAP / AT_HWCAP2) */
    unsigned long hwcap = getauxval(AT_HWCAP);
    unsigned long hwcap2 = getauxval(AT_HWCAP2);
    char isa_str[160];
    snprintf(isa_str, sizeof(isa_str), "%s%s%s%s%s%s",
             (hwcap & (1ul << 1))  ? "ASIMD "   : "",
             (hwcap & (1ul << 7))  ? "CRC32 "   : "",
             (hwcap & (1ul << 8))  ? "LSE "     : "",
             (hwcap & (1ul << 10)) ? "FP16 "    : "",
             (hwcap & (1ul << 20)) ? "DOTPROD " : "",
             (hwcap2 & (1ul << 13)) ? "I8MM"    : "");

    /* Active non-vanilla mod plugins from plugins.txt (distinguishes vanilla vs modded runs) */
    int mod_cnt = 0;
    char mod_list[512] = {0};
    {
        char pl_path[640];
        snprintf(pl_path, sizeof(pl_path), "%s/SKYRECOM/AppData/Local/Skyrim/plugins.txt", root);
        FILE* pf = fopen(pl_path, "rb");
        if (pf) {
            char line[256];
            size_t moff = 0;
            while (fgets(line, sizeof(line), pf)) {
                char* s = line;
                while (*s == ' ' || *s == '\t' || *s == '*') s++;
                size_t l = strlen(s);
                while (l > 0 && (s[l - 1] == '\r' || s[l - 1] == '\n' || s[l - 1] == ' ' || s[l - 1] == '\t')) s[--l] = '\0';
                if (l == 0 || s[0] == '#') continue;
                if (strcasecmp(s, "Skyrim.esm") == 0 || strcasecmp(s, "Update.esm") == 0 ||
                    strcasecmp(s, "Dawnguard.esm") == 0 || strcasecmp(s, "HearthFires.esm") == 0 ||
                    strcasecmp(s, "Dragonborn.esm") == 0) continue;
                mod_cnt++;
                if (mod_cnt <= 16 && moff + l + 4 < sizeof(mod_list)) {
                    moff += (size_t)snprintf(mod_list + moff, sizeof(mod_list) - moff, "%s%s",
                                             (mod_cnt > 1) ? ", " : "", s);
                }
            }
            fclose(pf);
        }
    }
    s_active_mod_plugin_count = mod_cnt;

    skyrecom_graphics_diag_t gdiag;
    skyrecom_graphics_get_diag(&gdiag);
    uint32_t rw = 1280u, rh = 720u;
    if (lcfg) skyrecom_launcher_resolve_dimensions(lcfg, &rw, &rh);

    time_t now = time(NULL);
    struct tm tm_now;
    char ts[32] = "unknown";
    if (localtime_r(&now, &tm_now)) {
        strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tm_now);
    }

    fprintf(stderr,
        "========================================================================\n"
        "SKYRECOM LE — UNIFIED SESSION DIAGNOSTIC LOG (Single-File, Zero-Overhead)\n"
        "========================================================================\n"
        "Timestamp        : %s\n"
        "Android / Kernel : Android %s (API %s) | ABI=arm64-v8a | PageSize=%ld B\n"
        "CPU / SoC        : %s %s (hw=%s, platform=%s)\n"
        "CPU Topology     : %ld cores [%s] | ISA: %s\n"
        "Memory (RAM)     : Total=%lu MB | Available=%lu MB\n"
        "GPU / Vulkan     : %s (vendor=0x%04X device=0x%08X) | Backend=%s | Driver=%s\n"
        "Render / Config  : %ux%u | FPS=%d | VSync=%d | Quality=%d | Shadows=%d | uGrids=%d | Async=%d | MaxTex=%u\n"
        "Runtime Stack    : mode=%s | direct_load=%s | SKSE_rc=%d | Bink=%s | Clock=%s | RamSaver=%s\n"
        "Active Mods (%2d) : %s%s\n"
        "========================================================================\n",
        ts,
        and_rel[0] ? and_rel : "?", and_sdk[0] ? and_sdk : "?", pagesz,
        soc_mfg[0] ? soc_mfg : "?", soc_mod[0] ? soc_mod : "?",
        hw[0] ? hw : "?", plat[0] ? plat : "?",
        ncpus, cluster_str, isa_str[0] ? isa_str : "armv8-a",
        ram_tot_mb, ram_avail_mb,
        gdiag.adapter_description[0] ? gdiag.adapter_description : "(pending D3D9 init)",
        gdiag.vendor_id, gdiag.device_id,
        skyrecom_graphics_backend_name(s_active_graphics_backend),
        s_adrenotools_vk_handle ? "Custom Adrenotools Vulkan" : "System Vulkan",
        rw, rh,
        lcfg ? lcfg->fps_limit : 60,
        lcfg ? lcfg->vsync : 1,
        lcfg ? lcfg->quality : 1,
        lcfg ? lcfg->shadow_detail : 1,
        lcfg ? lcfg->ugrids_to_load : 5,
        lcfg ? lcfg->malvyr_async : 1,
        (unsigned)s_app_max_tex_dim,
        allow_winmain ? "winmain" : "bootstrap",
        (load_save && load_save[0]) ? load_save : "none",
        skse_rc,
        skyrecom_bink_status_string(),
        skyrecom_win32_get_use_monotonic_clock() ? "MONOTONIC" : "ARM_CNTVCT",
        skyrecom_get_ram_saver_enabled() ? "ON" : "OFF",
        mod_cnt,
        mod_cnt > 0 ? mod_list : "none (vanilla)",
        mod_cnt > 16 ? " (+more)" : "");
    fflush(stderr);
}
static void*                        s_m9_dl_handle = NULL;
static graphics_backend_type_t      s_m9_dl_backend = (graphics_backend_type_t)-1;
static char                         s_app_bcn_cache_dir[512];
static char                         s_custom_driver_id[96];

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO,  "SKYRECOM_HOST", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "SKYRECOM_HOST", __VA_ARGS__)

static int s_stderr_pipe[2] = {-1, -1};
static int s_stderr_fwd_started = 0;

static void* stderr_forwarder_thread(void* arg) {
    (void)arg;
    prctl(PR_SET_NAME, "SkyrimStderr", 0, 0, 0);
    skyrecom_affinity_apply_current(SKYRECOM_THREAD_ROLE_IO);
    char buf[1024];
    size_t len = 0;
    for (;;) {
        char ch = 0;
        ssize_t n = read(s_stderr_pipe[0], &ch, 1);
        if (n <= 0) break;
        if (ch == '\n' || len + 1 >= sizeof(buf)) {
            buf[len] = '\0';
            if (len > 0) {
                __android_log_print(ANDROID_LOG_INFO, "SKYRECOM_STDERR", "%s", buf);
            }
            len = 0;
        } else if (ch != '\r') {
            buf[len++] = ch;
        }
    }
    return NULL;
}

static void start_stderr_forwarder_once(void) {
    if (s_stderr_fwd_started) return;
    s_stderr_fwd_started = 1;
    if (pipe(s_stderr_pipe) == 0) {
        dup2(s_stderr_pipe[1], STDERR_FILENO);
        setvbuf(stderr, NULL, _IONBF, 0);
        pthread_t th;
        if (pthread_create(&th, NULL, stderr_forwarder_thread, NULL) == 0) {
            pthread_detach(th);
        }
    }
}

static ANativeWindow* s_held_window = NULL;
static void*          s_held_sdl_window = NULL;
static pthread_mutex_t s_engine_mutex = PTHREAD_MUTEX_INITIALIZER;
static int s_runtime_up = 0;

static jmp_buf s_trap_jmp;
static volatile int s_trap_armed = 0;
static pthread_t s_main_guest_pthread;
static volatile int s_main_guest_os_tid = 0;
static char s_active_root[512] = {0};
static char s_last_trap_msg[512] = {0};

static void host_fatal_handler(uint32_t target_va, uint32_t caller_va, int call_kind, const char* reason) {
    if (skyrecom_sync_is_shutting_down()) {
        skyrecom_exit_thread(0u);
    }
    ARE_CAPTURED_STATE st;
    int has = (skyrecom_are_capture(target_va, caller_va, call_kind, &st) == 0);
    const char* cls_str = has ? skyrecom_are_class_to_string(st.classification) : "UNKNOWN";
    const char* verdict = "PORT_AOT_OR_DISPATCH_BUG";
    if (has) {
        if (st.classification == ARE_CLASS_MISSING_FUNCTION || st.classification == ARE_CLASS_UNREGISTERED_PRESENT ||
            st.classification == ARE_CLASS_ALT_ENTRY || st.classification == ARE_CLASS_THUNK ||
            st.classification == ARE_CLASS_INTERNAL_BLOCK || st.classification == ARE_CLASS_JUMP_TABLE) {
            verdict = "PORT_AOT_MISSING_FUNC (Unrecompiled Target in TESV.exe)";
        } else if (st.classification == ARE_CLASS_WIN32_IMPORT) {
            verdict = "PORT_MISSING_IAT (Unbridged Win32 Import)";
        } else if (st.classification == ARE_CLASS_CORRUPT_POINTER || st.classification == ARE_CLASS_DATA_REFERENCE) {
            verdict = (s_active_mod_plugin_count > 0)
                ? "GAME_OR_MOD_BUG (Corrupt Function Pointer / VTable with Active Mods)"
                : "GAME_OR_PORT_BUG (Corrupt Function Pointer / VTable)";
        }
    }
    snprintf(s_last_trap_msg, sizeof(s_last_trap_msg),
             "FATAL_TARGET cause=[%s] target=0x%08X caller=0x%08X kind=%d class=%s (%s)",
             verdict, target_va, caller_va, call_kind, cls_str, reason ? reason : "");
    fprintf(stderr, "\n[ARE_TRAP] %s\n", s_last_trap_msg);
    fflush(stderr);
    LOGE("%s", s_last_trap_msg);
    if (s_active_root[0]) {
        skyrecom_launcher_write_live_monitor(s_active_root, "FATAL_TARGET", s_last_trap_msg);
    }
    if (s_trap_armed && pthread_equal(pthread_self(), s_main_guest_pthread)) {
        s_trap_armed = 0;
        longjmp(s_trap_jmp, 1);
    }
    /* Worker thread hit fatal target: unwind cleanly via thread exit instead of cross-thread longjmp SIGSEGV */
    skyrecom_exit_thread(0xDEAD0001u);
}

static void host_exit_hook(uint32_t exit_code, const char* api_name) {
    snprintf(s_last_trap_msg, sizeof(s_last_trap_msg),
             "GUEST_EXIT code=0x%08X api=%s", exit_code, api_name ? api_name : "ExitProcess");
    LOGI("%s", s_last_trap_msg);
    if (s_trap_armed && pthread_equal(pthread_self(), s_main_guest_pthread)) {
        s_trap_armed = 0;
        longjmp(s_trap_jmp, 2);
    }
    skyrecom_exit_thread(exit_code);
}

static uint32_t guest_call_va(uint32_t target_va, const uint32_t* args, int nargs) {
    recomp_func_t fn = skyrecom_is_import_va(target_va)
        ? recomp_lookup_import(target_va)
        : recomp_lookup(target_va);
    if (!fn) return 0u;
    uint32_t frame = g_esp - (uint32_t)((nargs + 1) * 4);
    uint32_t* sp = (uint32_t*)guest_to_host(frame);
    if (!sp) return 0u;
    sp[0] = 0xDEAD0000u;
    for (int i = 0; i < nargs; ++i) sp[i + 1] = args[i];
    g_esp = frame;
    skyrecom_aot_invoke_pinned(fn);
    return g_eax;
}

static uint32_t guest_call_com(uint32_t obj_va, uint32_t slot, const uint32_t* extra, int n_extra) {
    const SKYRECOM_D3D9_GUEST_OBJ32* go = (const SKYRECOM_D3D9_GUEST_OBJ32*)guest_to_host(obj_va);
    if (!go || go->magic != SKYRECOM_D3D9_GUEST_MAGIC) return 0x80004005u;
    const uint32_t* vtbl = (const uint32_t*)guest_to_host(go->vtbl_va);
    if (!vtbl) return 0x80004005u;
    uint32_t args[16];
    args[0] = obj_va;
    for (int i = 0; i < n_extra && i < 15; ++i) args[i + 1] = extra[i];
    return guest_call_va(vtbl[slot], args, n_extra + 1);
}

static void cleanup_runtime_if_up(void) {
    if (!__atomic_exchange_n(&s_runtime_up, 0, __ATOMIC_ACQ_REL)) return;
    /* 1. Wake any background-paused main loop & stop all guest workers cleanly FIRST */
    skyrecom_sync_request_shutdown(1500u);
    int leftover = skyrecom_sync_active_workers();
    skyrecom_win32_set_exit_hook(NULL);
    /* 2. Synchronously detach Vulkan swapchain/surface while ANativeWindow ref is still held */
    host_detach_android_window_sync();
    if (leftover == 0) {
        skyrecom_text_patch_cleanup();
        skyrecom_x86_vm_cleanup();
        skyrecom_pe_dll_system_cleanup();
        skyrecom_win32_pe_bridges_cleanup();
    }
    skyrecom_winmain_arm_halt_jmp(0);
    skyrecom_winmain_set_gate_mode(SKYRECOM_WINMAIN_GATE_LOCKED_HALT);
    skyrecom_bink_unload_runtime_dll();
    skyrecom_graphics_shutdown();
    if (leftover == 0) {
        skyrecom_audio_shutdown();
        skyrecom_window_cleanup();
        skyrecom_input_shutdown();
        skyrecom_are_cleanup();
        skyrecom_vfs_set_oneshot_load_save(NULL);
        skyrecom_vfs_cleanup();
        skyrecom_sync_cleanup();
        skyrecom_set_fatal_handler(NULL);
        skyrecom_dispatcher_cleanup();
        skyrecom_tls_system_cleanup();
        skyrecom_memory_cleanup();
    } else {
        LOGI("CLEANUP_SAFE: %d guest worker(s) still unwinding; skipping destructive teardown to prevent exit crash", leftover);
    }
    restore_session_crash_handlers();
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_MainActivity_nativeOnSurfaceReady(JNIEnv* env, jclass cls, jobject surface) {
    (void)cls;
    pthread_mutex_lock(&s_engine_mutex);
    if (s_held_window) {
        skyrecom_graphics_set_native_window(NULL);
        ANativeWindow_release(s_held_window);
        s_held_window = NULL;
    }
    if (surface) {
        ANativeWindow* win = ANativeWindow_fromSurface(env, surface);
        if (win) {
            s_held_window = win;
            skyrecom_graphics_set_native_window(win);
            LOGI("Bound ANativeWindow=%p (%dx%d)", (void*)win,
                 ANativeWindow_getWidth(win), ANativeWindow_getHeight(win));
        }
    }
    pthread_mutex_unlock(&s_engine_mutex);
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_MainActivity_nativeOnSurfaceDestroyed(JNIEnv* env, jclass cls) {
    (void)env; (void)cls;
    pthread_mutex_lock(&s_engine_mutex);
    skyrecom_graphics_set_native_window(NULL);
    if (s_held_window) {
        ANativeWindow_release(s_held_window);
        s_held_window = NULL;
    }
    pthread_mutex_unlock(&s_engine_mutex);
}

JNIEXPORT jstring JNICALL
Java_com_skyrecom_le_MainActivity_nativeValidateAndEnsureWorkspace(JNIEnv* env, jclass cls, jstring j_root) {
    (void)cls;
    const char* root = (*env)->GetStringUTFChars(env, j_root, NULL);
    skyrecom_game_validation_t val;
    int vrc = skyrecom_launcher_validate_game_root(root, &val);
    char werr[256] = {0};
    int wrc = (vrc == 0) ? skyrecom_launcher_ensure_workspace(root, werr, sizeof(werr)) : -1;
    int mask = 0;
    for (int i = 0; i < SKYRECOM_ESM_COUNT; ++i) {
        if (val.dlc_present[i]) mask |= (1 << i);
    }
    const char* msg = val.error_summary[0] ? val.error_summary : (werr[0] ? werr : "OK");
    char out[768];
    snprintf(out, sizeof(out), "%d|%d|%d|%d|%s",
             (vrc == 0 && wrc == 0) ? 1 : 0,
             val.has_tesv_unpacked, val.has_skyrim_esm, mask, msg);
    (*env)->ReleaseStringUTFChars(env, j_root, root);
    return (*env)->NewStringUTF(env, out);
}

JNIEXPORT jintArray JNICALL
Java_com_skyrecom_le_MainActivity_nativeGetPresetValues(JNIEnv* env, jclass cls, jint quality) {
    (void)cls;
    skyrecom_launcher_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    skyrecom_launcher_apply_preset_values(&cfg, (int)quality);
    jint vals[17] = {
        cfg.aniso_level, cfg.tex_quality, cfg.radial_blur, cfg.shadow_detail, cfg.decal_quantity,
        cfg.water_reflect_land, cfg.water_reflect_trees, cfg.water_reflect_objects, cfg.water_reflect_sky,
        cfg.fade_objects, cfg.fade_actors, cfg.fade_grass, cfg.fade_specularity,
        cfg.fade_light, cfg.fade_items, cfg.distant_object_detail, cfg.object_detail_fade
    };
    jintArray arr = (*env)->NewIntArray(env, 17);
    (*env)->SetIntArrayRegion(env, arr, 0, 17, vals);
    return arr;
}

JNIEXPORT jintArray JNICALL
Java_com_skyrecom_le_MainActivity_nativeLoadConfig(JNIEnv* env, jclass cls, jstring j_root, jint nat_w, jint nat_h) {
    (void)cls;
    const char* root = (*env)->GetStringUTFChars(env, j_root, NULL);
    skyrecom_launcher_config_t cfg;
    skyrecom_launcher_load_config(root, (uint32_t)nat_w, (uint32_t)nat_h, &cfg);
    uint32_t rw = 1280u, rh = 720u;
    skyrecom_launcher_resolve_dimensions(&cfg, &rw, &rh);

    jint pmask = 0, emask = 0;
    for (int i = 0; i < SKYRECOM_ESM_COUNT; ++i) {
        if (cfg.dlc_present[i]) pmask |= (1 << i);
        if (cfg.dlc_enabled[i]) emask |= (1 << i);
    }
    jint vals[35] = {
        cfg.quality, cfg.aspect_mode, cfg.res_preset, cfg.aniso_level,
        cfg.fxaa_enabled, cfg.fps_limit, cfg.vsync,
        cfg.tex_quality, cfg.radial_blur, cfg.shadow_detail, cfg.decal_quantity,
        cfg.water_reflect_land, cfg.water_reflect_trees, cfg.water_reflect_objects, cfg.water_reflect_sky,
        cfg.fade_objects, cfg.fade_actors, cfg.fade_grass, cfg.fade_specularity,
        cfg.fade_light, cfg.fade_items, cfg.distant_object_detail, cfg.object_detail_fade,
        pmask, emask, (jint)rw, (jint)rh, cfg.malvyr_hud, cfg.skip_bink_videos,
        (jint)cfg.custom_w, (jint)cfg.custom_h, cfg.malvyr_async, cfg.stretch_to_screen,
        cfg.ultrawide_fix, cfg.ugrids_to_load
    };
    (*env)->ReleaseStringUTFChars(env, j_root, root);
    jintArray arr = (*env)->NewIntArray(env, 35);
    (*env)->SetIntArrayRegion(env, arr, 0, 35, vals);
    return arr;
}

JNIEXPORT jstring JNICALL
Java_com_skyrecom_le_MainActivity_nativeSaveAndApplyConfig(
        JNIEnv* env, jclass cls, jstring j_root, jint nat_w, jint nat_h, jintArray j_params) {
    (void)cls;
    const char* root = (*env)->GetStringUTFChars(env, j_root, NULL);
    jint p[32] = {0};
    jsize len = (*env)->GetArrayLength(env, j_params);
    jsize copy_len = (len > 32) ? 32 : len;
    (*env)->GetIntArrayRegion(env, j_params, 0, copy_len, p);

    skyrecom_launcher_config_t cfg;
    skyrecom_launcher_init_defaults(&cfg, root, (uint32_t)nat_w, (uint32_t)nat_h);
    cfg.quality               = p[0];
    cfg.aspect_mode           = p[1];
    cfg.res_preset            = p[2];
    cfg.aniso_level           = p[3];
    cfg.fxaa_enabled          = p[4] ? 1 : 0;
    cfg.fps_limit             = (p[5] == 30) ? 30 : ((p[5] == 45) ? 45 : 60);
    cfg.vsync                 = p[6] ? 1 : 0;
    cfg.tex_quality           = p[7];
    cfg.radial_blur           = p[8];
    cfg.shadow_detail         = p[9];
    cfg.decal_quantity        = p[10];
    cfg.water_reflect_land    = p[11] ? 1 : 0;
    cfg.water_reflect_trees   = p[12] ? 1 : 0;
    cfg.water_reflect_objects = p[13] ? 1 : 0;
    cfg.water_reflect_sky     = p[14] ? 1 : 0;
    cfg.fade_objects          = p[15];
    cfg.fade_actors           = p[16];
    cfg.fade_grass            = p[17];
    cfg.fade_specularity      = p[18];
    cfg.fade_light            = p[19];
    cfg.fade_items            = p[20];
    cfg.distant_object_detail = p[21];
    cfg.object_detail_fade    = p[22] ? 1 : 0;
    int dlc_mask              = p[23];
    cfg.malvyr_hud            = (len >= 25) ? (p[24] < 0 ? 0 : (p[24] > 2 ? 2 : p[24])) : 0;
    cfg.skip_bink_videos      = (len >= 26) ? (p[25] ? 1 : 0) : 0;
    cfg.custom_w              = (len >= 27 && p[26] >= 320) ? (uint32_t)p[26] : 1280u;
    cfg.custom_h              = (len >= 28 && p[27] >= 240) ? (uint32_t)p[27] : 720u;
    cfg.malvyr_async          = (len >= 29) ? (p[28] ? 1 : 0) : 1;
    cfg.stretch_to_screen     = (len >= 30) ? (p[29] ? 1 : 0) : 0;
    cfg.ultrawide_fix         = (len >= 31) ? (p[30] ? 1 : 0) : 1;
    cfg.ugrids_to_load        = (len >= 32 && p[31] == 3) ? 3 : 5;
    for (int i = 0; i < SKYRECOM_ESM_COUNT; ++i) {
        cfg.dlc_enabled[i] = ((dlc_mask & (1 << i)) != 0) ? 1 : 0;
    }
    char err[256] = {0};
    int rc = skyrecom_launcher_save_and_apply(&cfg, err, sizeof(err));
    (*env)->ReleaseStringUTFChars(env, j_root, root);
    return (*env)->NewStringUTF(env, (rc == 0) ? "" : (err[0] ? err : "Erro ao salvar configuracoes"));
}

static void run_stage1_internal(const char* root, int res_w, int res_h, void* sdl_win, void* native_win, char* report, size_t report_cap) {
    pthread_mutex_lock(&s_engine_mutex);
    cleanup_runtime_if_up();
    if (!sdl_win && !native_win) {
        snprintf(report, report_cap, "FAIL: Janela grafica ainda nao esta disponivel.");
        pthread_mutex_unlock(&s_engine_mutex);
        return;
    }

    if (skyrecom_memory_init() != 0 || skyrecom_tls_system_init() != 0 ||
        skyrecom_sync_init() != 0 || skyrecom_dispatcher_init() != 0 ||
        skyrecom_win32_imports_init() != 0) {
        snprintf(report, report_cap, "FAIL: Falha ao inicializar sub-sistemas basicos do runtime.");
        pthread_mutex_unlock(&s_engine_mutex);
        return;
    }
    s_runtime_up = 1;
    skyrecom_tls_configure_pe_template(0u, 0u, 0u, 0u);
    if (root && *root) {
        skyrecom_launcher_ensure_workspace(root, NULL, 0);
    skyrecom_input_init();
    skyrecom_audio_init();
    skyrecom_gamepad_config_t gpcfg;
    skyrecom_gamepad_config_load(root, &gpcfg);
        skyrecom_launcher_bind_runtime_paths(root);
        skyrecom_are_init(NULL);
    }

    uint32_t iat_va = skyrecom_virtual_alloc(0x01060000u, 0x10000u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    uint32_t stk_va = skyrecom_virtual_alloc(0u, 128u * 1024u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    uint32_t scr_va = skyrecom_virtual_alloc(0u, 64u * 1024u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!iat_va || !stk_va || !scr_va) {
        snprintf(report, report_cap, "FAIL: Falha ao alocar pagina IAT/Stack/Scratch.");
        cleanup_runtime_if_up();
        pthread_mutex_unlock(&s_engine_mutex);
        return;
    }
    skyrecom_bind_iat();
    WIN32_TEB32* teb = skyrecom_create_thread_teb(1001u, stk_va + 128u * 1024u, stk_va);
    skyrecom_set_current_teb(teb);
    skyrecom_cpu_ctx_init(skyrecom_cpu_ctx(), 1001u, skyrecom_get_current_teb_guest_va(), stk_va + 120u * 1024u);

    if (s_active_graphics_backend == GRAPHICS_BACKEND_MALVYR_9) {
        if (sdl_win) skyrecom_graphics_set_sdl_window(sdl_win);
        if (native_win) skyrecom_graphics_set_native_window(native_win);
    } else {
        if (sdl_win) skyrecom_graphics_set_sdl_window(sdl_win);
        else skyrecom_graphics_set_native_window(native_win);
    }

    if (skyrecom_graphics_init(s_active_graphics_backend) != 0) {
        skyrecom_graphics_diag_t gd;
        skyrecom_graphics_get_diag(&gd);
        snprintf(report, report_cap, "FAIL: graphics_init(%s) -> %s",
                 skyrecom_graphics_backend_name(s_active_graphics_backend), gd.last_error_detail);
        cleanup_runtime_if_up();
        pthread_mutex_unlock(&s_engine_mutex);
        return;
    }

    void* active_target = (s_active_graphics_backend == GRAPHICS_BACKEND_MALVYR_9 && native_win)
        ? native_win : (sdl_win ? sdl_win : native_win);
    char* sb = (char*)guest_to_host(scr_va);
    strcpy(sb, "D3D9.DLL");
    uint32_t ll_a[1] = { scr_va };
    uint32_t hmod = guest_call_va(0x0106B0B4u, ll_a, 1);
    strcpy(sb + 32, "Direct3DCreate9");
    uint32_t gp_a[2] = { hmod, scr_va + 32u };
    uint32_t pcreate = guest_call_va(0x0106B0B0u, gp_a, 2);
    uint32_t c9_a[1] = { 32u };
    uint32_t g_d3d9 = pcreate ? guest_call_va(pcreate, c9_a, 1) : 0u;

    uint32_t id_va = scr_va + 128u;
    uint32_t gid_a[3] = { 0u, 0u, id_va };
    uint32_t g_cnt = g_d3d9 ? guest_call_com(g_d3d9, 4u, NULL, 0) : 0u;
    uint32_t hr_id = g_d3d9 ? guest_call_com(g_d3d9, 5u, gid_a, 3) : 0x80004005u;
    const SKYRECOM_D3D9_ADAPTER_IDENTIFIER9_32* aid = (const SKYRECOM_D3D9_ADAPTER_IDENTIFIER9_32*)guest_to_host(id_va);

    uint32_t* wc = (uint32_t*)guest_to_host(scr_va + 2048u);
    memset(wc, 0, 40);
    strcpy(sb + 2100, "SkyrimStage1");
    wc[9] = scr_va + 2100u;
    skyrecom_win_register_class_a(scr_va + 2048u);
    uint32_t g_hwnd = skyrecom_win_create_window_ex_a(0u, "SkyrimStage1", "SKYRECOM Stage1", 0x10CF0000u,
                                                     0, 0, (int)res_w, (int)res_h, 0u, 0u, 0u, 0u);
    skyrecom_graphics_register_hwnd_mapping(g_hwnd, active_target);

    uint32_t pp_va = scr_va + 2560u;
    SKYRECOM_D3D9_PRESENT_PARAMETERS32* gpp = (SKYRECOM_D3D9_PRESENT_PARAMETERS32*)guest_to_host(pp_va);
    memset(gpp, 0, sizeof(*gpp));
    gpp->BackBufferWidth = (uint32_t)(res_w > 0 ? res_w : 1280);
    gpp->BackBufferHeight = (uint32_t)(res_h > 0 ? res_h : 720);
    gpp->BackBufferFormat = 22u; /* D3DFMT_X8R8G8B8 */
    gpp->BackBufferCount = 1u;
    gpp->SwapEffect = 1u;        /* D3DSWAPEFFECT_DISCARD */
    gpp->hDeviceWindow = g_hwnd;
    gpp->Windowed = 0;           /* Fullscreen virtual resolution test */
    gpp->PresentationInterval = 1u;

    uint32_t dev_va = scr_va + 2700u;
    uint32_t cd_a[6] = { 0u, 1u /* HAL */, g_hwnd, 0x40u /* HWVP */, pp_va, dev_va };
    uint32_t hr_cd = g_d3d9 ? guest_call_com(g_d3d9, 16u, cd_a, 6) : 0x80004005u;
    uint32_t g_dev = *(uint32_t*)guest_to_host(dev_va);

    uint32_t hr_tex = 0x80004005u, hr_pres = 0x80004005u;
    if (g_dev) {
        uint32_t tx_va = scr_va + 2716u;
        uint32_t ct_a[8] = { 64u, 64u, 1u, 0u, 21u, 1u /* MANAGED */, tx_va, 0u };
        hr_tex = guest_call_com(g_dev, 23u, ct_a, 8);
        uint32_t g_tex = *(uint32_t*)guest_to_host(tx_va);
        if (g_tex) {
            uint32_t lr_va = scr_va + 2740u;
            uint32_t lr_a[4] = { 0u, lr_va, 0u, 0u };
            if (guest_call_com(g_tex, 19u, lr_a, 4) == 0u) {
                SKYRECOM_D3D9_LOCKED_RECT32* glr = (SKYRECOM_D3D9_LOCKED_RECT32*)guest_to_host(lr_va);
                if (glr && glr->pBits) {
                    uint8_t* px = (uint8_t*)guest_to_host(glr->pBits);
                    for (uint32_t y = 0; y < 64u; ++y) {
                        uint32_t* row = (uint32_t*)(px + y * (uint32_t)glr->Pitch);
                        for (uint32_t x = 0; x < 64u; ++x)
                            row[x] = (((x >> 3) ^ (y >> 3)) & 1u) ? 0xFFFFAA33u : 0xFF224488u;
                    }
                }
                uint32_t ul_a[1] = { 0u };
                guest_call_com(g_tex, 20u, ul_a, 1);
            }
            uint32_t st_a[2] = { 0u, g_tex };
            guest_call_com(g_dev, 65u, st_a, 2);
        }

        float* vtx = (float*)guest_to_host(scr_va + 4096u);
        uint32_t* vtx_u = (uint32_t*)vtx;
        float fw = (float)gpp->BackBufferWidth, fh = (float)gpp->BackBufferHeight;
        vtx[0] = fw * 0.5f; vtx[1] = fh * 0.2f; vtx[2] = 0.5f; vtx[3] = 1.0f; vtx_u[4] = 0xFFFFCC33u;
        vtx[5] = fw * 0.8f; vtx[6] = fh * 0.8f; vtx[7] = 0.5f; vtx[8] = 1.0f; vtx_u[9] = 0xFF33CCFFu;
        vtx[10]= fw * 0.2f; vtx[11]= fh * 0.8f; vtx[12]= 0.5f; vtx[13]= 1.0f; vtx_u[14]= 0xFFFF5555u;

        uint32_t fvf_a[1] = { 0x44u };
        guest_call_com(g_dev, 89u, fvf_a, 1);

        float zf = 1.0f; uint32_t zb = 0; memcpy(&zb, &zf, 4);
        for (int f = 0; f < 3; ++f) {
            uint32_t cl_a[6] = { 0u, 0u, 1u, 0xFF102038u, zb, 0u };
            guest_call_com(g_dev, 43u, cl_a, 6);
            guest_call_com(g_dev, 41u, NULL, 0);
            uint32_t dp_a[4] = { 4u, 1u, scr_va + 4096u, 20u };
            guest_call_com(g_dev, 83u, dp_a, 4);
            guest_call_com(g_dev, 42u, NULL, 0);
            uint32_t pr_a[4] = { 0u, 0u, 0u, 0u };
            hr_pres = guest_call_com(g_dev, 17u, pr_a, 4);
        }

        if (g_tex) guest_call_com(g_tex, 2u, NULL, 0);
        guest_call_com(g_dev, 2u, NULL, 0);
    }
    if (g_d3d9) guest_call_com(g_d3d9, 2u, NULL, 0);

    skyrecom_graphics_diag_t gd;
    skyrecom_graphics_get_diag(&gd);
    if (root && *root) skyrecom_launcher_write_live_monitor(root, "STAGE1_MALVYR9", NULL);

    snprintf(report, report_cap,
             "%s: Stage1 hmod=0x%X adapters=%u hrId=0x%X dev=0x%X hrCd=0x%X hrTex=0x%X hrPres=0x%X "
             "adapter='%s' (0x%04X:0x%08X) draws=%llu presents=%llu active=%u",
             (g_dev && hr_pres == 0u) ? "PASS" : "FAIL",
             hmod, g_cnt, hr_id, g_dev, hr_cd, hr_tex, hr_pres,
             (hr_id == 0u && aid) ? aid->Description : gd.adapter_description,
             gd.vendor_id, gd.device_id,
             (unsigned long long)gd.draw_calls, (unsigned long long)gd.present_calls, gd.active_wrappers);
    LOGI("%s", report);
    cleanup_runtime_if_up();
    pthread_mutex_unlock(&s_engine_mutex);
}

JNIEXPORT jstring JNICALL
Java_com_skyrecom_le_MainActivity_nativeRunStage1MalvyrAbiSelfTest(JNIEnv* env, jclass cls, jstring j_root, jint res_w, jint res_h) {
    (void)cls;
    const char* root = j_root ? (*env)->GetStringUTFChars(env, j_root, NULL) : NULL;
    char report[1024] = {0};
    run_stage1_internal(root, (int)res_w, (int)res_h, s_held_sdl_window, s_held_window, report, sizeof(report));
    if (root) (*env)->ReleaseStringUTFChars(env, j_root, root);
    return (*env)->NewStringUTF(env, report);
}

static int s_last_skse_rc = 1;

static int host_pre_winmain_boot_skse(void) {
    /* Runs AFTER TESV.exe CRT (_heap_init/_mtinit/_cinit) completes and BEFORE WinMain (0x0069D1D0) body.
     * Matches official skse_loader.exe injection timing so plugins calling TESV.exe BSFixedString / CRT
     * during DllMain / SKSEPlugin_Load never hit MSVC R6030 ("CRT not initialized"). */
    s_last_skse_rc = skyrecom_pe_boot_skse_dll(s_active_root);
    LOGI("PE32-VM SKSE post-CRT pre-WinMain boot: rc=%d (0=official skse_1_9_32.dll active, 1=not present, <0=error)",
         s_last_skse_rc);
    skyrecom_text_patch_rescan_all_dirty();
    if (skyrecom_text_patch_is_fn_patched(0x0069D1D0u)) {
        fprintf(stderr, "[SKYRECOM:PE32] WinMain (0x0069D1D0) patched by SKSE/plugin; running via VM...\n");
        skyrecom_x86_vm_run(0x0069D1D0u);
        SKYRECOM_CPU_CONTEXT* ctx = skyrecom_cpu_ctx();
        SKYRECOM_REG_ESP(ctx) -= 20u;
        return 1;
    }
    return 0;
}

static void run_engine_internal(const char* root, int allow_winmain, const char* load_save, int load_save_force, void* sdl_win, void* native_win, char* report, size_t report_cap) {
    pthread_mutex_lock(&s_engine_mutex);
    s_last_trap_msg[0] = '\0';
    cleanup_runtime_if_up();

    skyrecom_game_validation_t val;
    if (skyrecom_launcher_validate_game_root(root, &val) != 0) {
        snprintf(report, report_cap, "BLOCKED [%s]: %s",
                 skyrecom_validation_error_name(val.error_code), val.error_summary);
        LOGE("%s", report);
        if (root && *root) {
            skyrecom_launcher_write_live_monitor(root, "PREBOOT_BLOCKED", report);
        }
        pthread_mutex_unlock(&s_engine_mutex);
        return;
    }
    snprintf(s_active_root, sizeof(s_active_root), "%s", root);
    skyrecom_launcher_ensure_workspace(root, NULL, 0);
    skyrecom_input_init();
    skyrecom_audio_init();
    skyrecom_gamepad_config_t gpcfg;
    skyrecom_gamepad_config_load(root, &gpcfg);

    if (skyrecom_memory_init() != 0 || skyrecom_tls_system_init() != 0 ||
        skyrecom_sync_init() != 0 || skyrecom_dispatcher_init() != 0 ||
        skyrecom_win32_imports_init() != 0) {
        snprintf(report, report_cap, "FAIL: Runtime initialization failed.");
        pthread_mutex_unlock(&s_engine_mutex);
        return;
    }
    s_runtime_up = 1;

    char pe_path[640], diag_dir[640];
    snprintf(diag_dir, sizeof(diag_dir), "%s/SKYRECOM/Recomp/Logs", root);
    cleanup_legacy_log_files(diag_dir);
    skyrecom_dispatcher_set_diag_dir(diag_dir);
    snprintf(s_session_log_path, sizeof(s_session_log_path), "%s/skyrecom_session.log", diag_dir);
    if (skyrecom_find_game_exe(root, pe_path, sizeof(pe_path), NULL) != 0) {
        snprintf(pe_path, sizeof(pe_path), "%s/TESV.exe.unpacked.exe", root);
        if (access(pe_path, R_OK) != 0) {
            snprintf(pe_path, sizeof(pe_path), "%s/TESV.exe", root);
        }
    }
    skyrecom_vfs_set_exe_path(pe_path);
    if (freopen(s_session_log_path, "wb", stderr) != NULL) {
        setvbuf(stderr, NULL, _IOLBF, 0);
    }
    install_session_crash_handlers();
    /* Onda 1: Do not force SKYRECOM_D3D9_TRACE=1 in production (opt-in via env only) */
    skyrecom_are_init(NULL);
    skyrecom_launcher_bind_runtime_paths(root);
    if (s_adrenotools_vk_handle != NULL) {
        /* Custom Vulkan drivers (e.g. Mesa PanVK / Turnip):
         * 1. Compile pipelines synchronously on our 8 MiB worker stack for driver stability.
         * 2. Disable Mesa's separate 1 MiB submit thread (MESA_VK_ENABLE_SUBMIT_THREAD=0) and provide
         *    writable MESA_SHADER_CACHE_DIR / XDG_CACHE_HOME / TMPDIR inside fast internal app cache.
         * 3. Isolate state/BCn caches from system proprietary Mali caches to prevent binary cache clashes. */
        setenv("MALVYR_SHADER_COMPILATION_METHOD", "none", 1);
        setenv("MESA_VK_ENABLE_SUBMIT_THREAD", "0", 1);
        char custom_state_dir[640], custom_bcn_dir[640], mesa_cache_dir[640];
        if (s_custom_driver_id[0] != '\0') {
            snprintf(custom_state_dir, sizeof(custom_state_dir), "%s/SKYRECOM/Recomp/Cache/malvyr9_state_drv_%s", root, s_custom_driver_id);
        } else {
            snprintf(custom_state_dir, sizeof(custom_state_dir), "%s/SKYRECOM/Recomp/Cache/malvyr9_state_custom", root);
        }
        mkdir(custom_state_dir, 0755);
        if (s_app_bcn_cache_dir[0] != '\0') {
            if (s_custom_driver_id[0] != '\0') {
                snprintf(custom_bcn_dir, sizeof(custom_bcn_dir), "%s_drv_%s", s_app_bcn_cache_dir, s_custom_driver_id);
                snprintf(mesa_cache_dir, sizeof(mesa_cache_dir), "%s_mesa_%s", s_app_bcn_cache_dir, s_custom_driver_id);
            } else {
                snprintf(custom_bcn_dir, sizeof(custom_bcn_dir), "%s_custom", s_app_bcn_cache_dir);
                snprintf(mesa_cache_dir, sizeof(mesa_cache_dir), "%s_mesa", s_app_bcn_cache_dir);
            }
            mkdir(custom_bcn_dir, 0755);
            mkdir(mesa_cache_dir, 0755);
            setenv("MESA_SHADER_CACHE_DIR", mesa_cache_dir, 1);
            setenv("XDG_CACHE_HOME", mesa_cache_dir, 1);
            setenv("TMPDIR", mesa_cache_dir, 1);
            skyrecom_graphics_set_cache_paths(custom_state_dir, custom_bcn_dir);
        } else {
            setenv("MESA_SHADER_CACHE_DISABLE", "true", 1);
            skyrecom_graphics_set_cache_paths(custom_state_dir, NULL);
        }
        LOGI("SKYRECOM_ADRENOTOOLS: Custom driver isolated cache active (drv=%s state=%s MESA_CACHE=%s)",
             s_custom_driver_id[0] ? s_custom_driver_id : "legacy",
             custom_state_dir,
             s_app_bcn_cache_dir[0] ? mesa_cache_dir : "disabled");
    } else if (s_app_bcn_cache_dir[0] != '\0') {
        skyrecom_graphics_set_cache_paths(NULL, s_app_bcn_cache_dir);
        LOGI("SKYRECOM_BCN_CACHE: Using fast internal cache dir=%s", s_app_bcn_cache_dir);
    }
    skyrecom_graphics_set_max_texture_dim(s_app_max_tex_dim);
    LOGI("SKYRECOM_TEX_CAP: max_texture_dim=%u (0=unlimited)", (unsigned)s_app_max_tex_dim);
    skyrecom_vfs_set_oneshot_load_save(load_save);
    skyrecom_vfs_set_oneshot_load_force(load_save_force);
    skyrecom_win32_set_paths("C:\\TESV.exe", "C:\\", "\"TESV.exe\"");

    if (skyrecom_pe_load_image(pe_path) != 0) {
        snprintf(report, report_cap, "FAIL: skyrecom_pe_load_image failed for %s", pe_path);
        skyrecom_launcher_write_live_monitor(root, "PE_LOAD_FAIL", report);
        cleanup_runtime_if_up();
        pthread_mutex_unlock(&s_engine_mutex);
        return;
    }
    skyrecom_bind_iat();

    uint32_t stk_va = skyrecom_virtual_alloc(0u, 1024u * 1024u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    uint32_t stk_top = stk_va + 1024u * 1024u;
    WIN32_TEB32* teb = skyrecom_create_thread_teb(1001u, stk_top, stk_va);
    skyrecom_set_current_teb(teb);
    skyrecom_cpu_ctx_init(skyrecom_cpu_ctx(), 1001u, skyrecom_get_current_teb_guest_va(), stk_top - 0x2000u);
    uint32_t* ret_slot = (uint32_t*)guest_to_host(g_esp);
    if (ret_slot) *ret_slot = 0xDEAD0000u;

    /* Initialize clean-room GPLv3 PE32 DLL Loader + SKYRECOM-PE32-VM + .text Patch Tracker.
     * Actual boot of user-provided skse_1_9_32.dll is deferred to host_pre_winmain_boot_skse()
     * (runs immediately AFTER TESV.exe CRT _cinit() and BEFORE WinMain body). */
    int skse_rc = 1;
    s_last_skse_rc = 1;
    {
        skyrecom_win32_pe_bridges_init();
        skyrecom_pe_dll_system_init();
        skyrecom_x86_vm_init();
        skyrecom_text_patch_init();
        char probe_skse[640];
        snprintf(probe_skse, sizeof(probe_skse), "%s/skse_1_9_32.dll", root);
        skse_rc = (access(probe_skse, R_OK) == 0) ? 0 : 1;
        LOGI("PE32-VM SKSE armed for post-CRT pre-WinMain boot (dll_present=%d)", skse_rc == 0 ? 1 : 0);
    }

    /* Conditional BINK-AOT load (NEVER play Bink videos during Direct Load from launcher) */
    skyrecom_launcher_config_t lcfg;
    {
        skyrecom_launcher_load_config(root, 1280u, 720u, &lcfg);
        skyrecom_graphics_set_fps_limit((uint32_t)lcfg.fps_limit);
        int direct_load_active = (load_save && load_save[0] != '\0') ? 1 : 0;
        int effective_skip_bink = lcfg.skip_bink_videos || direct_load_active;
        skyrecom_bink_load_runtime_dll(root, effective_skip_bink);
        skyrecom_bink_sync_intro_ini("C:\\SKYRECOM\\Documents\\My Games\\Skyrim\\Skyrim.ini", NULL, 0);
        /* RAM Saver Layer 1: safe Creation Engine cell buffer settings (reverts cleanly to vanilla when OFF) */
        {
            const char* ini_p = "C:\\SKYRECOM\\Documents\\My Games\\Skyrim\\Skyrim.ini";
            int rs_on = skyrecom_get_ram_saver_enabled();
            skyrecom_write_private_profile_string_a("General", "bPreemptivelyUnloadCells", rs_on ? "1" : "0", ini_p);
            skyrecom_write_private_profile_string_a("General", "uInterior Cell Buffer", rs_on ? "1" : "3", ini_p);
        }
        LOGI("BINK-AOT status: %s (user_skip=%d, direct_load=%d, aot_active=%d)",
             skyrecom_bink_status_string(), lcfg.skip_bink_videos, direct_load_active, skyrecom_bink_is_aot_active());
    }

    /* Ensure MALVYR_SHADER_COMPILATION_METHOD is explicitly propagated before Direct3DCreate9()
     * (custom AdrenoTools drivers already forced "none" above; system drivers follow lcfg.malvyr_async). */
    if (s_adrenotools_vk_handle == NULL) {
        const char* async_method = lcfg.malvyr_async ? "m9async" : "none";
        setenv("MALVYR_SHADER_COMPILATION_METHOD", async_method, 1);
    }
    if (sdl_win) skyrecom_graphics_set_sdl_window(sdl_win);
    if (native_win) skyrecom_graphics_set_native_window(native_win);

    int gfx_rc = skyrecom_graphics_init(s_active_graphics_backend);
    LOGI("Graphics backend init before EntryPoint: backend=%s(%d) rc=%d ready=%d | "
         "env[cfg=%s state=%s bcn=%s budget=%s shader=%s trace_unsup=%s]",
         skyrecom_graphics_backend_name(s_active_graphics_backend),
         (int)s_active_graphics_backend, gfx_rc, skyrecom_graphics_is_ready(),
         getenv("MALVYR_CONFIG_FILE") ? getenv("MALVYR_CONFIG_FILE") : "",
         getenv("MALVYR_STATE_CACHE_PATH") ? getenv("MALVYR_STATE_CACHE_PATH") : "",
         getenv("MALVYR_BCN_CACHE_PATH") ? getenv("MALVYR_BCN_CACHE_PATH") : "",
         getenv("MALVYR_BCN_CACHE_BUDGET_MB") ? getenv("MALVYR_BCN_CACHE_BUDGET_MB") : "",
         getenv("MALVYR_SHADER_COMPILATION_METHOD") ? getenv("MALVYR_SHADER_COMPILATION_METHOD") : "",
         getenv("MALVYR_TRACE_UNSUPPORTED") ? getenv("MALVYR_TRACE_UNSUPPORTED") : "0");
    /* Emit unified GPU/CPU/Config/Mods header ONCE at startup (0% gameplay overhead) */
    write_session_diagnostic_header(root, &lcfg, allow_winmain, load_save, skse_rc);

    skyrecom_winmain_arm_halt_jmp(1);
    skyrecom_winmain_set_gate_mode(allow_winmain ? SKYRECOM_WINMAIN_GATE_ALLOW_EXEC : SKYRECOM_WINMAIN_GATE_LOCKED_HALT);
    skyrecom_winmain_set_pre_exec_callback(allow_winmain ? host_pre_winmain_boot_skse : NULL);
    skyrecom_set_fatal_handler(host_fatal_handler);
    skyrecom_win32_set_exit_hook(host_exit_hook);

    int jmprc = 0;
    s_main_guest_pthread = pthread_self();
    s_main_guest_os_tid = (int)syscall(SYS_gettid);
    prctl(PR_SET_NAME, "SkyrimMain", 0, 0, 0);
    skyrecom_affinity_apply_current(SKYRECOM_THREAD_ROLE_MAIN);
    if (setjmp(s_trap_jmp) == 0 && (jmprc = setjmp(g_winmain_halt_jmp)) == 0) {
        s_trap_armed = 1;
        recomp_func_t ep = recomp_lookup(SKYRECOM_PE_ENTRYPOINT_VA);
        if (!ep) {
            snprintf(s_last_trap_msg, sizeof(s_last_trap_msg), "EntryPoint 0x%08X missing!", SKYRECOM_PE_ENTRYPOINT_VA);
        } else {
            LOGI("Entering real TESV.exe.unpacked.exe EntryPoint 0x%08X (allow_winmain=%d)...",
                 SKYRECOM_PE_ENTRYPOINT_VA, allow_winmain ? 1 : 0);
            skyrecom_aot_invoke_pinned(ep);
        }
        s_trap_armed = 0;
    } else {
        s_trap_armed = 0;
    }
    s_main_guest_os_tid = 0;

    skyrecom_graphics_diag_t gd;
    skyrecom_graphics_get_diag(&gd);
    skyrecom_window_snapshot_t ws;
    skyrecom_window_get_snapshot(&ws);
    skyrecom_launcher_write_live_monitor(root, allow_winmain ? "WINMAIN_RUN" : "BOOTSTRAP_GATE", s_last_trap_msg);

    snprintf(report, report_cap,
             "Engine returned (jmprc=%d winmain_reached=%d win_created=%d hwnd=0x%08X %ux%u) | "
             "D3D9(ready=%d d3d9=%llu dev=%llu draw=%llu present=%llu) | %s",
             jmprc, g_winmain_reached, ws.created, ws.guest_hwnd, ws.width, ws.height,
             skyrecom_graphics_is_ready(),
             (unsigned long long)gd.created_d3d9_count, (unsigned long long)gd.created_device_count,
             (unsigned long long)gd.draw_calls, (unsigned long long)gd.present_calls,
             s_last_trap_msg[0] ? s_last_trap_msg : gd.last_error_detail);
    LOGI("%s", report);

    cleanup_runtime_if_up();
    pthread_mutex_unlock(&s_engine_mutex);
}

JNIEXPORT jstring JNICALL
Java_com_skyrecom_le_MainActivity_nativeStartSkyrimEngine(JNIEnv* env, jclass cls, jstring j_root, jboolean allow_winmain) {
    (void)cls;
    const char* root = (*env)->GetStringUTFChars(env, j_root, NULL);
    char report[1024] = {0};
    run_engine_internal(root, allow_winmain ? 1 : 0, NULL, 0, s_held_sdl_window, s_held_window, report, sizeof(report));
    (*env)->ReleaseStringUTFChars(env, j_root, root);
    return (*env)->NewStringUTF(env, report);
}

typedef struct {
    char root[512];
    char mode[32];
    char load_save[260];
    int  load_save_force;
    int render_w;
    int render_h;
    SDL_Window* window;
    void* native_window;
    char report[1024];
    int done;
} skyrecom_sdl_worker_args_t;

static void* skyrecom_sdl_worker_proc(void* raw) {
    /* Install 64 KiB alternate signal stack so stack-heavy drivers (PanVK/Mesa) always produce full tombstones */
    static uint8_t s_worker_altstack[65536];
    stack_t ss;
    ss.ss_sp = s_worker_altstack;
    ss.ss_size = sizeof(s_worker_altstack);
    ss.ss_flags = 0;
    sigaltstack(&ss, NULL);

    skyrecom_sdl_worker_args_t* args = (skyrecom_sdl_worker_args_t*)raw;
    if (strcmp(args->mode, "stage1") == 0) {
        run_stage1_internal(args->root, args->render_w, args->render_h,
                            args->window, args->native_window, args->report, sizeof(args->report));
    } else {
        int allow_winmain = (strcmp(args->mode, "winmain") == 0) ? 1 : 0;
        run_engine_internal(args->root, allow_winmain, args->load_save, args->load_save_force,
                            args->window, args->native_window, args->report, sizeof(args->report));
    }
    __atomic_store_n(&args->done, 1, __ATOMIC_RELEASE);
    return NULL;
}

static SDL_Gamepad*  s_sdl_pads[SKYRECOM_MAX_GAMEPADS] = {0};
static SDL_Joystick* s_sdl_joys[SKYRECOM_MAX_GAMEPADS] = {0};
static uint8_t       s_raw_is_ps[SKYRECOM_MAX_GAMEPADS] = {0};
static uint8_t       s_raw_trig_signed[SKYRECOM_MAX_GAMEPADS] = {0};
static uint8_t       s_phys_mouse_btns = 0u;

static int host_str_contains_icase(const char* hay, const char* needle) {
    if (!hay || !needle || !needle[0]) return 0;
    size_t nlen = strlen(needle);
    for (const char* p = hay; *p; ++p) {
        size_t j = 0;
        while (j < nlen && p[j] &&
               tolower((unsigned char)p[j]) == tolower((unsigned char)needle[j])) {
            j++;
        }
        if (j == nlen) return 1;
    }
    return 0;
}

/* Filter out DualShock 4 / DualSense auxiliary touchpad & IMU devices and Android virtual/sensor nodes */
static int is_ignored_non_gamepad_name(const char* nm) {
    if (!nm || !nm[0]) return 0;
    if (host_str_contains_icase(nm, "touchpad"))      return 1;
    if (host_str_contains_icase(nm, "motion sensor")) return 1;
    if (host_str_contains_icase(nm, "accelerometer")) return 1;
    if (host_str_contains_icase(nm, "gyroscope"))     return 1;
    if (host_str_contains_icase(nm, "fingerprint"))   return 1;
    if (host_str_contains_icase(nm, "uinput-"))       return 1;
    if (host_str_contains_icase(nm, "gpio-keys"))     return 1;
    return 0;
}

static int is_playstation_controller(const char* nm, uint16_t vid) {
    if (vid == 0x045Eu || vid == 0x057Eu) return 0; /* Microsoft Xbox / Nintendo */
    if (vid == 0x054Cu) return 1;
    if (!nm) return 0;
    if (host_str_contains_icase(nm, "xbox") ||
        host_str_contains_icase(nm, "microsoft") ||
        host_str_contains_icase(nm, "nintendo") ||
        host_str_contains_icase(nm, "switch") ||
        host_str_contains_icase(nm, "joy-con") ||
        host_str_contains_icase(nm, "pro controller")) {
        return 0;
    }
    return host_str_contains_icase(nm, "dualshock") ||
           host_str_contains_icase(nm, "dualsense") ||
           host_str_contains_icase(nm, "wireless controller") ||
           host_str_contains_icase(nm, "ps4") ||
           host_str_contains_icase(nm, "ps5") ||
           host_str_contains_icase(nm, "playstation") ||
           host_str_contains_icase(nm, "sony");
}

static int find_raw_joy_slot_by_id(SDL_JoystickID jid) {
    for (int i = 0; i < SKYRECOM_MAX_GAMEPADS; ++i) {
        if (s_sdl_joys[i] && SDL_GetJoystickID(s_sdl_joys[i]) == jid) return i;
    }
    return -1;
}

static int sdl_button_to_logical(Uint8 btn) {
    switch (btn) {
        case SDL_GAMEPAD_BUTTON_SOUTH:          return 0;
        case SDL_GAMEPAD_BUTTON_EAST:           return 1;
        case SDL_GAMEPAD_BUTTON_WEST:           return 2;
        case SDL_GAMEPAD_BUTTON_NORTH:          return 3;
        case SDL_GAMEPAD_BUTTON_BACK:           return 4;
        case SDL_GAMEPAD_BUTTON_START:          return 5;
        case SDL_GAMEPAD_BUTTON_LEFT_STICK:     return 6;
        case SDL_GAMEPAD_BUTTON_RIGHT_STICK:    return 7;
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:  return 8;
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return 9;
        case SDL_GAMEPAD_BUTTON_DPAD_UP:        return 10;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN:      return 11;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT:      return 12;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:     return 13;
        default: return -1;
    }
}

/* Complete SDL3 Scancode -> DirectInput DIK_* scancode mapper for physical USB/BT keyboards */
static uint8_t sdl_scancode_to_dik(SDL_Scancode sc) {
    switch (sc) {
        case SDL_SCANCODE_ESCAPE:       return 0x01;
        case SDL_SCANCODE_1:            return 0x02;
        case SDL_SCANCODE_2:            return 0x03;
        case SDL_SCANCODE_3:            return 0x04;
        case SDL_SCANCODE_4:            return 0x05;
        case SDL_SCANCODE_5:            return 0x06;
        case SDL_SCANCODE_6:            return 0x07;
        case SDL_SCANCODE_7:            return 0x08;
        case SDL_SCANCODE_8:            return 0x09;
        case SDL_SCANCODE_9:            return 0x0A;
        case SDL_SCANCODE_0:            return 0x0B;
        case SDL_SCANCODE_MINUS:        return 0x0C;
        case SDL_SCANCODE_EQUALS:       return 0x0D;
        case SDL_SCANCODE_BACKSPACE:    return 0x0E;
        case SDL_SCANCODE_TAB:          return 0x0F;
        case SDL_SCANCODE_Q:            return 0x10;
        case SDL_SCANCODE_W:            return 0x11;
        case SDL_SCANCODE_E:            return 0x12;
        case SDL_SCANCODE_R:            return 0x13;
        case SDL_SCANCODE_T:            return 0x14;
        case SDL_SCANCODE_Y:            return 0x15;
        case SDL_SCANCODE_U:            return 0x16;
        case SDL_SCANCODE_I:            return 0x17;
        case SDL_SCANCODE_O:            return 0x18;
        case SDL_SCANCODE_P:            return 0x19;
        case SDL_SCANCODE_LEFTBRACKET:  return 0x1A;
        case SDL_SCANCODE_RIGHTBRACKET: return 0x1B;
        case SDL_SCANCODE_RETURN:       return 0x1C;
        case SDL_SCANCODE_LCTRL:        return 0x1D;
        case SDL_SCANCODE_A:            return 0x1E;
        case SDL_SCANCODE_S:            return 0x1F;
        case SDL_SCANCODE_D:            return 0x20;
        case SDL_SCANCODE_F:            return 0x21;
        case SDL_SCANCODE_G:            return 0x22;
        case SDL_SCANCODE_H:            return 0x23;
        case SDL_SCANCODE_J:            return 0x24;
        case SDL_SCANCODE_K:            return 0x25;
        case SDL_SCANCODE_L:            return 0x26;
        case SDL_SCANCODE_SEMICOLON:    return 0x27;
        case SDL_SCANCODE_APOSTROPHE:   return 0x28;
        case SDL_SCANCODE_GRAVE:        return 0x29;
        case SDL_SCANCODE_LSHIFT:       return 0x2A;
        case SDL_SCANCODE_BACKSLASH:    return 0x2B;
        case SDL_SCANCODE_Z:            return 0x2C;
        case SDL_SCANCODE_X:            return 0x2D;
        case SDL_SCANCODE_C:            return 0x2E;
        case SDL_SCANCODE_V:            return 0x2F;
        case SDL_SCANCODE_B:            return 0x30;
        case SDL_SCANCODE_N:            return 0x31;
        case SDL_SCANCODE_M:            return 0x32;
        case SDL_SCANCODE_COMMA:        return 0x33;
        case SDL_SCANCODE_PERIOD:       return 0x34;
        case SDL_SCANCODE_SLASH:        return 0x35;
        case SDL_SCANCODE_RSHIFT:       return 0x36;
        case SDL_SCANCODE_KP_MULTIPLY:  return 0x37;
        case SDL_SCANCODE_LALT:         return 0x38;
        case SDL_SCANCODE_SPACE:        return 0x39;
        case SDL_SCANCODE_CAPSLOCK:     return 0x3A;
        case SDL_SCANCODE_F1:           return 0x3B;
        case SDL_SCANCODE_F2:           return 0x3C;
        case SDL_SCANCODE_F3:           return 0x3D;
        case SDL_SCANCODE_F4:           return 0x3E;
        case SDL_SCANCODE_F5:           return 0x3F;
        case SDL_SCANCODE_F6:           return 0x40;
        case SDL_SCANCODE_F7:           return 0x41;
        case SDL_SCANCODE_F8:           return 0x42;
        case SDL_SCANCODE_F9:           return 0x43;
        case SDL_SCANCODE_F10:          return 0x44;
        case SDL_SCANCODE_F11:          return 0x57;
        case SDL_SCANCODE_F12:          return 0x58;
        case SDL_SCANCODE_KP_ENTER:     return 0x9C;
        case SDL_SCANCODE_RCTRL:        return 0x9D;
        case SDL_SCANCODE_RALT:         return 0xB8;
        case SDL_SCANCODE_HOME:         return 0xC7;
        case SDL_SCANCODE_UP:           return 0xC8;
        case SDL_SCANCODE_PAGEUP:       return 0xC9;
        case SDL_SCANCODE_LEFT:         return 0xCB;
        case SDL_SCANCODE_RIGHT:        return 0xCD;
        case SDL_SCANCODE_END:          return 0xCF;
        case SDL_SCANCODE_DOWN:         return 0xD0;
        case SDL_SCANCODE_PAGEDOWN:     return 0xD1;
        case SDL_SCANCODE_INSERT:       return 0xD2;
        case SDL_SCANCODE_DELETE:       return 0xD3;
        default: return 0u;
    }
}

static void open_sdl_gamepad_by_id(SDL_JoystickID jid) {
    /* Already opened as SDL_Gamepad? */
    for (int i = 0; i < SKYRECOM_MAX_GAMEPADS; ++i) {
        if (s_sdl_pads[i] && SDL_GetGamepadID(s_sdl_pads[i]) == jid) return;
    }
    const char* pre_nm = SDL_GetGamepadNameForID(jid);
    if (is_ignored_non_gamepad_name(pre_nm)) {
        LOGI("SDL3 Ignoring non-gamepad auxiliary device: id=%u name='%s'", (unsigned)jid, pre_nm ? pre_nm : "");
        return;
    }
    /* If previously opened as raw joystick, promote cleanly to SDL_Gamepad */
    for (int i = 0; i < SKYRECOM_MAX_GAMEPADS; ++i) {
        if (s_sdl_joys[i] && SDL_GetJoystickID(s_sdl_joys[i]) == jid) {
            SDL_CloseJoystick(s_sdl_joys[i]);
            s_sdl_joys[i] = NULL;
            s_raw_is_ps[i] = 0;
            s_raw_trig_signed[i] = 0;
            break;
        }
    }
    SDL_Gamepad* pad = SDL_OpenGamepad(jid);
    if (!pad) return;
    const char* nm = SDL_GetGamepadName(pad);
    if (is_ignored_non_gamepad_name(nm)) {
        SDL_CloseGamepad(pad);
        return;
    }
    int slot = skyrecom_input_physical_connect((uint32_t)jid, nm);
    if (slot >= 0 && slot < SKYRECOM_MAX_GAMEPADS) {
        s_sdl_pads[slot] = pad;
        SDL_GamepadType gtype = SDL_GetGamepadType(pad);
        uint16_t vid = SDL_GetGamepadVendor(pad);
        int is_ps = (gtype == SDL_GAMEPAD_TYPE_PS3 || gtype == SDL_GAMEPAD_TYPE_PS4 || gtype == SDL_GAMEPAD_TYPE_PS5 ||
                     is_playstation_controller(nm, vid)) ? 1 : 0;
        int is_nin = (gtype == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO ||
                      gtype == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT ||
                      gtype == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT ||
                      gtype == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR ||
                      vid == 0x057Eu) ? 1 : 0;
        skyrecom_input_physical_set_is_playstation((uint32_t)jid, is_ps);
        skyrecom_input_physical_set_is_nintendo((uint32_t)jid, is_nin);
        skyrecom_vfs_set_button_icon_theme(skyrecom_input_get_resolved_icon_theme());
        LOGI("SDL3 Physical Gamepad connected (Unified Xbox XInput): slot=%d id=%u name='%s' vid=0x%04X pid=0x%04X ps=%d nin=%d theme=%d",
             slot, (unsigned)jid, nm ? nm : "Gamepad",
             (unsigned)vid, (unsigned)SDL_GetGamepadProduct(pad), is_ps, is_nin,
             skyrecom_input_get_resolved_icon_theme());
    } else {
        SDL_CloseGamepad(pad);
    }
}

/* Fallback for non-Xbox/PS4 BT/generic HID controllers not in SDL's gamepad DB */
static void open_sdl_raw_joystick_by_id(SDL_JoystickID jid) {
    if (SDL_IsGamepad(jid)) {
        open_sdl_gamepad_by_id(jid);
        return;
    }
    for (int i = 0; i < SKYRECOM_MAX_GAMEPADS; ++i) {
        if ((s_sdl_pads[i] && SDL_GetGamepadID(s_sdl_pads[i]) == jid) ||
            (s_sdl_joys[i] && SDL_GetJoystickID(s_sdl_joys[i]) == jid)) {
            return;
        }
    }
    const char* pre_nm = SDL_GetJoystickNameForID(jid);
    if (is_ignored_non_gamepad_name(pre_nm)) {
        LOGI("SDL3 Ignoring auxiliary raw joystick: id=%u name='%s'", (unsigned)jid, pre_nm ? pre_nm : "");
        return;
    }
    SDL_Joystick* joy = SDL_OpenJoystick(jid);
    if (!joy) return;
    const char* nm = SDL_GetJoystickName(joy);
    int nbtns = SDL_GetNumJoystickButtons(joy);
    int naxes = SDL_GetNumJoystickAxes(joy);
    /* Ignore virtual sensors/accelerometers/touchpads exposed as low-button joysticks */
    if (is_ignored_non_gamepad_name(nm) || nbtns < 6) {
        SDL_CloseJoystick(joy);
        return;
    }
    int slot = skyrecom_input_physical_connect((uint32_t)jid, nm ? nm : "Generic HID Controller");
    if (slot >= 0 && slot < SKYRECOM_MAX_GAMEPADS) {
        uint16_t vid = SDL_GetJoystickVendor(joy);
        uint16_t pid = SDL_GetJoystickProduct(joy);
        s_sdl_joys[slot] = joy;
        s_raw_is_ps[slot] = is_playstation_controller(nm, vid) ? 1u : 0u;
        s_raw_trig_signed[slot] = s_raw_is_ps[slot];
        skyrecom_input_physical_set_is_playstation((uint32_t)jid, s_raw_is_ps[slot] ? 1 : 0);
        skyrecom_input_physical_set_is_nintendo((uint32_t)jid, (vid == 0x057Eu) ? 1 : 0);
        skyrecom_vfs_set_button_icon_theme(skyrecom_input_get_resolved_icon_theme());
        LOGI("SDL3 Raw Non-Xbox Controller connected (Xbox-emulated): slot=%d id=%u name='%s' vid=0x%04X pid=0x%04X ps=%u btns=%d axes=%d",
             slot, (unsigned)jid, nm ? nm : "HID", (unsigned)vid, (unsigned)pid,
             (unsigned)s_raw_is_ps[slot], nbtns, naxes);
    } else {
        SDL_CloseJoystick(joy);
    }
}

static void rescan_sdl_controllers(void) {
    SDL_UpdateJoysticks();
    SDL_UpdateGamepads();
    int n_gp = 0;
    SDL_JoystickID* gp_ids = SDL_GetGamepads(&n_gp);
    if (gp_ids) {
        for (int i = 0; i < n_gp; ++i) open_sdl_gamepad_by_id(gp_ids[i]);
        SDL_free(gp_ids);
    }
    int n_joy = 0;
    SDL_JoystickID* joy_ids = SDL_GetJoysticks(&n_joy);
    if (joy_ids) {
        for (int i = 0; i < n_joy; ++i) open_sdl_raw_joystick_by_id(joy_ids[i]);
        SDL_free(joy_ids);
    }
}

static void close_sdl_gamepad_by_id(SDL_JoystickID jid) {
    for (int i = 0; i < SKYRECOM_MAX_GAMEPADS; ++i) {
        if (s_sdl_pads[i] && SDL_GetGamepadID(s_sdl_pads[i]) == jid) {
            SDL_RumbleGamepad(s_sdl_pads[i], 0, 0, 0);
            SDL_CloseGamepad(s_sdl_pads[i]);
            s_sdl_pads[i] = NULL;
            break;
        }
        if (s_sdl_joys[i] && SDL_GetJoystickID(s_sdl_joys[i]) == jid) {
            SDL_CloseJoystick(s_sdl_joys[i]);
            s_sdl_joys[i] = NULL;
            s_raw_is_ps[i] = 0;
            s_raw_trig_signed[i] = 0;
            break;
        }
    }
    skyrecom_input_physical_disconnect((uint32_t)jid);
    LOGI("SDL3 Physical Controller disconnected: id=%u", (unsigned)jid);
}

static void close_all_sdl_gamepads(void) {
    for (int i = 0; i < SKYRECOM_MAX_GAMEPADS; ++i) {
        if (s_sdl_pads[i]) {
            SDL_RumbleGamepad(s_sdl_pads[i], 0, 0, 0);
            SDL_CloseGamepad(s_sdl_pads[i]);
            s_sdl_pads[i] = NULL;
        }
        if (s_sdl_joys[i]) {
            SDL_CloseJoystick(s_sdl_joys[i]);
            s_sdl_joys[i] = NULL;
        }
        s_raw_is_ps[i] = 0;
        s_raw_trig_signed[i] = 0;
    }
}

static void setup_vulkan_driver_before_malvyr(
        const char* hook_lib_dir,
        const char* tmp_lib_dir,
        const char* custom_driver_dir,
        const char* custom_driver_name) {
    /* Strictly initialize libadrenotools BEFORE dlopen("libmalvyr9_d3d9.so")
     * or any Vulkan initialization. When custom_driver_dir/name are empty
     * ("Driver do Sistema (Padrão)"), skip adrenotools completely. */
    void* custom_vk = NULL;
    if (custom_driver_dir && custom_driver_dir[0] &&
        custom_driver_name && custom_driver_name[0] &&
        hook_lib_dir && hook_lib_dir[0]) {
        char norm_dir[512];
        size_t dlen = strlen(custom_driver_dir);
        if (dlen > 0 && dlen + 2 < sizeof(norm_dir)) {
            memcpy(norm_dir, custom_driver_dir, dlen + 1);
            if (norm_dir[dlen - 1] != '/') {
                norm_dir[dlen] = '/';
                norm_dir[dlen + 1] = '\0';
            }
            if (tmp_lib_dir && tmp_lib_dir[0]) {
                mkdir(tmp_lib_dir, 0755);
            }
            LOGI("SKYRECOM_ADRENOTOOLS: Opening custom Vulkan driver dir='%s' lib='%s' hookDir='%s'",
                 norm_dir, custom_driver_name, hook_lib_dir);
            custom_vk = adrenotools_open_libvulkan(
                RTLD_NOW,
                ADRENOTOOLS_DRIVER_CUSTOM,
                (tmp_lib_dir && tmp_lib_dir[0]) ? tmp_lib_dir : NULL,
                hook_lib_dir,
                norm_dir,
                custom_driver_name,
                NULL,
                NULL);
            if (custom_vk) {
                s_adrenotools_vk_handle = custom_vk;
                LOGI("SKYRECOM_ADRENOTOOLS: Custom Vulkan driver loaded OK (handle=%p)", custom_vk);
            } else {
                LOGE("SKYRECOM_ADRENOTOOLS: adrenotools_open_libvulkan failed for '%s%s'; falling back to system Vulkan",
                     norm_dir, custom_driver_name);
            }
        }
    } else {
        s_adrenotools_vk_handle = NULL;
        LOGI("SKYRECOM_ADRENOTOOLS: System Vulkan driver selected (no adrenotools hook applied)");
    }

    s_active_graphics_backend = GRAPHICS_BACKEND_MALVYR_9;
    const char* backend_so = "libmalvyr9_d3d9.so";
    int dl_flags = (RTLD_NOW | RTLD_LOCAL);

    if (s_m9_dl_handle && s_m9_dl_backend != s_active_graphics_backend) {
        dlclose(s_m9_dl_handle);
        s_m9_dl_handle = NULL;
        s_m9_dl_backend = (graphics_backend_type_t)-1;
    }
    if (!s_m9_dl_handle) {
        s_m9_dl_handle = dlopen(backend_so, dl_flags);
        if (!s_m9_dl_handle) {
            LOGE("Failed to dlopen %s: %s", backend_so, dlerror());
        } else {
            s_m9_dl_backend = s_active_graphics_backend;
            LOGI("SKYRECOM_GFX: Loaded backend=%s (%s) handle=%p",
                 skyrecom_graphics_backend_name(s_active_graphics_backend), backend_so, s_m9_dl_handle);
        }
    }
    skyrecom_graphics_set_vulkan_library(custom_vk);
    if (s_m9_dl_handle) {
        pfn_m9_set_vulkan_lib_t set_vk = (pfn_m9_set_vulkan_lib_t)dlsym(
            s_m9_dl_handle, "SkyRecomD3D9SetVulkanLibrary");
        pfn_m9_get_vulkan_lib_t get_vk = (pfn_m9_get_vulkan_lib_t)dlsym(
            s_m9_dl_handle, "SkyRecomD3D9GetVulkanLibrary");
        if (set_vk) {
            set_vk(custom_vk);
            void* verified_vk = get_vk ? get_vk() : custom_vk;
            LOGI("SKYRECOM_ADRENOTOOLS: Bound Vulkan handle=%p to %s (verified=%p, getVk=%d)",
                 custom_vk, backend_so, verified_vk, get_vk != NULL);
        }
    }
}

__attribute__((visibility("default")))
int SkyrecomSDLMain(int argc, char** argv) {
    start_stderr_forwarder_once();
    const char* root = (argc >= 2 && argv[1]) ? argv[1] : "";
    const char* mode = (argc >= 3 && argv[2]) ? argv[2] : "winmain";
    int rw = (argc >= 4 && argv[3]) ? atoi(argv[3]) : 1280;
    int rh = (argc >= 5 && argv[4]) ? atoi(argv[4]) : 720;
    const char* load_save          = (argc >= 6 && argv[5]) ? argv[5] : "";
    const char* hook_lib_dir       = (argc >= 7 && argv[6]) ? argv[6] : "";
    const char* tmp_lib_dir        = (argc >= 8 && argv[7]) ? argv[7] : "";
    const char* custom_driver_dir  = (argc >= 9 && argv[8]) ? argv[8] : "";
    const char* custom_driver_name = (argc >= 10 && argv[9]) ? argv[9] : "";
    const char* bcn_cache_dir      = (argc >= 11 && argv[10]) ? argv[10] : "";
    snprintf(s_app_bcn_cache_dir, sizeof(s_app_bcn_cache_dir), "%s", bcn_cache_dir);
    s_app_max_tex_dim = (argc >= 12 && argv[11] && argv[11][0]) ? (uint32_t)atoi(argv[11]) : 1024u;
    /* Audio amplifier removed from launcher; keep native FAudio unity gain (0 = Off) without altering audio pipeline. */
    {
        setenv("SKYRECOM_AUDIO_AMP", "0", 1);
        typedef void (*pfn_faudio_amp_t)(int);
        pfn_faudio_amp_t set_amp = (pfn_faudio_amp_t)dlsym(RTLD_DEFAULT, "FAudio_SetAudioAmplifier");
        if (!set_amp) {
            void* fa_h = dlopen("libFAudio.so", RTLD_NOW | RTLD_NOLOAD);
            if (!fa_h) fa_h = dlopen("libFAudio.so", RTLD_NOW | RTLD_LOCAL);
            if (fa_h) set_amp = (pfn_faudio_amp_t)dlsym(fa_h, "FAudio_SetAudioAmplifier");
        }
        if (set_amp) set_amp(0);
    }
    /* argv[13] and argv[14] reserved (legacy postfx slots, removed in EXP27) */
    int load_save_force  = (argc >= 16 && argv[15] && argv[15][0]) ? (atoi(argv[15]) != 0 ? 1 : 0) : 0;
    uint32_t stretch_to_screen = (argc >= 17 && argv[16] && argv[16][0]) ? (atoi(argv[16]) != 0 ? 1u : 0u) : 0u;
    int ultrawide_fix    = (argc >= 18 && argv[17] && argv[17][0]) ? (atoi(argv[17]) != 0 ? 1 : 0) : 1;
    int bcn_cache_mb     = (argc >= 19 && argv[18] && argv[18][0]) ? atoi(argv[18]) : 0;
    const char* gfx_backend_arg = (argc >= 20 && argv[19] && argv[19][0]) ? argv[19] : getenv("SKYRECOM_GRAPHICS_BACKEND");
    if (gfx_backend_arg &&
        (host_str_contains_icase(gfx_backend_arg, "malvyr") || strcmp(gfx_backend_arg, "1") == 0)) {
        s_active_graphics_backend = GRAPHICS_BACKEND_MALVYR_9;
    } else {
        s_active_graphics_backend = GRAPHICS_BACKEND_MALVYR_9;
    }
    s_malvyr_trace_unsupported = 0;
    if (!getenv("MALVYR_TRACE_UNSUPPORTED")) {
        unsetenv("MALVYR_TRACE_UNSUPPORTED");
    }
    /* argv[21]: optional sanitized custom driver ID for per-driver isolated shader/BCn caches */
    s_custom_driver_id[0] = '\0';
    if (argc >= 22 && argv[21] && argv[21][0]) {
        size_t o = 0;
        for (const char* p = argv[21]; *p && o + 1 < sizeof(s_custom_driver_id); ++p) {
            char c = *p;
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.') {
                s_custom_driver_id[o++] = c;
            }
        }
        s_custom_driver_id[o] = '\0';
    }
    /* argv[22]: optional CLOCK_MONOTONIC clock mode (1 = default kernel CLOCK_MONOTONIC, 0 = raw ARM cntvct_el0) */
    int use_monotonic_clock = (argc >= 23 && argv[22] && argv[22][0]) ? (atoi(argv[22]) != 0 ? 1 : 0) : 1;
    skyrecom_win32_set_use_monotonic_clock(use_monotonic_clock);
    /* argv[23]: optional RAM Saver mode (0 = OFF by default on >4 GB; 1 = ON by default on <=4 GB) */
    int ram_saver_enabled = (argc >= 24 && argv[23] && argv[23][0]) ? (atoi(argv[23]) != 0 ? 1 : 0) : 0;
    skyrecom_set_ram_saver_enabled(ram_saver_enabled);
    skyrecom_set_ram_saver_trim_cb(ram_saver_enabled ? host_ram_saver_trim : NULL);
    setenv("MALVYR_RAM_SAVER", ram_saver_enabled ? "1" : "0", 1);

    /* MALVYR 9: 0 = Ilimitado (sem limite por padrão) */
    if (bcn_cache_mb < 0) bcn_cache_mb = 0;
    if (bcn_cache_mb > 0 && bcn_cache_mb < 64) bcn_cache_mb = 64;
    if (bcn_cache_mb > 4096) bcn_cache_mb = 4096;
    {
        char bmb_buf[16];
        snprintf(bmb_buf, sizeof(bmb_buf), "%d", bcn_cache_mb);
        setenv("MALVYR_BCN_CACHE_BUDGET_MB", bmb_buf, 1);
    }
    setenv("MALVYR_STRETCH_TO_SCREEN", stretch_to_screen ? "1" : "0", 1);
    skyrecom_graphics_set_stretch_to_screen(stretch_to_screen);
    skyrecom_ui_set_ultrawide_fix(ultrawide_fix);
    LOGI("SKYRECOM_DISPLAY: backend=%s(%d) trace_unsupported=%d stretch=%u ultrawide_fix=%d bcn_cache_budget=%s",
         skyrecom_graphics_backend_name(s_active_graphics_backend), (int)s_active_graphics_backend,
         s_malvyr_trace_unsupported, stretch_to_screen, ultrawide_fix,
         getenv("MALVYR_BCN_CACHE_BUDGET_MB") ? getenv("MALVYR_BCN_CACHE_BUDGET_MB") : "0");

    /* Step 0: Configure custom Vulkan driver via libadrenotools strictly BEFORE D3D9 backend / Vulkan init */
    setup_vulkan_driver_before_malvyr(hook_lib_dir, tmp_lib_dir, custom_driver_dir, custom_driver_name);

    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    SDL_SetHint("SDL_ANDROID_TRAP_BACK_BUTTON", "1");
    /* Touch input is handled exclusively by VirtualGamepadView with unbuffered dispatch;
     * prevent SDL3 from synthesizing duplicate mouse/finger events from stray screen touches. */
    SDL_SetHint("SDL_TOUCH_MOUSE_EVENTS", "0");
    SDL_SetHint("SDL_MOUSE_TOUCH_EVENTS", "0");
    /* Disable SDL3 HIDAPI/Joystick subsystems completely: Android InputManager in SkyrimSDLActivity
     * handles all USB & Bluetooth physical controllers instantaneously with zero USB permission popups
     * and zero reconnect delays. */
    SDL_SetHint("SDL_JOYSTICK_HIDAPI", "0");
    SDL_SetHint("SDL_JOYSTICK_HIDAPI_PS4", "0");
    SDL_SetHint("SDL_JOYSTICK_HIDAPI_PS5", "0");
    SDL_SetHint("SDL_JOYSTICK_HIDAPI_XBOX", "0");
    SDL_SetHint("SDL_JOYSTICK_HIDAPI_SWITCH", "0");
    SDL_SetHint("SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "0");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
        LOGE("SDL_Init failed: %s", SDL_GetError());
        return 1;
    }

    Uint64 win_flags = SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_FULLSCREEN;
    if (!s_adrenotools_vk_handle) {
        win_flags |= SDL_WINDOW_VULKAN;
    }
    SDL_Window* win = SDL_CreateWindow("SKYRECOM LE", 1280, 720, win_flags);
    if (!win) {
        LOGE("SDL_CreateWindow failed: %s", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    s_held_sdl_window = win;
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        /* Drain initial window creation events */
    }
    int pw = 0, ph = 0;
    SDL_GetWindowSizeInPixels(win, &pw, &ph);
    pthread_mutex_lock(&s_window_lifecycle_mtx);
    __atomic_store_n(&s_app_surface_paused, 0, __ATOMIC_RELEASE);
    void* sdl_aw = SDL_GetPointerProperty(
        SDL_GetWindowProperties(win), SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, NULL);
    if (s_acquired_android_window) {
        s_held_android_native_window = (void*)s_acquired_android_window;
    } else if (sdl_aw) {
        ANativeWindow_acquire((ANativeWindow*)sdl_aw);
        s_acquired_android_window = (ANativeWindow*)sdl_aw;
        s_held_android_native_window = sdl_aw;
    } else {
        s_held_android_native_window = NULL;
    }
    pthread_mutex_unlock(&s_window_lifecycle_mtx);
    LOGI("SKYRECOM_SDL_WINDOW ready=%p anative=%p pixels=%dx%d root='%s' mode=%s backend=%s target=%dx%d load_save='%s'",
         (void*)win, s_held_android_native_window, pw, ph, root, mode,
         skyrecom_graphics_backend_name(s_active_graphics_backend), rw, rh, load_save);
    if (s_active_graphics_backend == GRAPHICS_BACKEND_MALVYR_9) {
        skyrecom_graphics_set_sdl_window(win);
        if (s_held_android_native_window) {
            skyrecom_graphics_set_native_window(s_held_android_native_window);
        }
    } else {
        skyrecom_graphics_set_sdl_window(win);
    }

    skyrecom_sdl_worker_args_t wargs;
    memset(&wargs, 0, sizeof(wargs));
    snprintf(wargs.root, sizeof(wargs.root), "%s", root);
    if (root && root[0]) {
        snprintf(s_pgo_dump_path, sizeof(s_pgo_dump_path), "%s/SKYRECOM/pgo_skyrim.profraw", root);
    }
    snprintf(wargs.mode, sizeof(wargs.mode), "%s", mode);
    snprintf(wargs.load_save, sizeof(wargs.load_save), "%s", load_save);
    wargs.load_save_force = load_save_force;
    wargs.render_w = (rw > 0) ? rw : 1280;
    wargs.render_h = (rh > 0) ? rh : 720;
    wargs.window = win;
    wargs.native_window = s_held_android_native_window;

    /* Unlock default HyperOS 4-6 mask BEFORE spawning game/MALVYR threads, then pin SDL event loop to efficiency cores */
    skyrecom_affinity_apply_current(SKYRECOM_THREAD_ROLE_WORKER);

    /* Use an 8 MiB stack (Android Bionic default is only 1 MiB, which Mesa/PanVK NIR compiler can overflow!) */
    pthread_t th;
    pthread_attr_t th_attr;
    pthread_attr_init(&th_attr);
    pthread_attr_setstacksize(&th_attr, 8u * 1024u * 1024u);
    int th_rc = pthread_create(&th, &th_attr, skyrecom_sdl_worker_proc, &wargs);
    pthread_attr_destroy(&th_attr);
    if (th_rc != 0) {
        LOGE("Failed to spawn Skyrim guest worker thread");
        skyrecom_graphics_set_sdl_window(NULL);
        s_held_sdl_window = NULL;
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 1;
    }
    skyrecom_affinity_apply_current(SKYRECOM_THREAD_ROLE_IO);

    uint64_t start_ms = SDL_GetTicks();
    uint64_t next_diag_ms = start_ms + 1000u;
    while (__atomic_load_n(&wargs.done, __ATOMIC_ACQUIRE) == 0) {
        int quit_req = 0;
        int got_any_ev = 0;
        while (SDL_PollEvent(&ev)) {
            got_any_ev = 1;
            if (ev.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED ||
                ev.type == SDL_EVENT_WINDOW_RESIZED ||
                ev.type == SDL_EVENT_WINDOW_RESTORED ||
                ev.type == SDL_EVENT_WINDOW_EXPOSED ||
                ev.type == SDL_EVENT_WINDOW_SHOWN ||
                ev.type == SDL_EVENT_DISPLAY_ORIENTATION ||
                ev.type == SDL_EVENT_DID_ENTER_FOREGROUND) {
                /* When SkyrimSDLActivity SurfaceHolder lifecycle is bound, NEVER feed raw un-refcounted
                 * SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER (can race with surfaceDestroyed -> SIGABRT!). */
                skyrecom_graphics_set_sdl_window(win);
                if (!__atomic_load_n(&s_surface_lifecycle_bound, __ATOMIC_ACQUIRE) &&
                    !__atomic_load_n(&s_app_surface_paused, __ATOMIC_ACQUIRE)) {
                    void* raw_aw = SDL_GetPointerProperty(
                        SDL_GetWindowProperties(win), SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, NULL);
                    if (raw_aw) {
                        pthread_mutex_lock(&s_window_lifecycle_mtx);
                        if (raw_aw != (void*)s_acquired_android_window) {
                            skyrecom_graphics_set_native_window(NULL);
                            if (s_acquired_android_window) ANativeWindow_release(s_acquired_android_window);
                            ANativeWindow_acquire((ANativeWindow*)raw_aw);
                            s_acquired_android_window = (ANativeWindow*)raw_aw;
                        }
                        s_held_android_native_window = (void*)s_acquired_android_window;
                        skyrecom_graphics_set_native_window(s_held_android_native_window);
                        pthread_mutex_unlock(&s_window_lifecycle_mtx);
                    }
                }
            } else if (ev.type == SDL_EVENT_WILL_ENTER_BACKGROUND ||
                       ev.type == SDL_EVENT_WINDOW_MINIMIZED ||
                       ev.type == SDL_EVENT_WINDOW_HIDDEN) {
                host_detach_android_window_sync();
            } else if (ev.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
                skyrecom_input_release_all_on_focus_lost();
            } else if (ev.type == SDL_EVENT_KEY_DOWN || ev.type == SDL_EVENT_KEY_UP) {
                uint8_t dik = sdl_scancode_to_dik(ev.key.scancode);
                if (dik != 0u) {
                    skyrecom_input_key_event(dik, ev.type == SDL_EVENT_KEY_DOWN ? 1 : 0);
                }
            } else if (ev.type == SDL_EVENT_TEXT_INPUT) {
                if (ev.text.text && skyrecom_input_is_text_input_active()) {
                    const unsigned char* s = (const unsigned char*)ev.text.text;
                    while (*s) {
                        uint32_t cp = 0u;
                        if (*s < 0x80u) { cp = *s++; }
                        else if ((*s & 0xE0u) == 0xC0u && s[1]) { cp = ((s[0] & 0x1Fu) << 6) | (s[1] & 0x3Fu); s += 2; }
                        else if ((*s & 0xF0u) == 0xE0u && s[1] && s[2]) { cp = ((s[0] & 0x0Fu) << 12) | ((s[1] & 0x3Fu) << 6) | (s[2] & 0x3Fu); s += 3; }
                        else { s++; }
                        if (cp >= 0x20u && cp <= 0xFFFFu) skyrecom_input_unicode_char((uint16_t)cp);
                    }
                }
            } else if (ev.type == SDL_EVENT_MOUSE_MOTION) {
                if (ev.motion.which != SDL_TOUCH_MOUSEID) {
                    if (skyrecom_input_is_cursor_menu_open()) {
                        skyrecom_input_set_touch_mouse_mode(1);
                    }
                    skyrecom_input_mouse_delta((int32_t)ev.motion.xrel, (int32_t)ev.motion.yrel, 0, s_phys_mouse_btns);
                    skyrecom_win_set_cursor_pos((int)ev.motion.x, (int)ev.motion.y);
                }
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN || ev.type == SDL_EVENT_MOUSE_BUTTON_UP) {
                if (ev.button.which != SDL_TOUCH_MOUSEID) {
                    uint8_t bit = 0u;
                    if (ev.button.button == SDL_BUTTON_LEFT)        bit = 0x01u;
                    else if (ev.button.button == SDL_BUTTON_RIGHT)  bit = 0x02u;
                    else if (ev.button.button == SDL_BUTTON_MIDDLE) bit = 0x04u;
                    else if (ev.button.button == SDL_BUTTON_X1)     bit = 0x08u;
                    else if (ev.button.button == SDL_BUTTON_X2)     bit = 0x10u;
                    if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                        s_phys_mouse_btns |= bit;
                        if (skyrecom_input_is_cursor_menu_open()) skyrecom_input_set_touch_mouse_mode(1);
                    } else {
                        s_phys_mouse_btns &= (uint8_t)(~bit);
                    }
                    skyrecom_input_mouse_delta(0, 0, 0, s_phys_mouse_btns);
                }
            } else if (ev.type == SDL_EVENT_MOUSE_WHEEL) {
                if (ev.wheel.which != SDL_TOUCH_MOUSEID) {
                    int32_t dz = (int32_t)(ev.wheel.y * 120.0f);
                    skyrecom_input_mouse_delta(0, 0, dz, s_phys_mouse_btns);
                }
            } else if (ev.type == SDL_EVENT_QUIT || ev.type == SDL_EVENT_TERMINATING) {
                LOGI("SDL quit/terminating event received");
                quit_req = 1;
                break;
            }
        }
        /* Dispatch any pending XInputSetState rumble updates to connected physical SDL3 gamepads */
        for (uint32_t i = 0; i < SKYRECOM_MAX_GAMEPADS; ++i) {
            uint16_t rl = 0u, rr = 0u;
            if (skyrecom_input_consume_rumble(i, &rl, &rr) && s_sdl_pads[i]) {
                SDL_RumbleGamepad(s_sdl_pads[i], rl, rr, (rl || rr) ? 400u : 0u);
            }
        }
        if (quit_req) {
            break;
        }
        /* Guaranteed kernel sleep: SDL3 Android SDL_WaitEventTimeout can spin without sleeping,
         * burning 100% of a core and thermally throttling the SoC. Sleep 8ms when active, 16ms idle. */
        {
            struct timespec sdl_ts;
            sdl_ts.tv_sec = 0;
            sdl_ts.tv_nsec = got_any_ev ? 8000000L : 16000000L;
            nanosleep(&sdl_ts, NULL);
        }
        uint64_t now_ms = SDL_GetTicks();
        static uint64_t s_next_pgo_ms = 0u;
        if (s_next_pgo_ms == 0u) s_next_pgo_ms = now_ms + 15000u;
        if (now_ms >= s_next_pgo_ms) {
            s_next_pgo_ms = now_ms + 15000u;
            maybe_dump_pgo_profile("periodic_15s");
        }
        static uint64_t s_next_prof_poll_ms = 0u;
        if (now_ms >= s_next_prof_poll_ms) {
            s_next_prof_poll_ms = now_ms + 1000u;
            maybe_run_ondemand_main_profile(wargs.root, s_main_guest_os_tid);
        }
        if (now_ms >= next_diag_ms) {
            /* Onda 1: Rebalance threads rapidly during first 12s warmup, then only every 15s
             * to avoid scanning /proc/self/task every 2s during gameplay. */
            next_diag_ms = now_ms + ((now_ms < 12000u) ? 2000u : 15000u);
            skyrecom_affinity_rebalance_process_threads(s_main_guest_os_tid);
            static int s_hb_optin = -1;
            if (s_hb_optin < 0) {
                const char* hv = getenv("SKYRECOM_HEARTBEAT_LOG");
                s_hb_optin = (hv && hv[0] == '1') ? 1 : 0;
            }
            if (s_hb_optin) {
                skyrecom_graphics_diag_t gdiag;
                skyrecom_dispatcher_stats_t dstats;
                uint64_t vfs_reads = 0, vfs_bytes = 0;
                skyrecom_graphics_get_diag(&gdiag);
                skyrecom_dispatcher_get_stats(&dstats);
                skyrecom_vfs_get_io_stats(&vfs_reads, &vfs_bytes);
                uint32_t cur_va = __atomic_load_n(&g_main_cpu_ctx.cur_func, __ATOMIC_RELAXED);
                uint32_t cur_esp = __atomic_load_n(&g_main_cpu_ctx.r_esp, __ATOMIC_RELAXED);
                uint64_t icalls = __atomic_load_n(&g_main_cpu_ctx.icall_count, __ATOMIC_RELAXED);
                size_t mem_c = skyrecom_memory_get_committed_bytes() >> 20;
                size_t mem_r = skyrecom_memory_get_reserved_bytes() >> 20;
                uint32_t rc[4] = {0}, rt[4] = {0};
                skyrecom_dispatcher_get_recent_lookups(rc, rt, 4u);
                LOGI("SKYRECOM_HEARTBEAT t=%llums cur_va=0x%08X esp=0x%08X icalls=%llu lookups=%llu mem=%zuM/%zuM vfs_reads=%llu vfs_bytes=%llu dev=%llu clear=%llu draw=%llu present=%llu wrappers=%u lkp=[%08X->%08X,%08X->%08X,%08X->%08X,%08X->%08X]",
                     (unsigned long long)now_ms,
                     cur_va,
                     cur_esp,
                     (unsigned long long)icalls,
                     (unsigned long long)dstats.total_lookups,
                     mem_c, mem_r,
                     (unsigned long long)vfs_reads,
                     (unsigned long long)vfs_bytes,
                     (unsigned long long)gdiag.created_device_count,
                     (unsigned long long)gdiag.clear_calls,
                     (unsigned long long)gdiag.draw_calls,
                     (unsigned long long)gdiag.present_calls,
                     gdiag.active_wrappers,
                     rc[0], rt[0], rc[1], rt[1], rc[2], rt[2], rc[3], rt[3]);
            }
        }
    }

    pthread_join(th, NULL);
    close_all_sdl_gamepads();
    skyrecom_graphics_set_sdl_window(NULL);
    s_held_sdl_window = NULL;
    SDL_DestroyWindow(win);
    SDL_Quit();
    LOGI("SKYRECOM_SDL_EXIT %s", wargs.report);
    return 0;
}

JNIEXPORT jstring JNICALL
Java_com_skyrecom_le_MainActivity_nativeGetLiveMonitorJson(JNIEnv* env, jclass cls, jstring j_root) {
    (void)cls;
    const char* root = (*env)->GetStringUTFChars(env, j_root, NULL);
    char log_path[640];
    snprintf(log_path, sizeof(log_path), "%s/SKYRECOM/Recomp/Logs/skyrecom_session.log", root);
    FILE* fp = fopen(log_path, "rb");
    char buf[4096] = "Aguardando primeira execucao (SKYRECOM/Recomp/Logs/skyrecom_session.log)";
    if (fp) {
        size_t n = fread(buf, 1, sizeof(buf) - 1, fp);
        buf[n] = '\0';
        fclose(fp);
    }
    (*env)->ReleaseStringUTFChars(env, j_root, root);
    return (*env)->NewStringUTF(env, buf);
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_VirtualGamepadView_nativeSetVirtualGamepadState(
        JNIEnv* env, jclass cls, jint buttons, jint lt, jint rt, jint lx, jint ly, jint rx, jint ry) {
    (void)env; (void)cls;
    skyrecom_input_virtual_set_state(
        (uint16_t)(buttons & 0xFFFF),
        (uint8_t)(lt & 0xFF), (uint8_t)(rt & 0xFF),
        (int16_t)lx, (int16_t)ly, (int16_t)rx, (int16_t)ry);
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_VirtualGamepadView_nativeClearVirtualGamepadState(JNIEnv* env, jclass cls) {
    (void)env; (void)cls;
    skyrecom_input_virtual_clear();
}

JNIEXPORT jboolean JNICALL
Java_com_skyrecom_le_VirtualGamepadView_nativeHasPhysicalGamepad(JNIEnv* env, jclass cls) {
    (void)env; (void)cls;
    return skyrecom_input_has_physical_gamepad() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_VirtualGamepadView_nativeToggleConsole(JNIEnv* env, jclass cls) {
    (void)env; (void)cls;
    /* DIK_GRAVE (0x29) toggles Skyrim's native Console even with gamepad enabled */
    skyrecom_input_key_tap(0x29u);
}

JNIEXPORT jboolean JNICALL
Java_com_skyrecom_le_VirtualGamepadView_nativeIsMapMenuOpen(JNIEnv* env, jclass cls) {
    (void)env; (void)cls;
    if (!__atomic_load_n(&s_runtime_up, __ATOMIC_ACQUIRE)) return JNI_FALSE;
    return skyrecom_input_is_map_menu_open() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_skyrecom_le_VirtualGamepadView_nativeIsCursorMenuOpen(JNIEnv* env, jclass cls) {
    (void)env; (void)cls;
    if (!__atomic_load_n(&s_runtime_up, __ATOMIC_ACQUIRE)) return JNI_FALSE;
    return skyrecom_input_is_cursor_menu_open() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jint JNICALL
Java_com_skyrecom_le_VirtualGamepadView_nativeGetControlProfile(JNIEnv* env, jclass cls) {
    (void)env; (void)cls;
    if (!__atomic_load_n(&s_runtime_up, __ATOMIC_ACQUIRE)) return 0;
    return (jint)skyrecom_input_get_control_profile();
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_VirtualGamepadView_nativeSendVirtualKey(JNIEnv* env, jclass cls, jint dikCode, jboolean pressed) {
    (void)env; (void)cls;
    uint8_t dik = (uint8_t)(dikCode & 0xFF);
    if (dik == 0u) return;

    /* Native engine actions & menu toggles: NEVER fall through to DirectInput8
     * (prevents double-trigger on 1 tap and avoids conflicting with gamepad mode). */
    if (dik == 0x3Fu) { /* F5 = QuickSave */
        if (pressed == JNI_TRUE) skyrecom_request_quicksave();
        return;
    }
    if (dik == 0x43u) { /* F9 = QuickLoad */
        if (pressed == JNI_TRUE) skyrecom_request_quickload();
        return;
    }
    if (dik == 0x17u || dik == 0x32u || dik == 0x24u || dik == 0x19u || dik == 0x10u ||
        dik == 0x01u || dik == 0x14u || dik == 0x0Fu) {
        if (pressed == JNI_TRUE) {
            skyrecom_input_set_touch_mouse_mode(0);
            if (dik == 0x17u)      skyrecom_request_menu_toggle(1); /* I   = Inventory */
            else if (dik == 0x32u) skyrecom_request_menu_toggle(2); /* M   = Map */
            else if (dik == 0x24u) skyrecom_request_menu_toggle(3); /* J   = Journal (Quests) */
            else if (dik == 0x19u) skyrecom_request_menu_toggle(4); /* P   = Magic */
            else if (dik == 0x10u) skyrecom_request_menu_toggle(5); /* Q   = Favorites */
            else if (dik == 0x01u) skyrecom_request_menu_toggle(6); /* Esc = Journal (System/Pause) */
            else if (dik == 0x14u) skyrecom_request_menu_toggle(7); /* T   = Sleep/Wait */
            else if (dik == 0x0Fu) skyrecom_request_menu_toggle(8); /* Tab = TweenMenu / Back */
        }
        return;
    }

    /* Tap-once discrete keys (Hotkeys 1..8): emit a single clean DI8 tap on press
     * so holding a finger 80-150ms never fires 5-9 repeated frames in BSWin32KeyboardDevice::Poll! */
    if (dik >= 0x02u && dik <= 0x09u) {
        if (pressed == JNI_TRUE) {
            skyrecom_input_key_tap(dik);
        }
        return;
    }

    skyrecom_input_key_event(dik, pressed == JNI_TRUE ? 1 : 0);
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_VirtualGamepadView_nativeSetTouchMouseMode(JNIEnv* env, jclass cls, jboolean active) {
    (void)env; (void)cls;
    skyrecom_input_set_touch_mouse_mode(active == JNI_TRUE ? 1 : 0);
}

JNIEXPORT jboolean JNICALL
Java_com_skyrecom_le_VirtualGamepadView_nativeIsTouchMouseMode(JNIEnv* env, jclass cls) {
    (void)env; (void)cls;
    return skyrecom_input_is_touch_mouse_mode() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_VirtualGamepadView_nativeInjectMouseDelta(
        JNIEnv* env, jclass cls, jint dx, jint dy, jint dz, jint buttonMask) {
    (void)env; (void)cls;
    skyrecom_input_mouse_delta((int32_t)dx, (int32_t)dy, (int32_t)dz, (uint8_t)(buttonMask & 0xFF));
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_VirtualGamepadView_nativeInjectTouchCameraMouse(
        JNIEnv* env, jclass cls, jint dx, jint dy) {
    (void)env; (void)cls;
    skyrecom_input_touch_camera_delta((int32_t)dx, (int32_t)dy);
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_VirtualGamepadView_nativeInjectNativeTouchCameraRadians(
        JNIEnv* env, jclass cls, jfloat dyawRad, jfloat dpitchRad) {
    (void)env; (void)cls;
    skyrecom_input_native_touch_camera_rad((float)dyawRad, (float)dpitchRad);
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_VirtualGamepadView_nativeSetTouchCameraFingerDown(
        JNIEnv* env, jclass cls, jboolean down) {
    (void)env; (void)cls;
    skyrecom_input_set_touch_camera_finger_down(down == JNI_TRUE ? 1 : 0);
}

JNIEXPORT jboolean JNICALL
Java_com_skyrecom_le_VirtualGamepadView_nativeGetCursorNorm(JNIEnv* env, jclass cls, jfloatArray j_out2) {
    (void)cls;
    if (!j_out2 || (*env)->GetArrayLength(env, j_out2) < 2) return JNI_FALSE;
    float nx = 0.5f, ny = 0.5f;
    if (!skyrecom_input_get_menu_cursor_norm(&nx, &ny)) return JNI_FALSE;
    jfloat buf[2] = { nx, ny };
    (*env)->SetFloatArrayRegion(env, j_out2, 0, 2, buf);
    return JNI_TRUE;
}

JNIEXPORT jboolean JNICALL
Java_com_skyrecom_le_VirtualGamepadView_nativeIsOverlayUiActive(JNIEnv* env, jclass cls) {
    (void)env; (void)cls;
    return skyrecom_win_is_overlay_ui_active() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_skyrecom_le_VirtualGamepadView_nativeGetBackbufferInfo(JNIEnv* env, jclass cls, jintArray j_out3) {
    (void)cls;
    if (!j_out3 || (*env)->GetArrayLength(env, j_out3) < 3) return JNI_FALSE;
    uint32_t bw = 0u, bh = 0u;
    int stretch = 0;
    skyrecom_graphics_get_backbuffer_info(&bw, &bh, &stretch);
    if (bw == 0u || bh == 0u) return JNI_FALSE;
    jint buf[3] = { (jint)bw, (jint)bh, (jint)stretch };
    (*env)->SetIntArrayRegion(env, j_out3, 0, 3, buf);
    return JNI_TRUE;
}

/* Direct 1:1 touch injection for Win32 / Dear ImGui overlays (KHA-OS, SKSE Menu Framework, etc.)
 * action: 0 = DOWN, 1 = MOVE, 2 = UP, 3 = CANCEL_DOWN (move offscreen + release without clicking)
 * button: 0 = Left Mouse Button, 1 = Right Mouse Button */
JNIEXPORT void JNICALL
Java_com_skyrecom_le_VirtualGamepadView_nativeOverlayTouch(JNIEnv* env, jclass cls, jint action, jint gx, jint gy, jint button) {
    (void)env; (void)cls;
    int btn = (button == 1) ? 1 : 0;
    uint32_t wm_down = (btn == 0) ? 0x0201u /* WM_LBUTTONDOWN */ : 0x0204u /* WM_RBUTTONDOWN */;
    uint32_t wm_up   = (btn == 0) ? 0x0202u /* WM_LBUTTONUP */   : 0x0205u /* WM_RBUTTONUP */;
    uint32_t mk_btn  = (btn == 0) ? 0x0001u /* MK_LBUTTON */     : 0x0002u /* MK_RBUTTON */;

    if (action == 3) {
        /* Cancel accidental button press when transitioning into 2-finger scroll */
        uint32_t off_lp = (((uint32_t)(int16_t)-100 & 0xFFFFu) << 16) | ((uint32_t)(int16_t)-100 & 0xFFFFu);
        skyrecom_input_set_mouse_button(btn, 0);
        skyrecom_win_post_guest_msg(0u, 0x0200u /* WM_MOUSEMOVE */, 0u, off_lp);
        skyrecom_win_post_guest_msg(0u, wm_up, 0u, off_lp);
        return;
    }

    skyrecom_win_set_cursor_pos((int)gx, (int)gy);
    uint32_t lp = (((uint32_t)(int16_t)gy & 0xFFFFu) << 16) | ((uint32_t)(int16_t)gx & 0xFFFFu);

    if (action == 0) {
        skyrecom_input_set_mouse_button(btn, 1);
        skyrecom_win_post_guest_msg(0u, 0x0200u /* WM_MOUSEMOVE */, 0u, lp);
        skyrecom_win_post_guest_msg(0u, wm_down, mk_btn, lp);
    } else if (action == 1) {
        skyrecom_win_post_guest_msg(0u, 0x0200u /* WM_MOUSEMOVE */, mk_btn, lp);
    } else if (action == 2) {
        skyrecom_input_set_mouse_button(btn, 0);
        skyrecom_win_post_guest_msg(0u, 0x0200u /* WM_MOUSEMOVE */, 0u, lp);
        skyrecom_win_post_guest_msg(0u, wm_up, 0u, lp);
    }
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_VirtualGamepadView_nativeOverlayScroll(JNIEnv* env, jclass cls, jint gx, jint gy, jint wheelDelta) {
    (void)env; (void)cls;
    skyrecom_win_set_cursor_pos((int)gx, (int)gy);
    uint32_t wp = ((uint32_t)(int16_t)wheelDelta & 0xFFFFu) << 16;
    uint32_t lp = (((uint32_t)(int16_t)gy & 0xFFFFu) << 16) | ((uint32_t)(int16_t)gx & 0xFFFFu);
    skyrecom_win_post_guest_msg(0u, 0x0200u /* WM_MOUSEMOVE */, 0u, lp);
    skyrecom_win_post_guest_msg(0u, 0x020Au /* WM_MOUSEWHEEL */, wp, lp);
}

static void apply_phys_map_jarray(JNIEnv* env, jintArray j_map) {
    if (!j_map) { skyrecom_input_reset_phys_button_map(); return; }
    jsize len = (*env)->GetArrayLength(env, j_map);
    if (len < SKYRECOM_PHYS_BTN_COUNT) { skyrecom_input_reset_phys_button_map(); return; }
    jint raw[SKYRECOM_PHYS_BTN_COUNT];
    (*env)->GetIntArrayRegion(env, j_map, 0, SKYRECOM_PHYS_BTN_COUNT, raw);
    uint32_t umap[SKYRECOM_PHYS_BTN_COUNT];
    for (int i = 0; i < SKYRECOM_PHYS_BTN_COUNT; ++i) umap[i] = (uint32_t)raw[i];
    skyrecom_input_set_phys_button_map(umap);
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_PhysicalGamepadMapper_nativeSetPhysicalButtonMap(JNIEnv* env, jclass cls, jintArray j_map) {
    (void)cls;
    apply_phys_map_jarray(env, j_map);
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_PhysicalGamepadMapper_nativeSetPreferredPhysicalGamepad(
        JNIEnv* env, jclass cls, jstring j_name, jboolean j_lock_always) {
    (void)cls;
    const char* nm = j_name ? (*env)->GetStringUTFChars(env, j_name, NULL) : NULL;
    skyrecom_input_set_preferred_physical(nm ? nm : "", j_lock_always ? 1 : 0);
    skyrecom_vfs_set_button_icon_theme(skyrecom_input_get_resolved_icon_theme());
    LOGI("SKYRECOM_GAMEPAD: Preferred physical controller='%s' lock_always=%d",
         nm ? nm : "(auto)", j_lock_always ? 1 : 0);
    if (nm) (*env)->ReleaseStringUTFChars(env, j_name, nm);
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_PhysicalGamepadMapper_nativeSetButtonIconsMode(
        JNIEnv* env, jclass cls, jint j_mode, jint j_initial_hint_theme) {
    (void)env; (void)cls;
    skyrecom_input_set_initial_icon_hint((int)j_initial_hint_theme);
    skyrecom_input_set_button_icons_mode((int)j_mode);
    int resolved_theme = skyrecom_input_get_resolved_icon_theme();
    skyrecom_vfs_set_button_icon_theme(resolved_theme);
    LOGI("SKYRECOM_ICONS: Button icons mode=%d (0=Auto, 1=Xbox, 2=PS, 3=Nintendo) hint=%d resolved_theme=%d",
         (int)j_mode, (int)j_initial_hint_theme, resolved_theme);
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_SkyrimSDLActivity_nativeSetSkyUiActive(
        JNIEnv* env, jclass cls, jboolean j_active) {
    (void)env; (void)cls;
    skyrecom_ui_set_skyui_active(j_active ? 1 : 0);
    LOGI("SKYRECOM_ICONS: SkyUI active=%d (auto-detected)", j_active ? 1 : 0);
}

/* Canonical Native Android InputManager Physical Gamepad Bridge (zero USB permission,
 * instant frame-0 detection, instant hot-plug/unplug, single-JNI-call batched axis updates,
 * shared single-source-of-truth for Launcher, Game, and In-Game Drawer). */
static void host_android_gamepad_connect(JNIEnv* env, jint dev_id, jstring j_name,
                                         jint vid, jint pid, jboolean j_is_ps, jboolean j_is_nin) {
    const char* nm = j_name ? (*env)->GetStringUTFChars(env, j_name, NULL) : NULL;
    uint32_t synth_id = 0xA0000000u | (uint32_t)(dev_id & 0xFFFF);
    int slot = skyrecom_input_physical_connect(synth_id, nm ? nm : "Android Gamepad");
    if (slot >= 0) {
        int is_ps  = (j_is_ps || is_playstation_controller(nm, (uint16_t)vid)) ? 1 : 0;
        int is_nin = (j_is_nin || (uint16_t)vid == 0x057Eu) ? 1 : 0;
        skyrecom_input_physical_set_is_playstation(synth_id, is_ps);
        skyrecom_input_physical_set_is_nintendo(synth_id, is_nin);
        skyrecom_vfs_set_button_icon_theme(skyrecom_input_get_resolved_icon_theme());
        LOGI("Android Physical Gamepad connected: slot=%d devId=%d synth=0x%08X name='%s' vid=0x%04X pid=0x%04X ps=%d nin=%d theme=%d",
             slot, (int)dev_id, (unsigned)synth_id, nm ? nm : "Android Gamepad",
             (unsigned)(vid & 0xFFFF), (unsigned)(pid & 0xFFFF),
             is_ps, is_nin, skyrecom_input_get_resolved_icon_theme());
    }
    if (nm) (*env)->ReleaseStringUTFChars(env, j_name, nm);
}

static void host_android_gamepad_disconnect(jint dev_id) {
    uint32_t synth_id = 0xA0000000u | (uint32_t)(dev_id & 0xFFFF);
    skyrecom_input_physical_disconnect(synth_id);
    skyrecom_vfs_set_button_icon_theme(skyrecom_input_get_resolved_icon_theme());
    LOGI("Android Physical Gamepad disconnected: devId=%d synth=0x%08X theme=%d",
         (int)dev_id, (unsigned)synth_id, skyrecom_input_get_resolved_icon_theme());
}

static void host_android_gamepad_button(jint dev_id, jint logical_slot, jboolean pressed) {
    uint32_t synth_id = 0xA0000000u | (uint32_t)(dev_id & 0xFFFF);
    skyrecom_input_physical_set_logical_button(synth_id, (int)logical_slot, pressed ? 1 : 0);
}

static void host_android_gamepad_axis(jint dev_id, jint axis, jint raw_val) {
    if (axis < 0 || axis > 5) return;
    uint32_t synth_id = 0xA0000000u | (uint32_t)(dev_id & 0xFFFF);
    skyrecom_input_physical_set_axis(synth_id, (skyrecom_gamepad_axis_t)axis, (int16_t)raw_val);
}

static void host_android_gamepad_axes_batch(jint dev_id,
                                            jint lx, jint ly, jint rx, jint ry,
                                            jint lt, jint rt, jint trig_mask) {
    uint32_t synth_id = 0xA0000000u | (uint32_t)(dev_id & 0xFFFF);
    skyrecom_input_physical_set_axis(synth_id, SKYRECOM_AXIS_LX, (int16_t)lx);
    skyrecom_input_physical_set_axis(synth_id, SKYRECOM_AXIS_LY, (int16_t)ly);
    skyrecom_input_physical_set_axis(synth_id, SKYRECOM_AXIS_RX, (int16_t)rx);
    skyrecom_input_physical_set_axis(synth_id, SKYRECOM_AXIS_RY, (int16_t)ry);
    if (trig_mask & 1) skyrecom_input_physical_set_axis(synth_id, SKYRECOM_AXIS_LT, (int16_t)lt);
    if (trig_mask & 2) skyrecom_input_physical_set_axis(synth_id, SKYRECOM_AXIS_RT, (int16_t)rt);
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_PhysicalControllerManager_nativeConnect(
        JNIEnv* env, jclass cls, jint dev_id, jstring j_name,
        jint vid, jint pid, jboolean j_is_ps, jboolean j_is_nin) {
    (void)cls;
    host_android_gamepad_connect(env, dev_id, j_name, vid, pid, j_is_ps, j_is_nin);
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_PhysicalControllerManager_nativeDisconnect(
        JNIEnv* env, jclass cls, jint dev_id) {
    (void)env; (void)cls;
    host_android_gamepad_disconnect(dev_id);
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_PhysicalControllerManager_nativeButton(
        JNIEnv* env, jclass cls, jint dev_id, jint logical_slot, jboolean pressed) {
    (void)env; (void)cls;
    host_android_gamepad_button(dev_id, logical_slot, pressed);
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_PhysicalControllerManager_nativeAxesBatch(
        JNIEnv* env, jclass cls, jint dev_id,
        jint lx, jint ly, jint rx, jint ry, jint lt, jint rt, jint trig_mask) {
    (void)env; (void)cls;
    host_android_gamepad_axes_batch(dev_id, lx, ly, rx, ry, lt, rt, trig_mask);
}

JNIEXPORT jstring JNICALL
Java_com_skyrecom_le_PhysicalControllerManager_nativeGetNativeSlotsSummary(JNIEnv* env, jclass cls) {
    (void)cls;
    char out[2048];
    size_t pos = 0u;
    out[0] = '\0';
    int primary = skyrecom_input_get_primary_physical_slot();
    for (uint32_t i = 0u; i < SKYRECOM_MAX_GAMEPADS; ++i) {
        uint32_t inst_id = 0u;
        char name[128] = {0};
        int is_ps = 0, is_nin = 0;
        if (!skyrecom_input_get_slot_info(i, &inst_id, name, sizeof(name), &is_ps, &is_nin)) continue;
        int dev_id = (int)(inst_id & 0xFFFFu);
        int theme = is_ps ? 1 : (is_nin ? 2 : 0);
        int is_prim = ((int)i == primary) ? 1 : 0;
        for (char* p = name; *p; ++p) {
            if (*p == '|' || *p == '\n' || *p == '\r') *p = ' ';
        }
        int n = snprintf(out + pos, sizeof(out) - pos, "%u|%d|%d|%d|%s\n",
                         (unsigned)i, dev_id, is_prim, theme, name);
        if (n > 0 && pos + (size_t)n < sizeof(out)) {
            pos += (size_t)n;
        }
    }
    return (*env)->NewStringUTF(env, out);
}

JNIEXPORT jintArray JNICALL
Java_com_skyrecom_le_PhysicalControllerManager_nativePollXInputState(JNIEnv* env, jclass cls) {
    (void)cls;
    SKYRECOM_XINPUT_STATE st;
    memset(&st, 0, sizeof(st));
    int phys = skyrecom_input_has_physical_gamepad();
    uint32_t rc = skyrecom_input_xinput_get_state(0u, &st);
    jint vals[9];
    vals[0] = phys ? 1 : 0;
    vals[1] = (rc == SKYRECOM_ERROR_SUCCESS) ? 1 : 0;
    vals[2] = (jint)(uint32_t)st.Gamepad.wButtons;
    vals[3] = (jint)(uint32_t)st.Gamepad.bLeftTrigger;
    vals[4] = (jint)(uint32_t)st.Gamepad.bRightTrigger;
    vals[5] = (jint)st.Gamepad.sThumbLX;
    vals[6] = (jint)st.Gamepad.sThumbLY;
    vals[7] = (jint)st.Gamepad.sThumbRX;
    vals[8] = (jint)st.Gamepad.sThumbRY;
    jintArray arr = (*env)->NewIntArray(env, 9);
    if (arr) {
        (*env)->SetIntArrayRegion(env, arr, 0, 9, vals);
    }
    return arr;
}

JNIEXPORT jint JNICALL
Java_com_skyrecom_le_PhysicalControllerManager_nativeGetSessionGen(JNIEnv* env, jclass cls) {
    (void)env; (void)cls;
    return (jint)skyrecom_input_get_session_gen();
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_SkyrimSDLActivity_nativeAndroidGamepadConnect(
        JNIEnv* env, jclass cls, jint dev_id, jstring j_name,
        jint vid, jint pid, jboolean j_is_ps, jboolean j_is_nin) {
    (void)cls;
    host_android_gamepad_connect(env, dev_id, j_name, vid, pid, j_is_ps, j_is_nin);
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_SkyrimSDLActivity_nativeAndroidGamepadDisconnect(
        JNIEnv* env, jclass cls, jint dev_id) {
    (void)env; (void)cls;
    host_android_gamepad_disconnect(dev_id);
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_SkyrimSDLActivity_nativeAndroidGamepadButton(
        JNIEnv* env, jclass cls, jint dev_id, jint logical_slot, jboolean pressed) {
    (void)env; (void)cls;
    host_android_gamepad_button(dev_id, logical_slot, pressed);
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_SkyrimSDLActivity_nativeAndroidGamepadAxis(
        JNIEnv* env, jclass cls, jint dev_id, jint axis, jint raw_val) {
    (void)env; (void)cls;
    host_android_gamepad_axis(dev_id, axis, raw_val);
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_SkyrimSDLActivity_nativeAndroidGamepadAxesBatch(
        JNIEnv* env, jclass cls, jint dev_id,
        jint lx, jint ly, jint rx, jint ry, jint lt, jint rt, jint trig_mask) {
    (void)env; (void)cls;
    host_android_gamepad_axes_batch(dev_id, lx, ly, rx, ry, lt, rt, trig_mask);
}

JNIEXPORT jstring JNICALL
Java_com_skyrecom_le_MainActivity_nativeGetGameLanguage(JNIEnv* env, jclass cls, jstring j_root) {
    (void)cls;
    const char* root = j_root ? (*env)->GetStringUTFChars(env, j_root, NULL) : NULL;
    char out[64] = "ENGLISH";
    if (root && root[0]) {
        skyrecom_launcher_bind_runtime_paths(root);
        char buf[64] = {0};
        uint32_t n = skyrecom_get_private_profile_string_a(
            "General", "sLanguage", "", buf, (uint32_t)sizeof(buf),
            "C:\\SKYRECOM\\Documents\\My Games\\Skyrim\\Skyrim.ini");
        if (n > 0 && buf[0]) {
            snprintf(out, sizeof(out), "%s", buf);
        }
    }
    if (root) (*env)->ReleaseStringUTFChars(env, j_root, root);
    return (*env)->NewStringUTF(env, out);
}

JNIEXPORT jboolean JNICALL
Java_com_skyrecom_le_MainActivity_nativeSetGameLanguage(JNIEnv* env, jclass cls, jstring j_root, jstring j_lang) {
    (void)cls;
    const char* root = j_root ? (*env)->GetStringUTFChars(env, j_root, NULL) : NULL;
    const char* lang = j_lang ? (*env)->GetStringUTFChars(env, j_lang, NULL) : NULL;
    int ok = 0;
    if (root && root[0] && lang && lang[0]) {
        skyrecom_launcher_bind_runtime_paths(root);
        ok = skyrecom_write_private_profile_string_a(
            "General", "sLanguage", lang,
            "C:\\SKYRECOM\\Documents\\My Games\\Skyrim\\Skyrim.ini") ? 1 : 0;
    }
    if (root) (*env)->ReleaseStringUTFChars(env, j_root, root);
    if (lang) (*env)->ReleaseStringUTFChars(env, j_lang, lang);
    return ok ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_skyrecom_le_SkyrimSDLActivity_nativeIsTextInputActive(JNIEnv* env, jclass cls) {
    (void)env; (void)cls;
    return skyrecom_input_is_text_input_active() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_SkyrimSDLActivity_nativeInjectUnicodeChar(JNIEnv* env, jclass cls, jint codepoint) {
    (void)env; (void)cls;
    if (codepoint > 0 && codepoint <= 0xFFFF) {
        if (skyrecom_win_is_overlay_ui_active()) {
            skyrecom_win_post_guest_msg(0u, 0x0102u /* WM_CHAR */, (uint32_t)codepoint, 1u);
        } else {
            skyrecom_input_unicode_char((uint16_t)codepoint);
        }
    }
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_SkyrimSDLActivity_nativeInjectKeyTap(JNIEnv* env, jclass cls, jint dik_scancode) {
    (void)env; (void)cls;
    if (dik_scancode > 0 && dik_scancode <= 0xFF) {
        if (skyrecom_win_is_overlay_ui_active()) {
            uint32_t vk = 0u;
            switch ((uint8_t)dik_scancode) {
                case 0x0Eu: vk = 0x08u; break; /* VK_BACK */
                case 0xD3u: vk = 0x2Eu; break; /* VK_DELETE */
                case 0x1Cu: vk = 0x0Du; break; /* VK_RETURN */
                case 0x01u: vk = 0x1Bu; break; /* VK_ESCAPE */
                case 0x0Fu: vk = 0x09u; break; /* VK_TAB */
                case 0xC8u: vk = 0x26u; break; /* VK_UP */
                case 0xD0u: vk = 0x28u; break; /* VK_DOWN */
                case 0xCBu: vk = 0x25u; break; /* VK_LEFT */
                case 0xCDu: vk = 0x27u; break; /* VK_RIGHT */
                default: break;
            }
            if (vk != 0u) {
                uint32_t sc = ((uint32_t)(dik_scancode & 0x7F)) << 16;
                skyrecom_win_post_guest_msg(0u, 0x0100u /* WM_KEYDOWN */, vk, sc | 1u);
                skyrecom_win_post_guest_msg(0u, 0x0101u /* WM_KEYUP */,   vk, sc | 0xC0000001u);
                return;
            }
        }
        skyrecom_input_key_tap((uint8_t)dik_scancode);
    }
}

/* Direct Load Overlay State:
 *   0 = idle / not direct loading
 *   1 = engine booting (PE / MALVYR 9 / BSAs / ESMs)
 *   2 = BGSSaveLoadManager::Load triggered — waiting for Skyrim Loading Menu to present 2 frames
 *   3 = Skyrim's native Loading Menu is live on swapchain -> fade out overlay!
 *   4 = done / gameplay / load failed -> dismiss overlay immediately */
static uint64_t s_dl_loading_present_base = 0u;
static int      s_dl_loading_armed = 0;

JNIEXPORT jint JNICALL
Java_com_skyrecom_le_SkyrimSDLActivity_nativeGetDirectLoadState(JNIEnv* env, jclass cls) {
    (void)env; (void)cls;
    int st = skyrecom_vfs_get_direct_load_stage();
    if (st <= 1) {
        s_dl_loading_armed = 0;
        s_dl_loading_present_base = 0u;
        return (jint)st;
    }
    if (st >= 4) {
        s_dl_loading_armed = 0;
        return 4;
    }
    if (st == 3) {
        skyrecom_graphics_diag_t gdiag;
        skyrecom_graphics_get_diag(&gdiag);
        if (!s_dl_loading_armed) {
            s_dl_loading_armed = 1;
            s_dl_loading_present_base = gdiag.present_calls;
            return 2;
        }
        /* Wait until at least 2 real frames of Skyrim's Loading Menu have presented */
        if (gdiag.present_calls >= s_dl_loading_present_base + 2u) {
            return 3;
        }
        return 2;
    }
    return 2;
}

typedef void (*pfn_m9_get_shader_progress_t)(uint32_t*, uint32_t*, uint32_t*, uint32_t*);

JNIEXPORT jintArray JNICALL
Java_com_skyrecom_le_SkyrimSDLActivity_nativeGetShaderCacheProgress(JNIEnv* env, jclass cls) {
    (void)cls;
    static void* s_prog_handle = NULL;
    static pfn_m9_get_shader_progress_t s_pfn_prog = NULL;
    uint32_t compiled = 0u, queued = 0u, total = 0u, busy = 0u;
    if (s_m9_dl_handle) {
        if (s_prog_handle != s_m9_dl_handle) {
            s_prog_handle = s_m9_dl_handle;
            s_pfn_prog = (pfn_m9_get_shader_progress_t)dlsym(
                s_m9_dl_handle, "SkyRecomD3D9GetShaderCacheProgress");
        }
        if (s_pfn_prog) {
            s_pfn_prog(&compiled, &queued, &total, &busy);
        } else {
            skyrecom_graphics_get_shader_cache_progress(&compiled, &queued, &total, &busy);
        }
    } else {
        skyrecom_graphics_get_shader_cache_progress(&compiled, &queued, &total, &busy);
    }
    jint vals[4] = { (jint)compiled, (jint)queued, (jint)total, (jint)busy };
    jintArray arr = (*env)->NewIntArray(env, 4);
    if (arr) {
        (*env)->SetIntArrayRegion(env, arr, 0, 4, vals);
    }
    return arr;
}

JNIEXPORT jlong JNICALL
Java_com_skyrecom_le_DeviceTelemetryMonitor_nativeGetPresentCount(JNIEnv* env, jclass cls) {
    (void)env; (void)cls;
    skyrecom_graphics_diag_t gdiag;
    skyrecom_graphics_get_diag(&gdiag);
    return (jlong)gdiag.present_calls;
}

typedef int32_t (*pfn_m9_get_perf_stats_t)(float*, float*, float*, float*, float*, float*);
typedef void (*pfn_m9_set_hud_mode_t)(int32_t);

JNIEXPORT jboolean JNICALL
Java_com_skyrecom_le_DeviceTelemetryMonitor_nativeGetMalvyrPerfStats(JNIEnv* env, jclass cls, jfloatArray j_out6) {
    (void)cls;
    if (!j_out6 || (*env)->GetArrayLength(env, j_out6) < 6) return JNI_FALSE;
    float stats[6] = {0.f, 0.f, 0.f, 0.f, 0.f, 0.f};
    int ok = 0;
    static void* s_perf_handle = NULL;
    static pfn_m9_get_perf_stats_t s_pfn_perf = NULL;
    if (s_m9_dl_handle) {
        if (s_perf_handle != s_m9_dl_handle) {
            s_perf_handle = s_m9_dl_handle;
            s_pfn_perf = (pfn_m9_get_perf_stats_t)dlsym(s_m9_dl_handle, "SkyRecomD3D9GetPerfStats");
        }
        if (s_pfn_perf) {
            ok = s_pfn_perf(&stats[0], &stats[1], &stats[2], &stats[3], &stats[4], &stats[5]) ? 1 : 0;
        }
    }
    if (!ok) {
        ok = skyrecom_graphics_get_perf_stats(&stats[0], &stats[1], &stats[2], &stats[3], &stats[4], &stats[5]);
    }
    if (ok) {
        (*env)->SetFloatArrayRegion(env, j_out6, 0, 6, stats);
        return JNI_TRUE;
    }
    return JNI_FALSE;
}

JNIEXPORT jstring JNICALL
Java_com_skyrecom_le_MainActivity_nativeLoadGamepadConfig(JNIEnv* env, jclass cls, jstring j_root) {
    (void)cls;
    const char* root = j_root ? (*env)->GetStringUTFChars(env, j_root, NULL) : NULL;
    skyrecom_gamepad_config_t cfg;
    skyrecom_gamepad_config_load(root ? root : "", &cfg);
    if (root) (*env)->ReleaseStringUTFChars(env, j_root, root);
    char buf[4096] = {0};
    skyrecom_gamepad_config_serialize(&cfg, buf, sizeof(buf));
    return (*env)->NewStringUTF(env, buf);
}

JNIEXPORT jboolean JNICALL
Java_com_skyrecom_le_MainActivity_nativeSaveGamepadConfig(JNIEnv* env, jclass cls, jstring j_root, jstring j_text) {
    (void)cls;
    const char* root = j_root ? (*env)->GetStringUTFChars(env, j_root, NULL) : NULL;
    const char* text = j_text ? (*env)->GetStringUTFChars(env, j_text, NULL) : NULL;
    skyrecom_gamepad_config_t cfg;
    skyrecom_gamepad_config_deserialize(text ? text : "", &cfg);
    int rc = -1;
    if (root && *root) {
        skyrecom_launcher_ensure_workspace(root, NULL, 0);
        rc = skyrecom_gamepad_config_save(root, &cfg);
    } else {
        skyrecom_input_apply_config(&cfg);
        rc = 0;
    }
    if (root) (*env)->ReleaseStringUTFChars(env, j_root, root);
    if (text) (*env)->ReleaseStringUTFChars(env, j_text, text);
    return (rc == 0) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL
Java_com_skyrecom_le_MainActivity_nativeResetGamepadConfig(JNIEnv* env, jclass cls, jstring j_root) {
    (void)cls;
    const char* root = j_root ? (*env)->GetStringUTFChars(env, j_root, NULL) : NULL;
    skyrecom_gamepad_config_t cfg;
    skyrecom_gamepad_config_defaults(&cfg);
    if (root && *root) {
        skyrecom_launcher_ensure_workspace(root, NULL, 0);
        skyrecom_gamepad_config_save(root, &cfg);
    } else {
        skyrecom_input_apply_config(&cfg);
    }
    if (root) (*env)->ReleaseStringUTFChars(env, j_root, root);
    char buf[4096] = {0};
    skyrecom_gamepad_config_serialize(&cfg, buf, sizeof(buf));
    return (*env)->NewStringUTF(env, buf);
}

/* ============================================================================
 * In-Game Side Settings Drawer JNI Bridges (Save / Imagem / Controle)
 * ============================================================================ */
typedef void (*pfn_m9_set_post_fx_t)(int32_t sharpen_pct, int32_t color_profile);
typedef void (*pfn_m9_set_sharpen_mode_t)(int32_t mode);

JNIEXPORT void JNICALL
Java_com_skyrecom_le_SkyrimSDLActivity_nativeQuickSave(JNIEnv* env, jclass cls) {
    (void)env; (void)cls;
    skyrecom_request_quicksave();
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_SkyrimSDLActivity_nativeQuickLoad(JNIEnv* env, jclass cls) {
    (void)env; (void)cls;
    skyrecom_request_quickload();
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_SkyrimSDLActivity_nativeSetLivePostFx(JNIEnv* env, jclass cls,
                                                           jint sharpen_pct, jint color_profile) {
    (void)env; (void)cls;
    static void* s_postfx_handle = NULL;
    static pfn_m9_set_post_fx_t s_pfn_postfx = NULL;
    if (s_m9_dl_handle) {
        if (s_postfx_handle != s_m9_dl_handle) {
            s_postfx_handle = s_m9_dl_handle;
            s_pfn_postfx = (pfn_m9_set_post_fx_t)dlsym(s_m9_dl_handle, "SkyRecomD3D9SetPostFx");
        }
        if (s_pfn_postfx) {
            s_pfn_postfx((int32_t)sharpen_pct, (int32_t)color_profile);
            return;
        }
    }
    skyrecom_graphics_set_post_fx((int32_t)sharpen_pct, (int32_t)color_profile);
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_SkyrimSDLActivity_nativeSetLiveSharpenMode(JNIEnv* env, jclass cls, jint mode) {
    (void)env; (void)cls;
    static void* s_mode_handle = NULL;
    static pfn_m9_set_sharpen_mode_t s_pfn_mode = NULL;
    if (s_m9_dl_handle) {
        if (s_mode_handle != s_m9_dl_handle) {
            s_mode_handle = s_m9_dl_handle;
            s_pfn_mode = (pfn_m9_set_sharpen_mode_t)dlsym(s_m9_dl_handle, "SkyRecomD3D9SetSharpenMode");
        }
        if (s_pfn_mode) {
            s_pfn_mode((int32_t)mode);
        }
    }
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_SkyrimSDLActivity_nativeSetLiveSmaa(JNIEnv* env, jclass cls, jint level) {
    (void)env; (void)cls;
    int32_t lv = (level < 0) ? 0 : (level > 2 ? 2 : (int32_t)level);
    static void* s_smaa_handle = NULL;
    static pfn_m9_set_sharpen_mode_t s_pfn_smaa = NULL;
    if (s_m9_dl_handle) {
        if (s_smaa_handle != s_m9_dl_handle) {
            s_smaa_handle = s_m9_dl_handle;
            s_pfn_smaa = (pfn_m9_set_sharpen_mode_t)dlsym(s_m9_dl_handle, "SkyRecomD3D9SetSmaa");
        }
        if (s_pfn_smaa) {
            s_pfn_smaa(lv);
        }
    }
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_SkyrimSDLActivity_nativeSetLiveUpscalerMode(JNIEnv* env, jclass cls, jint mode) {
    (void)env; (void)cls;
    int32_t m = (mode < 0) ? 0 : (mode > 2 ? 2 : (int32_t)mode);
    static void* s_up_handle = NULL;
    static pfn_m9_set_sharpen_mode_t s_pfn_up = NULL;
    if (s_m9_dl_handle) {
        if (s_up_handle != s_m9_dl_handle) {
            s_up_handle = s_m9_dl_handle;
            s_pfn_up = (pfn_m9_set_sharpen_mode_t)dlsym(s_m9_dl_handle, "SkyRecomD3D9SetUpscalerMode");
        }
        if (s_pfn_up) {
            s_pfn_up(m);
        }
    }
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_SkyrimSDLActivity_nativeSetLiveHudMode(JNIEnv* env, jclass cls, jint mode) {
    (void)env; (void)cls;
    int32_t m = (mode < 0) ? 0 : (mode > 2 ? 2 : (int32_t)mode);
    static void* s_hud_handle = NULL;
    static pfn_m9_set_hud_mode_t s_pfn_hud = NULL;
    if (s_m9_dl_handle) {
        if (s_hud_handle != s_m9_dl_handle) {
            s_hud_handle = s_m9_dl_handle;
            s_pfn_hud = (pfn_m9_set_hud_mode_t)dlsym(s_m9_dl_handle, "SkyRecomD3D9SetHudMode");
        }
        if (s_pfn_hud) {
            s_pfn_hud(m);
            return;
        }
    }
    skyrecom_graphics_set_hud_mode(m);
}

static void patch_cfg_key_inplace(const char* path, const char* key, const char* val) {
    FILE* fp = fopen(path, "rb");
    if (!fp) return;
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    if (sz < 0 || sz > 262144) { fclose(fp); return; }
    fseek(fp, 0, SEEK_SET);
    char* buf = (char*)malloc((size_t)sz + 1);
    if (!buf) { fclose(fp); return; }
    size_t nr = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    buf[nr] = '\0';

    char tmp_path[700];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);
    FILE* out = fopen(tmp_path, "wb");
    if (!out) { free(buf); return; }

    size_t klen = strlen(key);
    int replaced = 0;
    char* p = buf;
    while (*p) {
        char* nl = strchr(p, '\n');
        size_t llen = nl ? (size_t)(nl - p) : strlen(p);
        size_t clen = (llen > 0 && p[llen - 1] == '\r') ? llen - 1 : llen;
        if (clen > klen && strncmp(p, key, klen) == 0 && p[klen] == '=') {
            fprintf(out, "%s=%s\n", key, val);
            replaced = 1;
        } else {
            fwrite(p, 1, llen, out);
            if (nl) fputc('\n', out);
        }
        p = nl ? (nl + 1) : (p + llen);
    }
    if (!replaced) {
        fprintf(out, "%s=%s\n", key, val);
    }
    fclose(out);
    free(buf);
    rename(tmp_path, path);
}

typedef struct {
    char root[512];
    int  fxaa_on;
} fxaa_persist_arg_t;

static void* fxaa_persist_thread_fn(void* arg_raw) {
    fxaa_persist_arg_t* arg = (fxaa_persist_arg_t*)arg_raw;
    if (!arg) return NULL;
    char cfg_path[640], ini_path[640];
    snprintf(cfg_path, sizeof(cfg_path), "%s/SKYRECOM/Recomp/Config/launcher.cfg", arg->root);
    snprintf(ini_path, sizeof(ini_path), "%s/SKYRECOM/Recomp/UserData/My Games/Skyrim/SkyrimPrefs.ini", arg->root);
    const char* v = arg->fxaa_on ? "1" : "0";
    patch_cfg_key_inplace(cfg_path, "fxaa_enabled", v);
    skyrecom_profile_write_native("Display", "bFXAAEnabled", v, ini_path);
    free(arg);
    return NULL;
}

JNIEXPORT jboolean JNICALL
Java_com_skyrecom_le_SkyrimSDLActivity_nativeSetLiveFxaa(JNIEnv* env, jclass cls,
                                                         jstring j_root, jboolean enabled) {
    (void)cls;
    int on = enabled ? 1 : 0;
    int applied = skyrecom_set_live_fxaa(on);
    /* Persist asynchronously without overwriting iSize W/H or malvyr9.conf keys */
    if (j_root) {
        const char* root = (*env)->GetStringUTFChars(env, j_root, NULL);
        if (root && root[0]) {
            fxaa_persist_arg_t* arg = (fxaa_persist_arg_t*)calloc(1, sizeof(fxaa_persist_arg_t));
            if (arg) {
                snprintf(arg->root, sizeof(arg->root), "%s", root);
                arg->fxaa_on = on;
                pthread_t th;
                if (pthread_create(&th, NULL, fxaa_persist_thread_fn, arg) == 0) {
                    pthread_detach(th);
                } else {
                    fxaa_persist_thread_fn(arg);
                }
            }
        }
        if (root) (*env)->ReleaseStringUTFChars(env, j_root, root);
    }
    return applied ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_SkyrimSDLActivity_nativeSetLargeFonts(JNIEnv* env, jclass cls, jboolean enabled) {
    (void)env; (void)cls;
    skyrecom_vfs_set_large_fonts(enabled == JNI_TRUE ? 1 : 0);
}

typedef void (*pfn_m9_trim_memory_t)(int32_t urgency);

static void host_ram_saver_trim(int urgency) {
    static void* s_trim_handle = NULL;
    static pfn_m9_trim_memory_t s_pfn_trim = NULL;
    if (s_m9_dl_handle) {
        if (s_trim_handle != s_m9_dl_handle) {
            s_trim_handle = s_m9_dl_handle;
            s_pfn_trim = (pfn_m9_trim_memory_t)dlsym(s_m9_dl_handle, "SkyRecomD3D9TrimMemory");
        }
        if (s_pfn_trim) {
            s_pfn_trim((int32_t)(urgency > 0 ? urgency : 1));
        }
    }
#if defined(__ANDROID__) && defined(M_PURGE)
    (void)mallopt(M_PURGE, 0);
#endif
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_SkyrimSDLActivity_nativeOnTrimMemory(JNIEnv* env, jclass cls, jint level) {
    (void)env; (void)cls;
    if (!skyrecom_get_ram_saver_enabled()) return;
    /* ComponentCallbacks2: TRIM_MEMORY_RUNNING_LOW=10, RUNNING_CRITICAL=15, UI_HIDDEN=20, BACKGROUND=40 */
    int urgency = (level >= 15) ? 2 : 1;
    host_ram_saver_trim(urgency);
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_SkyrimSDLActivity_nativeOnSurfacePaused(JNIEnv* env, jclass cls) {
    (void)env; (void)cls;
    __atomic_store_n(&s_surface_lifecycle_bound, 1, __ATOMIC_RELEASE);
    host_detach_android_window_sync();
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_SkyrimSDLActivity_nativeOnSurfaceReady(JNIEnv* env, jclass cls, jobject j_surface) {
    (void)cls;
    __atomic_store_n(&s_surface_lifecycle_bound, 1, __ATOMIC_RELEASE);
    if (!j_surface) return;
    ANativeWindow* aw = ANativeWindow_fromSurface(env, j_surface);
    if (!aw) return;
    pthread_mutex_lock(&s_window_lifecycle_mtx);
    if (aw == s_acquired_android_window && !__atomic_load_n(&s_app_surface_paused, __ATOMIC_ACQUIRE)) {
        ANativeWindow_release(aw);
        pthread_mutex_unlock(&s_window_lifecycle_mtx);
        return;
    }
    if (s_acquired_android_window && s_acquired_android_window != aw) {
        skyrecom_graphics_set_native_window(NULL);
        ANativeWindow_release(s_acquired_android_window);
        s_acquired_android_window = NULL;
    }
    if (s_acquired_android_window == aw) {
        /* Already held a ref; drop duplicate ref from ANativeWindow_fromSurface */
        ANativeWindow_release(aw);
    } else {
        s_acquired_android_window = aw;
    }
    s_held_android_native_window = (void*)s_acquired_android_window;
    __atomic_store_n(&s_app_surface_paused, 0, __ATOMIC_RELEASE);
    skyrecom_graphics_set_native_window(s_held_android_native_window);
    pthread_mutex_unlock(&s_window_lifecycle_mtx);
}

JNIEXPORT jboolean JNICALL
Java_com_skyrecom_le_SkyrimSDLActivity_nativeGetLiveFxaa(JNIEnv* env, jclass cls) {
    (void)env; (void)cls;
    return skyrecom_get_live_fxaa() ? JNI_TRUE : JNI_FALSE;
}

typedef struct {
    char root[512];
    int  fps;
} fps_persist_arg_t;

static void* fps_persist_thread_fn(void* arg_raw) {
    fps_persist_arg_t* arg = (fps_persist_arg_t*)arg_raw;
    if (!arg) return NULL;
    char cfg_path[640], ini_path[640], fps_buf[16];
    snprintf(cfg_path, sizeof(cfg_path), "%s/SKYRECOM/Recomp/Config/launcher.cfg", arg->root);
    snprintf(ini_path, sizeof(ini_path), "%s/SKYRECOM/Recomp/UserData/My Games/Skyrim/Skyrim.ini", arg->root);
    snprintf(fps_buf, sizeof(fps_buf), "%d", arg->fps);
    const char* max_time = (arg->fps == 30) ? "0.033333" : ((arg->fps == 45) ? "0.022222" : "0.016667");
    patch_cfg_key_inplace(cfg_path, "fps_limit", fps_buf);
    skyrecom_profile_write_native("HAVOK", "fMaxTime", max_time, ini_path);
    free(arg);
    return NULL;
}

JNIEXPORT jboolean JNICALL
Java_com_skyrecom_le_SkyrimSDLActivity_nativeSetLiveFpsLimit(JNIEnv* env, jclass cls,
                                                             jstring j_root, jint fps) {
    (void)cls;
    int norm = (fps == 30) ? 30 : ((fps == 45) ? 45 : 60);
    int applied = skyrecom_set_live_fps_limit(norm);
    if (j_root) {
        const char* root = (*env)->GetStringUTFChars(env, j_root, NULL);
        if (root && root[0]) {
            fps_persist_arg_t* arg = (fps_persist_arg_t*)calloc(1, sizeof(fps_persist_arg_t));
            if (arg) {
                snprintf(arg->root, sizeof(arg->root), "%s", root);
                arg->fps = norm;
                pthread_t th;
                if (pthread_create(&th, NULL, fps_persist_thread_fn, arg) == 0) {
                    pthread_detach(th);
                } else {
                    fps_persist_thread_fn(arg);
                }
            }
        }
        if (root) (*env)->ReleaseStringUTFChars(env, j_root, root);
    }
    return applied ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jint JNICALL
Java_com_skyrecom_le_SkyrimSDLActivity_nativeGetLiveFpsLimit(JNIEnv* env, jclass cls) {
    (void)env; (void)cls;
    return (jint)skyrecom_get_live_fps_limit();
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_SkyrimSDLActivity_nativeSetLiveButtonIconMode(JNIEnv* env, jclass cls, jint mode) {
    (void)env; (void)cls;
    skyrecom_input_set_button_icons_mode((int)mode);
    skyrecom_vfs_set_button_icon_theme(skyrecom_input_get_resolved_icon_theme());
}

/* ============================================================================
 * Launcher Bulk Shader Pre-Compilation (Skyrim - Shaders.bsa -> malvyr9_spirv_cache.bin)
 * ============================================================================ */
static volatile int s_shader_precompile_cancel = 0;

typedef void (*pfn_m9_precompile_cb_t)(uint32_t done, uint32_t total,
                                       uint32_t compiled_new, uint32_t skipped_cached,
                                       void* user);
typedef int (*pfn_m9_precompile_all_t)(const char* game_root,
                                       const char* state_cache_dir,
                                       int clip_distance_supported,
                                       int ubyte4_unorm_scale,
                                       pfn_m9_precompile_cb_t cb,
                                       void* user,
                                       volatile int* cancel_flag);

typedef struct {
    JavaVM* vm;
    jobject cb_obj;
    jmethodID on_progress_mid;
} precompile_jni_ctx_t;

static void precompile_progress_trampoline(uint32_t done, uint32_t total,
                                           uint32_t compiled_new, uint32_t skipped_cached,
                                           void* user) {
    precompile_jni_ctx_t* ctx = (precompile_jni_ctx_t*)user;
    if (!ctx || !ctx->vm || !ctx->cb_obj || !ctx->on_progress_mid) return;
    JNIEnv* env = NULL;
    int attached = 0;
    jint st = (*ctx->vm)->GetEnv(ctx->vm, (void**)&env, JNI_VERSION_1_6);
    if (st == JNI_EDETACHED) {
        if ((*ctx->vm)->AttachCurrentThread(ctx->vm, &env, NULL) != JNI_OK || !env) return;
        attached = 1;
    } else if (st != JNI_OK || !env) {
        return;
    }
    (*env)->CallVoidMethod(env, ctx->cb_obj, ctx->on_progress_mid,
                           (jint)done, (jint)total, (jint)compiled_new, (jint)skipped_cached);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    if (attached) (*ctx->vm)->DetachCurrentThread(ctx->vm);
}

JNIEXPORT void JNICALL
Java_com_skyrecom_le_MainActivity_nativeCancelPrecompileShaders(JNIEnv* env, jclass cls) {
    (void)env; (void)cls;
    __atomic_store_n(&s_shader_precompile_cancel, 1, __ATOMIC_RELEASE);
}

JNIEXPORT jint JNICALL
Java_com_skyrecom_le_MainActivity_nativePrecompileAllShaders(
        JNIEnv* env, jclass cls, jstring j_game_root, jstring j_state_dir, jobject j_callback) {
    (void)cls;
    if (!j_game_root || !j_state_dir) return -1;
    __atomic_store_n(&s_shader_precompile_cancel, 0, __ATOMIC_RELEASE);

    const char* game_root = (*env)->GetStringUTFChars(env, j_game_root, NULL);
    const char* state_dir = (*env)->GetStringUTFChars(env, j_state_dir, NULL);
    if (!game_root || !state_dir) {
        if (game_root) (*env)->ReleaseStringUTFChars(env, j_game_root, game_root);
        if (state_dir) (*env)->ReleaseStringUTFChars(env, j_state_dir, state_dir);
        return -1;
    }

    void* h = dlopen("libmalvyr9_d3d9.so", RTLD_NOW | RTLD_LOCAL);
    if (!h) {
        LOGE("PRECOMPILE_SHADERS: dlopen(libmalvyr9_d3d9.so) failed: %s", dlerror());
        (*env)->ReleaseStringUTFChars(env, j_game_root, game_root);
        (*env)->ReleaseStringUTFChars(env, j_state_dir, state_dir);
        return -10;
    }
    pfn_m9_precompile_all_t fn = (pfn_m9_precompile_all_t)dlsym(h, "SkyRecomD3D9PrecompileAllShaders");
    if (!fn) {
        LOGE("PRECOMPILE_SHADERS: dlsym(SkyRecomD3D9PrecompileAllShaders) failed");
        (*env)->ReleaseStringUTFChars(env, j_game_root, game_root);
        (*env)->ReleaseStringUTFChars(env, j_state_dir, state_dir);
        return -11;
    }

    precompile_jni_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    if (j_callback) {
        (*env)->GetJavaVM(env, &ctx.vm);
        jclass cb_cls = (*env)->GetObjectClass(env, j_callback);
        if (cb_cls) {
            ctx.on_progress_mid = (*env)->GetMethodID(env, cb_cls, "onProgress", "(IIII)V");
            if (ctx.on_progress_mid) {
                ctx.cb_obj = (*env)->NewGlobalRef(env, j_callback);
            }
            (*env)->DeleteLocalRef(env, cb_cls);
        }
    }

    LOGI("PRECOMPILE_SHADERS: Starting BSA/FXP compilation root='%s' state='%s'", game_root, state_dir);
    int rc = fn(game_root, state_dir, -1, -1,
                ctx.cb_obj ? precompile_progress_trampoline : NULL,
                ctx.cb_obj ? &ctx : NULL,
                &s_shader_precompile_cancel);
    LOGI("PRECOMPILE_SHADERS: Finished rc=%d (0=ok, 1=cancelled)", rc);

    if (ctx.cb_obj) (*env)->DeleteGlobalRef(env, ctx.cb_obj);
    (*env)->ReleaseStringUTFChars(env, j_game_root, game_root);
    (*env)->ReleaseStringUTFChars(env, j_state_dir, state_dir);
    return (jint)rc;
}
