#ifndef SKYRECOM_INPUT_H
#define SKYRECOM_INPUT_H

#include "types.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Canonical Win32 XInput 1.3 (x86 32-bit) ABI Structs & Bitmasks
 * ============================================================================ */

#define SKYRECOM_XINPUT_GAMEPAD_DPAD_UP        0x0001u
#define SKYRECOM_XINPUT_GAMEPAD_DPAD_DOWN      0x0002u
#define SKYRECOM_XINPUT_GAMEPAD_DPAD_LEFT      0x0004u
#define SKYRECOM_XINPUT_GAMEPAD_DPAD_RIGHT     0x0008u
#define SKYRECOM_XINPUT_GAMEPAD_START          0x0010u
#define SKYRECOM_XINPUT_GAMEPAD_BACK           0x0020u
#define SKYRECOM_XINPUT_GAMEPAD_LEFT_THUMB     0x0040u
#define SKYRECOM_XINPUT_GAMEPAD_RIGHT_THUMB    0x0080u
#define SKYRECOM_XINPUT_GAMEPAD_LEFT_SHOULDER  0x0100u
#define SKYRECOM_XINPUT_GAMEPAD_RIGHT_SHOULDER 0x0200u
#define SKYRECOM_XINPUT_GAMEPAD_A              0x1000u
#define SKYRECOM_XINPUT_GAMEPAD_B              0x2000u
#define SKYRECOM_XINPUT_GAMEPAD_X              0x4000u
#define SKYRECOM_XINPUT_GAMEPAD_Y              0x8000u

#define SKYRECOM_ERROR_SUCCESS                 0u
#define SKYRECOM_ERROR_DEVICE_NOT_CONNECTED    1167u

#define SKYRECOM_MAX_GAMEPADS 8

typedef struct {
    uint16_t wButtons;
    uint8_t  bLeftTrigger;
    uint8_t  bRightTrigger;
    int16_t  sThumbLX;
    int16_t  sThumbLY;
    int16_t  sThumbRX;
    int16_t  sThumbRY;
} SKYRECOM_XINPUT_GAMEPAD;

typedef struct {
    uint32_t                dwPacketNumber;
    SKYRECOM_XINPUT_GAMEPAD Gamepad;
} SKYRECOM_XINPUT_STATE;

typedef struct {
    uint16_t wLeftMotorSpeed;
    uint16_t wRightMotorSpeed;
} SKYRECOM_XINPUT_VIBRATION;

typedef struct {
    uint8_t                   Type;
    uint8_t                   SubType;
    uint16_t                  Flags;
    SKYRECOM_XINPUT_GAMEPAD   Gamepad;
    SKYRECOM_XINPUT_VIBRATION Vibration;
} SKYRECOM_XINPUT_CAPABILITIES;

_Static_assert(sizeof(SKYRECOM_XINPUT_GAMEPAD) == 12u,      "XINPUT_GAMEPAD must be 12 bytes");
_Static_assert(sizeof(SKYRECOM_XINPUT_STATE) == 16u,        "XINPUT_STATE must be 16 bytes");
_Static_assert(sizeof(SKYRECOM_XINPUT_VIBRATION) == 4u,     "XINPUT_VIBRATION must be 4 bytes");
_Static_assert(sizeof(SKYRECOM_XINPUT_CAPABILITIES) == 20u, "XINPUT_CAPABILITIES must be 20 bytes");

/* Canonical axis IDs passed by SDL3 physical backend */
typedef enum {
    SKYRECOM_AXIS_LX = 0,
    SKYRECOM_AXIS_LY = 1,
    SKYRECOM_AXIS_RX = 2,
    SKYRECOM_AXIS_RY = 3,
    SKYRECOM_AXIS_LT = 4,
    SKYRECOM_AXIS_RT = 5
} skyrecom_gamepad_axis_t;

/* Customizable Virtual Xbox Gamepad Elements (P3) */
typedef enum {
    SKYRECOM_VPAD_LSTICK = 0,
    SKYRECOM_VPAD_RSTICK,
    SKYRECOM_VPAD_DPAD,
    SKYRECOM_VPAD_BTN_A,
    SKYRECOM_VPAD_BTN_B,
    SKYRECOM_VPAD_BTN_X,
    SKYRECOM_VPAD_BTN_Y,
    SKYRECOM_VPAD_BTN_LB,
    SKYRECOM_VPAD_BTN_RB,
    SKYRECOM_VPAD_BTN_LT,
    SKYRECOM_VPAD_BTN_RT,
    SKYRECOM_VPAD_BTN_LS,
    SKYRECOM_VPAD_BTN_RS,
    SKYRECOM_VPAD_BTN_START,
    SKYRECOM_VPAD_BTN_BACK,
    SKYRECOM_VPAD_BTN_CONSOLE,
    SKYRECOM_VPAD_ELEM_COUNT
} skyrecom_vpad_elem_id_t;

