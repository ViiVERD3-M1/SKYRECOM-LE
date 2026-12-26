package com.skyrecom.le;

import android.content.Context;
import android.util.Log;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;

/**
 * Embedded Android ARM64 Behavior Engine orchestrator (Epimetheus / Pandora LE + skyrecom_hkxc).
 *
 * Uses native ARM64 binaries packaged in nativeLibraryDir:
 *  - libskyrecom_epimetheus.so (.NET 10 NativeAOT GPLv3 behavior compiler)
 *  - libskyrecom_hkxc.so       (Rust serde-hkx Apache-2.0/MIT LE 32-bit HKX serializer)
 * and base behavior templates unpacked lazily from assets/behavior_templates.7z.
 */
public final class BehaviorEngineManager {
    private static final String TAG = "SKYRECOM_BEHAVIOR";
    public static final String OUTPUT_MOD_ID = "epimetheus_output";
    public static final String OUTPUT_MOD_NAME = "Epimetheus Output (Animações)";
    private static final String TEMPLATES_ASSET = "behavior_templates.7z";
    private static final String TEMPLATES_VERSION_MARKER = ".version_0_3_1_le";

    public static final class BehaviorPatch {
        public String code = "";
        public String name = "";
        public String author = "";
        public String format = "Nemesis"; /* Nemesis | Pandora */
        public boolean isCore = false;
        public boolean isPandora = false;
        public boolean enabled = true;
        public boolean pending = false;
    }

    public static final class FnisAnimList {
        public String name = "";
        public String actor = "character";
        public String path = "";
        public boolean pending = false;
    }

    public static final class SavedState {
        public String fingerprint = "";
        public long generatedAtMs = 0L;
        public int hkxCount = 0;
        public long durationMs = 0L;
        public final Set<String> enabledCodes = new HashSet<>();
        public final Set<String> disabledCodes = new HashSet<>();
        public final Set<String> generatedPatchCodes = new HashSet<>();
        public final Set<String> generatedFnisKeys = new HashSet<>();
    }

    public static final class ScanResult {
        public boolean ok = false;
        public String error = "";
        public final List<BehaviorPatch> patches = new ArrayList<>();
        public final List<FnisAnimList> fnisLists = new ArrayList<>();
        public String fingerprint = "";
        public SavedState lastState = new SavedState();
        public boolean outputModInstalled = false;
        public boolean needsGeneration = false;
    }

    public static final class RunResult {
        public boolean ok = false;
        public String error = "";
        public int hkxCount = 0;
        public long durationMs = 0L;
        public String logPath = "";
    }

    public interface RunCallback {
        void onProgress(int percent, String statusText);
        void onLogLine(String level, String line);
    }

    private BehaviorEngineManager() {}

    public static File getEpimetheusBinary(Context ctx) {
        return new File(ctx.getApplicationInfo().nativeLibraryDir, "libskyrecom_epimetheus.so");
    }

    public static File getHkxcBinary(Context ctx) {
        return new File(ctx.getApplicationInfo().nativeLibraryDir, "libskyrecom_hkxc.so");
    }

    public static boolean isEngineAvailable(Context ctx) {
        return getEpimetheusBinary(ctx).isFile() && getHkxcBinary(ctx).isFile();
    }

    private static File getEngineBaseDir(Context ctx) {
        File d = new File(ctx.getFilesDir(), "behavior_engine");
        if (!d.exists()) d.mkdirs();
        return d;
    }

    private static File getTemplatesDir(Context ctx) {
        return new File(getEngineBaseDir(ctx), "templates");
    }

    private static File getEnvDir(Context ctx) {
        File d = new File(getEngineBaseDir(ctx), "env");
        if (!d.exists()) d.mkdirs();
        return d;
    }

    private static File getSessionsDir(Context ctx) {
        File d = new File(getEngineBaseDir(ctx), "sessions");
        if (!d.exists()) d.mkdirs();
        return d;
    }

    private static File getStateFile(String gameRoot) {
        return new File(new File(gameRoot, "SKYRECOM/Mods"), "behavior_state.json");
    }

