package com.skyrecom.le;

import android.content.Context;
import android.content.SharedPreferences;
import android.net.Uri;

import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.List;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/**
 * Manages custom Vulkan GPU drivers (PanVK / Turnip / AdrenoTools .zip packages)
 * stored under <filesDir>/gpu_drivers/<id>/.
 */
public class GpuDriverManager {
    public static final String PREFS_NAME         = "skyrecom_launcher";
    public static final String KEY_GPU_DRIVER_ID  = "gpu_driver_id";
    public static final String SYSTEM_DRIVER_ID   = "";
    public static final String SYSTEM_DRIVER_NAME = "Driver do Sistema (Padrão)";

    public static final class DriverInfo {
        public final String id;
        public final String name;
        public final String description;
        public final String driverVersion;
        public final String libraryName;
        public final File dir;

        public DriverInfo(String id, String name, String description, String driverVersion,
                          String libraryName, File dir) {
            this.id = id;
            this.name = name;
            this.description = description;
            this.driverVersion = driverVersion;
            this.libraryName = libraryName;
            this.dir = dir;
        }

        public String displayLabel() {
            if (SYSTEM_DRIVER_ID.equals(id)) return SYSTEM_DRIVER_NAME;
            StringBuilder b = new StringBuilder(name);
            if (driverVersion != null && !driverVersion.isEmpty()) {
                b.append(" (").append(driverVersion).append(")");
            }
            return b.toString();
        }
    }

    public static final class ImportResult {
        public final boolean ok;
        public final DriverInfo driver;
        public final String message;

        public ImportResult(boolean ok, DriverInfo driver, String message) {
            this.ok = ok;
            this.driver = driver;
            this.message = message;
        }
    }

    public static File getDriversRoot(Context ctx) {
        File dir = new File(ctx.getFilesDir(), "gpu_drivers");
        if (!dir.exists()) dir.mkdirs();
        return dir;
    }

    public static String getSelectedDriverId(Context ctx) {
        return ctx.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
                .getString(KEY_GPU_DRIVER_ID, SYSTEM_DRIVER_ID);
    }

    public static void setSelectedDriverId(Context ctx, String id) {
        ctx.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
                .edit()
                .putString(KEY_GPU_DRIVER_ID, id != null ? id : SYSTEM_DRIVER_ID)
                .apply();
    }

    public static DriverInfo getSelectedDriver(Context ctx) {
        String id = getSelectedDriverId(ctx);
        if (id == null || id.isEmpty()) return null;
        for (DriverInfo d : listDrivers(ctx)) {
            if (id.equals(d.id)) return d;
        }
        return null;
    }

    public static List<DriverInfo> listDrivers(Context ctx) {
        List<DriverInfo> list = new ArrayList<>();
        list.add(new DriverInfo(SYSTEM_DRIVER_ID, SYSTEM_DRIVER_NAME,
                LauncherI18n.t(ctx, "Driver Vulkan nativo do dispositivo"), "", "", null));

        File root = getDriversRoot(ctx);
        File[] children = root.listFiles();
        List<DriverInfo> custom = new ArrayList<>();
        if (children != null) {
            for (File sub : children) {
                if (!sub.isDirectory() || sub.getName().startsWith("_tmp_")) continue;
                DriverInfo info = readDriverDir(sub);
                if (info != null) custom.add(info);
            }
        }
        Collections.sort(custom, new Comparator<DriverInfo>() {
            @Override
            public int compare(DriverInfo a, DriverInfo b) {
                return a.name.compareToIgnoreCase(b.name);
            }
        });
        list.addAll(custom);
        return list;
    }

    private static DriverInfo readDriverDir(File dir) {
        File metaFile = new File(dir, "meta.json");
        if (!metaFile.isFile()) return null;
        try {
            String raw = readTextFile(metaFile);
            JSONObject obj = new JSONObject(raw);
            String name = obj.optString("name", "").trim();
            String desc = obj.optString("description", "").trim();
            String ver = obj.optString("driverVersion", "").trim();
            String lib = obj.optString("libraryName", "").trim();
            if (name.isEmpty() || lib.isEmpty()) return null;
            File soFile = new File(dir, lib);
            if (!soFile.isFile() || !isValidArm64Elf(soFile)) return null;
            return new DriverInfo(dir.getName(), name, desc, ver, lib, dir);
        } catch (Throwable ignored) {
            return null;
        }
    }

