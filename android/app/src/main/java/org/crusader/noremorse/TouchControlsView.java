package org.crusader.noremorse;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.util.SparseIntArray;
import android.view.MotionEvent;
import android.view.View;

import java.util.ArrayList;
import java.util.List;

public class TouchControlsView extends View {

    // SDL_GameControllerButton values
    private static final int SDL_BTN_A = 0;
    private static final int SDL_BTN_B = 1;
    private static final int SDL_BTN_X = 2;
    private static final int SDL_BTN_Y = 3;
    private static final int SDL_BTN_BACK = 4;
    private static final int SDL_BTN_START = 6;
    private static final int SDL_BTN_LEFTSTICK = 7;
    private static final int SDL_BTN_RIGHTSTICK = 8;
    private static final int SDL_BTN_LEFTSHOULDER = 9;
    private static final int SDL_BTN_RIGHTSHOULDER = 10;
    private static final int SDL_BTN_DPAD_UP = 11;
    private static final int SDL_BTN_DPAD_DOWN = 12;
    private static final int SDL_BTN_DPAD_LEFT = 13;
    private static final int SDL_BTN_DPAD_RIGHT = 14;

    // SDL_GameControllerAxis values
    private static final int SDL_AXIS_LEFTX = 0;
    private static final int SDL_AXIS_LEFTY = 1;
    private static final int SDL_AXIS_RIGHTX = 2;
    private static final int SDL_AXIS_RIGHTY = 3;
    private static final int SDL_AXIS_TRIGGERLEFT = 4;
    private static final int SDL_AXIS_TRIGGERRIGHT = 5;

    // Internal UI actions
    private static final int UI_TOGGLE_HIDE = -1;
    private static final int UI_TOGGLE_SETTINGS = -2;
    private static final int UI_SCALE_DOWN = -3;
    private static final int UI_SCALE_UP = -4;
    private static final int UI_ALPHA_DOWN = -5;
    private static final int UI_ALPHA_UP = -6;
    private static final int UI_RESET = -7;

    private static final int OWNER_LEFT_STICK = -10;
    private static final int OWNER_RIGHT_STICK = -11;

    private static final String PREFS_NAME = "crusader_touch_prefs";
    private static final String KEY_SCALE = "scale_pct";
    private static final String KEY_ALPHA = "alpha_pct";

    private static final class Button {
        final String label;
        final String subLabel;
        final int code;       // SDL button, SDL trigger axis, or UI_* action
        final boolean isAxis; // true for LT / RT triggers
        final boolean round;
        final boolean accent; // red accent for FIRE
        final boolean uiOnly; // stays visible in settings/top bar
        final RectF rect;
        int holdCount = 0;

        Button(String label, String subLabel, int code, boolean isAxis,
               boolean round, boolean accent, boolean uiOnly, RectF rect) {
            this.label = label;
            this.subLabel = subLabel;
            this.code = code;
            this.isAxis = isAxis;
            this.round = round;
            this.accent = accent;
            this.uiOnly = uiOnly;
            this.rect = rect;
        }
    }

    private static final class Stick {
        final String label;
        final int axisX;
        final int axisY;
        float cx, cy, radius;
        float normX = 0f, normY = 0f;
        int pointerId = -1;

        Stick(String label, int axisX, int axisY) {
            this.label = label;
            this.axisX = axisX;
            this.axisY = axisY;
        }

        boolean contains(float x, float y) {
            float dx = x - cx;
            float dy = y - cy;
            float hitR = radius * 1.25f;
            return dx * dx + dy * dy <= hitR * hitR;
        }
    }

    private final List<Button> buttons = new ArrayList<>();
    private final List<Button> settingsButtons = new ArrayList<>();
    private final Stick leftStick = new Stick("MOVE", SDL_AXIS_LEFTX, SDL_AXIS_LEFTY);
    private final Stick rightStick = new Stick("AIM", SDL_AXIS_RIGHTX, SDL_AXIS_RIGHTY);
    private final SparseIntArray pointerToOwner = new SparseIntArray();

