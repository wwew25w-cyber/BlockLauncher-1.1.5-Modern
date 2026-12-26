package net.zhuoweizhang.mcpelauncher.host;

/**
 * Safe JNI wrapper around libblhost.so (arm64-v8a Dynarmic host runtime).
 */
public final class NativeHostBridge {

    private static boolean loaded = false;
    private static String loadError = null;

    static {
        try {
            System.loadLibrary("blhost");
            loaded = true;
        } catch (Throwable t) {
            loaded = false;
            loadError = t.toString();
        }
    }

    private NativeHostBridge() {}

    public static boolean isLoaded() {
        return loaded;
    }

    public static String getLoadError() {
        return loadError;
    }

    public static void initSafe(String logDir) {
        if (!loaded) return;
        try {
            nativeInit(logDir);
        } catch (Throwable t) {
            loadError = t.toString();
        }
    }

    public static String runSelfTestSafe(String mcpeLibDir) {
        if (!loaded) {
            return "ERROR: libblhost.so failed to load:\n" + loadError + "\n";
        }
        try {
            return nativeRunSelfTest(mcpeLibDir != null ? mcpeLibDir : "");
        } catch (Throwable t) {
            return "ERROR running native self-test:\n" + t + "\n";
        }
    }

    public static String runStage2TestSafe(String mcpeLibDir, String blArm32Dir) {
        if (!loaded) {
            return "ERROR: libblhost.so failed to load:\n" + loadError + "\n";
        }
        try {
            return nativeRunStage2Test(
                    mcpeLibDir != null ? mcpeLibDir : "",
                    blArm32Dir != null ? blArm32Dir : "");
        } catch (Throwable t) {
            return "ERROR running Stage 2 ELF+FMOD test:\n" + t + "\n";
        }
    }

    public static String runStage3TestSafe(String mcpeLibDir) {
        if (!loaded) {
            return "ERROR: libblhost.so failed to load:\n" + loadError + "\n";
        }
        try {
            return nativeRunStage3Test(mcpeLibDir != null ? mcpeLibDir : "");
        } catch (Throwable t) {
            return "ERROR running Stage 3 MCPE Init+JNI test:\n" + t + "\n";
        }
    }

    public static String bootMcpeRuntimeSafe(android.app.Activity activity,
                                             String mcpeLibDir,
                                             String mcpeApkPath,
                                             String mcpeSoOverride,
                                             String blLibDir,
                                             boolean enableBlMods) {
        if (!loaded) {
            return "ERROR: libblhost.so failed to load: " + loadError;
        }
        try {
            return nativeBootMcpeRuntime(
                    activity,
                    mcpeLibDir != null ? mcpeLibDir : "",
                    mcpeApkPath != null ? mcpeApkPath : "",
                    mcpeSoOverride != null ? mcpeSoOverride : "",
                    blLibDir != null ? blLibDir : "",
                    enableBlMods);
        } catch (Throwable t) {
            return "ERROR booting MCPE runtime: " + t;
        }
    }

    public static boolean isBlLoadedSafe() {
        if (!loaded) return false;
        try {
            return nativeIsBlLoaded();
        } catch (Throwable t) {
            return false;
        }
    }

    public static String getLogSnapshotSafe() {
        if (!loaded) return "";
        try {
            return nativeGetLogSnapshot();
        } catch (Throwable t) {
            return "";
        }
    }

    public static String getAuthorTagSafe() {
        if (!loaded) return "";
        try {
            return nativeGetAuthorTag();
        } catch (Throwable t) {
            return "";
        }
    }

    public static String getAuthorUrlSafe() {
        if (!loaded) return "";
        try {
            return nativeGetAuthorUrl();
        } catch (Throwable t) {
            return "";
        }
    }

    public static boolean verifyAuthorTagSafe(String shownText) {
        if (!loaded || shownText == null) return false;
        try {
            return nativeVerifyAuthorTag(shownText);
        } catch (Throwable t) {
            return false;
        }
    }

    public static int getLiveFpsSafe() {
        if (!loaded) return 0;
        try {
            return nativeGetLiveFps();
        } catch (Throwable t) {
            return 0;
        }
    }

    public static int getLiveCpsSafe() {
        if (!loaded) return 0;
        try {
            return nativeGetLiveCps();
        } catch (Throwable t) {
            return 0;
        }
    }

    public static int getPeakCpsSafe() {
        if (!loaded) return 0;
        try {
            return nativeGetPeakCps();
        } catch (Throwable t) {
            return 0;
        }
    }

    public static void resetPeakCpsSafe() {
        if (!loaded) return;
        try {
            nativeResetPeakCps();
        } catch (Throwable ignored) {
        }
    }

    public static void injectKeySafe(int keyCode, boolean down) {
        if (!loaded) return;
        try {
            nativeInjectKey(keyCode, down);
        } catch (Throwable ignored) {
        }
    }

    public static void setHitColorSafe(boolean enabled, int argb) {
        if (!loaded) return;
        try {
            nativeSetHitColor(enabled, argb);
        } catch (Throwable ignored) {
        }
    }

    public static void setWewMcpeUiEnabledSafe(boolean enabled) {
        if (!loaded) return;
        try {
            nativeSetWewMcpeUiEnabled(enabled);
        } catch (Throwable ignored) {
        }
    }

    public static void setCameraAntiJumpSafe(boolean enabled) {
        if (!loaded) return;
        try {
            nativeSetCameraAntiJump(enabled);
        } catch (Throwable ignored) {
        }
    }

    public static void setWewUiCacheDirSafe(String dir) {
        if (!loaded) return;
        try {
            nativeSetWewUiCacheDir(dir != null ? dir : "");
        } catch (Throwable ignored) {
        }
    }

    private static native void nativeInit(String logDir);
    private static native String nativeRunSelfTest(String mcpeLibDir);
    private static native String nativeRunStage2Test(String mcpeLibDir, String blArm32Dir);
    private static native String nativeRunStage3Test(String mcpeLibDir);
    private static native String nativeBootMcpeRuntime(android.app.Activity activity,
                                                       String mcpeLibDir,
                                                       String mcpeApkPath,
                                                       String mcpeSoOverride,
                                                       String blLibDir,
                                                       boolean enableBlMods);
    private static native boolean nativeIsBlLoaded();
    private static native String nativeGetLogSnapshot();
    private static native String nativeGetAuthorTag();
    private static native String nativeGetAuthorUrl();
    private static native boolean nativeVerifyAuthorTag(String shownText);
    private static native int nativeGetLiveFps();
    private static native int nativeGetLiveCps();
    private static native int nativeGetPeakCps();
    private static native void nativeResetPeakCps();
    private static native void nativeInjectKey(int keyCode, boolean down);
    private static native void nativeSetHitColor(boolean enabled, int argb);
    private static native void nativeSetWewMcpeUiEnabled(boolean enabled);
    private static native void nativeSetCameraAntiJump(boolean enabled);
    private static native void nativeSetWewUiCacheDir(String dir);
}
