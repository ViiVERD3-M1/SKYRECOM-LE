package com.skyrecom.le;

import android.content.Context;
import android.os.StatFs;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.zip.CRC32;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import java.util.zip.ZipOutputStream;

/**
 * Clean-room Mod List Packager (.zip with ZIP64 streaming) for SKYRECOM LE.
 *
 * - Exports ONLY currently enabled mods (zero vanilla Skyrim files) + previews + plugin load order.
 * - Uses smart per-entry compression (STORED for already-compressed .bsa/.xwm/.fuz/.ogg/.png/.jpg,
 *   fast DEFLATE level 1 for .esp/.esm/.nif/.dds/.pex/.txt) with 64 KiB streaming buffers (low RAM).
 * - Writes skyrecom_modlist.json as the very first ZIP entry for instant (<5 ms) pre-import inspection.
 * - Supports safe transactional import with duplicate/file-conflict detection and intelligent
 *   plugin load-order merging (Skyrim.esm + official DLCs + USLEEP + all ESMs strictly above ESPs).
 */
public final class ModListPackager {

    public static final String MANIFEST_ENTRY = "skyrecom_modlist.json";
    public static final String FORMAT_MAGIC = "SKYRECOM_LE_MODLIST";

    private static final Set<String> PRECOMPRESSED_EXTS = new HashSet<>(Arrays.asList(
        ".bsa", ".xwm", ".fuz", ".ogg", ".mp3", ".bik", ".png", ".jpg", ".jpeg", ".zip", ".7z", ".rar", ".webp"
    ));

    private static final Set<String> VANILLA_PROTECTED_FILES = new HashSet<>(Arrays.asList(
        "skyrim.esm", "update.esm", "dawnguard.esm", "hearthfires.esm", "dragonborn.esm",
        "skyrim - animations.bsa", "skyrim - interface.bsa", "skyrim - meshes.bsa",
        "skyrim - misc.bsa", "skyrim - shaders.bsa", "skyrim - sounds.bsa",
        "skyrim - textures.bsa", "skyrim - voices.bsa", "skyrim - voicesextra.bsa",
        "update.bsa", "dawnguard.bsa", "hearthfires.bsa", "dragonborn.bsa",
        "highrestexturepack01.esp", "highrestexturepack02.esp", "highrestexturepack03.esp",
        "highrestexturepack01.bsa", "highrestexturepack02.bsa", "highrestexturepack03.bsa"
    ));

    public enum ConflictMode {
        REPLACE_EXISTING,
        KEEP_EXISTING
    }

    public interface ProgressListener {
        void onProgress(int done, int total, String detail);
    }

    public static final class SavedPlugin {
        public String filename = "";
        public boolean active = true;
        public boolean isMaster = false;
    }

    public static final class PackageInfo {
        public long createdAt = 0L;
        public long totalBytes = 0L;
        public final List<ModManager.ModEntry> mods = new ArrayList<>();
        public final List<SavedPlugin> plugins = new ArrayList<>();
    }

    public static final class ConflictReport {
        public int totalImportMods = 0;
        public int totalImportPlugins = 0;
        public long totalImportBytes = 0L;
        public final List<String> duplicateModNames = new ArrayList<>();
        public final List<String> overlappingExistingModNames = new ArrayList<>();
        public int conflictingFileCount = 0;
        /** Map imported mod index -> existing ModEntry (when duplicate) */
        public final Map<Integer, ModManager.ModEntry> duplicateMatchByIndex = new HashMap<>();

        public boolean hasAnyConflict() {
            return !duplicateModNames.isEmpty() || conflictingFileCount > 0;
        }
    }

    public static final class ExportResult {
        public int exportedMods = 0;
        public int exportedFiles = 0;
        public int exportedPlugins = 0;
        public long exportedBytes = 0L;
    }

    public static final class ImportResult {
        public int importedMods = 0;
        public int replacedMods = 0;
        public int skippedMods = 0;
        public int totalPluginsAfter = 0;
    }

    private ModListPackager() {}

    private static String tr(Context ctx, String ptKey) {
        return ctx != null ? LauncherI18n.t(ctx, ptKey) : ptKey;
    }

    /* =========================================================================
     * Export Active Mods + Current Plugin Load Order -> .zip (Streaming)
     * ========================================================================= */

