package com.skyrecom.le;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStreamReader;
import java.io.OutputStreamWriter;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.Comparator;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;

/**
 * Clean-room Skyrim Legendary Edition Mod Manager & Load Order Engine.
 *
 * Responsibilities:
 *  - Zero-duplication move-based mod staging under <GAME_ROOT>/SKYRECOM/Mods/staging/<mod_id>/
 *    (active winning files are moved into <GAME_ROOT>/Data/; disabled or overridden files
 *    are parked back in staging so zero bytes are duplicated on disk)
 *  - Vanilla/pre-existing file backup under <GAME_ROOT>/SKYRECOM/Mods/vanilla_backup/
 *    (also move-based so disabling or uninstalling any mod cleanly restores vanilla files)
 *  - Smart Skyrim LE directory normalization (Data/, meshes/, textures/, scripts/,
 *    interface/, sound/, music/, seq/, SKSE/Plugins/, .esm/.esp/.bsa/.bsl)
 *  - FOMOD detection (fomod/ModuleConfig.xml + fomod/info.xml)
 *  - Conflict-ordered deployment into <GAME_ROOT>/Data/
 *  - Authentic Skyrim LE plugins.txt, loadorder.txt & DLCList.txt generation
 *    (respecting TES4 ESM master flag bit 0x00000001 and Skyrim.esm pinned at #0)
 */
public final class ModManager {

    private static final Set<String> SKYRIM_DATA_DIRS = new HashSet<>(Arrays.asList(
        "meshes", "textures", "scripts", "interface", "sound", "music", "seq",
        "skse", "strings", "lodsettings", "grass", "shadersfx", "video", "menus",
        "facegen", "dialogueviews", "calientetools", "source", "docs", "tools",
        "netscriptframework", "nemesis_engine", "pandora_engine", "skyproc patchers", "distantlod"
    ));

    private static final List<String> OFFICIAL_MASTERS = Arrays.asList(
        "Skyrim.esm", "Update.esm", "Dawnguard.esm", "HearthFires.esm", "Dragonborn.esm"
    );
    private static final String USLEEP_PLUGIN_LOWER = "unofficial skyrim legendary edition patch.esp";

    public static final class ModEntry {
        public String id = "";
        public String name = "";
        public String author = "";
        public String version = "";
        public String description = "";
        public String archiveName = "";
        public long installedAt = 0L;
        public boolean enabled = true;
        public boolean hasFomod = false;
        public String previewRelPath = ""; /* relative to SKYRECOM/Mods/previews/ */
        public final List<String> plugins = new ArrayList<>();
        public final List<String> files = new ArrayList<>(); /* Data/-relative normalized paths */
    }

    public static final class PluginEntry {
        public String filename;
        public boolean active;
        public boolean isMaster;   /* .esm or TES4 header ESM flag 0x1 */
        public boolean locked;     /* Skyrim.esm */
        public String ownerMod;    /* "" for vanilla/loose */

        public PluginEntry(String filename, boolean active, boolean isMaster, boolean locked, String ownerMod) {
            this.filename = filename;
            this.active = active;
            this.isMaster = isMaster;
            this.locked = locked;
            this.ownerMod = ownerMod != null ? ownerMod : "";
        }
    }

    public static final class ArchiveInspection {
        public File archiveFile;
        public List<ArchiveExtractor.EntryInfo> entries = new ArrayList<>();
        public boolean hasFomod = false;
        public String fomodBasePrefix = "";
        public String moduleConfigEntry = "";
        public String infoXmlEntry = "";
        public FomodParser.ModInfo info = new FomodParser.ModInfo();
        public FomodParser.ModuleConfig fomodConfig;
        /** For non-FOMOD archives: auto-resolved dstDataRel -> archiveEntryPath */
        public LinkedHashMap<String, String> autoFileMap = new LinkedHashMap<>();
        public String detectedPreviewEntry = "";
    }

    private final File gameRoot;
    private final File dataDir;
    private final File modsRoot;
    private final File stagingRoot;
    private final File backupRoot;
    private final File previewsRoot;
    private final File manifestFile;
    private final File deployedIndexFile;
    private final File appDataSkyrimDir;

    public ModManager(String gameRootPath) {
        this.gameRoot = new File(gameRootPath);
        this.dataDir = new File(gameRoot, "Data");
        this.modsRoot = new File(gameRoot, "SKYRECOM/Mods");
        this.stagingRoot = new File(modsRoot, "staging");
        this.backupRoot = new File(modsRoot, "vanilla_backup");
        this.previewsRoot = new File(modsRoot, "previews");
        this.manifestFile = new File(modsRoot, "mods_manifest.json");
        this.deployedIndexFile = new File(modsRoot, "deployed_index.json");
        this.appDataSkyrimDir = new File(gameRoot, "SKYRECOM/AppData/Local/Skyrim");
    }

    private void ensureDirs() {
        dataDir.mkdirs();
        modsRoot.mkdirs();
        stagingRoot.mkdirs();
        backupRoot.mkdirs();
        previewsRoot.mkdirs();
        appDataSkyrimDir.mkdirs();
        ensureNoMediaMarker(dataDir);
        ensureNoMediaMarker(modsRoot);
        ensureNoMediaMarker(stagingRoot);
        ensureNoMediaMarker(previewsRoot);
    }

    /** Prevents Android Gallery / MediaStore from indexing mod screenshots/textures inside Data/ or SKYRECOM/Mods/. */
    private static void ensureNoMediaMarker(File dir) {
        if (dir == null || !dir.isDirectory()) return;
        File nm = new File(dir, ".nomedia");
        if (!nm.exists()) {
            try { nm.createNewFile(); } catch (Throwable ignored) {}
        }
    }

    /** Returns true ONLY for non-gameplay mod docs/screenshots that users or Gallery cleaners may delete externally. */
    private static boolean isOptionalDocOrMediaFile(String relLow) {
        if (relLow == null || relLow.isEmpty()) return false;
        boolean inDocDir = relLow.startsWith("docs/") || relLow.startsWith("doc/")
            || relLow.startsWith("readme/") || relLow.startsWith("screenshots/")
            || relLow.contains("/screenshots/") || relLow.contains("/docs/");
        boolean isDocExt = relLow.endsWith(".jpg") || relLow.endsWith(".jpeg")
            || relLow.endsWith(".png") || relLow.endsWith(".bmp") || relLow.endsWith(".gif")
            || relLow.endsWith(".pdf") || relLow.endsWith(".md") || relLow.endsWith(".rtf")
            || relLow.endsWith(".html") || relLow.endsWith(".htm") || relLow.endsWith(".url");
        if (inDocDir && (isDocExt || relLow.endsWith(".txt"))) return true;
        if (!relLow.contains("/") && (isDocExt || (relLow.endsWith(".txt") && relLow.contains("readme")))) return true;
        return false;
    }

    public File getPreviewFile(ModEntry mod) {
        if (mod == null || mod.previewRelPath == null || mod.previewRelPath.isEmpty()) return null;
        File f = new File(previewsRoot, mod.previewRelPath);
        return f.isFile() ? f : null;
    }

    File getDataDir() { return dataDir; }
    File getModsRoot() { return modsRoot; }
    File getStagingRoot() { return stagingRoot; }
    File getBackupRoot() { return backupRoot; }
    File getPreviewsRoot() { return previewsRoot; }

