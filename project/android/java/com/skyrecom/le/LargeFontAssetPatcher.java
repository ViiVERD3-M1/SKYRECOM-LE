package com.skyrecom.le;

import android.util.Log;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;
import java.util.zip.Deflater;
import java.util.zip.Inflater;

/**
 * Clean-room Dynamic Large Font (Mobile) SWF Scaler for SKYRECOM LE.
 *
 * Zero copyrighted font/SWF files are bundled in the APK. Instead, when the user enables
 * "Fonte Grande (Mobile)", this patcher reads the user's OWN installed Interface/fontconfig.txt
 * and Interface/fonts_*.swf (loose mod/PT-BR files first, then Skyrim - Interface.bsa),
 * scales ONLY the mapped UI/reading DefineFont2/DefineFont3 vector glyphs & metrics by 1.20x,
 * and writes cached copies under <GAME_ROOT>/SKYRECOM/Recomp/Cache/large_fonts/ (never mutating Data/).
 *
 * Compatible with ALL Skyrim languages (EN, ES, FR, DE, IT, PL, RU, JA, ZH) and community PT-BR packs.
 */
public final class LargeFontAssetPatcher {
    private static final String TAG = "SKYRECOM_LFONT";
    private static final float LVL1_SCALE_X = 1.32f;
    private static final float LVL1_SCALE_Y = 1.30f;
    private static final float LVL1_LEAD    = 0.45f;
    private static final float LVL2_SCALE_X = 1.52f;
    private static final float LVL2_SCALE_Y = 1.48f;
    private static final float LVL2_LEAD    = 0.30f;

    private static final Set<String> TARGET_SLOTS = new HashSet<>(Arrays.asList(
        "$startmenufont",
        "$dialoguefont",
        "$everywherefont",
        "$everywhereboldfont",
        "$everywheremediumfont",
        "$skyrimbooks",
        "$handwrittenfont",
        "$handwrittenbold"
    ));

    private LargeFontAssetPatcher() {}

    public static boolean prepareLargeFonts(String gameRoot) {
        return prepareLargeFonts(gameRoot, 1);
    }

