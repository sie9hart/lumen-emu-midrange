// SPDX-License-Identifier: GPL-2.0-or-later
package it.gssoft.lumenemu.spike;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.util.SparseArray;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;

import java.util.ArrayList;
import java.util.List;

/**
 * On-screen PS4 controller drawn over the game. Multi-touch: every finger owns one control.
 * Buttons use the runtime's virtual button indices (lumen/android_ui.cpp MapVirtualButton),
 * sticks and triggers its 0..255 axes (LX, LY, RX, RY, L2, R2).
 */
final class VirtualPadView extends View {
    interface Sink {
        void button(int index, boolean pressed);
        void axis(int axis, int value);
    }

    static final int UP = 0, RIGHT = 1, DOWN = 2, LEFT = 3, L1 = 4, R1 = 5, TRIANGLE = 6,
            CIRCLE = 7, CROSS = 8, SQUARE = 9, L3 = 10, R3 = 11, OPTIONS = 12, TOUCHPAD = 13;
    private static final int AXIS_L2 = 4, AXIS_R2 = 5;

    /** A round or rectangular button; trigger buttons drive an axis instead of a bit. */
    private static final class Button {
        final int index; // virtual button index, or -1 for an axis trigger
        final int axis;
        final String label;
        final boolean round;
        final RectF box = new RectF();
        int holders;

        Button(int index, int axis, String label, boolean round) {
            this.index = index;
            this.axis = axis;
            this.label = label;
            this.round = round;
        }

        boolean hit(float x, float y, float slop) {
            if (round) {
                float dx = x - box.centerX(), dy = y - box.centerY();
                float r = box.width() / 2 + slop;
                return dx * dx + dy * dy <= r * r;
            }
            return x >= box.left - slop && x <= box.right + slop
                    && y >= box.top - slop && y <= box.bottom + slop;
        }
    }

    private static final class Stick {
        final int axisX, axisY;
        float cx, cy, radius, knobX, knobY;

        Stick(int axisX, int axisY) {
            this.axisX = axisX;
            this.axisY = axisY;
        }

        boolean hit(float x, float y) {
            float dx = x - cx, dy = y - cy, r = radius * 1.35f;
            return dx * dx + dy * dy <= r * r;
        }
    }

    private final Sink sink;
    private final List<Button> buttons = new ArrayList<>();
    private final Stick leftStick = new Stick(0, 1);
    private final Stick rightStick = new Stick(2, 3);
    /** pointer id -> Button or Stick it holds */
    private final SparseArray<Object> owners = new SparseArray<>();
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint stroke = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private float slop;

