package com.skyrecom.le;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.Dialog;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.GradientDrawable;
import android.os.Build;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.TextView;
import android.widget.Toast;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * Full-screen Interactive 4-Tab Virtual Controls Customizer with Opposite-Side Floating Inspector.
 *
 * Supports both Launcher (dark backdrop) and In-Game Translucent mode (live gameplay visible behind controls),
 * 4 independent context tabs (Gameplay, Craft, Lockpick, Inventário), Add / Duplicate / Remove of ANY gamepad
 * or keyboard/menu key, exclusive Lockpick Rotary Dial, and 5 button themes + 10 color palettes.
 */
public final class ControlCustomizerDialog {

    private final Activity activity;
    private final String gameRoot;
    private final boolean inGameTransparent;
    private final int initialProfile;
    private final Runnable onSaved;
    private final Runnable onDismissed;

    private Dialog dialog;
    private VirtualGamepadView editorView;
    private LinearLayout inspectorBox;
    private FrameLayout.LayoutParams inspectorLp;

    private final Button[] profileTabBtns = new Button[VirtualGamepadView.PROFILE_COUNT];

    private TextView inspNameTv;
    private Button btnFlipSide;
    private CheckBox chkVisible;
    private CheckBox chkLinkLtRt;
    private LinearLayout visualPropsGroup;
    private SeekBar sbScale, sbOpacity, sbRot, sbSens;
    private TextView valScale, valOpacity, valColor, valRot, valSens;
    private View[] swatchViews;
    private TextView lblShape;
    private LinearLayout shapeRow1, shapeRow2;
    private final Button[] shapeBtns = new Button[VirtualGamepadView.BTN_SHAPE_LABELS.length];
    private LinearLayout modeGroup, rotGroup, sensGroup;
    private final Button[] modeBtns = new Button[VirtualGamepadView.SYMBOL_MODE_LABELS.length];
    private Button btnDupItem, btnRemoveItem;

    private boolean syncing = false;
    private boolean currentInspectorLeft = true;
    private boolean manualSidePinned = false;

    public ControlCustomizerDialog(Activity activity, String gameRoot, Runnable onSaved) {
        this(activity, gameRoot, false, VirtualGamepadView.PROFILE_GAMEPLAY, onSaved, null);
    }

    public ControlCustomizerDialog(Activity activity, String gameRoot, boolean inGameTransparent,
                                   int initialProfile, Runnable onSaved) {
        this(activity, gameRoot, inGameTransparent, initialProfile, onSaved, null);
    }

    public ControlCustomizerDialog(Activity activity, String gameRoot, boolean inGameTransparent,
                                   int initialProfile, Runnable onSaved, Runnable onDismissed) {
        this.activity = activity;
        this.gameRoot = gameRoot != null ? gameRoot : "";
        this.inGameTransparent = inGameTransparent;
        this.initialProfile = Math.max(0, Math.min(VirtualGamepadView.PROFILE_COUNT - 1, initialProfile));
        this.onSaved = onSaved;
        this.onDismissed = onDismissed;
    }