    public static boolean prepareLargeFonts(String gameRoot, int level) {
        if (gameRoot == null || gameRoot.isEmpty() || level <= 0) return false;
        final boolean lvl2 = (level >= 2);
        final float scaleX = lvl2 ? LVL2_SCALE_X : LVL1_SCALE_X;
        final float scaleY = lvl2 ? LVL2_SCALE_Y : LVL1_SCALE_Y;
        final float leadScale = lvl2 ? LVL2_LEAD : LVL1_LEAD;
        final String stampVer = lvl2 ? "v2_lvl2_152x148" : "v2_lvl1_132x130";
        File rootDir = new File(gameRoot);
        if (!rootDir.isDirectory()) return false;

        File cacheDir = new File(rootDir, "SKYRECOM/Recomp/Cache/large_fonts");
        if (!cacheDir.isDirectory() && !cacheDir.mkdirs()) return false;

        byte[] fcBytes = loadInterfaceAsset(rootDir, "fontconfig.txt");
        Set<String> swfFiles = new LinkedHashSet<>();
        Set<String> targetFontNames = new HashSet<>();

        if (fcBytes != null && fcBytes.length > 0) {
            String fcText = new String(fcBytes, StandardCharsets.UTF_8);
            for (String rawLine : fcText.split("\\r?\\n")) {
                String line = rawLine.trim();
                if (line.isEmpty() || line.startsWith("//") || line.startsWith("#")) continue;
                String low = line.toLowerCase(Locale.US);
                if (low.startsWith("fontlib")) {
                    String q = extractFirstQuoted(line);
                    if (q != null) {
                        String norm = q.replace('\\', '/');
                        int sl = norm.lastIndexOf('/');
                        String base = (sl >= 0) ? norm.substring(sl + 1) : norm;
                        String bLow = base.toLowerCase(Locale.US);
                        if (bLow.startsWith("fonts_") && bLow.endsWith(".swf") && !bLow.equals("fonts_console.swf")) {
                            swfFiles.add(bLow);
                        }
                    }
                } else if (low.startsWith("map")) {
                    int eq = line.indexOf('=');
                    if (eq > 0) {
                        String slot = extractFirstQuoted(line.substring(0, eq));
                        String font = extractFirstQuoted(line.substring(eq + 1));
                        if (slot != null && font != null && TARGET_SLOTS.contains(slot.trim().toLowerCase(Locale.US))) {
                            targetFontNames.add(font.trim().toLowerCase(Locale.US));
                        }
                    }
                }
            }
        }
        if (swfFiles.isEmpty()) {
            swfFiles.add("fonts_en.swf");
        }
        if (targetFontNames.isEmpty()) {
            targetFontNames.add("futura condensedlight");
            targetFontNames.add("futura condensed");
            targetFontNames.add("skyrimbooks_gaelic");
            targetFontNames.add("skyrimbooks_handwritten_bold");
        }

        boolean anyOk = false;
        for (String swfName : swfFiles) {
            try {
                byte[] src = loadInterfaceAsset(rootDir, swfName);
                if (src == null || src.length < 32) continue;

                File outFile = new File(cacheDir, swfName);
                File stampFile = new File(cacheDir, swfName + ".stamp");
                String expectedStamp = stampVer + "|" + src.length + "|" + simpleHash(src) + "|" + targetFontNames.size();
                if (outFile.isFile() && outFile.length() >= 128 && expectedStamp.equals(readSmallText(stampFile))) {
                    anyOk = true;
                    continue;
                }

                byte[] scaled = scaleFontSwf(src, targetFontNames, scaleX, scaleY, leadScale);
                if (scaled != null && scaled.length >= 128) {
                    writeBytesAtomic(outFile, scaled);
                    writeBytesAtomic(stampFile, expectedStamp.getBytes(StandardCharsets.UTF_8));
                    Log.i(TAG, "Generated large font cache: " + swfName + " (" + src.length + " -> " + scaled.length + " B)");
                    anyOk = true;
                }
            } catch (Throwable t) {
                Log.w(TAG, "Failed scaling " + swfName + ": " + t.getMessage());
            }
        }
        return anyOk;
    }

    private static String extractFirstQuoted(String s) {
        int a = s.indexOf('"');
        if (a < 0) return null;
        int b = s.indexOf('"', a + 1);
        if (b <= a) return null;
        return s.substring(a + 1, b);
    }

    private static int simpleHash(byte[] data) {
        int h = 0x811c9dc5;
        int step = Math.max(1, data.length / 4096);
        for (int i = 0; i < data.length; i += step) {
            h ^= (data[i] & 0xFF);
            h *= 0x01000193;
        }
        return h;
    }

    private static String readSmallText(File f) {
        if (!f.isFile() || f.length() > 1024) return "";
        try (FileInputStream fis = new FileInputStream(f)) {
            byte[] buf = new byte[(int) f.length()];
            int n = fis.read(buf);
            return n > 0 ? new String(buf, 0, n, StandardCharsets.UTF_8).trim() : "";
        } catch (Throwable ignored) {
            return "";
        }
    }

    private static void writeBytesAtomic(File dst, byte[] data) throws Exception {
        File tmp = new File(dst.getParentFile(), dst.getName() + ".tmp");
        try (FileOutputStream fos = new FileOutputStream(tmp)) {
            fos.write(data);
        }
        if (dst.exists()) dst.delete();
        if (!tmp.renameTo(dst)) {
            try (FileOutputStream fos = new FileOutputStream(dst)) {
                fos.write(data);
            }
            tmp.delete();
        }
    }

    /* ==================== Asset Loader (Loose Data/Interface first, then BSA) ==================== */