    public static ExportResult exportActiveMods(
            Context ctx,
            ModManager mm,
            OutputStream rawOut,
            AtomicBoolean cancelled,
            ProgressListener cb) throws Exception {
        if (mm == null || rawOut == null) throw new IllegalArgumentException(tr(ctx, "Destino inválido."));

        List<ModManager.ModEntry> allMods = mm.loadMods();
        List<ModManager.ModEntry> activeMods = new ArrayList<>();
        for (ModManager.ModEntry m : allMods) {
            if (m != null && m.enabled && !m.id.isEmpty()) activeMods.add(m);
        }
        if (activeMods.isEmpty()) {
            throw new IllegalStateException(tr(ctx, "Nenhum mod ativo para exportar."));
        }

        List<ModManager.PluginEntry> currentPlugins = mm.loadPlugins();
        Map<String, String> deployedIndex = mm.loadDeployedIndexSnapshot();

        /* Resolve concrete disk source file for every active mod's files (zero vanilla files) */
        final class PlannedFile {
            final ModManager.ModEntry mod;
            final String rel;
            final File srcFile;
            final long length;
            PlannedFile(ModManager.ModEntry m, String rel, File f) {
                this.mod = m;
                this.rel = rel;
                this.srcFile = f;
                this.length = f.length();
            }
        }

        List<PlannedFile> plan = new ArrayList<>();
        Map<String, List<String>> exportedFilesByMod = new HashMap<>();
        long totalBytes = 0L;

        for (ModManager.ModEntry m : activeMods) {
            List<String> validRelList = new ArrayList<>();
            for (String rel : m.files) {
                if (rel == null || rel.isEmpty()) continue;
                String norm = normalizeSafeRelPath(rel);
                if (norm == null) continue;
                String low = norm.toLowerCase(Locale.ROOT);
                if (VANILLA_PROTECTED_FILES.contains(low)) continue;

                File src = resolveModSourceFile(mm, deployedIndex, m.id, norm);
                if (src != null && src.isFile()) {
                    plan.add(new PlannedFile(m, norm, src));
                    validRelList.add(norm);
                    totalBytes += src.length();
                }
            }
            exportedFilesByMod.put(m.id, validRelList);
        }

        /* Build skyrecom_modlist.json (written FIRST in the ZIP for instant pre-import inspection) */
        JSONObject root = new JSONObject();
        root.put("format", FORMAT_MAGIC);
        root.put("schema", 1);
        root.put("createdAt", System.currentTimeMillis());
        root.put("modCount", activeMods.size());
        root.put("totalBytes", totalBytes);

        JSONArray modsArr = new JSONArray();
        List<File> previewFiles = new ArrayList<>();
        List<String> previewZipPaths = new ArrayList<>();
        Set<String> addedPreviews = new HashSet<>();

        for (ModManager.ModEntry m : activeMods) {
            JSONObject mo = new JSONObject();
            mo.put("id", m.id);
            mo.put("name", m.name);
            mo.put("author", m.author);
            mo.put("version", m.version);
            mo.put("description", m.description);
            mo.put("archiveName", m.archiveName);
            mo.put("hasFomod", m.hasFomod);
            mo.put("enabled", true);

            String prevName = "";
            File pf = mm.getPreviewFile(m);
            if (pf != null && pf.isFile() && pf.length() > 0 && pf.length() <= 4L * 1024L * 1024L) {
                prevName = sanitizeSingleFileName(m.previewRelPath);
                if (!prevName.isEmpty() && addedPreviews.add(prevName.toLowerCase(Locale.ROOT))) {
                    previewFiles.add(pf);
                    previewZipPaths.add("previews/" + prevName);
                }
            }
            mo.put("previewRelPath", prevName);

            JSONArray pl = new JSONArray();
            for (String p : m.plugins) pl.put(p);
            mo.put("plugins", pl);

            JSONArray fl = new JSONArray();
            List<String> actualFiles = exportedFilesByMod.get(m.id);
            if (actualFiles != null) {
                for (String rf : actualFiles) fl.put(rf);
            }
            mo.put("files", fl);
            modsArr.put(mo);
        }
        root.put("mods", modsArr);

        JSONArray pluginsArr = new JSONArray();
        for (ModManager.PluginEntry pe : currentPlugins) {
            JSONObject po = new JSONObject();
            po.put("filename", pe.filename);
            po.put("active", pe.active);
            po.put("isMaster", pe.isMaster);
            pluginsArr.put(po);
        }
        root.put("plugins", pluginsArr);

        byte[] manifestBytes = root.toString(2).getBytes(StandardCharsets.UTF_8);

        int totalItems = 1 + previewFiles.size() + plan.size();
        int doneItems = 0;
        byte[] ioBuf = new byte[65536];

        try (ZipOutputStream zos = new ZipOutputStream(new BufferedOutputStream(rawOut, 65536))) {
            zos.setLevel(1); /* Fast deflate for compressible game assets (.nif/.esp/.dds/.pex) */

            /* 1. Manifest entry FIRST */
            ZipEntry me = new ZipEntry(MANIFEST_ENTRY);
            zos.putNextEntry(me);
            zos.write(manifestBytes);
            zos.closeEntry();
            doneItems++;
            if (cb != null) cb.onProgress(doneItems, totalItems, MANIFEST_ENTRY);

            /* 2. Preview thumbnails (STORED) */
            for (int i = 0; i < previewFiles.size(); i++) {
                if (cancelled != null && cancelled.get()) throw new CancelledException();
                writeFileEntry(zos, previewZipPaths.get(i), previewFiles.get(i), true, ioBuf, cancelled);
                doneItems++;
                if (cb != null) cb.onProgress(doneItems, totalItems, previewZipPaths.get(i));
            }

            /* 3. Mod files (smart STORED vs fast DEFLATE) */
            for (int i = 0; i < plan.size(); i++) {
                if (cancelled != null && cancelled.get()) throw new CancelledException();
                PlannedFile pf = plan.get(i);
                String entryPath = "mods/" + pf.mod.id + "/" + pf.rel;
                boolean precompressed = isPrecompressedFile(pf.rel);
                writeFileEntry(zos, entryPath, pf.srcFile, precompressed, ioBuf, cancelled);
                doneItems++;
                if (cb != null && (doneItems == totalItems || (doneItems % 4) == 0 || pf.length >= 2L * 1024L * 1024L)) {
                    cb.onProgress(doneItems, totalItems, pf.mod.name + " (" + pf.rel + ")");
                }
            }
            zos.finish();
        }

        ExportResult res = new ExportResult();
        res.exportedMods = activeMods.size();
        res.exportedFiles = plan.size();
        res.exportedPlugins = currentPlugins.size();
        res.exportedBytes = totalBytes;
        return res;
    }

