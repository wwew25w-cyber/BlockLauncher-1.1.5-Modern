package com.wew.client;

import android.app.Activity;
import android.content.Context;
import android.graphics.Color;
import android.graphics.PixelFormat;
import android.graphics.Typeface;
import android.os.BatteryManager;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.SystemClock;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import com.mojang.minecraftpe.MainActivity;

import net.zhuoweizhang.mcpelauncher.host.HostLogManager;
import net.zhuoweizhang.mcpelauncher.host.NativeHostBridge;

import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.LinkedHashMap;
import java.util.Locale;
import java.util.Map;

/**
 * In-game PvP HUD (FPS, CPS, XYZ, Armor, Clock, Target HUD, Combo, Reach),
 * Touch Action Buttons (WEW, F5, ZOOM, SPR, M1-M3 Macros), Custom Crosshair,
 * Variant B Touch Modal, and 1-finger Move HUD editor rendered above NativeActivity.
 */
public final class PvpOverlayManager {

    private static final class HudEntry {
        final String id;
        final View view;
        final float defX;
        final float defY;

        HudEntry(String id, View view, float defX, float defY) {
            this.id = id;
            this.view = view;
            this.defX = defX;
            this.defY = defY;
        }
    }

    private static final class ButtonWindowEntry {
        final String id;
        final TextView view;
        final float defX;
        final float defY;
        final WindowManager.LayoutParams lp;
        boolean added = false;

        ButtonWindowEntry(String id, TextView view, float defX, float defY, WindowManager.LayoutParams lp) {
            this.id = id;
            this.view = view;
            this.defX = defX;
            this.defY = defY;
            this.lp = lp;
        }
    }

    private final Activity activity;
    private final WindowManager wm;
    private final PvpConfig config;
    private final Handler uiHandler = new Handler(Looper.getMainLooper());
    private final SimpleDateFormat timeFormat = new SimpleDateFormat("HH:mm", Locale.getDefault());

    // Layer 1: Fullscreen non-touchable HUD + Crosshair sub-window
    private FrameLayout hudRoot;
    private WindowManager.LayoutParams hudWindowLp;
    private boolean hudWindowAdded = false;
    private CrosshairView crosshairView;
    private LinearLayout moveModeBanner;

    private TextView hudFps;
    private TextView hudCps;
    private TextView hudCoords;
    private TextView hudArmor;
    private TextView hudClock;
    private TextView hudCombo;
    private TextView hudReach;

    // Stage 2: Target HUD Card
    private LinearLayout hudTargetCard;
    private TextView targetNameTv;
    private TextView targetStatsTv;
    private View targetHpBarFill;
    private int targetHpBarMaxW = 0;

    // Layer 2: Floating touchable sub-windows
    private TextView btnWew;
    private TextView btnF5;
    private TextView btnZoom;
    private TextView btnSprint;
    private TextView btnMacro1;
    private TextView btnMacro2;
    private TextView btnMacro3;

    private final Map<String, HudEntry> hudWidgets = new LinkedHashMap<String, HudEntry>();
    private final Map<String, ButtonWindowEntry> buttonWindows = new LinkedHashMap<String, ButtonWindowEntry>();

    // Layer 3: Variant B Touch Modal sub-window
    private PvpTouchModal touchModal;
    private WindowManager.LayoutParams modalWindowLp;
    private boolean modalWindowAdded = false;

    private boolean attached = false;
    private boolean running = false;
    private boolean moveHudMode = false;
    private boolean zoomActive = false;
    private boolean sprintActive = false;

    private final Runnable refreshTick = new Runnable() {
        @Override
        public void run() {
            if (!running) return;
            updateLiveHudText();
            uiHandler.postDelayed(this, 100);
        }
    };

    public PvpOverlayManager(Activity activity) {
        this.activity = activity;
        this.wm = (WindowManager) activity.getSystemService(Context.WINDOW_SERVICE);
        this.config = new PvpConfig(activity);
    }

    private WindowManager.LayoutParams makeSubWindowLp(IBinder token, int w, int h, int flags) {
        WindowManager.LayoutParams lp = new WindowManager.LayoutParams(
                w, h,
                WindowManager.LayoutParams.TYPE_APPLICATION_PANEL,
                flags,
                PixelFormat.TRANSLUCENT);
        lp.token = token;
        lp.gravity = Gravity.TOP | Gravity.LEFT;
        if (Build.VERSION.SDK_INT >= 28) {
            lp.layoutInDisplayCutoutMode =
                    WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        }
        return lp;
    }

