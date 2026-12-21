#include "skyrecom/input.h"
#include "skyrecom/memory.h"
#include "skyrecom/dispatcher.h"
#include "skyrecom/cpu_context.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static INIT_ONCE s_in_lock_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION s_in_cs;
static BOOL CALLBACK init_in_cs(PINIT_ONCE o, PVOID p, PVOID* c) {
    (void)o; (void)p; (void)c;
    InitializeCriticalSection(&s_in_cs);
    return TRUE;
}
static inline void in_lock(void) {
    InitOnceExecuteOnce(&s_in_lock_once, init_in_cs, NULL, NULL);
    EnterCriticalSection(&s_in_cs);
}
static inline void in_unlock(void) { LeaveCriticalSection(&s_in_cs); }
#else
#include <pthread.h>
#include <time.h>
static pthread_mutex_t s_in_mutex = PTHREAD_MUTEX_INITIALIZER;
static inline void in_lock(void)   { pthread_mutex_lock(&s_in_mutex); }
static inline void in_unlock(void) { pthread_mutex_unlock(&s_in_mutex); }
#endif

typedef struct {
    int      connected;
    uint32_t instance_id;
    char     name[128];
    uint16_t buttons;
    uint8_t  lt;
    uint8_t  rt;
    int16_t  lx;
    int16_t  ly;
    int16_t  rx;
    int16_t  ry;
    uint16_t rumble_left;
    uint16_t rumble_right;
    int      rumble_dirty;
    uint64_t last_active_seq;
    int      is_playstation;
    int      is_nintendo;
} phys_pad_t;

typedef struct {
    int      enabled;
    uint16_t buttons;
    uint8_t  lt;
    uint8_t  rt;
    int16_t  lx;
    int16_t  ly;
    int16_t  rx;
    int16_t  ry;
} virt_pad_t;

static phys_pad_t s_phys[SKYRECOM_MAX_GAMEPADS];
static virt_pad_t s_virt;
static skyrecom_gamepad_config_t s_cfg;
static uint32_t s_packet_num[SKYRECOM_MAX_GAMEPADS];
static int s_initialized = 0;
static uint32_t s_input_session_gen = 0u;
static uint64_t s_activity_seq = 0u;
/* Preferred primary physical controller & icon mode (preserved across skyrecom_input_init()) */
static char s_preferred_name[128] = {0};
static int  s_preferred_lock_always = 0;
static int  s_button_icons_mode = SKYRECOM_BUTTON_ICONS_AUTO;
static int  s_initial_icon_hint = SKYRECOM_ICON_THEME_XBOX;
static volatile int s_resolved_icon_theme = SKYRECOM_ICON_THEME_XBOX;

static int str_contains_icase(const char* hay, const char* needle) {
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

static int str_equals_icase(const char* a, const char* b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++; b++;
    }
    return *a == '\0' && *b == '\0';
}

static int detect_nintendo_name(const char* name) {
    if (!name || !name[0]) return 0;
    return str_contains_icase(name, "nintendo") ||
           str_contains_icase(name, "switch") ||
           str_contains_icase(name, "joy-con") ||
           str_contains_icase(name, "pro controller");
}

static int detect_ps_name(const char* name) {
    if (!name || !name[0]) return 0;
    if (str_contains_icase(name, "xbox") || str_contains_icase(name, "microsoft") ||
        detect_nintendo_name(name)) {
        return 0;
    }
    return str_contains_icase(name, "dualshock") ||
           str_contains_icase(name, "dualsense") ||
           str_contains_icase(name, "wireless controller") ||
           str_contains_icase(name, "wireless black") ||
           str_contains_icase(name, "playstation") ||
           str_contains_icase(name, "ps4") ||
           str_contains_icase(name, "ps5") ||
           str_contains_icase(name, "ps3") ||
           str_contains_icase(name, "sony");
}

/* Selects which connected physical controller slot drives XInput User 0 (Skyrim's active pad). */
static int select_primary_phys_slot_locked(void) {
    /* 1. Exact or substring match against user-selected preferred physical controller */
    if (s_preferred_name[0] != '\0') {
        for (int i = 0; i < SKYRECOM_MAX_GAMEPADS; ++i) {
            if (s_phys[i].connected && str_equals_icase(s_phys[i].name, s_preferred_name)) {
                return i;
            }
        }
        for (int i = 0; i < SKYRECOM_MAX_GAMEPADS; ++i) {
            if (s_phys[i].connected &&
                (str_contains_icase(s_phys[i].name, s_preferred_name) ||
                 str_contains_icase(s_preferred_name, s_phys[i].name))) {
                return i;
            }
        }
    }
    /* 2. Auto-select: pick the most recently active connected physical controller (or first connected) */
    int best = -1;
    uint64_t best_seq = 0u;
    for (int i = 0; i < SKYRECOM_MAX_GAMEPADS; ++i) {
        if (!s_phys[i].connected) continue;
        if (best < 0 || s_phys[i].last_active_seq > best_seq) {
            best = i;
            best_seq = s_phys[i].last_active_seq;
        }
    }
    return best;
}

static void refresh_resolved_button_icons_locked(void) {
    int theme = SKYRECOM_ICON_THEME_XBOX;
    if (s_button_icons_mode == SKYRECOM_BUTTON_ICONS_PLAYSTATION) {
        theme = SKYRECOM_ICON_THEME_PLAYSTATION;
    } else if (s_button_icons_mode == SKYRECOM_BUTTON_ICONS_NINTENDO) {
        theme = SKYRECOM_ICON_THEME_NINTENDO;
    } else if (s_button_icons_mode == SKYRECOM_BUTTON_ICONS_XBOX_CUSTOM) {
        theme = SKYRECOM_ICON_THEME_XBOX_CUSTOM;
    } else if (s_button_icons_mode == SKYRECOM_BUTTON_ICONS_XBOX) {
        theme = SKYRECOM_ICON_THEME_XBOX; /* Stock game Xbox icons (no VFS override) */
    } else {
        int pslot = select_primary_phys_slot_locked();
        if (pslot >= 0) {
            if (s_phys[pslot].is_playstation) theme = SKYRECOM_ICON_THEME_PLAYSTATION;
            else if (s_phys[pslot].is_nintendo) theme = SKYRECOM_ICON_THEME_NINTENDO;
            else theme = SKYRECOM_ICON_THEME_XBOX; /* Xbox & Generic default to stock Xbox icons */
        } else {
            theme = s_initial_icon_hint;
        }
    }
    __atomic_store_n(&s_resolved_icon_theme, theme, __ATOMIC_RELEASE);
}

static const char* k_elem_names[SKYRECOM_VPAD_ELEM_COUNT] = {
    "LSTICK", "RSTICK", "DPAD",
    "BTN_A", "BTN_B", "BTN_X", "BTN_Y",
    "BTN_LB", "BTN_RB", "BTN_LT", "BTN_RT",
    "BTN_LS", "BTN_RS", "BTN_START", "BTN_BACK",
    "BTN_CONSOLE"
};

const char* skyrecom_vpad_elem_name(int elem_id) {
    if (elem_id < 0 || elem_id >= SKYRECOM_VPAD_ELEM_COUNT) return "UNKNOWN";
    return k_elem_names[elem_id];
}

static float clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static int16_t clamp_i16(int32_t v) {
    if (v > 32767) return 32767;
    if (v < -32768) return -32768;
    return (int16_t)v;
}

static void apply_radial_deadzone(int16_t raw_x, int16_t raw_y, float dz, float sens,
                                  int16_t* out_x, int16_t* out_y) {
    float fx = (float)raw_x / 32767.0f;
    float fy = (float)raw_y / 32767.0f;
    if (fx < -1.0f) fx = -1.0f;
    if (fy < -1.0f) fy = -1.0f;
    float mag = sqrtf(fx * fx + fy * fy);
    dz = clampf(dz, 0.0f, 0.75f);
    if (mag <= dz || mag < 1e-5f) {
        *out_x = 0;
        *out_y = 0;
        return;
    }
    float scaled = (mag - dz) / (1.0f - dz);
    if (scaled > 1.0f) scaled = 1.0f;
    scaled *= clampf(sens, 0.25f, 3.0f);
    if (scaled > 1.0f) scaled = 1.0f;
    float nx = (fx / mag) * scaled;
    float ny = (fy / mag) * scaled;
    *out_x = clamp_i16((int32_t)(nx * 32767.0f));
    *out_y = clamp_i16((int32_t)(ny * 32767.0f));
}

static uint8_t apply_trigger_deadzone(uint8_t raw_t, float dz) {
    float f = (float)raw_t / 255.0f;
    dz = clampf(dz, 0.0f, 0.6f);
    if (f <= dz) return 0u;
    float s = (f - dz) / (1.0f - dz);
    if (s > 1.0f) s = 1.0f;
    return (uint8_t)(s * 255.0f + 0.5f);
}

void skyrecom_gamepad_config_defaults(skyrecom_gamepad_config_t* cfg) {
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->virtual_enabled       = 1;
    cfg->auto_hide_on_physical = 1;
    cfg->global_opacity        = 1.00f;
    cfg->global_scale          = 1.00f;
    cfg->left_deadzone         = 0.20f;
    cfg->right_deadzone        = 0.22f;
    cfg->trigger_deadzone      = 0.10f;
    cfg->look_sensitivity      = 1.00f;

    /* Normalized landscape ergonomic Xbox layout (larger default buttons, Console below top bar) */
    const struct { float x, y, sc, op; int vis; } defs[SKYRECOM_VPAD_ELEM_COUNT] = {
        /* LSTICK    */ { 0.14f, 0.68f, 1.00f, 1.0f, 1 },
        /* RSTICK    */ { 0.71f, 0.73f, 1.00f, 1.0f, 1 },
        /* DPAD      */ { 0.31f, 0.80f, 0.95f, 1.0f, 1 },
        /* BTN_A     */ { 0.87f, 0.80f, 1.00f, 1.0f, 1 },
        /* BTN_B     */ { 0.94f, 0.64f, 1.00f, 1.0f, 1 },
        /* BTN_X     */ { 0.80f, 0.64f, 1.00f, 1.0f, 1 },
        /* BTN_Y     */ { 0.87f, 0.48f, 1.00f, 1.0f, 1 },
        /* BTN_LB    */ { 0.14f, 0.31f, 1.00f, 1.0f, 1 },
        /* BTN_RB    */ { 0.89f, 0.31f, 1.00f, 1.0f, 1 },
        /* BTN_LT    */ { 0.14f, 0.13f, 1.00f, 1.0f, 1 },
        /* BTN_RT    */ { 0.89f, 0.13f, 1.00f, 1.0f, 1 },
        /* BTN_LS    */ { 0.23f, 0.45f, 0.88f, 0.95f, 1 },
        /* BTN_RS    */ { 0.77f, 0.45f, 0.88f, 0.95f, 1 },
        /* BTN_START   */ { 0.57f, 0.14f, 0.90f, 0.95f, 1 },
        /* BTN_BACK    */ { 0.43f, 0.14f, 0.90f, 0.95f, 1 },
        /* BTN_CONSOLE */ { 0.048f, 0.220f, 0.78f, 0.88f, 1 },
    };
    for (int i = 0; i < SKYRECOM_VPAD_ELEM_COUNT; ++i) {
        cfg->elems[i].x       = defs[i].x;
        cfg->elems[i].y       = defs[i].y;
        cfg->elems[i].scale   = defs[i].sc;
        cfg->elems[i].opacity = defs[i].op;
        cfg->elems[i].visible = defs[i].vis;
    }
}

static void di8_reset_state_locked(void);

static void clear_phys_transient_state_locked(void) {
    for (int i = 0; i < SKYRECOM_MAX_GAMEPADS; ++i) {
        s_phys[i].buttons = 0u;
        s_phys[i].lt = 0u;
        s_phys[i].rt = 0u;
        s_phys[i].lx = 0;
        s_phys[i].ly = 0;
        s_phys[i].rx = 0;
        s_phys[i].ry = 0;
        s_phys[i].rumble_left = 0u;
        s_phys[i].rumble_right = 0u;
        s_phys[i].rumble_dirty = 0;
    }
}

void skyrecom_input_init(void) {
    in_lock();
    /* CRITICAL: NEVER wipe s_phys[].connected/instance_id/name here!
     * Android InputManager connects already-attached physical controllers on UI thread
     * before the game engine thread runs skyrecom_input_init(). Only reset transient
     * button/axis/rumble state so frame-0 gameplay sees every connected controller. */
    clear_phys_transient_state_locked();
    memset(&s_virt, 0, sizeof(s_virt));
    memset(s_packet_num, 0, sizeof(s_packet_num));
    skyrecom_gamepad_config_defaults(&s_cfg);
    s_virt.enabled = s_cfg.virtual_enabled;
    di8_reset_state_locked();
    s_initialized = 1;
    s_input_session_gen++;
    s_packet_num[0]++;
    refresh_resolved_button_icons_locked();
    in_unlock();
}

void skyrecom_input_shutdown(void) {
    in_lock();
    /* Preserve physical controller registrations across engine restarts/exits back to
     * Launcher; only clear transient pressed states, virtual pad, and DirectInput8. */
    clear_phys_transient_state_locked();
    memset(&s_virt, 0, sizeof(s_virt));
    di8_reset_state_locked();
    s_initialized = 0;
    in_unlock();
}

static void ensure_init_locked(void) {
    if (!s_initialized) {
        clear_phys_transient_state_locked();
        memset(&s_virt, 0, sizeof(s_virt));
        memset(s_packet_num, 0, sizeof(s_packet_num));
        skyrecom_gamepad_config_defaults(&s_cfg);
        s_virt.enabled = s_cfg.virtual_enabled;
        s_initialized = 1;
    }
}