    synchronized Map<String, String> loadDeployedIndexSnapshot() {
        return loadDeployedIndex();
    }

    static File resolveCaseInsensitivePublic(File root, String relPath) {
        return resolveCaseInsensitiveFile(root, relPath);
    }

    static String sanitizeModIdPublic(String name) {
        return sanitizeId(name);
    }

    static void deleteRecursivePublic(File f) {
        deleteRecursive(f);
    }

    static void moveFilePublic(File src, File dst) throws Exception {
        moveFile(src, dst);
    }

    static void pruneEmptyParentsPublic(File dir, File stopAt) {
        pruneEmptyParents(dir, stopAt);
    }

    static boolean isOfficialMasterName(String filename) {
        if (filename == null) return false;
        String low = filename.toLowerCase(Locale.ROOT);
        for (String om : OFFICIAL_MASTERS) {
            if (low.equals(om.toLowerCase(Locale.ROOT))) return true;
        }
        return false;
    }

    static boolean isUsleepName(String filename) {
        return filename != null && filename.toLowerCase(Locale.ROOT).equals(USLEEP_PLUGIN_LOWER);
    }

    /* =========================================================================
     * Manifest Persistence
     * ========================================================================= */

    public synchronized List<ModEntry> loadMods() {
        List<ModEntry> list = new ArrayList<>();
        if (!manifestFile.isFile()) return list;
        try {
            String txt = readUtf8(manifestFile);
            JSONObject root = new JSONObject(txt);
            JSONArray arr = root.optJSONArray("mods");
            if (arr != null) {
                for (int i = 0; i < arr.length(); i++) {
                    JSONObject o = arr.optJSONObject(i);
                    if (o == null) continue;
                    ModEntry m = new ModEntry();
                    m.id = o.optString("id", "");
                    m.name = o.optString("name", m.id);
                    m.author = o.optString("author", "");
                    m.version = o.optString("version", "");
                    m.description = o.optString("description", "");
                    m.archiveName = o.optString("archiveName", "");
                    m.installedAt = o.optLong("installedAt", 0L);
                    m.enabled = o.optBoolean("enabled", true);
                    m.hasFomod = o.optBoolean("hasFomod", false);
                    m.previewRelPath = o.optString("previewRelPath", "");
                    JSONArray pl = o.optJSONArray("plugins");
                    if (pl != null) {
                        for (int k = 0; k < pl.length(); k++) {
                            String s = pl.optString(k, "");
                            if (!s.isEmpty()) m.plugins.add(s);
                        }
                    }
                    JSONArray fl = o.optJSONArray("files");
                    if (fl != null) {
                        for (int k = 0; k < fl.length(); k++) {
                            String s = fl.optString(k, "");
                            if (!s.isEmpty()) m.files.add(s);
                        }
                    }
                    if (!m.id.isEmpty()) list.add(m);
                }
            }
        } catch (Exception ignored) {}
        return list;
    }

    public synchronized void saveMods(List<ModEntry> mods) throws Exception {
        ensureDirs();
        JSONObject root = new JSONObject();
        root.put("schema", 1);
        JSONArray arr = new JSONArray();
        for (ModEntry m : mods) {
            JSONObject o = new JSONObject();
            o.put("id", m.id);
            o.put("name", m.name);
            o.put("author", m.author);
            o.put("version", m.version);
            o.put("description", m.description);
            o.put("archiveName", m.archiveName);
            o.put("installedAt", m.installedAt);
            o.put("enabled", m.enabled);
            o.put("hasFomod", m.hasFomod);
            o.put("previewRelPath", m.previewRelPath);
            JSONArray pl = new JSONArray();
            for (String p : m.plugins) pl.put(p);
            o.put("plugins", pl);
            JSONArray fl = new JSONArray();
            for (String f : m.files) fl.put(f);
            o.put("files", fl);
            arr.put(o);
        }
        root.put("mods", arr);
        writeUtf8(manifestFile, root.toString(2));
    }

    /* =========================================================================
     * Archive Inspection (ZIP / 7z / RAR4 / RAR5) + FOMOD & Root Auto-Detection
     * ========================================================================= */

    public ArchiveInspection inspectArchive(File archiveFile) throws Exception {
        if (!ArchiveExtractor.isAvailable()) {
            throw new IllegalStateException("Biblioteca nativa de extracao indisponivel: " + ArchiveExtractor.getLoadError());
        }
        ArchiveInspection ins = new ArchiveInspection();
        ins.archiveFile = archiveFile;
        ins.entries = ArchiveExtractor.listEntries(archiveFile);
        if (ins.entries.isEmpty()) {
            throw new IllegalStateException("Arquivo vazio ou formato nao suportado (.zip, .7z, .rar).");
        }

        /* 1. Locate fomod/ModuleConfig.xml and fomod/info.xml (root or 1-level wrapper) */
        for (ArchiveExtractor.EntryInfo e : ins.entries) {
            if (e.isDir) continue;
            String norm = FomodParser.normalizeSlash(e.path);
            String lower = norm.toLowerCase(Locale.ROOT);
            if (lower.equals("fomod/moduleconfig.xml") || lower.endsWith("/fomod/moduleconfig.xml")) {
                if (ins.moduleConfigEntry.isEmpty() || norm.length() < ins.moduleConfigEntry.length()) {
                    ins.moduleConfigEntry = norm;
                    int idx = lower.lastIndexOf("fomod/moduleconfig.xml");
                    ins.fomodBasePrefix = idx > 0 ? norm.substring(0, idx) : "";
                    ins.hasFomod = true;
                }
            } else if (lower.equals("fomod/info.xml") || lower.endsWith("/fomod/info.xml")) {
                if (ins.infoXmlEntry.isEmpty() || norm.length() < ins.infoXmlEntry.length()) {
                    ins.infoXmlEntry = norm;
                }
            } else if (ins.detectedPreviewEntry.isEmpty() &&
                       (lower.endsWith(".png") || lower.endsWith(".jpg") || lower.endsWith(".jpeg")) &&
                       (lower.contains("fomod/") || !lower.contains("/"))) {
                ins.detectedPreviewEntry = norm;
            }
        }

        if (!ins.infoXmlEntry.isEmpty()) {
            byte[] infoBytes = ArchiveExtractor.readEntryBytes(archiveFile, ins.infoXmlEntry, 2 * 1024 * 1024);
            if (infoBytes != null) ins.info = FomodParser.parseInfoXml(infoBytes);
        }

        if (ins.hasFomod) {
            byte[] cfgBytes = ArchiveExtractor.readEntryBytes(archiveFile, ins.moduleConfigEntry, 8 * 1024 * 1024);
            if (cfgBytes != null && cfgBytes.length > 0) {
                ins.fomodConfig = FomodParser.parseModuleConfig(cfgBytes, ins.fomodBasePrefix);
                if (ins.info.name.isEmpty() && !ins.fomodConfig.moduleName.isEmpty()) {
                    ins.info.name = ins.fomodConfig.moduleName;
                }
                if (!ins.fomodConfig.moduleImagePath.isEmpty()) {
                    String imgFull = FomodParser.joinRel(ins.fomodBasePrefix, ins.fomodConfig.moduleImagePath);
                    for (ArchiveExtractor.EntryInfo e : ins.entries) {
                        if (!e.isDir && FomodParser.normalizeSlash(e.path).equalsIgnoreCase(imgFull)) {
                            ins.detectedPreviewEntry = FomodParser.normalizeSlash(e.path);
                            break;
                        }
                    }
                }
            } else {
                ins.hasFomod = false;
            }
        }

        /* 2. If non-FOMOD, compute clean Skyrim LE Data/-relative layout */
        if (!ins.hasFomod) {
            ins.autoFileMap = computeSmartSkyrimLayout(ins.entries);
        }

        if (ins.info.name.isEmpty()) {
            String base = archiveFile.getName();
            int dot = base.lastIndexOf('.');
            if (dot > 0) base = base.substring(0, dot);
            ins.info.name = base.replace('_', ' ').trim();
        }
        return ins;
    }

