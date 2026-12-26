package com.wew.client;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.view.View;

/**
 * Crisp non-touchable vector PvP crosshair rendered in the exact center of the screen.
 */
public final class CrosshairView extends View {

    private final Paint outlinePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint fillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);

    private int style = PvpConfig.CROSSHAIR_CROSS;
    private float sizePx = 36f;
    private int color = PvpTheme.ACCENT_CYAN;

    public CrosshairView(Context context) {
        super(context);
        setClickable(false);
        setFocusable(false);

        outlinePaint.setColor(Color.parseColor("#CC000000"));
        outlinePaint.setStyle(Paint.Style.STROKE);
        outlinePaint.setStrokeCap(Paint.Cap.ROUND);

        fillPaint.setColor(color);
        fillPaint.setStyle(Paint.Style.STROKE);
        fillPaint.setStrokeCap(Paint.Cap.ROUND);
    }

    public void applyConfig(PvpConfig config) {
        setVisibility(config.isCrosshairEnabled() ? View.VISIBLE : View.GONE);
        style = config.getCrosshairStyle();
        sizePx = PvpTheme.dp(getContext(), config.getCrosshairSizeDp());
        color = config.getCrosshairColor();
        fillPaint.setColor(color);
        invalidate();
    }

    @Override
    protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        float cx = getWidth() * 0.5f;
        float cy = getHeight() * 0.5f;
        float half = sizePx * 0.5f;
        float stroke = Math.max(2f, PvpTheme.dp(getContext(), 2f));
        float gap = Math.max(2f, sizePx * 0.16f);

        outlinePaint.setStrokeWidth(stroke + 2.5f);
        fillPaint.setStrokeWidth(stroke);

        if (style == PvpConfig.CROSSHAIR_DOT) {
            float r = Math.max(3f, sizePx * 0.16f);
            outlinePaint.setStyle(Paint.Style.FILL);
            fillPaint.setStyle(Paint.Style.FILL);
            canvas.drawCircle(cx, cy, r + 1.5f, outlinePaint);
            canvas.drawCircle(cx, cy, r, fillPaint);
            outlinePaint.setStyle(Paint.Style.STROKE);
            fillPaint.setStyle(Paint.Style.STROKE);
            return;
        }

        if (style == PvpConfig.CROSSHAIR_CIRCLE) {
            float r = half * 0.72f;
            canvas.drawCircle(cx, cy, r, outlinePaint);
            canvas.drawCircle(cx, cy, r, fillPaint);
            // Tiny center dot
            fillPaint.setStyle(Paint.Style.FILL);
            canvas.drawCircle(cx, cy, Math.max(2f, stroke * 0.6f), fillPaint);
            fillPaint.setStyle(Paint.Style.STROKE);
            return;
        }

        // CROSS or T-CROSS
        // Left & Right arms
        drawSegment(canvas, cx - half, cy, cx - gap, cy);
        drawSegment(canvas, cx + gap, cy, cx + half, cy);
        // Bottom arm
        drawSegment(canvas, cx, cy + gap, cx, cy + half);
        // Top arm only for full Cross
        if (style == PvpConfig.CROSSHAIR_CROSS) {
            drawSegment(canvas, cx, cy - half, cx, cy - gap);
        }
    }

    private void drawSegment(Canvas c, float x1, float y1, float x2, float y2) {
        c.drawLine(x1, y1, x2, y2, outlinePaint);
        c.drawLine(x1, y1, x2, y2, fillPaint);
    }
}
