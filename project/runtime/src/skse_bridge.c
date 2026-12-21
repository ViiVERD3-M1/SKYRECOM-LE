/*
 * SKYRECOM LE — Native SKSE 1.7.3 Hook Bridge (libTESV.so side)
 *
 * Provides the 17 --redefine-sym wrapper entrypoints (sub_XXXXXXXX -> sub_XXXXXXXX_orig)
 * so libskyrecom_skse.so can intercept Papyrus, Scaleform, SaveLoad, TaskQueue, UIQueue,
 * and EventSink initialization with ZERO x86 byte patching and ZERO circular link deps.
 *
 * When libskyrecom_skse.so is absent, every hook slot is NULL and each wrapper
 * immediately tail-calls sub_XXXXXXXX_orig().
 */

#include "skyrecom/skse_bridge.h"
#include "skyrecom/cpu_context.h"
#include "skyrecom/input.h"
#include "skyrecom/memory.h"
#include "skyrecom/text_patch_tracker.h"
#include "skyrecom/vfs.h"
#include "skyrecom/win32_imports.h"
#include <math.h>
#include "skyrecom/graphics_interface.h"
#include <stdio.h>
#include <string.h>
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <time.h>
#endif

#if defined(__ELF__)
#define SKSE_DECL_ORIG(sym) extern SKYRECOM_AOT_DECL(sym) __attribute__((weak))
#else
#define SKSE_DECL_ORIG(sym) static void sym(void) {}
#endif

SKSE_DECL_ORIG(sub_00A60C80_orig);
SKSE_DECL_ORIG(sub_00B17960_orig);
SKSE_DECL_ORIG(sub_00895B90_orig);
SKSE_DECL_ORIG(sub_009261B0_orig);
SKSE_DECL_ORIG(sub_00771D50_orig);

SKSE_DECL_ORIG(sub_008F9720_orig);
SKSE_DECL_ORIG(sub_008D4C40_orig);
SKSE_DECL_ORIG(sub_008D5DF0_orig);
SKSE_DECL_ORIG(sub_008CD8F0_orig);
SKSE_DECL_ORIG(sub_008D3DB0_orig);
SKSE_DECL_ORIG(sub_00A60200_orig);
SKSE_DECL_ORIG(sub_00A60FE0_orig);
SKSE_DECL_ORIG(sub_00A5C270_orig);
SKSE_DECL_ORIG(sub_006A0B30_orig);
SKSE_DECL_ORIG(sub_00774F20_orig);
SKSE_DECL_ORIG(sub_00679200_orig);
SKSE_DECL_ORIG(sub_0067B720_orig);
SKSE_DECL_ORIG(sub_00682400_orig);
SKSE_DECL_ORIG(sub_00680350_orig);
SKSE_DECL_ORIG(sub_00575A20_orig);
SKSE_DECL_ORIG(sub_00842140_orig);
SKSE_DECL_ORIG(sub_00873D70_orig);
SKSE_DECL_ORIG(sub_008A7020_orig);
SKSE_DECL_ORIG(sub_0085C030_orig);
SKSE_DECL_ORIG(sub_0085C2E0_orig);
SKSE_DECL_ORIG(sub_0085C580_orig);
SKSE_DECL_ORIG(sub_0084B4C0_orig);
SKSE_DECL_ORIG(sub_0084CD40_orig);
SKSE_DECL_ORIG(sub_00856650_orig);
SKSE_DECL_ORIG(sub_0084D560_orig);
SKSE_DECL_ORIG(sub_0084E450_orig);
SKSE_DECL_ORIG(sub_0084F7A0_orig);
SKSE_DECL_ORIG(sub_00922ED0_orig);
SKSE_DECL_ORIG(sub_00739FD0_orig);
SKSE_DECL_ORIG(sub_00699100_orig);
SKSE_DECL_ORIG(sub_006533D0_orig);
SKSE_DECL_ORIG(sub_00780920_orig);
SKSE_DECL_ORIG(sub_0077FBB0_orig);
SKSE_DECL_ORIG(sub_00653C50_orig);
SKSE_DECL_ORIG(sub_00892CE0_orig);
SKSE_DECL_ORIG(sub_00892AB0_orig);
SKSE_DECL_ORIG(sub_00CAECB0_orig);

static recomp_func_t s_skse_hooks[SKYRECOM_SKSE_HOOK_COUNT] = {0};

static const uint32_t k_skse_hook_vas[SKYRECOM_SKSE_HOOK_COUNT] = {
    0x008F9720u,
    0x008D4C40u,
    0x008D5DF0u,
    0x008CD8F0u,
    0x008D3DB0u,
    0x00A60200u,
    0x00A60FE0u,
    0x00A5C270u,
    0x006A0B30u,
    0x00774F20u,
    0x00679200u,
    0x0067B720u,
    0x00682400u,
    0x00680350u,
    0x00575A20u,
    0x00842140u,
    0x00873D70u,
    0x008A7020u,
    0x0085C030u,
    0x0085C2E0u,
    0x0085C580u,
    0x0084B4C0u,
    0x0084CD40u,
    0x00856650u,
    0x0084D560u,
    0x0084E450u,
    0x0084F7A0u,
    0x00922ED0u,
    0x00739FD0u,
    0x00699100u,
    0x006533D0u,
    0x00780920u,
    0x0077FBB0u,
    0x00653C50u,
    0x00892CE0u,
    0x00892AB0u,
    0x00CAECB0u
};

static recomp_func_t get_orig_by_id(skyrecom_skse_hook_id_t id) {
    switch (id) {
        case SKYRECOM_SKSE_HOOK_REGISTER_PAPYRUS:     return (recomp_func_t)sub_008F9720_orig;
        case SKYRECOM_SKSE_HOOK_VM_FORM_DELETE:       return (recomp_func_t)sub_008D4C40_orig;
        case SKYRECOM_SKSE_HOOK_VM_REVERT_GLOBAL:     return (recomp_func_t)sub_008D5DF0_orig;
        case SKYRECOM_SKSE_HOOK_VM_SAVE_GLOBAL:       return (recomp_func_t)sub_008CD8F0_orig;
        case SKYRECOM_SKSE_HOOK_VM_LOAD_GLOBAL:       return (recomp_func_t)sub_008D3DB0_orig;
        case SKYRECOM_SKSE_HOOK_GFX_CREATE_MOVIE:     return (recomp_func_t)sub_00A60200_orig;
        case SKYRECOM_SKSE_HOOK_GFX_LOADER_CTOR:      return (recomp_func_t)sub_00A60FE0_orig;
        case SKYRECOM_SKSE_HOOK_UI_PROCESS_QUEUE:     return (recomp_func_t)sub_00A5C270_orig;
        case SKYRECOM_SKSE_HOOK_TASK_PROCESS_QUEUE:   return (recomp_func_t)sub_006A0B30_orig;
        case SKYRECOM_SKSE_HOOK_PLAYER_CONTROLS_CTOR: return (recomp_func_t)sub_00774F20_orig;
        case SKYRECOM_SKSE_HOOK_SAVE_GAME:            return (recomp_func_t)sub_00679200_orig;
        case SKYRECOM_SKSE_HOOK_LOAD_GAME:            return (recomp_func_t)sub_0067B720_orig;
        case SKYRECOM_SKSE_HOOK_SAVELOAD_PROCESS:     return (recomp_func_t)sub_00682400_orig;
        case SKYRECOM_SKSE_HOOK_DELETE_SAVE:          return (recomp_func_t)sub_00680350_orig;
        case SKYRECOM_SKSE_HOOK_NEW_GAME:             return (recomp_func_t)sub_00575A20_orig;
        case SKYRECOM_SKSE_HOOK_STD_ITEM_DATA_CTOR:   return (recomp_func_t)sub_00842140_orig;
        case SKYRECOM_SKSE_HOOK_MAGIC_ITEM_DATA_CTOR: return (recomp_func_t)sub_00873D70_orig;
        case SKYRECOM_SKSE_HOOK_SYSTEM_VERSION:       return (recomp_func_t)sub_008A7020_orig;
        case SKYRECOM_SKSE_HOOK_FAV_ADD_SPELL:        return (recomp_func_t)sub_0085C030_orig;
        case SKYRECOM_SKSE_HOOK_FAV_ADD_SHOUT:        return (recomp_func_t)sub_0085C2E0_orig;
        case SKYRECOM_SKSE_HOOK_FAV_ADD_ITEMS:        return (recomp_func_t)sub_0085C580_orig;
        case SKYRECOM_SKSE_HOOK_CONTAINER_CATEGORIES: return (recomp_func_t)sub_0084B4C0_orig;
        case SKYRECOM_SKSE_HOOK_CRAFT_CONSTRUCTIBLE:  return (recomp_func_t)sub_0084CD40_orig;
        case SKYRECOM_SKSE_HOOK_CRAFT_SMITHING:       return (recomp_func_t)sub_00856650_orig;
        case SKYRECOM_SKSE_HOOK_CRAFT_ALCHEMY:        return (recomp_func_t)sub_0084D560_orig;
        case SKYRECOM_SKSE_HOOK_CRAFT_ENCHANT:        return (recomp_func_t)sub_0084E450_orig;
        case SKYRECOM_SKSE_HOOK_ALCHEMY_CATS:         return (recomp_func_t)sub_0084F7A0_orig;
        case SKYRECOM_SKSE_HOOK_GFX_OBJ_INVOKE:       return (recomp_func_t)sub_00922ED0_orig;
        case SKYRECOM_SKSE_HOOK_CROSSHAIR_LOOKUP:     return (recomp_func_t)sub_00739FD0_orig;
        case SKYRECOM_SKSE_HOOK_DATA_LOAD_SCRIPTS:    return (recomp_func_t)sub_00699100_orig;
        case SKYRECOM_SKSE_HOOK_CAMERA_SET_STATE:     return (recomp_func_t)sub_006533D0_orig;
        case SKYRECOM_SKSE_HOOK_ACTOR_WEAPON_SWING:   return (recomp_func_t)sub_00780920_orig;
        case SKYRECOM_SKSE_HOOK_ANIM_ACTION_DISPATCH: return (recomp_func_t)sub_0077FBB0_orig;
        case SKYRECOM_SKSE_HOOK_VOICE_FILE_LOOKUP:    return (recomp_func_t)sub_00653C50_orig;
        case SKYRECOM_SKSE_HOOK_SUBTITLE_SHOW:        return (recomp_func_t)sub_00892CE0_orig;
        case SKYRECOM_SKSE_HOOK_SUBTITLE_UPDATE:      return (recomp_func_t)sub_00892AB0_orig;
        case SKYRECOM_SKSE_HOOK_PRE_RENDER:           return (recomp_func_t)sub_00CAECB0_orig;
        default: return NULL;
    }
}

__attribute__((visibility("default")))
int skyrecom_skse_bridge_register(const skyrecom_skse_hooks_t* hooks) {
    if (!hooks) return -1;
    for (int i = 0; i < (int)SKYRECOM_SKSE_HOOK_COUNT; ++i) {
        __atomic_store_n(&s_skse_hooks[i], hooks->hooks[i], __ATOMIC_RELEASE);
    }
    return 0;
}

__attribute__((visibility("default")))
void skyrecom_skse_bridge_unregister(void) {
    for (int i = 0; i < (int)SKYRECOM_SKSE_HOOK_COUNT; ++i) {
        __atomic_store_n(&s_skse_hooks[i], NULL, __ATOMIC_RELEASE);
    }
}

__attribute__((visibility("default")))
void skyrecom_skse_bridge_get_originals(skyrecom_skse_originals_t* out_orig) {
    if (!out_orig) return;
    memset(out_orig, 0, sizeof(*out_orig));
    for (int i = 0; i < (int)SKYRECOM_SKSE_HOOK_COUNT; ++i) {
        out_orig->orig[i] = get_orig_by_id((skyrecom_skse_hook_id_t)i);
        out_orig->va[i]   = k_skse_hook_vas[i];
    }
}

__attribute__((visibility("default")))
void skyrecom_skse_bridge_call_orig(skyrecom_skse_hook_id_t id) {
    recomp_func_t fn = get_orig_by_id(id);
    if (fn) skyrecom_aot_invoke_pinned(fn);
}

#if defined(SKYRECOM_SWIFTCALL_ABI)
#define SKSE_DEFINE_WRAPPER(sym, hook_id)                                        \
    __attribute__((visibility("default"))) SKYRECOM_AOT_DECL(sym) {              \
        recomp_func_t hk = __atomic_load_n(&s_skse_hooks[hook_id], __ATOMIC_ACQUIRE); \
        if (__builtin_expect(hk != NULL, 0)) {                                   \
            return skyrecom_invoke_c_thunk_swift(SKYRECOM_AOT_CALL_ARGS, (void*)hk); \
        }                                                                        \
        if (sym##_orig) {                                                        \
            return sym##_orig(SKYRECOM_AOT_CALL_ARGS);                           \
        }                                                                        \
        return (skyrecom_gpr8_t){ SKYRECOM_AOT_CALL_ARGS };                      \
    }
