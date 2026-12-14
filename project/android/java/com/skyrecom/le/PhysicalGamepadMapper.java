package com.skyrecom.le;

import android.content.Context;
import android.content.SharedPreferences;
import android.view.InputDevice;
import android.view.KeyEvent;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * Physical Controller Emulation (PS4 / DualSense / Switch Pro / Generic -> Xbox XInput),
 * Multi-Controller Primary Selector ("Sempre usar o controle atual"),
 * and Persistent Interactive Button Remapper for SKYRECOM LE.
 *
 * Logical source slots (0..15) match skyrecom_android_host.c & input.c:
 *   0=South, 1=East, 2=West, 3=North, 4=Back, 5=Start, 6=L3, 7=R3,
 *   8=LB, 9=RB, 10=DpadUp, 11=DpadDown, 12=DpadLeft, 13=DpadRight, 14=LT, 15=RT
 */
public final class PhysicalGamepadMapper {

    public static native void nativeSetPhysicalButtonMap(int[] map);
    public static native void nativeSetPreferredPhysicalGamepad(String name, boolean lockAlways);
    public static native void nativeSetButtonIconsMode(int mode, int initialThemeHint);

    public static final int ICON_MODE_AUTO        = 0;
    public static final int ICON_MODE_XBOX        = 1;
    public static final int ICON_MODE_PLAYSTATION = 2;
    public static final int ICON_MODE_NINTENDO    = 3;
    public static final int ICON_MODE_XBOX_CUSTOM = 4;

    /* Resolved injected asset themes: 0=vanilla Xbox (no override), 1=playstation, 2=nintendo, 3=xbox_custom */
    public static final int THEME_XBOX        = 0;
    public static final int THEME_PLAYSTATION = 1;
    public static final int THEME_NINTENDO    = 2;
    public static final int THEME_XBOX_CUSTOM = 3;

    public static final int SLOT_COUNT = 16;

    /* XInput target masks (matching input.h) */
    public static final int XI_DPAD_UP    = 0x0001;
    public static final int XI_DPAD_DOWN  = 0x0002;
    public static final int XI_DPAD_LEFT  = 0x0004;
    public static final int XI_DPAD_RIGHT = 0x0008;
    public static final int XI_START      = 0x0010;
    public static final int XI_BACK       = 0x0020;
    public static final int XI_LS         = 0x0040;
    public static final int XI_RS         = 0x0080;
    public static final int XI_LB         = 0x0100;
    public static final int XI_RB         = 0x0200;
    public static final int XI_A          = 0x1000;
    public static final int XI_B          = 0x2000;
    public static final int XI_X          = 0x4000;
    public static final int XI_Y          = 0x8000;
    public static final int XI_VIRTUAL_LT = 0x00010000;
    public static final int XI_VIRTUAL_RT = 0x00020000;

    public static final int[] DEFAULT_MAP = {
        XI_A, XI_B, XI_X, XI_Y,
        XI_BACK, XI_START, XI_LS, XI_RS,
        XI_LB, XI_RB,
        XI_DPAD_UP, XI_DPAD_DOWN, XI_DPAD_LEFT, XI_DPAD_RIGHT,
        XI_VIRTUAL_LT, XI_VIRTUAL_RT
    };

    /* Display order for the interactive Button Mapper UI (each entry is a target Xbox action) */
    public static final int[] XBOX_ACTION_MASKS = {
        XI_A, XI_B, XI_X, XI_Y,
        XI_LB, XI_RB, XI_VIRTUAL_LT, XI_VIRTUAL_RT,
        XI_LS, XI_RS, XI_START, XI_BACK,
        XI_DPAD_UP, XI_DPAD_DOWN, XI_DPAD_LEFT, XI_DPAD_RIGHT
    };

    public static final String[] XBOX_ACTION_LABELS = {
        "Xbox A", "Xbox B", "Xbox X", "Xbox Y",
        "Xbox LB", "Xbox RB", "Xbox LT", "Xbox RT",
        "Xbox L3", "Xbox R3", "Xbox Start", "Xbox Select",
        "D-Pad ↑", "D-Pad ↓", "D-Pad ←", "D-Pad →"
    };

    public static final String[] SOURCE_SLOT_LABELS = {
        "Sul (A / ✕)", "Leste (B / ○)", "Oeste (X / □)", "Norte (Y / △)",
        "Select / Share / -", "Start / Options / +", "L3 (Stick Esq.)", "R3 (Stick Dir.)",
        "L1 / LB", "R1 / RB", "D-Pad ↑", "D-Pad ↓", "D-Pad ←", "D-Pad →",
        "L2 / LT", "R2 / RT"
    };

    private static final String PREFS_NAME = "skyrecom_launcher";
    private static final String KEY_MAP = "phys_gamepad_btn_map_v1";
    private static final String KEY_PREF_KEY = "phys_gamepad_pref_key_v1";
    private static final String KEY_PREF_NAME = "phys_gamepad_pref_name_v1";
    private static final String KEY_ALWAYS_USE = "phys_gamepad_always_use_v1";
    private static final String KEY_ICON_MODE = "phys_gamepad_icon_mode_v1";

    /* Session-only selection when "Sempre usar o controle atual" is unchecked */
    private static String sSessionSelectedKey = "";
    private static String sSessionSelectedName = "";