    public void attach() {
        if (attached || activity.isFinishing() || activity.isDestroyed()) return;
        View decor = activity.getWindow() != null ? activity.getWindow().getDecorView() : null;
        IBinder token = decor != null ? decor.getWindowToken() : null;
        if (token == null) {
            uiHandler.postDelayed(new Runnable() {
                @Override
                public void run() {
                    if (!attached && !activity.isFinishing() && !activity.isDestroyed()) {
                        attach();
                    }
                }
            }, 150);
            return;
        }

        try {
            attached = true;

            // --- Layer 1: Fullscreen HUD + Crosshair sub-window ---
            hudRoot = new FrameLayout(activity);
            hudRoot.setClickable(false);
            hudRoot.setFocusable(false);

            crosshairView = new CrosshairView(activity);
            hudRoot.addView(crosshairView, new FrameLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

            hudFps = makeHudPill("FPS 0");
            hudCps = makeHudPill("CPS 0");
            hudCoords = makeHudPill("XYZ 0 0 0");
            hudArmor = makeHudPill("H:-- C:-- L:-- B:--");
            hudClock = makeHudPill("00:00  100%");
            hudCombo = makeHudPill("COMBO x0");
            hudReach = makeHudPill("REACH 0.00m");
            hudTargetCard = buildTargetHudCard();

            registerHudWidget("fps", hudFps, 0.015f, 0.025f);
            registerHudWidget("cps", hudCps, 0.135f, 0.025f);
            registerHudWidget("coords", hudCoords, 0.015f, 0.12f);
            registerHudWidget("armor", hudArmor, 0.67f, 0.025f);
            registerHudWidget("clock", hudClock, 0.86f, 0.025f);
            registerHudWidget("combo", hudCombo, 0.84f, 0.12f);
            registerHudWidget("reach", hudReach, 0.82f, 0.205f);
            registerHudWidget("target", hudTargetCard, 0.63f, 0.68f);

            moveModeBanner = buildMoveHudBanner();
            moveModeBanner.setVisibility(View.GONE);
            FrameLayout.LayoutParams bannerLp = new FrameLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
                    Gravity.TOP | Gravity.CENTER_HORIZONTAL);
            bannerLp.topMargin = PvpTheme.dp(activity, 10);
            hudRoot.addView(moveModeBanner, bannerLp);

            int hudFlags = WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
                    | WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE
                    | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN
                    | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS;
            hudWindowLp = makeSubWindowLp(
                    token,
                    WindowManager.LayoutParams.MATCH_PARENT,
                    WindowManager.LayoutParams.MATCH_PARENT,
                    hudFlags);
            wm.addView(hudRoot, hudWindowLp);
            hudWindowAdded = true;

            // --- Layer 2: Floating Touch Action Button Sub-Windows ---
            btnWew = new TextView(activity);
            btnWew.setText("WEW");
            btnWew.setTextColor(PvpTheme.ACCENT_CYAN);
            btnWew.setTextSize(12.5f);
            btnWew.setTypeface(Typeface.DEFAULT_BOLD);
            btnWew.setGravity(Gravity.CENTER);
            btnWew.setPadding(PvpTheme.dp(activity, 13), PvpTheme.dp(activity, 7),
                    PvpTheme.dp(activity, 13), PvpTheme.dp(activity, 7));

            btnF5 = makeCircleActionButton("F5");
            btnZoom = makeCircleActionButton("ZOOM");
            btnSprint = makeCircleActionButton("SPR");

            btnMacro1 = makeMacroPillButton(config.getMacroText(0));
            btnMacro2 = makeMacroPillButton(config.getMacroText(1));
            btnMacro3 = makeMacroPillButton(config.getMacroText(2));

            registerButtonWindow(token, "btn_wew", btnWew, 0.55f, 0.025f, false);
            registerButtonWindow(token, "btn_f5", btnF5, 0.02f, 0.24f, true);
            registerButtonWindow(token, "btn_zoom", btnZoom, 0.02f, 0.41f, true);
            registerButtonWindow(token, "btn_sprint", btnSprint, 0.02f, 0.58f, true);

            registerButtonWindow(token, "btn_m1", btnMacro1, 0.87f, 0.32f, false);
            registerButtonWindow(token, "btn_m2", btnMacro2, 0.87f, 0.43f, false);
            registerButtonWindow(token, "btn_m3", btnMacro3, 0.87f, 0.54f, false);

            wireButtonActions();

            // --- Layer 3: Variant B Touch Modal ---
            touchModal = new PvpTouchModal(activity, config, new PvpTouchModal.Callbacks() {
                @Override
                public void onConfigChanged() {
                    applyConfig();
                }

                @Override
                public void onEnterMoveHud() {
                    closeModalWindow();
                    setMoveHudMode(true);
                }

                @Override
                public void onClosed() {
                    closeModalWindow();
                    applyConfig();
                }
            });
            modalWindowLp = makeSubWindowLp(
                    token,
                    WindowManager.LayoutParams.MATCH_PARENT,
                    WindowManager.LayoutParams.MATCH_PARENT,
                    WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN
                            | WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL);

            hudRoot.addOnLayoutChangeListener(new View.OnLayoutChangeListener() {
                @Override
                public void onLayoutChange(View v, int l, int t, int r, int b, int ol, int ot, int orr, int ob) {
                    if ((r - l) != (orr - ol) || (b - t) != (ob - ot)) {
                        positionAllWidgets();
                    }
                }
            });

            applyConfig();
            hudRoot.post(new Runnable() {
                @Override
                public void run() {
                    positionAllWidgets();
                }
            });

            HostLogManager.appendJavaLog(activity,
                    "[WEW-HUD] Stage 2 sub-windows attached (profile=" + config.getActiveProfile() + ")");
        } catch (Throwable t) {
            attached = false;
            HostLogManager.appendJavaLog(activity, "[WEW-HUD] attach FAILED: " + t);
        }
    }

    public void onResume() {
        running = true;
        if (attached) {
            applyConfig();
        }
        uiHandler.removeCallbacks(refreshTick);
        uiHandler.post(refreshTick);
    }

    public void onPause() {
        running = false;
        uiHandler.removeCallbacks(refreshTick);
        if (zoomActive) {
            zoomActive = false;
            syncFovToEngine();
        }
        if (sprintActive) {
            sprintActive = false;
            NativeHostBridge.injectKeySafe(KeyEvent.KEYCODE_CTRL_LEFT, false);
        }
        closeModalWindow();
    }

