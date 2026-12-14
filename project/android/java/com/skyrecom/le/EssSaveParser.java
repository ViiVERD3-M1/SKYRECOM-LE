package com.skyrecom.le;

import android.graphics.Bitmap;

import java.io.File;
import java.io.FileInputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Date;
import java.util.List;
import java.util.Locale;

public final class EssSaveParser {
    private static final byte[] MAGIC = "TESV_SAVEGAME".getBytes(StandardCharsets.US_ASCII);
    private static final int HEADER_PROBE_BYTES = 8192;
    private static final int MAX_SHOT_DIM = 2048;
    private static final int MAX_SHOT_BYTES = 4 * 1024 * 1024;

    public static final class SaveEntry {
        public final File file;
        public final String fileName;
        public final String baseName;
        public final String saveType;
        public final String playerName;
        public final int playerLevel;
        public final String playerLocation;
        public final String gameDate;
        public final String formattedDate;
        public final long lastModified;
        public final int saveNumber;
        public final Bitmap thumbnail;

        SaveEntry(File file, String fileName, String baseName, String saveType,
                  String playerName, int playerLevel, String playerLocation,
                  String gameDate, String formattedDate, long lastModified,
                  int saveNumber, Bitmap thumbnail) {
            this.file = file;
            this.fileName = fileName;
            this.baseName = baseName;
            this.saveType = saveType;
            this.playerName = playerName;
            this.playerLevel = playerLevel;
            this.playerLocation = playerLocation;
            this.gameDate = gameDate;
            this.formattedDate = formattedDate;
            this.lastModified = lastModified;
            this.saveNumber = saveNumber;
            this.thumbnail = thumbnail;
        }
    }

    private EssSaveParser() {}

    public static File getSavesDir(String gameRoot) {
        if (gameRoot == null || gameRoot.trim().isEmpty()) return null;
        return new File(gameRoot.trim(), "SKYRECOM/Documents/Skyrim/Saves");
    }

    public static int countSaves(String gameRoot) {
        File dir = getSavesDir(gameRoot);
        if (dir == null || !dir.isDirectory()) return 0;
        File[] files = dir.listFiles((d, name) -> name.toLowerCase(Locale.US).endsWith(".ess"));
        return files == null ? 0 : files.length;
    }

    public static SaveEntry parseFile(File f) {
        if (f == null || !f.isFile() || f.length() < 32) return null;
        SimpleDateFormat sdf = new SimpleDateFormat("dd/MM/yyyy HH:mm", Locale.getDefault());
        return parseSingleSave(f, sdf);
    }

    /**
     * Reads the plugin dependency table embedded inside a Skyrim LE .ess save file
     * (offset 17 + headerSize + 3*shotW*shotH -> formVersion, pluginInfoSize, pluginCount, wstring[]).
     */
    public static List<String> readSavePlugins(File f) {
        List<String> out = new ArrayList<>();
        if (f == null || !f.isFile() || f.length() < 64) return out;
        try (java.io.RandomAccessFile raf = new java.io.RandomAccessFile(f, "r")) {
            long fileLen = raf.length();
            int probeLen = (int) Math.min(fileLen, HEADER_PROBE_BYTES);
            byte[] hdr = new byte[probeLen];
            raf.readFully(hdr);
            for (int i = 0; i < MAGIC.length; i++) {
                if (hdr[i] != MAGIC[i]) return out;
            }
            ByteBuffer bb = ByteBuffer.wrap(hdr).order(ByteOrder.LITTLE_ENDIAN);
            bb.position(MAGIC.length);
            int headerSize = bb.getInt();
            int hdrStart = MAGIC.length + 4;
            if (headerSize < 32 || hdrStart + headerSize > probeLen) return out;
            /* version(4) + saveNumber(4) + 4 wstrings + 18 bytes -> shotW(4) + shotH(4) at end of header */
            bb.position(hdrStart + 8);
            readWString(bb); /* playerName */
            if (bb.remaining() < 4) return out;
            bb.getInt();     /* playerLevel */
            readWString(bb); /* playerLocation */
            readWString(bb); /* gameDate */
            readWString(bb); /* race */
            if (bb.remaining() < 26) return out;
            bb.position(bb.position() + 18);
            int shotW = bb.getInt();
            int shotH = bb.getInt();
            if (shotW < 0 || shotW > MAX_SHOT_DIM || shotH < 0 || shotH > MAX_SHOT_DIM) return out;

            long pluginOff = (long) hdrStart + (long) headerSize + 3L * (long) shotW * (long) shotH;
            if (pluginOff + 6 > fileLen) return out;
            raf.seek(pluginOff);
            raf.readUnsignedByte(); /* formVersion */
            int pluginInfoSz = Integer.reverseBytes(raf.readInt());
            if (pluginInfoSz <= 0 || pluginInfoSz > 1024 * 1024 || pluginOff + 5L + pluginInfoSz > fileLen) return out;
            byte[] pbuf = new byte[pluginInfoSz];
            raf.readFully(pbuf);
            ByteBuffer pb = ByteBuffer.wrap(pbuf).order(ByteOrder.LITTLE_ENDIAN);
            if (pb.remaining() < 1) return out;
            int cnt = pb.get() & 0xFF;
            for (int i = 0; i < cnt && pb.remaining() >= 2; i++) {
                String nm = readWString(pb);
                if (!nm.isEmpty()) out.add(nm);
            }
        } catch (Throwable ignored) {}
        return out;
    }

