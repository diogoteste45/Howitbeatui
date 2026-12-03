package com.falido34.fifa10recomp;

import android.os.Bundle;
import android.content.pm.ActivityInfo;
import android.view.View;
import android.view.ViewGroup;
import android.widget.RelativeLayout;
import android.content.pm.ActivityInfo;
import android.view.View;
import android.widget.RelativeLayout;
import org.libsdl.app.SDLActivity;

public final class FifaGameActivity extends SDLActivity {
    private static volatile FifaPerformanceOverlay activePerformanceOverlay;
    private FifaTouchControls touchControls;
    private FifaPerformanceOverlay performanceOverlay;

    public static native void nativeSetTouchPad(int leftX, int leftY, int rightX, int rightY,
                                                  int buttons, int leftTrigger, int rightTrigger);
    public static final String EXTRA_GAME_ROOT = "fifa10.game_root";
    public static final String EXTRA_USER_ROOT = "fifa10.user_root";
    public static final String EXTRA_CACHE_ROOT = "fifa10.cache_root";
    public static final String EXTRA_FPS60 = "fifa10.fps60";
    public static final String EXTRA_GPU_DRIVER = "fifa10.gpu_driver";

    static native boolean nativeSetTouchButton(int button, boolean pressed);
    static native boolean nativeSetTouchAxis(int axis, float value);
    static native float nativeGetGameFps();
    static native float nativeGetGameFrameTimeMs();

    // Called by the Vulkan presenter after a successful Android frame present.
    // The native FPS counter reads ReXGlue frame statistics directly; this callback
    // must still exist because the SDK presenter resolves it through JNI.
    public static void onNativeFramePresented() { }

