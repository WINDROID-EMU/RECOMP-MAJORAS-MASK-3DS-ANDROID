package org.recomp3ds.mm3d;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.ClipDrawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.LayerDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.provider.DocumentsContract;
import android.provider.OpenableColumns;
import android.provider.Settings;
import android.text.InputType;
import android.util.Log;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.animation.AlphaAnimation;
import android.view.animation.Animation;
import android.widget.Button;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import org.apache.commons.compress.archivers.sevenz.SevenZArchiveEntry;
import org.apache.commons.compress.archivers.sevenz.SevenZFile;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

public class LauncherActivity extends Activity {
    private static final String TAG = "LauncherActivity";
    public static final String PREFS_NAME = "mm3d_prefs";
    public static final String KEY_DRIVER_LIB = "turnip_driver_lib";
    public static final String KEY_DRIVER_DISABLED = "turnip_driver_disabled";
    public static final String KEY_DRIVER_LABEL = "turnip_driver_label";
    public static final String KEY_ROM_URL = "rom_download_url";
    // Link direto de download (.7z com os dados do jogo) - GitHub Releases
    public static final String DEFAULT_ROM_URL =
        "https://github.com/WINDROID-EMU/MM3D/releases/download/v1.0/MM3D.7z";

    // GitHub release check (releases do app Android)
    private static final String GITHUB_OWNER = "WINDROID-EMU";
    private static final String GITHUB_REPO = "RECOMP-MAJORAS-MASK-3DS-ANDROID";
    private static final String GITHUB_API_LATEST =
        "https://api.github.com/repos/" + GITHUB_OWNER + "/" + GITHUB_REPO + "/releases/latest";
    private static final String PREF_LAST_UPDATE_CHECK = "last_update_check_ts";
    private static final long UPDATE_CHECK_INTERVAL_MS = 24L * 60L * 60L * 1000L; // 24 h

    private static final int REQ_PICK_DRIVER = 1001;
    private static final int REQ_PICK_GAME_DIR = 1002;
    private static final int REQ_MANAGE_STORAGE = 1003;
    private static final int REQ_PICK_ROM_ARCHIVE = 1004;
    private static final int REQ_LEGACY_STORAGE = 1005;

    private TextView statusGame;
    private TextView statusDriver;
    private TextView statusShaders;
    private TextView statusPerm;
    private TextView tapPrompt;
    private LinearLayout progressBox;
    private ProgressBar progressBar;
    private TextView progressText;
    private Button btnPerm;
    private SharedPreferences prefs;
    private volatile boolean isBusy = false;
    private boolean pendingAutoSetup = false;
    private boolean permRequestedOnce = false;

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

    private static File shadercacheDir(android.content.Context ctx) {
        File sdMm3d = new File(android.os.Environment.getExternalStorageDirectory(), "MM3D");
        if ((sdMm3d.isDirectory() || sdMm3d.mkdirs()) && sdMm3d.canWrite()) {
            return new File(sdMm3d, "shadercache");
        }
        return new File(ctx.getFilesDir(), "shadercache");
    }