    /** Lazily unpacks assets/behavior_templates.7z into filesDir/behavior_engine/templates/ once. */
    public static synchronized File ensureTemplatesExtracted(Context ctx, RunCallback cb) throws Exception {
        File tplDir = getTemplatesDir(ctx);
        File marker = new File(tplDir, TEMPLATES_VERSION_MARKER);
        File fnisStub = new File(tplDir, "FNIS.esp");
        File tplSub = new File(tplDir, "Pandora_Engine/Skyrim/Template");
        if (marker.isFile() && fnisStub.isFile() && tplSub.isDirectory()) {
            return tplDir;
        }
        if (cb != null) {
            cb.onProgress(3, LauncherI18n.t(ctx, "Extraindo templates base de comportamento (1ª execução)..."));
            cb.onLogLine("INFO", "Extracting behavior_templates.7z to internal storage...");
        }
        if (!ArchiveExtractor.isAvailable()) {
            throw new IllegalStateException("Biblioteca libskyrecom_archive.so indisponível: " + ArchiveExtractor.getLoadError());
        }

        ModManager.deleteRecursivePublic(tplDir);
        tplDir.mkdirs();

        File tmp7z = new File(ctx.getCacheDir(), "behavior_templates_unpack.7z");
        try {
            try (InputStream is = ctx.getAssets().open(TEMPLATES_ASSET);
                 FileOutputStream fos = new FileOutputStream(tmp7z)) {
                byte[] buf = new byte[65536];
                int n;
                while ((n = is.read(buf)) > 0) fos.write(buf, 0, n);
            }
            List<ArchiveExtractor.EntryInfo> entries = ArchiveExtractor.listEntries(tmp7z);
            if (entries.isEmpty()) {
                throw new IllegalStateException("Arquivo interno behavior_templates.7z está vazio ou corrompido.");
            }
            List<String> srcPaths = new ArrayList<>();
            List<String> dstPaths = new ArrayList<>();
            for (ArchiveExtractor.EntryInfo e : entries) {
                if (e.isDir) continue;
                String rel = e.path.replace('\\', '/');
                while (rel.startsWith("./")) rel = rel.substring(2);
                while (rel.startsWith("/")) rel = rel.substring(1);
                if (rel.isEmpty() || rel.contains("..")) continue;
                srcPaths.add(e.path);
                dstPaths.add(new File(tplDir, rel).getAbsolutePath());
            }
            int rc = ArchiveExtractor.extractMapped(tmp7z, srcPaths, dstPaths, null);
            if (rc < 0) {
                throw new IllegalStateException("Falha ao extrair templates base (rc=" + rc + ").");
            }
            try (FileOutputStream fos = new FileOutputStream(marker)) {
                fos.write("0.3.1-le\n".getBytes(StandardCharsets.UTF_8));
            }
            return tplDir;
        } finally {
            if (tmp7z.exists()) tmp7z.delete();
        }
    }

    /** Fast check for launcher badge: returns true if installed mods include animation patches needing regeneration. */
    public static boolean quickHasPendingAnimations(String gameRoot, List<ModManager.ModEntry> mods) {
        if (gameRoot == null || gameRoot.isEmpty() || mods == null) return false;
        boolean hasAnimMod = false;
        boolean hasOutput = false;
        for (ModManager.ModEntry m : mods) {
            if (m == null) continue;
            if (OUTPUT_MOD_ID.equals(m.id) && m.enabled) hasOutput = true;
            else if (m.enabled && ModManager.containsBehaviorOrFnisFiles(m)) hasAnimMod = true;
        }
        if (!hasAnimMod) return false;
        if (!hasOutput) return true;
        SavedState st = loadSavedState(gameRoot);
        if (st.generatedAtMs <= 0L) return true;
        String currentFp = computeQuickFingerprint(gameRoot);
        return !currentFp.equals(st.fingerprint);
    }

