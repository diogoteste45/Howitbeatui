package com.falido34.fifa10recomp;

import android.app.Activity;
import android.app.ActivityManager;
import android.app.ApplicationExitInfo;
import android.content.ContentValues;
import android.content.Context;
import android.net.Uri;
import android.os.Build;
import android.os.Environment;
import android.provider.MediaStore;
import android.util.Log;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;

/** Persistent diagnostics for Java and native startup. */
public final class Diagnostics {
    private static final String TAG = "FIFA10-DIAG";
    private static final Object LOCK = new Object();
    private static File logFile;
    private static File phaseFile;
    private static volatile Process nativeCapture;
    private static volatile boolean capturingNative;
    private static volatile boolean initialized;
    private static volatile String currentPhase = "launcher";
    private static volatile int lastThermalStatus = -1, lastBatteryTempC = -1, lastCpuTempC = -1, lastGpuTempC = -1;
    private static volatile float lastThermalHeadroom = Float.NaN;

    private Diagnostics() {}

    public static void init(Context context) {
        synchronized (LOCK) {
            if (initialized) return;
            File dir = context.getExternalFilesDir("diagnostics");
            if (dir == null) dir = new File(context.getFilesDir(), "diagnostics");
            if (!dir.exists()) dir.mkdirs();
            logFile = new File(dir, "FIFA10-diagnostic.log");
            phaseFile = new File(dir, "last-phase.txt");
            if (phaseFile.isFile()) {
                try {
                    currentPhase = new String(java.nio.file.Files.readAllBytes(phaseFile.toPath()), StandardCharsets.UTF_8).trim();
                } catch (Exception ignored) {}
            }
            initialized = true;
            append("INFO", "========== NOVA SESSAO ==========");
            append("INFO", "Android=" + Build.VERSION.RELEASE + " SDK=" + Build.VERSION.SDK_INT +
                    " modelo=" + Build.MODEL + " ABI=" + Build.SUPPORTED_ABIS[0]);
            append("INFO", "Pacote=" + context.getPackageName());
            final Thread.UncaughtExceptionHandler previous = Thread.getDefaultUncaughtExceptionHandler();
            Thread.setDefaultUncaughtExceptionHandler((thread, error) -> {
                exception("UNCAUGHT_THREAD_" + thread.getName(), error);
                if (previous != null) previous.uncaughtException(thread, error);
            });
        }
    }

    // Capture the app's own native logs while the game is alive. Android
    // exposes only the new process's logcat after SwipeUpClean.
    public static synchronized void startNativeCapture() {
        if (capturingNative || logFile == null) return;
        capturingNative = true;
        final File first = new File(logFile.getParentFile(), "native-startup.log");
        final File tail = new File(logFile.getParentFile(), "native-tail.log");
        final File previous = new File(logFile.getParentFile(), "native-tail.previous.log");
        Thread thread = new Thread(() -> {
            Process p = null;
            try {
                p = new ProcessBuilder("/system/bin/logcat", "--pid=" + android.os.Process.myPid(),
                    "-v", "threadtime", "-T", "1").redirectErrorStream(true).start();
                nativeCapture = p;
                previous.delete();
                try (BufferedReader reader = new BufferedReader(new InputStreamReader(p.getInputStream(), StandardCharsets.UTF_8));
                     FileOutputStream startup = new FileOutputStream(first, false)) {
                    long startBytes = 0;
                    long tailBytes = 0;
                    FileOutputStream current = new FileOutputStream(tail, false);
                    try {
                        String line;
                        while ((line = reader.readLine()) != null) {
                            byte[] bytes = (line + "\n").getBytes(StandardCharsets.UTF_8);
                            if (startBytes < 262144) {
                                startup.write(bytes);
                                startBytes += bytes.length;
                            }
                            if (tailBytes + bytes.length > 1048576) {
                                current.close();
                                previous.delete();
                                tail.renameTo(previous);
                                current = new FileOutputStream(tail, false);
                                tailBytes = 0;
                            }
                            current.write(bytes);
                            tailBytes += bytes.length;
                        }
                    } finally {
                        current.close();
                    }
                }
            } catch (Exception e) {
                Log.w(TAG, "Native log capture unavailable", e);
            } finally {
                if (p != null) p.destroy();
                nativeCapture = null;
                capturingNative = false;
            }
        }, "FIFA10-native-log");
        thread.setDaemon(true);
        thread.start();
    }

