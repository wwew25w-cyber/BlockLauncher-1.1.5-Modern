package net.zhuoweizhang.mcpelauncher.host;

import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Process;
import android.view.View;
import android.widget.Button;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import net.zhuoweizhang.mcpelauncher.McpeApkManager;
import net.zhuoweizhang.mcpelauncher.R;
import net.zhuoweizhang.mcpelauncher.Utils;

import java.io.File;

/**
 * Stage 1 ARM64 Host entry screen.
 * Verifies arm64-v8a installation, Dynarmic A32 JIT execution, SVC thunking,
 * MCPE 1.1.5 APK sandbox import, and provides one-tap crash/diagnostic log copying.
 */
public class Arm64HostActivity extends Activity {

    private static final int REQUEST_PICK_MCPE_APK = 7101;

    private TextView statusLine;
    private TextView logConsole;
    private ScrollView logScroll;
    private Button btnImport;
    private Button btnRunTest;

    private String lastSelfTestOutput = "";

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        Utils.setContext(getApplicationContext());
        HostLogManager.installUncaughtExceptionHandler(this);

        setContentView(R.layout.arm64_host);
        statusLine = (TextView) findViewById(R.id.host_status_line);
        logConsole = (TextView) findViewById(R.id.host_log_console);
        logScroll = (ScrollView) findViewById(R.id.host_log_scroll);
        btnImport = (Button) findViewById(R.id.btn_host_import_apk);
        btnRunTest = (Button) findViewById(R.id.btn_host_run_test);

        File logDir = HostLogManager.getLogDir(this);
        NativeHostBridge.initSafe(logDir.getAbsolutePath());

        HostLogManager.appendJavaLog(this, "Arm64HostActivity started. libblhost loaded="
                + NativeHostBridge.isLoaded()
                + (NativeHostBridge.isLoaded() ? "" : " err=" + NativeHostBridge.getLoadError()));

        refreshStatusAndConsole();
    }

    private void refreshStatusAndConsole() {
        boolean hasApk = McpeApkManager.hasImportedApk(this);
        String apkStatus;
        if (hasApk) {
            PackageInfo info = McpeApkManager.getImportedPackageInfo(this);
            String ver = (info != null && info.versionName != null) ? info.versionName : "1.1.5";
            apkStatus = "MCPE APK: импортирован (" + ver + ")";
        } else {
            apkStatus = "MCPE APK: не выбран";
        }

        String hostStatus = NativeHostBridge.isLoaded() ? "libblhost: OK (64-bit)" : "libblhost: ОШИБКА";
        statusLine.setText(Build.MODEL + " | " + (Process.is64Bit() ? "arm64" : "arm32")
                + " | " + hostStatus + "\n" + apkStatus);

        String report = HostLogManager.buildFullReport(this, lastSelfTestOutput);
        logConsole.setText(report);
        logScroll.post(new Runnable() {
            @Override
            public void run() {
                logScroll.fullScroll(View.FOCUS_DOWN);
            }
        });
    }

    public void onImportApkClick(View v) {
        Intent picker = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        picker.addCategory(Intent.CATEGORY_OPENABLE);
        picker.setType("*/*");
        try {
            startActivityForResult(picker, REQUEST_PICK_MCPE_APK);
        } catch (Exception e) {
            HostLogManager.appendJavaLog(this, "SAF picker failed: " + e);
            Toast.makeText(this, "Не удалось открыть выбор файла: " + e.getMessage(), Toast.LENGTH_LONG).show();
            refreshStatusAndConsole();
        }
    }

    public void onRunSelfTestClick(View v) {
        btnRunTest.setEnabled(false);
        statusLine.setText("Выполняется самотест Dynarmic ARM32 JIT...");
        final String mcpeLibDir = McpeApkManager.hasImportedApk(this)
                ? McpeApkManager.getImportedLibDir(this).getAbsolutePath()
                : "";

        new Thread(new Runnable() {
            @Override
            public void run() {
                final String result = NativeHostBridge.runSelfTestSafe(mcpeLibDir);
                HostLogManager.appendJavaLog(Arm64HostActivity.this, "Self-test finished.");
                runOnUiThread(new Runnable() {
                    @Override
                    public void run() {
                        lastSelfTestOutput = result;
                        btnRunTest.setEnabled(true);
                        refreshStatusAndConsole();
                    }
                });
            }
        }).start();
    }

    public void onCopyLogClick(View v) {
        String full = HostLogManager.buildFullReport(this, lastSelfTestOutput);
        ClipboardManager cm = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
        if (cm != null) {
            cm.setPrimaryClip(ClipData.newPlainText("BlockLauncher ARM64 Host Log", full));
            Toast.makeText(this, "Лог скопирован! Вставь его в чат.", Toast.LENGTH_SHORT).show();
        }
    }

    public void onClearLogClick(View v) {
        HostLogManager.clearLogs(this);
        lastSelfTestOutput = "";
        HostLogManager.appendJavaLog(this, "Logs cleared.");
        refreshStatusAndConsole();
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == REQUEST_PICK_MCPE_APK && resultCode == RESULT_OK
                && data != null && data.getData() != null) {
            final Uri apkUri = data.getData();
            btnImport.setEnabled(false);
            statusLine.setText("Распаковка MCPE 1.1.5 APK... Подождите.");
            HostLogManager.appendJavaLog(this, "Importing APK from URI: " + apkUri);

            new Thread(new Runnable() {
                @Override
                public void run() {
                    try {
                        final PackageInfo info = McpeApkManager.importApkFromUri(Arm64HostActivity.this, apkUri);
                        final String ver = (info != null && info.versionName != null) ? info.versionName : "1.1.5";
                        HostLogManager.appendJavaLog(Arm64HostActivity.this, "Imported MCPE APK successfully: " + ver);
                        runOnUiThread(new Runnable() {
                            @Override
                            public void run() {
                                btnImport.setEnabled(true);
                                Toast.makeText(Arm64HostActivity.this,
                                        "MCPE " + ver + " импортирован! Нажми 'Тест ARM32 JIT'.",
                                        Toast.LENGTH_LONG).show();
                                refreshStatusAndConsole();
                            }
                        });
                    } catch (final Exception e) {
                        HostLogManager.appendJavaLog(Arm64HostActivity.this, "APK import error: " + e);
                        runOnUiThread(new Runnable() {
                            @Override
                            public void run() {
                                btnImport.setEnabled(true);
                                Toast.makeText(Arm64HostActivity.this,
                                        "Ошибка импорта: " + e.getMessage(),
                                        Toast.LENGTH_LONG).show();
                                refreshStatusAndConsole();
                            }
                        });
                    }
                }
            }).start();
        }
    }
}
