package com.falido34.fifa10recomp;

import android.content.Context;
import android.net.Uri;
import android.os.Build;
import android.util.Log;
import android.opengl.EGL14;
import android.opengl.EGLConfig;
import android.opengl.EGLContext;
import android.opengl.EGLDisplay;
import android.opengl.EGLSurface;
import android.opengl.GLES20;

import org.json.JSONObject;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Enumeration;
import java.util.List;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/** Rootless, app-private AdrenoTools driver package manager. */
public final class AdrenoDriverManager {
    private static final String TAG = "FIFA10-AdrenoTools";
    public static final String PREF_SELECTED = "adreno_driver_selected";
    private static final long MAX_TOTAL_BYTES = 768L * 1024L * 1024L;
    private static final long MAX_ENTRY_BYTES = 384L * 1024L * 1024L;

    public static final class Driver {
        public final String id, name, description, author, vendor, version, libraryName;
        public final File directory;
        public final boolean compatible;
        Driver(String id, File directory, JSONObject meta, boolean compatible) {
            this.id = id; this.directory = directory; this.compatible = compatible;
            name = meta.optString("name", directory.getName());
            description = meta.optString("description", "Driver Vulkan personalizado");
            author = meta.optString("author", "Desconhecido");
            vendor = meta.optString("vendor", "Desconhecido");
            version = meta.optString("driverVersion", meta.optString("packageVersion", ""));
            libraryName = meta.optString("libraryName", "");
        }
        @Override public String toString() {
            return name + (version.isEmpty() ? "" : " • " + version) + (compatible ? "" : " • INCOMPATÍVEL");
        }
    }

    private AdrenoDriverManager() { }

    private static volatile String cachedGlRenderer;
    private static volatile String cachedGlVendor;