    /**
     * Normalizes a non-FOMOD Skyrim LE mod archive to Data/-relative destinations.
     * Handles:
     *   - Root already containing Data/ markers (meshes/, textures/, scripts/, SKSE/, *.esp/*.esm/*.bsa)
     *   - Explicit Data/ or <Wrapper>/Data/ folder
     *   - Single top-level wrapper folder containing Skyrim Data/ markers
     *   - Loose SKSE/Plugins/... payload
     */
    public static LinkedHashMap<String, String> computeSmartSkyrimLayout(List<ArchiveExtractor.EntryInfo> entries) {
        List<String> files = new ArrayList<>();
        for (ArchiveExtractor.EntryInfo e : entries) {
            if (e.isDir) continue;
            String p = FomodParser.normalizeSlash(e.path);
            String low = p.toLowerCase(Locale.ROOT);
            if (p.isEmpty() || low.startsWith("__macosx/") || low.endsWith(".ds_store") || low.endsWith("thumbs.db")) continue;
            if (low.equals("fomod") || low.startsWith("fomod/") || low.contains("/fomod/")) continue;
            files.add(p);
        }

        /* Strategy A: Root itself already has Skyrim Data markers (meshes/, textures/, scripts/, SKSE/, *.esp/*.esm/*.bsa).
         * Checked BEFORE scanning subdirectories for "Data/" so mods that bundle C++/SKSE source trees
         * (e.g. TrueHUD LE containing Source/original-SKSE/.../Data/example.txt) never get misrouted! */
        if (hasSkyrimDataMarkersAtPrefix(files, "")) {
            LinkedHashMap<String, String> map = new LinkedHashMap<>();
            for (String f : files) map.put(f, f);
            return map;
        }

        /* Strategy B: Look for explicit top-level "Data/" or "<Wrapper>/Data/" directory segment
         * (ignoring any nested Source/.../Data/ directories). */
        String dataPrefix = findDataSegmentPrefix(files);
        if (dataPrefix != null) {
            LinkedHashMap<String, String> map = new LinkedHashMap<>();
            String prefLow = dataPrefix.toLowerCase(Locale.ROOT);
            for (String f : files) {
                if (f.toLowerCase(Locale.ROOT).startsWith(prefLow)) {
                    String rel = f.substring(dataPrefix.length());
                    if (!rel.isEmpty()) map.put(rel, f);
                }
            }
            if (!map.isEmpty()) return map;
        }

        /* Strategy C: Single top-level wrapper directory (or nested up to 2 levels) containing Skyrim markers */
        String stripPrefix = "";
        for (int depth = 0; depth < 3; depth++) {
            String commonDir = findSingleTopDir(files, stripPrefix);
            if (commonDir == null) break;
            String candidate = stripPrefix + commonDir + "/";
            if (hasSkyrimDataMarkersAtPrefix(files, candidate)) {
                stripPrefix = candidate;
                break;
            }
            stripPrefix = candidate;
        }

        LinkedHashMap<String, String> map = new LinkedHashMap<>();
        String prefLow = stripPrefix.toLowerCase(Locale.ROOT);
        for (String f : files) {
            String rel = (!prefLow.isEmpty() && f.toLowerCase(Locale.ROOT).startsWith(prefLow))
                ? f.substring(stripPrefix.length()) : f;
            rel = FomodParser.sanitizeDataDest(rel);
            if (!rel.isEmpty()) map.put(rel, f);
        }
        return map;
    }

    private static String findDataSegmentPrefix(List<String> files) {
        String best = null;
        for (String f : files) {
            String low = f.toLowerCase(Locale.ROOT);
            if (low.startsWith("data/")) return "Data/".length() <= f.length() ? f.substring(0, 5) : null;
            int idx = low.indexOf("/data/");
            if (idx >= 0) {
                String before = low.substring(0, idx);
                /* Ignore Data/ folders buried inside bundled Source/ repositories or deep non-wrapper subtrees */
                if (before.equals("source") || before.startsWith("source/") || before.contains("/source/")) continue;
                int slashCount = 0;
                for (int i = 0; i < before.length(); i++) {
                    if (before.charAt(i) == '/') slashCount++;
                }
                if (slashCount > 1) continue;
                String cand = f.substring(0, idx + 6);
                if (best == null || cand.length() < best.length()) best = cand;
            }
        }
        return best;
    }

    private static boolean hasSkyrimDataMarkersAtPrefix(List<String> files, String prefix) {
        String prefLow = prefix.toLowerCase(Locale.ROOT);
        for (String f : files) {
            String low = f.toLowerCase(Locale.ROOT);
            if (!prefLow.isEmpty() && !low.startsWith(prefLow)) continue;
            String rem = f.substring(prefix.length());
            String remLow = rem.toLowerCase(Locale.ROOT);
            int slash = remLow.indexOf('/');
            if (slash < 0) {
                if (remLow.endsWith(".esp") || remLow.endsWith(".esm") || remLow.endsWith(".bsa") || remLow.endsWith(".bsl")) {
                    return true;
                }
            } else {
                String top = remLow.substring(0, slash);
                if (SKYRIM_DATA_DIRS.contains(top)) return true;
            }
        }
        return false;
    }

    private static String findSingleTopDir(List<String> files, String prefix) {
        String prefLow = prefix.toLowerCase(Locale.ROOT);
        String only = null;
        for (String f : files) {
            String low = f.toLowerCase(Locale.ROOT);
            if (!prefLow.isEmpty() && !low.startsWith(prefLow)) continue;
            String rem = f.substring(prefix.length());
            int slash = rem.indexOf('/');
            if (slash <= 0) return null; /* loose file at this level */
            String dir = rem.substring(0, slash);
            if (only == null) only = dir;
            else if (!only.equalsIgnoreCase(dir)) return null;
        }
        return only;
    }

    /* =========================================================================
     * FOMOD Environment Context (checks Data/ & active plugins.txt)
     * ========================================================================= */

    public FomodParser.EnvContext createFomodEnvContext() {
        final Set<String> activePlugins = new HashSet<>();
        for (PluginEntry pe : loadPlugins()) {
            if (pe.active) activePlugins.add(pe.filename.toLowerCase(Locale.ROOT));
        }
        return new FomodParser.EnvContext() {
            @Override public String getFileState(String relFile) {
                String clean = FomodParser.sanitizeDataDest(relFile);
                if (clean.isEmpty()) return "Missing";
                String low = clean.toLowerCase(Locale.ROOT);
                if (activePlugins.contains(low)) return "Active";
                File f = resolveCaseInsensitiveFile(dataDir, clean);
                if (f != null && f.exists()) {
                    if (low.endsWith(".esp") || low.endsWith(".esm")) return "Inactive";
                    return "Active";
                }
                return "Missing";
            }

            @Override public String getGameVersion() {
                return "1.9.32.0";
            }
        };
    }

