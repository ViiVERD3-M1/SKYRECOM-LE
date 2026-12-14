package com.skyrecom.le;

import android.content.Context;
import android.content.SharedPreferences;
import android.opengl.GLES20;
import android.os.Build;

import java.io.BufferedReader;
import java.io.FileReader;
import java.util.Locale;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

import javax.microedition.khronos.egl.EGL10;
import javax.microedition.khronos.egl.EGLConfig;
import javax.microedition.khronos.egl.EGLContext;
import javax.microedition.khronos.egl.EGLDisplay;
import javax.microedition.khronos.egl.EGLSurface;

/**
 * Automatic GPU / SoC Preset Detector for SKYRECOM LE.
 *
 * Implements the 4-tier Mali Valhall + Snapdragon 695+ preset matrix from README_AGENT.md:
 *   - TIER_MEDIUM (Max):     720p, Quality Medium, Shadow Low, 8x AF, FXAA Off, Sharpen 40%, Color Boost Cool
 *   - TIER_LOW_MEDIUM:       600p (1066x600), Quality Low-Med, Shadow Low, 4x AF, FXAA Off, Sharpen 40%, Color Boost Cool
 *   - TIER_LOW:              540p (960x540), Quality Low, Shadow Off, 2x AF, FXAA Off, Sharpen 40%, Color Boost Cool
 *   - TIER_VERY_LOW (Fall.): 480p (854x480), Quality Very Low, Shadow Off, AF Off, FXAA Off, Sharpen 40%, Color Boost Cool
 *
 * Dimensity 8300-Ultra (Mali-G615 MC6 / MT6897) is the highest preset tier (Médio).
 * Unlisted SoCs/GPUs safely fall back to Muito Baixo.
 */
public final class GpuPresetDetector {

    public static final int TIER_SURVIVAL   = 0; /* T0: Mali-G71/G72/G76, Adreno 5xx/61x, <=4 GB RAM */
    public static final int TIER_VERY_LOW   = 1;
    public static final int TIER_LOW        = 2;
    public static final int TIER_LOW_MEDIUM = 3;
    public static final int TIER_MEDIUM     = 4;
    public static final int TIER_HIGH       = 5; /* T5: Immortalis G715+/G925, Adreno 750+ (9000-class) */

    private static final String PREFS_NAME = "skyrecom_launcher";
    private static final String KEY_CACHED_GPU = "detected_gpu_renderer";

    public static final class PresetProfile {
        public final int tier;
        public final String tierLabel;
        public final String summary;
        public final String gpuRenderer;
        public final String socModel;

        /* Launcher config values */
        public final int quality;        /* 0=Baixa, 1=Média */
        public final int aspectMode;     /* 0=16:9 */
        public final int resPreset;      /* 1=480p, 2=540p, 3=720p, 7=Custom(1066x600) */
        public final int customW;
        public final int customH;
        public final int texQuality;     /* 0=Baixa, 1=Média */
        public final int shadowDetail;   /* 0=Baixo, 4=Off */
        public final int anisoLevel;     /* 0, 2, 4, 8 */
        public final int fxaaEnabled;    /* Always 0 */
        public final int decalQuantity;  /* 0=None, 1=Medium */
        public final int fadeGrass;      /* 0..7 */
        public final int maxTexDim;      /* 512 or 1024 */
        public final int sharpenPct;     /* Always 40 */
        public final String colorProfile;/* Always "cool" */

        PresetProfile(int tier, String tierLabel, String summary, String gpuRenderer, String socModel,
                      int quality, int resPreset, int customW, int customH,
                      int texQuality, int shadowDetail, int anisoLevel,
                      int decalQuantity, int fadeGrass, int maxTexDim) {
            this.tier = tier;
            this.tierLabel = tierLabel;
            this.summary = summary;
            this.gpuRenderer = gpuRenderer;
            this.socModel = socModel;
            this.quality = quality;
            this.aspectMode = 0;
            this.resPreset = resPreset;
            this.customW = customW;
            this.customH = customH;
            this.texQuality = texQuality;
            this.shadowDetail = shadowDetail;
            this.anisoLevel = anisoLevel;
            this.fxaaEnabled = 0;
            this.decalQuantity = decalQuantity;
            this.fadeGrass = fadeGrass;
            this.maxTexDim = maxTexDim;
            this.sharpenPct = 40;
            this.colorProfile = "cool";
        }
    }

