package org.recomp3ds.mm3d;

import android.content.SharedPreferences;
import android.os.Bundle;
import android.system.Os;
import android.util.Log;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import org.libsdl.app.SDLActivity;

public class MainActivity extends SDLActivity {
    private static final String TAG = "turnip_loader";
    public static volatile boolean isInGame = false;
    public static volatile boolean requestTouchEditor = false;
    public static volatile boolean requestHudEditor = false;
    public static volatile boolean pendingSettingsReload = false;

    private static native void nativeReloadSettings();
    private static native void nativeOpenTouchEditor();
    private static native void nativeOpenHudEditor();
    private static native int nativePrewarmProgress();

    // Tela de carregamento: banner do jogo + SeekBar, por cima da superficie do SDL enquanto os shaders compilam.
    private void showShaderOverlay() {
        final float dp = getResources().getDisplayMetrics().density;
        final android.widget.FrameLayout overlay = new android.widget.FrameLayout(this);
        overlay.setBackgroundColor(0xFF8B3DC4);
        overlay.setClickable(true); // bloqueia os toques nos controles do jogo

        android.widget.ImageView banner = new android.widget.ImageView(this);
        banner.setImageResource(R.drawable.mm3d_banner);
        banner.setScaleType(android.widget.ImageView.ScaleType.FIT_CENTER);
        overlay.addView(banner, new android.widget.FrameLayout.LayoutParams(-1, -1));

        android.widget.LinearLayout box = new android.widget.LinearLayout(this);
        box.setOrientation(android.widget.LinearLayout.VERTICAL);
        final android.widget.TextView label = new android.widget.TextView(this);
        label.setTextColor(0xFFFFFFFF);
        label.setGravity(android.view.Gravity.CENTER);
        label.setText("Preparando shaders...");
        final android.widget.SeekBar bar = new android.widget.SeekBar(this);
        bar.setMax(100);
        bar.setOnTouchListener((v, e) -> true); // apenas indicador
        bar.getThumb().mutate().setAlpha(0);
        bar.setProgressTintList(android.content.res.ColorStateList.valueOf(0xFFFFFFFF));
        bar.setProgressBackgroundTintList(android.content.res.ColorStateList.valueOf(0x80FFFFFF));
        box.addView(label);
        box.addView(bar, new android.widget.LinearLayout.LayoutParams(-1, (int) (24 * dp)));
        android.widget.FrameLayout.LayoutParams lp =
            new android.widget.FrameLayout.LayoutParams(-1, -2, android.view.Gravity.BOTTOM);
        lp.setMargins((int) (64 * dp), 0, (int) (64 * dp), (int) (32 * dp));
        overlay.addView(box, lp);
        addContentView(overlay, new android.view.ViewGroup.LayoutParams(-1, -1));

        final long start = android.os.SystemClock.elapsedRealtime();
        overlay.post(new Runnable() {
            @Override
            public void run() {
                int pct = -1;
                try {
                    pct = nativePrewarmProgress();
                } catch (UnsatisfiedLinkError ignored) {
                }
                // Some ao terminar, ou apos 30 s se o pre-aquecimento nunca comecar (ex.: erro na inicializacao).
                if (pct >= 100 || (pct < 0 && android.os.SystemClock.elapsedRealtime() - start > 30000)) {
                    ((android.view.ViewGroup) overlay.getParent()).removeView(overlay);
                    return;
                }
                if (pct >= 0) {
                    bar.setProgress(pct);
                    label.setText("Compilando shaders... " + pct + "%");
                }
                overlay.postDelayed(this, 100);
            }
        });
    }

    public void openSettings() {
        pendingSettingsReload = true;
        runOnUiThread(() -> {
            android.content.Intent i = new android.content.Intent(this, SettingsActivity.class);
            startActivity(i);
        });
    }

    private static void copyFile(File src, File dst) throws Exception {
        try (InputStream in = new FileInputStream(src);
             OutputStream out = new FileOutputStream(dst)) {
            byte[] buf = new byte[64 * 1024];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
        }
    }