static int find_or_autoconnect_phys_slot_locked(uint32_t instance_id) {
    for (int i = 0; i < SKYRECOM_MAX_GAMEPADS; ++i) {
        if (s_phys[i].connected && s_phys[i].instance_id == instance_id) {
            return i;
        }
    }
    if (instance_id == 0u) return -1;
    for (int i = 0; i < SKYRECOM_MAX_GAMEPADS; ++i) {
        if (!s_phys[i].connected) {
            memset(&s_phys[i], 0, sizeof(s_phys[i]));
            s_phys[i].connected = 1;
            s_phys[i].instance_id = instance_id;
            snprintf(s_phys[i].name, sizeof(s_phys[i].name), "Android Gamepad");
            s_packet_num[i]++;
            s_packet_num[0]++;
            refresh_resolved_button_icons_locked();
            return i;
        }
    }
    return -1;
}

int skyrecom_input_physical_connect(uint32_t instance_id, const char* name) {
    in_lock();
    ensure_init_locked();
    for (int i = 0; i < SKYRECOM_MAX_GAMEPADS; ++i) {
        if (s_phys[i].connected && s_phys[i].instance_id == instance_id) {
            if (name && name[0]) {
                snprintf(s_phys[i].name, sizeof(s_phys[i].name), "%s", name);
                s_phys[i].is_playstation = detect_ps_name(s_phys[i].name);
                s_phys[i].is_nintendo = detect_nintendo_name(s_phys[i].name);
                refresh_resolved_button_icons_locked();
            }
            in_unlock();
            return i;
        }
    }
    int slot = -1;
    for (int i = 0; i < SKYRECOM_MAX_GAMEPADS; ++i) {
        if (!s_phys[i].connected) {
            slot = i;
            break;
        }
    }
    if (slot >= 0) {
        memset(&s_phys[slot], 0, sizeof(s_phys[slot]));
        s_phys[slot].connected = 1;
        s_phys[slot].instance_id = instance_id;
        snprintf(s_phys[slot].name, sizeof(s_phys[slot].name), "%s", name ? name : "Android Gamepad");
        s_phys[slot].is_playstation = detect_ps_name(s_phys[slot].name);
        s_phys[slot].is_nintendo = detect_nintendo_name(s_phys[slot].name);
        s_packet_num[slot]++;
        s_packet_num[0]++;
        refresh_resolved_button_icons_locked();
    }
    in_unlock();
    return slot;
}

void skyrecom_input_physical_set_is_playstation(uint32_t instance_id, int is_ps) {
    in_lock();
    ensure_init_locked();
    for (int i = 0; i < SKYRECOM_MAX_GAMEPADS; ++i) {
        if (s_phys[i].connected && s_phys[i].instance_id == instance_id) {
            s_phys[i].is_playstation = is_ps ? 1 : 0;
            refresh_resolved_button_icons_locked();
            break;
        }
    }
    in_unlock();
}

void skyrecom_input_physical_set_is_nintendo(uint32_t instance_id, int is_nintendo) {
    in_lock();
    ensure_init_locked();
    for (int i = 0; i < SKYRECOM_MAX_GAMEPADS; ++i) {
        if (s_phys[i].connected && s_phys[i].instance_id == instance_id) {
            s_phys[i].is_nintendo = is_nintendo ? 1 : 0;
            refresh_resolved_button_icons_locked();
            break;
        }
    }
    in_unlock();
}

void skyrecom_input_physical_disconnect(uint32_t instance_id) {
    in_lock();
    ensure_init_locked();
    for (int i = 0; i < SKYRECOM_MAX_GAMEPADS; ++i) {
        if (s_phys[i].connected && s_phys[i].instance_id == instance_id) {
            memset(&s_phys[i], 0, sizeof(s_phys[i]));
            s_phys[i].rumble_dirty = 1;
            s_packet_num[i]++;
            refresh_resolved_button_icons_locked();
            break;
        }
    }
    in_unlock();
}

static const uint32_t k_default_phys_btn_map[SKYRECOM_PHYS_BTN_COUNT] = {
    SKYRECOM_XINPUT_GAMEPAD_A,              /* 0: South (Xbox A / PS Cross / Switch B) */
    SKYRECOM_XINPUT_GAMEPAD_B,              /* 1: East  (Xbox B / PS Circle / Switch A) */
    SKYRECOM_XINPUT_GAMEPAD_X,              /* 2: West  (Xbox X / PS Square / Switch Y) */
    SKYRECOM_XINPUT_GAMEPAD_Y,              /* 3: North (Xbox Y / PS Triangle / Switch X) */
    SKYRECOM_XINPUT_GAMEPAD_BACK,           /* 4: Back / Share / Minus */
    SKYRECOM_XINPUT_GAMEPAD_START,          /* 5: Start / Options / Plus */
    SKYRECOM_XINPUT_GAMEPAD_LEFT_THUMB,     /* 6: L3 */
    SKYRECOM_XINPUT_GAMEPAD_RIGHT_THUMB,    /* 7: R3 */
    SKYRECOM_XINPUT_GAMEPAD_LEFT_SHOULDER,  /* 8: LB / L1 */
    SKYRECOM_XINPUT_GAMEPAD_RIGHT_SHOULDER, /* 9: RB / R1 */
    SKYRECOM_XINPUT_GAMEPAD_DPAD_UP,        /* 10: D-Pad Up */
    SKYRECOM_XINPUT_GAMEPAD_DPAD_DOWN,      /* 11: D-Pad Down */
    SKYRECOM_XINPUT_GAMEPAD_DPAD_LEFT,      /* 12: D-Pad Left */
    SKYRECOM_XINPUT_GAMEPAD_DPAD_RIGHT,     /* 13: D-Pad Right */
    SKYRECOM_XINPUT_VIRTUAL_LT,             /* 14: LT digital */
    SKYRECOM_XINPUT_VIRTUAL_RT              /* 15: RT digital */
};
static uint32_t     s_phys_btn_map[SKYRECOM_PHYS_BTN_COUNT];
static int          s_phys_btn_map_init = 0;
static volatile int     s_touch_mouse_active = 0;
static volatile int32_t s_touch_cam_dx = 0;
static volatile int32_t s_touch_cam_dy = 0;
static volatile int32_t s_native_cam_dyaw_urad   = 0;
static volatile int32_t s_native_cam_dpitch_urad = 0;
static volatile int     s_touch_cam_finger_down  = 0;
static volatile uint64_t s_touch_cam_last_pkt_ns = 0ULL;
static volatile uint32_t s_touch_cam_pkt_dt_us   = 8333u; /* adaptive touch poll cadence EMA (~120Hz initial) */
static volatile int     s_mouse_look_active = 0;

static inline uint64_t input_monotonic_ns(void) {
#if defined(_WIN32)
    return (uint64_t)GetTickCount64() * 1000000ULL;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
#endif
}

static inline void touch_cam_record_packet_timing(void) {
    uint64_t now = input_monotonic_ns();
    uint64_t prev = __atomic_exchange_n(&s_touch_cam_last_pkt_ns, now, __ATOMIC_ACQ_REL);
    if (prev > 0ULL && now > prev) {
        uint64_t dt_us = (now - prev) / 1000ULL;
        /* Ignore pauses (> 45ms) and same-burst sub-1ms duplicates when estimating hardware poll rate */
        if (dt_us >= 1500ULL && dt_us <= 45000ULL) {
            uint32_t cur = __atomic_load_n(&s_touch_cam_pkt_dt_us, __ATOMIC_RELAXED);
            uint32_t next = (cur * 7u + (uint32_t)dt_us) / 8u;
            __atomic_store_n(&s_touch_cam_pkt_dt_us, next, __ATOMIC_RELAXED);
        }
    }
}

static void ensure_phys_map_locked(void) {
    if (!s_phys_btn_map_init) {
        memcpy(s_phys_btn_map, k_default_phys_btn_map, sizeof(s_phys_btn_map));
        s_phys_btn_map_init = 1;
    }
}

static void sync_guest_gamepad_enable(int enabled) {
    if (g_mem_base == 0) return;
    /* TESV.exe 1.9.32.0 verified address (sub_00A6B370 / sub_00A68ED0): bGamepadEnable.
     * IMPORTANT: NEVER manually overwrite BSWin32GamepadDevice::userIndex (+0x28) from -1 to 0!
     * Leaving userIndex == -1 lets BSWin32GamepadDevice::Poll (0x00A6B370) call Reacquire (0x00A6B5B0),
     * which sets userIndex=0, connected(+0x2C)=1, AND dispatches DeviceConnect(1) (0x00A69BC0) so
     * Scaleform menus & ControlMap cleanly switch back from keyboard/mouse to Xbox gamepad mode! */
    uint8_t* p_gp = (uint8_t*)guest_to_host_checked(0x012C3650u, 1u, 1);
    if (p_gp) *p_gp = enabled ? 1u : 0u;
}

static void exit_touch_mouse_mode_unlocked(void) {
    if (__atomic_exchange_n(&s_touch_mouse_active, 0, __ATOMIC_ACQ_REL) != 0) {
        sync_guest_gamepad_enable(1);
    }
}

void skyrecom_input_reset_phys_button_map(void) {
    in_lock();
    memcpy(s_phys_btn_map, k_default_phys_btn_map, sizeof(s_phys_btn_map));
    s_phys_btn_map_init = 1;
    in_unlock();
}

void skyrecom_input_set_phys_button_map(const uint32_t map[SKYRECOM_PHYS_BTN_COUNT]) {
    if (!map) { skyrecom_input_reset_phys_button_map(); return; }
    in_lock();
    for (int i = 0; i < SKYRECOM_PHYS_BTN_COUNT; ++i) {
        uint32_t v = map[i];
        if (v == 0u || (v & 0xF3FFu) != 0u || v == SKYRECOM_XINPUT_VIRTUAL_LT || v == SKYRECOM_XINPUT_VIRTUAL_RT) {
            s_phys_btn_map[i] = v;
        } else {
            s_phys_btn_map[i] = k_default_phys_btn_map[i];
        }
    }
    s_phys_btn_map_init = 1;
    in_unlock();
}

void skyrecom_input_set_preferred_physical(const char* name_or_key, int lock_always) {
    in_lock();
    if (name_or_key && name_or_key[0]) {
        snprintf(s_preferred_name, sizeof(s_preferred_name), "%s", name_or_key);
        s_preferred_lock_always = lock_always ? 1 : 0;
    } else {
        s_preferred_name[0] = '\0';
        s_preferred_lock_always = 0;
    }
    s_packet_num[0]++;
    refresh_resolved_button_icons_locked();
    in_unlock();
}

void skyrecom_input_set_button_icons_mode(int mode) {
    if (mode != SKYRECOM_BUTTON_ICONS_XBOX &&
        mode != SKYRECOM_BUTTON_ICONS_PLAYSTATION &&
        mode != SKYRECOM_BUTTON_ICONS_NINTENDO &&
        mode != SKYRECOM_BUTTON_ICONS_XBOX_CUSTOM) {
        mode = SKYRECOM_BUTTON_ICONS_AUTO;
    }
    in_lock();
    s_button_icons_mode = mode;
    refresh_resolved_button_icons_locked();
    in_unlock();
}

void skyrecom_input_set_initial_ps_hint(int is_ps) {
    skyrecom_input_set_initial_icon_hint(is_ps ? SKYRECOM_ICON_THEME_PLAYSTATION : SKYRECOM_ICON_THEME_XBOX);
}

void skyrecom_input_set_initial_icon_hint(int theme) {
    if (theme != SKYRECOM_ICON_THEME_PLAYSTATION &&
        theme != SKYRECOM_ICON_THEME_NINTENDO &&
        theme != SKYRECOM_ICON_THEME_XBOX_CUSTOM) {
        theme = SKYRECOM_ICON_THEME_XBOX;
    }
    in_lock();
    s_initial_icon_hint = theme;
    refresh_resolved_button_icons_locked();
    in_unlock();
}

int skyrecom_input_get_button_icons_mode(void) {
    in_lock();
    int m = s_button_icons_mode;
    in_unlock();
    return m;
}

int skyrecom_input_get_resolved_icon_theme(void) {
    return __atomic_load_n(&s_resolved_icon_theme, __ATOMIC_ACQUIRE);
}

/* Unified Xbox Controller Recognition: Skyrim ALWAYS sees an Xbox controller (SetPlatform=1,
 * standard 360_*.png.dds & SkyUI frames 271..281), while VFS injects custom virtual-gamepad-inspired
 * Xbox / PlayStation / Nintendo button art for the selected theme! */
int skyrecom_input_should_use_ps_icons(void) {
    return 0;
}

/* ============================================================================
 * SKSE MCM Input.StartRemapMode Capture & Key Disable Table
 * ============================================================================ */
static volatile int        s_remap_active = 0;
static skyrecom_remap_cb_t s_remap_cb     = NULL;
static void*               s_remap_ud     = NULL;
static uint8_t             s_disabled_dx_keys[288];

static uint32_t xinput_mask_to_dx_scancode(uint16_t mask) {
    if (mask & SKYRECOM_XINPUT_GAMEPAD_DPAD_UP)        return 266u;
    if (mask & SKYRECOM_XINPUT_GAMEPAD_DPAD_DOWN)      return 267u;
    if (mask & SKYRECOM_XINPUT_GAMEPAD_DPAD_LEFT)      return 268u;
    if (mask & SKYRECOM_XINPUT_GAMEPAD_DPAD_RIGHT)     return 269u;
    if (mask & SKYRECOM_XINPUT_GAMEPAD_START)          return 270u;
    if (mask & SKYRECOM_XINPUT_GAMEPAD_BACK)           return 271u;
    if (mask & SKYRECOM_XINPUT_GAMEPAD_LEFT_THUMB)     return 272u;
    if (mask & SKYRECOM_XINPUT_GAMEPAD_RIGHT_THUMB)    return 273u;
    if (mask & SKYRECOM_XINPUT_GAMEPAD_LEFT_SHOULDER)  return 274u;
    if (mask & SKYRECOM_XINPUT_GAMEPAD_RIGHT_SHOULDER) return 275u;
    if (mask & SKYRECOM_XINPUT_GAMEPAD_A)              return 276u;
    if (mask & SKYRECOM_XINPUT_GAMEPAD_B)              return 277u;
    if (mask & SKYRECOM_XINPUT_GAMEPAD_X)              return 278u;
    if (mask & SKYRECOM_XINPUT_GAMEPAD_Y)              return 279u;
    return 0u;
}