    private GpuPresetDetector() {}

    public static PresetProfile detect(Context ctx) {
        String gpu = detectGpuRenderer(ctx);
        String soc = detectSocSignature();
        int tier = classifyTier(gpu, soc);
        long ramMb = totalRamMb(ctx);
        int capped = applyRamCap(tier, ramMb);
        String caps = capabilitySummary(ctx, gpu, soc, ramMb, tier, capped);
        android.util.Log.i("SKYRECOM_CAPS", caps);
        if (ctx != null) {
            ctx.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
                .edit().putString("detected_caps_summary", caps).apply();
        }
        return buildProfile(capped, gpu, soc);
    }

    /** Total device RAM in MiB (0 if unknown). */
    static long totalRamMb(Context ctx) {
        try {
            if (ctx == null) return 0L;
            android.app.ActivityManager am = (android.app.ActivityManager) ctx.getSystemService(Context.ACTIVITY_SERVICE);
            if (am == null) return 0L;
            android.app.ActivityManager.MemoryInfo mi = new android.app.ActivityManager.MemoryInfo();
            am.getMemoryInfo(mi);
            return mi.totalMem / (1024L * 1024L);
        } catch (Throwable t) { return 0L; }
    }

    /** Memory budget cap: Skyrim needs ~1.5-2.5 GB committed. Low-RAM devices step down so the
     *  low-memory killer does not take the process regardless of how strong the GPU is. */
    static int applyRamCap(int tier, long ramMb) {
        if (ramMb <= 0L) return tier;
        if (ramMb < 3600L) return Math.min(tier, TIER_SURVIVAL);
        if (ramMb < 5500L) return Math.min(tier, TIER_LOW);
        if (ramMb < 7500L) return Math.min(tier, TIER_MEDIUM);
        return tier;
    }

    static String capabilitySummary(Context ctx, String gpu, String soc, long ramMb, int rawTier, int tier) {
        StringBuilder sb = new StringBuilder(256);
        sb.append("caps{api=").append(Build.VERSION.SDK_INT)
          .append(" model=").append(Build.MODEL)
          .append(" soc='").append(soc).append('\'')
          .append(" gpu='").append(gpu).append('\'')
          .append(" ramMb=").append(ramMb)
          .append(" cores=").append(Runtime.getRuntime().availableProcessors());
        try {
            StringBuilder fr = new StringBuilder();
            for (int i = 0; i < 16; i++) {
                java.io.File f = new java.io.File("/sys/devices/system/cpu/cpu" + i + "/cpufreq/cpuinfo_max_freq");
                if (!f.isFile()) continue;
                try (BufferedReader br = new BufferedReader(new FileReader(f))) {
                    String l = br.readLine();
                    if (fr.length() > 0) fr.append(',');
                    fr.append(l == null ? "?" : l.trim());
                }
            }
            sb.append(" freqKHz=[").append(fr).append(']');
        } catch (Throwable ignored) {}
        try {
            if (ctx != null) {
                android.content.pm.PackageManager pm = ctx.getPackageManager();
                sb.append(" vkLevel=").append(pm.hasSystemFeature("android.hardware.vulkan.level") ? "yes" : "no");
                sb.append(" vkVersionFeature=").append(pm.hasSystemFeature("android.hardware.vulkan.version") ? "yes" : "no");
            }
        } catch (Throwable ignored) {}
        sb.append(" rawTier=").append(rawTier).append(" tier=").append(tier).append('}');
        return sb.toString();
    }

