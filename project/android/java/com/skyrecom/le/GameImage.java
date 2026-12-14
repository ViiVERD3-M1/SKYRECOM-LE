package com.skyrecom.le;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;

final class GameImage {
    private static final String REQUIRED_SHA256 =
            "d97eb0cc0ceef0923d2234d42b382c0d033853356528b271bc043542b1f5e605";
    private static final long REQUIRED_SIZE = 17462064L;

    private static boolean matchesRequiredHash(File f) throws IOException, NoSuchAlgorithmException {
        if (f == null || !f.isFile() || f.length() != REQUIRED_SIZE) return false;
        try (FileInputStream input = new FileInputStream(f)) {
            MessageDigest hash = MessageDigest.getInstance("SHA-256");
            byte[] buffer = new byte[65536];
            int count;
            while ((count = input.read(buffer)) != -1) hash.update(buffer, 0, count);
            byte[] digest = hash.digest();
            for (int i = 0; i < digest.length; ++i) {
                int expected = Integer.parseInt(REQUIRED_SHA256.substring(2 * i, 2 * i + 2), 16);
                if ((digest[i] & 255) != expected) return false;
            }
            return true;
        }
    }

    private static boolean hasPeBindSection(File f) {
        if (f == null || !f.isFile() || f.length() < 0x100) return false;
        try (FileInputStream in = new FileInputStream(f)) {
            byte[] hdr = new byte[0x1000];
            int nr = in.read(hdr);
            if (nr < 0x100 || hdr[0] != 'M' || hdr[1] != 'Z') return false;
            int lf = (hdr[0x3C] & 0xFF) | ((hdr[0x3D] & 0xFF) << 8)
                   | ((hdr[0x3E] & 0xFF) << 16) | ((hdr[0x3F] & 0xFF) << 24);
            if (lf < 0 || lf + 24 > nr) return false;
            if (hdr[lf] != 'P' || hdr[lf + 1] != 'E' || hdr[lf + 2] != 0 || hdr[lf + 3] != 0) return false;
            int nsec  = (hdr[lf + 6] & 0xFF) | ((hdr[lf + 7] & 0xFF) << 8);
            int optsz = (hdr[lf + 20] & 0xFF) | ((hdr[lf + 21] & 0xFF) << 8);
            int soff  = lf + 24 + optsz;
            for (int i = 0; i < nsec && soff + (i + 1) * 40 <= nr; ++i) {
                int o = soff + i * 40;
                if (hdr[o] == '.' && hdr[o + 1] == 'b' && hdr[o + 2] == 'i'
                        && hdr[o + 3] == 'n' && hdr[o + 4] == 'd') {
                    return true;
                }
            }
        } catch (IOException ignored) {}
        return false;
    }

    /**
     * Locates the unpacked Skyrim LE 1.9.32.0 executable in {@code root} regardless of filename.
     * Fast path checks canonical names first, then inspects every *.exe in {@code root} by size + SHA-256.
     */
    static File findValidExecutable(String root) throws IOException, NoSuchAlgorithmException {
        if (root == null || root.isEmpty()) return null;
        File dir = new File(root);
        if (!dir.isDirectory()) return null;

        File unpacked = new File(dir, "TESV.exe.unpacked.exe");
        if (matchesRequiredHash(unpacked)) return unpacked;
        File plainExe = new File(dir, "TESV.exe");
        if (matchesRequiredHash(plainExe)) return plainExe;

        File[] files = dir.listFiles();
        if (files != null) {
            for (File f : files) {
                if (!f.isFile()) continue;
                String name = f.getName();
                if (name.length() < 4 || !name.regionMatches(true, name.length() - 4, ".exe", 0, 4)) continue;
                if (matchesRequiredHash(f)) return f;
            }
        }
        return null;
    }

    static String validationError(String root) {
        try {
            if (findValidExecutable(root) != null) return "";

            File dir = (root != null && !root.isEmpty()) ? new File(root) : null;
            boolean anyExe = false;
            boolean anyPacked = false;
            File[] files = (dir != null && dir.isDirectory()) ? dir.listFiles() : null;
            if (files != null) {
                for (File f : files) {
                    if (!f.isFile()) continue;
                    String name = f.getName();
                    if (name.length() < 4 || !name.regionMatches(true, name.length() - 4, ".exe", 0, 4)) continue;
                    anyExe = true;
                    if (hasPeBindSection(f)) anyPacked = true;
                }
            }
            if (anyPacked) {
                return "Executável encontrado está empacotado (Steamstub .bind); forneça a imagem desempacotada 1.9.32.0.";
            }
            if (anyExe) {
                return "Nenhum executável .exe na pasta corresponde à imagem desempacotada 1.9.32.0 usada nesta recompilação (SHA-256).";
            }
            return "Executável do Skyrim LE 1.9.32.0 desempacotado ausente na pasta selecionada.";
        } catch (IOException | NoSuchAlgorithmException err) {
            return "Falha ao verificar executável do jogo: " + err.getMessage();
        }
    }

    private GameImage() {}
}