    private final Paint fillIdle = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint fillPressed = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint fillAccent = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint borderIdle = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint borderPressed = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint borderAccent = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint knobPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint subTextPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint panelBg = new Paint(Paint.ANTI_ALIAS_FLAG);

    private final SharedPreferences prefs;
    private int scalePct;
    private int alphaPct;
    private boolean overlayHidden = false;
    private boolean settingsOpen = false;
    private float cornerRadius = 14f;
    private RectF settingsPanelRect = new RectF();
    private float sizeReadoutX, sizeReadoutY, alphaReadoutX, alphaReadoutY;

    public TouchControlsView(Context context) {
        super(context);
        setFocusable(false);
        setFocusableInTouchMode(false);

        prefs = context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE);
        scalePct = clamp(prefs.getInt(KEY_SCALE, 100), 60, 150);
        alphaPct = clamp(prefs.getInt(KEY_ALPHA, 70), 25, 100);

        fillIdle.setStyle(Paint.Style.FILL);
        fillPressed.setStyle(Paint.Style.FILL);
        fillAccent.setStyle(Paint.Style.FILL);
        borderIdle.setStyle(Paint.Style.STROKE);
        borderIdle.setStrokeWidth(2.5f);
        borderPressed.setStyle(Paint.Style.STROKE);
        borderPressed.setStrokeWidth(3.5f);
        borderAccent.setStyle(Paint.Style.STROKE);
        borderAccent.setStrokeWidth(3.0f);
        knobPaint.setStyle(Paint.Style.FILL);

        textPaint.setTextAlign(Paint.Align.CENTER);
        subTextPaint.setTextAlign(Paint.Align.CENTER);
        panelBg.setStyle(Paint.Style.FILL);
        panelBg.setColor(0xCC121614);