    private static PresetProfile buildProfile(int tier, String gpu, String soc) {
        switch (tier) {
            case TIER_HIGH:
                return new PresetProfile(
                    TIER_HIGH, "Alto",
                    "900p • Médio • Sombra Médio • 16x AF • FXAA Off • Nitidez 40% • Frio",
                    gpu, soc,
                    1, 4, 1600, 900,
                    1, 1, 16,
                    1, 5, 2048);
            case TIER_MEDIUM:
                return new PresetProfile(
                    TIER_MEDIUM, "Médio",
                    "720p • Médio • Sombra Baixo • 8x AF • FXAA Off • Nitidez 40% • Frio",
                    gpu, soc,
                    1, 3, 1280, 720,
                    1, 0, 8,
                    1, 3, 1024);
            case TIER_LOW_MEDIUM:
                return new PresetProfile(
                    TIER_LOW_MEDIUM, "Baixo–Médio",
                    "600p • Baixo–Médio • Sombra Baixo • 4x AF • FXAA Off • Nitidez 40% • Frio",
                    gpu, soc,
                    0, 7, 1066, 600,
                    1, 0, 4,
                    1, 2, 1024);
            case TIER_LOW:
                return new PresetProfile(
                    TIER_LOW, "Baixo",
                    "540p • Baixo • Sombra Off • 2x AF • FXAA Off • Nitidez 40% • Frio",
                    gpu, soc,
                    0, 2, 960, 540,
                    0, 4, 2,
                    0, 1, 1024);
            case TIER_SURVIVAL:
                return new PresetProfile(
                    TIER_SURVIVAL, "Sobrevivência",
                    "432p • Mínimo • Sem Sombra • AF Off • Textura 256 • Nitidez 40% • Frio",
                    gpu, soc,
                    0, 7, 768, 432,
                    0, 4, 0,
                    0, 0, 256);
            case TIER_VERY_LOW:
            default:
                return new PresetProfile(
                    TIER_VERY_LOW, "Muito Baixo",
                    "480p • Muito Baixo • Sombra Off • AF Off • FXAA Off • Nitidez 40% • Frio",
                    gpu, soc,
                    0, 1, 854, 480,
                    0, 4, 0,
                    0, 0, 512);
        }
    }