    private static synchronized void detectGlIdentity() {
        if (cachedGlRenderer != null) return;
        EGLDisplay display = EGL14.EGL_NO_DISPLAY;
        EGLContext context = EGL14.EGL_NO_CONTEXT;
        EGLSurface surface = EGL14.EGL_NO_SURFACE;
        try {
            display = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY);
            int[] version = new int[2];
            if (display == EGL14.EGL_NO_DISPLAY || !EGL14.eglInitialize(display, version, 0, version, 1)) return;
            int[] configAttrs = {EGL14.EGL_RENDERABLE_TYPE, 4, EGL14.EGL_SURFACE_TYPE,
                    EGL14.EGL_PBUFFER_BIT, EGL14.EGL_RED_SIZE, 8, EGL14.EGL_GREEN_SIZE, 8,
                    EGL14.EGL_BLUE_SIZE, 8, EGL14.EGL_NONE};
            EGLConfig[] configs = new EGLConfig[1];
            int[] count = new int[1];
            if (!EGL14.eglChooseConfig(display, configAttrs, 0, configs, 0, 1, count, 0) || count[0] == 0) return;
            surface = EGL14.eglCreatePbufferSurface(display, configs[0],
                    new int[]{EGL14.EGL_WIDTH, 1, EGL14.EGL_HEIGHT, 1, EGL14.EGL_NONE}, 0);
            context = EGL14.eglCreateContext(display, configs[0], EGL14.EGL_NO_CONTEXT,
                    new int[]{EGL14.EGL_CONTEXT_CLIENT_VERSION, 2, EGL14.EGL_NONE}, 0);
            if (surface == EGL14.EGL_NO_SURFACE || context == EGL14.EGL_NO_CONTEXT ||
                    !EGL14.eglMakeCurrent(display, surface, surface, context)) return;
            cachedGlRenderer = GLES20.glGetString(GLES20.GL_RENDERER);
            cachedGlVendor = GLES20.glGetString(GLES20.GL_VENDOR);
        } catch (Throwable e) {
            Log.w(TAG, "Não foi possível consultar a identidade OpenGL da GPU", e);
        } finally {
            try {
                if (display != EGL14.EGL_NO_DISPLAY) {
                    EGL14.eglMakeCurrent(display, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT);
                    if (surface != EGL14.EGL_NO_SURFACE) EGL14.eglDestroySurface(display, surface);
                    if (context != EGL14.EGL_NO_CONTEXT) EGL14.eglDestroyContext(display, context);
                    EGL14.eglTerminate(display);
                }
            } catch (Throwable ignored) { }
        }
    }

    private static String socModel() {
        return Build.VERSION.SDK_INT >= 31 && Build.SOC_MODEL != null
                ? Build.SOC_MODEL.trim().toUpperCase(Locale.ROOT) : "";
    }

    private static String gpuIdentity() {
        detectGlIdentity();
        return ((cachedGlVendor == null ? "" : cachedGlVendor) + " " +
                (cachedGlRenderer == null ? "" : cachedGlRenderer)).trim();
    }

    private static boolean isAdrenoGpu() {
        String identity = gpuIdentity().toLowerCase(Locale.ROOT);
        if (identity.contains("adreno")) return true;
        String soc = socModel();
        return soc.startsWith("SM") || soc.startsWith("SDM") || soc.startsWith("QCS");
    }

    private static boolean isAdreno8xx() {
        String identity = gpuIdentity().toLowerCase(Locale.ROOT);
        java.util.regex.Matcher m = java.util.regex.Pattern.compile("adreno[^0-9]*([0-9]{3})").matcher(identity);
        if (m.find()) return m.group(1).startsWith("8");
        String soc = socModel();
        return soc.startsWith("SM87") || soc.startsWith("SM88");
    }

    public static String detectedGpuDescription() {
        String identity = gpuIdentity();
        if (!identity.isEmpty()) return identity;
        String soc = socModel();
        if (soc.equals("SM8735")) return "Qualcomm Adreno 825 (Snapdragon 8s Gen 4 / SM8735)";
        if (!soc.isEmpty()) return "GPU não identificada pelo driver OpenGL • SoC " + soc;
        return "GPU não identificada • driver Vulkan do sistema";
    }

    private static boolean isCompatible(Context context, JSONObject meta) {
        String packageInfo = (meta.optString("name", "") + " " +
                meta.optString("description", "") + " " +
                meta.optString("libraryName", "") + " " +
                meta.optString("vendor", "")).toLowerCase(Locale.ROOT);
        boolean turnip = packageInfo.contains("turnip") || packageInfo.contains("freedreno") ||
                packageInfo.contains("libvulkan_freedreno");
        boolean adreno = isAdrenoGpu();
        if (turnip && !adreno) return false;
        if (!adreno) return true; // Non-Adreno GPUs use the OEM Vulkan driver unless a vendor package is explicitly provided.
        boolean adreno8xx = isAdreno8xx();
        if (adreno8xx && packageInfo.matches("(?s).*(a6xx|a7xx|adreno\\s*[67]xx).*")) return false;
        // Forked Turnip packages may advertise multiple GPU families. A filename
        // or description is not a reliable hardware compatibility test.
        // Keep the non-Adreno gate and ARM64 ELF validation. The actual Vulkan
        // device/feature probe must decide whether a driver is usable by ReNUT.
        if (!adreno8xx && packageInfo.matches("(?s).*a8xx.*")) {
            Log.w(TAG, "Experimental A8xx-labelled driver on " + detectedGpuDescription()
                    + "; Vulkan device support must be verified before rendering.");
        }
        String identity = gpuIdentity().toLowerCase(Locale.ROOT);
        if (identity.contains("adreno 825") && packageInfo.matches("(?s).*(adreno\\s*805|ad0805).*")) return false;
        return true;
    }

    public static File root(Context context) {
        File root = new File(context.getFilesDir(), "adreno_drivers");
        if (!root.exists()) root.mkdirs();
        return root;
    }

    public static List<Driver> list(Context context) {
        List<Driver> result = new ArrayList<>();
        File[] dirs = root(context).listFiles(File::isDirectory);
        if (dirs == null) return result;
        for (File dir : dirs) {
            try {
                JSONObject meta = readMeta(new File(dir, "meta.json"));
                String lib = meta.optString("libraryName", "");
                if (isSafeLibraryName(lib) && new File(dir, lib).isFile())
                    result.add(new Driver(dir.getName(), dir, meta, isCompatible(context, meta)));
            } catch (Exception e) {
                Log.w(TAG, "Pacote ignorado: " + dir, e);
            }
        }
        result.sort((a, b) -> a.name.compareToIgnoreCase(b.name));
        return result;
    }

    public static Driver selected(Context context) {
        String id = context.getSharedPreferences("fifa10_settings", Context.MODE_PRIVATE)
                .getString(PREF_SELECTED, "");
        if (id == null || id.isEmpty()) return null;
        for (Driver d : list(context)) if (d.id.equals(id)) {
            if (!d.compatible) {
                Log.e(TAG, "Driver selecionado incompatível com " + detectedGpuDescription() + ": " + d.name + "; usando Vulkan padrão do fabricante.");
                return null;
            }
            return d;
        }
        return null;
    }

    public static Driver install(Context context, Uri source) throws Exception {
        File root = root(context);
        File zipFile = new File(root, ".import_driver.zip");
        File temp = new File(root, ".extracting");
        deleteTree(temp);
        if (!temp.mkdirs()) throw new IOException("Não foi possível criar a pasta temporária.");
        try (InputStream in = context.getContentResolver().openInputStream(source);
             FileOutputStream out = new FileOutputStream(zipFile)) {
            if (in == null) throw new IOException("Não foi possível abrir o ZIP selecionado.");
            byte[] buffer = new byte[64 * 1024]; int n; long total = 0;
            while ((n = in.read(buffer)) != -1) {
                total += n;
                if (total > MAX_TOTAL_BYTES) throw new IOException("ZIP maior que o limite de 768 MB.");
                out.write(buffer, 0, n);
            }
        }
        try (ZipFile zip = new ZipFile(zipFile)) {
            String strip = commonRoot(zip);
            byte[] buffer = new byte[64 * 1024]; long total = 0;
            Enumeration<? extends ZipEntry> entries = zip.entries();
            while (entries.hasMoreElements()) {
                ZipEntry entry = entries.nextElement();
                String name = entry.getName().replace('\\', '/');
                if (strip != null) {
                    if (!name.startsWith(strip)) continue;
                    name = name.substring(strip.length());
                }
                if (name.isEmpty()) continue;
                File target = safeChild(temp, name);
                if (entry.isDirectory()) { if (!target.exists() && !target.mkdirs()) throw new IOException("Falha ao criar diretório do driver."); continue; }
                if (entry.getSize() > MAX_ENTRY_BYTES) throw new IOException("Arquivo excessivamente grande no ZIP: " + name);
                File parent = target.getParentFile();
                if (!parent.exists() && !parent.mkdirs()) throw new IOException("Falha ao criar diretório de extração.");
                try (InputStream in = zip.getInputStream(entry); FileOutputStream out = new FileOutputStream(target)) {
                    int n; long entryBytes = 0;
                    while ((n = in.read(buffer)) != -1) {
                        entryBytes += n; total += n;
                        if (entryBytes > MAX_ENTRY_BYTES || total > MAX_TOTAL_BYTES)
                            throw new IOException("O conteúdo descompactado excede o limite permitido.");
                        out.write(buffer, 0, n);
                    }
                }
            }
        } finally {
            zipFile.delete();
        }
        setDriverLibraryPermissions(temp);
        File metaFile = new File(temp, "meta.json");
        if (!metaFile.isFile()) throw new IOException("ZIP inválido: meta.json não encontrado na raiz do pacote.");
        JSONObject meta = readMeta(metaFile);
        String library = meta.optString("libraryName", "");
        if (!isSafeLibraryName(library)) throw new IOException("meta.json contém libraryName inválido.");
        if (!isCompatible(context, meta)) throw new IOException("Driver incompatível com a GPU detectada: " + detectedGpuDescription() + ". Confira as famílias de GPU declaradas pelo pacote.");
        File driverSo = new File(temp, library);
        if (!driverSo.isFile()) throw new IOException("Biblioteca principal não encontrada: " + library);
        validateArm64Elf(driverSo);
        File[] files = temp.listFiles();
        if (files == null || files.length < 2) throw new IOException("Pacote de driver incompleto.");
        String base = sanitize(meta.optString("name", "driver"));
        String ver = sanitize(meta.optString("driverVersion", meta.optString("packageVersion", "")));
        String id = base + (ver.isEmpty() ? "" : "_" + ver) + "_" + Long.toString(System.currentTimeMillis(), 36);
        File destination = new File(root, id);
        if (!temp.renameTo(destination)) {
            copyTree(temp, destination);
            deleteTree(temp);
        }
        setDriverLibraryPermissions(destination);
        JSONObject finalMeta = readMeta(new File(destination, "meta.json"));
        Log.i(TAG, "Driver importado: " + finalMeta.optString("name") + " / " + library + " / " + destination);
        return new Driver(id, destination, finalMeta, isCompatible(context, finalMeta));
    }

    private static JSONObject readMeta(File file) throws Exception {
        byte[] data;
        try (FileInputStream in = new FileInputStream(file)) {
            data = new byte[(int)Math.min(file.length(), 1024 * 1024)];
            int off = 0, n; while (off < data.length && (n = in.read(data, off, data.length - off)) > 0) off += n;
            if (off != data.length) throw new IOException("meta.json incompleto.");
        }
        JSONObject meta = new JSONObject(new String(data, StandardCharsets.UTF_8));
        int schema = meta.optInt("schemaVersion", 1);
        if (schema != 1) throw new IOException("Versão de pacote AdrenoTools não suportada: " + schema);
        return meta;
    }

    private static boolean isSafeLibraryName(String name) {
        return name != null && name.endsWith(".so") && name.length() < 160 &&
                !name.contains("/") && !name.contains("\\") && !name.contains("..") &&
                name.matches("[A-Za-z0-9_.+-]+\\.so");
    }

    private static void validateArm64Elf(File file) throws IOException {
        byte[] h = new byte[20];
        try (FileInputStream in = new FileInputStream(file)) {
            if (in.read(h) != h.length) throw new IOException("Biblioteca Vulkan truncada.");
        }
        if (h[0] != 0x7f || h[1] != 'E' || h[2] != 'L' || h[3] != 'F' || h[4] != 2 || h[5] != 1)
            throw new IOException("A biblioteca principal não é um ELF64 little-endian válido.");
        int machine = (h[18] & 255) | ((h[19] & 255) << 8);
        if (machine != 183) throw new IOException("Driver incompatível: a biblioteca não é ARM64/AArch64.");
    }

    private static String commonRoot(ZipFile zip) {
        String root = null; boolean sawFileAtRoot = false; int count = 0;
        Enumeration<? extends ZipEntry> entries = zip.entries();
        while (entries.hasMoreElements()) {
            ZipEntry e = entries.nextElement(); if (e.isDirectory()) continue;
            String n = e.getName().replace('\\', '/'); int slash = n.indexOf('/');
            if (slash <= 0) { sawFileAtRoot = true; break; }
            String candidate = n.substring(0, slash + 1);
            if (root == null) root = candidate; else if (!root.equals(candidate)) { sawFileAtRoot = true; break; }
            count++;
        }
        return !sawFileAtRoot && count > 0 ? root : null;
    }

    private static File safeChild(File root, String relative) throws IOException {
        if (relative.startsWith("/") || relative.matches("^[A-Za-z]:.*")) throw new IOException("Caminho absoluto bloqueado no ZIP.");
        for (String part : relative.split("/")) if (part.equals("..")) throw new IOException("Path traversal bloqueado no ZIP.");
        File out = new File(root, relative);
        String base = root.getCanonicalPath() + File.separator;
        if (!out.getCanonicalPath().startsWith(base)) throw new IOException("Caminho fora da pasta do driver.");
        return out;
    }

    private static String sanitize(String value) {
        String s = value == null ? "driver" : value.toLowerCase(Locale.ROOT).replaceAll("[^a-z0-9._-]+", "_");
        return s.isEmpty() ? "driver" : s.substring(0, Math.min(s.length(), 48));
    }

    private static void setDriverLibraryPermissions(File directory) throws IOException {
        File[] files = directory.listFiles();
        if (files == null) throw new IOException("Não foi possível verificar os arquivos extraídos.");
        for (File file : files) {
            if (file.isDirectory()) {
                setDriverLibraryPermissions(file);
            } else if (file.getName().toLowerCase(Locale.ROOT).endsWith(".so")) {
                boolean readable = file.setReadable(true, true);
                boolean executable = file.setExecutable(true, true);
                if (!readable || !executable)
                    throw new IOException("Não foi possível habilitar leitura/execução da biblioteca " + file.getName());
            }
        }
    }

    private static void copyTree(File from, File to) throws IOException {
        if (from.isDirectory()) {
            if (!to.exists() && !to.mkdirs()) throw new IOException("Falha ao mover driver.");
            File[] children = from.listFiles(); if (children != null) for (File c : children) copyTree(c, new File(to, c.getName()));
        } else {
            try (InputStream in = new FileInputStream(from); FileOutputStream out = new FileOutputStream(to)) {
                byte[] b = new byte[64 * 1024]; int n; while ((n = in.read(b)) != -1) out.write(b, 0, n);
            }
        }
    }

    public static void deleteTree(File file) {
        if (file == null || !file.exists()) return;
        File[] children = file.listFiles(); if (children != null) for (File c : children) deleteTree(c);
        file.delete();
    }
}