    public static SavedState loadSavedState(String gameRoot) {
        SavedState st = new SavedState();
        File f = getStateFile(gameRoot);
        if (!f.isFile()) return st;
        try {
            byte[] data = readAllBytes(f);
            JSONObject o = new JSONObject(new String(data, StandardCharsets.UTF_8));
            st.fingerprint = o.optString("fingerprint", "");
            st.generatedAtMs = o.optLong("generatedAtMs", 0L);
            st.hkxCount = o.optInt("hkxCount", 0);
            st.durationMs = o.optLong("durationMs", 0L);
            JSONArray arr = o.optJSONArray("enabledCodes");
            if (arr != null) {
                for (int i = 0; i < arr.length(); i++) {
                    String c = arr.optString(i, "");
                    if (!c.isEmpty()) st.enabledCodes.add(c.toLowerCase(Locale.ROOT));
                }
            }
            JSONArray disArr = o.optJSONArray("disabledCodes");
            if (disArr != null) {
                for (int i = 0; i < disArr.length(); i++) {
                    String c = disArr.optString(i, "");
                    if (!c.isEmpty()) st.disabledCodes.add(c.toLowerCase(Locale.ROOT));
                }
            }
            JSONArray gpArr = o.optJSONArray("generatedPatchCodes");
            if (gpArr != null) {
                for (int i = 0; i < gpArr.length(); i++) {
                    String c = gpArr.optString(i, "");
                    if (!c.isEmpty()) st.generatedPatchCodes.add(c.toLowerCase(Locale.ROOT));
                }
            }
            JSONArray gfArr = o.optJSONArray("generatedFnisKeys");
            if (gfArr != null) {
                for (int i = 0; i < gfArr.length(); i++) {
                    String c = gfArr.optString(i, "");
                    if (!c.isEmpty()) st.generatedFnisKeys.add(c.toLowerCase(Locale.ROOT));
                }
            }
        } catch (Throwable ignored) {}
        return st;
    }

    public static String fnisKey(String actor, String name) {
        String a = (actor == null || actor.isEmpty()) ? "character" : actor;
        String n = name == null ? "" : name;
        return (a + "/" + n).toLowerCase(Locale.ROOT);
    }

    private static File findDirCI(File root, String... segs) {
        if (root == null || !root.isDirectory()) return null;
        File cur = root;
        for (String seg : segs) {
            File direct = new File(cur, seg);
            if (direct.isDirectory()) {
                cur = direct;
                continue;
            }
            File[] list = cur.listFiles();
            File hit = null;
            if (list != null) {
                for (File f : list) {
                    if (f.isDirectory() && f.getName().equalsIgnoreCase(seg)) {
                        hit = f;
                        break;
                    }
                }
            }
            if (hit == null) return null;
            cur = hit;
        }
        return cur;
    }

    private static File findFileCI(File dir, String name) {
        if (dir == null || !dir.isDirectory()) return null;
        File direct = new File(dir, name);
        if (direct.isFile()) return direct;
        File[] list = dir.listFiles();
        if (list != null) {
            for (File f : list) {
                if (f.isFile() && f.getName().equalsIgnoreCase(name)) return f;
            }
        }
        return null;
    }

    /** Returns true if OAR animations were generated (e.g. XPMSE / FNIS AA / MCO) but Themis.dll is not installed. */
    public static boolean needsThemisOarHint(String gameRoot) {
        if (gameRoot == null || gameRoot.isEmpty()) return false;
        File dataDir = new File(gameRoot, "Data");
        File oarDir = findDirCI(dataDir, "meshes", "actors", "character", "animations", "OpenAnimationReplacer");
        if (oarDir == null) return false;
        File[] subs = oarDir.listFiles();
        if (subs == null || subs.length == 0) return false;
        File pluginsDir = findDirCI(dataDir, "SKSE", "Plugins");
        if (pluginsDir != null) {
            File[] dlls = pluginsDir.listFiles();
            if (dlls != null) {
                for (File f : dlls) {
                    String n = f.getName().toLowerCase(Locale.ROOT);
                    if (n.endsWith(".dll") && (n.contains("themis") || n.contains("openanimationreplacer"))) {
                        return false;
                    }
                }
            }
        }
        return true;
    }

    private static Set<String> collectCurrentFnisKeys(String gameRoot) {
        Set<String> out = new HashSet<>();
        try {
            File actorsDir = findDirCI(new File(gameRoot, "Data"), "meshes", "actors");
            if (actorsDir == null || !actorsDir.isDirectory()) return out;
            File[] actors = actorsDir.listFiles();
            if (actors == null) return out;
            for (File act : actors) {
                File animDir = findDirCI(act, "animations");
                if (animDir == null || !animDir.isDirectory()) continue;
                File[] subs = animDir.listFiles();
                if (subs == null) continue;
                for (File sub : subs) {
                    if (!sub.isDirectory()) continue;
                    File[] files = sub.listFiles();
                    if (files == null) continue;
                    for (File f : files) {
                        String n = f.getName().toLowerCase(Locale.ROOT);
                        if (n.startsWith("fnis_") && n.endsWith("_list.txt")) {
                            out.add(fnisKey(act.getName(), sub.getName()));
                            break;
                        }
                    }
                }
            }
        } catch (Throwable ignored) {}
        return out;
    }