    VirtualPadView(Context context, Sink sink) {
        super(context);
        this.sink = sink;
        stroke.setStyle(Paint.Style.STROKE);
        stroke.setColor(Color.argb(150, 255, 255, 255));
        text.setColor(Color.argb(210, 255, 255, 255));
        text.setTextAlign(Paint.Align.CENTER);
        text.setFakeBoldText(true);
        buttons.add(new Button(UP, -1, "▲", false));
        buttons.add(new Button(RIGHT, -1, "▶", false));
        buttons.add(new Button(DOWN, -1, "▼", false));
        buttons.add(new Button(LEFT, -1, "◀", false));
        buttons.add(new Button(TRIANGLE, -1, "△", true));
        buttons.add(new Button(CIRCLE, -1, "○", true));
        buttons.add(new Button(CROSS, -1, "✕", true));
        buttons.add(new Button(SQUARE, -1, "□", true));
        buttons.add(new Button(L1, -1, "L1", false));
        buttons.add(new Button(-1, AXIS_L2, "L2", false));
        buttons.add(new Button(R1, -1, "R1", false));
        buttons.add(new Button(-1, AXIS_R2, "R2", false));
        buttons.add(new Button(OPTIONS, -1, "OPTIONS", false));
        buttons.add(new Button(TOUCHPAD, -1, "TOUCHPAD", false));
        buttons.add(new Button(L3, -1, "L3", true));
        buttons.add(new Button(R3, -1, "R3", true));
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        float u = h / 10f;
        slop = u * 0.15f;
        stroke.setStrokeWidth(Math.max(2f, u * 0.04f));
        text.setTextSize(u * 0.38f);

        place(leftStick, w * 0.12f, h * 0.70f, u * 1.45f);
        place(rightStick, w * 0.76f, h * 0.82f, u * 1.05f);

        float dpadX = w * 0.12f, dpadY = h * 0.30f, d = u * 0.85f, half = u * 0.42f;
        square(find(UP), dpadX, dpadY - d, half);
        square(find(DOWN), dpadX, dpadY + d, half);
        square(find(LEFT), dpadX - d, dpadY, half);
        square(find(RIGHT), dpadX + d, dpadY, half);

        float faceX = w * 0.89f, faceY = h * 0.55f, f = u * 1.05f, r = u * 0.52f;
        circle(find(TRIANGLE), faceX, faceY - f, r);
        circle(find(CROSS), faceX, faceY + f, r);
        circle(find(SQUARE), faceX - f, faceY, r);
        circle(find(CIRCLE), faceX + f, faceY, r);

        float bw = u * 0.75f, bh = u * 0.38f, top = u * 0.55f;
        rect(findAxis(AXIS_L2), w * 0.05f, top, bw, bh);
        rect(find(L1), w * 0.05f, top + bh * 2.6f, bw, bh);
        rect(findAxis(AXIS_R2), w * 0.95f, top, bw, bh);
        rect(find(R1), w * 0.95f, top + bh * 2.6f, bw, bh);
        rect(find(OPTIONS), w * 0.62f, top, u * 0.95f, bh);
        rect(find(TOUCHPAD), w * 0.50f, top, u * 1.1f, bh);
        circle(find(L3), w * 0.24f, h * 0.90f, u * 0.38f);
        circle(find(R3), w * 0.64f, h * 0.90f, u * 0.38f);
    }

    private static void place(Stick s, float x, float y, float r) {
        s.cx = x;
        s.cy = y;
        s.radius = r;
        s.knobX = x;
        s.knobY = y;
    }

    private Button find(int index) {
        for (Button b : buttons) {
            if (b.index == index && index >= 0) {
                return b;
            }
        }
        return null;
    }

    private Button findAxis(int axis) {
        for (Button b : buttons) {
            if (b.index < 0 && b.axis == axis) {
                return b;
            }
        }
        return null;
    }

    private static void square(Button b, float x, float y, float half) {
        if (b != null) b.box.set(x - half, y - half, x + half, y + half);
    }

    private static void circle(Button b, float x, float y, float r) {
        if (b != null) b.box.set(x - r, y - r, x + r, y + r);
    }

    private static void rect(Button b, float x, float y, float halfW, float halfH) {
        if (b != null) b.box.set(x - halfW, y - halfH, x + halfW, y + halfH);
    }

    @Override
    public boolean onTouchEvent(MotionEvent event) {
        int action = event.getActionMasked();
        switch (action) {
        case MotionEvent.ACTION_DOWN:
        case MotionEvent.ACTION_POINTER_DOWN: {
            int i = event.getActionIndex();
            grab(event.getPointerId(i), event.getX(i), event.getY(i));
            break;
        }
        case MotionEvent.ACTION_MOVE:
            for (int i = 0; i < event.getPointerCount(); i++) {
                move(event.getPointerId(i), event.getX(i), event.getY(i));
            }
            break;
        case MotionEvent.ACTION_UP:
        case MotionEvent.ACTION_POINTER_UP:
            release(event.getPointerId(event.getActionIndex()));
            break;
        case MotionEvent.ACTION_CANCEL:
            releaseAll();
            break;
        default:
            break;
        }
        invalidate();
        return true;
    }