    private static File resolveCaseInsensitiveFile(File base, String rel) {
        File direct = new File(base, rel);
        if (direct.exists()) return direct;
        String[] segs = rel.split("/");
        File cur = base;
        for (String seg : segs) {
            if (seg.isEmpty()) continue;
            File next = new File(cur, seg);
            if (!next.exists()) {
                File[] list = cur.listFiles();
                if (list == null) return null;
                File found = null;
                for (File c : list) {
                    if (c.getName().equalsIgnoreCase(seg)) { found = c; break; }
                }
                if (found == null) return null;
                next = found;
            }
            cur = next;
        }
        return cur.exists() ? cur : null;
    }

    /* =========================================================================
     * Mod Installation (Extract to Staging -> Save Manifest -> Deploy -> Plugins)
     * ========================================================================= */

    /**
     * Checks whether any Data/-relative destination file in dstToSrcMap already belongs
     * to another installed mod. Returns dstRelPath -> ownerModName for all conflicting files.
     */
    public synchronized LinkedHashMap<String, String> findConflictingFiles(Map<String, String> dstToSrcMap) {
        LinkedHashMap<String, String> conflicts = new LinkedHashMap<>();
        if (dstToSrcMap == null || dstToSrcMap.isEmpty()) return conflicts;
        List<ModEntry> existing = loadMods();
        if (existing.isEmpty()) return conflicts;
        Map<String, String> ownedLower = new HashMap<>();
        for (ModEntry m : existing) {
            for (String f : m.files) {
                ownedLower.put(f.toLowerCase(Locale.ROOT), m.name);
            }
        }
        for (String rawDst : dstToSrcMap.keySet()) {
            String dstRel = FomodParser.sanitizeDataDest(rawDst);
            if (dstRel.isEmpty()) continue;
            String owner = ownedLower.get(dstRel.toLowerCase(Locale.ROOT));
            if (owner != null) {
                conflicts.put(dstRel, owner);
            }
        }
        return conflicts;
    }

    /**
     * Installs a mod from a resolved dstDataRel -> archiveSrcPath map.
     * Runs safely on a background thread; reports progress via cb.
     */
    public synchronized ModEntry installFromPlan(
            ArchiveInspection ins,
            String displayName,
            Map<String, String> dstToSrcMap,
            boolean enableImmediately,
            ArchiveExtractor.ProgressCallback cb) throws Exception {
        ensureDirs();
        if (dstToSrcMap == null || dstToSrcMap.isEmpty()) {
            throw new IllegalStateException("Nenhum arquivo valido selecionado para instalacao.");
        }

        List<ModEntry> mods = loadMods();
        String name = (displayName != null && !displayName.trim().isEmpty()) ? displayName.trim() : ins.info.name;
        String baseId = sanitizeId(name);
        String id = baseId;
        int suffix = 2;
        while (hasModId(mods, id)) {
            id = baseId + "_" + suffix++;
        }

        File modStageDir = new File(stagingRoot, id);
        deleteRecursive(modStageDir);
        modStageDir.mkdirs();

        List<String> srcPaths = new ArrayList<>(dstToSrcMap.size());
        List<String> dstAbsPaths = new ArrayList<>(dstToSrcMap.size());
        List<String> relFiles = new ArrayList<>(dstToSrcMap.size());
        LinkedHashSet<String> ownedPlugins = new LinkedHashSet<>();

        for (Map.Entry<String, String> en : dstToSrcMap.entrySet()) {
            String dstRel = FomodParser.sanitizeDataDest(en.getKey());
            if (dstRel.isEmpty()) continue;
            srcPaths.add(en.getValue());
            dstAbsPaths.add(new File(modStageDir, dstRel).getAbsolutePath());
            relFiles.add(dstRel);
            if (!dstRel.contains("/")) {
                String low = dstRel.toLowerCase(Locale.ROOT);
                if (low.endsWith(".esp") || low.endsWith(".esm")) {
                    ownedPlugins.add(dstRel);
                }
            }
        }

        Map<String, Long> expectedSizes = new HashMap<>();
        if (ins != null && ins.entries != null) {
            for (ArchiveExtractor.EntryInfo ei : ins.entries) {
                if (ei != null && !ei.isDir && ei.path != null && ei.size >= 0L) {
                    expectedSizes.put(ei.path, ei.size);
                }
            }
        }

        int extracted = ArchiveExtractor.extractMapped(ins.archiveFile, srcPaths, dstAbsPaths, cb);
        if (extracted <= 0) {
            deleteRecursive(modStageDir);
            throw new IllegalStateException("Falha ao extrair arquivos do mod (codigo=" + extracted + ").");
        }

        /* Silent per-file staging verification: confirm every mapped file landed intact */
        List<String> stageFailed = new ArrayList<>();
        for (int i = 0; i < dstAbsPaths.size(); i++) {
            File f = new File(dstAbsPaths.get(i));
            Long expSz = expectedSizes.get(srcPaths.get(i));
            boolean ok = f.isFile() && (expSz == null || expSz <= 0L || f.length() == expSz.longValue());
            if (!ok) {
                stageFailed.add(relFiles.get(i));
            }
        }
        if (!stageFailed.isEmpty()) {
            deleteRecursive(modStageDir);
            String sample = stageFailed.size() <= 3
                ? String.join(", ", stageFailed)
                : (stageFailed.get(0) + ", " + stageFailed.get(1) + " (+" + (stageFailed.size() - 2) + ")");
            throw new IllegalStateException("Falha na verificacao de extracao (" + stageFailed.size()
                + " arquivo(s) incompleto(s)): " + sample);
        }

        /* Optional preview thumbnail saved cleanly under SKYRECOM/Mods/previews/<id>.img */
        String previewRel = "";
        if (!ins.detectedPreviewEntry.isEmpty()) {
            try {
                byte[] imgBytes = ArchiveExtractor.readEntryBytes(ins.archiveFile, ins.detectedPreviewEntry, 4 * 1024 * 1024);
                if (imgBytes != null && imgBytes.length > 64) {
                    String ext = ins.detectedPreviewEntry.toLowerCase(Locale.ROOT).endsWith(".png") ? ".png" : ".jpg";
                    File pf = new File(previewsRoot, id + ext);
                    try (FileOutputStream fos = new FileOutputStream(pf)) {
                        fos.write(imgBytes);
                    }
                    previewRel = pf.getName();
                }
            } catch (Exception ignored) {}
        }

        ModEntry entry = new ModEntry();
        entry.id = id;
        entry.name = name;
        entry.author = ins.info.author;
        entry.version = ins.info.version;
        entry.description = !ins.info.description.isEmpty()
            ? ins.info.description
            : (relFiles.size() + " arquivos" + (ownedPlugins.isEmpty() ? "" : (" • " + ownedPlugins.size() + " plugin(s)")));
        entry.archiveName = ins.archiveFile.getName();
        entry.installedAt = System.currentTimeMillis();
        entry.enabled = enableImmediately;
        entry.hasFomod = ins.hasFomod;
        entry.previewRelPath = previewRel;
        entry.plugins.addAll(ownedPlugins);
        entry.files.addAll(relFiles);

        mods.add(entry);
        saveMods(mods);
        try {
            applyDeployment(mods, enableImmediately ? ownedPlugins : Collections.<String>emptySet(), cb);
        } catch (Exception deployEx) {
            /* Roll back mod entry cleanly and restore any files moved during partial deployment */
            mods.remove(entry);
            try { saveMods(mods); } catch (Exception ignored) {}
            try { applyDeployment(mods, Collections.<String>emptySet(), null); } catch (Exception ignored) {}
            deleteRecursive(modStageDir);
            throw deployEx;
        }
        return entry;
    }