    private static void appendSavedNativeLog(StringBuilder report) {
        if (logFile == null) return;
        report.append("\n=== LOG NATIVO SALVO DURANTE O JOGO ===\n");
        for (String name : new String[]{"native-startup.log", "native-tail.previous.log", "native-tail.log"}) {
            File file = new File(logFile.getParentFile(), name);
            if (!file.isFile()) continue;
            try {
                report.append("--- ").append(name).append(" ---\n");
                report.append(new String(java.nio.file.Files.readAllBytes(file.toPath()), StandardCharsets.UTF_8));
            } catch (Exception e) {
                report.append("Falha ao ler log nativo: ").append(e).append('\n');
            }
        }
    }

    public static void log(String level, String message) {
        append(level, message);
    }

    public static void updateThermal(int status, float headroom, int batteryTempC,
                                     int cpuTempC, int gpuTempC) {
        lastThermalStatus = status;
        lastThermalHeadroom = headroom;
        lastBatteryTempC = batteryTempC;
        lastCpuTempC = cpuTempC;
        lastGpuTempC = gpuTempC;
    }

    public static void setPhase(String phase) {
        currentPhase = phase == null ? "unknown" : phase;
        synchronized (LOCK) {
            if (phaseFile != null) {
                try (FileOutputStream out = new FileOutputStream(phaseFile, false)) {
                    out.write(currentPhase.getBytes(StandardCharsets.UTF_8));
                    out.getFD().sync();
                } catch (Exception e) {
                    Log.e(TAG, "Nao foi possivel persistir a fase", e);
                }
            }
        }
        append("PHASE", currentPhase);
    }

    public static void exception(String where, Throwable error) {
        if (error == null) return;
        StringBuilder b = new StringBuilder(where).append(": ").append(Log.getStackTraceString(error));
        append("ERROR", b.toString());
        Log.e(TAG, where, error);
    }

    private static void append(String level, String message) {
        String line = new SimpleDateFormat("yyyy-MM-dd HH:mm:ss.SSS", Locale.US).format(new Date()) +
                " [" + level + "] " + String.valueOf(message) + "\n";
        Log.println("ERROR".equals(level) ? Log.ERROR : ("WARN".equals(level) ? Log.WARN : Log.INFO), TAG, String.valueOf(message));
        synchronized (LOCK) {
            if (logFile == null) return;
            try (FileOutputStream out = new FileOutputStream(logFile, true)) {
                out.write(line.getBytes(StandardCharsets.UTF_8));
                out.getFD().sync();
            } catch (Exception e) {
                Log.e(TAG, "Nao foi possivel gravar o arquivo de diagnostico", e);
            }
        }
    }

    private static void appendGameFileReport(Activity activity, StringBuilder report) {
        File appFiles = activity.getExternalFilesDir(null);
        if (appFiles == null) appFiles = activity.getFilesDir();
        File game = new File(appFiles, "FIFA10Game");
        report.append("\nArquivos do jogo em: ").append(game.getAbsolutePath()).append("\n");
        String[] expected = {"default.xex", "fifadllzf.xex", "fifadllzf.dll"};
        for (String name : expected) {
            File file = new File(game, name);
            report.append(name).append(": exists=").append(file.isFile())
                .append(" size=").append(file.isFile() ? file.length() : 0).append(" bytes\n");
        }
        report.append("Arquivos .big encontrados (ate 4 niveis):\n");
        appendBigFiles(game, report, 0);
        for (String folder : new String[] {"FIFA10UserData", "FIFA10Cache"}) {
            File path = new File(appFiles, folder);
            report.append(folder).append(": exists=").append(path.isDirectory())
                .append(" path=").append(path.getAbsolutePath()).append("\n");
        }
    }