    private static void applyImmersiveToWindow(Window w) {
        if (w == null) return;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            WindowManager.LayoutParams lp = w.getAttributes();
            lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            w.setAttributes(lp);
        }
        w.addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN);
        if (w.peekDecorView() == null) return;
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            w.setDecorFitsSystemWindows(false);
            WindowInsetsController ctrl = w.getInsetsController();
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
            w.getDecorView().setSystemUiVisibility(flags);
        }
    }

    public void show() {
        int themeRes = inGameTransparent
            ? android.R.style.Theme_Translucent_NoTitleBar_Fullscreen
            : android.R.style.Theme_Material_NoActionBar_Fullscreen;
        dialog = new Dialog(activity, themeRes) {
            @Override
            public void onWindowFocusChanged(boolean hasFocus) {
                super.onWindowFocusChanged(hasFocus);
                if (hasFocus) applyImmersiveToWindow(getWindow());
            }
        };
        dialog.requestWindowFeature(Window.FEATURE_NO_TITLE);
        if (dialog.getWindow() != null) {
            dialog.getWindow().setBackgroundDrawable(new ColorDrawable(inGameTransparent ? 0x00000000 : 0xFF0B0F13));
            if (inGameTransparent) {
                dialog.getWindow().clearFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
            }
            applyImmersiveToWindow(dialog.getWindow());
        }

        FrameLayout root = new FrameLayout(activity);

        /* 1. Interactive drag canvas */
        editorView = new VirtualGamepadView(activity, true);
        editorView.setTransparentEditBackground(inGameTransparent);
        editorView.bindGameRoot(gameRoot);
        try {
            String cfg = MainActivity.nativeLoadGamepadConfig(gameRoot);
            editorView.loadFromSerialized(cfg);
        } catch (Throwable ignored) {}
        editorView.setActiveProfile(initialProfile);
        root.addView(editorView, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        /* 2. Global Floating Top Bar: 4 Context Tabs + (+ Tecla) + PADRÃO + SALVAR + ✕ */
        LinearLayout topBar = buildTopBar();
        FrameLayout.LayoutParams topLp = new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        topLp.gravity = Gravity.TOP | Gravity.CENTER_HORIZONTAL;
        topLp.topMargin = dp(8);
        root.addView(topBar, topLp);

        /* 3. Floating Opposite-Side Contextual Inspector Box */
        inspectorBox = buildInspectorBox();
        int screenW = activity.getResources().getDisplayMetrics().widthPixels;
        int inspW = Math.min(dp(294), Math.max(dp(216), (int) (screenW * 0.42f)));
        inspectorLp = new FrameLayout.LayoutParams(inspW, ViewGroup.LayoutParams.WRAP_CONTENT);
        inspectorLp.gravity = Gravity.CENTER_VERTICAL | Gravity.START;
        inspectorLp.leftMargin = dp(14);
        inspectorLp.rightMargin = dp(14);
        inspectorLp.topMargin = dp(52);
        inspectorLp.bottomMargin = dp(10);
        root.addView(inspectorBox, inspectorLp);

        editorView.setOnElementSelectedListener((itemIdx, normX) -> {
            syncInspectorFromSelection(itemIdx, normX);
        });

        dialog.setContentView(root);
        dialog.setOnDismissListener(d -> {
            if (onDismissed != null) onDismissed.run();
        });
        refreshProfileTabStyles();
        int initIdx = editorView.getSelectedElem();
        VirtualGamepadView.ControlItem initItem = editorView.getSelectedItem();
        syncInspectorFromSelection(initIdx, initItem != null ? initItem.x : 0.5f);
        dialog.show();
        applyImmersiveToWindow(dialog.getWindow());
    }

    private LinearLayout buildTopBar() {
        LinearLayout bar = new LinearLayout(activity);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0xE60D1219);
        bg.setStroke(dp(1f), 0x4438BDF8);
        bg.setCornerRadius(dp(99));
        bar.setBackground(bg);
        bar.setPadding(dp(8), dp(4), dp(8), dp(4));

        /* 4 Context Profile Tabs */
        for (int p = 0; p < VirtualGamepadView.PROFILE_COUNT; p++) {
            final int pIdx = p;
            Button tb = makeTabPill(VirtualGamepadView.PROFILE_NAMES[p]);
            tb.setOnClickListener(v -> {
                editorView.setActiveProfile(pIdx);
                refreshProfileTabStyles();
                VirtualGamepadView.ControlItem sel = editorView.getSelectedItem();
                syncInspectorFromSelection(editorView.getSelectedElem(), sel != null ? sel.x : 0.5f);
            });
            profileTabBtns[p] = tb;
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, dp(27));
            if (p > 0) lp.leftMargin = dp(3);
            bar.addView(tb, lp);
        }

        View sep = new View(activity);
        sep.setBackgroundColor(0x33FFFFFF);
        LinearLayout.LayoutParams slp = new LinearLayout.LayoutParams(dp(1), dp(18));
        slp.leftMargin = dp(6);
        slp.rightMargin = dp(2);
        bar.addView(sep, slp);

        /* + Adicionar Tecla */
        Button btnAdd = makePillBtn("+ TECLA", true);
        btnAdd.setOnClickListener(v -> showAddControlDialog());
        bar.addView(btnAdd);

        /* PADRÃO (resets current tab) */
        Button btnReset = makePillBtn("PADRÃO", false);
        btnReset.setOnClickListener(v -> {
            editorView.resetStylePrefs();
            refreshProfileTabStyles();
            VirtualGamepadView.ControlItem sel = editorView.getSelectedItem();
            syncInspectorFromSelection(editorView.getSelectedElem(), sel != null ? sel.x : 0.5f);
            Toast.makeText(activity,
                tr("Aba restaurada para o padrão: ") + tr(VirtualGamepadView.PROFILE_NAMES[editorView.getActiveProfile()]),
                Toast.LENGTH_SHORT).show();
        });
        bar.addView(btnReset);

        /* SALVAR (persists all 4 profiles to SharedPreferences + Config JSON + gamepad.cfg) */
        Button btnSave = makePillBtn("SALVAR", true);
        btnSave.setOnClickListener(v -> {
            editorView.saveProfilesToDiskAndPrefs(gameRoot);
            try {
                MainActivity.nativeSaveGamepadConfig(gameRoot, editorView.serialize());
            } catch (Throwable ignored) {}
            if (onSaved != null) onSaved.run();
            Toast.makeText(activity, tr("Layout salvo com sucesso!"), Toast.LENGTH_SHORT).show();
            dialog.dismiss();
        });
        bar.addView(btnSave);

        Button btnClose = makePillBtn("✕", false);
        btnClose.setOnClickListener(v -> dialog.dismiss());
        bar.addView(btnClose);

        return bar;
    }

    private void refreshProfileTabStyles() {
        int active = editorView != null ? editorView.getActiveProfile() : 0;
        for (int p = 0; p < VirtualGamepadView.PROFILE_COUNT; p++) {
            Button b = profileTabBtns[p];
            if (b == null) continue;
            boolean sel = (p == active);
            GradientDrawable gd = new GradientDrawable();
            gd.setCornerRadius(dp(99));
            gd.setColor(sel ? 0xFF0284C7 : 0xFF1A222E);
            gd.setStroke(dp(1f), sel ? 0xFF7DD3FC : 0x33FFFFFF);
            b.setBackground(gd);
            b.setTextColor(sel ? 0xFFFFFFFF : 0xFFCBD5E1);
        }
    }

    /* ==================== + Adicionar Tecla Dialog (Gamepad + Lockpick Dial + Keyboard) ==================== */

    private void showAddControlDialog() {
        final int curProf = editorView.getActiveProfile();
        final List<String> labels = new ArrayList<>();
        final List<Runnable> actions = new ArrayList<>();

        /* Lockpick exclusive rotary dials (Gazua + Trava/Fechadura) */
        if (curProf == VirtualGamepadView.PROFILE_LOCKPICK) {
            labels.add(tr("★ Disco Giratório — Gazua (Exclusivo Lockpick)"));
            actions.add(() -> editorView.addControlItem(VirtualGamepadView.mkLockpickDial(0.18f, 0.64f, 1.12f)));
            labels.add(tr("★ Roda da Fechadura — Trava (Exclusivo Lockpick)"));
            actions.add(() -> editorView.addControlItem(VirtualGamepadView.mkLockpickCylinder(0.82f, 0.64f, 1.12f)));
        }

        /* All Gamepad Sticks, D-Pad & Buttons (duplicates allowed!) */
        int[] gpCodes = {
            VirtualGamepadView.ELEM_LSTICK, VirtualGamepadView.ELEM_RSTICK, VirtualGamepadView.ELEM_DPAD,
            VirtualGamepadView.ELEM_A, VirtualGamepadView.ELEM_B, VirtualGamepadView.ELEM_X, VirtualGamepadView.ELEM_Y,
            VirtualGamepadView.ELEM_LB, VirtualGamepadView.ELEM_RB, VirtualGamepadView.ELEM_LT, VirtualGamepadView.ELEM_RT,
            VirtualGamepadView.ELEM_LTRT,
            VirtualGamepadView.ELEM_LS, VirtualGamepadView.ELEM_RS, VirtualGamepadView.ELEM_START, VirtualGamepadView.ELEM_BACK
        };
        for (int code : gpCodes) {
            final int c = code;
            labels.add("[" + tr("Gamepad") + "] " + tr(VirtualGamepadView.ELEM_DISPLAY_NAMES[c]));
            actions.add(() -> editorView.addControlItem(VirtualGamepadView.mkGamepadTemplate(c)));
        }

        /* All Keyboard & Menu Shortcuts (Inventory, Map, Journal, etc. — duplicates allowed!) */
        for (VirtualGamepadView.KeyCatalogEntry ke : VirtualGamepadView.KEY_CATALOG) {
            final VirtualGamepadView.KeyCatalogEntry entry = ke;
            labels.add("[" + tr("Teclado") + "] " + tr(entry.displayName));
            actions.add(() -> editorView.addControlItem(
                VirtualGamepadView.mkKeyShortcut(entry.displayName, entry.shortLabel, entry.dikCode, 0.50f, 0.48f, 0.90f)));
        }

        CharSequence[] arr = labels.toArray(new CharSequence[0]);
        AlertDialog picker = new AlertDialog.Builder(activity)
            .setTitle(tr("Adicionar Tecla") + " — " + tr(VirtualGamepadView.PROFILE_NAMES[curProf]))
            .setItems(arr, (d, which) -> {
                if (which >= 0 && which < actions.size()) {
                    actions.get(which).run();
                }
            })
            .setNegativeButton(tr("Cancelar"), null)
            .create();
        picker.show();
    }

    /* ==================== Contextual Inspector Box ==================== */

    private LinearLayout buildInspectorBox() {
        LinearLayout outer = new LinearLayout(activity);
        outer.setOrientation(LinearLayout.VERTICAL);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0xE8101620);
        bg.setStroke(dp(1.2f), 0x4438BDF8);
        bg.setCornerRadius(dp(12));
        outer.setBackground(bg);
        outer.setPadding(dp(12), dp(9), dp(12), dp(9));

        LinearLayout hdr = new LinearLayout(activity);
        hdr.setOrientation(LinearLayout.HORIZONTAL);
        hdr.setGravity(Gravity.CENTER_VERTICAL);

        inspNameTv = new TextView(activity);
        inspNameTv.setTextColor(0xFFFFFFFF);
        inspNameTv.setTextSize(12.5f);
        inspNameTv.setTypeface(Typeface.SERIF, Typeface.BOLD);
        inspNameTv.setSingleLine(true);
        hdr.addView(inspNameTv, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        /* Manual Flip Side button (moves inspector box between Left <-> Right anytime) */
        btnFlipSide = makeToggleChip("⇄ Lado");
        btnFlipSide.setPadding(dp(8), dp(2), dp(8), dp(2));
        btnFlipSide.setOnClickListener(v -> {
            manualSidePinned = true;
            setInspectorSide(!currentInspectorLeft);
        });
        LinearLayout.LayoutParams flp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, dp(25));
        flp.leftMargin = dp(6);
        hdr.addView(btnFlipSide, flp);
        outer.addView(hdr);

        /* Fixed Quick-Action Row right under header (ALWAYS visible without scrolling!): Duplicate + Remove */
        LinearLayout quickRow = new LinearLayout(activity);
        quickRow.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams qrlp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        qrlp.topMargin = dp(6);

        btnDupItem = makeToggleChip("⧉ Duplicar");
        btnDupItem.setOnClickListener(v -> {
            VirtualGamepadView.ControlItem sel = editorView.getSelectedItem();
            if (sel != null) {
                editorView.addControlItem(sel.copy());
            }
        });
        quickRow.addView(btnDupItem, new LinearLayout.LayoutParams(0, dp(26), 1f));

        btnRemoveItem = makeToggleChip("✕ Remover");
        GradientDrawable rmBg = new GradientDrawable();
        rmBg.setCornerRadius(dp(6));
        rmBg.setColor(0x667F1D1D);
        rmBg.setStroke(dp(1f), 0xFFEF4444);
        btnRemoveItem.setBackground(rmBg);
        btnRemoveItem.setTextColor(0xFFFECACA);
        btnRemoveItem.setOnClickListener(v -> editorView.removeSelectedItem());
        LinearLayout.LayoutParams rmLp = new LinearLayout.LayoutParams(0, dp(26), 1f);
        rmLp.leftMargin = dp(6);
        quickRow.addView(btnRemoveItem, rmLp);
        outer.addView(quickRow, qrlp);

        View div = new View(activity);
        div.setBackgroundColor(0x26FFFFFF);
        LinearLayout.LayoutParams dlp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(1));
        dlp.topMargin = dp(5);
        dlp.bottomMargin = dp(5);
        outer.addView(div, dlp);

        ScrollView scroll = new ScrollView(activity);
        scroll.setVerticalScrollBarEnabled(false);
        LinearLayout body = new LinearLayout(activity);
        body.setOrientation(LinearLayout.VERTICAL);
        scroll.addView(body);
        outer.addView(scroll, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        /* Visible toggle */
        chkVisible = new CheckBox(activity);
        chkVisible.setText(tr("Visível"));
        chkVisible.setTextColor(0xFFE2E8F0);
        chkVisible.setTextSize(11.5f);
        chkVisible.setButtonTintList(ColorStateList.valueOf(0xFF38BDF8));
        chkVisible.setOnCheckedChangeListener((btn, isChecked) -> {
            if (syncing) return;
            VirtualGamepadView.ControlItem c = editorView.getSelectedItem();
            if (c == null) return;
            c.visible = isChecked;
            visualPropsGroup.setVisibility(isChecked ? View.VISIBLE : View.GONE);
            editorView.invalidate();
        });
        body.addView(chkVisible);

        /* Link LT + RT toggle (only shown when LT or RT is selected and both exist in profile) */
        chkLinkLtRt = new CheckBox(activity);
        chkLinkLtRt.setText(tr("Linkar LT + RT (Deslizar / Escudada)"));
        chkLinkLtRt.setTextColor(0xFF7DD3FC);
        chkLinkLtRt.setTextSize(11f);
        chkLinkLtRt.setButtonTintList(ColorStateList.valueOf(0xFF38BDF8));
        chkLinkLtRt.setOnCheckedChangeListener((btn, isChecked) -> {
            if (syncing) return;
            editorView.setLtRtLinked(isChecked);
            VirtualGamepadView.ControlItem c = editorView.getSelectedItem();
            if (c != null) {
                syncInspectorFromSelection(editorView.getSelectedElem(), c.x);
            }
        });
        chkLinkLtRt.setVisibility(View.GONE);
        body.addView(chkLinkLtRt);

        visualPropsGroup = new LinearLayout(activity);
        visualPropsGroup.setOrientation(LinearLayout.VERTICAL);
        body.addView(visualPropsGroup);

        /* Scale slider (0.50x .. 2.00x) */
        valScale = addSliderSection(visualPropsGroup, "Escala", 150, p -> {
            VirtualGamepadView.ControlItem c = editorView.getSelectedItem();
            if (c == null) return;
            c.scale = 0.50f + p * 0.01f;
            editorView.syncLinkedScaleIfNeeded(c);
            valScale.setText(String.format(Locale.US, "%.2fx", c.scale));
            editorView.invalidate();
        });
        sbScale = lastCreatedSeekBar;

        /* Opacity slider (15% .. 100%) */
        valOpacity = addSliderSection(visualPropsGroup, "Opacidade", 85, p -> {
            VirtualGamepadView.ControlItem c = editorView.getSelectedItem();
            if (c == null) return;
            c.opacity = (15 + p) / 100.0f;
            valOpacity.setText((15 + p) + "%");
            editorView.invalidate();
        });
        sbOpacity = lastCreatedSeekBar;

        /* 10 Color Swatches (2 rows of 5) */
        LinearLayout colHdr = new LinearLayout(activity);
        colHdr.setOrientation(LinearLayout.HORIZONTAL);
        TextView colLbl = makeLabel("Cor");
        valColor = makeValLabel("Padrão");
        colHdr.addView(colLbl, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        colHdr.addView(valColor);
        LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        clp.topMargin = dp(6);
        visualPropsGroup.addView(colHdr, clp);

        swatchViews = new View[VirtualGamepadView.COLOR_HEX.length];
        for (int row = 0; row < 2; row++) {
            LinearLayout swRow = new LinearLayout(activity);
            swRow.setOrientation(LinearLayout.HORIZONTAL);
            swRow.setGravity(Gravity.CENTER_VERTICAL);
            LinearLayout.LayoutParams srlp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            srlp.topMargin = dp(4);
            for (int k = 0; k < 5; k++) {
                final int cIdx = row * 5 + k;
                if (cIdx >= swatchViews.length) break;
                View sw = new View(activity);
                sw.setOnClickListener(v -> {
                    VirtualGamepadView.ControlItem c = editorView.getSelectedItem();
                    if (c == null) return;
                    c.colorIdx = cIdx;
                    refreshSwatchSelection(cIdx);
                    editorView.invalidate();
                });
                swatchViews[cIdx] = sw;
                LinearLayout.LayoutParams ilp = new LinearLayout.LayoutParams(dp(22), dp(22));
                if (k > 0) ilp.leftMargin = dp(7);
                swRow.addView(sw, ilp);
            }
            visualPropsGroup.addView(swRow, srlp);
        }

        /* Visual Button Themes / Shapes (up to 5: Redondo, Quadrado, Nórdico, Daédrico, Élfico) */
        lblShape = makeLabel("Tema / Formato");
        LinearLayout.LayoutParams shLblLp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        shLblLp.topMargin = dp(7);
        visualPropsGroup.addView(lblShape, shLblLp);

        shapeRow1 = new LinearLayout(activity);
        shapeRow1.setOrientation(LinearLayout.HORIZONTAL);
        shapeRow2 = new LinearLayout(activity);
        shapeRow2.setOrientation(LinearLayout.HORIZONTAL);
        for (int s = 0; s < VirtualGamepadView.BTN_SHAPE_LABELS.length; s++) {
            final int sIdx = s;
            Button sb = makeToggleChip(VirtualGamepadView.BTN_SHAPE_LABELS[s]);
            sb.setOnClickListener(v -> {
                VirtualGamepadView.ControlItem c = editorView.getSelectedItem();
                if (c == null) return;
                c.shape = sIdx;
                refreshShapeChips(c);
                boolean hasSymbols = c.supportsSymbolModes();
                modeGroup.setVisibility(hasSymbols ? View.VISIBLE : View.GONE);
                if (hasSymbols) {
                    for (int m = 0; m < modeBtns.length; m++) {
                        styleToggleChip(modeBtns[m], c.symbolMode == m);
                    }
                }
                editorView.invalidate();
            });
            shapeBtns[s] = sb;
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, dp(26), 1f);
            if (s == 1 || s == 2 || s == 4) lp.leftMargin = dp(4);
            if (s < 3) shapeRow1.addView(sb, lp);
            else shapeRow2.addView(sb, lp);
        }
        LinearLayout.LayoutParams r1lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        r1lp.topMargin = dp(4);
        visualPropsGroup.addView(shapeRow1, r1lp);
        LinearLayout.LayoutParams r2lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        r2lp.topMargin = dp(4);
        visualPropsGroup.addView(shapeRow2, r2lp);

        /* Symbol Mode (ALL 5 button themes & D-Pad: Rúnico, Ação Skyrim, Ilustrado Skyrim, Daédrico Dark) */
        modeGroup = new LinearLayout(activity);
        modeGroup.setOrientation(LinearLayout.VERTICAL);
        LinearLayout.LayoutParams mglp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        mglp.topMargin = dp(6);
        modeGroup.addView(makeLabel("Símbolo"));
        LinearLayout modeRow1 = new LinearLayout(activity);
        modeRow1.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout modeRow2 = new LinearLayout(activity);
        modeRow2.setOrientation(LinearLayout.HORIZONTAL);
        for (int m = 0; m < VirtualGamepadView.SYMBOL_MODE_LABELS.length; m++) {
            final int mIdx = m;
            Button mb = makeToggleChip(VirtualGamepadView.SYMBOL_MODE_LABELS[m]);
            mb.setOnClickListener(v -> {
                VirtualGamepadView.ControlItem c = editorView.getSelectedItem();
                if (c == null) return;
                c.symbolMode = mIdx;
                for (int k = 0; k < modeBtns.length; k++) {
                    styleToggleChip(modeBtns[k], k == mIdx);
                }
                editorView.invalidate();
            });
            modeBtns[m] = mb;
            LinearLayout.LayoutParams mlp = new LinearLayout.LayoutParams(0, dp(26), 1f);
            if ((m & 1) == 1) mlp.leftMargin = dp(4);
            if (m < 2) modeRow1.addView(mb, mlp);
            else modeRow2.addView(mb, mlp);
        }
        LinearLayout.LayoutParams mrp1 = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        mrp1.topMargin = dp(3);
        modeGroup.addView(modeRow1, mrp1);
        LinearLayout.LayoutParams mrp2 = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        mrp2.topMargin = dp(4);
        modeGroup.addView(modeRow2, mrp2);
        visualPropsGroup.addView(modeGroup, mglp);

        /* Rotation (buttons only) */
        rotGroup = new LinearLayout(activity);
        rotGroup.setOrientation(LinearLayout.VERTICAL);
        valRot = addSliderSection(rotGroup, "Rotação", 360, p -> {
            VirtualGamepadView.ControlItem c = editorView.getSelectedItem();
            if (c == null) return;
            c.rotationDeg = p - 180;
            valRot.setText(c.rotationDeg + "°");
            editorView.invalidate();
        });
        sbRot = lastCreatedSeekBar;
        visualPropsGroup.addView(rotGroup);

        /* Sensitivity (analogs & lockpick dial) */
        sensGroup = new LinearLayout(activity);
        sensGroup.setOrientation(LinearLayout.VERTICAL);
        valSens = addSliderSection(sensGroup, "Sensibilidade", 225, p -> {
            VirtualGamepadView.ControlItem c = editorView.getSelectedItem();
            if (c == null) return;
            c.sensitivity = 0.25f + p * 0.01f;
            valSens.setText(String.format(Locale.US, "%.2fx", c.sensitivity));
        });
        sbSens = lastCreatedSeekBar;
        visualPropsGroup.addView(sensGroup);

        return outer;
    }

    private void setInspectorSide(boolean left) {
        currentInspectorLeft = left;
        inspectorLp.gravity = Gravity.CENTER_VERTICAL | (left ? Gravity.START : Gravity.END);
        inspectorBox.setLayoutParams(inspectorLp);
        if (btnFlipSide != null) {
            btnFlipSide.setText(left ? tr("Lado →") : tr("← Lado"));
        }
    }

    private void syncInspectorFromSelection(int itemIdx, float normX) {
        VirtualGamepadView.ControlItem c = editorView.getSelectedItem();
        if (c == null || itemIdx < 0) {
            inspectorBox.setVisibility(View.GONE);
            return;
        }
        inspectorBox.setVisibility(View.VISIBLE);
        syncing = true;

        if (!manualSidePinned) {
            boolean wantLeft = (normX >= 0.50f);
            if (wantLeft != currentInspectorLeft) {
                setInspectorSide(wantLeft);
            } else if (btnFlipSide != null) {
                btnFlipSide.setText(currentInspectorLeft ? tr("Lado →") : tr("← Lado"));
            }
        }

        inspNameTv.setText(tr(c.displayName));

        chkVisible.setChecked(c.visible);
        visualPropsGroup.setVisibility(c.visible ? View.VISIBLE : View.GONE);

        boolean showLink = c.isTriggerLtRt() && editorView.hasBothLtAndRtInCurrentProfile();
        chkLinkLtRt.setVisibility(showLink ? View.VISIBLE : View.GONE);
        if (showLink) {
            chkLinkLtRt.setChecked(editorView.isLtRtLinked());
        }

        int scaleP = Math.max(0, Math.min(150, Math.round((c.scale - 0.50f) * 100f)));
        sbScale.setProgress(scaleP);
        valScale.setText(String.format(Locale.US, "%.2fx", c.scale));

        int opP = Math.max(0, Math.min(85, Math.round(c.opacity * 100f) - 15));
        sbOpacity.setProgress(opP);
        valOpacity.setText((15 + opP) + "%");

        refreshSwatchSelection(c.colorIdx);
        refreshShapeChips(c);

        boolean analogLike = c.isAnalogLike();
        boolean hasSymbols = c.supportsSymbolModes();
        modeGroup.setVisibility(hasSymbols ? View.VISIBLE : View.GONE);
        if (hasSymbols) {
            for (int m = 0; m < modeBtns.length; m++) {
                styleToggleChip(modeBtns[m], c.symbolMode == m);
            }
        }

        rotGroup.setVisibility(analogLike ? View.GONE : View.VISIBLE);
        if (!analogLike) {
            sbRot.setProgress(Math.max(0, Math.min(360, c.rotationDeg + 180)));
            valRot.setText(c.rotationDeg + "°");
        }

        sensGroup.setVisibility(analogLike ? View.VISIBLE : View.GONE);
        if (analogLike) {
            sbSens.setProgress(Math.max(0, Math.min(225, Math.round((c.sensitivity - 0.25f) * 100f))));
            valSens.setText(String.format(Locale.US, "%.2fx", c.sensitivity));
        }

        syncing = false;
    }

    private void refreshShapeChips(VirtualGamepadView.ControlItem c) {
        if (c.isLockpickExclusive()) {
            lblShape.setVisibility(View.GONE);
            shapeRow1.setVisibility(View.GONE);
            shapeRow2.setVisibility(View.GONE);
            return;
        }
        lblShape.setVisibility(View.VISIBLE);
        shapeRow1.setVisibility(View.VISIBLE);
        if (c.kind == VirtualGamepadView.KIND_LSTICK || c.kind == VirtualGamepadView.KIND_RSTICK) {
            shapeBtns[0].setText(tr("Minimalista"));
            shapeBtns[1].setText(tr("Bússola"));
            shapeBtns[2].setVisibility(View.GONE);
            shapeRow2.setVisibility(View.GONE);
            styleToggleChip(shapeBtns[0], c.shape == 0);
            styleToggleChip(shapeBtns[1], c.shape == 1);
        } else if (c.kind == VirtualGamepadView.KIND_DPAD) {
            shapeBtns[0].setText(tr("Redondo"));
            shapeBtns[1].setText(tr("Alt 1"));
            shapeBtns[2].setVisibility(View.GONE);
            shapeRow2.setVisibility(View.GONE);
            styleToggleChip(shapeBtns[0], c.shape == 0);
            styleToggleChip(shapeBtns[1], c.shape == 1);
        } else {
            shapeBtns[2].setVisibility(View.VISIBLE);
            shapeRow2.setVisibility(View.VISIBLE);
            for (int s = 0; s < shapeBtns.length; s++) {
                shapeBtns[s].setText(tr(VirtualGamepadView.BTN_SHAPE_LABELS[s]));
                styleToggleChip(shapeBtns[s], c.shape == s);
            }
        }
    }

    private void refreshSwatchSelection(int activeIdx) {
        valColor.setText(tr(VirtualGamepadView.COLOR_LABELS[Math.max(0, Math.min(activeIdx, VirtualGamepadView.COLOR_LABELS.length - 1))]));
        for (int i = 0; i < swatchViews.length; i++) {
            GradientDrawable gd = new GradientDrawable();
            gd.setShape(GradientDrawable.OVAL);
            if (i == 0) {
                gd.setColor(0xFF1E293B);
            } else {
                gd.setColor(VirtualGamepadView.COLOR_HEX[i]);
            }
            gd.setStroke(dp(i == activeIdx ? 2.4f : 1f), i == activeIdx ? 0xFFFFFFFF : 0x55FFFFFF);
            swatchViews[i].setBackground(gd);
        }
    }

    /* ==================== Small UI Builders ==================== */

    private interface IntCb { void onVal(int p); }
    private SeekBar lastCreatedSeekBar;

    private TextView addSliderSection(LinearLayout parent, String title, int max, IntCb cb) {
        LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        TextView lbl = makeLabel(title);
        TextView val = makeValLabel("");
        row.addView(lbl, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        row.addView(val);
        LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rlp.topMargin = dp(5);
        parent.addView(row, rlp);

        SeekBar sb = new SeekBar(activity);
        sb.setMax(max);
        sb.setProgressTintList(ColorStateList.valueOf(0xFF38BDF8));
        sb.setThumbTintList(ColorStateList.valueOf(0xFF38BDF8));
        sb.setProgressBackgroundTintList(ColorStateList.valueOf(0x4494A3B8));
        sb.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar s, int p, boolean fromUser) {
                if (syncing) return;
                cb.onVal(p);
            }
            @Override public void onStartTrackingTouch(SeekBar s) {}
            @Override public void onStopTrackingTouch(SeekBar s) {}
        });
        parent.addView(sb, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(24)));
        lastCreatedSeekBar = sb;
        return val;
    }

    private TextView makeLabel(String s) {
        TextView tv = new TextView(activity);
        tv.setText(tr(s));
        tv.setTextColor(0xFFCBD5E1);
        tv.setTextSize(10.5f);
        tv.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        return tv;
    }

    private TextView makeValLabel(String s) {
        TextView tv = new TextView(activity);
        tv.setText(s);
        tv.setTextColor(0xFF7DD3FC);
        tv.setTextSize(10.5f);
        tv.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        return tv;
    }

    private Button makeTabPill(String label) {
        Button b = new Button(activity);
        b.setText(tr(label));
        b.setAllCaps(false);
        b.setTextSize(10.5f);
        b.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        b.setMinWidth(0);
        b.setMinimumWidth(0);
        b.setMinHeight(0);
        b.setMinimumHeight(0);
        b.setPadding(dp(9), dp(2), dp(9), dp(2));
        return b;
    }

    private Button makePillBtn(String label, boolean accent) {
        Button b = new Button(activity);
        b.setText(tr(label));
        b.setAllCaps(false);
        b.setTextSize(10.5f);
        b.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        b.setTextColor(accent ? 0xFFFFFFFF : 0xFFE2E8F0);
        b.setMinWidth(0);
        b.setMinimumWidth(0);
        b.setMinHeight(0);
        b.setMinimumHeight(0);
        b.setPadding(dp(10), dp(2), dp(10), dp(2));
        GradientDrawable gd = new GradientDrawable();
        gd.setCornerRadius(dp(99));
        gd.setColor(accent ? 0xFF0284C7 : 0xFF1E293B);
        gd.setStroke(dp(1f), accent ? 0xFF7DD3FC : 0x44FFFFFF);
        b.setBackground(gd);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, dp(27));
        lp.leftMargin = dp(4);
        b.setLayoutParams(lp);
        return b;
    }

    private Button makeToggleChip(String label) {
        Button b = new Button(activity);
        b.setText(tr(label));
        b.setAllCaps(false);
        b.setTextSize(10f);
        b.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        b.setMinWidth(0);
        b.setMinimumWidth(0);
        b.setMinHeight(0);
        b.setMinimumHeight(0);
        b.setPadding(dp(4), dp(2), dp(4), dp(2));
        styleToggleChip(b, false);
        return b;
    }

    private void styleToggleChip(Button b, boolean active) {
        GradientDrawable gd = new GradientDrawable();
        gd.setCornerRadius(dp(6));
        gd.setColor(active ? 0xFF0C4A6E : 0xFF1A222E);
        gd.setStroke(dp(1f), active ? 0xFF38BDF8 : 0x33FFFFFF);
        b.setBackground(gd);
        b.setTextColor(active ? 0xFFFFFFFF : 0xFFCBD5E1);
    }

    private String tr(String s) {
        return LauncherI18n.t(activity, s);
    }

    private int dp(float v) {
        return LauncherTheme.dp(activity, v);
    }
}