#define SKSE_WRAP_CUSTOM_BODY(sym)                                               \
    __attribute__((visibility("default"))) SKYRECOM_AOT_DECL(sym) {              \
        return skyrecom_invoke_c_thunk_swift(SKYRECOM_AOT_CALL_ARGS, (void*)skse_body_##sym); \
    }
#else
#define SKSE_DEFINE_WRAPPER(sym, hook_id)                                        \
    __attribute__((visibility("default"))) void sym(void) {                      \
        recomp_func_t hk = __atomic_load_n(&s_skse_hooks[hook_id], __ATOMIC_ACQUIRE); \
        if (__builtin_expect(hk != NULL, 0)) {                                   \
            hk();                                                                \
            return;                                                              \
        }                                                                        \
        if (sym##_orig) {                                                        \
            sym##_orig();                                                        \
        }                                                                        \
    }
#define SKSE_WRAP_CUSTOM_BODY(sym)                                               \
    __attribute__((visibility("default"))) void sym(void) {                      \
        skse_body_##sym();                                                       \
    }
#endif

SKSE_DEFINE_WRAPPER(sub_008F9720, SKYRECOM_SKSE_HOOK_REGISTER_PAPYRUS)
SKSE_DEFINE_WRAPPER(sub_008D4C40, SKYRECOM_SKSE_HOOK_VM_FORM_DELETE)
SKSE_DEFINE_WRAPPER(sub_008D5DF0, SKYRECOM_SKSE_HOOK_VM_REVERT_GLOBAL)
SKSE_DEFINE_WRAPPER(sub_008CD8F0, SKYRECOM_SKSE_HOOK_VM_SAVE_GLOBAL)
SKSE_DEFINE_WRAPPER(sub_008D3DB0, SKYRECOM_SKSE_HOOK_VM_LOAD_GLOBAL)
SKSE_DEFINE_WRAPPER(sub_00A60200, SKYRECOM_SKSE_HOOK_GFX_CREATE_MOVIE)
SKSE_DEFINE_WRAPPER(sub_00A60FE0, SKYRECOM_SKSE_HOOK_GFX_LOADER_CTOR)
SKSE_DEFINE_WRAPPER(sub_00A5C270, SKYRECOM_SKSE_HOOK_UI_PROCESS_QUEUE)
SKSE_DEFINE_WRAPPER(sub_006A0B30, SKYRECOM_SKSE_HOOK_TASK_PROCESS_QUEUE)
SKSE_DEFINE_WRAPPER(sub_00774F20, SKYRECOM_SKSE_HOOK_PLAYER_CONTROLS_CTOR)
#if defined(__ANDROID__)
/* Native Option 2 one-shot direct save load triggered immediately on the 1st
 * Main::Update -> BGSSaveLoadManager::ProcessEvents_Internal (sub_00682400) tick
 * as soon as boot/ESM loading finishes (0x012E3561 == 0) — WITHOUT waiting for
 * MainMenu / fade / theme music to appear, suppressing Main Menu cleanly. */
static uint32_t s_direct_load_poll_logs = 0u;

static void maybe_run_oneshot_direct_load(void) {
    if (__builtin_expect(!skyrecom_vfs_has_oneshot_load(), 1)) return;

    if (!skyrecom_memory_is_readable(0x01B2E3A8u, 4u) ||
        !skyrecom_memory_is_readable(0x012E3561u, 1u) ||
        !skyrecom_memory_is_writable(0x01B2E885u, 1u)) {
        return;
    }

    uint32_t mgr_va       = *(const uint32_t*)guest_to_host(0x01B2E3A8u);
    uint8_t  is_loading   = *(const uint8_t*) guest_to_host(0x012E3561u);
    uint32_t main_menu_va = skyrecom_memory_is_readable(0x01B3FC98u, 4u)
                            ? *(const uint32_t*)guest_to_host(0x01B3FC98u) : 0u;
    uint32_t queue_flags  = (mgr_va && skyrecom_memory_is_readable(mgr_va + 0x14u, 4u))
                            ? *(const uint32_t*)guest_to_host(mgr_va + 0x14u) : 1u;

    if (!mgr_va || is_loading != 0u || queue_flags != 0u) {
        if ((s_direct_load_poll_logs++ % 30u) == 0u) {
            fprintf(stderr, "[SKYRECOM:DIRECT_LOAD_OPT2] waiting: mgr=0x%08X loading=%u queue=0x%X main_menu=0x%08X\n",
                    mgr_va, (unsigned)is_loading, queue_flags, main_menu_va);
        }
        return;
    }

    recomp_func_t fn_stop = recomp_lookup(0x00688040u);
    recomp_func_t fn_prep = recomp_lookup(0x00695940u);
    recomp_func_t fn_load = recomp_lookup(0x006821C0u);
    if (!fn_stop || !fn_prep || !fn_load) return;

    SKYRECOM_CPU_CONTEXT* cpu = skyrecom_cpu_ctx();
    if (!cpu || SKYRECOM_REG_ESP(cpu) < 0x10000u) return;

    char save_name[260];
    if (!skyrecom_vfs_poll_oneshot_load(save_name, sizeof(save_name), 0u)) {
        return;
    }

    uint32_t saved_eax = SKYRECOM_REG_EAX(cpu), saved_ecx = SKYRECOM_REG_ECX(cpu), saved_edx = SKYRECOM_REG_EDX(cpu), saved_ebx = SKYRECOM_REG_EBX(cpu);
    uint32_t saved_esp = SKYRECOM_REG_ESP(cpu), saved_ebp = cpu->r_ebp, saved_esi = SKYRECOM_REG_ESI(cpu), saved_edi = SKYRECOM_REG_EDI(cpu);
    uint32_t saved_fk  = cpu->flag_k, saved_fa = cpu->flag_a, saved_fb = cpu->flag_b, saved_fcf = cpu->flag_cf;
    uint32_t saved_cur = cpu->cur_func;

    uint32_t scratch_esp = (saved_esp - 0x400u) & ~0xFu;
    if (!skyrecom_memory_is_writable(scratch_esp - 0x80u, 0x380u)) return;

    /* Consume strictly one-shot BEFORE invoking LoadGame so quitting to MainMenu later works normally */
    skyrecom_vfs_clear_oneshot_load();

    uint32_t name_va = (saved_esp - 0x240u) & ~0xFu;
    char* name_dst = (char*)guest_to_host(name_va);
    snprintf(name_dst, 260u, "%s", save_name);

    fprintf(stderr, "[SKYRECOM:DIRECT_LOAD_OPT2] Triggering immediate skip-MainMenu Load('%s') (mgr=0x%08X, main_menu=0x%08X)\n",
            save_name, mgr_va, main_menu_va);

    /* 1. Suppress / close MainMenu immediately if already instantiated or queued */
    if (main_menu_va && skyrecom_memory_is_writable(main_menu_va + 0x21u, 1u)) {
        *(uint8_t*)guest_to_host(main_menu_va + 0x21u) = 1u;
    }
    if (skyrecom_memory_is_readable(0x012E35E4u, 4u)) {
        uint32_t ui_va = *(const uint32_t*)guest_to_host(0x012E35E4u);
        recomp_func_t fn_fs_ctor = recomp_lookup(0x00A511C0u);
        recomp_func_t fn_fs_rel  = recomp_lookup(0x00A511B0u);
        recomp_func_t fn_ui_msg  = recomp_lookup(0x00431B00u);
        if (ui_va && fn_fs_ctor && fn_fs_rel && fn_ui_msg) {
            uint32_t mm_str_va = (saved_esp - 0x100u) & ~0xFu;
            uint32_t fs_va     = (saved_esp - 0x0E0u) & ~0xFu;
            snprintf((char*)guest_to_host(mm_str_va), 32u, "Main Menu");
            *(uint32_t*)guest_to_host(fs_va) = 0u;

            uint32_t* sp = (uint32_t*)guest_to_host(scratch_esp);
            sp[0] = 0xDEAD0000u; sp[1] = mm_str_va;
            SKYRECOM_REG_ECX(cpu) = fs_va; SKYRECOM_REG_ESP(cpu) = scratch_esp; cpu->cur_func = 0x00A511C0u;
            skyrecom_aot_invoke_pinned(fn_fs_ctor);

            sp = (uint32_t*)guest_to_host(scratch_esp);
            sp[0] = 0xDEAD0000u; sp[1] = fs_va; sp[2] = 3u /* kMessage_Close */; sp[3] = 0u;
            SKYRECOM_REG_ECX(cpu) = ui_va; SKYRECOM_REG_ESP(cpu) = scratch_esp; cpu->cur_func = 0x00431B00u;
            skyrecom_aot_invoke_pinned(fn_ui_msg);

            sp = (uint32_t*)guest_to_host(scratch_esp);
            sp[0] = 0xDEAD0000u;
            SKYRECOM_REG_ECX(cpu) = fs_va; SKYRECOM_REG_ESP(cpu) = scratch_esp; cpu->cur_func = 0x00A511B0u;
            skyrecom_aot_invoke_pinned(fn_fs_rel);
        }
    }

    /* 2. Stop MainMenu audio / menu state (sub_00688040) */
    *(uint32_t*)guest_to_host(scratch_esp) = 0xDEAD0000u;
    SKYRECOM_REG_ESP(cpu) = scratch_esp;
    cpu->cur_func = 0x00688040u;
    skyrecom_aot_invoke_pinned(fn_stop);

    /* 3. Prepare gameplay world / UI state (sub_00695940) */
    *(uint32_t*)guest_to_host(scratch_esp) = 0xDEAD0000u;
    SKYRECOM_REG_ESP(cpu) = scratch_esp;
    cpu->cur_func = 0x00695940u;
    skyrecom_aot_invoke_pinned(fn_prep);

    /* 4. Mark in-game active flag (matches sub_00876C62) */
    *(uint8_t*)guest_to_host(0x01B2E885u) = 1u;

    /* 5. BGSSaveLoadManager::Load(name, -1, 0, bypassMissingContentWarning) */
    int force_load = skyrecom_vfs_get_oneshot_load_force();
    skyrecom_vfs_set_direct_load_stage(2);
    uint32_t* lsp = (uint32_t*)guest_to_host(scratch_esp);
    lsp[0] = 0xDEAD0000u;
    lsp[1] = name_va;
    lsp[2] = 0xFFFFFFFFu;
    lsp[3] = 0u;
    lsp[4] = force_load ? 1u : 0u;
    SKYRECOM_REG_ECX(cpu) = mgr_va;
    SKYRECOM_REG_ESP(cpu) = scratch_esp;
    cpu->cur_func = 0x006821C0u;
    skyrecom_aot_invoke_pinned(fn_load);
    uint32_t load_ret = SKYRECOM_REG_EAX(cpu) & 0xFFu;
    /* If Load failed (al==0) or finished synchronously without opening Loading Menu, dismiss overlay */
    if (!load_ret) {
        skyrecom_vfs_set_direct_load_stage(4);
    }

    SKYRECOM_REG_EAX(cpu) = saved_eax; SKYRECOM_REG_ECX(cpu) = saved_ecx; SKYRECOM_REG_EDX(cpu) = saved_edx; SKYRECOM_REG_EBX(cpu) = saved_ebx;
    SKYRECOM_REG_ESP(cpu) = saved_esp; cpu->r_ebp = saved_ebp; SKYRECOM_REG_ESI(cpu) = saved_esi; SKYRECOM_REG_EDI(cpu) = saved_edi;
    cpu->flag_k = saved_fk; cpu->flag_a = saved_fa; cpu->flag_b = saved_fb; cpu->flag_cf = saved_fcf;
    cpu->cur_func = saved_cur;

    fprintf(stderr, "[SKYRECOM:DIRECT_LOAD_OPT2] BGSSaveLoadManager::Load('%s') returned al=%u (dl_stage=%d)\n",
            save_name, load_ret, skyrecom_vfs_get_direct_load_stage());
    if (skyrecom_vfs_get_direct_load_stage() == 2) {
        /* Fallback if fn_load() returned after already completing load in-place */
        skyrecom_vfs_set_direct_load_stage(4);
    }
}

static void maybe_advance_direct_load_stage(void) {
    if (__builtin_expect(skyrecom_vfs_get_direct_load_stage() != 2, 1)) return;
    if (skyrecom_memory_is_readable(0x012E3561u, 1u)) {
        uint8_t is_loading = *(const uint8_t*)guest_to_host(0x012E3561u);
        if (is_loading != 0u) {
            skyrecom_vfs_set_direct_load_stage(3);
        }
    }
}
#endif

SKSE_DEFINE_WRAPPER(sub_00679200, SKYRECOM_SKSE_HOOK_SAVE_GAME)
SKSE_DEFINE_WRAPPER(sub_0067B720, SKYRECOM_SKSE_HOOK_LOAD_GAME)

/* ============================================================================
 * In-Game QuickSave / QuickLoad & Real-Time Native Single-Pass FXAA Toggle
 *
 * Verified directly in TESV.exe 1.9.32.0:
 *   - QuickSave (sub_00878B50): if (sub_00681180(mgr, 1)) sub_0067FE10(mgr, 8);
 *   - QuickLoad (sub_00878B50): if (sub_00681840(mgr, 1)) sub_0067FE10(mgr, 16);
 *   - FXAA (recomp_4544.c L1651):
 *       0x012CFAA8 = bFXAAEnabled:Display (byte)
 *       *(*(uint32_t*)(*(uint32_t*)0x01BA8280 + 0x8) + 0xC) + 0x4 = ImageSpaceEffectFXAA::enabled (byte)
 *   Single native engine FXAA pass — zero double FXAA, immediate next-frame effect.
 * ============================================================================ */
static volatile int s_pending_quick_action = 0; /* 1 = QuickSave, 2 = QuickLoad */
static volatile int s_pending_fxaa         = -1; /* -1 = none, 0 = off, 1 = on (applied at frame boundary!) */
static volatile int s_pending_menu_toggle  = 0; /* 1=Inventory, 2=Map, 3=Journal, 4=Magic, 5=Favorites */
static uint64_t     s_last_menu_toggle_ms  = 0u;
static volatile int s_ram_saver_enabled    = 0;
static skyrecom_ram_saver_trim_cb_t s_ram_saver_trim_cb = NULL;
static uint32_t     s_ram_saver_tick_div   = 0u;
static int          s_ram_saver_was_loading = 0;
static uint64_t     s_ram_saver_last_trim_ms = 0u;

__attribute__((visibility("default")))
void skyrecom_set_ram_saver_enabled(int enabled) {
    __atomic_store_n(&s_ram_saver_enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
}

__attribute__((visibility("default")))
int skyrecom_get_ram_saver_enabled(void) {
    return __atomic_load_n(&s_ram_saver_enabled, __ATOMIC_ACQUIRE);
}

__attribute__((visibility("default")))
void skyrecom_set_ram_saver_trim_cb(skyrecom_ram_saver_trim_cb_t cb) {
    __atomic_store_n(&s_ram_saver_trim_cb, cb, __ATOMIC_RELEASE);
}

static uint64_t monotonic_ms_now(void);

static inline void maybe_run_ram_saver_main_thread(void) {
    if (__builtin_expect(__atomic_load_n(&s_ram_saver_enabled, __ATOMIC_RELAXED) == 0, 1)) return;
    if ((++s_ram_saver_tick_div & 31u) != 0u) return; /* Poll ~1-2x/sec: zero hot-loop cost */
    skyrecom_ram_saver_trim_cb_t cb = __atomic_load_n(&s_ram_saver_trim_cb, __ATOMIC_ACQUIRE);
    if (!cb) return;

    int is_loading = skyrecom_input_is_named_menu_open("Loading Menu");
    uint64_t now_ms = monotonic_ms_now();
    if (s_ram_saver_was_loading && !is_loading) {
        /* Cell/save/interior load just finished: safe transition window to reclaim idle RAM */
        s_ram_saver_was_loading = 0;
        if (now_ms == 0u || s_ram_saver_last_trim_ms == 0u || (now_ms - s_ram_saver_last_trim_ms) >= 15000u) {
            s_ram_saver_last_trim_ms = now_ms;
            cb(1);
        }
        return;
    }
    s_ram_saver_was_loading = is_loading;
    if (!is_loading && now_ms > 0u &&
        (s_ram_saver_last_trim_ms == 0u || (now_ms - s_ram_saver_last_trim_ms) >= 60000u)) {
        if (skyrecom_input_is_named_menu_open("Journal Menu") ||
            skyrecom_input_is_named_menu_open("InventoryMenu") ||
            skyrecom_input_is_named_menu_open("MapMenu")) {
            s_ram_saver_last_trim_ms = now_ms;
            cb(1);
        }
    }
}

static uint64_t monotonic_ms_now(void) {
#if defined(_WIN32)
    return (uint64_t)GetTickCount64();
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000L);
    }
    return 0u;
#endif
}

