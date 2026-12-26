package net.zhuoweizhang.mcpelauncher.host;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.DialogInterface;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.provider.Settings;
import android.view.View;
import android.view.Window;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import com.wew.client.PvpConfig;
import com.wew.client.PvpTheme;
import com.wew.client.WewMcpeThemePatcher;

import net.zhuoweizhang.mcpelauncher.McpeApkManager;
import net.zhuoweizhang.mcpelauncher.R;
import net.zhuoweizhang.mcpelauncher.ScriptManager;
import net.zhuoweizhang.mcpelauncher.Utils;
import net.zhuoweizhang.mcpelauncher.ui.ManagePatchesActivity;
import net.zhuoweizhang.mcpelauncher.ui.ManageScriptsActivity;
import net.zhuoweizhang.mcpelauncher.ui.ManageTexturepacksActivity;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.Set;

/**
 * WEW CLIENT (MCPE 1.1.5 ARM64 PvP Edition) portrait launcher home screen (Variant C).
 */
public class Arm64HostActivity extends Activity {

    private static final int REQUEST_PICK_MCPE_APK = 7101;
    private static final int REQUEST_STORAGE_PERM = 7102;
    private static final int REQUEST_EXPORT_PROFILE = 7103;
    private static final int REQUEST_IMPORT_PROFILE = 7104;

    private PvpConfig pvpConfig;

    private View homeRoot;
    private View heroBanner;
    private TextView hostTitle;
    private TextView authorTag;
    private View btnLaunchMcpe;
    private ImageView iconPlay;
    private TextView playTitle;
    private TextView statusLine;

    private View cardProfiles;
    private View cardTextures;
    private View cardScripts;
    private View cardPatches;
    private ImageView iconProfiles;
    private ImageView iconTextures;
    private ImageView iconScripts;
    private ImageView iconPatches;
    private TextView txtProfileSub;
    private TextView txtTexturesSub;
    private TextView txtScriptsSub;
    private TextView txtPatchesSub;

    private TextView chipJit;
    private TextView chipMode;
    private TextView chipStorage;
    private TextView btnStoragePerm;

    private TextView btnImport;
    private TextView btnLogs;
    private ImageView btnSettings;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        Utils.setContext(getApplicationContext());
        ScriptManager.androidContext = getApplicationContext();
        ScriptManager.loadEnabledScriptsNames(getApplicationContext());
        HostLogManager.installUncaughtExceptionHandler(this);
        pvpConfig = new PvpConfig(this);
        PvpTheme.applyTheme(pvpConfig.getThemeIndex());

        setContentView(R.layout.wew_home);

        homeRoot = findViewById(R.id.wew_home_root);
        heroBanner = findViewById(R.id.wew_hero_banner);
        hostTitle = (TextView) findViewById(R.id.host_title);
        authorTag = (TextView) findViewById(R.id.host_author_tag);
        btnLaunchMcpe = findViewById(R.id.btn_host_launch_mcpe);
        iconPlay = (ImageView) findViewById(R.id.icon_wew_play);
        playTitle = (TextView) findViewById(R.id.wew_play_title);
        statusLine = (TextView) findViewById(R.id.host_status_line);

        cardProfiles = findViewById(R.id.card_pvp_profiles);
        cardTextures = findViewById(R.id.card_texture_packs);
        cardScripts = findViewById(R.id.btn_host_manage_scripts);
        cardPatches = findViewById(R.id.btn_host_manage_patches);
        iconProfiles = (ImageView) findViewById(R.id.icon_card_profiles);
        iconTextures = (ImageView) findViewById(R.id.icon_card_textures);
        iconScripts = (ImageView) findViewById(R.id.icon_card_scripts);
        iconPatches = (ImageView) findViewById(R.id.icon_card_patches);
        txtProfileSub = (TextView) findViewById(R.id.txt_card_profile_sub);
        txtTexturesSub = (TextView) findViewById(R.id.txt_card_textures_sub);
        txtScriptsSub = (TextView) findViewById(R.id.txt_card_scripts_sub);
        txtPatchesSub = (TextView) findViewById(R.id.txt_card_patches_sub);

