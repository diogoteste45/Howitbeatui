package com.falido34.fifa10recomp;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.database.Cursor;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.DocumentsContract;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.Spinner;
import android.widget.ArrayAdapter;
import android.widget.AdapterView;
import android.widget.TextView;

import java.io.File;
import java.io.FileOutputStream;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.io.IOException;
import java.io.InputStream;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.atomic.AtomicInteger;

public class MainActivity extends Activity {
    private static final int PICK_GAME = 4101;
    private static final int PICK_ADRENO_DRIVER = 4102;
    private static final String PREFS = "fifa10_settings";
    private static final String GAME_URI = "game_tree_uri";
    private static final String IMPORTED_GAME = "imported_game_root";
    private static final String IMPORTED_USER = "imported_user_root";
    private static final String IMPORTED_CACHE = "imported_cache_root";
    private static final String LAUNCH_PENDING = "game_launch_pending";

    private final ExecutorService importer = Executors.newSingleThreadExecutor();
    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private TextView selectedFolder;
    private TextView status;
    private Button startGame;
    private Button launchGame;
    private Switch fps60Switch;
    private Spinner gpuRendererSpinner;
    private Spinner adrenoDriverSpinner;
    private TextView adrenoDriverStatus;
    private java.util.List<AdrenoDriverManager.Driver> adrenoDrivers = new java.util.ArrayList<>();
    private boolean loadingAdrenoDrivers;

    private int dp(float value) { return (int)(value * getResources().getDisplayMetrics().density + 0.5f); }

