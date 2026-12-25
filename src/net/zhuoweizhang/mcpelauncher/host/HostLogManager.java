package net.zhuoweizhang.mcpelauncher.host;

import android.content.Context;
import android.os.Build;
import android.os.Process;
import android.util.Log;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStreamReader;
import java.io.PrintWriter;
import java.io.StringWriter;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.Arrays;
import java.util.Date;
import java.util.Locale;

/**
 * In-app diagnostic log & crash manager (Option A — no PC/ADB required).
 * Captures both uncaught Java exceptions and native C++ signal crashes written to last_crash.log.
 */
public final class HostLogManager {

    private static final String TAG = "BLHost64/Log";
    private static final String LOG_DIR_NAME = "logs";
    private static final String JAVA_LOG_NAME = "java_host.log";
    private static final String CRASH_LOG_NAME = "last_crash.log";

    private static boolean uncaughtHandlerInstalled = false;

    private HostLogManager() {}

    public static File getLogDir(Context context) {
        File dir = new File(context.getFilesDir(), LOG_DIR_NAME);
        if (!dir.exists()) {
            dir.mkdirs();
        }
        return dir;
    }

    public static File getCrashFile(Context context) {
        return new File(getLogDir(context), CRASH_LOG_NAME);
    }

    public static File getJavaLogFile(Context context) {
        return new File(getLogDir(context), JAVA_LOG_NAME);
    }

    public static void installUncaughtExceptionHandler(final Context context) {
        if (uncaughtHandlerInstalled) return;
        uncaughtHandlerInstalled = true;

        final Context appCtx = context.getApplicationContext();
        final Thread.UncaughtExceptionHandler prev = Thread.getDefaultUncaughtExceptionHandler();
        Thread.setDefaultUncaughtExceptionHandler(new Thread.UncaughtExceptionHandler() {
            @Override
            public void uncaughtException(Thread t, Throwable e) {
                try {
                    StringWriter sw = new StringWriter();
                    PrintWriter pw = new PrintWriter(sw);
                    pw.println("=== JAVA UNCAUGHT EXCEPTION ===");
                    pw.println("Time: " + nowStr());
                    pw.println("Thread: " + (t != null ? t.getName() : "unknown"));
                    e.printStackTrace(pw);
                    pw.flush();
                    writeFile(getCrashFile(appCtx), sw.toString(), false);
                } catch (Throwable ignored) {
                }
                if (prev != null) {
                    prev.uncaughtException(t, e);
                } else {
                    Process.killProcess(Process.myPid());
                }
            }
        });
    }

    public static void appendJavaLog(Context context, String line) {
        Log.i(TAG, line);
        String formatted = nowStr() + " [JAVA] " + line + "\n";
        try {
            writeFile(getJavaLogFile(context), formatted, true);
        } catch (Throwable ignored) {
        }
    }

    public static String readLastCrash(Context context) {
        File f = getCrashFile(context);
        if (!f.isFile() || f.length() == 0) return "";
        return readFile(f);
    }

    public static void clearLogs(Context context) {
        File dir = getLogDir(context);
        File[] files = dir.listFiles();
        if (files != null) {
            for (File f : files) {
                f.delete();
            }
        }
    }

    public static String buildDeviceHeader(Context context) {
        StringBuilder sb = new StringBuilder();
        sb.append("=== Device & App Info ===\n");
        try {
            android.content.pm.PackageInfo pi = context.getPackageManager()
                    .getPackageInfo(context.getPackageName(), 0);
            sb.append("App Version: ").append(pi.versionName)
              .append(" (code=").append(pi.versionCode).append(")\n");
        } catch (Throwable ignored) {
        }
        sb.append("Model: ").append(Build.MANUFACTURER).append(" ").append(Build.MODEL).append("\n");
        sb.append("Device/Board: ").append(Build.DEVICE).append(" / ").append(Build.BOARD).append("\n");
        sb.append("Android: ").append(Build.VERSION.RELEASE)
          .append(" (API ").append(Build.VERSION.SDK_INT).append(")\n");
        sb.append("Supported ABIs: ").append(Arrays.toString(Build.SUPPORTED_ABIS)).append("\n");
        sb.append("32-bit ABIs: ").append(Arrays.toString(Build.SUPPORTED_32_BIT_ABIS)).append("\n");
        sb.append("64-bit ABIs: ").append(Arrays.toString(Build.SUPPORTED_64_BIT_ABIS)).append("\n");
        sb.append("Process 64-bit: ").append(Process.is64Bit()).append("\n");
        sb.append("App nativeLibraryDir: ").append(context.getApplicationInfo().nativeLibraryDir).append("\n");
        return sb.toString();
    }

    public static File getNativeLogFile(Context context) {
        return new File(getLogDir(context), "bl_host.log");
    }

