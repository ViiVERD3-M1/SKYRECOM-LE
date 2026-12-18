package com.skyrecom.le;

import android.app.Activity;
import android.app.Dialog;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.ColorDrawable;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.RadioButton;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;

/**
 * Interactive Nordic-themed Android FOMOD Installer Wizard for Skyrim LE mods.
 * Supports multi-step navigation, dynamic visible step conditions, all 5 FOMOD
 * group selection rules, conditionFlags, preview image extraction, and descriptions.
 */
public final class FomodWizardDialog {

    public interface OnCompleteListener {
        void onComplete(String modName, Map<String, String> dstToSrcPlan);
    }

    private final Activity activity;
    private final LauncherTheme theme;
    private final ModManager.ArchiveInspection inspection;
    private final FomodParser.ModuleConfig cfg;
    private final FomodParser.EnvContext env;
    private final OnCompleteListener listener;
    private final Runnable onCancelListener;
    private boolean cancelled = false;
    private boolean completed = false;

    /* Per-step, per-group selected plugin indices */
    private final Map<Integer, Map<Integer, Set<Integer>>> selections = new HashMap<>();
    private final Map<String, Bitmap> previewCache = new HashMap<>();

    private Dialog dialog;
    private TextView titleTv;
    private TextView stepMetaTv;
    private LinearLayout groupsContainer;
    private ImageView previewImg;
    private TextView descTitleTv;
    private TextView descBodyTv;
    private Button prevBtn;
    private Button nextBtn;

    private int currentVisibleIdx = 0;

    public FomodWizardDialog(
            Activity activity,
            LauncherTheme theme,
            ModManager.ArchiveInspection inspection,
            FomodParser.EnvContext env,
            OnCompleteListener listener,
            Runnable onCancelListener) {
        this.activity = activity;
        this.theme = theme;
        this.inspection = inspection;
        this.cfg = inspection.fomodConfig;
        this.env = env;
        this.listener = listener;
        this.onCancelListener = onCancelListener;
        initDefaultSelections();
    }

    private void initDefaultSelections() {
        Map<String, String> runningFlags = new HashMap<>();
        for (int si = 0; si < cfg.installSteps.size(); si++) {
            FomodParser.InstallStep step = cfg.installSteps.get(si);
            Map<Integer, Set<Integer>> stepSel = new HashMap<>();
            for (int gi = 0; gi < step.groups.size(); gi++) {
                FomodParser.OptionGroup g = step.groups.get(gi);
                Set<Integer> sel = new HashSet<>();
                String gt = g.type;
                for (int pi = 0; pi < g.plugins.size(); pi++) {
                    String pt = FomodParser.resolvePluginType(g.plugins.get(pi), runningFlags, env);
                    if ("SelectAll".equalsIgnoreCase(gt) || "Required".equalsIgnoreCase(pt)) {
                        sel.add(pi);
                    } else if ("Recommended".equalsIgnoreCase(pt)) {
                        if ("SelectExactlyOne".equalsIgnoreCase(gt) || "SelectAtMostOne".equalsIgnoreCase(gt)) {
                            if (sel.isEmpty()) sel.add(pi);
                        } else {
                            sel.add(pi);
                        }
                    }
                }
                if (("SelectExactlyOne".equalsIgnoreCase(gt) || "SelectAtLeastOne".equalsIgnoreCase(gt))
                        && sel.isEmpty() && !g.plugins.isEmpty()) {
                    for (int pi = 0; pi < g.plugins.size(); pi++) {
                        String pt = FomodParser.resolvePluginType(g.plugins.get(pi), runningFlags, env);
                        if (!"NotUsable".equalsIgnoreCase(pt)) {
                            sel.add(pi);
                            break;
                        }
                    }
                    if (sel.isEmpty()) sel.add(0);
                }
                stepSel.put(gi, sel);
                for (int pi : sel) {
                    for (FomodParser.FlagSetter fs : g.plugins.get(pi).conditionFlags) {
                        runningFlags.put(fs.name, fs.value);
                    }
                }
            }
            selections.put(si, stepSel);
        }
    }