    public static ImportResult importZip(Context ctx, Uri uri) {
        if (uri == null) {
            return new ImportResult(false, null, LauncherI18n.t(ctx, "Nenhum arquivo .zip selecionado."));
        }
        File root = getDriversRoot(ctx);
        File tmpDir = new File(root, "_tmp_" + System.currentTimeMillis());
        if (!tmpDir.mkdirs()) {
            return new ImportResult(false, null, LauncherI18n.t(ctx, "Falha ao criar diretório temporário de extração."));
        }

        try (InputStream is = ctx.getContentResolver().openInputStream(uri)) {
            if (is == null) {
                deleteRecursive(tmpDir);
                return new ImportResult(false, null, LauncherI18n.t(ctx, "Não foi possível abrir o arquivo .zip."));
            }
            extractZipSafely(is, tmpDir);

            /* Locate meta.json at root or one subdirectory deep */
            File baseDir = locateMetaBaseDir(tmpDir);
            if (baseDir == null) {
                deleteRecursive(tmpDir);
                return new ImportResult(false, null,
                        LauncherI18n.t(ctx, "Pacote inválido: meta.json não encontrado no .zip do driver."));
            }

            JSONObject meta;
            try {
                meta = new JSONObject(readTextFile(new File(baseDir, "meta.json")));
            } catch (Throwable t) {
                deleteRecursive(tmpDir);
                return new ImportResult(false, null,
                        LauncherI18n.t(ctx, "Pacote inválido: meta.json malformado (") + t.getMessage() + ").");
            }

            String name = meta.optString("name", "").trim();
            String desc = meta.optString("description", "").trim();
            String ver  = meta.optString("driverVersion", "").trim();
            String lib  = meta.optString("libraryName", "").trim();
            if (name.isEmpty() || lib.isEmpty()) {
                deleteRecursive(tmpDir);
                return new ImportResult(false, null,
                        LauncherI18n.t(ctx, "Pacote inválido: meta.json precisa conter 'name' e 'libraryName'."));
            }
            if (lib.contains("/") || lib.contains("\\") || lib.contains("..")) {
                deleteRecursive(tmpDir);
                return new ImportResult(false, null,
                        LauncherI18n.t(ctx, "Pacote inválido: libraryName contém caminho não permitido."));
            }

            File soFile = new File(baseDir, lib);
            if (!soFile.isFile()) {
                deleteRecursive(tmpDir);
                return new ImportResult(false, null,
                        LauncherI18n.t(ctx, "Pacote inválido: biblioteca não encontrada no .zip: ") + lib);
            }
            if (!isValidArm64Elf(soFile)) {
                deleteRecursive(tmpDir);
                return new ImportResult(false, null,
                        LauncherI18n.t(ctx, "Pacote inválido: não é um binário ELF ARM64 (aarch64) válido: ") + lib);
            }

            String slug = sanitizeId(name + (ver.isEmpty() ? "" : "_" + ver));
            File finalDir = new File(root, slug);
            int suffix = 2;
            while (finalDir.exists()) {
                finalDir = new File(root, slug + "_" + (suffix++));
            }

            if (!moveDirectoryContents(baseDir, finalDir)) {
                deleteRecursive(tmpDir);
                deleteRecursive(finalDir);
                return new ImportResult(false, null, LauncherI18n.t(ctx, "Falha ao instalar driver em ") + finalDir.getName());
            }
            deleteRecursive(tmpDir);

            /* Ensure executable/readable permissions on extracted dir & .so files */
            applyDriverPermissions(finalDir);

            DriverInfo installed = new DriverInfo(finalDir.getName(), name, desc, ver, lib, finalDir);
            setSelectedDriverId(ctx, installed.id);
            return new ImportResult(true, installed,
                    LauncherI18n.t(ctx, "Driver importado: ") + installed.displayLabel());
        } catch (Throwable t) {
            deleteRecursive(tmpDir);
            return new ImportResult(false, null,
                    LauncherI18n.t(ctx, "Erro ao importar driver .zip: ") + t.getMessage());
        }
    }

    public static boolean removeDriver(Context ctx, String driverId) {
        if (driverId == null || driverId.isEmpty()) return false;
        File dir = new File(getDriversRoot(ctx), driverId);
        if (!dir.exists()) return false;
        boolean ok = deleteRecursive(dir);
        if (driverId.equals(getSelectedDriverId(ctx))) {
            setSelectedDriverId(ctx, SYSTEM_DRIVER_ID);
        }
        return ok;
    }