    private static void saveState(String gameRoot, SavedState st) {
        try {
            File f = getStateFile(gameRoot);
            File p = f.getParentFile();
            if (p != null && !p.exists()) p.mkdirs();
            JSONObject o = new JSONObject();
            o.put("fingerprint", st.fingerprint != null ? st.fingerprint : "");
            o.put("generatedAtMs", st.generatedAtMs);
            o.put("hkxCount", st.hkxCount);
            o.put("durationMs", st.durationMs);
            JSONArray arr = new JSONArray();
            List<String> sorted = new ArrayList<>(st.enabledCodes);
            Collections.sort(sorted);
            for (String c : sorted) arr.put(c);
            o.put("enabledCodes", arr);
            JSONArray disArr = new JSONArray();
            List<String> disSorted = new ArrayList<>(st.disabledCodes);
            Collections.sort(disSorted);
            for (String c : disSorted) disArr.put(c);
            o.put("disabledCodes", disArr);
            JSONArray gpArr = new JSONArray();
            List<String> gpSorted = new ArrayList<>(st.generatedPatchCodes);
            Collections.sort(gpSorted);
            for (String c : gpSorted) gpArr.put(c);
            o.put("generatedPatchCodes", gpArr);
            JSONArray gfArr = new JSONArray();
            List<String> gfSorted = new ArrayList<>(st.generatedFnisKeys);
            Collections.sort(gfSorted);
            for (String c : gfSorted) gfArr.put(c);
            o.put("generatedFnisKeys", gfArr);
            try (FileOutputStream fos = new FileOutputStream(f)) {
                fos.write(o.toString(2).getBytes(StandardCharsets.UTF_8));
            }
        } catch (Throwable t) {
            Log.w(TAG, "Failed saving behavior_state.json", t);
        }
    }

    /** Computes a fast deterministic fingerprint of Nemesis/Pandora mod dirs + FNIS lists in Data/. */
    public static String computeQuickFingerprint(String gameRoot) {
        try {
            File dataDir = new File(gameRoot, "Data");
            List<String> sigs = new ArrayList<>();
            scanModDirSignatures(findDirCI(dataDir, "Nemesis_Engine", "mod"), "nem", sigs);
            scanModDirSignatures(findDirCI(dataDir, "Pandora_Engine", "mod"), "pan", sigs);
            File actorsDir = findDirCI(dataDir, "meshes", "actors");
            if (actorsDir != null && actorsDir.isDirectory()) {
                File[] actors = actorsDir.listFiles();
                if (actors != null) {
                    for (File act : actors) {
                        File animDir = findDirCI(act, "animations");
                        if (animDir == null || !animDir.isDirectory()) continue;
                        File[] subs = animDir.listFiles();
                        if (subs == null) continue;
                        for (File sub : subs) {
                            if (!sub.isDirectory()) continue;
                            File[] files = sub.listFiles();
                            if (files == null) continue;
                            for (File f : files) {
                                String n = f.getName().toLowerCase(Locale.ROOT);
                                if (n.startsWith("fnis_") && n.endsWith("_list.txt")) {
                                    sigs.add("fnis:" + act.getName().toLowerCase(Locale.ROOT)
                                        + "/" + sub.getName().toLowerCase(Locale.ROOT)
                                        + "/" + n + ":" + f.length());
                                }
                            }
                        }
                    }
                }
            }
            Collections.sort(sigs);
            MessageDigest md = MessageDigest.getInstance("SHA-256");
            for (String s : sigs) {
                md.update(s.getBytes(StandardCharsets.UTF_8));
                md.update((byte) '\n');
            }
            byte[] digest = md.digest();
            StringBuilder sb = new StringBuilder(digest.length * 2);
            for (byte b : digest) sb.append(String.format(Locale.US, "%02x", b & 0xFF));
            return sb.toString();
        } catch (Throwable t) {
            return "";
        }
    }