    public static final class ControllerInfo {
        public final int deviceId;
        public final String name;
        public final int vendorId;
        public final int productId;
        public final String stableKey;
        public final String typeBadge;

        public ControllerInfo(int deviceId, String name, int vendorId, int productId,
                              String stableKey, String typeBadge) {
            this.deviceId = deviceId;
            this.name = name;
            this.vendorId = vendorId;
            this.productId = productId;
            this.stableKey = stableKey;
            this.typeBadge = typeBadge;
        }
    }

    private PhysicalGamepadMapper() {}

    private static boolean isKnownControllerVendor(int vid) {
        switch (vid & 0xFFFF) {
            case 0x054C: /* Sony (DualShock 3/4, DualSense, PS4 BT clones) */
            case 0x045E: /* Microsoft (Xbox 360 / One / Series) */
            case 0x057E: /* Nintendo (Switch Pro / Joy-Con) */
            case 0x2DC8: /* 8BitDo */
            case 0x3537: /* GameSir */
            case 0x2563: /* ShanWan (very common PS4 / Android BT clones) */
            case 0x0079: /* DragonRise / Generic HID */
            case 0x046D: /* Logitech */
            case 0x1532: /* Razer (Kishi / Raiju / Wolverine) */
            case 0x20D6: /* PowerA / MOGA */
            case 0x24C6: /* PowerA / BDA */
            case 0x0E6F: /* PDP */
            case 0x0F0D: /* HORI */
            case 0x1038: /* SteelSeries */
            case 0x27F8: /* Backbone */
            case 0x2F24: /* Flydigi */
            case 0x1949: /* Generic BT Gamepad / Amazon */
            case 0x1D79: /* Ipega / MOCUTE / BT HID */
            case 0x11C0: /* Betop */
            case 0x0B05: /* ASUS ROG Kunai / Tessen */
            case 0x2E95: /* Scuf */
            case 0x0955: /* NVIDIA Shield */
            case 0x18D1: /* Google Stadia */
            case 0x28DE: /* Valve */
            case 0x20BC: /* Betop / ShanWan alt */
                return true;
            default:
                return false;
        }
    }

    private static boolean hasAnyGamepadButtons(InputDevice dev) {
        if (dev == null) return false;
        boolean[] hasBtns = dev.hasKeys(
            KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_BUTTON_B,
            KeyEvent.KEYCODE_BUTTON_X, KeyEvent.KEYCODE_BUTTON_Y,
            KeyEvent.KEYCODE_BUTTON_L1, KeyEvent.KEYCODE_BUTTON_R1,
            KeyEvent.KEYCODE_BUTTON_L2, KeyEvent.KEYCODE_BUTTON_R2,
            KeyEvent.KEYCODE_BUTTON_START, KeyEvent.KEYCODE_BUTTON_SELECT,
            KeyEvent.KEYCODE_BUTTON_THUMBL, KeyEvent.KEYCODE_BUTTON_THUMBR,
            KeyEvent.KEYCODE_BUTTON_1, KeyEvent.KEYCODE_BUTTON_2,
            KeyEvent.KEYCODE_BUTTON_3, KeyEvent.KEYCODE_BUTTON_4,
            KeyEvent.KEYCODE_BUTTON_5, KeyEvent.KEYCODE_BUTTON_6,
            KeyEvent.KEYCODE_BUTTON_7, KeyEvent.KEYCODE_BUTTON_8,
            KeyEvent.KEYCODE_BUTTON_9, KeyEvent.KEYCODE_BUTTON_10,
            KeyEvent.KEYCODE_BUTTON_C, KeyEvent.KEYCODE_BUTTON_Z,
            KeyEvent.KEYCODE_BUTTON_MODE
        );
        for (boolean b : hasBtns) {
            if (b) return true;
        }
        return false;
    }

    /** Returns true if dev exposes symmetric [-1..+1] analog stick or HAT axes (distinguishes sticks from mice/touchscreens). */
    private static boolean hasGamepadStickOrHatAxes(InputDevice dev) {
        if (dev == null) return false;
        List<InputDevice.MotionRange> ranges = dev.getMotionRanges();
        if (ranges == null || ranges.isEmpty()) return false;
        boolean hasSymX = false, hasSymY = false, hasSymZ = false, hasSymRz = false, hasHat = false;
        for (InputDevice.MotionRange r : ranges) {
            if (r == null) continue;
            int rs = r.getSource();
            /* Ignore pure touchscreen/mouse/stylus pointer coordinate ranges */
            if ((rs & InputDevice.SOURCE_TOUCHSCREEN) == InputDevice.SOURCE_TOUCHSCREEN
                || (rs & InputDevice.SOURCE_STYLUS) == InputDevice.SOURCE_STYLUS) {
                continue;
            }
            if ((rs & InputDevice.SOURCE_MOUSE) == InputDevice.SOURCE_MOUSE
                && (rs & InputDevice.SOURCE_CLASS_JOYSTICK) == 0) {
                continue;
            }
            int ax = r.getAxis();
            boolean sym = (r.getMin() < -0.5f && r.getMax() > 0.5f);
            if (ax == android.view.MotionEvent.AXIS_X && sym) hasSymX = true;
            else if (ax == android.view.MotionEvent.AXIS_Y && sym) hasSymY = true;
            else if (ax == android.view.MotionEvent.AXIS_Z && sym) hasSymZ = true;
            else if (ax == android.view.MotionEvent.AXIS_RZ && sym) hasSymRz = true;
            else if ((ax == android.view.MotionEvent.AXIS_HAT_X || ax == android.view.MotionEvent.AXIS_HAT_Y) && sym) hasHat = true;
        }
        return (hasSymX && hasSymY) || (hasSymZ && hasSymRz) || hasHat;
    }

