package com.skyrecom.le;

import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.content.res.ColorStateList;
import android.graphics.Bitmap;
import android.graphics.RenderEffect;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.media.MediaScannerConnection;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.provider.MediaStore;
import android.text.InputType;
import android.view.Display;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.PixelCopy;
import android.view.PointerIcon;
import android.view.Surface;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputMethodManager;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;
import android.widget.Toast;
import java.io.File;
import java.io.FileOutputStream;
import java.io.OutputStream;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;
import org.libsdl.app.HIDDeviceManager;
import org.libsdl.app.SDLActivity;

public class SkyrimSDLActivity extends SDLActivity {
    public static native boolean nativeIsTextInputActive();
    public static native void nativeInjectUnicodeChar(int codepoint);
    public static native void nativeInjectKeyTap(int dikScancode);
    public static native int nativeGetDirectLoadState();
    public static native int[] nativeGetShaderCacheProgress();
    public static native void nativeAndroidGamepadConnect(int devId, String name, int vid, int pid, boolean isPs, boolean isNin);
    public static native void nativeAndroidGamepadDisconnect(int devId);
    public static native void nativeAndroidGamepadButton(int devId, int logicalSlot, boolean pressed);
    public static native void nativeAndroidGamepadAxis(int devId, int axis, int rawVal);
    public static native void nativeAndroidGamepadAxesBatch(int devId, int lx, int ly, int rx, int ry, int lt, int rt, int trigMask);
    public static native void nativeSetSkyUiActive(boolean active);
    public static native void nativeQuickSave();
    public static native void nativeQuickLoad();
    public static native void nativeSetLivePostFx(int sharpenPct, int colorProfile);
    public static native void nativeSetLiveSharpenMode(int mode);
    public static native void nativeSetLiveSmaa(int level);
    public static native void nativeSetLiveUpscalerMode(int mode);
    public static native void nativeSetLiveHudMode(int mode);
    public static native boolean nativeSetLiveFxaa(String gameRoot, boolean enabled);
    public static native boolean nativeGetLiveFxaa();
    public static native boolean nativeSetLiveFpsLimit(String gameRoot, int fps);
    public static native int nativeGetLiveFpsLimit();
    public static native void nativeSetLargeFonts(boolean enabled);
    public static native void nativeOnSurfacePaused();
    public static native void nativeOnSurfaceReady(android.view.Surface surface);
    public static native void nativeOnTrimMemory(int level);
    public static native void nativeSetLiveButtonIconMode(int mode);

    private static final int DIK_ESCAPE = 0x01;
    private static final int DIK_BACK   = 0x0E;
    private static final int DIK_TAB    = 0x0F;
    private static final int DIK_RETURN = 0x1C;
    private static final int DIK_GRAVE  = 0x29;
    private static final int DIK_UP     = 0xC8;
    private static final int DIK_LEFT   = 0xCB;
    private static final int DIK_RIGHT  = 0xCD;
    private static final int DIK_DOWN   = 0xD0;
    private static final int DIK_DELETE = 0xD3;

    private VirtualGamepadView vpadView;
    private final Runnable physPadChangeListener = () -> {
        if (vpadView != null) {
            vpadView.refreshPhysicalVisibilityNow();
        }
    };
    private InGameSettingsDrawer inGameDrawer;
    private DeviceTelemetryMonitor telemetryMonitor;
    private ImeBridgeView imeBridgeView;
    private TextView imeRecallBtn;
    private final Handler imeHandler = new Handler(Looper.getMainLooper());
    private boolean lastTextInputActive = false;

    /* Optional Nordic Shader Compilation Spinner Pill (OFF by default; toggle in NA TELA tab) */
    private boolean shaderIndicatorEnabled = false;
    private LinearLayout shaderOverlay;
    private ProgressBar shaderSpinner;
    private TextView shaderLabelTv;
    private boolean shaderOverlayVisible = false;
    private boolean shaderHadActivity = false;
    private long shaderDoneSinceMs = 0L;
    private int shaderLastPct = -1;

    private final Runnable shaderProgressPollTask = new Runnable() {
        @Override public void run() {
            if (!shaderIndicatorEnabled || shaderOverlay == null) return;
            int[] p = null;
            try { p = nativeGetShaderCacheProgress(); } catch (Throwable ignored) {}
            int compiled = (p != null && p.length >= 4) ? Math.max(0, p[0]) : 0;
            int queued   = (p != null && p.length >= 4) ? Math.max(0, p[1]) : 0;
            int total    = (p != null && p.length >= 4) ? Math.max(0, p[2]) : 0;
            int busy     = (p != null && p.length >= 4) ? p[3] : 0;

            int denom = Math.max(queued, total);
            boolean active = (busy != 0 && denom > 0) || (queued > 0 && compiled < queued);
            if (active) {
                shaderHadActivity = true;
                shaderDoneSinceMs = 0L;
                int shownCompiled = Math.min(compiled, denom);
                float frac = (denom > 0) ? Math.max(0.01f, Math.min(1.0f, (float) shownCompiled / (float) denom)) : 0.01f;
                int pct = Math.min(99, Math.max(0, Math.round(frac * 100.0f)));

                /* If Direct Load fullscreen overlay is up, keep pill hidden until gameplay starts */
                boolean dlUp = (!directLoadDismissed && directLoadOverlay != null);
                if (!dlUp) {
                    if (!shaderOverlayVisible) {
                        shaderOverlayVisible = true;
                        shaderLastPct = -1;
                        if (shaderSpinner != null) shaderSpinner.setVisibility(View.VISIBLE);
                        shaderOverlay.animate().cancel();
                        shaderOverlay.setAlpha(1f);
                        shaderOverlay.setVisibility(View.VISIBLE);
                        shaderOverlay.bringToFront();
                    }
                    if (pct != shaderLastPct) {
                        shaderLastPct = pct;
                        if (shaderLabelTv != null) {
                            shaderLabelTv.setText(LauncherI18n.t(SkyrimSDLActivity.this, "Compilando shaders")
                                + " (" + pct + "%)");
                        }
                    }
                }
                imeHandler.postDelayed(this, 180);
                return;
            }

            if (shaderOverlayVisible && shaderHadActivity) {
                long now = SystemClock.uptimeMillis();
                if (shaderDoneSinceMs == 0L) {
                    shaderDoneSinceMs = now;
                    shaderLastPct = 100;
                    if (shaderSpinner != null) shaderSpinner.setVisibility(View.GONE);
                    if (shaderLabelTv != null) {
                        shaderLabelTv.setText(LauncherI18n.t(SkyrimSDLActivity.this, "Shaders prontos") + " (100%)");
                    }
                } else if (now - shaderDoneSinceMs >= 900L) {
                    shaderOverlayVisible = false;
                    shaderDoneSinceMs = 0L;
                    shaderOverlay.animate().alpha(0f).setDuration(260L).withEndAction(() -> {
                        if (!shaderOverlayVisible && shaderOverlay != null) {
                            shaderOverlay.setVisibility(View.GONE);
                        }
                    }).start();
                }
                imeHandler.postDelayed(this, 250);
                return;
            }

            imeHandler.postDelayed(this, 1500);
        }
    };

    private void attachShaderProgressPill() {
        if (mLayout == null || !shaderIndicatorEnabled) return;
        shaderOverlay = new LinearLayout(this);
        shaderOverlay.setOrientation(LinearLayout.HORIZONTAL);
        shaderOverlay.setGravity(Gravity.CENTER_VERTICAL);
        shaderOverlay.setClickable(false);
        shaderOverlay.setFocusable(false);
        int padH = LauncherTheme.dp(this, 12);
        int padV = LauncherTheme.dp(this, 6);
        shaderOverlay.setPadding(padH, padV, padH, padV);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0xD60C121B);
        bg.setStroke(LauncherTheme.dp(this, 1f), 0x7738BDF8);
        bg.setCornerRadius(LauncherTheme.dp(this, 99));
        shaderOverlay.setBackground(bg);

