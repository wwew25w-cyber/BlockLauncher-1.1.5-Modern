package com.wew.client;

import android.content.Context;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.util.TypedValue;

/**
 * Centralized dynamic theme & drawable factory for WEW CLIENT.
 * Theme 0 (Default): Dark Crimson Esports (obsidian + deep crimson accents)
 * Theme 1: Cyber Cyan
 * Theme 2: Obsidian Violet
 */
public final class PvpTheme {

    public static final int THEME_DARK_CRIMSON = 0;
    public static final int THEME_CYBER_CYAN = 1;
    public static final int THEME_OBSIDIAN_VIOLET = 2;

    private static int activeTheme = THEME_DARK_CRIMSON;

    // Dynamic OLED surfaces (initialized to Dark Crimson Esports)
    public static int BG_SCREEN = Color.parseColor("#09060A");
    public static int BG_MODAL = Color.parseColor("#F20B060B");
    public static int BG_CARD = Color.parseColor("#160D12");
    public static int BG_CARD_ALT = Color.parseColor("#27111B");
    public static int BG_HUD_PILL = Color.parseColor("#C60E070B");
    public static int BG_TOUCH_BTN = Color.parseColor("#920E080C");
    public static int BG_TOUCH_BTN_ACTIVE = Color.parseColor("#DCBE123C");

    // Brand & interactive accents (ACCENT_CYAN acts as primary theme accent across all views)
    public static int ACCENT_CYAN = Color.parseColor("#F43F5E");
    public static int ACCENT_SOFT = Color.parseColor("#FDA4AF");
    public static int ACCENT_PURPLE = Color.parseColor("#9F1239");
    public static int ACCENT_GREEN = Color.parseColor("#22C55E");
    public static int ACCENT_AMBER = Color.parseColor("#F59E0B");
    public static int ACCENT_RED = Color.parseColor("#EF4444");

    // Borders
    public static int BORDER_SUBTLE = Color.parseColor("#3B1825");
    public static int BORDER_ACTIVE = Color.parseColor("#F43F5E");
    public static int BORDER_HUD = Color.parseColor("#7CE11D48");
    public static int BORDER_MOVE_MODE = Color.parseColor("#FFFB7185");
    public static int BORDER_MODAL = Color.parseColor("#B8E11D48");

    // Hero, Play CTA, and WEW badge gradients
    public static int HERO_START = Color.parseColor("#280B15");
    public static int HERO_MID = Color.parseColor("#17080F");
    public static int HERO_END = Color.parseColor("#0C060A");
    public static int PLAY_START = Color.parseColor("#DC2626");
    public static int PLAY_END = Color.parseColor("#9F1239");
    public static int PLAY_TEXT = Color.parseColor("#FFF5F7");
    public static int PLAY_SUBTEXT = Color.parseColor("#FECDD3");
    public static int SWITCH_ON_TEXT = Color.parseColor("#FFF5F7");
    public static int WEW_BADGE_START = Color.parseColor("#E02A0E19");
    public static int WEW_BADGE_END = Color.parseColor("#E06E112A");
    public static int TAB_SEL_BG = Color.parseColor("#3AF43F5E");

    // Typography
    public static final int TEXT_PRIMARY = Color.parseColor("#F8FAFC");
    public static final int TEXT_SECONDARY = Color.parseColor("#B8A3AD");
    public static final int TEXT_MUTED = Color.parseColor("#7E6873");

    private PvpTheme() {}

    public static int getActiveTheme() {
        return activeTheme;
    }