    private static byte[] loadInterfaceAsset(File rootDir, String fileName) {
        File dataDir = new File(rootDir, "Data");
        File ifaceDir = findChildIgnoreCase(dataDir, "Interface");
        if (ifaceDir != null && ifaceDir.isDirectory()) {
            File loose = findChildIgnoreCase(ifaceDir, fileName);
            if (loose != null && loose.isFile() && loose.length() > 0 && loose.length() <= 16 * 1024 * 1024) {
                try (FileInputStream fis = new FileInputStream(loose)) {
                    byte[] buf = new byte[(int) loose.length()];
                    int off = 0;
                    while (off < buf.length) {
                        int r = fis.read(buf, off, buf.length - off);
                        if (r <= 0) break;
                        off += r;
                    }
                    if (off == buf.length) return buf;
                } catch (Throwable ignored) {}
            }
        }
        File bsa = findChildIgnoreCase(dataDir, "Skyrim - Interface.bsa");
        if (bsa != null && bsa.isFile()) {
            return extractFromBsa(bsa, "interface", fileName.toLowerCase(Locale.US));
        }
        return null;
    }

    private static File findChildIgnoreCase(File dir, String name) {
        if (dir == null || !dir.isDirectory()) return null;
        File exact = new File(dir, name);
        if (exact.exists()) return exact;
        File[] list = dir.listFiles();
        if (list == null) return null;
        for (File f : list) {
            if (f.getName().equalsIgnoreCase(name)) return f;
        }
        return null;
    }

    private static byte[] extractFromBsa(File bsaFile, String targetFolder, String targetFile) {
        try (RandomAccessFile raf = new RandomAccessFile(bsaFile, "r")) {
            byte[] hdr = new byte[36];
            raf.readFully(hdr);
            if (hdr[0] != 'B' || hdr[1] != 'S' || hdr[2] != 'A' || hdr[3] != 0) return null;
            int offset = rd32(hdr, 8);
            int archiveFlags = rd32(hdr, 12);
            int folderCount = rd32(hdr, 16);
            int totalFileNameLen = rd32(hdr, 28);
            boolean defaultCompressed = (archiveFlags & 0x04) != 0;
            boolean embedNames = (archiveFlags & 0x100) != 0;

            raf.seek(offset);
            int[] fCounts = new int[folderCount];
            for (int i = 0; i < folderCount; i++) {
                byte[] rec = new byte[16];
                raf.readFully(rec);
                fCounts[i] = rd32(rec, 8);
            }

            List<String> fNames = new ArrayList<>();
            List<Integer> eSizes = new ArrayList<>();
            List<Long> eOffsets = new ArrayList<>();
            for (int i = 0; i < folderCount; i++) {
                int slen = raf.readUnsignedByte();
                byte[] sb = new byte[slen];
                raf.readFully(sb);
                String folderName = new String(sb, 0, Math.max(0, slen - 1), StandardCharsets.ISO_8859_1)
                    .replace('\\', '/').toLowerCase(Locale.US);
                for (int j = 0; j < fCounts[i]; j++) {
                    byte[] fr = new byte[16];
                    raf.readFully(fr);
                    fNames.add(folderName);
                    eSizes.add(rd32(fr, 8));
                    eOffsets.add(rd32(fr, 12) & 0xFFFFFFFFL);
                }
            }

            byte[] nameBlock = new byte[totalFileNameLen];
            raf.readFully(nameBlock);
            int nPos = 0;
            for (int i = 0; i < fNames.size(); i++) {
                int end = nPos;
                while (end < nameBlock.length && nameBlock[end] != 0) end++;
                String fn = new String(nameBlock, nPos, end - nPos, StandardCharsets.ISO_8859_1).toLowerCase(Locale.US);
                nPos = end + 1;
                if (fNames.get(i).equals(targetFolder) && fn.equals(targetFile)) {
                    int rawFlagSize = eSizes.get(i);
                    boolean isComp = ((rawFlagSize & 0x40000000) != 0) ^ defaultCompressed;
                    int rawSize = rawFlagSize & 0x3FFFFFFF;
                    long dataOff = eOffsets.get(i);
                    raf.seek(dataOff);
                    if (embedNames) {
                        int nl = raf.readUnsignedByte();
                        raf.skipBytes(nl);
                        rawSize -= (1 + nl);
                    }
                    if (!isComp) {
                        byte[] out = new byte[rawSize];
                        raf.readFully(out);
                        return out;
                    } else {
                        byte[] ub = new byte[4];
                        raf.readFully(ub);
                        int origSize = rd32(ub, 0);
                        byte[] comp = new byte[rawSize - 4];
                        raf.readFully(comp);
                        Inflater inf = new Inflater();
                        inf.setInput(comp);
                        byte[] out = new byte[origSize];
                        int got = inf.inflate(out);
                        inf.end();
                        return (got == origSize) ? out : Arrays.copyOf(out, got);
                    }
                }
            }
        } catch (Throwable t) {
            Log.w(TAG, "BSA extract failed for " + targetFile + ": " + t.getMessage());
        }
        return null;
    }

