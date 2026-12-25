package com.skyrecom.le;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.DashPathEffect;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PorterDuff;
import android.graphics.PorterDuffColorFilter;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.util.DisplayMetrics;
import android.util.SparseArray;
import android.util.SparseIntArray;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.view.View;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * SKYRECOM LE — 4-Profile Dynamic Virtual Controls Overlay (Gameplay / Craft / Lockpick / Inventário).
 *
 * Features:
 *  - 4 independent customizable control presets with automatic context switching via nativeGetControlProfile()
 *  - Dynamic Add / Remove / Duplicate of ANY gamepad button, analog stick, D-Pad, Lockpick Rotary Dial,
 *    or keyboard/menu shortcut (Inventory I, Map M, Journal J, Magic P, Favorites Q, Console ~, F5/F9, 1..8, etc.)
 *  - Gameplay default ships WITHOUT Right Stick (touch-screen camera is completely decoupled from Right Stick)
 *  - Craft, Lockpick, and Inventário defaults ship WITH Right Stick; Lockpick ships with an exclusive
 *    high-precision Rotary Lockpick Dial (replaceable with normal sticks if desired)
 *  - Expanded themed button styles (Redondo, Quadrado, Nórdico, Daédrico, Élfico) + 10 color palettes
 *  - Calibrated Touch-Screen Camera ("Sensibilidade da Mira": 0.05x..0.80x, default 0.35x = 40%, no acceleration)
 *    + optional "Aprimorar Precisão" velocity-adaptive micro-smoothing filter (touch-camera only)
 *  - Raised Left Stick auto-sprint threshold to prevent accidental triggers
 *  - Optional translucent edit mode for live in-game layout positioning over gameplay
 */
public class VirtualGamepadView extends View {
    public static native void nativeSetVirtualGamepadState(int buttons, int lt, int rt, int lx, int ly, int rx, int ry);
    public static native boolean nativeHasPhysicalGamepad();
    public static native void nativeToggleConsole();
    public static native boolean nativeIsMapMenuOpen();
    public static native boolean nativeIsCursorMenuOpen();
    public static native int nativeGetControlProfile(); /* 0=Gameplay, 1=Inventory, 2=Craft, 3=Lockpick */
    public static native void nativeSendVirtualKey(int dikCode, boolean pressed);
    public static native void nativeSetTouchMouseMode(boolean active);
    public static native boolean nativeIsTouchMouseMode();
    public static native void nativeInjectMouseDelta(int dx, int dy, int dz, int buttonMask);
    public static native void nativeInjectTouchCameraMouse(int dx, int dy);
    public static native void nativeInjectNativeTouchCameraRadians(float dyawRad, float dpitchRad);
    public static native void nativeSetTouchCameraFingerDown(boolean down);
    public static native boolean nativeGetCursorNorm(float[] out2);
    public static native boolean nativeIsOverlayUiActive();
    public static native boolean nativeGetBackbufferInfo(int[] out3);
    public static native void nativeOverlayTouch(int action, int gx, int gy, int button);
    public static native void nativeOverlayScroll(int gx, int gy, int wheelDelta);

    /* 4 Context Profile Tabs (exact tab order requested by user) */
    public static final int PROFILE_GAMEPLAY  = 0;
    public static final int PROFILE_CRAFT     = 1;
    public static final int PROFILE_LOCKPICK  = 2;
    public static final int PROFILE_INVENTORY = 3;
    public static final int PROFILE_COUNT     = 4;

    public static final String[] PROFILE_NAMES = {
        "Gameplay", "Craft", "Lockpick", "Inventário"
    };

    /* Control item kinds */
    public static final int KIND_LSTICK            = 0;
    public static final int KIND_RSTICK            = 1;
    public static final int KIND_DPAD              = 2;
    public static final int KIND_GAMEPAD_BTN       = 3;
    public static final int KIND_KEY_BTN           = 4;
    public static final int KIND_LOCKPICK_DIAL     = 5;
    public static final int KIND_LOCKPICK_CYLINDER = 6;

    /* Legacy gamepad element IDs (used for PNG asset resolution & XInput mapping) */
    public static final int ELEM_LSTICK  = 0;
    public static final int ELEM_RSTICK  = 1;
    public static final int ELEM_DPAD    = 2;
    public static final int ELEM_A       = 3;
    public static final int ELEM_B       = 4;
    public static final int ELEM_X       = 5;
    public static final int ELEM_Y       = 6;
    public static final int ELEM_LB      = 7;
    public static final int ELEM_RB      = 8;
    public static final int ELEM_LT      = 9;
    public static final int ELEM_RT      = 10;
    public static final int ELEM_LS      = 11;
    public static final int ELEM_RS      = 12;
    public static final int ELEM_START   = 13;
    public static final int ELEM_BACK    = 14;
    public static final int ELEM_CONSOLE = 15;
    public static final int ELEM_LTRT    = 16;

    public static final String[] ELEM_DISPLAY_NAMES = {
        "Analógico Esq.", "Analógico Dir.", "D-Pad (Setas)",
        "Botão A", "Botão B", "Botão X", "Botão Y",
        "Botão LB", "Botão RB", "Gatilho LT", "Gatilho RT",
        "Botão L3", "Botão R3", "Botão Start", "Botão Select",
        "Console (~)", "Gatilho LT+RT"
    };

    /* 10 Skyrim-inspired color palettes */
    public static final String[] COLOR_IDS = {
        "default", "01_white", "02_nordic_ice", "03_dragon_gold",
        "04_daedric_crimson", "05_emerald_stamina", "06_arcane_purple",
        "07_nordic_rose", "08_dwemer_bronze", "09_imperial_steel"
    };

    public static final String[] COLOR_LABELS = {
        "Padrão", "Branco", "Gelo Nórdico", "Ouro Dracônico",
        "Carmesim", "Esmeralda", "Roxo Arcano",
        "Rosa Nórdico", "Bronze Dwemer", "Aço Imperial"
    };

    public static final int[] COLOR_HEX = {
        0x00000000, 0xFFFFFFFF, 0xFF67E8F9, 0xFFFBBF24,
        0xFFF87171, 0xFF4ADE80, 0xFFC084FC,
        0xFFF472B6, 0xFFD97706, 0xFF94A3B8
    };

    /* 5 Visual Button Themes/Shapes */
    public static final String[] BTN_SHAPE_LABELS = {
        "Redondo", "Quadrado", "Alt 1", "Alt 2", "Alt 3"
    };

    /* 4 Symbol Art Models (available across ALL 5 button themes & D-Pad) */
    public static final String[] SYMBOL_MODE_LABELS = {
        "Rúnico", "Ação Skyrim", "Ilustrado Skyrim", "Daédrico Dark"
    };

    /* Shared preferences keys (unified between Launcher & In-Game Drawer) */
    private static final String PREF_STYLE = "skyrecom_vbtn_styles_v2";
    private static final String KEY_PROFILES_JSON = "vpad_profiles_json_v4";
    private static final String KEY_RSTICK_TOUCH_CAM = "touch_mouse_cam_enabled_v3";
    /* New calibrated sensitivity bar: 0.05x .. 0.80x, default 0.35x = exactly 40% of bar! */
    public static final float CAM_SENS_MIN     = 0.05f;
    public static final float CAM_SENS_MAX     = 0.80f;
    public static final float CAM_SENS_DEFAULT = 0.35f;
    private static final String KEY_SCREEN_CAM_SENS_V4  = "touch_mouse_cam_sens_v4";
    private static final String KEY_SCREEN_CAM_PREC_V4  = "touch_mouse_cam_precision_v4";
    private static final String KEY_SCREEN_CAM_NATIVE   = "touch_cam_native_v2";
    private static final String KEY_SCREEN_CAM_NAT_SENS = "touch_cam_native_sens_v1";
    private static final String KEY_LOW_LATENCY_INPUT   = "low_latency_input_v1";
    private static final String KEY_ALWAYS_SHOW_CONSOLE = "always_show_console_v1";

    public static boolean isScreenCamEnabledPref(Context ctx) {
        return ctx.getSharedPreferences(PREF_STYLE, Context.MODE_PRIVATE)
            .getBoolean(KEY_RSTICK_TOUCH_CAM, true);
    }

    public static void setScreenCamEnabledPref(Context ctx, boolean enabled) {
        ctx.getSharedPreferences(PREF_STYLE, Context.MODE_PRIVATE)
            .edit().putBoolean(KEY_RSTICK_TOUCH_CAM, enabled).apply();
    }

    public static float getScreenCamSensitivityPref(Context ctx) {
        return clamp(ctx.getSharedPreferences(PREF_STYLE, Context.MODE_PRIVATE)
            .getFloat(KEY_SCREEN_CAM_SENS_V4, CAM_SENS_DEFAULT), CAM_SENS_MIN, CAM_SENS_MAX);
    }

    public static void setScreenCamSensitivityPref(Context ctx, float sens) {
        ctx.getSharedPreferences(PREF_STYLE, Context.MODE_PRIVATE)
            .edit().putFloat(KEY_SCREEN_CAM_SENS_V4, clamp(sens, CAM_SENS_MIN, CAM_SENS_MAX)).apply();
    }

    public static boolean isScreenCamPrecisionPref(Context ctx) {
        return ctx.getSharedPreferences(PREF_STYLE, Context.MODE_PRIVATE)
            .getBoolean(KEY_SCREEN_CAM_PREC_V4, false);
    }

    public static void setScreenCamPrecisionPref(Context ctx, boolean enabled) {
        ctx.getSharedPreferences(PREF_STYLE, Context.MODE_PRIVATE)
            .edit().putBoolean(KEY_SCREEN_CAM_PREC_V4, enabled).apply();
    }

    public static boolean isScreenCamNativePref(Context ctx) {
        return ctx.getSharedPreferences(PREF_STYLE, Context.MODE_PRIVATE)
            .getBoolean(KEY_SCREEN_CAM_NATIVE, true);
    }

    public static void setScreenCamNativePref(Context ctx, boolean enabled) {
        ctx.getSharedPreferences(PREF_STYLE, Context.MODE_PRIVATE)
            .edit().putBoolean(KEY_SCREEN_CAM_NATIVE, enabled).apply();
    }

    public static float getScreenCamNativeSensPref(Context ctx) {
        return clamp(ctx.getSharedPreferences(PREF_STYLE, Context.MODE_PRIVATE)
            .getFloat(KEY_SCREEN_CAM_NAT_SENS, CAM_SENS_DEFAULT), CAM_SENS_MIN, CAM_SENS_MAX);
    }

    public static void setScreenCamNativeSensPref(Context ctx, float sens) {
        ctx.getSharedPreferences(PREF_STYLE, Context.MODE_PRIVATE)
            .edit().putFloat(KEY_SCREEN_CAM_NAT_SENS, clamp(sens, CAM_SENS_MIN, CAM_SENS_MAX)).apply();
    }

    public static boolean isLowLatencyInputPref(Context ctx) {
        return ctx.getSharedPreferences(PREF_STYLE, Context.MODE_PRIVATE)
            .getBoolean(KEY_LOW_LATENCY_INPUT, false);
    }

    public static void setLowLatencyInputPref(Context ctx, boolean enabled) {
        ctx.getSharedPreferences(PREF_STYLE, Context.MODE_PRIVATE)
            .edit().putBoolean(KEY_LOW_LATENCY_INPUT, enabled).apply();
    }

    public static boolean isAlwaysShowConsolePref(Context ctx) {
        return ctx.getSharedPreferences(PREF_STYLE, Context.MODE_PRIVATE)
            .getBoolean(KEY_ALWAYS_SHOW_CONSOLE, false);
    }

    public static void setAlwaysShowConsolePref(Context ctx, boolean enabled) {
        ctx.getSharedPreferences(PREF_STYLE, Context.MODE_PRIVATE)
            .edit().putBoolean(KEY_ALWAYS_SHOW_CONSOLE, enabled).apply();
    }

    /* XInput bitmasks */
    private static final int XI_DPAD_UP    = 0x0001;
    private static final int XI_DPAD_DOWN  = 0x0002;
    private static final int XI_DPAD_LEFT  = 0x0004;
    private static final int XI_DPAD_RIGHT = 0x0008;
    private static final int XI_START      = 0x0010;
    private static final int XI_BACK       = 0x0020;
    private static final int XI_LS         = 0x0040;
    private static final int XI_RS         = 0x0080;
    private static final int XI_LB         = 0x0100;
    private static final int XI_RB         = 0x0200;
    private static final int XI_A          = 0x1000;
    private static final int XI_B          = 0x2000;
    private static final int XI_X          = 0x4000;
    private static final int XI_Y          = 0x8000;

    /* Catalog of addable keyboard/menu shortcut keys (DIK scancodes) */
    public static final class KeyCatalogEntry {
        public final String displayName;
        public final String shortLabel;
        public final int dikCode;
        public KeyCatalogEntry(String displayName, String shortLabel, int dikCode) {
            this.displayName = displayName;
            this.shortLabel = shortLabel;
            this.dikCode = dikCode;
        }
    }

    public static final KeyCatalogEntry[] KEY_CATALOG = {
        new KeyCatalogEntry("Print (Captura)",    "PRT",  0xB7),
        new KeyCatalogEntry("Inventário (I)",     "INV",  0x17),
        new KeyCatalogEntry("Mapa (M)",           "MAP",  0x32),
        new KeyCatalogEntry("Diário / Journal (J)","JOUR",0x24),
        new KeyCatalogEntry("Magia (P)",          "MAG",  0x19),
        new KeyCatalogEntry("Favoritos (Q)",      "FAV",  0x10),
        new KeyCatalogEntry("Console (~)",        ">_",   0x29),
        new KeyCatalogEntry("QuickSave (F5)",     "F5",   0x3F),
        new KeyCatalogEntry("QuickLoad (F9)",     "F9",   0x43),
        new KeyCatalogEntry("Ativar (E)",         "E",    0x12),
        new KeyCatalogEntry("Desembainhar (R)",   "R",    0x13),
        new KeyCatalogEntry("Grito / Poder (Z)",  "Z",    0x2C),
        new KeyCatalogEntry("Câmera (F)",         "F",    0x21),
        new KeyCatalogEntry("Esperar (T)",        "T",    0x14),
        new KeyCatalogEntry("Agachar (Ctrl)",     "CTRL", 0x1D),
        new KeyCatalogEntry("Correr (Alt)",       "ALT",  0x38),
        new KeyCatalogEntry("Pular (Espaço)",     "Space",0x39),
        new KeyCatalogEntry("Menu / Voltar (Tab)","TAB",  0x0F),
        new KeyCatalogEntry("Pausa (Esc)",        "ESC",  0x01),
        new KeyCatalogEntry("Atalho 1",           "1",    0x02),
        new KeyCatalogEntry("Atalho 2",           "2",    0x03),
        new KeyCatalogEntry("Atalho 3",           "3",    0x04),
        new KeyCatalogEntry("Atalho 4",           "4",    0x05),
        new KeyCatalogEntry("Atalho 5",           "5",    0x06),
        new KeyCatalogEntry("Atalho 6",           "6",    0x07),
        new KeyCatalogEntry("Atalho 7",           "7",    0x08),
        new KeyCatalogEntry("Atalho 8",           "8",    0x09),
        /* Teclas livres no Skyrim LE vanilla (controlmap.txt verificado) para mapear mods / MCM */
        new KeyCatalogEntry("Tecla F1 (Mod)",     "F1",   0x3B),
        new KeyCatalogEntry("Tecla F2 (Mod)",     "F2",   0x3C),
        new KeyCatalogEntry("Tecla F3 (Mod)",     "F3",   0x3D),
        new KeyCatalogEntry("Tecla F4 (Mod)",     "F4",   0x3E),
        new KeyCatalogEntry("Tecla F6 (Mod)",     "F6",   0x40),
        new KeyCatalogEntry("Tecla F7 (Mod)",     "F7",   0x41),
        new KeyCatalogEntry("Tecla F8 (Mod)",     "F8",   0x42),
        new KeyCatalogEntry("Tecla F10 (Mod)",    "F10",  0x44),
        new KeyCatalogEntry("Tecla F11 (Mod)",    "F11",  0x57),
        new KeyCatalogEntry("Tecla F12 (Mod)",    "F12",  0x58),
        new KeyCatalogEntry("Tecla B (Mod)",      "B",    0x30),
        new KeyCatalogEntry("Tecla G (Mod)",      "G",    0x22),
        new KeyCatalogEntry("Tecla H (Mod)",      "H",    0x23),
        new KeyCatalogEntry("Tecla K (Mod)",      "K",    0x25),
        new KeyCatalogEntry("Tecla O (Mod)",      "O",    0x18),
        new KeyCatalogEntry("Tecla U (Mod)",      "U",    0x16),
        new KeyCatalogEntry("Tecla V (Mod)",      "V",    0x2F),
    };

    public interface OnElementSelectedListener {
        void onElementSelected(int itemIndex, float normX);
    }

    public static class ControlItem {
        public int kind;          /* KIND_* */
        public int code;          /* legacy ELEM_* for gamepad/sticks/dpad, or DIK scancode for KIND_KEY_BTN */
        public String label;      /* Short display text on button (for KIND_KEY_BTN) */
        public String displayName;/* Inspector title */
        public float x, y, scale, opacity;
        public boolean visible;
        public int colorIdx;      /* 0..COLOR_HEX.length-1 */
        public int shape;         /* 0..4 for buttons; 0..1 for analogs/dpad */
        public int symbolMode;    /* 0 = Rúnico, 1 = Ação Skyrim, 2 = Ilustrado Skyrim, 3 = Daédrico Dark */
        public int rotationDeg;   /* -180..+180 (buttons only) */
        public float sensitivity; /* 0.25..2.50 (analogs & lockpick dial) */

        public ControlItem copy() {
            ControlItem c = new ControlItem();
            c.kind = kind; c.code = code; c.label = label; c.displayName = displayName;
            c.x = x; c.y = y; c.scale = scale; c.opacity = opacity; c.visible = visible;
            c.colorIdx = colorIdx; c.shape = shape; c.symbolMode = symbolMode;
            c.rotationDeg = rotationDeg; c.sensitivity = sensitivity;
            return c;
        }

        public boolean isAnalogLike() {
            return kind == KIND_LSTICK || kind == KIND_RSTICK
                || kind == KIND_LOCKPICK_DIAL || kind == KIND_LOCKPICK_CYLINDER;
        }

        public boolean isLockpickExclusive() {
            return kind == KIND_LOCKPICK_DIAL || kind == KIND_LOCKPICK_CYLINDER;
        }

        public boolean isGamepadAssetBtn() {
            return kind == KIND_GAMEPAD_BTN && code >= ELEM_A && code <= ELEM_BACK;
        }

        public boolean supportsSymbolModes() {
            return (kind == KIND_GAMEPAD_BTN && ((code >= ELEM_A && code <= ELEM_BACK) || code == ELEM_LTRT))
                || kind == KIND_DPAD;
        }

        public boolean isTriggerLtRt() {
            return kind == KIND_GAMEPAD_BTN && (code == ELEM_LT || code == ELEM_RT);
        }
    }

    /* Public settings shared with Launcher & Drawer */
    public boolean virtualEnabled = true;
    public boolean autoHideOnPhysical = true;
    public boolean rightStickTouchCamera = true;
    public float screenCamSensitivity = CAM_SENS_DEFAULT;
    public boolean screenCamPrecision = false;
    public boolean screenCamNative = true;
    public float screenCamNativeSens = CAM_SENS_DEFAULT;
    public boolean lowLatencyInput = false;
    public boolean alwaysShowConsole = false;
    public boolean touchMapEnabled = false;
    public float globalOpacity = 1.00f;
    public float globalScale = 1.0f;
    public float leftDeadzone = 0.18f;
    public float rightDeadzone = 0.20f;
    public float triggerDeadzone = 0.10f;
    public float lookSensitivity = 1.00f;