    public void onDestroy() {
        onPause();
        for (ButtonWindowEntry b : buttonWindows.values()) {
            if (b.added) {
                try { wm.removeViewImmediate(b.view); } catch (Throwable ignored) {}
                b.added = false;
            }
        }
        buttonWindows.clear();
        if (hudWindowAdded && hudRoot != null) {
            try { wm.removeViewImmediate(hudRoot); } catch (Throwable ignored) {}
            hudWindowAdded = false;
        }
        attached = false;
    }

    private LinearLayout buildTargetHudCard() {
        LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        int p = PvpTheme.dp(activity, 10);
        card.setPadding(p, PvpTheme.dp(activity, 7), p, PvpTheme.dp(activity, 8));
        targetHpBarMaxW = PvpTheme.dp(activity, 154);

        LinearLayout topRow = new LinearLayout(activity);
        topRow.setOrientation(LinearLayout.HORIZONTAL);
        topRow.setGravity(Gravity.CENTER_VERTICAL);

        targetNameTv = new TextView(activity);
        targetNameTv.setText("Target");
        targetNameTv.setTextColor(PvpTheme.TEXT_PRIMARY);
        targetNameTv.setTextSize(12f);
        targetNameTv.setTypeface(Typeface.DEFAULT_BOLD);
        targetNameTv.setSingleLine(true);
        topRow.addView(targetNameTv, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        targetStatsTv = new TextView(activity);
        targetStatsTv.setText("20 HP  2.5m");
        targetStatsTv.setTextColor(Color.parseColor("#7DD3FC"));
        targetStatsTv.setTextSize(10.5f);
        targetStatsTv.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        topRow.addView(targetStatsTv);
        card.addView(topRow, new LinearLayout.LayoutParams(targetHpBarMaxW, ViewGroup.LayoutParams.WRAP_CONTENT));

        FrameLayout barTrack = new FrameLayout(activity);
        barTrack.setBackground(PvpTheme.makeRoundedBg(activity, Color.parseColor("#33FFFFFF"), 0, 4, 0));
        LinearLayout.LayoutParams trackLp = new LinearLayout.LayoutParams(targetHpBarMaxW, PvpTheme.dp(activity, 6));
        trackLp.topMargin = PvpTheme.dp(activity, 5);

        targetHpBarFill = new View(activity);
        targetHpBarFill.setBackground(PvpTheme.makeGradientBg(
                activity, PvpTheme.ACCENT_PURPLE, PvpTheme.ACCENT_CYAN, 0, 4, 0));
        barTrack.addView(targetHpBarFill, new FrameLayout.LayoutParams(targetHpBarMaxW, ViewGroup.LayoutParams.MATCH_PARENT));

        card.addView(barTrack, trackLp);
        return card;
    }

    private void openModalWindow() {
        if (!attached || modalWindowAdded || touchModal == null) return;
        try {
            touchModal.show();
            wm.addView(touchModal.getRootView(), modalWindowLp);
            modalWindowAdded = true;
        } catch (Throwable t) {
            HostLogManager.appendJavaLog(activity, "[WEW-HUD] openModal FAILED: " + t);
        }
    }

    private void closeModalWindow() {
        if (!modalWindowAdded || touchModal == null) return;
        try {
            wm.removeViewImmediate(touchModal.getRootView());
        } catch (Throwable ignored) {
        }
        modalWindowAdded = false;
    }

    private TextView makeHudPill(String initial) {
        TextView tv = new TextView(activity);
        tv.setText(initial);
        tv.setTextColor(PvpTheme.TEXT_PRIMARY);
        tv.setTextSize(11.5f);
        tv.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        tv.setPadding(PvpTheme.dp(activity, 9), PvpTheme.dp(activity, 5),
                PvpTheme.dp(activity, 9), PvpTheme.dp(activity, 5));
        tv.setSingleLine(true);
        return tv;
    }

    private TextView makeCircleActionButton(String label) {
        TextView tv = new TextView(activity);
        tv.setText(label);
        tv.setTextColor(PvpTheme.TEXT_PRIMARY);
        tv.setTextSize(11.5f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setGravity(Gravity.CENTER);
        return tv;
    }

    private TextView makeMacroPillButton(String label) {
        TextView tv = new TextView(activity);
        tv.setText(label);
        tv.setTextColor(PvpTheme.TEXT_PRIMARY);
        tv.setTextSize(11.5f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setGravity(Gravity.CENTER);
        tv.setSingleLine(true);
        tv.setPadding(PvpTheme.dp(activity, 11), PvpTheme.dp(activity, 7),
                PvpTheme.dp(activity, 11), PvpTheme.dp(activity, 7));
        return tv;
    }

    private void registerHudWidget(String id, View view, float defX, float defY) {
        hudWidgets.put(id, new HudEntry(id, view, defX, defY));
        FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.TOP | Gravity.LEFT);
        hudRoot.addView(view, lp);
    }

    private void registerButtonWindow(IBinder token, String id, TextView view,
                                      float defX, float defY, boolean isCircle) {
        int sizePx = isCircle ? PvpTheme.dp(activity, config.getTouchButtonSizeDp())
                : WindowManager.LayoutParams.WRAP_CONTENT;
        int flags = WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
                | WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL
                | WindowManager.LayoutParams.FLAG_SPLIT_TOUCH
                | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN;
        WindowManager.LayoutParams lp = makeSubWindowLp(token, sizePx, sizePx, flags);
        int sw = getScreenWidth();
        int sh = getScreenHeight();
        lp.x = Math.round(config.getPosX(id, defX) * sw);
        lp.y = Math.round(config.getPosY(id, defY) * sh);

        ButtonWindowEntry entry = new ButtonWindowEntry(id, view, defX, defY, lp);
        buttonWindows.put(id, entry);
        wm.addView(view, lp);
        entry.added = true;
    }

    private LinearLayout buildMoveHudBanner() {
        LinearLayout bar = new LinearLayout(activity);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setBackground(PvpTheme.makeModalBg(activity));
        bar.setPadding(PvpTheme.dp(activity, 14), PvpTheme.dp(activity, 8),
                PvpTheme.dp(activity, 10), PvpTheme.dp(activity, 8));

        TextView hint = new TextView(activity);
        hint.setText("✥ Move HUD: двигай элементы пальцем");
        hint.setTextColor(PvpTheme.TEXT_PRIMARY);
        hint.setTextSize(12f);
        hint.setTypeface(Typeface.DEFAULT_BOLD);
        bar.addView(hint);

        TextView resetBtn = new TextView(activity);
        resetBtn.setText("Сброс");
        resetBtn.setTextColor(Color.parseColor("#FCA5A5"));
        resetBtn.setTextSize(11.5f);
        resetBtn.setTypeface(Typeface.DEFAULT_BOLD);
        resetBtn.setBackground(PvpTheme.makeRoundedBg(
                activity, Color.parseColor("#33EF4444"), PvpTheme.ACCENT_RED, 10, 1f));
        resetBtn.setPadding(PvpTheme.dp(activity, 10), PvpTheme.dp(activity, 6),
                PvpTheme.dp(activity, 10), PvpTheme.dp(activity, 6));
        resetBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                config.resetPositions();
                positionAllWidgets();
                Toast.makeText(activity, "Раскладка сброшена", Toast.LENGTH_SHORT).show();
            }
        });
        LinearLayout.LayoutParams rLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rLp.leftMargin = PvpTheme.dp(activity, 12);
        bar.addView(resetBtn, rLp);