    /* ==================== SWF DefineFont2/DefineFont3 Vector Scaler ==================== */

    private static byte[] scaleFontSwf(byte[] swf, Set<String> targetFontNames, float scaleX, float scaleY, float leadScale) throws Exception {
        if (swf.length < 16) return null;
        boolean compressed = (swf[0] == 'C' && swf[1] == 'W' && swf[2] == 'S');
        if (!compressed && !(swf[0] == 'F' && swf[1] == 'W' && swf[2] == 'S')) return null;
        int swfVer = swf[3] & 0xFF;
        int uncompLen = rd32(swf, 4);

        byte[] body;
        if (compressed) {
            Inflater inf = new Inflater();
            inf.setInput(swf, 8, swf.length - 8);
            ByteArrayOutputStream baos = new ByteArrayOutputStream(Math.max(uncompLen, 65536));
            byte[] tmp = new byte[16384];
            while (!inf.finished()) {
                int n = inf.inflate(tmp);
                if (n <= 0) break;
                baos.write(tmp, 0, n);
            }
            inf.end();
            body = baos.toByteArray();
        } else {
            body = Arrays.copyOfRange(swf, 8, swf.length);
        }

        int nbits = (body[0] & 0xFF) >> 3;
        int rectBytes = (5 + 4 * nbits + 7) / 8;
        int hdrLen = rectBytes + 4; /* RECT + FrameRate(2) + FrameCount(2) */
        if (hdrLen >= body.length) return null;

        ByteArrayOutputStream outBody = new ByteArrayOutputStream(body.length + 16384);
        outBody.write(body, 0, hdrLen);

        int pos = hdrLen;
        int patchedFonts = 0;
        while (pos + 2 <= body.length) {
            int th = rd16(body, pos);
            pos += 2;
            int code = th >>> 6;
            int len = th & 0x3F;
            if (len == 0x3F) {
                if (pos + 4 > body.length) break;
                len = rd32(body, pos);
                pos += 4;
            }
            if (pos + len > body.length) break;

            byte[] tagData = Arrays.copyOfRange(body, pos, pos + len);
            pos += len;

            if (code == 48 || code == 75) { /* DefineFont2 / DefineFont3 */
                byte[] scaledTag = tryScaleDefineFont23(tagData, targetFontNames, code == 75, scaleX, scaleY, leadScale);
                if (scaledTag != null) {
                    tagData = scaledTag;
                    patchedFonts++;
                }
            }
            writeSwfTag(outBody, code, tagData);
            if (code == 0) break;
        }

        if (patchedFonts == 0) return null;

        byte[] finalBody = outBody.toByteArray();
        ByteArrayOutputStream outSwf = new ByteArrayOutputStream(finalBody.length + 16);
        outSwf.write(compressed ? 'C' : 'F');
        outSwf.write('W');
        outSwf.write('S');
        outSwf.write(swfVer);
        wr32(outSwf, finalBody.length + 8);
        if (compressed) {
            Deflater def = new Deflater(Deflater.DEFAULT_COMPRESSION);
            def.setInput(finalBody);
            def.finish();
            byte[] tmp = new byte[16384];
            while (!def.finished()) {
                int n = def.deflate(tmp);
                if (n > 0) outSwf.write(tmp, 0, n);
            }
            def.end();
        } else {
            outSwf.write(finalBody);
        }
        return outSwf.toByteArray();
    }

