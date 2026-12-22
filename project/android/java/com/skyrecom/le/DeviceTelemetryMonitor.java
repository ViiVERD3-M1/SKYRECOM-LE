package com.skyrecom.le;

import android.app.ActivityManager;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.SharedPreferences;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.BatteryManager;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.system.Os;
import android.system.OsConstants;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.style.ForegroundColorSpan;
import android.util.TypedValue;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.RelativeLayout;
import android.widget.TextView;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.util.Arrays;
import java.util.HashMap;
import java.util.Locale;

/**
 * Lightweight universal telemetry monitor & draggable HUD overlay.
 * Supports per-metric visibility toggles (FPS, GPU%, CPU, Per-Core CPU, RAM, Watts, Battery °C) and colors.
 * Polls every 1000 ms with zero external commands and zero touch interception outside bounds.
 */
public class DeviceTelemetryMonitor {
    public static native long nativeGetPresentCount();
    public static native boolean nativeGetMalvyrPerfStats(float[] out6);

    public static final String PREFS_NAME       = "skyrecom_launcher";
    public static final String KEY_ENABLED      = "telemetry_enabled";
    public static final String KEY_SIZE_IDX     = "telemetry_size_idx";

    public static final String KEY_SHOW_FPS      = "telemetry_show_fps";
    public static final String KEY_SHOW_GPU      = "telemetry_show_gpu";
    public static final String KEY_SHOW_CPU      = "telemetry_show_cpu";
    public static final String KEY_SHOW_PER_CORE = "telemetry_show_per_core";
    public static final String KEY_SHOW_RAM      = "telemetry_show_ram";
    public static final String KEY_SHOW_WATTS    = "telemetry_show_watts";
    public static final String KEY_SHOW_BAT      = "telemetry_show_bat";

    public static final String KEY_COLOR_FPS      = "telemetry_color_fps";
    public static final String KEY_COLOR_GPU      = "telemetry_color_gpu";
    public static final String KEY_COLOR_CPU      = "telemetry_color_cpu";
    public static final String KEY_COLOR_PER_CORE = "telemetry_color_per_core";
    public static final String KEY_COLOR_RAM      = "telemetry_color_ram";
    public static final String KEY_COLOR_WATTS    = "telemetry_color_watts";
    public static final String KEY_COLOR_BAT      = "telemetry_color_bat";

    public static final String KEY_POS_X        = "telemetry_pos_x";
    public static final String KEY_POS_Y        = "telemetry_pos_y";

    public static final String[] SIZE_LABELS  = { "Pequeno", "Médio", "Grande" };
    public static final float[]  SIZE_SP      = { 10.5f, 13f, 15.5f };

    public static final String[] COLOR_LABELS = { "Branco", "Verde Neon", "Ciano" };
    public static final int[]    COLOR_VALUES = {
        Color.parseColor("#FFFFFF"),
        Color.parseColor("#39FF14"),
        Color.parseColor("#00FFFF")
    };

    private static final long POLL_INTERVAL_MS = 1000L;

    private final Context context;
    private final SharedPreferences prefs;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final ActivityManager activityManager;
    private final BatteryManager batteryManager;
    private final ActivityManager.MemoryInfo memInfo = new ActivityManager.MemoryInfo();
    private final IntentFilter batteryFilter = new IntentFilter(Intent.ACTION_BATTERY_CHANGED);

    private final SpannableStringBuilder sb = new SpannableStringBuilder();
    private final String gameRoot;
    private boolean showFps, showGpu, showCpu, showPerCore, showRam, showWatts, showBat;
    private ForegroundColorSpan spanFps;
    private ForegroundColorSpan spanGpu;
    private ForegroundColorSpan spanCpu;
    private ForegroundColorSpan spanPerCore;
    private ForegroundColorSpan spanRam;
    private ForegroundColorSpan spanWatts;
    private ForegroundColorSpan spanBat;
    private final ForegroundColorSpan[] spanSeps = {
        new ForegroundColorSpan(Color.parseColor("#AAAAAA")),
        new ForegroundColorSpan(Color.parseColor("#AAAAAA")),
        new ForegroundColorSpan(Color.parseColor("#AAAAAA")),
        new ForegroundColorSpan(Color.parseColor("#AAAAAA")),
        new ForegroundColorSpan(Color.parseColor("#AAAAAA")),
        new ForegroundColorSpan(Color.parseColor("#AAAAAA")),
        new ForegroundColorSpan(Color.parseColor("#AAAAAA"))
    };