    public static String readExitReasons(Context context) {
        if (Build.VERSION.SDK_INT < 30) return "";
        try {
            android.app.ActivityManager am = (android.app.ActivityManager)
                    context.getSystemService(Context.ACTIVITY_SERVICE);
            if (am == null) return "";
            java.util.List<android.app.ApplicationExitInfo> infos =
                    am.getHistoricalProcessExitReasons(context.getPackageName(), 0, 3);
            if (infos == null || infos.isEmpty()) return "";
            StringBuilder sb = new StringBuilder();
            sb.append("=== Android Process Exit History (last 3) ===\n");
            SimpleDateFormat sdf = new SimpleDateFormat("HH:mm:ss", Locale.US);
            for (android.app.ApplicationExitInfo info : infos) {
                sb.append("  ").append(sdf.format(new Date(info.getTimestamp())))
                  .append(" reason=").append(info.getReason())
                  .append(" status=").append(info.getStatus())
                  .append(" desc=").append(info.getDescription()).append("\n");
            }
            return sb.toString();
        } catch (Throwable t) {
            return "=== Exit History Error: " + t + " ===\n";
        }
    }

    public static String buildFullReport(Context context, String lastSelfTestOutput) {
        StringBuilder sb = new StringBuilder();
        sb.append(buildDeviceHeader(context)).append("\n");

        String exitReasons = readExitReasons(context);
        if (!exitReasons.isEmpty()) {
            sb.append(exitReasons).append("\n");
        }

        String crash = readLastCrash(context);
        if (!crash.isEmpty()) {
            sb.append(crash).append("\n");
        }

        if (lastSelfTestOutput != null && !lastSelfTestOutput.isEmpty()) {
            sb.append(lastSelfTestOutput).append("\n");
        }

        String diskNativeLog = readFileHeadAndTail(getNativeLogFile(context), 90, 220);
        if (!diskNativeLog.isEmpty()) {
            sb.append("=== Native Host Log (bl_host.log) ===\n")
              .append(diskNativeLog).append("\n");
        } else {
            String nativeLog = NativeHostBridge.getLogSnapshotSafe();
            if (!nativeLog.isEmpty()) {
                sb.append("=== Native Host Log ===\n").append(nativeLog).append("\n");
            }
        }

        String javaLog = readFileTail(getJavaLogFile(context), 120);
        if (!javaLog.isEmpty()) {
            sb.append("=== Java Host Log ===\n").append(javaLog).append("\n");
        }
        return sb.toString();
    }

    private static String nowStr() {
        return new SimpleDateFormat("HH:mm:ss.SSS", Locale.US).format(new Date());
    }

    private static void writeFile(File file, String content, boolean append) {
        try (FileOutputStream fos = new FileOutputStream(file, append)) {
            fos.write(content.getBytes(StandardCharsets.UTF_8));
        } catch (Throwable ignored) {
        }
    }

    private static String readFile(File file) {
        if (!file.isFile()) return "";
        StringBuilder sb = new StringBuilder();
        try (BufferedReader br = new BufferedReader(
                new InputStreamReader(new FileInputStream(file), StandardCharsets.UTF_8))) {
            String line;
            while ((line = br.readLine()) != null) {
                sb.append(line).append("\n");
            }
        } catch (Throwable e) {
            sb.append("[Failed to read ").append(file.getName()).append(": ").append(e).append("]\n");
        }
        return sb.toString();
    }

    private static String readFileHeadAndTail(File file, int headLines, int tailLines) {
        if (!file.isFile()) return "";
        java.util.List<String> head = new java.util.ArrayList<String>(headLines);
        java.util.ArrayDeque<String> tail = new java.util.ArrayDeque<String>(tailLines + 1);
        int total = 0;
        try (BufferedReader br = new BufferedReader(
                new InputStreamReader(new FileInputStream(file), StandardCharsets.UTF_8))) {
            String line;
            while ((line = br.readLine()) != null) {
                total++;
                if (head.size() < headLines) {
                    head.add(line);
                } else {
                    if (tail.size() >= tailLines) tail.removeFirst();
                    tail.addLast(line);
                }
            }
        } catch (Throwable e) {
            return "[Failed to read " + file.getName() + ": " + e + "]\n";
        }
        StringBuilder sb = new StringBuilder();
        for (String s : head) {
            sb.append(s).append("\n");
        }
        int skipped = total - head.size() - tail.size();
        if (skipped > 0) {
            sb.append("... [").append(skipped).append(" lines omitted] ...\n");
        }
        for (String s : tail) {
            sb.append(s).append("\n");
        }
        return sb.toString();
    }

    private static String readFileTail(File file, int maxLines) {
        if (!file.isFile()) return "";
        java.util.ArrayDeque<String> ring = new java.util.ArrayDeque<String>(maxLines + 1);
        try (BufferedReader br = new BufferedReader(
                new InputStreamReader(new FileInputStream(file), StandardCharsets.UTF_8))) {
            String line;
            while ((line = br.readLine()) != null) {
                if (ring.size() >= maxLines) ring.removeFirst();
                ring.addLast(line);
            }
        } catch (Throwable e) {
            return "[Failed to read " + file.getName() + ": " + e + "]\n";
        }
        StringBuilder sb = new StringBuilder();
        for (String s : ring) {
            sb.append(s).append("\n");
        }
        return sb.toString();
    }
}
