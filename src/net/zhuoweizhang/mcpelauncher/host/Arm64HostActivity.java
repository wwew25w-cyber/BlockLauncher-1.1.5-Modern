package net.zhuoweizhang.mcpelauncher.host;

import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.Process;
import android.provider.Settings;
import android.view.View;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.CompoundButton;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import net.zhuoweizhang.mcpelauncher.McpeApkManager;
import net.zhuoweizhang.mcpelauncher.R;
import net.zhuoweizhang.mcpelauncher.ScriptManager;
import net.zhuoweizhang.mcpelauncher.Utils;
import net.zhuoweizhang.mcpelauncher.ui.ManagePatchesActivity;
import net.zhuoweizhang.mcpelauncher.ui.ManageScriptsActivity;

import java.io.File;
import java.io.FileOutputStream;
import java.util.Set;

/**
 * BlockLauncher 1.1.5 Modern (ARM64 Host) main dashboard & diagnostics screen.
 */
public class Arm64HostActivity extends Activity {

    private static final int REQUEST_PICK_MCPE_APK = 7101;
    private static final int REQUEST_STORAGE_PERM = 7102;

    private TextView authorTag;
    private TextView statusLine;
    private TextView logConsole;
    private ScrollView logScroll;
    private CheckBox chkSafeMode;
    private Button btnStoragePerm;
    private Button btnLaunchMcpe;
    private Button btnManageScripts;
    private Button btnManagePatches;
    private Button btnImport;
    private Button btnInstallDemo;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        Utils.setContext(getApplicationContext());
        ScriptManager.androidContext = getApplicationContext();
        ScriptManager.loadEnabledScriptsNames(getApplicationContext());
        HostLogManager.installUncaughtExceptionHandler(this);

        setContentView(R.layout.arm64_host);
        authorTag = (TextView) findViewById(R.id.host_author_tag);
        statusLine = (TextView) findViewById(R.id.host_status_line);
        logConsole = (TextView) findViewById(R.id.host_log_console);
        logScroll = (ScrollView) findViewById(R.id.host_log_scroll);
        chkSafeMode = (CheckBox) findViewById(R.id.chk_host_safe_mode);
        btnStoragePerm = (Button) findViewById(R.id.btn_host_storage_perm);
        btnLaunchMcpe = (Button) findViewById(R.id.btn_host_launch_mcpe);
        btnManageScripts = (Button) findViewById(R.id.btn_host_manage_scripts);
        btnManagePatches = (Button) findViewById(R.id.btn_host_manage_patches);
        btnImport = (Button) findViewById(R.id.btn_host_import_apk);
        btnInstallDemo = (Button) findViewById(R.id.btn_host_install_demo_script);

        File logDir = HostLogManager.getLogDir(this);
        NativeHostBridge.initSafe(logDir.getAbsolutePath());
        bindAuthorTag();

        McpeApkManager.ensureBlArm32Extracted(this);

