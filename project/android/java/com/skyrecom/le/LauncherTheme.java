package com.skyrecom.le;

import android.content.Context;
import android.content.SharedPreferences;
import android.content.res.ColorStateList;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.net.Uri;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.widget.Button;
import android.widget.CompoundButton;
import android.widget.SeekBar;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.util.HashMap;
import java.util.Map;

/**
 * Dual-theme visual tokens & Nordic UI styling helpers for SKYRECOM LE Launcher
 * (Chuva dark stormy theme & Neve light snowy aurora theme).
 */
public final class LauncherTheme {
    public static final String THEME_CHUVA = "chuva";
    public static final String THEME_NEVE  = "neve";
    private static final String PREF_NAME  = "skyrecom_launcher_prefs";
    private static final String KEY_THEME  = "launcher_theme";

    public final boolean isNeve;
    public final String name;
    public final String bgAsset;
    public final String btnAsset;
    public final int btnText;
    public final int panelBg;
    public final int panelInner;
    public final int rowBg;
    public final int rowSelectedBg;
    public final int rowBorder;
    public final int frameBorder;
    public final int headerTop;
    public final int headerBot;
    public final int frost;
    public final int activeGreen;
    public final int text;
    public final int muted;
    public final int danger;
    public final int inputBg;

    private static final Map<String, Bitmap> sAssetCache = new HashMap<>();

    private LauncherTheme(boolean neve) {
        this.isNeve = neve;
        if (neve) {
            name          = THEME_NEVE;
            bgAsset       = "ui/themes/neve/bg.jpg";
            btnAsset      = "ui/themes/neve/button_nordic.png";
            btnText       = 0xFF1E293B;
            panelBg       = 0xE8EBF3FB;
            panelInner    = 0xDCF4F9FE;
            rowBg         = 0xD0FFFFFF;
            rowSelectedBg = 0xFFE0F2FE;
            rowBorder     = 0x59647D96;
            frameBorder   = 0xBF647D96;
            headerTop     = 0xF5E2EDF8;
            headerBot     = 0xF5D0E0F0;
            frost         = 0xFF0284C7;
            activeGreen   = 0xFF16A34A;
            text          = 0xFF0F172A;
            muted         = 0xFF475569;
            danger        = 0xFFDC2626;
            inputBg       = 0xFFFFFFFF;
        } else {
            name          = THEME_CHUVA;
            bgAsset       = "ui/themes/chuva/bg.jpg";
            btnAsset      = "ui/themes/chuva/button_nordic.png";
            btnText       = 0xFFEEF4FA;
            panelBg       = 0xE60C1016;
            panelInner    = 0xDC080B10;
            rowBg         = 0xCC121820;
            rowSelectedBg = 0xD9122434;
            rowBorder     = 0x4D94A3B8;
            frameBorder   = 0xB3B9C6D6;
            headerTop     = 0xF51C242E;
            headerBot     = 0xF50E1218;
            frost         = 0xFF67E8F9;
            activeGreen   = 0xFF4ADE80;
            text          = 0xFFF1F5F9;
            muted         = 0xFF94A3B8;
            danger        = 0xFFF87171;
            inputBg       = 0xFF111720;
        }
    }

    public static final LauncherTheme CHUVA = new LauncherTheme(false);
    public static final LauncherTheme NEVE  = new LauncherTheme(true);

    public static LauncherTheme current(Context ctx) {
        SharedPreferences sp = ctx.getSharedPreferences(PREF_NAME, Context.MODE_PRIVATE);
        String t = sp.getString(KEY_THEME, THEME_CHUVA);
        return THEME_NEVE.equals(t) ? NEVE : CHUVA;
    }

    public static void save(Context ctx, String themeName) {
        ctx.getSharedPreferences(PREF_NAME, Context.MODE_PRIVATE)
            .edit()
            .putString(KEY_THEME, THEME_NEVE.equals(themeName) ? THEME_NEVE : THEME_CHUVA)
            .apply();
    }

