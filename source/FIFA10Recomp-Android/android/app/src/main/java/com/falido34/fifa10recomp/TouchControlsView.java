package com.falido34.fifa10recomp;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Typeface;
import android.view.MotionEvent;
import android.view.View;

import java.util.HashMap;
import java.util.Map;

final class TouchControlsView extends View {
    private static final int STICK = 100, LT_TRIGGER = 101, RT_TRIGGER = 102;
    private static final int A = 0, B = 1, X = 2, Y = 3;
    private static final int BACK = 4, START = 6, LB = 9, RB = 10;
    private static final int DPAD_UP = 11, DPAD_DOWN = 12, DPAD_LEFT = 13, DPAD_RIGHT = 14;

    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Map<Integer, Integer> activePointers = new HashMap<>();
    private final int[] buttonCounts = new int[24];
    private int leftTriggerCount, rightTriggerCount;
    private float w, h, unit, stickX, stickY, stickRadius, knobX, knobY;
    private float[][] positions;
    private float buttonRadius;
    private boolean stickActive;

    TouchControlsView(Context context) {
        super(context);
        setLayerType(View.LAYER_TYPE_HARDWARE, null);
        setClickable(true);
        paint.setTypeface(Typeface.create("sans-serif", Typeface.BOLD));
    }

    private void layoutControls() {
        unit = Math.min(w, h);
        stickX = w * 0.145f;
        stickY = h * 0.79f;
        stickRadius = unit * 0.105f;
        buttonRadius = unit * 0.050f;
        knobX = stickX;
        knobY = stickY;
        positions = new float[][] {
            {w * 0.825f, h * 0.895f}, // A
            {w * 0.915f, h * 0.785f}, // B
            {w * 0.735f, h * 0.785f}, // X
            {w * 0.825f, h * 0.665f}, // Y
            {w * 0.465f, h * 0.915f}, // Back
            {w * 0.535f, h * 0.915f}, // Start
            {w * 0.115f, h * 0.145f}, // LB
            {w * 0.885f, h * 0.145f}, // RB
            {w * 0.145f, h * 0.605f}, // Dpad up
            {w * 0.145f, h * 0.975f}, // Dpad down
            {w * 0.045f, h * 0.790f}, // Dpad left
            {w * 0.245f, h * 0.790f}, // Dpad right
            {w * 0.285f, h * 0.145f}, // LT trigger
            {w * 0.715f, h * 0.145f}  // RT trigger
        };
    }

    private void circle(Canvas c, float x, float y, float r, int color) {
        paint.setColor(color);
        paint.setStyle(Paint.Style.FILL);
        c.drawCircle(x, y, r, paint);
        paint.setColor(0xAFFFFFFF);
        paint.setStyle(Paint.Style.STROKE);
        paint.setStrokeWidth(Math.max(2f, unit * 0.003f));
        c.drawCircle(x, y, r, paint);
        paint.setStyle(Paint.Style.FILL);
    }

    private void label(Canvas c, String text, float x, float y, float size) {
        paint.setColor(0xFFF7FAFF);
        paint.setTextSize(size);
        paint.setTextAlign(Paint.Align.CENTER);
        c.drawText(text, x, y + size * 0.35f, paint);
    }

    @Override protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        if (positions == null) layoutControls();
        int base = 0x7330445D;
        circle(canvas, stickX, stickY, stickRadius, base);
        circle(canvas, knobX, knobY, stickRadius * 0.48f, 0xB95B83A8);
        label(canvas, "L", stickX, stickY + stickRadius * 1.48f, unit * 0.026f);