        chipJit = (TextView) findViewById(R.id.chip_jit_status);
        chipMode = (TextView) findViewById(R.id.chip_mode_status);
        chipStorage = (TextView) findViewById(R.id.chip_storage_status);
        btnStoragePerm = (TextView) findViewById(R.id.btn_host_storage_perm);

        btnImport = (TextView) findViewById(R.id.btn_host_import_apk);
        btnLogs = (TextView) findViewById(R.id.btn_host_open_logs);
        btnSettings = (ImageView) findViewById(R.id.btn_host_settings);

        applyThemeDrawables();

        File logDir = HostLogManager.getLogDir(this);
        NativeHostBridge.initSafe(logDir.getAbsolutePath());
        bindAuthorTag();

        McpeApkManager.ensureBlArm32Extracted(this);

        HostLogManager.appendJavaLog(this, "WEW CLIENT started. libblhost loaded="
                + NativeHostBridge.isLoaded()
                + " profile=" + pvpConfig.getActiveProfile()
                + " theme=" + PvpConfig.THEME_NAMES[pvpConfig.getThemeIndex()]
                + " wewUi=" + pvpConfig.isWewMcpeUiEnabled()
                + " storageAccess=" + hasAllFilesAccess()
                + (NativeHostBridge.isLoaded() ? "" : " err=" + NativeHostBridge.getLoadError()));