    public static int extractBundledShaders(android.content.Context ctx) {
        int copied = 0;
        try {
            android.content.res.AssetManager am = ctx.getAssets();
            File baseDst = shadercacheDir(ctx);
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

    public static File translationsDir(android.content.Context ctx) {
        File sdMm3d = new File(android.os.Environment.getExternalStorageDirectory(), "MM3D");
        if ((sdMm3d.isDirectory() || sdMm3d.mkdirs()) && sdMm3d.canWrite()) {
            return new File(sdMm3d, "translations");
        }
        return new File(ctx.getFilesDir(), "translations");
    }

    private static int copyAssetTree(android.content.res.AssetManager am, String assetPath, File dst) {
        int copied = 0;
        try {
            String[] children = am.list(assetPath);
            if (children != null && children.length > 0) {
                if (!dst.exists()) dst.mkdirs();
                for (String child : children) {
                    copied += copyAssetTree(am, assetPath + "/" + child, new File(dst, child));
                }
            } else {
                File parent = dst.getParentFile();
                if (parent != null && !parent.exists()) parent.mkdirs();
                try (InputStream in = am.open(assetPath);
                     OutputStream out = new FileOutputStream(dst)) {
                    byte[] buf = new byte[32 * 1024];
                    int n;
                    while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
                    copied++;
                }
            }
        } catch (Exception ignored) {}
        return copied;
    }

    public static File extractBundledTranslations(android.content.Context ctx) {
        File ptbrDir = new File(translationsDir(ctx), "pt-BR");
        File marker = new File(ptbrDir, ".version_v1");
        if (!marker.isFile()) {
            int copied = copyAssetTree(ctx.getAssets(), "translations/pt-BR", ptbrDir);
            if (copied > 0) {
                try (OutputStream out = new FileOutputStream(marker)) {
                    out.write("1\n".getBytes(java.nio.charset.StandardCharsets.UTF_8));
                } catch (Exception ignored) {}
            }
        }
        return ptbrDir;
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setRequestedOrientation(android.content.pm.ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
        applyImmersiveFullscreen();
        extractBundledShaders(this);
        extractBundledTranslations(this);
        prefs = getSharedPreferences(PREFS_NAME, MODE_PRIVATE);

        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(0xFF8C49B8);

        // Uploaded Majora's Mask hero banner background (full-screen, clean)
        ImageView banner = new ImageView(this);
        banner.setImageResource(R.drawable.mm3d_banner);
        banner.setScaleType(ImageView.ScaleType.CENTER_CROP);
        root.addView(banner, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        // Subtle bottom gradient so the blinking prompt stays crisp
        View bottomScrim = new View(this);
        GradientDrawable grad = new GradientDrawable(
            GradientDrawable.Orientation.TOP_BOTTOM,
            new int[] { 0x00000000, 0x00000000, 0x88140C1E });
        bottomScrim.setBackground(grad);
        root.addView(bottomScrim, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        // Keep status lines ready for the gear settings dialog
        statusGame = makeStatusLine();
        statusDriver = makeStatusLine();
        statusShaders = makeStatusLine();
        statusPerm = makeStatusLine();
        btnPerm = makeButton("Permitir Gerenciar Arquivos", 0xFF4B2E6B, Color.WHITE);
        btnPerm.setOnClickListener(v -> requestManageStorage());

        // Tap anywhere on the home screen to start the game
        root.setClickable(true);
        root.setOnClickListener(v -> launchGame());

        // Top-right button bar: Settings gear only
        LinearLayout topButtons = new LinearLayout(this);
        topButtons.setOrientation(LinearLayout.HORIZONTAL);
        topButtons.setGravity(Gravity.CENTER_VERTICAL);

        TextView gearBtn = new TextView(this);
        gearBtn.setText("⚙");
        gearBtn.setTextColor(Color.WHITE);
        gearBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 24);
        gearBtn.setGravity(Gravity.CENTER);
        gearBtn.setBackground(roundRect(0x881B1126, 24, 0x88E9D5FF, 1));
        gearBtn.setContentDescription("Configurações");
        gearBtn.setOnClickListener(v -> startActivity(new Intent(this, SettingsActivity.class)));
        gearBtn.setOnLongClickListener(v -> {
            openSettingsDialog();
            return true;
        });
        topButtons.addView(gearBtn, new LinearLayout.LayoutParams(dp(48), dp(48)));

        FrameLayout.LayoutParams glp = new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.TOP | Gravity.END);
        glp.topMargin = dp(18);
        glp.rightMargin = dp(20);
        root.addView(topButtons, glp);

        // Download / extraction progress bar overlay (bottom-center)
        progressBox = new LinearLayout(this);
        progressBox.setOrientation(LinearLayout.VERTICAL);
        progressBox.setGravity(Gravity.CENTER_HORIZONTAL);
        progressBox.setBackground(roundRect(0xCC1B1126, 12, 0x88C084FC, 1));
        progressBox.setPadding(dp(18), dp(12), dp(18), dp(12));
        progressBox.setVisibility(View.GONE);

        progressText = new TextView(this);
        progressText.setText("Preparando...");
        progressText.setTextColor(Color.WHITE);
        progressText.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        progressText.setTypeface(Typeface.DEFAULT_BOLD);
        progressText.setGravity(Gravity.CENTER);
        progressBox.addView(progressText);

        progressBar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        progressBar.setMax(100);
        progressBar.setProgress(0);
        GradientDrawable trackBg = roundRect(0x66000000, 6, 0x44FFFFFF, 1);
        GradientDrawable fillBg = roundRect(0xFFA855F7, 6, 0, 0);
        ClipDrawable clip = new ClipDrawable(fillBg, Gravity.START, ClipDrawable.HORIZONTAL);
        LayerDrawable ld = new LayerDrawable(new android.graphics.drawable.Drawable[] { trackBg, clip });
        ld.setId(0, android.R.id.background);
        ld.setId(1, android.R.id.progress);
        progressBar.setProgressDrawable(ld);
        LinearLayout.LayoutParams pblp = new LinearLayout.LayoutParams(dp(340), dp(12));
        pblp.topMargin = dp(8);
        progressBox.addView(progressBar, pblp);

        FrameLayout.LayoutParams boxLp = new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        boxLp.bottomMargin = dp(24);
        root.addView(progressBox, boxLp);

        // Blinking "TOQUE NA TELA" prompt at bottom-center
        tapPrompt = new TextView(this);
        tapPrompt.setText("TOQUE NA TELA");
        tapPrompt.setTextColor(Color.WHITE);
        tapPrompt.setTextSize(TypedValue.COMPLEX_UNIT_SP, 18);
        tapPrompt.setTypeface(Typeface.DEFAULT_BOLD);
        tapPrompt.setLetterSpacing(0.22f);
        tapPrompt.setShadowLayer(10f, 0f, 2f, 0xCC000000);
        tapPrompt.setPadding(dp(16), dp(8), dp(16), dp(26));
        AlphaAnimation blink = new AlphaAnimation(0.22f, 1.0f);
        blink.setDuration(850);
        blink.setRepeatMode(Animation.REVERSE);
        blink.setRepeatCount(Animation.INFINITE);
        tapPrompt.startAnimation(blink);
        FrameLayout.LayoutParams plp = new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
            Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        root.addView(tapPrompt, plp);

        setContentView(root);
        refreshStatus();
        checkForUpdates();

        // First launch without game data: request storage permission automatically
        if (!hasGameData()) {
            pendingAutoSetup = true;
            if (!hasAllFilesPermission() && !permRequestedOnce) {
                permRequestedOnce = true;
                Toast.makeText(this, "Libere o acesso ao gerenciamento de arquivos para configurar os dados do jogo.", Toast.LENGTH_LONG).show();
                requestManageStorage();
            }
        }
    }

    private void openSettingsDialog() {
        refreshStatus();
        AlertDialog.Builder builder = new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert);
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setBackground(roundRect(0xF01B1126, 16, 0x66C084FC, 1));
        box.setPadding(dp(18), dp(16), dp(18), dp(12));

        TextView title = new TextView(this);
        title.setText("Configurações");
        title.setTextColor(Color.WHITE);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 18);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        box.addView(title);

        LinearLayout statusBox = new LinearLayout(this);
        statusBox.setOrientation(LinearLayout.VERTICAL);
        statusBox.setBackground(roundRect(0x66000000, 10, 0x22FFFFFF, 1));
        statusBox.setPadding(dp(10), dp(8), dp(10), dp(8));
        LinearLayout.LayoutParams stlp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        stlp.topMargin = dp(10);
        stlp.bottomMargin = dp(12);
        statusBox.setLayoutParams(stlp);

        for (View child : new View[] { statusGame, statusDriver, statusShaders, statusPerm }) {
            if (child.getParent() instanceof ViewGroup) ((ViewGroup) child.getParent()).removeView(child);
            statusBox.addView(child);
        }
        box.addView(statusBox);

        ScrollView sc = new ScrollView(this);
        LinearLayout buttons = new LinearLayout(this);
        buttons.setOrientation(LinearLayout.VERTICAL);

        AlertDialog dialog = builder.setView(box).create();
        if (dialog.getWindow() != null) {
            dialog.getWindow().setBackgroundDrawableResource(android.R.color.transparent);
        }

        Button btnDriver = makeButton("Carregar Driver (.zip / .so)", 0xFF312144, Color.WHITE);
        btnDriver.setOnClickListener(v -> {
            dialog.dismiss();
            pickDriverFile();
        });
        buttons.addView(btnDriver);

        Button btnGame = makeButton("Carregar Pasta do Jogo", 0xFF312144, Color.WHITE);
        btnGame.setOnClickListener(v -> {
            dialog.dismiss();
            pickGameFolder();
        });
        buttons.addView(btnGame);

        Button btnResetDriver = makeButton("Usar Driver do Sistema", 0xFF241833, 0xFFD8CBE8);
        btnResetDriver.setOnClickListener(v -> {
            prefs.edit()
                .putBoolean(KEY_DRIVER_DISABLED, true)
                .remove(KEY_DRIVER_LIB)
                .putString(KEY_DRIVER_LABEL, "Sistema")
                .apply();
            refreshStatus();
            Toast.makeText(this, "Driver do sistema ativado", Toast.LENGTH_SHORT).show();
        });
        buttons.addView(btnResetDriver);

        if (btnPerm.getParent() instanceof ViewGroup) ((ViewGroup) btnPerm.getParent()).removeView(btnPerm);
        buttons.addView(btnPerm);

        Button btnCheckUpdate = makeButton("Verificar Atualizações", 0xFF312144, Color.WHITE);
        btnCheckUpdate.setOnClickListener(v -> {
            dialog.dismiss();
            checkForUpdates();
        });
        buttons.addView(btnCheckUpdate);

        Button btnClose = makeButton("Fechar", 0xFF4B2E6B, Color.WHITE);
        btnClose.setOnClickListener(v -> dialog.dismiss());
        buttons.addView(btnClose);

        sc.addView(buttons);
        box.addView(sc);

        dialog.setOnDismissListener(d -> applyImmersiveFullscreen());
        dialog.show();
    }

    @Override
    protected void onResume() {
        super.onResume();
        // Mantém a rotação baseada no sensor do aparelho (landscape) ao voltar do app em segundo plano
        setRequestedOrientation(android.content.pm.ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
        applyImmersiveFullscreen();
        refreshStatus();
        if (pendingAutoSetup && !isBusy && !hasGameData() && hasAllFilesPermission()) {
            pendingAutoSetup = false;
            startDownloadFromUrl(DEFAULT_ROM_URL);
        }
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) applyImmersiveFullscreen();
    }

    // ROM do MM3D (EUR): título interno "Joker" e program ID 0004000000125600 no exheader (offset 0x200).
    private static final long MM3D_TITLE_ID = 0x0004000000125600L;
    private static final long MIN_CODE_SIZE = 1024L * 1024L;         // code.bin real: ~5.9 MB (patched: ~7.8 MB)
    private static final long MIN_ROMFS_SIZE = 64L * 1024L * 1024L;  // romfs.bin real: ~664 MB

    // Valida os dados do jogo: a ROM só é aceita se exheader.bin for do MM3D (título "Joker" + program ID),
    // code.bin tiver tamanho válido e romfs.bin existir. Se a pasta já tem esses arquivos, o app usa os
    // dados existentes e não baixa de novo.
    private static boolean hasValidGameFiles(File dir) {
        if (dir == null || !dir.isDirectory()) return false;
        File exh = new File(dir, "exheader.bin");
        File code = new File(dir, "code.bin");
        File romfs = new File(dir, "romfs.bin");
        if (!exh.isFile() || !code.isFile() || !romfs.isFile()) return false;
        if (exh.length() < 0x400 || code.length() < MIN_CODE_SIZE || romfs.length() < MIN_ROMFS_SIZE) return false;
        byte[] hdr = new byte[0x208];
        try (FileInputStream in = new FileInputStream(exh)) {
            int off = 0, n;
            while (off < hdr.length && (n = in.read(hdr, off, hdr.length - off)) > 0) off += n;
            if (off < hdr.length) return false;
        } catch (Exception e) {
            Log.w(TAG, "Falha ao ler exheader.bin em " + dir, e);
            return false;
        }
        if (hdr[0] != 'J' || hdr[1] != 'o' || hdr[2] != 'k' || hdr[3] != 'e' || hdr[4] != 'r') return false;
        long titleId = 0;
        for (int i = 0; i < 8; i++) titleId |= ((long) (hdr[0x200 + i] & 0xFF)) << (8 * i);
        return titleId == MM3D_TITLE_ID;
    }

    private File sdcardMm3dDir() {
        return new File(Environment.getExternalStorageDirectory(), "MM3D");
    }

    private boolean hasGameData() {
        return hasValidGameFiles(sdcardMm3dDir()) || hasValidGameFiles(appGameDir());
    }

    private boolean hasAllFilesPermission() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            return Environment.isExternalStorageManager();
        }
        return checkSelfPermission(android.Manifest.permission.READ_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED
            && checkSelfPermission(android.Manifest.permission.WRITE_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED;
    }

    private File appGameDir() {
        File ext = getExternalFilesDir(null);
        return new File(ext != null ? ext : getFilesDir(), "game");
    }

    private File gameDir() {
        // A pasta MM3D na raiz da memória interna tem prioridade: se já contém uma ROM válida,
        // o jogo usa esses dados existentes e não baixa de novo.
        File sdDir = sdcardMm3dDir();
        if (hasValidGameFiles(sdDir)) return sdDir;
        File appDir = appGameDir();
        if (hasValidGameFiles(appDir)) return appDir;
        return appDir;
    }

    private void setProgressUi(boolean active, boolean indeterminate, int percent, String message) {
        runOnUiThread(() -> {
            if (active) {
                progressBox.setVisibility(View.VISIBLE);
                tapPrompt.clearAnimation();
                tapPrompt.setVisibility(View.GONE);
                progressBar.setIndeterminate(indeterminate);
                if (!indeterminate) progressBar.setProgress(Math.max(0, Math.min(100, percent)));
                progressText.setText(message);
            } else {
                progressBox.setVisibility(View.GONE);
                tapPrompt.setVisibility(View.VISIBLE);
                refreshStatus();
            }
        });
    }

    private String formatBytes(long bytes) {
        if (bytes < 1024) return bytes + " B";
        double kb = bytes / 1024.0;
        if (kb < 1024) return String.format(Locale.US, "%.1f KB", kb);
        double mb = kb / 1024.0;
        if (mb < 1024) return String.format(Locale.US, "%.1f MB", mb);
        return String.format(Locale.US, "%.2f GB", mb / 1024.0);
    }

    private void openDownloadDialog() {
        AlertDialog.Builder builder = new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert);
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setBackground(roundRect(0xF01B1126, 16, 0x66C084FC, 1));
        box.setPadding(dp(18), dp(16), dp(18), dp(12));

        TextView title = new TextView(this);
        title.setText("Dados do Jogo (.7z / .zip)");
        title.setTextColor(Color.WHITE);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 17);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        box.addView(title);

