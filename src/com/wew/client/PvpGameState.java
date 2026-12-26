package com.wew.client;

import net.zhuoweizhang.mcpelauncher.ScriptManager;

/**
 * Thread-safe bridge between MCPE 1.1.5's 20 TPS native game tick thread and WEW CLIENT's UI overlay.
 * All native ScriptManager reads/writes happen safely on the MCPE tick thread.
 */
public final class PvpGameState {

    public static volatile boolean inWorld = false;
    public static volatile float playerX = 0f;
    public static volatile float playerY = 0f;
    public static volatile float playerZ = 0f;
    public static volatile float playerYaw = 0f;

    // 0=Helmet, 1=Chestplate, 2=Leggings, 3=Boots
    public static final int[] armorIds = new int[4];
    public static final int[] armorDamages = new int[4];

    private static volatile boolean fovDirty = false;
    private static volatile boolean fovOverride = false;
    private static volatile float fovValue = 0f;

    private static int tickCounter = 0;

    private PvpGameState() {}

    public static void requestFov(float fov, boolean override) {
        fovValue = fov;
        fovOverride = override;
        fovDirty = true;
    }

    /**
     * Invoked from ScriptManager.tickCallback() on the MCPE game thread (20 TPS).
     */
    public static void onGameTick() {
        try {
            if (fovDirty) {
                fovDirty = false;
                ScriptManager.nativeSetFov(fovValue, fovOverride);
            }
            // Refresh HUD snapshot at 10 Hz (every 2 ticks) to keep overhead near zero
            if ((tickCounter++ & 1) != 0) {
                return;
            }
            long ent = ScriptManager.nativeGetPlayerEnt();
            if (ent == 0L) {
                inWorld = false;
                return;
            }
            playerX = ScriptManager.nativeGetPlayerLoc(0);
            playerY = ScriptManager.nativeGetPlayerLoc(1);
            playerZ = ScriptManager.nativeGetPlayerLoc(2);
            playerYaw = ScriptManager.nativeGetYaw(ent);
            for (int slot = 0; slot < 4; slot++) {
                armorIds[slot] = ScriptManager.nativeMobGetArmor(ent, slot, 0);
                armorDamages[slot] = ScriptManager.nativeMobGetArmor(ent, slot, 1);
            }
            inWorld = true;
        } catch (Throwable ignored) {
        }
    }

    public static void onLeaveGame() {
        inWorld = false;
        for (int i = 0; i < 4; i++) {
            armorIds[i] = 0;
            armorDamages[i] = 0;
        }
        try {
            if (fovOverride) {
                fovOverride = false;
                fovDirty = false;
                ScriptManager.nativeSetFov(0f, false);
            }
        } catch (Throwable ignored) {
        }
    }

    public static String yawToCardinal(float yaw) {
        float norm = yaw % 360f;
        if (norm < 0f) norm += 360f;
        if (norm >= 337.5f || norm < 22.5f) return "S";
        if (norm < 67.5f) return "SW";
        if (norm < 112.5f) return "W";
        if (norm < 157.5f) return "NW";
        if (norm < 202.5f) return "N";
        if (norm < 247.5f) return "NE";
        if (norm < 292.5f) return "E";
        return "SE";
    }

    /**
     * Standard MCPE 1.1.5 armor max durability lookup by item ID (298..317).
     */
    public static int getArmorMaxDurability(int itemId) {
        switch (itemId) {
            case 298: return 55;   // Leather Helmet
            case 299: return 80;   // Leather Tunic
            case 300: return 75;   // Leather Pants
            case 301: return 65;   // Leather Boots
            case 302: return 165;  // Chain Helmet
            case 303: return 240;  // Chain Chestplate
            case 304: return 225;  // Chain Leggings
            case 305: return 195;  // Chain Boots
            case 306: return 165;  // Iron Helmet
            case 307: return 240;  // Iron Chestplate
            case 308: return 225;  // Iron Leggings
            case 309: return 195;  // Iron Boots
            case 310: return 363;  // Diamond Helmet
            case 311: return 528;  // Diamond Chestplate
            case 312: return 495;  // Diamond Leggings
            case 313: return 429;  // Diamond Boots
            case 314: return 77;   // Gold Helmet
            case 315: return 112;  // Gold Chestplate
            case 316: return 105;  // Gold Leggings
            case 317: return 91;   // Gold Boots
            default: return 0;
        }
    }
}
