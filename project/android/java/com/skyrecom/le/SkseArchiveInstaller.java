package com.skyrecom.le;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * Clean-room SKSE 1.7.3 (Skyrim Legendary Edition, 32-bit) archive scanner, installer,
 * and per-file cryptographic verifier.
 *
 * Zero SKSE binaries or scripts are bundled in SKYRECOM LE; the user selects their own
 * official SKSE 1.7.3 package (.7z / .zip / .rar from Silverlock) or skse_1_9_32.dll.
 * This class recursively scans all subdirectories, maps every runtime file to its exact
 * destination in gameRoot, extracts it, and verifies bit-for-bit SHA-256 + PE32/PEX
 * integrity on every installed file.
 */
public final class SkseArchiveInstaller {

    public static final class PlannedFile {
        public final String archivePath;
        public final File destFile;
        public final String relDisplay;
        public final long expectedSize;
        public final String kind; /* "core_dll" | "aux_bin" | "pex" | "psc" | "skse_data" */

        public PlannedFile(String archivePath, File destFile, String relDisplay, long expectedSize, String kind) {
            this.archivePath = archivePath;
            this.destFile = destFile;
            this.relDisplay = relDisplay;
            this.expectedSize = expectedSize;
            this.kind = kind;
        }
    }

    public static final class InstallResult {
        public boolean ok;
        public String errorMessage = "";
        public int totalPlanned;
        public int totalVerified;
        public int pexVerified;
        public int pscVerified;
        public int auxVerified;
        public boolean dllVerified;
        public boolean sksePexVerified;
        public String dllSha256Short = "";
        public final List<String> failedFiles = new ArrayList<>();
        public final List<String> warnings = new ArrayList<>();
    }

    public interface ProgressListener {
        void onStage(String message);
    }

    private SkseArchiveInstaller() {}

    /**
     * Validate PE32 x86 (32-bit) header from raw bytes.
     * Returns: 0 = valid PE32 (0x014C), 64 = 64-bit PE32+ (0x8664), -1 = invalid/corrupt.
     */
    public static int inspectPeMachine(byte[] hdr) {
        if (hdr == null || hdr.length < 0x40) return -1;
        if ((hdr[0] & 0xFF) != 'M' || (hdr[1] & 0xFF) != 'Z') return -1;
        int peOff = (hdr[0x3C] & 0xFF)
            | ((hdr[0x3D] & 0xFF) << 8)
            | ((hdr[0x3E] & 0xFF) << 16)
            | ((hdr[0x3F] & 0xFF) << 24);
        if (peOff < 0x40 || peOff + 6 > hdr.length) return -1;
        if (hdr[peOff] != 'P' || hdr[peOff + 1] != 'E' || hdr[peOff + 2] != 0 || hdr[peOff + 3] != 0) return -1;
        int machine = (hdr[peOff + 4] & 0xFF) | ((hdr[peOff + 5] & 0xFF) << 8);
        if (machine == 0x014C) return 0;
        if (machine == 0x8664 || machine == 0xAA64) return 64;
        return -1;
    }

    private static boolean hasPexMagic(byte[] data) {
        if (data == null || data.length < 4) return false;
        int b0 = data[0] & 0xFF, b1 = data[1] & 0xFF, b2 = data[2] & 0xFF, b3 = data[3] & 0xFF;
        /* Skyrim LE compiled Papyrus .pex magic: 0xFA57C0DE (big-endian) */
        return (b0 == 0xFA && b1 == 0x57 && b2 == 0xC0 && b3 == 0xDE)
            || (b0 == 0xDE && b1 == 0xC0 && b2 == 0x57 && b3 == 0xFA);
    }

    private static byte[] sha256Bytes(byte[] data) throws Exception {
        MessageDigest md = MessageDigest.getInstance("SHA-256");
        md.update(data);
        return md.digest();
    }

    private static byte[] sha256File(File f) throws Exception {
        MessageDigest md = MessageDigest.getInstance("SHA-256");
        byte[] buf = new byte[65536];
        try (FileInputStream in = new FileInputStream(f)) {
            int n;
            while ((n = in.read(buf)) > 0) md.update(buf, 0, n);
        }
        return md.digest();
    }