    private static void writeSwfTag(ByteArrayOutputStream out, int code, byte[] data) {
        if (data.length < 0x3F && code != 75 && code != 48) {
            wr16(out, (code << 6) | data.length);
        } else {
            wr16(out, (code << 6) | 0x3F);
            wr32(out, data.length);
        }
        out.write(data, 0, data.length);
    }

    private static byte[] tryScaleDefineFont23(byte[] tag, Set<String> targetNames, boolean isFont3, float scaleX, float scaleY, float leadScale) {
        if (tag.length < 12) return null;
        int fontId = rd16(tag, 0);
        int flags = tag[2] & 0xFF;
        int langCode = tag[3] & 0xFF;
        int nameLen = tag[4] & 0xFF;
        if (5 + nameLen + 2 > tag.length) return null;

        /* Strip trailing NUL when matching font name */
        int realNameLen = nameLen;
        while (realNameLen > 0 && tag[5 + realNameLen - 1] == 0) realNameLen--;
        String fontName = new String(tag, 5, realNameLen, StandardCharsets.UTF_8).trim().toLowerCase(Locale.US);
        if (!targetNames.contains(fontName)) return null;

        boolean hasLayout  = (flags & 0x80) != 0;
        boolean wideOffs   = (flags & 0x08) != 0;
        boolean wideCodes  = (flags & 0x04) != 0;

        int p = 5 + nameLen;
        int numGlyphs = rd16(tag, p);
        p += 2;
        if (numGlyphs == 0) return null;

        int offsetTableBase = p;
        int[] oldOffsets = new int[numGlyphs];
        for (int i = 0; i < numGlyphs; i++) {
            if (wideOffs) {
                oldOffsets[i] = rd32(tag, p);
                p += 4;
            } else {
                oldOffsets[i] = rd16(tag, p);
                p += 2;
            }
        }
        int codeTableOff;
        if (wideOffs) {
            codeTableOff = rd32(tag, p);
            p += 4;
        } else {
            codeTableOff = rd16(tag, p);
            p += 2;
        }

        /* Scale each glyph SHAPE */
        byte[][] scaledShapes = new byte[numGlyphs][];
        int totalShapeBytes = 0;
        for (int i = 0; i < numGlyphs; i++) {
            int sStart = offsetTableBase + oldOffsets[i];
            int sEnd = (i + 1 < numGlyphs)
                ? (offsetTableBase + oldOffsets[i + 1])
                : (offsetTableBase + codeTableOff);
            if (sStart < p || sEnd < sStart || sEnd > tag.length) return null;
            byte[] scaled = scaleGlyphShape(tag, sStart, sEnd, scaleX, scaleY);
            if (scaled == null) return null;
            scaledShapes[i] = scaled;
            totalShapeBytes += scaled.length;
        }

        int codePos = offsetTableBase + codeTableOff;
        int codeTableBytes = numGlyphs * (wideCodes ? 2 : 1);
        if (codePos + codeTableBytes > tag.length) return null;

        /* Determine if output needs WideOffsets (UI32) */
        boolean outWideOffs = wideOffs;
        int offTableSize2 = (numGlyphs + 1) * 2;
        if (!outWideOffs && (offTableSize2 + totalShapeBytes) > 0xFFFF) {
            outWideOffs = true;
        }
        int outFlags = outWideOffs ? (flags | 0x08) : (flags & ~0x08);

        ByteArrayOutputStream out = new ByteArrayOutputStream(tag.length + 4096);
        wr16(out, fontId);
        out.write(outFlags);
        out.write(langCode);
        out.write(nameLen);
        out.write(tag, 5, nameLen);
        wr16(out, numGlyphs);

        int curOff = (numGlyphs + 1) * (outWideOffs ? 4 : 2);
        for (int i = 0; i < numGlyphs; i++) {
            if (outWideOffs) wr32(out, curOff); else wr16(out, curOff);
            curOff += scaledShapes[i].length;
        }
        if (outWideOffs) wr32(out, curOff); else wr16(out, curOff); /* CodeTableOffset */

        for (int i = 0; i < numGlyphs; i++) {
            out.write(scaledShapes[i], 0, scaledShapes[i].length);
        }
        /* Copy CodeTable verbatim */
        out.write(tag, codePos, codeTableBytes);
        int lp = codePos + codeTableBytes;

        if (hasLayout && lp + 6 <= tag.length) {
            int ascent  = rdS16(tag, lp);
            int descent = rdS16(tag, lp + 2);
            int leading = rdS16(tag, lp + 4);
            lp += 6;
            int emCap = isFont3 ? 20480 : 1024;
            int outAscent = Math.min(emCap, Math.round(ascent * 1.04f));
            int outDescent = descent;
            int outLeading = Math.round(leading * leadScale);
            wr16(out, clampS16(outAscent));
            wr16(out, clampS16(outDescent));
            wr16(out, clampS16(outLeading));

            /* FontAdvanceTable: SI16[numGlyphs] */
            for (int i = 0; i < numGlyphs && lp + 2 <= tag.length; i++) {
                int adv = rdS16(tag, lp);
                lp += 2;
                wr16(out, clampS16(Math.round(adv * scaleX)));
            }

            /* FontBoundsTable: RECT[numGlyphs] */
            for (int i = 0; i < numGlyphs && lp < tag.length; i++) {
                BitReader br = new BitReader(tag, lp);
                int rb = br.readUB(5);
                int xmin = br.readSB(rb);
                int xmax = br.readSB(rb);
                int ymin = br.readSB(rb);
                int ymax = br.readSB(rb);
                lp = br.alignBytePos();
                writeRect(out,
                    Math.round(xmin * scaleX), Math.round(xmax * scaleX),
                    Math.round(ymin * scaleY), Math.round(ymax * scaleY));
            }

            /* KerningCount + KERNINGRECORD[] */
            if (lp + 2 <= tag.length) {
                int kCount = rd16(tag, lp);
                lp += 2;
                wr16(out, kCount);
                for (int i = 0; i < kCount; i++) {
                    if (wideCodes) {
                        if (lp + 6 > tag.length) break;
                        out.write(tag, lp, 4);
                        int adj = rdS16(tag, lp + 4);
                        wr16(out, clampS16(Math.round(adj * scaleX)));
                        lp += 6;
                    } else {
                        if (lp + 4 > tag.length) break;
                        out.write(tag, lp, 2);
                        int adj = rdS16(tag, lp + 2);
                        wr16(out, clampS16(Math.round(adj * scaleX)));
                        lp += 4;
                    }
                }
            }
            /* Preserve any trailing bytes verbatim */
            if (lp < tag.length) {
                out.write(tag, lp, tag.length - lp);
            }
        }
        return out.toByteArray();
    }