    private GradientDrawable shape(int color, int stroke) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(color); d.setCornerRadius(dp(16));
        if (stroke != 0) d.setStroke(dp(1), stroke);
        return d;
    }

    private TextView text(String value, int size, int color, boolean bold) {
        TextView v = new TextView(this);
        v.setText(value); v.setTextSize(size); v.setTextColor(color);
        if (bold) v.setTypeface(Typeface.DEFAULT, Typeface.BOLD);
        return v;
    }

    private Button button(String label) {
        Button b = new Button(this);
        b.setText(label); b.setAllCaps(false); b.setTextSize(15);
        b.setTextColor(Color.WHITE); b.setBackground(shape(0xFF176B91, 0));
        return b;
    }

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        Diagnostics.init(this);
        Diagnostics.setPhase("MainActivity.onCreate: launcher iniciado");
        Diagnostics.log("INFO", "MainActivity.onCreate: launcher iniciado");
        Diagnostics.log("INFO", "GPU/OpenGL detectada: " + AdrenoDriverManager.detectedGpuDescription());
        getWindow().getDecorView().setSystemUiVisibility(
            View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION |
            View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_LAYOUT_STABLE |
            View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);
        getWindow().setStatusBarColor(0xFF080D18);
        getWindow().setNavigationBarColor(0xFF080D18);

        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(24), dp(22), dp(24), dp(24));
        root.setBackgroundColor(0xFF080D18);
        scroll.addView(root);

        TextView brand = text("FIFA 10", 32, Color.WHITE, true);
        root.addView(brand);
        TextView subtitle = text("RECOMP  •  ANDROID ARM64", 12, 0xFF63C9ED, true);
        LinearLayout.LayoutParams subp = new LinearLayout.LayoutParams(-2, -2);
        subp.topMargin = dp(4); root.addView(subtitle, subp);

        TextView intro = text("FIFA 10 recompilado nativamente para Android.", 16, 0xFFCFD8E6, false);
        LinearLayout.LayoutParams ip = new LinearLayout.LayoutParams(-1, -2);
        ip.topMargin = dp(22); root.addView(intro, ip);

        LinearLayout panel = new LinearLayout(this);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setPadding(dp(18), dp(18), dp(18), dp(18));
        panel.setBackground(shape(0xFF121D2D, 0xFF263A52));
        LinearLayout.LayoutParams pp = new LinearLayout.LayoutParams(-1, -2);
        pp.topMargin = dp(22); root.addView(panel, pp);

        panel.addView(text("ARQUIVOS DO JOGO", 13, 0xFF63C9ED, true));
        selectedFolder = text("Nenhuma pasta selecionada", 14, 0xFFE6EDF7, false);
        LinearLayout.LayoutParams fp = new LinearLayout.LayoutParams(-1, -2);
        fp.topMargin = dp(12); panel.addView(selectedFolder, fp);

        Button choose = button("Selecionar pasta do FIFA 10");
        LinearLayout.LayoutParams cp = new LinearLayout.LayoutParams(-1, -2);
        cp.topMargin = dp(16); panel.addView(choose, cp);
        choose.setOnClickListener(v -> {
            Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
            i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION |
                       Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
            startActivityForResult(i, PICK_GAME);
        });

        startGame = button("Importar arquivos do FIFA 10");
        startGame.setEnabled(false);
        LinearLayout.LayoutParams gp = new LinearLayout.LayoutParams(-1, -2);
        gp.topMargin = dp(12); panel.addView(startGame, gp);
        startGame.setOnClickListener(v -> importGameFiles());

        launchGame = button("▶  INICIAR FIFA 10");
        launchGame.setTextSize(17);
        launchGame.setBackground(shape(0xFF168447, 0));
        launchGame.setEnabled(false);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
        lp.topMargin = dp(12); panel.addView(launchGame, lp);
        launchGame.setOnClickListener(v -> launchImportedGame());

        fps60Switch = new Switch(this);
        fps60Switch.setText("Ativar modo 60 FPS");
        fps60Switch.setTextColor(0xFFE6EDF7);
        fps60Switch.setTextSize(15);
        fps60Switch.setPadding(0, dp(12), 0, dp(4));
        android.content.SharedPreferences fpsPrefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        if (!fpsPrefs.getBoolean("fps60_auto_enable_migrated", false)) {
            fpsPrefs.edit().putBoolean("fps60_enabled", true)
                    .putBoolean("fps60_auto_enable_migrated", true).apply();
        }
        fps60Switch.setChecked(fpsPrefs.getBoolean("fps60_enabled", true));
        fps60Switch.setOnCheckedChangeListener((button, checked) -> {
            getSharedPreferences(PREFS, MODE_PRIVATE).edit().putBoolean("fps60_enabled", checked).apply();
            status.setText(checked ? "Modo 60 FPS ativado. Feche e inicie o jogo novamente para aplicar." :
                                     "Limite explícito de 60 FPS desativado.");
            Diagnostics.log("INFO", "Modo 60 FPS alterado: " + checked);
        });
        LinearLayout.LayoutParams fpsParams = new LinearLayout.LayoutParams(-1, -2);
        fpsParams.topMargin = dp(8);
        panel.addView(fps60Switch, fpsParams);

        LinearLayout rendererPanel = new LinearLayout(this);
        rendererPanel.setOrientation(LinearLayout.VERTICAL);
        rendererPanel.setPadding(dp(18), dp(18), dp(18), dp(18));
        rendererPanel.setBackground(shape(0xFF121D2D, 0xFF263A52));
        LinearLayout.LayoutParams rendererParams = new LinearLayout.LayoutParams(-1, -2);
        rendererParams.topMargin = dp(16);
        root.addView(rendererPanel, rendererParams);
        rendererPanel.addView(text("RENDERIZADOR XENOS", 13, 0xFF63C9ED, true));
        rendererPanel.addView(text("Renut: caminho D3D9 nativo experimental sobre Vulkan. Vulkan: renderizador Xenia de compatibilidade.", 13, 0xFFCFD8E6, false));
        gpuRendererSpinner = new Spinner(this);
        String[] renderers = {"Renut (experimental D3D)", "Vulkan (compatibilidade)"};
        gpuRendererSpinner.setAdapter(new ArrayAdapter<>(this, android.R.layout.simple_spinner_dropdown_item, renderers));
        String savedRenderer = getSharedPreferences(PREFS, MODE_PRIVATE).getString("gpu_renderer", "renut");
        gpuRendererSpinner.setSelection("vulkan".equals(savedRenderer) ? 1 : 0);
        gpuRendererSpinner.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            @Override public void onItemSelected(AdapterView<?> parent, View view, int position, long id) {
                String value = position == 1 ? "vulkan" : "renut";
                getSharedPreferences(PREFS, MODE_PRIVATE).edit().putString("gpu_renderer", value).apply();
                Diagnostics.log("INFO", "Renderizador Xenos selecionado: " + value);
            }
            @Override public void onNothingSelected(AdapterView<?> parent) { }
        });
        rendererPanel.addView(gpuRendererSpinner);

        LinearLayout driverPanel = new LinearLayout(this);
        driverPanel.setOrientation(LinearLayout.VERTICAL);
        driverPanel.setPadding(dp(18), dp(18), dp(18), dp(18));
        driverPanel.setBackground(shape(0xFF121D2D, 0xFF263A52));
        LinearLayout.LayoutParams driverPanelParams = new LinearLayout.LayoutParams(-1, -2);
        driverPanelParams.topMargin = dp(16);
        root.addView(driverPanel, driverPanelParams);
        driverPanel.addView(text("GPU • DRIVER VULKAN", 13, 0xFF63C9ED, true));
        TextView driverHelp = text("GPU detectada: " + AdrenoDriverManager.detectedGpuDescription() + ". Adreno aceita drivers Qualcomm e pacotes Turnip compatíveis com sua geração. Mali, PowerVR, Xclipse e outras GPUs usam o Vulkan fornecido pelo fabricante; Turnip não é universal.", 13, 0xFFCFD8E6, false);
        LinearLayout.LayoutParams driverHelpParams = new LinearLayout.LayoutParams(-1, -2);
        driverHelpParams.topMargin = dp(8);
        driverPanel.addView(driverHelp, driverHelpParams);
        adrenoDriverSpinner = new Spinner(this);
        LinearLayout.LayoutParams driverSpinnerParams = new LinearLayout.LayoutParams(-1, -2);
        driverSpinnerParams.topMargin = dp(12);
        driverPanel.addView(adrenoDriverSpinner, driverSpinnerParams);
        Button importDriver = button("IMPORTAR DRIVER VULKAN (.ZIP)");
        importDriver.setBackground(shape(0xFF344B68, 0));
        LinearLayout.LayoutParams importDriverParams = new LinearLayout.LayoutParams(-1, -2);
        importDriverParams.topMargin = dp(10);
        driverPanel.addView(importDriver, importDriverParams);
        Button removeDriver = button("REMOVER DRIVER IMPORTADO");
        removeDriver.setBackground(shape(0xFF5B3440, 0));
        LinearLayout.LayoutParams removeDriverParams = new LinearLayout.LayoutParams(-1, -2);
        removeDriverParams.topMargin = dp(8);
        driverPanel.addView(removeDriver, removeDriverParams);
        removeDriver.setOnClickListener(v -> {
            int position = adrenoDriverSpinner == null ? 0 : adrenoDriverSpinner.getSelectedItemPosition();
            if (position <= 0 || position > adrenoDrivers.size()) {
                adrenoDriverStatus.setText("Selecione primeiro um driver importado para removê-lo.");
                return;
            }
            AdrenoDriverManager.Driver selected = adrenoDrivers.get(position - 1);
            new AlertDialog.Builder(MainActivity.this)
                .setTitle("Remover driver Vulkan?")
                .setMessage("O pacote " + selected.name + " será apagado do armazenamento do aplicativo.")
                .setNegativeButton("Cancelar", null)
                .setPositiveButton("Remover", (dialog, which) -> {
                    AdrenoDriverManager.deleteTree(selected.directory);
                    getSharedPreferences(PREFS, MODE_PRIVATE).edit().putString(AdrenoDriverManager.PREF_SELECTED, "").apply();
                    refreshAdrenoDrivers("");
                    adrenoDriverStatus.setText("Driver removido. O Vulkan padrão do fabricante será usado na próxima inicialização.");
                    Diagnostics.log("INFO", "Pacote AdrenoTools removido: " + selected.id);
                }).show();
        });
        importDriver.setOnClickListener(v -> {
            Intent pick = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            pick.addCategory(Intent.CATEGORY_OPENABLE);
            pick.setType("*/*");
            pick.putExtra(Intent.EXTRA_MIME_TYPES, new String[] {
                "application/zip", "application/x-zip-compressed", "application/octet-stream"
            });
            pick.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            startActivityForResult(pick, PICK_ADRENO_DRIVER);
        });
        adrenoDriverStatus = text("Driver do sistema selecionado (Qualcomm).", 12, 0xFF9FB0C5, false);
        LinearLayout.LayoutParams driverStatusParams = new LinearLayout.LayoutParams(-1, -2);
        driverStatusParams.topMargin = dp(10);
        driverPanel.addView(adrenoDriverStatus, driverStatusParams);

        LinearLayout runtime = new LinearLayout(this);
        runtime.setOrientation(LinearLayout.VERTICAL);
        runtime.setPadding(dp(18), dp(18), dp(18), dp(18));
        runtime.setBackground(shape(0xFF121D2D, 0xFF263A52));
        LinearLayout.LayoutParams rp = new LinearLayout.LayoutParams(-1, -2);
        rp.topMargin = dp(16); root.addView(runtime, rp);
        runtime.addView(text("ESTADO DO PROJETO", 13, 0xFF63C9ED, true));
        status = text("Selecione a pasta com default.xex e fifadllzf.xex (ou fifadllzf.dll).", 14, 0xFFE6EDF7, false);
        LinearLayout.LayoutParams sp = new LinearLayout.LayoutParams(-1, -2);
        sp.topMargin = dp(12); runtime.addView(status, sp);

        Button exportLog = button("SALVAR LOG COMPLETO EM DOWNLOADS");
        exportLog.setBackground(shape(0xFF344B68, 0));
        LinearLayout.LayoutParams logp = new LinearLayout.LayoutParams(-1, -2);
        logp.topMargin = dp(14);
        runtime.addView(exportLog, logp);
        exportLog.setOnClickListener(v -> exportDiagnosticLog());

        TextView footer = text("FIFA 10 Recomp • Android ARM64 / Vulkan", 11, 0xFF718096, false);
        footer.setGravity(Gravity.CENTER);
        LinearLayout.LayoutParams fp2 = new LinearLayout.LayoutParams(-1, -2);
        fp2.topMargin = dp(28); root.addView(footer, fp2);
        setContentView(scroll);
        restoreFolder();
        refreshAdrenoDrivers(null);
    }

    @Override protected void onResume() {
        super.onResume();
        if (getSharedPreferences(PREFS, MODE_PRIVATE).getBoolean(LAUNCH_PENDING, false)) {
            getSharedPreferences(PREFS, MODE_PRIVATE).edit().putBoolean(LAUNCH_PENDING, false).apply();
            Diagnostics.log("INFO", "Retorno ao launcher detectado; gerando relatorio automatico da ultima execucao.");
            exportDiagnosticLog();
        }
    }

    private void exportDiagnosticLog() {
        try {
            Uri report = Diagnostics.exportToDownloads(this);
            status.setText("Log e capturas Renut salvos em Downloads/FIFA10Recomp.");
            Diagnostics.log("INFO", "Usuario confirmou exportacao do relatorio: " + report);
        } catch (Exception e) {
            Diagnostics.exception("Falha ao exportar log para Downloads", e);
            status.setText("Nao foi possivel salvar o log: " + e.getMessage());
        }
    }

    private void restoreFolder() {
        String saved = getSharedPreferences(PREFS, MODE_PRIVATE).getString(GAME_URI, null);
        if (saved != null) {
            Uri uri = Uri.parse(saved);
            selectedFolder.setText("Pasta vinculada: " + uri.getLastPathSegment());
            startGame.setEnabled(true);
        }
        String imported = getSharedPreferences(PREFS, MODE_PRIVATE).getString(IMPORTED_GAME, null);
        if (imported != null && new File(imported, "default.xex").isFile()) {
            launchGame.setEnabled(true);
            status.setText("FIFA 10 já importado. Toque em INICIAR FIFA 10.");
        }
    }

    @Override protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == PICK_ADRENO_DRIVER && resultCode == RESULT_OK && data != null) {
            Uri driverZip = data.getData();
            if (driverZip != null) importAdrenoDriver(driverZip);
            return;
        }
        if (requestCode == PICK_GAME && resultCode == RESULT_OK && data != null) {
            Uri uri = data.getData();
            int flags = data.getFlags() & (Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
            getContentResolver().takePersistableUriPermission(uri, flags);
            getSharedPreferences(PREFS, MODE_PRIVATE).edit().putString(GAME_URI, uri.toString()).apply();
            selectedFolder.setText("Pasta vinculada: " + uri.getLastPathSegment());
            status.setText("Pasta selecionada. Toque em Importar e iniciar.");
            startGame.setEnabled(true);
        }
    }

    private void refreshAdrenoDrivers(String preferredId) {
        if (adrenoDriverSpinner == null) return;
        loadingAdrenoDrivers = true;
        adrenoDrivers = AdrenoDriverManager.list(this);
        java.util.ArrayList<String> labels = new java.util.ArrayList<>();
        labels.add("Driver Vulkan padrão do fabricante");
        for (AdrenoDriverManager.Driver driver : adrenoDrivers) labels.add(driver.toString());
        ArrayAdapter<String> adapter = new ArrayAdapter<>(this, android.R.layout.simple_spinner_item, labels);
        adapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        adrenoDriverSpinner.setAdapter(adapter);
        String selectedId = preferredId;
        if (selectedId == null) selectedId = getSharedPreferences(PREFS, MODE_PRIVATE).getString(AdrenoDriverManager.PREF_SELECTED, "");
        int selectedPosition = 0;
        for (int i = 0; i < adrenoDrivers.size(); i++) {
            if (adrenoDrivers.get(i).id.equals(selectedId)) { selectedPosition = i + 1; break; }
        }
        adrenoDriverSpinner.setSelection(selectedPosition, false);
        adrenoDriverSpinner.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            @Override public void onItemSelected(AdapterView<?> parent, View view, int position, long id) {
                if (loadingAdrenoDrivers) return;
                String driverId = position == 0 ? "" : adrenoDrivers.get(position - 1).id;
                getSharedPreferences(PREFS, MODE_PRIVATE).edit().putString(AdrenoDriverManager.PREF_SELECTED, driverId).apply();
                if (position == 0) adrenoDriverStatus.setText("Driver Vulkan do fabricante selecionado. Será usado na próxima inicialização.");
                else {
                    AdrenoDriverManager.Driver d = adrenoDrivers.get(position - 1);
                    adrenoDriverStatus.setText(d.compatible ? ("Selecionado: " + d.name + " • " + d.vendor + ". Aplicação na próxima inicialização.") : ("INCOMPATÍVEL com " + AdrenoDriverManager.detectedGpuDescription() + ". O jogo usará o driver Qualcomm do sistema."));
                }
                Diagnostics.log("INFO", "Driver Vulkan selecionado: " + (driverId.isEmpty() ? "system" : driverId));
            }
            @Override public void onNothingSelected(AdapterView<?> parent) { }
        });
        loadingAdrenoDrivers = false;
        if (selectedPosition == 0) adrenoDriverStatus.setText("Driver Vulkan do fabricante selecionado.");
        else {
            AdrenoDriverManager.Driver d = adrenoDrivers.get(selectedPosition - 1);
            adrenoDriverStatus.setText(d.compatible ? ("Selecionado: " + d.name + " • " + d.vendor + ". Aplicação na próxima inicialização.") : ("INCOMPATÍVEL com " + AdrenoDriverManager.detectedGpuDescription() + ". O jogo usará o driver Qualcomm do sistema."));
        }
    }

    private void importAdrenoDriver(Uri zipUri) {
        adrenoDriverStatus.setText("Validando e importando o pacote de driver...");
        Diagnostics.log("INFO", "Importação de pacote AdrenoTools iniciada: " + zipUri);
        importer.execute(() -> {
            try {
                AdrenoDriverManager.Driver driver = AdrenoDriverManager.install(this, zipUri);
                getSharedPreferences(PREFS, MODE_PRIVATE).edit()
                        .putString(AdrenoDriverManager.PREF_SELECTED, driver.id).apply();
                mainHandler.post(() -> {
                    refreshAdrenoDrivers(driver.id);
                    adrenoDriverStatus.setText("Importado e selecionado: " + driver.name + ". Feche e inicie o jogo para carregar.");
                    Diagnostics.log("INFO", "Driver Vulkan importado e selecionado: " + driver.name + " / " + driver.libraryName);
                });
            } catch (Exception e) {
                Diagnostics.exception("Falha ao importar pacote de driver Vulkan", e);
                mainHandler.post(() -> adrenoDriverStatus.setText("Falha ao importar driver: " + e.getMessage()));
            }
        });
    }

    private void importGameFiles() {
        Diagnostics.log("INFO", "Importacao solicitada pelo usuario");
        String saved = getSharedPreferences(PREFS, MODE_PRIVATE).getString(GAME_URI, null);
        if (saved == null) {
            status.setText("Selecione primeiro a pasta do FIFA 10.");
            return;
        }
        final Uri tree = Uri.parse(saved);
        startGame.setEnabled(false);
        status.setText("Importando os arquivos do jogo para o armazenamento do aplicativo...");
        importer.execute(() -> {
            try {
                File appFiles = getExternalFilesDir(null);
                if (appFiles == null) appFiles = getFilesDir();
                File destination = new File(appFiles, "FIFA10Game");
                if (!destination.exists() && !destination.mkdirs()) {
                    throw new IOException("Não foi possível criar a pasta do jogo.");
                }
                AtomicInteger copied = new AtomicInteger();
                Diagnostics.log("INFO", "Copiando arquivos para " + destination.getAbsolutePath());
                copyTree(tree, DocumentsContract.getTreeDocumentId(tree), destination, copied);
                Diagnostics.log("INFO", "Copia concluida. Arquivos copiados/verificados=" + copied.get());
                File gameRoot = findGameRoot(destination, 5);
                if (gameRoot == null) {
                    throw new IOException("Não encontrei default.xex e fifadllzf.xex (ou fifadllzf.dll) na pasta importada.");
                }
                File moduleXex = new File(gameRoot, "fifadllzf.xex");
                File moduleDll = new File(gameRoot, "fifadllzf.dll");
                if (!moduleXex.isFile() && moduleDll.isFile()) {
                    Files.copy(moduleDll.toPath(), moduleXex.toPath(), StandardCopyOption.REPLACE_EXISTING);
                }
                File userData = new File(appFiles, "FIFA10UserData");
                if (!userData.exists() && !userData.mkdirs()) {
                    throw new IOException("Não foi possível criar a pasta dos saves.");
                }
                File cacheData = new File(appFiles, "FIFA10Cache");
                if (!cacheData.exists() && !cacheData.mkdirs()) {
                    throw new IOException("Não foi possível criar a pasta de cache gráfico.");
                }
                Diagnostics.log("INFO", "Arquivos do jogo validados: default.xex=" + new File(gameRoot, "default.xex").length() +
                    " bytes; modulo=" + (moduleXex.isFile() ? moduleXex.getName() : moduleDll.getName()) +
                    " tamanho=" + (moduleXex.isFile() ? moduleXex.length() : moduleDll.length()));
                final String gamePath = gameRoot.getAbsolutePath();
                final String userPath = userData.getAbsolutePath();
                final String cachePath = cacheData.getAbsolutePath();
                getSharedPreferences(PREFS, MODE_PRIVATE).edit()
                    .putString(IMPORTED_GAME, gamePath)
                    .putString(IMPORTED_USER, userPath)
                    .putString(IMPORTED_CACHE, cachePath).apply();
                Diagnostics.log("INFO", "Importacao concluida. game=" + gamePath + " user=" + userPath + " cache=" + cachePath);
                mainHandler.post(() -> {
                    status.setText("Importação concluída. Agora toque em INICIAR FIFA 10.");
                    startGame.setEnabled(true);
                    launchGame.setEnabled(true);
                });
            } catch (Exception e) {
                Diagnostics.exception("Falha durante importacao dos arquivos", e);
                mainHandler.post(() -> {
                    status.setText("Falha ao importar: " + e.getMessage());
                    startGame.setEnabled(true);
                });
            }
        });
    }


    private void launchImportedGame() {
        Diagnostics.log("INFO", "Usuario tocou em INICIAR FIFA 10");
        android.content.SharedPreferences prefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        String gamePath = prefs.getString(IMPORTED_GAME, null);
        String userPath = prefs.getString(IMPORTED_USER, null);
        String cachePath = prefs.getString(IMPORTED_CACHE, null);
        if (gamePath == null || !new File(gamePath, "default.xex").isFile()) {
            Diagnostics.log("ERROR", "Inicio cancelado: default.xex nao encontrado em " + gamePath);
            status.setText("Importe os arquivos do FIFA 10 antes de iniciar.");
            launchGame.setEnabled(false);
            return;
        }
        Diagnostics.log("INFO", "Abrindo FifaGameActivity. game=" + gamePath + " user=" + userPath + " cache=" + cachePath);
        getSharedPreferences(PREFS, MODE_PRIVATE).edit().putBoolean(LAUNCH_PENDING, true).apply();
        Diagnostics.setPhase("MainActivity: abrindo FifaGameActivity / carregamento SDL pendente");
        Intent launch = new Intent(MainActivity.this, FifaGameActivity.class);
        launch.putExtra(FifaGameActivity.EXTRA_GAME_ROOT, gamePath);
        launch.putExtra(FifaGameActivity.EXTRA_USER_ROOT, userPath);
        launch.putExtra(FifaGameActivity.EXTRA_CACHE_ROOT, cachePath);
        launch.putExtra(FifaGameActivity.EXTRA_FPS60,
            prefs.getBoolean("fps60_enabled", true));
        launch.putExtra(FifaGameActivity.EXTRA_GPU_DRIVER,
            prefs.getString("gpu_renderer", "renut"));
        try {
            startActivity(launch);
            Diagnostics.log("INFO", "Intent para FifaGameActivity enviado com sucesso");
        } catch (Exception e) {
            Diagnostics.exception("Falha ao abrir FifaGameActivity", e);
            status.setText("Falha ao abrir o jogo: " + e.getMessage());
        }
    }

    private void copyTree(Uri tree, String parentId, File destination, AtomicInteger copied) throws IOException {
        if (!destination.exists() && !destination.mkdirs()) {
            throw new IOException("Não foi possível criar " + destination.getName());
        }
        String[] columns = {
            DocumentsContract.Document.COLUMN_DOCUMENT_ID,
            DocumentsContract.Document.COLUMN_DISPLAY_NAME,
            DocumentsContract.Document.COLUMN_MIME_TYPE,
            DocumentsContract.Document.COLUMN_SIZE
        };
        Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, parentId);
        try (Cursor cursor = getContentResolver().query(children, columns, null, null, null)) {
            if (cursor == null) throw new IOException("O Android não conseguiu ler a pasta selecionada.");
            while (cursor.moveToNext()) {
                String documentId = cursor.getString(0);
                String name = cursor.getString(1);
                String mime = cursor.getString(2);
                if (name == null || name.isEmpty() || name.equals(".") || name.equals("..")) continue;
                name = name.replace("/", "_").replace("\\", "_");
                File output = new File(destination, name);
                String parentPath = destination.getCanonicalPath() + File.separator;
                if (!output.getCanonicalPath().startsWith(parentPath)) continue;

                if (DocumentsContract.Document.MIME_TYPE_DIR.equals(mime)) {
                    copyTree(tree, documentId, output, copied);
                } else {
                    long expectedSize = cursor.isNull(3) ? -1 : cursor.getLong(3);
                    if (output.isFile() && expectedSize >= 0 && output.length() == expectedSize) {
                        copied.incrementAndGet();
                        continue;
                    }
                    Uri document = DocumentsContract.buildDocumentUriUsingTree(tree, documentId);
                    try (InputStream input = getContentResolver().openInputStream(document);
                         FileOutputStream stream = new FileOutputStream(output)) {
                        if (input == null) throw new IOException("Não foi possível abrir " + name);
                        byte[] buffer = new byte[131072];
                        int read;
                        while ((read = input.read(buffer)) != -1) stream.write(buffer, 0, read);
                    }
                    int count = copied.incrementAndGet();
                    if (count % 24 == 0) {
                        final int progress = count;
                        mainHandler.post(() -> status.setText("Importando arquivos... " + progress + " concluídos"));
                    }
                }
            }
        }
    }

    private File findGameRoot(File folder, int depth) {
        if (new File(folder, "default.xex").isFile() &&
            (new File(folder, "fifadllzf.xex").isFile() || new File(folder, "fifadllzf.dll").isFile())) return folder;
        if (depth <= 0) return null;
        File[] children = folder.listFiles(File::isDirectory);
        if (children == null) return null;
        for (File child : children) {
            File found = findGameRoot(child, depth - 1);
            if (found != null) return found;
        }
        return null;
    }
}