        String[] names = {"A", "B", "X", "Y", "−", "START", "LB", "RB"};
        int[] ids = {A, B, X, Y, BACK, START, LB, RB};
        int[] colors = {0xA92D9B63, 0xA9C94B45, 0xA94D82C6, 0xA9C6A044,
                        base, base, base, base};
        for (int i = 0; i < ids.length; i++) {
            float x = positions[i][0], y = positions[i][1];
            circle(canvas, x, y, i < 4 ? buttonRadius : buttonRadius * 0.78f,
                   buttonCounts[ids[i]] > 0 ? 0xEFFFFFFF : colors[i]);
            label(canvas, names[i], x, y, unit * (i < 4 ? 0.033f : 0.021f));
        }
        for (int i = 0; i < 2; i++) {
            float x = positions[12 + i][0], y = positions[12 + i][1];
            boolean pressed = i == 0 ? leftTriggerCount > 0 : rightTriggerCount > 0;
            circle(canvas, x, y, buttonRadius * 0.9f, pressed ? 0xEFFFFFFF : 0x7330445D);
            label(canvas, i == 0 ? "LT" : "RT", x, y, unit * 0.023f);
        }
        for (int i = 0; i < 4; i++) {
            float x = positions[8 + i][0], y = positions[8 + i][1];
            circle(canvas, x, y, buttonRadius * 0.56f,
                   buttonCounts[DPAD_UP + i] > 0 ? 0xEFFFFFFF : 0x7330445D);
            label(canvas, new String[]{"▲", "▼", "◀", "▶"}[i], x, y, unit * 0.027f);
        }
    }

    private int hit(float x, float y) {
        float dx = x - stickX, dy = y - stickY;
        if (dx * dx + dy * dy <= stickRadius * stickRadius * 2.2f) return STICK;
        for (int i = 0; i < 14; i++) {
            float r = i < 4 ? buttonRadius * 1.35f : (i < 8 ? buttonRadius : buttonRadius * 0.8f);
            dx = x - positions[i][0]; dy = y - positions[i][1];
            if (dx * dx + dy * dy <= r * r) {
                if (i < 8) return new int[]{A, B, X, Y, BACK, START, LB, RB}[i];
                if (i < 12) return DPAD_UP + (i - 8);
                return i == 12 ? LT_TRIGGER : RT_TRIGGER;
            }
        }
        return -1;
    }

    private void setButton(int button, boolean down) {
        if (button < 0 || button >= buttonCounts.length) return;
        int old = buttonCounts[button];
        buttonCounts[button] = Math.max(0, old + (down ? 1 : -1));
        if ((old == 0 && buttonCounts[button] == 1) ||
            (old == 1 && buttonCounts[button] == 0)) {
            FifaGameActivity.nativeSetTouchButton(button, buttonCounts[button] > 0);
        }
    }

    private void setTrigger(int target, boolean down) {
        if (target == LT_TRIGGER) {
            leftTriggerCount = Math.max(0, leftTriggerCount + (down ? 1 : -1));
            FifaGameActivity.nativeSetTouchAxis(4, leftTriggerCount > 0 ? 1f : 0f);
        } else {
            rightTriggerCount = Math.max(0, rightTriggerCount + (down ? 1 : -1));
            FifaGameActivity.nativeSetTouchAxis(5, rightTriggerCount > 0 ? 1f : 0f);
        }
        invalidate();
    }

    private void updateStick(float x, float y) {
        float dx = x - stickX, dy = y - stickY;
        float length = (float)Math.sqrt(dx * dx + dy * dy);
        float max = stickRadius * 0.88f;
        if (length > max) { dx *= max / length; dy *= max / length; }
        knobX = stickX + dx;
        knobY = stickY + dy;
        float nx = dx / max, ny = dy / max;
        if (Math.abs(nx) < 0.10f) nx = 0;
        if (Math.abs(ny) < 0.10f) ny = 0;
        FifaGameActivity.nativeSetTouchAxis(0, nx);
        FifaGameActivity.nativeSetTouchAxis(1, ny);
        stickActive = true;
        invalidate();
    }

    private void releasePointer(int id) {
        Integer target = activePointers.remove(id);
        if (target == null) return;
        if (target == STICK) {
            boolean another = activePointers.containsValue(STICK);
            if (!another) {
                knobX = stickX; knobY = stickY; stickActive = false;
                FifaGameActivity.nativeSetTouchAxis(0, 0f);
                FifaGameActivity.nativeSetTouchAxis(1, 0f);
            }
        } else if (target == LT_TRIGGER || target == RT_TRIGGER) {
            setTrigger(target, false);
        } else {
            setButton(target, false);
        }
        invalidate();
    }

    @Override public boolean onTouchEvent(MotionEvent event) {
        int action = event.getActionMasked();
        int index = event.getActionIndex();
        if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN) {
            int id = event.getPointerId(index);
            int target = hit(event.getX(index), event.getY(index));
            if (target < 0) return !activePointers.isEmpty();
            activePointers.put(id, target);
            if (target == STICK) updateStick(event.getX(index), event.getY(index));
            else setButton(target, true);
            invalidate();
            return true;
        }
        if (action == MotionEvent.ACTION_MOVE) {
            for (int i = 0; i < event.getPointerCount(); i++) {
                Integer target = activePointers.get(event.getPointerId(i));
                if (target != null && target == STICK) updateStick(event.getX(i), event.getY(i));
            }
            return !activePointers.isEmpty();
        }
        if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP) {
            releasePointer(event.getPointerId(index));
            return true;
        }
        if (action == MotionEvent.ACTION_CANCEL) {
            for (Integer id : activePointers.keySet().toArray(new Integer[0])) releasePointer(id);
            return true;
        }
        return !activePointers.isEmpty();
    }

    @Override protected void onSizeChanged(int width, int height, int oldw, int oldh) {
        super.onSizeChanged(width, height, oldw, oldh);
        w = width; h = height;
        layoutControls();
    }
}