    private static byte[] scaleGlyphShape(byte[] data, int start, int end, float scaleX, float scaleY) {
        if (start >= end) return new byte[0];
        BitReader br = new BitReader(data, start, end);
        BitWriter bw = new BitWriter();

        int numFillBits = br.readUB(4);
        int numLineBits = br.readUB(4);
        bw.writeUB(numFillBits, 4);
        bw.writeUB(numLineBits, 4);

        int ox = 0, oy = 0;
        int sx = 0, sy = 0;

        while (!br.eof()) {
            int typeFlag = br.readUB(1);
            if (typeFlag == 0) {
                int stateFlags = br.readUB(5);
                if (stateFlags == 0) {
                    /* EndShapeRecord */
                    bw.writeUB(0, 6);
                    break;
                }
                bw.writeUB(0, 1);
                bw.writeUB(stateFlags, 5);
                if ((stateFlags & 0x01) != 0) { /* StateMoveTo */
                    int moveBits = br.readUB(5);
                    ox = br.readSB(moveBits);
                    oy = br.readSB(moveBits);
                    sx = Math.round(ox * scaleX);
                    sy = Math.round(oy * scaleY);
                    int ob = Math.max(sbBits(sx), sbBits(sy));
                    bw.writeUB(ob, 5);
                    bw.writeSB(sx, ob);
                    bw.writeSB(sy, ob);
                }
                if ((stateFlags & 0x02) != 0 && numFillBits > 0) {
                    bw.writeUB(br.readUB(numFillBits), numFillBits);
                }
                if ((stateFlags & 0x04) != 0 && numFillBits > 0) {
                    bw.writeUB(br.readUB(numFillBits), numFillBits);
                }
                if ((stateFlags & 0x08) != 0 && numLineBits > 0) {
                    bw.writeUB(br.readUB(numLineBits), numLineBits);
                }
                /* DefineFont2/3 glyphs never use StateNewStyles (0x10) */
                if ((stateFlags & 0x10) != 0) return null;
            } else {
                int straight = br.readUB(1);
                int nbits = br.readUB(4) + 2;
                bw.writeUB(1, 1);
                bw.writeUB(straight, 1);
                if (straight == 1) {
                    int generalLine = br.readUB(1);
                    if (generalLine == 1) {
                        ox += br.readSB(nbits);
                        oy += br.readSB(nbits);
                        int nsx = Math.round(ox * scaleX);
                        int nsy = Math.round(oy * scaleY);
                        int sdx = nsx - sx;
                        int sdy = nsy - sy;
                        sx = nsx; sy = nsy;
                        int ob = Math.max(2, Math.max(sbBits(sdx), sbBits(sdy)));
                        if (ob > 17) ob = 17;
                        bw.writeUB(ob - 2, 4);
                        bw.writeUB(1, 1);
                        bw.writeSB(sdx, ob);
                        bw.writeSB(sdy, ob);
                    } else {
                        int vert = br.readUB(1);
                        int d = br.readSB(nbits);
                        int sd;
                        if (vert == 1) {
                            oy += d;
                            int nsy = Math.round(oy * scaleY);
                            sd = nsy - sy;
                            sy = nsy;
                        } else {
                            ox += d;
                            int nsx = Math.round(ox * scaleX);
                            sd = nsx - sx;
                            sx = nsx;
                        }
                        int ob = Math.max(2, sbBits(sd));
                        if (ob > 17) ob = 17;
                        bw.writeUB(ob - 2, 4);
                        bw.writeUB(0, 1);
                        bw.writeUB(vert, 1);
                        bw.writeSB(sd, ob);
                    }
                } else {
                    int cdx = br.readSB(nbits);
                    int cdy = br.readSB(nbits);
                    int adx = br.readSB(nbits);
                    int ady = br.readSB(nbits);
                    int cox = ox + cdx, coy = oy + cdy;
                    int csx = Math.round(cox * scaleX);
                    int csy = Math.round(coy * scaleY);
                    int scdx = csx - sx, scdy = csy - sy;
                    ox = cox + adx; oy = coy + ady;
                    int asx = Math.round(ox * scaleX);
                    int asy = Math.round(oy * scaleY);
                    int sadx = asx - csx, sady = asy - csy;
                    sx = asx; sy = asy;
                    int ob = Math.max(2, Math.max(Math.max(sbBits(scdx), sbBits(scdy)),
                                                  Math.max(sbBits(sadx), sbBits(sady))));
                    if (ob > 17) ob = 17;
                    bw.writeUB(ob - 2, 4);
                    bw.writeSB(scdx, ob);
                    bw.writeSB(scdy, ob);
                    bw.writeSB(sadx, ob);
                    bw.writeSB(sady, ob);
                }
            }
        }
        return bw.toByteArray();
    }

