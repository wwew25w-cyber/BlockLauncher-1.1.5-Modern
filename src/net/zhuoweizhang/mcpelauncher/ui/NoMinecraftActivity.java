package net.zhuoweizhang.mcpelauncher.ui;

import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.provider.Settings;
import android.view.View;
import android.widget.Button;
import android.widget.TextView;
import android.widget.Toast;

import net.zhuoweizhang.mcpelauncher.McpeApkManager;
import net.zhuoweizhang.mcpelauncher.R;

public class NoMinecraftActivity extends Activity {
    private static final int REQUEST_PICK_APK = 7001;

    private String learnmoreUri = null;
    private Button importButton;
    private Button storageButton;
    private TextView statusText;

    @Override
    public void onCreate(Bundle icicle) {
        super.onCreate(icicle);
        setContentView(R.layout.no_minecraft);

        importButton = (Button) findViewById(R.id.btn_import_mcpe_apk);
        storageButton = (Button) findViewById(R.id.btn_storage_permission);
        statusText = (TextView) findViewById(R.id.import_status_text);

        Intent intent = getIntent();
        String message = intent.getStringExtra("message");
        if (message != null) {
            TextView textView = (TextView) findViewById(R.id.no_minecraft_text);
            textView.setText(message);
        }
        learnmoreUri = intent.getStringExtra("learnmore_uri");
        if (learnmoreUri != null) {
            Button theButton = (Button) findViewById(R.id.no_minecraft_learn_more);
            theButton.setVisibility(View.VISIBLE);
        }

        updateStorageButtonVisibility();
    }

    @Override
    protected void onResume() {
        super.onResume();
        updateStorageButtonVisibility();
    }

    private void updateStorageButtonVisibility() {
        if (storageButton == null) return;
        if (Build.VERSION.SDK_INT >= 30 && !Environment.isExternalStorageManager()) {
            storageButton.setVisibility(View.VISIBLE);
        } else {
            storageButton.setVisibility(View.GONE);
        }
    }

    public void importApkClicked(View v) {
        Intent picker = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        picker.addCategory(Intent.CATEGORY_OPENABLE);
        picker.setType("*/*");
        try {
            startActivityForResult(picker, REQUEST_PICK_APK);
        } catch (Exception e) {
            e.printStackTrace();
            Toast.makeText(this, "Не удалось открыть выбор файлов: " + e.getMessage(), Toast.LENGTH_LONG).show();
        }
    }

    public void storagePermissionClicked(View v) {
        if (Build.VERSION.SDK_INT >= 30) {
            try {
                Intent intent = new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION);
                intent.setData(Uri.parse("package:" + getPackageName()));
                startActivity(intent);
            } catch (Exception e) {
                try {
                    startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
                } catch (Exception ignored) {
                }
            }
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == REQUEST_PICK_APK && resultCode == RESULT_OK && data != null && data.getData() != null) {
            final Uri apkUri = data.getData();
            importButton.setEnabled(false);
            statusText.setText("Распаковка APK и библиотек MCPE 1.1.5... Пожалуйста, подождите.");

            new Thread(new Runnable() {
                @Override
                public void run() {
                    try {
                        final PackageInfo info = McpeApkManager.importApkFromUri(NoMinecraftActivity.this, apkUri);
                        runOnUiThread(new Runnable() {
                            @Override
                            public void run() {
                                String ver = (info != null && info.versionName != null) ? info.versionName : "1.1.5";
                                statusText.setText("Готово! Импортирована версия: " + ver + ". Запуск...");
                                Intent launch = new Intent(NoMinecraftActivity.this, LauncherActivity.class);
                                launch.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK);
                                startActivity(launch);
                                finish();
                            }
                        });
                    } catch (final Exception e) {
                        e.printStackTrace();
                        runOnUiThread(new Runnable() {
                            @Override
                            public void run() {
                                importButton.setEnabled(true);
                                statusText.setText("Ошибка: " + e.getMessage());
                                Toast.makeText(NoMinecraftActivity.this, "Ошибка импорта APK: " + e.getMessage(), Toast.LENGTH_LONG).show();
                            }
                        });
                    }
                }
            }).start();
        }
    }

    public void learnMoreClicked(View v) {
        Intent learnmoreIntent = new Intent(Intent.ACTION_VIEW, Uri.parse(learnmoreUri));
        try {
            startActivity(learnmoreIntent);
        } catch (Exception e) {
            e.printStackTrace();
        }
    }
}