    /* =========================================================================
     * Fast Pre-Import Inspection + Conflict Analysis
     * ========================================================================= */

    public static PackageInfo inspectPackage(Context ctx, InputStream rawIn) throws Exception {
        if (rawIn == null) throw new IllegalArgumentException(tr(ctx, "Arquivo inválido."));
        byte[] manifestBytes = null;
        try (ZipInputStream zis = new ZipInputStream(new BufferedInputStream(rawIn, 65536))) {
            ZipEntry ze;
            while ((ze = zis.getNextEntry()) != null) {
                if (!ze.isDirectory()) {
                    String name = normalizeSafeRelPath(ze.getName());
                    if (MANIFEST_ENTRY.equalsIgnoreCase(name)) {
                        manifestBytes = readStreamBounded(ctx, zis, 16 * 1024 * 1024);
                        break;
                    }
                }
                zis.closeEntry();
            }
        }
        if (manifestBytes == null || manifestBytes.length == 0) {
            throw new IllegalStateException(tr(ctx, "Arquivo selecionado não é uma Lista de Mods válida do SKYRECOM LE."));
        }

        JSONObject root = new JSONObject(new String(manifestBytes, StandardCharsets.UTF_8));
        if (!FORMAT_MAGIC.equals(root.optString("format", ""))) {
            throw new IllegalStateException(tr(ctx, "Formato de Lista de Mods inválido ou incompatível."));
        }

        PackageInfo info = new PackageInfo();
        info.createdAt = root.optLong("createdAt", 0L);
        info.totalBytes = root.optLong("totalBytes", 0L);

        JSONArray modsArr = root.optJSONArray("mods");
        if (modsArr != null) {
            for (int i = 0; i < modsArr.length(); i++) {
                JSONObject o = modsArr.optJSONObject(i);
                if (o == null) continue;
                ModManager.ModEntry m = new ModManager.ModEntry();
                m.id = ModManager.sanitizeModIdPublic(o.optString("id", o.optString("name", "mod")));
                m.name = o.optString("name", m.id);
                m.author = o.optString("author", "");
                m.version = o.optString("version", "");
                m.description = o.optString("description", "");
                m.archiveName = o.optString("archiveName", "");
                m.hasFomod = o.optBoolean("hasFomod", false);
                m.enabled = true;
                m.previewRelPath = sanitizeSingleFileName(o.optString("previewRelPath", ""));

                JSONArray pl = o.optJSONArray("plugins");
                if (pl != null) {
                    for (int k = 0; k < pl.length(); k++) {
                        String s = pl.optString(k, "").trim();
                        if (!s.isEmpty() && !ModManager.isOfficialMasterName(s)) m.plugins.add(s);
                    }
                }
                JSONArray fl = o.optJSONArray("files");
                if (fl != null) {
                    for (int k = 0; k < fl.length(); k++) {
                        String s = normalizeSafeRelPath(fl.optString(k, ""));
                        if (s != null && !VANILLA_PROTECTED_FILES.contains(s.toLowerCase(Locale.ROOT))) {
                            m.files.add(s);
                        }
                    }
                }
                if (!m.id.isEmpty()) info.mods.add(m);
            }
        }

        JSONArray pluginsArr = root.optJSONArray("plugins");
        if (pluginsArr != null) {
            for (int i = 0; i < pluginsArr.length(); i++) {
                JSONObject po = pluginsArr.optJSONObject(i);
                if (po == null) continue;
                String fn = po.optString("filename", "").trim();
                if (fn.isEmpty()) continue;
                SavedPlugin sp = new SavedPlugin();
                sp.filename = fn;
                sp.active = po.optBoolean("active", true);
                sp.isMaster = po.optBoolean("isMaster", fn.toLowerCase(Locale.ROOT).endsWith(".esm"));
                info.plugins.add(sp);
            }
        }

        if (info.mods.isEmpty()) {
            throw new IllegalStateException(tr(ctx, "Esta Lista de Mods não contém nenhum mod."));
        }
        return info;
    }