    private static void writeRect(ByteArrayOutputStream out, int xmin, int xmax, int ymin, int ymax) {
        int nb = Math.max(Math.max(sbBits(xmin), sbBits(xmax)), Math.max(sbBits(ymin), sbBits(ymax)));
        BitWriter bw = new BitWriter();
        bw.writeUB(nb, 5);
        bw.writeSB(xmin, nb);
        bw.writeSB(xmax, nb);
        bw.writeSB(ymin, nb);
        bw.writeSB(ymax, nb);
        byte[] b = bw.toByteArray();
        out.write(b, 0, b.length);
    }

    private static int sbBits(int v) {
        if (v == 0) return 1;
        int mag = (v < 0) ? (~v) : v;
        return 33 - Integer.numberOfLeadingZeros(mag);
    }

    private static int clampS16(int v) {
        return Math.max(-32768, Math.min(32767, v));
    }

    private static int rd16(byte[] b, int o) {
        return (b[o] & 0xFF) | ((b[o + 1] & 0xFF) << 8);
    }

    private static int rdS16(byte[] b, int o) {
        return (short) rd16(b, o);
    }

    private static int rd32(byte[] b, int o) {
        return (b[o] & 0xFF) | ((b[o + 1] & 0xFF) << 8)
            | ((b[o + 2] & 0xFF) << 16) | ((b[o + 3] & 0xFF) << 24);
    }

