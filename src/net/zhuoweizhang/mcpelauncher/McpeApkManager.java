package net.zhuoweizhang.mcpelauncher;

import android.content.Context;
import android.content.ContextWrapper;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.res.AssetManager;
import android.content.res.Resources;
import android.net.Uri;
import android.util.Log;

import java.io.BufferedInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.lang.reflect.Method;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/**
 * Manages importing the user's own MCPE 1.1.5 APK into BlockLauncher's private sandbox
 * so the game can run on Android 11-16 without needing com.mojang.minecraftpe installed
 * as a separate system package.
 */
public final class McpeApkManager {

    private static final String TAG = "BlockLauncher/ApkMgr";
    private static final String MCPE_DIR_NAME = "mcpe";
    private static final String BASE_APK_NAME = "base.apk";
    private static final String LIB_DIR_NAME = "lib";

    private McpeApkManager() {}

    public static File getMcpeRootDir(Context context) {
        File dir = new File(context.getFilesDir(), MCPE_DIR_NAME);
        if (!dir.exists()) {
            dir.mkdirs();
        }
        return dir;
    }

    public static File getImportedApkFile(Context context) {
        return new File(getMcpeRootDir(context), BASE_APK_NAME);
    }

    public static File getImportedLibDir(Context context) {
        File dir = new File(getMcpeRootDir(context), LIB_DIR_NAME);
        if (!dir.exists()) {
            dir.mkdirs();
        }
        return dir;
    }

    public static boolean hasImportedApk(Context context) {
        File apk = getImportedApkFile(context);
        File libMcpe = new File(getImportedLibDir(context), "libminecraftpe.so");
        File libFmod = new File(getImportedLibDir(context), "libfmod.so");
        return apk.isFile() && apk.length() > 1024 * 1024 && libMcpe.isFile() && libFmod.isFile();
    }

    public static PackageInfo getImportedPackageInfo(Context context) {
        if (!hasImportedApk(context)) {
            return null;
        }
        File apk = getImportedApkFile(context);
        File libDir = getImportedLibDir(context);
        PackageManager pm = context.getPackageManager();
        PackageInfo info = pm.getPackageArchiveInfo(apk.getAbsolutePath(), 0);
        if (info == null) {
            info = new PackageInfo();
            info.packageName = "com.mojang.minecraftpe";
            info.versionName = "1.1.5.1";
            info.versionCode = 740101050;
            info.applicationInfo = new ApplicationInfo();
        }
        if (info.applicationInfo == null) {
            info.applicationInfo = new ApplicationInfo();
        }
        info.applicationInfo.packageName = "com.mojang.minecraftpe";
        info.applicationInfo.sourceDir = apk.getAbsolutePath();
        info.applicationInfo.publicSourceDir = apk.getAbsolutePath();
        info.applicationInfo.nativeLibraryDir = libDir.getAbsolutePath();
        info.applicationInfo.dataDir = context.getApplicationInfo().dataDir;
        if (info.versionName == null || info.versionName.isEmpty()) {
            info.versionName = "1.1.5";
        }
        return info;
    }

    public static void clearImportedApk(Context context) {
        deleteRecursive(getMcpeRootDir(context));
    }