    public static void applyTheme(int themeIdx) {
        activeTheme = themeIdx;
        if (themeIdx == THEME_CYBER_CYAN) {
            BG_SCREEN = Color.parseColor("#0B0E14");
            BG_MODAL = Color.parseColor("#EC0A0D14");
            BG_CARD = Color.parseColor("#141926");
            BG_CARD_ALT = Color.parseColor("#1A2133");
            BG_HUD_PILL = Color.parseColor("#B80D121C");
            BG_TOUCH_BTN = Color.parseColor("#880D121C");
            BG_TOUCH_BTN_ACTIVE = Color.parseColor("#CC1D4ED8");

            ACCENT_CYAN = Color.parseColor("#38BDF8");
            ACCENT_SOFT = Color.parseColor("#7DD3FC");
            ACCENT_PURPLE = Color.parseColor("#8B5CF6");

            BORDER_SUBTLE = Color.parseColor("#2A344B");
            BORDER_ACTIVE = Color.parseColor("#38BDF8");
            BORDER_HUD = Color.parseColor("#5538BDF8");
            BORDER_MOVE_MODE = Color.parseColor("#FF38BDF8");
            BORDER_MODAL = Color.parseColor("#AA6366F1");

            HERO_START = Color.parseColor("#132338");
            HERO_MID = Color.parseColor("#181533");
            HERO_END = Color.parseColor("#0F172A");
            PLAY_START = Color.parseColor("#10B981");
            PLAY_END = Color.parseColor("#0EA5E9");
            PLAY_TEXT = Color.parseColor("#04121D");
            PLAY_SUBTEXT = Color.parseColor("#06283D");
            SWITCH_ON_TEXT = Color.parseColor("#04121D");
            WEW_BADGE_START = Color.parseColor("#D81E293B");
            WEW_BADGE_END = Color.parseColor("#D8312E81");
            TAB_SEL_BG = Color.parseColor("#3338BDF8");
        } else if (themeIdx == THEME_OBSIDIAN_VIOLET) {
            BG_SCREEN = Color.parseColor("#09070F");
            BG_MODAL = Color.parseColor("#F00C0915");
            BG_CARD = Color.parseColor("#161124");
            BG_CARD_ALT = Color.parseColor("#23193A");
            BG_HUD_PILL = Color.parseColor("#C20F0B1A");
            BG_TOUCH_BTN = Color.parseColor("#90120D1F");
            BG_TOUCH_BTN_ACTIVE = Color.parseColor("#CC7C3AED");

            ACCENT_CYAN = Color.parseColor("#C084FC");
            ACCENT_SOFT = Color.parseColor("#E9D5FF");
            ACCENT_PURPLE = Color.parseColor("#7C3AED");

            BORDER_SUBTLE = Color.parseColor("#32254D");
            BORDER_ACTIVE = Color.parseColor("#C084FC");
            BORDER_HUD = Color.parseColor("#70A855F7");
            BORDER_MOVE_MODE = Color.parseColor("#FFD8B4FE");
            BORDER_MODAL = Color.parseColor("#B08B5CF6");

            HERO_START = Color.parseColor("#22123B");
            HERO_MID = Color.parseColor("#150C26");
            HERO_END = Color.parseColor("#0B0814");
            PLAY_START = Color.parseColor("#9333EA");
            PLAY_END = Color.parseColor("#6D28D9");
            PLAY_TEXT = Color.parseColor("#FAF5FF");
            PLAY_SUBTEXT = Color.parseColor("#E9D5FF");
            SWITCH_ON_TEXT = Color.parseColor("#FAF5FF");
            WEW_BADGE_START = Color.parseColor("#DC22123B");
            WEW_BADGE_END = Color.parseColor("#DC4C1D95");
            TAB_SEL_BG = Color.parseColor("#38C084FC");
        } else {
            // Default: Dark Crimson Esports
            activeTheme = THEME_DARK_CRIMSON;
            BG_SCREEN = Color.parseColor("#09060A");
            BG_MODAL = Color.parseColor("#F20B060B");
            BG_CARD = Color.parseColor("#160D12");
            BG_CARD_ALT = Color.parseColor("#27111B");
            BG_HUD_PILL = Color.parseColor("#C60E070B");
            BG_TOUCH_BTN = Color.parseColor("#920E080C");
            BG_TOUCH_BTN_ACTIVE = Color.parseColor("#DCBE123C");

            ACCENT_CYAN = Color.parseColor("#F43F5E");
            ACCENT_SOFT = Color.parseColor("#FDA4AF");
            ACCENT_PURPLE = Color.parseColor("#9F1239");

            BORDER_SUBTLE = Color.parseColor("#3B1825");
            BORDER_ACTIVE = Color.parseColor("#F43F5E");
            BORDER_HUD = Color.parseColor("#7CE11D48");
            BORDER_MOVE_MODE = Color.parseColor("#FFFB7185");
            BORDER_MODAL = Color.parseColor("#B8E11D48");

            HERO_START = Color.parseColor("#280B15");
            HERO_MID = Color.parseColor("#17080F");
            HERO_END = Color.parseColor("#0C060A");
            PLAY_START = Color.parseColor("#DC2626");
            PLAY_END = Color.parseColor("#9F1239");
            PLAY_TEXT = Color.parseColor("#FFF5F7");
            PLAY_SUBTEXT = Color.parseColor("#FECDD3");
            SWITCH_ON_TEXT = Color.parseColor("#FFF5F7");
            WEW_BADGE_START = Color.parseColor("#E02A0E19");
            WEW_BADGE_END = Color.parseColor("#E06E112A");
            TAB_SEL_BG = Color.parseColor("#3AF43F5E");
        }
    }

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
                new int[]{HERO_START, HERO_MID, HERO_END});
        d.setShape(GradientDrawable.RECTANGLE);
        d.setCornerRadius(dp(ctx, 20));
        d.setStroke(Math.max(1, dp(ctx, 1.5f)), BORDER_MODAL);
        return d;
    }

    public static GradientDrawable makePlayButtonBg(Context ctx, boolean ready) {
        if (ready) {
            return makeGradientBg(ctx, PLAY_START, PLAY_END,
                    Color.parseColor("#55FFFFFF"), 24, 1f);
        }
        return makeRoundedBg(ctx, Color.parseColor("#2A1B22"), BORDER_SUBTLE, 24, 1f);
    }

    public static GradientDrawable makeModalBg(Context ctx) {
        return makeRoundedBg(ctx, BG_MODAL, BORDER_MODAL, 18, 1.5f);
    }

    public static GradientDrawable makeCardBg(Context ctx, boolean active) {
        return makeRoundedBg(
                ctx,
                active ? BG_CARD_ALT : BG_CARD,
                active ? BORDER_ACTIVE : BORDER_SUBTLE,
                14,
                1f);
    }

    public static GradientDrawable makeHudPillBg(Context ctx, boolean moveMode) {
        return makeHudPillBg(ctx, moveMode, PvpConfig.HUD_STYLE_GLASS);
    }

    public static GradientDrawable makeHudPillBg(Context ctx, boolean moveMode, int hudStyle) {
        if (moveMode) {
            return makeRoundedBg(ctx, BG_HUD_PILL, BORDER_MOVE_MODE, 10, 1.5f);
        }
        if (hudStyle == PvpConfig.HUD_STYLE_MINIMAL) {
            return makeRoundedBg(ctx, Color.TRANSPARENT, Color.TRANSPARENT, 8, 0f);
        }
        if (hudStyle == PvpConfig.HUD_STYLE_DARK_FLAT) {
            return makeRoundedBg(ctx, BG_HUD_PILL, Color.TRANSPARENT, 8, 0f);
        }
        return makeRoundedBg(ctx, BG_HUD_PILL, BORDER_HUD, 10, 1f);
    }

    public static GradientDrawable makeCircleButtonBg(Context ctx, boolean active, boolean moveMode) {
        return makeActionButtonBg(ctx, active, moveMode, PvpConfig.BTN_SHAPE_CIRCLE);
    }

    public static GradientDrawable makeActionButtonBg(Context ctx, boolean active, boolean moveMode, int shape) {
        GradientDrawable d = new GradientDrawable();
        if (shape == PvpConfig.BTN_SHAPE_SQUARE) {
            d.setShape(GradientDrawable.RECTANGLE);
            d.setCornerRadius(dp(ctx, 14));
        } else {
            d.setShape(GradientDrawable.OVAL);
        }
        d.setColor(active ? BG_TOUCH_BTN_ACTIVE : BG_TOUCH_BTN);
        int stroke = moveMode ? BORDER_MOVE_MODE : (active ? ACCENT_SOFT : BORDER_HUD);
        d.setStroke(Math.max(1, dp(ctx, active || moveMode ? 2f : 1.2f)), stroke);
        return d;
    }

    public static GradientDrawable makeWewBadgeBg(Context ctx, boolean moveMode) {
        return makeGradientBg(
                ctx,
                WEW_BADGE_START,
                WEW_BADGE_END,
                moveMode ? BORDER_MOVE_MODE : ACCENT_CYAN,
                18,
                1.5f);
    }
}