static int maybe_fire_remap_capture(uint32_t dx_scancode) {
    if (__builtin_expect(!__atomic_load_n(&s_remap_active, __ATOMIC_ACQUIRE), 1)) return 0;
    if (dx_scancode == 0u || dx_scancode >= 288u) return 0;
    skyrecom_remap_cb_t cb = NULL;
    void* ud = NULL;
    in_lock();
    if (s_remap_active) {
        cb = s_remap_cb;
        ud = s_remap_ud;
        s_remap_cb = NULL;
        s_remap_ud = NULL;
        __atomic_store_n(&s_remap_active, 0, __ATOMIC_RELEASE);
    }
    in_unlock();
    if (cb) {
        fprintf(stderr, "[SKYRECOM:SKSE:REMAP] Captured input -> DX ScanCode=%u\n", dx_scancode);
        cb(dx_scancode, ud);
        return 1;
    }
    return 0;
}

__attribute__((visibility("default")))
void skyrecom_input_start_remap_mode(skyrecom_remap_cb_t cb, void* userdata) {
    in_lock();
    s_remap_cb = cb;
    s_remap_ud = userdata;
    __atomic_store_n(&s_remap_active, (cb != NULL) ? 1 : 0, __ATOMIC_RELEASE);
    in_unlock();
    if (cb) {
        fprintf(stderr, "[SKYRECOM:SKSE:REMAP] StartRemapMode armed (SDL3 physical + virtual overlay + keyboard)\n");
    }
}

__attribute__((visibility("default")))
void skyrecom_input_cancel_remap_mode(void) {
    in_lock();
    s_remap_cb = NULL;
    s_remap_ud = NULL;
    __atomic_store_n(&s_remap_active, 0, __ATOMIC_RELEASE);
    in_unlock();
}

__attribute__((visibility("default")))
int skyrecom_input_is_remap_mode_active(void) {
    return __atomic_load_n(&s_remap_active, __ATOMIC_ACQUIRE);
}

__attribute__((visibility("default")))
void skyrecom_input_set_key_disabled(uint32_t dx_key, int disabled) {
    if (dx_key < 288u) {
        __atomic_store_n(&s_disabled_dx_keys[dx_key], disabled ? 1u : 0u, __ATOMIC_RELEASE);
    }
}

__attribute__((visibility("default")))
int skyrecom_input_is_key_disabled(uint32_t dx_key) {
    if (dx_key >= 288u) return 0;
    return __atomic_load_n(&s_disabled_dx_keys[dx_key], __ATOMIC_ACQUIRE) != 0u ? 1 : 0;
}

void skyrecom_input_physical_set_button(uint32_t instance_id, uint16_t xinput_mask, int pressed) {
    if (pressed && xinput_mask != 0u) {
        exit_touch_mouse_mode_unlocked();
        uint32_t dx = xinput_mask_to_dx_scancode(xinput_mask);
        if (dx && maybe_fire_remap_capture(dx)) return;
    }
    in_lock();
    ensure_init_locked();
    int i = find_or_autoconnect_phys_slot_locked(instance_id);
    if (i >= 0) {
        uint16_t prev = s_phys[i].buttons;
        if (pressed) {
            s_phys[i].buttons |= xinput_mask;
            if (xinput_mask != 0u) {
                s_phys[i].last_active_seq = ++s_activity_seq;
                refresh_resolved_button_icons_locked();
            }
        } else {
            s_phys[i].buttons &= (uint16_t)(~xinput_mask);
        }
        if (s_phys[i].buttons != prev) {
            s_packet_num[i]++;
            s_packet_num[0]++;
        }
    }
    in_unlock();
}

void skyrecom_input_physical_set_logical_button(uint32_t instance_id, int logical_btn, int pressed) {
    if (logical_btn < 0 || logical_btn >= SKYRECOM_PHYS_BTN_COUNT) return;
    in_lock();
    ensure_init_locked();
    ensure_phys_map_locked();
    uint32_t target = s_phys_btn_map[logical_btn];
    if (target == SKYRECOM_XINPUT_VIRTUAL_LT || target == SKYRECOM_XINPUT_VIRTUAL_RT) {
        if (pressed && __atomic_load_n(&s_remap_active, __ATOMIC_ACQUIRE)) {
            in_unlock();
            maybe_fire_remap_capture(target == SKYRECOM_XINPUT_VIRTUAL_LT ? 280u : 281u);
            return;
        }
        int i = find_or_autoconnect_phys_slot_locked(instance_id);
        if (i >= 0) {
            if (target == SKYRECOM_XINPUT_VIRTUAL_LT) s_phys[i].lt = pressed ? 255u : 0u;
            else                                      s_phys[i].rt = pressed ? 255u : 0u;
            if (pressed) s_phys[i].last_active_seq = ++s_activity_seq;
            s_packet_num[i]++;
            s_packet_num[0]++;
        }
        in_unlock();
        if (pressed) exit_touch_mouse_mode_unlocked();
        return;
    }
    uint16_t mask = (uint16_t)(target & 0xFFFFu);
    in_unlock();
    if (mask != 0u) {
        skyrecom_input_physical_set_button(instance_id, mask, pressed);
    }
}

void skyrecom_input_physical_set_axis(uint32_t instance_id, skyrecom_gamepad_axis_t axis, int16_t raw_sdl_value) {
    int is_active = (axis == SKYRECOM_AXIS_LT || axis == SKYRECOM_AXIS_RT)
        ? (raw_sdl_value > 8000)
        : (raw_sdl_value > 14000 || raw_sdl_value < -14000);
    if (is_active) {
        exit_touch_mouse_mode_unlocked();
    }
    in_lock();
    ensure_init_locked();
    int i = find_or_autoconnect_phys_slot_locked(instance_id);
    if (i >= 0) {
        /* Invert SDL Y-axis (-32768=Up, +32767=Down) -> XInput (+32767=Up, -32768=Down) */
        int32_t inv_y = (raw_sdl_value == -32768) ? 32767 : -(int32_t)raw_sdl_value;
        uint8_t trig = (raw_sdl_value <= 0) ? 0u : (uint8_t)(((uint32_t)raw_sdl_value * 255u) / 32767u);
        switch (axis) {
            case SKYRECOM_AXIS_LX: s_phys[i].lx = raw_sdl_value; break;
            case SKYRECOM_AXIS_LY: s_phys[i].ly = clamp_i16(inv_y); break;
            case SKYRECOM_AXIS_RX: s_phys[i].rx = raw_sdl_value; break;
            case SKYRECOM_AXIS_RY: s_phys[i].ry = clamp_i16(inv_y); break;
            case SKYRECOM_AXIS_LT: {
                uint8_t prev_lt = s_phys[i].lt;
                s_phys[i].lt = trig;
                if (prev_lt <= 80u && trig > 80u && __atomic_load_n(&s_remap_active, __ATOMIC_ACQUIRE)) {
                    in_unlock();
                    maybe_fire_remap_capture(280u);
                    return;
                }
                break;
            }
            case SKYRECOM_AXIS_RT: {
                uint8_t prev_rt = s_phys[i].rt;
                s_phys[i].rt = trig;
                if (prev_rt <= 80u && trig > 80u && __atomic_load_n(&s_remap_active, __ATOMIC_ACQUIRE)) {
                    in_unlock();
                    maybe_fire_remap_capture(281u);
                    return;
                }
                break;
            }
        }
        if (is_active) s_phys[i].last_active_seq = ++s_activity_seq;
        s_packet_num[i]++;
        s_packet_num[0]++;
    }
    in_unlock();
}

/* Raw HID joysticks (e.g. DualShock 4 BT fallback) report triggers in signed [-32768 .. +32767] */
void skyrecom_input_physical_set_trigger_signed(uint32_t instance_id, int is_rt, int16_t raw_sdl_value) {
    int32_t norm = ((int32_t)raw_sdl_value + 32768) / 2; /* 0 .. 32767 */
    if (norm < 0) norm = 0;
    if (norm > 32767) norm = 32767;
    skyrecom_input_physical_set_axis(instance_id, is_rt ? SKYRECOM_AXIS_RT : SKYRECOM_AXIS_LT, (int16_t)norm);
}

int skyrecom_input_has_physical_gamepad(void) {
    in_lock();
    ensure_init_locked();
    int any = 0;
    for (int i = 0; i < SKYRECOM_MAX_GAMEPADS; ++i) {
        if (s_phys[i].connected) { any = 1; break; }
    }
    in_unlock();
    return any;
}

int skyrecom_input_get_physical_count(void) {
    in_lock();
    ensure_init_locked();
    int cnt = 0;
    for (int i = 0; i < SKYRECOM_MAX_GAMEPADS; ++i) {
        if (s_phys[i].connected) cnt++;
    }
    in_unlock();
    return cnt;
}

int skyrecom_input_get_primary_physical_slot(void) {
    in_lock();
    ensure_init_locked();
    int pslot = select_primary_phys_slot_locked();
    in_unlock();
    return pslot;
}

uint32_t skyrecom_input_get_slot_instance_id(uint32_t slot) {
    if (slot >= SKYRECOM_MAX_GAMEPADS) return 0u;
    in_lock();
    ensure_init_locked();
    uint32_t id = s_phys[slot].connected ? s_phys[slot].instance_id : 0u;
    in_unlock();
    return id;
}

int skyrecom_input_get_slot_info(uint32_t slot, uint32_t* out_instance_id,
                                 char* out_name, size_t name_cap,
                                 int* out_is_ps, int* out_is_nin) {
    if (slot >= SKYRECOM_MAX_GAMEPADS) return 0;
    in_lock();
    ensure_init_locked();
    if (!s_phys[slot].connected) {
        in_unlock();
        return 0;
    }
    if (out_instance_id) *out_instance_id = s_phys[slot].instance_id;
    if (out_name && name_cap > 0u) {
        snprintf(out_name, name_cap, "%s", s_phys[slot].name);
    }
    if (out_is_ps)  *out_is_ps  = s_phys[slot].is_playstation;
    if (out_is_nin) *out_is_nin = s_phys[slot].is_nintendo;
    in_unlock();
    return 1;
}

uint32_t skyrecom_input_get_session_gen(void) {
    in_lock();
    uint32_t g = s_input_session_gen;
    in_unlock();
    return g;
}

void skyrecom_input_virtual_set_enabled(int enabled) {
    in_lock();
    ensure_init_locked();
    s_virt.enabled = enabled ? 1 : 0;
    if (!s_virt.enabled) {
        s_virt.buttons = 0u; s_virt.lt = 0u; s_virt.rt = 0u;
        s_virt.lx = 0; s_virt.ly = 0; s_virt.rx = 0; s_virt.ry = 0;
    }
    s_packet_num[0]++;
    in_unlock();
}

int skyrecom_input_virtual_is_enabled(void) {
    in_lock();
    ensure_init_locked();
    int e = s_virt.enabled;
    in_unlock();
    return e;
}

void skyrecom_input_virtual_set_state(uint16_t buttons, uint8_t lt, uint8_t rt,
                                      int16_t lx, int16_t ly, int16_t rx, int16_t ry) {
    if (buttons != 0u || lt > 40u || rt > 40u ||
        lx > 12000 || lx < -12000 || ly > 12000 || ly < -12000 ||
        rx > 12000 || rx < -12000 || ry > 12000 || ry < -12000) {
        exit_touch_mouse_mode_unlocked();
        sync_guest_gamepad_enable(1);
    }
    in_lock();
    ensure_init_locked();
    uint16_t newly_pressed = (uint16_t)(buttons & (uint16_t)(~s_virt.buttons));
    int lt_edge = (s_virt.lt <= 80u && lt > 80u);
    int rt_edge = (s_virt.rt <= 80u && rt > 80u);
    s_virt.buttons = buttons;
    s_virt.lt = lt;
    s_virt.rt = rt;
    s_virt.lx = lx;
    s_virt.ly = ly;
    s_virt.rx = rx;
    s_virt.ry = ry;
    s_packet_num[0]++;
    in_unlock();
    if (__builtin_expect(__atomic_load_n(&s_remap_active, __ATOMIC_ACQUIRE), 0)) {
        uint32_t dx = newly_pressed ? xinput_mask_to_dx_scancode(newly_pressed) : (lt_edge ? 280u : (rt_edge ? 281u : 0u));
        if (dx) maybe_fire_remap_capture(dx);
    }
}

void skyrecom_input_virtual_clear(void) {
    __atomic_store_n(&s_touch_cam_dx, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&s_touch_cam_dy, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&s_native_cam_dyaw_urad, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&s_native_cam_dpitch_urad, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&s_touch_cam_finger_down, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&s_touch_cam_last_pkt_ns, 0ULL, __ATOMIC_RELEASE);
    in_lock();
    ensure_init_locked();
    s_virt.buttons = 0u; s_virt.lt = 0u; s_virt.rt = 0u;
    s_virt.lx = 0; s_virt.ly = 0; s_virt.rx = 0; s_virt.ry = 0;
    s_packet_num[0]++;
    in_unlock();
}

void skyrecom_input_release_all_on_focus_lost(void) {
    __atomic_store_n(&s_touch_cam_dx, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&s_touch_cam_dy, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&s_native_cam_dyaw_urad, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&s_native_cam_dpitch_urad, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&s_touch_cam_finger_down, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&s_touch_cam_last_pkt_ns, 0ULL, __ATOMIC_RELEASE);
    in_lock();
    ensure_init_locked();
    for (int i = 0; i < SKYRECOM_MAX_GAMEPADS; ++i) {
        s_phys[i].buttons = 0u;
        s_phys[i].lt = 0u; s_phys[i].rt = 0u;
        s_phys[i].lx = 0;  s_phys[i].ly = 0;
        s_phys[i].rx = 0;  s_phys[i].ry = 0;
        if (s_phys[i].rumble_left != 0u || s_phys[i].rumble_right != 0u) {
            s_phys[i].rumble_left = 0u;
            s_phys[i].rumble_right = 0u;
            s_phys[i].rumble_dirty = 1;
        }
        s_packet_num[i]++;
    }
    s_virt.buttons = 0u; s_virt.lt = 0u; s_virt.rt = 0u;
    s_virt.lx = 0; s_virt.ly = 0; s_virt.rx = 0; s_virt.ry = 0;
    in_unlock();
}

