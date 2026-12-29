package org.recomp3ds.mm3d;

import android.app.Activity;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ActivityInfo;
import android.database.Cursor;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.OpenableColumns;
import android.view.View;
import android.view.WindowManager;
import android.webkit.JavascriptInterface;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.Toast;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.lang.ref.WeakReference;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.LinkedHashMap;
import java.util.Locale;
import java.util.Map;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import java.util.zip.ZipOutputStream;

public class SettingsActivity extends Activity {
    private static final int REQ_PICK_DRIVER = 2001;
    private static final int REQ_PICK_TEXPACK = 2002;
    private static final int REQ_EXPORT_SAVE = 2003;
    private static final int REQ_IMPORT_SAVE = 2004;
    private static final String TITLE_ID = "0004000000125600";
    private static final String TEXPACK_DOWNLOAD_URL =
        "https://github.com/WINDROID-EMU/MM3D/releases/download/v1.0/MM.3D.4K.3.0b.1080p.zip";
    private static final String TEXPACK_DOWNLOAD_NAME = "MM3D_HD_1080p";

    private static volatile boolean texPackDownloading = false;
    private static volatile boolean texPackCancelRequested = false;
    private static volatile int texPackProgress = 0;
    private static volatile String texPackStatus = "";
    private static WeakReference<SettingsActivity> activeInstance = new WeakReference<>(null);

    private WebView webView;
    private SharedPreferences prefs;