    private Map<String, String> computeFlagsUpToStep(int exclusiveStepIdx) {
        Map<String, String> flags = new HashMap<>();
        for (int si = 0; si < cfg.installSteps.size() && si < exclusiveStepIdx; si++) {
            FomodParser.InstallStep step = cfg.installSteps.get(si);
            if (step.visible != null && !FomodParser.evaluateDependency(step.visible, flags, env)) {
                continue;
            }
            Map<Integer, Set<Integer>> stepSel = selections.get(si);
            if (stepSel == null) continue;
            for (int gi = 0; gi < step.groups.size(); gi++) {
                Set<Integer> sel = stepSel.get(gi);
                if (sel == null) continue;
                FomodParser.OptionGroup g = step.groups.get(gi);
                for (int pi : sel) {
                    if (pi >= 0 && pi < g.plugins.size()) {
                        for (FomodParser.FlagSetter fs : g.plugins.get(pi).conditionFlags) {
                            flags.put(fs.name, fs.value);
                        }
                    }
                }
            }
        }
        return flags;
    }

    private List<Integer> getVisibleStepIndices() {
        List<Integer> vis = new ArrayList<>();
        Map<String, String> flags = new HashMap<>();
        for (int si = 0; si < cfg.installSteps.size(); si++) {
            FomodParser.InstallStep step = cfg.installSteps.get(si);
            if (step.visible == null || FomodParser.evaluateDependency(step.visible, flags, env)) {
                vis.add(si);
                Map<Integer, Set<Integer>> stepSel = selections.get(si);
                if (stepSel != null) {
                    for (int gi = 0; gi < step.groups.size(); gi++) {
                        Set<Integer> sel = stepSel.get(gi);
                        if (sel == null) continue;
                        FomodParser.OptionGroup g = step.groups.get(gi);
                        for (int pi : sel) {
                            if (pi >= 0 && pi < g.plugins.size()) {
                                for (FomodParser.FlagSetter fs : g.plugins.get(pi).conditionFlags) {
                                    flags.put(fs.name, fs.value);
                                }
                            }
                        }
                    }
                }
            }
        }
        return vis;
    }

    private void cancelWizard() {
        if (completed || cancelled) return;
        cancelled = true;
        if (dialog != null && dialog.isShowing()) {
            try { dialog.dismiss(); } catch (Throwable ignored) {}
        }
        if (onCancelListener != null) onCancelListener.run();
    }

    public void show() {
        /* If FOMOD has 0 visible steps (only required/conditional files), ask explicit confirmation instead of auto-installing */
        if (getVisibleStepIndices().isEmpty()) {
            new android.app.AlertDialog.Builder(activity)
                .setTitle(LauncherI18n.t(activity, "Instalar Mod (FOMOD)"))
                .setMessage(LauncherI18n.t(activity, "Nome: ") + inspection.info.name
                    + "\n" + LauncherI18n.t(activity, "Este pacote FOMOD não possui opções extras para escolher. Deseja instalar?"))
                .setCancelable(false)
                .setPositiveButton(LauncherI18n.t(activity, "Instalar"), (d, w) -> finishWizard())
                .setNegativeButton(LauncherI18n.t(activity, "Cancelar"), (d, w) -> cancelWizard())
                .show();
            return;
        }

        dialog = new Dialog(activity);
        dialog.requestWindowFeature(Window.FEATURE_NO_TITLE);
        dialog.setCanceledOnTouchOutside(false);
        dialog.setOnCancelListener(d -> cancelWizard());
        if (dialog.getWindow() != null) {
            dialog.getWindow().setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
        }

        int dp8 = LauncherTheme.dp(activity, 8);
        int dp12 = LauncherTheme.dp(activity, 12);
        int dp16 = LauncherTheme.dp(activity, 16);

        LinearLayout root = new LinearLayout(activity);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackground(theme.modalFrameBg(activity));

        /* Header */
        LinearLayout header = new LinearLayout(activity);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);
        header.setBackground(theme.headerBg());
        header.setPadding(dp16, dp12, dp16, dp12);

