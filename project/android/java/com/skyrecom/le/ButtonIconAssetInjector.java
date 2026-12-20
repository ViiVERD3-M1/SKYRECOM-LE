package com.skyrecom.le;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.util.Log;

import java.io.BufferedReader;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStreamReader;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.TreeMap;
import java.util.zip.Deflater;
import java.util.zip.Inflater;

/**
 * Clean-room Custom Button Icon Asset Generator & Injector for SKYRECOM LE.
 *
 * Inspired directly by SKYRECOM's Virtual Gamepad thin-line Nordic aesthetic & colors:
 *   - Xbox Green  #4CAF50 | Red #E53935 | Blue #2196F3 | Yellow/Gold #FBC02D
 *   - PlayStation Blue #4FA8FF (Cross) | Red #E53935 (Circle) | Pink #F06292 (Square) | Teal #26C6A0 (Triangle)
 *   - Nintendo Positional (South=B Red, East=A Green, West=Y Yellow, North=X Blue, L/R/ZL/ZR/-/+ )
 *   - Generic controllers automatically resolve to Xbox.
 *
 * All physical controllers are exposed to Skyrim as unified Xbox XInput controllers, so Skyrim
 * always loads 360_*.png.dds (Vanilla) and ButtonArt frames 271..281 (SkyUI). VFS transparently
 * redirects those reads to <GAME_ROOT>/SKYRECOM/Recomp/Cache/btn_icons/<theme>/ (zero writes in Data/).
 */
public final class ButtonIconAssetInjector {
    private static final String TAG = "SKYRECOM_ICONS";
    private static final String STAMP_VERSION = "v8_tag36_loose_racemenu";
    private static final String[] THEMES = { "xbox", "playstation", "nintendo" };

    /* Exact colors sampled from SKYRECOM Virtual Gamepad assets/ui/vbtn/default/abxy/ */
    private static final int COL_GREEN   = 0xFF4CAF50;
    private static final int COL_RED     = 0xFFE53935;
    private static final int COL_BLUE    = 0xFF2196F3;
    private static final int COL_YELLOW  = 0xFFFBC02D;
    private static final int COL_PS_X    = 0xFF4FA8FF;
    private static final int COL_PS_O    = 0xFFE53935;
    private static final int COL_PS_SQ   = 0xFFF06292;
    private static final int COL_PS_TRI  = 0xFF26C6A0;
    private static final int COL_SILVER  = 0xFFE2E8F0;
    private static final int COL_FILL    = 0xD80D1219;
    private static final int COL_GLYPH   = 0xFFFFFFFF;

    private enum GlyphKind { TEXT, PS_CROSS, PS_CIRCLE, PS_SQUARE, PS_TRIANGLE }

    private static final class IconSpec {
        final String fileName; /* e.g. "360_a.png.dds" */
        final int width;
        final int height;
        final boolean pill;
        final int ringColor;
        final GlyphKind kind;
        final String label;
        IconSpec(String fileName, int w, int h, boolean pill, int ringColor, GlyphKind kind, String label) {
            this.fileName = fileName;
            this.width = w;
            this.height = h;
            this.pill = pill;
            this.ringColor = ringColor;
            this.kind = kind;
            this.label = label;
        }
    }

    private ButtonIconAssetInjector() {}

    /**
     * Generates/verifies all 3 custom button icon asset packs (xbox, playstation, nintendo)
     * for BOTH Vanilla Skyrim (16 DDS icons) and SkyUI (buttonart.swf if installed).
     *
     * @return true if SkyUI is active, false for vanilla.
     */
    public static boolean prepareAllThemes(String gameRoot) {
        if (gameRoot == null || gameRoot.isEmpty()) return false;
        File rootDir = new File(gameRoot);
        if (!rootDir.isDirectory()) return false;

        boolean skyUiActive = isSkyUiActive(rootDir);
        File baseCacheDir = new File(rootDir, "SKYRECOM/Recomp/Cache/btn_icons");

        /* Prepare Vanilla 360_*.png.dds assets for all 3 themes */
        for (String theme : THEMES) {
            File themeDir = new File(baseCacheDir, theme);
            File ddsStamp = new File(themeDir, "dds.stamp");
            String wantDdsStamp = STAMP_VERSION + "|" + theme + "|16dds";
            if (!ddsStamp.isFile() || !wantDdsStamp.equals(readUtf8(ddsStamp))) {
                try {
                    if (!themeDir.isDirectory()) themeDir.mkdirs();
                    List<IconSpec> specs = buildThemeSpecs(theme);
                    for (IconSpec spec : specs) {
                        Bitmap bmp = renderIconBitmap(spec);
                        byte[] dds = encodeBgra8888Dds(bmp);
                        bmp.recycle();
                        writeAllBytes(new File(themeDir, spec.fileName), dds);
                    }
                    writeUtf8(ddsStamp, wantDdsStamp);
                    Log.i(TAG, "Generated " + specs.size() + " custom virtual-gamepad-style DDS icons for theme=" + theme);
                } catch (Throwable t) {
                    Log.w(TAG, "Failed generating DDS icons for theme=" + theme + ": " + t.getMessage());
                }
            }
        }

        /* Prepare SkyUI buttonart.swf patched with our custom icons for all 3 themes (if SkyUI active) */
        if (skyUiActive) {
            prepareSkyUiSwfForAllThemes(rootDir, baseCacheDir);
        } else {
            for (String theme : THEMES) {
                File swf = new File(new File(baseCacheDir, theme), "skyui_buttonart.swf");
                File st = new File(new File(baseCacheDir, theme), "skyui.stamp");
                if (swf.isFile()) swf.delete();
                if (st.isFile()) st.delete();
            }
        }

        /* Prepare Vanilla Skyrim menu SWFs (StatsMenu/Skills, StartMenu, TweenMenu, Lockpicking,
         * Book, SleepWait, Dialogue, Training — plus Inventory/Magic/Container/Barter/Gift/Crafting/Map
         * when SkyUI is NOT active, plus SkyUI quest_journal.swf & RaceMenu buttonart.swf) so EVERY
         * screen in the game shows the chosen button icons! */
        prepareVanillaSwfsForAllThemes(rootDir, baseCacheDir, skyUiActive);

        /* Prepare patched copies of any loose mod SWFs in Data/Interface/ (e.g. Scoped Bows'
         * hudmenu.swf, SkyHUD, Less Intrusive HUD, iHUD) into Cache/btn_icons/<theme>/loose/
         * without ever writing to Data/ and auto-cleaning stale entries when mods are removed. */
        prepareLooseModSwfsForAllThemes(rootDir, baseCacheDir);
        return skyUiActive;
    }

    public static boolean isSkyUiActive(File rootDir) {
        return SkyuiPsIconsPatcher.isSkyUiActive(rootDir);
    }

    private static List<IconSpec> buildThemeSpecs(String theme) {
        List<IconSpec> list = new ArrayList<>(16);
        if ("playstation".equals(theme)) {
            list.add(new IconSpec("360_a.png.dds",     64, 64, false, COL_PS_X,   GlyphKind.PS_CROSS,    ""));
            list.add(new IconSpec("360_b.png.dds",     64, 64, false, COL_PS_O,   GlyphKind.PS_CIRCLE,   ""));
            list.add(new IconSpec("360_x.png.dds",     64, 64, false, COL_PS_SQ,  GlyphKind.PS_SQUARE,   ""));
            list.add(new IconSpec("360_y.png.dds",     64, 64, false, COL_PS_TRI, GlyphKind.PS_TRIANGLE, ""));
            list.add(new IconSpec("360_lb.png.dds",    64, 64, true,  COL_SILVER, GlyphKind.TEXT, "L1"));
            list.add(new IconSpec("360_rb.png.dds",    64, 64, true,  COL_SILVER, GlyphKind.TEXT, "R1"));
            list.add(new IconSpec("360_lt.png.dds",    64, 64, true,  COL_SILVER, GlyphKind.TEXT, "L2"));
            list.add(new IconSpec("360_rt.png.dds",    64, 64, true,  COL_SILVER, GlyphKind.TEXT, "R2"));
            list.add(new IconSpec("360_l3.png.dds",    64, 64, false, COL_SILVER, GlyphKind.TEXT, "L3"));
            list.add(new IconSpec("360_r3.png.dds",    64, 64, false, COL_SILVER, GlyphKind.TEXT, "R3"));
            list.add(new IconSpec("360_ls.png.dds",    64, 64, false, COL_SILVER, GlyphKind.TEXT, "LS"));
            list.add(new IconSpec("360_rs.png.dds",    64, 64, false, COL_SILVER, GlyphKind.TEXT, "RS"));
            list.add(new IconSpec("360_back.png.dds", 128, 64, true,  COL_SILVER, GlyphKind.TEXT, "SHARE"));
            list.add(new IconSpec("360_start.png.dds",128, 64, true,  COL_SILVER, GlyphKind.TEXT, "OPTIONS"));
            list.add(new IconSpec("360_ltrt.png.dds", 128, 64, true,  COL_SILVER, GlyphKind.TEXT, "L2  R2"));
            list.add(new IconSpec("360_lbrb.png.dds", 128, 64, true,  COL_SILVER, GlyphKind.TEXT, "L1  R1"));
        } else if ("nintendo".equals(theme)) {
            /* Positional Xbox -> Nintendo Switch layout: South=B, East=A, West=Y, North=X */
            list.add(new IconSpec("360_a.png.dds",     64, 64, false, COL_RED,    GlyphKind.TEXT, "B"));
            list.add(new IconSpec("360_b.png.dds",     64, 64, false, COL_GREEN,  GlyphKind.TEXT, "A"));
            list.add(new IconSpec("360_x.png.dds",     64, 64, false, COL_YELLOW, GlyphKind.TEXT, "Y"));
            list.add(new IconSpec("360_y.png.dds",     64, 64, false, COL_BLUE,   GlyphKind.TEXT, "X"));
            list.add(new IconSpec("360_lb.png.dds",    64, 64, true,  COL_SILVER, GlyphKind.TEXT, "L"));
            list.add(new IconSpec("360_rb.png.dds",    64, 64, true,  COL_SILVER, GlyphKind.TEXT, "R"));
            list.add(new IconSpec("360_lt.png.dds",    64, 64, true,  COL_SILVER, GlyphKind.TEXT, "ZL"));
            list.add(new IconSpec("360_rt.png.dds",    64, 64, true,  COL_SILVER, GlyphKind.TEXT, "ZR"));
            list.add(new IconSpec("360_l3.png.dds",    64, 64, false, COL_SILVER, GlyphKind.TEXT, "L3"));
            list.add(new IconSpec("360_r3.png.dds",    64, 64, false, COL_SILVER, GlyphKind.TEXT, "R3"));
            list.add(new IconSpec("360_ls.png.dds",    64, 64, false, COL_SILVER, GlyphKind.TEXT, "LS"));
            list.add(new IconSpec("360_rs.png.dds",    64, 64, false, COL_SILVER, GlyphKind.TEXT, "RS"));
            list.add(new IconSpec("360_back.png.dds", 128, 64, true,  COL_SILVER, GlyphKind.TEXT, "−"));
            list.add(new IconSpec("360_start.png.dds",128, 64, true,  COL_SILVER, GlyphKind.TEXT, "+"));
            list.add(new IconSpec("360_ltrt.png.dds", 128, 64, true,  COL_SILVER, GlyphKind.TEXT, "ZL  ZR"));
            list.add(new IconSpec("360_lbrb.png.dds", 128, 64, true,  COL_SILVER, GlyphKind.TEXT, "L  R"));
        } else {
            /* Xbox (and Generic controllers) */
            list.add(new IconSpec("360_a.png.dds",     64, 64, false, COL_GREEN,  GlyphKind.TEXT, "A"));
            list.add(new IconSpec("360_b.png.dds",     64, 64, false, COL_RED,    GlyphKind.TEXT, "B"));
            list.add(new IconSpec("360_x.png.dds",     64, 64, false, COL_BLUE,   GlyphKind.TEXT, "X"));
            list.add(new IconSpec("360_y.png.dds",     64, 64, false, COL_YELLOW, GlyphKind.TEXT, "Y"));
            list.add(new IconSpec("360_lb.png.dds",    64, 64, true,  COL_SILVER, GlyphKind.TEXT, "LB"));
            list.add(new IconSpec("360_rb.png.dds",    64, 64, true,  COL_SILVER, GlyphKind.TEXT, "RB"));
            list.add(new IconSpec("360_lt.png.dds",    64, 64, true,  COL_SILVER, GlyphKind.TEXT, "LT"));
            list.add(new IconSpec("360_rt.png.dds",    64, 64, true,  COL_SILVER, GlyphKind.TEXT, "RT"));
            list.add(new IconSpec("360_l3.png.dds",    64, 64, false, COL_SILVER, GlyphKind.TEXT, "L3"));
            list.add(new IconSpec("360_r3.png.dds",    64, 64, false, COL_SILVER, GlyphKind.TEXT, "R3"));
            list.add(new IconSpec("360_ls.png.dds",    64, 64, false, COL_SILVER, GlyphKind.TEXT, "LS"));
            list.add(new IconSpec("360_rs.png.dds",    64, 64, false, COL_SILVER, GlyphKind.TEXT, "RS"));
            list.add(new IconSpec("360_back.png.dds", 128, 64, true,  COL_SILVER, GlyphKind.TEXT, "BACK"));
            list.add(new IconSpec("360_start.png.dds",128, 64, true,  COL_SILVER, GlyphKind.TEXT, "START"));
            list.add(new IconSpec("360_ltrt.png.dds", 128, 64, true,  COL_SILVER, GlyphKind.TEXT, "LT  RT"));
            list.add(new IconSpec("360_lbrb.png.dds", 128, 64, true,  COL_SILVER, GlyphKind.TEXT, "LB  RB"));
        }
        return list;
    }

