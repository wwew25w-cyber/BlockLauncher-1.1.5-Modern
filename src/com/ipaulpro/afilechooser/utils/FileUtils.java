package com.ipaulpro.afilechooser.utils;

import android.content.Context;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.provider.OpenableColumns;

import net.zhuoweizhang.mcpelauncher.Utils;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;

/**
 * Modern Android 11-16 Storage Access Framework (SAF) compatible drop-in replacement
 * for aFileChooser FileUtils.
 */
public class FileUtils {

    public static final String EXTRA_MIME_TYPES = "com.ipaulpro.afilechooser.EXTRA_MIME_TYPES";
    public static final String EXTRA_SORT_METHOD = "com.ipaulpro.afilechooser.EXTRA_SORT_METHOD";
    public static final int SORT_LAST_MODIFIED = 1;

    public static Intent createGetContentIntent() {
        Intent intent = new Intent(Intent.ACTION_GET_CONTENT);
        intent.setType("*/*");
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        return intent;
    }

    public static File getFile(Uri uri) {
        if (uri == null) return null;
        if ("file".equalsIgnoreCase(uri.getScheme())) {
            String path = uri.getPath();
            return path != null ? new File(path) : null;
        }
        Context ctx = Utils.getContext();
        if (ctx != null && "content".equalsIgnoreCase(uri.getScheme())) {
            try {
                return copyContentUriToCache(ctx, uri);
            } catch (Exception e) {
                e.printStackTrace();
            }
        }
        String path = uri.getPath();
        return path != null ? new File(path) : null;
    }

    public static File copyContentUriToCache(Context context, Uri uri) throws Exception {
        String displayName = queryDisplayName(context, uri);
        if (displayName == null || displayName.trim().isEmpty()) {
            displayName = "imported_" + System.currentTimeMillis();
        }
        // Sanitize filename to prevent path traversal
        displayName = new File(displayName).getName();

        File importDir = new File(context.getCacheDir(), "saf_import");
        if (!importDir.exists()) {
            importDir.mkdirs();
        }
        File outFile = new File(importDir, displayName);
        try (InputStream is = context.getContentResolver().openInputStream(uri);
             OutputStream os = new FileOutputStream(outFile)) {
            if (is == null) {
                throw new IllegalStateException("Cannot open InputStream for URI: " + uri);
            }
            byte[] buf = new byte[16384];
            int read;
            while ((read = is.read(buf)) != -1) {
                os.write(buf, 0, read);
            }
        }
        return outFile;
    }

    public static String queryDisplayName(Context context, Uri uri) {
        Cursor cursor = null;
        try {
            cursor = context.getContentResolver().query(
                    uri,
                    new String[]{OpenableColumns.DISPLAY_NAME},
                    null,
                    null,
                    null
            );
            if (cursor != null && cursor.moveToFirst()) {
                int idx = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                if (idx >= 0) {
                    return cursor.getString(idx);
                }
            }
        } catch (Exception ignored) {
        } finally {
            if (cursor != null) {
                cursor.close();
            }
        }
        String lastSegment = uri.getLastPathSegment();
        if (lastSegment != null) {
            int slash = lastSegment.lastIndexOf('/');
            return slash >= 0 ? lastSegment.substring(slash + 1) : lastSegment;
        }
        return null;
    }
}