    public synchronized void uninstallMod(String modId) throws Exception {
        Set<String> one = new HashSet<>();
        if (modId != null) one.add(modId);
        uninstallMods(one);
    }

    /** Batch-uninstalls one or more mods in a single atomic Data/ deployment pass. */
    public synchronized int uninstallMods(Set<String> modIds) throws Exception {
        if (modIds == null || modIds.isEmpty()) return 0;
        List<ModEntry> mods = loadMods();
        List<ModEntry> removedList = new ArrayList<>();
        for (int i = mods.size() - 1; i >= 0; i--) {
            if (modIds.contains(mods.get(i).id)) {
                removedList.add(mods.remove(i));
            }
        }
        if (removedList.isEmpty()) return 0;
        saveMods(mods);
        applyDeployment(mods, Collections.<String>emptySet());
        for (ModEntry removed : removedList) {
            deleteRecursive(new File(stagingRoot, removed.id));
            if (!removed.previewRelPath.isEmpty()) {
                new File(previewsRoot, removed.previewRelPath).delete();
            }
        }
        return removedList.size();
    }

    /**
     * Installs or atomically replaces a generated output mod (e.g. Epimetheus behavior output)
     * from a local ready directory, always placing it LAST in the mod list so its compiled
     * behavior files win every file conflict cleanly.
     */
    public synchronized ModEntry installOrUpdateGeneratedMod(
            String fixedModId,
            String displayName,
            String author,
            String version,
            String description,
            File readyDir,
            ArchiveExtractor.ProgressCallback cb) throws Exception {
        if (readyDir == null || !readyDir.isDirectory()) {
            throw new IllegalArgumentException("Diretório de saída inválido.");
        }
        ensureDirs();

        /* 1. Undeploy any previous version of this generated mod so obsolete files are cleaned cleanly */
        uninstallMod(fixedModId);

        /* 2. Collect all files under readyDir and copy into staging/<fixedModId>/ */
        File modStageDir = new File(stagingRoot, fixedModId);
        deleteRecursive(modStageDir);
        modStageDir.mkdirs();

        List<File> allFiles = new ArrayList<>();
        collectFilesRecursive(readyDir, allFiles);
        List<String> relFiles = new ArrayList<>(allFiles.size());
        Set<String> ownedPlugins = new LinkedHashSet<>();

        int total = Math.max(1, allFiles.size());
        int idx = 0;
        String basePath = readyDir.getAbsolutePath();
        for (File src : allFiles) {
            String abs = src.getAbsolutePath();
            String rel = abs.substring(basePath.length()).replace('\\', '/');
            while (rel.startsWith("/")) rel = rel.substring(1);
            if (rel.isEmpty()) continue;
            File dst = new File(modStageDir, rel);
            File parent = dst.getParentFile();
            if (parent != null && !parent.exists()) parent.mkdirs();
            copyFileStream(src, dst);
            relFiles.add(rel);

            String low = rel.toLowerCase(Locale.ROOT);
            if (!low.contains("/") && (low.endsWith(".esp") || low.endsWith(".esm"))) {
                ownedPlugins.add(rel);
            }
            idx++;
            if (cb != null && (idx == 1 || idx == total || (idx % 12) == 0)) {
                cb.onProgress(idx, total, rel);
            }
        }

        List<ModEntry> mods = loadMods();
        ModEntry entry = new ModEntry();
        entry.id = fixedModId;
        entry.name = displayName;
        entry.author = author != null ? author : "";
        entry.version = version != null ? version : "";
        entry.description = description != null ? description : "";
        entry.archiveName = "Epimetheus Engine (Android ARM64)";
        entry.installedAt = System.currentTimeMillis();
        entry.enabled = true;
        entry.hasFomod = false;
        entry.plugins.addAll(ownedPlugins);
        entry.files.addAll(relFiles);

        mods.add(entry);
        saveMods(mods);
        try {
            applyDeployment(mods, ownedPlugins, cb);
        } catch (Exception deployEx) {
            mods.remove(entry);
            try { saveMods(mods); } catch (Exception ignored) {}
            try { applyDeployment(mods, Collections.<String>emptySet(), null); } catch (Exception ignored) {}
            deleteRecursive(modStageDir);
            throw deployEx;
        }
        return entry;
    }

    private static void collectFilesRecursive(File dir, List<File> out) {
        File[] children = dir.listFiles();
        if (children == null) return;
        Arrays.sort(children, Comparator.comparing(File::getName, String.CASE_INSENSITIVE_ORDER));
        for (File f : children) {
            if (f.isDirectory()) collectFilesRecursive(f, out);
            else if (f.isFile()) out.add(f);
        }
    }

    private static void copyFileStream(File src, File dst) throws Exception {
        try (FileInputStream fis = new FileInputStream(src);
             FileOutputStream fos = new FileOutputStream(dst)) {
            byte[] buf = new byte[65536];
            int n;
            while ((n = fis.read(buf)) > 0) {
                fos.write(buf, 0, n);
            }
        }
    }

    /** Returns true if a ModEntry contains Nemesis, Pandora, or FNIS animation files requiring behavior generation. */
    public static boolean containsBehaviorOrFnisFiles(ModEntry mod) {
        if (mod == null || mod.files == null) return false;
        for (String rel : mod.files) {
            if (rel == null) continue;
            String low = rel.toLowerCase(Locale.ROOT).replace('\\', '/');
            if (low.startsWith("nemesis_engine/mod/")
                || low.startsWith("pandora_engine/mod/")
                || (low.startsWith("meshes/actors/") && low.contains("/animations/") && low.contains("fnis_") && low.endsWith("_list.txt"))) {
                return true;
            }
        }
        return false;
    }

    /* =========================================================================
     * Atomic Conflict-Ordered Deployment to <GAME_ROOT>/Data/
     * ========================================================================= */

    public synchronized void applyDeployment(List<ModEntry> mods, Set<String> autoEnablePlugins) throws Exception {
        applyDeployment(mods, autoEnablePlugins, null);
    }

