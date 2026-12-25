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

    public static String getLogSnapshotSafe() {
        if (!loaded) return "";
        try {
            return nativeGetLogSnapshot();
        } catch (Throwable t) {
            return "";
        }
    }

    private static native void nativeInit(String logDir);
    private static native String nativeRunSelfTest(String mcpeLibDir);
    private static native String nativeGetLogSnapshot();
}
