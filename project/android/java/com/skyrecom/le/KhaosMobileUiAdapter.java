package com.skyrecom.le;

import android.util.Log;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;
import java.util.Locale;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * SKYRECOM LE — Automatic Smartphone/Touch UI Adapter for KHA-OS (ImGui SKSE Hub).
 *
 * When KHAOS.dll + KHAOS.ini are installed:
 *  1. Detects unmodified PC defaults (AutoScale=1, UIScale=1.00) and applies
 *     smartphone-appropriate scaling once (AutoScale=0 + resolution-matched UIScale),
 *     plus a touch-friendly theme variant with taller FramePadding (never overwriting
 *     user-customized KHAOS.ini settings afterwards).
 *  2. Frames the KHAOS MainHub window inside KHAOS.imgui.ini whenever the file is
 *     missing or the saved window falls outside/exceeds the active Skyrim resolution.
 */
public final class KhaosMobileUiAdapter {

    private static final String TAG = "SKYRECOM_KHAOS_UI";

    private KhaosMobileUiAdapter() {}

    public static void prepareIfInstalled(String gameRoot) {
        if (gameRoot == null || gameRoot.trim().isEmpty()) return;
        try {
            File root = new File(gameRoot);
            File pluginsDir = findChildCaseInsensitive(
                findChildCaseInsensitive(findChildCaseInsensitive(root, "Data"), "SKSE"),
                "Plugins");
            if (pluginsDir == null || !pluginsDir.isDirectory()) return;

            File khaosDll = findChildCaseInsensitive(pluginsDir, "KHAOS.dll");
            File khaosIni = findChildCaseInsensitive(pluginsDir, "KHAOS.ini");
            if (khaosDll == null || !khaosDll.isFile() || khaosIni == null || !khaosIni.isFile()) {
                return;
            }

            int[] res = readActiveGameResolution(root);
            int gameW = res[0];
            int gameH = res[1];

            adaptKhaosIniAndTheme(pluginsDir, khaosIni, gameH);
            adaptKhaosImGuiWindow(pluginsDir, gameW, gameH);
        } catch (Throwable t) {
            Log.w(TAG, "KHAOS mobile UI adaptation skipped: " + t.getMessage());
        }
    }