__attribute__((visibility("default")))
void skyrecom_request_quicksave(void) {
    __atomic_store_n(&s_pending_quick_action, 1, __ATOMIC_RELEASE);
}

__attribute__((visibility("default")))
void skyrecom_request_quickload(void) {
    __atomic_store_n(&s_pending_quick_action, 2, __ATOMIC_RELEASE);
}

__attribute__((visibility("default")))
void skyrecom_request_menu_toggle(int menu_id) {
    if (menu_id >= 1 && menu_id <= 8) {
        __atomic_store_n(&s_pending_menu_toggle, menu_id, __ATOMIC_RELEASE);
    }
}

/* Thread-safe FXAA toggle: NEVER mutate ImageSpaceEffectFXAA::enabled from the Android UI thread
 * mid-frame (causes TOCTOU crash in ImageSpaceManager::Render ping-pong RT selection!).
 * Instead, queue atomically and apply strictly on the Main Render thread at sub_00CAECB0 entry. */
__attribute__((visibility("default")))
int skyrecom_set_live_fxaa(int enabled) {
    int val = enabled ? 1 : 0;
    __atomic_store_n(&s_pending_fxaa, val, __ATOMIC_RELEASE);
    fprintf(stderr, "[SKYRECOM:FXAA] Queued live native FXAA -> %d (will apply at frame boundary)\n", val);
    return 1;
}

static void maybe_apply_pending_fxaa_main_thread(void) {
    int want = __atomic_exchange_n(&s_pending_fxaa, -1, __ATOMIC_ACQ_REL);
    if (__builtin_expect(want < 0, 1)) return;
    if (g_mem_base == 0) return;
    uint8_t val = want ? 1u : 0u;
    int applied = 0;
    if (skyrecom_memory_is_writable(0x012CFAA8u, 1u)) {
        *(uint8_t*)guest_to_host(0x012CFAA8u) = val;
        applied = 1;
    }
    if (skyrecom_memory_is_readable(0x01BA8280u, 4u)) {
        uint32_t ism_va = *(const uint32_t*)guest_to_host(0x01BA8280u);
        if (ism_va >= 0x00400000u && ism_va < 0xF0000000u &&
            skyrecom_memory_is_readable(ism_va + 0x08u, 4u)) {
            uint32_t arr_va = *(const uint32_t*)guest_to_host(ism_va + 0x08u);
            if (arr_va >= 0x00400000u && arr_va < 0xF0000000u &&
                skyrecom_memory_is_readable(arr_va + 0x0Cu, 4u)) {
                uint32_t fxaa_va = *(const uint32_t*)guest_to_host(arr_va + 0x0Cu);
                if (fxaa_va >= 0x00400000u && fxaa_va < 0xF0000000u &&
                    skyrecom_memory_is_writable(fxaa_va + 0x04u, 1u)) {
                    *(uint8_t*)guest_to_host(fxaa_va + 0x04u) = val;
                    applied = 1;
                }
            }
        }
    }
    fprintf(stderr, "[SKYRECOM:FXAA] Applied live native FXAA -> %u at frame boundary (applied=%d)\n",
            (unsigned)val, applied);
}

static volatile int s_pending_fps_limit = 0;

/* Safe Live FPS Limit + Havok fMaxTime Sync (30 / 45 / 60 FPS):
 * Updates the atomic D3D9 deadline limiter immediately and queues Havok's fMaxTime:HAVOK float
 * (verified TESV.exe 1.9.32.0 Setting VA 0x012D19E8, read live every Havok physics step)
 * to be written strictly on the Main Render thread at sub_00CAECB0 entry. */
__attribute__((visibility("default")))
int skyrecom_set_live_fps_limit(int fps) {
    int norm = (fps == 30) ? 30 : ((fps == 45) ? 45 : 60);
    skyrecom_graphics_set_fps_limit((uint32_t)norm);
    __atomic_store_n(&s_pending_fps_limit, norm, __ATOMIC_RELEASE);
    fprintf(stderr, "[SKYRECOM:FPS] Live FPS limit -> %d (Havok fMaxTime sync queued)\n", norm);
    return 1;
}

__attribute__((visibility("default")))
int skyrecom_get_live_fps_limit(void) {
    int pend = __atomic_load_n(&s_pending_fps_limit, __ATOMIC_ACQUIRE);
    if (pend == 30 || pend == 45 || pend == 60) return pend;
    uint32_t cur = skyrecom_graphics_get_fps_limit();
    return (cur == 30u) ? 30 : ((cur == 45u) ? 45 : 60);
}

static void maybe_apply_pending_fps_limit_main_thread(void) {
    int want = __atomic_exchange_n(&s_pending_fps_limit, 0, __ATOMIC_ACQ_REL);
    if (__builtin_expect(want == 0, 1)) return;
    if (g_mem_base == 0) return;
    float max_time = (want == 30) ? 0.033333f : ((want == 45) ? 0.022222f : 0.016667f);
    if (skyrecom_memory_is_writable(0x012D19E8u, 4u)) {
        *(float*)guest_to_host(0x012D19E8u) = max_time;
        fprintf(stderr, "[SKYRECOM:FPS] Applied live Havok fMaxTime=%.6f (0x012D19E8) for %d FPS\n", max_time, want);
    }
}

static void send_ui_holder_msg_main_thread(SKYRECOM_CPU_CONTEXT* cpu, uint32_t ui_va,
                                           uint32_t ui_str_va, recomp_func_t fn_ui_msg,
                                           uint32_t scratch_esp, uint32_t holder_off,
                                           uint32_t msg_type) {
    uint32_t* sp = (uint32_t*)guest_to_host(scratch_esp);
    sp[0] = 0xDEAD0000u;
    sp[1] = ui_str_va + holder_off;
    sp[2] = msg_type;
    sp[3] = 0u;
    SKYRECOM_REG_ECX(cpu) = ui_va;
    SKYRECOM_REG_ESP(cpu) = scratch_esp;
    cpu->cur_func = 0x00431B00u;
    skyrecom_aot_invoke_pinned(fn_ui_msg);
}