    public static ConflictReport analyzeConflicts(ModManager mm, PackageInfo pkg) {
        ConflictReport rep = new ConflictReport();
        rep.totalImportMods = pkg.mods.size();
        rep.totalImportPlugins = pkg.plugins.size();
        rep.totalImportBytes = pkg.totalBytes;

        List<ModManager.ModEntry> existing = mm.loadMods();
        Map<String, ModManager.ModEntry> byId = new HashMap<>();
        Map<String, ModManager.ModEntry> byName = new HashMap<>();
        Map<String, ModManager.ModEntry> byPlugin = new HashMap<>();
        Map<String, ModManager.ModEntry> enabledFileOwner = new HashMap<>();

        for (ModManager.ModEntry em : existing) {
            byId.put(em.id.toLowerCase(Locale.ROOT), em);
            byName.put(em.name.toLowerCase(Locale.ROOT), em);
            for (String p : em.plugins) {
                byPlugin.put(p.toLowerCase(Locale.ROOT), em);
            }
            if (em.enabled) {
                for (String f : em.files) {
                    enabledFileOwner.put(f.toLowerCase(Locale.ROOT), em);
                }
            }
        }

        LinkedHashSet<String> dupNames = new LinkedHashSet<>();
        LinkedHashSet<String> overlapMods = new LinkedHashSet<>();
        Set<String> countedConflictFiles = new HashSet<>();

        for (int i = 0; i < pkg.mods.size(); i++) {
            ModManager.ModEntry im = pkg.mods.get(i);
            ModManager.ModEntry match = byId.get(im.id.toLowerCase(Locale.ROOT));
            if (match == null) match = byName.get(im.name.toLowerCase(Locale.ROOT));
            if (match == null) {
                for (String p : im.plugins) {
                    ModManager.ModEntry pm = byPlugin.get(p.toLowerCase(Locale.ROOT));
                    if (pm != null) { match = pm; break; }
                }
            }
            if (match != null) {
                rep.duplicateMatchByIndex.put(i, match);
                dupNames.add(match.name);
            } else {
                for (String f : im.files) {
                    String fl = f.toLowerCase(Locale.ROOT);
                    ModManager.ModEntry owner = enabledFileOwner.get(fl);
                    if (owner != null) {
                        overlapMods.add(owner.name);
                        countedConflictFiles.add(fl);
                    }
                }
            }
        }

        rep.duplicateModNames.addAll(dupNames);
        rep.overlappingExistingModNames.addAll(overlapMods);
        rep.conflictingFileCount = countedConflictFiles.size();
        return rep;
    }

    /* =========================================================================
     * Transactional Streaming Import + Intelligent Mod & Plugin Merge
     * ========================================================================= */