    private static void scanModDirSignatures(File root, String tag, List<String> out) {
        if (root == null || !root.isDirectory()) return;
        File[] children = root.listFiles();
        if (children == null) return;
        for (File c : children) {
            if (!c.isDirectory()) continue;
            File info = findFileCI(c, "nem".equals(tag) ? "info.ini" : "info.xml");
            if (info != null && info.isFile()) {
                out.add(tag + ":" + c.getName().toLowerCase(Locale.ROOT) + ":" + info.length());
            }
        }
    }

    /** Runs native --scan on the current Skyrim Data/ directory. */
    public static ScanResult scan(Context ctx, String gameRoot) {
        ScanResult sr = new ScanResult();
        if (gameRoot == null || gameRoot.isEmpty()) {
            sr.error = LauncherI18n.t(ctx, "Pasta do Skyrim LE não configurada.");
            return sr;
        }
        if (!isEngineAvailable(ctx)) {
            sr.error = LauncherI18n.t(ctx, "Binários nativos do Gerador de Animações não encontrados neste APK.");
            return sr;
        }
        try {
            File tplDir = ensureTemplatesExtracted(ctx, null);
            File epimetheus = getEpimetheusBinary(ctx);
            ProcessBuilder pb = new ProcessBuilder(
                epimetheus.getAbsolutePath(),
                "--scan",
                "--game", gameRoot,
                "--data", tplDir.getAbsolutePath()
            );
            applyAndroidEnv(ctx, pb);
            pb.redirectErrorStream(true);
            Process proc = pb.start();
            StringBuilder out = new StringBuilder();
            try (BufferedReader br = new BufferedReader(new InputStreamReader(proc.getInputStream(), StandardCharsets.UTF_8))) {
                String line;
                while ((line = br.readLine()) != null) out.append(line).append('\n');
            }
            int code = proc.waitFor();
            String raw = out.toString().trim();
            int jsonStart = raw.indexOf('{');
            if (code != 0 || jsonStart < 0) {
                sr.error = "Falha ao escanear animações (rc=" + code + "): " + raw;
                return sr;
            }
            JSONObject obj = new JSONObject(raw.substring(jsonStart));
            sr.ok = obj.optBoolean("ok", false);
            sr.lastState = loadSavedState(gameRoot);
            sr.fingerprint = computeQuickFingerprint(gameRoot);

            ModManager mm = new ModManager(gameRoot);
            for (ModManager.ModEntry m : mm.loadMods()) {
                if (OUTPUT_MOD_ID.equals(m.id) && m.enabled) {
                    sr.outputModInstalled = true;
                    break;
                }
            }

            JSONArray patchesArr = obj.optJSONArray("patches");
            if (patchesArr != null) {
                for (int i = 0; i < patchesArr.length(); i++) {
                    JSONObject p = patchesArr.optJSONObject(i);
                    if (p == null) continue;
                    BehaviorPatch bp = new BehaviorPatch();
                    bp.code = p.optString("code", "");
                    bp.name = p.optString("name", bp.code);
                    bp.author = p.optString("author", "");
                    bp.format = p.optString("format", "Nemesis");
                    bp.isCore = p.optBoolean("isCore", false);
                    bp.isPandora = p.optBoolean("isPandora", false);
                    String codeLo = bp.code.toLowerCase(Locale.ROOT);
                    if (bp.isPandora) {
                        bp.enabled = true;
                    } else if (bp.isCore) {
                        /* Optional engine compatibility patches stay off unless explicitly enabled */
                        bp.enabled = sr.lastState.enabledCodes.contains(codeLo);
                    } else {
                        /* User-installed Nemesis/Pandora patches always default ON unless explicitly unchecked */
                        bp.enabled = !sr.lastState.disabledCodes.contains(codeLo);
                    }
                    sr.patches.add(bp);
                }
            }

            JSONArray fnisArr = obj.optJSONArray("fnisLists");
            if (fnisArr != null) {
                for (int i = 0; i < fnisArr.length(); i++) {
                    JSONObject f = fnisArr.optJSONObject(i);
                    if (f == null) continue;
                    FnisAnimList fl = new FnisAnimList();
                    fl.name = f.optString("name", "");
                    fl.actor = f.optString("actor", "character");
                    fl.path = f.optString("path", "");
                    sr.fnisLists.add(fl);
                }
            }

            boolean hasUserAnims = !sr.fnisLists.isEmpty();
            if (!hasUserAnims) {
                for (BehaviorPatch bp : sr.patches) {
                    if (!bp.isCore) { hasUserAnims = true; break; }
                }
            }
            sr.needsGeneration = hasUserAnims
                && (!sr.outputModInstalled || sr.lastState.generatedAtMs == 0L || !sr.fingerprint.equals(sr.lastState.fingerprint));

            /* Mark individual pending items (newly installed/changed Nemesis/Pandora patches or FNIS lists) */
            if (sr.needsGeneration) {
                boolean neverGenerated = !sr.outputModInstalled || sr.lastState.generatedAtMs == 0L;
                boolean hasGranularHistory = !sr.lastState.generatedPatchCodes.isEmpty() || !sr.lastState.generatedFnisKeys.isEmpty();
                int pendingCount = 0;
                for (BehaviorPatch bp : sr.patches) {
                    if (bp.isCore) {
                        bp.pending = false;
                    } else if (neverGenerated || !hasGranularHistory) {
                        bp.pending = true;
                    } else {
                        bp.pending = !sr.lastState.generatedPatchCodes.contains(bp.code.toLowerCase(Locale.ROOT));
                    }
                    if (bp.pending) pendingCount++;
                }
                for (FnisAnimList fl : sr.fnisLists) {
                    if (neverGenerated || !hasGranularHistory) {
                        fl.pending = true;
                    } else {
                        fl.pending = !sr.lastState.generatedFnisKeys.contains(fnisKey(fl.actor, fl.name));
                    }
                    if (fl.pending) pendingCount++;
                }
                /* If fingerprint changed in-place (e.g., updated file size of an already-known mod), highlight all user items */
                if (pendingCount == 0) {
                    for (BehaviorPatch bp : sr.patches) {
                        if (!bp.isCore) bp.pending = true;
                    }
                    for (FnisAnimList fl : sr.fnisLists) {
                        fl.pending = true;
                    }
                }
            }
            return sr;
        } catch (Throwable t) {
            Log.e(TAG, "scan failed", t);
            sr.ok = false;
            sr.error = t.getMessage() != null ? t.getMessage() : t.toString();
            return sr;
        }
    }