        applyAlpha();
    }

    private void applyAlpha() {
        float a = alphaPct / 100f;
        fillIdle.setColor(argb(0.35f * a, 0, 0, 0));
        fillPressed.setColor(argb(0.75f * a, 60, 115, 75));
        fillAccent.setColor(argb(0.45f * a, 145, 28, 28));
        borderIdle.setColor(argb(0.75f * a, 210, 220, 215));
        borderPressed.setColor(argb(Math.min(1f, 0.95f * a + 0.15f), 255, 255, 255));
        borderAccent.setColor(argb(0.90f * a, 240, 85, 85));
        knobPaint.setColor(argb(0.65f * a, 220, 235, 225));
        textPaint.setColor(argb(Math.min(1f, 0.92f * a + 0.15f), 255, 255, 255));
        subTextPaint.setColor(argb(0.75f * a, 190, 225, 200));
    }

    private static int argb(float alpha, int r, int g, int b) {
        int ia = clamp(Math.round(alpha * 255f), 0, 255);
        return (ia << 24) | (r << 16) | (g << 8) | b;
    }

    private static int clamp(int v, int lo, int hi) {
        return Math.max(lo, Math.min(hi, v));
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        super.onSizeChanged(w, h, oldw, oldh);
        releaseAllInputs();
        rebuildLayout(w, h);
    }

    private void rebuildLayout(int w, int h) {
        buttons.clear();
        settingsButtons.clear();
        if (w <= 0 || h <= 0) return;

        float fw = w;
        float fh = h;
        float scale = scalePct / 100f;
        float u = Math.min(fh * 0.11f, fw * 0.062f) * scale;
        float marginX = Math.max(fh * 0.025f, fw * 0.015f);
        float marginY = fh * 0.022f;
        float gap = u * 0.15f;
        cornerRadius = u * 0.18f;

        textPaint.setTextSize(Math.max(18f, u * 0.24f));
        subTextPaint.setTextSize(Math.max(13f, u * 0.16f));

        // --- TOP-CENTER BAR (fixed readable size regardless of control scale) ---
        float tbH = Math.max(44f, fh * 0.068f);
        float tbW = tbH * 1.55f;
        float tbGap = tbH * 0.18f;
        float totalTbW = 4f * tbW + 3f * tbGap;
        float tbX = (fw - totalTbW) * 0.5f;
        float tbY = marginY * 0.7f;

        addBtn("MENU", null, SDL_BTN_START, false, false, false, false, tbX, tbY, tbW, tbH);
        addBtn("LIGHT", null, SDL_BTN_BACK, false, false, false, false, tbX + (tbW + tbGap), tbY, tbW, tbH);
        addBtn("HIDE", null, UI_TOGGLE_HIDE, false, false, false, true, tbX + 2f * (tbW + tbGap), tbY, tbW, tbH);
        addBtn("SIZE", null, UI_TOGGLE_SETTINGS, false, false, false, true, tbX + 3f * (tbW + tbGap), tbY, tbW, tbH);

        // --- RESIZE / OPACITY PANEL (shown when SIZE is active) ---
        float pW = Math.min(fw * 0.62f, tbH * 9.2f);
        float pH = tbH * 2.75f;
        float pX = (fw - pW) * 0.5f;
        float pY = tbY + tbH + tbGap * 1.2f;
        settingsPanelRect.set(pX, pY, pX + pW, pY + pH);

        float sbH = tbH * 0.85f;
        float sbW = sbH * 1.1f;
        float row1Y = pY + sbH * 0.28f;
        float row2Y = row1Y + sbH + sbH * 0.25f;
        float leftCol = pX + pW * 0.34f;
        float rightCol = pX + pW * 0.64f;

        sizeReadoutX = (leftCol + sbW + rightCol) * 0.5f;
        sizeReadoutY = row1Y + sbH * 0.5f;
        alphaReadoutX = sizeReadoutX;
        alphaReadoutY = row2Y + sbH * 0.5f;

        addSettingsBtn("-", UI_SCALE_DOWN, leftCol, row1Y, sbW, sbH);
        addSettingsBtn("+", UI_SCALE_UP, rightCol, row1Y, sbW, sbH);
        addSettingsBtn("-", UI_ALPHA_DOWN, leftCol, row2Y, sbW, sbH);
        addSettingsBtn("+", UI_ALPHA_UP, rightCol, row2Y, sbW, sbH);
        addSettingsBtn("RESET", UI_RESET, pX + pW - sbW * 1.65f, row1Y, sbW * 1.45f, sbH);
        addSettingsBtn("DONE", UI_TOGGLE_SETTINGS, pX + pW - sbW * 1.65f, row2Y, sbW * 1.45f, sbH);

        // --- LEFT SIDE ---
        float shW = u * 1.05f;
        float shH = u * 0.62f;
        addBtn("ROLL L", "LB", SDL_BTN_LEFTSHOULDER, false, false, false, false, marginX, marginY, shW, shH);
        addBtn("DETON", "LT", SDL_AXIS_TRIGGERLEFT, true, false, false, false, marginX + shW + gap, marginY, shW, shH);

        // Left analog stick (bottom-left)
        float stickR = u * 1.15f;
        leftStick.radius = stickR;
        leftStick.cx = marginX + stickR;
        leftStick.cy = fh - marginY - stickR;

        // RUN (L3) beside left stick
        float runSize = u * 0.92f;
        addBtn("RUN", "L3", SDL_BTN_LEFTSTICK, false, true, false, false,
                leftStick.cx + stickR + gap * 1.2f, leftStick.cy - runSize * 0.35f, runSize, runSize);

        // Compact D-Pad above left stick (Use Item / Medkit / Prev / Next Item)
        float dSz = u * 0.58f;
        float dGap = u * 0.08f;
        float dCenterX = leftStick.cx;
        float dBottomY = leftStick.cy - stickR - gap * 1.4f;
        float dMidY = dBottomY - dSz * 2f - dGap;
        addBtn("USE", null, SDL_BTN_DPAD_UP, false, false, false, false,
                dCenterX - dSz * 0.5f, dMidY - dSz - dGap, dSz, dSz);
        addBtn("MED", null, SDL_BTN_DPAD_DOWN, false, false, false, false,
                dCenterX - dSz * 0.5f, dMidY + dSz + dGap, dSz, dSz);
        addBtn("<", null, SDL_BTN_DPAD_LEFT, false, false, false, false,
                dCenterX - dSz * 1.5f - dGap, dMidY, dSz, dSz);
        addBtn(">", null, SDL_BTN_DPAD_RIGHT, false, false, false, false,
                dCenterX + dSz * 0.5f + dGap, dMidY, dSz, dSz);

        // --- RIGHT SIDE ---
        float rEdge = fw - marginX;
        addBtn("ROLL R", "RB", SDL_BTN_RIGHTSHOULDER, false, false, false, false, rEdge - shW, marginY, shW, shH);
        addBtn("CROUCH", "R3", SDL_BTN_RIGHTSTICK, false, false, false, false, rEdge - 2f * shW - gap, marginY, shW, shH);

        // Right analog stick (bottom-right, Aim only — no auto-fire)
        rightStick.radius = stickR;
        rightStick.cx = rEdge - stickR;
        rightStick.cy = fh - marginY - stickR;

        // Dedicated FIRE button (RT) to the left of the right aim stick
        float fireSz = u * 1.22f;
        addBtn("FIRE", "RT", SDL_AXIS_TRIGGERRIGHT, true, true, true, false,
                rightStick.cx - stickR - gap * 1.2f - fireSz, rightStick.cy - fireSz * 0.65f, fireSz, fireSz);

        // Face buttons (A / B / X / Y) neatly stacked in a 2x2 grid above right stick
        float fSz = u * 0.80f;
        float fRow1Y = rightStick.cy - stickR - gap * 1.4f - fSz;
        float fRow0Y = fRow1Y - gap - fSz;
        float fCol1X = rEdge - fSz;
        float fCol0X = fCol1X - gap - fSz;

        addBtn("WPN", "Y", SDL_BTN_Y, false, true, false, false, fCol0X, fRow0Y, fSz, fSz);
        addBtn("ACT", "X", SDL_BTN_X, false, true, false, false, fCol1X, fRow0Y, fSz, fSz);
        addBtn("SEL", "A", SDL_BTN_A, false, true, false, false, fCol0X, fRow1Y, fSz, fSz);
        addBtn("JMP", "B", SDL_BTN_B, false, true, false, false, fCol1X, fRow1Y, fSz, fSz);
    }

    private void addBtn(String label, String subLabel, int code, boolean isAxis,
                        boolean round, boolean accent, boolean uiOnly,
                        float x, float y, float w, float h) {
        buttons.add(new Button(label, subLabel, code, isAxis, round, accent, uiOnly, new RectF(x, y, x + w, y + h)));
    }

    private void addSettingsBtn(String label, int code, float x, float y, float w, float h) {
        settingsButtons.add(new Button(label, null, code, false, false, false, true, new RectF(x, y, x + w, y + h)));
    }

    @Override
    protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);

        if (!overlayHidden) {
            drawStick(canvas, leftStick);
            drawStick(canvas, rightStick);
        }

        for (Button b : buttons) {
            if (overlayHidden && !b.uiOnly) continue;
            drawButton(canvas, b);
        }

        if (settingsOpen) {
            canvas.drawRoundRect(settingsPanelRect, 18f, 18f, panelBg);
            canvas.drawRoundRect(settingsPanelRect, 18f, 18f, borderIdle);

            Paint.FontMetrics fm = textPaint.getFontMetrics();
            float textOff = -(fm.ascent + fm.descent) * 0.5f;
            float labelX = settingsPanelRect.left + settingsPanelRect.width() * 0.17f;

            canvas.drawText("SIZE", labelX, sizeReadoutY + textOff, textPaint);
            canvas.drawText(scalePct + "%", sizeReadoutX, sizeReadoutY + textOff, textPaint);
            canvas.drawText("ALPHA", labelX, alphaReadoutY + textOff, textPaint);
            canvas.drawText(alphaPct + "%", alphaReadoutX, alphaReadoutY + textOff, textPaint);

            for (Button sb : settingsButtons) {
                drawButton(canvas, sb);
            }
        }
    }

    private void drawStick(Canvas canvas, Stick s) {
        boolean active = s.pointerId >= 0;
        canvas.drawCircle(s.cx, s.cy, s.radius, active ? fillPressed : fillIdle);
        canvas.drawCircle(s.cx, s.cy, s.radius, active ? borderPressed : borderIdle);

        float kx = s.cx + s.normX * (s.radius * 0.58f);
        float ky = s.cy + s.normY * (s.radius * 0.58f);
        float knobR = s.radius * 0.36f;
        canvas.drawCircle(kx, ky, knobR, knobPaint);
        canvas.drawCircle(kx, ky, knobR, active ? borderPressed : borderIdle);

        if (!active) {
            Paint.FontMetrics fm = subTextPaint.getFontMetrics();
            float off = -(fm.ascent + fm.descent) * 0.5f;
            canvas.drawText(s.label, s.cx, s.cy + off, subTextPaint);
        }
    }

    private void drawButton(Canvas canvas, Button b) {
        boolean pressed = b.holdCount > 0;
        Paint fill = pressed ? fillPressed : (b.accent ? fillAccent : fillIdle);
        Paint border = pressed ? borderPressed : (b.accent ? borderAccent : borderIdle);

        if (b.round) {
            float r = Math.min(b.rect.width(), b.rect.height()) * 0.5f;
            canvas.drawCircle(b.rect.centerX(), b.rect.centerY(), r, fill);
            canvas.drawCircle(b.rect.centerX(), b.rect.centerY(), r, border);
        } else {
            canvas.drawRoundRect(b.rect, cornerRadius, cornerRadius, fill);
            canvas.drawRoundRect(b.rect, cornerRadius, cornerRadius, border);
        }

        Paint.FontMetrics fm = textPaint.getFontMetrics();
        float textOff = -(fm.ascent + fm.descent) * 0.5f;
        float cx = b.rect.centerX();
        float cy = b.rect.centerY();

        if (b.subLabel != null) {
            canvas.drawText(b.label, cx, cy - b.rect.height() * 0.08f + textOff * 0.6f, textPaint);
            canvas.drawText(b.subLabel, cx, cy + b.rect.height() * 0.28f, subTextPaint);
        } else {
            canvas.drawText(b.label, cx, cy + textOff, textPaint);
        }
    }

    private void sendStick(Stick s, float x, float y) {
        float dx = x - s.cx;
        float dy = y - s.cy;
        float dist = (float) Math.hypot(dx, dy);
        float norm = Math.min(1f, dist / s.radius);

        if (dist > 0.001f) {
            s.normX = (dx / dist) * norm;
            s.normY = (dy / dist) * norm;
        } else {
            s.normX = 0f;
            s.normY = 0f;
        }

        // Gentle 15% deadzone rescaled past SDL's digital threshold (16000) for snappy touch response
        int ax = 0;
        int ay = 0;
        if (norm > 0.15f && dist > 0.001f) {
            float remapped = 0.54f + 0.46f * ((norm - 0.15f) / 0.85f);
            ax = clamp(Math.round((dx / dist) * remapped * 32767f), -32767, 32767);
            ay = clamp(Math.round((dy / dist) * remapped * 32767f), -32767, 32767);
        }
        safeNativeAxis(s.axisX, ax);
        safeNativeAxis(s.axisY, ay);
        invalidate();
    }

    private void resetStick(Stick s) {
        s.pointerId = -1;
        s.normX = 0f;
        s.normY = 0f;
        safeNativeAxis(s.axisX, 0);
        safeNativeAxis(s.axisY, 0);
    }

    private void handleUiAction(int action) {
        switch (action) {
            case UI_TOGGLE_HIDE:
                overlayHidden = !overlayHidden;
                if (overlayHidden) {
                    settingsOpen = false;
                    releaseGameplayInputs();
                }
                invalidate();
                break;
            case UI_TOGGLE_SETTINGS:
                settingsOpen = !settingsOpen;
                if (settingsOpen) overlayHidden = false;
                invalidate();
                break;
            case UI_SCALE_DOWN:
                updatePrefs(scalePct - 5, alphaPct);
                break;
            case UI_SCALE_UP:
                updatePrefs(scalePct + 5, alphaPct);
                break;
            case UI_ALPHA_DOWN:
                updatePrefs(scalePct, alphaPct - 5);
                break;
            case UI_ALPHA_UP:
                updatePrefs(scalePct, alphaPct + 5);
                break;
            case UI_RESET:
                updatePrefs(100, 70);
                break;
            default:
                break;
        }
    }

    private void updatePrefs(int newScale, int newAlpha) {
        int clampedScale = clamp(newScale, 60, 150);
        int clampedAlpha = clamp(newAlpha, 25, 100);
        boolean scaleChanged = clampedScale != scalePct;
        scalePct = clampedScale;
        alphaPct = clampedAlpha;
        prefs.edit().putInt(KEY_SCALE, scalePct).putInt(KEY_ALPHA, alphaPct).apply();
        applyAlpha();
        if (scaleChanged) {
            releaseGameplayInputs();
            rebuildLayout(getWidth(), getHeight());
        }
        invalidate();
    }

    private void pressButton(Button b) {
        b.holdCount++;
        if (b.code < 0) {
            handleUiAction(b.code);
            return;
        }
        if (b.holdCount == 1) {
            if (b.isAxis) safeNativeAxis(b.code, 32767);
            else safeNativeButton(b.code, true);
        }
        invalidate();
    }

    private void releaseButton(Button b) {
        if (b.holdCount <= 0) return;
        b.holdCount--;
        if (b.code >= 0 && b.holdCount == 0) {
            if (b.isAxis) safeNativeAxis(b.code, 0);
            else safeNativeButton(b.code, false);
        }
        invalidate();
    }

    private void releaseGameplayInputs() {
        resetStick(leftStick);
        resetStick(rightStick);
        for (int i = pointerToOwner.size() - 1; i >= 0; i--) {
            int owner = pointerToOwner.valueAt(i);
            if (owner == OWNER_LEFT_STICK || owner == OWNER_RIGHT_STICK) {
                pointerToOwner.removeAt(i);
            } else if (owner >= 0 && owner < buttons.size() && !buttons.get(owner).uiOnly) {
                releaseButton(buttons.get(owner));
                pointerToOwner.removeAt(i);
            }
        }
        for (Button b : buttons) {
            if (!b.uiOnly && b.holdCount > 0) {
                b.holdCount = 0;
                if (b.isAxis) safeNativeAxis(b.code, 0);
                else safeNativeButton(b.code, false);
            }
        }
        invalidate();
    }

    public void releaseAllInputs() {
        pointerToOwner.clear();
        resetStick(leftStick);
        resetStick(rightStick);
        for (Button b : buttons) {
            if (b.code >= 0 && b.holdCount > 0) {
                if (b.isAxis) safeNativeAxis(b.code, 0);
                else safeNativeButton(b.code, false);
            }
            b.holdCount = 0;
        }
        for (Button sb : settingsButtons) sb.holdCount = 0;
        invalidate();
    }

    private static void safeNativeButton(int btn, boolean pressed) {
        try {
            CrusaderActivity.nativePadButton(btn, pressed);
        } catch (UnsatisfiedLinkError ignored) {
        }
    }

    private static void safeNativeAxis(int axis, int value) {
        try {
            CrusaderActivity.nativePadAxis(axis, value);
        } catch (UnsatisfiedLinkError ignored) {
        }
    }

    @Override
    public boolean onTouchEvent(MotionEvent event) {
        int action = event.getActionMasked();
        int idx = event.getActionIndex();
        int pid = event.getPointerId(idx);

        switch (action) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN: {
                float x = event.getX(idx);
                float y = event.getY(idx);

                if (settingsOpen) {
                    for (int i = 0; i < settingsButtons.size(); i++) {
                        Button sb = settingsButtons.get(i);
                        if (sb.rect.contains(x, y)) {
                            pointerToOwner.put(pid, 1000 + i);
                            pressButton(sb);
                            return true;
                        }
                    }
                    if (settingsPanelRect.contains(x, y)) return true;
                }

                for (int i = 0; i < buttons.size(); i++) {
                    Button b = buttons.get(i);
                    if (overlayHidden && !b.uiOnly) continue;
                    if (b.rect.contains(x, y)) {
                        pointerToOwner.put(pid, i);
                        pressButton(b);
                        return true;
                    }
                }

                if (!overlayHidden) {
                    if (leftStick.pointerId < 0 && leftStick.contains(x, y)) {
                        leftStick.pointerId = pid;
                        pointerToOwner.put(pid, OWNER_LEFT_STICK);
                        sendStick(leftStick, x, y);
                        return true;
                    }
                    if (rightStick.pointerId < 0 && rightStick.contains(x, y)) {
                        rightStick.pointerId = pid;
                        pointerToOwner.put(pid, OWNER_RIGHT_STICK);
                        sendStick(rightStick, x, y);
                        return true;
                    }
                }

                // Taps on open screen space fall through to SDL2 (menus / keypads)
                return pointerToOwner.size() > 0;
            }

            case MotionEvent.ACTION_MOVE: {
                if (pointerToOwner.size() == 0) return false;
                for (int i = 0; i < event.getPointerCount(); i++) {
                    int movePid = event.getPointerId(i);
                    int owner = pointerToOwner.get(movePid, -999);
                    if (owner == OWNER_LEFT_STICK) {
                        sendStick(leftStick, event.getX(i), event.getY(i));
                    } else if (owner == OWNER_RIGHT_STICK) {
                        sendStick(rightStick, event.getX(i), event.getY(i));
                    }
                }
                return true;
            }

            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP: {
                int owner = pointerToOwner.get(pid, -999);
                if (owner != -999) {
                    pointerToOwner.delete(pid);
                    if (owner == OWNER_LEFT_STICK) {
                        resetStick(leftStick);
                        invalidate();
                    } else if (owner == OWNER_RIGHT_STICK) {
                        resetStick(rightStick);
                        invalidate();
                    } else if (owner >= 1000 && owner - 1000 < settingsButtons.size()) {
                        releaseButton(settingsButtons.get(owner - 1000));
                    } else if (owner >= 0 && owner < buttons.size()) {
                        releaseButton(buttons.get(owner));
                    }
                }
                return true;
            }

            case MotionEvent.ACTION_CANCEL:
                releaseAllInputs();
                return true;

            default:
                return false;
        }
    }

    @Override
    public void onWindowFocusChanged(boolean hasWindowFocus) {
        super.onWindowFocusChanged(hasWindowFocus);
        if (!hasWindowFocus) releaseAllInputs();
    }

    @Override
    protected void onDetachedFromWindow() {
        releaseAllInputs();
        super.onDetachedFromWindow();
    }
}