    public synchronized void applyDeployment(
            List<ModEntry> mods,
            Set<String> autoEnablePlugins,
            ArchiveExtractor.ProgressCallback cb) throws Exception {
        ensureDirs();
        Map<String, String> prevDeployed = loadDeployedIndex(); /* relLower -> "modId|relExact" */
        Set<String> installedModIds = new HashSet<>();
        for (ModEntry m : mods) {
            if (m != null && m.id != null && !m.id.isEmpty()) installedModIds.add(m.id);
        }

        /* Desired state: later enabled mods win file conflicts */
        LinkedHashMap<String, String[]> desired = new LinkedHashMap<>(); /* relLower -> [modId, relExact] */
        for (ModEntry m : mods) {
            if (!m.enabled) continue;
            for (String rel : m.files) {
                desired.put(rel.toLowerCase(Locale.ROOT), new String[]{ m.id, rel });
            }
        }

        /* 1. Undeploy files that are no longer provided by any enabled mod (move back to staging or delete) */
        for (Map.Entry<String, String> prev : prevDeployed.entrySet()) {
            String relLow = prev.getKey();
            if (!desired.containsKey(relLow)) {
                String[] parts = prev.getValue().split("\\|", 2);
                String prevModId = parts.length == 2 ? parts[0] : "";
                String relExact = parts.length == 2 ? parts[1] : relLow;
                File target = resolveCaseInsensitiveFile(dataDir, relExact);
                if (target != null && target.isFile()) {
                    if (!prevModId.isEmpty() && installedModIds.contains(prevModId)) {
                        /* Mod is disabled (still installed): park file back into its staging folder (0% duplication) */
                        File stageDst = new File(new File(stagingRoot, prevModId), relExact);
                        moveFile(target, stageDst);
                    } else {
                        /* Mod was uninstalled: remove active file from Data/ */
                        target.delete();
                    }
                    pruneEmptyParents(target.getParentFile(), dataDir);
                }
                File backup = resolveCaseInsensitiveFile(backupRoot, relExact);
                if (backup != null && backup.isFile()) {
                    File restoreDst = new File(dataDir, relExact);
                    moveFile(backup, restoreDst);
                    pruneEmptyParents(backup.getParentFile(), backupRoot);
                }
            }
        }

        /* 2. Fast Delta Move-Deploy: skip unchanged files already owned by the same mod in deployed_index.json
         * (eliminates 30,000+ redundant Android FUSE syscalls when toggling a single mod on/off!).
         * Only newly enabled, overridden, or re-enabled files are moved and verified in Data/. */
        LinkedHashMap<String, String> nextDeployed = new LinkedHashMap<>();
        List<String> failedDeploy = new ArrayList<>();
        int totalDelta = 0;
        for (Map.Entry<String, String[]> want : desired.entrySet()) {
            String wantVal = want.getValue()[0] + "|" + want.getValue()[1];
            if (!wantVal.equals(prevDeployed.get(want.getKey()))) totalDelta++;
        }
        int doneDeploy = 0;
        for (Map.Entry<String, String[]> want : desired.entrySet()) {
            String relLow = want.getKey();
            String modId = want.getValue()[0];
            String relExact = want.getValue()[1];
            String prevVal = prevDeployed.get(relLow);
            String wantVal = modId + "|" + relExact;

            if (wantVal.equals(prevVal)) {
                /* Unchanged active owner: trust deployed_index.json without touching Android FUSE */
                nextDeployed.put(relLow, wantVal);
                continue;
            }

            File modStageDir = new File(stagingRoot, modId);
            File src = resolveCaseInsensitiveFile(modStageDir, relExact);
            if (src == null) src = new File(modStageDir, relExact);
            File dst = resolveCaseInsensitiveFile(dataDir, relExact);

            /* New file or ownership changed (conflict override / re-enabled mod) */
            if (!src.isFile()) {
                if (dst != null && dst.isFile()) {
                    /* File is already physically present at Data/ destination (e.g. recovered index) */
                    nextDeployed.put(relLow, wantVal);
                } else if (isOptionalDocOrMediaFile(relLow)) {
                    /* Non-gameplay doc/screenshot removed externally (e.g. Android Gallery): skip cleanly without blocking installs */
                    android.util.Log.w("SKYRECOM_MODS", "Skipping externally removed doc/media file: Data/" + relExact);
                } else {
                    failedDeploy.add("Data/" + relExact + " (origem ausente)");
                    if (prevVal != null) nextDeployed.put(relLow, prevVal);
                }
                doneDeploy++;
                continue;
            }
            if (prevVal != null) {
                /* Park previous mod's active file back to its staging folder if still installed */
                String[] prevParts = prevVal.split("\\|", 2);
                String prevModId = prevParts.length == 2 ? prevParts[0] : "";
                String prevRelExact = prevParts.length == 2 ? prevParts[1] : relLow;
                File prevTarget = resolveCaseInsensitiveFile(dataDir, prevRelExact);
                if (prevTarget != null && prevTarget.isFile()) {
                    if (!prevModId.isEmpty() && installedModIds.contains(prevModId)) {
                        File prevStageDst = new File(new File(stagingRoot, prevModId), prevRelExact);
                        moveFile(prevTarget, prevStageDst);
                    } else {
                        prevTarget.delete();
                    }
                    pruneEmptyParents(prevTarget.getParentFile(), dataDir);
                }
            } else if (dst != null && dst.isFile()) {
                /* Pre-existing unmanaged/vanilla file in Data/: move to vanilla_backup/ (0% duplication) */
                File bk = resolveCaseInsensitiveFile(backupRoot, relExact);
                if (bk == null) bk = new File(backupRoot, relExact);
                if (!bk.isFile()) {
                    moveFile(dst, bk);
                } else {
                    dst.delete();
                }
            }

            File finalDst = new File(dataDir, relExact);
            long expectedLen = src.length();
            moveFile(src, finalDst);
            pruneEmptyParents(src.getParentFile(), stagingRoot);

            /* Silent post-move confirmation: verify file landed at exact Data/ destination with matching length */
            if (!finalDst.isFile() || finalDst.length() != expectedLen) {
                failedDeploy.add("Data/" + relExact);
            } else {
                nextDeployed.put(relLow, wantVal);
            }
            doneDeploy++;
            if (cb != null && (doneDeploy == 1 || doneDeploy == totalDelta || (doneDeploy % 12) == 0)) {
                cb.onProgress(doneDeploy, Math.max(1, totalDelta), "Data/" + relExact);
            }
        }

        saveDeployedIndex(nextDeployed);
        reconcilePluginsAfterDeployment(mods, autoEnablePlugins);
        if (!failedDeploy.isEmpty()) {
            String sample = failedDeploy.size() <= 3
                ? String.join(", ", failedDeploy)
                : (failedDeploy.get(0) + ", " + failedDeploy.get(1) + " (+" + (failedDeploy.size() - 2) + ")");
            throw new IllegalStateException("Falha ao mover/verificar " + failedDeploy.size()
                + " arquivo(s) na pasta Data/ do jogo: " + sample);
        }
    }