        TextView desc = new TextView(this);
        desc.setText("Informe a URL direta do seu arquivo .7z/.zip ou selecione um arquivo local no aparelho. A pasta MMD3D será extraída automaticamente.");
        desc.setTextColor(0xFFD8CBE8);
        desc.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        LinearLayout.LayoutParams dlp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        dlp.topMargin = dp(6);
        dlp.bottomMargin = dp(10);
        desc.setLayoutParams(dlp);
        box.addView(desc);

        EditText urlInput = new EditText(this);
        urlInput.setHint("https://seu-servidor/arquivo.7z");
        urlInput.setHintTextColor(0x88D8CBE8);
        urlInput.setTextColor(Color.WHITE);
        urlInput.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        urlInput.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        urlInput.setSingleLine(true);
        urlInput.setBackground(roundRect(0x66000000, 8, 0x55C084FC, 1));
        urlInput.setPadding(dp(12), dp(10), dp(12), dp(10));
        String savedUrl = prefs.getString(KEY_ROM_URL, "").trim();
        if (savedUrl.isEmpty()) {
            savedUrl = DEFAULT_ROM_URL;
        }
        urlInput.setText(savedUrl);
        LinearLayout.LayoutParams ulp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        ulp.bottomMargin = dp(12);
        urlInput.setLayoutParams(ulp);
        box.addView(urlInput);