        boolean safeMode = Utils.getPrefs(0).getBoolean("zz_safe_mode", false);
        chkSafeMode.setChecked(safeMode);
        chkSafeMode.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
            @Override
            public void onCheckedChanged(CompoundButton buttonView, boolean isChecked) {
                Utils.getPrefs(0).edit().putBoolean("zz_safe_mode", isChecked).apply();
                refreshStatusAndConsole();
            }
        });

        HostLogManager.appendJavaLog(this, "Arm64HostActivity started. libblhost loaded="
                + NativeHostBridge.isLoaded()
                + " storageAccess=" + hasAllFilesAccess()
                + (NativeHostBridge.isLoaded() ? "" : " err=" + NativeHostBridge.getLoadError()));

        refreshStatusAndConsole();
    }

    private void bindAuthorTag() {
        if (authorTag == null) return;
        final String tag = NativeHostBridge.getAuthorTagSafe();
        final String url = NativeHostBridge.getAuthorUrlSafe();
        if (tag != null && !tag.isEmpty()) {
            authorTag.setText(tag);
            authorTag.setVisibility(View.VISIBLE);
            authorTag.setOnClickListener(new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    if (url != null && !url.isEmpty()) {
                        try {
                            startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url)));
                        } catch (Exception ignored) {
                        }
                    }
                }
            });
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        bindAuthorTag();
        if (chkSafeMode != null) {
            chkSafeMode.setChecked(Utils.getPrefs(0).getBoolean("zz_safe_mode", false));
        }
        refreshStatusAndConsole();
    }

    private boolean hasAllFilesAccess() {
        if (Build.VERSION.SDK_INT >= 30) {
            return Environment.isExternalStorageManager();
        }
        return checkSelfPermission(android.Manifest.permission.WRITE_EXTERNAL_STORAGE)
                == PackageManager.PERMISSION_GRANTED;
    }

    public void onRequestStoragePermClick(View v) {
        if (Build.VERSION.SDK_INT >= 30) {
            try {
                Intent intent = new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION);
                intent.setData(Uri.parse("package:" + getPackageName()));
                startActivity(intent);
            } catch (Exception e) {
                try {
                    startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
                } catch (Exception e2) {
                    Toast.makeText(this, "Откройте настройки вручную: Разрешения -> Файлы", Toast.LENGTH_LONG).show();
                }
            }
        } else {
            requestPermissions(new String[]{
                    android.Manifest.permission.READ_EXTERNAL_STORAGE,
                    android.Manifest.permission.WRITE_EXTERNAL_STORAGE
            }, REQUEST_STORAGE_PERM);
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

        Set<String> scripts = Utils.getEnabledScripts();
        Set<String> patches = Utils.getEnabledPatches();
        int scriptCount = scripts != null ? scripts.size() : 0;
        int patchCount = patches != null ? patches.size() : 0;
        boolean safeMode = Utils.getPrefs(0).getBoolean("zz_safe_mode", false);
        boolean hasStorage = hasAllFilesAccess();

        if (btnStoragePerm != null) {
            btnStoragePerm.setVisibility(hasStorage ? View.GONE : View.VISIBLE);
        }

        String hostStatus = NativeHostBridge.isLoaded() ? "libblhost: OK (arm64)" : "libblhost: ОШИБКА";
        statusLine.setText(Build.MODEL + " | " + (Process.is64Bit() ? "arm64" : "arm32")
                + " | " + hostStatus
                + "\n" + apkStatus
                + " | Скрипты: " + scriptCount + " | Патчи: " + patchCount
                + " | /sdcard: " + (hasStorage ? "OK" : "нет")
                + (safeMode ? " [SAFE MODE]" : ""));

        String report = HostLogManager.buildFullReport(this, "");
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
        if (authorTag == null || authorTag.getVisibility() != View.VISIBLE
                || !NativeHostBridge.verifyAuthorTagSafe(String.valueOf(authorTag.getText()))) {
            bindAuthorTag();
            Toast.makeText(this, "Ошибка проверки целостности приложения!", Toast.LENGTH_LONG).show();
            return;
        }
        setButtonsEnabled(false);
        final boolean safeMode = Utils.getPrefs(0).getBoolean("zz_safe_mode", false);
        statusLine.setText(safeMode
                ? "Запуск MCPE 1.1.5 (Безопасный режим)..."
                : "Загрузка BlockLauncher + MCPE 1.1.5 (~3 сек)...");
        final String mcpeLibDir = McpeApkManager.getImportedLibDir(this).getAbsolutePath();
        final String mcpeApkPath = McpeApkManager.getImportedApkFile(this).getAbsolutePath();
        HostLogManager.appendJavaLog(this, "User tapped Launch BlockLauncher (safeMode=" + safeMode + ")...");

        new Thread(new Runnable() {
            @Override
            public void run() {
                File blDir = McpeApkManager.ensureBlArm32Extracted(Arm64HostActivity.this);
                String patchedSo = McpeApkManager.preparePatchedLibMinecraft(Arm64HostActivity.this, safeMode);
                final String bootRes = NativeHostBridge.bootMcpeRuntimeSafe(
                        Arm64HostActivity.this,
                        mcpeLibDir,
                        mcpeApkPath,
                        patchedSo,
                        blDir.getAbsolutePath(),
                        !safeMode);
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
                                "Background boot OK (blLoaded=" + NativeHostBridge.isBlLoadedSafe()
                                        + ")! Starting LauncherActivity...");
                        Intent intent = new Intent(Arm64HostActivity.this,
                                net.zhuoweizhang.mcpelauncher.ui.LauncherActivity.class);
                        startActivity(intent);
                    }
                });
            }
        }).start();
    }

    public void onManageScriptsClick(View v) {
        Intent intent = new Intent(this, ManageScriptsActivity.class);
        startActivity(intent);
    }

    public void onManagePatchesClick(View v) {
        Intent intent = new Intent(this, ManagePatchesActivity.class);
        intent.putExtra("prePatchConfigure", true);
        startActivity(intent);
    }

    public void onInstallDemoScriptClick(View v) {
        try {
            File scriptsDir = getDir(ScriptManager.SCRIPTS_DIR, 0);
            if (!scriptsDir.exists()) scriptsDir.mkdirs();
            File demo = new File(scriptsDir, "bl_arm64_test.js");
            String js = "// BlockLauncher 1.1.5 ARM64 Test Script\n"
                    + "var blWelcomeTicks = -1;\n"
                    + "function newLevel() {\n"
                    + "    blWelcomeTicks = 30;\n"
                    + "}\n"
                    + "function modTick() {\n"
                    + "    if (blWelcomeTicks > 0) {\n"
                    + "        blWelcomeTicks--;\n"
                    + "    } else if (blWelcomeTicks == 0) {\n"
                    + "        blWelcomeTicks = -1;\n"
                    + "        clientMessage(\"\\u00a7a[BlockLauncher ARM64] ModPE JS работает!\");\n"
                    + "        clientMessage(\"\\u00a7eТапни по блоку или напиши /sword в чате\");\n"
                    + "        ModPE.showTipMessage(\"\\u00a7a[BlockLauncher ARM64] ModPE JS работает!\");\n"
                    + "    }\n"
                    + "}\n"
                    + "function useItem(x, y, z, itemId, blockId, side) {\n"
                    + "    ModPE.showTipMessage(\"\\u00a7bБлок ID=\" + blockId + \" (\" + x + \",\" + y + \",\" + z + \")\");\n"
                    + "}\n"
                    + "function procCmd(cmd) {\n"
                    + "    if (cmd == \"sword\") {\n"
                    + "        Player.addItemInventory(276, 1, 0);\n"
                    + "        clientMessage(\"\\u00a7aВыдан алмазный меч (ID 276)!\");\n"
                    + "    }\n"
                    + "}\n";
            try (FileOutputStream fos = new FileOutputStream(demo)) {
                fos.write(js.getBytes("UTF-8"));
            }
            if (ScriptManager.scriptingInitialized) {
                ScriptManager.setEnabled(demo, true);
            } else {
                ScriptManager.setEnabledWithoutLoad(demo, true);
            }
            HostLogManager.appendJavaLog(this, "Installed & enabled demo ModPE script: " + demo.getAbsolutePath());
            Toast.makeText(this, "Тест-скрипт bl_arm64_test.js добавлен и включён!", Toast.LENGTH_LONG).show();
            refreshStatusAndConsole();
        } catch (Throwable t) {
            HostLogManager.appendJavaLog(this, "Install demo script ERROR: " + t);
            Toast.makeText(this, "Ошибка создания тест-скрипта: " + t.getMessage(), Toast.LENGTH_LONG).show();
        }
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

    public void onCopyLogClick(View v) {
        String text = HostLogManager.buildFullReport(this, "");
        ClipboardManager cm = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
        if (cm != null) {
            cm.setPrimaryClip(ClipData.newPlainText("BlockLauncher ARM64 Log", text));
            Toast.makeText(this, "Полный лог скопирован в буфер обмена!", Toast.LENGTH_SHORT).show();
        }
    }

    public void onClearLogClick(View v) {
        HostLogManager.clearLogs(this);
        HostLogManager.appendJavaLog(this, "Logs cleared.");
        refreshStatusAndConsole();
        Toast.makeText(this, "Логи очищены.", Toast.LENGTH_SHORT).show();
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == REQUEST_PICK_MCPE_APK && resultCode == RESULT_OK && data != null && data.getData() != null) {
            final Uri uri = data.getData();
            setButtonsEnabled(false);
            statusLine.setText("Импорт APK и распаковка 32-bit библиотек...");
            HostLogManager.appendJavaLog(this, "Importing APK from URI: " + uri);
            new Thread(new Runnable() {
                @Override
                public void run() {
                    try {
                        final PackageInfo info = McpeApkManager.importApkFromUri(Arm64HostActivity.this, uri);
                        final String ver = (info != null && info.versionName != null) ? info.versionName : "unknown";
                        HostLogManager.appendJavaLog(Arm64HostActivity.this, "Imported MCPE APK successfully: " + ver);
                        runOnUiThread(new Runnable() {
                            @Override
                            public void run() {
                                setButtonsEnabled(true);
                                Toast.makeText(Arm64HostActivity.this,
                                        "MCPE " + ver + " импортирован!", Toast.LENGTH_LONG).show();
                                refreshStatusAndConsole();
                            }
                        });
                    } catch (final Exception e) {
                        HostLogManager.appendJavaLog(Arm64HostActivity.this, "APK import FAILED: " + e);
                        runOnUiThread(new Runnable() {
                            @Override
                            public void run() {
                                setButtonsEnabled(true);
                                Toast.makeText(Arm64HostActivity.this,
                                        "Ошибка импорта: " + e.getMessage(), Toast.LENGTH_LONG).show();
                                refreshStatusAndConsole();
                            }
                        });
                    }
                }
            }).start();
        }
    }

    private void setButtonsEnabled(boolean enabled) {
        btnLaunchMcpe.setEnabled(enabled);
        btnManageScripts.setEnabled(enabled);
        btnManagePatches.setEnabled(enabled);
        btnImport.setEnabled(enabled);
        btnInstallDemo.setEnabled(enabled);
        chkSafeMode.setEnabled(enabled);
    }
}