        shaderSpinner = new ProgressBar(this, null, android.R.attr.progressBarStyleSmall);
        shaderSpinner.setIndeterminate(true);
        shaderSpinner.setIndeterminateTintList(ColorStateList.valueOf(0xFF38BDF8));
        int spSize = LauncherTheme.dp(this, 16);
        LinearLayout.LayoutParams spLp = new LinearLayout.LayoutParams(spSize, spSize);
        spLp.rightMargin = LauncherTheme.dp(this, 8);
        shaderOverlay.addView(shaderSpinner, spLp);

        shaderLabelTv = new TextView(this);
        shaderLabelTv.setText(LauncherI18n.t(this, "Compilando shaders") + " (0%)");
        shaderLabelTv.setTextColor(0xFFE2E8F0);
        shaderLabelTv.setTextSize(11.5f);
        shaderLabelTv.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        shaderOverlay.addView(shaderLabelTv);

        shaderOverlay.setVisibility(View.GONE);
        FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.gravity = Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL;
        lp.bottomMargin = LauncherTheme.dp(this, 16);
        mLayout.addView(shaderOverlay, lp);
    }

    /* Direct Load (Option 2) fullscreen loading overlay: masks boot & MainMenu until Skyrim's Loading Menu renders */
    private FrameLayout directLoadOverlay;
    private ImageView directLoadThumbView;
    private Bitmap directLoadThumbBmp;
    private TextView directLoadStatusTv;
    private TextView directLoadPctTv;
    private View directLoadBarFill;
    private int directLoadBarTrackPx = 0;
    private float directLoadProgress = 0.04f;
    private long directLoadStartMs = 0L;
    private boolean directLoadDismissed = false;
    private volatile boolean inlineShaderWarmupActive = false;

    private final Runnable directLoadPollTask = new Runnable() {
        @Override public void run() {
            if (directLoadDismissed || directLoadOverlay == null) return;
            if (inlineShaderWarmupActive) {
                imeHandler.postDelayed(this, 80);
                return;
            }
            int st = 0;
            try { st = nativeGetDirectLoadState(); } catch (Throwable ignored) {}
            long elapsed = SystemClock.uptimeMillis() - directLoadStartMs;

            if (st >= 3 || elapsed >= 25000L) {
                setDirectLoadProgress(1.0f, LauncherI18n.t(SkyrimSDLActivity.this, "Abrindo tela de carregamento do Skyrim..."));
                dismissDirectLoadOverlay();
                return;
            }

            float target;
            String label;
            if (st == 2) {
                target = Math.min(0.94f, Math.max(directLoadProgress + 0.04f, 0.78f));
                label = LauncherI18n.t(SkyrimSDLActivity.this, "Carregando save selecionado...");
            } else if (elapsed < 700L) {
                target = Math.max(directLoadProgress, 0.36f + (elapsed / 700.0f) * 0.10f);
                label = LauncherI18n.t(SkyrimSDLActivity.this, "Inicializando motor gráfico...");
            } else {
                float extra = Math.min(0.32f, ((elapsed - 700L) / 3500.0f) * 0.32f);
                target = Math.max(directLoadProgress, 0.46f + extra);
                int[] sp = null;
                try { sp = nativeGetShaderCacheProgress(); } catch (Throwable ignored) {}
                if (sp != null && sp.length >= 4 && sp[3] != 0 && Math.max(sp[1], sp[2]) > 0) {
                    int den = Math.max(sp[1], sp[2]);
                    int cur = Math.min(sp[0], den);
                    label = LauncherI18n.t(SkyrimSDLActivity.this, "Compilando shaders") + ": " + cur + " / " + den + "...";
                } else {
                    label = LauncherI18n.t(SkyrimSDLActivity.this, "Carregando dados do jogo e mods...");
                }
            }
            float next = directLoadProgress + (target - directLoadProgress) * 0.25f;
            if (next < directLoadProgress) next = directLoadProgress;
            setDirectLoadProgress(next, label);
            imeHandler.postDelayed(this, 50);
        }
    };

    private void setDirectLoadProgress(float p, String statusText) {
        directLoadProgress = Math.max(0.02f, Math.min(1.0f, p));
        if (directLoadStatusTv != null && statusText != null) {
            directLoadStatusTv.setText(statusText);
        }
        if (directLoadPctTv != null) {
            directLoadPctTv.setText(Math.round(directLoadProgress * 100.0f) + "%");
        }
        if (directLoadBarFill != null && directLoadBarTrackPx > 0) {
            ViewGroup.LayoutParams lp = directLoadBarFill.getLayoutParams();
            int w = Math.max(LauncherTheme.dp(this, 8), Math.round(directLoadBarTrackPx * directLoadProgress));
            if (lp.width != w) {
                lp.width = w;
                directLoadBarFill.setLayoutParams(lp);
            }
        }
    }

    private void dismissDirectLoadOverlay() {
        if (directLoadDismissed || directLoadOverlay == null) return;
        directLoadDismissed = true;
        imeHandler.removeCallbacks(directLoadPollTask);
        final FrameLayout ov = directLoadOverlay;
        ov.animate().alpha(0f).setDuration(280L).withEndAction(() -> {
            try {
                if (ov.getParent() instanceof ViewGroup) {
                    ((ViewGroup) ov.getParent()).removeView(ov);
                }
            } catch (Throwable ignored) {}
            if (directLoadThumbView != null) {
                directLoadThumbView.setImageBitmap(null);
                directLoadThumbView = null;
            }
            if (directLoadThumbBmp != null) {
                try { directLoadThumbBmp.recycle(); } catch (Throwable ignored) {}
                directLoadThumbBmp = null;
            }
            directLoadOverlay = null;
            directLoadStatusTv = null;
            directLoadPctTv = null;
            directLoadBarFill = null;
        }).start();
    }

    private void attachDirectLoadOverlay(Intent i) {
        if (mLayout == null || i == null) return;
        String loadSave = i.getStringExtra("load_save");
        if (loadSave == null || loadSave.trim().isEmpty()) return;

        String saveTitle = i.getStringExtra("load_save_title");
        if (saveTitle == null || saveTitle.trim().isEmpty()) saveTitle = loadSave;
        String saveLoc = i.getStringExtra("load_save_loc");
        final String saveFilePath = i.getStringExtra("load_save_file");

        final boolean isNeve = i.getBooleanExtra("is_neve_theme", false);
        final int bgBase       = isNeve ? 0xCCDFE8F2 : 0xCC090D14;
        final int[] scrimCols  = isNeve
            ? new int[] { 0x66E6EEF6, 0x44EEF4FA, 0x80E0EBF5 }
            : new int[] { 0x66090D14, 0x40090D14, 0x88090D14 };
        final int cardBgCol    = isNeve ? 0xAEF4F8FC : 0x9E0E141E;
        final int cardStroke   = isNeve ? 0x990284C7 : 0x8838BDF8;
        final int accentBlue   = isNeve ? 0xFF0284C7 : 0xFF38BDF8;
        final int titleCol     = isNeve ? 0xFF0F172A : 0xFFF1F5F9;
        final int subCol       = isNeve ? 0xFF475569 : 0xFFCBD5E1;
        final int statusCol    = isNeve ? 0xFF334155 : 0xFFE2E8F0;
        final int trackBgCol   = isNeve ? 0xB8D2E1EE : 0xB81E293B;
        final int trackStroke  = isNeve ? 0x660284C7 : 0x5538BDF8;
        final int[] barCols    = isNeve
            ? new int[] { 0xFF0284C7, 0xFF38BDF8 }
            : new int[] { 0xFF2563EB, 0xFF38BDF8 };

        directLoadOverlay = new FrameLayout(this);
        directLoadOverlay.setBackgroundColor(bgBase);
        directLoadOverlay.setClickable(true);
        directLoadOverlay.setFocusable(true);

        /* Frosted translucent blurred full-bleed save screenshot backdrop (decoded & blurred off UI thread) */
        directLoadThumbView = new ImageView(this);
        directLoadThumbView.setScaleType(ImageView.ScaleType.CENTER_CROP);
        directLoadThumbView.setAlpha(isNeve ? 0.72f : 0.86f);
        if (Build.VERSION.SDK_INT >= 31) {
            try {
                directLoadThumbView.setRenderEffect(
                    RenderEffect.createBlurEffect(26f, 26f, Shader.TileMode.CLAMP));
            } catch (Throwable ignored) {}
        }
        directLoadOverlay.addView(directLoadThumbView, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        View scrim = new View(this);
        GradientDrawable scrimBg = new GradientDrawable(
            GradientDrawable.Orientation.TOP_BOTTOM, scrimCols);
        scrim.setBackground(scrimBg);
        directLoadOverlay.addView(scrim, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        /* Centered Nordic card with save details + blue progress bar following launcher theme */
        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setGravity(Gravity.CENTER_HORIZONTAL);
        int padH = LauncherTheme.dp(this, 28);
        int padV = LauncherTheme.dp(this, 22);
        card.setPadding(padH, padV, padH, padV);
        GradientDrawable cardBg = new GradientDrawable();
        cardBg.setColor(cardBgCol);
        cardBg.setStroke(LauncherTheme.dp(this, 1f), cardStroke);
        cardBg.setCornerRadius(LauncherTheme.dp(this, 12));
        card.setBackground(cardBg);

        TextView brandTv = new TextView(this);
        brandTv.setText("SKYRECOM LE");
        brandTv.setTextColor(accentBlue);
        brandTv.setTextSize(12f);
        brandTv.setLetterSpacing(0.18f);
        brandTv.setTypeface(Typeface.SERIF, Typeface.BOLD);
        card.addView(brandTv);

        TextView titleTv = new TextView(this);
        titleTv.setText(saveTitle);
        titleTv.setTextColor(titleCol);
        titleTv.setTextSize(19f);
        titleTv.setTypeface(Typeface.SERIF, Typeface.BOLD);
        titleTv.setGravity(Gravity.CENTER);
        LinearLayout.LayoutParams tlp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        tlp.topMargin = LauncherTheme.dp(this, 8);
        card.addView(titleTv, tlp);

        if (saveLoc != null && !saveLoc.trim().isEmpty()) {
            TextView locTv = new TextView(this);
            locTv.setText(saveLoc);
            locTv.setTextColor(subCol);
            locTv.setTextSize(13f);
            locTv.setGravity(Gravity.CENTER);
            LinearLayout.LayoutParams llp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            llp.topMargin = LauncherTheme.dp(this, 2);
            card.addView(locTv, llp);
        }

        /* Progress bar track + Nordic blue fill */
        directLoadBarTrackPx = LauncherTheme.dp(this, 360);
        int barH = LauncherTheme.dp(this, 8);
        FrameLayout track = new FrameLayout(this);
        GradientDrawable trackBg = new GradientDrawable();
        trackBg.setColor(trackBgCol);
        trackBg.setStroke(LauncherTheme.dp(this, 1f), trackStroke);
        trackBg.setCornerRadius(LauncherTheme.dp(this, 6));
        track.setBackground(trackBg);

        directLoadBarFill = new View(this);
        GradientDrawable fillBg = new GradientDrawable(
            GradientDrawable.Orientation.LEFT_RIGHT, barCols);
        fillBg.setCornerRadius(LauncherTheme.dp(this, 6));
        directLoadBarFill.setBackground(fillBg);
        track.addView(directLoadBarFill, new FrameLayout.LayoutParams(LauncherTheme.dp(this, 14), barH));

        LinearLayout.LayoutParams trLp = new LinearLayout.LayoutParams(directLoadBarTrackPx, barH);
        trLp.topMargin = LauncherTheme.dp(this, 18);
        card.addView(track, trLp);

        LinearLayout statusRow = new LinearLayout(this);
        statusRow.setOrientation(LinearLayout.HORIZONTAL);
        statusRow.setGravity(Gravity.CENTER_VERTICAL);
        LinearLayout.LayoutParams srLp = new LinearLayout.LayoutParams(directLoadBarTrackPx, ViewGroup.LayoutParams.WRAP_CONTENT);
        srLp.topMargin = LauncherTheme.dp(this, 8);

        directLoadStatusTv = new TextView(this);
        directLoadStatusTv.setText(LauncherI18n.t(this, "Inicializando motor & MALVYR 9..."));
        directLoadStatusTv.setTextColor(statusCol);
        directLoadStatusTv.setTextSize(12f);
        statusRow.addView(directLoadStatusTv, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        directLoadPctTv = new TextView(this);
        directLoadPctTv.setText("4%");
        directLoadPctTv.setTextColor(accentBlue);
        directLoadPctTv.setTextSize(12f);
        directLoadPctTv.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        statusRow.addView(directLoadPctTv);
        card.addView(statusRow, srLp);

        FrameLayout.LayoutParams clp = new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        clp.gravity = Gravity.CENTER;
        directLoadOverlay.addView(card, clp);

        mLayout.addView(directLoadOverlay, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        directLoadOverlay.bringToFront();

        directLoadStartMs = SystemClock.uptimeMillis();
        directLoadDismissed = false;
        directLoadProgress = 0.04f;
        imeHandler.postDelayed(directLoadPollTask, 50);

        if (saveFilePath != null && !saveFilePath.isEmpty()) {
            new Thread(() -> {
                try {
                    EssSaveParser.SaveEntry parsed = EssSaveParser.parseFile(new java.io.File(saveFilePath));
                    if (parsed != null && parsed.thumbnail != null) {
                        Bitmap blurred = LauncherTheme.createBlurredBitmap(parsed.thumbnail, 180, 8);
                        final Bitmap bmp = (blurred != null) ? blurred : parsed.thumbnail;
                        if (blurred != null && blurred != parsed.thumbnail) {
                            try { parsed.thumbnail.recycle(); } catch (Throwable ignored) {}
                        }
                        runOnUiThread(() -> {
                            if (!directLoadDismissed && directLoadThumbView != null) {
                                directLoadThumbBmp = bmp;
                                directLoadThumbView.setImageBitmap(bmp);
                            } else {
                                try { bmp.recycle(); } catch (Throwable ignored) {}
                            }
                        });
                    }
                } catch (Throwable ignored) {}
            }, "DirectLoadThumb").start();
        }
    }

    private final Runnable imePollTask = new Runnable() {
        @Override public void run() {
            try {
                int engFps = nativeGetLiveFpsLimit();
                if ((engFps == 30 || engFps == 45 || engFps == 60) && engFps != activeTargetFps) {
                    applyDisplayRefreshRateHint(engFps);
                }
            } catch (Throwable ignored) {}
            boolean active = false;
            try { active = nativeIsTextInputActive(); } catch (Throwable ignored) {}
            if (active != lastTextInputActive) {
                lastTextInputActive = active;
                if (active) {
                    if (imeRecallBtn != null) imeRecallBtn.setVisibility(View.VISIBLE);
                    showDynamicKeyboard();
                } else {
                    if (imeRecallBtn != null) imeRecallBtn.setVisibility(View.GONE);
                    hideDynamicKeyboard();
                    applyImmersiveFullscreen();
                }
            }
            imeHandler.postDelayed(this, active ? 150 : 320);
        }
    };

    private static void dispatchAndroidKeyToGame(KeyEvent ev) {
        if (ev == null || ev.getAction() != KeyEvent.ACTION_DOWN) return;
        int kc = ev.getKeyCode();
        switch (kc) {
            case KeyEvent.KEYCODE_DEL:          try { nativeInjectKeyTap(DIK_BACK); } catch (Throwable ignored) {} return;
            case KeyEvent.KEYCODE_FORWARD_DEL:  try { nativeInjectKeyTap(DIK_DELETE); } catch (Throwable ignored) {} return;
            case KeyEvent.KEYCODE_ENTER:
            case KeyEvent.KEYCODE_NUMPAD_ENTER: try { nativeInjectKeyTap(DIK_RETURN); } catch (Throwable ignored) {} return;
            case KeyEvent.KEYCODE_ESCAPE:       try { nativeInjectKeyTap(DIK_ESCAPE); } catch (Throwable ignored) {} return;
            case KeyEvent.KEYCODE_TAB:          try { nativeInjectKeyTap(DIK_TAB); } catch (Throwable ignored) {} return;
            case KeyEvent.KEYCODE_GRAVE:        try { nativeInjectKeyTap(DIK_GRAVE); } catch (Throwable ignored) {} return;
            case KeyEvent.KEYCODE_DPAD_UP:      try { nativeInjectKeyTap(DIK_UP); } catch (Throwable ignored) {} return;
            case KeyEvent.KEYCODE_DPAD_DOWN:    try { nativeInjectKeyTap(DIK_DOWN); } catch (Throwable ignored) {} return;
            case KeyEvent.KEYCODE_DPAD_LEFT:    try { nativeInjectKeyTap(DIK_LEFT); } catch (Throwable ignored) {} return;
            case KeyEvent.KEYCODE_DPAD_RIGHT:   try { nativeInjectKeyTap(DIK_RIGHT); } catch (Throwable ignored) {} return;
            default: break;
        }
        int uni = ev.getUnicodeChar();
        if (uni >= 0x20 && uni <= 0xFFFF) {
            try { nativeInjectUnicodeChar(uni); } catch (Throwable ignored) {}
        }
    }

    private static boolean isGamepadKeyEvent(KeyEvent event) {
        return PhysicalControllerManager.isGamepadKeyEvent(event);
    }

    private static final class ImeBridgeView extends View {
        ImeBridgeView(Context ctx) {
            super(ctx);
            /* Stay non-focusable until an in-game text box opens so we NEVER steal Bluetooth gamepad keys from SDL3! */
            setFocusable(false);
            setFocusableInTouchMode(false);
        }

        @Override public boolean onCheckIsTextEditor() { return true; }

        @Override
        public InputConnection onCreateInputConnection(EditorInfo outAttrs) {
            outAttrs.inputType = InputType.TYPE_CLASS_TEXT
                | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS
                | InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD;
            outAttrs.imeOptions = EditorInfo.IME_FLAG_NO_EXTRACT_UI
                | EditorInfo.IME_FLAG_NO_FULLSCREEN
                | EditorInfo.IME_ACTION_DONE;
            return new BaseInputConnection(this, false) {
                @Override
                public boolean commitText(CharSequence text, int newCursorPosition) {
                    if (text != null) {
                        for (int i = 0; i < text.length(); i++) {
                            char ch = text.charAt(i);
                            if (ch == '\n' || ch == '\r') {
                                try { nativeInjectKeyTap(DIK_RETURN); } catch (Throwable ignored) {}
                            } else if (ch >= 0x20) {
                                try { nativeInjectUnicodeChar((int) ch); } catch (Throwable ignored) {}
                            }
                        }
                    }
                    return true;
                }

                @Override
                public boolean deleteSurroundingText(int beforeLength, int afterLength) {
                    int n = Math.max(1, Math.min(16, beforeLength));
                    for (int i = 0; i < n; i++) {
                        try { nativeInjectKeyTap(DIK_BACK); } catch (Throwable ignored) {}
                    }
                    return true;
                }

                @Override
                public boolean performEditorAction(int editorAction) {
                    try { nativeInjectKeyTap(DIK_RETURN); } catch (Throwable ignored) {}
                    return true;
                }

                @Override
                public boolean sendKeyEvent(KeyEvent event) {
                    if (isGamepadKeyEvent(event)) return false;
                    dispatchAndroidKeyToGame(event);
                    return true;
                }
            };
        }

        @Override
        public boolean onKeyDown(int keyCode, KeyEvent event) {
            if (keyCode == KeyEvent.KEYCODE_BACK || isGamepadKeyEvent(event)) {
                return false;
            }
            dispatchAndroidKeyToGame(event);
            return true;
        }
    }

    private void showDynamicKeyboard() {
        if (imeBridgeView == null) return;
        imeBridgeView.setFocusable(true);
        imeBridgeView.setFocusableInTouchMode(true);
        imeBridgeView.requestFocus();
        imeBridgeView.post(() -> {
            InputMethodManager imm = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
            if (imm != null) {
                imm.showSoftInput(imeBridgeView, InputMethodManager.SHOW_IMPLICIT);
            }
        });
    }

    private void hideDynamicKeyboard() {
        if (imeBridgeView == null) return;
        InputMethodManager imm = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
        if (imm != null) {
            imm.hideSoftInputFromWindow(imeBridgeView.getWindowToken(), 0);
        }
        imeBridgeView.clearFocus();
        imeBridgeView.setFocusable(false);
        imeBridgeView.setFocusableInTouchMode(false);
        if (mSurface != null) {
            mSurface.requestFocus();
        }
    }

    @Override
    public Object getSystemService(String name) {
        /* Suppress SDL3 HIDDeviceManager raw USB HID claiming so Android NEVER displays
         * the USB permission dialog on controller attach. All USB & Bluetooth physical
         * controllers are handled natively through Android InputManager (zero USB permission). */
        if (Context.USB_SERVICE.equals(name)) {
            return null;
        }
        return super.getSystemService(name);
    }

    private boolean homeBtnOpensDrawer = false;

    private static boolean isControllerHomeButtonEvent(KeyEvent event) {
        if (event == null) return false;
        int kc = event.getKeyCode();
        int sc = event.getScanCode();
        if (kc != KeyEvent.KEYCODE_BUTTON_MODE && sc != 316 /* Linux BTN_MODE */) {
            return false;
        }
        InputDevice dev = event.getDevice();
        if (dev == null && event.getDeviceId() > 0) {
            dev = InputDevice.getDevice(event.getDeviceId());
        }
        if (dev == null || dev.isVirtual()) return false;
        return PhysicalControllerManager.getInstance().isAcceptedGamepad(dev)
            || KeyEvent.isGamepadButton(kc)
            || PhysicalGamepadMapper.isLinuxGamepadScanCode(sc);
    }

    @Override
    public boolean dispatchTouchEvent(MotionEvent ev) {
        if (ev != null && ev.getActionMasked() == MotionEvent.ACTION_DOWN
                && inGameDrawer != null && inGameDrawer.isOpen()) {
            inGameDrawer.onTouchDown();
        }
        return super.dispatchTouchEvent(ev);
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (event.getKeyCode() == KeyEvent.KEYCODE_SYSRQ
                && event.getAction() == KeyEvent.ACTION_DOWN
                && event.getRepeatCount() == 0) {
            captureCleanScreenshot();
            return true;
        }
        if (homeBtnOpensDrawer && inGameDrawer != null && isControllerHomeButtonEvent(event)) {
            if (event.getAction() == KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0) {
                inGameDrawer.toggleDrawer(true);
            }
            return true;
        }
        if (inGameDrawer != null && inGameDrawer.isOpen() && inGameDrawer.handleGamepadKeyEvent(event)) {
            return true;
        }
        if (PhysicalControllerManager.getInstance().handleKeyEvent(event)) {
            return true;
        }
        return super.dispatchKeyEvent(event);
    }

    private boolean lowLatencyInputEnabled = false;
    private int activeTargetFps = 60;

    public void applyDisplayRefreshRateLive(int targetFps) {
        activeTargetFps = (targetFps == 30 || targetFps == 45) ? targetFps : 60;
        runOnUiThread(() -> applyDisplayRefreshRateHint(activeTargetFps));
    }

    private void applyDisplayRefreshRateHint(int targetFps) {
        int normFps = (targetFps == 30 || targetFps == 45) ? targetFps : 60;
        activeTargetFps = normFps;
        float fps = (float) normFps;
        /* 1. Android 11+ (API 30+) Surface.setFrameRate: hints SurfaceFlinger / LTPO displays
         *    to lock onto a clean integer multiple (e.g. 120/60Hz for 60 FPS, 90Hz for 45 FPS,
         *    120/60Hz for 30 FPS), preventing dynamic 60<->120Hz oscillation & presentation judder. */
        if (Build.VERSION.SDK_INT >= 30 && mSurface != null && mSurface.getHolder() != null) {
            Surface surf = mSurface.getHolder().getSurface();
            if (surf != null && surf.isValid()) {
                try {
                    if (Build.VERSION.SDK_INT >= 31) {
                        surf.setFrameRate(fps,
                            Surface.FRAME_RATE_COMPATIBILITY_FIXED_SOURCE,
                            Surface.CHANGE_FRAME_RATE_ONLY_IF_SEAMLESS);
                    } else {
                        surf.setFrameRate(fps, Surface.FRAME_RATE_COMPATIBILITY_FIXED_SOURCE);
                    }
                } catch (Throwable ignored) {}
            }
        }
        /* 2. Window preferredRefreshRate: pick the highest clean integer multiple <= 145Hz
         *    (keeps high touch-sampling rate active on 90/120Hz gaming panels with zero judder). */
        if (getWindow() != null) {
            try {
                @SuppressWarnings("deprecation")
                Display disp = (Build.VERSION.SDK_INT >= 30) ? getDisplay()
                    : getWindowManager().getDefaultDisplay();
                if (disp != null) {
                    Display.Mode[] modes = disp.getSupportedModes();
                    Display.Mode cur = disp.getMode();
                    float bestHz = 0f;
                    if (modes != null && cur != null) {
                        for (Display.Mode m : modes) {
                            if (m.getPhysicalWidth() != cur.getPhysicalWidth()
                                    || m.getPhysicalHeight() != cur.getPhysicalHeight()) continue;
                            float hz = m.getRefreshRate();
                            if (hz < 59.0f || hz > 145.0f) continue;
                            float ratio = hz / fps;
                            float nearest = Math.round(ratio);
                            if (nearest >= 1.0f && Math.abs(ratio - nearest) <= 0.03f) {
                                if (hz > bestHz) {
                                    bestHz = hz;
                                }
                            }
                        }
                    }
                    if (bestHz > 0f) {
                        WindowManager.LayoutParams lp = getWindow().getAttributes();
                        if (Math.abs(lp.preferredRefreshRate - bestHz) > 0.5f) {
                            lp.preferredRefreshRate = bestHz;
                            getWindow().setAttributes(lp);
                        }
                    }
                }
            } catch (Throwable ignored) {}
        }
    }

    public void applyLowLatencyInputLive(boolean enabled) {
        lowLatencyInputEnabled = enabled;
        VirtualGamepadView.setLowLatencyInputPref(this, enabled);
        if (vpadView != null) {
            vpadView.setLowLatencyInputLive(enabled);
        }
        if (Build.VERSION.SDK_INT >= 30 && getWindow() != null) {
            View decor = getWindow().getDecorView();
            if (decor != null) {
                try {
                    /* Always keep SOURCE_CLASS_POINTER unbuffered when touch camera is enabled
                     * so touchscreen samples bypass Choreographer VSync batching (zero 0x/2x stutter). */
                    int mask = (enabled || VirtualGamepadView.isScreenCamEnabledPref(this))
                        ? InputDevice.SOURCE_CLASS_POINTER : 0;
                    if (enabled) mask |= InputDevice.SOURCE_CLASS_JOYSTICK;
                    decor.requestUnbufferedDispatch(mask);
                } catch (Throwable ignored) {}
            }
        }
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent ev) {
        if (lowLatencyInputEnabled && Build.VERSION.SDK_INT < 30 && getWindow() != null) {
            View decor = getWindow().getDecorView();
            if (decor != null) {
                try { decor.requestUnbufferedDispatch(ev); } catch (Throwable ignored) {}
            }
        }
        if (inGameDrawer != null && inGameDrawer.isOpen() && inGameDrawer.handleGamepadMotionEvent(ev)) {
            return true;
        }
        if (PhysicalControllerManager.getInstance().handleGenericMotionEvent(ev)) {
            return true;
        }
        return super.dispatchGenericMotionEvent(ev);
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            WindowManager.LayoutParams lp = getWindow().getAttributes();
            lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            getWindow().setAttributes(lp);
        }
        super.onCreate(savedInstanceState);
        homeBtnOpensDrawer = InGameSettingsDrawer.isHomeBtnDrawerEnabled(this);
        lowLatencyInputEnabled = VirtualGamepadView.isLowLatencyInputPref(this);
        if (Build.VERSION.SDK_INT >= 30 && getWindow() != null) {
            View decor = getWindow().getDecorView();
            if (decor != null) {
                try {
                    int mask = (lowLatencyInputEnabled || VirtualGamepadView.isScreenCamEnabledPref(this))
                        ? InputDevice.SOURCE_CLASS_POINTER : 0;
                    if (lowLatencyInputEnabled) mask |= InputDevice.SOURCE_CLASS_JOYSTICK;
                    if (mask != 0) decor.requestUnbufferedDispatch(mask);
                } catch (Throwable ignored) {}
            }
        }
        /* Immediately release SDL HIDDeviceManager (Bluetooth/USB raw HID) so only Android InputManager drives controllers */
        if (mHIDDeviceManager != null) {
            try { HIDDeviceManager.release(mHIDDeviceManager); } catch (Throwable ignored) {}
            mHIDDeviceManager = null;
        }
        PhysicalControllerManager.getInstance().addChangeListener(physPadChangeListener);
        PhysicalControllerManager.getInstance().ensureStarted(this);
        /* Hook SDLSurface holder synchronously so MALVYR 9 detaches VkSurfaceKHR BEFORE Android
         * destroys ANativeWindow (eliminates HandleUsingDestroyedMutex SIGABRT on minimize & exit!) */
        if (mSurface != null && mSurface.getHolder() != null) {
            mSurface.getHolder().addCallback(new android.view.SurfaceHolder.Callback() {
                @Override public void surfaceCreated(android.view.SurfaceHolder holder) {
                    android.view.Surface s = holder != null ? holder.getSurface() : null;
                    if (s != null && s.isValid()) {
                        try { nativeOnSurfaceReady(s); } catch (Throwable ignored) {}
                        int liveFps = activeTargetFps;
                        try {
                            int eng = nativeGetLiveFpsLimit();
                            if (eng == 30 || eng == 45 || eng == 60) liveFps = eng;
                        } catch (Throwable ignored) {}
                        applyDisplayRefreshRateHint(liveFps);
                    }
                }
                @Override public void surfaceChanged(android.view.SurfaceHolder holder, int format, int width, int height) {
                    android.view.Surface s = holder != null ? holder.getSurface() : null;
                    if (s != null && s.isValid() && width > 0 && height > 0) {
                        try { nativeOnSurfaceReady(s); } catch (Throwable ignored) {}
                        int liveFps = activeTargetFps;
                        try {
                            int eng = nativeGetLiveFpsLimit();
                            if (eng == 30 || eng == 45 || eng == 60) liveFps = eng;
                        } catch (Throwable ignored) {}
                        applyDisplayRefreshRateHint(liveFps);
                    }
                }
                @Override public void surfaceDestroyed(android.view.SurfaceHolder holder) {
                    try { nativeOnSurfacePaused(); } catch (Throwable ignored) {}
                }
            });
            android.view.Surface curSurf = mSurface.getHolder().getSurface();
            if (curSurf != null && curSurf.isValid()) {
                try { nativeOnSurfaceReady(curSurf); } catch (Throwable ignored) {}
            }
        }
        {
            Intent launchIt = getIntent();
            String gRoot = launchIt != null ? launchIt.getStringExtra("game_root") : "";
            boolean hasSkyUi = ButtonIconAssetInjector.prepareAllThemes(gRoot);
            try { nativeSetSkyUiActive(hasSkyUi); } catch (Throwable ignored) {}
            int largeFontLvl = launchIt != null
                ? launchIt.getIntExtra("large_fonts_level", launchIt.getBooleanExtra("large_fonts_enabled", false) ? 1 : 0)
                : 0;
            if (largeFontLvl > 0) {
                LargeFontAssetPatcher.prepareLargeFonts(gRoot, largeFontLvl);
            }
            try { nativeSetLargeFonts(largeFontLvl > 0); } catch (Throwable ignored) {}
            KhaosMobileUiAdapter.prepareIfInstalled(gRoot);
        }
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        /* Prevent Android soft keyboard from resizing or distorting the Vulkan/MALVYR 9 surface */
        getWindow().setSoftInputMode(
            WindowManager.LayoutParams.SOFT_INPUT_ADJUST_NOTHING
            | WindowManager.LayoutParams.SOFT_INPUT_STATE_HIDDEN);
        applyImmersiveFullscreen();
        if (mLayout != null) {
            /* Hide Android system mouse cursor over the game surface (Skyrim renders its own native cursor) */
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
                PointerIcon nullIcon = PointerIcon.getSystemIcon(this, PointerIcon.TYPE_NULL);
                mLayout.setPointerIcon(nullIcon);
            }
            /* 1x1 invisible dynamic IME capture bridge (for SkyUI search, Character Name, Console, etc.) */
            imeBridgeView = new ImeBridgeView(this);
            mLayout.addView(imeBridgeView, new ViewGroup.LayoutParams(1, 1));

            vpadView = new VirtualGamepadView(this, false);
            Intent i = getIntent();
            String root = i != null ? i.getStringExtra("game_root") : "";
            String mode = i != null ? i.getStringExtra("skyrecom_mode") : "winmain";
            boolean touchMapOn = i != null && i.getBooleanExtra("touch_map_enabled", false);
            vpadView.touchMapEnabled = touchMapOn;
            vpadView.bindGameRoot(root != null ? root : "");
            vpadView.setOnScreenshotListener(this::captureCleanScreenshot);
            vpadView.setOnOverlayKeyboardListener(this::showDynamicKeyboard);
            vpadView.setOnOverlayDismissKeyboardListener(() -> {
                hideDynamicKeyboard();
                applyImmersiveFullscreen();
            });
            try {
                String cfgText = MainActivity.nativeLoadGamepadConfig(root != null ? root : "");
                vpadView.loadFromSerialized(cfgText);
            } catch (Throwable ignored) {}
            if ("stage1".equals(mode)) {
                vpadView.virtualEnabled = false;
            }
            mLayout.addView(vpadView, new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
                vpadView.setPointerIcon(PointerIcon.getSystemIcon(this, PointerIcon.TYPE_NULL));
            }
            vpadView.bringToFront();

            /* Contextual keyboard recall pill (shown ONLY while game has an active text box open) */
            imeRecallBtn = new TextView(this);
            imeRecallBtn.setText(LauncherI18n.t(this, "⌨ Teclado"));
            imeRecallBtn.setTextColor(0xFFE2E8F0);
            imeRecallBtn.setTextSize(11.5f);
            imeRecallBtn.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
            int px = LauncherTheme.dp(this, 10), py = LauncherTheme.dp(this, 5);
            imeRecallBtn.setPadding(px, py, px, py);
            GradientDrawable kbg = new GradientDrawable();
            kbg.setColor(0xCC0E141C);
            kbg.setStroke(LauncherTheme.dp(this, 1f), 0xAA38BDF8);
            kbg.setCornerRadius(LauncherTheme.dp(this, 99));
            imeRecallBtn.setBackground(kbg);
            imeRecallBtn.setVisibility(View.GONE);
            imeRecallBtn.setOnClickListener(v -> showDynamicKeyboard());
            FrameLayout.LayoutParams klp = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            klp.gravity = Gravity.TOP | Gravity.CENTER_HORIZONTAL;
            klp.topMargin = LauncherTheme.dp(this, 8);
            mLayout.addView(imeRecallBtn, klp);
            imeRecallBtn.bringToFront();

            /* Draggable lightweight telemetry overlay (WRAP_CONTENT; zero touch blocking outside box) */
            if (DeviceTelemetryMonitor.isEnabled(this)) {
                telemetryMonitor = new DeviceTelemetryMonitor(this, root != null ? root : "");
                telemetryMonitor.attachTo(mLayout);
            }

            /* Optional Nordic Shader Compilation Spinner Pill (OFF by default; zero cost when disabled) */
            shaderIndicatorEnabled = i != null && i.getBooleanExtra("show_shader_indicator", false);
            if (shaderIndicatorEnabled) {
                attachShaderProgressPill();
            }

            /* Discreet Right-Edge Side Handle + In-Game 3-Tab Settings Drawer (Save / Imagem / Controle) */
            if (!"stage1".equals(mode)) {
                inGameDrawer = new InGameSettingsDrawer(this, root != null ? root : "", vpadView);
                inGameDrawer.attachTo(mLayout);
            }

            /* Direct Load (Option 2) fullscreen loading overlay sits on top until Skyrim's Loading Menu renders */
            attachDirectLoadOverlay(i);
        }
    }

    public void refreshTelemetryOverlayLive() {
        runOnUiThread(() -> {
            if (mLayout == null) return;
            Intent i = getIntent();
            String root = i != null ? i.getStringExtra("game_root") : "";
            boolean want = DeviceTelemetryMonitor.isEnabled(this);
            if (!want) {
                if (telemetryMonitor != null) {
                    telemetryMonitor.detach();
                    telemetryMonitor = null;
                }
                return;
            }
            if (telemetryMonitor == null || !telemetryMonitor.isAttached()) {
                if (telemetryMonitor != null) {
                    telemetryMonitor.detach();
                }
                telemetryMonitor = new DeviceTelemetryMonitor(this, root != null ? root : "");
                telemetryMonitor.attachTo(mLayout);
                telemetryMonitor.start();
            } else {
                telemetryMonitor.reloadConfig();
                telemetryMonitor.start();
            }
            if (inGameDrawer != null) inGameDrawer.bringHandleToFront();
            mLayout.requestLayout();
            mLayout.invalidate();
        });
    }

    @Override
    protected void onResume() {
        super.onResume();
        homeBtnOpensDrawer = InGameSettingsDrawer.isHomeBtnDrawerEnabled(this);
        if (mSurface != null && mSurface.getHolder() != null) {
            android.view.Surface s = mSurface.getHolder().getSurface();
            if (s != null && s.isValid()) {
                try { nativeOnSurfaceReady(s); } catch (Throwable ignored) {}
                int liveFps = activeTargetFps;
                try {
                    int eng = nativeGetLiveFpsLimit();
                    if (eng == 30 || eng == 45 || eng == 60) liveFps = eng;
                } catch (Throwable ignored) {}
                applyDisplayRefreshRateHint(liveFps);
            }
        }
        PhysicalControllerManager.getInstance().syncNow(this);
        if (vpadView != null) vpadView.refreshPhysicalVisibilityNow();
        applyImmersiveFullscreen();
        refreshTelemetryOverlayLive();
        imeHandler.removeCallbacks(imePollTask);
        imeHandler.postDelayed(imePollTask, 500);
        imeHandler.removeCallbacks(shaderProgressPollTask);
        if (shaderIndicatorEnabled && shaderOverlay != null) {
            imeHandler.postDelayed(shaderProgressPollTask, 300);
        }
        if (!directLoadDismissed && directLoadOverlay != null) {
            imeHandler.removeCallbacks(directLoadPollTask);
            imeHandler.postDelayed(directLoadPollTask, 50);
        }
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            applyImmersiveFullscreen();
            PhysicalControllerManager.getInstance().syncNow(this);
            if (vpadView != null) vpadView.refreshPhysicalVisibilityNow();
        }
    }

    private void applyImmersiveFullscreen() {
        if (getWindow() == null) return;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            WindowManager.LayoutParams lp = getWindow().getAttributes();
            if (lp.layoutInDisplayCutoutMode != WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES) {
                lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
                getWindow().setAttributes(lp);
            }
        }
        if (getWindow().peekDecorView() == null) return;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            getWindow().setDecorFitsSystemWindows(false);
            WindowInsetsController ctrl = getWindow().getInsetsController();
            if (ctrl != null) {
                ctrl.hide(WindowInsets.Type.systemBars());
                ctrl.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            }
        } else {
            @SuppressWarnings("deprecation")
            int flags = View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                    | View.SYSTEM_UI_FLAG_FULLSCREEN
                    | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                    | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                    | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                    | View.SYSTEM_UI_FLAG_LAYOUT_STABLE;
            getWindow().getDecorView().setSystemUiVisibility(flags);
        }
    }

    @Override
    protected void onPause() {
        /* Detach Vulkan swapchain/surface synchronously BEFORE super.onPause() / Surface teardown */
        try { nativeOnSurfacePaused(); } catch (Throwable ignored) {}
        imeHandler.removeCallbacks(imePollTask);
        imeHandler.removeCallbacks(directLoadPollTask);
        imeHandler.removeCallbacks(shaderProgressPollTask);
        hideDynamicKeyboard();
        lastTextInputActive = false;
        if (telemetryMonitor != null) telemetryMonitor.pause();
        if (vpadView != null) vpadView.clearInput();
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        PhysicalControllerManager.getInstance().removeChangeListener(physPadChangeListener);
        super.onDestroy();
    }

    @Override
    protected String getMainSharedObject() {
        return getContext().getApplicationInfo().nativeLibraryDir + "/libskyrecom_m08_host.so";
    }

    @Override
    protected String getMainFunction() {
        return "SkyrecomSDLMain";
    }

    @Override
    protected String[] getLibraries() {
        /* Note: libmalvyr9_d3d9.so is loaded dynamically by native host STRICTLY AFTER
         * libadrenotools custom GPU driver setup so custom Vulkan drivers hook cleanly. */
        return new String[] {
            "c++_shared",
            "SDL3",
            "avutil",
            "avcodec",
            "FAudio",
            "TESV",
            "skyrecom_m08_host"
        };
    }

    @Override
    protected String[] getArguments() {
        Intent i = getIntent();
        String root = i != null ? i.getStringExtra("game_root") : null;
        String mode = i != null ? i.getStringExtra("skyrecom_mode") : null;
        int rw = i != null ? i.getIntExtra("render_w", 1280) : 1280;
        int rh = i != null ? i.getIntExtra("render_h", 720) : 720;
        int maxTexDim = i != null ? i.getIntExtra("max_tex_dim", 1024) : 1024;
        int audioAmp = 0; /* Audio amplifier removed; always native 1.0x gain */
        String loadSave = i != null ? i.getStringExtra("load_save") : null;
        boolean loadSaveForce = i != null && i.getBooleanExtra("load_save_force", false);
        int stretchToScreen = i != null ? i.getIntExtra("stretch_to_screen", 0) : 0;
        int ultrawideFix = i != null ? i.getIntExtra("ultrawide_fix", 1) : 1;
        boolean useMonotonicClock = i == null || i.getBooleanExtra("use_monotonic_clock", true);
        boolean ramSaverEnabled = i != null && i.getBooleanExtra("ram_saver_enabled", false);
        int bcnCacheMb = 0; /* Unlimited cache by default */
        String gfxBackend = "malvyr9";
        boolean malvyrTrace = false;

        String hookLibDir = getApplicationInfo().nativeLibraryDir;
        java.io.File tmpDir = new java.io.File(getCacheDir(), "adrenotools_tmp");
        if (!tmpDir.exists()) tmpDir.mkdirs();
        java.io.File bcnCacheDir = new java.io.File(getCacheDir(), "malvyr9_bcn");
        if (!bcnCacheDir.exists()) bcnCacheDir.mkdirs();

        String customDriverDir = "";
        String customDriverName = "";
        String customDriverId = "";
        GpuDriverManager.DriverInfo drv = GpuDriverManager.getSelectedDriver(this);
        if (drv != null && drv.dir != null && drv.dir.isDirectory() && !drv.libraryName.isEmpty()) {
            String dirPath = drv.dir.getAbsolutePath();
            if (!dirPath.endsWith("/")) dirPath = dirPath + "/";
            customDriverDir = dirPath;
            customDriverName = drv.libraryName;
            customDriverId = drv.id != null ? drv.id : "";
        }

        int largeFontLvlArg = i != null
            ? i.getIntExtra("large_fonts_level", i.getBooleanExtra("large_fonts_enabled", false) ? 1 : 0)
            : 0;
        try { nativeSetLargeFonts(largeFontLvlArg > 0); } catch (Throwable ignored) {}

        /* Inline Load-Game shader warmup: runs inside directLoadOverlay's progress bar (0% -> 35%)
         * on the SDL worker thread BEFORE SkyrecomSDLMain boots, avoiding any extra AlertDialog popup! */
        String precompileStateDir = i != null ? i.getStringExtra("precompile_state_dir") : null;
        if (precompileStateDir != null && !precompileStateDir.isEmpty() && root != null && !root.isEmpty()
            && loadSave != null && !loadSave.trim().isEmpty()) {
            inlineShaderWarmupActive = true;
            try {
                MainActivity.nativePrecompileAllShaders(root, precompileStateDir, (done, total, compiledNew, skippedCached) -> {
                    runOnUiThread(() -> {
                        if (directLoadDismissed || directLoadOverlay == null) return;
                        if (total > 0) {
                            float frac = Math.min(1.0f, (float) done / (float) total);
                            float barP = 0.05f + frac * 0.30f;
                            String txt = LauncherI18n.t(SkyrimSDLActivity.this, "Compilando shaders")
                                + ": " + done + " / " + total;
                            setDirectLoadProgress(barP, txt);
                        }
                    });
                });
            } catch (Throwable ignored) {}
            inlineShaderWarmupActive = false;
            directLoadStartMs = SystemClock.uptimeMillis();
        }

        return new String[] {
            root != null ? root : "",
            mode != null ? mode : "winmain",
            String.valueOf(rw),
            String.valueOf(rh),
            loadSave != null ? loadSave : "",
            hookLibDir != null ? hookLibDir : "",
            tmpDir.getAbsolutePath(),
            customDriverDir,
            customDriverName,
            bcnCacheDir.getAbsolutePath(),
            String.valueOf(maxTexDim),
            String.valueOf(audioAmp),
            "0", /* reserved (legacy postfx_ssao slot) */
            "0", /* reserved (legacy postfx_smaa slot) */
            loadSaveForce ? "1" : "0",
            stretchToScreen != 0 ? "1" : "0",
            ultrawideFix != 0 ? "1" : "0",
            String.valueOf(bcnCacheMb),
            gfxBackend,
            malvyrTrace ? "1" : "0",
            customDriverId,
            useMonotonicClock ? "1" : "0",
            ramSaverEnabled ? "1" : "0"
        };
    }

    private volatile boolean screenshotInFlight = false;
    private long lastScreenshotMs = 0L;

    /**
     * Clean native screenshot via Android PixelCopy on the pure Vulkan SurfaceView.
     * Captures the exact final image (with MSR, Color Boost, Nitidez and SMAA) while
     * excluding virtual gamepad buttons, telemetry pill and side drawer. Zero overhead
     * during gameplay and zero extra Android permissions required (MediaStore API 29+).
     */
    public void captureCleanScreenshot() {
        runOnUiThread(() -> {
            long now = SystemClock.uptimeMillis();
            if (screenshotInFlight || (now - lastScreenshotMs) < 350L) return;
            if (mSurface == null || mSurface.getHolder() == null) return;
            android.view.Surface surf = mSurface.getHolder().getSurface();
            int w = mSurface.getWidth();
            int h = mSurface.getHeight();
            if (surf == null || !surf.isValid() || w <= 0 || h <= 0) {
                Toast.makeText(this, LauncherI18n.t(this, "Falha ao capturar tela."), Toast.LENGTH_SHORT).show();
                return;
            }
            screenshotInFlight = true;
            lastScreenshotMs = now;
            final Bitmap bmp;
            try {
                bmp = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
            } catch (Throwable oom) {
                screenshotInFlight = false;
                Toast.makeText(this, LauncherI18n.t(this, "Falha ao capturar tela."), Toast.LENGTH_SHORT).show();
                return;
            }
            try {
                PixelCopy.request(mSurface, bmp, copyResult -> {
                    if (copyResult != PixelCopy.SUCCESS) {
                        bmp.recycle();
                        screenshotInFlight = false;
                        Toast.makeText(this, LauncherI18n.t(this, "Falha ao capturar tela."), Toast.LENGTH_SHORT).show();
                        return;
                    }
                    Thread saveThread = new Thread(() -> {
                        boolean ok = false;
                        try {
                            /* Force opaque alpha=0xFF on all pixels so D3D9 backbuffer alpha masks
                             * (sky/bloom) NEVER render transparent/grey in the saved PNG! */
                            int bw = bmp.getWidth(), bh = bmp.getHeight();
                            int[] rowBuf = new int[bw];
                            for (int y = 0; y < bh; y++) {
                                bmp.getPixels(rowBuf, 0, bw, 0, y, bw, 1);
                                for (int x = 0; x < bw; x++) rowBuf[x] |= 0xFF000000;
                                bmp.setPixels(rowBuf, 0, bw, 0, y, bw, 1);
                            }
                            bmp.setHasAlpha(false);

                            String stamp = new SimpleDateFormat("yyyyMMdd_HHmmss", Locale.US).format(new Date());
                            String fileName = "SKYRECOM_" + stamp + ".png";
                            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                                ContentValues cv = new ContentValues();
                                cv.put(MediaStore.Images.Media.DISPLAY_NAME, fileName);
                                cv.put(MediaStore.Images.Media.MIME_TYPE, "image/png");
                                cv.put(MediaStore.Images.Media.RELATIVE_PATH,
                                    Environment.DIRECTORY_PICTURES + "/SKYRECOM LE");
                                cv.put(MediaStore.Images.Media.IS_PENDING, 1);
                                Uri uri = getContentResolver().insert(
                                    MediaStore.Images.Media.EXTERNAL_CONTENT_URI, cv);
                                if (uri != null) {
                                    try (OutputStream os = getContentResolver().openOutputStream(uri)) {
                                        if (os != null && bmp.compress(Bitmap.CompressFormat.PNG, 100, os)) {
                                            ok = true;
                                        }
                                    }
                                    if (ok) {
                                        ContentValues done = new ContentValues();
                                        done.put(MediaStore.Images.Media.IS_PENDING, 0);
                                        getContentResolver().update(uri, done, null, null);
                                    } else {
                                        try { getContentResolver().delete(uri, null, null); } catch (Throwable ignored) {}
                                    }
                                }
                            } else {
                                File dir = new File(
                                    Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_PICTURES),
                                    "SKYRECOM LE");
                                if (!dir.exists()) dir.mkdirs();
                                File outFile = new File(dir, fileName);
                                try (FileOutputStream fos = new FileOutputStream(outFile)) {
                                    if (bmp.compress(Bitmap.CompressFormat.PNG, 100, fos)) {
                                        ok = true;
                                    }
                                }
                                if (ok) {
                                    MediaScannerConnection.scanFile(
                                        this, new String[]{ outFile.getAbsolutePath() },
                                        new String[]{ "image/png" }, null);
                                }
                            }
                        } catch (Throwable ignored) {
                            ok = false;
                        } finally {
                            try { bmp.recycle(); } catch (Throwable ignored) {}
                            screenshotInFlight = false;
                        }
                        final boolean savedOk = ok;
                        runOnUiThread(() -> Toast.makeText(
                            this,
                            LauncherI18n.t(this, savedOk
                                ? "Captura salva em Pictures/SKYRECOM LE"
                                : "Falha ao capturar tela."),
                            Toast.LENGTH_SHORT).show());
                    }, "skyrecom-screenshot");
                    saveThread.setDaemon(true);
                    saveThread.start();
                }, new Handler(Looper.getMainLooper()));
            } catch (Throwable t) {
                try { bmp.recycle(); } catch (Throwable ignored) {}
                screenshotInFlight = false;
                Toast.makeText(this, LauncherI18n.t(this, "Falha ao capturar tela."), Toast.LENGTH_SHORT).show();
            }
        });
    }

    @Override
    public void onTrimMemory(int level) {
        super.onTrimMemory(level);
        if (level >= android.content.ComponentCallbacks2.TRIM_MEMORY_RUNNING_LOW) {
            try { nativeOnTrimMemory(level); } catch (Throwable ignored) {}
        }
    }
}