    /* 4 independent control profiles */
    @SuppressWarnings("unchecked")
    private final List<ControlItem>[] profiles = new ArrayList[PROFILE_COUNT];
    private final boolean[] ltRtLinked = new boolean[] { true, true, false, true };
    private int activeProfile = PROFILE_GAMEPLAY;
    private String boundGameRoot = "";

    private final boolean editMode;
    private boolean transparentEditBg = false;
    private int selectedIdx = 0;
    private int dragIdx = -1;
    private OnElementSelectedListener selectListener;

    /* Multitouch play state */
    private final SparseIntArray pointerToItem = new SparseIntArray();
    private final float[] pointerX = new float[32];
    private final float[] pointerY = new float[32];
    private boolean[] itemPressed = new boolean[64];
    private final boolean[] activeDikDown = new boolean[256];
    private float lStickX = 0f, lStickY = 0f;
    private float rStickX = 0f, rStickY = 0f;
    private float dialAngleRad = 0f; /* Lockpick rotary dial visual angle (-PI/2 .. +PI/2) */
    private float dialLastTouchAngle = 0f;
    private boolean dialTouching = false;
    private float cylAngleRad = 0f;  /* Lockpick cylinder torque angle (0 .. +PI/2, springs back on release) */
    private float cylLastTouchAngle = 0f;
    private float cylStartX = 0f;
    private boolean cylTouching = false;
    private int dpadMask = 0;
    private boolean leftStickAutoSprint = false;
    private boolean hiddenByPhysical = false;
    private int consoleOnlyPtrId = -1;
    private ControlItem fallbackConsoleItem = null;

    /* Touch-Screen Camera state (completely decoupled from Right Stick!) */
    private Runnable onScreenshotListener = null;
    public void setOnScreenshotListener(Runnable listener) { this.onScreenshotListener = listener; }
    private Runnable onOverlayKeyboardListener = null;
    public void setOnOverlayKeyboardListener(Runnable listener) { this.onOverlayKeyboardListener = listener; }
    private Runnable onOverlayDismissKeyboardListener = null;
    public void setOnOverlayDismissKeyboardListener(Runnable listener) { this.onOverlayDismissKeyboardListener = listener; }
    private int touchCamPointerId = -1;
    private float touchCamLastX = 0f, touchCamLastY = 0f;
    private float touchCamRemX = 0f, touchCamRemY = 0f;
    private float touchCamFiltDx = 0f, touchCamFiltDy = 0f;
    private long  touchCamLastTimeNs = 0L;
    private float touchCamSpeedEma = 0f;
    private float cachedDensity = 0f;
    private float cachedPxPerCm = 0f;
    private boolean[] prevItemPressed = new boolean[64];

    private void refreshCachedDisplayMetrics() {
        DisplayMetrics dm = getResources().getDisplayMetrics();
        float d = Math.max(1.0f, dm.density);
        float baseDpi = d * 160.0f;
        /* Guard against broken/asymmetric ROM xdpi/ydpi (common on Xiaomi/Motorola/budget panels):
         * trust hardware xdpi/ydpi only when both are sane and within 12% of each other. */
        float xdpi = dm.xdpi;
        float ydpi = dm.ydpi;
        float effDpi = baseDpi;
        if (xdpi >= baseDpi * 0.78f && xdpi <= baseDpi * 1.28f
                && ydpi >= baseDpi * 0.78f && ydpi <= baseDpi * 1.28f
                && Math.abs(xdpi - ydpi) <= baseDpi * 0.12f) {
            effDpi = 0.5f * (xdpi + ydpi);
        }
        cachedDensity = d;
        cachedPxPerCm = effDpi / 2.54f;
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        super.onSizeChanged(w, h, oldw, oldh);
        refreshCachedDisplayMetrics();
    }

    /* Touch Map overlay state */
    private static final int MAP_BTN_COUNT = 4;
    private static final int[] MAP_BTN_XINPUT = { XI_Y, XI_X, XI_START, XI_B };
    private static final String[] MAP_BTN_KEYS = { "Player Loc", "Local Map", "Journal", "Back" };
    private boolean mapModeActive = false;
    private final RectF[] mapBtnRects = new RectF[] { new RectF(), new RectF(), new RectF(), new RectF() };
    private final int[] mapBtnPtr = new int[] { -1, -1, -1, -1 };

    /* Paint & Drawing Caches (zero allocations in onDraw!) */
    private final Paint bmpPaint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
    private final Paint selStrokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint gridPaint = new Paint();
    private final Paint fillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint strokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF drawRect = new RectF();
    private final Path polyPath = new Path();
    private final Path iconPath = new Path();
    private final PorterDuffColorFilter[] colorFilters = new PorterDuffColorFilter[COLOR_HEX.length];
    private final PorterDuffColorFilter[] multiplyFilters = new PorterDuffColorFilter[COLOR_HEX.length];
    private final SparseArray<PorterDuffColorFilter> dynamicSrcInFilters = new SparseArray<>();

    /* Touch Mouse input state for cursor menus */
    private boolean cursorMenuOpen = false;
    private boolean overlayUiActive = false;
    private int lastModKeyDik = 0x01; /* Default ESC; updated whenever user presses any custom mod hotkey (e.g. K, F10) */
    private String lastModKeyLabel = "ESC";
    private boolean overlayRightClickArmed = false;
    private int overlayPtr1 = -1;
    private int overlayPtr2 = -1;
    private int overlayActiveBtn = 0;
    private boolean overlayScrolling = false;
    private float overlayScrollLastY = 0f;
    private float overlayScrollAccum = 0f;
    private final int[] overlayBbInfo = new int[3];
    private final int[] overlayGuestPt = new int[2];
    private final RectF overlayBarRect = new RectF();
    private final RectF overlayKbBtnRect = new RectF();
    private final RectF overlayRmbBtnRect = new RectF();
    private final RectF overlayCloseBtnRect = new RectF();
    private int overlayPillPtrId = -1;
    private int overlayPillHit = 0; /* 1=KB, 2=RMB, 3=Close/Hotkey */
    private boolean touchMouseActive = false;
    private int touchMousePtrId = -1;
    private float touchMouseLastX = 0f, touchMouseLastY = 0f;
    private float touchMouseDownX = 0f, touchMouseDownY = 0f;
    private long touchMouseDownMs = 0L;
    private boolean touchMouseMoved = false;
    private boolean touchMouseDragging = false;
    private final Runnable touchMouseClickReleaseTask = () -> {
        try { nativeInjectMouseDelta(0, 0, 0, 0); } catch (Throwable ignored) {}
    };
    private final Runnable touchMouseLongPressTask = () -> {
        if (touchMousePtrId >= 0 && !touchMouseMoved && cursorMenuOpen && touchMouseActive) {
            touchMouseDragging = true;
            try { nativeInjectMouseDelta(0, 0, 0, 1); } catch (Throwable ignored) {}
        }
    };

    private final Handler handler = new Handler(Looper.getMainLooper());
    private final Runnable physicalPollTask = new Runnable() {
        @Override public void run() {
            if (!editMode) {
                boolean phys = false;
                boolean mapOpen = false;
                boolean menuOpen = false;
                boolean nativeMouse = false;
                boolean ovActive = false;
                int nativeProf = 0;
                try { phys = nativeHasPhysicalGamepad(); } catch (Throwable ignored) {}
                if (touchMapEnabled) {
                    try { mapOpen = nativeIsMapMenuOpen(); } catch (Throwable ignored) {}
                }
                try { menuOpen = nativeIsCursorMenuOpen(); } catch (Throwable ignored) {}
                try { nativeMouse = nativeIsTouchMouseMode(); } catch (Throwable ignored) {}
                try { ovActive = nativeIsOverlayUiActive(); } catch (Throwable ignored) {}
                try { nativeProf = nativeGetControlProfile(); } catch (Throwable ignored) {}

                /* Map native priority profile (0=Gameplay, 1=Inventory, 2=Craft, 3=Lockpick) to UI profile index */
                int mappedProf = PROFILE_GAMEPLAY;
                if (nativeProf == 3) mappedProf = PROFILE_LOCKPICK;
                else if (nativeProf == 2) mappedProf = PROFILE_CRAFT;
                else if (nativeProf == 1) mappedProf = PROFILE_INVENTORY;

                boolean shouldHide = (!virtualEnabled) || (autoHideOnPhysical && phys);
                boolean changed = false;
                if (shouldHide != hiddenByPhysical) {
                    hiddenByPhysical = shouldHide;
                    changed = true;
                }
                if (mapOpen != mapModeActive) {
                    mapModeActive = mapOpen;
                    changed = true;
                }
                if (mappedProf != activeProfile) {
                    activeProfile = mappedProf;
                    dialAngleRad = 0f;
                    dialTouching = false;
                    cylAngleRad = 0f;
                    cylTouching = false;
                    changed = true;
                }
                if (menuOpen != cursorMenuOpen) {
                    cursorMenuOpen = menuOpen;
                    if (!cursorMenuOpen && touchMouseActive) {
                        deactivateTouchMouse(true);
                    }
                    changed = true;
                }
                if (touchMouseActive && !nativeMouse) {
                    deactivateTouchMouse(false);
                    changed = true;
                }
                if (ovActive != overlayUiActive) {
                    overlayUiActive = ovActive;
                    overlayPtr1 = -1;
                    overlayPtr2 = -1;
                    overlayScrolling = false;
                    overlayRightClickArmed = false;
                    overlayPillPtrId = -1;
                    overlayPillHit = 0;
                    if (!ovActive && onOverlayDismissKeyboardListener != null) {
                        onOverlayDismissKeyboardListener.run();
                    }
                    changed = true;
                }
                if (changed) {
                    clearInput();
                    invalidate();
                }
                handler.postDelayed(this, overlayUiActive ? 100 : 150);
            }
        }
    };

    public VirtualGamepadView(Context ctx, boolean editMode) {
        super(ctx);
        this.editMode = editMode;
        for (int i = 1; i < COLOR_HEX.length; i++) {
            colorFilters[i] = new PorterDuffColorFilter(COLOR_HEX[i], PorterDuff.Mode.SRC_IN);
            multiplyFilters[i] = new PorterDuffColorFilter(COLOR_HEX[i], PorterDuff.Mode.MULTIPLY);
        }
        for (int p = 0; p < PROFILE_COUNT; p++) {
            profiles[p] = new ArrayList<>();
        }
        applyDefaultsAllProfiles();
        loadStylePrefs();

        selStrokePaint.setStyle(Paint.Style.STROKE);
        selStrokePaint.setColor(0xEE38BDF8);
        selStrokePaint.setStrokeWidth(LauncherTheme.dp(ctx, 2.2f));
        selStrokePaint.setPathEffect(new DashPathEffect(new float[]{12f, 8f}, 0f));

        gridPaint.setColor(0x14FFFFFF);
        gridPaint.setStrokeWidth(1f);
        setFocusable(false);
    }

    public void setTransparentEditBackground(boolean transparent) {
        this.transparentEditBg = transparent;
        gridPaint.setColor(transparent ? 0x1AFFFFFF : 0x0EFFFFFF);
        invalidate();
    }

    public void bindGameRoot(String root) {
        this.boundGameRoot = root != null ? root : "";
        loadProfilesFromDiskOrPrefs(this.boundGameRoot);
    }

    public int getActiveProfile() {
        return activeProfile;
    }

    public void setActiveProfile(int profileIdx) {
        if (profileIdx < 0 || profileIdx >= PROFILE_COUNT) return;
        activeProfile = profileIdx;
        dragIdx = -1;
        List<ControlItem> items = getCurrentItems();
        selectedIdx = items.isEmpty() ? -1 : 0;
        if (selectListener != null) {
            selectListener.onElementSelected(selectedIdx, selectedIdx >= 0 ? items.get(selectedIdx).x : 0.5f);
        }
        invalidate();
    }

    public List<ControlItem> getCurrentItems() {
        return profiles[activeProfile];
    }

    public ControlItem getSelectedItem() {
        List<ControlItem> items = getCurrentItems();
        if (selectedIdx < 0 || selectedIdx >= items.size()) return null;
        return items.get(selectedIdx);
    }

    public int getSelectedElem() {
        return selectedIdx;
    }

    public void setOnElementSelectedListener(OnElementSelectedListener l) {
        this.selectListener = l;
    }

    public void selectElement(int idx) {
        List<ControlItem> items = getCurrentItems();
        if (idx < 0 || idx >= items.size()) {
            selectedIdx = -1;
            if (selectListener != null) selectListener.onElementSelected(-1, 0.5f);
        } else {
            selectedIdx = idx;
            if (selectListener != null) selectListener.onElementSelected(selectedIdx, items.get(selectedIdx).x);
        }
        invalidate();
    }

    public int addControlItem(ControlItem item) {
        if (item == null) return -1;
        /* Lockpick rotary dials are exclusive to Lockpick tab */
        if (item.isLockpickExclusive() && activeProfile != PROFILE_LOCKPICK) return -1;
        List<ControlItem> items = getCurrentItems();
        /* Offset slightly if another item already sits at the same center so duplicates are easy to grab */
        for (ControlItem ex : items) {
            if (Math.abs(ex.x - item.x) < 0.03f && Math.abs(ex.y - item.y) < 0.03f) {
                item.x = clamp(item.x + 0.055f, 0.06f, 0.94f);
                item.y = clamp(item.y + 0.055f, 0.10f, 0.90f);
            }
        }
        items.add(item);
        selectedIdx = items.size() - 1;
        if (selectListener != null) selectListener.onElementSelected(selectedIdx, item.x);
        invalidate();
        return selectedIdx;
    }

    public boolean removeSelectedItem() {
        List<ControlItem> items = getCurrentItems();
        if (selectedIdx < 0 || selectedIdx >= items.size()) return false;
        items.remove(selectedIdx);
        if (items.isEmpty()) {
            selectedIdx = -1;
        } else if (selectedIdx >= items.size()) {
            selectedIdx = items.size() - 1;
        }
        if (selectListener != null) {
            selectListener.onElementSelected(selectedIdx, selectedIdx >= 0 ? items.get(selectedIdx).x : 0.5f);
        }
        invalidate();
        return true;
    }

    /* ==================== Default Presets for All 4 Tabs ==================== */

    private static ControlItem mkGamepad(int elemCode, float x, float y, float scale, float op, int shape) {
        ControlItem c = new ControlItem();
        if (elemCode == ELEM_LSTICK) c.kind = KIND_LSTICK;
        else if (elemCode == ELEM_RSTICK) c.kind = KIND_RSTICK;
        else if (elemCode == ELEM_DPAD) c.kind = KIND_DPAD;
        else c.kind = KIND_GAMEPAD_BTN;
        c.code = elemCode;
        c.label = "";
        c.displayName = (elemCode >= 0 && elemCode < ELEM_DISPLAY_NAMES.length) ? ELEM_DISPLAY_NAMES[elemCode] : "Botão";
        c.x = x; c.y = y; c.scale = scale; c.opacity = op;
        c.visible = true; c.colorIdx = 0; c.shape = shape;
        c.symbolMode = 0; c.rotationDeg = 0; c.sensitivity = 1.0f;
        return c;
    }

    public static ControlItem mkKeyShortcut(String displayName, String shortLabel, int dikCode, float x, float y, float scale) {
        ControlItem c = new ControlItem();
        c.kind = KIND_KEY_BTN;
        c.code = dikCode;
        c.label = shortLabel;
        c.displayName = displayName;
        c.x = x; c.y = y; c.scale = scale; c.opacity = 0.88f;
        c.visible = true; c.colorIdx = 0; c.shape = 2; /* Nordic frame by default */
        c.symbolMode = 0; c.rotationDeg = 0; c.sensitivity = 1.0f;
        return c;
    }

    public static ControlItem mkLockpickDial(float x, float y, float scale) {
        ControlItem c = new ControlItem();
        c.kind = KIND_LOCKPICK_DIAL;
        c.code = ELEM_LSTICK;
        c.label = "";
        c.displayName = "Disco Giratório (Gazua)";
        c.x = x; c.y = y; c.scale = scale; c.opacity = 0.95f;
        c.visible = true; c.colorIdx = 3; /* Dragon Gold default */
        c.shape = 0; c.symbolMode = 0; c.rotationDeg = 0; c.sensitivity = 0.85f;
        return c;
    }

    public static ControlItem mkLockpickCylinder(float x, float y, float scale) {
        ControlItem c = new ControlItem();
        c.kind = KIND_LOCKPICK_CYLINDER;
        c.code = ELEM_RSTICK;
        c.label = "";
        c.displayName = "Roda da Fechadura (Trava)";
        c.x = x; c.y = y; c.scale = scale; c.opacity = 0.95f;
        c.visible = true; c.colorIdx = 2; /* Nordic Ice default */
        c.shape = 0; c.symbolMode = 0; c.rotationDeg = 0; c.sensitivity = 0.80f;
        return c;
    }

    public static ControlItem mkGamepadTemplate(int elemCode) {
        int shp = (elemCode == ELEM_LB || elemCode == ELEM_RB || elemCode == ELEM_LT || elemCode == ELEM_RT
            || elemCode == ELEM_LTRT || elemCode == ELEM_START || elemCode == ELEM_BACK) ? 1 : 0;
        return mkGamepad(elemCode, 0.50f, 0.52f, 1.0f, 0.95f, shp);
    }

    private void addUserBaseGameplayControls(List<ControlItem> list) {
        /* User's canonical Gameplay layout: ergonomic bottom-right linked LT+RT, upper A/B/X/Y cluster,
         * Nordic white RB, bottom-center MAP & JOUR shortcuts, no Right Stick */
        list.add(mkGamepad(ELEM_LSTICK, 0.1400f, 0.6800f, 1.27f, 1.00f, 0));
        list.add(mkGamepad(ELEM_DPAD,   0.3100f, 0.8000f, 0.95f, 1.00f, 0));
        list.add(mkGamepad(ELEM_A,      0.8676f, 0.5886f, 1.00f, 1.00f, 0));
        list.add(mkGamepad(ELEM_B,      0.9445f, 0.5815f, 1.00f, 1.00f, 0));
        list.add(mkGamepad(ELEM_X,      0.9340f, 0.7302f, 1.00f, 1.00f, 0));
        list.add(mkGamepad(ELEM_Y,      0.9076f, 0.4514f, 1.00f, 1.00f, 0));
        list.add(mkGamepad(ELEM_LB,     0.1528f, 0.1557f, 1.00f, 1.00f, 1));
        ControlItem rb = mkGamepad(ELEM_RB, 0.8918f, 0.2480f, 1.20f, 1.00f, 2);
        rb.colorIdx = 1;
        list.add(rb);
        list.add(mkGamepad(ELEM_LT,     0.7347f, 0.8473f, 1.85f, 1.00f, 0));
        list.add(mkGamepad(ELEM_RT,     0.8449f, 0.8089f, 1.85f, 1.00f, 0));
        list.add(mkGamepad(ELEM_LS,     0.2323f, 0.1865f, 0.88f, 0.95f, 0));
        list.add(mkGamepad(ELEM_RS,     0.8090f, 0.1553f, 0.88f, 0.95f, 0));
        list.add(mkGamepad(ELEM_START,  0.5700f, 0.1400f, 0.90f, 0.95f, 1));
        list.add(mkGamepad(ELEM_BACK,   0.4300f, 0.1400f, 0.90f, 0.95f, 1));
        list.add(mkKeyShortcut("Console (~)", ">_", 0x29, 0.0480f, 0.2200f, 0.78f));

        ControlItem mapBtn = mkKeyShortcut("Mapa (M)", "MAP", 0x32, 0.5446f, 0.9500f, 0.90f);
        mapBtn.opacity = 0.45f; mapBtn.colorIdx = 1; mapBtn.shape = 1;
        list.add(mapBtn);

        ControlItem jourBtn = mkKeyShortcut("Diário / Journal (J)", "JOUR", 0x24, 0.4577f, 0.9500f, 0.90f);
        jourBtn.opacity = 0.45f; jourBtn.colorIdx = 1; jourBtn.shape = 1;
        list.add(jourBtn);
    }

