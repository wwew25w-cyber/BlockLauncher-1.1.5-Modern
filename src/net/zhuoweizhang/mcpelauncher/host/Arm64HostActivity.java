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
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;

/**
 * ARM64 Host diagnostic & launcher screen (Stages 1 & 2).
 */
public class Arm64HostActivity extends Activity {

    private static final int REQUEST_PICK_MCPE_APK = 7101;

    private TextView statusLine;
    private TextView logConsole;
    private ScrollView logScroll;
    private Button btnImport;
    private Button btnRunTest;
    private Button btnRunStage2;
    private Button btnRunStage3;
    private Button btnLaunchMcpe;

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
        btnRunStage2 = (Button) findViewById(R.id.btn_host_run_stage2);
        btnRunStage3 = (Button) findViewById(R.id.btn_host_run_stage3);
        btnLaunchMcpe = (Button) findViewById(R.id.btn_host_launch_mcpe);

        File logDir = HostLogManager.getLogDir(this);
        NativeHostBridge.initSafe(logDir.getAbsolutePath());

        extractBundledArm32Libs();

        HostLogManager.appendJavaLog(this, "Arm64HostActivity (Stage 4) started. libblhost loaded="
                + NativeHostBridge.isLoaded()
                + (NativeHostBridge.isLoaded() ? "" : " err=" + NativeHostBridge.getLoadError()));

