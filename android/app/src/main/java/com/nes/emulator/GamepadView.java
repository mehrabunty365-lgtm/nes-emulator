package com.nes.emulator;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.view.MotionEvent;
import android.view.View;

/**
 * On-screen gamepad: D-pad bottom-left, B/A buttons bottom-right,
 * Select/Start pills bottom-center. Multi-touch aware.
 */
public class GamepadView extends View {

    private static final float DPAD_SIZE_FRAC = 0.30f; // of view height
    private static final float BTN_RADIUS_FRAC = 0.10f;

    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final boolean[] pressed = new boolean[8];

    private float padX, padY;      // D-pad center
    private float padR;            // D-pad half-size
    private float btnAX, btnAY, btnBX, btnBY, btnR;
    private float selX, selY, startX, startY, pillW, pillH;

    private static final RectF TMP = new RectF();

    public GamepadView(Context context) {
        super(context);
    }

    private void layout() {
        float w = getWidth();
        float h = getHeight();
        float cx = w / 2f;
        padR = h * DPAD_SIZE_FRAC * 0.5f;
        padX = padR * 1.6f;
        padY = h - padR * 1.6f;
        btnR = h * BTN_RADIUS_FRAC;
        btnAX = w - btnR * 1.5f;
        btnAY = h - btnR * 2.2f;
        btnBX = btnAX - btnR * 2.4f;
        btnBY = btnAY - btnR * 0.4f;
        pillW = w * 0.07f;
        pillH = h * 0.09f;
        startX = cx + pillW * 1.3f;
        selX = cx - pillW * 1.3f;
        startY = selY = h - pillH * 1.2f;
    }

    /** Region test: returns NesLib button index or -1. */
    private int hit(float x, float y) {
        // D-pad (square cross, corners rejected)
        float dx = x - padX;
        float dy = y - padY;
        float corner = padR * 0.62f;
        if (Math.abs(dx) < padR && Math.abs(dy) < padR
                && !(Math.abs(dx) > corner && Math.abs(dy) > corner)) {
            if (Math.abs(dx) > Math.abs(dy)) return dx > 0 ? NesLib.BTN_RIGHT : NesLib.BTN_LEFT;
            return dy > 0 ? NesLib.BTN_DOWN : NesLib.BTN_UP;
        }
        // A / B
        TMP.set(btnAX - btnR, btnAY - btnR, btnAX + btnR, btnAY + btnR);
        if (TMP.contains(x, y)) return NesLib.BTN_A;
        TMP.set(btnBX - btnR, btnBY - btnR, btnBX + btnR, btnBY + btnR);
        if (TMP.contains(x, y)) return NesLib.BTN_B;
        // Start / Select
        TMP.set(startX - pillW, startY - pillH, startX + pillW, startY + pillH);
        if (TMP.contains(x, y)) return NesLib.BTN_START;
        TMP.set(selX - pillW, selY - pillH, selX + pillW, selY + pillH);
        if (TMP.contains(x, y)) return NesLib.BTN_SELECT;
        return -1;
    }

    @Override
    public boolean onTouchEvent(MotionEvent ev) {
        boolean[] now = new boolean[8];
        for (int i = 0; i < ev.getPointerCount(); i++) {
            int btn = hit(ev.getX(i), ev.getY(i));
            if (btn >= 0) now[btn] = true;
        }
        for (int b = 0; b < 8; b++) {
            if (now[b] != pressed[b]) {
                pressed[b] = now[b];
                NesLib.key(b, now[b]);
            }
        }
        invalidate();
        return true;
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        layout();
    }

    @Override
    protected void onDraw(Canvas c) {
        float alpha = 0.22f;
        // D-pad cross
        paint.setStyle(Paint.Style.FILL);
        paint.setColor(Color.WHITE);
        paint.setAlpha((int) (255 * alpha));
        float arm = padR * 0.42f;
        c.drawRoundRect(new RectF(padX - arm, padY - padR, padX + arm, padY + padR),
                        arm, arm, paint);
        c.drawRoundRect(new RectF(padX - padR, padY - arm, padX + padR, padY + arm),
                        arm, arm, paint);
        // pressed directions brighter
        paint.setAlpha(90);
        if (pressed[NesLib.BTN_UP])
            c.drawRect(padX - arm, padY - padR, padX + arm, padY - arm * 0.6f, paint);
        if (pressed[NesLib.BTN_DOWN])
            c.drawRect(padX - arm, padY + arm * 0.6f, padX + arm, padY + padR, paint);
        if (pressed[NesLib.BTN_LEFT])
            c.drawRect(padX - padR, padY - arm, padX - arm * 0.6f, padY + arm, paint);
        if (pressed[NesLib.BTN_RIGHT])
            c.drawRect(padX + arm * 0.6f, padY - arm, padX + padR, padY + arm, paint);

        // A / B
        paint.setAlpha((int) (255 * alpha));
        c.drawCircle(btnBX, btnBY, btnR, paint);
        c.drawCircle(btnAX, btnAY, btnR, paint);
        paint.setAlpha(255);
        paint.setTextSize(btnR * 0.9f);
        paint.setTextAlign(Paint.Align.CENTER);
        paint.setAlpha(140);
        c.drawText("B", btnBX, btnBY + btnR * 0.3f, paint);
        c.drawText("A", btnAX, btnAY + btnR * 0.3f, paint);

        // Select / Start pills
        paint.setAlpha((int) (255 * alpha));
        TMP.set(selX - pillW, selY - pillH, selX + pillW, selY + pillH);
        c.drawRoundRect(TMP, pillH, pillH, paint);
        TMP.set(startX - pillW, startY - pillH, startX + pillW, startY + pillH);
        c.drawRoundRect(TMP, pillH, pillH, paint);
        paint.setAlpha(140);
        paint.setTextSize(pillH * 0.7f);
        c.drawText("SEL", selX, selY + pillH * 0.25f, paint);
        c.drawText("ST", startX, startY + pillH * 0.25f, paint);
        paint.setAlpha(255);
        paint.setTextAlign(Paint.Align.LEFT);
    }
}
