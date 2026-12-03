package com.falido34.fifa10recomp;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.os.Process;
import android.os.PowerManager;
import android.os.BatteryManager;
import android.content.Intent;
import android.os.SystemClock;
import android.view.Choreographer;
import android.view.MotionEvent;
import android.view.View;

import java.util.Locale;
import java.io.BufferedReader;
import java.io.FileReader;

/** Displays ReXGlue's native title-frame counter; position can be dragged and is saved. */
final class FifaPerformanceOverlay extends View implements Choreographer.FrameCallback {
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final SharedPreferences prefs;
    private long lastCpuMs, lastCpuWallMs, lastSampleMs;
    private float fps = -1f, frameMs = -1f, cpuPercent = -1f;
    private int thermalStatus = -1, batteryTempC = -1, cpuTempC = -1, gpuTempC = -1;
    private float thermalHeadroom = Float.NaN;
    private long lastThermalSampleMs;
    private float posX = 0.025f, posY = 0.055f;
    private float downX, downY, startX, startY;
    private boolean dragging;

    FifaPerformanceOverlay(Context context) {
        super(context);
        prefs = context.getSharedPreferences("fifa_perf_overlay", Context.MODE_PRIVATE);
        posX = prefs.getFloat("x", posX);
        posY = prefs.getFloat("y", posY);
        setLayerType(View.LAYER_TYPE_HARDWARE, null);
        setClickable(true);
        paint.setTextSize(15f * getResources().getDisplayMetrics().density);
        paint.setTypeface(android.graphics.Typeface.create("sans-serif", android.graphics.Typeface.BOLD));
        lastCpuMs = Process.getElapsedCpuTime();
        lastCpuWallMs = SystemClock.elapsedRealtime();
        Choreographer.getInstance().postFrameCallback(this);
    }

