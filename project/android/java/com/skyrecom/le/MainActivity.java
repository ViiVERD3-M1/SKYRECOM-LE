package com.skyrecom.le;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.Dialog;
import android.app.ProgressDialog;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PorterDuff;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.RenderEffect;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.graphics.drawable.BitmapDrawable;
import android.graphics.drawable.ClipDrawable;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.LayerDrawable;
import android.hardware.input.InputManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.provider.DocumentsContract;
import android.provider.OpenableColumns;
import android.provider.Settings;
import android.text.Editable;
import android.text.InputType;
import android.text.TextWatcher;
import android.util.DisplayMetrics;
import android.util.Log;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.AdapterView;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.Spinner;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Date;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * SKYRECOM LE — Reformulated Dual-Theme Nordic Launcher (Chuva / Neve).
 *
 * Submenus:
 *  - JOGAR: Direct Skyrim LE launch via SkyrimSDLActivity
 *  - LOAD (N): Save browser with .ess thumbnails, Direct Load, and Multiseleção batch delete
 *  - OPÇÕES: 4 tabs (Gráficos, Controles, Na Tela, Geral) + Audio Loudness EQ + Theme switcher
 *  - MODS: 2 tabs (Mods with ZIP/7z/RAR + interactive FOMOD wizard, Plugins load order)
 */
public class MainActivity extends Activity implements SurfaceHolder.Callback {
    private static final String TAG = "SKYRECOM_APP";
    private static final int REQ_PICK_FOLDER = 1001;
    private static final int REQ_PICK_GPU_DRIVER_ZIP = 1002;
    private static final int REQ_PICK_MOD_ARCHIVE = 1003;
    private static final int REQ_LEGACY_STORAGE = 1004;
    private static final int REQ_IMPORT_INI = 1005;
    private static final int REQ_EXPORT_INI = 1006;
    private static final int REQ_IMPORT_SAVE = 1007;
    private static final int REQ_PICK_LAUNCHER_BG = 1008;
    private static final int REQ_PICK_SKSE_ARCHIVE = 1009;
    private static final int REQ_EXPORT_MODLIST = 1010;
    private static final int REQ_IMPORT_MODLIST = 1011;

    private static final String PREFS_NAME = "skyrecom_launcher";
    private static final String KEY_GAME_ROOT = "game_root";
    private static final String KEY_AUDIO_AMP = "audio_amp_level";
    private static final String KEY_TOUCH_MAP   = "touch_map_enabled";
    private static final String KEY_MALVYR_MTE_MODE = "malvyr_mte_mode";
    private static final String KEY_MTE_CACHE_MB    = "malvyr_mte_cache_mb";
    private static final String KEY_GFX_BACKEND   = "gfx_backend";
    private static final String KEY_MALVYR_TRACE  = "malvyr_trace_unsupported";
    public static final String KEY_SHADER_INDICATOR = "show_shader_compile_indicator";
    public static final String KEY_LARGE_FONTS = "large_fonts_enabled";
    public static final String KEY_LARGE_FONT_LEVEL = "large_fonts_level";
    private static final String[] LARGE_FONT_LABELS = { "Desligado", "Nível 1 (Grande)", "Nível 2 (Extra Grande)" };
    private final java.util.concurrent.ExecutorService launcherIoExecutor =
        java.util.concurrent.Executors.newSingleThreadExecutor();
    private static final String KEY_ONBOARDING_DONE = "onboarding_v1_done";
    private static final String KEY_PENDING_ONBOARDING_PRESET = "pending_onboarding_gpu_preset";
    private static final String KEY_PENDING_ONBOARDING_FPS    = "pending_onboarding_fps";
    private static final String KEY_MODS_WARN_ACK   = "mods_experimental_warn_ack";
    private static final String EXTERNAL_BOOKMARK_PATH = "/storage/emulated/0/Documents/SKYRECOM_LE/last_game_root.txt";

    private static final int[] ANISO_VALUES        = { 0, 2, 4, 8, 16 };
    private static final int[] MAX_TEX_DIM_VALUES  = { 256, 512, 1024, 2048, 0 };
    private static final int[] VRAM_LIMIT_VALUES   = { 0, 512, 1024, 1536, 2048, 2560, 3072, 4096 };
    private static final int[] SHADOW_VALUES       = { 4, 0, 1, 2, 3 }; /* 4=Off, 0=Low, 1=Med, 2=High, 3=Ultra */
    private static final int[] UGRID_VALUES        = { 5, 3 }; /* Creation Engine odd-only: 5 (5x5, buf=36), 3 (3x3, buf=16) */
    private static final String[] BCN_MODE_KEYS    = { "mte_auto", "mte_on", "off" };
    private static final int[] BCN_CACHE_MB_VALUES = { 256, 512, 1024, 2048, 0 };
    private static final int[] POST_SHARPEN_VALUES = { 0, 15, 25, 40, 75, 100 };
    private static final String[] POST_UPSCALER_KEYS = { "off", "balanced", "quality" };
    private static final String[] POST_SHARPEN_MODE_KEYS = { "classic", "adaptive" };
    private static final String[] POST_COLOR_KEYS  = { "off", "natural", "vivid", "cool" };

    /* Native JNI bindings (100% ABI-compatible with libskyrecom_m08_host.so) */
    private static native void nativeOnSurfaceReady(android.view.Surface surface);
    private static native void nativeOnSurfaceDestroyed();
    private static native String nativeValidateAndEnsureWorkspace(String gameRoot);
    private static native int[] nativeGetPresetValues(int quality);
    private static native int[] nativeLoadConfig(String gameRoot, int natW, int natH);
    private static native String nativeSaveAndApplyConfig(String gameRoot, int natW, int natH, int[] params);
    private static native String nativeRunStage1MalvyrAbiSelfTest(String gameRoot, int resW, int resH);
    private static native String nativeStartSkyrimEngine(String gameRoot, boolean allowWinMain);
    private static native String nativeGetLiveMonitorJson(String gameRoot);
    public static native String nativeLoadGamepadConfig(String gameRoot);
    public static native boolean nativeSaveGamepadConfig(String gameRoot, String serialized);
    public static native String nativeResetGamepadConfig(String gameRoot);
    private static native String nativeGetGameLanguage(String gameRoot);
    private static native boolean nativeSetGameLanguage(String gameRoot, String language);
    public interface ShaderPrecompileCallback {
        void onProgress(int done, int total, int compiledNew, int skippedCached);
    }
    static native int nativePrecompileAllShaders(String gameRoot, String stateDir, ShaderPrecompileCallback cb);
    private static native void nativeCancelPrecompileShaders();

    static {
        try {
            System.loadLibrary("c++_shared");
            System.loadLibrary("SDL3");
            System.loadLibrary("avutil");
            System.loadLibrary("avcodec");
            System.loadLibrary("FAudio");
            System.loadLibrary("TESV");
            System.loadLibrary("skyrecom_m08_host");
            Log.i(TAG, "Loaded native stack cleanly (MALVYR 9 deferred for adrenotools).");
        } catch (Throwable t) {
            Log.e(TAG, "Native library load error", t);
        }
    }

    /* Active Theme & Root Views */
    private LauncherTheme theme;
    private FrameLayout rootFrame;
    private ImageView bgImageView;
    private LinearLayout mainMenuLayer;
    private FrameLayout modalBackdrop;
    private LinearLayout modalBox;
    private LinearLayout modalHeaderWrap;
    private LinearLayout modalHeaderLeftBox;
    private TextView modalTitleTv;
    private LinearLayout modalMetaBox;
    private LinearLayout modalTabsBar;
    private LinearLayout modalSubTabsBar;
    private ScrollView modalBodyScroll;
    private LinearLayout modalBodyContainer;
    private LinearLayout modalFooterBar;

    private Button btnMainPlay, btnMainLoad, btnMainOptions, btnMainMods;
    private Button btnLangSwitch;
    private Button btnCredits;
    private ImageView logoImageView;
    private boolean bitmapsReleasedOnStop = false;
    private TextView tvHomeStatus;
    private TextView tvVersionBadge;
    private TextView tvFooterTitle;
    private TextView tvAuthorSig;
    private String pendingGameLang = "ENGLISH";

    private String currentModal = null; /* "load" | "mods" | "options" | "credits" | "onboarding_1" | "onboarding_2" | "onboarding_3" */
    private boolean onboardingShadersRunning = false;
    private String activeModsTab = "mods"; /* "mods" | "plugins" | "animations" */
    private String activeOptTab = "graficos"; /* "graficos" | "controles" | "na_tela" | "geral" | "ini" */
    private String activeGfxSubTab = "graficos"; /* "graficos" | "imagem" | "desempenho" */
    private String activeIniSubTab = "skyrim"; /* "skyrim" | "prefs" */
    private EditText etIniEditor;
    private String iniEditorLoadedKey = "";
    private String iniEditorBuffer = "";
    private boolean iniEditorDirty = false;

    /* Onboarding & GPU auto-detection state */
    private GpuPresetDetector.PresetProfile detectedGpuPreset = null;
    private int onboardingFps = 60;
    private boolean onboardingPermAutoRequested = false;

    /* LOAD submenu state */
    private List<EssSaveParser.SaveEntry> cachedSaves = new ArrayList<>();
    private String selectedSaveFile = null;
    private boolean loadMultiSelect = false;
    private final Set<String> multiSaveFiles = new HashSet<>();

    /* MODS submenu state */
    private List<ModManager.ModEntry> cachedMods = new ArrayList<>();
    private List<ModManager.PluginEntry> cachedPlugins = new ArrayList<>();
    private boolean modsMultiSelect = false;
    private final Set<String> multiModIds = new HashSet<>();
    private String modSearchQuery = "";
    private Runnable applyModSearchFilter = null;
    private volatile String lastLegacyDedupRoot = "";
    private final Set<String> pendingReenabledPlugins = new HashSet<>();
    private final Map<String, Bitmap> modPreviewCache = new LinkedHashMap<>();
    private final java.util.concurrent.ExecutorService modThumbExecutor =
        java.util.concurrent.Executors.newFixedThreadPool(2);
    private Bitmap cachedFallbackThumb = null;
    private String cachedFallbackThumbKey = "";
    private volatile boolean cachedSkseAvailable = false;
    private volatile boolean cachedAnimPending = false;
    private volatile BehaviorEngineManager.ScanResult cachedBehaviorScan = null;
    private volatile boolean behaviorScanLoading = false;
    private volatile boolean behaviorGenRunning = false;
    private volatile int behaviorGenPercent = 0;
    private volatile String behaviorGenStatus = "";
    private volatile String behaviorGenLastError = "";
    private final List<String> behaviorGenLogs = new ArrayList<>();
    private final Map<String, Boolean> behaviorPatchSelection = new LinkedHashMap<>();
    private ProgressBar behaviorProgressBarRef = null;
    private TextView behaviorProgressLabelRef = null;
    private TextView behaviorConsoleLogRef = null;
    private ScrollView behaviorConsoleScrollRef = null;
    private String lastModalScrollKey = "";
    private Dialog physMapperDialog = null;
    private Runnable physMapperRebuild = null;

    /* Persisted config fields (mirrored across tabs even when modal rebuilds) */
    private String gameRoot = "";
    private int physicalW = 1280, physicalH = 720;
    private int activeRenderW = 1280, activeRenderH = 720;
    private boolean installValid = false;
    private String lastInstallMsg = "Nenhuma pasta selecionada.";
    private boolean lastStorageGranted = false;
    private boolean permPromptShown = false;

    /* Native 30-int config mirror */
    private int cfgQuality = 1, cfgAspect = 0, cfgRes = 3, cfgAniso = 4;
    private int cfgFxaa = 0, cfgFps = 60, cfgVsync = 0;
    private int cfgTexQ = 1, cfgRadial = 1, cfgShadow = 1, cfgDecal = 1;
    private int cfgWLand = 1, cfgWTree = 1, cfgWObj = 0, cfgWSky = 0;
    private int cfgFadeObj = 5, cfgFadeAct = 5, cfgFadeGrass = 3, cfgFadeSpec = 5, cfgFadeLight = 10, cfgFadeItem = 4;
    private int cfgDistDetail = 1, cfgObjDetailFade = 1;
    private int cfgDlcMask = 0x1F;
    private int cfgMalvyrHud = 0, cfgSkipBink = 0, cfgCustomW = 1280, cfgCustomH = 720, cfgMalvyrAsync = 1;
    private int cfgStretch = 0;
    private int cfgUltrawideFix = 1;
    private int cfgUgrids = 5;
    private EditText etCustomW, etCustomH;
    private boolean advExpanded = false;
    private boolean monitorExpanded = false;

    /* Live references inside Options tabs for physical gamepad button mapper */
    private TextView tvPhysPadStatus;
    private TextView tvPhysPadLiveInput;
    private int pendingRemapActionIdx = -1;
    private Runnable physPadChangeListener;
    private List<GpuDriverManager.DriverInfo> gpuDrivers = new ArrayList<>();
    private boolean suppressEvents = false;

    /* Zero-polling event-driven launcher gamepad navigation (completely isolated from gameplay XInput) */
    private TextView tvHomeGamepadHints;
    private TextView tvModalGamepadHints;
    private Button activeFooterApplyBtn;
    private Button activeFooterResetBtn;
    private Button activeFooterBackBtn;
    private View activeShortcutL3Btn;
    private View activeShortcutR3Btn;
    private boolean launcherGamepadNavActive = false;
    private int launcherGamepadThemeHint = -1; /* -1 = none connected; 0 = Xbox; 1 = PS; 2 = Nintendo */
    private long lastStickNavUptimeMs = 0L;
    private int lastStickNavDir = 0;
    private boolean launcherLtHeld = false;
    private boolean launcherRtHeld = false;
    private long lastTabSwitchUptimeMs = 0L;
    private GradientDrawable launcherFocusRing;
    private View lastFocusRingView;

    /* Legacy SurfaceHolder fallback (kept for autoMode bootstrap compatibility) */
    private SurfaceView surfaceView;
    private boolean autoLaunched = false;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            WindowManager.LayoutParams lp = getWindow().getAttributes();
            lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            getWindow().setAttributes(lp);
        }
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);

        DisplayMetrics dm = new DisplayMetrics();
        getWindowManager().getDefaultDisplay().getRealMetrics(dm);
        physicalW = Math.max(dm.widthPixels, dm.heightPixels);
        physicalH = Math.min(dm.widthPixels, dm.heightPixels);

        theme = LauncherTheme.current(this);
        PhysicalControllerManager.getInstance().ensureStarted(this);
        buildShellUi();
        applyImmersiveFullscreen();

        String savedRoot = getSharedPreferences(PREFS_NAME, MODE_PRIVATE).getString(KEY_GAME_ROOT, "");
        String extraRoot = getIntent() != null ? getIntent().getStringExtra("game_root") : null;
        if (extraRoot != null && !extraRoot.isEmpty()) {
            savedRoot = extraRoot;
            persistGameRoot(savedRoot);
        } else if (savedRoot.isEmpty() && hasAllStorageAccess()) {
            String restored = readExternalBookmark();
            if (!restored.isEmpty()) {
                savedRoot = restored;
                getSharedPreferences(PREFS_NAME, MODE_PRIVATE).edit().putString(KEY_GAME_ROOT, savedRoot).apply();
            }
        }
        gameRoot = savedRoot;
        lastStorageGranted = hasAllStorageAccess();
        refreshValidationAndConfig();
        if (!installValid) {
            /* Ensure in-memory defaults always match the detected GPU/RAM preset (never hardcoded Poco X6 Pro defaults) */
            detectedGpuPreset = GpuPresetDetector.detect(this);
            applyGpuPresetProfile(detectedGpuPreset);
            int savedOnbFps = getSharedPreferences(PREFS_NAME, MODE_PRIVATE).getInt(KEY_PENDING_ONBOARDING_FPS, 60);
            cfgFps = (savedOnbFps == 30 || savedOnbFps == 45 || savedOnbFps == 60) ? savedOnbFps : 60;
        }

        String pendingAutoMode = getIntent() != null ? getIntent().getStringExtra("skyrecom_mode") : null;
        boolean onboardingDone = getSharedPreferences(PREFS_NAME, MODE_PRIVATE).getBoolean(KEY_ONBOARDING_DONE, false);
        if ((pendingAutoMode == null || pendingAutoMode.isEmpty()) && !onboardingDone) {
            detectedGpuPreset = GpuPresetDetector.detect(this);
            onboardingFps = (cfgFps == 30 || cfgFps == 45 || cfgFps == 60) ? cfgFps : 60;
            openModal("onboarding_1");
        } else if (!lastStorageGranted && (pendingAutoMode == null || pendingAutoMode.isEmpty())) {
            promptStorageAccessIfNeeded();
        }
        if (pendingAutoMode != null && !pendingAutoMode.isEmpty()) {
            String extraBcnMode = getIntent() != null ? getIntent().getStringExtra("bcn_mode") : null;
            if (extraBcnMode != null && !extraBcnMode.isEmpty()) {
                for (String k : BCN_MODE_KEYS) {
                    if (k.equals(extraBcnMode)) {
                        getSharedPreferences(PREFS_NAME, MODE_PRIVATE).edit().putString(KEY_MALVYR_MTE_MODE, extraBcnMode).apply();
                        break;
                    }
                }
            }
            String extraGfxBackend = getIntent() != null ? getIntent().getStringExtra("gfx_backend") : null;
            if (extraGfxBackend != null && !extraGfxBackend.isEmpty()) {
                getSharedPreferences(PREFS_NAME, MODE_PRIVATE).edit().putString(KEY_GFX_BACKEND, "malvyr9").apply();
            }
            if (getIntent() != null && getIntent().hasExtra("malvyr_trace_unsupported")) {
                boolean tr = getIntent().getBooleanExtra("malvyr_trace_unsupported", false);
                if (!tr) {
                    String trStr = getIntent().getStringExtra("malvyr_trace_unsupported");
                    tr = "1".equals(trStr) || "true".equalsIgnoreCase(trStr);
                }
                getSharedPreferences(PREFS_NAME, MODE_PRIVATE).edit().putBoolean(KEY_MALVYR_TRACE, tr).apply();
            }
            String extraLoadSave = getIntent() != null ? getIntent().getStringExtra("load_save") : null;
            boolean allowWinMain = "winmain".equalsIgnoreCase(pendingAutoMode);
            boolean stage1Only = "stage1".equalsIgnoreCase(pendingAutoMode);
            if (stage1Only || allowWinMain || "bootstrap".equalsIgnoreCase(pendingAutoMode)) {
                launchEngineSurfaceInternal(stage1Only, allowWinMain, extraLoadSave != null ? extraLoadSave : "");
            }
        }
    }

    @Override
    protected void onStart() {
        super.onStart();
        if (bitmapsReleasedOnStop) {
            bitmapsReleasedOnStop = false;
            if (logoImageView != null) {
                Bitmap logoBmp = LauncherTheme.loadAssetBitmap(this, "ui/logo_skyrecom_le.png");
                if (logoBmp != null) logoImageView.setImageBitmap(logoBmp);
            }
            applyThemeToShell();
        }
    }

    @Override
    protected void onStop() {
        super.onStop();
        if ("options".equals(currentModal) && installValid && !gameRoot.isEmpty()) {
            saveCurrentSettings(false);
        }
        /* Onda 1: Release heavy launcher Bitmaps (~25-40 MB) while SkyrimSDLActivity is in foreground */
        if (bgImageView != null) bgImageView.setImageBitmap(null);
        if (logoImageView != null) logoImageView.setImageBitmap(null);
        synchronized (modPreviewCache) { modPreviewCache.clear(); }
        cachedFallbackThumb = null;
        cachedFallbackThumbKey = "";
        LauncherTheme.clearBitmapCache();
        bitmapsReleasedOnStop = true;
    }

    @Override
    protected void onResume() {
        super.onResume();
        applyImmersiveFullscreen();
        boolean grantedNow = hasAllStorageAccess();
        if (grantedNow && !lastStorageGranted) {
            if (gameRoot.isEmpty()) {
                String restored = readExternalBookmark();
                if (!restored.isEmpty()) gameRoot = restored;
            }
            refreshValidationAndConfig();
        }
        lastStorageGranted = grantedNow;
        if (installValid && !gameRoot.isEmpty()) {
            final String rootSnap = gameRoot;
            final int pw = physicalW, ph = physicalH;
            launcherIoExecutor.execute(() -> {
                try {
                    int[] c = nativeLoadConfig(rootSnap, pw, ph);
                    if (c != null && c.length >= 6) {
                        final int fx = c[4];
                        final int fl = (c[5] == 30 || c[5] == 45) ? c[5] : 60;
                        runOnUiThread(() -> {
                            cfgFxaa = fx;
                            cfgFps = fl;
                            if (cfgFxaa != 0) {
                                getSharedPreferences(PREFS_NAME, MODE_PRIVATE).edit()
                                    .putInt("malvyr_post_smaa_level", 0)
                                    .putBoolean("malvyr_post_smaa", false).apply();
                            }
                            updateHomeStatusText();
                        });
                    }
                } catch (Throwable ignored) {}
            });
        }
        if (installValid && !gameRoot.isEmpty() && grantedNow && !gameRoot.equals(lastLegacyDedupRoot)) {
            final String dedupRoot = gameRoot;
            lastLegacyDedupRoot = dedupRoot;
            /* Dedicated low-priority background thread: NEVER starve launcherIoExecutor (Load/Mods/Options)! */
            Thread dedupThread = new Thread(() -> {
                try {
                    new ModManager(dedupRoot).reclaimLegacyDuplicates();
                } catch (Throwable ignored) {}
            }, "skyrecom-mod-dedup");
            dedupThread.setPriority(Thread.MIN_PRIORITY);
            dedupThread.setDaemon(true);
            dedupThread.start();
        }
        updateLoadButtonCounter();
        if ("load".equals(currentModal)) {
            final String rootSnap = gameRoot;
            final boolean hasPerm = grantedNow;
            launcherIoExecutor.execute(() -> {
                final List<EssSaveParser.SaveEntry> fresh = (hasPerm && !rootSnap.isEmpty())
                    ? EssSaveParser.scanSaves(rootSnap) : Collections.emptyList();
                runOnUiThread(() -> {
                    cachedSaves = fresh;
                    if (selectedSaveFile == null && !cachedSaves.isEmpty()) {
                        selectedSaveFile = cachedSaves.get(0).fileName;
                    } else if (selectedSaveFile != null) {
                        boolean still = false;
                        for (EssSaveParser.SaveEntry s : cachedSaves) {
                            if (s.fileName.equals(selectedSaveFile)) { still = true; break; }
                        }
                        if (!still) selectedSaveFile = cachedSaves.isEmpty() ? null : cachedSaves.get(0).fileName;
                    }
                    if ("load".equals(currentModal)) renderModal();
                });
            });
        }
        registerPhysPadDeviceListener();
    }

    @Override
    protected void onPause() {
        unregisterPhysPadDeviceListener();
        super.onPause();
    }

    private void registerPhysPadDeviceListener() {
        PhysicalControllerManager.getInstance().ensureStarted(this);
        refreshLauncherGamepadHints(false);
        if (physPadChangeListener != null) return;
        physPadChangeListener = () -> {
            int prevTheme = launcherGamepadThemeHint;
            refreshLauncherGamepadHints(false);
            if ("options".equals(currentModal) && "controles".equals(activeOptTab)) {
                renderModal();
            } else if (currentModal != null && prevTheme != launcherGamepadThemeHint) {
                renderModal();
            }
        };
        PhysicalControllerManager.getInstance().addChangeListener(physPadChangeListener);
    }

    private void unregisterPhysPadDeviceListener() {
        if (physPadChangeListener == null) return;
        PhysicalControllerManager.getInstance().removeChangeListener(physPadChangeListener);
        physPadChangeListener = null;
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) applyImmersiveFullscreen();
    }

    @Override
    public void onBackPressed() {
        if ("onboarding_3".equals(currentModal)) {
            if (onboardingShadersRunning) {
                try { nativeCancelPrecompileShaders(); } catch (Throwable ignored) {}
            } else {
                openModal("onboarding_2");
            }
            return;
        }
        if ("onboarding_2".equals(currentModal)) {
            openModal("onboarding_1");
            return;
        }
        if ("onboarding_1".equals(currentModal)) {
            super.onBackPressed();
            return;
        }
        if (currentModal != null) {
            closeModal();
            return;
        }
        super.onBackPressed();
    }

    /* =========================================================================
     * Main Launcher Shell (Logo Left + 4 Nordic Buttons Right + Modal Overlay)
     * ========================================================================= */

    private void buildShellUi() {
        rootFrame = new FrameLayout(this);

        /* Full-bleed themed background image */
        bgImageView = new ImageView(this);
        bgImageView.setScaleType(ImageView.ScaleType.CENTER_CROP);
        rootFrame.addView(bgImageView, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        /* Subtle vignette scrim for contrast */
        View scrim = new View(this);
        scrim.setBackgroundColor(0x30000000);
        rootFrame.addView(scrim, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        /* Main Home Layer (responsive across 4:3, 16:9, 19.5:9, 20:9, and 21:9 screens) */
        mainMenuLayer = new LinearLayout(this);
        mainMenuLayer.setOrientation(LinearLayout.HORIZONTAL);
        mainMenuLayer.setGravity(Gravity.CENTER_VERTICAL);
        float aspect = (physicalH > 0) ? ((float) physicalW / (float) physicalH) : 1.78f;
        float hPadRatio = (aspect > 2.10f) ? 0.095f : ((aspect > 1.85f) ? 0.065f : 0.045f);
        int padH = Math.max(dp(20), (int) (physicalW * hPadRatio));
        int padV = dp(34); /* keeps logo & buttons cleanly clear of top/bottom corner badges */
        mainMenuLayer.setPadding(padH, padV, padH, padV);

        /* Left column: Official Logo + compact status line */
        LinearLayout leftCol = new LinearLayout(this);
        leftCol.setOrientation(LinearLayout.VERTICAL);
        leftCol.setGravity(Gravity.CENTER_VERTICAL | Gravity.START);
        logoImageView = new ImageView(this);
        logoImageView.setAdjustViewBounds(true);
        logoImageView.setMaxHeight(Math.max(dp(140), (int) (physicalH * 0.54f)));
        logoImageView.setScaleType(ImageView.ScaleType.FIT_CENTER);
        Bitmap logoBmp = LauncherTheme.loadAssetBitmap(this, "ui/logo_skyrecom_le.png");
        if (logoBmp != null) logoImageView.setImageBitmap(logoBmp);
        leftCol.addView(logoImageView, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        tvHomeStatus = new TextView(this);
        tvHomeStatus.setTextSize(11.5f);
        tvHomeStatus.setPadding(dp(6), dp(8), dp(6), 0);
        tvHomeStatus.setShadowLayer(4f, 0f, 1f, 0xCC000000);
        leftCol.addView(tvHomeStatus);
        mainMenuLayer.addView(leftCol, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1.12f));

        /* Spacer */
        View spacer = new View(this);
        mainMenuLayer.addView(spacer, new LinearLayout.LayoutParams(aspect < 1.55f ? dp(16) : dp(28), 1));

        /* Right column: 4 Nordic Menu Buttons (JOGAR, LOAD (N), OPÇÕES, MODS) */
        LinearLayout rightCol = new LinearLayout(this);
        rightCol.setOrientation(LinearLayout.VERTICAL);
        rightCol.setGravity(Gravity.CENTER_VERTICAL);

        btnMainPlay    = makeNordicHomeButton(tr("JOGAR"));
        btnMainLoad    = makeNordicHomeButton(tr("LOAD") + " (0)");
        btnMainOptions = makeNordicHomeButton(tr("OPÇÕES"));
        btnMainMods    = makeNordicHomeButton(tr("MODS"));

        btnMainPlay.setOnClickListener(v -> {
            if (!installValid || gameRoot.isEmpty()) {
                activeOptTab = "geral";
                openModal("options");
                Toast.makeText(this, tr("Selecione a pasta do Skyrim LE em Geral antes de jogar."), Toast.LENGTH_LONG).show();
            } else {
                launchEngineSurfaceInternal(false, true, "");
            }
        });
        btnMainLoad.setOnClickListener(v -> {
            loadMultiSelect = false;
            multiSaveFiles.clear();
            /* Open modal instantly with cached saves; refresh from disk asynchronously without UI stall! */
            openModal("load");
            final String rootSnap = gameRoot;
            final boolean hasPerm = hasAllStorageAccess();
            launcherIoExecutor.execute(() -> {
                final List<EssSaveParser.SaveEntry> fresh = (hasPerm && !rootSnap.isEmpty())
                    ? EssSaveParser.scanSaves(rootSnap) : Collections.emptyList();
                runOnUiThread(() -> {
                    cachedSaves = (fresh != null) ? fresh : Collections.emptyList();
                    if (selectedSaveFile == null && !cachedSaves.isEmpty()) {
                        selectedSaveFile = cachedSaves.get(0).fileName;
                    } else if (selectedSaveFile != null) {
                        boolean still = false;
                        for (EssSaveParser.SaveEntry s : cachedSaves) {
                            if (s.fileName.equals(selectedSaveFile)) { still = true; break; }
                        }
                        if (!still) selectedSaveFile = cachedSaves.isEmpty() ? null : cachedSaves.get(0).fileName;
                    }
                    updateLoadButtonCounter();
                    if ("load".equals(currentModal)) {
                        renderModal();
                    }
                });
            });
        });
        btnMainOptions.setOnClickListener(v -> openModal("options"));
        btnMainMods.setOnClickListener(v -> {
            /* Open modal instantly; rescan mods & plugins asynchronously off the UI thread! */
            openModal("mods");
            final String rootSnap = gameRoot;
            final boolean hasPerm = hasAllStorageAccess();
            launcherIoExecutor.execute(() -> {
                final List<ModManager.ModEntry> freshMods;
                final List<ModManager.PluginEntry> freshPlugins;
                final boolean freshSkse = !rootSnap.isEmpty() && hasPerm && hasSkse173Installed(rootSnap);
                if (!rootSnap.isEmpty() && hasPerm) {
                    ModManager mm = new ModManager(rootSnap);
                    freshMods = mm.loadMods();
                    freshPlugins = mm.loadPlugins();
                } else {
                    freshMods = new ArrayList<>();
                    freshPlugins = new ArrayList<>();
                }
                runOnUiThread(() -> {
                    cachedMods = freshMods;
                    cachedPlugins = freshPlugins;
                    cachedSkseAvailable = freshSkse;
                    if ("mods".equals(currentModal)) {
                        renderModal();
                    }
                });
            });
            if (!getSharedPreferences(PREFS_NAME, MODE_PRIVATE).getBoolean(KEY_MODS_WARN_ACK, false)) {
                showModsExperimentalWarningDialog();
            }
        });

        int btnH = Math.max(dp(46), Math.min(dp(70), (int) (physicalH * 0.135f)));
        int btnGap = (physicalH < dp(380)) ? dp(8) : dp(10);
        Button[] homeBtns = { btnMainPlay, btnMainLoad, btnMainMods, btnMainOptions };
        for (int i = 0; i < homeBtns.length; i++) {
            LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, btnH);
            if (i > 0) blp.topMargin = btnGap;
            rightCol.addView(homeBtns[i], blp);
        }
        mainMenuLayer.addView(rightCol, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 0.85f));
        rootFrame.addView(mainMenuLayer, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        /* Top-Left compact Launcher Language switcher (PT_BR / EN_US / ES_ES) */
        btnLangSwitch = new Button(this);
        btnLangSwitch.setText(LauncherI18n.getCode(this));
        btnLangSwitch.setAllCaps(true);
        btnLangSwitch.setTextSize(10.5f);
        btnLangSwitch.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        btnLangSwitch.setTextColor(0xFFE2E8F0);
        btnLangSwitch.setMinWidth(dp(54));
        btnLangSwitch.setMinimumWidth(dp(54));
        btnLangSwitch.setMinHeight(dp(26));
        btnLangSwitch.setMinimumHeight(dp(26));
        btnLangSwitch.setPadding(dp(10), dp(3), dp(10), dp(3));
        GradientDrawable langBg = new GradientDrawable();
        langBg.setColor(0x990D141E);
        langBg.setStroke(dp(1f), 0x8838BDF8);
        langBg.setCornerRadius(dp(99));
        btnLangSwitch.setBackground(langBg);
        LauncherTheme.attachPressFeedback(btnLangSwitch);
        btnLangSwitch.setOnClickListener(v -> showLanguagePickerDialog());
        FrameLayout.LayoutParams langLp = new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.TOP | Gravity.START);
        langLp.leftMargin = dp(12);
        langLp.topMargin = dp(10);
        rootFrame.addView(btnLangSwitch, langLp);

        /* Top-Right small version label (dynamic from AndroidManifest versionName) */
        tvVersionBadge = new TextView(this);
        tvVersionBadge.setText(resolveAppVersionLabel());
        tvVersionBadge.setTextSize(10.5f);
        tvVersionBadge.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        tvVersionBadge.setTextColor(0xD8E2E8F0);
        tvVersionBadge.setShadowLayer(4f, 0f, 1f, 0xDD000000);
        FrameLayout.LayoutParams verLp = new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.TOP | Gravity.END);
        verLp.rightMargin = dp(14);
        verLp.topMargin = dp(12);
        rootFrame.addView(tvVersionBadge, verLp);

        /* Credits button intentionally removed from Home Screen */
        btnCredits = null;

        /* Bottom-Center full project subtitle */
        tvFooterTitle = new TextView(this);
        tvFooterTitle.setText("SKYRIM LEGENDARY EDITION RECOMPILED");
        boolean narrowFoot = physicalW < dp(720);
        tvFooterTitle.setTextSize(narrowFoot ? 9.5f : 10.5f);
        tvFooterTitle.setTypeface(Typeface.SERIF, Typeface.BOLD);
        tvFooterTitle.setLetterSpacing(narrowFoot ? 0.08f : 0.14f);
        tvFooterTitle.setTextColor(0xD8E2E8F0);
        tvFooterTitle.setShadowLayer(4f, 0f, 1.2f, 0xDD000000);
        tvFooterTitle.setSingleLine(true);
        FrameLayout.LayoutParams footLp = new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        footLp.bottomMargin = dp(14);
        rootFrame.addView(tvFooterTitle, footLp);

        /* Bottom-Left compact Gamepad navigation hint bar (visible ONLY when a physical controller is connected) */
        tvHomeGamepadHints = new TextView(this);
        tvHomeGamepadHints.setTextSize(10.5f);
        tvHomeGamepadHints.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        tvHomeGamepadHints.setTextColor(0xFFE2E8F0);
        tvHomeGamepadHints.setShadowLayer(3f, 0f, 1f, 0xCC000000);
        tvHomeGamepadHints.setPadding(dp(10), dp(4), dp(10), dp(4));
        GradientDrawable homeHintBg = new GradientDrawable();
        homeHintBg.setColor(0x880B111A);
        homeHintBg.setStroke(dp(1f), 0x6638BDF8);
        homeHintBg.setCornerRadius(dp(99));
        tvHomeGamepadHints.setBackground(homeHintBg);
        tvHomeGamepadHints.setVisibility(View.GONE);
        FrameLayout.LayoutParams homeHintLp = new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.BOTTOM | Gravity.START);
        homeHintLp.leftMargin = dp(14);
        homeHintLp.bottomMargin = dp(12);
        rootFrame.addView(tvHomeGamepadHints, homeHintLp);

        /* Bottom-Right author signature: "By:" in white, "ViiVERD3" in green */
        tvAuthorSig = new TextView(this);
        android.text.SpannableString sigSpan = new android.text.SpannableString("By: ViiVERD3");
        sigSpan.setSpan(new android.text.style.ForegroundColorSpan(0xFFFFFFFF), 0, 3, android.text.Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        sigSpan.setSpan(new android.text.style.ForegroundColorSpan(0xFF22C55E), 4, sigSpan.length(), android.text.Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        tvAuthorSig.setText(sigSpan);
        tvAuthorSig.setTextSize(11.5f);
        tvAuthorSig.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        tvAuthorSig.setShadowLayer(4f, 0f, 1.2f, 0xDD000000);
        FrameLayout.LayoutParams sigLp = new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.BOTTOM | Gravity.END);
        sigLp.rightMargin = dp(16);
        sigLp.bottomMargin = dp(14);
        rootFrame.addView(tvAuthorSig, sigLp);

        /* Modal Backdrop + Framed Nordic Modal */
        modalBackdrop = new FrameLayout(this);
        modalBackdrop.setBackgroundColor(0x99000000);
        modalBackdrop.setVisibility(View.GONE);
        modalBackdrop.setClickable(true);
        modalBackdrop.setPadding(dp(20), dp(14), dp(20), dp(14));

        modalBox = new LinearLayout(this);
        modalBox.setOrientation(LinearLayout.VERTICAL);

        /* Modal Header (3-zone horizontal LinearLayout: impossible for left/right badges to overlap title!) */
        modalHeaderWrap = new LinearLayout(this);
        modalHeaderWrap.setOrientation(LinearLayout.HORIZONTAL);
        modalHeaderWrap.setGravity(Gravity.CENTER_VERTICAL);
        modalHeaderWrap.setPadding(dp(14), dp(7), dp(14), dp(7));
        modalHeaderWrap.setDescendantFocusability(ViewGroup.FOCUS_BLOCK_DESCENDANTS);

        modalHeaderLeftBox = new LinearLayout(this);
        modalHeaderLeftBox.setOrientation(LinearLayout.HORIZONTAL);
        modalHeaderLeftBox.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
        LinearLayout.LayoutParams hlpLeft = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        modalHeaderWrap.addView(modalHeaderLeftBox, hlpLeft);

        modalTitleTv = new TextView(this);
        boolean narrowWidth = physicalW < dp(720);
        modalTitleTv.setTextSize(narrowWidth ? 13.5f : 15.5f);
        modalTitleTv.setSingleLine(true);
        modalTitleTv.setEllipsize(android.text.TextUtils.TruncateAt.END);
        modalTitleTv.setGravity(Gravity.CENTER);
        modalTitleTv.setTypeface(Typeface.SERIF, Typeface.BOLD);
        modalTitleTv.setLetterSpacing(narrowWidth ? 0.06f : 0.11f);
        LinearLayout.LayoutParams tlp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        tlp.leftMargin = dp(8);
        tlp.rightMargin = dp(8);
        modalHeaderWrap.addView(modalTitleTv, tlp);

        modalMetaBox = new LinearLayout(this);
        modalMetaBox.setOrientation(LinearLayout.HORIZONTAL);
        modalMetaBox.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
        LinearLayout.LayoutParams mlp = new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        modalHeaderWrap.addView(modalMetaBox, mlp);
        modalBox.addView(modalHeaderWrap, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        /* Modal Tabs Bar (horizontally scrollable on narrow 4:3 / 16:9 screens; full-width on 20:9 / 21:9) */
        HorizontalScrollView modalTabsScroll = new HorizontalScrollView(this);
        modalTabsScroll.setHorizontalScrollBarEnabled(false);
        modalTabsScroll.setFillViewport(true);
        modalTabsBar = new LinearLayout(this);
        modalTabsBar.setOrientation(LinearLayout.HORIZONTAL);
        modalTabsBar.setGravity(Gravity.CENTER_VERTICAL);
        modalTabsBar.setPadding(dp(12), dp(6), dp(12), dp(6));
        modalTabsBar.setDescendantFocusability(ViewGroup.FOCUS_BLOCK_DESCENDANTS);
        modalTabsScroll.addView(modalTabsBar, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        modalBox.addView(modalTabsScroll, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        /* Modal Sub-Tabs Bar (for Gráficos/Desempenho & INI; horizontally scrollable on narrow screens) */
        HorizontalScrollView modalSubTabsScroll = new HorizontalScrollView(this);
        modalSubTabsScroll.setHorizontalScrollBarEnabled(false);
        modalSubTabsScroll.setFillViewport(true);
        modalSubTabsBar = new LinearLayout(this);
        modalSubTabsBar.setOrientation(LinearLayout.HORIZONTAL);
        modalSubTabsBar.setGravity(Gravity.CENTER_VERTICAL);
        modalSubTabsBar.setPadding(dp(12), dp(4), dp(12), dp(5));
        modalSubTabsBar.setVisibility(View.GONE);
        modalSubTabsBar.setDescendantFocusability(ViewGroup.FOCUS_BLOCK_DESCENDANTS);
        modalSubTabsScroll.addView(modalSubTabsBar, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        modalBox.addView(modalSubTabsScroll, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        /* Modal Scrollable Body */
        modalBodyScroll = new ScrollView(this);
        modalBodyScroll.setFillViewport(true);
        modalBodyContainer = new LinearLayout(this);
        modalBodyContainer.setOrientation(LinearLayout.VERTICAL);
        modalBodyContainer.setPadding(dp(12), dp(8), dp(12), dp(10));
        modalBodyScroll.addView(modalBodyContainer, new ViewGroup.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        modalBox.addView(modalBodyScroll, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        /* Compact Modal Footer */
        modalFooterBar = new LinearLayout(this);
        modalFooterBar.setOrientation(LinearLayout.HORIZONTAL);
        modalFooterBar.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
        modalFooterBar.setPadding(dp(12), dp(3), dp(12), dp(3));
        modalBox.addView(modalFooterBar, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        /* Compact 1-line Modal Gamepad Hints (visible ONLY when a physical controller is connected) */
        tvModalGamepadHints = new TextView(this);
        tvModalGamepadHints.setTextSize(10f);
        tvModalGamepadHints.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        tvModalGamepadHints.setGravity(Gravity.CENTER_VERTICAL | Gravity.START);
        tvModalGamepadHints.setSingleLine(true);
        tvModalGamepadHints.setEllipsize(android.text.TextUtils.TruncateAt.END);
        tvModalGamepadHints.setPadding(dp(14), dp(3), dp(14), dp(4));
        tvModalGamepadHints.setVisibility(View.GONE);
        modalBox.addView(tvModalGamepadHints, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        FrameLayout.LayoutParams boxLp = new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT, Gravity.CENTER);
        modalBackdrop.addView(modalBox, boxLp);
        rootFrame.addView(modalBackdrop, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        /* Single global focus listener for crisp gamepad highlight (zero per-view listeners, hidden on touch) */
        rootFrame.getViewTreeObserver().addOnGlobalFocusChangeListener((oldFocus, newFocus) -> {
            updateLauncherFocusRing(oldFocus, newFocus);
        });

        setContentView(rootFrame);
        applyThemeToShell();
        refreshLauncherGamepadHints(false);
    }

    private Button makeNordicHomeButton(String label) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(true);
        b.setTextSize(17.5f);
        b.setTypeface(Typeface.SERIF, Typeface.BOLD);
        b.setLetterSpacing(0.11f);
        b.setGravity(Gravity.CENTER);
        b.setPadding(dp(16), 0, dp(16), 0);
        LauncherTheme.attachPressFeedback(b);
        return b;
    }

    private void applyThemeToShell() {
        Bitmap bgBmp = LauncherTheme.loadLauncherBg(this, theme);
        if (bgBmp != null) bgImageView.setImageBitmap(bgBmp);

        Bitmap btnBmp = LauncherTheme.loadAssetBitmap(this, theme.btnAsset);
        Button[] homeBtns = { btnMainPlay, btnMainLoad, btnMainMods, btnMainOptions };
        for (Button b : homeBtns) {
            if (btnBmp != null) {
                b.setBackground(theme.wrapRipple(new BitmapDrawable(getResources(), btnBmp), true));
            } else {
                b.setBackground(theme.buttonBg(this, true, false, false));
            }
            b.setTextColor(theme.btnText);
        }

        modalBox.setBackground(theme.modalFrameBg(this));
        if (modalHeaderWrap != null) modalHeaderWrap.setBackground(theme.headerBg());
        modalTitleTv.setTextColor(theme.text);
        modalTabsBar.setBackgroundColor(theme.panelBg);
        modalSubTabsBar.setBackgroundColor(theme.panelInner);
        modalBodyScroll.setBackgroundColor(theme.panelInner);
        modalFooterBar.setBackground(theme.headerBg());
        if (tvModalGamepadHints != null) {
            tvModalGamepadHints.setBackgroundColor(theme.isNeve ? 0xE6DCE9F5 : 0xEB0A0E14);
            tvModalGamepadHints.setTextColor(theme.isNeve ? 0xFF1E293B : 0xFFBAE6FD);
        }
        launcherFocusRing = null; /* Rebuild ring with current theme frost color on next focus */
        if (btnCredits != null) {
            GradientDrawable cbg = new GradientDrawable();
            cbg.setColor(theme.isNeve ? 0xD8F1F6FA : 0xB80E141E);
            cbg.setStroke(dp(1f), theme.isNeve ? 0xAA0284C7 : 0x9994A3B8);
            cbg.setCornerRadius(dp(4f));
            btnCredits.setBackground(theme.wrapRipple(cbg, false));
            btnCredits.setTextColor(theme.isNeve ? 0xFF0F172A : 0xFFE2E8F0);
            LauncherTheme.attachPressFeedback(btnCredits);
        }
        if (tvAuthorSig != null) {
            tvAuthorSig.setShadowLayer(4f, 0f, 1.2f, 0xDD000000);
        }
        if (tvVersionBadge != null) {
            tvVersionBadge.setTextColor(theme.isNeve ? 0xDD1E293B : 0xD8E2E8F0);
            tvVersionBadge.setShadowLayer(theme.isNeve ? 2f : 4f, 0f, 1f, theme.isNeve ? 0x88FFFFFF : 0xDD000000);
        }
        updateHomeStatusText();
    }

    private void switchTheme(String themeName) {
        LauncherTheme.save(this, themeName);
        theme = LauncherTheme.current(this);
        applyThemeToShell();
        if (currentModal != null) renderModal();
    }

    private Bitmap getFallbackThumbBitmap() {
        String key = (theme != null ? theme.name : "chuva") + "|" + LauncherTheme.hasCustomBg(this);
        if (cachedFallbackThumb != null && !cachedFallbackThumb.isRecycled() && key.equals(cachedFallbackThumbKey)) {
            return cachedFallbackThumb;
        }
        Bitmap full = LauncherTheme.loadLauncherBg(this, theme);
        if (full == null || full.isRecycled()) return null;
        try {
            Bitmap small = Bitmap.createScaledBitmap(full, 160, 90, true);
            cachedFallbackThumb = small;
            cachedFallbackThumbKey = key;
            return small;
        } catch (Throwable ignored) {
            return full;
        }
    }

    private void applyModalBlurBackdrop(boolean frostedLoad) {
        if (bgImageView != null && Build.VERSION.SDK_INT >= 31) {
            try {
                /* Cache blurred wallpaper in a single GPU hardware layer so scrolling never re-blurs Full HD! */
                bgImageView.setLayerType(frostedLoad ? View.LAYER_TYPE_HARDWARE : View.LAYER_TYPE_NONE, null);
                bgImageView.setRenderEffect(frostedLoad
                    ? RenderEffect.createBlurEffect(20f, 20f, Shader.TileMode.CLAMP)
                    : null);
            } catch (Throwable ignored) {}
        }
        if (modalBackdrop != null) {
            modalBackdrop.setBackgroundColor(frostedLoad
                ? (theme.isNeve ? 0x55DCE8F4 : 0x66060A12)
                : 0x99000000);
        }
        if (modalBox != null) {
            if (frostedLoad) {
                GradientDrawable gd = new GradientDrawable();
                gd.setColor(theme.isNeve ? 0xA6EDF4FC : 0x9E0B1018);
                gd.setStroke(dp(1.5f), theme.frameBorder);
                gd.setCornerRadius(dp(6f));
                modalBox.setBackground(gd);
            } else {
                modalBox.setBackground(theme.modalFrameBg(this));
            }
        }
        if (modalBodyScroll != null) {
            modalBodyScroll.setBackgroundColor(frostedLoad
                ? (theme.isNeve ? 0x66F4F9FE : 0x55080B10)
                : theme.panelInner);
        }
    }

    private void openModal(String kind) {
        currentModal = kind;
        mainMenuLayer.setAlpha("load".equals(kind) ? 0.14f : 0.32f);
        mainMenuLayer.setDescendantFocusability(ViewGroup.FOCUS_BLOCK_DESCENDANTS);
        if (btnLangSwitch != null) btnLangSwitch.setVisibility(View.INVISIBLE);
        if (btnCredits != null) btnCredits.setVisibility(View.INVISIBLE);
        if (tvAuthorSig != null) tvAuthorSig.setVisibility(View.INVISIBLE);
        if (tvFooterTitle != null) tvFooterTitle.setVisibility(View.INVISIBLE);
        if (tvVersionBadge != null) tvVersionBadge.setVisibility(View.INVISIBLE);
        if (tvHomeGamepadHints != null) tvHomeGamepadHints.setVisibility(View.GONE);
        applyModalBlurBackdrop("load".equals(kind));
        modalBackdrop.setVisibility(View.VISIBLE);
        renderModal();
        if (launcherGamepadNavActive) {
            modalBox.post(this::ensureLauncherInitialFocus);
        }
    }

    private void closeModal() {
        boolean wasOptions = "options".equals(currentModal);
        modSearchQuery = "";
        applyModSearchFilter = null;
        try {
            View cf = getCurrentFocus();
            if (cf != null) {
                android.view.inputmethod.InputMethodManager imm =
                    (android.view.inputmethod.InputMethodManager) getSystemService(INPUT_METHOD_SERVICE);
                if (imm != null) imm.hideSoftInputFromWindow(cf.getWindowToken(), 0);
                cf.clearFocus();
            }
        } catch (Throwable ignored) {}
        /* Commit any text inputs synchronously (< 0.1ms), hide modal immediately for instant UI response,
         * and persist config to disk asynchronously on launcherIoExecutor. */
        commitCustomResolutionInputs();
        final boolean needAsyncSave = wasOptions && installValid && !gameRoot.isEmpty();
        final String pendingIniKey = (iniEditorDirty && iniEditorLoadedKey != null && !iniEditorLoadedKey.isEmpty())
            ? iniEditorLoadedKey : null;
        final String pendingIniText = (pendingIniKey != null)
            ? (etIniEditor != null ? etIniEditor.getText().toString() : iniEditorBuffer) : null;
        if (pendingIniKey != null) {
            iniEditorBuffer = pendingIniText;
            iniEditorDirty = false;
        }
        currentModal = null;
        modsMultiSelect = false;
        multiModIds.clear();
        lastModalScrollKey = "";
        etCustomW = null;
        etCustomH = null;
        etIniEditor = null;
        modPreviewCache.clear();
        applyModalBlurBackdrop(false);
        mainMenuLayer.setAlpha(1.0f);
        mainMenuLayer.setDescendantFocusability(ViewGroup.FOCUS_AFTER_DESCENDANTS);
        if (btnLangSwitch != null) btnLangSwitch.setVisibility(View.VISIBLE);
        if (btnCredits != null) btnCredits.setVisibility(View.VISIBLE);
        if (tvAuthorSig != null) tvAuthorSig.setVisibility(View.VISIBLE);
        if (tvFooterTitle != null) tvFooterTitle.setVisibility(View.VISIBLE);
        if (tvVersionBadge != null) tvVersionBadge.setVisibility(View.VISIBLE);
        modalBackdrop.setVisibility(View.GONE);
        refreshLauncherGamepadHints(false);
        if (launcherGamepadNavActive && btnMainPlay != null) {
            btnMainPlay.post(() -> btnMainPlay.requestFocus());
        }
        updateLoadButtonCounter();
        updateHomeStatusText();
        if (needAsyncSave) {
            launcherIoExecutor.execute(() -> {
                if (pendingIniKey != null) {
                    writeIniContentRaw(pendingIniKey, pendingIniText);
                }
                saveCurrentSettings(false);
                runOnUiThread(this::updateHomeStatusText);
            });
        }
    }

    private void renderModal() {
        final String scrollKey = currentModal + "|" + activeOptTab + "|" + activeGfxSubTab
            + "|" + activeIniSubTab + "|" + activeModsTab;
        final boolean preserveScroll = scrollKey.equals(lastModalScrollKey);
        final int prevScrollY = preserveScroll ? modalBodyScroll.getScrollY() : 0;
        lastModalScrollKey = scrollKey;

        commitCustomResolutionInputs();
        etCustomW = null;
        etCustomH = null;
        etIniEditor = null;
        modalHeaderLeftBox.removeAllViews();
        modalMetaBox.removeAllViews();
        modalTabsBar.removeAllViews();
        modalSubTabsBar.removeAllViews();
        modalSubTabsBar.setVisibility(View.GONE);
        modalBodyContainer.removeAllViews();
        modalFooterBar.removeAllViews();
        activeFooterApplyBtn = null;
        activeFooterResetBtn = null;
        activeFooterBackBtn = null;
        activeShortcutL3Btn = null;
        activeShortcutR3Btn = null;
        tvPhysPadStatus = null;
        tvPhysPadLiveInput = null;

        if ("load".equals(currentModal)) {
            modalHeaderWrap.setVisibility(View.VISIBLE);
            renderLoadModal();
        } else if ("mods".equals(currentModal)) {
            modalHeaderWrap.setVisibility(View.VISIBLE);
            renderModsModal();
        } else if ("options".equals(currentModal)) {
            /* Hide top title banner in Options to maximize vertical screen space */
            modalHeaderWrap.setVisibility(View.GONE);
            renderOptionsModal();
        } else if ("credits".equals(currentModal)) {
            modalHeaderWrap.setVisibility(View.VISIBLE);
            renderCreditsModal();
        } else if ("onboarding_1".equals(currentModal)) {
            modalHeaderWrap.setVisibility(View.VISIBLE);
            renderOnboardingLegalModal();
        } else if ("onboarding_2".equals(currentModal)) {
            modalHeaderWrap.setVisibility(View.VISIBLE);
            renderOnboardingSetupModal();
        } else if ("onboarding_3".equals(currentModal)) {
            modalHeaderWrap.setVisibility(View.VISIBLE);
            renderOnboardingShadersModal();
        }
        if (preserveScroll && prevScrollY > 0) {
            modalBodyScroll.post(() -> modalBodyScroll.scrollTo(0, prevScrollY));
        } else {
            modalBodyScroll.scrollTo(0, 0);
        }
        /* Never let gamepad D-Pad/Stick focus footer/tab buttons on standard modals (they have direct button shortcuts);
         * keep modalTabsBar open to touch focus only on Mods tab so the top search EditText opens the keyboard. */
        boolean isOnb = currentModal != null && currentModal.startsWith("onboarding_");
        modalFooterBar.setDescendantFocusability(isOnb
            ? ViewGroup.FOCUS_AFTER_DESCENDANTS : ViewGroup.FOCUS_BLOCK_DESCENDANTS);
        boolean allowTabsSearchFocus = "mods".equals(currentModal) && "mods".equals(activeModsTab);
        modalTabsBar.setDescendantFocusability(allowTabsSearchFocus
            ? ViewGroup.FOCUS_AFTER_DESCENDANTS : ViewGroup.FOCUS_BLOCK_DESCENDANTS);
        refreshLauncherGamepadHints(true);
    }

    /* =========================================================================
     * FIRST-RUN ONBOARDING (2 Screens: Legal Notice -> Folder + Language + FPS)
     * & CREDITS MODAL
     * ========================================================================= */

    private void addModalSectionHeading(String text) {
        TextView h = new TextView(this);
        h.setText(text);
        h.setTextColor(theme.frost);
        h.setTextSize(13.5f);
        h.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(8);
        lp.bottomMargin = dp(3);
        modalBodyContainer.addView(h, lp);
    }

    private void addModalParagraph(String text) {
        TextView p = new TextView(this);
        p.setText(text);
        p.setTextColor(theme.text);
        p.setTextSize(12.5f);
        p.setLineSpacing(dp(2f), 1.0f);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = dp(6);
        modalBodyContainer.addView(p, lp);
    }

    private TextView makeStatusBadge(String label, int bgColor, int strokeColor, int textColor) {
        TextView b = new TextView(this);
        b.setText(label);
        b.setTextColor(textColor);
        b.setTextSize(11.5f);
        b.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        b.setPadding(dp(10), dp(4), dp(10), dp(4));
        GradientDrawable gd = new GradientDrawable();
        gd.setColor(bgColor);
        gd.setStroke(dp(1.2f), strokeColor);
        gd.setCornerRadius(dp(99));
        b.setBackground(gd);
        return b;
    }

    private static boolean hasCaseInsensitiveFile(File dir, String fileName) {
        if (dir == null || !dir.isDirectory()) return false;
        File direct = new File(dir, fileName);
        if (direct.isFile()) return true;
        File[] list = dir.listFiles();
        if (list == null) return false;
        for (File f : list) {
            if (f.isFile() && f.getName().equalsIgnoreCase(fileName)) return true;
        }
        return false;
    }

    private static File findCaseInsensitiveDir(File dir, String subName) {
        if (dir == null || !dir.isDirectory()) return null;
        File direct = new File(dir, subName);
        if (direct.isDirectory()) return direct;
        File[] list = dir.listFiles();
        if (list == null) return null;
        for (File f : list) {
            if (f.isDirectory() && f.getName().equalsIgnoreCase(subName)) return f;
        }
        return null;
    }

    /**
     * Checks whether the user's own Skyrim LE folder has SKSE 1.7.3 installed.
     * NOTE: The APK NEVER bundles any original Skyrim or SKSE files — this only inspects <gameRoot>.
     */
    private static boolean hasSkse173Installed(String root) {
        if (root == null || root.isEmpty()) return false;
        File r = new File(root);
        if (!r.isDirectory()) return false;
        if (!hasCaseInsensitiveFile(r, "skse_1_9_32.dll")) return false;
        File dataDir = findCaseInsensitiveDir(r, "Data");
        File scriptsDir = findCaseInsensitiveDir(dataDir, "Scripts");
        return hasCaseInsensitiveFile(scriptsDir, "SKSE.pex");
    }

    private List<String> inspectGameFolderIssues(String root) {
        List<String> issues = new ArrayList<>();
        if (root == null || root.isEmpty()) {
            issues.add(tr("Nenhuma pasta selecionada."));
            return issues;
        }
        File r = new File(root);
        if (!r.isDirectory()) {
            issues.add(tr("Pasta inexistente ou inacessível: ") + root);
            return issues;
        }
        String imgErr = GameImage.validationError(root);
        if (!imgErr.isEmpty()) issues.add(tr(imgErr));

        File dataDir = findCaseInsensitiveDir(r, "Data");
        if (dataDir == null) {
            issues.add(tr("Pasta obrigatória ausente: Data/"));
            return issues;
        }
        String[] requiredEsm = {
            "Skyrim.esm", "Update.esm", "Dawnguard.esm", "HearthFires.esm", "Dragonborn.esm"
        };
        for (String esm : requiredEsm) {
            if (!hasCaseInsensitiveFile(dataDir, esm)) {
                issues.add(tr("Arquivo ausente: Data/") + esm);
            }
        }
        String[] requiredBsa = {
            "Skyrim - Misc.bsa", "Skyrim - Shaders.bsa", "Skyrim - Textures.bsa",
            "Skyrim - Interface.bsa", "Skyrim - Animations.bsa", "Skyrim - Meshes.bsa",
            "Skyrim - Sounds.bsa", "Skyrim - Voices.bsa", "Skyrim - VoicesExtra.bsa"
        };
        for (String bsa : requiredBsa) {
            if (!hasCaseInsensitiveFile(dataDir, bsa)) {
                issues.add(tr("Arquivo BSA ausente: Data/") + bsa);
            }
        }
        return issues;
    }

    private void addOnboardingLangButton() {
        Button b = new Button(this);
        b.setText(LauncherI18n.getCode(this) + " ▾");
        b.setAllCaps(true);
        b.setTextSize(10.5f);
        b.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        b.setTextColor(theme.isNeve ? 0xFF0F172A : 0xFFE2E8F0);
        b.setMinWidth(dp(64));
        b.setMinimumWidth(dp(64));
        b.setMinHeight(dp(26));
        b.setMinimumHeight(dp(26));
        b.setPadding(dp(10), dp(3), dp(10), dp(3));
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(theme.isNeve ? 0xD8E2EEF8 : 0x990D141E);
        bg.setStroke(dp(1f), theme.isNeve ? 0xAA0284C7 : 0x8838BDF8);
        bg.setCornerRadius(dp(99));
        b.setBackground(bg);
        LauncherTheme.attachPressFeedback(b);
        b.setOnClickListener(v -> showLanguagePickerDialog());
        modalMetaBox.addView(b);
    }

    private void renderOnboardingLegalModal() {
        modalTitleTv.setText(tr("AVISO LEGAL E PRIMEIRO ACESSO"));
        modalTabsBar.setVisibility(View.GONE);
        addOnboardingLangButton();

        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(theme.rowCardBg(this, false));
        card.setPadding(dp(18), dp(14), dp(18), dp(14));

        TextView intro = new TextView(this);
        intro.setText(tr("Leia com atenção antes de prosseguir:"));
        intro.setTextColor(theme.muted);
        intro.setTextSize(12f);
        card.addView(intro);

        String[][] sections = {
            {
                tr("Projeto de Recompilação Estática — Sem Arquivos do Jogo"),
                tr("O SKYRECOM LE é um projeto independente de recompilação estática e camada de compatibilidade. Este aplicativo NÃO contém, distribui, hospeda ou fornece nenhum arquivo original de The Elder Scrolls V: Skyrim (executáveis, arquivos .bsa, .esm, .esp, texturas, áudios ou vídeos Bink).")
            },
            {
                tr("Uso Exclusivo com Cópia Legítima"),
                tr("Para utilizar este launcher e executar o jogo, o usuário deve fornecer os arquivos de sua própria cópia legítima de The Elder Scrolls V: Skyrim Legendary Edition (PC/Steam), adquirida legalmente.")
            },
            {
                tr("Isenção de Afiliação"),
                tr("Este projeto é independente e não oficial, não possuindo qualquer afiliação, patrocínio ou endosso da Bethesda Softworks LLC, ZeniMax Media Inc., Valve Corporation (Steam) ou da equipe do SKSE. Todas as marcas registradas, nomes e logotipos pertencem aos seus respectivos proprietários.")
            }
        };

        for (String[] sec : sections) {
            TextView h = new TextView(this);
            h.setText(sec[0]);
            h.setTextColor(theme.frost);
            h.setTextSize(14f);
            h.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
            LinearLayout.LayoutParams hlp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            hlp.topMargin = dp(12);
            hlp.bottomMargin = dp(4);
            card.addView(h, hlp);

            TextView p = new TextView(this);
            p.setText(sec[1]);
            p.setTextColor(theme.text);
            p.setTextSize(12.5f);
            p.setLineSpacing(dp(2f), 1.0f);
            card.addView(p);
        }

        modalBodyContainer.addView(card, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        Button btnNext = theme.makeFooterButton(this, "Próximo  ▶", true);
        btnNext.setOnClickListener(v -> {
            if (detectedGpuPreset == null) detectedGpuPreset = GpuPresetDetector.detect(this);
            openModal("onboarding_2");
            if (!hasAllStorageAccess() && !onboardingPermAutoRequested) {
                onboardingPermAutoRequested = true;
                requestStorageAccess();
            }
        });
        addFooterButtons(btnNext);
    }

    private void renderOnboardingSetupModal() {
        modalTitleTv.setText(tr("CONFIGURAÇÃO INICIAL"));
        modalTabsBar.setVisibility(View.GONE);
        addOnboardingLangButton();
        if (detectedGpuPreset == null) detectedGpuPreset = GpuPresetDetector.detect(this);
        suppressEvents = true;

        /* 1. Game Folder Picker + Detailed Validation + GAME OK & SKSE 1.7.3 OK badges */
        LinearLayout folderCard = new LinearLayout(this);
        folderCard.setOrientation(LinearLayout.VERTICAL);
        folderCard.setBackground(theme.rowCardBg(this, installValid));
        folderCard.setPadding(dp(14), dp(10), dp(14), dp(10));
        LinearLayout.LayoutParams fclp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        fclp.bottomMargin = dp(9);

        LinearLayout folderTop = new LinearLayout(this);
        folderTop.setOrientation(LinearLayout.HORIZONTAL);
        folderTop.setGravity(Gravity.CENTER_VERTICAL);

        LinearLayout folderTitleCol = new LinearLayout(this);
        folderTitleCol.setOrientation(LinearLayout.VERTICAL);
        TextView fHdr = new TextView(this);
        fHdr.setText(tr("1. Pasta do Jogo (Skyrim Legendary Edition)"));
        fHdr.setTextColor(theme.text);
        fHdr.setTextSize(13.5f);
        fHdr.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        folderTitleCol.addView(fHdr);

        TextView fPath = new TextView(this);
        fPath.setText(gameRoot.isEmpty() ? tr("Nenhuma pasta selecionada ainda.") : gameRoot);
        fPath.setTextColor(theme.muted);
        fPath.setTextSize(11.5f);
        folderTitleCol.addView(fPath);
        folderTop.addView(folderTitleCol, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        Button btnPick = theme.makeActionButton(this, "Selecionar Pasta", true, false);
        btnPick.setOnClickListener(v -> {
            if (!hasAllStorageAccess()) {
                requestStorageAccess();
            } else {
                pickGameFolder();
            }
        });
        folderTop.addView(btnPick);
        folderCard.addView(folderTop);

        /* Validation badges / detailed missing list */
        if (!gameRoot.isEmpty() && hasAllStorageAccess()) {
            List<String> issues = inspectGameFolderIssues(gameRoot);
            boolean gameOk = installValid && issues.isEmpty();
            boolean skseOk = hasSkse173Installed(gameRoot);

            LinearLayout badgeRow = new LinearLayout(this);
            badgeRow.setOrientation(LinearLayout.HORIZONTAL);
            badgeRow.setGravity(Gravity.CENTER_VERTICAL);
            LinearLayout.LayoutParams brLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            brLp.topMargin = dp(8);

            if (gameOk) {
                badgeRow.addView(makeStatusBadge("✓ GAME OK", 0x3316A34A, 0xFF22C55E, 0xFF4ADE80));
            } else {
                badgeRow.addView(makeStatusBadge(tr("⚠ ARQUIVOS PENDENTES"), 0x33D97706, 0xFFF59E0B, 0xFFFBBF24));
            }
            if (skseOk) {
                TextView skseBadge = makeStatusBadge("✓ SKSE 1.7.3 OK", 0x3316A34A, 0xFF22C55E, 0xFF4ADE80);
                LinearLayout.LayoutParams slp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                slp.leftMargin = dp(8);
                badgeRow.addView(skseBadge, slp);
            }
            folderCard.addView(badgeRow, brLp);

            if (!gameOk) {
                StringBuilder errSb = new StringBuilder();
                if (!installValid && !lastInstallMsg.isEmpty() && issues.isEmpty()) {
                    errSb.append("• ").append(lastInstallMsg);
                } else {
                    int maxShow = Math.min(issues.size(), 8);
                    for (int i = 0; i < maxShow; i++) {
                        if (i > 0) errSb.append('\n');
                        errSb.append("• ").append(issues.get(i));
                    }
                    if (issues.size() > maxShow) {
                        errSb.append("\n• ... (+").append(issues.size() - maxShow).append(" ").append(tr("itens")).append(")");
                    }
                }
                TextView errTv = new TextView(this);
                errTv.setText(errSb.toString());
                errTv.setTextColor(0xFFFCA5A5);
                errTv.setTextSize(11.5f);
                LinearLayout.LayoutParams elp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                elp.topMargin = dp(6);
                folderCard.addView(errTv, elp);
            }
        }
        modalBodyContainer.addView(folderCard, fclp);

        /* 2. Language Selector + Auto-Detected GPU Preset Card */
        LinearLayout midRow = new LinearLayout(this);
        midRow.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams midLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        midLp.bottomMargin = dp(9);

        /* Left half: Idioma do Jogo */
        LinearLayout langBox = new LinearLayout(this);
        langBox.setOrientation(LinearLayout.VERTICAL);
        langBox.setBackground(theme.rowCardBg(this, false));
        langBox.setPadding(dp(12), dp(9), dp(12), dp(9));
        TextView langHdr = new TextView(this);
        langHdr.setText(tr("2. Idioma do Jogo"));
        langHdr.setTextColor(theme.text);
        langHdr.setTextSize(13f);
        langHdr.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        langBox.addView(langHdr);

        final List<String> availLangs = discoverGameLanguages(gameRoot);
        if (pendingGameLang == null || pendingGameLang.isEmpty()) pendingGameLang = "ENGLISH";
        int langIdx = 0;
        for (int i = 0; i < availLangs.size(); i++) {
            if (availLangs.get(i).equalsIgnoreCase(pendingGameLang)) { langIdx = i; break; }
        }
        Spinner spLang = makeStyledSpinner(availLangs.toArray(new String[0]), langIdx, dp(180), pos -> {
            if (pos >= 0 && pos < availLangs.size()) pendingGameLang = availLangs.get(pos);
        });
        LinearLayout.LayoutParams spLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        spLp.topMargin = dp(6);
        langBox.addView(spLang, spLp);
        LinearLayout.LayoutParams lbLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 0.9f);
        lbLp.rightMargin = dp(8);
        midRow.addView(langBox, lbLp);

        /* Right half: Auto-Detected GPU Preset */
        LinearLayout gpuBox = new LinearLayout(this);
        gpuBox.setOrientation(LinearLayout.VERTICAL);
        gpuBox.setBackground(theme.rowCardBg(this, false));
        gpuBox.setPadding(dp(12), dp(9), dp(12), dp(9));
        TextView gpuHdr = new TextView(this);
        gpuHdr.setText(tr("GPU Detectada • Preset Automático:") + " " + tr(detectedGpuPreset.tierLabel));
        gpuHdr.setTextColor(theme.frost);
        gpuHdr.setTextSize(12.5f);
        gpuHdr.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        gpuBox.addView(gpuHdr);

        TextView gpuSub = new TextView(this);
        gpuSub.setText(detectedGpuPreset.gpuRenderer + "\n" + tr(detectedGpuPreset.summary));
        gpuSub.setTextColor(theme.muted);
        gpuSub.setTextSize(11f);
        LinearLayout.LayoutParams gslp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        gslp.topMargin = dp(4);
        gpuBox.addView(gpuSub, gslp);
        midRow.addView(gpuBox, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1.3f));
        modalBodyContainer.addView(midRow, midLp);

        /* 3. Three Large Easy-to-Read FPS Cards (30, 45, 60 FPS) */
        TextView fpsHdr = new TextView(this);
        fpsHdr.setText(tr("3. Escolha sua Meta de FPS"));
        fpsHdr.setTextColor(theme.text);
        fpsHdr.setTextSize(13.5f);
        fpsHdr.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        LinearLayout.LayoutParams fhlp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        fhlp.bottomMargin = dp(6);
        modalBodyContainer.addView(fpsHdr, fhlp);

        LinearLayout fpsRow = new LinearLayout(this);
        fpsRow.setOrientation(LinearLayout.HORIZONTAL);
        final int[] fpsVals = { 30, 45, 60 };
        final String[] fpsDescs = {
            tr("Mais tempo de bateria pra jogar e menor aquecimento"),
            tr("Bom equilíbrio entre fluidez e consumo de bateria"),
            tr("Melhor fluidez e resposta nos comandos")
        };
        for (int i = 0; i < fpsVals.length; i++) {
            final int val = fpsVals[i];
            boolean sel = (onboardingFps == val);
            LinearLayout card = new LinearLayout(this);
            card.setOrientation(LinearLayout.VERTICAL);
            card.setGravity(Gravity.CENTER_HORIZONTAL);
            card.setPadding(dp(12), dp(12), dp(12), dp(12));
            GradientDrawable bg = new GradientDrawable();
            bg.setColor(sel ? (theme.isNeve ? 0xE6D6ECFA : 0xEB132538) : theme.rowBg);
            bg.setStroke(dp(sel ? 2f : 1f), sel ? 0xFF38BDF8 : theme.rowBorder);
            bg.setCornerRadius(dp(8));
            card.setBackground(bg);

            TextView bigTv = new TextView(this);
            bigTv.setText(val + " FPS");
            bigTv.setTextColor(sel ? (theme.isNeve ? 0xFF0284C7 : 0xFF38BDF8) : theme.text);
            bigTv.setTextSize(22f);
            bigTv.setTypeface(Typeface.SERIF, Typeface.BOLD);
            bigTv.setGravity(Gravity.CENTER);
            card.addView(bigTv);

            TextView descTv = new TextView(this);
            descTv.setText(fpsDescs[i]);
            descTv.setTextColor(sel ? theme.text : theme.muted);
            descTv.setTextSize(11.5f);
            descTv.setGravity(Gravity.CENTER);
            LinearLayout.LayoutParams dlp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            dlp.topMargin = dp(6);
            card.addView(descTv, dlp);

            card.setOnClickListener(v -> {
                onboardingFps = val;
                renderModal();
            });
            LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.MATCH_PARENT, 1f);
            if (i > 0) clp.leftMargin = dp(10);
            fpsRow.addView(card, clp);
        }
        modalBodyContainer.addView(fpsRow, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        suppressEvents = false;

        /* Footer: Voltar + Avançar (Compilação de Shaders) */
        Button btnBack = theme.makeFooterButton(this, "◀ Voltar", false);
        btnBack.setOnClickListener(v -> openModal("onboarding_1"));

        boolean canCompileNow = installValid && !gameRoot.isEmpty()
            && new File(gameRoot + "/Data/Skyrim - Shaders.bsa").isFile();
        Button btnFinish = theme.makeFooterButton(this, canCompileNow ? "Avançar ▶" : "Concluir", true);
        btnFinish.setOnClickListener(v -> {
            if (detectedGpuPreset == null) detectedGpuPreset = GpuPresetDetector.detect(this);
            applyGpuPresetProfile(detectedGpuPreset);
            cfgFps = onboardingFps;
            cfgVsync = 0;
            SharedPreferences spOnb = getSharedPreferences(PREFS_NAME, MODE_PRIVATE);
            if (installValid && !gameRoot.isEmpty()) {
                saveCurrentSettings(false);
                spOnb.edit()
                    .putBoolean(KEY_PENDING_ONBOARDING_PRESET, false)
                    .apply();
            } else {
                /* Folder not selected yet: remember to apply & persist detected GPU preset + chosen FPS as soon as folder is picked */
                spOnb.edit()
                    .putBoolean(KEY_PENDING_ONBOARDING_PRESET, true)
                    .putInt(KEY_PENDING_ONBOARDING_FPS, onboardingFps)
                    .apply();
            }
            if (installValid && !gameRoot.isEmpty()
                    && new File(gameRoot + "/Data/Skyrim - Shaders.bsa").isFile()) {
                openModal("onboarding_3");
            } else {
                spOnb.edit()
                    .putBoolean(KEY_ONBOARDING_DONE, true)
                    .apply();
                closeModal();
                Toast.makeText(this,
                    tr("Preset ") + tr(detectedGpuPreset.tierLabel) + tr(" aplicado (") + cfgFps + " FPS).",
                    Toast.LENGTH_LONG).show();
            }
        });
        addFooterButtons(btnBack, btnFinish);
    }

    private void renderOnboardingShadersModal() {
        modalTitleTv.setText(tr("COMPILAÇÃO DE SHADERS"));
        modalTabsBar.setVisibility(View.GONE);
        addOnboardingLangButton();

        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(theme.rowCardBg(this, false));
        card.setPadding(dp(16), dp(14), dp(16), dp(14));

        TextView introTv = new TextView(this);
        introTv.setText(tr("A compilação de shaders prepara os gráficos para o seu aparelho. Esse processo pode levar alguns minutos, mas é necessário para evitar travamentos e lentidão durante a gameplay."));
        introTv.setTextColor(theme.text);
        introTv.setTextSize(13f);
        introTv.setLineSpacing(dp(3), 1f);
        card.addView(introTv);

        TextView statusTv = new TextView(this);
        statusTv.setText(tr("Lendo BSAs (Skyrim, Update, DLCs) e preparando compiladores paralelos..."));
        statusTv.setTextColor(theme.frost);
        statusTv.setTextSize(12.5f);
        statusTv.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        LinearLayout.LayoutParams stLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        stLp.topMargin = dp(14);
        card.addView(statusTv, stLp);

        ProgressBar pb = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        pb.setIndeterminate(true);
        pb.setMax(100);
        LinearLayout.LayoutParams pbLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(18));
        pbLp.topMargin = dp(10);
        card.addView(pb, pbLp);

        TextView detailTv = new TextView(this);
        detailTv.setText(tr("O progresso já compilado é salvo mesmo se você cancelar."));
        detailTv.setTextColor(theme.muted);
        detailTv.setTextSize(11.5f);
        LinearLayout.LayoutParams dtLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        dtLp.topMargin = dp(8);
        card.addView(detailTv, dtLp);

        modalBodyContainer.addView(card, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        final Button btnSkip = theme.makeFooterButton(this, "Cancelar", false);
        final Button btnDone = theme.makeFooterButton(this, "Concluir", true);
        btnDone.setEnabled(false);
        btnDone.setAlpha(0.45f);

        btnSkip.setOnClickListener(v -> {
            if (onboardingShadersRunning) {
                btnSkip.setEnabled(false);
                statusTv.setText(tr("Cancelando e salvando progresso compilado..."));
                try { nativeCancelPrecompileShaders(); } catch (Throwable ignored) {}
            } else {
                getSharedPreferences(PREFS_NAME, MODE_PRIVATE).edit()
                    .putBoolean(KEY_ONBOARDING_DONE, true)
                    .apply();
                closeModal();
            }
        });
        btnDone.setOnClickListener(v -> {
            getSharedPreferences(PREFS_NAME, MODE_PRIVATE).edit()
                .putBoolean(KEY_ONBOARDING_DONE, true)
                .apply();
            closeModal();
        });
        addFooterButtons(btnSkip, btnDone);

        if (onboardingShadersRunning) return;
        onboardingShadersRunning = true;
        ensureMigratedCacheDirs();
        final String stateDir = getShaderStateDirForSelectedDriver();
        ensurePrewarmSeed(stateDir);

        new Thread(() -> {
            final int[] lastStats = { 0, 0, 0, 0 };
            int rc = -1;
            try {
                rc = nativePrecompileAllShaders(gameRoot, stateDir, (done, total, compiledNew, skippedCached) -> {
                    lastStats[0] = done;
                    lastStats[1] = total;
                    lastStats[2] = compiledNew;
                    lastStats[3] = skippedCached;
                    runOnUiThread(() -> {
                        if (!"onboarding_3".equals(currentModal)) return;
                        if (total > 0) {
                            pb.setIndeterminate(false);
                            pb.setMax(total);
                            pb.setProgress(Math.min(done, total));
                            int pct = (int) ((done * 100L) / total);
                            statusTv.setText(String.format(Locale.US, "%d / %d (%d%%)", done, total, pct));
                            detailTv.setText(String.format(Locale.US,
                                tr("Compilados agora: %d  |  Já em cache: %d"), compiledNew, skippedCached));
                        }
                    });
                });
            } catch (Throwable t) {
                Log.e(TAG, "Onboarding shader precompile failed", t);
                rc = -99;
            }
            final int finalRc = rc;
            runOnUiThread(() -> {
                onboardingShadersRunning = false;
                getSharedPreferences(PREFS_NAME, MODE_PRIVATE).edit()
                    .putBoolean(KEY_ONBOARDING_DONE, true)
                    .apply();
                if (!"onboarding_3".equals(currentModal)) return;
                pb.setIndeterminate(false);
                if (pb.getMax() > 0) pb.setProgress(pb.getMax());
                btnDone.setEnabled(true);
                btnDone.setAlpha(1f);
                btnSkip.setEnabled(true);
                btnSkip.setText(tr("Fechar"));
                if (finalRc == 0) {
                    statusTv.setText(String.format(Locale.US,
                        tr("Shaders compilados com sucesso! (%d novos, %d em cache)"),
                        lastStats[2], lastStats[3]));
                    closeModal();
                    Toast.makeText(MainActivity.this,
                        String.format(Locale.US, tr("Shaders compilados com sucesso! (%d novos, %d em cache)"),
                            lastStats[2], lastStats[3]),
                        Toast.LENGTH_LONG).show();
                } else if (finalRc == 1) {
                    statusTv.setText(String.format(Locale.US,
                        tr("Compilação interrompida. Progresso salvo (%d novos, %d em cache)."),
                        lastStats[2], lastStats[3]));
                    closeModal();
                    Toast.makeText(MainActivity.this,
                        String.format(Locale.US, tr("Compilação interrompida. Progresso salvo (%d novos, %d em cache)."),
                            lastStats[2], lastStats[3]),
                        Toast.LENGTH_LONG).show();
                } else {
                    statusTv.setText(tr("Falha ao pré-compilar shaders (código ") + finalRc + ").");
                }
            });
        }, "OnboardingShaderPrecompile").start();
    }

    private void renderCreditsModal() {
        modalTitleTv.setText(tr("CRÉDITOS — SKYRECOM LE"));
        modalTabsBar.setVisibility(View.GONE);

        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(theme.rowCardBg(this, false));
        card.setPadding(dp(16), dp(12), dp(16), dp(12));

        String[][] blocks = {
            {
                "Projeto & Desenvolvimento",
                "• ViiVERD3 — Idealização, projeto SKYRECOM LE, recompilação estática, launcher Android, integração de runtime e interface touch (https://github.com/ViiVERD3-M1).\n"
                + "• Licença do projeto SKYRECOM LE: GNU General Public License v3.0 (GPLv3) — aplicável ao código original do projeto."
            },
            {
                "Bibliotecas e Projetos Open-Source de Terceiros",
                "Aviso: os componentes abaixo são projetos independentes de seus respectivos autores, utilizados exclusivamente sob suas licenças open-source. Seus autores não participaram, não patrocinam e não endossam o SKYRECOM LE.\n\n"
                + "• PCRecomp (sp00nz) — Base de ferramentas para recompilação estática (Licença MIT; inclui blast / zlib por Mark Adler).\n"
                + "• MALVYR 9 & MALVYR Texture Engine (MTE) — Motor gráfico nativo Vulkan para Android/Mali TBDR, compilação paralela M9Async e transcodificação direta BCn → ASTC 4x4.\n"
                + "• SDL3 (Simple DirectMedia Layer 3 — Sam Lantinga e contribuidores) — Gerenciamento de janela, entrada e áudio no Android (Licença zlib).\n"
                + "• FAudio (Ethan Lee, Luigi Auriemma & MonoGame Team / FNA-XNA) — Reimplementação de XAudio2 / X3DAudio (Licença zlib).\n"
                + "• FFmpeg — Decodificação de áudio WMAv1/WMAv2/WMAPro via biblioteca dinâmica (Licença LGPLv2.1+, sem código GPL).\n"
                + "• libadrenotools & linkernsbypass (Billy Laws / Bylaws) — Suporte a drivers Vulkan customizados em GPUs Adreno (Licença BSD-2-Clause).\n"
                + "• libarchive (Tim Kientzle e contribuidores — Licença BSD-2-Clause), XZ Utils / liblzma (Tukaani Project — Licença 0BSD) & zlib (Licença zlib) — Extração clean-room de mods (.zip, .7z, .rar).\n"
                + "• Epimetheus & Pandora Behaviour Engine+ (Monitor144hz e contribuidores — Licença GNU GPLv3) — Motor nativo ARM64 de compilação de animações e behaviors Nemesis / FNIS / Pandora para Skyrim LE.\n"
                + "• serde-hkx (SARDONYX — Licenças MIT / Apache-2.0) — Serialização e conversão nativa de arquivos Havok HKX 32-bit LE.\n"
                + "• Microsoft STL (Microsoft Corporation e contribuidores — Licença Apache-2.0 com LLVM Exception) — Runtime C++ padrão open-source (msvcp140) carregado sob demanda para plugins SKSE compilados com MSVC.\n"
                + "• Android NDK (libc++_shared) — Biblioteca padrão C++ no Android (Licença Apache-2.0 com LLVM Exception).\n"
                + "• Vulkan-Headers & SPIRV-Headers (Khronos Group — Licenças Apache-2.0 / MIT).\n"
                + "• Zydis (Zyantific / Florian Bernd & Joel Höner — Licença MIT) — Decodificador x86-32 utilizado pelo SKYRECOM-PE32-JIT.\n"
                + "• Carregador Clean-Room PE32 & SKYRECOM-PE32-JIT ARM64 (SKYRECOM LE — Licença GPLv3, zero arquivos SKSE/Skyrim embutidos): executa a DLL oficial skse_1_9_32.dll e plugins .dll fornecidos pelo próprio usuário em sua pasta do jogo."
            },
            {
                "Repositórios e Ferramentas de Estudo Técnico",
                "Referências públicas independentes estudadas durante a pesquisa técnica (sem participação ou afiliação de seus autores):\n\n"
                + "• sc2-android-recomp (elkir0/sc2-android-recomp) — Referência de estudo para recompilação estática no Android.\n"
                + "• nfsu2-recompiled (codepdbh/nfsu2-recompiled) — Referência de estudo sobre limitações e correções de pipeline no PCRecomp.\n"
                + "• Xenia Canary — Referência de estudo para recompilação estática, pipeline de shaders e pós-processamento.\n"
                + "• Winlator Mali (Fcharan/WinMali-Dev) — Referência de estudo para GPUs Arm Mali, BCN e controles virtuais.\n"
                + "• bionic-vulkan-wrapper (incluindo bcdec por Sergii \"iOrange\" Kudlai) — Referência técnica de wrapper Vulkan e validação de texturas BCN.\n"
                + "• ModSanity — Referência de estudo conceitual (clean-room, sem código copiado) para arquitetura de gerenciador de mods do Skyrim e instalador FOMOD (ModuleConfig.xml / info.xml).\n"
                + "• SKSE 1.7.3 (Ian Patterson, Stephen Abel e equipe SKSE) & SkyUI (schlangster) — Referência de especificação ABI/Scaleform/Papyrus para camada de compatibilidade clean-room.\n"
                + "• Ferramentas de análise e build no host (fora do APK): Ghidra (NSA), LLVM/Clang/Android NDK, Slang, Capstone, Unicorn Engine (apenas testes diferenciais no PC), pefile e pyelftools."
            }
        };

        for (int i = 0; i < blocks.length; i++) {
            TextView h = new TextView(this);
            h.setText(tr(blocks[i][0]));
            h.setTextColor(theme.frost);
            h.setTextSize(13.5f);
            h.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
            LinearLayout.LayoutParams hlp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            if (i > 0) hlp.topMargin = dp(12);
            hlp.bottomMargin = dp(4);
            card.addView(h, hlp);

            TextView p = new TextView(this);
            p.setText(tr(blocks[i][1]));
            p.setTextColor(theme.text);
            p.setTextSize(12f);
            p.setLineSpacing(dp(2.5f), 1.0f);
            card.addView(p);
        }

        TextView tm = new TextView(this);
        tm.setText(tr("Projeto independente e não oficial, sem afiliação com Bethesda Softworks LLC, ZeniMax Media Inc., Valve Corporation (Steam) ou equipe SKSE. Nenhum arquivo original de The Elder Scrolls V: Skyrim é distribuído neste aplicativo."));
        tm.setTextColor(theme.muted);
        tm.setTextSize(11.5f);
        tm.setTypeface(Typeface.SANS_SERIF, Typeface.ITALIC);
        LinearLayout.LayoutParams tmlp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        tmlp.topMargin = dp(12);
        card.addView(tm, tmlp);

        modalBodyContainer.addView(card, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        Button btnBack = theme.makeFooterButton(this, "Voltar", false);
        btnBack.setOnClickListener(v -> closeModal());
        addFooterButtons(btnBack);
    }

    /* =========================================================================
     * SUBMENU 1: LOAD (Thumbnails + Multiseleção + Disabled CARREGAR rule)
     * ========================================================================= */

    private void rescanSaves() {
        if (hasAllStorageAccess() && !gameRoot.isEmpty()) {
            cachedSaves = EssSaveParser.scanSaves(gameRoot);
        } else {
            cachedSaves = Collections.emptyList();
        }
        if (selectedSaveFile == null && !cachedSaves.isEmpty()) {
            selectedSaveFile = cachedSaves.get(0).fileName;
        } else if (selectedSaveFile != null) {
            boolean still = false;
            for (EssSaveParser.SaveEntry s : cachedSaves) {
                if (s.fileName.equals(selectedSaveFile)) { still = true; break; }
            }
            if (!still) selectedSaveFile = cachedSaves.isEmpty() ? null : cachedSaves.get(0).fileName;
        }
    }

    private void renderLoadModal() {
        modalTitleTv.setText(tr("CARREGAR JOGO (LOAD)"));
        modalTabsBar.setVisibility(View.GONE);

        /* Header Top-Left: Multiseleção toggle */
        Button multiBtn = theme.makeActionButton(
            this, loadMultiSelect ? "✓ Multiseleção Ativa" : "Multiseleção", loadMultiSelect, false);
        multiBtn.setMinHeight(dp(30));
        multiBtn.setMinimumWidth(dp(90));
        multiBtn.setTextSize(11f);
        multiBtn.setOnClickListener(v -> {
            loadMultiSelect = !loadMultiSelect;
            if (!loadMultiSelect) multiSaveFiles.clear();
            renderModal();
        });
        modalHeaderLeftBox.addView(multiBtn);
        activeShortcutR3Btn = multiBtn;

        /* Header Top-Right Meta: save count + Importar Save button */
        TextView cntTv = new TextView(this);
        cntTv.setText(cachedSaves.size() + " " + tr("Saves"));
        cntTv.setTextColor(theme.muted);
        cntTv.setTextSize(12f);
        cntTv.setPadding(0, 0, dp(10), 0);
        modalMetaBox.addView(cntTv);

        Button importSaveBtn = theme.makeActionButton(this, "Importar Save", false, false);
        importSaveBtn.setMinHeight(dp(30));
        importSaveBtn.setMinimumWidth(dp(96));
        importSaveBtn.setTextSize(11f);
        importSaveBtn.setOnClickListener(v -> pickSaveToImport());
        modalMetaBox.addView(importSaveBtn);
        activeShortcutL3Btn = importSaveBtn;

        /* Footer buttons declared before card loop so card clicks update selection IN-PLACE without rebuilding or scrolling to top */
        final Button btnDel = theme.makeActionButton(this, "Excluir", false, false);
        final Button btnLoad = theme.makeFooterButton(this, "Carregar", true);
        final List<LinearLayout> saveCards = new ArrayList<>(cachedSaves.size());
        final List<CheckBox> saveChecks = new ArrayList<>(cachedSaves.size());

        final Runnable syncSaveSelectionUi = () -> {
            for (int i = 0; i < saveCards.size() && i < cachedSaves.size(); i++) {
                EssSaveParser.SaveEntry entry = cachedSaves.get(i);
                boolean sel = loadMultiSelect
                    ? multiSaveFiles.contains(entry.fileName)
                    : entry.fileName.equals(selectedSaveFile);
                saveCards.get(i).setBackground(theme.rowCardBg(this, sel));
                if (i < saveChecks.size() && saveChecks.get(i) != null) {
                    saveChecks.get(i).setChecked(sel);
                }
            }
            int delCount = loadMultiSelect ? multiSaveFiles.size() : (selectedSaveFile != null ? 1 : 0);
            btnDel.setText(loadMultiSelect ? (tr("Excluir") + " (" + multiSaveFiles.size() + ")") : tr("Excluir"));
            theme.styleActionButton(this, btnDel, false, delCount == 0, delCount > 0);
            boolean canLoadNow = (!loadMultiSelect) && (selectedSaveFile != null) && installValid;
            theme.styleActionButton(this, btnLoad, true, !canLoadNow, false);
        };

        /* Body: Save cards */
        if (cachedSaves.isEmpty()) {
            TextView empty = new TextView(this);
            empty.setText(gameRoot.isEmpty()
                ? tr("Selecione a pasta do Skyrim LE em OPÇÕES -> Geral para listar seus saves.")
                : tr("Nenhum save (.ess) encontrado em SKYRECOM/Documents/Skyrim/Saves."));
            empty.setTextColor(theme.muted);
            empty.setTextSize(13.5f);
            empty.setGravity(Gravity.CENTER);
            empty.setPadding(dp(20), dp(40), dp(20), dp(40));
            modalBodyContainer.addView(empty);
        } else {
            Bitmap fallbackThumb = getFallbackThumbBitmap();
            for (final EssSaveParser.SaveEntry s : cachedSaves) {
                final boolean isSel = loadMultiSelect
                    ? multiSaveFiles.contains(s.fileName)
                    : s.fileName.equals(selectedSaveFile);

                LinearLayout card = new LinearLayout(this);
                card.setOrientation(LinearLayout.HORIZONTAL);
                card.setGravity(Gravity.CENTER_VERTICAL);
                card.setBackground(theme.rowCardBg(this, isSel));
                card.setPadding(dp(12), dp(8), dp(14), dp(8));
                LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                clp.bottomMargin = dp(8);

                CheckBox chkRef = null;
                if (loadMultiSelect) {
                    CheckBox chk = new CheckBox(this);
                    theme.styleCheckBox(chk);
                    chk.setChecked(isSel);
                    chk.setClickable(false);
                    chk.setFocusable(false);
                    LinearLayout.LayoutParams chLp = new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                    chLp.rightMargin = dp(10);
                    card.addView(chk, chLp);
                    chkRef = chk;
                }

                ImageView thumb = new ImageView(this);
                thumb.setScaleType(ImageView.ScaleType.CENTER_CROP);
                thumb.setBackgroundColor(0xFF000000);
                if (s.thumbnail != null) thumb.setImageBitmap(s.thumbnail);
                else if (fallbackThumb != null) thumb.setImageBitmap(fallbackThumb);
                LinearLayout.LayoutParams thLp = new LinearLayout.LayoutParams(dp(136), dp(76));
                thLp.rightMargin = dp(14);
                card.addView(thumb, thLp);

                LinearLayout infoCol = new LinearLayout(this);
                infoCol.setOrientation(LinearLayout.VERTICAL);
                TextView title = new TextView(this);
                title.setText(s.playerName + " — " + s.saveType + " #" + s.saveNumber);
                title.setTextColor(theme.text);
                title.setTextSize(14f);
                title.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
                infoCol.addView(title);

                TextView loc = new TextView(this);
                loc.setText(s.playerLocation);
                loc.setTextColor(theme.muted);
                loc.setTextSize(12f);
                infoCol.addView(loc);

                TextView fn = new TextView(this);
                fn.setText(s.fileName);
                fn.setTextColor(theme.muted);
                fn.setTextSize(10.5f);
                infoCol.addView(fn);
                card.addView(infoCol, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

                LinearLayout metaCol = new LinearLayout(this);
                metaCol.setOrientation(LinearLayout.VERTICAL);
                metaCol.setGravity(Gravity.END);
                TextView lvl = new TextView(this);
                lvl.setText(tr("Nv. ") + s.playerLevel + (s.gameDate != null && !s.gameDate.isEmpty() ? (" • " + s.gameDate) : ""));
                lvl.setTextColor(theme.frost);
                lvl.setTextSize(12.5f);
                lvl.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
                metaCol.addView(lvl);

                TextView dateTv = new TextView(this);
                dateTv.setText(s.formattedDate);
                dateTv.setTextColor(theme.muted);
                dateTv.setTextSize(11.5f);
                metaCol.addView(dateTv);
                card.addView(metaCol);

                saveCards.add(card);
                saveChecks.add(chkRef);

                card.setOnClickListener(v -> {
                    if (loadMultiSelect) {
                        if (multiSaveFiles.contains(s.fileName)) multiSaveFiles.remove(s.fileName);
                        else multiSaveFiles.add(s.fileName);
                    } else {
                        selectedSaveFile = s.fileName;
                    }
                    syncSaveSelectionUi.run();
                });

                modalBodyContainer.addView(card, clp);
            }
        }

        /* Footer: Excluir / Excluir (N) | Carregar (STRICTLY DISABLED during Multiseleção!) | Voltar */
        syncSaveSelectionUi.run();
        btnDel.setOnClickListener(v -> confirmDeleteSelectedSaves());

        btnLoad.setOnClickListener(v -> {
            boolean canLoad = (!loadMultiSelect) && (selectedSaveFile != null) && installValid;
            if (!canLoad) return;
            EssSaveParser.SaveEntry target = findSaveByName(selectedSaveFile);
            if (target != null) {
                List<String> missing = EssSaveParser.findMissingPlugins(target.file, gameRoot);
                if (!missing.isEmpty()) {
                    StringBuilder sb = new StringBuilder();
                    sb.append(tr("Este save depende de mods/DLCs que não estão ativos no momento:\n\n"));
                    int showMax = Math.min(missing.size(), 12);
                    for (int mi = 0; mi < showMax; mi++) {
                        sb.append("• ").append(missing.get(mi)).append('\n');
                    }
                    if (missing.size() > showMax) {
                        sb.append("• ... (+").append(missing.size() - showMax).append(")\n");
                    }
                    sb.append('\n').append(tr("Alguns objetos ou progressos podem não estar disponíveis. Deseja carregar mesmo assim?"));
                    new AlertDialog.Builder(MainActivity.this)
                        .setTitle(tr("Conteúdo Ausente no Save"))
                        .setMessage(sb.toString())
                        .setNegativeButton(tr("Cancelar"), null)
                        .setPositiveButton(tr("Carregar Mesmo Assim"), (dlg, w) -> {
                            closeModal();
                            launchEngineSurfaceInternal(false, true, target.baseName, target, true);
                        })
                        .show();
                } else {
                    closeModal();
                    launchEngineSurfaceInternal(false, true, target.baseName, target, false);
                }
            }
        });

        Button btnBack = theme.makeFooterButton(this, "Voltar", false);
        btnBack.setOnClickListener(v -> closeModal());
        activeFooterResetBtn = btnDel;
        activeFooterApplyBtn = btnLoad;
        activeFooterBackBtn = btnBack;

        addFooterButtons(btnDel, btnLoad, btnBack);
    }

    private EssSaveParser.SaveEntry findSaveByName(String fileName) {
        if (fileName == null) return null;
        for (EssSaveParser.SaveEntry s : cachedSaves) {
            if (s.fileName.equals(fileName)) return s;
        }
        return null;
    }

    private void confirmDeleteSelectedSaves() {
        final List<EssSaveParser.SaveEntry> targets = new ArrayList<>();
        if (loadMultiSelect) {
            for (EssSaveParser.SaveEntry s : cachedSaves) {
                if (multiSaveFiles.contains(s.fileName)) targets.add(s);
            }
        } else {
            EssSaveParser.SaveEntry one = findSaveByName(selectedSaveFile);
            if (one != null) targets.add(one);
        }
        if (targets.isEmpty()) return;

        String msg = targets.size() == 1
            ? (tr("Excluir permanentemente o save") + " '" + targets.get(0).fileName + "'?")
            : (tr("Excluir permanentemente") + " " + targets.size() + " " + tr("saves selecionados?"));
        new AlertDialog.Builder(this)
            .setTitle(tr("Excluir Save(s)"))
            .setMessage(msg)
            .setPositiveButton(tr("Excluir"), (d, w) -> {
                for (EssSaveParser.SaveEntry s : targets) {
                    if (s.file != null && s.file.exists()) s.file.delete();
                    File skse = new File(s.file.getParentFile(), s.baseName + ".skse");
                    if (skse.exists()) skse.delete();
                }
                multiSaveFiles.clear();
                rescanSaves();
                updateLoadButtonCounter();
                renderModal();
                Toast.makeText(this, targets.size() + " " + tr("save(s) excluído(s)."), Toast.LENGTH_SHORT).show();
            })
            .setNegativeButton(tr("Cancelar"), null)
            .show();
    }

    /* =========================================================================
     * SUBMENU 2: MODS (2 Exclusive Tabs: Mods + Plugins | ZIP/7z/RAR + FOMOD)
     * ========================================================================= */

    private void rescanModsAndPlugins() {
        if (gameRoot.isEmpty() || !hasAllStorageAccess()) {
            cachedMods = new ArrayList<>();
            cachedPlugins = new ArrayList<>();
            cachedSkseAvailable = false;
            return;
        }
        ModManager mm = new ModManager(gameRoot);
        cachedMods = mm.loadMods();
        cachedPlugins = mm.loadPlugins();
        cachedSkseAvailable = hasSkse173Installed(gameRoot);
        cachedAnimPending = BehaviorEngineManager.quickHasPendingAnimations(gameRoot, cachedMods);
        cachedBehaviorScan = null;
    }

    private void renderModsModal() {
        modalTitleTv.setText(tr("GERENCIADOR DE MODS"));
        modalTabsBar.setVisibility(View.VISIBLE);

        int activeMods = 0;
        for (ModManager.ModEntry m : cachedMods) if (m.enabled) activeMods++;
        int activePl = 0;
        for (ModManager.PluginEntry p : cachedPlugins) if (p.active) activePl++;

        TextView metaTv = new TextView(this);
        metaTv.setText(tr("Mods: ") + activeMods + "/" + cachedMods.size() + tr("  |  Plugins: ") + activePl + "/" + cachedPlugins.size());
        metaTv.setTextColor(theme.muted);
        metaTv.setTextSize(11.5f);
        metaTv.setSingleLine(true);
        metaTv.setEllipsize(android.text.TextUtils.TruncateAt.END);
        modalHeaderLeftBox.addView(metaTv);

        if ("mods".equals(activeModsTab)) {
            boolean skseAvailable = cachedSkseAvailable;
            TextView skseBadge = skseAvailable
                ? makeStatusBadge("✓ " + tr("SKSE ENCONTRADO"), 0x3316A34A, 0xFF22C55E, 0xFF4ADE80)
                : makeStatusBadge("✕ " + tr("SKSE NÃO ENCONTRADO"), 0x33DC2626, 0xFFEF4444, 0xFFFCA5A5);
            skseBadge.setTextSize(10.5f);
            skseBadge.setPadding(dp(8), dp(3), dp(8), dp(3));
            modalMetaBox.addView(skseBadge);

            if (!skseAvailable && installValid) {
                Button btnInstallSkse = theme.makeActionButton(this, "Instalar SKSE", true, false);
                btnInstallSkse.setMinHeight(dp(25));
                btnInstallSkse.setMinimumHeight(dp(25));
                btnInstallSkse.setMinWidth(dp(84));
                btnInstallSkse.setMinimumWidth(dp(84));
                btnInstallSkse.setTextSize(10.5f);
                btnInstallSkse.setPadding(dp(9), dp(2), dp(9), dp(2));
                btnInstallSkse.setOnClickListener(v -> promptAndPickSkseArchive());
                LinearLayout.LayoutParams skLp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                skLp.leftMargin = dp(6);
                modalMetaBox.addView(btnInstallSkse, skLp);
                activeShortcutL3Btn = btnInstallSkse;
            }
        }

        /* Exclusive 3-tab bar: Mods | Plugins | Animações  +  [Search (Mods only)]  +  [Multiseleção]  +  [↻ Atualizar] */
        Button tMods = theme.makeTabButton(this, "Mods", "mods".equals(activeModsTab));
        Button tPlg  = theme.makeTabButton(this, "Plugins", "plugins".equals(activeModsTab));
        Button tAnim = theme.makeTabButton(this, "Animações", "animations".equals(activeModsTab));
        if (cachedAnimPending) {
            tAnim.setAllCaps(false);
            String animCap = tr("Animações").toUpperCase(Locale.getDefault());
            android.text.SpannableStringBuilder ssb = new android.text.SpannableStringBuilder(animCap + " ●");
            int dotStart = ssb.length() - 1;
            ssb.setSpan(new android.text.style.ForegroundColorSpan(0xFFF59E0B),
                dotStart, ssb.length(), android.text.Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            ssb.setSpan(new android.text.style.RelativeSizeSpan(1.45f),
                dotStart, ssb.length(), android.text.Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            tAnim.setText(ssb);
        }
        tMods.setFocusable(false);
        tPlg.setFocusable(false);
        tAnim.setFocusable(false);
        tMods.setOnClickListener(v -> { activeModsTab = "mods"; renderModal(); });
        tPlg.setOnClickListener(v -> {
            activeModsTab = "plugins";
            modsMultiSelect = false;
            multiModIds.clear();
            renderModal();
        });
        tAnim.setOnClickListener(v -> {
            activeModsTab = "animations";
            modsMultiSelect = false;
            multiModIds.clear();
            if (cachedBehaviorScan == null && !behaviorScanLoading) {
                triggerBehaviorScanAsync();
            }
            renderModal();
        });
        addTabButtons(tMods, tPlg, tAnim);

        if ("mods".equals(activeModsTab)) {
            /* Lightweight top-bar search box (filters modRows in-place in <0.1ms with zero modal rebuild) */
            LinearLayout searchBox = new LinearLayout(this);
            searchBox.setOrientation(LinearLayout.HORIZONTAL);
            searchBox.setGravity(Gravity.CENTER_VERTICAL);
            searchBox.setPadding(dp(8), 0, dp(4), 0);
            searchBox.setMinimumWidth(dp(130));
            searchBox.setFocusable(false);
            android.graphics.drawable.GradientDrawable sbg = new android.graphics.drawable.GradientDrawable();
            sbg.setColor(theme.inputBg);
            sbg.setCornerRadius(dp(6));
            sbg.setStroke(dp(1), theme.rowBorder);
            searchBox.setBackground(sbg);

            EditText searchEt = new EditText(this);
            searchEt.setHint(tr("Pesquisar mods..."));
            searchEt.setText(modSearchQuery);
            searchEt.setTextColor(theme.text);
            searchEt.setHintTextColor(theme.muted);
            searchEt.setTextSize(11.5f);
            searchEt.setSingleLine(true);
            searchEt.setInputType(InputType.TYPE_CLASS_TEXT
                | InputType.TYPE_TEXT_VARIATION_FILTER
                | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
            searchEt.setBackground(null);
            searchEt.setPadding(0, dp(2), dp(2), dp(2));
            searchEt.setImeOptions(android.view.inputmethod.EditorInfo.IME_ACTION_SEARCH
                | android.view.inputmethod.EditorInfo.IME_FLAG_NO_EXTRACT_UI);
            searchEt.setFocusable(true);
            searchEt.setFocusableInTouchMode(true);
            searchEt.setOnEditorActionListener((tv, actionId, ev) -> {
                if (actionId == android.view.inputmethod.EditorInfo.IME_ACTION_SEARCH
                        || actionId == android.view.inputmethod.EditorInfo.IME_ACTION_DONE) {
                    try {
                        android.view.inputmethod.InputMethodManager imm =
                            (android.view.inputmethod.InputMethodManager) getSystemService(INPUT_METHOD_SERVICE);
                        if (imm != null) imm.hideSoftInputFromWindow(searchEt.getWindowToken(), 0);
                    } catch (Throwable ignored) {}
                    searchEt.clearFocus();
                    return true;
                }
                return false;
            });
            searchBox.setOnClickListener(v -> {
                searchEt.requestFocus();
                searchEt.setSelection(searchEt.getText().length());
                searchEt.post(() -> {
                    try {
                        android.view.inputmethod.InputMethodManager imm =
                            (android.view.inputmethod.InputMethodManager) getSystemService(INPUT_METHOD_SERVICE);
                        if (imm != null) imm.showSoftInput(searchEt, android.view.inputmethod.InputMethodManager.SHOW_IMPLICIT);
                    } catch (Throwable ignored) {}
                });
            });
            searchBox.addView(searchEt, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f));

            TextView clearBtn = new TextView(this);
            clearBtn.setText("✕");
            clearBtn.setTextColor(theme.muted);
            clearBtn.setTextSize(11f);
            clearBtn.setGravity(Gravity.CENTER);
            clearBtn.setPadding(dp(4), dp(2), dp(4), dp(2));
            clearBtn.setFocusable(false);
            clearBtn.setVisibility(modSearchQuery.isEmpty() ? View.GONE : View.VISIBLE);
            clearBtn.setOnClickListener(v -> {
                searchEt.setText("");
                try {
                    android.view.inputmethod.InputMethodManager imm =
                        (android.view.inputmethod.InputMethodManager) getSystemService(INPUT_METHOD_SERVICE);
                    if (imm != null) imm.hideSoftInputFromWindow(searchEt.getWindowToken(), 0);
                } catch (Throwable ignored) {}
                searchEt.clearFocus();
            });
            searchBox.addView(clearBtn, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));

            searchEt.addTextChangedListener(new android.text.TextWatcher() {
                @Override public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
                @Override public void onTextChanged(CharSequence s, int start, int before, int count) {}
                @Override public void afterTextChanged(android.text.Editable s) {
                    modSearchQuery = s != null ? s.toString() : "";
                    clearBtn.setVisibility(modSearchQuery.isEmpty() ? View.GONE : View.VISIBLE);
                    if (applyModSearchFilter != null) applyModSearchFilter.run();
                }
            });

            LinearLayout.LayoutParams sblp = new LinearLayout.LayoutParams(0, dp(28), 1f);
            sblp.leftMargin = dp(10);
            sblp.rightMargin = dp(2);
            modalTabsBar.addView(searchBox, sblp);
        } else {
            View tabSpacer = new View(this);
            modalTabsBar.addView(tabSpacer, new LinearLayout.LayoutParams(0, dp(1), 1f));
        }

        if ("mods".equals(activeModsTab)) {
            Button modMultiBtn = theme.makeActionButton(
                this, modsMultiSelect ? "✓ Multiseleção Ativa" : "Multiseleção", modsMultiSelect, false);
            modMultiBtn.setFocusable(false);
            modMultiBtn.setMinHeight(dp(26));
            modMultiBtn.setMinimumHeight(dp(26));
            modMultiBtn.setMinWidth(dp(84));
            modMultiBtn.setMinimumWidth(dp(84));
            modMultiBtn.setTextSize(10.5f);
            modMultiBtn.setPadding(dp(10), dp(2), dp(10), dp(2));
            modMultiBtn.setOnClickListener(v -> {
                modsMultiSelect = !modsMultiSelect;
                if (!modsMultiSelect) multiModIds.clear();
                renderModal();
            });
            LinearLayout.LayoutParams mmlp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            mmlp.leftMargin = dp(8);
            modalTabsBar.addView(modMultiBtn, mmlp);
            if (!modsMultiSelect) {
                activeShortcutR3Btn = modMultiBtn;
            }
        }

        View refreshWheelBtn = makeModRefreshWheelButton();
        refreshWheelBtn.setFocusable(false);
        if (activeShortcutL3Btn == null && !modsMultiSelect) {
            activeShortcutL3Btn = refreshWheelBtn;
        }
        refreshWheelBtn.setOnClickListener(v -> {
            final String rootSnap = gameRoot;
            final boolean hasPerm = hasAllStorageAccess();
            launcherIoExecutor.execute(() -> {
                final List<ModManager.ModEntry> fm;
                final List<ModManager.PluginEntry> fp;
                final boolean fSkse = !rootSnap.isEmpty() && hasPerm && hasSkse173Installed(rootSnap);
                if (!rootSnap.isEmpty() && hasPerm) {
                    ModManager mmr = new ModManager(rootSnap);
                    fm = mmr.loadMods();
                    fp = mmr.loadPlugins();
                } else {
                    fm = new ArrayList<>();
                    fp = new ArrayList<>();
                }
                runOnUiThread(() -> {
                    cachedMods = fm;
                    cachedPlugins = fp;
                    cachedSkseAvailable = fSkse;
                    cachedAnimPending = BehaviorEngineManager.quickHasPendingAnimations(rootSnap, fm);
                    cachedBehaviorScan = null;
                    if ("mods".equals(currentModal)) {
                        if ("animations".equals(activeModsTab)) {
                            triggerBehaviorScanAsync();
                        }
                        renderModal();
                    }
                    Toast.makeText(this, tr("Lista de mods e plugins atualizada."), Toast.LENGTH_SHORT).show();
                });
            });
        });
        LinearLayout.LayoutParams rflp = new LinearLayout.LayoutParams(dp(28), dp(28));
        rflp.leftMargin = dp(8);
        modalTabsBar.addView(refreshWheelBtn, rflp);

        if ("mods".equals(activeModsTab)) {
            renderModsTabBody();
        } else if ("animations".equals(activeModsTab)) {
            renderAnimationsTabBody();
        } else {
            renderPluginsTabBody();
        }
    }

    private static Bitmap decodeSampledFile(File f, int reqW, int reqH) {
        if (f == null || !f.isFile()) return null;
        try {
            BitmapFactory.Options bounds = new BitmapFactory.Options();
            bounds.inJustDecodeBounds = true;
            BitmapFactory.decodeFile(f.getAbsolutePath(), bounds);
            int sample = 1;
            if (bounds.outHeight > reqH || bounds.outWidth > reqW) {
                int halfH = bounds.outHeight / 2;
                int halfW = bounds.outWidth / 2;
                while ((halfH / sample) >= reqH && (halfW / sample) >= reqW) {
                    sample *= 2;
                }
            }
            BitmapFactory.Options opts = new BitmapFactory.Options();
            opts.inSampleSize = sample;
            opts.inPreferredConfig = Bitmap.Config.RGB_565;
            return BitmapFactory.decodeFile(f.getAbsolutePath(), opts);
        } catch (Throwable ignored) {
            return null;
        }
    }

    /** Crisp circular refresh wheel icon button (↻) matching the active launcher theme */
    private View makeModRefreshWheelButton() {
        final int strokeCol = theme.frost;
        final int bgCol = theme.panelBg;
        final int borderCol = theme.rowBorder;
        View v = new View(this) {
            private final Paint pArc = new Paint(Paint.ANTI_ALIAS_FLAG);
            private final Paint pArrow = new Paint(Paint.ANTI_ALIAS_FLAG);
            private final RectF oval = new RectF();
            private final Path arrow = new Path();
            @Override
            protected void onDraw(Canvas c) {
                super.onDraw(c);
                float w = getWidth(), h = getHeight();
                float cx = w * 0.5f, cy = h * 0.5f;
                float r = Math.min(w, h) * 0.28f;
                pArc.setStyle(Paint.Style.STROKE);
                pArc.setStrokeWidth(Math.max(2f, dp(1.8f)));
                pArc.setStrokeCap(Paint.Cap.ROUND);
                pArc.setColor(strokeCol);
                oval.set(cx - r, cy - r, cx + r, cy + r);
                c.drawArc(oval, -55f, 285f, false, pArc);

                /* Arrowhead at the end of the clockwise wheel arc (~-55 deg) */
                double rad = Math.toRadians(-55.0);
                float ax = cx + (float) (r * Math.cos(rad));
                float ay = cy + (float) (r * Math.sin(rad));
                float sz = Math.max(3.5f, dp(3.4f));
                pArrow.setStyle(Paint.Style.FILL);
                pArrow.setColor(strokeCol);
                arrow.reset();
                arrow.moveTo(ax + sz * 0.55f, ay + sz * 0.55f);
                arrow.lineTo(ax - sz * 0.95f, ay + sz * 0.15f);
                arrow.lineTo(ax + sz * 0.15f, ay - sz * 0.95f);
                arrow.close();
                c.drawPath(arrow, pArrow);
            }
        };
        GradientDrawable gd = new GradientDrawable();
        gd.setShape(GradientDrawable.OVAL);
        gd.setColor(bgCol);
        gd.setStroke(dp(1.2f), borderCol);
        v.setBackground(gd);
        v.setContentDescription(tr("Atualizar"));
        LauncherTheme.attachPressFeedback(v);
        return v;
    }

    /** Green/Gray ON-OFF pill switch paired with Ativo/Inativo status text right next to it */
    private LinearLayout makeModActiveSwitchControl(boolean enabled) {
        LinearLayout wrap = new LinearLayout(this);
        wrap.setOrientation(LinearLayout.HORIZONTAL);
        wrap.setGravity(Gravity.CENTER_VERTICAL);
        wrap.setPadding(dp(2), dp(2), dp(6), dp(2));

        FrameLayout track = new FrameLayout(this);
        GradientDrawable tgd = new GradientDrawable();
        tgd.setCornerRadius(dp(10));
        if (enabled) {
            tgd.setColor(0xFF16A34A);
            tgd.setStroke(dp(1f), 0xFF4ADE80);
        } else {
            tgd.setColor(theme.isNeve ? 0xFF94A3B8 : 0xFF475569);
            tgd.setStroke(dp(1f), theme.isNeve ? 0xFF64748B : 0xFF64748B);
        }
        track.setBackground(tgd);
        LinearLayout.LayoutParams trLp = new LinearLayout.LayoutParams(dp(36), dp(19));
        wrap.addView(track, trLp);

        View thumb = new View(this);
        GradientDrawable thGd = new GradientDrawable();
        thGd.setShape(GradientDrawable.OVAL);
        thGd.setColor(0xFFFFFFFF);
        thumb.setBackground(thGd);
        FrameLayout.LayoutParams thLp = new FrameLayout.LayoutParams(
            dp(13), dp(13), (enabled ? Gravity.END : Gravity.START) | Gravity.CENTER_VERTICAL);
        if (enabled) thLp.rightMargin = dp(3);
        else thLp.leftMargin = dp(3);
        track.addView(thumb, thLp);

        TextView stTv = new TextView(this);
        stTv.setText(tr(enabled ? "Ativo" : "Inativo"));
        stTv.setTextColor(enabled ? theme.activeGreen : theme.muted);
        stTv.setTextSize(10.5f);
        stTv.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        stTv.setSingleLine(true);
        stTv.setMinWidth(dp(42));
        LinearLayout.LayoutParams sLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        sLp.leftMargin = dp(6);
        wrap.addView(stTv, sLp);

        LauncherTheme.attachPressFeedback(wrap);
        return wrap;
    }

    /** Custom launcher-themed blue progress bar modal (replaces legacy Android ProgressDialog) */
    private final class LauncherProgressModal {
        final AlertDialog dialog;
        final TextView titleTv;
        final TextView statusTv;
        final TextView pctTv;
        final ProgressBar pb;

        LauncherProgressModal(String title, String initialStatus) {
            this(title, initialStatus, null);
        }

        LauncherProgressModal(String title, String initialStatus, final Runnable onCancel) {
            LinearLayout box = new LinearLayout(MainActivity.this);
            box.setOrientation(LinearLayout.VERTICAL);
            box.setPadding(dp(16), dp(14), dp(16), dp(14));
            GradientDrawable bg = new GradientDrawable();
            bg.setColor(theme.panelBg);
            bg.setStroke(dp(1.2f), theme.frost);
            bg.setCornerRadius(dp(6));
            box.setBackground(bg);

            LinearLayout topRow = new LinearLayout(MainActivity.this);
            topRow.setOrientation(LinearLayout.HORIZONTAL);
            topRow.setGravity(Gravity.CENTER_VERTICAL);

            titleTv = new TextView(MainActivity.this);
            titleTv.setText(title);
            titleTv.setTextColor(theme.text);
            titleTv.setTextSize(13.5f);
            titleTv.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
            titleTv.setSingleLine(true);
            titleTv.setEllipsize(android.text.TextUtils.TruncateAt.END);
            topRow.addView(titleTv, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

            pctTv = new TextView(MainActivity.this);
            pctTv.setText("");
            pctTv.setTextColor(theme.frost);
            pctTv.setTextSize(11.5f);
            pctTv.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
            topRow.addView(pctTv, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            box.addView(topRow);

            statusTv = new TextView(MainActivity.this);
            statusTv.setText(initialStatus);
            statusTv.setTextColor(theme.muted);
            statusTv.setTextSize(11.5f);
            statusTv.setMaxLines(2);
            statusTv.setEllipsize(android.text.TextUtils.TruncateAt.END);
            LinearLayout.LayoutParams stLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            stLp.topMargin = dp(6);
            box.addView(statusTv, stLp);

            pb = new ProgressBar(MainActivity.this, null, android.R.attr.progressBarStyleHorizontal);
            pb.setMax(100);
            pb.setIndeterminate(true);

            /* Launcher blue bar drawable (matching sky/frost blue progress theme) */
            GradientDrawable trackDr = new GradientDrawable();
            trackDr.setCornerRadius(dp(5));
            trackDr.setColor(theme.isNeve ? 0xFFDCE6F2 : 0xFF1E293B);
            trackDr.setStroke(dp(1f), theme.isNeve ? 0xFFB6C8DC : 0xFF334155);

            GradientDrawable fillDr = new GradientDrawable(
                GradientDrawable.Orientation.LEFT_RIGHT,
                new int[]{ 0xFF0284C7, 0xFF38BDF8 });
            fillDr.setCornerRadius(dp(5));
            ClipDrawable clipDr = new ClipDrawable(fillDr, Gravity.START, ClipDrawable.HORIZONTAL);
            LayerDrawable layer = new LayerDrawable(new Drawable[]{ trackDr, clipDr });
            layer.setId(0, android.R.id.background);
            layer.setId(1, android.R.id.progress);
            pb.setProgressDrawable(layer);
            if (pb.getIndeterminateDrawable() != null) {
                pb.getIndeterminateDrawable().mutate().setColorFilter(0xFF0EA5E9, PorterDuff.Mode.SRC_IN);
            }

            LinearLayout.LayoutParams pbLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(10));
            pbLp.topMargin = dp(10);
            box.addView(pb, pbLp);

            if (onCancel != null) {
                LinearLayout cancelRow = new LinearLayout(MainActivity.this);
                cancelRow.setOrientation(LinearLayout.HORIZONTAL);
                cancelRow.setGravity(Gravity.END);
                Button btnCancel = theme.makeFooterButton(MainActivity.this, "Cancelar", false);
                btnCancel.setOnClickListener(v -> {
                    btnCancel.setEnabled(false);
                    statusTv.setText(tr("Cancelando..."));
                    onCancel.run();
                });
                LinearLayout.LayoutParams cLp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                cLp.topMargin = dp(10);
                cancelRow.addView(btnCancel);
                box.addView(cancelRow, cLp);
            }

            dialog = new AlertDialog.Builder(MainActivity.this)
                .setView(box)
                .setCancelable(false)
                .create();
            if (dialog.getWindow() != null) {
                dialog.getWindow().setBackgroundDrawableResource(android.R.color.transparent);
            }
            dialog.show();
        }

        void update(String msg, int pct) {
            if (msg != null) statusTv.setText(msg);
            if (pct < 0) {
                pb.setIndeterminate(true);
                pctTv.setText("");
            } else {
                int clamped = Math.max(0, Math.min(100, pct));
                pb.setIndeterminate(false);
                pb.setProgress(clamped);
                pctTv.setText(clamped + "%");
            }
        }

        void dismiss() {
            try { if (dialog != null && dialog.isShowing()) dialog.dismiss(); } catch (Throwable ignored) {}
        }
    }

    private void renderModsTabBody() {
        final List<LinearLayout> modRows = new ArrayList<>(cachedMods.size());
        final List<CheckBox> modMultiChecks = new ArrayList<>(cachedMods.size());
        final Button btnBatchEnable  = theme.makeFooterButton(this, "Ativar (0)", true);
        final Button btnBatchDisable = theme.makeFooterButton(this, "Desativar (0)", false);
        final Button btnBatchDelete  = theme.makeFooterButton(this, "Excluir (0)", false);
        final Button btnSelectAllMods = theme.makeFooterButton(this, "Sel. Todos", false);

        final Runnable syncModMultiUi = () -> {
            if (!modsMultiSelect) return;
            int selCount = 0;
            int selDisabledCount = 0;
            int selEnabledCount = 0;
            for (int i = 0; i < modRows.size() && i < cachedMods.size(); i++) {
                ModManager.ModEntry me = cachedMods.get(i);
                boolean sel = multiModIds.contains(me.id);
                if (sel) {
                    selCount++;
                    if (me.enabled) selEnabledCount++;
                    else selDisabledCount++;
                }
                modRows.get(i).setBackground(theme.rowCardBg(this, sel));
                if (i < modMultiChecks.size() && modMultiChecks.get(i) != null) {
                    modMultiChecks.get(i).setChecked(sel);
                }
            }
            btnBatchEnable.setText(tr("Ativar") + " (" + selDisabledCount + ")");
            btnBatchDisable.setText(tr("Desativar") + " (" + selEnabledCount + ")");
            btnBatchDelete.setText(tr("Excluir") + " (" + selCount + ")");
            theme.styleActionButton(this, btnBatchEnable, true, selDisabledCount == 0, false);
            theme.styleActionButton(this, btnBatchDisable, false, selEnabledCount == 0, false);
            theme.styleActionButton(this, btnBatchDelete, false, selCount == 0, selCount > 0);
            boolean allSel = !cachedMods.isEmpty() && selCount == cachedMods.size();
            btnSelectAllMods.setText(tr(allSel ? "Limpar" : "Sel. Todos"));
        };

        if (gameRoot.isEmpty() || !installValid) {
            TextView tv = new TextView(this);
            tv.setText(tr("Configure uma pasta válida do Skyrim LE em OPÇÕES -> Geral para instalar e gerenciar mods."));
            tv.setTextColor(theme.muted);
            tv.setGravity(Gravity.CENTER);
            tv.setPadding(dp(20), dp(40), dp(20), dp(40));
            modalBodyContainer.addView(tv);
        } else if (cachedMods.isEmpty()) {
            TextView tv = new TextView(this);
            tv.setText(tr("Nenhum mod instalado ainda.\nToque em INSTALAR abaixo para importar arquivos .zip, .7z ou .rar (com suporte automático a FOMOD)."));
            tv.setTextColor(theme.muted);
            tv.setTextSize(13f);
            tv.setGravity(Gravity.CENTER);
            tv.setPadding(dp(20), dp(40), dp(20), dp(40));
            modalBodyContainer.addView(tv);
        } else {
            final ModManager mm = new ModManager(gameRoot);
            final Bitmap fallback = getFallbackThumbBitmap();
            final int thumbW = dp(52), thumbH = dp(38);
            for (int i = 0; i < cachedMods.size(); i++) {
                final int idx = i;
                final ModManager.ModEntry m = cachedMods.get(i);
                final boolean isMultiSel = modsMultiSelect && multiModIds.contains(m.id);

                LinearLayout row = new LinearLayout(this);
                row.setOrientation(LinearLayout.HORIZONTAL);
                row.setGravity(Gravity.CENTER_VERTICAL);
                row.setBackground(theme.rowCardBg(this, modsMultiSelect ? isMultiSel : m.enabled));
                row.setPadding(dp(10), dp(5), dp(10), dp(5));
                LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                rlp.bottomMargin = dp(5);

                CheckBox mChkRef = null;
                if (modsMultiSelect) {
                    CheckBox mChk = new CheckBox(this);
                    theme.styleCheckBox(mChk);
                    mChk.setChecked(isMultiSel);
                    mChk.setClickable(false);
                    mChk.setFocusable(false);
                    LinearLayout.LayoutParams chLp = new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                    chLp.rightMargin = dp(4);
                    row.addView(mChk, chLp);
                    mChkRef = mChk;
                }

                /* Green/Gray ON-OFF Switch + Ativo/Inativo status label right beside it */
                LinearLayout activeSwitch = makeModActiveSwitchControl(m.enabled);
                activeSwitch.setOnClickListener(v -> {
                    if (modsMultiSelect) {
                        if (multiModIds.contains(m.id)) multiModIds.remove(m.id);
                        else multiModIds.add(m.id);
                        syncModMultiUi.run();
                        return;
                    }
                    boolean wasEnabled = m.enabled;
                    m.enabled = !m.enabled;
                    if (!wasEnabled && m.enabled && !m.plugins.isEmpty()) {
                        for (String pl : m.plugins) {
                            pendingReenabledPlugins.add(pl);
                            for (ModManager.PluginEntry pe : cachedPlugins) {
                                if (pe.filename.equalsIgnoreCase(pl)) {
                                    pe.active = true;
                                }
                            }
                        }
                    }
                    if (installValid) {
                        applyModsDeploymentAsync(m.name + (m.enabled ? " " + tr("ativado.") : " " + tr("desativado.")));
                    } else {
                        renderModal();
                    }
                });
                row.addView(activeSwitch);

                final ImageView iv = new ImageView(this);
                iv.setScaleType(ImageView.ScaleType.CENTER_CROP);
                final String modThumbKey = m.id;
                Bitmap cachedThumb;
                synchronized (modPreviewCache) {
                    cachedThumb = modPreviewCache.get(modThumbKey);
                }
                if (cachedThumb != null && !cachedThumb.isRecycled()) {
                    iv.setImageBitmap(cachedThumb);
                } else {
                    if (fallback != null) iv.setImageBitmap(fallback);
                    iv.setTag(modThumbKey);
                    modThumbExecutor.execute(() -> {
                        try {
                            File pf = mm.getPreviewFile(m);
                            if (pf == null) return;
                            Bitmap decoded = decodeSampledFile(pf, thumbW, thumbH);
                            if (decoded != null) {
                                synchronized (modPreviewCache) {
                                    if (modPreviewCache.size() > 64) modPreviewCache.clear();
                                    modPreviewCache.put(modThumbKey, decoded);
                                }
                                runOnUiThread(() -> {
                                    if (modThumbKey.equals(iv.getTag())) iv.setImageBitmap(decoded);
                                });
                            }
                        } catch (Throwable ignored) {}
                    });
                }
                LinearLayout.LayoutParams ilp = new LinearLayout.LayoutParams(dp(44), dp(32));
                ilp.leftMargin = dp(4);
                ilp.rightMargin = dp(10);
                row.addView(iv, ilp);

                LinearLayout info = new LinearLayout(this);
                info.setOrientation(LinearLayout.VERTICAL);
                TextView nameTv = new TextView(this);
                String ver = !m.version.isEmpty() ? (" v" + m.version) : "";
                String fomodTag = m.hasFomod ? "  [FOMOD]" : "";
                nameTv.setText(m.name + ver + fomodTag);
                nameTv.setTextColor(theme.text);
                nameTv.setTextSize(12.5f);
                nameTv.setSingleLine(true);
                nameTv.setEllipsize(android.text.TextUtils.TruncateAt.END);
                nameTv.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
                info.addView(nameTv);

                TextView descTv = new TextView(this);
                String meta = m.description;
                if (!m.author.isEmpty()) meta = tr("por") + " " + m.author + " — " + meta;
                descTv.setText(meta);
                descTv.setTextColor(theme.muted);
                descTv.setTextSize(10.5f);
                descTv.setMaxLines(1);
                descTv.setEllipsize(android.text.TextUtils.TruncateAt.END);
                info.addView(descTv);
                row.addView(info, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

                if (!modsMultiSelect) {
                    Button upBtn = makeSmallOrderBtn("▲");
                    upBtn.setOnClickListener(v -> {
                        if (idx > 0) {
                            Collections.swap(cachedMods, idx, idx - 1);
                            if (installValid) applyModsDeploymentAsync(tr("Ordem de mods atualizada."));
                            else renderModal();
                        }
                    });
                    Button dnBtn = makeSmallOrderBtn("▼");
                    dnBtn.setOnClickListener(v -> {
                        if (idx + 1 < cachedMods.size()) {
                            Collections.swap(cachedMods, idx, idx + 1);
                            if (installValid) applyModsDeploymentAsync(tr("Ordem de mods atualizada."));
                            else renderModal();
                        }
                    });
                    Button rmBtn = makeSmallOrderBtn("✕");
                    rmBtn.setTextColor(theme.danger);
                    rmBtn.setOnClickListener(v -> confirmUninstallMod(m));

                    LinearLayout.LayoutParams obLp = new LinearLayout.LayoutParams(dp(26), dp(24));
                    obLp.leftMargin = dp(4);
                    row.addView(upBtn, obLp);
                    row.addView(dnBtn, obLp);
                    row.addView(rmBtn, obLp);
                }

                modRows.add(row);
                modMultiChecks.add(mChkRef);

                if (modsMultiSelect) {
                    row.setOnClickListener(v -> {
                        if (multiModIds.contains(m.id)) multiModIds.remove(m.id);
                        else multiModIds.add(m.id);
                        syncModMultiUi.run();
                    });
                }

                modalBodyContainer.addView(row, rlp);
            }

            final TextView emptySearchTv = new TextView(this);
            emptySearchTv.setText(tr("Nenhum mod encontrado para a pesquisa."));
            emptySearchTv.setTextColor(theme.muted);
            emptySearchTv.setTextSize(12.5f);
            emptySearchTv.setGravity(Gravity.CENTER);
            emptySearchTv.setPadding(dp(20), dp(30), dp(20), dp(30));
            emptySearchTv.setVisibility(View.GONE);
            modalBodyContainer.addView(emptySearchTv);

            applyModSearchFilter = () -> {
                String q = modSearchQuery == null ? "" : modSearchQuery.trim().toLowerCase(Locale.ROOT);
                int visibleCount = 0;
                for (int i = 0; i < modRows.size() && i < cachedMods.size(); i++) {
                    ModManager.ModEntry me = cachedMods.get(i);
                    boolean match = q.isEmpty()
                        || (me.name != null && me.name.toLowerCase(Locale.ROOT).contains(q))
                        || (me.archiveName != null && me.archiveName.toLowerCase(Locale.ROOT).contains(q));
                    modRows.get(i).setVisibility(match ? View.VISIBLE : View.GONE);
                    if (match) visibleCount++;
                }
                emptySearchTv.setVisibility((!q.isEmpty() && visibleCount == 0) ? View.VISIBLE : View.GONE);
            };
            if (!modSearchQuery.isEmpty()) applyModSearchFilter.run();
        }

        if (modsMultiSelect) {
            syncModMultiUi.run();
            btnSelectAllMods.setOnClickListener(v -> {
                if (multiModIds.size() == cachedMods.size()) {
                    multiModIds.clear();
                } else {
                    for (ModManager.ModEntry me : cachedMods) multiModIds.add(me.id);
                }
                syncModMultiUi.run();
            });
            btnBatchEnable.setOnClickListener(v -> batchEnableSelectedMods());
            btnBatchDisable.setOnClickListener(v -> batchDisableSelectedMods());
            btnBatchDelete.setOnClickListener(v -> confirmBatchDeleteSelectedMods());
            Button btnExitMulti = theme.makeFooterButton(this, "Cancelar", false);
            btnExitMulti.setOnClickListener(v -> {
                modsMultiSelect = false;
                multiModIds.clear();
                renderModal();
            });
            activeFooterApplyBtn = btnBatchEnable;
            activeFooterResetBtn = btnBatchDisable;
            activeShortcutL3Btn = btnSelectAllMods;
            activeShortcutR3Btn = btnBatchDelete;
            activeFooterBackBtn = btnExitMulti;
            addFooterButtons(btnSelectAllMods, btnBatchEnable, btnBatchDisable, btnBatchDelete, btnExitMulti);
        } else {
            /* Footer: [Lista de Mods]  <spacer>  [Instalar] [Voltar] */
            Button btnModList = theme.makeFooterButton(this, "Lista de Mods", false);
            theme.styleActionButton(this, btnModList, false, !installValid, false);
            btnModList.setOnClickListener(v -> showModListMenuDialog());

            Button btnInstall = theme.makeFooterButton(this, "Instalar", true);
            theme.styleActionButton(this, btnInstall, true, !installValid, false);
            btnInstall.setOnClickListener(v -> pickModArchive());

            Button btnBack = theme.makeFooterButton(this, "Voltar", false);
            btnBack.setOnClickListener(v -> closeModal());
            activeFooterResetBtn = btnModList;
            activeFooterApplyBtn = btnInstall;
            activeFooterBackBtn = btnBack;

            addFooterButtonsWithLeft(btnModList, btnInstall, btnBack);
        }
    }

    private void batchEnableSelectedMods() {
        if (multiModIds.isEmpty()) return;
        int enabledCount = 0;
        for (ModManager.ModEntry m : cachedMods) {
            if (multiModIds.contains(m.id) && !m.enabled) {
                m.enabled = true;
                enabledCount++;
                if (!m.plugins.isEmpty()) {
                    for (String pl : m.plugins) {
                        pendingReenabledPlugins.add(pl);
                        for (ModManager.PluginEntry pe : cachedPlugins) {
                            if (pe.filename.equalsIgnoreCase(pl)) {
                                pe.active = true;
                            }
                        }
                    }
                }
            }
        }
        modsMultiSelect = false;
        multiModIds.clear();
        if (enabledCount == 0) {
            renderModal();
            Toast.makeText(this, tr("Os mods selecionados já estavam ativados."), Toast.LENGTH_SHORT).show();
            return;
        }
        applyModsDeploymentAsync();
    }

    private void batchDisableSelectedMods() {
        if (multiModIds.isEmpty()) return;
        int disabledCount = 0;
        for (ModManager.ModEntry m : cachedMods) {
            if (multiModIds.contains(m.id) && m.enabled) {
                m.enabled = false;
                disabledCount++;
            }
        }
        modsMultiSelect = false;
        multiModIds.clear();
        if (disabledCount == 0) {
            renderModal();
            Toast.makeText(this, tr("Os mods selecionados já estavam desativados."), Toast.LENGTH_SHORT).show();
            return;
        }
        applyModsDeploymentAsync();
    }

    private void confirmBatchDeleteSelectedMods() {
        if (multiModIds.isEmpty()) return;
        final Set<String> toDelete = new HashSet<>(multiModIds);
        int cnt = toDelete.size();
        new AlertDialog.Builder(this)
            .setTitle(tr("Excluir Mods Selecionados"))
            .setMessage(tr("Remover permanentemente ") + cnt + tr(" mod(s) selecionado(s) e restaurar eventuais arquivos vanilla?"))
            .setPositiveButton(tr("Excluir"), (d, w) -> {
                final LauncherProgressModal pd = new LauncherProgressModal(
                    tr("Desinstalar Mod"), tr("Removendo ") + cnt + tr(" mod(s)..."));
                new Thread(() -> {
                    try {
                        int removed = new ModManager(gameRoot).uninstallMods(toDelete);
                        runOnUiThread(() -> {
                            pd.dismiss();
                            modsMultiSelect = false;
                            multiModIds.clear();
                            rescanModsAndPlugins();
                            renderModal();
                            Toast.makeText(this, removed + " " + tr("mod(s) removido(s)."), Toast.LENGTH_SHORT).show();
                        });
                    } catch (final Exception e) {
                        runOnUiThread(() -> {
                            pd.dismiss();
                            Toast.makeText(this, tr("Erro ao remover: ") + e.getMessage(), Toast.LENGTH_LONG).show();
                        });
                    }
                }).start();
            })
            .setNegativeButton(tr("Cancelar"), null)
            .show();
    }

    private void renderPluginsTabBody() {
        if (cachedPlugins.isEmpty()) {
            TextView tv = new TextView(this);
            tv.setText(tr("Nenhum plugin (.esm/.esp) encontrado na pasta Data/."));
            tv.setTextColor(theme.muted);
            tv.setGravity(Gravity.CENTER);
            tv.setPadding(dp(20), dp(40), dp(20), dp(40));
            modalBodyContainer.addView(tv);
        } else {
            for (int i = 0; i < cachedPlugins.size(); i++) {
                final int idx = i;
                final ModManager.PluginEntry p = cachedPlugins.get(i);

                LinearLayout row = new LinearLayout(this);
                row.setOrientation(LinearLayout.HORIZONTAL);
                row.setGravity(Gravity.CENTER_VERTICAL);
                row.setBackground(theme.rowCardBg(this, p.active));
                row.setPadding(dp(10), dp(4), dp(10), dp(4));
                LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                rlp.bottomMargin = dp(4);

                CheckBox chk = new CheckBox(this);
                theme.styleCheckBox(chk);
                chk.setChecked(p.active);
                chk.setEnabled(!p.locked);
                chk.setOnCheckedChangeListener((b, c) -> {
                    if (!p.locked) {
                        p.active = c;
                        persistPluginsNow();
                        renderModal();
                    }
                });
                row.addView(chk);

                LinearLayout nameCol = new LinearLayout(this);
                nameCol.setOrientation(LinearLayout.VERTICAL);
                nameCol.setPadding(dp(8), 0, dp(8), 0);
                TextView fnTv = new TextView(this);
                fnTv.setText(p.filename + (p.isMaster ? tr("  [MASTER]") : ""));
                fnTv.setTextColor(p.locked ? theme.frost : theme.text);
                fnTv.setTextSize(13f);
                fnTv.setTypeface(Typeface.SANS_SERIF, p.isMaster ? Typeface.BOLD : Typeface.NORMAL);
                nameCol.addView(fnTv);
                if (!p.ownerMod.isEmpty()) {
                    TextView ownTv = new TextView(this);
                    ownTv.setText(tr("Mod: ") + p.ownerMod);
                    ownTv.setTextColor(theme.muted);
                    ownTv.setTextSize(10.5f);
                    nameCol.addView(ownTv);
                }
                row.addView(nameCol, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

                TextView ordTv = new TextView(this);
                ordTv.setText("#" + i);
                ordTv.setTextColor(theme.muted);
                ordTv.setTextSize(12f);
                ordTv.setPadding(dp(8), 0, dp(10), 0);
                row.addView(ordTv);

                Button upBtn = makeSmallOrderBtn("▲");
                upBtn.setEnabled(!p.locked && canMovePlugin(idx, -1));
                upBtn.setAlpha(upBtn.isEnabled() ? 1f : 0.35f);
                upBtn.setOnClickListener(v -> movePlugin(idx, -1));

                Button dnBtn = makeSmallOrderBtn("▼");
                dnBtn.setEnabled(!p.locked && canMovePlugin(idx, 1));
                dnBtn.setAlpha(dnBtn.isEnabled() ? 1f : 0.35f);
                dnBtn.setOnClickListener(v -> movePlugin(idx, 1));

                LinearLayout.LayoutParams obLp = new LinearLayout.LayoutParams(dp(30), dp(26));
                obLp.leftMargin = dp(4);
                row.addView(upBtn, obLp);
                row.addView(dnBtn, obLp);

                modalBodyContainer.addView(row, rlp);
            }
        }

        /* Footer: [Lista de Mods]  <spacer>  [Voltar] (plugin toggle & reorder persist automatically) */
        Button btnModList = theme.makeFooterButton(this, "Lista de Mods", false);
        theme.styleActionButton(this, btnModList, false, !installValid, false);
        btnModList.setOnClickListener(v -> showModListMenuDialog());

        Button btnBack = theme.makeFooterButton(this, "Voltar", false);
        btnBack.setOnClickListener(v -> closeModal());
        activeFooterApplyBtn = btnModList;
        activeFooterBackBtn = btnBack;

        addFooterButtonsWithLeft(btnModList, btnBack);
    }

    /* =========================================================================
     * Gerador Nativo de Animações (Epimetheus / Pandora LE + skyrecom_hkxc)
     * ========================================================================= */

    private void triggerBehaviorScanAsync() {
        if (!installValid || gameRoot.isEmpty() || behaviorScanLoading) return;
        behaviorScanLoading = true;
        final String rootSnap = gameRoot;
        launcherIoExecutor.execute(() -> {
            final BehaviorEngineManager.ScanResult sr = BehaviorEngineManager.scan(MainActivity.this, rootSnap);
            runOnUiThread(() -> {
                behaviorScanLoading = false;
                cachedBehaviorScan = sr;
                if (sr != null && sr.ok) {
                    cachedAnimPending = sr.needsGeneration;
                    Set<String> presentKeys = new HashSet<>();
                    for (BehaviorEngineManager.BehaviorPatch bp : sr.patches) {
                        String key = bp.code.toLowerCase(Locale.ROOT);
                        presentKeys.add(key);
                        if (!behaviorPatchSelection.containsKey(key)) {
                            behaviorPatchSelection.put(key, bp.enabled);
                        } else if (bp.isPandora) {
                            behaviorPatchSelection.put(key, true);
                        }
                    }
                    /* Drop stale keys from uninstalled mods so reinstalling re-enables them cleanly */
                    behaviorPatchSelection.keySet().retainAll(presentKeys);
                }
                if ("mods".equals(currentModal) && "animations".equals(activeModsTab)) {
                    renderModal();
                }
            });
        });
    }

    private void startBehaviorGenerationAsync() {
        if (!installValid || gameRoot.isEmpty()) {
            Toast.makeText(this, tr("Configure primeiro uma pasta válida do Skyrim LE."), Toast.LENGTH_SHORT).show();
            return;
        }
        if (behaviorGenRunning) return;
        if (!BehaviorEngineManager.isEngineAvailable(this)) {
            Toast.makeText(this, tr("Motor nativo de animações indisponível neste APK."), Toast.LENGTH_LONG).show();
            return;
        }

        final List<String> enabledCodes = new ArrayList<>();
        final List<String> disabledCodes = new ArrayList<>();
        boolean hasPandora = false;
        if (cachedBehaviorScan != null && cachedBehaviorScan.ok) {
            for (BehaviorEngineManager.BehaviorPatch bp : cachedBehaviorScan.patches) {
                Boolean sel = behaviorPatchSelection.get(bp.code.toLowerCase(Locale.ROOT));
                boolean active = bp.isPandora || (sel != null ? sel : bp.enabled);
                if (active) {
                    enabledCodes.add(bp.code);
                    if (bp.isPandora || "pandora".equalsIgnoreCase(bp.code)) hasPandora = true;
                } else if (!bp.isCore) {
                    disabledCodes.add(bp.code);
                }
            }
        }
        if (!hasPandora) enabledCodes.add("pandora");

        behaviorGenRunning = true;
        behaviorGenPercent = 2;
        behaviorGenStatus = tr("Iniciando motor nativo Epimetheus LE...");
        behaviorGenLastError = "";
        behaviorGenLogs.clear();
        behaviorGenLogs.add("[INFO] Iniciando compilação nativa ARM64 (Skyrim LE 32-bit)...");
        renderModal();

        final String rootSnap = gameRoot;
        new Thread(() -> {
            final BehaviorEngineManager.RunResult rr = BehaviorEngineManager.generate(
                MainActivity.this,
                rootSnap,
                enabledCodes,
                disabledCodes,
                new BehaviorEngineManager.RunCallback() {
                    @Override
                    public void onProgress(final int percent, final String statusText) {
                        runOnUiThread(() -> {
                            behaviorGenPercent = percent;
                            behaviorGenStatus = statusText;
                            if (behaviorProgressBarRef != null) behaviorProgressBarRef.setProgress(percent);
                            if (behaviorProgressLabelRef != null) {
                                behaviorProgressLabelRef.setText(percent + "% — " + statusText);
                            }
                        });
                    }

                    @Override
                    public void onLogLine(final String level, final String line) {
                        runOnUiThread(() -> {
                            String entry = "[" + level + "] " + line;
                            behaviorGenLogs.add(entry);
                            if (behaviorGenLogs.size() > 140) behaviorGenLogs.remove(0);
                            if (behaviorConsoleLogRef != null) {
                                StringBuilder sb = new StringBuilder();
                                for (String s : behaviorGenLogs) sb.append(s).append('\n');
                                behaviorConsoleLogRef.setText(sb.toString());
                                if (behaviorConsoleScrollRef != null) {
                                    behaviorConsoleScrollRef.post(() -> behaviorConsoleScrollRef.fullScroll(View.FOCUS_DOWN));
                                }
                            }
                        });
                    }
                }
            );

            runOnUiThread(() -> {
                behaviorGenRunning = false;
                if (rr.ok) {
                    behaviorGenPercent = 100;
                    behaviorGenStatus = tr("Animações geradas com sucesso!") + " (" + rr.hkxCount + " .hkx LE)";
                    behaviorGenLastError = "";
                    rescanModsAndPlugins();
                    cachedAnimPending = false;
                    triggerBehaviorScanAsync();
                    Toast.makeText(MainActivity.this,
                        tr("Animações compiladas! ") + rr.hkxCount + tr(" arquivos .hkx LE instalados."),
                        Toast.LENGTH_LONG).show();
                } else {
                    behaviorGenLastError = rr.error != null ? rr.error : tr("Erro desconhecido.");
                    behaviorGenLogs.add("[ERRO] " + behaviorGenLastError);
                    Toast.makeText(MainActivity.this,
                        tr("Falha ao gerar animações: ") + behaviorGenLastError,
                        Toast.LENGTH_LONG).show();
                }
                if ("mods".equals(currentModal)) renderModal();
            });
        }, "SKYRECOM-BehaviorGen").start();
    }

    private void renderAnimationsTabBody() {
        behaviorProgressBarRef = null;
        behaviorProgressLabelRef = null;
        behaviorConsoleLogRef = null;
        behaviorConsoleScrollRef = null;

        if (!installValid) {
            TextView tv = new TextView(this);
            tv.setText(tr("Configure primeiro uma pasta válida do Skyrim LE para gerenciar animações (Nemesis / FNIS / Pandora)."));
            tv.setTextColor(theme.muted);
            tv.setTextSize(13f);
            tv.setPadding(dp(4), dp(14), dp(4), dp(14));
            modalBodyContainer.addView(tv);
            Button btnBack = theme.makeFooterButton(this, "Voltar", false);
            btnBack.setOnClickListener(v -> closeModal());
            activeFooterBackBtn = btnBack;
            addFooterButtons(btnBack);
            return;
        }

        final BehaviorEngineManager.ScanResult sr = cachedBehaviorScan;
        final boolean engineOk = BehaviorEngineManager.isEngineAvailable(this);

        /* 1. Top Status & Primary Action Banner */
        LinearLayout banner = new LinearLayout(this);
        banner.setOrientation(LinearLayout.HORIZONTAL);
        banner.setGravity(Gravity.CENTER_VERTICAL);
        banner.setPadding(dp(12), dp(10), dp(12), dp(10));
        GradientDrawable bannerBg = new GradientDrawable();
        bannerBg.setCornerRadius(dp(6));
        int accentCol;
        String statusTitle;
        String statusSub;
        if (!engineOk) {
            accentCol = 0xFFEF4444;
            bannerBg.setColor(0x22DC2626);
            statusTitle = tr("Motor nativo indisponível");
            statusSub = tr("Os binários ARM64 do Epimetheus não foram encontrados neste APK.");
        } else if (behaviorGenRunning) {
            accentCol = theme.frost;
            bannerBg.setColor(0x2238BDF8);
            statusTitle = tr("Compilando Animações LE 32-bit...");
            statusSub = behaviorGenStatus;
        } else if (!behaviorGenLastError.isEmpty()) {
            accentCol = 0xFFEF4444;
            bannerBg.setColor(0x22DC2626);
            statusTitle = tr("Última geração falhou");
            statusSub = behaviorGenLastError;
        } else if (sr != null && sr.ok && sr.needsGeneration) {
            accentCol = 0xFFF59E0B;
            bannerBg.setColor(0x22F59E0B);
            statusTitle = tr("Atualização de animações pendente");
            statusSub = tr("Mods de animação foram alterados. Toque em Gerar Animações para compilar os behaviors LE.");
        } else if (sr != null && sr.ok && sr.outputModInstalled && sr.lastState.generatedAtMs > 0L) {
            accentCol = 0xFF22C55E;
            bannerBg.setColor(0x2216A34A);
            statusTitle = tr("Animações atualizadas e ativas");
            statusSub = sr.lastState.hkxCount + tr(" arquivos .hkx LE compilados • ")
                + String.format(Locale.US, "%.1fs", sr.lastState.durationMs / 1000.0)
                + tr(" • Epimetheus Output ativo no final da lista");
        } else {
            accentCol = theme.frost;
            bannerBg.setColor(theme.panelBg);
            statusTitle = tr("Gerador Nativo (Nemesis + FNIS + Pandora)");
            statusSub = tr("Compila comportamentos 100% no celular em formato Skyrim LE 32-bit.");
        }
        bannerBg.setStroke(dp(1.2f), accentCol);
        banner.setBackground(bannerBg);

        LinearLayout bannerTextCol = new LinearLayout(this);
        bannerTextCol.setOrientation(LinearLayout.VERTICAL);
        TextView btTitle = new TextView(this);
        btTitle.setText(statusTitle);
        btTitle.setTextColor(theme.text);
        btTitle.setTextSize(13.5f);
        btTitle.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        bannerTextCol.addView(btTitle);

        TextView btSub = new TextView(this);
        btSub.setText(statusSub);
        btSub.setTextColor(theme.muted);
        btSub.setTextSize(11f);
        if (behaviorGenLastError.isEmpty()) {
            btSub.setMaxLines(3);
            btSub.setEllipsize(android.text.TextUtils.TruncateAt.END);
        }
        LinearLayout.LayoutParams bsLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        bsLp.topMargin = dp(2);
        bannerTextCol.addView(btSub, bsLp);
        banner.addView(bannerTextCol, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        Button btnGenTop = theme.makeActionButton(
            this,
            behaviorGenRunning ? tr("Gerando...") : tr("⚡ Gerar Animações"),
            true,
            !engineOk || behaviorGenRunning
        );
        btnGenTop.setMinHeight(dp(34));
        btnGenTop.setMinimumHeight(dp(34));
        btnGenTop.setTextSize(11.5f);
        btnGenTop.setPadding(dp(12), dp(4), dp(12), dp(4));
        btnGenTop.setOnClickListener(v -> startBehaviorGenerationAsync());
        LinearLayout.LayoutParams bgLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        bgLp.leftMargin = dp(10);
        banner.addView(btnGenTop, bgLp);

        LinearLayout.LayoutParams banLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        banLp.bottomMargin = dp(8);
        modalBodyContainer.addView(banner, banLp);

        /* 2. Progress & Live Console Box (shown during run or when log lines exist) */
        if (behaviorGenRunning || !behaviorGenLogs.isEmpty()) {
            LinearLayout consoleCard = new LinearLayout(this);
            consoleCard.setOrientation(LinearLayout.VERTICAL);
            consoleCard.setPadding(dp(10), dp(8), dp(10), dp(8));
            GradientDrawable cbg = new GradientDrawable();
            cbg.setColor(0xFF0A0F17);
            cbg.setStroke(dp(1), theme.rowBorder);
            cbg.setCornerRadius(dp(6));
            consoleCard.setBackground(cbg);

            TextView progLbl = new TextView(this);
            progLbl.setText(behaviorGenPercent + "% — " + behaviorGenStatus);
            progLbl.setTextColor(theme.frost);
            progLbl.setTextSize(11f);
            progLbl.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
            consoleCard.addView(progLbl);
            behaviorProgressLabelRef = progLbl;

            ProgressBar pbar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
            pbar.setMax(100);
            pbar.setProgress(behaviorGenPercent);
            LinearLayout.LayoutParams pbLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(6));
            pbLp.topMargin = dp(4);
            pbLp.bottomMargin = dp(6);
            consoleCard.addView(pbar, pbLp);
            behaviorProgressBarRef = pbar;

            ScrollView logScroll = new ScrollView(this);
            TextView logTv = new TextView(this);
            StringBuilder sb = new StringBuilder();
            for (String s : behaviorGenLogs) sb.append(s).append('\n');
            logTv.setText(sb.toString());
            logTv.setTextColor(0xFFCBD5E1);
            logTv.setTextSize(10f);
            logTv.setTypeface(Typeface.MONOSPACE);
            logScroll.addView(logTv);
            consoleCard.addView(logScroll, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, behaviorGenRunning ? dp(110) : dp(86)));
            behaviorConsoleLogRef = logTv;
            behaviorConsoleScrollRef = logScroll;
            logScroll.post(() -> logScroll.fullScroll(View.FOCUS_DOWN));

            LinearLayout.LayoutParams ccLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            ccLp.bottomMargin = dp(8);
            modalBodyContainer.addView(consoleCard, ccLp);
        }

        /* 2b. Non-blocking hint when FNIS AA / OAR animations exist but Themis (OAR LE) is not installed */
        if (!behaviorGenRunning && BehaviorEngineManager.needsThemisOarHint(gameRoot)) {
            TextView hintTv = new TextView(this);
            hintTv.setText(tr("Dica: animações OAR / FNIS AA (como estilos de arma do XPMSE ou MCO) precisam do plugin SKSE Themis (OAR para LE) ativo para trocar animações em jogo."));
            hintTv.setTextColor(0xFFFDE68A);
            hintTv.setTextSize(11f);
            hintTv.setPadding(dp(10), dp(7), dp(10), dp(7));
            GradientDrawable hBg = new GradientDrawable();
            hBg.setColor(0x22F59E0B);
            hBg.setStroke(dp(1), 0x88F59E0B);
            hBg.setCornerRadius(dp(6));
            hintTv.setBackground(hBg);
            LinearLayout.LayoutParams hLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            hLp.bottomMargin = dp(8);
            modalBodyContainer.addView(hintTv, hLp);
        }

        /* 3. Scanning indicator or error */
        if (behaviorScanLoading && sr == null) {
            TextView loadTv = new TextView(this);
            loadTv.setText(tr("Escaneando patches Nemesis, Pandora e listas FNIS em Data/..."));
            loadTv.setTextColor(theme.muted);
            loadTv.setTextSize(12f);
            loadTv.setPadding(dp(4), dp(10), dp(4), dp(10));
            modalBodyContainer.addView(loadTv);
        } else if (sr != null && !sr.ok) {
            TextView errTv = new TextView(this);
            errTv.setText(tr("Erro ao escanear: ") + sr.error);
            errTv.setTextColor(0xFFFCA5A5);
            errTv.setTextSize(12f);
            errTv.setPadding(dp(4), dp(8), dp(4), dp(8));
            modalBodyContainer.addView(errTv);
        } else if (sr != null && sr.ok) {
            List<BehaviorEngineManager.BehaviorPatch> userPatches = new ArrayList<>();
            List<BehaviorEngineManager.BehaviorPatch> corePatches = new ArrayList<>();
            for (BehaviorEngineManager.BehaviorPatch bp : sr.patches) {
                if (bp.isPandora) continue; /* Always active internally; hidden from UI to avoid clutter */
                if (bp.isCore) corePatches.add(bp);
                else userPatches.add(bp);
            }

            /* User-installed Nemesis / Pandora patches */
            TextView hdrUser = new TextView(this);
            hdrUser.setText(tr("PATCHES INSTALADOS (NEMESIS / PANDORA)") + " (" + userPatches.size() + ")");
            hdrUser.setTextColor(theme.frost);
            hdrUser.setTextSize(11f);
            hdrUser.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
            hdrUser.setPadding(dp(2), dp(2), dp(2), dp(5));
            modalBodyContainer.addView(hdrUser);

            if (userPatches.isEmpty() && sr.fnisLists.isEmpty()) {
                LinearLayout tipCard = new LinearLayout(this);
                tipCard.setOrientation(LinearLayout.VERTICAL);
                tipCard.setBackground(theme.rowCardBg(this, false));
                tipCard.setPadding(dp(12), dp(10), dp(12), dp(10));
                TextView tipTv = new TextView(this);
                tipTv.setText(tr("Nenhum mod de animação (Nemesis/FNIS/Pandora) detectado em Data/ ainda.\nInstale mods como MCO, TK Dodge, FNIS Spells ou Rhea normalmente pela aba Mods — eles aparecerão aqui automaticamente."));
                tipTv.setTextColor(theme.muted);
                tipTv.setTextSize(11.5f);
                tipCard.addView(tipTv);
                LinearLayout.LayoutParams tlp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                tlp.bottomMargin = dp(8);
                modalBodyContainer.addView(tipCard, tlp);
            } else {
                for (BehaviorEngineManager.BehaviorPatch bp : userPatches) {
                    modalBodyContainer.addView(makeBehaviorPatchRow(bp));
                }
            }

            /* Detected FNIS animation lists (handled automatically) */
            if (!sr.fnisLists.isEmpty()) {
                TextView hdrFnis = new TextView(this);
                hdrFnis.setText(tr("LISTAS FNIS DETECTADAS (AUTOMÁTICO)") + " (" + sr.fnisLists.size() + ")");
                hdrFnis.setTextColor(0xFF4ADE80);
                hdrFnis.setTextSize(11f);
                hdrFnis.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
                hdrFnis.setPadding(dp(2), dp(6), dp(2), dp(5));
                modalBodyContainer.addView(hdrFnis);

                for (BehaviorEngineManager.FnisAnimList fl : sr.fnisLists) {
                    LinearLayout fRow = new LinearLayout(this);
                    fRow.setOrientation(LinearLayout.HORIZONTAL);
                    fRow.setGravity(Gravity.CENTER_VERTICAL);
                    if (fl.pending) {
                        GradientDrawable pBg = new GradientDrawable();
                        pBg.setColor(0x1CF59E0B);
                        pBg.setStroke(dp(1.2f), 0xFFF59E0B);
                        pBg.setCornerRadius(dp(6));
                        fRow.setBackground(pBg);
                    } else {
                        fRow.setBackground(theme.rowCardBg(this, false));
                    }
                    fRow.setPadding(dp(10), dp(7), dp(10), dp(7));

                    LinearLayout col = new LinearLayout(this);
                    col.setOrientation(LinearLayout.VERTICAL);
                    TextView nTv = new TextView(this);
                    nTv.setText(fl.name);
                    nTv.setTextColor(fl.pending ? 0xFFFDE68A : theme.text);
                    nTv.setTextSize(12.5f);
                    nTv.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
                    col.addView(nTv);

                    TextView pTv = new TextView(this);
                    pTv.setText(fl.pending
                        ? tr("Novo / alterado • Pendente de geração")
                        : ("Actor: " + fl.actor + "  •  " + fl.path));
                    pTv.setTextColor(fl.pending ? 0xFFFBBF24 : theme.muted);
                    pTv.setTextSize(10f);
                    pTv.setSingleLine(true);
                    pTv.setEllipsize(android.text.TextUtils.TruncateAt.MIDDLE);
                    col.addView(pTv);
                    fRow.addView(col, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

                    if (fl.pending) {
                        TextView pendBadge = makeStatusBadge(tr("● PENDENTE"), 0x33F59E0B, 0xFFF59E0B, 0xFFFCD34D);
                        pendBadge.setTextSize(9.5f);
                        pendBadge.setPadding(dp(6), dp(2), dp(6), dp(2));
                        LinearLayout.LayoutParams pbLp = new LinearLayout.LayoutParams(
                            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                        pbLp.rightMargin = dp(5);
                        fRow.addView(pendBadge, pbLp);
                    }

                    TextView badge = makeStatusBadge("FNIS AUTO", 0x3316A34A, 0xFF22C55E, 0xFF4ADE80);
                    badge.setTextSize(9.5f);
                    badge.setPadding(dp(6), dp(2), dp(6), dp(2));
                    fRow.addView(badge);

                    LinearLayout.LayoutParams frLp = new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                    frLp.bottomMargin = dp(5);
                    modalBodyContainer.addView(fRow, frLp);
                }
            }

            /* Optional engine compatibility patches */
            if (!corePatches.isEmpty()) {
                TextView hdrCore = new TextView(this);
                hdrCore.setText(tr("PATCHES OPCIONAIS DO MOTOR") + " (" + corePatches.size() + ")");
                hdrCore.setTextColor(theme.muted);
                hdrCore.setTextSize(10.5f);
                hdrCore.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
                hdrCore.setPadding(dp(2), dp(8), dp(2), dp(5));
                modalBodyContainer.addView(hdrCore);

                for (BehaviorEngineManager.BehaviorPatch bp : corePatches) {
                    modalBodyContainer.addView(makeBehaviorPatchRow(bp));
                }
            }
        }

        /* Footer: [Re-escanear] <spacer> [Voltar] (single primary Generate CTA stays in the top banner) */
        Button btnRescan = theme.makeFooterButton(this, "Re-escanear", false);
        btnRescan.setEnabled(!behaviorScanLoading && !behaviorGenRunning);
        btnRescan.setOnClickListener(v -> {
            cachedBehaviorScan = null;
            triggerBehaviorScanAsync();
            renderModal();
        });

        Button btnBack = theme.makeFooterButton(this, "Voltar", false);
        btnBack.setOnClickListener(v -> closeModal());

        activeFooterApplyBtn = btnGenTop;
        activeFooterBackBtn = btnBack;
        addFooterButtonsWithLeft(btnRescan, btnBack);
    }

    private View makeBehaviorPatchRow(final BehaviorEngineManager.BehaviorPatch bp) {
        final String key = bp.code.toLowerCase(Locale.ROOT);
        Boolean sel = behaviorPatchSelection.get(key);
        final boolean checked = bp.isPandora || (sel != null ? sel : bp.enabled);

        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        if (bp.pending) {
            GradientDrawable pBg = new GradientDrawable();
            pBg.setColor(0x1CF59E0B);
            pBg.setStroke(dp(1.2f), 0xFFF59E0B);
            pBg.setCornerRadius(dp(6));
            row.setBackground(pBg);
        } else {
            row.setBackground(theme.rowCardBg(this, false));
        }
        row.setPadding(dp(10), dp(8), dp(10), dp(8));

        CheckBox cb = new CheckBox(this);
        cb.setChecked(checked);
        cb.setEnabled(!bp.isPandora && !behaviorGenRunning);
        cb.setFocusable(false);
        cb.setOnCheckedChangeListener((buttonView, isChecked) -> behaviorPatchSelection.put(key, isChecked));
        row.addView(cb);

        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        TextView nameTv = new TextView(this);
        nameTv.setText(bp.name);
        nameTv.setTextColor(bp.pending ? 0xFFFDE68A : theme.text);
        nameTv.setTextSize(12.5f);
        nameTv.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        col.addView(nameTv);

        String meta;
        if ("tkuc".equalsIgnoreCase(bp.code)) {
            meta = tr("Opcional • Para TK Dodge, Ultimate Combat ou Coeus");
        } else if (bp.isCore) {
            meta = tr("Opcional • Patch de compatibilidade do motor");
        } else {
            meta = bp.pending
                ? tr("Novo / alterado • Pendente de geração")
                : tr("Pronto • Compilado na última geração");
        }
        TextView metaTv = new TextView(this);
        metaTv.setText(meta);
        metaTv.setTextColor(bp.pending ? 0xFFFBBF24 : theme.muted);
        metaTv.setTextSize(10.5f);
        col.addView(metaTv);

        LinearLayout.LayoutParams cLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        cLp.leftMargin = dp(6);
        row.addView(col, cLp);

        if (bp.pending) {
            TextView pendBadge = makeStatusBadge(tr("● PENDENTE"), 0x33F59E0B, 0xFFF59E0B, 0xFFFCD34D);
            pendBadge.setTextSize(9.5f);
            pendBadge.setPadding(dp(6), dp(2), dp(6), dp(2));
            LinearLayout.LayoutParams pbLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            pbLp.rightMargin = dp(5);
            row.addView(pendBadge, pbLp);
        }

        TextView fmtBadge = "Pandora".equalsIgnoreCase(bp.format)
            ? makeStatusBadge("PANDORA", 0x3338BDF8, 0xFF38BDF8, 0xFF7DD3FC)
            : makeStatusBadge("NEMESIS", 0x33A855F7, 0xFFA855F7, 0xFFD8B4FE);
        fmtBadge.setTextSize(9.5f);
        fmtBadge.setPadding(dp(6), dp(2), dp(6), dp(2));
        row.addView(fmtBadge);

        row.setOnClickListener(v -> {
            if (!bp.isPandora && !behaviorGenRunning) {
                cb.setChecked(!cb.isChecked());
            }
        });

        LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rlp.bottomMargin = dp(5);
        row.setLayoutParams(rlp);
        return row;
    }

    private void showModListMenuDialog() {
        if (!installValid) {
            Toast.makeText(this, tr("Configure primeiro uma pasta válida do Skyrim LE."), Toast.LENGTH_SHORT).show();
            return;
        }
        int activeCount = 0;
        for (ModManager.ModEntry m : cachedMods) {
            if (m != null && m.enabled) activeCount++;
        }
        final int activeModsCount = activeCount;

        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(16), dp(14), dp(16), dp(14));
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(theme.panelBg);
        bg.setStroke(dp(1.2f), theme.frost);
        bg.setCornerRadius(dp(6));
        box.setBackground(bg);

        TextView titleTv = new TextView(this);
        titleTv.setText(tr("LISTA DE MODS"));
        titleTv.setTextColor(theme.frost);
        titleTv.setTextSize(14f);
        titleTv.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        box.addView(titleTv);

        final AlertDialog dlg = new AlertDialog.Builder(this).setView(box).create();
        if (dlg.getWindow() != null) {
            dlg.getWindow().setBackgroundDrawableResource(android.R.color.transparent);
        }

        /* Export Card */
        LinearLayout expCard = new LinearLayout(this);
        expCard.setOrientation(LinearLayout.VERTICAL);
        expCard.setBackground(theme.rowCardBg(this, false));
        expCard.setPadding(dp(12), dp(10), dp(12), dp(10));
        LinearLayout.LayoutParams ecLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        ecLp.topMargin = dp(10);

        LinearLayout expTop = new LinearLayout(this);
        expTop.setOrientation(LinearLayout.HORIZONTAL);
        expTop.setGravity(Gravity.CENTER_VERTICAL);
        TextView expTitle = new TextView(this);
        expTitle.setText(tr("Exportar Lista de Mods") + " (" + activeModsCount + ")");
        expTitle.setTextColor(theme.text);
        expTitle.setTextSize(13f);
        expTitle.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        expTop.addView(expTitle, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        Button btnExp = theme.makeActionButton(this, "Exportar", true, activeModsCount == 0);
        btnExp.setMinHeight(dp(28));
        btnExp.setMinimumHeight(dp(28));
        btnExp.setTextSize(11f);
        btnExp.setPadding(dp(12), dp(3), dp(12), dp(3));
        btnExp.setOnClickListener(v -> {
            if (activeModsCount == 0) {
                Toast.makeText(this, tr("Nenhum mod ativo para exportar."), Toast.LENGTH_SHORT).show();
                return;
            }
            dlg.dismiss();
            startExportModListPicker();
        });
        expTop.addView(btnExp);
        expCard.addView(expTop);

        TextView expDesc = new TextView(this);
        expDesc.setText(tr("Compacta apenas os mods atualmente ativos e a ordem atual dos plugins em um único arquivo .zip (sem arquivos originais do jogo) para backup ou compartilhamento."));
        expDesc.setTextColor(theme.muted);
        expDesc.setTextSize(11f);
        LinearLayout.LayoutParams edLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        edLp.topMargin = dp(5);
        expCard.addView(expDesc, edLp);
        box.addView(expCard, ecLp);

        /* Import Card */
        LinearLayout impCard = new LinearLayout(this);
        impCard.setOrientation(LinearLayout.VERTICAL);
        impCard.setBackground(theme.rowCardBg(this, false));
        impCard.setPadding(dp(12), dp(10), dp(12), dp(10));
        LinearLayout.LayoutParams icLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        icLp.topMargin = dp(8);

        LinearLayout impTop = new LinearLayout(this);
        impTop.setOrientation(LinearLayout.HORIZONTAL);
        impTop.setGravity(Gravity.CENTER_VERTICAL);
        TextView impTitle = new TextView(this);
        impTitle.setText(tr("Importar Lista de Mods"));
        impTitle.setTextColor(theme.text);
        impTitle.setTextSize(13f);
        impTitle.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        impTop.addView(impTitle, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        Button btnImp = theme.makeActionButton(this, "Importar", false, false);
        btnImp.setMinHeight(dp(28));
        btnImp.setMinimumHeight(dp(28));
        btnImp.setTextSize(11f);
        btnImp.setPadding(dp(12), dp(3), dp(12), dp(3));
        btnImp.setOnClickListener(v -> {
            dlg.dismiss();
            startImportModListPicker();
        });
        impTop.addView(btnImp);
        impCard.addView(impTop);

        TextView impDesc = new TextView(this);
        impDesc.setText(tr("Carrega um arquivo .zip de Lista de Mods e mescla com seus mods atuais sem quebrar a ordem dos plugins, perguntando antes de substituir arquivos em conflito."));
        impDesc.setTextColor(theme.muted);
        impDesc.setTextSize(11f);
        LinearLayout.LayoutParams idLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        idLp.topMargin = dp(5);
        impCard.addView(impDesc, idLp);
        box.addView(impCard, icLp);

        /* Close footer */
        LinearLayout foot = new LinearLayout(this);
        foot.setOrientation(LinearLayout.HORIZONTAL);
        foot.setGravity(Gravity.END);
        Button btnClose = theme.makeFooterButton(this, "Fechar", false);
        btnClose.setOnClickListener(v -> dlg.dismiss());
        foot.addView(btnClose);
        LinearLayout.LayoutParams fLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        fLp.topMargin = dp(10);
        box.addView(foot, fLp);

        dlg.show();
    }

    private void startExportModListPicker() {
        String stamp = new SimpleDateFormat("yyyy-MM-dd", Locale.US).format(new Date());
        Intent intent = new Intent(Intent.ACTION_CREATE_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("application/zip");
        intent.putExtra(Intent.EXTRA_TITLE, "SKYRECOM_ModList_" + stamp + ".zip");
        startActivityForResult(intent, REQ_EXPORT_MODLIST);
    }

    private void startImportModListPicker() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        startActivityForResult(intent, REQ_IMPORT_MODLIST);
    }

    private void handleExportModListUri(final Uri uri) {
        if (!installValid || uri == null) return;
        final AtomicBoolean cancelled = new AtomicBoolean(false);
        final LauncherProgressModal pd = new LauncherProgressModal(
            tr("Exportar Lista de Mods"),
            tr("Preparando arquivos dos mods ativos..."),
            () -> cancelled.set(true));

        new Thread(() -> {
            try {
                final ModManager mm = new ModManager(gameRoot);
                final ModListPackager.ExportResult res;
                try (OutputStream out = getContentResolver().openOutputStream(uri, "w")) {
                    if (out == null) throw new IllegalStateException(tr("Não foi possível gravar o arquivo selecionado."));
                    res = ModListPackager.exportActiveMods(MainActivity.this, mm, out, cancelled, (done, total, detail) -> {
                        final int pct = total > 0 ? (done * 100 / total) : 0;
                        runOnUiThread(() -> pd.update(detail, pct));
                    });
                }
                runOnUiThread(() -> {
                    pd.dismiss();
                    new AlertDialog.Builder(this)
                        .setTitle(tr("Lista de Mods Exportada"))
                        .setMessage(tr("Exportação concluída com sucesso!") + "\n\n"
                            + "• " + tr("Mods ativos exportados: ") + res.exportedMods + "\n"
                            + "• " + tr("Arquivos empacotados: ") + res.exportedFiles + "\n"
                            + "• " + tr("Plugins na ordem salva: ") + res.exportedPlugins + "\n"
                            + "• " + tr("Tamanho dos dados: ") + ModListPackager.formatBytes(res.exportedBytes))
                        .setPositiveButton("OK", null)
                        .show();
                });
            } catch (ModListPackager.CancelledException ce) {
                try { DocumentsContract.deleteDocument(getContentResolver(), uri); } catch (Throwable ignored) {}
                runOnUiThread(() -> {
                    pd.dismiss();
                    Toast.makeText(this, tr("Exportação cancelada."), Toast.LENGTH_SHORT).show();
                });
            } catch (final Exception e) {
                runOnUiThread(() -> {
                    pd.dismiss();
                    new AlertDialog.Builder(this)
                        .setTitle(tr("Falha ao Exportar Lista de Mods"))
                        .setMessage(e.getMessage() != null ? e.getMessage() : e.toString())
                        .setPositiveButton("OK", null)
                        .show();
                });
            }
        }, "skyrecom-modlist-export").start();
    }

    private void handleImportModListUri(final Uri uri) {
        if (!installValid || uri == null) return;
        final LauncherProgressModal pd = new LauncherProgressModal(
            tr("Importar Lista de Mods"),
            tr("Analisando pacote e verificando conflitos..."));

        new Thread(() -> {
            try {
                final ModManager mm = new ModManager(gameRoot);
                final ModListPackager.PackageInfo pkg;
                try (InputStream in = getContentResolver().openInputStream(uri)) {
                    if (in == null) throw new IllegalStateException(tr("Não foi possível abrir o arquivo selecionado."));
                    pkg = ModListPackager.inspectPackage(MainActivity.this, in);
                }
                final ModListPackager.ConflictReport rep = ModListPackager.analyzeConflicts(mm, pkg);
                runOnUiThread(() -> {
                    pd.dismiss();
                    confirmAndRunModListImport(uri, pkg, rep);
                });
            } catch (final Exception e) {
                runOnUiThread(() -> {
                    pd.dismiss();
                    new AlertDialog.Builder(this)
                        .setTitle(tr("Falha ao Ler Lista de Mods"))
                        .setMessage(e.getMessage() != null ? e.getMessage() : e.toString())
                        .setPositiveButton("OK", null)
                        .show();
                });
            }
        }, "skyrecom-modlist-inspect").start();
    }

    private void confirmAndRunModListImport(
            final Uri uri,
            final ModListPackager.PackageInfo pkg,
            final ModListPackager.ConflictReport rep) {
        StringBuilder msg = new StringBuilder();
        msg.append("• ").append(tr("Mods no pacote: ")).append(rep.totalImportMods).append("\n");
        msg.append("• ").append(tr("Plugins na ordem salva: ")).append(rep.totalImportPlugins).append("\n");
        if (rep.totalImportBytes > 0L) {
            msg.append("• ").append(tr("Tamanho estimado: ")).append(ModListPackager.formatBytes(rep.totalImportBytes)).append("\n");
        }

        if (rep.hasAnyConflict()) {
            msg.append("\n").append(tr("Conflitos detectados com seus mods atuais:")).append("\n");
            if (!rep.duplicateModNames.isEmpty()) {
                int show = Math.min(4, rep.duplicateModNames.size());
                StringBuilder sample = new StringBuilder();
                for (int i = 0; i < show; i++) {
                    if (i > 0) sample.append(", ");
                    sample.append(rep.duplicateModNames.get(i));
                }
                if (rep.duplicateModNames.size() > show) {
                    sample.append(" (+").append(rep.duplicateModNames.size() - show).append(")");
                }
                msg.append("• ").append(tr("Mods já instalados: ")).append(rep.duplicateModNames.size())
                   .append(" (").append(sample).append(")\n");
            }
            if (rep.conflictingFileCount > 0) {
                msg.append("• ").append(tr("Arquivos em comum com outros mods: ")).append(rep.conflictingFileCount).append("\n");
            }
            msg.append("\n").append(tr("Deseja substituir os arquivos existentes pelos da lista importada ou manter os seus arquivos atuais?"));

            new AlertDialog.Builder(this)
                .setTitle(tr("Importar Lista de Mods"))
                .setMessage(msg.toString())
                .setPositiveButton(tr("Substituir existentes"), (d, w) ->
                    executeModListImportAsync(uri, pkg, rep, ModListPackager.ConflictMode.REPLACE_EXISTING))
                .setNeutralButton(tr("Manter meus arquivos"), (d, w) ->
                    executeModListImportAsync(uri, pkg, rep, ModListPackager.ConflictMode.KEEP_EXISTING))
                .setNegativeButton(tr("Cancelar"), null)
                .show();
        } else {
            msg.append("\n").append(tr("Nenhum conflito detectado. Os mods e a ordem de plugins serão mesclados com sua lista atual."));
            new AlertDialog.Builder(this)
                .setTitle(tr("Importar Lista de Mods"))
                .setMessage(msg.toString())
                .setPositiveButton(tr("Importar"), (d, w) ->
                    executeModListImportAsync(uri, pkg, rep, ModListPackager.ConflictMode.KEEP_EXISTING))
                .setNegativeButton(tr("Cancelar"), null)
                .show();
        }
    }

    private void executeModListImportAsync(
            final Uri uri,
            final ModListPackager.PackageInfo pkg,
            final ModListPackager.ConflictReport rep,
            final ModListPackager.ConflictMode mode) {
        final AtomicBoolean cancelled = new AtomicBoolean(false);
        final LauncherProgressModal pd = new LauncherProgressModal(
            tr("Importar Lista de Mods"),
            tr("Extraindo e mesclando mods..."),
            () -> cancelled.set(true));

        new Thread(() -> {
            try {
                final ModManager mm = new ModManager(gameRoot);
                final ModListPackager.ImportResult res;
                try (InputStream in = getContentResolver().openInputStream(uri)) {
                    if (in == null) throw new IllegalStateException(tr("Não foi possível abrir o arquivo selecionado."));
                    res = ModListPackager.importPackage(MainActivity.this, mm, in, pkg, rep, mode, cancelled, (done, total, detail) -> {
                        final int pct = total > 0 ? (done * 100 / total) : 0;
                        runOnUiThread(() -> pd.update(detail, pct));
                    });
                }
                runOnUiThread(() -> {
                    pd.dismiss();
                    rescanModsAndPlugins();
                    syncDlcMaskFromPlugins(cachedPlugins);
                    renderModal();
                    new AlertDialog.Builder(this)
                        .setTitle(tr("Lista de Mods Importada"))
                        .setMessage(tr("Importação e mesclagem concluídas!") + "\n\n"
                            + "• " + tr("Novos mods instalados: ") + res.importedMods + "\n"
                            + "• " + tr("Mods atualizados/substituídos: ") + res.replacedMods + "\n"
                            + "• " + tr("Mods mantidos sem alterar: ") + res.skippedMods + "\n"
                            + "• " + tr("Total de plugins organizados: ") + res.totalPluginsAfter)
                        .setPositiveButton("OK", null)
                        .show();
                });
            } catch (ModListPackager.CancelledException ce) {
                runOnUiThread(() -> {
                    pd.dismiss();
                    Toast.makeText(this, tr("Importação cancelada. Seus mods atuais foram preservados."), Toast.LENGTH_SHORT).show();
                });
            } catch (final Exception e) {
                runOnUiThread(() -> {
                    pd.dismiss();
                    new AlertDialog.Builder(this)
                        .setTitle(tr("Falha ao Importar Lista de Mods"))
                        .setMessage(e.getMessage() != null ? e.getMessage() : e.toString())
                        .setPositiveButton("OK", null)
                        .show();
                });
            }
        }, "skyrecom-modlist-import").start();
    }

    private void syncDlcMaskFromPlugins(List<ModManager.PluginEntry> plugins) {
        if (plugins == null || plugins.isEmpty()) return;
        int mask = 0x01; /* Skyrim.esm always active */
        for (ModManager.PluginEntry pe : plugins) {
            if (!pe.active) continue;
            String low = pe.filename.toLowerCase(Locale.ROOT);
            if ("update.esm".equals(low)) mask |= (1 << 1);
            else if ("dawnguard.esm".equals(low)) mask |= (1 << 2);
            else if ("hearthfires.esm".equals(low)) mask |= (1 << 3);
            else if ("dragonborn.esm".equals(low)) mask |= (1 << 4);
        }
        cfgDlcMask = mask;
    }

    private void persistPluginsNow() {
        if (!installValid) return;
        try {
            new ModManager(gameRoot).savePlugins(cachedPlugins);
            syncDlcMaskFromPlugins(cachedPlugins);
        } catch (Exception e) {
            Toast.makeText(this, tr("Erro ao salvar plugins: ") + e.getMessage(), Toast.LENGTH_LONG).show();
        }
    }

    private boolean canMovePlugin(int idx, int delta) {
        int tgt = idx + delta;
        if (tgt < 0 || tgt >= cachedPlugins.size()) return false;
        ModManager.PluginEntry a = cachedPlugins.get(idx);
        ModManager.PluginEntry b = cachedPlugins.get(tgt);
        if (a.locked || b.locked) return false;
        /* Keep .esm masters strictly above .esp non-masters */
        return a.isMaster == b.isMaster;
    }

    private void movePlugin(int idx, int delta) {
        if (!canMovePlugin(idx, delta)) return;
        Collections.swap(cachedPlugins, idx, idx + delta);
        persistPluginsNow();
        renderModal();
    }

    private Button makeSmallOrderBtn(String label) {
        Button b = new Button(this);
        b.setText(label);
        b.setTextSize(11f);
        b.setPadding(0, 0, 0, 0);
        b.setGravity(Gravity.CENTER);
        GradientDrawable gd = new GradientDrawable();
        gd.setColor(theme.panelBg);
        gd.setStroke(dp(1f), theme.rowBorder);
        gd.setCornerRadius(dp(2f));
        b.setBackground(gd);
        b.setTextColor(theme.text);
        return b;
    }

    private void pickModArchive() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        startActivityForResult(intent, REQ_PICK_MOD_ARCHIVE);
    }

    private void handleSelectedModArchiveUri(final Uri uri) {
        final LauncherProgressModal pd = new LauncherProgressModal(
            tr("Instalando Mod"), tr("Analisando arquivo de mod (.zip/.7z/.rar)..."));

        new Thread(() -> {
            File tmpFile = null;
            try {
                String origName = queryDisplayName(uri);
                if (origName == null || origName.isEmpty()) origName = "mod_archive.zip";
                File cacheDir = new File(getCacheDir(), "mod_import");
                cacheDir.mkdirs();
                tmpFile = new File(cacheDir, origName.replaceAll("[^a-zA-Z0-9._-]", "_"));
                try (InputStream in = getContentResolver().openInputStream(uri);
                     FileOutputStream out = new FileOutputStream(tmpFile)) {
                    byte[] buf = new byte[65536];
                    int n;
                    while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
                }

                final ModManager mm = new ModManager(gameRoot);
                final ModManager.ArchiveInspection ins = mm.inspectArchive(tmpFile);
                final File finalTmp = tmpFile;

                runOnUiThread(() -> {
                    pd.dismiss();
                    if (ins.hasFomod && ins.fomodConfig != null) {
                        FomodWizardDialog wiz = new FomodWizardDialog(
                            MainActivity.this, theme, ins, mm.createFomodEnvContext(),
                            (modName, plan) -> confirmConflictsAndInstallMod(mm, ins, modName, plan, finalTmp),
                            () -> {
                                finalTmp.delete();
                                Toast.makeText(MainActivity.this, tr("Instalação cancelada."), Toast.LENGTH_SHORT).show();
                            });
                        wiz.show();
                    } else {
                        String summary = tr("Nome: ") + ins.info.name
                            + "\n" + tr("Arquivos detectados para Data/: ") + ins.autoFileMap.size()
                            + "\n" + tr("Formato: ") + finalTmp.getName();
                        new AlertDialog.Builder(MainActivity.this)
                            .setTitle(tr("Instalar Mod (Skyrim LE)"))
                            .setMessage(summary)
                            .setPositiveButton(tr("Instalar"), (d, w) ->
                                confirmConflictsAndInstallMod(mm, ins, ins.info.name, ins.autoFileMap, finalTmp))
                            .setNegativeButton(tr("Cancelar"), (d, w) -> finalTmp.delete())
                            .show();
                    }
                });
            } catch (final Exception e) {
                if (tmpFile != null) tmpFile.delete();
                runOnUiThread(() -> {
                    pd.dismiss();
                    new AlertDialog.Builder(MainActivity.this)
                        .setTitle(tr("Erro ao Ler Mod"))
                        .setMessage(e.getMessage() != null ? e.getMessage() : e.toString())
                        .setPositiveButton("OK", null)
                        .show();
                });
            }
        }).start();
    }

    private void showModsExperimentalWarningDialog() {
        String msg = "O Gerenciador de Mods e o suporte a modificações no SKYRECOM LE ainda estão em fase experimental.\n\n"
            + "Alguns mods, scripts ou combinações de plugins podem apresentar instabilidade, problemas visuais ou fechamentos inesperados durante o jogo.\n\n"
            + "Recomenda-se testar poucos mods por vez e manter uma cópia de segurança dos seus saves antes de aplicar grandes alterações.";
        new AlertDialog.Builder(this)
            .setTitle(tr("AVISO — SUPORTE A MODS EXPERIMENTAL"))
            .setMessage(tr(msg))
            .setCancelable(false)
            .setPositiveButton(tr("Entendi / Continuar"), (d, w) ->
                getSharedPreferences(PREFS_NAME, MODE_PRIVATE).edit().putBoolean(KEY_MODS_WARN_ACK, true).apply())
            .show();
    }

    private void confirmConflictsAndInstallMod(
            final ModManager mm,
            final ModManager.ArchiveInspection ins,
            final String modName,
            final Map<String, String> dstToSrcPlan,
            final File cleanupTmp) {
        final LinkedHashMap<String, String> conflicts = mm.findConflictingFiles(dstToSrcPlan);
        if (conflicts.isEmpty()) {
            executeModInstallAsync(mm, ins, modName, dstToSrcPlan, cleanupTmp);
            return;
        }
        StringBuilder sb = new StringBuilder();
        sb.append(tr("O mod '")).append(modName).append(tr("' possui "))
          .append(conflicts.size()).append(tr(" arquivo(s) já existente(s) em outro(s) mod(s) instalado(s):\n\n"));
        int shown = 0;
        for (Map.Entry<String, String> e : conflicts.entrySet()) {
            if (shown >= 8) {
                sb.append("• ... (+").append(conflicts.size() - shown).append(tr(" arquivos)\n"));
                break;
            }
            sb.append("• ").append(e.getKey()).append("  (").append(e.getValue()).append(")\n");
            shown++;
        }
        sb.append('\n').append(tr("Escolha como resolver os arquivos conflitantes:"));
        new AlertDialog.Builder(this)
            .setTitle(tr("Conflito de Arquivos de Mod"))
            .setMessage(sb.toString())
            .setPositiveButton(tr("Substituir Todos"), (d, w) ->
                executeModInstallAsync(mm, ins, modName, dstToSrcPlan, cleanupTmp))
            .setNeutralButton(tr("Arquivo por Arquivo"), (d, w) -> {
                List<Map.Entry<String, String>> list = new ArrayList<>(conflicts.entrySet());
                LinkedHashMap<String, String> filteredPlan = new LinkedHashMap<>(dstToSrcPlan);
                showPerFileConflictDialog(mm, ins, modName, filteredPlan, list, 0, cleanupTmp);
            })
            .setNegativeButton(tr("Cancelar"), (d, w) -> {
                if (cleanupTmp != null) cleanupTmp.delete();
            })
            .setCancelable(false)
            .show();
    }

    private void showPerFileConflictDialog(
            final ModManager mm,
            final ModManager.ArchiveInspection ins,
            final String modName,
            final LinkedHashMap<String, String> plan,
            final List<Map.Entry<String, String>> conflictList,
            final int index,
            final File cleanupTmp) {
        if (index >= conflictList.size()) {
            if (plan.isEmpty()) {
                if (cleanupTmp != null) cleanupTmp.delete();
                Toast.makeText(this, tr("Nenhum arquivo restante para instalar (todos os conflitos foram mantidos)."), Toast.LENGTH_LONG).show();
                return;
            }
            executeModInstallAsync(mm, ins, modName, plan, cleanupTmp);
            return;
        }
        final Map.Entry<String, String> cur = conflictList.get(index);
        final String relPath = cur.getKey();
        final String ownerMod = cur.getValue();

        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(18), dp(14), dp(18), dp(10));

        TextView msg = new TextView(this);
        msg.setText(tr("Arquivo ") + (index + 1) + " / " + conflictList.size()
            + "\n\n" + tr("Caminho: ") + relPath
            + "\n" + tr("Mod instalado: ") + ownerMod
            + "\n" + tr("Novo mod: ") + modName);
        msg.setTextSize(13f);
        msg.setPadding(0, 0, 0, dp(12));
        box.addView(msg);

        final AlertDialog dlg = new AlertDialog.Builder(this)
            .setTitle(tr("Conflito — Arquivo por Arquivo"))
            .setView(box)
            .setCancelable(false)
            .create();

        LinearLayout row1 = new LinearLayout(this);
        row1.setOrientation(LinearLayout.HORIZONTAL);
        Button btnReplaceOne = theme.makeActionButton(this, "Substituir", true, false);
        Button btnKeepOne    = theme.makeActionButton(this, "Manter Atual", false, false);
        LinearLayout.LayoutParams b1Lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        LinearLayout.LayoutParams b2Lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        b2Lp.leftMargin = dp(8);
        row1.addView(btnReplaceOne, b1Lp);
        row1.addView(btnKeepOne, b2Lp);
        box.addView(row1);

        LinearLayout row2 = new LinearLayout(this);
        row2.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams r2Lp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        r2Lp.topMargin = dp(8);
        Button btnReplaceAll = theme.makeActionButton(this, "Substituir Todos", true, false);
        Button btnKeepAll    = theme.makeActionButton(this, "Manter Todos", false, false);
        row2.addView(btnReplaceAll, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        LinearLayout.LayoutParams b4Lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        b4Lp.leftMargin = dp(8);
        row2.addView(btnKeepAll, b4Lp);
        box.addView(row2, r2Lp);

        Button btnCancel = theme.makeActionButton(this, "Cancelar Instalação", false, true);
        LinearLayout.LayoutParams cLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        cLp.topMargin = dp(8);
        box.addView(btnCancel, cLp);

        btnReplaceOne.setOnClickListener(v -> {
            dlg.dismiss();
            showPerFileConflictDialog(mm, ins, modName, plan, conflictList, index + 1, cleanupTmp);
        });
        btnKeepOne.setOnClickListener(v -> {
            plan.remove(relPath);
            dlg.dismiss();
            showPerFileConflictDialog(mm, ins, modName, plan, conflictList, index + 1, cleanupTmp);
        });
        btnReplaceAll.setOnClickListener(v -> {
            dlg.dismiss();
            executeModInstallAsync(mm, ins, modName, plan, cleanupTmp);
        });
        btnKeepAll.setOnClickListener(v -> {
            for (int k = index; k < conflictList.size(); k++) {
                plan.remove(conflictList.get(k).getKey());
            }
            dlg.dismiss();
            showPerFileConflictDialog(mm, ins, modName, plan, conflictList, conflictList.size(), cleanupTmp);
        });
        btnCancel.setOnClickListener(v -> {
            dlg.dismiss();
            if (cleanupTmp != null) cleanupTmp.delete();
        });

        dlg.show();
    }

    private void executeModInstallAsync(
            final ModManager mm,
            final ModManager.ArchiveInspection ins,
            final String modName,
            final Map<String, String> dstToSrcPlan,
            final File cleanupTmp) {
        final LauncherProgressModal pd = new LauncherProgressModal(
            tr("Instalando Mod") + " — " + modName, tr("Extraindo e verificando arquivos..."));

        new Thread(() -> {
            try {
                final ModManager.ModEntry installed = mm.installFromPlan(
                    ins, modName, dstToSrcPlan, true,
                    (done, total, cur) -> {
                        final boolean isDeploy = cur != null && cur.startsWith("Data/");
                        final int rawPct = total > 0 ? (done * 100 / total) : 0;
                        final int pct = isDeploy ? (75 + (rawPct * 25) / 100) : ((rawPct * 75) / 100);
                        final String label = isDeploy
                            ? tr("Verificando e aplicando arquivos em Data/...")
                            : (tr("Extraindo") + " (" + done + "/" + total + ")...");
                        runOnUiThread(() -> pd.update(label, pct));
                    });
                if (cleanupTmp != null) cleanupTmp.delete();
                runOnUiThread(() -> {
                    pd.dismiss();
                    rescanModsAndPlugins();
                    renderModal();
                    if (ModManager.containsBehaviorOrFnisFiles(installed)) {
                        Toast.makeText(MainActivity.this,
                            tr("Mod de animações instalado: ") + installed.name
                                + tr(" — abra a aba Animações e toque em Gerar!"),
                            Toast.LENGTH_LONG).show();
                    } else {
                        Toast.makeText(MainActivity.this,
                            tr("Mod instalado: ") + installed.name + " (" + installed.files.size() + tr(" arquivos)"),
                            Toast.LENGTH_SHORT).show();
                    }
                });
            } catch (final Exception e) {
                if (cleanupTmp != null) cleanupTmp.delete();
                runOnUiThread(() -> {
                    pd.dismiss();
                    new AlertDialog.Builder(MainActivity.this)
                        .setTitle(tr("Falha na Instalação"))
                        .setMessage(e.getMessage() != null ? e.getMessage() : e.toString())
                        .setPositiveButton("OK", null)
                        .show();
                });
            }
        }).start();
    }

    private void applyModsDeploymentAsync() {
        applyModsDeploymentAsync(tr("Mods aplicados e plugins.txt atualizado!"));
    }

    private void applyModsDeploymentAsync(final String doneToastMsg) {
        final LauncherProgressModal pd = new LauncherProgressModal(
            tr("GERENCIADOR DE MODS"), tr("Aplicando mods na pasta Data/..."));

        final Set<String> reenableSet = new HashSet<>(pendingReenabledPlugins);
        pendingReenabledPlugins.clear();

        new Thread(() -> {
            try {
                ModManager mm = new ModManager(gameRoot);
                mm.saveMods(cachedMods);
                mm.applyDeployment(cachedMods, reenableSet, (done, total, cur) -> {
                    final int pct = total > 0 ? (done * 100 / total) : 100;
                    runOnUiThread(() -> pd.update(tr("Verificando e aplicando arquivos em Data/..."), pct));
                });
                runOnUiThread(() -> {
                    pd.dismiss();
                    rescanModsAndPlugins();
                    renderModal();
                    if (doneToastMsg != null && !doneToastMsg.isEmpty()) {
                        Toast.makeText(MainActivity.this, doneToastMsg, Toast.LENGTH_SHORT).show();
                    }
                });
            } catch (final Exception e) {
                runOnUiThread(() -> {
                    pd.dismiss();
                    rescanModsAndPlugins();
                    renderModal();
                    new AlertDialog.Builder(MainActivity.this)
                        .setTitle(tr("Falha na Instalação"))
                        .setMessage(e.getMessage() != null ? e.getMessage() : e.toString())
                        .setPositiveButton("OK", null)
                        .show();
                });
            }
        }).start();
    }

    private void confirmUninstallMod(final ModManager.ModEntry mod) {
        new AlertDialog.Builder(this)
            .setTitle(tr("Desinstalar Mod"))
            .setMessage(tr("Remover '") + mod.name + tr("' e restaurar eventuais arquivos vanilla?"))
            .setPositiveButton(tr("Remover"), (d, w) -> {
                final LauncherProgressModal pd = new LauncherProgressModal(
                    tr("Desinstalar Mod"), tr("Removendo '") + mod.name + "'...");
                new Thread(() -> {
                    try {
                        new ModManager(gameRoot).uninstallMod(mod.id);
                        runOnUiThread(() -> {
                            pd.dismiss();
                            rescanModsAndPlugins();
                            renderModal();
                            Toast.makeText(MainActivity.this, tr("Mod removido: ") + mod.name, Toast.LENGTH_SHORT).show();
                        });
                    } catch (final Exception e) {
                        runOnUiThread(() -> {
                            pd.dismiss();
                            Toast.makeText(MainActivity.this, tr("Erro ao remover: ") + e.getMessage(), Toast.LENGTH_LONG).show();
                        });
                    }
                }).start();
            })
            .setNegativeButton(tr("Cancelar"), null)
            .show();
    }

    private void promptAndPickSkseArchive() {
        new AlertDialog.Builder(this)
            .setTitle(tr("Instalar SKSE 1.7.3 Oficial"))
            .setMessage(tr("Selecione o pacote oficial do SKSE 1.7.3 (.7z, .zip ou .rar) baixado da Silverlock (ou skse_1_9_32.dll).\n\nO instalador varre todas as subpastas, instala cada arquivo no local correto da pasta do jogo e autentica a integridade arquivo por arquivo."))
            .setPositiveButton(tr("Selecionar Arquivo"), (d, w) -> {
                Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                intent.addCategory(Intent.CATEGORY_OPENABLE);
                intent.setType("*/*");
                startActivityForResult(intent, REQ_PICK_SKSE_ARCHIVE);
            })
            .setNegativeButton(tr("Cancelar"), null)
            .show();
    }

    private void handleSelectedSkseArchiveUri(final Uri uri) {
        final LauncherProgressModal pd = new LauncherProgressModal(
            tr("Instalando SKSE 1.7.3"), tr("Analisando pacote oficial do SKSE 1.7.3..."));
        new Thread(() -> {
            File tmpFile = null;
            try {
                String origName = queryDisplayName(uri);
                if (origName == null || origName.isEmpty()) origName = "skse_1_07_03.7z";
                File cacheDir = new File(getCacheDir(), "skse_import");
                cacheDir.mkdirs();
                tmpFile = new File(cacheDir, origName.replaceAll("[^a-zA-Z0-9._-]", "_"));
                try (InputStream in = getContentResolver().openInputStream(uri);
                     FileOutputStream out = new FileOutputStream(tmpFile)) {
                    byte[] buf = new byte[65536];
                    int n;
                    while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
                }

                final File rootDir = new File(gameRoot);
                final boolean isLooseDll = origName.toLowerCase(Locale.US).endsWith(".dll");
                final SkseArchiveInstaller.ProgressListener pl = msg -> runOnUiThread(() -> {
                    int pct = -1;
                    if (msg != null) {
                        int op = msg.indexOf('('), sl = msg.indexOf('/'), cl = msg.indexOf(')');
                        if (op >= 0 && sl > op && cl > sl) {
                            try {
                                int a = Integer.parseInt(msg.substring(op + 1, sl).trim());
                                int b = Integer.parseInt(msg.substring(sl + 1, cl).trim());
                                if (b > 0) {
                                    pct = msg.startsWith("Verificando")
                                        ? (50 + (a * 50) / b)
                                        : ((a * 50) / b);
                                }
                            } catch (Exception ignored) {}
                        }
                    }
                    pd.update(msg, pct);
                });

                final SkseArchiveInstaller.InstallResult res = isLooseDll
                    ? SkseArchiveInstaller.installLooseDll(tmpFile, rootDir, pl)
                    : SkseArchiveInstaller.installFromArchive(tmpFile, rootDir, pl);

                if (tmpFile != null) tmpFile.delete();
                runOnUiThread(() -> {
                    pd.dismiss();
                    rescanModsAndPlugins();
                    renderModal();
                    if (res.ok) {
                        StringBuilder sb = new StringBuilder();
                        sb.append("✓ skse_1_9_32.dll (PE32 32-bit, SHA-256: ").append(res.dllSha256Short).append("...)\n");
                        if (res.pexVerified > 0) {
                            sb.append("✓ Data/Scripts/: ").append(res.pexVerified)
                              .append(tr(" script(s) .pex verificados"))
                              .append(res.sksePexVerified ? " (SKSE.pex OK)" : "").append("\n");
                        }
                        if (res.pscVerified > 0) {
                            sb.append("✓ Data/Scripts/Source/: ").append(res.pscVerified).append(tr(" arquivo(s) .psc")).append("\n");
                        }
                        if (res.auxVerified > 0) {
                            sb.append(tr("✓ Arquivos auxiliares verificados: ")).append(res.auxVerified).append("\n");
                        }
                        sb.append("\n").append(tr("Total autenticado: ")).append(res.totalVerified).append("/").append(res.totalPlanned).append(tr(" arquivo(s)."));
                        for (String w : res.warnings) {
                            sb.append("\n\n⚠ ").append(tr(w));
                        }
                        new AlertDialog.Builder(MainActivity.this)
                            .setTitle(tr("SKSE 1.7.3 instalado e verificado!"))
                            .setMessage(sb.toString())
                            .setPositiveButton("OK", null)
                            .show();
                    } else {
                        StringBuilder err = new StringBuilder();
                        err.append(tr(res.errorMessage));
                        if (!res.failedFiles.isEmpty()) {
                            err.append("\n\n").append(tr("Arquivos com falha:"));
                            int lim = Math.min(res.failedFiles.size(), 6);
                            for (int k = 0; k < lim; k++) err.append("\n• ").append(res.failedFiles.get(k));
                            if (res.failedFiles.size() > lim) err.append("\n• ... (+").append(res.failedFiles.size() - lim).append(")");
                        }
                        new AlertDialog.Builder(MainActivity.this)
                            .setTitle(tr("Falha ao Instalar SKSE"))
                            .setMessage(err.toString())
                            .setPositiveButton("OK", null)
                            .show();
                    }
                });
            } catch (final Exception e) {
                if (tmpFile != null) tmpFile.delete();
                runOnUiThread(() -> {
                    pd.dismiss();
                    new AlertDialog.Builder(MainActivity.this)
                        .setTitle(tr("Falha ao Instalar SKSE"))
                        .setMessage(e.getMessage() != null ? e.getMessage() : e.toString())
                        .setPositiveButton("OK", null)
                        .show();
                });
            }
        }).start();
    }

    /* =========================================================================
     * SUBMENU 3: OPÇÕES (5 Tabs: Gráficos | Controles | Na Tela | Geral | INI)
     * ========================================================================= */

    private void renderOptionsModal() {
        modalTabsBar.setVisibility(View.VISIBLE);

        Button tGfx  = theme.makeTabButton(this, "Gráficos/Desempenho", "graficos".equals(activeOptTab));
        Button tCtrl = theme.makeTabButton(this, "Controles",           "controles".equals(activeOptTab));
        Button tHud  = theme.makeTabButton(this, "Na Tela",             "na_tela".equals(activeOptTab));
        Button tGen  = theme.makeTabButton(this, "Geral",               "geral".equals(activeOptTab));
        Button tIni  = theme.makeTabButton(this, "INI",                 "ini".equals(activeOptTab));
        tGfx.setOnClickListener(v -> { activeOptTab = "graficos"; renderModal(); });
        tCtrl.setOnClickListener(v -> { activeOptTab = "controles"; renderModal(); });
        tHud.setOnClickListener(v -> { activeOptTab = "na_tela"; renderModal(); });
        tGen.setOnClickListener(v -> { activeOptTab = "geral"; renderModal(); });
        tIni.setOnClickListener(v -> {
            activeOptTab = "ini";
            loadIniEditorContent(activeIniSubTab, false);
            renderModal();
        });
        addTabButtons(tGfx, tCtrl, tHud, tGen, tIni);

        /* Compact right-aligned status pill inside tabs bar (since top banner was removed for extra space) */
        View flexSpacer = new View(this);
        modalTabsBar.addView(flexSpacer, new LinearLayout.LayoutParams(0, 1, 1f));
        TextView metaTv = new TextView(this);
        metaTv.setText(tr(theme.isNeve ? "Neve" : "Chuva") + " • " + activeRenderW + "×" + activeRenderH);
        metaTv.setTextColor(theme.muted);
        metaTv.setTextSize(11f);
        modalTabsBar.addView(metaTv);

        if ("graficos".equals(activeOptTab)) {
            modalSubTabsBar.setVisibility(View.VISIBLE);
            Button stGfx  = theme.makeSubTabButton(this, "Gráficos",   "graficos".equals(activeGfxSubTab));
            Button stImg  = theme.makeSubTabButton(this, "Imagem",     "imagem".equals(activeGfxSubTab));
            Button stPerf = theme.makeSubTabButton(this, "Desempenho", "desempenho".equals(activeGfxSubTab));
            stGfx.setOnClickListener(v -> { activeGfxSubTab = "graficos"; renderModal(); });
            stImg.setOnClickListener(v -> { activeGfxSubTab = "imagem"; renderModal(); });
            stPerf.setOnClickListener(v -> { activeGfxSubTab = "desempenho"; renderModal(); });
            addSubTabButtons(stGfx, stImg, stPerf);

            if ("graficos".equals(activeGfxSubTab)) renderSubTabGraficos();
            else if ("imagem".equals(activeGfxSubTab)) renderSubTabImagem();
            else renderSubTabDesempenho();
        } else if ("controles".equals(activeOptTab)) {
            renderOptControlesTab();
        } else if ("na_tela".equals(activeOptTab)) {
            renderOptNaTelaTab();
        } else if ("ini".equals(activeOptTab)) {
            modalSubTabsBar.setVisibility(View.VISIBLE);
            Button stSky   = theme.makeSubTabButton(this, "Skyrim.ini",      "skyrim".equals(activeIniSubTab));
            Button stPrefs = theme.makeSubTabButton(this, "SkyrimPrefs.ini", "prefs".equals(activeIniSubTab));
            stSky.setOnClickListener(v -> {
                if (!"skyrim".equals(activeIniSubTab)) {
                    activeIniSubTab = "skyrim";
                    loadIniEditorContent("skyrim", true);
                    renderModal();
                }
            });
            stPrefs.setOnClickListener(v -> {
                if (!"prefs".equals(activeIniSubTab)) {
                    activeIniSubTab = "prefs";
                    loadIniEditorContent("prefs", true);
                    renderModal();
                }
            });
            addSubTabButtons(stSky, stPrefs);
            renderOptIniTab();
        } else {
            renderOptGeralTab();
        }

        Button btnDef = theme.makeFooterButton(this, "Padrão", false);
        btnDef.setOnClickListener(v -> confirmResetOptionsToDefaults());

        Button btnSave = theme.makeFooterButton(this, "Salvar", true);
        btnSave.setOnClickListener(v -> saveCurrentSettings(true));

        Button btnBack = theme.makeFooterButton(this, "Voltar", false);
        btnBack.setOnClickListener(v -> closeModal());

        activeFooterResetBtn = btnDef;
        activeFooterApplyBtn = btnSave;
        activeFooterBackBtn = btnBack;

        addFooterButtons(btnDef, btnSave, btnBack);
    }

    private int computeWidthForAspect(int aspectMode, int h) {
        int nw = Math.max(320, physicalW);
        int nh = Math.max(240, physicalH);
        switch (aspectMode) {
            case 1: /* Nativa */
                return ((h * nw + nh / 2) / nh) & ~1;
            case 2: /* 21:9 */
                return ((h * 21 + 4) / 9) & ~1;
            case 3: /* 4:3 */
                return ((h * 4 + 1) / 3) & ~1;
            case 0: /* 16:9 */
            default:
                if (h == 360)  return 640;
                if (h == 480)  return 854;
                if (h == 540)  return 960;
                if (h == 720)  return 1280;
                if (h == 900)  return 1600;
                if (h == 1080) return 1920;
                return ((h * 16 + 4) / 9) & ~1;
        }
    }

    private int[] computeDimensionsFor(int aspectMode, int resPreset) {
        int nw = Math.max(320, physicalW);
        int nh = Math.max(240, physicalH);
        int w = 1280, h = 720;
        switch (resPreset) {
            case 0: h = 360;  w = computeWidthForAspect(aspectMode, h); break;
            case 1: h = 480;  w = computeWidthForAspect(aspectMode, h); break;
            case 2: h = 540;  w = computeWidthForAspect(aspectMode, h); break;
            case 3: h = 720;  w = computeWidthForAspect(aspectMode, h); break;
            case 4: h = 900;  w = computeWidthForAspect(aspectMode, h); break;
            case 5: h = 1080; w = computeWidthForAspect(aspectMode, h); break;
            case 6: {
                if (aspectMode == 1) {
                    w = nw & ~1;
                    h = nh & ~1;
                } else {
                    int num = 16, den = 9;
                    if (aspectMode == 2) { num = 21; den = 9; }
                    else if (aspectMode == 3) { num = 4; den = 3; }
                    int wFit = ((nh * num + den / 2) / den) & ~1;
                    if (wFit <= nw) {
                        w = wFit;
                        h = nh & ~1;
                    } else {
                        w = nw & ~1;
                        h = ((nw * den + num / 2) / num) & ~1;
                    }
                }
                break;
            }
            case 7:
                w = Math.max(320, Math.min(4096, cfgCustomW)) & ~1;
                h = Math.max(240, Math.min(2160, cfgCustomH)) & ~1;
                break;
            default:
                w = 1280; h = 720; break;
        }
        w = Math.max(320, Math.min(4096, w));
        h = Math.max(240, Math.min(2160, h));
        return new int[]{ w, h };
    }

    private String[] buildResLabelsForAspect(int aspectMode) {
        int[] heights = { 360, 480, 540, 720, 900, 1080 };
        String[] labels = new String[8];
        for (int i = 0; i < heights.length; i++) {
            int w = computeWidthForAspect(aspectMode, heights[i]);
            labels[i] = w + "×" + heights[i] + " (" + heights[i] + "p)";
        }
        int[] nat = computeDimensionsFor(aspectMode, 6);
        labels[6] = tr("Nativa") + " (" + nat[0] + "×" + nat[1] + ")";
        labels[7] = "Personalizada";
        return labels;
    }

    private void syncPreviewRenderDimensions() {
        int[] d = computeDimensionsFor(cfgAspect, cfgRes);
        activeRenderW = d[0];
        activeRenderH = d[1];
    }

    private void commitCustomResolutionInputs() {
        if (etCustomW != null) {
            cfgCustomW = parseIntClamped(etCustomW, cfgCustomW > 0 ? cfgCustomW : 1280, 320, 4096) & ~1;
        }
        if (etCustomH != null) {
            cfgCustomH = parseIntClamped(etCustomH, cfgCustomH > 0 ? cfgCustomH : 720, 240, 2160) & ~1;
        }
        if (cfgRes == 7) syncPreviewRenderDimensions();
    }

    /** Sub-aba GRÁFICOS: Resolução/Aspecto + Esticar para tela -> Preset Gráfico -> Opções gráficas & avançadas */
    private void renderSubTabGraficos() {
        suppressEvents = true;

        /* 1. Resolução/Aspecto (Aspecto + Resolução com folga) + Esticar para tela logo abaixo */
        LinearLayout resAspWrap = new LinearLayout(this);
        resAspWrap.setOrientation(LinearLayout.HORIZONTAL);
        resAspWrap.setGravity(Gravity.CENTER_VERTICAL);

        /* UI display order: 16:9 (0), 21:9 (2), 4:3 (3), Nativa (1) — keeps launcher.cfg enum backwards-compatible */
        final int[] aspectModeByUiIdx = { 0, 2, 3, 1 };
        int curAspUiIdx = 0;
        for (int i = 0; i < aspectModeByUiIdx.length; i++) {
            if (aspectModeByUiIdx[i] == cfgAspect) { curAspUiIdx = i; break; }
        }
        Spinner spAsp = makeStyledSpinner(new String[]{ "16:9", "21:9", "4:3", "Nativa" }, curAspUiIdx, dp(90), pos -> {
            boolean wasUw = isUltrawideFixAllowed();
            cfgAspect = aspectModeByUiIdx[Math.max(0, Math.min(aspectModeByUiIdx.length - 1, pos))];
            if (!wasUw && isUltrawideFixAllowed()) cfgUltrawideFix = 1;
            syncPreviewRenderDimensions();
            renderModal();
        });
        Spinner spRes = makeStyledSpinner(
            buildResLabelsForAspect(cfgAspect),
            cfgRes, dp(172), pos -> {
                boolean wasUw = isUltrawideFixAllowed();
                cfgRes = pos;
                if (!wasUw && isUltrawideFixAllowed()) cfgUltrawideFix = 1;
                syncPreviewRenderDimensions();
                renderModal();
            });

        LinearLayout.LayoutParams rSpLp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rSpLp.leftMargin = dp(8);
        resAspWrap.addView(spAsp);
        resAspWrap.addView(spRes, rSpLp);
        addOptRow("Resolução/Aspecto", "Proporção de tela e resolução interna (MALVYR 9)", resAspWrap);

        addOptCheckRow("Esticar para tela",
            "Preenche toda a tela sem barras pretas (desmarcado preserva a proporção exata). Aviso: pode causar bugs visuais com alguns mods.",
            cfgStretch != 0,
            isChecked -> cfgStretch = isChecked ? 1 : 0);

        if (cfgRes == 7) {
            LinearLayout cwRow = new LinearLayout(this);
            cwRow.setOrientation(LinearLayout.HORIZONTAL);
            cwRow.setGravity(Gravity.CENTER_VERTICAL);
            EditText etW = makeCompactNumberInput(cfgCustomW);
            EditText etH = makeCompactNumberInput(cfgCustomH);
            etCustomW = etW;
            etCustomH = etH;
            TextView xTv = new TextView(this);
            xTv.setText(" × ");
            xTv.setTextColor(theme.text);
            cwRow.addView(etW, new LinearLayout.LayoutParams(dp(74), ViewGroup.LayoutParams.WRAP_CONTENT));
            cwRow.addView(xTv);
            cwRow.addView(etH, new LinearLayout.LayoutParams(dp(74), ViewGroup.LayoutParams.WRAP_CONTENT));
            etW.addTextChangedListener(new TextWatcher() {
                @Override public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
                @Override public void onTextChanged(CharSequence s, int start, int before, int count) {}
                @Override public void afterTextChanged(Editable s) {
                    if (suppressEvents) return;
                    try {
                        int v = Integer.parseInt(s.toString().trim());
                        if (v >= 320 && v <= 4096) {
                            cfgCustomW = v & ~1;
                            syncPreviewRenderDimensions();
                        }
                    } catch (Throwable ignored) {}
                }
            });
            etH.addTextChangedListener(new TextWatcher() {
                @Override public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
                @Override public void onTextChanged(CharSequence s, int start, int before, int count) {}
                @Override public void afterTextChanged(Editable s) {
                    if (suppressEvents) return;
                    try {
                        int v = Integer.parseInt(s.toString().trim());
                        if (v >= 240 && v <= 2160) {
                            cfgCustomH = v & ~1;
                            syncPreviewRenderDimensions();
                        }
                    } catch (Throwable ignored) {}
                }
            });
            etW.setOnFocusChangeListener((v, f) -> { if (!f) commitCustomResolutionInputs(); });
            etH.setOnFocusChangeListener((v, f) -> { if (!f) commitCustomResolutionInputs(); });
            addOptRow("Dimensões Personalizadas", "Largura × Altura (valores pares)", cwRow);
        }

        boolean uwAllowed = isUltrawideFixAllowed();
        addOptCheckRowEnabled("Ultra Wide Fix (Adaptativo)",
            uwAllowed
                ? "Adapta menus, HUD e legendas automaticamente em resoluções > 16:9 (21:9 / Nativa) sem cortar bordas. Aviso: pode causar bugs visuais com alguns mods."
                : "Disponível apenas em 21:9, Nativa ou resolução personalizada. Aviso: pode causar bugs visuais com alguns mods.",
            uwAllowed && (cfgUltrawideFix != 0),
            uwAllowed,
            checked -> cfgUltrawideFix = checked ? 1 : 0);

        /* Tamanho das Fontes (movido para aba Gráficos, abaixo do Ultra Wide Fix) */
        addOptSpinnerRow("Tamanho das Fontes",
            "Função experimental",
            LARGE_FONT_LABELS,
            getLargeFontLevel(),
            pos -> getSharedPreferences(PREFS_NAME, MODE_PRIVATE).edit()
                .putInt(KEY_LARGE_FONT_LEVEL, pos)
                .putBoolean(KEY_LARGE_FONTS, pos > 0)
                .apply());

        /* 2. Preset Gráfico */
        addOptSpinnerRow("Preset Gráfico", "Aplica os valores oficiais do Skyrim LE (Detalhes + Distância)",
            new String[]{ "Baixa", "Média", "Alta", "Ultra" }, cfgQuality, pos -> {
                if (pos != cfgQuality) {
                    cfgQuality = pos;
                    applyQualityPresetFromNative(pos);
                    renderModal();
                }
            });

        /* 3. Configurações padrão gráficas do Skyrim + Avançadas (sempre visíveis em ordem coerente) */
        addOptSpinnerRow("Qualidade das Texturas", "Nível de detalhe das texturas (SkyrimPrefs.ini)",
            new String[]{ "Baixa", "Média", "Alta" }, cfgTexQ, p -> cfgTexQ = p);

        int afIdx = 0;
        for (int i = 0; i < ANISO_VALUES.length; i++) if (ANISO_VALUES[i] == cfgAniso) afIdx = i;
        addOptSpinnerRow("Filtro Anisotrópico", "Nitidez de texturas em ângulo oblíquo",
            new String[]{ "Desligado", "2x", "4x", "8x", "16x" }, afIdx, pos -> cfgAniso = ANISO_VALUES[pos]);

        /* Anti-Aliasing (Mutuamente exclusivo: Desligado / FXAA / SMAA Baixo / SMAA Médio; SMAA desativado com MSR ativo) */
        boolean msrOn = (getSelectedPostUpscalerIdx() != 0);
        if (msrOn) {
            int curAaMode = (cfgFxaa != 0) ? 1 : 0;
            addOptSpinnerRow("Anti-Aliasing",
                "FXAA disponível — SMAA desativado com MSR ativo",
                new String[]{ "Desligado", "FXAA" }, curAaMode, pos -> {
                    cfgFxaa = (pos == 1) ? 1 : 0;
                    getSharedPreferences(PREFS_NAME, MODE_PRIVATE).edit()
                        .putInt("malvyr_post_smaa_level", 0)
                        .putBoolean("malvyr_post_smaa", false).apply();
                });
        } else {
            int smaaLv = getSelectedPostSmaaLevel();
            int curAaMode = (smaaLv == 2) ? 3 : (smaaLv == 1 ? 2 : (cfgFxaa != 0 ? 1 : 0));
            addOptSpinnerRow("Anti-Aliasing",
                "Suavização de serrilhado (escolha apenas um: FXAA nativo ou SMAA Baixo/Médio)",
                new String[]{ "Desligado", "FXAA", "SMAA Baixo", "SMAA Médio" }, curAaMode, pos -> {
                    cfgFxaa = (pos == 1) ? 1 : 0;
                    int newSmaaLv = (pos == 3) ? 2 : (pos == 2 ? 1 : 0);
                    getSharedPreferences(PREFS_NAME, MODE_PRIVATE).edit()
                        .putInt("malvyr_post_smaa_level", newSmaaLv)
                        .putBoolean("malvyr_post_smaa", newSmaaLv != 0).apply();
                });
        }

        int shSelIdx = 2; /* Default Médio (cfgShadow=1) */
        for (int i = 0; i < SHADOW_VALUES.length; i++) if (SHADOW_VALUES[i] == cfgShadow) shSelIdx = i;
        addOptSpinnerRow("Detalhe das Sombras", "Resolução e qualidade das sombras (Desligado ou 512–4096)",
            new String[]{ "Desligado", "Baixo", "Médio", "Alto", "Ultra" }, shSelIdx, p -> cfgShadow = SHADOW_VALUES[p]);

        addOptSpinnerRow("Blur Radial", "Qualidade do desfoque radial",
            new String[]{ "Baixo", "Médio", "Alto" }, cfgRadial, p -> cfgRadial = p);

        addOptSpinnerRow("Quantidade de Decais", "Marcas de sangue, flechas e impactos",
            new String[]{ "Nenhum", "Médio", "Alto", "Ultra" }, cfgDecal, p -> cfgDecal = p);

        /* Reflexos na Água */
        addOptCheckRow("Reflexos na Água: Terreno", null, cfgWLand != 0, c -> cfgWLand = c ? 1 : 0);
        addOptCheckRow("Reflexos na Água: Árvores", null, cfgWTree != 0, c -> cfgWTree = c ? 1 : 0);
        addOptCheckRow("Reflexos na Água: Objetos", null, cfgWObj != 0, c -> cfgWObj = c ? 1 : 0);
        addOptCheckRow("Reflexos na Água: Céu",     null, cfgWSky != 0, c -> cfgWSky = c ? 1 : 0);

        /* Distância de Visão & LOD (sempre visíveis logo abaixo) */
        addOptSliderRow("Distância: Objetos",    null, 14, Math.max(0, cfgFadeObj - 1),   p -> String.valueOf(1 + p), p -> cfgFadeObj = 1 + p);
        addOptSliderRow("Distância: NPCs/Atores",null, 14, Math.max(0, cfgFadeAct - 1),   p -> String.valueOf(1 + p), p -> cfgFadeAct = 1 + p);
        addOptSliderRow("Distância: Grama",      null, 7,  Math.max(0, cfgFadeGrass),     p -> String.valueOf(p),     p -> cfgFadeGrass = p);
        addOptSliderRow("Distância: Especular",  null, 18, Math.max(0, cfgFadeSpec - 2),  p -> String.valueOf(2 + p), p -> cfgFadeSpec = 2 + p);
        addOptSliderRow("Distância: Luzes",      null, 33, Math.max(0, cfgFadeLight - 2), p -> String.valueOf(2 + p), p -> cfgFadeLight = 2 + p);
        addOptSliderRow("Distância: Itens",      null, 14, Math.max(0, cfgFadeItem - 1),  p -> String.valueOf(1 + p), p -> cfgFadeItem = 1 + p);
        addOptSpinnerRow("Detalhe de Objetos Distantes", "LOD de terreno e árvores distantes",
            new String[]{ "Baixo", "Médio", "Alto", "Ultra" }, cfgDistDetail, p -> cfgDistDetail = p);
        addOptCheckRow("Fade de Detalhe de Objetos", "Transição suave de malhas à distância",
            cfgObjDetailFade != 0, c -> cfgObjDetailFade = c ? 1 : 0);

        suppressEvents = false;
    }


    /** Sub-aba IMAGEM: 1º Super Resolução (MSR) + Boost de Nitidez + Tipo de Nitidez + Color Boost */
    private void renderSubTabImagem() {
        suppressEvents = true;

        int curMsrIdx = getSelectedPostUpscalerIdx();
        boolean msrActive = (curMsrIdx != 0);
        addOptSpinnerRow("Super Resolução (MSR)",
            "Upscaling FP16 em 1 passada para mobile — melhora bordas, cenário e legendas em resoluções menores",
            new String[]{ "Desligado", "Equilibrado", "Qualidade" }, curMsrIdx, pos -> {
                SharedPreferences.Editor ed = getSharedPreferences(PREFS_NAME, MODE_PRIVATE).edit()
                    .putString("malvyr_post_upscaler", POST_UPSCALER_KEYS[pos]);
                if (pos != 0) {
                    ed.putInt("malvyr_post_smaa_level", 0);
                    ed.putBoolean("malvyr_post_smaa", false);
                }
                ed.apply();
                renderModal();
            });

        int curSh = getSelectedPostSharpenPct();
        int shIdx = 0;
        for (int i = 0; i < POST_SHARPEN_VALUES.length; i++) if (POST_SHARPEN_VALUES[i] == curSh) shIdx = i;
        addOptSliderRow("Boost de Nitidez (Sharpening)",
            msrActive
                ? "Intensidade da nitidez integrada ao MSR (zero custo extra)"
                : "Afiamento zero-pass fundido no blit Vulkan (sem perda de FPS)",
            POST_SHARPEN_VALUES.length - 1, shIdx,
            p -> POST_SHARPEN_VALUES[p] == 0 ? "Off (0%)" : (POST_SHARPEN_VALUES[p] + "%"),
            p -> getSharedPreferences(PREFS_NAME, MODE_PRIVATE).edit().putInt("malvyr_post_sharpen", POST_SHARPEN_VALUES[p]).apply());

        String curShMode = getSelectedPostSharpenMode();
        int shModeIdx = "adaptive".equals(curShMode) ? 1 : 0;
        addOptSpinnerRow("Tipo de Nitidez",
            msrActive ? "Desativado com MSR ativo" : "Alterna entre nitidez Normal e Adaptativo",
            new String[]{ "Normal", "Adaptativo" },
            shModeIdx, !msrActive, pos -> getSharedPreferences(PREFS_NAME, MODE_PRIVATE).edit()
                .putString("malvyr_post_sharpen_mode", POST_SHARPEN_MODE_KEYS[pos]).apply());

        String curCol = getSelectedPostColorProfile();
        int colIdx = 0;
        for (int i = 0; i < POST_COLOR_KEYS.length; i++) if (POST_COLOR_KEYS[i].equals(curCol)) colIdx = i;
        addOptSpinnerRow("Color Boost (Perfil de Cores)", "Aprimoramento de cor em tempo real fundido no blit Vulkan",
            new String[]{ "Desligado", "Natural (Aprimorado)", "Vívido (Saturado)", "Frio (Remove tom amarelado)" },
            colIdx, pos -> getSharedPreferences(PREFS_NAME, MODE_PRIVATE).edit().putString("malvyr_post_color_profile", POST_COLOR_KEYS[pos]).apply());

        suppressEvents = false;
    }


    /** Sub-aba DESEMPENHO: 1º Limite de FPS, 2º Driver Gráfico, VRAM, Mip Cap, MTE, Cache/Shaders, Async e Grade de Células */
    private void renderSubTabDesempenho() {
        suppressEvents = true;

        /* 1. Limite de FPS (NO TOPO da aba Desempenho) */
        int fpsSelIdx = (cfgFps == 30) ? 2 : ((cfgFps == 45) ? 1 : 0);
        addOptSpinnerRow("Limite de FPS", "Sincroniza Havok fMaxTime automaticamente",
            new String[]{ "60 FPS", "45 FPS", "30 FPS" }, fpsSelIdx,
            pos -> cfgFps = (pos == 2) ? 30 : ((pos == 1) ? 45 : 60));

        /* 2. Driver Gráfico Vulkan (libadrenotools — cada driver mantém cache de shader separado) */
        gpuDrivers = GpuDriverManager.listDrivers(this);
        String selDrvId = GpuDriverManager.getSelectedDriverId(this);
        String[] drvLabels = new String[gpuDrivers.size()];
        int selDrvIdx = 0;
        for (int i = 0; i < gpuDrivers.size(); i++) {
            drvLabels[i] = gpuDrivers.get(i).displayLabel();
            if (gpuDrivers.get(i).id.equals(selDrvId)) selDrvIdx = i;
        }
        final String prevDrvId = selDrvId;
        addOptSpinnerRow("Driver Gráfico Vulkan", "Use driver nativo do sistema ou importe Turnip/Qualcomm (.zip)",
            drvLabels, selDrvIdx, pos -> {
                if (pos >= 0 && pos < gpuDrivers.size()) {
                    String nextDrvId = gpuDrivers.get(pos).id;
                    if (!nextDrvId.equals(prevDrvId)) {
                        GpuDriverManager.setSelectedDriverId(this, nextDrvId);
                        renderModal();
                    }
                }
            });

        LinearLayout drvBtns = new LinearLayout(this);
        drvBtns.setOrientation(LinearLayout.HORIZONTAL);
        Button bImpDrv = theme.makeActionButton(this, "Importar (.zip)", true, false);
        bImpDrv.setOnClickListener(v -> pickGpuDriverZip());
        boolean isSysDrv = selDrvIdx == 0 || gpuDrivers.isEmpty() || GpuDriverManager.SYSTEM_DRIVER_ID.equals(gpuDrivers.get(selDrvIdx).id);
        Button bRemDrv = theme.makeActionButton(this, "Remover", false, !isSysDrv);
        theme.styleActionButton(this, bRemDrv, false, isSysDrv, !isSysDrv);
        final int fDrvIdx = selDrvIdx;
        bRemDrv.setOnClickListener(v -> {
            if (!isSysDrv && fDrvIdx < gpuDrivers.size()) {
                GpuDriverManager.DriverInfo d = gpuDrivers.get(fDrvIdx);
                if (GpuDriverManager.removeDriver(this, d.id)) {
                    clearDriverCacheById(d.id, false);
                    Toast.makeText(this, tr("Driver removido: ") + d.displayLabel(), Toast.LENGTH_SHORT).show();
                    renderModal();
                }
            }
        });
        LinearLayout.LayoutParams dlp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        dlp.leftMargin = dp(8);
        drvBtns.addView(bImpDrv);
        drvBtns.addView(bRemDrv, dlp);
        addOptRow("Gerenciar Driver Gráfico", isSysDrv ? "Driver do sistema ativo" : (tr("Custom: ") + gpuDrivers.get(selDrvIdx).libraryName), drvBtns);

        /* 3. Limite de Memória Gráfica (VRAM) */
        int curVram = getSharedPreferences(PREFS_NAME, MODE_PRIVATE).getInt("malvyr_vram_limit_mb", 0);
        int vrIdx = 0;
        for (int i = 0; i < VRAM_LIMIT_VALUES.length; i++) if (VRAM_LIMIT_VALUES[i] == curVram) vrIdx = i;
        int autoMb = computeAutoVramLimitMb();
        addOptSpinnerRow("Limite de Memória Gráfica (VRAM)", "Automático escolhe de forma segura até 2.5 GB conforme RAM",
            new String[]{ tr("Automático") + " (" + autoMb + " MB)", "512 MB", "1024 MB", "1536 MB", "2048 MB", "2560 MB", "3072 MB", "4096 MB" },
            vrIdx, pos -> getSharedPreferences(PREFS_NAME, MODE_PRIVATE).edit().putInt("malvyr_vram_limit_mb", VRAM_LIMIT_VALUES[pos]).apply());

        /* 4. Limite de Textura (Mip Cap) */
        int curTexDim = getSelectedMaxTexDim();
        int tdIdx = 2;
        for (int i = 0; i < MAX_TEX_DIM_VALUES.length; i++) if (MAX_TEX_DIM_VALUES[i] == curTexDim) tdIdx = i;
        addOptSpinnerRow("Limite de Texturas (Mip Cap)", "Reduz uso de RAM/VRAM descartando mips gigantes no carregamento",
            new String[]{ "256 px (Ultra Leve)", "512 px (Baixa Memória)", "1024 px (Recomendado)", "2048 px (Alta Memória)", "Original (Sem limite)" },
            tdIdx, pos -> getSharedPreferences(PREFS_NAME, MODE_PRIVATE).edit().putInt("tex_max_dim", MAX_TEX_DIM_VALUES[pos]).apply());

        /* 4a. Transcodificação BCn (MALVYR Texture Engine — ASTC 4x4, sem fallback) */
        String curBcn = getSelectedBcnMode();
        int bcnIdx = 0;
        for (int i = 0; i < BCN_MODE_KEYS.length; i++) if (BCN_MODE_KEYS[i].equals(curBcn)) bcnIdx = i;
        addOptSpinnerRow("Motor de Texturas (MTE)",
            "Transcodificação direta BCn -> ASTC 4x4 1-pass na GPU (bypass automático com BCn nativo)",
            new String[]{
                "MTE GPU (Automático — Recomendado)",
                "MTE GPU (Sempre Ativo)",
                "Desativado (Apenas BCn Nativo)"
            },
            bcnIdx, pos -> {
                if (pos >= 0 && pos < BCN_MODE_KEYS.length) {
                    getSharedPreferences(PREFS_NAME, MODE_PRIVATE).edit().putString(KEY_MALVYR_MTE_MODE, BCN_MODE_KEYS[pos]).apply();
                }
            });

        /* 4b. Cache Gráfico (ilimitado por padrão; limpar shaders por driver + pré-compilar shaders) */
        long shaderBytes = computeShaderCacheSizeBytes();
        long bcnBytes = computeBcnCacheSizeBytes();
        long cacheBytes = shaderBytes + bcnBytes;
        String cacheUsageStr = String.format(Locale.US, "Shaders: %.1f MB | BCn: %.1f MB",
            shaderBytes / (1024.0 * 1024.0), bcnBytes / (1024.0 * 1024.0));
        Button bClearCache = theme.makeActionButton(this, "Limpar Shaders", false, cacheBytes > 0L);
        bClearCache.setOnClickListener(v -> confirmAndClearGraphicsCache());
        addOptRow("Gerenciar Cache Gráfico", cacheUsageStr, bClearCache);

        Button bPrecompileShaders = theme.makeActionButton(this, "Compilar Shaders", true, false);
        bPrecompileShaders.setOnClickListener(v -> startPrecompileAllShadersDialog());
        addOptRow("Pré-Compilar Shaders",
            "Compila shaders antecipadamente para evitar travamentos e lentidão durante a gameplay (MALVYR 9)",
            bPrecompileShaders);

        /* 5. Shaders Assíncronos (MALVYR 9 M9Async — VSync sempre desligado e oculto) */
        addOptCheckRow(
            "Compilação Assíncrona de Shaders (M9Async)",
            "Compila pipelines 3D em segundo plano (M9Async) sem travar a tela ou menus",
            cfgMalvyrAsync != 0, c -> cfgMalvyrAsync = c ? 1 : 0);

        /* 5b. Relógio Calibrado pelo Sistema (CLOCK_MONOTONIC — ativo por padrão) */
        boolean curMonoClock = getSharedPreferences(PREFS_NAME, MODE_PRIVATE).getBoolean("use_monotonic_clock", true);
        addOptCheckRow(
            "Relógio Calibrado pelo Sistema (CLOCK_MONOTONIC)",
            "Corrige câmera lenta ou animações travadas em Exynos/Custom ROMs (ativo por padrão)",
            curMonoClock,
            c -> getSharedPreferences(PREFS_NAME, MODE_PRIVATE).edit().putBoolean("use_monotonic_clock", c).apply());

        /* 5c. RAM Saver (desligado por padrão; ativo por padrão em aparelhos <= 4 GB RAM) */
        boolean curRamSaver = isRamSaverEnabled();
        addOptCheckRow(
            "RAM Saver (Limpeza Dinâmica)",
            "Libera memória ociosa automaticamente (ativo por padrão em ≤ 4 GB)",
            curRamSaver,
            c -> getSharedPreferences(PREFS_NAME, MODE_PRIVATE).edit().putBoolean("ram_saver_enabled", c).apply());

        /* 6. Grade de Células (uGridsToLoad + uExterior Cell Buffer) — ÚLTIMA opção da lista Desempenho */
        int ugIdx = (cfgUgrids == 3) ? 1 : 0;
        addOptSpinnerRow("Grade de Células (uGridsToLoad)",
            "Padrão: 5 (5x5, buffer 36). Reduzir para 3 (3x3, buffer 16) corta 64% das células ativas, mas pode quebrar o jogo e prejudicar saves",
            new String[]{ "5 — Padrão (5x5, 25 células)", "3 — Reduzido (3x3, 9 células, +FPS)" },
            ugIdx, pos -> {
                final int nextUg = UGRID_VALUES[pos];
                if (nextUg != cfgUgrids) {
                    final int nextBuf = (nextUg + 1) * (nextUg + 1);
                    new AlertDialog.Builder(this)
                        .setTitle(LauncherI18n.t(this, "Confirmar alteração de uGridsToLoad"))
                        .setMessage(LauncherI18n.t(this, "Tem certeza que deseja alterar uGridsToLoad para ") + nextUg
                            + " (uExterior Cell Buffer = " + nextBuf + ")?\n\n"
                            + LauncherI18n.t(this, "Alterar uGridsToLoad pode quebrar scripts, missões ou física do jogo e prejudicar ou impedir o carregamento de saves existentes. Recomendado apenas para Novo Jogo ou testes."))
                        .setPositiveButton(LauncherI18n.t(this, "Confirmar"), (d, w) -> {
                            cfgUgrids = nextUg;
                        })
                        .setNegativeButton(LauncherI18n.t(this, "Cancelar"), (d, w) -> renderModal())
                        .setOnCancelListener(d -> renderModal())
                        .show();
                }
            });

        suppressEvents = false;
    }


    private void renderOptControlesTab() {
        Button openEditorBtn = theme.makeActionButton(this, "Abrir Editor", true, false);
        openEditorBtn.setOnClickListener(v ->
            new ControlCustomizerDialog(this, gameRoot, () -> renderModal()).show());
        addOptRow("Customizador de Botões Virtuais",
            "Posição, escala, opacidade, 7 cores monocromáticas, formato, ícones Skyrim, rotação e sensibilidade",
            openEditorBtn);

        final VirtualGamepadView tmpGp = new VirtualGamepadView(this, true);
        try { tmpGp.loadFromSerialized(nativeLoadGamepadConfig(gameRoot)); } catch (Throwable ignored) {}

        addOptCheckRow("Gamepad Virtual Ativo", "Exibe controles virtuais transparentes na tela durante o jogo",
            tmpGp.virtualEnabled, c -> {
                tmpGp.virtualEnabled = c;
                try { nativeSaveGamepadConfig(gameRoot, tmpGp.serialize()); } catch (Throwable ignored) {}
            });

        addOptCheckRow("Ocultar ao Detectar Controle Físico", "Esconde automaticamente os botões virtuais quando um controle Bluetooth/USB está conectado",
            tmpGp.autoHideOnPhysical, c -> {
                tmpGp.autoHideOnPhysical = c;
                try { nativeSaveGamepadConfig(gameRoot, tmpGp.serialize()); } catch (Throwable ignored) {}
            });

        boolean alwaysConsole = VirtualGamepadView.isAlwaysShowConsolePref(this);
        addOptCheckRow("Sempre Exibir Botão Virtual Console",
            "Mantém o botão virtual do Console (~) sempre visível na tela mesmo com controle físico conectado",
            alwaysConsole, c -> VirtualGamepadView.setAlwaysShowConsolePref(this, c));

        /* Precision Touch-Screen Camera (decoupled from Right Stick, Mouse or Native Touch Camera) */
        boolean touchCamOn = VirtualGamepadView.isScreenCamEnabledPref(this);
        boolean touchCamNative = VirtualGamepadView.isScreenCamNativePref(this);
        float touchCamSens = touchCamNative
            ? VirtualGamepadView.getScreenCamNativeSensPref(this)
            : VirtualGamepadView.getScreenCamSensitivityPref(this);
        boolean touchCamPrec = VirtualGamepadView.isScreenCamPrecisionPref(this);
        addOptCheckRow("Câmera na Tela",
            "Controla a mira arrastando na tela (independente do analógico direito)",
            touchCamOn, c -> {
                VirtualGamepadView.setScreenCamEnabledPref(this, c);
                renderModal();
            });
        if (touchCamOn) {
            addOptSpinnerRow("Modo da Câmera na Tela",
                "Touch Nativo gira a câmera direto em ângulo real para o dedo, sem emular mouse ou analógico",
                new String[]{ "Touch Nativo", "Mouse" },
                touchCamNative ? 0 : 1,
                idx -> {
                    boolean wantNative = (idx == 0);
                    if (wantNative != VirtualGamepadView.isScreenCamNativePref(this)) {
                        VirtualGamepadView.setScreenCamNativePref(this, wantNative);
                        renderModal();
                    }
                });

            int sensProg = Math.max(0, Math.min(75, Math.round((touchCamSens - VirtualGamepadView.CAM_SENS_MIN) / 0.01f)));
            addOptSliderRow("Sensibilidade da Mira",
                "Velocidade da mira por toque na tela (padrão 40% = 0.35x)",
                75, sensProg,
                p -> {
                    int pct = Math.round((p / 75.0f) * 100f);
                    float s = VirtualGamepadView.CAM_SENS_MIN + p * 0.01f;
                    return String.format(Locale.US, "%d%% (%.2fx)", pct, s);
                },
                p -> {
                    float s = VirtualGamepadView.CAM_SENS_MIN + p * 0.01f;
                    if (touchCamNative) VirtualGamepadView.setScreenCamNativeSensPref(this, s);
                    else VirtualGamepadView.setScreenCamSensitivityPref(this, s);
                });

            if (!touchCamNative) {
                addOptCheckRow("Aprimorar Precisão",
                    "Suaviza micro-movimentos da mira na tela mantendo giros rápidos instantâneos (sem efeito nos analógicos)",
                    touchCamPrec, c -> VirtualGamepadView.setScreenCamPrecisionPref(this, c));
            }
        }

        boolean lowLatInput = VirtualGamepadView.isLowLatencyInputPref(this);
        addOptCheckRow("Baixa Latência (Toque e Controle)",
            "Processa toques e controles físicos sem buffer de VSync para resposta mais rápida",
            lowLatInput, c -> VirtualGamepadView.setLowLatencyInputPref(this, c));

        /* Physical Controller Selector + "Sempre usar o controle atual" lock */
        final List<PhysicalGamepadMapper.ControllerInfo> connectedPads =
            PhysicalControllerManager.getInstance().listAllAcceptedControllers();
        final boolean alwaysUseCur = PhysicalGamepadMapper.isAlwaysUseCurrent(this);
        final String curPrefKey = PhysicalGamepadMapper.getActivePreferredKey(this);
        final String curPrefName = PhysicalGamepadMapper.getActivePreferredName(this);

        final List<String> selKeys = new ArrayList<>();
        final List<String> selNames = new ArrayList<>();
        final List<String> selLabels = new ArrayList<>();
        selKeys.add("");
        selNames.add("");
        selLabels.add(tr("Automático (Qualquer controle)"));

        int selectedSpinnerIdx = 0;
        boolean prefFoundConnected = false;
        for (PhysicalGamepadMapper.ControllerInfo ci : connectedPads) {
            selKeys.add(ci.stableKey);
            selNames.add(ci.name);
            String badge = tr(ci.typeBadge);
            boolean isSaved = alwaysUseCur && (!curPrefKey.isEmpty() ? ci.stableKey.equals(curPrefKey) : ci.name.equalsIgnoreCase(curPrefName));
            selLabels.add((isSaved ? "★ " : "") + ci.name + " [" + badge + "]");
            if (!curPrefName.isEmpty() && (!curPrefKey.isEmpty() ? ci.stableKey.equals(curPrefKey) : ci.name.equalsIgnoreCase(curPrefName))) {
                selectedSpinnerIdx = selKeys.size() - 1;
                prefFoundConnected = true;
            }
        }
        if (alwaysUseCur && !curPrefName.isEmpty() && !prefFoundConnected) {
            selKeys.add(curPrefKey);
            selNames.add(curPrefName);
            selLabels.add("★ " + curPrefName + " (" + tr("Salvo — desconectado") + ")");
            selectedSpinnerIdx = selKeys.size() - 1;
        }

        LinearLayout padSelWrap = new LinearLayout(this);
        padSelWrap.setOrientation(LinearLayout.HORIZONTAL);
        padSelWrap.setGravity(Gravity.CENTER_VERTICAL);

        final Spinner padSpinner = new Spinner(this);
        ArrayAdapter<String> padAd = new ArrayAdapter<String>(this, android.R.layout.simple_spinner_item, selLabels) {
            @Override public View getView(int p, View cv, ViewGroup pr) {
                TextView tv = (TextView) super.getView(p, cv, pr);
                tv.setTextColor(theme.text);
                tv.setTextSize(12.5f);
                tv.setSingleLine(true);
                tv.setEllipsize(android.text.TextUtils.TruncateAt.END);
                return tv;
            }
            @Override public View getDropDownView(int p, View cv, ViewGroup pr) {
                TextView tv = (TextView) super.getDropDownView(p, cv, pr);
                tv.setBackgroundColor(theme.panelBg);
                tv.setTextColor(theme.text);
                tv.setPadding(dp(14), dp(10), dp(14), dp(10));
                return tv;
            }
        };
        padAd.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        padSpinner.setAdapter(padAd);
        padSpinner.setSelection(selectedSpinnerIdx, false);
        GradientDrawable psbg = new GradientDrawable();
        psbg.setColor(theme.panelInner);
        psbg.setStroke(dp(1), theme.rowBorder);
        psbg.setCornerRadius(dp(5));
        padSpinner.setBackground(psbg);
        padSpinner.setPadding(dp(8), dp(2), dp(8), dp(2));
        final int[] curSelIdxHolder = { selectedSpinnerIdx };
        padSpinner.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            @Override public void onItemSelected(AdapterView<?> parent, View view, int pos, long id) {
                if (suppressEvents || pos == curSelIdxHolder[0]) return;
                curSelIdxHolder[0] = pos;
                String chosenKey = selKeys.get(pos);
                String chosenName = selNames.get(pos);
                boolean keepAlways = PhysicalGamepadMapper.isAlwaysUseCurrent(MainActivity.this) && !chosenName.isEmpty();
                PhysicalGamepadMapper.setSelectedController(MainActivity.this, chosenKey, chosenName, keepAlways);
                if (chosenName.isEmpty()) {
                    Toast.makeText(MainActivity.this, tr("Modo de controle: Automático"), Toast.LENGTH_SHORT).show();
                } else if (keepAlways) {
                    Toast.makeText(MainActivity.this, tr("Controle principal salvo: ") + chosenName, Toast.LENGTH_SHORT).show();
                } else {
                    Toast.makeText(MainActivity.this, tr("Controle selecionado: ") + chosenName, Toast.LENGTH_SHORT).show();
                }
                renderModal();
            }
            @Override public void onNothingSelected(AdapterView<?> parent) {}
        });
        padSelWrap.addView(padSpinner, new LinearLayout.LayoutParams(dp(220), dp(36)));

        Button btnRefreshPads = theme.makeActionButton(this, "↻", false, false);
        btnRefreshPads.setMinWidth(dp(36));
        btnRefreshPads.setMinimumWidth(dp(36));
        btnRefreshPads.setOnClickListener(v -> {
            renderModal();
            Toast.makeText(this, tr("Lista de controles atualizada."), Toast.LENGTH_SHORT).show();
        });
        LinearLayout.LayoutParams rfLp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, dp(36));
        rfLp.leftMargin = dp(6);
        padSelWrap.addView(btnRefreshPads, rfLp);

        addOptRow("Controle Físico Principal",
            "Escolha qual controle físico usar quando houver mais de um conectado (Bluetooth/USB)",
            padSelWrap);

        addOptCheckRow("Sempre usar o controle atual",
            "Salva o controle selecionado como o principal sempre, mesmo quando houver mais de um controle conectado",
            alwaysUseCur, c -> {
                if (c) {
                    int idx = curSelIdxHolder[0];
                    String k = (idx >= 0 && idx < selKeys.size()) ? selKeys.get(idx) : "";
                    String n = (idx >= 0 && idx < selNames.size()) ? selNames.get(idx) : "";
                    if (n.isEmpty()) {
                        if (!connectedPads.isEmpty()) {
                            k = connectedPads.get(0).stableKey;
                            n = connectedPads.get(0).name;
                        } else {
                            Toast.makeText(MainActivity.this,
                                tr("Conecte um controle físico primeiro para salvá-lo como principal."),
                                Toast.LENGTH_LONG).show();
                            renderModal();
                            return;
                        }
                    }
                    PhysicalGamepadMapper.setSelectedController(MainActivity.this, k, n, true);
                    Toast.makeText(MainActivity.this, tr("Controle principal salvo: ") + n, Toast.LENGTH_SHORT).show();
                    renderModal();
                } else {
                    int idx = curSelIdxHolder[0];
                    String k = (idx >= 0 && idx < selKeys.size()) ? selKeys.get(idx) : "";
                    String n = (idx >= 0 && idx < selNames.size()) ? selNames.get(idx) : "";
                    PhysicalGamepadMapper.setSelectedController(MainActivity.this, k, n, false);
                    Toast.makeText(MainActivity.this, tr("Trava de controle principal desativada."), Toast.LENGTH_SHORT).show();
                    renderModal();
                }
            });

        /* In-game injected button icon style selector (Auto / Xbox Original / PlayStation / NS / Xbox Styled) */
        final String[] iconModeOpts = {
            "Automático (PS → PlayStation | NS → NS | Demais → Original)",
            "Xbox (Original do Jogo)",
            "PlayStation (✕ / ○ / □ / △)",
            "NS (B / A / Y / X)",
            "Xbox (Estilizado SKYRECOM — A / B / X / Y)"
        };
        addOptSpinnerRow("Ícones de Botões no Jogo",
            "Escolha os ícones exibidos nos menus e HUD (Xbox Estilizado é opcional, no mesmo padrão visual dos ícones PlayStation)",
            iconModeOpts, PhysicalGamepadMapper.getButtonIconMode(this),
            pos -> PhysicalGamepadMapper.setButtonIconMode(this, pos));

        /* Physical Controller Button Mapper — opened via button (not exposed inline in Controls tab) */
        Button openMapperBtn = theme.makeActionButton(this, "Abrir Mapeador", true, false);
        openMapperBtn.setOnClickListener(v -> showPhysicalGamepadMapperDialog());
        addOptRow("Mapeador de Botões (Controle Físico)",
            "Personalize o mapeamento de controles Xbox, PS4, Switch Pro e genéricos",
            openMapperBtn);
    }

    private void showPhysicalGamepadMapperDialog() {
        if (physMapperDialog != null && physMapperDialog.isShowing()) {
            physMapperDialog.dismiss();
        }
        pendingRemapActionIdx = -1;
        final Dialog dlg = new Dialog(this) {
            @Override
            public boolean dispatchKeyEvent(KeyEvent ev) {
                if (handlePhysicalMapperKeyEvent(ev)) return true;
                return super.dispatchKeyEvent(ev);
            }
            @Override
            public boolean dispatchGenericMotionEvent(MotionEvent ev) {
                if (handlePhysicalMapperMotionEvent(ev)) return true;
                return super.dispatchGenericMotionEvent(ev);
            }
        };
        dlg.requestWindowFeature(Window.FEATURE_NO_TITLE);

        final LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackground(theme.modalFrameBg(this));
        root.setPadding(dp(16), dp(14), dp(16), dp(12));

        final LinearLayout header = new LinearLayout(this);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);
        TextView titleTv = new TextView(this);
        titleTv.setText(tr("MAPEADOR DE BOTÕES (XBOX / PS4 / SWITCH / GENÉRICO)"));
        titleTv.setTextColor(theme.frost);
        titleTv.setTextSize(13f);
        titleTv.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        header.addView(titleTv, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        Button btnSwapAB = theme.makeActionButton(this, "Inverter A↔B / X↔Y", false, false);
        btnSwapAB.setOnClickListener(v -> {
            pendingRemapActionIdx = -1;
            PhysicalGamepadMapper.toggleNintendoSwap(this);
            Toast.makeText(this, tr("Botões A↔B e X↔Y invertidos!"), Toast.LENGTH_SHORT).show();
            if (physMapperRebuild != null) physMapperRebuild.run();
        });
        header.addView(btnSwapAB);

        Button btnResetMap = theme.makeActionButton(this, "Padrão", false, false);
        btnResetMap.setOnClickListener(v -> {
            pendingRemapActionIdx = -1;
            PhysicalGamepadMapper.resetToDefault(this);
            Toast.makeText(this, tr("Mapeamento restaurado para padrão Xbox!"), Toast.LENGTH_SHORT).show();
            if (physMapperRebuild != null) physMapperRebuild.run();
        });
        LinearLayout.LayoutParams rmpLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rmpLp.leftMargin = dp(6);
        header.addView(btnResetMap, rmpLp);
        root.addView(header);

        tvPhysPadStatus = new TextView(this);
        tvPhysPadStatus.setTextColor(theme.text);
        tvPhysPadStatus.setTextSize(12f);
        tvPhysPadStatus.setPadding(0, dp(6), 0, dp(2));
        root.addView(tvPhysPadStatus);

        tvPhysPadLiveInput = new TextView(this);
        tvPhysPadLiveInput.setTextSize(11.5f);
        tvPhysPadLiveInput.setPadding(0, 0, 0, dp(8));
        root.addView(tvPhysPadLiveInput);

        final ScrollView gridScroll = new ScrollView(this);
        final LinearLayout gridHost = new LinearLayout(this);
        gridHost.setOrientation(LinearLayout.VERTICAL);
        gridScroll.addView(gridHost, new ViewGroup.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        root.addView(gridScroll, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        final Runnable rebuildGrid = () -> {
            if (tvPhysPadLiveInput != null) {
                tvPhysPadLiveInput.setText(pendingRemapActionIdx >= 0
                    ? (tr("Aguardando botão físico para: ") + PhysicalGamepadMapper.XBOX_ACTION_LABELS[pendingRemapActionIdx] + "...")
                    : tr("Toque em uma ação Xbox abaixo e pressione o botão desejado no controle físico (PS4, Switch Pro, Xbox ou genérico)."));
                tvPhysPadLiveInput.setTextColor(pendingRemapActionIdx >= 0 ? 0xFF38BDF8 : theme.muted);
            }
            gridHost.removeAllViews();
            int[] curMap = PhysicalGamepadMapper.loadMap(MainActivity.this);
            int count = PhysicalGamepadMapper.XBOX_ACTION_MASKS.length;
            for (int i = 0; i < count; i += 2) {
                LinearLayout row = new LinearLayout(MainActivity.this);
                row.setOrientation(LinearLayout.HORIZONTAL);
                LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                rlp.bottomMargin = dp(5);
                for (int c = 0; c < 2 && (i + c) < count; c++) {
                    final int actIdx = i + c;
                    int actMask = PhysicalGamepadMapper.XBOX_ACTION_MASKS[actIdx];
                    String actLabel = PhysicalGamepadMapper.XBOX_ACTION_LABELS[actIdx];
                    int srcSlot = PhysicalGamepadMapper.findSourceSlotForAction(curMap, actMask);
                    String srcLabel = (srcSlot >= 0 && srcSlot < PhysicalGamepadMapper.SOURCE_SLOT_LABELS.length)
                        ? PhysicalGamepadMapper.SOURCE_SLOT_LABELS[srcSlot] : "---";
                    boolean capturing = (pendingRemapActionIdx == actIdx);

                    LinearLayout cell = new LinearLayout(MainActivity.this);
                    cell.setOrientation(LinearLayout.HORIZONTAL);
                    cell.setGravity(Gravity.CENTER_VERTICAL);
                    cell.setPadding(dp(10), dp(7), dp(10), dp(7));
                    GradientDrawable cbg = new GradientDrawable();
                    cbg.setColor(capturing ? 0x3338BDF8 : theme.panelInner);
                    cbg.setStroke(dp(capturing ? 1.5f : 1f), capturing ? 0xFF38BDF8 : theme.rowBorder);
                    cbg.setCornerRadius(dp(5));
                    cell.setBackground(cbg);

                    TextView lblTv = new TextView(MainActivity.this);
                    lblTv.setText(actLabel);
                    lblTv.setTextColor(theme.text);
                    lblTv.setTextSize(12f);
                    lblTv.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
                    cell.addView(lblTv, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

                    TextView bindTv = new TextView(MainActivity.this);
                    bindTv.setText(capturing ? tr("Pressione...") : tr(srcLabel));
                    bindTv.setTextColor(capturing ? 0xFF38BDF8 : theme.frost);
                    bindTv.setTextSize(11f);
                    bindTv.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
                    cell.addView(bindTv);

                    cell.setOnClickListener(v -> {
                        pendingRemapActionIdx = (pendingRemapActionIdx == actIdx) ? -1 : actIdx;
                        if (physMapperRebuild != null) physMapperRebuild.run();
                    });

                    LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(
                        0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
                    if (c > 0) clp.leftMargin = dp(8);
                    row.addView(cell, clp);
                }
                gridHost.addView(row, rlp);
            }
            refreshPhysicalGamepadList();
        };

        LinearLayout footer = new LinearLayout(this);
        footer.setOrientation(LinearLayout.HORIZONTAL);
        footer.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
        LinearLayout.LayoutParams flp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        flp.topMargin = dp(10);
        Button btnClose = theme.makeFooterButton(this, "Fechar", true);
        btnClose.setOnClickListener(v -> dlg.dismiss());
        footer.addView(btnClose);
        root.addView(footer, flp);

        physMapperDialog = dlg;
        physMapperRebuild = rebuildGrid;
        rebuildGrid.run();

        dlg.setContentView(root);
        dlg.setOnDismissListener(d -> {
            pendingRemapActionIdx = -1;
            tvPhysPadStatus = null;
            tvPhysPadLiveInput = null;
            physMapperRebuild = null;
            if (physMapperDialog == dlg) physMapperDialog = null;
        });
        dlg.show();
        if (dlg.getWindow() != null) {
            int dlgW = Math.min(physicalW - dp(40), dp(680));
            int dlgH = Math.min(physicalH - dp(28), dp(460));
            dlg.getWindow().setLayout(dlgW, dlgH);
            dlg.getWindow().setBackgroundDrawableResource(android.R.color.transparent);
        }
    }

    private static final String[] MALVYR_HUD_LABELS = {
        "Desligado",
        "Compacto (FPS | FT | GPU%)",
        "Completo (+ Pipes | UBO | MTE)"
    };

    private int readMalvyrHudFromConfOrPref() {
        SharedPreferences sp = getSharedPreferences(PREFS_NAME, MODE_PRIVATE);
        int prefVal = Math.max(0, Math.min(2, sp.getInt("malvyr_hud_mode", cfgMalvyrHud)));
        if (gameRoot != null && !gameRoot.isEmpty()) {
            File conf = new File(gameRoot + "/SKYRECOM/Recomp/malvyr9.conf");
            if (conf.isFile()) {
                try {
                    byte[] raw = new byte[(int) Math.min(conf.length(), 65536L)];
                    try (FileInputStream fis = new FileInputStream(conf)) {
                        int n = fis.read(raw);
                        if (n > 0) {
                            String txt = new String(raw, 0, n, StandardCharsets.UTF_8);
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
        return prefVal;
    }

    private void renderOptNaTelaTab() {
        suppressEvents = true;
        final SharedPreferences sp = getSharedPreferences(DeviceTelemetryMonitor.PREFS_NAME, MODE_PRIVATE);

        addOptCheckRow("Exibir Overlay na Tela", "Ativa a barra arrastável de informações durante o jogo",
            DeviceTelemetryMonitor.isEnabled(this),
            c -> sp.edit().putBoolean(DeviceTelemetryMonitor.KEY_ENABLED, c).apply());

        addOptSpinnerRow("Tamanho do Overlay", "Tamanho da fonte da caixa de telemetria",
            DeviceTelemetryMonitor.SIZE_LABELS, DeviceTelemetryMonitor.getSizeIndex(this),
            pos -> sp.edit().putInt(DeviceTelemetryMonitor.KEY_SIZE_IDX, pos).apply());

        /* Per-metric rows (Per-Core CPU, Power Watts, and Native MALVYR HUD are config-file only via malvyr9.conf) */
        addTelemetryMetricRow("FPS", "Taxa de quadros em tempo real",
            DeviceTelemetryMonitor.isMetricShown(this, DeviceTelemetryMonitor.KEY_SHOW_FPS, true),
            c -> sp.edit().putBoolean(DeviceTelemetryMonitor.KEY_SHOW_FPS, c).apply(),
            DeviceTelemetryMonitor.getColorIndex(this, DeviceTelemetryMonitor.KEY_COLOR_FPS, 1),
            pos -> sp.edit().putInt(DeviceTelemetryMonitor.KEY_COLOR_FPS, pos).apply());

        addTelemetryMetricRow("GPU (%)", "Uso real da GPU e tempo em ms via MALVYR 9",
            DeviceTelemetryMonitor.isMetricShown(this, DeviceTelemetryMonitor.KEY_SHOW_GPU, false),
            c -> sp.edit().putBoolean(DeviceTelemetryMonitor.KEY_SHOW_GPU, c).apply(),
            DeviceTelemetryMonitor.getColorIndex(this, DeviceTelemetryMonitor.KEY_COLOR_GPU, 2),
            pos -> sp.edit().putInt(DeviceTelemetryMonitor.KEY_COLOR_GPU, pos).apply());

        addTelemetryMetricRow("CPU", "Uso total de processador",
            DeviceTelemetryMonitor.isMetricShown(this, DeviceTelemetryMonitor.KEY_SHOW_CPU, false),
            c -> sp.edit().putBoolean(DeviceTelemetryMonitor.KEY_SHOW_CPU, c).apply(),
            DeviceTelemetryMonitor.getColorIndex(this, DeviceTelemetryMonitor.KEY_COLOR_CPU, 1),
            pos -> sp.edit().putInt(DeviceTelemetryMonitor.KEY_COLOR_CPU, pos).apply());

        addTelemetryMetricRow("RAM", "Uso de memória do jogo e do sistema",
            DeviceTelemetryMonitor.isMetricShown(this, DeviceTelemetryMonitor.KEY_SHOW_RAM, true),
            c -> sp.edit().putBoolean(DeviceTelemetryMonitor.KEY_SHOW_RAM, c).apply(),
            DeviceTelemetryMonitor.getColorIndex(this, DeviceTelemetryMonitor.KEY_COLOR_RAM, 2),
            pos -> sp.edit().putInt(DeviceTelemetryMonitor.KEY_COLOR_RAM, pos).apply());

        addTelemetryMetricRow("Bateria", "Temperatura da bateria (°C)",
            DeviceTelemetryMonitor.isMetricShown(this, DeviceTelemetryMonitor.KEY_SHOW_BAT, false),
            c -> sp.edit().putBoolean(DeviceTelemetryMonitor.KEY_SHOW_BAT, c).apply(),
            DeviceTelemetryMonitor.getColorIndex(this, DeviceTelemetryMonitor.KEY_COLOR_BAT, 0),
            pos -> sp.edit().putInt(DeviceTelemetryMonitor.KEY_COLOR_BAT, pos).apply());

        /* Aviso opcional de compilação de shaders (desativado por padrão) */
        addOptCheckRow("Aviso de Compilação de Shaders",
            "Exibe indicador giratório com porcentagem na tela enquanto shaders estiverem compilando",
            isShaderIndicatorEnabled(),
            c -> getSharedPreferences(PREFS_NAME, MODE_PRIVATE).edit().putBoolean(KEY_SHADER_INDICATOR, c).apply());

        /* Opcional: abrir/fechar o menu lateral in-game usando o botão Home / PS do controle físico */
        addOptCheckRow("Abrir Menu Lateral com Botão Home",
            "Permite abrir ou fechar o menu lateral durante o jogo usando o botão Home / PS do controle físico",
            InGameSettingsDrawer.isHomeBtnDrawerEnabled(this),
            c -> InGameSettingsDrawer.setHomeBtnDrawerEnabled(this, c));

        suppressEvents = false;
    }


    private void addTelemetryMetricRow(
            String metricTitle, String subtitle,
            boolean shown, final BoolConsumer onToggle,
            int colorIdx, final IntConsumer onColor) {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setBackground(theme.rowCardBg(this, false));
        row.setPadding(dp(12), dp(8), dp(14), dp(8));
        LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rlp.bottomMargin = dp(7);

        CheckBox cb = new CheckBox(this);
        cb.setChecked(shown);
        theme.styleCheckBox(cb);
        cb.setOnCheckedChangeListener((b, c) -> {
            if (!suppressEvents && onToggle != null) onToggle.accept(c);
        });
        LinearLayout.LayoutParams cbLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        cbLp.rightMargin = dp(8);
        row.addView(cb, cbLp);

        LinearLayout left = new LinearLayout(this);
        left.setOrientation(LinearLayout.VERTICAL);
        left.setPadding(0, 0, dp(10), 0);
        TextView t = new TextView(this);
        t.setText(tr(metricTitle));
        t.setTextColor(theme.text);
        t.setTextSize(13.5f);
        t.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        left.addView(t);
        if (subtitle != null && !subtitle.isEmpty()) {
            TextView s = new TextView(this);
            s.setText(tr(subtitle));
            s.setTextColor(theme.muted);
            s.setTextSize(11.5f);
            left.addView(s);
        }
        row.addView(left, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        /* Right side: "Cor:" label right next to the color selector */
        LinearLayout right = new LinearLayout(this);
        right.setOrientation(LinearLayout.HORIZONTAL);
        right.setGravity(Gravity.CENTER_VERTICAL);
        TextView corLbl = new TextView(this);
        corLbl.setText(tr("Cor:"));
        corLbl.setTextColor(theme.muted);
        corLbl.setTextSize(12f);
        corLbl.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        corLbl.setPadding(0, 0, dp(8), 0);
        right.addView(corLbl);

        Spinner spCol = makeStyledSpinner(DeviceTelemetryMonitor.COLOR_LABELS, colorIdx, dp(136), onColor);
        right.addView(spCol);
        row.addView(right);

        modalBodyContainer.addView(row, rlp);
    }

    private void renderOptGeralTab() {
        suppressEvents = true;

        /* 1. Theme Selector (Chuva / Neve) + Custom Launcher Wallpaper right beside Themes */
        LinearLayout thBtns = new LinearLayout(this);
        thBtns.setOrientation(LinearLayout.HORIZONTAL);
        thBtns.setGravity(Gravity.CENTER_VERTICAL);
        Button bChuva = theme.makeTabButton(this, "Chuva", !theme.isNeve);
        Button bNeve  = theme.makeTabButton(this, "Neve",  theme.isNeve);
        bChuva.setMinimumWidth(dp(84));
        bNeve.setMinimumWidth(dp(84));
        bChuva.setOnClickListener(v -> switchTheme(LauncherTheme.THEME_CHUVA));
        bNeve.setOnClickListener(v -> switchTheme(LauncherTheme.THEME_NEVE));
        LinearLayout.LayoutParams tlp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        tlp.leftMargin = dp(8);
        thBtns.addView(bChuva);
        thBtns.addView(bNeve, tlp);

        boolean hasCustomWall = LauncherTheme.hasCustomBg(this);
        Button bWall = theme.makeActionButton(this, hasCustomWall ? "Plano de Fundo ✓" : "Plano de Fundo", hasCustomWall, false);
        bWall.setOnClickListener(v -> pickLauncherBackground());
        LinearLayout.LayoutParams wlp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        wlp.leftMargin = dp(8);
        thBtns.addView(bWall, wlp);

        if (hasCustomWall) {
            Button bResetWall = theme.makeActionButton(this, "✕", false, true);
            bResetWall.setMinWidth(dp(34));
            bResetWall.setMinimumWidth(dp(34));
            bResetWall.setOnClickListener(v -> {
                LauncherTheme.clearCustomBg(this);
                applyThemeToShell();
                renderModal();
                Toast.makeText(this, tr("Plano de fundo padrão restaurado."), Toast.LENGTH_SHORT).show();
            });
            LinearLayout.LayoutParams rlpW = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            rlpW.leftMargin = dp(6);
            thBtns.addView(bResetWall, rlpW);
        }

        addOptRow("Tema e Plano de Fundo", "Alterna entre Chuva/Neve e permite escolher uma imagem personalizada para o fundo do launcher", thBtns);

        /* 1b. Game Language Selector (scans available Skyrim LE languages in Data/ + BSAs -> Skyrim.ini [General] sLanguage) */
        {
            final List<String> availLangs = discoverGameLanguages(gameRoot);
            if (pendingGameLang == null || pendingGameLang.isEmpty()) pendingGameLang = "ENGLISH";
            int langIdx = 0;
            for (int i = 0; i < availLangs.size(); i++) {
                if (availLangs.get(i).equalsIgnoreCase(pendingGameLang)) {
                    langIdx = i;
                    break;
                }
            }
            String[] langArr = availLangs.toArray(new String[0]);
            addOptSpinnerRow("Idioma do Jogo",
                "Altera sLanguage no Skyrim.ini conforme os idiomas disponíveis na pasta Data",
                langArr, langIdx, pos -> {
                    if (pos >= 0 && pos < availLangs.size()) {
                        pendingGameLang = availLangs.get(pos);
                    }
                });
        }

        /* 2. Disable Bink Video (Audio Amplifier removed; FAudio stays at native 1.0x gain) */
        addOptCheckRow("Desativar Vídeo Bink", "Pula o vídeo de introdução (BGS_Logo.bik) ao iniciar",
            cfgSkipBink != 0, c -> cfgSkipBink = c ? 1 : 0);

        /* 4. Game Folder & Storage Permission */
        LinearLayout folderCtrl = new LinearLayout(this);
        folderCtrl.setOrientation(LinearLayout.HORIZONTAL);
        Button btnPick = theme.makeActionButton(this, "Selecionar Pasta", true, false);
        btnPick.setOnClickListener(v -> pickGameFolder());
        folderCtrl.addView(btnPick);
        if (!hasAllStorageAccess()) {
            Button btnPerm = theme.makeActionButton(this, "Conceder Acesso", false, true);
            btnPerm.setOnClickListener(v -> requestStorageAccess());
            LinearLayout.LayoutParams plp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            plp.leftMargin = dp(8);
            folderCtrl.addView(btnPerm, plp);
        }
        String folderSub = gameRoot.isEmpty()
            ? tr("Nenhuma pasta selecionada")
            : (gameRoot + "\n" + (installValid ? tr("✓ Instalação válida (SKYRECOM/ pronto)") : ("⚠ " + lastInstallMsg)));
        addOptRow("Pasta do Skyrim LE", folderSub, folderCtrl);

        /* 6. Collapsible Live Monitor JSON */
        Button monBtn = theme.makeActionButton(this, monitorExpanded ? "▲ Ocultar Monitor Ao Vivo" : "▼ Ver Monitor Ao Vivo (Diagnóstico)", false, false);
        monBtn.setOnClickListener(v -> { monitorExpanded = !monitorExpanded; renderModal(); });
        LinearLayout.LayoutParams mlp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        mlp.topMargin = dp(4);
        modalBodyContainer.addView(monBtn, mlp);

        if (monitorExpanded) {
            TextView monTv = new TextView(this);
            String monJson = gameRoot.isEmpty() ? "{\"status\":\"Aguardando pasta\"}" : nativeGetLiveMonitorJson(gameRoot);
            monTv.setText(monJson);
            monTv.setTextColor(theme.muted);
            monTv.setTextSize(10.5f);
            monTv.setTypeface(Typeface.MONOSPACE);
            monTv.setBackground(theme.rowCardBg(this, false));
            monTv.setPadding(dp(10), dp(8), dp(10), dp(8));
            modalBodyContainer.addView(monTv);
        }

        /* 7. Discreet but clearly readable Info / License / Legal button at the bottom of General tab */
        LinearLayout infoRow = new LinearLayout(this);
        infoRow.setOrientation(LinearLayout.HORIZONTAL);
        infoRow.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
        TextView infoBtn = new TextView(this);
        infoBtn.setText("ⓘ  " + tr("Info"));
        infoBtn.setTextColor(theme.text);
        infoBtn.setTextSize(14f);
        infoBtn.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        infoBtn.setGravity(Gravity.CENTER);
        infoBtn.setMinWidth(dp(108));
        infoBtn.setMinimumWidth(dp(108));
        infoBtn.setMinHeight(dp(38));
        infoBtn.setMinimumHeight(dp(38));
        infoBtn.setPadding(dp(18), dp(8), dp(18), dp(8));
        GradientDrawable infoBg = new GradientDrawable();
        infoBg.setColor(theme.rowBg);
        infoBg.setStroke(dp(1.2f), theme.rowBorder);
        infoBg.setCornerRadius(dp(8));
        infoBtn.setBackground(infoBg);
        infoBtn.setClickable(true);
        infoBtn.setFocusable(true);
        LauncherTheme.attachPressFeedback(infoBtn);
        infoBtn.setOnClickListener(v -> showInfoLegalDialog());
        infoRow.addView(infoBtn);
        LinearLayout.LayoutParams ilp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        ilp.topMargin = dp(12);
        modalBodyContainer.addView(infoRow, ilp);

        suppressEvents = false;
    }

    private void showInfoLegalDialog() {
        final String repoUrl = "https://github.com/ViiVERD3-M1";
        ScrollView scroll = new ScrollView(this);
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(18), dp(14), dp(18), dp(10));

        TextView authorTv = new TextView(this);
        authorTv.setText(tr("Criado por ViiVERD3") + "\n" + repoUrl);
        authorTv.setTextColor(theme.frost);
        authorTv.setTextSize(13f);
        authorTv.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        authorTv.setLineSpacing(dp(2f), 1.0f);
        authorTv.setOnClickListener(v -> {
            try {
                startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(repoUrl)));
            } catch (Throwable ignored) {}
        });
        box.addView(authorTv);

        TextView licTitle = new TextView(this);
        licTitle.setText(tr("Licença"));
        licTitle.setTextColor(theme.text);
        licTitle.setTextSize(12.5f);
        licTitle.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        LinearLayout.LayoutParams ltLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        ltLp.topMargin = dp(12);
        ltLp.bottomMargin = dp(3);
        box.addView(licTitle, ltLp);

        TextView licBody = new TextView(this);
        licBody.setText(tr("Este projeto (SKYRECOM LE, MALVYR 9 e MALVYR Texture Engine) é software livre distribuído sob a licença GNU General Public License v3.0 (GPLv3). O código original pode ser estudado, modificado e redistribuído nos termos da GPLv3, preservando os avisos de licença e os créditos dos componentes de código aberto utilizados."));
        licBody.setTextColor(theme.muted);
        licBody.setTextSize(11.5f);
        licBody.setLineSpacing(dp(2f), 1.0f);
        box.addView(licBody);

        TextView ossTitle = new TextView(this);
        ossTitle.setText(tr("Componentes Open-Source de Terceiros (Sem Afiliação)"));
        ossTitle.setTextColor(theme.text);
        ossTitle.setTextSize(12.5f);
        ossTitle.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        LinearLayout.LayoutParams ossLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        ossLp.topMargin = dp(12);
        ossLp.bottomMargin = dp(3);
        box.addView(ossTitle, ossLp);

        TextView ossBody = new TextView(this);
        ossBody.setText(tr("Os projetos abaixo são obras independentes de seus respectivos autores, usados apenas conforme suas licenças open-source — seus autores não participaram, não patrocinam e não endossam o SKYRECOM LE:\n\n"
            + "• PCRecomp (sp00nz — MIT; blast/zlib por Mark Adler)\n"
            + "• SDL3 (Sam Lantinga e contribuidores — zlib)\n"
            + "• FAudio (Ethan Lee, Luigi Auriemma & FNA-XNA — zlib)\n"
            + "• FFmpeg (LGPLv2.1+)\n"
            + "• libadrenotools & linkernsbypass (Billy Laws / Bylaws — BSD-2-Clause)\n"
            + "• libarchive (BSD-2-Clause), XZ Utils / liblzma (0BSD) & zlib (zlib)\n"
            + "• Zydis (Zyantific / Florian Bernd & Joel Höner — MIT)\n"
            + "• Epimetheus & Pandora Behaviour Engine+ (Monitor144hz e contribuidores — GNU GPLv3)\n"
            + "• serde-hkx (SARDONYX — MIT / Apache-2.0)\n"
            + "• Microsoft STL (Apache-2.0 LLVM Exception — runtime C++ msvcp140 open-source)\n"
            + "• Android NDK libc++_shared (Apache-2.0 LLVM Exception) & Vulkan/SPIRV-Headers (Khronos — Apache-2.0 / MIT)"));
        ossBody.setTextColor(theme.muted);
        ossBody.setTextSize(11f);
        ossBody.setLineSpacing(dp(2f), 1.0f);
        box.addView(ossBody);

        TextView legalTitle = new TextView(this);
        legalTitle.setText(tr("Aviso Legal"));
        legalTitle.setTextColor(theme.text);
        legalTitle.setTextSize(12.5f);
        legalTitle.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        LinearLayout.LayoutParams lgLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lgLp.topMargin = dp(12);
        lgLp.bottomMargin = dp(3);
        box.addView(legalTitle, lgLp);

        TextView legalBody = new TextView(this);
        legalBody.setText(tr("Projeto independente, comunitário e sem fins comerciais. Este aplicativo NÃO inclui, NÃO embute e NÃO distribui nenhum arquivo, executável, textura, som ou dado original de The Elder Scrolls V: Skyrim — o usuário deve fornecer sua própria cópia legítima do jogo.\n\nThe Elder Scrolls V: Skyrim, Bethesda e demais marcas citadas pertencem à Bethesda Softworks LLC / ZeniMax Media Inc. Sem afiliação, patrocínio ou endosso oficial."));
        legalBody.setTextColor(theme.muted);
        legalBody.setTextSize(11.5f);
        legalBody.setLineSpacing(dp(2f), 1.0f);
        box.addView(legalBody);

        scroll.addView(box);

        new AlertDialog.Builder(this)
            .setTitle(tr("Informações & Licença"))
            .setView(scroll)
            .setNeutralButton(tr("Abrir GitHub"), (d, w) -> {
                try {
                    startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(repoUrl)));
                } catch (Throwable ignored) {}
            })
            .setPositiveButton(tr("Fechar"), null)
            .show();
    }

    /* =========================================================================
     * OPTIONS TAB 5: INI EDITOR (Skyrim.ini & SkyrimPrefs.ini + Import/Export)
     * Launcher settings ALWAYS prevail over conflicting INI keys!
     * ========================================================================= */

    private File getManagedIniFile(String key) {
        if (gameRoot == null || gameRoot.isEmpty()) return null;
        String fname = "prefs".equals(key) ? "SkyrimPrefs.ini" : "Skyrim.ini";
        return new File(gameRoot + "/SKYRECOM/Documents/Skyrim/" + fname);
    }

    private String getManagedIniDisplayName(String key) {
        return "prefs".equals(key) ? "SkyrimPrefs.ini" : "Skyrim.ini";
    }

    private void loadIniEditorContent(String key, boolean forceReload) {
        if (!forceReload && key.equals(iniEditorLoadedKey) && iniEditorDirty) return;
        iniEditorLoadedKey = key;
        iniEditorDirty = false;
        File f = getManagedIniFile(key);
        if (f == null || !f.isFile()) {
            iniEditorBuffer = "";
            return;
        }
        try {
            byte[] data = new byte[(int) Math.min(f.length(), 2 * 1024 * 1024)];
            int off = 0, n;
            try (FileInputStream fis = new FileInputStream(f)) {
                while (off < data.length && (n = fis.read(data, off, data.length - off)) > 0) off += n;
            }
            iniEditorBuffer = new String(data, 0, off, StandardCharsets.UTF_8);
        } catch (Throwable ignored) {
            iniEditorBuffer = "";
        }
    }

    private boolean writeIniContentRaw(String key, String text) {
        File f = getManagedIniFile(key);
        if (f == null) return false;
        try {
            if (f.getParentFile() != null) f.getParentFile().mkdirs();
            String safe = (text == null) ? "" : text;
            try (FileOutputStream fos = new FileOutputStream(f)) {
                fos.write(safe.getBytes(StandardCharsets.UTF_8));
            }
            return true;
        } catch (Throwable ignored) {
            return false;
        }
    }

    private void applyIniEditorWithLauncherPrecedence(boolean showToast) {
        if (gameRoot.isEmpty() || !installValid) {
            if (showToast) Toast.makeText(this, tr("Selecione uma pasta válida do Skyrim LE primeiro."), Toast.LENGTH_SHORT).show();
            return;
        }
        String key = activeIniSubTab;
        if (etIniEditor != null) {
            iniEditorBuffer = etIniEditor.getText().toString();
        }
        if (!writeIniContentRaw(key, iniEditorBuffer)) {
            if (showToast) Toast.makeText(this, tr("Falha ao gravar arquivo INI."), Toast.LENGTH_LONG).show();
            return;
        }
        iniEditorDirty = false;
        /* CRITICAL RULE: Re-apply ALL launcher settings immediately so launcher options ALWAYS prevail */
        saveCurrentSettings(false);
        loadIniEditorContent(key, true);
        if (etIniEditor != null) {
            suppressEvents = true;
            etIniEditor.setText(iniEditorBuffer);
            suppressEvents = false;
        }
        if (showToast) {
            Toast.makeText(this,
                getManagedIniDisplayName(key) + " " + tr("salvo! Configurações do launcher prevaleceram."),
                Toast.LENGTH_LONG).show();
        }
    }

    private void renderOptIniTab() {
        if (gameRoot.isEmpty() || !installValid || !hasAllStorageAccess()) {
            TextView tv = new TextView(this);
            tv.setText(tr("Configure uma pasta válida do Skyrim LE em Geral para editar, importar ou exportar os arquivos INI."));
            tv.setTextColor(theme.muted);
            tv.setTextSize(13f);
            tv.setGravity(Gravity.CENTER);
            tv.setPadding(dp(20), dp(36), dp(20), dp(36));
            modalBodyContainer.addView(tv);
            return;
        }

        if (!activeIniSubTab.equals(iniEditorLoadedKey)) {
            loadIniEditorContent(activeIniSubTab, true);
        }

        /* Precedence notice banner */
        TextView infoTv = new TextView(this);
        infoTv.setText(tr("Somente configurações não presentes no launcher são aplicadas via INI. As opções gerenciadas pelo launcher (resolução, gráficos, sombras, FPS, VSync, idioma, uGrids e Bink) sempre prevalecem."));
        infoTv.setTextColor(theme.muted);
        infoTv.setTextSize(11.5f);
        infoTv.setBackground(theme.rowCardBg(this, false));
        infoTv.setPadding(dp(12), dp(8), dp(12), dp(8));
        LinearLayout.LayoutParams ilp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        ilp.bottomMargin = dp(8);
        modalBodyContainer.addView(infoTv, ilp);

        /* Action toolbar: Importar .ini | Exportar .ini | Aplicar INI */
        LinearLayout bar = new LinearLayout(this);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        blp.bottomMargin = dp(8);

        TextView fnTv = new TextView(this);
        fnTv.setText(getManagedIniDisplayName(activeIniSubTab));
        fnTv.setTextColor(theme.frost);
        fnTv.setTextSize(13f);
        fnTv.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        bar.addView(fnTv, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        Button btnImport = theme.makeActionButton(this, "Importar .ini", false, false);
        btnImport.setOnClickListener(v -> pickIniToImport());
        bar.addView(btnImport);

        Button btnExport = theme.makeActionButton(this, "Exportar .ini", false, false);
        btnExport.setOnClickListener(v -> pickIniToExport());
        LinearLayout.LayoutParams exLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        exLp.leftMargin = dp(6);
        bar.addView(btnExport, exLp);

        Button btnApply = theme.makeActionButton(this, "Aplicar INI", true, false);
        btnApply.setOnClickListener(v -> applyIniEditorWithLauncherPrecedence(true));
        LinearLayout.LayoutParams apLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        apLp.leftMargin = dp(6);
        bar.addView(btnApply, apLp);

        modalBodyContainer.addView(bar, blp);

        /* Scrollable Monospace INI Editor */
        etIniEditor = new EditText(this);
        etIniEditor.setInputType(InputType.TYPE_CLASS_TEXT
            | InputType.TYPE_TEXT_FLAG_MULTI_LINE
            | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        etIniEditor.setTypeface(Typeface.MONOSPACE);
        etIniEditor.setTextSize(11.5f);
        etIniEditor.setTextColor(theme.text);
        etIniEditor.setGravity(Gravity.TOP | Gravity.START);
        etIniEditor.setMinLines(12);
        etIniEditor.setMaxLines(Integer.MAX_VALUE);
        etIniEditor.setHorizontallyScrolling(false);
        GradientDrawable ebg = new GradientDrawable();
        ebg.setColor(theme.inputBg);
        ebg.setStroke(dp(1f), theme.frameBorder);
        ebg.setCornerRadius(dp(4f));
        etIniEditor.setBackground(ebg);
        etIniEditor.setPadding(dp(10), dp(8), dp(10), dp(8));

        suppressEvents = true;
        etIniEditor.setText(iniEditorBuffer);
        suppressEvents = false;

        etIniEditor.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
            @Override public void onTextChanged(CharSequence s, int start, int before, int count) {}
            @Override public void afterTextChanged(Editable s) {
                if (!suppressEvents) {
                    iniEditorBuffer = s.toString();
                    iniEditorDirty = true;
                }
            }
        });
        modalBodyContainer.addView(etIniEditor, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
    }

    private void pickIniToImport() {
        if (gameRoot.isEmpty() || !installValid) {
            Toast.makeText(this, tr("Selecione uma pasta válida do Skyrim LE primeiro."), Toast.LENGTH_SHORT).show();
            return;
        }
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        startActivityForResult(intent, REQ_IMPORT_INI);
    }

    private void pickIniToExport() {
        if (gameRoot.isEmpty() || !installValid) {
            Toast.makeText(this, tr("Selecione uma pasta válida do Skyrim LE primeiro."), Toast.LENGTH_SHORT).show();
            return;
        }
        Intent intent = new Intent(Intent.ACTION_CREATE_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("text/plain");
        intent.putExtra(Intent.EXTRA_TITLE, getManagedIniDisplayName(activeIniSubTab));
        startActivityForResult(intent, REQ_EXPORT_INI);
    }

    private void pickSaveToImport() {
        if (gameRoot.isEmpty() || !installValid || !hasAllStorageAccess()) {
            Toast.makeText(this, tr("Selecione uma pasta válida do Skyrim LE primeiro."), Toast.LENGTH_SHORT).show();
            return;
        }
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        intent.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
        startActivityForResult(intent, REQ_IMPORT_SAVE);
    }

    private void handleImportIniUri(Uri uri) {
        try {
            byte[] buf = new byte[2 * 1024 * 1024];
            int total = 0;
            try (InputStream in = getContentResolver().openInputStream(uri)) {
                if (in == null) throw new Exception("InputStream null");
                int n;
                while (total < buf.length && (n = in.read(buf, total, buf.length - total)) > 0) {
                    total += n;
                }
                if (in.read() != -1) {
                    Toast.makeText(this, tr("Arquivo INI muito grande (máx. 2 MB)."), Toast.LENGTH_LONG).show();
                    return;
                }
            }
            for (int i = 0; i < total; i++) {
                if (buf[i] == 0) {
                    Toast.makeText(this, tr("Arquivo inválido: selecione um arquivo de texto .ini."), Toast.LENGTH_LONG).show();
                    return;
                }
            }
            String imported = new String(buf, 0, total, StandardCharsets.UTF_8);
            String key = activeIniSubTab;
            if (!writeIniContentRaw(key, imported)) {
                Toast.makeText(this, tr("Falha ao gravar arquivo INI."), Toast.LENGTH_LONG).show();
                return;
            }
            iniEditorDirty = false;
            /* Enforce launcher precedence immediately after import! */
            saveCurrentSettings(false);
            loadIniEditorContent(key, true);
            if ("options".equals(currentModal) && "ini".equals(activeOptTab)) renderModal();
            Toast.makeText(this,
                getManagedIniDisplayName(key) + " " + tr("importado! Configurações do launcher prevaleceram."),
                Toast.LENGTH_LONG).show();
        } catch (Throwable e) {
            Toast.makeText(this, tr("Erro ao importar INI: ") + e.getMessage(), Toast.LENGTH_LONG).show();
        }
    }

    private void handleExportIniUri(Uri uri) {
        try {
            String key = activeIniSubTab;
            String content = iniEditorBuffer;
            if (!key.equals(iniEditorLoadedKey)) {
                loadIniEditorContent(key, true);
                content = iniEditorBuffer;
            }
            if (etIniEditor != null) {
                content = etIniEditor.getText().toString();
            }
            try (java.io.OutputStream out = getContentResolver().openOutputStream(uri, "wt")) {
                if (out == null) throw new Exception("OutputStream null");
                out.write(content.getBytes(StandardCharsets.UTF_8));
            }
            Toast.makeText(this,
                getManagedIniDisplayName(key) + " " + tr("exportado com sucesso!"),
                Toast.LENGTH_SHORT).show();
        } catch (Throwable e) {
            Toast.makeText(this, tr("Erro ao exportar INI: ") + e.getMessage(), Toast.LENGTH_LONG).show();
        }
    }

    private void handleImportSavesResult(Intent data) {
        File savesDir = EssSaveParser.getSavesDir(gameRoot);
        if (savesDir == null) {
            Toast.makeText(this, tr("Selecione uma pasta válida do Skyrim LE primeiro."), Toast.LENGTH_SHORT).show();
            return;
        }
        savesDir.mkdirs();

        List<Uri> uris = new ArrayList<>();
        if (data.getClipData() != null) {
            android.content.ClipData clip = data.getClipData();
            for (int i = 0; i < clip.getItemCount(); i++) {
                Uri u = clip.getItemAt(i).getUri();
                if (u != null) uris.add(u);
            }
        } else if (data.getData() != null) {
            uris.add(data.getData());
        }
        if (uris.isEmpty()) return;

        int importedEss = 0;
        int importedSkse = 0;
        int skipped = 0;
        String lastImportedEssName = null;
        final byte[] essMagic = "TESV_SAVEGAME".getBytes(StandardCharsets.US_ASCII);

        for (Uri uri : uris) {
            String name = queryDisplayName(uri);
            if (name == null || name.trim().isEmpty()) { skipped++; continue; }
            name = name.replace('\\', '/');
            int slash = name.lastIndexOf('/');
            if (slash >= 0) name = name.substring(slash + 1);
            String lower = name.toLowerCase(Locale.US);
            boolean isEss = lower.endsWith(".ess");
            boolean isSkse = lower.endsWith(".skse");
            if (!isEss && !isSkse) { skipped++; continue; }

            File dst = new File(savesDir, name);
            File tmp = new File(savesDir, name + ".tmp_import");
            try (InputStream in = getContentResolver().openInputStream(uri)) {
                if (in == null) { skipped++; continue; }
                byte[] header = new byte[16];
                int hdrRead = 0;
                while (hdrRead < header.length) {
                    int r = in.read(header, hdrRead, header.length - hdrRead);
                    if (r <= 0) break;
                    hdrRead += r;
                }
                if (isEss) {
                    boolean validMagic = (hdrRead >= essMagic.length);
                    if (validMagic) {
                        for (int m = 0; m < essMagic.length; m++) {
                            if (header[m] != essMagic[m]) { validMagic = false; break; }
                        }
                    }
                    if (!validMagic) { skipped++; continue; }
                }
                try (FileOutputStream out = new FileOutputStream(tmp)) {
                    if (hdrRead > 0) out.write(header, 0, hdrRead);
                    byte[] buf = new byte[65536];
                    int n;
                    while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
                }
                if (dst.exists()) dst.delete();
                if (tmp.renameTo(dst)) {
                    if (isEss) {
                        importedEss++;
                        lastImportedEssName = dst.getName();
                    } else {
                        importedSkse++;
                    }
                } else {
                    tmp.delete();
                    skipped++;
                }
            } catch (Throwable ignored) {
                if (tmp.exists()) tmp.delete();
                skipped++;
            }
        }

        if (importedEss > 0 || importedSkse > 0) {
            rescanSaves();
            if (lastImportedEssName != null) selectedSaveFile = lastImportedEssName;
            updateLoadButtonCounter();
            if ("load".equals(currentModal)) renderModal();
            String msg = importedEss > 0
                ? (importedEss + " " + tr("save(s) importado(s) com sucesso!"))
                : (importedSkse + " " + tr("co-save(s) SKSE importado(s)!"));
            if (skipped > 0) msg += " (" + skipped + " " + tr("ignorado(s)") + ")";
            Toast.makeText(this, msg, Toast.LENGTH_LONG).show();
        } else {
            Toast.makeText(this, tr("Nenhum arquivo de save válido (.ess / .skse) encontrado."), Toast.LENGTH_LONG).show();
        }
    }

    /* =========================================================================
     * Reusable Options Row Builders
     * ========================================================================= */

    private interface IntConsumer { void accept(int v); }
    private interface BoolConsumer { void accept(boolean v); }
    private interface IntFormatter { String format(int v); }

    private void addOptRow(String title, String subtitle, View ctrl) {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setBackground(theme.rowCardBg(this, false));
        row.setPadding(dp(14), dp(10), dp(14), dp(10));
        LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rlp.bottomMargin = dp(8);

        LinearLayout left = new LinearLayout(this);
        left.setOrientation(LinearLayout.VERTICAL);
        left.setPadding(0, 0, dp(12), 0);
        TextView t = new TextView(this);
        t.setText(tr(title));
        t.setTextColor(theme.text);
        t.setTextSize(13.5f);
        t.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        left.addView(t);
        if (subtitle != null && !subtitle.isEmpty()) {
            TextView s = new TextView(this);
            s.setText(tr(subtitle));
            s.setTextColor(theme.muted);
            s.setTextSize(11.5f);
            left.addView(s);
        }
        row.addView(left, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        row.addView(ctrl);
        modalBodyContainer.addView(row, rlp);
    }

    private boolean isUltrawideFixAllowed() {
        /* Allowed ONLY for 21:9 (2), Native (1), and Custom resolution (cfgRes == 7); disabled in 16:9 (0) and 4:3 (3). */
        return (cfgRes == 7) || (cfgAspect == 2) || (cfgAspect == 1);
    }

    private void addOptCheckRow(String title, String subtitle, boolean checked, final BoolConsumer onChanged) {
        addOptCheckRowEnabled(title, subtitle, checked, true, onChanged);
    }

    private void addOptCheckRowEnabled(String title, String subtitle, boolean checked, boolean enabled, final BoolConsumer onChanged) {
        CheckBox cb = new CheckBox(this);
        cb.setChecked(checked);
        theme.styleCheckBox(cb);
        cb.setEnabled(enabled);
        cb.setClickable(enabled);
        cb.setFocusable(enabled);
        if (enabled) {
            cb.setOnCheckedChangeListener((b, c) -> {
                if (!suppressEvents && onChanged != null) onChanged.accept(c);
            });
        }
        int before = modalBodyContainer.getChildCount();
        addOptRow(title, subtitle, cb);
        if (!enabled && modalBodyContainer.getChildCount() > before) {
            View row = modalBodyContainer.getChildAt(modalBodyContainer.getChildCount() - 1);
            row.setAlpha(0.42f);
            row.setEnabled(false);
            row.setClickable(false);
        }
    }

    private Spinner makeStyledSpinner(String[] items, int selectedIdx, int minWidthPx, final IntConsumer onSelected) {
        String[] localized = new String[items.length];
        for (int i = 0; i < items.length; i++) localized[i] = tr(items[i]);
        Spinner sp = new Spinner(this);
        ArrayAdapter<String> ad = new ArrayAdapter<String>(this, android.R.layout.simple_spinner_item, localized) {
            @Override public View getView(int pos, View cv, ViewGroup p) {
                TextView tv = (TextView) super.getView(pos, cv, p);
                tv.setTextColor(theme.text);
                tv.setTextSize(12.5f);
                tv.setPadding(dp(8), dp(5), dp(8), dp(5));
                return tv;
            }
            @Override public View getDropDownView(int pos, View cv, ViewGroup p) {
                TextView tv = (TextView) super.getDropDownView(pos, cv, p);
                tv.setBackgroundColor(theme.isNeve ? 0xFFF4F9FE : 0xFF141B24);
                tv.setTextColor(theme.text);
                tv.setTextSize(12.5f);
                tv.setPadding(dp(12), dp(9), dp(12), dp(9));
                return tv;
            }
        };
        sp.setAdapter(ad);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(theme.inputBg);
        bg.setStroke(dp(1f), theme.frameBorder);
        bg.setCornerRadius(dp(2f));
        sp.setBackground(bg);
        final int safeIdx = Math.max(0, Math.min(items.length - 1, selectedIdx));
        final int[] lastSelected = { safeIdx };
        sp.setSelection(safeIdx, false);
        sp.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            @Override public void onItemSelected(AdapterView<?> parent, View view, int pos, long id) {
                if (pos == lastSelected[0]) return;
                lastSelected[0] = pos;
                if (!suppressEvents && onSelected != null) onSelected.accept(pos);
            }
            @Override public void onNothingSelected(AdapterView<?> parent) {}
        });
        sp.setMinimumWidth(minWidthPx);
        return sp;
    }

    private void addOptSpinnerRow(String title, String subtitle, String[] items, int selectedIdx, final IntConsumer onSelected) {
        addOptSpinnerRow(title, subtitle, items, selectedIdx, true, onSelected);
    }

    private void addOptSpinnerRow(String title, String subtitle, String[] items, int selectedIdx, boolean enabled, final IntConsumer onSelected) {
        Spinner sp = makeStyledSpinner(items, selectedIdx, dp(185), enabled ? onSelected : null);
        sp.setEnabled(enabled);
        sp.setClickable(enabled);
        sp.setFocusable(enabled);
        int before = modalBodyContainer.getChildCount();
        addOptRow(title, subtitle, sp);
        if (!enabled && modalBodyContainer.getChildCount() > before) {
            View row = modalBodyContainer.getChildAt(modalBodyContainer.getChildCount() - 1);
            row.setAlpha(0.42f);
            row.setEnabled(false);
            row.setClickable(false);
        }
    }

    private void addOptSliderRow(String title, String subtitle, int max, int progress, final IntFormatter fmt, final IntConsumer onChanged) {
        LinearLayout wrap = new LinearLayout(this);
        wrap.setOrientation(LinearLayout.HORIZONTAL);
        wrap.setGravity(Gravity.CENTER_VERTICAL);

        SeekBar sb = new SeekBar(this);
        sb.setMax(max);
        sb.setProgress(Math.max(0, Math.min(max, progress)));
        theme.styleSeekBar(sb);
        LinearLayout.LayoutParams slp = new LinearLayout.LayoutParams(dp(150), ViewGroup.LayoutParams.WRAP_CONTENT);
        wrap.addView(sb, slp);

        final TextView valTv = new TextView(this);
        valTv.setText(fmt.format(sb.getProgress()));
        valTv.setTextColor(theme.frost);
        valTv.setTextSize(12.5f);
        valTv.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        valTv.setGravity(Gravity.END);
        valTv.setMinWidth(dp(56));
        wrap.addView(valTv);

        sb.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar seekBar, int p, boolean fromUser) {
                valTv.setText(fmt.format(p));
                if (!suppressEvents && fromUser && onChanged != null) onChanged.accept(p);
            }
            @Override public void onStartTrackingTouch(SeekBar seekBar) {}
            @Override public void onStopTrackingTouch(SeekBar seekBar) {}
        });

        addOptRow(title, subtitle, wrap);
    }

    private void addSubTabButtons(Button... btns) {
        for (int i = 0; i < btns.length; i++) {
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            if (i > 0) lp.leftMargin = dp(6);
            modalSubTabsBar.addView(btns[i], lp);
        }
    }

    private EditText makeCompactNumberInput(int val) {
        EditText et = new EditText(this);
        et.setInputType(InputType.TYPE_CLASS_NUMBER);
        et.setText(String.valueOf(val));
        et.setTextColor(theme.text);
        et.setTextSize(13f);
        et.setGravity(Gravity.CENTER);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(theme.inputBg);
        bg.setStroke(dp(1f), theme.frameBorder);
        et.setBackground(bg);
        et.setPadding(dp(6), dp(4), dp(6), dp(4));
        return et;
    }

    private void addTabButtons(Button... btns) {
        for (int i = 0; i < btns.length; i++) {
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            if (i > 0) lp.leftMargin = dp(8);
            modalTabsBar.addView(btns[i], lp);
        }
    }

    private void addFooterButtonsWithLeft(Button leftBtn, Button... rightBtns) {
        if (leftBtn != null) {
            modalFooterBar.addView(leftBtn, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            View spacer = new View(this);
            modalFooterBar.addView(spacer, new LinearLayout.LayoutParams(0, dp(1), 1f));
        }
        addFooterButtons(rightBtns);
    }

    private void addFooterButtons(Button... btns) {
        for (int i = 0; i < btns.length; i++) {
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            if (i > 0) lp.leftMargin = dp(10);
            modalFooterBar.addView(btns[i], lp);
        }
    }

    /* =========================================================================
     * Config Load / Save / Presets / MALVYR 9 & Audio Persistence
     * ========================================================================= */

    private boolean isRamSaverEnabled() {
        SharedPreferences sp = getSharedPreferences(PREFS_NAME, MODE_PRIVATE);
        if (sp.contains("ram_saver_enabled")) {
            return sp.getBoolean("ram_saver_enabled", false);
        }
        /* Default ON for <= 4 GB devices (~<= 4608 MiB physical RAM); OFF by default for 6 GB+ */
        long ramMb = GpuPresetDetector.totalRamMb(this);
        return (ramMb > 0L && ramMb <= 4608L);
    }

    private void applyQualityPresetFromNative(int quality) {
        try {
            int[] p = nativeGetPresetValues(quality);
            if (p != null && p.length >= 17) {
                cfgAniso = p[0];
                cfgTexQ = p[1]; cfgRadial = p[2]; cfgShadow = p[3]; cfgDecal = p[4];
                cfgWLand = p[5]; cfgWTree = p[6]; cfgWObj = p[7]; cfgWSky = p[8];
                cfgFadeObj = p[9]; cfgFadeAct = p[10]; cfgFadeGrass = p[11];
                cfgFadeSpec = p[12]; cfgFadeLight = p[13]; cfgFadeItem = p[14];
                cfgDistDetail = p[15]; cfgObjDetailFade = p[16];
            }
        } catch (Throwable ignored) {}
    }

    private void applyGpuPresetProfile(GpuPresetDetector.PresetProfile prof) {
        if (prof == null) prof = GpuPresetDetector.detect(this);
        etCustomW = null;
        etCustomH = null;
        cfgQuality = prof.quality;
        applyQualityPresetFromNative(prof.quality);
        cfgAspect = prof.aspectMode;
        cfgRes = prof.resPreset;
        cfgCustomW = prof.customW;
        cfgCustomH = prof.customH;
        cfgStretch = 0;
        cfgUltrawideFix = 1;
        cfgUgrids = 5;
        cfgTexQ = prof.texQuality;
        cfgShadow = prof.shadowDetail;
        cfgAniso = prof.anisoLevel;
        cfgFxaa = 0;
        cfgDecal = prof.decalQuantity;
        cfgFadeGrass = prof.fadeGrass;
        cfgVsync = 0;
        cfgMalvyrHud = 0;
        cfgMalvyrAsync = 1;
        cfgSkipBink = 0;
        syncPreviewRenderDimensions();
        getSharedPreferences(PREFS_NAME, MODE_PRIVATE).edit()
            .putInt("tex_max_dim", prof.maxTexDim)
            .putInt("malvyr_vram_limit_mb", 0)
            .putInt("malvyr_post_sharpen", prof.sharpenPct)
            .putString("malvyr_post_color_profile", prof.colorProfile)
            .putInt("malvyr_post_smaa_level", 0)
            .putBoolean("malvyr_post_smaa", false)
            .putString("malvyr_post_upscaler", "off")
            .apply();
    }

    private void confirmResetOptionsToDefaults() {
        new AlertDialog.Builder(this)
            .setTitle(tr("Redefinir para Padrão"))
            .setMessage(tr("Deseja redefinir todas as opções para os valores padrão recomendados?"))
            .setPositiveButton(tr("Redefinir"), (d, w) -> resetOptionsToDefaults())
            .setNegativeButton(tr("Cancelar"), null)
            .show();
    }

    private void resetOptionsToDefaults() {
        detectedGpuPreset = GpuPresetDetector.detect(this);
        applyGpuPresetProfile(detectedGpuPreset);
        cfgFps = 60;
        cfgVsync = 0;
        getSharedPreferences(PREFS_NAME, MODE_PRIVATE).edit()
            .putBoolean(KEY_SHADER_INDICATOR, false)
            .apply();
        renderModal();
        Toast.makeText(this,
            tr("Opções restauradas para o preset ") + tr(detectedGpuPreset.tierLabel) + tr(" (toque em Salvar para gravar)."),
            Toast.LENGTH_SHORT).show();
    }

    private void refreshValidationAndConfig() {
        if (gameRoot == null || gameRoot.isEmpty()) {
            installValid = false;
            lastInstallMsg = tr("Nenhuma pasta selecionada.");
            updateHomeStatusText();
            updateLoadButtonCounter();
            return;
        }
        persistGameRoot(gameRoot);
        if (!hasAllStorageAccess()) {
            installValid = false;
            lastInstallMsg = tr("Permissão de acesso a todos os arquivos pendente.");
            updateHomeStatusText();
            return;
        }

        String error = GameImage.validationError(gameRoot);
        String res = error.isEmpty() ? nativeValidateAndEnsureWorkspace(gameRoot) : ("0|0|0|0|" + error);
        String[] parts = res.split("\\|", 5);
        installValid = parts.length > 0 && "1".equals(parts[0]);
        lastInstallMsg = parts.length >= 5 ? parts[4] : res;

        if (installValid) {
            File cfgFile = new File(gameRoot, "SKYRECOM/Recomp/Config/launcher.cfg");
            SharedPreferences spCfg = getSharedPreferences(PREFS_NAME, MODE_PRIVATE);
            boolean pendingPreset = spCfg.getBoolean(KEY_PENDING_ONBOARDING_PRESET, false);
            boolean isFreshWorkspace = !cfgFile.isFile() || cfgFile.length() < 8;

            int[] c = nativeLoadConfig(gameRoot, physicalW, physicalH);
            if (c != null && c.length >= 33) {
                cfgQuality = c[0]; cfgAspect = c[1]; cfgRes = c[2]; cfgAniso = c[3];
                cfgFxaa = c[4]; cfgFps = c[5]; cfgVsync = 0;
                cfgTexQ = c[7]; cfgRadial = c[8]; cfgShadow = c[9]; cfgDecal = c[10];
                cfgWLand = c[11]; cfgWTree = c[12]; cfgWObj = c[13]; cfgWSky = c[14];
                cfgFadeObj = c[15]; cfgFadeAct = c[16]; cfgFadeGrass = c[17];
                cfgFadeSpec = c[18]; cfgFadeLight = c[19]; cfgFadeItem = c[20];
                cfgDistDetail = c[21]; cfgObjDetailFade = c[22];
                /* c[23] = dlc_present mask, c[24] = dlc_enabled mask */
                cfgDlcMask = c[24];
                activeRenderW = c[25]; activeRenderH = c[26];
                cfgMalvyrHud = readMalvyrHudFromConfOnly(gameRoot);
                cfgSkipBink = c[28];
                cfgCustomW = c[29]; cfgCustomH = c[30];
                cfgMalvyrAsync = c[31]; cfgStretch = c[32];
                cfgUltrawideFix = (c.length >= 34) ? c[33] : 1;
                cfgUgrids = (c.length >= 35 && c[34] == 3) ? 3 : 5;
            }
            /* Fresh workspace (no launcher.cfg yet) OR deferred onboarding preset:
             * ALWAYS apply & persist the auto-detected GPU/RAM preset instead of falling back to hardcoded defaults! */
            if (isFreshWorkspace || pendingPreset) {
                if (detectedGpuPreset == null) detectedGpuPreset = GpuPresetDetector.detect(this);
                applyGpuPresetProfile(detectedGpuPreset);
                int chosenFps = spCfg.getInt(KEY_PENDING_ONBOARDING_FPS, 60);
                cfgFps = (chosenFps == 30 || chosenFps == 45 || chosenFps == 60) ? chosenFps : 60;
                cfgVsync = 0;
                saveCurrentSettings(false);
                if (pendingPreset) {
                    spCfg.edit().putBoolean(KEY_PENDING_ONBOARDING_PRESET, false).apply();
                }
            }
            try {
                String gl = nativeGetGameLanguage(gameRoot);
                if (gl != null && !gl.trim().isEmpty()) pendingGameLang = gl.trim().toUpperCase(Locale.US);
            } catch (Throwable ignored) {}
            final String rootAsync = gameRoot;
            launcherIoExecutor.execute(() -> {
                ModManager mm = new ModManager(rootAsync);
                final List<ModManager.ModEntry> fm = mm.loadMods();
                final List<ModManager.PluginEntry> fp = mm.loadPlugins();
                final boolean fSkse = hasSkse173Installed(rootAsync);
                runOnUiThread(() -> {
                    cachedMods = fm;
                    cachedPlugins = fp;
                    syncDlcMaskFromPlugins(fp);
                    cachedSkseAvailable = fSkse;
                    if ("mods".equals(currentModal)) renderModal();
                });
            });
        }
        updateLoadButtonCounter();
        updateHomeStatusText();
        if (currentModal != null) renderModal();
    }

    private boolean saveCurrentSettings(boolean showToast) {
        if (gameRoot.isEmpty() || !installValid) {
            if (showToast) Toast.makeText(this, tr("Selecione uma pasta válida do Skyrim LE primeiro."), Toast.LENGTH_SHORT).show();
            return false;
        }
        commitCustomResolutionInputs();
        /* Flush pending INI editor changes BEFORE applying launcher config so launcher settings ALWAYS prevail */
        String flushedIniKey = null;
        if (iniEditorDirty && iniEditorLoadedKey != null && !iniEditorLoadedKey.isEmpty()) {
            if (etIniEditor != null) {
                iniEditorBuffer = etIniEditor.getText().toString();
            }
            if (writeIniContentRaw(iniEditorLoadedKey, iniEditorBuffer)) {
                flushedIniKey = iniEditorLoadedKey;
            }
            iniEditorDirty = false;
        }
        /* Keep cfgDlcMask strictly synchronized with plugins.txt (ModManager Plugins tab = single source of truth)
         * so clicking JOGAR or saving graphics options NEVER overwrites/unchecks user DLCs. */
        if (cachedPlugins != null && !cachedPlugins.isEmpty()) {
            syncDlcMaskFromPlugins(cachedPlugins);
        } else {
            File plFile = new File(gameRoot, "SKYRECOM/AppData/Local/Skyrim/plugins.txt");
            if (plFile.isFile() && plFile.length() > 0) {
                try {
                    syncDlcMaskFromPlugins(new ModManager(gameRoot).loadPlugins());
                } catch (Throwable ignored) {}
            }
        }
        /* Preserve user-edited config-file-only keys (malvyr.hud, telemetry.perCore, telemetry.watts)
         * before nativeSaveAndApplyConfig regenerates malvyr9.conf. */
        final String savedConfHud = readRawConfKey(gameRoot, "malvyr.hud");
        final String savedConfPerCore = readRawConfKey(gameRoot, "telemetry.perCore");
        final String savedConfWatts = readRawConfKey(gameRoot, "telemetry.watts");
        cfgVsync = 0; /* VSync is permanently OFF and hidden from launcher */
        int effectiveHud = readMalvyrHudFromConfOnly(gameRoot);
        int effectiveUltrawide = (isUltrawideFixAllowed() && cfgUltrawideFix != 0) ? 1 : 0;
        int[] params = new int[]{
            cfgQuality, cfgAspect, cfgRes, cfgAniso,
            cfgFxaa, cfgFps, 0,
            cfgTexQ, cfgRadial, cfgShadow, cfgDecal,
            cfgWLand, cfgWTree, cfgWObj, cfgWSky,
            cfgFadeObj, cfgFadeAct, cfgFadeGrass, cfgFadeSpec, cfgFadeLight, cfgFadeItem,
            cfgDistDetail, cfgObjDetailFade,
            cfgDlcMask, effectiveHud, cfgSkipBink, cfgCustomW, cfgCustomH, cfgMalvyrAsync,
            cfgStretch, effectiveUltrawide, cfgUgrids
        };
        String err = nativeSaveAndApplyConfig(gameRoot, physicalW, physicalH, params);
        if (!err.isEmpty()) {
            if (showToast) Toast.makeText(this, tr("Erro ao salvar: ") + err, Toast.LENGTH_LONG).show();
            return false;
        }
        applyMalvyrConfOverrides(gameRoot, savedConfHud, savedConfPerCore, savedConfWatts);
        if (pendingGameLang != null && !pendingGameLang.isEmpty()) {
            try { nativeSetGameLanguage(gameRoot, pendingGameLang); } catch (Throwable ignored) {}
        }
        if (flushedIniKey != null) {
            loadIniEditorContent(flushedIniKey, true);
        }
        int[] reloaded = nativeLoadConfig(gameRoot, physicalW, physicalH);
        if (reloaded != null && reloaded.length >= 33) {
            activeRenderW = reloaded[25];
            activeRenderH = reloaded[26];
            cfgCustomW = reloaded[29];
            cfgCustomH = reloaded[30];
            cfgStretch = reloaded[32];
            if (reloaded.length >= 34) cfgUltrawideFix = reloaded[33];
            if (reloaded.length >= 35) cfgUgrids = (reloaded[34] == 3) ? 3 : 5;
        }
        updateHomeStatusText();
        if (showToast) {
            if ("options".equals(currentModal)) renderModal();
            Toast.makeText(this,
                tr("Configurações salvas") + " (" + activeRenderW + "×" + activeRenderH + ", " + cfgFps + " FPS).",
                Toast.LENGTH_SHORT).show();
        }
        return true;
    }

    private int computeAutoVramLimitMb() {
        try {
            android.app.ActivityManager am = (android.app.ActivityManager) getSystemService(ACTIVITY_SERVICE);
            if (am != null) {
                android.app.ActivityManager.MemoryInfo mi = new android.app.ActivityManager.MemoryInfo();
                am.getMemoryInfo(mi);
                long gb = mi.totalMem / (1024L * 1024L * 1024L);
                if (gb <= 6L)  return 1024;
                if (gb <= 8L)  return 1536;
                if (gb <= 12L) return 2048;
                return 2560;
            }
        } catch (Throwable ignored) {}
        return 1536;
    }

    private int getEffectiveVramLimitMb() {
        int sel = getSharedPreferences(PREFS_NAME, MODE_PRIVATE).getInt("malvyr_vram_limit_mb", 0);
        return (sel > 0) ? sel : computeAutoVramLimitMb();
    }

    private int getSelectedMaxTexDim() {
        return getSharedPreferences(PREFS_NAME, MODE_PRIVATE).getInt("tex_max_dim", 1024);
    }

    private int getSelectedPostSharpenPct() {
        return getSharedPreferences(PREFS_NAME, MODE_PRIVATE).getInt("malvyr_post_sharpen", 40);
    }

    private String getSelectedPostSharpenMode() {
        String s = getSharedPreferences(PREFS_NAME, MODE_PRIVATE).getString("malvyr_post_sharpen_mode", "classic");
        return "adaptive".equals(s) ? "adaptive" : "classic";
    }

    private int getSelectedPostSmaaLevel() {
        SharedPreferences prefs = getSharedPreferences(PREFS_NAME, MODE_PRIVATE);
        if (prefs.contains("malvyr_post_smaa_level")) {
            return Math.max(0, Math.min(2, prefs.getInt("malvyr_post_smaa_level", 0)));
        }
        return prefs.getBoolean("malvyr_post_smaa", false) ? 1 : 0;
    }

    private String getSelectedPostUpscalerMode() {
        String s = getSharedPreferences(PREFS_NAME, MODE_PRIVATE).getString("malvyr_post_upscaler", "off");
        if ("balanced".equals(s) || "quality".equals(s)) return s;
        return "off";
    }

    private int getSelectedPostUpscalerIdx() {
        String s = getSelectedPostUpscalerMode();
        if ("balanced".equals(s)) return 1;
        if ("quality".equals(s)) return 2;
        return 0;
    }

    private String getSelectedPostColorProfile() {
        String s = getSharedPreferences(PREFS_NAME, MODE_PRIVATE).getString("malvyr_post_color_profile", "cool");
        return (s == null || s.isEmpty()) ? "cool" : s;
    }

    private int getSelectedAudioAmpLevel() {
        return 0; /* Audio amplifier removed; native 1.0x FAudio gain */
    }

    private boolean isShaderIndicatorEnabled() {
        return getSharedPreferences(PREFS_NAME, MODE_PRIVATE).getBoolean(KEY_SHADER_INDICATOR, false);
    }

    private int getLargeFontLevel() {
        SharedPreferences sp = getSharedPreferences(PREFS_NAME, MODE_PRIVATE);
        if (sp.contains(KEY_LARGE_FONT_LEVEL)) {
            int lvl = sp.getInt(KEY_LARGE_FONT_LEVEL, 0);
            return Math.max(0, Math.min(2, lvl));
        }
        return sp.getBoolean(KEY_LARGE_FONTS, false) ? 1 : 0;
    }

    private boolean isLargeFontsEnabled() {
        return getLargeFontLevel() > 0;
    }

    private static String upsertConfKey(String txt, String key, String value) {
        String regex = "(?m)^" + java.util.regex.Pattern.quote(key) + "\\s*=\\s*[^\\r\\n]*";
        if (java.util.regex.Pattern.compile(regex).matcher(txt).find()) {
            return txt.replaceAll(regex, key + " = " + value);
        }
        if (!txt.endsWith("\n")) txt = txt + "\n";
        return txt + key + " = " + value + "\n";
    }

    private String getSelectedGfxBackend() {
        return "malvyr9";
    }

    private boolean isMalvyrTraceUnsupportedEnabled() {
        return false; /* Trace D3D9 debug option removed from launcher */
    }

    private String getSelectedBcnMode() {
        String s = getSharedPreferences(PREFS_NAME, MODE_PRIVATE).getString(KEY_MALVYR_MTE_MODE, "mte_auto");
        if ("mte_on_cpu".equals(s)) return "mte_on";
        if (s != null) {
            for (String k : BCN_MODE_KEYS) {
                if (k.equals(s)) return s;
            }
        }
        return "mte_auto";
    }

    private int getSelectedBcnCacheMb() {
        return 0; /* Cache limit removed from launcher: unlimited by default */
    }

    private String getShaderStateDirForDriver(String driverId) {
        if (gameRoot == null || gameRoot.isEmpty()) return "";
        if (driverId == null || driverId.isEmpty() || GpuDriverManager.SYSTEM_DRIVER_ID.equals(driverId)) {
            return gameRoot + "/SKYRECOM/Recomp/Cache/malvyr9_state";
        }
        return gameRoot + "/SKYRECOM/Recomp/Cache/malvyr9_state_drv_" + driverId;
    }

    private String getShaderStateDirForSelectedDriver() {
        GpuDriverManager.DriverInfo drv = GpuDriverManager.getSelectedDriver(this);
        String drvId = (drv != null && drv.id != null) ? drv.id : GpuDriverManager.SYSTEM_DRIVER_ID;
        return getShaderStateDirForDriver(drvId);
    }

    private void clearDriverCacheById(String driverId, boolean preservePrewarm) {
        File cacheDir = getCacheDir();
        boolean isSys = (driverId == null || driverId.isEmpty() || GpuDriverManager.SYSTEM_DRIVER_ID.equals(driverId));
        if (isSys) {
            deleteRecursive(new File(cacheDir, "malvyr9_bcn"));
            if (gameRoot != null && !gameRoot.isEmpty()) {
                File stDir = new File(gameRoot + "/SKYRECOM/Recomp/Cache/malvyr9_state");
                if (preservePrewarm) {
                    clearStateDirPreservingPrewarm(stDir);
                    ensurePrewarmSeed(stDir.getAbsolutePath());
                } else {
                    deleteRecursive(stDir);
                }
                deleteRecursive(new File(gameRoot + "/SKYRECOM/Recomp/Cache/malvyr9_bcn"));
            }
        } else if ("__legacy_custom__".equals(driverId)) {
            deleteRecursive(new File(cacheDir, "malvyr9_bcn_custom"));
            deleteRecursive(new File(cacheDir, "malvyr9_bcn_mesa"));
            if (gameRoot != null && !gameRoot.isEmpty()) {
                deleteRecursive(new File(gameRoot + "/SKYRECOM/Recomp/Cache/malvyr9_state_custom"));
            }
        } else {
            deleteRecursive(new File(cacheDir, "malvyr9_bcn_drv_" + driverId));
            deleteRecursive(new File(cacheDir, "malvyr9_bcn_mesa_" + driverId));
            if (gameRoot != null && !gameRoot.isEmpty()) {
                File stDir = new File(gameRoot + "/SKYRECOM/Recomp/Cache/malvyr9_state_drv_" + driverId);
                if (preservePrewarm) {
                    clearStateDirPreservingPrewarm(stDir);
                    ensurePrewarmSeed(stDir.getAbsolutePath());
                } else {
                    deleteRecursive(stDir);
                }
            }
        }
    }

    private static long dirSizeBytes(File f) {
        if (f == null || !f.exists()) return 0L;
        if (f.isFile()) return f.length();
        long sum = 0L;
        File[] list = f.listFiles();
        if (list != null) {
            for (File child : list) sum += dirSizeBytes(child);
        }
        return sum;
    }

    private static void deleteRecursive(File f) {
        if (f == null || !f.exists()) return;
        if (f.isDirectory()) {
            File[] list = f.listFiles();
            if (list != null) {
                for (File child : list) deleteRecursive(child);
            }
        }
        try { f.delete(); } catch (Throwable ignored) {}
    }

    private void ensureMigratedCacheDirs() {
        /* All caches now use canonical malvyr9_* directories directly. */
    }

    private long computeShaderCacheSizeBytes() {
        ensureMigratedCacheDirs();
        long total = 0L;
        if (gameRoot != null && !gameRoot.isEmpty()) {
            File cacheRoot = new File(gameRoot + "/SKYRECOM/Recomp/Cache");
            File[] kids = cacheRoot.listFiles();
            if (kids != null) {
                for (File f : kids) {
                    String n = f.getName();
                    if ("malvyr9_state".equals(n) || "malvyr9_state_custom".equals(n) || n.startsWith("malvyr9_state_drv_")) {
                        total += dirSizeBytes(f);
                    }
                }
            }
        }
        return total;
    }

    private long computeBcnCacheSizeBytes() {
        ensureMigratedCacheDirs();
        long total = 0L;
        File cacheDir = getCacheDir();
        File[] kids = cacheDir != null ? cacheDir.listFiles() : null;
        if (kids != null) {
            for (File f : kids) {
                String n = f.getName();
                if (n.startsWith("malvyr9_bcn")) {
                    total += dirSizeBytes(f);
                }
            }
        }
        if (gameRoot != null && !gameRoot.isEmpty()) {
            total += dirSizeBytes(new File(gameRoot + "/SKYRECOM/Recomp/Cache/malvyr9_bcn"));
        }
        return total;
    }

    private long computeGraphicsCacheSizeBytes() {
        return computeShaderCacheSizeBytes() + computeBcnCacheSizeBytes();
    }

    /** Pre-compiles Skyrim LE D3D9 shaders into the currently selected driver's isolated cache folder
     *  with a live Nordic progress bar dialog and safe cancellation (preserves compiled progress). */
    private void startPrecompileAllShadersDialog() {
        if (gameRoot == null || gameRoot.isEmpty()) {
            Toast.makeText(this, tr("Selecione primeiro a pasta do Skyrim."), Toast.LENGTH_SHORT).show();
            return;
        }
        File bsa = new File(gameRoot + "/Data/Skyrim - Shaders.bsa");
        if (!bsa.isFile()) {
            Toast.makeText(this, tr("Skyrim - Shaders.bsa não encontrado em Data/."), Toast.LENGTH_LONG).show();
            return;
        }
        ensureMigratedCacheDirs();
        final String stateDir = getShaderStateDirForSelectedDriver();
        ensurePrewarmSeed(stateDir);

        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(20), dp(16), dp(20), dp(12));
        box.setBackgroundColor(theme.panelBg);

        TextView titleTv = new TextView(this);
        titleTv.setText(tr("Compilando Shaders do Skyrim (MALVYR 9)"));
        titleTv.setTextColor(theme.text);
        titleTv.setTextSize(15f);
        titleTv.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        box.addView(titleTv);

        TextView statusTv = new TextView(this);
        statusTv.setText(tr("Lendo BSAs (Skyrim, Update, DLCs) e preparando compiladores paralelos..."));
        statusTv.setTextColor(theme.muted);
        statusTv.setTextSize(12.5f);
        LinearLayout.LayoutParams stLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        stLp.topMargin = dp(8);
        box.addView(statusTv, stLp);

        ProgressBar pb = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        pb.setIndeterminate(true);
        pb.setMax(100);
        LinearLayout.LayoutParams pbLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(18));
        pbLp.topMargin = dp(12);
        box.addView(pb, pbLp);

        TextView detailTv = new TextView(this);
        detailTv.setText(tr("O progresso já compilado é salvo mesmo se você cancelar."));
        detailTv.setTextColor(theme.muted);
        detailTv.setTextSize(11f);
        LinearLayout.LayoutParams dtLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        dtLp.topMargin = dp(8);
        box.addView(detailTv, dtLp);

        final boolean[] finished = { false };
        final AlertDialog dlg = new AlertDialog.Builder(this)
            .setView(box)
            .setCancelable(false)
            .setNegativeButton(tr("Cancelar"), null)
            .create();
        dlg.show();
        Button cancelBtn = dlg.getButton(AlertDialog.BUTTON_NEGATIVE);
        if (cancelBtn != null) {
            cancelBtn.setOnClickListener(v -> {
                if (!finished[0]) {
                    cancelBtn.setEnabled(false);
                    statusTv.setText(tr("Cancelando e salvando progresso compilado..."));
                    try { nativeCancelPrecompileShaders(); } catch (Throwable ignored) {}
                } else {
                    dlg.dismiss();
                }
            });
        }

        new Thread(() -> {
            final int[] lastStats = { 0, 0, 0, 0 };
            int rc = -1;
            try {
                rc = nativePrecompileAllShaders(gameRoot, stateDir, (done, total, compiledNew, skippedCached) -> {
                    lastStats[0] = done;
                    lastStats[1] = total;
                    lastStats[2] = compiledNew;
                    lastStats[3] = skippedCached;
                    runOnUiThread(() -> {
                        if (!dlg.isShowing()) return;
                        if (total > 0) {
                            pb.setIndeterminate(false);
                            pb.setMax(total);
                            pb.setProgress(Math.min(done, total));
                            int pct = (int) ((done * 100L) / total);
                            statusTv.setText(String.format(Locale.US, "%d / %d (%d%%)", done, total, pct));
                            detailTv.setText(String.format(Locale.US,
                                tr("Compilados agora: %d  |  Já em cache: %d"), compiledNew, skippedCached));
                        }
                    });
                });
            } catch (Throwable t) {
                Log.e(TAG, "Shader precompile failed", t);
                rc = -99;
            }
            final int finalRc = rc;
            runOnUiThread(() -> {
                finished[0] = true;
                if (dlg.isShowing()) dlg.dismiss();
                renderModal();
                if (finalRc == 0) {
                    Toast.makeText(MainActivity.this,
                        String.format(Locale.US, tr("Shaders compilados com sucesso! (%d novos, %d em cache)"),
                            lastStats[2], lastStats[3]),
                        Toast.LENGTH_LONG).show();
                } else if (finalRc == 1) {
                    Toast.makeText(MainActivity.this,
                        String.format(Locale.US, tr("Compilação interrompida. Progresso salvo (%d novos, %d em cache)."),
                            lastStats[2], lastStats[3]),
                        Toast.LENGTH_LONG).show();
                } else {
                    Toast.makeText(MainActivity.this,
                        tr("Falha ao pré-compilar shaders (código ") + finalRc + ").",
                        Toast.LENGTH_LONG).show();
                }
            });
        }, "ShaderPrecompile").start();
    }

    /** Invalidates custom-driver-specific binary shader & BCn caches on custom driver switch,
     *  while preserving driver-independent SPIR-V & prewarm caches so pipelines recompile immediately. */
    private void clearCustomDriverBinaryCaches() {
        File cacheDir = getCacheDir();
        deleteRecursive(new File(cacheDir, "malvyr9_bcn_custom"));
        deleteRecursive(new File(cacheDir, "malvyr9_bcn_mesa"));
        if (gameRoot != null && !gameRoot.isEmpty()) {
            File m9PipeBin = new File(gameRoot + "/SKYRECOM/Recomp/Cache/malvyr9_state_custom/malvyr9_vk_pipeline.bin");
            try { if (m9PipeBin.exists()) m9PipeBin.delete(); } catch (Throwable ignored) {}
        }
    }

    /** Lazily unpacks bundled open-source Microsoft STL (Apache-2.0 with LLVM Exception)
     *  x86-32 runtime DLLs (msvcp140*.dll) into filesDir/win32_oss/ and exports
     *  SKYRECOM_BUNDLED_WIN32_DIR so pe_dll_loader loads them strictly on demand. */
    private void ensureBundledWin32OssRuntime() {
        try {
            File dir = new File(getFilesDir(), "win32_oss");
            if (!dir.exists()) dir.mkdirs();
            String stamp = "";
            try {
                android.content.pm.PackageInfo pi = getPackageManager().getPackageInfo(getPackageName(), 0);
                if (pi != null) stamp = pi.versionCode + ":" + pi.lastUpdateTime;
            } catch (Throwable ignored) {}
            File stampFile = new File(dir, ".stamp");
            boolean stampMatch = false;
            if (!stamp.isEmpty() && stampFile.isFile()) {
                try (java.io.BufferedReader br = new java.io.BufferedReader(new java.io.FileReader(stampFile))) {
                    stampMatch = stamp.equals(br.readLine());
                } catch (Throwable ignored) {}
            }
            if (!stampMatch) {
                String[] names = getAssets().list("win32_oss");
                if (names != null) {
                    byte[] buf = new byte[16384];
                    for (String name : names) {
                        if (name == null || name.isEmpty()) continue;
                        File dst = new File(dir, name);
                        File tmp = new File(dir, name + ".tmp");
                        try (java.io.InputStream in = getAssets().open("win32_oss/" + name);
                             java.io.FileOutputStream out = new java.io.FileOutputStream(tmp)) {
                            int n;
                            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
                            out.flush();
                        }
                        if (dst.exists()) dst.delete();
                        if (!tmp.renameTo(dst)) tmp.delete();
                    }
                }
                if (!stamp.isEmpty()) {
                    try (java.io.FileWriter fw = new java.io.FileWriter(stampFile)) {
                        fw.write(stamp);
                    } catch (Throwable ignored) {}
                }
            }
            android.system.Os.setenv("SKYRECOM_BUNDLED_WIN32_DIR", dir.getAbsolutePath(), true);
        } catch (Throwable ignored) {}
    }

    /** Seeds driver-independent pipeline prewarm recipes (pure 64-bit hashes + Vulkan state enums,
     *  zero game assets) from APK assets/malvyr9_prewarm_seed.bin when not yet present on disk. */
    private void ensurePrewarmSeed(String stateDir) {
        if (stateDir == null || stateDir.isEmpty()) return;
        try {
            File dir = new File(stateDir);
            if (!dir.exists()) dir.mkdirs();
            File dst = new File(dir, "malvyr9_prewarm_v2.bin");
            if (dst.isFile() && dst.length() >= 64L) return;
            File tmp = new File(dir, "malvyr9_prewarm_v2.bin.seedtmp");
            try (java.io.InputStream in = getAssets().open("malvyr9_prewarm_seed.bin");
                 java.io.FileOutputStream out = new java.io.FileOutputStream(tmp)) {
                byte[] buf = new byte[16384];
                int n;
                while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
                out.flush();
            }
            if (!tmp.renameTo(dst)) {
                tmp.delete();
            }
        } catch (Throwable ignored) {}
    }

    /** Deletes binary caches inside a state directory while preserving malvyr9_prewarm_v2.bin
     *  so learned pipeline recipes remain available for Launcher Phase-2 precompilation. */
    private void clearStateDirPreservingPrewarm(File dir) {
        if (dir == null || !dir.isDirectory()) return;
        File[] children = dir.listFiles();
        if (children == null) return;
        for (File f : children) {
            if ("malvyr9_prewarm_v2.bin".equals(f.getName())) continue;
            deleteRecursive(f);
        }
    }

    private static final class DriverCacheRow {
        final String driverId;
        final String label;
        final long bytes;
        DriverCacheRow(String driverId, String label, long bytes) {
            this.driverId = driverId;
            this.label = label;
            this.bytes = bytes;
        }
    }

    private List<DriverCacheRow> collectPerDriverCaches() {
        ensureMigratedCacheDirs();
        List<DriverCacheRow> out = new ArrayList<>();
        java.util.LinkedHashMap<String, String> knownLabels = new java.util.LinkedHashMap<>();
        knownLabels.put(GpuDriverManager.SYSTEM_DRIVER_ID, GpuDriverManager.SYSTEM_DRIVER_NAME);
        for (GpuDriverManager.DriverInfo d : GpuDriverManager.listDrivers(this)) {
            if (d.id != null && !d.id.isEmpty()) knownLabels.put(d.id, d.displayLabel());
        }
        File cacheDir = getCacheDir();

        /* 1. System driver cache */
        long sysBytes = 0L;
        if (gameRoot != null && !gameRoot.isEmpty()) {
            sysBytes += dirSizeBytes(new File(gameRoot + "/SKYRECOM/Recomp/Cache/malvyr9_state"));
            sysBytes += dirSizeBytes(new File(gameRoot + "/SKYRECOM/Recomp/Cache/malvyr9_bcn"));
        }
        sysBytes += dirSizeBytes(new File(cacheDir, "malvyr9_bcn"));
        out.add(new DriverCacheRow(GpuDriverManager.SYSTEM_DRIVER_ID, GpuDriverManager.SYSTEM_DRIVER_NAME, sysBytes));

        /* 2. Installed & on-disk per-driver caches (malvyr9_state_drv_<id> + malvyr9_bcn_drv_<id>) */
        java.util.LinkedHashSet<String> customIds = new java.util.LinkedHashSet<>();
        for (String id : knownLabels.keySet()) {
            if (!id.isEmpty()) customIds.add(id);
        }
        if (gameRoot != null && !gameRoot.isEmpty()) {
            File[] kids = new File(gameRoot + "/SKYRECOM/Recomp/Cache").listFiles();
            if (kids != null) {
                for (File f : kids) {
                    if (f.getName().startsWith("malvyr9_state_drv_")) {
                        customIds.add(f.getName().substring("malvyr9_state_drv_".length()));
                    }
                }
            }
        }
        for (String id : customIds) {
            long b = 0L;
            if (gameRoot != null && !gameRoot.isEmpty()) {
                b += dirSizeBytes(new File(gameRoot + "/SKYRECOM/Recomp/Cache/malvyr9_state_drv_" + id));
            }
            b += dirSizeBytes(new File(cacheDir, "malvyr9_bcn_drv_" + id));
            b += dirSizeBytes(new File(cacheDir, "malvyr9_bcn_mesa_" + id));
            String lbl = knownLabels.containsKey(id) ? knownLabels.get(id) : id;
            out.add(new DriverCacheRow(id, lbl, b));
        }

        /* 3. Legacy shared custom cache if still present on disk */
        long legBytes = dirSizeBytes(new File(cacheDir, "malvyr9_bcn_custom"))
            + dirSizeBytes(new File(cacheDir, "malvyr9_bcn_mesa"));
        if (gameRoot != null && !gameRoot.isEmpty()) {
            legBytes += dirSizeBytes(new File(gameRoot + "/SKYRECOM/Recomp/Cache/malvyr9_state_custom"));
        }
        if (legBytes > 0L) {
            out.add(new DriverCacheRow("__legacy_custom__", "Custom (Legado)", legBytes));
        }
        return out;
    }

    private void confirmAndClearGraphicsCache() {
        final List<DriverCacheRow> rows = collectPerDriverCaches();
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(16), dp(14), dp(16), dp(10));
        box.setBackgroundColor(theme.panelBg);

        TextView titleTv = new TextView(this);
        titleTv.setText(tr("Limpar Shaders por Driver"));
        titleTv.setTextColor(theme.text);
        titleTv.setTextSize(15f);
        titleTv.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        LinearLayout.LayoutParams tlp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        tlp.bottomMargin = dp(8);
        box.addView(titleTv, tlp);

        final AlertDialog[] dlgRef = { null };
        ScrollView sv = new ScrollView(this);
        LinearLayout listCol = new LinearLayout(this);
        listCol.setOrientation(LinearLayout.VERTICAL);

        int nonEmptyCount = 0;
        for (DriverCacheRow r : rows) {
            if (r.bytes > 0L) nonEmptyCount++;
            LinearLayout row = new LinearLayout(this);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setBackground(theme.rowCardBg(this, false));
            row.setPadding(dp(10), dp(7), dp(10), dp(7));
            LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            rlp.bottomMargin = dp(6);

            LinearLayout info = new LinearLayout(this);
            info.setOrientation(LinearLayout.VERTICAL);
            TextView nameTv = new TextView(this);
            nameTv.setText(tr(r.label));
            nameTv.setTextColor(theme.text);
            nameTv.setTextSize(12.5f);
            nameTv.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
            info.addView(nameTv);

            TextView szTv = new TextView(this);
            szTv.setText(String.format(Locale.US, "%.1f MB", r.bytes / (1024.0 * 1024.0)));
            szTv.setTextColor(theme.muted);
            szTv.setTextSize(11f);
            info.addView(szTv);
            row.addView(info, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

            Button btnClr = theme.makeActionButton(this, "Limpar", false, r.bytes > 0L);
            btnClr.setEnabled(r.bytes > 0L);
            btnClr.setAlpha(r.bytes > 0L ? 1f : 0.4f);
            btnClr.setOnClickListener(v -> {
                clearDriverCacheById(r.driverId, true);
                Toast.makeText(this, tr("Cache de shaders limpo para: ") + tr(r.label), Toast.LENGTH_SHORT).show();
                if (dlgRef[0] != null && dlgRef[0].isShowing()) dlgRef[0].dismiss();
                renderModal();
            });
            row.addView(btnClr);
            listCol.addView(row, rlp);
        }
        sv.addView(listCol);
        box.addView(sv, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        AlertDialog.Builder b = new AlertDialog.Builder(this)
            .setView(box)
            .setNegativeButton(tr("Fechar"), null);
        if (nonEmptyCount > 1) {
            b.setNeutralButton(tr("Limpar Todos"), (d, w) -> {
                for (DriverCacheRow r : rows) {
                    clearDriverCacheById(r.driverId, true);
                }
                Toast.makeText(this, LauncherI18n.t(this, "Cache gráfico limpo com sucesso."), Toast.LENGTH_SHORT).show();
                renderModal();
            });
        }
        dlgRef[0] = b.create();
        dlgRef[0].show();
    }

    private String readRawConfKey(String root, String wantKey) {
        if (root == null || root.isEmpty() || wantKey == null) return null;
        File conf = new File(root + "/SKYRECOM/Recomp/malvyr9.conf");
        if (!conf.isFile()) return null;
        try {
            byte[] raw = new byte[(int) Math.min(conf.length(), 65536L)];
            try (FileInputStream fis = new FileInputStream(conf)) {
                int n = fis.read(raw);
                if (n > 0) {
                    String txt = new String(raw, 0, n, StandardCharsets.UTF_8);
                    String targetLow = wantKey.toLowerCase(Locale.US);
                    for (String line : txt.split("\n")) {
                        String t = line.trim();
                        if (t.startsWith("#") || t.isEmpty()) continue;
                        int eq = t.indexOf('=');
                        if (eq <= 0) continue;
                        if (t.substring(0, eq).trim().toLowerCase(Locale.US).equals(targetLow)) {
                            return t.substring(eq + 1).trim();
                        }
                    }
                }
            }
        } catch (Throwable ignored) {}
        return null;
    }

    private int readMalvyrHudFromConfOnly(String root) {
        String v = readRawConfKey(root, "malvyr.hud");
        if (v == null || v.isEmpty()) return 0;
        String lo = v.toLowerCase(Locale.US);
        if ("0".equals(lo) || "off".equals(lo) || "false".equals(lo) || "none".equals(lo)) return 0;
        if ("2".equals(lo) || "full".equals(lo) || "all".equals(lo)) return 2;
        return 1;
    }

    private void applyMalvyrConfOverrides(String root) {
        applyMalvyrConfOverrides(root,
            readRawConfKey(root, "malvyr.hud"),
            readRawConfKey(root, "telemetry.perCore"),
            readRawConfKey(root, "telemetry.watts"));
    }

    private void applyMalvyrConfOverrides(String root, String preservedHud, String preservedPerCore, String preservedWatts) {
        if (root == null || root.isEmpty()) return;
        File conf = new File(root + "/SKYRECOM/Recomp/malvyr9.conf");
        if (!conf.isFile()) return;
        try {
            byte[] raw = new byte[(int) conf.length()];
            try (FileInputStream fis = new FileInputStream(conf)) {
                int off = 0, n;
                while (off < raw.length && (n = fis.read(raw, off, raw.length - off)) > 0) off += n;
            }
            String txt = new String(raw, StandardCharsets.UTF_8);
            String bcnMode = getSelectedBcnMode();
            String mteMode = "automatic";
            if ("mte_on".equals(bcnMode)) {
                mteMode = "on";
            } else if ("off".equals(bcnMode)) {
                mteMode = "off";
            }
            txt = upsertConfKey(txt, "malvyr.presentInterval", "0");
            txt = upsertConfKey(txt, "malvyr.mteMode", mteMode);
            txt = upsertConfKey(txt, "malvyr.evictManagedOnUnlock", "True");
            txt = upsertConfKey(txt, "malvyr.maxAvailableMemory", String.valueOf(getEffectiveVramLimitMb()));
            txt = upsertConfKey(txt, "malvyr.postSharpen", String.valueOf(getSelectedPostSharpenPct()));
            txt = upsertConfKey(txt, "malvyr.postSharpenMode", getSelectedPostSharpenMode());
            String upMode = getSelectedPostUpscalerMode();
            txt = upsertConfKey(txt, "malvyr.postUpscaler", upMode);
            int smaaOut = ("off".equals(upMode) && cfgFxaa == 0) ? getSelectedPostSmaaLevel() : 0;
            txt = upsertConfKey(txt, "malvyr.postSmaa", String.valueOf(smaaOut));
            txt = upsertConfKey(txt, "malvyr.postColorProfile", getSelectedPostColorProfile());
            /* Config-file-only advanced overlays: preserve manual values in malvyr9.conf without clobbering */
            txt = upsertConfKey(txt, "malvyr.hud", (preservedHud != null && !preservedHud.isEmpty()) ? preservedHud : "0");
            if (preservedPerCore != null && !preservedPerCore.isEmpty()) {
                txt = upsertConfKey(txt, "telemetry.perCore", preservedPerCore);
            } else if (!txt.contains("telemetry.perCore")) {
                if (!txt.endsWith("\n")) txt = txt + "\n";
                txt = txt + "# telemetry.perCore = 0\n";
            }
            if (preservedWatts != null && !preservedWatts.isEmpty()) {
                txt = upsertConfKey(txt, "telemetry.watts", preservedWatts);
            } else if (!txt.contains("telemetry.watts")) {
                if (!txt.endsWith("\n")) txt = txt + "\n";
                txt = txt + "# telemetry.watts = 0\n";
            }
            try (FileOutputStream fos = new FileOutputStream(conf)) {
                fos.write(txt.getBytes(StandardCharsets.UTF_8));
            }
        } catch (Throwable ignored) {}
    }

    private void runPreLaunchShaderWarmupThenStart(final Intent launchIntent, final String stateDir) {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(20), dp(16), dp(20), dp(12));
        box.setBackgroundColor(theme.panelBg);

        TextView titleTv = new TextView(this);
        titleTv.setText(tr("Preparando Shaders..."));
        titleTv.setTextColor(theme.text);
        titleTv.setTextSize(15f);
        titleTv.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        box.addView(titleTv);

        TextView statusTv = new TextView(this);
        statusTv.setText(tr("Verificando e aquecendo cache de shaders para iniciar o jogo..."));
        statusTv.setTextColor(theme.muted);
        statusTv.setTextSize(12f);
        LinearLayout.LayoutParams stLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        stLp.topMargin = dp(8);
        box.addView(statusTv, stLp);

        ProgressBar pb = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        pb.setIndeterminate(true);
        pb.setMax(100);
        LinearLayout.LayoutParams pbLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(16));
        pbLp.topMargin = dp(10);
        box.addView(pb, pbLp);

        final boolean[] launched = { false };
        final AlertDialog dlg = new AlertDialog.Builder(this)
            .setView(box)
            .setCancelable(false)
            .setNegativeButton(tr("Pular"), null)
            .create();
        dlg.show();

        Button skipBtn = dlg.getButton(AlertDialog.BUTTON_NEGATIVE);
        if (skipBtn != null) {
            skipBtn.setOnClickListener(v -> {
                skipBtn.setEnabled(false);
                try { nativeCancelPrecompileShaders(); } catch (Throwable ignored) {}
            });
        }

        new Thread(() -> {
            try {
                nativePrecompileAllShaders(gameRoot, stateDir, (done, total, compiledNew, skippedCached) -> {
                    runOnUiThread(() -> {
                        if (!dlg.isShowing()) return;
                        if (total > 0) {
                            pb.setIndeterminate(false);
                            pb.setMax(total);
                            pb.setProgress(Math.min(done, total));
                            int pct = (int) ((done * 100L) / total);
                            statusTv.setText(String.format(Locale.US, "%d / %d (%d%%)", done, total, pct));
                        }
                    });
                });
            } catch (Throwable t) {
                Log.w(TAG, "Pre-launch shader warmup skipped: " + t.getMessage());
            }
            runOnUiThread(() -> {
                if (dlg.isShowing()) dlg.dismiss();
                if (!launched[0]) {
                    launched[0] = true;
                    startActivity(launchIntent);
                }
            });
        }, "PreLaunchShaderWarmup").start();
    }

    private void launchEngineSurfaceInternal(boolean stage1Only, boolean allowWinMain, String loadSave) {
        launchEngineSurfaceInternal(stage1Only, allowWinMain, loadSave, null, false);
    }

    private void launchEngineSurfaceInternal(boolean stage1Only, boolean allowWinMain, String loadSave,
                                             EssSaveParser.SaveEntry saveMeta, boolean loadSaveForce) {
        if (!stage1Only && !saveCurrentSettings(false)) {
            activeOptTab = "geral";
            openModal("options");
            return;
        }
        if (gameRoot.isEmpty()) {
            activeOptTab = "geral";
            openModal("options");
            return;
        }
        String mode = stage1Only ? "stage1" : (allowWinMain ? "winmain" : "bootstrap");
        ensureMigratedCacheDirs();
        final String activeStateDir = getShaderStateDirForSelectedDriver();
        ensurePrewarmSeed(activeStateDir);
        ensureBundledWin32OssRuntime();
        Intent intent = new Intent(this, SkyrimSDLActivity.class);
        intent.putExtra("game_root", gameRoot);
        intent.putExtra("skyrecom_mode", mode);
        intent.putExtra("render_w", activeRenderW);
        intent.putExtra("render_h", activeRenderH);
        intent.putExtra("max_tex_dim", getSelectedMaxTexDim());
        intent.putExtra("bcn_cache_mb", 0);
        intent.putExtra("gfx_backend", getSelectedGfxBackend());
        intent.putExtra("malvyr_trace_unsupported", false);
        intent.putExtra("audio_amp", 0);
        intent.putExtra("stretch_to_screen", cfgStretch != 0 ? 1 : 0);
        intent.putExtra("ultrawide_fix", (isUltrawideFixAllowed() && cfgUltrawideFix != 0) ? 1 : 0);
        intent.putExtra("use_monotonic_clock",
            getSharedPreferences(PREFS_NAME, MODE_PRIVATE).getBoolean("use_monotonic_clock", true));
        intent.putExtra("ram_saver_enabled", isRamSaverEnabled());
        intent.putExtra("show_shader_indicator", isShaderIndicatorEnabled());
        int largeFontLvl = getLargeFontLevel();
        intent.putExtra("large_fonts_enabled", largeFontLvl > 0);
        intent.putExtra("large_fonts_level", largeFontLvl);
        intent.putExtra("touch_map_enabled", false);
        intent.putExtra("is_neve_theme", theme != null && theme.isNeve);
        if (loadSave != null && !loadSave.isEmpty()) {
            intent.putExtra("load_save", loadSave);
            intent.putExtra("load_save_force", loadSaveForce);
            if (saveMeta != null) {
                String title = (saveMeta.playerName != null && !saveMeta.playerName.isEmpty())
                    ? (saveMeta.playerName + "  •  " + tr("Nv.") + " " + saveMeta.playerLevel) : loadSave;
                intent.putExtra("load_save_title", title);
                intent.putExtra("load_save_loc", saveMeta.playerLocation != null ? saveMeta.playerLocation : "");
                if (saveMeta.file != null) {
                    intent.putExtra("load_save_file", saveMeta.file.getAbsolutePath());
                }
            }
        }
        /* Automatically run the fast shader warmup / incremental check before every Play or Load Save.
         * For Load Save: run inline inside SkyrimSDLActivity's own Load Game progress bar (zero extra popup!). */
        File shadersBsa = new File(gameRoot + "/Data/Skyrim - Shaders.bsa");
        boolean isLoadSave = (loadSave != null && !loadSave.isEmpty());
        if (allowWinMain && !stage1Only && shadersBsa.isFile()) {
            if (isLoadSave) {
                intent.putExtra("precompile_state_dir", activeStateDir);
                startActivity(intent);
            } else {
                runPreLaunchShaderWarmupThenStart(intent, activeStateDir);
            }
        } else {
            startActivity(intent);
        }
    }

    private String tr(String s) {
        return LauncherI18n.t(this, s);
    }

    private String resolveAppVersionLabel() {
        try {
            android.content.pm.PackageInfo pi = getPackageManager().getPackageInfo(getPackageName(), 0);
            if (pi != null && pi.versionName != null && !pi.versionName.isEmpty()) {
                return pi.versionName.startsWith("v") || pi.versionName.startsWith("V")
                    ? pi.versionName : ("v" + pi.versionName);
            }
        } catch (Throwable ignored) {}
        return "v1.3 r3";
    }

    private boolean isTouchMapEnabled() {
        return getSharedPreferences(PREFS_NAME, MODE_PRIVATE).getBoolean(KEY_TOUCH_MAP, true);
    }

    private void showLanguagePickerDialog() {
        final String[] codes = LauncherI18n.CODES;
        final String[] labels = LauncherI18n.DISPLAY_NAMES;
        String cur = LauncherI18n.getCode(this);
        int sel = 0;
        for (int i = 0; i < codes.length; i++) if (codes[i].equals(cur)) sel = i;
        new AlertDialog.Builder(this)
            .setTitle(tr("Idioma do Launcher"))
            .setSingleChoiceItems(labels, sel, (dlg, which) -> {
                if (which >= 0 && which < codes.length) {
                    LauncherI18n.setCode(this, codes[which]);
                    refreshHomeLanguageLabels();
                    if (currentModal != null) renderModal();
                }
                dlg.dismiss();
            })
            .setNegativeButton(tr("CANCELAR"), null)
            .show();
    }

    private void refreshHomeLanguageLabels() {
        if (btnLangSwitch != null) btnLangSwitch.setText(LauncherI18n.getCode(this));
        if (btnMainPlay != null) btnMainPlay.setText(tr("JOGAR"));
        if (btnMainOptions != null) btnMainOptions.setText(tr("OPÇÕES"));
        if (btnMainMods != null) btnMainMods.setText(tr("MODS"));
        if (btnCredits != null) btnCredits.setText(tr("CRÉDITOS"));
        updateLoadButtonCounter();
        updateHomeStatusText();
    }

    /**
     * Discovers all installed Skyrim LE languages in <gameRoot>/Data/ by scanning:
     *   1. Loose Data/Strings/Skyrim_<LANG>.STRINGS
     *   2. Loose Data/Interface/Translate_<LANG>.txt
     *   3. BSA v104 file-name tables of Skyrim - Interface.bsa, Update.bsa, Skyrim - Misc.bsa
     */
    private List<String> discoverGameLanguages(String root) {
        java.util.LinkedHashSet<String> found = new java.util.LinkedHashSet<>();
        if (pendingGameLang != null && !pendingGameLang.trim().isEmpty()) {
            found.add(pendingGameLang.trim().toUpperCase(Locale.US));
        }
        if (root != null && !root.isEmpty()) {
            File dataDir = new File(root, "Data");
            scanLooseLangDir(new File(dataDir, "Strings"), "skyrim_", ".strings", found);
            scanLooseLangDir(new File(dataDir, "Interface"), "translate_", ".txt", found);
            for (String bsaName : new String[]{ "Skyrim - Interface.bsa", "Update.bsa", "Skyrim - Misc.bsa" }) {
                scanBsaLanguages(new File(dataDir, bsaName), found);
            }
        }
        if (found.isEmpty()) found.add("ENGLISH");
        List<String> list = new ArrayList<>(found);
        java.util.Collections.sort(list);
        return list;
    }

    private static void scanLooseLangDir(File dir, String prefix, String suffix, java.util.Set<String> out) {
        if (dir == null || !dir.isDirectory()) return;
        File[] files = dir.listFiles();
        if (files == null) return;
        for (File f : files) {
            if (!f.isFile()) continue;
            extractLangToken(f.getName(), prefix, suffix, out);
        }
    }

    private static void extractLangToken(String name, String prefix, String suffix, java.util.Set<String> out) {
        String lo = name.toLowerCase(Locale.US);
        if (lo.startsWith(prefix) && lo.endsWith(suffix)) {
            String lang = name.substring(prefix.length(), name.length() - suffix.length()).trim().toUpperCase(Locale.US);
            if (!lang.isEmpty() && lang.length() <= 24 && lang.matches("[A-Z_]+")) {
                out.add(lang);
            }
        }
    }

    private static void scanBsaLanguages(File bsaFile, java.util.Set<String> out) {
        if (bsaFile == null || !bsaFile.isFile() || bsaFile.length() < 64) return;
        try (java.io.RandomAccessFile raf = new java.io.RandomAccessFile(bsaFile, "r")) {
            byte[] hdr = new byte[36];
            if (raf.read(hdr) != 36) return;
            if (hdr[0] != 'B' || hdr[1] != 'S' || hdr[2] != 'A' || hdr[3] != 0) return;
            java.nio.ByteBuffer bb = java.nio.ByteBuffer.wrap(hdr).order(java.nio.ByteOrder.LITTLE_ENDIAN);
            int off = bb.getInt(8);
            int folderCnt = bb.getInt(16);
            int totalFolderLen = bb.getInt(24);
            int totalFileLen = bb.getInt(28);
            if (folderCnt <= 0 || folderCnt > 8192 || totalFileLen <= 0 || totalFileLen > (4 << 20)) return;
            long fileNamesOffset = (long) off + (long) folderCnt * 16L + (long) totalFolderLen + (long) bb.getInt(20) * 16L + (long) folderCnt;
            if (fileNamesOffset <= 0 || fileNamesOffset + totalFileLen > bsaFile.length()) return;
            raf.seek(fileNamesOffset);
            byte[] block = new byte[totalFileLen];
            raf.readFully(block);
            int start = 0;
            for (int i = 0; i < block.length; i++) {
                if (block[i] == 0) {
                    if (i > start) {
                        String nm = new String(block, start, i - start, java.nio.charset.StandardCharsets.ISO_8859_1);
                        extractLangToken(nm, "skyrim_", ".strings", out);
                        extractLangToken(nm, "translate_", ".txt", out);
                    }
                    start = i + 1;
                }
            }
        } catch (Throwable ignored) {}
    }

    private void updateLoadButtonCounter() {
        final String rootSnap = gameRoot;
        final boolean hasPerm = hasAllStorageAccess();
        if (!hasPerm || rootSnap == null || rootSnap.isEmpty()) {
            if (btnMainLoad != null) btnMainLoad.setText(tr("LOAD") + " (0)");
            return;
        }
        launcherIoExecutor.execute(() -> {
            final int count = EssSaveParser.countSaves(rootSnap);
            runOnUiThread(() -> {
                if (btnMainLoad != null) btnMainLoad.setText(tr("LOAD") + " (" + count + ")");
            });
        });
    }

    private void updateHomeStatusText() {
        if (tvHomeStatus == null) return;
        if (installValid) {
            tvHomeStatus.setTextColor(theme.isNeve ? 0xFF1E293B : 0xFFE2E8F0);
            tvHomeStatus.setText(tr("Pronto") + " • " + activeRenderW + "×" + activeRenderH + " • " + cfgFps + " FPS");
        } else {
            tvHomeStatus.setTextColor(theme.danger);
            tvHomeStatus.setText("⚠ " + tr(lastInstallMsg));
        }
    }

    /* =========================================================================
     * Physical Gamepad Live Test + Storage & Activity Results
     * ========================================================================= */

    private void refreshPhysicalGamepadList() {
        if (tvPhysPadStatus == null) return;
        PhysicalControllerManager.getInstance().syncNow(this);
        List<PhysicalControllerManager.NativeSlotInfo> nativePads =
            PhysicalControllerManager.getInstance().getNativeConnectedControllers();
        List<PhysicalGamepadMapper.ControllerInfo> androidPads =
            PhysicalControllerManager.getInstance().listAllAcceptedControllers();

        boolean hasKb = false, hasMouse = false;
        for (int id : InputDevice.getDeviceIds()) {
            InputDevice dev = InputDevice.getDevice(id);
            if (dev == null) continue;
            int src = dev.getSources();
            if (!dev.isVirtual() && dev.getKeyboardType() == InputDevice.KEYBOARD_TYPE_ALPHABETIC) {
                hasKb = true;
            }
            if ((src & InputDevice.SOURCE_MOUSE) == InputDevice.SOURCE_MOUSE) {
                hasMouse = true;
            }
        }

        StringBuilder sb = new StringBuilder();
        if (!nativePads.isEmpty()) {
            List<String> labels = new ArrayList<>();
            for (PhysicalControllerManager.NativeSlotInfo ns : nativePads) {
                String badge = (ns.theme == 1) ? "PlayStation → Xbox"
                    : (ns.theme == 2) ? "NS → Xbox" : "Xbox";
                labels.add((ns.isPrimary ? "★ [XInput 0] " : "") + ns.name + " [" + tr(badge) + "]");
            }
            sb.append(tr("Ativo no Motor:")).append(" ").append(String.join(" | ", labels));
            tvPhysPadStatus.setTextColor(theme.activeGreen);
        } else if (!androidPads.isEmpty()) {
            sb.append(tr("Detectado no Android (aguardando sincronia nativa): "))
              .append(androidPads.get(0).name);
            tvPhysPadStatus.setTextColor(0xFFF59E0B);
        } else {
            sb.append(tr("Nenhum controle físico conectado."));
            tvPhysPadStatus.setTextColor(theme.muted);
        }
        if (hasKb || hasMouse) {
            sb.append("  •  ").append(tr("Periféricos:")).append(" ");
            if (hasKb) sb.append(tr("Teclado Físico OK"));
            if (hasKb && hasMouse) sb.append(" + ");
            if (hasMouse) sb.append(tr("Mouse Físico OK"));
        }
        tvPhysPadStatus.setText(sb.toString());
    }

    private void updateLiveXInputTesterText(String prefix) {
        if (tvPhysPadLiveInput == null) return;
        int[] xi = PhysicalControllerManager.getInstance().pollLiveXInputState();
        String btns = PhysicalGamepadMapper.formatXInputButtons(xi[2]);
        int ltPct = Math.round((xi[3] / 255.0f) * 100.0f);
        int rtPct = Math.round((xi[4] / 255.0f) * 100.0f);
        float lx = xi[5] / 32767.0f;
        float ly = xi[6] / 32767.0f;
        float rx = xi[7] / 32767.0f;
        float ry = xi[8] / 32767.0f;
        String status = (xi[0] != 0 && xi[1] != 0) ? "XInput OK" : "XInput OFF";
        tvPhysPadLiveInput.setText(String.format(Locale.US,
            "%s [%s]  %s %s  |  L(%.2f, %.2f) R(%.2f, %.2f) LT=%d%% RT=%d%%",
            prefix, status, tr("Botões:"), btns, lx, ly, rx, ry, ltPct, rtPct));
        tvPhysPadLiveInput.setTextColor((xi[0] != 0 && xi[1] != 0) ? theme.frost : 0xFFF59E0B);
    }

    private boolean handlePhysicalMapperKeyEvent(KeyEvent ev) {
        if (tvPhysPadLiveInput == null) return false;
        InputDevice dev = ev.getDevice();
        if (dev == null && ev.getDeviceId() > 0) dev = InputDevice.getDevice(ev.getDeviceId());
        boolean explicitPadKey = KeyEvent.isGamepadButton(ev.getKeyCode())
            || PhysicalGamepadMapper.isLinuxGamepadScanCode(ev.getScanCode());
        if ((PhysicalControllerManager.getInstance().isAcceptedGamepad(dev) || (dev != null && !dev.isVirtual() && explicitPadKey))
                && (PhysicalControllerManager.isGamepadKeyEvent(ev)
                    || ev.getKeyCode() == KeyEvent.KEYCODE_BACK
                    || ev.getKeyCode() == KeyEvent.KEYCODE_ESCAPE
                    || ev.getKeyCode() == KeyEvent.KEYCODE_MENU
                    || ev.getKeyCode() == KeyEvent.KEYCODE_MEDIA_RECORD
                    || ev.getKeyCode() == KeyEvent.KEYCODE_SYSRQ
                    || ev.getKeyCode() == KeyEvent.KEYCODE_SEARCH
                    || ev.getKeyCode() == KeyEvent.KEYCODE_EXPLORER
                    || ev.getKeyCode() == KeyEvent.KEYCODE_BOOKMARK
                    || ev.getKeyCode() == KeyEvent.KEYCODE_ASSIST)) {
            boolean isPs = PhysicalGamepadMapper.isPlayStationDevice(dev.getVendorId(), dev.getName());
            int slot = PhysicalGamepadMapper.resolveLogicalSlot(ev, isPs);
            if (ev.getAction() == KeyEvent.ACTION_DOWN && pendingRemapActionIdx >= 0 && slot >= 0) {
                int targetMask = PhysicalGamepadMapper.XBOX_ACTION_MASKS[pendingRemapActionIdx];
                String actLabel = PhysicalGamepadMapper.XBOX_ACTION_LABELS[pendingRemapActionIdx];
                PhysicalGamepadMapper.bindSourceSlotToAction(this, slot, targetMask);
                pendingRemapActionIdx = -1;
                Toast.makeText(this,
                    actLabel + " ← " + PhysicalGamepadMapper.SOURCE_SLOT_LABELS[slot],
                    Toast.LENGTH_SHORT).show();
                if (physMapperRebuild != null) physMapperRebuild.run();
                return true;
            }
            /* Route through the EXACT same PhysicalControllerManager -> input.c -> XInputGetState(0) path Skyrim uses */
            PhysicalControllerManager.getInstance().handleKeyEvent(ev);
            updateLiveXInputTesterText(KeyEvent.keyCodeToString(ev.getKeyCode()));
            refreshPhysicalGamepadList();
            return true;
        }
        return false;
    }

    private boolean handlePhysicalMapperMotionEvent(MotionEvent ev) {
        if (tvPhysPadLiveInput == null) return false;
        InputDevice dev = ev.getDevice();
        if (dev == null && ev.getDeviceId() > 0) dev = InputDevice.getDevice(ev.getDeviceId());
        if (PhysicalControllerManager.getInstance().isAcceptedGamepad(dev)) {
            if (pendingRemapActionIdx >= 0) {
                float lt = Math.max(ev.getAxisValue(MotionEvent.AXIS_LTRIGGER), ev.getAxisValue(MotionEvent.AXIS_BRAKE));
                float rt = Math.max(ev.getAxisValue(MotionEvent.AXIS_RTRIGGER), ev.getAxisValue(MotionEvent.AXIS_GAS));
                float hatX = ev.getAxisValue(MotionEvent.AXIS_HAT_X);
                float hatY = ev.getAxisValue(MotionEvent.AXIS_HAT_Y);
                int capSlot = -1;
                if (lt > 0.65f) capSlot = 14;
                else if (rt > 0.65f) capSlot = 15;
                else if (hatY < -0.65f) capSlot = 10;
                else if (hatY > 0.65f) capSlot = 11;
                else if (hatX < -0.65f) capSlot = 12;
                else if (hatX > 0.65f) capSlot = 13;
                if (capSlot >= 0) {
                    int targetMask = PhysicalGamepadMapper.XBOX_ACTION_MASKS[pendingRemapActionIdx];
                    String actLabel = PhysicalGamepadMapper.XBOX_ACTION_LABELS[pendingRemapActionIdx];
                    PhysicalGamepadMapper.bindSourceSlotToAction(this, capSlot, targetMask);
                    pendingRemapActionIdx = -1;
                    Toast.makeText(this,
                        actLabel + " ← " + PhysicalGamepadMapper.SOURCE_SLOT_LABELS[capSlot],
                        Toast.LENGTH_SHORT).show();
                    if (physMapperRebuild != null) physMapperRebuild.run();
                    return true;
                }
            }
            if (PhysicalControllerManager.getInstance().handleGenericMotionEvent(ev)) {
                updateLiveXInputTesterText(tr("Analógicos"));
                refreshPhysicalGamepadList();
                return true;
            }
        }
        return false;
    }

    @Override
    public boolean dispatchTouchEvent(MotionEvent ev) {
        if (ev != null && ev.getActionMasked() == MotionEvent.ACTION_DOWN && launcherGamepadNavActive) {
            launcherGamepadNavActive = false;
            clearLauncherFocusRing();
        }
        return super.dispatchTouchEvent(ev);
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent ev) {
        if (physMapperDialog != null && physMapperDialog.isShowing() && handlePhysicalMapperKeyEvent(ev)) {
            return true;
        }
        if (handleLauncherGamepadKeyEvent(ev)) {
            return true;
        }
        return super.dispatchKeyEvent(ev);
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent ev) {
        if (physMapperDialog != null && physMapperDialog.isShowing() && handlePhysicalMapperMotionEvent(ev)) {
            return true;
        }
        if (handleLauncherGamepadMotionEvent(ev)) {
            return true;
        }
        return super.dispatchGenericMotionEvent(ev);
    }

    /* =========================================================================
     * Lightweight Event-Driven Launcher Gamepad Navigation (Zero Polling)
     * Completely isolated from gameplay XInput / PhysicalControllerManager.
     * ========================================================================= */

    private int detectConnectedLauncherPadTheme() {
        try {
            List<PhysicalGamepadMapper.ControllerInfo> pads =
                PhysicalControllerManager.getInstance().listAllAcceptedControllers();
            if (pads == null || pads.isEmpty()) return -1;
            return PhysicalGamepadMapper.getConnectedPrimaryIconThemeHint(this);
        } catch (Throwable ignored) {
            return -1;
        }
    }

    private void refreshLauncherGamepadHints(boolean decorateButtons) {
        refreshLauncherGamepadHints(decorateButtons, -2);
    }

    private void refreshLauncherGamepadHints(boolean decorateButtons, int explicitTheme) {
        int themeHint = (explicitTheme >= -1) ? explicitTheme : detectConnectedLauncherPadTheme();
        launcherGamepadThemeHint = themeHint;
        boolean connected = (themeHint >= 0);

        if (tvHomeGamepadHints != null) {
            if (connected && currentModal == null) {
                tvHomeGamepadHints.setText("A/✕ " + tr("Confirmar") + "   •   D-Pad " + tr("Navegar"));
                tvHomeGamepadHints.setVisibility(View.VISIBLE);
            } else {
                tvHomeGamepadHints.setVisibility(View.GONE);
            }
        }

        if (tvModalGamepadHints != null) {
            if (!connected || currentModal == null) {
                tvModalGamepadHints.setVisibility(View.GONE);
            } else {
                boolean hasSubTabs = (modalSubTabsBar != null && modalSubTabsBar.getVisibility() == View.VISIBLE);
                StringBuilder sb = new StringBuilder();
                sb.append("A/✕ ").append(tr("Confirmar"));
                if ("options".equals(currentModal)) {
                    sb.append("   •   X/□ ").append(tr("Salvar"));
                    sb.append("   •   Y/△ ").append(tr("Padrão"));
                    sb.append("   •   B/○ ").append(tr("Voltar"));
                    sb.append("   •   LT/RT ").append(tr("Abas"));
                    if (hasSubTabs) {
                        sb.append("   •   LB/RB ").append(tr("Sub-abas"));
                    }
                } else if ("mods".equals(currentModal)) {
                    if ("mods".equals(activeModsTab)) {
                        if (modsMultiSelect) {
                            sb.append("   •   X/□ ").append(tr("Ativar"));
                            sb.append("   •   Y/△ ").append(tr("Desativar"));
                            sb.append("   •   L3 ").append(tr("Sel. Todos"));
                            sb.append("   •   R3 ").append(tr("Excluir"));
                            sb.append("   •   B/○ ").append(tr("Cancelar"));
                        } else {
                            sb.append("   •   X/□ ").append(tr("Instalar"));
                            sb.append("   •   Y/△ ").append(tr("Lista de Mods"));
                            if (!cachedSkseAvailable && installValid) {
                                sb.append("   •   L3 ").append(tr("Instalar SKSE"));
                            } else {
                                sb.append("   •   L3 ").append(tr("Atualizar"));
                            }
                            sb.append("   •   R3 ").append(tr("Multiseleção"));
                            sb.append("   •   LT/RT ").append(tr("Abas"));
                            sb.append("   •   B/○ ").append(tr("Voltar"));
                        }
                    } else if ("animations".equals(activeModsTab)) {
                        sb.append("   •   X/□ ").append(tr("Gerar Animações"));
                        sb.append("   •   L3 ").append(tr("Atualizar"));
                        sb.append("   •   LT/RT ").append(tr("Abas"));
                        sb.append("   •   B/○ ").append(tr("Voltar"));
                    } else {
                        sb.append("   •   X/□ ").append(tr("Lista de Mods"));
                        sb.append("   •   L3 ").append(tr("Atualizar"));
                        sb.append("   •   LT/RT ").append(tr("Abas"));
                        sb.append("   •   B/○ ").append(tr("Voltar"));
                    }
                } else if ("load".equals(currentModal)) {
                    if (!loadMultiSelect) {
                        sb.append("   •   X/□ ").append(tr("Carregar"));
                    }
                    sb.append("   •   Y/△ ").append(tr("Excluir"));
                    sb.append("   •   L3 ").append(tr("Importar Save"));
                    sb.append("   •   R3 ").append(tr("Multiseleção"));
                    sb.append("   •   B/○ ").append(loadMultiSelect ? tr("Cancelar") : tr("Voltar"));
                } else {
                    sb.append("   •   B/○ ").append(tr("Voltar"));
                }
                tvModalGamepadHints.setText(sb.toString());
                tvModalGamepadHints.setVisibility(View.VISIBLE);
            }
        }
    }

    private GradientDrawable getLauncherFocusRing() {
        if (launcherFocusRing == null) {
            launcherFocusRing = new GradientDrawable();
            launcherFocusRing.setColor(0x00000000);
            launcherFocusRing.setStroke(dp(2.2f), theme != null ? theme.frost : 0xFF67E8F9);
            launcherFocusRing.setCornerRadius(dp(4f));
        }
        return launcherFocusRing;
    }

    private void clearLauncherFocusRing() {
        if (lastFocusRingView != null) {
            if (lastFocusRingView.getForeground() == launcherFocusRing) {
                lastFocusRingView.setForeground(null);
            }
            lastFocusRingView = null;
        }
    }

    private void updateLauncherFocusRing(View oldFocus, View newFocus) {
        if (oldFocus != null && oldFocus.getForeground() == launcherFocusRing) {
            oldFocus.setForeground(null);
        }
        if (lastFocusRingView != null && lastFocusRingView != newFocus && lastFocusRingView.getForeground() == launcherFocusRing) {
            lastFocusRingView.setForeground(null);
        }
        lastFocusRingView = null;
        if (!launcherGamepadNavActive || newFocus == null) return;
        newFocus.setForeground(getLauncherFocusRing());
        lastFocusRingView = newFocus;
        if (currentModal != null && modalBodyScroll != null && isDescendantOf(newFocus, modalBodyContainer)) {
            scrollFocusViewIntoModalScroll(newFocus);
        }
    }

    private View findTopLevelRowInModalBody(View child) {
        if (child == null || modalBodyContainer == null) return null;
        View cur = child;
        while (cur != null) {
            android.view.ViewParent p = cur.getParent();
            if (p == modalBodyContainer) return cur;
            cur = (p instanceof View) ? (View) p : null;
        }
        return null;
    }

    private void scrollFocusViewIntoModalScroll(View target) {
        if (target == null || modalBodyScroll == null || modalBodyContainer == null) return;
        View row = findTopLevelRowInModalBody(target);
        View anchor = (row != null) ? row : target;
        Rect rect = new Rect(0, 0, anchor.getWidth(), anchor.getHeight());
        try {
            modalBodyContainer.offsetDescendantRectToMyCoords(anchor, rect);
        } catch (Throwable ignored) {
            rect.top = anchor.getTop();
            rect.bottom = anchor.getBottom();
        }
        int scrollY = modalBodyScroll.getScrollY();
        int viewH = modalBodyScroll.getHeight();
        if (viewH <= 0) return;
        int pad = dp(32);
        int maxScroll = Math.max(0, modalBodyContainer.getHeight() - viewH);
        if (rect.bottom + pad > scrollY + viewH) {
            int nextY = Math.min(maxScroll, rect.bottom + pad - viewH);
            modalBodyScroll.smoothScrollTo(0, nextY);
        } else if (rect.top - pad < scrollY) {
            int nextY = Math.max(0, rect.top - pad);
            modalBodyScroll.smoothScrollTo(0, nextY);
        }
    }

    private static boolean isDescendantOf(View child, View ancestor) {
        if (child == null || ancestor == null) return false;
        android.view.ViewParent p = child.getParent();
        while (p instanceof View) {
            if (p == ancestor) return true;
            p = p.getParent();
        }
        return false;
    }

    private void collectFocusableViews(View root, List<View> out) {
        if (root == null || root.getVisibility() != View.VISIBLE || !root.isEnabled()) return;
        if (root instanceof Button || root instanceof CheckBox || root instanceof Spinner
                || root instanceof SeekBar || root instanceof EditText) {
            out.add(root);
            return;
        }
        if (root.isClickable() && !(root instanceof ViewGroup && ((ViewGroup) root).getChildCount() > 0 && root == modalBackdrop)) {
            if (root != modalBackdrop && root != rootFrame && root != mainMenuLayer) {
                out.add(root);
                return;
            }
        }
        if (root instanceof ViewGroup) {
            ViewGroup vg = (ViewGroup) root;
            for (int i = 0; i < vg.getChildCount(); i++) {
                collectFocusableViews(vg.getChildAt(i), out);
            }
        }
    }

    private View getActiveLauncherFocusScope() {
        if (currentModal != null && modalBackdrop != null && modalBackdrop.getVisibility() == View.VISIBLE) {
            boolean isOnb = currentModal.startsWith("onboarding_");
            return isOnb ? modalBox : modalBodyContainer;
        }
        return mainMenuLayer;
    }

    private void ensureLauncherInitialFocus() {
        View scope = getActiveLauncherFocusScope();
        if (scope == null) return;
        View cur = getCurrentFocus();
        if (cur != null && isDescendantOf(cur, scope) && cur.getVisibility() == View.VISIBLE && cur.isEnabled()) {
            updateLauncherFocusRing(null, cur);
            return;
        }
        if (currentModal == null && btnMainPlay != null) {
            btnMainPlay.setFocusableInTouchMode(false);
            btnMainPlay.requestFocus();
            updateLauncherFocusRing(null, btnMainPlay);
            return;
        }
        List<View> items = new ArrayList<>();
        collectFocusableViews(modalBodyContainer != null ? modalBodyContainer : scope, items);
        if (items.isEmpty()) collectFocusableViews(scope, items);
        if (!items.isEmpty()) {
            View first = items.get(0);
            first.setFocusable(true);
            first.requestFocus();
            updateLauncherFocusRing(null, first);
        }
    }

    private boolean adjustFocusedSeekBar(int deltaDir) {
        View cur = getCurrentFocus();
        if (!(cur instanceof SeekBar)) return false;
        SeekBar sb = (SeekBar) cur;
        int max = sb.getMax();
        if (max <= 0) return false;
        int step = (max <= 20) ? 1 : Math.max(1, max / 20);
        sb.setKeyProgressIncrement(step);
        int kc = deltaDir > 0 ? KeyEvent.KEYCODE_DPAD_RIGHT : KeyEvent.KEYCODE_DPAD_LEFT;
        sb.onKeyDown(kc, new KeyEvent(KeyEvent.ACTION_DOWN, kc));
        return true;
    }

    private void moveLauncherFocus(int dir) {
        launcherGamepadNavActive = true;
        if ((dir == View.FOCUS_LEFT || dir == View.FOCUS_RIGHT) && adjustFocusedSeekBar(dir == View.FOCUS_RIGHT ? 1 : -1)) {
            return;
        }
        View scope = getActiveLauncherFocusScope();
        if (scope == null) return;
        View cur = getCurrentFocus();
        if (cur == null || !isDescendantOf(cur, scope) || cur.getVisibility() != View.VISIBLE) {
            ensureLauncherInitialFocus();
            return;
        }

        List<View> items = new ArrayList<>();
        collectFocusableViews(scope, items);
        if (items.isEmpty()) return;

        int idx = items.indexOf(cur);
        View target = null;

        if (currentModal != null && scope == modalBodyContainer && idx >= 0) {
            View curRow = findTopLevelRowInModalBody(cur);
            if (dir == View.FOCUS_LEFT || dir == View.FOCUS_RIGHT) {
                /* Move only between sibling controls inside the same row (never jump rows sideways) */
                int step = (dir == View.FOCUS_LEFT) ? -1 : 1;
                int probe = idx + step;
                if (probe >= 0 && probe < items.size() && findTopLevelRowInModalBody(items.get(probe)) == curRow) {
                    target = items.get(probe);
                } else {
                    return;
                }
            } else {
                /* UP / DOWN: step cleanly to the previous or next distinct row and auto-scroll */
                int step = (dir == View.FOCUS_UP) ? -1 : 1;
                int probe = idx + step;
                while (probe >= 0 && probe < items.size()
                        && curRow != null && findTopLevelRowInModalBody(items.get(probe)) == curRow) {
                    probe += step;
                }
                if (probe >= 0 && probe < items.size()) {
                    /* When moving UP into a multi-button row, land on its first control cleanly */
                    if (step < 0) {
                        View destRow = findTopLevelRowInModalBody(items.get(probe));
                        while (probe > 0 && destRow != null && findTopLevelRowInModalBody(items.get(probe - 1)) == destRow) {
                            probe--;
                        }
                    }
                    target = items.get(probe);
                } else {
                    /* Clamp at top/bottom of list instead of wrapping unexpectedly */
                    return;
                }
            }
        } else {
            /* Home screen or onboarding: clean linear navigation */
            int step = (dir == View.FOCUS_UP || dir == View.FOCUS_LEFT) ? -1 : 1;
            int targetIdx = (idx < 0) ? 0 : ((idx + step + items.size()) % items.size());
            target = items.get(targetIdx);
        }

        if (target != null) {
            target.setFocusable(true);
            target.requestFocus();
            updateLauncherFocusRing(cur, target);
        }
    }

    private void cycleLauncherModalTab(int delta) {
        if ("options".equals(currentModal)) {
            final String[] tabs = { "graficos", "controles", "na_tela", "geral", "ini" };
            int idx = 0;
            for (int i = 0; i < tabs.length; i++) if (tabs[i].equals(activeOptTab)) { idx = i; break; }
            activeOptTab = tabs[(idx + delta + tabs.length) % tabs.length];
            if ("ini".equals(activeOptTab)) loadIniEditorContent(activeIniSubTab, false);
            renderModal();
            modalBox.post(this::ensureLauncherInitialFocus);
        } else if ("mods".equals(currentModal)) {
            final String[] tabs = { "mods", "plugins", "animations" };
            int idx = 0;
            for (int i = 0; i < tabs.length; i++) if (tabs[i].equals(activeModsTab)) { idx = i; break; }
            activeModsTab = tabs[(idx + delta + tabs.length) % tabs.length];
            if (!"mods".equals(activeModsTab)) {
                modsMultiSelect = false;
                multiModIds.clear();
            }
            if ("animations".equals(activeModsTab) && cachedBehaviorScan == null && !behaviorScanLoading) {
                triggerBehaviorScanAsync();
            }
            renderModal();
            modalBox.post(this::ensureLauncherInitialFocus);
        }
    }

    private void cycleLauncherModalSubTab(int delta) {
        if (!"options".equals(currentModal)) return;
        if ("graficos".equals(activeOptTab)) {
            final String[] subs = { "graficos", "imagem", "desempenho" };
            int idx = 0;
            for (int i = 0; i < subs.length; i++) if (subs[i].equals(activeGfxSubTab)) { idx = i; break; }
            activeGfxSubTab = subs[(idx + delta + subs.length) % subs.length];
            renderModal();
            modalBox.post(this::ensureLauncherInitialFocus);
        } else if ("ini".equals(activeOptTab)) {
            activeIniSubTab = "skyrim".equals(activeIniSubTab) ? "prefs" : "skyrim";
            loadIniEditorContent(activeIniSubTab, true);
            renderModal();
            modalBox.post(this::ensureLauncherInitialFocus);
        }
    }

    private boolean isLauncherGamepadEventDevice(InputDevice dev, KeyEvent ev) {
        if (dev != null && dev.isVirtual()) return false;
        if (dev != null && PhysicalControllerManager.getInstance().isAcceptedGamepad(dev)) return true;
        if (ev != null) {
            int kc = ev.getKeyCode();
            if (KeyEvent.isGamepadButton(kc) || PhysicalGamepadMapper.isLinuxGamepadScanCode(ev.getScanCode())) {
                return true;
            }
            int src = ev.getSource();
            if ((src & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                    || (src & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK) {
                return true;
            }
        }
        return false;
    }

    private boolean handleLauncherGamepadKeyEvent(KeyEvent ev) {
        if (ev == null) return false;
        InputDevice dev = ev.getDevice();
        if (dev == null && ev.getDeviceId() > 0) dev = InputDevice.getDevice(ev.getDeviceId());
        if (!isLauncherGamepadEventDevice(dev, ev)) return false;

        /* Update detected controller theme from the exact controller sending input */
        if (dev != null) {
            int devTheme = PhysicalGamepadMapper.isPlayStationDevice(dev.getVendorId(), dev.getName())
                ? PhysicalGamepadMapper.THEME_PLAYSTATION
                : (PhysicalGamepadMapper.isNintendoDevice(dev.getVendorId(), dev.getName())
                    ? PhysicalGamepadMapper.THEME_NINTENDO : PhysicalGamepadMapper.THEME_XBOX);
            if (devTheme != launcherGamepadThemeHint) {
                refreshLauncherGamepadHints(true, devTheme);
            }
        }

        boolean isPs = (launcherGamepadThemeHint == PhysicalGamepadMapper.THEME_PLAYSTATION);
        int slot = PhysicalGamepadMapper.resolveLogicalSlot(ev, isPs);
        if (slot < 0) return false;

        int action = ev.getAction();
        if (action == KeyEvent.ACTION_UP) {
            if (slot == 14) launcherLtHeld = false;
            else if (slot == 15) launcherRtHeld = false;
            /* Consume matching UP for all launcher-handled gamepad buttons */
            return (slot <= 3 || slot == 6 || slot == 7 || slot == 8 || slot == 9 || (slot >= 10 && slot <= 15));
        }
        if (action != KeyEvent.ACTION_DOWN) return false;

        launcherGamepadNavActive = true;

        /* D-Pad navigation allows held repeat */
        if (slot == 10) { moveLauncherFocus(View.FOCUS_UP);    return true; }
        if (slot == 11) { moveLauncherFocus(View.FOCUS_DOWN);  return true; }
        if (slot == 12) { moveLauncherFocus(View.FOCUS_LEFT);  return true; }
        if (slot == 13) { moveLauncherFocus(View.FOCUS_RIGHT); return true; }

        /* Face & shoulder buttons fire once per press (ignore auto-repeat) */
        if (ev.getRepeatCount() > 0) return true;

        if (slot == 0) {
            /* Confirm (A / ✕) */
            View scope = getActiveLauncherFocusScope();
            View cur = getCurrentFocus();
            if (cur == null || !isDescendantOf(cur, scope) || cur.getVisibility() != View.VISIBLE) {
                ensureLauncherInitialFocus();
                return true;
            }
            if (cur.isEnabled()) {
                cur.performClick();
            }
            return true;
        }
        if (slot == 1) {
            /* Back (B / ○): exit active multiselect first, otherwise close modal / step back */
            if ("mods".equals(currentModal) && modsMultiSelect) {
                modsMultiSelect = false;
                multiModIds.clear();
                renderModal();
                modalBox.post(this::ensureLauncherInitialFocus);
                return true;
            }
            if ("load".equals(currentModal) && loadMultiSelect) {
                loadMultiSelect = false;
                multiSaveFiles.clear();
                renderModal();
                modalBox.post(this::ensureLauncherInitialFocus);
                return true;
            }
            if (currentModal != null) {
                onBackPressed();
            }
            return true;
        }
        if (slot == 2) {
            /* Apply / Save (X / □) */
            if (currentModal != null && activeFooterApplyBtn != null
                    && activeFooterApplyBtn.getVisibility() == View.VISIBLE && activeFooterApplyBtn.isEnabled()) {
                activeFooterApplyBtn.performClick();
                return true;
            }
            return true;
        }
        if (slot == 3) {
            /* Reset / Secondary Action (Y / △) */
            if (currentModal != null && activeFooterResetBtn != null
                    && activeFooterResetBtn.getVisibility() == View.VISIBLE && activeFooterResetBtn.isEnabled()) {
                activeFooterResetBtn.performClick();
                return true;
            }
            return true;
        }
        if (slot == 6) {
            /* L3: Importar Save (Load) / Instalar SKSE or Atualizar (Mods) / Sel. Todos (Multi) */
            if (currentModal != null && activeShortcutL3Btn != null
                    && activeShortcutL3Btn.getVisibility() == View.VISIBLE && activeShortcutL3Btn.isEnabled()) {
                activeShortcutL3Btn.performClick();
                return true;
            }
            return true;
        }
        if (slot == 7) {
            /* R3: Multiseleção (Load & Mods) / Excluir (Mods Multi) */
            if (currentModal != null && activeShortcutR3Btn != null
                    && activeShortcutR3Btn.getVisibility() == View.VISIBLE && activeShortcutR3Btn.isEnabled()) {
                activeShortcutR3Btn.performClick();
                return true;
            }
            return true;
        }
        /* LB/L1 & RB/R1 switch Sub-Tabs; LT/L2 & RT/R2 switch Main Tabs */
        if (slot == 8) { cycleLauncherModalSubTab(-1); return true; }
        if (slot == 9) { cycleLauncherModalSubTab(1);  return true; }
        if (slot == 14) {
            long now = android.os.SystemClock.uptimeMillis();
            if (!launcherLtHeld && (now - lastTabSwitchUptimeMs) >= 180L) {
                launcherLtHeld = true;
                lastTabSwitchUptimeMs = now;
                cycleLauncherModalTab(-1);
            }
            return true;
        }
        if (slot == 15) {
            long now = android.os.SystemClock.uptimeMillis();
            if (!launcherRtHeld && (now - lastTabSwitchUptimeMs) >= 180L) {
                launcherRtHeld = true;
                lastTabSwitchUptimeMs = now;
                cycleLauncherModalTab(1);
            }
            return true;
        }
        return false;
    }

    private boolean handleLauncherGamepadMotionEvent(MotionEvent ev) {
        if (ev == null || ev.getAction() != MotionEvent.ACTION_MOVE) return false;
        int src = ev.getSource();
        if ((src & InputDevice.SOURCE_JOYSTICK) != InputDevice.SOURCE_JOYSTICK
                && (src & InputDevice.SOURCE_GAMEPAD) != InputDevice.SOURCE_GAMEPAD) {
            return false;
        }
        InputDevice dev = ev.getDevice();
        if (dev == null && ev.getDeviceId() > 0) dev = InputDevice.getDevice(ev.getDeviceId());
        if (dev == null || dev.isVirtual()) return false;
        if (!PhysicalControllerManager.getInstance().isAcceptedGamepad(dev)) return false;

        /* Analog LT / RT (L2 / R2) edge-triggered Main Tab switching (deduplicated with digital L2/R2) */
        if (currentModal != null) {
            float lt = Math.max(ev.getAxisValue(MotionEvent.AXIS_LTRIGGER), ev.getAxisValue(MotionEvent.AXIS_BRAKE));
            float rt = Math.max(ev.getAxisValue(MotionEvent.AXIS_RTRIGGER), ev.getAxisValue(MotionEvent.AXIS_GAS));
            long nowT = android.os.SystemClock.uptimeMillis();
            if (lt > 0.65f) {
                if (!launcherLtHeld && (nowT - lastTabSwitchUptimeMs) >= 180L) {
                    launcherLtHeld = true;
                    lastTabSwitchUptimeMs = nowT;
                    launcherGamepadNavActive = true;
                    cycleLauncherModalTab(-1);
                    return true;
                }
            } else if (lt < 0.25f) {
                launcherLtHeld = false;
            }
            if (rt > 0.65f) {
                if (!launcherRtHeld && (nowT - lastTabSwitchUptimeMs) >= 180L) {
                    launcherRtHeld = true;
                    lastTabSwitchUptimeMs = nowT;
                    launcherGamepadNavActive = true;
                    cycleLauncherModalTab(1);
                    return true;
                }
            } else if (rt < 0.25f) {
                launcherRtHeld = false;
            }
        }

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
            lastStickNavDir = 0;
            return false;
        }

        long now = android.os.SystemClock.uptimeMillis();
        long delay = (dir == lastStickNavDir) ? 185L : 0L;
        if (now - lastStickNavUptimeMs >= delay) {
            lastStickNavDir = dir;
            lastStickNavUptimeMs = now;
            moveLauncherFocus(dir);
        }
        return true;
    }

    private void pickLauncherBackground() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("image/*");
        startActivityForResult(intent, REQ_PICK_LAUNCHER_BG);
    }

    private void pickGameFolder() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
        intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
        startActivityForResult(intent, REQ_PICK_FOLDER);
    }

    private void pickGpuDriverZip() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        intent.putExtra(Intent.EXTRA_MIME_TYPES, new String[]{"application/zip", "application/x-zip-compressed", "application/octet-stream"});
        startActivityForResult(intent, REQ_PICK_GPU_DRIVER_ZIP);
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (resultCode != RESULT_OK || data == null) return;
        if (requestCode == REQ_IMPORT_SAVE) {
            handleImportSavesResult(data);
            return;
        }
        if (data.getData() == null) return;
        Uri uri = data.getData();

        if (requestCode == REQ_PICK_FOLDER) {
            String docId = DocumentsContract.getTreeDocumentId(uri);
            String path = null;
            if (docId != null && docId.startsWith("primary:")) {
                path = "/storage/emulated/0/" + docId.substring("primary:".length());
            } else if (docId != null && docId.contains(":")) {
                String[] parts = docId.split(":", 2);
                path = "/storage/" + parts[0] + "/" + parts[1];
            }
            if (path != null) {
                gameRoot = path;
                refreshValidationAndConfig();
            }
        } else if (requestCode == REQ_PICK_GPU_DRIVER_ZIP) {
            GpuDriverManager.ImportResult res = GpuDriverManager.importZip(this, uri);
            if (res.ok) {
                Toast.makeText(this, res.message, Toast.LENGTH_LONG).show();
                if (currentModal != null) renderModal();
            } else {
                new AlertDialog.Builder(this).setTitle(tr("Falha ao Importar Driver GPU"))
                    .setMessage(res.message).setPositiveButton("OK", null).show();
            }
        } else if (requestCode == REQ_PICK_MOD_ARCHIVE) {
            handleSelectedModArchiveUri(uri);
        } else if (requestCode == REQ_PICK_SKSE_ARCHIVE) {
            handleSelectedSkseArchiveUri(uri);
        } else if (requestCode == REQ_EXPORT_MODLIST) {
            handleExportModListUri(uri);
        } else if (requestCode == REQ_IMPORT_MODLIST) {
            handleImportModListUri(uri);
        } else if (requestCode == REQ_IMPORT_INI) {
            handleImportIniUri(uri);
        } else if (requestCode == REQ_EXPORT_INI) {
            handleExportIniUri(uri);
        } else if (requestCode == REQ_PICK_LAUNCHER_BG) {
            final Uri bgUri = uri;
            launcherIoExecutor.execute(() -> {
                final boolean ok = LauncherTheme.saveCustomBgFromUri(MainActivity.this, bgUri);
                runOnUiThread(() -> {
                    if (ok) {
                        applyThemeToShell();
                        if (currentModal != null) renderModal();
                        Toast.makeText(MainActivity.this, tr("Plano de fundo do launcher atualizado!"), Toast.LENGTH_SHORT).show();
                    } else {
                        Toast.makeText(MainActivity.this, tr("Não foi possível carregar a imagem selecionada."), Toast.LENGTH_LONG).show();
                    }
                });
            });
        }
    }

    private String queryDisplayName(Uri uri) {
        try (Cursor c = getContentResolver().query(uri, new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst()) return c.getString(0);
        } catch (Exception ignored) {}
        return uri.getLastPathSegment();
    }

    private boolean hasAllStorageAccess() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) return Environment.isExternalStorageManager();
        return checkSelfPermission(android.Manifest.permission.WRITE_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED;
    }

    private void requestStorageAccess() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            try {
                Intent i = new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION);
                i.setData(Uri.parse("package:" + getPackageName()));
                startActivity(i);
            } catch (Exception e) {
                startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
            }
        } else {
            requestPermissions(new String[]{
                android.Manifest.permission.READ_EXTERNAL_STORAGE,
                android.Manifest.permission.WRITE_EXTERNAL_STORAGE
            }, REQ_LEGACY_STORAGE);
        }
    }

    private void promptStorageAccessIfNeeded() {
        if (permPromptShown) return;
        permPromptShown = true;
        new AlertDialog.Builder(this)
            .setTitle(tr("Acesso aos Arquivos"))
            .setMessage(tr("O SKYRECOM LE precisa de permissão de acesso a todos os arquivos para ler o Skyrim LE, saves e instalar mods."))
            .setPositiveButton(tr("Conceder"), (d, w) -> requestStorageAccess())
            .setNegativeButton(tr("Depois"), null)
            .show();
    }

    private void persistGameRoot(String root) {
        getSharedPreferences(PREFS_NAME, MODE_PRIVATE).edit().putString(KEY_GAME_ROOT, root).apply();
        if (!hasAllStorageAccess()) return;
        try {
            File f = new File(EXTERNAL_BOOKMARK_PATH);
            if (f.getParentFile() != null) f.getParentFile().mkdirs();
            try (FileOutputStream fos = new FileOutputStream(f)) {
                fos.write(root.getBytes(StandardCharsets.UTF_8));
            }
        } catch (Throwable ignored) {}
    }

    private String readExternalBookmark() {
        try {
            File f = new File(EXTERNAL_BOOKMARK_PATH);
            if (!f.isFile()) return "";
            byte[] buf = new byte[(int) Math.min(f.length(), 1024)];
            try (FileInputStream fis = new FileInputStream(f)) {
                int n = fis.read(buf);
                return n > 0 ? new String(buf, 0, n, StandardCharsets.UTF_8).trim() : "";
            }
        } catch (Throwable ignored) { return ""; }
    }

    private int parseIntClamped(EditText et, int defVal, int lo, int hi) {
        try {
            int v = Integer.parseInt(et.getText().toString().trim());
            return Math.max(lo, Math.min(hi, v));
        } catch (Exception e) { return defVal; }
    }

    private void applyImmersiveFullscreen() {
        if (getWindow() == null || getWindow().peekDecorView() == null) return;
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

    private int dp(float v) { return LauncherTheme.dp(this, v); }

    @Override public void surfaceCreated(SurfaceHolder holder) { nativeOnSurfaceReady(holder.getSurface()); }
    @Override public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) { nativeOnSurfaceReady(holder.getSurface()); }
    @Override public void surfaceDestroyed(SurfaceHolder holder) { nativeOnSurfaceDestroyed(); }
}