    /**
     * Copies the user-selected MCPE 1.1.5 APK into private storage and extracts
     * lib/armeabi-v7a/*.so into files/mcpe/lib/.
     */
    public static PackageInfo importApkFromUri(Context context, Uri uri) throws IOException {
        File rootDir = getMcpeRootDir(context);
        File tmpApk = new File(rootDir, "base.apk.tmp");
        File finalApk = getImportedApkFile(context);
        File libDir = getImportedLibDir(context);

        try (InputStream is = context.getContentResolver().openInputStream(uri);
             OutputStream os = new FileOutputStream(tmpApk)) {
            if (is == null) {
                throw new IOException("Не удалось открыть выбранный APK файл");
            }
            byte[] buf = new byte[65536];
            int n;
            while ((n = is.read(buf)) != -1) {
                os.write(buf, 0, n);
            }
        }

        // Clean old extracted libs
        if (libDir.exists()) {
            File[] oldFiles = libDir.listFiles();
            if (oldFiles != null) {
                for (File f : oldFiles) {
                    f.delete();
                }
            }
        } else {
            libDir.mkdirs();
        }

        boolean foundMinecraftPe = false;
        boolean foundFmod = false;

        try (ZipInputStream zis = new ZipInputStream(new BufferedInputStream(new FileInputStream(tmpApk)))) {
            ZipEntry entry;
            byte[] buf = new byte[65536];
            while ((entry = zis.getNextEntry()) != null) {
                String name = entry.getName();
                if (!entry.isDirectory() && name.startsWith("lib/armeabi-v7a/") && name.endsWith(".so")) {
                    String soName = name.substring("lib/armeabi-v7a/".length());
                    if (soName.contains("/") || soName.contains("..")) {
                        continue;
                    }
                    File outSo = new File(libDir, soName);
                    try (OutputStream os = new FileOutputStream(outSo)) {
                        int n;
                        while ((n = zis.read(buf)) != -1) {
                            os.write(buf, 0, n);
                        }
                    }
                    outSo.setReadable(true, false);
                    outSo.setExecutable(true, false);
                    Log.i(TAG, "Extracted native lib: " + outSo.getAbsolutePath() + " (" + outSo.length() + " bytes)");
                    if ("libminecraftpe.so".equals(soName)) {
                        foundMinecraftPe = true;
                    } else if ("libfmod.so".equals(soName)) {
                        foundFmod = true;
                    }
                }
                zis.closeEntry();
            }
        }

        if (!foundMinecraftPe || !foundFmod) {
            tmpApk.delete();
            throw new IOException("В выбранном APK не найдены 32-битные библиотеки armeabi-v7a (libminecraftpe.so / libfmod.so). Убедись, что это APK Minecraft PE 1.1.5 (armeabi-v7a).");
        }

        if (finalApk.exists()) {
            finalApk.delete();
        }
        if (!tmpApk.renameTo(finalApk)) {
            throw new IOException("Не удалось сохранить APK во внутреннюю память лаунчера");
        }
        finalApk.setReadable(true, false);

        PackageInfo pkgInfo = getImportedPackageInfo(context);
        Log.i(TAG, "Imported MCPE APK version: " + (pkgInfo != null ? pkgInfo.versionName : "unknown"));
        return pkgInfo;
    }

    private static java.util.zip.ZipFile cachedApkZip = null;
    private static String cachedApkZipPath = null;

    private static synchronized java.util.zip.ZipFile getImportedApkZip(Context context) throws IOException {
        File apk = getImportedApkFile(context);
        if (!apk.isFile()) return null;
        String path = apk.getAbsolutePath();
        if (cachedApkZip != null && path.equals(cachedApkZipPath)) {
            return cachedApkZip;
        }
        if (cachedApkZip != null) {
            try { cachedApkZip.close(); } catch (Exception ignored) {}
            cachedApkZip = null;
        }
        cachedApkZip = new java.util.zip.ZipFile(apk);
        cachedApkZipPath = path;
        return cachedApkZip;
    }

    /**
     * Opens an asset from the imported MCPE 1.1.5 APK using public ZipFile API
     * (works on Android 17 without hidden AssetManager.addAssetPath reflection).
     */
    public static InputStream openImportedAsset(Context context, String name, long[] lengthOut) {
        if (name == null) return null;
        try {
            java.util.zip.ZipFile zf = getImportedApkZip(context);
            if (zf == null) return null;
            String norm = name.replace('\\', '/');
            while (norm.startsWith("/")) norm = norm.substring(1);
            if (norm.startsWith("./")) norm = norm.substring(2);
            if (!norm.startsWith("assets/")) norm = "assets/" + norm;
            ZipEntry entry = zf.getEntry(norm);
            if (entry == null) return null;
            if (lengthOut != null && lengthOut.length > 0) {
                lengthOut[0] = entry.getSize();
            }
            return zf.getInputStream(entry);
        } catch (Exception e) {
            return null;
        }
    }