    /**
     * Automatically reclaims duplicated disk space from legacy copy-based installs:
     * for any file already deployed in Data/ by its active owner in deployed_index.json,
     * deletes the redundant identical-size copy in SKYRECOM/Mods/staging/<modId>/ and
     * prunes empty staging directories. Zero risk: never deletes unless Data/ already
     * holds the active file with matching byte length.
     *
     * @return total bytes reclaimed
     */
    public synchronized long reclaimLegacyDuplicates() {
        if (!stagingRoot.isDirectory() || !deployedIndexFile.isFile()) return 0L;
        Map<String, String> deployed = loadDeployedIndex();
        if (deployed.isEmpty()) return 0L;
        long freed = 0L;
        Map<String, Boolean> modDirExists = new HashMap<>();
        for (Map.Entry<String, String> e : deployed.entrySet()) {
            String val = e.getValue();
            if (val == null || val.isEmpty()) continue;
            String[] parts = val.split("\\|", 2);
            if (parts.length != 2) continue;
            String modId = parts[0];
            String relExact = parts[1];
            File modStage = new File(stagingRoot, modId);
            Boolean hasDir = modDirExists.get(modId);
            if (hasDir == null) {
                hasDir = modStage.isDirectory();
                modDirExists.put(modId, hasDir);
            }
            if (!hasDir) continue;
            /* Staging files were written by ModManager at exact relExact: O(1) stat, never triggers O(N) listFiles() */
            File src = new File(modStage, relExact);
            if (!src.isFile()) continue;
            File dst = new File(dataDir, relExact);
            if (!dst.isFile()) {
                dst = resolveCaseInsensitiveFile(dataDir, relExact);
            }
            if (dst != null && dst.isFile() && dst.length() == src.length()) {
                long sz = src.length();
                if (src.delete()) {
                    freed += sz;
                    pruneEmptyParents(src.getParentFile(), stagingRoot);
                }
            }
        }
        return freed;
    }

    private Map<String, String> loadDeployedIndex() {
        LinkedHashMap<String, String> map = new LinkedHashMap<>();
        if (!deployedIndexFile.isFile()) return map;
        try {
            JSONObject o = new JSONObject(readUtf8(deployedIndexFile));
            JSONArray names = o.names();
            if (names != null) {
                for (int i = 0; i < names.length(); i++) {
                    String k = names.optString(i, "");
                    if (!k.isEmpty()) map.put(k, o.optString(k, ""));
                }
            }
        } catch (Exception ignored) {}
        return map;
    }

    private void saveDeployedIndex(Map<String, String> map) throws Exception {
        JSONObject o = new JSONObject();
        for (Map.Entry<String, String> e : map.entrySet()) {
            o.put(e.getKey(), e.getValue());
        }
        writeUtf8(deployedIndexFile, o.toString(2));
    }

    /* =========================================================================
     * Skyrim LE Plugin Load Order (plugins.txt + loadorder.txt + DLCList.txt)
     * ========================================================================= */

    public synchronized List<PluginEntry> loadPlugins() {
        ensureDirs();
        /* Map pluginLower -> owner mod name */
        Map<String, String> pluginOwner = new HashMap<>();
        for (ModEntry m : loadMods()) {
            if (!m.enabled) continue;
            for (String p : m.plugins) {
                pluginOwner.put(p.toLowerCase(Locale.ROOT), m.name);
            }
        }

        /* Scan actual Data/*.esm and Data/*.esp on disk */
        LinkedHashMap<String, File> diskPlugins = new LinkedHashMap<>();
        File[] files = dataDir.listFiles();
        if (files != null) {
            Arrays.sort(files, new Comparator<File>() {
                @Override public int compare(File a, File b) {
                    return a.getName().compareToIgnoreCase(b.getName());
                }
            });
            for (File f : files) {
                if (!f.isFile()) continue;
                String low = f.getName().toLowerCase(Locale.ROOT);
                if (low.endsWith(".esm") || low.endsWith(".esp")) {
                    diskPlugins.put(low, f);
                }
            }
        }

        /* Read existing plugins.txt (active set) & loadorder.txt (full order) */
        List<String> activeOrder = readPluginLines(new File(appDataSkyrimDir, "plugins.txt"));
        List<String> fullOrder = readPluginLines(new File(appDataSkyrimDir, "loadorder.txt"));
        Set<String> activeSet = new HashSet<>();
        for (String a : activeOrder) activeSet.add(a.toLowerCase(Locale.ROOT));
        if (activeOrder.isEmpty()) {
            /* First run: default official masters active */
            for (String om : OFFICIAL_MASTERS) {
                if (diskPlugins.containsKey(om.toLowerCase(Locale.ROOT))) {
                    activeSet.add(om.toLowerCase(Locale.ROOT));
                }
            }
        }
        activeSet.add("skyrim.esm");

        /* Build ordered list: official masters first if not present, then loadorder.txt, then plugins.txt, then remaining disk plugins.
         * If USLEEP is freshly detected (not yet in loadorder.txt), place it directly after Dragonborn.esm (standard LOOT rule). */
        Set<String> fullOrderSet = new HashSet<>();
        for (String s : fullOrder) fullOrderSet.add(s.toLowerCase(Locale.ROOT));
        boolean usleepFresh = diskPlugins.containsKey(USLEEP_PLUGIN_LOWER) && !fullOrderSet.contains(USLEEP_PLUGIN_LOWER);

        LinkedHashSet<String> orderedKeys = new LinkedHashSet<>();
        if (diskPlugins.containsKey("skyrim.esm")) orderedKeys.add("skyrim.esm");
        if (usleepFresh) {
            for (String om : OFFICIAL_MASTERS) {
                String k = om.toLowerCase(Locale.ROOT);
                if (diskPlugins.containsKey(k)) orderedKeys.add(k);
            }
            orderedKeys.add(USLEEP_PLUGIN_LOWER);
        }
        for (String s : fullOrder) {
            String k = s.toLowerCase(Locale.ROOT);
            if (diskPlugins.containsKey(k)) orderedKeys.add(k);
        }
        for (String s : activeOrder) {
            String k = s.toLowerCase(Locale.ROOT);
            if (diskPlugins.containsKey(k)) orderedKeys.add(k);
        }
        for (String om : OFFICIAL_MASTERS) {
            String k = om.toLowerCase(Locale.ROOT);
            if (diskPlugins.containsKey(k)) orderedKeys.add(k);
        }
        for (String k : diskPlugins.keySet()) {
            orderedKeys.add(k);
        }

        List<PluginEntry> masters = new ArrayList<>();
        List<PluginEntry> esps = new ArrayList<>();
        for (String k : orderedKeys) {
            File f = diskPlugins.get(k);
            if (f == null) continue;
            boolean isSkyrim = k.equals("skyrim.esm");
            boolean isMaster = isSkyrim || k.endsWith(".esm") || hasTes4MasterFlag(f);
            boolean active = isSkyrim || activeSet.contains(k);
            PluginEntry pe = new PluginEntry(f.getName(), active, isMaster, isSkyrim, pluginOwner.get(k));
            if (isMaster) masters.add(pe);
            else esps.add(pe);
        }

        /* Ensure Skyrim.esm is strictly #0 */
        List<PluginEntry> result = new ArrayList<>(masters.size() + esps.size());
        for (PluginEntry pe : masters) {
            if (pe.locked) { result.add(0, pe); } else { result.add(pe); }
        }
        result.addAll(esps);
        return result;
    }

