package com.skyrecom.le;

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
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.TreeMap;
import java.util.zip.Inflater;

/**
 * Clean-room automatic SkyUI PlayStation button icon patcher (MIT License).
 *
 * Distributes ZERO SkyUI or Bethesda assets. At game launch:
 *  1. Detects whether SkyUI.esp is currently installed and active in SKYRECOM plugins.txt.
 *  2. If active, locates the user's own SkyUI.bsa (or stock loose Data/Interface/skyui/buttonart.swf),
 *     extracts interface\skyui\buttonart.swf in memory, and remaps SkyUI's built-in PS3 frames
 *     (302..312: Select, L3, R3, L1, R1, Cross, Circle, Square, Triangle, L2, R2) onto the standard
 *     PC Gamepad frames (271..281) inside the exported "ButtonArt" Sprite.
 *  3. Caches the patched uncompressed SWF under <GAME_ROOT>/SKYRECOM/Recomp/Cache/skyui_buttonart_ps.swf
 *     (never modifying Data/ or SkyUI.bsa). VFS redirects Data/Interface/skyui/buttonart.swf to it
 *     ONLY when PlayStation button icons are active.
 */
public final class SkyuiPsIconsPatcher {
    private static final String TAG = "SKYRECOM_ICONS";
    private static final String CACHE_REL = "SKYRECOM/Recomp/Cache/skyui_buttonart_ps.swf";
    private static final String STAMP_REL = "SKYRECOM/Recomp/Cache/skyui_buttonart_ps.stamp";

    private SkyuiPsIconsPatcher() {}

    /**
     * Checks whether SkyUI is active for this game root and prepares/invalidates the cached
     * PlayStation buttonart SWF automatically.
     *
     * @return true if SkyUI is active (so SetPlatform stays 1 on SkyUI menus), false for pure vanilla.
     */
    public static boolean prepareIfNeeded(String gameRoot) {
        if (gameRoot == null || gameRoot.isEmpty()) return false;
        File rootDir = new File(gameRoot);
        if (!rootDir.isDirectory()) return false;

        File cacheSwf = new File(rootDir, CACHE_REL);
        File stampFile = new File(rootDir, STAMP_REL);

        boolean skyUiActive = isSkyUiActive(rootDir);
        if (!skyUiActive) {
            if (cacheSwf.isFile()) cacheSwf.delete();
            if (stampFile.isFile()) stampFile.delete();
            return false;
        }

        File dataDir = findChildCaseInsensitive(rootDir, "Data");
        if (dataDir == null || !dataDir.isDirectory()) return true;

        /* Check loose Data/Interface/skyui/buttonart.swf first */
        File looseSwf = findPathCaseInsensitive(dataDir, "Interface", "skyui", "buttonart.swf");
        File skyUiBsa = findChildCaseInsensitive(dataDir, "SkyUI.bsa");

        File srcFile = (looseSwf != null && looseSwf.isFile()) ? looseSwf : skyUiBsa;
        if (srcFile == null || !srcFile.isFile()) {
            if (cacheSwf.isFile()) cacheSwf.delete();
            return true;
        }

        String wantStamp = srcFile.getAbsolutePath() + "|" + srcFile.length() + "|" + srcFile.lastModified() + "|v1";
        if (cacheSwf.isFile() && stampFile.isFile()) {
            String prev = readUtf8(stampFile);
            if (wantStamp.equals(prev)) {
                return true;
            }
        }

        try {
            byte[] srcSwf = (srcFile == looseSwf)
                ? readAllBytes(looseSwf)
                : extractFileFromBsa104(skyUiBsa, "interface\\skyui\\buttonart.swf");
            if (srcSwf == null || srcSwf.length < 32) {
                Log.w(TAG, "SkyUI buttonart.swf not found in " + srcFile.getName());
                if (cacheSwf.isFile()) cacheSwf.delete();
                return true;
            }

            /* If a loose user mod replaced buttonart.swf and does NOT have SkyUI's stock PS3 frames
             * (302..312), respect the user's custom mod by NOT installing a VFS override. */
            byte[] patched = remapSkyUiButtonArtToPs(srcSwf, srcFile == looseSwf);
            if (patched == null) {
                if (cacheSwf.isFile()) cacheSwf.delete();
                if (stampFile.isFile()) stampFile.delete();
                Log.i(TAG, "Custom or non-stock SkyUI buttonart.swf detected; preserving user file.");
                return true;
            }

            File parent = cacheSwf.getParentFile();
            if (parent != null && !parent.isDirectory()) parent.mkdirs();
            try (FileOutputStream fos = new FileOutputStream(cacheSwf)) {
                fos.write(patched);
            }
            try (FileOutputStream fos = new FileOutputStream(stampFile)) {
                fos.write(wantStamp.getBytes(StandardCharsets.UTF_8));
            }
            Log.i(TAG, "Generated PlayStation SkyUI buttonart cache (" + patched.length + " B) from " + srcFile.getName());
        } catch (Throwable t) {
            Log.w(TAG, "SkyUI PS buttonart patch skipped: " + t.getMessage());
            if (cacheSwf.isFile()) cacheSwf.delete();
        }
        return true;
    }

