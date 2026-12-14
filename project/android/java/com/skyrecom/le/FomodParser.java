package com.skyrecom.le;

import android.util.Xml;

import org.xmlpull.v1.XmlPullParser;

import java.io.ByteArrayInputStream;
import java.io.File;
import java.io.InputStreamReader;
import java.nio.charset.Charset;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;

/**
 * Clean-room Skyrim LE FOMOD XML Parser & Dependency/File-Plan Evaluator.
 * Parses fomod/info.xml and fomod/ModuleConfig.xml using Android's XmlPullParser.
 */
public final class FomodParser {

    public static final class ModInfo {
        public String name = "";
        public String author = "";
        public String version = "";
        public String description = "";
    }

    public static final class FileOp {
        public boolean isFolder;
        public String source = "";
        public String destination = "";
        public int priority = 0;
        public boolean alwaysInstall = false;
        public boolean installIfUsable = false;
    }

    public static final class FlagSetter {
        public String name = "";
        public String value = "";
    }

    public static final class DepNode {
        public String kind; /* "composite", "file", "flag", "game" */
        public String operator = "And"; /* "And" | "Or" */
        public String file = "";
        public String state = "";       /* "Active" | "Inactive" | "Missing" */
        public String flag = "";
        public String value = "";
        public String version = "";
        public final List<DepNode> children = new ArrayList<>();
    }

    public static final class DepTypePattern {
        public DepNode dependencies;
        public String typeName = "Optional";
    }

    public static final class PluginOption {
        public String name = "";
        public String description = "";
        public String imagePath = "";
        public String defaultType = "Optional"; /* Required | Recommended | Optional | NotUsable | CouldBeUsable */
        public final List<DepTypePattern> depTypePatterns = new ArrayList<>();
        public final List<FlagSetter> conditionFlags = new ArrayList<>();
        public final List<FileOp> files = new ArrayList<>();
    }

    public static final class OptionGroup {
        public String name = "";
        public String type = "SelectAny"; /* SelectExactlyOne | SelectAtMostOne | SelectAtLeastOne | SelectAny | SelectAll */
        public String pluginsOrder = "Ascending";
        public final List<PluginOption> plugins = new ArrayList<>();
    }

    public static final class InstallStep {
        public String name = "";
        public String groupsOrder = "Explicit";
        public DepNode visible;
        public final List<OptionGroup> groups = new ArrayList<>();
    }

    public static final class ConditionalPattern {
        public DepNode dependencies;
        public final List<FileOp> files = new ArrayList<>();
    }

    public static final class ModuleConfig {
        public String moduleName = "";
        public String moduleImagePath = "";
        public String fomodBasePrefix = ""; /* e.g. "" or "WrapperDir/" */
        public String stepsOrder = "Ascending";
        public final List<FileOp> requiredInstallFiles = new ArrayList<>();
        public final List<InstallStep> installSteps = new ArrayList<>();
        public final List<ConditionalPattern> conditionalFileInstalls = new ArrayList<>();
    }

    public interface EnvContext {
        /** Returns "Active", "Inactive", or "Missing" for a Data/-relative filename. */
        String getFileState(String relFile);
        String getGameVersion();
    }