    private static void adaptKhaosIniAndTheme(File pluginsDir, File khaosIni, int gameH) throws Exception {
        String text = readUtf8(khaosIni);
        if (text == null || text.isEmpty()) return;

        // Only auto-adjust when KHAOS.ini is still on untouched PC defaults (AutoScale=1 & UIScale=1.00)
        // so any subsequent user change inside the KHAOS menu is always respected.
        boolean isDefaultAuto = Pattern.compile("(?m)^\\s*AutoScale\\s*=\\s*1\\s*$").matcher(text).find();
        boolean isDefaultScale = Pattern.compile("(?m)^\\s*UIScale\\s*=\\s*1(\\.0+)?\\s*$").matcher(text).find();
        if (!isDefaultAuto || !isDefaultScale) {
            return;
        }

        // Compute comfortable smartphone scale: ~1.38x at 648p, ~1.53x at 720p, capped at KHAOS max 2.00x
        float targetScale = 1.38f * ((float) gameH / 648.0f);
        if (targetScale < 1.20f) targetScale = 1.20f;
        if (targetScale > 2.00f) targetScale = 2.00f;
        String scaleStr = String.format(Locale.US, "%.2f", targetScale);

        String updated = text;
        updated = Pattern.compile("(?m)^(\\s*AutoScale\\s*=\\s*)1(\\s*)$")
            .matcher(updated).replaceFirst("$10$2");
        updated = Pattern.compile("(?m)^(\\s*UIScale\\s*=\\s*)1(?:\\.0+)?(\\s*)$")
            .matcher(updated).replaceFirst("$1" + scaleStr + "$2");

        // Create touch-friendly theme clone with taller FramePadding if using default khaosObsidian.json
        File khaosDir = findChildCaseInsensitive(pluginsDir, "KHAOS");
        File themesDir = khaosDir != null ? findChildCaseInsensitive(khaosDir, "Themes") : null;
        if (themesDir != null && themesDir.isDirectory()) {
            File baseTheme = findChildCaseInsensitive(themesDir, "khaosObsidian.json");
            if (baseTheme != null && baseTheme.isFile()) {
                File mobileTheme = new File(themesDir, "khaosObsidian_mobile.json");
                if (!mobileTheme.exists()) {
                    String themeJson = readUtf8(baseTheme);
                    if (themeJson != null && !themeJson.isEmpty()) {
                        String touchJson = Pattern.compile(
                            "\"FramePadding\"\\s*:\\s*\\[\\s*[0-9.]+\\s*,\\s*[0-9.]+\\s*\\]"
                        ).matcher(themeJson).replaceFirst("\"FramePadding\": [\n    14.0,\n    9.0\n  ]");
                        writeUtf8(mobileTheme, touchJson);
                    }
                }
                if (mobileTheme.isFile()) {
                    updated = Pattern.compile("(?im)^(\\s*ThemeFile\\s*=\\s*.*khaosObsidian)\\.json(\\s*)$")
                        .matcher(updated).replaceFirst("$1_mobile.json$2");
                }
            }
        }

        if (!updated.equals(text)) {
            File bak = new File(pluginsDir, "KHAOS.ini.bak_pc_default");
            if (!bak.exists()) {
                writeUtf8(bak, text);
            }
            writeUtf8(khaosIni, updated);
            Log.i(TAG, "Applied KHAOS mobile UI preset: AutoScale=0, UIScale=" + scaleStr
                + " (gameH=" + gameH + ")");
        }
    }

    private static void adaptKhaosImGuiWindow(File pluginsDir, int gameW, int gameH) throws Exception {
        File imguiIni = findChildCaseInsensitive(pluginsDir, "KHAOS.imgui.ini");
        if (imguiIni == null) {
            imguiIni = new File(pluginsDir, "KHAOS.imgui.ini");
        }

        int targetW = Math.max(480, Math.min(Math.round(gameW * 0.88f), gameW - 32));
        int targetH = Math.max(360, Math.min(Math.round(gameH * 0.92f), gameH - 24));
        int targetX = Math.max(8, (gameW - targetW) / 2);
        int targetY = Math.max(8, (gameH - targetH) / 2);

        if (!imguiIni.isFile()) {
            String fresh =
                "[Window][KHA-OS 0.5Q##KHAOS_MainHub]\r\n" +
                "Pos=" + targetX + "," + targetY + "\r\n" +
                "Size=" + targetW + "," + targetH + "\r\n\r\n";
            writeUtf8(imguiIni, fresh);
            Log.i(TAG, "Created framed KHAOS.imgui.ini (" + targetW + "x" + targetH + " at " + targetX + "," + targetY + ")");
            return;
        }

        String text = readUtf8(imguiIni);
        if (text == null) return;

        // Find any KHAOS_MainHub section and check if it is clipped/oversized for current resolution
        Pattern secPat = Pattern.compile(
            "(\\[Window\\]\\[[^\\]]*KHAOS_MainHub[^\\]]*\\]\\r?\\n)([\\s\\S]*?)(?=\\r?\\n\\[|$)");
        Matcher m = secPat.matcher(text);
        if (!m.find()) {
            String appended = text + (text.endsWith("\n") ? "\r\n" : "\r\n\r\n") +
                "[Window][KHA-OS 0.5Q##KHAOS_MainHub]\r\n" +
                "Pos=" + targetX + "," + targetY + "\r\n" +
                "Size=" + targetW + "," + targetH + "\r\n";
            writeUtf8(imguiIni, appended);
            return;
        }

        String body = m.group(2);
        int[] pos = parsePair(body, "Pos");
        int[] sz = parsePair(body, "Size");
        boolean needsReframe = (pos == null || sz == null)
            || pos[0] < 0 || pos[1] < 0
            || sz[0] > gameW - 12 || sz[1] > gameH - 12
            || (pos[0] + sz[0]) > gameW + 4
            || (pos[1] + sz[1]) > gameH + 4;

        if (!needsReframe) {
            return;
        }

        String newBody = body;
        if (pos != null) {
            newBody = Pattern.compile("(?m)^Pos\\s*=\\s*-?\\d+\\s*,\\s*-?\\d+\\s*$")
                .matcher(newBody).replaceFirst("Pos=" + targetX + "," + targetY);
        } else {
            newBody = "Pos=" + targetX + "," + targetY + "\r\n" + newBody;
        }
        if (sz != null) {
            newBody = Pattern.compile("(?m)^Size\\s*=\\s*-?\\d+\\s*,\\s*-?\\d+\\s*$")
                .matcher(newBody).replaceFirst("Size=" + targetW + "," + targetH);
        } else {
            newBody = newBody + (newBody.endsWith("\n") ? "" : "\r\n") + "Size=" + targetW + "," + targetH;
        }

        String updated = text.substring(0, m.start(2)) + newBody + text.substring(m.end(2));
        writeUtf8(imguiIni, updated);
        Log.i(TAG, "Reframed KHAOS_MainHub inside " + gameW + "x" + gameH + " -> Pos="
            + targetX + "," + targetY + " Size=" + targetW + "," + targetH);
    }