    /**
     * Creates a Context whose AssetManager and Resources read directly from the imported APK file.
     * Falls back safely to base Context if Android 17 blocks hidden AssetManager.addAssetPath().
     */
    public static Context createImportedApkContext(Context base, File apkFile) throws Exception {
        try {
            AssetManager assetManager = AssetManager.class.getDeclaredConstructor().newInstance();
            Method addAssetPath = AssetManager.class.getMethod("addAssetPath", String.class);
            int cookie = (Integer) addAssetPath.invoke(assetManager, apkFile.getAbsolutePath());
            if (cookie != 0) {
                final Resources baseRes = base.getResources();
                final Resources apkResources = new Resources(
                        assetManager,
                        baseRes.getDisplayMetrics(),
                        baseRes.getConfiguration()
                );
                final String apkPath = apkFile.getAbsolutePath();
                return new ContextWrapper(base) {
                    @Override
                    public AssetManager getAssets() {
                        return assetManager;
                    }

                    @Override
                    public Resources getResources() {
                        return apkResources;
                    }

                    @Override
                    public String getPackageCodePath() {
                        return apkPath;
                    }

                    @Override
                    public String getPackageResourcePath() {
                        return apkPath;
                    }
                };
            }
        } catch (Throwable t) {
            Log.w(TAG, "AssetManager.addAssetPath unavailable on this Android version; using ZipFile asset bridge: " + t);
        }
        return base;
    }

    /**
     * Extracts assets/bl_arm32/*.so into files/bl_arm32/ whenever the app versionCode changes.
     */
    public static File ensureBlArm32Extracted(Context ctx) {
        File outDir = new File(ctx.getFilesDir(), "bl_arm32");
        if (!outDir.exists()) outDir.mkdirs();
        int curVer = 0;
        try {
            curVer = ctx.getPackageManager().getPackageInfo(ctx.getPackageName(), 0).versionCode;
        } catch (Throwable ignored) {}
        File verFile = new File(outDir, ".version");
        String curVerStr = String.valueOf(curVer);
        boolean upToDate = false;
        if (verFile.isFile()) {
            try (BufferedInputStream bis = new BufferedInputStream(new FileInputStream(verFile))) {
                byte[] b = new byte[32];
                int n = bis.read(b);
                if (n > 0 && curVerStr.equals(new String(b, 0, n, "UTF-8").trim())) {
                    upToDate = new File(outDir, "libmcpelauncher.so").isFile()
                            && new File(outDir, "libmcpelauncher_tinysubstrate.so").isFile()
                            && new File(outDir, "libgnustl_shared.so").isFile();
                }
            } catch (Throwable ignored) {}
        }
        if (upToDate) return outDir;

        try {
            String[] names = ctx.getAssets().list("bl_arm32");
            if (names != null) {
                byte[] buf = new byte[32768];
                for (String name : names) {
                    File dst = new File(outDir, name);
                    try (InputStream is = ctx.getAssets().open("bl_arm32/" + name);
                         OutputStream os = new FileOutputStream(dst)) {
                        int n;
                        while ((n = is.read(buf)) != -1) {
                            os.write(buf, 0, n);
                        }
                    }
                }
            }
            try (FileOutputStream fos = new FileOutputStream(verFile)) {
                fos.write(curVerStr.getBytes("UTF-8"));
            }
        } catch (Throwable t) {
            Log.w(TAG, "ensureBlArm32Extracted error: " + t);
        }
        return outDir;
    }