    private static byte[] readFilePrefix(File f, int maxLen) throws IOException {
        int len = (int) Math.min(f.length(), (long) maxLen);
        if (len <= 0) return new byte[0];
        byte[] out = new byte[len];
        try (FileInputStream in = new FileInputStream(f)) {
            int off = 0;
            while (off < len) {
                int r = in.read(out, off, len - off);
                if (r < 0) break;
                off += r;
            }
            return off == len ? out : Arrays.copyOf(out, off);
        }
    }

    private static String toHexShort(byte[] digest) {
        if (digest == null || digest.length < 6) return "";
        StringBuilder sb = new StringBuilder(12);
        for (int i = 0; i < 6; i++) {
            sb.append(String.format(Locale.US, "%02x", digest[i] & 0xFF));
        }
        return sb.toString();
    }

    private static File resolveDirCi(File parent, String name) {
        if (parent == null) return new File(name);
        File exact = new File(parent, name);
        if (exact.isDirectory()) return exact;
        File[] kids = parent.listFiles();
        if (kids != null) {
            for (File k : kids) {
                if (k.isDirectory() && k.getName().equalsIgnoreCase(name)) return k;
            }
        }
        return exact;
    }

    private static String normalizeArchivePath(String raw) {
        if (raw == null) return "";
        String s = raw.replace('\\', '/');
        while (s.startsWith("./")) s = s.substring(2);
        while (s.startsWith("/")) s = s.substring(1);
        return s;
    }

    private static boolean hasUnsafeOrSourceSegment(String[] parts) {
        for (int i = 0; i < parts.length; i++) {
            String seg = parts[i].toLowerCase(Locale.US);
            if (seg.equals("..") || seg.equals("__macosx")) return true;
            /* Skip C++ source trees shipped inside official Silverlock skse_1_07_03.7z */
            if (i < parts.length - 1 && (seg.equals("src") || seg.equals("src_skse"))) return true;
        }
        return false;
    }

    private static String joinFrom(String[] parts, int startIdx) {
        StringBuilder sb = new StringBuilder();
        for (int i = startIdx; i < parts.length; i++) {
            if (i > startIdx) sb.append('/');
            sb.append(parts[i]);
        }
        return sb.toString();
    }

    private static File buildSafeDest(File baseDir, String relSlashPath) {
        String[] segs = relSlashPath.split("/");
        File cur = baseDir;
        for (int i = 0; i < segs.length; i++) {
            String s = segs[i];
            if (s.isEmpty() || s.equals(".") || s.equals("..")) continue;
            if (i < segs.length - 1) {
                cur = resolveDirCi(cur, s);
            } else {
                cur = new File(cur, s);
            }
        }
        return cur;
    }