    private static void wr16(ByteArrayOutputStream out, int v) {
        out.write(v & 0xFF);
        out.write((v >>> 8) & 0xFF);
    }

    private static void wr32(ByteArrayOutputStream out, int v) {
        out.write(v & 0xFF);
        out.write((v >>> 8) & 0xFF);
        out.write((v >>> 16) & 0xFF);
        out.write((v >>> 24) & 0xFF);
    }

    private static final class BitReader {
        private final byte[] buf;
        private int bytePos;
        private final int endPos;
        private int bitBuf = 0;
        private int bitsLeft = 0;

        BitReader(byte[] buf, int start) {
            this(buf, start, buf.length);
        }

        BitReader(byte[] buf, int start, int end) {
            this.buf = buf;
            this.bytePos = start;
            this.endPos = end;
        }

        boolean eof() {
            return bytePos >= endPos && bitsLeft == 0;
        }

        int readUB(int n) {
            int res = 0;
            while (n > 0) {
                if (bitsLeft == 0) {
                    if (bytePos >= endPos) return res << n;
                    bitBuf = buf[bytePos++] & 0xFF;
                    bitsLeft = 8;
                }
                int take = Math.min(n, bitsLeft);
                res = (res << take) | ((bitBuf >>> (bitsLeft - take)) & ((1 << take) - 1));
                bitsLeft -= take;
                n -= take;
            }
            return res;
        }

        int readSB(int n) {
            if (n <= 0) return 0;
            int u = readUB(n);
            int signBit = 1 << (n - 1);
            if ((u & signBit) != 0) {
                u |= (-1 << n);
            }
            return u;
        }

        int alignBytePos() {
            bitsLeft = 0;
            return bytePos;
        }
    }

    private static final class BitWriter {
        private final ByteArrayOutputStream out = new ByteArrayOutputStream();
        private int curByte = 0;
        private int bitsFilled = 0;

        void writeUB(int val, int n) {
            for (int i = n - 1; i >= 0; i--) {
                curByte = (curByte << 1) | ((val >>> i) & 1);
                bitsFilled++;
                if (bitsFilled == 8) {
                    out.write(curByte);
                    curByte = 0;
                    bitsFilled = 0;
                }
            }
        }

        void writeSB(int val, int n) {
            if (n <= 0) return;
            writeUB(val, n);
        }

        byte[] toByteArray() {
            if (bitsFilled > 0) {
                out.write(curByte << (8 - bitsFilled));
                curByte = 0;
                bitsFilled = 0;
            }
            return out.toByteArray();
        }
    }
}