        AlertDialog dialog = builder.setView(box).create();
        if (dialog.getWindow() != null) {
            dialog.getWindow().setBackgroundDrawableResource(android.R.color.transparent);
        }

        Button btnDownload = makeButton("Baixar e extrair da URL", 0xFF7C3AED, Color.WHITE);
        btnDownload.setOnClickListener(v -> {
            String url = urlInput.getText().toString().trim();
            if (!url.startsWith("http://") && !url.startsWith("https://")) {
                Toast.makeText(this, "Informe uma URL válida (http:// ou https://)", Toast.LENGTH_SHORT).show();
                return;
            }
            prefs.edit().putString(KEY_ROM_URL, url).apply();
            dialog.dismiss();
            startDownloadFromUrl(url);
        });
        box.addView(btnDownload);

        // Botão para links que não são download direto (ex: Proton Drive, Google Drive web)
        Button btnOpenBrowser = makeButton("Abrir link no navegador", 0xFF312144, Color.WHITE);
        btnOpenBrowser.setOnClickListener(v -> {
            String url = urlInput.getText().toString().trim();
            if (!url.startsWith("http://") && !url.startsWith("https://")) {
                Toast.makeText(this, "Informe uma URL válida (http:// ou https://)", Toast.LENGTH_SHORT).show();
                return;
            }
            prefs.edit().putString(KEY_ROM_URL, url).apply();
            dialog.dismiss();
            openUrlInBrowser(url);
        });
        box.addView(btnOpenBrowser);

