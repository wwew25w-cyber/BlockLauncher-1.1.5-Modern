package com.wew.client;

import android.os.SystemClock;

import net.zhuoweizhang.mcpelauncher.ScriptManager;

/**
 * Thread-safe bridge between MCPE 1.1.5's 20 TPS native game tick thread and WEW CLIENT's UI overlay.
 * Handles Stage 1 (Coords, Armor, Zoom/FOV) and Stage 2 (Target HUD, Combo, Reach, C++ PvP Visuals).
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

    // Stage 2: Combat telemetry (Target HUD, Combo Counter, Reach Display)
    public static volatile long targetEntId = 0L;
    public static volatile String targetName = "";
    public static volatile int targetHp = 0;
    public static volatile int targetMaxHp = 20;
    public static volatile float targetDist = 0f;
    public static volatile long lastTargetUpdateMs = 0L;

    public static volatile int comboCount = 0;
    public static volatile long lastComboHitMs = 0L;
    public static volatile float lastReachBlocks = 0f;
    public static volatile long lastReachTimeMs = 0L;

    // Pending FOV override
    private static volatile boolean fovDirty = false;
    private static volatile boolean fovOverride = false;
    private static volatile float fovValue = 0f;

    // Pending Stage 2 C++ visuals sync
    private static volatile boolean visualsDirty = true;
    private static volatile boolean visNoHurtCam = false;
    private static volatile boolean visFullbright = false;
    private static volatile boolean visLowFire = false;
    private static volatile boolean visTimeOn = false;
    private static volatile int visCustomTime = 6000;
    private static volatile boolean visNoWeather = false;
    private static volatile boolean visHitColorOn = false;
    private static volatile int visHitColorArgb = 0xFF38BDF8;

    private static int tickCounter = 0;

    private PvpGameState() {}

    public static void requestFov(float fov, boolean override) {
        fovValue = fov;
        fovOverride = override;
        fovDirty = true;
    }

    public static void syncVisualsFromConfig(PvpConfig cfg) {
        if (cfg == null) return;
        visNoHurtCam = cfg.isNoHurtCam();
        visFullbright = cfg.isFullbright();
        visLowFire = cfg.isLowFire();
        visTimeOn = cfg.isTimeChangerOn();
        visCustomTime = cfg.getTimeValue();
        visNoWeather = cfg.isNoWeather();
        visHitColorOn = cfg.isCustomHitColorOn();
        visHitColorArgb = cfg.getHitColor();
        visualsDirty = true;
    }

    /**
     * Invoked from ScriptManager.attackCallback() on the MCPE game thread.
     */
    public static void onAttack(long attacker, long victim) {
        try {
            long me = ScriptManager.nativeGetPlayerEnt();
            if (me == 0L || victim == 0L || victim == me) return;
            if (attacker != me) return;
            recordLocalHitOn(me, victim);
        } catch (Throwable ignored) {
        }
    }

    /**
     * Invoked from ScriptManager.entityHurtCallback() on the MCPE game thread.
     */
    public static void onEntityHurt(long attacker, long victim, int halfhearts) {
        try {
            long me = ScriptManager.nativeGetPlayerEnt();
            if (me == 0L) return;
            if (victim == me && attacker != me) {
                // Local player got hit — reset combo streak
                comboCount = 0;
            } else if (attacker == me && victim != 0L && victim != me) {
                // Refresh HP immediately on damage
                int hp = ScriptManager.nativeGetMobHealth(victim);
                if (hp >= 0) targetHp = Math.max(0, hp - Math.max(0, halfhearts));
            }
        } catch (Throwable ignored) {
        }
    }

    private static void recordLocalHitOn(long me, long victim) {
        long now = SystemClock.uptimeMillis();
        float px = ScriptManager.nativeGetPlayerLoc(0);
        float py = ScriptManager.nativeGetPlayerLoc(1);
        float pz = ScriptManager.nativeGetPlayerLoc(2);
        float vx = ScriptManager.nativeGetEntityLoc(victim, 0);
        float vy = ScriptManager.nativeGetEntityLoc(victim, 1);
        float vz = ScriptManager.nativeGetEntityLoc(victim, 2);
        float dx = vx - px;
        float dy = (vy + 0.9f) - py;
        float dz = vz - pz;
        float dist = (float) Math.sqrt(dx * dx + dy * dy + dz * dz);

        if (now - lastComboHitMs <= 3500L && victim == targetEntId) {
            comboCount++;
        } else if (now - lastComboHitMs <= 3500L) {
            comboCount++;
        } else {
            comboCount = 1;
        }
        lastComboHitMs = now;

        lastReachBlocks = dist;
        lastReachTimeMs = now;

        targetEntId = victim;
        targetDist = dist;
        targetName = resolveTargetName(victim);
        int hp = ScriptManager.nativeGetMobHealth(victim);
        int maxHp = ScriptManager.nativeGetMobMaxHealth(victim);
        targetHp = Math.max(0, hp);
        targetMaxHp = maxHp > 0 ? maxHp : Math.max(20, targetHp);
        lastTargetUpdateMs = now;
    }

    private static String resolveTargetName(long ent) {
        try {
            String pn = ScriptManager.nativeGetPlayerName(ent);
            if (pn != null && !pn.trim().isEmpty()) {
                return pn.trim();
            }
        } catch (Throwable ignored) {
        }
        try {
            int typeId = ScriptManager.nativeGetEntityTypeId(ent) & 0xFF;
            switch (typeId) {
                case 63: return "Player";
                case 32: return "Zombie";
                case 33: return "Creeper";
                case 34: return "Skeleton";
                case 35: return "Spider";
                case 36: return "Pigman";
                case 37: return "Slime";
                case 38: return "Enderman";
                case 40: return "Cave Spider";
                case 43: return "Blaze";
                case 45: return "Witch";
                case 10: return "Chicken";
                case 11: return "Cow";
                case 12: return "Pig";
                case 13: return "Sheep";
                case 14: return "Wolf";
                case 15: return "Villager";
                case 20: return "Iron Golem";
                default: return "Mob #" + typeId;
            }
        } catch (Throwable ignored) {
            return "Target";
        }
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
            if (visualsDirty) {
                visualsDirty = false;
                ScriptManager.nativeSetWewVisuals(
                        visNoHurtCam,
                        visFullbright,
                        visLowFire,
                        visTimeOn,
                        visCustomTime,
                        visNoWeather,
                        visHitColorOn,
                        visHitColorArgb);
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

            // Keep Target HUD HP & distance live for 4 seconds after last hit
            long now = SystemClock.uptimeMillis();
            if (targetEntId != 0L && (now - lastTargetUpdateMs) < 4000L) {
                int hp = ScriptManager.nativeGetMobHealth(targetEntId);
                if (hp >= 0) targetHp = hp;
                float vx = ScriptManager.nativeGetEntityLoc(targetEntId, 0);
                float vy = ScriptManager.nativeGetEntityLoc(targetEntId, 1);
                float vz = ScriptManager.nativeGetEntityLoc(targetEntId, 2);
                float dx = vx - playerX;
                float dy = (vy + 0.9f) - playerY;
                float dz = vz - playerZ;
                float d = (float) Math.sqrt(dx * dx + dy * dy + dz * dz);
                if (d < 64f) targetDist = d;
            }
            if (comboCount > 0 && (now - lastComboHitMs) > 3500L) {
                comboCount = 0;
            }
            boolean wasInWorld = inWorld;
            inWorld = true;
            if (!wasInWorld) {
                fovDirty = true;
                visualsDirty = true;
            }
        } catch (Throwable ignored) {
        }
    }

    public static void onLeaveGame() {
        inWorld = false;
        targetEntId = 0L;
        targetName = "";
        targetHp = 0;
        comboCount = 0;
        lastReachBlocks = 0f;
        lastTargetUpdateMs = 0L;
        lastComboHitMs = 0L;
        lastReachTimeMs = 0L;
        visualsDirty = true;
        fovDirty = true;
        for (int i = 0; i < 4; i++) {
            armorIds[i] = 0;
            armorDamages[i] = 0;
        }
        try {
            // Reset engine FOV while in menu, but keep fovOverride/fovValue so next world re-applies it
            ScriptManager.nativeSetFov(0f, false);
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

    public static int getArmorMaxDurability(int itemId) {
        switch (itemId) {
            case 298: return 55;
            case 299: return 80;
            case 300: return 75;
            case 301: return 65;
            case 302: return 165;
            case 303: return 240;
            case 304: return 225;
            case 305: return 195;
            case 306: return 165;
            case 307: return 240;
            case 308: return 225;
            case 309: return 195;
            case 310: return 363;
            case 311: return 528;
            case 312: return 495;
            case 313: return 429;
            case 314: return 77;
            case 315: return 112;
            case 316: return 105;
            case 317: return 91;
            default: return 0;
        }
    }
}