    private void prepareTurnipEnv() {
        try {
            String nativeLibDir = getApplicationInfo().nativeLibraryDir;
            if (!nativeLibDir.endsWith("/")) nativeLibDir += "/";
            Os.setenv("RECOMP_NATIVE_LIB_DIR", nativeLibDir, true);
            // Compila os shaders ja conhecidos antes de o jogo comecar (ver pipelines_init em vulkan.cpp).
            Os.setenv("GPU_WAIT_PRECOMPILE", "1", true);

            File internalDrivers = new File(getFilesDir(), "drivers");
            if (!internalDrivers.exists()) internalDrivers.mkdirs();

            File internalTmp = new File(getFilesDir(), "turnip_tmp");
            if (!internalTmp.exists()) internalTmp.mkdirs();
            Os.setenv("RECOMP_TURNIP_TMP", internalTmp.getAbsolutePath() + "/", true);

            SharedPreferences prefs = getSharedPreferences(LauncherActivity.PREFS_NAME, MODE_PRIVATE);
            boolean driverDisabled = prefs.getBoolean(LauncherActivity.KEY_DRIVER_DISABLED, false);
            String selectedLib = prefs.getString(LauncherActivity.KEY_DRIVER_LIB, "");
            String selectedLabel = prefs.getString(LauncherActivity.KEY_DRIVER_LABEL, "");

            Log.d(TAG, "=== prepareTurnipEnv diagnóstico ===");
            Log.d(TAG, "internalDrivers=" + internalDrivers.getAbsolutePath());
            Log.d(TAG, "driverDisabled=" + driverDisabled);
            Log.d(TAG, "selectedLib=" + selectedLib);
            Log.d(TAG, "selectedLabel=" + selectedLabel);

            if (driverDisabled) {
                Os.unsetenv("RECOMP_TURNIP_DIR");
                Os.unsetenv("RECOMP_TURNIP_LIB");
                Log.i(TAG, "Custom Turnip driver disabled by user; using system Vulkan");
                return;
            }

            // Stage any custom Turnip .so from externalFilesDir/drivers/ into internal files/drivers/
            // (Android forbids dlopen() directly from /sdcard).
            File extBase = getExternalFilesDir(null);
            if (extBase != null) {
                File extDrivers = new File(extBase, "drivers");
                File[] extFiles = extDrivers.listFiles();
                if (extFiles != null) {
                    for (File f : extFiles) {
                        if (f.isFile() && f.getName().endsWith(".so")) {
                            File dst = new File(internalDrivers, f.getName());
                            if (!dst.exists() || dst.length() != f.length() || f.lastModified() > dst.lastModified()) {
                                copyFile(f, dst);
                                dst.setReadable(true, true);
                                dst.setExecutable(true, true);
                                Log.i(TAG, "Staged Turnip driver: " + dst.getAbsolutePath());
                            } else {
                                Log.d(TAG, "Driver already staged (up to date): " + dst.getAbsolutePath());
                            }
                        }
                    }
                }
            }

            // List all staged .so files for diagnosis (and ensure permissions for drivers installed via SettingsActivity)
            File[] staged = internalDrivers.listFiles();
            if (staged != null) {
                Log.d(TAG, "Staged drivers count: " + staged.length);
                for (File f : staged) {
                    if (f.isFile() && f.getName().endsWith(".so")) {
                        if (!f.canRead()) f.setReadable(true, true);
                        if (!f.canExecute()) f.setExecutable(true, true);
                        Log.d(TAG, "  available: " + f.getName()
                            + " size=" + f.length()
                            + " readable=" + f.canRead()
                            + " executable=" + f.canExecute());
                    }
                }
            }

            // Prefer the driver manually selected in LauncherActivity
            File chosen = null;
            if (!selectedLib.isEmpty()) {
                File cand = new File(internalDrivers, selectedLib);
                if (cand.isFile() && cand.canRead() && cand.canExecute()) {
                    chosen = cand;
                    Log.i(TAG, "Using manually selected driver: " + selectedLib);
                } else {
                    Log.w(TAG, "Selected driver not usable: " + selectedLib
                        + " (exists=" + cand.exists()
                        + " readable=" + cand.canRead()
                        + " executable=" + cand.canExecute() + ")");
                }
            }

            // Fallback: pick any available .so if the selected one is missing/invalid
            if (chosen == null && staged != null) {
                for (File f : staged) {
                    if (f.isFile() && f.getName().endsWith(".so")
                        && f.canRead() && f.canExecute()) {
                        chosen = f;
                        Log.i(TAG, "Fallback driver selected: " + f.getName());
                        if (f.getName().contains("freedreno") || f.getName().contains("turnip")) {
                            break;
                        }
                    }
                }
            }

            if (chosen != null) {
                String dirPath = internalDrivers.getAbsolutePath() + "/";
                Os.setenv("RECOMP_TURNIP_DIR", dirPath, true);
                Os.setenv("RECOMP_TURNIP_LIB", chosen.getName(), true);

                // Atualiza as preferências para refletir o driver realmente usado (fallback)
                if (!chosen.getName().equals(selectedLib)) {
                    prefs.edit()
                        .putString(LauncherActivity.KEY_DRIVER_LIB, chosen.getName())
                        .putString(LauncherActivity.KEY_DRIVER_LABEL, chosen.getName())
                        .apply();
                }

                Log.i(TAG, "Turnip driver carregado e aplicado: " + dirPath + chosen.getName());
            } else {
                Os.unsetenv("RECOMP_TURNIP_DIR");
                Os.unsetenv("RECOMP_TURNIP_LIB");
                Log.w(TAG, "Nenhum Turnip driver .so encontrado em " + internalDrivers.getAbsolutePath()
                    + " — usando Vulkan do sistema");
            }
            Log.d(TAG, "=== fim prepareTurnipEnv ===");
        } catch (Throwable t) {
            Log.e(TAG, "Failed preparing Turnip driver env", t);
        }
    }

