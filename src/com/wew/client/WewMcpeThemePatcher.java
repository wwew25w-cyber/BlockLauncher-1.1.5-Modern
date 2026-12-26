package com.wew.client;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;

import net.zhuoweizhang.mcpelauncher.McpeApkManager;
import net.zhuoweizhang.mcpelauncher.host.HostLogManager;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.util.Enumeration;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * Runtime UI Auto-Themer for Minecraft PE 1.1.5 (WEW Crimson UI 2.0).
 * Reads real UI spritesheets & 9-slice textures directly out of the user's imported base.apk
 * (textures/gui/newgui/**, textures/gui/gui.png, textures/gui/touchgui*.png, textures/ui/**)
 * and re-skins neutral gray surfaces, borders, hotbar, D-pad, toggles, sliders & loading bars
 * into the active WEW CLIENT theme (Dark Crimson / Cyber Cyan / Obsidian Violet) while preserving
 * 100% of original UV coordinates, icons, transparency, and 9-slice margins.
 */
public final class WewMcpeThemePatcher {

    private static final String CACHE_VERSION = "v4";

    private static final String[] INCLUDE_KEYWORDS = new String[]{
            "button", "banner", "dialog", "bg", "background", "panel", "tab",
            "bar", "slot", "cell", "toggle", "slider", "progress", "hotbar",
            "frame", "border", "window", "container", "header", "footer",
            "pocket", "scroll", "edit_box", "textbox", "dropdown", "box",
            "bevel", "grey", "gray", "white", "black", "dark", "light",
            "gui.png", "gui2.png", "touchgui", "spritesheet", "indent",
            "outdent", "focus", "highlight", "divider", "card", "toast"
    };

    private static final String[] EXCLUDE_KEYWORDS = new String[]{
            "title", "panorama", "icon", "hanger", "glyph", "arrow", "chevron",
            "check", "cross", "close", "plus", "minus", "search", "trash",
            "gear", "star", "heart", "food", "hunger", "armor", "xbox",
            "realms", "store_", "coin", "minecoin", "badge", "emoji", "flag",
            "lock", "key", "speaker", "mic", "camera", "book", "compass",
            "clock", "map", "sword", "pickaxe", "shovel", "axe", "hoe",
            "promo", "mashup", "skin", "steve", "alex", "feed", "bell",
            "profile", "achievement", "potion", "effect", "cursor", "gamepad",
            "mouse", "keyboard", "controller", "warning", "error", "info",
            "world_screenshot", "screenshot", "mojang", "logo"
    };

    private static final class Palette {
        final int fillDarkR, fillDarkG, fillDarkB;
        final int fillMidR, fillMidG, fillMidB;
        final int fillHoverR, fillHoverG, fillHoverB;
        final int borderR, borderG, borderB;
        final int accentR, accentG, accentB;
        final int softR, softG, softB;

        Palette(int fillDark, int fillMid, int fillHover, int border, int accent, int soft) {
            this.fillDarkR = Color.red(fillDark);
            this.fillDarkG = Color.green(fillDark);
            this.fillDarkB = Color.blue(fillDark);
            this.fillMidR = Color.red(fillMid);
            this.fillMidG = Color.green(fillMid);
            this.fillMidB = Color.blue(fillMid);
            this.fillHoverR = Color.red(fillHover);
            this.fillHoverG = Color.green(fillHover);
            this.fillHoverB = Color.blue(fillHover);
            this.borderR = Color.red(border);
            this.borderG = Color.green(border);
            this.borderB = Color.blue(border);
            this.accentR = Color.red(accent);
            this.accentG = Color.green(accent);
            this.accentB = Color.blue(accent);
            this.softR = Color.red(soft);
            this.softG = Color.green(soft);
            this.softB = Color.blue(soft);
        }
    }

    private WewMcpeThemePatcher() {}

    private static Palette paletteForTheme(int themeIdx) {
        if (themeIdx == PvpTheme.THEME_CYBER_CYAN) {
            return new Palette(
                    Color.parseColor("#0C121D"),
                    Color.parseColor("#141E30"),
                    Color.parseColor("#1D3354"),
                    Color.parseColor("#0284C7"),
                    Color.parseColor("#38BDF8"),
                    Color.parseColor("#7DD3FC")
            );
        } else if (themeIdx == PvpTheme.THEME_OBSIDIAN_VIOLET) {
            return new Palette(
                    Color.parseColor("#0E091A"),
                    Color.parseColor("#19122B"),
                    Color.parseColor("#2E1D52"),
                    Color.parseColor("#7C3AED"),
                    Color.parseColor("#C084FC"),
                    Color.parseColor("#E9D5FF")
            );
        }
        // Default: Dark Crimson Esports
        return new Palette(
                Color.parseColor("#10080D"),
                Color.parseColor("#1C0E16"),
                Color.parseColor("#38111F"),
                Color.parseColor("#9F1239"),
                Color.parseColor("#E11D48"),
                Color.parseColor("#FB7185")
        );
    }

    public static File getCacheDir(Context ctx, int themeIdx) {
        return new File(new File(ctx.getFilesDir(), "wew_ui_cache"),
                "theme_" + themeIdx + "_" + CACHE_VERSION);
    }

    /**
     * Ensures the themed MCPE 1.1.5 UI cache is generated for the selected theme.
     * Safe to call on a background thread; returns the ready cache directory path or "".
     */
    public static String ensureCacheReady(Context ctx, int themeIdx) {
        try {
            File apk = McpeApkManager.getImportedApkFile(ctx);
            if (apk == null || !apk.exists()) return "";

            File cacheDir = getCacheDir(ctx, themeIdx);
            File marker = new File(cacheDir, ".ready_" + apk.length());
            if (marker.exists()) {
                return cacheDir.getAbsolutePath();
            }

            long t0 = System.currentTimeMillis();
            if (!cacheDir.exists()) cacheDir.mkdirs();

            Palette pal = paletteForTheme(themeIdx);
            int themedCount = 0;
            StringBuilder sampleNames = new StringBuilder();

            ZipFile zf = new ZipFile(apk);
            try {
                Enumeration<? extends ZipEntry> entries = zf.entries();
                while (entries.hasMoreElements()) {
                    ZipEntry ze = entries.nextElement();
                    if (ze.isDirectory()) continue;
                    String fullName = ze.getName();
                    if (!fullName.startsWith("assets/")) continue;
                    String rel = fullName.substring(7); // e.g. resource_packs/vanilla/textures/gui/...
                    String lower = rel.toLowerCase(Locale.US);
                    if (!lower.endsWith(".png")) continue;

                    boolean inGuiDir = lower.contains("/textures/gui/") || lower.startsWith("textures/gui/");
                    boolean inUiDir = lower.contains("/textures/ui/") || lower.startsWith("textures/ui/");
                    if (!inGuiDir && !inUiDir) continue;

                    if (!shouldThemeFile(lower)) continue;

                    InputStream is = zf.getInputStream(ze);
                    Bitmap src;
                    try {
                        BitmapFactory.Options opts = new BitmapFactory.Options();
                        opts.inPreferredConfig = Bitmap.Config.ARGB_8888;
                        opts.inMutable = true;
                        opts.inPremultiplied = false;
                        src = BitmapFactory.decodeStream(is, null, opts);
                    } finally {
                        try { is.close(); } catch (Throwable ignored) {}
                    }
                    if (src == null) continue;

                    int w = src.getWidth();
                    int h = src.getHeight();
                    if (w <= 0 || h <= 0 || w * h > 512 * 512) {
                        src.recycle();
                        continue;
                    }

                    int[] pixels = new int[w * h];
                    src.getPixels(pixels, 0, w, 0, 0, w, h);

                    boolean isTouchSheet = lower.endsWith("/gui.png") || lower.endsWith("/gui2.png")
                            || lower.contains("touchgui") || lower.endsWith("/spritesheet.png");
                    boolean isHoverOrPressed = lower.contains("hover") || lower.contains("press")
                            || lower.contains("focus") || lower.contains("selected")
                            || lower.contains("front") || lower.contains("toggle_on")
                            || lower.contains("toggleon") || lower.contains("progress_bar_full");

                    if (isTouchSheet) {
                        recolorHudSheet(pixels, w, h, pal);
                    } else {
                        recolorPanelOrButton(pixels, w, h, pal, isHoverOrPressed);
                    }

                    Bitmap outBmp = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
                    outBmp.setPixels(pixels, 0, w, 0, 0, w, h);
                    src.recycle();

                    File outFile = new File(cacheDir, rel);
                    File parent = outFile.getParentFile();
                    if (parent != null && !parent.exists()) parent.mkdirs();
                    try (FileOutputStream fos = new FileOutputStream(outFile)) {
                        outBmp.compress(Bitmap.CompressFormat.PNG, 100, fos);
                    }
                    outBmp.recycle();

                    themedCount++;
                    if (themedCount <= 12) {
                        if (sampleNames.length() > 0) sampleNames.append(", ");
                        sampleNames.append(rel.substring(rel.lastIndexOf('/') + 1));
                    }
                }
            } finally {
                try { zf.close(); } catch (Throwable ignored) {}
            }

            try (FileOutputStream mf = new FileOutputStream(marker)) {
                mf.write(("ok:" + themedCount).getBytes("UTF-8"));
            }

            long dt = System.currentTimeMillis() - t0;
            HostLogManager.appendJavaLog(ctx, "[WEW-UI-CACHE] Auto-themed " + themedCount
                    + " MCPE 1.1.5 UI textures in " + dt + "ms (theme="
                    + PvpConfig.THEME_NAMES[themeIdx] + "): " + sampleNames);
            return cacheDir.getAbsolutePath();
        } catch (Throwable t) {
            HostLogManager.appendJavaLog(ctx, "[WEW-UI-CACHE] Warning: " + t);
            return "";
        }
    }

    private static boolean shouldThemeFile(String lowerPath) {
        String fname = lowerPath.substring(lowerPath.lastIndexOf('/') + 1);
        for (String ex : EXCLUDE_KEYWORDS) {
            if (fname.contains(ex) || lowerPath.contains("/" + ex)) {
                return false;
            }
        }
        // Always theme files inside textures/gui/newgui/buttons/
        if (lowerPath.contains("/newgui/buttons/") || lowerPath.contains("/newgui/")) {
            for (String inc : INCLUDE_KEYWORDS) {
                if (lowerPath.contains(inc)) return true;
            }
            // Catch generic 1.1.5 button/panel names like base.png, hover.png, basePress.png, locked.png
            if (fname.startsWith("base") || fname.startsWith("hover") || fname.startsWith("locked")
                    || fname.startsWith("default") || fname.startsWith("pressed")) {
                return true;
            }
            return false;
        }
        for (String inc : INCLUDE_KEYWORDS) {
            if (fname.contains(inc)) return true;
        }
        return false;
    }

    private static void recolorPanelOrButton(int[] px, int w, int h, Palette p, boolean activeState) {
        int borderMargin = (w >= 24 && h >= 24) ? 2 : 1;
        for (int y = 0; y < h; y++) {
            boolean nearY = (y < borderMargin || y >= h - borderMargin);
            for (int x = 0; x < w; x++) {
                int idx = y * w + x;
                int c = px[idx];
                int a = (c >>> 24) & 0xFF;
                if (a < 10) continue;

                int r = (c >>> 16) & 0xFF;
                int g = (c >>> 8) & 0xFF;
                int b = c & 0xFF;

                int max = Math.max(r, Math.max(g, b));
                int min = Math.min(r, Math.min(g, b));
                int sat = max - min;
                int luma = (r * 30 + g * 59 + b * 11) / 100;
                boolean onEdge = nearY || x < borderMargin || x >= w - borderMargin;

                // 1. Mojang green hover / active / progress accent -> WEW theme glowing accent
                if (g > r + 14 && g > b + 14) {
                    float f = Math.max(0.35f, Math.min(1.15f, luma / 155f));
                    int nr = clamp(Math.round((activeState ? p.accentR : p.borderR) * f));
                    int ng = clamp(Math.round((activeState ? p.accentG : p.borderG) * f));
                    int nb = clamp(Math.round((activeState ? p.accentB : p.borderB) * f));
                    px[idx] = (a << 24) | (nr << 16) | (ng << 8) | nb;
                    continue;
                }

                // 2. Neutral gray UI surface / bevel / border
                if (sat <= 24) {
                    int nr, ng, nb;
                    if (onEdge && (luma < 75 || luma > 215)) {
                        // Crisp outer rim / bevel -> theme border or glowing accent on hover
                        nr = activeState ? p.accentR : p.borderR;
                        ng = activeState ? p.accentG : p.borderG;
                        nb = activeState ? p.accentB : p.borderB;
                    } else if (luma < 52) {
                        // Dark outline pixel -> deep crimson-tinted outline
                        nr = activeState ? p.borderR : (p.borderR * 2) / 3;
                        ng = activeState ? p.borderG : (p.borderG * 2) / 3;
                        nb = activeState ? p.borderB : (p.borderB * 2) / 3;
                    } else if (luma < 138) {
                        // Recessed slot / shadow bevel -> deep obsidian
                        nr = p.fillDarkR;
                        ng = p.fillDarkG;
                        nb = p.fillDarkB;
                    } else if (luma > 228) {
                        // Inner bright top/left highlight bevel -> subtle accent sheen
                        nr = activeState ? p.softR : p.borderR;
                        ng = activeState ? p.softG : p.borderG;
                        nb = activeState ? p.softB : p.borderB;
                    } else {
                        // Main button / panel body -> rich dark obsidian (or tinted crimson on hover)
                        nr = activeState ? p.fillHoverR : p.fillMidR;
                        ng = activeState ? p.fillHoverG : p.fillMidG;
                        nb = activeState ? p.fillHoverB : p.fillMidB;
                    }
                    px[idx] = (a << 24) | (nr << 16) | (ng << 8) | nb;
                }
            }
        }
    }

    private static void recolorHudSheet(int[] px, int w, int h, Palette p) {
        // Recolors gray hotbar, selected slot frame, and touch D-pad/jump/sneak controls
        // inside MCPE 1.1.5 gui.png / touchgui.png while preserving all UVs & colored sprites.
        for (int i = 0; i < px.length; i++) {
            int c = px[i];
            int a = (c >>> 24) & 0xFF;
            if (a < 12) continue;
            int r = (c >>> 16) & 0xFF;
            int g = (c >>> 8) & 0xFF;
            int b = c & 0xFF;

            int max = Math.max(r, Math.max(g, b));
            int min = Math.min(r, Math.min(g, b));
            int sat = max - min;
            if (sat > 22) continue; // keep any colored sprites untouched

            int luma = (r * 30 + g * 59 + b * 11) / 100;
            int nr, ng, nb, na = a;
            if (luma >= 195) {
                // Selected hotbar highlight / bright D-pad rim -> crisp glowing accent
                nr = p.accentR;
                ng = p.accentG;
                nb = p.accentB;
            } else if (luma >= 120) {
                // Medium gray D-pad / hotbar border -> theme crimson border
                nr = p.borderR;
                ng = p.borderG;
                nb = p.borderB;
                na = Math.min(235, a);
            } else {
                // Dark gray interior of hotbar slots / touch buttons -> sleek translucent obsidian
                nr = p.fillDarkR;
                ng = p.fillDarkG;
                nb = p.fillDarkB;
                na = Math.min(200, (a * 88) / 100);
            }
            px[i] = (na << 24) | (nr << 16) | (ng << 8) | nb;
        }
    }

    private static int clamp(int v) {
        return Math.max(0, Math.min(255, v));
    }
}