static void maybe_run_pending_menu_toggle_main_thread(void) {
    int mid = __atomic_exchange_n(&s_pending_menu_toggle, 0, __ATOMIC_ACQ_REL);
    if (__builtin_expect(mid == 0, 1)) return;
    /* Canonical menu names & UIStringHolder (0x012E35E0) BSFixedString offsets:
     *   1=Inventory (I), 2=Map (M), 3=Journal/Quests (J), 4=Magic (P),
     *   5=Favorites (Q), 6=Journal/System (Esc), 7=Sleep/Wait (T), 8=TweenMenu/Back (Tab) */
    static const char* const k_menus[9] = {
        NULL, "InventoryMenu", "MapMenu", "Journal Menu", "MagicMenu",
        "FavoritesMenu", "Journal Menu", "Sleep/Wait Menu", "TweenMenu"
    };
    static const uint32_t k_holder_offs[9] = {
        0u, 0x44u, 0x88u, 0xA4u, 0x64u, 0xACu, 0xA4u, 0x9Cu, 0x78u
    };
    if (mid < 1 || mid > 8 || g_mem_base == 0) return;

    /* 300ms debounce prevents accidental double-open/close from touch bounce */
    uint64_t now_ms = monotonic_ms_now();
    if (now_ms > 0u && s_last_menu_toggle_ms > 0u && (now_ms - s_last_menu_toggle_ms) < 300u) {
        return;
    }

    const char* mname = k_menus[mid];
    if (!skyrecom_memory_is_readable(0x012E35E0u, 8u)) return;
    uint32_t ui_str_va = *(const uint32_t*)guest_to_host(0x012E35E0u);
    uint32_t ui_va     = *(const uint32_t*)guest_to_host(0x012E35E4u);
    recomp_func_t fn_ui_msg       = recomp_lookup(0x00431B00u);
    recomp_func_t fn_journal_open = (mid == 3 || mid == 6 || mid == 8) ? recomp_lookup(0x008AB940u) : NULL;
    recomp_func_t fn_wait_open    = (mid == 7 || mid == 8) ? recomp_lookup(0x00887B20u) : NULL;
    recomp_func_t fn_tween_open   = (mid == 8) ? recomp_lookup(0x00894EE0u) : NULL;
    SKYRECOM_CPU_CONTEXT* cpu = skyrecom_cpu_ctx();
    if (!ui_str_va || !ui_va || !fn_ui_msg || !cpu || SKYRECOM_REG_ESP(cpu) < 0x10000u) return;
    if ((mid == 3 || mid == 6) && !fn_journal_open) return;
    if (mid == 7 && !fn_wait_open) return;
    if (mid == 8 && (!fn_tween_open || !fn_journal_open || !fn_wait_open)) return;

    /* Hard-blocking overlays: NEVER open or close menus underneath active popups/loads/console.
     * IMPORTANT: NEVER block on "Fader Menu" or "Mist Menu" — Skyrim keeps Fader Menu instantiated
     * in menuTable with bit 0x40 set during normal gameplay! */
    static const char* const k_hard_blocking[] = {
        "Loading Menu", "Main Menu", "Console", "MessageBoxMenu", "Quantity Menu"
    };
    for (size_t i = 0; i < sizeof(k_hard_blocking) / sizeof(k_hard_blocking[0]); ++i) {
        if (skyrecom_input_is_named_menu_open(k_hard_blocking[i])) return;
    }

    static const char* const k_excl_names[] = {
        "InventoryMenu", "MapMenu", "Journal Menu", "MagicMenu", "FavoritesMenu", "TweenMenu"
    };
    static const uint32_t k_excl_offs[] = {
        0x44u, 0x88u, 0xA4u, 0x64u, 0xACu, 0x78u
    };

    int is_open = skyrecom_input_is_named_menu_open(mname);
    int tab_has_close_target = 0;
    if (mid == 8) {
        if (skyrecom_input_is_named_menu_open("Journal Menu") ||
            skyrecom_input_is_named_menu_open("Sleep/Wait Menu")) {
            tab_has_close_target = 1;
        } else {
            for (size_t i = 0; i < sizeof(k_excl_names) / sizeof(k_excl_names[0]); ++i) {
                if (skyrecom_input_is_named_menu_open(k_excl_names[i])) {
                    tab_has_close_target = 1;
                    break;
                }
            }
        }
    }

    if (!is_open && !tab_has_close_target) {
        /* Never force-open a shortcut menu on top of blocking/modal gameplay menus */
        static const char* const k_modal_blocking[] = {
            "Dialogue Menu", "Lockpicking Menu", "Crafting Menu", "BarterMenu", "ContainerMenu",
            "Sleep/Wait Menu", "RaceSex Menu", "LevelUp Menu", "Book Menu",
            "Training Menu", "GiftMenu", "Tutorial Menu", "StatsMenu"
        };
        for (size_t i = 0; i < sizeof(k_modal_blocking) / sizeof(k_modal_blocking[0]); ++i) {
            if (skyrecom_input_is_named_menu_open(k_modal_blocking[i])) return;
        }
    }

    s_last_menu_toggle_ms = now_ms;

    uint32_t saved_eax = SKYRECOM_REG_EAX(cpu), saved_ecx = SKYRECOM_REG_ECX(cpu),
             saved_edx = SKYRECOM_REG_EDX(cpu), saved_ebx = SKYRECOM_REG_EBX(cpu);
    uint32_t saved_esp = SKYRECOM_REG_ESP(cpu), saved_ebp = cpu->r_ebp,
             saved_esi = SKYRECOM_REG_ESI(cpu), saved_edi = SKYRECOM_REG_EDI(cpu);
    uint32_t saved_fk  = cpu->flag_k, saved_fa = cpu->flag_a, saved_fb = cpu->flag_b, saved_fcf = cpu->flag_cf;
    uint32_t saved_cur = cpu->cur_func;

    uint32_t scratch_esp = (saved_esp - 0x200u) & ~0xFu;
    if (skyrecom_memory_is_writable(scratch_esp - 0x40u, 0x100u)) {
        if (mid == 8) {
            /* TAB = close open shortcut/Tween/Journal/Wait menu, or open TweenMenu natively (sub_00894EE0) */
            if (skyrecom_input_is_named_menu_open("Journal Menu")) {
                uint32_t* sp = (uint32_t*)guest_to_host(scratch_esp);
                sp[0] = 0xDEAD0000u; sp[1] = 0u;
                SKYRECOM_REG_ESP(cpu) = scratch_esp;
                cpu->cur_func = 0x008AB940u;
                skyrecom_aot_invoke_pinned(fn_journal_open);
            } else if (skyrecom_input_is_named_menu_open("Sleep/Wait Menu")) {
                uint32_t* sp = (uint32_t*)guest_to_host(scratch_esp);
                sp[0] = 0xDEAD0000u; sp[1] = 0u;
                SKYRECOM_REG_ESP(cpu) = scratch_esp;
                cpu->cur_func = 0x00887B20u;
                skyrecom_aot_invoke_pinned(fn_wait_open);
            } else if (tab_has_close_target) {
                for (size_t i = 0; i < sizeof(k_excl_names) / sizeof(k_excl_names[0]); ++i) {
                    if (skyrecom_input_is_named_menu_open(k_excl_names[i])) {
                        send_ui_holder_msg_main_thread(cpu, ui_va, ui_str_va, fn_ui_msg,
                                                       scratch_esp, k_excl_offs[i], 3u /* kMessage_Close */);
                    }
                }
            } else {
                uint32_t* sp = (uint32_t*)guest_to_host(scratch_esp);
                sp[0] = 0xDEAD0000u;
                SKYRECOM_REG_ESP(cpu) = scratch_esp;
                cpu->cur_func = 0x00894EE0u;
                skyrecom_aot_invoke_pinned(fn_tween_open);
            }
        } else {
            /* Before opening a shortcut menu, close any other mutually-exclusive shortcut/TweenMenu
             * so modal menus never stack and corrupt Skyrim's Xbox ControlMap input context! */
            if (!is_open) {
                for (size_t i = 0; i < sizeof(k_excl_names) / sizeof(k_excl_names[0]); ++i) {
                    if (strcmp(k_excl_names[i], mname) != 0 && skyrecom_input_is_named_menu_open(k_excl_names[i])) {
                        send_ui_holder_msg_main_thread(cpu, ui_va, ui_str_va, fn_ui_msg,
                                                       scratch_esp, k_excl_offs[i], 3u /* kMessage_Close */);
                    }
                }
            }

            if (mid == 3 || mid == 6) {
                /* Journal Menu REQUIRES BSUIMessageData(bData: 1=Quests tab 0, 0=System tab 2).
                 * Verified in JournalMenu::ProcessMessage (0x008ABE30): tabIdx = ((bData ? 1 : 0) - 1) & 2.
                 * Native MenuOpenHandler::ProcessButton calls sub_008AB940(openQuestsTab) (cdecl):
                 * - If closed: allocates BSUIMessageData via sub_00A5C1A0 -> opens target tab fully!
                 * - If already open: dispatches Scaleform Tab KeyDown/KeyUp -> saves & closes cleanly! */
                uint32_t* sp = (uint32_t*)guest_to_host(scratch_esp);
                sp[0] = 0xDEAD0000u;
                sp[1] = (mid == 3) ? 1u : 0u; /* 1 = Quests tab (J), 0 = System tab (Esc/Start) */
                SKYRECOM_REG_ESP(cpu) = scratch_esp;
                cpu->cur_func = 0x008AB940u;
                skyrecom_aot_invoke_pinned(fn_journal_open);
            } else if (mid == 7) {
                /* Sleep/Wait Menu REQUIRES BSUIMessageData(bData=0 for Wait).
                 * Native sub_00887B20(0) (cdecl) checks PlayerCharacter::CanWait() and toggles cleanly! */
                uint32_t* sp = (uint32_t*)guest_to_host(scratch_esp);
                sp[0] = 0xDEAD0000u;
                sp[1] = 0u; /* 0 = Wait mode (not bed Sleep) */
                SKYRECOM_REG_ESP(cpu) = scratch_esp;
                cpu->cur_func = 0x00887B20u;
                skyrecom_aot_invoke_pinned(fn_wait_open);
            } else {
                uint32_t msg_type = is_open ? 3u /* kMessage_Close */ : 1u /* kMessage_Open */;
                send_ui_holder_msg_main_thread(cpu, ui_va, ui_str_va, fn_ui_msg,
                                               scratch_esp, k_holder_offs[mid], msg_type);
            }
        }
    }

    SKYRECOM_REG_EAX(cpu) = saved_eax; SKYRECOM_REG_ECX(cpu) = saved_ecx; SKYRECOM_REG_EDX(cpu) = saved_edx; SKYRECOM_REG_EBX(cpu) = saved_ebx;
    SKYRECOM_REG_ESP(cpu) = saved_esp; cpu->r_ebp = saved_ebp; SKYRECOM_REG_ESI(cpu) = saved_esi; SKYRECOM_REG_EDI(cpu) = saved_edi;
    cpu->flag_k = saved_fk; cpu->flag_a = saved_fa; cpu->flag_b = saved_fb; cpu->flag_cf = saved_fcf;
    cpu->cur_func = saved_cur;
}

__attribute__((visibility("default")))
int skyrecom_get_live_fxaa(void) {
    int pend = __atomic_load_n(&s_pending_fxaa, __ATOMIC_ACQUIRE);
    if (pend >= 0) return pend;
    if (g_mem_base == 0) return 0;
    if (skyrecom_memory_is_readable(0x01BA8280u, 4u)) {
        uint32_t ism_va = *(const uint32_t*)guest_to_host(0x01BA8280u);
        if (ism_va >= 0x00400000u && ism_va < 0xF0000000u &&
            skyrecom_memory_is_readable(ism_va + 0x08u, 4u)) {
            uint32_t arr_va = *(const uint32_t*)guest_to_host(ism_va + 0x08u);
            if (arr_va >= 0x00400000u && arr_va < 0xF0000000u &&
                skyrecom_memory_is_readable(arr_va + 0x0Cu, 4u)) {
                uint32_t fxaa_va = *(const uint32_t*)guest_to_host(arr_va + 0x0Cu);
                if (fxaa_va >= 0x00400000u && fxaa_va < 0xF0000000u &&
                    skyrecom_memory_is_readable(fxaa_va + 0x04u, 1u)) {
                    return *(const uint8_t*)guest_to_host(fxaa_va + 0x04u) ? 1 : 0;
                }
            }
        }
    }
    if (skyrecom_memory_is_readable(0x012CFAA8u, 1u)) {
        return *(const uint8_t*)guest_to_host(0x012CFAA8u) ? 1 : 0;
    }
    return 0;
}

static void maybe_run_pending_quick_action(void) {
    int action = __atomic_exchange_n(&s_pending_quick_action, 0, __ATOMIC_ACQ_REL);
    if (__builtin_expect(action == 0, 1)) return;
    if (!skyrecom_memory_is_readable(0x01B2E3A8u, 4u)) return;
    uint32_t mgr_va = *(const uint32_t*)guest_to_host(0x01B2E3A8u);
    if (mgr_va < 0x00400000u || mgr_va >= 0xF0000000u) return;

    recomp_func_t fn_check = recomp_lookup(action == 1 ? 0x00681180u : 0x00681840u);
    recomp_func_t fn_queue = recomp_lookup(0x0067FE10u);
    SKYRECOM_CPU_CONTEXT* cpu = skyrecom_cpu_ctx();
    if (!fn_check || !fn_queue || !cpu || SKYRECOM_REG_ESP(cpu) < 0x10000u) return;

    uint32_t scratch_esp = (SKYRECOM_REG_ESP(cpu) - 0x200u) & ~0xFu;
    if (!skyrecom_memory_is_writable(scratch_esp - 0x40u, 0x100u)) return;

    uint32_t saved_eax = SKYRECOM_REG_EAX(cpu), saved_ecx = SKYRECOM_REG_ECX(cpu), saved_edx = SKYRECOM_REG_EDX(cpu), saved_ebx = SKYRECOM_REG_EBX(cpu);
    uint32_t saved_esp = SKYRECOM_REG_ESP(cpu), saved_ebp = cpu->r_ebp, saved_esi = SKYRECOM_REG_ESI(cpu), saved_edi = SKYRECOM_REG_EDI(cpu);
    uint32_t saved_fk  = cpu->flag_k, saved_fa = cpu->flag_a, saved_fb = cpu->flag_b, saved_fcf = cpu->flag_cf;
    uint32_t saved_cur = cpu->cur_func;

    /* 1. CanSave(1) or CanLoad(1) */
    uint32_t* sp = (uint32_t*)guest_to_host(scratch_esp);
    sp[0] = 0xDEAD0000u;
    sp[1] = 1u;
    SKYRECOM_REG_ECX(cpu) = mgr_va;
    SKYRECOM_REG_ESP(cpu) = scratch_esp;
    cpu->cur_func = (action == 1) ? 0x00681180u : 0x00681840u;
    skyrecom_aot_invoke_pinned(fn_check);
    uint32_t allowed = SKYRECOM_REG_EAX(cpu) & 0xFFu;

    if (allowed) {
        /* 2. QueueSaveLoadTask(8 = QuickSave, 16 = QuickLoad) */
        sp = (uint32_t*)guest_to_host(scratch_esp);
        sp[0] = 0xDEAD0000u;
        sp[1] = (action == 1) ? 8u : 16u;
        SKYRECOM_REG_ECX(cpu) = mgr_va;
        SKYRECOM_REG_ESP(cpu) = scratch_esp;
        cpu->cur_func = 0x0067FE10u;
        skyrecom_aot_invoke_pinned(fn_queue);
        fprintf(stderr, "[SKYRECOM:QUICK_%s] Queued native task successfully (mgr=0x%08X)\n",
                action == 1 ? "SAVE" : "LOAD", mgr_va);
    } else {
        fprintf(stderr, "[SKYRECOM:QUICK_%s] Blocked by engine Can%s(1)==0 (e.g. menu/combat/loading)\n",
                action == 1 ? "SAVE" : "LOAD", action == 1 ? "Save" : "Load");
    }

    SKYRECOM_REG_EAX(cpu) = saved_eax; SKYRECOM_REG_ECX(cpu) = saved_ecx; SKYRECOM_REG_EDX(cpu) = saved_edx; SKYRECOM_REG_EBX(cpu) = saved_ebx;
    SKYRECOM_REG_ESP(cpu) = saved_esp; cpu->r_ebp = saved_ebp; SKYRECOM_REG_ESI(cpu) = saved_esi; SKYRECOM_REG_EDI(cpu) = saved_edi;
    cpu->flag_k = saved_fk; cpu->flag_a = saved_fa; cpu->flag_b = saved_fb; cpu->flag_cf = saved_fcf;
    cpu->cur_func = saved_cur;
}

/* Fast Clean Exit: When Skyrim sets Main->quitGame=1 (Quit -> Android / MainMenu -> Quit),
 * bypass TESV.exe's notorious post-loop destructor cascade (which crashes in sub_0055DF80
 * at NULL+0x24 with mods/vanilla alike) and trigger a clean host unwind via s_exit_hook. */