uint32_t skyrecom_input_xinput_get_state(uint32_t user_index, SKYRECOM_XINPUT_STATE* out_state) {
    if (!out_state) return 87u /* ERROR_INVALID_PARAMETER */;
    memset(out_state, 0, sizeof(*out_state));
    if (user_index >= SKYRECOM_MAX_GAMEPADS) return SKYRECOM_ERROR_DEVICE_NOT_CONNECTED;

    in_lock();
    ensure_init_locked();
    if (__atomic_load_n(&s_touch_mouse_active, __ATOMIC_ACQUIRE) != 0) {
        in_unlock();
        return SKYRECOM_ERROR_DEVICE_NOT_CONNECTED;
    }
    int pslot = (user_index == 0u) ? select_primary_phys_slot_locked()
                                   : (s_phys[user_index].connected ? (int)user_index : -1);
    int use_phys = (pslot >= 0);
    int use_virt = (user_index == 0u && s_virt.enabled);
    if (!use_phys && !use_virt) {
        in_unlock();
        return SKYRECOM_ERROR_DEVICE_NOT_CONNECTED;
    }

    uint16_t btns = 0u;
    uint8_t lt = 0u, rt = 0u;
    int16_t plx = 0, ply = 0, prx = 0, pry = 0;
    int16_t vlx = 0, vly = 0, vrx = 0, vry = 0;

    if (use_phys) {
        btns |= s_phys[pslot].buttons;
        uint8_t plt = apply_trigger_deadzone(s_phys[pslot].lt, s_cfg.trigger_deadzone);
        uint8_t prt = apply_trigger_deadzone(s_phys[pslot].rt, s_cfg.trigger_deadzone);
        if (plt > lt) lt = plt;
        if (prt > rt) rt = prt;
        apply_radial_deadzone(s_phys[pslot].lx, s_phys[pslot].ly, s_cfg.left_deadzone, 1.0f, &plx, &ply);
        apply_radial_deadzone(s_phys[pslot].rx, s_phys[pslot].ry, s_cfg.right_deadzone, s_cfg.look_sensitivity, &prx, &pry);
    }
    if (use_virt) {
        btns |= s_virt.buttons;
        uint8_t vlt = apply_trigger_deadzone(s_virt.lt, s_cfg.trigger_deadzone);
        uint8_t vrt = apply_trigger_deadzone(s_virt.rt, s_cfg.trigger_deadzone);
        if (vlt > lt) lt = vlt;
        if (vrt > rt) rt = vrt;
        apply_radial_deadzone(s_virt.lx, s_virt.ly, s_cfg.left_deadzone * 0.5f, 1.0f, &vlx, &vly);
        apply_radial_deadzone(s_virt.rx, s_virt.ry, s_cfg.right_deadzone * 0.5f, s_cfg.look_sensitivity, &vrx, &vry);
    }

    int32_t pmag_l = (int32_t)plx * plx + (int32_t)ply * ply;
    int32_t vmag_l = (int32_t)vlx * vlx + (int32_t)vly * vly;
    int32_t pmag_r = (int32_t)prx * prx + (int32_t)pry * pry;
    int32_t vmag_r = (int32_t)vrx * vrx + (int32_t)vry * vry;

    out_state->dwPacketNumber        = s_packet_num[user_index];
    out_state->Gamepad.wButtons      = btns;
    out_state->Gamepad.bLeftTrigger  = lt;
    out_state->Gamepad.bRightTrigger = rt;
    out_state->Gamepad.sThumbLX      = (pmag_l >= vmag_l) ? plx : vlx;
    out_state->Gamepad.sThumbLY      = (pmag_l >= vmag_l) ? ply : vly;
    out_state->Gamepad.sThumbRX      = (pmag_r >= vmag_r) ? prx : vrx;
    out_state->Gamepad.sThumbRY      = (pmag_r >= vmag_r) ? pry : vry;
    if (out_state->Gamepad.sThumbRX != 0 || out_state->Gamepad.sThumbRY != 0) {
        /* Physical or virtual right analog stick moved: hand look back to gamepad path seamlessly */
        __atomic_store_n(&s_mouse_look_active, 0, __ATOMIC_RELEASE);
    }
    in_unlock();
    return SKYRECOM_ERROR_SUCCESS;
}

uint32_t skyrecom_input_xinput_get_capabilities(uint32_t user_index, uint32_t flags, SKYRECOM_XINPUT_CAPABILITIES* out_caps) {
    (void)flags;
    if (!out_caps) return 87u;
    memset(out_caps, 0, sizeof(*out_caps));
    if (user_index >= SKYRECOM_MAX_GAMEPADS) return SKYRECOM_ERROR_DEVICE_NOT_CONNECTED;

    in_lock();
    ensure_init_locked();
    if (__atomic_load_n(&s_touch_mouse_active, __ATOMIC_ACQUIRE) != 0) {
        in_unlock();
        return SKYRECOM_ERROR_DEVICE_NOT_CONNECTED;
    }
    int pslot = (user_index == 0u) ? select_primary_phys_slot_locked()
                                   : (s_phys[user_index].connected ? (int)user_index : -1);
    int connected = (pslot >= 0) || (user_index == 0u && s_virt.enabled);
    in_unlock();
    if (!connected) return SKYRECOM_ERROR_DEVICE_NOT_CONNECTED;

    out_caps->Type                       = 1u; /* XINPUT_DEVTYPE_GAMEPAD */
    out_caps->SubType                    = 1u; /* XINPUT_DEVSUBTYPE_GAMEPAD */
    out_caps->Flags                      = 0u;
    out_caps->Gamepad.wButtons           = 0xF3FFu;
    out_caps->Gamepad.bLeftTrigger       = 0xFFu;
    out_caps->Gamepad.bRightTrigger      = 0xFFu;
    out_caps->Gamepad.sThumbLX           = -64;
    out_caps->Gamepad.sThumbLY           = -64;
    out_caps->Gamepad.sThumbRX           = -64;
    out_caps->Gamepad.sThumbRY           = -64;
    out_caps->Vibration.wLeftMotorSpeed  = 0xFFFFu;
    out_caps->Vibration.wRightMotorSpeed = 0xFFFFu;
    return SKYRECOM_ERROR_SUCCESS;
}

uint32_t skyrecom_input_xinput_set_state(uint32_t user_index, const SKYRECOM_XINPUT_VIBRATION* vib) {
    if (!vib) return 87u;
    if (user_index >= SKYRECOM_MAX_GAMEPADS) return SKYRECOM_ERROR_DEVICE_NOT_CONNECTED;

    in_lock();
    ensure_init_locked();
    if (__atomic_load_n(&s_touch_mouse_active, __ATOMIC_ACQUIRE) != 0) {
        in_unlock();
        return SKYRECOM_ERROR_DEVICE_NOT_CONNECTED;
    }
    int pslot = (user_index == 0u) ? select_primary_phys_slot_locked()
                                   : (s_phys[user_index].connected ? (int)user_index : -1);
    int connected = (pslot >= 0) || (user_index == 0u && s_virt.enabled);
    if (!connected) {
        in_unlock();
        return SKYRECOM_ERROR_DEVICE_NOT_CONNECTED;
    }
    if (pslot >= 0) {
        if (s_phys[pslot].rumble_left != vib->wLeftMotorSpeed ||
            s_phys[pslot].rumble_right != vib->wRightMotorSpeed) {
            s_phys[pslot].rumble_left  = vib->wLeftMotorSpeed;
            s_phys[pslot].rumble_right = vib->wRightMotorSpeed;
            s_phys[pslot].rumble_dirty = 1;
        }
    }
    in_unlock();
    return SKYRECOM_ERROR_SUCCESS;
}

int skyrecom_input_consume_rumble(uint32_t slot, uint16_t* out_left, uint16_t* out_right) {
    if (slot >= SKYRECOM_MAX_GAMEPADS) return 0;
    in_lock();
    ensure_init_locked();
    int dirty = s_phys[slot].rumble_dirty;
    if (dirty) {
        if (out_left)  *out_left  = s_phys[slot].rumble_left;
        if (out_right) *out_right = s_phys[slot].rumble_right;
        s_phys[slot].rumble_dirty = 0;
    }
    in_unlock();
    return dirty;
}

void skyrecom_input_apply_config(const skyrecom_gamepad_config_t* cfg) {
    if (!cfg) return;
    in_lock();
    ensure_init_locked();
    s_cfg = *cfg;
    s_cfg.global_opacity   = clampf(s_cfg.global_opacity,   0.15f, 1.00f);
    s_cfg.global_scale     = clampf(s_cfg.global_scale,     0.60f, 1.50f);
    s_cfg.left_deadzone    = clampf(s_cfg.left_deadzone,    0.00f, 0.60f);
    s_cfg.right_deadzone   = clampf(s_cfg.right_deadzone,   0.00f, 0.60f);
    s_cfg.trigger_deadzone = clampf(s_cfg.trigger_deadzone, 0.00f, 0.50f);
    s_cfg.look_sensitivity = clampf(s_cfg.look_sensitivity, 0.30f, 2.50f);
    s_virt.enabled         = s_cfg.virtual_enabled ? 1 : 0;
    s_packet_num[0]++;
    in_unlock();
}

void skyrecom_input_get_config(skyrecom_gamepad_config_t* out_cfg) {
    if (!out_cfg) return;
    in_lock();
    ensure_init_locked();
    *out_cfg = s_cfg;
    in_unlock();
}

int skyrecom_gamepad_config_serialize(const skyrecom_gamepad_config_t* cfg, char* out_buf, size_t cap) {
    if (!cfg || !out_buf || cap < 64u) return -1;
    int pos = snprintf(out_buf, cap,
        "virtual_enabled=%d\n"
        "auto_hide_on_physical=%d\n"
        "global_opacity=%.3f\n"
        "global_scale=%.3f\n"
        "left_deadzone=%.3f\n"
        "right_deadzone=%.3f\n"
        "trigger_deadzone=%.3f\n"
        "look_sensitivity=%.3f\n",
        cfg->virtual_enabled ? 1 : 0,
        cfg->auto_hide_on_physical ? 1 : 0,
        cfg->global_opacity, cfg->global_scale,
        cfg->left_deadzone, cfg->right_deadzone,
        cfg->trigger_deadzone, cfg->look_sensitivity);
    if (pos < 0 || (size_t)pos >= cap) return -1;
    for (int i = 0; i < SKYRECOM_VPAD_ELEM_COUNT; ++i) {
        int n = snprintf(out_buf + pos, cap - (size_t)pos,
                         "elem_%s=%.4f,%.4f,%.3f,%.3f,%d\n",
                         k_elem_names[i],
                         cfg->elems[i].x, cfg->elems[i].y,
                         cfg->elems[i].scale, cfg->elems[i].opacity,
                         cfg->elems[i].visible ? 1 : 0);
        if (n < 0 || (size_t)(pos + n) >= cap) return -1;
        pos += n;
    }
    return 0;
}

int skyrecom_gamepad_config_deserialize(const char* text, skyrecom_gamepad_config_t* out_cfg) {
    if (!out_cfg) return -1;
    skyrecom_gamepad_config_defaults(out_cfg);
    if (!text || !*text) return 0;

    const char* p = text;
    while (*p) {
        const char* nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        char line[256];
        if (len >= sizeof(line)) len = sizeof(line) - 1;
        memcpy(line, p, len);
        line[len] = '\0';
        while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == ' ')) line[--len] = '\0';

        char* eq = strchr(line, '=');
        if (eq) {
            *eq = '\0';
            const char* k = line;
            const char* v = eq + 1;
            if (strcmp(k, "virtual_enabled") == 0)            out_cfg->virtual_enabled = atoi(v) ? 1 : 0;
            else if (strcmp(k, "auto_hide_on_physical") == 0) out_cfg->auto_hide_on_physical = atoi(v) ? 1 : 0;
            else if (strcmp(k, "global_opacity") == 0)        out_cfg->global_opacity = clampf(strtof(v, NULL), 0.15f, 1.0f);
            else if (strcmp(k, "global_scale") == 0)          out_cfg->global_scale = clampf(strtof(v, NULL), 0.60f, 1.50f);
            else if (strcmp(k, "left_deadzone") == 0)         out_cfg->left_deadzone = clampf(strtof(v, NULL), 0.0f, 0.60f);
            else if (strcmp(k, "right_deadzone") == 0)        out_cfg->right_deadzone = clampf(strtof(v, NULL), 0.0f, 0.60f);
            else if (strcmp(k, "trigger_deadzone") == 0)      out_cfg->trigger_deadzone = clampf(strtof(v, NULL), 0.0f, 0.50f);
            else if (strcmp(k, "look_sensitivity") == 0)      out_cfg->look_sensitivity = clampf(strtof(v, NULL), 0.30f, 2.50f);
            else if (strncmp(k, "elem_", 5) == 0) {
                const char* ename = k + 5;
                for (int i = 0; i < SKYRECOM_VPAD_ELEM_COUNT; ++i) {
                    if (strcmp(ename, k_elem_names[i]) == 0) {
                        float x = 0, y = 0, sc = 1, op = 1; int vis = 1;
                        if (sscanf(v, "%f,%f,%f,%f,%d", &x, &y, &sc, &op, &vis) == 5) {
                            out_cfg->elems[i].x       = clampf(x, 0.02f, 0.98f);
                            out_cfg->elems[i].y       = clampf(y, 0.02f, 0.98f);
                            out_cfg->elems[i].scale   = clampf(sc, 0.50f, 2.00f);
                            out_cfg->elems[i].opacity = clampf(op, 0.10f, 1.00f);
                            out_cfg->elems[i].visible = vis ? 1 : 0;
                        }
                        break;
                    }
                }
            }
        }
        p = nl ? (nl + 1) : (p + len);
    }
    return 0;
}

