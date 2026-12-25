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

    /**
     * Creates a Context whose AssetManager and Resources read directly from the imported APK file.
     */
    public static Context createImportedApkContext(Context base, File apkFile) throws Exception {
        AssetManager assetManager = AssetManager.class.getDeclaredConstructor().newInstance();
        Method addAssetPath = AssetManager.class.getMethod("addAssetPath", String.class);
        int cookie = (Integer) addAssetPath.invoke(assetManager, apkFile.getAbsolutePath());
        if (cookie == 0) {
            throw new IllegalStateException("AssetManager.addAssetPath failed for " + apkFile.getAbsolutePath());
        }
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