        Button btnLocal = makeButton("Escolher arquivo .7z / .zip local", 0xFF312144, Color.WHITE);
        btnLocal.setOnClickListener(v -> {
            dialog.dismiss();
            pickRomArchive();
        });
        box.addView(btnLocal);

        Button btnCancel = makeButton("Fechar", 0xFF241833, 0xFFD8CBE8);
        btnCancel.setOnClickListener(v -> dialog.dismiss());
        box.addView(btnCancel);

        dialog.setOnDismissListener(d -> applyImmersiveFullscreen());
        dialog.show();
    }

    private void pickRomArchive() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        startActivityForResult(i, REQ_PICK_ROM_ARCHIVE);
    }

    private String normalizeDownloadUrl(String raw) {
        String u = raw.trim();
        // Convert Google Drive share links (file/d/<ID>/view) to direct download URL
        java.util.regex.Matcher m = java.util.regex.Pattern
            .compile("https?://drive\\.google\\.com/file/d/([a-zA-Z0-9_-]+)")
            .matcher(u);
        if (m.find()) {
            return "https://drive.usercontent.google.com/download?id=" + m.group(1) + "&export=download&confirm=t";
        }
        return u;
    }

    private void startDownloadFromUrl(String rawUrl) {
        if (isBusy) return;
        isBusy = true;
        String finalUrl = normalizeDownloadUrl(rawUrl);
        Log.d(TAG, "Iniciando download: URL=" + finalUrl);
        setProgressUi(true, true, 0, "Conectando ao servidor...");

        new Thread(() -> {
            File tmpArchive = new File(getCacheDir(), finalUrl.toLowerCase(Locale.US).contains(".zip") ? "rom_download.zip" : "rom_download.7z");
            try {
                Log.d(TAG, "Arquivo temporário: " + tmpArchive.getAbsolutePath());
                if (tmpArchive.exists()) tmpArchive.delete();
                String currentUrl = finalUrl;
                HttpURLConnection conn = null;
                for (int redirects = 0; redirects < 6; redirects++) {
                    Log.d(TAG, "Tentativa de conexão (" + (redirects + 1) + "/6): " + currentUrl);
                    conn = (HttpURLConnection) new URL(currentUrl).openConnection();
                    conn.setInstanceFollowRedirects(false);
                    conn.setConnectTimeout(20000);
                    conn.setReadTimeout(30000);
                    conn.setRequestProperty("User-Agent", "MM3D-Recomp-Android");
                    conn.setRequestProperty("Accept", "*/*");
                    int code = conn.getResponseCode();
                    Log.d(TAG, "Resposta HTTP: " + code + " para " + currentUrl);
                    if (code == HttpURLConnection.HTTP_MOVED_PERM || code == HttpURLConnection.HTTP_MOVED_TEMP
                        || code == HttpURLConnection.HTTP_SEE_OTHER || code == 307 || code == 308) {
                        String loc = conn.getHeaderField("Location");
                        conn.disconnect();
                        if (loc == null || loc.isEmpty()) throw new Exception("Redirecionamento inválido");
                        currentUrl = new URL(new URL(currentUrl), loc).toString();
                        Log.d(TAG, "Seguindo redirecionamento para: " + currentUrl);
                        continue;
                    }
                    if (code < 200 || code >= 300) {
                        throw new Exception("HTTP " + code);
                    }
                    break;
                }
                if (conn == null) throw new Exception("Falha ao conectar");

                String contentType = conn.getContentType();
                Log.d(TAG, "Content-Type: " + contentType);
                if (contentType != null && contentType.toLowerCase(Locale.US).contains("text/html")) {
                    conn.disconnect();
                    throw new Exception("HTML_DETECTED");
                }

                long total = conn.getContentLengthLong();
                Log.d(TAG, "Content-Length: " + total);
                long downloaded = 0;
                long lastUi = 0;
                try (InputStream in = conn.getInputStream();
                     OutputStream out = new FileOutputStream(tmpArchive)) {
                    byte[] buf = new byte[64 * 1024];
                    int n;
                    while ((n = in.read(buf)) > 0) {
                        out.write(buf, 0, n);
                        downloaded += n;
                        long now = System.currentTimeMillis();
                        if (now - lastUi >= 120) {
                            lastUi = now;
                            if (total > 0) {
                                int pct = (int) ((downloaded * 100L) / total);
                                setProgressUi(true, false, pct,
                                    "Baixando... " + pct + "% (" + formatBytes(downloaded) + " / " + formatBytes(total) + ")");
                            } else {
                                setProgressUi(true, true, 0, "Baixando... " + formatBytes(downloaded));
                            }
                        }
                    }
                } finally {
                    conn.disconnect();
                }
                Log.d(TAG, "Download concluído: " + downloaded + " bytes");

                extractArchiveAndInstall(tmpArchive);
            } catch (Exception e) {
                if (tmpArchive.exists()) tmpArchive.delete();
                isBusy = false;
                setProgressUi(false, false, 0, "");
                String msg = e.getMessage();
                Log.e(TAG, "Download falhou: URL=" + finalUrl, e);
                if ("HTML_DETECTED".equals(msg)) {
                    runOnUiThread(() -> {
                        new AlertDialog.Builder(LauncherActivity.this)
                            .setTitle("Link não é um download direto")
                            .setMessage("Este link abre uma página da web (não um arquivo .7z/.zip direto).\n\nDeseja abri-lo no navegador para baixar manualmente?")
                            .setPositiveButton("Abrir no navegador", (d, which) -> openUrlInBrowser(finalUrl))
                            .setNegativeButton("Fechar", null)
                            .show();
                    });
                } else {
                    runOnUiThread(() -> Toast.makeText(this, "Erro no download: " + msg, Toast.LENGTH_LONG).show());
                }
            }
        }).start();
    }

    private void openUrlInBrowser(String url) {
        try {
            Intent i = new Intent(Intent.ACTION_VIEW);
            i.setData(Uri.parse(url));
            i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            startActivity(i);
        } catch (Exception e) {
            Log.e(TAG, "Não foi possível abrir o navegador", e);
            runOnUiThread(() -> Toast.makeText(this, "Não foi possível abrir o navegador: " + e.getMessage(), Toast.LENGTH_LONG).show());
        }
    }

    private void importArchiveFromUri(Uri uri) {
        if (isBusy) return;
        isBusy = true;
        String name = queryDisplayName(uri).toLowerCase(Locale.US);
        File tmpArchive = new File(getCacheDir(), name.endsWith(".zip") ? "rom_import.zip" : "rom_import.7z");
        setProgressUi(true, true, 0, "Copiando arquivo selecionado...");
        new Thread(() -> {
            try {
                try (InputStream in = getContentResolver().openInputStream(uri)) {
                    if (in == null) throw new Exception("Não foi possível abrir o arquivo");
                    copyStream(in, tmpArchive);
                }
                extractArchiveAndInstall(tmpArchive);
            } catch (Exception e) {
                if (tmpArchive.exists()) tmpArchive.delete();
                isBusy = false;
                setProgressUi(false, false, 0, "");
                Log.e(TAG, "Erro ao importar arquivo: uri=" + uri, e);
                runOnUiThread(() -> Toast.makeText(this, "Erro ao importar arquivo: " + e.getMessage(), Toast.LENGTH_LONG).show());
            }
        }).start();
    }

    private File safeExtractFile(File root, String entryName) throws Exception {
        File out = new File(root, entryName);
        String rootPath = root.getCanonicalPath() + File.separator;
        if (!out.getCanonicalPath().startsWith(rootPath) && !out.getCanonicalPath().equals(root.getCanonicalPath())) {
            throw new Exception("Caminho inválido no arquivo: " + entryName);
        }
        return out;
    }

    private void deleteRecursive(File f) {
        if (f == null || !f.exists()) return;
        if (f.isDirectory()) {
            File[] children = f.listFiles();
            if (children != null) {
                for (File c : children) deleteRecursive(c);
            }
        }
        f.delete();
    }

    private File findGameRoot(File dir) {
        if (dir == null || !dir.isDirectory()) return null;
        if (new File(dir, "exheader.bin").isFile() && new File(dir, "code.bin").isFile()) return dir;
        File[] children = dir.listFiles();
        if (children == null) return null;
        for (File c : children) {
            if (c.isDirectory() && (c.getName().equalsIgnoreCase("MMD3D") || c.getName().equalsIgnoreCase("mm3d"))) {
                File found = findGameRoot(c);
                if (found != null) return found;
            }
        }
        for (File c : children) {
            if (c.isDirectory()) {
                File found = findGameRoot(c);
                if (found != null) return found;
            }
        }
        return null;
    }

    private void copyDir(File src, File dst) throws Exception {
        if (!dst.exists()) dst.mkdirs();
        File[] children = src.listFiles();
        if (children == null) return;
        for (File c : children) {
            File target = new File(dst, c.getName());
            if (c.isDirectory()) {
                copyDir(c, target);
            } else {
                try (InputStream in = new FileInputStream(c);
                     OutputStream out = new FileOutputStream(target)) {
                    byte[] buf = new byte[64 * 1024];
                    int n;
                    while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
                }
            }
        }
    }

    private void extractArchiveAndInstall(File archive) throws Exception {
        File stage = new File(getCacheDir(), "rom_extract");
        deleteRecursive(stage);
        stage.mkdirs();

        try {
            setProgressUi(true, true, 0, "Extraindo arquivos...");
            boolean is7z = false;
            try (FileInputStream fis = new FileInputStream(archive)) {
                byte[] sig = new byte[6];
                if (fis.read(sig) == 6) {
                    is7z = (sig[0] == '7' && sig[1] == 'z' && sig[2] == (byte) 0xBC && sig[3] == (byte) 0xAF);
                }
            }

            if (is7z) {
                try (SevenZFile sevenZ = SevenZFile.builder().setFile(archive).get()) {
                    long totalBytes = 0;
                    for (SevenZArchiveEntry e : sevenZ.getEntries()) {
                        if (!e.isDirectory() && e.getSize() > 0) totalBytes += e.getSize();
                    }
                    long extracted = 0;
                    long lastUi = 0;
                    SevenZArchiveEntry entry;
                    byte[] buf = new byte[64 * 1024];
                    while ((entry = sevenZ.getNextEntry()) != null) {
                        File out = safeExtractFile(stage, entry.getName());
                        if (entry.isDirectory()) {
                            out.mkdirs();
                            continue;
                        }
                        File parent = out.getParentFile();
                        if (parent != null && !parent.exists()) parent.mkdirs();
                        try (OutputStream fos = new FileOutputStream(out)) {
                            int n;
                            while ((n = sevenZ.read(buf)) > 0) {
                                fos.write(buf, 0, n);
                                extracted += n;
                                long now = System.currentTimeMillis();
                                if (totalBytes > 0 && now - lastUi >= 120) {
                                    lastUi = now;
                                    int pct = (int) ((extracted * 100L) / totalBytes);
                                    setProgressUi(true, false, pct, "Extraindo... " + pct + "%");
                                }
                            }
                        }
                    }
                }
            } else {
                try (InputStream raw = new FileInputStream(archive);
                     ZipInputStream zin = new ZipInputStream(raw)) {
                    ZipEntry ze;
                    int count = 0;
                    while ((ze = zin.getNextEntry()) != null) {
                        File out = safeExtractFile(stage, ze.getName());
                        if (ze.isDirectory()) {
                            out.mkdirs();
                        } else {
                            File parent = out.getParentFile();
                            if (parent != null && !parent.exists()) parent.mkdirs();
                            copyStream(zin, out);
                            count++;
                            setProgressUi(true, true, 0, "Extraindo... (" + count + " arquivos)");
                        }
                        zin.closeEntry();
                    }
                }
            }

            File foundRoot = findGameRoot(stage);
            if (foundRoot == null) {
                throw new Exception("exheader.bin e code.bin não encontrados no arquivo extraído");
            }
            if (!hasValidGameFiles(foundRoot)) {
                throw new Exception("Arquivo não contém uma ROM válida do MM3D (exheader.bin, code.bin e romfs.bin)");
            }

            setProgressUi(true, true, 100, "Instalando pasta do jogo...");
            File dst = gameDir();
            deleteRecursive(dst);
            copyDir(foundRoot, dst);

            isBusy = false;
            setProgressUi(false, false, 100, "");
            runOnUiThread(() -> {
                refreshStatus();
                Toast.makeText(this, "Dados prontos! Toque na tela para jogar.", Toast.LENGTH_LONG).show();
            });
        } finally {
            deleteRecursive(stage);
            if (archive.exists()) archive.delete();
        }
    }

    private void refreshStatus() {
        File g = gameDir();
        boolean hasGame = hasGameData();
        String gameSrc = g.equals(sdcardMm3dDir()) ? "/sdcard/MM3D" : "app/game";
        statusGame.setText("ROM: " + (hasGame ? "válida (" + gameSrc + ")" : "Não encontrada"));
        if (tapPrompt != null && !isBusy) {
            tapPrompt.setText(hasGame ? "TOQUE NA TELA" : "TOQUE EM ↓ PARA CONFIGURAR");
            if (tapPrompt.getAnimation() == null) {
                AlphaAnimation blink = new AlphaAnimation(0.22f, 1.0f);
                blink.setDuration(850);
                blink.setRepeatMode(Animation.REVERSE);
                blink.setRepeatCount(Animation.INFINITE);
                tapPrompt.startAnimation(blink);
            }
        }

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
        File spvDir = new File(shadercacheDir(this), "spv");
        int spvCount = (spvDir.isDirectory() && spvDir.list() != null) ? spvDir.list().length : 0;
        statusShaders.setText("Shaders: " + (hasPipelines ? "pipelines.bin OK" : "sem pipelines.bin")
            + " • " + spvCount + " SPV");

        boolean perm = hasAllFilesPermission();
        statusPerm.setText("Arquivos: " + (perm ? "Permissão concedida" : "Permissão pendente"));
        btnPerm.setVisibility(perm ? View.GONE : View.VISIBLE);
    }

    /* -------------------------------------------------------------
     * Verificação de atualização via GitHub Releases API
     * ------------------------------------------------------------- */

    private void checkForUpdates() {
        // evita consultar a API a cada abertura (respeita o intervalo de 24 h)
        long last = prefs.getLong(PREF_LAST_UPDATE_CHECK, 0);
        if (System.currentTimeMillis() - last < UPDATE_CHECK_INTERVAL_MS) return;
        prefs.edit().putLong(PREF_LAST_UPDATE_CHECK, System.currentTimeMillis()).apply();

        new Thread(() -> {
            String current = getCurrentVersion();
            String latest = null;
            String htmlUrl = null;
            HttpURLConnection conn = null;
            try {
                URL url = new URL(GITHUB_API_LATEST);
                conn = (HttpURLConnection) url.openConnection();
                conn.setConnectTimeout(15000);
                conn.setReadTimeout(15000);
                conn.setInstanceFollowRedirects(false);
                conn.setRequestProperty("User-Agent", "MM3D-Recomp-Android");
                conn.setRequestProperty("Accept", "application/vnd.github+json");
                int code = conn.getResponseCode();
                if (code != HttpURLConnection.HTTP_OK) {
                    Log.e(TAG, "GitHub API HTTP " + code);
                    return;
                }
                StringBuilder sb = new StringBuilder();
                try (InputStream in = conn.getInputStream()) {
                    byte[] buf = new byte[8192];
                    int n;
                    while ((n = in.read(buf)) > 0) {
                        sb.append(new String(buf, 0, n, StandardCharsets.UTF_8));
                    }
                }
                String json = sb.toString();
                latest = extractJsonField(json, "tag_name");
                htmlUrl = extractJsonField(json, "html_url");
            } catch (Exception e) {
                Log.e(TAG, "Falha ao verificar atualização no GitHub", e);
                return;
            } finally {
                if (conn != null) conn.disconnect();
            }

            if (latest == null || latest.isEmpty()) return;

            String curNorm = normalizeVersion(current);
            String latNorm = normalizeVersion(latest);
            boolean hasUpdate = !curNorm.equals(latNorm);
            final String fLatest = latest;
            final String fHtmlUrl = htmlUrl;
            runOnUiThread(() -> {
                if (hasUpdate && fHtmlUrl != null && !fHtmlUrl.isEmpty()) {
                    showUpdateDialog(current, fLatest, fHtmlUrl);
                } else {
                    Log.i(TAG, "Versão atual: " + current + " | Última no GitHub: " + fLatest + " (sem atualização)");
                }
            });
        }).start();
    }

    private String getCurrentVersion() {
        try {
            return getPackageManager().getPackageInfo(getPackageName(), 0).versionName;
        } catch (PackageManager.NameNotFoundException e) {
            return "desconhecida";
        }
    }

    private String normalizeVersion(String v) {
        if (v == null) return "";
        v = v.trim();
        if (v.startsWith("v") || v.startsWith("V")) v = v.substring(1);
        return v;
    }

    // Extrai o valor de um campo string simples de um JSON (ex: "tag_name": "v0.1.0")
    private String extractJsonField(String json, String field) {
        if (json == null) return null;
        String key = "\"" + field + "\"";
        int idx = json.indexOf(key);
        if (idx < 0) return null;
        int colon = json.indexOf(':', idx);
        if (colon < 0) return null;
        int start = json.indexOf('"', colon + 1);
        if (start < 0) return null;
        int end = json.indexOf('"', start + 1);
        if (end < 0) return null;
        return json.substring(start + 1, end);
    }

    private void showUpdateDialog(String current, String latest, String htmlUrl) {
        AlertDialog.Builder builder = new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert);
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setBackground(roundRect(0xF01B1126, 16, 0x66C084FC, 1));
        box.setPadding(dp(18), dp(16), dp(18), dp(12));

        TextView title = new TextView(this);
        title.setText("Atualização Disponível");
        title.setTextColor(Color.WHITE);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 18);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        box.addView(title);

        TextView msg = new TextView(this);
        msg.setText("Versão instalada: " + current + "\nÚltima versão: " + latest
            + "\n\nDeseja abrir a página de releases no GitHub para baixar a atualização?");
        msg.setTextColor(0xFFD8CBE8);
        msg.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        box.addView(msg);

        final AlertDialog[] dialogRef = new AlertDialog[1];

        Button btnUpdate = makeButton("Abrir GitHub Releases", 0xFF7C3AED, Color.WHITE);
        btnUpdate.setOnClickListener(v -> {
            if (dialogRef[0] != null) dialogRef[0].dismiss();
            openUrlInBrowser(htmlUrl);
        });
        box.addView(btnUpdate);

        Button btnLater = makeButton("Depois", 0xFF241833, 0xFFD8CBE8);
        btnLater.setOnClickListener(v -> {
            if (dialogRef[0] != null) dialogRef[0].dismiss();
        });
        box.addView(btnLater);

        AlertDialog dialog = builder.setView(box).create();
        dialogRef[0] = dialog;
        if (dialog.getWindow() != null) {
            dialog.getWindow().setBackgroundDrawableResource(android.R.color.transparent);
        }
        dialog.setOnDismissListener(d -> applyImmersiveFullscreen());
        dialog.show();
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
        } else {
            requestPermissions(new String[] {
                android.Manifest.permission.READ_EXTERNAL_STORAGE,
                android.Manifest.permission.WRITE_EXTERNAL_STORAGE
            }, REQ_LEGACY_STORAGE);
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
                    Log.i(TAG, "Driver salvo nas preferencias: lib=" + finalLib + " label=" + label + " disabled=false");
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
        } else if (req == REQ_PICK_ROM_ARCHIVE && res == RESULT_OK && data != null && data.getData() != null) {
            importArchiveFromUri(data.getData());
        } else if (req == REQ_MANAGE_STORAGE) {
            refreshStatus();
        }
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (requestCode == REQ_LEGACY_STORAGE) {
            refreshStatus();
            if (pendingAutoSetup && !isBusy && !hasGameData() && hasAllFilesPermission()) {
                pendingAutoSetup = false;
                startDownloadFromUrl(DEFAULT_ROM_URL);
            }
        }
    }

    private void launchGame() {
        if (isBusy) return;
        if (!hasAllFilesPermission()) {
            pendingAutoSetup = !hasGameData();
            requestManageStorage();
            return;
        }
        if (!hasGameData()) {
            startDownloadFromUrl(DEFAULT_ROM_URL);
            return;
        }
        startActivity(new Intent(this, MainActivity.class));
    }
}