    /**
     * Runs the native Epimetheus LE behavior compiler + skyrecom_hkxc on-device,
     * then atomically deploys READY-TO-TEST into ModManager as "Epimetheus Output (Animações)".
     */
    public static RunResult generate(
            Context ctx,
            String gameRoot,
            List<String> enabledPatchCodes,
            RunCallback cb) {
        return generate(ctx, gameRoot, enabledPatchCodes, null, cb);
    }

    public static RunResult generate(
            Context ctx,
            String gameRoot,
            List<String> enabledPatchCodes,
            List<String> disabledPatchCodes,
            RunCallback cb) {
        RunResult rr = new RunResult();
        if (gameRoot == null || gameRoot.isEmpty()) {
            rr.error = LauncherI18n.t(ctx, "Pasta do Skyrim LE não configurada.");
            return rr;
        }
        if (!isEngineAvailable(ctx)) {
            rr.error = LauncherI18n.t(ctx, "Binários nativos do Gerador de Animações não encontrados.");
            return rr;
        }

        File sessionDir = null;
        try {
            File tplDir = ensureTemplatesExtracted(ctx, cb);
            File sessionsRoot = getSessionsDir(ctx);
            /* Clean previous temporary sessions so internal app storage never bloats */
            File[] oldSessions = sessionsRoot.listFiles();
            if (oldSessions != null) {
                for (File old : oldSessions) ModManager.deleteRecursivePublic(old);
            }
            sessionDir = new File(sessionsRoot, "run_" + System.currentTimeMillis());
            sessionDir.mkdirs();

            /* Temporarily undeploy old Epimetheus Output before running so Epimetheus never reads stale output files */
            ModManager mm = new ModManager(gameRoot);
            if (cb != null) {
                cb.onProgress(6, LauncherI18n.t(ctx, "Preparando Data/ (removendo saída anterior)..."));
                cb.onLogLine("INFO", "Cleaning previous Epimetheus output before compilation...");
            }
            mm.uninstallMod(OUTPUT_MOD_ID);

            StringBuilder csv = new StringBuilder();
            Set<String> enabledSet = new HashSet<>();
            if (enabledPatchCodes != null) {
                for (String c : enabledPatchCodes) {
                    if (c == null || c.trim().isEmpty()) continue;
                    String trimmed = c.trim();
                    if (csv.length() > 0) csv.append(',');
                    csv.append(trimmed);
                    enabledSet.add(trimmed.toLowerCase(Locale.ROOT));
                }
            }

            List<String> cmd = new ArrayList<>();
            cmd.add(getEpimetheusBinary(ctx).getAbsolutePath());
            cmd.add("--run");
            cmd.add("--game");
            cmd.add(gameRoot);
            cmd.add("--data");
            cmd.add(tplDir.getAbsolutePath());
            cmd.add("--output");
            cmd.add(sessionDir.getAbsolutePath());
            cmd.add("--hkxc");
            cmd.add(getHkxcBinary(ctx).getAbsolutePath());
            cmd.add("--skip-zip");
            if (csv.length() > 0) {
                cmd.add("--enable");
                cmd.add(csv.toString());
            }

            ProcessBuilder pb = new ProcessBuilder(cmd);
            applyAndroidEnv(ctx, pb);
            pb.redirectErrorStream(true);
            Process proc = pb.start();

            String resultJsonLine = null;
            StringBuilder tailErrors = new StringBuilder();
            try (BufferedReader br = new BufferedReader(new InputStreamReader(proc.getInputStream(), StandardCharsets.UTF_8))) {
                String line;
                while ((line = br.readLine()) != null) {
                    Log.i(TAG, line);
                    if (line.startsWith("[PROGRESS ")) {
                        int rb = line.indexOf(']');
                        if (rb > 10) {
                            int pct = 50;
                            try { pct = Integer.parseInt(line.substring(10, rb).trim()); } catch (Exception ignored) {}
                            String msg = line.substring(rb + 1).trim();
                            int scaled = Math.min(88, Math.max(8, (int) (pct * 0.85f)));
                            if (cb != null) {
                                cb.onProgress(scaled, msg);
                                cb.onLogLine("STAGE", msg);
                            }
                        }
                    } else if (line.startsWith("[LOG:")) {
                        int rb = line.indexOf(']');
                        String lvl = rb > 5 ? line.substring(5, rb) : "INFO";
                        String msg = rb > 0 ? line.substring(rb + 1).trim() : line;
                        /* Suppress benign upstream FNIS scan misses on DAR/OAR animation folders */
                        if ("WARN".equals(lvl) && msg.endsWith("> FAILED")
                            && (msg.startsWith("FNIS Parser > Scan FNIS Animations > ")
                                || msg.startsWith("FNIS Parser > ProcessFNISAnimationsCreature > "))) {
                            continue;
                        }
                        if (cb != null) cb.onLogLine(lvl, msg);
                    } else if (line.startsWith("[RESULT] ")) {
                        resultJsonLine = line.substring(9).trim();
                    } else if (!line.trim().isEmpty()) {
                        if (cb != null) cb.onLogLine("INFO", line.trim());
                        if (tailErrors.length() < 800) tailErrors.append(line.trim()).append('\n');
                    }
                }
            }

            int exitCode = proc.waitFor();
            if (resultJsonLine == null) {
                rr.ok = false;
                rr.error = "O motor encerrou sem resposta (rc=" + exitCode + "). " + tailErrors.toString().trim();
                return rr;
            }

            JSONObject res = new JSONObject(resultJsonLine);
            boolean engineOk = res.optBoolean("ok", false);
            rr.hkxCount = res.optInt("hkxCount", 0);
            rr.durationMs = res.optLong("durationMs", 0L);
            rr.logPath = res.optString("logFile", "");

            if (!engineOk || exitCode != 0) {
                rr.ok = false;
                rr.error = res.optString("error", LauncherI18n.t(ctx, "Erro desconhecido durante a geração de animações."));
                return rr;
            }

            String readyPath = res.optString("readyDir", "");
            File readyDir = new File(readyPath);
            if (!readyDir.isDirectory()) {
                rr.ok = false;
                rr.error = LauncherI18n.t(ctx, "Diretório READY-TO-TEST não encontrado após compilação.");
                return rr;
            }

            if (cb != null) {
                cb.onProgress(92, LauncherI18n.t(ctx, "Instalando saída compilada no Gerenciador de Mods..."));
                cb.onLogLine("STAGE", "Registering Epimetheus Output (" + rr.hkxCount + " LE .hkx files) in Data/...");
            }

            String desc = "Animações compiladas nativamente para Skyrim LE 32-bit pelo motor Epimetheus Android ARM64 ("
                + rr.hkxCount + " arquivos .hkx). Mantido automaticamente no final da lista para vencer conflitos.";
            mm.installOrUpdateGeneratedMod(
                OUTPUT_MOD_ID,
                OUTPUT_MOD_NAME,
                "Epimetheus / Pandora LE",
                "0.3.1-android",
                desc,
                readyDir,
                (done, total, cur) -> {
                    if (cb != null && total > 0) {
                        int p = 92 + (int) ((done * 7L) / total);
                        cb.onProgress(Math.min(99, p), LauncherI18n.t(ctx, "Aplicando: ") + cur);
                    }
                }
            );

            SavedState st = new SavedState();
            st.fingerprint = computeQuickFingerprint(gameRoot);
            st.generatedAtMs = System.currentTimeMillis();
            st.hkxCount = rr.hkxCount;
            st.durationMs = rr.durationMs;
            st.enabledCodes.addAll(enabledSet);
            if (disabledPatchCodes != null) {
                for (String c : disabledPatchCodes) {
                    if (c != null && !c.trim().isEmpty()) {
                        st.disabledCodes.add(c.trim().toLowerCase(Locale.ROOT));
                    }
                }
            }
            st.generatedPatchCodes.addAll(enabledSet);
            st.generatedFnisKeys.addAll(collectCurrentFnisKeys(gameRoot));
            saveState(gameRoot, st);

            if (cb != null) {
                cb.onProgress(100, LauncherI18n.t(ctx, "Concluído! ") + rr.hkxCount + LauncherI18n.t(ctx, " arquivos .hkx gerados."));
                cb.onLogLine("OK", "Completed in " + String.format(Locale.US, "%.1fs", rr.durationMs / 1000.0) + "!");
            }
            rr.ok = true;
            return rr;
        } catch (Throwable t) {
            Log.e(TAG, "generate failed", t);
            rr.ok = false;
            rr.error = t.getMessage() != null ? t.getMessage() : t.toString();
            return rr;
        } finally {
            if (sessionDir != null && sessionDir.exists()) {
                /* Keep Engine.log copy inside filesDir/behavior_engine/last_engine.log for troubleshooting */
                try {
                    File engLog = new File(sessionDir, "work-in-progress/Engine.log");
                    if (engLog.isFile()) {
                        File savedLog = new File(getEngineBaseDir(ctx), "last_engine.log");
                        try (FileInputStream fis = new FileInputStream(engLog);
                             FileOutputStream fos = new FileOutputStream(savedLog)) {
                            byte[] buf = new byte[32768];
                            int n;
                            while ((n = fis.read(buf)) > 0) fos.write(buf, 0, n);
                        }
                        rr.logPath = savedLog.getAbsolutePath();
                    }
                } catch (Throwable ignored) {}
                ModManager.deleteRecursivePublic(sessionDir);
            }
        }
    }

    private static void applyAndroidEnv(Context ctx, ProcessBuilder pb) {
        File envDir = getEnvDir(ctx);
        File tmpDir = new File(envDir, "tmp");
        tmpDir.mkdirs();
        Map<String, String> env = pb.environment();
        env.put("HOME", envDir.getAbsolutePath());
        env.put("XDG_DATA_HOME", envDir.getAbsolutePath());
        env.put("TMPDIR", tmpDir.getAbsolutePath());
        env.put("DOTNET_SYSTEM_GLOBALIZATION_INVARIANT", "1");
    }

    private static byte[] readAllBytes(File f) throws Exception {
        byte[] data = new byte[(int) f.length()];
        try (FileInputStream fis = new FileInputStream(f)) {
            int off = 0;
            while (off < data.length) {
                int r = fis.read(data, off, data.length - off);
                if (r < 0) break;
                off += r;
            }
        }
        return data;
    }
}