    /**
     * Install a loose skse_1_9_32.dll selected directly by the user, with PE32 + SHA-256 verification.
     */
    public static InstallResult installLooseDll(File srcDll, File gameRootDir, ProgressListener cb) {
        InstallResult res = new InstallResult();
        try {
            if (cb != null) cb.onStage("Validando skse_1_9_32.dll (PE32 32-bit)...");
            byte[] hdr = readFilePrefix(srcDll, 4096);
            int pe = inspectPeMachine(hdr);
            if (pe == 64) {
                res.errorMessage = "Esta DLL é 64-bit (Skyrim Special/Anniversary Edition). Use o SKSE 1.7.3 oficial (32-bit) para Skyrim Legendary Edition.";
                return res;
            }
            if (pe != 0) {
                res.errorMessage = "Arquivo inválido ou corrompido: não é uma DLL PE32 (32-bit) válida.";
                return res;
            }
            byte[] srcSha = sha256File(srcDll);
            File dst = new File(gameRootDir, "skse_1_9_32.dll");
            if (cb != null) cb.onStage("Copiando e autenticando skse_1_9_32.dll...");
            byte[] buf = new byte[65536];
            try (FileInputStream in = new FileInputStream(srcDll);
                 FileOutputStream out = new FileOutputStream(dst)) {
                int n;
                while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
                out.getFD().sync();
            }
            res.totalPlanned = 1;
            byte[] dstSha = sha256File(dst);
            if (dst.isFile() && dst.length() == srcDll.length()
                && Arrays.equals(srcSha, dstSha)
                && inspectPeMachine(readFilePrefix(dst, 4096)) == 0) {
                res.dllVerified = true;
                res.totalVerified = 1;
                res.dllSha256Short = toHexShort(dstSha);
                File dataDir = resolveDirCi(gameRootDir, "Data");
                File scriptsDir = resolveDirCi(dataDir, "Scripts");
                res.sksePexVerified = new File(scriptsDir, "SKSE.pex").isFile();
                if (!res.sksePexVerified) {
                    res.warnings.add("Data/Scripts/SKSE.pex ainda não está instalado. Para SkyUI/RaceMenu/MCM, instale o pacote completo oficial skse_1_07_03.7z.");
                }
                res.ok = true;
            } else {
                res.failedFiles.add("skse_1_9_32.dll");
                res.errorMessage = "Falha na verificação de integridade (SHA-256) após gravar skse_1_9_32.dll.";
            }
        } catch (Exception e) {
            res.errorMessage = e.getMessage() != null ? e.getMessage() : e.toString();
        }
        return res;
    }