    private void grab(int pointer, float x, float y) {
        if (leftStick.hit(x, y)) {
            owners.put(pointer, leftStick);
            moveStick(leftStick, x, y);
            return;
        }
        if (rightStick.hit(x, y)) {
            owners.put(pointer, rightStick);
            moveStick(rightStick, x, y);
            return;
        }
        Button b = buttonAt(x, y);
        if (b != null) {
            owners.put(pointer, b);
            press(b);
        }
    }

    private void move(int pointer, float x, float y) {
        Object owner = owners.get(pointer);
        if (owner instanceof Stick) {
            moveStick((Stick) owner, x, y);
        } else if (owner instanceof Button) {
            // Sliding a finger across the D-pad or face buttons moves the press with it.
            Button now = buttonAt(x, y);
            if (now != null && now != owner) {
                unpress((Button) owner);
                owners.put(pointer, now);
                press(now);
            }
        }
    }

    private void release(int pointer) {
        Object owner = owners.get(pointer);
        owners.remove(pointer);
        if (owner instanceof Stick) {
            Stick s = (Stick) owner;
            moveStick(s, s.cx, s.cy);
        } else if (owner instanceof Button) {
            unpress((Button) owner);
        }
    }

    void releaseAll() {
        for (int i = owners.size() - 1; i >= 0; i--) {
            release(owners.keyAt(i));
        }
        invalidate();
    }

    private Button buttonAt(float x, float y) {
        for (Button b : buttons) {
            if (b.hit(x, y, slop)) {
                return b;
            }
        }
        return null;
    }

    private void press(Button b) {
        if (b.holders++ == 0) {
            send(b, true);
            performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
        }
    }

    private void unpress(Button b) {
        if (b.holders > 0 && --b.holders == 0) {
            send(b, false);
        }
    }

    private void send(Button b, boolean pressed) {
        if (b.index >= 0) {
            sink.button(b.index, pressed);
        } else {
            sink.axis(b.axis, pressed ? 255 : 0);
        }
    }

    private void moveStick(Stick s, float x, float y) {
        float dx = x - s.cx, dy = y - s.cy;
        float length = (float) Math.sqrt(dx * dx + dy * dy);
        if (length > s.radius) {
            dx = dx / length * s.radius;
            dy = dy / length * s.radius;
        }
        s.knobX = s.cx + dx;
        s.knobY = s.cy + dy;
        sink.axis(s.axisX, Math.round(128 + dx / s.radius * 127));
        sink.axis(s.axisY, Math.round(128 + dy / s.radius * 127));
    }

    @Override
    protected void onDraw(Canvas canvas) {
        drawStick(canvas, leftStick);
        drawStick(canvas, rightStick);
        for (Button b : buttons) {
            fill.setColor(b.holders > 0 ? Color.argb(150, 255, 255, 255) : Color.argb(55, 0, 0, 0));
            if (b.round) {
                float r = b.box.width() / 2;
                canvas.drawCircle(b.box.centerX(), b.box.centerY(), r, fill);
                canvas.drawCircle(b.box.centerX(), b.box.centerY(), r, stroke);
            } else {
                float corner = b.box.height() * 0.3f;
                canvas.drawRoundRect(b.box, corner, corner, fill);
                canvas.drawRoundRect(b.box, corner, corner, stroke);
            }
            float size = text.getTextSize();
            if (b.label.length() > 3) {
                text.setTextSize(Math.min(size, b.box.height() * 0.45f));
            }
            canvas.drawText(b.label, b.box.centerX(),
                    b.box.centerY() - (text.descent() + text.ascent()) / 2, text);
            text.setTextSize(size);
        }
    }

    private void drawStick(Canvas canvas, Stick s) {
        fill.setColor(Color.argb(45, 0, 0, 0));
        canvas.drawCircle(s.cx, s.cy, s.radius, fill);
        canvas.drawCircle(s.cx, s.cy, s.radius, stroke);
        fill.setColor(Color.argb(120, 255, 255, 255));
        canvas.drawCircle(s.knobX, s.knobY, s.radius * 0.42f, fill);
    }
}