int skyrecom_gamepad_config_load(const char* game_root, skyrecom_gamepad_config_t* out_cfg) {
    if (!out_cfg) return -1;
    skyrecom_gamepad_config_defaults(out_cfg);
    if (!game_root || !*game_root) return 0;
    char path[640];
    snprintf(path, sizeof(path), "%s/SKYRECOM/Recomp/Config/gamepad.cfg", game_root);
    FILE* f = fopen(path, "rb");
    if (!f) {
        skyrecom_input_apply_config(out_cfg);
        return 0;
    }
    char buf[4096];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    skyrecom_gamepad_config_deserialize(buf, out_cfg);
    skyrecom_input_apply_config(out_cfg);
    return 0;
}

int skyrecom_gamepad_config_save(const char* game_root, const skyrecom_gamepad_config_t* cfg) {
    if (!game_root || !*game_root || !cfg) return -1;
    skyrecom_input_apply_config(cfg);
    char buf[4096];
    if (skyrecom_gamepad_config_serialize(cfg, buf, sizeof(buf)) != 0) return -1;
    char path[640];
    snprintf(path, sizeof(path), "%s/SKYRECOM/Recomp/Config/gamepad.cfg", game_root);
    FILE* f = fopen(path, "wb");
    if (!f) return -1;
    fwrite(buf, 1, strlen(buf), f);
    fclose(f);
    return 0;
}

/* ============================================================================
 * Independent Win32 DirectInput8 (IDirectInput8A / IDirectInputDevice8A)
 * 32-bit Guest COM ABI Implementation
 * ============================================================================ */

#define SKYRECOM_DI8_THUNK_BASE   0x7E001E00u
#define SKYRECOM_DI8_MAGIC        0x44493830u /* 'DI80' */
#define SKYRECOM_DI8_KIND_ROOT    1u
#define SKYRECOM_DI8_KIND_KBD     2u
#define SKYRECOM_DI8_KIND_MOUSE   3u
#define SKYRECOM_DI8_MAX_OBJS     16u
#define SKYRECOM_DI8_QUEUE_CAP    256u
#define SKYRECOM_UNICODE_Q_CAP    256u

#define DI_OK                       0x00000000u
#define DI_NOEFFECT                 0x00000001u
#define DI_NOTATTACHED              0x00000001u
#define DI_E_NOTIMPL                0x80004001u
#define DI_E_NOINTERFACE            0x80004002u
#define DI_E_POINTER                0x80004003u
#define DI_E_INVALIDARG             0x80070057u
#define DIERR_DEVICENOTREG          0x80040154u
#define DIERR_OBJECTNOTFOUND        0x80070002u
#define DIERR_OLDDIRECTINPUTVERSION 0x8007047Eu

typedef struct {
    uint32_t vtbl_va;
    uint32_t magic;
    uint32_t kind;
    uint32_t ref_count;
    uint32_t acquired;
    uint32_t buffer_size;
    uint32_t coop_hwnd;
    uint32_t coop_flags;
} di8_guest_obj_t;

typedef struct {
    uint32_t dwOfs;
    uint32_t dwData;
    uint32_t dwTimeStamp;
    uint32_t dwSequence;
    uint32_t uAppData;
} di8_object_data_t;

_Static_assert(sizeof(di8_object_data_t) == 20u, "DIDEVICEOBJECTDATA must be 20 bytes in x86 DX8");

static const uint8_t k_guid_sys_mouse[16] = {
    0x60, 0x2B, 0x1D, 0x6F, 0xA0, 0xD5, 0xCF, 0x11,
    0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00
};
static const uint8_t k_guid_sys_keyboard[16] = {
    0x61, 0x2B, 0x1D, 0x6F, 0xA0, 0xD5, 0xCF, 0x11,
    0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00
};
static const uint8_t k_guid_iunknown[16] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46
};
static const uint8_t k_guid_idirectinput8a[16] = {
    0xEA, 0x98, 0x79, 0xBF, 0xD3, 0x48, 0xD2, 0x11,
    0x9B, 0xC7, 0x00, 0xA0, 0xC9, 0x06, 0xBE, 0x5E
};
static const uint8_t k_guid_idirectinputdevice8a[16] = {
    0x5A, 0x10, 0xD4, 0x54, 0x23, 0x54, 0xD2, 0x11,
    0x9B, 0xC7, 0x00, 0xA0, 0xC9, 0x06, 0xBE, 0x5E
};

static uint32_t s_di8_arena_va = 0u;
static uint32_t s_di8_vtbl_root_va = 0u;
static uint32_t s_di8_vtbl_dev_va = 0u;
static int      s_di8_thunks_ready = 0;
static uint32_t s_di8_obj_in_use[SKYRECOM_DI8_MAX_OBJS];

static uint8_t           s_kb_state[256];
static di8_object_data_t s_kb_queue[SKYRECOM_DI8_QUEUE_CAP];
static uint32_t          s_kb_q_head = 0u;
static uint32_t          s_kb_q_tail = 0u;
static uint32_t          s_di8_seq = 1u;

static uint16_t          s_unicode_q[SKYRECOM_UNICODE_Q_CAP];
static uint32_t          s_unicode_q_head = 0u;
static uint32_t          s_unicode_q_tail = 0u;
static volatile int      s_map_menu_open = 0;

static int32_t           s_mouse_dx = 0;
static int32_t           s_mouse_dy = 0;
static int32_t           s_mouse_dz = 0;
static uint8_t           s_mouse_buttons[8];

static void di8_reset_state_locked(void) {
    s_di8_arena_va = 0u;
    s_di8_vtbl_root_va = 0u;
    s_di8_vtbl_dev_va = 0u;
    s_di8_thunks_ready = 0;
    memset(s_di8_obj_in_use, 0, sizeof(s_di8_obj_in_use));
    memset(s_kb_state, 0, sizeof(s_kb_state));
    memset(s_kb_queue, 0, sizeof(s_kb_queue));
    s_kb_q_head = 0u;
    s_kb_q_tail = 0u;
    s_di8_seq = 1u;
    memset(s_unicode_q, 0, sizeof(s_unicode_q));
    s_unicode_q_head = 0u;
    s_unicode_q_tail = 0u;
    __atomic_store_n(&s_map_menu_open, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&s_touch_mouse_active, 0, __ATOMIC_RELEASE);
    s_mouse_dx = 0; s_mouse_dy = 0; s_mouse_dz = 0;
    memset(s_mouse_buttons, 0, sizeof(s_mouse_buttons));
    __atomic_store_n(&s_touch_cam_dx, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&s_touch_cam_dy, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&s_native_cam_dyaw_urad, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&s_native_cam_dpitch_urad, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&s_touch_cam_finger_down, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&s_touch_cam_last_pkt_ns, 0ULL, __ATOMIC_RELEASE);
    __atomic_store_n(&s_mouse_look_active, 0, __ATOMIC_RELEASE);
}

static int kb_queue_push_locked(uint8_t dik_scancode, int pressed) {
    uint8_t val = pressed ? 0x80u : 0x00u;
    s_kb_state[dik_scancode] = val;
    uint32_t next_tail = (s_kb_q_tail + 1u) % SKYRECOM_DI8_QUEUE_CAP;
    if (next_tail == s_kb_q_head) return 0;
    di8_object_data_t* ev = &s_kb_queue[s_kb_q_tail];
    ev->dwOfs = (uint32_t)dik_scancode;
    ev->dwData = (uint32_t)val;
    ev->dwTimeStamp = s_di8_seq * 16u;
    ev->dwSequence = s_di8_seq++;
    ev->uAppData = 0u;
    s_kb_q_tail = next_tail;
    return 1;
}

void skyrecom_input_key_event(uint8_t dik_scancode, int pressed) {
    if (pressed && dik_scancode != 0u && maybe_fire_remap_capture((uint32_t)dik_scancode)) {
        return;
    }
    if (skyrecom_input_is_key_disabled((uint32_t)dik_scancode)) {
        return;
    }
    in_lock();
    ensure_init_locked();
    kb_queue_push_locked(dik_scancode, pressed);
    in_unlock();
}

void skyrecom_input_key_tap(uint8_t dik_scancode) {
    in_lock();
    ensure_init_locked();
    uint32_t used = (s_kb_q_tail + SKYRECOM_DI8_QUEUE_CAP - s_kb_q_head) % SKYRECOM_DI8_QUEUE_CAP;
    if (used + 2u < SKYRECOM_DI8_QUEUE_CAP) {
        kb_queue_push_locked(dik_scancode, 1);
        kb_queue_push_locked(dik_scancode, 0);
    }
    in_unlock();
}

__attribute__((visibility("default")))
int skyrecom_input_is_dx_key_pressed(uint32_t dx_key) {
    if (dx_key < 256u) {
        in_lock();
        int down = (s_kb_state[dx_key] & 0x80u) != 0u;
        in_unlock();
        return down;
    }
    if (dx_key >= 256u && dx_key < 264u) {
        in_lock();
        int down = (s_mouse_buttons[dx_key - 256u] & 0x80u) != 0u;
        in_unlock();
        return down;
    }
    if (dx_key >= 266u && dx_key <= 281u) {
        SKYRECOM_XINPUT_STATE st;
        if (skyrecom_input_xinput_get_state(0u, &st) == SKYRECOM_ERROR_SUCCESS) {
            static const uint16_t k_masks[14] = {
                SKYRECOM_XINPUT_GAMEPAD_DPAD_UP, SKYRECOM_XINPUT_GAMEPAD_DPAD_DOWN,
                SKYRECOM_XINPUT_GAMEPAD_DPAD_LEFT, SKYRECOM_XINPUT_GAMEPAD_DPAD_RIGHT,
                SKYRECOM_XINPUT_GAMEPAD_START, SKYRECOM_XINPUT_GAMEPAD_BACK,
                SKYRECOM_XINPUT_GAMEPAD_LEFT_THUMB, SKYRECOM_XINPUT_GAMEPAD_RIGHT_THUMB,
                SKYRECOM_XINPUT_GAMEPAD_LEFT_SHOULDER, SKYRECOM_XINPUT_GAMEPAD_RIGHT_SHOULDER,
                SKYRECOM_XINPUT_GAMEPAD_A, SKYRECOM_XINPUT_GAMEPAD_B,
                SKYRECOM_XINPUT_GAMEPAD_X, SKYRECOM_XINPUT_GAMEPAD_Y
            };
            if (dx_key < 280u) return (st.Gamepad.wButtons & k_masks[dx_key - 266u]) != 0u;
            if (dx_key == 280u) return st.Gamepad.bLeftTrigger > 30u;
            if (dx_key == 281u) return st.Gamepad.bRightTrigger > 30u;
        }
    }
    return 0;
}

static uint8_t vk_to_dik(int vk) {
    switch (vk) {
        case 0x1B: return 0x01u; /* VK_ESCAPE */
        case '1':  return 0x02u; case '2': return 0x03u; case '3': return 0x04u;
        case '4':  return 0x05u; case '5': return 0x06u; case '6': return 0x07u;
        case '7':  return 0x08u; case '8': return 0x09u; case '9': return 0x0Au;
        case '0':  return 0x0Bu;
        case 0xBD: return 0x0Cu; /* VK_OEM_MINUS */
        case 0xBB: return 0x0Du; /* VK_OEM_PLUS */
        case 0x08: return 0x0Eu; /* VK_BACK */
        case 0x09: return 0x0Fu; /* VK_TAB */
        case 'Q':  return 0x10u; case 'W': return 0x11u; case 'E': return 0x12u;
        case 'R':  return 0x13u; case 'T': return 0x14u; case 'Y': return 0x15u;
        case 'U':  return 0x16u; case 'I': return 0x17u; case 'O': return 0x18u;
        case 'P':  return 0x19u;
        case 0xDB: return 0x1Au; /* VK_OEM_4 '[' */
        case 0xDD: return 0x1Bu; /* VK_OEM_6 ']' */
        case 0x0D: return 0x1Cu; /* VK_RETURN */
        case 0xA2: return 0x1Du; /* VK_LCONTROL */
        case 'A':  return 0x1Eu; case 'S': return 0x1Fu; case 'D': return 0x20u;
        case 'F':  return 0x21u; case 'G': return 0x22u; case 'H': return 0x23u;
        case 'J':  return 0x24u; case 'K': return 0x25u; case 'L': return 0x26u;
        case 0xBA: return 0x27u; /* VK_OEM_1 ';' */
        case 0xDE: return 0x28u; /* VK_OEM_7 '\'' */
        case 0xC0: return 0x29u; /* VK_OEM_3 '`' */
        case 0xA0: return 0x2Au; /* VK_LSHIFT */
        case 0xDC: return 0x2Bu; /* VK_OEM_5 '\\' */
        case 'Z':  return 0x2Cu; case 'X': return 0x2Du; case 'C': return 0x2Eu;
        case 'V':  return 0x2Fu; case 'B': return 0x30u; case 'N': return 0x31u;
        case 'M':  return 0x32u;
        case 0xBC: return 0x33u; /* VK_OEM_COMMA */
        case 0xBE: return 0x34u; /* VK_OEM_PERIOD */
        case 0xBF: return 0x35u; /* VK_OEM_2 '/' */
        case 0xA1: return 0x36u; /* VK_RSHIFT */
        case 0x6A: return 0x37u; /* VK_MULTIPLY */
        case 0xA4: return 0x38u; /* VK_LMENU */
        case 0x20: return 0x39u; /* VK_SPACE */
        case 0x14: return 0x3Au; /* VK_CAPITAL */
        case 0x70: return 0x3Bu; case 0x71: return 0x3Cu; case 0x72: return 0x3Du;
        case 0x73: return 0x3Eu; case 0x74: return 0x3Fu; case 0x75: return 0x40u;
        case 0x76: return 0x41u; case 0x77: return 0x42u; case 0x78: return 0x43u;
        case 0x79: return 0x44u; case 0x7A: return 0x57u; case 0x7B: return 0x58u;
        case 0x90: return 0x45u; /* VK_NUMLOCK */
        case 0x91: return 0x46u; /* VK_SCROLL */
        case 0x67: return 0x47u; case 0x68: return 0x48u; case 0x69: return 0x49u;
        case 0x6D: return 0x4Au; case 0x64: return 0x4Bu; case 0x65: return 0x4Cu;
        case 0x66: return 0x4Du; case 0x6B: return 0x4Eu; case 0x61: return 0x4Fu;
        case 0x62: return 0x50u; case 0x63: return 0x51u; case 0x60: return 0x52u;
        case 0x6E: return 0x53u;
        case 0xA3: return 0x9Du; /* VK_RCONTROL */
        case 0x6F: return 0xB5u; /* VK_DIVIDE */
        case 0xA5: return 0xB8u; /* VK_RMENU */
        case 0x24: return 0xC7u; /* VK_HOME */
        case 0x26: return 0xC8u; /* VK_UP */
        case 0x21: return 0xC9u; /* VK_PRIOR */
        case 0x25: return 0xCBu; /* VK_LEFT */
        case 0x27: return 0xCDu; /* VK_RIGHT */
        case 0x23: return 0xCFu; /* VK_END */
        case 0x28: return 0xD0u; /* VK_DOWN */
        case 0x22: return 0xD1u; /* VK_NEXT */
        case 0x2D: return 0xD2u; /* VK_INSERT */
        case 0x2E: return 0xD3u; /* VK_DELETE */
        default:   return 0u;
    }
}