typedef struct {
    float x;       /* normalized center X in [0.0 .. 1.0] */
    float y;       /* normalized center Y in [0.0 .. 1.0] */
    float scale;   /* element scale multiplier [0.5 .. 2.0] */
    float opacity; /* individual opacity multiplier [0.1 .. 1.0] */
    int   visible; /* 0 or 1 */
} skyrecom_vpad_elem_cfg_t;

typedef struct {
    int   virtual_enabled;        /* 0 or 1 (default 1) */
    int   auto_hide_on_physical;  /* 0 or 1 (default 1) */
    float global_opacity;         /* [0.15 .. 1.0] (default 0.65) */
    float global_scale;           /* [0.60 .. 1.50] (default 1.00) */
    float left_deadzone;          /* [0.00 .. 0.60] (default 0.20) */
    float right_deadzone;         /* [0.00 .. 0.60] (default 0.22) */
    float trigger_deadzone;       /* [0.00 .. 0.50] (default 0.10) */
    float look_sensitivity;       /* [0.30 .. 2.50] (default 1.00) */
    skyrecom_vpad_elem_cfg_t elems[SKYRECOM_VPAD_ELEM_COUNT];
} skyrecom_gamepad_config_t;

/* Lifecycle */
void skyrecom_input_init(void);
void skyrecom_input_shutdown(void);

/* Physical Controller Backend (SDL3 BT/USB + Non-Xbox HID Emulation + Remapper) */
#define SKYRECOM_PHYS_BTN_COUNT    16
#define SKYRECOM_XINPUT_VIRTUAL_LT 0x00010000u
#define SKYRECOM_XINPUT_VIRTUAL_RT 0x00020000u

#define SKYRECOM_BUTTON_ICONS_AUTO        0
#define SKYRECOM_BUTTON_ICONS_XBOX        1
#define SKYRECOM_BUTTON_ICONS_PLAYSTATION 2
#define SKYRECOM_BUTTON_ICONS_NINTENDO    3
#define SKYRECOM_BUTTON_ICONS_XBOX_CUSTOM 4

/* Resolved injected asset theme: 0=vanilla/stock Xbox (no override), 1=playstation, 2=nintendo, 3=xbox_custom */
#define SKYRECOM_ICON_THEME_XBOX          0
#define SKYRECOM_ICON_THEME_PLAYSTATION   1
#define SKYRECOM_ICON_THEME_NINTENDO      2
#define SKYRECOM_ICON_THEME_XBOX_CUSTOM   3

int  skyrecom_input_physical_connect(uint32_t instance_id, const char* name);
void skyrecom_input_physical_set_is_playstation(uint32_t instance_id, int is_ps);
void skyrecom_input_physical_set_is_nintendo(uint32_t instance_id, int is_nintendo);
void skyrecom_input_physical_disconnect(uint32_t instance_id);
void skyrecom_input_physical_set_button(uint32_t instance_id, uint16_t xinput_mask, int pressed);
void skyrecom_input_physical_set_logical_button(uint32_t instance_id, int logical_btn, int pressed);
void skyrecom_input_set_phys_button_map(const uint32_t map[SKYRECOM_PHYS_BTN_COUNT]);
void skyrecom_input_reset_phys_button_map(void);
void skyrecom_input_set_preferred_physical(const char* name_or_key, int lock_always);
void skyrecom_input_set_button_icons_mode(int mode);
void skyrecom_input_set_initial_ps_hint(int is_ps);
void skyrecom_input_set_initial_icon_hint(int theme);
int  skyrecom_input_get_button_icons_mode(void);
int  skyrecom_input_get_resolved_icon_theme(void);
int  skyrecom_input_should_use_ps_icons(void);
void skyrecom_input_physical_set_axis(uint32_t instance_id, skyrecom_gamepad_axis_t axis, int16_t raw_sdl_value);
void skyrecom_input_physical_set_trigger_signed(uint32_t instance_id, int is_rt, int16_t raw_sdl_value);
int  skyrecom_input_has_physical_gamepad(void);
int  skyrecom_input_get_physical_count(void);
int  skyrecom_input_get_primary_physical_slot(void);
uint32_t skyrecom_input_get_slot_instance_id(uint32_t slot);
int  skyrecom_input_get_slot_info(uint32_t slot, uint32_t* out_instance_id,
                                  char* out_name, size_t name_cap,
                                  int* out_is_ps, int* out_is_nin);
uint32_t skyrecom_input_get_session_gen(void);

/* Virtual Touch Xbox Gamepad Backend (P3) */
void skyrecom_input_virtual_set_enabled(int enabled);
int  skyrecom_input_virtual_is_enabled(void);
void skyrecom_input_virtual_set_state(uint16_t buttons, uint8_t lt, uint8_t rt,
                                      int16_t lx, int16_t ly, int16_t rx, int16_t ry);
void skyrecom_input_virtual_clear(void);

/* Focus loss / pause release (clears all buttons, sticks, triggers, and stops rumble) */
void skyrecom_input_release_all_on_focus_lost(void);