    static int classifyTier(String gpuRaw, String socRaw) {
        String gpu = (gpuRaw == null ? "" : gpuRaw).toLowerCase(Locale.ROOT);
        String soc = (socRaw == null ? "" : socRaw).toLowerCase(Locale.ROOT);
        String combined = gpu + " " + soc;

        /* --------------------------------------------------------------------
         * 1. Snapdragon / Qualcomm Adreno classification
         * -------------------------------------------------------------------- */
        if (gpu.contains("adreno")) {
            Matcher m = Pattern.compile("adreno[^0-9]*([0-9]{3})([a-z]?)").matcher(gpu);
            if (m.find()) {
                int num = parseIntSafe(m.group(1), 0);
                /* T5 Alto: Adreno 750 (8 Gen 3) e 8xx (8 Elite / Adreno 830) */
                if (num >= 750) {
                    return TIER_HIGH;
                }
                /* Tier Médio (Máximo): Adreno 725, 730, 732, 735, 740 (7+ Gen 2-3, 8 Gen 1-2) */
                if (num == 740 || num == 735 || num == 732 || num == 730 || num == 725) {
                    return TIER_MEDIUM;
                }
                /* Tier Baixo–Médio: Adreno 650 (SD 865/870), 660 (SD 888/888+), 720 (SD 7 Gen 3) */
                if (num == 720 || num == 660 || num == 650) {
                    return TIER_LOW_MEDIUM;
                }
                /* Tier Baixo: Adreno 642/642L (SD 778G/778G+), 662/644 (SD 7 Gen 1), 710 (SD 7s Gen 2 / 6 Gen 1) */
                if (num == 710 || num == 662 || num == 644 || num == 642) {
                    return TIER_LOW;
                }
                /* T0 Sobrevivência: Adreno 5xx e 610/612/615/616/618 (SD 450-680 antigos) */
                if (num < 619) {
                    return TIER_SURVIVAL;
                }
                /* Tier Muito Baixo: Adreno 619 (SD 695) and all older/unlisted Adreno GPUs */
                return TIER_VERY_LOW;
            }
        }

        /* Explicit Qualcomm SoC fallback when renderer string is generic */
        if (containsAny(soc, "sm8750", "sm8650")) {
            return TIER_HIGH;
        }
        if (containsAny(soc, "sm8635", "sm8550", "sm8475", "sm8450", "sm7675", "sm7475")) {
            return TIER_MEDIUM;
        }
        if (containsAny(soc, "sm8350", "sm8250", "sm7550")) {
            return TIER_LOW_MEDIUM;
        }
        if (containsAny(soc, "sm7450", "sm7435", "sm7325", "sm6450")) {
            return TIER_LOW;
        }
        if (containsAny(soc, "sm6375")) {
            return TIER_VERY_LOW;
        }

        /* --------------------------------------------------------------------
         * 2. Arm Mali / Immortalis (MediaTek Dimensity / Exynos / Unisoc)
         * -------------------------------------------------------------------- */
        /* Explicit Unisoc T760 / T8100 / T765 / T8200 MUST fall into Muito Baixo */
        if (containsAny(combined, "t760", "t765", "t8100", "t8200", "ums9620", "ums9621")) {
            return TIER_VERY_LOW;
        }
        /* Explicit Unisoc T820 / T770 -> Baixo */
        if (containsAny(combined, "t820", "t770")) {
            return TIER_LOW;
        }

        /* T5 Alto: Immortalis-G715+ (D9200), G720 MC10+ / Immortalis-G720 (D9300), G925 (D9400), G710 MC10 (D9000) */
        if (containsAny(combined, "immortalis", "g925", "mt6991", "mt6989", "mt6985", "dimensity 9400",
                        "dimensity 9300", "dimensity 9200", "dimensity 9000", "mt6983")
            || (gpu.contains("g720") && (gpu.contains("mc10") || gpu.contains("mc11") || gpu.contains("mc12")))) {
            return TIER_HIGH;
        }
        /* T0 Sobrevivência: Bifrost gen1/2 (G71/G72/G76/G51) e Midgard (Mali-T) */
        if (gpu.contains("g71") || gpu.contains("g72") || gpu.contains("g76") || gpu.contains("g51")
            || gpu.matches(".*mali[- ]?t[0-9]{3}.*")
            || containsAny(soc, "kirin 970", "kirin 960", "kirin 980", "exynos 9810", "exynos 8895",
                           "exynos 9820", "mt6771", "mt6779", "mt6785")) {
            return TIER_SURVIVAL;
        }
        /* Tier Médio (Máximo): Dimensity 8300/8300-Ultra/8350, 8400, Exynos 2100 */
        if (containsAny(gpu, "g925", "g720", "g715", "g710")) {
            return TIER_MEDIUM;
        }
        if (containsAny(soc, "mt6897", "mt6899", "mt6983", "mt6985", "mt6989", "mt6991",
                        "dimensity 8300", "dimensity 8350", "dimensity 8400",
                        "dimensity 9000", "dimensity 9200", "dimensity 9300", "dimensity 9400",
                        "exynos 2100", "s5e9840", "exynos2100")) {
            return TIER_MEDIUM;
        }
        if (gpu.contains("g615")) {
            /* Mali-G615 MC2 (Dimensity 7300/7350) -> Baixo; Mali-G615 MC6 (Dimensity 8300/8350) -> Médio */
            if (gpu.contains("mc2") || gpu.contains("mp2") || containsAny(soc, "mt6878", "dimensity 7300", "dimensity 7350")) {
                return TIER_LOW;
            }
            if (gpu.contains("mc6") || gpu.contains("mp6")) {
                return TIER_MEDIUM;
            }
            return TIER_LOW; /* Unspecified G615 core count -> conservative */
        }
        if (gpu.contains("g78")) {
            /* Exynos 2100 = Mali-G78 MP14 -> Médio; Exynos 1080 = Mali-G78 MP10 -> Baixo-Médio */
            if (gpu.contains("mp14") || gpu.contains("mc14") || gpu.contains("mp24")) {
                return TIER_MEDIUM;
            }
            if (gpu.contains("mp10") || gpu.contains("mc10") || containsAny(soc, "exynos 1080", "exynos1080", "s5e9815")) {
                return TIER_LOW_MEDIUM;
            }
            return TIER_LOW_MEDIUM;
        }

        /* Tier Baixo–Médio: Mali-G610 MC6 (D8000/8100/8200), Mali-G77 (D1000/1100/1200/8020/8050, Exynos 990) */
        if (gpu.contains("g77") || containsAny(soc, "mt6895", "mt6893", "mt6889", "mt6891",
                                               "dimensity 8000", "dimensity 8100", "dimensity 8200",
                                               "dimensity 8020", "dimensity 8050",
                                               "dimensity 1000", "dimensity 1100", "dimensity 1200",
                                               "exynos 990", "exynos990", "exynos 1080", "exynos1080")) {
            return TIER_LOW_MEDIUM;
        }
        if (gpu.contains("g610")) {
            /* Mali-G610 MC6 -> Baixo-Médio; Mali-G610 MC4 (Dimensity 7200) -> Baixo */
            if (gpu.contains("mc6") || gpu.contains("mp6")) {
                return TIER_LOW_MEDIUM;
            }
            if (gpu.contains("mc4") || gpu.contains("mp4") || containsAny(soc, "mt6886", "dimensity 7200")) {
                return TIER_LOW;
            }
            return TIER_LOW;
        }

        /* Tier Baixo: Mali-G68 MC4/MP4/MP5 (D7050/1080/920/900, Exynos 1280/1380), Mali-G57 MC4/MC5 (D800/820) */
        if (gpu.contains("g68")) {
            if (gpu.contains("mp2") || gpu.contains("mc2") || containsAny(soc, "exynos 1330", "exynos1330", "s5e8535")) {
                return TIER_VERY_LOW;
            }
            if (gpu.contains("mc4") || gpu.contains("mp4") || gpu.contains("mp5") || gpu.contains("mc5")
                || containsAny(soc, "mt6877", "dimensity 7050", "dimensity 1080", "dimensity 920", "dimensity 900",
                               "exynos 1280", "exynos 1380", "s5e8825", "s5e8835")) {
                return TIER_LOW;
            }
            return TIER_VERY_LOW;
        }
        if (gpu.contains("g57")) {
            if (gpu.contains("mc4") || gpu.contains("mc5") || gpu.contains("mp4") || gpu.contains("mp5")
                || containsAny(soc, "mt6873", "mt6875", "dimensity 800", "dimensity 820")) {
                return TIER_LOW;
            }
            return TIER_VERY_LOW; /* Mali-G57 MC2 (D6100+/6300/700/720/810/6020/6080, Helio G96/G99/G100) */
        }

        /* Explicit MediaTek Tier Baixo fallback */
        if (containsAny(soc, "mt6886", "mt6878", "mt6877", "mt6875", "mt6873",
                        "dimensity 7200", "dimensity 7300", "dimensity 7350",
                        "dimensity 7050", "dimensity 1080", "dimensity 920", "dimensity 900",
                        "dimensity 800", "dimensity 820", "exynos 1280", "exynos 1380")) {
            return TIER_LOW;
        }

        /* All unlisted GPUs / SoCs fall back to Muito Baixo */
        return TIER_VERY_LOW;
    }