    public synchronized void savePlugins(List<PluginEntry> plugins) throws Exception {
        ensureDirs();
        /* Enforce Skyrim.esm #0 & masters before non-masters */
        List<PluginEntry> masters = new ArrayList<>();
        List<PluginEntry> esps = new ArrayList<>();
        for (PluginEntry pe : plugins) {
            if (pe.locked) {
                pe.active = true;
                masters.add(0, pe);
            } else if (pe.isMaster) {
                masters.add(pe);
            } else {
                esps.add(pe);
            }
        }
        List<PluginEntry> ordered = new ArrayList<>(masters.size() + esps.size());
        ordered.addAll(masters);
        ordered.addAll(esps);

        /* Write Skyrim LE plugins.txt (NO '*' prefix — authentic 1.9.32.0 format!) */
        StringBuilder plSb = new StringBuilder();
        StringBuilder loSb = new StringBuilder();
        StringBuilder dlcSb = new StringBuilder();
        for (PluginEntry pe : ordered) {
            loSb.append(pe.filename).append("\r\n");
            if (pe.active) {
                plSb.append(pe.filename).append("\r\n");
                String low = pe.filename.toLowerCase(Locale.ROOT);
                if (low.equals("dawnguard.esm") || low.equals("hearthfires.esm") || low.equals("dragonborn.esm")) {
                    dlcSb.append(pe.filename).append("\r\n");
                }
            }
        }
        writeUtf8(new File(appDataSkyrimDir, "plugins.txt"), plSb.toString());
        writeUtf8(new File(appDataSkyrimDir, "loadorder.txt"), loSb.toString());
        writeUtf8(new File(appDataSkyrimDir, "DLCList.txt"), dlcSb.toString());
    }

    private void reconcilePluginsAfterDeployment(List<ModEntry> mods, Set<String> autoEnablePlugins) throws Exception {
        List<PluginEntry> plugins = loadPlugins();
        if (autoEnablePlugins != null && !autoEnablePlugins.isEmpty()) {
            Set<String> enableLow = new HashSet<>();
            for (String s : autoEnablePlugins) enableLow.add(s.toLowerCase(Locale.ROOT));
            PluginEntry usleepEntry = null;
            for (PluginEntry pe : plugins) {
                String low = pe.filename.toLowerCase(Locale.ROOT);
                if (enableLow.contains(low)) {
                    pe.active = true;
                    if (low.equals(USLEEP_PLUGIN_LOWER)) {
                        usleepEntry = pe;
                    }
                }
            }
            /* Standard LOOT order: place freshly installed/re-enabled USLEEP right after official masters */
            if (usleepEntry != null) {
                plugins.remove(usleepEntry);
                int insertAt = 0;
                for (int i = 0; i < plugins.size(); i++) {
                    String low = plugins.get(i).filename.toLowerCase(Locale.ROOT);
                    boolean isOfficial = false;
                    for (String om : OFFICIAL_MASTERS) {
                        if (low.equals(om.toLowerCase(Locale.ROOT))) { isOfficial = true; break; }
                    }
                    if (isOfficial) insertAt = i + 1;
                }
                plugins.add(insertAt, usleepEntry);
            }
        }
        savePlugins(plugins);
    }

    /** Reads TES4 header record flags (offset 8, LE uint32): bit 0x00000001 = ESM master flag */
    private static boolean hasTes4MasterFlag(File f) {
        try (FileInputStream fis = new FileInputStream(f)) {
            byte[] hdr = new byte[12];
            if (fis.read(hdr) != 12) return false;
            if (hdr[0] == 'T' && hdr[1] == 'E' && hdr[2] == 'S' && hdr[3] == '4') {
                return (hdr[8] & 0x01) != 0;
            }
        } catch (Exception ignored) {}
        return false;
    }

    private static List<String> readPluginLines(File f) {
        List<String> out = new ArrayList<>();
        if (!f.isFile()) return out;
        try (BufferedReader br = new BufferedReader(new InputStreamReader(new FileInputStream(f), StandardCharsets.UTF_8))) {
            String line;
            while ((line = br.readLine()) != null) {
                String t = line.trim();
                if (t.isEmpty() || t.startsWith("#")) continue;
                if (t.startsWith("*")) t = t.substring(1).trim();
                if (!t.isEmpty()) out.add(t);
            }
        } catch (Exception ignored) {}
        return out;
    }

    /* =========================================================================
     * File Utilities
     * ========================================================================= */

    private static boolean hasModId(List<ModEntry> mods, String id) {
        for (ModEntry m : mods) if (m.id.equalsIgnoreCase(id)) return true;
        return false;
    }

    private static String sanitizeId(String name) {
        String s = name.toLowerCase(Locale.ROOT).replaceAll("[^a-z0-9]+", "_");
        while (s.startsWith("_")) s = s.substring(1);
        while (s.endsWith("_")) s = s.substring(0, s.length() - 1);
        if (s.isEmpty()) s = "mod";
        if (s.length() > 48) s = s.substring(0, 48);
        return s;
    }

    /**
     * Moves a file with zero space duplication: uses instantaneous same-volume renameTo()
     * first, falling back to safe copy + length verify + source delete only if cross-volume.
     */
    private static void moveFile(File src, File dst) throws Exception {
        if (src == null || dst == null) return;
        if (src.equals(dst)) return;
        try {
            if (src.getCanonicalFile().equals(dst.getCanonicalFile())) return;
        } catch (Exception ignored) {}
        File parent = dst.getParentFile();
        if (parent != null && !parent.exists()) parent.mkdirs();
        long expectedLen = src.length();
        /* 1. Try direct atomic POSIX rename */
        if (src.renameTo(dst) && dst.isFile() && dst.length() == expectedLen) {
            return;
        }
        /* 2. Some Android FUSE/exFAT mounts reject rename over existing target: delete dst & retry rename */
        if (dst.exists()) {
            dst.delete();
            if (src.renameTo(dst) && dst.isFile() && dst.length() == expectedLen) {
                return;
            }
        }
        /* 3. Cross-filesystem fallback: copy -> verify -> remove source */
        copyFile(src, dst);
        if (!dst.isFile() || dst.length() != expectedLen) {
            throw new IllegalStateException("Falha ao mover arquivo: " + dst.getName());
        }
        src.delete();
    }

    private static void copyFile(File src, File dst) throws Exception {
        File parent = dst.getParentFile();
        if (parent != null && !parent.exists()) parent.mkdirs();
        try (FileInputStream in = new FileInputStream(src);
             FileOutputStream out = new FileOutputStream(dst)) {
            byte[] buf = new byte[32768];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
        }
    }

    private static void deleteRecursive(File f) {
        if (f == null || !f.exists()) return;
        if (f.isDirectory()) {
            File[] kids = f.listFiles();
            if (kids != null) for (File k : kids) deleteRecursive(k);
        }
        f.delete();
    }

    private static void pruneEmptyParents(File dir, File stopAt) {
        while (dir != null && !dir.equals(stopAt)) {
            String[] list = dir.list();
            if (list == null || list.length > 0) break;
            dir.delete();
            dir = dir.getParentFile();
        }
    }

    private static String readUtf8(File f) throws Exception {
        try (FileInputStream fis = new FileInputStream(f)) {
            ByteArrayOutputStream bos = new ByteArrayOutputStream();
            byte[] buf = new byte[8192];
            int n;
            while ((n = fis.read(buf)) > 0) bos.write(buf, 0, n);
            return new String(bos.toByteArray(), StandardCharsets.UTF_8);
        }
    }

    private static void writeUtf8(File f, String content) throws Exception {
        File p = f.getParentFile();
        if (p != null && !p.exists()) p.mkdirs();
        try (OutputStreamWriter w = new OutputStreamWriter(new FileOutputStream(f), StandardCharsets.UTF_8)) {
            w.write(content);
        }
    }
}