    private final long clkTck;
    private final int cpuCount;
    private final float[] m9PerfBuf = new float[6];
    private final long[] prevCoreTotal = new long[16];
    private final long[] prevCoreIdle = new long[16];
    private final int[] corePct = new int[16];
    private final long[] coreProcTicks = new long[16];
    private final HashMap<Integer, Long> prevTidTicks = new HashMap<>(64);
    private final StringBuilder coreLineSb = new StringBuilder(96);
    private boolean procStatReadable = true;
    private boolean procStatProbed = false;
    private long lastCoreWallMs = -1L;

    private long lastCpuTicks = -1L;
    private long lastWallMs = -1L;
    private long lastPresentCount = -1L;
    private long lastFpsMs = -1L;

    private TextView overlayView;
    private boolean running = false;
    private volatile float cachedBatteryTempC = -1f;
    private volatile int cachedBatteryVoltageMv = -1;
    private boolean batteryReceiverRegistered = false;
    private final BroadcastReceiver batteryReceiver = new BroadcastReceiver() {
        @Override
        public void onReceive(Context ctx, Intent st) {
            if (st != null) {
                int tenths = st.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, -1);
                if (tenths > 0) cachedBatteryTempC = tenths / 10.0f;
                int mv = st.getIntExtra(BatteryManager.EXTRA_VOLTAGE, -1);
                if (mv > 0) cachedBatteryVoltageMv = mv;
            }
        }
    };

    private final Runnable pollTask = new Runnable() {
        @Override
        public void run() {
            if (!running || overlayView == null) return;
            updateMetrics();
            handler.postDelayed(this, POLL_INTERVAL_MS);
        }
    };

    public static boolean isEnabled(Context ctx) {
        return ctx.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE).getBoolean(KEY_ENABLED, true);
    }

    public static boolean isMetricShown(Context ctx, String key, boolean defVal) {
        return ctx.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE).getBoolean(key, defVal);
    }

    public static int getSizeIndex(Context ctx) {
        int idx = ctx.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE).getInt(KEY_SIZE_IDX, 1);
        return Math.max(0, Math.min(SIZE_SP.length - 1, idx));
    }

    public static int getColorIndex(Context ctx, String key, int def) {
        int idx = ctx.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE).getInt(key, def);
        return Math.max(0, Math.min(COLOR_VALUES.length - 1, idx));
    }

    public DeviceTelemetryMonitor(Context ctx) {
        this(ctx, "");
    }

    private static boolean readConfBool(String gameRoot, String key1, String key2) {
        if (gameRoot == null || gameRoot.isEmpty()) return false;
        File conf = new File(gameRoot + "/SKYRECOM/Recomp/malvyr9.conf");
        if (!conf.isFile()) return false;
        try (BufferedReader br = new BufferedReader(new FileReader(conf))) {
            String line;
            while ((line = br.readLine()) != null) {
                int hash = line.indexOf('#');
                if (hash >= 0) line = line.substring(0, hash);
                int eq = line.indexOf('=');
                if (eq <= 0) continue;
                String k = line.substring(0, eq).trim().toLowerCase(Locale.US);
                if (k.equals(key1) || (key2 != null && k.equals(key2))) {
                    String v = line.substring(eq + 1).trim().toLowerCase(Locale.US);
                    return "1".equals(v) || "true".equals(v) || "on".equals(v) || "yes".equals(v);
                }
            }
        } catch (Throwable ignored) {}
        return false;
    }

    public DeviceTelemetryMonitor(Context ctx, String gameRoot) {
        this.context = ctx.getApplicationContext();
        this.gameRoot = (gameRoot != null) ? gameRoot : "";
        this.prefs = this.context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE);
        this.activityManager = (ActivityManager) this.context.getSystemService(Context.ACTIVITY_SERVICE);
        this.batteryManager = (BatteryManager) this.context.getSystemService(Context.BATTERY_SERVICE);

        long tck = 100L;
        try {
            long v = Os.sysconf(OsConstants._SC_CLK_TCK);
            if (v > 0L) tck = v;
        } catch (Throwable ignored) {}
        this.clkTck = tck;
        this.cpuCount = Math.max(1, Runtime.getRuntime().availableProcessors());
        reloadConfig();
    }

    public void reloadConfig() {
        this.showFps = isMetricShown(this.context, KEY_SHOW_FPS, true);
        this.showGpu = isMetricShown(this.context, KEY_SHOW_GPU, false);
        this.showCpu = isMetricShown(this.context, KEY_SHOW_CPU, false);
        /* Per-core CPU and Power (W) are config-file only (telemetry.perCore / telemetry.watts in malvyr9.conf) */
        this.showPerCore = readConfBool(this.gameRoot, "telemetry.percore", "telemetry.cpu_per_core");
        this.showRam = isMetricShown(this.context, KEY_SHOW_RAM, true);
        this.showWatts = readConfBool(this.gameRoot, "telemetry.watts", "telemetry.power");
        this.showBat = isMetricShown(this.context, KEY_SHOW_BAT, false);

        this.spanFps = new ForegroundColorSpan(COLOR_VALUES[getColorIndex(this.context, KEY_COLOR_FPS, 1)]);
        this.spanGpu = new ForegroundColorSpan(COLOR_VALUES[getColorIndex(this.context, KEY_COLOR_GPU, 2)]);
        this.spanCpu = new ForegroundColorSpan(COLOR_VALUES[getColorIndex(this.context, KEY_COLOR_CPU, 1)]);
        this.spanPerCore = new ForegroundColorSpan(COLOR_VALUES[getColorIndex(this.context, KEY_COLOR_PER_CORE, 0)]);
        this.spanRam = new ForegroundColorSpan(COLOR_VALUES[getColorIndex(this.context, KEY_COLOR_RAM, 2)]);
        this.spanWatts = new ForegroundColorSpan(COLOR_VALUES[getColorIndex(this.context, KEY_COLOR_WATTS, 0)]);
        this.spanBat = new ForegroundColorSpan(COLOR_VALUES[getColorIndex(this.context, KEY_COLOR_BAT, 0)]);

        if (overlayView != null) {
            overlayView.setTextSize(TypedValue.COMPLEX_UNIT_SP, SIZE_SP[getSizeIndex(context)]);
            if (showPerCore) {
                overlayView.setSingleLine(false);
                overlayView.setMaxLines(2);
            } else {
                overlayView.setSingleLine(true);
                overlayView.setMaxLines(1);
            }
            if ((showBat || showWatts) && running && !batteryReceiverRegistered) {
                try {
                    Intent st = context.registerReceiver(batteryReceiver, batteryFilter);
                    batteryReceiverRegistered = true;
                    if (st != null) {
                        int tenths = st.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, -1);
                        if (tenths > 0) cachedBatteryTempC = tenths / 10.0f;
                        int mv = st.getIntExtra(BatteryManager.EXTRA_VOLTAGE, -1);
                        if (mv > 0) cachedBatteryVoltageMv = mv;
                    }
                } catch (Throwable ignored) {}
            }
            boolean any = isEnabled(context) && (showFps || showGpu || showCpu || showPerCore || showRam || showWatts || showBat);
            overlayView.setVisibility(any ? View.VISIBLE : View.GONE);
            if (any && running) updateMetrics();
            overlayView.requestLayout();
            overlayView.invalidate();
            if (overlayView.getParent() instanceof View) {
                ((View) overlayView.getParent()).invalidate();
            }
        }
    }

    public boolean isAttached() {
        return overlayView != null && overlayView.getParent() != null;
    }

    public void detach() {
        pause();
        if (overlayView != null) {
            if (overlayView.getParent() instanceof ViewGroup) {
                ViewGroup p = (ViewGroup) overlayView.getParent();
                p.removeView(overlayView);
                p.invalidate();
            }
            overlayView = null;
        }
    }

    public TextView attachTo(final ViewGroup parent) {
        if (parent == null || !isEnabled(context)) return null;
        boolean anyMetric = (showFps || showGpu || showCpu || showPerCore || showRam || showWatts || showBat);

        final float density = context.getResources().getDisplayMetrics().density;
        final int padH = Math.round(8f * density);
        final int padV = Math.round(4f * density);

        TextView tv = new TextView(parent.getContext());
        if (parent instanceof RelativeLayout) {
            RelativeLayout.LayoutParams rlp = new RelativeLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT);
            rlp.addRule(RelativeLayout.ALIGN_PARENT_TOP);
            rlp.addRule(RelativeLayout.ALIGN_PARENT_LEFT);
            tv.setLayoutParams(rlp);
        } else {
            tv.setLayoutParams(new ViewGroup.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT));
        }
        tv.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        tv.setTextColor(Color.WHITE);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, SIZE_SP[getSizeIndex(context)]);
        if (showPerCore) {
            tv.setSingleLine(false);
            tv.setMaxLines(2);
        } else {
            tv.setSingleLine(true);
            tv.setMaxLines(1);
        }
        tv.setPadding(padH, padV, padH, padV);
        tv.setIncludeFontPadding(false);
        tv.setShadowLayer(0f, 0f, 0f, Color.TRANSPARENT);

        GradientDrawable bg = new GradientDrawable();
        bg.setColor(Color.parseColor("#99000000"));
        bg.setCornerRadius(6f * density);
        tv.setBackground(bg);

        tv.setText("...");
        tv.setVisibility(anyMetric ? View.VISIBLE : View.GONE);

        final float savedX = prefs.getFloat(KEY_POS_X, -1f);
        final float savedY = prefs.getFloat(KEY_POS_Y, -1f);
        final float defaultMargin = 14f * density;
        final float initX = savedX >= 0f ? savedX : defaultMargin;
        final float initY = savedY >= 0f ? savedY : defaultMargin;
        if (parent.getWidth() > 0 && parent.getHeight() > 0) {
            tv.setX(initX);
            tv.setY(initY);
        }
        tv.post(() -> {
            clampAndPosition(tv, parent, initX, initY);
            tv.requestLayout();
            tv.invalidate();
            parent.invalidate();
        });
        tv.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or_, ob) -> {
            if ((r - l) != (or_ - ol) || (b - t) != (ob - ot)) {
                clampAndPosition(v, parent, v.getX(), v.getY());
            }
        });

        tv.setOnTouchListener(new View.OnTouchListener() {
            private float downRawX, downRawY;
            private float startX, startY;

            @Override
            public boolean onTouch(View v, MotionEvent ev) {
                switch (ev.getActionMasked()) {
                    case MotionEvent.ACTION_DOWN:
                        downRawX = ev.getRawX();
                        downRawY = ev.getRawY();
                        startX = v.getX();
                        startY = v.getY();
                        return true;
                    case MotionEvent.ACTION_MOVE: {
                        float nx = startX + (ev.getRawX() - downRawX);
                        float ny = startY + (ev.getRawY() - downRawY);
                        clampAndPosition(v, parent, nx, ny);
                        return true;
                    }
                    case MotionEvent.ACTION_UP:
                    case MotionEvent.ACTION_CANCEL: {
                        prefs.edit()
                                .putFloat(KEY_POS_X, v.getX())
                                .putFloat(KEY_POS_Y, v.getY())
                                .apply();
                        return true;
                    }
                    default:
                        return false;
                }
            }
        });

        parent.addView(tv);
        tv.bringToFront();
        tv.requestLayout();
        parent.requestLayout();
        parent.invalidate();
        this.overlayView = tv;
        return tv;
    }

    private static void clampAndPosition(View v, ViewGroup parent, float x, float y) {
        float maxX = Math.max(0f, parent.getWidth() - v.getWidth());
        float maxY = Math.max(0f, parent.getHeight() - v.getHeight());
        if (x < 0f) x = 0f;
        if (y < 0f) y = 0f;
        if (maxX > 0f && x > maxX) x = maxX;
        if (maxY > 0f && y > maxY) y = maxY;
        v.setX(x);
        v.setY(y);
    }

    public void start() {
        if (overlayView == null || running) return;
        running = true;
        if ((showBat || showWatts) && !batteryReceiverRegistered) {
            try {
                Intent st = context.registerReceiver(batteryReceiver, batteryFilter);
                batteryReceiverRegistered = true;
                if (st != null) {
                    int tenths = st.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, -1);
                    if (tenths > 0) cachedBatteryTempC = tenths / 10.0f;
                    int mv = st.getIntExtra(BatteryManager.EXTRA_VOLTAGE, -1);
                    if (mv > 0) cachedBatteryVoltageMv = mv;
                }
            } catch (Throwable ignored) {}
        }
        lastCpuTicks = readProcessCpuTicks();
        lastWallMs = SystemClock.elapsedRealtime();
        lastCoreWallMs = lastWallMs;
        if (showPerCore) {
            samplePerCoreCpuLine(); /* Prime baseline delta */
        }
        lastPresentCount = readPresentCountSafe();
        lastFpsMs = lastWallMs;
        handler.removeCallbacks(pollTask);
        if (overlayView.getVisibility() == View.VISIBLE) {
            updateMetrics();
            overlayView.requestLayout();
            overlayView.invalidate();
            if (overlayView.getParent() instanceof View) {
                ((View) overlayView.getParent()).invalidate();
            }
        }
        handler.postDelayed(pollTask, POLL_INTERVAL_MS);
    }

    public void pause() {
        running = false;
        handler.removeCallbacks(pollTask);
        if (batteryReceiverRegistered) {
            try {
                context.unregisterReceiver(batteryReceiver);
            } catch (Throwable ignored) {}
            batteryReceiverRegistered = false;
        }
    }

    private void appendSegment(String text, ForegroundColorSpan span, int sepIdx) {
        if (sb.length() > 0) {
            int spStart = sb.length();
            sb.append(" | ");
            if (sepIdx >= 0 && sepIdx < spanSeps.length) {
                sb.setSpan(spanSeps[sepIdx], spStart, sb.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            }
        }
        int start = sb.length();
        sb.append(text);
        sb.setSpan(span, start, sb.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
    }

    private void updateMetrics() {
        sb.clear();
        int sepIdx = 0;

        if (showFps) {
            int fps = sampleFps();
            if (sb.length() > 0) sepIdx++;
            appendSegment("FPS " + fps, spanFps, sepIdx - 1);
        }
        if (showGpu) {
            if (sb.length() > 0) sepIdx++;
            appendSegment(sampleGpuString(), spanGpu, sepIdx - 1);
        }
        if (showCpu) {
            int cpuPct = sampleCpuPercent();
            if (sb.length() > 0) sepIdx++;
            appendSegment("CPU " + cpuPct + "%", spanCpu, sepIdx - 1);
        }
        if (showRam) {
            if (sb.length() > 0) sepIdx++;
            appendSegment(sampleRamString(), spanRam, sepIdx - 1);
        }
        if (showWatts) {
            if (sb.length() > 0) sepIdx++;
            appendSegment(samplePowerWattsString(), spanWatts, sepIdx - 1);
        }
        if (showBat) {
            float batC = sampleBatteryTempC();
            String bStr = batC > 0f ? String.format(Locale.US, "%.1f°C", batC) : "--.-°C";
            if (sb.length() > 0) sepIdx++;
            appendSegment(bStr, spanBat, sepIdx - 1);
        }
        if (showPerCore) {
            String coresStr = samplePerCoreCpuLine();
            if (coresStr != null && !coresStr.isEmpty()) {
                if (sb.length() > 0) sb.append('\n');
                int start = sb.length();
                sb.append(coresStr);
                sb.setSpan(spanPerCore, start, sb.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            }
        }
        overlayView.setText(sb);
        overlayView.invalidate();
    }

    private static long readPresentCountSafe() {
        try {
            return nativeGetPresentCount();
        } catch (Throwable ignored) {
            return -1L;
        }
    }

    private int sampleFps() {
        long nowMs = SystemClock.elapsedRealtime();
        long cur = readPresentCountSafe();
        int fps = 0;
        if (cur >= 0L && lastPresentCount >= 0L && lastFpsMs > 0L) {
            long dt = nowMs - lastFpsMs;
            long df = cur - lastPresentCount;
            if (dt > 0L && df >= 0L) {
                fps = (int) Math.round((df * 1000.0) / (double) dt);
                if (fps > 240) fps = 240;
            }
        }
        lastPresentCount = cur;
        lastFpsMs = nowMs;
        return fps;
    }

    private int sampleCpuPercent() {
        long nowMs = SystemClock.elapsedRealtime();
        long ticks = readProcessCpuTicks();
        int pct = 0;
        if (ticks >= 0L && lastCpuTicks >= 0L && lastWallMs > 0L) {
            long dTicks = ticks - lastCpuTicks;
            long dMs = nowMs - lastWallMs;
            if (dMs > 0L && dTicks >= 0L) {
                double cpuSec = (double) dTicks / (double) clkTck;
                double wallSec = (double) dMs / 1000.0;
                double ratio = (cpuSec / (wallSec * (double) cpuCount)) * 100.0;
                pct = (int) Math.round(ratio);
                if (pct < 0) pct = 0;
                if (pct > 100) pct = 100;
            }
        }
        lastCpuTicks = ticks;
        lastWallMs = nowMs;
        return pct;
    }

    private static long readProcessCpuTicks() {
        try (BufferedReader br = new BufferedReader(new FileReader("/proc/self/stat"), 512)) {
            String line = br.readLine();
            if (line == null) return -1L;
            int rparen = line.lastIndexOf(')');
            if (rparen < 0 || rparen + 2 >= line.length()) return -1L;
            String rest = line.substring(rparen + 2);
            String[] parts = rest.split(" ");
            if (parts.length > 12) {
                long utime = Long.parseLong(parts[11]);
                long stime = Long.parseLong(parts[12]);
                return utime + stime;
            }
        } catch (Throwable ignored) {}
        return -1L;
    }

    private static int readSystemRamUsedPercentFromProc() {
        long totalKb = -1L;
        long availKb = -1L;
        try (BufferedReader br = new BufferedReader(new FileReader("/proc/meminfo"), 512)) {
            String line;
            while ((line = br.readLine()) != null) {
                if (line.startsWith("MemTotal:")) {
                    totalKb = parseMeminfoKb(line, 9);
                } else if (line.startsWith("MemAvailable:")) {
                    availKb = parseMeminfoKb(line, 13);
                }
                if (totalKb > 0L && availKb >= 0L) break;
            }
        } catch (Throwable ignored) {}
        if (totalKb > 0L && availKb >= 0L) {
            long usedKb = Math.max(0L, totalKb - availKb);
            int pct = (int) Math.round(((double) usedKb * 100.0) / (double) totalKb);
            return Math.max(0, Math.min(100, pct));
        }
        return -1;
    }

    private static long parseMeminfoKb(String line, int startIdx) {
        int len = line.length();
        int i = startIdx;
        while (i < len && (line.charAt(i) == ' ' || line.charAt(i) == '\t')) i++;
        long val = 0L;
        boolean any = false;
        while (i < len) {
            char c = line.charAt(i);
            if (c < '0' || c > '9') break;
            val = val * 10L + (c - '0');
            any = true;
            i++;
        }
        return any ? val : -1L;
    }

    private String sampleRamString() {
        long rssKb = readVmRssKb();
        /* Onda 1: Fast /proc/meminfo read avoids per-second ActivityManager Binder IPC */
        int sysPct = readSystemRamUsedPercentFromProc();
        if (sysPct < 0 && activityManager != null) {
            try {
                activityManager.getMemoryInfo(memInfo);
                if (memInfo.totalMem > 0L) {
                    long usedBytes = Math.max(0L, memInfo.totalMem - memInfo.availMem);
                    sysPct = (int) Math.round(((double) usedBytes * 100.0) / (double) memInfo.totalMem);
                    if (sysPct < 0) sysPct = 0;
                    if (sysPct > 100) sysPct = 100;
                }
            } catch (Throwable ignored) {}
        }
        if (rssKb > 0L && sysPct >= 0) {
            double rssGb = (double) rssKb / (1024.0 * 1024.0);
            return String.format(Locale.US, "RAM %.2fGB (%d%%)", rssGb, sysPct);
        } else if (rssKb > 0L) {
            double rssGb = (double) rssKb / (1024.0 * 1024.0);
            return String.format(Locale.US, "RAM %.2fGB", rssGb);
        } else if (sysPct >= 0) {
            return String.format(Locale.US, "RAM %d%%", sysPct);
        }
        return "RAM --";
    }

    private static long readVmRssKb() {
        try (BufferedReader br = new BufferedReader(new FileReader("/proc/self/status"), 1024)) {
            String line;
            while ((line = br.readLine()) != null) {
                if (line.startsWith("VmRSS:")) {
                    String val = line.substring(6).trim();
                    int sp = val.indexOf(' ');
                    if (sp > 0) val = val.substring(0, sp);
                    return Long.parseLong(val);
                }
            }
        } catch (Throwable ignored) {}
        return -1L;
    }

    private String sampleGpuString() {
        try {
            if (nativeGetMalvyrPerfStats(m9PerfBuf)) {
                int gpuPct = Math.max(0, Math.min(100, Math.round(m9PerfBuf[4])));
                if (m9PerfBuf[3] > 0.01f) {
                    return String.format(Locale.US, "GPU %d%% (%.1fms)", gpuPct, m9PerfBuf[3]);
                }
                return "GPU " + gpuPct + "%";
            }
        } catch (Throwable ignored) {}
        return "GPU --%";
    }

    private String samplePowerWattsString() {
        long curRaw = Long.MIN_VALUE;
        if (batteryManager != null) {
            try {
                int v = batteryManager.getIntProperty(BatteryManager.BATTERY_PROPERTY_CURRENT_NOW);
                if (v != Integer.MIN_VALUE && v != 0) curRaw = v;
            } catch (Throwable ignored) {}
        }
        if (curRaw == Long.MIN_VALUE) {
            curRaw = readLongSysfs("/sys/class/power_supply/battery/current_now");
        }
        if (curRaw == Long.MIN_VALUE || curRaw == 0L) return "--.-W";

        long absCur = Math.abs(curRaw);
        /* Most Android HALs report microamps (uA); some MediaTek/Samsung HALs report milliamps (mA) */
        double amps = (absCur >= 15000L) ? ((double) absCur / 1_000_000.0) : ((double) absCur / 1_000.0);

        int mv = cachedBatteryVoltageMv;
        if (mv <= 0) {
            try {
                Intent st = context.registerReceiver(null, batteryFilter);
                if (st != null) {
                    mv = st.getIntExtra(BatteryManager.EXTRA_VOLTAGE, -1);
                    if (mv > 0) cachedBatteryVoltageMv = mv;
                }
            } catch (Throwable ignored) {}
        }
        if (mv <= 0) {
            long vSys = readLongSysfs("/sys/class/power_supply/battery/voltage_now");
            if (vSys > 0L) mv = (int) (vSys > 100000L ? (vSys / 1000L) : vSys);
        }
        double volts = (mv > 100000) ? ((double) mv / 1_000_000.0)
                     : ((mv > 100) ? ((double) mv / 1_000.0) : 3.85);
        double watts = amps * volts;
        if (watts < 0.05 || watts > 65.0) return "--.-W";
        return String.format(Locale.US, "%.1fW", watts);
    }

    private static long readLongSysfs(String path) {
        try (BufferedReader br = new BufferedReader(new FileReader(path), 64)) {
            String s = br.readLine();
            if (s != null) {
                s = s.trim();
                if (!s.isEmpty()) return Long.parseLong(s);
            }
        } catch (Throwable ignored) {}
        return Long.MIN_VALUE;
    }

    private String samplePerCoreCpuLine() {
        final int nCores = Math.min(16, Math.max(1, cpuCount));
        boolean gotSystem = false;
        if (procStatReadable) {
            int parsed = readProcStatPerCore(nCores);
            if (parsed > 0) {
                gotSystem = true;
                procStatProbed = true;
            } else if (!procStatProbed) {
                procStatReadable = false;
                procStatProbed = true;
            }
        }
        if (!gotSystem) {
            readProcessTaskPerCore(nCores);
        }
        coreLineSb.setLength(0);
        for (int i = 0; i < nCores; i++) {
            if (i > 0) coreLineSb.append(' ');
            coreLineSb.append('C').append(i).append(':').append(corePct[i]).append('%');
        }
        return coreLineSb.toString();
    }

    private int readProcStatPerCore(int maxCores) {
        int count = 0;
        try (BufferedReader br = new BufferedReader(new FileReader("/proc/stat"), 1024)) {
            String line;
            while ((line = br.readLine()) != null) {
                if (!line.startsWith("cpu")) break;
                if (line.length() < 5) continue;
                char c3 = line.charAt(3);
                if (c3 < '0' || c3 > '9') continue; /* skip aggregate "cpu " line */
                int idx = c3 - '0';
                int pos = 4;
                if (pos < line.length() && line.charAt(pos) >= '0' && line.charAt(pos) <= '9') {
                    idx = idx * 10 + (line.charAt(pos) - '0');
                    pos++;
                }
                if (idx < 0 || idx >= maxCores) continue;

                long total = 0L;
                long idle = 0L;
                int field = 0;
                int len = line.length();
                while (pos < len && field < 8) {
                    while (pos < len && line.charAt(pos) == ' ') pos++;
                    if (pos >= len) break;
                    long val = 0L;
                    while (pos < len) {
                        char ch = line.charAt(pos);
                        if (ch < '0' || ch > '9') break;
                        val = val * 10L + (ch - '0');
                        pos++;
                    }
                    total += val;
                    if (field == 3 || field == 4) idle += val; /* idle + iowait */
                    field++;
                }
                if (prevCoreTotal[idx] > 0L && total > prevCoreTotal[idx]) {
                    long dTot = total - prevCoreTotal[idx];
                    long dIdle = Math.max(0L, idle - prevCoreIdle[idx]);
                    int pct = (int) Math.round(((double) (dTot - dIdle) * 100.0) / (double) dTot);
                    corePct[idx] = Math.max(0, Math.min(100, pct));
                }
                prevCoreTotal[idx] = total;
                prevCoreIdle[idx] = idle;
                count++;
            }
        } catch (Throwable ignored) {
            return 0;
        }
        return count;
    }

    /**
     * Universal Android 12-16 SELinux-safe fallback: reads /proc/self/task/[tid]/stat
     * and attributes each game/MALVYR thread's CPU ticks to the exact hardware core it runs on.
     */
    private void readProcessTaskPerCore(int maxCores) {
        long nowMs = SystemClock.elapsedRealtime();
        long dMs = (lastCoreWallMs > 0L) ? Math.max(1L, nowMs - lastCoreWallMs) : 1000L;
        lastCoreWallMs = nowMs;
        Arrays.fill(coreProcTicks, 0L);

        File taskDir = new File("/proc/self/task");
        String[] tids = taskDir.list();
        if (tids != null) {
            for (int t = 0; t < tids.length; t++) {
                int tid;
                try { tid = Integer.parseInt(tids[t]); } catch (Throwable ignored) { continue; }
                try (BufferedReader br = new BufferedReader(new FileReader("/proc/self/task/" + tids[t] + "/stat"), 384)) {
                    String line = br.readLine();
                    if (line == null) continue;
                    int rparen = line.lastIndexOf(')');
                    if (rparen < 0 || rparen + 2 >= line.length()) continue;
                    int pos = rparen + 2;
                    int len = line.length();
                    int field = 0; /* 0=state(3), 11=utime(14), 12=stime(15), 36=processor(39) */
                    long utime = 0L, stime = 0L;
                    int cpu = -1;
                    while (pos < len && field <= 36) {
                        while (pos < len && line.charAt(pos) == ' ') pos++;
                        int start = pos;
                        while (pos < len && line.charAt(pos) != ' ') pos++;
                        if (field == 11) utime = parsePositiveLong(line, start, pos);
                        else if (field == 12) stime = parsePositiveLong(line, start, pos);
                        else if (field == 36) cpu = (int) parsePositiveLong(line, start, pos);
                        field++;
                    }
                    long ticks = utime + stime;
                    Long prev = prevTidTicks.put(tid, ticks);
                    if (prev != null && ticks > prev && cpu >= 0 && cpu < maxCores) {
                        coreProcTicks[cpu] += (ticks - prev);
                    }
                } catch (Throwable ignored) {}
            }
        }
        double wallSec = (double) dMs / 1000.0;
        for (int i = 0; i < maxCores; i++) {
            double coreSec = (double) coreProcTicks[i] / (double) clkTck;
            int pct = (int) Math.round((coreSec / wallSec) * 100.0);
            corePct[i] = Math.max(0, Math.min(100, pct));
        }
    }

    private static long parsePositiveLong(String s, int start, int end) {
        long val = 0L;
        for (int i = start; i < end; i++) {
            char c = s.charAt(i);
            if (c < '0' || c > '9') break;
            val = val * 10L + (c - '0');
        }
        return val;
    }

    private float sampleBatteryTempC() {
        if (cachedBatteryTempC > 0f) return cachedBatteryTempC;
        try {
            Intent st = context.registerReceiver(null, batteryFilter);
            if (st != null) {
                int tenths = st.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, -1);
                if (tenths > 0) {
                    cachedBatteryTempC = tenths / 10.0f;
                    return cachedBatteryTempC;
                }
            }
        } catch (Throwable ignored) {}
        return -1f;
    }
}