        refreshDashboard();
    }

    private void applyThemeDrawables() {
        PvpTheme.applyTheme(pvpConfig.getThemeIndex());
        Window w = getWindow();
        if (w != null && Build.VERSION.SDK_INT >= 21) {
            w.setStatusBarColor(PvpTheme.BG_SCREEN);
            w.setNavigationBarColor(PvpTheme.BG_SCREEN);
        }
        if (homeRoot != null) homeRoot.setBackgroundColor(PvpTheme.BG_SCREEN);
        heroBanner.setBackground(PvpTheme.makeHeroBannerBg(this));
        if (hostTitle != null) hostTitle.setTextColor(PvpTheme.ACCENT_CYAN);
        authorTag.setTextColor(PvpTheme.ACCENT_SOFT);
        authorTag.setBackground(PvpTheme.makeRoundedBg(
                this, PvpTheme.BG_CARD_ALT, PvpTheme.BORDER_MODAL, 16, 1f));
        cardProfiles.setBackground(PvpTheme.makeCardBg(this, false));
        cardTextures.setBackground(PvpTheme.makeCardBg(this, false));
        cardScripts.setBackground(PvpTheme.makeCardBg(this, false));
        cardPatches.setBackground(PvpTheme.makeCardBg(this, false));
        if (iconPlay != null) iconPlay.setColorFilter(PvpTheme.PLAY_TEXT);
        if (iconProfiles != null) iconProfiles.setColorFilter(PvpTheme.ACCENT_CYAN);
        if (iconTextures != null) iconTextures.setColorFilter(PvpTheme.ACCENT_SOFT);
        if (iconScripts != null) iconScripts.setColorFilter(PvpTheme.ACCENT_CYAN);
        if (iconPatches != null) iconPatches.setColorFilter(PvpTheme.ACCENT_SOFT);
        if (btnSettings != null) btnSettings.setColorFilter(PvpTheme.TEXT_PRIMARY);

        btnStoragePerm.setBackground(PvpTheme.makeRoundedBg(
                this, Color.parseColor("#5592400E"), PvpTheme.ACCENT_AMBER, 12, 1f));
        btnImport.setBackground(PvpTheme.makeCardBg(this, false));
        btnLogs.setBackground(PvpTheme.makeCardBg(this, false));
        btnSettings.setBackground(PvpTheme.makeCardBg(this, false));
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
        applyThemeDrawables();
        bindAuthorTag();
        refreshDashboard();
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

    private void refreshDashboard() {
        boolean hasApk = McpeApkManager.hasImportedApk(this);
        boolean blReady = NativeHostBridge.isLoaded();
        boolean safeMode = Utils.getPrefs(0).getBoolean("zz_safe_mode", false);
        boolean hasStorage = hasAllFilesAccess();

        btnLaunchMcpe.setBackground(PvpTheme.makePlayButtonBg(this, hasApk && blReady));
        if (hasApk) {
            PackageInfo info = McpeApkManager.getImportedPackageInfo(this);
            String ver = (info != null && info.versionName != null) ? info.versionName : "1.1.5";
            if (iconPlay != null) {
                iconPlay.setVisibility(View.VISIBLE);
                iconPlay.setColorFilter(PvpTheme.PLAY_TEXT);
            }
            playTitle.setText("PLAY / ЗАПУСТИТЬ");
            playTitle.setTextColor(PvpTheme.PLAY_TEXT);
            statusLine.setText("● MCPE " + ver + " Ready" + (safeMode ? " [SAFE MODE]" : ""));
            statusLine.setTextColor(PvpTheme.PLAY_SUBTEXT);
        } else {
            if (iconPlay != null) iconPlay.setVisibility(View.GONE);
            playTitle.setText("ВЫБЕРИТЕ APK MCPE 1.1.5");
            playTitle.setTextColor(PvpTheme.TEXT_PRIMARY);
            statusLine.setText("Нажмите «Выбрать APK» внизу экрана");
            statusLine.setTextColor(PvpTheme.TEXT_SECONDARY);
        }

        Set<String> scripts = Utils.getEnabledScripts();
        Set<String> patches = Utils.getEnabledPatches();
        int scriptCount = scripts != null ? scripts.size() : 0;
        int patchCount = patches != null ? patches.size() : 0;

        txtProfileSub.setText("(" + pvpConfig.getActiveProfile() + ")");
        txtScriptsSub.setText("(" + scriptCount + ")");
        txtPatchesSub.setText("(" + patchCount + ")");
        txtTexturesSub.setText(Utils.getPrefs(0).getBoolean("zz_texture_pack_enable", false) ? "Включён" : "PvP Packs");

        chipJit.setBackground(PvpTheme.makeRoundedBg(
                this, PvpTheme.BG_CARD, blReady ? Color.parseColor("#6622C55E") : PvpTheme.ACCENT_RED, 14, 1f));
        chipJit.setText(blReady ? "● ARM64 JIT" : "● JIT ERR");
        chipJit.setTextColor(blReady ? Color.parseColor("#86EFAC") : Color.parseColor("#FCA5A5"));

        chipMode.setBackground(PvpTheme.makeRoundedBg(
                this, PvpTheme.BG_CARD, safeMode ? PvpTheme.ACCENT_AMBER : PvpTheme.BORDER_HUD, 14, 1f));
        chipMode.setText(safeMode ? "● SAFE MODE" : (pvpConfig.isWewMcpeUiEnabled() ? "● Crimson UI" : "● PvP HUD"));
        chipMode.setTextColor(safeMode ? Color.parseColor("#FDE68A") : PvpTheme.ACCENT_SOFT);

        chipStorage.setBackground(PvpTheme.makeRoundedBg(
                this, PvpTheme.BG_CARD, hasStorage ? PvpTheme.BORDER_HUD : PvpTheme.ACCENT_AMBER, 14, 1f));
        chipStorage.setText(hasStorage ? "● /sdcard OK" : "● /sdcard нет");
        chipStorage.setTextColor(hasStorage ? PvpTheme.ACCENT_SOFT : Color.parseColor("#FDE68A"));

        btnStoragePerm.setVisibility(hasStorage ? View.GONE : View.VISIBLE);
    }

    public void onLaunchMcpeClick(View v) {
        if (!McpeApkManager.hasImportedApk(this)) {
            onImportApkClick(v);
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
        final boolean wewUiOn = pvpConfig.isWewMcpeUiEnabled();
        final int themeIdx = pvpConfig.getThemeIndex();
        playTitle.setText("ЗАГРУЗКА WEW CLIENT...");
        statusLine.setText(safeMode
                ? "Запуск MCPE 1.1.5 (Безопасный режим)..."
                : "Подготовка ARM64 JIT + WEW UI (~3 сек)...");
        final String mcpeLibDir = McpeApkManager.getImportedLibDir(this).getAbsolutePath();
        final String mcpeApkPath = McpeApkManager.getImportedApkFile(this).getAbsolutePath();
        HostLogManager.appendJavaLog(this, "User tapped PLAY WEW CLIENT (profile="
                + pvpConfig.getActiveProfile() + ", theme=" + PvpConfig.THEME_NAMES[themeIdx]
                + ", wewUi=" + wewUiOn + ", safeMode=" + safeMode + ")...");

        new Thread(new Runnable() {
            @Override
            public void run() {
                if (wewUiOn) {
                    WewMcpeThemePatcher.ensureCacheReady(Arm64HostActivity.this, themeIdx);
                }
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
                            refreshDashboard();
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

    public void onSelectProfileClick(View v) {
        final String current = pvpConfig.getActiveProfile();
        int checked = 0;
        for (int i = 0; i < PvpConfig.PROFILES.length; i++) {
            if (PvpConfig.PROFILES[i].equals(current)) {
                checked = i;
                break;
            }
        }
        new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle("PvP Профили (" + current + ")")
                .setSingleChoiceItems(PvpConfig.PROFILES, checked, new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface dialog, int which) {
                        pvpConfig.setActiveProfile(PvpConfig.PROFILES[which]);
                        Toast.makeText(Arm64HostActivity.this,
                                "Профиль: " + PvpConfig.PROFILES[which], Toast.LENGTH_SHORT).show();
                        refreshDashboard();
                        dialog.dismiss();
                    }
                })
                .setPositiveButton("Экспорт (.json)", new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface dialog, int which) {
                        startExportProfile();
                    }
                })
                .setNeutralButton("Импорт (.json)", new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface dialog, int which) {
                        startImportProfile();
                    }
                })
                .setNegativeButton("Закрыть", null)
                .show();
    }

    private void startExportProfile() {
        Intent intent = new Intent(Intent.ACTION_CREATE_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("application/json");
        intent.putExtra(Intent.EXTRA_TITLE, "wew_profile_" + pvpConfig.getActiveProfile() + ".json");
        try {
            startActivityForResult(intent, REQUEST_EXPORT_PROFILE);
        } catch (Exception e) {
            Toast.makeText(this, "Не удалось открыть сохранение: " + e.getMessage(), Toast.LENGTH_LONG).show();
        }
    }

    private void startImportProfile() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        try {
            startActivityForResult(intent, REQUEST_IMPORT_PROFILE);
        } catch (Exception e) {
            Toast.makeText(this, "Не удалось открыть выбор файла: " + e.getMessage(), Toast.LENGTH_LONG).show();
        }
    }

    public void onManageTexturesClick(View v) {
        try {
            startActivity(new Intent(this, ManageTexturepacksActivity.class));
        } catch (Exception e) {
            Toast.makeText(this, "Ошибка открытия текстурпаков: " + e.getMessage(), Toast.LENGTH_SHORT).show();
        }
    }

    public void onManageScriptsClick(View v) {
        startActivity(new Intent(this, ManageScriptsActivity.class));
    }

    public void onManagePatchesClick(View v) {
        Intent intent = new Intent(this, ManagePatchesActivity.class);
        intent.putExtra("prePatchConfigure", true);
        startActivity(intent);
    }

    public void onOpenLogsClick(View v) {
        final String report = HostLogManager.buildFullReport(this, "");
        ScrollView sv = new ScrollView(this);
        sv.setBackgroundColor(Color.parseColor("#0D1117"));
        int p = PvpTheme.dp(this, 12);
        sv.setPadding(p, p, p, p);
        TextView tv = new TextView(this);
        tv.setText(report);
        tv.setTextColor(Color.parseColor("#E2E8F0"));
        tv.setTextSize(10.5f);
        tv.setTypeface(android.graphics.Typeface.MONOSPACE);
        tv.setTextIsSelectable(true);
        sv.addView(tv);

        new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle("WEW CLIENT — Диагностика и логи")
                .setView(sv)
                .setPositiveButton("Скопировать лог", new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface dialog, int which) {
                        ClipboardManager cm = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
                        if (cm != null) {
                            cm.setPrimaryClip(ClipData.newPlainText("WEW CLIENT Log", report));
                            Toast.makeText(Arm64HostActivity.this,
                                    "Полный лог скопирован!", Toast.LENGTH_SHORT).show();
                        }
                    }
                })
                .setNeutralButton("Очистить", new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface dialog, int which) {
                        HostLogManager.clearLogs(Arm64HostActivity.this);
                        Toast.makeText(Arm64HostActivity.this, "Логи очищены", Toast.LENGTH_SHORT).show();
                    }
                })
                .setNegativeButton("Закрыть", null)
                .show();
    }

    public void onQuickSettingsClick(View v) {
        final boolean safeMode = Utils.getPrefs(0).getBoolean("zz_safe_mode", false);
        final boolean wewUi = pvpConfig.isWewMcpeUiEnabled();
        final boolean antiJump = pvpConfig.isCameraAntiJumpEnabled();
        final String themeName = PvpConfig.THEME_NAMES[pvpConfig.getThemeIndex()];
        String[] items = new String[]{
                "Тема клиента: " + themeName + " (сменить)",
                "WEW Crimson UI в Minecraft: " + (wewUi ? "ВКЛ" : "ВЫКЛ"),
                "Anti-Jump камеры (плавный поворот): " + (antiJump ? "ВКЛ" : "ВЫКЛ"),
                safeMode ? "Выключить Безопасный режим" : "Включить Безопасный режим (без модов)",
                "Установить тест-скрипт ModPE (bl_arm64_test.js)",
                "Сбросить позиции HUD (профиль " + pvpConfig.getActiveProfile() + ")",
                "Выдать доступ к /sdcard"
        };
        new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle("Настройки WEW CLIENT")
                .setItems(items, new DialogInterface.OnClickListener() {
                    @Override
                    public void onClick(DialogInterface dialog, int which) {
                        if (which == 0) {
                            int next = (pvpConfig.getThemeIndex() + 1) % PvpConfig.THEME_NAMES.length;
                            pvpConfig.setThemeIndex(next);
                            applyThemeDrawables();
                            refreshDashboard();
                            Toast.makeText(Arm64HostActivity.this,
                                    "Тема: " + PvpConfig.THEME_NAMES[next], Toast.LENGTH_SHORT).show();
                        } else if (which == 1) {
                            pvpConfig.setWewMcpeUiEnabled(!wewUi);
                            NativeHostBridge.setWewMcpeUiEnabledSafe(!wewUi);
                            refreshDashboard();
                            Toast.makeText(Arm64HostActivity.this,
                                    "WEW UI в Minecraft: " + (!wewUi ? "ВКЛ" : "ВЫКЛ"), Toast.LENGTH_SHORT).show();
                        } else if (which == 2) {
                            pvpConfig.setCameraAntiJumpEnabled(!antiJump);
                            NativeHostBridge.setCameraAntiJumpSafe(!antiJump);
                            Toast.makeText(Arm64HostActivity.this,
                                    "Anti-Jump камеры: " + (!antiJump ? "ВКЛ" : "ВЫКЛ"), Toast.LENGTH_SHORT).show();
                        } else if (which == 3) {
                            Utils.getPrefs(0).edit().putBoolean("zz_safe_mode", !safeMode).apply();
                            refreshDashboard();
                        } else if (which == 4) {
                            installDemoScript();
                        } else if (which == 5) {
                            pvpConfig.resetPositions();
                            Toast.makeText(Arm64HostActivity.this,
                                    "Позиции HUD сброшены!", Toast.LENGTH_SHORT).show();
                        } else if (which == 6) {
                            onRequestStoragePermClick(null);
                        }
                    }
                })
                .setNegativeButton("Закрыть", null)
                .show();
    }

    private void installDemoScript() {
        try {
            File scriptsDir = getDir(ScriptManager.SCRIPTS_DIR, 0);
            if (!scriptsDir.exists()) scriptsDir.mkdirs();
            File demo = new File(scriptsDir, "bl_arm64_test.js");
            String js = "// WEW CLIENT ModPE Test Script\n"
                    + "var blWelcomeTicks = -1;\n"
                    + "function newLevel() { blWelcomeTicks = 30; }\n"
                    + "function modTick() {\n"
                    + "    if (blWelcomeTicks > 0) { blWelcomeTicks--; }\n"
                    + "    else if (blWelcomeTicks == 0) {\n"
                    + "        blWelcomeTicks = -1;\n"
                    + "        clientMessage(\"\\u00a7b[WEW CLIENT] \\u00a7aModPE JS активен!\");\n"
                    + "        ModPE.showTipMessage(\"\\u00a7bWEW CLIENT \\u00a7f| \\u00a7aModPE OK\");\n"
                    + "    }\n"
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
            Toast.makeText(this, "Тест-скрипт добавлен и включён!", Toast.LENGTH_SHORT).show();
            refreshDashboard();
        } catch (Throwable t) {
            Toast.makeText(this, "Ошибка: " + t.getMessage(), Toast.LENGTH_LONG).show();
        }
    }

    public void onImportApkClick(View v) {
        Intent picker = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        picker.addCategory(Intent.CATEGORY_OPENABLE);
        picker.setType("*/*");
        try {
            startActivityForResult(picker, REQUEST_PICK_MCPE_APK);
        } catch (Exception e) {
            Toast.makeText(this, "Не удалось открыть выбор файла: " + e.getMessage(), Toast.LENGTH_LONG).show();
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == REQUEST_PICK_MCPE_APK && resultCode == RESULT_OK && data != null && data.getData() != null) {
            final Uri uri = data.getData();
            setButtonsEnabled(false);
            playTitle.setText("ИМПОРТ APK...");
            statusLine.setText("Распаковка библиотек MCPE 1.1.5...");
            HostLogManager.appendJavaLog(this, "Importing APK from URI: " + uri);
            new Thread(new Runnable() {
                @Override
                public void run() {
                    try {
                        final PackageInfo info = McpeApkManager.importApkFromUri(Arm64HostActivity.this, uri);
                        final String ver = (info != null && info.versionName != null) ? info.versionName : "1.1.5";
                        HostLogManager.appendJavaLog(Arm64HostActivity.this, "Imported MCPE APK successfully: " + ver);
                        runOnUiThread(new Runnable() {
                            @Override
                            public void run() {
                                setButtonsEnabled(true);
                                Toast.makeText(Arm64HostActivity.this,
                                        "MCPE " + ver + " импортирован!", Toast.LENGTH_LONG).show();
                                refreshDashboard();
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
                                refreshDashboard();
                            }
                        });
                    }
                }
            }).start();
        } else if (requestCode == REQUEST_EXPORT_PROFILE && resultCode == RESULT_OK && data != null && data.getData() != null) {
            try {
                String json = pvpConfig.exportActiveProfileJson();
                try (OutputStream os = getContentResolver().openOutputStream(data.getData())) {
                    if (os != null) {
                        os.write(json.getBytes("UTF-8"));
                    }
                }
                Toast.makeText(this, "Профиль «" + pvpConfig.getActiveProfile() + "» экспортирован!", Toast.LENGTH_LONG).show();
            } catch (Throwable t) {
                Toast.makeText(this, "Ошибка экспорта: " + t.getMessage(), Toast.LENGTH_LONG).show();
            }
        } else if (requestCode == REQUEST_IMPORT_PROFILE && resultCode == RESULT_OK && data != null && data.getData() != null) {
            try {
                ByteArrayOutputStream baos = new ByteArrayOutputStream();
                try (InputStream is = getContentResolver().openInputStream(data.getData())) {
                    if (is == null) throw new IllegalStateException("Пустой файл");
                    byte[] buf = new byte[4096];
                    int n;
                    while ((n = is.read(buf)) != -1) {
                        baos.write(buf, 0, n);
                    }
                }
                int applied = pvpConfig.importActiveProfileJson(new String(baos.toByteArray(), "UTF-8"));
                applyThemeDrawables();
                refreshDashboard();
                Toast.makeText(this, "Профиль импортирован (" + applied + " настроек)!", Toast.LENGTH_LONG).show();
            } catch (Throwable t) {
                Toast.makeText(this, "Ошибка импорта: " + t.getMessage(), Toast.LENGTH_LONG).show();
            }
        }
    }

    private void setButtonsEnabled(boolean enabled) {
        btnLaunchMcpe.setEnabled(enabled);
        cardProfiles.setEnabled(enabled);
        cardTextures.setEnabled(enabled);
        cardScripts.setEnabled(enabled);
        cardPatches.setEnabled(enabled);
        btnImport.setEnabled(enabled);
        btnLogs.setEnabled(enabled);
        btnSettings.setEnabled(enabled);
    }
}