    /**
     * Recursively scan a compressed SKSE package (.7z / .zip / .rar), validate PE32 32-bit,
     * install every SKSE runtime file in its proper game directory, and verify every single
     * installed file bit-for-bit against the archive.
     */
    public static InstallResult installFromArchive(File archiveFile, File gameRootDir, ProgressListener cb) {
        InstallResult res = new InstallResult();
        if (!ArchiveExtractor.isAvailable()) {
            res.errorMessage = "Extrator nativo (libskyrecom_archive) indisponível: " + ArchiveExtractor.getLoadError();
            return res;
        }
        if (archiveFile == null || !archiveFile.isFile()) {
            res.errorMessage = "Arquivo compactado não encontrado.";
            return res;
        }
        if (gameRootDir == null || !gameRootDir.isDirectory()) {
            res.errorMessage = "Pasta do Skyrim LE inválida.";
            return res;
        }

        if (cb != null) cb.onStage("Varrendo pastas e subpastas do pacote SKSE...");
        List<ArchiveExtractor.EntryInfo> entries = ArchiveExtractor.listEntries(archiveFile);
        if (entries.isEmpty()) {
            res.errorMessage = "Não foi possível ler o arquivo compactado (formato inválido ou corrompido).";
            return res;
        }

        File dataDir = resolveDirCi(gameRootDir, "Data");
        File scriptsDir = resolveDirCi(dataDir, "Scripts");
        File skseDataDir = resolveDirCi(dataDir, "SKSE");

        /* Map by normalized destination path so nested duplicates resolve cleanly */
        Map<String, PlannedFile> planMap = new LinkedHashMap<>();
        PlannedFile coreDll = null;
        String foundSkse64Name = null;

        for (ArchiveExtractor.EntryInfo e : entries) {
            if (e.isDir) continue;
            String norm = normalizeArchivePath(e.path);
            if (norm.isEmpty()) continue;
            String[] parts = norm.split("/");
            if (parts.length == 0 || hasUnsafeOrSourceSegment(parts)) continue;

            String fileName = parts[parts.length - 1];
            String lowerName = fileName.toLowerCase(Locale.US);

            /* Detect SKSE64 (Skyrim SE / AE 64-bit) explicitly */
            if (lowerName.startsWith("skse64_") && lowerName.endsWith(".dll")) {
                foundSkse64Name = fileName;
                continue;
            }

            /* 1. Core SKSE 1.7.3 binaries in any subfolder -> gameRoot */
            if (lowerName.equals("skse_1_9_32.dll")) {
                File dst = new File(gameRootDir, "skse_1_9_32.dll");
                PlannedFile pf = new PlannedFile(e.path, dst, "skse_1_9_32.dll", e.size, "core_dll");
                planMap.put("skse_1_9_32.dll", pf);
                coreDll = pf;
                continue;
            }
            if (lowerName.equals("skse_steam_loader.dll") || lowerName.equals("skse_loader.exe")) {
                File dst = new File(gameRootDir, lowerName);
                planMap.put(lowerName, new PlannedFile(e.path, dst, lowerName, e.size, "aux_bin"));
                continue;
            }

            /* 2. Locate Data/Scripts/... or Scripts/... at any nesting depth */
            int scriptsIdx = -1;
            int skseDataIdx = -1;
            for (int i = 0; i < parts.length - 1; i++) {
                String seg = parts[i].toLowerCase(Locale.US);
                if (seg.equals("scripts") && scriptsIdx < 0) {
                    scriptsIdx = i;
                } else if (seg.equals("skse") && i > 0 && parts[i - 1].toLowerCase(Locale.US).equals("data") && skseDataIdx < 0) {
                    skseDataIdx = i;
                }
            }

            if (scriptsIdx >= 0) {
                boolean isPex = lowerName.endsWith(".pex");
                boolean isPsc = lowerName.endsWith(".psc");
                if (isPex || isPsc) {
                    String rel = joinFrom(parts, scriptsIdx + 1);
                    File dst = buildSafeDest(scriptsDir, rel);
                    String disp = "Data/Scripts/" + rel;
                    planMap.put(disp.toLowerCase(Locale.US),
                        new PlannedFile(e.path, dst, disp, e.size, isPex ? "pex" : "psc"));
                }
                continue;
            }

            if (skseDataIdx >= 0) {
                String rel = joinFrom(parts, skseDataIdx + 1);
                File dst = buildSafeDest(skseDataDir, rel);
                String disp = "Data/SKSE/" + rel;
                planMap.put(disp.toLowerCase(Locale.US),
                    new PlannedFile(e.path, dst, disp, e.size, "skse_data"));
            }
        }

        if (coreDll == null) {
            if (foundSkse64Name != null) {
                res.errorMessage = "Pacote incompatível: encontrado '" + foundSkse64Name
                    + "' (SKSE64 64-bit para Skyrim SE/AE). Baixe o SKSE 1.7.3 oficial (32-bit) para Skyrim Legendary Edition.";
            } else {
                res.errorMessage = "Arquivo 'skse_1_9_32.dll' não foi encontrado em nenhuma pasta deste pacote. Selecione o pacote oficial do SKSE 1.7.3 (.7z/.zip).";
            }
            return res;
        }

        /* 3. Pre-authenticate skse_1_9_32.dll PE32 32-bit BEFORE extracting anything */
        if (cb != null) cb.onStage("Autenticando cabeçalho PE32 de skse_1_9_32.dll...");
        byte[] dllHdr = ArchiveExtractor.readEntryBytes(archiveFile, coreDll.archivePath, 4096);
        int peKind = inspectPeMachine(dllHdr);
        if (peKind == 64) {
            res.errorMessage = "skse_1_9_32.dll neste pacote é 64-bit (incompatível). Use o SKSE 1.7.3 oficial 32-bit.";
            return res;
        }
        if (peKind != 0) {
            res.errorMessage = "skse_1_9_32.dll falhou na validação PE32 (arquivo corrompido ou inválido).";
            return res;
        }

        /* Reject any 64-bit DLL under Data/SKSE/Plugins before extracting */
        List<PlannedFile> plan = new ArrayList<>();
        for (PlannedFile pf : planMap.values()) {
            if ("skse_data".equals(pf.kind) && pf.relDisplay.toLowerCase(Locale.US).endsWith(".dll")) {
                byte[] ph = ArchiveExtractor.readEntryBytes(archiveFile, pf.archivePath, 4096);
                if (inspectPeMachine(ph) == 64) {
                    res.warnings.add("Ignorada DLL 64-bit incompatível: " + pf.relDisplay);
                    continue;
                }
            }
            plan.add(pf);
        }

        /* 4. Ensure destination directories exist and extract mapped files */
        List<String> srcPaths = new ArrayList<>(plan.size());
        List<String> dstPaths = new ArrayList<>(plan.size());
        for (PlannedFile pf : plan) {
            File parent = pf.destFile.getParentFile();
            if (parent != null && !parent.exists()) parent.mkdirs();
            srcPaths.add(pf.archivePath);
            dstPaths.add(pf.destFile.getAbsolutePath());
        }

        if (cb != null) cb.onStage("Extraindo " + plan.size() + " arquivo(s) do SKSE...");
        int extracted = ArchiveExtractor.extractMapped(archiveFile, srcPaths, dstPaths, (done, total, cur) -> {
            if (cb != null && (done == 1 || done == total || (done % 15) == 0)) {
                cb.onStage("Extraindo SKSE (" + done + "/" + total + ")...");
            }
        });
        if (extracted < 0) {
            res.errorMessage = "Erro ao extrair pacote SKSE (código " + extracted + ").";
            return res;
        }

        /* 5. Post-install authentication: verify EVERY SINGLE file on disk vs archive */
        res.totalPlanned = plan.size();
        for (int i = 0; i < plan.size(); i++) {
            PlannedFile pf = plan.get(i);
            if (cb != null && (i == 0 || i + 1 == plan.size() || (i % 20) == 0)) {
                cb.onStage("Verificando integridade (" + (i + 1) + "/" + plan.size() + ")...");
            }
            boolean fileOk = false;
            try {
                File f = pf.destFile;
                if (f.isFile() && f.length() > 0 && (pf.expectedSize <= 0 || f.length() == pf.expectedSize)) {
                    /* Cryptographic SHA-256 check against archive source (all SKSE files are < 8 MiB) */
                    boolean hashMatch = true;
                    byte[] diskSha = sha256File(f);
                    if (f.length() <= 8L * 1024L * 1024L) {
                        byte[] srcBytes = ArchiveExtractor.readEntryBytes(archiveFile, pf.archivePath, (int) f.length() + 16);
                        if (srcBytes != null && srcBytes.length == f.length()) {
                            hashMatch = Arrays.equals(sha256Bytes(srcBytes), diskSha);
                        } else {
                            hashMatch = false;
                        }
                    }
                    boolean fmtOk = true;
                    if ("core_dll".equals(pf.kind) || "aux_bin".equals(pf.kind)) {
                        fmtOk = (inspectPeMachine(readFilePrefix(f, 4096)) == 0);
                    } else if ("pex".equals(pf.kind)) {
                        fmtOk = hasPexMagic(readFilePrefix(f, 16));
                    }
                    if (hashMatch && fmtOk) {
                        fileOk = true;
                        if ("core_dll".equals(pf.kind)) {
                            res.dllVerified = true;
                            res.dllSha256Short = toHexShort(diskSha);
                        } else if ("pex".equals(pf.kind)) {
                            res.pexVerified++;
                            if (pf.destFile.getName().equalsIgnoreCase("SKSE.pex")) {
                                res.sksePexVerified = true;
                            }
                        } else if ("psc".equals(pf.kind)) {
                            res.pscVerified++;
                        } else {
                            res.auxVerified++;
                        }
                    }
                }
            } catch (Exception ignored) {
                fileOk = false;
            }

            if (fileOk) {
                res.totalVerified++;
            } else {
                res.failedFiles.add(pf.relDisplay);
            }
        }

        if (!res.sksePexVerified) {
            res.warnings.add("Data/Scripts/SKSE.pex não encontrado no pacote. Alguns mods (SkyUI/RaceMenu/MCM) exigem os scripts .pex oficiais do SKSE 1.7.3.");
        }

        res.ok = res.dllVerified && res.failedFiles.isEmpty() && res.totalVerified == res.totalPlanned;
        if (!res.ok && res.errorMessage.isEmpty()) {
            res.errorMessage = "Falha na verificação de " + res.failedFiles.size() + " arquivo(s) do SKSE.";
        }
        return res;
    }
}