        titleTv = new TextView(activity);
        titleTv.setText(LauncherI18n.t(activity, "INSTALADOR FOMOD — ") + inspection.info.name);
        titleTv.setTextColor(theme.text);
        titleTv.setTextSize(15f);
        titleTv.setTypeface(Typeface.SERIF, Typeface.BOLD);
        header.addView(titleTv, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        stepMetaTv = new TextView(activity);
        stepMetaTv.setTextColor(theme.frost);
        stepMetaTv.setTextSize(12f);
        stepMetaTv.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        header.addView(stepMetaTv);
        root.addView(header);

        /* Body: 2 columns — Left: options scroll; Right: preview image + description */
        LinearLayout body = new LinearLayout(activity);
        body.setOrientation(LinearLayout.HORIZONTAL);
        body.setBackgroundColor(theme.panelInner);
        body.setPadding(dp12, dp12, dp12, dp12);

        ScrollView leftScroll = new ScrollView(activity);
        groupsContainer = new LinearLayout(activity);
        groupsContainer.setOrientation(LinearLayout.VERTICAL);
        leftScroll.addView(groupsContainer, new ViewGroup.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        body.addView(leftScroll, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1.35f));

        /* Right pane: Preview & Description */
        LinearLayout rightPane = new LinearLayout(activity);
        rightPane.setOrientation(LinearLayout.VERTICAL);
        rightPane.setBackground(theme.rowCardBg(activity, false));
        rightPane.setPadding(dp12, dp12, dp12, dp12);
        LinearLayout.LayoutParams rLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1.0f);
        rLp.leftMargin = dp12;