    /* Decode UTF-8 or UTF-16LE/BE XML byte arrays cleanly */
    private static String decodeXmlBytes(byte[] data) {
        if (data == null || data.length == 0) return "";
        int off = 0;
        Charset cs = StandardCharsets.UTF_8;
        if (data.length >= 2 && (data[0] & 0xFF) == 0xFF && (data[1] & 0xFF) == 0xFE) {
            cs = StandardCharsets.UTF_16LE;
            off = 2;
        } else if (data.length >= 2 && (data[0] & 0xFF) == 0xFE && (data[1] & 0xFF) == 0xFF) {
            cs = StandardCharsets.UTF_16BE;
            off = 2;
        } else if (data.length >= 3 && (data[0] & 0xFF) == 0xEF && (data[1] & 0xFF) == 0xBB && (data[2] & 0xFF) == 0xBF) {
            cs = StandardCharsets.UTF_8;
            off = 3;
        } else if (data.length >= 4 && data[1] == 0 && data[3] == 0) {
            cs = StandardCharsets.UTF_16LE;
        } else if (data.length >= 4 && data[0] == 0 && data[2] == 0) {
            cs = StandardCharsets.UTF_16BE;
        }
        String s = new String(data, off, data.length - off, cs);
        /* Strip invalid XML control chars if any */
        StringBuilder sb = new StringBuilder(s.length());
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            if (c == 0x09 || c == 0x0A || c == 0x0D || (c >= 0x20 && c <= 0xD7FF) || (c >= 0xE000 && c <= 0xFFFD)) {
                sb.append(c);
            }
        }
        return sb.toString().trim();
    }

    public static ModInfo parseInfoXml(byte[] data) {
        ModInfo info = new ModInfo();
        if (data == null || data.length == 0) return info;
        try {
            String xml = decodeXmlBytes(data);
            XmlPullParser xp = Xml.newPullParser();
            xp.setInput(new InputStreamReader(new ByteArrayInputStream(xml.getBytes(StandardCharsets.UTF_8)), StandardCharsets.UTF_8));
            int ev = xp.getEventType();
            while (ev != XmlPullParser.END_DOCUMENT) {
                if (ev == XmlPullParser.START_TAG) {
                    String tag = xp.getName().toLowerCase(Locale.ROOT);
                    if (tag.equals("name")) info.name = safeNextText(xp);
                    else if (tag.equals("author")) info.author = safeNextText(xp);
                    else if (tag.equals("version")) info.version = safeNextText(xp);
                    else if (tag.equals("description")) info.description = safeNextText(xp);
                }
                ev = xp.next();
            }
        } catch (Exception ignored) {}
        return info;
    }

    public static ModuleConfig parseModuleConfig(byte[] data, String fomodBasePrefix) throws Exception {
        ModuleConfig cfg = new ModuleConfig();
        cfg.fomodBasePrefix = fomodBasePrefix != null ? fomodBasePrefix : "";
        String xml = decodeXmlBytes(data);
        XmlPullParser xp = Xml.newPullParser();
        xp.setFeature(XmlPullParser.FEATURE_PROCESS_NAMESPACES, false);
        xp.setInput(new InputStreamReader(new ByteArrayInputStream(xml.getBytes(StandardCharsets.UTF_8)), StandardCharsets.UTF_8));

        int ev = xp.getEventType();
        while (ev != XmlPullParser.END_DOCUMENT) {
            if (ev == XmlPullParser.START_TAG) {
                String tag = xp.getName();
                if ("moduleName".equalsIgnoreCase(tag)) {
                    cfg.moduleName = safeNextText(xp);
                } else if ("moduleImage".equalsIgnoreCase(tag)) {
                    String p = attr(xp, "path");
                    if (p != null) cfg.moduleImagePath = normalizeSlash(p);
                } else if ("requiredInstallFiles".equalsIgnoreCase(tag)) {
                    parseFilesBlock(xp, tag, cfg.requiredInstallFiles);
                } else if ("installSteps".equalsIgnoreCase(tag)) {
                    String ord = attr(xp, "order");
                    if (ord != null && !ord.isEmpty()) cfg.stepsOrder = ord;
                    parseInstallSteps(xp, tag, cfg.installSteps);
                    sortByOrder(cfg.installSteps, cfg.stepsOrder, new NameGetter<InstallStep>() {
                        @Override public String get(InstallStep t) { return t.name; }
                    });
                } else if ("conditionalFileInstalls".equalsIgnoreCase(tag)) {
                    parseConditionalInstalls(xp, tag, cfg.conditionalFileInstalls);
                }
            }
            ev = xp.next();
        }
        return cfg;
    }

    private interface NameGetter<T> { String get(T t); }

    private static <T> void sortByOrder(List<T> list, String order, final NameGetter<T> ng) {
        if (order == null || "Explicit".equalsIgnoreCase(order) || list.size() <= 1) return;
        final boolean desc = "Descending".equalsIgnoreCase(order);
        Collections.sort(list, new Comparator<T>() {
            @Override public int compare(T a, T b) {
                int c = ng.get(a).compareToIgnoreCase(ng.get(b));
                return desc ? -c : c;
            }
        });
    }

    private static String attr(XmlPullParser xp, String name) {
        for (int i = 0; i < xp.getAttributeCount(); i++) {
            if (name.equalsIgnoreCase(xp.getAttributeName(i))) {
                return xp.getAttributeValue(i);
            }
        }
        return null;
    }

    private static String safeNextText(XmlPullParser xp) {
        try {
            String t = xp.nextText();
            return t != null ? t.trim() : "";
        } catch (Exception e) {
            return "";
        }
    }

    private static void parseFilesBlock(XmlPullParser xp, String endTag, List<FileOp> out) throws Exception {
        int ev = xp.next();
        while (ev != XmlPullParser.END_DOCUMENT) {
            if (ev == XmlPullParser.END_TAG && endTag.equalsIgnoreCase(xp.getName())) return;
            if (ev == XmlPullParser.START_TAG) {
                String t = xp.getName();
                if ("file".equalsIgnoreCase(t) || "folder".equalsIgnoreCase(t)) {
                    FileOp op = new FileOp();
                    op.isFolder = "folder".equalsIgnoreCase(t);
                    String src = attr(xp, "source");
                    String dst = attr(xp, "destination");
                    String pri = attr(xp, "priority");
                    String alw = attr(xp, "alwaysInstall");
                    String iiu = attr(xp, "installIfUsable");
                    op.source = src != null ? normalizeSlash(src) : "";
                    op.destination = dst != null ? normalizeSlash(dst) : (op.isFolder ? "" : op.source);
                    if (pri != null) {
                        try { op.priority = Integer.parseInt(pri.trim()); } catch (Exception ignored) {}
                    }
                    op.alwaysInstall = "true".equalsIgnoreCase(alw);
                    op.installIfUsable = "true".equalsIgnoreCase(iiu);
                    out.add(op);
                }
            }
            ev = xp.next();
        }
    }

    private static DepNode parseDependencyBlock(XmlPullParser xp, String endTag) throws Exception {
        DepNode root = new DepNode();
        root.kind = "composite";
        String op = attr(xp, "operator");
        if (op != null && !op.isEmpty()) root.operator = op;

        int ev = xp.next();
        while (ev != XmlPullParser.END_DOCUMENT) {
            if (ev == XmlPullParser.END_TAG && endTag.equalsIgnoreCase(xp.getName())) return root;
            if (ev == XmlPullParser.START_TAG) {
                String t = xp.getName();
                if ("dependencies".equalsIgnoreCase(t)) {
                    root.children.add(parseDependencyBlock(xp, t));
                } else if ("fileDependency".equalsIgnoreCase(t)) {
                    DepNode d = new DepNode();
                    d.kind = "file";
                    d.file = nonNull(attr(xp, "file"));
                    d.state = nonNull(attr(xp, "state"));
                    root.children.add(d);
                } else if ("flagDependency".equalsIgnoreCase(t)) {
                    DepNode d = new DepNode();
                    d.kind = "flag";
                    d.flag = nonNull(attr(xp, "flag"));
                    d.value = nonNull(attr(xp, "value"));
                    root.children.add(d);
                } else if ("gameDependency".equalsIgnoreCase(t)) {
                    DepNode d = new DepNode();
                    d.kind = "game";
                    d.version = nonNull(attr(xp, "version"));
                    root.children.add(d);
                }
            }
            ev = xp.next();
        }
        return root;
    }

    private static void parseInstallSteps(XmlPullParser xp, String endTag, List<InstallStep> out) throws Exception {
        int ev = xp.next();
        while (ev != XmlPullParser.END_DOCUMENT) {
            if (ev == XmlPullParser.END_TAG && endTag.equalsIgnoreCase(xp.getName())) return;
            if (ev == XmlPullParser.START_TAG && "installStep".equalsIgnoreCase(xp.getName())) {
                InstallStep step = new InstallStep();
                step.name = nonNull(attr(xp, "name"));
                parseSingleStep(xp, "installStep", step);
                out.add(step);
            }
            ev = xp.next();
        }
    }

    private static void parseSingleStep(XmlPullParser xp, String endTag, InstallStep step) throws Exception {
        int ev = xp.next();
        while (ev != XmlPullParser.END_DOCUMENT) {
            if (ev == XmlPullParser.END_TAG && endTag.equalsIgnoreCase(xp.getName())) return;
            if (ev == XmlPullParser.START_TAG) {
                String t = xp.getName();
                if ("visible".equalsIgnoreCase(t)) {
                    step.visible = parseDependencyBlock(xp, t);
                } else if ("optionalFileGroups".equalsIgnoreCase(t)) {
                    String ord = attr(xp, "order");
                    if (ord != null && !ord.isEmpty()) step.groupsOrder = ord;
                    parseGroups(xp, t, step.groups);
                    sortByOrder(step.groups, step.groupsOrder, new NameGetter<OptionGroup>() {
                        @Override public String get(OptionGroup g) { return g.name; }
                    });
                }
            }
            ev = xp.next();
        }
    }

    private static void parseGroups(XmlPullParser xp, String endTag, List<OptionGroup> out) throws Exception {
        int ev = xp.next();
        while (ev != XmlPullParser.END_DOCUMENT) {
            if (ev == XmlPullParser.END_TAG && endTag.equalsIgnoreCase(xp.getName())) return;
            if (ev == XmlPullParser.START_TAG && "group".equalsIgnoreCase(xp.getName())) {
                OptionGroup g = new OptionGroup();
                g.name = nonNull(attr(xp, "name"));
                String gt = attr(xp, "type");
                if (gt != null && !gt.isEmpty()) g.type = gt;
                parseSingleGroup(xp, "group", g);
                out.add(g);
            }
            ev = xp.next();
        }
    }

    private static void parseSingleGroup(XmlPullParser xp, String endTag, OptionGroup g) throws Exception {
        int ev = xp.next();
        while (ev != XmlPullParser.END_DOCUMENT) {
            if (ev == XmlPullParser.END_TAG && endTag.equalsIgnoreCase(xp.getName())) return;
            if (ev == XmlPullParser.START_TAG && "plugins".equalsIgnoreCase(xp.getName())) {
                String ord = attr(xp, "order");
                if (ord != null && !ord.isEmpty()) g.pluginsOrder = ord;
                parsePlugins(xp, "plugins", g.plugins);
                sortByOrder(g.plugins, g.pluginsOrder, new NameGetter<PluginOption>() {
                    @Override public String get(PluginOption p) { return p.name; }
                });
            }
            ev = xp.next();
        }
    }

    private static void parsePlugins(XmlPullParser xp, String endTag, List<PluginOption> out) throws Exception {
        int ev = xp.next();
        while (ev != XmlPullParser.END_DOCUMENT) {
            if (ev == XmlPullParser.END_TAG && endTag.equalsIgnoreCase(xp.getName())) return;
            if (ev == XmlPullParser.START_TAG && "plugin".equalsIgnoreCase(xp.getName())) {
                PluginOption p = new PluginOption();
                p.name = nonNull(attr(xp, "name"));
                parseSinglePlugin(xp, "plugin", p);
                out.add(p);
            }
            ev = xp.next();
        }
    }

    private static void parseSinglePlugin(XmlPullParser xp, String endTag, PluginOption p) throws Exception {
        int ev = xp.next();
        while (ev != XmlPullParser.END_DOCUMENT) {
            if (ev == XmlPullParser.END_TAG && endTag.equalsIgnoreCase(xp.getName())) return;
            if (ev == XmlPullParser.START_TAG) {
                String t = xp.getName();
                if ("description".equalsIgnoreCase(t)) {
                    p.description = safeNextText(xp);
                } else if ("image".equalsIgnoreCase(t)) {
                    String ip = attr(xp, "path");
                    if (ip != null) p.imagePath = normalizeSlash(ip);
                } else if ("files".equalsIgnoreCase(t)) {
                    parseFilesBlock(xp, t, p.files);
                } else if ("conditionFlags".equalsIgnoreCase(t)) {
                    parseFlagsBlock(xp, t, p.conditionFlags);
                } else if ("typeDescriptor".equalsIgnoreCase(t)) {
                    parseTypeDescriptor(xp, t, p);
                }
            }
            ev = xp.next();
        }
    }

    private static void parseFlagsBlock(XmlPullParser xp, String endTag, List<FlagSetter> out) throws Exception {
        int ev = xp.next();
        while (ev != XmlPullParser.END_DOCUMENT) {
            if (ev == XmlPullParser.END_TAG && endTag.equalsIgnoreCase(xp.getName())) return;
            if (ev == XmlPullParser.START_TAG && "flag".equalsIgnoreCase(xp.getName())) {
                FlagSetter fs = new FlagSetter();
                fs.name = nonNull(attr(xp, "name"));
                fs.value = safeNextText(xp);
                out.add(fs);
            }
            ev = xp.next();
        }
    }

    private static void parseTypeDescriptor(XmlPullParser xp, String endTag, PluginOption p) throws Exception {
        int ev = xp.next();
        while (ev != XmlPullParser.END_DOCUMENT) {
            if (ev == XmlPullParser.END_TAG && endTag.equalsIgnoreCase(xp.getName())) return;
            if (ev == XmlPullParser.START_TAG) {
                String t = xp.getName();
                if ("type".equalsIgnoreCase(t)) {
                    String n = attr(xp, "name");
                    if (n != null && !n.isEmpty()) p.defaultType = n;
                } else if ("defaultType".equalsIgnoreCase(t)) {
                    String n = attr(xp, "name");
                    if (n != null && !n.isEmpty()) p.defaultType = n;
                } else if ("pattern".equalsIgnoreCase(t)) {
                    DepTypePattern pat = new DepTypePattern();
                    parseDepTypePattern(xp, t, pat);
                    p.depTypePatterns.add(pat);
                }
            }
            ev = xp.next();
        }
    }

    private static void parseDepTypePattern(XmlPullParser xp, String endTag, DepTypePattern pat) throws Exception {
        int ev = xp.next();
        while (ev != XmlPullParser.END_DOCUMENT) {
            if (ev == XmlPullParser.END_TAG && endTag.equalsIgnoreCase(xp.getName())) return;
            if (ev == XmlPullParser.START_TAG) {
                String t = xp.getName();
                if ("dependencies".equalsIgnoreCase(t)) {
                    pat.dependencies = parseDependencyBlock(xp, t);
                } else if ("type".equalsIgnoreCase(t)) {
                    String n = attr(xp, "name");
                    if (n != null && !n.isEmpty()) pat.typeName = n;
                }
            }
            ev = xp.next();
        }
    }

    private static void parseConditionalInstalls(XmlPullParser xp, String endTag, List<ConditionalPattern> out) throws Exception {
        int ev = xp.next();
        while (ev != XmlPullParser.END_DOCUMENT) {
            if (ev == XmlPullParser.END_TAG && endTag.equalsIgnoreCase(xp.getName())) return;
            if (ev == XmlPullParser.START_TAG && "pattern".equalsIgnoreCase(xp.getName())) {
                ConditionalPattern cp = new ConditionalPattern();
                parseCondPattern(xp, "pattern", cp);
                out.add(cp);
            }
            ev = xp.next();
        }
    }

    private static void parseCondPattern(XmlPullParser xp, String endTag, ConditionalPattern cp) throws Exception {
        int ev = xp.next();
        while (ev != XmlPullParser.END_DOCUMENT) {
            if (ev == XmlPullParser.END_TAG && endTag.equalsIgnoreCase(xp.getName())) return;
            if (ev == XmlPullParser.START_TAG) {
                String t = xp.getName();
                if ("dependencies".equalsIgnoreCase(t)) {
                    cp.dependencies = parseDependencyBlock(xp, t);
                } else if ("files".equalsIgnoreCase(t)) {
                    parseFilesBlock(xp, t, cp.files);
                }
            }
            ev = xp.next();
        }
    }

    public static boolean evaluateDependency(DepNode node, Map<String, String> flags, EnvContext env) {
        if (node == null) return true;
        if ("composite".equals(node.kind)) {
            if (node.children.isEmpty()) return true;
            boolean isOr = "Or".equalsIgnoreCase(node.operator);
            for (DepNode ch : node.children) {
                boolean r = evaluateDependency(ch, flags, env);
                if (isOr && r) return true;
                if (!isOr && !r) return false;
            }
            return !isOr;
        }
        if ("flag".equals(node.kind)) {
            String cur = flags != null ? flags.get(node.flag) : null;
            if (cur == null) cur = "";
            return cur.equalsIgnoreCase(node.value);
        }
        if ("file".equals(node.kind)) {
            String st = env != null ? env.getFileState(node.file) : "Missing";
            return st.equalsIgnoreCase(node.state);
        }
        if ("game".equals(node.kind)) {
            /* Skyrim LE 1.9.32.0 */
            return compareVersions(env != null ? env.getGameVersion() : "1.9.32.0", node.version) >= 0;
        }
        return true;
    }

    public static String resolvePluginType(PluginOption p, Map<String, String> flags, EnvContext env) {
        for (DepTypePattern pat : p.depTypePatterns) {
            if (evaluateDependency(pat.dependencies, flags, env)) {
                return pat.typeName;
            }
        }
        return p.defaultType;
    }

    /**
     * Builds the final archive-entry -> Data/-relative destination map after the wizard completes.
     * Applies FOMOD priority ordering deterministically.
     */
    public static Map<String, String> resolveInstallMap(
            ModuleConfig cfg,
            List<ArchiveExtractor.EntryInfo> archiveEntries,
            List<PluginOption> selectedPlugins,
            Map<String, String> finalFlags,
            EnvContext env) {
        List<FileOp> ops = new ArrayList<>(cfg.requiredInstallFiles);
        for (PluginOption p : selectedPlugins) {
            ops.addAll(p.files);
        }
        for (ConditionalPattern cp : cfg.conditionalFileInstalls) {
            if (evaluateDependency(cp.dependencies, finalFlags, env)) {
                ops.addAll(cp.files);
            }
        }
        Collections.sort(ops, new Comparator<FileOp>() {
            @Override public int compare(FileOp a, FileOp b) {
                return Integer.compare(a.priority, b.priority);
            }
        });

        /* Map dstLower -> [archiveSrc, dstDataRel] so higher-priority ops cleanly override lower ones */
        LinkedHashMap<String, String[]> resolved = new LinkedHashMap<>();
        String base = normalizeSlash(cfg.fomodBasePrefix);

        for (FileOp op : ops) {
            String srcFull = joinRel(base, op.source);
            String dstBase = sanitizeDataDest(op.destination);

            if (!op.isFolder) {
                /* Exact single file match (case-insensitive) */
                String matched = findEntryCaseInsensitive(archiveEntries, srcFull);
                if (matched != null) {
                    String dstRel = dstBase.isEmpty() ? baseName(matched) : dstBase;
                    /* If destination ends with '/' or looks like a directory without extension while source has one, append basename */
                    if (op.destination.endsWith("/") || op.destination.endsWith("\\")) {
                        dstRel = joinRel(dstBase, baseName(matched));
                    }
                    dstRel = sanitizeDataDest(dstRel);
                    if (!dstRel.isEmpty()) {
                        resolved.put(dstRel.toLowerCase(Locale.ROOT), new String[]{ matched, dstRel });
                    }
                }
            } else {
                String srcPrefixLower = srcFull.isEmpty() ? "" : (srcFull.toLowerCase(Locale.ROOT) + "/");
                for (ArchiveExtractor.EntryInfo e : archiveEntries) {
                    if (e.isDir) continue;
                    String ep = normalizeSlash(e.path);
                    String epLower = ep.toLowerCase(Locale.ROOT);
                    /* Never install fomod/ metadata folder itself into Data/ */
                    if (epLower.equals("fomod") || epLower.startsWith("fomod/") || epLower.contains("/fomod/")) continue;
                    if (srcPrefixLower.isEmpty()) {
                        String dstRel = sanitizeDataDest(joinRel(dstBase, ep));
                        if (!dstRel.isEmpty()) {
                            resolved.put(dstRel.toLowerCase(Locale.ROOT), new String[]{ ep, dstRel });
                        }
                    } else if (epLower.startsWith(srcPrefixLower)) {
                        String sub = ep.substring(srcPrefixLower.length());
                        String dstRel = sanitizeDataDest(joinRel(dstBase, sub));
                        if (!dstRel.isEmpty()) {
                            resolved.put(dstRel.toLowerCase(Locale.ROOT), new String[]{ ep, dstRel });
                        }
                    }
                }
            }
        }

        /* Return dstRel -> archiveSrc (note: caller reverses or maps each dst to staging/dstRel) */
        LinkedHashMap<String, String> out = new LinkedHashMap<>();
        for (String[] pair : resolved.values()) {
            out.put(pair[1], pair[0]);
        }
        return out;
    }

    private static String findEntryCaseInsensitive(List<ArchiveExtractor.EntryInfo> entries, String target) {
        String tl = target.toLowerCase(Locale.ROOT);
        for (ArchiveExtractor.EntryInfo e : entries) {
            if (!e.isDir && normalizeSlash(e.path).toLowerCase(Locale.ROOT).equals(tl)) {
                return normalizeSlash(e.path);
            }
        }
        return null;
    }

    public static String normalizeSlash(String p) {
        if (p == null) return "";
        String s = p.replace('\\', '/').trim();
        while (s.startsWith("/")) s = s.substring(1);
        while (s.startsWith("./")) s = s.substring(2);
        while (s.endsWith("/")) s = s.substring(0, s.length() - 1);
        while (s.contains("//")) s = s.replace("//", "/");
        return s;
    }

    public static String sanitizeDataDest(String dst) {
        String s = normalizeSlash(dst);
        if (s.equalsIgnoreCase("Data")) return "";
        if (s.toLowerCase(Locale.ROOT).startsWith("data/")) {
            s = s.substring(5);
        }
        return s;
    }

    public static String joinRel(String a, String b) {
        String na = normalizeSlash(a);
        String nb = normalizeSlash(b);
        if (na.isEmpty()) return nb;
        if (nb.isEmpty()) return na;
        return na + "/" + nb;
    }

    private static String baseName(String p) {
        int idx = p.lastIndexOf('/');
        return idx >= 0 ? p.substring(idx + 1) : p;
    }

    private static String nonNull(String s) {
        return s != null ? s.trim() : "";
    }

    private static int compareVersions(String a, String b) {
        if (b == null || b.isEmpty()) return 1;
        String[] pa = a.split("\\.");
        String[] pb = b.split("\\.");
        int n = Math.max(pa.length, pb.length);
        for (int i = 0; i < n; i++) {
            int va = i < pa.length ? parseIntSafe(pa[i]) : 0;
            int vb = i < pb.length ? parseIntSafe(pb[i]) : 0;
            if (va != vb) return Integer.compare(va, vb);
        }
        return 0;
    }

    private static int parseIntSafe(String s) {
        try { return Integer.parseInt(s.replaceAll("[^0-9]", "")); } catch (Exception e) { return 0; }
    }
}
