package com.wew.client;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Color;

/**
 * Persistent PvP configuration and profile manager for WEW CLIENT.
 */
public final class PvpConfig {

    private static final String PREFS_NAME = "wew_client_pvp_prefs";
    private static final String KEY_ACTIVE_PROFILE = "_active_profile";

    public static final String[] PROFILES = new String[]{"Duels", "SkyWars", "BedWars", "Default"};

    // Crosshair styles
    public static final int CROSSHAIR_CROSS = 0;
    public static final int CROSSHAIR_DOT = 1;
    public static final int CROSSHAIR_CIRCLE = 2;
    public static final int CROSSHAIR_TCROSS = 3;

    public static final String[] CROSSHAIR_STYLE_NAMES = new String[]{
            "Крестик", "Точка", "Круг", "T-Прицел"
    };

    public static final int[] CROSSHAIR_COLORS = new int[]{
            Color.parseColor("#38BDF8"), // Cyan
            Color.parseColor("#FFFFFF"), // White
            Color.parseColor("#22C55E"), // Green
            Color.parseColor("#EF4444"), // Red
            Color.parseColor("#FACC15"), // Yellow
            Color.parseColor("#C084FC")  // Purple
    };

    private final SharedPreferences prefs;

    public PvpConfig(Context ctx) {
        this.prefs = ctx.getApplicationContext().getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE);
    }

    public String getActiveProfile() {
        return prefs.getString(KEY_ACTIVE_PROFILE, "Duels");
    }

    public void setActiveProfile(String profile) {
        prefs.edit().putString(KEY_ACTIVE_PROFILE, profile).apply();
    }

    private String k(String name) {
        return getActiveProfile() + "_" + name;
    }

    // --- HUD Module Toggles ---
    public boolean isHudFps() { return prefs.getBoolean(k("hud_fps"), true); }
    public void setHudFps(boolean v) { prefs.edit().putBoolean(k("hud_fps"), v).apply(); }

    public boolean isHudCps() { return prefs.getBoolean(k("hud_cps"), true); }
    public void setHudCps(boolean v) { prefs.edit().putBoolean(k("hud_cps"), v).apply(); }

    public boolean isHudPeakCps() { return prefs.getBoolean(k("hud_peak_cps"), true); }
    public void setHudPeakCps(boolean v) { prefs.edit().putBoolean(k("hud_peak_cps"), v).apply(); }

    public boolean isHudCoords() { return prefs.getBoolean(k("hud_coords"), true); }
    public void setHudCoords(boolean v) { prefs.edit().putBoolean(k("hud_coords"), v).apply(); }

    public boolean isHudArmor() { return prefs.getBoolean(k("hud_armor"), true); }
    public void setHudArmor(boolean v) { prefs.edit().putBoolean(k("hud_armor"), v).apply(); }

    public boolean isHudClockBattery() { return prefs.getBoolean(k("hud_clock"), true); }
    public void setHudClockBattery(boolean v) { prefs.edit().putBoolean(k("hud_clock"), v).apply(); }

    // --- Visuals / Crosshair / FOV ---
    public boolean isCrosshairEnabled() { return prefs.getBoolean(k("crosshair_on"), false); }
    public void setCrosshairEnabled(boolean v) { prefs.edit().putBoolean(k("crosshair_on"), v).apply(); }

    public int getCrosshairStyle() { return prefs.getInt(k("crosshair_style"), CROSSHAIR_CROSS); }
    public void setCrosshairStyle(int v) { prefs.edit().putInt(k("crosshair_style"), v).apply(); }

    public int getCrosshairSizeDp() { return prefs.getInt(k("crosshair_size"), 18); }
    public void setCrosshairSizeDp(int v) { prefs.edit().putInt(k("crosshair_size"), v).apply(); }

    public int getCrosshairColorIndex() { return prefs.getInt(k("crosshair_color_idx"), 0); }
    public void setCrosshairColorIndex(int idx) {
        int safe = ((idx % CROSSHAIR_COLORS.length) + CROSSHAIR_COLORS.length) % CROSSHAIR_COLORS.length;
        prefs.edit().putInt(k("crosshair_color_idx"), safe).apply();
    }

    public int getCrosshairColor() {
        return CROSSHAIR_COLORS[getCrosshairColorIndex()];
    }

    public boolean isCustomFovEnabled() { return prefs.getBoolean(k("fov_on"), false); }
    public void setCustomFovEnabled(boolean v) { prefs.edit().putBoolean(k("fov_on"), v).apply(); }

    public int getCustomFov() { return prefs.getInt(k("fov_val"), 85); }
    public void setCustomFov(int v) { prefs.edit().putInt(k("fov_val"), v).apply(); }

    // --- Touch PvP Action Buttons ---
    public boolean isF5ButtonEnabled() { return prefs.getBoolean(k("btn_f5"), true); }
    public void setF5ButtonEnabled(boolean v) { prefs.edit().putBoolean(k("btn_f5"), v).apply(); }

    public boolean isZoomButtonEnabled() { return prefs.getBoolean(k("btn_zoom"), true); }
    public void setZoomButtonEnabled(boolean v) { prefs.edit().putBoolean(k("btn_zoom"), v).apply(); }

    public boolean isZoomHoldMode() { return prefs.getBoolean(k("zoom_hold"), true); }
    public void setZoomHoldMode(boolean v) { prefs.edit().putBoolean(k("zoom_hold"), v).apply(); }

    public int getZoomFov() { return prefs.getInt(k("zoom_fov"), 28); }
    public void setZoomFov(int v) { prefs.edit().putInt(k("zoom_fov"), v).apply(); }

    public boolean isSprintButtonEnabled() { return prefs.getBoolean(k("btn_sprint"), true); }
    public void setSprintButtonEnabled(boolean v) { prefs.edit().putBoolean(k("btn_sprint"), v).apply(); }

    public int getTouchButtonSizeDp() { return prefs.getInt(k("touch_btn_size"), 52); }
    public void setTouchButtonSizeDp(int v) { prefs.edit().putInt(k("touch_btn_size"), v).apply(); }

    public int getTouchButtonOpacityPct() { return prefs.getInt(k("touch_btn_alpha"), 78); }
    public void setTouchButtonOpacityPct(int v) { prefs.edit().putInt(k("touch_btn_alpha"), v).apply(); }

    // --- Normalized Widget Positions (0.0 .. 1.0 of screen width/height) ---
    public float getPosX(String widgetId, float defX) {
        return prefs.getFloat(k("pos_x_" + widgetId), defX);
    }

    public float getPosY(String widgetId, float defY) {
        return prefs.getFloat(k("pos_y_" + widgetId), defY);
    }

    public void setPos(String widgetId, float xFrac, float yFrac) {
        prefs.edit()
                .putFloat(k("pos_x_" + widgetId), Math.max(0f, Math.min(0.95f, xFrac)))
                .putFloat(k("pos_y_" + widgetId), Math.max(0f, Math.min(0.92f, yFrac)))
                .apply();
    }

    public void resetPositions() {
        String[] ids = new String[]{
                "fps", "cps", "coords", "armor", "clock",
                "btn_wew", "btn_f5", "btn_zoom", "btn_sprint"
        };
        SharedPreferences.Editor ed = prefs.edit();
        for (String id : ids) {
            ed.remove(k("pos_x_" + id));
            ed.remove(k("pos_y_" + id));
        }
        ed.apply();
    }
}