    private static void extractZipSafely(InputStream is, File destDir) throws Exception {
        String canonicalDest = destDir.getCanonicalPath() + File.separator;
        byte[] buf = new byte[16384];
        int entries = 0;
        long totalBytes = 0L;
        final long MAX_BYTES = 128L * 1024L * 1024L;

        try (ZipInputStream zis = new ZipInputStream(is)) {
            ZipEntry entry;
            while ((entry = zis.getNextEntry()) != null) {
                entries++;
                if (entries > 512) throw new IllegalArgumentException("ZIP contém arquivos demais.");
                File outFile = new File(destDir, entry.getName());
                String canonicalOut = outFile.getCanonicalPath();
                if (!canonicalOut.startsWith(canonicalDest)) {
                    throw new SecurityException("Entrada ZIP fora do diretório de destino: " + entry.getName());
                }
                if (entry.isDirectory()) {
                    outFile.mkdirs();
                } else {
                    File parent = outFile.getParentFile();
                    if (parent != null && !parent.exists()) parent.mkdirs();
                    try (FileOutputStream fos = new FileOutputStream(outFile)) {
                        int n;
                        while ((n = zis.read(buf)) > 0) {
                            totalBytes += n;
                            if (totalBytes > MAX_BYTES) {
                                throw new IllegalArgumentException("Tamanho descompactado excede 128 MiB.");
                            }
                            fos.write(buf, 0, n);
                        }
                    }
                }
                zis.closeEntry();
            }
        }
    }

    private static File locateMetaBaseDir(File root) {
        if (new File(root, "meta.json").isFile()) return root;
        File[] children = root.listFiles();
        if (children != null) {
            for (File c : children) {
                if (c.isDirectory() && new File(c, "meta.json").isFile()) {
                    return c;
                }
            }
        }
        return null;
    }

    private static boolean isValidArm64Elf(File file) {
        if (file == null || !file.isFile() || file.length() < 20) return false;
        byte[] hdr = new byte[20];
        try (FileInputStream fis = new FileInputStream(file)) {
            if (fis.read(hdr) < 20) return false;
        } catch (Throwable t) {
            return false;
        }
        /* Magic: 0x7F 'E' 'L' 'F', EI_CLASS=2 (64-bit), EI_DATA=1 (LE), e_machine=183 (EM_AARCH64) */
        if (hdr[0] != 0x7F || hdr[1] != 'E' || hdr[2] != 'L' || hdr[3] != 'F') return false;
        if (hdr[4] != 2 || hdr[5] != 1) return false;
        int eMachine = (hdr[18] & 0xFF) | ((hdr[19] & 0xFF) << 8);
        return eMachine == 183;
    }

    private static void applyDriverPermissions(File dir) {
        dir.setReadable(true, false);
        dir.setExecutable(true, false);
        File[] files = dir.listFiles();
        if (files != null) {
            for (File f : files) {
                if (f.isDirectory()) {
                    applyDriverPermissions(f);
                } else {
                    f.setReadable(true, false);
                    if (f.getName().endsWith(".so")) {
                        f.setExecutable(true, false);
                    }
                }
            }
        }
    }

    private static boolean moveDirectoryContents(File src, File dst) {
        if (src.renameTo(dst)) return true;
        if (!dst.exists() && !dst.mkdirs()) return false;
        File[] files = src.listFiles();
        if (files == null) return true;
        byte[] buf = new byte[16384];
        for (File f : files) {
            File target = new File(dst, f.getName());
            if (f.isDirectory()) {
                if (!moveDirectoryContents(f, target)) return false;
            } else {
                try (FileInputStream in = new FileInputStream(f);
                     FileOutputStream out = new FileOutputStream(target)) {
                    int n;
                    while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
                } catch (Throwable t) {
                    return false;
                }
            }
        }
        return true;
    }

    private static String sanitizeId(String raw) {
        String s = raw.toLowerCase().replaceAll("[^a-z0-9._-]+", "_");
        s = s.replaceAll("^_+|_+$", "");
        if (s.isEmpty()) s = "driver";
        if (s.length() > 48) s = s.substring(0, 48);
        return s;
    }

    private static String readTextFile(File f) throws Exception {
        ByteArrayOutputStream baos = new ByteArrayOutputStream();
        byte[] buf = new byte[4096];
        try (FileInputStream fis = new FileInputStream(f)) {
            int n;
            while ((n = fis.read(buf)) > 0) baos.write(buf, 0, n);
        }
        return new String(baos.toByteArray(), StandardCharsets.UTF_8);
    }

    private static boolean deleteRecursive(File f) {
        if (f == null || !f.exists()) return true;
        if (f.isDirectory()) {
            File[] children = f.listFiles();
            if (children != null) {
                for (File c : children) deleteRecursive(c);
            }
        }
        return f.delete();
    }
}