static inline void maybe_handle_clean_quit_main_thread(void) {
    if (__builtin_expect(!skyrecom_memory_is_readable(0x01B2E860u, 4u), 0)) return;
    uint32_t g_main = *(const uint32_t*)guest_to_host(0x01B2E860u);
    if (__builtin_expect(!g_main || !skyrecom_memory_is_readable(g_main + 4u, 1u), 0)) return;
    if (__builtin_expect(*(const uint8_t*)guest_to_host(g_main + 4u) != 0u, 0)) {
        fprintf(stderr, "[SKYRECOM:QUIT] Main->quitGame=1 (g_main=0x%08X); performing clean fast exit\n", g_main);
        fflush(stderr);
        skyrecom_win32_request_clean_exit(0u, "SkyrimQuitGame");
    }
}

static uintptr_t s_bethesda_fixes_base = 0u;

/* Post-SKSE Bethesda 1.9.32.0 engine bug guard (100% compatible with CrashFixPlugin.dll):
 * In sub_0046E720 (NiNode m_children loop), 0x0046EACA jumps to 0x0046ECC6 instead of
 * 0x0046EE9A when a NIF mesh has a NULL child slot, crashing at 0x0046ECF5 (NULL+0xB4).
 * Runs strictly AFTER all SKSE plugins have loaded and BEFORE MainMenu/DirectLoad loads any save,
 * and ONLY patches untouched vanilla bytes. */
static void maybe_apply_post_skse_engine_fixes_main_thread(void) {
    uintptr_t cur_base = (uintptr_t)__atomic_load_n(&g_mem_base, __ATOMIC_RELAXED);
    if (__builtin_expect(cur_base == 0u ||
                         __atomic_load_n(&s_bethesda_fixes_base, __ATOMIC_RELAXED) == cur_base, 1)) {
        return;
    }
    __atomic_store_n(&s_bethesda_fixes_base, cur_base, __ATOMIC_RELEASE);

    static const uint8_t k_orig_jcc[6]  = { 0x0Fu, 0x84u, 0xF6u, 0x01u, 0x00u, 0x00u }; /* je 0x0046ECC6 */
    static const uint8_t k_orig_load[6] = { 0x8Bu, 0xAEu, 0xB4u, 0x00u, 0x00u, 0x00u }; /* mov ebp, [esi+0xB4] */
    if (skyrecom_memory_is_readable(0x0046EACAu, 6u) &&
        skyrecom_memory_is_readable(0x0046ECF5u, 6u)) {
        const uint8_t* p_jcc  = (const uint8_t*)guest_to_host(0x0046EACAu);
        const uint8_t* p_load = (const uint8_t*)guest_to_host(0x0046ECF5u);
        if (p_jcc && p_load &&
            memcmp(p_jcc, k_orig_jcc, 6u) == 0 &&
            memcmp(p_load, k_orig_load, 6u) == 0) {
            DWORD old_prot = 0u;
            if (skyrecom_virtual_protect(0x0046EACAu, 6u, 0x40u /* PAGE_EXECUTE_READWRITE */, &old_prot)) {
                uint8_t* pw = (uint8_t*)guest_to_host(0x0046EACAu);
                if (pw && memcmp(pw, k_orig_jcc, 6u) == 0) {
                    /* Redirect 0x0046EACA -> 0x0046EE9A (rel32 = 0x0046EE9A - 0x0046EAD0 = 0x000003CA) */
                    pw[2] = 0xCAu;
                    pw[3] = 0x03u;
                    pw[4] = 0x00u;
                    pw[5] = 0x00u;
                }
                DWORD dummy = 0u;
                skyrecom_virtual_protect(0x0046EACAu, 6u, old_prot ? old_prot : 0x20u /* PAGE_EXECUTE_READ */, &dummy);
                skyrecom_text_patch_rescan_page(0x0046EACAu);
                fprintf(stderr, "[SKYRECOM:FIX] Applied post-SKSE NiNode NULL-child guard (0x0046EACA -> 0x0046EE9A)\n");
            }
        }
    }
}

static void skse_body_sub_00682400(void) {
    maybe_apply_post_skse_engine_fixes_main_thread();
    maybe_handle_clean_quit_main_thread();
    maybe_run_pending_quick_action();
    maybe_run_pending_menu_toggle_main_thread();
    maybe_run_ram_saver_main_thread();
    recomp_func_t hk = __atomic_load_n(&s_skse_hooks[SKYRECOM_SKSE_HOOK_SAVELOAD_PROCESS], __ATOMIC_ACQUIRE);
    if (__builtin_expect(hk != NULL, 0)) {
        hk();
    } else if (sub_00682400_orig) {
        skyrecom_aot_invoke_pinned((recomp_func_t)sub_00682400_orig);
    }
#if defined(__ANDROID__)
    maybe_run_oneshot_direct_load();
    maybe_advance_direct_load_stage();
#endif
}
SKSE_WRAP_CUSTOM_BODY(sub_00682400)

SKSE_DEFINE_WRAPPER(sub_00680350, SKYRECOM_SKSE_HOOK_DELETE_SAVE)
SKSE_DEFINE_WRAPPER(sub_00575A20, SKYRECOM_SKSE_HOOK_NEW_GAME)
SKSE_DEFINE_WRAPPER(sub_00842140, SKYRECOM_SKSE_HOOK_STD_ITEM_DATA_CTOR)
SKSE_DEFINE_WRAPPER(sub_00873D70, SKYRECOM_SKSE_HOOK_MAGIC_ITEM_DATA_CTOR)
SKSE_DEFINE_WRAPPER(sub_008A7020, SKYRECOM_SKSE_HOOK_SYSTEM_VERSION)
SKSE_DEFINE_WRAPPER(sub_0085C030, SKYRECOM_SKSE_HOOK_FAV_ADD_SPELL)
SKSE_DEFINE_WRAPPER(sub_0085C2E0, SKYRECOM_SKSE_HOOK_FAV_ADD_SHOUT)
SKSE_DEFINE_WRAPPER(sub_0085C580, SKYRECOM_SKSE_HOOK_FAV_ADD_ITEMS)
SKSE_DEFINE_WRAPPER(sub_0084B4C0, SKYRECOM_SKSE_HOOK_CONTAINER_CATEGORIES)
SKSE_DEFINE_WRAPPER(sub_0084CD40, SKYRECOM_SKSE_HOOK_CRAFT_CONSTRUCTIBLE)
SKSE_DEFINE_WRAPPER(sub_00856650, SKYRECOM_SKSE_HOOK_CRAFT_SMITHING)
SKSE_DEFINE_WRAPPER(sub_0084D560, SKYRECOM_SKSE_HOOK_CRAFT_ALCHEMY)
SKSE_DEFINE_WRAPPER(sub_0084E450, SKYRECOM_SKSE_HOOK_CRAFT_ENCHANT)
SKSE_DEFINE_WRAPPER(sub_0084F7A0, SKYRECOM_SKSE_HOOK_ALCHEMY_CATS)
SKSE_DEFINE_WRAPPER(sub_00922ED0, SKYRECOM_SKSE_HOOK_GFX_OBJ_INVOKE)
SKSE_DEFINE_WRAPPER(sub_00739FD0, SKYRECOM_SKSE_HOOK_CROSSHAIR_LOOKUP)
SKSE_DEFINE_WRAPPER(sub_00699100, SKYRECOM_SKSE_HOOK_DATA_LOAD_SCRIPTS)
SKSE_DEFINE_WRAPPER(sub_006533D0, SKYRECOM_SKSE_HOOK_CAMERA_SET_STATE)
SKSE_DEFINE_WRAPPER(sub_00780920, SKYRECOM_SKSE_HOOK_ACTOR_WEAPON_SWING)
SKSE_DEFINE_WRAPPER(sub_0077FBB0, SKYRECOM_SKSE_HOOK_ANIM_ACTION_DISPATCH)
SKSE_DEFINE_WRAPPER(sub_00653C50, SKYRECOM_SKSE_HOOK_VOICE_FILE_LOOKUP)
SKSE_DEFINE_WRAPPER(sub_00892CE0, SKYRECOM_SKSE_HOOK_SUBTITLE_SHOW)
SKSE_DEFINE_WRAPPER(sub_00892AB0, SKYRECOM_SKSE_HOOK_SUBTITLE_UPDATE)
static void skse_body_sub_00CAECB0(void) {
    maybe_handle_clean_quit_main_thread();
    maybe_apply_pending_fxaa_main_thread();
    maybe_apply_pending_fps_limit_main_thread();
    recomp_func_t hk = __atomic_load_n(&s_skse_hooks[SKYRECOM_SKSE_HOOK_PRE_RENDER], __ATOMIC_ACQUIRE);
    if (__builtin_expect(hk != NULL, 0)) {
        hk();
    } else if (sub_00CAECB0_orig) {
        skyrecom_aot_invoke_pinned((recomp_func_t)sub_00CAECB0_orig);
    }
}
SKSE_WRAP_CUSTOM_BODY(sub_00CAECB0)

/* ============================================================================
 * Adaptive Ultrawide Fix — BSScaleformManager::LoadMovie (0x00A60C80)
 *
 * Works natively in libTESV.so for ALL users (with and without SKSE).
 * On any ultrawide resolution (aspect > 16:9 + 0.02, e.g. 21:9 or 20:9 native),
 * Skyrim's 14+ SM_NoBorder (3) menus (Inventory, Magic, Container, Barter,
 * Gift, Crafting, Dialogue, StartMenu, Lockpicking, RaceSex_menu, Training,
 * MessageBox, BookMenu, StatsMenu) scale by width/1280 and slice off 15-33%
 * of top/bottom UI & subtitles. Remapping SM_NoBorder (3) -> SM_ShowAll (1)
 * scales uniformly by height/720, preserving 1:1 aspect ratio, full ultrawide
 * 3D backdrop, and exact Scaleform ScreenToStage cursor/touch hit-testing,
 * while keeping FaderMenu (SM_ExactFit=2) and Console/LevelUp (SM_NoScale=0) intact.
 * ============================================================================ */
static int      s_ultrawide_fix_enabled    = 1;
static uint32_t s_ultrawide_log_count      = 0u;
static uint32_t s_ultrawide_fov_logs       = 0u;
static uint32_t s_ultrawide_menu3d_logs    = 0u;
static uint32_t s_uw_last_world_cam        = 0u;
static uint32_t s_uw_last_world_sw         = 0u;
static uint32_t s_uw_last_world_sh         = 0u;

__attribute__((visibility("default")))
void skyrecom_ui_set_ultrawide_fix(int enabled) {
    __atomic_store_n(&s_ultrawide_fix_enabled, enabled ? 1 : 0, __ATOMIC_RELEASE);
    __atomic_store_n(&s_ultrawide_log_count, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&s_ultrawide_fov_logs, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&s_ultrawide_menu3d_logs, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&s_uw_last_world_cam, 0u, __ATOMIC_RELAXED);
}

__attribute__((visibility("default")))
int skyrecom_ui_get_ultrawide_fix(void) {
    return __atomic_load_n(&s_ultrawide_fix_enabled, __ATOMIC_ACQUIRE);
}

__attribute__((visibility("default")))
uint32_t skyrecom_ui_adapt_scale_mode(uint32_t orig_mode, uint32_t screen_w, uint32_t screen_h) {
    if (!__atomic_load_n(&s_ultrawide_fix_enabled, __ATOMIC_ACQUIRE)) return orig_mode;
    if (orig_mode != 3u /* SM_NoBorder */) return orig_mode;
    if (screen_w == 0u || screen_h == 0u) return orig_mode;
    /* Trigger strictly above 16:9 (1.7778 + 0.02 = 1.7978) so 4:3, 16:10, and 16:9 stay untouched */
    double aspect = (double)screen_w / (double)screen_h;
    if (aspect > (16.0 / 9.0 + 0.02)) {
        return 1u /* SM_ShowAll */;
    }
    return orig_mode;
}

__attribute__((visibility("default")))
float skyrecom_ui_adapt_fov_deg(float orig_fov, uint32_t screen_w, uint32_t screen_h) {
    if (!__atomic_load_n(&s_ultrawide_fix_enabled, __ATOMIC_ACQUIRE)) return orig_fov;
    if (screen_w == 0u || screen_h == 0u) return orig_fov;
    if (!(orig_fov > 1.0f && orig_fov < 135.0f)) return orig_fov;
    const double kRefAspect = 16.0 / 9.0;
    double aspect = (double)screen_w / (double)screen_h;
    if (aspect <= (kRefAspect + 0.02)) return orig_fov;
    /* Hor+ conversion preserving exact 16:9 vertical FOV:
     *   tan(fov_uw / 2) = tan(fov_16_9 / 2) * (aspect / (16/9)) */
    const double kPi = 3.14159265358979323846;
    double half_rad = (double)orig_fov * (kPi / 360.0);
    double adapted  = 2.0 * atan(tan(half_rad) * (aspect / kRefAspect)) * (180.0 / kPi);
    if (adapted < 5.0)   adapted = 5.0;
    if (adapted > 135.0) adapted = 135.0;
    return (float)adapted;
}

