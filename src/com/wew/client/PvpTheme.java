package com.wew.client;

import android.content.Context;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.util.TypedValue;

/**
 * Centralized visual theme & drawable factory for WEW CLIENT (Android Touch OLED + Glass).
 * All colors and accents live here so the entire client can be re-themed in minutes.
 */
public final class PvpTheme {

    // Core dark OLED surfaces
    public static final int BG_SCREEN = Color.parseColor("#0B0E14");
    public static final int BG_MODAL = Color.parseColor("#EC0A0D14");
    public static final int BG_CARD = Color.parseColor("#141926");
    public static final int BG_CARD_ALT = Color.parseColor("#1A2133");
    public static final int BG_HUD_PILL = Color.parseColor("#B80D121C");
    public static final int BG_TOUCH_BTN = Color.parseColor("#880D121C");
    public static final int BG_TOUCH_BTN_ACTIVE = Color.parseColor("#CC1D4ED8");

    // Brand & interactive accents (Cyan <-> Violet)
    public static final int ACCENT_CYAN = Color.parseColor("#38BDF8");
    public static final int ACCENT_PURPLE = Color.parseColor("#8B5CF6");
    public static final int ACCENT_GREEN = Color.parseColor("#22C55E");
    public static final int ACCENT_AMBER = Color.parseColor("#F59E0B");
    public static final int ACCENT_RED = Color.parseColor("#EF4444");

    // Borders
    public static final int BORDER_SUBTLE = Color.parseColor("#2A344B");
    public static final int BORDER_ACTIVE = Color.parseColor("#38BDF8");
    public static final int BORDER_HUD = Color.parseColor("#5538BDF8");
    public static final int BORDER_MOVE_MODE = Color.parseColor("#FF38BDF8");

    // Typography
    public static final int TEXT_PRIMARY = Color.parseColor("#F8FAFC");
    public static final int TEXT_SECONDARY = Color.parseColor("#94A3B8");
    public static final int TEXT_MUTED = Color.parseColor("#64748B");

    private PvpTheme() {}

    public static int dp(Context ctx, float dp) {
        return Math.round(TypedValue.applyDimension(
                TypedValue.COMPLEX_UNIT_DIP, dp, ctx.getResources().getDisplayMetrics()));
    }

    public static GradientDrawable makeRoundedBg(Context ctx, int fillColor, int strokeColor, float radiusDp, float strokeDp) {
        GradientDrawable d = new GradientDrawable();
        d.setShape(GradientDrawable.RECTANGLE);
        d.setColor(fillColor);
        d.setCornerRadius(dp(ctx, radiusDp));
        if (strokeDp > 0f && strokeColor != 0) {
            d.setStroke(Math.max(1, dp(ctx, strokeDp)), strokeColor);
        }
        return d;
    }

    public static GradientDrawable makeGradientBg(Context ctx, int startColor, int endColor,
                                                  int strokeColor, float radiusDp, float strokeDp) {
        GradientDrawable d = new GradientDrawable(
                GradientDrawable.Orientation.LEFT_RIGHT,
                new int[]{startColor, endColor});
        d.setShape(GradientDrawable.RECTANGLE);
        d.setCornerRadius(dp(ctx, radiusDp));
        if (strokeDp > 0f && strokeColor != 0) {
            d.setStroke(Math.max(1, dp(ctx, strokeDp)), strokeColor);
        }
        return d;
    }

    public static GradientDrawable makeHeroBannerBg(Context ctx) {
        GradientDrawable d = new GradientDrawable(
                GradientDrawable.Orientation.TL_BR,
                new int[]{Color.parseColor("#132338"), Color.parseColor("#181533"), Color.parseColor("#0F172A")});
        d.setShape(GradientDrawable.RECTANGLE);
        d.setCornerRadius(dp(ctx, 20));
        d.setStroke(Math.max(1, dp(ctx, 1.5f)), Color.parseColor("#886366F1"));
        return d;
    }

    public static GradientDrawable makePlayButtonBg(Context ctx, boolean ready) {
        if (ready) {
            return makeGradientBg(ctx, Color.parseColor("#10B981"), Color.parseColor("#0EA5E9"),
                    Color.parseColor("#66FFFFFF"), 24, 1f);
        }
        return makeRoundedBg(ctx, Color.parseColor("#334155"), BORDER_SUBTLE, 24, 1f);
    }

    public static GradientDrawable makeModalBg(Context ctx) {
        return makeRoundedBg(ctx, BG_MODAL, Color.parseColor("#AA6366F1"), 18, 1.5f);
    }

    public static GradientDrawable makeCardBg(Context ctx, boolean active) {
        return makeRoundedBg(
                ctx,
                active ? BG_CARD_ALT : BG_CARD,
                active ? Color.parseColor("#8838BDF8") : BORDER_SUBTLE,
                14,
                1f);
    }

    public static GradientDrawable makeHudPillBg(Context ctx, boolean moveMode) {
        return makeRoundedBg(
                ctx,
                BG_HUD_PILL,
                moveMode ? BORDER_MOVE_MODE : BORDER_HUD,
                10,
                moveMode ? 1.5f : 1f);
    }

    public static GradientDrawable makeCircleButtonBg(Context ctx, boolean active, boolean moveMode) {
        GradientDrawable d = new GradientDrawable();
        d.setShape(GradientDrawable.OVAL);
        d.setColor(active ? BG_TOUCH_BTN_ACTIVE : BG_TOUCH_BTN);
        int stroke = moveMode ? BORDER_MOVE_MODE : (active ? ACCENT_CYAN : Color.parseColor("#8894A3B8"));
        d.setStroke(Math.max(1, dp(ctx, active || moveMode ? 2f : 1.2f)), stroke);
        return d;
    }

    public static GradientDrawable makeWewBadgeBg(Context ctx, boolean moveMode) {
        return makeGradientBg(
                ctx,
                Color.parseColor("#D81E293B"),
                Color.parseColor("#D8312E81"),
                moveMode ? BORDER_MOVE_MODE : ACCENT_CYAN,
                18,
                1.5f);
    }
}