    private static boolean nameLooksLikeController(String low) {
        if (low == null || low.isEmpty()) return false;
        return low.contains("wireless controller") || low.contains("wireless black") ||
               low.contains("dualshock") || low.contains("dualsense") ||
               low.contains("playstation") || low.contains("ps4") || low.contains("ps5") || low.contains("ps3") ||
               low.contains("gamepad") || low.contains("joystick") || low.contains("controller") ||
               low.contains("xbox") || low.contains("pro controller") || low.contains("joy-con") ||
               low.contains("gamesir") || low.contains("8bitdo") || low.contains("ipega") ||
               low.contains("mocute") || low.contains("shanwan") || low.contains("flydigi") ||
               low.contains("backbone") || low.contains("kishi") || low.contains("bsp-");
    }

    private static boolean nameIsStrictlyNonControllerNode(String low) {
        if (low == null || low.isEmpty()) return false;
        return low.contains("motion sensor") || low.contains("accelerometer") ||
               low.contains("gyroscope") || low.contains("fingerprint") ||
               low.contains("uinput-fpc") || low.contains("uinput-goodix") ||
               low.contains("uinput-focal") || low.contains("uinput-silead") ||
               low.contains("uinput-egis") || low.contains("uinput_nav") ||
               low.contains("gpio-keys") || low.contains("qpnp_pon") || low.contains("pmic8xxx") ||
               low.contains("headset") || low.contains("headphone") || low.contains("earphone") ||
               low.contains("consumer control") || low.contains("system control") ||
               low.contains("audio") || low.contains("avrrcp") || low.contains("avrcp") ||
               low.contains("qwerty");
    }