    private void applyImmersiveFullscreen() {
        getWindow().getDecorView().setSystemUiVisibility(
            android.view.View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                | android.view.View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                | android.view.View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                | android.view.View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                | android.view.View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                | android.view.View.SYSTEM_UI_FLAG_FULLSCREEN);
        if (android.os.Build.VERSION.SDK_INT >= android.os.Build.VERSION_CODES.P) {
            getWindow().getAttributes().layoutInDisplayCutoutMode =
                android.view.WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        }
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        LauncherActivity.extractBundledShaders(this);
        try {
            File ptbrDir = LauncherActivity.extractBundledTranslations(this);
            Os.setenv("RECOMP_TRANSLATION_DIR", ptbrDir.getAbsolutePath(), true);
        } catch (Throwable ignored) {}
        super.onCreate(savedInstanceState);
        // prepareTurnipEnv precisa rodar DEPOIS de super.onCreate() para que
        // getSharedPreferences, getFilesDir, getExternalFilesDir funcionem corretamente.
        prepareTurnipEnv();
        showShaderOverlay();
        setRequestedOrientation(android.content.pm.ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
        applyImmersiveFullscreen();
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) applyImmersiveFullscreen();
    }

    @Override
    protected void onResume() {
        super.onResume();
        isInGame = true;
        // Mantém a rotação baseada no sensor do aparelho (landscape) ao voltar do app em segundo plano
        setRequestedOrientation(android.content.pm.ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
        applyImmersiveFullscreen();
        if (pendingSettingsReload) {
            pendingSettingsReload = false;
            try {
                nativeReloadSettings();
            } catch (UnsatisfiedLinkError ignored) {
            }
        }
        if (requestTouchEditor) {
            requestTouchEditor = false;
            try {
                nativeOpenTouchEditor();
            } catch (UnsatisfiedLinkError ignored) {
            }
        }
        if (requestHudEditor) {
            requestHudEditor = false;
            try {
                nativeOpenHudEditor();
            } catch (UnsatisfiedLinkError ignored) {
            }
        }
    }

    @Override
    protected void onDestroy() {
        isInGame = false;
        super.onDestroy();
    }

    @Override
    protected String[] getLibraries() {
        return new String[] {
            "SDL3",
            "main"
        };
    }
}