    public static int dp(Context ctx, float v) {
        return Math.round(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, ctx.getResources().getDisplayMetrics()));
    }

    public static void clearBitmapCache() {
        synchronized (sAssetCache) {
            sAssetCache.clear();
        }
    }

    private static final String CUSTOM_BG_KEY = "__custom_launcher_bg__";

    public static File getCustomBgFile(Context ctx) {
        return new File(ctx.getFilesDir(), "custom_launcher_bg.jpg");
    }

    public static boolean hasCustomBg(Context ctx) {
        File f = getCustomBgFile(ctx);
        return f.isFile() && f.length() > 128L;
    }

    public static Bitmap loadLauncherBg(Context ctx, LauncherTheme theme) {
        if (hasCustomBg(ctx)) {
            synchronized (sAssetCache) {
                Bitmap cached = sAssetCache.get(CUSTOM_BG_KEY);
                if (cached != null && !cached.isRecycled()) return cached;
            }
            try {
                File f = getCustomBgFile(ctx);
                BitmapFactory.Options opts = new BitmapFactory.Options();
                opts.inPreferredConfig = Bitmap.Config.RGB_565;
                Bitmap bmp = BitmapFactory.decodeFile(f.getAbsolutePath(), opts);
                if (bmp != null) {
                    synchronized (sAssetCache) {
                        sAssetCache.put(CUSTOM_BG_KEY, bmp);
                    }
                    return bmp;
                }
            } catch (Throwable ignored) {}
        }
        return loadAssetBitmap(ctx, theme.bgAsset);
    }

    public static boolean saveCustomBgFromUri(Context ctx, Uri uri) {
        if (ctx == null || uri == null) return false;
        try {
            BitmapFactory.Options bounds = new BitmapFactory.Options();
            bounds.inJustDecodeBounds = true;
            try (InputStream in = ctx.getContentResolver().openInputStream(uri)) {
                if (in == null) return false;
                BitmapFactory.decodeStream(in, null, bounds);
            }
            if (bounds.outWidth <= 0 || bounds.outHeight <= 0) return false;
            int sample = 1;
            int maxDim = 1920;
            while ((bounds.outWidth / sample) > maxDim * 2 || (bounds.outHeight / sample) > maxDim * 2) {
                sample *= 2;
            }
            BitmapFactory.Options opts = new BitmapFactory.Options();
            opts.inSampleSize = sample;
            opts.inPreferredConfig = Bitmap.Config.RGB_565;
            Bitmap decoded;
            try (InputStream in = ctx.getContentResolver().openInputStream(uri)) {
                if (in == null) return false;
                decoded = BitmapFactory.decodeStream(in, null, opts);
            }
            if (decoded == null) return false;
            Bitmap finalBmp = decoded;
            int w = decoded.getWidth(), h = decoded.getHeight();
            if (w > maxDim || h > maxDim) {
                float scale = Math.min((float) maxDim / w, (float) maxDim / h);
                int nw = Math.max(64, Math.round(w * scale));
                int nh = Math.max(64, Math.round(h * scale));
                finalBmp = Bitmap.createScaledBitmap(decoded, nw, nh, true);
                if (finalBmp != decoded) decoded.recycle();
            }
            File dst = getCustomBgFile(ctx);
            File tmp = new File(ctx.getFilesDir(), "custom_launcher_bg.tmp");
            try (FileOutputStream fos = new FileOutputStream(tmp)) {
                finalBmp.compress(Bitmap.CompressFormat.JPEG, 90, fos);
            }
            if (dst.exists()) dst.delete();
            tmp.renameTo(dst);
            synchronized (sAssetCache) {
                sAssetCache.put(CUSTOM_BG_KEY, finalBmp);
            }
            return true;
        } catch (Throwable ignored) {
            return false;
        }
    }

    public static void clearCustomBg(Context ctx) {
        try { getCustomBgFile(ctx).delete(); } catch (Throwable ignored) {}
        synchronized (sAssetCache) {
            sAssetCache.remove(CUSTOM_BG_KEY);
        }
    }

    /** Fast API-28+ separable 3-pass box blur on a downscaled copy (< 3 ms on CPU, zero native deps). */
    public static Bitmap createBlurredBitmap(Bitmap src, int targetW, int radius) {
        if (src == null || src.isRecycled() || src.getWidth() <= 0 || src.getHeight() <= 0) return null;
        try {
            int w = Math.max(32, Math.min(targetW, src.getWidth()));
            int h = Math.max(18, Math.round(w * ((float) src.getHeight() / (float) src.getWidth())));
            Bitmap small = Bitmap.createScaledBitmap(src, w, h, true);
            Bitmap argb = (small.getConfig() == Bitmap.Config.ARGB_8888)
                ? small.copy(Bitmap.Config.ARGB_8888, true)
                : small.copy(Bitmap.Config.ARGB_8888, true);
            if (small != src) small.recycle();
            if (argb == null) return null;
            int[] pix = new int[w * h];
            int[] tmp = new int[w * h];
            argb.getPixels(pix, 0, w, 0, 0, w, h);
            int r = Math.max(1, Math.min(radius, 18));
            int div = r * 2 + 1;
            for (int pass = 0; pass < 3; pass++) {
                for (int y = 0; y < h; y++) {
                    int rowOff = y * w;
                    int rSum = 0, gSum = 0, bSum = 0;
                    for (int x = -r; x <= r; x++) {
                        int cx = Math.max(0, Math.min(w - 1, x));
                        int c = pix[rowOff + cx];
                        rSum += (c >> 16) & 0xFF;
                        gSum += (c >> 8) & 0xFF;
                        bSum += c & 0xFF;
                    }
                    for (int x = 0; x < w; x++) {
                        tmp[rowOff + x] = 0xFF000000 | ((rSum / div) << 16) | ((gSum / div) << 8) | (bSum / div);
                        int remX = Math.max(0, x - r);
                        int addX = Math.min(w - 1, x + r + 1);
                        int cRem = pix[rowOff + remX];
                        int cAdd = pix[rowOff + addX];
                        rSum += ((cAdd >> 16) & 0xFF) - ((cRem >> 16) & 0xFF);
                        gSum += ((cAdd >> 8) & 0xFF) - ((cRem >> 8) & 0xFF);
                        bSum += (cAdd & 0xFF) - (cRem & 0xFF);
                    }
                }
                for (int x = 0; x < w; x++) {
                    int rSum = 0, gSum = 0, bSum = 0;
                    for (int y = -r; y <= r; y++) {
                        int cy = Math.max(0, Math.min(h - 1, y));
                        int c = tmp[cy * w + x];
                        rSum += (c >> 16) & 0xFF;
                        gSum += (c >> 8) & 0xFF;
                        bSum += c & 0xFF;
                    }
                    for (int y = 0; y < h; y++) {
                        pix[y * w + x] = 0xFF000000 | ((rSum / div) << 16) | ((gSum / div) << 8) | (bSum / div);
                        int remY = Math.max(0, y - r);
                        int addY = Math.min(h - 1, y + r + 1);
                        int cRem = tmp[remY * w + x];
                        int cAdd = tmp[addY * w + x];
                        rSum += ((cAdd >> 16) & 0xFF) - ((cRem >> 16) & 0xFF);
                        gSum += ((cAdd >> 8) & 0xFF) - ((cRem >> 8) & 0xFF);
                        bSum += (cAdd & 0xFF) - (cRem & 0xFF);
                    }
                }
            }
            argb.setPixels(pix, 0, w, 0, 0, w, h);
            return argb;
        } catch (Throwable ignored) {
            return null;
        }
    }

    public static Bitmap loadAssetBitmap(Context ctx, String assetPath) {
        synchronized (sAssetCache) {
            Bitmap cached = sAssetCache.get(assetPath);
            if (cached != null && !cached.isRecycled()) return cached;
        }
        try (InputStream is = ctx.getAssets().open(assetPath)) {
            BitmapFactory.Options opts = new BitmapFactory.Options();
            if (assetPath != null && (assetPath.endsWith(".jpg") || assetPath.endsWith(".jpeg"))) {
                opts.inPreferredConfig = Bitmap.Config.RGB_565;
            }
            Bitmap bmp = BitmapFactory.decodeStream(is, null, opts);
            if (bmp != null) {
                synchronized (sAssetCache) {
                    sAssetCache.put(assetPath, bmp);
                }
            }
            return bmp;
        } catch (Throwable ignored) {
            return null;
        }
    }

    public GradientDrawable modalFrameBg(Context ctx) {
        GradientDrawable gd = new GradientDrawable();
        gd.setColor(panelBg);
        gd.setStroke(dp(ctx, 1.8f), frameBorder);
        gd.setCornerRadius(dp(ctx, 2f));
        return gd;
    }

    public GradientDrawable headerBg() {
        return new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM, new int[]{ headerTop, headerBot });
    }

    public Drawable wrapRipple(Drawable content, boolean accent) {
        int rCol = accent
            ? (isNeve ? 0x550284C7 : 0x6638BDF8)
            : (isNeve ? 0x330284C7 : 0x447DD3FC);
        return new RippleDrawable(ColorStateList.valueOf(rCol), content, null);
    }

    /** Crisp micro-scale + opacity visual press feedback so taps never feel dry or unresponsive. */
    public static void attachPressFeedback(final View v) {
        if (v == null) return;
        v.setOnTouchListener((view, ev) -> {
            if (!view.isEnabled()) return false;
            int a = ev.getActionMasked();
            if (a == MotionEvent.ACTION_DOWN) {
                view.animate().cancel();
                view.animate().scaleX(0.965f).scaleY(0.965f).alpha(0.84f).setDuration(55L).start();
            } else if (a == MotionEvent.ACTION_UP || a == MotionEvent.ACTION_CANCEL) {
                view.animate().cancel();
                view.animate().scaleX(1.0f).scaleY(1.0f).alpha(1.0f).setDuration(90L).start();
            }
            return false;
        });
    }

    public Drawable rowCardBg(Context ctx, boolean selected) {
        GradientDrawable gd = new GradientDrawable();
        gd.setColor(selected ? rowSelectedBg : rowBg);
        gd.setStroke(dp(ctx, selected ? 1.5f : 1f), selected ? frost : rowBorder);
        gd.setCornerRadius(dp(ctx, 2f));
        return wrapRipple(gd, selected);
    }

    public Drawable buttonBg(Context ctx, boolean primary, boolean disabled, boolean dangerStyle) {
        GradientDrawable gd = new GradientDrawable();
        gd.setColor(disabled ? (isNeve ? 0x55CBD5E1 : 0x551A222C) : rowBg);
        int stroke = disabled ? rowBorder : (dangerStyle ? danger : (primary ? frost : frameBorder));
        gd.setStroke(dp(ctx, 1.4f), stroke);
        gd.setCornerRadius(dp(ctx, 2f));
        return disabled ? gd : wrapRipple(gd, primary || dangerStyle);
    }

    public Button makeFooterButton(Context ctx, String label, boolean primary) {
        Button b = makeActionButton(ctx, label, primary, false);
        b.setMinHeight(dp(ctx, 24));
        b.setMinimumHeight(dp(ctx, 24));
        b.setMinWidth(dp(ctx, 76));
        b.setMinimumWidth(dp(ctx, 76));
        b.setTextSize(11f);
        b.setPadding(dp(ctx, 11), dp(ctx, 2), dp(ctx, 11), dp(ctx, 2));
        return b;
    }

    public Button makeActionButton(Context ctx, String label, boolean primary, boolean dangerStyle) {
        Button b = new Button(ctx);
        b.setText(LauncherI18n.t(ctx, label));
        b.setAllCaps(true);
        b.setTextSize(11.5f);
        b.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        b.setGravity(Gravity.CENTER);
        b.setMinWidth(dp(ctx, 84));
        b.setMinimumWidth(dp(ctx, 84));
        b.setMinHeight(dp(ctx, 29));
        b.setMinimumHeight(dp(ctx, 29));
        b.setPadding(dp(ctx, 12), dp(ctx, 3), dp(ctx, 12), dp(ctx, 3));
        styleActionButton(ctx, b, primary, false, dangerStyle);
        attachPressFeedback(b);
        return b;
    }

    public void styleActionButton(Context ctx, Button b, boolean primary, boolean disabled, boolean dangerStyle) {
        b.setEnabled(!disabled);
        b.setAlpha(disabled ? 0.42f : 1.0f);
        b.setTextColor(disabled ? muted : (dangerStyle ? danger : (primary ? frost : text)));
        b.setBackground(buttonBg(ctx, primary, disabled, dangerStyle));
    }

    public Button makeTabButton(Context ctx, String label, boolean active) {
        Button b = new Button(ctx);
        b.setText(LauncherI18n.t(ctx, label));
        b.setAllCaps(true);
        b.setTextSize(11.5f);
        b.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        b.setGravity(Gravity.CENTER);
        b.setMinWidth(dp(ctx, 96));
        b.setMinimumWidth(dp(ctx, 96));
        b.setMinHeight(dp(ctx, 30));
        b.setMinimumHeight(dp(ctx, 30));
        b.setPadding(dp(ctx, 12), dp(ctx, 4), dp(ctx, 12), dp(ctx, 4));
        styleTabButton(ctx, b, active);
        attachPressFeedback(b);
        return b;
    }

    public Button makeSubTabButton(Context ctx, String label, boolean active) {
        Button b = new Button(ctx);
        b.setText(LauncherI18n.t(ctx, label));
        b.setAllCaps(true);
        b.setTextSize(11f);
        b.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        b.setGravity(Gravity.CENTER);
        b.setMinWidth(dp(ctx, 86));
        b.setMinimumWidth(dp(ctx, 86));
        b.setMinHeight(dp(ctx, 26));
        b.setMinimumHeight(dp(ctx, 26));
        b.setPadding(dp(ctx, 12), dp(ctx, 2), dp(ctx, 12), dp(ctx, 2));
        styleTabButton(ctx, b, active);
        attachPressFeedback(b);
        return b;
    }

    public void styleSeekBar(SeekBar sb) {
        int blue = isNeve ? 0xFF0284C7 : 0xFF38BDF8;
        int trackBg = isNeve ? 0x44647D96 : 0x4494A3B8;
        sb.setProgressTintList(ColorStateList.valueOf(blue));
        sb.setThumbTintList(ColorStateList.valueOf(blue));
        sb.setProgressBackgroundTintList(ColorStateList.valueOf(trackBg));
    }

    public void styleCheckBox(CompoundButton cb) {
        int blue = isNeve ? 0xFF0284C7 : 0xFF38BDF8;
        int[][] states = new int[][]{
            new int[]{ android.R.attr.state_checked },
            new int[]{ -android.R.attr.state_checked }
        };
        int[] colors = new int[]{ blue, muted };
        cb.setButtonTintList(new ColorStateList(states, colors));
    }

    public void styleTabButton(Context ctx, Button b, boolean active) {
        GradientDrawable gd = new GradientDrawable();
        gd.setColor(active ? (isNeve ? 0xFFE0F2FE : 0xFF142434) : rowBg);
        gd.setStroke(dp(ctx, 1.5f), active ? frost : rowBorder);
        gd.setCornerRadius(dp(ctx, 2f));
        b.setBackground(wrapRipple(gd, active));
        b.setTextColor(active ? frost : muted);
    }
}