    public void applyDefaultsForProfile(int p) {
        List<ControlItem> list = profiles[p];
        list.clear();
        if (p == PROFILE_GAMEPLAY) {
            addUserBaseGameplayControls(list);
            ControlItem ltrt = mkGamepad(ELEM_LTRT, 0.7810f, 0.6842f, 0.76f, 0.95f, 0);
            ltrt.colorIdx = 1;
            list.add(ltrt);
            ltRtLinked[p] = true;
        } else if (p == PROFILE_LOCKPICK) {
            /* Lockpick: Dual Exclusive Rotary Dials — Left: Gazua (LX/LY angle), Right: Fechadura/Trava (RX torque) + B (Sair) */
            list.add(mkLockpickDial(0.18f, 0.64f, 1.12f));
            list.add(mkLockpickCylinder(0.82f, 0.64f, 1.12f));
            list.add(mkGamepad(ELEM_B, 0.91f, 0.22f, 0.94f, 0.95f, 0));
            ltRtLinked[p] = false;
        } else {
            /* Craft & Inventário: identical to user's Inventory layout (Gameplay + Right Stick + Space) */
            addUserBaseGameplayControls(list);
            list.add(mkGamepad(ELEM_RSTICK, 0.6100f, 0.6400f, 1.05f, 0.95f, 0));
            ControlItem spaceBtn = mkKeyShortcut("Pular (Espaço)", "Space", 0x39, 0.8280f, 0.4364f, 0.90f);
            spaceBtn.opacity = 0.88f; spaceBtn.colorIdx = 0; spaceBtn.shape = 1;
            list.add(spaceBtn);
            ltRtLinked[p] = true;
        }
    }

    /* ==================== LT + RT Linked Pair Helpers (Slide Combo & Synced Scale/Position) ==================== */

    public boolean isLtRtLinked() {
        return ltRtLinked[activeProfile];
    }

    public boolean hasBothLtAndRtInCurrentProfile() {
        List<ControlItem> items = getCurrentItems();
        return findGamepadBtnIndex(items, ELEM_LT) >= 0 && findGamepadBtnIndex(items, ELEM_RT) >= 0;
    }

    public void setLtRtLinked(boolean linked) {
        ltRtLinked[activeProfile] = linked;
        if (linked) {
            snapLinkedLtRtPair(getSelectedItem(), false);
        }
        invalidate();
    }

    public void syncLinkedScaleIfNeeded(ControlItem changed) {
        if (!ltRtLinked[activeProfile] || changed == null || !changed.isTriggerLtRt()) return;
        snapLinkedLtRtPair(changed, true);
    }

    private static int findGamepadBtnIndex(List<ControlItem> items, int elemCode) {
        for (int i = 0; i < items.size(); i++) {
            ControlItem it = items.get(i);
            if (it.kind == KIND_GAMEPAD_BTN && it.code == elemCode) return i;
        }
        return -1;
    }

    private void snapLinkedLtRtPair(ControlItem anchor, boolean keepMidpoint) {
        List<ControlItem> items = getCurrentItems();
        int ltIdx = findGamepadBtnIndex(items, ELEM_LT);
        int rtIdx = findGamepadBtnIndex(items, ELEM_RT);
        if (ltIdx < 0 || rtIdx < 0) return;
        ControlItem lt = items.get(ltIdx);
        ControlItem rt = items.get(rtIdx);

        float sc = (anchor != null && anchor.isTriggerLtRt()) ? anchor.scale : lt.scale;
        lt.scale = sc;
        rt.scale = sc;

        /* Side-by-side paired offset matching user's thumb-arc layout (LT left-lower, RT right-upper),
         * scaled proportionally with button scale & screen aspect so they never overlap or drift apart. */
        float ratio = sc / 1.85f;
        float dxNorm = 0.1102f * ratio;
        float dyNorm = -0.0384f * ratio;
        if (getWidth() > 0 && getHeight() > 0) {
            float rPx = itemBaseRadius(lt);
            float minDistPx = rPx * 1.92f;
            float curDistPx = (float) Math.hypot(dxNorm * getWidth(), dyNorm * getHeight());
            if (curDistPx < minDistPx && curDistPx > 1f) {
                float k = minDistPx / curDistPx;
                dxNorm *= k;
                dyNorm *= k;
            }
        }

        if (keepMidpoint) {
            float mx = (lt.x + rt.x) * 0.5f;
            float my = (lt.y + rt.y) * 0.5f;
            lt.x = mx - dxNorm * 0.5f;
            lt.y = my - dyNorm * 0.5f;
            rt.x = mx + dxNorm * 0.5f;
            rt.y = my + dyNorm * 0.5f;
        } else if (anchor == rt) {
            lt.x = rt.x - dxNorm;
            lt.y = rt.y - dyNorm;
        } else {
            rt.x = lt.x + dxNorm;
            rt.y = lt.y + dyNorm;
        }

        /* Shift pair together if clamped against screen edge so side-by-side spacing stays intact */
        float minX = Math.min(lt.x, rt.x), maxX = Math.max(lt.x, rt.x);
        float minY = Math.min(lt.y, rt.y), maxY = Math.max(lt.y, rt.y);
        float sx = 0f, sy = 0f;
        if (minX < 0.04f) sx = 0.04f - minX;
        else if (maxX > 0.96f) sx = 0.96f - maxX;
        if (minY < 0.06f) sy = 0.06f - minY;
        else if (maxY > 0.94f) sy = 0.94f - maxY;
        lt.x = clamp(lt.x + sx, 0.03f, 0.97f);
        rt.x = clamp(rt.x + sx, 0.03f, 0.97f);
        lt.y = clamp(lt.y + sy, 0.05f, 0.95f);
        rt.y = clamp(rt.y + sy, 0.05f, 0.95f);
    }

    public void applyDefaultsAllProfiles() {
        virtualEnabled = true;
        autoHideOnPhysical = true;
        rightStickTouchCamera = true;
        screenCamSensitivity = CAM_SENS_DEFAULT;
        screenCamPrecision = false;
        screenCamNative = true;
        screenCamNativeSens = CAM_SENS_DEFAULT;
        globalOpacity = 1.00f;
        globalScale = 1.00f;
        leftDeadzone = 0.18f;
        rightDeadzone = 0.20f;
        triggerDeadzone = 0.10f;
        lookSensitivity = 1.00f;
        for (int p = 0; p < PROFILE_COUNT; p++) {
            applyDefaultsForProfile(p);
        }
        selectedIdx = getCurrentItems().isEmpty() ? -1 : 0;
        invalidate();
    }

    public void applyDefaults() {
        applyDefaultsAllProfiles();
    }

    /* ==================== Unified Persistence (SharedPreferences + Config JSON) ==================== */

    public void loadStylePrefs() {
        SharedPreferences sp = getContext().getSharedPreferences(PREF_STYLE, Context.MODE_PRIVATE);
        rightStickTouchCamera = sp.getBoolean(KEY_RSTICK_TOUCH_CAM, true);
        screenCamSensitivity = clamp(sp.getFloat(KEY_SCREEN_CAM_SENS_V4, CAM_SENS_DEFAULT), CAM_SENS_MIN, CAM_SENS_MAX);
        screenCamPrecision = sp.getBoolean(KEY_SCREEN_CAM_PREC_V4, false);
        screenCamNative = sp.getBoolean(KEY_SCREEN_CAM_NATIVE, true);
        screenCamNativeSens = clamp(sp.getFloat(KEY_SCREEN_CAM_NAT_SENS, CAM_SENS_DEFAULT), CAM_SENS_MIN, CAM_SENS_MAX);
        lowLatencyInput = sp.getBoolean(KEY_LOW_LATENCY_INPUT, false);
        alwaysShowConsole = sp.getBoolean(KEY_ALWAYS_SHOW_CONSOLE, false);
        applyLowLatencyTouchDispatch();
        String json = sp.getString(KEY_PROFILES_JSON, "");
        if (json != null && !json.isEmpty()) {
            parseProfilesJson(json);
        }
    }

    public void loadProfilesFromDiskOrPrefs(String gameRoot) {
        loadStylePrefs();
        if (gameRoot != null && !gameRoot.isEmpty()) {
            File f = new File(gameRoot, "SKYRECOM/Recomp/Config/gamepad_profiles_v4.json");
            if (f.isFile() && f.length() > 4 && f.length() < 512 * 1024) {
                try (FileInputStream fis = new FileInputStream(f)) {
                    byte[] b = new byte[(int) f.length()];
                    int n = fis.read(b);
                    if (n > 0) {
                        String diskJson = new String(b, 0, n, StandardCharsets.UTF_8);
                        if (parseProfilesJson(diskJson)) {
                            getContext().getSharedPreferences(PREF_STYLE, Context.MODE_PRIVATE)
                                .edit().putString(KEY_PROFILES_JSON, diskJson).apply();
                        }
                    }
                } catch (Throwable ignored) {}
            }
        }
        invalidate();
    }

    public void saveStylePrefs() {
        saveProfilesToDiskAndPrefs(boundGameRoot);
    }

    public void saveProfilesToDiskAndPrefs(String gameRoot) {
        String json = serializeProfilesJson();
        if (json == null || json.isEmpty()) return;
        getContext().getSharedPreferences(PREF_STYLE, Context.MODE_PRIVATE)
            .edit()
            .putString(KEY_PROFILES_JSON, json)
            .apply();
        if (gameRoot != null && !gameRoot.isEmpty()) {
            try {
                File dir = new File(gameRoot, "SKYRECOM/Recomp/Config");
                if (!dir.isDirectory()) dir.mkdirs();
                File f = new File(dir, "gamepad_profiles_v4.json");
                try (FileOutputStream fos = new FileOutputStream(f)) {
                    fos.write(json.getBytes(StandardCharsets.UTF_8));
                }
            } catch (Throwable ignored) {}
        }
    }

    public void resetStylePrefs() {
        applyDefaultsForProfile(activeProfile);
        saveProfilesToDiskAndPrefs(boundGameRoot);
    }

    public void resetAllProfiles() {
        getContext().getSharedPreferences(PREF_STYLE, Context.MODE_PRIVATE)
            .edit().remove(KEY_PROFILES_JSON).apply();
        if (boundGameRoot != null && !boundGameRoot.isEmpty()) {
            try { new File(boundGameRoot, "SKYRECOM/Recomp/Config/gamepad_profiles_v4.json").delete(); } catch (Throwable ignored) {}
        }
        applyDefaultsAllProfiles();
        saveProfilesToDiskAndPrefs(boundGameRoot);
    }

    private String serializeProfilesJson() {
        try {
            JSONObject root = new JSONObject();
            root.put("ver", 8);
            JSONArray linkArr = new JSONArray();
            for (int p = 0; p < PROFILE_COUNT; p++) linkArr.put(ltRtLinked[p]);
            root.put("ltRtLink", linkArr);
            JSONArray pArr = new JSONArray();
            for (int p = 0; p < PROFILE_COUNT; p++) {
                JSONArray itemsArr = new JSONArray();
                for (ControlItem c : profiles[p]) {
                    JSONObject o = new JSONObject();
                    o.put("k", c.kind);
                    o.put("cd", c.code);
                    o.put("lb", c.label != null ? c.label : "");
                    o.put("dn", c.displayName != null ? c.displayName : "");
                    o.put("x", c.x);
                    o.put("y", c.y);
                    o.put("sc", c.scale);
                    o.put("op", c.opacity);
                    o.put("v", c.visible);
                    o.put("c", c.colorIdx);
                    o.put("sh", c.shape);
                    o.put("sm", c.symbolMode);
                    o.put("r", c.isAnalogLike() ? 0 : c.rotationDeg);
                    o.put("s", c.sensitivity);
                    itemsArr.put(o);
                }
                pArr.put(itemsArr);
            }
            root.put("profiles", pArr);
            return root.toString();
        } catch (Throwable ignored) {
            return "";
        }
    }

    private boolean parseProfilesJson(String json) {
        try {
            JSONObject root = new JSONObject(json);
            JSONArray pArr = root.optJSONArray("profiles");
            if (pArr == null || pArr.length() != PROFILE_COUNT) return false;
            int ver = root.optInt("ver", 4);
            JSONArray linkArr = root.optJSONArray("ltRtLink");
            for (int p = 0; p < PROFILE_COUNT; p++) {
                ltRtLinked[p] = (linkArr != null && p < linkArr.length())
                    ? linkArr.optBoolean(p, p != PROFILE_LOCKPICK)
                    : (p != PROFILE_LOCKPICK);
            }
            for (int p = 0; p < PROFILE_COUNT; p++) {
                JSONArray itemsArr = pArr.optJSONArray(p);
                if (itemsArr == null) continue;
                List<ControlItem> list = new ArrayList<>();
                for (int i = 0; i < itemsArr.length(); i++) {
                    JSONObject o = itemsArr.optJSONObject(i);
                    if (o == null) continue;
                    ControlItem c = new ControlItem();
                    c.kind = o.optInt("k", KIND_GAMEPAD_BTN);
                    c.code = o.optInt("cd", ELEM_A);
                    if (c.isLockpickExclusive() && p != PROFILE_LOCKPICK) continue;
                    c.label = o.optString("lb", "");
                    if (c.kind == KIND_KEY_BTN && (c.code == 0x24 || "DIÁR".equalsIgnoreCase(c.label))) {
                        c.label = "JOUR";
                    } else if (c.kind == KIND_KEY_BTN && (c.code == 0x39 || "SPC".equalsIgnoreCase(c.label))) {
                        c.label = "Space";
                    } else if (c.kind == KIND_LOCKPICK_DIAL || c.kind == KIND_LOCKPICK_CYLINDER) {
                        c.label = "";
                    }
                    c.displayName = o.optString("dn", "");
                    if (c.displayName.isEmpty()) {
                        c.displayName = (c.kind == KIND_LOCKPICK_DIAL) ? "Disco Giratório (Gazua)"
                            : (c.kind == KIND_LOCKPICK_CYLINDER) ? "Roda da Fechadura (Trava)"
                            : (c.kind == KIND_KEY_BTN ? c.label : (c.code >= 0 && c.code < ELEM_DISPLAY_NAMES.length ? ELEM_DISPLAY_NAMES[c.code] : "Botão"));
                    }
                    c.x = clamp((float) o.optDouble("x", 0.5), 0.03f, 0.97f);
                    c.y = clamp((float) o.optDouble("y", 0.5), 0.05f, 0.95f);
                    c.scale = clamp((float) o.optDouble("sc", 1.0), 0.50f, 2.00f);
                    c.opacity = clamp((float) o.optDouble("op", 1.0), 0.15f, 1.00f);
                    c.visible = o.optBoolean("v", true);
                    c.colorIdx = clampInt(o.optInt("c", 0), 0, COLOR_IDS.length - 1);
                    int maxSh = (c.isAnalogLike() || c.kind == KIND_DPAD) ? 1 : (BTN_SHAPE_LABELS.length - 1);
                    c.shape = clampInt(o.optInt("sh", 0), 0, maxSh);
                    c.symbolMode = clampInt(o.optInt("sm", 0), 0, SYMBOL_MODE_LABELS.length - 1);
                    c.rotationDeg = clampInt(o.optInt("r", 0), -180, 180);
                    c.sensitivity = clamp((float) o.optDouble("s", 1.0), 0.25f, 2.50f);
                    list.add(c);
                }
                profiles[p] = list;
            }
            /* Upgrade v4/v5/v6 -> v8: preserve user's Gameplay & Lockpick, apply latest defaults to Craft & Inventário */
            if (ver < 7) {
                applyDefaultsForProfile(PROFILE_CRAFT);
                applyDefaultsForProfile(PROFILE_INVENTORY);
                ltRtLinked[PROFILE_GAMEPLAY] = true;
            } else if (ver < 8) {
                /* Upgrade v7 -> v8: sync Craft preset to match user's current Inventory preset */
                List<ControlItem> inv = profiles[PROFILE_INVENTORY];
                if (inv != null && !inv.isEmpty()) {
                    List<ControlItem> craftCopy = new ArrayList<>();
                    for (ControlItem it : inv) craftCopy.add(it.copy());
                    profiles[PROFILE_CRAFT] = craftCopy;
                    ltRtLinked[PROFILE_CRAFT] = ltRtLinked[PROFILE_INVENTORY];
                } else {
                    applyDefaultsForProfile(PROFILE_CRAFT);
                }
            }
            /* Auto-upgrade untouched legacy 4-item Lockpick default (Dial+RStick+A+B) to Dual Rotary Lockpick */
            List<ControlItem> lp = profiles[PROFILE_LOCKPICK];
            if (lp != null && lp.size() == 4
                && lp.get(0).kind == KIND_LOCKPICK_DIAL
                && lp.get(1).kind == KIND_RSTICK
                && lp.get(2).kind == KIND_GAMEPAD_BTN && lp.get(2).code == ELEM_A
                && lp.get(3).kind == KIND_GAMEPAD_BTN && lp.get(3).code == ELEM_B) {
                applyDefaultsForProfile(PROFILE_LOCKPICK);
            }
            return true;
        } catch (Throwable ignored) {
            return false;
        }
    }

    /* Live in-game setters (called from InGameSettingsDrawer Controle tab) */
    public void setTouchMouseCamEnabledLive(boolean enabled) {
        rightStickTouchCamera = enabled;
        setScreenCamEnabledPref(getContext(), enabled);
        touchCamPointerId = -1;
        touchCamRemX = touchCamRemY = 0f;
        touchCamFiltDx = touchCamFiltDy = 0f;
        touchCamLastTimeNs = 0L;
        touchCamSpeedEma = 0f;
        try { nativeSetTouchCameraFingerDown(false); } catch (Throwable ignored) {}
        applyLowLatencyTouchDispatch();
        invalidate();
    }

    public void setTouchMouseCamSensLive(float sens) {
        screenCamSensitivity = clamp(sens, CAM_SENS_MIN, CAM_SENS_MAX);
        setScreenCamSensitivityPref(getContext(), screenCamSensitivity);
    }

    public void setTouchMouseCamPrecisionLive(boolean enabled) {
        screenCamPrecision = enabled;
        setScreenCamPrecisionPref(getContext(), enabled);
        touchCamFiltDx = touchCamFiltDy = 0f;
    }

    public void setTouchCamNativeLive(boolean enabled) {
        screenCamNative = enabled;
        setScreenCamNativePref(getContext(), enabled);
        touchCamRemX = touchCamRemY = 0f;
        touchCamFiltDx = touchCamFiltDy = 0f;
        touchCamSpeedEma = 0f;
    }

    public void setTouchCamNativeSensLive(float sens) {
        screenCamNativeSens = clamp(sens, CAM_SENS_MIN, CAM_SENS_MAX);
        setScreenCamNativeSensPref(getContext(), screenCamNativeSens);
    }

    public void setLowLatencyInputLive(boolean enabled) {
        lowLatencyInput = enabled;
        setLowLatencyInputPref(getContext(), enabled);
        applyLowLatencyTouchDispatch();
    }

    private void applyLowLatencyTouchDispatch() {
        if (Build.VERSION.SDK_INT >= 30) {
            try {
                /* Always keep touch pointer dispatch unbuffered while touch camera is active
                 * so raw 120-360Hz digitizer samples bypass Choreographer VSync batching. */
                int mask = (rightStickTouchCamera || lowLatencyInput)
                    ? InputDevice.SOURCE_CLASS_POINTER : 0;
                if (lowLatencyInput) mask |= InputDevice.SOURCE_CLASS_JOYSTICK;
                requestUnbufferedDispatch(mask);
            } catch (Throwable ignored) {}
        }
    }

    public void setVirtualEnabledLive(boolean enabled) {
        virtualEnabled = enabled;
        boolean phys = false;
        try { phys = nativeHasPhysicalGamepad(); } catch (Throwable ignored) {}
        hiddenByPhysical = (!virtualEnabled) || (autoHideOnPhysical && phys);
        clearInput();
        invalidate();
    }