    public static ImportResult importPackage(
            Context ctx,
            ModManager mm,
            InputStream rawIn,
            PackageInfo pkg,
            ConflictReport report,
            ConflictMode mode,
            AtomicBoolean cancelled,
            ProgressListener cb) throws Exception {
        if (mm == null || rawIn == null || pkg == null) throw new IllegalArgumentException(tr(ctx, "Parâmetros inválidos."));
        if (mode == null) mode = ConflictMode.KEEP_EXISTING;

        /* Pre-flight free space check (require payload + 64 MiB safety margin) */
        long freeBytes = getAvailableBytes(mm.getDataDir());
        if (freeBytes > 0L && pkg.totalBytes > 0L && freeBytes < (pkg.totalBytes + 64L * 1024L * 1024L)) {
            throw new IllegalStateException(tr(ctx, "Espaço livre insuficiente no armazenamento interno (")
                + formatBytes(freeBytes) + tr(ctx, " livres, necessário ~")
                + formatBytes(pkg.totalBytes + 64L * 1024L * 1024L) + ").");
        }

        List<ModManager.ModEntry> existingMods = mm.loadMods();
        List<ModManager.PluginEntry> existingPluginsBefore = mm.loadPlugins();
        Set<String> existingPluginLowerBefore = new HashSet<>();
        for (ModManager.PluginEntry pe : existingPluginsBefore) {
            existingPluginLowerBefore.add(pe.filename.toLowerCase(Locale.ROOT));
        }

        Set<String> usedIds = new HashSet<>();
        for (ModManager.ModEntry em : existingMods) usedIds.add(em.id.toLowerCase(Locale.ROOT));

        /* Plan each imported mod: SKIP, REPLACE(existingId), or NEW(uniqueId) */
        final class ImportModPlan {
            final ModManager.ModEntry src;
            final ModManager.ModEntry existingMatch;
            final boolean skip;
            final boolean replace;
            final String targetId;
            final File extractDir;
            final List<String> extractedFiles = new ArrayList<>();
            ImportModPlan(ModManager.ModEntry src, ModManager.ModEntry match, boolean skip, boolean replace,
                          String targetId, File extractDir) {
                this.src = src;
                this.existingMatch = match;
                this.skip = skip;
                this.replace = replace;
                this.targetId = targetId;
                this.extractDir = extractDir;
            }
        }

        File importTmpRoot = new File(mm.getModsRoot(), ".import_tmp_" + System.currentTimeMillis());
        List<ImportModPlan> plans = new ArrayList<>();
        Map<String, ImportModPlan> planBySrcIdLower = new HashMap<>();
        Map<String, String> previewTargetBySrcNameLower = new HashMap<>();
        int totalExpectedFiles = 0;

        for (int i = 0; i < pkg.mods.size(); i++) {
            ModManager.ModEntry im = pkg.mods.get(i);
            ModManager.ModEntry match = report != null ? report.duplicateMatchByIndex.get(i) : null;
            if (match != null) {
                if (mode == ConflictMode.KEEP_EXISTING) {
                    plans.add(new ImportModPlan(im, match, true, false, match.id, null));
                } else {
                    File tmpDir = new File(importTmpRoot, match.id);
                    ImportModPlan p = new ImportModPlan(im, match, false, true, match.id, tmpDir);
                    plans.add(p);
                    planBySrcIdLower.put(im.id.toLowerCase(Locale.ROOT), p);
                    totalExpectedFiles += Math.max(1, im.files.size());
                    if (!im.previewRelPath.isEmpty()) {
                        String ext = getExt(im.previewRelPath, ".jpg");
                        previewTargetBySrcNameLower.put(im.previewRelPath.toLowerCase(Locale.ROOT), match.id + ext);
                    }
                }
            } else {
                String tid = im.id;
                int suffix = 2;
                while (usedIds.contains(tid.toLowerCase(Locale.ROOT))) {
                    tid = im.id + "_" + suffix++;
                }
                usedIds.add(tid.toLowerCase(Locale.ROOT));
                File tmpDir = new File(importTmpRoot, tid);
                ImportModPlan p = new ImportModPlan(im, null, false, false, tid, tmpDir);
                plans.add(p);
                planBySrcIdLower.put(im.id.toLowerCase(Locale.ROOT), p);
                totalExpectedFiles += Math.max(1, im.files.size());
                if (!im.previewRelPath.isEmpty()) {
                    String ext = getExt(im.previewRelPath, ".jpg");
                    previewTargetBySrcNameLower.put(im.previewRelPath.toLowerCase(Locale.ROOT), tid + ext);
                }
            }
        }

        if (planBySrcIdLower.isEmpty()) {
            ImportResult skippedRes = new ImportResult();
            skippedRes.skippedMods = plans.size();
            skippedRes.totalPluginsAfter = existingPluginsBefore.size();
            return skippedRes;
        }

        File previewsRoot = mm.getPreviewsRoot();
        previewsRoot.mkdirs();
        importTmpRoot.mkdirs();

        byte[] ioBuf = new byte[65536];
        int extractedCount = 0;

        try {
            /* 1. Single-pass streaming extraction into isolated temp dir (transactional!) */
            try (ZipInputStream zis = new ZipInputStream(new BufferedInputStream(rawIn, 65536))) {
                ZipEntry ze;
                while ((ze = zis.getNextEntry()) != null) {
                    if (cancelled != null && cancelled.get()) throw new CancelledException();
                    if (ze.isDirectory()) {
                        zis.closeEntry();
                        continue;
                    }
                    String rawName = normalizeSafeRelPath(ze.getName());
                    if (rawName == null) {
                        zis.closeEntry();
                        continue;
                    }
                    String lowName = rawName.toLowerCase(Locale.ROOT);
                    if (lowName.startsWith("mods/")) {
                        String rest = rawName.substring(5);
                        int slash = rest.indexOf('/');
                        if (slash > 0 && slash + 1 < rest.length()) {
                            String srcModId = rest.substring(0, slash);
                            String relPath = rest.substring(slash + 1);
                            ImportModPlan plan = planBySrcIdLower.get(srcModId.toLowerCase(Locale.ROOT));
                            if (plan != null && !plan.skip && !VANILLA_PROTECTED_FILES.contains(relPath.toLowerCase(Locale.ROOT))) {
                                File dst = new File(plan.extractDir, relPath);
                                File parent = dst.getParentFile();
                                if (parent != null && !parent.exists()) parent.mkdirs();
                                try (FileOutputStream fos = new FileOutputStream(dst)) {
                                    int n;
                                    while ((n = zis.read(ioBuf)) > 0) {
                                        if (cancelled != null && cancelled.get()) throw new CancelledException();
                                        fos.write(ioBuf, 0, n);
                                    }
                                }
                                plan.extractedFiles.add(relPath);
                                extractedCount++;
                                if (cb != null && (extractedCount == 1 || (extractedCount % 6) == 0)) {
                                    int pct = Math.min(75, (extractedCount * 75) / Math.max(1, totalExpectedFiles));
                                    cb.onProgress(pct, 100, plan.src.name + " (" + relPath + ")");
                                }
                            }
                        }
                    } else if (lowName.startsWith("previews/")) {
                        String pname = sanitizeSingleFileName(rawName.substring(9));
                        String dstPrev = previewTargetBySrcNameLower.get(pname.toLowerCase(Locale.ROOT));
                        if (dstPrev != null && !dstPrev.isEmpty()) {
                            File pOut = new File(previewsRoot, dstPrev);
                            try (FileOutputStream fos = new FileOutputStream(pOut)) {
                                int n;
                                while ((n = zis.read(ioBuf)) > 0) fos.write(ioBuf, 0, n);
                            }
                        }
                    }
                    zis.closeEntry();
                }
            }

            if (cancelled != null && cancelled.get()) throw new CancelledException();

            /* 2. Commit extracted mods cleanly into ModManager staging & manifest */
            /* For replaced mods, first disable & undeploy old files safely (preserving vanilla backups!) */
            Set<String> replacingIds = new HashSet<>();
            for (ImportModPlan p : plans) {
                if (p.replace) replacingIds.add(p.targetId.toLowerCase(Locale.ROOT));
            }
            if (!replacingIds.isEmpty()) {
                List<ModManager.ModEntry> tempDisable = new ArrayList<>();
                for (ModManager.ModEntry em : existingMods) {
                    if (!replacingIds.contains(em.id.toLowerCase(Locale.ROOT))) {
                        tempDisable.add(em);
                    }
                }
                /* Undeploy old active files of replaced mods (restores vanilla backups / parks other mods cleanly) */
                mm.applyDeployment(tempDisable, null, null);
                for (String rid : replacingIds) {
                    ModManager.deleteRecursivePublic(new File(mm.getStagingRoot(), rid));
                }
            }

            List<ModManager.ModEntry> newlyAddedEntries = new ArrayList<>();
            Map<String, ModManager.ModEntry> replacementByIdLower = new HashMap<>();
            Set<String> importedActivePlugins = new HashSet<>();
            int importedCount = 0;
            int replacedCount = 0;
            int skippedCount = 0;

            for (ImportModPlan p : plans) {
                if (p.skip) {
                    skippedCount++;
                    continue;
                }
                File finalStage = new File(mm.getStagingRoot(), p.targetId);
                ModManager.deleteRecursivePublic(finalStage);
                if (p.extractDir != null && p.extractDir.isDirectory()) {
                    moveDirectoryTree(p.extractDir, finalStage);
                }

                ModManager.ModEntry entry = new ModManager.ModEntry();
                entry.id = p.targetId;
                entry.name = p.src.name;
                entry.author = p.src.author;
                entry.version = p.src.version;
                entry.description = p.src.description;
                entry.archiveName = p.src.archiveName;
                entry.installedAt = System.currentTimeMillis();
                entry.enabled = true;
                entry.hasFomod = p.src.hasFomod;
                if (!p.src.previewRelPath.isEmpty()) {
                    String mappedPrev = previewTargetBySrcNameLower.get(p.src.previewRelPath.toLowerCase(Locale.ROOT));
                    entry.previewRelPath = mappedPrev != null ? mappedPrev : "";
                }
                entry.files.addAll(p.extractedFiles);
                /* Detect actual extracted .esm/.esp plugins */
                Set<String> seenPl = new HashSet<>();
                for (String rel : p.extractedFiles) {
                    if (!rel.contains("/")) {
                        String low = rel.toLowerCase(Locale.ROOT);
                        if ((low.endsWith(".esm") || low.endsWith(".esp")) && !ModManager.isOfficialMasterName(rel)) {
                            if (seenPl.add(low)) entry.plugins.add(rel);
                        }
                    }
                }
                for (String pl : entry.plugins) importedActivePlugins.add(pl);

                if (p.replace) {
                    replacementByIdLower.put(p.targetId.toLowerCase(Locale.ROOT), entry);
                    replacedCount++;
                } else {
                    newlyAddedEntries.add(entry);
                    importedCount++;
                }
            }

            /* Build merged mod list with intelligent conflict priority:
             * - REPLACE_EXISTING: existing (with replaced updated in-place) followed by new imported mods
             *   (later mods win conflicts in Data/, while user's older conflicting files stay safe in staging/).
             * - KEEP_EXISTING: new imported mods placed BEFORE existing mods so user's existing active files
             *   remain untouched winners in Data/, while all non-conflicting imported files deploy cleanly! */
            List<ModManager.ModEntry> mergedMods = new ArrayList<>();
            if (mode == ConflictMode.KEEP_EXISTING) {
                mergedMods.addAll(newlyAddedEntries);
                mergedMods.addAll(existingMods);
            } else {
                for (ModManager.ModEntry em : existingMods) {
                    ModManager.ModEntry repEntry = replacementByIdLower.get(em.id.toLowerCase(Locale.ROOT));
                    mergedMods.add(repEntry != null ? repEntry : em);
                }
                mergedMods.addAll(newlyAddedEntries);
            }

            mm.saveMods(mergedMods);
            mm.applyDeployment(mergedMods, importedActivePlugins, (done, total, cur) -> {
                if (cb != null) {
                    int pct = 75 + (total > 0 ? (done * 20) / total : 20);
                    cb.onProgress(Math.min(95, pct), 100, cur);
                }
            });

            /* 3. Intelligent Plugin Load Order Merge */
            List<ModManager.PluginEntry> mergedPlugins = mergePluginOrder(
                mm, existingPluginsBefore, existingPluginLowerBefore, pkg.plugins, mode);
            mm.savePlugins(mergedPlugins);

            if (cb != null) cb.onProgress(100, 100, tr(ctx, "Concluído"));

            ImportResult res = new ImportResult();
            res.importedMods = importedCount;
            res.replacedMods = replacedCount;
            res.skippedMods = skippedCount;
            res.totalPluginsAfter = mergedPlugins.size();
            return res;
        } finally {
            ModManager.deleteRecursivePublic(importTmpRoot);
        }
    }