    @Override public void doFrame(long frameTimeNanos) {
        fps = FifaGameActivity.nativeGetGameFps();
        frameMs = FifaGameActivity.nativeGetGameFrameTimeMs();
        long now = SystemClock.elapsedRealtime();
        if (now - lastSampleMs >= 1000) {
            long cpuNow = Process.getElapsedCpuTime();
            long wallDelta = Math.max(1, now - lastCpuWallMs);
            int cores = Math.max(1, Runtime.getRuntime().availableProcessors());
            cpuPercent = Math.max(0f, (cpuNow - lastCpuMs) * 100f / (wallDelta * cores));
            lastCpuMs = cpuNow;
            lastCpuWallMs = now;
            lastSampleMs = now;
        }
        if (now - lastThermalSampleMs >= 10000) {
            lastThermalSampleMs = now;
            try {
                PowerManager pm = (PowerManager)getContext().getSystemService(Context.POWER_SERVICE);
                if (pm != null && android.os.Build.VERSION.SDK_INT >= 29) {
                    thermalStatus = pm.getCurrentThermalStatus();
                    if (android.os.Build.VERSION.SDK_INT >= 30) thermalHeadroom = pm.getThermalHeadroom(10);
                }
                Intent battery = getContext().registerReceiver(null, new android.content.IntentFilter(Intent.ACTION_BATTERY_CHANGED));
                if (battery != null) batteryTempC = battery.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, -1) / 10;
                int[] sensors = readThermalZoneSensors();
                if (sensors[0] >= 0) cpuTempC = sensors[0];
                if (sensors[1] >= 0) gpuTempC = sensors[1];
                if (sensors[2] >= 0) batteryTempC = sensors[2];
                Diagnostics.updateThermal(thermalStatus, thermalHeadroom, batteryTempC, cpuTempC, gpuTempC);
                Diagnostics.log("THERMAL", "cpu=" + cpuTempC + "C gpu=" + gpuTempC +
                    "C battery=" + batteryTempC + "C status=" + thermalStatus);
                Diagnostics.log("THERMAL", "cpu=" + cpuTempC + "C gpu=" + gpuTempC +
                    "C battery=" + batteryTempC + "C status=" + thermalStatus);
            } catch (Exception ignored) { }
        }
        invalidate();
        Choreographer.getInstance().postFrameCallback(this);
    }

    private String readThermalFile(String path) {
        try (BufferedReader reader = new BufferedReader(new FileReader(path))) {
            return reader.readLine();
        } catch (Exception ignored) { return null; }
    }

    private int readZoneTempC(int zone) {
        String value = readThermalFile("/sys/class/thermal/thermal_zone" + zone + "/temp");
        if (value == null) return -1;
        try {
            int raw = Integer.parseInt(value.trim());
            if (raw <= 0) return -1;
            return raw >= 1000 ? raw / 1000 : raw;
        } catch (NumberFormatException ignored) { return -1; }
    }

    // Qualcomm exposes readable thermal zones even when Android's Thermal API
    // returns no headroom. KGSL busy counters are restricted on this device, so
    // this reports measured GPU temperature, not a fabricated GPU utilization.
    private int[] readThermalZoneSensors() {
        int cpuCoreMax = -1, cpuPackage = -1, gpuMax = -1, battery = -1;
        for (int i = 0; i < 128; i++) {
            String base = "/sys/class/thermal/thermal_zone" + i + "/";
            String type = readThermalFile(base + "type");
            if (type == null) continue;
            type = type.trim();
            int temp = readZoneTempC(i);
            if (temp < 0) continue;
            if (type.startsWith("cpu-")) cpuCoreMax = Math.max(cpuCoreMax, temp);
            else if (type.equals("cpu_therm")) cpuPackage = temp;
            else if (type.startsWith("gpu-")) gpuMax = Math.max(gpuMax, temp);
            else if (type.equals("battery")) battery = temp;
        }
        return new int[] { cpuCoreMax >= 0 ? cpuCoreMax : cpuPackage, gpuMax, battery };
    }

    private String fpsText() {
        return fps < 0 ? "FPS --" : String.format(Locale.US, "FPS %.0f", fps);
    }

    private float density() { return getResources().getDisplayMetrics().density; }

    private String thermalText() {
        String[] labels = {"OK", "LIGHT", "MOD", "SEVERE", "CRIT", "EMERG", "STOP"};
        String status = thermalStatus >= 0 && thermalStatus < labels.length ? labels[thermalStatus] : "--";
        String cpu = cpuTempC >= 0 ? String.format(Locale.US, "CPU %dC", cpuTempC) : "CPU --";
        String gpu = gpuTempC >= 0 ? String.format(Locale.US, "GPU %dC", gpuTempC) : "GPU --";
        String battery = batteryTempC >= 0 ? String.format(Locale.US, "BAT %dC", batteryTempC) : "BAT --";
        String head = Float.isNaN(thermalHeadroom) ? "" : String.format(Locale.US, "  HEAD %.2f", thermalHeadroom);
        return "THERMAL " + status + "   " + cpu + "   " + gpu + "   " + battery + head;
    }

    private float textWidth() {
        paint.setTextSize(15f * density());
        String cpu = cpuPercent < 0 ? "CPU --" : String.format(Locale.US, "CPU %.0f%%", cpuPercent);
        String frame = frameMs < 0 ? "FRAME --" : String.format(Locale.US, "FRAME %.1f ms", frameMs);
        float first = paint.measureText(fpsText() + "   " + cpu + "   " + frame);
        paint.setTextSize(10f * density());
        return Math.max(first, paint.measureText(thermalText())) + 24f * density();
    }

    private float boxHeight() { return 54f * density(); }

    @Override protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        float d = density();
        String cpu = cpuPercent < 0 ? "CPU --" : String.format(Locale.US, "CPU %.0f%%", cpuPercent);
        String frame = frameMs < 0 ? "FRAME --" : String.format(Locale.US, "FRAME %.1f ms", frameMs);
        String text = fpsText() + "   " + cpu + "   " + frame;
        float x = Math.max(0, Math.min(getWidth() - textWidth(), posX * getWidth()));
        float baseline = Math.max(24f*d, Math.min(getHeight() - 8f*d, posY * getHeight() + 24f*d));
        paint.setStyle(Paint.Style.FILL);
        paint.setColor(0xB9000000);
        canvas.drawRoundRect(x, baseline - 21f*d, x + textWidth(), baseline + 27f*d,
                7f*d, 7f*d, paint);
        paint.setColor(Color.WHITE);
        canvas.drawText(text, x + 12f*d, baseline, paint);
        paint.setTextSize(10f*d);
        paint.setColor(0xFFE3EAF0);
        canvas.drawText(thermalText(), x + 12f*d, baseline + 17f*d, paint);
        if (dragging) {
            paint.setTextSize(10f*d);
            paint.setColor(0xCCFFFFFF);
            canvas.drawText("ARRASTE PARA MOVER", x + 12f*d, baseline + 21f*d, paint);
        }
    }

    @Override public boolean onTouchEvent(MotionEvent event) {
        float d = density();
        int action = event.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN) {
            float x = Math.max(0, Math.min(getWidth() - textWidth(), posX * getWidth()));
            float baseline = Math.max(24f*d, Math.min(getHeight() - 8f*d, posY * getHeight() + 24f*d));
            if (event.getX() < x - 6f*d || event.getX() > x + textWidth() + 6f*d ||
                event.getY() < baseline - 28f*d || event.getY() > baseline + 34f*d) return false;
            dragging = true;
            downX = event.getX(); downY = event.getY();
            startX = posX * getWidth(); startY = posY * getHeight();
            invalidate();
            return true;
        }
        if (action == MotionEvent.ACTION_MOVE && dragging) {
            float maxX = Math.max(0, getWidth() - textWidth());
            float maxY = Math.max(30f*d, getHeight() - 30f*d);
            posX = Math.max(0, Math.min(maxX, startX + event.getX() - downX)) / Math.max(1, getWidth());
            posY = Math.max(0, Math.min(maxY, startY + event.getY() - downY)) / Math.max(1, getHeight());
            invalidate();
            return true;
        }
        if ((action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) && dragging) {
            dragging = false;
            prefs.edit().putFloat("x", posX).putFloat("y", posY).apply();
            invalidate();
            return true;
        }
        return dragging;
    }

    @Override protected void onDetachedFromWindow() {
        Choreographer.getInstance().removeFrameCallback(this);
        super.onDetachedFromWindow();
    }
}