    /** Renders a crisp virtual-gamepad-inspired button medallion with thin glowing ring & glyph. */
    private static Bitmap renderIconBitmap(IconSpec spec) {
        Bitmap bmp = Bitmap.createBitmap(spec.width, spec.height, Bitmap.Config.ARGB_8888);
        Canvas cv = new Canvas(bmp);
        cv.drawColor(Color.TRANSPARENT);

        float w = spec.width;
        float h = spec.height;
        float pad = 4.5f;
        float strokeW = 3.8f;

        /* Subtle outer glow matching Virtual Gamepad ring aesthetic */
        Paint glowPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        glowPaint.setStyle(Paint.Style.STROKE);
        glowPaint.setStrokeWidth(strokeW + 2.4f);
        glowPaint.setColor((spec.ringColor & 0x00FFFFFF) | 0x44000000);

        /* Dark translucent obsidian glass fill so icon pops over snow AND dark UI */
        Paint fillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        fillPaint.setStyle(Paint.Style.FILL);
        fillPaint.setColor(COL_FILL);

        /* Crisp thin colored outer ring (exact Virtual Gamepad color) */
        Paint ringPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        ringPaint.setStyle(Paint.Style.STROKE);
        ringPaint.setStrokeWidth(strokeW);
        ringPaint.setColor(spec.ringColor);

        if (spec.pill || spec.width > spec.height) {
            RectF rf = new RectF(pad, pad + 4f, w - pad, h - pad - 4f);
            float rx = (rf.height()) * 0.44f;
            cv.drawRoundRect(rf, rx, rx, fillPaint);
            cv.drawRoundRect(rf, rx, rx, glowPaint);
            cv.drawRoundRect(rf, rx, rx, ringPaint);
        } else {
            float cx = w * 0.5f;
            float cy = h * 0.5f;
            float r = Math.min(w, h) * 0.5f - pad;
            cv.drawCircle(cx, cy, r, fillPaint);
            cv.drawCircle(cx, cy, r, glowPaint);
            cv.drawCircle(cx, cy, r, ringPaint);
        }

        /* Centered crisp glyph */
        float cx = w * 0.5f;
        float cy = h * 0.5f;
        if (spec.kind == GlyphKind.TEXT) {
            Paint tp = new Paint(Paint.ANTI_ALIAS_FLAG);
            tp.setColor(COL_GLYPH);
            tp.setTextAlign(Paint.Align.CENTER);
            tp.setTypeface(Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD));
            int len = spec.label.length();
            float ts;
            if (spec.width > spec.height) {
                ts = (len >= 6) ? 21f : (len >= 4 ? 24f : 34f);
            } else {
                ts = (len == 1) ? 33f : (len == 2 ? 25f : 20f);
            }
            tp.setTextSize(ts);
            Paint.FontMetrics fm = tp.getFontMetrics();
            float baseline = cy - (fm.ascent + fm.descent) * 0.5f;
            cv.drawText(spec.label, cx, baseline, tp);
        } else {
            Paint gp = new Paint(Paint.ANTI_ALIAS_FLAG);
            gp.setStyle(Paint.Style.STROKE);
            gp.setStrokeWidth(4.2f);
            gp.setStrokeCap(Paint.Cap.ROUND);
            gp.setStrokeJoin(Paint.Join.ROUND);
            gp.setColor(COL_GLYPH);
            float d = 12.0f;
            if (spec.kind == GlyphKind.PS_CROSS) {
                cv.drawLine(cx - d, cy - d, cx + d, cy + d, gp);
                cv.drawLine(cx + d, cy - d, cx - d, cy + d, gp);
            } else if (spec.kind == GlyphKind.PS_CIRCLE) {
                cv.drawCircle(cx, cy, d + 1.2f, gp);
            } else if (spec.kind == GlyphKind.PS_SQUARE) {
                cv.drawRect(cx - d, cy - d, cx + d, cy + d, gp);
            } else if (spec.kind == GlyphKind.PS_TRIANGLE) {
                Path tri = new Path();
                tri.moveTo(cx, cy - d - 2.0f);
                tri.lineTo(cx + d + 2.0f, cy + d);
                tri.lineTo(cx - d - 2.0f, cy + d);
                tri.close();
                cv.drawPath(tri, gp);
            }
        }
        return bmp;
    }

    /** Encodes an ARGB_8888 Bitmap into a standard 32-bit uncompressed BGRA8888 DDS (D3DFMT_A8R8G8B8). */
    private static byte[] encodeBgra8888Dds(Bitmap bmp) {
        int w = bmp.getWidth();
        int h = bmp.getHeight();
        int[] px = new int[w * h];
        bmp.getPixels(px, 0, w, 0, 0, w, h);

        byte[] out = new byte[128 + w * h * 4];
        out[0] = 'D'; out[1] = 'D'; out[2] = 'S'; out[3] = ' ';
        writeU32le(out, 4, 124);                       /* dwSize */
        writeU32le(out, 8, 0x0000100F);                /* CAPS | HEIGHT | WIDTH | PITCH | PIXELFORMAT */
        writeU32le(out, 12, h);                        /* dwHeight */
        writeU32le(out, 16, w);                        /* dwWidth */
        writeU32le(out, 20, w * 4);                    /* dwPitchOrLinearSize */
        writeU32le(out, 28, 1);                        /* dwMipMapCount */
        /* DDS_PIXELFORMAT (offset 76, size 32) */
        writeU32le(out, 76, 32);                       /* pf.dwSize */
        writeU32le(out, 80, 0x41);                     /* DDPF_RGB | DDPF_ALPHAPIXELS */
        writeU32le(out, 88, 32);                       /* dwRGBBitCount */
        writeU32le(out, 92, 0x00FF0000);               /* RMask */
        writeU32le(out, 96, 0x0000FF00);               /* GMask */
        writeU32le(out, 100, 0x000000FF);              /* BMask */
        writeU32le(out, 104, 0xFF000000);              /* AMask */
        writeU32le(out, 108, 0x00001000);              /* DDSCAPS_TEXTURE */

        int o = 128;
        for (int argb : px) {
            out[o++] = (byte) (argb & 0xFF);           /* B */
            out[o++] = (byte) ((argb >>> 8) & 0xFF);   /* G */
            out[o++] = (byte) ((argb >>> 16) & 0xFF);  /* R */
            out[o++] = (byte) ((argb >>> 24) & 0xFF);  /* A */
        }
        return out;
    }

    /* =========================================================================
     * SkyUI buttonart.swf Custom Icon Injection (frames 270..281: Start..RT)
     * ========================================================================= */
    private static final String[] SKYUI_FRAME_270_TO_281_FILES = {
        "360_start.png.dds", /* 270 */
        "360_back.png.dds",  /* 271 */
        "360_l3.png.dds",    /* 272 */
        "360_r3.png.dds",    /* 273 */
        "360_lb.png.dds",    /* 274 */
        "360_rb.png.dds",    /* 275 */
        "360_a.png.dds",     /* 276 */
        "360_b.png.dds",     /* 277 */
        "360_x.png.dds",     /* 278 */
        "360_y.png.dds",     /* 279 */
        "360_lt.png.dds",    /* 280 */
        "360_rt.png.dds"     /* 281 */
    };

    private static void prepareSkyUiSwfForAllThemes(File rootDir, File baseCacheDir) {
        File dataDir = findChildCaseInsensitive(rootDir, "Data");
        if (dataDir == null || !dataDir.isDirectory()) return;
        File looseSwf = findPathCaseInsensitive(dataDir, "Interface", "skyui", "buttonart.swf");
        File skyUiBsa = findChildCaseInsensitive(dataDir, "SkyUI.bsa");
        File srcFile = (looseSwf != null && looseSwf.isFile()) ? looseSwf : skyUiBsa;
        if (srcFile == null || !srcFile.isFile()) return;

        String baseStamp = STAMP_VERSION + "|" + srcFile.getAbsolutePath() + "|" + srcFile.length() + "|" + srcFile.lastModified();
        boolean anyNeeded = false;
        for (String theme : THEMES) {
            File tdir = new File(baseCacheDir, theme);
            File swf = new File(tdir, "skyui_buttonart.swf");
            File st = new File(tdir, "skyui.stamp");
            if (!swf.isFile() || !st.isFile() || !(baseStamp + "|" + theme).equals(readUtf8(st))) {
                anyNeeded = true;
                break;
            }
        }
        if (!anyNeeded) return;

        try {
            byte[] srcSwf = (srcFile == looseSwf)
                ? readAllBytes(looseSwf)
                : extractFileFromBsa104(skyUiBsa, "interface\\skyui\\buttonart.swf");
            if (srcSwf == null || srcSwf.length < 32) return;

            for (String theme : THEMES) {
                File tdir = new File(baseCacheDir, theme);
                if (!tdir.isDirectory()) tdir.mkdirs();
                byte[] patched = injectCustomIconsIntoSkyUiSwf(srcSwf, theme);
                if (patched != null && patched.length >= 128) {
                    writeAllBytes(new File(tdir, "skyui_buttonart.swf"), patched);
                    writeUtf8(new File(tdir, "skyui.stamp"), baseStamp + "|" + theme);
                    Log.i(TAG, "Injected custom SkyUI buttonart.swf (" + patched.length + " B) for theme=" + theme);
                }
            }
        } catch (Throwable t) {
            Log.w(TAG, "SkyUI custom buttonart injection skipped: " + t.getMessage());
        }
    }

    private static final class SwfTag {
        final int type;
        final byte[] data;
        SwfTag(int type, byte[] data) { this.type = type; this.data = data; }
    }

    private static byte[] injectCustomIconsIntoSkyUiSwf(byte[] swfBytes, String theme) throws Exception {
        if (swfBytes.length < 16) return null;
        boolean isGfx = (swfBytes[1] == 'F' && swfBytes[2] == 'X');
        byte[] raw;
        if ((swfBytes[0] == 'C' && swfBytes[1] == 'W' && swfBytes[2] == 'S') ||
            (swfBytes[0] == 'C' && swfBytes[1] == 'F' && swfBytes[2] == 'X')) {
            int fullLen = u32le(swfBytes, 4);
            if (fullLen < 16 || fullLen > 8 * 1024 * 1024) return null;
            byte[] body = inflateZlib(Arrays.copyOfRange(swfBytes, 8, swfBytes.length), fullLen - 8);
            raw = new byte[8 + body.length];
            raw[0] = 'F'; raw[1] = 'W'; raw[2] = 'S'; raw[3] = swfBytes[3];
            writeU32le(raw, 4, raw.length);
            System.arraycopy(body, 0, raw, 8, body.length);
        } else if (swfBytes[0] == 'F' && swfBytes[1] == 'W' && swfBytes[2] == 'S') {
            raw = swfBytes;
        } else {
            return null;
        }

        int nbits = (raw[8] & 0xFF) >> 3;
        int hdrEnd = 8 + ((5 + 4 * nbits + 7) / 8) + 4;
        if (hdrEnd >= raw.length) return null;

        List<SwfTag> topTags = parseSwfTags(raw, hdrEnd);
        int btnSpriteId = -1;
        int fallbackSpriteId = -1;
        int fallbackSpriteFrames = 0;
        int maxCharId = 100;
        Map<Integer, int[]> shapeBoundsMap = new HashMap<>();
        Map<Integer, byte[]> spriteTagsMap = new HashMap<>();
        for (SwfTag t : topTags) {
            if (t.data.length >= 2 && isCharacterDefiningTag(t.type)) {
                int cid = u16le(t.data, 0);
                if (cid > maxCharId) maxCharId = cid;
                if ((t.type == 2 || t.type == 22 || t.type == 32 || t.type == 83) && t.data.length >= 4) {
                    int[] rect = readSwfRect(t.data, 2);
                    if (rect != null) shapeBoundsMap.put(cid, rect);
                }
                if (t.type == 39 && t.data.length >= 4) {
                    spriteTagsMap.put(cid, t.data);
                    int fc = u16le(t.data, 2);
                    if (fc >= 281 && fc > fallbackSpriteFrames) {
                        fallbackSpriteFrames = fc;
                        fallbackSpriteId = cid;
                    }
                }
            }
            if (t.type == 56 && t.data.length >= 2) {
                int cnt = u16le(t.data, 0);
                int ep = 2;
                for (int i = 0; i < cnt && ep + 2 <= t.data.length; i++) {
                    int cid = u16le(t.data, ep); ep += 2;
                    int z = ep;
                    while (z < t.data.length && t.data[z] != 0) z++;
                    String nm = new String(t.data, ep, z - ep, StandardCharsets.ISO_8859_1);
                    ep = z + 1;
                    if ("ButtonArt".equalsIgnoreCase(nm)) { btnSpriteId = cid; break; }
                }
            }
        }
        if (btnSpriteId < 0) btnSpriteId = fallbackSpriteId;
        if (btnSpriteId < 0 || maxCharId > 60000) return null;

        byte[] btnSpriteData = spriteTagsMap.get(btnSpriteId);
        /* Measure fallback ButtonArt icon bounds from frame 276 (360_a) using full recursive
         * union bounds (resolving nested DefineSprites + PlaceObject2/3 MATRIX transforms). */
        int baseXMin = 1, baseYMin = 1, baseTargetH = 520;
        if (btnSpriteData != null) {
            int[] measured276 = measureSpriteFrameUnionBounds(btnSpriteData, 276, shapeBoundsMap, spriteTagsMap, 0);
            if (measured276 != null) {
                int mh = measured276[3] - measured276[2];
                if (mh >= 100 && mh <= 4000) {
                    baseXMin = measured276[0];
                    baseYMin = measured276[2];
                    baseTargetH = mh;
                }
            }
        }

        /* Map IconSpec by fileName for quick lookup */
        Map<String, IconSpec> specMap = new HashMap<>();
        for (IconSpec sp : buildThemeSpecs(theme)) specMap.put(sp.fileName, sp);

        /* Allocate 12 pure-vector DefineShape3 icons (frames 270..281, zero DefineBitsLossless2 dependency ->
         * 100% Scaleform GFx 3.3 compatible, razor-sharp at every resolution, clockwise FillStyle1). */
        int[] injectedShapeIds = new int[12];
        List<SwfTag> injectedDefs = new ArrayList<>(12);
        int nextId = maxCharId + 16;
        for (int i = 0; i < 12; i++) {
            IconSpec sp = specMap.get(SKYUI_FRAME_270_TO_281_FILES[i]);
            if (sp == null) return null;
            int shpId = nextId++;
            injectedShapeIds[i] = shpId;

            int xMin = baseXMin;
            int yMin = baseYMin;
            int targetH = baseTargetH;
            int[] fm = (btnSpriteData != null)
                ? measureSpriteFrameUnionBounds(btnSpriteData, 270 + i, shapeBoundsMap, spriteTagsMap, 0)
                : null;
            if (fm != null) {
                int mh = fm[3] - fm[2];
                if (mh >= 100 && mh <= 4000) {
                    xMin = fm[0];
                    yMin = fm[2];
                    targetH = mh;
                }
            }
            boolean isWide = (sp.width > sp.height);
            int targetW = isWide ? Math.round(targetH * 1.48f) : targetH;
            if (fm != null) {
                int mw = fm[1] - fm[0];
                if (isWide && mw >= targetH && mw <= targetH * 3) {
                    targetW = mw;
                } else if (!isWide && mw >= targetH / 2 && mw <= targetH * 2) {
                    xMin = (fm[0] + fm[1] - targetW) / 2;
                }
            }
            injectedDefs.add(new SwfTag(32, buildVectorDefineShape3(
                shpId, sp, xMin, yMin, xMin + targetW, yMin + targetH)));
        }

        ByteArrayOutputStream outBody = new ByteArrayOutputStream(raw.length + 65536);
        outBody.write(raw, 8, hdrEnd - 8);

        boolean patchedSprite = false;
        for (SwfTag t : topTags) {
            if (t.type == 39 && t.data.length >= 4 && u16le(t.data, 0) == btnSpriteId) {
                /* Emit our 22 new character definitions immediately BEFORE ButtonArt DefineSprite */
                for (SwfTag def : injectedDefs) writeSwfTag(outBody, def.type, def.data);

                int sid = u16le(t.data, 0);
                int frameCount = u16le(t.data, 2);
                if (frameCount < 281) return null;

                List<SwfTag> subTags = parseSwfTags(t.data, 4);
                @SuppressWarnings("unchecked")
                List<SwfTag>[] perFrame = new List[frameCount + 1];
                for (int f = 1; f <= frameCount; f++) perFrame[f] = new ArrayList<>();
                int cf = 1;
                for (SwfTag st : subTags) {
                    if (st.type == 1) cf++;
                    else if (st.type == 0) break;
                    else if (cf >= 1 && cf <= frameCount) perFrame[cf].add(st);
                }

                @SuppressWarnings("unchecked")
                TreeMap<Integer, byte[]>[] snaps = new TreeMap[frameCount + 1];
                TreeMap<Integer, byte[]> disp = new TreeMap<>();
                for (int f = 1; f <= frameCount; f++) {
                    for (SwfTag st : perFrame[f]) {
                        if (st.type == 26 && st.data.length >= 3) {
                            int flags = st.data[0] & 0xFF;
                            int depth = u16le(st.data, 1);
                            boolean hasMove = (flags & 1) != 0;
                            boolean hasChar = (flags & 2) != 0;
                            if (!(hasMove && !hasChar)) {
                                byte[] norm = st.data.clone();
                                norm[0] = (byte) (flags & ~1);
                                disp.put(depth, norm);
                            }
                        } else if (st.type == 28 && st.data.length >= 2) {
                            disp.remove(u16le(st.data, 0));
                        }
                    }
                    snaps[f] = new TreeMap<>(disp);
                }

                ByteArrayOutputStream subOut = new ByteArrayOutputStream(t.data.length + 2048);
                writeU16le(subOut, sid);
                writeU16le(subOut, frameCount);
                for (int f = 1; f <= frameCount; f++) {
                    if (f >= 270 && f <= 281) {
                        for (SwfTag st : perFrame[f]) {
                            if (st.type != 26 && st.type != 28) writeSwfTag(subOut, st.type, st.data);
                        }
                        if (f == 270) {
                            for (int d : snaps[269].keySet()) writeSwfTag(subOut, 28, u16bytes(d));
                        } else {
                            writeSwfTag(subOut, 28, u16bytes(1));
                        }
                        /* Place our custom DefineShape3 at depth 1 (Flags=0x02 HasCharacter) */
                        byte[] place = new byte[5];
                        place[0] = 0x02;
                        place[1] = 1; place[2] = 0; /* depth = 1 */
                        int shpId = injectedShapeIds[f - 270];
                        place[3] = (byte) (shpId & 0xFF);
                        place[4] = (byte) ((shpId >> 8) & 0xFF);
                        writeSwfTag(subOut, 26, place);
                    } else if (f == 282) {
                        for (SwfTag st : perFrame[f]) {
                            if (st.type != 26 && st.type != 28) writeSwfTag(subOut, st.type, st.data);
                        }
                        writeSwfTag(subOut, 28, u16bytes(1));
                        for (Map.Entry<Integer, byte[]> e : snaps[282].entrySet()) {
                            writeSwfTag(subOut, 26, e.getValue());
                        }
                    } else {
                        for (SwfTag st : perFrame[f]) writeSwfTag(subOut, st.type, st.data);
                    }
                    writeSwfTag(subOut, 1, new byte[0]);
                }
                writeSwfTag(subOut, 0, new byte[0]);
                writeSwfTag(outBody, 39, subOut.toByteArray());
                patchedSprite = true;
            } else {
                writeSwfTag(outBody, t.type, t.data);
            }
        }
        if (!patchedSprite) return null;

        byte[] bodyBytes = outBody.toByteArray();
        byte[] result = new byte[8 + bodyBytes.length];
        result[0] = (byte) (isGfx ? 'G' : 'F');
        result[1] = (byte) (isGfx ? 'F' : 'W');
        result[2] = (byte) (isGfx ? 'X' : 'S');
        result[3] = (byte) Math.max(8, raw[3] & 0xFF);
        writeU32le(result, 4, result.length);
        System.arraycopy(bodyBytes, 0, result, 8, bodyBytes.length);
        return result;
    }

    /* =========================================================================
     * Vanilla & SkyUI Menu SWF/GFX 360_* Sprite Patcher
     * Resolves EVERY menu in canonical Skyrim BSA load order:
     *   SkyUI.bsa (for SkyUI-owned menus) -> Update.bsa (1.9.32!) -> Skyrim - Interface.bsa
     * Also patches Scaleform exported .gfx files (tutorialmenu.gfx, hudmenu.gfx,
     * textentry.gfx, racesex_menu.gfx, quest_journal.gfx) preserving 'GFX' magic!
     * ========================================================================= */
    private static final String[] ALWAYS_VANILLA_MENUS = {
        "statsmenu.swf",
        "startmenu.swf",
        "tweenmenu.swf",
        "lockpickingmenu.swf",
        "bookmenu.swf",
        "sleepwaitmenu.swf",
        "dialoguemenu.swf",
        "trainingmenu.swf"
    };

    private static final String[] NON_SKYUI_VANILLA_MENUS = {
        "inventorymenu.swf",
        "magicmenu.swf",
        "containermenu.swf",
        "bartermenu.swf",
        "giftmenu.swf",
        "craftingmenu.swf",
        "map.swf"
    };

    private static final String[] SKYUI_ROOT_MENUS_WITH_360 = {
        "quest_journal.swf",
        "craftingmenu.swf"
    };

    private static final String[] SKYUI_SUBDIR_SWFS_WITH_360 = {
        "itemcard.swf",
        "inventorylists.swf"
    };

    private static final String[] EXPORTED_GFX_MENUS = {
        "tutorialmenu.gfx",
        "hudmenu.gfx",
        "textentry.gfx",
        "racesex_menu.gfx"
    };

    private static byte[] extractFromBsasInOrder(String internalPath, File... bsas) {
        for (File bsa : bsas) {
            if (bsa == null || !bsa.isFile()) continue;
            try {
                byte[] bytes = extractFileFromBsa104(bsa, internalPath);
                if (bytes != null && bytes.length >= 32) return bytes;
            } catch (Throwable ignored) {}
        }
        return null;
    }

    private static void prepareVanillaSwfsForAllThemes(File rootDir, File baseCacheDir, boolean skyUiActive) {
        File dataDir = findChildCaseInsensitive(rootDir, "Data");
        if (dataDir == null || !dataDir.isDirectory()) return;
        File ifaceBsa = findChildCaseInsensitive(dataDir, "Skyrim - Interface.bsa");
        if (ifaceBsa == null || !ifaceBsa.isFile()) return;
        File updateBsa = findChildCaseInsensitive(dataDir, "Update.bsa");
        File skyUiBsa = skyUiActive ? findChildCaseInsensitive(dataDir, "SkyUI.bsa") : null;
        File raceMenuLooseExp = findPathCaseInsensitive(dataDir, "Interface", "exported", "racesex_menu.swf");
        File raceMenuLooseRoot = findPathCaseInsensitive(dataDir, "Interface", "racesex_menu.swf");
        File raceMenuLooseBtnArt = findPathCaseInsensitive(dataDir, "Interface", "racemenu", "buttonart.swf");
        File raceMenuBsa = findChildCaseInsensitive(dataDir, "RaceMenu.bsa");
        File raceMenuSrcFile = (raceMenuLooseBtnArt != null && raceMenuLooseBtnArt.isFile()) ? raceMenuLooseBtnArt
            : ((raceMenuLooseExp != null && raceMenuLooseExp.isFile()) ? raceMenuLooseExp
            : ((raceMenuLooseRoot != null && raceMenuLooseRoot.isFile()) ? raceMenuLooseRoot
            : ((raceMenuBsa != null && raceMenuBsa.isFile()) ? raceMenuBsa : null)));
        boolean raceMenuActive = (raceMenuSrcFile != null);

        List<String> targetVanillaMenus = new ArrayList<>(ALWAYS_VANILLA_MENUS.length + NON_SKYUI_VANILLA_MENUS.length);
        for (String m : ALWAYS_VANILLA_MENUS) targetVanillaMenus.add(m);
        if (!skyUiActive) {
            for (String m : NON_SKYUI_VANILLA_MENUS) targetVanillaMenus.add(m);
        }

        String baseStamp = STAMP_VERSION + "|skyui=" + (skyUiActive ? "1" : "0")
            + "|iface=" + ifaceBsa.length() + ":" + ifaceBsa.lastModified()
            + "|upd=" + (updateBsa != null && updateBsa.isFile() ? (updateBsa.length() + ":" + updateBsa.lastModified()) : "0")
            + "|skyuiBsa=" + (skyUiBsa != null && skyUiBsa.isFile() ? (skyUiBsa.length() + ":" + skyUiBsa.lastModified()) : "0")
            + "|rm=" + (raceMenuSrcFile != null ? (raceMenuSrcFile.getName() + ":" + raceMenuSrcFile.length() + ":" + raceMenuSrcFile.lastModified()) : "0");
        boolean anyNeeded = false;
        for (String theme : THEMES) {
            File vdir = new File(new File(baseCacheDir, theme), "vanilla");
            File st = new File(vdir, "vanilla.stamp");
            if (!st.isFile() || !(baseStamp + "|" + theme).equals(readUtf8(st))) {
                anyNeeded = true;
                break;
            }
        }
        if (!anyNeeded) return;

        /* Clean stale menus that conflict with current SkyUI active state */
        for (String theme : THEMES) {
            File themeDir = new File(baseCacheDir, theme);
            File vdir = new File(themeDir, "vanilla");
            File sdir = new File(themeDir, "skyui");
            File edir = new File(themeDir, "exported");
            if (skyUiActive) {
                if (vdir.isDirectory()) {
                    for (String m : NON_SKYUI_VANILLA_MENUS) {
                        File f = new File(vdir, m);
                        if (f.isFile()) f.delete();
                    }
                }
                if (edir.isDirectory()) {
                    File qg = new File(edir, "quest_journal.gfx");
                    if (qg.isFile()) qg.delete();
                }
            } else {
                if (vdir.isDirectory()) {
                    File qj = new File(vdir, "quest_journal.swf");
                    if (qj.isFile()) qj.delete();
                }
                if (sdir.isDirectory()) {
                    for (String m : SKYUI_SUBDIR_SWFS_WITH_360) {
                        File f = new File(sdir, m);
                        if (f.isFile()) f.delete();
                    }
                }
            }
        }

        int patchedCount = 0;
        /* 1. Vanilla menus: ALWAYS prefer Update.bsa (Skyrim 1.9.32, e.g. Legendary Skills statsmenu.swf!)
         *    over Skyrim - Interface.bsa (Skyrim 1.0)! */
        for (String menuName : targetVanillaMenus) {
            byte[] srcSwf = extractFromBsasInOrder("interface\\" + menuName, updateBsa, ifaceBsa);
            if (srcSwf == null) continue;
            for (String theme : THEMES) {
                try {
                    byte[] patched = injectCustomIconsIntoVanillaSwf(srcSwf, theme);
                    if (patched != null && patched.length >= 128) {
                        File vdir = new File(new File(baseCacheDir, theme), "vanilla");
                        if (!vdir.isDirectory()) vdir.mkdirs();
                        writeAllBytes(new File(vdir, menuName), patched);
                        patchedCount++;
                    }
                } catch (Throwable t) {
                    Log.w(TAG, "Vanilla SWF patch skipped for " + menuName + " (" + theme + "): " + t.getMessage());
                }
            }
        }

        /* 2. SkyUI-owned menus that also embed 360_* sprites (quest_journal.swf, craftingmenu.swf,
         *    skyui/itemcard.swf, skyui/inventorylists.swf) */
        if (skyUiActive && skyUiBsa != null && skyUiBsa.isFile()) {
            for (String menuName : SKYUI_ROOT_MENUS_WITH_360) {
                byte[] srcSwf = extractFromBsasInOrder("interface\\" + menuName, skyUiBsa);
                if (srcSwf == null) continue;
                for (String theme : THEMES) {
                    try {
                        byte[] patched = injectCustomIconsIntoVanillaSwf(srcSwf, theme);
                        if (patched != null && patched.length >= 128) {
                            File vdir = new File(new File(baseCacheDir, theme), "vanilla");
                            if (!vdir.isDirectory()) vdir.mkdirs();
                            writeAllBytes(new File(vdir, menuName), patched);
                            patchedCount++;
                        }
                    } catch (Throwable t) {
                        Log.w(TAG, "SkyUI root SWF patch skipped for " + menuName + " (" + theme + "): " + t.getMessage());
                    }
                }
            }
            for (String subSwf : SKYUI_SUBDIR_SWFS_WITH_360) {
                byte[] srcSwf = extractFromBsasInOrder("interface\\skyui\\" + subSwf, skyUiBsa);
                if (srcSwf == null) continue;
                for (String theme : THEMES) {
                    try {
                        byte[] patched = injectCustomIconsIntoVanillaSwf(srcSwf, theme);
                        if (patched != null && patched.length >= 128) {
                            File sdir = new File(new File(baseCacheDir, theme), "skyui");
                            if (!sdir.isDirectory()) sdir.mkdirs();
                            writeAllBytes(new File(sdir, subSwf), patched);
                            patchedCount++;
                        }
                    } catch (Throwable t) {
                        Log.w(TAG, "SkyUI subdir SWF patch skipped for " + subSwf + " (" + theme + "): " + t.getMessage());
                    }
                }
            }
        }

        /* 3. Scaleform exported .gfx menus (tutorialmenu.gfx, hudmenu.gfx, textentry.gfx,
         *    racesex_menu.gfx when RaceMenu is not installed, plus quest_journal.gfx when vanilla)
         *    -> Update.bsa first, then Interface.bsa */
        List<String> targetGfx = new ArrayList<>(EXPORTED_GFX_MENUS.length + 1);
        for (String g : EXPORTED_GFX_MENUS) {
            if (raceMenuActive && "racesex_menu.gfx".equalsIgnoreCase(g)) continue;
            targetGfx.add(g);
        }
        if (!skyUiActive) targetGfx.add("quest_journal.gfx");
        for (String gfxName : targetGfx) {
            byte[] srcGfx = extractFromBsasInOrder("interface\\exported\\" + gfxName, updateBsa, ifaceBsa);
            if (srcGfx == null) continue;
            for (String theme : THEMES) {
                try {
                    byte[] patched = injectCustomIconsIntoVanillaSwf(srcGfx, theme);
                    if (patched != null && patched.length >= 128) {
                        File edir = new File(new File(baseCacheDir, theme), "exported");
                        if (!edir.isDirectory()) edir.mkdirs();
                        writeAllBytes(new File(edir, gfxName), patched);
                        patchedCount++;
                    }
                } catch (Throwable t) {
                    Log.w(TAG, "Exported GFX patch skipped for " + gfxName + " (" + theme + "): " + t.getMessage());
                }
            }
        }

        /* 4. RaceMenu: patch BOTH racemenu/buttonart.swf (imported by RaceMenu's racesex_menu.swf
         *    and racemenu/bottombar.swf) AND racesex_menu.swf (if an older RaceMenu embeds sprites)
         *    so injected button icons show in RaceMenu Sliders, Presets, Camera and Sculpt — even
         *    when RaceMenu is installed without SkyUI! */
        if (raceMenuActive) {
            byte[] rmBtnArt = null;
            byte[] rmSwf = null;
            try {
                if (raceMenuLooseBtnArt != null && raceMenuLooseBtnArt.isFile()) {
                    rmBtnArt = readAllBytes(raceMenuLooseBtnArt);
                } else if (raceMenuBsa != null && raceMenuBsa.isFile()) {
                    rmBtnArt = extractFromBsasInOrder("interface\\racemenu\\buttonart.swf", raceMenuBsa);
                }
                if (raceMenuLooseExp != null && raceMenuLooseExp.isFile()) {
                    rmSwf = readAllBytes(raceMenuLooseExp);
                } else if (raceMenuLooseRoot != null && raceMenuLooseRoot.isFile()) {
                    rmSwf = readAllBytes(raceMenuLooseRoot);
                } else if (raceMenuBsa != null && raceMenuBsa.isFile()) {
                    rmSwf = extractFromBsasInOrder("interface\\exported\\racesex_menu.swf", raceMenuBsa);
                    if (rmSwf == null) rmSwf = extractFromBsasInOrder("interface\\racesex_menu.swf", raceMenuBsa);
                }
            } catch (Throwable ignored) {}
            for (String theme : THEMES) {
                File themeDir = new File(baseCacheDir, theme);
                File oldGfx = new File(new File(themeDir, "exported"), "racesex_menu.gfx");
                if (oldGfx.isFile()) oldGfx.delete();
                if (rmBtnArt != null && rmBtnArt.length >= 64) {
                    try {
                        byte[] pBtn = injectCustomIconsIntoSkyUiSwf(rmBtnArt, theme);
                        if (pBtn != null && pBtn.length >= 128) {
                            if (!themeDir.isDirectory()) themeDir.mkdirs();
                            writeAllBytes(new File(themeDir, "racemenu_buttonart.swf"), pBtn);
                            patchedCount++;
                        }
                    } catch (Throwable t) {
                        Log.w(TAG, "RaceMenu buttonart.swf patch skipped (" + theme + "): " + t.getMessage());
                    }
                }
                if (rmSwf != null && rmSwf.length >= 64) {
                    try {
                        byte[] cur = rmSwf;
                        boolean anyPatched = false;
                        byte[] pSky = injectCustomIconsIntoSkyUiSwf(cur, theme);
                        if (pSky != null && pSky.length >= 128) { cur = pSky; anyPatched = true; }
                        byte[] pVan = injectCustomIconsIntoVanillaSwf(cur, theme);
                        if (pVan != null && pVan.length >= 128) { cur = pVan; anyPatched = true; }
                        if (anyPatched) {
                            File edir = new File(themeDir, "exported");
                            File vdir = new File(themeDir, "vanilla");
                            if (!edir.isDirectory()) edir.mkdirs();
                            if (!vdir.isDirectory()) vdir.mkdirs();
                            writeAllBytes(new File(edir, "racesex_menu.swf"), cur);
                            writeAllBytes(new File(vdir, "racesex_menu.swf"), cur);
                            patchedCount++;
                        }
                    } catch (Throwable t) {
                        Log.w(TAG, "RaceMenu SWF patch skipped (" + theme + "): " + t.getMessage());
                    }
                }
            }
        } else {
            for (String theme : THEMES) {
                File themeDir = new File(baseCacheDir, theme);
                File f0 = new File(themeDir, "racemenu_buttonart.swf");
                File f1 = new File(new File(themeDir, "exported"), "racesex_menu.swf");
                File f2 = new File(new File(themeDir, "vanilla"), "racesex_menu.swf");
                if (f0.isFile()) f0.delete();
                if (f1.isFile()) f1.delete();
                if (f2.isFile()) f2.delete();
            }
        }

        for (String theme : THEMES) {
            try {
                File vdir = new File(new File(baseCacheDir, theme), "vanilla");
                if (!vdir.isDirectory()) vdir.mkdirs();
                writeUtf8(new File(vdir, "vanilla.stamp"), baseStamp + "|" + theme);
            } catch (Throwable ignored) {}
        }
        Log.i(TAG, "Prepared " + patchedCount + " patched Vanilla/SkyUI/GFX menu files across 3 themes (skyUiActive=" + skyUiActive + ")");
    }

    /**
     * Patches any loose mod SWF placed in Data/Interface/*.swf (such as Scoped Bows' hudmenu.swf,
     * SkyHUD, Less Intrusive HUD, iHUD, etc.) into SKYRECOM/Recomp/Cache/btn_icons/<theme>/loose/
     * without ever modifying Data/. Stale cached files are deleted automatically whenever a mod
     * is disabled or removed.
     */
    private static void prepareLooseModSwfsForAllThemes(File rootDir, File baseCacheDir) {
        File dataDir = findChildCaseInsensitive(rootDir, "Data");
        File ifaceDir = (dataDir != null && dataDir.isDirectory())
            ? findChildCaseInsensitive(dataDir, "Interface") : null;

        TreeMap<String, File> looseSwfs = new TreeMap<>();
        if (ifaceDir != null && ifaceDir.isDirectory()) {
            File[] files = ifaceDir.listFiles();
            if (files != null) {
                for (File f : files) {
                    if (!f.isFile()) continue;
                    String low = f.getName().toLowerCase(Locale.ROOT);
                    if (!low.endsWith(".swf")) continue;
                    if (low.startsWith("fonts_") || "gfxfontlib.swf".equals(low)
                        || "cursor.swf".equals(low) || "console.swf".equals(low)
                        || "loadingmenu.swf".equals(low) || "racesex_menu.swf".equals(low)
                        || "buttonart.swf".equals(low)) {
                        continue;
                    }
                    long len = f.length();
                    if (len < 64L || len > 4L * 1024L * 1024L) continue;
                    looseSwfs.put(low, f);
                }
            }
        }

        StringBuilder sb = new StringBuilder(STAMP_VERSION);
        sb.append("|loose=");
        if (looseSwfs.isEmpty()) {
            sb.append("empty");
        } else {
            for (Map.Entry<String, File> e : looseSwfs.entrySet()) {
                File f = e.getValue();
                sb.append(e.getKey()).append(':').append(f.length()).append(':').append(f.lastModified()).append(';');
            }
        }
        String baseStamp = sb.toString();

        boolean anyNeeded = false;
        for (String theme : THEMES) {
            File ldir = new File(new File(baseCacheDir, theme), "loose");
            File st = new File(ldir, "loose.stamp");
            if (!st.isFile() || !(baseStamp + "|" + theme).equals(readUtf8(st))) {
                anyNeeded = true;
                break;
            }
        }
        if (!anyNeeded) return;

        /* Always remove stale cached loose SWFs first so disabled/removed mods leave zero ghosts */
        for (String theme : THEMES) {
            File ldir = new File(new File(baseCacheDir, theme), "loose");
            if (ldir.isDirectory()) {
                File[] existing = ldir.listFiles();
                if (existing != null) {
                    for (File ef : existing) {
                        if (ef.isFile() && ef.getName().toLowerCase(Locale.ROOT).endsWith(".swf")) {
                            ef.delete();
                        }
                    }
                }
            }
        }

        int patchedCount = 0;
        for (Map.Entry<String, File> e : looseSwfs.entrySet()) {
            String lowName = e.getKey();
            byte[] srcSwf;
            try {
                srcSwf = readAllBytes(e.getValue());
            } catch (Throwable ignored) {
                continue;
            }
            if (srcSwf == null || srcSwf.length < 32) continue;
            for (String theme : THEMES) {
                try {
                    byte[] patched = injectCustomIconsIntoVanillaSwf(srcSwf, theme);
                    if (patched != null && patched.length >= 128) {
                        File ldir = new File(new File(baseCacheDir, theme), "loose");
                        if (!ldir.isDirectory()) ldir.mkdirs();
                        writeAllBytes(new File(ldir, lowName), patched);
                        patchedCount++;
                    }
                } catch (Throwable t) {
                    Log.w(TAG, "Loose mod SWF patch skipped for " + lowName + " (" + theme + "): " + t.getMessage());
                }
            }
        }

        for (String theme : THEMES) {
            try {
                File ldir = new File(new File(baseCacheDir, theme), "loose");
                if (!ldir.isDirectory()) ldir.mkdirs();
                writeUtf8(new File(ldir, "loose.stamp"), baseStamp + "|" + theme);
            } catch (Throwable ignored) {}
        }
        if (patchedCount > 0 || !looseSwfs.isEmpty()) {
            Log.i(TAG, "Prepared " + patchedCount + " patched loose mod SWF file(s) across 3 themes (scanned=" + looseSwfs.size() + ")");
        }
    }

    /** Encodes a custom IconSpec into SWF Tag 36 (DefineBitsLossless2, format 5 = 32-bit premultiplied ARGB). */
    private static byte[] encodeDefineBitsLossless2(int charId, IconSpec spec, int targetW, int targetH) {
        Bitmap hi = renderIconBitmap(spec);
        Bitmap bmp = (hi.getWidth() == targetW && hi.getHeight() == targetH)
            ? hi : Bitmap.createScaledBitmap(hi, targetW, targetH, true);
        int[] px = new int[targetW * targetH];
        bmp.getPixels(px, 0, targetW, 0, 0, targetW, targetH);
        if (bmp != hi) bmp.recycle();
        hi.recycle();

        byte[] rawPix = new byte[targetW * targetH * 4];
        int o = 0;
        for (int argb : px) {
            int a = (argb >>> 24) & 0xFF;
            int r = (argb >>> 16) & 0xFF;
            int g = (argb >>> 8)  & 0xFF;
            int b = argb & 0xFF;
            if (a == 0) {
                rawPix[o++] = 0;
                rawPix[o++] = 0;
                rawPix[o++] = 0;
                rawPix[o++] = 0;
            } else if (a == 255) {
                rawPix[o++] = (byte) 255;
                rawPix[o++] = (byte) r;
                rawPix[o++] = (byte) g;
                rawPix[o++] = (byte) b;
            } else {
                rawPix[o++] = (byte) a;
                rawPix[o++] = (byte) ((r * a + 127) / 255);
                rawPix[o++] = (byte) ((g * a + 127) / 255);
                rawPix[o++] = (byte) ((b * a + 127) / 255);
            }
        }
        byte[] zpix = deflateZlib(rawPix);
        ByteArrayOutputStream tag = new ByteArrayOutputStream(7 + zpix.length);
        writeU16le(tag, charId);
        tag.write(5); /* BitmapFormat = 5 (32-bit ARGB) */
        writeU16le(tag, targetW);
        writeU16le(tag, targetH);
        tag.write(zpix, 0, zpix.length);
        return tag.toByteArray();
    }

    private static byte[] injectCustomIconsIntoVanillaSwf(byte[] swfBytes, String theme) throws Exception {
        if (swfBytes.length < 16) return null;
        boolean isGfx = (swfBytes[1] == 'F' && swfBytes[2] == 'X');
        byte[] raw;
        if ((swfBytes[0] == 'C' && swfBytes[1] == 'W' && swfBytes[2] == 'S') ||
            (swfBytes[0] == 'C' && swfBytes[1] == 'F' && swfBytes[2] == 'X')) {
            int fullLen = u32le(swfBytes, 4);
            if (fullLen < 16 || fullLen > 8 * 1024 * 1024) return null;
            byte[] body = inflateZlib(Arrays.copyOfRange(swfBytes, 8, swfBytes.length), fullLen - 8);
            raw = new byte[8 + body.length];
            raw[0] = (byte) (isGfx ? 'G' : 'F');
            raw[1] = (byte) (isGfx ? 'F' : 'W');
            raw[2] = (byte) (isGfx ? 'X' : 'S');
            raw[3] = swfBytes[3];
            writeU32le(raw, 4, raw.length);
            System.arraycopy(body, 0, raw, 8, body.length);
        } else if ((swfBytes[0] == 'F' && swfBytes[1] == 'W' && swfBytes[2] == 'S') ||
                   (swfBytes[0] == 'G' && swfBytes[1] == 'F' && swfBytes[2] == 'X')) {
            raw = swfBytes;
        } else {
            return null;
        }

        int nbits = (raw[8] & 0xFF) >> 3;
        int hdrEnd = 8 + ((5 + 4 * nbits + 7) / 8) + 4;
        if (hdrEnd >= raw.length) return null;

        List<SwfTag> topTags = parseSwfTags(raw, hdrEnd);
        Map<String, IconSpec> specMap = new HashMap<>();
        for (IconSpec sp : buildThemeSpecs(theme)) specMap.put(sp.fileName, sp);

        int maxCharId = 100;
        Map<Integer, int[]> shapeBoundsMap = new HashMap<>();
        Map<Integer, byte[]> spriteTagsMap = new HashMap<>();
        Map<Integer, IconSpec> targetSprites = new HashMap<>();
        Map<Integer, IconSpec> targetBitmaps = new HashMap<>();
        for (SwfTag t : topTags) {
            if (t.data.length >= 2 && isCharacterDefiningTag(t.type)) {
                int cid = u16le(t.data, 0);
                if (cid > maxCharId) maxCharId = cid;
                if ((t.type == 2 || t.type == 22 || t.type == 32 || t.type == 83) && t.data.length >= 4) {
                    int[] rect = readSwfRect(t.data, 2);
                    if (rect != null) shapeBoundsMap.put(cid, rect);
                } else if (t.type == 39 && t.data.length >= 4) {
                    spriteTagsMap.put(cid, t.data);
                }
            }
            if (t.type == 56 && t.data.length >= 2) {
                int cnt = u16le(t.data, 0);
                int ep = 2;
                for (int i = 0; i < cnt && ep + 2 <= t.data.length; i++) {
                    int cid = u16le(t.data, ep); ep += 2;
                    int z = ep;
                    while (z < t.data.length && t.data[z] != 0) z++;
                    String nm = new String(t.data, ep, z - ep, StandardCharsets.ISO_8859_1);
                    ep = z + 1;
                    String low = nm.toLowerCase(Locale.ROOT);
                    if (low.startsWith("360_")) {
                        if (low.endsWith(".png")) {
                            IconSpec sp = specMap.get(low + ".dds");
                            if (sp != null) targetBitmaps.put(cid, sp);
                        } else {
                            IconSpec sp = specMap.get(low + ".png.dds");
                            if (sp != null) targetSprites.put(cid, sp);
                        }
                    }
                }
            }
        }
        if ((targetSprites.isEmpty() && targetBitmaps.isEmpty()) || maxCharId > 60000) return null;

        int nextId = maxCharId + 16;
        ByteArrayOutputStream outBody = new ByteArrayOutputStream(raw.length + 16384);
        outBody.write(raw, 8, hdrEnd - 8);

        int patched = 0;
        for (SwfTag t : topTags) {
            if ((t.type == 36 || t.type == 20) && t.data.length >= 7) {
                int cid = u16le(t.data, 0);
                IconSpec sp = targetBitmaps.get(cid);
                if (sp != null) {
                    int origW = u16le(t.data, 3);
                    int origH = u16le(t.data, 5);
                    if (origW >= 8 && origW <= 512 && origH >= 8 && origH <= 512) {
                        writeSwfTag(outBody, 36, encodeDefineBitsLossless2(cid, sp, origW, origH));
                        patched++;
                        continue;
                    }
                }
            }
            if (t.type == 39 && t.data.length >= 4) {
                int sid = u16le(t.data, 0);
                IconSpec sp = targetSprites.get(sid);
                if (sp != null) {
                    /* Compute true union bounding box across ALL placed shapes AND nested DefineSprites
                     * (vanilla Skyrim 360_* sprites place the outer 520x520 button circle as a nested
                     * DefineSprite at depth 1 and only the small inner letter as a DefineShape at depth 6). */
                    int[] measured = measureSpriteFrameUnionBounds(t.data, 1, shapeBoundsMap, spriteTagsMap, 0);
                    int xMin = 1, yMin = 1, targetH = 520;
                    if (measured != null) {
                        int mh = measured[3] - measured[2];
                        if (mh >= 100 && mh <= 4000) {
                            xMin = measured[0];
                            yMin = measured[2];
                            targetH = mh;
                        }
                    }
                    boolean isWide = (sp.width > sp.height);
                    int targetW = isWide ? Math.round(targetH * 1.48f) : targetH;
                    if (measured != null) {
                        int mw = measured[1] - measured[0];
                        if (isWide && mw >= targetH && mw <= targetH * 3) {
                            targetW = mw;
                        } else if (!isWide && mw >= targetH / 2 && mw <= targetH * 2) {
                            xMin = (measured[0] + measured[1] - targetW) / 2;
                        }
                    }
                    int shpId = nextId++;
                    writeSwfTag(outBody, 32, buildVectorDefineShape3(
                        shpId, sp, xMin, yMin, xMin + targetW, yMin + targetH));

                    ByteArrayOutputStream subOut = new ByteArrayOutputStream(32);
                    writeU16le(subOut, sid);
                    writeU16le(subOut, 1); /* 1-frame icon sprite */
                    byte[] place = new byte[5];
                    place[0] = 0x02; /* HasCharacter */
                    place[1] = 1; place[2] = 0; /* depth = 1 */
                    place[3] = (byte) (shpId & 0xFF);
                    place[4] = (byte) ((shpId >> 8) & 0xFF);
                    writeSwfTag(subOut, 26, place);
                    writeSwfTag(subOut, 1, new byte[0]); /* ShowFrame */
                    writeSwfTag(subOut, 0, new byte[0]); /* End */
                    writeSwfTag(outBody, 39, subOut.toByteArray());
                    patched++;
                    continue;
                }
            }
            writeSwfTag(outBody, t.type, t.data);
        }
        if (patched == 0) return null;

        byte[] bodyBytes = outBody.toByteArray();
        byte[] result = new byte[8 + bodyBytes.length];
        result[0] = (byte) (isGfx ? 'G' : 'F');
        result[1] = (byte) (isGfx ? 'F' : 'W');
        result[2] = (byte) (isGfx ? 'X' : 'S');
        result[3] = (byte) Math.max(8, raw[3] & 0xFF);
        writeU32le(result, 4, result.length);
        System.arraycopy(bodyBytes, 0, result, 8, bodyBytes.length);
        return result;
    }

    private static boolean isCharacterDefiningTag(int type) {
        return type == 2 || type == 6 || type == 10 || type == 11 || type == 20 || type == 21
            || type == 22 || type == 32 || type == 33 || type == 35 || type == 36 || type == 37
            || type == 39 || type == 46 || type == 48 || type == 75 || type == 83 || type == 84;
    }

    private static int[] readSwfRect(byte[] data, int off) {
        if (data == null || off >= data.length) return null;
        int bitIdx = off * 8;
        int totalBits = data.length * 8;
        if (bitIdx + 5 > totalBits) return null;
        int nb = readUnsignedBits(data, bitIdx, 5);
        bitIdx += 5;
        if (nb < 0 || nb > 31 || bitIdx + 4 * nb > totalBits) return null;
        int xMin = readSignedBits(data, bitIdx, nb); bitIdx += nb;
        int xMax = readSignedBits(data, bitIdx, nb); bitIdx += nb;
        int yMin = readSignedBits(data, bitIdx, nb); bitIdx += nb;
        int yMax = readSignedBits(data, bitIdx, nb);
        return new int[] { xMin, xMax, yMin, yMax };
    }

    private static int readUnsignedBits(byte[] data, int bitPos, int nbits) {
        int val = 0;
        for (int i = 0; i < nbits; i++) {
            int bp = bitPos + i;
            int b = (data[bp >>> 3] >>> (7 - (bp & 7))) & 1;
            val = (val << 1) | b;
        }
        return val;
    }

    private static int readSignedBits(byte[] data, int bitPos, int nbits) {
        if (nbits == 0) return 0;
        int u = readUnsignedBits(data, bitPos, nbits);
        int signBit = 1 << (nbits - 1);
        if ((u & signBit) != 0) u |= ~((1 << nbits) - 1);
        return u;
    }

    private static double[] readSwfMatrix(byte[] data, int byteOff) {
        double sx = 1.0, sy = 1.0, r0 = 0.0, r1 = 0.0, tx = 0.0, ty = 0.0;
        if (data == null || byteOff >= data.length) return new double[] { sx, sy, r0, r1, tx, ty };
        int bitIdx = byteOff * 8;
        int totalBits = data.length * 8;
        if (bitIdx + 1 > totalBits) return new double[] { sx, sy, r0, r1, tx, ty };
        int hasScale = readUnsignedBits(data, bitIdx, 1); bitIdx += 1;
        if (hasScale != 0) {
            if (bitIdx + 5 > totalBits) return new double[] { sx, sy, r0, r1, tx, ty };
            int nb = readUnsignedBits(data, bitIdx, 5); bitIdx += 5;
            if (nb > 31 || bitIdx + 2 * nb > totalBits) return new double[] { sx, sy, r0, r1, tx, ty };
            sx = readSignedBits(data, bitIdx, nb) / 65536.0; bitIdx += nb;
            sy = readSignedBits(data, bitIdx, nb) / 65536.0; bitIdx += nb;
        }
        if (bitIdx + 1 > totalBits) return new double[] { sx, sy, r0, r1, tx, ty };
        int hasRotate = readUnsignedBits(data, bitIdx, 1); bitIdx += 1;
        if (hasRotate != 0) {
            if (bitIdx + 5 > totalBits) return new double[] { sx, sy, r0, r1, tx, ty };
            int nb = readUnsignedBits(data, bitIdx, 5); bitIdx += 5;
            if (nb > 31 || bitIdx + 2 * nb > totalBits) return new double[] { sx, sy, r0, r1, tx, ty };
            r0 = readSignedBits(data, bitIdx, nb) / 65536.0; bitIdx += nb;
            r1 = readSignedBits(data, bitIdx, nb) / 65536.0; bitIdx += nb;
        }
        if (bitIdx + 5 > totalBits) return new double[] { sx, sy, r0, r1, tx, ty };
        int nbT = readUnsignedBits(data, bitIdx, 5); bitIdx += 5;
        if (nbT <= 31 && bitIdx + 2 * nbT <= totalBits) {
            tx = readSignedBits(data, bitIdx, nbT); bitIdx += nbT;
            ty = readSignedBits(data, bitIdx, nbT);
        }
        return new double[] { sx, sy, r0, r1, tx, ty };
    }

    private static int[] transformRect(int[] rect, double[] mat) {
        double x0 = rect[0], x1 = rect[1], y0 = rect[2], y1 = rect[3];
        double sx = mat[0], sy = mat[1], r0 = mat[2], r1 = mat[3], tx = mat[4], ty = mat[5];
        double[] xs = {
            x0 * sx + y0 * r1 + tx,
            x1 * sx + y0 * r1 + tx,
            x1 * sx + y1 * r1 + tx,
            x0 * sx + y1 * r1 + tx
        };
        double[] ys = {
            x0 * r0 + y0 * sy + ty,
            x1 * r0 + y0 * sy + ty,
            x1 * r0 + y1 * sy + ty,
            x0 * r0 + y1 * sy + ty
        };
        double minX = xs[0], maxX = xs[0], minY = ys[0], maxY = ys[0];
        for (int i = 1; i < 4; i++) {
            if (xs[i] < minX) minX = xs[i];
            if (xs[i] > maxX) maxX = xs[i];
            if (ys[i] < minY) minY = ys[i];
            if (ys[i] > maxY) maxY = ys[i];
        }
        return new int[] {
            (int) Math.round(minX), (int) Math.round(maxX),
            (int) Math.round(minY), (int) Math.round(maxY)
        };
    }

    private static int[] unionRect(int[] a, int[] b) {
        if (a == null) return b;
        if (b == null) return a;
        return new int[] {
            Math.min(a[0], b[0]), Math.max(a[1], b[1]),
            Math.min(a[2], b[2]), Math.max(a[3], b[3])
        };
    }

    private static final class PlacedChar {
        int cid;
        double[] mat;
        PlacedChar(int cid, double[] mat) {
            this.cid = cid;
            this.mat = mat;
        }
    }

    private static int[] resolveCharBounds(int cid, Map<Integer, int[]> shapeBoundsMap,
                                           Map<Integer, byte[]> spriteTagsMap, int depth) {
        if (depth > 6) return null;
        int[] r = shapeBoundsMap.get(cid);
        if (r != null) return r;
        byte[] subSprite = spriteTagsMap.get(cid);
        if (subSprite != null) {
            return measureSpriteFrameUnionBounds(subSprite, 1, shapeBoundsMap, spriteTagsMap, depth + 1);
        }
        return null;
    }

    private static int[] measureSpriteFrameUnionBounds(byte[] spriteData, int targetFrame,
                                                       Map<Integer, int[]> shapeBoundsMap,
                                                       Map<Integer, byte[]> spriteTagsMap, int depth) {
        if (spriteData == null || spriteData.length < 4 || depth > 6) return null;
        List<SwfTag> subTags = parseSwfTags(spriteData, 4);
        TreeMap<Integer, PlacedChar> disp = new TreeMap<>();
        int cf = 1;
        for (SwfTag st : subTags) {
            if (st.type == 1) {
                if (cf == targetFrame) break;
                cf++;
            } else if (st.type == 0) {
                break;
            } else if (st.type == 26 || st.type == 70) {
                int minHdr = (st.type == 26) ? 3 : 4;
                if (st.data.length < minHdr) continue;
                int flags = st.data[0] & 0xFF;
                int depthSlot = u16le(st.data, 1);
                int off = minHdr;
                boolean hasMove = (flags & 0x01) != 0;
                boolean hasChar = (flags & 0x02) != 0;
                boolean hasMat  = (flags & 0x04) != 0;
                PlacedChar prev = disp.get(depthSlot);
                int cid = -1;
                if (hasChar) {
                    if (off + 2 > st.data.length) continue;
                    cid = u16le(st.data, off);
                    off += 2;
                } else if (prev != null) {
                    cid = prev.cid;
                }
                double[] mat;
                if (hasMat) {
                    mat = readSwfMatrix(st.data, off);
                } else if (hasMove && prev != null) {
                    mat = prev.mat;
                } else {
                    mat = new double[] { 1.0, 1.0, 0.0, 0.0, 0.0, 0.0 };
                }
                if (cid >= 0) disp.put(depthSlot, new PlacedChar(cid, mat));
            } else if (st.type == 28 && st.data.length >= 2) {
                disp.remove(u16le(st.data, 0));
            }
        }
        int[] union = null;
        for (PlacedChar pc : disp.values()) {
            int[] cb = resolveCharBounds(pc.cid, shapeBoundsMap, spriteTagsMap, depth);
            if (cb != null) union = unionRect(union, transformRect(cb, pc.mat));
        }
        return union;
    }

    private static void writeRgba(ByteArrayOutputStream out, int argb) {
        out.write((argb >>> 16) & 0xFF); /* R */
        out.write((argb >>> 8)  & 0xFF); /* G */
        out.write(argb & 0xFF);          /* B */
        out.write((argb >>> 24) & 0xFF); /* A */
    }

    /**
     * Builds a 100% pure-vector SWF v8 DefineShape3 (Tag 32) medallion icon for Scaleform GFx 3.3:
     *   - FillStyle 1: Solid dark translucent obsidian background (0xE00D1219)
     *   - LineStyle 1: Thin glowing colored ring (exact Virtual Gamepad Xbox / PS / Nintendo color)
     *   - LineStyle 2: Crisp white geometric vector glyph (PlayStation symbols or bold sans letters)
     * Uses clockwise contour winding with FillStyle1 = 1 (interior on RIGHT in SWF Y-down coords).
     */
    private static byte[] buildVectorDefineShape3(int shapeId, IconSpec spec,
                                                  int xMin, int yMin, int xMax, int yMax) {
        ByteArrayOutputStream out = new ByteArrayOutputStream(256);
        writeU16le(out, shapeId);

        int w = xMax - xMin;
        int h = yMax - yMin;
        int ringW  = Math.max(24, Math.round(h * 0.072f));
        int glyphW = Math.max(26, Math.round(h * 0.082f));

        /* Exact RECT ShapeBounds matching original button sprite (outer stroke is already inset
         * by pad - ringW/2 >= 20 twips on all sides, so zero AA clipping AND exact MovieClip._width/_height). */
        BitWriter bw = new BitWriter();
        bw.writeRect(xMin, xMax, yMin, yMax);
        bw.flushTo(out);

        /* FILLSTYLEARRAY: 1 solid obsidian RGBA fill (0x00) */
        out.write(1);
        out.write(0x00);
        writeRgba(out, 0xE20D1219);

        /* LINESTYLEARRAY: 2 RGBA line styles (1 = colored ring, 2 = white glyph) */
        out.write(2);
        writeU16le(out, ringW);
        writeRgba(out, spec.ringColor);
        writeU16le(out, glyphW);
        writeRgba(out, COL_GLYPH);

        /* NumFillBits = 1 (bits 4..7), NumLineBits = 2 (bits 0..3) -> 0x12 */
        out.write(0x12);

        bw = new BitWriter();
        int pad = Math.max(28, Math.round(h * 0.075f));
        int cx = (xMin + xMax) / 2;
        int cy = (yMin + yMax) / 2;

        if (spec.pill || w > h) {
            int bx0 = xMin + pad;
            int by0 = yMin + pad + Math.round(h * 0.05f);
            int bx1 = xMax - pad;
            int by1 = yMax - pad - Math.round(h * 0.05f);
            int cr = Math.min((bx1 - bx0) / 3, (by1 - by0) / 2);
            writeClockwiseRoundedRect(bw, bx0, by0, bx1, by1, cr, 1, 1);
        } else {
            int r = Math.min(w, h) / 2 - pad;
            writeClockwiseCircle(bw, cx, cy, r, 1, 1);
        }

        /* Draw centered vector glyph with FillStyle1 = 0 (no fill), LineStyle = 2 (crisp white) */
        boolean[] styleReset = new boolean[] { true };
        if (spec.kind == GlyphKind.PS_CROSS) {
            int d = Math.round(h * 0.19f);
            writeVectorPolyline(bw, styleReset, new int[]{ cx - d, cx + d }, new int[]{ cy - d, cy + d });
            writeVectorPolyline(bw, styleReset, new int[]{ cx + d, cx - d }, new int[]{ cy - d, cy + d });
        } else if (spec.kind == GlyphKind.PS_CIRCLE) {
            int r = Math.round(h * 0.21f);
            writeClockwiseCircle(bw, cx, cy, r, 0, 2);
        } else if (spec.kind == GlyphKind.PS_SQUARE) {
            int d = Math.round(h * 0.18f);
            writeVectorPolyline(bw, styleReset,
                new int[]{ cx - d, cx + d, cx + d, cx - d, cx - d },
                new int[]{ cy - d, cy - d, cy + d, cy + d, cy - d });
        } else if (spec.kind == GlyphKind.PS_TRIANGLE) {
            int d = Math.round(h * 0.20f);
            writeVectorPolyline(bw, styleReset,
                new int[]{ cx, cx + d, cx - d, cx },
                new int[]{ cy - d - Math.round(h * 0.02f), cy + d - Math.round(h * 0.02f),
                           cy + d - Math.round(h * 0.02f), cy - d - Math.round(h * 0.02f) });
        } else {
            String txt = compactSkyUiLabel(spec.label);
            writeVectorText(bw, styleReset, txt, cx, cy, w - pad * 3, Math.round(h * 0.44f));
        }

        /* EndShapeRecord: 6 zero bits */
        bw.writeBits(0, 6);
        bw.flushTo(out);
        return out.toByteArray();
    }

    private static String compactSkyUiLabel(String label) {
        if (label == null) return "";
        String u = label.trim().toUpperCase(Locale.ROOT);
        if ("SHARE".equals(u)) return "SH";
        if ("OPTIONS".equals(u)) return "OPT";
        if ("BACK".equals(u)) return "BK";
        if ("START".equals(u)) return "ST";
        if ("\u2212".equals(u) || "−".equals(u)) return "-";
        return u;
    }

    private static void writeStyleMove(BitWriter bw, int x, int y, int fillStyle1, int lineStyle) {
        boolean setF = (fillStyle1 >= 0);
        boolean setL = (lineStyle >= 0);
        bw.writeBits(0, 1); /* TypeFlag = 0 (StyleChange) */
        bw.writeBits(0, 1); /* StateNewStyles = 0 */
        bw.writeBits(setL ? 1 : 0, 1); /* StateLineStyle */
        bw.writeBits(setF ? 1 : 0, 1); /* StateFillStyle1 */
        bw.writeBits(0, 1); /* StateFillStyle0 = 0 */
        bw.writeBits(1, 1); /* StateMoveTo = 1 */
        int mb = Math.max(1, Math.max(signedBits(x), signedBits(y)));
        bw.writeBits(mb, 5);
        bw.writeSigned(x, mb);
        bw.writeSigned(y, mb);
        if (setF) bw.writeBits(fillStyle1, 1); /* NumFillBits = 1 */
        if (setL) bw.writeBits(lineStyle, 2);  /* NumLineBits = 2 */
    }

    private static void writeCurvedEdge(BitWriter bw, int curX, int curY, int ctrlX, int ctrlY, int endX, int endY) {
        int cdx = ctrlX - curX;
        int cdy = ctrlY - curY;
        int adx = endX - ctrlX;
        int ady = endY - ctrlY;
        int nb = Math.max(2, Math.max(
            Math.max(signedBits(cdx), signedBits(cdy)),
            Math.max(signedBits(adx), signedBits(ady))));
        bw.writeBits(1, 1); /* TypeFlag = 1 */
        bw.writeBits(0, 1); /* StraightFlag = 0 (Curved) */
        bw.writeBits(nb - 2, 4);
        bw.writeSigned(cdx, nb);
        bw.writeSigned(cdy, nb);
        bw.writeSigned(adx, nb);
        bw.writeSigned(ady, nb);
    }

    private static void writeClockwiseCircle(BitWriter bw, int cx, int cy, int r, int fillStyle1, int lineStyle) {
        int a = (int) Math.round(r * 0.70710678);
        int b = (int) Math.round(r * 0.41421356);
        int[] px = { cx + r, cx + a, cx,     cx - a, cx - r, cx - a, cx,     cx + a, cx + r };
        int[] py = { cy,     cy + a, cy + r, cy + a, cy,     cy - a, cy - r, cy - a, cy     };
        int[] qx = { cx + r, cx + b, cx - b, cx - r, cx - r, cx - b, cx + b, cx + r };
        int[] qy = { cy + b, cy + r, cy + r, cy + b, cy - b, cy - r, cy - r, cy - b };
        writeStyleMove(bw, px[0], py[0], fillStyle1, lineStyle);
        for (int i = 0; i < 8; i++) {
            writeCurvedEdge(bw, px[i], py[i], qx[i], qy[i], px[i + 1], py[i + 1]);
        }
    }

    private static void writeClockwiseRoundedRect(BitWriter bw, int x0, int y0, int x1, int y1, int cr,
                                                  int fillStyle1, int lineStyle) {
        writeStyleMove(bw, x0 + cr, y0, fillStyle1, lineStyle);
        writeStraightEdge(bw, (x1 - cr) - (x0 + cr), 0);
        writeCurvedEdge(bw, x1 - cr, y0, x1, y0, x1, y0 + cr);
        writeStraightEdge(bw, 0, (y1 - cr) - (y0 + cr));
        writeCurvedEdge(bw, x1, y1 - cr, x1, y1, x1 - cr, y1);
        writeStraightEdge(bw, (x0 + cr) - (x1 - cr), 0);
        writeCurvedEdge(bw, x0 + cr, y1, x0, y1, x0, y1 - cr);
        writeStraightEdge(bw, 0, (y0 + cr) - (y1 - cr));
        writeCurvedEdge(bw, x0, y0 + cr, x0, y0, x0 + cr, y0);
    }

    private static void writeVectorPolyline(BitWriter bw, boolean[] styleReset, int[] xs, int[] ys) {
        if (xs.length < 2) return;
        if (styleReset[0]) {
            writeStyleMove(bw, xs[0], ys[0], 0, 2);
            styleReset[0] = false;
        } else {
            writeStyleMove(bw, xs[0], ys[0], -1, -1);
        }
        for (int i = 1; i < xs.length; i++) {
            int dx = xs[i] - xs[i - 1];
            int dy = ys[i] - ys[i - 1];
            if (dx != 0 || dy != 0) writeStraightEdge(bw, dx, dy);
        }
    }

    /** Crisp geometric stroke-font renderer in pure SWF vector coordinates (normalized [0..10] glyph grid). */
    private static void writeVectorText(BitWriter bw, boolean[] styleReset, String text,
                                        int cx, int cy, int maxW, int glyphH) {
        if (text == null || text.isEmpty()) return;
        int n = text.length();
        int charW = Math.round(glyphH * 0.64f);
        int gap = Math.round(glyphH * 0.22f);
        int totalW = n * charW + Math.max(0, n - 1) * gap;
        if (totalW > maxW && totalW > 0) {
            float sc = (float) maxW / (float) totalW;
            charW = Math.max(30, Math.round(charW * sc));
            gap = Math.max(12, Math.round(gap * sc));
            glyphH = Math.max(50, Math.round(glyphH * sc));
            totalW = n * charW + Math.max(0, n - 1) * gap;
        }
        int startX = cx - totalW / 2;
        int topY = cy - glyphH / 2;
        for (int i = 0; i < n; i++) {
            int ox = startX + i * (charW + gap);
            int[][] strokes = glyphStrokes(text.charAt(i));
            for (int[] st : strokes) {
                int pts = st.length / 2;
                int[] xs = new int[pts];
                int[] ys = new int[pts];
                for (int p = 0; p < pts; p++) {
                    xs[p] = ox + (st[p * 2] * charW) / 10;
                    ys[p] = topY + (st[p * 2 + 1] * glyphH) / 10;
                }
                writeVectorPolyline(bw, styleReset, xs, ys);
            }
        }
    }

    private static int[][] glyphStrokes(char ch) {
        switch (ch) {
            case 'A': return new int[][]{ {0,10, 5,0, 10,10}, {2,7, 8,7} };
            case 'B': return new int[][]{ {1,0, 1,10, 7,10, 9,8, 9,6, 7,5, 1,5}, {1,0, 7,0, 9,2, 9,3, 7,5} };
            case 'X': return new int[][]{ {1,0, 9,10}, {9,0, 1,10} };
            case 'Y': return new int[][]{ {1,0, 5,5, 9,0}, {5,5, 5,10} };
            case 'L': return new int[][]{ {2,0, 2,10, 9,10} };
            case 'R': return new int[][]{ {1,10, 1,0, 7,0, 9,2, 9,4, 7,5, 1,5}, {5,5, 9,10} };
            case 'T': return new int[][]{ {0,0, 10,0}, {5,0, 5,10} };
            case 'Z': return new int[][]{ {1,0, 9,0, 1,10, 9,10} };
            case 'S': return new int[][]{ {9,2, 7,0, 3,0, 1,2, 1,4, 3,5, 7,5, 9,7, 9,8, 7,10, 3,10, 1,8} };
            case 'H': return new int[][]{ {1,0, 1,10}, {9,0, 9,10}, {1,5, 9,5} };
            case 'K': return new int[][]{ {1,0, 1,10}, {9,0, 2,5, 9,10} };
            case 'O': return new int[][]{ {3,0, 7,0, 9,2, 9,8, 7,10, 3,10, 1,8, 1,2, 3,0} };
            case 'P': return new int[][]{ {1,10, 1,0, 7,0, 9,2, 9,4, 7,5, 1,5} };
            case '1': return new int[][]{ {3,2, 5,0, 5,10}, {2,10, 8,10} };
            case '2': return new int[][]{ {1,2, 3,0, 7,0, 9,2, 9,4, 1,10, 9,10} };
            case '3': return new int[][]{ {1,2, 3,0, 7,0, 9,2, 9,4, 6,5, 4,5}, {6,5, 9,6, 9,8, 7,10, 3,10, 1,8} };
            case '-': return new int[][]{ {1,5, 9,5} };
            case '+': return new int[][]{ {1,5, 9,5}, {5,1, 5,9} };
            default:  return new int[0][];
        }
    }

    private static void writeStraightEdge(BitWriter bw, int dx, int dy) {
        bw.writeBits(1, 1); /* TypeFlag = 1 (Edge) */
        bw.writeBits(1, 1); /* StraightFlag = 1 */
        int nb = Math.max(2, Math.max(signedBits(dx), signedBits(dy)));
        bw.writeBits(nb - 2, 4);
        if (dx != 0 && dy == 0) {
            bw.writeBits(0, 1); /* GeneralLineFlag = 0 */
            bw.writeBits(0, 1); /* VertLineFlag = 0 (horizontal) */
            bw.writeSigned(dx, nb);
        } else if (dx == 0 && dy != 0) {
            bw.writeBits(0, 1); /* GeneralLineFlag = 0 */
            bw.writeBits(1, 1); /* VertLineFlag = 1 (vertical) */
            bw.writeSigned(dy, nb);
        } else {
            bw.writeBits(1, 1); /* GeneralLineFlag = 1 */
            bw.writeSigned(dx, nb);
            bw.writeSigned(dy, nb);
        }
    }

    private static int signedBits(int v) {
        if (v == 0) return 1;
        for (int bits = 2; bits <= 31; bits++) {
            int min = -(1 << (bits - 1));
            int max = (1 << (bits - 1)) - 1;
            if (v >= min && v <= max) return bits;
        }
        return 32;
    }

    private static final class BitWriter {
        private final ByteArrayOutputStream buf = new ByteArrayOutputStream();
        private int cur = 0;
        private int bitPos = 0;
        void writeBits(int value, int nbits) {
            for (int i = nbits - 1; i >= 0; i--) {
                cur = (cur << 1) | ((value >>> i) & 1);
                bitPos++;
                if (bitPos == 8) {
                    buf.write(cur);
                    cur = 0;
                    bitPos = 0;
                }
            }
        }
        void writeSigned(int value, int nbits) {
            writeBits(value, nbits);
        }
        void writeRect(int xMin, int xMax, int yMin, int yMax) {
            int nb = Math.max(Math.max(signedBits(xMin), signedBits(xMax)),
                              Math.max(signedBits(yMin), signedBits(yMax)));
            writeBits(nb, 5);
            writeSigned(xMin, nb);
            writeSigned(xMax, nb);
            writeSigned(yMin, nb);
            writeSigned(yMax, nb);
        }
        void flushTo(ByteArrayOutputStream out) {
            if (bitPos > 0) {
                cur <<= (8 - bitPos);
                buf.write(cur);
                cur = 0;
                bitPos = 0;
            }
            byte[] b = buf.toByteArray();
            out.write(b, 0, b.length);
        }
    }

    /* =========================================================================
     * BSA v104 / SWF / IO Helpers
     * ========================================================================= */
    private static byte[] extractFileFromBsa104(File bsaFile, String targetRelPath) throws Exception {
        String want = targetRelPath.replace('/', '\\').toLowerCase(Locale.ROOT);
        try (RandomAccessFile raf = new RandomAccessFile(bsaFile, "r")) {
            byte[] hdr = new byte[36];
            raf.readFully(hdr);
            if (hdr[0] != 'B' || hdr[1] != 'S' || hdr[2] != 'A' || hdr[3] != 0) return null;
            if (u32le(hdr, 4) != 104) return null;
            int archFlags = u32le(hdr, 12);
            int folderCount = u32le(hdr, 16);
            int totalFileNameLen = u32le(hdr, 28);
            boolean defaultComp = (archFlags & 0x004) != 0;
            boolean embedNames  = (archFlags & 0x100) != 0;

            int[] folderFileCounts = new int[folderCount];
            byte[] fbuf = new byte[16];
            for (int i = 0; i < folderCount; i++) {
                raf.readFully(fbuf);
                folderFileCounts[i] = u32le(fbuf, 8);
            }
            String[] folderNames = new String[folderCount];
            int[][] fileSizes = new int[folderCount][];
            long[][] fileOffsets = new long[folderCount][];
            for (int i = 0; i < folderCount; i++) {
                int slen = raf.readUnsignedByte();
                byte[] nb = new byte[slen];
                raf.readFully(nb);
                int actual = (slen > 0 && nb[slen - 1] == 0) ? slen - 1 : slen;
                folderNames[i] = new String(nb, 0, actual, StandardCharsets.ISO_8859_1);
                int cnt = folderFileCounts[i];
                fileSizes[i] = new int[cnt];
                fileOffsets[i] = new long[cnt];
                for (int j = 0; j < cnt; j++) {
                    raf.readFully(fbuf);
                    fileSizes[i][j] = u32le(fbuf, 8);
                    fileOffsets[i][j] = u32le(fbuf, 12) & 0xFFFFFFFFL;
                }
            }
            byte[] nameBlock = new byte[totalFileNameLen];
            raf.readFully(nameBlock);
            int np = 0;
            for (int i = 0; i < folderCount; i++) {
                String dirLow = folderNames[i].replace('/', '\\').toLowerCase(Locale.ROOT);
                for (int j = 0; j < folderFileCounts[i]; j++) {
                    int z = np;
                    while (z < nameBlock.length && nameBlock[z] != 0) z++;
                    String fn = new String(nameBlock, np, z - np, StandardCharsets.ISO_8859_1);
                    np = z + 1;
                    if ((dirLow + "\\" + fn.toLowerCase(Locale.ROOT)).equals(want)) {
                        int rawSz = fileSizes[i][j];
                        boolean isComp = defaultComp ^ ((rawSz & 0x40000000) != 0);
                        int sz = rawSz & 0x3FFFFFFF;
                        raf.seek(fileOffsets[i][j]);
                        if (embedNames) {
                            int elen = raf.readUnsignedByte();
                            raf.skipBytes(elen);
                            sz -= (1 + elen);
                        }
                        if (sz <= 0 || sz > 4 * 1024 * 1024) return null;
                        if (!isComp) {
                            byte[] out = new byte[sz];
                            raf.readFully(out);
                            return out;
                        }
                        byte[] ulenBuf = new byte[4];
                        raf.readFully(ulenBuf);
                        int origLen = u32le(ulenBuf, 0);
                        if (origLen <= 0 || origLen > 8 * 1024 * 1024) return null;
                        byte[] comp = new byte[sz - 4];
                        raf.readFully(comp);
                        return inflateZlib(comp, origLen);
                    }
                }
            }
        }
        return null;
    }

    private static List<SwfTag> parseSwfTags(byte[] buf, int start) {
        List<SwfTag> out = new ArrayList<>();
        int p = start;
        while (p + 2 <= buf.length) {
            int codeLen = u16le(buf, p); p += 2;
            int type = codeLen >>> 6;
            int len = codeLen & 0x3F;
            if (len == 0x3F) {
                if (p + 4 > buf.length) break;
                len = u32le(buf, p); p += 4;
            }
            if (len < 0 || p + len > buf.length) break;
            out.add(new SwfTag(type, Arrays.copyOfRange(buf, p, p + len)));
            p += len;
            if (type == 0) break;
        }
        return out;
    }

    private static void writeSwfTag(ByteArrayOutputStream out, int type, byte[] data) {
        int len = data != null ? data.length : 0;
        if (len >= 0x3F) {
            writeU16le(out, (type << 6) | 0x3F);
            writeU32le(out, len);
        } else {
            writeU16le(out, (type << 6) | len);
        }
        if (len > 0) out.write(data, 0, len);
    }

    private static byte[] inflateZlib(byte[] comp, int expectedLen) throws Exception {
        Inflater inf = new Inflater();
        try {
            inf.setInput(comp);
            byte[] out = new byte[expectedLen];
            int total = 0;
            while (total < expectedLen && !inf.finished()) {
                int n = inf.inflate(out, total, expectedLen - total);
                if (n <= 0) break;
                total += n;
            }
            return total == expectedLen ? out : Arrays.copyOf(out, total);
        } finally {
            inf.end();
        }
    }

    private static byte[] deflateZlib(byte[] raw) {
        Deflater def = new Deflater(Deflater.BEST_SPEED);
        try {
            def.setInput(raw);
            def.finish();
            ByteArrayOutputStream out = new ByteArrayOutputStream(raw.length / 2 + 64);
            byte[] tmp = new byte[4096];
            while (!def.finished()) {
                int n = def.deflate(tmp);
                if (n > 0) out.write(tmp, 0, n);
            }
            return out.toByteArray();
        } finally {
            def.end();
        }
    }

    private static int u16le(byte[] b, int o) { return (b[o] & 0xFF) | ((b[o + 1] & 0xFF) << 8); }
    private static int u32le(byte[] b, int o) {
        return (b[o] & 0xFF) | ((b[o + 1] & 0xFF) << 8)
            | ((b[o + 2] & 0xFF) << 16) | ((b[o + 3] & 0xFF) << 24);
    }
    private static byte[] u16bytes(int v) { return new byte[]{ (byte)(v & 0xFF), (byte)((v >>> 8) & 0xFF) }; }
    private static void writeU16le(ByteArrayOutputStream out, int v) {
        out.write(v & 0xFF); out.write((v >>> 8) & 0xFF);
    }
    private static void writeU32le(ByteArrayOutputStream out, int v) {
        out.write(v & 0xFF); out.write((v >>> 8) & 0xFF);
        out.write((v >>> 16) & 0xFF); out.write((v >>> 24) & 0xFF);
    }
    private static void writeU32le(byte[] b, int o, int v) {
        b[o]     = (byte)(v & 0xFF);
        b[o + 1] = (byte)((v >>> 8) & 0xFF);
        b[o + 2] = (byte)((v >>> 16) & 0xFF);
        b[o + 3] = (byte)((v >>> 24) & 0xFF);
    }

    private static File findChildCaseInsensitive(File dir, String name) {
        if (dir == null || !dir.isDirectory()) return null;
        File direct = new File(dir, name);
        if (direct.exists()) return direct;
        File[] list = dir.listFiles();
        if (list != null) {
            for (File f : list) if (f.getName().equalsIgnoreCase(name)) return f;
        }
        return null;
    }

    private static File findPathCaseInsensitive(File base, String... parts) {
        File cur = base;
        for (String p : parts) {
            cur = findChildCaseInsensitive(cur, p);
            if (cur == null) return null;
        }
        return cur;
    }

    private static byte[] readAllBytes(File f) throws Exception {
        byte[] out = new byte[(int) f.length()];
        try (FileInputStream fis = new FileInputStream(f)) {
            int off = 0;
            while (off < out.length) {
                int n = fis.read(out, off, out.length - off);
                if (n <= 0) break;
                off += n;
            }
        }
        return out;
    }

    private static void writeAllBytes(File f, byte[] data) throws Exception {
        try (FileOutputStream fos = new FileOutputStream(f)) {
            fos.write(data);
        }
    }

    private static String readUtf8(File f) {
        try {
            return new String(readAllBytes(f), StandardCharsets.UTF_8);
        } catch (Throwable ignored) { return ""; }
    }

    private static void writeUtf8(File f, String s) throws Exception {
        writeAllBytes(f, s.getBytes(StandardCharsets.UTF_8));
    }
}