    public static String detectGpuRenderer(Context ctx) {
        if (ctx != null) {
            SharedPreferences sp = ctx.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE);
            String cached = sp.getString(KEY_CACHED_GPU, "");
            if (cached != null && !cached.isEmpty()) return cached;
        }
        String renderer = queryEglRenderer();
        if (renderer == null || renderer.trim().isEmpty()) {
            renderer = "GPU Desconhecida";
        } else if (ctx != null) {
            ctx.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
                .edit().putString(KEY_CACHED_GPU, renderer).apply();
        }
        return renderer;
    }

    private static String queryEglRenderer() {
        EGL10 egl = null;
        EGLDisplay dpy = null;
        EGLContext ctx = null;
        EGLSurface surf = null;
        try {
            egl = (EGL10) EGLContext.getEGL();
            dpy = egl.eglGetDisplay(EGL10.EGL_DEFAULT_DISPLAY);
            if (dpy == null || dpy == EGL10.EGL_NO_DISPLAY) return "";
            int[] ver = new int[2];
            if (!egl.eglInitialize(dpy, ver)) return "";
            int[] cfgSpec = {
                EGL10.EGL_SURFACE_TYPE, EGL10.EGL_PBUFFER_BIT,
                EGL10.EGL_RENDERABLE_TYPE, 4, /* EGL_OPENGL_ES2_BIT */
                EGL10.EGL_RED_SIZE, 8, EGL10.EGL_GREEN_SIZE, 8, EGL10.EGL_BLUE_SIZE, 8,
                EGL10.EGL_NONE
            };
            EGLConfig[] cfgs = new EGLConfig[1];
            int[] numCfg = new int[1];
            if (!egl.eglChooseConfig(dpy, cfgSpec, cfgs, 1, numCfg) || numCfg[0] <= 0) return "";
            int[] ctxAttr = { 0x3098 /* EGL_CONTEXT_CLIENT_VERSION */, 2, EGL10.EGL_NONE };
            ctx = egl.eglCreateContext(dpy, cfgs[0], EGL10.EGL_NO_CONTEXT, ctxAttr);
            if (ctx == null || ctx == EGL10.EGL_NO_CONTEXT) return "";
            int[] surfAttr = { EGL10.EGL_WIDTH, 1, EGL10.EGL_HEIGHT, 1, EGL10.EGL_NONE };
            surf = egl.eglCreatePbufferSurface(dpy, cfgs[0], surfAttr);
            if (surf == null || surf == EGL10.EGL_NO_SURFACE) return "";
            if (!egl.eglMakeCurrent(dpy, surf, surf, ctx)) return "";
            String r = GLES20.glGetString(GLES20.GL_RENDERER);
            return r != null ? r.trim() : "";
        } catch (Throwable ignored) {
            return "";
        } finally {
            try {
                if (egl != null && dpy != null && dpy != EGL10.EGL_NO_DISPLAY) {
                    egl.eglMakeCurrent(dpy, EGL10.EGL_NO_SURFACE, EGL10.EGL_NO_SURFACE, EGL10.EGL_NO_CONTEXT);
                    if (surf != null && surf != EGL10.EGL_NO_SURFACE) egl.eglDestroySurface(dpy, surf);
                    if (ctx != null && ctx != EGL10.EGL_NO_CONTEXT) egl.eglDestroyContext(dpy, ctx);
                    egl.eglTerminate(dpy);
                }
            } catch (Throwable ignored) {}
        }
    }

    public static String detectSocSignature() {
        StringBuilder sb = new StringBuilder();
        if (Build.VERSION.SDK_INT >= 31) {
            try {
                if (Build.SOC_MODEL != null && !Build.SOC_MODEL.isEmpty()) sb.append(Build.SOC_MODEL).append(' ');
            } catch (Throwable ignored) {}
        }
        if (Build.HARDWARE != null) sb.append(Build.HARDWARE).append(' ');
        if (Build.BOARD != null) sb.append(Build.BOARD).append(' ');
        try (BufferedReader br = new BufferedReader(new FileReader("/proc/cpuinfo"))) {
            String line;
            int count = 0;
            while ((line = br.readLine()) != null && count++ < 80) {
                String low = line.toLowerCase(Locale.ROOT);
                if (low.startsWith("hardware")) {
                    int col = line.indexOf(':');
                    if (col >= 0) sb.append(line.substring(col + 1).trim()).append(' ');
                    break;
                }
            }
        } catch (Throwable ignored) {}
        return sb.toString().trim();
    }

    private static boolean containsAny(String haystack, String... needles) {
        for (String n : needles) {
            if (haystack.contains(n)) return true;
        }
        return false;
    }

    private static int parseIntSafe(String s, int def) {
        try { return Integer.parseInt(s); } catch (Throwable ignored) { return def; }
    }
}
