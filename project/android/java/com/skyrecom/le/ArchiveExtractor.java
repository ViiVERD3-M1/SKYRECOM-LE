package com.skyrecom.le;

import java.io.File;
import java.util.ArrayList;
import java.util.List;

/**
 * Clean-room JNI wrapper for libskyrecom_archive.so
 * (BSD-2-Clause libarchive + 0BSD liblzma + Zlib: supports .zip, .7z, .rar [RAR4/RAR5]).
 */
public final class ArchiveExtractor {
    private static volatile boolean sLoaded = false;
    private static volatile String sLoadError = null;

    static {
        try {
            System.loadLibrary("skyrecom_archive");
            sLoaded = true;
        } catch (Throwable t) {
            sLoaded = false;
            sLoadError = t.getMessage();
        }
    }

    public static boolean isAvailable() {
        return sLoaded;
    }

    public static String getLoadError() {
        return sLoadError != null ? sLoadError : "";
    }

    public interface ProgressCallback {
        void onProgress(int done, int total, String currentEntry);
    }

    public static final class EntryInfo {
        public final String path;
        public final long size;
        public final boolean isDir;

        public EntryInfo(String path, long size, boolean isDir) {
            this.path = path;
            this.size = size;
            this.isDir = isDir;
        }
    }

    public static native String[] nativeListEntries(String archivePath);
    public static native byte[] nativeReadEntryBytes(String archivePath, String entryPath, int maxBytes);
    public static native int nativeExtractMapped(String archivePath, String[] srcPaths, String[] dstPaths, ProgressCallback cb);

    public static List<EntryInfo> listEntries(File archiveFile) {
        List<EntryInfo> out = new ArrayList<>();
        if (!sLoaded || archiveFile == null || !archiveFile.isFile()) return out;
        String[] raw = nativeListEntries(archiveFile.getAbsolutePath());
        if (raw == null) return out;
        for (String line : raw) {
            if (line == null) continue;
            int p2 = line.lastIndexOf('|');
            if (p2 <= 0) continue;
            int p1 = line.lastIndexOf('|', p2 - 1);
            if (p1 <= 0) continue;
            String path = line.substring(0, p1);
            long sz = 0L;
            boolean isDir = false;
            try {
                sz = Long.parseLong(line.substring(p1 + 1, p2));
                isDir = Integer.parseInt(line.substring(p2 + 1)) != 0;
            } catch (Exception ignored) {}
            out.add(new EntryInfo(path, sz, isDir));
        }
        return out;
    }

    public static byte[] readEntryBytes(File archiveFile, String entryPath, int maxBytes) {
        if (!sLoaded || archiveFile == null || !archiveFile.isFile() || entryPath == null) return null;
        return nativeReadEntryBytes(archiveFile.getAbsolutePath(), entryPath, maxBytes);
    }

    public static int extractMapped(File archiveFile, List<String> srcPaths, List<String> dstPaths, ProgressCallback cb) {
        if (!sLoaded || archiveFile == null || !archiveFile.isFile()) return -1;
        if (srcPaths == null || dstPaths == null || srcPaths.size() != dstPaths.size()) return -2;
        if (srcPaths.isEmpty()) return 0;
        String[] sArr = srcPaths.toArray(new String[0]);
        String[] dArr = dstPaths.toArray(new String[0]);
        return nativeExtractMapped(archiveFile.getAbsolutePath(), sArr, dArr, cb);
    }
}
