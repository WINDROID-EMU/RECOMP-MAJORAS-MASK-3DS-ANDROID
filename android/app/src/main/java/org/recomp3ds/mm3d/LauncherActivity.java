package org.recomp3ds.mm3d;

import android.app.Activity;
import android.content.Intent;
import android.content.SharedPreferences;
import android.database.Cursor;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.provider.DocumentsContract;
import android.provider.OpenableColumns;
import android.provider.Settings;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

public class LauncherActivity extends Activity {
    public static final String PREFS_NAME = "mm3d_prefs";
    public static final String KEY_DRIVER_LIB = "turnip_driver_lib";
    public static final String KEY_DRIVER_DISABLED = "turnip_driver_disabled";
    public static final String KEY_DRIVER_LABEL = "turnip_driver_label";

    private static final int REQ_PICK_DRIVER = 1001;
    private static final int REQ_PICK_GAME_DIR = 1002;
    private static final int REQ_MANAGE_STORAGE = 1003;

    private TextView statusGame;
    private TextView statusDriver;
    private TextView statusShaders;
    private TextView statusPerm;
    private Button btnPerm;
    private SharedPreferences prefs;

    private int dp(int v) {
        return (int) TypedValue.applyDimension(
            TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics());
    }

    private GradientDrawable roundRect(int color, int radiusDp, int strokeColor, int strokeDp) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(color);
        d.setCornerRadius(dp(radiusDp));
        if (strokeDp > 0) d.setStroke(dp(strokeDp), strokeColor);
        return d;
    }

    private Button makeButton(String label, int bgColor, int textColor) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextColor(textColor);
        b.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        b.setTypeface(Typeface.DEFAULT_BOLD);
        b.setBackground(roundRect(bgColor, 10, 0x33FFFFFF, 1));
        b.setPadding(dp(16), dp(10), dp(16), dp(10));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = dp(8);
        b.setLayoutParams(lp);
        return b;
    }

    private TextView makeStatusLine() {
        TextView tv = new TextView(this);
        tv.setTextColor(0xFFEEE8F5);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        tv.setPadding(0, dp(2), 0, dp(2));
        return tv;
    }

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
                android.view.WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        }
    }

    public static int extractBundledShaders(android.content.Context ctx) {
        int copied = 0;
        try {
            android.content.res.AssetManager am = ctx.getAssets();
            File baseDst = new File(ctx.getFilesDir(), "shadercache");
            if (!baseDst.exists()) baseDst.mkdirs();
            String[] rootItems = am.list("shadercache");
            if (rootItems != null) {
                for (String name : rootItems) {
                    if (name.endsWith(".bin") || name.endsWith(".vkpc")) {
                        File dst = new File(baseDst, name);
                        if (!dst.exists() || dst.length() == 0) {
                            try (InputStream in = am.open("shadercache/" + name);
                                 OutputStream out = new FileOutputStream(dst)) {
                                byte[] buf = new byte[32 * 1024];
                                int n;
                                while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
                                copied++;
                            }
                        }
                    }
                }
            }
            File spvDst = new File(baseDst, "spv");
            if (!spvDst.exists()) spvDst.mkdirs();
            String[] spvItems = am.list("shadercache/spv");
            if (spvItems != null) {
                for (String name : spvItems) {
                    if (!name.endsWith(".spv")) continue;
                    File dst = new File(spvDst, name);
                    if (!dst.exists() || dst.length() == 0) {
                        try (InputStream in = am.open("shadercache/spv/" + name);
                             OutputStream out = new FileOutputStream(dst)) {
                            byte[] buf = new byte[32 * 1024];
                            int n;
                            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
                            copied++;
                        }
                    }
                }
            }
        } catch (Exception ignored) {}
        return copied;
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setRequestedOrientation(android.content.pm.ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
        applyImmersiveFullscreen();
        extractBundledShaders(this);
        prefs = getSharedPreferences(PREFS_NAME, MODE_PRIVATE);

        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(0xFF8C49B8);

        // Uploaded Majora's Mask hero banner background
        ImageView banner = new ImageView(this);
        banner.setImageResource(R.drawable.mm3d_banner);
        banner.setScaleType(ImageView.ScaleType.CENTER_CROP);
        root.addView(banner, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        // Subtle dark scrim on the right panel for crisp readability
        View scrim = new View(this);
        GradientDrawable grad = new GradientDrawable(
            GradientDrawable.Orientation.LEFT_RIGHT,
            new int[] { 0x15140C1E, 0x77140C1E, 0xD8140C1E });
        scrim.setBackground(grad);
        root.addView(scrim, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        // Bottom-left title pill
        LinearLayout titleBox = new LinearLayout(this);
        titleBox.setOrientation(LinearLayout.VERTICAL);
        titleBox.setPadding(dp(24), dp(16), dp(24), dp(20));
        TextView badge = new TextView(this);
        badge.setText("ARM64 NATIVE • 3DSRECOMP");
        badge.setTextColor(0xFFE9D5FF);
        badge.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        badge.setTypeface(Typeface.DEFAULT_BOLD);
        TextView sub = new TextView(this);
        sub.setText("Moto G100 • Adreno 650 / Turnip");
        sub.setTextColor(0xCCFFFFFF);
        sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        titleBox.addView(badge);
        titleBox.addView(sub);
        FrameLayout.LayoutParams tlp = new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.BOTTOM | Gravity.START);
        root.addView(titleBox, tlp);

        // Right floating control card
        ScrollView scroll = new ScrollView(this);
        scroll.setVerticalScrollBarEnabled(false);
        FrameLayout.LayoutParams slp = new FrameLayout.LayoutParams(
            dp(320), ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.END | Gravity.CENTER_VERTICAL);
        slp.rightMargin = dp(20);
        slp.topMargin = dp(12);
        slp.bottomMargin = dp(12);

        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(roundRect(0xD41B1126, 16, 0x55C084FC, 1));
        card.setPadding(dp(16), dp(16), dp(16), dp(12));

        TextView cardTitle = new TextView(this);
        cardTitle.setText("Majora's Mask 3D");
        cardTitle.setTextColor(Color.WHITE);
        cardTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 18);
        cardTitle.setTypeface(Typeface.DEFAULT_BOLD);
        card.addView(cardTitle);

        LinearLayout statusBox = new LinearLayout(this);
        statusBox.setOrientation(LinearLayout.VERTICAL);
        statusBox.setBackground(roundRect(0x66000000, 10, 0x22FFFFFF, 1));
        statusBox.setPadding(dp(10), dp(8), dp(10), dp(8));
        LinearLayout.LayoutParams stlp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        stlp.topMargin = dp(10);
        stlp.bottomMargin = dp(12);
        statusBox.setLayoutParams(stlp);

        statusGame = makeStatusLine();
        statusDriver = makeStatusLine();
        statusShaders = makeStatusLine();
        statusPerm = makeStatusLine();
        statusBox.addView(statusGame);
        statusBox.addView(statusDriver);
        statusBox.addView(statusShaders);
        statusBox.addView(statusPerm);
        card.addView(statusBox);

        Button btnPlay = makeButton("▶  JOGAR", 0xFF9333EA, Color.WHITE);
        btnPlay.setOnClickListener(v -> launchGame());
        card.addView(btnPlay);

        Button btnDriver = makeButton("Driver Turnip (.zip / .so)", 0xFF312144, Color.WHITE);
        btnDriver.setOnClickListener(v -> pickDriverFile());
        card.addView(btnDriver);

        Button btnGame = makeButton("Carregar Pasta do Jogo", 0xFF312144, Color.WHITE);
        btnGame.setOnClickListener(v -> pickGameFolder());
        card.addView(btnGame);

        btnPerm = makeButton("Permitir Gerenciar Arquivos", 0xFF4B2E6B, Color.WHITE);
        btnPerm.setOnClickListener(v -> requestManageStorage());
        card.addView(btnPerm);

        Button btnResetDriver = makeButton("Usar Driver Vulkan do Sistema", 0xFF241833, 0xFFD8CBE8);
        btnResetDriver.setOnClickListener(v -> {
            prefs.edit()
                .putBoolean(KEY_DRIVER_DISABLED, true)
                .remove(KEY_DRIVER_LIB)
                .putString(KEY_DRIVER_LABEL, "Sistema (fallback software)")
                .apply();
            refreshStatus();
            Toast.makeText(this, "Driver customizado desativado", Toast.LENGTH_SHORT).show();
        });
        card.addView(btnResetDriver);

        scroll.addView(card);
        root.addView(scroll, slp);
        setContentView(root);

        refreshStatus();
    }

    @Override
    protected void onResume() {
        super.onResume();
        applyImmersiveFullscreen();
        refreshStatus();
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) applyImmersiveFullscreen();
    }

    private boolean hasAllFilesPermission() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            return Environment.isExternalStorageManager();
        }
        return true;
    }

    private File gameDir() {
        File ext = getExternalFilesDir(null);
        return new File(ext != null ? ext : getFilesDir(), "game");
    }

    private void refreshStatus() {
        File g = gameDir();
        boolean hasGame = new File(g, "exheader.bin").isFile() && new File(g, "code.bin").isFile();
        statusGame.setText("ROM: " + (hasGame ? "OK (data/mm3d)" : "Não encontrada"));

        boolean disabled = prefs.getBoolean(KEY_DRIVER_DISABLED, false);
        String lib = prefs.getString(KEY_DRIVER_LIB, "");
        String label = prefs.getString(KEY_DRIVER_LABEL, "");
        if (disabled) {
            statusDriver.setText("GPU: " + (label.isEmpty() ? "Sistema" : label));
        } else if (!lib.isEmpty()) {
            statusDriver.setText("GPU: " + (label.isEmpty() ? lib : label));
        } else {
            File ext = getExternalFilesDir(null);
            boolean hasAny = false;
            if (ext != null) {
                File[] list = new File(ext, "drivers").listFiles();
                if (list != null) {
                    for (File f : list) {
                        if (f.getName().endsWith(".so")) {
                            statusDriver.setText("GPU: " + f.getName());
                            hasAny = true;
                            break;
                        }
                    }
                }
            }
            if (!hasAny) statusDriver.setText("GPU: Nenhum Turnip (sistema)");
        }

        boolean hasPipelines = new File(g, "pipelines.bin").isFile();
        File spvDir = new File(getFilesDir(), "shadercache/spv");
        int spvCount = (spvDir.isDirectory() && spvDir.list() != null) ? spvDir.list().length : 0;
        statusShaders.setText("Shaders: " + (hasPipelines ? "pipelines.bin OK" : "sem pipelines.bin")
            + " • " + spvCount + " SPV");

        boolean perm = hasAllFilesPermission();
        statusPerm.setText("Arquivos: " + (perm ? "Permissão concedida" : "Permissão pendente"));
        btnPerm.setVisibility(perm ? View.GONE : View.VISIBLE);
    }

    private void requestManageStorage() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            try {
                Intent i = new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION);
                i.setData(Uri.parse("package:" + getPackageName()));
                startActivityForResult(i, REQ_MANAGE_STORAGE);
            } catch (Exception e) {
                startActivityForResult(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION), REQ_MANAGE_STORAGE);
            }
        }
    }

    private void pickDriverFile() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        i.putExtra(Intent.EXTRA_MIME_TYPES, new String[] { "application/zip", "application/octet-stream", "*/*" });
        startActivityForResult(i, REQ_PICK_DRIVER);
    }

    private void pickGameFolder() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
        startActivityForResult(i, REQ_PICK_GAME_DIR);
    }

    private String queryDisplayName(Uri uri) {
        try (Cursor c = getContentResolver().query(uri, new String[] { OpenableColumns.DISPLAY_NAME }, null, null, null)) {
            if (c != null && c.moveToFirst()) return c.getString(0);
        } catch (Exception ignored) {}
        return "driver";
    }

    private void copyStream(InputStream in, File dst) throws Exception {
        File parent = dst.getParentFile();
        if (parent != null && !parent.exists()) parent.mkdirs();
        try (OutputStream out = new FileOutputStream(dst)) {
            byte[] buf = new byte[64 * 1024];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
        }
    }

    private void installDriverFromUri(Uri uri) {
        String name = queryDisplayName(uri);
        File internalDrivers = new File(getFilesDir(), "drivers");
        if (!internalDrivers.exists()) internalDrivers.mkdirs();
        File ext = getExternalFilesDir(null);
        File extDrivers = ext != null ? new File(ext, "drivers") : null;
        if (extDrivers != null && !extDrivers.exists()) extDrivers.mkdirs();

        new Thread(() -> {
            try {
                String installedLib = null;
                if (name.toLowerCase().endsWith(".zip")) {
                    try (InputStream raw = getContentResolver().openInputStream(uri);
                         ZipInputStream zin = new ZipInputStream(raw)) {
                        ZipEntry ze;
                        while ((ze = zin.getNextEntry()) != null) {
                            String en = new File(ze.getName()).getName();
                            if (!ze.isDirectory() && en.endsWith(".so")) {
                                File dst = new File(internalDrivers, en);
                                copyStream(zin, dst);
                                dst.setReadable(true, true);
                                dst.setExecutable(true, true);
                                installedLib = en;
                            }
                            zin.closeEntry();
                        }
                    }
                } else if (name.toLowerCase().endsWith(".so")) {
                    File dst = new File(internalDrivers, name);
                    try (InputStream raw = getContentResolver().openInputStream(uri)) {
                        copyStream(raw, dst);
                    }
                    dst.setReadable(true, true);
                    dst.setExecutable(true, true);
                    installedLib = name;
                } else {
                    runOnUiThread(() -> Toast.makeText(this, "Selecione um arquivo .zip ou .so do Turnip", Toast.LENGTH_LONG).show());
                    return;
                }

                if (installedLib != null) {
                    String finalLib = installedLib;
                    String label = name.toLowerCase().endsWith(".zip") ? name.substring(0, name.length() - 4) : finalLib;
                    prefs.edit()
                        .putBoolean(KEY_DRIVER_DISABLED, false)
                        .putString(KEY_DRIVER_LIB, finalLib)
                        .putString(KEY_DRIVER_LABEL, label)
                        .apply();
                    runOnUiThread(() -> {
                        refreshStatus();
                        Toast.makeText(this, "Driver instalado: " + label, Toast.LENGTH_LONG).show();
                    });
                } else {
                    runOnUiThread(() -> Toast.makeText(this, "Nenhum .so encontrado no arquivo", Toast.LENGTH_LONG).show());
                }
            } catch (Exception e) {
                runOnUiThread(() -> Toast.makeText(this, "Erro ao importar driver: " + e.getMessage(), Toast.LENGTH_LONG).show());
            }
        }).start();
    }

    private void importGameTree(Uri treeUri) {
        Toast.makeText(this, "Importando arquivos do jogo...", Toast.LENGTH_SHORT).show();
        File dstDir = gameDir();
        if (!dstDir.exists()) dstDir.mkdirs();

        new Thread(() -> {
            int copied = 0;
            try {
                String rootDocId = DocumentsContract.getTreeDocumentId(treeUri);
                Uri childrenUri = DocumentsContract.buildChildDocumentsUriUsingTree(treeUri, rootDocId);
                try (Cursor c = getContentResolver().query(
                    childrenUri,
                    new String[] { DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                                   DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                                   DocumentsContract.Document.COLUMN_MIME_TYPE },
                    null, null, null)) {
                    while (c != null && c.moveToNext()) {
                        String docId = c.getString(0);
                        String display = c.getString(1);
                        String mime = c.getString(2);
                        if (DocumentsContract.Document.MIME_TYPE_DIR.equals(mime)) continue;
                        Uri child = DocumentsContract.buildDocumentUriUsingTree(treeUri, docId);
                        try (InputStream in = getContentResolver().openInputStream(child)) {
                            copyStream(in, new File(dstDir, display));
                            copied++;
                        }
                    }
                }
                int finalCopied = copied;
                runOnUiThread(() -> {
                    refreshStatus();
                    Toast.makeText(this, finalCopied + " arquivos importados para game/", Toast.LENGTH_LONG).show();
                });
            } catch (Exception e) {
                runOnUiThread(() -> Toast.makeText(this, "Erro ao importar pasta: " + e.getMessage(), Toast.LENGTH_LONG).show());
            }
        }).start();
    }

    @Override
    protected void onActivityResult(int req, int res, Intent data) {
        super.onActivityResult(req, res, data);
        if (req == REQ_PICK_DRIVER && res == RESULT_OK && data != null && data.getData() != null) {
            installDriverFromUri(data.getData());
        } else if (req == REQ_PICK_GAME_DIR && res == RESULT_OK && data != null && data.getData() != null) {
            importGameTree(data.getData());
        } else if (req == REQ_MANAGE_STORAGE) {
            refreshStatus();
        }
    }

    private void launchGame() {
        File g = gameDir();
        if (!new File(g, "exheader.bin").isFile() || !new File(g, "code.bin").isFile()) {
            Toast.makeText(this, "Dados do jogo não encontrados! Use 'Carregar Pasta do Jogo'.", Toast.LENGTH_LONG).show();
            return;
        }
        startActivity(new Intent(this, MainActivity.class));
    }
}