    /**
     * Merges imported plugin order & active states with user's current plugins without breaking dependencies:
     * - Skyrim.esm always #0 (active)
     * - Official DLCs strictly after Skyrim.esm (preserving active state)
     * - USLEEP right after official DLCs
     * - All ESM masters strictly above ESP plugins
     * - Preserves user's existing plugins & inserts imported plugins in their exact saved relative order.
     */
    private static List<ModManager.PluginEntry> mergePluginOrder(
            ModManager mm,
            List<ModManager.PluginEntry> existingBefore,
            Set<String> existingLowerBefore,
            List<SavedPlugin> importedPlugins,
            ConflictMode mode) {
        List<ModManager.PluginEntry> diskNow = mm.loadPlugins();
        Map<String, ModManager.PluginEntry> liveByLower = new LinkedHashMap<>();
        for (ModManager.PluginEntry pe : diskNow) {
            liveByLower.put(pe.filename.toLowerCase(Locale.ROOT), pe);
        }

        Map<String, Boolean> existingActiveBefore = new HashMap<>();
        for (ModManager.PluginEntry pe : existingBefore) {
            existingActiveBefore.put(pe.filename.toLowerCase(Locale.ROOT), pe.active);
        }

        Map<String, SavedPlugin> importedByLower = new LinkedHashMap<>();
        for (SavedPlugin sp : importedPlugins) {
            importedByLower.put(sp.filename.toLowerCase(Locale.ROOT), sp);
        }

        /* Determine active state for every live plugin */
        for (Map.Entry<String, ModManager.PluginEntry> e : liveByLower.entrySet()) {
            String low = e.getKey();
            ModManager.PluginEntry pe = e.getValue();
            if (pe.locked) {
                pe.active = true;
            } else if (ModManager.isOfficialMasterName(pe.filename)) {
                Boolean wasActive = existingActiveBefore.get(low);
                SavedPlugin imp = importedByLower.get(low);
                pe.active = (wasActive != null && wasActive) || (imp != null && imp.active);
            } else if (existingLowerBefore.contains(low)) {
                Boolean wasActive = existingActiveBefore.get(low);
                SavedPlugin imp = importedByLower.get(low);
                if (mode == ConflictMode.REPLACE_EXISTING && imp != null) {
                    pe.active = imp.active;
                } else if (wasActive != null) {
                    pe.active = wasActive;
                }
            } else {
                SavedPlugin imp = importedByLower.get(low);
                if (imp != null) pe.active = imp.active;
            }
        }

        /* Build final ordered list: official masters -> USLEEP -> non-official masters -> non-official ESPs */
        List<ModManager.PluginEntry> mastersOut = new ArrayList<>();
        List<ModManager.PluginEntry> espsOut = new ArrayList<>();
        Set<String> placed = new HashSet<>();

        /* 1. Official masters first */
        String[] official = { "skyrim.esm", "update.esm", "dawnguard.esm", "hearthfires.esm", "dragonborn.esm" };
        for (String om : official) {
            ModManager.PluginEntry pe = liveByLower.get(om);
            if (pe != null && placed.add(om)) mastersOut.add(pe);
        }

        /* 2. USLEEP right after official masters */
        for (Map.Entry<String, ModManager.PluginEntry> e : liveByLower.entrySet()) {
            if (ModManager.isUsleepName(e.getValue().filename) && placed.add(e.getKey())) {
                if (e.getValue().isMaster) mastersOut.add(e.getValue());
                else espsOut.add(e.getValue());
            }
        }

        /* 3. Remaining plugins:
         *    - If REPLACE_EXISTING: follow imported order first, then user's extra plugins in original order.
         *    - If KEEP_EXISTING: keep user's existing order first, then append new imported plugins in saved order. */
        if (mode == ConflictMode.REPLACE_EXISTING) {
            for (SavedPlugin sp : importedPlugins) {
                String low = sp.filename.toLowerCase(Locale.ROOT);
                ModManager.PluginEntry pe = liveByLower.get(low);
                if (pe != null && placed.add(low)) {
                    if (pe.isMaster) mastersOut.add(pe);
                    else espsOut.add(pe);
                }
            }
            for (ModManager.PluginEntry oldPe : existingBefore) {
                String low = oldPe.filename.toLowerCase(Locale.ROOT);
                ModManager.PluginEntry pe = liveByLower.get(low);
                if (pe != null && placed.add(low)) {
                    if (pe.isMaster) mastersOut.add(pe);
                    else espsOut.add(pe);
                }
            }
        } else {
            for (ModManager.PluginEntry oldPe : existingBefore) {
                String low = oldPe.filename.toLowerCase(Locale.ROOT);
                ModManager.PluginEntry pe = liveByLower.get(low);
                if (pe != null && placed.add(low)) {
                    if (pe.isMaster) mastersOut.add(pe);
                    else espsOut.add(pe);
                }
            }
            for (SavedPlugin sp : importedPlugins) {
                String low = sp.filename.toLowerCase(Locale.ROOT);
                ModManager.PluginEntry pe = liveByLower.get(low);
                if (pe != null && placed.add(low)) {
                    if (pe.isMaster) mastersOut.add(pe);
                    else espsOut.add(pe);
                }
            }
        }

        /* 4. Any remaining disk plugins not yet placed */
        for (Map.Entry<String, ModManager.PluginEntry> e : liveByLower.entrySet()) {
            if (placed.add(e.getKey())) {
                if (e.getValue().isMaster) mastersOut.add(e.getValue());
                else espsOut.add(e.getValue());
            }
        }

        List<ModManager.PluginEntry> result = new ArrayList<>(mastersOut.size() + espsOut.size());
        result.addAll(mastersOut);
        result.addAll(espsOut);
        return result;
    }