    @Override
    protected void onCreate(Bundle state) {
        Diagnostics.init(this);
        Diagnostics.startNativeCapture();
        Diagnostics.setPhase("FifaGameActivity.onCreate: inicializando SDL3");
        Diagnostics.log("INFO", "FifaGameActivity.onCreate: iniciando SDL3");
        try {
            super.onCreate(state);
            setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE);
            getWindow().getDecorView().setSystemUiVisibility(
                View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION |
                View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_LAYOUT_STABLE |
                View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);
            if (mLayout != null) {
                touchControls = new FifaTouchControls(this);
                RelativeLayout.LayoutParams controlsParams = new RelativeLayout.LayoutParams(
                    RelativeLayout.LayoutParams.MATCH_PARENT, RelativeLayout.LayoutParams.MATCH_PARENT);
                mLayout.addView(touchControls, controlsParams);
                touchControls.bringToFront();
                performanceOverlay = new FifaPerformanceOverlay(this);
                activePerformanceOverlay = performanceOverlay;
                mLayout.addView(performanceOverlay, new RelativeLayout.LayoutParams(
                    RelativeLayout.LayoutParams.MATCH_PARENT, RelativeLayout.LayoutParams.MATCH_PARENT));
                performanceOverlay.bringToFront();
                Diagnostics.log("INFO", "Controles touchscreen SDL virtual gamepad adicionados");
            } else {
                Diagnostics.log("ERROR", "SDL layout indisponivel; controles touchscreen nao criados");
            }
            Diagnostics.setPhase("SDLActivity criada; aguardando SDL_main nativo");
            Diagnostics.log("INFO", "SDLActivity.onCreate terminou sem excecao");
        } catch (RuntimeException | Error error) {
            Diagnostics.exception("Excecao ao iniciar SDLActivity", error);
            throw error;
        }
    }

    @Override
    protected String[] getLibraries() {
        String[] libraries = new String[] {
            "c++_shared", "iconv", "SDL3", "rexbase", "rexppc",
            "rexkernel", "rexapp", "fifa_rexglue"
        };
        Diagnostics.log("INFO", "SDL solicitou bibliotecas nativas: " + java.util.Arrays.toString(libraries));
        return libraries;
    }

    @Override
    protected String[] getArguments() {
        String gameRoot = getIntent().getStringExtra(EXTRA_GAME_ROOT);
        String userRoot = getIntent().getStringExtra(EXTRA_USER_ROOT);
        String cacheRoot = getIntent().getStringExtra(EXTRA_CACHE_ROOT);
        boolean fps60 = getIntent().getBooleanExtra(EXTRA_FPS60, false);
        String gpuDriver = "renut";
        Diagnostics.log("INFO", "Caminhos enviados ao SDL: game=" + gameRoot + " user=" + userRoot + " cache=" + cacheRoot + " modo60fps=" + fps60 + " renderer=" + gpuDriver);
        if (gameRoot == null || userRoot == null || cacheRoot == null) {
            Diagnostics.log("WARN", "Extras de caminhos ausentes; o nativo usara os caminhos padrao do app.");
            return new String[0];
        }
        AdrenoDriverManager.Driver driver = AdrenoDriverManager.selected(this);
        java.io.File tmp = new java.io.File(getFilesDir(), "adrenotools_tmp");
        java.io.File redirect = new java.io.File(getFilesDir(), "adrenotools_redirect");
        tmp.mkdirs(); redirect.mkdirs();
        java.util.ArrayList<String> args = new java.util.ArrayList<>();
        args.add("--game_data_root=" + gameRoot);
        args.add("--user_data_root=" + userRoot);
        args.add("--cache_root=" + cacheRoot);
        args.add("--fps60=" + (fps60 ? "1" : "0"));
        args.add("--gpu_driver=" + gpuDriver);
        args.add("--adreno_hook_dir=" + getApplicationInfo().nativeLibraryDir);
        args.add("--adreno_tmp_dir=" + tmp.getAbsolutePath());
        args.add("--adreno_redirect_dir=" + redirect.getAbsolutePath());
        // The currently packaged ARM64 game sets FIFA_ADRENO_* only.
        // ReNUT/Plume reads REX_VULKAN_* via native getenv(). Set these
        // in the actual process environment before SDL calls SDL_main.
        try {
            if (driver != null) {
                String dir = driver.directory.getAbsolutePath() + java.io.File.separator;
                String hooks = getApplicationInfo().nativeLibraryDir + java.io.File.separator;
                android.system.Os.setenv("REX_VULKAN_DRIVER_DIR", dir, true);
                android.system.Os.setenv("REX_VULKAN_DRIVER_NAME", driver.libraryName, true);
                android.system.Os.setenv("REX_NATIVE_LIB_DIR", hooks, true);
                Diagnostics.log("INFO", "ReNUT environment: driver=" +
                    android.system.Os.getenv("REX_VULKAN_DRIVER_DIR") +
                    " library=" + android.system.Os.getenv("REX_VULKAN_DRIVER_NAME") +
                    " hooks=" + android.system.Os.getenv("REX_NATIVE_LIB_DIR"));
            } else {
                android.system.Os.unsetenv("REX_VULKAN_DRIVER_DIR");
                android.system.Os.unsetenv("REX_VULKAN_DRIVER_NAME");
                android.system.Os.unsetenv("REX_NATIVE_LIB_DIR");
            }
        } catch (android.system.ErrnoException e) {
            Diagnostics.log("ERROR", "ReNUT Vulkan environment setup failed: " + e);
            throw new IllegalStateException("Could not configure selected Vulkan driver", e);
        }
        if (driver != null) {
            String driverDir = driver.directory.getAbsolutePath();
            if (!driverDir.endsWith(java.io.File.separator)) driverDir += java.io.File.separator;
            args.add("--adreno_driver_dir=" + driverDir);
            args.add("--adreno_driver_lib=" + driver.libraryName);
            Diagnostics.log("INFO", "AdrenoTools solicitado: " + driver.name + " / " + driver.libraryName);
        } else {
            Diagnostics.log("INFO", "Vulkan: usando o driver padrão do fabricante");
        }
        return args.toArray(new String[0]);
    }

    // SDL can request orientation again from native window dimensions / hints.
    // Its default implementation may switch this fixed-landscape game to portrait
    // while Vulkan is presenting, destroying the Android Surface and invalidating
    // the swapchain. Keep the game surface landscape for the full activity lifetime.
    @Override
    public void setOrientationBis(int w, int h, boolean resizable, String hint) {
        if (w <= 1 || h <= 1) return;
        setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE);
        Diagnostics.log("INFO", "SDL orientation request clamped to LANDSCAPE (" + w + "x" + h + ", hint=" + hint + ")");
    }

    @Override protected void onStart() {
        super.onStart();
        Diagnostics.log("INFO", "FifaGameActivity.onStart");
    }

    @Override protected void onResume() {
        super.onResume();
        setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE);
        Diagnostics.log("INFO", "FifaGameActivity.onResume em landscape");
    }

    @Override public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            getWindow().getDecorView().setSystemUiVisibility(
                View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION |
                View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_LAYOUT_STABLE |
                View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);
        }
    }

    @Override protected void onPause() {
        Diagnostics.log("INFO", "FifaGameActivity.onPause");
        super.onPause();
    }

    @Override protected void onStop() {
        Diagnostics.log("INFO", "FifaGameActivity.onStop");
        super.onStop();
    }

    @Override protected void onDestroy() {
        activePerformanceOverlay = null;
        Diagnostics.log("INFO", "FifaGameActivity.onDestroy");
        super.onDestroy();
    }
}