    private static void appendBigFiles(File folder, StringBuilder report, int depth) {
        if (folder == null || depth > 4) return;
        File[] entries = folder.listFiles();
        if (entries == null) return;
        for (File entry : entries) {
            if (entry.isDirectory()) appendBigFiles(entry, report, depth + 1);
            else if (entry.getName().toLowerCase(Locale.ROOT).endsWith(".big")) {
                report.append(entry.getAbsolutePath()).append(" | ").append(entry.length()).append(" bytes\n");
            }
        }
    }

    public static Uri exportToDownloads(Activity activity) throws Exception {
        init(activity);
        append("INFO", "Exportacao solicitada pelo usuario.");
        StringBuilder report = new StringBuilder();
        report.append("FIFA 10 RECOMP - RELATORIO DE DIAGNOSTICO\n");
        report.append("Gerado em: ").append(new Date()).append("\n\n");
        report.append("=== REGISTRO PERSISTENTE DO APP ===\n");
        synchronized (LOCK) {
            if (logFile != null && logFile.isFile()) {
                report.append(new String(java.nio.file.Files.readAllBytes(logFile.toPath()), StandardCharsets.UTF_8));
            } else report.append("Arquivo persistente ainda nao criado.\n");
        }
        report.append("\n=== FASE E AMBIENTE DO DISPOSITIVO ===\n");
        report.append("Ultima fase Java registrada: ").append(currentPhase).append("\n");
        report.append("Android: ").append(Build.VERSION.RELEASE).append(" (API ").append(Build.VERSION.SDK_INT).append(")\n");
        report.append("Modelo: ").append(Build.MANUFACTURER).append(" ").append(Build.MODEL)
            .append(" | hardware=").append(Build.HARDWARE).append("\n");
        report.append("ABI: ").append(java.util.Arrays.toString(Build.SUPPORTED_ABIS)).append("\n");
        report.append("Thermal status Android: ").append(lastThermalStatus).append(" (0=NONE, 1=LIGHT, 2=MODERATE, 3=SEVERE, 4=CRITICAL, 5=EMERGENCY, 6=SHUTDOWN)\n");
        report.append("Thermal headroom forecast 10s: ").append(Float.isNaN(lastThermalHeadroom) ? "indisponivel" : String.format(Locale.US, "%.3f", lastThermalHeadroom)).append("\n");
        report.append("Temperatura CPU (thermal zone): ").append(lastCpuTempC >= 0 ? lastCpuTempC + " C" : "indisponivel").append("\n");
        report.append("Temperatura GPU (thermal zone): ").append(lastGpuTempC >= 0 ? lastGpuTempC + " C" : "indisponivel").append("\n");
        report.append("Temperatura da bateria: ").append(lastBatteryTempC >= 0 ? lastBatteryTempC + " C" : "indisponivel").append("\n");
        try {
            ActivityManager manager = (ActivityManager) activity.getSystemService(Context.ACTIVITY_SERVICE);
            ActivityManager.MemoryInfo memory = new ActivityManager.MemoryInfo();
            manager.getMemoryInfo(memory);
            report.append("RAM total=").append(memory.totalMem / (1024 * 1024)).append(" MB")
                .append(" disponivel=").append(memory.availMem / (1024 * 1024)).append(" MB")
                .append(" lowMemory=").append(memory.lowMemory).append("\n");
        } catch (Exception e) {
            report.append("RAM: indisponivel: ").append(e.getMessage()).append("\n");
        }
        try {
            int vulkanVersion = 0;
            for (android.content.pm.FeatureInfo feature : activity.getPackageManager().getSystemAvailableFeatures()) {
                if (android.content.pm.PackageManager.FEATURE_VULKAN_HARDWARE_VERSION.equals(feature.name)) {
                    vulkanVersion = feature.version;
                    break;
                }
            }
            report.append("Vulkan hardware version=0x").append(Integer.toHexString(vulkanVersion))
                .append(" (0 significa nao anunciado pelo PackageManager)\n");
            report.append("GPU renderer/vendor exatos: consultar as linhas nativas Vulkan no logcat; ainda nao ha contexto grafico antes da surface.\n");
        } catch (Exception e) {
            report.append("GPU/Vulkan: indisponivel: ").append(e.getMessage()).append("\n");
        }
        appendGameFileReport(activity, report);
        report.append("\n=== HISTORICO DE ENCERRAMENTO DO ANDROID ===\n");
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            try {
                ActivityManager manager = (ActivityManager) activity.getSystemService(Context.ACTIVITY_SERVICE);
                java.util.List<ApplicationExitInfo> exits = manager.getHistoricalProcessExitReasons(activity.getPackageName(), 0, 10);
                if (exits == null || exits.isEmpty()) report.append("Android nao retornou historico de encerramentos.\n");
                else for (ApplicationExitInfo info : exits) {
                    report.append("Processo: ").append(info.getProcessName())
                        .append(" | motivo=" ).append(info.getReason())
                        .append(" | status=" ).append(info.getStatus())
                        .append(" | timestamp=" ).append(new Date(info.getTimestamp()))
                        .append(" | descricao=" ).append(info.getDescription()).append("\n");
                    java.io.InputStream trace = info.getTraceInputStream();
                    if (trace != null) {
                        report.append("--- TRACE/TOMBSTONE ---\n");
                        try (java.io.InputStream in = trace) {
                            byte[] buffer = new byte[8192];
                            int read;
                            int total = 0;
                            while ((read = in.read(buffer)) != -1 && total < 1024 * 1024) {
                                report.append(new String(buffer, 0, read, StandardCharsets.UTF_8));
                                total += read;
                            }
                        }
                        report.append("\n--- FIM TRACE ---\n");
                    }
                }
            } catch (Exception e) {
                report.append("Falha ao consultar historico de encerramento: ").append(Log.getStackTraceString(e)).append("\n");
            }
        } else report.append("Historico de encerramento requer Android 11 ou superior.\n");
        appendSavedNativeLog(report);
        report.append("\n=== LOGCAT DISPONIVEL PARA ESTE APP ===\n");
        report.append("Observacao: o Android limita o acesso de apps comuns aos logs de outros processos.\n");
        Process process = null;
        try {
            process = new ProcessBuilder("/system/bin/logcat", "-d", "-v", "threadtime", "-t", "4000").redirectErrorStream(true).start();
            try (BufferedReader reader = new BufferedReader(new InputStreamReader(process.getInputStream(), StandardCharsets.UTF_8))) {
                String line;
                int included = 0;
                while ((line = reader.readLine()) != null) {
                    String lower = line.toLowerCase(Locale.ROOT);
                    if (lower.contains("fifa10") || lower.contains("fifa_rexglue") || lower.contains("rexglue") ||
                        lower.contains("xma") || lower.contains("rexapu") || lower.contains("audio") ||
                        lower.contains("ffmpeg") || lower.contains("sdl") || lower.contains("androidruntime") || lower.contains("fatal signal") ||
                        lower.contains("debuggerd") || lower.contains("tombstone") || lower.contains("dlopen failed") ||
                        lower.contains("unsatisfiedlinkerror")) {
                        report.append(line).append('\n');
                        included++;
                    }
                }
                report.append("Linhas de logcat incluidas: ").append(included).append("\n");
            }
            process.waitFor();
        } catch (Exception e) {
            report.append("Falha ao consultar logcat: ").append(Log.getStackTraceString(e)).append('\n');
        } finally {
            if (process != null) process.destroy();
        }
        String stamp = new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(new Date());
        String filename = "FIFA10-diagnostico-" + stamp + ".txt";
        ContentValues values = new ContentValues();
        values.put(MediaStore.Downloads.DISPLAY_NAME, filename);
        values.put(MediaStore.Downloads.MIME_TYPE, "text/plain");
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            values.put(MediaStore.Downloads.RELATIVE_PATH, Environment.DIRECTORY_DOWNLOADS + "/FIFA10Recomp");
            values.put(MediaStore.Downloads.IS_PENDING, 1);
        }
        Uri collection = MediaStore.Downloads.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY);
        Uri uri = activity.getContentResolver().insert(collection, values);
        if (uri == null) throw new IllegalStateException("O Android nao criou o arquivo em Downloads.");
        try (OutputStream out = activity.getContentResolver().openOutputStream(uri, "w")) {
            if (out == null) throw new IllegalStateException("Nao foi possivel abrir o arquivo em Downloads.");
            out.write(report.toString().getBytes(StandardCharsets.UTF_8));
            out.flush();
        } catch (Exception e) {
            activity.getContentResolver().delete(uri, null, null);
            throw e;
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            ContentValues ready = new ContentValues();
            ready.put(MediaStore.Downloads.IS_PENDING, 0);
            activity.getContentResolver().update(uri, ready, null, null);
        }
        append("INFO", "Relatorio exportado para Downloads/FIFA10Recomp/" + filename);
        int exportedShaders = exportMissingRenutShaders(activity);
        append("INFO", "Capturas de microcode Renut exportadas para Downloads: " + exportedShaders);
        return uri;
    }

    /** Copies exact runtime Xenos microcode captures out of app-scoped storage for offline translation. */
    private static int exportMissingRenutShaders(Activity activity) throws Exception {
        File appFiles = activity.getExternalFilesDir(null);
        if (appFiles == null) appFiles = activity.getFilesDir();
        File captureDir = new File(new File(appFiles, "FIFA10Cache"), "renut/missing_ucode");
        File[] captures = captureDir.listFiles((dir, name) -> name.endsWith(".bin"));
        if (captures == null || captures.length == 0) return 0;
        int exported = 0;
        for (File capture : captures) {
            ContentValues values = new ContentValues();
            values.put(MediaStore.Downloads.DISPLAY_NAME, "Renut-" + capture.getName());
            values.put(MediaStore.Downloads.MIME_TYPE, "application/octet-stream");
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                values.put(MediaStore.Downloads.RELATIVE_PATH, Environment.DIRECTORY_DOWNLOADS + "/FIFA10Recomp");
                values.put(MediaStore.Downloads.IS_PENDING, 1);
            }
            Uri collection = MediaStore.Downloads.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY);
            Uri target = activity.getContentResolver().insert(collection, values);
            if (target == null) throw new IllegalStateException("Android nao criou o arquivo para " + capture.getName());
            try (java.io.InputStream in = new java.io.FileInputStream(capture);
                 OutputStream out = activity.getContentResolver().openOutputStream(target, "w")) {
                if (out == null) throw new IllegalStateException("Nao foi possivel gravar " + capture.getName());
                byte[] buffer = new byte[8192];
                int count;
                while ((count = in.read(buffer)) >= 0) out.write(buffer, 0, count);
                out.flush();
            } catch (Exception e) {
                activity.getContentResolver().delete(target, null, null);
                throw e;
            }
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                ContentValues ready = new ContentValues();
                ready.put(MediaStore.Downloads.IS_PENDING, 0);
                activity.getContentResolver().update(target, ready, null, null);
            }
            exported++;
            append("INFO", "Microcode Renut exportada: " + capture.getName() + " bytes=" + capture.length());
        }
        return exported;
    }
}