        TextView doneBtn = new TextView(activity);
        doneBtn.setText("Готово");
        doneBtn.setTextColor(Color.parseColor("#04121D"));
        doneBtn.setTextSize(12f);
        doneBtn.setTypeface(Typeface.DEFAULT_BOLD);
        doneBtn.setBackground(PvpTheme.makeGradientBg(
                activity, PvpTheme.ACCENT_GREEN, PvpTheme.ACCENT_CYAN, 0, 10, 0));
        doneBtn.setPadding(PvpTheme.dp(activity, 14), PvpTheme.dp(activity, 6),
                PvpTheme.dp(activity, 14), PvpTheme.dp(activity, 6));
        doneBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                setMoveHudMode(false);
            }
        });
        LinearLayout.LayoutParams dLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        dLp.leftMargin = PvpTheme.dp(activity, 8);
        bar.addView(doneBtn, dLp);

        return bar;
    }

    private void setMoveHudMode(boolean enable) {
        moveHudMode = enable;
        if (moveModeBanner != null) {
            moveModeBanner.setVisibility(enable ? View.VISIBLE : View.GONE);
        }
        if (hudWindowAdded && hudWindowLp != null) {
            if (enable) {
                hudWindowLp.flags &= ~WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE;
            } else {
                hudWindowLp.flags |= WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE;
            }
            try { wm.updateViewLayout(hudRoot, hudWindowLp); } catch (Throwable ignored) {}
        }
        applyConfig();
        positionAllWidgets();
    }

    private void applyConfig() {
        if (!attached) return;

        // Sync Stage 2 + Stage 3 theme, C++ hooks, GPU Hit Color, MCPE UI & Camera Anti-Jump
        PvpTheme.applyTheme(config.getThemeIndex());
        PvpGameState.syncVisualsFromConfig(config);
        NativeHostBridge.setHitColorSafe(config.isCustomHitColorOn(), config.getHitColor());
        NativeHostBridge.setWewMcpeUiEnabledSafe(config.isWewMcpeUiEnabled());
        NativeHostBridge.setCameraAntiJumpSafe(config.isCameraAntiJumpEnabled());

        crosshairView.applyConfig(config);

        hudFps.setVisibility(config.isHudFps() ? View.VISIBLE : View.GONE);
        hudCps.setVisibility(config.isHudCps() ? View.VISIBLE : View.GONE);
        hudClock.setVisibility(config.isHudClockBattery() ? View.VISIBLE : View.GONE);
        hudCoords.setVisibility((config.isHudCoords() && (PvpGameState.inWorld || moveHudMode))
                ? View.VISIBLE : View.GONE);
        hudArmor.setVisibility((config.isHudArmor() && (PvpGameState.inWorld || moveHudMode))
                ? View.VISIBLE : View.GONE);

        int btnPx = PvpTheme.dp(activity, config.getTouchButtonSizeDp());
        float alpha = Math.max(0.35f, Math.min(1.0f, config.getTouchButtonOpacityPct() / 100f));
        int hudStyle = config.getHudStyle();
        float hudFontSp = (float) config.getHudTextSizeSp();
        float hudAlpha = Math.max(0.30f, Math.min(1.0f, config.getHudOpacityPct() / 100f));

        for (TextView pill : new TextView[]{hudFps, hudCps, hudCoords, hudArmor, hudClock, hudCombo, hudReach}) {
            pill.setBackground(PvpTheme.makeHudPillBg(activity, moveHudMode, hudStyle));
            pill.setTextSize(hudFontSp);
            pill.setShadowLayer(hudStyle == PvpConfig.HUD_STYLE_MINIMAL ? 3f : 0f, 1.5f, 1.5f, Color.BLACK);
            pill.setAlpha(moveHudMode ? 1.0f : hudAlpha);
        }
        hudTargetCard.setBackground(PvpTheme.makeHudPillBg(activity, moveHudMode, hudStyle));
        hudTargetCard.setAlpha(moveHudMode ? 1.0f : Math.max(0.55f, hudAlpha));
        if (targetStatsTv != null) targetStatsTv.setTextColor(PvpTheme.ACCENT_SOFT);
        if (targetHpBarFill != null) {
            targetHpBarFill.setBackground(PvpTheme.makeGradientBg(
                    activity, PvpTheme.PLAY_END, PvpTheme.ACCENT_CYAN, 0, 4, 0));
        }

        for (final HudEntry entry : hudWidgets.values()) {
            if (moveHudMode) {
                entry.view.setClickable(true);
                entry.view.setOnTouchListener(makeHudDragListener(entry));
            } else {
                entry.view.setClickable(false);
                entry.view.setOnTouchListener(null);
            }
        }

        setButtonWindowVisible("btn_wew", true);
        btnWew.setTextColor(PvpTheme.ACCENT_SOFT);
        btnWew.setBackground(PvpTheme.makeWewBadgeBg(activity, moveHudMode));
        btnWew.setAlpha(moveHudMode ? 1.0f : Math.max(0.72f, alpha));

        setButtonWindowVisible("btn_f5", config.isF5ButtonEnabled());
        updateCircleButtonWindow("btn_f5", btnPx, false, alpha);

        setButtonWindowVisible("btn_zoom", config.isZoomButtonEnabled());
        updateCircleButtonWindow("btn_zoom", btnPx, zoomActive, alpha);

        setButtonWindowVisible("btn_sprint", config.isSprintButtonEnabled());
        updateCircleButtonWindow("btn_sprint", btnPx, sprintActive, alpha);

        boolean macrosOn = config.isMacrosEnabled();
        setTextIfChanged(btnMacro1, config.getMacroText(0));
        setTextIfChanged(btnMacro2, config.getMacroText(1));
        setTextIfChanged(btnMacro3, config.getMacroText(2));
        for (String mid : new String[]{"btn_m1", "btn_m2", "btn_m3"}) {
            setButtonWindowVisible(mid, macrosOn);
            ButtonWindowEntry b = buttonWindows.get(mid);
            if (b != null) {
                b.view.setBackground(PvpTheme.makeHudPillBg(activity, moveHudMode));
                b.view.setAlpha(moveHudMode ? 1.0f : alpha);
            }
        }

        syncFovToEngine();
        updateLiveHudText();
    }

    private void setButtonWindowVisible(String id, boolean visible) {
        ButtonWindowEntry b = buttonWindows.get(id);
        if (b == null) return;
        b.view.setVisibility(visible ? View.VISIBLE : View.GONE);
        if (b.added) {
            if (visible) {
                b.lp.flags &= ~WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE;
            } else {
                b.lp.flags |= WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE;
            }
            try { wm.updateViewLayout(b.view, b.lp); } catch (Throwable ignored) {}
        }
    }

    private void updateCircleButtonWindow(String id, int sizePx, boolean active, float alpha) {
        ButtonWindowEntry b = buttonWindows.get(id);
        if (b == null) return;
        b.view.setBackground(PvpTheme.makeActionButtonBg(activity, active, moveHudMode, config.getTouchButtonShape()));
        b.view.setTextColor(active ? Color.parseColor("#FFFFFF") : PvpTheme.TEXT_PRIMARY);
        b.view.setAlpha(moveHudMode ? 1.0f : alpha);
        if (b.added && (b.lp.width != sizePx || b.lp.height != sizePx)) {
            b.lp.width = sizePx;
            b.lp.height = sizePx;
            try { wm.updateViewLayout(b.view, b.lp); } catch (Throwable ignored) {}
        }
    }

    private void sendChatMacro(final String text) {
        if (text == null || text.trim().isEmpty()) return;
        final String msg = text.trim();
        // 1. Open MCPE chat screen via KEYCODE_T
        NativeHostBridge.injectKeySafe(KeyEvent.KEYCODE_T, true);
        uiHandler.postDelayed(new Runnable() {
            @Override
            public void run() {
                NativeHostBridge.injectKeySafe(KeyEvent.KEYCODE_T, false);
            }
        }, 35);
        // 2. Populate MCPE's native textbox with the macro text
        uiHandler.postDelayed(new Runnable() {
            @Override
            public void run() {
                if (activity instanceof MainActivity) {
                    try {
                        ((MainActivity) activity).nativeSetTextboxText(msg);
                    } catch (Throwable ignored) {
                    }
                }
            }
        }, 160);
        // 3. Submit via Return + Enter key and close soft keyboard
        uiHandler.postDelayed(new Runnable() {
            @Override
            public void run() {
                if (activity instanceof MainActivity) {
                    try {
                        ((MainActivity) activity).nativeReturnKeyPressed();
                        ((MainActivity) activity).dismissHiddenTextbox();
                    } catch (Throwable ignored) {
                    }
                }
                NativeHostBridge.injectKeySafe(KeyEvent.KEYCODE_ENTER, true);
                uiHandler.postDelayed(new Runnable() {
                    @Override
                    public void run() {
                        NativeHostBridge.injectKeySafe(KeyEvent.KEYCODE_ENTER, false);
                    }
                }, 35);
            }
        }, 230);
    }

    private void wireButtonActions() {
        btnWew.setOnTouchListener(makeButtonWindowTouchListener(buttonWindows.get("btn_wew"), new Runnable() {
            @Override
            public void run() {
                if (modalWindowAdded) {
                    closeModalWindow();
                } else {
                    openModalWindow();
                }
            }
        }));

        btnF5.setOnTouchListener(makeButtonWindowTouchListener(buttonWindows.get("btn_f5"), new Runnable() {
            @Override
            public void run() {
                NativeHostBridge.injectKeySafe(KeyEvent.KEYCODE_F5, true);
                uiHandler.postDelayed(new Runnable() {
                    @Override
                    public void run() {
                        NativeHostBridge.injectKeySafe(KeyEvent.KEYCODE_F5, false);
                    }
                }, 45);
            }
        }));

        btnSprint.setOnTouchListener(makeButtonWindowTouchListener(buttonWindows.get("btn_sprint"), new Runnable() {
            @Override
            public void run() {
                sprintActive = !sprintActive;
                NativeHostBridge.injectKeySafe(KeyEvent.KEYCODE_CTRL_LEFT, sprintActive);
                applyConfig();
            }
        }));

        btnMacro1.setOnTouchListener(makeButtonWindowTouchListener(buttonWindows.get("btn_m1"), new Runnable() {
            @Override public void run() { sendChatMacro(config.getMacroText(0)); }
        }));
        btnMacro2.setOnTouchListener(makeButtonWindowTouchListener(buttonWindows.get("btn_m2"), new Runnable() {
            @Override public void run() { sendChatMacro(config.getMacroText(1)); }
        }));
        btnMacro3.setOnTouchListener(makeButtonWindowTouchListener(buttonWindows.get("btn_m3"), new Runnable() {
            @Override public void run() { sendChatMacro(config.getMacroText(2)); }
        }));

        final ButtonWindowEntry zoomEntry = buttonWindows.get("btn_zoom");
        btnZoom.setOnTouchListener(new View.OnTouchListener() {
            private float downRawX, downRawY;
            private int startX, startY;
            private boolean dragged = false;

            @Override
            public boolean onTouch(View v, MotionEvent ev) {
                int act = ev.getActionMasked();
                if (moveHudMode) {
                    if (act == MotionEvent.ACTION_DOWN) {
                        downRawX = ev.getRawX();
                        downRawY = ev.getRawY();
                        startX = zoomEntry.lp.x;
                        startY = zoomEntry.lp.y;
                        dragged = false;
                        return true;
                    } else if (act == MotionEvent.ACTION_MOVE) {
                        float dx = ev.getRawX() - downRawX;
                        float dy = ev.getRawY() - downRawY;
                        if (Math.abs(dx) > 6 || Math.abs(dy) > 6) dragged = true;
                        moveButtonWindow(zoomEntry, Math.round(startX + dx), Math.round(startY + dy));
                        return true;
                    } else if (act == MotionEvent.ACTION_UP && dragged) {
                        saveButtonWindowPos(zoomEntry);
                        return true;
                    }
                    return true;
                }

                if (act == MotionEvent.ACTION_DOWN) {
                    if (config.isZoomHoldMode()) {
                        zoomActive = true;
                        syncFovToEngine();
                        applyConfig();
                    }
                    return true;
                } else if (act == MotionEvent.ACTION_UP || act == MotionEvent.ACTION_CANCEL) {
                    if (config.isZoomHoldMode()) {
                        zoomActive = false;
                        syncFovToEngine();
                        applyConfig();
                    } else if (act == MotionEvent.ACTION_UP) {
                        zoomActive = !zoomActive;
                        syncFovToEngine();
                        applyConfig();
                    }
                    return true;
                }
                return true;
            }
        });
    }

    private View.OnTouchListener makeButtonWindowTouchListener(final ButtonWindowEntry entry, final Runnable onTap) {
        return new View.OnTouchListener() {
            private float downRawX, downRawY;
            private int startX, startY;
            private boolean moved = false;

            @Override
            public boolean onTouch(View v, MotionEvent ev) {
                int act = ev.getActionMasked();
                if (act == MotionEvent.ACTION_DOWN) {
                    downRawX = ev.getRawX();
                    downRawY = ev.getRawY();
                    startX = entry.lp.x;
                    startY = entry.lp.y;
                    moved = false;
                    return true;
                } else if (act == MotionEvent.ACTION_MOVE) {
                    if (!moveHudMode) return true;
                    float dx = ev.getRawX() - downRawX;
                    float dy = ev.getRawY() - downRawY;
                    if (Math.abs(dx) > 6 || Math.abs(dy) > 6) moved = true;
                    if (moved) {
                        moveButtonWindow(entry, Math.round(startX + dx), Math.round(startY + dy));
                    }
                    return true;
                } else if (act == MotionEvent.ACTION_UP) {
                    if (moveHudMode) {
                        if (moved) saveButtonWindowPos(entry);
                    } else if (onTap != null) {
                        onTap.run();
                    }
                    return true;
                }
                return true;
            }
        };
    }

    private View.OnTouchListener makeHudDragListener(final HudEntry entry) {
        return new View.OnTouchListener() {
            private float downRawX, downRawY, startX, startY;
            private boolean moved = false;

            @Override
            public boolean onTouch(View v, MotionEvent ev) {
                int act = ev.getActionMasked();
                if (act == MotionEvent.ACTION_DOWN) {
                    downRawX = ev.getRawX();
                    downRawY = ev.getRawY();
                    startX = v.getX();
                    startY = v.getY();
                    moved = false;
                    return true;
                } else if (act == MotionEvent.ACTION_MOVE) {
                    float dx = ev.getRawX() - downRawX;
                    float dy = ev.getRawY() - downRawY;
                    if (Math.abs(dx) > 6 || Math.abs(dy) > 6) moved = true;
                    int pw = getScreenWidth();
                    int ph = getScreenHeight();
                    float maxX = Math.max(0f, pw - v.getWidth());
                    float maxY = Math.max(0f, ph - v.getHeight());
                    v.setX(Math.max(0f, Math.min(maxX, startX + dx)));
                    v.setY(Math.max(0f, Math.min(maxY, startY + dy)));
                    return true;
                } else if (act == MotionEvent.ACTION_UP && moved) {
                    int pw = getScreenWidth();
                    int ph = getScreenHeight();
                    if (pw > 0 && ph > 0) {
                        config.setPos(entry.id, v.getX() / pw, v.getY() / ph);
                    }
                    return true;
                }
                return true;
            }
        };
    }

    private void moveButtonWindow(ButtonWindowEntry entry, int targetX, int targetY) {
        if (!entry.added) return;
        int sw = getScreenWidth();
        int sh = getScreenHeight();
        int maxX = Math.max(0, sw - Math.max(entry.view.getWidth(), 40));
        int maxY = Math.max(0, sh - Math.max(entry.view.getHeight(), 40));
        entry.lp.x = Math.max(0, Math.min(maxX, targetX));
        entry.lp.y = Math.max(0, Math.min(maxY, targetY));
        try { wm.updateViewLayout(entry.view, entry.lp); } catch (Throwable ignored) {}
    }

    private void saveButtonWindowPos(ButtonWindowEntry entry) {
        int sw = getScreenWidth();
        int sh = getScreenHeight();
        if (sw > 0 && sh > 0) {
            config.setPos(entry.id, entry.lp.x / (float) sw, entry.lp.y / (float) sh);
        }
    }

    private int getScreenWidth() {
        int w = (hudRoot != null) ? hudRoot.getWidth() : 0;
        return w > 0 ? w : activity.getResources().getDisplayMetrics().widthPixels;
    }

    private int getScreenHeight() {
        int h = (hudRoot != null) ? hudRoot.getHeight() : 0;
        return h > 0 ? h : activity.getResources().getDisplayMetrics().heightPixels;
    }

    private void positionAllWidgets() {
        int pw = getScreenWidth();
        int ph = getScreenHeight();
        for (HudEntry entry : hudWidgets.values()) {
            float x = config.getPosX(entry.id, entry.defX) * pw;
            float y = config.getPosY(entry.id, entry.defY) * ph;
            int w = entry.view.getWidth();
            int h = entry.view.getHeight();
            if (w > 0) x = Math.min(x, Math.max(0f, pw - w));
            if (h > 0) y = Math.min(y, Math.max(0f, ph - h));
            entry.view.setX(Math.max(0f, x));
            entry.view.setY(Math.max(0f, y));
        }
        for (ButtonWindowEntry b : buttonWindows.values()) {
            int x = Math.round(config.getPosX(b.id, b.defX) * pw);
            int y = Math.round(config.getPosY(b.id, b.defY) * ph);
            moveButtonWindow(b, x, y);
        }
    }

    private void syncFovToEngine() {
        if (zoomActive) {
            PvpGameState.requestFov((float) config.getZoomFov(), true);
        } else if (config.isCustomFovEnabled()) {
            PvpGameState.requestFov((float) config.getCustomFov(), true);
        } else {
            PvpGameState.requestFov(0f, false);
        }
    }

    private static void setTextIfChanged(TextView tv, String text) {
        if (tv == null || text == null) return;
        CharSequence cur = tv.getText();
        if (cur == null || !text.contentEquals(cur)) {
            tv.setText(text);
        }
    }

    private void updateLiveHudText() {
        if (!attached) return;

        long now = SystemClock.uptimeMillis();

        if (config.isHudFps()) {
            int fps = NativeHostBridge.getLiveFpsSafe();
            setTextIfChanged(hudFps, "FPS " + fps);
            hudFps.setTextColor(fps >= 55 ? Color.parseColor("#86EFAC")
                    : (fps >= 30 ? Color.parseColor("#FDE68A") : Color.parseColor("#FCA5A5")));
        }

        if (config.isHudCps()) {
            int cps = NativeHostBridge.getLiveCpsSafe();
            if (config.isHudPeakCps()) {
                int peak = NativeHostBridge.getPeakCpsSafe();
                setTextIfChanged(hudCps, "CPS " + cps + " | " + peak);
            } else {
                setTextIfChanged(hudCps, "CPS " + cps);
            }
        }

        boolean inWorld = PvpGameState.inWorld;
        if (config.isHudCoords()) {
            hudCoords.setVisibility((inWorld || moveHudMode) ? View.VISIBLE : View.GONE);
            if (inWorld) {
                int x = Math.round(PvpGameState.playerX);
                int y = Math.round(PvpGameState.playerY);
                int z = Math.round(PvpGameState.playerZ);
                String dir = PvpGameState.yawToCardinal(PvpGameState.playerYaw);
                setTextIfChanged(hudCoords, "XYZ " + x + " " + y + " " + z + " [" + dir + "]");
            } else if (moveHudMode) {
                setTextIfChanged(hudCoords, "XYZ 124 68 -42 [N]");
            }
        }

        if (config.isHudArmor()) {
            hudArmor.setVisibility((inWorld || moveHudMode) ? View.VISIBLE : View.GONE);
            if (inWorld) {
                StringBuilder sb = new StringBuilder();
                String[] tags = new String[]{"H:", "C:", "L:", "B:"};
                int shown = 0;
                for (int i = 0; i < 4; i++) {
                    int id = PvpGameState.armorIds[i];
                    int max = PvpGameState.getArmorMaxDurability(id);
                    if (id > 0 && max > 0) {
                        int rem = Math.max(0, max - PvpGameState.armorDamages[i]);
                        int pct = Math.min(100, (rem * 100) / max);
                        if (shown > 0) sb.append(" ");
                        sb.append(tags[i]).append(pct).append("%");
                        shown++;
                    }
                }
                if (shown == 0) {
                    hudArmor.setVisibility(moveHudMode ? View.VISIBLE : View.GONE);
                    if (moveHudMode) setTextIfChanged(hudArmor, "H:100% C:88% L:92% B:100%");
                } else {
                    setTextIfChanged(hudArmor, sb.toString());
                }
            } else if (moveHudMode) {
                setTextIfChanged(hudArmor, "H:100% C:88% L:92% B:100%");
            }
        }

        // Stage 2: Target HUD
        boolean hasTarget = inWorld && PvpGameState.targetEntId != 0L
                && (now - PvpGameState.lastTargetUpdateMs) < 4000L;
        if (config.isHudTarget() && (hasTarget || moveHudMode)) {
            hudTargetCard.setVisibility(View.VISIBLE);
            if (hasTarget) {
                String name = PvpGameState.targetName;
                if (name == null || name.isEmpty()) name = "Target";
                int hp = Math.max(0, PvpGameState.targetHp);
                int maxHp = Math.max(1, PvpGameState.targetMaxHp);
                setTextIfChanged(targetNameTv, name);
                setTextIfChanged(targetStatsTv, String.format(Locale.US, "%d/%d HP  %.1fm", hp, maxHp, PvpGameState.targetDist));
                int barW = Math.max(PvpTheme.dp(activity, 4), Math.round(targetHpBarMaxW * Math.min(1f, hp / (float) maxHp)));
                ViewGroup.LayoutParams lp = targetHpBarFill.getLayoutParams();
                if (lp.width != barW) {
                    lp.width = barW;
                    targetHpBarFill.setLayoutParams(lp);
                }
            } else {
                setTextIfChanged(targetNameTv, "StevePvP");
                setTextIfChanged(targetStatsTv, "16/20 HP  2.7m");
                ViewGroup.LayoutParams lp = targetHpBarFill.getLayoutParams();
                int barW = Math.round(targetHpBarMaxW * 0.8f);
                if (lp.width != barW) {
                    lp.width = barW;
                    targetHpBarFill.setLayoutParams(lp);
                }
            }
        } else {
            hudTargetCard.setVisibility(View.GONE);
        }

        // Stage 2: Combo Counter
        boolean hasCombo = inWorld && PvpGameState.comboCount > 0
                && (now - PvpGameState.lastComboHitMs) <= 3500L;
        if (config.isHudCombo() && (hasCombo || moveHudMode)) {
            hudCombo.setVisibility(View.VISIBLE);
            int c = hasCombo ? PvpGameState.comboCount : 4;
            setTextIfChanged(hudCombo, "COMBO x" + c);
            hudCombo.setTextColor(c >= 3 ? Color.parseColor("#FDE047") : PvpTheme.ACCENT_SOFT);
        } else {
            hudCombo.setVisibility(View.GONE);
        }

        // Stage 2: Reach Display
        boolean hasReach = inWorld && PvpGameState.lastReachBlocks > 0f
                && (now - PvpGameState.lastReachTimeMs) < 4000L;
        if (config.isHudReach() && (hasReach || moveHudMode)) {
            hudReach.setVisibility(View.VISIBLE);
            float r = hasReach ? PvpGameState.lastReachBlocks : 2.84f;
            setTextIfChanged(hudReach, String.format(Locale.US, "REACH %.2fm", r));
        } else {
            hudReach.setVisibility(View.GONE);
        }

        if (config.isHudClockBattery()) {
            String clockStr = timeFormat.format(new Date());
            int bat = getBatteryPercent();
            setTextIfChanged(hudClock, bat >= 0 ? (clockStr + "  " + bat + "%") : clockStr);
        }
    }

    private int getBatteryPercent() {
        try {
            BatteryManager bm = (BatteryManager) activity.getSystemService(Context.BATTERY_SERVICE);
            if (bm != null) {
                return bm.getIntProperty(BatteryManager.BATTERY_PROPERTY_CAPACITY);
            }
        } catch (Throwable ignored) {
        }
        return -1;
    }
}
