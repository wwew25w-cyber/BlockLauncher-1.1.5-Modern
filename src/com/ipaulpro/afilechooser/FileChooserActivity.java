package com.ipaulpro.afilechooser;

import android.app.Activity;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.widget.Toast;

import com.ipaulpro.afilechooser.utils.FileUtils;

import java.io.File;

/**
 * Transparent trampoline Activity that delegates legacy aFileChooser requests
 * to Android's native Storage Access Framework (ACTION_OPEN_DOCUMENT) so
 * picking .js, .modpkg, .ptpatch, .zip, and .png files works on Android 11-16
 * without legacy external storage permissions.
 */
public class FileChooserActivity extends Activity {

    private static final int REQUEST_OPEN_DOCUMENT = 9001;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        if (savedInstanceState == null) {
            Intent picker = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            picker.addCategory(Intent.CATEGORY_OPENABLE);
            picker.setType("*/*");
            try {
                startActivityForResult(picker, REQUEST_OPEN_DOCUMENT);
            } catch (Exception e) {
                e.printStackTrace();
                Toast.makeText(this, "Не удалось открыть системный выбор файлов", Toast.LENGTH_LONG).show();
                setResult(RESULT_CANCELED);
                finish();
            }
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == REQUEST_OPEN_DOCUMENT) {
            if (resultCode == RESULT_OK && data != null && data.getData() != null) {
                Uri contentUri = data.getData();
                try {
                    File copied = FileUtils.copyContentUriToCache(this, contentUri);
                    Intent result = new Intent();
                    result.setData(Uri.fromFile(copied));
                    setResult(RESULT_OK, result);
                } catch (Exception e) {
                    e.printStackTrace();
                    Toast.makeText(this, "Ошибка импорта файла: " + e.getMessage(), Toast.LENGTH_LONG).show();
                    setResult(RESULT_CANCELED);
                }
            } else {
                setResult(RESULT_CANCELED);
            }
            finish();
        }
    }
}