__attribute__((visibility("default")))
float skyrecom_ui_adapt_menu3d_fov_deg(float orig_fov, uint32_t screen_w, uint32_t screen_h) {
    if (!__atomic_load_n(&s_ultrawide_fix_enabled, __ATOMIC_ACQUIRE)) return orig_fov;
    if (screen_w == 0u || screen_h == 0u) return orig_fov;
    if (!(orig_fov > 1.0f && orig_fov < 400.0f)) return orig_fov;
    const double kRefAspect = 16.0 / 9.0;
    double aspect = (double)screen_w / (double)screen_h;
    if (aspect <= (kRefAspect + 0.02)) return orig_fov;
    /* UI3DSceneManager::SetFOV (0x00895B90) builds a Vert- frustum using:
     *   half_angle = fov_deg * (pi / 180.0) * 0.15
     *   left/right = +/- tan(half_angle) * 0.75
     *   top/bottom = +/- tan(half_angle) * 0.75 * (H / W)
     * Exact Hor+ preserving identical 16:9 vertical frustum height:
     *   tan(new_fov * k) = tan(orig_fov * k) * (aspect / (16/9)) */
    const double kMenu3dRadPerDeg = (3.14159265358979323846 / 180.0) * 0.15;
    double half_rad = (double)orig_fov * kMenu3dRadPerDeg;
    double adapted  = atan(tan(half_rad) * (aspect / kRefAspect)) / kMenu3dRadPerDeg;
    if (adapted < 5.0)   adapted = 5.0;
    if (adapted > 400.0) adapted = 400.0;
    return (float)adapted;
}

static void skse_body_sub_00B17960(void) {
    int      restored_cached_fov = 0;
    uint32_t saved_this_va       = 0u;
    float    saved_orig_fov      = 0.0f;

    if (__atomic_load_n(&s_ultrawide_fix_enabled, __ATOMIC_ACQUIRE) &&
        skyrecom_memory_is_readable(0x012CF5B0u, 8u)) {
        uint32_t sw = *(const uint32_t*)guest_to_host(0x012CF5B0u);
        uint32_t sh = *(const uint32_t*)guest_to_host(0x012CF5B4u);
        SKYRECOM_CPU_CONTEXT* cpu = skyrecom_cpu_ctx();
        /* Only adapt the main Vert- camera path (this+0xC4 != 0 && customCam [esp+0x0C] == NULL).
         * Non-world cameras take the L_00B17C20 Hor+ path (scale = 0.75 * W/H) and stay untouched. */
        if (cpu && SKYRECOM_REG_ECX(cpu) != 0u &&
            skyrecom_memory_is_readable(SKYRECOM_REG_ECX(cpu) + 0xC4u, 8u) &&
            *(const uint8_t*)guest_to_host(SKYRECOM_REG_ECX(cpu) + 0xC4u) != 0u &&
            skyrecom_memory_is_writable(SKYRECOM_REG_ESP(cpu) + 0x04u, 12u) &&
            *(const uint32_t*)guest_to_host(SKYRECOM_REG_ESP(cpu) + 0x0Cu) == 0u) {
            uint32_t this_va = SKYRECOM_REG_ECX(cpu);
            float*   p_fov   = (float*)guest_to_host(SKYRECOM_REG_ESP(cpu) + 0x04u);
            uint8_t* p_force = (uint8_t*)guest_to_host(SKYRECOM_REG_ESP(cpu) + 0x08u);
            float    orig_fov = *p_fov;
            float    cached_fov = *(const float*)guest_to_host(this_va + 0xC8u);

            int already_adapted = (*p_force == 0u &&
                                   __atomic_load_n(&s_uw_last_world_cam, __ATOMIC_RELAXED) == this_va &&
                                   __atomic_load_n(&s_uw_last_world_sw,  __ATOMIC_RELAXED) == sw &&
                                   __atomic_load_n(&s_uw_last_world_sh,  __ATOMIC_RELAXED) == sh &&
                                   fabsf(cached_fov - orig_fov) < 1e-4f);
            if (!already_adapted) {
                float new_fov = skyrecom_ui_adapt_fov_deg(orig_fov, sw, sh);
                if (new_fov != orig_fov) {
                    *p_fov = new_fov;
                    /* Force frustum rebuild even if previous cached value happened to match new_fov */
                    if (*p_force == 0u) *p_force = 1u;
                    saved_this_va       = this_va;
                    saved_orig_fov      = orig_fov;
                    restored_cached_fov = 1;
                    __atomic_store_n(&s_uw_last_world_cam, this_va, __ATOMIC_RELAXED);
                    __atomic_store_n(&s_uw_last_world_sw,  sw,      __ATOMIC_RELAXED);
                    __atomic_store_n(&s_uw_last_world_sh,  sh,      __ATOMIC_RELAXED);
                    uint32_t n = __atomic_fetch_add(&s_ultrawide_fov_logs, 1u, __ATOMIC_RELAXED);
                    if (n < 12u) {
                        double aspect = (sh > 0u) ? ((double)sw / (double)sh) : 0.0;
                        fprintf(stderr, "[SKYRECOM_UW] World SetFOV %ux%u (aspect=%.3f) Hor+ %.2f->%.2f deg\n",
                                sw, sh, aspect, orig_fov, new_fov);
                    }
                }
            }
        }
    }
    if (sub_00B17960_orig) {
        skyrecom_aot_invoke_pinned((recomp_func_t)sub_00B17960_orig);
    }
    /* Restore logical un-adapted FOV in WorldSceneGraph::m_fov (+0xC8) so:
     *   1. ResetViewport (0x00B17DD2) never double-adapts an already-adapted FOV.
     *   2. Per-frame PlayerCamera::SetFOV(65.0, force=0) hits the fast early-return. */
    if (restored_cached_fov && skyrecom_memory_is_writable(saved_this_va + 0xC8u, 4u)) {
        *(float*)guest_to_host(saved_this_va + 0xC8u) = saved_orig_fov;
    }
}
SKSE_WRAP_CUSTOM_BODY(sub_00B17960)

static void skse_body_sub_00895B90(void) {
    if (__atomic_load_n(&s_ultrawide_fix_enabled, __ATOMIC_ACQUIRE) &&
        skyrecom_memory_is_readable(0x012CF5B0u, 8u)) {
        uint32_t sw = *(const uint32_t*)guest_to_host(0x012CF5B0u);
        uint32_t sh = *(const uint32_t*)guest_to_host(0x012CF5B4u);
        SKYRECOM_CPU_CONTEXT* cpu = skyrecom_cpu_ctx();
        if (cpu && skyrecom_memory_is_writable(SKYRECOM_REG_ESP(cpu) + 0x04u, 4u)) {
            float* p_fov    = (float*)guest_to_host(SKYRECOM_REG_ESP(cpu) + 0x04u);
            float  orig_fov = *p_fov;
            float  new_fov  = skyrecom_ui_adapt_menu3d_fov_deg(orig_fov, sw, sh);
            if (new_fov != orig_fov) {
                *p_fov = new_fov;
                uint32_t n = __atomic_fetch_add(&s_ultrawide_menu3d_logs, 1u, __ATOMIC_RELAXED);
                if (n < 12u) {
                    double aspect = (sh > 0u) ? ((double)sw / (double)sh) : 0.0;
                    fprintf(stderr, "[SKYRECOM_UW] Menu3D SetFOV %ux%u (aspect=%.3f) Hor+ %.2f->%.2f deg\n",
                            sw, sh, aspect, orig_fov, new_fov);
                }
            }
        }
    }
    if (sub_00895B90_orig) {
        skyrecom_aot_invoke_pinned((recomp_func_t)sub_00895B90_orig);
    }
}
SKSE_WRAP_CUSTOM_BODY(sub_00895B90)

/* Whitelist of menus whose CrossPlatformButtons safely accept SetPlatform(3):
 * - When SkyUI is active: ONLY pure-vanilla menus (SkyUI menus stay on SetPlatform(1) so SkyUI
 *   never glitches into keyboard keys, while SkyUI's buttonart.swf gets PlayStation glyphs via VFS!).
 * - When SkyUI is NOT active (pure vanilla Skyrim): ALL vanilla menus accept SetPlatform(3)! */
#define VANILLA_PS_MOVIE_RING 32
static uint32_t s_vanilla_ps_movies[VANILLA_PS_MOVIE_RING] = {0};
static uint32_t s_vanilla_ps_movie_cursor = 0u;
static volatile int s_skyui_active = 0;

__attribute__((visibility("default")))
void skyrecom_ui_set_skyui_active(int active) {
    __atomic_store_n(&s_skyui_active, active ? 1 : 0, __ATOMIC_RELEASE);
}

__attribute__((visibility("default")))
int skyrecom_ui_is_skyui_active(void) {
    return __atomic_load_n(&s_skyui_active, __ATOMIC_ACQUIRE);
}

static int skse_streq_icase(const char* a, const char* b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        unsigned char ca = (unsigned char)*a++;
        unsigned char cb = (unsigned char)*b++;
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + ('a' - 'A'));
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + ('a' - 'A'));
        if (ca != cb) return 0;
    }
    return *a == '\0' && *b == '\0';
}

static int swf_is_pure_vanilla_crossplatform(const char* name) {
    if (!name || !name[0]) return 0;
    if (skse_streq_icase(name, "StartMenu") ||
        skse_streq_icase(name, "DialogueMenu") ||
        skse_streq_icase(name, "LockpickingMenu") ||
        skse_streq_icase(name, "BookMenu") ||
        skse_streq_icase(name, "TweenMenu") ||
        skse_streq_icase(name, "SleepWaitMenu") ||
        skse_streq_icase(name, "StatsMenu") ||
        skse_streq_icase(name, "TrainingMenu") ||
        skse_streq_icase(name, "MessageBoxMenu")) {
        return 1;
    }
    /* When SkyUI is NOT installed, these 8 vanilla menus also use native CrossPlatformButtons! */
    if (__atomic_load_n(&s_skyui_active, __ATOMIC_ACQUIRE) == 0) {
        return skse_streq_icase(name, "InventoryMenu") ||
               skse_streq_icase(name, "MagicMenu") ||
               skse_streq_icase(name, "ContainerMenu") ||
               skse_streq_icase(name, "BarterMenu") ||
               skse_streq_icase(name, "GiftMenu") ||
               skse_streq_icase(name, "FavoritesMenu") ||
               skse_streq_icase(name, "CraftingMenu") ||
               skse_streq_icase(name, "MapMenu");
    }
    return 0;
}

static void register_vanilla_ps_movie(uint32_t movie_va) {
    if (movie_va == 0u) return;
    for (int i = 0; i < VANILLA_PS_MOVIE_RING; ++i) {
        if (__atomic_load_n(&s_vanilla_ps_movies[i], __ATOMIC_RELAXED) == movie_va) return;
    }
    uint32_t idx = __atomic_fetch_add(&s_vanilla_ps_movie_cursor, 1u, __ATOMIC_RELAXED) % VANILLA_PS_MOVIE_RING;
    __atomic_store_n(&s_vanilla_ps_movies[idx], movie_va, __ATOMIC_RELEASE);
}

static int is_registered_vanilla_ps_movie(uint32_t movie_va) {
    if (movie_va == 0u) return 0;
    for (int i = 0; i < VANILLA_PS_MOVIE_RING; ++i) {
        if (__atomic_load_n(&s_vanilla_ps_movies[i], __ATOMIC_ACQUIRE) == movie_va) return 1;
    }
    return 0;
}

/* Universal platform label override: replace "$Desktop" / "$DESKTOP" ("Desktop" /
 * "Área de Trabalho" / "Escritorio" / "Рабочий стол" / etc.) in Pause -> System -> Quit
 * with "Android" across ALL languages and mods, working natively with AND without SKSE. */
static uint32_t s_cached_translator_va = 0u;
static uint32_t s_cached_android_u16   = 0u;
static int      s_desktop_patch_logged = 0;

static int u16_is_desktop_key(const uint16_t* s) {
    static const char k_ref[9] = "$desktop";
    for (int i = 0; i < 8; ++i) {
        uint16_t c = s[i];
        if (c >= 'A' && c <= 'Z') c = (uint16_t)(c + ('a' - 'A'));
        if (c != (uint16_t)(unsigned char)k_ref[i]) return 0;
    }
    return s[8] == 0u;
}