static int vk_is_down_locked(int vk) {
    if (vk == 0x01) return (s_mouse_buttons[0] & 0x80u) != 0u; /* VK_LBUTTON */
    if (vk == 0x02) return (s_mouse_buttons[1] & 0x80u) != 0u; /* VK_RBUTTON */
    if (vk == 0x04) return (s_mouse_buttons[2] & 0x80u) != 0u; /* VK_MBUTTON */
    if (vk == 0x05) return (s_mouse_buttons[3] & 0x80u) != 0u; /* VK_XBUTTON1 */
    if (vk == 0x06) return (s_mouse_buttons[4] & 0x80u) != 0u; /* VK_XBUTTON2 */
    if (vk == 0x10) return ((s_kb_state[0x2Au] | s_kb_state[0x36u]) & 0x80u) != 0u; /* VK_SHIFT */
    if (vk == 0x11) return ((s_kb_state[0x1Du] | s_kb_state[0x9Du]) & 0x80u) != 0u; /* VK_CONTROL */
    if (vk == 0x12) return ((s_kb_state[0x38u] | s_kb_state[0xB8u]) & 0x80u) != 0u; /* VK_MENU */
    uint8_t dik = vk_to_dik(vk);
    if (dik == 0u) return 0;
    return (s_kb_state[dik] & 0x80u) != 0u;
}

uint16_t skyrecom_input_get_vk_state(int vk) {
    if (vk <= 0 || vk >= 256) return 0u;
    in_lock();
    int down = vk_is_down_locked(vk);
    in_unlock();
    return down ? 0x8000u : 0u;
}

void skyrecom_input_get_keyboard_state(uint8_t out_256[256]) {
    if (!out_256) return;
    memset(out_256, 0, 256);
    in_lock();
    for (int vk = 1; vk < 256; ++vk) {
        if (vk_is_down_locked(vk)) out_256[vk] = 0x80u;
    }
    in_unlock();
}

void skyrecom_input_unicode_char(uint16_t codepoint) {
    if (codepoint == 0u) return;
    in_lock();
    ensure_init_locked();
    uint32_t kb_used = (s_kb_q_tail + SKYRECOM_DI8_QUEUE_CAP - s_kb_q_head) % SKYRECOM_DI8_QUEUE_CAP;
    uint32_t uni_next = (s_unicode_q_tail + 1u) % SKYRECOM_UNICODE_Q_CAP;
    if (kb_used + 2u < SKYRECOM_DI8_QUEUE_CAP && uni_next != s_unicode_q_head) {
        s_unicode_q[s_unicode_q_tail] = codepoint;
        s_unicode_q_tail = uni_next;
        /* Synthetic DIK=0x7E maps via MapVirtualKeyA -> VK_PACKET (0xE7) -> ToUnicode pops codepoint */
        kb_queue_push_locked(0x7Eu, 1);
        kb_queue_push_locked(0x7Eu, 0);
    }
    in_unlock();
}

uint16_t skyrecom_input_pop_unicode_char(void) {
    uint16_t ch = 0u;
    in_lock();
    if (s_unicode_q_head != s_unicode_q_tail) {
        ch = s_unicode_q[s_unicode_q_head];
        s_unicode_q_head = (s_unicode_q_head + 1u) % SKYRECOM_UNICODE_Q_CAP;
    }
    in_unlock();
    return ch;
}

int skyrecom_input_is_text_input_active(void) {
    if (g_mem_base == 0) return 0;
    /* TESV.exe 1.9.32.0: g_inputManager (0x012E7458) -> InputManager::allowTextInput (+0x98) */
    const uint32_t* p_im = (const uint32_t*)guest_to_host_checked(0x012E7458u, 4u, 0);
    if (!p_im) return 0;
    uint32_t im_va = *p_im;
    if (im_va < 0x00400000u || im_va >= 0xF0000000u) return 0;
    const uint8_t* p_allow = (const uint8_t*)guest_to_host_checked(im_va + 0x98u, 1u, 0);
    return (p_allow && *p_allow != 0u) ? 1 : 0;
}

static int is_non_cursor_overlay_menu(const char* name) {
    if (!name || !name[0]) return 1;
    static const char* const k_ignore[] = {
        "HUD Menu", "Fader Menu", "Loading Menu", "Cursor Menu",
        "Mist Menu", "Top Menu", "Overlay Menu", "Overlay Interaction Menu",
        "TitleSequence Menu", "Credits Menu", "Kinect Menu", "Debug Text Menu",
        "SafeZone Menu"
    };
    for (size_t i = 0; i < sizeof(k_ignore) / sizeof(k_ignore[0]); ++i) {
        const char* a = name;
        const char* b = k_ignore[i];
        while (*a && *b) {
            char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a + 32) : *a;
            char cb = (*b >= 'A' && *b <= 'Z') ? (char)(*b + 32) : *b;
            if (ca != cb) break;
            a++; b++;
        }
        if (*a == '\0' && *b == '\0') return 1;
    }
    return 0;
}

int skyrecom_input_is_cursor_menu_open(void) {
    if (g_mem_base == 0) return 0;
    /* TESV.exe 1.9.32.0: g_menuManager (0x012E3548) -> menuTable (+0xA4, tHashSet<MenuTableItem>) */
    const uint32_t* p_mm = (const uint32_t*)guest_to_host_checked(0x012E3548u, 4u, 0);
    if (!p_mm) return 0;
    uint32_t mm_va = *p_mm;
    if (mm_va < 0x00400000u || mm_va >= 0xF0000000u) return 0;
    const uint32_t* p_sz  = (const uint32_t*)guest_to_host_checked(mm_va + 0xA8u, 4u, 0);
    const uint32_t* p_ent = (const uint32_t*)guest_to_host_checked(mm_va + 0xBCu, 4u, 0);
    if (!p_sz || !p_ent) return 0;
    uint32_t tbl_size = *p_sz;
    uint32_t entries  = *p_ent;
    if (!entries || tbl_size == 0u || tbl_size > 2048u) return 0;
    if (!skyrecom_memory_is_readable(entries, tbl_size * 0x10u)) return 0;

    int found = 0;
    for (uint32_t i = 0; i < tbl_size; ++i) {
        const uint32_t* ent = (const uint32_t*)guest_to_host(entries + i * 0x10u);
        uint32_t item_s   = ent[0];
        uint32_t imenu_va = ent[1];
        uint32_t next_va  = ent[3];
        if (next_va == 0u || imenu_va == 0u || item_s < 0x00400000u) continue;
        /* Verify IMenu::flags (+0x10, 32-bit, verified in TESV.exe 0x00A5D00D..0x00A5D96C):
         *   0x01 = kPausesGame, 0x04 = kUsesCursor, 0x08 = kUsesMenuContext,
         *   0x10 = kModal,      0x40 = kFlag_Open.
         * Passive HUD overlays from SKSE mods (GreenTea MiniMap/FloatingDamage/StatusDisplay,
         * iHUD, TrueHUD, MoreHUD, Widget Mod, etc.) have kFlag_Open (0x40) set, but NONE of
         * the interactive/cursor/modal/pause bits (0x01|0x04|0x08|0x10), so checking those
         * bits prevents custom HUD overlays from ever blocking Touch-Screen Camera! */
        const uint32_t* p_flags = (const uint32_t*)guest_to_host_checked(imenu_va + 0x10u, 4u, 0);
        if (!p_flags) continue;
        uint32_t mflags = *p_flags;
        if ((mflags & 0x40u) == 0u) continue;
        if ((mflags & (0x01u | 0x04u | 0x08u | 0x10u)) == 0u) continue;
        if (!skyrecom_memory_is_readable(item_s, 1u)) continue;
        const char* mname = (const char*)guest_to_host(item_s);
        /* Guard against non-NUL-terminated memory */
        char safe_name[48];
        size_t n = 0;
        while (n + 1 < sizeof(safe_name) && skyrecom_memory_is_readable(item_s + (uint32_t)n, 1u)) {
            char ch = mname[n];
            safe_name[n] = ch;
            if (ch == '\0') break;
            n++;
        }
        safe_name[n] = '\0';
        if (!is_non_cursor_overlay_menu(safe_name)) {
            found = 1;
            break;
        }
    }
    if (!found && __atomic_load_n(&s_touch_mouse_active, __ATOMIC_ACQUIRE) != 0) {
        /* Gameplay resumed: automatically disable Touch Mouse Cursor & restore Gamepad */
        exit_touch_mouse_mode_unlocked();
    }
    return found;
}

static int menu_name_icase_eq(const char* a, const char* b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a + 32) : *a;
        char cb = (*b >= 'A' && *b <= 'Z') ? (char)(*b + 32) : *b;
        if (ca != cb) return 0;
        a++; b++;
    }
    return (*a == '\0' && *b == '\0');
}

int skyrecom_input_is_named_menu_open(const char* menu_name) {
    if (!menu_name || !menu_name[0] || g_mem_base == 0) return 0;
    const uint32_t* p_mm = (const uint32_t*)guest_to_host_checked(0x012E3548u, 4u, 0);
    if (!p_mm) return 0;
    uint32_t mm_va = *p_mm;
    if (mm_va < 0x00400000u || mm_va >= 0xF0000000u) return 0;
    const uint32_t* p_sz  = (const uint32_t*)guest_to_host_checked(mm_va + 0xA8u, 4u, 0);
    const uint32_t* p_ent = (const uint32_t*)guest_to_host_checked(mm_va + 0xBCu, 4u, 0);
    if (!p_sz || !p_ent) return 0;
    uint32_t tbl_size = *p_sz;
    uint32_t entries  = *p_ent;
    if (!entries || tbl_size == 0u || tbl_size > 2048u) return 0;
    if (!skyrecom_memory_is_readable(entries, tbl_size * 0x10u)) return 0;

    for (uint32_t i = 0; i < tbl_size; ++i) {
        const uint32_t* ent = (const uint32_t*)guest_to_host(entries + i * 0x10u);
        uint32_t item_s   = ent[0];
        uint32_t imenu_va = ent[1];
        uint32_t next_va  = ent[3];
        if (next_va == 0u || imenu_va == 0u || item_s < 0x00400000u) continue;
        const uint8_t* p_flags = (const uint8_t*)guest_to_host_checked(imenu_va + 0x10u, 1u, 0);
        if (!p_flags || ((*p_flags) & 0x40u) == 0u) continue;
        if (!skyrecom_memory_is_readable(item_s, 1u)) continue;
        const char* mname = (const char*)guest_to_host(item_s);
        char safe_name[48];
        size_t n = 0;
        while (n + 1 < sizeof(safe_name) && skyrecom_memory_is_readable(item_s + (uint32_t)n, 1u)) {
            char ch = mname[n];
            safe_name[n] = ch;
            if (ch == '\0') break;
            n++;
        }
        safe_name[n] = '\0';
        if (menu_name_icase_eq(safe_name, menu_name)) return 1;
    }
    return 0;
}

int skyrecom_input_get_control_profile(void) {
    if (g_mem_base == 0) return 0;
    const uint32_t* p_mm = (const uint32_t*)guest_to_host_checked(0x012E3548u, 4u, 0);
    if (!p_mm) return 0;
    uint32_t mm_va = *p_mm;
    if (mm_va < 0x00400000u || mm_va >= 0xF0000000u) return 0;
    const uint32_t* p_sz  = (const uint32_t*)guest_to_host_checked(mm_va + 0xA8u, 4u, 0);
    const uint32_t* p_ent = (const uint32_t*)guest_to_host_checked(mm_va + 0xBCu, 4u, 0);
    if (!p_sz || !p_ent) return 0;
    uint32_t tbl_size = *p_sz;
    uint32_t entries  = *p_ent;
    if (!entries || tbl_size == 0u || tbl_size > 2048u) return 0;
    if (!skyrecom_memory_is_readable(entries, tbl_size * 0x10u)) return 0;

    int best = 0; /* Priority: Lockpick(3) > Craft(2) > Inventory(1) > Gameplay(0) */
    for (uint32_t i = 0; i < tbl_size; ++i) {
        const uint32_t* ent = (const uint32_t*)guest_to_host(entries + i * 0x10u);
        uint32_t item_s   = ent[0];
        uint32_t imenu_va = ent[1];
        uint32_t next_va  = ent[3];
        if (next_va == 0u || imenu_va == 0u || item_s < 0x00400000u) continue;
        const uint8_t* p_flags = (const uint8_t*)guest_to_host_checked(imenu_va + 0x10u, 1u, 0);
        if (!p_flags || ((*p_flags) & 0x40u) == 0u) continue;
        if (!skyrecom_memory_is_readable(item_s, 1u)) continue;
        const char* mname = (const char*)guest_to_host(item_s);
        char safe_name[48];
        size_t n = 0;
        while (n + 1 < sizeof(safe_name) && skyrecom_memory_is_readable(item_s + (uint32_t)n, 1u)) {
            char ch = mname[n];
            safe_name[n] = ch;
            if (ch == '\0') break;
            n++;
        }
        safe_name[n] = '\0';
        if (menu_name_icase_eq(safe_name, "Lockpicking Menu") || menu_name_icase_eq(safe_name, "LockpickingMenu")) {
            return 3; /* Highest priority */
        }
        if (menu_name_icase_eq(safe_name, "Crafting Menu") || menu_name_icase_eq(safe_name, "CraftingMenu")) {
            if (best < 2) best = 2;
        } else if (menu_name_icase_eq(safe_name, "InventoryMenu") ||
                   menu_name_icase_eq(safe_name, "MagicMenu") ||
                   menu_name_icase_eq(safe_name, "ContainerMenu") ||
                   menu_name_icase_eq(safe_name, "BarterMenu") ||
                   menu_name_icase_eq(safe_name, "GiftMenu") ||
                   menu_name_icase_eq(safe_name, "FavoritesMenu")) {
            if (best < 1) best = 1;
        }
    }
    return best;
}