    /**
     * Universal physical controller detector (Xbox, Sony PS4/PS5, PS4 Bluetooth clones such as
     * "Wireless Controller" / "Wireless Black", Nintendo Switch, 8BitDo, GameSir, ShanWan, Ipega,
     * and generic USB/Bluetooth HID pads — even when Android's EventHub classifies them as
     * SOURCE_KEYBOARD or SOURCE_CLASS_JOYSTICK without setting SOURCE_GAMEPAD).
     */
    public static boolean isRealPhysicalGamepad(InputDevice dev) {
        if (dev == null || dev.isVirtual()) return false;
        if (PhysicalControllerManager.getInstance().isPromotedDevice(dev.getId())) return true;
        String name = dev.getName() != null ? dev.getName().trim() : "";
        String low = name.toLowerCase(Locale.ROOT);
        if (nameIsStrictlyNonControllerNode(low)) return false;

        int src = dev.getSources();
        boolean hasPadSrc     = (src & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD;
        boolean hasJoySrc     = (src & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
        boolean hasJoyClass   = (src & InputDevice.SOURCE_CLASS_JOYSTICK) == InputDevice.SOURCE_CLASS_JOYSTICK;
        boolean hasDpadSrc    = (src & InputDevice.SOURCE_DPAD) == InputDevice.SOURCE_DPAD;
        boolean hasTouchScr   = (src & InputDevice.SOURCE_TOUCHSCREEN) == InputDevice.SOURCE_TOUCHSCREEN;
        boolean hasTouchpad   = (src & InputDevice.SOURCE_TOUCHPAD) == InputDevice.SOURCE_TOUCHPAD;
        boolean hasGamepadBtn = hasAnyGamepadButtons(dev);
        boolean hasStickAxes  = hasGamepadStickOrHatAxes(dev);

        /* Reject dedicated PS4/DualSense touchpad auxiliary nodes ("Wireless Controller Touchpad")
         * ONLY when they don't actually expose gamepad buttons or analog sticks. */
        if ((low.contains("touchpad") || hasTouchpad) && !hasPadSrc && !hasGamepadBtn && !hasStickAxes) {
            return false;
        }
        /* Never treat the phone's built-in touchscreen as a controller */
        if (hasTouchScr && !hasPadSrc && !hasJoySrc && !hasGamepadBtn) {
            return false;
        }

        /* Tier 1: Standard Android gamepad / joystick source flags */
        if (hasPadSrc) return true;
        if (hasJoySrc || hasJoyClass) {
            if (hasGamepadBtn || hasStickAxes || nameLooksLikeController(low) || isKnownControllerVendor(dev.getVendorId())) {
                return true;
            }
        }

        /* Tier 2: Any physical device exposing real gamepad buttons (even if Android marked it SOURCE_KEYBOARD!) */
        if (hasGamepadBtn) return true;

        /* Tier 3: Any non-mouse/non-touchscreen device exposing symmetric [-1..+1] analog sticks or HAT axes */
        if (hasStickAxes) return true;

        /* Tier 4: Known Bluetooth/USB controller VID or controller name (e.g. "Wireless Black" / "Wireless Controller"
         * on OEM Android ROMs whose EventHub didn't populate SOURCE_GAMEPAD or Generic.kl keys yet).
         * Exclude pure alphabetical keyboards and pure mice. */
        boolean isAlphaKb = dev.getKeyboardType() == InputDevice.KEYBOARD_TYPE_ALPHABETIC;
        boolean isPureMouse = ((src & InputDevice.SOURCE_MOUSE) == InputDevice.SOURCE_MOUSE)
            && !hasDpadSrc && (src & InputDevice.SOURCE_KEYBOARD) == 0;
        if (!isAlphaKb && !isPureMouse && (nameLooksLikeController(low) || isKnownControllerVendor(dev.getVendorId()))) {
            return true;
        }

        return false;
    }

    /** Scores an InputDevice node by actual gamepad capabilities so multi-node HID devices pick their primary node. */
    public static int scoreControllerNode(InputDevice dev) {
        if (dev == null) return -1;
        int score = 0;
        int src = dev.getSources();
        if ((src & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD) score += 40;
        if ((src & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK) score += 30;
        if ((src & InputDevice.SOURCE_CLASS_JOYSTICK) == InputDevice.SOURCE_CLASS_JOYSTICK) score += 15;
        if (dev.getMotionRange(android.view.MotionEvent.AXIS_X) != null) score += 15;
        if (dev.getMotionRange(android.view.MotionEvent.AXIS_Y) != null) score += 15;
        if (dev.getMotionRange(android.view.MotionEvent.AXIS_Z) != null ||
            dev.getMotionRange(android.view.MotionEvent.AXIS_RX) != null) score += 10;
        if (dev.getMotionRange(android.view.MotionEvent.AXIS_RZ) != null ||
            dev.getMotionRange(android.view.MotionEvent.AXIS_RY) != null) score += 10;
        boolean[] keys = dev.hasKeys(
            KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_BUTTON_B,
            KeyEvent.KEYCODE_BUTTON_X, KeyEvent.KEYCODE_BUTTON_Y,
            KeyEvent.KEYCODE_BUTTON_L1, KeyEvent.KEYCODE_BUTTON_R1,
            KeyEvent.KEYCODE_BUTTON_START, KeyEvent.KEYCODE_BUTTON_SELECT,
            KeyEvent.KEYCODE_BUTTON_1, KeyEvent.KEYCODE_BUTTON_2,
            KeyEvent.KEYCODE_BUTTON_3, KeyEvent.KEYCODE_BUTTON_4
        );
        for (boolean k : keys) {
            if (k) score += 5;
        }
        return score;
    }

    public static String makeStableKey(InputDevice dev) {
        if (dev == null) return "";
        String nm = dev.getName() != null ? dev.getName().trim() : "Gamepad";
        return String.format(Locale.US, "%04X:%04X|%s", dev.getVendorId() & 0xFFFF, dev.getProductId() & 0xFFFF, nm);
    }

    /**
     * Returns all currently connected real physical controllers, deduplicating multi-node
     * HID devices (e.g. DualSense/8BitDo/GameSir exposing a main gamepad node + an auxiliary node)
     * by descriptor so auxiliary nodes never steal XInput Slot 0.
     */
    public static List<ControllerInfo> listPhysicalControllers() {
        java.util.LinkedHashMap<String, InputDevice> bestByGroup = new java.util.LinkedHashMap<>();
        java.util.HashMap<String, Integer> bestScore = new java.util.HashMap<>();
        int[] ids = InputDevice.getDeviceIds();
        if (ids != null) {
            for (int id : ids) {
                InputDevice dev = InputDevice.getDevice(id);
                if (!isRealPhysicalGamepad(dev)) continue;
                String desc = dev.getDescriptor();
                String groupKey = (desc != null && !desc.isEmpty())
                    ? ("D:" + desc)
                    : ("ID:" + id);
                int sc = scoreControllerNode(dev);
                Integer prev = bestScore.get(groupKey);
                if (prev == null || sc > prev) {
                    bestByGroup.put(groupKey, dev);
                    bestScore.put(groupKey, sc);
                }
            }
        }
        /* Also ensure any live-promoted device is present in the list */
        for (int pid : PhysicalControllerManager.getInstance().getPromotedDeviceIds()) {
            InputDevice dev = InputDevice.getDevice(pid);
            if (dev == null || dev.isVirtual()) continue;
            String desc = dev.getDescriptor();
            String groupKey = (desc != null && !desc.isEmpty()) ? ("D:" + desc) : ("ID:" + pid);
            if (!bestByGroup.containsKey(groupKey)) {
                bestByGroup.put(groupKey, dev);
            }
        }
        List<ControllerInfo> out = new ArrayList<>(bestByGroup.size());
        for (InputDevice dev : bestByGroup.values()) {
            String nm = dev.getName() != null ? dev.getName().trim() : "Gamepad";
            out.add(new ControllerInfo(
                dev.getId(), nm, dev.getVendorId(), dev.getProductId(),
                makeStableKey(dev), describeControllerType(dev)
            ));
        }
        return out;
    }

    public static boolean isAlwaysUseCurrent(Context ctx) {
        if (ctx == null) return false;
        return ctx.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
            .getBoolean(KEY_ALWAYS_USE, false);
    }

    public static String getActivePreferredKey(Context ctx) {
        if (isAlwaysUseCurrent(ctx) && ctx != null) {
            return ctx.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
                .getString(KEY_PREF_KEY, "");
        }
        return sSessionSelectedKey != null ? sSessionSelectedKey : "";
    }

    public static String getActivePreferredName(Context ctx) {
        if (isAlwaysUseCurrent(ctx) && ctx != null) {
            return ctx.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
                .getString(KEY_PREF_NAME, "");
        }
        return sSessionSelectedName != null ? sSessionSelectedName : "";
    }

    public static void setSelectedController(Context ctx, String key, String name, boolean alwaysUse) {
        String safeKey = key != null ? key : "";
        String safeName = name != null ? name : "";
        sSessionSelectedKey = safeKey;
        sSessionSelectedName = safeName;
        if (ctx != null) {
            SharedPreferences.Editor ed = ctx.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE).edit();
            if (alwaysUse && !safeName.isEmpty()) {
                ed.putBoolean(KEY_ALWAYS_USE, true);
                ed.putString(KEY_PREF_KEY, safeKey);
                ed.putString(KEY_PREF_NAME, safeName);
            } else {
                ed.putBoolean(KEY_ALWAYS_USE, false);
                if (safeName.isEmpty()) {
                    ed.remove(KEY_PREF_KEY);
                    ed.remove(KEY_PREF_NAME);
                }
            }
            ed.apply();
        }
        applyPreferredToNative(ctx);
    }

    public static void applyPreferredToNative(Context ctx) {
        String name = getActivePreferredName(ctx);
        boolean lockAlways = isAlwaysUseCurrent(ctx) && !name.isEmpty();
        try {
            nativeSetPreferredPhysicalGamepad(name, lockAlways);
        } catch (Throwable ignored) {}
    }

    public static int getButtonIconMode(Context ctx) {
        if (ctx == null) return ICON_MODE_AUTO;
        int m = ctx.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
            .getInt(KEY_ICON_MODE, ICON_MODE_AUTO);
        if (m != ICON_MODE_XBOX && m != ICON_MODE_PLAYSTATION &&
            m != ICON_MODE_NINTENDO && m != ICON_MODE_XBOX_CUSTOM) return ICON_MODE_AUTO;
        return m;
    }

    public static void setButtonIconMode(Context ctx, int mode) {
        int safe = (mode == ICON_MODE_XBOX || mode == ICON_MODE_PLAYSTATION ||
                    mode == ICON_MODE_NINTENDO || mode == ICON_MODE_XBOX_CUSTOM)
            ? mode : ICON_MODE_AUTO;
        if (ctx != null) {
            ctx.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
                .edit().putInt(KEY_ICON_MODE, safe).apply();
        }
        applyButtonIconModeToNative(ctx);
    }

    public static boolean isNintendoDevice(int vid, String name) {
        String low = name != null ? name.toLowerCase(Locale.ROOT) : "";
        return vid == 0x057E || low.contains("nintendo") || low.contains("switch")
            || low.contains("joy-con") || low.contains("pro controller");
    }

    public static int getConnectedPrimaryIconThemeHint(Context ctx) {
        List<ControllerInfo> pads = listPhysicalControllers();
        if (pads.isEmpty()) return THEME_XBOX;
        String prefKey = getActivePreferredKey(ctx);
        String prefName = getActivePreferredName(ctx);
        ControllerInfo chosen = null;
        if (!prefName.isEmpty()) {
            for (ControllerInfo ci : pads) {
                if ((!prefKey.isEmpty() && ci.stableKey.equals(prefKey)) || ci.name.equalsIgnoreCase(prefName)) {
                    chosen = ci;
                    break;
                }
            }
        }
        if (chosen == null) chosen = pads.get(0);
        if (isPlayStationDevice(chosen.vendorId, chosen.name)) return THEME_PLAYSTATION;
        if (isNintendoDevice(chosen.vendorId, chosen.name)) return THEME_NINTENDO;
        return THEME_XBOX; /* Xbox and Generic controllers always use Xbox assets */
    }

    public static boolean isConnectedPrimaryPlayStation(Context ctx) {
        return getConnectedPrimaryIconThemeHint(ctx) == THEME_PLAYSTATION;
    }

    public static boolean isPlayStationDevice(int vid, String name) {
        String low = name != null ? name.toLowerCase(Locale.ROOT) : "";
        if (low.contains("xbox") || low.contains("microsoft") || isNintendoDevice(vid, name)) {
            return false;
        }
        return vid == 0x054C || low.contains("dualshock") || low.contains("dualsense") ||
               low.contains("wireless controller") || low.contains("wireless black") ||
               low.contains("ps4") || low.contains("ps5") || low.contains("ps3") ||
               low.contains("playstation") || low.contains("sony");
    }

    public static void applyButtonIconModeToNative(Context ctx) {
        try {
            nativeSetButtonIconsMode(getButtonIconMode(ctx), getConnectedPrimaryIconThemeHint(ctx));
        } catch (Throwable ignored) {}
    }

    public static int[] loadMap(Context ctx) {
        int[] map = DEFAULT_MAP.clone();
        if (ctx == null) return map;
        String raw = ctx.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE).getString(KEY_MAP, "");
        if (raw == null || raw.isEmpty()) return map;
        String[] parts = raw.split(",");
        if (parts.length != SLOT_COUNT) return map;
        try {
            for (int i = 0; i < SLOT_COUNT; i++) {
                map[i] = Integer.parseInt(parts[i].trim());
            }
        } catch (Throwable ignored) {
            return DEFAULT_MAP.clone();
        }
        return map;
    }

    public static void saveMap(Context ctx, int[] map) {
        if (ctx == null || map == null || map.length != SLOT_COUNT) return;
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < SLOT_COUNT; i++) {
            if (i > 0) sb.append(',');
            sb.append(map[i]);
        }
        ctx.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
            .edit().putString(KEY_MAP, sb.toString()).apply();
        applyArrayToNative(map);
    }

    public static void resetToDefault(Context ctx) {
        saveMap(ctx, DEFAULT_MAP.clone());
    }

    /** Swaps A<->B and X<->Y (useful for Nintendo Switch Pro users who prefer printed letters). */
    public static void toggleNintendoSwap(Context ctx) {
        int[] map = loadMap(ctx);
        int tmp0 = map[0]; map[0] = map[1]; map[1] = tmp0;
        int tmp2 = map[2]; map[2] = map[3]; map[3] = tmp2;
        saveMap(ctx, map);
    }

    /**
     * Rebinds physical source slot `srcSlot` to emit `targetMask` (swapping cleanly with
     * whichever slot previously owned `targetMask` so no Xbox button is accidentally lost).
     */
    public static void bindSourceSlotToAction(Context ctx, int srcSlot, int targetMask) {
        if (srcSlot < 0 || srcSlot >= SLOT_COUNT) return;
        int[] map = loadMap(ctx);
        int prevSlot = -1;
        for (int i = 0; i < SLOT_COUNT; i++) {
            if (map[i] == targetMask) { prevSlot = i; break; }
        }
        int oldTargetOfSrc = map[srcSlot];
        map[srcSlot] = targetMask;
        if (prevSlot >= 0 && prevSlot != srcSlot) {
            map[prevSlot] = oldTargetOfSrc;
        }
        saveMap(ctx, map);
    }

    public static int findSourceSlotForAction(int[] map, int targetMask) {
        if (map == null) return -1;
        for (int i = 0; i < Math.min(map.length, SLOT_COUNT); i++) {
            if (map[i] == targetMask) return i;
        }
        return -1;
    }

    public static void applyToNative(Context ctx) {
        applyArrayToNative(loadMap(ctx));
        applyPreferredToNative(ctx);
        applyButtonIconModeToNative(ctx);
    }

    private static void applyArrayToNative(int[] map) {
        try {
            nativeSetPhysicalButtonMap(map);
        } catch (Throwable ignored) {}
    }

    /**
     * Detects legacy unmapped DualShock 4 / PS4 BT clone layout (Linux hid-generic + Android Generic.kl),
     * where scanCodes 304..315 are shifted (306=Circle/BUTTON_C, 309=R1/BUTTON_Z, 312=SHARE/BUTTON_L2,
     * 314=L3/BUTTON_SELECT) and standard 317/318 (BUTTON_THUMBL/THUMBR) are absent.
     * Standard mapped PS4/DualSense controllers (hid-sony / hid-playstation / Vendor_054c_*.kl) return false.
     */
    public static boolean isUnmappedDs4Layout(InputDevice dev, boolean isPlayStation) {
        if (dev == null || !isPlayStation) return false;
        try {
            boolean[] chk = dev.hasKeys(
                KeyEvent.KEYCODE_BUTTON_C,
                KeyEvent.KEYCODE_BUTTON_Z,
                KeyEvent.KEYCODE_BUTTON_THUMBL
            );
            return (chk[0] || chk[1]) && !chk[2];
        } catch (Throwable ignored) {
            return false;
        }
    }

    /** Maps a raw Linux evdev scanCode (when Android Generic.kl leaves keyCode == KEYCODE_UNKNOWN / 0) to slot 0..15. */
    public static int linuxScanCodeToLogicalSlot(int scanCode, boolean isUnmappedDs4) {
        switch (scanCode) {
            /* Standard Linux BTN_GAMEPAD block (0x130..0x13E = 304..318) */
            case 304: return isUnmappedDs4 ? 2 : 0;  /* BTN_SOUTH / BTN_A (PS4 unmapped: Square; std: South) */
            case 305: return isUnmappedDs4 ? 0 : 1;  /* BTN_EAST  / BTN_B (PS4 unmapped: Cross;  std: East) */
            case 306: return isUnmappedDs4 ? 1 : 2;  /* BTN_C             (PS4 unmapped: Circle; std: West) */
            case 307: return isUnmappedDs4 ? 3 : 2;  /* BTN_NORTH / BTN_X (PS4 unmapped: Tri;    std: West) */
            case 308: return isUnmappedDs4 ? 8 : 3;  /* BTN_WEST  / BTN_Y (PS4 unmapped: L1;     std: North) */
            case 309: return isUnmappedDs4 ? 9 : 9;  /* BTN_Z             (PS4 unmapped: R1) */
            case 310: return isUnmappedDs4 ? 14 : 8; /* BTN_TL            (PS4 unmapped: L2;     std: LB) */
            case 311: return isUnmappedDs4 ? 15 : 9; /* BTN_TR            (PS4 unmapped: R2;     std: RB) */
            case 312: return isUnmappedDs4 ? 4 : 14; /* BTN_TL2           (PS4 unmapped: Share;  std: LT) */
            case 313: return isUnmappedDs4 ? 5 : 15; /* BTN_TR2           (PS4 unmapped: Options;std: RT) */
            case 314: return isUnmappedDs4 ? 6 : 4;  /* BTN_SELECT        (PS4 unmapped: L3;     std: Select/Share!) */
            case 315: return isUnmappedDs4 ? 7 : 5;  /* BTN_START         (PS4 unmapped: R3;     std: Start/Options!) */
            case 316: return 5;                      /* BTN_MODE (PS/Home fallback -> Start) */
            case 317: return 6;                      /* BTN_THUMBL */
            case 318: return 7;                      /* BTN_THUMBR */
            /* Generic HID BTN_JOYSTICK block (0x120..0x12F = 288..303) used by ShanWan/DragonRise/BT clones */
            case 288: return isUnmappedDs4 ? 2 : 0;  /* BTN_TRIGGER */
            case 289: return isUnmappedDs4 ? 0 : 1;  /* BTN_THUMB */
            case 290: return isUnmappedDs4 ? 1 : 2;  /* BTN_THUMB2 */
            case 291: return 3;                      /* BTN_TOP */
            case 292: return 8;                      /* BTN_TOP2 (L1) */
            case 293: return 9;                      /* BTN_PINKIE (R1) */
            case 294: return 14;                     /* BTN_BASE (L2) */
            case 295: return 15;                     /* BTN_BASE2 (R2) */
            case 296: return 4;                      /* BTN_BASE3 (Select/Share) */
            case 297: return 5;                      /* BTN_BASE4 (Start/Options) */
            case 298: return 6;                      /* BTN_BASE5 (L3) */
            case 299: return 7;                      /* BTN_BASE6 (R3) */
            case 300: return 5;
            case 301: return 4;
            case 302: return 6;
            case 303: return 7;
            /* Linux BTN_DPAD_* (0x220..0x223 = 544..547) */
            case 544: return 10;
            case 545: return 11;
            case 546: return 12;
            case 547: return 13;
            default:  return -1;
        }
    }

    public static boolean isLinuxGamepadScanCode(int scanCode) {
        return (scanCode >= 288 && scanCode <= 318) || (scanCode >= 544 && scanCode <= 547);
    }

    /** Resolves an Android KeyEvent (using keyCode + Linux scanCode with PS4 unmapped/mapped awareness) to logical slot 0..15. */
    public static int resolveLogicalSlot(KeyEvent event, boolean isPlayStation) {
        if (event == null) return -1;
        InputDevice dev = event.getDevice();
        if (dev == null && event.getDeviceId() > 0) {
            dev = InputDevice.getDevice(event.getDeviceId());
        }
        return resolveLogicalSlot(event, isPlayStation, isUnmappedDs4Layout(dev, isPlayStation));
    }

    public static int resolveLogicalSlot(KeyEvent event, boolean isPlayStation, boolean isUnmappedDs4) {
        if (event == null) return -1;
        int sc = event.getScanCode();
        if (isUnmappedDs4 && isLinuxGamepadScanCode(sc)) {
            int rawSlot = linuxScanCodeToLogicalSlot(sc, true);
            if (rawSlot >= 0) return rawSlot;
        }
        int kc = event.getKeyCode();
        int slot = androidKeyCodeToLogicalSlot(kc, isPlayStation);
        if (slot >= 0) return slot;
        return linuxScanCodeToLogicalSlot(sc, isUnmappedDs4);
    }

    /** Maps an Android KeyEvent keyCode from ANY physical controller (Xbox, PS4/PS5, Switch Pro, generic) to slot 0..15. */
    public static int androidKeyCodeToLogicalSlot(int keyCode) {
        return androidKeyCodeToLogicalSlot(keyCode, false);
    }

    public static int androidKeyCodeToLogicalSlot(int keyCode, boolean isPlayStation) {
        switch (keyCode) {
            case KeyEvent.KEYCODE_BUTTON_A:      return 0;
            case KeyEvent.KEYCODE_BUTTON_B:      return 1;
            case KeyEvent.KEYCODE_BUTTON_X:      return 2;
            case KeyEvent.KEYCODE_BUTTON_Y:      return 3;
            case KeyEvent.KEYCODE_BUTTON_SELECT: return 4;
            case KeyEvent.KEYCODE_BUTTON_START:  return 5;
            case KeyEvent.KEYCODE_BUTTON_THUMBL: return 6;
            case KeyEvent.KEYCODE_BUTTON_THUMBR: return 7;
            case KeyEvent.KEYCODE_BUTTON_L1:     return 8;
            case KeyEvent.KEYCODE_BUTTON_R1:     return 9;
            case KeyEvent.KEYCODE_DPAD_UP:       return 10;
            case KeyEvent.KEYCODE_DPAD_DOWN:     return 11;
            case KeyEvent.KEYCODE_DPAD_LEFT:     return 12;
            case KeyEvent.KEYCODE_DPAD_RIGHT:    return 13;
            case KeyEvent.KEYCODE_BUTTON_L2:     return 14;
            case KeyEvent.KEYCODE_BUTTON_R2:     return 15;
            /* Generic HID / Android fallback keycodes (controllers without full KeyLayout mapping) */
            case KeyEvent.KEYCODE_BUTTON_1:      return isPlayStation ? 2 : 0;
            case KeyEvent.KEYCODE_BUTTON_2:      return isPlayStation ? 0 : 1;
            case KeyEvent.KEYCODE_BUTTON_3:      return isPlayStation ? 1 : 2;
            case KeyEvent.KEYCODE_BUTTON_4:      return 3;
            case KeyEvent.KEYCODE_BUTTON_5:      return 8;
            case KeyEvent.KEYCODE_BUTTON_6:      return 9;
            case KeyEvent.KEYCODE_BUTTON_7:      return 14;
            case KeyEvent.KEYCODE_BUTTON_8:      return 15;
            case KeyEvent.KEYCODE_BUTTON_9:      return 4;
            case KeyEvent.KEYCODE_BUTTON_10:     return 5;
            case KeyEvent.KEYCODE_BUTTON_11:     return 6;
            case KeyEvent.KEYCODE_BUTTON_12:     return 7;
            case KeyEvent.KEYCODE_BUTTON_13:     return 5;
            case KeyEvent.KEYCODE_BUTTON_14:     return 4;
            case KeyEvent.KEYCODE_BUTTON_15:     return 6;
            case KeyEvent.KEYCODE_BUTTON_16:     return 7;
            case KeyEvent.KEYCODE_BUTTON_C:      return 9;
            case KeyEvent.KEYCODE_BUTTON_Z:      return 8;
            case KeyEvent.KEYCODE_BUTTON_MODE:   return 5;
            case KeyEvent.KEYCODE_DPAD_CENTER:   return 0;
            case KeyEvent.KEYCODE_ENTER:         return 0;
            case KeyEvent.KEYCODE_NUMPAD_ENTER:  return 0;
            case KeyEvent.KEYCODE_BACK:          return 4; /* Gamepad Share/Back key */
            case KeyEvent.KEYCODE_ESCAPE:        return 4;
            /* OEM Android ROM mappings for PS4/DualSense SHARE / Create / Select button */
            case KeyEvent.KEYCODE_MEDIA_RECORD:  return 4;
            case KeyEvent.KEYCODE_SYSRQ:         return 4;
            case KeyEvent.KEYCODE_SEARCH:        return 4;
            case KeyEvent.KEYCODE_EXPLORER:      return 4;
            case KeyEvent.KEYCODE_BOOKMARK:      return 4;
            case KeyEvent.KEYCODE_ASSIST:        return 4;
            case KeyEvent.KEYCODE_MENU:          return 5;
            default:                             return -1;
        }
    }

    /** Formats an XInput wButtons bitmask into readable Xbox button names for the live tester. */
    public static String formatXInputButtons(int wButtons) {
        if (wButtons == 0) return "---";
        StringBuilder sb = new StringBuilder();
        if ((wButtons & XI_A) != 0)          appendToken(sb, "A");
        if ((wButtons & XI_B) != 0)          appendToken(sb, "B");
        if ((wButtons & XI_X) != 0)          appendToken(sb, "X");
        if ((wButtons & XI_Y) != 0)          appendToken(sb, "Y");
        if ((wButtons & XI_LB) != 0)         appendToken(sb, "LB");
        if ((wButtons & XI_RB) != 0)         appendToken(sb, "RB");
        if ((wButtons & XI_LS) != 0)         appendToken(sb, "L3");
        if ((wButtons & XI_RS) != 0)         appendToken(sb, "R3");
        if ((wButtons & XI_START) != 0)      appendToken(sb, "START");
        if ((wButtons & XI_BACK) != 0)       appendToken(sb, "BACK");
        if ((wButtons & XI_DPAD_UP) != 0)    appendToken(sb, "↑");
        if ((wButtons & XI_DPAD_DOWN) != 0)  appendToken(sb, "↓");
        if ((wButtons & XI_DPAD_LEFT) != 0)  appendToken(sb, "←");
        if ((wButtons & XI_DPAD_RIGHT) != 0) appendToken(sb, "→");
        return sb.length() > 0 ? sb.toString() : "---";
    }

    private static void appendToken(StringBuilder sb, String tok) {
        if (sb.length() > 0) sb.append(' ');
        sb.append(tok);
    }

    /** Human-readable controller classification badge (highlights Xbox emulation for PS4 / Switch / Generic). */
    public static String describeControllerType(InputDevice dev) {
        if (dev == null) return "Genérico → Emulado Xbox";
        String name = dev.getName() != null ? dev.getName() : "";
        String low = name.toLowerCase(Locale.ROOT);
        int vid = dev.getVendorId();
        if (vid == 0x054C || low.contains("dualshock") || low.contains("dualsense") || low.contains("wireless controller") || low.contains("wireless black") || low.contains("ps4") || low.contains("ps5") || low.contains("ps3") || low.contains("playstation") || low.contains("sony")) {
            return "PlayStation (PS4/PS5) → Emulado como Xbox";
        }
        if (vid == 0x057E || low.contains("nintendo") || low.contains("pro controller") || low.contains("joy-con") || low.contains("switch")) {
            return "Nintendo Switch → Emulado como Xbox";
        }
        if (vid == 0x045E || low.contains("xbox") || low.contains("microsoft")) {
            return "Xbox (Nativo)";
        }
        return "Controle Genérico → Emulado como Xbox";
    }
}