static void maybe_patch_desktop_label_to_android(void) {
    SKYRECOM_CPU_CONTEXT* cpu = skyrecom_cpu_ctx();
    if (!cpu || SKYRECOM_REG_ESP(cpu) < 0x10000u) return;

    uint32_t trans_va = s_cached_translator_va;
    if (trans_va == 0u) {
        if (!skyrecom_memory_is_readable(0x01B2E9B0u, 4u)) return;
        uint32_t loader_va = *(const uint32_t*)guest_to_host(0x01B2E9B0u);
        if (loader_va < 0x00400000u || loader_va >= 0xF0000000u ||
            !skyrecom_memory_is_readable(loader_va + 0x04u, 4u)) return;
        uint32_t statebag_va = *(const uint32_t*)guest_to_host(loader_va + 0x04u);
        if (statebag_va < 0x00400000u || statebag_va >= 0xF0000000u ||
            !skyrecom_memory_is_readable(statebag_va, 4u)) return;
        uint32_t vtbl_va = *(const uint32_t*)guest_to_host(statebag_va);
        if (vtbl_va < 0x00400000u || vtbl_va >= 0xF0000000u ||
            !skyrecom_memory_is_readable(vtbl_va + 12u, 4u)) return;
        uint32_t fn_get_state_va = *(const uint32_t*)guest_to_host(vtbl_va + 12u); /* vfunc[3] GetStateAddRef */
        recomp_func_t fn_get_state = recomp_lookup(fn_get_state_va);
        if (!fn_get_state) return;

        uint32_t saved_eax = SKYRECOM_REG_EAX(cpu), saved_ecx = SKYRECOM_REG_ECX(cpu),
                 saved_edx = SKYRECOM_REG_EDX(cpu), saved_ebx = SKYRECOM_REG_EBX(cpu);
        uint32_t saved_esp = SKYRECOM_REG_ESP(cpu), saved_ebp = cpu->r_ebp,
                 saved_esi = SKYRECOM_REG_ESI(cpu), saved_edi = SKYRECOM_REG_EDI(cpu);
        uint32_t saved_fk = cpu->flag_k, saved_fa = cpu->flag_a, saved_fb = cpu->flag_b, saved_fcf = cpu->flag_cf;
        uint32_t saved_cur = cpu->cur_func;

        uint32_t scratch_esp = (saved_esp - 0x200u) & ~0xFu;
        if (skyrecom_memory_is_writable(scratch_esp - 0x40u, 0x100u)) {
            uint32_t* sp = (uint32_t*)guest_to_host(scratch_esp);
            sp[0] = 0xDEAD0000u;
            sp[1] = 0x03u; /* GFxState::State_Translator */
            SKYRECOM_REG_ECX(cpu) = statebag_va;
            SKYRECOM_REG_ESP(cpu) = scratch_esp;
            cpu->cur_func = fn_get_state_va;
            skyrecom_aot_invoke_pinned(fn_get_state);
            trans_va = SKYRECOM_REG_EAX(cpu);
        }

        SKYRECOM_REG_EAX(cpu) = saved_eax; SKYRECOM_REG_ECX(cpu) = saved_ecx;
        SKYRECOM_REG_EDX(cpu) = saved_edx; SKYRECOM_REG_EBX(cpu) = saved_ebx;
        SKYRECOM_REG_ESP(cpu) = saved_esp; cpu->r_ebp = saved_ebp;
        SKYRECOM_REG_ESI(cpu) = saved_esi; SKYRECOM_REG_EDI(cpu) = saved_edi;
        cpu->flag_k = saved_fk; cpu->flag_a = saved_fa; cpu->flag_b = saved_fb; cpu->flag_cf = saved_fcf;
        cpu->cur_func = saved_cur;

        if (trans_va < 0x00400000u || trans_va >= 0xF0000000u) return;
        s_cached_translator_va = trans_va;
    }

    if (s_cached_android_u16 == 0u) {
        recomp_func_t fn_cache_str = recomp_lookup(0x00A51800u); /* Translator_GetCachedStr(__cdecl out, in) */
        if (!fn_cache_str) return;
        uint32_t saved_eax = SKYRECOM_REG_EAX(cpu), saved_ecx = SKYRECOM_REG_ECX(cpu),
                 saved_edx = SKYRECOM_REG_EDX(cpu), saved_ebx = SKYRECOM_REG_EBX(cpu);
        uint32_t saved_esp = SKYRECOM_REG_ESP(cpu), saved_ebp = cpu->r_ebp,
                 saved_esi = SKYRECOM_REG_ESI(cpu), saved_edi = SKYRECOM_REG_EDI(cpu);
        uint32_t saved_fk = cpu->flag_k, saved_fa = cpu->flag_a, saved_fb = cpu->flag_b, saved_fcf = cpu->flag_cf;
        uint32_t saved_cur = cpu->cur_func;

        uint32_t scratch_esp = (saved_esp - 0x200u) & ~0xFu;
        uint32_t out_va      = scratch_esp + 0x40u;
        uint32_t str_va      = scratch_esp + 0x50u;
        if (skyrecom_memory_is_writable(scratch_esp - 0x40u, 0x100u)) {
            static const uint16_t k_android[8] = { 'A','n','d','r','o','i','d', 0 };
            memcpy(guest_to_host(str_va), k_android, sizeof(k_android));
            *(uint32_t*)guest_to_host(out_va) = 0u;
            uint32_t* sp = (uint32_t*)guest_to_host(scratch_esp);
            sp[0] = 0xDEAD0000u;
            sp[1] = out_va;
            sp[2] = str_va;
            SKYRECOM_REG_ESP(cpu) = scratch_esp;
            cpu->cur_func = 0x00A51800u;
            skyrecom_aot_invoke_pinned(fn_cache_str);
            s_cached_android_u16 = *(const uint32_t*)guest_to_host(out_va);
        }

        SKYRECOM_REG_EAX(cpu) = saved_eax; SKYRECOM_REG_ECX(cpu) = saved_ecx;
        SKYRECOM_REG_EDX(cpu) = saved_edx; SKYRECOM_REG_EBX(cpu) = saved_ebx;
        SKYRECOM_REG_ESP(cpu) = saved_esp; cpu->r_ebp = saved_ebp;
        SKYRECOM_REG_ESI(cpu) = saved_esi; SKYRECOM_REG_EDI(cpu) = saved_edi;
        cpu->flag_k = saved_fk; cpu->flag_a = saved_fa; cpu->flag_b = saved_fb; cpu->flag_cf = saved_fcf;
        cpu->cur_func = saved_cur;
    }

    if (s_cached_android_u16 < 0x00400000u || s_cached_android_u16 >= 0xF0000000u) return;
    /* Guest_TransHashSet at translator_va + 0x14: m_size(+0x04), m_entries(+0x18) */
    if (!skyrecom_memory_is_readable(trans_va + 0x14u, 0x1Cu)) return;
    const uint32_t* hs = (const uint32_t*)guest_to_host(trans_va + 0x14u);
    uint32_t tbl_size  = hs[1];
    uint32_t entries   = hs[6];
    if (!entries || tbl_size == 0u || tbl_size > 65536u) return;
    if (!skyrecom_memory_is_writable(entries, tbl_size * 12u)) return;

    int patched = 0;
    for (uint32_t i = 0u; i < tbl_size; ++i) {
        uint32_t* ent = (uint32_t*)guest_to_host(entries + i * 12u);
        uint32_t kva  = ent[0];
        uint32_t nva  = ent[2];
        if (nva == 0u || kva < 0x00400000u || kva >= 0xF0000000u) continue;
        if (!skyrecom_memory_is_readable(kva, 18u)) continue;
        const uint16_t* k16 = (const uint16_t*)guest_to_host(kva);
        if (u16_is_desktop_key(k16)) {
            if (ent[1] != s_cached_android_u16) {
                ent[1] = s_cached_android_u16;
                patched++;
            }
        }
    }
    if (patched > 0 && !s_desktop_patch_logged) {
        s_desktop_patch_logged = 1;
        fprintf(stderr, "[SKYRECOM:UI] Overrode %d '$Desktop' translation entry(s) -> 'Android' (translator=0x%08X)\n",
                patched, trans_va);
    }
}

static void skse_body_sub_00A60C80(void) {
    uint32_t out_movie_ptr_va = 0u;
    int track_vanilla_ps = 0;
    int check_desktop_label = 0;
    SKYRECOM_CPU_CONTEXT* cpu = skyrecom_cpu_ctx();
    if (cpu && skyrecom_memory_is_readable(SKYRECOM_REG_ESP(cpu) + 0x08u, 8u)) {
        out_movie_ptr_va = *(const uint32_t*)guest_to_host(SKYRECOM_REG_ESP(cpu) + 0x08u);
        uint32_t name_va = *(const uint32_t*)guest_to_host(SKYRECOM_REG_ESP(cpu) + 0x0Cu);
        if (name_va && skyrecom_memory_is_readable(name_va, 1u)) {
            const char* nm = (const char*)guest_to_host(name_va);
            track_vanilla_ps = swf_is_pure_vanilla_crossplatform(nm);
            if (skse_streq_icase(nm, "StartMenu") ||
                skse_streq_icase(nm, "HUDMenu") ||
                skse_streq_icase(nm, "Quest_Journal") ||
                skse_streq_icase(nm, "JournalMenu") ||
                skse_streq_icase(nm, "Journal Menu") ||
                skse_streq_icase(nm, "PauseMenu")) {
                check_desktop_label = 1;
            }
#if defined(__ANDROID__)
            if (__builtin_expect(skyrecom_vfs_get_direct_load_stage() == 2, 0)) {
                if (skse_streq_icase(nm, "LoadingMenu") || skse_streq_icase(nm, "Loading Menu")) {
                    fprintf(stderr, "[SKYRECOM:DIRECT_LOAD] '%s' opened at st=2 -> advancing to st=3\n", nm);
                    skyrecom_vfs_set_direct_load_stage(3);
                } else if (skse_streq_icase(nm, "MessageBox") || skse_streq_icase(nm, "MessageBoxMenu")) {
                    fprintf(stderr, "[SKYRECOM:DIRECT_LOAD] '%s' opened at st=2 (missing mods/DLC?) -> dismissing overlay (st=4)\n", nm);
                    skyrecom_vfs_set_direct_load_stage(4);
                }
            }
#endif
        }
    }
    if (__atomic_load_n(&s_ultrawide_fix_enabled, __ATOMIC_ACQUIRE) &&
        skyrecom_memory_is_readable(0x012CF5B0u, 8u)) {
        uint32_t sw = *(const uint32_t*)guest_to_host(0x012CF5B0u);
        uint32_t sh = *(const uint32_t*)guest_to_host(0x012CF5B4u);
        if (cpu && skyrecom_memory_is_writable(SKYRECOM_REG_ESP(cpu) + 0x10u, 4u)) {
            uint32_t* p_mode = (uint32_t*)guest_to_host(SKYRECOM_REG_ESP(cpu) + 0x10u);
            uint32_t orig_mode = *p_mode;
            uint32_t new_mode  = skyrecom_ui_adapt_scale_mode(orig_mode, sw, sh);
            if (new_mode != orig_mode) {
                *p_mode = new_mode;
                uint32_t n = __atomic_fetch_add(&s_ultrawide_log_count, 1u, __ATOMIC_RELAXED);
                if (n < 24u) {
                    const char* swf_name = "?";
                    if (skyrecom_memory_is_readable(SKYRECOM_REG_ESP(cpu) + 0x0Cu, 4u)) {
                        uint32_t name_va = *(const uint32_t*)guest_to_host(SKYRECOM_REG_ESP(cpu) + 0x0Cu);
                        if (name_va && skyrecom_memory_is_readable(name_va, 1u)) {
                            swf_name = (const char*)guest_to_host(name_va);
                        }
                    }
                    double aspect = (sh > 0u) ? ((double)sw / (double)sh) : 0.0;
                    fprintf(stderr, "[SKYRECOM_UW] LoadMovie('%s') %ux%u (aspect=%.3f) scaleMode %u->%u (SM_ShowAll)\n",
                            swf_name, sw, sh, aspect, orig_mode, new_mode);
                }
            }
        }
    }
    if (check_desktop_label) {
        maybe_patch_desktop_label_to_android();
    }
    if (sub_00A60C80_orig) {
        skyrecom_aot_invoke_pinned((recomp_func_t)sub_00A60C80_orig);
    }
    if (check_desktop_label && !s_desktop_patch_logged) {
        maybe_patch_desktop_label_to_android();
    }
    if (track_vanilla_ps && out_movie_ptr_va != 0u && skyrecom_memory_is_readable(out_movie_ptr_va, 4u)) {
        uint32_t movie_va = *(const uint32_t*)guest_to_host(out_movie_ptr_va);
        register_vanilla_ps_movie(movie_va);
    }
}
SKSE_WRAP_CUSTOM_BODY(sub_00A60C80)

/* Native Scaleform GFxMovieView::Invoke (0x009261B0) wrapper for pure-vanilla CrossPlatformButtons.
 * ONLY rewrites SetPlatform(1 -> 3) for pure-vanilla menus (StartMenu, Dialogue, Lockpicking, Tween,
 * Book, Stats, SleepWait, Training, MessageBox) — NEVER touches SkyUI menus so SkyUI stays on
 * PLATFORM_PC_GAMEPAD (1) and never glitches into keyboard prompts!
 * HUD / Journal / Tutorial / RaceMenu prompts are handled cleanly via virtual Controls/PC/Gamepad.txt. */
static uint32_t s_ps_icons_log_count = 0u;

static int is_set_platform_method(const char* m) {
    if (!m || !m[0]) return 0;
    if (strcmp(m, "_root.SetPlatform") == 0 || strcmp(m, "SetPlatform") == 0) return 1;
    size_t len = strlen(m);
    if (len >= 12u && strcmp(m + len - 12u, ".SetPlatform") == 0) return 1;
    return 0;
}