    /**
     * Compares a save's required plugins against active plugins in SKYRECOM/AppData/Local/Skyrim/plugins.txt
     * and files actually present in <gameRoot>/Data/. Returns the list of missing/disabled plugin names.
     */
    public static List<String> findMissingPlugins(File essFile, String gameRoot) {
        List<String> missing = new ArrayList<>();
        if (essFile == null || gameRoot == null || gameRoot.trim().isEmpty()) return missing;
        List<String> req = readSavePlugins(essFile);
        if (req.isEmpty()) return missing;

        java.util.HashSet<String> dataFiles = new java.util.HashSet<>();
        File dataDir = new File(gameRoot.trim(), "Data");
        File[] list = dataDir.isDirectory() ? dataDir.listFiles() : null;
        if (list != null) {
            for (File df : list) {
                if (df.isFile()) dataFiles.add(df.getName().toLowerCase(Locale.US));
            }
        }

        java.util.HashSet<String> active = new java.util.HashSet<>();
        active.add("skyrim.esm");
        if (dataFiles.contains("update.esm")) active.add("update.esm");
        File pluginsTxt = new File(gameRoot.trim(), "SKYRECOM/AppData/Local/Skyrim/plugins.txt");
        if (pluginsTxt.isFile()) {
            try (java.io.BufferedReader br = new java.io.BufferedReader(
                    new java.io.InputStreamReader(new FileInputStream(pluginsTxt), StandardCharsets.UTF_8))) {
                String line;
                while ((line = br.readLine()) != null) {
                    String s = line.trim();
                    if (s.isEmpty() || s.startsWith("#")) continue;
                    if (s.startsWith("*")) s = s.substring(1).trim();
                    if (!s.isEmpty()) active.add(s.toLowerCase(Locale.US));
                }
            } catch (Throwable ignored) {}
        }

        for (String p : req) {
            String lo = p.toLowerCase(Locale.US);
            if (!active.contains(lo) || !dataFiles.contains(lo)) {
                missing.add(p);
            }
        }
        return missing;
    }

    public static List<SaveEntry> scanSaves(String gameRoot) {
        List<SaveEntry> out = new ArrayList<>();
        File dir = getSavesDir(gameRoot);
        if (dir == null || !dir.isDirectory()) return out;

        File[] files = dir.listFiles((d, name) -> name.toLowerCase(Locale.US).endsWith(".ess"));
        if (files == null || files.length == 0) return out;

        SimpleDateFormat sdf = new SimpleDateFormat("dd/MM/yyyy HH:mm", Locale.getDefault());
        for (File f : files) {
            if (!f.isFile() || f.length() < 32) continue;
            SaveEntry entry = parseSingleSave(f, sdf);
            if (entry != null) out.add(entry);
        }

        Collections.sort(out, (a, b) -> {
            int cmp = Long.compare(b.lastModified, a.lastModified);
            if (cmp != 0) return cmp;
            return Integer.compare(b.saveNumber, a.saveNumber);
        });
        return out;
    }

    private static String classifySaveType(String fileName) {
        String lower = fileName.toLowerCase(Locale.US);
        if (lower.startsWith("quicksave")) return "Quicksave";
        if (lower.startsWith("autosave")) return "Autosave";
        return "Manual";
    }

    private static String readWString(ByteBuffer bb) {
        if (bb.remaining() < 2) return "";
        int len = bb.getShort() & 0xFFFF;
        if (len == 0 || len > bb.remaining() || len > 1024) return "";
        byte[] tmp = new byte[len];
        bb.get(tmp);
        return new String(tmp, StandardCharsets.UTF_8).trim();
    }