    /* =========================================================================
     * Internal Streaming & Path Safety Helpers
     * ========================================================================= */

    private static File resolveModSourceFile(ModManager mm, Map<String, String> deployedIndex, String modId, String rel) {
        String relLow = rel.toLowerCase(Locale.ROOT);
        String depVal = deployedIndex.get(relLow);
        if (depVal != null && depVal.startsWith(modId + "|")) {
            String relExact = depVal.substring(modId.length() + 1);
            File f = new File(mm.getDataDir(), relExact);
            if (f.isFile()) return f;
            f = ModManager.resolveCaseInsensitivePublic(mm.getDataDir(), relExact);
            if (f != null && f.isFile()) return f;
        }
        File stageDir = new File(mm.getStagingRoot(), modId);
        File sf = new File(stageDir, rel);
        if (sf.isFile()) return sf;
        sf = ModManager.resolveCaseInsensitivePublic(stageDir, rel);
        if (sf != null && sf.isFile()) return sf;
        /* Fallback to Data/ if active */
        File df = new File(mm.getDataDir(), rel);
        if (df.isFile()) return df;
        return ModManager.resolveCaseInsensitivePublic(mm.getDataDir(), rel);
    }

    private static void writeFileEntry(
            ZipOutputStream zos,
            String entryName,
            File src,
            boolean preferStored,
            byte[] buf,
            AtomicBoolean cancelled) throws Exception {
        ZipEntry ze = new ZipEntry(entryName);
        if (preferStored) {
            long sz = src.length();
            CRC32 crc = new CRC32();
            try (FileInputStream fis = new FileInputStream(src)) {
                int n;
                while ((n = fis.read(buf)) > 0) {
                    if (cancelled != null && cancelled.get()) throw new CancelledException();
                    crc.update(buf, 0, n);
                }
            }
            ze.setMethod(ZipEntry.STORED);
            ze.setSize(sz);
            ze.setCompressedSize(sz);
            ze.setCrc(crc.getValue());
        } else {
            ze.setMethod(ZipEntry.DEFLATED);
        }
        zos.putNextEntry(ze);
        try (FileInputStream fis = new FileInputStream(src)) {
            int n;
            while ((n = fis.read(buf)) > 0) {
                if (cancelled != null && cancelled.get()) throw new CancelledException();
                zos.write(buf, 0, n);
            }
        }
        zos.closeEntry();
    }

