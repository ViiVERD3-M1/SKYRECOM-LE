#include "skyrecom/input.h"
#include "skyrecom/win32_imports.h"
#include "skyrecom/memory.h"
#include "skyrecom/tls.h"
#include "skyrecom/sync.h"
#include "skyrecom/vfs.h"
#include "skyrecom/dispatcher.h"
#include "skyrecom/cpu_context.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t s_stk_va = 0;

static uint32_t call_iat(uint32_t va, int argc, const uint32_t* argv) {
    recomp_func_t fn = recomp_lookup_import(va);
    assert(fn != NULL);
    uint32_t esp0 = s_stk_va + 0x4000u;
    g_esp = esp0;
    uint32_t* sp = (uint32_t*)guest_to_host(esp0);
    sp[0] = 0xDEAD0000u;
    for (int i = 0; i < argc; ++i) sp[1 + i] = argv[i];
    fn();
    assert(g_esp == esp0 + (uint32_t)((argc + 1) * 4));
    return g_eax;
}

int main(void) {
    printf("=== TEST: SKYRECOM UNIFIED INPUT (P2 SDL3 PHYSICAL + P3 VIRTUAL XBOX) ===\n");
    assert(skyrecom_memory_init() == 0);
    assert(skyrecom_tls_system_init() == 0);
    assert(skyrecom_dispatcher_init() == 0);
    assert(skyrecom_sync_init() == 0);
    assert(skyrecom_vfs_init(".") == 0);
    assert(skyrecom_win32_imports_init() == 0);
    skyrecom_input_init();

    WIN32_TEB32* teb = skyrecom_create_thread_teb(1u, 0x00200000u, 0x00100000u);
    assert(teb != NULL);
    s_stk_va = skyrecom_virtual_alloc(0u, 0x10000u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    uint32_t buf_va = skyrecom_virtual_alloc(0u, 0x10000u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    assert(s_stk_va && buf_va);

    /* 1. Virtual enabled by default on slot 0 -> XInputGetCapabilities & XInputGetState succeed */
    uint32_t caps_args[3] = { 0u, 0u, buf_va };
    assert(call_iat(0x0106B3A4u, 3, caps_args) == 0u);
    const SKYRECOM_XINPUT_CAPABILITIES* caps = (const SKYRECOM_XINPUT_CAPABILITIES*)guest_to_host(buf_va);
    assert(caps->Type == 1u && caps->SubType == 1u && caps->Vibration.wLeftMotorSpeed == 0xFFFFu);

    /* Slot 1 with no physical gamepad must return ERROR_DEVICE_NOT_CONNECTED (1167) */
    uint32_t st_args[2] = { 1u, buf_va + 64u };
    assert(call_iat(0x0106B3A8u, 2, st_args) == 1167u);

    /* 2. Physical gamepad connect, Xbox mapping, Y-axis inversion, radial deadzone */
    assert(skyrecom_input_has_physical_gamepad() == 0);
    assert(skyrecom_input_physical_connect(42u, "Xbox Series Controller") == 0);
    assert(skyrecom_input_has_physical_gamepad() == 1);
    skyrecom_input_physical_set_button(42u, SKYRECOM_XINPUT_GAMEPAD_A | SKYRECOM_XINPUT_GAMEPAD_DPAD_UP, 1);
    skyrecom_input_physical_set_axis(42u, SKYRECOM_AXIS_LX, 32767);
    skyrecom_input_physical_set_axis(42u, SKYRECOM_AXIS_LY, -32768); /* SDL Up -> XInput +32767 */
    skyrecom_input_physical_set_axis(42u, SKYRECOM_AXIS_RT, 32767);  /* Full right trigger */
    /* Inside deadzone (0.05) on right stick -> zeroed */
    skyrecom_input_physical_set_axis(42u, SKYRECOM_AXIS_RX, 1500);
    skyrecom_input_physical_set_axis(42u, SKYRECOM_AXIS_RY, -1500);

    st_args[0] = 0u;
    assert(call_iat(0x0106B3A8u, 2, st_args) == 0u);
    const SKYRECOM_XINPUT_STATE* st = (const SKYRECOM_XINPUT_STATE*)guest_to_host(buf_va + 64u);
    assert((st->Gamepad.wButtons & SKYRECOM_XINPUT_GAMEPAD_A) != 0);
    assert((st->Gamepad.wButtons & SKYRECOM_XINPUT_GAMEPAD_DPAD_UP) != 0);
    assert(st->Gamepad.sThumbLX > 20000 && st->Gamepad.sThumbLY > 20000);
    assert(st->Gamepad.sThumbRX == 0 && st->Gamepad.sThumbRY == 0);
    assert(st->Gamepad.bRightTrigger == 255u);
    printf("1. [PASS] Physical SDL3 gamepad mapping, Y-inversion, radial deadzone & triggers verified.\n");

    /* 3. XInputSetState -> rumble delivery & focus-loss release */
    SKYRECOM_XINPUT_VIBRATION* vib = (SKYRECOM_XINPUT_VIBRATION*)guest_to_host(buf_va + 128u);
    vib->wLeftMotorSpeed = 40000u;
    vib->wRightMotorSpeed = 20000u;
    uint32_t vib_args[2] = { 0u, buf_va + 128u };
    assert(call_iat(0x0106B3ACu, 2, vib_args) == 0u);
    uint16_t rl = 0, rr = 0;
    assert(skyrecom_input_consume_rumble(0u, &rl, &rr) == 1 && rl == 40000u && rr == 20000u);

    skyrecom_input_release_all_on_focus_lost();
    assert(call_iat(0x0106B3A8u, 2, st_args) == 0u);
    assert(st->Gamepad.wButtons == 0u && st->Gamepad.sThumbLX == 0 && st->Gamepad.bRightTrigger == 0u);
    assert(skyrecom_input_consume_rumble(0u, &rl, &rr) == 1 && rl == 0u && rr == 0u);
    printf("2. [PASS] Rumble dispatch & focus-loss state/rumble clearing verified.\n");

    /* 4. Hotplug disconnect + virtual gamepad input */
    skyrecom_input_physical_disconnect(42u);
    assert(skyrecom_input_has_physical_gamepad() == 0);
    skyrecom_input_virtual_set_state(SKYRECOM_XINPUT_GAMEPAD_START | SKYRECOM_XINPUT_GAMEPAD_B, 200u, 0u, -30000, 0, 0, 0);
    assert(call_iat(0x0106B3A8u, 2, st_args) == 0u);
    assert((st->Gamepad.wButtons & SKYRECOM_XINPUT_GAMEPAD_START) != 0);
    assert(st->Gamepad.bLeftTrigger > 150u && st->Gamepad.sThumbLX < -20000);
    skyrecom_input_virtual_set_enabled(0);
    assert(call_iat(0x0106B3A8u, 2, st_args) == 1167u);
    printf("3. [PASS] Hotplug disconnect, virtual Xbox gamepad routing & honest disable verified.\n");

    /* 5. Gamepad layout serialization / deserialization round-trip & reset */
    skyrecom_gamepad_config_t cfg, reloaded;
    skyrecom_gamepad_config_defaults(&cfg);
    cfg.global_opacity = 0.80f;
    cfg.look_sensitivity = 1.45f;
    cfg.elems[SKYRECOM_VPAD_BTN_A].x = 0.82f;
    cfg.elems[SKYRECOM_VPAD_BTN_A].visible = 0;
    char text[4096];
    assert(skyrecom_gamepad_config_serialize(&cfg, text, sizeof(text)) == 0);
    assert(skyrecom_gamepad_config_deserialize(text, &reloaded) == 0);
    assert(reloaded.global_opacity > 0.79f && reloaded.global_opacity < 0.81f);
    assert(reloaded.look_sensitivity > 1.44f && reloaded.look_sensitivity < 1.46f);
    assert(reloaded.elems[SKYRECOM_VPAD_BTN_A].visible == 0);
    assert(reloaded.elems[SKYRECOM_VPAD_BTN_A].x > 0.81f && reloaded.elems[SKYRECOM_VPAD_BTN_A].x < 0.83f);
    printf("4. [PASS] Virtual gamepad layout/deadzone config round-trip verified.\n");

    /* 6. Independent DirectInput8 COM ABI (Keyboard + Mouse + GetDeviceData/GetDeviceState) */
    uint32_t di_out_va = buf_va + 512u;
    uint32_t di_args[5] = { 0x00400000u, 0x0800u, 0u, di_out_va, 0u };
    assert(call_iat(0x0106B01Cu /* DirectInput8Create */, 5, di_args) == 0u);
    uint32_t g_di = *(uint32_t*)guest_to_host(di_out_va);
    assert(g_di != 0u);
    uint32_t di_vtbl = *(uint32_t*)guest_to_host(g_di);

    static const uint8_t guid_kbd[16]   = { 0x61,0x2B,0x1D,0x6F, 0xA0,0xD5, 0xCF,0x11, 0xBF,0xC7,0x44,0x45,0x53,0x54,0x00,0x00 };
    static const uint8_t guid_mouse[16] = { 0x60,0x2B,0x1D,0x6F, 0xA0,0xD5, 0xCF,0x11, 0xBF,0xC7,0x44,0x45,0x53,0x54,0x00,0x00 };
    static const uint8_t guid_bad[16]   = { 0xFF,0xEE,0xDD,0xCC, 0x00,0x00, 0x00,0x00, 0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x01 };
    memcpy(guest_to_host(buf_va + 544u), guid_kbd, 16);
    memcpy(guest_to_host(buf_va + 560u), guid_mouse, 16);
    memcpy(guest_to_host(buf_va + 576u), guid_bad, 16);

    /* Unknown GUID must fail honestly with DIERR_DEVICENOTREG */
    uint32_t dev_out_va = buf_va + 600u;
    uint32_t cd_args[4] = { g_di, buf_va + 576u, dev_out_va, 0u };
    assert(call_iat(*(uint32_t*)guest_to_host(di_vtbl + 12u), 4, cd_args) == 0x80040154u);
    assert(*(uint32_t*)guest_to_host(dev_out_va) == 0u);

    /* Keyboard device: Acquire -> Poll -> empty GetDeviceData zeroes *pdwInOut (Skyrim 0x00A6B110 regression!) */
    cd_args[1] = buf_va + 544u;
    assert(call_iat(*(uint32_t*)guest_to_host(di_vtbl + 12u), 4, cd_args) == 0u);
    uint32_t g_kbd = *(uint32_t*)guest_to_host(dev_out_va);
    assert(g_kbd != 0u);
    uint32_t kbd_vtbl = *(uint32_t*)guest_to_host(g_kbd);
    uint32_t one_arg[1] = { g_kbd };
    assert(call_iat(*(uint32_t*)guest_to_host(kbd_vtbl + 28u) /* Acquire */, 1, one_arg) == 0u);
    assert(call_iat(*(uint32_t*)guest_to_host(kbd_vtbl + 100u) /* Poll */, 1, one_arg) <= 1u);

    uint32_t cnt_va = buf_va + 640u;
    uint32_t dod_va = buf_va + 656u;
    *(uint32_t*)guest_to_host(cnt_va) = 10u; /* exact Skyrim initial count=10 */
    uint32_t gdd_args[5] = { g_kbd, 20u, dod_va, cnt_va, 0u };
    assert(call_iat(*(uint32_t*)guest_to_host(kbd_vtbl + 40u) /* GetDeviceData */, 5, gdd_args) == 0u);
    assert(*(uint32_t*)guest_to_host(cnt_va) == 0u); /* MUST be zeroed when queue empty! */

    /* Push real key event DIK_W (0x11) and verify GetDeviceData + GetDeviceState */
    skyrecom_input_key_event(0x11u, 1);
    *(uint32_t*)guest_to_host(cnt_va) = 10u;
    assert(call_iat(*(uint32_t*)guest_to_host(kbd_vtbl + 40u), 5, gdd_args) == 0u);
    assert(*(uint32_t*)guest_to_host(cnt_va) == 1u);
    const uint32_t* dod = (const uint32_t*)guest_to_host(dod_va);
    assert(dod[0] == 0x11u && dod[1] == 0x80u);
    uint32_t gds_args[3] = { g_kbd, 256u, buf_va + 1024u };
    assert(call_iat(*(uint32_t*)guest_to_host(kbd_vtbl + 36u) /* GetDeviceState */, 3, gds_args) == 0u);
    assert(((const uint8_t*)guest_to_host(buf_va + 1024u))[0x11] == 0x80u);

    /* Mouse device: relative deltas consumed cleanly on GetDeviceState(20, &DIMOUSESTATE2) */
    cd_args[1] = buf_va + 560u;
    assert(call_iat(*(uint32_t*)guest_to_host(di_vtbl + 12u), 4, cd_args) == 0u);
    uint32_t g_mse = *(uint32_t*)guest_to_host(dev_out_va);
    assert(g_mse != 0u);
    uint32_t mse_vtbl = *(uint32_t*)guest_to_host(g_mse);
    skyrecom_input_mouse_delta(15, -7, 120, 0x01u);
    uint32_t mds_args[3] = { g_mse, 20u, buf_va + 1536u };
    assert(call_iat(*(uint32_t*)guest_to_host(mse_vtbl + 36u), 3, mds_args) == 0u);
    const int32_t* md = (const int32_t*)guest_to_host(buf_va + 1536u);
    assert(md[0] == 15 && md[1] == -7 && md[2] == 120 && ((const uint8_t*)md)[12] == 0x80u);
    /* Second poll sees deltas cleared to 0 */
    assert(call_iat(*(uint32_t*)guest_to_host(mse_vtbl + 36u), 3, mds_args) == 0u);
    assert(md[0] == 0 && md[1] == 0 && md[2] == 0);

    /* Clean COM Release */
    one_arg[0] = g_kbd; assert(call_iat(*(uint32_t*)guest_to_host(kbd_vtbl + 8u), 1, one_arg) == 0u);
    one_arg[0] = g_mse; assert(call_iat(*(uint32_t*)guest_to_host(mse_vtbl + 8u), 1, one_arg) == 0u);
    one_arg[0] = g_di;  assert(call_iat(*(uint32_t*)guest_to_host(di_vtbl + 8u), 1, one_arg) == 0u);
    printf("5. [PASS] Independent DirectInput8 COM ABI (Keyboard/Mouse/GetDeviceData/GetDeviceState) verified.\n");

    /* 6. Non-Xbox Physical Button Remapper (PS4 / Switch Pro / Generic -> Xbox) + Cursor Menu guard */
    {
        uint32_t custom_map[SKYRECOM_PHYS_BTN_COUNT] = {
            SKYRECOM_XINPUT_GAMEPAD_B, SKYRECOM_XINPUT_GAMEPAD_A,
            SKYRECOM_XINPUT_GAMEPAD_Y, SKYRECOM_XINPUT_GAMEPAD_X,
            SKYRECOM_XINPUT_GAMEPAD_BACK, SKYRECOM_XINPUT_GAMEPAD_START,
            SKYRECOM_XINPUT_GAMEPAD_LEFT_THUMB, SKYRECOM_XINPUT_GAMEPAD_RIGHT_THUMB,
            SKYRECOM_XINPUT_VIRTUAL_LT, SKYRECOM_XINPUT_GAMEPAD_RIGHT_SHOULDER,
            SKYRECOM_XINPUT_GAMEPAD_DPAD_UP, SKYRECOM_XINPUT_GAMEPAD_DPAD_DOWN,
            SKYRECOM_XINPUT_GAMEPAD_DPAD_LEFT, SKYRECOM_XINPUT_GAMEPAD_DPAD_RIGHT,
            SKYRECOM_XINPUT_GAMEPAD_LEFT_SHOULDER, SKYRECOM_XINPUT_VIRTUAL_RT
        };
        assert(skyrecom_input_physical_connect(999u, "Nintendo Switch Pro Controller") == 0);
        skyrecom_input_set_phys_button_map(custom_map);
        skyrecom_input_physical_set_logical_button(999u, 0 /* South */, 1);
        skyrecom_input_physical_set_logical_button(999u, 8 /* LB -> LT */, 1);
        SKYRECOM_XINPUT_STATE st;
        assert(skyrecom_input_xinput_get_state(0u, &st) == SKYRECOM_ERROR_SUCCESS);
        assert((st.Gamepad.wButtons & SKYRECOM_XINPUT_GAMEPAD_B) != 0u);
        assert((st.Gamepad.wButtons & SKYRECOM_XINPUT_GAMEPAD_A) == 0u);
        assert(st.Gamepad.bLeftTrigger == 255u);
        skyrecom_input_physical_set_logical_button(999u, 0, 0);
        skyrecom_input_physical_set_logical_button(999u, 8, 0);
        skyrecom_input_reset_phys_button_map();
        skyrecom_input_physical_disconnect(999u);
        assert(skyrecom_input_is_cursor_menu_open() == 0);
        assert(skyrecom_input_is_touch_mouse_mode() == 0);
    }
    printf("6. [PASS] Non-Xbox Physical Button Remapper (PS4/Switch/Generic -> Xbox) & Cursor Menu guard verified.\n");

    /* 7. Regression: skyrecom_input_init() MUST preserve already-connected physical controllers
     *    (Android UI thread connects before engine thread calls skyrecom_input_init()) + self-healing */
    {
        uint32_t gen_before = skyrecom_input_get_session_gen();
        assert(skyrecom_input_physical_connect(0xA0000007u, "Xbox Wireless Controller") == 0);
        skyrecom_input_physical_set_button(0xA0000007u, SKYRECOM_XINPUT_GAMEPAD_X, 1);
        /* Engine boot calls skyrecom_input_init() AFTER controller was already connected */
        skyrecom_input_init();
        assert(skyrecom_input_get_session_gen() == gen_before + 1u);
        assert(skyrecom_input_has_physical_gamepad() == 1);
        assert(skyrecom_input_get_primary_physical_slot() == 0);
        uint32_t out_id = 0u; char out_nm[64] = {0}; int ps = -1, nin = -1;
        assert(skyrecom_input_get_slot_info(0u, &out_id, out_nm, sizeof(out_nm), &ps, &nin) == 1);
        assert(out_id == 0xA0000007u && strcmp(out_nm, "Xbox Wireless Controller") == 0);

        /* Transient held button from before init must be cleared, but new presses must work immediately */
        SKYRECOM_XINPUT_STATE st;
        assert(skyrecom_input_xinput_get_state(0u, &st) == SKYRECOM_ERROR_SUCCESS);
        assert(st.Gamepad.wButtons == 0u);
        skyrecom_input_physical_set_logical_button(0xA0000007u, 0 /* A */, 1);
        assert(skyrecom_input_xinput_get_state(0u, &st) == SKYRECOM_ERROR_SUCCESS);
        assert((st.Gamepad.wButtons & SKYRECOM_XINPUT_GAMEPAD_A) != 0u);
        skyrecom_input_physical_disconnect(0xA0000007u);
        assert(skyrecom_input_has_physical_gamepad() == 0);

        /* Self-healing: event arriving for an unregistered instance_id auto-connects instead of dropping */
        skyrecom_input_physical_set_logical_button(0xA0000012u, 1 /* B */, 1);
        assert(skyrecom_input_has_physical_gamepad() == 1);
        assert(skyrecom_input_xinput_get_state(0u, &st) == SKYRECOM_ERROR_SUCCESS);
        assert((st.Gamepad.wButtons & SKYRECOM_XINPUT_GAMEPAD_B) != 0u);
        skyrecom_input_physical_disconnect(0xA0000012u);
        assert(skyrecom_input_has_physical_gamepad() == 0);
    }
    printf("7. [PASS] Pre-boot physical controller preservation across skyrecom_input_init() & self-healing verified.\n");

    skyrecom_input_shutdown();
    skyrecom_memory_cleanup();
    printf("=== SKYRECOM UNIFIED INPUT TEST PASSED! ===\n");
    return 0;
}