void skyrecom_input_set_touch_mouse_mode(int active) {
    int want = active ? 1 : 0;
    if (want && !skyrecom_input_is_cursor_menu_open()) {
        want = 0;
    }
    int prev = __atomic_exchange_n(&s_touch_mouse_active, want, __ATOMIC_ACQ_REL);
    if (want != prev || want == 0) {
        sync_guest_gamepad_enable(want ? 0 : 1);
    }
}

int skyrecom_input_is_touch_mouse_mode(void) {
    return __atomic_load_n(&s_touch_mouse_active, __ATOMIC_ACQUIRE) ? 1 : 0;
}

int skyrecom_input_get_menu_cursor_norm(float* out_nx, float* out_ny) {
    if (!out_nx || !out_ny || g_mem_base == 0) return 0;
    /* TESV.exe 1.9.32.0: g_menuCursor (0x01B2E974) -> cursorPosX(+0x04), cursorPosY(+0x08), screenW(+0x10), screenH(+0x14) */
    const uint32_t* p_mc = (const uint32_t*)guest_to_host_checked(0x01B2E974u, 4u, 0);
    if (!p_mc || *p_mc < 0x00400000u || *p_mc >= 0xF0000000u) return 0;
    uint32_t mc_va = *p_mc;
    if (!skyrecom_memory_is_readable(mc_va, 0x1Cu)) return 0;
    const float* mf = (const float*)guest_to_host(mc_va);
    float cx = mf[1]; /* +0x04 */
    float cy = mf[2]; /* +0x08 */
    float sw = mf[4]; /* +0x10 */
    float sh = mf[5]; /* +0x14 */
    if (!(sw > 16.0f && sw <= 8192.0f && sh > 16.0f && sh <= 8192.0f)) {
        if (skyrecom_memory_is_readable(0x012CF5B0u, 8u)) {
            sw = (float)(*(const uint32_t*)guest_to_host(0x012CF5B0u));
            sh = (float)(*(const uint32_t*)guest_to_host(0x012CF5B4u));
        }
        if (!(sw > 16.0f && sh > 16.0f)) { sw = 1280.0f; sh = 720.0f; }
    }
    float nx = cx / sw;
    float ny = cy / sh;
    if (nx < 0.0f) nx = 0.0f; else if (nx > 1.0f) nx = 1.0f;
    if (ny < 0.0f) ny = 0.0f; else if (ny > 1.0f) ny = 1.0f;
    *out_nx = nx;
    *out_ny = ny;
    return 1;
}

void skyrecom_input_set_map_menu_open(int is_open) {
    __atomic_store_n(&s_map_menu_open, is_open ? 1 : 0, __ATOMIC_RELEASE);
}

int skyrecom_input_is_map_menu_open(void) {
    if (__atomic_load_n(&s_map_menu_open, __ATOMIC_ACQUIRE)) return 1;
    return skyrecom_input_is_named_menu_open("MapMenu");
}

void skyrecom_input_mouse_delta(int32_t dx, int32_t dy, int32_t dz, uint8_t button_mask) {
    in_lock();
    ensure_init_locked();
    s_mouse_dx += dx;
    s_mouse_dy += dy;
    s_mouse_dz += dz;
    for (int i = 0; i < 8; ++i) {
        s_mouse_buttons[i] = (button_mask & (1u << i)) ? 0x80u : 0x00u;
    }
    in_unlock();
}

void skyrecom_input_set_mouse_button(int btn_idx, int pressed) {
    if (btn_idx < 0 || btn_idx >= 8) return;
    in_lock();
    ensure_init_locked();
    s_mouse_buttons[btn_idx] = pressed ? 0x80u : 0x00u;
    in_unlock();
}

void skyrecom_input_touch_camera_delta(int32_t dx, int32_t dy) {
    if (dx != 0) __atomic_fetch_add(&s_touch_cam_dx, dx, __ATOMIC_RELAXED);
    if (dy != 0) __atomic_fetch_add(&s_touch_cam_dy, dy, __ATOMIC_RELAXED);
    if (dx != 0 || dy != 0) {
        touch_cam_record_packet_timing();
        __atomic_store_n(&s_mouse_look_active, 1, __ATOMIC_RELEASE);
    }
}

void skyrecom_input_consume_touch_camera_delta(int32_t* out_dx, int32_t* out_dy) {
    int32_t dx = __atomic_exchange_n(&s_touch_cam_dx, 0, __ATOMIC_ACQ_REL);
    int32_t dy = __atomic_exchange_n(&s_touch_cam_dy, 0, __ATOMIC_ACQ_REL);
    if (out_dx) *out_dx = dx;
    if (out_dy) *out_dy = dy;
}

void skyrecom_input_native_touch_camera_rad(float dyaw_rad, float dpitch_rad) {
    if (dyaw_rad < -6.283185f) dyaw_rad = -6.283185f;
    if (dyaw_rad >  6.283185f) dyaw_rad =  6.283185f;
    if (dpitch_rad < -3.141593f) dpitch_rad = -3.141593f;
    if (dpitch_rad >  3.141593f) dpitch_rad =  3.141593f;
    int32_t uy = (int32_t)(dyaw_rad * 1000000.0f);
    int32_t up = (int32_t)(dpitch_rad * 1000000.0f);
    if (uy != 0) __atomic_fetch_add(&s_native_cam_dyaw_urad, uy, __ATOMIC_RELAXED);
    if (up != 0) __atomic_fetch_add(&s_native_cam_dpitch_urad, up, __ATOMIC_RELAXED);
    if (uy != 0 || up != 0) {
        touch_cam_record_packet_timing();
        __atomic_store_n(&s_mouse_look_active, 1, __ATOMIC_RELEASE);
    }
}

void skyrecom_input_consume_native_touch_camera_rad(float* out_dyaw, float* out_dpitch) {
    int32_t uy = __atomic_exchange_n(&s_native_cam_dyaw_urad, 0, __ATOMIC_ACQ_REL);
    int32_t up = __atomic_exchange_n(&s_native_cam_dpitch_urad, 0, __ATOMIC_ACQ_REL);
    if (out_dyaw)   *out_dyaw   = (float)uy * 1.0e-6f;
    if (out_dpitch) *out_dpitch = (float)up * 1.0e-6f;
}

void skyrecom_input_set_touch_camera_finger_down(int down) {
    __atomic_store_n(&s_touch_cam_finger_down, down ? 1 : 0, __ATOMIC_RELEASE);
    if (down) {
        __atomic_store_n(&s_touch_cam_last_pkt_ns, input_monotonic_ns(), __ATOMIC_RELEASE);
    }
}

int skyrecom_input_is_touch_camera_finger_down(void) {
    return __atomic_load_n(&s_touch_cam_finger_down, __ATOMIC_ACQUIRE) ? 1 : 0;
}

float skyrecom_input_get_touch_camera_pkt_dt_sec(void) {
    uint32_t us = __atomic_load_n(&s_touch_cam_pkt_dt_us, __ATOMIC_RELAXED);
    if (us < 2000u) us = 2000u;
    if (us > 25000u) us = 25000u;
    return (float)us * 1.0e-6f;
}

float skyrecom_input_get_touch_camera_idle_sec(void) {
    uint64_t last = __atomic_load_n(&s_touch_cam_last_pkt_ns, __ATOMIC_ACQUIRE);
    if (last == 0ULL) return 1.0f;
    uint64_t now = input_monotonic_ns();
    if (now <= last) return 0.0f;
    uint64_t diff_ns = now - last;
    if (diff_ns > 1000000000ULL) return 1.0f;
    return (float)diff_ns * 1.0e-9f;
}

int skyrecom_input_has_right_stick_deflection(void) {
    int deflected = 0;
    in_lock();
    ensure_init_locked();
    if (s_virt.enabled && (abs((int)s_virt.rx) > 3000 || abs((int)s_virt.ry) > 3000)) {
        deflected = 1;
    } else {
        int pslot = select_primary_phys_slot_locked();
        if (pslot >= 0 && (abs((int)s_phys[pslot].rx) > 4500 || abs((int)s_phys[pslot].ry) > 4500)) {
            deflected = 1;
        }
    }
    in_unlock();
    return deflected;
}

int skyrecom_input_is_mouse_look_active(void) {
    return __atomic_load_n(&s_mouse_look_active, __ATOMIC_ACQUIRE) ? 1 : 0;
}

static inline uint32_t di8_arg32(int idx) {
    uint32_t* p = (uint32_t*)guest_to_host(g_esp + 4u + (uint32_t)idx * 4u);
    return p ? *p : 0u;
}

static inline void di8_ret_stdcall(uint32_t val, int nargs) {
    g_eax = val;
    g_esp += 4u + (uint32_t)(nargs * 4);
}

static di8_guest_obj_t* di8_lookup_obj(uint32_t obj_va) {
    if (!obj_va) return NULL;
    di8_guest_obj_t* o = (di8_guest_obj_t*)guest_to_host_checked(obj_va, sizeof(di8_guest_obj_t), 1);
    if (!o || o->magic != SKYRECOM_DI8_MAGIC) return NULL;
    return o;
}

static uint32_t di8_alloc_obj_locked(uint32_t kind, uint32_t vtbl_va) {
    if (!s_di8_arena_va) return 0u;
    for (uint32_t i = 0; i < SKYRECOM_DI8_MAX_OBJS; ++i) {
        if (!s_di8_obj_in_use[i]) {
            uint32_t va = s_di8_arena_va + 0x1000u + i * 64u;
            di8_guest_obj_t* o = (di8_guest_obj_t*)guest_to_host_checked(va, sizeof(di8_guest_obj_t), 1);
            if (!o) return 0u;
            memset(o, 0, sizeof(*o));
            o->vtbl_va = vtbl_va;
            o->magic = SKYRECOM_DI8_MAGIC;
            o->kind = kind;
            o->ref_count = 1u;
            o->buffer_size = 16u;
            s_di8_obj_in_use[i] = 1u;
            return va;
        }
    }
    return 0u;
}

/* Shared IUnknown thunks */
static void di8_QueryInterface(void) {
    uint32_t this_va = di8_arg32(0);
    uint32_t riid_va = di8_arg32(1);
    uint32_t ppv_va  = di8_arg32(2);
    uint32_t* ppv = (uint32_t*)guest_to_host_checked(ppv_va, 4u, 1);
    if (!ppv) { di8_ret_stdcall(DI_E_POINTER, 3); return; }
    *ppv = 0u;
    di8_guest_obj_t* o = di8_lookup_obj(this_va);
    const uint8_t* riid = (const uint8_t*)guest_to_host_checked(riid_va, 16u, 0);
    if (!o || !riid) { di8_ret_stdcall(DI_E_INVALIDARG, 3); return; }
    int match = (memcmp(riid, k_guid_iunknown, 16) == 0) ||
                (o->kind == SKYRECOM_DI8_KIND_ROOT && memcmp(riid, k_guid_idirectinput8a, 16) == 0) ||
                (o->kind != SKYRECOM_DI8_KIND_ROOT && memcmp(riid, k_guid_idirectinputdevice8a, 16) == 0);
    if (match) {
        o->ref_count++;
        *ppv = this_va;
        di8_ret_stdcall(DI_OK, 3);
    } else {
        di8_ret_stdcall(DI_E_NOINTERFACE, 3);
    }
}

static void di8_AddRef(void) {
    di8_guest_obj_t* o = di8_lookup_obj(di8_arg32(0));
    uint32_t rc = o ? ++o->ref_count : 0u;
    di8_ret_stdcall(rc, 1);
}

static void di8_Release(void) {
    uint32_t this_va = di8_arg32(0);
    in_lock();
    di8_guest_obj_t* o = di8_lookup_obj(this_va);
    uint32_t rc = 0u;
    if (o && o->ref_count > 0u) {
        rc = --o->ref_count;
        if (rc == 0u) {
            o->magic = 0u;
            if (s_di8_arena_va && this_va >= s_di8_arena_va + 0x1000u) {
                uint32_t idx = (this_va - (s_di8_arena_va + 0x1000u)) / 64u;
                if (idx < SKYRECOM_DI8_MAX_OBJS) s_di8_obj_in_use[idx] = 0u;
            }
        }
    }
    in_unlock();
    di8_ret_stdcall(rc, 1);
}

/* IDirectInput8A methods */
static void di8_root_CreateDevice(void) {
    uint32_t this_va = di8_arg32(0);
    uint32_t guid_va = di8_arg32(1);
    uint32_t out_va  = di8_arg32(2);
    uint32_t* ppv = (uint32_t*)guest_to_host_checked(out_va, 4u, 1);
    if (!ppv) { di8_ret_stdcall(DI_E_POINTER, 4); return; }
    *ppv = 0u;
    if (!di8_lookup_obj(this_va)) { di8_ret_stdcall(DI_E_INVALIDARG, 4); return; }
    const uint8_t* g = (const uint8_t*)guest_to_host_checked(guid_va, 16u, 0);
    if (!g) { di8_ret_stdcall(DI_E_INVALIDARG, 4); return; }

    uint32_t kind = 0u;
    if (memcmp(g, k_guid_sys_keyboard, 16) == 0) kind = SKYRECOM_DI8_KIND_KBD;
    else if (memcmp(g, k_guid_sys_mouse, 16) == 0) kind = SKYRECOM_DI8_KIND_MOUSE;
    else { di8_ret_stdcall(DIERR_DEVICENOTREG, 4); return; }

    in_lock();
    uint32_t dev_va = di8_alloc_obj_locked(kind, s_di8_vtbl_dev_va);
    in_unlock();
    if (!dev_va) { di8_ret_stdcall(0x8007000Eu /* E_OUTOFMEMORY */, 4); return; }
    *ppv = dev_va;
    di8_ret_stdcall(DI_OK, 4);
}