        previewImg = new ImageView(activity);
        previewImg.setScaleType(ImageView.ScaleType.FIT_CENTER);
        previewImg.setBackgroundColor(theme.isNeve ? 0x22000000 : 0x55000000);
        LinearLayout.LayoutParams imgLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, LauncherTheme.dp(activity, 150));
        imgLp.bottomMargin = dp8;
        rightPane.addView(previewImg, imgLp);

        descTitleTv = new TextView(activity);
        descTitleTv.setTextColor(theme.frost);
        descTitleTv.setTextSize(13.5f);
        descTitleTv.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
        rightPane.addView(descTitleTv);

        ScrollView descScroll = new ScrollView(activity);
        descBodyTv = new TextView(activity);
        descBodyTv.setTextColor(theme.text);
        descBodyTv.setTextSize(12f);
        descBodyTv.setPadding(0, dp8 / 2, 0, dp8);
        descScroll.addView(descBodyTv);
        rightPane.addView(descScroll, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        body.addView(rightPane, rLp);
        root.addView(body, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        /* Footer */
        LinearLayout footer = new LinearLayout(activity);
        footer.setOrientation(LinearLayout.HORIZONTAL);
        footer.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
        footer.setBackground(theme.headerBg());
        footer.setPadding(dp16, dp8, dp16, dp8);

        Button cancelBtn = theme.makeFooterButton(activity, "Cancelar", false);
        cancelBtn.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { cancelWizard(); }
        });
        prevBtn = theme.makeFooterButton(activity, "Anterior", false);
        prevBtn.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) {
                if (currentVisibleIdx > 0) {
                    currentVisibleIdx--;
                    renderCurrentStep();
                }
            }
        });
        nextBtn = theme.makeFooterButton(activity, "Próximo", true);
        nextBtn.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) {
                if (cancelled || completed) return;
                if (!validateCurrentStep()) return;
                List<Integer> vis = getVisibleStepIndices();
                if (currentVisibleIdx + 1 < vis.size()) {
                    currentVisibleIdx++;
                    renderCurrentStep();
                } else {
                    finishWizard();
                }
            }
        });

        LinearLayout.LayoutParams bLp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        bLp.leftMargin = dp8;
        footer.addView(cancelBtn);
        footer.addView(prevBtn, bLp);
        footer.addView(nextBtn, bLp);
        root.addView(footer);

        dialog.setContentView(root);
        if (dialog.getWindow() != null) {
            int w = (int) (activity.getResources().getDisplayMetrics().widthPixels * 0.90f);
            int h = (int) (activity.getResources().getDisplayMetrics().heightPixels * 0.88f);
            dialog.getWindow().setLayout(w, h);
        }
        renderCurrentStep();
        dialog.show();
    }

    private void renderCurrentStep() {
        List<Integer> vis = getVisibleStepIndices();
        if (vis.isEmpty()) {
            /* Never auto-install if dynamic visibility leaves 0 steps — keep dialog open for explicit Install or Cancel */
            stepMetaTv.setText(LauncherI18n.t(activity, "Pronto para instalar"));
            theme.styleActionButton(activity, prevBtn, false, true, false);
            nextBtn.setText(LauncherI18n.t(activity, "Instalar ✓"));
            groupsContainer.removeAllViews();
            return;
        }
        if (currentVisibleIdx >= vis.size()) currentVisibleIdx = vis.size() - 1;
        final int stepIdx = vis.get(currentVisibleIdx);
        final FomodParser.InstallStep step = cfg.installSteps.get(stepIdx);
        final Map<String, String> flags = computeFlagsUpToStep(stepIdx);

        stepMetaTv.setText(LauncherI18n.t(activity, "Etapa ") + (currentVisibleIdx + 1) + "/" + vis.size() + " — " + step.name);
        theme.styleActionButton(activity, prevBtn, false, currentVisibleIdx == 0, false);
        nextBtn.setText(LauncherI18n.t(activity, (currentVisibleIdx + 1 < vis.size()) ? "Próximo ▶" : "Instalar ✓"));

        groupsContainer.removeAllViews();
        final Map<Integer, Set<Integer>> stepSel = selections.get(stepIdx);
        int dp8 = LauncherTheme.dp(activity, 8);
        int dp10 = LauncherTheme.dp(activity, 10);

        FomodParser.PluginOption firstHighlighted = null;

        for (int gi = 0; gi < step.groups.size(); gi++) {
            final int fGi = gi;
            final FomodParser.OptionGroup g = step.groups.get(gi);
            final Set<Integer> sel = stepSel != null ? stepSel.get(gi) : new HashSet<Integer>();
            final boolean isSingle = "SelectExactlyOne".equalsIgnoreCase(g.type) || "SelectAtMostOne".equalsIgnoreCase(g.type);
            final boolean isAll = "SelectAll".equalsIgnoreCase(g.type);

            LinearLayout gCard = new LinearLayout(activity);
            gCard.setOrientation(LinearLayout.VERTICAL);
            gCard.setBackground(theme.rowCardBg(activity, false));
            gCard.setPadding(dp10, dp8, dp10, dp8);
            LinearLayout.LayoutParams gLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            gLp.bottomMargin = dp8;

            TextView gHead = new TextView(activity);
            gHead.setText(g.name + "  [" + translateGroupRule(g.type) + "]");
            gHead.setTextColor(theme.frost);
            gHead.setTextSize(12.5f);
            gHead.setTypeface(Typeface.SANS_SERIF, Typeface.BOLD);
            gHead.setPadding(0, 0, 0, dp8 / 2);
            gCard.addView(gHead);

            for (int pi = 0; pi < g.plugins.size(); pi++) {
                final int fPi = pi;
                final FomodParser.PluginOption opt = g.plugins.get(pi);
                final String pType = FomodParser.resolvePluginType(opt, flags, env);
                final boolean notUsable = "NotUsable".equalsIgnoreCase(pType);
                final boolean required = isAll || "Required".equalsIgnoreCase(pType);
                final boolean checked = sel != null && sel.contains(pi);

                if (firstHighlighted == null && checked) firstHighlighted = opt;

                LinearLayout row = new LinearLayout(activity);
                row.setOrientation(LinearLayout.HORIZONTAL);
                row.setGravity(Gravity.CENTER_VERTICAL);
                row.setPadding(dp8 / 2, dp8 / 2, dp8 / 2, dp8 / 2);

                final View ctrl;
                if (isSingle) {
                    RadioButton rb = new RadioButton(activity);
                    rb.setButtonTintList(android.content.res.ColorStateList.valueOf(theme.frost));
                    rb.setChecked(checked);
                    rb.setEnabled(!notUsable && !required);
                    ctrl = rb;
                } else {
                    CheckBox cb = new CheckBox(activity);
                    theme.styleCheckBox(cb);
                    cb.setChecked(checked);
                    cb.setEnabled(!notUsable && !required);
                    ctrl = cb;
                }
                row.addView(ctrl);

                String suffix = "";
                if ("Recommended".equalsIgnoreCase(pType)) suffix = "  (" + LauncherI18n.t(activity, "Recomendado") + ")";
                else if ("Required".equalsIgnoreCase(pType)) suffix = "  (" + LauncherI18n.t(activity, "Obrigatório") + ")";
                else if (notUsable) suffix = "  (" + LauncherI18n.t(activity, "Indisponível") + ")";

                TextView lbl = new TextView(activity);
                lbl.setText(opt.name + suffix);
                lbl.setTextColor(notUsable ? theme.muted : (checked ? theme.frost : theme.text));
                lbl.setTextSize(12.5f);
                lbl.setPadding(dp8 / 2, 0, 0, 0);
                row.addView(lbl, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

                View.OnClickListener clickAction = new View.OnClickListener() {
                    @Override public void onClick(View v) {
                        showOptionDetails(opt);
                        if (notUsable || required || sel == null) return;
                        if (isSingle) {
                            if ("SelectAtMostOne".equalsIgnoreCase(g.type) && sel.contains(fPi)) {
                                sel.remove(fPi);
                            } else {
                                sel.clear();
                                sel.add(fPi);
                            }
                        } else {
                            if (sel.contains(fPi)) sel.remove(fPi);
                            else sel.add(fPi);
                        }
                        renderCurrentStep();
                    }
                };
                row.setOnClickListener(clickAction);
                ctrl.setOnClickListener(clickAction);
                gCard.addView(row);
            }
            groupsContainer.addView(gCard, gLp);
        }

        if (firstHighlighted != null) {
            showOptionDetails(firstHighlighted);
        } else if (!step.groups.isEmpty() && !step.groups.get(0).plugins.isEmpty()) {
            showOptionDetails(step.groups.get(0).plugins.get(0));
        } else {
            descTitleTv.setText(inspection.info.name);
            descBodyTv.setText(inspection.info.description);
            loadPreviewAsync(cfg.moduleImagePath);
        }
    }

    private void showOptionDetails(FomodParser.PluginOption opt) {
        descTitleTv.setText(opt.name);
        descBodyTv.setText(opt.description.isEmpty() ? LauncherI18n.t(activity, "Sem descrição adicional.") : opt.description);
        String img = !opt.imagePath.isEmpty() ? opt.imagePath : cfg.moduleImagePath;
        loadPreviewAsync(img);
    }

    private void loadPreviewAsync(final String relPath) {
        if (relPath == null || relPath.isEmpty()) {
            previewImg.setImageBitmap(null);
            return;
        }
        final String fullEntry = FomodParser.joinRel(cfg.fomodBasePrefix, relPath);
        Bitmap cached = previewCache.get(fullEntry);
        if (cached != null) {
            previewImg.setImageBitmap(cached);
            return;
        }
        previewImg.setImageBitmap(null);
        new Thread(new Runnable() {
            @Override public void run() {
                byte[] bytes = ArchiveExtractor.readEntryBytes(inspection.archiveFile, fullEntry, 4 * 1024 * 1024);
                if (bytes != null && bytes.length > 32) {
                    BitmapFactory.Options opts = new BitmapFactory.Options();
                    opts.inSampleSize = bytes.length > 1024 * 1024 ? 2 : 1;
                    final Bitmap bmp = BitmapFactory.decodeByteArray(bytes, 0, bytes.length, opts);
                    if (bmp != null) {
                        previewCache.put(fullEntry, bmp);
                        activity.runOnUiThread(new Runnable() {
                            @Override public void run() { previewImg.setImageBitmap(bmp); }
                        });
                    }
                }
            }
        }).start();
    }

    private boolean validateCurrentStep() {
        List<Integer> vis = getVisibleStepIndices();
        if (currentVisibleIdx >= vis.size()) return true;
        int stepIdx = vis.get(currentVisibleIdx);
        FomodParser.InstallStep step = cfg.installSteps.get(stepIdx);
        Map<Integer, Set<Integer>> stepSel = selections.get(stepIdx);
        for (int gi = 0; gi < step.groups.size(); gi++) {
            FomodParser.OptionGroup g = step.groups.get(gi);
            Set<Integer> sel = stepSel != null ? stepSel.get(gi) : null;
            int cnt = sel != null ? sel.size() : 0;
            if ("SelectExactlyOne".equalsIgnoreCase(g.type) && cnt != 1) {
                Toast.makeText(activity, LauncherI18n.t(activity, "Selecione exatamente 1 opção em: ") + g.name, Toast.LENGTH_SHORT).show();
                return false;
            }
            if ("SelectAtLeastOne".equalsIgnoreCase(g.type) && cnt < 1) {
                Toast.makeText(activity, LauncherI18n.t(activity, "Selecione ao menos 1 opção em: ") + g.name, Toast.LENGTH_SHORT).show();
                return false;
            }
        }
        return true;
    }

    private void finishWizard() {
        if (cancelled || completed) return;
        completed = true;
        if (dialog != null && dialog.isShowing()) {
            try { dialog.dismiss(); } catch (Throwable ignored) {}
        }
        List<FomodParser.PluginOption> chosen = new ArrayList<>();
        Map<String, String> finalFlags = new HashMap<>();
        List<Integer> vis = getVisibleStepIndices();
        for (int stepIdx : vis) {
            FomodParser.InstallStep step = cfg.installSteps.get(stepIdx);
            Map<Integer, Set<Integer>> stepSel = selections.get(stepIdx);
            if (stepSel == null) continue;
            for (int gi = 0; gi < step.groups.size(); gi++) {
                Set<Integer> sel = stepSel.get(gi);
                if (sel == null) continue;
                FomodParser.OptionGroup g = step.groups.get(gi);
                for (int pi : sel) {
                    if (pi >= 0 && pi < g.plugins.size()) {
                        FomodParser.PluginOption p = g.plugins.get(pi);
                        chosen.add(p);
                        for (FomodParser.FlagSetter fs : p.conditionFlags) {
                            finalFlags.put(fs.name, fs.value);
                        }
                    }
                }
            }
        }
        Map<String, String> plan = FomodParser.resolveInstallMap(cfg, inspection.entries, chosen, finalFlags, env);
        if (listener != null) {
            listener.onComplete(inspection.info.name, plan);
        }
    }

    private String translateGroupRule(String type) {
        if ("SelectExactlyOne".equalsIgnoreCase(type)) return LauncherI18n.t(activity, "Escolha 1");
        if ("SelectAtMostOne".equalsIgnoreCase(type)) return LauncherI18n.t(activity, "Opcional (máx. 1)");
        if ("SelectAtLeastOne".equalsIgnoreCase(type)) return LauncherI18n.t(activity, "Mínimo 1");
        if ("SelectAll".equalsIgnoreCase(type)) return LauncherI18n.t(activity, "Todos obrigatórios");
        return LauncherI18n.t(activity, "Múltipla escolha");
    }
}