        refreshStatusAndConsole();
    }

    @Override
    protected void onResume() {
        super.onResume();
        refreshStatusAndConsole();
    }

    private File getBlArm32Dir() {
        File dir = new File(getFilesDir(), "bl_arm32");
        if (!dir.exists()) dir.mkdirs();
        return dir;
    }

    private void extractBundledArm32Libs() {
        File outDir = getBlArm32Dir();
        try {
            String[] names = getAssets().list("bl_arm32");
            if (names == null) return;
            byte[] buf = new byte[32768];
            for (String name : names) {
                File dst = new File(outDir, name);
                if (dst.isFile() && dst.length() > 0) continue;
                try (InputStream is = getAssets().open("bl_arm32/" + name);
                     OutputStream os = new FileOutputStream(dst)) {
                    int n;
                    while ((n = is.read(buf)) != -1) {
                        os.write(buf, 0, n);
                    }
                }
            }
        } catch (Exception e) {
            HostLogManager.appendJavaLog(this, "extractBundledArm32Libs warn: " + e);
        }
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

    public void onLaunchMcpeClick(View v) {
        if (!McpeApkManager.hasImportedApk(this)) {
            Toast.makeText(this, "Сначала выберите APK Minecraft PE 1.1.5!", Toast.LENGTH_LONG).show();
            return;
        }
        if (!NativeHostBridge.isLoaded()) {
            Toast.makeText(this, "libblhost.so не загружен!", Toast.LENGTH_LONG).show();
            return;
        }
        setButtonsEnabled(false);
        statusLine.setText("Загрузка движка MCPE 1.1.5 (~2.5 сек)...");
        final String mcpeLibDir = McpeApkManager.getImportedLibDir(this).getAbsolutePath();
        final String mcpeApkPath = McpeApkManager.getImportedApkFile(this).getAbsolutePath();
        HostLogManager.appendJavaLog(this, "User tapped Stage 4: Pre-booting McpeRuntime on background thread...");

        new Thread(new Runnable() {
            @Override
            public void run() {
                final String bootRes = NativeHostBridge.bootMcpeRuntimeSafe(
                        Arm64HostActivity.this, mcpeLibDir, mcpeApkPath);
                runOnUiThread(new Runnable() {
                    @Override
                    public void run() {
                        setButtonsEnabled(true);
                        if (!"OK".equals(bootRes)) {
                            HostLogManager.appendJavaLog(Arm64HostActivity.this,
                                    "Background bootMcpeRuntime FAILED: " + bootRes);
                            Toast.makeText(Arm64HostActivity.this,
                                    "Ошибка загрузки MCPE: " + bootRes, Toast.LENGTH_LONG).show();
                            refreshStatusAndConsole();
                            return;
                        }
                        HostLogManager.appendJavaLog(Arm64HostActivity.this,
                                "Background boot OK! Starting LauncherActivity...");
                        Intent intent = new Intent(Arm64HostActivity.this,
                                net.zhuoweizhang.mcpelauncher.ui.LauncherActivity.class);
                        startActivity(intent);
                    }
                });
            }
        }).start();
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
        setButtonsEnabled(false);
        statusLine.setText("Выполняется самотест Этапа 1 (Dynarmic JIT)...");
        final String mcpeLibDir = McpeApkManager.hasImportedApk(this)
                ? McpeApkManager.getImportedLibDir(this).getAbsolutePath()
                : "";

        new Thread(new Runnable() {
            @Override
            public void run() {
                final String result = NativeHostBridge.runSelfTestSafe(mcpeLibDir);
                HostLogManager.appendJavaLog(Arm64HostActivity.this, "Stage 1 self-test finished.");
                runOnUiThread(new Runnable() {
                    @Override
                    public void run() {
                        lastSelfTestOutput = result;
                        setButtonsEnabled(true);
                        refreshStatusAndConsole();
                    }
                });
            }
        }).start();
    }

    public void onRunStage2Click(View v) {
        setButtonsEnabled(false);
        statusLine.setText("Выполняется Этап 2: ELF32 загрузчик + FMOD + аудит MCPE...");
        final String mcpeLibDir = McpeApkManager.hasImportedApk(this)
                ? McpeApkManager.getImportedLibDir(this).getAbsolutePath()
                : "";
        final String blDir = getBlArm32Dir().getAbsolutePath();

        new Thread(new Runnable() {
            @Override
            public void run() {
                final String result = NativeHostBridge.runStage2TestSafe(mcpeLibDir, blDir);
                HostLogManager.appendJavaLog(Arm64HostActivity.this, "Stage 2 ELF+FMOD test finished.");
                runOnUiThread(new Runnable() {
                    @Override
                    public void run() {
                        lastSelfTestOutput = result;
                        setButtonsEnabled(true);
                        refreshStatusAndConsole();
                    }
                });
            }
        }).start();
    }

    public void onRunStage3Click(View v) {
        setButtonsEnabled(false);
        statusLine.setText("Выполняется Этап 3: 2046 конструкторов + JNI_OnLoad MCPE 1.1.5...");
        final String mcpeLibDir = McpeApkManager.hasImportedApk(this)
                ? McpeApkManager.getImportedLibDir(this).getAbsolutePath()
                : "";

        new Thread(new Runnable() {
            @Override
            public void run() {
                final String result = NativeHostBridge.runStage3TestSafe(mcpeLibDir);
                HostLogManager.appendJavaLog(Arm64HostActivity.this, "Stage 3 MCPE Init+JNI test finished.");
                runOnUiThread(new Runnable() {
                    @Override
                    public void run() {
                        lastSelfTestOutput = result;
                        setButtonsEnabled(true);
                        refreshStatusAndConsole();
                    }
                });
            }
        }).start();
    }

    private void setButtonsEnabled(boolean enabled) {
        btnImport.setEnabled(enabled);
        btnRunTest.setEnabled(enabled);
        btnRunStage2.setEnabled(enabled);
        btnRunStage3.setEnabled(enabled);
        if (btnLaunchMcpe != null) btnLaunchMcpe.setEnabled(enabled);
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
            setButtonsEnabled(false);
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
                                setButtonsEnabled(true);
                                Toast.makeText(Arm64HostActivity.this,
                                        "MCPE " + ver + " импортирован! Нажми 'Этап 2: ELF32 + FMOD'.",
                                        Toast.LENGTH_LONG).show();
                                refreshStatusAndConsole();
                            }
                        });
                    } catch (final Exception e) {
                        HostLogManager.appendJavaLog(Arm64HostActivity.this, "APK import error: " + e);
                        runOnUiThread(new Runnable() {
                            @Override
                            public void run() {
                                setButtonsEnabled(true);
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