    /**
     * Applies all enabled .ptpatch files to a copy of libminecraftpe.so before ELF32 loading.
     * Returns the patched file path, or "" if no patches are enabled / safeMode is active.
     */
    public static String preparePatchedLibMinecraft(Context ctx, boolean safeMode) {
        if (safeMode) return "";
        java.util.Set<String> enabled = Utils.getEnabledPatches();
        if (enabled == null || enabled.isEmpty()) return "";

        File orig = new File(getImportedLibDir(ctx), "libminecraftpe.so");
        if (!orig.isFile()) return "";

        File patchedDir = ctx.getDir("patched", 0);
        File patchedFile = new File(patchedDir, "libminecraftpe.so");

        try {
            byte[] libBytes = new byte[(int) orig.length()];
            try (java.io.DataInputStream dis = new java.io.DataInputStream(
                    new BufferedInputStream(new FileInputStream(orig)))) {
                dis.readFully(libBytes);
            }
            java.nio.ByteBuffer libBuf = java.nio.ByteBuffer.wrap(libBytes);
            int applied = 0;
            int failed = 0;
            for (String patchPath : enabled) {
                File pf = new File(patchPath);
                if (!pf.isFile()) continue;
                try {
                    com.joshuahuelsman.patchtool.PTPatch patch = new com.joshuahuelsman.patchtool.PTPatch();
                    patch.loadPatch(pf);
                    if (!patch.checkMagic()) {
                        failed++;
                        Log.w(TAG, "Invalid .ptpatch magic: " + pf.getName());
                        continue;
                    }
                    net.zhuoweizhang.mcpelauncher.patch.PatchUtils.patch(libBuf, patch);
                    applied++;
                    Log.i(TAG, "Applied .ptpatch: " + pf.getName());
                } catch (Throwable t) {
                    failed++;
                    Log.e(TAG, "Failed applying .ptpatch " + pf.getName() + ": " + t);
                }
            }
            if (applied == 0) {
                return "";
            }
            try (FileOutputStream fos = new FileOutputStream(patchedFile)) {
                fos.write(libBytes);
            }
            net.zhuoweizhang.mcpelauncher.host.HostLogManager.appendJavaLog(ctx,
                    "Applied " + applied + " .ptpatch patch(es) to libminecraftpe.so (failed=" + failed + ")");
            Utils.getPrefs(1).edit().putBoolean("force_prepatch", false).apply();
            return patchedFile.getAbsolutePath();
        } catch (Throwable t) {
            Log.e(TAG, "preparePatchedLibMinecraft error: " + t);
            net.zhuoweizhang.mcpelauncher.host.HostLogManager.appendJavaLog(ctx,
                    "preparePatchedLibMinecraft ERROR: " + t);
            return "";
        }
    }

    /**
     * Copies a user-selected Android SAF document Uri into destDir using its real DISPLAY_NAME.
     */
    public static File copySafUriToDir(Context ctx, Uri uri, File destDir, String defaultExt) throws IOException {
        if (!destDir.exists()) destDir.mkdirs();
        String displayName = null;
        try (android.database.Cursor cursor = ctx.getContentResolver().query(
                uri, new String[]{android.provider.OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (cursor != null && cursor.moveToFirst()) {
                displayName = cursor.getString(0);
            }
        } catch (Throwable ignored) {}
        if (displayName == null || displayName.trim().isEmpty()) {
            String last = uri.getLastPathSegment();
            displayName = (last != null && !last.isEmpty()) ? last : ("imported_" + System.currentTimeMillis() + defaultExt);
        }
        int slash = Math.max(displayName.lastIndexOf('/'), displayName.lastIndexOf('\\'));
        if (slash >= 0) displayName = displayName.substring(slash + 1);
        int colon = displayName.lastIndexOf(':');
        if (colon >= 0) displayName = displayName.substring(colon + 1);
        if (displayName.isEmpty()) displayName = "imported_" + System.currentTimeMillis() + defaultExt;

        File dst = new File(destDir, displayName);
        try (InputStream is = ctx.getContentResolver().openInputStream(uri);
             OutputStream os = new FileOutputStream(dst)) {
            if (is == null) throw new IOException("Cannot open input stream for " + uri);
            byte[] buf = new byte[32768];
            int n;
            while ((n = is.read(buf)) != -1) {
                os.write(buf, 0, n);
            }
        }
        return dst;
    }

    private static void deleteRecursive(File f) {
        if (f == null || !f.exists()) return;
        if (f.isDirectory()) {
            File[] children = f.listFiles();
            if (children != null) {
                for (File c : children) {
                    deleteRecursive(c);
                }
            }
        }
        f.delete();
    }
}