static void di8_root_EnumDevices(void)            { di8_ret_stdcall(DI_OK, 5); }
static void di8_root_GetDeviceStatus(void) {
    const uint8_t* g = (const uint8_t*)guest_to_host_checked(di8_arg32(1), 16u, 0);
    uint32_t hr = (g && (memcmp(g, k_guid_sys_keyboard, 16) == 0 || memcmp(g, k_guid_sys_mouse, 16) == 0))
                  ? DI_OK : DI_NOTATTACHED;
    di8_ret_stdcall(hr, 2);
}
static void di8_root_RunControlPanel(void)        { di8_ret_stdcall(DI_OK, 3); }
static void di8_root_Initialize(void)             { di8_ret_stdcall(DI_OK, 3); }
static void di8_root_FindDevice(void)             { di8_ret_stdcall(DIERR_OBJECTNOTFOUND, 4); }
static void di8_root_EnumDevicesBySemantics(void) { di8_ret_stdcall(DI_OK, 6); }
static void di8_root_ConfigureDevices(void)       { di8_ret_stdcall(DI_E_NOTIMPL, 5); }

/* IDirectInputDevice8A methods */
static void di8_dev_GetCapabilities(void) {
    di8_guest_obj_t* o = di8_lookup_obj(di8_arg32(0));
    uint32_t* caps = (uint32_t*)guest_to_host_checked(di8_arg32(1), 44u, 1);
    if (!o || !caps) { di8_ret_stdcall(DI_E_INVALIDARG, 2); return; }
    uint32_t sz = caps[0];
    if (sz >= 44u) {
        memset(caps + 1, 0, 40u);
        caps[1] = 1u; /* DIDC_ATTACHED */
        caps[2] = (o->kind == SKYRECOM_DI8_KIND_KBD) ? 0x00000413u : 0x00000112u;
        caps[3] = (o->kind == SKYRECOM_DI8_KIND_KBD) ? 0u : 3u;   /* dwAxes */
        caps[4] = (o->kind == SKYRECOM_DI8_KIND_KBD) ? 128u : 8u; /* dwButtons */
    }
    di8_ret_stdcall(DI_OK, 2);
}
static void di8_dev_EnumObjects(void) { di8_ret_stdcall(DI_OK, 4); }
static void di8_dev_GetProperty(void) {
    di8_guest_obj_t* o = di8_lookup_obj(di8_arg32(0));
    uint32_t prop_id = di8_arg32(1);
    uint32_t* hdr = (uint32_t*)guest_to_host_checked(di8_arg32(2), 20u, 1);
    if (!o || !hdr) { di8_ret_stdcall(DI_E_INVALIDARG, 3); return; }
    if (prop_id == 1u /* DIPROP_BUFFERSIZE */) hdr[4] = o->buffer_size;
    di8_ret_stdcall(DI_OK, 3);
}
static void di8_dev_SetProperty(void) {
    di8_guest_obj_t* o = di8_lookup_obj(di8_arg32(0));
    uint32_t prop_id = di8_arg32(1);
    const uint32_t* hdr = (const uint32_t*)guest_to_host_checked(di8_arg32(2), 20u, 0);
    if (!o || !hdr) { di8_ret_stdcall(DI_E_INVALIDARG, 3); return; }
    if (prop_id == 1u /* DIPROP_BUFFERSIZE */) {
        o->buffer_size = hdr[4];
    }
    di8_ret_stdcall(DI_OK, 3);
}
static void di8_dev_Acquire(void) {
    di8_guest_obj_t* o = di8_lookup_obj(di8_arg32(0));
    if (!o) { di8_ret_stdcall(DI_E_INVALIDARG, 1); return; }
    o->acquired = 1u;
    di8_ret_stdcall(DI_OK, 1);
}
static void di8_dev_Unacquire(void) {
    di8_guest_obj_t* o = di8_lookup_obj(di8_arg32(0));
    if (!o) { di8_ret_stdcall(DI_E_INVALIDARG, 1); return; }
    o->acquired = 0u;
    di8_ret_stdcall(DI_OK, 1);
}
static void di8_dev_GetDeviceState(void) {
    di8_guest_obj_t* o = di8_lookup_obj(di8_arg32(0));
    uint32_t cb_data = di8_arg32(1);
    uint8_t* dst = (uint8_t*)guest_to_host_checked(di8_arg32(2), cb_data, 1);
    if (!o || !dst || cb_data == 0u) { di8_ret_stdcall(DI_E_INVALIDARG, 3); return; }
    in_lock();
    memset(dst, 0, cb_data);
    if (o->kind == SKYRECOM_DI8_KIND_KBD) {
        uint32_t n = (cb_data < 256u) ? cb_data : 256u;
        memcpy(dst, s_kb_state, n);
    } else if (o->kind == SKYRECOM_DI8_KIND_MOUSE && cb_data >= 16u) {
        int32_t* axes = (int32_t*)dst;
        axes[0] = s_mouse_dx;
        axes[1] = s_mouse_dy;
        axes[2] = s_mouse_dz;
        s_mouse_dx = 0; s_mouse_dy = 0; s_mouse_dz = 0;
        uint32_t nb = (cb_data >= 20u) ? 8u : 4u;
        memcpy(dst + 12u, s_mouse_buttons, nb);
    }
    in_unlock();
    di8_ret_stdcall(DI_OK, 3);
}
static void di8_dev_GetDeviceData(void) {
    di8_guest_obj_t* o = di8_lookup_obj(di8_arg32(0));
    uint32_t cb_obj = di8_arg32(1);
    uint32_t rgdod_va = di8_arg32(2);
    uint32_t* pdw_inout = (uint32_t*)guest_to_host_checked(di8_arg32(3), 4u, 1);
    uint32_t flags = di8_arg32(4);
    if (!pdw_inout) { di8_ret_stdcall(DI_E_POINTER, 5); return; }
    if (!o || cb_obj < 16u || cb_obj > 32u) {
        *pdw_inout = 0u;
        di8_ret_stdcall(DI_E_INVALIDARG, 5);
        return;
    }
    uint32_t max_items = *pdw_inout;
    uint32_t out_cnt = 0u;
    in_lock();
    if (o->kind == SKYRECOM_DI8_KIND_KBD) {
        uint32_t cur = s_kb_q_head;
        while (cur != s_kb_q_tail && out_cnt < max_items) {
            if (rgdod_va != 0u) {
                uint8_t* slot = (uint8_t*)guest_to_host_checked(rgdod_va + out_cnt * cb_obj, cb_obj, 1);
                if (!slot) break;
                memset(slot, 0, cb_obj);
                uint32_t cp = (cb_obj < sizeof(di8_object_data_t)) ? cb_obj : (uint32_t)sizeof(di8_object_data_t);
                memcpy(slot, &s_kb_queue[cur], cp);
            }
            cur = (cur + 1u) % SKYRECOM_DI8_QUEUE_CAP;
            out_cnt++;
        }
        if ((flags & 1u /* DIGDD_PEEK */) == 0u) {
            s_kb_q_head = cur;
        }
    }
    in_unlock();
    *pdw_inout = out_cnt;
    di8_ret_stdcall(DI_OK, 5);
}
static void di8_dev_SetDataFormat(void)         { di8_ret_stdcall(DI_OK, 2); }
static void di8_dev_SetEventNotification(void)  { di8_ret_stdcall(DI_OK, 2); }
static void di8_dev_SetCooperativeLevel(void) {
    di8_guest_obj_t* o = di8_lookup_obj(di8_arg32(0));
    if (o) {
        o->coop_hwnd = di8_arg32(1);
        o->coop_flags = di8_arg32(2);
    }
    di8_ret_stdcall(DI_OK, 3);
}
static void di8_dev_GetObjectInfo(void)             { di8_ret_stdcall(DI_E_NOTIMPL, 4); }
static void di8_dev_GetDeviceInfo(void)             { di8_ret_stdcall(DI_OK, 2); }
static void di8_dev_RunControlPanel(void)           { di8_ret_stdcall(DI_OK, 3); }
static void di8_dev_Initialize(void)                { di8_ret_stdcall(DI_OK, 4); }
static void di8_dev_CreateEffect(void)              { di8_ret_stdcall(DI_E_NOTIMPL, 5); }
static void di8_dev_EnumEffects(void)               { di8_ret_stdcall(DI_OK, 4); }
static void di8_dev_GetEffectInfo(void)             { di8_ret_stdcall(DI_E_NOTIMPL, 3); }
static void di8_dev_GetForceFeedbackState(void)     { di8_ret_stdcall(DI_OK, 2); }
static void di8_dev_SendForceFeedbackCommand(void)  { di8_ret_stdcall(DI_OK, 2); }
static void di8_dev_EnumCreatedEffectObjects(void)  { di8_ret_stdcall(DI_OK, 4); }
static void di8_dev_Escape(void)                    { di8_ret_stdcall(DI_E_NOTIMPL, 2); }
static void di8_dev_Poll(void)                      { di8_ret_stdcall(DI_NOEFFECT, 1); }
static void di8_dev_SendDeviceData(void)            { di8_ret_stdcall(DI_OK, 5); }
static void di8_dev_EnumEffectsInFile(void)         { di8_ret_stdcall(DI_OK, 5); }
static void di8_dev_WriteEffectToFile(void)         { di8_ret_stdcall(DI_E_NOTIMPL, 5); }
static void di8_dev_BuildActionMap(void)            { di8_ret_stdcall(DI_E_NOTIMPL, 4); }
static void di8_dev_SetActionMap(void)              { di8_ret_stdcall(DI_E_NOTIMPL, 4); }
static void di8_dev_GetImageInfo(void)              { di8_ret_stdcall(DI_E_NOTIMPL, 2); }

static const recomp_func_t s_di8_root_vtbl[] = {
    di8_QueryInterface, di8_AddRef, di8_Release,
    di8_root_CreateDevice, di8_root_EnumDevices, di8_root_GetDeviceStatus,
    di8_root_RunControlPanel, di8_root_Initialize, di8_root_FindDevice,
    di8_root_EnumDevicesBySemantics, di8_root_ConfigureDevices
};

static const recomp_func_t s_di8_dev_vtbl[] = {
    di8_QueryInterface, di8_AddRef, di8_Release,
    di8_dev_GetCapabilities, di8_dev_EnumObjects, di8_dev_GetProperty,
    di8_dev_SetProperty, di8_dev_Acquire, di8_dev_Unacquire,
    di8_dev_GetDeviceState, di8_dev_GetDeviceData, di8_dev_SetDataFormat,
    di8_dev_SetEventNotification, di8_dev_SetCooperativeLevel, di8_dev_GetObjectInfo,
    di8_dev_GetDeviceInfo, di8_dev_RunControlPanel, di8_dev_Initialize,
    di8_dev_CreateEffect, di8_dev_EnumEffects, di8_dev_GetEffectInfo,
    di8_dev_GetForceFeedbackState, di8_dev_SendForceFeedbackCommand, di8_dev_EnumCreatedEffectObjects,
    di8_dev_Escape, di8_dev_Poll, di8_dev_SendDeviceData,
    di8_dev_EnumEffectsInFile, di8_dev_WriteEffectToFile, di8_dev_BuildActionMap,
    di8_dev_SetActionMap, di8_dev_GetImageInfo
};

static int di8_ensure_ready_locked(void) {
    if (s_di8_arena_va != 0u && s_di8_thunks_ready) return 1;
    if (s_di8_arena_va == 0u) {
        s_di8_arena_va = skyrecom_virtual_alloc(0u, 0x10000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (!s_di8_arena_va) return 0;
        s_di8_vtbl_root_va = s_di8_arena_va;
        s_di8_vtbl_dev_va  = s_di8_arena_va + 0x200u;
    }
    uint32_t* rv = (uint32_t*)guest_to_host_checked(s_di8_vtbl_root_va, sizeof(s_di8_root_vtbl), 1);
    uint32_t* dv = (uint32_t*)guest_to_host_checked(s_di8_vtbl_dev_va, sizeof(s_di8_dev_vtbl), 1);
    if (!rv || !dv) return 0;

    uint32_t thunk_va = SKYRECOM_DI8_THUNK_BASE;
    for (size_t i = 0; i < sizeof(s_di8_root_vtbl) / sizeof(s_di8_root_vtbl[0]); ++i) {
        if (skyrecom_dispatcher_register_import(thunk_va, s_di8_root_vtbl[i]) != 0) return 0;
        rv[i] = thunk_va;
        thunk_va += 4u;
    }
    for (size_t i = 0; i < sizeof(s_di8_dev_vtbl) / sizeof(s_di8_dev_vtbl[0]); ++i) {
        if (skyrecom_dispatcher_register_import(thunk_va, s_di8_dev_vtbl[i]) != 0) return 0;
        dv[i] = thunk_va;
        thunk_va += 4u;
    }
    s_di8_thunks_ready = 1;
    return 1;
}

uint32_t skyrecom_input_dinput8_create(uint32_t hinst, uint32_t dw_version,
                                       uint32_t riid_va, uint32_t ppv_out_va, uint32_t punk_outer) {
    (void)hinst; (void)riid_va; (void)punk_outer;
    uint32_t* ppv = (uint32_t*)guest_to_host_checked(ppv_out_va, 4u, 1);
    if (!ppv) return DI_E_POINTER;
    *ppv = 0u;
    if (dw_version != 0x0800u) return DIERR_OLDDIRECTINPUTVERSION;

    in_lock();
    ensure_init_locked();
    if (!di8_ensure_ready_locked()) {
        in_unlock();
        return 0x8007000Eu /* E_OUTOFMEMORY */;
    }
    uint32_t root_va = di8_alloc_obj_locked(SKYRECOM_DI8_KIND_ROOT, s_di8_vtbl_root_va);
    in_unlock();
    if (!root_va) return 0x8007000Eu;
    *ppv = root_va;
    return DI_OK;
}