    private void applyImmersiveFullscreen() {
        getWindow().getDecorView().setSystemUiVisibility(
            View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_FULLSCREEN);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            getWindow().getAttributes().layoutInDisplayCutoutMode =
                WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        }
    }

    private File saveGameDir() {
        File sdMm3d = new File(android.os.Environment.getExternalStorageDirectory(), "MM3D");
        File base = (sdMm3d.isDirectory() || sdMm3d.mkdirs()) && sdMm3d.canWrite() ? sdMm3d : getFilesDir();
        File dir = new File(base, TITLE_ID);
        if (!dir.exists()) dir.mkdirs();
        return dir;
    }

    private File settingsFile() {
        return new File(saveGameDir(), "settings.ini");
    }

    private File texturesDir() {
        File sdMm3d = new File(android.os.Environment.getExternalStorageDirectory(), "MM3D");
        File base = (sdMm3d.isDirectory() || sdMm3d.mkdirs()) && sdMm3d.canWrite() ? sdMm3d : getFilesDir();
        File d = new File(base, "textures");
        if (!d.exists()) d.mkdirs();
        return d;
    }

    private File driversDir() {
        File d = new File(getFilesDir(), "drivers");
        if (!d.exists()) d.mkdirs();
        return d;
    }

    private Map<String, String> readIni() {
        Map<String, String> map = new LinkedHashMap<>();
        File f = settingsFile();
        if (!f.isFile()) return map;
        try (BufferedReader br = new BufferedReader(new InputStreamReader(new FileInputStream(f), StandardCharsets.UTF_8))) {
            String line;
            while ((line = br.readLine()) != null) {
                line = line.trim();
                if (line.isEmpty() || line.startsWith("#")) continue;
                int eq = line.indexOf('=');
                if (eq > 0) map.put(line.substring(0, eq).trim(), line.substring(eq + 1).trim());
            }
        } catch (Exception ignored) {}
        return map;
    }

    private void writeIni(Map<String, String> map) {
        File f = settingsFile();
        StringBuilder sb = new StringBuilder("# written by settings UI\n");
        for (Map.Entry<String, String> e : map.entrySet()) {
            sb.append(e.getKey()).append('=').append(e.getValue()).append('\n');
        }
        try (OutputStream out = new FileOutputStream(f)) {
            out.write(sb.toString().getBytes(StandardCharsets.UTF_8));
        } catch (Exception e) {
            runOnUiThread(() -> Toast.makeText(this, "Erro ao salvar settings.ini", Toast.LENGTH_SHORT).show());
        }
    }

    private static int parseInt(String s, int def) {
        try { return Integer.parseInt(s); } catch (Exception e) { return def; }
    }

    private static boolean parseBool(String s, boolean def) {
        if (s == null) return def;
        return "1".equals(s) || "true".equalsIgnoreCase(s);
    }

    private static void autoPutPos(JSONObject pos, String key, int[] pair) throws Exception {
        if (pair[0] > 0 || pair[1] > 0) {
            pos.put(key, new JSONArray()
                .put(Math.round(pair[0]) / 10.0)
                .put(Math.round(pair[1]) / 10.0));
        }
    }

    private static void savePosPair(Map<String, String> kv, JSONObject pos, String key, int idx) {
        JSONArray arr = pos.optJSONArray(key);
        if (arr == null || arr.length() < 2) return;
        int x = Math.max(0, Math.min(1000, (int) Math.round(arr.optDouble(0, 50) * 10.0)));
        int y = Math.max(0, Math.min(1000, (int) Math.round(arr.optDouble(1, 50) * 10.0)));
        kv.put("touch_pos_" + idx, x + "," + y);
    }

    private class Bridge {
        @JavascriptInterface
        public String getInitialState() {
            try {
                Map<String, String> kv = readIni();
                JSONObject root = new JSONObject();

                JSONObject video = new JSONObject();
                video.put("scale", kv.getOrDefault("scale", "2"));
                video.put("tex_filter", kv.getOrDefault("tex_filter", "0"));
                video.put("tex_pack", kv.getOrDefault("tex_pack", ""));
                video.put("msaa", kv.getOrDefault("msaa", "1"));
                video.put("aniso", kv.getOrDefault("aniso", "1"));
                video.put("gpu_perf", kv.getOrDefault("gpu_perf", "0"));
                video.put("fov", parseInt(kv.get("fov"), 100));
                video.put("fill_screen", parseBool(kv.get("fill_screen"), true));
                video.put("widescreen", parseBool(kv.get("widescreen"), true));
                video.put("post_fx", kv.getOrDefault("post_fx", "1"));
                video.put("smooth_alpha", parseBool(kv.get("smooth_alpha"), true));
                video.put("unlock_fps", parseBool(kv.get("unlock_fps"), false));
                video.put("fog_density", parseInt(kv.get("fog_density"), 100));
                video.put("fog_color_mode", kv.getOrDefault("fog_color_mode", "0"));
                video.put("fog_r", parseInt(kv.get("fog_r"), 255));
                video.put("fog_g", parseInt(kv.get("fog_g"), 255));
                video.put("fog_b", parseInt(kv.get("fog_b"), 255));
                video.put("light_brightness", parseInt(kv.get("light_brightness"), 100));
                video.put("light_ambient", parseInt(kv.get("light_ambient"), 100));
                video.put("time_override", parseBool(kv.get("time_override"), false));
                video.put("time_of_day", parseInt(kv.get("time_of_day"), 720));

                boolean disabled = prefs.getBoolean(LauncherActivity.KEY_DRIVER_DISABLED, false);
                String activeLib = prefs.getString(LauncherActivity.KEY_DRIVER_LIB, "");
                String activeLabel = prefs.getString(LauncherActivity.KEY_DRIVER_LABEL, "");
                if (disabled || activeLib == null || activeLib.isEmpty()) {
                    video.put("driver", "system");
                    video.put("customDriverName", "");
                } else {
                    video.put("driver", activeLib);
                    video.put("customDriverName", activeLabel.isEmpty() ? activeLib : activeLabel);
                }
                root.put("video", video);

                JSONObject controls = new JSONObject();
                controls.put("touch_scale", parseInt(kv.get("touch_scale"), 100));
                controls.put("touch_opacity", parseInt(kv.get("touch_opacity"), 85));
                controls.put("free_camera", parseBool(kv.get("free_camera"), true));
                controls.put("camera_invert_y", parseBool(kv.get("camera_invert_y"), false));
                controls.put("aim_speed", parseInt(kv.get("aim_speed"), 100));
                boolean touchCustom = parseBool(kv.get("touch_custom"), false);
                controls.put("touch_custom", touchCustom);
                if (touchCustom) {
                    JSONObject pos = new JSONObject();
                    int[][] tp = new int[13][2];
                    for (int i = 0; i < 13; i++) {
                        String raw = kv.get("touch_pos_" + i);
                        if (raw != null) {
                            String[] parts = raw.split(",");
                            if (parts.length == 2) {
                                tp[i][0] = parseInt(parts[0].trim(), 0);
                                tp[i][1] = parseInt(parts[1].trim(), 0);
                            }
                        }
                    }
                    autoPutPos(pos, "l", tp[4]);
                    autoPutPos(pos, "zl", tp[5]);
                    autoPutPos(pos, "r", tp[6]);
                    autoPutPos(pos, "zr", tp[7]);
                    autoPutPos(pos, "start", tp[8]);
                    autoPutPos(pos, "select", tp[9]);
                    autoPutPos(pos, "cpad", tp[10]);
                    autoPutPos(pos, "cstick", tp[11]);
                    autoPutPos(pos, "dpad", tp[12]);
                    if (tp[0][0] > 0 || tp[1][0] > 0 || tp[2][0] > 0 || tp[3][0] > 0) {
                        double cx = (tp[0][0] + tp[1][0] + tp[2][0] + tp[3][0]) / 40.0;
                        double cy = (tp[0][1] + tp[1][1] + tp[2][1] + tp[3][1]) / 40.0;
                        pos.put("abxy", new JSONArray().put(Math.round(cx * 10.0) / 10.0).put(Math.round(cy * 10.0) / 10.0));
                    }
                    controls.put("positions", pos);
                }
                root.put("controls", controls);

                JSONObject hud = new JSONObject();
                hud.put("hud", kv.getOrDefault("hud", "1"));
                hud.put("hud_scale", parseInt(kv.get("hud_scale"), 100));
                hud.put("hud_opacity", parseInt(kv.get("hud_opacity"), 100));
                hud.put("show_fps", parseBool(kv.get("show_fps"), true));
                hud.put("pip", kv.getOrDefault("pip", "0"));
                hud.put("pip_size", parseInt(kv.get("pip_size"), 38));
                hud.put("speed", parseInt(kv.get("speed"), 100));
                hud.put("volume", parseInt(kv.get("volume"), 100));
                hud.put("auto_backup", parseBool(kv.get("auto_backup"), true));
                root.put("hud", hud);

                JSONObject language = new JSONObject();
                language.put("language", parseInt(kv.get("language"), 0));
                language.put("language_pack", kv.getOrDefault("language_pack", ""));
                root.put("language", language);

                root.put("cheats", parseInt(kv.get("cheats"), 0));

                JSONArray drivers = new JSONArray();
                File[] files = driversDir().listFiles();
                if (files != null) {
                    for (File df : files) {
                        if (df.isFile() && df.getName().endsWith(".so")) {
                            JSONObject d = new JSONObject();
                            d.put("value", df.getName());
                            d.put("label", df.getName());
                            drivers.put(d);
                        }
                    }
                }
                root.put("drivers", drivers);

                JSONArray texPacks = new JSONArray();
                File[] tpFiles = texturesDir().listFiles();
                if (tpFiles != null) {
                    for (File tp : tpFiles) {
                        if (tp.isDirectory()) {
                            JSONObject p = new JSONObject();
                            p.put("value", tp.getName());
                            p.put("label", tp.getName());
                            texPacks.put(p);
                        }
                    }
                }
                root.put("texPacks", texPacks);

                JSONObject dl = new JSONObject();
                dl.put("active", texPackDownloading);
                dl.put("progress", texPackProgress);
                dl.put("status", texPackStatus == null ? "" : texPackStatus);
                root.put("texPackDownload", dl);
                root.put("saveInfo", buildSaveInfo());
                return root.toString();
            } catch (Exception e) {
                return "{}";
            }
        }

        @JavascriptInterface
        public void saveSettings(String json) {
            try {
                JSONObject root = new JSONObject(json);
                Map<String, String> kv = readIni();

                if (root.has("video")) {
                    JSONObject v = root.getJSONObject("video");
                    kv.put("scale", String.valueOf(v.optInt("scale", 2)));
                    kv.put("tex_filter", String.valueOf(v.optInt("tex_filter", 0)));
                    kv.put("tex_pack", v.optString("tex_pack", ""));
                    kv.put("msaa", String.valueOf(v.optInt("msaa", 1)));
                    kv.put("aniso", String.valueOf(v.optInt("aniso", 1)));
                    kv.put("gpu_perf", String.valueOf(v.optInt("gpu_perf", 0)));
                    kv.put("fov", String.valueOf(v.optInt("fov", 100)));
                    kv.put("fill_screen", v.optBoolean("fill_screen", true) ? "1" : "0");
                    kv.put("widescreen", v.optBoolean("widescreen", true) ? "1" : "0");
                    kv.put("post_fx", String.valueOf(v.optInt("post_fx", 1)));
                    kv.put("smooth_alpha", v.optBoolean("smooth_alpha", true) ? "1" : "0");
                    kv.put("unlock_fps", v.optBoolean("unlock_fps", false) ? "1" : "0");
                    kv.put("fog_density", String.valueOf(v.optInt("fog_density", 100)));
                    kv.put("fog_color_mode", String.valueOf(v.optInt("fog_color_mode", 0)));
                    kv.put("fog_r", String.valueOf(v.optInt("fog_r", 255)));
                    kv.put("fog_g", String.valueOf(v.optInt("fog_g", 255)));
                    kv.put("fog_b", String.valueOf(v.optInt("fog_b", 255)));
                    kv.put("light_brightness", String.valueOf(v.optInt("light_brightness", 100)));
                    kv.put("light_ambient", String.valueOf(v.optInt("light_ambient", 100)));
                    kv.put("time_override", v.optBoolean("time_override", false) ? "1" : "0");
                    kv.put("time_of_day", String.valueOf(v.optInt("time_of_day", 720)));

                    String drv = v.optString("driver", "system");
                    if ("system".equals(drv) || drv.isEmpty()) {
                        prefs.edit()
                            .putBoolean(LauncherActivity.KEY_DRIVER_DISABLED, true)
                            .remove(LauncherActivity.KEY_DRIVER_LIB)
                            .putString(LauncherActivity.KEY_DRIVER_LABEL, "Sistema")
                            .apply();
                    } else {
                        String lbl = v.optString("customDriverName", drv);
                        prefs.edit()
                            .putBoolean(LauncherActivity.KEY_DRIVER_DISABLED, false)
                            .putString(LauncherActivity.KEY_DRIVER_LIB, drv)
                            .putString(LauncherActivity.KEY_DRIVER_LABEL, lbl)
                            .apply();
                    }
                }

                if (root.has("controls")) {
                    JSONObject c = root.getJSONObject("controls");
                    kv.put("touch_scale", String.valueOf(c.optInt("touch_scale", 100)));
                    kv.put("touch_opacity", String.valueOf(c.optInt("touch_opacity", 85)));
                    kv.put("free_camera", c.optBoolean("free_camera", true) ? "1" : "0");
                    kv.put("camera_invert_y", c.optBoolean("camera_invert_y", false) ? "1" : "0");
                    kv.put("aim_speed", String.valueOf(c.optInt("aim_speed", 100)));
                    boolean touchCustom = c.optBoolean("touch_custom", false);
                    if (touchCustom && c.has("positions")) {
                        JSONObject pos = c.getJSONObject("positions");
                        kv.put("touch_custom", "1");
                        savePosPair(kv, pos, "l", 4);
                        savePosPair(kv, pos, "zl", 5);
                        savePosPair(kv, pos, "r", 6);
                        savePosPair(kv, pos, "zr", 7);
                        savePosPair(kv, pos, "start", 8);
                        savePosPair(kv, pos, "select", 9);
                        savePosPair(kv, pos, "cpad", 10);
                        savePosPair(kv, pos, "cstick", 11);
                        savePosPair(kv, pos, "dpad", 12);
                        if (pos.has("abxy")) {
                            JSONArray arr = pos.getJSONArray("abxy");
                            int ncx = (int) Math.round(arr.optDouble(0, 86.0) * 10.0);
                            int ncy = (int) Math.round(arr.optDouble(1, 68.1) * 10.0);
                            // Exact offsets matching runtime/touch.cpp (2400x1080 canvas):
                            // A=(0,+175), B=(+140,0), X=(0,-175), Y=(-140,0) -> (0..1000)
                            int[][] defOff = { {0, 162}, {58, 0}, {0, -162}, {-58, 0} };
                            for (int i = 0; i < 4; i++) {
                                int px = Math.max(0, Math.min(1000, ncx + defOff[i][0]));
                                int py = Math.max(0, Math.min(1000, ncy + defOff[i][1]));
                                kv.put("touch_pos_" + i, px + "," + py);
                            }
                        }
                    } else if (c.has("touch_custom") && !touchCustom) {
                        kv.put("touch_custom", "0");
                    }
                }

                if (root.has("hud")) {
                    JSONObject h = root.getJSONObject("hud");
                    kv.put("hud", String.valueOf(h.optInt("hud", 1)));
                    kv.put("hud_scale", String.valueOf(h.optInt("hud_scale", 100)));
                    kv.put("hud_opacity", String.valueOf(h.optInt("hud_opacity", 100)));
                    kv.put("show_fps", h.optBoolean("show_fps", true) ? "1" : "0");
                    kv.put("pip", String.valueOf(h.optInt("pip", 0)));
                    kv.put("pip_size", String.valueOf(h.optInt("pip_size", 38)));
                    kv.put("speed", String.valueOf(h.optInt("speed", 100)));
                    kv.put("volume", String.valueOf(h.optInt("volume", 100)));
                    kv.put("auto_backup", h.optBoolean("auto_backup", true) ? "1" : "0");
                }

                if (root.has("language")) {
                    JSONObject l = root.getJSONObject("language");
                    int lang = l.optInt("language", 0);
                    if (lang < 0 || lang > 5) lang = 0;
                    kv.put("language", String.valueOf(lang));
                    if (l.has("language_pack") && !l.optString("language_pack", "").isEmpty()) {
                        kv.put("language_pack", l.optString("language_pack", ""));
                    }
                }

                if (root.has("cheats")) {
                    kv.put("cheats", String.valueOf(root.optInt("cheats", 0)));
                }

                writeIni(kv);
                MainActivity.pendingSettingsReload = true;
            } catch (Exception e) {
                runOnUiThread(() -> Toast.makeText(SettingsActivity.this, "Erro ao salvar", Toast.LENGTH_SHORT).show());
            }
        }

        @JavascriptInterface
        public void pickTexPack() {
            runOnUiThread(() -> {
                Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                i.addCategory(Intent.CATEGORY_OPENABLE);
                i.setType("*/*");
                startActivityForResult(i, REQ_PICK_TEXPACK);
            });
        }

        @JavascriptInterface
        public void downloadTexPack() {
            startTexPackDownload();
        }

        @JavascriptInterface
        public void cancelTexPackDownload() {
            texPackCancelRequested = true;
            notifyTexPackProgress(texPackProgress, "Cancelando...", texPackDownloading);
        }

        @JavascriptInterface
        public void pickDriver() {
            runOnUiThread(() -> {
                Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                i.addCategory(Intent.CATEGORY_OPENABLE);
                i.setType("*/*");
                startActivityForResult(i, REQ_PICK_DRIVER);
            });
        }

        @JavascriptInterface
        public void resetDriver() {
            prefs.edit()
                .putBoolean(LauncherActivity.KEY_DRIVER_DISABLED, true)
                .remove(LauncherActivity.KEY_DRIVER_LIB)
                .putString(LauncherActivity.KEY_DRIVER_LABEL, "Sistema")
                .apply();
        }

        @JavascriptInterface
        public boolean openInGameTouchEditor() {
            if (!MainActivity.isInGame) return false;
            MainActivity.requestTouchEditor = true;
            runOnUiThread(SettingsActivity.this::finish);
            return true;
        }

        @JavascriptInterface
        public boolean openInGameHudEditor() {
            if (!MainActivity.isInGame) return false;
            MainActivity.requestHudEditor = true;
            runOnUiThread(SettingsActivity.this::finish);
            return true;
        }

        @JavascriptInterface
        public void exportSave() {
            runOnUiThread(() -> {
                String ts = new SimpleDateFormat("yyyy-MM-dd_HHmm", Locale.US).format(new Date());
                Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT);
                i.addCategory(Intent.CATEGORY_OPENABLE);
                i.setType("application/zip");
                i.putExtra(Intent.EXTRA_TITLE, "mm3d_save_" + ts + ".zip");
                startActivityForResult(i, REQ_EXPORT_SAVE);
            });
        }

        @JavascriptInterface
        public void importSave() {
            runOnUiThread(() -> {
                Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                i.addCategory(Intent.CATEGORY_OPENABLE);
                i.setType("*/*");
                startActivityForResult(i, REQ_IMPORT_SAVE);
            });
        }

        @JavascriptInterface
        public boolean backupSaveLocal() {
            boolean ok = createLocalBackup("");
            runOnUiThread(() -> {
                if (webView != null) {
                    String safe = buildSaveSummary().replace("'", "");
                    webView.evaluateJavascript("window.onSaveUpdated && window.onSaveUpdated('" + safe + "');", null);
                }
                Toast.makeText(SettingsActivity.this,
                    ok ? "Backup salvo em /sdcard/MM3D/" + TITLE_ID + "/backups/" : "Nenhum save encontrado",
                    Toast.LENGTH_SHORT).show();
            });
            return ok;
        }

        @JavascriptInterface
        public void close() {
            runOnUiThread(SettingsActivity.this::finish);
        }
    }

    private static void notifyTexPackProgress(int progress, String status, boolean active) {
        texPackProgress = progress;
        texPackStatus = status;
        texPackDownloading = active;
        SettingsActivity inst = activeInstance.get();
        if (inst == null || inst.webView == null) return;
        final String safeStatus = status.replace("\\", "\\\\").replace("'", "\\'");
        inst.runOnUiThread(() -> {
            if (inst.webView != null) {
                inst.webView.evaluateJavascript(
                    "window.onTexPackDownloadProgress && window.onTexPackDownloadProgress("
                        + progress + ",'" + safeStatus + "'," + (active ? "true" : "false") + ");",
                    null);
            }
        });
    }

    private static HttpURLConnection openWithRedirects(String urlStr) throws Exception {
        String current = urlStr;
        for (int i = 0; i < 8; i++) {
            HttpURLConnection conn = (HttpURLConnection) new URL(current).openConnection();
            conn.setInstanceFollowRedirects(false);
            conn.setConnectTimeout(20000);
            conn.setReadTimeout(30000);
            conn.setRequestProperty("User-Agent", "MM3D-Recomp-Android");
            int code = conn.getResponseCode();
            if (code == HttpURLConnection.HTTP_MOVED_PERM
                || code == HttpURLConnection.HTTP_MOVED_TEMP
                || code == HttpURLConnection.HTTP_SEE_OTHER
                || code == 307 || code == 308) {
                String loc = conn.getHeaderField("Location");
                conn.disconnect();
                if (loc == null || loc.isEmpty()) throw new Exception("Redirect sem destino");
                current = loc;
                continue;
            }
            if (code < 200 || code >= 300) {
                conn.disconnect();
                throw new Exception("HTTP " + code);
            }
            return conn;
        }
        throw new Exception("Muitos redirecionamentos");
    }

    private void startTexPackDownload() {
        if (texPackDownloading) {
            notifyTexPackProgress(texPackProgress, texPackStatus, true);
            return;
        }
        texPackCancelRequested = false;
        texPackDownloading = true;
        final File dstBase = texturesDir();
        final File dstRoot = new File(dstBase, TEXPACK_DOWNLOAD_NAME);
        final File tmpZip = new File(dstBase, ".tmp_mm3d_hd_1080p.zip");
        final android.content.Context appCtx = getApplicationContext();
        final File iniFile = settingsFile();

        notifyTexPackProgress(0, "Conectando...", true);
        new Thread(() -> {
            HttpURLConnection conn = null;
            try {
                conn = openWithRedirects(TEXPACK_DOWNLOAD_URL);
                long total = conn.getContentLengthLong();
                try (InputStream in = conn.getInputStream();
                     OutputStream out = new FileOutputStream(tmpZip)) {
                    byte[] buf = new byte[64 * 1024];
                    long done = 0;
                    int lastPct = -1;
                    long lastUi = 0;
                    int n;
                    while ((n = in.read(buf)) > 0) {
                        if (texPackCancelRequested) {
                            throw new InterruptedException("Cancelado");
                        }
                        out.write(buf, 0, n);
                        done += n;
                        long now = System.currentTimeMillis();
                        int pct = total > 0 ? (int) Math.min(99, (done * 100L) / total) : 0;
                        if (pct != lastPct || now - lastUi > 400) {
                            lastPct = pct;
                            lastUi = now;
                            String mbDone = String.format(java.util.Locale.US, "%.1f", done / (1024.0 * 1024.0));
                            String msg = total > 0
                                ? "Baixando: " + mbDone + " / " + String.format(java.util.Locale.US, "%.1f", total / (1024.0 * 1024.0)) + " MB (" + pct + "%)"
                                : "Baixando: " + mbDone + " MB";
                            notifyTexPackProgress(pct, msg, true);
                        }
                    }
                }
                conn.disconnect();
                conn = null;

                if (texPackCancelRequested) throw new InterruptedException("Cancelado");

                notifyTexPackProgress(100, "Extraindo texturas...", true);
                if (!dstRoot.exists()) dstRoot.mkdirs();
                int extracted = 0;
                long lastUi = 0;
                try (ZipInputStream zis = new ZipInputStream(new FileInputStream(tmpZip))) {
                    ZipEntry e;
                    byte[] buf = new byte[64 * 1024];
                    while ((e = zis.getNextEntry()) != null) {
                        if (texPackCancelRequested) throw new InterruptedException("Cancelado");
                        if (e.isDirectory()) continue;
                        String entryName = e.getName().replace('\\', '/');
                        if (entryName.contains("..")) continue;
                        String lower = entryName.toLowerCase();
                        if (!lower.endsWith(".png") && !lower.endsWith(".json")) continue;
                        File outFile = new File(dstRoot, entryName);
                        File parent = outFile.getParentFile();
                        if (parent != null && !parent.exists()) parent.mkdirs();
                        try (OutputStream out = new FileOutputStream(outFile)) {
                            int n;
                            while ((n = zis.read(buf)) > 0) out.write(buf, 0, n);
                        }
                        extracted++;
                        long now = System.currentTimeMillis();
                        if (now - lastUi > 350) {
                            lastUi = now;
                            notifyTexPackProgress(100, "Extraindo: " + extracted + " arquivos...", true);
                        }
                    }
                }
                tmpZip.delete();

                if (extracted > 0) {
                    Map<String, String> kv = new LinkedHashMap<>();
                    if (iniFile.isFile()) {
                        try (BufferedReader br = new BufferedReader(new InputStreamReader(new FileInputStream(iniFile), StandardCharsets.UTF_8))) {
                            String line;
                            while ((line = br.readLine()) != null) {
                                line = line.trim();
                                if (line.isEmpty() || line.startsWith("#")) continue;
                                int eq = line.indexOf('=');
                                if (eq > 0) kv.put(line.substring(0, eq).trim(), line.substring(eq + 1).trim());
                            }
                        } catch (Exception ignored) {}
                    }
                    kv.put("tex_pack", TEXPACK_DOWNLOAD_NAME);
                    StringBuilder sb = new StringBuilder("# written by settings UI\n");
                    for (Map.Entry<String, String> me : kv.entrySet()) {
                        sb.append(me.getKey()).append('=').append(me.getValue()).append('\n');
                    }
                    try (OutputStream out = new FileOutputStream(iniFile)) {
                        out.write(sb.toString().getBytes(StandardCharsets.UTF_8));
                    } catch (Exception ignored) {}

                    final int count = extracted;
                    notifyTexPackProgress(100, "Concluído (" + count + " arquivos)!", false);
                    SettingsActivity inst = activeInstance.get();
                    if (inst != null) {
                        inst.runOnUiThread(() -> {
                            if (inst.webView != null) {
                                inst.webView.evaluateJavascript("window.onTexPackUpdated('" + TEXPACK_DOWNLOAD_NAME + "');", null);
                            }
                            Toast.makeText(inst, "Texturas HD instaladas (" + count + " arquivos)", Toast.LENGTH_LONG).show();
                        });
                    } else {
                        new android.os.Handler(android.os.Looper.getMainLooper()).post(() ->
                            Toast.makeText(appCtx, "Texturas HD instaladas (" + count + " arquivos)", Toast.LENGTH_LONG).show());
                    }
                } else {
                    notifyTexPackProgress(0, "Erro: nenhum arquivo .png encontrado no .zip", false);
                }
            } catch (InterruptedException ie) {
                tmpZip.delete();
                notifyTexPackProgress(0, "Download cancelado", false);
            } catch (Exception ex) {
                tmpZip.delete();
                String err = ex.getMessage() != null ? ex.getMessage() : "falha na conexão";
                notifyTexPackProgress(0, "Erro ao baixar: " + err, false);
            } finally {
                if (conn != null) conn.disconnect();
            }
        }, "texpack-downloader").start();
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        activeInstance = new WeakReference<>(this);
        setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
        applyImmersiveFullscreen();
        prefs = getSharedPreferences(LauncherActivity.PREFS_NAME, MODE_PRIVATE);

        webView = new WebView(this);
        webView.setBackgroundColor(0xFF0B0D11);
        WebSettings ws = webView.getSettings();
        ws.setJavaScriptEnabled(true);
        ws.setDomStorageEnabled(true);
        ws.setAllowFileAccess(true);
        webView.setWebViewClient(new WebViewClient());
        webView.addJavascriptInterface(new Bridge(), "AndroidBridge");
        setContentView(webView);
        webView.loadUrl("file:///android_asset/settings.html");
    }

    @Override
    protected void onResume() {
        super.onResume();
        activeInstance = new WeakReference<>(this);
        // Mantém a rotação baseada no sensor do aparelho (landscape) ao voltar do app em segundo plano
        setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
        applyImmersiveFullscreen();
    }

    @Override
    protected void onDestroy() {
        if (activeInstance.get() == this) activeInstance.clear();
        super.onDestroy();
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) applyImmersiveFullscreen();
    }

    private String queryName(Uri uri) {
        try (Cursor c = getContentResolver().query(uri, null, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                int idx = c.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                if (idx >= 0) return c.getString(idx);
            }
        } catch (Exception ignored) {}
        return "driver.so";
    }

    private static long folderSize(File dir) {
        if (dir == null || !dir.exists()) return 0;
        if (dir.isFile()) return dir.length();
        long sum = 0;
        File[] children = dir.listFiles();
        if (children != null) {
            for (File c : children) sum += folderSize(c);
        }
        return sum;
    }

    private static long newestMtime(File dir) {
        if (dir == null || !dir.exists()) return 0;
        if (dir.isFile()) return dir.lastModified();
        long m = 0;
        File[] children = dir.listFiles();
        if (children != null) {
            for (File c : children) m = Math.max(m, newestMtime(c));
        }
        return m;
    }

    private static void copyRecursive(File src, File dst) throws Exception {
        if (!src.exists()) return;
        if (src.isDirectory()) {
            if (!dst.exists()) dst.mkdirs();
            File[] files = src.listFiles();
            if (files != null) {
                for (File f : files) copyRecursive(f, new File(dst, f.getName()));
            }
        } else {
            File p = dst.getParentFile();
            if (p != null && !p.exists()) p.mkdirs();
            try (InputStream in = new FileInputStream(src); OutputStream out = new FileOutputStream(dst)) {
                byte[] buf = new byte[32 * 1024];
                int n;
                while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
            }
        }
    }

    private static void deleteRecursive(File f) {
        if (f == null || !f.exists()) return;
        if (f.isDirectory()) {
            File[] files = f.listFiles();
            if (files != null) {
                for (File c : files) deleteRecursive(c);
            }
        }
        f.delete();
    }

    private static void zipDir(File root, String prefix, ZipOutputStream zos) throws Exception {
        if (!root.exists()) return;
        if (root.isFile()) {
            zos.putNextEntry(new ZipEntry(prefix));
            try (InputStream in = new FileInputStream(root)) {
                byte[] buf = new byte[32 * 1024];
                int n;
                while ((n = in.read(buf)) > 0) zos.write(buf, 0, n);
            }
            zos.closeEntry();
            return;
        }
        File[] files = root.listFiles();
        if (files != null) {
            for (File f : files) {
                String entry = prefix.isEmpty() ? f.getName() : prefix + "/" + f.getName();
                zipDir(f, entry, zos);
            }
        }
    }

    private String buildSaveSummary() {
        File dir = saveGameDir();
        long bytes = folderSize(new File(dir, "savedata")) + folderSize(new File(dir, "extdata"));
        if (bytes == 0) return "Nenhum save encontrado ainda";
        long newest = Math.max(newestMtime(new File(dir, "savedata")), newestMtime(new File(dir, "extdata")));
        String when = newest > 0 ? new SimpleDateFormat("dd/MM/yyyy HH:mm", Locale.getDefault()).format(new Date(newest)) : "";
        long kb = (bytes + 1023) / 1024;
        return kb + " KB" + (when.isEmpty() ? "" : " · " + when);
    }

    private JSONObject buildSaveInfo() {
        JSONObject o = new JSONObject();
        try {
            File dir = saveGameDir();
            long bytes = folderSize(new File(dir, "savedata")) + folderSize(new File(dir, "extdata"));
            o.put("exists", bytes > 0);
            o.put("summary", buildSaveSummary());
        } catch (Exception ignored) {}
        return o;
    }

    private boolean createLocalBackup(String suffix) {
        File dir = saveGameDir();
        File savedata = new File(dir, "savedata");
        File extdata = new File(dir, "extdata");
        if (folderSize(savedata) == 0 && !extdata.exists()) return false;
        String ts = new SimpleDateFormat("yyyy-MM-dd HH.mm.ss", Locale.US).format(new Date());
        File dst = new File(new File(dir, "backups"), ts + suffix);
        try {
            if (savedata.exists()) copyRecursive(savedata, new File(dst, "savedata"));
            if (extdata.exists()) copyRecursive(extdata, new File(dst, "extdata"));
            File fmt = new File(dir, "savedata.format");
            if (fmt.isFile()) copyRecursive(fmt, new File(dst, "savedata.format"));
            return true;
        } catch (Exception e) {
            return false;
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (resultCode != RESULT_OK || data == null || data.getData() == null) return;
        if (requestCode == REQ_EXPORT_SAVE) {
            final Uri uri = data.getData();
            final File dir = saveGameDir();
            new Thread(() -> {
                File savedata = new File(dir, "savedata");
                File extdata = new File(dir, "extdata");
                if (folderSize(savedata) == 0 && !extdata.exists()) {
                    runOnUiThread(() -> Toast.makeText(this, "Nenhum save para exportar", Toast.LENGTH_LONG).show());
                    return;
                }
                try (OutputStream os = getContentResolver().openOutputStream(uri);
                     ZipOutputStream zos = new ZipOutputStream(os)) {
                    if (savedata.exists()) zipDir(savedata, "savedata", zos);
                    if (extdata.exists()) zipDir(extdata, "extdata", zos);
                    File fmt = new File(dir, "savedata.format");
                    if (fmt.isFile()) zipDir(fmt, "savedata.format", zos);
                    runOnUiThread(() -> Toast.makeText(this, "Save exportado com sucesso!", Toast.LENGTH_LONG).show());
                } catch (Exception ex) {
                    runOnUiThread(() -> Toast.makeText(this, "Erro ao exportar save", Toast.LENGTH_LONG).show());
                }
            }).start();
            return;
        }
        if (requestCode == REQ_IMPORT_SAVE) {
            final Uri uri = data.getData();
            final String name = queryName(uri);
            final File dir = saveGameDir();
            new Thread(() -> {
                createLocalBackup(" before import");
                try {
                    if (name.toLowerCase(Locale.US).endsWith(".zip")) {
                        int count = 0;
                        try (InputStream in = getContentResolver().openInputStream(uri);
                             ZipInputStream zis = new ZipInputStream(in)) {
                            File savedata = new File(dir, "savedata");
                            File extdata = new File(dir, "extdata");
                            deleteRecursive(savedata);
                            deleteRecursive(extdata);
                            ZipEntry e;
                            byte[] buf = new byte[32 * 1024];
                            while ((e = zis.getNextEntry()) != null) {
                                if (e.isDirectory()) continue;
                                String entryName = e.getName().replace('\\', '/');
                                if (entryName.contains("..")) continue;
                                if (!entryName.startsWith("savedata/") && !entryName.startsWith("extdata/")
                                    && !entryName.equals("savedata.format")) continue;
                                File outFile = new File(dir, entryName);
                                File parent = outFile.getParentFile();
                                if (parent != null && !parent.exists()) parent.mkdirs();
                                try (OutputStream out = new FileOutputStream(outFile)) {
                                    int n;
                                    while ((n = zis.read(buf)) > 0) out.write(buf, 0, n);
                                }
                                count++;
                            }
                        }
                        if (count == 0) {
                            runOnUiThread(() -> Toast.makeText(this, "Nenhum save válido encontrado no .zip", Toast.LENGTH_LONG).show());
                            return;
                        }
                    } else if (name.toLowerCase(Locale.US).endsWith(".bin")) {
                        File savedata = new File(dir, "savedata");
                        if (!savedata.exists()) savedata.mkdirs();
                        File outFile = new File(savedata, "save0.bin");
                        try (InputStream in = getContentResolver().openInputStream(uri);
                             OutputStream out = new FileOutputStream(outFile)) {
                            byte[] buf = new byte[32 * 1024];
                            int n;
                            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
                        }
                    } else {
                        runOnUiThread(() -> Toast.makeText(this, "Selecione um arquivo .zip ou save0.bin", Toast.LENGTH_LONG).show());
                        return;
                    }
                    final String safe = buildSaveSummary().replace("'", "");
                    runOnUiThread(() -> {
                        if (webView != null) {
                            webView.evaluateJavascript("window.onSaveUpdated && window.onSaveUpdated('" + safe + "');", null);
                        }
                        Toast.makeText(this, "Save carregado! Reinicie o jogo para aplicar.", Toast.LENGTH_LONG).show();
                    });
                } catch (Exception ex) {
                    runOnUiThread(() -> Toast.makeText(this, "Erro ao importar save", Toast.LENGTH_LONG).show());
                }
            }).start();
            return;
        }
        if (requestCode == REQ_PICK_TEXPACK) {
            final Uri uri = data.getData();
            final String name = queryName(uri);
            if (!name.toLowerCase().endsWith(".zip")) {
                Toast.makeText(this, "Selecione um arquivo .zip do pacote de texturas", Toast.LENGTH_LONG).show();
                return;
            }
            String baseName = name.substring(0, name.length() - 4).trim();
            if (baseName.isEmpty()) baseName = "custom_pack";
            final String packName = baseName;
            final File dstRoot = new File(texturesDir(), packName);
            Toast.makeText(this, "Extraindo pacote de texturas...", Toast.LENGTH_SHORT).show();
            new Thread(() -> {
                int pngCount = 0;
                try (InputStream in = getContentResolver().openInputStream(uri)) {
                    if (in == null) return;
                    if (!dstRoot.exists()) dstRoot.mkdirs();
                    try (ZipInputStream zis = new ZipInputStream(in)) {
                        ZipEntry e;
                        byte[] buf = new byte[64 * 1024];
                        while ((e = zis.getNextEntry()) != null) {
                            if (e.isDirectory()) continue;
                            String entryName = e.getName().replace('\\', '/');
                            if (entryName.contains("..")) continue;
                            String lower = entryName.toLowerCase();
                            if (!lower.endsWith(".png") && !lower.endsWith(".json")) continue;
                            File outFile = new File(dstRoot, entryName);
                            File parent = outFile.getParentFile();
                            if (parent != null && !parent.exists()) parent.mkdirs();
                            try (OutputStream out = new FileOutputStream(outFile)) {
                                int n;
                                while ((n = zis.read(buf)) > 0) out.write(buf, 0, n);
                            }
                            pngCount++;
                        }
                    }
                } catch (Exception ex) {
                    runOnUiThread(() -> Toast.makeText(this, "Erro ao extrair pacote", Toast.LENGTH_LONG).show());
                    return;
                }
                final int count = pngCount;
                if (count > 0) {
                    Map<String, String> kv = readIni();
                    kv.put("tex_pack", packName);
                    writeIni(kv);
                MainActivity.pendingSettingsReload = true;
                    final String safe = packName.replace("'", "");
                    runOnUiThread(() -> {
                        webView.evaluateJavascript("window.onTexPackUpdated('" + safe + "');", null);
                        Toast.makeText(this, "Pacote carregado (" + count + " PNGs)", Toast.LENGTH_LONG).show();
                    });
                } else {
                    runOnUiThread(() -> Toast.makeText(this, "Nenhum .png encontrado no .zip", Toast.LENGTH_LONG).show());
                }
            }).start();
            return;
        }
        if (requestCode != REQ_PICK_DRIVER) return;
        Uri uri = data.getData();
        String name = queryName(uri);
        File dstDir = driversDir();
        String installedName = null;
        try (InputStream in = getContentResolver().openInputStream(uri)) {
            if (in == null) return;
            if (name.toLowerCase().endsWith(".zip")) {
                try (ZipInputStream zis = new ZipInputStream(in)) {
                    ZipEntry e;
                    while ((e = zis.getNextEntry()) != null) {
                        if (!e.isDirectory() && e.getName().endsWith(".so")) {
                            String outName = new File(e.getName()).getName();
                            File outFile = new File(dstDir, outName);
                            try (OutputStream out = new FileOutputStream(outFile)) {
                                byte[] buf = new byte[32 * 1024];
                                int n;
                                while ((n = zis.read(buf)) > 0) out.write(buf, 0, n);
                            }
                            outFile.setReadable(true, true);
                            outFile.setExecutable(true, true);
                            installedName = outName;
                            break;
                        }
                    }
                }
            } else if (name.toLowerCase().endsWith(".so")) {
                File outFile = new File(dstDir, name);
                try (OutputStream out = new FileOutputStream(outFile)) {
                    byte[] buf = new byte[32 * 1024];
                    int n;
                    while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
                }
                outFile.setReadable(true, true);
                outFile.setExecutable(true, true);
                installedName = name;
            }
        } catch (Exception e) {
            Toast.makeText(this, "Erro ao instalar driver", Toast.LENGTH_SHORT).show();
            return;
        }
        if (installedName != null) {
            prefs.edit()
                .putBoolean(LauncherActivity.KEY_DRIVER_DISABLED, false)
                .putString(LauncherActivity.KEY_DRIVER_LIB, installedName)
                .putString(LauncherActivity.KEY_DRIVER_LABEL, installedName)
                .apply();
            final String safe = installedName.replace("'", "");
            webView.evaluateJavascript("window.onDriverUpdated('" + safe + "','" + safe + "');", null);
        } else {
            Toast.makeText(this, "Nenhum .so encontrado no arquivo", Toast.LENGTH_SHORT).show();
        }
    }
}
