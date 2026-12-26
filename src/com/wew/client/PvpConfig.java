package com.wew.client;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Color;

/**
 * Persistent PvP configuration and profile manager for WEW CLIENT (Stage 1 + Stage 2).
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

    // Stage 2: Time Changer presets
    public static final String[] TIME_PRESET_NAMES = new String[]{
            "День (12:00)", "Закат (18:30)", "Ночь (21:00)", "Полночь (00:00)"
    };
    public static final int[] TIME_PRESET_TICKS = new int[]{6000, 12500, 15000, 18000};

    // Stage 2: Hit Color presets
    public static final String[] HIT_COLOR_NAMES = new String[]{
            "Голубой", "Фиолетовый", "Белый", "Зелёный", "Жёлтый", "Красный"
    };
    public static final int[] HIT_COLORS = new int[]{
            Color.parseColor("#38BDF8"),
            Color.parseColor("#A855F7"),
            Color.parseColor("#FFFFFF"),
            Color.parseColor("#22C55E"),
            Color.parseColor("#FACC15"),
            Color.parseColor("#EF4444")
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

    // --- Stage 1 HUD Toggles ---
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

    // --- Stage 2 Combat HUD Toggles ---
    public boolean isHudTarget() { return prefs.getBoolean(k("hud_target"), true); }
    public void setHudTarget(boolean v) { prefs.edit().putBoolean(k("hud_target"), v).apply(); }

    public boolean isHudCombo() { return prefs.getBoolean(k("hud_combo"), true); }
    public void setHudCombo(boolean v) { prefs.edit().putBoolean(k("hud_combo"), v).apply(); }

    public boolean isHudReach() { return prefs.getBoolean(k("hud_reach"), true); }
    public void setHudReach(boolean v) { prefs.edit().putBoolean(k("hud_reach"), v).apply(); }

    // --- Crosshair & FOV ---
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

    // --- Stage 2 Native C++ PvP Visuals ---
    public boolean isNoHurtCam() { return prefs.getBoolean(k("vis_no_hurt_cam"), false); }
    public void setNoHurtCam(boolean v) { prefs.edit().putBoolean(k("vis_no_hurt_cam"), v).apply(); }

    public boolean isFullbright() { return prefs.getBoolean(k("vis_fullbright"), false); }
    public void setFullbright(boolean v) { prefs.edit().putBoolean(k("vis_fullbright"), v).apply(); }

    public boolean isLowFire() { return prefs.getBoolean(k("vis_low_fire"), false); }
    public void setLowFire(boolean v) { prefs.edit().putBoolean(k("vis_low_fire"), v).apply(); }

    public boolean isTimeChangerOn() { return prefs.getBoolean(k("vis_time_on"), false); }
    public void setTimeChangerOn(boolean v) { prefs.edit().putBoolean(k("vis_time_on"), v).apply(); }

    public int getTimePresetIndex() { return prefs.getInt(k("vis_time_idx"), 0); }
    public void setTimePresetIndex(int idx) {
        int safe = ((idx % TIME_PRESET_TICKS.length) + TIME_PRESET_TICKS.length) % TIME_PRESET_TICKS.length;
        prefs.edit().putInt(k("vis_time_idx"), safe).apply();
    }

    public int getTimeValue() {
        return TIME_PRESET_TICKS[getTimePresetIndex()];
    }

    public boolean isNoWeather() { return prefs.getBoolean(k("vis_no_weather"), false); }
    public void setNoWeather(boolean v) { prefs.edit().putBoolean(k("vis_no_weather"), v).apply(); }

    public boolean isCustomHitColorOn() { return prefs.getBoolean(k("vis_hit_color_on"), false); }
    public void setCustomHitColorOn(boolean v) { prefs.edit().putBoolean(k("vis_hit_color_on"), v).apply(); }

    public int getHitColorIndex() { return prefs.getInt(k("vis_hit_color_idx"), 0); }
    public void setHitColorIndex(int idx) {
        int safe = ((idx % HIT_COLORS.length) + HIT_COLORS.length) % HIT_COLORS.length;
        prefs.edit().putInt(k("vis_hit_color_idx"), safe).apply();
    }

    public int getHitColor() {
        return HIT_COLORS[getHitColorIndex()];
    }

    // --- Touch PvP Action Buttons & Chat Macros ---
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

    public boolean isMacrosEnabled() { return prefs.getBoolean(k("macros_on"), false); }
    public void setMacrosEnabled(boolean v) { prefs.edit().putBoolean(k("macros_on"), v).apply(); }

    public String getMacroText(int idx) {
        if (idx == 0) return prefs.getString(k("macro_0"), "/hub");
        if (idx == 1) return prefs.getString(k("macro_1"), "/spawn");
        return prefs.getString(k("macro_2"), "gg");
    }

    public void setMacroText(int idx, String val) {
        String clean = (val != null && !val.trim().isEmpty()) ? val.trim() : "gg";
        prefs.edit().putString(k("macro_" + idx), clean).apply();
    }

    public int getTouchButtonSizeDp() { return prefs.getInt(k("touch_btn_size"), 52); }
    public void setTouchButtonSizeDp(int v) { prefs.edit().putInt(k("touch_btn_size"), v).apply(); }

    public int getTouchButtonOpacityPct() { return prefs.getInt(k("touch_btn_alpha"), 78); }
    public void setTouchButtonOpacityPct(int v) { prefs.edit().putInt(k("touch_btn_alpha"), v).apply(); }

    // --- Stage 3: Global Theme, Built-in MCPE UI Redesign & Camera Anti-Jump ---
    public static final String[] THEME_NAMES = new String[]{
            "Dark Crimson", "Cyber Cyan", "Obsidian Violet"
    };

    public int getThemeIndex() {
        int idx = prefs.getInt("_wew_theme_idx", 0);
        return (idx >= 0 && idx < THEME_NAMES.length) ? idx : 0;
    }

    public void setThemeIndex(int idx) {
        int safe = ((idx % THEME_NAMES.length) + THEME_NAMES.length) % THEME_NAMES.length;
        prefs.edit().putInt("_wew_theme_idx", safe).apply();
    }

    public boolean isWewMcpeUiEnabled() {
        return prefs.getBoolean("_wew_mcpe_ui_on", true);
    }

    public void setWewMcpeUiEnabled(boolean v) {
        prefs.edit().putBoolean("_wew_mcpe_ui_on", v).apply();
    }

    public boolean isCameraAntiJumpEnabled() {
        return prefs.getBoolean("_wew_cam_antijump", true);
    }

    public void setCameraAntiJumpEnabled(boolean v) {
        prefs.edit().putBoolean("_wew_cam_antijump", v).apply();
    }

    // --- Stage 4: HUD Style, Font Size, Opacity & Button Shape ---
    public static final int HUD_STYLE_GLASS = 0;
    public static final int HUD_STYLE_MINIMAL = 1;
    public static final int HUD_STYLE_DARK_FLAT = 2;
    public static final String[] HUD_STYLE_NAMES = new String[]{
            "Стекло + рамка", "Минимализм", "Тёмный"
    };

    public int getHudStyle() {
        int s = prefs.getInt(k("hud_style"), HUD_STYLE_GLASS);
        return (s >= 0 && s < HUD_STYLE_NAMES.length) ? s : HUD_STYLE_GLASS;
    }

    public void setHudStyle(int v) {
        int safe = ((v % HUD_STYLE_NAMES.length) + HUD_STYLE_NAMES.length) % HUD_STYLE_NAMES.length;
        prefs.edit().putInt(k("hud_style"), safe).apply();
    }

    public int getHudTextSizeSp() {
        return Math.max(9, Math.min(16, prefs.getInt(k("hud_font_sp"), 11)));
    }

    public void setHudTextSizeSp(int sp) {
        prefs.edit().putInt(k("hud_font_sp"), Math.max(9, Math.min(16, sp))).apply();
    }

    public int getHudOpacityPct() {
        return Math.max(30, Math.min(100, prefs.getInt(k("hud_alpha_pct"), 92)));
    }

    public void setHudOpacityPct(int pct) {
        prefs.edit().putInt(k("hud_alpha_pct"), Math.max(30, Math.min(100, pct))).apply();
    }

    public static final int BTN_SHAPE_CIRCLE = 0;
    public static final int BTN_SHAPE_SQUARE = 1;
    public static final String[] BTN_SHAPE_NAMES = new String[]{
            "Круг", "Квадрат"
    };

    public int getTouchButtonShape() {
        int s = prefs.getInt(k("touch_btn_shape"), BTN_SHAPE_CIRCLE);
        return (s >= 0 && s < BTN_SHAPE_NAMES.length) ? s : BTN_SHAPE_CIRCLE;
    }

    public void setTouchButtonShape(int shape) {
        int safe = ((shape % BTN_SHAPE_NAMES.length) + BTN_SHAPE_NAMES.length) % BTN_SHAPE_NAMES.length;
        prefs.edit().putInt(k("touch_btn_shape"), safe).apply();
    }

    // --- Normalized Widget Positions (0.0 .. 1.0) ---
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
                "target", "combo", "reach",
                "btn_wew", "btn_f5", "btn_zoom", "btn_sprint",
                "btn_m1", "btn_m2", "btn_m3"
        };
        SharedPreferences.Editor ed = prefs.edit();
        for (String id : ids) {
            ed.remove(k("pos_x_" + id));
            ed.remove(k("pos_y_" + id));
        }
        ed.apply();
    }

    /**
     * Exports the active PvP profile (all toggles, sliders, macros, HUD positions & global theme)
     * as a formatted JSON string for sharing in Telegram or backing up.
     */
    public String exportActiveProfileJson() throws Exception {
        String profile = getActiveProfile();
        String prefix = profile + "_";
        org.json.JSONObject root = new org.json.JSONObject();
        root.put("format", "wew_client_profile_v1");
        root.put("profile", profile);
        root.put("theme_idx", getThemeIndex());
        root.put("wew_mcpe_ui", isWewMcpeUiEnabled());
        root.put("cam_antijump", isCameraAntiJumpEnabled());

        org.json.JSONObject settings = new org.json.JSONObject();
        java.util.Map<String, ?> all = prefs.getAll();
        for (java.util.Map.Entry<String, ?> entry : all.entrySet()) {
            String key = entry.getKey();
            if (key != null && key.startsWith(prefix)) {
                String shortKey = key.substring(prefix.length());
                Object val = entry.getValue();
                if (val instanceof Float) {
                    settings.put(shortKey, ((Float) val).doubleValue());
                } else if (val instanceof Integer || val instanceof Boolean || val instanceof String) {
                    settings.put(shortKey, val);
                }
            }
        }
        root.put("settings", settings);
        return root.toString(2);
    }

    /**
     * Imports a previously exported JSON profile into the currently active profile slot.
     */
    public int importActiveProfileJson(String jsonStr) throws Exception {
        org.json.JSONObject root = new org.json.JSONObject(jsonStr);
        if (!"wew_client_profile_v1".equals(root.optString("format", ""))) {
            throw new IllegalArgumentException("Неверный формат файла профиля WEW CLIENT");
        }
        String profile = getActiveProfile();
        String prefix = profile + "_";
        SharedPreferences.Editor ed = prefs.edit();

        if (root.has("theme_idx")) {
            int ti = root.optInt("theme_idx", 0);
            ed.putInt("_wew_theme_idx", ((ti % THEME_NAMES.length) + THEME_NAMES.length) % THEME_NAMES.length);
        }
        if (root.has("wew_mcpe_ui")) {
            ed.putBoolean("_wew_mcpe_ui_on", root.optBoolean("wew_mcpe_ui", true));
        }
        if (root.has("cam_antijump")) {
            ed.putBoolean("_wew_cam_antijump", root.optBoolean("cam_antijump", true));
        }

        org.json.JSONObject settings = root.optJSONObject("settings");
        int count = 0;
        if (settings != null) {
            java.util.Iterator<String> keys = settings.keys();
            while (keys.hasNext()) {
                String shortKey = keys.next();
                Object val = settings.get(shortKey);
                String fullKey = prefix + shortKey;
                if (val instanceof Boolean) {
                    ed.putBoolean(fullKey, (Boolean) val);
                    count++;
                } else if (val instanceof Integer) {
                    if (shortKey.startsWith("pos_x_") || shortKey.startsWith("pos_y_")) {
                        ed.putFloat(fullKey, ((Integer) val).floatValue());
                    } else {
                        ed.putInt(fullKey, (Integer) val);
                    }
                    count++;
                } else if (val instanceof Number) {
                    ed.putFloat(fullKey, ((Number) val).floatValue());
                    count++;
                } else if (val instanceof String) {
                    ed.putString(fullKey, (String) val);
                    count++;
                }
            }
        }
        ed.apply();
        return count;
    }
}