    private static SaveEntry parseSingleSave(File f, SimpleDateFormat sdf) {
        String name = f.getName();
        String base = name.length() > 4 ? name.substring(0, name.length() - 4) : name;
        String type = classifySaveType(name);
        long mtime = f.lastModified();
        String dateStr = sdf.format(new Date(mtime));

        try (FileInputStream fis = new FileInputStream(f)) {
            long fileLen = f.length();
            int probeLen = (int) Math.min(fileLen, HEADER_PROBE_BYTES);
            byte[] hdr = new byte[probeLen];
            int got = readFully(fis, hdr, 0, probeLen);
            if (got < 32) return null;

            for (int i = 0; i < MAGIC.length; i++) {
                if (hdr[i] != MAGIC[i]) return null;
            }

            ByteBuffer bb = ByteBuffer.wrap(hdr, 0, got).order(ByteOrder.LITTLE_ENDIAN);
            bb.position(MAGIC.length);
            /* uint32 headerSize, uint32 version, uint32 saveNumber */
            if (bb.remaining() < 12) return null;
            /* int headerSize = */ bb.getInt();
            /* int version = */ bb.getInt();
            int saveNumber = bb.getInt();

            String playerName = readWString(bb);
            if (playerName.isEmpty()) playerName = "Dragonborn";
            if (bb.remaining() < 4) return null;
            int playerLevel = bb.getInt();
            String playerLocation = readWString(bb);
            if (playerLocation.isEmpty()) playerLocation = "Skyrim";
            String gameDate = readWString(bb);
            /* String race = */ readWString(bb);

            /* playerSex(2) + curExp(4) + lvlUpExp(4) + filetime(8) + shotW(4) + shotH(4) = 26 bytes */
            if (bb.remaining() < 26) {
                return new SaveEntry(f, name, base, type, playerName, playerLevel,
                        playerLocation, gameDate, dateStr, mtime, saveNumber, null);
            }
            bb.position(bb.position() + 2 + 4 + 4 + 8);
            int shotW = bb.getInt();
            int shotH = bb.getInt();

            Bitmap bmp = null;
            if (shotW >= 1 && shotW <= MAX_SHOT_DIM && shotH >= 1 && shotH <= MAX_SHOT_DIM) {
                long rgbBytesLong = 3L * shotW * shotH;
                int shotOffset = bb.position();
                if (rgbBytesLong > 0 && rgbBytesLong <= MAX_SHOT_BYTES &&
                        (long) shotOffset + rgbBytesLong <= fileLen) {
                    int rgbBytes = (int) rgbBytesLong;
                    byte[] rgb = new byte[rgbBytes];
                    int inProbe = Math.min(rgbBytes, got - shotOffset);
                    if (inProbe > 0) {
                        System.arraycopy(hdr, shotOffset, rgb, 0, inProbe);
                    }
                    if (inProbe < rgbBytes) {
                        int rest = readFully(fis, rgb, inProbe, rgbBytes - inProbe);
                        if (inProbe + rest < rgbBytes) rgb = null;
                    }
                    if (rgb != null) {
                        bmp = rgb24ToBitmap(rgb, shotW, shotH);
                    }
                }
            }

            return new SaveEntry(f, name, base, type, playerName, playerLevel,
                    playerLocation, gameDate, dateStr, mtime, saveNumber, bmp);
        } catch (Throwable ignored) {
            return new SaveEntry(f, name, base, type, base, 1,
                    "Skyrim", "", dateStr, mtime, 0, null);
        }
    }

    private static int readFully(FileInputStream fis, byte[] dst, int off, int len) throws Exception {
        int total = 0;
        while (total < len) {
            int r = fis.read(dst, off + total, len - total);
            if (r <= 0) break;
            total += r;
        }
        return total;
    }

    private static Bitmap rgb24ToBitmap(byte[] rgb, int w, int h) {
        int count = w * h;
        int[] pixels = new int[count];
        int p = 0;
        for (int i = 0; i < count; i++) {
            int r = rgb[p++] & 0xFF;
            int g = rgb[p++] & 0xFF;
            int b = rgb[p++] & 0xFF;
            pixels[i] = 0xFF000000 | (r << 16) | (g << 8) | b;
        }
        return Bitmap.createBitmap(pixels, w, h, Bitmap.Config.ARGB_8888);
    }
}