static void skse_body_sub_009261B0(void) {
    if (__builtin_expect(skyrecom_input_should_use_ps_icons() != 0, 0)) {
        SKYRECOM_CPU_CONTEXT* cpu = skyrecom_cpu_ctx();
        if (cpu && is_registered_vanilla_ps_movie(SKYRECOM_REG_ECX(cpu)) &&
            skyrecom_memory_is_readable(SKYRECOM_REG_ESP(cpu) + 0x04u, 12u)) {
            uint32_t method_va = *(const uint32_t*)guest_to_host(SKYRECOM_REG_ESP(cpu) + 0x04u);
            uint32_t args_va   = *(const uint32_t*)guest_to_host(SKYRECOM_REG_ESP(cpu) + 0x08u);
            uint32_t num_args  = *(const uint32_t*)guest_to_host(SKYRECOM_REG_ESP(cpu) + 0x0Cu);
            if (method_va != 0u && args_va != 0u && num_args >= 1u &&
                skyrecom_memory_is_readable(method_va, 11u) &&
                skyrecom_memory_is_writable(args_va, 16u)) {
                const char* method = (const char*)guest_to_host(method_va);
                if (is_set_platform_method(method)) {
                    uint8_t* arg0 = (uint8_t*)guest_to_host(args_va);
                    uint32_t vtype = *(const uint32_t*)(arg0 + 4u);
                    if ((vtype & 0x3Fu) == 3u) {
                        double* p_plat = (double*)(arg0 + 8u);
                        double orig_plat = *p_plat;
                        if (orig_plat == 1.0 || orig_plat == 2.0) {
                            *p_plat = 3.0;
                            uint32_t n = __atomic_fetch_add(&s_ps_icons_log_count, 1u, __ATOMIC_RELAXED);
                            if (n < 16u) {
                                fprintf(stderr, "[SKYRECOM_ICONS] Vanilla SetPlatform('%s') %.0f -> 3 (PlayStation)\n",
                                        method, orig_plat);
                            }
                        }
                    }
                }
            }
        }
    }
    if (sub_009261B0_orig) {
        skyrecom_aot_invoke_pinned((recomp_func_t)sub_009261B0_orig);
    }
}
SKSE_WRAP_CUSTOM_BODY(sub_009261B0)

/* Native PlayerControls::ProcessLook (0x00771D50) wrapper for Simultaneous Touchscreen Mouse Camera.
 * Feeds touchscreen mouse deltas DIRECTLY into PlayerControls::data.lookInputVec (+0x1C/+0x20)
 * while temporarily hiding BSWin32GamepadDevice* (InputDeviceManager + 0x3C = NULL) ONLY for the
 * ~200ns duration of ProcessLook. This completely bypasses DirectInput8 / ControlMap filtering
 * when bGamepadEnable == 1, executes Skyrim's exact native PC mouse formula (sub_00771BB0 L_00771CC4:
 * zero deadzone, zero speed cap, zero stick smoothing/inertia, framerate-independent on BOTH X and Y),
 * keeps all virtual/physical gamepad buttons 100% active side-by-side, NEVER opens CursorMenu
 * (zero mouse arrow on screen), and zeroes lookInputVec immediately on finger stop (zero drift). */
static int   s_touch_cam_injected_prev = 0;
/* Frame-paced conservative touch-camera reservoir (AAA mobile FPS technique):
 * Eliminates touch-polling vs game-FPS beat-frequency stutter (0x -> 2x -> 0x)
 * while conserving 100.000% of total displacement, zero overshoot, and instant stop. */
static float s_touch_res_yaw   = 0.0f;
static float s_touch_res_pitch = 0.0f;
static float s_touch_res_mdx   = 0.0f;
static float s_touch_res_mdy   = 0.0f;

static void skse_body_sub_00771D50(void) {
    float in_yaw = 0.0f, in_pitch = 0.0f;
    skyrecom_input_consume_native_touch_camera_rad(&in_yaw, &in_pitch);
    int32_t in_tdx = 0, in_tdy = 0;
    skyrecom_input_consume_touch_camera_delta(&in_tdx, &in_tdy);

    s_touch_res_yaw   += in_yaw;
    s_touch_res_pitch += in_pitch;
    s_touch_res_mdx   += (float)in_tdx;
    s_touch_res_mdy   += (float)in_tdy;

    int has_native_res = (fabsf(s_touch_res_yaw) > 1.0e-6f || fabsf(s_touch_res_pitch) > 1.0e-6f);
    int has_mouse_res  = (fabsf(s_touch_res_mdx) > 1.0e-3f || fabsf(s_touch_res_mdy) > 1.0e-3f);

    SKYRECOM_CPU_CONTEXT* cpu = skyrecom_cpu_ctx();
    uint32_t pc_va = cpu ? SKYRECOM_REG_ECX(cpu) : 0u;
    uint32_t* gp_slot_ptr = NULL;
    uint32_t  saved_gp_va = 0u;

    int menu_open = (has_native_res || has_mouse_res) ? skyrecom_input_is_cursor_menu_open() : 0;
    if (menu_open || ((has_native_res || has_mouse_res) && skyrecom_input_has_right_stick_deflection())) {
        s_touch_res_yaw = s_touch_res_pitch = 0.0f;
        s_touch_res_mdx = s_touch_res_mdy   = 0.0f;
        has_native_res = 0;
        has_mouse_res  = 0;
    }

    if (!menu_open && (has_native_res || has_mouse_res) &&
        pc_va >= 0x00400000u && pc_va < 0xF0000000u &&
        skyrecom_memory_is_writable(pc_va + 0x1Cu, 0x18u)) {
        /* Read exact frame delta time (0x01B4ADE4) without artificial clamping for Y-axis
         * cancellation so outY * raw_dt equals exact -ndpitch at every framerate (15..240 FPS). */
        float raw_dt = 1.0f / 60.0f;
        const float* p_dt = (const float*)guest_to_host_checked(0x01B4ADE4u, 4u, 0);
        if (p_dt && *p_dt > 1.0e-5f && *p_dt < 0.5f) raw_dt = *p_dt;
        float dt_filt = raw_dt;
        if (dt_filt < 0.002f) dt_filt = 0.002f;
        if (dt_filt > 0.050f) dt_filt = 0.050f;

        int   finger_down = skyrecom_input_is_touch_camera_finger_down();
        float pkt_dt      = skyrecom_input_get_touch_camera_pkt_dt_sec();
        float idle_sec    = skyrecom_input_get_touch_camera_idle_sec();

        /* Adaptive conservative drain constant (tau):
         * - Tracks actual hardware touch cadence (60Hz -> ~14ms, 120Hz -> ~8ms, 240Hz -> ~5ms)
         *   to completely bridge beat-frequency 0x/2x frames with imperceptible latency.
         * - Tightens to 4ms on fast flicks or finger lift/pause for crisp, zero-drift stops. */
        float base_tau = pkt_dt * 0.90f;
        if (base_tau < 0.005f) base_tau = 0.005f;
        if (base_tau > 0.015f) base_tau = 0.015f;

        float ndyaw = 0.0f, ndpitch = 0.0f;
        float mdx_f = 0.0f, mdy_f   = 0.0f;
        int has_native = 0;

        if (has_native_res) {
            float mag = hypotf(s_touch_res_yaw, s_touch_res_pitch);
            float tau = base_tau;
            if (!finger_down || idle_sec > 0.032f) {
                tau = 0.004f;
            } else if (mag > 0.08f) {
                /* Fast flick: ramp tau down toward 4ms for instant 1:1 turn response */
                float k = (mag - 0.08f) / 0.14f;
                if (k > 1.0f) k = 1.0f;
                tau = base_tau + (0.004f - base_tau) * k;
            }
            float alpha = 1.0f - expf(-dt_filt / tau);
            if ((!finger_down || idle_sec > 0.035f) && mag < 0.0025f) {
                alpha = 1.0f; /* Snap final micro-tail cleanly to zero on finger stop */
            }
            if (alpha < 0.30f) alpha = 0.30f;
            if (alpha > 1.00f) alpha = 1.00f;

            ndyaw   = s_touch_res_yaw   * alpha;
            ndpitch = s_touch_res_pitch * alpha;
            s_touch_res_yaw   -= ndyaw;
            s_touch_res_pitch -= ndpitch;
            if (fabsf(s_touch_res_yaw) < 1.0e-5f) {
                ndyaw += s_touch_res_yaw;
                s_touch_res_yaw = 0.0f;
            }
            if (fabsf(s_touch_res_pitch) < 1.0e-5f) {
                ndpitch += s_touch_res_pitch;
                s_touch_res_pitch = 0.0f;
            }
            has_native = (ndyaw != 0.0f || ndpitch != 0.0f);
            /* Discard any stale mouse reservoir while native mode is active */
            s_touch_res_mdx = s_touch_res_mdy = 0.0f;
        } else {
            float mag_m = hypotf(s_touch_res_mdx, s_touch_res_mdy);
            float tau = (!finger_down || idle_sec > 0.032f) ? 0.004f : base_tau;
            float alpha = 1.0f - expf(-dt_filt / tau);
            if ((!finger_down || idle_sec > 0.035f) && mag_m < 8.0f) {
                alpha = 1.0f;
            }
            if (alpha < 0.30f) alpha = 0.30f;
            if (alpha > 1.00f) alpha = 1.00f;

            mdx_f = s_touch_res_mdx * alpha;
            mdy_f = s_touch_res_mdy * alpha;
            s_touch_res_mdx -= mdx_f;
            s_touch_res_mdy -= mdy_f;
            if (fabsf(s_touch_res_mdx) < 0.25f) {
                mdx_f += s_touch_res_mdx;
                s_touch_res_mdx = 0.0f;
            }
            if (fabsf(s_touch_res_mdy) < 0.25f) {
                mdy_f += s_touch_res_mdy;
                s_touch_res_mdy = 0.0f;
            }
        }

        float x_scale = 0.02f;
        float y_scale = 0.85f;
        const float* p_xs = (const float*)guest_to_host_checked(0x0127B970u, 4u, 0);
        const float* p_ys = (const float*)guest_to_host_checked(0x0127B97Cu, 4u, 0);
        if (p_xs && *p_xs > 0.0001f && *p_xs < 10.0f) x_scale = *p_xs;
        if (p_ys && *p_ys > 0.0001f && *p_ys < 10.0f) y_scale = *p_ys;

        float look_x = 0.0f;
        float look_y = 0.0f;
        if (has_native) {
            /* Native Mobile Touch Camera (direct radians):
             * Divide out fMouseHeadingSensitivity (0x0127B964), x_scale, y_scale and exact raw_dt
             * so sub_00771BB0 outputs exact (ndyaw/raw_dt, -ndpitch/raw_dt) -> camera rotates by
             * EXACTLY (ndyaw, -ndpitch) radians regardless of Skyrim INI sensitivity or FPS,
             * while preserving bow zoom, slow-time, horse, werewolf, dragon, killmoves & InvertY! */
            float m_sens = 0.0125f;
            const float* p_ms = (const float*)guest_to_host_checked(0x0127B964u, 4u, 0);
            if (p_ms && *p_ms > 0.0001f && *p_ms < 10.0f) m_sens = *p_ms;
            float denom_x = x_scale * m_sens;
            float denom_y = y_scale * m_sens * raw_dt;
            if (denom_x > 1.0e-6f && denom_y > 1.0e-7f) {
                look_x = ndyaw / denom_x;
                look_y = -ndpitch / denom_y;
            }
        } else {
            /* Legacy Mouse Touch Camera path (conservative frame-paced reservoir):
             *   outX = (x_scale * sens / raw_dt) * lookX  -> angleX = x_scale * sens * lookX
             *   outY = (y_scale * sens)          * lookY  -> angleY = y_scale * sens * lookY * raw_dt */
            look_x = mdx_f;
            look_y = -mdy_f * (x_scale / (y_scale * raw_dt)) * 0.80f;
        }

        *(float*)guest_to_host(pc_va + 0x1Cu) = look_x;
        *(float*)guest_to_host(pc_va + 0x20u) = look_y;
        *(float*)guest_to_host(pc_va + 0x2Cu) = 0.0f;
        *(float*)guest_to_host(pc_va + 0x30u) = 0.0f;
        s_touch_cam_injected_prev = 1;

        /* Temporarily null InputDeviceManager::gamepad (+0x3C) so sub_00A68EB0 (IsGamepadEnabled)
         * takes the zero-deadzone/zero-cap branch inside sub_00771BB0 & sub_00771D50 (~200ns). */
        const uint32_t* p_idm = (const uint32_t*)guest_to_host_checked(0x01B2E724u, 4u, 0);
        uint32_t idm_va = p_idm ? *p_idm : 0u;
        if (idm_va >= 0x00400000u && idm_va < 0xF0000000u) {
            uint32_t* p_slot = (uint32_t*)guest_to_host_checked(idm_va + 0x3Cu, 4u, 1);
            if (p_slot && *p_slot != 0u) {
                saved_gp_va = *p_slot;
                *p_slot = 0u;
                gp_slot_ptr = p_slot;
            }
        }
    } else if (s_touch_cam_injected_prev) {
        /* Finger stopped: clear stale lookInputVec immediately unless right stick is actively deflected */
        if (!skyrecom_input_has_right_stick_deflection() &&
            pc_va >= 0x00400000u && pc_va < 0xF0000000u &&
            skyrecom_memory_is_writable(pc_va + 0x1Cu, 0x18u)) {
            *(float*)guest_to_host(pc_va + 0x1Cu) = 0.0f;
            *(float*)guest_to_host(pc_va + 0x20u) = 0.0f;
            *(float*)guest_to_host(pc_va + 0x2Cu) = 0.0f;
            *(float*)guest_to_host(pc_va + 0x30u) = 0.0f;
        }
        s_touch_cam_injected_prev = 0;
    }

    if (sub_00771D50_orig) {
        skyrecom_aot_invoke_pinned((recomp_func_t)sub_00771D50_orig);
    }
    if (gp_slot_ptr) {
        *gp_slot_ptr = saved_gp_va;
    }
}
SKSE_WRAP_CUSTOM_BODY(sub_00771D50)