    private static int[] parsePair(String section, String key) {
        Matcher m = Pattern.compile("(?m)^" + key + "\\s*=\\s*(-?\\d+)\\s*,\\s*(-?\\d+)\\s*$").matcher(section);
        if (!m.find()) return null;
        try {
            return new int[] { Integer.parseInt(m.group(1)), Integer.parseInt(m.group(2)) };
        } catch (NumberFormatException e) {
            return null;
        }
    }

    private static int[] readActiveGameResolution(File gameRoot) {
        int w = 1280;
        int h = 720;
        File[] candidates = new File[] {
            new File(gameRoot, "SKYRECOM/Documents/Skyrim/SkyrimPrefs.ini"),
            new File(gameRoot, "SKYRECOM/Documents/My Games/Skyrim/SkyrimPrefs.ini"),
            new File(gameRoot, "Skyrim/SkyrimPrefs.ini"),
        };
        for (File f : candidates) {
            if (!f.isFile()) continue;
            try {
                String s = readUtf8(f);
                if (s == null) continue;
                Matcher mw = Pattern.compile("(?im)^\\s*iSize\\s+W\\s*=\\s*(\\d+)").matcher(s);
                Matcher mh = Pattern.compile("(?im)^\\s*iSize\\s+H\\s*=\\s*(\\d+)").matcher(s);
                if (mw.find() && mh.find()) {
                    int pw = Integer.parseInt(mw.group(1));
                    int ph = Integer.parseInt(mh.group(1));
                    if (pw >= 640 && ph >= 360) {
                        return new int[] { pw, ph };
                    }
                }
            } catch (Throwable ignored) {}
        }
        return new int[] { w, h };
    }

    private static File findChildCaseInsensitive(File dir, String name) {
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

    private static String readUtf8(File f) throws Exception {
        byte[] buf = new byte[(int) f.length()];
        try (FileInputStream fis = new FileInputStream(f)) {
            int off = 0;
            while (off < buf.length) {
                int r = fis.read(buf, off, buf.length - off);
                if (r <= 0) break;
                off += r;
            }
        }
        return new String(buf, StandardCharsets.UTF_8);
    }

    private static void writeUtf8(File f, String content) throws Exception {
        try (FileOutputStream fos = new FileOutputStream(f, false)) {
            fos.write(content.getBytes(StandardCharsets.UTF_8));
        }
    }
}