    public void setAutoHideOnPhysicalLive(boolean autoHide) {
        autoHideOnPhysical = autoHide;
        boolean phys = false;
        try { phys = nativeHasPhysicalGamepad(); } catch (Throwable ignored) {}
        hiddenByPhysical = (!virtualEnabled) || (autoHideOnPhysical && phys);
        clearInput();
        invalidate();
    }

    public void setAlwaysShowConsoleLive(boolean alwaysShow) {
        alwaysShowConsole = alwaysShow;
        setAlwaysShowConsolePref(getContext(), alwaysShow);
        if (!alwaysShow) consoleOnlyPtrId = -1;
        invalidate();
    }

    private static boolean isConsoleControlItem(ControlItem c) {
        return c != null && ((c.kind == KIND_KEY_BTN && c.code == 0x29)
                          || (c.kind == KIND_GAMEPAD_BTN && c.code == ELEM_CONSOLE));
    }

    private ControlItem resolveAlwaysShowConsoleItem() {
        List<ControlItem> items = getCurrentItems();
        for (int i = 0; i < items.size(); i++) {
            ControlItem c = items.get(i);
            if (isConsoleControlItem(c)) return c;
        }
        List<ControlItem> gp = profiles[PROFILE_GAMEPLAY];
        if (gp != null) {
            for (int i = 0; i < gp.size(); i++) {
                ControlItem c = gp.get(i);
                if (isConsoleControlItem(c)) return c;
            }
        }
        if (fallbackConsoleItem == null) {
            fallbackConsoleItem = mkKeyShortcut("Console (~)", ">_", 0x29, 0.0480f, 0.2200f, 0.78f);
        }
        return fallbackConsoleItem;
    }

    public void refreshPhysicalVisibilityNow() {
        if (editMode) return;
        handler.post(() -> {
            boolean phys = false;
            try { phys = nativeHasPhysicalGamepad(); } catch (Throwable ignored) {}
            boolean shouldHide = (!virtualEnabled) || (autoHideOnPhysical && phys);
            if (shouldHide != hiddenByPhysical) {
                hiddenByPhysical = shouldHide;
                clearInput();
                invalidate();
            }
        });
    }

    /* Legacy gamepad.cfg compatibility (reads virtual_enabled / auto_hide / deadzones) */
    public void loadFromSerialized(String text) {
        if (text != null && !text.isEmpty()) {
            for (String raw : text.split("\n")) {
                String line = raw.trim();
                int eq = line.indexOf('=');
                if (eq <= 0) continue;
                String k = line.substring(0, eq).trim();
                String v = line.substring(eq + 1).trim();
                try {
                    if (k.equals("virtual_enabled")) virtualEnabled = Integer.parseInt(v) != 0;
                    else if (k.equals("auto_hide_on_physical")) autoHideOnPhysical = Integer.parseInt(v) != 0;
                    else if (k.equals("global_opacity")) globalOpacity = clamp(Float.parseFloat(v), 0.15f, 1.0f);
                    else if (k.equals("global_scale")) globalScale = clamp(Float.parseFloat(v), 0.60f, 1.50f);
                    else if (k.equals("left_deadzone")) leftDeadzone = clamp(Float.parseFloat(v), 0.0f, 0.60f);
                    else if (k.equals("right_deadzone")) rightDeadzone = clamp(Float.parseFloat(v), 0.0f, 0.60f);
                    else if (k.equals("trigger_deadzone")) triggerDeadzone = clamp(Float.parseFloat(v), 0.0f, 0.50f);
                    else if (k.equals("look_sensitivity")) lookSensitivity = clamp(Float.parseFloat(v), 0.25f, 2.50f);
                } catch (Exception ignored) {}
            }
        }
        loadProfilesFromDiskOrPrefs(boundGameRoot);
    }

    public String serialize() {
        StringBuilder sb = new StringBuilder();
        sb.append("virtual_enabled=").append(virtualEnabled ? 1 : 0).append('\n');
        sb.append("auto_hide_on_physical=").append(autoHideOnPhysical ? 1 : 0).append('\n');
        sb.append(String.format(Locale.US, "global_opacity=%.3f\n", globalOpacity));
        sb.append(String.format(Locale.US, "global_scale=%.3f\n", globalScale));
        sb.append(String.format(Locale.US, "left_deadzone=%.3f\n", leftDeadzone));
        sb.append(String.format(Locale.US, "right_deadzone=%.3f\n", rightDeadzone));
        sb.append(String.format(Locale.US, "trigger_deadzone=%.3f\n", triggerDeadzone));
        sb.append(String.format(Locale.US, "look_sensitivity=%.3f\n", lookSensitivity));
        return sb.toString();
    }

    /* ==================== Lifecycle & Input Reset ==================== */