    /** Returns true if SkyUI.esp exists in Data/ AND is enabled in plugins.txt (or SkyUI.bsa + SkyUI.esp exist). */
    public static boolean isSkyUiActive(File rootDir) {
        File dataDir = findChildCaseInsensitive(rootDir, "Data");
        if (dataDir == null || !dataDir.isDirectory()) return false;
        File skyUiEsp = findChildCaseInsensitive(dataDir, "SkyUI.esp");
        if (skyUiEsp == null || !skyUiEsp.isFile()) return false;

        File pluginsTxt = new File(rootDir, "SKYRECOM/AppData/Local/Skyrim/plugins.txt");
        if (!pluginsTxt.isFile()) {
            /* If plugins.txt hasn't been created yet, check if SkyUI.bsa or loose skyui folder is present */
            File bsa = findChildCaseInsensitive(dataDir, "SkyUI.bsa");
            File loose = findPathCaseInsensitive(dataDir, "Interface", "skyui", "buttonart.swf");
            return (bsa != null && bsa.isFile()) || (loose != null && loose.isFile());
        }
        try (BufferedReader br = new BufferedReader(new InputStreamReader(new FileInputStream(pluginsTxt), StandardCharsets.UTF_8))) {
            String line;
            while ((line = br.readLine()) != null) {
                String t = line.trim();
                if (t.isEmpty() || t.startsWith("#")) continue;
                if (t.startsWith("*")) t = t.substring(1).trim();
                if (t.equalsIgnoreCase("SkyUI.esp")) return true;
            }
        } catch (Throwable ignored) {}
        return false;
    }

