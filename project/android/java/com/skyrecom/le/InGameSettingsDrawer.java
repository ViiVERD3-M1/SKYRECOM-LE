package com.skyrecom.le;

import android.app.Activity;
import android.content.Context;
import android.content.SharedPreferences;
import android.content.res.ColorStateList;
import android.graphics.Rect;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.SystemClock;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;
import java.util.Locale;

/**
 * SKYRECOM LE — Discreet Right-Edge Handle & In-Game 3-Tab Side Settings Drawer
 *
 * Tabs:
 *   1. Save     — QuickSave & QuickLoad (native BGSSaveLoadManager main-thread dispatch)
 *   2. Imagem   — Real-time Color Boost, Real-time Sharpening (MALVYR 9 Vulkan blit, 0 FPS cost),
 *                 and Real-time single-pass native Skyrim FXAA toggle (synced with Launcher)
 *   3. Controle — Live Touch Mouse Camera (enable / sensitivity / acceleration),
 *                 Virtual Gamepad visibility, Auto-hide on physical pad, Button Icon Style
 */
public final class InGameSettingsDrawer {

    private static final String PREFS_LAUNCHER = "skyrecom_launcher";
    public  static final String KEY_HOME_BTN_OPENS_DRAWER = "home_btn_opens_drawer";

    public static boolean isHomeBtnDrawerEnabled(Context ctx) {
        if (ctx == null) return false;
        return ctx.getSharedPreferences(PREFS_LAUNCHER, Context.MODE_PRIVATE)
            .getBoolean(KEY_HOME_BTN_OPENS_DRAWER, false);
    }

    public static void setHomeBtnDrawerEnabled(Context ctx, boolean enabled) {
        if (ctx == null) return;
        ctx.getSharedPreferences(PREFS_LAUNCHER, Context.MODE_PRIVATE)
            .edit().putBoolean(KEY_HOME_BTN_OPENS_DRAWER, enabled).apply();
    }
    private static final int[] POST_SHARPEN_VALUES = { 0, 15, 25, 40, 75, 100 };
    private static final String[] POST_UPSCALER_KEYS = { "off", "balanced", "quality" };
    private static final String[] POST_UPSCALER_LABELS = { "Desligado", "Equilibrado", "Qualidade" };
    private static final String[] POST_SHARPEN_MODE_KEYS = { "classic", "adaptive" };
    private static final String[] POST_SHARPEN_MODE_LABELS = { "Normal", "Adaptativo" };
    private static final String[] POST_COLOR_KEYS  = { "off", "natural", "vivid", "cool" };
    private static final String[] POST_COLOR_LABELS = { "Desligado", "Natural", "Vívido", "Frio" };

    private final Activity activity;
    private final String gameRoot;
    private final VirtualGamepadView vpadView;

    private TextView handleBtn;
    private FrameLayout drawerBackdrop;
    private LinearLayout drawerPanel;
    private Button[] tabBtns = new Button[4];
    private ScrollView tabScroll;
    private LinearLayout tabBody;
    private TextView drawerHintTv;

    private int activeTab = 0; /* 0 = Save, 1 = Imagem, 2 = Métricas, 3 = Controle */
    private boolean isOpen = false;
    private int panelWidthPx = 0;

    /* Lightweight event-driven gamepad navigation state (zero polling, zero threads) */
    private boolean gamepadNavActive = false;
    private int gamepadThemeHint = -1;
    private View focusedControl = null;
    private int lastFocusedIndex = 0;
    private GradientDrawable focusRingDrawable = null;
    private long lastStickUptimeMs = 0L;
    private int lastStickDir = 0;
    private boolean ltHeld = false;
    private boolean rtHeld = false;
    private long lastTabSwitchUptimeMs = 0L;

    public InGameSettingsDrawer(Activity activity, String gameRoot, VirtualGamepadView vpadView) {
        this.activity = activity;
        this.gameRoot = (gameRoot != null) ? gameRoot : "";
        this.vpadView = vpadView;
    }

    public void attachTo(ViewGroup rootLayout) {
        if (rootLayout == null) return;

        int screenW = activity.getResources().getDisplayMetrics().widthPixels;
        panelWidthPx = Math.min(dp(336), Math.max(dp(260), (int) (screenW * 0.48f)));

        /* 1. Discreet semi-transparent right-edge handle button (zero touch blocking outside its tiny rect) */
        handleBtn = new TextView(activity);
        handleBtn.setText("‹");
        handleBtn.setTextColor(0xD8E2E8F0);
        handleBtn.setTextSize(17f);
        handleBtn.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        handleBtn.setGravity(Gravity.CENTER);
        handleBtn.setAlpha(0.55f);
        GradientDrawable handleBg = new GradientDrawable();
        handleBg.setColor(0xB80C121B);
        handleBg.setStroke(dp(1f), 0x6638BDF8);
        float r = dp(10);
        handleBg.setCornerRadii(new float[] { r, r, 0f, 0f, 0f, 0f, r, r });
        handleBtn.setBackground(handleBg);
        handleBtn.setOnClickListener(v -> openDrawer());

        FrameLayout.LayoutParams hlp = new FrameLayout.LayoutParams(dp(24), dp(48));
        hlp.gravity = Gravity.END | Gravity.TOP;
        hlp.topMargin = dp(12);
        rootLayout.addView(handleBtn, hlp);

        /* 2. Slide-out drawer backdrop + right side panel (GONE when closed -> 0 input interference) */
        drawerBackdrop = new FrameLayout(activity);
        drawerBackdrop.setBackgroundColor(0x66000000);
        drawerBackdrop.setVisibility(View.GONE);
        drawerBackdrop.setClickable(true);
        drawerBackdrop.setOnClickListener(v -> closeDrawer());

        drawerPanel = new LinearLayout(activity);
        drawerPanel.setOrientation(LinearLayout.VERTICAL);
        drawerPanel.setClickable(true); /* swallow clicks inside panel so backdrop doesn't close */
        GradientDrawable panelBg = new GradientDrawable();
        panelBg.setColor(0xF00B1018);
        panelBg.setStroke(dp(1f), 0x5538BDF8);
        float pr = dp(10);
        panelBg.setCornerRadii(new float[] { pr, pr, 0f, 0f, 0f, 0f, pr, pr });
        drawerPanel.setBackground(panelBg);
        drawerPanel.setPadding(dp(12), dp(10), dp(12), dp(10));

        /* Header */
        LinearLayout header = new LinearLayout(activity);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);
        header.setPadding(dp(2), 0, 0, dp(8));