    @Override
    protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        if (!editMode) {
            handler.removeCallbacks(physicalPollTask);
            handler.postDelayed(physicalPollTask, 150);
        }
    }

    @Override
    protected void onDetachedFromWindow() {
        handler.removeCallbacks(physicalPollTask);
        handler.removeCallbacks(touchMouseClickReleaseTask);
        handler.removeCallbacks(touchMouseLongPressTask);
        if (!editMode) clearInput();
        super.onDetachedFromWindow();
    }

    public void clearInput() {
        pointerToItem.clear();
        for (int i = 0; i < itemPressed.length; i++) itemPressed[i] = false;
        for (int d = 1; d < activeDikDown.length; d++) {
            if (activeDikDown[d]) {
                activeDikDown[d] = false;
                try { nativeSendVirtualKey(d, false); } catch (Throwable ignored) {}
            }
        }
        lStickX = lStickY = rStickX = rStickY = 0f;
        dialTouching = false;
        cylAngleRad = 0f;
        cylTouching = false;
        dpadMask = 0;
        leftStickAutoSprint = false;
        touchCamPointerId = -1;
        touchCamRemX = touchCamRemY = 0f;
        touchCamFiltDx = touchCamFiltDy = 0f;
        touchCamLastTimeNs = 0L;
        touchCamSpeedEma = 0f;
        try { nativeSetTouchCameraFingerDown(false); } catch (Throwable ignored) {}
        consoleOnlyPtrId = -1;
        lastDrawnBtns = -1;
        deactivateTouchMouse(true);
        try { nativeSetVirtualGamepadState(0, 0, 0, 0, 0, 0, 0); } catch (Throwable ignored) {}
        invalidate();
    }

    private void deactivateTouchMouse(boolean notifyNative) {
        handler.removeCallbacks(touchMouseClickReleaseTask);
        handler.removeCallbacks(touchMouseLongPressTask);
        if (touchMouseDragging) {
            try { nativeInjectMouseDelta(0, 0, 0, 0); } catch (Throwable ignored) {}
        }
        touchMouseActive = false;
        touchMousePtrId = -1;
        touchMouseDragging = false;
        touchMouseMoved = false;
        if (notifyNative) {
            try { nativeSetTouchMouseMode(false); } catch (Throwable ignored) {}
        }
    }

    /* ==================== Geometry & Hit-Testing ==================== */

    private float itemCx(ControlItem c) { return c.x * getWidth(); }
    private float itemCy(ControlItem c) { return c.y * getHeight(); }

    private float itemBaseRadius(ControlItem c) {
        int w = getWidth(), h = getHeight();
        float minDim = Math.max(1f, Math.min(w, h));
        /* Universal screen aspect adaptation: 1.00x exact on 19.5:9 / 20:9 / 21:9 phones,
         * softly scaled down on narrower 16:9 / 16:10 / 4:3 tablets so LT+RT & A/B/X/Y never overlap! */
        float aspect = (w > 0 && h > 0) ? ((float) w / (float) h) : 2.0f;
        float aspectScale = (aspect < 1.95f) ? clamp(aspect / 1.95f, 0.65f, 1.0f) : 1.0f;
        float frac;
        if (c.kind == KIND_LOCKPICK_DIAL || c.kind == KIND_LOCKPICK_CYLINDER) frac = 0.175f;
        else if (c.kind == KIND_LSTICK || c.kind == KIND_RSTICK) frac = 0.145f;
        else if (c.kind == KIND_DPAD) frac = 0.118f;
        else if (c.kind == KIND_KEY_BTN) frac = 0.062f;
        else if (c.code == ELEM_LS || c.code == ELEM_RS || c.code == ELEM_START || c.code == ELEM_BACK) frac = 0.060f;
        else frac = 0.072f;
        return minDim * aspectScale * frac * c.scale * globalScale;
    }

    private float itemHalfW(ControlItem c) {
        float r = itemBaseRadius(c);
        if (c.kind == KIND_KEY_BTN) return r * 1.18f;
        if (c.kind == KIND_GAMEPAD_BTN && c.code == ELEM_LTRT && c.shape != 0) {
            return r * 1.48f;
        }
        if (c.kind == KIND_GAMEPAD_BTN && c.shape == 1 && (c.code == ELEM_LB || c.code == ELEM_RB || c.code == ELEM_LT || c.code == ELEM_RT || c.code == ELEM_START || c.code == ELEM_BACK)) {
            return r * 1.40f;
        }
        return r;
    }

    private float itemHalfH(ControlItem c) {
        float r = itemBaseRadius(c);
        if (c.kind == KIND_KEY_BTN) return r * 0.80f;
        if (c.kind == KIND_GAMEPAD_BTN && c.code == ELEM_LTRT && c.shape != 0) {
            return r * 0.78f;
        }
        if (c.kind == KIND_GAMEPAD_BTN && c.shape == 1 && (c.code == ELEM_LB || c.code == ELEM_RB || c.code == ELEM_LT || c.code == ELEM_RT || c.code == ELEM_START || c.code == ELEM_BACK)) {
            return r * 0.72f;
        }
        return r;
    }

    private boolean isPointOverItem(float tx, float ty, ControlItem c, float padMult) {
        float cx = itemCx(c), cy = itemCy(c);
        float hw = itemHalfW(c) * padMult;
        float hh = itemHalfH(c) * padMult;
        return Math.abs(tx - cx) <= hw && Math.abs(ty - cy) <= hh;
    }

    private int hitTest(float tx, float ty) {
        List<ControlItem> items = getCurrentItems();
        int best = -1;
        float bestDist = Float.MAX_VALUE;
        for (int i = items.size() - 1; i >= 0; i--) {
            ControlItem c = items.get(i);
            if (!editMode && !c.visible) continue;
            float cx = itemCx(c), cy = itemCy(c);
            float hw = itemHalfW(c) * 1.18f;
            float hh = itemHalfH(c) * 1.18f;
            float dx = tx - cx, dy = ty - cy;
            if (Math.abs(dx) <= hw && Math.abs(dy) <= hh) {
                float d = dx * dx + dy * dy;
                if (d < bestDist) {
                    bestDist = d;
                    best = i;
                }
            }
        }
        return best;
    }

    private boolean isInLeftStickCameraGuard(float tx, float ty) {
        if (activeProfile != PROFILE_GAMEPLAY) return false;
        List<ControlItem> items = getCurrentItems();
        for (int i = 0; i < items.size(); i++) {
            ControlItem c = items.get(i);
            if (!c.visible || c.kind != KIND_LSTICK) continue;
            float cx = itemCx(c), cy = itemCy(c);
            float r = Math.max(1f, itemBaseRadius(c));
            float dx = tx - cx, dy = ty - cy;
            /* Reject accidental left-palm / left-thumb touches around Left Stick from grabbing touch camera */
            if (dx * dx + dy * dy <= (r * 1.95f) * (r * 1.95f)) {
                return true;
            }
            if (c.x < 0.45f && tx <= cx + r * 1.45f && ty >= cy - r * 1.45f) {
                return true;
            }
        }
        return false;
    }

    /* ==================== Play-State Dispatch (Zero Redundant Redraws) ==================== */

    private int lastDrawnBtns = -1;
    private float lastDrawnLx = 0f, lastDrawnLy = 0f, lastDrawnRx = 0f, lastDrawnRy = 0f, lastDrawnDial = 0f, lastDrawnCyl = 0f;
    private boolean lastDrawnAutoSprint = false;
    private int lastDrawnKeyHash = 0;

    private void recomputeAndDispatchPlayState() {
        List<ControlItem> items = getCurrentItems();
        if (itemPressed.length < items.size()) {
            itemPressed = new boolean[Math.max(64, items.size() * 2)];
        }
        for (int i = 0; i < items.size(); i++) itemPressed[i] = false;

        boolean[] nextDik = new boolean[256];
        lStickX = lStickY = rStickX = rStickY = 0f;
        dpadMask = 0;
        boolean nextAutoSprint = false;
        boolean nextDialTouching = false;
        boolean nextCylTouching = false;
        int btns = 0;
        int lt = 0, rt = 0;

        for (int i = 0; i < pointerToItem.size(); i++) {
            int pid = pointerToItem.keyAt(i);
            int idx = pointerToItem.valueAt(i);
            if (idx < 0 || idx >= items.size() || pid < 0 || pid >= pointerX.length) continue;
            ControlItem c = items.get(idx);
            itemPressed[idx] = true;
            float dx = pointerX[pid] - itemCx(c);
            float dy = pointerY[pid] - itemCy(c);
            float r = Math.max(1f, itemBaseRadius(c));

            if (c.kind == KIND_LSTICK || c.kind == KIND_RSTICK) {
                float nx = (dx / r) * c.sensitivity;
                float ny = (-dy / r) * c.sensitivity;
                float mag = (float) Math.hypot(nx, ny);
                if (mag > 1.0f) { nx /= mag; ny /= mag; }
                if (c.kind == KIND_LSTICK) {
                    lStickX = nx; lStickY = ny;
                    /* Raised auto-sprint threshold on Left Stick to avoid accidental triggers */
                    if (!cursorMenuOpen && activeProfile == PROFILE_GAMEPLAY) {
                        float rawUp = -dy / r;
                        float rawHoriz = Math.abs(dx / r);
                        if (leftStickAutoSprint) {
                            nextAutoSprint = (rawUp >= 1.16f && rawHoriz <= rawUp * 0.68f);
                        } else {
                            nextAutoSprint = (rawUp >= 1.38f && rawHoriz <= rawUp * 0.52f);
                        }
                    }
                } else {
                    rStickX = nx; rStickY = ny;
                }
            } else if (c.kind == KIND_LOCKPICK_DIAL) {
                nextDialTouching = true;
                float dist = (float) Math.hypot(dx, dy);
                if (dist > r * 0.14f) {
                    /* Finger angle relative to top-center (0 rad = straight up, -PI/2 = left, +PI/2 = right) */
                    float touchAngle = (float) Math.atan2(dx, -dy);
                    if (!dialTouching) {
                        dialLastTouchAngle = touchAngle;
                    }
                    float delta = touchAngle - dialLastTouchAngle;
                    while (delta > (float) Math.PI)  delta -= (float) (2.0 * Math.PI);
                    while (delta < (float) -Math.PI) delta += (float) (2.0 * Math.PI);
                    dialLastTouchAngle = touchAngle;
                    /* Smooth high-precision rotary dial: incremental angular drag with sensitivity */
                    dialAngleRad = clamp(dialAngleRad + delta * 0.85f * c.sensitivity, (float) (-Math.PI * 0.5), (float) (Math.PI * 0.5));
                }
                /* Drive Skyrim lockpick angle via full 2D Left Stick polar vector (sin(a), cos(a)) so
                 * atan2(LX, LY) == dialAngleRad across the entire -90°..+90° arc! Releasing holds pick in place. */
                lStickX = clamp((float) Math.sin(dialAngleRad), -1.0f, 1.0f);
                lStickY = clamp((float) Math.cos(dialAngleRad), -1.0f, 1.0f);
            } else if (c.kind == KIND_LOCKPICK_CYLINDER) {
                nextCylTouching = true;
                float dist = (float) Math.hypot(dx, dy);
                if (!cylTouching) {
                    cylLastTouchAngle = (float) Math.atan2(dx, -dy);
                    cylStartX = dx;
                    cylAngleRad = 0f;
                } else if (dist > r * 0.22f) {
                    float touchAngle = (float) Math.atan2(dx, -dy);
                    float delta = touchAngle - cylLastTouchAngle;
                    while (delta > (float) Math.PI)  delta -= (float) (2.0 * Math.PI);
                    while (delta < (float) -Math.PI) delta += (float) (2.0 * Math.PI);
                    cylLastTouchAngle = touchAngle;
                    /* Turning either clockwise or counter-clockwise around the ring ramps lock torque smoothly */
                    cylAngleRad = clamp(cylAngleRad + delta * 0.90f * c.sensitivity, (float) (-Math.PI * 0.5), (float) (Math.PI * 0.5));
                } else {
                    float hDelta = (dx - cylStartX) / Math.max(1f, r);
                    cylAngleRad = clamp(hDelta * (float) (Math.PI * 0.5) * c.sensitivity, (float) (-Math.PI * 0.5), (float) (Math.PI * 0.5));
                }
                /* Drive Skyrim lock cylinder rotation via Right Stick X (-1.0 .. +1.0); springs back on release */
                float torque = clamp(cylAngleRad / (float) (Math.PI * 0.5), -1.0f, 1.0f);
                rStickX = torque;
                rStickY = 0f;
            } else if (c.kind == KIND_DPAD) {
                float dead = r * 0.22f;
                if (dy < -dead) dpadMask |= XI_DPAD_UP;
                if (dy >  dead) dpadMask |= XI_DPAD_DOWN;
                if (dx < -dead) dpadMask |= XI_DPAD_LEFT;
                if (dx >  dead) dpadMask |= XI_DPAD_RIGHT;
            } else if (c.kind == KIND_GAMEPAD_BTN) {
                switch (c.code) {
                    case ELEM_A:     btns |= XI_A; break;
                    case ELEM_B:     btns |= XI_B; break;
                    case ELEM_X:     btns |= XI_X; break;
                    case ELEM_Y:     btns |= XI_Y; break;
                    case ELEM_LB:    btns |= XI_LB; break;
                    case ELEM_RB:    btns |= XI_RB; break;
                    case ELEM_LS:    btns |= XI_LS; break;
                    case ELEM_RS:    btns |= XI_RS; break;
                    case ELEM_START: btns |= XI_START; break;
                    case ELEM_BACK:  btns |= XI_BACK; break;
                    case ELEM_LT:
                        lt = 255;
                        if (ltRtLinked[activeProfile]) {
                            int rtIdx = findGamepadBtnIndex(items, ELEM_RT);
                            if (rtIdx >= 0) {
                                ControlItem rtItem = items.get(rtIdx);
                                if (rtItem.visible && isPointOverItem(pointerX[pid], pointerY[pid], rtItem, 1.15f)) {
                                    rt = 255;
                                    if (rtIdx < itemPressed.length) itemPressed[rtIdx] = true;
                                }
                            }
                        }
                        break;
                    case ELEM_RT:
                        rt = 255;
                        if (ltRtLinked[activeProfile]) {
                            int ltIdx = findGamepadBtnIndex(items, ELEM_LT);
                            if (ltIdx >= 0) {
                                ControlItem ltItem = items.get(ltIdx);
                                if (ltItem.visible && isPointOverItem(pointerX[pid], pointerY[pid], ltItem, 1.15f)) {
                                    lt = 255;
                                    if (ltIdx < itemPressed.length) itemPressed[ltIdx] = true;
                                }
                            }
                        }
                        break;
                    case ELEM_LTRT:
                        lt = 255;
                        rt = 255;
                        break;
                }
            } else if (c.kind == KIND_KEY_BTN) {
                if (c.code > 0 && c.code < 256) {
                    nextDik[c.code] = true;
                    /* Remember last pressed custom mod hotkey (excludes Console ~, Print, and quickslots 1..8) */
                    if (c.code != 0x29 && c.code != 0xB7 && !(c.code >= 0x02 && c.code <= 0x09)) {
                        lastModKeyDik = c.code;
                        lastModKeyLabel = (c.label != null && !c.label.isEmpty()) ? c.label : "ESC";
                    }
                }
            }
        }

        dialTouching = nextDialTouching;
        if (!nextCylTouching) {
            cylAngleRad = 0f;
        }
        cylTouching = nextCylTouching;
        leftStickAutoSprint = nextAutoSprint;
        btns |= dpadMask;
        if (leftStickAutoSprint) btns |= XI_LB;

        /* Edge-triggered virtual keyboard/menu key events */
        int keyHash = 0;
        for (int d = 1; d < 256; d++) {
            if (nextDik[d]) keyHash = keyHash * 31 + d;
            if (nextDik[d] != activeDikDown[d]) {
                activeDikDown[d] = nextDik[d];
                if (d == 0x29) {
                    if (!nextDik[d]) {
                        try { nativeToggleConsole(); } catch (Throwable ignored) {}
                    }
                } else if (d == 0xB7) {
                    if (!nextDik[d] && onScreenshotListener != null) {
                        onScreenshotListener.run();
                    }
                } else {
                    try { nativeSendVirtualKey(d, nextDik[d]); } catch (Throwable ignored) {}
                }
            }
        }

        int lx = Math.round(lStickX * 32767f);
        int ly = Math.round(lStickY * 32767f);
        int rx = Math.round(rStickX * 32767f);
        int ry = Math.round(rStickY * 32767f);
        try {
            nativeSetVirtualGamepadState(btns, lt, rt, lx, ly, rx, ry);
        } catch (Throwable ignored) {}

        int visBtns = btns | (lt > 0 ? 0x10000 : 0) | (rt > 0 ? 0x20000 : 0);
        boolean lStickChanged = Math.abs(lStickX - lastDrawnLx) > 0.032f || Math.abs(lStickY - lastDrawnLy) > 0.032f
            || (leftStickAutoSprint != lastDrawnAutoSprint);
        boolean rStickChanged = Math.abs(rStickX - lastDrawnRx) > 0.032f || Math.abs(rStickY - lastDrawnRy) > 0.032f;
        boolean dialChanged   = Math.abs(dialAngleRad - lastDrawnDial) > 0.020f;
        boolean cylChanged    = Math.abs(cylAngleRad - lastDrawnCyl) > 0.020f;
        boolean btnsChanged   = (visBtns != lastDrawnBtns) || (keyHash != lastDrawnKeyHash);
        boolean needRedraw    = btnsChanged || lStickChanged || rStickChanged || dialChanged || cylChanged;
        if (needRedraw) {
            boolean firstDraw = (lastDrawnBtns == -1);
            int prevVisBtns = lastDrawnBtns;
            lastDrawnBtns = visBtns;
            lastDrawnKeyHash = keyHash;
            lastDrawnAutoSprint = leftStickAutoSprint;
            lastDrawnLx = lStickX; lastDrawnLy = lStickY;
            lastDrawnRx = rStickX; lastDrawnRy = rStickY;
            lastDrawnDial = dialAngleRad;
            lastDrawnCyl = cylAngleRad;

            if (prevItemPressed.length < itemPressed.length) {
                prevItemPressed = new boolean[itemPressed.length];
            }
            if (firstDraw || getWidth() <= 0 || getHeight() <= 0) {
                for (int i = 0; i < items.size(); i++) prevItemPressed[i] = itemPressed[i];
                invalidate();
            } else {
                /* Software-canvas UI-thread optimization: only dirty the bounding box of controls
                 * whose visual state actually changed (~30x fewer pixels repainted while walking + aiming). */
                int dL = Integer.MAX_VALUE, dT = Integer.MAX_VALUE;
                int dR = Integer.MIN_VALUE, dB = Integer.MIN_VALUE;
                boolean dpadChanged = ((visBtns & 0x0F) != (prevVisBtns & 0x0F));
                boolean ltrtChanged = ((visBtns & 0x30000) != (prevVisBtns & 0x30000));
                for (int i = 0; i < items.size(); i++) {
                    ControlItem c = items.get(i);
                    boolean pressChanged = (itemPressed[i] != prevItemPressed[i]);
                    prevItemPressed[i] = itemPressed[i];
                    if (!c.visible) continue;
                    boolean itemDirty = pressChanged
                        || (c.kind == KIND_LSTICK && lStickChanged)
                        || (c.kind == KIND_RSTICK && rStickChanged)
                        || (c.kind == KIND_DPAD && dpadChanged)
                        || (c.kind == KIND_LOCKPICK_DIAL && dialChanged)
                        || (c.kind == KIND_LOCKPICK_CYLINDER && cylChanged)
                        || (ltRtLinked[activeProfile] && ltrtChanged && c.isTriggerLtRt());
                    if (itemDirty) {
                        float cx = itemCx(c), cy = itemCy(c);
                        float pad = Math.max(itemHalfW(c), itemHalfH(c)) * 1.85f
                            + (c.kind == KIND_LSTICK ? 48f : 18f);
                        int l = Math.max(0, (int) Math.floor(cx - pad));
                        int t = Math.max(0, (int) Math.floor(cy - pad));
                        int r = Math.min(getWidth(), (int) Math.ceil(cx + pad));
                        int b = Math.min(getHeight(), (int) Math.ceil(cy + pad));
                        if (l < dL) dL = l;
                        if (t < dT) dT = t;
                        if (r > dR) dR = r;
                        if (b > dB) dB = b;
                    }
                }
                if (dL < dR && dT < dB) {
                    invalidateDirtyRect(dL, dT, dR, dB);
                } else {
                    invalidate();
                }
            }
        }
    }

    @SuppressWarnings("deprecation")
    private void invalidateDirtyRect(int l, int t, int r, int b) {
        invalidate(l, t, r, b);
    }

    /* ==================== Universal Win32 / ImGui Overlay Direct 1:1 Touch ==================== */

    private void layoutOverlayTopBar() {
        int vw = getWidth(), vh = getHeight();
        if (vw <= 0 || vh <= 0) return;
        float btnH = LauncherTheme.dp(getContext(), 28f);
        float gap  = LauncherTheme.dp(getContext(), 6f);
        float padX = LauncherTheme.dp(getContext(), 8f);
        float padY = LauncherTheme.dp(getContext(), 4f);
        float wKb    = LauncherTheme.dp(getContext(), 44f);
        float wRmb   = LauncherTheme.dp(getContext(), 48f);
        float wClose = LauncherTheme.dp(getContext(), 54f);
        float totalW = padX * 2f + wKb + gap + wRmb + gap + wClose;
        float totalH = btnH + padY * 2f;
        float topY   = LauncherTheme.dp(getContext(), 6f);
        float leftX  = (vw - totalW) * 0.5f;
        overlayBarRect.set(leftX, topY, leftX + totalW, topY + totalH);
        float x = leftX + padX;
        float by = topY + padY;
        overlayKbBtnRect.set(x, by, x + wKb, by + btnH);
        x += wKb + gap;
        overlayRmbBtnRect.set(x, by, x + wRmb, by + btnH);
        x += wRmb + gap;
        overlayCloseBtnRect.set(x, by, x + wClose, by + btnH);
    }

    private void mapScreenToOverlayGuest(float sx, float sy, int[] out2) {
        int vw = Math.max(1, getWidth());
        int vh = Math.max(1, getHeight());
        int bw = 1280, bh = 720, stretch = 0;
        try {
            if (nativeGetBackbufferInfo(overlayBbInfo) && overlayBbInfo[0] > 0 && overlayBbInfo[1] > 0) {
                bw = overlayBbInfo[0];
                bh = overlayBbInfo[1];
                stretch = overlayBbInfo[2];
            }
        } catch (Throwable ignored) {}
        float gxF, gyF;
        if (stretch != 0) {
            gxF = (sx * (float) bw) / (float) vw;
            gyF = (sy * (float) bh) / (float) vh;
        } else {
            float viewAspect = (float) vw / (float) vh;
            float gameAspect = (float) bw / (float) bh;
            if (viewAspect > gameAspect) {
                float rectH = (float) vh;
                float rectW = rectH * gameAspect;
                float left  = ((float) vw - rectW) * 0.5f;
                gxF = ((sx - left) * (float) bw) / Math.max(1f, rectW);
                gyF = (sy * (float) bh) / Math.max(1f, rectH);
            } else {
                float rectW = (float) vw;
                float rectH = rectW / Math.max(0.01f, gameAspect);
                float top   = ((float) vh - rectH) * 0.5f;
                gxF = (sx * (float) bw) / Math.max(1f, rectW);
                gyF = ((sy - top) * (float) bh) / Math.max(1f, rectH);
            }
        }
        out2[0] = clampInt(Math.round(gxF), 0, Math.max(0, bw - 1));
        out2[1] = clampInt(Math.round(gyF), 0, Math.max(0, bh - 1));
    }

    private boolean handleOverlayTouch(MotionEvent ev) {
        int action = ev.getActionMasked();
        int idx = ev.getActionIndex();
        int pid = ev.getPointerId(idx);
        layoutOverlayTopBar();

        /* 1. Compact Top Floating Bar (Keyboard / 1-shot Right-Click / Close Hotkey) */
        if (action == MotionEvent.ACTION_DOWN) {
            float tx = ev.getX(idx), ty = ev.getY(idx);
            if (overlayBarRect.contains(tx, ty)) {
                overlayPillPtrId = pid;
                if (overlayKbBtnRect.contains(tx, ty)) overlayPillHit = 1;
                else if (overlayRmbBtnRect.contains(tx, ty)) overlayPillHit = 2;
                else if (overlayCloseBtnRect.contains(tx, ty)) overlayPillHit = 3;
                else overlayPillHit = 0;
                invalidate();
                return true;
            }
        }
        if (overlayPillPtrId >= 0) {
            if (action == MotionEvent.ACTION_MOVE) return true;
            if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP || action == MotionEvent.ACTION_CANCEL) {
                if (pid == overlayPillPtrId || action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
                    int hit = (action == MotionEvent.ACTION_CANCEL) ? 0 : overlayPillHit;
                    overlayPillPtrId = -1;
                    overlayPillHit = 0;
                    if (hit == 1) {
                        if (onOverlayKeyboardListener != null) onOverlayKeyboardListener.run();
                    } else if (hit == 2) {
                        overlayRightClickArmed = !overlayRightClickArmed;
                    } else if (hit == 3) {
                        final int dik = (lastModKeyDik > 0 && lastModKeyDik < 256) ? lastModKeyDik : 0x01;
                        try { nativeSendVirtualKey(dik, true); } catch (Throwable ignored) {}
                        handler.postDelayed(() -> {
                            try { nativeSendVirtualKey(dik, false); } catch (Throwable ignored) {}
                        }, 90);
                    }
                    invalidate();
                    return true;
                }
            }
            return true;
        }

        /* 2. Direct 1:1 Touch (1 finger = click/drag, 2 fingers = vertical mouse wheel scroll) */
        switch (action) {
            case MotionEvent.ACTION_DOWN: {
                overlayPtr1 = pid;
                overlayPtr2 = -1;
                overlayScrolling = false;
                overlayActiveBtn = overlayRightClickArmed ? 1 : 0;
                if (overlayRightClickArmed) {
                    overlayRightClickArmed = false;
                    invalidate();
                }
                mapScreenToOverlayGuest(ev.getX(idx), ev.getY(idx), overlayGuestPt);
                try { nativeOverlayTouch(0, overlayGuestPt[0], overlayGuestPt[1], overlayActiveBtn); } catch (Throwable ignored) {}
                return true;
            }
            case MotionEvent.ACTION_POINTER_DOWN: {
                if (overlayPtr1 >= 0 && overlayPtr2 == -1 && ev.getPointerCount() >= 2) {
                    /* Transition cleanly into 2-finger scroll without accidentally clicking widget under finger 1 */
                    try { nativeOverlayTouch(3, 0, 0, overlayActiveBtn); } catch (Throwable ignored) {}
                    overlayPtr2 = pid;
                    overlayScrolling = true;
                    int i1 = ev.findPointerIndex(overlayPtr1);
                    int i2 = ev.findPointerIndex(overlayPtr2);
                    if (i1 >= 0 && i2 >= 0) {
                        overlayScrollLastY = (ev.getY(i1) + ev.getY(i2)) * 0.5f;
                    } else {
                        overlayScrollLastY = ev.getY(idx);
                    }
                    overlayScrollAccum = 0f;
                }
                return true;
            }
            case MotionEvent.ACTION_MOVE: {
                if (overlayScrolling) {
                    int i1 = ev.findPointerIndex(overlayPtr1);
                    int i2 = ev.findPointerIndex(overlayPtr2);
                    if (i1 >= 0 && i2 >= 0) {
                        float mx = (ev.getX(i1) + ev.getX(i2)) * 0.5f;
                        float my = (ev.getY(i1) + ev.getY(i2)) * 0.5f;
                        float dy = my - overlayScrollLastY;
                        overlayScrollLastY = my;
                        overlayScrollAccum += dy;
                        float step = LauncherTheme.dp(getContext(), 12f);
                        if (Math.abs(overlayScrollAccum) >= step) {
                            int ticks = (int) (overlayScrollAccum / step);
                            overlayScrollAccum -= ticks * step;
                            mapScreenToOverlayGuest(mx, my, overlayGuestPt);
                            try { nativeOverlayScroll(overlayGuestPt[0], overlayGuestPt[1], ticks * 120); } catch (Throwable ignored) {}
                        }
                    }
                    return true;
                }
                if (overlayPtr1 >= 0) {
                    int i1 = ev.findPointerIndex(overlayPtr1);
                    if (i1 >= 0) {
                        mapScreenToOverlayGuest(ev.getX(i1), ev.getY(i1), overlayGuestPt);
                        try { nativeOverlayTouch(1, overlayGuestPt[0], overlayGuestPt[1], overlayActiveBtn); } catch (Throwable ignored) {}
                    }
                }
                return true;
            }
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP:
            case MotionEvent.ACTION_CANCEL: {
                if (overlayScrolling) {
                    if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL || ev.getPointerCount() <= 1) {
                        overlayScrolling = false;
                        overlayPtr1 = -1;
                        overlayPtr2 = -1;
                    } else if (pid == overlayPtr2) {
                        overlayPtr2 = -1;
                    } else if (pid == overlayPtr1) {
                        overlayPtr1 = -1;
                    }
                    return true;
                }
                if (pid == overlayPtr1 || action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
                    if (overlayPtr1 >= 0) {
                        mapScreenToOverlayGuest(ev.getX(idx), ev.getY(idx), overlayGuestPt);
                        int upAct = (action == MotionEvent.ACTION_CANCEL) ? 3 : 2;
                        try { nativeOverlayTouch(upAct, overlayGuestPt[0], overlayGuestPt[1], overlayActiveBtn); } catch (Throwable ignored) {}
                        overlayPtr1 = -1;
                    }
                }
                return true;
            }
            default:
                return true;
        }
    }

    private void drawOverlayTopBar(Canvas canvas) {
        layoutOverlayTopBar();
        float radBar = LauncherTheme.dp(getContext(), 16f);
        float radBtn = LauncherTheme.dp(getContext(), 11f);
        fillPaint.setStyle(Paint.Style.FILL);
        fillPaint.setColor(0xCC0B111A);
        canvas.drawRoundRect(overlayBarRect, radBar, radBar, fillPaint);
        strokePaint.setStyle(Paint.Style.STROKE);
        strokePaint.setStrokeWidth(LauncherTheme.dp(getContext(), 1.1f));
        strokePaint.setColor(0x9938BDF8);
        canvas.drawRoundRect(overlayBarRect, radBar, radBar, strokePaint);

        textPaint.setTextAlign(Paint.Align.CENTER);
        textPaint.setTypeface(Typeface.SANS_SERIF);
        textPaint.setFakeBoldText(true);
        textPaint.setTextSize(LauncherTheme.dp(getContext(), 11f));
        Paint.FontMetrics fm = textPaint.getFontMetrics();
        float dyText = -(fm.ascent + fm.descent) * 0.5f;

        /* 1. Keyboard button */
        fillPaint.setColor(overlayPillHit == 1 ? 0xEE0284C7 : 0xAA172030);
        canvas.drawRoundRect(overlayKbBtnRect, radBtn, radBtn, fillPaint);
        textPaint.setColor(0xFFE2E8F0);
        canvas.drawText("⌨", overlayKbBtnRect.centerX(), overlayKbBtnRect.centerY() + dyText, textPaint);

        /* 2. 1-shot Right-Click toggle */
        fillPaint.setColor((overlayRightClickArmed || overlayPillHit == 2) ? 0xEE0284C7 : 0xAA172030);
        canvas.drawRoundRect(overlayRmbBtnRect, radBtn, radBtn, fillPaint);
        textPaint.setColor(overlayRightClickArmed ? 0xFFFFFFFF : 0xFFCBD5E1);
        canvas.drawText("RMB", overlayRmbBtnRect.centerX(), overlayRmbBtnRect.centerY() + dyText, textPaint);

        /* 3. Close / Toggle Hotkey button */
        fillPaint.setColor(overlayPillHit == 3 ? 0xEEB91C1C : 0xAA291518);
        canvas.drawRoundRect(overlayCloseBtnRect, radBtn, radBtn, fillPaint);
        textPaint.setColor(0xFFFCA5A5);
        String closeLbl = "✕ " + (lastModKeyLabel.length() > 4 ? lastModKeyLabel.substring(0, 4) : lastModKeyLabel);
        canvas.drawText(closeLbl, overlayCloseBtnRect.centerX(), overlayCloseBtnRect.centerY() + dyText, textPaint);
    }

    /* ==================== Touch Event Handling ==================== */

    @Override
    public boolean onTouchEvent(MotionEvent ev) {
        if (!editMode && overlayUiActive) {
            return handleOverlayTouch(ev);
        }
        boolean buttonsHidden = !editMode && (hiddenByPhysical || !virtualEnabled);
        boolean consoleOnlyMode = buttonsHidden && alwaysShowConsole;
        if (buttonsHidden && !cursorMenuOpen && !consoleOnlyMode) {
            return false;
        }
        int action = ev.getActionMasked();
        if (consoleOnlyMode) {
            int idxC = ev.getActionIndex();
            int pidC = ev.getPointerId(idxC);
            ControlItem conItem = resolveAlwaysShowConsoleItem();
            if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN) {
                float cx = ev.getX(idxC), cy = ev.getY(idxC);
                if (conItem != null && isPointOverItem(cx, cy, conItem, 1.18f)) {
                    consoleOnlyPtrId = pidC;
                    invalidate();
                    return true;
                }
            } else if (action == MotionEvent.ACTION_MOVE) {
                if (consoleOnlyPtrId >= 0) return true;
            } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP) {
                if (pidC == consoleOnlyPtrId) {
                    consoleOnlyPtrId = -1;
                    invalidate();
                    try { nativeToggleConsole(); } catch (Throwable ignored) {}
                    return true;
                }
                if (action == MotionEvent.ACTION_UP && consoleOnlyPtrId >= 0) {
                    consoleOnlyPtrId = -1;
                    invalidate();
                    return true;
                }
            } else if (action == MotionEvent.ACTION_CANCEL) {
                if (consoleOnlyPtrId >= 0) {
                    consoleOnlyPtrId = -1;
                    invalidate();
                    return true;
                }
            }
            if (!cursorMenuOpen) {
                return false;
            }
        }
        if (editMode) {
            float x = ev.getX(), y = ev.getY();
            List<ControlItem> items = getCurrentItems();
            if (action == MotionEvent.ACTION_DOWN) {
                int hit = hitTest(x, y);
                if (hit >= 0) {
                    selectedIdx = hit;
                    dragIdx = hit;
                    if (selectListener != null) selectListener.onElementSelected(selectedIdx, items.get(selectedIdx).x);
                    invalidate();
                    return true;
                }
                return false;
            } else if (action == MotionEvent.ACTION_MOVE && dragIdx >= 0 && dragIdx < items.size()) {
                if (getWidth() > 0 && getHeight() > 0) {
                    ControlItem c = items.get(dragIdx);
                    float oldX = c.x, oldY = c.y;
                    float nx = clamp(x / getWidth(), 0.03f, 0.97f);
                    float ny = clamp(y / getHeight(), 0.05f, 0.95f);
                    float ddx = nx - oldX, ddy = ny - oldY;
                    if (ltRtLinked[activeProfile] && c.isTriggerLtRt()) {
                        int pCode = (c.code == ELEM_LT) ? ELEM_RT : ELEM_LT;
                        int pIdx = findGamepadBtnIndex(items, pCode);
                        if (pIdx >= 0) {
                            ControlItem partner = items.get(pIdx);
                            float pnx = clamp(partner.x + ddx, 0.03f, 0.97f);
                            float pny = clamp(partner.y + ddy, 0.05f, 0.95f);
                            ddx = pnx - partner.x;
                            ddy = pny - partner.y;
                            partner.x = pnx;
                            partner.y = pny;
                            c.x = clamp(oldX + ddx, 0.03f, 0.97f);
                            c.y = clamp(oldY + ddy, 0.05f, 0.95f);
                        } else {
                            c.x = nx; c.y = ny;
                        }
                    } else {
                        c.x = nx;
                        c.y = ny;
                    }
                    if (selectListener != null) selectListener.onElementSelected(dragIdx, c.x);
                    invalidate();
                }
                return true;
            } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
                dragIdx = -1;
                return true;
            }
            return false;
        }

        int idx = ev.getActionIndex();
        int pid = ev.getPointerId(idx);
        switch (action) {
            case MotionEvent.ACTION_DOWN:
                if ((rightStickTouchCamera || lowLatencyInput) && Build.VERSION.SDK_INT < 30) {
                    try { requestUnbufferedDispatch(ev); } catch (Throwable ignored) {}
                }
                /* Fresh single-finger gesture: clear any stale pointer state from OS-cancelled gestures */
                if (ev.getPointerCount() == 1) {
                    if (pointerToItem.size() > 0) {
                        pointerToItem.clear();
                        recomputeAndDispatchPlayState();
                    }
                    if (touchCamPointerId >= 0) {
                        try { nativeSetTouchCameraFingerDown(false); } catch (Throwable ignored) {}
                    }
                    touchCamPointerId = -1;
                    touchCamRemX = touchCamRemY = 0f;
                    touchCamFiltDx = touchCamFiltDy = 0f;
                    touchCamSpeedEma = 0f;
                    touchCamLastTimeNs = 0L;
                    touchMousePtrId = -1;
                }
                /* fall through */
            case MotionEvent.ACTION_POINTER_DOWN: {
                float x = ev.getX(idx), y = ev.getY(idx);
                int hit = buttonsHidden ? -1 : hitTest(x, y);
                if (hit >= 0) {
                    if (touchMouseActive) {
                        deactivateTouchMouse(true);
                        invalidate();
                    }
                    pointerToItem.put(pid, hit);
                    if (pid >= 0 && pid < pointerX.length) {
                        pointerX[pid] = x;
                        pointerY[pid] = y;
                    }
                    recomputeAndDispatchPlayState();
                    return true;
                }
                /* Outside virtual controls: in cursor menus -> Touch Mouse Cursor */
                if (cursorMenuOpen && touchMousePtrId == -1) {
                    touchMousePtrId = pid;
                    touchMouseLastX = x; touchMouseLastY = y;
                    touchMouseDownX = x; touchMouseDownY = y;
                    touchMouseDownMs = ev.getEventTime();
                    touchMouseMoved = false;
                    touchMouseDragging = false;
                    if (!touchMouseActive) {
                        touchMouseActive = true;
                        try { nativeSetTouchMouseMode(true); } catch (Throwable ignored) {}
                    }
                    handler.removeCallbacks(touchMouseLongPressTask);
                    handler.postDelayed(touchMouseLongPressTask, 280);
                    return true;
                }
                /* During 3D gameplay: Touch-Screen Camera (100% independent of Right Stick,
                 * guarded against accidental left-palm/left-thumb touches around Left Stick!) */
                if (!cursorMenuOpen && !buttonsHidden && rightStickTouchCamera && touchCamPointerId == -1
                        && !isInLeftStickCameraGuard(x, y)) {
                    touchCamPointerId = pid;
                    touchCamLastX = x;
                    touchCamLastY = y;
                    touchCamRemX = 0f;
                    touchCamRemY = 0f;
                    touchCamFiltDx = 0f;
                    touchCamFiltDy = 0f;
                    touchCamSpeedEma = 0f;
                    touchCamLastTimeNs = System.nanoTime();
                    try { nativeSetTouchCameraFingerDown(true); } catch (Throwable ignored) {}
                    return true;
                }
                return false;
            }
            case MotionEvent.ACTION_MOVE: {
                boolean any = false;
                boolean movedCursor = false;
                for (int i = 0; i < ev.getPointerCount(); i++) {
                    int p = ev.getPointerId(i);
                    if (pointerToItem.indexOfKey(p) >= 0 && p >= 0 && p < pointerX.length) {
                        pointerX[p] = ev.getX(i);
                        pointerY[p] = ev.getY(i);
                        any = true;
                    } else if (cursorMenuOpen && p == touchMousePtrId) {
                        float cxPos = ev.getX(i), cyPos = ev.getY(i);
                        float dxPx = cxPos - touchMouseLastX;
                        float dyPx = cyPos - touchMouseLastY;
                        touchMouseLastX = cxPos; touchMouseLastY = cyPos;
                        float tapSlop = LauncherTheme.dp(getContext(), 12f);
                        if (!touchMouseMoved && Math.hypot(cxPos - touchMouseDownX, cyPos - touchMouseDownY) > tapSlop) {
                            touchMouseMoved = true;
                            handler.removeCallbacks(touchMouseLongPressTask);
                        }
                        if (getWidth() > 0 && getHeight() > 0 && (Math.abs(dxPx) >= 0.4f || Math.abs(dyPx) >= 0.4f)) {
                            float scaleToGuest = 1280f / Math.max(320f, (float) getWidth());
                            int gdx = Math.round(dxPx * scaleToGuest * 1.15f);
                            int gdy = Math.round(dyPx * scaleToGuest * 1.15f);
                            if (gdx != 0 || gdy != 0) {
                                try { nativeInjectMouseDelta(gdx, gdy, 0, touchMouseDragging ? 1 : 0); } catch (Throwable ignored) {}
                                movedCursor = true;
                            }
                        }
                    } else if (!cursorMenuOpen && rightStickTouchCamera && p == touchCamPointerId) {
                        float minDim = Math.max(120f, Math.min(getWidth(), getHeight()));
                        float maxStep = minDim * 0.35f;
                        if (screenCamNative) {
                            /* Native Mobile Touch Camera (AAA Mobile FPS Grade — 100% Displacement-Conserving):
                             * 1) Multi-touch zero-delta isolation: Left-Stick-only ACTION_MOVE packets with zero
                             *    camera-finger displacement never touch timing or velocity state.
                             * 2) Batch-accumulates all historical samples with hardware ghost-jump rejection and
                             *    ZERO freezing deadzone so slow bow/magic aim stays silky smooth.
                             * 3) Uses monotonic System.nanoTime() strictly for the progressive speed curve (never
                             *    dividing and re-multiplying displacement by jittery dtSec), so 100% of physical
                             *    finger travel is conserved cleanly across 60–360 Hz panels; frame-paced smoothing
                             *    runs in the native C reservoir synchronized to Skyrim's exact frame dt. */
                            if (cachedPxPerCm <= 0f) refreshCachedDisplayMetrics();
                            float pxPerCm = cachedPxPerCm;
                            float sensMul = screenCamNativeSens / CAM_SENS_DEFAULT;
                            int hist = ev.getHistorySize();
                            float sumDx = 0f, sumDy = 0f;
                            float curX = touchCamLastX, curY = touchCamLastY;
                            for (int h = 0; h <= hist; h++) {
                                float sx = (h < hist) ? ev.getHistoricalX(i, h) : ev.getX(i);
                                float sy = (h < hist) ? ev.getHistoricalY(i, h) : ev.getY(i);
                                float stepDx = sx - curX;
                                float stepDy = sy - curY;
                                if (stepDx == 0f && stepDy == 0f) continue;
                                curX = sx;
                                curY = sy;
                                if (Math.abs(stepDx) >= maxStep || Math.abs(stepDy) >= maxStep) {
                                    /* Hardware ghost jump: re-anchor silently without injecting spin */
                                    touchCamLastX = sx;
                                    touchCamLastY = sy;
                                    touchCamLastTimeNs = System.nanoTime();
                                    continue;
                                }
                                sumDx += stepDx;
                                sumDy += stepDy;
                            }
                            if (sumDx == 0f && sumDy == 0f) {
                                /* Left-Stick-only multi-touch packet: preserve camera timing untouched */
                                continue;
                            }
                            touchCamLastX = curX;
                            touchCamLastY = curY;

                            long nowNs = System.nanoTime();
                            long rawDtNs = (touchCamLastTimeNs > 0L && nowNs > touchCamLastTimeNs)
                                ? (nowNs - touchCamLastTimeNs) : 8000000L;
                            touchCamLastTimeNs = nowNs;
                            if (rawDtNs > 120000000L) {
                                /* Finger paused >120ms then resumed: clear stale speed curve */
                                touchCamSpeedEma = 0f;
                                rawDtNs = 16000000L;
                            }
                            float dtForSpeed = clamp(rawDtNs * 1.0e-9f, 0.002f, 0.050f);

                            float dxCm = sumDx / pxPerCm;
                            float dyCm = sumDy / pxPerCm;
                            float instSpeed = (float) Math.hypot(dxCm, dyCm) / dtForSpeed;

                            /* Poll-rate-independent velocity EMA (drives sensitivity curve ONLY) */
                            float velAlpha = 1f - (float) Math.exp(-dtForSpeed * 22.0);
                            touchCamSpeedEma += (instSpeed - touchCamSpeedEma) * velAlpha;

                            /* Smoothstep progressive mobile curve (calibrated to Skyrim's angular scale):
                             * Slow (<= 2.2 cm/s): ~6.8 deg/cm (surgical bow/magic aim)
                             * Fast (>= 22 cm/s):  ~24.4 deg/cm (effortless 180-deg flick turn) */
                            float u = clamp((touchCamSpeedEma - 2.2f) / 19.8f, 0f, 1f);
                            float smoothU = u * u * (3f - 2f * u);
                            float degPerCm = (6.8f + 17.6f * smoothU) * sensMul;

                            /* Pure displacement-conserving radians (100% immune to packet dt jitter) */
                            float radPerDeg = (float) (Math.PI / 180.0);
                            float totalYawRad   = (dxCm * degPerCm) * radPerDeg;
                            float totalPitchRad = (dyCm * degPerCm * 0.78f) * radPerDeg;
                            if (Math.abs(totalYawRad) > 1.0e-6f || Math.abs(totalPitchRad) > 1.0e-6f) {
                                try { nativeInjectNativeTouchCameraRadians(totalYawRad, totalPitchRad); } catch (Throwable ignored) {}
                                movedCursor = true;
                            }
                        } else if (!screenCamPrecision) {
                            /* Raw 1:1 Mouse path (batches historical samples for 120-360Hz smoothness) */
                            float countsPerPx = (11500f / minDim) * screenCamSensitivity;
                            int hist = ev.getHistorySize();
                            float sumDx = 0f, sumDy = 0f;
                            float curX = touchCamLastX, curY = touchCamLastY;
                            for (int h = 0; h <= hist; h++) {
                                float sx = (h < hist) ? ev.getHistoricalX(i, h) : ev.getX(i);
                                float sy = (h < hist) ? ev.getHistoricalY(i, h) : ev.getY(i);
                                float stepDx = sx - curX;
                                float stepDy = sy - curY;
                                if (stepDx == 0f && stepDy == 0f) continue;
                                curX = sx;
                                curY = sy;
                                if (Math.abs(stepDx) >= maxStep || Math.abs(stepDy) >= maxStep) {
                                    touchCamLastX = sx;
                                    touchCamLastY = sy;
                                    continue;
                                }
                                sumDx += stepDx;
                                sumDy += stepDy;
                            }
                            if (sumDx == 0f && sumDy == 0f) continue;
                            touchCamLastX = curX;
                            touchCamLastY = curY;
                            float fdx = sumDx * countsPerPx + touchCamRemX;
                            float fdy = sumDy * countsPerPx + touchCamRemY;
                            int mdx = Math.round(fdx);
                            int mdy = Math.round(fdy);
                            touchCamRemX = fdx - mdx;
                            touchCamRemY = fdy - mdy;
                            if (mdx != 0 || mdy != 0) {
                                try { nativeInjectTouchCameraMouse(mdx, mdy); } catch (Throwable ignored) {}
                                movedCursor = true;
                            }
                        } else {
                            /* Mouse + "Aprimorar Precisão" ON (100% displacement-conserving micro-aim) */
                            if (cachedDensity <= 0f) refreshCachedDisplayMetrics();
                            float countsPerPx = (11500f / minDim) * screenCamSensitivity;
                            float density = cachedDensity;
                            int hist = ev.getHistorySize();
                            float sumDx = 0f, sumDy = 0f;
                            float curX = touchCamLastX, curY = touchCamLastY;
                            for (int h = 0; h <= hist; h++) {
                                float sx = (h < hist) ? ev.getHistoricalX(i, h) : ev.getX(i);
                                float sy = (h < hist) ? ev.getHistoricalY(i, h) : ev.getY(i);
                                float stepDx = sx - curX;
                                float stepDy = sy - curY;
                                if (stepDx == 0f && stepDy == 0f) continue;
                                curX = sx;
                                curY = sy;
                                if (Math.abs(stepDx) >= maxStep || Math.abs(stepDy) >= maxStep) {
                                    touchCamLastX = sx;
                                    touchCamLastY = sy;
                                    continue;
                                }
                                sumDx += stepDx;
                                sumDy += stepDy;
                            }
                            if (sumDx == 0f && sumDy == 0f) continue;
                            touchCamLastX = curX;
                            touchCamLastY = curY;
                            float distDp = (float) Math.hypot(sumDx, sumDy) / density;
                            float microScale = (distDp < 3.0f) ? (0.72f + (distDp / 3.0f) * 0.28f) : 1.0f;
                            float effDx = sumDx * microScale;
                            float effDy = sumDy * microScale;
                            float fdx = effDx * countsPerPx + touchCamRemX;
                            float fdy = effDy * countsPerPx + touchCamRemY;
                            int mdx = Math.round(fdx);
                            int mdy = Math.round(fdy);
                            touchCamRemX = fdx - mdx;
                            touchCamRemY = fdy - mdy;
                            if (mdx != 0 || mdy != 0) {
                                try { nativeInjectTouchCameraMouse(mdx, mdy); } catch (Throwable ignored) {}
                                movedCursor = true;
                            }
                        }
                    }
                }
                if (any) recomputeAndDispatchPlayState();
                return any || movedCursor || (touchMousePtrId >= 0) || (rightStickTouchCamera && touchCamPointerId >= 0);
            }
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP: {
                boolean handled = false;
                if (pointerToItem.indexOfKey(pid) >= 0) {
                    pointerToItem.delete(pid);
                    recomputeAndDispatchPlayState();
                    handled = true;
                }
                if (pid == touchMousePtrId) {
                    handler.removeCallbacks(touchMouseLongPressTask);
                    long heldMs = ev.getEventTime() - touchMouseDownMs;
                    touchMousePtrId = -1;
                    if (touchMouseDragging) {
                        touchMouseDragging = false;
                        try { nativeInjectMouseDelta(0, 0, 0, 0); } catch (Throwable ignored) {}
                    } else if (!touchMouseMoved && heldMs < 260 && cursorMenuOpen && touchMouseActive) {
                        try { nativeInjectMouseDelta(0, 0, 0, 1); } catch (Throwable ignored) {}
                        handler.removeCallbacks(touchMouseClickReleaseTask);
                        handler.postDelayed(touchMouseClickReleaseTask, 55);
                    }
                    handled = true;
                }
                if (pid == touchCamPointerId) {
                    touchCamPointerId = -1;
                    touchCamRemX = 0f;
                    touchCamRemY = 0f;
                    touchCamFiltDx = 0f;
                    touchCamFiltDy = 0f;
                    touchCamSpeedEma = 0f;
                    touchCamLastTimeNs = 0L;
                    try { nativeSetTouchCameraFingerDown(false); } catch (Throwable ignored) {}
                    handled = true;
                }
                /* Final finger lifted (ACTION_UP): guarantee zero stuck pointers or camera lock */
                if (action == MotionEvent.ACTION_UP) {
                    if (pointerToItem.size() > 0) {
                        pointerToItem.clear();
                        recomputeAndDispatchPlayState();
                    }
                    if (touchCamPointerId >= 0) {
                        try { nativeSetTouchCameraFingerDown(false); } catch (Throwable ignored) {}
                    }
                    touchCamPointerId = -1;
                    touchCamRemX = touchCamRemY = 0f;
                    touchCamFiltDx = touchCamFiltDy = 0f;
                    touchCamSpeedEma = 0f;
                    touchCamLastTimeNs = 0L;
                    touchMousePtrId = -1;
                }
                return handled;
            }
            case MotionEvent.ACTION_CANCEL:
                clearInput();
                return true;
            default:
                return false;
        }
    }

    /* ==================== Rendering (PNG + Nordic/Daedric/Elven Vector Themes + Lockpick Dial) ==================== */

    private String resolveAssetPath(ControlItem c, String subSuffix) {
        boolean tinted = c.colorIdx > 0;
        boolean action = (!c.isAnalogLike()) && (c.symbolMode == 1);
        int shp = c.shape & 1;
        if (c.kind == KIND_LSTICK || c.kind == KIND_RSTICK) {
            String root = tinted ? "ui/vbtn/white" : "ui/vbtn/default";
            String st = (shp == 0) ? "style1" : "style2";
            return root + "/analog/analog_" + st + "_" + subSuffix + ".png";
        }
        String root = action
            ? (tinted ? "ui/vbtn/action_white" : "ui/vbtn/action_default")
            : (tinted ? "ui/vbtn/white" : "ui/vbtn/default");

        if (c.kind == KIND_DPAD) {
            String st = (shp == 0) ? "style1_round" : "style2_nordic_rune";
            String key = action ? (subSuffix + "_favorites") : subSuffix;
            return root + "/dpad/" + key + "_" + st + ".png";
        }

        int code = c.code;
        if (code == ELEM_LTRT) {
            return "";
        }
        if (code == ELEM_A || code == ELEM_B || code == ELEM_X || code == ELEM_Y) {
            String s = (shp == 0) ? "round" : "rounded_square";
            String key = (code == ELEM_A) ? (action ? "a_activate" : "a")
                       : (code == ELEM_B) ? (action ? "b_menu" : "b")
                       : (code == ELEM_X) ? (action ? "x_sheathe" : "x")
                                          : (action ? "y_jump" : "y");
            return root + "/abxy/" + key + "_" + s + ".png";
        }
        if (code == ELEM_LB || code == ELEM_RB || code == ELEM_LT || code == ELEM_RT) {
            String s = (shp == 0) ? "round" : "rectangular";
            String key = (code == ELEM_LB) ? (action ? "lb_sprint" : "lb")
                       : (code == ELEM_RB) ? (action ? "rb_shout" : "rb")
                       : (code == ELEM_LT) ? (action ? "lt_left_hand" : "lt")
                                           : (action ? "rt_right_hand" : "rt");
            return root + "/triggers_bumpers/" + key + "_" + s + ".png";
        }
        String s = (shp == 0) ? "round" : "rectangular";
        String key = (code == ELEM_LS) ? (action ? "l3_sneak" : "l3")
                   : (code == ELEM_RS) ? (action ? "r3_pov" : "r3")
                   : (code == ELEM_START) ? (action ? "start_journal" : "start")
                                          : (action ? "select_wait" : "select");
        return root + "/system/" + key + "_" + s + ".png";
    }

    private String shortGamepadLabel(int code) {
        switch (code) {
            case ELEM_A: return "A";
            case ELEM_B: return "B";
            case ELEM_X: return "X";
            case ELEM_Y: return "Y";
            case ELEM_LB: return "LB";
            case ELEM_RB: return "RB";
            case ELEM_LT: return "LT";
            case ELEM_RT: return "RT";
            case ELEM_LTRT: return "LT+RT";
            case ELEM_LS: return "L3";
            case ELEM_RS: return "R3";
            case ELEM_START: return "MENU";
            case ELEM_BACK: return "SEL";
            default: return "?";
        }
    }

    private int resolveThemeAccent(ControlItem c) {
        if (c.colorIdx > 0 && c.colorIdx < COLOR_HEX.length) return COLOR_HEX[c.colorIdx];
        if (c.symbolMode == 3 && c.supportsSymbolModes()) return 0xFFDC2626; /* Daedric Dark Crimson */
        if (c.symbolMode == 2 && c.supportsSymbolModes()) {
            if (c.shape == 3) return 0xFFEF4444; /* Daedric */
            if (c.shape == 4) return 0xFFFBBF24; /* Elven Gold */
            if (c.shape == 2) return 0xFF7DD3FC; /* Nordic Frost */
            return 0xFFE5C07B; /* Forged Skyrim Gold-Steel */
        }
        if (c.shape == 3) return 0xFFEF4444; /* Daedric Crimson */
        if (c.shape == 4) return 0xFFFBBF24; /* Elven Gold */
        if (c.shape == 2) return 0xFF7DD3FC; /* Nordic Frost */
        if (c.kind == KIND_GAMEPAD_BTN) {
            if (c.code == ELEM_A) return 0xFF4ADE80;
            if (c.code == ELEM_B) return 0xFFF87171;
            if (c.code == ELEM_X) return 0xFF60A5FA;
            if (c.code == ELEM_Y) return 0xFFFACC15;
        }
        return 0xFFE2E8F0;
    }

    private void drawThemedButtonFrame(Canvas canvas, int shape, int kind, int symbolMode,
                                       float x, float y, float hw, float hh,
                                       int accent, int alpha, boolean pressed) {
        boolean daedricDark = (symbolMode == 3);
        boolean illustrated = (symbolMode == 2);
        int borderAlpha = Math.min(255, alpha + (pressed ? 35 : 0));
        int accentAlpha = (accent & 0x00FFFFFF) | (borderAlpha << 24);
        int secAlpha = (accent & 0x00FFFFFF) | (Math.round(borderAlpha * (daedricDark ? 0.45f : 0.62f)) << 24);
        int shadowAlpha = Math.round(alpha * (daedricDark ? 0.52f : 0.34f));

        /* Transparent interior at rest (never fills background with solid tint color!);
         * subtle dark glass feedback ONLY when actively pressed. */
        int pressBgAlpha = pressed ? Math.round(alpha * (daedricDark ? 0.32f : 0.22f)) : 0;
        int pressBgCol = daedricDark ? 0x000A0507 : ((shape == 3) ? 0x0018080A : (shape == 4 ? 0x00181308 : 0x000A1018));

        float sw = LauncherTheme.dp(getContext(), daedricDark ? (pressed ? 1.8f : 1.25f) : (pressed ? 2.2f : 1.55f));
        float r = Math.min(hw, hh);

        strokePaint.setStyle(Paint.Style.STROKE);
        strokePaint.setStrokeCap(Paint.Cap.ROUND);
        strokePaint.setStrokeJoin(Paint.Join.MITER);

        if (shape == 3) {
            /* Alt 2 (Daedric): sharp chamfered octagon + inner twin rim */
            float cut = r * (daedricDark ? 0.38f : 0.34f);
            polyPath.reset();
            polyPath.moveTo(x - hw + cut, y - hh);
            polyPath.lineTo(x + hw - cut, y - hh);
            polyPath.lineTo(x + hw, y - hh + cut);
            polyPath.lineTo(x + hw, y + hh - cut);
            polyPath.lineTo(x + hw - cut, y + hh);
            polyPath.lineTo(x - hw + cut, y + hh);
            polyPath.lineTo(x - hw, y + hh - cut);
            polyPath.lineTo(x - hw, y - hh + cut);
            polyPath.close();
            if (pressBgAlpha > 0) {
                fillPaint.setStyle(Paint.Style.FILL);
                fillPaint.setColor(pressBgCol | (pressBgAlpha << 24));
                canvas.drawPath(polyPath, fillPaint);
            }
            strokePaint.setStrokeWidth(sw * 1.9f);
            strokePaint.setColor(shadowAlpha << 24);
            canvas.drawPath(polyPath, strokePaint);
            strokePaint.setStrokeWidth(sw);
            strokePaint.setColor(accentAlpha);
            canvas.drawPath(polyPath, strokePaint);

            float inset = sw * (daedricDark ? 2.4f : 2.1f);
            float ihw = Math.max(2f, hw - inset), ihh = Math.max(2f, hh - inset);
            float iCut = cut * 0.78f;
            polyPath.reset();
            polyPath.moveTo(x - ihw + iCut, y - ihh);
            polyPath.lineTo(x + ihw - iCut, y - ihh);
            polyPath.lineTo(x + ihw, y - ihh + iCut);
            polyPath.lineTo(x + ihw, y + ihh - iCut);
            polyPath.lineTo(x + ihw - iCut, y + ihh);
            polyPath.lineTo(x - ihw + iCut, y + ihh);
            polyPath.lineTo(x - ihw, y + ihh - iCut);
            polyPath.lineTo(x - ihw, y - ihh + iCut);
            polyPath.close();
            strokePaint.setStrokeWidth(sw * 0.55f);
            strokePaint.setColor(secAlpha);
            canvas.drawPath(polyPath, strokePaint);
        } else if (shape == 4) {
            /* Alt 3 (Elven): ornate double-ring filigree medallion */
            drawRect.set(x - hw, y - hh, x + hw, y + hh);
            float cr = Math.min(hw, hh);
            if (pressBgAlpha > 0) {
                fillPaint.setStyle(Paint.Style.FILL);
                fillPaint.setColor(pressBgCol | (pressBgAlpha << 24));
                canvas.drawRoundRect(drawRect, cr, cr, fillPaint);
            }
            strokePaint.setStrokeWidth(sw * 1.9f);
            strokePaint.setColor(shadowAlpha << 24);
            canvas.drawRoundRect(drawRect, cr, cr, strokePaint);
            strokePaint.setStrokeWidth(sw);
            strokePaint.setColor(accentAlpha);
            canvas.drawRoundRect(drawRect, cr, cr, strokePaint);
            float inset = sw * 2.4f;
            drawRect.set(x - hw + inset, y - hh + inset, x + hw - inset, y + hh - inset);
            strokePaint.setStrokeWidth(sw * 0.60f);
            strokePaint.setColor(secAlpha);
            canvas.drawRoundRect(drawRect, Math.max(2f, cr - inset), Math.max(2f, cr - inset), strokePaint);
            if (illustrated || daedricDark) {
                /* Subtle cardinal filigree/obsidian points */
                float tick = r * 0.14f;
                strokePaint.setStrokeWidth(sw * 0.75f);
                strokePaint.setColor(accentAlpha);
                canvas.drawLine(x, y - hh - tick * 0.35f, x, y - hh + tick, strokePaint);
                canvas.drawLine(x, y + hh - tick, x, y + hh + tick * 0.35f, strokePaint);
            }
        } else if (shape == 2) {
            /* Alt 1 (Nordic): forged steel rounded shield with cardinal diamond notches */
            drawRect.set(x - hw, y - hh, x + hw, y + hh);
            float cr = (kind == KIND_KEY_BTN) ? LauncherTheme.dp(getContext(), 7f) : r * 0.42f;
            if (pressBgAlpha > 0) {
                fillPaint.setStyle(Paint.Style.FILL);
                fillPaint.setColor(pressBgCol | (pressBgAlpha << 24));
                canvas.drawRoundRect(drawRect, cr, cr, fillPaint);
            }
            strokePaint.setStrokeWidth(sw * 1.9f);
            strokePaint.setColor(shadowAlpha << 24);
            canvas.drawRoundRect(drawRect, cr, cr, strokePaint);
            strokePaint.setStrokeWidth(sw);
            strokePaint.setColor(accentAlpha);
            canvas.drawRoundRect(drawRect, cr, cr, strokePaint);
            if (illustrated) {
                float inset = sw * 2.2f;
                drawRect.set(x - hw + inset, y - hh + inset, x + hw - inset, y + hh - inset);
                strokePaint.setStrokeWidth(sw * 0.5f);
                strokePaint.setColor(secAlpha);
                canvas.drawRoundRect(drawRect, Math.max(2f, cr - inset), Math.max(2f, cr - inset), strokePaint);
            }
            float dm = LauncherTheme.dp(getContext(), daedricDark ? 2.6f : 2.9f);
            fillPaint.setStyle(Paint.Style.FILL);
            fillPaint.setColor(accentAlpha);
            if (daedricDark) {
                /* Sharp angular Daedric diamond pips */
                iconPath.reset();
                iconPath.moveTo(x, y - hh - dm * 0.9f); iconPath.lineTo(x + dm * 0.65f, y - hh);
                iconPath.lineTo(x, y - hh + dm * 0.9f); iconPath.lineTo(x - dm * 0.65f, y - hh); iconPath.close();
                canvas.drawPath(iconPath, fillPaint);
                iconPath.reset();
                iconPath.moveTo(x, y + hh - dm * 0.9f); iconPath.lineTo(x + dm * 0.65f, y + hh);
                iconPath.lineTo(x, y + hh + dm * 0.9f); iconPath.lineTo(x - dm * 0.65f, y + hh); iconPath.close();
                canvas.drawPath(iconPath, fillPaint);
            } else {
                canvas.drawCircle(x, y - hh, dm * 0.65f, fillPaint);
                canvas.drawCircle(x, y + hh, dm * 0.65f, fillPaint);
            }
        } else {
            /* Standard Round (0) or Rounded Square (1) */
            drawRect.set(x - hw, y - hh, x + hw, y + hh);
            float cr = (shape == 0) ? r : LauncherTheme.dp(getContext(), daedricDark ? 5f : 8f);
            if (pressBgAlpha > 0) {
                fillPaint.setStyle(Paint.Style.FILL);
                fillPaint.setColor(pressBgCol | (pressBgAlpha << 24));
                canvas.drawRoundRect(drawRect, cr, cr, fillPaint);
            }
            strokePaint.setStrokeWidth(sw * 1.9f);
            strokePaint.setColor(shadowAlpha << 24);
            canvas.drawRoundRect(drawRect, cr, cr, strokePaint);
            strokePaint.setStrokeWidth(sw);
            strokePaint.setColor(accentAlpha);
            canvas.drawRoundRect(drawRect, cr, cr, strokePaint);
            if (illustrated) {
                /* Skyrim illustrated inner forged bevel ring */
                float inset = sw * 2.2f;
                drawRect.set(x - hw + inset, y - hh + inset, x + hw - inset, y + hh - inset);
                strokePaint.setStrokeWidth(sw * 0.55f);
                strokePaint.setColor(secAlpha);
                canvas.drawRoundRect(drawRect, Math.max(2f, cr - inset), Math.max(2f, cr - inset), strokePaint);
            } else if (daedricDark) {
                /* Minimalist Daedric Dark razor corner ticks */
                float tk = r * 0.16f;
                strokePaint.setStrokeWidth(sw * 0.85f);
                strokePaint.setColor(accentAlpha);
                if (shape == 0) {
                    canvas.drawLine(x - r * 0.92f, y, x - r * 0.76f, y, strokePaint);
                    canvas.drawLine(x + r * 0.76f, y, x + r * 0.92f, y, strokePaint);
                } else {
                    canvas.drawLine(x - hw + tk * 0.4f, y - hh + tk * 0.4f, x - hw + tk * 1.3f, y - hh + tk * 0.4f, strokePaint);
                    canvas.drawLine(x + hw - tk * 1.3f, y + hh - tk * 0.4f, x + hw - tk * 0.4f, y + hh - tk * 0.4f, strokePaint);
                }
            }
        }
    }

    private PorterDuffColorFilter getCachedSrcInFilter(int color) {
        PorterDuffColorFilter f = dynamicSrcInFilters.get(color);
        if (f == null) {
            f = new PorterDuffColorFilter(color, PorterDuff.Mode.SRC_IN);
            dynamicSrcInFilters.put(color, f);
        }
        return f;
    }

    private String resolveIconAssetPath(int symbolMode, int code) {
        String folder = (symbolMode == 1) ? "ui/vbtn/action_icons"
                      : (symbolMode == 2 ? "ui/vbtn/illustrated" : "ui/vbtn/daedric_dark");
        String key;
        switch (code) {
            case ELEM_A:       key = "a"; break;
            case ELEM_B:       key = "b"; break;
            case ELEM_X:       key = "x"; break;
            case ELEM_Y:       key = "y"; break;
            case ELEM_LB:      key = "lb"; break;
            case ELEM_RB:      key = "rb"; break;
            case ELEM_LT:      key = "lt"; break;
            case ELEM_RT:      key = "rt"; break;
            case ELEM_LTRT:    key = (symbolMode == 1) ? "x" : "ltrt"; break;
            case ELEM_LS:      key = "l3"; break;
            case ELEM_RS:      key = "r3"; break;
            case ELEM_START:   key = "start"; break;
            case ELEM_BACK:    key = "select"; break;
            case ELEM_CONSOLE: key = "console"; break;
            default:           key = "a"; break;
        }
        return folder + "/" + key + ".png";
    }

    private void drawStudioIconInFrame(Canvas canvas, Bitmap bmp, float x, float y, float halfSize,
                                       int alpha, int symbolMode, int colorIdx, int monoAccent, boolean pressed) {
        if (bmp == null) return;
        bmpPaint.setAlpha(alpha);
        if (symbolMode == 1) {
            int col = pressed ? 0xFFFFFFFF : monoAccent;
            bmpPaint.setColorFilter(getCachedSrcInFilter(col));
        } else if (colorIdx > 0 && colorIdx < multiplyFilters.length) {
            bmpPaint.setColorFilter(multiplyFilters[colorIdx]);
        } else {
            bmpPaint.setColorFilter(null);
        }
        drawRect.set(x - halfSize, y - halfSize, x + halfSize, y + halfSize);
        canvas.drawBitmap(bmp, null, drawRect, bmpPaint);
    }

    private void drawThemedDpadArm(Canvas canvas, ControlItem c, float x, float y, float r,
                                   int dir, int alpha, boolean pressed) {
        int accent = resolveThemeAccent(c);
        int frameShape = ((c.shape & 1) == 0) ? 0 : 2; /* 0=Redondo, 1=Alt 1 (Nordic) */
        canvas.save();
        if (c.rotationDeg != 0) canvas.rotate(c.rotationDeg, x, y);
        drawThemedButtonFrame(canvas, frameShape, KIND_DPAD, c.symbolMode, x, y, r, r, accent, alpha, pressed);

        float deg = (dir == 0) ? 0f : (dir == 1 ? 180f : (dir == 2 ? -90f : 90f));
        canvas.rotate(deg, x, y);
        String folder = (c.symbolMode == 2) ? "ui/vbtn/illustrated" : "ui/vbtn/daedric_dark";
        Bitmap bmp = LauncherTheme.loadAssetBitmap(getContext(), folder + "/dpad_up.png");
        drawStudioIconInFrame(canvas, bmp, x, y, r * 0.66f, alpha, c.symbolMode, c.colorIdx, accent, pressed);
        canvas.restore();
    }

    private void drawThemedVectorButton(Canvas canvas, ControlItem c, float x, float y, float hw, float hh, int alpha, boolean pressed) {
        int accent = resolveThemeAccent(c);
        int glyphCol = pressed ? 0xFFFFFFFF : accent;

        canvas.save();
        if (c.rotationDeg != 0) canvas.rotate(c.rotationDeg, x, y);

        drawThemedButtonFrame(canvas, c.shape, c.kind, c.symbolMode, x, y, hw, hh, accent, alpha, pressed);

        float r = Math.min(hw, hh);
        if (c.kind == KIND_GAMEPAD_BTN && c.supportsSymbolModes() && c.symbolMode >= 1) {
            Bitmap iconBmp = LauncherTheme.loadAssetBitmap(getContext(), resolveIconAssetPath(c.symbolMode, c.code));
            float iconHalf = r * (c.symbolMode == 2 ? 0.69f : (c.symbolMode == 3 ? 0.67f : 0.60f));
            drawStudioIconInFrame(canvas, iconBmp, x, y, iconHalf, alpha, c.symbolMode, c.colorIdx, accent, pressed);
        } else {
            String txt = (c.kind == KIND_KEY_BTN) ? c.label : shortGamepadLabel(c.code);
            textPaint.setTextAlign(Paint.Align.CENTER);
            textPaint.setTypeface(Typeface.SERIF);
            textPaint.setFakeBoldText(true);
            float ts = Math.min(hh * 0.85f,
                (txt.length() >= 5 ? hw * 0.39f : (txt.length() >= 4 ? hw * 0.46f : hw * 0.72f)));
            textPaint.setTextSize(Math.max(LauncherTheme.dp(getContext(), 9.5f), ts));
            Paint.FontMetrics fm = textPaint.getFontMetrics();
            float ty = y - (fm.ascent + fm.descent) * 0.5f;
            /* Crisp dark drop shadow for transparent button legibility */
            textPaint.setColor(Math.round(alpha * 0.45f) << 24);
            canvas.drawText(txt, x + LauncherTheme.dp(getContext(), 0.8f), ty + LauncherTheme.dp(getContext(), 0.9f), textPaint);
            textPaint.setColor((glyphCol & 0x00FFFFFF) | (alpha << 24));
            canvas.drawText(txt, x, ty, textPaint);
        }

        canvas.restore();
    }

    private void drawLockpickRotaryDial(Canvas canvas, ControlItem c, float x, float y, float r, int alpha, boolean pressed) {
        int accent = (c.colorIdx > 0 && c.colorIdx < COLOR_HEX.length) ? COLOR_HEX[c.colorIdx] : 0xFFFBBF24;
        int accentCol = (accent & 0x00FFFFFF) | (alpha << 24);
        int dimCol = (accent & 0x00FFFFFF) | ((alpha / 2) << 24);

        /* Outer dial track */
        fillPaint.setStyle(Paint.Style.FILL);
        fillPaint.setColor((pressed ? 0x001E1910 : 0x000F131A) | (clampInt(Math.round(alpha * 0.58f), 20, 210) << 24));
        canvas.drawCircle(x, y, r, fillPaint);

        strokePaint.setStyle(Paint.Style.STROKE);
        strokePaint.setStrokeWidth(LauncherTheme.dp(getContext(), pressed ? 2.6f : 1.8f));
        strokePaint.setColor(accentCol);
        canvas.drawCircle(x, y, r, strokePaint);

        /* Upper semicircle arc guide (-90° .. +90°) + degree tick marks */
        strokePaint.setStrokeWidth(LauncherTheme.dp(getContext(), 1.2f));
        strokePaint.setColor(dimCol);
        for (int deg = -90; deg <= 90; deg += 15) {
            double rad = Math.toRadians(deg);
            float sx = (float) Math.sin(rad), sy = (float) -Math.cos(rad);
            float inner = (deg % 45 == 0) ? 0.74f : 0.84f;
            canvas.drawLine(x + sx * r * inner, y + sy * r * inner, x + sx * r * 0.96f, y + sy * r * 0.96f, strokePaint);
        }

        /* Inner hub */
        fillPaint.setColor(0x00182230 | (clampInt(Math.round(alpha * 0.75f), 20, 220) << 24));
        canvas.drawCircle(x, y, r * 0.34f, fillPaint);
        strokePaint.setStrokeWidth(LauncherTheme.dp(getContext(), 1.4f));
        strokePaint.setColor(accentCol);
        canvas.drawCircle(x, y, r * 0.34f, strokePaint);

        /* Rotating lockpick needle + thumb knob on rim */
        float nx = (float) Math.sin(dialAngleRad);
        float ny = (float) -Math.cos(dialAngleRad);
        strokePaint.setStrokeWidth(LauncherTheme.dp(getContext(), 2.8f));
        strokePaint.setColor(0x00FFFFFF | (alpha << 24));
        canvas.drawLine(x + nx * r * 0.34f, y + ny * r * 0.34f, x + nx * r * 0.86f, y + ny * r * 0.86f, strokePaint);

        float kx = x + nx * r * 0.76f;
        float ky = y + ny * r * 0.76f;
        fillPaint.setColor(accentCol);
        canvas.drawCircle(kx, ky, r * 0.16f, fillPaint);
    }

    private void drawLockpickCylinderDial(Canvas canvas, ControlItem c, float x, float y, float r, int alpha, boolean pressed) {
        float torqueFrac = Math.min(1.0f, Math.abs(cylAngleRad) / (float) (Math.PI * 0.5));
        int baseAccent = (c.colorIdx > 0 && c.colorIdx < COLOR_HEX.length) ? COLOR_HEX[c.colorIdx] : 0xFF38BDF8;
        int liveAccent = (torqueFrac > 0.72f) ? 0xFFEF4444 : (torqueFrac > 0.35f ? 0xFFFBBF24 : baseAccent);
        int accentCol = (liveAccent & 0x00FFFFFF) | (alpha << 24);
        int dimCol = (baseAccent & 0x00FFFFFF) | ((alpha / 2) << 24);

        /* Outer cylinder housing */
        fillPaint.setStyle(Paint.Style.FILL);
        fillPaint.setColor((pressed ? 0x001A1F2A : 0x000D131C) | (clampInt(Math.round(alpha * 0.58f), 20, 210) << 24));
        canvas.drawCircle(x, y, r, fillPaint);

        strokePaint.setStyle(Paint.Style.STROKE);
        strokePaint.setStrokeWidth(LauncherTheme.dp(getContext(), pressed ? 2.6f : 1.8f));
        strokePaint.setColor(accentCol);
        canvas.drawCircle(x, y, r, strokePaint);

        /* Graduated cylinder torque ticks around full upper arc */
        strokePaint.setStrokeWidth(LauncherTheme.dp(getContext(), 1.3f));
        strokePaint.setColor(dimCol);
        for (int deg = -90; deg <= 90; deg += 30) {
            double rad = Math.toRadians(deg);
            float sx = (float) Math.sin(rad), sy = (float) -Math.cos(rad);
            float inner = (deg == 0 || Math.abs(deg) == 90) ? 0.72f : 0.83f;
            canvas.drawLine(x + sx * r * inner, y + sy * r * inner, x + sx * r * 0.96f, y + sy * r * 0.96f, strokePaint);
        }

        /* Active torque sweep arc */
        if (Math.abs(cylAngleRad) > 0.02f) {
            strokePaint.setStrokeWidth(LauncherTheme.dp(getContext(), 4.2f));
            strokePaint.setColor(accentCol);
            drawRect.set(x - r * 0.84f, y - r * 0.84f, x + r * 0.84f, y + r * 0.84f);
            float sweepDeg = (float) Math.toDegrees(cylAngleRad);
            canvas.drawArc(drawRect, -90f, sweepDeg, false, strokePaint);
        }

        /* Rotating inner lock cylinder + keyhole slot */
        canvas.save();
        canvas.rotate((float) Math.toDegrees(cylAngleRad), x, y);
        fillPaint.setColor(0x00182230 | (clampInt(Math.round(alpha * 0.80f), 20, 225) << 24));
        canvas.drawCircle(x, y, r * 0.42f, fillPaint);
        strokePaint.setStrokeWidth(LauncherTheme.dp(getContext(), 1.5f));
        strokePaint.setColor(accentCol);
        canvas.drawCircle(x, y, r * 0.42f, strokePaint);
        /* Keyhole vertical slot + rim handle */
        fillPaint.setColor(accentCol);
        drawRect.set(x - r * 0.065f, y - r * 0.24f, x + r * 0.065f, y + r * 0.22f);
        canvas.drawRoundRect(drawRect, r * 0.04f, r * 0.04f, fillPaint);
        canvas.drawCircle(x, y - r * 0.76f, r * 0.14f, fillPaint);
        canvas.restore();
    }

    private void drawBitmapCentered(Canvas canvas, Bitmap bmp, float x, float y, float halfW, float halfH, int alpha, int colorIdx, float rotDeg) {
        if (bmp == null) return;
        bmpPaint.setAlpha(alpha);
        bmpPaint.setColorFilter((colorIdx > 0 && colorIdx < colorFilters.length) ? colorFilters[colorIdx] : null);
        canvas.save();
        if (rotDeg != 0f) canvas.rotate(rotDeg, x, y);
        drawRect.set(x - halfW, y - halfH, x + halfW, y + halfH);
        canvas.drawBitmap(bmp, null, drawRect, bmpPaint);
        canvas.restore();
    }

    @Override
    protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        if (!editMode && overlayUiActive) {
            drawOverlayTopBar(canvas);
            return;
        }
        if (!editMode && (hiddenByPhysical || !virtualEnabled)) {
            if (alwaysShowConsole) {
                ControlItem con = resolveAlwaysShowConsoleItem();
                if (con != null) {
                    float x = itemCx(con), y = itemCy(con);
                    float hw = itemHalfW(con), hh = itemHalfH(con);
                    float effAlpha = con.opacity * globalOpacity;
                    boolean pressed = (consoleOnlyPtrId >= 0);
                    int alpha = clampInt(Math.round(effAlpha * 255f) + (pressed ? 40 : 0), 32, 255);
                    drawThemedVectorButton(canvas, con, x, y, hw, hh, alpha, pressed);
                }
            }
            return;
        }

        if (editMode) {
            canvas.drawColor(transparentEditBg ? 0x260B0F13 : 0xE60B0F13);
            int step = LauncherTheme.dp(getContext(), 28);
            for (int gx = 0; gx < getWidth(); gx += step) {
                canvas.drawLine(gx, 0, gx, getHeight(), gridPaint);
            }
            for (int gy = 0; gy < getHeight(); gy += step) {
                canvas.drawLine(0, gy, getWidth(), gy, gridPaint);
            }
        }

        List<ControlItem> items = getCurrentItems();

        for (int i = 0; i < items.size(); i++) {
            ControlItem c = items.get(i);
            if (!editMode && !c.visible) continue;
            float x = itemCx(c), y = itemCy(c);
            float r = itemBaseRadius(c);
            float hw = itemHalfW(c), hh = itemHalfH(c);
            float effAlpha = c.opacity * globalOpacity * (c.visible ? 1.0f : 0.25f);
            boolean pressed = !editMode && i < itemPressed.length && itemPressed[i];
            int alpha = clampInt(Math.round(effAlpha * 255f) + (pressed ? 40 : 0), 32, 255);
            boolean selected = editMode && (i == selectedIdx);

            if (c.kind == KIND_LOCKPICK_DIAL) {
                drawLockpickRotaryDial(canvas, c, x, y, r, alpha, pressed);
            } else if (c.kind == KIND_LOCKPICK_CYLINDER) {
                drawLockpickCylinderDial(canvas, c, x, y, r, alpha, pressed);
            } else if (c.kind == KIND_LSTICK || c.kind == KIND_RSTICK) {
                Bitmap baseBmp = LauncherTheme.loadAssetBitmap(getContext(), resolveAssetPath(c, "base"));
                Bitmap knobBmp = LauncherTheme.loadAssetBitmap(getContext(), resolveAssetPath(c, "knob"));
                drawBitmapCentered(canvas, baseBmp, x, y, r, r, alpha, c.colorIdx, 0f);
                float sx = (c.kind == KIND_LSTICK) ? lStickX : rStickX;
                float sy = (c.kind == KIND_LSTICK) ? lStickY : rStickY;
                float kx = x + sx * (r * 0.50f);
                float ky = y - sy * (r * 0.50f);
                drawBitmapCentered(canvas, knobBmp, kx, ky, r * 0.42f, r * 0.42f, alpha, c.colorIdx, 0f);

                /* Auto-sprint indicator positioned higher up (1.38*r) to match new threshold */
                if (!editMode && c.kind == KIND_LSTICK && pressed && !cursorMenuOpen && activeProfile == PROFILE_GAMEPLAY) {
                    float spY = y - r * 1.38f;
                    float pillR = LauncherTheme.dp(getContext(), 13f);
                    fillPaint.setStyle(Paint.Style.FILL);
                    fillPaint.setColor(leftStickAutoSprint ? 0xCC0284C7 : 0x550B1120);
                    strokePaint.setStyle(Paint.Style.STROKE);
                    strokePaint.setStrokeWidth(LauncherTheme.dp(getContext(), 1.3f));
                    strokePaint.setColor(leftStickAutoSprint ? 0xFF7DD3FC : 0x88CBD5E1);
                    canvas.drawCircle(x, spY, pillR, fillPaint);
                    canvas.drawCircle(x, spY, pillR, strokePaint);
                    textPaint.setColor(leftStickAutoSprint ? 0xFFFFFFFF : 0xCCCBD5E1);
                    textPaint.setTextAlign(Paint.Align.CENTER);
                    textPaint.setTypeface(Typeface.SANS_SERIF);
                    textPaint.setFakeBoldText(true);
                    textPaint.setTextSize(LauncherTheme.dp(getContext(), 10.5f));
                    Paint.FontMetrics fm = textPaint.getFontMetrics();
                    canvas.drawText("▲▲", x, spY - (fm.ascent + fm.descent) * 0.5f, textPaint);
                }
            } else if (c.kind == KIND_DPAD) {
                float arm = r * 0.54f;
                float btnR = r * 0.42f;
                if (c.symbolMode >= 2) {
                    drawThemedDpadArm(canvas, c, x, y - arm, btnR, 0, ((dpadMask & XI_DPAD_UP) != 0) ? 255 : alpha, (dpadMask & XI_DPAD_UP) != 0);
                    drawThemedDpadArm(canvas, c, x, y + arm, btnR, 1, ((dpadMask & XI_DPAD_DOWN) != 0) ? 255 : alpha, (dpadMask & XI_DPAD_DOWN) != 0);
                    drawThemedDpadArm(canvas, c, x - arm, y, btnR, 2, ((dpadMask & XI_DPAD_LEFT) != 0) ? 255 : alpha, (dpadMask & XI_DPAD_LEFT) != 0);
                    drawThemedDpadArm(canvas, c, x + arm, y, btnR, 3, ((dpadMask & XI_DPAD_RIGHT) != 0) ? 255 : alpha, (dpadMask & XI_DPAD_RIGHT) != 0);
                } else {
                    drawBitmapCentered(canvas, LauncherTheme.loadAssetBitmap(getContext(), resolveAssetPath(c, "dpad_up")),
                        x, y - arm, btnR, btnR, ((dpadMask & XI_DPAD_UP) != 0) ? 255 : alpha, c.colorIdx, c.rotationDeg);
                    drawBitmapCentered(canvas, LauncherTheme.loadAssetBitmap(getContext(), resolveAssetPath(c, "dpad_down")),
                        x, y + arm, btnR, btnR, ((dpadMask & XI_DPAD_DOWN) != 0) ? 255 : alpha, c.colorIdx, c.rotationDeg);
                    drawBitmapCentered(canvas, LauncherTheme.loadAssetBitmap(getContext(), resolveAssetPath(c, "dpad_left")),
                        x - arm, y, btnR, btnR, ((dpadMask & XI_DPAD_LEFT) != 0) ? 255 : alpha, c.colorIdx, c.rotationDeg);
                    drawBitmapCentered(canvas, LauncherTheme.loadAssetBitmap(getContext(), resolveAssetPath(c, "dpad_right")),
                        x + arm, y, btnR, btnR, ((dpadMask & XI_DPAD_RIGHT) != 0) ? 255 : alpha, c.colorIdx, c.rotationDeg);
                }
            } else if (c.kind == KIND_GAMEPAD_BTN && c.shape <= 1 && c.symbolMode <= 1 && c.code != ELEM_LTRT) {
                Bitmap bmp = LauncherTheme.loadAssetBitmap(getContext(), resolveAssetPath(c, ""));
                if (bmp != null) {
                    drawBitmapCentered(canvas, bmp, x, y, hw, hh, alpha, c.colorIdx, c.rotationDeg);
                } else {
                    drawThemedVectorButton(canvas, c, x, y, hw, hh, alpha, pressed);
                }
            } else {
                /* All 5 themes with Skyrim Action / Illustrated Skyrim / Daedric Dark models, Nordic/Daedric/Elven Runic, and keyboard shortcut buttons */
                drawThemedVectorButton(canvas, c, x, y, hw, hh, alpha, pressed);
            }

            if (selected) {
                float pad = LauncherTheme.dp(getContext(), 6f);
                drawRect.set(x - hw - pad, y - hh - pad, x + hw + pad, y + hh + pad);
                canvas.drawRoundRect(drawRect, LauncherTheme.dp(getContext(), 10f), LauncherTheme.dp(getContext(), 10f), selStrokePaint);
            }
        }

        /* Draw compact light-gray double-headed link arrow just past the border of LT & RT */
        drawLtRtLinkArrow(canvas, items);
    }

    private float itemEdgeDistAlongDir(ControlItem c, float ux, float uy) {
        float hw = itemHalfW(c);
        float hh = itemHalfH(c);
        if (c.shape == 0) {
            return Math.min(hw, hh);
        }
        float ax = Math.abs(ux), ay = Math.abs(uy);
        float tx = (ax > 1e-4f) ? (hw / ax) : 1e6f;
        float ty = (ay > 1e-4f) ? (hh / ay) : 1e6f;
        return Math.min(tx, ty);
    }

    private void drawLtRtLinkArrow(Canvas canvas, List<ControlItem> items) {
        if (!ltRtLinked[activeProfile]) return;
        int ltIdx = findGamepadBtnIndex(items, ELEM_LT);
        int rtIdx = findGamepadBtnIndex(items, ELEM_RT);
        if (ltIdx < 0 || rtIdx < 0) return;
        ControlItem lt = items.get(ltIdx);
        ControlItem rt = items.get(rtIdx);
        if (!editMode && (!lt.visible || !rt.visible)) return;

        float x1 = itemCx(lt), y1 = itemCy(lt);
        float x2 = itemCx(rt), y2 = itemCy(rt);
        float dx = x2 - x1, dy = y2 - y1;
        float dist = (float) Math.hypot(dx, dy);
        if (dist < 1f) return;

        float ux = dx / dist, uy = dy / dist;
        float px = -uy, py = ux;

        float e1 = itemEdgeDistAlongDir(lt, ux, uy);
        float e2 = itemEdgeDistAlongDir(rt, ux, uy);
        /* Enter 60% past each button's border (stops just before the LT/RT center label) */
        float startOff = e1 * 0.40f;
        float endOff   = e2 * 0.40f;

        float sx = x1 + ux * startOff;
        float sy = y1 + uy * startOff;
        float ex = x2 - ux * endOff;
        float ey = y2 - uy * endOff;

        /* Ensure a clean minimum arrow length if buttons overlap tightly, without invading centers */
        float arrowLen = (ex - sx) * ux + (ey - sy) * uy;
        float minLen = LauncherTheme.dp(getContext(), 14f);
        if (arrowLen < minLen) {
            float mx = (x1 + x2) * 0.5f, my = (y1 + y2) * 0.5f;
            float half = Math.min(minLen * 0.5f, dist * 0.28f);
            sx = mx - ux * half;
            sy = my - uy * half;
            ex = mx + ux * half;
            ey = my + uy * half;
            arrowLen = half * 2f;
        }
        if (arrowLen < 2f) return;

        boolean bothHeld = !editMode
            && ltIdx < itemPressed.length && itemPressed[ltIdx]
            && rtIdx < itemPressed.length && itemPressed[rtIdx];

        float pairOpacity = Math.min(lt.opacity, rt.opacity) * globalOpacity;
        int alpha;
        int rgb;
        if (bothHeld) {
            alpha = clampInt(Math.round(Math.max(pairOpacity, 0.75f) * 235f), 160, 240);
            rgb = 0x00E5E7EB;
        } else if (editMode) {
            alpha = 215;
            rgb = 0x00D1D5DB;
        } else {
            alpha = clampInt(Math.round(pairOpacity * 175f), 55, 175);
            rgb = 0x00D1D5DB;
        }

        float headLen = Math.min(arrowLen * 0.30f, LauncherTheme.dp(getContext(), 6.5f));
        float headHalfW = headLen * 0.62f;

        Paint.Cap prevCap = strokePaint.getStrokeCap();
        Paint.Join prevJoin = strokePaint.getStrokeJoin();
        strokePaint.setStyle(Paint.Style.STROKE);
        strokePaint.setStrokeCap(Paint.Cap.ROUND);
        strokePaint.setStrokeJoin(Paint.Join.ROUND);
        strokePaint.setStrokeWidth(LauncherTheme.dp(getContext(), bothHeld ? 2.2f : (editMode ? 1.8f : 1.5f)));
        strokePaint.setColor((alpha << 24) | rgb);

        /* Shaft */
        canvas.drawLine(sx, sy, ex, ey, strokePaint);

        /* Left arrowhead (toward LT) */
        canvas.drawLine(sx, sy, sx + ux * headLen + px * headHalfW, sy + uy * headLen + py * headHalfW, strokePaint);
        canvas.drawLine(sx, sy, sx + ux * headLen - px * headHalfW, sy + uy * headLen - py * headHalfW, strokePaint);

        /* Right arrowhead (toward RT) */
        canvas.drawLine(ex, ey, ex - ux * headLen + px * headHalfW, ey - uy * headLen + py * headHalfW, strokePaint);
        canvas.drawLine(ex, ey, ex - ux * headLen - px * headHalfW, ey - uy * headLen - py * headHalfW, strokePaint);

        if (editMode) {
            float mx = (sx + ex) * 0.5f;
            float my = (sy + ey) * 0.5f - LauncherTheme.dp(getContext(), 15f);
            float pw = LauncherTheme.dp(getContext(), 19f), ph = LauncherTheme.dp(getContext(), 8f);
            fillPaint.setStyle(Paint.Style.FILL);
            fillPaint.setColor(0xE01F2937);
            drawRect.set(mx - pw, my - ph, mx + pw, my + ph);
            canvas.drawRoundRect(drawRect, ph, ph, fillPaint);
            strokePaint.setStrokeWidth(LauncherTheme.dp(getContext(), 1.0f));
            strokePaint.setColor(0x8CD1D5DB);
            canvas.drawRoundRect(drawRect, ph, ph, strokePaint);
            textPaint.setTextAlign(Paint.Align.CENTER);
            textPaint.setTypeface(Typeface.SANS_SERIF);
            textPaint.setFakeBoldText(true);
            textPaint.setColor(0xFFE5E7EB);
            textPaint.setTextSize(LauncherTheme.dp(getContext(), 8.0f));
            Paint.FontMetrics fm = textPaint.getFontMetrics();
            canvas.drawText("LINK", mx, my - (fm.ascent + fm.descent) * 0.5f, textPaint);
        }

        strokePaint.setStrokeCap(prevCap);
        strokePaint.setStrokeJoin(prevJoin);
    }

    private static float clamp(float v, float lo, float hi) {
        return Math.max(lo, Math.min(hi, v));
    }

    private static int clampInt(int v, int lo, int hi) {
        return Math.max(lo, Math.min(hi, v));
    }
}
