package com.falido34.fifa10recomp;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Typeface;
import android.view.MotionEvent;
import android.view.View;
import android.content.SharedPreferences;

import java.util.HashMap;
import java.util.Map;

/** Floating dual-stick Xbox controller with multi-touch face, shoulder and D-pad buttons. */
final class FifaTouchControls extends View {
    private static final int A = 1 << 0, B = 1 << 1, X = 1 << 2, Y = 1 << 3;
    private static final int BACK = 1 << 4, START = 1 << 6;
    private static final int LEFT_STICK = 1 << 7, RIGHT_STICK = 1 << 8;
    private static final int LB = 1 << 9, RB = 1 << 10;
    private static final int DPAD_UP = 1 << 11, DPAD_DOWN = 1 << 12;
    private static final int DPAD_LEFT = 1 << 13, DPAD_RIGHT = 1 << 14;

    private static final float STICK_RADIUS_DP = 70f;
    private static final float STICK_DEADZONE = 0.12f;
    private static final float STICK_RESPONSE = 1.12f;

    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Map<Integer, Integer> pointerButtons = new HashMap<>();
    private int leftStickPointer = -1, rightStickPointer = -1;
    private float leftOriginX, leftOriginY, rightOriginX, rightOriginY;
    private float leftRawX, leftRawY, rightRawX, rightRawY;
    private int leftX, leftY, rightX, rightY;
    private int buttons, leftTrigger, rightTrigger;
    private boolean controlsVisible = true;
    private boolean editMode = false;
    private boolean menuOpen = false;
    private float controlScale = 1.0f;
    private int editingPointer = -1, editingControl = -1;
    private final float[][] centers = {
        {.16f,.74f},{.59f,.75f}, {.86f,.72f},{.95f,.58f},{.77f,.58f},{.86f,.44f},
        {.34f,.61f},{.34f,.83f},{.24f,.72f},{.44f,.72f},
        {.10f,.17f},{.90f,.17f},{.10f,.07f},{.90f,.07f},
        {.44f,.12f},{.56f,.12f},{.16f,.92f},{.59f,.92f}
    };
    private SharedPreferences layoutPrefs;
    private static final String[] CENTER_KEYS = {"leftStick","rightStick","A","B","X","Y",
        "up","down","left","right","LB","RB","LT","RT","BACK","START","L3","R3"};

    FifaTouchControls(Context context) {
        super(context);
        setLayerType(View.LAYER_TYPE_HARDWARE, null);
        setClickable(true);
        layoutPrefs = context.getSharedPreferences("fifa_touch_layout", Context.MODE_PRIVATE);
        controlScale = Math.max(0.70f, Math.min(1.50f, layoutPrefs.getFloat("controlScale", 1.0f)));
        for (int i=0;i<centers.length;i++) {
            centers[i][0] = layoutPrefs.getFloat(CENTER_KEYS[i]+"X", centers[i][0]);
            centers[i][1] = layoutPrefs.getFloat(CENTER_KEYS[i]+"Y", centers[i][1]);
        }
    }

    private float dp(float value) { return value * getResources().getDisplayMetrics().density; }

    private void circle(Canvas c, float x, float y, float radius, String label, boolean pressed) {
        paint.setStyle(Paint.Style.FILL);
        paint.setColor(pressed ? 0xDD168BCE : 0x88405068);
        c.drawCircle(x, y, radius, paint);
        paint.setStyle(Paint.Style.STROKE);
        paint.setStrokeWidth(dp(2));
        paint.setColor(0xBBD9E8F5);
        c.drawCircle(x, y, radius, paint);
        paint.setStyle(Paint.Style.FILL);
        paint.setColor(Color.WHITE);
        paint.setTypeface(Typeface.create("sans-serif", Typeface.BOLD));
        paint.setTextAlign(Paint.Align.CENTER);
        paint.setTextSize(dp(Math.max(10, radius / dp(2.5f))));
        c.drawText(label, x, y + paint.getTextSize() * 0.35f, paint);
    }

    private void drawStick(Canvas c, float x, float y, float nx, float ny, boolean active) {
        float radius = dp(STICK_RADIUS_DP * controlScale);
        paint.setStyle(Paint.Style.FILL);
        paint.setColor(0x55405068);
        c.drawCircle(x, y, radius, paint);
        paint.setStyle(Paint.Style.STROKE);
        paint.setStrokeWidth(dp(2));
        paint.setColor(active ? 0xBBD9E8F5 : 0x668FA6BC);
        c.drawCircle(x, y, radius, paint);
        paint.setStyle(Paint.Style.FILL);
        paint.setColor(0xAA168BCE);
        c.drawCircle(x + nx * radius, y + ny * radius, dp(25 * controlScale), paint);
    }