        TextView titleTv = new TextView(activity);
        titleTv.setText(tr("Menu Rápido"));
        titleTv.setTextColor(0xFFF1F5F9);
        titleTv.setTextSize(14f);
        titleTv.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        header.addView(titleTv, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        Button closeBtn = new Button(activity);
        closeBtn.setText("✕");
        closeBtn.setTextColor(0xFF94A3B8);
        closeBtn.setTextSize(12f);
        closeBtn.setPadding(0, 0, 0, 0);
        closeBtn.setMinimumWidth(0);
        closeBtn.setMinimumHeight(0);
        GradientDrawable cBg = new GradientDrawable();
        cBg.setColor(0x18FFFFFF);
        cBg.setStroke(dp(1f), 0x33FFFFFF);
        cBg.setCornerRadius(dp(6));
        closeBtn.setBackground(cBg);
        closeBtn.setFocusable(false);
        closeBtn.setOnClickListener(v -> closeDrawer());
        header.addView(closeBtn, new LinearLayout.LayoutParams(dp(28), dp(28)));
        drawerPanel.addView(header);

        /* 4 Tabs: Save | Imagem | Métricas | Controle */
        LinearLayout tabRow = new LinearLayout(activity);
        tabRow.setOrientation(LinearLayout.HORIZONTAL);
        tabRow.setPadding(0, 0, 0, dp(8));
        tabRow.setDescendantFocusability(ViewGroup.FOCUS_BLOCK_DESCENDANTS);
        String[] tabLabels = { "Save", "Imagem", "Métricas", "Controle" };
        for (int i = 0; i < 4; i++) {
            final int idx = i;
            Button tb = new Button(activity);
            tb.setText(tr(tabLabels[i]));
            tb.setAllCaps(false);
            tb.setTextSize(10.5f);
            tb.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
            tb.setPadding(dp(2), dp(4), dp(2), dp(4));
            tb.setMinimumWidth(0);
            tb.setMinimumHeight(dp(30));
            tb.setFocusable(false);
            tb.setOnClickListener(v -> {
                activeTab = idx;
                lastFocusedIndex = 0;
                updateTabStyles();
                renderActiveTab();
                if (tabScroll != null) tabScroll.scrollTo(0, 0);
            });
            LinearLayout.LayoutParams tlp = new LinearLayout.LayoutParams(0, dp(32), 1f);
            if (i > 0) tlp.leftMargin = dp(4);
            tabRow.addView(tb, tlp);
            tabBtns[i] = tb;
        }
        drawerPanel.addView(tabRow);

        /* Scrollable tab content */
        tabScroll = new ScrollView(activity);
        tabScroll.setVerticalScrollBarEnabled(false);
        tabBody = new LinearLayout(activity);
        tabBody.setOrientation(LinearLayout.VERTICAL);
        tabBody.setPadding(dp(2), dp(2), dp(2), dp(12));
        tabScroll.addView(tabBody, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        drawerPanel.addView(tabScroll, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        /* Discreet 1-line gamepad legend at bottom of drawer (visible ONLY when a controller is connected) */
        drawerHintTv = new TextView(activity);
        drawerHintTv.setTextSize(9.5f);
        drawerHintTv.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        drawerHintTv.setTextColor(0xFF93C5FD);
        drawerHintTv.setGravity(Gravity.CENTER_VERTICAL | Gravity.START);
        drawerHintTv.setSingleLine(true);
        drawerHintTv.setEllipsize(android.text.TextUtils.TruncateAt.END);
        drawerHintTv.setPadding(dp(4), dp(5), dp(4), dp(2));
        drawerHintTv.setVisibility(View.GONE);
        drawerPanel.addView(drawerHintTv, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        FrameLayout.LayoutParams plp = new FrameLayout.LayoutParams(panelWidthPx, ViewGroup.LayoutParams.MATCH_PARENT);
        plp.gravity = Gravity.END;
        drawerBackdrop.addView(drawerPanel, plp);

        rootLayout.addView(drawerBackdrop, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        updateTabStyles();
        try {
            int initUp = getSavedUpscalerModeIdx();
            SkyrimSDLActivity.nativeSetLivePostFx(getSavedSharpenPct(), getSavedColorProfileIdx());
            SkyrimSDLActivity.nativeSetLiveSharpenMode(getSavedSharpenModeIdx());
            SkyrimSDLActivity.nativeSetLiveUpscalerMode(initUp);
            SkyrimSDLActivity.nativeSetLiveSmaa(initUp == 0 ? getSavedSmaaLevel() : 0);
        } catch (Throwable ignored) {}
    }

    public boolean isOpen() {
        return isOpen;
    }

    public void toggleDrawer() {
        toggleDrawer(false);
    }

    public void toggleDrawer(boolean fromGamepad) {
        if (isOpen) closeDrawer();
        else openDrawer(fromGamepad);
    }

    public void openDrawer() {
        openDrawer(false);
    }

    public void openDrawer(boolean fromGamepad) {
        if (drawerBackdrop == null || drawerPanel == null || isOpen) return;
        isOpen = true;
        gamepadNavActive = fromGamepad;
        lastFocusedIndex = 0;
        lastStickDir = 0;
        ltHeld = false;
        rtHeld = false;
        if (vpadView != null) vpadView.clearInput();
        PhysicalControllerManager.getInstance().releaseAllActiveInputs();
        if (handleBtn != null) handleBtn.setVisibility(View.GONE);
        refreshGamepadHintBar(-2);
        renderActiveTab();
        if (tabScroll != null) tabScroll.scrollTo(0, 0);
        drawerBackdrop.setVisibility(View.VISIBLE);
        drawerBackdrop.bringToFront();
        drawerPanel.setTranslationX(panelWidthPx);
        drawerPanel.animate().translationX(0f).setDuration(160L).start();
        if (fromGamepad) {
            drawerPanel.post(() -> focusControlByIndex(0));
        }
    }

    public void closeDrawer() {
        if (drawerBackdrop == null || drawerPanel == null || !isOpen) return;
        isOpen = false;
        clearGamepadFocus();
        gamepadNavActive = false;
        lastStickDir = 0;
        ltHeld = false;
        rtHeld = false;
        drawerPanel.animate().translationX(panelWidthPx).setDuration(140L).withEndAction(() -> {
            if (!isOpen) {
                drawerBackdrop.setVisibility(View.GONE);
                if (handleBtn != null) {
                    handleBtn.setVisibility(View.VISIBLE);
                    handleBtn.bringToFront();
                }
            }
        }).start();
    }

    public void onTouchDown() {
        if (gamepadNavActive) {
            gamepadNavActive = false;
            clearGamepadFocus();
        }
    }

    /* =========================================================================
     * Lightweight Event-Driven In-Drawer Gamepad Navigation (Zero Polling)
     * ========================================================================= */

    private GradientDrawable getFocusRing() {
        if (focusRingDrawable == null) {
            focusRingDrawable = new GradientDrawable();
            focusRingDrawable.setColor(0x00000000);
            focusRingDrawable.setStroke(dp(2f), 0xFF67E8F9);
            focusRingDrawable.setCornerRadius(dp(6f));
        }
        return focusRingDrawable;
    }

    private void clearGamepadFocus() {
        if (focusedControl != null) {
            if (focusedControl.getForeground() == focusRingDrawable) {
                focusedControl.setForeground(null);
            }
            focusedControl = null;
        }
    }

    private void refreshGamepadHintBar(int explicitTheme) {
        if (drawerHintTv == null) return;
        int th = explicitTheme;
        if (th < -1) {
            java.util.List<PhysicalGamepadMapper.ControllerInfo> pads =
                PhysicalControllerManager.getInstance().listAllAcceptedControllers();
            th = (pads == null || pads.isEmpty())
                ? -1
                : PhysicalGamepadMapper.getConnectedPrimaryIconThemeHint(activity);
        }
        gamepadThemeHint = th;
        if (th < 0) {
            drawerHintTv.setVisibility(View.GONE);
            return;
        }
        drawerHintTv.setText("A/✕ " + tr("Confirmar")
            + "   •   B/○ " + tr("Fechar")
            + "   •   LT/RT " + tr("Abas"));
        drawerHintTv.setVisibility(View.VISIBLE);
    }

    private void collectInteractiveViews(View root, java.util.List<View> out) {
        if (root == null || root.getVisibility() != View.VISIBLE || !root.isEnabled()) return;
        if (root instanceof Button || root instanceof CheckBox || root instanceof SeekBar) {
            out.add(root);
            return;
        }
        if (root instanceof ViewGroup) {
            ViewGroup vg = (ViewGroup) root;
            for (int i = 0; i < vg.getChildCount(); i++) {
                collectInteractiveViews(vg.getChildAt(i), out);
            }
        }
    }

    private View findTopRowInTabBody(View child) {
        if (child == null || tabBody == null) return null;
        View cur = child;
        while (cur != null) {
            android.view.ViewParent p = cur.getParent();
            if (p == tabBody) return cur;
            cur = (p instanceof View) ? (View) p : null;
        }
        return null;
    }

    private void scrollFocusedIntoView(View target) {
        if (target == null || tabScroll == null || tabBody == null) return;
        View row = findTopRowInTabBody(target);
        View anchor = (row != null) ? row : target;
        Rect rect = new Rect(0, 0, anchor.getWidth(), anchor.getHeight());
        try {
            tabBody.offsetDescendantRectToMyCoords(anchor, rect);
        } catch (Throwable ignored) {
            rect.top = anchor.getTop();
            rect.bottom = anchor.getBottom();
        }
        int scrollY = tabScroll.getScrollY();
        int viewH = tabScroll.getHeight();
        if (viewH <= 0) return;
        int pad = dp(28);
        int maxScroll = Math.max(0, tabBody.getHeight() - viewH);
        if (rect.bottom + pad > scrollY + viewH) {
            tabScroll.smoothScrollTo(0, Math.min(maxScroll, rect.bottom + pad - viewH));
        } else if (rect.top - pad < scrollY) {
            tabScroll.smoothScrollTo(0, Math.max(0, rect.top - pad));
        }
    }

    private void setFocusedControl(View target, int idx) {
        clearGamepadFocus();
        if (target == null) return;
        focusedControl = target;
        lastFocusedIndex = idx;
        target.setForeground(getFocusRing());
        scrollFocusedIntoView(target);
    }

    private void focusControlByIndex(int desiredIdx) {
        java.util.List<View> items = new java.util.ArrayList<>();
        collectInteractiveViews(tabBody, items);
        if (items.isEmpty()) {
            clearGamepadFocus();
            return;
        }
        int idx = Math.max(0, Math.min(items.size() - 1, desiredIdx));
        setFocusedControl(items.get(idx), idx);
    }

    private void moveDrawerFocus(int dir) {
        gamepadNavActive = true;
        java.util.List<View> items = new java.util.ArrayList<>();
        collectInteractiveViews(tabBody, items);
        if (items.isEmpty()) return;

        int curIdx = (focusedControl != null) ? items.indexOf(focusedControl) : -1;
        if (curIdx < 0) {
            setFocusedControl(items.get(Math.max(0, Math.min(items.size() - 1, lastFocusedIndex))),
                Math.max(0, Math.min(items.size() - 1, lastFocusedIndex)));
            return;
        }
        View cur = items.get(curIdx);

        /* Left / Right on a SeekBar adjusts it smoothly with fromUser=true */
        if ((dir == View.FOCUS_LEFT || dir == View.FOCUS_RIGHT) && cur instanceof SeekBar) {
            SeekBar sb = (SeekBar) cur;
            int max = sb.getMax();
            if (max > 0) {
                int step = (max <= 20) ? 1 : Math.max(1, max / 20);
                sb.setKeyProgressIncrement(step);
                int kc = (dir == View.FOCUS_RIGHT) ? KeyEvent.KEYCODE_DPAD_RIGHT : KeyEvent.KEYCODE_DPAD_LEFT;
                sb.onKeyDown(kc, new KeyEvent(KeyEvent.ACTION_DOWN, kc));
            }
            return;
        }

        View curRow = findTopRowInTabBody(cur);
        if (dir == View.FOCUS_LEFT || dir == View.FOCUS_RIGHT) {
            int step = (dir == View.FOCUS_LEFT) ? -1 : 1;
            int probe = curIdx + step;
            if (probe >= 0 && probe < items.size() && findTopRowInTabBody(items.get(probe)) == curRow) {
                setFocusedControl(items.get(probe), probe);
            }
            return;
        }

        /* UP / DOWN moves strictly row-by-row with smooth auto-scroll */
        int step = (dir == View.FOCUS_UP) ? -1 : 1;
        int probe = curIdx + step;
        while (probe >= 0 && probe < items.size()
                && curRow != null && findTopRowInTabBody(items.get(probe)) == curRow) {
            probe += step;
        }
        if (probe >= 0 && probe < items.size()) {
            if (step < 0) {
                View destRow = findTopRowInTabBody(items.get(probe));
                while (probe > 0 && destRow != null && findTopRowInTabBody(items.get(probe - 1)) == destRow) {
                    probe--;
                }
            }
            setFocusedControl(items.get(probe), probe);
        }
    }

    private void switchTabByDelta(int delta) {
        activeTab = (activeTab + delta + 4) % 4;
        lastFocusedIndex = 0;
        updateTabStyles();
        renderActiveTab();
        if (tabScroll != null) tabScroll.scrollTo(0, 0);
        if (gamepadNavActive && drawerPanel != null) {
            drawerPanel.post(() -> focusControlByIndex(0));
        }
    }

    public boolean handleGamepadKeyEvent(KeyEvent ev) {
        if (!isOpen || ev == null) return false;
        InputDevice dev = ev.getDevice();
        if (dev == null && ev.getDeviceId() > 0) dev = InputDevice.getDevice(ev.getDeviceId());
        if (dev != null && dev.isVirtual()) return false;
        boolean accepted = (dev != null && PhysicalControllerManager.getInstance().isAcceptedGamepad(dev))
            || KeyEvent.isGamepadButton(ev.getKeyCode())
            || PhysicalGamepadMapper.isLinuxGamepadScanCode(ev.getScanCode());
        if (!accepted) return false;

        if (dev != null) {
            int devTheme = PhysicalGamepadMapper.isPlayStationDevice(dev.getVendorId(), dev.getName())
                ? PhysicalGamepadMapper.THEME_PLAYSTATION
                : (PhysicalGamepadMapper.isNintendoDevice(dev.getVendorId(), dev.getName())
                    ? PhysicalGamepadMapper.THEME_NINTENDO : PhysicalGamepadMapper.THEME_XBOX);
            if (devTheme != gamepadThemeHint) {
                refreshGamepadHintBar(devTheme);
            }
        }

        boolean isPs = (gamepadThemeHint == PhysicalGamepadMapper.THEME_PLAYSTATION);
        int slot = PhysicalGamepadMapper.resolveLogicalSlot(ev, isPs);
        int action = ev.getAction();
        if (action == KeyEvent.ACTION_UP) {
            if (slot == 14) ltHeld = false;
            else if (slot == 15) rtHeld = false;
            return true; /* Swallow ALL physical gamepad releases while drawer is open */
        }
        if (action != KeyEvent.ACTION_DOWN) return true;

        gamepadNavActive = true;
        if (slot == 10) { moveDrawerFocus(View.FOCUS_UP);    return true; }
        if (slot == 11) { moveDrawerFocus(View.FOCUS_DOWN);  return true; }
        if (slot == 12) { moveDrawerFocus(View.FOCUS_LEFT);  return true; }
        if (slot == 13) { moveDrawerFocus(View.FOCUS_RIGHT); return true; }

        if (ev.getRepeatCount() > 0) return true;

        if (slot == 0) {
            /* A / ✕ -> Confirm / Toggle */
            if (focusedControl == null || focusedControl.getParent() == null) {
                focusControlByIndex(lastFocusedIndex);
                return true;
            }
            if (focusedControl.isEnabled()) {
                final int savedIdx = lastFocusedIndex;
                focusedControl.performClick();
                /* If performClick triggered renderActiveTab(), restore highlight cleanly on the same item */
                if (isOpen && gamepadNavActive && drawerPanel != null) {
                    drawerPanel.post(() -> {
                        if (isOpen && gamepadNavActive && (focusedControl == null || !focusedControl.isAttachedToWindow())) {
                            focusControlByIndex(savedIdx);
                        }
                    });
                }
            }
            return true;
        }
        if (slot == 1) {
            /* B / ○ -> Close drawer & return control to Skyrim */
            closeDrawer();
            return true;
        }
        if (slot == 8 || slot == 14) {
            long now = SystemClock.uptimeMillis();
            if (slot == 14) {
                if (!ltHeld && (now - lastTabSwitchUptimeMs) >= 180L) {
                    ltHeld = true;
                    lastTabSwitchUptimeMs = now;
                    switchTabByDelta(-1);
                }
            } else if ((now - lastTabSwitchUptimeMs) >= 150L) {
                lastTabSwitchUptimeMs = now;
                switchTabByDelta(-1);
            }
            return true;
        }
        if (slot == 9 || slot == 15) {
            long now = SystemClock.uptimeMillis();
            if (slot == 15) {
                if (!rtHeld && (now - lastTabSwitchUptimeMs) >= 180L) {
                    rtHeld = true;
                    lastTabSwitchUptimeMs = now;
                    switchTabByDelta(1);
                }
            } else if ((now - lastTabSwitchUptimeMs) >= 150L) {
                lastTabSwitchUptimeMs = now;
                switchTabByDelta(1);
            }
            return true;
        }
        /* Swallow any remaining gamepad button so nothing leaks to Skyrim while drawer is open */
        return true;
    }

    public boolean handleGamepadMotionEvent(MotionEvent ev) {
        if (!isOpen || ev == null || ev.getActionMasked() != MotionEvent.ACTION_MOVE) return false;
        int src = ev.getSource();
        boolean isJoy = ((src & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK)
            || ((src & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD)
            || ((src & InputDevice.SOURCE_CLASS_JOYSTICK) == InputDevice.SOURCE_CLASS_JOYSTICK)
            || ((src & InputDevice.SOURCE_DPAD) == InputDevice.SOURCE_DPAD);
        if (!isJoy) return false;
        InputDevice dev = ev.getDevice();
        if (dev == null && ev.getDeviceId() > 0) dev = InputDevice.getDevice(ev.getDeviceId());
        if (dev == null || dev.isVirtual()) return false;
        if (!PhysicalControllerManager.getInstance().isAcceptedGamepad(dev)) return false;

        /* Analog LT / RT tab switching (deduplicated with digital L2/R2) */
        float lt = Math.max(ev.getAxisValue(MotionEvent.AXIS_LTRIGGER), ev.getAxisValue(MotionEvent.AXIS_BRAKE));
        float rt = Math.max(ev.getAxisValue(MotionEvent.AXIS_RTRIGGER), ev.getAxisValue(MotionEvent.AXIS_GAS));
        long now = SystemClock.uptimeMillis();
        if (lt > 0.65f) {
            if (!ltHeld && (now - lastTabSwitchUptimeMs) >= 180L) {
                ltHeld = true;
                lastTabSwitchUptimeMs = now;
                gamepadNavActive = true;
                switchTabByDelta(-1);
                return true;
            }
        } else if (lt < 0.25f) {
            ltHeld = false;
        }
        if (rt > 0.65f) {
            if (!rtHeld && (now - lastTabSwitchUptimeMs) >= 180L) {
                rtHeld = true;
                lastTabSwitchUptimeMs = now;
                gamepadNavActive = true;
                switchTabByDelta(1);
                return true;
            }
        } else if (rt < 0.25f) {
            rtHeld = false;
        }

        /* HAT D-Pad or Left Stick navigation */
        float x = ev.getAxisValue(MotionEvent.AXIS_HAT_X);
        float y = ev.getAxisValue(MotionEvent.AXIS_HAT_Y);
        if (Math.abs(x) < 0.5f && Math.abs(y) < 0.5f) {
            x = ev.getAxisValue(MotionEvent.AXIS_X);
            y = ev.getAxisValue(MotionEvent.AXIS_Y);
        }
        int dir = 0;
        if (Math.abs(y) >= 0.55f && Math.abs(y) >= Math.abs(x)) {
            dir = (y < 0f) ? View.FOCUS_UP : View.FOCUS_DOWN;
        } else if (Math.abs(x) >= 0.55f) {
            dir = (x < 0f) ? View.FOCUS_LEFT : View.FOCUS_RIGHT;
        }
        if (dir == 0) {
            lastStickDir = 0;
            return true; /* Still swallow motion so right/left stick never moves camera/player in Skyrim! */
        }
        long delay = (dir == lastStickDir) ? 185L : 0L;
        if (now - lastStickUptimeMs >= delay) {
            lastStickDir = dir;
            lastStickUptimeMs = now;
            moveDrawerFocus(dir);
        }
        return true;
    }

    public void bringHandleToFront() {
        if (handleBtn != null && !isOpen) handleBtn.bringToFront();
        if (drawerBackdrop != null && isOpen) drawerBackdrop.bringToFront();
    }

    private void updateTabStyles() {
        for (int i = 0; i < tabBtns.length; i++) {
            boolean sel = (i == activeTab);
            GradientDrawable bg = new GradientDrawable();
            bg.setCornerRadius(dp(6));
            bg.setColor(sel ? 0x2E38BDF8 : 0x10FFFFFF);
            bg.setStroke(dp(1f), sel ? 0xFF38BDF8 : 0x26FFFFFF);
            tabBtns[i].setBackground(bg);
            tabBtns[i].setTextColor(sel ? 0xFF7DD3FC : 0xFFCBD5E1);
        }
    }

    private void renderActiveTab() {
        if (tabBody == null) return;
        tabBody.removeAllViews();
        if (activeTab == 0) renderTabSave();
        else if (activeTab == 1) renderTabImagem();
        else if (activeTab == 2) renderTabMetricas();
        else renderTabControle();
    }

    /* =========================================================================
     * TAB 1: SAVE (QuickSave & QuickLoad)
     * ========================================================================= */
    private void renderTabSave() {
        addSectionTitle("Ações Rápidas de Save");

        Button btnSave = makeActionButton("Save Rápido", true);
        btnSave.setOnClickListener(v -> {
            try { SkyrimSDLActivity.nativeQuickSave(); } catch (Throwable ignored) {}
            closeDrawer();
            Toast.makeText(activity, tr("Save rápido solicitado!"), Toast.LENGTH_SHORT).show();
        });
        LinearLayout.LayoutParams lp1 = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(42));
        lp1.bottomMargin = dp(10);
        tabBody.addView(btnSave, lp1);

        Button btnLoad = makeActionButton("Load Rápido", false);
        btnLoad.setOnClickListener(v -> {
            try { SkyrimSDLActivity.nativeQuickLoad(); } catch (Throwable ignored) {}
            closeDrawer();
            Toast.makeText(activity, tr("Load rápido solicitado!"), Toast.LENGTH_SHORT).show();
        });
        LinearLayout.LayoutParams lp2 = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(42));
        lp2.bottomMargin = dp(10);
        tabBody.addView(btnLoad, lp2);

        Button btnPrint = makeActionButton("Capturar Tela (Print)", false);
        btnPrint.setOnClickListener(v -> {
            closeDrawer();
            if (activity instanceof SkyrimSDLActivity) {
                ((SkyrimSDLActivity) activity).captureCleanScreenshot();
            }
        });
        LinearLayout.LayoutParams lp3 = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(42));
        lp3.bottomMargin = dp(12);
        tabBody.addView(btnPrint, lp3);

        TextView note = new TextView(activity);
        note.setText(tr("Usa o sistema nativo de QuickSave / QuickLoad do Skyrim. A captura de tela salva uma imagem limpa em Pictures/SKYRECOM LE sem os controles na tela."));
        note.setTextColor(0xFF94A3B8);
        note.setTextSize(10.5f);
        tabBody.addView(note);
    }

    /* =========================================================================
     * TAB 2: IMAGEM (Real-Time Color Boost + Nitidez + Native Single-Pass FXAA)
     * ========================================================================= */
    private int getSavedSharpenPct() {
        int val = activity.getSharedPreferences(PREFS_LAUNCHER, Context.MODE_PRIVATE)
            .getInt("malvyr_post_sharpen", 40);
        for (int v : POST_SHARPEN_VALUES) if (v == val) return val;
        return 40;
    }

    private int getSavedColorProfileIdx() {
        String key = activity.getSharedPreferences(PREFS_LAUNCHER, Context.MODE_PRIVATE)
            .getString("malvyr_post_color_profile", "cool");
        for (int i = 0; i < POST_COLOR_KEYS.length; i++) {
            if (POST_COLOR_KEYS[i].equals(key)) return i;
        }
        return 0;
    }

    private int getSavedSharpenModeIdx() {
        String key = activity.getSharedPreferences(PREFS_LAUNCHER, Context.MODE_PRIVATE)
            .getString("malvyr_post_sharpen_mode", "classic");
        return "adaptive".equals(key) ? 1 : 0;
    }

    private int getSavedSmaaLevel() {
        android.content.SharedPreferences prefs = activity.getSharedPreferences(PREFS_LAUNCHER, Context.MODE_PRIVATE);
        if (prefs.contains("malvyr_post_smaa_level")) {
            return Math.max(0, Math.min(2, prefs.getInt("malvyr_post_smaa_level", 0)));
        }
        return prefs.getBoolean("malvyr_post_smaa", false) ? 1 : 0;
    }

    private int getSavedUpscalerModeIdx() {
        String key = activity.getSharedPreferences(PREFS_LAUNCHER, Context.MODE_PRIVATE)
            .getString("malvyr_post_upscaler", "off");
        if ("balanced".equals(key)) return 1;
        if ("quality".equals(key)) return 2;
        return 0;
    }

    private void applyAndPersistUpscaler(int mode) {
        int safe = Math.max(0, Math.min(2, mode));
        try { SkyrimSDLActivity.nativeSetLiveUpscalerMode(safe); } catch (Throwable ignored) {}
        SharedPreferences.Editor ed = activity.getSharedPreferences(PREFS_LAUNCHER, Context.MODE_PRIVATE).edit()
            .putString("malvyr_post_upscaler", POST_UPSCALER_KEYS[safe]);
        if (safe != 0) {
            try { SkyrimSDLActivity.nativeSetLiveSmaa(0); } catch (Throwable ignored) {}
            ed.putInt("malvyr_post_smaa_level", 0);
            ed.putBoolean("malvyr_post_smaa", false);
        }
        ed.apply();
        syncUpscalerToMalvyrConf(safe);
    }

    private void syncUpscalerToMalvyrConf(int mode) {
        if (gameRoot.isEmpty()) return;
        File conf = new File(gameRoot, "SKYRECOM/Recomp/malvyr9.conf");
        if (!conf.exists() || !conf.isFile()) return;
        try {
            byte[] bytes = new byte[(int) Math.min(conf.length(), 128 * 1024)];
            try (FileInputStream fis = new FileInputStream(conf)) {
                int n = fis.read(bytes);
                if (n < 0) n = 0;
                String text = new String(bytes, 0, n, StandardCharsets.UTF_8);
                StringBuilder out = new StringBuilder();
                for (String line : text.split("\n")) {
                    String t = line.trim();
                    if (t.startsWith("malvyr.postUpscaler")) continue;
                    if (mode != 0 && t.startsWith("malvyr.postSmaa")) continue;
                    out.append(line).append('\n');
                }
                out.append("malvyr.postUpscaler = ").append(POST_UPSCALER_KEYS[Math.max(0, Math.min(2, mode))]).append('\n');
                if (mode != 0) {
                    out.append("malvyr.postSmaa = 0\n");
                }
                try (FileOutputStream fos = new FileOutputStream(conf)) {
                    fos.write(out.toString().getBytes(StandardCharsets.UTF_8));
                }
            }
        } catch (Throwable ignored) {}
    }

    private void applyAndPersistSmaa(int level) {
        int safe = Math.max(0, Math.min(2, level));
        try { SkyrimSDLActivity.nativeSetLiveSmaa(safe); } catch (Throwable ignored) {}
        activity.getSharedPreferences(PREFS_LAUNCHER, Context.MODE_PRIVATE).edit()
            .putInt("malvyr_post_smaa_level", safe)
            .putBoolean("malvyr_post_smaa", safe != 0).apply();
        syncSmaaToMalvyrConf(safe);
    }

    private void syncSmaaToMalvyrConf(int level) {
        if (gameRoot.isEmpty()) return;
        File conf = new File(gameRoot, "SKYRECOM/Recomp/malvyr9.conf");
        if (!conf.exists() || !conf.isFile()) return;
        try {
            byte[] bytes = new byte[(int) Math.min(conf.length(), 128 * 1024)];
            try (FileInputStream fis = new FileInputStream(conf)) {
                int n = fis.read(bytes);
                if (n < 0) n = 0;
                String text = new String(bytes, 0, n, StandardCharsets.UTF_8);
                StringBuilder out = new StringBuilder();
                for (String line : text.split("\n")) {
                    String t = line.trim();
                    if (t.startsWith("malvyr.postSmaa")) continue;
                    out.append(line).append('\n');
                }
                out.append("malvyr.postSmaa = ").append(Math.max(0, Math.min(2, level))).append('\n');
                try (FileOutputStream fos = new FileOutputStream(conf)) {
                    fos.write(out.toString().getBytes(StandardCharsets.UTF_8));
                }
            }
        } catch (Throwable ignored) {}
    }

    private void applyAndPersistPostFx(int sharpenPct, int colorIdx, int sharpenModeIdx) {
        int safeColor = Math.max(0, Math.min(POST_COLOR_KEYS.length - 1, colorIdx));
        int safeMode = (sharpenModeIdx == 1) ? 1 : 0;
        try {
            SkyrimSDLActivity.nativeSetLivePostFx(sharpenPct, safeColor);
            SkyrimSDLActivity.nativeSetLiveSharpenMode(safeMode);
        } catch (Throwable ignored) {}
        activity.getSharedPreferences(PREFS_LAUNCHER, Context.MODE_PRIVATE).edit()
            .putInt("malvyr_post_sharpen", sharpenPct)
            .putString("malvyr_post_sharpen_mode", POST_SHARPEN_MODE_KEYS[safeMode])
            .putString("malvyr_post_color_profile", POST_COLOR_KEYS[safeColor])
            .apply();
        syncPostFxToMalvyrConf(sharpenPct, POST_COLOR_KEYS[safeColor], POST_SHARPEN_MODE_KEYS[safeMode]);
    }

    private int getSavedMalvyrHudMode() {
        if (gameRoot != null && !gameRoot.isEmpty()) {
            File conf = new File(gameRoot, "SKYRECOM/Recomp/malvyr9.conf");
            if (conf.isFile()) {
                try {
                    byte[] bytes = new byte[(int) Math.min(conf.length(), 65536L)];
                    try (FileInputStream fis = new FileInputStream(conf)) {
                        int n = fis.read(bytes);
                        if (n > 0) {
                            String txt = new String(bytes, 0, n, StandardCharsets.UTF_8);
                            for (String line : txt.split("\n")) {
                                String t = line.trim();
                                if (t.startsWith("#") || t.isEmpty()) continue;
                                int eq = t.indexOf('=');
                                if (eq <= 0) continue;
                                String k = t.substring(0, eq).trim().toLowerCase(Locale.US);
                                if ("malvyr.hud".equals(k)) {
                                    String v = t.substring(eq + 1).trim().toLowerCase(Locale.US);
                                    if ("0".equals(v) || "off".equals(v) || "false".equals(v) || "none".equals(v)) return 0;
                                    if ("2".equals(v) || "full".equals(v) || "all".equals(v)) return 2;
                                    if ("1".equals(v) || "compact".equals(v) || "true".equals(v) || "fps".equals(v) || !v.isEmpty()) return 1;
                                }
                            }
                        }
                    }
                } catch (Throwable ignored) {}
            }
        }
        return Math.max(0, Math.min(2, activity.getSharedPreferences(PREFS_LAUNCHER, Context.MODE_PRIVATE).getInt("malvyr_hud_mode", 0)));
    }

    private void applyAndPersistMalvyrHudMode(int mode) {
        int safe = Math.max(0, Math.min(2, mode));
        try { SkyrimSDLActivity.nativeSetLiveHudMode(safe); } catch (Throwable ignored) {}
        activity.getSharedPreferences(PREFS_LAUNCHER, Context.MODE_PRIVATE).edit().putInt("malvyr_hud_mode", safe).apply();
        if (gameRoot.isEmpty()) return;
        File conf = new File(gameRoot, "SKYRECOM/Recomp/malvyr9.conf");
        if (!conf.exists() || !conf.isFile()) return;
        try {
            byte[] bytes = new byte[(int) Math.min(conf.length(), 128 * 1024)];
            try (FileInputStream fis = new FileInputStream(conf)) {
                int n = fis.read(bytes);
                if (n < 0) n = 0;
                String text = new String(bytes, 0, n, StandardCharsets.UTF_8);
                StringBuilder out = new StringBuilder();
                for (String line : text.split("\n")) {
                    String t = line.trim();
                    if (t.startsWith("malvyr.hud")) continue;
                    out.append(line).append('\n');
                }
                out.append("malvyr.hud = ").append(safe).append('\n');
                try (FileOutputStream fos = new FileOutputStream(conf)) {
                    fos.write(out.toString().getBytes(StandardCharsets.UTF_8));
                }
            }
        } catch (Throwable ignored) {}
    }

    private void syncPostFxToMalvyrConf(int sharpenPct, String colorKey, String sharpenModeKey) {
        if (gameRoot.isEmpty()) return;
        File conf = new File(gameRoot, "SKYRECOM/Recomp/malvyr9.conf");
        if (!conf.exists() || !conf.isFile()) return;
        try {
            byte[] bytes = new byte[(int) Math.min(conf.length(), 128 * 1024)];
            try (FileInputStream fis = new FileInputStream(conf)) {
                int n = fis.read(bytes);
                if (n < 0) n = 0;
                String text = new String(bytes, 0, n, StandardCharsets.UTF_8);
                StringBuilder out = new StringBuilder();
                for (String line : text.split("\n")) {
                    String t = line.trim();
                    if (t.startsWith("malvyr.postSharpen") || t.startsWith("malvyr.postColorProfile")) continue;
                    out.append(line).append('\n');
                }
                out.append("malvyr.postSharpen = ").append(sharpenPct).append('\n');
                out.append("malvyr.postSharpenMode = ").append(sharpenModeKey != null ? sharpenModeKey : "classic").append('\n');
                if (colorKey != null) {
                    out.append("malvyr.postColorProfile = ").append(colorKey).append('\n');
                }
                try (FileOutputStream fos = new FileOutputStream(conf)) {
                    fos.write(out.toString().getBytes(StandardCharsets.UTF_8));
                }
            }
        } catch (Throwable ignored) {}
    }

    private void renderTabImagem() {
        final int[] curUpscaler    = { getSavedUpscalerModeIdx() };
        final int[] curSharpen     = { getSavedSharpenPct() };
        final int[] curColor       = { getSavedColorProfileIdx() };
        final int[] curSharpenMode = { getSavedSharpenModeIdx() };

        /* 0. Super Resolução (MSR) — 1st item on Imagem tab, live zero-crash FP16 toggle! */
        addSectionTitle("Super Resolução (MSR)");
        LinearLayout msrRow = new LinearLayout(activity);
        msrRow.setOrientation(LinearLayout.HORIZONTAL);
        final Button[] msrBtns = new Button[POST_UPSCALER_LABELS.length];
        final Runnable[] refreshInterlocksHolder = { null };
        Runnable refreshMsrBtns = () -> {
            for (int i = 0; i < msrBtns.length; i++) {
                styleChoiceChip(msrBtns[i], i == curUpscaler[0]);
            }
            if (refreshInterlocksHolder[0] != null) refreshInterlocksHolder[0].run();
        };
        for (int i = 0; i < POST_UPSCALER_LABELS.length; i++) {
            final int uIdx = i;
            Button ub = new Button(activity);
            ub.setText(tr(POST_UPSCALER_LABELS[i]));
            ub.setAllCaps(false);
            ub.setTextSize(11f);
            ub.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
            ub.setMinimumWidth(0);
            ub.setMinimumHeight(dp(30));
            ub.setPadding(dp(4), dp(2), dp(4), dp(2));
            ub.setOnClickListener(v -> {
                curUpscaler[0] = uIdx;
                applyAndPersistUpscaler(uIdx);
                refreshMsrBtns.run();
            });
            msrBtns[i] = ub;
            LinearLayout.LayoutParams ulp = new LinearLayout.LayoutParams(0, dp(32), 1f);
            if (i > 0) ulp.leftMargin = dp(6);
            msrRow.addView(ub, ulp);
        }
        LinearLayout.LayoutParams msrRowLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        msrRowLp.bottomMargin = dp(4);
        tabBody.addView(msrRow, msrRowLp);

        TextView msrNote = new TextView(activity);
        msrNote.setText(tr("Upscaling FP16 em 1 passada para bordas e legendas mais nítidas em resoluções menores."));
        msrNote.setTextColor(0xFF94A3B8);
        msrNote.setTextSize(10f);
        LinearLayout.LayoutParams msrNoteLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        msrNoteLp.bottomMargin = dp(10);
        tabBody.addView(msrNote, msrNoteLp);
        addDivider();

        /* 1. Color Boost (4 profiles — real-time Vulkan blit) */
        addSectionTitle("Color Boost (Perfil de Cores)");
        LinearLayout row1 = new LinearLayout(activity);
        row1.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout row2 = new LinearLayout(activity);
        row2.setOrientation(LinearLayout.HORIZONTAL);
        final Button[] colBtns = new Button[POST_COLOR_LABELS.length];

        Runnable refreshColBtns = () -> {
            for (int i = 0; i < colBtns.length; i++) {
                styleChoiceChip(colBtns[i], i == curColor[0]);
            }
        };

        for (int i = 0; i < POST_COLOR_LABELS.length; i++) {
            final int idx = i;
            Button b = new Button(activity);
            b.setText(tr(POST_COLOR_LABELS[i]));
            b.setAllCaps(false);
            b.setTextSize(11f);
            b.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
            b.setMinimumWidth(0);
            b.setMinimumHeight(dp(30));
            b.setPadding(dp(6), dp(2), dp(6), dp(2));
            b.setOnClickListener(v -> {
                curColor[0] = idx;
                refreshColBtns.run();
                applyAndPersistPostFx(curSharpen[0], curColor[0], curSharpenMode[0]);
            });
            colBtns[i] = b;
            LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(0, dp(32), 1f);
            if (i % 2 == 1) blp.leftMargin = dp(6);
            if (i < 2) row1.addView(b, blp);
            else       row2.addView(b, blp);
        }
        LinearLayout.LayoutParams r1lp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        r1lp.bottomMargin = dp(6);
        tabBody.addView(row1, r1lp);
        LinearLayout.LayoutParams r2lp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        r2lp.bottomMargin = dp(12);
        tabBody.addView(row2, r2lp);
        refreshColBtns.run();

        /* 2. Boost de Nitidez (0%, 15%, 25%, 40%, 75%, 100% — real-time Vulkan blit; also controls MSR sharpness) */
        int shIdx = 0;
        for (int i = 0; i < POST_SHARPEN_VALUES.length; i++) {
            if (POST_SHARPEN_VALUES[i] == curSharpen[0]) shIdx = i;
        }
        TextView shValTv = addSliderRow("Nitidez (Sharpening)", POST_SHARPEN_VALUES.length - 1, shIdx,
            p -> POST_SHARPEN_VALUES[p] == 0 ? tr("Desligado (0%)") : (POST_SHARPEN_VALUES[p] + "%"),
            p -> {
                curSharpen[0] = POST_SHARPEN_VALUES[p];
                applyAndPersistPostFx(curSharpen[0], curColor[0], curSharpenMode[0]);
            });
        shValTv.setText(POST_SHARPEN_VALUES[shIdx] == 0 ? tr("Desligado (0%)") : (POST_SHARPEN_VALUES[shIdx] + "%"));

        /* 2b. Tipo de Nitidez (Normal vs Adaptativo — disabled when MSR is active) */
        addSectionTitle("Tipo de Nitidez");
        LinearLayout modeRow = new LinearLayout(activity);
        modeRow.setOrientation(LinearLayout.HORIZONTAL);
        final Button[] modeBtns = new Button[POST_SHARPEN_MODE_LABELS.length];
        final TextView modeLockNote = new TextView(activity);
        modeLockNote.setText(tr("Desativado com MSR ativo"));
        modeLockNote.setTextColor(0xFFF59E0B);
        modeLockNote.setTextSize(10f);

        Runnable refreshModeBtns = () -> {
            boolean locked = (curUpscaler[0] != 0);
            for (int i = 0; i < modeBtns.length; i++) {
                styleChoiceChip(modeBtns[i], !locked && i == curSharpenMode[0]);
                modeBtns[i].setEnabled(!locked);
                modeBtns[i].setClickable(!locked);
                modeBtns[i].setFocusable(!locked);
                modeBtns[i].setAlpha(locked ? 0.36f : 1.0f);
            }
            modeLockNote.setVisibility(locked ? View.VISIBLE : View.GONE);
        };
        for (int i = 0; i < POST_SHARPEN_MODE_LABELS.length; i++) {
            final int mIdx = i;
            Button mb = new Button(activity);
            mb.setText(tr(POST_SHARPEN_MODE_LABELS[i]));
            mb.setAllCaps(false);
            mb.setTextSize(11f);
            mb.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
            mb.setMinimumWidth(0);
            mb.setMinimumHeight(dp(30));
            mb.setPadding(dp(6), dp(2), dp(6), dp(2));
            mb.setOnClickListener(v -> {
                if (curUpscaler[0] != 0) return;
                curSharpenMode[0] = mIdx;
                refreshModeBtns.run();
                applyAndPersistPostFx(curSharpen[0], curColor[0], curSharpenMode[0]);
            });
            modeBtns[i] = mb;
            LinearLayout.LayoutParams mlp = new LinearLayout.LayoutParams(0, dp(32), 1f);
            if (i == 1) mlp.leftMargin = dp(6);
            modeRow.addView(mb, mlp);
        }
        LinearLayout.LayoutParams mrlp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        mrlp.bottomMargin = dp(4);
        tabBody.addView(modeRow, mrlp);
        LinearLayout.LayoutParams mlnLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        mlnLp.bottomMargin = dp(8);
        tabBody.addView(modeLockNote, mlnLp);

        /* 3. Anti-Aliasing (Mutually exclusive: Desligado / FXAA / SMAA Baixo / SMAA Médio; SMAA locked off when MSR is active) */
        addDivider();
        addSectionTitle("Anti-Aliasing");
        boolean fxaaNow = false;
        try { fxaaNow = SkyrimSDLActivity.nativeGetLiveFxaa(); } catch (Throwable ignored) {}
        int smaaNowLv = (curUpscaler[0] == 0) ? getSavedSmaaLevel() : 0;
        final int[] curAa = { (smaaNowLv == 2) ? 3 : (smaaNowLv == 1 ? 2 : (fxaaNow ? 1 : 0)) };
        String[] aaLabels = { "Desligado", "FXAA", "SMAA Baixo", "SMAA Médio" };
        final Button[] aaBtns = new Button[4];
        final TextView aaNote = new TextView(activity);
        aaNote.setTextColor(0xFF94A3B8);
        aaNote.setTextSize(10f);

        Runnable refreshAaBtns = () -> {
            boolean msrOn = (curUpscaler[0] != 0);
            if (msrOn && curAa[0] >= 2) curAa[0] = 0;
            for (int i = 0; i < 4; i++) {
                boolean smaaLocked = (msrOn && i >= 2);
                styleChoiceChip(aaBtns[i], !smaaLocked && i == curAa[0]);
                aaBtns[i].setEnabled(!smaaLocked);
                aaBtns[i].setClickable(!smaaLocked);
                aaBtns[i].setFocusable(!smaaLocked);
                aaBtns[i].setAlpha(smaaLocked ? 0.36f : 1.0f);
            }
            aaNote.setText(tr(msrOn
                ? "SMAA desativado com MSR ativo (FXAA continua disponível)."
                : "Escolha apenas um modo por vez: FXAA (nativo), SMAA Baixo (ultraleve) ou SMAA Médio (maior suavização de bordas e diagonais)."));
            aaNote.setTextColor(msrOn ? 0xFFF59E0B : 0xFF94A3B8);
        };
        for (int rowIdx = 0; rowIdx < 2; rowIdx++) {
            LinearLayout aaRow = new LinearLayout(activity);
            aaRow.setOrientation(LinearLayout.HORIZONTAL);
            for (int colIdx = 0; colIdx < 2; colIdx++) {
                final int aaIdx = rowIdx * 2 + colIdx;
                Button ab = new Button(activity);
                ab.setText(tr(aaLabels[aaIdx]));
                ab.setAllCaps(false);
                ab.setTextSize(11f);
                ab.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
                ab.setMinimumWidth(0);
                ab.setMinimumHeight(dp(30));
                ab.setPadding(dp(6), dp(2), dp(6), dp(2));
                ab.setOnClickListener(v -> {
                    if (curUpscaler[0] != 0 && aaIdx >= 2) return;
                    curAa[0] = aaIdx;
                    refreshAaBtns.run();
                    boolean wantFxaa = (aaIdx == 1);
                    int wantSmaaLv = (aaIdx == 3) ? 2 : (aaIdx == 2 ? 1 : 0);
                    applyAndPersistSmaa(wantSmaaLv);
                    try { SkyrimSDLActivity.nativeSetLiveFxaa(gameRoot, wantFxaa); } catch (Throwable ignored) {}
                });
                aaBtns[aaIdx] = ab;
                LinearLayout.LayoutParams alp = new LinearLayout.LayoutParams(0, dp(32), 1f);
                if (colIdx > 0) alp.leftMargin = dp(6);
                aaRow.addView(ab, alp);
            }
            LinearLayout.LayoutParams aarlp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            aarlp.bottomMargin = dp(6);
            tabBody.addView(aaRow, aarlp);
        }
        tabBody.addView(aaNote);

        refreshInterlocksHolder[0] = () -> {
            refreshModeBtns.run();
            refreshAaBtns.run();
        };
        refreshMsrBtns.run();

        /* 4. Limite de FPS ao vivo (30 / 45 / 60 FPS + Havok fMaxTime sync — zero stutter, synced with Launcher!) */
        addDivider();
        addSectionTitle("Limite de FPS");
        int liveFps = 60;
        try { liveFps = SkyrimSDLActivity.nativeGetLiveFpsLimit(); } catch (Throwable ignored) {}
        final int[] fpsChoices = { 30, 45, 60 };
        final int[] curFps = { (liveFps == 30 || liveFps == 45) ? liveFps : 60 };
        LinearLayout fpsRow = new LinearLayout(activity);
        fpsRow.setOrientation(LinearLayout.HORIZONTAL);
        final Button[] fpsBtns = new Button[3];
        Runnable refreshFpsBtns = () -> {
            for (int i = 0; i < 3; i++) styleChoiceChip(fpsBtns[i], fpsChoices[i] == curFps[0]);
        };
        for (int i = 0; i < 3; i++) {
            final int targetFps = fpsChoices[i];
            Button fb = new Button(activity);
            fb.setText(targetFps + " FPS");
            fb.setAllCaps(false);
            fb.setTextSize(11f);
            fb.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
            fb.setMinimumWidth(0);
            fb.setMinimumHeight(dp(30));
            fb.setPadding(dp(6), dp(2), dp(6), dp(2));
            fb.setOnClickListener(v -> {
                curFps[0] = targetFps;
                refreshFpsBtns.run();
                try { SkyrimSDLActivity.nativeSetLiveFpsLimit(gameRoot, targetFps); } catch (Throwable ignored) {}
                if (activity instanceof SkyrimSDLActivity) {
                    ((SkyrimSDLActivity) activity).applyDisplayRefreshRateLive(targetFps);
                }
            });
            fpsBtns[i] = fb;
            LinearLayout.LayoutParams flp = new LinearLayout.LayoutParams(0, dp(32), 1f);
            if (i > 0) flp.leftMargin = dp(6);
            fpsRow.addView(fb, flp);
        }
        LinearLayout.LayoutParams frlp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        frlp.bottomMargin = dp(6);
        tabBody.addView(fpsRow, frlp);
        refreshFpsBtns.run();

        TextView fpsNote = new TextView(activity);
        fpsNote.setText(tr("Aplica na hora com física Havok sincronizada e salva no Launcher."));
        fpsNote.setTextColor(0xFF94A3B8);
        fpsNote.setTextSize(10f);
        tabBody.addView(fpsNote);
    }

    /* =========================================================================
     * TAB 3: MÉTRICAS (Overlay FPS / GPU / CPU / RAM / Temp — 100% synced with Launcher!)
     * ========================================================================= */
    private void renderTabMetricas() {
        final SharedPreferences sp = activity.getSharedPreferences(DeviceTelemetryMonitor.PREFS_NAME, Context.MODE_PRIVATE);
        final Runnable notifyLive = () -> {
            if (activity instanceof SkyrimSDLActivity) {
                ((SkyrimSDLActivity) activity).refreshTelemetryOverlayLive();
            }
        };

        addSectionTitle("Sobreposição de Métricas");
        boolean enabled = DeviceTelemetryMonitor.isEnabled(activity);
        addCheckRow("Exibir Sobreposição na Tela",
            "Sincronizado diretamente com as opções do Launcher",
            enabled, checked -> {
                sp.edit().putBoolean(DeviceTelemetryMonitor.KEY_ENABLED, checked).apply();
                notifyLive.run();
                renderActiveTab();
            });

        if (!enabled) return;

        addDivider();
        addSectionTitle("Tamanho do Texto");
        final int[] curSz = { DeviceTelemetryMonitor.getSizeIndex(activity) };
        LinearLayout szRow = new LinearLayout(activity);
        szRow.setOrientation(LinearLayout.HORIZONTAL);
        final Button[] szBtns = new Button[DeviceTelemetryMonitor.SIZE_LABELS.length];
        Runnable refreshSz = () -> {
            for (int i = 0; i < szBtns.length; i++) styleChoiceChip(szBtns[i], i == curSz[0]);
        };
        for (int i = 0; i < szBtns.length; i++) {
            final int idx = i;
            Button b = new Button(activity);
            b.setText(tr(DeviceTelemetryMonitor.SIZE_LABELS[i]));
            b.setAllCaps(false);
            b.setTextSize(10.5f);
            b.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
            b.setMinimumWidth(0);
            b.setMinimumHeight(dp(29));
            b.setPadding(dp(4), dp(2), dp(4), dp(2));
            b.setOnClickListener(v -> {
                curSz[0] = idx;
                refreshSz.run();
                sp.edit().putInt(DeviceTelemetryMonitor.KEY_SIZE_IDX, idx).apply();
                notifyLive.run();
            });
            szBtns[i] = b;
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, dp(29), 1f);
            if (i > 0) lp.leftMargin = dp(4);
            szRow.addView(b, lp);
        }
        tabBody.addView(szRow);
        refreshSz.run();

        addDivider();
        addSectionTitle("Métricas Visíveis");
        addMetricToggleWithColor(sp, "FPS", DeviceTelemetryMonitor.KEY_SHOW_FPS, true,
            DeviceTelemetryMonitor.KEY_COLOR_FPS, 1, notifyLive);
        addMetricToggleWithColor(sp, "GPU %", DeviceTelemetryMonitor.KEY_SHOW_GPU, false,
            DeviceTelemetryMonitor.KEY_COLOR_GPU, 2, notifyLive);
        addMetricToggleWithColor(sp, "CPU %", DeviceTelemetryMonitor.KEY_SHOW_CPU, false,
            DeviceTelemetryMonitor.KEY_COLOR_CPU, 1, notifyLive);
        addMetricToggleWithColor(sp, "RAM", DeviceTelemetryMonitor.KEY_SHOW_RAM, true,
            DeviceTelemetryMonitor.KEY_COLOR_RAM, 2, notifyLive);
        addMetricToggleWithColor(sp, "Temperatura (°C)", DeviceTelemetryMonitor.KEY_SHOW_BAT, false,
            DeviceTelemetryMonitor.KEY_COLOR_BAT, 0, notifyLive);
    }

    private void addMetricToggleWithColor(final SharedPreferences sp, String label,
                                          final String showKey, boolean defShow,
                                          final String colorKey, int defColor,
                                          final Runnable onChanged) {
        LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(0, dp(3), 0, dp(3));

        CheckBox cb = new CheckBox(activity);
        cb.setText(tr(label));
        cb.setTextColor(0xFFE2E8F0);
        cb.setTextSize(11.5f);
        cb.setButtonTintList(ColorStateList.valueOf(0xFF38BDF8));
        cb.setChecked(DeviceTelemetryMonitor.isMetricShown(activity, showKey, defShow));
        cb.setOnCheckedChangeListener((b, ch) -> {
            sp.edit().putBoolean(showKey, ch).apply();
            onChanged.run();
        });
        row.addView(cb, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final int[] curCol = { DeviceTelemetryMonitor.getColorIndex(activity, colorKey, defColor) };
        Button colBtn = new Button(activity);
        colBtn.setText(tr(DeviceTelemetryMonitor.COLOR_LABELS[curCol[0]]));
        colBtn.setAllCaps(false);
        colBtn.setTextSize(9.5f);
        colBtn.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        colBtn.setMinimumWidth(0);
        colBtn.setMinimumHeight(dp(26));
        colBtn.setPadding(dp(8), dp(2), dp(8), dp(2));
        styleChoiceChip(colBtn, false);
        colBtn.setTextColor(DeviceTelemetryMonitor.COLOR_VALUES[curCol[0]]);
        colBtn.setOnClickListener(v -> {
            curCol[0] = (curCol[0] + 1) % DeviceTelemetryMonitor.COLOR_LABELS.length;
            sp.edit().putInt(colorKey, curCol[0]).apply();
            colBtn.setText(tr(DeviceTelemetryMonitor.COLOR_LABELS[curCol[0]]));
            colBtn.setTextColor(DeviceTelemetryMonitor.COLOR_VALUES[curCol[0]]);
            onChanged.run();
        });
        row.addView(colBtn, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, dp(26)));
        tabBody.addView(row);
    }

    /* =========================================================================
     * TAB 4: CONTROLE (Live Translucent Customizer + Touch Camera + Gamepad + Button Icons)
     * ========================================================================= */
    private void renderTabControle() {
        /* 1. Live In-Game Translucent Control Customizer (game stays visible behind controls!) */
        Button btnCustomize = new Button(activity);
        btnCustomize.setText("✦ " + tr("Personalizar Controles (Na Tela)"));
        btnCustomize.setAllCaps(false);
        btnCustomize.setTextSize(11.5f);
        btnCustomize.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        btnCustomize.setTextColor(0xFFFFFFFF);
        GradientDrawable cBg = new GradientDrawable();
        cBg.setCornerRadius(dp(8));
        cBg.setColor(0xFF0284C7);
        cBg.setStroke(dp(1f), 0xFF7DD3FC);
        btnCustomize.setBackground(cBg);
        btnCustomize.setPadding(dp(10), dp(7), dp(10), dp(7));
        btnCustomize.setOnClickListener(v -> {
            closeDrawer();
            int curProf = (vpadView != null) ? vpadView.getActiveProfile() : VirtualGamepadView.PROFILE_GAMEPLAY;
            if (vpadView != null) {
                vpadView.clearInput();
                vpadView.setVisibility(View.INVISIBLE);
            }
            new ControlCustomizerDialog(activity, gameRoot, true, curProf, () -> {
                if (vpadView != null) {
                    vpadView.bindGameRoot(gameRoot);
                    vpadView.loadProfilesFromDiskOrPrefs(gameRoot);
                }
            }, () -> {
                if (vpadView != null) {
                    vpadView.setVisibility(View.VISIBLE);
                    vpadView.invalidate();
                }
            }).show();
        });
        LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        clp.bottomMargin = dp(8);
        tabBody.addView(btnCustomize, clp);

        addDivider();
        addSectionTitle("Câmera na Tela");

        boolean touchCamOn = (vpadView != null) ? vpadView.rightStickTouchCamera : VirtualGamepadView.isScreenCamEnabledPref(activity);
        boolean touchNative = (vpadView != null) ? vpadView.screenCamNative : VirtualGamepadView.isScreenCamNativePref(activity);
        float touchSens = touchNative
            ? ((vpadView != null) ? vpadView.screenCamNativeSens : VirtualGamepadView.getScreenCamNativeSensPref(activity))
            : ((vpadView != null) ? vpadView.screenCamSensitivity : VirtualGamepadView.getScreenCamSensitivityPref(activity));
        boolean touchPrec = (vpadView != null) ? vpadView.screenCamPrecision : VirtualGamepadView.isScreenCamPrecisionPref(activity);

        addCheckRow("Câmera na Tela",
            "Arraste o dedo na tela para mover a mira (independente do analógico direito)",
            touchCamOn, checked -> {
                if (vpadView != null) vpadView.setTouchMouseCamEnabledLive(checked);
                else VirtualGamepadView.setScreenCamEnabledPref(activity, checked);
                renderActiveTab();
            });

        if (touchCamOn) {
            TextView modeLbl = new TextView(activity);
            modeLbl.setText(tr("Modo da Câmera na Tela"));
            modeLbl.setTextSize(12.5f);
            modeLbl.setTextColor(0xFFE2E8F0);
            modeLbl.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
            LinearLayout.LayoutParams mlp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            mlp.topMargin = dp(4);
            mlp.bottomMargin = dp(4);
            tabBody.addView(modeLbl, mlp);

            LinearLayout modeRow = new LinearLayout(activity);
            modeRow.setOrientation(LinearLayout.HORIZONTAL);
            String[] modeLabels = new String[]{ "Touch Nativo", "Mouse" };
            for (int mi = 0; mi < 2; mi++) {
                final boolean isNat = (mi == 0);
                boolean active = (isNat == touchNative);
                Button mb = new Button(activity);
                mb.setText(tr(modeLabels[mi]));
                mb.setAllCaps(false);
                mb.setTextSize(12f);
                mb.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
                mb.setTextColor(active ? 0xFF04131E : 0xFFE2E8F0);
                mb.setMinHeight(dp(34));
                mb.setMinimumHeight(dp(34));
                mb.setPadding(dp(8), dp(4), dp(8), dp(4));
                GradientDrawable bg = new GradientDrawable();
                bg.setColor(active ? 0xFF38BDF8 : 0xFF1A2535);
                bg.setStroke(dp(1), active ? 0xFF7DD3FC : 0xFF334155);
                bg.setCornerRadius(dp(8));
                mb.setBackground(bg);
                mb.setOnClickListener(v -> {
                    if (vpadView != null) vpadView.setTouchCamNativeLive(isNat);
                    else VirtualGamepadView.setScreenCamNativePref(activity, isNat);
                    renderActiveTab();
                });
                LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
                if (mi > 0) blp.leftMargin = dp(6);
                modeRow.addView(mb, blp);
            }
            LinearLayout.LayoutParams mrlp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            mrlp.bottomMargin = dp(6);
            tabBody.addView(modeRow, mrlp);

            /* New shorter sensitivity bar: 0.05x .. 0.80x (75 steps of 0.01x -> default 0.35x = step 30 = 40%) */
            int sensProg = Math.max(0, Math.min(75, Math.round((touchSens - VirtualGamepadView.CAM_SENS_MIN) / 0.01f)));
            addSliderRow("Sensibilidade da Mira", 75, sensProg,
                p -> {
                    int pct = Math.round((p / 75.0f) * 100f);
                    float s = VirtualGamepadView.CAM_SENS_MIN + p * 0.01f;
                    return String.format(Locale.US, "%d%% (%.2fx)", pct, s);
                },
                p -> {
                    float s = VirtualGamepadView.CAM_SENS_MIN + p * 0.01f;
                    if (touchNative) {
                        if (vpadView != null) vpadView.setTouchCamNativeSensLive(s);
                        else VirtualGamepadView.setScreenCamNativeSensPref(activity, s);
                    } else {
                        if (vpadView != null) vpadView.setTouchMouseCamSensLive(s);
                        else VirtualGamepadView.setScreenCamSensitivityPref(activity, s);
                    }
                });

            if (!touchNative) {
                addCheckRow("Aprimorar Precisão",
                    "Suaviza micro-movimentos da mira na tela mantendo giros rápidos instantâneos",
                    touchPrec, checked -> {
                        if (vpadView != null) vpadView.setTouchMouseCamPrecisionLive(checked);
                        else VirtualGamepadView.setScreenCamPrecisionPref(activity, checked);
                    });
            }
        }

        boolean lowLat = (vpadView != null) ? vpadView.lowLatencyInput : VirtualGamepadView.isLowLatencyInputPref(activity);
        addCheckRow("Baixa Latência (Toque e Controle)",
            "Processa toques e controles físicos sem buffer de VSync para resposta mais rápida",
            lowLat, checked -> {
                if (activity instanceof SkyrimSDLActivity) {
                    ((SkyrimSDLActivity) activity).applyLowLatencyInputLive(checked);
                } else if (vpadView != null) {
                    vpadView.setLowLatencyInputLive(checked);
                } else {
                    VirtualGamepadView.setLowLatencyInputPref(activity, checked);
                }
            });

        addDivider();
        addSectionTitle("Gamepad Virtual");

        if (vpadView != null) {
            addCheckRow("Gamepad Virtual Ativo", null, vpadView.virtualEnabled, checked -> {
                vpadView.setVirtualEnabledLive(checked);
                try { MainActivity.nativeSaveGamepadConfig(gameRoot, vpadView.serialize()); } catch (Throwable ignored) {}
            });
            addCheckRow("Ocultar ao Detectar Controle Físico", null, vpadView.autoHideOnPhysical, checked -> {
                vpadView.setAutoHideOnPhysicalLive(checked);
                try { MainActivity.nativeSaveGamepadConfig(gameRoot, vpadView.serialize()); } catch (Throwable ignored) {}
            });
            addCheckRow("Sempre Exibir Botão Virtual Console", null, vpadView.alwaysShowConsole, checked -> {
                vpadView.setAlwaysShowConsoleLive(checked);
            });
        }

        addDivider();
        addSectionTitle("Controle Físico (Motor XInput)");
        PhysicalControllerManager.NativeSlotInfo primaryPad =
            PhysicalControllerManager.getInstance().getPrimaryNativeController();
        LinearLayout physRow = new LinearLayout(activity);
        physRow.setOrientation(LinearLayout.HORIZONTAL);
        physRow.setGravity(Gravity.CENTER_VERTICAL);
        TextView physTv = new TextView(activity);
        if (primaryPad != null) {
            physTv.setText("★ " + primaryPad.name + " [XInput 0]");
            physTv.setTextColor(0xFF4ADE80);
        } else {
            physTv.setText(tr("Nenhum controle físico ativo"));
            physTv.setTextColor(0xFF94A3B8);
        }
        physTv.setTextSize(11f);
        physTv.setSingleLine(true);
        physTv.setEllipsize(android.text.TextUtils.TruncateAt.END);
        physRow.addView(physTv, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        Button resyncBtn = new Button(activity);
        resyncBtn.setText(tr("↻ Sincronizar"));
        resyncBtn.setAllCaps(false);
        resyncBtn.setTextSize(10.5f);
        resyncBtn.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        resyncBtn.setMinimumWidth(0);
        resyncBtn.setMinimumHeight(dp(28));
        resyncBtn.setPadding(dp(8), dp(2), dp(8), dp(2));
        styleChoiceChip(resyncBtn, false);
        resyncBtn.setOnClickListener(v -> {
            PhysicalControllerManager.getInstance().syncNow(activity);
            if (vpadView != null) vpadView.refreshPhysicalVisibilityNow();
            renderActiveTab();
        });
        LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(28));
        rlp.leftMargin = dp(6);
        physRow.addView(resyncBtn, rlp);
        tabBody.addView(physRow);
    }

    /* =========================================================================
     * UI Helpers
     * ========================================================================= */
    private interface IntFmt { String fmt(int p); }
    private interface IntCb  { void onChange(int p); }
    private interface BoolCb { void onChange(boolean checked); }

    private void addSectionTitle(String text) {
        TextView tv = new TextView(activity);
        tv.setText(tr(text).toUpperCase(Locale.getDefault()));
        tv.setTextColor(0xFF7DD3FC);
        tv.setTextSize(10.5f);
        tv.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(4);
        lp.bottomMargin = dp(6);
        tabBody.addView(tv, lp);
    }

    private void addDivider() {
        View d = new View(activity);
        d.setBackgroundColor(0x22FFFFFF);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(1));
        lp.topMargin = dp(8);
        lp.bottomMargin = dp(8);
        tabBody.addView(d, lp);
    }

    private Button makeActionButton(String text, boolean primary) {
        Button b = new Button(activity);
        b.setText(tr(text));
        b.setAllCaps(false);
        b.setTextSize(13f);
        b.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        GradientDrawable bg = new GradientDrawable();
        bg.setCornerRadius(dp(8));
        if (primary) {
            bg.setColor(0x3638BDF8);
            bg.setStroke(dp(1.2f), 0xFF38BDF8);
            b.setTextColor(0xFFE0F2FE);
        } else {
            bg.setColor(0x18FFFFFF);
            bg.setStroke(dp(1f), 0x44FFFFFF);
            b.setTextColor(0xFFE2E8F0);
        }
        b.setBackground(bg);
        return b;
    }

    private void styleChoiceChip(Button b, boolean active) {
        GradientDrawable bg = new GradientDrawable();
        bg.setCornerRadius(dp(6));
        bg.setColor(active ? 0x2E38BDF8 : 0x0EFFFFFF);
        bg.setStroke(dp(1f), active ? 0xFF38BDF8 : 0x2AFFFFFF);
        b.setBackground(bg);
        b.setTextColor(active ? 0xFFFFFFFF : 0xFF94A3B8);
    }

    private void addCheckRow(String title, String subtitle, boolean initial, BoolCb cb) {
        LinearLayout box = new LinearLayout(activity);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(0, dp(2), 0, dp(6));

        CheckBox chk = new CheckBox(activity);
        chk.setText(tr(title));
        chk.setTextColor(0xFFF1F5F9);
        chk.setTextSize(12f);
        chk.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        chk.setButtonTintList(ColorStateList.valueOf(0xFF38BDF8));
        chk.setChecked(initial);
        chk.setOnCheckedChangeListener((buttonView, isChecked) -> cb.onChange(isChecked));
        box.addView(chk);

        if (subtitle != null && !subtitle.isEmpty()) {
            TextView sub = new TextView(activity);
            sub.setText(tr(subtitle));
            sub.setTextColor(0xFF94A3B8);
            sub.setTextSize(10f);
            sub.setPadding(dp(28), 0, 0, 0);
            box.addView(sub);
        }
        tabBody.addView(box);
    }

    private TextView addSliderRow(String title, int max, int initProg, IntFmt fmt, IntCb cb) {
        LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        TextView t = new TextView(activity);
        t.setText(tr(title));
        t.setTextColor(0xFFCBD5E1);
        t.setTextSize(11f);
        t.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        row.addView(t, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        TextView v = new TextView(activity);
        v.setText(fmt.fmt(initProg));
        v.setTextColor(0xFF7DD3FC);
        v.setTextSize(11f);
        v.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        row.addView(v);
        tabBody.addView(row);

        SeekBar sb = new SeekBar(activity);
        sb.setMax(max);
        sb.setProgress(initProg);
        sb.setProgressTintList(ColorStateList.valueOf(0xFF38BDF8));
        sb.setThumbTintList(ColorStateList.valueOf(0xFF38BDF8));
        sb.setProgressBackgroundTintList(ColorStateList.valueOf(0x4494A3B8));
        sb.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar seekBar, int p, boolean fromUser) {
                if (!fromUser) return;
                v.setText(fmt.fmt(p));
                cb.onChange(p);
            }
            @Override public void onStartTrackingTouch(SeekBar seekBar) {}
            @Override public void onStopTrackingTouch(SeekBar seekBar) {}
        });
        LinearLayout.LayoutParams slp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        slp.bottomMargin = dp(8);
        tabBody.addView(sb, slp);
        return v;
    }

    private String tr(String s) {
        return LauncherI18n.t(activity, s);
    }

    private int dp(float v) {
        return LauncherTheme.dp(activity, v);
    }
}