/* Win32 XInput 1.3 queries (called by win32_imports.c IAT bridges) */
uint32_t skyrecom_input_xinput_get_state(uint32_t user_index, SKYRECOM_XINPUT_STATE* out_state);
uint32_t skyrecom_input_xinput_get_capabilities(uint32_t user_index, uint32_t flags, SKYRECOM_XINPUT_CAPABILITIES* out_caps);
uint32_t skyrecom_input_xinput_set_state(uint32_t user_index, const SKYRECOM_XINPUT_VIBRATION* vib);

/* Host SDL3 rumble poller: returns 1 if rumble state changed for slot */
int skyrecom_input_consume_rumble(uint32_t slot, uint16_t* out_left, uint16_t* out_right);

/* DirectInput8 Keyboard & Mouse state feeders (DIK scancodes & relative mouse deltas) */
void     skyrecom_input_key_event(uint8_t dik_scancode, int pressed);
void     skyrecom_input_key_tap(uint8_t dik_scancode);
int      skyrecom_input_is_dx_key_pressed(uint32_t dx_key);
uint16_t skyrecom_input_get_vk_state(int vk);
void     skyrecom_input_get_keyboard_state(uint8_t out_256[256]);
void     skyrecom_input_set_key_disabled(uint32_t dx_key, int disabled);
int      skyrecom_input_is_key_disabled(uint32_t dx_key);
/* SKSE MCM Input.StartRemapMode capture (physical gamepad, virtual overlay, keyboard, mouse -> DX ScanCode) */
typedef void (*skyrecom_remap_cb_t)(uint32_t dx_scancode, void* userdata);
void     skyrecom_input_start_remap_mode(skyrecom_remap_cb_t cb, void* userdata);
void     skyrecom_input_cancel_remap_mode(void);
int      skyrecom_input_is_remap_mode_active(void);
void     skyrecom_input_unicode_char(uint16_t codepoint);
uint16_t skyrecom_input_pop_unicode_char(void);
int      skyrecom_input_is_text_input_active(void);
int      skyrecom_input_is_cursor_menu_open(void);
int      skyrecom_input_is_named_menu_open(const char* menu_name);
/* Active control profile: 0=Gameplay, 1=Inventory/Magic/Container/Barter/Gift/Favorites, 2=Craft, 3=Lockpick */
int      skyrecom_input_get_control_profile(void);
void     skyrecom_input_set_touch_mouse_mode(int active);
int      skyrecom_input_is_touch_mouse_mode(void);
int      skyrecom_input_get_menu_cursor_norm(float* out_nx, float* out_ny);
void     skyrecom_input_set_map_menu_open(int is_open);
int      skyrecom_input_is_map_menu_open(void);
void     skyrecom_input_mouse_delta(int32_t dx, int32_t dy, int32_t dz, uint8_t button_mask);
void     skyrecom_input_set_mouse_button(int btn_idx, int pressed);
/* Lock-free touchscreen mouse-look camera feed (works side-by-side with gamepad without cursor) */
void     skyrecom_input_touch_camera_delta(int32_t dx, int32_t dy);
void     skyrecom_input_consume_touch_camera_delta(int32_t* out_dx, int32_t* out_dy);
/* Lock-free native mobile touch camera angle feed in exact radians (zero mouse/analog emulation) */
void     skyrecom_input_native_touch_camera_rad(float dyaw_rad, float dpitch_rad);
void     skyrecom_input_consume_native_touch_camera_rad(float* out_dyaw, float* out_dpitch);
void     skyrecom_input_set_touch_camera_finger_down(int down);
int      skyrecom_input_is_touch_camera_finger_down(void);
float    skyrecom_input_get_touch_camera_pkt_dt_sec(void);
float    skyrecom_input_get_touch_camera_idle_sec(void);
int      skyrecom_input_has_right_stick_deflection(void);
int      skyrecom_input_is_mouse_look_active(void);

/* Win32 DirectInput8Create COM guest ABI bridge (returns HRESULT, writes 32-bit guest IDirectInput8A* to *ppv_out_va) */
uint32_t skyrecom_input_dinput8_create(uint32_t hinst, uint32_t dw_version,
                                       uint32_t riid_va, uint32_t ppv_out_va, uint32_t punk_outer);

/* Config & persistence (<GAME_ROOT>/SKYRECOM/Recomp/Config/gamepad.cfg) */
const char* skyrecom_vpad_elem_name(int elem_id);
void skyrecom_gamepad_config_defaults(skyrecom_gamepad_config_t* cfg);
void skyrecom_input_apply_config(const skyrecom_gamepad_config_t* cfg);
void skyrecom_input_get_config(skyrecom_gamepad_config_t* out_cfg);
int  skyrecom_gamepad_config_load(const char* game_root, skyrecom_gamepad_config_t* out_cfg);
int  skyrecom_gamepad_config_save(const char* game_root, const skyrecom_gamepad_config_t* cfg);
int  skyrecom_gamepad_config_serialize(const skyrecom_gamepad_config_t* cfg, char* out_buf, size_t cap);
int  skyrecom_gamepad_config_deserialize(const char* text, skyrecom_gamepad_config_t* out_cfg);

#ifdef __cplusplus
}
#endif

#endif /* SKYRECOM_INPUT_H */