    @Override protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        if (!controlsVisible) return;
        float w = getWidth(), h = getHeight();
        drawStick(canvas, leftStickPointer != -1 ? leftOriginX : w*centers[0][0],
                leftStickPointer != -1 ? leftOriginY : h*centers[0][1],
                leftRawX, leftRawY, leftStickPointer != -1);
        drawStick(canvas, rightStickPointer != -1 ? rightOriginX : w*centers[1][0],
                rightStickPointer != -1 ? rightOriginY : h*centers[1][1],
                rightRawX, rightRawY, rightStickPointer != -1);

        // Face buttons
        circle(canvas, w*centers[2][0], h*centers[2][1], dp(27 * controlScale), "A", pressed(A));
        circle(canvas, w*centers[3][0], h*centers[3][1], dp(27 * controlScale), "B", pressed(B));
        circle(canvas, w*centers[4][0], h*centers[4][1], dp(27 * controlScale), "X", pressed(X));
        circle(canvas, w*centers[5][0], h*centers[5][1], dp(27 * controlScale), "Y", pressed(Y));
        // D-pad
        circle(canvas, w*centers[6][0], h*centers[6][1], dp(19 * controlScale), "▲", pressed(DPAD_UP));
        circle(canvas, w*centers[7][0], h*centers[7][1], dp(19 * controlScale), "▼", pressed(DPAD_DOWN));
        circle(canvas, w*centers[8][0], h*centers[8][1], dp(19 * controlScale), "◀", pressed(DPAD_LEFT));
        circle(canvas, w*centers[9][0], h*centers[9][1], dp(19 * controlScale), "▶", pressed(DPAD_RIGHT));
        // Shoulder and trigger controls
        circle(canvas, w*centers[10][0], h*centers[10][1], dp(22 * controlScale), "LB", pressed(LB));
        circle(canvas, w*centers[11][0], h*centers[11][1], dp(22 * controlScale), "RB", pressed(RB));
        circle(canvas, w*centers[12][0], h*centers[12][1], dp(20 * controlScale), "LT", leftTrigger != 0);
        circle(canvas, w*centers[13][0], h*centers[13][1], dp(20 * controlScale), "RT", rightTrigger != 0);
        // System and stick-click buttons
        circle(canvas, w*centers[14][0], h*centers[14][1], dp(18 * controlScale), "BACK", pressed(BACK));
        circle(canvas, w*centers[15][0], h*centers[15][1], dp(18 * controlScale), "START", pressed(START));
        circle(canvas, w*centers[16][0], h*centers[16][1], dp(18 * controlScale), "L3", pressed(LEFT_STICK));
        circle(canvas, w*centers[17][0], h*centers[17][1], dp(18 * controlScale), "R3", pressed(RIGHT_STICK));
        // Compact settings handle stays at the upper-right edge, away from gameplay.
        float edge = w - dp(48), top = dp(42);
        paint.setStyle(Paint.Style.FILL);
        paint.setColor(menuOpen ? 0xDD168BCE : 0x66506070);
        canvas.drawRoundRect(edge-dp(17), top-dp(17), edge+dp(17), top+dp(17), dp(12), dp(12), paint);
        paint.setColor(0xCCFFFFFF);
        paint.setTextSize(dp(19));
        paint.setTypeface(Typeface.create("sans-serif", Typeface.BOLD));
        paint.setTextAlign(Paint.Align.CENTER);
        canvas.drawText("⚙", edge, top+dp(7), paint);
        if (menuOpen) {
            float left=w-dp(224), right=w-dp(12), y=dp(68), bottom=dp(editMode ? 150 : 112);
            paint.setColor(0xE5222B36);
            canvas.drawRoundRect(left,y,right,bottom,dp(12),dp(12),paint);
            paint.setColor(Color.WHITE);
            paint.setTextSize(dp(11));
            canvas.drawText(editMode ? "CONCLUIR E FECHAR" : "EDITAR CONTROLES", (left+right)*.5f, y+dp(25), paint);
            if (!editMode) {
                paint.setColor(0xDD168BCE);
                canvas.drawRoundRect(left+dp(10),y+dp(36),left+dp(54),y+dp(76),dp(8),dp(8),paint);
                canvas.drawRoundRect(left+dp(60),y+dp(36),left+dp(104),y+dp(76),dp(8),dp(8),paint);
                paint.setColor(Color.WHITE);
                paint.setTextSize(dp(20));
                canvas.drawText("−",left+dp(32),y+dp(63),paint);
                canvas.drawText("+",left+dp(82),y+dp(63),paint);
                paint.setTextSize(dp(10));
                canvas.drawText("TAMANHO " + Math.round(controlScale*100) + "%",right-dp(55),y+dp(60),paint);
            } else {
                paint.setColor(0xCCFFFFFF);
                paint.setTextSize(dp(10));
                canvas.drawText("Arraste os botões para reposicionar",(left+right)*.5f,y+dp(48),paint);
            }
        }
    }

    private boolean pressed(int mask) { return (buttons & mask) != 0; }

    private int buttonAt(float x, float y) {
        float w=getWidth(), h=getHeight();
        float[][] p = {
            {w*centers[2][0],h*centers[2][1],A},{w*centers[3][0],h*centers[3][1],B},
            {w*centers[4][0],h*centers[4][1],X},{w*centers[5][0],h*centers[5][1],Y},
            {w*centers[10][0],h*centers[10][1],LB},{w*centers[11][0],h*centers[11][1],RB},
            {w*centers[14][0],h*centers[14][1],BACK},{w*centers[15][0],h*centers[15][1],START},
            {w*centers[16][0],h*centers[16][1],LEFT_STICK},{w*centers[17][0],h*centers[17][1],RIGHT_STICK},
            {w*centers[6][0],h*centers[6][1],DPAD_UP},{w*centers[7][0],h*centers[7][1],DPAD_DOWN},
            {w*centers[8][0],h*centers[8][1],DPAD_LEFT},{w*centers[9][0],h*centers[9][1],DPAD_RIGHT}
        };
        for (float[] q:p) {
            float dx=x-q[0], dy=y-q[1];
            if (dx*dx+dy*dy <= dp(31*controlScale)*dp(31*controlScale)) return (int)q[2];
        }
        float ltx=x-w*centers[12][0], lty=y-h*centers[12][1];
        float rtx=x-w*centers[13][0], rty=y-h*centers[13][1];
        if (ltx*ltx+lty*lty <= dp(34*controlScale)*dp(34*controlScale)) return -1;
        if (rtx*rtx+rty*rty <= dp(34*controlScale)*dp(34*controlScale)) return -2;
        return 0;
    }

    private int[] axis(float x, float y, float ox, float oy) {
        float radius=dp(STICK_RADIUS_DP * controlScale), dx=x-ox, dy=y-oy;
        float magnitude=(float)Math.sqrt(dx*dx+dy*dy);
        float nx=dx/radius, ny=dy/radius;
        if (magnitude>radius) { nx/=magnitude/radius; ny/=magnitude/radius; magnitude=radius; }
        float normalized=magnitude/radius, factor=0f;
        if (normalized>STICK_DEADZONE) {
            float scaled=(normalized-STICK_DEADZONE)/(1f-STICK_DEADZONE);
            factor=(float)Math.pow(scaled,STICK_RESPONSE)/normalized;
        }
        return new int[]{Math.max(-32767,Math.min(32767,Math.round(nx*factor*32767f))),
                Math.max(-32767,Math.min(32767,Math.round(ny*factor*32767f))),
                Math.round(nx*10000), Math.round(ny*10000)};
    }

    private void updateStick(boolean right, float x, float y) {
        int[] v=axis(x,y,right?rightOriginX:leftOriginX,right?rightOriginY:leftOriginY);
        if (right) { rightX=v[0]; rightY=v[1]; rightRawX=v[2]/10000f; rightRawY=v[3]/10000f; }
        else { leftX=v[0]; leftY=v[1]; leftRawX=v[2]/10000f; leftRawY=v[3]/10000f; }
        sendPad(); invalidate();
    }

    private void rebuildButtons() {
        int mask=0; leftTrigger=rightTrigger=0;
        for (int value:pointerButtons.values()) {
            if (value==-1) leftTrigger=32767;
            else if (value==-2) rightTrigger=32767;
            else mask|=value;
        }
        buttons=mask;
    }

    private void sendPad() {
        FifaGameActivity.nativeSetTouchPad(leftX,leftY,rightX,rightY,buttons,leftTrigger,rightTrigger);
    }

    private void beginPointer(MotionEvent e,int index) {
        int id=e.getPointerId(index); float x=e.getX(index), y=e.getY(index);
        float w=getWidth(), h=getHeight();
        float ldx=x-w*centers[0][0], ldy=y-h*centers[0][1];
        float rdx=x-w*centers[1][0], rdy=y-h*centers[1][1];
        float stickHit=dp(STICK_RADIUS_DP*1.35f*controlScale);
        if (leftStickPointer==-1 && ldx*ldx+ldy*ldy<=stickHit*stickHit) {
            leftStickPointer=id; leftOriginX=w*centers[0][0]; leftOriginY=h*centers[0][1]; leftX=leftY=0; leftRawX=leftRawY=0;
        } else if (rightStickPointer==-1 && rdx*rdx+rdy*rdy<=stickHit*stickHit) {
            rightStickPointer=id; rightOriginX=w*centers[1][0]; rightOriginY=h*centers[1][1]; rightX=rightY=0; rightRawX=rightRawY=0;
        } else {
            int b=buttonAt(x,y); if (b!=0) pointerButtons.put(id,b);
        }
        rebuildButtons(); sendPad(); invalidate();
    }

    private void endPointer(int id) {
        pointerButtons.remove(id);
        if (leftStickPointer==id) { leftStickPointer=-1; leftX=leftY=0; leftRawX=leftRawY=0; }
        if (rightStickPointer==id) { rightStickPointer=-1; rightX=rightY=0; rightRawX=rightRawY=0; }
        rebuildButtons(); sendPad(); invalidate();
    }

    private void clearPointers() {
        pointerButtons.clear(); leftStickPointer=rightStickPointer=-1;
        leftX=leftY=rightX=rightY=buttons=leftTrigger=rightTrigger=0;
        leftRawX=leftRawY=rightRawX=rightRawY=0; sendPad(); invalidate();
    }

    private int editableControlAt(float x, float y) {
        float best = dp(48*controlScale) * dp(48*controlScale);
        int found = -1;
        for (int i=0;i<centers.length;i++) {
            float dx=x-getWidth()*centers[i][0], dy=y-getHeight()*centers[i][1];
            float d=dx*dx+dy*dy;
            if (d<best) { best=d; found=i; }
        }
        return found;
    }

    private void saveLayout() {
        SharedPreferences.Editor editor=layoutPrefs.edit();
        for (int i=0;i<centers.length;i++) {
            centers[i][0]=Math.max(.025f,Math.min(.975f,centers[i][0]));
            centers[i][1]=Math.max(.04f,Math.min(.96f,centers[i][1]));
            editor.putFloat(CENTER_KEYS[i]+"X",centers[i][0]);
            editor.putFloat(CENTER_KEYS[i]+"Y",centers[i][1]);
        }
        editor.apply();
    }

    @Override public boolean onTouchEvent(MotionEvent e) {
        if (!controlsVisible) return true;
        int action=e.getActionMasked(), index=e.getActionIndex();
        if (action==MotionEvent.ACTION_DOWN) {
            float x=e.getX(), y=e.getY(), w=getWidth();
            float edge=w-dp(48), top=dp(42);
            if (Math.abs(x-edge)<=dp(25) && Math.abs(y-top)<=dp(25)) {
                menuOpen=!menuOpen;
                if (!menuOpen) { editMode=false; editingPointer=-1; editingControl=-1; saveLayout(); }
                invalidate(); return true;
            }
            if (menuOpen && x>=w-dp(224) && y>=dp(68) && y<=dp(editMode?150:112)) {
                if (editMode) {
                    editMode=false; menuOpen=false; editingPointer=-1; editingControl=-1; saveLayout();
                } else if (y<=dp(108)) {
                    float localX=x-(w-dp(224));
                    if (localX>=dp(10) && localX<=dp(54)) controlScale=Math.max(.70f,controlScale-.10f);
                    else if (localX>=dp(60) && localX<=dp(104)) controlScale=Math.min(1.50f,controlScale+.10f);
                    else editMode=true;
                    layoutPrefs.edit().putFloat("controlScale",controlScale).apply();
                }
                invalidate(); return true;
            }
        }
        if (editMode) {
            if (action==MotionEvent.ACTION_DOWN || action==MotionEvent.ACTION_POINTER_DOWN) {
                editingPointer=e.getPointerId(index);
                editingControl=editableControlAt(e.getX(index),e.getY(index));
                return true;
            }
            if (action==MotionEvent.ACTION_MOVE && editingPointer!=-1) {
                for(int i=0;i<e.getPointerCount();i++) if(e.getPointerId(i)==editingPointer && editingControl>=0) {
                    centers[editingControl][0]=e.getX(i)/Math.max(1f,getWidth());
                    centers[editingControl][1]=e.getY(i)/Math.max(1f,getHeight());
                    invalidate(); break;
                }
                return true;
            }
            if (action==MotionEvent.ACTION_UP || action==MotionEvent.ACTION_POINTER_UP || action==MotionEvent.ACTION_CANCEL) {
                editingPointer=-1; editingControl=-1; saveLayout(); invalidate(); return true;
            }
            return true;
        }
        switch(action) {
            case MotionEvent.ACTION_DOWN: case MotionEvent.ACTION_POINTER_DOWN:
                beginPointer(e,index); return true;
            case MotionEvent.ACTION_MOVE:
                for(int i=0;i<e.getPointerCount();i++) {
                    int id=e.getPointerId(i);
                    if(id==leftStickPointer) updateStick(false,e.getX(i),e.getY(i));
                    else if(id==rightStickPointer) updateStick(true,e.getX(i),e.getY(i));
                }
                return true;
            case MotionEvent.ACTION_UP: case MotionEvent.ACTION_POINTER_UP:
                endPointer(e.getPointerId(index)); return true;
            case MotionEvent.ACTION_CANCEL: clearPointers(); return true;
            default: return true;
        }
    }
}