    private static boolean isPrecompressedFile(String rel) {
        int dot = rel.lastIndexOf('.');
        if (dot < 0) return false;
        return PRECOMPRESSED_EXTS.contains(rel.substring(dot).toLowerCase(Locale.ROOT));
    }

    private static String normalizeSafeRelPath(String raw) {
        if (raw == null) return null;
        String s = raw.replace('\\', '/').trim();
        while (s.startsWith("/")) s = s.substring(1);
        if (s.isEmpty() || s.contains("\0") || s.contains(":")) return null;
        String[] parts = s.split("/");
        StringBuilder sb = new StringBuilder();
        for (String p : parts) {
            if (p.isEmpty() || ".".equals(p)) continue;
            if ("..".equals(p)) return null;
            if (sb.length() > 0) sb.append('/');
            sb.append(p);
        }
        return sb.length() > 0 ? sb.toString() : null;
    }

    private static String sanitizeSingleFileName(String raw) {
        if (raw == null) return "";
        String s = raw.replace('\\', '/');
        int slash = s.lastIndexOf('/');
        if (slash >= 0) s = s.substring(slash + 1);
        s = s.replaceAll("[^a-zA-Z0-9._-]", "");
        if (".".equals(s) || "..".equals(s)) return "";
        return s;
    }

    private static String getExt(String name, String defExt) {
        int dot = name.lastIndexOf('.');
        if (dot > 0 && dot + 1 < name.length()) {
            String e = name.substring(dot).toLowerCase(Locale.ROOT);
            if (e.length() <= 6) return e;
        }
        return defExt;
    }

    private static byte[] readStreamBounded(Context ctx, InputStream in, int maxBytes) throws Exception {
        ByteArrayOutputStream bos = new ByteArrayOutputStream();
        byte[] buf = new byte[8192];
        int n;
        int total = 0;
        while ((n = in.read(buf)) > 0) {
            total += n;
            if (total > maxBytes) throw new IllegalStateException(tr(ctx, "Manifesto muito grande."));
            bos.write(buf, 0, n);
        }
        return bos.toByteArray();
    }

    private static void moveDirectoryTree(File srcDir, File dstDir) throws Exception {
        if (!srcDir.isDirectory()) return;
        File parent = dstDir.getParentFile();
        if (parent != null && !parent.exists()) parent.mkdirs();
        if (srcDir.renameTo(dstDir)) return;
        dstDir.mkdirs();
        File[] kids = srcDir.listFiles();
        if (kids != null) {
            for (File k : kids) {
                File target = new File(dstDir, k.getName());
                if (k.isDirectory()) {
                    moveDirectoryTree(k, target);
                } else {
                    ModManager.moveFilePublic(k, target);
                }
            }
        }
        srcDir.delete();
    }

    public static long getAvailableBytes(File dir) {
        try {
            File target = dir;
            while (target != null && !target.exists()) target = target.getParentFile();
            if (target == null) return -1L;
            StatFs st = new StatFs(target.getAbsolutePath());
            return st.getAvailableBytes();
        } catch (Throwable ignored) {
            return -1L;
        }
    }

    public static String formatBytes(long bytes) {
        if (bytes < 1024L) return bytes + " B";
        if (bytes < 1024L * 1024L) return String.format(Locale.US, "%.1f KB", bytes / 1024.0);
        if (bytes < 1024L * 1024L * 1024L) return String.format(Locale.US, "%.1f MB", bytes / (1024.0 * 1024.0));
        return String.format(Locale.US, "%.2f GB", bytes / (1024.0 * 1024.0 * 1024.0));
    }

    public static final class CancelledException extends RuntimeException {
        public CancelledException() { super("CANCELLED"); }
    }
}