    /* =========================================================================
     * Clean-room Bethesda BSA v104 reader (extracts a single file by path)
     * ========================================================================= */
    private static byte[] extractFileFromBsa104(File bsaFile, String targetRelPath) throws Exception {
        String want = targetRelPath.replace('/', '\\').toLowerCase(Locale.ROOT);
        try (RandomAccessFile raf = new RandomAccessFile(bsaFile, "r")) {
            byte[] hdr = new byte[36];
            raf.readFully(hdr);
            if (hdr[0] != 'B' || hdr[1] != 'S' || hdr[2] != 'A' || hdr[3] != 0) return null;
            int version = u32le(hdr, 4);
            if (version != 104) return null;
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
                    String full = dirLow + "\\" + fn.toLowerCase(Locale.ROOT);
                    if (full.equals(want)) {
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
                        } else {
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
        }
        return null;
    }

    /* =========================================================================
     * Clean-room SWF ButtonArt Sprite Frame Remapper (frames 302..312 -> 271..281)
     * ========================================================================= */
    private static final class SwfTag {
        final int type;
        final byte[] data;
        SwfTag(int type, byte[] data) { this.type = type; this.data = data; }
    }

    private static byte[] remapSkyUiButtonArtToPs(byte[] swfBytes, boolean isLooseFile) throws Exception {
        if (swfBytes.length < 16) return null;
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
        for (SwfTag t : topTags) {
            if (t.type == 56 && t.data.length >= 2) { /* ExportAssets */
                int cnt = u16le(t.data, 0);
                int ep = 2;
                for (int i = 0; i < cnt && ep + 2 <= t.data.length; i++) {
                    int cid = u16le(t.data, ep); ep += 2;
                    int z = ep;
                    while (z < t.data.length && t.data[z] != 0) z++;
                    String nm = new String(t.data, ep, z - ep, StandardCharsets.ISO_8859_1);
                    ep = z + 1;
                    if ("ButtonArt".equals(nm)) {
                        btnSpriteId = cid;
                        break;
                    }
                }
            }
        }
        if (btnSpriteId < 0) return null;

        ByteArrayOutputStream outBody = new ByteArrayOutputStream(raw.length + 2048);
        outBody.write(raw, 8, hdrEnd - 8);

        boolean patchedSprite = false;
        for (SwfTag t : topTags) {
            if (t.type == 39 && t.data.length >= 4 && u16le(t.data, 0) == btnSpriteId) {
                int sid = u16le(t.data, 0);
                int frameCount = u16le(t.data, 2);
                if (frameCount < 312) return null;

                List<SwfTag> subTags = parseSwfTags(t.data, 4);
                @SuppressWarnings("unchecked")
                List<SwfTag>[] perFrame = new List[frameCount + 1];
                for (int f = 1; f <= frameCount; f++) perFrame[f] = new ArrayList<>();
                int cf = 1;
                boolean hasPs3Label = false;
                for (SwfTag st : subTags) {
                    if (st.type == 1) {
                        cf++;
                    } else if (st.type == 0) {
                        break;
                    } else if (cf >= 1 && cf <= frameCount) {
                        perFrame[cf].add(st);
                        if (st.type == 43 && cf == 302) {
                            String lbl = cstr(st.data);
                            if ("PS3".equalsIgnoreCase(lbl)) hasPs3Label = true;
                        }
                    }
                }
                if (!hasPs3Label) return null;

                /* Replay display list to capture normalized fresh PlaceObject2 state at every frame */
                @SuppressWarnings("unchecked")
                TreeMap<Integer, byte[]>[] snaps = new TreeMap[frameCount + 1];
                TreeMap<Integer, byte[]> disp = new TreeMap<>();
                for (int f = 1; f <= frameCount; f++) {
                    for (SwfTag st : perFrame[f]) {
                        if (st.type == 26 && st.data.length >= 3) { /* PlaceObject2 */
                            int flags = st.data[0] & 0xFF;
                            int depth = u16le(st.data, 1);
                            boolean hasMove = (flags & 1) != 0;
                            boolean hasChar = (flags & 2) != 0;
                            if (!(hasMove && !hasChar)) {
                                byte[] norm = st.data.clone();
                                norm[0] = (byte) (flags & ~1); /* fresh place without Move bit */
                                disp.put(depth, norm);
                            }
                        } else if (st.type == 28 && st.data.length >= 2) { /* RemoveObject2 */
                            int depth = u16le(st.data, 0);
                            disp.remove(depth);
                        }
                    }
                    snaps[f] = new TreeMap<>(disp);
                }

                /* Validate PS3 frames 302..312 are populated */
                for (int f = 302; f <= 312; f++) {
                    if (snaps[f] == null || snaps[f].size() < 2) return null;
                }
                /* If loose file already replaced Xbox frames 276..279 with PS3 shapes (e.g. user PS4 mod), skip */
                if (isLooseFile && sameCharIds(snaps[276], snaps[307])) {
                    return null;
                }

                ByteArrayOutputStream subOut = new ByteArrayOutputStream(t.data.length + 1024);
                writeU16le(subOut, sid);
                writeU16le(subOut, frameCount);
                for (int f = 1; f <= frameCount; f++) {
                    if (f >= 271 && f <= 281) {
                        TreeMap<Integer, byte[]> prevSnap = (f == 271) ? snaps[270] : snaps[(f - 1) + 31];
                        TreeMap<Integer, byte[]> curSnap = snaps[f + 31];
                        for (SwfTag st : perFrame[f]) {
                            if (st.type != 26 && st.type != 28) writeSwfTag(subOut, st.type, st.data);
                        }
                        for (Integer d : prevSnap.keySet()) {
                            writeSwfTag(subOut, 28, new byte[] { (byte) (d & 0xFF), (byte) ((d >> 8) & 0xFF) });
                        }
                        for (Map.Entry<Integer, byte[]> e : curSnap.entrySet()) {
                            writeSwfTag(subOut, 26, e.getValue());
                        }
                        writeSwfTag(subOut, 1, new byte[0]);
                    } else if (f == 282) {
                        TreeMap<Integer, byte[]> prevSnap = snaps[312];
                        TreeMap<Integer, byte[]> curSnap = snaps[282];
                        for (SwfTag st : perFrame[f]) {
                            if (st.type != 26 && st.type != 28) writeSwfTag(subOut, st.type, st.data);
                        }
                        for (Integer d : prevSnap.keySet()) {
                            writeSwfTag(subOut, 28, new byte[] { (byte) (d & 0xFF), (byte) ((d >> 8) & 0xFF) });
                        }
                        for (Map.Entry<Integer, byte[]> e : curSnap.entrySet()) {
                            writeSwfTag(subOut, 26, e.getValue());
                        }
                        writeSwfTag(subOut, 1, new byte[0]);
                    } else {
                        for (SwfTag st : perFrame[f]) {
                            writeSwfTag(subOut, st.type, st.data);
                        }
                        writeSwfTag(subOut, 1, new byte[0]);
                    }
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
        byte[] finalSwf = new byte[8 + bodyBytes.length];
        finalSwf[0] = 'F'; finalSwf[1] = 'W'; finalSwf[2] = 'S'; finalSwf[3] = raw[3];
        writeU32le(finalSwf, 4, finalSwf.length);
        System.arraycopy(bodyBytes, 0, finalSwf, 8, bodyBytes.length);
        return finalSwf;
    }

    private static boolean sameCharIds(TreeMap<Integer, byte[]> a, TreeMap<Integer, byte[]> b) {
        if (a == null || b == null || a.size() != b.size()) return false;
        for (Map.Entry<Integer, byte[]> e : a.entrySet()) {
            byte[] ob = b.get(e.getKey());
            if (ob == null || e.getValue().length < 5 || ob.length < 5) return false;
            if (u16le(e.getValue(), 3) != u16le(ob, 3)) return false;
        }
        return true;
    }

    private static List<SwfTag> parseSwfTags(byte[] buf, int start) {
        List<SwfTag> tags = new ArrayList<>();
        int pos = start;
        while (pos + 2 <= buf.length) {
            int hdr = u16le(buf, pos); pos += 2;
            int type = hdr >> 6;
            int len = hdr & 0x3F;
            if (len == 0x3F) {
                if (pos + 4 > buf.length) break;
                len = u32le(buf, pos); pos += 4;
            }
            if (len < 0 || pos + len > buf.length) break;
            byte[] td = Arrays.copyOfRange(buf, pos, pos + len);
            pos += len;
            tags.add(new SwfTag(type, td));
            if (type == 0) break;
        }
        return tags;
    }

    private static void writeSwfTag(ByteArrayOutputStream out, int type, byte[] data) {
        int len = data.length;
        if (len < 0x3F) {
            writeU16le(out, (type << 6) | len);
        } else {
            writeU16le(out, (type << 6) | 0x3F);
            writeU32le(out, len);
        }
        if (len > 0) out.write(data, 0, len);
    }

    private static byte[] inflateZlib(byte[] comp, int expectedLen) throws Exception {
        Inflater inf = new Inflater();
        try {
            inf.setInput(comp);
            ByteArrayOutputStream baos = new ByteArrayOutputStream(Math.max(expectedLen, 1024));
            byte[] tmp = new byte[8192];
            while (!inf.finished()) {
                int n = inf.inflate(tmp);
                if (n == 0) {
                    if (inf.needsInput() || inf.needsDictionary()) break;
                } else {
                    baos.write(tmp, 0, n);
                }
            }
            return baos.toByteArray();
        } finally {
            inf.end();
        }
    }

    private static String cstr(byte[] data) {
        int z = 0;
        while (z < data.length && data[z] != 0) z++;
        return new String(data, 0, z, StandardCharsets.ISO_8859_1);
    }

    private static int u16le(byte[] b, int o) {
        return (b[o] & 0xFF) | ((b[o + 1] & 0xFF) << 8);
    }

    private static int u32le(byte[] b, int o) {
        return (b[o] & 0xFF)
            | ((b[o + 1] & 0xFF) << 8)
            | ((b[o + 2] & 0xFF) << 16)
            | ((b[o + 3] & 0xFF) << 24);
    }

    private static void writeU16le(ByteArrayOutputStream out, int v) {
        out.write(v & 0xFF);
        out.write((v >> 8) & 0xFF);
    }

    private static void writeU32le(ByteArrayOutputStream out, int v) {
        out.write(v & 0xFF);
        out.write((v >> 8) & 0xFF);
        out.write((v >> 16) & 0xFF);
        out.write((v >> 24) & 0xFF);
    }

    private static void writeU32le(byte[] b, int o, int v) {
        b[o]     = (byte) (v & 0xFF);
        b[o + 1] = (byte) ((v >> 8) & 0xFF);
        b[o + 2] = (byte) ((v >> 16) & 0xFF);
        b[o + 3] = (byte) ((v >> 24) & 0xFF);
    }

    private static File findChildCaseInsensitive(File dir, String name) {
        if (dir == null || !dir.isDirectory()) return null;
        File direct = new File(dir, name);
        if (direct.exists()) return direct;
        File[] list = dir.listFiles();
        if (list == null) return null;
        for (File f : list) {
            if (f.getName().equalsIgnoreCase(name)) return f;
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
        byte[] buf = new byte[(int) f.length()];
        try (FileInputStream fis = new FileInputStream(f)) {
            int off = 0;
            while (off < buf.length) {
                int r = fis.read(buf, off, buf.length - off);
                if (r < 0) break;
                off += r;
            }
        }
        return buf;
    }

    private static String readUtf8(File f) {
        try {
            return new String(readAllBytes(f), StandardCharsets.UTF_8);
        } catch (Throwable t) {
            return "";
        }
    }
}
